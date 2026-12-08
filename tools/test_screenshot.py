#!/usr/bin/env python3
r"""test_screenshot.py - commande "screenshot" de la DLL DevKitApi (2026-11-22). Un PIE doit tourner (lance par l'utilisateur).
LECTURE SEULE : ne fait que photographier le jeu, n'envoie aucune commande dans le PIE.
Ecrit dans <depot>\cache\shots\ : test_auto.png, test_viewport.png, test_window.png, test_small.png, test_bmp.bmp.
Controles : fichier present, vraie image (PIL), taille annoncee = taille reelle, image NON noire, reduction max_width,
sortie BMP, erreurs propres (out absent, extension refusee, methode inconnue).
"viewport" ou "window" peuvent etre refusees selon le mode du PIE (la raison est affichee) : il en faut au moins UNE qui marche,
et "auto" doit toujours donner une image non noire.
Usage : python test_screenshot.py [--keep-going]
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
    """Controle une capture. must=False : un refus propre est accepte (affiche), mais une image rendue doit etre bonne."""
    res = r.get("result") or {}
    if not r.get("ok"):
        if must:
            check(label, False, r.get("error"))
        else:
            print("  --  " + label + " refusee proprement -> " + str(r.get("error")))
        return False
    f = Path(res.get("file", ""))
    if not check(label + " : fichier ecrit", f.is_file() and f.stat().st_size == res.get("bytes"), "%s (%s o)" % (f, res.get("bytes"))):
        return False
    im = Image.open(f); im.load()
    luma = ImageStat.Stat(im.convert("L")).mean[0]
    check(label + " : taille annoncee = taille reelle", im.size == (res.get("width"), res.get("height")), "%dx%d %s" % (im.size + (im.format,)))
    check(label + " : image NON noire", luma >= 4.0 and not res.get("black"),
          "luminosite PIL %.1f / DLL %s, methode %s, source %sx%s" % (luma, res.get("mean_luma"), res.get("method"), res.get("src_width"), res.get("src_height")))
    # Bandes noires (vu le 2026-11-22 sur l'essai Python « DPI aware » : image du DevKit dans un coin, le reste
    # noir pur) : le dixieme droit et le dixieme bas de l'image ne doivent pas etre entierement a (0,0,0).
    w, h = im.size
    rgb = im.convert("RGB")
    right = rgb.crop((w - max(1, w // 10), 0, w, h)).getextrema()
    bottom = rgb.crop((0, h - max(1, h // 10), w, h)).getextrema()
    check(label + " : pas de bande noire a droite ni en bas", max(m[1] for m in right) > 0 and max(m[1] for m in bottom) > 0,
          "max droite %s, max bas %s" % ([m[1] for m in right], [m[1] for m in bottom]))
    print("        tried : " + str(res.get("tried")))
    return True


r = dk_socket.send({"cmd": "ping"})
if not r.get("ok"):
    raise SystemExit("le DevKit ne repond pas : " + str(r))
if not dk_socket.pie_running():
    raise SystemExit("aucun monde PIE : lancer un Play In Editor d'abord (la commande ne capture que le jeu)")

print("== captures")
out, r = shot("test_auto.png")
ok_auto = verify("auto", out, r)
print("        monde : %s | separate_rt=%s | viewport %s" % ((r.get("result") or {}).get("world"), (r.get("result") or {}).get("separate_rt"), (r.get("result") or {}).get("viewport_size")))
client_world = (r.get("result") or {}).get("world", "")
server_world = client_world.replace("UEDPIE_2_", "UEDPIE_1_")
vp_w = int(((r.get("result") or {}).get("viewport_size") or "0x0").split("x")[0])
out, r = shot("test_viewport.png", method="viewport")
ok_v = verify("viewport", out, r, must=False)
out, r = shot("test_window.png", method="window")
ok_w = verify("window", out, r, must=False)
check("au moins une des deux methodes marche", ok_v or ok_w)

print("== options")
out, r = shot("test_small.png", max_width=320)
if verify("max_width=320", out, r):
    check("max_width=320 : largeur reduite", (r["result"]["width"] == 320) or (r["result"]["src_width"] <= 320), r["result"]["width"])
out, r = shot("test_bmp.bmp", max_width=640)
if verify("sortie .bmp", out, r):
    check("sortie .bmp : format BMP", open(r["result"]["file"], "rb").read(2) == b"BM")

out, r = shot("test_world.png", world=client_world, max_width=320)
verify("monde client nomme (world=...)", out, r)
if ok_w:
    out, r = shot("test_window_full.png", method="window", crop=False)
    if verify("window crop=false (toute la fenetre de l'editeur)", out, r):
        check("window crop=false : source plus grande que le viewport", r["result"]["src_width"] > vp_w, "%sx%s pour un viewport %s" % (r["result"]["src_width"], r["result"]["src_height"], r["result"]["viewport_size"]))

print("== erreurs propres (aucune capture)")
if server_world != client_world:
    r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.png"), "world": server_world})
    check("monde serveur (sans viewport) -> erreur", not r.get("ok") and "no game viewport" in str(r.get("error")), r.get("error"))
r = dk_socket.send({"cmd": "screenshot"})
check("out absent -> erreur", not r.get("ok") and "out" in str(r.get("error")), r.get("error"))
r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.jpg")})
check("extension .jpg -> erreur", not r.get("ok"), r.get("error"))
r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.png"), "method": "magie"})
check("methode inconnue -> erreur", not r.get("ok"), r.get("error"))
r = dk_socket.send({"cmd": "screenshot", "out": str(SHOTS / "x.png"), "world": "/Game/Maps/PasUnMonde.PasUnMonde"})
check("monde inconnu -> erreur", not r.get("ok"), r.get("error"))
r = dk_socket.send({"cmd": "editor_ready"})
check("editeur toujours vivant apres les essais", bool(r.get("ok")), r)

print("\nRESULTAT :", "TOUT OK" if not fails else "%d ECHEC(S)" % fails)
print("Images a regarder (outil Read) : " + str(SHOTS / "test_auto.png"))
sys.exit(1 if fails else 0)
