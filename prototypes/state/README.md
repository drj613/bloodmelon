# Savestate round trip

One console's complete state as Blood structs, loaded from a melonDS savestate (version 14.0,
plain or gzip) and written back byte for byte. It is an early test of the core's memory layout.
The format is described in [savestate-format.md](../../docs/port/savestate-format.md).

## Commands

Blood 0.0.22. `BLOOD_QUERY_V2_COLD=1` is required: a normal build can link stale code.

```sh
cd prototypes/state
export BLOOD_QUERY_V2_COLD=1
blood test --release .                  # builds its own states, needs no file
mkdir -p ../../.work                    # ignored by git
blood build --release -o ../../.work/savestate .
S=../../.work/savestate

$S check FILE...                        # load; exit 1 and a reason if refused
$S roundtrip FILE...                    # load, save, compare with the input
$S report FILE                          # bytes decoded, padding and opaque per section
$S dump FILE                            # every field as text
$S convert IN OUT                       # OUT ending in .gz is compressed
$S mutate FILE                          # flip a bit in each section, show the dump changes
$S cases FILE                           # 72 damaged copies of FILE, refused or accepted
$S case FILE N OUT                      # write damaged copy N to OUT
$S bench FILE                           # load, save, snapshot and hot-loop costs
$S resident N FILE                      # resident memory with N consoles loaded
```

## Layout

| Part | Holds |
|---|---|
| `Console` | `regs`, `mem` and the file's reserved words. No host pointers, no globals |
| `Regs` | registers, FIFOs, the scheduler (events hold ids), all inline; about 31 KB |
| `Mem` | main RAM, WRAM, TCMs, the nine VRAM banks, save memory, geometry RAM: one buffer each |

`Console.copy_from` snapshots or restores into buffers that already exist. `Console.clone`
(derived) allocates a new one.

One walk over the sections (`codec.blood`) serves four modes: check, load, save and dump, so
each field's place in the file is written once. A load runs the check pass first and writes
nothing into the console if it fails.

| File | Contents |
|---|---|
| `codec.blood` | the walk's cursor, field reads and writes, range checks |
| `file.blood` | header, section framing, `load`, `save`, `dump` |
| `system`, `cpu`, `cart`, `video`, `periph` | one struct and walk per part of the machine |
| `console.blood` | `Console`, `Regs`, `Mem`, snapshot copy |
| `cases.blood`, `state_tests.blood` | damaged files and the tests |
| `bench.blood` | measurements |

## What is refused

Wrong magic, version or console config; a short file; a section missing, out of order, unknown
or of the wrong length; extra bytes; an index or count that would point outside its array; an
unknown cartridge type; and any slot-2 cartridge, which is not supported. Each refusal names the
section, the offset and the reason. Non-zero reserved words and booleans other than 0 or 1 are
accepted with a warning and kept.

This is stricter than melonDS, which finds sections by searching for their tags.

## Using the layout from hot code

Bind a buffer's view once, before the loop. User instructions per iteration, x86-64, release:

| Access | Instructions |
|---|---|
| main RAM load and store, `mut [u8]` parameter | 7.25 |
| the same, view of `con.mem.main_ram` held in a local | 7.25 |
| the same, `con.mem.main_ram` named at each access | 19 |
| two register reads and one write, through `mut Arm` or `mut Console` | 12 |
| fetch, two register reads, one write, one store, pc; view held in a local | 20 |
| the same, main RAM named through the console at each access | 30 |

Each count includes the loop and its address arithmetic.
