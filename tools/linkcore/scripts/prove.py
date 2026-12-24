#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run and check a whole linked session described by a JSON config.

usage: prove.py CONFIG.json [--steps a,b,...] [--jobs N] [--report-only]

Steps: a b c (the same session three times, c with a CPU burst), fill (again
with another heap fill, to find outputs that depend on uninitialised memory), load (continue a's middle pair state), change (the same with one
press added), swap (console roles exchanged), stock and stockjoin (melonDS
LocalMP, from boot with its own timeout and from just after joining with one
long enough never to fire), count and solo (instruction
counts). Paths in the config are relative to it. Exit status 1 if a check fails.
README.md lists the config keys.
"""
import argparse
import atexit
import collections
import filecmp
import json
import os
import signal
import subprocess
import sys
import time

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkinput  # noqa: E402

CLOCK_HZ = 33513982
SENDS = ("SendPacket", "SendCmd", "SendReply", "SendAck")
STEPS = ["a", "b", "c", "fill", "load", "change", "swap", "stock", "stockjoin", "count", "solo"]


# ---- running --------------------------------------------------------------

def load1():
    return os.getloadavg()[0]


def mem_available_gb():
    with open("/proc/meminfo") as f:
        for line in f:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) / 1048576
    return 0.0


class Config:
    def __init__(self, path):
        with open(path) as f:
            self.c = json.load(f)
        self.base = os.path.dirname(os.path.abspath(path))
        self.tool = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        repo = os.path.dirname(os.path.dirname(self.tool))
        self.linkrun = self.path(self.c.get("linkrun")) or os.path.join(repo, ".work/linkcore-build/linkrun")
        self.counting = self.path(self.c.get("counting")) or os.path.join(repo, ".work/linkcore-count/linkrun")
        self.work = self.path(self.c["work"])
        self.results = self.path(self.c.get("results", "results"))

    def path(self, p):
        return os.path.normpath(os.path.join(self.base, os.path.expanduser(p))) if p else None

    def dir(self, step):
        return os.path.join(self.work, step)

    def pair(self, name):
        return os.path.join(self.work, "pair_" + name)

    def command(self, step):
        """The linkrun command of a step, after writing its input scripts."""
        c, out = self.c, self.dir(step)
        os.makedirs(os.path.join(out, "shots"), exist_ok=True)
        for name in os.listdir(os.path.join(out, "shots")):
            os.remove(os.path.join(out, "shots", name))
        cmd = [self.counting if step in ("count", "solo") else self.linkrun,
               "--rom", self.path(c["rom"]), "--out", out]
        if step == "solo":
            s = c["solo"]
            cmd += ["--consoles", "1", "--state0", self.path(s["state"]), "--frames", str(s["frames"])]
            if s.get("save"):
                cmd += ["--save0", self.path(s["save"])]
            return cmd

        with open(self.path(c["plan"])) as f:
            plan = f.readlines()
        if step == "change":
            plan += [c["change"] + "\n"]
        for i, text in enumerate(mkinput.convert(plan, swap=step == "swap", name=c["plan"])):
            script = os.path.join(out, f"in{i}.txt")
            with open(script, "w") as f:
                f.write(text)
            cmd += [f"--input{i}", script]
        for i in (0, 1):
            if c.get(f"save{i}"):
                cmd += [f"--save{i}", self.path(c[f"save{i}"])]
        frames = c["stockjoin_frames"] if step == "stockjoin" else c["frames"]
        cmd += ["--frames", str(frames)]
        if c.get("shot_every"):
            cmd += ["--shot-every", str(c["shot_every"])]
        if step == "a":
            for name in ("join", "mid"):
                cmd += ["--save-at", f"{c[name + '_pair']}:{self.pair(name)}"]
        if step in ("load", "change"):
            cmd += ["--load", self.pair("mid")]
        if step == "stockjoin":
            cmd += ["--load", self.pair("join")]
        if step in ("stock", "stockjoin"):
            cmd += ["--transport", "stock"]
        if step == "stockjoin":
            cmd += ["--stock-timeout", str(c.get("stock_timeout_ms", 5000))]
        return cmd


def burst(cfg, run, seconds, note):
    """Once the session is linked and the machine has room, 4 busy loops at nice 19."""
    log = os.path.join(cfg.dir("c"), "link.jsonl")
    linked = False
    while run.poll() is None:
        if not linked and os.path.exists(log):
            with open(log, "rb") as f:
                linked = b'"assoc-resp"' in f.read()
        if linked and load1() < 8:
            break
        time.sleep(3)
    if run.poll() is not None:
        note["burst"] = "not run: the 1-minute load never fell under 8 while the session was linked"
        return
    before = load1()
    burners = [subprocess.Popen(["nice", "-n", "19", "sh", "-c", "while :; do :; done"]) for _ in range(4)]
    start = time.time()
    try:
        peak = before
        while time.time() - start < seconds and run.poll() is None:
            time.sleep(2)
            peak = max(peak, load1())
    finally:
        for p in burners:
            p.kill()
            p.wait()
    note["burst"] = (f"4 busy loops for {time.time() - start:.0f} s during the linked session, "
                     f"1-minute load {before:.1f} before, {peak:.1f} at peak")


def run_steps(cfg, steps, jobs):
    os.makedirs(cfg.work, exist_ok=True)
    notes_path = os.path.join(cfg.work, "notes.json")
    notes = json.load(open(notes_path)) if os.path.exists(notes_path) else {}
    needs = {"load": "a", "change": "a", "stockjoin": "a"}
    pending, running, failed = list(steps), {}, []
    paused = set()
    atexit.register(lambda: [p.kill() for p, _ in running.values() if p.poll() is None])
    while pending or running:
        for step in list(pending):
            dep = needs.get(step)
            if dep in pending or dep in running:
                continue
            # c gets the CPU burst; stock runs race host time, so nothing of ours runs beside them.
            solo_only = ("c", "stock", "stockjoin")
            alone = step in solo_only or any(s in running for s in solo_only)
            if running and (alone or len(running) >= jobs or load1() > 10):
                continue
            if mem_available_gb() < 2:
                continue
            env = dict(os.environ)
            env.pop("LINKCORE_HEAP_FILL", None)
            if step == "fill":
                env["LINKCORE_HEAP_FILL"] = "0xA5"
            cmd = ["nice", "-n", "19", "ionice", "-c3"] + cfg.command(step)
            print(f"[{time.strftime('%H:%M:%S')}] start {step} (load {load1():.1f})", flush=True)
            err = open(os.path.join(cfg.dir(step), "stderr.txt"), "w")
            running[step] = (subprocess.Popen(cmd, env=env, stderr=err), time.time())
            pending.remove(step)
            if step == "c":
                burst(cfg, running[step][0], cfg.c.get("burst_seconds", 90), notes)
        # At most one busy run while the machine is loaded: stop the newest, resume it later.
        if len(running) > 1:
            newest = running[list(running)[-1]][0]
            if load1() > 10 and newest not in paused:
                newest.send_signal(signal.SIGSTOP)
                paused.add(newest)
            elif load1() < 9.5 and newest in paused:
                newest.send_signal(signal.SIGCONT)
                paused.discard(newest)
        for proc, _ in running.values():
            if proc in paused and (len(running) == 1 or proc is not running[list(running)[-1]][0]):
                proc.send_signal(signal.SIGCONT)
                paused.discard(proc)
        for step, (proc, start) in list(running.items()):
            if proc.poll() is None:
                continue
            del running[step]
            notes[step] = {"exit": proc.returncode, "seconds": round(time.time() - start)}
            print(f"[{time.strftime('%H:%M:%S')}] done  {step}: exit {proc.returncode}, {notes[step]['seconds']} s", flush=True)
            if proc.returncode:
                failed.append(step)
        with open(notes_path, "w") as f:
            json.dump(notes, f, indent=1)
        time.sleep(1)
    return failed


# ---- reading results ------------------------------------------------------

def read_log(run):
    with open(os.path.join(run, "link.jsonl")) as f:
        header = json.loads(f.readline())
        return header, [json.loads(line) for line in f]


def read_tsv(run, console):
    with open(os.path.join(run, f"c{console}.tsv")) as f:
        return [line.rstrip("\n").split("\t") for line in f]


def read_stats(run):
    top, waits, calls = {}, {}, {}
    with open(os.path.join(run, "stats.txt")) as f:
        for line in f:
            t = line.split()
            if t[0] != "console":
                top[t[0]] = int(t[1])
            elif t[2] == "wait":
                waits[(int(t[1]), t[3])] = {k: float(v) for k, v in zip(t[4::2], t[5::2])}
            elif t[2] == "calls":
                calls[(int(t[1]), t[3])] = int(t[4])
    return top, waits, calls


def same_files(a, b):
    """Names of the outputs of run a that run b does not reproduce, and how many were compared."""
    names = ["link.jsonl", "stats.txt"]
    for c in (0, 1):
        names += [f"c{c}.tsv", f"c{c}.audio.raw", f"c{c}.end.state"]
        if os.path.exists(os.path.join(a, f"c{c}.end.sav")):
            names.append(f"c{c}.end.sav")
    shots = sorted(os.listdir(os.path.join(a, "shots")))
    names += ["shots/" + s for s in shots]
    differ = [n for n in names
              if not os.path.exists(os.path.join(b, n))
              or not filecmp.cmp(os.path.join(a, n), os.path.join(b, n), shallow=False)]
    if shots != sorted(os.listdir(os.path.join(b, "shots"))):
        differ.append("shot list")
    return differ, len(names)


def resumed_matches(full, part):
    """Does a run continued from a pair state give what the unbroken run gave?"""
    result = {}
    skipped = {}
    for c in (0, 1):
        rows = read_tsv(part, c)
        whole = read_tsv(full, c)
        first = int(rows[0][0])
        skipped[c] = sum(int(r[6]) for r in whole if int(r[0]) < first)
        result[f"c{c} frame hashes"] = rows == [r for r in whole if int(r[0]) >= first]
        with open(os.path.join(full, f"c{c}.audio.raw"), "rb") as f:
            f.seek(skipped[c] * 4)
            tail = f.read()
        with open(os.path.join(part, f"c{c}.audio.raw"), "rb") as f:
            result[f"c{c} audio"] = f.read() == tail
        for suffix in ("end.state", "end.sav"):
            name = f"c{c}.{suffix}"
            if os.path.exists(os.path.join(full, name)):
                result[name] = filecmp.cmp(os.path.join(full, name), os.path.join(part, name), shallow=False)
    header_full, log_full = read_log(full)
    header_part, log_part = read_log(part)
    result["log header"] = header_full == header_part
    result["log lines"] = bool(log_part) and log_part == [x for x in log_full if x["n"] >= log_part[0]["n"]]
    result["shots"] = all(filecmp.cmp(os.path.join(full, "shots", s), os.path.join(part, "shots", s), shallow=False)
                          for s in os.listdir(os.path.join(part, "shots")))
    return result, len(log_part)


def first_difference(a, b):
    """The first log line of run b that is not in run a, counting from b's first line."""
    _, log_a = read_log(a)
    _, log_b = read_log(b)
    if not log_b:
        return None
    start = next((i for i, x in enumerate(log_a) if x["n"] == log_b[0]["n"]), 0)
    for i, y in enumerate(log_b):
        x = log_a[start + i] if start + i < len(log_a) else None
        if x != y:
            return {"same_lines_before": i, "n": y["n"], "console": y["c"], "frames": y["f"],
                    "call": y["call"], "kind": y.get("kind")}
    return None


def joined_at(log):
    return next((i for i, x in enumerate(log) if x.get("kind") == "assoc-resp"), None)


def health(run):
    stats, _, _ = read_stats(run)
    _, log = read_log(run)
    at = joined_at(log)
    out = dict(stats)
    out["deauth or disassoc frames"] = sum(1 for x in log if x["call"] in SENDS and x.get("kind") in ("deauth", "disassoc"))
    out["joined at frame"] = None if at is None else log[at]["f"][log[at]["c"]]
    if at is None:
        return out
    after = log[at:]
    cmds = [x for x in after if x["call"] == "SendCmd"]
    collected = [x for x in after if x["call"] == "RecvReplies"]
    out["commands after joining"] = len(cmds)
    out["replies sent"] = sum(1 for x in after if x["call"] == "SendReply" and x["len"] > 0)
    out["empty replies sent"] = sum(1 for x in after if x["call"] == "SendReply" and x["len"] == 0)
    out["reply collections"] = len(collected)
    out["collections that got nothing"] = sum(1 for x in collected if x["ret"] == 0)
    out["last command at frame"] = cmds[-1]["f"][cmds[-1]["c"]] if cmds else None
    return out


def traffic(run):
    """Frames sent per emulated second, before and after joining."""
    _, log = read_log(run)
    at = joined_at(log)
    if at is None:
        return {}
    stats_frames = {c: read_tsv(run, c) for c in (0, 1)}
    end = max(int(stats_frames[c][-1][1]) for c in (0, 1))
    split = log[at]["t"][log[at]["c"]]
    spans = {"before joining": (0, split), "after joining": (split, end)}
    out = {}
    first = next((x for x in log if x["call"] == "Begin"), None)
    if first:
        spans["before joining"] = (first["t"][first["c"]], split)
    for name, (t0, t1) in spans.items():
        seconds = (t1 - t0) / CLOCK_HZ
        kinds = collections.defaultdict(lambda: [0, 0])
        for x in log:
            if x["call"] in SENDS and t0 <= x["t"][x["c"]] < t1:
                k = kinds[f"c{x['c']} {x['kind']}"]
                k[0] += 1
                k[1] += x["len"]
        out[name] = {"seconds": round(seconds, 1),
                     "kinds": {k: {"frames": n, "per_second": round(n / seconds, 2), "mean_bytes": round(b / n)}
                               for k, (n, b) in sorted(kinds.items())}}
    return out


def cycles(log):
    """Each console's own call sequence after joining, cut at every command, empty polls left out."""
    at = joined_at(log)
    out = {0: [], 1: []}
    current = {0: None, 1: None}
    if at is None:
        return out
    for x in log[at:]:
        call, kind, c = x["call"], x.get("kind"), x["c"]
        if kind in ("none", "beacon") or call in ("Begin", "End"):
            continue
        if kind == "cmd" and call in ("SendCmd", "RecvHostPacket", "RecvPacket"):
            if current[c] is not None:
                out[c].append(tuple(current[c]))
            current[c] = []
        if current[c] is not None:
            what = f"ret={x['ret']}" if call == "RecvReplies" else f"{kind} {x.get('len')}"
            current[c].append(f"{call} {what}")
    return out


def compare_cycles(a, stock):
    _, log_a = read_log(a)
    _, log_s = read_log(stock)
    ca, cs = cycles(log_a), cycles(log_s)
    out = {}
    for c in (0, 1):
        shape_a = collections.Counter(" | ".join(cyc) for cyc in ca[c])
        shape_s = collections.Counter(" | ".join(cyc) for cyc in cs[c])
        top_a = shape_a.most_common(1)[0] if shape_a else ("", 0)
        top_s = shape_s.most_common(1)[0] if shape_s else ("", 0)
        out[f"console {c}"] = {
            "min-clock cycles": len(ca[c]), "stock cycles": len(cs[c]),
            "min-clock usual cycle": top_a[0], "min-clock share": round(top_a[1] / max(1, len(ca[c])), 3),
            "stock usual cycle": top_s[0], "stock share": round(top_s[1] / max(1, len(cs[c])), 3),
            "usual cycle equal": top_a[0] == top_s[0],
            "cycle kinds only in min-clock": (shape_a - collections.Counter(dict.fromkeys(shape_s, 10**9))).most_common(4),
            "cycle kinds only in stock": (shape_s - collections.Counter(dict.fromkeys(shape_a, 10**9))).most_common(4)}
    return out


def compare_exact(a, stock):
    """Per console, how many non-empty calls after the start agree byte for byte."""
    _, log_a = read_log(a)
    _, log_s = read_log(stock)
    if not log_s:
        return {"error": "the stock run logged nothing"}
    out = {}
    start = log_s[0]["n"]
    for c in (0, 1):
        def key(x):
            return (x["call"], x.get("kind"), x.get("len"), x.get("h"), x.get("ret"))
        keep = lambda log: [x for x in log if x["c"] == c and x.get("kind") != "none"]
        stock_calls = keep(log_s)
        ours = keep([x for x in log_a if x["n"] >= start])
        same = 0
        while same < min(len(stock_calls), len(ours)) and key(stock_calls[same]) == key(ours[same]):
            same += 1
        entry = {"stock calls": len(stock_calls), "identical from the start": same}
        if same < min(len(stock_calls), len(ours)):
            x, y = ours[same], stock_calls[same]
            entry["first difference"] = {
                "min-clock": f"frame {x['f'][c]} {x['call']} {x.get('kind')} len {x.get('len')} ret {x.get('ret')}",
                "stock": f"{y['call']} {y.get('kind')} len {y.get('len')} ret {y.get('ret')}"}
        out[f"console {c}"] = entry
    return out


def percentile(values, p):
    values = sorted(values)
    return values[int(p * (len(values) - 1))] if values else 0


def instructions(run, phases, consoles):
    out = {}
    for c in consoles:
        rows = read_tsv(run, c)
        for name, (first, last) in phases.items():
            part = [r for r in rows if first <= int(r[0]) <= last]
            if not part:
                continue
            arm9 = [int(r[-2]) for r in part]
            arm7 = [int(r[-1]) for r in part]
            out[f"c{c} {name}"] = {"frames": len(part),
                                   "arm9 mean": round(sum(arm9) / len(arm9)), "arm9 p50": percentile(arm9, 0.5),
                                   "arm9 p99": percentile(arm9, 0.99),
                                   "arm7 mean": round(sum(arm7) / len(arm7)), "arm7 p50": percentile(arm7, 0.5),
                                   "arm7 p99": percentile(arm7, 0.99)}
    return out


# ---- the report -----------------------------------------------------------

def report(cfg):
    ran = lambda step: os.path.exists(os.path.join(cfg.dir(step), "stats.txt"))
    notes_path = os.path.join(cfg.work, "notes.json")
    notes = json.load(open(notes_path)) if os.path.exists(notes_path) else {}
    out, checks = {"notes": notes}, {}
    if not ran("a"):
        sys.exit("run step a first")
    a = cfg.dir("a")

    for step in ("a", "b", "c", "fill", "swap", "load", "change", "stock", "stockjoin"):
        if ran(step):
            out.setdefault("health", {})[step] = health(cfg.dir(step))
    for step in ("a", "b", "c", "fill", "swap", "load", "change"):
        if step in out["health"]:
            h = out["health"][step]
            checks[f"{step}: no timeouts, deadlocks, replay mismatches or disconnect frames"] = not any(
                h.get(k) for k in ("host_timeouts", "reply_timeouts", "deadlocks", "replay_mismatches",
                                   "deauth or disassoc frames"))
    for step in ("b", "c"):
        if ran(step):
            differ, count = same_files(a, cfg.dir(step))
            out[f"a against {step}"] = {"files compared": count, "different": differ}
            checks[f"{step} is byte-identical to a ({count} files)"] = not differ
    if ran("fill"):
        differ, count = same_files(a, cfg.dir("fill"))
        states = {}
        for c in (0, 1):
            with open(os.path.join(a, f"c{c}.end.state"), "rb") as x, \
                 open(os.path.join(cfg.dir("fill"), f"c{c}.end.state"), "rb") as y:
                states[f"c{c}"] = sum(i != j for i, j in zip(x.read(), y.read()))
        out["a against fill"] = {"files compared": count, "different": differ, "end state bytes different": states}
        checks["another heap fill changes only bytes inside the end states"] = all(
            d.endswith(".end.state") for d in differ)
    if ran("c"):
        checks["c had the CPU burst"] = str(notes.get("burst", "")).startswith("4 busy")
    if ran("load"):
        result, lines = resumed_matches(a, cfg.dir("load"))
        out["load"] = {"log lines after the load": lines, "equal": result}
        checks["load continues as the unbroken run"] = all(result.values())
    if ran("change"):
        diff = first_difference(a, cfg.dir("change"))
        out["change"] = {"added press": cfg.c["change"], "first difference": diff}
        frame = int(cfg.c["change"].split()[0])
        checks["one added press changes the log, and only from that point"] = bool(
            diff and max(diff["frames"]) >= frame)
    if ran("swap"):
        diff = first_difference(a, cfg.dir("swap"))
        _, log = read_log(cfg.dir("swap"))
        hosts = sorted({x["c"] for x in log if x["call"] == "SendCmd"})
        _, log_a = read_log(a)
        out["swap"] = {"host in a": sorted({x["c"] for x in log_a if x["call"] == "SendCmd"}), "host in swap": hosts,
                       "first difference from a": diff}
        checks["swapping roles swaps the host and changes the log"] = bool(diff) and hosts == [1]
    if ran("stock"):
        out["stock"] = {"cycle": compare_cycles(a, cfg.dir("stock"))}
        checks["stock usual cycle after joining equals min-clock's"] = all(
            v["usual cycle equal"] for v in out["stock"]["cycle"].values())
    if ran("stockjoin"):
        exact = compare_exact(a, cfg.dir("stockjoin"))
        out["stockjoin"] = {"exact": exact}
        if not out["health"]["stockjoin"].get("host_timeouts"):
            checks["stock with no timeout fired matches byte for byte from the pair state"] = all(
                v.get("stock calls") == v.get("identical from the start") for v in exact.values())

    out["traffic"] = traffic(a)
    _, waits, calls = read_stats(a)
    frames = {c: len(read_tsv(a, c)) for c in (0, 1)}
    out["waits"] = {f"c{c} {reason}": dict(w, per_frame=round(w["count"] / frames[c], 3))
                    for (c, reason), w in waits.items() if w["count"]}

    phases = {k: tuple(v) for k, v in cfg.c.get("phases", {"all": [1, 10**9]}).items()}
    if ran("count"):
        out["instructions per frame, linked"] = instructions(cfg.dir("count"), phases, (0, 1))
        same = all([r[:8] for r in read_tsv(cfg.dir("count"), c)] == [r[:8] for r in read_tsv(a, c)] for c in (0, 1))
        checks["counting build (separately built core) reproduces a's frame hashes"] = same
    if ran("solo"):
        out["instructions per frame, single console"] = instructions(cfg.dir("solo"), {"all": (1, 10**9)}, (0,))

    out["checks"] = checks
    os.makedirs(cfg.results, exist_ok=True)
    with open(os.path.join(cfg.results, "report.json"), "w") as f:
        json.dump(out, f, indent=1, ensure_ascii=False)
    lines = [("pass " if ok else "FAIL ") + name for name, ok in checks.items()]
    missing = [s for s in STEPS if not ran(s)]
    if missing:
        lines.append("not run: " + " ".join(missing))
    with open(os.path.join(cfg.results, "checks.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print("details:", os.path.join(cfg.results, "report.json"))
    return all(checks.values())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("config")
    ap.add_argument("--steps", help="comma-separated, default: all the config provides")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--report-only", action="store_true")
    args = ap.parse_args()
    cfg = Config(args.config)
    failed = []
    if not args.report_only:
        steps = args.steps.split(",") if args.steps else [s for s in STEPS if s != "solo" or "solo" in cfg.c]
        unknown = [s for s in steps if s not in STEPS]
        if unknown:
            sys.exit(f"unknown steps: {unknown}")
        failed = run_steps(cfg, steps, args.jobs)
    ok = report(cfg)
    if failed:
        print("steps that exited with an error:", " ".join(failed))
    sys.exit(0 if ok and not failed else 1)


if __name__ == "__main__":
    main()
