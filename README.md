# DevKitApi — connect Claude Code to the ARK: Survival Evolved DevKit

**Made by OPALL**, ARK mod creator on TikTok: https://www.tiktok.com/@opall_official (the mods shown in my videos were built with this tool).

DevKitApi lets an AI assistant (Claude Code) drive the ARK DevKit directly: find and load assets, read and write any
property, duplicate Blueprints, create and compile new ones, add variables and functions, write Blueprint graphs, run
Play In Editor and send console commands. You describe the mod in plain words, the AI does the clicking.

Version 2 adds the debugging tools we use every day: Claude can **see the game** during Play In Editor (screenshots),
**spy** on which Blueprint functions and nodes really run, listen to the game's **C++ functions**, and **call any game
function live**. Plus map building commands (new map, landscape, foliage, export).

Everything in this repository was built and tested on the real DevKit (Unreal Engine 4.5.1, Wildcard branch). Mods made
with it include a rock cannon that buries a Rex under 100 boulders, a dance pistol with Blender-made dino dances, a whole
palace placed like a single foundation, and a Superman flight key.

It has two parts:

| Part | What it is | Where it runs |
|---|---|---|
| `plugin/` | A small editor plugin (a plain Windows DLL) that the DevKit loads at startup. It opens a local TCP socket and executes JSON commands on the editor's main thread. | Inside `UE4Editor.exe` |
| `mcp/` | A Python MCP server with one tool per command. Claude Code talks to it, it talks to the socket. | Next to Claude Code |

No engine source, no SDK and no rebuild of the DevKit are needed. The plugin never touches vanilla content: writes are
limited to the mod folders you list in a whitelist file.

---

## 0. Fastest way: let Claude Code install it for you

You do not have to follow sections 1 to 3 by hand. Claude Code can clone this repository, copy the plugin into your
DevKit, write the whitelist and register the MCP server itself. You only need the three requirements of section 1
(the DevKit, Claude Code, Python 3 on the PATH), then open Claude Code anywhere and paste this, after filling in the
two paths and your mod name:

```
Install DevKitApi from https://github.com/opall11/ARK-Survival-Evolved-DevKitApi-MCP for me.
1. Clone the repository into C:\DevKitApi and read its README.md and CLAUDE.md.
2. My ARK DevKit is installed at C:\ARKDevKit\ARKEditor (the folder that contains Engine and Projects).
   Copy plugin\DevKitApi into <DevKit>\Engine\Plugins\DevKitApi. Ask me before writing anything into the DevKit.
3. In DevKitApi_whitelist.txt next to the DLL, add the line /Game/Mods/MyFirstMod/ (my mod folder).
4. Run pip install mcp pillow pefile capstone, then register the MCP server with: claude mcp add devkit -- python C:\DevKitApi\mcp\devkit_mcp.py
5. Tell me exactly what you did, then remind me to start the DevKit and to open a new Claude Code session from C:\DevKitApi.
```

Claude Code does everything except two things it cannot do for you: **start the DevKit** (it has to be running for the
plugin to load) and **open a new session** (MCP tools are discovered at startup). After that, run Claude Code from the
clone folder and ask it to ping the DevKit (section 3). If you prefer to see each step, the manual procedure follows.

## 1. Requirements

- Windows 10/11, 64-bit.
- **ARK: Survival Evolved Dev Kit** installed from the Epic Games Launcher. Below, `<DevKit>` is the folder that contains
  `Engine\` and `Projects\` (for example `C:\ARKDevKit\ARKEditor`). Tested on the DevKit build of October 2023
  (editor binaries dated 2023-10-11, before the Aquatica update). A newer DevKit build keeps the same engine
  (UE 4.5.1), so it will most likely work, but it has not been verified: if the plugin does not load, check
  `devkitapi.log` next to the DLL and open an issue.
- **Claude Code** (the CLI or the desktop app).
- **Python 3.10+** on the PATH, with these packages:

```bash
pip install mcp pillow pefile capstone
```

  (`mcp` is required; `pillow` makes screenshots fast; `pefile` and `capstone` are needed by `devkit_native_spy`.
  The same list is in `requirements.txt` at the root of this repository: `pip install -r requirements.txt` does the same.)

- Only if you want to rebuild the DLL: Visual Studio 2022 or 2026 with the C++ workload (see section 7).

## 2. Install the plugin in the DevKit

1. Get the files. Clone this repository into a short folder (the examples below use `C:\DevKitApi`):

```bash
git clone https://github.com/opall11/ARK-Survival-Evolved-DevKitApi-MCP C:\DevKitApi
```

   No git? On the GitHub page, click **Code → Download ZIP** and extract it so that you get `C:\DevKitApi\README.md`.

2. Copy the `plugin\DevKitApi` folder into `<DevKit>\Engine\Plugins\`. You must end up with:

```
<DevKit>\Engine\Plugins\DevKitApi\DevKitApi.uplugin
<DevKit>\Engine\Plugins\DevKitApi\Binaries\Win64\UE4Editor-DevKitApi.dll
<DevKit>\Engine\Plugins\DevKitApi\Binaries\Win64\DevKitApi_whitelist.txt
```

3. Open `DevKitApi_whitelist.txt` and list the mod folders the AI is allowed to write to, one `/Game/...` root per line:

```
/Game/Mods/DevKitApiTest/
/Game/Mods/MyFirstMod/
```

   Anything outside these roots is refused (vanilla assets stay untouched). The file is read once at startup: edit it,
   then restart the DevKit.

4. Launch the DevKit as usual. The plugin is enabled by default. Two ways to confirm it loaded:
   - the Output Log shows a line `LogDevKitApi: [DevKitApi] loaded (socket 127.0.0.1:9877)`;
   - a file `devkitapi.log` appears next to the DLL.

5. From a terminal opened in the repository folder, ping the socket (the DevKit must be fully open):

```bash
python tools/ping.py
```

   Expected answer: `{"id":1,"ok":true,"result":"pong","editor_ready":true}`. `editor_ready:false` just means the
   editor is still loading.

## 3. Connect Claude Code

Register the MCP server once (replace the path with your clone of this repository):

```bash
claude mcp add devkit -- python C:\path\to\DevKitApi\mcp\devkit_mcp.py
```

Or add it by hand to `~/.claude.json` (or to a project `.mcp.json`):

```json
{
  "mcpServers": {
    "devkit": {
      "type": "stdio",
      "command": "python",
      "args": ["C:\\path\\to\\DevKitApi\\mcp\\devkit_mcp.py"],
      "env": { "ARK_DEVKIT_ROOT": "C:\\ARKDevKit\\ARKEditor" }
    }
  }
}
```

`ARK_DEVKIT_ROOT` is optional: it tells the server where the DevKit is installed, to read `ShooterGame.log` (the
Blueprint reading tools use it to recover outputs that the editor truncates) and the game's PDB (`devkit_native_spy`).
When it is not set, the folder is deduced from the running `UE4Editor.exe`. Two other optional variables: `DEVKITAPI_CACHE` (where T3D
exports are cached, default `<repo>\cache\t3d`) and `DEVKITAPI_OUT_ROOT` (the only folder where tools may write
`out_file` results, default the repository).

**Run Claude Code from this repository folder** (`cd` into your clone before starting `claude`): the `CLAUDE.md` at
the root tells Claude where mods live (`/Game/Mods/<ModName>/`), how the whitelist works, the standard
load → duplicate → edit → compile → save workflow, and the traps to avoid. Without it Claude still works, but it has to
discover these rules by trial and error.

Start a **new** Claude Code session (tools are discovered at startup), check with `claude mcp list` that `devkit` is
connected, and ask:

> Ping the DevKit and tell me if the editor is ready.

Claude should call `devkit_ping` and report `pong`.

## 4. Your first mod, in plain words

With the DevKit open and `/Game/Mods/MyFirstMod/` in the whitelist, try:

> Duplicate the Dodo (`/Game/PrimalEarth/Dinos/Dodo/Dodo_Character_BP`) into `/Game/Mods/MyFirstMod/BigDodo`,
> triple its max health, compile it and save it.

What Claude does behind the scenes: `devkit_load_asset` (a dino Blueprint takes 1 to 2 minutes to load the first
time), `devkit_duplicate_asset`, `devkit_get_property` to find the health value on the status component template,
`devkit_set_property`, `devkit_compile_blueprint`, `devkit_save_package`. The new asset appears in the Content Browser
immediately.

To test without cooking: press Play, open the console and type `cheat summon BigDodo_C` (the short class name works
as long as the Blueprint is loaded in the editor).

## 4b. What every mod needs (read this before your first real mod)

- **A mod folder**: `/Game/Mods/<ModName>/` (on disk `Content\Mods\<ModName>\`), listed in the whitelist. Everything
  the mod adds goes in there; vanilla assets are never edited, only duplicated.
- **A PrimalGameData**: `PrimalGameData_BP_<ModName>` inside that folder. **No PGD, no mod**: the cooker starts from it
  and the game reads it. Duplicate the small example `/Game/Mods/GigaRocket/PrimalGameData_BP_GigaRocket` shipped with
  the DevKit (not the vanilla one, which is huge), then register your content in it: `AdditionalEngramBlueprintClasses`
  for craftable items, `AdditionalStructuresToPlace` for structures, `ServerExtraWorldSingletonActorClasses` for an
  actor that runs once per server, `ExtraResources` for anything nothing else references (a custom dino, an animation).
  An asset the PGD does not reach is silently left out of the cooked mod.
- **An engram per craftable item**, with the inherited requirements cleared (`EngramRequirementSets=()`) and
  `bGiveBlueprintToPlayerInventory=True` for hand-crafted items. Engrams have only been proven in a cooked mod.
- **Testing the PGD in Play In Editor**: by default PIE uses the vanilla PrimalGameData. Open a small test map (for
  example `TestMapArea`), and in **World Settings → Primal Game Data Override** pick your mod's PGD: PIE then runs your
  singleton actors and the rest of your PGD as if the mod were loaded. Do not save that change to the vanilla map.
- **Cooking**: in the DevKit, Steam Upload → pick the mod folder → cook, then add the mod to your server or client.
  Logic can be tested in Play In Editor first; what actually ships is only proven by a cooked mod.

The repository's `CLAUDE.md` gives Claude these rules plus the recipes that worked for us (items, weapons, zero-damage
effect weapons, buffs, custom animations, composite structures, singleton actors).

## 5. The tools

| Tool | What it does |
|---|---|
| `devkit_ping`, `devkit_editor_ready`, `devkit_log` | liveness, editor state, write a line to the Output Log |
| `devkit_exec` | run any editor console command and capture its output (`obj list`, `obj dump`, `obj export`, `ke * Event` in PIE...) |
| `devkit_find_object`, `devkit_load_asset` | find an object already in memory, or load an asset from disk |
| `devkit_get_property`, `devkit_set_property` | read / write any property by name through reflection, on a class default object or on a sub-object / instance (`cdo=false`) |
| `devkit_duplicate_asset`, `devkit_create_blueprint`, `devkit_add_component` | create content (whitelisted roots only) |
| `devkit_compile_blueprint`, `devkit_save_package` | compile (returns the compiler's errors and warnings) and save to `.uasset` |
| `devkit_add_variable`, `devkit_remove_variable`, `devkit_add_function`, `devkit_remove_graph` | Blueprint structure, including replicated variables and overrides of native events |
| `devkit_write_graph`, `devkit_paste_t3d`, `devkit_link_pins`, `devkit_set_pin_default`, `devkit_list_nodes` | write Blueprint graphs: nodes are generated as T3D text (the editor's own clipboard format), pasted, then linked by pin name |
| `devkit_read_blueprint`, `devkit_read_object` | read a whole Blueprint (parent, variables, components, overridden defaults, every graph as pseudo-code or as nodes/pins/links) without modifying anything |
| `devkit_pie`, `devkit_console_command` | start / stop Play In Editor, send a console command to a PIE world |
| `devkit_screenshot` | **see the game**: captures the image of the running Play In Editor session to a PNG, which Claude then looks at |
| `devkit_spy` | **Blueprint spy**: which Blueprint functions/events run during PIE, on which object, server or client side, and which ones **never** run |
| `devkit_trace` | **graph tracer**: follows a Blueprint graph node by node during PIE and shows on which node an execution stops |
| `devkit_native_spy` | **engine spy**: which C++ functions of the game run when you do something in PIE, with their arguments and their callers |
| `devkit_call_function` | **call any game function live** (native or Blueprint) on an object or a function library, and get the return values |
| `devkit_raw` | send any JSON request to the socket (also the way to use the map and `unlock_bp` commands below) |

Commands available through `devkit_raw` only (JSON `{"cmd":"..."}`):

| Command | What it does |
|---|---|
| `new_map`, `save_level`, `level_blueprint` | create an empty map without any dialog, save it as a real `.umap`, open/create its level Blueprint |
| `create_landscape`, `landscape_update_materials` | create a landscape from a 16-bit heightmap and paint layers, refresh its material |
| `add_foliage` | place thousands of foliage instances at once (official foliage types, harvesting included) |
| `landscape_export` | export a loaded landscape's heightmap and paint layers to image files |
| `set_actor_location`, `recapture_sky` | move an actor of the map, recapture a sky light |
| `unlock_bp` | makes the game's hidden native functions and properties usable in Blueprints (see the warning in section 5b) |

The socket protocol is one JSON object per line in, one per line out (`{"cmd":"ping"}` → `{"ok":true,"result":"pong"}`).
`tools/dk_socket.py` is a 30-line client you can use from your own scripts, and `tools/ping.py` a command-line tester.

## 5b. Debugging during Play In Editor

The usual loop: you press Play and do the thing that does not work; Claude watches.

- "Nothing happens when I use my item" → `devkit_spy` on `/Game/Mods/<ModName>/`: `never_called` lists the events that
  never fired (for example a `BPActivated` whose `bUseBP...` switch is off).
- "The event fires but the effect does not show" → `devkit_trace`: the node where the execution stops is the culprit.
- "How does the game do X?" → `devkit_native_spy` on a few candidate functions (`action=find` first), do the action,
  read the timeline. Build its function table once with `python tools\editor_syms.py build` while the DevKit is open (or with
  `ARK_DEVKIT_ROOT` set); it reads the DevKit's own PDB and takes a few seconds. After that, `action=find` also works
  with the DevKit closed.
- "Does this function do what I think?" → `devkit_call_function` with `dry_run=true` (signature), then the real call.
- "Did it work?" → `devkit_screenshot`, and Claude reads the image.

**Always stop the spies and the tracer** (`action=stop`) when done. They only redirect pointers in memory and restore
them, nothing is written to disk.

**`unlock_bp` is OFF by default.** It flags about 1,200 hidden game functions as Blueprint-callable in the editor's
memory. Useful to read and test in PIE, but **the mod cooker recompiles Blueprints without it**: a node that calls an
unlocked function makes the cook fail ("should not be called from a Blueprint"). Run it by hand with
`devkit_raw '{"cmd":"unlock_bp","dry_run":true}'`, or create an empty file `DevKitApi_unlock_on.txt` next to the DLL to
run it at every startup. Never ship a mod that uses an unlocked function.


## 6. How it works (for the curious)

- **Loading.** The DevKit automatically loads any folder under `Engine\Plugins` that contains a `.uplugin` with
  `EnabledByDefault` and a DLL exporting the module initialisation function. The DLL is modelled on Epic's own
  `BlankPlugin` shipped with the DevKit.
- **Talking to the engine.** The editor's DLLs export their C++ symbols, so engine functions are resolved by name at
  runtime. Everything that touches the editor is queued and executed on the main thread through a Windows message hook;
  the socket thread never calls the engine directly.
- **Reading and writing properties** goes through Unreal's reflection (`ExportText` / `ImportText` on the class default
  object), so every property the editor shows in Details is reachable by name.
- **Graphs** are read by exporting the Blueprint as T3D text and written by pasting T3D nodes back
  (`ImportNodesFromText`) and connecting pins through the K2 schema, exactly as a copy/paste in the editor would.
- **Spies.** `devkit_spy` swaps the native function pointer of the spied Blueprint functions; `devkit_trace` swaps 4
  entries of the Blueprint opcode table; `devkit_native_spy` uses Microsoft Detours on the game module only (never the
  engine), pausing the other editor threads for a few tens of milliseconds while it hooks. All of them are restored on
  `stop` and when the DevKit closes.
- **Safety.** Every write command checks the package path against the whitelist. Vanilla content is never writable.
  `devkit_call_function` refuses any function whose name contains save, delete, rename, upload, cook, quit, exit,
  shutdown, restart, consolecommand, execcommand or package.
  The socket listens on `127.0.0.1` only (no network exposure) and has no authentication: any program running on
  your own machine while the DevKit is open can send it commands. Writes to assets stay limited to the whitelist, but
  `devkit_call_function`, the spies and `devkit_exec` (editor console commands) are not covered by the whitelist. Only
  run trusted programs while the DevKit is open, and do not change the bind address to expose it on a network.

## 7. Rebuilding the DLL (optional)

The DLL in `plugin/` is prebuilt. To rebuild it from `src/`:

1. Install Visual Studio 2022 or 2026 with "Desktop development with C++".
2. Open `src\build.bat` and adjust the `vcvarsall.bat` path and `-vcvars_ver` to your installation if they differ.
3. Run `src\build.bat`. Output: `build\UE4Editor-DevKitApi.dll` and `.pdb`.
4. Check it: `pip install pefile` then `python tools\check_dll.py build\UE4Editor-DevKitApi.dll`.

The build uses `ml64` (assembler, part of the C++ workload) and the static Detours library in
`third_party\Detours.4.0.1` for the engine spy.

Three things the build **must** keep, learned the hard way:

- **Static C runtime (`/MT`).** The DevKit ships an old `MSVCP140.dll` (VS2017) in `Projects\ShooterGame\Binaries\Win64`
  and the loader picks it first. A `/MD` build with a recent compiler crashes right after the module starts.
- **Resource `RCDATA 191 = "0"`** (see `src\DevKitApi.rc`). The editor's "stale module" check reads this resource, not
  the VERSIONINFO block. Without it the plugin is silently refused.
- **`/INCREMENTAL:NO`.** The engine spy computes the address of its entry relays; an incremental link inserts jump
  thunks and breaks it.

## 8. Things that bit us (read before your first real mod)

- **Never compile a Blueprint while Play In Editor is running.** It raises an assertion and the editor crashes when PIE
  stops. Stop PIE first.
- **Re-test compilation after a cold restart.** A Blueprint can compile fine in the session that created it and fail
  when the editor reloads it. Close the editor, reopen, load the asset, compile again.
- **A wrong pin name is a silently lost link.** Node reconstruction keeps links by pin name; a typo compiles with zero
  errors and the node just does nothing. Always check with `devkit_list_nodes` that your pins show links.
- **Replicated variables: pass `rep_condition: 0`** to `devkit_add_variable`, otherwise the replication condition is
  left uninitialised and the variable may never reach the client.
- **The editor lies about cooked mods.** Values stored only in editor data (for example the scale on a component
  template) can be lost after cooking. Set important values through function calls in the graph.
- **`set_property` on a struct merges, on an array it replaces.** Re-read the value after writing.
- **Loading a dino Blueprint takes 1 to 2 minutes** the first time. Duplicating a PrimalGameData can freeze the editor
  for a minute and time out, but the copy succeeds: wait, then `devkit_find_object`.
- **ARK's PIE runs two worlds** when "Run Dedicated Server" is checked (a server world and a client world). Console
  commands and `ke *` events hit both. Uncheck it to test a single-player (solo) setup.
- **The full list of things that crash or freeze the DevKit** is in `CLAUDE.md` (section "Never do this"). Read it.

## 8b. Updating from an older version

The steps are the same whether you come from version 1 or from 2.0. Your installed version is the `VersionName` line of
`<DevKit>\Engine\Plugins\DevKitApi\DevKitApi.uplugin`; this repository ships 2.0.1.

1. Back up your current install: the clone folder, `<DevKit>\Engine\Plugins\DevKitApi\` (with your whitelist) and the
   file where the MCP server is registered (`~/.claude.json` or `.mcp.json`).
2. **Close the DevKit** (the running DLL is locked: copying over it fails, or you end up testing the old one).
3. `git pull` in your clone (or download the new version).
4. Copy the new `plugin\DevKitApi\Binaries\Win64\UE4Editor-DevKitApi.dll` and `DevKitApi.uplugin` over the old ones.
   **Keep your own `DevKitApi_whitelist.txt`.**
5. `pip install mcp pillow pefile capstone`, start the DevKit, open a **new** Claude Code session and ping.

## 9. Repository layout

```
CLAUDE.md              rules Claude Code reads automatically when started from this folder (mod folders, whitelist, workflow, traps)
plugin/DevKitApi/      ready-to-copy plugin folder (uplugin, DLL, whitelist)
src/                   DLL source (DevKitApi.cpp + one header per feature, DevKitApi.rc, the engine spy relays .asm) and build.bat
third_party/           Microsoft Detours 4.0.1 (header + static lib, MIT license) for the engine spy
mcp/devkit_mcp.py      MCP server for Claude Code
requirements.txt       Python packages used by the MCP server and the tools
tools/t3d_graph.py     T3D parser → pseudo-code (used by the read tools)
tools/t3d_write.py     graph spec → T3D generator (used by devkit_write_graph)
tools/dk_socket.py     minimal socket client for your own scripts
tools/ping.py          command-line tester
tools/check_dll.py     verifies a rebuilt DLL
tools/editor_syms.py   builds the game function table from the DevKit's PDB (needed once by devkit_native_spy)
tools/native_spy.py    pattern -> addresses, safety checks and argument decoding for devkit_native_spy
tools/test_*.py        self-tests of call_function, screenshot, spy and native_spy (read their header before running;
                       the spy and screenshot tests need a running PIE)
```

## License

**PolyForm Noncommercial 1.0.0**: free to use, modify and share for any noncommercial purpose (personal, hobby,
community, education, research). **Commercial use is not permitted** (selling the tool, bundling it in a paid
product or service). See `LICENSE`. Made by OPALL ([TikTok](https://www.tiktok.com/@opall_official)) with Claude Code. ARK: Survival Evolved and the ARK Dev Kit are
property of Studio Wildcard; this project is not affiliated with them. `third_party/Detours.4.0.1` is Microsoft
Detours, MIT license (see `third_party/Detours.4.0.1/LICENSE.md`).
