# Decoded CPU interpreter prototype

The interpreter of `../cpu` with its two run loops replaced by one that runs decoded instructions. It
replays the same oracle log and must reproduce the same frame hashes. The fetch, pipeline and timing rules
follow melonDS, so GPL-3.0-or-later.

**Result.** It is exact and it is not faster. Against the fastest exact variant of `../cpu` it runs 1 to 6 %
fewer x86 instructions per guest instruction and takes 6 to 11 % more cycles: the host CPU's front end waits
more. This does not show that a decoded form cannot help. Exact counts put fetch, decode, dispatch and the
condition at about 42 of the 127 instructions of `../cpu`; this version removes most of that and puts nearly as
much back: the loop index, the entry pointer and the view are reloaded from the stack around the `match`, R15 is
stored for every instruction, the trace flag is tested, and the entry index is bounds-checked. Not tried here:
entries held in registers, R15 derived only where it is read, the cycle count in a local, lazy flags, fused pairs.

## Build and run

`make.py` writes a complete package from `../cpu` and the files here.

```sh
cd prototypes/cpu-decoded
./make.py /tmp/dec                    # the decoded interpreter
./make.py /tmp/ref --ref              # the fastest exact variant of ../cpu, with the same commands
(cd /tmp/dec && BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o /tmp/cpu-dec)
(cd /tmp/ref && BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o /tmp/cpu-ref)
```

The binary takes the commands of `../cpu` (`replay`, `bench`, `vectors`) and one more, `smc FILE`, which
runs one of the small programs `smc.py` writes. `make.py --help` lists the switches that take one step of the
design out again (`--run-max 1`, `--no-special`, `--no-lean`, `--no-link`, `--no-jc`, `--no-mid`).

## Files

| File | Content |
|---|---|
| `decoded.blood` | the decoded runs, finding and building them, invalidation, the loop |
| `exec.blood` | one decoded instruction: decoding it and running it |
| `gen_forms.py` | writes `forms.blood`: which of melonDS's decode indexes have a handler of their own |
| `make.py` | writes the package |
| `smc.blood`, `smc.py` | programs that change their own code, run on two builds and compared |

## Design

**Entries.** Each instruction is decoded once into 16 bytes: an operation number, the condition, the
registers and immediate already taken apart, the fetch-cost class and the word itself. The common forms
(data processing with an immediate or a left shift, single loads and stores, branches) have their own
handler. Every other instruction runs the handler of `../cpu` on its word.

**Runs.** Entries are built for straight-line code from the address jumped to, up to 32, ending at an
unconditional jump, a 1 KiB boundary, or memory that cannot be read without side effects. A final entry ends
the run. A run is found through its address's 1 KiB page, with each CPU's table of 1,024 recent jumps in
front; every address of a run is noted there, so a slice that resumes in the middle finds it. A branch whose
target is already decoded continues there without leaving the loop.

**Fetch is not done.** The two words the pipeline holds are not kept while runs are used: they are what
memory holds at the next two addresses, and they are read from there when something needs them (the end of a
slice, an exception, a savestate, or just before anything changes that memory). Fetch cycles come from a
four-entry table indexed by the entry's class, refreshed when the region or its timing changes.

**Stepping.** When the fetched words are not what memory holds (after self-modifying code, or a mapping
change), when the address cannot be decoded, or while an interrupt or halt is pending, instructions run one
at a time the way `../cpu` runs them, until the decoded form is valid again.

**Invalidation.** A byte per 32-byte line of RAM says whether a run reads it. Every store to RAM that code can
run from tests that byte: four x86 instructions. When it is set, the fetched words are saved first, then
the generation of the 1 KiB page (and of the page before it) goes up, which drops the runs of both CPUs
there, and the recent-jump tables are emptied by advancing an epoch that their keys include. Device writes
from the log go through the same store functions. Changes of TCM, shared WRAM mapping, BIOS protection, and
a state load drop all runs.

**Memory.** Per CPU: 2 MiB of entries, 2 MiB of per-halfword indexes for up to 1,024 pages of code, 140 KiB
of page tables and 16 KiB of recent jumps. Shared: 256 KiB of line marks and 32 KiB of page generations.
About 8.6 MiB a console, none of it sized with care: the runs measured here used at most 36,000 ARM9 entries
of 131,072 and 389 pages of 1,024. A full arena is emptied and built again.

**Hooks.** Not built here. `../spikes/hooks` shows that a mark in a decoded table costs nothing while no hook
is set. In this design a hooked address would be given its own operation number when its run is built, and
setting or removing a hook would drop the run; the stepping path would need its own test.

## Checking

```sh
./smc.py /tmp/cpu-ref /tmp/cpu-dec --random 400 --stats
```

`smc.py` writes programs that store into the instructions ahead of them (ARM and Thumb, one to five ahead, on
the same and the other CPU, across page edges, by DMA, under a shared-WRAM remap), take exceptions and jump
into the middle of runs, plus random ones. Both builds print every register, the timestamps, the two fetched
words and the instruction hash after every time slice, and the outputs must be equal. With invalidation
switched off on purpose, only 36 of 520 still match.

The frame replays and `vectors` are the same checks as for `../cpu`. `vectors` runs each instruction through
the decoded path wherever its code can be decoded, and prints how many did (`decoded=`) and how many stepped.
