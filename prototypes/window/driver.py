"""Measure the window client inside sandbox.sh + session.sh.

    driver.py BIN-DIR OUT-DIR check|latency|cpumem|pacing [options]

It injects keys and clicks through mutter's RemoteDesktop and reads the client's
CPU time, user-space instructions and memory from outside. Latency and pacing use
the client's Wayland presentation feedback; `check` also looks at the composited
pictures through ScreenCast (which, on a 60 Hz monitor, hands over only some of
them, so it is no frame counter).
"""
import argparse, ctypes, json, os, random, struct, subprocess, sys, threading, time, zlib

if os.environ.get("WINDOW_SANDBOX") != "1" or os.environ.get("WAYLAND_DISPLAY") != "proto-wl":
    sys.exit("driver.py: run me through sandbox.sh and session.sh")

import gi
gi.require_version("Gst", "1.0")
from gi.repository import Gio, GLib, Gst

KEY_ESC, KEY_A, KEY_DOT, KEY_SPACE, BTN_LEFT = 1, 30, 52, 57, 0x110
SCALE = 2
now = time.monotonic_ns  # CLOCK_MONOTONIC, the same clock the client logs

# Each variant: client arguments and extra environment.
VARIANTS = {
    "sdl-default": ([], {}),
    # No title bar, so SDL does not load libdecor and GTK.
    "sdl-nodecor": ([], {"SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR": "0"}),
    "sdl-software": ([], {"SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR": "0", "SDL_RENDER_DRIVER": "software"}),
    "sdl-vulkan": ([], {"SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR": "0", "SDL_RENDER_DRIVER": "vulkan"}),
    "no-window": (["--no-window"], {}),
}


class Desktop:
    """The private compositor's input injection and screen capture."""
    RD, SC = "org.gnome.Mutter.RemoteDesktop", "org.gnome.Mutter.ScreenCast"

    def __init__(self, capture):
        Gst.init(None)
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION)
        for attempt in range(100):
            try:
                self.rd, = self.call(self.RD, "/org/gnome/Mutter/RemoteDesktop", self.RD, "CreateSession")
                break
            except GLib.Error:
                if attempt == 99:
                    raise
                time.sleep(0.1)
        self.frames, self.origin, self.last_full, self.pipeline = [], None, None, None
        self.full_wanted = threading.Event()
        node = []
        if capture:
            sid = self.call(self.RD, self.rd, "org.freedesktop.DBus.Properties", "Get", "(ss)",
                            self.RD + ".Session", "SessionId")[0]
            sc, = self.call(self.SC, "/org/gnome/Mutter/ScreenCast", self.SC, "CreateSession", "(a{sv})",
                            {"remote-desktop-session-id": GLib.Variant("s", sid)})
            stream, = self.call(self.SC, sc, self.SC + ".Session", "RecordMonitor", "(sa{sv})", "Meta-0", {})
            loop = GLib.MainLoop()
            self.bus.signal_subscribe(self.SC, self.SC + ".Stream", "PipeWireStreamAdded", stream, None, 0,
                                      lambda *a: (node.append(a[5].unpack()[0]), loop.quit()))
        self.call(self.RD, self.rd, self.RD + ".Session", "Start")
        # A headless seat has no pointer or keyboard until one is used, and SDL 3.4.0
        # crashes in SDL_Init on a seat without a pointer. Create both first.
        self.move_to(630, 790)
        self.key(KEY_DOT)
        if capture:
            GLib.timeout_add(5000, loop.quit)
            loop.run()
            self.pipeline = Gst.parse_launch(
                f"pipewiresrc path={node[0]} ! video/x-raw,format=BGRx ! appsink name=s sync=false max-buffers=600")
            self.sink = self.pipeline.get_by_name("s")
            self.pipeline.set_state(Gst.State.PLAYING)
            self.running = True
            self.thread = threading.Thread(target=self._watch, daemon=True)
            self.thread.start()

    def call(self, dest, path, iface, method, sig=None, *args):
        value = GLib.Variant(sig, args) if sig else None
        return self.bus.call_sync(dest, path, iface, method, value, None, 0, 5000, None).unpack()

    def session(self, method, sig, *args):
        self.call(self.RD, self.rd, self.RD + ".Session", method, sig, *args)

    def key(self, code, hold=0.02):
        """Press and release; return the time just before the press was sent."""
        t = now()
        self.session("NotifyKeyboardKeycode", "(ub)", code, True)
        time.sleep(hold)
        self.session("NotifyKeyboardKeycode", "(ub)", code, False)
        return t

    def move_to(self, x, y):
        self.session("NotifyPointerMotionRelative", "(dd)", -5000.0, -5000.0)
        self.session("NotifyPointerMotionRelative", "(dd)", float(x), float(y))

    def click(self):
        t = now()
        self.session("NotifyPointerButton", "(ib)", BTN_LEFT, True)
        time.sleep(0.02)
        self.session("NotifyPointerButton", "(ib)", BTN_LEFT, False)
        return t

    def _find(self, data, width):
        """Locate the picture: 16 magenta then 16 green pixels (8 each at 2x)."""
        magenta, green = b"\xff\x00\xff", b"\x00\xff\x00"
        at, found = 0, []
        while True:
            at = data.find(magenta, at)
            if at < 0:
                return found
            x, y = at % (width * 4) // 4, at // (width * 4)
            run = [data[at + i * 4: at + i * 4 + 3] for i in range(16 * SCALE)]
            if run == [magenta] * (8 * SCALE) + [green] * (8 * SCALE):
                if not any(abs(x - fx) < 8 and abs(y - fy) < 4 * SCALE for fx, fy in found):
                    found.append((x, y))
            at += 4

    def _watch(self):
        while self.running:
            sample = self.sink.emit("try-pull-sample", 100 * Gst.MSECOND)
            if sample is None:
                continue
            t = now()
            buf = sample.get_buffer()
            caps = sample.get_caps().get_structure(0)
            width, height = caps.get_value("width"), caps.get_value("height")
            if self.full_wanted.is_set():
                self.last_full = (buf.extract_dup(0, buf.get_size()), width, height)
                self.full_wanted.clear()
            if self.origin is None:
                found = self._find(buf.extract_dup(0, buf.get_size()), width)
                if not found:
                    continue
                self.origin, self.width = found[0], width
            x0, y0 = self.origin
            row = buf.extract_dup((y0 + 2 * SCALE) * width * 4 + x0 * 4, 160 * SCALE * 4)
            if row[0:3] != b"\xff\x00\xff":
                continue
            word = lambda x: sum((row[(x + b * 4 + 2) * SCALE * 4] > 127) << b for b in range(16))
            self.frames.append((t, word(16), word(96)))

    def wait_for_picture(self):
        """Until the client's picture is on screen; the first run in a new work folder is slow."""
        end = time.monotonic() + 20
        while self.origin is None:
            if time.monotonic() > end:
                raise RuntimeError("the client's picture never appeared")
            time.sleep(0.02)

    def screenshot(self):
        """The next composited frame (something must be changing on screen)."""
        self.full_wanted.set()
        end = time.monotonic() + 15  # software compositing on a busy machine is slow to start
        while self.full_wanted.is_set():
            if time.monotonic() > end:
                raise RuntimeError("no composited frame")
            time.sleep(0.02)
        return self.last_full

    def close(self):
        if self.pipeline:
            self.running = False
            self.thread.join()
            self.pipeline.set_state(Gst.State.NULL)
        self.call(self.RD, self.rd, self.RD + ".Session", "Stop")


def write_png(path, frame, box=None):
    data, width, height = frame
    x0, y0, w, h = box or (0, 0, width, height)
    rows = bytearray()
    for y in range(y0, y0 + h):
        line = data[(y * width + x0) * 4: (y * width + x0 + w) * 4]
        rgb = bytearray(w * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        rows += b"\0" + rgb
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b""))


def wait_for_room(limit=10.0):
    """Start nothing while the machine is busy or short of memory."""
    for _ in range(120):
        load = float(open("/proc/loadavg").read().split()[0])
        available = int(next(l for l in open("/proc/meminfo") if l.startswith("MemAvailable")).split()[1])
        if load <= limit and available > 2_000_000:
            return
        print(f"waiting: load {load}, {available // 1024} MB available", flush=True)
        time.sleep(5)


class Run:
    """A producer and one client."""
    count = 0

    def __init__(self, bin_dir, out, variant="sdl-default", extra=(), attach_to=None):
        Run.count += 1
        args, env = VARIANTS[variant]
        self.log = os.path.join(out, f"client-{os.getpid()}-{Run.count}.log")
        self.err = self.log[:-4] + ".err"
        if attach_to is None:
            self.sock, self.shm = f"/tmp/window-{os.getpid()}-{Run.count}.sock", f"/window-{os.getpid()}-{Run.count}"
            self.producer = subprocess.Popen([os.path.join(bin_dir, "producer"), self.sock, self.shm])
            self.owns = True
        else:
            self.sock, self.shm, self.producer = attach_to.sock, attach_to.shm, attach_to.producer
            self.owns = False
        with open(self.err, "wb") as err:
            self.client = subprocess.Popen(
                [os.path.join(bin_dir, "client"), self.sock, self.shm, self.log, *args, *extra],
                env={**os.environ, **env}, stderr=err)

    def alive(self):
        if self.client.poll() is not None:
            raise RuntimeError(f"client exited {self.client.returncode}: {open(self.err).read()}")

    def events(self):
        out = {}
        for line in open(self.log):
            kind, rest = line.split(" ", 1)
            if kind == "N":
                out["renderer"] = rest.split()[1]
                continue
            out.setdefault(kind, []).append(tuple(int(v) for v in rest.split()))
        return out

    def finish(self, desktop=None, keep_producer=False):
        """Quit as a user would (Escape); a client without a window is told by its producer going away."""
        if desktop and self.client.poll() is None:
            desktop.key(KEY_ESC)
        else:
            self.producer.terminate()
        try:
            code = self.client.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.client.kill()
            code = "killed: did not quit"
        producer_code = None
        if not keep_producer:
            try:
                producer_code = self.producer.wait(timeout=5 if desktop else 1)
            except subprocess.TimeoutExpired:
                self.producer.kill()
                producer_code = "killed: did not quit"
        return code, producer_code


# --- CPU, instructions and memory of another process ------------------------

libc = ctypes.CDLL(None, use_errno=True)


def instruction_counters(pid):
    """One user-space instruction counter per thread (and its future children)."""
    fds = []
    for tid in os.listdir(f"/proc/{pid}/task"):
        attr = (ctypes.c_uint64 * 16)()
        attr[0] = 128 << 32            # type HARDWARE, size 128
        attr[1] = 1                    # PERF_COUNT_HW_INSTRUCTIONS
        attr[5] = 1 << 1 | 1 << 5 | 1 << 6  # inherit, exclude_kernel, exclude_hv
        fd = libc.syscall(298, attr, int(tid), -1, -1, 0)
        if fd < 0:
            raise OSError(ctypes.get_errno(), "perf_event_open")
        fds.append(fd)
    return fds


def cpu_ns(pid):
    """The process's CPU clock, which keeps the time of threads that have exited."""
    clock = ctypes.c_int()
    error = libc.clock_getcpuclockid(pid, ctypes.byref(clock))
    if error:
        raise OSError(error, "clock_getcpuclockid")
    return time.clock_gettime_ns(clock.value)


def memory_kb(pid):
    fields = dict(l.split(":", 1) for l in open(f"/proc/{pid}/smaps_rollup").read().splitlines()[1:])
    kb = lambda k: int(fields[k].split()[0])
    return {"pss": kb("Pss"), "private": kb("Private_Clean") + kb("Private_Dirty"), "rss": kb("Rss")}


def libraries(pid):
    return sorted({os.path.basename(l.split()[-1]) for l in open(f"/proc/{pid}/maps") if ".so" in l})


def window_of_cost(run, seconds):
    """CPU time and instructions of the client over `seconds`, and frames shown."""
    pid = run.client.pid
    fds = instruction_counters(pid)
    t0, c0 = now(), cpu_ns(pid)
    time.sleep(seconds)
    t1, c1 = now(), cpu_ns(pid)
    instructions = sum(struct.unpack("Q", os.read(fd, 8))[0] for fd in fds)
    for fd in fds:
        os.close(fd)
    return t0, t1, c1 - c0, instructions, len(os.listdir(f"/proc/{pid}/task"))


def spread(values):
    values = sorted(values)
    pick = lambda q: values[min(len(values) - 1, int(q * len(values)))]
    return {"n": len(values), "min": values[0], "p50": pick(0.5), "p90": pick(0.9), "p99": pick(0.99), "max": values[-1]}


# --- experiments --------------------------------------------------------------

def cpumem(a, variant):
    """10 s at 59.8 frames a second, then the picture still (producer paused)."""
    desktop = Desktop(capture=False)
    run = Run(a.bin, a.out, variant)
    time.sleep(1.5)
    run.alive()
    t0, t1, cpu, ins, threads = window_of_cost(run, a.seconds)
    moving_mem = memory_kb(run.client.pid)
    libs = libraries(run.client.pid)
    producer_libs, producer_mem = libraries(run.producer.pid), memory_kb(run.producer.pid)
    # Pause: a no-window client has no keyboard, so stop its producer instead.
    if variant == "no-window":
        run.producer.send_signal(19)  # SIGSTOP, our own child
    else:
        desktop.key(KEY_SPACE)
    time.sleep(1.0)
    i0, i1, icpu, iins, _ = window_of_cost(run, a.idle)
    still_mem = memory_kb(run.client.pid)
    if variant == "no-window":
        run.producer.send_signal(18)  # SIGCONT
        code = run.finish()
    else:
        code = run.finish(desktop)
    desktop.close()
    ev = run.events()
    shown = sum(1 for c in ev["C"] if t0 <= c[0] <= t1)
    idle_shown = sum(1 for c in ev["C"] if i0 <= c[0] <= i1)
    return {"variant": variant, "renderer": ev.get("renderer", "none"), "exit": code, "frames": shown,
            "threads": threads, "cpu_us_per_frame": cpu / shown / 1e3, "instructions_per_frame": ins / shown,
            "idle_frames": idle_shown, "idle_cpu_ms_per_s": icpu / 1e6 / ((i1 - i0) / 1e9),
            "idle_instructions_per_s": iins / ((i1 - i0) / 1e9),
            "moving_kb": moving_mem, "still_kb": still_mem, "libs": libs,
            "producer_libs": producer_libs, "producer_kb": producer_mem}


def latency(a, variant, extra=(), presses=None):
    """Delay from an injected key to the client, to the commit that shows it and to
    the compositor presenting that commit."""
    presses = presses or a.presses
    desktop = Desktop(capture=False)
    run = Run(a.bin, a.out, variant, [*extra, "--presentation"])
    time.sleep(1.5)
    run.alive()
    # A window that is slow to map has no keyboard focus yet and misses the first
    # presses, so send some that are not measured.
    warm = 5
    sent = [desktop.key(KEY_A, hold=0.01) for _ in range(warm)]
    time.sleep(1.0)
    rng = random.Random(1)
    for _ in range(presses):
        sent.append(desktop.key(KEY_A, hold=0.01))
        time.sleep(rng.uniform(0.05, 0.11))  # every phase of the 16.7 ms cycles
    time.sleep(0.3)
    code = run.finish(desktop)
    desktop.close()
    ev = run.events()
    keys = {serial: t for t, serial, _ in ev["K"]}
    # The client numbers the presses it receives, so a lost one shifts the rest.
    lost = len(sent) - len(keys)
    if lost > warm:
        raise RuntimeError(f"{lost} presses never reached the client")
    to_client, to_commit, to_screen = [], [], []
    for serial, t0 in enumerate(sent[lost:], 1):
        if serial + lost <= warm:
            continue
        to_client.append((keys[serial] - t0) / 1e6)
        commit = next((t for t, _, applied in ev["C"] if applied >= serial), None)
        screen = next((t for t, _, applied in ev.get("P", []) if applied >= serial), None)
        if commit:
            to_commit.append((commit - t0) / 1e6)
        if screen:
            to_screen.append((screen - t0) / 1e6)
    return {"variant": variant, "extra": list(extra), "renderer": ev.get("renderer"), "exit": code,
            "sent": presses, "received": len(to_client), "warm_up_lost": lost,
            "key_to_client_ms": spread(to_client), "key_to_commit_ms": spread(to_commit),
            "key_to_presented_ms": spread(to_screen) if to_screen else None,
            "raw": {"client": to_client, "commit": to_commit, "presented": to_screen}}


def pacing(a, variant, extra=()):
    """What became of each produced frame over `seconds`."""
    desktop = Desktop(capture=False)
    run = Run(a.bin, a.out, variant, [*extra, "--presentation"])
    time.sleep(2.0)
    run.alive()
    t0 = now()
    time.sleep(a.seconds)
    t1 = now()
    time.sleep(0.3)
    code = run.finish(desktop)
    desktop.close()
    ev = run.events()
    frames = [(t, seq) for t, seq, _ in ev.get("P", []) if t0 <= t <= t1]
    seqs = [s for _, s in frames]
    first, last = seqs[0], seqs[-1]
    produced = last - first + 1
    presented = len(set(seqs))
    gaps = sorted((b[0] - a_[0]) / 1e6 for a_, b in zip(frames, frames[1:]))
    refresh = gaps[len(gaps) // 2]
    span = (frames[-1][0] - frames[0][0]) / 1e6
    received = {seq for _, seq, _ in ev["R"] if first <= seq <= last}
    committed = {seq for _, seq, _ in ev["C"] if first <= seq <= last}
    return {"variant": variant, "extra": list(extra), "renderer": ev.get("renderer"), "exit": code,
            "seconds": span / 1e3, "refresh_ms": refresh,
            "produced": produced, "presented": presented, "dropped": produced - presented,
            "not_received": produced - len(received), "not_committed": produced - len(committed),
            "discarded_by_compositor": sum(1 for _, seq, _ in ev.get("X", []) if first <= seq <= last),
            # Refreshes in the span that kept the previous picture.
            "repeated": round(span / refresh) + 1 - presented,
            "source_fps": (produced - 1) / span * 1e3, "presented_fps": (presented - 1) / span * 1e3,
            "gap_ms": spread(gaps)}


def check(a):
    """Does it work: scaling, key, click, pause, step, second window, reattach, quit."""
    result = {}
    desktop = Desktop(capture=True)
    run = Run(a.bin, a.out)
    time.sleep(1.5)
    run.alive()
    result["libs"] = libraries(run.client.pid)
    desktop.wait_for_picture()
    data, width, _ = shot = desktop.screenshot()
    x0, y0 = desktop.origin
    write_png(os.path.join(a.out, "window.png"), shot, (x0, y0, 256 * SCALE, 384 * SCALE))
    pixel = lambda shot_, x, y: shot_[0][(y * width + x) * 4: (y * width + x) * 4 + 3]
    at = lambda s, x, y: pixel(s, x0 + x * SCALE, y0 + y * SCALE)
    # The one-pixel checkerboard must come out as exact 2x2 blocks of black and white.
    blurred = 0
    for y in range(8, 40):
        for x in range(32):
            want = b"\xff\xff\xff" if (x + y) % 2 == 0 else b"\0\0\0"
            blurred += sum(pixel(shot, x0 + x * SCALE + i, y0 + y * SCALE + j) != want
                           for i in range(SCALE) for j in range(SCALE))
    result["scaling_wrong_pixels_of"] = [blurred, 32 * 32 * SCALE * SCALE]
    before = at(shot, 120, 16)
    desktop.key(KEY_A)
    time.sleep(0.2)
    after = at(desktop.screenshot(), 120, 16)
    result["key_changes_picture"] = [before.hex(), after.hex(), before != after]
    desktop.move_to(x0 + 40 * SCALE, y0 + 300 * SCALE)
    time.sleep(0.1)
    before = at(desktop.screenshot(), 40, 300)
    desktop.click()
    time.sleep(0.2)
    after = at(desktop.screenshot(), 40, 300)
    result["click_changes_picture"] = [before.hex(), after.hex(), before != after]
    # Pause, then step three times: the frame number must move by exactly three.
    desktop.key(KEY_SPACE)
    time.sleep(0.5)
    paused = desktop.frames[-1][1]
    time.sleep(0.5)
    still = desktop.frames[-1][1]
    for _ in range(3):
        desktop.key(KEY_DOT)
        time.sleep(0.15)
    stepped = desktop.frames[-1][1]
    result["pause_step"] = {"paused_at": paused, "half_second_later": still, "after_3_steps": stepped}
    desktop.key(KEY_SPACE)
    time.sleep(0.3)
    result["quit"] = run.finish(desktop, keep_producer=False)
    ev = run.events()
    result["renderer"] = ev.get("renderer")
    result["clicks_logged"] = [(c[2] // 1000, c[2] % 1000) for c in ev.get("B", [])]
    result["keys_logged"] = len(ev.get("K", []))

    # Attach, detach and attach again to one running producer.
    producer = subprocess.Popen([os.path.join(a.bin, "producer"), "/tmp/window-attach.sock", "/window-attach"])
    class Session:
        sock, shm = "/tmp/window-attach.sock", "/window-attach"
    Session.producer = producer
    time.sleep(0.5)
    seen = []
    for i in range(2):
        r = Run(a.bin, a.out, "no-window", attach_to=Session)
        time.sleep(0.7)
        r.alive()
        r.client.terminate()
        r.client.wait(timeout=5)
        seen.append(r)
    # Terminated clients never wrote a log; ask a third one, which ends with the producer.
    third = Run(a.bin, a.out, "no-window", attach_to=Session)
    time.sleep(0.7)
    producer.terminate()
    third.client.wait(timeout=5)
    producer.wait(timeout=5)
    frames = third.events().get("C", [])
    result["third_attach"] = {"frames": len(frames), "first_seq": frames[0][1] if frames else None,
                              "exit_after_producer_left": third.client.returncode}

    # Two windows in one client.
    run = Run(a.bin, a.out, "sdl-default", ["--windows", "2"])
    time.sleep(1.5)
    run.alive()
    shot = desktop.screenshot()
    found = desktop._find(shot[0], shot[1])
    result["two_windows_pictures_found"] = found
    write_png(os.path.join(a.out, "two-windows.png"), shot)
    result["two_windows_quit"] = run.finish(desktop)
    desktop.close()
    return result


def main():
    p = argparse.ArgumentParser()
    p.add_argument("bin")
    p.add_argument("out")
    p.add_argument("what", choices=["check", "latency", "cpumem", "pacing"])
    p.add_argument("--variants", default="sdl-default")
    p.add_argument("--rounds", type=int, default=1)
    p.add_argument("--seconds", type=float, default=10.0)
    p.add_argument("--idle", type=float, default=5.0)
    p.add_argument("--presses", type=int, default=120)
    p.add_argument("--extra", default="", help="extra client arguments")
    p.add_argument("--tag", default="")
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    if a.what == "check":
        wait_for_room()
        results = check(a)
    else:
        results = []
        fn = {"latency": latency, "cpumem": cpumem, "pacing": pacing}[a.what]
        for round_ in range(a.rounds):
            for variant in a.variants.split(","):
                wait_for_room()
                extra = (a.extra.split(),) if a.what != "cpumem" and a.extra else ()
                r = fn(a, variant, *extra)
                r["round"] = round_
                r["load1"] = float(open("/proc/loadavg").read().split()[0])
                results.append(r)
                print(a.what, variant, *r.get("extra", []), "round", round_, "done, load", r["load1"], flush=True)
    name = a.what + (f"-{a.tag}" if a.tag else "") + ".json"
    with open(os.path.join(a.out, name), "w") as f:
        json.dump(results, f, indent=1)
    if a.what == "check":
        print(json.dumps(results, indent=1))


if __name__ == "__main__":
    main()
