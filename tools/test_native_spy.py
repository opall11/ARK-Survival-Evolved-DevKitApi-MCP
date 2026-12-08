#!/usr/bin/env python3
r"""test_native_spy.py - espion du moteur de DevKitApi (nspy_start / nspy_read / nspy_stop, 2026-11-22).
Sans PIE : erreurs propres, puis pose sur 4 fonctions inoffensives du jeu (UVictoryCore::BPIsDinoIDEqual, BPFLerpFast et
leurs entrees Blueprint) que le script declenche LUI-MEME par call_function : les appels doivent etre vus, avec les bonnes
valeurs et la bonne fonction appelante, et les resultats de call_function doivent rester justes. Retrait : tous les hooks
enleves, octets d'origine revenus. Puis 10 poses/retraits sur ~390 fonctions.
Avec un PIE (lance par l'utilisateur) : ecoute --seconds secondes un petit groupe de fonctions de gameplay pendant qu'il bouge,
saute, tape. Lecture seule : rien n'est envoye dans le jeu, aucune fonction n'est modifiee dans son comportement.
Usage : python test_native_spy.py [--seconds 20] [--target "motif;motif"] [--no-pie-part]
"""
import argparse, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import dk_socket      # noqa: E402
import native_spy     # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--seconds", type=float, default=20.0)
# Les 3 Tick tournent a chaque image (preuve que l'espion voit le PIE meme si l'utilisateur ne fait aucun geste : au 1er essai en PIE
# le test n'ecoutait que des fonctions de geste et a note 0 appel) ; le reste = gestes (saut, coup, tir, ciblage).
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
        return "ERREUR " + str(r.get("error"))
    return str((r.get("result") or {}).get("return", ""))


r = send({"cmd": "ping"})
if not r.get("ok"):
    raise SystemExit("le DevKit ne repond pas : " + str(r))
pie = dk_socket.pie_running()
print("PIE en cours :", pie)
t = native_spy.table()

print("== erreurs propres")
r = send({"cmd": "nspy_start"})
check("functions absente -> erreur", not r.get("ok") and "functions" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_start", "module": "UE4Editor-Engine.dll", "functions": "1000"})
check("autre module -> refuse", not r.get("ok") and "only UE4Editor-ShooterGame.dll" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_start", "functions": "9AB200", "timestamp": 12345, "size_of_image": t.size_of_image})
check("table de symboles d'un autre fichier -> refuse", not r.get("ok") and "does not match" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_start", "functions": "ZZZ;10", "timestamp": t.timestamp, "size_of_image": t.size_of_image})
check("adresses invalides / hors code -> refuse", not r.get("ok") and "no valid function" in str(r.get("error")), r.get("error"))
r = send({"cmd": "nspy_stop"})
check("nspy_stop sans session", r.get("ok") and (r.get("result") or {}).get("removed") == 0, r.get("result") or r.get("error"))
r = native_spy.start(send, "UneClasseQuiNexistePas::*")
check("motif sans fonction -> erreur claire", not r.get("ok") and "aucune fonction" in str(r.get("error")), r.get("error"))

print("== pose sur 4 fonctions inoffensives, declenchees par call_function")
TARGET = "UVictoryCore::BPIsDinoIDEqual;UVictoryCore::execBPIsDinoIDEqual;UVictoryCore::BPFLerpFast;UVictoryCore::execBPFLerpFast"
pI, pF = params_of("BPIsDinoIDEqual"), params_of("BPFLerpFast")
print("        parametres :", pI, pF)
before_i = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["11", "22", "11", "22"]))))
before_f = ret_of(call("BPFLerpFast", **dict(zip(pF, ["1.0", "3.0", "0.5"]))))
print("        avant la pose : BPIsDinoIDEqual(11,22,11,22) = %s ; BPFLerpFast(1,3,0.5) = %s" % (before_i, before_f))
t0 = time.time()
r = native_spy.start(send, TARGET, stack=True)
if not check("nspy_start", r.get("ok") and r.get("hooked") == 4, {k: r.get(k) for k in ("hooked", "requested", "too_small", "failed", "threads_paused", "ms", "skipped_by_dll", "error")}):
    send({"cmd": "nspy_stop"})
    raise SystemExit("\nRESULTAT : %d ECHEC(S)" % fails)
print("        4 hooks poses en %.2f s (%s fils du DevKit mis en pause %s ms)" % (time.time() - t0, r.get("threads_paused"), r.get("ms")))
try:
    a1 = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["11", "22", "11", "22"]))))
    a2 = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["1", "2", "3", "4"]))))
    a3 = ret_of(call("BPFLerpFast", **dict(zip(pF, ["1.0", "3.0", "0.5"]))))
    check("resultats intacts avec l'espion pose", a1 == before_i and a3 == before_f and a2 != a1, "%s / %s / %s" % (a1, a2, a3))
    r = native_spy.read(send, top=20, recent=20)
    check("nspy_read", r.get("ok") and r.get("running") is True, r.get("error") or "")
    by = {f["function"]: f for f in r.get("functions", [])}
    for f in r.get("functions", []):
        print("          %5d  %s" % (f["calls"], f["function"]))
    check("entree Blueprint execBPIsDinoIDEqual vue 2 fois", by.get("UVictoryCore::execBPIsDinoIDEqual", {}).get("calls") == 2, by.get("UVictoryCore::execBPIsDinoIDEqual", {}).get("calls"))
    check("entree Blueprint execBPFLerpFast vue 1 fois", by.get("UVictoryCore::execBPFLerpFast", {}).get("calls") == 1, by.get("UVictoryCore::execBPFLerpFast", {}).get("calls"))
    nI = by.get("UVictoryCore::BPIsDinoIDEqual", {}).get("calls", 0); nF = by.get("UVictoryCore::BPFLerpFast", {}).get("calls", 0)
    check("fonctions natives vues (ou fondues dans leur entree Blueprint par le compilateur)", nI in (0, 2) and nF in (0, 1), "BPIsDinoIDEqual %s, BPFLerpFast %s" % (nI, nF))
    print("        chronologie :")
    for line in r.get("timeline", []):
        print("          " + line)
    tl = "\n".join(r.get("timeline", []))
    if nI:
        check("arguments entiers decodes (11, 22, 11, 22)", "int=11, int=22, int=11, int=22" in tl)
        check("fonction appelante = l'entree Blueprint", "<- UVictoryCore::execBPIsDinoIDEqual+0x" in tl)
    if nF:
        check("arguments flottants decodes (1, 3, 0.5)", "float=1, float=3, float=0.5" in tl)
    check("fil de jeu reconnu", " game " in tl)
    r = native_spy.read(send, reset=True)
    r = native_spy.read(send)
    check("remise a zero", r.get("ok") and r.get("total_calls") == 0 and r.get("functions_called") == 0, r.get("total_calls"))
finally:
    r = native_spy.stop(send)
check("nspy_stop : 4 hooks retires, octets d'origine revenus", r.get("ok") and r.get("removed") == 4 and r.get("bytes_restored") == 4 and r.get("bytes_differ") == 0,
      {k: r.get(k) for k in ("removed", "bytes_restored", "bytes_differ", "error")})
a1 = ret_of(call("BPIsDinoIDEqual", **dict(zip(pI, ["11", "22", "11", "22"]))))
a3 = ret_of(call("BPFLerpFast", **dict(zip(pF, ["1.0", "3.0", "0.5"]))))
check("les fonctions marchent apres le retrait", a1 == before_i and a3 == before_f, "%s / %s" % (a1, a3))
r = native_spy.read(send)
check("plus rien n'est note apres le retrait ; donnees lisibles", r.get("ok") and r.get("running") is False and r.get("total_calls") == 0, r.get("total_calls"))

print("== 10 poses / retraits sur toutes les entrees Blueprint de UVictoryCore")
ok = True; n = 0; worst = 0.0
for i in range(10):
    s1 = native_spy.start(send, "UVictoryCore::exec*", stack=False)
    s2 = native_spy.stop(send)
    n = s1.get("hooked") or 0
    worst = max(worst, float(s1.get("ms") or 0))
    ok = ok and s1.get("ok") and s2.get("ok") and s2.get("removed") == n and s2.get("bytes_differ") == 0 and n > 300
check("10 poses/retraits complets", ok, "%d fonctions par pose, pose la plus longue %.0f ms" % (n, worst))
r = send({"cmd": "editor_ready"})
check("editeur toujours vivant", bool(r.get("ok")), r)

if pie and not a.no_pie_part:
    print("== en PIE : ecoute de fonctions de gameplay (%s)" % a.target)
    r = native_spy.start(send, a.target, stack=True)
    if check("nspy_start en PIE", r.get("ok") and (r.get("hooked") or 0) > 0, {k: r.get(k) for k in ("hooked", "requested", "ms", "threads_paused", "dropped_before_count", "skipped_by_dll", "error")}):
        hooked = r["hooked"]
        try:
            print("   >>> ecoute pendant %.0f s : bouge, saute, donne un coup, tire..." % a.seconds, flush=True)
            time.sleep(a.seconds)
            r = native_spy.read(send, top=30, recent=4000)
            check("nspy_read en PIE", r.get("ok"), r.get("error") or "")
            print("        %s appels, %s fonctions appelees sur %s, %s jamais appelees" % (r.get("total_calls"), r.get("functions_called"), hooked, r.get("never_called_count")))
            check("des appels ont ete notes pendant le PIE", (r.get("total_calls") or 0) > 0, r.get("total_calls"))
            for f in r.get("functions", [])[:20]:
                print("          %7d  %-55s %s" % (f["calls"], f["function"], "; ".join(f["this"][:3])))
            ticks = [l for l in r.get("timeline", []) if "::Tick(" in l]
            gestes = [l for l in r.get("timeline", []) if "::Tick(" not in l]
            print("        un appel de Tick :")
            for line in ticks[:2]:
                print("          " + line[:330])
            print("        gestes vus (%d) :" % len(gestes))
            for line in gestes[-15:]:
                print("          " + line[:330])
            worlds = " ".join(" ".join(f["this"]) for f in r.get("functions", []))
            check("objets du jeu reconnus cote serveur ET client", "[server]" in worlds and "[client]" in worlds)
            check("argument flottant decode (DeltaSeconds)", any("float=0.0" in l for l in ticks), ticks[0][:120] if ticks else "")
        finally:
            r = native_spy.stop(send)
        check("nspy_stop en PIE : tout retire, octets revenus", r.get("ok") and r.get("removed") == hooked and r.get("bytes_differ") == 0,
              {k: r.get(k) for k in ("removed", "bytes_restored", "bytes_differ", "total_calls", "error")})
    r = send({"cmd": "editor_ready"})
    check("editeur toujours vivant apres le PIE", bool(r.get("ok")), r)

print("\nRESULTAT :", "TOUT OK" if not fails else "%d ECHEC(S)" % fails)
sys.exit(1 if fails else 0)
