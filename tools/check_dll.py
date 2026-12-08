#!/usr/bin/env python3
"""check_dll.py - checks the built DevKitApi DLL before deployment:
export InitializeModule, resource RCDATA 191 = "0", imports limited to system DLLs (no UE4Editor-*,
no VC runtime MSVCP140/VCRUNTIME140 -> /MT build), CodeView holding only the PDB name (no build path),
and, inside a plugin folder, the whitelist file next to the DLL.
Usage: python check_dll.py [path.dll]   (default: ..\\build\\UE4Editor-DevKitApi.dll)
"""
import os, sys, pefile

SYSTEM_OK = {"kernel32.dll", "user32.dll", "ws2_32.dll", "advapi32.dll", "ntdll.dll"}
EXPECTED_ROOTS = ["/Game/Mods/DevKitApiTest/"]   # informational: the whitelist file next to the DLL is what counts

def main(path):
    pe = pefile.PE(path)
    ok = True
    def chk(cond, msg):
        nonlocal ok
        print(("  OK  " if cond else "  KO  ") + msg)
        ok = ok and cond
    print("==", path, os.path.getsize(path), "bytes")
    chk(pe.FILE_HEADER.Machine == 0x8664, "x64")
    exps = [s.name.decode() for s in pe.DIRECTORY_ENTRY_EXPORT.symbols] if hasattr(pe, "DIRECTORY_ENTRY_EXPORT") else []
    chk(exps == ["InitializeModule"], f"exports = {exps}")
    imps = [d.dll.decode().lower() for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", [])]
    for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
        print(f"       import {d.dll.decode():20s} {len(d.imports)} symbols")
    chk(not any(i.startswith("ue4editor") for i in imps), "no UE4Editor-* import")
    chk(not any(("msvcp" in i) or ("vcruntime" in i) or i.startswith("api-ms-win-crt") for i in imps),
        "no VC runtime imported (static CRT /MT)")
    chk(all(i in SYSTEM_OK for i in imps), "imports limited to system DLLs")
    res = {}
    for t in getattr(pe, "DIRECTORY_ENTRY_RESOURCE", type("x", (), {"entries": []})).entries:
        for e in t.directory.entries:
            for l in e.directory.entries:
                d = l.data.struct
                res[(t.id, e.id)] = pe.get_data(d.OffsetToData, d.Size)
    r191 = res.get((10, 191))
    chk(r191 is not None and r191.rstrip(b"\x00") == b"0" and r191.endswith(b"\x00"), f"RCDATA 191 = {r191!r}")
    chk(len(res) == 1, f"no other resource ({len(res)} in total)")
    cv = ""
    for dbg in getattr(pe, "DIRECTORY_ENTRY_DEBUG", []):
        if hasattr(dbg.entry, "PdbFileName"):
            cv = dbg.entry.PdbFileName.decode(errors="replace").rstrip("\x00")
    pdb = os.path.splitext(path)[0] + ".pdb"
    if os.path.isfile(pdb):
        print(f"  OK  PDB next to it: {pdb}")
    else:
        print(f"  --  no PDB next to it (optional, only useful for crash stacks)")
    # build.bat links with /PDBALTPATH:%_PDB%: the DLL stores only the .pdb file NAME, never the build folder path.
    chk(os.path.basename(cv).lower() == "ue4editor-devkitapi.pdb" and os.path.dirname(cv) == "",
        f"CodeView keeps only the PDB name, no folder path -> {cv}")
    # External whitelist (2026-09-07): file next to the DLL + the DLL must know its name
    wl = os.path.join(os.path.dirname(path), "DevKitApi_whitelist.txt")
    in_plugin = os.path.isfile(os.path.join(os.path.dirname(path), "..", "..", "DevKitApi.uplugin"))
    if in_plugin:
        chk(os.path.isfile(wl), f"DevKitApi_whitelist.txt next to it: {wl}")
    else:
        print("  --  not inside a plugin folder: whitelist check skipped (it is required next to the deployed DLL)")
    roots = []
    if os.path.isfile(wl):
        for line in open(wl, encoding="utf-8-sig"):
            t = line.split("#", 1)[0].strip().replace("\\", "/")
            if not t:
                continue
            if not t.endswith("/"):
                t += "/"
            if t.startswith("/Game/") and len(t) > 6:
                roots.append(t)
            else:
                print("       line ignored:", t)
    if in_plugin:
        chk(len(roots) > 0, f"whitelist roots next to the DLL = {roots}")
    chk("DevKitApi_whitelist.txt".encode("utf-16-le") in open(path, "rb").read(), "the DLL references DevKitApi_whitelist.txt (loaded at startup)")
    print("RESULT:", "ALL OK" if ok else "FAILED")
    return 0 if ok else 1

if __name__ == "__main__":
    p = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "UE4Editor-DevKitApi.dll")
    sys.exit(main(os.path.abspath(p)))
