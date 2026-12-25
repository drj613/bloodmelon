#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Shows that the generated vectors reach each path of the reference's unit, by
line counts of its two source files and by counts over the records. Run it after
`wifivec` has written the vectors: the counts add up over the runs since the
build or the last `cover.py --reset`. Exits 1 when a path has no count."""

import argparse
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

# label, file, function, text of the line. The count is the line's. With a
# fifth entry it is the smallest count of the line's branches: both ways taken.
LINES = [
    ("power: POWCNT2", "Wifi", "SetPowerCnt", "Enabled = val"),
    ("power: microsecond power register", "Wifi", "Write", "case W_PowerUS:"),
    ("power: transmit power register", "Wifi", "Write", "case W_PowerTX:"),
    ("power: state register", "Wifi", "Write", "IOPORT(W_PowerState) = val;"),
    ("power: force register", "Wifi", "Write", "IOPORT(W_PowerForce) = val;"),
    ("power: power-down control", "Wifi", "Write", "IOPORT(W_PowerDownCtrl) = val & 0x0003;"),
    ("power: mode reset set", "Wifi", "Write", "IOPORT(0x27C) = 0x0005;"),
    ("power: mode reset cleared", "Wifi", "Write", "IOPORT(0x27C) = 0x000A;"),
    ("power: transceiver on", "Wifi", "UpdatePowerStatus", "IOPORT(W_TRXPower) = 1;"),
    ("power: off while busy", "Wifi", "UpdatePowerStatus", "IOPORT(W_TRXPower) = 2;"),
    ("power: awake after delay", "Wifi", "USTimer", "IOPORT(W_PowerState) = 0;"),
    ("power: off after a transfer", "Wifi", "USTimer", "IOPORT(W_TRXPower) = 0;"),
    ("baseband write", "Wifi", "Write", "BBRegs[regid] ="),
    ("baseband read", "Wifi", "Read", "return BBRegs[IOPORT(W_BBCnt) & 0xFF];"),
    ("RF transfer, type 2", "Wifi", "RFTransfer_Type2", "u32 id = (IOPORT(W_RFData2)"),
    ("RF transfer, type 3", "Wifi", "RFTransfer_Type3", "u32 id = (IOPORT(W_RFData1)"),
    ("compare interrupt", "Wifi", "MSTimer", "SetIRQ14(0);"),
    ("beacon count interrupt", "Wifi", "MSTimer", "SetIRQ14(1);"),
    ("post-beacon interrupt", "Wifi", "SetIRQ13", "SetIRQ(13);"),
    ("pre-beacon interrupt", "Wifi", "SetIRQ15", "SetIRQ(15);"),
    ("interrupt line raised", "Wifi", "CheckIRQ", "NDS.SetIRQ(1, IRQ_Wifi);"),
    ("transmit: LOC slot", "Wifi", "StartTX_LocN", "slot->Valid = true;"),
    ("transmit: command slot", "Wifi", "StartTX_Cmd", "slot->Valid = true;"),
    ("transmit: beacon slot", "Wifi", "StartTX_Beacon", "slot->Valid = true;"),
    ("transmit: LOC3 first", "Wifi", "FireTX", "StartTX_LocN(3, 2);"),
    ("transmit: LOC2 first", "Wifi", "FireTX", "StartTX_LocN(2, 1);"),
    ("transmit: command first", "Wifi", "FireTX", "MPClientFail = 0xFFFE;"),
    ("transmit: rate 2 Mbit", "Wifi", "StartTX_LocN", "if (rate == 0x14) slot->Rate = 2;"),
    ("transmit: WEP check word", "Wifi", "TXSendFrame", "u32 wep_fcs ="),
    ("command: countdown too short", "Wifi", "StartTX_Cmd", "slot->CurPhase = 13;"),
    ("command: sent", "Wifi", "TXSendFrame", "Platform::MP_SendCmd("),
    ("command: replies taken", "Wifi", "ProcessTX", "res = Platform::MP_RecvReplies("),
    ("command: reply received", "Wifi", "MPClientReplyRX", "memcpy(RXBuffer, reply, 12+framelen);"),
    ("command: acknowledgement", "Wifi", "SendMPAck", "Platform::MP_SendAck("),
    ("command: acknowledgement with failures", "Wifi", "SendMPAck", "*(u32*)&ack[0] = PreambleLen(TXSlots[1].Rate);"),
    ("command: client errors counted", "Wifi", "ReportMPReplyErrors", "IOPORT8(W_CMDStat0 + i)++;"),
    ("command: timed out", "Wifi", "ProcessTX", "case 13:"),
    ("client: reply frame", "Wifi", "SendMPReply", "TXSendFrame(slot, 5);"),
    ("client: empty reply", "Wifi", "SendMPReply", "SendMPDefaultReply();"),
    ("client: blank for the host", "Wifi", "FinishRX", "Platform::MP_SendReply(nullptr, 0,"),
    ("client: associated", "Wifi", "CheckRX", "IsMPClient = true;"),
    ("client: deauthenticated by the host", "Wifi", "CheckRX", "NextSync = 0;"),
    ("client: deauthenticates", "Wifi", "ProcessTX", "IsMPClient = false;"),
    ("client: clock from a beacon", "Wifi", "FinishRX", "USCounter = timestamp;"),
    ("receive: frame stored", "Wifi", "FinishRX", "SetIRQ(0);"),
    ("receive: repeated command dropped", "Wifi", "FinishRX", "cmd_dupe = true;", "both"),
    ("receive: management, other network", "Wifi", "FinishRX", "u8* bssid = &RXBuffer[12 + 16];"),
    ("receive: control frame", "Wifi", "FinishRX", "u8* bssid = &RXBuffer[12 + 4];"),
    ("receive: data, reply address", "Wifi", "FinishRX", "rxflags |= 0x000F;"),
    ("receive: buffer wrap", "Wifi", "IncrementRXAddr", "addr = (IOPORT(W_RXBufBegin) & 0x1FFE);"),
    ("receive: buffer full", "Wifi", "USTimer", "RXTime = 0;"),
    ("receive filter: retransmitted", "Wifi", "FinishRX", "if (!(rxfilter & (1<<0)))", "both"),
    ("receive filter: subtype 1", "Wifi", "FinishRX", "if (!(rxfilter & (1<<1))) return;", "both"),
    ("receive filter: subtype 2", "Wifi", "FinishRX", "if (!(rxfilter & (1<<2))) return;", "both"),
    ("receive filter: subtype 3", "Wifi", "FinishRX", "if (!(rxfilter & (1<<3))) return;", "both"),
    ("receive filter: subtype 5", "Wifi", "FinishRX", "if (!(rxfilter & (1<<4))) return;", "both"),
    ("receive filter: subtype 5, reply address", "Wifi", "FinishRX", "if (!(rxfilter & (1<<8))) return;", "both"),
    ("receive filter: subtype 6", "Wifi", "FinishRX", "if (!(rxfilter & (1<<5))) return;", "both"),
    ("receive filter: subtype 7", "Wifi", "FinishRX", "if (!(rxfilter & (1<<6))) return;", "both"),
    ("receive filter: acknowledgement", "Wifi", "FinishRX", "if (!(rxfilter & (1<<7))) return;", "both"),
    ("receive filter: data direction", "Wifi", "FinishRX", "if (IOPORT(W_RXFilter2) & (1<<fromto))", "both"),
    ("receive: data port interrupt", "Wifi", "Write", "SetIRQ(9);"),
    ("transmit data port interrupt", "Wifi", "Write", "SetIRQ(8);"),
    ("access point: association", "WifiAP", "HandleManagementFrame", "ClientStatus = 2;"),
    ("access point: probe", "WifiAP", "HandleManagementFrame", "case 0x4:"),
    ("access point: disassociation", "WifiAP", "HandleManagementFrame", "case 0xA:"),
    ("access point: authentication", "WifiAP", "HandleManagementFrame", "ClientStatus = 1;"),
    ("access point: deauthentication", "WifiAP", "HandleManagementFrame", "case 0xC:"),
    ("access point: data to the network", "WifiAP", "SendPacket", "Platform::Net_SendPacket("),
    ("access point: data from the network", "WifiAP", "RecvPacket", "rxlen = Platform::Net_RecvPacket("),
]


def gcov_counts(build: Path, work: Path) -> dict[str, list[list]]:
    """Each source line of the two files: [execution count, text, branch counts]."""
    found = {}
    for name in ("Wifi", "WifiAP"):
        data = next(build.rglob(f"{name}.cpp.gcda"), None)
        if data is None:
            sys.exit(f"cover.py: no {name}.cpp.gcda under {build}; run wifivec first")
        source = build / "melonds-patched" / "src" / f"{name}.cpp"
        subprocess.run(["gcov", "-b", "-c", "-o", str(data), str(source)], cwd=work, check=True,
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
        lines = []
        for line in (work / f"{name}.cpp.gcov").read_text(errors="replace").splitlines():
            if branch := re.match(r"branch\s+\d+ (?:taken (\d+)|never executed)", line):
                lines[-1][2].append(int(branch[1] or 0))
                continue
            if not re.match(r"\s*(-|#####|=====|\d+\*?):", line):
                continue        # call and function summaries
            count, _, text = line.split(":", 2)
            count = count.strip()
            if count == "-":
                number = None
            elif count in ("#####", "====="):
                number = 0
            else:
                number = int(count.rstrip("*"))
            lines.append([number, text, []])
        found[name] = lines
    return found


def line_count(lines: list[list], function: str, text: str, both: bool) -> int:
    start = next((i for i, (_, t, _) in enumerate(lines)
                  if re.match(rf"[\w\s\*]+\bWifi(AP)?::{function}\(", t)), None)
    if start is None:
        sys.exit(f"cover.py: no function {function} in the reference")
    for i in range(start, len(lines)):
        if text in lines[i][1]:
            # a label or a declaration has no count of its own; the next line has
            count, _, branches = next(line for line in lines[i:] if line[0] is not None)
            return min(branches, default=0) if both else count
    sys.exit(f"cover.py: no line {text!r} in {function}")


def records(path: Path):
    data = path.read_bytes()
    at = 8
    while at < len(data):
        kind, side, aux, a, b, length, ts = struct.unpack_from("<BBHIIIQ", data, at)
        yield kind, side, aux, a, b, ts, data[at + 24:at + 24 + length]
        at += 24 + length


def record_counts(vectors: list[Path]) -> dict[str, int]:
    k_read, k_write, k_frame, k_reply, k_lan, k_send = 4, 5, 8, 9, 11, 16
    s_packet, s_cmd, s_reply = 2, 3, 4
    counts = {label: 0 for label in (
        "read, 8 bits", "read, 16 bits", "read, 32 bits", "write, 8 bits", "write, 16 bits", "write, 32 bits",
        "sent: packet at 1 Mbit", "sent: packet at 2 Mbit", "command for 0 clients", "command for 1 client",
        "command for 15 clients", "reply sent by a client", "received: under 14 bytes",
        "received: over 1500 bytes", "received: 2048 bytes", "reply: empty", "reply: 1024 bytes",
        "from the network: 14 bytes", "from the network: 2014 bytes")}
    for path in vectors:
        for kind, _, aux, _, _, _, data in records(path):
            if kind == k_read:
                counts[f"read, {aux} bits"] += 1
            elif kind == k_write:
                counts[f"write, {aux} bits"] += 1
            elif kind == k_send and aux == s_packet and len(data) > 8:
                counts[f"sent: packet at {2 if data[8] == 0x14 else 1} Mbit"] += 1
            elif kind == k_send and aux == s_cmd and len(data) >= 40:
                clients = bin(struct.unpack_from("<H", data, 38)[0] >> 1).count("1")
                if clients in (0, 1, 15):
                    counts[f"command for {clients} client{'' if clients == 1 else 's'}"] += 1
            elif kind == k_send and aux == s_reply:
                counts["reply sent by a client"] += 1
            elif kind == k_frame:
                counts["received: under 14 bytes"] += len(data) < 14
                counts["received: over 1500 bytes"] += len(data) > 1500
                counts["received: 2048 bytes"] += len(data) == 2048
            elif kind == k_reply:
                counts["reply: empty"] += len(data) == 0
                counts["reply: 1024 bytes"] += len(data) == 1024
            elif kind == k_lan:
                counts["from the network: 14 bytes"] += len(data) == 14
                counts["from the network: 2014 bytes"] += len(data) == 2014
    return counts


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True, help="CMake build directory of wifivec")
    parser.add_argument("--reset", action="store_true", help="zero the line counts and stop")
    parser.add_argument("vectors", nargs="*", type=Path)
    args = parser.parse_args()
    build = args.build.resolve()
    if args.reset:
        for data in build.rglob("*.gcda"):
            data.unlink()
        return 0
    with tempfile.TemporaryDirectory(dir=build) as work:
        lines = gcov_counts(build, Path(work))
    counts = {label: line_count(lines[file], function, text, bool(both))
              for label, file, function, text, *both in LINES}
    counts.update(record_counts([v.resolve() for v in args.vectors]))
    missing = [label for label, count in counts.items() if count == 0]
    for label, count in counts.items():
        print(f"{count:12d}  {label}")
    for name, file_lines in lines.items():
        executable = [count for count, _, _ in file_lines if count is not None]
        print(f"{name}.cpp: {sum(c > 0 for c in executable)} of {len(executable)} lines reached")
    print(f"{len(missing)} paths not reached" + (": " + "; ".join(missing) if missing else ""))
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
