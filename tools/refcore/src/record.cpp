// SPDX-License-Identifier: GPL-3.0-or-later
// Per-frame records (`run`) and full memory dumps (`dumpstate`).
#include "commands.h"
#include "oracle.h"
#include "stream.h"

#include <cinttypes>
#include <cstring>

#include <sys/stat.h>

#include "DMA.h"
#include "GPU.h"
#include "NDS.h"
#include "Savestate.h"
#include "SPU.h"
#include "peek.h"
#include "xxhash/xxhash.h"

using namespace melonDS;

namespace refcore
{

enum HashGroup : u32
{
    H_CPU = 1 << 0, H_MAINRAM = 1 << 1, H_SWRAM = 1 << 2, H_WRAM7 = 1 << 3,
    H_ITCM = 1 << 4, H_DTCM = 1 << 5, H_VRAM = 1 << 6, H_PALETTE = 1 << 7,
    H_OAM = 1 << 8, H_IO = 1 << 9, H_FB = 1 << 10, H_AUDIO = 1 << 11,
    H_AUDIORAW = 1 << 12, H_STATE = 1 << 13, H_UNSAVED = 1 << 14,
    H_EVENTS = 1 << 15, H_INSNS = 1 << 16,
};

static const struct { const char* name; u32 bit; } kGroups[] = {
    {"cpu", H_CPU}, {"mainram", H_MAINRAM}, {"swram", H_SWRAM}, {"wram7", H_WRAM7},
    {"itcm", H_ITCM}, {"dtcm", H_DTCM}, {"vram", H_VRAM}, {"palette", H_PALETTE},
    {"oam", H_OAM}, {"io", H_IO}, {"fb", H_FB}, {"audio", H_AUDIO},
    {"audioraw", H_AUDIORAW}, {"state", H_STATE}, {"unsaved", H_UNSAVED},
    {"events", H_EVENTS}, {"insns", H_INSNS},
};

FILE* OpenOutput(const std::string& path)
{
    if (path.empty()) return stdout;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) fprintf(stderr, "refcore: cannot write %s\n", path.c_str());
    return f;
}

std::string HexHash(u64 h)
{
    char b[17];
    snprintf(b, sizeof(b), "%016" PRIx64, h);
    return b;
}

static u64 Hash(const void* p, size_t n) { return XXH64(p, n, 0); }

// "all" is everything except state, events and insns, which cost time (see README).
static bool ParseGroups(const std::string& list, u32& mask)
{
    mask = 0;
    size_t pos = 0;
    while (pos <= list.size())
    {
        size_t end = list.find(',', pos);
        if (end == std::string::npos) end = list.size();
        std::string item = list.substr(pos, end - pos);
        pos = end + 1;
        if (item == "none") continue;
        if (item == "all")
        {
            mask |= (H_STATE - 1) | H_UNSAVED;
#ifndef REFCORE_HOOKS
            mask &= ~H_AUDIORAW;
#endif
            continue;
        }
        bool found = false;
        for (auto& g : kGroups)
            if (item == g.name) { mask |= g.bit; found = true; }
        if (!found) { fprintf(stderr, "refcore: unknown hash group '%s'\n", item.c_str()); return false; }
    }
#ifndef REFCORE_HOOKS
    if (mask & (H_AUDIORAW | H_EVENTS | H_INSNS))
    {
        fprintf(stderr, "refcore: audioraw, events and insns need a REFCORE_HOOKS=ON build\n");
        return false;
    }
#endif
    return true;
}

struct IoReg { u8 cpu; u8 width; u32 addr; };

// Registers read through the core's own IO read path. Only registers whose
// read has no side effect are listed; others come from members below.
static std::vector<IoReg> IoList()
{
    std::vector<IoReg> r;
    auto add = [&](int cpu, int width, u32 addr) { r.push_back({(u8)cpu, (u8)width, addr}); };
    for (u32 base : {0x04000000u, 0x04001000u})
    {
        add(0, 32, base);                                  // DISPCNT
        for (u32 off : {0x08, 0x0A, 0x0C, 0x0E, 0x48, 0x4A, 0x50, 0x52, 0x6C})
            add(0, 16, base + off);                        // BGxCNT, window, blend, brightness
    }
    add(0, 16, 0x04000004); add(0, 16, 0x04000006);        // DISPSTAT, VCOUNT
    add(0, 16, 0x04000060); add(0, 32, 0x04000064);        // DISP3DCNT, DISPCAPCNT
    for (int cpu = 0; cpu < 2; cpu++)
    {
        for (u32 a = 0x040000B0; a < 0x040000E0; a += 4) add(cpu, 32, a);  // DMA 0-3
        add(cpu, 16, 0x04000132);                          // KEYCNT
        add(cpu, 16, 0x04000180); add(cpu, 16, 0x04000184);// IPCSYNC, IPCFIFOCNT
        add(cpu, 16, 0x04000204);                          // EXMEMCNT
        add(cpu, 16, 0x04000300); add(cpu, 16, 0x04000304);// POSTFLG, POWCNT
    }
    for (u32 a = 0x040000E0; a < 0x040000F0; a += 4) add(0, 32, a);        // DMA fill
    for (u32 a = 0x04000240; a < 0x0400024A; a += 2) add(0, 16, a);        // VRAMCNT, WRAMCNT
    add(0, 16, 0x04000280);                                                // DIVCNT
    for (u32 a = 0x04000290; a < 0x040002B0; a += 4) add(0, 32, a);        // DIV operands, results
    add(0, 16, 0x040002B0);                                                // SQRTCNT
    for (u32 a = 0x040002B4; a < 0x040002C0; a += 4) add(0, 32, a);        // SQRT result, value
    add(1, 16, 0x04000004); add(1, 16, 0x04000134);        // DISPSTAT (ARM7), RCNT
    for (u32 c = 0; c < 16; c++) add(1, 32, 0x04000400 + c * 16);          // SOUNDxCNT
    add(1, 16, 0x04000500); add(1, 16, 0x04000504); add(1, 16, 0x04000508);
    return r;
}

struct IoValue { std::string name; u32 value; };

static void CollectIO(NDS& nds, std::vector<u32>& values, std::vector<std::string>* names)
{
    static const std::vector<IoReg> list = IoList();
    values.clear();
    char b[64];
    auto put = [&](const char* fmt, auto a, auto c, u32 v)
    {
        values.push_back(v);
        if (names) { snprintf(b, sizeof(b), fmt, a, c); names->push_back(b); }
    };
    for (const IoReg& r : list)
    {
        u32 v;
        if (r.width == 16) v = r.cpu ? nds.ARM7IORead16(r.addr) : nds.ARM9IORead16(r.addr);
        else v = r.cpu ? nds.ARM7IORead32(r.addr) : nds.ARM9IORead32(r.addr);
        put("arm%u:%08X", r.cpu ? 7u : 9u, r.addr, v);
    }
    // Members: reading these registers through IO would change emulator state.
    for (unsigned c = 0; c < 2; c++)
    {
        unsigned cpu = c ? 7 : 9;
        put("arm%u:%s", cpu, "IME", nds.IME[c]);
        put("arm%u:%s", cpu, "IE", nds.IE[c]);
        put("arm%u:%s", cpu, "IF", nds.IF[c]);
    }
    put("%s%s", "KEYINPUT", "", nds.KeyInput);
    put("%s%s", "CPUSTOP", "", nds.CPUStop);
    for (unsigned t = 0; t < 8; t++)
    {
        put("TIMER%u:%s", t, "RELOAD", nds.Timers[t].Reload);
        put("TIMER%u:%s", t, "CNT", nds.Timers[t].Cnt);
        put("TIMER%u:%s", t, "COUNTER", nds.Timers[t].Counter);
    }
}

struct Region { const char* name; const u8* data; size_t size; };

static std::vector<Region> Regions(NDS& nds, u32 group)
{
    switch (group)
    {
    case H_MAINRAM: return {{"mainram", nds.MainRAM, (size_t)nds.MainRAMMask + 1}};
    case H_SWRAM:   return {{"swram", nds.SharedWRAM, nds.SharedWRAMSize}};
    case H_WRAM7:   return {{"wram7", nds.ARM7WRAM, nds.ARM7WRAMSize}};
    case H_ITCM:    return {{"itcm", nds.ARM9.ITCM, ITCMPhysicalSize}};
    case H_DTCM:    return {{"dtcm", nds.ARM9.DTCM, DTCMPhysicalSize}};
    case H_PALETTE: return {{"palette", nds.GPU.Palette, sizeof(nds.GPU.Palette)}};
    case H_OAM:     return {{"oam", nds.GPU.OAM, sizeof(nds.GPU.OAM)}};
    case H_VRAM:
    {
        GPU& g = nds.GPU;
        return {{"vram_a", g.VRAM_A, sizeof(g.VRAM_A)}, {"vram_b", g.VRAM_B, sizeof(g.VRAM_B)},
                {"vram_c", g.VRAM_C, sizeof(g.VRAM_C)}, {"vram_d", g.VRAM_D, sizeof(g.VRAM_D)},
                {"vram_e", g.VRAM_E, sizeof(g.VRAM_E)}, {"vram_f", g.VRAM_F, sizeof(g.VRAM_F)},
                {"vram_g", g.VRAM_G, sizeof(g.VRAM_G)}, {"vram_h", g.VRAM_H, sizeof(g.VRAM_H)},
                {"vram_i", g.VRAM_I, sizeof(g.VRAM_I)}};
    }
    case H_FB:
    {
        void *top = nullptr, *bottom = nullptr;
        if (!nds.GPU.GetFramebuffers(&top, &bottom) || !top || !bottom) return {};
        return {{"fb_top", (const u8*)top, 256 * 192 * 4}, {"fb_bottom", (const u8*)bottom, 256 * 192 * 4}};
    }
    }
    return {};
}

static u64 HashRegions(const std::vector<Region>& r)
{
    XXH64_state_t* st = XXH64_createState();
    XXH64_reset(st, 0);
    for (const Region& x : r) XXH64_update(st, x.data, x.size);
    u64 h = XXH64_digest(st);
    XXH64_freeState(st);
    return h;
}

// State that savestates do not carry but that a later frame can read: the
// divider and square-root registers, the key register, the specular
// reciprocal table and the firmware image.
static u64 HashUnsaved(NDS& nds)
{
    XXH64_state_t* st = XXH64_createState();
    XXH64_reset(st, 0);
    NdsPeek::HashMathRegisters(nds, st);
    const Firmware& fw = nds.GetFirmware();
    XXH64_update(st, fw.Buffer(), fw.Length());
    u64 h = XXH64_digest(st);
    XXH64_freeState(st);
    return h;
}

static void CpuRegs(const ARM& c, u64& regs, u64& bank)
{
    u32 r[17];
    memcpy(r, c.R, sizeof(c.R));
    r[16] = c.CPSR;
    regs = Hash(r, sizeof(r));
    u32 b[8 + 3 * 4];
    memcpy(b, c.R_FIQ, 8 * 4);
    memcpy(b + 8, c.R_SVC, 3 * 4);
    memcpy(b + 11, c.R_ABT, 3 * 4);
    memcpy(b + 14, c.R_IRQ, 3 * 4);
    memcpy(b + 17, c.R_UND, 3 * 4);
    bank = Hash(b, sizeof(b));
}

static bool WriteFile(const std::string& path, const void* data, size_t n);

// Each 3D command FIFO entry is a 32-bit parameter, a command byte and three
// bytes of padding that carry whatever was on the stack. Savestates copy the
// entries raw, so identical runs would write different bytes. The padding is
// never read, so it is zeroed before saving. The FIFOs are private members;
// an explicit template instantiation is allowed to name them.
template <auto Member, typename Tag> struct Expose { friend auto PrivateMember(Tag) { return Member; } };
struct CmdFifoTag { friend auto PrivateMember(CmdFifoTag); };
struct CmdPipeTag { friend auto PrivateMember(CmdPipeTag); };
struct CmdStallTag { friend auto PrivateMember(CmdStallTag); };
template struct Expose<&GPU3D::CmdFIFO, CmdFifoTag>;
template struct Expose<&GPU3D::CmdPIPE, CmdPipeTag>;
template struct Expose<&GPU3D::CmdStallQueue, CmdStallTag>;

template <typename Fifo> static void ClearFifoPadding(Fifo& fifo, int entries)
{
    // Entries is the first member of melonDS::FIFO, 8 bytes per entry.
    auto* bytes = reinterpret_cast<u8*>(&fifo);
    for (int i = 0; i < entries; i++) memset(bytes + i * 8 + 5, 0, 3);
}

static bool SaveStateToBuffer(NDS& nds, std::vector<u8>& buf, u32& len)
{
    GPU3D& gpu3d = nds.GPU.GPU3D;
    ClearFifoPadding(gpu3d.*PrivateMember(CmdFifoTag{}), 256);
    ClearFifoPadding(gpu3d.*PrivateMember(CmdPipeTag{}), 4);
    ClearFifoPadding(gpu3d.*PrivateMember(CmdStallTag{}), 64);
    buf.resize(Savestate::DEFAULT_SIZE);
    Savestate st(buf.data(), buf.size(), true);
    if (!nds.DoSavestate(&st) || st.Error) return false;
    st.Finish();
    len = st.Length();
    return true;
}

void PrintCpuColumns(FILE* out, NDS& nds)
{
    for (ARM* c : {(ARM*)&nds.ARM9, (ARM*)&nds.ARM7})
    {
        u64 regs, bank;
        CpuRegs(*c, regs, bank);
        fprintf(out, "\t%08X\t%08X\t%016" PRIx64 "\t%016" PRIx64, c->R[15], c->CPSR, regs, bank);
    }
}

void PrintRamColumns(FILE* out, NDS& nds)
{
    for (u32 g : {H_MAINRAM, H_SWRAM, H_WRAM7, H_ITCM, H_DTCM})
        fprintf(out, "\t%016" PRIx64, HashRegions(Regions(nds, g)));
}

int CmdRun(const Options& o)
{
    u32 mask;
    if (!ParseGroups(o.hash, mask)) return 2;
    Config cfg = o.cfg;
    if (!o.oracle.empty())
    {
#ifndef REFCORE_HOOKS
        fprintf(stderr, "refcore: --oracle needs a REFCORE_HOOKS=ON build\n");
        return 2;
#endif
        if (o.oracleFrom >= o.frames) { fprintf(stderr, "refcore: --oracle-from must be below --frames\n"); return 2; }
        cfg.makeConsole = MakeRecordConsole;
    }
    if (!o.stream.empty())
    {
#ifndef REFCORE_HOOKS
        fprintf(stderr, "refcore: --stream needs a REFCORE_HOOKS=ON build\n");
        return 2;
#endif
        if (!o.oracle.empty()) { fprintf(stderr, "refcore: record --stream and --oracle in separate runs\n"); return 2; }
        // a savestate does not hold all that the picture records show
        if (o.streamFrom && o.pictures) { fprintf(stderr, "refcore: --stream-from needs --no-picture-records\n"); return 2; }
        // the render thread would record its lines while the main thread records
        if (o.cfg.threaded3d) { fprintf(stderr, "refcore: --stream cannot record with --threaded-3d\n"); return 2; }
        if (o.streamFrom >= o.frames) { fprintf(stderr, "refcore: --stream-from must be below --frames\n"); return 2; }
        cfg.makeConsole = MakeStreamConsole;
    }
    Machine m;
    std::string err;
    if (!m.Setup(cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
    if ((mask & H_STATE) && o.cfg.threaded3d)
    {
        fprintf(stderr, "refcore: the state hash cannot be combined with --threaded-3d\n");
        return 2;
    }
    FILE* out = OpenOutput(o.out);
    if (!out) return 1;
    static char iobuf[1 << 20];
    setvbuf(out, iobuf, _IOFBF, sizeof(iobuf));
    if (mask & H_AUDIORAW) EnableRawAudio();
    // The recorder counts instructions through the same hook as the insns hash.
    bool countInsns = (mask & H_INSNS) || !o.oracle.empty();
    if ((mask & H_EVENTS) || countInsns) EnableFrameHashes(m.Nds(), mask & H_EVENTS, countInsns);

    fprintf(out, "# judge-run v1\n# firmware_sha256 %s\n# start %s\n",
            m.FirmwareSha256.c_str(), m.UnsavedAtStart.c_str());
    fputs("frame\tnds_frame\tlag\tlines\tarm9_ts\tarm7_ts\tsys_ts", out);
    if (mask & H_CPU) fputs("\tarm9_r15\tarm9_cpsr\tarm9_regs\tarm9_bank\tarm7_r15\tarm7_cpsr\tarm7_regs\tarm7_bank", out);
    for (auto& g : kGroups)
    {
        if (!(mask & g.bit) || g.bit == H_CPU) continue;
        if (g.bit == H_FB) fputs("\tfb_top\tfb_bottom", out);
        else if (g.bit == H_AUDIO) fputs("\taudio_n\taudio", out);
        else if (g.bit == H_AUDIORAW) fputs("\taudioraw_n\taudioraw", out);
        else if (g.bit == H_EVENTS) fputs("\tevents_n\tevents", out);
        else if (g.bit == H_INSNS) fputs("\tarm9_insns_n\tarm9_insns\tarm7_insns_n\tarm7_insns", out);
        else fprintf(out, "\t%s", g.name);
    }
    fputc('\n', out);

    std::vector<u32> io;
    std::vector<u8> statebuf;
    NDS& nds = m.Nds();
    for (u64 i = 0; i < o.frames && !StopRequested; i++)
    {
        RawAudio.clear();
        ResetFrameHashes();
        if (!o.oracle.empty() && i == o.oracleFrom)
        {
            // Before the log opens: the replay starts from this state.
            if (!o.oracleStart.empty())
            {
                u32 len;
                if (!SaveStateToBuffer(nds, statebuf, len)) { fprintf(stderr, "refcore: savestate failed\n"); return 1; }
                if (!WriteFile(o.oracleStart, statebuf.data(), len)) return 1;
            }
            if (!StartOracle(nds, o.oracle, i)) return 1;
        }
        if (!o.stream.empty() && i == o.streamFrom)
        {
            // Before the stream opens: a join starts from this state.
            if (!o.streamStart.empty())
            {
                u32 len;
                if (!SaveStateToBuffer(nds, statebuf, len)) { fprintf(stderr, "refcore: savestate failed\n"); return 1; }
                if (!WriteFile(o.streamStart, statebuf.data(), len)) return 1;
            }
            if (!StartStream(nds, o.stream, i, o.pictures)) return 1;
        }
        StreamBeginFrame();
        u32 lines = m.RunFrame();
        StreamEndFrame(i);
        if (!o.oracle.empty() && i >= o.oracleFrom) OracleEndFrame(nds, i);
        FrameHashes fh = TakeFrameHashes();
        fprintf(out, "%" PRIu64 "\t%u\t%d\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64,
                i, nds.NumFrames, (int)nds.LagFrameFlag, lines,
                nds.ARM9Timestamp, nds.ARM7Timestamp, m.SysTimestamp());
        if (mask & H_CPU) PrintCpuColumns(out, nds);
        for (auto& g : kGroups)
        {
            if (!(mask & g.bit)) continue;
            switch (g.bit)
            {
            case H_CPU: break;
            case H_UNSAVED:
                fprintf(out, "\t%016" PRIx64, HashUnsaved(nds));
                break;
            case H_EVENTS:
                fprintf(out, "\t%" PRIu64 "\t%016" PRIx64, fh.events, fh.eventHash);
                break;
            case H_INSNS:
                for (int c = 0; c < 2; c++)
                    fprintf(out, "\t%" PRIu64 "\t%016" PRIx64, fh.insns[c], fh.insnHash[c]);
                break;
            case H_IO:
                CollectIO(nds, io, nullptr);
                fprintf(out, "\t%016" PRIx64, Hash(io.data(), io.size() * 4));
                break;
            case H_FB:
            {
                auto r = Regions(nds, H_FB);
                if (r.size() == 2)
                    fprintf(out, "\t%016" PRIx64 "\t%016" PRIx64, Hash(r[0].data, r[0].size), Hash(r[1].data, r[1].size));
                else fputs("\t-\t-", out);
                break;
            }
            case H_AUDIO:
                fprintf(out, "\t%zu\t%016" PRIx64, m.Audio.size() / 2, Hash(m.Audio.data(), m.Audio.size() * 2));
                break;
            case H_AUDIORAW:
                fprintf(out, "\t%zu\t%016" PRIx64, RawAudio.size() / 2, Hash(RawAudio.data(), RawAudio.size() * 2));
                break;
            case H_STATE:
            {
                u32 len;
                if (!SaveStateToBuffer(nds, statebuf, len)) { fprintf(stderr, "refcore: savestate failed\n"); return 1; }
                fprintf(out, "\t%016" PRIx64, Hash(statebuf.data(), len));
                break;
            }
            default:
                fprintf(out, "\t%016" PRIx64, HashRegions(Regions(nds, g.bit)));
            }
        }
        fputc('\n', out);
        // One frame per write, so a reader sees each record as it is made.
        if (fflush(out)) break;
    }
    if (o.finalStateHash || !o.finalState.empty())
    {
        u32 len;
        if (!SaveStateToBuffer(nds, statebuf, len)) { fprintf(stderr, "refcore: savestate failed\n"); return 1; }
        if (o.finalStateHash) fprintf(out, "# final_state\t%016" PRIx64 "\t%u\n", Hash(statebuf.data(), len), len);
        if (!o.finalState.empty() && !WriteFile(o.finalState, statebuf.data(), len)) return 1;
    }
    if (!o.oracle.empty() && !FinishOracle()) { fprintf(stderr, "refcore: oracle log not written\n"); return 1; }
    if (!o.stream.empty() && !FinishStream()) { fprintf(stderr, "refcore: stream not written\n"); return 1; }
    if (ferror(out) || (out != stdout ? fclose(out) : fflush(out))) { fprintf(stderr, "refcore: write failed\n"); return 1; }
    return StopRequested ? 1 : 0;
}

static bool WriteFile(const std::string& path, const void* data, size_t n)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { fprintf(stderr, "refcore: cannot write %s\n", path.c_str()); return false; }
    bool ok = fwrite(data, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    return ok;
}

int CmdDumpState(const Options& o)
{
    if (o.dir.empty()) { fprintf(stderr, "refcore: dumpstate needs --dir\n"); return 2; }
    Machine m;
    std::string err;
    if (!m.Setup(o.cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
    EnableRawAudio();
    for (u64 i = 0; i < o.at && !StopRequested; i++)
    {
        RawAudio.clear();
        m.RunFrame();
    }
    if (StopRequested) return 1;
    mkdir(o.dir.c_str(), 0777);
    std::string d = o.dir + "/";
    NDS& nds = m.Nds();
    bool ok = true;

    for (u32 g : {H_MAINRAM, H_SWRAM, H_WRAM7, H_ITCM, H_DTCM, H_VRAM, H_PALETTE, H_OAM, H_FB})
        for (const Region& r : Regions(nds, g))
            ok &= WriteFile(d + r.name + ".bin", r.data, r.size);
    ok &= WriteFile(d + "firmware.bin", m.FirmwareImage.data(), m.FirmwareImage.size());
    ok &= WriteFile(d + "audio.bin", m.Audio.data(), m.Audio.size() * 2);
#ifdef REFCORE_HOOKS
    ok &= WriteFile(d + "audioraw.bin", RawAudio.data(), RawAudio.size() * 2);
#endif

    FILE* f = OpenOutput(d + "regs.txt");
    if (!f) return 1;
    fprintf(f, "firmware_sha256 %s\nstart %s\nframe %" PRIu64 "\nsys_ts %" PRIu64 "\narm9_ts %" PRIu64 "\narm7_ts %" PRIu64 "\n",
            m.FirmwareSha256.c_str(), m.UnsavedAtStart.c_str(), m.Frame, m.SysTimestamp(), nds.ARM9Timestamp, nds.ARM7Timestamp);
    fprintf(f, "unsaved %s\nfirmware_now_xxh64 %016" PRIx64 "\n", NdsPeek::Unsaved(nds).c_str(),
            Hash(nds.GetFirmware().Buffer(), nds.GetFirmware().Length()));
    int num = 9;
    for (ARM* c : {(ARM*)&nds.ARM9, (ARM*)&nds.ARM7})
    {
        for (int i = 0; i < 16; i++) fprintf(f, "arm%d R%d %08X\n", num, i, c->R[i]);
        fprintf(f, "arm%d CPSR %08X\n", num, c->CPSR);
        auto bank = [&](const char* name, const u32* p, int n)
        {
            for (int i = 0; i < n; i++) fprintf(f, "arm%d %s[%d] %08X\n", num, name, i, p[i]);
        };
        bank("R_FIQ", c->R_FIQ, 8);
        bank("R_SVC", c->R_SVC, 3);
        bank("R_ABT", c->R_ABT, 3);
        bank("R_IRQ", c->R_IRQ, 3);
        bank("R_UND", c->R_UND, 3);
        num = 7;
    }
    ok &= fclose(f) == 0;

    f = OpenOutput(d + "io.tsv");
    if (!f) return 1;
    std::vector<u32> io;
    std::vector<std::string> names;
    CollectIO(nds, io, &names);
    for (size_t i = 0; i < io.size(); i++) fprintf(f, "%s\t%08X\n", names[i].c_str(), io[i]);
    ok &= fclose(f) == 0;

    // Last, because saving a state touches renderer bookkeeping.
    std::vector<u8> buf;
    u32 len;
    if (!SaveStateToBuffer(nds, buf, len)) { fprintf(stderr, "refcore: savestate failed\n"); return 1; }
    ok &= WriteFile(d + "state.mln", buf.data(), len);
    return ok ? 0 : 1;
}

}
