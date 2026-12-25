// SPDX-License-Identifier: GPL-3.0-or-later
// iovec: register accesses on the reference core, written as a boundary stream
// (tools/refcore/STREAM.md) with the state of the I/O units after each one.
//
//   iovec vectors OUT [SEED]                   constructed sequences
//   iovec state --rom R [--save S] [--state F] OUT  the state a recorded stream starts from
//   iovec bench                                instructions of a register read
//
// The kinds added to the stream's:
//   Reset       a new start; State records for every field follow
//   Ram         a  address in main RAM, b  byte
//   State       a  field number, b c  value (low, high); only changed fields
//   Unknown     the reference logged the access as one it does not handle:
//               a  address, b  value written, c  CPU | write << 1, d  width
//   Pc7         a  the ARM7's R15
//   Lid         a  1 closed, 0 open
//   FrameStart  the lag flag is set
//   Stopped     the console stopped itself; a  the reference's reason
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "ARM.h"
#include "GPU_Soft.h"
#include "NDS.h"
#include "Savestate.h"
#include "machine.h"
#include "stream.h"

namespace refcore_hooks
{
void (*Insn)(melonDS::ARM*) = nullptr;
void (*Event)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Audio)(int16_t, int16_t) = nullptr;
void (*Turn)(uint32_t, bool) = nullptr;
}

using namespace melonDS;
using namespace refcore_hooks;
using refcore::StreamNDS;
using refcore::StreamRec;

namespace
{

enum : u8
{
    Kind_Reset = Kind_Count,
    Kind_Ram,
    Kind_State,
    Kind_Unknown,
    Kind_Pc7,
    Kind_Lid,
    Kind_FrameStart,
    Kind_Stopped,
    Kind_Printed,       // a: the bytes of a raw debug string up to its NUL, as the reference logs it
};
constexpr const char* kOwnKinds = " Reset Ram State Unknown Pc7 Lid FrameStart Stopped Printed";

class Console : public StreamNDS
{
public:
    using StreamNDS::StreamNDS;

    // Members of NDS that only a subclass may reach.
    void Poke(u16 exmem, u16 sync)
    {
        ExMemCnt[0] = ExMemCnt[1] = exmem;
        IPCSync9 = IPCSync7 = sync;
    }
    using NDS::DivDone;
    using NDS::SqrtDone;
    struct Field { std::string name; std::function<u64()> get; };
    std::vector<Field> Fields();
    void ClearMath()
    {
        memset(DivNumerator, 0, sizeof(DivNumerator));
        memset(DivDenominator, 0, sizeof(DivDenominator));
        memset(DivQuotient, 0, sizeof(DivQuotient));
        memset(DivRemainder, 0, sizeof(DivRemainder));
        memset(SqrtVal, 0, sizeof(SqrtVal));
        SqrtRes = 0;
    }
};

// The members of a FIFO as a savestate holds them.
void FifoWords(FIFO<u32, 16>& fifo, u32 (&out)[19])
{
    static u8 buffer[1024];
    Savestate file(buffer, sizeof(buffer), true);
    u32 start = file.Length();
    fifo.DoSavestate(&file);
    memcpy(out, buffer + start, sizeof(out));
}

std::vector<Console::Field> Console::Fields()
{
    std::vector<Field> f;
    auto add = [&f](std::string name, std::function<u64()> get) { f.push_back({std::move(name), std::move(get)}); };
    for (int i = 0; i < 2; i++)
    {
        std::string n = std::to_string(i);
        add("exmemcnt" + n, [this, i] { return ExMemCnt[i]; });
        add("keycnt" + n, [this, i] { return KeyCnt[i]; });
    }
    add("ipcsync0", [this] { return IPCSync9; });
    add("ipcsync1", [this] { return IPCSync7; });
    add("ipccnt0", [this] { return IPCFIFOCnt9; });
    add("ipccnt1", [this] { return IPCFIFOCnt7; });
    for (int i = 0; i < 2; i++)
    {
        FIFO<u32, 16>& fifo = i ? IPCFIFO7 : IPCFIFO9;
        const char* part[3] = {"occupied", "read", "write"};
        for (int w = 0; w < 19; w++)
        {
            std::string name = "fifo" + std::to_string(i) + (w < 3 ? std::string(part[w]) : "e" + std::to_string(w - 3));
            add(name, [&fifo, w] { u32 words[19]; FifoWords(fifo, words); return words[w]; });
        }
    }
    add("postflg9", [this] { return PostFlag9; });
    add("postflg7", [this] { return PostFlag7; });
    add("powcnt1", [this] { return PowerControl9; });
    add("powcnt2", [this] { return PowerControl7; });
    add("biosprot", [this] { return ARM7BIOSProt; });
    add("wifiwaitcnt", [this] { return WifiWaitCnt; });
    add("wramcnt", [this] { return WRAMCnt; });
    auto view = [&add, this](std::string name, MemRegion& r) {
        add(name + "mapped", [&r] { return r.Mem ? 1 : 0; });
        add(name + "base", [this, &r] { return r.Mem ? (u64)(r.Mem - SharedWRAM) : 0; });
        add(name + "mask", [&r] { return r.Mask; });
    };
    view("swram9", SWRAM_ARM9);
    view("swram7", SWRAM_ARM7);
    add("rcnt", [this] { return RCnt; });
    add("keyinput", [this] { return KeyInput; });
    add("lagframe", [this] { return LagFrameFlag; });
    add("divcnt", [this] { return DivCnt; });
    add("sqrtcnt", [this] { return SqrtCnt; });
    auto wide = [](const u32* w) { return w[0] | ((u64)w[1] << 32); };
    add("numer", [this, wide] { return wide(DivNumerator); });
    add("denom", [this, wide] { return wide(DivDenominator); });
    add("result", [this, wide] { return wide(DivQuotient); });
    add("remainder", [this, wide] { return wide(DivRemainder); });
    add("sqrtres", [this] { return SqrtRes; });
    add("sqrtparam", [this, wide] { return wide(SqrtVal); });
    for (int i = 0; i < 4; i++) add("dmafill" + std::to_string(i), [this, i] { return DMA9Fill[i]; });
    add("lastsysclk", [this] { return LastSysClockCycles; });
    // the access times a register write of these units changes
    auto times9 = [&add, this](std::string name, u32 addr) {
        add(name, [this, addr] { u32 v; memcpy(&v, &ARM9MemTimings[addr >> 14][0], 4); return v; });
    };
    auto times7 = [&add, this](std::string name, u32 addr) {
        add(name, [this, addr] { u32 v; memcpy(&v, &ARM7MemTimings[addr >> 15][0], 4); return v; });
    };
    times9("times9_gbarom", 0x08000000);
    times9("times9_gbaram", 0x0A000000);
    times7("times7_gbarom", 0x08000000);
    times7("times7_gbaram", 0x0A000000);
    times7("times7_wifi0", 0x04800000);
    times7("times7_wifi1", 0x04808000);
    return f;
}

struct Writer
{
    FILE* file = nullptr;
    Console* nds = nullptr;
    std::vector<StreamRec> pending;
    std::vector<size_t> open;
    std::vector<Console::Field> fields;
    std::vector<u64> last;
    u64 records = 0;

    void Flush()
    {
        if (fwrite(pending.data(), sizeof(StreamRec), pending.size(), file) != pending.size())
        {
            fprintf(stderr, "iovec: cannot write\n");
            exit(1);
        }
        records += pending.size();
        pending.clear();
    }

    void Note(u8 kind, u32 a = 0, u32 b = 0, u32 c = 0, u32 d = 0)
    {
        pending.push_back(nds->Stack.Record(*nds, (Kind)kind, Tag_Host, a, b, c, d));
        if (open.empty()) Flush();
    }

    void State(bool all)
    {
        for (size_t i = 0; i < fields.size(); i++)
        {
            u64 v = fields[i].get();
            if (!all && v == last[i]) continue;
            last[i] = v;
            Note(Kind_State, (u32)i, (u32)v, (u32)(v >> 32));
        }
    }

    void Start(const std::string& path, Console& console)
    {
        nds = &console;
        file = fopen(path.c_str(), "wb");
        if (!file) { fprintf(stderr, "iovec: cannot write %s\n", path.c_str()); exit(1); }
        fields = console.Fields();
        last.assign(fields.size(), 0);
        std::string names = refcore::StreamNames();
        names.insert(names.find('\n'), kOwnKinds);
        for (size_t i = 0; i < fields.size(); i++) names += (i ? " " : "") + fields[i].name;
        names += "\n";
        refcore::StreamHeader h {{'R', 'C', 'S', 'T', 'R', 'M', '0', '1'}, sizeof(StreamRec), (u32)names.size(), 0};
        fwrite(&h, sizeof(h), 1, file);
        fwrite(names.data(), 1, names.size(), file);
    }

    void Finish()
    {
        if (fclose(file)) { fprintf(stderr, "iovec: cannot write\n"); exit(1); }
    }
} W;

bool OnEnter(Kind kind, Tag to, u32 a, u32 b, u32 c, u32 d)
{
    W.open.push_back(W.pending.size());
    W.pending.push_back(W.nds->Stack.Record(*W.nds, kind, to, a, b, c, d));
    W.nds->Stack.open.push_back(to);
    return false;
}

void OnLeave()
{
    W.nds->Stack.open.pop_back();
    W.open.pop_back();
    if (W.open.empty()) W.Flush();
}

void OnResult(u32 value) { W.pending[W.open.back()].d = value; }

// ---------------------------------------------------------------- the console

struct Gen
{
    Console* nds;
    std::mt19937_64 rng;
    u64 clock = 1000;

    u32 Rand() { return (u32)rng(); }

    // Hooks record only between these two.
    void Listen(bool on)
    {
        Enter = on ? OnEnter : nullptr;
        Leave = on ? OnLeave : nullptr;
        Result = on ? OnResult : nullptr;
    }

    void Reset()
    {
        Listen(false);
        nds->Reset();
        nds->Start();
        Listen(true);
        W.Note(Kind_Reset);
        W.State(true);
    }

    void Tick()
    {
        clock += 1 + Rand() % 5000;
        nds->ARM9Timestamp = clock << nds->ARM9ClockShift | (Rand() & 1);
        nds->ARM7Timestamp = clock + Rand() % 64;
        if (Rand() % 64 == 0) nds->ARM9Timestamp += (u64)Rand() << 20;
    }

    u32 Read(int cpu, u32 width, u32 addr)
    {
        Tick();
        nds->CurCPU = cpu;
        u32 v;
        if (cpu == 0) v = width == 8 ? nds->ARM9Read8(addr) : width == 16 ? nds->ARM9Read16(addr) : nds->ARM9Read32(addr);
        else v = width == 8 ? nds->ARM7Read8(addr) : width == 16 ? nds->ARM7Read16(addr) : nds->ARM7Read32(addr);
        W.State(false);
        return v;
    }

    void Write(int cpu, u32 width, u32 addr, u32 v)
    {
        Tick();
        nds->CurCPU = cpu;
        if (cpu == 0)
        {
            if (width == 8) nds->ARM9Write8(addr, v);
            else if (width == 16) nds->ARM9Write16(addr, v);
            else nds->ARM9Write32(addr, v);
        }
        else
        {
            if (width == 8) nds->ARM7Write8(addr, v);
            else if (width == 16) nds->ARM7Write16(addr, v);
            else nds->ARM7Write32(addr, v);
        }
        W.State(false);
    }

    void W8(int cpu, u32 addr, u32 v) { Write(cpu, 8, addr, v); }
    void W16(int cpu, u32 addr, u32 v) { Write(cpu, 16, addr, v); }
    void W32(int cpu, u32 addr, u32 v) { Write(cpu, 32, addr, v); }

    void Ram(u32 addr, u8 byte)
    {
        if (addr >> 24 == 3) nds->SWRAM_ARM9.Mem[addr & nds->SWRAM_ARM9.Mask] = byte;
        else nds->MainRAM[addr & nds->MainRAMMask] = byte;
        W.Note(Kind_Ram, addr, byte);
    }

    void Keys(u32 mask)
    {
        Tick();
        nds->SetKeyMask(mask);
        W.State(false);
    }

    void Lid(bool closed)
    {
        Tick();
        OnEnter((Kind)Kind_Lid, Tag_Keys, closed, 0, 0, 0);
        nds->SetLidClosed(closed);
        OnLeave();
        W.State(false);
    }

    void Fire(int event)
    {
        Tick();
        OnEnter(Kind_Fire, Tag_Math, event, 0, 0, 0);
        if (event == Event_Div) nds->DivDone(0);
        else nds->SqrtDone(0);
        OnLeave();
        W.State(false);
    }

    void FrameStart()
    {
        nds->LagFrameFlag = true;
        W.Note(Kind_FrameStart);
        W.State(false);
    }

    // The pen is the SPI unit's, but its bit is in EXTKEYIN.
    void Touch(bool down)
    {
        Tick();
        u32 x = down ? Rand() % 256 : 0, y = down ? Rand() % 192 : 0;
        if (down) nds->TouchScreen(x, y);
        else nds->ReleaseScreen();
        W.State(false);
    }

    void Pc7(u32 pc)
    {
        nds->ARM7.R[15] = pc;
        W.Note(Kind_Pc7, pc);
    }

    // ------------------------------------------------------------ every address

    // Queues with a few words, both interrupts armed, so that reads see something.
    void Preamble()
    {
        for (int cpu = 0; cpu < 2; cpu++)
        {
            W32(cpu, 0x04000210, 0xFFFFFFFF);
            W16(cpu, 0x04000208, 1);
            W16(cpu, 0x04000184, 0x8404);
            W16(cpu, 0x04000180, 0x4000 | (Rand() & 0xF00));
        }
        for (int cpu = 0; cpu < 2; cpu++)
            for (int i = 0; i < 3; i++) W32(cpu, 0x04000188, Rand());
        for (u32 a = 0x290; a <= 0x29C; a += 4) W32(0, 0x04000000 + a, Rand() >> (Rand() % 32));
        Fire(Event_Div);
        W32(0, 0x040002B8, Rand());
        Fire(Event_Sqrt);
        for (u32 a = 0xE0; a <= 0xEC; a += 4) W32(0, 0x04000000 + a, Rand());
    }

    u32 Value(u32 width, int which)
    {
        u32 mask = width == 32 ? 0xFFFFFFFF : (1u << width) - 1;
        if (which == 0) return 0;
        if (which == 1) return mask;
        if (which < 2 + (int)width) return 1u << (which - 2);
        return Rand() & mask;
    }

    void Address(int cpu, u32 addr)
    {
        for (u32 width : {8u, 16u, 32u})
        {
            if (addr & (width / 8 - 1)) continue;
            Read(cpu, width, addr);
            for (int i = 0; i < 2 + (int)width + 3; i++)
            {
                u32 v = Value(width, i);
                // a printed string is read from wherever the value points
                if (cpu == 0 && width == 32 && addr >= 0x04FFFA10 && addr <= 0x04FFFA18 && i % 3)
                    v = 0x02000000 | (v & 0xFFF);
                Write(cpu, width, addr, v);
                Read(cpu, width, addr);
            }
        }
    }

    void Sweep()
    {
        const u32 ranges[][2] = {
            {0x04000000, 0x040006B0}, {0x04000FF0, 0x04001080}, {0x04003FF0, 0x04004020},
            {0x040FFFF0, 0x04100020}, {0x047FFFF0, 0x04800000}, {0x04FFF9F0, 0x04FFFA30},
        };
        int since = 0;
        for (int cpu = 0; cpu < 2; cpu++)
            for (auto& r : ranges)
                for (u32 addr = r[0]; addr < r[1]; addr++)
                {
                    if (cpu == 1 && addr >= 0x04800000) continue;
                    if (since++ % 48 == 0) { Reset(); Preamble(); }
                    Pc7(Rand() & 1 ? 0x1000 : 0x02000000);
                    Address(cpu, addr);
                }

        // the rest of the DSi's page: reads there are not reported
        Reset();
        for (int cpu = 0; cpu < 2; cpu++)
            for (u32 addr = 0x04004020; addr < 0x04005010; addr++)
                for (u32 width : {8u, 16u, 32u})
                    if (!(addr & (width / 8 - 1))) Read(cpu, width, addr);

        // no register repeats further up the page
        Reset();
        for (int cpu = 0; cpu < 2; cpu++)
            for (u32 base : {0x04010000u, 0x047F0000u})
                for (u32 off : {0x000u, 0x004u, 0x130u, 0x180u, 0x184u, 0x204u, 0x208u, 0x240u, 0x280u,
                                0x300u, 0x304u, 0x400u, 0x404u, 0x500u, 0x51Cu})
                    for (u32 width : {8u, 16u, 32u})
                    {
                        Read(cpu, width, base + off);
                        Write(cpu, width, base + off, Rand());
                    }
    }

    // ----------------------------------------------------------------- IPC

    void Ipc()
    {
        Reset();
        // IPCSYNC: every value of the written bits against the other side's enable
        for (u32 other : {0u, 0x4000u})
            for (int cpu = 0; cpu < 2; cpu++)
                for (u32 bits = 0; bits < 128; bits++)
                {
                    W16(cpu ^ 1, 0x04000180, other | (Rand() & 0x0F00));
                    u32 v = bits << 8 | (Rand() & 0x80FF);
                    W16(cpu, 0x04000180, v);
                    Read(cpu, 16, 0x04000180);
                    Read(cpu ^ 1, 32, 0x04000180);
                    W8(cpu, 0x04000181, bits);
                    Read(cpu ^ 1, 8, 0x04000180);
                    Read(cpu, 8, 0x04000181);
                    W32(cpu, 0x04000180, Rand());
                    W8(cpu, 0x04000180, Rand());
                }

        // IPCFIFOCNT: every combination of its bits on both sides at each level
        for (u32 level : {0u, 1u, 2u, 15u, 16u})
            for (u32 a = 0; a < 32; a++)
                for (u32 b = 0; b < 32; b++)
                {
                    auto bits = [](u32 n) {
                        return (n & 1 ? 0x0004u : 0) | (n & 2 ? 0x0008u : 0) | (n & 4 ? 0x0400u : 0) |
                               (n & 8 ? 0x4000u : 0) | (n & 16 ? 0x8000u : 0);
                    };
                    if (b % 8 == 0 && a % 4 == 0) Reset();
                    int cpu = (a ^ b) & 1;
                    W16(cpu, 0x04000184, 0x8008);
                    W16(cpu ^ 1, 0x04000184, 0x8008);
                    W16(cpu ^ 1, 0x04000184, bits(b) & ~0x0008u);
                    for (u32 i = 0; i < level; i++) W32(cpu, 0x04000188, Rand());
                    if (!(bits(b) & 0x8000)) Read(cpu ^ 1, 32, 0x04100000);
                    W16(cpu, 0x04000184, bits(a));
                    Read(cpu, 16, 0x04000184);
                    Read(cpu ^ 1, 16, 0x04000184);
                    W32(cpu, 0x04000188, Rand());
                    Read(cpu ^ 1, 32, 0x04100000);
                    Read(cpu, 16, 0x04000184);
                }

        // one queue from empty to past full and back, with the other side's choices
        for (u32 control : {0x8000u, 0x8404u, 0x8004u, 0x8400u, 0x0404u, 0x0000u})
            for (int cpu = 0; cpu < 2; cpu++)
                for (u32 sent : {0u, 1u, 15u, 16u, 17u, 19u})
                {
                    Reset();
                    W16(cpu, 0x04000184, control);
                    W16(cpu ^ 1, 0x04000184, control);
                    W16(cpu, 0x04000210, 0);
                    for (u32 i = 0; i < sent; i++)
                    {
                        if (i % 3 == 0) W8(cpu, 0x04000188, Rand());
                        else if (i % 3 == 1) W16(cpu, 0x04000188, Rand());
                        else W32(cpu, 0x04000188, Rand());
                        Read(cpu, 32, 0x04000184);
                        Read(cpu ^ 1, 16, 0x04000184);
                    }
                    for (u32 i = 0; i < sent + 3; i++)
                    {
                        Read(cpu ^ 1, 32, 0x04100000);
                        Read(cpu ^ 1, 16, 0x04000184);
                        if (i == sent / 2) W16(cpu ^ 1, 0x04000184, control | 0x4000);
                    }
                    // stale slots after a clear
                    W32(cpu, 0x04000188, Rand());
                    W16(cpu, 0x04000184, control | 0x0008);
                    Read(cpu ^ 1, 32, 0x04100000);
                    W16(cpu ^ 1, 0x04000184, 0);
                    Read(cpu ^ 1, 32, 0x04100000);
                }

        // random traffic
        Reset();
        for (int i = 0; i < 40000; i++)
        {
            int cpu = Rand() & 1;
            switch (Rand() % 8)
            {
            case 0: W16(cpu, 0x04000184, (Rand() & 0xC40C) | (Rand() % 4 ? 0x8000 : 0)); break;
            case 1: case 2: case 3: W32(cpu, 0x04000188, Rand()); break;
            case 4: case 5: Read(cpu, 32, 0x04100000); break;
            case 6: Read(cpu, Rand() & 1 ? 16 : 32, 0x04000184); break;
            default: W16(cpu, 0x04000180, Rand()); Read(cpu ^ 1, 16, 0x04000180); break;
            }
        }
    }

    // ------------------------------------------------------- divider and root

    void Operand(u32 addr, u64 v)
    {
        W32(0, addr, (u32)v);
        W32(0, addr + 4, (u32)(v >> 32));
    }

    void Divide(u32 mode, u64 numer, u64 denom)
    {
        W16(0, 0x04000280, mode);
        Operand(0x04000290, numer);
        Operand(0x04000298, denom);
        Fire(Event_Div);
        Read(0, 16, 0x04000280);
        Read(0, 32, 0x040002A0);
        Read(0, 32, 0x040002A4);
        Read(0, 32, 0x040002A8);
        Read(0, 32, 0x040002AC);
    }

    void Root(u32 mode, u64 value)
    {
        W16(0, 0x040002B0, mode);
        Operand(0x040002B8, value);
        Fire(Event_Sqrt);
        Read(0, 32, 0x040002B4);
        Read(0, 16, 0x040002B0);
    }

    u64 Operand64()
    {
        u64 v = rng();
        switch (Rand() % 6)
        {
        case 0: return v;
        case 1: return v >> (Rand() % 64);
        case 2: return (u64)((s64)v >> (Rand() % 64));
        case 3: return v & 0xFFFFFFFF;
        case 4: return (u64)(s64)(s32)(v & 0xFF);
        default: return (v & 0xFFFFFFFF00000000ULL) | (Rand() % 3);
        }
    }

    void Math()
    {
        const u64 edges[] = {
            0, 1, 2, 3, (u64)-1, (u64)-2, (u64)-3, 7, (u64)-7,
            0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0x100000000ULL, 0x1FFFFFFFFULL,
            0xFFFFFFFF00000000ULL, 0xFFFFFFFF7FFFFFFFULL, 0xFFFFFFFF80000000ULL,
            0x7FFFFFFFFFFFFFFFULL, 0x8000000000000000ULL, 0x8000000000000001ULL,
            0x123456789ABCDEFULL,
        };
        Reset();
        // mode 3 and the upper control bits act as the reference has them
        for (u32 mode : {0u, 1u, 2u, 3u, 0xFFFCu, 0x4000u, 0xC001u})
            for (u64 n : edges)
                for (u64 d : edges) Divide(mode, n, d);
        for (int i = 0; i < 6000; i++) Divide(Rand() % 4, Operand64(), Operand64());

        // a restart while busy, and reads while busy
        for (int i = 0; i < 600; i++)
        {
            if (i % 100 == 0) Reset();
            W32(0, 0x04000280, Rand() & 3);
            W32(0, 0x04000290 + 4 * (Rand() % 4), Rand() >> (Rand() % 32));
            Read(0, 16, 0x04000280);
            Read(0, 32, 0x040002A0);
            Read(0, 8, 0x04000281);
            W32(0, 0x04000290 + 4 * (Rand() % 4), Rand() >> (Rand() % 32));
            if (Rand() & 1) Fire(Event_Div);
            Read(0, 32, 0x040002A8);
            W32(0, 0x040002B8 + 4 * (Rand() % 2), Rand());
            Read(0, 16, 0x040002B0);
            Read(0, 32, 0x040002B4);
            W32(0, 0x040002B0, Rand() & 1);
            if (Rand() & 1) Fire(Event_Sqrt);
        }

        std::vector<u64> squares = {0, 1, 2, 3, 4, 8, 9, 0xFFFFFFFF, 0x100000000ULL, 0xFFFFFFFFFFFFFFFFULL,
                                    0x4000000000003039ULL, 0xC000000000000000ULL};
        for (u64 root : {2ULL, 3ULL, 0xFFULL, 0x100ULL, 0x7FFFULL, 0xB504ULL, 0xFFFFULL, 0x10000ULL,
                         0x7FFFFFFFULL, 0x80000000ULL, 0x80000001ULL, 0xB504F333ULL, 0xDDB3D742ULL, 0xFFFFFFFFULL})
            for (s64 off : {-1LL, 0LL, 1LL}) squares.push_back(root * root + off);
        for (u64 base : {0x3FFFFFFFFFFFFFFFULL, 0x4000000000000000ULL, 0x8000000000000000ULL, 0x40000000ULL, 0x80000000ULL})
            for (s64 off = -2; off <= 2; off++) squares.push_back(base + off);
        Reset();
        for (u32 mode : {0u, 1u, 0xFFFEu, 0xFFFFu})
            for (u64 v : squares) Root(mode, v);
        for (int i = 0; i < 6000; i++) Root(Rand() & 1, Operand64());
        for (int i = 0; i < 4000; i++) Root(1, rng() | 0x4000000000000000ULL);
    }

    // ----------------------------------------------------------------- keys

    void KeyIrqs()
    {
        const u32 keys[] = {0xFFF, 0xFFE, 0xFFD, 0xFFC, 0xBFF, 0x7FF, 0x3FF, 0x000, 0xC00, 0x555, 0xAAA, 0x1FF, 0xDFF};
        Reset();
        for (int cpu = 0; cpu < 2; cpu++)
            for (u32 flags : {0x0000u, 0x4000u, 0x8000u, 0xC000u})
                for (u32 mask : {0x000u, 0x001u, 0x003u, 0x200u, 0x300u, 0x3FFu})
                {
                    W16(cpu, 0x04000132, flags | mask);
                    W16(cpu ^ 1, 0x04000132, 0);
                    for (u32 from : {0xFFFu, 0xFFEu, 0xFFCu, 0xC00u, 0xDFFu})
                        for (u32 to : keys)
                        {
                            Keys(from);
                            W32(cpu, 0x04000214, 0xFFFFFFFF);
                            Keys(to);
                        }
                }
        for (int i = 0; i < 6000; i++)
        {
            if (i % 500 == 0) Reset();
            int cpu = Rand() & 1;
            switch (Rand() % 9)
            {
            case 0: W16(cpu, 0x04000132, Rand() % 2 ? Rand() : (0xC000 & Rand()) | (Rand() & 3)); break;
            case 1: W8(cpu, 0x04000132 + (Rand() & 1), Rand()); break;
            case 2: W32(cpu, 0x04000130, Rand()); break;
            case 3: Keys(Rand() % 2 ? Rand() : 0xFFF ^ (1u << (Rand() % 12))); break;
            case 4: Lid(Rand() & 1); break;
            case 5: FrameStart(); break;
            case 6: Read(cpu, 8, 0x04000130 + Rand() % 8); break;
            case 7: Read(cpu, 16, 0x04000130 + 2 * (Rand() % 4)); break;
            default: Read(cpu, 32, 0x04000130 + 4 * (Rand() % 2)); break;
            }
            W32(cpu, 0x04000214, Rand());
        }
        // each read that does and does not clear the lag flag
        for (int cpu = 0; cpu < 2; cpu++)
            for (u32 width : {8u, 16u, 32u})
                for (u32 addr = 0x0400012C; addr < 0x04000138; addr += width / 8)
                {
                    FrameStart();
                    Read(cpu, width, addr);
                }
        Lid(false);
        Lid(false);
        Lid(true);
        Read(1, 16, 0x04000136);
        Lid(false);
        // the keys and the lid leave the pen's bit alone
        for (bool down : {true, false})
        {
            Touch(down);
            for (u32 mask : keys)
            {
                Keys(mask);
                Read(1, 16, 0x04000136);
            }
            Lid(true);
            Read(1, 32, 0x04000134);
            Lid(false);
        }
    }

    // ------------------------------------------- memory, power and boot flags

    void Control()
    {
        // EXMEMCNT: the bits each CPU may write and what the ARM7 sees of the ARM9's
        Reset();
        for (u32 bit = 0; bit < 16; bit++)
        {
            W16(0, 0x04000204, 1u << bit);
            Read(1, 16, 0x04000204);
            W16(1, 0x04000204, 1u << bit);
            Read(0, 16, 0x04000204);
            Read(1, 16, 0x04000204);
            W16(0, 0x04000204, ~(1u << bit));
            W16(1, 0x04000204, ~(1u << bit));
            Read(0, 16, 0x04000204);
            Read(1, 16, 0x04000204);
        }
        for (u32 v = 0; v < 256; v++)
        {
            W16(0, 0x04000204, v);
            Read(1, 16, 0x04000204);
            W16(1, 0x04000204, ~v);
            Read(1, 16, 0x04000204);
            W16(0, 0x04000204, 0x0800 | v);
        }
        for (int i = 0; i < 3000; i++)
        {
            W16(Rand() & 1, 0x04000204, Rand());
            Read(Rand() & 1, 16, 0x04000204);
        }

        // WRAMCNT through every width that holds it
        Reset();
        for (u32 v = 0; v < 256; v++)
        {
            W8(0, 0x04000247, v);
            Read(0, 8, 0x04000247);
            Read(1, 8, 0x04000241);
            W16(0, 0x04000246, (v ^ 1) << 8 | (Rand() & 0xFF));
            Read(0, 16, 0x04000246);
            W32(0, 0x04000244, (v ^ 2) << 24 | (Rand() & 0xFFFFFF));
            Read(0, 32, 0x04000244);
            Read(1, 16, 0x04000240);
        }
        for (int i = 0; i < 500; i++)
        {
            u32 addr = 0x04000240 + Rand() % 12;
            u32 width = 8u << (Rand() % 3);
            addr &= ~(width / 8 - 1);
            W32(0, 0x04000240 + 4 * (Rand() % 3), Rand());
            Write(0, width, addr, Rand());
            Read(0, width, addr);
        }

        // POWCNT1, POWCNT2, WIFIWAITCNT and the ARM7's BIOSPROT
        Reset();
        for (u32 v = 0; v < 64; v++)
        {
            W16(1, 0x04000304, v & 3);
            W16(1, 0x04000206, v);
            Read(1, 16, 0x04000206);
            W16(1, 0x04000206, v);
            W16(1, 0x04000304, (v >> 2) & 3);
            Read(1, 16, 0x04000206);
            W32(1, 0x04000304, v & 3);
            W16(1, 0x04000206, ~v);
            Read(1, 32, 0x04000304);
            W16(0, 0x04000304, Rand());
            W32(0, 0x04000304, Rand());
            Read(0, 16, 0x04000304);
        }
        for (u32 first : {0u, 1u, 2u, 0x1204u, 0xFFFFu})
            for (u32 width : {16u, 32u})
            {
                Reset();
                Write(1, width, 0x04000308, first);
                Read(1, 32, 0x04000308);
                Write(1, width, 0x04000308, 0x5678);
                Read(1, 16, 0x04000308);
            }

        // POSTFLG: bit 0 sticks, and the ARM7 may set it only from its BIOS
        for (u32 pc : {0u, 0x3FFCu, 0x3FFEu, 0x3FFFu, 0x4000u, 0x4001u, 0x02000000u, 0xFFFF0000u})
            for (u32 width : {8u, 16u})
            {
                Reset();
                Pc7(pc);
                for (u32 v : {2u, 0u, 1u, 0u, 2u, 3u})
                {
                    Write(0, width, 0x04000300, v);
                    Read(0, width, 0x04000300);
                    Write(1, width, 0x04000300, v);
                    Read(1, width, 0x04000300);
                }
            }

        // HALTCNT: every value
        for (u32 v = 0; v < 256; v++)
        {
            if (v % 32 == 0) Reset();
            W8(1, 0x04000301, v);
        }

        // RCNT
        Reset();
        for (int i = 0; i < 300; i++)
        {
            u32 width = 8u << (Rand() % 3);
            u32 addr = 0x04000134 + (width == 32 ? 0 : width == 16 ? 0 : Rand() % 2);
            Write(1, width, addr, Rand());
            Read(1, width, addr);
            Read(1, 32, 0x04000134);
            if (i % 40 == 0) Keys(Rand());
        }
    }

    // Bits that a reset sets otherwise, or that no write reaches, as a savestate may
    // bring them. None of them times anything.
    void Loaded()
    {
        for (u16 exmem : {0x0000, 0x2000, 0x4000})
            for (u16 sync : {0x00F0, 0xB000, 0xB0F0})
            {
                Reset();
                nds->Poke(exmem, sync);
                W.Note(Kind_Reset);
                W.State(true);
                for (int cpu = 0; cpu < 2; cpu++)
                {
                    W16(cpu, 0x04000204, Rand());
                    Read(0, 16, 0x04000204);
                    Read(1, 16, 0x04000204);
                    W16(cpu, 0x04000180, Rand());
                    Read(cpu, 16, 0x04000180);
                    Read(cpu ^ 1, 16, 0x04000180);
                }
            }
    }

    // ------------------------------------------------------- debug registers

    void Text(u32 at, const std::string& s)
    {
        for (size_t i = 0; i <= s.size(); i++) Ram(at + (u32)i, (u8)s.c_str()[i]);
    }

    void Print(u32 reg, u32 addr)
    {
        W32(0, reg, addr);
        Read(0, 32, 0x04FFFA20);
    }

    void Debug()
    {
        Reset();
        const u32 at = 0x02000100;
        std::vector<std::string> texts = {
            "", "plain", "%", "%%", "%r0%", "%r15%", "%sp%%lr%%pc%", "%frame% %scanline% %totalclks%",
            "%lastclks%", "%zeroclks%", "a%zeroclks%b", "%lastclks", "%lastclksx%", "%last%", "%rlastclks%",
            "%123456789012345%lastclks%", "%zeroclks123456%", std::string("%zero\0clks%", 11),
            // one wrong byte in the second half
            "%zeroXlks%", "%zerocXks%", "%zeroclXs%", "%lastXlks%", "%lastcXks%", "%lastclXs%",
        };
        // the command ends at the 119th, 120th or 121st byte of the string
        for (int pad = 105; pad <= 122; pad++) texts.push_back(std::string(pad, 'x') + "%zeroclks%");
        for (int pad = 105; pad <= 122; pad++) texts.push_back(std::string(pad, 'x') + "%lastclks%");
        // a command name of 12 to 17 bytes before a command that is or is not one of its own
        for (int n = 12; n <= 17; n++)
            texts.push_back("%" + std::string(n, '0') + "%zeroclks%");
        for (const std::string& s : texts)
        {
            Text(at, s);
            // byte 0 ends the string, so give the byte after it a command too
            for (u32 reg : {0x04FFFA14u, 0x04FFFA18u, 0x04FFFA10u})
            {
                Print(reg, at);
                Print(reg, at);
            }
        }
        // a string that runs through registers whose reads change state
        for (u32 addr : {0x04000130u, 0x0400012Fu, 0x0400012Du, 0x04000131u, 0x04000180u, 0x040002A0u})
        {
            W32(0, 0x04000290, 0x41414141);
            Fire(Event_Div);
            FrameStart();
            Print(0x04FFFA14, addr);
            FrameStart();
            Print(0x04FFFA10, addr);
        }
        // formatted strings that run from shared RAM into the registers, so that the calls
        // show where the 120th byte is read
        for (u32 addr = 0x03FFFF80; addr < 0x04000000; addr++) Ram(addr, 'x');
        W32(0, 0x04000000, 0x41414141);
        for (u32 before : {118, 119, 120, 121}) Print(0x04FFFA14, 0x04000000 - before);
        // the top of the address space, where a string ends at its first byte
        for (u32 reg : {0x04FFFA14u, 0x04FFFA18u, 0x04FFFA10u})
            for (u32 addr : {0xFFFFFFFFu, 0xFFFFFFFEu}) Print(reg, addr);
        // raw strings around the 1023 bytes that are read
        for (int length : {1021, 1022, 1023, 1024})
        {
            Text(at, std::string(length, 'x'));
            Print(0x04FFFA10, at);
        }
        for (int i = 0; i < 2000; i++)
        {
            u32 base = 0x02000400 + Rand() % 0x100;
            std::string s;
            const char* words[] = {"%", "zeroclks", "lastclks", "r", "0", "x", "abcdefghijklmnop"};
            for (int n = Rand() % 40; n > 0; n--) s += words[Rand() % 7];
            Text(base, s);
            Print(Rand() & 1 ? 0x04FFFA14 : 0x04FFFA18, base);
        }
        for (int i = 0; i < 16; i++)
        {
            Read(0, 8, 0x04FFFA00 + i);
            W8(0, 0x04FFFA1C, i);
        }
        for (int i = 0; i < 200; i++)
        {
            Read(0, 32, 0x04FFFA20);
            Read(0, 32, 0x04FFFA24);
        }
    }
};

/// A console after reset, with the software renderer.
std::unique_ptr<Console> MakeConsole()
{
    NDSArgs args;
    args.JIT = std::nullopt;
    auto console = std::make_unique<Console>(std::move(args));
    NDS::Current = console.get();
    console->Reset();
    console->SetRenderer(std::make_unique<SoftRenderer>(*console));
    RendererSettings rs {};
    rs.ScaleFactor = 1;
    rs.Threaded = false;
    console->GetRenderer().SetRenderSettings(rs);
    console->Reset();
    console->ClearMath();
    return console;
}

int Vectors(const std::string& out, u64 seed)
{
    auto console = MakeConsole();
    W.Start(out, *console);
    Gen g {console.get(), std::mt19937_64(seed)};
    g.Sweep();
    g.Ipc();
    g.Math();
    g.KeyIrqs();
    g.Control();
    g.Loaded();
    g.Debug();
    g.Listen(false);
    W.Finish();
    printf("iovec: seed %llu, %llu records\n", (unsigned long long)seed, (unsigned long long)W.records);
    return 0;
}

int State(const refcore::Config& base, const std::string& out)
{
    refcore::Config cfg = base;
    cfg.makeConsole = refcore::MakeStreamConsole;
    refcore::Machine machine;
    std::string err;
    if (!machine.Setup(cfg, err)) { fprintf(stderr, "iovec: %s\n", err.c_str()); return 1; }
    // Console adds no members to StreamNDS
    static_assert(sizeof(Console) == sizeof(StreamNDS));
    Console& console = static_cast<Console&>(machine.Nds());
    W.Start(out, console);
    W.Note(Kind_Reset);
    W.State(true);
    W.Finish();
    return 0;
}

/// Instructions of one read of each register run.py's --bench counts, less those of the
/// loop around it.
int Bench()
{
    constexpr u64 kReads = 10000000;
    perf_event_attr attr {};
    attr.type = PERF_TYPE_HARDWARE;
    attr.size = sizeof(attr);
    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    int fd = static_cast<int>(syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0));
    if (fd < 0) { fprintf(stderr, "iovec: no instruction counter\n"); return 1; }
    auto now = [&] { u64 v = 0; return read(fd, &v, 8) == 8 ? v : 0; };

    auto console = MakeConsole();
    volatile u32 sum = 0;
    struct Register { u32 cpu, width, addr; };
    constexpr Register registers[] = {
        {0, 16, 0x04000180}, {1, 16, 0x04000180}, {0, 16, 0x04000184}, {1, 16, 0x04000184},
        {0, 16, 0x04000006}, {1, 16, 0x04000006}, {0, 32, 0x04000214}, {1, 32, 0x04000214},
        {0, 16, 0x04000130}, {0, 16, 0x04000280}, {0, 32, 0x040002A0},
    };
    for (const Register& r : registers)
    {
        volatile u32 addr = r.addr;
        u64 start = now();
        for (u64 i = 0; i < kReads; i++) sum = sum + addr;
        u64 empty = now() - start;
        start = now();
        for (u64 i = 0; i < kReads; i++)
        {
            u32 at = addr;
            if (r.cpu == 0) sum = sum + (r.width == 16 ? console->ARM9IORead16(at) : console->ARM9IORead32(at));
            else            sum = sum + (r.width == 16 ? console->ARM7IORead16(at) : console->ARM7IORead32(at));
        }
        u64 total = now() - start;
        u64 tenths = (total - empty) / (kReads / 10);
        printf("%u %u %u %llu.%llu\n", r.cpu, r.width, r.addr,
               (unsigned long long)(tenths / 10), (unsigned long long)(tenths % 10));
    }
    return 0;
}

} // namespace

// The core's log: its lines name the accesses it does not handle, and hold the debug strings.
extern "C" void __wrap__ZN7melonDS8Platform3LogENS0_8LogLevelEPKcz(int, const char* format, ...)
{
    if (!W.nds || W.open.empty()) return;
    va_list args;
    va_start(args, format);
    if (!strncmp(format, "unknown ARM", 11))
    {
        // "unknown ARM9 IO write8 %08X %02X %08X\n": the CPU, the way, the width, then the
        // address and, for a write, the value
        u32 cpu = format[11] == '7';
        bool write = format[16] == 'w';
        u32 width = strtoul(format + (write ? 21 : 20), nullptr, 10);
        u32 addr = va_arg(args, u32);
        u32 value = write ? va_arg(args, u32) : 0;
        W.Note(Kind_Unknown, addr, value, cpu | write << 1, width);
    }
    else if (W.pending[W.open.back()].a == 0x04FFFA10 && !strcmp(format, "%s"))
        W.Note(Kind_Printed, (u32)strlen(va_arg(args, const char*)));
    va_end(args);
}

extern "C" void __wrap__ZN7melonDS8Platform10SignalStopENS0_10StopReasonEPv(int reason, void*)
{
    if (W.nds && !W.open.empty()) W.Note(Kind_Stopped, reason);
}

int main(int argc, char** argv)
{
    std::string command = argc > 1 ? argv[1] : "";
    if (command == "vectors" && (argc == 3 || argc == 4))
        return Vectors(argv[2], argc == 4 ? strtoull(argv[3], nullptr, 0) : 1);
    if (command == "state" && argc > 3)
    {
        refcore::Config cfg;
        for (int i = 2; i + 1 < argc - 1; i += 2)
        {
            std::string flag = argv[i];
            if (flag == "--rom") cfg.rom = argv[i + 1];
            else if (flag == "--save") cfg.save = argv[i + 1];
            else if (flag == "--state") cfg.state = argv[i + 1];
            else { fprintf(stderr, "iovec: unknown flag %s\n", flag.c_str()); return 2; }
        }
        return State(cfg, argv[argc - 1]);
    }
    if (command == "bench" && argc == 2) return Bench();
    fprintf(stderr, "usage: iovec vectors OUT [SEED]\n"
                    "       iovec bench\n"
                    "       iovec state --rom R [--save S] [--state F] OUT\n");
    return 2;
}
