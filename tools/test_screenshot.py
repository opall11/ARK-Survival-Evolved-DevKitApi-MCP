#!/usr/bin/env python3
r"""test_screenshot.py - "screenshot" command of the DevKitApi DLL (2026-11-22). A PIE must be running (started by the user).
READ-ONLY: only takes pictures of the game, sends no command into the PIE.
Writes to <repo>\cache\shots\: test_auto.png, test_viewport.png, test_window.png, test_small.png, test_bmp.bmp.
Checks: file present, real image (PIL), reported size = actual size, image NOT black, max_width downscaling,
BMP output, clean errors (missing out, refused extension, unknown method).
"viewport" or "window" may be refused depending on the PIE mode (the reason is shown): at least ONE must work,
and "auto" must always give a non-black image.
Usage: python test_screenshot.py [--keep-going]
"""
import os, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import dk_socket  # noqa: E402
from PIL import Image, ImageStat  # noqa: E402

SHOTS = Path(__file__).resolve().parent.parent / "cache" / "shots"
fails = 0


def check(label, cond, extra=""):
    global fails
    print(("  OK  " if cond else "  KO  ") + label + (" -> " + str(extra) if extra != "" else ""))
    if not cond:
        fails += 1
    return cond


def shot(name, **kw):
    out = SHOTS / name
    if out.exists():
        out.unlink()
    req = {"cmd": "screenshot", "out": str(out)}
    req.update(kw)
    return out, dk_socket.send(req, timeout=60)


def verify(label, out, r, must=True):
    """Checks a capture. must=False: a clean refusal is accepted (shown), but a returned image must be good."""
    res = r.get("result") or {}
    if not r.get("ok"):
        if must:
            check(label, False, r.get("error"))
        else:
            print("  --  " + label + " cleanly refused -> " + str(r.get("error")))
        return False
    f = Path(res.get("file", ""))
    if not check(label + ": file written", f.is_file() and f.stat().st_size == res.get("bytes"), "%s (%s B)" % (f, res.get("bytes"))):
        return False
    im = Image.open(f); im.load()
    luma = ImageStat.Stat(im.convert("L")).mean[0]
    check(label + ": reported size = actual size", im.size == (res.get("width"), res.get("height")), "%dx%d %s" % (im.size + (im.format,)))
    check(label + ": image NOT black", luma >= 4.0 and not res.get("black"),
          "PIL luminance %.1f / DLL %s, method %s, source %sx%s" % (luma, res.get("mean_luma"), res.get("method"), res.get("src_width"), res.get("src_height")))
    # Black bands (seen on 2026-11-22 with the "DPI aware" Python attempt: DevKit image in a corner, the rest
    # pure black): the right tenth and the bottom tenth of the image must not be entirely (0,0,0).
    w, h = im.size
    rgb = im.convert("RGB")
    right = rgb.crop((w - max(1, w // 10), 0, w, h)).getextrema()
    bottom = rgb.crop((0, h - max(1, h // 10), w, h)).getextrema()
    check(label + ": no black band on the right or at the bottom", max(m[1] for m in right) > 0 and max(m[1] for m in bottom) > 0,
          "max right %s, max bottom %s" % ([m[1] for m in right], [m[1] for m in bottom]))
    print("        tried : " + str(res.get("tried")))
    return True


r = dk_socket.send({"cmd": "ping"})
if not r.get("ok"):
    raise SystemExit("the DevKit does not answer: " + str(r))
if not dk_socket.pie_running():
    raise SystemExit("no PIE world: start a Play In Editor first (the command only captures the game)")

print("== captures")
out, r = shot("test_auto.png")
ok_auto = verify("auto", out, r)
print("        world: %s | separate_rt=%s | viewport %s" % ((r.get("result") or {}).get("world"), (r.get("result") or {}).get("separate_rt"), (r.get("result") or {}).get("viewport_size")))
client_world = (r.get("result") or {}).get("world", "")
server_world = client_world.replace("UEDPIE_2_", "UEDPIE_1_")
vp_w = int(((r.get("result") or {}).get("viewport_size") or "0x0").split("x")[0])
out, r = shot("test_viewport.png", method="viewport")
ok_v = verify("viewport", out, r, must=False)
out, r = shot("test_window.png", method="window")
ok_w = verify("window", out, r, must=False)
check("at least one of the two methods works", ok_v or ok_w)

print("== options")
out, r = shot("test_small.png", max_width=320)
if verify("max_width=320", out, r):
    check("max_width=320: width reduced", (r["result"]["width"] == 320) or (r["result"]["src_width"] <= 320), r["result"]["width"])
out, r = shot("test_bmp.bmp", max_width=640)
if verify(".bmp output", out, r):
    check(".bmp output: BMP format", open(r["result"]["file"], "rb").read(2) == b"BM")

out, r = shot("test_world.png", world=client_world, max_width=320)
verify("named client world (world=...)", out, r)
if ok_w:
    out, r = shot("test_window_full.png", method="window", crop=False)
    if verify("window crop=false (whole editor window)", out, r):
        check("window crop=false: source larger than the viewport", r["result"]["src_width"] > vp_w, "%sx%s for a viewport %s" % (r["result"]["src_width"], r["result"]["src_height"], r["result"]["viewport_size"]))

print("== clean errors (no capture)")
if server_world != client_world:
    r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.png"), "world": server_world})
    check("server world (no viewport) -> error", not r.get("ok") and "no game viewport" in str(r.get("error")), r.get("error"))
r = dk_socket.send({"cmd": "screenshot"})
check("missing out -> error", not r.get("ok") and "out" in str(r.get("error")), r.get("error"))
r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.jpg")})
check(".jpg extension -> error", not r.get("ok"), r.get("error"))
r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.png"), "method": "magic"})
check("unknown method -> error", not r.get("ok"), r.get("error"))
r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.png"), "world": "/Game/Maps/NoSuchWorld.NoSuchWorld"})
check("unknown world -> error", not r.get("ok"), r.get("error"))
r = dk_socket.send({"cmd": "editor_ready"})
check("editor still alive after the tests", bool(r.get("ok")), r)

print("\nRESULT:", "ALL OK" if not fails else "%d FAILURE(S)" % fails)
print("Images to look at (Read tool): " + str(SHOTS / "test_auto.png"))
sys.exit(1 if fails else 0)
