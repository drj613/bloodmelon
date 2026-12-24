# Spike: mapped memory in hot code

Can a mapping (anonymous, `memfd`, file) be used as `[u8]` / `mut [u8]` with a stated length,
and cost the same per access as an owned buffer? And do copy-on-write mappings make branching
and restoring a 4 MiB main RAM cheaper than copying it?

**Answer.** Access: yes, no difference. Memory: mapping wins by a lot. Time to restore: copying
wins as soon as more than a handful of pages have been written.

    ./run.sh          # builds, runs every check and measurement, about 40 s, 0.5 GB of RAM

Blood 0.0.22, `--release --lto thin`, Linux x86-64, 8 cores, load 7 to 9 while measuring.
Instruction counts are exact. Times are best-of-several on a busy machine; read them as rough.

## Getting a slice over mapped memory

| Memory | How |
|---|---|
| Read-only file | `std.os.mmap_ro(path)?.view_of()` |
| Anything writable | `mmap` it yourself, then call a `@c_fn("name") fn body(mut ram: [u8])` through an `@indirect` extern with (address, length) |

The second is a workaround: user code cannot build a slice from an address (`kernel.blood`).
The length is checked: passing 4 MiB - 4 KiB to a loop with `requires ram.len() == 4194304`
traps with `requires_violation` and names the caller.

## Instructions per access

The same loop (`k_rw` in `kernel.blood`, one 32-bit load and one store per step, masked index,
4 MiB) over each kind of memory. All read-write rows give the same checksum.

| Memory | Instructions per step |
|---|---:|
| owned `Vec<u8>` | 7.00 |
| anonymous mapping | 7.00 |
| `memfd`, private (copy-on-write) | 7.00 |
| `memfd`, shared | 7.00 |
| raw pointer | 7.00 |
| copy-on-write, also marking the written page | 9.00 |
| ROM in a `Vec` (load only) | 3.34 |
| ROM from `mmap_ro` (load only) | 3.34 |

## Resident memory

Processes each holding a 64 MiB ROM and 4 MiB of RAM with 128 of its 1024 pages written.
PSS summed over the processes, MiB.

| Processes | 1 | 2 | 6 |
|---|---:|---:|---:|
| empty process (baseline) | 0.3 | 0.5 | 1.0 |
| ROM mapped, RAM mapped copy-on-write | 68.3 | 69.0 | 71.5 |
| both read into `Vec`s | 68.4 | 136.5 | 409 |

Branches inside one process, each with 128 pages written and every page read. PSS added, MiB.

| Branches | 1 | 8 | 32 |
|---|---:|---:|---:|
| private mappings of one `memfd` | 4.0 | 7.5 | 19.5 |
| 4 MiB copies | 4.0 | 32.0 | 128.0 |

## Times

| Operation | Time |
|---|---:|
| new branch of a frozen state (`mmap` and `munmap`) | 5 to 6 µs |
| freeze the live state into a new `memfd` | 5 ms |
| freeze it into a `memfd` already allocated | 0.3 ms |
| plain 4 MiB copy | 0.26 to 0.29 ms |
| read each page of a fresh mapping (64 faults, 16 pages each) | 0.25 ms |
| write one word in each page of a fresh mapping | 2.4 to 3.4 µs per page |
| the same on anonymous memory | 1.9 to 2.7 µs per page |

### Restoring

One cycle: put RAM back to the saved state, read one byte of every page, write N pages. µs.

| Method | N=0 | 1 | 16 | 64 | 128 | 256 | 1024 |
|---|---:|---:|---:|---:|---:|---:|---:|
| copy-on-write: `MADV_DONTNEED` everything | 269 | 370 | 480 | 581 | 830 | 1176 | 4449 |
| copy-on-write: map again over it | 367 | 368 | 331 | 648 | 826 | 1056 | 4349 |
| copy-on-write: drop only the written pages | 3 | 12 | 118 | 557 | 926 | 1594 | 6476 |
| copy back only the written pages | 3 | 3 | 5 | 22 | 40 | 80 | 521 |
| copy all 4 MiB | 306 | 330 | 282 | 289 | 324 | 341 | 287 |

The last two methods start from an ordinary copy, so their reads never fault. "Written pages
only" assumes something already knows which pages were written.

## What this forces on the design

1. **The core takes its large buffers as `mut [u8]` / `[u8]` parameters and does not own them.**
   Then `Vec`, `mmap` or `memfd` is the host's choice at no cost per access (7.00 in every
   case). A struct that owns a `Vec` and hands out views rules the mappings out.
2. **Map the ROM.** Six processes: 71.5 MiB against 409.
3. **Restore by copying.** 4 MiB takes about 0.3 ms. Copy-on-write restore is already slower
   at 64 written pages (0.56 to 0.65 ms), because each written page costs a fault and an unmap.
4. **Use copy-on-write to hold many idle branches**, where memory is the limit: 32 branches
   take 19.5 MiB against 128. A branch of the live state still costs a full 4 MiB copy to
   freeze; only further branches of that frozen state are cheap.
5. **Keep every main RAM write (CPU and DMA) going through one function**, so a written-page
   flag can be added. It costs 2 instructions per store (7 to 9 per load and store) and cuts a
   restore after 128 pages from 0.3 ms to 0.04 ms. For reference, a measured workload wrote 40
   to 170 of the 1024 pages over 300 frames.

## Not shown

- A frame that touches fewer than all pages pays fewer read faults, so the table is the worst
  case for copy-on-write restore at small N. At large N the write faults dominate anyway.
- `MADV_POPULATE_READ`, `userfaultfd`, soft-dirty page bits, huge pages and `fork` were not
  tried. Without a flag on the store path, finding the written pages needs one of these or a
  compare of the whole RAM; none is measured.
- Whether a written-page flag pays off in a whole core: measure it there.
- Linux only.
