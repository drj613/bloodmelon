// SPDX-License-Identifier: GPL-3.0-or-later
// Per-instruction trace and event log. Needs a REFCORE_HOOKS=ON build.
#include "commands.h"

#include <cinttypes>
#include <cstring>

#include "NDS.h"
#include "RefcoreHooks.h"
#include "peek.h"

using namespace melonDS;

#ifdef REFCORE_HOOKS
namespace refcore_hooks
{
void (*Insn)(melonDS::ARM*) = nullptr;
void (*Event)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Audio)(int16_t, int16_t) = nullptr;
}
#endif

namespace refcore
{
std::vector<s16> RawAudio;

#ifndef REFCORE_HOOKS

void EnableRawAudio() {}

int CmdTrace(const Options&)
{
    fprintf(stderr, "refcore: trace needs a REFCORE_HOOKS=ON build\n");
    return 2;
}

#else

void EnableRawAudio()
{
    refcore_hooks::Audio = [](int16_t l, int16_t r) { RawAudio.push_back(l); RawAudio.push_back(r); };
}

namespace
{
// Binary layout, little-endian, 96 bytes. Documented in README.md.
struct TraceRecord
{
    u64 index;
    u64 timestamp;
    u32 pc;
    u32 opcode;
    u32 r[16];
    u32 cpsr;
    u8 cpu;      // 9 or 7
    u8 thumb;
    u16 pad;
};
static_assert(sizeof(TraceRecord) == 96);

struct Tracer
{
    NDS* nds;
    FILE* out;
    FILE* events;
    u64 from, to;
    bool cycles, text;
    int cpuMask;
    u64 count[2] {};
    u64 base[2] {};
    bool done[2] {};
    bool open = false;     // some traced CPU has reached the window and not all have left it
} T;

void UpdateOpen()
{
    bool anyStarted = false, allDone = true;
    for (int i = 0; i < 2; i++)
    {
        if (!(T.cpuMask & (1 << i))) continue;
        u64 pos = T.cycles ? (i ? T.nds->ARM7Timestamp : T.nds->ARM9Timestamp) - T.base[i] : T.count[i];
        if (pos >= T.from) anyStarted = true;
        if (!T.done[i]) allDone = false;
    }
    T.open = anyStarted && !allDone;
}

void OnInsn(ARM* c)
{
    int i = c->Num;
    u64 index = T.count[i]++;
    if (!(T.cpuMask & (1 << i)) || T.done[i]) return;
    u64 ts = i ? T.nds->ARM7Timestamp : T.nds->ARM9Timestamp;
    u64 pos = T.cycles ? ts - T.base[i] : index;
    if (pos >= T.to) { T.done[i] = true; UpdateOpen(); return; }
    if (pos < T.from) return;
    T.open = true;

    bool thumb = c->CPSR & 0x20;
    TraceRecord rec {};
    rec.index = index;
    rec.timestamp = ts;
    rec.pc = c->R[15] - (thumb ? 4 : 8);
    rec.opcode = thumb ? (c->CurInstr & 0xFFFF) : c->CurInstr;
    memcpy(rec.r, c->R, sizeof(rec.r));
    rec.cpsr = c->CPSR;
    rec.cpu = i ? 7 : 9;
    rec.thumb = thumb;
    if (!T.text) { fwrite(&rec, sizeof(rec), 1, T.out); return; }
    fprintf(T.out, "%" PRIu64 " %u %" PRIu64 " %08X %0*X", rec.index, rec.cpu, rec.timestamp, rec.pc,
            thumb ? 4 : 8, rec.opcode);
    for (u32 r : rec.r) fprintf(T.out, " %08X", r);
    fprintf(T.out, " %08X\n", rec.cpsr);
}

void OnEvent(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    if (!T.open) return;
    static const char* const names[] = {"?", "irq_set", "irq_taken", "dma_start", "scheduler", "io_write"};
    fprintf(T.events, "%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%s\t%08X\t%08X\t%08X\t%08X\n",
            T.count[0], T.count[1], PeekSysTimestamp(*T.nds), names[kind], a, b, c, d);
}
}

int CmdTrace(const Options& o)
{
    if (o.to <= o.from) { fprintf(stderr, "refcore: trace needs --from A --to B with A < B\n"); return 2; }
    Machine m;
    std::string err;
    if (!m.Setup(o.cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }

    T.nds = &m.Nds();
    T.from = o.from;
    T.to = o.to;
    T.cycles = o.unitCycles;
    T.text = o.traceText;
    T.cpuMask = o.cpuMask;
    T.base[0] = T.nds->ARM9Timestamp;
    T.base[1] = T.nds->ARM7Timestamp;
    T.out = OpenOutput(o.out);
    if (!T.out) return 1;
    static char iobuf[1 << 20];
    setvbuf(T.out, iobuf, _IOFBF, sizeof(iobuf));
    if (!T.text)
    {
        const char magic[8] = {'R', 'C', 'T', 'R', 'A', 'C', 'E', '1'};
        u32 hdr[2] = {sizeof(TraceRecord), 0};
        fwrite(magic, 8, 1, T.out);
        fwrite(hdr, 8, 1, T.out);
    }
    if (!o.events.empty())
    {
        T.events = OpenOutput(o.events);
        if (!T.events) return 1;
        fputs("# arm9_insns\tarm7_insns\tsys_ts\tkind\ta\tb\tc\td\n", T.events);
        refcore_hooks::Event = OnEvent;
    }
    refcore_hooks::Insn = OnInsn;
    UpdateOpen();

    for (u64 i = 0; i < o.frames && !StopRequested; i++)
    {
        m.RunFrame();
        UpdateOpen();
        bool allDone = true;
        for (int c = 0; c < 2; c++)
            if ((T.cpuMask & (1 << c)) && !T.done[c]) allDone = false;
        if (allDone) break;
    }
    refcore_hooks::Insn = nullptr;
    refcore_hooks::Event = nullptr;

    int rc = 0;
    for (int c = 0; c < 2; c++)
        if ((T.cpuMask & (1 << c)) && !T.done[c])
        {
            fprintf(stderr, "refcore: ARM%d window not finished within --frames %" PRIu64 "\n", c ? 7 : 9, o.frames);
            rc = 3;
        }
    if (ferror(T.out) || (T.out != stdout ? fclose(T.out) : fflush(T.out))) rc = 1;
    if (T.events && (ferror(T.events) || fclose(T.events))) rc = 1;
    return rc;
}

#endif
}
