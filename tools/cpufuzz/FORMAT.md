# The vector file

Little-endian. Four parts, back to back, all records of fixed size:

| Part | Size in bytes |
|---|---|
| header | 64 |
| handler names | `handler_count` x 32 |
| profiles | `profile_count` x 128 |
| vectors | `vector_count` x 704 |

The file size is exactly the sum. All `u32` fields are 4-byte aligned within their record.
[examples/read.blood](examples/read.blood) reads a file using only these offsets.

## Header

| Offset | Type | Field |
|---:|---|---|
| 0 | 8 bytes | `CPUVEC01` |
| 8 | u32 | header size, 64 |
| 12 | u32 | `handler_count` |
| 16 | u32 | handler name size, 32 |
| 20 | u32 | `profile_count` |
| 24 | u32 | profile size, 128 |
| 28 | u32 | `vector_count` |
| 32 | u32 | vector size, 704 |
| 36 | u32 | scale |
| 40 | u64 | seed |
| 48 | 16 bytes | zero |

## Handler names

NUL-padded ASCII, such as `A_ADD_IMM_S` or `T_POP`: the names in the two dispatch tables
of melonDS (`ARM_InstrTable.h`) in order of first appearance, then `A_BLX_IMM`, which
`Execute()` calls without a table. A vector's `handler` field is an index here.

## Profiles

A profile is the machine configuration a vector starts in.

| Offset | Type | Field |
|---:|---|---|
| 0 | 16 bytes | name, NUL-padded |
| 16 | CP15 block, 84 bytes | ARM9 CP15 state |
| 100 | u32 | `WRAMCNT`: how shared WRAM is mapped, 0 to 3 |
| 104 | u32 | ARM7 BIOS protection boundary |
| 108 | 20 bytes | zero |

CP15 block:

| Offset | Field |
|---:|---|
| 0 | control register |
| 4 | DTCM setting |
| 8 | ITCM setting |
| 12 | code cacheable bits |
| 16 | data cacheable bits |
| 20 | data write-buffer bits |
| 24 | code permissions, 4 bits per region |
| 28 | data permissions, 4 bits per region |
| 32 | region registers 0 to 7 (8 x u32) |
| 64 | ITCM size in bytes (derived) |
| 68 | DTCM base (derived) |
| 72 | DTCM mask (derived) |
| 76 | exception vector base (derived) |
| 80 | trace process id |

"Derived" values are what the reference computes from the registers. An address is in
ITCM if it is below the ITCM size, in DTCM if `address & mask == base`. Code fetches
ignore DTCM.

## Vector

| Offset | Type | Field |
|---:|---|---|
| 0 | u8 | CPU: 9 or 7 |
| 1 | u8 | 1 for Thumb |
| 2 | u8 | profile index |
| 3 | u8 | exceptions raised: 1 undefined, 2 SWI, 4 data abort, 8 prefetch abort |
| 4 | u16 | handler index, `0xFFFF` if the condition failed |
| 6 | u16 | zero |
| 8 | u32 | opcode (Thumb: low 16 bits) |
| 12 | u32 | address of the instruction |
| 16 | u32 | cycles the instruction added to this CPU's timestamp |
| 20 | u32 | nonzero if it left the CPU halted |
| 24 | u32 | `ignore_mask`: bit n set means `post.r[n]` is undefined; it is stored as 0 |
| 28 | u32 | `ub_mask`, below |
| 32 | u32 | `n_pre_mem`, at most 8 |
| 36 | u32 | `n_post_mem`, at most 18 |
| 40 | state, 180 bytes | before |
| 220 | state, 180 bytes | after |
| 400 | CP15 block, 84 bytes | ARM9 CP15 state after (before: the profile's) |
| 484 | 8 x {u32 where, u32 value} | memory words to set before |
| 548 | 18 x {u32 where, u32 value} | memory words the instruction changed |
| 692 | 12 bytes | zero |

State (offsets within the block):

| Offset | Field |
|---:|---|
| 0 | R0 to R15, the registers of the current mode |
| 64 | CPSR |
| 68 | FIQ bank: R8 to R14, then SPSR (8 x u32) |
| 100 | SVC bank: R13, R14, SPSR |
| 112 | ABT bank: R13, R14, SPSR |
| 124 | IRQ bank: R13, R14, SPSR |
| 136 | UND bank: R13, R14, SPSR |
| 148 | current instruction |
| 152 | the two words already fetched (2 x u32) |
| 160 | code fetch cycles (ARM9); fetch address >> 15 (ARM7) |
| 164 | code region (ARM7): fetch address >> 24 at the last jump |
| 168 | data cycles left by the last data access |
| 172 | address of the last data access |
| 176 | code cycles of the region, set at the last jump (ARM9) |

Notes on the state:

- A bank holds the registers that are *not* mapped into R0-R15. While in FIQ mode the FIQ
  bank holds the user's R8-R14; likewise for the other modes and R13-R14. The SPSR slots
  always hold the SPSR. This is how melonDS keeps them.
- Before an instruction at `address`, R15 is `address + 4` (ARM) or `address + 2` (Thumb).
  The handler sees R15 as `address + 8` or `address + 4`.
- `next_instr[0]` is the fetched instruction. In Thumb only its low 16 bits are the
  opcode; the upper bits are whatever the fetch left there.
- The current-instruction field before is left over and irrelevant.
- The data cycle and region fields before are random, because some instructions (an empty
  register list, for one) read them without writing them.

## Memory

`where` is `memory << 24 | byte offset`, offset always a multiple of 4.

| Memory | Id | Size |
|---|---:|---|
| main RAM | 0 | 4 MiB |
| shared WRAM | 1 | 32 KiB |
| ARM7 WRAM | 2 | 64 KiB |
| ITCM | 3 | 32 KiB |
| DTCM | 4 | 16 KiB |
| ARM9 BIOS | 5 | 4 KiB |
| ARM7 BIOS | 6 | 16 KiB |

Every word of every memory starts as this function of its id and offset, then the
vector's `n_pre_mem` words are written over it:

```c
u32 background(u32 id, u32 offset) {          /* all arithmetic mod 2^32 */
    u32 h = (offset / 4 + id * 0x100000u) * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    return h;
}
```

The BIOS memories hold this pattern too, not a BIOS.

After the instruction, `post_mem` lists every word whose value differs from before: main
RAM first, then ids 1 to 4, each in ascending offset. A write of the value already there
does not appear. Everything not listed is unchanged.

## Running one vector

1. Memories as above. Map shared WRAM by the profile's `WRAMCNT`. Set the ARM7 BIOS
   protection boundary.
2. ARM9 CP15 state from the profile.
3. Registers, banks, CPSR, fetched words and timing fields from the "before" state.
4. Execute exactly one instruction, including any exception it raises. No interrupts.
5. Compare: every "after" field except registers named in `ignore_mask`, the CP15 block,
   cycles, halted, the exception bits and the memory list.

The CPU's timestamp counts its own clock. There are no device registers, video memory or
cartridge accesses in any vector.

## Cycle counts and bus timing

Cycle counts follow from the reference's formulas, the CP15 state (which decides what is
TCM or cached; a cached access is charged a fixed 3) and the bus timing tables of a console
after reset. The vectors do not carry the tables. `cpufuzz timings` prints them. These are the
reference's, in cycles per non-sequential and sequential access, 16 and 32 bits wide:

| CPU | Address range | N16 | S16 | N32 | S32 |
|---|---|---:|---:|---:|---:|
| ARM9 | `00000000-01FFFFFF` | 4 | 1 | 4 | 1 |
| ARM9 | `02000000-02FFFFFF` | 8 | 1 | 9 | 2 |
| ARM9 | `03000000-04FFFFFF` | 4 | 1 | 4 | 1 |
| ARM9 | `05000000-06FFFFFF` | 4 | 1 | 5 | 2 |
| ARM9 | `07000000-07FFFFFF` | 4 | 1 | 4 | 1 |
| ARM9 | `08000000-09FFFFFF` | 13 | 6 | 19 | 12 |
| ARM9 | `0A000000-0AFFFFFF` | 13 | 10 | 13 | 10 |
| ARM9 | `0B000000-FFFFFFFF` | 4 | 1 | 4 | 1 |
| ARM7 | `00000000-01FFFFFF` | 1 | 1 | 1 | 1 |
| ARM7 | `02000000-02FFFFFF` | 8 | 1 | 9 | 2 |
| ARM7 | `03000000-05FFFFFF` | 1 | 1 | 1 | 1 |
| ARM7 | `06000000-06FFFFFF` | 1 | 1 | 2 | 2 |
| ARM7 | `07000000-FFFFFFFF` | 1 | 1 | 1 | 1 |

The ARM9 runs at twice the bus clock (`ARM9ClockShift` 1), so bus values are doubled on
its side.

## `ub_mask`

Bits that say a result rests on something the C++ standard does not fix.
[README.md](README.md#compiler-dependent-results) lists the source lines.

| Bit | Meaning | What the reference build does |
|---:|---|---|
| 1 | shift count of 32 or more in a carry computation | carry is bit `(s - 1) mod 32`, as on hardware |
| 2 | `1 << 31` on a signed int | `0x80000000` |
| 4 | signed 64-bit overflow in a long multiply-accumulate | wraps |
| 8 | TCM size field 23 or more | DTCM becomes 4 KiB, ITCM size 0 |
| 16 | a register written from a variable no one set | garbage; see `ignore_mask` |
