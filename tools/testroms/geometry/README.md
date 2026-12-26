# Programs for the 3D engine

A recorded run of ordinary software sends the geometry engine a small part of its commands,
seldom fills the FIFO and never switches the engine off with work queued. These DS programs
do. The ARM9 runs each one and reads `GXSTAT`, the counts, the test and matrix results, the
interrupt flags and a timer as it goes, so the replay compares them.

## Run

The programs use the runner of the [remap programs](../remap/README.md), which needs clang,
ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and a build of
[core/nds](../../../core/README.md).

    ../remap/remap.py --ref REFCORE --core NDS --suite .

The exit status is 0 when every program agrees with the reference.

## Programs

| Case | What it does |
|---|---|
| `commands` | every command through its own port, from an idle engine and straight after a vertex, with every result read back |
| `packed` | the packed port: parameters split over words every way, empty slots, zero words, single ports between packed words, writes the ports do not take, a block write over the port |
| `flood` | more commands than the FIFO holds: from the CPU, by block writes past the 64 entries of the stall queue, by a DMA started at once and by one that follows the FIFO's requests |
| `full` | a frozen engine flooded late in the frame, so that each frame ends with a full FIFO, a full stall queue and a stalled CPU |
| `irq` | the FIFO's interrupt as a level in both modes, at exactly half full, after a halt and in a handler; a DMA channel turned on at exactly half full |
| `tests` | box, position and vector tests, several queued and between matrix commands, read while busy |
| `stacks` | both kinds of matrix stack past their ends, and `GXSTAT` bit 15 written to clear the error |
| `swap` | `SWAP_BUFFERS` twice in a frame, with no polygons, in each sorting and depth mode |
| `ram` | more polygons than polygon RAM holds and more vertices than vertex RAM holds, and the overflow flag of `DISP3DCNT` |
| `power` | `POWCNT1` turns each half of the engine off and on, in a command list, across VBlank and around writes to every register at every width and to the empty words from 0x040003C0 |
| `vcount` | `VCOUNT` writes that move VBlank while the engine has work and a swap waiting |

`cases/geometry.h` has the macros and routines the programs share, on top of
[`../mainloop/cases/mainloop.h`](../mainloop/cases/mainloop.h).

## What catches an error

`plants.py` puts one error at a time into a copy of core/, rebuilds core/nds and runs every
program. It fails unless the unchanged source passes all of them and a program catches every
error.

    ./plants.py --ref REFCORE --work /tmp/plants

| Plant | Error | Programs that catch it |
|---|---|---|
| `pipe-of-3` | the pipe holds three entries | 8 of the 11 |
| `fifo-of-255` | the FIFO is full at 255 entries | `flood`, `full` |
| `refill-one` | a half empty pipe takes one entry | 7 of the 11 |
| `refill-late` | the pipe refills with one entry left | 8 of the 11 |
| `stall-queue-kept` | the stall queue empties one entry short of a full FIFO | `flood`, `full` |
| `no-unstall` | an empty stall queue leaves the CPU stalled | `flood`, `full` |
| `push-not-busy` | a queued `MTX_POP` does not make the stack busy | `full`, `packed`, `power`, `stacks` |
| `test-not-counted` | a queued `POS_TEST` is not counted | `commands`, `packed`, `tests` |
| `no-zero-nop` | a zero word on the packed port queues nothing | `commands`, `irq`, `packed` |
| `bare-command-waits` | a packed command without parameters waits for the next write | 5 of the 11 |
| `port-6-bits` | a command's own port gives six bits of its number | all 11 |
| `halfword-port` | a halfword write reaches the packed port | `packed` |
| `ports-need-rendering` | the command ports follow the rendering power | `power` |
| `irq-at-half` | exactly half full raises the interrupt | `irq` |
| `irq-nearly-empty` | one entry raises the empty interrupt | `irq` |
| `no-irq-on-read` | a read of the FIFO does not check the interrupt | all 11 |
| `no-irq-on-mode` | a write of the interrupt mode does not check it | all 11 |
| `no-irq-on-if` | a write of `IF` does not raise the level again | `flood`, `irq` |
| `no-dma-on-read` | a read of the FIFO does not request DMA | all 11 |
| `dma-at-half` | exactly half full requests DMA | `flood`, `full`, `irq` |
| `bus-clock` | the engine runs at the ARM9's clock | all 11 |
| `runs-while-off` | the engine works while it is off | `power` |
| `runs-after-swap` | the engine works on after `SWAP_BUFFERS` | 10 of the 11 |
| `never-finishes` | the pipelines never run out | all 11 |
| `busy-bits-stay` | the stack and test bits drop only when the FIFO is dry | `flood`, `full`, `packed`, `power` |
| `stall-costs-nothing` | a stalled CPU is given no cycles | `flood`, `full` |
| `no-run-after-slice` | the engine does not catch up after an ARM9 slice | all 11 |
| `no-run-on-stat8` | a byte read of `GXSTAT` does not catch up | `tests` |
| `no-run-on-stat16` | a halfword read of `GXSTAT` does not catch up | `tests` |
| `no-run-on-stat32` | a word read of `GXSTAT` does not catch up | all 11 |
| `no-vblank` | VBlank does not reach the engine | all 11 |
| `vblank-while-off` | VBlank swaps while the engine is off | `power` |
| `power-swapped` | the two power bits change places | `power` |
| `stack-level-6-bits` | `GXSTAT` shows six bits of the position stack level | `flood`, `full`, `stacks` |
| `half-flag-late` | `GXSTAT` calls exactly half full less than half | `flood`, `full`, `irq` |
| `clip-stale` | a read of the clip matrix does not update it | `commands`, `packed`, `stacks` |
| `vec-matrix-4-wide` | the vector matrix reads as four words a row | 10 of the 11 |
| `stack-error-sticks` | writing bit 15 of `GXSTAT` keeps the stack error | `stacks` |
| `overflow-flag-sticks` | writing the flags of `DISP3DCNT` keeps them | `ram` |

## Limits

- The rasteriser's registers are write-only and no program can read what VBlank latched, so
  no program here sees either. `core/nds/gx_tests.blood` covers both.
- The reference's replay answers the 3D picture, so no pixel is compared.
- Only the ARM9 reaches the 3D engine.
