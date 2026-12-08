#!/usr/bin/env python3
r"""devkit_mcp.py - MCP server (stdio) that drives the ARK DevKit through the DevKitApi plugin (socket 127.0.0.1:9877).

Registered in Claude Code (claude mcp add devkit -- python <repo>\mcp\devkit_mcp.py), or in ~/.claude.json :
  {"type":"stdio","command":"python","args":["<repo>\\mcp\\devkit_mcp.py"]}

Environment (optional) :
  ARK_DEVKIT_ROOT    DevKit install folder (the one that contains Engine\ and Projects\). Used to read ShooterGame.log and
                     the game PDB (devkit_native_spy). If unset, deduced from the running UE4Editor.exe.
  DEVKITAPI_OUT_ROOT folder under which out_file paths are allowed (default: this repository)
  DEVKITAPI_CACHE    cache folder for T3D exports (default: <repo>\cache\t3d)

DLL protocol: one JSON request per line -> one JSON reply per line
  {"id":1,"cmd":"ping"}  ->  {"id":1,"ok":true,"result":"pong","editor_ready":true}
Each tool returns the raw JSON reply of the DLL (text), or a clear error message if the DevKit does not answer.
"""
import itertools
import json
import os
import re
import socket
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import t3d_graph  # noqa: E402  (tools/t3d_graph.py)
import t3d_write  # noqa: E402  (tools/t3d_write.py)

try:                                   # mcp 1.x
    from mcp.server.fastmcp import FastMCP
except ImportError:                    # mcp 2.x: FastMCP renamed MCPServer
    from mcp.server.mcpserver import MCPServer as FastMCP

HOST, PORT = "127.0.0.1", 9877
_ids = itertools.count(1)

mcp = FastMCP("devkit", instructions=(
    "Drives the ARK: Survival Evolved DevKit (UE 4.5.1) through the DevKitApi plugin. "
    "The DevKit must be open; start with devkit_ping (editor_ready=false = still loading). "
    "Asset paths are Unreal paths: /Game/<folder>/<Asset>.<Asset>; vanilla content under /Game/PrimalEarth/ is read-only. "
    "Every mod lives in its own folder /Game/Mods/<ModName>/ and writes are only accepted under the roots listed in "
    "DevKitApi_whitelist.txt next to the plugin DLL (a refused write says 'whitelist': ask the user to add the mod root "
    "and restart the DevKit). Workflow: load_asset -> duplicate_asset into /Game/Mods/<ModName>/ -> get/set_property -> "
    "compile_blueprint -> save_package; test in PIE with 'cheat summon <Asset>_C'. Never compile while PIE is running. "
    "Debug tools during PIE: devkit_screenshot (see the game), devkit_spy (which Blueprint functions run), devkit_trace "
    "(node by node), devkit_native_spy (game C++ functions), devkit_call_function (call a game function; dry_run first). "
    "Spies and tracer must always be stopped. See CLAUDE.md in the repository for the full rules and the crash list."
))


def _send(payload: dict, timeout: float = 60.0) -> str:
    payload = dict(payload)
    payload.setdefault("id", next(_ids))
    line = json.dumps(payload, ensure_ascii=False) + "\n"
    try:
        with socket.create_connection((HOST, PORT), timeout=timeout) as s:
            s.sendall(line.encode("utf-8"))
            buf = b""
            while b"\n" not in buf:
                chunk = s.recv(1 << 16)
                if not chunk:
                    break
                buf += chunk
    except ConnectionRefusedError:
        return json.dumps({"ok": False, "error": f"connection refused on {HOST}:{PORT}: the DevKit is not running or the DevKitApi plugin is not loaded"})
    except socket.timeout:
        return json.dumps({"ok": False, "error": "timeout: socket open but no reply (editor main thread busy?)"})
    except OSError as e:
        return json.dumps({"ok": False, "error": f"socket error: {e}"})
    return buf.decode("utf-8", "replace").strip()


@mcp.tool()
def devkit_ping() -> str:
    """Pings the DevKitApi plugin. Returns pong + editor_ready (true when GEditor exists and the editor has finished starting)."""
    return _send({"cmd": "ping"})


@mcp.tool()
def devkit_editor_ready() -> str:
    """Tells whether the editor is ready (runs on the editor main thread, proves that the command queue works)."""
    return _send({"cmd": "editor_ready"})


@mcp.tool()
def devkit_log(text: str) -> str:
    """Writes a line '[DevKitApi] <text>' to the DevKit Output Log (category LogDevKitApi)."""
    return _send({"cmd": "log", "text": text})


@mcp.tool()
def devkit_exec(command: str, to_log: bool = True, world_path: str = "") -> str:
    """Runs an editor console command (UUnrealEdEngine::Exec), e.g. 'DumpConsoleCommands', 'obj list class=Blueprint', 'stat unit'.
    Returns handled (bool) and the captured text output (truncated to 64 KB). to_log=true also copies the output to the Output Log.
    world_path (optional) = path of a specific UWorld, e.g. the PIE world '/Game/Maps/UEDPIE_0_TheIsland.TheIsland' (found with
    'obj list class=World'), for commands that act on a world during a Play In Editor session: 'ke * MyEvent' (calls
    the event/function MyEvent on every actor), 'summon X_C'... Without world_path: GWorld (= the EDITOR world, even during PIE)."""
    req = {"cmd": "exec", "command": command, "to_log": to_log}
    if world_path:
        req["world_path"] = world_path
    return _send(req)


@mcp.tool()
def devkit_find_object(path: str, class_name: str = "") -> str:
    """Looks up an ALREADY LOADED object by full path (StaticFindObject), e.g. '/Script/Engine.Actor' or
    '/Game/PrimalEarth/CoreBlueprints/Items/PrimalItemResource_Wood.PrimalItemResource_Wood_C'.
    class_name (optional) = class path to filter on, e.g. '/Script/CoreUObject.Class'. Returns found, path, class, name, flags."""
    req = {"cmd": "find_object", "path": path}
    if class_name:
        req["class"] = class_name
    return _send(req)


@mcp.tool()
def devkit_load_asset(path: str) -> str:
    """Loads an asset from disk if needed (StaticLoadObject) then returns its info, e.g.
    '/Game/Mods/DevKitApiTest/MyBlueprint.MyBlueprint' or '/Game/PrimalEarth/Dinos/Dodo/Dodo_Character_BP.Dodo_Character_BP'."""
    # the DLL waits up to timeout_ms (default 600 s for load_asset); the socket waits a bit longer
    return _send({"cmd": "load_asset", "path": path, "timeout_ms": 600000}, timeout=620.0)


@mcp.tool()
def devkit_get_property(object_path: str, property_name: str, index: int = 0, cdo: bool = True) -> str:
    """Reads a UPROPERTY through reflection (UProperty::ExportText_InContainer). object_path = asset or class;
    cdo=true (default): if it is a UClass or a Blueprint, the value is read on the Class Default Object (the 'defaults').
    Returns value (text in ImportText/ExportText format), type, array_dim, offset, size."""
    return _send({"cmd": "get_property", "object": object_path, "property": property_name, "index": index, "cdo": cdo})


@mcp.tool()
def devkit_set_property(object_path: str, property_name: str, value: str, index: int = 0, cdo: bool = True) -> str:
    """Writes a UPROPERTY (UProperty::ImportText) then PostEditChange + MarkPackageDirty. value in UE text format
    (e.g. '3.5', 'True', 'My text', '(X=1,Y=2,Z=3)'). Does not save: call devkit_save_package afterwards. Returns the value read back."""
    return _send({"cmd": "set_property", "object": object_path, "property": property_name, "value": value, "index": index, "cdo": cdo})


@mcp.tool()
def devkit_save_package(package_or_asset: str) -> str:
    """Saves a package to disk (UEditorEngine::SavePackage). Accepts a package path '/Game/Mods/DevKitApiTest/X'
    or an asset path '/Game/Mods/DevKitApiTest/X.X'. WHITELIST: only packages under /Game/Mods/DevKitApiTest/ are accepted (checked in the DLL)."""
    req = {"cmd": "save_package"}
    req["asset" if "." in package_or_asset.rsplit("/", 1)[-1] else "package"] = package_or_asset
    return _send(req, timeout=300.0)


@mcp.tool()
def devkit_duplicate_asset(source_path: str, dest_package: str, dest_name: str = "") -> str:
    """Duplicates an asset (StaticDuplicateObject) into a new package under /Game/Mods/DevKitApiTest/ (DLL whitelist),
    notifies the Asset Registry and marks the package dirty. dest_name default = last segment of dest_package. Does not save."""
    req = {"cmd": "duplicate_asset", "source": source_path, "dest_package": dest_package}
    if dest_name:
        req["dest_name"] = dest_name
    return _send(req, timeout=600.0)


@mcp.tool()
def devkit_create_blueprint(parent_class: str, package: str, name: str = "") -> str:
    """Creates a Blueprint (FKismetEditorUtilities::CreateBlueprint) derived from parent_class (e.g. '/Script/Engine.Actor' or
    '/Game/.../X.X_C') in package under /Game/Mods/DevKitApiTest/ (DLL whitelist). Notifies the Asset Registry + dirty. Does not save."""
    req = {"cmd": "create_blueprint", "parent_class": parent_class, "package": package}
    if name:
        req["name"] = name
    return _send(req, timeout=300.0)


@mcp.tool()
def devkit_compile_blueprint(blueprint_path: str) -> str:
    """Compiles a Blueprint (FKismetEditorUtilities::CompileBlueprint) and returns its status (UpToDate / Error /
    UpToDateWithWarnings...), errors, warnings and messages [{severity, text}] = the LogBlueprint lines '[compiler X] ...'
    of the Kismet compiler captured during compilation (each message names the faulty node)."""
    return _send({"cmd": "compile_blueprint", "blueprint": blueprint_path}, timeout=300.0)


# ---------------------------------------------------------------------------------------------------------
# Phase 4 WRITING (DLL: add_variable / remove_variable / add_function / remove_graph / paste_t3d / link_pins / list_nodes)
# Everything outside /Game/Mods/DevKitApiTest/ is refused by the DLL (whitelist checked on the Blueprint's real package).
# ---------------------------------------------------------------------------------------------------------
def _pin_type_args(type_str: str, prefix: str = "") -> dict:
    d = t3d_write.parse_type(type_str)
    out = {prefix + "category": d["category"], prefix + "is_array": d["is_array"], prefix + "is_reference": d["is_reference"]}
    if d.get("sub_object"):
        out[prefix + "sub_object"] = d["sub_object"]
    if d.get("sub_category"):
        out[prefix + "sub_category"] = d["sub_category"]
    return out


def _parse_pin_list(s: str) -> list:
    """'Count:int, Target:object:/Script/Engine.Actor, Items:object:/Script/Engine.Actor[]' -> [(name, type)]"""
    res = []
    for part in [p.strip() for p in (s or "").split(",") if p.strip()]:
        name, _, typ = part.partition(":")
        if not typ:
            raise ValueError("pin without type: " + part)
        res.append((name.strip(), typ.strip()))
    return res


@mcp.tool()
def devkit_add_variable(blueprint_path: str, name: str, type: str = "int", default: str = "", replicated: bool = False,
                        rep_notify: str = "", category: str = "", rep_condition: int = -1) -> str:
    """WRITE. Adds a member variable to a Blueprint (FBlueprintEditorUtils::AddMemberVariable, FEdGraphPinType built through
    reflection). type: 'int' 'float' 'bool' 'string' 'name' 'text' 'byte' 'double' | 'object:/Script/Engine.Actor' | 'class:/Script/...'
    | 'struct:/Script/Engine.Actor:BPNetExecParams' | suffix '[]' = array. replicated=true -> CPF_Net; rep_notify='OnRep_X' ->
    RepNotify + CPF_Net; category = display category; rep_condition = ELifetimeCondition (-1 = unchanged).
    Does not save (save_package afterwards). Whitelist /Game/Mods/DevKitApiTest/."""
    req = {"cmd": "add_variable", "blueprint": blueprint_path, "name": name, "replicated": replicated}
    req.update(_pin_type_args(type))
    if default != "":
        req["default"] = default
    if rep_notify:
        req["rep_notify"] = rep_notify
    if category:
        req["var_category"] = category
    if rep_condition >= 0:
        req["rep_condition"] = rep_condition
    return _send(req, timeout=300.0)


@mcp.tool()
def devkit_remove_variable(blueprint_path: str, name: str) -> str:
    """WRITE. Removes a member variable (FBlueprintEditorUtils::RemoveMemberVariable). DLL whitelist."""
    return _send({"cmd": "remove_variable", "blueprint": blueprint_path, "name": name}, timeout=300.0)


@mcp.tool()
def devkit_add_function(blueprint_path: str, name: str, inputs: str = "", outputs: str = "", override: bool = False) -> str:
    """WRITE. Creates a function graph (CreateNewGraph + equivalent of AddFunctionGraph: entry + result, flags
    BlueprintCallable|BlueprintEvent|Public, editable entry). inputs/outputs = 'Name:type, Name2:type' (types as in add_variable).
    override=true: name = function of the parent class to override (e.g. BPServerHandleNetExecCommand) -> entry/result
    generated from the UFunction (inputs/outputs ignored). Returns graph, entry_node, result_node (object names to use
    in the '@<name>' links of devkit_write_graph / devkit_link_pins). DLL whitelist."""
    req = {"cmd": "add_function", "blueprint": blueprint_path, "name": name, "override": override}
    for i, (pn, pt) in enumerate(_parse_pin_list(inputs)):
        req["in%d_name" % i] = pn
        req.update(_pin_type_args(pt, "in%d_" % i))
    for i, (pn, pt) in enumerate(_parse_pin_list(outputs)):
        req["out%d_name" % i] = pn
        req.update(_pin_type_args(pt, "out%d_" % i))
    return _send(req, timeout=300.0)


@mcp.tool()
def devkit_remove_graph(blueprint_path: str, graph: str) -> str:
    """WRITE. Removes a function/macro graph (FBlueprintEditorUtils::RemoveGraph). Refuses ubergraph pages. DLL whitelist."""
    return _send({"cmd": "remove_graph", "blueprint": blueprint_path, "graph": graph}, timeout=300.0)


@mcp.tool()
def devkit_list_nodes(blueprint_path: str, graph: str) -> str:
    """READ. Lists the nodes of a graph (object name, class, position, pins: name, direction, type, link count, default).
    graph = name ('EventGraph', 'MyFunction') or full object path. Lighter than a T3D export; used to check a paste."""
    return _send({"cmd": "list_nodes", "blueprint": blueprint_path, "graph": graph}, timeout=120.0)


@mcp.tool()
def devkit_paste_t3d(blueprint_path: str, graph: str, t3d: str, reconstruct: bool = True, offset_x: int = 0, offset_y: int = 0) -> str:
    """WRITE. Pastes 'clipboard' T3D (blocks 'Begin Object Class=K2Node_... Name=...' at level 0, nested EdGraphPin pins,
    format of FEdGraphUtilities::ExportNodesToText) into a graph: ImportNodesFromText + CreateNewGuid + PostPasteNode
    (+ ReconstructNode on each K2Node if reconstruct=true: the engine regenerates the pins from the function/variable/struct,
    keeping links and defaults by name). Links to nodes absent from the T3D are broken by the engine -> devkit_link_pins.
    Returns the created nodes (object name, class, pin count) and the import log. DLL whitelist."""
    return _send({"cmd": "paste_t3d", "blueprint": blueprint_path, "graph": graph, "t3d": t3d, "reconstruct": reconstruct,
                  "offset_x": offset_x, "offset_y": offset_y}, timeout=300.0)


@mcp.tool()
def devkit_link_pins(blueprint_path: str, graph: str, from_node: str, from_pin: str, to_node: str, to_pin: str, force: bool = False) -> str:
    """WRITE. Links two pins by node OBJECT NAME (e.g. 'K2Node_FunctionEntry_0', or the name returned by paste/write_graph)
    and PIN NAME ('then', 'execute', 'ReturnValue'...). UEdGraphSchema_K2::TryCreateConnection (checks types, replaces an existing
    exec link); force=true = UEdGraphPin::MakeLinkTo without validation. DLL whitelist."""
    return _send({"cmd": "link_pins", "blueprint": blueprint_path, "graph": graph, "from": from_node, "from_pin": from_pin,
                  "to": to_node, "to_pin": to_pin, "force": force}, timeout=120.0)


@mcp.tool()
def devkit_set_pin_default(blueprint_path: str, graph: str, node: str, pin: str, value: str = "", object_path: str = "") -> str:
    """WRITE. Default value of a pin of an EXISTING node (e.g. ReturnValue of the K2Node_FunctionResult created by add_function):
    value (text, UEdGraphSchema_K2::TrySetDefaultValue) or object_path (object/class pin, TrySetDefaultObject). DLL whitelist."""
    req = {"cmd": "set_pin_default", "blueprint": blueprint_path, "graph": graph, "node": node, "pin": pin}
    if object_path:
        req["object"] = object_path
    else:
        req["value"] = value
    return _send(req, timeout=120.0)


@mcp.tool()
def devkit_pie(action: str = "start", at_player_start: bool = True) -> str:
    """PIE. action='start': requests a Play In Editor session on the open map (UEditorEngine::RequestPlaySession, new
    window, started on the next tick); 'stop': RequestEndPlayMap; 'world': returns the path of the current PIE world
    (obj list class=World, name UEDPIE_*) to pass to devkit_exec(world_path) / devkit_console_command."""
    if action == "world":
        out = _exec("obj list class=World")
        worlds = re.findall(r"World (\S*UEDPIE_\d+_\S+)", out)
        return json.dumps({"ok": bool(worlds), "pie_worlds": worlds})
    return _send({"cmd": "pie_start" if action == "start" else "pie_stop", "at_player_start": at_player_start}, timeout=60.0)


@mcp.tool()
def devkit_console_command(world_path: str, command: str) -> str:
    """PIE. Runs a console command AS THE PLAYER (APlayerController::ConsoleCommand of the 1st PlayerController of the given world,
    ARK's 'cheat' prefix included), e.g. world_path=<PIE world> command='cheat summon BP_X_C'. Returns the output."""
    return _send({"cmd": "console_command", "world_path": world_path, "command": command}, timeout=120.0)


@mcp.tool()
def devkit_write_graph(blueprint_path: str, graph: str, spec_json: str, reconstruct: bool = True) -> str:
    """WRITE. Writes a batch of nodes + links into a graph from a compact JSON spec (see tools/t3d_write.py):
    {"nodes":[{"id":"ev","type":"custom_event","name":"Ping","params":[["Count","int"]],"net":"server"},
              {"id":"c","type":"call","class":"/Script/Engine.KismetSystemLibrary","function":"PrintString","static":true,
               "defaults":{"InString":"hi"},"pos":[400,0]}, {"id":"g","type":"var_get","name":"N","vtype":"int"},
              {"id":"s","type":"var_set",...}, {"id":"b","type":"branch"}, {"id":"me","type":"self"},
              {"id":"k","type":"cast","target":"/Script/Engine.PlayerController"},
              {"id":"m","type":"make_struct","struct":"/Script/Engine.Actor:BPNetExecParams","fields":[["IntParam1","int"]]},
              {"id":"e","type":"event","class":"/Script/Engine.Actor","function":"ReceiveBeginPlay"}, {"id":"q","type":"sequence","outputs":2}],
     "links":[["ev","then","c","execute"], ["@K2Node_FunctionEntry_0","then","b","execute"], ["b","then","@K2Node_FunctionResult_0","execute"]]}
    Generates the T3D (t3d_write.GraphBuilder), pastes it (paste_t3d), then makes the '@<ObjectName>' links to nodes already
    present (function entry/result) with link_pins. Returns ids -> object names, result of the paste and of the external links."""
    try:
        g = t3d_write.GraphBuilder.from_spec(spec_json)
        text = g.t3d()
    except (ValueError, KeyError, json.JSONDecodeError) as e:
        return json.dumps({"ok": False, "error": "invalid spec: %s" % e})
    names = g.obj_names()
    raw = _send({"cmd": "paste_t3d", "blueprint": blueprint_path, "graph": graph, "t3d": text, "reconstruct": reconstruct}, timeout=300.0)
    try:
        pasted = json.loads(raw)
    except json.JSONDecodeError:
        return json.dumps({"ok": False, "error": "unreadable paste reply: " + raw[:300]})
    result = {"ok": bool(pasted.get("ok")), "names": names, "t3d_chars": len(text), "paste": pasted.get("result") or pasted.get("error"), "links": []}
    if not pasted.get("ok"):
        return json.dumps(result, ensure_ascii=False)
    for a, apin, b, bpin in g.external_links:
        na = a[1:] if a.startswith("@") else names.get(a, a)
        nb = b[1:] if b.startswith("@") else names.get(b, b)
        r = _send({"cmd": "link_pins", "blueprint": blueprint_path, "graph": graph, "from": na, "from_pin": apin, "to": nb, "to_pin": bpin}, timeout=120.0)
        try:
            rj = json.loads(r)
        except json.JSONDecodeError:
            rj = {"ok": False, "error": r[:200]}
        result["links"].append({"from": "%s.%s" % (na, apin), "to": "%s.%s" % (nb, bpin), "ok": rj.get("ok"), "detail": rj.get("result") or rj.get("error")})
        result["ok"] = result["ok"] and bool(rj.get("ok"))
    return json.dumps(result, ensure_ascii=False)


@mcp.tool()
def devkit_add_component(blueprint_path: str, component_class: str, name: str) -> str:
    """Adds a component to the SimpleConstructionScript of an actor Blueprint (USimpleConstructionScript::CreateNode + AddNode,
    then MarkBlueprintAsStructurallyModified). component_class e.g. '/Script/Engine.StaticMeshComponent'. Compile afterwards."""
    return _send({"cmd": "add_component", "blueprint": blueprint_path, "component_class": component_class, "name": name}, timeout=300.0)


# ---------------------------------------------------------------------------------------------------------
# Read-only, Python side (no new DLL command): obj export T3D via exec -> t3d_graph.py
# ---------------------------------------------------------------------------------------------------------
REPO_ROOT = Path(__file__).resolve().parent.parent
CACHE_DIR = Path(os.environ.get("DEVKITAPI_CACHE") or (REPO_ROOT / "cache" / "t3d"))
OUT_ROOT = Path(os.environ.get("DEVKITAPI_OUT_ROOT") or REPO_ROOT)   # only root allowed for out_file
DEFAULT_MAX_INLINE = 60000


class ReadError(Exception):
    pass


def _exec(command: str, timeout: float = 300.0) -> str:
    """DLL exec without echo in the Output Log; returns the captured output, raises ReadError if the DLL says no"""
    raw = _send({"cmd": "exec", "command": command, "to_log": False}, timeout=timeout)
    try:
        r = json.loads(raw)
    except json.JSONDecodeError:
        raise ReadError("unreadable DLL reply: " + raw[:300])
    if not r.get("ok"):
        raise ReadError(r.get("error", raw[:300]))
    return (r.get("result") or {}).get("output", "")


def _safe_name(object_path: str) -> str:
    """short unique file name: 8 hash chars + end of the path (Windows MAX_PATH limit = 260 chars in total)"""
    import hashlib
    h = hashlib.md5(object_path.encode("utf-8")).hexdigest()[:8]
    tail = re.sub(r"[^A-Za-z0-9_.-]+", "_", object_path.strip("/").split("/")[-1])[-70:]
    return h + "_" + tail


def _export(object_path: str, tag: str = "") -> Path:
    """obj export type=Object -> T3D file in the cache (written by the editor). Raises ReadError if nothing is produced."""
    d = CACHE_DIR / (tag or "misc")
    d.mkdir(parents=True, exist_ok=True)
    f = d / (_safe_name(object_path) + ".t3d")
    if f.exists():
        f.unlink()
    out = _exec("obj export type=Object name=%s file=%s" % (object_path, f))
    if not f.exists():
        raise ReadError("obj export produced nothing for %s (object not loaded? wrong path?): %s"
                        % (object_path, out.strip()[:300] or "no output"))
    return f


def _objdump(object_path: str) -> dict:
    """obj dump -> {prop: value | [values]} (truncated by the editor to 100 elements/array and 64 KB: use = headers)"""
    out = _exec("obj dump " + object_path)
    if "Property dump for object" not in out:
        raise ReadError("obj dump failed for %s: %s" % (object_path, out.strip()[:300]))
    props = {}
    for line in out.splitlines():
        m = re.match(r"^\s{2}([A-Za-z_]\w*)(?:\((\d+)\))?=(.*)$", line)
        if not m:
            continue
        k, idx, v = m.group(1), m.group(2), m.group(3)
        if idx is not None:
            props.setdefault(k, []).append(v)
        else:
            props[k] = v
    return props


def _devkit_root() -> Path:
    """DevKit install folder: ARK_DEVKIT_ROOT if set, otherwise deduced from the running UE4Editor.exe
    (<DevKit>\\Engine\\Binaries\\Win64\\UE4Editor.exe -> <DevKit>)."""
    env = os.environ.get("ARK_DEVKIT_ROOT")
    if env:
        return Path(env)
    try:
        import subprocess
        out = subprocess.run(["powershell", "-NoProfile", "-Command",
                              "(Get-Process UE4Editor -ErrorAction SilentlyContinue | Select-Object -First 1).Path"],
                             capture_output=True, text=True, timeout=15).stdout.strip()
        if out:
            return Path(out).parents[3]
    except Exception:
        pass
    return Path(".")


class _LogFile:
    """Path of ShooterGame.log, resolved lazily (the DevKit may start after this server)."""
    def _p(self) -> Path:
        return _devkit_root() / "Projects" / "ShooterGame" / "Saved" / "Logs" / "ShooterGame.log"

    def exists(self) -> bool:
        return self._p().exists()

    def __fspath__(self) -> str:
        return str(self._p())


LOG_FILE = _LogFile()
RE_LOGPREFIX = re.compile(r"^\[[^\]]*\]\[\s*\d+\]LogDevKitApi:\s?")


def _objdump_full(object_path: str) -> dict:
    """FULL obj dump: the DLL reply is cut at 64 KB, the Output Log is not -> the dump is framed by two
    markers (devkit_log), FLUSHLOG is forced, then ShooterGame.log is read back. Arrays > 100 elements stay cut
    by the editor itself ('... N more elements'): reported in truncated_arrays. Fallback = DLL reply if the log
    is not readable."""
    tag = "%d_%d" % (int(time.time() * 1000), next(_ids))
    _send({"cmd": "log", "text": "READOBJ BEGIN " + tag})
    resp = _send({"cmd": "exec", "command": "obj dump " + object_path, "to_log": True}, timeout=300.0)
    _send({"cmd": "log", "text": "READOBJ END " + tag})
    _send({"cmd": "exec", "command": "FLUSHLOG", "to_log": False})
    text, source = None, "log"
    for _ in range(120):                       # up to 30 s: the log flush can be slow when the editor is busy
        if LOG_FILE.exists():
            with open(LOG_FILE, "rb") as f:    # read only the end of the file (the log grows by several MB per session)
                f.seek(0, os.SEEK_END)
                size = f.tell()
                f.seek(max(0, size - 8_000_000))
                data = f.read().decode("utf-8", "replace")
            b, e = data.rfind("READOBJ BEGIN " + tag), data.rfind("READOBJ END " + tag)
            if b != -1 and e > b:
                text = data[b:e]
                break
        time.sleep(0.25)
    if text is None:
        try:
            r = json.loads(resp)
        except json.JSONDecodeError:
            raise ReadError("obj dump: unreadable reply for " + object_path)
        if not r.get("ok"):
            raise ReadError("obj dump failed for %s: %s" % (object_path, r.get("error", "")))
        text, source = (r.get("result") or {}).get("output", ""), "response(truncated 64 KB)"
    if "Property dump for object" not in text:
        raise ReadError("obj dump failed for %s: %s" % (object_path, text.strip()[-300:]))
    props, trunc, last = {}, [], None
    for line in text.splitlines():
        line = RE_LOGPREFIX.sub("", line)
        m = re.match(r"^\s*([A-Za-z_]\w*)(?:\((\d+)\))?=(.*)$", line)
        if m:
            k, idx, v = m.group(1), m.group(2), m.group(3)
            if idx is not None:
                props.setdefault(k, {})[int(idx)] = v
            else:
                props[k] = v
            last = k
            continue
        m = re.match(r"^\s*\.\.\.\s*(\d+) more elements", line)
        if m and last:
            trunc.append("%s (+%s)" % (last, m.group(1)))
    return {"props": props, "truncated_arrays": trunc, "source": source}


def _merged_obj(object_path: str, tag: str):
    """T3D (full arrays but some properties not exported: transient/config...) + full obj dump
    (all properties, arrays cut at 100). The T3D wins when it has the property."""
    f = _export(object_path, tag)
    obj = t3d_graph.first(t3d_graph.parse(f))
    dump = _objdump_full(object_path)
    added = 0
    for k, v in dump["props"].items():
        if k not in obj.props:
            obj.props[k] = v
            added += 1
    t3d_arrays = {k for k, v in t3d_graph.first(t3d_graph.parse(f)).props.items() if isinstance(v, dict)}
    # arrays cut at 100 by obj dump AND absent from the T3D -> completed by get_property (ExportText of the whole array)
    completed, still_truncated = [], []
    for t in dump["truncated_arrays"]:
        k = t.split(" ")[0]
        if k in t3d_arrays:
            continue
        try:
            r = json.loads(_send({"cmd": "get_property", "object": object_path, "property": k, "index": 0, "cdo": False}, timeout=120.0))
            val = (r.get("result") or {}).get("value", "") if r.get("ok") else ""
        except json.JSONDecodeError:
            val = ""
        if val.startswith("(") and val.endswith(")"):
            elems = _split_top(val[1:-1])
            obj.props[k] = {i: e for i, e in enumerate(elems)}
            completed.append("%s (%d)" % (k, len(elems)))
        else:
            still_truncated.append(t)
    info = {"t3d_file": str(f), "dump_source": dump["source"], "props_from_dump_only": added,
            "arrays_completed_by_get_property": completed, "truncated_arrays": still_truncated}
    return obj, info


def _split_top(s: str):
    """splits 'a,b,(c,d),"e,f"' on level-0 commas (parentheses and quotes respected)"""
    out, cur, depth, inq = [], "", 0, False
    for ch in s:
        if ch == '"':
            inq = not inq
        if not inq:
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            elif ch == "," and depth == 0:
                out.append(cur)
                cur = ""
                continue
        cur += ch
    if cur or out:
        out.append(cur)
    return out


def _split_asset(path: str):
    """'/Game/A/B.B' | '/Game/A/B' | '/Game/A/B.B_C' -> (package, name, asset path)"""
    path = path.strip()
    if path.startswith("Blueprint'") or path.startswith("BlueprintGeneratedClass'"):
        path = path.split("'", 1)[1].rstrip("'")
    pkg, _, obj = path.rpartition(".")
    if not pkg or "/" in obj:
        pkg, obj = path, path.rsplit("/", 1)[-1]
    if obj.endswith("_C") and obj[:-2] == pkg.rsplit("/", 1)[-1]:
        obj = obj[:-2]
    return pkg, obj, "%s.%s" % (pkg, obj)


def _ref_path(value: str) -> str:
    """Class'/Script/X.Y' | BlueprintGeneratedClass'"/Game/A.B_C"' -> /Script/X.Y"""
    m = re.search(r"'\"?([^'\"]+)\"?'", value or "")
    return m.group(1) if m else ""


def _parent_cdo(parent_class_value: str) -> str:
    p = _ref_path(parent_class_value)
    if not p:
        return ""
    pkg, _, cls = p.rpartition(".")
    return "%s.Default__%s" % (pkg, cls)


def _finish(result: dict, out_file: str, max_inline: int, stem: str) -> str:
    """returns the JSON inline if it is small, otherwise writes it (out_file under OUT_ROOT = the repository, or cache) and returns a summary"""
    text = json.dumps(result, ensure_ascii=False, indent=1)
    target = None
    if out_file:
        target = Path(out_file)
        try:
            target.resolve().relative_to(OUT_ROOT.resolve())
        except ValueError:
            return json.dumps({"ok": False, "error": "out_file must be under %s" % OUT_ROOT})
    elif len(text) > max_inline:
        target = CACHE_DIR / "json" / ("%s_%d.json" % (stem, int(time.time())))
    if target is None:
        return text
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding="utf-8")
    summary = {k: v for k, v in result.items() if k in ("ok", "object", "blueprint", "parent", "summary")}
    summary.update({"written": str(target), "bytes": len(text),
                    "note": "full result written to the file (too big for an inline reply, or out_file requested)"})
    return json.dumps(summary, ensure_ascii=False, indent=1)


@mcp.tool()
def devkit_read_object(path: str, diff_against: str = "", out_file: str = "", max_inline: int = DEFAULT_MAX_INLINE) -> str:
    """READ ONLY. Exports a loaded object (CDO, component, graph, SCS...) as full T3D via 'obj export type=Object'
    (no truncation, unlike 'obj dump': 100 elements/array, 64 KB) and returns it as JSON
    {class, name, props, subobjects}. path = full object path, e.g. '/Game/Mods/X/BP.Default__BP_C' (CDO) or
    '/Game/Mods/X/BP.BP_C:SimpleConstructionScript_0'. diff_against = 2nd object (e.g. CDO of the parent) -> adds
    diff {only_a (child only), only_b (parent only), changed {a,b}} on the flattened properties 'Sub/Prop(i)'.
    Big results: written to out_file (under OUT_ROOT = the repository) or to the cache, reply = summary + path.
    Never writes to assets; the only file produced is the T3D/JSON under <repo>/cache."""
    try:
        obj, info = _merged_obj(path, "objects")
        result = {"ok": True, "object": path, "sources": info, "data": t3d_graph.obj_to_dict(obj)}
        if diff_against:
            obj2, info2 = _merged_obj(diff_against, "objects")
            d = t3d_graph.diff(obj, obj2)
            result["diff_against"] = diff_against
            result["diff_sources"] = info2
            result["diff"] = d
            result["summary"] = {"only_a": len(d["only_a"]), "only_b": len(d["only_b"]), "changed": len(d["changed"])}
        return _finish(result, out_file, max_inline, _safe_name(path))
    except ReadError as e:
        return json.dumps({"ok": False, "error": str(e)})


@mcp.tool()
def devkit_read_blueprint(path: str, graph: str = "", format: str = "pseudo", include_cdo: bool = True,
                          include_components: bool = True, out_file: str = "", max_inline: int = DEFAULT_MAX_INLINE) -> str:
    """READ ONLY. Rebuilds a whole Blueprint without touching the asset: parent, variables (NewVariables),
    SimpleConstructionScript components (+ overridden properties of the templates), CDO overrides compared with the
    parent's CDO, and ALL graphs (Ubergraph/Function/Macro/Delegate) exported as T3D via 'obj export' then
    decoded by t3d_graph.py: nodes, pins, links, default values.
    path = '/Game/Mods/X/BP.BP' (or '/Game/Mods/X/BP', or the class '..._C'). The asset is loaded if needed (load_asset).
    graph = output only one graph (exact name, e.g. 'ProcessMessage'). format = 'pseudo' (text pseudo-code, default)
    | 'json' (nodes/pins/links) | 'both'. Big results (e.g. 400 nodes): written to out_file (under OUT_ROOT = the repository)
    or to the cache, reply = summary + path of the file to read next."""
    fmt = format.lower().strip()
    if fmt not in ("pseudo", "json", "both"):
        return json.dumps({"ok": False, "error": "format must be pseudo | json | both"})
    try:
        pkg, name, asset = _split_asset(path)
        loaded = json.loads(_send({"cmd": "load_asset", "path": asset, "timeout_ms": 600000}, timeout=620.0))
        if not loaded.get("ok") or not (loaded.get("result") or {}).get("found"):
            raise ReadError("asset not found: %s (%s)" % (asset, loaded.get("error", "")))
        bp = _objdump(asset)
        parent_class = bp.get("ParentClass", "")
        gen_class = _ref_path(bp.get("GeneratedClass", "")) or "%s.%s_C" % (pkg, name)
        result = {"ok": True, "blueprint": asset, "class": (loaded.get("result") or {}).get("class"),
                  "parent": _ref_path(parent_class), "generated_class": gen_class,
                  "status": bp.get("Status", ""), "variables": [], "graphs": [], "components": [], "notes": []}

        # --- variables ---
        for v in bp.get("NewVariables", []) if isinstance(bp.get("NewVariables"), list) else []:
            s = t3d_graph.parse_struct(v)
            vt = t3d_graph.parse_struct(s.get("VarType", "()"))
            result["variables"].append({
                "name": t3d_graph.unq(s.get("VarName", "?")),
                "category": t3d_graph.unq(vt.get("PinCategory", "")),
                "sub": t3d_graph.short(vt.get("PinSubCategoryObject", "") or vt.get("PinSubCategory", "")).strip('"'),
                "array": vt.get("bIsArray") == "True",
                "default": t3d_graph.unq(s.get("DefaultValue", "")),
                "editable_category": t3d_graph.unq(s.get("Category", "")),
                "rep_condition": s.get("RepCondition", ""),
            })
        if len(bp.get("NewVariables", []) if isinstance(bp.get("NewVariables"), list) else []) >= 100:
            result["notes"].append("NewVariables truncated to 100 by obj dump")

        # --- graphs ---
        kinds = (("UbergraphPages", "ubergraph"), ("FunctionGraphs", "function"), ("MacroGraphs", "macro"),
                 ("DelegateSignatureGraphs", "delegate"))
        wanted = []
        for key, kind in kinds:
            vals = bp.get(key, [])
            for v in (vals if isinstance(vals, list) else [vals]):
                gp = _ref_path(v)
                if gp:
                    wanted.append((kind, gp))
        for key in ("EventGraphs", "IntermediateGeneratedGraphs"):
            vals = bp.get(key, [])
            names = [_ref_path(v).split(":")[-1] for v in (vals if isinstance(vals, list) else [vals]) if _ref_path(v)]
            if names:
                result["notes"].append("%s (sub-graphs listed, contained in the ubergraph): %s" % (key, ", ".join(names)))
        if graph:
            wanted = [(k, gp) for k, gp in wanted if gp.split(":")[-1] == graph]
            if not wanted:
                raise ReadError("graph '%s' not found; graphs: %s" % (graph, ", ".join(gp.split(":")[-1] for _, gp in wanted)))
        for kind, gp in wanted:
            f = _export(gp, "graphs/" + _safe_name(asset))
            g = t3d_graph.Graph(t3d_graph.parse(f))
            entry = {"name": g.name, "kind": kind, "node_count": len(g.nodes), "t3d_file": str(f)}
            broken = g.broken_links()
            if broken:
                entry["broken_links"] = broken
            if fmt in ("pseudo", "both"):
                entry["pseudo"] = t3d_graph.pseudo(g)
            if fmt in ("json", "both"):
                entry["nodes"] = t3d_graph.graph_to_dict(g)["nodes"]
            result["graphs"].append(entry)

        # --- components (SCS) ---
        scs = _ref_path(bp.get("SimpleConstructionScript", ""))
        if include_components and scs:
            f = _export(scs, "scs")
            scs_obj = t3d_graph.first(t3d_graph.parse(f))
            nodes = {}
            for cn, co in scs_obj.children.items():
                if not cn.startswith("SCS_Node"):
                    continue
                tpl = _ref_path(co.get("ComponentTemplate", ""))
                nodes[cn] = {"scs_node": cn, "variable": t3d_graph.unq(co.get("VariableName", "")),
                             "class": (co.get("ComponentTemplate", "").split("'", 1)[0]),
                             "template": ("%s.%s" % (pkg, tpl) if tpl and not tpl.startswith("/") else tpl),
                             "parent_scs_node": None,
                             "children": [c.split("'")[-2].strip('"').split(".")[-1] for c in co.arr("ChildNodes")]}
            for n in nodes.values():
                for ch in n["children"]:
                    if ch in nodes:
                        nodes[ch]["parent_scs_node"] = n["scs_node"]
            roots = [c.split("'")[-2].strip('"').split(".")[-1] for c in scs_obj.arr("RootNodes")]
            for n in nodes.values():
                n["root"] = n["scs_node"] in roots
                if n["template"]:
                    try:
                        ft = _export(n["template"], "templates")
                        n["template_props"] = t3d_graph.obj_to_dict(t3d_graph.first(t3d_graph.parse(ft)))["props"]
                    except ReadError as e:
                        n["template_props"] = {"_error": str(e)}
            result["components"] = list(nodes.values())

        # --- CDO overrides vs parent ---
        if include_cdo:
            cdo = "%s.Default__%s_C" % (pkg, name)
            pcdo = _parent_cdo(parent_class)
            try:
                cobj, cinfo = _merged_obj(cdo, "cdo")
                if pcdo:
                    pobj, pinfo = _merged_obj(pcdo, "cdo")
                    d = t3d_graph.diff(cobj, pobj)
                    result["cdo_overrides"] = {"cdo": cdo, "parent_cdo": pcdo, "changed": d["changed"],
                                               "only_child": d["only_a"], "only_parent": d["only_b"],
                                               "sources": {"child": cinfo, "parent": pinfo}}
                else:
                    result["cdo_overrides"] = {"cdo": cdo, "props": t3d_graph.obj_to_dict(cobj)["props"], "sources": cinfo}
            except ReadError as e:
                result["cdo_overrides"] = {"_error": str(e)}
            result["notes"].append("cdo_overrides = child/parent diff on T3D (full arrays) merged with the full obj dump "
                                   "read back from the Output Log (all properties); only_parent = values present "
                                   "on the parent only (often inherited and not re-exported, read with care)")

        result["summary"] = {"variables": len(result["variables"]),
                             "graphs": {g["name"]: g["node_count"] for g in result["graphs"]},
                             "components": [c["variable"] for c in result["components"]],
                             "cdo_changed": len((result.get("cdo_overrides") or {}).get("changed", {}) or {}),
                             "cdo_only_child": len((result.get("cdo_overrides") or {}).get("only_child", {}) or {})}
        return _finish(result, out_file, max_inline, _safe_name(asset))
    except ReadError as e:
        return json.dumps({"ok": False, "error": str(e)})


def _ue_text(v) -> str:
    """Python/JSON value -> Unreal ImportText text (None, True/False, numbers, '(X=1,Y=2)' for a dict, '(a,b)' for a list)."""
    if v is None:
        return "None"
    if isinstance(v, bool):
        return "True" if v else "False"
    if isinstance(v, float):
        return repr(v)
    if isinstance(v, dict):
        return "(" + ",".join(f"{k}={_ue_text(x)}" for k, x in v.items()) + ")"
    if isinstance(v, (list, tuple)):
        return "(" + ",".join(_ue_text(x) for x in v) + ")"
    return str(v)


@mcp.tool()
def devkit_call_function(object_path: str, function: str, args_json: str = "{}", dry_run: bool = False, timeout_s: float = 60.0) -> str:
    """CALLS a game function (native or Blueprint UFunction) on a live object through UObject::ProcessEvent and returns
    'return' (return value) + 'out' {param: value} (output parameters), as Unreal text.
    object_path = a loaded object: actor/component/buff of a PIE world ('/Game/Maps/UEDPIE_1_X.X:PersistentLevel.Dodo_Character_BP_C_0'),
      or a CLASS / Blueprint -> called on its default object (static functions: '/Script/ShooterGame.VictoryCore',
      '/Script/Engine.KismetMathLibrary', '/Script/Engine.KismetSystemLibrary'...).
    args_json = JSON object {ParamName: value} (case-insensitive names; a missing param stays zero/empty). Values use the
      devkit_set_property text format: 5, 3.5, true, "My text", "(X=1,Y=2,Z=3)" (or {"X":1,"Y":2,"Z":3}), an object/class path
      for an object param (e.g. WorldContextObject = an actor of the PIE world), null = None.
    dry_run=true: does NOT call, returns the signature (params: name, type, dir in/out/return). ALWAYS do it before a first call.
    An unknown parameter name or an unreadable value = error WITHOUT calling (the reply lists the signature).
    SAFETY: functions whose name contains save, delete, rename, upload, cook, quit, exit, shutdown, restart, consolecommand,
    execcommand or package are refused by the DLL. A function called out of context can still CRASH the editor (engine assertion,
    not catchable): prefer PIE, never call editor/engine internals you do not understand, save your work first.
    On an actor of the EDITOR world (outside PIE) the call does nothing (world not initialized).
    RPC: calling a 'net server' function on the object of the CLIENT world (UEDPIE_2) sends it to the server, like in game."""
    try:
        args = json.loads(args_json) if args_json.strip() else {}
    except json.JSONDecodeError as e:
        return json.dumps({"ok": False, "error": f"invalid args_json: {e}"})
    if not isinstance(args, dict):
        return json.dumps({"ok": False, "error": "args_json must be a JSON object {param: value}"})
    req = {"cmd": "call_function", "object": object_path, "function": function, "dry_run": dry_run,
           "timeout_ms": int(timeout_s * 1000)}
    for k, v in args.items():
        req["arg." + str(k)] = _ue_text(v)
    return _send(req, timeout=timeout_s + 10.0)


SHOTS_DIR = REPO_ROOT / "cache" / "shots"


@mcp.tool()
def devkit_screenshot(out_file: str = "", method: str = "auto", max_width: int = 1280, world_path: str = "", crop: bool = True) -> str:
    r"""CAPTURES the game image during a Play In Editor session and writes it to an image file. Then LOOK at the image with
    the Read tool on the 'file' path of the reply. A PIE session must be running (started by the user); no PIE = clear error.
    out_file = .png or .bmp path under DEVKITAPI_OUT_ROOT (default: <repo>\cache\shots\shot_<date>_<time>.png).
    method: 'auto' (default: game viewport pixels, then a photo of the window if that fails or is black),
      'viewport' (FRenderTarget::ReadPixels: 3D image + Canvas HUD, without Slate/UMG widgets; works with a hidden window),
      'window' (PrintWindow of the window that holds the game = what the user sees, widgets included; cropped to the game
      viewport, crop=false = the whole editor window; the editor window must not be minimized).
    max_width: shrinks the image if wider (0 = real size). world_path: forces a PIE world (default: the first UEDPIE_ world
      that has a viewport, i.e. the CLIENT world).
    Reply: file, width/height, method used, mean_luma (0-255), black (true = black image: conclude NOTHING about the game,
    try the other method), tried (what each method gave).
    Read only: sends nothing into the PIE (no console command, no camera move).
    Speed: the engine PNG encoder freezes the game ~2.5 s for 1016x890, so this tool asks the DLL for a BMP (15 ms) and converts
    it to PNG here with Pillow (pip install pillow). Without Pillow the DLL writes the PNG itself (slower)."""
    if out_file:
        target = Path(out_file)
        try:
            target.resolve().relative_to(OUT_ROOT.resolve())
        except ValueError:
            return json.dumps({"ok": False, "error": "out_file must be under %s" % OUT_ROOT})
        if target.suffix.lower() not in (".png", ".bmp"):
            return json.dumps({"ok": False, "error": "out_file must end with .png or .bmp"})
    else:
        target = SHOTS_DIR / ("shot_%s_%03d.png" % (time.strftime("%Y%m%d_%H%M%S"), int(time.time() * 1000) % 1000))
    req = {"cmd": "screenshot", "out": str(target), "method": method, "max_width": int(max_width), "crop": bool(crop)}
    if world_path:
        req["world"] = world_path
    if target.suffix.lower() != ".png":
        return _send(req, timeout=60.0)
    try:
        from PIL import Image
    except ImportError:
        return _send(req, timeout=60.0)                       # no Pillow: PNG written by the DLL
    tmp = target.with_name(target.stem + "_tmp.bmp")
    req["out"] = str(tmp)
    raw = _send(req, timeout=60.0)
    try:
        reply = json.loads(raw)
        res = reply.get("result") or {}
        if not reply.get("ok") or not Path(res.get("file", "")).is_file():
            return raw
        with Image.open(res["file"]) as im:
            im.convert("RGB").save(target, "PNG", compress_level=6)
        Path(res["file"]).unlink()
        res.update({"file": str(target), "format": "png", "encoder": "pil", "bytes": target.stat().st_size})
        return json.dumps(reply, ensure_ascii=False)
    except Exception as e:                                    # conversion failed: raw reply (BMP kept)
        return json.dumps({"ok": False, "error": "BMP -> PNG conversion failed: %s" % e, "dll_reply": raw})


@mcp.tool()
def devkit_spy(action: str = "read", target: str = "", exclude: str = "", quiet: str = "ReceiveTick;BlueprintUpdateAnimation",
               top: int = 40, recent: int = 60, contains: str = "", reset: bool = False) -> str:
    r"""Blueprint SPY: records which Blueprint functions/events RUN, on which object, how many times, on the 'server'
    (UEDPIE_1) or 'client' (UEDPIE_2) side. Changes no asset and no game code: one pointer per function (UFunction::Func) is
    redirected to a relay of the DLL, then restored.
    action='start': target = path prefix(es) under /Game/ separated by ; (e.g. '/Game/Mods/MyMod/' or
      '/Game/PrimalEarth/CoreBlueprints/Buffs/Buff_X'). The Blueprints must be LOADED (PIE running or asset open).
      exclude = function names not to spy; quiet = counted but kept out of the timeline (default: Tick + anim).
      A new start replaces the previous one.
    action='read': functions (calls per function), never_called (spied but never called: e.g. a BPDeactivated that never
      fires), objects (function + object + world + count + first/last call in s), timeline (last calls in order).
      top/recent = list sizes; contains = filter on the function name; reset=true sets the counters back to zero.
    action='stop': restores every pointer (restored must equal hooked). The data stays readable with 'read'. ALWAYS stop.
    LIMIT: sees what the GAME starts in a Blueprint (events, bUseBP* hooks, RPCs, timers, delegates, keys, ke *,
    call_function), NOT a Blueprint function called by another one inside the graph (use devkit_trace for that).
    Never compile a spied Blueprint while spying (compiling during PIE crashes the editor anyway)."""
    action = action.strip().lower()
    if action == "start":
        req = {"cmd": "spy_start", "target": target, "exclude": exclude, "quiet": quiet}
    elif action == "read":
        req = {"cmd": "spy_read", "top": int(top), "recent": int(recent), "contains": contains, "reset": bool(reset)}
    elif action == "stop":
        req = {"cmd": "spy_stop"}
    else:
        return json.dumps({"ok": False, "error": "action must be start, read or stop"})
    return _send(req, timeout=60.0)


@mcp.tool()
def devkit_trace(action: str = "read", target: str = "", exclude: str = "", quiet: str = "ReceiveTick;BlueprintUpdateAnimation",
                 entries: bool = True, wires: bool = True, max_functions: int = 4096,
                 executions: int = 30, top: int = 40, recent: int = 60, contains: str = "", world: str = "",
                 stubs: bool = False, path_max: int = 60, reset: bool = False) -> str:
    r"""Blueprint graph TRACER: follows a graph NODE BY NODE during a PIE session. The spy (devkit_spy) says WHICH functions
    run; the tracer says, INSIDE the graph, which nodes execute, in which order, on which object, on the 'server' (UEDPIE_1)
    or 'client' (UEDPIE_2) side, how many times, and on which node each execution STOPS (the branch that does not go on).
    Changes no asset and no game code: 4 pointers of the Blueprint opcode table (GNatives) are redirected to relays of the
    DLL, then restored (stop, or when the DevKit closes).
    action='start': target = path prefix(es) under /Game/ separated by ; (e.g. '/Game/Mods/MyMod/'). The Blueprints must
      be LOADED (PIE running or asset open): start again after loading or recompiling a Blueprint.
      exclude = function names not to follow; quiet = counted but not told, with everything they call (default: Tick + anim).
      entries=false / wires=false = fewer relays (coarser split / no pins).
      The reply gives: functions, with_trace_ops, classes_with_debug_data (0 = no node names, only '@0x..' offsets: compile
      the Blueprint OUTSIDE PIE then start again), hooks (the opcodes listened to).
    action='read': executions = the last executions (object, world, function, from = caller, path =
      'NodeA[pin] > NodeB > ...', last_node / last_graph / last_pin = WHERE it stopped, open = still running),
      nodes = counter per node (hits) + last_of (executions that stopped there), calls = entries per function,
      timeline = last raw events. contains = filter (function, object, node); world = 'server' or 'client';
      stubs=true also shows executions without a node; reset=true resets.
      Watch: faults (must stay 0, otherwise the tracer switched itself off), dropped (tables full; bad_offset must stay 0),
      unresolved (nodes left as '@0x..').
    action='stop': restores the pointers (restored = number of hooks, foreign = 0). Data stays readable. ALWAYS stop.
    LIMITS: only Blueprints compiled by THIS DevKit (a cooked mod has no trace opcodes); an event stub (ReceiveBeginPlay...)
    has no node, its nodes are in ExecuteUbergraph_*; pure nodes (no white wire) and the anim graph of an AnimBlueprint are
    not seen; 8192 functions at most per session."""
    action = action.strip().lower()
    if action == "start":
        req = {"cmd": "trace_start", "target": target, "exclude": exclude, "quiet": quiet,
               "entries": bool(entries), "wires": bool(wires), "max_functions": int(max_functions)}
    elif action == "read":
        req = {"cmd": "trace_read", "executions": int(executions), "top": int(top), "recent": int(recent),
               "contains": contains, "world": world, "stubs": bool(stubs), "path_max": int(path_max), "reset": bool(reset)}
    elif action == "stop":
        req = {"cmd": "trace_stop"}
    else:
        return json.dumps({"ok": False, "error": "action must be start, read or stop"})
    return _send(req, timeout=60.0)


@mcp.tool()
def devkit_native_spy(action: str = "read", target: str = "", exclude: str = "", stack: bool = True, detail: int = 200,
                      top: int = 40, recent: int = 60, contains: str = "", reset: bool = False) -> str:
    r"""ENGINE SPY: records which C++ functions OF THE GAME run (module UE4Editor-ShooterGame.dll), how many times, on which
    object (`this`), with which argument values, on which thread, and WHO called them. It only LISTENS: the behaviour of the
    functions is never changed. Use it when a game mechanic resists (which function picks the target, who deals this damage,
    why this move is refused): the user does the action in PIE, then you read what ran. Complements devkit_spy (Blueprints).
    FIRST TIME: build the function table once with `python tools/editor_syms.py build` (reads the DevKit's own
    UE4Editor-ShooterGame.pdb, writes cache/syms_editor.tsv, takes a few seconds). DevKit path: ARK_DEVKIT_ROOT or the
    running editor.
    action='find'  (no DevKit needed): target = patterns separated by ; on Class::Function, wildcards * and ? (e.g.
      'APrimalDinoCharacter::*Target*', 'AShooterWeapon::StartFire'). No wildcard = exact name or end of name. Returns signatures.
    action='start': hooks the functions of target (1024 at most; exclude = patterns to remove). Functions shorter than 5 bytes
      or unsafe to detour are skipped and listed (dropped_before). stack=true also records the call stack. detail = number of
      detailed events per function (after that it is only counted). The other DevKit threads pause a few tens of ms while hooking.
    action='read'  : functions (calls, first/last call in s, `this` objects with their server/client world), never_called,
      timeline (last calls: 'time  thread  Class::Function(decoded arguments)  <- caller <- ...').
      contains = name filter; reset=true resets the counters (do it right before the user's action).
      Arguments are decoded from the PDB signature (heuristic).
    action='stop'  : removes everything (removed must equal hooked, bytes_differ must be 0). Data stays readable.
    ALWAYS finish with stop. Never hook more than needed (start with a few precise functions). LIMITS: ARK code only (not the
    Unreal engine), in the DevKit only (not the real game); an inlined function is never seen."""
    import native_spy                    # tools/native_spy.py (function table: tools/editor_syms.py)

    def send(payload, timeout=120.0):
        raw = _send(payload, timeout=timeout)
        try:
            return json.loads(raw)
        except json.JSONDecodeError:
            return {"ok": False, "error": "unreadable DLL reply: %r" % raw[:200]}

    action = action.strip().lower()
    try:
        if action == "find":
            res = native_spy.find(target, exclude)
        elif action == "start":
            if not target.strip():
                return json.dumps({"ok": False, "error": "missing target (Class::Function patterns separated by ;)"})
            res = native_spy.start(send, target, exclude, stack=bool(stack), detail=int(detail))
        elif action == "read":
            res = native_spy.read(send, top=int(top), recent=int(recent), contains=contains, reset=bool(reset))
        elif action == "stop":
            res = native_spy.stop(send)
        else:
            return json.dumps({"ok": False, "error": "action must be find, start, read or stop"})
    except RuntimeError as e:
        return json.dumps({"ok": False, "error": str(e)}, ensure_ascii=False)
    return json.dumps(res, ensure_ascii=False)


@mcp.tool()
def devkit_raw(request_json: str) -> str:
    """Sends a raw JSON request to the DLL (debug), e.g. '{"cmd":"ping"}'. The id is added automatically if missing."""
    try:
        payload = json.loads(request_json)
    except json.JSONDecodeError as e:
        return json.dumps({"ok": False, "error": f"invalid JSON: {e}"})
    return _send(payload, timeout=300.0)


if __name__ == "__main__":
    mcp.run(transport="stdio")
