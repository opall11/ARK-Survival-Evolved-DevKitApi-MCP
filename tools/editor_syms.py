#!/usr/bin/env python3
# -*- coding: utf-8 -*-
r"""editor_syms.py - table of the C++ functions of a DevKit module (name -> address), read from its PDB with dbghelp (no Ghidra).
Used by the "engine spy" (nspy_start / devkit_native_spy): turns a name or a pattern into addresses, and an address into a name.

    python editor_syms.py build                      # writes <repo>\cache\syms_editor.tsv (UE4Editor-ShooterGame.dll + .pdb)
    python editor_syms.py build --dll <dll> --out <tsv>
    python editor_syms.py find "APrimalDinoCharacter::*Target*" [--limit 60]
    python editor_syms.py addr 9AB200 9AB23F          # address (hex RVA) -> function that contains it

.tsv format: `# key=value` lines (module, timestamp, size_of_image), then one line per symbol, sorted by address:
    RVA_hex <tab> size <tab> Class::Function <tab> full signature (empty if the PDB has no public symbol)
Several names at the SAME address = identical functions folded by the linker (ICF): spying on one = spying on all of them.
Also usable as a module from another script: load(), find(), at().
"""
import bisect, ctypes, fnmatch, os, sys
from ctypes import wintypes

HERE = os.path.dirname(os.path.abspath(__file__))
def _default_dll():
    """<DevKit>/Projects/ShooterGame/Binaries/Win64/UE4Editor-ShooterGame.dll; DevKit = ARK_DEVKIT_ROOT, otherwise the running
    editor, otherwise the path recorded in the function table by the last 'build' (so 'find' works with the DevKit closed)."""
    root = os.environ.get("ARK_DEVKIT_ROOT")
    if not root:
        try:
            with open(os.path.join(HERE, "..", "cache", "syms_editor.tsv"), encoding="utf-8") as f:
                for line in f:
                    if not line.startswith("#"):
                        break
                    if line.startswith("# path=") and os.path.isfile(line[7:].strip()):
                        return line[7:].strip()
        except OSError:
            pass
    if not root:
        try:
            import subprocess
            exe = subprocess.run(["powershell", "-NoProfile", "-Command",
                                  "(Get-Process UE4Editor -ErrorAction SilentlyContinue | Select-Object -First 1).Path"],
                                 capture_output=True, text=True, timeout=15).stdout.strip()
            if exe:
                root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(exe))))
        except Exception:
            pass
    return os.path.join(root or ".", "Projects", "ShooterGame", "Binaries", "Win64", "UE4Editor-ShooterGame.dll")


DEFAULT_DLL = _default_dll()
DEFAULT_TSV = os.path.normpath(os.path.join(HERE, "..", "cache", "syms_editor.tsv"))
BASE = 0x180000000


class SYMBOL_INFO(ctypes.Structure):
    _fields_ = [("SizeOfStruct", wintypes.ULONG), ("TypeIndex", wintypes.ULONG), ("Reserved", ctypes.c_ulonglong * 2),
                ("Index", wintypes.ULONG), ("Size", wintypes.ULONG), ("ModBase", ctypes.c_ulonglong), ("Flags", wintypes.ULONG),
                ("Value", ctypes.c_ulonglong), ("Address", ctypes.c_ulonglong), ("Register", wintypes.ULONG), ("Scope", wintypes.ULONG),
                ("Tag", wintypes.ULONG), ("NameLen", wintypes.ULONG), ("MaxNameLen", wintypes.ULONG), ("Name", ctypes.c_char * 1)]


def _enum(dll, options, wanted_tags):
    """One dbghelp pass: returns [(rva, size, name)] for the symbols whose Tag is in wanted_tags."""
    import pefile
    dbg = ctypes.WinDLL("dbghelp.dll"); k32 = ctypes.WinDLL("kernel32.dll")
    CB = ctypes.WINFUNCTYPE(wintypes.BOOL, ctypes.POINTER(SYMBOL_INFO), wintypes.ULONG, ctypes.c_void_p)
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    dbg.SymSetOptions.argtypes = [wintypes.DWORD]
    dbg.SymInitialize.argtypes = [wintypes.HANDLE, ctypes.c_char_p, wintypes.BOOL]
    dbg.SymCleanup.argtypes = [wintypes.HANDLE]
    dbg.SymLoadModuleEx.argtypes = [wintypes.HANDLE, wintypes.HANDLE, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_ulonglong,
                                    wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
    dbg.SymLoadModuleEx.restype = ctypes.c_ulonglong
    dbg.SymEnumSymbols.argtypes = [wintypes.HANDLE, ctypes.c_ulonglong, ctypes.c_char_p, CB, ctypes.c_void_p]
    h = wintypes.HANDLE(k32.GetCurrentProcess())
    dbg.SymSetOptions(options)
    if not dbg.SymInitialize(h, os.path.dirname(dll).encode("mbcs"), False):
        raise SystemExit("SymInitialize failed (%d)" % k32.GetLastError())
    try:
        size = pefile.PE(dll, fast_load=True).OPTIONAL_HEADER.SizeOfImage
        if not dbg.SymLoadModuleEx(h, None, dll.encode("mbcs"), None, BASE, size, None, 0):
            raise SystemExit("SymLoadModuleEx failed (%d) - is the .pdb next to the DLL?" % k32.GetLastError())
        out = []; name_off = SYMBOL_INFO.Name.offset

        def cb(psi, _sz, _ctx):
            si = psi.contents
            if si.Tag in wanted_tags:
                name = ctypes.string_at(ctypes.addressof(si) + name_off, si.NameLen).decode("latin-1", "replace").rstrip("\0")
                out.append((si.Address - BASE, si.Size, name))
            return True
        if not dbg.SymEnumSymbols(h, BASE, b"*", CB(cb), None):
            raise SystemExit("SymEnumSymbols failed (%d)" % k32.GetLastError())
        return out
    finally:
        dbg.SymCleanup(h)


def _undecorate(names):
    """Decorated names (?Fn@Class@@...) -> full readable signature."""
    dbg = ctypes.WinDLL("dbghelp.dll")
    dbg.UnDecorateSymbolName.argtypes = [ctypes.c_char_p, ctypes.c_char_p, wintypes.DWORD, wintypes.DWORD]
    dbg.UnDecorateSymbolName.restype = wintypes.DWORD
    buf = ctypes.create_string_buffer(8192); out = {}
    for n in names:
        if not n.startswith("?"):
            continue
        # 0x0000 = complete; only the useless words (__ptr64, public:/protected:, __cdecl) are removed afterwards.
        k = dbg.UnDecorateSymbolName(n.encode("latin-1", "replace"), buf, len(buf), 0)
        if k:
            s = buf.value.decode("latin-1", "replace")
            for junk in (" __ptr64", "__cdecl ", "public: ", "protected: ", "private: "):
                s = s.replace(junk, "")
            out[n] = s
    return out


def build(dll=DEFAULT_DLL, out=DEFAULT_TSV):
    import pefile
    pe = pefile.PE(dll, fast_load=True)
    stamp, size_img = pe.FILE_HEADER.TimeDateStamp, pe.OPTIONAL_HEADER.SizeOfImage
    funcs = _enum(dll, 0x2, {5})                               # SYMOPT_UNDNAME; Tag 5 = SymTagFunction (name + size)
    pubs = _enum(dll, 0x4000, {10})                            # SYMOPT_PUBLICS_ONLY, DECORATED names; Tag 10 = SymTagPublicSymbol
    sig_by_dec = _undecorate({p[2] for p in pubs})
    sigs = {}                                                  # rva -> [signatures]
    for rva, _sz, dec in pubs:
        s = sig_by_dec.get(dec)
        if s:
            sigs.setdefault(rva, []).append(s)
    rows, seen = [], set()
    for rva, sz, name in funcs:
        if (rva, name) in seen:
            continue
        seen.add((rva, name))
        cands = sigs.get(rva, [])
        # At a shared address (ICF), take the signature that contains this name; otherwise the only one available.
        sig = next((c for c in cands if name + "(" in c), cands[0] if len(cands) == 1 else "")
        rows.append((rva, sz, name, sig))
    rows.sort()
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("# module=%s\n# path=%s\n# timestamp=%d\n# size_of_image=%d\n# functions=%d\n# with_signature=%d\n"
                % (os.path.basename(dll), os.path.abspath(dll), stamp, size_img, len(rows), sum(1 for r in rows if r[3])))
        for rva, sz, name, sig in rows:
            f.write("%X\t%d\t%s\t%s\n" % (rva, sz, name, sig))
    print("ok: %d functions (%d with signature, %d public symbols) -> %s" % (len(rows), sum(1 for r in rows if r[3]), len(pubs), out))


class Table:
    def __init__(self, path=DEFAULT_TSV):
        self.meta, self.rows = {}, []
        with open(path, "r", encoding="utf-8") as f:
            for line in f:
                line = line.rstrip("\n")
                if line.startswith("#"):
                    k, _, v = line[1:].strip().partition("=")
                    self.meta[k] = v
                    continue
                p = line.split("\t")
                if len(p) >= 3:
                    self.rows.append((int(p[0], 16), int(p[1]), p[2], p[3] if len(p) > 3 else ""))
        self.rvas = [r[0] for r in self.rows]
        self.module = self.meta.get("module", "")
        self.timestamp = int(self.meta.get("timestamp", "0"))
        self.size_of_image = int(self.meta.get("size_of_image", "0"))

    def find(self, pattern, limit=0):
        """File-style pattern (* and ?), case-insensitive, on Class::Function. No wildcard = exact name OR name ending (::Function)."""
        pat = pattern.strip().lower()
        out = []
        if not any(ch in pat for ch in "*?["):
            for r in self.rows:
                n = r[2].lower()
                if n == pat or n.endswith("::" + pat):
                    out.append(r)
        else:
            for r in self.rows:
                if fnmatch.fnmatchcase(r[2].lower(), pat):
                    out.append(r)
        return out[:limit] if limit else out

    def at(self, rva):
        """Function that contains this address: (start_rva, size, name, signature, offset) or None."""
        i = bisect.bisect_right(self.rvas, rva) - 1
        if i < 0:
            return None
        start = self.rows[i][0]
        # Several names at the same address: return the first one; aliases() gives the others.
        while i > 0 and self.rows[i - 1][0] == start:
            i -= 1
        r = self.rows[i]
        size = r[1] or 0
        if size and rva >= start + size:
            return None
        return (r[0], r[1], r[2], r[3], rva - start)

    def aliases(self, rva):
        i = bisect.bisect_left(self.rvas, rva)
        out = []
        while i < len(self.rows) and self.rows[i][0] == rva:
            out.append(self.rows[i][2]); i += 1
        return out


_cache = {}


def load(path=DEFAULT_TSV):
    key = (path, os.path.getmtime(path))
    if key not in _cache:
        _cache.clear(); _cache[key] = Table(path)
    return _cache[key]


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    a = sys.argv[1:]
    if not a or a[0] not in ("build", "find", "addr"):
        print(__doc__); return 2
    if a[0] == "build":
        dll = a[a.index("--dll") + 1] if "--dll" in a else DEFAULT_DLL
        out = a[a.index("--out") + 1] if "--out" in a else DEFAULT_TSV
        build(dll, out); return 0
    tsv = a[a.index("--tsv") + 1] if "--tsv" in a else DEFAULT_TSV
    t = load(tsv)
    if a[0] == "find":
        limit = int(a[a.index("--limit") + 1]) if "--limit" in a else 60
        res = t.find(a[1])
        for rva, sz, name, sig in res[:limit]:
            others = [x for x in t.aliases(rva) if x != name]
            print("%8X  %6d B  %s%s%s" % (rva, sz, sig or name, "" if sig else "   (no signature)",
                                          ("   [same address as %d other(s)]" % len(others)) if others else ""))
        print("%d function(s)%s" % (len(res), "" if len(res) <= limit else " (%d shown)" % limit))
        return 0
    for x in a[1:]:
        if x.startswith("--"):
            break
        r = t.at(int(x, 16))
        print("%s -> %s" % (x, ("%s + 0x%X  (start %X, %d B)" % (r[2], r[4], r[0], r[1])) if r else "outside any known function"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
