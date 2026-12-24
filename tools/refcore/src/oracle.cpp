// SPDX-License-Identifier: GPL-3.0-or-later
// `run --oracle` (record) and `replay`. Needs a REFCORE_HOOKS=ON build.
//
// The recorder sits in the console's virtual bus functions and around the two
// Execute() calls of the scheduler. The replayer is the same console with no
// scheduler: only Execute() runs, and every access outside RAM and BIOS is
// answered from the log.
#include "oracle.h"

#include <cinttypes>
#include <cstring>
#include <vector>

#include "commands.h"

#ifdef REFCORE_HOOKS
#include "Args.h"
#include "NDS.h"
#include "RefcoreHooks.h"
#include "peek.h"
#endif

using namespace melonDS;

namespace refcore
{

#ifndef REFCORE_HOOKS

std::unique_ptr<NDS> MakeRecordConsole(NDSArgs&&) { return nullptr; }
bool StartOracle(NDS&, const std::string&, u64) { return false; }
void OracleEndFrame(NDS&, u64) {}
bool FinishOracle() { return false; }

int CmdReplay(const Options&)
{
    fprintf(stderr, "refcore: replay needs a REFCORE_HOOKS=ON build\n");
    return 2;
}

#else

namespace
{

enum Kind : u8 { K_TURN = 1, K_END, K_READ, K_WRITE, K_SET, K_RAMW, K_FRAME };
enum Field : u8 { F_IRQ = 1, F_HALTED, F_TARGET, F_TIMESTAMP, F_WRAMCNT, F_EXMEMCNT, F_WIFIWAITCNT, F_POWCNT2, F_BIOSPROT };
enum TurnFlag : u8 { T_IRQ = 1, T_WAKE = 2, T_IME = 4, T_SET_TS = 8 };

const char* const kKindName[] = {"?", "TURN", "END", "READ", "WRITE", "SET", "RAMW", "FRAME"};

// Little-endian, 24 bytes.
struct Rec
{
    u8 kind;
    u8 cpu;    // 0 = ARM9, 1 = ARM7
    u8 arg;    // TURN: Halted. READ/WRITE/RAMW: width in bits. SET: field.
    u8 flags;  // TURN only
    u32 addr;  // READ/WRITE/RAMW: address. END: instructions. FRAME: frame number.
    u64 ts;
    u64 val;
};
static_assert(sizeof(Rec) == 24);

struct Header
{
    char magic[8];   // RCORLOG1
    u32 recordSize;  // 24
    u32 version;     // 1
    u64 frame;       // number of the first logged frame
    u64 insns[2];    // instructions each CPU had executed before it
};
static_assert(sizeof(Header) == 40);

// Main, shared and ARM7 work RAM and the BIOS: the CPU-only core has them.
// (The TCMs never reach the bus.)
bool Local(int cpu, u32 addr, bool write)
{
    u32 top = addr >> 24;
    if (top == 0x02 || top == 0x03) return true;
    if (write) return false;
    return cpu ? addr < 0x4000 : (addr & 0xFFFFF000) == 0xFFFF0000;
}

// What an access outside RAM can change that the accessing CPU then sees.
struct Visible
{
    u64 v[F_BIOSPROT + 1];
};

// Access to the protected members both sides need.
class OracleNDS : public NDS
{
public:
    explicit OracleNDS(NDSArgs&& args) : NDS(std::move(args), nullptr) {}

    ARM& Cpu(int c) { return c ? static_cast<ARM&>(ARM7) : static_cast<ARM&>(ARM9); }
    u64& Ts(int c) { return c ? ARM7Timestamp : ARM9Timestamp; }
    u64& Target(int c) { return c ? ARM7Target : ARM9Target; }
    u64 SysTs() const { return SysTimestamp; }

    Visible Look(int c)
    {
        Visible s {};
        s.v[F_IRQ] = Cpu(c).IRQ;
        s.v[F_HALTED] = Cpu(c).Halted;
        s.v[F_TARGET] = Target(c);
        s.v[F_TIMESTAMP] = Ts(c);
        s.v[F_WRAMCNT] = WRAMCnt;
        s.v[F_EXMEMCNT] = ExMemCnt[0] | (u32)ExMemCnt[1] << 16;
        s.v[F_WIFIWAITCNT] = WifiWaitCnt;
        s.v[F_POWCNT2] = PowerControl7;
        s.v[F_BIOSPROT] = ARM7BIOSProt;
        return s;
    }

    // The same order of side effects as the IO write that made the change.
    bool Apply(int c, u8 field, u64 val)
    {
        switch (field)
        {
        case F_IRQ: Cpu(c).IRQ = val; return true;
        case F_HALTED: Cpu(c).Halted = val; return true;
        case F_TARGET: Target(c) = val; return true;
        case F_TIMESTAMP: Ts(c) = val; return true;
        case F_WRAMCNT: MapSharedWRAM(val); return true;
        case F_EXMEMCNT:
        {
            u16 old = ExMemCnt[0];
            ExMemCnt[0] = val & 0xFFFF;
            ExMemCnt[1] = val >> 16;
            if ((old ^ ExMemCnt[0]) & 0xFF) SetGBASlotTimings();
            return true;
        }
        case F_WIFIWAITCNT: WifiWaitCnt = val; UpdateWifiTimings(); return true;
        case F_POWCNT2:
        {
            u16 change = PowerControl7 ^ val;
            PowerControl7 = val;
            if (change & 0x0002) UpdateWifiTimings();
            return true;
        }
        case F_BIOSPROT: ARM7BIOSProt = val; return true;
        }
        return false;
    }

    // Device state a CPU-only core does not have, filled with junk so that a
    // replay which used any of it would differ.
    void Poison()
    {
        for (int c = 0; c < 2; c++) { IF[c] = IE[c] = 0xDEADBEEF; IME[c] = 0; }
        SchedListMask = 0;
        CPUStop = 0xFFFFFFFF;
        KeyInput = 0;
        PowerControl9 = 0;
        memset(Timers, 0x5A, sizeof(Timers));
        memset(DivNumerator, 0x5A, sizeof(DivNumerator));
        memset(DivDenominator, 0x5A, sizeof(DivDenominator));
        memset(DivQuotient, 0x5A, sizeof(DivQuotient));
        memset(DivRemainder, 0x5A, sizeof(DivRemainder));
        memset(SqrtVal, 0x5A, sizeof(SqrtVal));
        SqrtRes = 0x5A5A5A5A;
        IPCSync9 = IPCSync7 = 0x5A5A;
        IPCFIFOCnt9 = IPCFIFOCnt7 = 0x5A5A;
        memset(GPU.VRAM_A, 0xA5, sizeof(GPU.VRAM_A));
        memset(GPU.VRAM_B, 0xA5, sizeof(GPU.VRAM_B));
        memset(GPU.VRAM_C, 0xA5, sizeof(GPU.VRAM_C));
        memset(GPU.VRAM_D, 0xA5, sizeof(GPU.VRAM_D));
        memset(GPU.VRAM_E, 0xA5, sizeof(GPU.VRAM_E));
        memset(GPU.VRAM_F, 0xA5, sizeof(GPU.VRAM_F));
        memset(GPU.VRAM_G, 0xA5, sizeof(GPU.VRAM_G));
        memset(GPU.VRAM_H, 0xA5, sizeof(GPU.VRAM_H));
        memset(GPU.VRAM_I, 0xA5, sizeof(GPU.VRAM_I));
        memset(GPU.Palette, 0xA5, sizeof(GPU.Palette));
        memset(GPU.OAM, 0xA5, sizeof(GPU.OAM));
    }
};

#define ORACLE_BUS(NUM, ARMN) \
    u8 ARMN##Read8(u32 a) override { return Read(NUM, 8, a, [&] { return (u32)NDS::ARMN##Read8(a); }); } \
    u16 ARMN##Read16(u32 a) override { return Read(NUM, 16, a, [&] { return (u32)NDS::ARMN##Read16(a); }); } \
    u32 ARMN##Read32(u32 a) override { return Read(NUM, 32, a, [&] { return NDS::ARMN##Read32(a); }); } \
    void ARMN##Write8(u32 a, u8 v) override { Write(NUM, 8, a, v, [&] { NDS::ARMN##Write8(a, v); }); } \
    void ARMN##Write16(u32 a, u16 v) override { Write(NUM, 16, a, v, [&] { NDS::ARMN##Write16(a, v); }); } \
    void ARMN##Write32(u32 a, u32 v) override { Write(NUM, 32, a, v, [&] { NDS::ARMN##Write32(a, v); }); }

// ---- record -------------------------------------------------------------

struct Recorder
{
    FILE* f = nullptr;
    OracleNDS* nds = nullptr;
    bool failed = false;
    bool inTurn = false;    // inside Execute()
    bool logged = false;    // the current turn has a TURN record
    int cpu = 0;
    int depth = 0;          // inside an access that left the CPU
    std::vector<Rec> nested; // device RAM writes made during that access
    u64 leftTs[2] {};       // each CPU's timestamp when its last turn ended
    u64 startInsns = 0;
} R;

void Emit(u8 kind, u8 cpu, u8 arg, u8 flags, u32 addr, u64 ts, u64 val)
{
    Rec r {kind, cpu, arg, flags, addr, ts, val};
    if (fwrite(&r, sizeof(r), 1, R.f) != 1) R.failed = true;
}

class RecordNDS : public OracleNDS
{
public:
    using OracleNDS::OracleNDS;
    ORACLE_BUS(0, ARM9)
    ORACLE_BUS(1, ARM7)

private:
    // The access record, then what the devices wrote to RAM, then what changed.
    void Close(u8 kind, int cpu, int bits, u32 addr, u32 val, const Visible& before)
    {
        Emit(kind, cpu, bits, 0, addr, before.v[F_TIMESTAMP], val);
        for (const Rec& r : R.nested) Emit(r.kind, r.cpu, r.arg, 0, r.addr, r.ts, r.val);
        R.nested.clear();
        Visible after = Look(cpu);
        for (u8 f = F_IRQ; f <= F_BIOSPROT; f++)
            if (after.v[f] != before.v[f]) Emit(K_SET, cpu, f, 0, 0, before.v[F_TIMESTAMP], after.v[f]);
    }

    template <typename Base> u32 Read(int cpu, int bits, u32 addr, Base base)
    {
        if (!R.f || !R.inTurn || R.depth || Local(cpu, addr, false)) return base();
        Visible before = Look(cpu);
        R.depth++;
        u32 val = base();
        R.depth--;
        Close(K_READ, cpu, bits, addr, val, before);
        return val;
    }

    template <typename Base> void Write(int cpu, int bits, u32 addr, u32 val, Base base)
    {
        if (!R.f) return base();
        bool local = Local(cpu, addr, true);
        if (!R.inTurn || R.depth)
        {
            // A device writing into RAM: DMA, sound capture and the like.
            if (local)
            {
                if (R.depth) R.nested.push_back({K_RAMW, (u8)cpu, (u8)bits, 0, addr, SysTs(), val});
                else Emit(K_RAMW, cpu, bits, 0, addr, SysTs(), val);
            }
            return base();
        }
        if (local) return base();
        Visible before = Look(cpu);
        R.depth++;
        base();
        R.depth--;
        Close(K_WRITE, cpu, bits, addr, val, before);
    }
};

// Around each ARM9.Execute() and ARM7.Execute() of the scheduler.
void OnTurn(uint32_t cpu, bool begin)
{
    OracleNDS& n = *R.nds;
    ARM& c = n.Cpu(cpu);
    if (begin)
    {
        R.inTurn = true;
        R.cpu = cpu;
        bool wake = n.HaltInterrupted(cpu);
        u64 ts = n.Ts(cpu), target = n.Target(cpu);
        // Turns that only move the timestamp to the target carry nothing: the
        // next logged turn states the timestamp it starts at.
        R.logged = !((c.Halted == 1 && !wake) || (c.Halted == 0 && ts >= target));
        if (!R.logged) return;
        u8 flags = (c.IRQ ? T_IRQ : 0) | (wake ? T_WAKE : 0) | ((n.IME[cpu] & 1) ? T_IME : 0) |
                   (ts != R.leftTs[cpu] ? T_SET_TS : 0);
        Emit(K_TURN, cpu, c.Halted, flags, 0, ts, target);
        R.startInsns = InsnIndex(cpu);
    }
    else
    {
        R.inTurn = false;
        if (!R.logged) return;
        R.leftTs[cpu] = n.Ts(cpu);
        Emit(K_END, cpu, 0, 0, (u32)(InsnIndex(cpu) - R.startInsns), n.Ts(cpu), 0);
    }
}

// ---- replay -------------------------------------------------------------

struct Replayer
{
    FILE* f = nullptr;      // read as it goes: a long window is gigabytes
    Rec next;               // the record after the last one taken, if `have`
    bool have = false;
    size_t pos = 0;         // records taken
    bool check = true;
    bool inTurn = false;
    u64 frame = 0;

    // The next record without taking it; null at the end of the log.
    const Rec* Peek()
    {
        if (!have) have = fread(&next, sizeof(next), 1, f) == 1;
        return have ? &next : nullptr;
    }
} P;

[[noreturn]] void Diverged(const char* what, u64 expected, u64 got)
{
    size_t at = P.pos ? P.pos - 1 : 0;
    fflush(stdout);
    fprintf(stderr, "refcore: replay diverged at record %zu (frame %" PRIu64 "): %s: log %" PRIx64 ", core %" PRIx64 "\n",
            at, P.frame, what, expected, got);
    exit(4);
}

Rec Take()
{
    if (!P.Peek())
    {
        fprintf(stderr, "refcore: replay: log ends inside frame %" PRIu64 "\n", P.frame);
        exit(4);
    }
    P.have = false;
    P.pos++;
    return P.next;
}

Rec Expect(u8 kind, int cpu)
{
    Rec r = Take();
    if (r.kind != kind || r.cpu != cpu)
    {
        fflush(stdout);
        fprintf(stderr, "refcore: replay diverged at record %zu (frame %" PRIu64 "): the core is at ARM%d %s, the log has ARM%d %s\n",
                P.pos - 1, P.frame, cpu ? 7 : 9, kKindName[kind], r.cpu ? 7 : 9, r.kind <= K_FRAME ? kKindName[r.kind] : "?");
        exit(4);
    }
    return r;
}

class ReplayNDS : public OracleNDS
{
public:
    using OracleNDS::OracleNDS;
    ORACLE_BUS(0, ARM9)
    ORACLE_BUS(1, ARM7)

    void RamWrite(const Rec& r)
    {
        switch (r.cpu << 8 | r.arg)
        {
        case 0 << 8 | 8: NDS::ARM9Write8(r.addr, r.val); break;
        case 0 << 8 | 16: NDS::ARM9Write16(r.addr, r.val); break;
        case 0 << 8 | 32: NDS::ARM9Write32(r.addr, r.val); break;
        case 1 << 8 | 8: NDS::ARM7Write8(r.addr, r.val); break;
        case 1 << 8 | 16: NDS::ARM7Write16(r.addr, r.val); break;
        case 1 << 8 | 32: NDS::ARM7Write32(r.addr, r.val); break;
        default: Diverged("bad RAM write record", r.arg, r.cpu);
        }
    }

private:
    // RAM writes and changes that belong to the access just taken.
    void Effects(int cpu)
    {
        while (P.Peek() && (P.next.kind == K_SET || P.next.kind == K_RAMW))
        {
            Rec r = Take();
            if (r.kind == K_RAMW) RamWrite(r);
            else if (!Apply(cpu, r.arg, r.val)) Diverged("unknown field", r.arg, 0);
        }
    }

    Rec Access(u8 kind, int cpu, int bits, u32 addr)
    {
        Rec r = Expect(kind, cpu);
        if (P.check)
        {
            if (r.arg != bits) Diverged("access width", r.arg, bits);
            if (r.addr != addr) Diverged("access address", r.addr, addr);
            if (r.ts != Ts(cpu)) Diverged("CPU timestamp at an access", r.ts, Ts(cpu));
        }
        return r;
    }

    template <typename Base> u32 Read(int cpu, int bits, u32 addr, Base base)
    {
        if (!P.inTurn || Local(cpu, addr, false)) return base();
        u32 val = Access(K_READ, cpu, bits, addr).val;
        Effects(cpu);
        return val;
    }

    template <typename Base> void Write(int cpu, int bits, u32 addr, u32 val, Base base)
    {
        if (!P.inTurn || Local(cpu, addr, true)) return base();
        Rec r = Access(K_WRITE, cpu, bits, addr);
        if (P.check && r.val != val) Diverged("value written", r.val, val);
        Effects(cpu);
    }
};

void RunTurn(ReplayNDS& n, const Rec& t)
{
    int cpu = t.cpu;
    ARM& c = n.Cpu(cpu);
    if (t.flags & T_SET_TS) n.Ts(cpu) = t.ts;
    else if (P.check && n.Ts(cpu) != t.ts) Diverged("CPU timestamp at the start of a turn", t.ts, n.Ts(cpu));
    // Between its turns a device can only put a running or woken CPU into
    // Halted 2 (stalled by DMA or the 3D FIFO), which Execute() clears.
    if (P.check && t.arg != c.Halted && !(t.arg == 2 && c.Halted == 0))
        Diverged("halt state at the start of a turn", t.arg, c.Halted);
    c.Halted = t.arg;
    c.IRQ = !!(t.flags & T_IRQ);
    n.IF[cpu] = n.IE[cpu] = !!(t.flags & T_WAKE);
    n.IME[cpu] = !!(t.flags & T_IME);
    n.Target(cpu) = t.val;
    n.CurCPU = cpu;

    u64 before = InsnIndex(cpu);
    P.inTurn = true;
    if (cpu) n.ARM7.Execute<CPUExecuteMode::Interpreter>();
    else n.ARM9.Execute<CPUExecuteMode::Interpreter>();
    P.inTurn = false;

    Rec e = Expect(K_END, cpu);
    if (P.check)
    {
        if (e.ts != n.Ts(cpu)) Diverged("CPU timestamp at the end of a turn", e.ts, n.Ts(cpu));
        u64 ran = InsnIndex(cpu) - before;
        if (e.addr != ran) Diverged("instructions in the turn", e.addr, ran);
    }
}

bool OpenLog(const std::string& path, Header& h, std::string& err)
{
    P.f = fopen(path.c_str(), "rb");
    if (!P.f) { err = "cannot read log " + path; return false; }
    static char iobuf[1 << 20];
    setvbuf(P.f, iobuf, _IOFBF, sizeof(iobuf));
    long size = fseek(P.f, 0, SEEK_END) ? -1 : ftell(P.f);
    rewind(P.f);
    if (size < (long)sizeof(h) || (size - sizeof(h)) % sizeof(Rec) || fread(&h, sizeof(h), 1, P.f) != 1 ||
        memcmp(h.magic, "RCORLOG1", 8) || h.recordSize != sizeof(Rec) || h.version != 1)
    {
        err = "not an oracle log, or cut short: " + path;
        return false;
    }
    return true;
}

} // namespace

std::unique_ptr<NDS> MakeRecordConsole(NDSArgs&& args)
{
    return std::make_unique<RecordNDS>(std::move(args));
}

bool StartOracle(NDS& nds, const std::string& path, u64 frame)
{
    R.nds = static_cast<OracleNDS*>(&nds);
    R.f = fopen(path.c_str(), "wb");
    if (!R.f) { fprintf(stderr, "refcore: cannot write %s\n", path.c_str()); return false; }
    static char iobuf[1 << 20];
    setvbuf(R.f, iobuf, _IOFBF, sizeof(iobuf));
    Header h {{'R', 'C', 'O', 'R', 'L', 'O', 'G', '1'}, sizeof(Rec), 1, frame, {InsnIndex(0), InsnIndex(1)}};
    if (fwrite(&h, sizeof(h), 1, R.f) != 1) R.failed = true;
    for (int c = 0; c < 2; c++) R.leftTs[c] = R.nds->Ts(c);
    refcore_hooks::Turn = OnTurn;
    return true;
}

void OracleEndFrame(NDS&, u64 frame)
{
    if (R.f) Emit(K_FRAME, 0, 0, 0, (u32)frame, R.nds->SysTs(), 0);
}

bool FinishOracle()
{
    if (!R.f) return false;
    refcore_hooks::Turn = nullptr;
    bool ok = !R.failed && !ferror(R.f);
    ok = fclose(R.f) == 0 && ok;
    R.f = nullptr;
    return ok;
}

int CmdReplay(const Options& o)
{
    if (o.oracle.empty()) { fprintf(stderr, "refcore: replay needs --oracle LOG\n"); return 2; }
    Header h;
    std::string err;
    if (!OpenLog(o.oracle, h, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
    P.check = !o.oracleNoCheck;

    Config cfg = o.cfg;
    cfg.makeConsole = [](NDSArgs&& args) -> std::unique_ptr<NDS> { return std::make_unique<ReplayNDS>(std::move(args)); };
    Machine m;
    if (!m.Setup(cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
    ReplayNDS& nds = static_cast<ReplayNDS&>(m.Nds());
    nds.Poison();
    EnableFrameHashes(nds, false, true);
    SetInsnIndex(h.insns[0], h.insns[1]);
    NDS::Current = &nds;

    FILE* out = OpenOutput(o.out);
    if (!out) return 1;
    fputs("# oracle-replay v1\n"
          "frame\tarm9_r15\tarm9_cpsr\tarm9_regs\tarm9_bank\tarm7_r15\tarm7_cpsr\tarm7_regs\tarm7_bank"
          "\tmainram\tswram\twram7\titcm\tdtcm\tarm9_insns_n\tarm9_insns\tarm7_insns_n\tarm7_insns\n", out);

    u64 done = 0;
    for (P.frame = h.frame; done < o.frames && P.Peek() && !StopRequested; P.frame++, done++)
    {
        ResetFrameHashes();
        for (;;)
        {
            Rec r = Take();
            if (r.kind == K_FRAME)
            {
                if (r.addr != (u32)P.frame) Diverged("frame number", r.addr, P.frame);
                break;
            }
            if (r.kind == K_RAMW) nds.RamWrite(r);
            else if (r.kind == K_TURN && r.cpu < 2) RunTurn(nds, r);
            else Diverged("record out of place", r.kind, K_TURN);
        }
        FrameHashes fh = TakeFrameHashes();
        fprintf(out, "%" PRIu64, P.frame);
        PrintCpuColumns(out, nds);
        PrintRamColumns(out, nds);
        for (int c = 0; c < 2; c++) fprintf(out, "\t%" PRIu64 "\t%016" PRIx64, fh.insns[c], fh.insnHash[c]);
        fputc('\n', out);
    }
    if (ferror(out) || (out != stdout ? fclose(out) : fflush(out))) { fprintf(stderr, "refcore: write failed\n"); return 1; }
    if (done < o.frames)
    {
        fprintf(stderr, "refcore: replay: the log holds %" PRIu64 " frames, %" PRIu64 " asked for\n", done, o.frames);
        return 3;
    }
    return 0;
}

#endif
}
