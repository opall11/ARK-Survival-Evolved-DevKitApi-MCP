#!/usr/bin/env python3
r"""test_spy.py - espion des fonctions Blueprint de DevKitApi (spy_start / spy_read / spy_stop, 2026-11-22).
Sans PIE : pose et retire l'espion sur des Blueprints charges (aucun appel attendu), erreurs propres.
Avec un PIE (lance par l'utilisateur) : espionne les Blueprints de /Game/PrimalEarth/CoreBlueprints/ pendant --seconds secondes
(marcher, sauter, ouvre son inventaire...), puis lit : il doit y avoir des appels, cote serveur ET client, et le
Blueprint du personnage doit apparaitre. Lecture seule : rien n'est envoye dans le jeu.
Usage : python test_spy.py [--seconds 20] [--target /Game/...]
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
    raise SystemExit("le DevKit ne repond pas : " + str(r))
pie = dk_socket.pie_running()
print("PIE en cours :", pie)

print("== erreurs propres")
r = send({"cmd": "spy_start"})
check("target absente -> erreur", not r.get("ok") and "target" in str(r.get("error")), r.get("error"))
r = send({"cmd": "spy_start", "target": "/Script/Engine.Actor"})
check("target hors /Game/ -> erreur", not r.get("ok") and "/Game/" in str(r.get("error")), r.get("error"))
r = send({"cmd": "spy_start", "target": "/Game/Rien/QuiExiste/"})
check("target sans fonction chargee -> erreur", not r.get("ok") and "no loaded" in str(r.get("error")), r.get("error"))

print("== pose / lecture / retrait (" + a.target + ")")
t0 = time.time()
r = send({"cmd": "spy_start", "target": a.target})
res = r.get("result") or {}
if not check("spy_start", r.get("ok") and res.get("hooked", 0) > 0, {k: res.get(k) for k in ("hooked", "excluded", "truncated")} if r.get("ok") else r.get("error")):
    raise SystemExit("\nRESULTAT : %d ECHEC(S)" % fails)
hooked = res["hooked"]
print("        %d fonction(s) espionnee(s) en %.2f s, ex. %s" % (hooked, time.time() - t0, res.get("sample", [])[:6]))

if pie:
    print("   >>> espionnage pendant %.0f s : bouger, sauter, ouvre l'inventaire..." % a.seconds, flush=True)
    time.sleep(a.seconds)
else:
    time.sleep(1.0)

r = send({"cmd": "spy_read", "top": 25, "recent": 25})
res = r.get("result") or {}
check("spy_read", r.get("ok") and res.get("running") is True, r.get("error") or "")
check("aucun appel inconnu au relais", res.get("unknown") == 0, res.get("unknown"))
calls = res.get("total_calls", 0)
print("        appels : %s | fonctions appelees : %s | jamais appelees : %s | chronologie : %s"
      % (calls, res.get("functions_called"), res.get("never_called_count"), res.get("timeline_total")))
if pie:
    check("des appels ont ete notes pendant le PIE", calls > 0, calls)
    worlds = {o.get("world") for o in res.get("objects", [])}
    check("appels vus cote serveur ET client", {"server", "client"} <= worlds, sorted(w for w in worlds if w))
    # Le top des objets est envahi par les composants de statut et l'AnimBP : on filtre sur le Blueprint du personnage.
    rp = send({"cmd": "spy_read", "top": 15, "recent": 0, "contains": "PlayerPawnTest"})
    pobjs = (rp.get("result") or {}).get("objects", [])
    check("le personnage du joueur apparait (filtre PlayerPawnTest)", any("PlayerPawn" in o.get("object", "") for o in pobjs),
          ["%s %s x%d" % (o.get("world"), o.get("function"), o.get("count")) for o in pobjs][:8])
    print("        fonctions les plus appelees :")
    for f in res.get("functions", [])[:15]:
        print("          %7d  %-60s (%d objet(s))" % (f["calls"], f["function"], f["objects"]))
    print("        derniers appels (sans Tick ni anim) :")
    for e in res.get("timeline", [])[-12:]:
        print("          %8.3f s  %-7s %-45s %s" % (e["t"], e["world"], e["function"], e["object"]))
    r2 = send({"cmd": "spy_read", "top": 5, "recent": 0, "contains": "BeginPlay"})
    check("filtre contains", r2.get("ok") and all("beginplay" in f["function"].lower() for f in (r2.get("result") or {}).get("functions", [])))
else:
    check("sans PIE : le monde editeur ne lance rien (0 appel attendu, quelques-uns tolerés)", calls < 50, calls)

r = send({"cmd": "spy_stop"})
res = r.get("result") or {}
check("spy_stop : tous les pointeurs remis", r.get("ok") and res.get("restored") == hooked, {k: res.get(k) for k in ("restored", "skipped", "total_calls")})
r = send({"cmd": "spy_stop"})
check("2e spy_stop : rien a remettre", r.get("ok") and (r.get("result") or {}).get("restored") == 0, (r.get("result") or {}).get("restored"))
r = send({"cmd": "spy_read", "top": 3, "recent": 3})
check("spy_read apres stop : donnees encore lisibles", r.get("ok") and (r.get("result") or {}).get("running") is False)

print("== pose / retrait en boucle (5 fois)")
ok = True
for i in range(5):
    s1 = send({"cmd": "spy_start", "target": a.target}); s2 = send({"cmd": "spy_stop"})
    ok = ok and s1.get("ok") and s2.get("ok") and (s2.get("result") or {}).get("restored") == (s1.get("result") or {}).get("hooked")
check("5 poses/retraits complets", ok)
r = send({"cmd": "editor_ready"})
check("editeur toujours vivant", bool(r.get("ok")), r)

print("\nRESULTAT :", "TOUT OK" if not fails else "%d ECHEC(S)" % fails)
sys.exit(1 if fails else 0)
