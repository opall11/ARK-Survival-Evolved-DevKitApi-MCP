#!/usr/bin/env python3
"""test_call_function.py - test of the call_function command of the DevKitApi DLL (2026-11-22), WITHOUT PIE.
The DevKit must be running. Writes nothing: only calls pure static functions of the Kismet / VictoryCore libraries.
Usage: python test_call_function.py
"""
import json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import dk_socket  # noqa: E402

MATH = "/Script/Engine.KismetMathLibrary"
STR = "/Script/Engine.KismetStringLibrary"
SYS = "/Script/Engine.KismetSystemLibrary"
VC ="/Script/ShooterGame.VictoryCore"
fails = 0


def call(obj, fn, dry=False, **args):
    req = {"cmd": "call_function", "object": obj, "function": fn, "dry_run": dry}
    for k, v in args.items():
        req["arg." + k] = v
    return dk_socket.send(req, timeout=60.0)


def check(label, cond, detail):
    global fails
    print(("  OK  " if cond else "  KO  ") + label + " -> " + detail)
    if not cond:
        fails += 1


def short(r):
    return json.dumps(r, ensure_ascii=False)[:600]


r = dk_socket.send({"cmd": "ping"})
print("ping:", r)
if not r.get("editor_ready"):
    raise SystemExit("editor not ready")

# 1. signature only (no call)
r = call(MATH, "Add_IntInt", dry=True)
res = r.get("result") or {}
check("dry_run Add_IntInt", r.get("ok") and res.get("called") is False and len(res.get("params", [])) == 3, short(r))

# 2. two integers -> return value
r = call(MATH, "Add_IntInt", A="2", B="3")
res = r.get("result") or {}
check("Add_IntInt(2,3) = 5", r.get("ok") and res.get("return") == "5", short(r))
print("     dispatch =", res.get("dispatch"))

# 3. strings (FString as input + as return: also tests value destruction)
r = call(STR, "Concat_StrStr", A="DevKit", B="OK")
res = r.get("result") or {}
check("Concat_StrStr = DevKitOK", r.get("ok") and res.get("return") == "DevKitOK", short(r))

# 4. struct as input
r = call(MATH, "VSize", A="(X=3,Y=4,Z=0)")
res = r.get("result") or {}
check("VSize((3,4,0)) = 5", r.get("ok") and str(res.get("return", "")).startswith("5.0"), short(r))

# 5. output parameters
r = call(MATH, "BreakVector", InVec="(X=1,Y=2,Z=3)")
res = r.get("result") or {}
out = res.get("out") or {}
check("BreakVector -> X,Y,Z", r.get("ok") and [out.get(k, "")[:3] for k in ("X", "Y", "Z")] == ["1.0", "2.0", "3.0"], short(r))

# 6. boolean return
r = call(MATH, "Greater_IntInt", A="7", B="3")
res = r.get("result") or {}
check("Greater_IntInt(7,3) = True", r.get("ok") and res.get("return") == "True", short(r))

# 7. clean errors, no call
r = call(MATH, "Add_IntInt", A="2", Zorglub="3")
check("unknown parameter refused", (not r.get("ok")) and "unknown parameter" in r.get("error", ""), short(r))
r = call(MATH, "VSize", A="garbage")
check("unreadable struct refused", (not r.get("ok")) and "ImportText failed" in r.get("error", ""), short(r))
r = call(MATH, "NoSuchFunctionAnywhere")
check("unknown function refused", (not r.get("ok")) and "function not found" in r.get("error", ""), short(r))
# strict DLL checks (build of 2026-11-22 10:48 and later): the engine itself silently accepts these two cases (0 / None)
r = call(MATH, "Add_IntInt", A="abc")
check("[strict DLL] text instead of a number refused", (not r.get("ok")) and "not a number" in r.get("error", ""), short(r))
r = call(SYS, "GetDisplayName", Object="/Game/Nope/Nope.Nope")
check("[strict DLL] missing object refused", (not r.get("ok")) and "object not found" in r.get("error", ""), short(r))

# 8. object parameter + ARK library
r = call(SYS, "GetDisplayName", Object="/Script/Engine.Actor")
res = r.get("result") or {}
check("GetDisplayName(Actor class) = Actor", r.get("ok") and res.get("return") == "Actor", short(r))
r = call(SYS, "GetDisplayName", Object="None")
check("None accepted for an object", r.get("ok"), short(r))
r = call(VC, "PointOnCircle", Radius="100", AngleDegrees="90")
res = r.get("result") or {}
check("VictoryCore.PointOnCircle(100,90) -> Y=100", r.get("ok") and "Y=100.0" in str(res.get("return", "")), short(r))
r = call(VC, "GetGroundLocation", dry=True)
check("VictoryCore.GetGroundLocation (signature)", r.get("ok"), short(r))

# 9. repetition: 200 calls with strings (a leak or heap corruption would show here or at shutdown)
okn = sum(1 for i in range(200) if (call(STR, "Concat_StrStr", A="a" * 50, B=str(i)).get("result") or {}).get("return") == "a" * 50 + str(i))
check("200 Concat_StrStr calls", okn == 200, f"{okn}/200")

print("\nRESULT:", "ALL OK" if fails == 0 else f"{fails} FAILURE(S)")
sys.exit(1 if fails else 0)
