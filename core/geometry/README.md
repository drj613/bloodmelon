# core/geometry

The DS 3D geometry engine: GXFIFO commands in; matrices, stacks, lighting, clipping, vertex
and polygon RAM, test results and cycle counts out. A Blood port of the command part of
melonDS 94f9bf534cdd1e8f89232607241aef6ca9f23882 (`GPU3D.cpp`), with its behaviour, bugs
included. It writes the vertex, polygon and render list types of [render3d](../render3d).

## Use

```blood
g.execute(mut ram, command, param)   // one FIFO entry
g.finish_work(cycles)                // the FIFO ran dry
g.vblank(mut ram, rendering)         // sort and swap after SWAP_BUFFERS
g.update_clip_matrix()               // before the clip matrix registers are read
g.reset(mut ram)
geometry.mark_unused(mut ram)        // once, at power on
geometry.param_count(command)        // for unpacking GXFIFO words
```

`execute` adds the cycles the entry takes to `g.cycle_count`.

## What the caller does

The package holds what a command reads and writes, the cycle counters of the vertex, normal
and polygon pipelines included. It sets `GXSTAT` bits 1 and 15 and clears bit 27.

The caller holds the rest of melonDS `GPU3D`: the command FIFO and PIPE, time (it subtracts
passed cycles from `cycle_count` and calls `execute` while that is 0 or less), stalls, DMA,
interrupts, register reads and writes, the other `GXSTAT` bits, `num_push_pop` and
`num_test` as entries are queued, the render registers latched at VBlank, the test for an
unchanged frame, and power. It skips `vblank` while the geometry engine is off.

## Where the reference is undefined

| Case in `GPU3D.cpp` | Here |
|---|---|
| clipping makes more than 10 vertices and writes past its arrays | the vertices past 10 are dropped |
| a clip divides by zero | the program traps |
| the high-resolution position of a clipped vertex with W 0 is never written | 0 |

## Check

[tools/geometry-vectors](../../tools/geometry-vectors) compares the package with the
reference command by command.
