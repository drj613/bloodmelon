# Local wireless and Nintendo Wi-Fi Connection in melonDS

With two linked consoles, stock melonDS can give different results from the same inputs. A port
that has to match an exact trace needs a fixed transport order, which
[tools/linkcore](../../tools/linkcore/README.md) provides.

Everything here comes from reading upstream [melonDS](https://github.com/melonDS-emu/melonDS) at
commit `94f9bf534cdd1e8f89232607241aef6ca9f23882` (2026-04-10), not from running it. A statement
marked *(inferred)* is an untested conclusion from the code. Paths are relative to that
repository. A bare file name stands for `src/` (`Wifi.cpp`, `WifiAP.cpp`, `SPI_Firmware.*`,
`NDS.cpp`), `src/net/` (`LocalMP.cpp`, `LAN.cpp`, `Net.cpp`, `Net_*.cpp`) or
`src/frontend/qt_sdl/` (`Emu*.cpp`, `main.cpp`).

## Why results differ

- Each console runs on its own thread, and the threads meet only inside the `Platform::MP_*`
  calls (`src/Platform.h:299-307`). A driver can impose an order there without changing the core.
- A host waiting for replies, and an associated client waiting for the next host frame, time out
  in host time (25 ms by default).
- Every other receive is a non-blocking poll, which depends on thread order. This affects joining,
  leaving and any frame a client sends outside a reply. The command and reply cycle of two
  associated consoles should repeat if no timeout fires *(inferred)*.

## How two instances exchange frames

### Layers

`src/Wifi.cpp` calls `Platform::MP_*`. The Qt frontend forwards those to the current
`MPInterface` with the instance number (`src/frontend/qt_sdl/Platform.cpp:475-527`).
`MPInterface` is one of:

- `LocalMP`, shared memory rings and semaphores inside one process (`src/net/LocalMP.cpp`). The
  frontend selects it at startup (`src/frontend/qt_sdl/main.cpp:363`).
- `LAN`, ENet over UDP between machines (`src/net/LAN.cpp`).
- A dummy that returns 0 for everything (`src/net/MPInterface.cpp`).

`src/net/Netplay.cpp` is compiled but never created by `MPInterface`.

### Clocks

| Name | What it is | Where |
|---|---|---|
| Wi-Fi tick | Scheduler event every 8 µs, `33513982*8` cycles per million with the remainder carried | `src/Wifi.cpp:319-329` |
| `USTimestamp` | Private µs counter, stamped on every frame sent. A client overwrites it with the host's value when it associates | `src/Wifi.cpp:1662-1679` |
| `USCounter` | The µs counter the game can read and write. A received beacon with the matching BSSID sets it | `src/Wifi.cpp:2026-2029`, `1500-1514` |
| `NextSync` | Client only. The `USTimestamp` up to which the client may run before it must hear from the host | `src/Wifi.cpp:1690-1714` |
| `RXTimestamp` | Client only. When a frame already taken from the transport starts being received | `src/Wifi.cpp:1696-1699`, `1757-1763` |

The 8 µs tick is deterministic. So is `W_Random`, a shift register advanced on each read
(`src/Wifi.cpp:2018-2021`).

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
| `MP_RecvReplies` | Host, end of the command frame, `Wifi.cpp:1058` | Waits until every connected instance or every expected ID has answered. Gives up when one wait for the next reply times out, so the whole call can exceed the timeout. Returns at once if no other instance is connected (`LocalMP.cpp:299-364`) | Yes |

Frames are first in, first out per receiver, and an instance skips its own. Each frame the core
sends starts with a 12-byte header (rate at byte 8, channel at byte 9, length at bytes 10 and 11)
followed by the 802.11 frame. The transport adds the sender, type and `USTimestamp`.

### Joining

Before association neither side is synchronised. Both poll every 512 µs (`Wifi.cpp:1848-1854`).
While `IsMP` is false a console ignores command and reply frames (`Wifi.cpp:1614-1623`). `IsMP`
turns on when the game enables the beacon slot (`Wifi.cpp:2415-2416`), or on the client when it
receives an association response. melonDS widens the post-beacon window by 10 for authentication
and association frames, which can arrive late (`Wifi.cpp:1651-1660`, marked as a hack).

On an association response with a nonzero ID, the client sets `IsMPClient`, copies the host's
timestamp into `USTimestamp` and sets `NextSync` from the frame length (`Wifi.cpp:1662-1679`).

### The command cycle

1. The game arms the command slot. melonDS sets `MPClientFail = 0xFFFE` (`Wifi.cpp:784`) and sends
   the frame with `MP_SendCmd` when the preamble ends.
2. A client receives it at the host's timestamp plus the frame's air time. On completion,
   `FinishRX` sends the prepared reply at once, or an empty reply if this client is not in the
   command's mask (`Wifi.cpp:1481-1498`). A client with reception disabled, or one still ignoring
   multiplayer frames, sends nothing, not even the empty reply (TODO at `Wifi.cpp:1495`, filter at
   `1614-1623`).
3. When the host's command frame finishes transmitting, the host calls `MP_RecvReplies` and stops
   until it returns (`Wifi.cpp:1052-1063`). Host emulated time does not advance during the wait.
4. The host spreads the replies over emulated time, one per reply window, and writes each into its
   receive buffer (`Wifi.cpp:949-964`, `1517-1556`).
5. The host sends the ack (`Wifi.cpp:890-937`, `1119-1137`). Its first four bytes tell the client
   how far it may run. With no failures that is the smaller of the remaining command count and the
   time to the next beacon, less margins (`Wifi.cpp:920-930`). With failures it is one preamble
   length.
6. The host does not retry failed clients. The retry branch is disabled with `&& false` and a
   comment saying it causes instability (`Wifi.cpp:1159`).

A reply stamped more than 32 µs before the host's current time is discarded as stale
(`LocalMP.cpp:334`). Replies are stored by association ID, so their arrival order does not matter.

### The client's delay rule

An associated client sets `RXTimestamp` to a received frame's timestamp, or to its own time if
that is later, and `NextSync` to the end of the frame plus the reply window (command frames) or
plus the ack's run-ahead value (`Wifi.cpp:1690-1714`). It runs to `RXTimestamp`, receives, runs
to `NextSync`, then blocks for the next frame (`Wifi.cpp:1755-1769`). The host has no such rule:
a frame from a client that is not a reply reaches it whenever a poll finds it.

### Order inside one Wi-Fi tick

`Wifi::USTimer` (`Wifi.cpp:1753-1935`), in order: advance `USTimestamp`; on an associated client,
deliver a due frame and block if `NextSync` has passed; step the access point's millisecond
timer, the beacon counters and the command counter; start a pending transmission or poll; advance
the transmission in progress; copy received data into console RAM one halfword at a time.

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

The instance MAC address comes from the instance number (`EmuInstance.cpp:1722-1745`) and is
stable.

## The order a port has to match

[linkcore](../../tools/linkcore/README.md#how-the-consoles-are-ordered) lets an `MP_*` call run
only when its caller has the smallest ARM7 clock (`NDS::GetSysClockCycles(0)`,
`src/NDS.cpp:1526`) among consoles that are not blocked. `USTimestamp` cannot be the clock,
because it jumps at association. Each console needs its own thread, because the core blocks in
the middle of `RunFrame`. Each console then sees something stock LocalMP could have shown it with
no timeout *(inferred)*.

A client with reception disabled never replies, and then waits for the next host frame, so
linkcore gives the reply wait a deadline in emulated time.

To check a core against stock melonDS with its own threading, record what each receive call
returns, numbered per console, and feed the same answers to the new core. With the same ROM,
firmware, RTC and input the replay is exact *(inferred)*.

For Wireshark, take frames from `linkrun --frame-bytes`, strip the 12-byte header and write pcapng
with link type 105 (IEEE 802.11). The frame check sequence in these frames is not meaningful.

## Nintendo Wi-Fi Connection

Each console has its own emulated access point (`src/WifiAP.cpp`): SSID `melonAP`, BSSID
`00:F0:77:77:77:77`, channel 6, open and unencrypted, a beacon about every 131 ms. It
answers the management frames and converts data frames to and from Ethernet
(`WifiAP.cpp:262-311`, `369-415`).
Generated firmware has this network configured (`SPI_Firmware.cpp:66-74`); dumped firmware needs
it set up by hand.

The `LAN.DirectMode` setting chooses the backend (`main.cpp:88-118`):

- slirp, the default: a user-space NAT on `10.64.0.0/24` with gateway `.1`, DNS `.2` and DHCP from
  `.16` (`Net_Slirp.cpp:43-46`, `146-167`). melonDS answers DNS queries to `10.64.0.2:53` itself
  with the host's `getaddrinfo`, on the emulation thread (`Net_Slirp.cpp:211-366`).
- PCap ("direct mode"): bridges frames to a host adapter with libpcap or wpcap
  (`src/net/Net_PCap.cpp`).

Nintendo [ended the service](https://en-americas-support.nintendo.com/app/answers/detail/a_id/6026/)
on 2014-05-20. Players reach replacement servers by setting their DNS address on the console.
Those queries leave through slirp as ordinary UDP (`Net_Slirp.cpp:386`). Some games also need a
[patched ROM](https://github.com/DS-Homebrew/wiki/blob/main/pages/_en-US/ds-index/wifi.md);
melonDS patches nothing. No connection to a server has been tested.

A port needs the access point (about 400 lines in melonDS), a user-space network stack (libslirp
through Blood's FFI is far less work than a new one), and record and replay of what
`Net_RecvPacket` returns, without which no run with a network repeats. With two consoles in one
process, all calls into the stack should come from the scheduler.

## Licences

All of these can be combined with a GPL-3 project.

| Component | Licence | Use |
|---|---|---|
| melonDS | GPL-3.0-or-later | A port or translation is a derivative |
| libslirp 4.8.0 (`src/net/libslirp`) | BSD-3-Clause, some files MIT | Default internet backend. `USE_SYSTEM_LIBSLIRP` uses the system copy |
| glib shim (`src/net/libslirp/glib`) | No licence header. Presumably melonDS's GPL *(inferred)* | Builds libslirp without GLib |
| ENet | MIT per the project (not checked) | LAN multiplayer |
| libpcap headers (`src/net/pcap`) | BSD | Direct mode. Npcap's terms on Windows are not checked |

## Limits

- Upstream commit `10a173b` (2026-06-07), after the reference, changes `SetIRQ13`
  (`Wifi.cpp:392-403`). The reference powers the transceiver down in any power-saving mode except
  3, the newer code only in mode 0. A trace from a later melonDS can differ for this reason alone.
- `Netplay.cpp` was only checked for reachability. `LAN.cpp` was read for its send, receive and
  timing paths only.
- Real hardware is not covered. The sources describe melonDS, including its guesses and hacks.
