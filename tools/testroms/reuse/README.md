# reuse

Checks when an emulator draws the 3D picture again and when it shows the old one. Six small
programs run on the reference and on a candidate, for ten frames each. The
[judge](../../judge/PROTOCOL.md) compares every frame twice, with and without the `state` group.

## Why both modes

melonDS keeps the 3D picture when nothing that affects it has changed. It marks the frame as
unchanged at VBlank, but only if 3D geometry and 3D rendering are both on. With either one off,
the earlier mark stays.

Writing a savestate clears that mark. The `state` group writes one after every frame, so
comparing it can change what melonDS shows. In two of the programs rendering is off at the
VBlank of frame 3. The top screen of frame 4 is then

- the picture of frame 3, without savestates
- a new picture without the triangle, with savestates

An emulator that always draws again passes with `state` and fails without it. One that ignores
the save passes without `state` and fails with it. Each needs the other comparison to be caught.

## Run

Needs Linux, Python 3.10 or later, clang and ld.lld. `CHECK` is the results directory that
[`tools/check.sh`](../../check.sh) printed. `NEW_DIR` must not exist, but its parent must.

```sh
tools/testroms/reuse/reuse.py --judge "$CHECK/judge" --reference "$CHECK/ref/refcore" \
    --candidate "$CHECK/judged" --bios "$CHECK/bios" --out NEW_DIR
```

Any program that implements the judge protocol can be the candidate. It gets `--bios DIR`, where
`DIR` has `bios9.bin` and `bios7.bin`. [`freebios.sh`](../freebios.sh) writes them. The reference
gets no `--bios` and must use the same images built in, as refcore does.

Use the following command to test the script with invented tables. It needs only Python.

```sh
python3 -IB tools/testroms/reuse/test_reuse.py
```

| Exit status | Meaning |
|---|---|
| 0 | All frames match in both modes, and saving changed exactly the expected pictures. |
| 1 | The candidate differs from the reference. The frames and columns are listed. |
| 2 | Wrong arguments. |
| 3 | The run proves nothing. A program failed, output is missing or malformed, the judge and the separate runs disagree, or the reference does not behave as recorded below. |

If one program gives 3 and another gives 1, the exit status is 3.

`NEW_DIR` keeps the ROMs in `roms/`, and the output of every command in `runs/`. It has a
`summary.json` only if all six programs were tried and no input changed.

## What is compared

For each program and mode the script runs `judge compare`, then each emulator on its own with the
protocol's `run` command. The judge stops at its first difference. The separate runs show all of
them, and must agree with the judge's report.

The mode with `state` compares all 17 groups. The other compares the remaining 16. Between the
two modes, the reference may differ only in `fb_top`, and only in frame 4 of the two programs
marked below. Equal letters are equal top screens, frames 0 to 9.

| Program | 3D power | Without `state` | With `state` |
|---|---|---|---|
| `on` | on | `ABBBBCCDDD` | same |
| `geometry_off` | geometry off at the VBlanks of frames 3 and 4 | `ABBBBBBBBB` | same |
| `rendering_off` | rendering off at the VBlank of frame 3 | `ABBBBCCCCC` | `ABBBACCCCC` |
| `both_off` | both off at the VBlank of frame 3 | `ABBBBCCCCC` | `ABBBACCCCC` |
| `off_after_swap` | geometry off at the VBlank of frame 4, after a swap | `ABBBCCCCCC` | same |
| `off_between` | off and on again before VBlank, frames 3 and 6 | `ABBBBBBCCC` | same |

The letters are results of melonDS `94f9bf534cdd1e8f89232607241aef6ca9f23882` through refcore.

## Limits

- The expected values come from melonDS. The programs have no hardware measurements.
- Only the picture shows whether it was drawn again. In `geometry_off` a new picture looks like the
  old one, so a match there does not show which of the two happened.
- The programs start by direct boot and draw one untextured triangle. They do not load a savestate.
- Savestates are written after every frame or never. Other intervals are not covered.
- Only refcore's renderer is covered.
