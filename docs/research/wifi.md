# Local wireless and Nintendo Wi-Fi Connection in melonDS

This comes from reading upstream [melonDS](https://github.com/melonDS-emu/melonDS) at commit `94f9bf534cdd1e8f89232607241aef6ca9f23882` (2026-04-10). Paths are relative to that repository. A bare file name stands for `src/` (`Wifi.cpp`, `WifiAP.cpp`, `SPI_Firmware.*`, `NDS.cpp`), `src/net/` (`LocalMP.cpp`, `LAN.cpp`, `Net.cpp`, `Net_*.cpp`) or `src/frontend/qt_sdl/` (`Emu*.cpp`, `main.cpp`). Nothing was compiled or run. A statement marked *(inferred)* is a conclusion I drew from the code and have not tested.

## Summary

- Stock melonDS does not run two consoles on one clock. Each console has its own thread, and the threads meet only inside the `Platform::MP_*` calls.
- The host console waits for replies, and an associated client waits for the next host frame. Both waits give up after a timeout measured in host time (25 ms by default).
- Every other receive is a non-blocking poll. What it returns depends on which thread got there first.
- So the same inputs can give different results. This is certain for joining, leaving and any frame a client sends outside a reply. The command and reply cycle of two associated consoles should repeat if no timeout fires *(inferred)*.
- An exact trace to match therefore needs a fixed transport order. The core reaches the transport only through `Platform::MP_*` (`src/Platform.h:299-307`), so a small driver can impose one without changing the core.

## How two instances exchange frames

### Layers

`src/Wifi.cpp` calls `Platform::MP_*`. The Qt frontend forwards those to the current `MPInterface` with the instance number (`src/frontend/qt_sdl/Platform.cpp:475-527`). `MPInterface` is one of:

- `LocalMP`, shared memory rings and semaphores inside one process (`src/net/LocalMP.cpp`). The frontend selects it at startup (`src/frontend/qt_sdl/main.cpp:363`).
- `LAN`, ENet over UDP between machines (`src/net/LAN.cpp`).
- A dummy that returns 0 for everything (`src/net/MPInterface.cpp`).

`src/net/Netplay.cpp` is compiled, but its menu entries are commented out (`src/frontend/qt_sdl/Window.cpp:465` onward), much of it sits inside `#if 0`, and `MPInterface` never creates it. `PacketDispatcher` carries the frames from the internet backends, not the local multiplayer frames.

### Clocks

| Name | What it is | Where |
|---|---|---|
| Wi-Fi tick | Scheduler event every 8 µs, `33513982*8` cycles per million with the remainder carried | `src/Wifi.cpp:319-329` |
| `USTimestamp` | Private µs counter, stamped on every frame sent. A client overwrites it with the host's value when it associates | `src/Wifi.cpp:1662-1679` |
| `USCounter` | The µs counter the game can read and write. A received beacon with the matching BSSID sets it | `src/Wifi.cpp:2026-2029`, `1500-1514` |
| `NextSync` | Client only. The `USTimestamp` up to which the client may run before it must hear from the host | `src/Wifi.cpp:1690-1714` |
| `RXTimestamp` | Client only. When a frame already taken from the transport starts being received | `src/Wifi.cpp:1696-1699`, `1757-1763` |

The 8 µs tick is deterministic. So is `W_Random`, a shift register advanced on each read (`src/Wifi.cpp:2018-2021`).

### Transport calls

| Call | Made from | LocalMP behaviour | Blocks |
|---|---|---|---|
| `MP_Begin` / `MP_End` | Wi-Fi power on and off, `Wifi.cpp:357`, `365` | Sets or clears the instance's bit in `ConnectedBitmask`. `Begin` also discards anything queued for it (`LocalMP.cpp:64-80`) | No |
| `MP_SendPacket` | Ordinary and beacon frames, `Wifi.cpp:653`, `669` | Appends to the frame ring read by every connected instance | No |
| `MP_SendCmd` | Host command frame, `Wifi.cpp:659` | Same ring. Records the sender as host and empties the host's reply queue (`LocalMP.cpp:179-187`) | No |
| `MP_SendReply` | Client reply, `Wifi.cpp:664`, `825`, `1497` | Appends to the reply ring and wakes the recorded host | No |
| `MP_SendAck` | Host ack frame, `Wifi.cpp:935` | Frame ring | No |
| `MP_RecvPacket` | Poll, `Wifi.cpp:1581` | Takes the next frame if one is there (`LocalMP.cpp:211-257`) | No |
| `MP_RecvHostPacket` | Associated client at `NextSync`, `Wifi.cpp:1587` | Same ring, waits up to the timeout. Returns -1 if the host has disconnected (`LocalMP.cpp:284-297`) | Yes |
| `MP_RecvReplies` | Host, end of the command frame, `Wifi.cpp:1058` | Waits for replies until every connected instance or every expected ID has answered. Gives up when one wait for the next reply times out, so the whole call can exceed the timeout. Returns at once if no other instance is connected (`LocalMP.cpp:299-364`) | Yes |

Frames are ordered first in, first out per receiver. An instance skips its own frames. Each frame the core sends starts with a 12-byte header (rate at byte 8, channel at byte 9, length at bytes 10 and 11) followed by the 802.11 frame. The transport adds the sender, type and `USTimestamp`.

### Joining

Before association neither side is synchronised. Both poll every 512 µs (`Wifi.cpp:1848-1854`). Beacons, authentication and association frames are picked up at whatever emulated time the poll happens to find them. While `IsMP` is false a console ignores command and reply frames (`Wifi.cpp:1614-1623`). `IsMP` turns on when the game enables the beacon slot (`Wifi.cpp:2415-2416`), or on the client when it receives an association response.

melonDS carries two admitted hacks here. It widens the post-beacon window by 10 when it sees authentication or association frames, because unsynchronised frames can arrive late (`Wifi.cpp:1651-1660`). It also drops multiplayer frames for consoles not in a session (`Wifi.cpp:1614`).

When a client receives an association response with a nonzero ID, it sets `IsMPClient`, copies the host's timestamp into `USTimestamp`, and sets `NextSync` from the frame length (`Wifi.cpp:1662-1679`). `RXTimestamp` is normally 0 at that point, so the new `NextSync` is in the past and the client waits for a host frame on the next tick *(inferred)*.

### The command cycle

1. The game arms the command slot. melonDS sets `MPClientFail = 0xFFFE` (`Wifi.cpp:784`) and sends the frame with `MP_SendCmd` when the preamble ends.
2. A client receives it at the host's timestamp plus the frame's air time. On completion, `FinishRX` sends the prepared reply at once, or an empty reply if this client is not in the command's mask (`Wifi.cpp:1481-1498`). A client with reception disabled, or one still ignoring multiplayer frames, sends nothing, not even the empty reply (TODO at `Wifi.cpp:1495`, filter at `1614-1623`).
3. When the host's command frame finishes transmitting, the host calls `MP_RecvReplies` and stops until it returns (`Wifi.cpp:1052-1063`). Host emulated time does not advance during the wait.
4. The host then spreads the replies over emulated time, one per reply window, and writes each into its receive buffer (`Wifi.cpp:949-964`, `1517-1556`).
5. The host sends the ack (`Wifi.cpp:890-937`, `1119-1137`). Its first four bytes tell the client how far it may run. With no failures that is the smaller of the remaining command count and the time to the next beacon, less margins (`Wifi.cpp:920-930`). With failures it is one preamble length.
6. The host does not retry failed clients. The retry branch is disabled with `&& false` and a comment saying it causes instability (`Wifi.cpp:1159`).

A reply stamped more than 32 µs before the host's current time is discarded as stale (`LocalMP.cpp:334`). Replies are stored by association ID, so their arrival order does not matter.

### The client's delay rule

Once associated, a client does not start receiving a frame when it gets it. It sets `RXTimestamp` to the frame's timestamp, or to its own time if that is later, and `NextSync` to the end of the frame plus the reply window (command frames) or plus the ack's run-ahead value (`Wifi.cpp:1690-1714`). It runs to `RXTimestamp`, receives, runs to `NextSync`, then blocks for the next frame (`Wifi.cpp:1755-1769`). This is a lookahead protocol. The host's ack is a promise not to send before a given time.

The host has no such rule. A frame from a client that is not a reply reaches the host whenever a poll finds it.

### Order inside one Wi-Fi tick

`Wifi::USTimer` (`Wifi.cpp:1753-1935`) advances `USTimestamp`, then on an associated client delivers a due frame and blocks if `NextSync` has passed, then steps the emulated access point's millisecond timer, the beacon counters and the command counter, then starts a pending transmission or polls, then advances the transmission in progress and copies received data into console RAM one halfword at a time.

## Where host timing changes results

"Two consoles" means two associated consoles under LocalMP on an unloaded machine.

| # | Source | Effect | Matters for two consoles |
|---|---|---|---|
| 1 | Non-blocking poll, `Wifi.cpp:1581`, `LocalMP.cpp:215` | The emulated time at which a frame is noticed depends on thread order. Beacons change the guest-visible `USCounter` this way | Yes, while joining and leaving, and for any client data frame |
| 2 | Client wait timeout, `Wifi.cpp:1765-1769` | On timeout the client runs 8 µs and tries again (TODO at 1767). Each further timeout moves the frame later in client time | Only if the host stalls (load, pause, debugger) |
| 3 | Reply wait timeout, `LocalMP.cpp:313-317` | Partial reply mask. The command is marked failed (status 5), the ack carries the failure mask and a short run-ahead | Only if the client stalls |
| 4 | Association copies the host clock, `Wifi.cpp:1677` | The moment of the jump follows source 1 | Yes, once per join |
| 5 | `MP_Begin` / `MP_End`, `LocalMP.cpp:64-80`, `305-309` | Whether the host waits for a console, and which queued frames survive, depend on when its power state changes relative to the peer | At Wi-Fi power changes |
| 6 | Unguarded shared state | `ConnectedBitmask` is read without the lock (`LocalMP.cpp:305`), `MPHostinst` after unlocking (`LocalMP.cpp:197`). Ring overflow is detected only by a bad magic number (TODO at 164, check at 220-232) | Not normally |
| 7 | More than one sender | Frames from different instances queue in host-time order | Three or more consoles |
| 8 | Frontend pacing | Each thread limits its own speed against the host clock or audio (`EmuThread.cpp:376-405`, `EmuInstanceAudio.cpp:138-150`). This sets the relative progress that sources 1 to 3 depend on | Yes, through source 1 |
| 9 | LAN transport | Drops queued packets by age in host milliseconds (`LAN.cpp:808-819`), sends unreliably (`LAN.cpp:947`), waits with a host timeout (`LAN.cpp:837-841`) | LAN only |
| 10 | RTC | Set from the host clock (`EmuInstance.cpp:1203-1210`) | Yes, unless the test fixes it |
| 11 | Internet backends | Host network data, host DNS, `CLOCK_MONOTONIC` for slirp timers, and libslirp called from both console threads with no lock in `Net.cpp` or `Net_Slirp.cpp` *(the race is inferred)* | Only with Nintendo Wi-Fi Connection |

Sources 1, 2 and 3 are the ones a two-console design has to define. The instance MAC address is derived from the instance number (`EmuInstance.cpp:1722-1745`) and is stable.

## When melonDS repeats itself

With two instances under LocalMP, both already associated, no timeout, no Wi-Fi power change, no client frames other than replies, and fixed RTC and input, every exchange passes through one of the two blocking calls. The results then depend only on guest state *(inferred)*. Outside those conditions there is no single melonDS result to match. There is a set of them, one for each way the threads can interleave.

## Running two consoles on one clock

### The reference driver

Build a headless program around the unchanged melonDS core that creates two `NDS` objects and implements the eight `Platform::MP_*` functions itself, keeping LocalMP's queue rules: per-receiver order, flush on `Begin`, reply queue emptied on each command, the 32 µs stale filter, replies stored by ID. Give each console a thread and pass one baton between them, so only one ever runs and the switch happens only inside those calls. Threads are needed because the core blocks in the middle of `RunFrame`.

For a clock, use the ARM7 cycle count from the public `NDS::GetSysClockCycles(0)` (`src/NDS.cpp:1526`). Do not use `USTimestamp`, which jumps at association.

Under any of the orders below, each console sees something stock LocalMP could have shown it on a suitably lucky host, with no timeout firing *(inferred)*. The new core then implements the same transport rule and must produce the same traces.

The timeouts must become emulated-time rules. A client waiting for the host simply waits. A host waiting for replies needs a rule for the client that never answers: return the partial mask once that client passes a deadline in emulated time, or itself blocks waiting for the host. One frame of client time is a reasonable deadline. It is a choice, though, and belongs in the trace header.

### Design A: lockstep by smallest clock (recommended)

Every `MP_*` call, send or receive, executes only when the caller has the smallest clock among consoles that are not blocked. Ties go to the lower instance number. Transport operations then happen in one global emulated-time order, so no visibility rules are needed: a poll sees exactly what was sent earlier in that order. A blocked console drops out of the minimum until its data exists. A console with Wi-Fi off makes no calls, so the driver also takes the baton back at each frame boundary.

It matches melonDS by construction, because it is the melonDS core with one chosen thread order. The cost is that only one console runs at a time, and there is a switch at least every 512 µs while unsynchronised.

Deadlock is possible only when the host waits for a reply that will not come and the client then waits for the next host frame. A client with reception disabled does that. The reply rule above covers it.

### Design B: conservative lookahead on two threads

Run both consoles concurrently. Tag each frame with the sender's clock. A poll at time T waits until every peer has published a clock of at least T (or is blocked on this console), then returns only frames sent at or before T, using the same tie rule. A client waiting for the host and a host waiting for replies wait for the data. The client runs freely up to `NextSync`, which is the protocol's own lookahead.

Its results equal design A's, provided the tie rule and `Begin`/`End` ordering are applied identically. It buys parallelism mostly during client run-ahead. Do it second, and test it by comparing against A.

### Design C: fixed quantum with a barrier

Each console runs a quantum (one Wi-Fi tick, or a scanline), then both exchange queues. A poll sees only frames sent before the current quantum began. This is easy to run in parallel and to save and restore.

It does not match A, because polled frames arrive up to one quantum later. The delayed order is still one stock melonDS could produce *(inferred)*, so C could be the reference instead, as long as the driver and the new core both use it. The blocking reply wait breaks the barrier: the client has to run ahead inside the host's quantum. That special case removes much of the simplicity.

### Replaying a real melonDS session

To compare against stock melonDS with its own threading, record what each receive call returned, numbered per console, and feed the same answers to the new core. Given the same ROM, firmware, RTC and input, the core's behaviour between calls is fixed, so the replay is exact *(inferred)*. This checks the core but not the scheduler.

### First experiment

1. Write the reference driver with design A.
2. Run two consoles through a join and a few hundred command cycles, twice, the second time under heavy host load. The two traces must be byte-identical.
3. Run stock LocalMP the same way and confirm its post-association cycle matches the driver's. This tests the two claims marked inferred above.
4. Only then port the transport rule to the new core.

Step 2 needs a program that performs a local multiplayer exchange. None of the test ROMs listed in [hardware-tests.md](hardware-tests.md) was identified as doing so.

## Trace format

Record at the `MP_*` boundary, one JSON object per line, one file per console. This needs no core changes.

Header line:

```json
{"format":1,"melonds":"94f9bf534cdd","instance":0,"rom_sha256":"…","firmware_sha256":"…","rtc":"2000-01-01T00:00:00","order":"min-clock","reply_deadline_cycles":560190}
```

One line per call:

```json
{"n":1042,"call":"RecvReplies","cyc":81234567,"us":2423601,"aidmask":2,"ret":2,"frames":[{"src":1,"seq":377,"ts":2423590,"aid":1,"len":60,"data":"hex…"}]}
```

- `n` counts this console's transport calls. It is the replay key.
- `cyc` is the ARM7 cycle count. `us` is the `USTimestamp` the core passed, where the call has one.
- `src` and `seq` identify a frame by sender and the sender's send count, so a receive can be matched to its send.
- Store the frame bytes whole, including the 12-byte header. Empty polls can be omitted, since `n` still counts them.

The comparison is line by line, and the first differing `n` is the point of divergence. For Wireshark, strip the 12-byte header and write pcapng with link type 105 (IEEE 802.11), one interface per console. The frame check sequence in these frames is not meaningful.

Transport traces do not show guest-visible effects. Add a per-frame hash of console RAM, Wi-Fi RAM and Wi-Fi registers on both sides to catch those.

## Nintendo Wi-Fi Connection

### What melonDS provides

**Access point.** Each console has its own emulated access point (`src/WifiAP.cpp`): SSID `melonAP`, BSSID `00:F0:77:77:77:77`, channel 6, open authentication, no encryption, a beacon about every 131 ms (`WifiAP.cpp:36-38`, `98-108`, `313-347`). It answers probe, authentication, association, disassociation and deauthentication requests (`WifiAP.cpp:111-259`). It forwards client data frames that carry an LLC/SNAP header as Ethernet, and wraps incoming Ethernet for the console's MAC or broadcast the same way (`WifiAP.cpp:262-311`, `369-415`). Generated firmware comes with this network already configured (`SPI_Firmware.h:40`, `SPI_Firmware.cpp:66-74`, `EmuInstance.cpp:1564` onward). With dumped firmware the user configures it.

**Backend**, chosen by the `LAN.DirectMode` setting (`main.cpp:88-118`):

- slirp, the default. A user-space NAT on `10.64.0.0/24` with gateway `.1`, DNS `.2` and DHCP from `.16` (`Net_Slirp.cpp:43-46`, `146-167`). melonDS answers DNS queries sent to `10.64.0.2:53` itself, using the host's `getaddrinfo` on the emulation thread: one question, IPv4 only, TTL fixed at an hour, address 0 on failure (`Net_Slirp.cpp:211-366`, `386`). Everything else goes to libslirp. Host sockets are polled with a zero timeout, and only once the console has associated (`Net_Slirp.cpp:447-461`, `WifiAP.cpp:369-371`).
- PCap, "direct mode". Loads libpcap or wpcap at run time and bridges frames to a host adapter (`src/net/Net_PCap.cpp`).

**The service.** Nintendo [ended Nintendo Wi-Fi Connection](https://en-americas-support.nintendo.com/app/answers/detail/a_id/6026/) on 2014-05-20. Third-party replacement servers are used by entering their DNS address in the console's connection settings. Those queries are not addressed to `10.64.0.2`, so they leave through slirp as ordinary UDP (this follows from `Net_Slirp.cpp:386`). Some games also need a patched ROM, according to the [DS-Homebrew wiki](https://github.com/DS-Homebrew/wiki/blob/main/pages/_en-US/ds-index/wifi.md). melonDS patches nothing (see the `TODO: WFC patch??` at `WifiAP.cpp:287`). I did not test a connection to any server.

### What a replacement needs

- The access point: beacons, the management replies and the 802.11 to Ethernet conversion. It is about 400 lines in melonDS.
- A user-space network stack: ARP, DHCP, DNS, ICMP, and UDP and TCP translation onto host sockets. The practical route is to call libslirp through Blood's FFI (see [the FFI example](../blood-examples/ffimap/main.blood)). Writing that stack in Blood is a project of its own.
- A determinism boundary. Record what `Net_RecvPacket` returns, keyed by call number, and replay it. Without that, no run with a network is repeatable.
- One owner for the network stack. With two consoles in one process, all calls into it should come from the scheduler.

### Licences and dependencies

| Component | Licence | How it is used |
|---|---|---|
| melonDS | GPL-3.0-or-later (file headers) | Porting or translating its code makes the new work a derivative. This repository is already GPL-3 |
| libslirp 4.8.0, bundled in `src/net/libslirp` | BSD-3-Clause, with some MIT files (SPDX tags) | Default internet backend. `USE_SYSTEM_LIBSLIRP` uses the system copy instead |
| glib shim, `src/net/libslirp/glib` | No licence header found. Presumably covered by melonDS's GPL *(inferred)* | Lets libslirp build without GLib. Not needed with a system libslirp |
| ENet | MIT, per the project. Not bundled and not checked here | LAN local multiplayer only |
| libpcap headers, `src/net/pcap` | BSD | Direct mode. The library is loaded at run time. Npcap's terms on Windows were not checked |

All of these can be combined with a GPL-3 project.

## Upstream has moved

Commit `10a173b` (2026-06-07), after the reference, changes `SetIRQ13` (`Wifi.cpp:392-403`). The reference powers the transceiver down in any power-saving mode except 3. The newer code does so only in mode 0. A trace taken from a later melonDS can differ for this reason alone.

## Not checked

- Nothing was run, so no statement here about run-time behaviour has been observed.
- `Netplay.cpp` was only checked for reachability. `LAN.cpp` was read for its send, receive and timing paths.
- How real hardware behaves. The sources above describe melonDS, including its guesses and hacks.
