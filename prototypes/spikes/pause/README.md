# Stopping a console inside a frame

In linked play two consoles run in one process. Only the one with the smallest clock may make
a wireless call, and the host must wait for a reply while the client runs. So `RunFrame` has
to stop deep in a device handler and resume exactly there. This spike compares ways to do
that in Blood 0.0.22.

```sh
./run.sh            # builds in a temporary directory, about 40 s; prints every number below
```

The toy: two consoles, a seeded random program each, nested calls frame > slice > instruction >
IO write > wireless call. The host sends a command and waits for the reply. The client polls
and answers. `serve` in `toy.blood` holds the ordering rule and is the same in every variant.

| Variant | How a console waits | File |
|---|---|---|
| `retry` | every caller returns "blocked"; the instruction runs again | `machine.blood` |
| `deferred` | the IO write sets a flag and ends the slice; the handler runs outside the loop | `machine.blood` |
| `threads` | two threads, the transport passes between them through channels | `threads.blood` |
| `stack` | second stack, 30 bytes of x86-64 in an executable page | `stacks.blood` |
| `ucontext` | second stack, glibc `swapcontext` | `stacks.blood` |

`plain` has no way to wait. It is a reference only.

## Same results

1,000 linked runs of each of the five variants gave one log (314 transport calls), the same
one in all five. `threads` had a different random delay at each hand-over on each run. At 400
frames (30,871 calls, 17,429 switches) the five still agree. As a control, two threads with a
lock and no ordering rule gave 832 and 957 distinct logs in two sets of 1,000 runs, so the
comparison does detect a difference in order.

## Cost of a switch

User-space instructions per switch, over 60,630 switches. Each variant is compared with itself
running the same guest work with no switches (`flat` against `pingpong`). Kernel instructions
are not counted (`perf_event_paranoid` is 2). Times were taken with load 8 to 10.

| Variant | Instructions per switch | Time per switch | Also |
|---|---:|---|---|
| `deferred` | 99 | too small to measure (< 0.1 µs) | |
| `stack` | 166 | about 0.15 µs | |
| `retry` | 174 | about 0.1 µs | |
| `ucontext` | 240 | 1.9 µs | two `rt_sigprocmask` system calls |
| `threads` | 16,000 to 25,000 | 5 to 11 µs | futex wake; the channel spins first, so it varies with load |

## Cost when nothing blocks

Instructions per guest instruction, 4.6 million guest instructions, no wireless writes:

| `deferred` | `threads` | `stack` | `ucontext` | `plain` | `retry` |
|---:|---:|---:|---:|---:|---:|
| 39.9 | 40.9 | 40.9 | 40.9 | 49.6 | 53.8 |

`plain` and `threads` run the same source (a generic loop), and differ by 8.7 instructions
only because the compiler built the two instances differently: one ends `step` with a jump to
the opcode function, the other keeps a stack frame and calls it. Do not read a difference of
under 10 between these loops as a property of the waiting method. `retry` cannot make that
jump, because `step` must return a status after the opcode runs, and its slice loop tests the
status after every instruction. `alu` and every `step` are `@inline(never)`; without that the
inlining differed between variants and the figures were not comparable at all.

## Memory

| Variant | Per console |
|---|---|
| `retry` | 12 bytes of resume state in the console struct |
| `deferred` | 20 bytes |
| `stack` | 64 KiB stack and a 4 KiB guard reserved, 424 bytes used by the toy |
| `ucontext` | the same, and a 968-byte `ucontext_t` |
| `threads` | one OS thread with an 8 MiB stack reserved; the process grew by 0.47 MB resident and 87 to 153 MB of address space |

## Saving while a console is blocked

`retry` and `deferred`: all of it is in the two console structs and the transport. `./pause
save` copies them at every block (10,892 times over 400 frames), overwrites the originals and
carries on from the copy. The log and the final state are unchanged.

`threads`, `stack`, `ucontext`: part of the state is on a native stack, so it cannot be written
to a file. A save would have to wait until no console is stopped inside a handler, and linked
play may have no such moment.

## What each one forces on the run loop

**`retry`.** Every function from the frame loop to the handler returns a status. An
instruction commits nothing before its wireless call succeeds, or only what is harmless to do
twice. A handler with two calls keeps a phase field. A local that lives across a call becomes a
struct field. Loop counters live in the struct.

**`deferred`.** The wireless work must be the last thing its instruction does. The slice loop
reads its end from the struct, so the IO write can pull it in. The code after a call is a
separate function. The hot loop gains no test.

**`threads`.** The run loop is unchanged. A blocked console needs a live thread.

**`stack` and `ucontext`.** The loop is unchanged, but:

- It is FFI, and `stack` is x86-64 only.
- Blood assumes a `mut` argument has no other user during the call, and does not know about a
  second stack. Nothing shared may be borrowed across a switch. Here the transport is reached
  only through an indirect call that takes its address, and only the switch code enforces it.
- Trait methods are pure and only `main`, a test or a C-ABI function can provide an extern
  service, so one generic loop cannot call the switch. `stacks.blood` has its own copy of
  the loop.

A trap on the second stack still prints and exits 101.

## Recommendation

Use explicit state (`deferred` shape), at the level of the scheduled event and not of the
instruction. In the reference emulator the wireless calls are made from the 8 µs wireless
timer event, so the gate can sit where the scheduler dispatches that event, and a wait for a
reply can be a phase of the handler. The CPU loops stay as they are. The numbers it rests on:
99 instructions a switch against 16,000 or more for threads, no added cost in the hot loop,
and it can save a blocked console (only `retry` can too).

## Not shown

- The real handler is much longer than the toy's. Splitting it into phases is unproven, as is
  an instruction that makes several transport calls (a block transfer to IO, or DMA).
- Transport calls made from an IO write (power on and off) do not wait for data, but still
  need the gate. The toy covers this only as "last thing the instruction does".
- Stack depth for a real core. Copying a second stack back at the same address might serve
  in-process snapshots. Not tried.
- A spinning hand-over between threads, which would be faster and would use a core per
  console.
