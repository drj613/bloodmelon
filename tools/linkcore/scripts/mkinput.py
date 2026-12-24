#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Turn a readable two-console input plan into two linkrun input scripts.

usage: mkinput.py [--swap] plan.txt out0.txt out1.txt

Plan lines: <frame> <0|1|*> <KEY[+KEY]|tap X Y> [hold=N]; '#' starts a comment.
A press holds 6 frames (or N) and then releases. Frames count from boot.
--swap gives console 0's lines to console 1 and the other way round.
"""
import sys

BITS = dict(A=0, B=1, SELECT=2, START=3, RIGHT=4, LEFT=5, UP=6, DOWN=7, R=8, L=9, X=10, Y=11)


def convert(lines, swap=False, name="plan"):
    """Plan text lines to the two input scripts."""
    events = [[], []]
    for number, line in enumerate(lines, 1):
        t = line.split("#")[0].split()
        if not t:
            continue
        hold = 6
        if t[-1].startswith("hold="):
            hold = int(t.pop()[5:])
        frame, who = int(t[0]), t[1]
        mask, touch = 0xFFF, ""
        if t[2] == "tap":
            touch = f" touch {int(t[3])} {int(t[4])}"
        else:
            for key in t[2].split("+"):
                mask &= ~(1 << BITS[key])
        if who not in ("0", "1", "*"):
            sys.exit(f"{name}:{number}: console must be 0, 1 or *")
        for console in (0, 1):
            if who in ("*", str(console)):
                target = 1 - console if swap else console
                events[target].append((frame, hold, f"{frame} 0x{mask:03X}{touch}", number))
    scripts = []
    for script in events:
        script.sort()
        out = []
        for i, (frame, hold, text, number) in enumerate(script):
            out.append(text)
            end = frame + hold
            following = script[i + 1][0] if i + 1 < len(script) else None
            if following is None or following > end:
                out.append(f"{end} 0xFFF")
            elif following < end:
                sys.exit(f"{name}:{number}: presses overlap at frame {following}")
        scripts.append("\n".join(out) + "\n")
    return scripts


def main():
    args = sys.argv[1:]
    swap = "--swap" in args
    args = [a for a in args if a != "--swap"]
    if len(args) != 3:
        sys.exit(__doc__)
    with open(args[0]) as f:
        scripts = convert(f, swap, args[0])
    for path, text in zip(args[1:], scripts):
        with open(path, "w") as f:
            f.write(text)


if __name__ == "__main__":
    main()
