"""Show that sandbox.sh cannot reach the real desktop: sandbox.sh python3 -I isolation.py.

No compositor is running, so every attempt to reach a display, a sound server or
an input device must fail. Exit status 1 if any of them does not.
"""
import ctypes, glob, os, socket, sys

if os.environ.get("WINDOW_SANDBOX") != "1":
    sys.exit("isolation.py: run me through sandbox.sh")

reached = []


def expect_absent(what, found):
    print(f"    {what}: {found if found else 'absent'}")
    if found:
        reached.append(what)


uid = os.getuid()
wl = ctypes.CDLL("libwayland-client.so.0", use_errno=True)
wl.wl_display_connect.restype = ctypes.c_void_p
wl.wl_display_connect.argtypes = [ctypes.c_char_p]

print("environment:", {k: os.environ.get(k) for k in ("XDG_RUNTIME_DIR", "WAYLAND_DISPLAY", "DISPLAY",
                                                      "DBUS_SESSION_BUS_ADDRESS")})
expect_absent("desktop runtime directory", os.path.exists(f"/run/user/{uid}"))
expect_absent("X11, Wayland or bus sockets", [l.split()[-1] for l in open("/proc/net/unix").read().splitlines()[1:]
                                              if any(k in l for k in ("X11", "wayland", "bus"))])
expect_absent("sound devices", glob.glob("/dev/snd/*"))
expect_absent("input devices", glob.glob("/dev/input/*"))
# With WINDOW_GPU=1 there are render nodes, which cannot put anything on a screen.
expect_absent("display-capable GPU nodes", [p for p in glob.glob("/dev/dri/*") if not
                                             os.path.basename(p).startswith("renderD")])
print("    render nodes:", glob.glob("/dev/dri/renderD*") or "none")

for name in (None, "wayland-0", "wayland-1", f"/run/user/{uid}/wayland-0"):
    handle = wl.wl_display_connect(name.encode() if name else None)
    print(f"    wl_display_connect({name}):", "CONNECTED" if handle else f"failed, errno {ctypes.get_errno()}")
    if handle:
        reached.append(f"wayland {name}")
for path in (f"{prefix}/tmp/.X11-unix/X{n}" for prefix in ("", "\0") for n in (0, 1)):
    with socket.socket(socket.AF_UNIX) as s:
        try:
            s.connect(path)
            print(f"    X socket {path!r}: CONNECTED")
            reached.append(f"X {path!r}")
        except OSError as error:
            print(f"    X socket {path!r}: failed, errno {error.errno}")

print("isolation:", f"BROKEN: {reached}" if reached else "nothing of the desktop is reachable")
sys.exit(1 if reached else 0)
