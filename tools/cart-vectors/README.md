# cart-vectors

Test vectors for the cartridge slot in [core/nds](../../core/nds) (`cart_*.blood`, without the console's tests) from the melonDS
reference core, and the checker that compares the Blood slot with them. Test tooling, not part of
the core.

The vectors are boundary streams (see [refcore's format](../refcore/STREAM.md)): every call into
the slot with its arguments and timestamp, every call the slot makes, and marks that hold the
slot's state. The checker makes the recorded calls into the Blood slot and compares the values it
reads back, the calls it makes, the state after each step, the save memory, the save ranges handed
to the host and the KEY1 table.

`cartvec` draws register sequences from a seed, on ROMs it builds itself: the handshake and every
command in each encryption mode, each block size, clock and gap, the IRQ on and off, transfers
started during another, CPU and DMA reads, both slot owners, every save type with no save file and
with an exact, short and long one, console reset, direct boot and savestate loading during a
transfer, the cartridge held in reset, a cartridge replaced while the console runs, the empty
slot 2, a homebrew cartridge, and ROMs that insertion refuses.

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. Needs Linux, GCC, CMake, make, zlib and Python 3; the Blood side needs
Blood 0.0.23.

## Use

```sh
tools/cart-vectors/gate.sh .work/cart path/to/melonDS
```

builds the generator, writes the cases (about 600 MB), compares, requires every path of
[`paths.txt`](paths.txt) to be reached, plants twenty errors and requires the cases to catch each,
and runs blood-check. It ends with `gate passed` or `gate failed` and the steps that did.

Each group `ROM SAVE STATE STREAM` after the two directories replays a recording of
`refcore run --stream`. The stream starts from the melonDS savestate `STATE`.

| Command | What it does |
|---|---|
| `cartvec OUT [SEED]` | writes the cases, the list of ROMs for insertion and `paths.txt` |
| `run.py --work DIR case DIR...` | builds the checker and compares constructed cases |
| `run.py --work DIR insert DIR` | compares what insertion makes of each ROM, and the save type of each game code |
| `run.py --work DIR replay ROM SAVE STATE STREAM` | compares one recording |
| `run.py --work DIR states ROM SAVE STATE...` | loads the slot from each savestate and reads its save memory back through the save commands |
| `run.py --work DIR bench ROM SAVE STATE STREAM 0\|1\|10` | makes the recorded calls without comparing, that many times, for counting instructions and memory |
| `plant.py --work DIR VECTORS` | the twenty planted errors |
| `cartvec bench ROM SAVE STATE STREAM PASSES` | makes the same calls as `run.py bench` on the reference |
| `cartvec count COMMAND...` | runs a command and prints the user instructions it executes |

The cost of one pass is a tenth of the difference between the counts of ten passes and of
none. The reference also schedules events and raises interrupts in its pass; the checker's
pass makes those calls into empty functions.

The checker prints the first differences with the record number and both values, and exits
with 1 if there is any.

`romlist.py --melonds MELONDS_SRC` writes `core/nds/cart_romlist.blood`, the save type of each
known game code; `--check` compares the file with the reference's list.

Recordings and savestates of a ROM contain parts of it. Keep them out of the repository.

## Differences from the reference

- A ROM that needs an R4, NAND save, infrared or Bluetooth cartridge is refused with its name.
- A homebrew cartridge has no SD card, so commands 0xC0 and 0xC1 only move the sector buffer.
- A DSi-enhanced game is refused, although the reference runs it on a DS.
- A ROM whose ARM9 or ARM7 program size wraps 32 bits is refused as a bad header. The reference
  accepts it and reads past its image.
- The core does not write a save file. It lists the ranges of save memory that changed, and the
  host writes them.

## Limits

- The ROMs of the constructed cases hold random bytes. KEY1 runs with the all-zero table of a
  free BIOS, and with a table made from the seed; the console's own BIOS is not part of the cases.
- A recording holds no marks of the slot's state: a replay compares the values read and the
  calls made.
- A command sequence that the generator does not draw is untested.
