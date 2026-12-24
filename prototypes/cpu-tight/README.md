# CPU interpreter: how tight an exact loop can be made

Two ways to cut the work per guest instruction in the fastest exact build of [`../cpu`](../cpu/README.md),
both with the data path of [`../cpu-paths`](../cpu-paths/README.md):

- **Line A** keeps the fetch-and-decode loop and makes the fetch cheaper (`lean.py`).
- **Line B** runs decoded entries, as [`../cpu-decoded`](../cpu-decoded/README.md) does, in a loop that keeps
  its state in locals (`loop.blood`, `tight.blood`).

Built as `blood` builds them, the two are level in cycles in game and line A is ahead while booting. With
branches kept inside 32-byte blocks (`jcc-clang`, below) line B is up to 4 % ahead in game and still behind
while booting. Line A needs no decoded code, no invalidation and about 8 MiB less memory. Ported from
melonDS, so GPL-3.0-or-later.

## Build

```sh
cd prototypes/cpu-tight
./make.py /tmp/a --lean al,window --data          # line A
./make.py /tmp/b --data --inline-data             # line B
(cd /tmp/a && BLOOD_CC=$OLDPWD/jcc-clang BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o /tmp/cpu-a)
```

`jcc-clang` asks LLVM to keep branches inside 32-byte blocks. On Intel cores from Skylake to Comet Lake a
branch that touches such a boundary is not served from the decoded-instruction cache, and `match`-heavy loops
pay for it. Leave `BLOOD_CC` unset to build without it.

`run.sh OUTDIR [plants]` builds both lines, runs the checks and, with `plants`, shows each planted error being
caught.

## Line A

| Step | What it does |
|---|---|
| `al` | an unconditional ARM instruction does not look its condition up |
| `window` | a sequential fetch from main RAM is one compare and one load; the two fetch costs are worked out by the jump and by CP15 writes |
| `nopipe` | **not exact**: a probe for what keeping the two fetched words costs (about 1 instruction, so no lazy pipeline was built) |

Nothing is decoded, so there is nothing to invalidate when code is written. The window has to follow the end of
ITCM: `wintest SEED N` checks that after random CP15 writes, and is the only check that does.

## Line B

One packed `u64` per decoded instruction; the loop keeps the entry index, the cycles left in the slice and the
run's address base in locals, so R15 and the timestamp are written only when something can see them. It is
written twice by `make.py`, without and with the trace. Loads and stores hit the translation cache inline;
everything unusual is run by the reference handler on the instruction word.

Code writes are caught in one of two ways:

- by default a 4 KiB page that holds decoded code is kept out of the cache's write tables (`codepage.part`),
  so a cached store needs no test;
- with `--mark-test` every page is cached and every cached write tests the mark of its 32-byte line.

`--undo NAME,...` takes one idea back out to measure it: `r15`, `ts`, `trace`, `al`, `link`, `jc`.

## Checks

As for `../cpu` (replay and instruction vectors), plus:

- `../cpu-decoded/smc.py REF BIN --random 400`: programs that write their own code. `--untraced` builds the
  `smc` command with the trace off, so that the loop that is timed is the one checked.
- `tlbtest SEED N`: the translation cache, block transfers and jumps against the original paths. Needed with
  `--data`: the replay and vectors do not catch a stale cache.
- `wintest SEED N` (line A).

| Planted error (`--plant`) | Caught by |
|---|---|
| `no_mark` (line B without `--data`: a store into decoded code is not noticed) | `smc.py` |
| `warm_code` (line B with `--data`: a page with code stays writable through the cache) | `smc.py`, the vectors |
| `stale_link7` (line B: a linked ARM7 jump keeps the old code times) | the vectors, the replay, `smc.py` (one program) |
| `stale_dtcm`, `stale_pu`, `stale_wram` (a mapping change does not flush the cache) | `tlbtest` |
| `stale_window` (line A: a CP15 write does not rebuild the fetch window) | `wintest` |
