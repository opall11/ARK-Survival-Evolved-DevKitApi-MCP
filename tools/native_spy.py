#!/usr/bin/env python3
# -*- coding: utf-8 -*-
r"""native_spy.py - cote Python de l'« espion du moteur » (commandes nspy_start / nspy_read / nspy_stop de la DLL DevKitApi).
Traduit des motifs de noms en adresses (table tiree du PDB : editor_syms.py), ecarte les fonctions dangereuses a detourner,
envoie la commande, puis rend le resultat lisible : noms, signatures, arguments decodes, fonctions appelantes.
Utilise par l'outil MCP devkit_native_spy et par test_native_spy.py.

    python native_spy.py find "APrimalDinoCharacter::*Target*"     # sans DevKit : ce qui serait espionne (+ fonctions ecartees)

send = fonction(dict, timeout) -> dict (reponse de la DLL).
"""
import fnmatch, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import editor_syms  # noqa: E402

MAX_HOOKS = 1024
MODULE = "UE4Editor-ShooterGame.dll"
_head_cache = {}            # rva -> raison ("" = sure)
_pe = None


def _split(s):
    return [x.strip() for x in (s or "").replace("\n", ";").split(";") if x.strip()]


def table():
    if not os.path.exists(editor_syms.DEFAULT_TSV):
        raise RuntimeError("table des fonctions absente : lancer  python tools\\editor_syms.py build")
    return editor_syms.load()


def resolve(target, exclude=""):
    """Motifs (separes par ;) -> lignes (rva, taille, nom, signature), une par ADRESSE, triees."""
    t = table()
    rows = {}
    for pat in _split(target):
        for r in t.find(pat):
            rows.setdefault(r[0], r)
    for pat in _split(exclude):
        p = pat.lower()
        wild = any(ch in p for ch in "*?[")
        for rva in [k for k, r in rows.items()
                    if (fnmatch.fnmatchcase(r[2].lower(), p) if wild else (r[2].lower() == p or r[2].lower().endswith("::" + p) or p in r[2].lower()))]:
            del rows[rva]
    return [rows[k] for k in sorted(rows)]


def head_problem(rva, size, dll=editor_syms.DEFAULT_DLL):
    """Raison pour laquelle detourner cette fonction serait dangereux, ou "" si rien n'est vu.
    Le detour remplace les premieres instructions (au moins 5 octets) par un saut. Dangereux si :
      - la fonction SAUTE elle-meme au milieu de ces octets (boucle qui revient juste apres le debut) ;
      - un `call` court tient entierement dans ces octets (un fil deja dedans reviendrait au milieu du saut).
    Lecture seule du fichier .dll (capstone)."""
    if rva in _head_cache:
        return _head_cache[rva]
    global _pe
    import pefile, capstone
    if _pe is None:
        _pe = pefile.PE(dll, fast_load=True)
    n = max(16, min(int(size) if size else 64, 65536))
    try:
        code = _pe.get_data(rva, n)
    except Exception:
        _head_cache[rva] = "illisible"
        return _head_cache[rva]
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    head_end, reason, off = 0, "", 0
    for addr, sz, mnem, ops in md.disasm_lite(code, rva):
        end = addr + sz
        if head_end == 0:                                    # encore dans les instructions deplacees
            if mnem == "call" and end - rva < 5:
                reason = "call_dans_le_debut"
                break
            if end - rva >= 5:
                head_end = end
        if mnem[0] == "j" or mnem.startswith("loop"):
            if ops.startswith("0x"):
                try:
                    tgt = int(ops, 16)
                except ValueError:
                    tgt = -1
                if head_end and rva < tgt < head_end:
                    reason = "saut_vers_le_debut"
                    break
                if not head_end and rva < tgt < rva + 5:
                    reason = "saut_vers_le_debut"
                    break
        off = end - rva
    _head_cache[rva] = reason
    return reason


def plan(target, exclude="", check_heads=True):
    """Ce qui serait espionne : (lignes retenues, [(ligne, raison)] ecartees)."""
    rows = resolve(target, exclude)
    keep, dropped = [], []
    for r in rows:
        why = ""
        if 0 < r[1] < 5:
            why = "trop_courte"
        elif check_heads:
            why = head_problem(r[0], r[1])
        (dropped if why else keep).append((r, why) if why else r)
    return keep, dropped


def start(send, target, exclude="", stack=False, detail=200, hot=500000, check_heads=True):
    keep, dropped = plan(target, exclude, check_heads)
    if not keep:
        return {"ok": False, "error": "aucune fonction ne correspond a %r (essayer action='find')" % target,
                "dropped": ["%s (%s)" % (r[2], why) for r, why in dropped[:50]]}
    if len(keep) > MAX_HOOKS:
        return {"ok": False, "error": "%d fonctions correspondent, le maximum est %d : preciser le motif ou utiliser exclude" % (len(keep), MAX_HOOKS),
                "sample": [r[2] for r in keep[:40]]}
    t = table()
    req = {"cmd": "nspy_start", "module": MODULE, "timestamp": t.timestamp, "size_of_image": t.size_of_image,
           "functions": ";".join("%X" % r[0] for r in keep), "stack": bool(stack), "detail": int(detail), "hot": int(hot)}
    rep = send(req, 120.0)
    if not rep.get("ok"):
        return rep
    res = rep.get("result") or {}
    skipped = []
    for s in res.get("skipped", []):
        rva_s, _, why = s.partition(":")
        try:
            row = t.at(int(rva_s, 16))
        except ValueError:
            row = None
        skipped.append("%s (%s)" % (row[2] if row else rva_s, why))
    return {"ok": True, "hooked": res.get("hooked"), "requested": res.get("requested"), "too_small": res.get("too_small"),
            "failed": res.get("failed"), "threads_paused": res.get("threads"), "ms": res.get("ms"),
            "stack": res.get("stack"), "detail": res.get("detail"), "hot": res.get("hot"),
            "skipped_by_dll": skipped, "dropped_before": ["%s (%s)" % (r[2], why) for r, why in dropped[:100]],
            "dropped_before_count": len(dropped), "sample": [r[2] for r in keep[:30]]}


# ---- decodage des arguments d'apres la signature (convention Windows x64) ------------------------------------------------

def _split_params(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "<(":
            depth += 1
        elif ch in ">)":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip()); cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return [p for p in out if p and p != "void"]


def parse_signature(sig, name):
    """-> (statique, type de retour, [types des parametres]) ou None si la signature n'est pas exploitable."""
    if not sig or "(" not in sig:
        return None
    i = sig.find(name + "(")
    if i < 0:
        return None
    head = sig[:i].strip()
    j = i + len(name)
    depth, k = 0, j
    while k < len(sig):
        if sig[k] == "(":
            depth += 1
        elif sig[k] == ")":
            depth -= 1
            if depth == 0:
                break
        k += 1
    params = _split_params(sig[j + 1:k])
    static = head.startswith("static ") or " static " in (" " + head + " ")
    ret = head.replace("virtual ", "").replace("static ", "").strip()
    return static, ret, params


def _by_value_aggregate(t):
    return (t.startswith(("class ", "struct ", "union "))) and not t.rstrip().endswith(("*", "&"))


def _is_float(t):
    t = t.replace("const", "").strip()
    return t in ("float", "double")


def _fmt_int(t, v):
    b = t.replace("const", "").replace("  ", " ").strip()
    if b == "bool":
        return "true" if (v & 0xFF) else "false"
    if b in ("char", "signed char"):
        return str(struct.unpack("<b", struct.pack("<B", v & 0xFF))[0])
    if b == "unsigned char":
        return str(v & 0xFF)
    if b in ("short",):
        return str(struct.unpack("<h", struct.pack("<H", v & 0xFFFF))[0])
    if b in ("unsigned short", "wchar_t"):
        return str(v & 0xFFFF)
    if b in ("int", "long") or b.startswith("enum "):
        return str(struct.unpack("<i", struct.pack("<I", v & 0xFFFFFFFF))[0])
    if b in ("unsigned int", "unsigned long"):
        return str(v & 0xFFFFFFFF)
    if b in ("__int64",):
        return str(struct.unpack("<q", struct.pack("<Q", v))[0])
    if b in ("unsigned __int64",):
        return str(v)
    return "0x%X" % v


def decode_args(sig, name, ev):
    """Arguments lisibles d'un evenement. HEURISTIQUE : repose sur la signature du PDB et la convention d'appel ; un petit
    struct rendu par valeur (<= 8 o) decale tout d'un cran (signale par '?retour')."""
    a = [int(x, 16) for x in ev.get("a", [])]
    s = [int(x, 16) for x in ev.get("s", [])]
    x = [int(v, 16) for v in ev.get("x", [])]
    objs = ev.get("objs", {})

    def obj(slot):
        o = objs.get(str(slot))
        return ("%s [%s]" % (o["object"], o["world"])) if o else None

    def raw(slot):
        return a[slot] if slot < 4 else (s[slot - 4] if slot - 4 < len(s) else None)

    p = parse_signature(sig, name)
    out = []
    if not p:                                                # pas de signature : les 4 registres bruts + objets reconnus
        for slot in range(4):
            out.append("a%d=%s" % (slot, obj(slot) or ("0x%X" % a[slot])))
        return out
    static, ret, params = p
    slot = 0
    if not static and "::" in name:
        out.append("this=%s" % (obj(0) or ("0x%X" % a[0]))); slot = 1
    if _by_value_aggregate(ret):
        out.append("?retour=0x%X" % (raw(slot) or 0)); slot += 1
    for t in params:
        if slot >= 8:
            out.append("%s=…" % t); slot += 1
            continue
        short = t.replace("class ", "").replace("struct ", "").replace("enum ", "").replace(" const", "").replace(" *", "*").replace(" &", "&")
        if _is_float(t):
            bits = x[slot] if slot < 4 else raw(slot)
            if "double" in t:
                val = struct.unpack("<d", struct.pack("<Q", bits))[0]
            else:
                val = struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]
            out.append("%s=%.6g" % (short, val))
        else:
            v = raw(slot)
            # Un nom d'objet n'est affiche que pour un parametre qui PEUT etre un pointeur. Un bool / int / enum n'occupe que
            # le bas du registre : le reste est du dechet qui peut ressembler a un objet vivant (vu le 2026-11-22 :
            # `bool=TestMapArea [client]` dans PlayAnimMontage).
            pointerish = ("*" in t) or ("&" in t) or t.startswith(("class ", "struct ", "union "))
            o = obj(slot) if pointerish else None
            out.append("%s=%s" % (short, o if o else _fmt_int(t, v if v is not None else 0)))
        slot += 1
    return out


def _where(t, node):
    """{"module","rva"} / {"addr"} -> texte « Classe::Fonction+0x3F »."""
    if not node:
        return "?"
    if "module" in node:
        rva = int(node["rva"], 16)
        if node["module"].lower() == MODULE.lower():
            r = t.at(rva)
            if r:
                return "%s+0x%X" % (r[2], r[4])
        return "%s+0x%X" % (node["module"], rva)
    return node.get("addr", "?")


def read(send, top=40, recent=60, contains="", reset=False, this_max=6, stack_depth=4, only_rvas=None):
    t = table()
    only = ";".join("%X" % r for r in only_rvas) if only_rvas else ""
    if contains:
        # Le filtre porte sur les NOMS : on le traduit en adresses pour la DLL.
        c = contains.lower()
        only = ";".join("%X" % r[0] for r in t.rows if c in r[2].lower())
        if not only:
            return {"ok": False, "error": "aucune fonction de la table ne contient %r" % contains}
        if len(only) > 200000:
            return {"ok": False, "error": "filtre 'contains' trop large (%d fonctions) : le preciser" % (only.count(";") + 1)}
    rep = send({"cmd": "nspy_read", "top": int(top), "recent": int(recent), "this_max": int(this_max), "reset": bool(reset), "only": only}, 120.0)
    if not rep.get("ok"):
        return rep
    res = rep.get("result") or {}

    def nm(rva_hex):
        r = t.at(int(rva_hex, 16))
        return (r[2], r[3]) if r else (rva_hex, "")

    functions = []
    for f in res.get("functions", []):
        name, sig = nm(f["rva"])
        this = []
        for o in f.get("this", []):
            d = o.get("is")
            this.append("%s [%s] x%d" % (d["object"], d["world"], o["count"]) if d else "%s x%d" % (o["ptr"], o["count"]))
        extra = f.get("distinct_this", 0) - len(this)
        functions.append({"function": name, "calls": f["calls"], "first_s": f["first_s"], "last_s": f["last_s"],
                          "signature": sig, "this": this + (["+%d autre(s)" % extra] if extra > 0 else [])})
    timeline = []
    for e in res.get("timeline", []):
        name, sig = nm(e["rva"])
        line = "%9.4f s  %-5s %s(%s)" % (e["t"], e["thread"], name, ", ".join(decode_args(sig, name, e)))
        chain = [_where(t, e.get("ret"))] if not e.get("stack") else [_where(t, n) for n in e["stack"][:max(1, stack_depth)]]
        timeline.append(line + "   <- " + " <- ".join(chain))
    never = [nm(r)[0] for r in res.get("never_called", [])]
    return {"ok": True, "running": res.get("running"), "elapsed_s": res.get("elapsed_s"), "hooked": res.get("hooked"),
            "functions_total": res.get("functions_total"), "total_calls": res.get("total_calls"),
            "functions_called": res.get("functions_called"), "never_called_count": res.get("never_called_count"),
            "timeline_total": res.get("timeline_total"), "functions": functions, "never_called": never[:300],
            "not_hooked": [nm(r)[0] for r in res.get("not_hooked", [])], "timeline": timeline,
            **({"reset": True} if res.get("reset") else {})}


def stop(send):
    rep = send({"cmd": "nspy_stop"}, 120.0)
    if not rep.get("ok"):
        return rep
    res = rep.get("result") or {}
    return {"ok": True, **res}


def find(target, exclude="", limit=80):
    keep, dropped = plan(target, exclude)
    return {"ok": True, "count": len(keep), "functions": [(r[3] or r[2]) + "   [%d o]" % r[1] for r in keep[:limit]],
            "dropped_count": len(dropped), "dropped": ["%s (%s)" % (r[2], why) for r, why in dropped[:40]],
            "note": "au plus %d fonctions par session" % MAX_HOOKS}


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if len(sys.argv) >= 3 and sys.argv[1] == "find":
        r = find(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "", limit=60)
        for line in r["functions"]:
            print("  " + line)
        print("%d fonction(s) retenue(s), %d ecartee(s)" % (r["count"], r["dropped_count"]))
        for line in r["dropped"]:
            print("  ECARTEE " + line)
    else:
        print(__doc__)
