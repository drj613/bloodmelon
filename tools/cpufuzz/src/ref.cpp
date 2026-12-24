// SPDX-License-Identifier: GPL-3.0-or-later
#include "ref.h"

#include <array>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <map>
#include <utility>

#include <sys/mman.h>
#include <unistd.h>

#include "ARMInterpreter.h"
#include "Args.h"
#include "NDS.h"
#include "handler_names.inc"
#include "platform.h"

using melonDS::ARM;
using melonDS::ARMv5;
using melonDS::NDS;
namespace Interp = melonDS::ARMInterpreter;

namespace cpufuzz
{
namespace
{
// ---- counting inside the dispatch tables ------------------------------------

using Handler = void (*)(ARM*);
constexpr size_t kMaxHandlers = 512;

Handler g_original[kMaxHandlers];
int g_hit = -1;            // handler dispatched by the current instruction
int g_blx_imm = -1;

template <size_t N> void Count(ARM* cpu)
{
    if (g_hit < 0) g_hit = static_cast<int>(N);
    g_original[N](cpu);
}

template <size_t... N> constexpr std::array<Handler, sizeof...(N)> Counters(std::index_sequence<N...>)
{
    return {{&Count<N>...}};
}

struct Names
{
    std::vector<std::string> list;
    int arm[4096], thumb[1024];

    Names()
    {
        std::map<std::string, int> ids;
        auto id = [&](const char* name)
        {
            auto it = ids.find(name);
            if (it != ids.end()) return it->second;
            int n = static_cast<int>(list.size());
            ids.emplace(name, n);
            list.push_back(name);
            return n;
        };
        for (int i = 0; i < 4096; i++) arm[i] = id(kArmNames[i]);
        for (int i = 0; i < 1024; i++) thumb[i] = id(kThumbNames[i]);
        g_blx_imm = id("A_BLX_IMM");
    }
};

const Names& TheNames()
{
    static const Names names;
    return names;
}

bool InstallCounters(std::string& err)
{
    static bool done = false;
    if (done) return true;
    const Names& n = TheNames();
    if (n.list.size() > kMaxHandlers) { err = "too many handlers"; return false; }
    static const auto counters = Counters(std::make_index_sequence<kMaxHandlers>());
    auto swap = [&](Handler& slot, int id)
    {
        if (g_original[id] && g_original[id] != slot) err = "table entries with one name differ: " + n.list[id];
        g_original[id] = slot;
    };
    for (int i = 0; i < 4096; i++) swap(Interp::ARMInstrTable[i], n.arm[i]);
    for (int i = 0; i < 1024; i++) swap(Interp::THUMBInstrTable[i], n.thumb[i]);
    if (!err.empty()) return false;
    for (int i = 0; i < 4096; i++) Interp::ARMInstrTable[i] = counters[n.arm[i]];
    for (int i = 0; i < 1024; i++) Interp::THUMBInstrTable[i] = counters[n.thumb[i]];
    done = true;
    return true;
}

// ---- main RAM write tracking ------------------------------------------------

u8* g_main = nullptr;
size_t g_page = 4096;
std::vector<u32> g_dirty;                 // page numbers written since the last reset
struct sigaction g_previous_segv;

void OnSegv(int sig, siginfo_t* info, void* context)
{
    u8* at = static_cast<u8*>(info->si_addr);
    if (g_main && at >= g_main && at < g_main + kMemSize[MainRam])
    {
        u32 page = static_cast<u32>((at - g_main) / g_page);
        g_dirty.push_back(page);          // capacity reserved: no allocation here
        mprotect(g_main + page * g_page, g_page, PROT_READ | PROT_WRITE);
        return;
    }
    signal(SIGSEGV, SIG_DFL);             // not ours: fault again and die
}
}

// A_BLX_IMM is called directly by Execute(); the linker routes that call here.
extern "C" void __real__ZN7melonDS14ARMInterpreter9A_BLX_IMMEPNS_3ARME(ARM* cpu);
extern "C" void __wrap__ZN7melonDS14ARMInterpreter9A_BLX_IMMEPNS_3ARME(ARM* cpu)
{
    if (g_hit < 0) g_hit = g_blx_imm;
    __real__ZN7melonDS14ARMInterpreter9A_BLX_IMMEPNS_3ARME(cpu);
}

const std::vector<std::string>& HandlerNames() { return TheNames().list; }

// ---- the console ------------------------------------------------------------

struct Snapshot
{
    std::vector<u8> priv, user, timings;
};

struct Ref::Impl
{
    std::unique_ptr<NDS> nds;
    u8* mem[MemCount] = {};
    std::vector<u8> shadow[MemCount];     // what each memory holds outside an instruction
    std::vector<Profile> profiles;
    std::vector<Snapshot> snaps;
    std::vector<u64> hits[2];
    int profile = -1;

    void ApplyProfile(int index);
    void ReadCp15(Cp15& out) const;
    bool Patch(const Vector& v, std::vector<MemWord>& undo);
    void Unpatch(const std::vector<MemWord>& undo);
    void Protect(u32 offset, int prot) { mprotect(g_main + offset / g_page * g_page, g_page, prot); }
    void Load(const Vector& v);
    bool Diff(Vector& out);
};

static void WriteCp15(ARMv5& c, const Cp15& in)
{
    c.CP15Control = in.control;
    c.DTCMSetting = in.dtcm_setting;
    c.ITCMSetting = in.itcm_setting;
    c.PU_CodeCacheable = in.code_cacheable;
    c.PU_DataCacheable = in.data_cacheable;
    c.PU_DataCacheWrite = in.data_cache_write;
    c.PU_CodeRW = in.code_rw;
    c.PU_DataRW = in.data_rw;
    memcpy(c.PU_Region, in.region, sizeof(in.region));
    c.TraceProcessID = in.trace_process_id;
    c.ExceptionBase = (in.control & (1 << 13)) ? 0xFFFF0000 : 0;
    c.UpdateDTCMSetting();
    c.UpdateITCMSetting();
}

void Ref::Impl::ReadCp15(Cp15& out) const
{
    const ARMv5& c = nds->ARM9;
    out.control = c.CP15Control;
    out.dtcm_setting = c.DTCMSetting;
    out.itcm_setting = c.ITCMSetting;
    out.code_cacheable = c.PU_CodeCacheable;
    out.data_cacheable = c.PU_DataCacheable;
    out.data_cache_write = c.PU_DataCacheWrite;
    out.code_rw = c.PU_CodeRW;
    out.data_rw = c.PU_DataRW;
    memcpy(out.region, c.PU_Region, sizeof(out.region));
    out.itcm_size = c.ITCMSize;
    out.dtcm_base = c.DTCMBase;
    out.dtcm_mask = c.DTCMMask;
    out.exception_base = c.ExceptionBase;
    out.trace_process_id = c.TraceProcessID;
}

void Ref::Impl::ApplyProfile(int index)
{
    ARMv5& c = nds->ARM9;
    const Profile& p = profiles[index];
    const Snapshot& s = snaps[index];
    nds->MapSharedWRAM(static_cast<u8>(p.wramcnt));
    nds->ARM7BIOSProt = static_cast<melonDS::u16>(p.arm7_bios_prot);
    c.PU_Map = c.PU_PrivMap;
    WriteCp15(c, p.cp15);
    memcpy(c.PU_PrivMap, s.priv.data(), s.priv.size());
    memcpy(c.PU_UserMap, s.user.data(), s.user.size());
    memcpy(c.MemTimings, s.timings.data(), s.timings.size());
    profile = index;
}

bool Ref::Setup(std::vector<Profile>& profiles, bool derive, std::string& err)
{
    if (!InstallCounters(err)) return false;
    P = std::make_unique<Impl>();

    melonDS::NDSArgs args;
    args.JIT = std::nullopt;
    P->nds = std::make_unique<NDS>(std::move(args), nullptr);
    NDS& n = *P->nds;
    n.Reset();

    P->mem[MainRam] = n.MainRAM;
    P->mem[SharedWram] = n.SharedWRAM;
    P->mem[Arm7Wram] = n.ARM7WRAM;
    P->mem[Itcm] = n.ARM9.ITCM;
    P->mem[Dtcm] = n.ARM9.DTCM;
    P->mem[Bios9] = const_cast<u8*>(n.GetARM9BIOS().data());
    P->mem[Bios7] = const_cast<u8*>(n.GetARM7BIOS().data());
    for (u32 id = 0; id < MemCount; id++)
    {
        for (u32 off = 0; off < kMemSize[id]; off += 4)
        {
            u32 w = Background(id, off);
            memcpy(P->mem[id] + off, &w, 4);
        }
        P->shadow[id].assign(P->mem[id], P->mem[id] + kMemSize[id]);
    }

    for (int i = 0; i < 2; i++) P->hits[i].assign(HandlerNames().size(), 0);

    ARMv5& c = n.ARM9;
    for (Profile& p : profiles)
    {
        n.MapSharedWRAM(static_cast<u8>(p.wramcnt));
        c.PU_Map = c.PU_PrivMap;
        WriteCp15(c, p.cp15);
        c.UpdatePURegions(true);
        Cp15 got {};
        P->profiles.assign(1, p);
        P->ReadCp15(got);
        if (derive) p.cp15 = got;
        else if (memcmp(&got, &p.cp15, sizeof(got)) != 0)
        {
            err = std::string("profile ") + p.name + ": the core derives other CP15 values than the file holds";
            return false;
        }
        Snapshot s;
        s.priv.assign(c.PU_PrivMap, c.PU_PrivMap + sizeof(c.PU_PrivMap));
        s.user.assign(c.PU_UserMap, c.PU_UserMap + sizeof(c.PU_UserMap));
        const u8* t = &c.MemTimings[0][0];
        s.timings.assign(t, t + sizeof(c.MemTimings));
        P->snaps.push_back(std::move(s));
    }
    P->profiles = profiles;
    P->profile = -1;

    g_page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    if (reinterpret_cast<uintptr_t>(n.MainRAM) % g_page) { err = "main RAM is not page aligned"; return false; }
    g_dirty.reserve(kMemSize[MainRam] / g_page);
    g_main = n.MainRAM;
    struct sigaction sa {};
    sa.sa_sigaction = OnSegv;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &g_previous_segv);
    if (mprotect(g_main, kMemSize[MainRam], PROT_READ)) { err = "mprotect failed"; return false; }
    return true;
}

Ref::Ref() = default;

Ref::~Ref()
{
    if (P && g_main)
    {
        mprotect(g_main, kMemSize[MainRam], PROT_READ | PROT_WRITE);
        sigaction(SIGSEGV, &g_previous_segv, nullptr);
        g_main = nullptr;
    }
}

std::string Ref::BusTimings() const
{
    const NDS& n = *P->nds;
    std::string out;
    char line[128];
    auto ranges = [&](const char* cpu, u32 entries, u32 shift, auto&& entry)
    {
        for (u32 from = 0, i = 1; i <= entries; i++)
        {
            if (i < entries && !memcmp(entry(i), entry(from), 4)) continue;
            const melonDS::u8* t = entry(from);
            snprintf(line, sizeof(line), "%s %08llx-%08llx  N16=%-2u S16=%-2u N32=%-2u S32=%u\n", cpu,
                     static_cast<unsigned long long>(from) << shift, (static_cast<unsigned long long>(i) << shift) - 1,
                     t[0], t[1], t[2], t[3]);
            out += line;
            from = i;
        }
    };
    ranges("ARM9", 0x40000, 14, [&](u32 i) { return n.ARM9MemTimings[i]; });
    ranges("ARM7", 0x20000, 15, [&](u32 i) { return n.ARM7MemTimings[i]; });
    snprintf(line, sizeof(line), "ARM9 clock shift %u\n", n.ARM9ClockShift);
    out += line;
    return out;
}

const std::vector<u64>& Ref::Hits(int cpu) const { return P->hits[cpu == 9 ? 0 : 1]; }

// Writes a vector's own words into both the live memory and the shadow.
bool Ref::Impl::Patch(const Vector& v, std::vector<MemWord>& undo)
{
    for (u32 i = 0; i < v.n_pre_mem && i < kPreMem; i++)
    {
        u32 id = v.pre_mem[i].where >> 24, off = v.pre_mem[i].where & 0xFFFFFF;
        if (id >= MemCount || off + 4 > kMemSize[id] || (off & 3)) return false;
        u32 old;
        memcpy(&old, shadow[id].data() + off, 4);
        undo.push_back({v.pre_mem[i].where, old});
        memcpy(shadow[id].data() + off, &v.pre_mem[i].value, 4);
        if (id == MainRam) Protect(off, PROT_READ | PROT_WRITE);
        memcpy(mem[id] + off, &v.pre_mem[i].value, 4);
        if (id == MainRam) Protect(off, PROT_READ);
    }
    return true;
}

void Ref::Impl::Unpatch(const std::vector<MemWord>& undo)
{
    for (size_t i = undo.size(); i--; )
    {
        u32 id = undo[i].where >> 24, off = undo[i].where & 0xFFFFFF;
        memcpy(shadow[id].data() + off, &undo[i].value, 4);
        if (id == MainRam) Protect(off, PROT_READ | PROT_WRITE);
        memcpy(mem[id] + off, &undo[i].value, 4);
        if (id == MainRam) Protect(off, PROT_READ);
    }
}

// Registers, pipeline and fetch timing from v.pre into the CPU.
void Ref::Impl::Load(const Vector& v)
{
    NDS& n = *nds;
    ARM& c = v.cpu == 9 ? static_cast<ARM&>(n.ARM9) : static_cast<ARM&>(n.ARM7);
    const State& s = v.pre;
    memcpy(c.R, s.r, sizeof(c.R));
    c.CPSR = s.cpsr;
    memcpy(c.R_FIQ, s.r_fiq, sizeof(c.R_FIQ));
    memcpy(c.R_SVC, s.r_svc, sizeof(c.R_SVC));
    memcpy(c.R_ABT, s.r_abt, sizeof(c.R_ABT));
    memcpy(c.R_IRQ, s.r_irq, sizeof(c.R_IRQ));
    memcpy(c.R_UND, s.r_und, sizeof(c.R_UND));
    c.CurInstr = s.cur_instr;
    c.NextInstr[0] = s.next_instr[0];
    c.NextInstr[1] = s.next_instr[1];
    c.CodeCycles = static_cast<melonDS::s32>(s.code_cycles);
    c.CodeRegion = s.code_region;
    c.DataCycles = static_cast<melonDS::s32>(s.data_cycles);
    c.DataRegion = s.data_region;
    c.StopExecution = 0;
    if (v.cpu == 9)
    {
        ARMv5& a = n.ARM9;
        a.RegionCodeCycles = static_cast<melonDS::s32>(s.region_code_cycles);
        a.ExceptionBase = profiles[v.profile].cp15.exception_base;
        a.PU_Map = (s.cpsr & 0x1F) == 0x10 ? a.PU_UserMap : a.PU_PrivMap;
        a.SetupCodeMem(v.address);
    }
    else c.ExceptionBase = 0;
}

static void Store(const ARM& c, int cpu, State& s)
{
    memcpy(s.r, c.R, sizeof(s.r));
    s.cpsr = c.CPSR;
    memcpy(s.r_fiq, c.R_FIQ, sizeof(s.r_fiq));
    memcpy(s.r_svc, c.R_SVC, sizeof(s.r_svc));
    memcpy(s.r_abt, c.R_ABT, sizeof(s.r_abt));
    memcpy(s.r_irq, c.R_IRQ, sizeof(s.r_irq));
    memcpy(s.r_und, c.R_UND, sizeof(s.r_und));
    s.cur_instr = c.CurInstr;
    s.next_instr[0] = c.NextInstr[0];
    s.next_instr[1] = c.NextInstr[1];
    s.code_cycles = static_cast<u32>(c.CodeCycles);
    s.code_region = c.CodeRegion;
    s.data_cycles = static_cast<u32>(c.DataCycles);
    s.data_region = c.DataRegion;
    s.region_code_cycles = cpu == 9 ? static_cast<u32>(static_cast<const ARMv5&>(c).RegionCodeCycles) : 0;
}

bool Ref::FillPipeline(Vector& v)
{
    if (P->profile != v.profile) P->ApplyProfile(v.profile);
    std::vector<MemWord> undo;
    if (!P->Patch(v, undo)) return false;
    P->Load(v);
    NDS& n = *P->nds;
    ARM& c = v.cpu == 9 ? static_cast<ARM&>(n.ARM9) : static_cast<ARM&>(n.ARM7);
    // A jump only picks a new code pointer when the region changes.
    c.R[15] = v.address ^ 0x80000000;
    ClearRaised();
    c.JumpTo(v.address | (v.thumb ? 1 : 0));
    c.Cycles = 0;
    bool ok = Raised() == 0;
    State got {};
    Store(c, v.cpu, got);
    P->Unpatch(undo);
    v.pre.r[15] = got.r[15];
    v.pre.cpsr = got.cpsr;
    v.pre.next_instr[0] = got.next_instr[0];
    v.pre.next_instr[1] = got.next_instr[1];
    v.pre.code_cycles = got.code_cycles;
    v.pre.code_region = got.code_region;
    v.pre.region_code_cycles = got.region_code_cycles;
    return ok;
}

// Finds the words the instruction changed, records them and puts them back.
bool Ref::Impl::Diff(Vector& out)
{
    u32 count = 0;
    bool fits = true;
    auto scan = [&](u32 id, u32 from, u32 bytes)
    {
        if (memcmp(mem[id] + from, shadow[id].data() + from, bytes) == 0) return;
        for (u32 off = from; off < from + bytes; off += 4)
        {
            if (memcmp(mem[id] + off, shadow[id].data() + off, 4) == 0) continue;
            if (count < kPostMem)
            {
                out.post_mem[count].where = id << 24 | off;
                memcpy(&out.post_mem[count].value, mem[id] + off, 4);
                count++;
            }
            else fits = false;
            memcpy(mem[id] + off, shadow[id].data() + off, 4);
        }
    };
    // Main RAM first, pages in address order, so the list has one order.
    for (size_t i = 1; i < g_dirty.size(); i++)
        for (size_t j = i; j && g_dirty[j] < g_dirty[j - 1]; j--) std::swap(g_dirty[j], g_dirty[j - 1]);
    for (u32 page : g_dirty)
    {
        scan(MainRam, page * g_page, g_page);
        mprotect(g_main + page * g_page, g_page, PROT_READ);
    }
    g_dirty.clear();
    for (u32 id = SharedWram; id <= Dtcm; id++) scan(id, 0, kMemSize[id]);
    out.n_post_mem = count;
    return fits;
}

bool Ref::Run(const Vector& in, Vector& out)
{
    if (P->profile != in.profile) P->ApplyProfile(in.profile);

    out = in;
    out.exception = 0;
    out.handler = kNoHandler;
    out.cycles = out.halted = 0;
    out.n_post_mem = 0;
    memset(&out.post, 0, sizeof(out.post));
    memset(&out.cp15, 0, sizeof(out.cp15));
    memset(out.post_mem, 0, sizeof(out.post_mem));

    std::vector<MemWord> undo;
    if (!P->Patch(in, undo)) return false;
    P->Load(in);

    NDS& n = *P->nds;
    ARM& c = in.cpu == 9 ? static_cast<ARM&>(n.ARM9) : static_cast<ARM&>(n.ARM7);
    melonDS::u64& now = in.cpu == 9 ? n.ARM9Timestamp : n.ARM7Timestamp;
    melonDS::u64& end = in.cpu == 9 ? n.ARM9Target : n.ARM7Target;
    // Some instructions cost no cycles, so "run until the timestamp moves" would
    // run two. Cycles already on the counter end the loop after exactly one.
    constexpr melonDS::s32 kBias = 100000;
    c.Cycles = kBias;
    now = 0;
    end = 1;
    g_hit = -1;
    ClearRaised();
    if (in.cpu == 9) n.ARM9.Execute<melonDS::CPUExecuteMode::Interpreter>();
    else n.ARM7.Execute<melonDS::CPUExecuteMode::Interpreter>();

    // A halting instruction leaves its cycles on the counter instead.
    out.cycles = static_cast<u32>(c.Halted ? c.Cycles - kBias : static_cast<melonDS::s64>(now) - kBias);
    out.halted = c.Halted;
    c.Cycles = 0;
    c.Halted = 0;
    out.handler = g_hit < 0 ? kNoHandler : static_cast<u16>(g_hit);
    out.exception = static_cast<u8>(Raised());
    if (g_hit >= 0)
    {
        const std::string& name = HandlerNames()[g_hit];
        if (name == "A_SVC" || name == "T_SVC") out.exception |= ExSwi;
        P->hits[in.cpu == 9 ? 0 : 1][g_hit]++;
    }
    Store(c, in.cpu, out.post);
    P->ReadCp15(out.cp15);
    for (u32 i = 0; i < 16; i++)
        if (out.ignore_mask & (1u << i)) out.post.r[i] = 0;

    bool fits = P->Diff(out);
    P->Unpatch(undo);
    if (memcmp(&out.cp15, &P->profiles[in.profile].cp15, sizeof(Cp15)) != 0 ||
        (g_hit >= 0 && HandlerNames()[g_hit] == "A_MCR"))
        P->ApplyProfile(in.profile);
    return fits;
}
}
