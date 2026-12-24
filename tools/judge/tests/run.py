#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of the judge against fake emulator programs (fake.py).

    tests/run.py JUDGE_BINARY [NAME_FILTER]

Most cases are ways a comparer could wrongly say "match". Needs Python 3.
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FAKE = os.path.join(HERE, "fake.py")
OK, DIFF, USAGE, FAIL = 0, 1, 2, 3


def side(name, faults):
    out = []
    for f in faults:
        out += ["--%s-arg" % name, "--fake", "--%s-arg" % name, f]
    return out


def judge(binary, verb, a=(), b=(), extra=(), frames=6, self_match=True, work=None, states=()):
    args = [binary, verb, "--a", FAKE, "--b", FAKE, "--rom", "rom", "--frames", str(frames),
            "--stall-s", "3", "--timeout-s", "20"]
    args += side("a", a) + side("b", b) + list(extra)
    if self_match and list(a) == list(b):
        args.append("--self-match")
    if work:
        args += ["--work", work]
    args += list(states)
    done = subprocess.run(args, capture_output=True, text=True, timeout=120)
    report = None
    if done.stdout.strip():
        report = json.loads(done.stdout)
    return done.returncode, report, done.stderr


CASES = []


def case(fn):
    CASES.append(fn)
    return fn


def expect(result, code, what=None, **fields):
    got, report, err = result
    assert got == code, "exit %d, wanted %d\n%s\n%s" % (got, code, err, json.dumps(report, indent=1)[:2000])
    for key, value in fields.items():
        assert report[key] == value, "%s is %r, wanted %r" % (key, report[key], value)
    if what:
        text = json.dumps(report) + err
        assert what in text, "%r not in %s" % (what, text[:2000])
    return report


# ---- compare ---------------------------------------------------------------

@case
def match_all_frames(j):
    r = expect(judge(j, "compare"), OK, verdict="match", frames_matched=6, frames_requested=6)
    assert r["groups_not_compared"] == []
    assert len(r["programs"]) == 2 and len(r["programs"][0]["sha256"]) == 64


@case
def same_program_needs_asking_for(j):
    expect_code = judge(j, "compare", self_match=False)
    assert expect_code[0] == USAGE and "same program" in expect_code[2], expect_code


@case
def a_copy_of_the_program_is_the_same_program(j):
    with tempfile.TemporaryDirectory() as tmp:
        copy = os.path.join(tmp, "copy")
        with open(FAKE, "rb") as src, open(copy, "wb") as dst:
            dst.write(src.read())
        os.chmod(copy, 0o755)
        done = subprocess.run([j, "compare", "--a", FAKE, "--b", copy, "--rom", "rom"], capture_output=True, text=True)
        assert done.returncode == USAGE, done


@case
def zero_frames_is_refused(j):
    done = subprocess.run([j, "compare", "--a", FAKE, "--b", FAKE, "--rom", "r", "--frames", "0"], capture_output=True, text=True)
    assert done.returncode == USAGE, done


@case
def unknown_group_is_refused(j):
    done = subprocess.run([j, "compare", "--a", FAKE, "--b", FAKE, "--rom", "r", "--self-match", "--columns", "cpu,nope"],
                          capture_output=True, text=True)
    assert done.returncode == USAGE and "nope" in done.stderr, done


@case
def difference_names_frame_and_column(j):
    r = expect(judge(j, "compare", b=["diff=3"]), DIFF, verdict="difference", frames_matched=3)
    assert r["first_difference"]["frame"] == 3
    assert [c["name"] for c in r["first_difference"]["columns"]] == ["mainram"]


@case
def no_output_at_all(j):
    expect(judge(j, "compare", a=["silent"], b=["silent"]), FAIL, "early_exit", verdict="failure", frames_matched=0)


@case
def header_only_on_both(j):
    expect(judge(j, "compare", a=["header_only"], b=["header_only"]), FAIL, "early_exit", frames_matched=0)


@case
def one_side_ends_early(j):
    expect(judge(j, "compare", b=["early=4"]), FAIL, "early_exit", frames_matched=4)


@case
def both_end_early_the_same_way(j):
    expect(judge(j, "compare", a=["early=4"], b=["early=4"]), FAIL, "early_exit", frames_matched=4)


@case
def both_crash_the_same_way(j):
    expect(judge(j, "compare", a=["crash=2"], b=["crash=2"]), FAIL, "early_exit", frames_matched=2)


@case
def both_exit_nonzero_after_all_frames(j):
    expect(judge(j, "compare", a=["exit=7"], b=["exit=7"]), FAIL, "exit_status")


@case
def column_missing_on_both(j):
    expect(judge(j, "compare", a=["drop_col=vram"], b=["drop_col=vram"]), FAIL, "missing columns [vram]")


@case
def extra_column_on_both(j):
    expect(judge(j, "compare", a=["extra_col"], b=["extra_col"]), FAIL, "unknown columns [surprise]")


@case
def repeated_column_on_both(j):
    expect(judge(j, "compare", a=["dup_col"], b=["dup_col"]), FAIL, "protocol")


@case
def dash_on_both(j):
    expect(judge(j, "compare", a=["dash=fb_top"], b=["dash=fb_top"]), FAIL, "no value for column fb_top")


@case
def blank_on_both(j):
    expect(judge(j, "compare", a=["blank=oam"], b=["blank=oam"]), FAIL, "no value for column oam")


@case
def word_instead_of_hash_on_both(j):
    expect(judge(j, "compare", a=["badhex=io"], b=["badhex=io"]), FAIL, "is not a hash value")


@case
def hash_of_nothing_on_both(j):
    expect(judge(j, "compare", a=["emptyhash=mainram"], b=["emptyhash=mainram"]), FAIL, "hash of no data")


@case
def count_zero_in_every_frame(j):
    expect(judge(j, "compare", a=["zero_n=events"], b=["zero_n=events"]), FAIL, "events_n is 0 in every frame")


@case
def different_non_ascii_bytes_do_not_match(j):
    expect(judge(j, "compare", a=["nonascii=oam", "byte=200"], b=["nonascii=oam", "byte=201"]), FAIL, "not ASCII")


@case
def output_ends_inside_a_line(j):
    expect(judge(j, "compare", a=["partial"], b=["partial"]), FAIL, "inside a line", frames_matched=5)


@case
def record_after_the_last_frame(j):
    expect(judge(j, "compare", a=["extra"], b=["extra"]), FAIL, "after the last frame")


@case
def stalled_side(j):
    expect(judge(j, "compare", b=["stall=2"]), FAIL, "stall", frames_matched=2)


@case
def stalled_after_the_last_frame(j):
    expect(judge(j, "compare", b=["stall_end"]), FAIL, "stall")


@case
def wrong_magic(j):
    expect(judge(j, "compare", a=["magic=# refcore-run v1"], b=["magic=# refcore-run v1"]), FAIL, "protocol")


@case
def firmware_differs(j):
    expect(judge(j, "compare", b=["fw=" + "cd" * 32]), FAIL, "setup_mismatch")


@case
def start_state_differs(j):
    expect(judge(j, "compare", b=["startline=div=1"]), FAIL, "setup_mismatch")


@case
def lots_of_stderr_does_not_deadlock(j):
    expect(judge(j, "compare", a=["stderr=3000000"], b=["stderr=3000000"]), OK, verdict="match")


@case
def missing_program(j):
    done = subprocess.run([j, "compare", "--a", "/nonexistent/prog", "--b", FAKE, "--rom", "r"], capture_output=True, text=True)
    assert done.returncode == FAIL and "spawn" in done.stdout, done


# ---- bisect ----------------------------------------------------------------

def bisect(j, a=(), b=(), frames=6, extra=(), stale=False):
    with tempfile.TemporaryDirectory() as tmp:
        work = os.path.join(tmp, "work")
        if stale:
            # A good earlier run leaves dumps and logs behind.
            judge(j, "bisect", b=["insn=3:9:5:2"], frames=frames, work=work)
        return judge(j, "bisect", a=a, b=b, frames=frames, work=work, extra=extra)


@case
def bisect_no_difference(j):
    expect(bisect(j), OK, verdict="no_difference")


@case
def bisect_names_the_instruction(j):
    # The result of ARM9 instruction #65 (frame 3, the sixth) has R2 wrong.
    r = expect(bisect(j, b=["insn=3:9:5:2"]), DIFF, verdict="instruction", frame=3)
    assert r["instruction"]["cpu"] == 9 and r["instruction"]["index"] == 65, r["instruction"]["index"]
    assert [c["name"] for c in r["instruction"]["changed"]] == ["r2"]


@case
def bisect_names_the_arm7_instruction(j):
    r = expect(bisect(j, b=["insn=3:7:4:2"]), DIFF, verdict="instruction", frame=3)
    assert r["instruction"]["cpu"] == 7 and r["instruction"]["index"] == 34, r["instruction"]["index"]


@case
def bisect_ranks_by_when_a_difference_shows(j):
    # ARM7 instruction #31 starts first and then waits; ARM9 instruction #68 starts
    # later, takes a cycle more, and shows it long before the ARM7 wakes a cycle late.
    both = ["halt7=3:1"]
    r = expect(bisect(j, a=both, b=both + ["slow=3:9:8", "wake7=3"]), DIFF, verdict="instruction", frame=3)
    assert r["instruction"]["cpu"] == 9 and r["instruction"]["index"] == 68, (r["instruction"]["cpu"], r["instruction"]["index"])
    assert r["other_cpu_instruction"]["index"] == 31, r["other_cpu_instruction"]["index"]


@case
def bisect_names_an_event_during_a_wait(j):
    both = ["halt7=3:1"]
    expect(bisect(j, a=both, b=both + ["halt_event=3", "wake7=3"]), DIFF, verdict="event", frame=3)


@case
def bisect_looks_back_a_frame(j):
    # The last ARM9 instruction of frame 3 is wrong; only frame 4's records show it,
    # but memory already differs after frame 3.
    r = expect(bisect(j, b=["insn=3:9:19:2"], extra=["--columns", "cpu,insns"]), DIFF, verdict="instruction", frame=4)
    assert r["traced_frame"] == 3 and r["instruction"]["index"] == 79, (r["traced_frame"], r["instruction"])


@case
def bisect_memory_with_its_dma(j):
    r = expect(bisect(j, b=["mem=2"], extra=["--columns", "cpu,mainram"]), DIFF, frame=2)
    assert r["memory"][0]["area"] == "mainram" and "DMA0" in r["memory"][0]["last_dma"], r["memory"]


@case
def bisect_pixel(j):
    r = expect(bisect(j, b=["pixel=2"]), DIFF, verdict="pixel", frame=2, cpu_and_memory_match=True)
    assert (r["pixel"]["x"], r["pixel"]["y"], r["pixel"]["screen"]) == (37, 100, "top")


@case
def bisect_sample(j):
    r = expect(bisect(j, b=["sample=2"]), DIFF, verdict="sample", frame=2)
    assert r["sample"]["index"] == 2 and r["sample"]["channel"] == "right", r["sample"]


@case
def bisect_does_not_claim_memory_it_did_not_compare(j):
    r = expect(bisect(j, b=["pixel=2"], extra=["--columns", "fb"]), DIFF, cpu_and_memory_match=False)
    assert "not every CPU and memory group" in r["summary"], r["summary"]


@case
def bisect_trace_cut_inside_a_record(j):
    expect(bisect(j, b=["insn=3:9:5:2", "trace_cut=50"]), FAIL, "inside a record")


@case
def bisect_trace_short_at_a_record_boundary(j):
    expect(bisect(j, a=["trace_short=4"], b=["insn=3:9:5:2", "trace_short=4"]), FAIL, "trace_mismatch")


@case
def bisect_trace_empty(j):
    expect(bisect(j, a=["trace_empty"], b=["insn=3:9:5:2", "trace_empty"]), FAIL, "no instructions")


@case
def bisect_trace_of_another_execution(j):
    expect(bisect(j, b=["insn=3:9:5:2", "trace_other"]), FAIL, "does not hash to its run record")


@case
def bisect_event_log_missing_with_an_old_one_left(j):
    expect(bisect(j, b=["insn=3:9:5:2", "noevents"], stale=True), FAIL, "no event log")


@case
def bisect_event_log_short(j):
    expect(bisect(j, b=["insn=3:9:5:2", "events_short"]), FAIL, "trace_mismatch")


@case
def bisect_dump_missing_with_an_old_one_left(j):
    expect(bisect(j, b=["insn=3:9:5:2", "nodump=oam.bin"], stale=True), FAIL, "did not write oam.bin")


@case
def bisect_dump_that_is_not_the_run(j):
    expect(bisect(j, b=["insn=3:9:5:2", "dump_other=palette.bin"]), FAIL, "does not reproduce run")


# ---- suite -----------------------------------------------------------------

@case
def suite_all_match(j):
    expect(judge(j, "suite", states=["s1", "s2", "s3"], extra=["--jobs", "2"]), OK, verdict="match", matched=3, states=3)


@case
def suite_mixes_difference_crash_and_stall(j):
    r = expect(judge(j, "suite", b=["diff=3@s2", "crash=2@s3", "stall=1@s4"], states=["s1", "s2", "s3", "s4", "s5"],
                     extra=["--jobs", "3"]), FAIL, verdict="failure", matched=2, differed=1, failed=2)
    assert [row["state"] for row in r["rows"]] == ["s1", "s2", "s3", "s4", "s5"]
    assert [row["verdict"] for row in r["rows"]] == ["match", "difference", "failure", "failure", "match"]


@case
def suite_difference_exit_status(j):
    expect(judge(j, "suite", b=["diff=3@s2"], states=["s1", "s2"]), DIFF, verdict="difference")


@case
def suite_needs_states(j):
    done = subprocess.run([j, "suite", "--a", FAKE, "--b", FAKE, "--rom", "r", "--self-match"], capture_output=True, text=True)
    assert done.returncode == USAGE, done


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binary = os.path.abspath(sys.argv[1])
    wanted = sys.argv[2] if len(sys.argv) > 2 else ""
    failed = 0
    chosen = [c for c in CASES if wanted in c.__name__]
    for fn in chosen:
        try:
            fn(binary)
        except Exception as error:  # noqa: BLE001, every failure is reported
            failed += 1
            print("FAIL %s: %s" % (fn.__name__, error))
        else:
            print("ok   %s" % fn.__name__)
    print("%d of %d passed" % (len(chosen) - failed, len(chosen)))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
