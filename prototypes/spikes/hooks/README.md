# Spike: the cost of hooks nobody is using

Breakpoints on any address, watchpoints that report the writer's PC, call logs and run-until,
on two CPUs, exact, and free when unused. Which way of doing it costs least?

**Answer.** Mark the hooked instruction in the decoded-instruction table, and give a watched
page the slow entry in the store path's page table. Neither adds an instruction per guest
instruction while unused, and the number of hooks does not matter.

    ./run.sh          # 61 runs, about 25 s; fails if any log differs from the reference

Blood 0.0.22, `--release --lto thin`, Linux x86-64. Figures are host instructions per guest
instruction (exact counts), 4,194,304 guest instructions per run, two CPUs taking turns in
slices of 64. One guest instruction in 7.5 is a store.

The guest (`guest.blood`) is a toy with one function per opcode under `match`. `loops.blood`
is the same loop once per variant, written by `gen.py`. `ref` is the obvious implementation
(search the hook list before every instruction, the watch list after every store). Every
variant's log (CPU, slice, instructions left in it, PC, address, old and new value) equals the
reference's in all 61 runs, and so does the final state. With the order of one read and write
swapped on purpose, the log differed.

## Exec hooks (breakpoints, call log, run-until)

| Variant | no hooks | 1 never hit | 100 never hit | trace on a hot address | break on it | call log | run-until |
|---|---:|---:|---:|---:|---:|---:|---:|
| (no hook support at all) | 24.39 | | | | | | |
| flag per instruction, then a byte per address | 26.58 | 29.08 | 31.58 | 30.69 | 34.36 | 31.92 | 26.59 |
| byte per address, every instruction | 27.58 | 27.58 | 27.58 | 29.22 | 32.80 | 27.93 | 27.58 |
| **marked instruction in a decoded table** | **24.57** | 24.57 | 24.57 | 27.08 | 31.42 | 25.10 | 24.57 |
| two loops, chosen each slice | 24.60 | 26.33 | 28.18 | 27.97 | 31.70 | 28.53 | 24.60 |

The hot address runs about once in 34 guest instructions. A traced hit costs about 86 host
instructions including writing the log entry; a stop and resume about 235.

## Watchpoints

| Variant | none | 1 never written | 100 never written | on a hot word | another word of the hot page |
|---|---:|---:|---:|---:|---:|
| flag per store | 25.12 | 28.71 | 28.71 | 30.30 | 28.71 |
| flag per page, per store | 25.35 | 25.35 | 25.35 | 28.89 | 27.31 |
| **slow entry in the page table** | **25.32** | 25.32 | 25.32 | 28.86 | 27.27 |
| two loops, chosen each slice | 24.60 | 31.78 | 31.78 | 33.36 | 31.78 |

The page table row is 0.9 above the baseline only because this toy's baseline has no page
table. A core that already looks up each store's page (to tell RAM from I/O) has that
instruction sequence anyway, and a watchpoint only changes what the entry says.

## Both together

Marked instructions plus page table: 25.26 with nothing installed, the same with cold hooks or
watches, 27.97 tracing the hot address, 32.32 breaking on it, 28.80 watching the hot word, 36.15
with a breakpoint, a call log, a run-until and a watchpoint at once.

## The small leftovers

The marked and two-loop variants are 0.2 above the baseline with no hooks. That is paid once
per entry into the loop (about 12 instructions per slice of 64), not per instruction: the
marked loop's dispatch sequence is the same as the baseline's.

## What this forces on the design

1. **Each CPU needs a per-address decoded form that a hook can patch.** Setting a hook writes
   one entry; re-decoding (self-modifying code) must keep the mark. Without such a table, a
   byte per address costs 3.2 instructions per guest instruction, always.
2. **All writes to guest memory go through a page table**, and the slow entry is where
   watchpoints live. A page with one watched word makes every store to that page slow.
3. **The loop must be able to return before an instruction** with the slice's remaining count
   intact, and resume it once without firing again.
4. **No second copy of the run loop.** It is free only until the first hook, and then costs
   more than the marked table on every instruction of that CPU.
5. **Write slow paths as the last call of a handler.** A slow-path call elsewhere made the
   common path set up a stack frame: 8 more instructions per store (26.39 against 25.32 for
   the page table).

## Not shown

- Only aligned 32-bit stores. Bytes, halfwords, unaligned and block stores, and DMA writes must
  reach the same check; none is here.
- Read watchpoints (the same slow page on the load path) are not measured.
- Instruction fetch from a memory that the guest writes: keeping decoded entries and their
  marks in step is not tried. A slow entry in the fetch page table is the fallback; also not
  tried.
- "Call log" here traces known function entries. Logging every call means marking every call
  instruction at decode time; not tried.
- Hooks are installed before a run or while stopped, not from another thread.
- A real core's handlers are bigger, so these costs will be a smaller share there.
