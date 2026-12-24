// SPDX-License-Identifier: GPL-3.0-or-later
// The vector file, as laid out on disk. Little-endian, every record fixed size.
// FORMAT.md describes the same layout for readers in other languages.
#pragma once

#include <cstdint>

namespace cpufuzz
{
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr char kMagic[8] = {'C', 'P', 'U', 'V', 'E', 'C', '0', '1'};
constexpr u32 kHandlerNameBytes = 32;
constexpr u16 kNoHandler = 0xFFFF;  // condition failed, nothing was dispatched
constexpr u32 kPreMem = 8;
constexpr u32 kPostMem = 18;

// Physical memories, named by `where >> 24`; `where & 0xFFFFFF` is the byte offset.
enum MemId : u32 { MainRam, SharedWram, Arm7Wram, Itcm, Dtcm, Bios9, Bios7, MemCount };
constexpr u32 kMemSize[MemCount] = {0x400000, 0x8000, 0x10000, 0x8000, 0x4000, 0x1000, 0x4000};

// What every memory holds before a vector's own words are written into it.
inline u32 Background(u32 id, u32 offset)
{
    u32 h = (offset / 4 + id * 0x100000u) * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    return h;
}

enum Exception : u8 { ExUndefined = 1, ExSwi = 2, ExDataAbort = 4, ExPrefetchAbort = 8 };

// Why a vector's result rests on something the C++ standard leaves open.
enum UbBit : u32
{
    UbShiftCount = 1,   // carry taken with `1 << (s-1)` where s-1 >= 32 (ROR by register)
    UbShift31 = 2,      // `1 << 31` on a signed int (implementation-defined, not undefined)
    UbSigned64 = 4,     // signed 64-bit overflow in SMLAL / SMLALxy
    UbTcmShift = 8,     // `0x200 << n` overflows for a TCM size field n >= 23
    UbAbortValue = 16,  // a register loaded from a variable no one wrote (data abort); see ignore_mask
};

struct Header
{
    char magic[8];
    u32 header_bytes, handler_count, handler_name_bytes, profile_count, profile_bytes;
    u32 vector_count, vector_bytes, scale;
    u64 seed;
    u32 reserved[4];
};

struct Cp15
{
    u32 control, dtcm_setting, itcm_setting, code_cacheable, data_cacheable, data_cache_write;
    u32 code_rw, data_rw, region[8];
    u32 itcm_size, dtcm_base, dtcm_mask, exception_base, trace_process_id;
};

struct Profile
{
    char name[16];
    Cp15 cp15;          // trace_process_id is 0
    u32 wramcnt;
    u32 arm7_bios_prot;
    u32 reserved[5];
};

// Everything a CPU holds between two instructions.
struct State
{
    u32 r[16];
    u32 cpsr;
    u32 r_fiq[8];       // R8-R14 and SPSR of FIQ mode (the other bank while in it)
    u32 r_svc[3], r_abt[3], r_irq[3], r_und[3];  // R13, R14, SPSR
    u32 cur_instr;
    u32 next_instr[2];  // the two words already fetched
    u32 code_cycles;    // ARM9: cycles of the last fetch. ARM7: fetch address >> 15
    u32 code_region;    // ARM7 only: fetch address >> 24 at the last jump
    u32 data_cycles, data_region;  // left over from the last data access
    u32 region_code_cycles;        // ARM9 only: set at the last jump
};

struct MemWord { u32 where, value; };

struct Vector
{
    u8 cpu;             // 9 or 7
    u8 thumb;
    u8 profile;
    u8 exception;       // Exception bits raised by the instruction
    u16 handler;        // index into the file's handler names, or kNoHandler
    u16 reserved0;
    u32 opcode;
    u32 address;        // of the instruction
    u32 cycles;         // added to this CPU's timestamp (ARM9: ARM9 cycles)
    u32 halted;
    u32 ignore_mask;    // bit n: post.r[n] is not defined, do not compare
    u32 ub_mask;        // UbBit
    u32 n_pre_mem, n_post_mem;
    State pre, post;
    Cp15 cp15;          // after the instruction (before it: the profile's)
    MemWord pre_mem[kPreMem];    // words that differ from the background before
    MemWord post_mem[kPostMem];  // words the instruction changed
    u32 reserved1[3];
};

static_assert(sizeof(Header) == 64, "header layout");
static_assert(sizeof(Cp15) == 84, "cp15 layout");
static_assert(sizeof(Profile) == 128, "profile layout");
static_assert(sizeof(State) == 180, "state layout");
static_assert(sizeof(Vector) == 704, "vector layout");
}
