// DevKitApi_Trace.h - "traceur" (2026-12-05) : suit un graph Blueprint NOEUD PAR NOEUD pendant un PIE.
// L'espion (DevKitApi_Spy.h) dit QUELLES fonctions Blueprint tournent ; le traceur dit, DANS le graph, quels noeuds sont
// executes, dans quel ordre, sur quel objet (server / client), combien de fois, et sur quel noeud chaque execution S'ARRETE.
// Aucun octet de code du moteur n'est modifie : on echange 3 ou 4 POINTEURS de donnees dans la table GNatives (la table de
// repartition des opcodes de la machine virtuelle Blueprint), remis en place par trace_stop et par ShutdownModule.
//   {"cmd":"trace_start","target":"/Game/Mods/MyMod/;/Game/...","exclude":"FnA;FnB","quiet":"ReceiveTick;BlueprintUpdateAnimation",
//    "entries":true,"wires":true,"max_functions":4096}
//   {"cmd":"trace_read","executions":30,"top":40,"recent":60,"contains":"Buff","world":"server","stubs":false,"path_max":60,"reset":false}
//   {"cmd":"trace_stop"}
// - target : un ou plusieurs debuts de chemin sous /Game/ (separes par ;). Toutes les fonctions Blueprint CHARGEES dont le chemin
//   commence ainsi et qui ont du bytecode sont suivies (classes SKEL_/REINST_/TRASHCLASS ignorees). exclude = noms de fonctions.
// - quiet : fonctions dont les executions sont COMPTEES (compteurs par noeud) mais absentes de la chronologie et de la liste des
//   executions - et avec elles tout ce qu'elles appellent en script (ReceiveTick -> ExecuteUbergraph -> ...). Defaut : Tick + anim.
// - entries=false : ne touche pas a l'opcode 0x4C (les executions sont alors decoupees moins finement). wires=false : pas de 0x5A.
// - trace_read : "executions" (les dernieres : objet, monde, fonction, appelant, chemin de noeuds, DERNIER noeud atteint, broche de
//   sortie prise), "nodes" (compteur par noeud + last_of = nombre d'executions qui se sont arretees la), "calls" (entrees par
//   fonction), "timeline" (derniers evenements bruts). Lisible apres trace_stop et apres la fin du PIE (les noms d'objets sont notes).
//
// PREUVES (desassemblage capstone des DLL du DevKit, lecture seule, 2026-12-05 ; detail dans RAPPORT.md) :
//  a) Opcodes de trace. UE4Editor-CoreUObject.dll : GNatives = export de DONNEES `?GNatives@@3PAP8UObject@@EAAXAEAUFFrame@@QEAX@ZA`
//     (0x2EC8E0, section .data inscriptible), 256 cases de 8 o (GRegisterNative 0x1379F0 : `mov [rsi+rbx*8], rax`).
//     Initialiseurs statiques : execTracepoint (0x17C800) range en 0x2ECBD0 = GNatives+0x5E*8 ; execWireTracepoint (0x17CAC0) en
//     +0x5A*8 ; execBreakpoint (0x17A000) en +0x50*8 ; execPushExecutionFlow (0x17BBE0) en +0x4C*8. Ces valeurs sont de toute
//     facon REVERIFIEES a chaque trace_start : la case doit contenir l'adresse de l'export attendu, sinon rien n'est pose.
//     UE4Editor-KismetCompiler.dll 0x80DC0 (emission d'une instruction, switch sur Statement.Type) : type 0x0C ->
//     RegisterNodeToCodeAssociation(noeud, fonction, offset = ScriptBuffer.Num() AVANT l'opcode) puis ecrit 0x5E ; type 0x12 ->
//     RegisterPinToCodeAssociation + le meme enregistrement de noeud, puis ecrit 0x5A (`mov eax,5Ah ; mov edx,5Eh ; cmp [r9],0Ch ; cmove`).
//     Bytecode NON CUIT mesure sur des mods de test : 4911 x 0x5E + 6103 x 0x5A dans 463 fonctions sur 999 ;
//     un Blueprint cuit n'en contient aucun.
//  b) Ce que font les fonctions d'origine : `if (GIsEditor) FBlueprintCoreDelegates::ThrowScriptException(this, Stack, Info)`
//     (Info.EventType = 1 Tracepoint, 2 WireTracepoint, 0 Breakpoint) -> diffusion du delegue OnScriptException (0x2EAA50) ->
//     FKismetDebugUtilities::OnScriptException (UnrealEd 0x9A0AE0). Nos relais notent PUIS appellent l'origine : le debogueur de
//     l'editeur marche comme avant. Convention d'appel (FFrame::Step 0x173720) : rcx = objet, rdx = FFrame*, r8 = Result.
//  c) FFrame : Node +0x10, Object +0x18, Code +0x20 (Step / ProcessInternal 0x153D20), FlowStack +0x40 (execPushExecutionFlow),
//     PreviousFrame +0x70 (FFrame::GetStackTrace 0x13D930 : `mov r8,[r8+70h]` en boucle). UStruct::Script (TArray) : Data +0x58
//     (OnScriptException 0x9A1416 : `sub edi,[rax+58h] ; dec edi`), Num +0x60 (FindSourceNodeFromCodeLocation 0xFCBA0).
//     Offset d'un evenement = Code - Script.Data - 1 : EXACTEMENT la formule de l'editeur, et l'offset que le compilateur enregistre.
//     Garde-fou a l'execution : chaque evenement doit tomber dans [0, Script.Num) ET sur l'octet de son opcode (Script[offset] ==
//     0x5E / 0x5A / 0x50 / 0x4C) ; sinon il est jete et compte dans dropped.bad_offset. bad_offset = 0 au 1er PIE = offsets confirmes.
//  d) Offset -> noeud du graph (a la lecture seulement, fil principal) : UE4Editor-Engine.dll
//     `?GetDebugData@UBlueprintGeneratedClass@@QEAAAEAUFBlueprintDebugData@@XZ` (0x101AE0 : lea rax,[rcx+200h]),
//     `?FindSourceNodeFromCodeLocation@FBlueprintDebugData@@QEBAPEAVUEdGraphNode@@PEAVUFunction@@H_N@Z` (0xFC8E0),
//     `?FindExecPinFromCodeLocation@FBlueprintDebugData@@QEBAPEAVUEdGraphPin@@PEAVUFunction@@H@Z` (0xF8D60),
//     `?FindMacroSourceNodeFromCodeLocation@FBlueprintDebugData@@QEBAPEAVUEdGraphNode@@PEAVUFunction@@H@Z` (0xFBE90),
//     `?IsValid@FBlueprintDebugData@@QEBA_NXZ` (0x10F990). C'est le chemin de FKismetDebugUtilities::FindSourceNodeForCodeLocation
//     (UnrealEd 0x984190), avec la classe proprietaire de la fonction. La table est remplie par la COMPILATION (pas enregistree
//     dans l'asset) : compilation au chargement = FBlueprintEditorUtils::ShouldRegenerateBlueprint (UnrealEd 0x9B7190).
//  e) Cout. Chaque relais est appele pour CHAQUE noeud de CHAQUE Blueprint de l'editeur : chemin court = un compteur atomique,
//     lecture de FFrame::Node, une recherche sans verrou dans une table de hachage statique (les fonctions suivies), puis
//     l'origine. Pour une fonction suivie : un verrou SRW tres court, des tableaux fixes, AUCUNE allocation et AUCUNE fonction
//     du moteur. Tout ce qui lit la memoire du moteur est fait HORS verrou et sous __try : une faute coupe le traceur
//     (faults > 0) au lieu de faire tomber l'editeur.
//
// LIMITES : seulement le bytecode fabrique par CE DevKit (pas un mod cuit) ; un stub d'event (ReceiveBeginPlay...) n'a pas de
// noeud : on voit son entree, les noeuds sont dans ExecuteUbergraph_* ; le graph d'animation d'un AnimBlueprint n'est pas du
// bytecode (seul son graph d'events est suivi) ; les fonctions chargees ou recompilees APRES trace_start ne sont pas suivies
// (relancer trace_start) ; un noeud pur (sans fil d'execution) n'a pas d'opcode de trace.
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <atomic>
#include <string>
#include <vector>
#include <algorithm>
#include <unordered_map>

namespace bptrace {
    // ---- offsets prouves (voir l'en-tete)
    constexpr size_t kFrameNode = 0x10, kFrameObject = 0x18, kFrameCode = 0x20, kFramePrev = 0x70;
    constexpr size_t kScriptData = 0x58, kScriptNum = 0x60;
    constexpr size_t kObjIndex = 0x0C, kObjClass = 0x10, kObjName = 0x18, kObjOuter = 0x28;

    enum Kind : uint8_t { K_NODE = 0, K_WIRE = 1, K_BREAK = 2, K_ENTRY = 3, K_COUNT = 4 };
    static const uint8_t     kOpcode[K_COUNT]   = { 0x5E, 0x5A, 0x50, 0x4C };   // EX_Tracepoint, EX_WireTracepoint, EX_Breakpoint, EX_PushExecutionFlow
    static const char* const kKindName[K_COUNT] = { "node", "wire", "breakpoint", "entry" };

    constexpr uint32_t kSetSize = 16384, kSetMask = kSetSize - 1;   // prefiltre : 2 cases par fonction au pire
    constexpr uint32_t kMaxFunctions = 8192;
    constexpr uint32_t kRingSize = 65536;                           // chronologie (evenements)
    constexpr uint32_t kExecRing = 8192;                            // executions
    constexpr uint32_t kNodeSlots = 32768, kNodeMax = kNodeSlots / 4 * 3;
    constexpr uint32_t kObjSlots = 8192, kObjMax = kObjSlots / 4 * 3;
    constexpr int      kMaxThreads = 8, kMaxDepth = 48;
    constexpr int      kObjNone = -1, kObjUnknown = -2, kObjMissing = -3;

    typedef void (*Exec_t)(void* self, void* stack, void* result);   // void (UObject::*)(FFrame&, void* const) : this = rcx

    struct Ev {                       // 32 o
        int64_t t; uint32_t off, exec; int32_t fn, obj; uint8_t kind, depth; uint16_t thr;
    };
    struct ExecRec {                  // 64 o
        uint32_t id; int32_t fn, obj, callerIndex;
        uint32_t lastNodeOff, lastOff, nodes, events;
        int64_t t0, t1; void* callerFn;
        uint8_t lastKind, depth, entry, closed;
    };
    struct NodeRec { uint64_t key, hits; uint32_t ends, order; uint8_t kind; };   // key = (fn + 1) << 32 | offset ; 0 = case libre
    struct ObjRec  { void* obj; int32_t index; FNameRaw name, cls, pkg; };        // obj == nullptr = case libre
    struct Open    { void* frame; int32_t fn, execIdx, obj, lastNodeSlot; uint32_t id; uint8_t quiet; };
    struct Thr     { DWORD tid; int depth; Open st[kMaxDepth]; };

    // Etat du chemin chaud : stockage statique, initialise a zero au chargement de la DLL (pas de constructeur, pas de garde).
    struct Hot {
        SRWLOCK lock;                                   // zero = SRWLOCK_INIT
        std::atomic<bool> active;
        std::atomic<uint64_t> seen[K_COUNT];            // tous les appels de relais (tous les Blueprints de l'editeur)
        std::atomic<uint64_t> faults;
        std::atomic<void*> set[kSetSize];               // prefiltre sans verrou : les UFunction* suivies
        int32_t  setFn[kSetSize];                       // case -> indice de fonction (lu sous verrou)
        uint32_t fnCalls[kMaxFunctions];
        uint8_t  fnQuiet[kMaxFunctions];
        Exec_t   orig[K_COUNT];                         // fonctions d'origine ; jamais remises a zero (un relais en retard les trouve)
        Ev* ring; ExecRec* execs; NodeRec* nodes; ObjRec* objs;   // un seul VirtualAlloc, jamais libere
        uint32_t fnCount, gen, nextExecId, nodeCount, objCount;
        bool     entryHooked;
        uint64_t ringTotal, execTotal, recorded, quietEvents;
        uint64_t nodesDropped, objsDropped, badOffset, noThread, stackOverflow;
        int64_t  qpc0, qpcFreq, qpcStop;
        Thr      thr[kMaxThreads];
    };
    static Hot g;

    static inline uint32_t HashPtr(const void* p) { return (uint32_t)((((uintptr_t)p >> 4) * 0x9E3779B97F4A7C15ull) >> 40); }

    static inline bool InSet(const void* fn)
    {
        uint32_t h = HashPtr(fn) & kSetMask;
        for (uint32_t n = 0; n < kSetSize; ++n) {
            const void* k = g.set[h].load(std::memory_order_relaxed);
            if (k == fn) return true;
            if (!k) return false;
            h = (h + 1) & kSetMask;
        }
        return false;
    }
    static inline int FnIndexLocked(const void* fn)
    {
        uint32_t h = HashPtr(fn) & kSetMask;
        for (uint32_t n = 0; n < kSetSize; ++n) {
            const void* k = g.set[h].load(std::memory_order_relaxed);
            if (k == fn) return g.setFn[h];
            if (!k) return -1;
            h = (h + 1) & kSetMask;
        }
        return -1;
    }

    // Tout ce qui est lu dans la memoire du moteur pour UN evenement (lu hors verrou).
    struct Pre {
        void* stack; void* obj; void* prev; void* callerFn;
        int64_t t; uint32_t off; int32_t objIndex, callerIndex; DWORD tid; FNameRaw objName; uint8_t kind, bad;
    };
    struct Pending { uint32_t gen, execId; Thr* th; int fi; };

    static int NodeSlotLocked(int fi, uint32_t off, uint8_t kind)
    {
        const uint64_t key = ((uint64_t)(uint32_t)(fi + 1) << 32) | off;
        uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & (kNodeSlots - 1);
        for (uint32_t n = 0; n < kNodeSlots; ++n) {
            NodeRec& r = g.nodes[h];
            if (r.key == key) { ++r.hits; return (int)h; }
            if (!r.key) {
                if (g.nodeCount >= kNodeMax) { ++g.nodesDropped; return -1; }
                r.key = key; r.hits = 1; r.ends = 0; r.kind = kind; r.order = g.nodeCount++;
                return (int)h;
            }
            h = (h + 1) & (kNodeSlots - 1);
        }
        return -1;
    }
    static int ObjFindLocked(const Pre& p)
    {
        if (!p.obj) return kObjNone;
        uint32_t h = HashPtr(p.obj) & (kObjSlots - 1);
        for (uint32_t n = 0; n < kObjSlots; ++n) {
            const ObjRec& r = g.objs[h];
            if (!r.obj) return kObjMissing;
            if (r.obj == p.obj && r.index == p.objIndex && r.name.ComparisonIndex == p.objName.ComparisonIndex && r.name.Number == p.objName.Number) return (int)h;
            h = (h + 1) & (kObjSlots - 1);
        }
        return kObjMissing;
    }
    static int ObjInsertLocked(const Pre& p, const FNameRaw& cls, const FNameRaw& pkg)
    {
        if (g.objCount >= kObjMax) { ++g.objsDropped; return kObjNone; }
        uint32_t h = HashPtr(p.obj) & (kObjSlots - 1);
        for (uint32_t n = 0; n < kObjSlots; ++n) {
            ObjRec& r = g.objs[h];
            if (!r.obj) { r.obj = p.obj; r.index = p.objIndex; r.name = p.objName; r.cls = cls; r.pkg = pkg; ++g.objCount; return (int)h; }
            h = (h + 1) & (kObjSlots - 1);
        }
        return kObjNone;
    }
    static Thr* ThreadSlotLocked(DWORD tid)
    {
        for (int i = 0; i < kMaxThreads; ++i) {
            if (g.thr[i].tid == tid) return &g.thr[i];
            if (!g.thr[i].tid) { g.thr[i].tid = tid; g.thr[i].depth = 0; return &g.thr[i]; }
        }
        return nullptr;
    }
    static void CloseTopLocked(Thr* th)
    {
        Open& o = th->st[--th->depth];
        if (o.lastNodeSlot >= 0) ++g.nodes[o.lastNodeSlot].ends;              // l'execution s'est arretee sur ce noeud
        if (o.execIdx >= 0) { ExecRec& e = g.execs[o.execIdx]; if (e.id == o.id) e.closed = 1; }
    }
    static Open* PushLocked(Thr* th, const Pre& p, int fi)
    {
        if (th->depth >= kMaxDepth) { while (th->depth > 0) CloseTopLocked(th); ++g.stackOverflow; }
        // Muette si la fonction l'est, ou si elle est appelee en script (PreviousFrame) par une execution muette.
        bool quiet = g.fnQuiet[fi] != 0;
        if (!quiet && p.prev && th->depth > 0 && th->st[th->depth - 1].frame == p.prev && th->st[th->depth - 1].quiet) quiet = true;
        Open& o = th->st[th->depth++];
        o.frame = p.stack; o.fn = fi; o.execIdx = -1; o.obj = kObjUnknown; o.lastNodeSlot = -1; o.id = ++g.nextExecId; o.quiet = quiet ? 1 : 0;
        if (!quiet) {
            const uint32_t idx = (uint32_t)(g.execTotal % kExecRing); ++g.execTotal;
            ExecRec& e = g.execs[idx];
            memset(&e, 0, sizeof(e));
            e.id = o.id; e.fn = fi; e.obj = kObjNone; e.t0 = e.t1 = p.t; e.callerFn = p.callerFn; e.callerIndex = p.callerIndex;
            e.depth = (uint8_t)th->depth; e.entry = (p.kind == K_ENTRY) ? 1 : 0;
            o.execIdx = (int32_t)idx;
        }
        return &o;
    }
    static void SetExecObjLocked(Open* cur, int oi)
    {
        cur->obj = oi;
        if (cur->execIdx >= 0) { ExecRec& e = g.execs[cur->execIdx]; if (e.id == cur->id) e.obj = oi; }
    }
    static void WriteLocked(const Pre& p, int fi, Thr* th, Open* cur, int oi)
    {
        uint32_t execId = 0; uint8_t depth = 0;
        if (cur) {
            execId = cur->id; depth = (uint8_t)th->depth;
            if (cur->execIdx >= 0) {
                ExecRec& e = g.execs[cur->execIdx];
                if (e.id == cur->id) {
                    ++e.events; e.t1 = p.t; e.lastOff = p.off; e.lastKind = p.kind;
                    if (p.kind == K_NODE || p.kind == K_BREAK) { ++e.nodes; e.lastNodeOff = p.off; }
                }
            }
        }
        Ev& ev = g.ring[g.ringTotal % kRingSize];
        ev.t = p.t; ev.off = p.off; ev.exec = execId; ev.fn = fi; ev.obj = oi; ev.kind = p.kind; ev.depth = depth;
        ev.thr = th ? (uint16_t)(th - g.thr) : (uint16_t)0xFFFF;
        ++g.ringTotal;
    }

    // Sous verrou. true = evenement entierement traite ; false = objet jamais vu : l'appelant lit ses noms HORS verrou puis
    // appelle FinishLocked.
    static bool CommitLocked(const Pre& p, const void* fn, Pending& pd)
    {
        if (!g.active.load(std::memory_order_relaxed)) return true;
        const int fi = FnIndexLocked(fn);
        if (fi < 0) return true;
        if (p.bad) { ++g.badOffset; return true; }
        ++g.recorded;
        int nodeSlot = -1;
        if (p.kind == K_ENTRY) ++g.fnCalls[fi];
        else nodeSlot = NodeSlotLocked(fi, p.off, p.kind);

        // Pile fantome du fil : a quelle execution appartient cet evenement ?
        Thr* th = ThreadSlotLocked(p.tid);
        Open* cur = nullptr;
        if (th) {
            // Une frame d'adresse plus basse est plus profonde dans la pile native : si on execute de nouveau ici, elle est finie.
            while (th->depth > 0 && (uintptr_t)th->st[th->depth - 1].frame < (uintptr_t)p.stack) CloseTopLocked(th);
            if (th->depth > 0 && th->st[th->depth - 1].frame == p.stack) {
                Open& top = th->st[th->depth - 1];
                // Meme adresse de frame : nouvelle execution si c'est une entree (opcode 0x4C a l'offset 0) ou une autre fonction.
                if (p.kind == K_ENTRY || top.fn != fi) CloseTopLocked(th); else cur = &top;
            }
            if (!cur) cur = PushLocked(th, p, fi);
            if (nodeSlot >= 0 && p.kind != K_WIRE) cur->lastNodeSlot = nodeSlot;
            if (cur->quiet) { ++g.quietEvents; return true; }
        } else ++g.noThread;

        int oi = cur ? cur->obj : kObjUnknown;
        if (oi == kObjUnknown) {
            oi = ObjFindLocked(p);
            if (oi == kObjMissing) {
                if (g.objCount < kObjMax) { pd.gen = g.gen; pd.execId = cur ? cur->id : 0; pd.th = th; pd.fi = fi; return false; }
                ++g.objsDropped; oi = kObjNone;
            }
            if (cur) SetExecObjLocked(cur, oi);
        }
        WriteLocked(p, fi, th, cur, oi);
        return true;
    }
    static void FinishLocked(const Pre& p, const Pending& pd, const FNameRaw& cls, const FNameRaw& pkg)
    {
        if (!g.active.load(std::memory_order_relaxed) || g.gen != pd.gen) return;     // session changee entre-temps
        int oi = ObjFindLocked(p);
        if (oi == kObjMissing) oi = ObjInsertLocked(p, cls, pkg);
        Thr* th = pd.th; Open* cur = nullptr;
        if (th && th->depth > 0 && pd.execId && th->st[th->depth - 1].id == pd.execId) cur = &th->st[th->depth - 1];
        if (cur && cur->obj == kObjUnknown) SetExecObjLocked(cur, oi);
        WriteLocked(p, pd.fi, cur ? th : nullptr, cur, oi);
    }

    // Un evenement d'une fonction suivie. Fil qui execute le Blueprint (le fil de jeu en pratique).
    static __declspec(noinline) void Record(void* stack, void* fn, uint8_t kind)
    {
        // A) lectures dans la memoire du moteur, SANS verrou (une faute ici ne laisse rien de pris).
        const uint8_t* code   = *(const uint8_t* const*)((const char*)stack + kFrameCode);
        const uint8_t* script = *(const uint8_t* const*)((const char*)fn + kScriptData);
        const int32_t  num    = *(const int32_t*)((const char*)fn + kScriptNum);
        const intptr_t d      = code - script - 1;                 // l'opcode vient d'etre lu : Code pointe juste apres
        if (kind == K_ENTRY && d != 0) return;                     // EX_PushExecutionFlow ailleurs qu'en tete (Sequence, boucle...)
        Pre p;
        // Garde-fou des offsets prouves : l'opcode qui vient d'etre reparti EST l'octet Script[offset] (FFrame::Step : Code++
        // puis GNatives[op]). Sinon l'evenement est jete et compte dans dropped.bad_offset (doit rester a 0).
        p.stack = stack; p.kind = kind; p.off = (uint32_t)d;
        p.bad = (d < 0 || d >= (intptr_t)num || script[d] != kOpcode[kind]) ? 1 : 0;
        p.obj = *(void**)((char*)stack + kFrameObject);
        p.objIndex = -1; p.objName = FNameRaw{ 0, 0, 0 };
        if (p.obj) { p.objIndex = *(int32_t*)((char*)p.obj + kObjIndex); p.objName = *(FNameRaw*)((char*)p.obj + kObjName); }
        p.prev = nullptr; p.callerFn = nullptr; p.callerIndex = -1;
        if (kind == K_ENTRY || !g.entryHooked) {                   // l'appelant ne sert qu'au debut d'une execution
            p.prev = *(void**)((char*)stack + kFramePrev);
            if (p.prev) {
                p.callerFn = *(void**)((char*)p.prev + kFrameNode);
                if (p.callerFn) p.callerIndex = *(int32_t*)((char*)p.callerFn + kObjIndex);
            }
        }
        LARGE_INTEGER now; QueryPerformanceCounter(&now); p.t = now.QuadPart;
        p.tid = GetCurrentThreadId();

        // B) nos tableaux, sous verrou (rien du moteur n'est lu ni appele ici).
        Pending pd{};
        AcquireSRWLockExclusive(&g.lock);
        const bool done = CommitLocked(p, fn, pd);
        ReleaseSRWLockExclusive(&g.lock);
        if (done) return;

        // C) objet vu pour la 1re fois : nom de sa classe et de son paquet (-> server / client), lus hors verrou.
        FNameRaw cls{ 0, 0, 0 }, pkg{ 0, 0, 0 };
        if (void* k = *(void**)((char*)p.obj + kObjClass)) cls = *(FNameRaw*)((char*)k + kObjName);
        void* o = p.obj;
        for (int i = 0; i < 64; ++i) { void* up = *(void**)((char*)o + kObjOuter); if (!up) break; o = up; }
        pkg = *(FNameRaw*)((char*)o + kObjName);
        AcquireSRWLockExclusive(&g.lock);
        FinishLocked(p, pd, cls, pkg);
        ReleaseSRWLockExclusive(&g.lock);
    }

    // Appele par les 4 relais, pour CHAQUE opcode de trace de CHAQUE Blueprint : doit rester minuscule.
    static __declspec(noinline) void OnOp(void* stack, uint8_t kind)
    {
        g.seen[kind].fetch_add(1, std::memory_order_relaxed);
        if (!stack || !g.active.load(std::memory_order_relaxed)) return;
        __try {
            void* fn = *(void**)((char*)stack + kFrameNode);
            if (fn && InSet(fn)) Record(stack, fn, kind);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g.faults.fetch_add(1, std::memory_order_relaxed);
            g.active.store(false, std::memory_order_relaxed);      // on se tait : les relais ne font plus que passer la main
        }
    }
    // Les relais : on note, PUIS on appelle la fonction d'origine (rien n'est touche apres : elle peut ouvrir une boucle de
    // messages - arret sur point d'arret de l'editeur - pendant laquelle un trace_stop / trace_start peut passer).
    static void HookNode(void* self, void* stack, void* result)  { OnOp(stack, K_NODE);  g.orig[K_NODE](self, stack, result); }
    static void HookWire(void* self, void* stack, void* result)  { OnOp(stack, K_WIRE);  g.orig[K_WIRE](self, stack, result); }
    static void HookBreak(void* self, void* stack, void* result) { OnOp(stack, K_BREAK); g.orig[K_BREAK](self, stack, result); }
    static void HookEntry(void* self, void* stack, void* result) { OnOp(stack, K_ENTRY); g.orig[K_ENTRY](self, stack, result); }
    static void* const kHook[K_COUNT] = { (void*)&HookNode, (void*)&HookWire, (void*)&HookBreak, (void*)&HookEntry };

    // ------------------------------------------------------------------------------------------ partie froide (fil principal)
    struct Fn {
        void* fn = nullptr; int32_t index = -1;                    // UFunction + InternalIndex (vivante a la lecture ?)
        const uint8_t* script = nullptr; int32_t scriptNum = 0;    // bytecode au moment de la pose
        void* cls = nullptr; int32_t clsIndex = -1; void* clsCls = nullptr;   // classe proprietaire (BlueprintGeneratedClass)
        uint8_t firstOp = 0; bool traceOps = false, quiet = false;
        std::string path, shortName, clsName;
    };
    struct Cold {
        std::vector<Fn> fns;
        std::string target;
        void** natives = nullptr;                                  // GNatives
        bool installed[K_COUNT] = { false, false, false, false };
        bool wires = true, entries = true;
        void* funcClass = nullptr;
    };
    static Cold& C() { static Cold c; return c; }

    static bool EnsureBuffers()
    {
        if (g.ring) return true;
        const size_t a = sizeof(Ev) * kRingSize, b = sizeof(ExecRec) * kExecRing, c = sizeof(NodeRec) * kNodeSlots, d = sizeof(ObjRec) * kObjSlots;
        char* m = (char*)VirtualAlloc(nullptr, a + b + c + d, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!m) return false;
        g.execs = (ExecRec*)(m + a); g.nodes = (NodeRec*)(m + a + b); g.objs = (ObjRec*)(m + a + b + c);
        g.ring = (Ev*)m;
        return true;
    }
    static void ResetLocked()
    {
        memset(g.ring, 0, sizeof(Ev) * kRingSize); memset(g.execs, 0, sizeof(ExecRec) * kExecRing);
        memset(g.nodes, 0, sizeof(NodeRec) * kNodeSlots); memset(g.objs, 0, sizeof(ObjRec) * kObjSlots);
        memset(g.fnCalls, 0, sizeof(g.fnCalls));
        for (int k = 0; k < K_COUNT; ++k) g.seen[k].store(0, std::memory_order_relaxed);
        g.nodeCount = g.objCount = 0;
        g.ringTotal = g.execTotal = g.recorded = g.quietEvents = 0;
        g.nodesDropped = g.objsDropped = g.badOffset = g.noThread = g.stackOverflow = 0;
        for (int i = 0; i < kMaxThreads; ++i) g.thr[i].depth = 0;   // les executions en cours repartent de zero
        ++g.gen;
    }

    // Remet les cases de GNatives qui pointent encore vers nous. foreign = cases que quelqu'un d'autre a changees (laissees).
    static void Uninstall(int& restored, int& foreign)
    {
        Cold& c = C();
        restored = foreign = 0;
        if (!c.natives) return;
        for (int k = 0; k < K_COUNT; ++k) {
            if (!c.installed[k]) continue;
            void* volatile* slot = (void* volatile*)(c.natives + kOpcode[k]);
            if (InterlockedCompareExchangePointer(slot, (void*)g.orig[k], kHook[k]) == kHook[k]) ++restored; else ++foreign;
            c.installed[k] = false;
        }
    }
    static void UninstallSEH(int* restored, int* foreign)
    {
        __try { Uninstall(*restored, *foreign); }
        __except (EXCEPTION_EXECUTE_HANDLER) { *restored = -1; }
    }
    static bool ReadSlotSEH(void** natives, int op, void** out)
    {
        __try { *out = natives[op]; return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { *out = nullptr; return false; }
    }
    static bool WriteSlotSEH(void** natives, int op, void* value)
    {
        __try { InterlockedExchangePointer((void* volatile*)(natives + op), value); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static std::string Hex(uint32_t v) { char b[16]; sprintf_s(b, "0x%X", v); return b; }

    // Pose une session. natives = GNatives (256 pointeurs) ; orig[k] = fonction d'origine ATTENDUE dans la case kOpcode[k].
    // Ne depend pas du moteur (le banc d'essai hors DevKit l'appelle avec une fausse table).
    static bool StartSession(void** natives, const Exec_t orig[K_COUNT], std::vector<Fn>& fns, bool entries, bool wires,
                             int& prevRestored, std::string& err)
    {
        Cold& c = C();
        prevRestored = 0;
        if (!natives) { err = "GNatives not resolved"; return false; }
        if (fns.empty()) { err = "no function to trace"; return false; }
        if (fns.size() > kMaxFunctions) { err = "too many functions"; return false; }
        if (!EnsureBuffers()) { err = "VirtualAlloc failed (trace buffers)"; return false; }
        const bool want[K_COUNT] = { true, wires, true, entries };
        // 1) Chaque case visee doit contenir la fonction d'origine attendue (ou notre relais d'une session precedente).
        for (int k = 0; k < K_COUNT; ++k) {
            if (!want[k]) continue;
            void* cur = nullptr;
            if (!orig[k] || !ReadSlotSEH(natives, kOpcode[k], &cur)) { err = "GNatives[" + Hex(kOpcode[k]) + "] unreadable or handler not resolved"; return false; }
            if (cur != (void*)orig[k] && cur != kHook[k]) {
                err = "GNatives[" + Hex(kOpcode[k]) + "] does not hold the expected engine handler (other hook or unexpected build) - nothing changed";
                return false;
            }
        }
        // 2) Ancienne session : on retire d'abord.
        int foreign = 0;
        if (c.natives) UninstallSEH(&prevRestored, &foreign);
        // 3) Etat neuf, PUIS pointeurs (un relais doit trouver ses tables des le 1er appel).
        AcquireSRWLockExclusive(&g.lock);
        g.active.store(false, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kSetSize; ++i) { g.set[i].store(nullptr, std::memory_order_relaxed); g.setFn[i] = -1; }
        memset(g.fnQuiet, 0, sizeof(g.fnQuiet));
        for (size_t i = 0; i < fns.size(); ++i) {
            uint32_t h = HashPtr(fns[i].fn) & kSetMask;
            while (g.set[h].load(std::memory_order_relaxed)) h = (h + 1) & kSetMask;
            g.setFn[h] = (int32_t)i;
            g.set[h].store(fns[i].fn, std::memory_order_relaxed);
            g.fnQuiet[i] = fns[i].quiet ? 1 : 0;
        }
        g.fnCount = (uint32_t)fns.size();
        ResetLocked();
        memset(g.thr, 0, sizeof(g.thr));                           // les fils d'une ancienne session ne gardent pas leur place
        for (int k = 0; k < K_COUNT; ++k) if (orig[k]) g.orig[k] = orig[k];
        g.entryHooked = entries;
        g.faults.store(0, std::memory_order_relaxed);
        LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
        g.qpcFreq = f.QuadPart; g.qpc0 = t.QuadPart; g.qpcStop = 0;
        c.fns.swap(fns); c.natives = natives; c.wires = wires; c.entries = entries;
        g.active.store(true, std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&g.lock);
        // 4) Les relais.
        for (int k = 0; k < K_COUNT; ++k) {
            if (!want[k]) continue;
            if (WriteSlotSEH(natives, kOpcode[k], kHook[k])) c.installed[k] = true;
        }
        return true;
    }
    static void StopSession(int& restored, int& foreign, bool& was)
    {
        Cold& c = C();
        was = false;
        for (int k = 0; k < K_COUNT; ++k) was = was || c.installed[k];
        restored = foreign = 0;
        UninstallSEH(&restored, &foreign);
        AcquireSRWLockExclusive(&g.lock);
        if (g.active.load(std::memory_order_relaxed) || (was && !g.qpcStop)) { LARGE_INTEGER t; QueryPerformanceCounter(&t); g.qpcStop = t.QuadPart; }
        g.active.store(false, std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&g.lock);
    }

    // Copie de tout l'etat, prise sous verrou ; les noms se resolvent ensuite sans verrou.
    struct Snap {
        bool running = false; double elapsed = 0;
        uint64_t seen[K_COUNT] = { 0, 0, 0, 0 };
        uint64_t faults = 0, recorded = 0, quietEvents = 0, ringTotal = 0, execTotal = 0;
        uint64_t nodesDropped = 0, objsDropped = 0, badOffset = 0, noThread = 0, stackOverflow = 0;
        int64_t qpc0 = 0, qpcFreq = 0;
        std::vector<Ev> events;               // du plus ancien au plus recent
        std::vector<ExecRec> execs;           // du plus ancien au plus recent
        std::vector<NodeRec> nodes;           // toute la table (indice = case)
        std::vector<ObjRec> objs;             // toute la table (indice = case)
        std::vector<uint32_t> fnCalls;
        std::vector<int32_t> openLastNode;    // case du dernier noeud des executions encore ouvertes (a compter dans ends)
        std::vector<uint32_t> openIds;
        double Sec(int64_t t) const { return qpcFreq ? double(t - qpc0) / double(qpcFreq) : 0.0; }
    };
    static void TakeSnapshot(Snap& s, bool reset)
    {
        if (!g.ring) return;
        s.events.resize(kRingSize); s.execs.resize(kExecRing); s.nodes.resize(kNodeSlots); s.objs.resize(kObjSlots);
        s.fnCalls.resize(kMaxFunctions); s.openLastNode.reserve(kMaxThreads * kMaxDepth); s.openIds.reserve(kMaxThreads * kMaxDepth);
        AcquireSRWLockExclusive(&g.lock);
        s.running = g.active.load(std::memory_order_relaxed);
        for (int k = 0; k < K_COUNT; ++k) s.seen[k] = g.seen[k].load(std::memory_order_relaxed);
        s.faults = g.faults.load(std::memory_order_relaxed);
        s.recorded = g.recorded; s.quietEvents = g.quietEvents; s.ringTotal = g.ringTotal; s.execTotal = g.execTotal;
        s.nodesDropped = g.nodesDropped; s.objsDropped = g.objsDropped; s.badOffset = g.badOffset; s.noThread = g.noThread; s.stackOverflow = g.stackOverflow;
        s.qpc0 = g.qpc0; s.qpcFreq = g.qpcFreq;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        const int64_t end = (s.running || !g.qpcStop) ? now.QuadPart : g.qpcStop;
        s.elapsed = g.qpcFreq ? double(end - g.qpc0) / double(g.qpcFreq) : 0.0;
        const size_t nEv = (size_t)(std::min)((uint64_t)kRingSize, g.ringTotal);
        for (size_t k = 0; k < nEv; ++k) s.events[k] = g.ring[(g.ringTotal - nEv + k) % kRingSize];
        const size_t nEx = (size_t)(std::min)((uint64_t)kExecRing, g.execTotal);
        for (size_t k = 0; k < nEx; ++k) s.execs[k] = g.execs[(g.execTotal - nEx + k) % kExecRing];
        memcpy(s.nodes.data(), g.nodes, sizeof(NodeRec) * kNodeSlots);
        memcpy(s.objs.data(), g.objs, sizeof(ObjRec) * kObjSlots);
        const uint32_t nFn = (std::min)(g.fnCount, kMaxFunctions);
        memcpy(s.fnCalls.data(), g.fnCalls, sizeof(uint32_t) * nFn);
        for (int i = 0; i < kMaxThreads; ++i)
            for (int d = 0; d < g.thr[i].depth; ++d) { s.openLastNode.push_back(g.thr[i].st[d].lastNodeSlot); s.openIds.push_back(g.thr[i].st[d].id); }
        if (reset) ResetLocked();
        ReleaseSRWLockExclusive(&g.lock);
        s.events.resize(nEv); s.execs.resize(nEx); s.fnCalls.resize(nFn);
        for (int32_t slot : s.openLastNode) if (slot >= 0 && (uint32_t)slot < kNodeSlots) ++s.nodes[(size_t)slot].ends;
    }
}

#ifndef DEVKITAPI_TRACE_SELFTEST   // --------------------------------------------------- partie liee au moteur (DLL seulement)

namespace bptrace {
    typedef void* (*GetDebugData_t)(void* cls);
    typedef bool  (*DbgIsValid_t)(const void* dbg);
    typedef void* (*FindNode_t)(const void* dbg, void* fn, int codeOffset, bool allowImpreciseHit);
    typedef void* (*FindPin_t)(const void* dbg, void* fn, int codeOffset);
    // Titre lisible d'un noeud (2026-12-06) : FText UEdGraphNode::GetNodeTitle(ENodeTitleType::Type) const est VIRTUELLE.
    // Case 93 de la table virtuelle, prouvee sur UEdGraphNode (Engine 0xD35920) et UK2Node_CallFunction (BlueprintGraph
    // 0x10DDA0) ; reverifiee a l'execution sur l'objet par defaut de EdGraphNode avant le 1er appel, sinon pas de titre.
    typedef void* (*NodeTitle_t)(void* node, void* outText, int titleType);      // rcx = noeud, rdx = FText rendu, r8d = type
    typedef const FStringRaw* (*TextToString_t)(const void* text);
    typedef void  (*TextDtor_t)(void* text);
    static const int kTitleSlot = 93, kTitleListView = 1;                        // ENodeTitleType::ListView = une seule ligne

    struct TraceApi {
        void** natives = nullptr; Exec_t orig[K_COUNT] = { nullptr, nullptr, nullptr, nullptr };
        GetDebugData_t GetDebugData = nullptr; DbgIsValid_t IsValid = nullptr;
        FindNode_t FindNode = nullptr; FindPin_t FindPin = nullptr, FindMacro = nullptr;
        bool tried = false, ok = false, names = false; std::string missing;
        void* BaseNodeTitle = nullptr; TextToString_t TextToString = nullptr; TextDtor_t TextDtor = nullptr;
        int titleState = 0;                                    // 0 = pas encore verifie, 1 = utilisable, -1 = refuse
        void Init()
        {
            if (tried) return;
            tried = true;
            const wchar_t* co = L"UE4Editor-CoreUObject.dll"; const wchar_t* en = L"UE4Editor-Engine.dll";
            const wchar_t* cr = L"UE4Editor-Core.dll";
            struct R { const wchar_t* dll; const char* sym; void** dst; bool required; };
            const R tab[] = {
                { co, "?GNatives@@3PAP8UObject@@EAAXAEAUFFrame@@QEAX@ZA",                 (void**)&natives,        true },
                { co, "?execTracepoint@UObject@@QEAAXAEAUFFrame@@QEAX@Z",                (void**)&orig[K_NODE],   true },
                { co, "?execWireTracepoint@UObject@@QEAAXAEAUFFrame@@QEAX@Z",            (void**)&orig[K_WIRE],   true },
                { co, "?execBreakpoint@UObject@@QEAAXAEAUFFrame@@QEAX@Z",                (void**)&orig[K_BREAK],  true },
                { co, "?execPushExecutionFlow@UObject@@QEAAXAEAUFFrame@@QEAX@Z",         (void**)&orig[K_ENTRY],  true },
                { en, "?GetDebugData@UBlueprintGeneratedClass@@QEAAAEAUFBlueprintDebugData@@XZ", (void**)&GetDebugData, false },
                { en, "?IsValid@FBlueprintDebugData@@QEBA_NXZ",                          (void**)&IsValid,        false },
                { en, "?FindSourceNodeFromCodeLocation@FBlueprintDebugData@@QEBAPEAVUEdGraphNode@@PEAVUFunction@@H_N@Z", (void**)&FindNode, false },
                { en, "?FindExecPinFromCodeLocation@FBlueprintDebugData@@QEBAPEAVUEdGraphPin@@PEAVUFunction@@H@Z",       (void**)&FindPin,  false },
                { en, "?FindMacroSourceNodeFromCodeLocation@FBlueprintDebugData@@QEBAPEAVUEdGraphNode@@PEAVUFunction@@H@Z", (void**)&FindMacro, false },
                { en, "?GetNodeTitle@UEdGraphNode@@UEBA?AVFText@@W4Type@ENodeTitleType@@@Z", (void**)&BaseNodeTitle, false },
                { cr, "?ToString@FText@@QEBAAEBVFString@@XZ",                              (void**)&TextToString,  false },
                { cr, "??1FText@@QEAA@XZ",                                                 (void**)&TextDtor,      false },
            };
            ok = true;
            for (const R& r : tab) {
                *r.dst = (void*)Resolve(r.dll, r.sym);
                if (!*r.dst) { missing += std::string(r.sym) + " "; if (r.required) ok = false; }
            }
            names = GetDebugData && FindNode;
            if (!missing.empty()) FileLog("trace: exports manquants : %s", missing.c_str());
        }
    };
    static TraceApi& TApi() { static TraceApi a; return a; }

    // Appels du moteur a la lecture : jamais d'objet C++ a destructeur dans une fonction __try.
    static void* FindNodeSEH(FindNode_t f, const void* dbg, void* fn, int off)
    {
        __try { return f(dbg, fn, off, false); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    static void* FindPinSEH(FindPin_t f, const void* dbg, void* fn, int off)
    {
        __try { return f(dbg, fn, off); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    static bool DbgValidSEH(DbgIsValid_t f, const void* dbg)
    {
        __try { return f(dbg); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Appel de GetNodeTitle : le FText est rendu dans un tampon de la pile, lu par FText::ToString, puis detruit par ~FText.
    // Rend le nombre de caracteres copies dans out, -1 si faute.
    static int NodeTitleSEH(void* node, TextToString_t toStr, TextDtor_t dtor, wchar_t* out, int cap)
    {
        __try {
            NodeTitle_t f = (NodeTitle_t)(*(void***)node)[kTitleSlot];
            alignas(16) unsigned char text[256];
            memset(text, 0, sizeof(text));
            f(node, text, kTitleListView);
            const FStringRaw* str = toStr(text);
            int n = 0;
            if (str && str->Data && str->Num > 1) { n = str->Num - 1; if (n > cap) n = cap; memcpy(out, str->Data, (size_t)n * sizeof(wchar_t)); }
            dtor(text);
            return n;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    static void* VtSlotSEH(void* obj, int slot)
    {
        __try { return (*(void***)obj)[slot]; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    // Les titres ne servent que si la case 93 de l'objet par defaut de EdGraphNode EST l'export GetNodeTitle de ce build.
    static bool TitlesUsable()
    {
        TraceApi& ea = TApi();
        if (ea.titleState) return ea.titleState > 0;
        ea.titleState = -1;
        if (!ea.BaseNodeTitle || !ea.TextToString || !ea.TextDtor) return false;
        void* cls = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/Engine.EdGraphNode", false);
        void* cdo = cls ? Api3().GetDefaultObject(cls, true) : nullptr;
        if (!cdo || VtSlotSEH(cdo, kTitleSlot) != ea.BaseNodeTitle) {
            FileLog("trace: titres de noeuds refuses (case %d de la table virtuelle != UEdGraphNode::GetNodeTitle)", kTitleSlot);
            return false;
        }
        ea.titleState = 1;
        return true;
    }
    static std::string NodeTitle(void* node)
    {
        if (!node || !TitlesUsable()) return std::string();
        wchar_t w[200];
        const int n = NodeTitleSEH(node, TApi().TextToString, TApi().TextDtor, w, 200);
        if (n < 0) { TApi().titleState = -1; FileLog("trace: faute dans GetNodeTitle, titres coupes"); return std::string(); }
        std::string t = WideToUtf8(w, n);
        for (char& ch : t) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
        return t;
    }

    static std::string Lower(std::string s) { for (char& ch : s) ch = (char)tolower((unsigned char)ch); return s; }
    // "/Game/X/BP.BP_C:Fonction" -> "BP_C.Fonction"
    static std::string ShortFn(const std::string& path, const std::string& fallbackName)
    {
        const size_t colon = path.rfind(':');
        if (colon == std::string::npos) return fallbackName;
        const size_t dot = path.rfind('.', colon);
        const std::string fname = path.substr(colon + 1);
        return (dot != std::string::npos && dot < colon) ? path.substr(dot + 1, colon - dot - 1) + "." + fname : fname;
    }
    struct NodeInfo { std::string node, graph, pin, macro, title; };

    static void Shutdown()
    {
        Cold& c = C();
        if (!c.natives) return;
        int restored = 0, foreign = 0; bool was = false;
        StopSession(restored, foreign, was);
        if (was) FileLog("trace: shutdown -> %d pointer(s) restored, %d foreign", restored, foreign);
    }

    static bool Run(Command* c);
}

// Appelee par ShutdownModule : aucune case de GNatives ne doit rester vers la DLL quand elle est dechargee.
static void TraceShutdown() { bptrace::Shutdown(); }

static bool TraceCommand(Command* c)
{
    if (c->cmd != "trace_start" && c->cmd != "trace_read" && c->cmd != "trace_stop") return false;
    return bptrace::Run(c);
}

static bool bptrace::Run(Command* c)
{
    Cold& cold = C();

    // trace_stop d'abord : il doit TOUJOURS pouvoir remettre les pointeurs (meme editeur pas pret).
    if (c->cmd == "trace_stop") {
        int restored = 0, foreign = 0; bool was = false;
        StopSession(restored, foreign, was);
        FileLog("trace: stop -> %d restored, %d foreign (%llu events, %llu faults)", restored, foreign,
                (unsigned long long)g.recorded, (unsigned long long)g.faults.load());
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"was_running\":" + std::string(was ? "true" : "false")
            + ",\"restored\":" + std::to_string(restored) + ",\"foreign\":" + std::to_string(foreign)
            + ",\"recorded\":" + std::to_string(g.recorded) + ",\"faults\":" + std::to_string(g.faults.load()) + "}");
        return true;
    }

    Api().Init(); Api3().Init();
    if (!Api().ok || !EditorReady()) { c->reply = ErrReply(c, "editor not ready"); return true; }
    if (!Api3().ok) { c->reply = ErrReply(c, "exports not resolved: " + Api3().missing); return true; }
    TraceApi& ea = TApi(); ea.Init();

    if (c->cmd == "trace_start") {
        if (!ea.ok) { c->reply = ErrReply(c, "exports not resolved: " + ea.missing); return true; }
        const JsonValue* tv = ArgStr(c->args, "target");
        if (!tv) { c->reply = ErrReply(c, "missing target (path prefix under /Game/, several separated by ;)"); return true; }
        std::vector<std::string> prefixes = spy::SplitList(tv->str);
        for (std::string& p : prefixes) {
            for (char& ch : p) if (ch == '\\') ch = '/';
            if (p.compare(0, 6, "/Game/") != 0 || p.size() < 8) { c->reply = ErrReply(c, "each target must start with /Game/: " + p); return true; }
        }
        const JsonValue* ev = JsonGet(c->args, "exclude");
        const JsonValue* qv = JsonGet(c->args, "quiet");
        const std::vector<std::string> exclude = spy::SplitList(ev ? ev->str : "");
        const std::vector<std::string> quiet = spy::SplitList(qv ? qv->str : "ReceiveTick;BlueprintUpdateAnimation");
        const bool entries = ArgBool(c->args, "entries", true), wires = ArgBool(c->args, "wires", true);
        int maxFns = ArgInt(c->args, "max_functions", 4096);
        if (maxFns < 1) maxFns = 1;
        if (maxFns > (int)kMaxFunctions) maxFns = (int)kMaxFunctions;

        void* funcClass = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/CoreUObject.Function", false);
        unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
        if (!funcClass || !arr || !arr->Objects) { c->reply = ErrReply(c, "exports not resolved (UFunction / GUObjectArray)"); return true; }
        void* bpgc = Api3().UBlueprintGeneratedClassClass();

        // Inventaire des fonctions visees : toute UFunction chargee qui a du bytecode (Script.Num > 0) sous target.
        std::vector<Fn> found; int excluded = 0, matched = 0;
        for (int i = 0; i < arr->NumElements; ++i) {
            void* o = unlock::ObjAt(arr, i);
            if (!o || unlock::At<void*>(o, unlock::kObjClass) != funcClass) continue;
            const int32_t num = unlock::At<int32_t>(o, kScriptNum);
            const uint8_t* script = unlock::At<const uint8_t*>(o, kScriptData);
            if (num <= 0 || !script) continue;
            const std::string path = PathNameOf(o);
            bool match = false;
            for (const std::string& p : prefixes) if (path.compare(0, p.size(), p) == 0) { match = true; break; }
            if (!match) continue;
            if (path.find(".SKEL_") != std::string::npos || path.find("REINST_") != std::string::npos
                || path.find("TRASHCLASS") != std::string::npos || path.find("PLACEHOLDER") != std::string::npos) continue;
            const size_t colon = path.rfind(':');
            const std::string fname = colon == std::string::npos ? NameOf(o) : path.substr(colon + 1);
            if (spy::InList(exclude, fname)) { ++excluded; continue; }
            ++matched;
            if ((int)found.size() >= maxFns) continue;               // on compte tout, pour un message d'erreur exact
            Fn f;
            f.fn = o; f.index = unlock::At<int32_t>(o, kObjIndex); f.script = script; f.scriptNum = num;
            f.firstOp = script[0];
            for (int32_t k = 0; k < num && !f.traceOps; ++k) f.traceOps = (script[k] == 0x5E || script[k] == 0x5A || script[k] == 0x50);
            f.quiet = spy::InList(quiet, fname);
            f.path = path; f.shortName = ShortFn(path, fname);
            void* outer = Api3().GetOuterObj(o);
            for (int d = 0; d < 4 && outer && !(bpgc && Api3().IsA(outer, bpgc)); ++d) outer = Api3().GetOuterObj(outer);
            if (outer) {
                f.cls = outer; f.clsIndex = unlock::At<int32_t>(outer, kObjIndex); f.clsCls = unlock::At<void*>(outer, kObjClass);
                f.clsName = NameOf(outer);
            }
            found.push_back(f);
        }
        if (found.empty()) {
            c->reply = ErrReply(c, "no loaded Blueprint function with bytecode matches " + tv->str + " (load the Blueprint or start the PIE first)");
            return true;
        }
        if (matched > maxFns) {
            c->reply = ErrReply(c, "target matches " + std::to_string(matched) + " functions, more than max_functions=" + std::to_string(maxFns)
                + " (hard limit " + std::to_string(kMaxFunctions) + "): narrow the target - nothing changed");
            return true;
        }

        // Bilan avant la pose : donnees de debogage par classe, opcodes de trace, marqueur d'entree.
        int withOps = 0, noEntry = 0, nQuiet = 0, classes = 0, classesDbg = 0;
        std::unordered_map<void*, bool> clsDbg; std::string noDbg = "["; int noDbgShown = 0;
        for (const Fn& f : found) {
            if (f.traceOps) ++withOps;
            if (f.firstOp != 0x4C) ++noEntry;
            if (f.quiet) ++nQuiet;
            if (!f.cls || clsDbg.count(f.cls)) continue;
            const bool has = ea.GetDebugData && ea.IsValid && DbgValidSEH(ea.IsValid, ea.GetDebugData(f.cls));
            clsDbg[f.cls] = has; ++classes;
            if (has) ++classesDbg;
            else if (noDbgShown < 30) { noDbg += (noDbgShown ? "," : "") + JsonStr(f.clsName); ++noDbgShown; }
        }
        noDbg += "]";
        std::string sample = "[";
        for (size_t i = 0, shown = 0; i < found.size() && shown < 25; ++i) {
            if (!found[i].traceOps) continue;
            sample += (shown ? "," : "") + JsonStr(found[i].shortName); ++shown;
        }
        sample += "]";
        const size_t nFound = found.size();

        int prevRestored = 0; std::string err;
        if (!StartSession(ea.natives, ea.orig, found, entries, wires, prevRestored, err)) { c->reply = ErrReply(c, err); return true; }
        cold.target = tv->str; cold.funcClass = funcClass;
        std::string hooks = "[";
        for (int k = 0, shown = 0; k < K_COUNT; ++k) if (cold.installed[k]) { hooks += (shown++ ? "," : "") + JsonStr(Hex(kOpcode[k])); }
        hooks += "]";
        FileLog("trace: start target=%s -> %zu function(s), %d with trace opcodes, %d class(es) (%d with debug data), hooks %s",
                tv->str.c_str(), nFound, withOps, classes, classesDbg, hooks.c_str());
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"target\":" + JsonStr(tv->str) + ",\"functions\":" + std::to_string(nFound)
            + ",\"with_trace_ops\":" + std::to_string(withOps) + ",\"no_entry_marker\":" + std::to_string(noEntry)
            + ",\"quiet\":" + std::to_string(nQuiet) + ",\"excluded\":" + std::to_string(excluded)
            + ",\"classes\":" + std::to_string(classes) + ",\"classes_with_debug_data\":" + std::to_string(classesDbg)
            + ",\"no_debug_data\":" + noDbg + ",\"node_names\":" + (ea.names ? "true" : "false")
            + ",\"hooks\":" + hooks + ",\"previous_restored\":" + std::to_string(prevRestored) + ",\"sample\":" + sample + "}");
        return true;
    }

    // ---------------------------------------------------------------------------------------------------------- trace_read
    const int nExecs = ArgInt(c->args, "executions", 30), top = ArgInt(c->args, "top", 40), recent = ArgInt(c->args, "recent", 60);
    const int pathMax = (std::max)(8, ArgInt(c->args, "path_max", 60));
    const bool reset = ArgBool(c->args, "reset", false), stubs = ArgBool(c->args, "stubs", false);
    const JsonValue* fv = ArgStr(c->args, "contains"); const JsonValue* wv = ArgStr(c->args, "world");
    const std::string contains = Lower(fv ? fv->str : ""), wantWorld = Lower(wv ? wv->str : "");
    Snap snap; TakeSnapshot(snap, reset);
    const std::vector<Fn>& fns = cold.fns;
    auto has = [&](const std::string& hay) { return contains.empty() || Lower(hay).find(contains) != std::string::npos; };
    auto fnName = [&](int fi) { return (fi >= 0 && (size_t)fi < fns.size()) ? fns[(size_t)fi].shortName : std::string("?"); };

    // Table de debogage de la classe proprietaire de chaque fonction (nullptr = fonction ou classe disparue / recompilee).
    std::vector<void*> dbgOf(fns.size(), nullptr); std::vector<char> dbgTried(fns.size(), 0);
    auto debugData = [&](int fi) -> void* {
        if (fi < 0 || (size_t)fi >= fns.size()) return nullptr;
        if (dbgTried[(size_t)fi]) return dbgOf[(size_t)fi];
        dbgTried[(size_t)fi] = 1;
        const Fn& f = fns[(size_t)fi];
        if (!ea.names || !f.cls || !spy::Alive(f.fn, f.index, cold.funcClass) || !spy::Alive(f.cls, f.clsIndex, f.clsCls)) return nullptr;
        if (unlock::At<const uint8_t*>(f.fn, kScriptData) != f.script || unlock::At<int32_t>(f.fn, kScriptNum) != f.scriptNum) return nullptr;
        return dbgOf[(size_t)fi] = ea.GetDebugData(f.cls);
    };
    std::unordered_map<uint64_t, NodeInfo> infoCache; uint64_t unresolved = 0;
    auto nodeInfo = [&](int fi, uint32_t off, uint8_t kind) -> const NodeInfo& {
        const uint64_t key = ((uint64_t)(uint32_t)(fi + 1) << 32) | off;
        auto it = infoCache.find(key);
        if (it != infoCache.end()) return it->second;
        NodeInfo ni;
        if (void* dbg = debugData(fi)) {
            void* fn = fns[(size_t)fi].fn;
            void* node = FindNodeSEH(ea.FindNode, dbg, fn, (int)off);
            void* pin = (kind == K_WIRE && ea.FindPin) ? FindPinSEH(ea.FindPin, dbg, fn, (int)off) : nullptr;
            if (pin) { ni.pin = GetStrProp(pin, "PinName"); if (!node) node = Api3().GetOuterObj(pin); }
            if (node) { ni.node = NameOf(node); ni.title = NodeTitle(node); if (void* gph = Api3().GetOuterObj(node)) ni.graph = NameOf(gph); }
            if (void* m = ea.FindMacro ? FindPinSEH(ea.FindMacro, dbg, fn, (int)off) : nullptr) if (m != node) ni.macro = NameOf(m);
        }
        if (ni.node.empty()) ++unresolved;
        return infoCache.emplace(key, ni).first->second;
    };
    auto label = [&](const NodeInfo& ni, uint32_t off) -> std::string {
        if (ni.node.empty()) return "@" + Hex(off);
        if (ni.title.empty()) return ni.node;
        return ni.title + " <" + (ni.node.compare(0, 7, "K2Node_") == 0 ? ni.node.substr(7) : ni.node) + ">";
    };

    // Objets : nom + monde, d'apres les noms notes au 1er passage (lisibles meme apres la fin du PIE).
    struct ObjInfo { std::string name, world; bool done = false; };
    std::vector<ObjInfo> objInfo(snap.objs.size());
    auto objOf = [&](int oi) -> const ObjInfo& {
        static const ObjInfo none{ "?", "?", true };
        if (oi < 0 || (size_t)oi >= objInfo.size() || !snap.objs[(size_t)oi].obj) return none;
        ObjInfo& o = objInfo[(size_t)oi];
        if (!o.done) { o.done = true; o.name = spy::FNameStr(snap.objs[(size_t)oi].name); o.world = spy::WorldOf(spy::FNameStr(snap.objs[(size_t)oi].pkg)); }
        return o;
    };
    unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
    std::unordered_map<void*, std::string> callerCache;
    auto callerName = [&](const ExecRec& e) -> std::string {
        if (!e.callerFn) return "";
        auto it = callerCache.find(e.callerFn);
        if (it != callerCache.end()) return it->second;
        std::string name = "?";
        const int fi = FnIndexLocked(e.callerFn);                   // fil principal, session figee : lecture sans verrou sans danger
        if (fi >= 0 && (size_t)fi < fns.size()) name = fns[(size_t)fi].shortName;
        else if (arr && e.callerIndex >= 0 && e.callerIndex < arr->NumElements && unlock::ObjAt(arr, e.callerIndex) == e.callerFn
                 && unlock::At<void*>(e.callerFn, kObjClass) == cold.funcClass) name = ShortFn(PathNameOf(e.callerFn), NameOf(e.callerFn));
        return callerCache[e.callerFn] = name;
    };

    // Evenements par execution (pour reconstruire le chemin de noeuds).
    std::unordered_map<uint32_t, std::vector<uint32_t>> evOf;
    for (size_t i = 0; i < snap.events.size(); ++i) if (snap.events[i].exec) evOf[snap.events[i].exec].push_back((uint32_t)i);
    std::unordered_map<uint32_t, bool> isOpen;
    for (uint32_t id : snap.openIds) isOpen[id] = true;

    // Executions, de la plus recente a la plus ancienne ; on garde les nExecs premieres qui passent les filtres.
    std::vector<std::string> execJson;
    for (size_t k = snap.execs.size(); k-- > 0 && (int)execJson.size() < (std::max)(0, nExecs); ) {
        const ExecRec& e = snap.execs[k];
        if (!e.id || (!stubs && e.nodes == 0)) continue;
        const ObjInfo& ob = objOf(e.obj);
        if (!wantWorld.empty() && Lower(ob.world) != wantWorld) continue;
        std::vector<std::string> steps; std::string lastStepNode; bool lastHasPin = true;
        size_t seenEv = 0;
        auto f = evOf.find(e.id);
        if (f != evOf.end()) {
            for (uint32_t idx : f->second) {
                const Ev& x = snap.events[idx];
                ++seenEv;
                if (x.kind == K_ENTRY) continue;
                const NodeInfo& ni = nodeInfo(x.fn, x.off, x.kind);
                const std::string name = label(ni, x.off);
                if (x.kind == K_WIRE) {
                    const std::string pin = "[" + (ni.pin.empty() ? std::string("wire") : ni.pin) + "]";
                    if (!steps.empty() && lastStepNode == name && !lastHasPin) { steps.back() += pin; lastHasPin = true; }
                    else { steps.push_back(name + pin); lastStepNode = name; lastHasPin = true; }
                } else { steps.push_back(name); lastStepNode = name; lastHasPin = false; }
            }
        }
        std::string path;
        if (seenEv < e.events) path = "... > ";                      // debut sorti de la chronologie
        const size_t n = steps.size(), headN = 6, tailN = (size_t)pathMax - headN;
        for (size_t i = 0; i < n; ++i) {
            if (n > (size_t)pathMax && i == headN) { path += "...(+" + std::to_string(n - (size_t)pathMax) + ")... > "; i = n - tailN; }
            path += steps[i]; if (i + 1 < n) path += " > ";
        }
        const std::string fname = fnName(e.fn), from = callerName(e);
        NodeInfo lastNode; if (e.nodes) lastNode = nodeInfo(e.fn, e.lastNodeOff, K_NODE);
        std::string lastPin; if (e.events && e.lastKind == K_WIRE) lastPin = nodeInfo(e.fn, e.lastOff, K_WIRE).pin;
        if (!has(fname) && !has(ob.name) && !has(from) && !has(path)) continue;
        std::string j = "{\"id\":" + std::to_string(e.id) + ",\"t\":" + shot::Num(snap.Sec(e.t0), "%.3f")
            + ",\"dur_ms\":" + shot::Num(snap.qpcFreq ? double(e.t1 - e.t0) * 1000.0 / double(snap.qpcFreq) : 0.0, "%.2f")
            + ",\"world\":\"" + ob.world + "\",\"object\":" + JsonStr(ob.name) + ",\"function\":" + JsonStr(fname);
        if (!from.empty()) j += ",\"from\":" + JsonStr(from);
        j += ",\"depth\":" + std::to_string((int)e.depth) + ",\"entry\":" + (e.entry ? "true" : "false")
           + ",\"open\":" + ((!e.closed && isOpen.count(e.id)) ? "true" : "false")
           + ",\"nodes\":" + std::to_string(e.nodes) + ",\"events\":" + std::to_string(e.events);
        if (e.nodes) {
            j += ",\"last_node\":" + JsonStr(label(lastNode, e.lastNodeOff)) + ",\"last_graph\":" + JsonStr(lastNode.graph)
               + ",\"last_offset\":" + std::to_string(e.lastNodeOff);
            if (!lastPin.empty()) j += ",\"last_pin\":" + JsonStr(lastPin);
        }
        j += ",\"path\":" + JsonStr(path) + "}";
        execJson.push_back(j);
    }
    std::string executions = "[";
    for (size_t i = execJson.size(); i-- > 0; ) { executions += execJson[i]; if (i) executions += ","; }   // ordre chronologique
    executions += "]";

    // Compteurs par noeud (les plus executes d'abord).
    std::vector<size_t> nOrder; size_t nodesDistinct = 0;
    for (size_t i = 0; i < snap.nodes.size(); ++i) if (snap.nodes[i].key) { ++nodesDistinct; nOrder.push_back(i); }
    std::sort(nOrder.begin(), nOrder.end(), [&](size_t a, size_t b) {
        return snap.nodes[a].hits != snap.nodes[b].hits ? snap.nodes[a].hits > snap.nodes[b].hits : snap.nodes[a].order < snap.nodes[b].order; });
    std::string nodes = "["; int nShown = 0;
    for (size_t i = 0; i < nOrder.size() && nShown < top; ++i) {
        const NodeRec& r = snap.nodes[nOrder[i]];
        const int fi = (int)(uint32_t)(r.key >> 32) - 1; const uint32_t off = (uint32_t)r.key;
        const NodeInfo& ni = nodeInfo(fi, off, r.kind);
        const std::string fname = fnName(fi), name = label(ni, off);
        if (!has(fname) && !has(name) && !has(ni.graph)) continue;
        nodes += (nShown++ ? "," : "") + std::string("{\"function\":") + JsonStr(fname) + ",\"graph\":" + JsonStr(ni.graph) + ",\"node\":" + JsonStr(name)
               + ",\"kind\":\"" + kKindName[r.kind < K_COUNT ? r.kind : 0] + "\"";
        if (!ni.pin.empty()) nodes += ",\"pin\":" + JsonStr(ni.pin);
        if (!ni.macro.empty()) nodes += ",\"macro_node\":" + JsonStr(ni.macro);
        nodes += ",\"offset\":" + std::to_string(off) + ",\"hits\":" + std::to_string(r.hits) + ",\"last_of\":" + std::to_string(r.ends) + "}";
    }
    nodes += "]";

    // Entrees par fonction (opcode 0x4C a l'offset 0) : y compris les stubs d'events, qui n'ont pas de noeud.
    std::vector<int> cOrder;
    for (size_t i = 0; i < snap.fnCalls.size() && i < fns.size(); ++i) if (snap.fnCalls[i] && has(fns[i].shortName)) cOrder.push_back((int)i);
    std::sort(cOrder.begin(), cOrder.end(), [&](int a, int b) { return snap.fnCalls[(size_t)a] > snap.fnCalls[(size_t)b]; });
    std::string calls = "[";
    for (size_t i = 0; i < cOrder.size() && (int)i < top; ++i)
        calls += (i ? "," : "") + std::string("{\"function\":") + JsonStr(fns[(size_t)cOrder[i]].shortName) + ",\"calls\":" + std::to_string(snap.fnCalls[(size_t)cOrder[i]])
               + (fns[(size_t)cOrder[i]].quiet ? ",\"quiet\":true" : "") + "}";
    calls += "]";

    // Chronologie brute (derniers evenements, du plus ancien au plus recent).
    std::vector<size_t> tl;
    for (size_t i = snap.events.size(); i-- > 0 && (int)tl.size() < (std::max)(0, recent); ) {
        const Ev& x = snap.events[i];
        const ObjInfo& ob = objOf(x.obj);
        if (!wantWorld.empty() && Lower(ob.world) != wantWorld) continue;
        if (!contains.empty()) {
            const std::string name = x.kind == K_ENTRY ? std::string() : label(nodeInfo(x.fn, x.off, x.kind), x.off);
            if (!has(fnName(x.fn)) && !has(ob.name) && !has(name)) continue;
        }
        tl.push_back(i);
    }
    std::string timeline = "[";
    for (size_t k = tl.size(); k-- > 0; ) {
        const Ev& x = snap.events[tl[k]];
        const ObjInfo& ob = objOf(x.obj);
        timeline += std::string("{\"t\":") + shot::Num(snap.Sec(x.t), "%.3f") + ",\"exec\":" + std::to_string(x.exec) + ",\"world\":\"" + ob.world
                  + "\",\"object\":" + JsonStr(ob.name) + ",\"function\":" + JsonStr(fnName(x.fn)) + ",\"kind\":\"" + kKindName[x.kind < K_COUNT ? x.kind : 0] + "\"";
        if (x.kind != K_ENTRY) {
            const NodeInfo& ni = nodeInfo(x.fn, x.off, x.kind);
            timeline += ",\"node\":" + JsonStr(label(ni, x.off));
            if (!ni.pin.empty()) timeline += ",\"pin\":" + JsonStr(ni.pin);
        }
        timeline += ",\"offset\":" + std::to_string(x.off) + "}";
        if (k) timeline += ",";
    }
    timeline += "]";

    std::string hooks = "[";
    for (int k = 0, shown = 0; k < K_COUNT; ++k) if (cold.installed[k]) { hooks += (shown++ ? "," : "") + JsonStr(Hex(kOpcode[k])); }
    hooks += "]";
    const uint64_t kept = snap.events.size();
    c->reply = MakeReply(c->idJson, true, "\"result\":{\"running\":" + std::string(snap.running ? "true" : "false") + ",\"target\":" + JsonStr(cold.target)
        + ",\"elapsed_s\":" + shot::Num(snap.elapsed, "%.1f") + ",\"functions\":" + std::to_string(fns.size()) + ",\"hooks\":" + hooks
        + ",\"seen\":{\"node\":" + std::to_string(snap.seen[K_NODE]) + ",\"wire\":" + std::to_string(snap.seen[K_WIRE])
        + ",\"breakpoint\":" + std::to_string(snap.seen[K_BREAK]) + ",\"entry\":" + std::to_string(snap.seen[K_ENTRY]) + "}"
        + ",\"recorded\":" + std::to_string(snap.recorded) + ",\"quiet_events\":" + std::to_string(snap.quietEvents)
        + ",\"timeline_total\":" + std::to_string(snap.ringTotal) + ",\"timeline_lost\":" + std::to_string(snap.ringTotal - kept)
        + ",\"executions_total\":" + std::to_string(snap.execTotal) + ",\"nodes_distinct\":" + std::to_string(nodesDistinct)
        + ",\"unresolved\":" + std::to_string(unresolved) + ",\"faults\":" + std::to_string(snap.faults)
        + ",\"dropped\":{\"nodes\":" + std::to_string(snap.nodesDropped) + ",\"objects\":" + std::to_string(snap.objsDropped)
        + ",\"bad_offset\":" + std::to_string(snap.badOffset) + ",\"no_thread\":" + std::to_string(snap.noThread)
        + ",\"stack_overflow\":" + std::to_string(snap.stackOverflow) + "}"
        + ",\"executions\":" + executions + ",\"nodes\":" + nodes + ",\"calls\":" + calls + ",\"timeline\":" + timeline
        + (reset ? ",\"reset\":true" : "") + "}");
    return true;
}

#endif // DEVKITAPI_TRACE_SELFTEST
