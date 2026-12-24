// SPDX-License-Identifier: GPL-3.0-or-later
// Chooses what to run. Nothing here decides a result: every expected value
// comes from the reference. The code below only has to keep an instruction away
// from device registers and give it operands worth testing.
#include "gen.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

#include "ARM.h"
#include "handler_names.inc"

namespace cpufuzz
{
namespace
{
constexpr u32 kRandomPerHandler = 64;
constexpr int kAttempts = 40;

enum Mode : u32 { Usr = 0x10, Fiq = 0x11, Irq = 0x12, Svc = 0x13, Abt = 0x17, Und = 0x1B, Sys = 0x1F };
constexpr u32 kModes[] = {Usr, Fiq, Irq, Svc, Abt, Und, Sys};
// Reserved mode numbers the core treats in its own way.
constexpr u32 kOddModes[] = {0x14, 0x16, 0x18, 0x1A, 0x1D};

struct Rng
{
    u64 s;
    u64 Next()
    {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    u32 U32() { return static_cast<u32>(Next() >> 32); }
    u32 Below(u32 n) { return static_cast<u32>(Next() % n); }
    bool Chance(u32 percent) { return Below(100) < percent; }
    template <typename T, size_t N> T Pick(const T (&a)[N]) { return a[Below(N)]; }
};

constexpr u32 kEdges[] = {
    0, 1, 2, 3, 4, 7, 8, 30, 31, 32, 33, 0x7F, 0x80, 0xFF, 0x100, 0x101, 0x7FFF, 0x8000, 0xFFFF, 0x10000,
    0x00FFFFFF, 0x01000000, 0x3FFFFFFF, 0x40000000, 0x7FFF0000, 0x7FFFFFFE, 0x7FFFFFFF, 0x80000000,
    0x80000001, 0x80008000, 0xC0000000, 0xFF000000, 0xFFFF0000, 0xFFFF7FFF, 0xFFFF8000, 0xFFFFFF00,
    0xFFFFFF7F, 0xFFFFFFFE, 0xFFFFFFFF};

u32 Value(Rng& r)
{
    u32 k = r.Below(100);
    if (k < 40) return r.Pick(kEdges);
    if (k < 55) return r.Below(256);
    return r.U32();
}

struct Request
{
    u8 cpu = 9, thumb = 0, profile = 0;
    u32 opcode = 0;
    u64 seed = 0;
    int mode = -1;             // CPSR mode, or random
    int flags = -1;            // CPSR bits 31-27 (NZCVQ), or random
    int spsr = -1;             // every SPSR, or random ones
    u32 address = 0;           // of the instruction, 0 = random
    bool has_data = false;
    u32 data = 0;              // where a load or store should go
    bool has_loaded = false;
    u32 loaded = 0;            // the word a load should find
    std::vector<std::pair<int, u32>> regs;  // fixed register values
};

struct Range { bool any = false; u32 lo = 0, bytes = 0; bool to_pc = false; u32 pc_word = 0; };

const char* NameOf(bool thumb, u32 op)
{
    if (thumb) return kThumbNames[(op >> 6) & 0x3FF];
    return kArmNames[((op >> 4) & 0xF) | ((op >> 16) & 0xFF0)];
}

bool Starts(const char* name, const char* prefix) { return !strncmp(name, prefix, strlen(prefix)); }
bool Has(const char* name, const char* part) { return strstr(name, part) != nullptr; }

bool CondPasses(u32 cond, u32 cpsr)
{
    return cond == 0xE || (melonDS::ARM::ConditionTable[cond] & (1 << (cpsr >> 28)));
}

// The handler the core will dispatch, or null if the condition fails.
const char* Dispatched(const Vector& v)
{
    if (v.thumb) return NameOf(true, v.opcode);
    if (CondPasses(v.opcode >> 28, v.pre.cpsr)) return NameOf(false, v.opcode);
    if (v.cpu == 9 && (v.opcode & 0xFE000000) == 0xFA000000) return "A_BLX_IMM";
    return nullptr;
}

bool Forbidden(u32 lo, u32 bytes)
{
    // IO, palette, VRAM, OAM, cartridge: device behaviour, not the CPU's.
    for (u32 i = 0; i < bytes; i += 4)
    {
        u32 a = lo + i;
        if (a >= 0x04000000 && a < 0x0B000000) return true;
    }
    return false;
}

// Register value as an instruction reads it.
u32 Reg(const Vector& v, u32 i) { return i == 15 ? v.address + (v.thumb ? 4 : 8) : v.pre.r[i]; }

enum class Kind { None, Word, Half, Swap, Block,
                  TReg, TImm, TSp, TPcRel, TPush, TPop, TMultiple };

Kind KindOf(const char* n)
{
    if (!n) return Kind::None;
    if (Starts(n, "A_LDR_") || Starts(n, "A_STR_") || Starts(n, "A_LDRB_") || Starts(n, "A_STRB_")) return Kind::Word;
    if (Starts(n, "A_STRH_") || Starts(n, "A_LDRH_") || Starts(n, "A_LDRSB_") || Starts(n, "A_LDRSH_") ||
        Starts(n, "A_LDRD_") || Starts(n, "A_STRD_")) return Kind::Half;
    if (Starts(n, "A_SWP")) return Kind::Swap;
    if (!strcmp(n, "A_LDM") || !strcmp(n, "A_STM")) return Kind::Block;
    if (!strcmp(n, "T_LDR_PCREL")) return Kind::TPcRel;
    if (Has(n, "_SPREL") && !Starts(n, "T_ADD")) return Kind::TSp;
    if (!strcmp(n, "T_PUSH")) return Kind::TPush;
    if (!strcmp(n, "T_POP")) return Kind::TPop;
    if (!strcmp(n, "T_STMIA") || !strcmp(n, "T_LDMIA")) return Kind::TMultiple;
    bool mem = Starts(n, "T_STR") || Starts(n, "T_LDR");
    if (mem && Has(n, "_REG")) return Kind::TReg;
    if (mem && Has(n, "_IMM")) return Kind::TImm;
    return Kind::None;
}

u32 Shifted(const Vector& v, const char* n, u32 x, u32 s)
{
    if (Has(n, "_LSL")) return x << s;
    if (Has(n, "_LSR")) return s ? x >> s : 0;
    if (Has(n, "_ASR")) return static_cast<u32>(static_cast<std::int32_t>(x) >> (s ? s : 31));
    if (s) return (x >> s) | (x << (32 - s));
    return (x >> 1) | ((v.pre.cpsr & 0x20000000) << 2);
}

u32 Offset(const Vector& v, const char* n, Kind k)
{
    u32 op = v.opcode, off;
    if (k == Kind::Word)
        off = Has(n, "_REG_") ? Shifted(v, n, Reg(v, op & 15), (op >> 7) & 31) : op & 0xFFF;
    else
        off = Has(n, "_REG") ? Reg(v, op & 15) : (op & 0xF) | ((op >> 4) & 0xF0);
    return (op & (1u << 23)) ? off : 0 - off;
}

u32 ThumbImm(const char* n, u32 op)
{
    if (!strcmp(n, "T_STR_IMM") || !strcmp(n, "T_LDR_IMM")) return (op >> 4) & 0x7C;
    if (Starts(n, "T_STRB") || Starts(n, "T_LDRB")) return (op >> 6) & 0x1F;
    return (op >> 5) & 0x3E;
}

// The data a load or store will touch, from the registers it starts with.
Range Predict(const Vector& v, const char* n)
{
    Range r;
    Kind k = KindOf(n);
    u32 op = v.opcode;
    u32 rn = (op >> 16) & 15;
    switch (k)
    {
    case Kind::None: return r;
    case Kind::Word:
    case Kind::Half:
    {
        u32 addr = Reg(v, rn) + (Has(n, "_POST") ? 0 : Offset(v, n, k));
        r.lo = addr & ~3u;
        r.bytes = (Has(n, "LDRD") || Has(n, "STRD")) ? 8 : 4;
        if (Starts(n, "A_LDR_") && ((op >> 12) & 15) == 15) { r.to_pc = true; r.pc_word = r.lo; }
        break;
    }
    case Kind::Swap:
        r.lo = Reg(v, rn) & ~3u;
        r.bytes = 4;
        break;
    case Kind::Block:
    {
        u32 count = __builtin_popcount(op & 0xFFFF);
        bool up = op & (1u << 23), pre = op & (1u << 24);
        u32 first = up ? Reg(v, rn) + (pre ? 4 : 0) : Reg(v, rn) - 4 * count + (pre ? 0 : 4);
        r.lo = first & ~3u;
        r.bytes = 4 * count;
        if ((op & (1u << 20)) && (op & 0x8000)) { r.to_pc = true; r.pc_word = r.lo + 4 * (count - 1); }
        break;
    }
    case Kind::TReg:
        r.lo = (Reg(v, (op >> 3) & 7) + Reg(v, (op >> 6) & 7)) & ~3u;
        r.bytes = 4;
        break;
    case Kind::TImm:
        r.lo = (Reg(v, (op >> 3) & 7) + ThumbImm(n, op)) & ~3u;
        r.bytes = 4;
        break;
    case Kind::TSp:
        r.lo = (v.pre.r[13] + ((op & 0xFF) << 2)) & ~3u;
        r.bytes = 4;
        break;
    case Kind::TPcRel:
        r.lo = ((Reg(v, 15) & ~2u) + ((op & 0xFF) << 2)) & ~3u;
        r.bytes = 4;
        break;
    case Kind::TPush:
    case Kind::TPop:
    {
        u32 count = __builtin_popcount(op & 0x1FF);
        r.lo = (k == Kind::TPush ? v.pre.r[13] - 4 * count : v.pre.r[13]) & ~3u;
        r.bytes = 4 * count;
        if (k == Kind::TPop && (op & 0x100)) { r.to_pc = true; r.pc_word = r.lo + 4 * (count - 1); }
        break;
    }
    case Kind::TMultiple:
        r.lo = Reg(v, (op >> 8) & 7) & ~3u;
        r.bytes = 4 * __builtin_popcount(op & 0xFF);
        break;
    }
    r.any = r.bytes != 0;
    return r;
}

// Where an address lands, following the reference's maps. -1: nothing is there.
std::int64_t Physical(int cpu, const Profile& p, u32 addr, bool code)
{
    auto at = [](u32 id, u32 off) { return static_cast<std::int64_t>(id << 24 | (off & ~3u)); };
    u32 wram = p.wramcnt & 3;
    if (cpu == 9)
    {
        if (addr < p.cp15.itcm_size) return at(Itcm, addr & 0x7FFF);
        if (!code && (addr & p.cp15.dtcm_mask) == p.cp15.dtcm_base) return at(Dtcm, addr & 0x3FFF);
        if ((addr & 0xFFFFF000) == 0xFFFF0000) return at(Bios9, addr & 0xFFF);
        if ((addr >> 24) == 2) return at(MainRam, addr & 0x3FFFFF);
        if ((addr >> 24) == 3)
        {
            if (wram == 0) return at(SharedWram, addr & 0x7FFF);
            if (wram == 1) return at(SharedWram, 0x4000 + (addr & 0x3FFF));
            if (wram == 2) return at(SharedWram, addr & 0x3FFF);
        }
        return -1;
    }
    if (addr < 0x4000) return at(Bios7, addr);
    if ((addr >> 24) == 2) return at(MainRam, addr & 0x3FFFFF);
    if (addr >= 0x03000000 && addr < 0x03800000)
    {
        if (wram == 0) return at(Arm7Wram, addr & 0xFFFF);
        if (wram == 1) return at(SharedWram, addr & 0x3FFF);
        if (wram == 2) return at(SharedWram, 0x4000 + (addr & 0x3FFF));
        return at(SharedWram, addr & 0x7FFF);
    }
    if (addr >= 0x03800000 && addr < 0x04000000) return at(Arm7Wram, addr & 0xFFFF);
    return -1;
}

u32 CodeAddress(int cpu, const Profile& p, Rng& r)
{
    u32 k = r.Below(100), a;
    if (cpu == 9)
    {
        if (k < 62) a = 0x02004000 + r.Below(0x1F0000);
        else if (k < 70 && p.cp15.itcm_size) a = (p.cp15.itcm_size > 0x8000 ? 0x01FF8000 : 0) + 0x40 + r.Below(0x7F00);
        else if (k < 78) a = 0x03000000 + r.Below(0x3F00);
        else if (k < 85) a = 0xFFFF0000 + 0x40 + r.Below(0xF00);
        else if (k < 91) a = 0x02000000 + r.Below(64) * 0x1000 + 0xFF8 + r.Below(8);  // page ends
        else if (k < 95) a = 0x02010000 + r.Below(64) * 32 + 0x18 + r.Below(12);      // cache line ends
        else if (k < 97) a = 0x02FFFFF0 + r.Below(16);
        else a = 0x02400000 + r.Below(0x100000);                                      // main RAM mirror
    }
    else
    {
        if (k < 45) a = 0x02004000 + r.Below(0x1F0000);
        else if (k < 70) a = 0x03800000 + r.Below(0xFF00);
        else if (k < 80) a = 0x037F8000 + r.Below(0x7F00);
        else if (k < 90) a = 0x00000040 + r.Below(0x3F00);
        else if (k < 93) a = 0x037FFFF0 + r.Below(32);
        else if (k < 96) a = 0x00007FF0 + (r.Below(2) << 23) * 4 + 0x02000000 + r.Below(32);  // 32 KiB edges
        else a = 0x02FFFFF0 + r.Below(16);
    }
    return a;
}

u32 DataAddress(int cpu, const Profile& p, Rng& r)
{
    u32 k = r.Below(100), a;
    const Cp15& c = p.cp15;
    if (k < 8)
    {
        // Within 32 bytes of where one memory ends and another begins.
        u32 edges9[] = {0x02000000, 0x02400000, 0x03000000, 0x03800000, 0xFFFF0000, 0xFFFF1000, 0x02100000, 0x01000000,
                        c.itcm_size ? c.itcm_size : 0x8000, c.dtcm_mask ? c.dtcm_base : 0x027E0000,
                        c.dtcm_mask ? c.dtcm_base + (~c.dtcm_mask + 1) : 0x027E4000, 0x00000000};
        u32 edges7[] = {0x02000000, 0x02400000, 0x03000000, 0x03800000, 0x00004000, 0x00008000, 0x0380FFFC, 0x00000000};
        u32 base = cpu == 9 ? r.Pick(edges9) : r.Pick(edges7);
        a = base - 32 + r.Below(64);
    }
    else if (cpu == 9)
    {
        if (k < 40) a = 0x02000000 + r.Below(0x400000);
        else if (k < 45) a = 0x02400000 + r.Below(0xC00000);
        else if (k < 60 && c.dtcm_mask) a = c.dtcm_base + r.Below(std::min(~c.dtcm_mask + 1, 0x100000u));
        else if (k < 70 && c.itcm_size) a = r.Below(std::min(c.itcm_size, 0x02000000u));
        else if (k < 80) a = 0x03000000 + r.Below(0x10000);
        else if (k < 87) a = 0xFFFF0000 + r.Below(0x1000);
        else
        {
            u32 unmapped[] = {0x01000000, 0x0B000000, 0x0C123450, 0x10000000, 0x80000000, 0xF0000000, 0xFFFF2000,
                              0x00800000};
            a = r.Pick(unmapped) + r.Below(0x1000);
        }
    }
    else
    {
        if (k < 40) a = 0x02000000 + r.Below(0x400000);
        else if (k < 45) a = 0x02400000 + r.Below(0xC00000);
        else if (k < 65) a = 0x03800000 + r.Below(0x10000);
        else if (k < 80) a = 0x03000000 + r.Below(0x800000);
        else if (k < 88) a = r.Below(0x4000);
        else
        {
            u32 unmapped[] = {0x00004000, 0x00100000, 0x01000000, 0x0B000000, 0x10000000, 0x80000000, 0xFFFF0000,
                              0xF0000000};
            a = r.Pick(unmapped) + r.Below(0x1000);
        }
    }
    if (!r.Chance(35)) a &= ~3u;
    return a;
}

u32 CodeTarget(int cpu, const Profile& p, Rng& r)
{
    return (CodeAddress(cpu, p, r) & ~1u) | (r.Chance(50) ? 1 : 0);
}

u32 RandomPsr(Rng& r)
{
    u32 mode = r.Chance(92) ? r.Pick(kModes) : r.Pick(kOddModes);
    return (r.U32() & 0xF80000E0) | mode;
}

// Adds a word to the memory a vector starts with. Code words are placed first
// and are never overwritten by data.
void Poke(Vector& v, const Profile& p, u32 addr, u32 value, u32 mask, bool code, u32 code_words)
{
    std::int64_t where = Physical(v.cpu, p, addr, code);
    if (where < 0) return;
    u32 i = 0;
    while (i < v.n_pre_mem && v.pre_mem[i].where != static_cast<u32>(where)) i++;
    if (!code && i < code_words) return;
    if (i == v.n_pre_mem)
    {
        if (i == kPreMem) return;
        v.pre_mem[i] = {static_cast<u32>(where), Background(where >> 24, where & 0xFFFFFF)};
        v.n_pre_mem++;
    }
    v.pre_mem[i].value = (v.pre_mem[i].value & ~mask) | (value & mask);
}

u32 RotateLeft(u32 x, u32 s) { return s ? (x << s) | (x >> (32 - s)) : x; }

// Operand values that make each kind of instruction do something sensible.
struct Shaper
{
    Vector& v;
    const Profile& p;
    const Request& q;
    Rng& r;
    u32 locked = 0;

    void Set(u32 i, u32 value)
    {
        if (i != 15 && !(locked >> i & 1)) v.pre.r[i] = value;
    }

    void Memory(const char* n, Kind k)
    {
        u32 op = v.opcode, rn = (op >> 16) & 15, rm = op & 15;
        u32 t = q.has_data ? q.data : DataAddress(v.cpu, p, r);
        switch (k)
        {
        case Kind::Word:
        case Kind::Half:
        {
            bool reg = Has(n, "_REG");
            if (reg && rm != rn && r.Chance(70)) Set(rm, r.Below(0x400));
            u32 off = Offset(v, n, k);
            bool post = Has(n, "_POST");
            if (rn == 15)
            {
                if (reg && rm != 15) Set(rm, r.Below(0x800));
            }
            else if (reg && rn == rm) Set(rn, t >> 1);
            else Set(rn, post ? t : t - off);
            break;
        }
        case Kind::Swap:
        case Kind::Block: Set(rn, t); break;
        case Kind::TReg:
        {
            u32 rb = (op >> 3) & 7, ro = (op >> 6) & 7;
            if (rb == ro) { Set(rb, t >> 1); break; }
            if (r.Chance(70)) Set(ro, r.Below(0x400));
            Set(rb, t - v.pre.r[ro]);
            break;
        }
        case Kind::TImm: Set((op >> 3) & 7, t - ThumbImm(n, op)); break;
        case Kind::TSp: Set(13, t - ((op & 0xFF) << 2)); break;
        case Kind::TPush:
        case Kind::TPop: Set(13, t); break;
        case Kind::TMultiple: Set((op >> 8) & 7, t); break;
        default: break;
        }
    }

    // Registers that end up in the PC.
    void Jumps(const char* n)
    {
        if (!n) return;
        u32 op = v.opcode;
        auto target = [&] { return CodeTarget(v.cpu, p, r); };
        if (!strcmp(n, "A_BX") || !strcmp(n, "A_BLX_REG"))
        {
            if (r.Chance(85)) Set(op & 15, target());
        }
        else if (!strcmp(n, "T_BX") || !strcmp(n, "T_BLX_REG"))
        {
            if (r.Chance(85)) Set((op >> 3) & 15, target());
        }
        else if (!strcmp(n, "T_BL_LONG_2")) Set(14, target() - ((op & 0x7FF) << 1));
        else if (!strcmp(n, "T_ADD_HIREG") || !strcmp(n, "T_MOV_HIREG"))
        {
            u32 rd = (op & 7) | ((op >> 4) & 8), rs = (op >> 3) & 15;
            if (rd == 15 && r.Chance(90)) Set(rs, n[2] == 'A' ? target() - (v.address + 4) : target());
        }
        else if (!v.thumb && ((op >> 12) & 15) == 15 && (op & 0x0C000000) == 0 && KindOf(n) == Kind::None)
        {
            // Data processing that writes the PC: keep the result near code.
            u32 alu = (op >> 21) & 15, rn = (op >> 16) & 15, rm = op & 15;
            bool imm = op & (1u << 25), moves = alu == 13 || alu == 15;
            if (!imm && (op & 0x10)) Set((op >> 8) & 15, r.Chance(60) ? 0 : r.Below(8));
            u32 t = target();
            if (alu == 15) t = ~t;
            if (imm)
            {
                if (!moves) Set(rn, t);
            }
            else if (moves) Set(rm, t);
            else
            {
                Set(rn, t);
                Set(rm, r.Chance(50) ? r.Below(0x40) * 4 : 0);
                if (alu == 0 || alu == 1) Set(rm, alu == 0 ? 0xFFFFFFFF : 0);
            }
        }
    }
};

u32 UbFromOperands(const Vector& v, const char* n)
{
    if (!n) return 0;
    u32 op = v.opcode, ub = 0;
    auto carry_shift = [&](char kind, u32 s)
    {
        if (kind == 'L' && s == 1) ub |= UbShift31;               // LSL: 1 << (32 - s)
        if (kind == 'R' && (s == 32)) ub |= UbShift31;            // LSR: 1 << 31
        if (kind == 'A' && s > 31) ub |= UbShift31;               // ASR: 1 << 31
        if (kind == 'O' && s == 32) ub |= UbShift31;              // ROR: 1 << (s - 1)
        if (kind == 'O' && s > 32) ub |= UbShiftCount;
    };
    bool logical = false;
    for (const char* k : {"A_AND_", "A_EOR_", "A_ORR_", "A_MOV_", "A_BIC_", "A_MVN_"})
        logical |= Starts(n, k) && Has(n, "_S");
    logical |= Starts(n, "A_TST_") || Starts(n, "A_TEQ_");
    if (logical && Has(n, "_REG_"))
    {
        char kind = Has(n, "_LSL_") ? 'L' : Has(n, "_LSR_") ? 'R' : Has(n, "_ASR_") ? 'A' : 'O';
        size_t len = strlen(n);
        const char* tail = n + len - (Has(n, "_REG_S") ? 6 : 4);
        if (!strncmp(tail, "_REG", 4)) carry_shift(kind, Reg(v, (op >> 8) & 15) & 0xFF);
        else
        {
            u32 s = (op >> 7) & 31;
            if (kind == 'L' && s == 1) ub |= UbShift31;
            if ((kind == 'R' || kind == 'A') && s == 0) ub |= UbShift31;
        }
    }
    u32 ti = (op >> 6) & 31;
    if (!strcmp(n, "T_LSL_IMM") && ti == 1) ub |= UbShift31;
    if ((!strcmp(n, "T_LSR_IMM") || !strcmp(n, "T_ASR_IMM")) && ti == 0) ub |= UbShift31;
    if (v.thumb)
    {
        u32 s = v.pre.r[(op >> 3) & 7] & 0xFF;
        if (!strcmp(n, "T_LSL_REG")) carry_shift('L', s);
        if (!strcmp(n, "T_LSR_REG")) carry_shift('R', s);
        if (!strcmp(n, "T_ASR_REG")) carry_shift('A', s);
        if (!strcmp(n, "T_ROR_REG")) carry_shift('O', s);
    }
    bool halfwords = !strcmp(n, "A_SMLALxy") && v.cpu == 9;
    if (!strcmp(n, "A_SMLAL") || halfwords)
    {
        u32 rm = Reg(v, op & 15), rs = Reg(v, (op >> 8) & 15);
        std::int64_t product;
        if (halfwords)
        {
            std::int16_t a = static_cast<std::int16_t>((op & 0x20) ? rm >> 16 : rm);
            std::int16_t b = static_cast<std::int16_t>((op & 0x40) ? rs >> 16 : rs);
            product = static_cast<std::int64_t>(a) * b;
        }
        else product = static_cast<std::int64_t>(static_cast<std::int32_t>(rm)) * static_cast<std::int32_t>(rs);
        std::int64_t acc = static_cast<std::int64_t>(static_cast<u64>(Reg(v, (op >> 12) & 15)) |
                                                     static_cast<u64>(Reg(v, (op >> 16) & 15)) << 32), sum;
        if (__builtin_add_overflow(product, acc, &sum)) ub |= UbSigned64;
    }
    if (!strcmp(n, "A_MCR") && v.cpu == 9 && ((op >> 8) & 15) == 15 && (v.pre.cpsr & 0x1F) != Usr)
    {
        u32 id = ((op >> 16) & 15) << 8 | (op & 15) << 4 | ((op >> 5) & 7);
        // The shift only happens while that TCM is enabled.
        if ((id == 0x910 && (v.cp15.control & 1 << 16)) || (id == 0x911 && (v.cp15.control & 1 << 18)))
        {
            u32 size = (Reg(v, (op >> 12) & 15) >> 1) & 0x1F;
            if (size >= 23) ub |= UbTcmShift;
        }
    }
    return ub;
}

struct Stats { u64 made = 0, dropped = 0; };

// One attempt at a request. False: try again with other random operands.
bool Attempt(Ref& ref, const std::vector<Profile>& profiles, const Request& q, Rng& r, Vector& out)
{
    const Profile& p = profiles[q.profile];
    Vector v {};
    v.cpu = q.cpu;
    v.thumb = q.thumb;
    v.profile = q.profile;
    v.opcode = q.thumb ? q.opcode & 0xFFFF : q.opcode;
    v.address = q.address ? q.address : CodeAddress(q.cpu, p, r);
    v.address &= q.thumb ? ~1u : ~3u;

    State& s = v.pre;
    for (u32& x : s.r) x = Value(r);
    for (u32& x : s.r_fiq) x = Value(r);
    for (u32 i = 0; i < 2; i++) { s.r_svc[i] = Value(r); s.r_abt[i] = Value(r); s.r_irq[i] = Value(r); s.r_und[i] = Value(r); }
    u32 spsr[5];
    for (u32& x : spsr) x = q.spsr >= 0 ? static_cast<u32>(q.spsr) : RandomPsr(r);
    s.r_fiq[7] = spsr[0]; s.r_svc[2] = spsr[1]; s.r_abt[2] = spsr[2]; s.r_irq[2] = spsr[3]; s.r_und[2] = spsr[4];

    u32 mode = q.mode >= 0 ? static_cast<u32>(q.mode) : r.Chance(96) ? r.Pick(kModes) : r.Pick(kOddModes);
    u32 flags = q.flags >= 0 ? static_cast<u32>(q.flags) : r.Below(32);
    s.cpsr = flags << 27 | (r.U32() & 0xC0) | (q.thumb ? 0x20 : 0) | mode;
    s.r[15] = v.address + (q.thumb ? 2 : 4);
    s.cur_instr = r.U32();
    s.data_cycles = 1 + r.Below(40);
    u32 regions[] = {0x02000040, 0x03000040, 0x03800040, 0x00000040, 0x0B000040, 0xFFFF0040};
    s.data_region = r.Pick(regions);

    const char* n = Dispatched(v);
    Shaper shape {v, p, q, r};
    // PSR and CP15 moves read a register whose contents decide what happens.
    if (n && !strcmp(n, "A_MSR_REG") && r.Chance(80)) shape.Set(v.opcode & 15, RandomPsr(r));
    for (auto& [i, value] : q.regs) { s.r[i] = value; shape.locked |= 1u << i; }

    Kind kind = KindOf(n);
    if (kind != Kind::None) shape.Memory(n, kind);
    shape.Jumps(n);

    Range data = n ? Predict(v, n) : Range {};
    if (data.any && Forbidden(data.lo, data.bytes)) return false;

    // The instruction and the one after it, as the memory holds them.
    if (q.thumb)
    {
        for (u32 i = 0; i < 2; i++)
        {
            u32 a = v.address + 2 * i, half = i ? r.U32() & 0xFFFF : v.opcode;
            Poke(v, p, a, half << (8 * (a & 2)), 0xFFFFu << (8 * (a & 2)), true, 0);
        }
    }
    else
    {
        Poke(v, p, v.address, v.opcode, ~0u, true, 0);
        Poke(v, p, v.address + 4, r.U32(), ~0u, true, 0);
    }
    if (!v.n_pre_mem) return false;  // nothing backs the code address
    u32 code_words = v.n_pre_mem;

    if (data.to_pc)
    {
        u32 target = q.has_loaded ? q.loaded : CodeTarget(q.cpu, p, r);
        if (kind == Kind::Word)
        {
            u32 addr = Reg(v, (v.opcode >> 16) & 15) + (Has(n, "_POST") ? 0 : Offset(v, n, kind));
            target = RotateLeft(target, (addr & 3) * 8);
        }
        Poke(v, p, data.pc_word, target, ~0u, false, code_words);
    }
    if (data.any && (q.has_loaded || r.Chance(50)))
        for (u32 i = 0; i < data.bytes && i < 12; i += 4)
            if (!data.to_pc || data.lo + i != data.pc_word)
                Poke(v, p, data.lo + i, q.has_loaded ? q.loaded : Value(r), ~0u, false, code_words);

    Vector filled = v;
    if (!ref.FillPipeline(filled)) return false;
    u32 fetched = q.thumb ? filled.pre.next_instr[0] & 0xFFFF : filled.pre.next_instr[0];
    if (fetched != v.opcode) return false;
    v = filled;

    if (!ref.Run(v, out)) return false;
    if (!Marks(out, v.ignore_mask, v.ub_mask)) return false;
    if (v.ignore_mask)
    {
        if (!ref.Run(v, out)) return false;
    }
    else out.ub_mask = v.ub_mask;

    // The jump landed in device space: the words fetched there are not the CPU's.
    if (out.post.r[15] >= 0x04000000 && out.post.r[15] < 0x0B000000) return false;
    if (out.post.data_region != v.pre.data_region && Forbidden(out.post.data_region & ~3u, 4))
    {
        fprintf(stderr, "cpufuzz: %s reached %08x, which it was predicted not to\n", n ? n : "-",
                out.post.data_region);
        abort();
    }
    return true;
}

// ---- encodings ---------------------------------------------------------------

u32 AluImmShift(u32 cond, u32 alu, u32 s, u32 rn, u32 rd, u32 amount, u32 type, u32 rm)
{
    return cond << 28 | alu << 21 | s << 20 | rn << 16 | rd << 12 | amount << 7 | type << 5 | rm;
}
u32 AluRegShift(u32 cond, u32 alu, u32 s, u32 rn, u32 rd, u32 rs, u32 type, u32 rm)
{
    return cond << 28 | alu << 21 | s << 20 | rn << 16 | rd << 12 | rs << 8 | type << 5 | 0x10 | rm;
}
u32 Coproc(bool load, u32 cp, u32 id, u32 rd, u32 opc1 = 0)
{
    return 0xEE000010 | opc1 << 21 | (load ? 1u << 20 : 0) | (id >> 8) << 16 | rd << 12 | cp << 8 |
           (id & 7) << 5 | ((id >> 4) & 15);
}

constexpr u32 kCp15Ids[] = {
    0x000, 0x001, 0x002, 0x003, 0x004, 0x005, 0x006, 0x007, 0x100, 0x200, 0x201, 0x300, 0x500, 0x501, 0x502,
    0x503, 0x600, 0x601, 0x610, 0x611, 0x620, 0x621, 0x630, 0x631, 0x640, 0x641, 0x650, 0x651, 0x660, 0x661,
    0x670, 0x671, 0x704, 0x750, 0x751, 0x752, 0x761, 0x762, 0x782, 0x7A1, 0x7A2, 0x910, 0x911, 0xD01, 0xF00,
    0xF10, 0xF20, 0xF30, 0xF40, 0xF80,
    // ids the core does not know
    0x008, 0x101, 0x202, 0x400, 0x504, 0x700, 0x770, 0x900, 0x912, 0xA00};

u32 Cp15Value(u32 id, Rng& r)
{
    if (id == 0x100)
    {
        u32 known[] = {0x0005707D, 0x00000078, 0x00002078, 0x0005707C, 0x00012078, 0x00042078};
        u32 bits = 1u << r.Below(20);
        return r.Chance(30) ? r.U32() & ~0x2000u : r.Pick(known) ^ (r.Chance(60) ? bits : 0);
    }
    if ((id & 0xF00) == 0x600)
    {
        u32 bases[] = {0x02000000, 0x03000000, 0x04000000, 0xFFFF0000, 0x027E0000, 0x00000000};
        return r.Pick(bases) | (r.Below(32) << 1) | r.Below(2);
    }
    if (id == 0x910) return (r.Chance(50) ? 0x027E0000 : r.U32() & 0xFFFFF000) | (r.Below(32) << 1);
    if (id == 0x911) return r.Chance(60) ? r.Below(32) << 1 : r.U32();
    if (id >= 0x200 && id < 0x600) return r.Chance(50) ? r.U32() : (r.Below(2) ? 0x33333333 : 0x00000042);
    return Value(r);
}

// ---- the request list --------------------------------------------------------

struct Builder
{
    const std::vector<Profile>& profiles;
    Rng r;
    std::vector<Request> list;

    u8 AnyProfile()
    {
        u32 k = r.Below(100);
        return k < 40 ? 0 : static_cast<u8>(1 + (k - 40) * (profiles.size() - 1) / 60);
    }

    Request& Add(int cpu, bool thumb, u32 opcode)
    {
        Request q;
        q.cpu = static_cast<u8>(cpu);
        q.thumb = thumb;
        q.opcode = opcode;
        q.profile = AnyProfile();
        q.seed = r.Next();
        list.push_back(std::move(q));
        return list.back();
    }

    // A register number, with R13 and R15 more often than chance.
    u32 AnyReg()
    {
        u32 k = r.Below(100);
        return k < 7 ? 15 : k < 12 ? 13 : r.Below(16);
    }

    u32 ArmOpcode(u32 index, u32 cond)
    {
        u32 op = cond << 28 | (index >> 4) << 20 | (index & 0xF) << 4;
        op |= AnyReg() << 16 | AnyReg() << 12 | AnyReg();
        u32 high = AnyReg();
        // Bits 8-11 are a register, the top of a shift amount or of an immediate.
        if (r.Chance(50)) high = r.Below(16);
        return op | high << 8;
    }

    void RandomPerHandler(u32 per_handler)
    {
        std::vector<std::string> names;
        std::vector<std::vector<u32>> arm, thumb;
        auto slot = [&](std::vector<std::vector<u32>>& into, std::vector<const char*>& seen, const char* n, u32 i)
        {
            size_t k = 0;
            while (k < seen.size() && strcmp(seen[k], n)) k++;
            if (k == seen.size()) { seen.push_back(n); into.emplace_back(); }
            into[k].push_back(i);
        };
        std::vector<const char*> seen_arm, seen_thumb;
        for (u32 i = 0; i < 4096; i++) slot(arm, seen_arm, kArmNames[i], i);
        for (u32 i = 0; i < 1024; i++) slot(thumb, seen_thumb, kThumbNames[i], i);

        for (int cpu : {9, 7})
        {
            for (auto& indices : arm)
                for (u32 n = 0; n < per_handler; n++)
                {
                    u32 cond = r.Chance(78) ? 0xE : r.Below(16);
                    u32 op = ArmOpcode(indices[r.Below(indices.size())], cond);
                    Request& q = Add(cpu, false, op);
                    if (Starts(NameOf(false, op), "A_MCR") || Starts(NameOf(false, op), "A_MRC"))
                    {
                        // Mostly the coprocessor each CPU has, with an id it knows.
                        u32 cp = r.Chance(85) ? (cpu == 9 ? 15 : 14) : r.Below(16);
                        u32 id = r.Pick(kCp15Ids), rd = (op >> 12) & 15;
                        q.opcode = Coproc(op & (1u << 20), cp, id, rd, (op >> 21) & 7);
                        q.opcode = (q.opcode & 0x0FFFFFFF) | cond << 28;
                        if (rd != 15 && !(op & (1u << 20))) q.regs.push_back({rd, Cp15Value(id, r)});
                    }
                }
            for (auto& indices : thumb)
                for (u32 n = 0; n < per_handler; n++)
                    Add(cpu, true, indices[r.Below(indices.size())] << 6 | r.Below(64));
            // BLX immediate has no table entry.
            for (u32 n = 0; n < per_handler; n++) Add(cpu, false, 0xFA000000 | (r.U32() & 0x01FFFFFF));
        }
    }

    // One of each entry of both dispatch tables: a decoder can have the right handlers and
    // still pick the wrong one for some encodings.
    void EverySlot()
    {
        for (int cpu : {9, 7})
        {
            for (u32 i = 0; i < 4096; i++) Add(cpu, false, ArmOpcode(i, 0xE));
            for (u32 i = 0; i < 1024; i++) Add(cpu, true, i << 6 | r.Below(64));
        }
    }

    void Conditions()
    {
        for (int cpu : {9, 7})
            for (u32 cond = 0; cond < 16; cond++)
                for (u32 nzcv = 0; nzcv < 16; nzcv++)
                {
                    u32 ops[] = {
                        AluImmShift(cond, 13, 0, 0, 1, 0, 0, 2),          // MOV r1, r2
                        cond << 28 | 0x0A000000 | (r.U32() & 0xFFFF),     // B
                        cond << 28 | 0x0B000000 | (r.U32() & 0xFFFF),     // BL, BLX when cond is 15
                        cond << 28 | 0x012FFF13,                          // BX r3
                        cond << 28 | 0x05910004,                          // LDR r0, [r1, #4]
                        cond << 28 | 0x092D000F,                          // STMDB sp!, {r0-r3}
                    };
                    for (u32 op : ops) Add(cpu, false, op).flags = static_cast<int>(nzcv << 1 | r.Below(2));
                    if (cond < 14)
                        Add(cpu, true, 0xD000 | cond << 8 | r.Below(256)).flags = static_cast<int>(nzcv << 1);
                }
    }

    void Shifts()
    {
        constexpr u32 amounts[] = {0, 1, 2, 30, 31, 32, 33, 255, 256, 0x1FF, 0xFFFFFF00};
        constexpr u32 values[] = {0x80000001, 0x7FFFFFFE, 0xFFFFFFFF, 0x00000001, 0x80000000, 0xA5A5A5A5};
        for (int cpu : {9, 7})
        {
            for (u32 alu = 0; alu < 16; alu++)
                for (u32 s = (alu >= 8 && alu < 12) ? 1 : 0; s < 2; s++)
                    for (u32 type = 0; type < 4; type++)
                        for (u32 carry = 0; carry < 2; carry++)
                        {
                            for (u32 amount : amounts)
                            {
                                Request& q = Add(cpu, false, AluRegShift(0xE, alu, s, 1, 0, 2, type, 3));
                                q.flags = static_cast<int>(carry << 2 | (r.Below(32) & 0x1B));
                                q.regs = {{2, amount}, {3, r.Chance(70) ? r.Pick(values) : r.U32()}};
                            }
                            for (u32 amount : {0u, 1u, 2u, 16u, 31u})
                            {
                                Request& q = Add(cpu, false, AluImmShift(0xE, alu, s, 1, 0, amount, type, 3));
                                q.flags = static_cast<int>(carry << 2 | (r.Below(32) & 0x1B));
                                q.regs = {{3, r.Chance(70) ? r.Pick(values) : r.U32()}};
                            }
                        }
            for (u32 carry = 0; carry < 2; carry++)
            {
                for (u32 alu : {2u, 3u, 4u, 7u})  // LSL, LSR, ASR, ROR by register
                    for (u32 amount : amounts)
                        for (u32 value : values)
                        {
                            Request& q = Add(cpu, true, 0x4000 | alu << 6 | 2 << 3 | 3);
                            q.flags = static_cast<int>(carry << 2);
                            q.regs = {{2, amount}, {3, value}};
                        }
                for (u32 shift = 0; shift < 3; shift++)
                    for (u32 amount : {0u, 1u, 2u, 16u, 31u})
                        for (u32 value : values)
                        {
                            Request& q = Add(cpu, true, shift << 11 | amount << 6 | 2 << 3 | 3);
                            q.flags = static_cast<int>(carry << 2);
                            q.regs = {{2, value}};
                        }
            }
        }
    }

    // R13 and R15 in every register field of every handler.
    void SpecialRegisters()
    {
        std::vector<const char*> seen;
        for (u32 i = 0; i < 4096; i++)
        {
            const char* n = kArmNames[i];
            bool done = false;
            for (const char* s : seen) done |= !strcmp(s, n);
            if (done || !strcmp(n, "A_UNK")) continue;
            seen.push_back(n);
            for (int cpu : {9, 7})
                for (u32 reg : {13u, 15u})
                    for (u32 fields = 1; fields < 16; fields++)
                    {
                        // One field at a time, then pairs and all four.
                        if (__builtin_popcount(fields) == 3) continue;
                        u32 op = 0xE0000000 | (i >> 4) << 20 | (i & 0xF) << 4;
                        const u32 at[4] = {0, 8, 12, 16};
                        for (u32 f = 0; f < 4; f++) op |= (fields >> f & 1 ? reg : r.Below(13)) << at[f];
                        if (Starts(n, "A_MCR") || Starts(n, "A_MRC"))
                        {
                            u32 id = r.Pick(kCp15Ids);
                            op = Coproc(op & (1u << 20), cpu == 9 ? 15 : 14, id, (op >> 12) & 15);
                        }
                        Add(cpu, false, op);
                    }
        }
        for (int cpu : {9, 7})
        {
            for (u32 alu = 0; alu < 3; alu++)   // ADD, CMP, MOV with high registers
                for (u32 rd : {0u, 7u, 8u, 13u, 14u, 15u})
                    for (u32 rs : {0u, 7u, 8u, 13u, 14u, 15u})
                        for (u32 n = 0; n < 2; n++)
                            Add(cpu, true, 0x4400 | alu << 8 | (rd & 8) << 4 | rs << 3 | (rd & 7));
            for (u32 op : {0x4700u, 0x4780u})   // BX, BLX
                for (u32 rs = 0; rs < 16; rs++) Add(cpu, true, op | rs << 3);
        }
    }

    void BlockTransfers()
    {
        for (int cpu : {9, 7})
        {
            for (u32 bits = 0; bits < 32; bits++)      // P U S W L
                for (u32 rn : {0u, 4u, 13u, 14u, 15u, 9u})
                {
                    u32 self = 1u << rn;
                    u32 lists[] = {0, self, self | 1u << ((rn + 5) % 15), self | 0x0001, self | 0x4000,
                                   self | 0x8000, 0x8000, 0xFFFF, 0x7FFF, self | (r.U32() & 0xFFFF),
                                   r.U32() & 0xFFFF, (r.U32() & 0x7F00) | 0x8000};
                    for (u32 rlist : lists)
                    {
                        u32 op = 0xE8000000 | bits << 20 | rn << 16 | (rlist & 0xFFFF);
                        Request& q = Add(cpu, false, op);
                        if (bits & 4)  // S: the user bank matters in every mode
                            q.mode = static_cast<int>(r.Pick(kModes));
                    }
                }
            for (u32 l = 0; l < 2; l++)
            {
                u32 lists[] = {0x00, 0x01, 0x80, 0xFF, 0x0F, 0xF0, 0x55, 0xAA, 0x08, 0x10};
                for (u32 rlist : lists)
                    for (u32 n = 0; n < 4; n++)
                    {
                        Add(cpu, true, (l ? 0xBC00 : 0xB400) | (n & 1) << 8 | rlist);        // POP, PUSH
                        for (u32 rb = 0; rb < 8; rb++)
                            Add(cpu, true, 0xC000 | l << 11 | rb << 8 | rlist);              // STMIA, LDMIA
                    }
            }
        }
    }

    // Every load and store: each alignment, each memory, and transfers that
    // start in one memory and end in another.
    void Memories()
    {
        struct Op { bool thumb; u32 op; u32 size; };
        std::vector<Op> ops;
        std::vector<const char*> seen;
        for (u32 i = 0; i < 4096; i++)
        {
            const char* n = kArmNames[i];
            Kind k = KindOf(n);
            bool done = false;
            for (const char* s : seen) done |= !strcmp(s, n);
            if (done || k == Kind::None) continue;
            seen.push_back(n);
            u32 op = 0xE0000000 | (i >> 4) << 20 | (i & 0xF) << 4 | 1 << 16 | 2 << 12 | 3;
            if (k == Kind::Word && !Has(n, "_REG_")) op |= 8;
            if (k == Kind::Block) op = (op & 0xFFF00000) | 1 << 16 | 0x003D;
            ops.push_back({false, op, k == Kind::Block || Has(n, "RD_") ? 8u : 1u});
        }
        for (u32 i = 0; i < 1024; i += 1)
        {
            const char* n = kThumbNames[i];
            Kind k = KindOf(n);
            bool done = false;
            for (const char* s : seen) done |= !strcmp(s, n);
            if (done || k == Kind::None || k == Kind::TPcRel) continue;
            seen.push_back(n);
            u32 op = i << 6 | 0x11;
            if (k == Kind::TPush || k == Kind::TPop) op = (i << 6 | 0x3D) & ~0x100u;
            if (k == Kind::TMultiple) op = (i << 6 | 0x3D);
            ops.push_back({true, op, k == Kind::TPush || k == Kind::TPop || k == Kind::TMultiple ? 8u : 1u});
        }
        for (int cpu : {9, 7})
            for (const Op& o : ops)
                for (u8 profile = 0; profile < profiles.size(); profile++)
                {
                    const Cp15& c = profiles[profile].cp15;
                    std::vector<u32> places = {0x02001000, 0x03000100, 0x03800100, 0x0B000100, 0x00000100};
                    if (cpu == 9)
                    {
                        places.push_back(0xFFFF0100);
                        if (c.dtcm_mask) places.push_back(c.dtcm_base + 0x100);
                        if (c.itcm_size) places.push_back(c.itcm_size - 0x100);
                    }
                    for (u32 at : places)
                        for (u32 low = 0; low < 4; low++)
                        {
                            if (low && (at >> 24) != 2 && profile) continue;
                            Request& q = Add(cpu, o.thumb, o.op);
                            q.profile = profile;
                            q.has_data = true;
                            q.data = at + low + 4 * r.Below(16);
                        }
                    if (o.size < 8) continue;
                    std::vector<u32> edges = {0x02000000, 0x02400000, 0x03000000, 0x03800000};
                    if (cpu == 9)
                    {
                        edges.push_back(0xFFFF0000);
                        edges.push_back(0xFFFF1000);
                        if (c.dtcm_mask) { edges.push_back(c.dtcm_base); edges.push_back(c.dtcm_base - c.dtcm_mask); }
                        if (c.itcm_size) edges.push_back(c.itcm_size);
                    }
                    else { edges.push_back(0x00004000); edges.push_back(0x03810000); }
                    for (u32 edge : edges)
                        for (u32 back : {4u, 8u, 16u})
                        {
                            Request& q = Add(cpu, o.thumb, o.op);
                            q.profile = profile;
                            q.has_data = true;
                            q.data = edge - back;
                        }
                }
    }

    void LoadsAndJumpsToPc()
    {
        for (int cpu : {9, 7})
            for (u32 low = 0; low < 4; low++)
                for (u32 n = 0; n < 24; n++)
                {
                    u32 target = CodeTarget(cpu, profiles[0], r);
                    target = (target & ~3u) | low;
                    u32 ops[] = {0xE591F000, 0xE491F004, 0xE891800F, 0xE8D1800F, 0xE8F1800F};
                    for (u32 op : ops)
                    {
                        Request& q = Add(cpu, false, op);
                        q.has_loaded = true;
                        q.loaded = target;
                        if (op & (1u << 22)) q.mode = static_cast<int>(r.Pick(kModes));
                    }
                    Request& pop = Add(cpu, true, 0xBD00 | r.Below(256));
                    pop.has_loaded = true;
                    pop.loaded = target;
                    u32 jumps[] = {0xE12FFF13, 0xE12FFF33, 0xE1A0F003, 0xE1B0F003, 0xE281F000, 0xE25EF004};
                    for (u32 op : jumps) Add(cpu, false, op).regs = {{3, target}, {1, target}, {14, target}};
                    for (u32 op : {0x4718u, 0x4798u, 0x469Fu}) Add(cpu, true, op).regs = {{3, target}};
                    Add(cpu, true, 0x449F).regs = {{3, (low * 2) + 16}};  // ADD pc, r3
                    // The two halves of BL and BLX, odd BLX suffixes included.
                    Add(cpu, true, 0xF000 | r.Below(0x800));
                    Add(cpu, true, 0xF800 | r.Below(0x800));
                    Add(cpu, true, 0xE800 | r.Below(0x800));
                    Add(cpu, false, 0xFA000000 | (r.U32() & 0x0100FFFF));
                }
    }

    void Saturation()
    {
        constexpr u32 values[] = {0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0x40000000, 0x3FFFFFFF, 0xC0000000,
                                  0xBFFFFFFF, 0x80000001, 0x7FFFFFFE};
        for (u32 op : {0x0100u, 0x0120u, 0x0140u, 0x0160u})   // QADD QSUB QDADD QDSUB
            for (u32 a : values)
                for (u32 b : values)
                    for (u32 q_in = 0; q_in < 2; q_in++)
                        for (int cpu : {9, 7})
                        {
                            if (cpu == 7 && (a != b || q_in)) continue;
                            Request& q = Add(cpu, false, 0xE0000050 | op << 16 | 1 << 16 | 0 << 12 | 2);
                            q.flags = static_cast<int>(q_in | r.Below(16) << 1);
                            q.regs = {{1, a}, {2, b}};
                        }
        constexpr u32 halves[] = {0x00000000, 0x00007FFF, 0x00008000, 0x0000FFFF, 0x7FFF7FFF, 0x80008000,
                                  0x7FFF8000, 0x80007FFF};
        constexpr u32 acc[] = {0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x40000000, 0xC0000000};
        for (u32 op : {0x01000080u, 0x01200080u, 0x012000A0u, 0x01400080u, 0x01600080u})
            for (u32 xy = 0; xy < 4; xy++)
                for (u32 a : halves)
                    for (u32 b : halves)
                        for (u32 c : acc)
                        {
                            if (!r.Chance(op == 0x01000080u ? 40 : 12)) continue;
                            // rd 0 (high word for the long form), rn/lo 3, rs 2, rm 1
                            Request& q = Add(r.Chance(92) ? 9 : 7, false, 0xE0000000 | op | 3 << 12 | 2 << 8 |
                                             xy << 5 | 1);
                            q.regs = {{1, a}, {2, b}, {3, c}};
                            if (op == 0x01400080u) q.regs.push_back({0, r.Pick(acc)});
                        }
    }

    void Multiplies()
    {
        constexpr u32 values[] = {0, 1, 2, 0x7F, 0xFF, 0x100, 0x7FFF, 0xFFFF, 0x10000, 0xFFFFFF, 0x1000000,
                                  0x7FFFFFFF, 0x80000000, 0x80000001, 0xFF000000, 0xFFFF0000, 0xFFFFFF00,
                                  0xFFFFFFFF, 0x00FF0000, 0xFF00FFFF};
        for (int cpu : {9, 7})
        {
            for (u32 op = 0; op < 8; op++)
            {
                if (op == 2 || op == 3) continue;  // MUL MLA - - UMULL UMLAL SMULL SMLAL
                for (u32 s = 0; s < 2; s++)
                    for (u32 rs : values)
                        for (u32 rm : values)
                        {
                            if (!r.Chance(35)) continue;
                            u32 hi = 0, lo = 3;
                            if (r.Chance(12)) { hi = r.Below(5); lo = r.Below(5); }  // overlapping registers
                            Request& q = Add(cpu, false, 0xE0000090 | op << 21 | s << 20 | hi << 16 | lo << 12 |
                                             2 << 8 | 1);
                            q.regs = {{1, rm}, {2, rs}};
                        }
                // Accumulators that make the 64-bit sum overflow.
                for (u32 n = 0; n < 200; n++)
                {
                    u32 top[] = {0x7FFFFFFF, 0x80000000, 0x3FFFFFFF, 0xFFFFFFFF, 0xC0000000, 0};
                    Request& q = Add(cpu, false, 0xE0000090 | op << 21 | r.Below(2) << 20 | 0 << 16 | 3 << 12 |
                                     2 << 8 | 1);
                    q.regs = {{0, r.Pick(top)}, {3, r.Chance(60) ? 0xFFFFFFFF : r.U32()}, {1, r.Pick(values)},
                              {2, r.Pick(values)}};
                }
            }
            for (u32 a : values)
                for (u32 b : values) Add(cpu, true, 0x4340 | 2 << 3 | 1).regs = {{1, a}, {2, b}};
            for (u32 v : values) Add(cpu, false, 0xE16F0F11).regs = {{1, v}};        // CLZ
            for (u32 bit = 0; bit < 32; bit++) Add(cpu, false, 0xE16F0F11).regs = {{1, 1u << bit | r.Below(1 << bit | 1)}};
        }
    }

    void StatusRegisters()
    {
        std::vector<u32> from(std::begin(kModes), std::end(kModes));
        from.insert(from.end(), std::begin(kOddModes), std::end(kOddModes));
        for (int cpu : {9, 7})
        {
            for (u32 mode : from)
                for (u32 spsr = 0; spsr < 2; spsr++)
                {
                    for (u32 fields = 0; fields < 16; fields++)
                    {
                        for (u32 to : kModes)
                        {
                            Request& q = Add(cpu, false, 0xE120F001 | spsr << 22 | fields << 16);
                            q.mode = static_cast<int>(mode);
                            q.regs = {{1, (r.U32() & 0xF80000E0) | to}};
                        }
                        // Immediate forms: flags (rotated to the top byte) and the control byte.
                        u32 imm = (fields & 8) ? 0x400 | (r.U32() & 0xFF) : r.U32() & 0xFF;
                        if (!(fields & 8) && r.Chance(70)) imm = (imm & 0xE0) | r.Pick(kModes);
                        Add(cpu, false, 0xE320F000 | spsr << 22 | fields << 16 | imm).mode = static_cast<int>(mode);
                        if (fields == 9)
                            for (u32 rot = 0; rot < 16; rot++)
                                Add(cpu, false, 0xE320F000 | spsr << 22 | fields << 16 | rot << 8 |
                                    (r.U32() & 0xFF)).mode = static_cast<int>(mode);
                    }
                    for (u32 rd : {0u, 8u, 13u, 14u})
                        Add(cpu, false, 0xE10F0000 | spsr << 22 | rd << 12).mode = static_cast<int>(mode);
                }
            // Returns from an exception: every mode pair, with and without Thumb.
            for (u32 mode : from)
                for (u32 to : from)
                    for (u32 t = 0; t < 2; t++)
                    {
                        u32 ops[] = {0xE1B0F00E, 0xE25EF004, 0xE8FD8001, 0xE8F18000};
                        for (u32 op : ops)
                        {
                            Request& q = Add(cpu, false, op);
                            q.mode = static_cast<int>(mode);
                            q.spsr = static_cast<int>((r.U32() & 0xF80000C0) | t << 5 | to);
                            u32 target = CodeTarget(cpu, profiles[q.profile], r);
                            q.regs = {{14, target}};
                            q.has_loaded = true;
                            q.loaded = target;
                        }
                    }
        }
    }

    void Coprocessor()
    {
        for (u32 id : kCp15Ids)
            for (u32 n = 0; n < 24; n++)
            {
                u32 mode = n < 4 ? Usr : r.Chance(50) ? Sys : r.Pick(kModes);
                Request& read = Add(9, false, Coproc(true, 15, id, r.Below(15)));
                read.mode = static_cast<int>(mode);
                Request& write = Add(9, false, Coproc(false, 15, id, 1));
                write.mode = static_cast<int>(mode);
                write.regs = {{1, Cp15Value(id, r)}};
                if (n < 4)
                {
                    Add(7, false, Coproc(n & 1, 15, id, r.Below(16)));
                    Add(7, false, Coproc(n & 1, 14, id, r.Below(16)));
                    Add(9, false, Coproc(n & 1, 14, id, r.Below(16))).mode = static_cast<int>(mode);
                    Add(9, false, Coproc(n & 1, r.Below(16), id, r.Below(16), r.Below(8)));
                }
            }
        // Every TCM size field, with the TCM enabled and disabled.
        for (u32 id : {0x910u, 0x911u})
            for (u32 size = 0; size < 32; size++)
                for (u8 profile = 0; profile < profiles.size(); profile++)
                {
                    Request& q = Add(9, false, Coproc(false, 15, id, 1));
                    q.mode = static_cast<int>(Svc);
                    q.profile = profile;
                    q.regs = {{1, (id == 0x910 ? 0x02300000u : 0u) | size << 1}};
                }
        for (u32 n = 0; n < 600; n++)
        {
            Request& q = Add(9, false, Coproc(false, 15, 0x100, 1));
            q.mode = static_cast<int>(Sys);
            q.regs = {{1, Cp15Value(0x100, r)}};
        }
    }

    void Exceptions()
    {
        for (int cpu : {9, 7})
        {
            for (u32 mode : kModes)
                for (u32 n = 0; n < 12; n++)
                {
                    u32 arm[] = {0xEF000000 | (r.U32() & 0xFFFFFF),           // SWI
                                 0xE7F000F0 | (r.U32() & 0x000FFF0F),         // permanently undefined
                                 0xE1200070 | (r.U32() & 0x000FFF0F),         // BKPT
                                 0xEC000000 | (r.U32() & 0x01FFFFFF),         // coprocessor load/store
                                 0xEE000000 | (r.U32() & 0x00FFFFEF),         // coprocessor data
                                 0xE6000010 | (r.U32() & 0x01FFFFEF)};
                    for (u32 op : arm) Add(cpu, false, op).mode = static_cast<int>(mode);
                    u32 thumb[] = {0xDF00 | r.Below(256), 0xDE00 | r.Below(256), 0xBE00 | r.Below(256),
                                   0xB100 | r.Below(256), 0xE800 | r.Below(0x800) | 1};
                    for (u32 op : thumb) Add(cpu, true, op).mode = static_cast<int>(mode);
                }
        }
        // Data aborts: every load and store aimed where the protection unit of
        // profile 2 refuses it. Prefetch aborts: jumps into unexecutable memory.
        std::vector<u32> ops;
        std::vector<const char*> seen;
        for (u32 i = 0; i < 4096; i++)
        {
            const char* n = kArmNames[i];
            Kind k = KindOf(n);
            bool done = false;
            for (const char* s : seen) done |= !strcmp(s, n);
            if (done || k == Kind::None) continue;
            seen.push_back(n);
            u32 op = 0xE0000000 | (i >> 4) << 20 | (i & 0xF) << 4 | 1 << 16 | 2 << 12 | 3;
            if (k == Kind::Block) op = (op & 0xFFF00000) | 1 << 16 | 0x800C;
            ops.push_back(op);
        }
        for (u32 op : ops)
            for (u32 mode : {static_cast<u32>(Usr), static_cast<u32>(Sys), static_cast<u32>(Fiq)})
                for (u32 at : {0x02100040u, 0x0B000040u, 0x02000040u, 0x03000040u})
                {
                    Request& q = Add(9, false, op);
                    q.profile = 2;
                    q.mode = static_cast<int>(mode);
                    q.has_data = true;
                    q.data = at + r.Below(4);
                    if (((op >> 16) & 15) == 1 && r.Chance(30)) q.opcode = (op & ~(15u << 12)) | (13 + r.Below(2)) << 12;
                }
        for (u32 i = 0; i < 1024; i++)
        {
            if (KindOf(kThumbNames[i]) == Kind::None) continue;
            for (u32 mode : {static_cast<u32>(Usr), static_cast<u32>(Sys)})
            {
                if (i % 4) continue;
                Request& q = Add(9, true, i << 6 | r.Below(64));
                q.profile = 2;
                q.mode = static_cast<int>(mode);
                q.has_data = true;
                q.data = 0x02100040 + 4 * r.Below(32);
            }
        }
        for (u32 n = 0; n < 200; n++)
        {
            u32 target = (r.Chance(50) ? 0x02100000 + r.Below(0x10000) : 0x0B000000 + r.Below(0x10000)) & ~1u;
            u32 arm[] = {0xE12FFF13, 0xE12FFF33, 0xE1A0F003};
            for (u32 op : arm)
            {
                Request& q = Add(9, false, op);
                q.profile = 2;
                q.regs = {{3, target | r.Below(2)}};
            }
            Request& q = Add(9, true, 0x4718);
            q.profile = 2;
            q.regs = {{3, target | r.Below(2)}};
        }
    }
};
}

bool Marks(const Vector& v, u32& ignore_mask, u32& ub_mask)
{
    const char* n = Dispatched(v);
    ignore_mask = 0;
    ub_mask = n ? UbFromOperands(v, n) : 0;
    if (!n || !(v.exception & ExDataAbort)) return true;
    // These handlers copy a variable to a register even when the read that
    // should have filled it was refused.
    for (const char* prefix : {"A_LDR_", "A_LDRB_", "A_SWP", "T_LDR_REG", "T_LDR_IMM"})
    {
        if (!Starts(n, prefix) || !strcmp(n, "A_SWPB")) continue;
        u32 rd = v.thumb ? v.opcode & 7 : (v.opcode >> 12) & 15;
        if (rd == 15) return false;
        ignore_mask = 1u << rd;
        ub_mask |= UbAbortValue;
    }
    return !(!strcmp(n, "T_POP") && (v.opcode & 0x1FF) == 0x100);
}

std::vector<Profile> BuiltinProfiles()
{
    // Region registers: base | (log2(size) - 1) << 1 | enable.
    auto region = [](u32 base, u32 log2) { return base | (log2 - 1) << 1 | 1; };
    std::vector<Profile> out(5);
    auto make = [&](int i, const char* name, u32 control, u32 wramcnt, u32 prot) -> Cp15&
    {
        Profile& p = out[i];
        p = Profile {};
        snprintf(p.name, sizeof(p.name), "%s", name);
        p.cp15.control = control;
        p.wramcnt = wramcnt;
        p.arm7_bios_prot = prot;
        return p.cp15;
    };
    auto open = [&](Cp15& c)  // everything readable, writable, executable
    {
        c.region[0] = region(0, 32);
        c.data_rw = c.code_rw = 0x33333333;
    };

    // Protection unit, both caches and both TCMs on, vectors high: a running game.
    Cp15& game = make(0, "game", 0x0005707D, 3, 0x1204);
    open(game);
    game.region[1] = region(0x04000000, 26);
    game.region[2] = region(0x02000000, 22);
    game.region[3] = region(0x027E0000, 14);
    game.region[4] = region(0xFFFF0000, 15);
    game.region[5] = region(0x00000000, 25);
    game.region[6] = region(0x03000000, 24);
    game.data_cacheable = game.code_cacheable = game.data_cache_write = 1 << 2 | 1 << 4;
    game.dtcm_setting = 0x027E0000 | 5 << 1;
    game.itcm_setting = 16 << 1;

    // Protection unit, caches and TCMs off, vectors low.
    make(1, "bare", 0x00000078, 0, 0);

    // Protection with holes, for aborts. Small TCMs.
    Cp15& guarded = make(2, "guarded", 0x0005207D, 1, 0x1204);
    guarded.region[0] = region(0, 32);
    guarded.region[1] = region(0x02000000, 22);   // privileged RW, user read only
    guarded.region[2] = region(0x02100000, 20);   // no access
    guarded.region[3] = region(0xFFFF0000, 15);   // privileged read only
    guarded.region[4] = region(0x00000000, 15);   // ITCM
    guarded.region[5] = region(0x03000000, 24);   // privileged only
    guarded.region[6] = region(0x0E000000, 14);   // DTCM
    guarded.data_rw = 0u | 2u << 4 | 0u << 8 | 5u << 12 | 3u << 16 | 1u << 20 | 3u << 24;
    guarded.code_rw = 0u | 3u << 4 | 0u << 8 | 3u << 12 | 3u << 16 | 3u << 20 | 3u << 24;
    guarded.dtcm_setting = 0x0E000000 | 5 << 1;
    guarded.itcm_setting = 6 << 1;

    // TCMs on with the protection unit off; a DTCM over part of main RAM.
    Cp15& wide = make(3, "wide-tcm", 0x0005307C, 2, 0x0600);
    wide.dtcm_setting = 0x02300000 | 11 << 1;
    wide.itcm_setting = 6 << 1;

    // Protection unit on, no caches: every access pays the bus.
    Cp15& uncached = make(4, "uncached", 0x00052079, 0, 0);
    open(uncached);
    uncached.dtcm_setting = 0x027E0000 | 5 << 1;
    uncached.itcm_setting = 16 << 1;
    return out;
}

bool Generate(Ref& ref, const std::vector<Profile>& profiles, u64 seed, u32 scale, std::vector<Vector>& out,
              std::string& err)
{
    Builder b {profiles, Rng {seed}, {}};
    b.RandomPerHandler(kRandomPerHandler * scale);
    b.Conditions();
    b.Shifts();
    b.SpecialRegisters();
    b.BlockTransfers();
    b.Memories();
    b.LoadsAndJumpsToPc();
    b.Saturation();
    b.Multiplies();
    b.StatusRegisters();
    b.Coprocessor();
    b.Exceptions();
    b.EverySlot();

    // Grouped so that the protection tables change as rarely as possible.
    std::stable_sort(b.list.begin(), b.list.end(), [](const Request& x, const Request& y)
    {
        return x.profile != y.profile ? x.profile < y.profile : x.cpu > y.cpu;
    });

    Stats stats;
    out.reserve(b.list.size());
    for (const Request& q : b.list)
    {
        Rng r {q.seed};
        Vector v;
        bool ok = false;
        for (int i = 0; i < kAttempts && !ok; i++) ok = Attempt(ref, profiles, q, r, v);
        if (ok) { out.push_back(v); stats.made++; }
        else
        {
            stats.dropped++;
            // Operands fixed by the request can point only at device space.
            fprintf(stderr, "cpufuzz: dropped ARM%u %s %08x (%s)\n", q.cpu, q.thumb ? "thumb" : "arm", q.opcode,
                    NameOf(q.thumb, q.opcode));
        }
    }
    fprintf(stderr, "cpufuzz: %llu vectors, %llu requests found no runnable operands\n",
            (unsigned long long)stats.made, (unsigned long long)stats.dropped);
    if (stats.dropped * 20 > stats.made)
    {
        err = "more than one request in twenty was dropped";
        return false;
    }
    return true;
}
}
