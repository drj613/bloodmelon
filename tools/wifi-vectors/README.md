# wifi-vectors

Test vectors for the Wi-Fi unit (`core/nds/wifi*.blood`) from the melonDS reference core, and the
checker that compares the Blood unit with them. Test tooling, not part of the core.

A vector file holds every call into the reference's Wi-Fi unit and everything the unit calls,
with arguments and timestamps, plus what changed in its savestate section. The host side of the
reference's transport is a script: it answers each receive call from a list and records each send.
The checker drives the Blood unit with the calls into it and compares:

- every register read;
- every event schedule, event cancel and interrupt, in order;
- every frame sent, with its kind, AID, timestamp and bytes;
- that `wifi_next_ask` names, before each tick, what the tick takes from the host by waiting;
- every byte of the savestate section, after every 97 operations, after every 1024 ticks, after a
  load and at the end of a case.

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. The build reuses [refcore](../refcore/README.md) with its hooks. Needs Linux,
GCC, CMake, make, zlib, git, gcov and Python 3; the Blood side needs Blood 0.0.23.

```sh
cmake -S tools/wifi-vectors -B .work/wifivec -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/wifivec -j2
```

## Use

```sh
tools/wifi-vectors/gate.sh .work/wifi melonDS
```

`gate.sh WORK MELONDS [STREAM STATE]...` runs everything below and exits with 1 if a step fails.
Each `STREAM STATE` pair is a `refcore run --stream` recording and the savestate it starts from.

| Command | What it does |
|---|---|
| `wifivec cases [--seed N] [--only CASE] OUT` | constructed register sequences on one console |
| `wifivec pair [--seed N] [--only CASE] OUT` | two consoles joined on one clock, both sides recorded |
| `wifivec stream OUT --stream F --state F` | the unit's side of a recorded run, on the generated firmware `refcore` uses |
| `wifivec benchcases OUT` | an idle unit, and a host exchanging with one client |
| `wifivec bench FILE` | instructions of each case in the reference |
| `run.py --work DIR VECTORS...` | builds the checker and compares; `--unit DIR` takes `wifi*.blood` from another directory |
| `cover.py --build DIR VECTORS...` | counts what the vectors reach, in the reference's lines and in their records; fails for a path with none |
| `plant.py --work DIR VECTORS...` | puts seventeen errors into a copy of the unit, one at a time, and checks that the vectors catch each |

`wificheck --bench FILE` (the binary `run.py` leaves in `DIR`) counts the same calls in the Blood
unit. Both counts need `perf_event_open`.

The checker prints the first differences of each case with both values. It also tries the
queues' size and AID limits, which only the unit has.

## The unit and its host

The host gives the unit its events and interrupt and moves frames between `sys.host.wifi_link` and
the outside. There are no callbacks, threads, sockets, clocks or random numbers in the unit.
`core/nds/wifi.blood` and `wifi_link.blood` say what the console has to define. A host that
takes `sent` sets `sys.host.wifi_link.connected`; without it, what the unit sends is dropped.

The reference depends on its host in these places. The unit reads each from the queue or the
firmware instead.

| Reference | Here |
|---|---|
| `MP_Begin`, `MP_End`, `MP_SendPacket`, `MP_SendCmd`, `MP_SendReply`, `MP_SendAck`, `Net_SendPacket` | a `WifiPacket` in `sent` |
| `MP_RecvPacket` | `frames`, without waiting |
| `MP_RecvHostPacket`, which blocks | `frames` and `host_gone`; `wifi_next_ask` sets `WIFI_ASK_FRAME` before the tick |
| `MP_RecvReplies`, which blocks | `replies`; `wifi_next_ask` sets `WIFI_ASK_REPLIES` before the tick |
| `Net_RecvPacket` | `lan` |
| the send functions' return value | not read by the unit |
| the firmware's console type, RF chip type and RF tables | the image given to `wifi_reset` |
| the two uninitialized stack buffers of the default reply and the acknowledgement | zero |

`wifi_next_ask` returns a set of those bits. It can set a bit for a tick that takes nothing, and
sets none too few. A host answers by running the other consoles until what is asked for is queued,
or runs the tick without it after a limit of its own, as the reference's transport does after its
timeout. In the two-console cases every bit set must be used.

For two processes, a transport must carry each packet's kind, AID, timestamp and data, keep their
order, report that a host has left, and tell a waiting console when nothing more will come. For the
network behind the access point, `sent` carries whole Ethernet frames (`WIFI_SENT_LAN`) and `lan`
takes them.

## Savestates

`wifi_state` walks the body of the reference's `WIFI` section with `core/nds/codec.blood`, which
`run.py` builds into the checker. The section holds neither the RF channel tables, the access
point's state nor the queues. A load in a new process takes the tables from the firmware at
reset, starts the access point as reset leaves it (no client, sequence number 0x120, its own
clock at 0x428888000) and starts with empty queues. Call `wifi_set_power` with POWCNT2 after the
load.

## Where the unit differs from the reference

The reference reads and writes outside its arrays in these places. Where the neighbour is state of
the unit, the unit does the same; otherwise:

- Wi-Fi RAM offsets from 0x3000 up read 0 and drop writes;
- a data frame too short for its headers does not reach the network;
- a transmit slot number of 6 or more sends nothing;
- an RF register number is taken modulo 64;
- the queues refuse a frame longer than 2048 bytes, a reply longer than 1024 bytes or from an AID
  above 15, and an Ethernet frame outside 14 to 2014 bytes;
- a reply whose length field claims more than it holds is copied up to the end of the receive
  buffer or of the last client's reply, any such frame is read up to `MPReplyTimer`, and removing
  its initialisation vector moves at most 2036 bytes. The reference goes on into the next fields.

The reference crashes in the second case, and in the first and third when the access is far enough.

## What the vectors do not check

- the host's queue policy (see `wifi_link.blood`);
- the CPU bus in front of the unit: wait states and address alignment;
- real hosts: the two-console runs use a scripted transport.

## File format

`WIFVEC01`, then records: a 24-byte header (kind, console, aux, two 32-bit arguments, data length,
timestamp) and the data. `src/rig.h` lists the kinds.
