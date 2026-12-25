# io-vectors

Test streams for the I/O units of [the core](../../core/nds) from the melonDS reference core,
and the checker that replays them into the Blood units. The units are the IPC mailbox, the
divider and square root unit, the keys and lid, and the I/O registers of both CPUs. Test
tooling, not part of the core.

A file is a boundary stream ([format](../refcore/STREAM.md)): register accesses, key changes
and events in order, with the calls the reference makes inside each one. The constructed files
also hold the state of the units after each operation; the record kinds they add are listed at
the top of [`src/main.cpp`](src/main.cpp).

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. Needs Linux, GCC, CMake, make, git, zlib and Python 3; the Blood side needs
Blood 0.0.23.

```sh
cmake -S tools/io-vectors -B .work/iovec -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/iovec -j2
```

## Use

```sh
.work/iovec/iovec vectors .work/io.bin
python3 tools/io-vectors/run.py --work .work/iocheck --melonds melonDS .work/io.bin
python3 tools/io-vectors/plants.py --work .work/plants --melonds melonDS .work/io.bin
.work/iovec/iovec bench
python3 tools/io-vectors/run.py --work .work/iobench --melonds melonDS --bench
tools/io-vectors/gate.sh .work melonDS
```

| Command | What it does |
|---|---|
| `iovec vectors OUT [SEED]` | writes constructed sequences: every address of the I/O ranges at 8, 16 and 32 bits on both CPUs, the queues at 0, 1, 2, 15 and 16 words with every control value, division and square roots at their edges, the key interrupt, the shared registers and the debug ports |
| `iovec state --rom R [--save S] [--state F] OUT` | writes the state of the units in a console loaded from a savestate |
| `run.py --work DIR --melonds REF STREAM...` | builds the checker and compares |
| `run.py ... --state FILE STREAM` | checks a recording of `refcore run --stream`, starting from the console `iovec state` wrote |
| `plants.py --work DIR --melonds REF FILE` | puts twenty-one errors into a copy of the units, one at a time, and checks that the file catches each |
| `iovec bench`, `run.py ... --bench` | instructions per register read, reference and units |
| `gate.sh DIR REF` | builds both sides, compares the constructed file and runs `plants.py` |

The checker prints the first difference of each sort, then how often each path was reached, and
exits with 1 if there is a difference. It is built from the units' five files, `arena.blood` and
`timing.blood` of the core, and [`check`](check). `check/sys.blood` holds the state the units
touch and `check/units.blood` answers every call out of them from the stream.

Recordings of a ROM contain its data. Keep them out of the repository.

## What is compared

For each access: the value read, the calls made (interrupts, events, halts, power changes, the
WRAMCNT mapping, the reason of a stop), and for a constructed file every field of the units'
state, the accesses the reference logs as unknown and the number of bytes a raw debug string
reads. A register of another unit, the interrupt registers among them, must be handed to that
unit with the same CPU, width, address and value, a write once, and a write to VRAMCNT must
hand on every bank it covers. `run.py` reads which unit holds each register from the reference's
`NDS.cpp`.

## Limits

- What another unit does with a handed access is not tested here.
- The interrupt controller and the timers are other files of the core. Raised interrupts are
  compared, and accesses to their registers are only checked as handed on.
- A recorded stream holds no state, so only read values and calls are compared. It does not
  note the accesses the reference calls unknown, or the ARM7's R15, which POSTFLG looks at.
- The GBA slot's open-bus decay, which the reference sets along with the slot's timings,
  belongs to the cartridge unit and is not covered.
- The sweep writes zero, all ones, each single bit and three random values to each address.
  Other values come only from the sequences of each unit.
- The reference stops a formatted debug string after 1023 bytes of output too. 120 bytes of
  string reach that only through a buffer the reference never sets, and the units leave the
  stop out.
- The instruction counts need `perf_event_open`. For VCOUNT and IF the units' count stops at the
  call into the other unit, which is a stub that gives 0.
