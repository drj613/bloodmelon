# CPU interpreter: data access, flags, jumps and cycle sums

Changes to the fastest exact build of [`../cpu`](../cpu/README.md), each applied by name to a copy of that
package, to see how much of the work outside fetch and decode can be removed while the CPUs stay exact.
Ported from melonDS, so GPL-3.0-or-later.

## Build

```sh
cd prototypes/cpu-paths
./variants.py /tmp/best tlb arena usertag inlineslow block jumpfast cyc7 pudiff putimes
(cd /tmp/best && BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o /tmp/cpu-best)
```

With no names the copy is `../cpu`'s `inline arrays slicecheck views codeptr percpu always`. The binary has
the same commands as `../cpu`, plus `tlbtest SEED N` when the build has `tlb`, and `putest SEED N` when it
has `putest`.

## Changes

| Name | What it does |
|---|---|
| `tlb` | data accesses through a direct-mapped cache of 4 KiB pages: 256 entries, read and write tables for each CPU. `tlb64` and `tlb1k` change the size |
| `arena` | all RAM in one array, so a cache hit is one offset |
| `usertag` | the protection mode's part of the cache key is kept in the CPU |
| `inlineslow` | the original path is inlined into the cache miss |
| `block` | LDM, STM, PUSH and POP check the range once and move the words in one loop |
| `jumpfast` | a jump within main RAM refills without repeating the region tests; execute permission is checked once a page |
| `cyc7` | the ARM7's code times are looked up by the jump, not by every instruction |
| `pudiff` | the protection maps are kept as runs, and a region change rewrites only the pages that differ |
| `putimes` | one word per page when access times follow the protection maps |

Measured and rejected, kept so the numbers can be repeated:

| Name | Why not |
|---|---|
| `lazy` | a full per-page table filled on first use: slower than 256 entries, and 64 MB a console |
| `flags` | N and Z kept as the last result: fewer instructions, more cycles, because each conditional check has to rebuild the four bits |
| `condfirst`, `noearly` | with `flags`: EQ and NE read Z alone; no early test for "always". Neither wins it back |
| `flagscv` | C and V kept as the operands: slower than computing them |
| `cyc9` | faster, but **wrong**: a load or store that writes PC back as its base leaves R15 unaligned, and the cycle sum must still see that |

`tlbstats` counts cache fills, `gated` stops the process around the frame loop for single-stepping, and
`watch_none`, `watch_dtcm`, `watch_main`, `watch_all` and `watch_code` keep writes to flagged pages out of
the cache, to measure what a watchpoint or decoded-code invalidation costs.

## Checks

The replay of the reference's log (`../cpu`) and its instruction vectors (`tools/cpufuzz`) both apply.
Neither changes a mapping while the cache is warm, so there are differential tests too:

```sh
/tmp/cpu-best tlbtest 1 400000   # cached accesses, block transfers and jumps against the original paths
                                 # while mappings, permissions and timings change
```

For `pudiff` and `putimes`, build once with `putest` and once without them, and compare what
`putest SEED N` prints: a hash of the three per-page maps after every change.

Each of these names leaves one thing out, and the test named must then fail:

| Planted error | Caught by |
|---|---|
| `stale_dtcm`, `stale_wram`, `stale_pu`, `stale_time7` (a change that does not flush) | `tlbtest` |
| `stale_mode` (the mode is not part of the key; a build without `usertag`) | `tlbtest`, the vectors |
| `stale_tag` (a mode change keeps the key) | `tlbtest` (blocks), the vectors |
| `stale_exec` (the checked page is never forgotten) | `tlbtest` (jumps) |
| `bad_blockpage`, `bad_blocktime` (block transfers) | `tlbtest` (blocks), the vectors |
| `stale_code7` (`cyc7`'s times survive a timing change) | `tlbtest` |
| `bad_pudiff` (user permissions alone are missed) | `putest` |

The replay and the vectors do not catch the four stale flushes, so run `tlbtest` after any change to the
cache.
