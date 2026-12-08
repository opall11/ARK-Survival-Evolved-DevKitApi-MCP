#!/usr/bin/env python3
r"""test_native_spy.py - DevKitApi engine spy (nspy_start / nspy_read / nspy_stop, 2026-11-22).
Without PIE: clean errors, then hooks 4 harmless game functions (UVictoryCore::BPIsDinoIDEqual, BPFLerpFast and
their Blueprint entry points) that the script triggers ITSELF through call_function: the calls must be seen, with the right
values and the right calling function, and the call_function results must stay correct. Removal: all hooks
removed, original bytes restored. Then 10 hook/unhook rounds on ~390 functions.
With a PIE (started by the user): listens for --seconds seconds to a small group of gameplay functions while the user moves,
jumps, hits. Read-only: nothing is sent into the game, no function has its behaviour changed.
Usage: python test_native_spy.py [--seconds 20] [--target "pattern;pattern"] [--no-pie-part]
"""
import argparse, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import dk_socket      # noqa: E402
import native_spy     # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--seconds", type=float, default=20.0)
# The 3 Ticks run every frame (proof that the spy sees the PIE even if the user makes no move: on the 1st PIE attempt
# the test only listened to action functions and recorded 0 calls); the rest = actions (jump, hit, fire, targeting).
ap.add_argument("--target", default="AShooterCharacter::Tick;APrimalCharacter::Tick;AShooterGameMode::Tick;"
                                    "APrimalCharacter::TakeDamage;APrimalCharacter::Jump;APrimalCharacter::OnJumped*;"
                                    "AShooterCharacter::OnStartJump;AShooterCharacter::OnStartFire;AShooterCharacter::OnStopFire;"
                                    "AShooterWeapon::StartFire;AShooterWeapon::StopFire;APrimalCharacter::PlayHitEffect*;"
                                    "APrimalDinoCharacter::*Target*")
ap.add_argument("--no-pie-part", action="store_true")
a = ap.parse_args()
sys.stdout.reconfigure(encoding="utf-8", errors="replace")
fails = 0
VC = "/Script/ShooterGame.VictoryCore"


def check(label, cond, extra=""):
    global fails
    print(("  OK  " if cond else "  KO  ") + label + (" -> " + str(extra) if extra != "" else ""))
    if not cond:
        fails += 1
    return cond


def send(req, timeout=120.0):
    return dk_socket.send(req, timeout=timeout)


def call(fn, dry=False, **args):
    req = {"cmd": "call_function", "object": VC, "function": fn, "dry_run": dry}
    for k, v in args.items():
        req["arg." + k] = v
    return send(req, 60.0)


def params_of(fn):
    r = call(fn, dry=True)
    return [p.get("name") for p in (r.get("result") or {}).get("params", []) if p.get("dir") == "in"]


def ret_of(r):
    if not r.get("ok"):
        return "ERROR " + str(r.get("error"))
    return str((r.get("result") or {}).get("return", ""))


r = send({"cmd": "ping"})
if not r.get("ok"):
    raise SystemExit("the DevKit does not answer: " + str(r))
pie = dk_socket.pie_running()
print("PIE running:", pie)
t = native_spy.table()

print("== clean errors")
r = send({"cmd": "nspy_start"})
check("functions missing -> error",not r.get("ok") and "functions" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_start", "module": "UE4Editor-Engine.dll", "functions": "1000"})
check("other module -> refused",not r.get("ok") and "only UE4Editor-ShooterGame.dll" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_start", "functions": "9AB200", "timestamp": 12345, "size_of_image": t.size_of_image})
check("symbol table of another file -> refused",not r.get("ok") and "does not match" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_start", "functions": "ZZZ;10", "timestamp": t.timestamp, "size_of_image": t.size_of_image})
check("invalid / out-of-code addresses -> refused",not r.get("ok") and "no valid function" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_stop"})
check("nspy_stop without a session",r.get("ok") and (r.get("result") or {}).get("removed") == 0, r.get("result") or r.get("error"))
r = native_spy.start(send, "NoSuchClassAnywhere::*")
check("pattern without function -> clear error", not r.get("ok") and "no function" in str(r.get("error")), r.get("error"))

print("== hooks on 4 harmless functions, triggered by call_function")
TARGET = "UVictoryCore::BPIsDinoIDEqual;UVictoryCore::execBPIsDinoIDEqual;UVictoryCore::BPFLerpFast;UVictoryCore::execBPFLerpFast"
pI, pF = params_of("BPIsDinoIDEqual"), params_of("BPFLerpFast")
print("        parameters:", pI, pF)
before_i = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["11", "22", "11", "22"]))))
before_f = ret_of(call("BPFLerpFast", **dict(zip(pF, ["1.0", "3.0", "0.5"]))))
print("        before hooking: BPIsDinoIDEqual(11,22,11,22) = %s ; BPFLerpFast(1,3,0.5) = %s" % (before_i, before_f))
t0 = time.time()
r = native_spy.start(send, TARGET, stack=True)
if not check("nspy_start", r.get("ok") and r.get("hooked") == 4, {k: r.get(k) for k in ("hooked", "requested", "too_small", "failed", "threads_paused", "ms", "skipped_by_dll", "error")}):
    send({"cmd": "nspy_stop"})
    raise SystemExit("\nRESULT: %d FAILURE(S)" % fails)
print("        4 hooks set in %.2f s (%s DevKit threads paused %s ms)" %(time.time() - t0, r.get("threads_paused"), r.get("ms")))
try:
    a1 = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["11", "22", "11", "22"]))))
    a2 = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["1", "2", "3", "4"]))))
    a3 = ret_of(call("BPFLerpFast", **dict(zip(pF, ["1.0", "3.0", "0.5"]))))
    check("results unchanged with the spy hooked",a1 == before_i and a3 == before_f and a2 != a1, "%s / %s / %s" % (a1, a2, a3))
    r = native_spy.read(send, top=20, recent=20)
    check("nspy_read", r.get("ok") and r.get("running") is True, r.get("error") or "")
    by = {f["function"]: f for f in r.get("functions", [])}
    for f in r.get("functions", []):
        print("          %5d  %s" % (f["calls"], f["function"]))
    check("Blueprint entry execBPIsDinoIDEqual seen 2 times",by.get("UVictoryCore::execBPIsDinoIDEqual", {}).get("calls") == 2, by.get("UVictoryCore::execBPIsDinoIDEqual", {}).get("calls"))
    check("Blueprint entry execBPFLerpFast seen 1 time",by.get("UVictoryCore::execBPFLerpFast", {}).get("calls") == 1, by.get("UVictoryCore::execBPFLerpFast", {}).get("calls"))
    nI = by.get("UVictoryCore::BPIsDinoIDEqual", {}).get("calls", 0); nF = by.get("UVictoryCore::BPFLerpFast", {}).get("calls", 0)
    check("native functions seen (or folded into their Blueprint entry by the compiler)",nI in (0, 2) and nF in (0, 1), "BPIsDinoIDEqual %s, BPFLerpFast %s" % (nI, nF))
    print("        timeline:")
    for line in r.get("timeline", []):
        print("          " + line)
    tl = "\n".join(r.get("timeline", []))
    if nI:
        check("integer arguments decoded (11, 22, 11, 22)", "int=11, int=22, int=11, int=22" in tl)
        check("calling function = the Blueprint entry", "<- UVictoryCore::execBPIsDinoIDEqual+0x" in tl)
    if nF:
        check("float arguments decoded (1, 3, 0.5)", "float=1, float=3, float=0.5" in tl)
    check("game thread recognized", " game " in tl)
    r = native_spy.read(send, reset=True)
    r = native_spy.read(send)
    check("reset",r.get("ok") and r.get("total_calls") == 0 and r.get("functions_called") == 0, r.get("total_calls"))
finally:
    r = native_spy.stop(send)
check("nspy_stop: 4 hooks removed, original bytes restored",r.get("ok") and r.get("removed") == 4 and r.get("bytes_restored") == 4 and r.get("bytes_differ") == 0,
      {k: r.get(k) for k in ("removed", "bytes_restored", "bytes_differ", "error")})
a1 = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["11", "22", "11", "22"]))))
a3 = ret_of(call("BPFLerpFast", **dict(zip(pF, ["1.0", "3.0", "0.5"]))))
check("functions work after removal",a1 == before_i and a3 == before_f, "%s / %s" % (a1, a3))
r = native_spy.read(send)
check("nothing recorded after removal; data still readable",r.get("ok") and r.get("running") is False and r.get("total_calls") == 0, r.get("total_calls"))

print("== 10 hook / unhook rounds on all Blueprint entries of UVictoryCore")
ok = True; n = 0; worst = 0.0
for i in range(10):
    s1 = native_spy.start(send, "UVictoryCore::exec*", stack=False)
    s2 = native_spy.stop(send)
    n = s1.get("hooked") or 0
    worst = max(worst, float(s1.get("ms") or 0))
    ok = ok and s1.get("ok") and s2.get("ok") and s2.get("removed") == n and s2.get("bytes_differ") == 0 and n > 300
check("10 full hook/unhook rounds", ok, "%d functions per round, longest hook %.0f ms" % (n, worst))
r = send({"cmd": "editor_ready"})
check("editor still alive", bool(r.get("ok")), r)

if pie and not a.no_pie_part:
    print("== in PIE: listening to gameplay functions (%s)" % a.target)
    r = native_spy.start(send, a.target, stack=True)
    if check("nspy_start in PIE",r.get("ok") and (r.get("hooked") or 0) > 0, {k: r.get(k) for k in ("hooked", "requested", "ms", "threads_paused", "dropped_before_count", "skipped_by_dll", "error")}):
        hooked = r["hooked"]
        try:
            print("   >>> listening for %.0f s: move, jump, hit, fire..." % a.seconds, flush=True)
            time.sleep(a.seconds)
            r = native_spy.read(send, top=30, recent=4000)
            check("nspy_read in PIE", r.get("ok"), r.get("error") or "")
            print("        %s calls, %s functions called out of %s, %s never called" % (r.get("total_calls"), r.get("functions_called"), hooked, r.get("never_called_count")))
            check("calls were recorded during the PIE",(r.get("total_calls") or 0) > 0, r.get("total_calls"))
            for f in r.get("functions", [])[:20]:
                print("          %7d  %-55s %s" % (f["calls"], f["function"], "; ".join(f["this"][:3])))
            ticks = [l for l in r.get("timeline", []) if "::Tick(" in l]
            gestes = [l for l in r.get("timeline", []) if "::Tick(" not in l]
            print("        one Tick call:")
            for line in ticks[:2]:
                print("          " + line[:330])
            print("        actions seen (%d):" % len(gestes))
            for line in gestes[-15:]:
                print("          " + line[:330])
            worlds = " ".join(" ".join(f["this"]) for f in r.get("functions", []))
            check("game objects recognized on server AND client side", "[server]" in worlds and "[client]" in worlds)
            check("float argument decoded (DeltaSeconds)",any("float=0.0" in l for l in ticks), ticks[0][:120] if ticks else "")
        finally:
            r = native_spy.stop(send)
        check("nspy_stop in PIE: everything removed, bytes restored",r.get("ok") and r.get("removed") == hooked and r.get("bytes_differ") == 0,
              {k: r.get(k) for k in ("removed", "bytes_restored", "bytes_differ", "total_calls", "error")})
    r = send({"cmd": "editor_ready"})
    check("editor still alive after the PIE", bool(r.get("ok")), r)

print("\nRESULT:", "ALL OK" if not fails else "%d FAILURE(S)" % fails)
sys.exit(1 if fails else 0)
