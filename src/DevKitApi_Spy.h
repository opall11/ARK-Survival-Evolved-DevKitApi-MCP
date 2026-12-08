// DevKitApi_Spy.h — « espion » (2026-11-22) : note quelles fonctions / quels events BLUEPRINT tournent, sur quel objet, combien
// de fois, cote serveur ou client. Aucun octet de code du moteur n'est modifie : on change un POINTEUR de donnees par fonction.
//   {"cmd":"spy_start","target":"/Game/Mods/MyMod/;/Game/...","exclude":"NomA;NomB","quiet":"ReceiveTick;...","max_functions":20000}
//   {"cmd":"spy_read","top":40,"recent":60,"contains":"Buff","reset":false}
//   {"cmd":"spy_stop"}
// - target : un ou plusieurs debuts de chemin (separes par ;), chacun sous /Game/. Toutes les fonctions Blueprint dont le chemin
//   commence ainsi sont espionnees (classes SKEL_/REINST_/TRASHCLASS ignorees). exclude = noms de fonctions a ne pas espionner.
// - quiet : fonctions comptees mais absentes de la chronologie (trop frequentes). Defaut : ReceiveTick;BlueprintUpdateAnimation.
// - spy_read : "functions" (appels par fonction), "never_called" (fonctions espionnees jamais appelees), "objects" (paires
//   fonction + objet avec le monde server/client), "timeline" (derniers appels dans l'ordre, sans les quiet). Lisible apres stop.
// - spy_stop remet tous les pointeurs ; ShutdownModule le fait aussi (fermeture du DevKit).
//
// PREUVES (desassemblage capstone de UE4Editor-CoreUObject.dll, 2026-11-22) :
//  - UFunction::Invoke(UObject* Obj, FFrame& Stack, void* Result) [0xB2A40] : sauve Stack+0x88 (FFrame::CurrentNativeFunction),
//    y ecrit la UFunction, puis `call [Function+0xC0]` (rcx = Obj, rdx = &Stack, r8 = Result) -> UFunction::Func = +0xC0,
//    pointeur de 8 o (pas d'ajustement de this). Dans notre relais, la fonction appelee = [Stack+0x88].
//  - Une fonction Blueprint a Func = &UObject::ProcessInternal (export ?ProcessInternal@UObject@@QEAAXAEAUFFrame@@QEAX@Z, 0x153D20).
//    On remplace Func par SpyHook (meme convention d'appel) qui note l'appel puis appelle ProcessInternal.
//  - UObject::ProcessEvent [0x152ED0] passe par Invoke (appels a 0x153909 / 0x153A9D) -> VU : events lances par le jeu
//    (BeginPlay, Tick, accroches bUseBP*, RPC recus, timers, delegues, touches, `ke *`, call_function).
//  - UObject::CallFunction [0x126EF0] appelle ProcessInternal EN DIRECT pour une fonction script (0x12789A) -> PAS VU : un appel
//    d'une fonction Blueprint par une autre DANS le graph (seul le natif passe par Invoke, 0x127338). Limite assumee.
//  - UObjectBase : InternalIndex +0x0C, Class +0x10, Name +0x18 (FName 12 o), Outer +0x28 (refs\layouts.md).
//    Objet vivant a la lecture = GUObjectArray[InternalIndex] == pointeur ET meme classe ; sinon on rend les noms notes au 1er appel.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>

namespace spy {
    constexpr size_t kFuncPtr = 0xC0, kFrameCurrentNative = 0x88;
    constexpr size_t kObjIndex = 0x0C, kObjClass = 0x10, kObjName = 0x18, kObjOuter = 0x28;
    constexpr size_t kMaxPairs = 50000, kRingSize = 8192;

    typedef void        (*Native_t)(void* self, void* stack, void* result);
    typedef FStringRaw* (*FNameToString_t)(const FNameRaw* self, FStringRaw* out);

    struct Hooked { void* fn; int32_t index; void* orig; bool quiet; std::string path, shortName; };
    struct Rec {
        uint64_t count = 0; double first = 0, last = 0; int slot = -1;
        int32_t objIndex = -1; void* cls = nullptr; FNameRaw objName{}, clsName{}, pkgName{};
    };
    struct Event { double t; int slot; void* obj; };
    struct PairKey {
        void* fn; void* obj;
        bool operator==(const PairKey& o) const { return fn == o.fn && obj == o.obj; }
    };
    struct PairHash {
        size_t operator()(const PairKey& k) const { return (size_t)k.fn * 1000003u ^ (size_t)k.obj; }
    };

    struct State {
        SRWLOCK lock = SRWLOCK_INIT;
        bool running = false;
        std::string target;
        std::vector<void*> sortedFns; std::vector<int> sortedSlot;   // recherche dichotomique fonction -> slot
        std::vector<Hooked> hooked;
        std::unordered_map<PairKey, Rec, PairHash> pairs;
        std::vector<Event> ring; size_t ringNext = 0; uint64_t ringTotal = 0;
        uint64_t total = 0, unknown = 0, droppedPairs = 0;
        LARGE_INTEGER t0{}, freq{};
        double stoppedAt = -1.0;
        Native_t processInternal = nullptr;
    };
    static State& S() { static State s; return s; }

    static double Now(const State& s)
    {
        LARGE_INTEGER c; QueryPerformanceCounter(&c);
        return s.freq.QuadPart ? double(c.QuadPart - s.t0.QuadPart) / double(s.freq.QuadPart) : 0.0;
    }

    // Le relais. Tourne sur le fil qui execute le Blueprint (le fil de jeu en pratique ; verrou au cas ou).
    // Rien n'est appele dans le moteur pendant que le verrou est pris ; l'appel d'origine se fait verrou rendu.
    static void SpyHook(void* self, void* stack, void* result)
    {
        State& s = S();
        void* fn = stack ? *(void**)((char*)stack + kFrameCurrentNative) : nullptr;
        Native_t orig = s.processInternal;
        AcquireSRWLockExclusive(&s.lock);
        auto it = std::lower_bound(s.sortedFns.begin(), s.sortedFns.end(), fn);
        if (it != s.sortedFns.end() && *it == fn) {
            const int slot = s.sortedSlot[(size_t)(it - s.sortedFns.begin())];
            const Hooked& h = s.hooked[(size_t)slot];
            if (h.orig) orig = (Native_t)h.orig;
            if (s.running && self) {
                const double t = Now(s);
                ++s.total;
                const PairKey k{ fn, self };
                auto p = s.pairs.find(k);
                if (p == s.pairs.end()) {
                    if (s.pairs.size() >= kMaxPairs) ++s.droppedPairs;
                    else {
                        Rec r; r.slot = slot; r.first = t;
                        r.objIndex = *(int32_t*)((char*)self + kObjIndex);
                        r.cls      = *(void**)((char*)self + kObjClass);
                        r.objName  = *(FNameRaw*)((char*)self + kObjName);
                        if (r.cls) r.clsName = *(FNameRaw*)((char*)r.cls + kObjName);
                        void* o = self;
                        for (int d = 0; d < 64; ++d) { void* up = *(void**)((char*)o + kObjOuter); if (!up) break; o = up; }
                        r.pkgName = *(FNameRaw*)((char*)o + kObjName);
                        p = s.pairs.emplace(k, r).first;
                    }
                }
                if (p != s.pairs.end()) { ++p->second.count; p->second.last = t; }
                if (!h.quiet && !s.ring.empty()) {
                    s.ring[s.ringNext] = Event{ t, slot, self };
                    s.ringNext = (s.ringNext + 1) % s.ring.size(); ++s.ringTotal;
                }
            }
        } else {
            ++s.unknown;                                                  // ne doit pas arriver : Func ne pointe ici que pour nos fonctions
        }
        ReleaseSRWLockExclusive(&s.lock);
        orig(self, stack, result);
    }

    static std::vector<std::string> SplitList(const std::string& v)
    {
        std::vector<std::string> out; std::string cur;
        for (char ch : v + ";") {
            if (ch == ';') { size_t a = cur.find_first_not_of(" \t"), b = cur.find_last_not_of(" \t");
                             if (a != std::string::npos) out.push_back(cur.substr(a, b - a + 1)); cur.clear(); }
            else cur += ch;
        }
        return out;
    }
    static bool InList(const std::vector<std::string>& l, const std::string& name)
    {
        for (const std::string& x : l) if (x.size() == name.size() && _stricmp(x.c_str(), name.c_str()) == 0) return true;
        return false;
    }
    static std::string FNameStr(const FNameRaw& n)
    {
        static FNameToString_t f = (FNameToString_t)Resolve(L"UE4Editor-Core.dll", "?ToString@FName@@QEBA?AVFString@@XZ");
        if (!f) return "?";
        FStringRaw out{}; f(&n, &out); return TakeFString(out);
    }
    static const char* WorldOf(const std::string& pkg)
    {
        if (pkg.find("UEDPIE_1_") != std::string::npos) return "server";
        if (pkg.find("UEDPIE_2_") != std::string::npos) return "client";
        if (pkg.find("UEDPIE_") != std::string::npos) return "pie";
        if (pkg.compare(0, 6, "/Game/") == 0 && pkg.find("/Maps/") == std::string::npos) return "asset";
        return "editor";
    }
    static bool Alive(void* obj, int32_t index, void* cls)
    {
        unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
        if (!arr || index < 0 || index >= arr->NumElements) return false;
        return unlock::ObjAt(arr, index) == obj && unlock::At<void*>(obj, kObjClass) == cls;
    }

    // Remet Func a l'origine pour chaque fonction encore vivante qui pointe toujours vers nous. Fil de jeu.
    static void RestoreAll(int& restored, int& skipped)
    {
        State& s = S();
        restored = skipped = 0;
        unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
        for (const Hooked& h : s.hooked) {
            // Vivante = encore a sa place dans GUObjectArray (verifie AVANT de lire la moindre donnee de la fonction).
            const bool alive = arr && h.index >= 0 && h.index < arr->NumElements && unlock::ObjAt(arr, h.index) == h.fn;
            void** slot = (void**)((char*)h.fn + kFuncPtr);
            if (alive && *slot == (void*)&SpyHook) { *slot = h.orig; ++restored; }
            else ++skipped;
        }
        AcquireSRWLockExclusive(&s.lock);
        if (s.running) s.stoppedAt = Now(s);
        s.running = false;
        ReleaseSRWLockExclusive(&s.lock);
    }
    static void RestoreAllSEH(int* restored, int* skipped)
    {
        __try { RestoreAll(*restored, *skipped); }
        __except (EXCEPTION_EXECUTE_HANDLER) { *restored = -1; }
    }
}

// Appelee par ShutdownModule : aucun pointeur ne doit rester vers la DLL quand elle est dechargee.
static void SpyShutdown()
{
    spy::State& s = spy::S();
    if (s.hooked.empty()) return;
    int restored = 0, skipped = 0;
    spy::RestoreAllSEH(&restored, &skipped);
    FileLog("spy: shutdown -> %d pointer(s) restored, %d skipped", restored, skipped);
}

static bool SpyCommand(Command* c)
{
    if (c->cmd != "spy_start" && c->cmd != "spy_read" && c->cmd != "spy_stop") return false;
    Api().Init();
    if (!Api().ok || !EditorReady()) { c->reply = ErrReply(c, "editor not ready"); return true; }
    spy::State& s = spy::S();

    if (c->cmd == "spy_stop") {
        int restored = 0, skipped = 0;
        const bool was = s.running;
        spy::RestoreAll(restored, skipped);
        FileLog("spy: stop -> %d restored, %d skipped (%llu calls)", restored, skipped, (unsigned long long)s.total);
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"was_running\":" + std::string(was ? "true" : "false")
            + ",\"restored\":" + std::to_string(restored) + ",\"skipped\":" + std::to_string(skipped)
            + ",\"total_calls\":" + std::to_string(s.total) + "}");
        return true;
    }

    if (c->cmd == "spy_start") {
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
        const int maxFns = ArgInt(c->args, "max_functions", 20000);

        void* pi = (void*)Resolve(L"UE4Editor-CoreUObject.dll", "?ProcessInternal@UObject@@QEAAXAEAUFFrame@@QEAX@Z");
        void* funcClass = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/CoreUObject.Function", false);
        unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
        if (!pi || !funcClass || !arr || !arr->Objects) { c->reply = ErrReply(c, "exports not resolved (ProcessInternal / UFunction / GUObjectArray)"); return true; }

        int prevRestored = 0, prevSkipped = 0;
        if (!s.hooked.empty()) spy::RestoreAll(prevRestored, prevSkipped);   // un seul espion a la fois

        // Inventaire des fonctions Blueprint visees (Func == ProcessInternal).
        std::vector<spy::Hooked> found; int otherFunc = 0, excluded = 0; bool truncated = false;
        for (int i = 0; i < arr->NumElements; ++i) {
            void* o = unlock::ObjAt(arr, i);
            if (!o || unlock::At<void*>(o, unlock::kObjClass) != funcClass) continue;
            void* func = unlock::At<void*>(o, spy::kFuncPtr);
            if (func != pi && func != (void*)&spy::SpyHook) { ++otherFunc; continue; }
            const std::string path = PathNameOf(o);
            bool match = false;
            for (const std::string& p : prefixes) if (path.compare(0, p.size(), p) == 0) { match = true; break; }
            if (!match) continue;
            if (path.find(".SKEL_") != std::string::npos || path.find("REINST_") != std::string::npos
                || path.find("TRASHCLASS") != std::string::npos || path.find("PLACEHOLDER") != std::string::npos) continue;
            const size_t colon = path.rfind(':'), dot = path.rfind('.', colon == std::string::npos ? std::string::npos : colon);
            const std::string fname = colon == std::string::npos ? NameOf(o) : path.substr(colon + 1);
            if (spy::InList(exclude, fname)) { ++excluded; continue; }
            if ((int)found.size() >= maxFns) { truncated = true; break; }
            const std::string owner = (dot != std::string::npos && colon != std::string::npos && dot < colon) ? path.substr(dot + 1, colon - dot - 1) : "";
            found.push_back(spy::Hooked{ o, unlock::At<int32_t>(o, spy::kObjIndex), pi, spy::InList(quiet, fname), path,
                                         owner.empty() ? fname : owner + "." + fname });
        }
        if (found.empty()) {
            c->reply = ErrReply(c, "no loaded Blueprint function matches " + tv->str + " (load the Blueprint or start the PIE first)");
            return true;
        }

        // Etat neuf, PUIS pointeurs (le relais doit trouver ses fonctions des le 1er appel).
        std::vector<std::pair<void*, int>> order;
        for (size_t i = 0; i < found.size(); ++i) order.push_back({ found[i].fn, (int)i });
        std::sort(order.begin(), order.end());
        AcquireSRWLockExclusive(&s.lock);
        s.hooked.swap(found);
        s.sortedFns.clear(); s.sortedSlot.clear();
        for (auto& pr : order) { s.sortedFns.push_back(pr.first); s.sortedSlot.push_back(pr.second); }
        s.pairs.clear(); s.pairs.reserve(4096);
        s.ring.assign(spy::kRingSize, spy::Event{ 0, -1, nullptr }); s.ringNext = 0; s.ringTotal = 0;
        s.total = s.unknown = s.droppedPairs = 0;
        QueryPerformanceFrequency(&s.freq); QueryPerformanceCounter(&s.t0);
        s.stoppedAt = -1.0; s.target = tv->str; s.processInternal = (spy::Native_t)pi; s.running = true;
        ReleaseSRWLockExclusive(&s.lock);
        for (const spy::Hooked& h : s.hooked) *(void**)((char*)h.fn + spy::kFuncPtr) = (void*)&spy::SpyHook;

        std::string sample = "[";
        for (size_t i = 0; i < s.hooked.size() && i < 25; ++i) sample += (i ? "," : "") + JsonStr(s.hooked[i].shortName);
        sample += "]";
        FileLog("spy: start target=%s -> %zu function(s) hooked (excluded %d, other functions %d%s)", tv->str.c_str(), s.hooked.size(),
                excluded, otherFunc, truncated ? ", TRUNCATED" : "");
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"target\":" + JsonStr(tv->str) + ",\"hooked\":" + std::to_string(s.hooked.size())
            + ",\"excluded\":" + std::to_string(excluded) + ",\"truncated\":" + (truncated ? "true" : "false")
            + ",\"previous_restored\":" + std::to_string(prevRestored) + ",\"sample\":" + sample + "}");
        return true;
    }

    // spy_read : copie sous verrou, puis noms resolus hors verrou (fil de jeu).
    const int top = ArgInt(c->args, "top", 40), recent = ArgInt(c->args, "recent", 60);
    const bool reset = ArgBool(c->args, "reset", false);
    const JsonValue* fv = ArgStr(c->args, "contains");
    const std::string contains = fv ? fv->str : "";
    std::vector<std::pair<spy::PairKey, spy::Rec>> pairs; std::vector<spy::Event> timeline;
    uint64_t total, unknown, dropped, ringTotal; bool running; double elapsed;
    AcquireSRWLockExclusive(&s.lock);
    pairs.assign(s.pairs.begin(), s.pairs.end());
    if (!s.ring.empty()) {
        const size_t n = (size_t)(std::min)((uint64_t)s.ring.size(), s.ringTotal);
        for (size_t k = 0; k < n; ++k) timeline.push_back(s.ring[(s.ringNext + s.ring.size() - n + k) % s.ring.size()]);
    }
    total = s.total; unknown = s.unknown; dropped = s.droppedPairs; ringTotal = s.ringTotal; running = s.running;
    elapsed = running ? spy::Now(s) : (s.stoppedAt >= 0 ? s.stoppedAt : 0.0);
    if (reset) { s.pairs.clear(); s.ringNext = 0; s.ringTotal = 0; s.total = 0; }
    ReleaseSRWLockExclusive(&s.lock);

    auto icontains = [&](const std::string& hay) {
        if (contains.empty()) return true;
        std::string a = hay, b = contains;
        for (char& ch : a) ch = (char)tolower((unsigned char)ch);
        for (char& ch : b) ch = (char)tolower((unsigned char)ch);
        return a.find(b) != std::string::npos;
    };
    auto fnName = [&](int slot) { return (slot >= 0 && (size_t)slot < s.hooked.size()) ? s.hooked[(size_t)slot].shortName : std::string("?"); };

    // Appels par fonction.
    std::vector<uint64_t> perFn(s.hooked.size(), 0); std::vector<int> perFnObjs(s.hooked.size(), 0);
    for (auto& pr : pairs) if (pr.second.slot >= 0 && (size_t)pr.second.slot < perFn.size()) { perFn[(size_t)pr.second.slot] += pr.second.count; ++perFnObjs[(size_t)pr.second.slot]; }
    std::vector<int> fnOrder;
    for (size_t i = 0; i < perFn.size(); ++i) if (perFn[i] && icontains(s.hooked[i].shortName)) fnOrder.push_back((int)i);
    std::sort(fnOrder.begin(), fnOrder.end(), [&](int a, int b) { return perFn[(size_t)a] > perFn[(size_t)b]; });
    std::string functions = "[";
    for (size_t i = 0; i < fnOrder.size() && (int)i < top; ++i) {
        const int k = fnOrder[i];
        functions += (i ? "," : "") + std::string("{\"function\":") + JsonStr(s.hooked[(size_t)k].shortName) + ",\"calls\":" + std::to_string(perFn[(size_t)k])
                   + ",\"objects\":" + std::to_string(perFnObjs[(size_t)k]) + "}";
    }
    functions += "]";
    std::string never = "["; int nNever = 0, nNeverShown = 0;
    for (size_t i = 0; i < perFn.size(); ++i) {
        if (perFn[i] || !icontains(s.hooked[i].shortName)) continue;
        ++nNever;
        if (nNeverShown < 300) { never += (nNeverShown ? "," : "") + JsonStr(s.hooked[i].shortName); ++nNeverShown; }
    }
    never += "]";

    // Paires fonction + objet.
    auto label = [&](const spy::PairKey& k, const spy::Rec& r, std::string& path, std::string& world) {
        const std::string pkg = spy::FNameStr(r.pkgName);
        world = spy::WorldOf(pkg);
        if (spy::Alive(k.obj, r.objIndex, r.cls)) path = PathNameOf(k.obj);
        else path = pkg + ":" + spy::FNameStr(r.objName) + " (destroyed)";
        return spy::FNameStr(r.objName);
    };
    std::vector<size_t> pOrder;
    for (size_t i = 0; i < pairs.size(); ++i) if (icontains(fnName(pairs[i].second.slot))) pOrder.push_back(i);
    std::sort(pOrder.begin(), pOrder.end(), [&](size_t a, size_t b) { return pairs[a].second.count > pairs[b].second.count; });
    std::string objects = "[";
    for (size_t i = 0; i < pOrder.size() && (int)i < top; ++i) {
        const auto& pr = pairs[pOrder[i]];
        std::string path, world; const std::string obj = label(pr.first, pr.second, path, world);
        objects += (i ? "," : "") + std::string("{\"function\":") + JsonStr(fnName(pr.second.slot)) + ",\"object\":" + JsonStr(obj)
                 + ",\"world\":\"" + world + "\",\"count\":" + std::to_string(pr.second.count)
                 + ",\"first_s\":" + shot::Num(pr.second.first, "%.3f") + ",\"last_s\":" + shot::Num(pr.second.last, "%.3f")
                 + ",\"path\":" + JsonStr(path) + "}";
    }
    objects += "]";

    // Chronologie (derniers appels, du plus ancien au plus recent).
    std::unordered_map<spy::PairKey, size_t, spy::PairHash> pairIdx;
    for (size_t i = 0; i < pairs.size(); ++i) pairIdx[pairs[i].first] = i;
    std::vector<const spy::Event*> tl;
    for (const spy::Event& e : timeline) if (e.slot >= 0 && icontains(fnName(e.slot))) tl.push_back(&e);
    const size_t from = tl.size() > (size_t)(std::max)(0, recent) ? tl.size() - (size_t)(std::max)(0, recent) : 0;
    std::string tlJson = "[";
    for (size_t i = from; i < tl.size(); ++i) {
        const spy::Event& e = *tl[i];
        std::string obj = "?", world = "?";
        auto f = pairIdx.find(spy::PairKey{ s.hooked[(size_t)e.slot].fn, e.obj });
        if (f != pairIdx.end()) { std::string path; obj = label(pairs[f->second].first, pairs[f->second].second, path, world); }
        tlJson += (i > from ? "," : "") + std::string("{\"t\":") + shot::Num(e.t, "%.3f") + ",\"function\":" + JsonStr(fnName(e.slot))
                + ",\"object\":" + JsonStr(obj) + ",\"world\":\"" + world + "\"}";
    }
    tlJson += "]";

    c->reply = MakeReply(c->idJson, true, "\"result\":{\"running\":" + std::string(running ? "true" : "false") + ",\"target\":" + JsonStr(s.target)
        + ",\"elapsed_s\":" + shot::Num(elapsed, "%.1f") + ",\"hooked\":" + std::to_string(s.hooked.size())
        + ",\"total_calls\":" + std::to_string(total) + ",\"timeline_total\":" + std::to_string(ringTotal)
        + ",\"unknown\":" + std::to_string(unknown) + ",\"dropped_pairs\":" + std::to_string(dropped)
        + ",\"functions_called\":" + std::to_string(fnOrder.size()) + ",\"never_called_count\":" + std::to_string(nNever)
        + ",\"functions\":" + functions + ",\"never_called\":" + never + ",\"objects\":" + objects + ",\"timeline\":" + tlJson
        + (reset ? ",\"reset\":true" : "") + "}");
    return true;
}
