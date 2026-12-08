#!/usr/bin/env python3
r"""test_spy.py - DevKitApi Blueprint function spy (spy_start / spy_read / spy_stop, 2026-11-22).
Without PIE: hooks and unhooks the spy on loaded Blueprints (no call expected), clean errors.
With a PIE (started by the user): spies on the Blueprints of /Game/PrimalEarth/CoreBlueprints/ for --seconds seconds
(walk, jump, open the inventory...), then reads: there must be calls, on the server AND client side, and the
character Blueprint must show up. Read-only: nothing is sent into the game.
Usage: python test_spy.py [--seconds 20] [--target /Game/...]
"""
import argparse, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import dk_socket  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--seconds", type=float, default=20.0)
ap.add_argument("--target", default="/Game/PrimalEarth/CoreBlueprints/")
a = ap.parse_args()
fails = 0


def check(label, cond, extra=""):
    global fails
    print(("  OK  " if cond else "  KO  ") + label + (" -> " + str(extra) if extra != "" else ""))
    if not cond:
        fails += 1
    return cond


def send(req, timeout=120):
    return dk_socket.send(req, timeout=timeout)


r = send({"cmd": "ping"})
if not r.get("ok"):
    raise SystemExit("the DevKit does not answer: " + str(r))
pie = dk_socket.pie_running()
print("PIE running:", pie)

print("== clean errors")
r = send({"cmd": "spy_start"})
check("missing target -> error", not r.get("ok") and "target" in str(r.get("error")), r.get("error"))
r = send({"cmd": "spy_start", "target": "/Script/Engine.Actor"})
check("target outside /Game/ -> error", not r.get("ok") and "/Game/" in str(r.get("error")), r.get("error"))
r = send({"cmd": "spy_start", "target": "/Game/Nothing/There/"})
check("target without loaded function -> error", not r.get("ok") and "no loaded" in str(r.get("error")), r.get("error"))

print("== hook / read / unhook (" + a.target + ")")
t0 = time.time()
r = send({"cmd": "spy_start", "target": a.target})
res = r.get("result") or {}
if not check("spy_start", r.get("ok") and res.get("hooked", 0) > 0, {k: res.get(k) for k in ("hooked", "excluded", "truncated")} if r.get("ok") else r.get("error")):
    raise SystemExit("\nRESULT: %d FAILURE(S)" % fails)
hooked = res["hooked"]
print("        %d function(s) spied on in %.2f s, e.g. %s" % (hooked, time.time() - t0, res.get("sample", [])[:6]))

if pie:
    print("   >>> spying for %.0f s: move, jump, open the inventory..." % a.seconds, flush=True)
    time.sleep(a.seconds)
else:
    time.sleep(1.0)

r = send({"cmd": "spy_read", "top": 25, "recent": 25})
res = r.get("result") or {}
check("spy_read", r.get("ok") and res.get("running") is True, r.get("error") or "")
check("no unknown call at the relay", res.get("unknown") == 0, res.get("unknown"))
calls = res.get("total_calls", 0)
print("        calls: %s | functions called: %s | never called: %s | timeline: %s"
      % (calls, res.get("functions_called"), res.get("never_called_count"), res.get("timeline_total")))
if pie:
    check("calls were recorded during the PIE", calls > 0, calls)
    worlds = {o.get("world") for o in res.get("objects", [])}
    check("calls seen on server AND client side", {"server", "client"} <= worlds, sorted(w for w in worlds if w))
    # The top objects are flooded by status components and the AnimBP: filter on the character Blueprint.
    rp = send({"cmd": "spy_read", "top": 15, "recent": 0, "contains": "PlayerPawnTest"})
    pobjs = (rp.get("result") or {}).get("objects", [])
    check("the player character shows up (PlayerPawnTest filter)", any("PlayerPawn" in o.get("object", "") for o in pobjs),
          ["%s %s x%d" % (o.get("world"), o.get("function"), o.get("count")) for o in pobjs][:8])
    print("        most called functions:")
    for f in res.get("functions", [])[:15]:
        print("          %7d  %-60s (%d object(s))" % (f["calls"], f["function"], f["objects"]))
    print("        last calls (no Tick or anim):")
    for e in res.get("timeline", [])[-12:]:
        print("          %8.3f s  %-7s %-45s %s" % (e["t"], e["world"], e["function"], e["object"]))
    r2 = send({"cmd": "spy_read", "top": 5, "recent": 0, "contains": "BeginPlay"})
    check("contains filter", r2.get("ok") and all("beginplay" in f["function"].lower() for f in (r2.get("result") or {}).get("functions", [])))
else:
    check("without PIE: the editor world runs nothing (0 calls expected, a few tolerated)", calls < 50, calls)

r = send({"cmd": "spy_stop"})
res = r.get("result") or {}
check("spy_stop: all pointers restored", r.get("ok") and res.get("restored") == hooked, {k: res.get(k) for k in ("restored", "skipped", "total_calls")})
r = send({"cmd": "spy_stop"})
check("2nd spy_stop: nothing to restore", r.get("ok") and (r.get("result") or {}).get("restored") == 0, (r.get("result") or {}).get("restored"))
r = send({"cmd": "spy_read", "top": 3, "recent": 3})
check("spy_read after stop: data still readable", r.get("ok") and (r.get("result") or {}).get("running") is False)

print("== hook / unhook loop (5 times)")
ok = True
for i in range(5):
    s1 = send({"cmd": "spy_start", "target": a.target}); s2 = send({"cmd": "spy_stop"})
    ok = ok and s1.get("ok") and s2.get("ok") and (s2.get("result") or {}).get("restored") == (s1.get("result") or {}).get("hooked")
check("5 full hook/unhook rounds", ok)
r = send({"cmd": "editor_ready"})
check("editor still alive", bool(r.get("ok")), r)

print("\nRESULT:", "ALL OK" if not fails else "%d FAILURE(S)" % fails)
sys.exit(1 if fails else 0)
