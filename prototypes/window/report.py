"""Summarise the driver's JSON files: report.py OUT-DIR sw|gpu quick|full."""
import json, os, statistics, sys

out, suffix, kind = sys.argv[1], sys.argv[2], sys.argv[3]


def load(what, label=None):
    """The rows of one of this run's files, if it was written."""
    path = os.path.join(out, f"{what}-{label or kind}-{suffix}.json")
    return json.load(open(path)) if os.path.exists(path) else []


def by_variant(rows):
    groups = {}
    for r in rows:
        key = (r["variant"], " ".join(r.get("extra", [])))
        groups.setdefault(key, []).append(r)
    return groups.items()


def span(values, digits=1):
    """Median of the rounds, with their lowest and highest."""
    m = statistics.median(values)
    if len(values) == 1:
        return f"{m:.{digits}f}"
    return f"{m:.{digits}f} [{min(values):.{digits}f}-{max(values):.{digits}f}]"


print(f"\n== {suffix}: CPU and memory of the client (median of rounds [low-high])")
for (variant, _), rows in by_variant(load("cpumem")):
    print(f"{variant:13} renderer {rows[0]['renderer']}, {len(rows)} round(s), {len(rows[0]['libs'])} libraries, "
          f"{rows[0]['threads']} threads")
    for label, pick, digits in [
        ("CPU ms/frame", lambda r: r["cpu_us_per_frame"] / 1e3, 2),
        ("k instr/frame", lambda r: r["instructions_per_frame"] / 1e3, 1),
        ("idle CPU ms/s", lambda r: r["idle_cpu_ms_per_s"], 3),
        ("idle k instr/s", lambda r: r["idle_instructions_per_s"] / 1e3, 1),
        ("PSS MB moving", lambda r: r["moving_kb"]["pss"] / 1024, 1),
        ("private MB moving", lambda r: r["moving_kb"]["private"] / 1024, 1),
        ("PSS MB still", lambda r: r["still_kb"]["pss"] / 1024, 1),
        ("private MB still", lambda r: r["still_kb"]["private"] / 1024, 1),
    ]:
        print(f"    {label:18} {span([pick(r) for r in rows], digits)}")

print(f"\n== {suffix}: key press to ..., ms (per round: p50 / p90 / p99 / max)")
for (variant, extra), rows in by_variant(load("latency") + (load("latency", "meter-sleep") if kind == "quick" else [])):
    print(f"{variant} {extra} ({sum(r['received'] for r in rows)} of {sum(r['sent'] for r in rows)} keys received)")
    for label, name in [("client", "key_to_client_ms"), ("commit", "key_to_commit_ms"), ("presented", "key_to_presented_ms")]:
        cells = [" / ".join(f"{r[name][q]:.1f}" for q in ("p50", "p90", "p99", "max")) for r in rows if r[name]]
        print(f"    {label:10} " + "   |   ".join(cells))

print(f"\n== {suffix}: pacing (per round)")
for (variant, extra), rows in by_variant(load("pacing") + (load("pacing", "meter-skip") if kind == "quick" else [])):
    print(f"{variant} {extra}")
    for r in rows:
        print(f"    {r['seconds']:.1f} s: produced {r['produced']} ({r['source_fps']:.2f}/s), presented {r['presented']}, "
              f"dropped {r['dropped']} (not committed {r['not_committed']}, discarded {r['discarded_by_compositor']}), "
              f"repeated refreshes {r['repeated']}, refresh {r['refresh_ms']:.2f} ms, "
              f"gap p99 {r['gap_ms']['p99']:.1f} max {r['gap_ms']['max']:.1f} ms, load {r['load1']}")

if kind == "quick":
    print(f"\n== {suffix}: probes (audio into a null sink, a virtual gamepad)")
    for line in open(os.path.join(out, "probe.log")):
        print("    " + line.rstrip())

path = os.path.join(out, f"check-{suffix}.json")
if os.path.exists(path):
    c = json.load(open(path))
    wrong, total = c["scaling_wrong_pixels_of"]
    step = c["pause_step"]
    print(f"\n== {suffix}: check: {wrong}/{total} checkerboard pixels wrong; key changes picture "
          f"{c['key_changes_picture'][2]}; click changes picture {c['click_changes_picture'][2]}; "
          f"paused {step['paused_at']} -> {step['half_second_later']}, 3 steps -> {step['after_3_steps']}; "
          f"reattached client saw {c['third_attach']['frames']} frames; "
          f"two windows found {len(c['two_windows_pictures_found'])}; exits {c['quit']} {c['two_windows_quit']}")
