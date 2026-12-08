// DevKitApi_NativeSpy.h — « espion du moteur » (2026-11-22) : ecoute des fonctions C++ du module du jeu dans le DevKit.
// Dit quelles fonctions natives tournent, combien de fois, sur quel objet (`this`), avec quelles valeurs, sur quel fil, et qui
// les a appelees. Il ECOUTE seulement : le comportement des fonctions n'est jamais change.
//   {"cmd":"nspy_start","functions":"9AB200;9AC3F0;...","timestamp":1696031510,"size_of_image":65011712,
//    "stack":true,"detail":200,"hot":500000}
//   {"cmd":"nspy_read","top":60,"recent":80,"this_max":6,"only":"9AB200;...","reset":false}
//   {"cmd":"nspy_stop"}
// - functions : adresses relatives (RVA hexadecimales, separees par ;) dans UE4Editor-ShooterGame.dll, 1024 au plus. La
//   traduction nom <-> adresse se fait cote Python (tools\editor_syms.py, table tiree du PDB) : outil MCP devkit_native_spy.
// - timestamp / size_of_image : ceux de la table de symboles ; refus si le module charge n'est pas le meme fichier.
// - stack : note aussi la pile d'appel (10 adresses) des evenements detailles. detail : evenements detailles par fonction
//   (ensuite elle est seulement comptee). hot : au-dela de ce nombre d'appels, la fonction ne prend plus le verrou du tout.
// - nspy_read : "functions" (appels, 1er/dernier appel, objets `this` reconnus), "never_called", "timeline" (derniers
//   evenements : registres rcx rdx r8 r9, arguments de pile 5 a 8, xmm0..3, objets du moteur reconnus parmi ces valeurs,
//   adresse de retour et pile en module+RVA). Lisible apres nspy_stop. reset = remet les compteurs a zero (avant un geste).
// - nspy_stop retire tout et verifie que les 16 premiers octets de chaque fonction sont revenus a l'identique.
//   ShutdownModule le fait aussi (fermeture du DevKit).
//
// LIMITE VOULUE (v1) : seul le module du jeu (UE4Editor-ShooterGame.dll) est accepte. Le chemin chaud n'appelle aucune fonction
// de ce module (seulement kernel32 / ntdll et notre code) : aucune reentrance possible.
// Securite de pose / retrait, relais, preuves du banc d'essai : en tete de DevKitApi_NativeSpyCore.h et tools\nspy_bench\.
#pragma once
#include "DevKitApi_NativeSpyCore.h"
#include <map>

namespace nspy {
    static const wchar_t* const kAllowedModule = L"UE4Editor-ShooterGame.dll";

    struct ModuleInfo { char* base = nullptr; DWORD size = 0, stamp = 0; std::vector<std::pair<DWORD, DWORD>> code; };
    static ModuleInfo g_mod;
    static unlock::FChunkedArrayRaw* g_objArr = nullptr;
    static std::vector<std::string> g_skipped;         // "RVA:raison" de la derniere pose

    static bool ReadModule(const wchar_t* name, ModuleInfo& m)
    {
        m = ModuleInfo{};
        char* b = (char*)GetModuleHandleW(name);
        if (!b) return false;
        const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)b;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(b + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        m.base = b; m.size = nt->OptionalHeader.SizeOfImage; m.stamp = nt->FileHeader.TimeDateStamp;
        const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)
                m.code.push_back({ sec[i].VirtualAddress, sec[i].VirtualAddress + sec[i].Misc.VirtualSize });
        return true;
    }
    static bool InCode(const ModuleInfo& m, DWORD rva)
    {
        for (const auto& c : m.code) if (rva >= c.first && rva + 16 <= c.second) return true;
        return false;
    }

    // Memoire lisible sans effet de bord (une page de garde lue par erreur casserait la pile d'un autre fil).
    static bool Readable(const void* p, size_t n)
    {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || !mbi.Protect || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        return (const char*)p + n <= (const char*)mbi.BaseAddress + mbi.RegionSize;
    }

    // p est-il un UObject vivant ? Vrai seulement si GUObjectArray[InternalIndex] == p. Sur sur n'importe quel fil.
    static bool IdentifyUObject(void* p, Identity* out)
    {
        out->valid = 0;
        unlock::FChunkedArrayRaw* arr = g_objArr;
        if (!arr || (uintptr_t)p < 0x10000 || ((uintptr_t)p & 7) || !Readable(p, 0x30)) return false;
        __try {
            const int32_t idx = *(int32_t*)((char*)p + spy::kObjIndex);
            if (idx < 0 || idx >= arr->NumElements) return false;
            if (unlock::ObjAt(arr, idx) != p) return false;
            void* cls = *(void**)((char*)p + spy::kObjClass);
            if (!cls) return false;
            out->objIndex = idx; out->cls = cls;
            memcpy(out->objName, (char*)p + spy::kObjName, 12);
            memcpy(out->clsName, (char*)cls + spy::kObjName, 12);
            void* o = p;
            for (int d = 0; d < 64; ++d) { void* up = *(void**)((char*)o + spy::kObjOuter); if (!up) break; o = up; }
            memcpy(out->pkgName, (char*)o + spy::kObjName, 12);
            out->valid = 1;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out->valid = 0; return false; }
    }

    struct Label { bool isObj = false; std::string name, cls, world, path; };

    // Fil de jeu. known = identite notee au 1er appel (objet peut-etre detruit depuis).
    static Label Describe(void* p, const Identity* known)
    {
        Label L; Identity now; now.valid = 0;
        const bool alive = IdentifyUObject(p, &now) && now.valid;
        const Identity* use = alive ? &now : ((known && known->valid) ? known : nullptr);
        if (!use) return L;
        FNameRaw on, cn, pn;
        memcpy(&on, use->objName, 12); memcpy(&cn, use->clsName, 12); memcpy(&pn, use->pkgName, 12);
        L.isObj = true; L.name = spy::FNameStr(on); L.cls = spy::FNameStr(cn);
        const std::string pkg = spy::FNameStr(pn);
        L.world = spy::WorldOf(pkg);
        L.path = alive ? PathNameOf(p) : pkg + ":" + L.name + " (destroyed)";
        return L;
    }
    static std::string LabelJson(const Label& L)
    {
        return "{\"object\":" + JsonStr(L.name) + ",\"class\":" + JsonStr(L.cls) + ",\"world\":\"" + L.world + "\",\"path\":" + JsonStr(L.path) + "}";
    }
    static std::string Hex(uint64_t v, bool prefix = true)
    {
        char b[40]; sprintf_s(b, prefix ? "0x%llX" : "%llX", (unsigned long long)v); return b;
    }
    // Adresse absolue -> {"module":"X.dll","rva":"HEX"} (ou {"addr":"0x..."} hors de tout module : tremplin, code genere).
    static std::string AddrJson(void* addr, std::map<HMODULE, std::string>& names)
    {
        HMODULE hm = nullptr;
        if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &hm) && hm) {
            auto it = names.find(hm);
            if (it == names.end()) {
                wchar_t buf[MAX_PATH]; const DWORD n = GetModuleFileNameW(hm, buf, MAX_PATH);
                std::wstring w(buf, n); const size_t sl = w.find_last_of(L"\\/");
                if (sl != std::wstring::npos) w = w.substr(sl + 1);
                it = names.emplace(hm, WideToUtf8(w.c_str(), (int)w.size())).first;
            }
            return "{\"module\":" + JsonStr(it->second) + ",\"rva\":\"" + Hex((uint64_t)((char*)addr - (char*)hm), false) + "\"}";
        }
        return "{\"addr\":\"" + Hex((uint64_t)addr) + "\"}";
    }
    static void StopSEH(StopResult* r)
    {
        __try { *r = Stop(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { r->error = -1; }
    }
    static bool AnyAttached()
    {
        State& s = S();
        for (int i = 0; i < s.count; ++i) if (s.hooks[s.base + i].attached) return true;
        return false;
    }
}

// Appelee par ShutdownModule : aucun saut ne doit rester vers la DLL quand elle est dechargee.
static void NSpyShutdown()
{
    if (!nspy::AnyAttached()) return;
    nspy::StopResult r; nspy::StopSEH(&r);
    FileLog("nspy: shutdown -> %d hook(s) removed, bytes ok %d / bad %d, error %ld", r.detached, r.bytesOk, r.bytesBad, r.error);
}

static bool NSpyCommand(Command* c)
{
    if (c->cmd != "nspy_start" && c->cmd != "nspy_read" && c->cmd != "nspy_stop") return false;
    Api().Init();
    if (!Api().ok || !EditorReady()) { c->reply = ErrReply(c, "editor not ready"); return true; }
    nspy::State& s = nspy::S();

    if (c->cmd == "nspy_stop") {
        const bool was = nspy::AnyAttached();
        uint64_t total = 0;
        for (int i = 0; i < s.count; ++i) total += (uint64_t)s.hooks[s.base + i].calls;
        const nspy::StopResult r = nspy::Stop();
        FileLog("nspy: stop -> %d removed, bytes ok %d / bad %d, error %ld%s (%llu calls)", r.detached, r.bytesOk, r.bytesBad, r.error,
                r.busy ? " BUSY" : "", (unsigned long long)total);
        if (r.error != NO_ERROR) {
            c->reply = ErrReply(c, std::string(r.busy ? "threads still inside the hooks, nothing removed - retry nspy_stop" : "hook removal failed, nothing removed")
                                   + " (error " + std::to_string(r.error) + ")");
            return true;
        }
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"was_running\":" + std::string(was ? "true" : "false")
            + ",\"removed\":" + std::to_string(r.detached) + ",\"bytes_restored\":" + std::to_string(r.bytesOk)
            + ",\"bytes_differ\":" + std::to_string(r.bytesBad) + ",\"total_calls\":" + std::to_string(total) + "}");
        return true;
    }

    if (c->cmd == "nspy_start") {
        const JsonValue* fv = ArgStr(c->args, "functions");
        if (!fv) { c->reply = ErrReply(c, "missing functions (hex RVAs in UE4Editor-ShooterGame.dll separated by ;)"); return true; }
        const JsonValue* mv = ArgStr(c->args, "module");
        if (mv && _stricmp(mv->str.c_str(), "UE4Editor-ShooterGame.dll") != 0) {
            c->reply = ErrReply(c, "only UE4Editor-ShooterGame.dll can be spied (v1): " + mv->str); return true;
        }
        if (!nspy::StubsOk()) { c->reply = ErrReply(c, "relay stubs are not laid out as expected (build problem)"); return true; }
        nspy::ModuleInfo mod;
        if (!nspy::ReadModule(nspy::kAllowedModule, mod) || mod.code.empty()) { c->reply = ErrReply(c, "UE4Editor-ShooterGame.dll is not loaded"); return true; }
        const JsonValue* tsv = JsonGet(c->args, "timestamp"); const JsonValue* siv = JsonGet(c->args, "size_of_image");
        const double wantStamp = (tsv && tsv->isNum) ? tsv->num : 0.0, wantSize = (siv && siv->isNum) ? siv->num : 0.0;
        if ((wantStamp > 0 && (double)mod.stamp != wantStamp) || (wantSize > 0 && (double)mod.size != wantSize)) {
            c->reply = ErrReply(c, "symbol table does not match the loaded module (loaded timestamp " + std::to_string(mod.stamp)
                                   + ", size " + std::to_string(mod.size) + ") - rebuild it with tools\\editor_syms.py build");
            return true;
        }
        if (nspy::AnyAttached()) {                                   // une seule session a la fois
            const nspy::StopResult pr = nspy::Stop();
            if (pr.error != NO_ERROR) { c->reply = ErrReply(c, "previous session could not be removed (error " + std::to_string(pr.error) + ")"); return true; }
        }

        std::vector<void*> targets; std::vector<uint32_t> rvas; std::vector<std::string> skipped;
        for (const std::string& tok : spy::SplitList(fv->str)) {
            char* end = nullptr;
            const unsigned long long v = strtoull(tok.c_str(), &end, 16);
            if (!end || *end || v == 0 || v >= mod.size) { skipped.push_back(tok + ":bad_rva"); continue; }
            const uint32_t rva = (uint32_t)v;
            if (!nspy::InCode(mod, rva)) { skipped.push_back(nspy::Hex(rva, false) + ":not_code"); continue; }
            if (std::find(rvas.begin(), rvas.end(), rva) != rvas.end()) continue;          // doublon (noms fusionnes a la meme adresse)
            if ((int)rvas.size() >= nspy::kMaxHooks) { skipped.push_back(nspy::Hex(rva, false) + ":over_limit"); continue; }
            rvas.push_back(rva); targets.push_back(mod.base + rva);
        }
        if (rvas.empty()) { c->reply = ErrReply(c, "no valid function address in 'functions'"); return true; }

        nspy::StartOpts o;
        o.detail = (uint32_t)(std::max)(0, ArgInt(c->args, "detail", 200));
        o.hot    = (uint64_t)(std::max)(0, ArgInt(c->args, "hot", 500000));
        o.stack  = ArgBool(c->args, "stack", false);
        nspy::g_objArr = unlock::ObjArray();
        s.identify = &nspy::IdentifyUObject;
        nspy::g_mod = mod;
        LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
        std::vector<int> why;
        const nspy::StartResult r = nspy::Start(targets.data(), rvas.data(), (int)rvas.size(), o, why);
        QueryPerformanceCounter(&b);
        const double ms = double(b.QuadPart - a.QuadPart) * 1000.0 / double(f.QuadPart);
        for (size_t i = 0; i < why.size(); ++i)
            if (why[i] != 0) skipped.push_back(nspy::Hex(rvas[i], false) + (why[i] == 1 ? ":too_small" : ":error"));
        nspy::g_skipped = skipped;
        FileLog("nspy: start -> %d hook(s) on %zu function(s) (too small %d, failed %d, error %ld, %d other thread(s), %.1f ms)",
                r.attached, rvas.size(), r.tooSmall, r.failed, r.error, r.threads, ms);
        if (r.attached == 0) {
            c->reply = ErrReply(c, std::string(r.error == ERROR_BUSY
                    ? "nothing placed: a thread keeps running inside the first bytes of a target function - retry, or exclude that function"
                    : "no hook could be placed")
                + " (error " + std::to_string(r.error) + ", too small " + std::to_string(r.tooSmall) + ", failed " + std::to_string(r.failed) + ")");
            return true;
        }
        std::string sk = "[";
        for (size_t i = 0; i < skipped.size() && i < 400; ++i) sk += (i ? "," : "") + JsonStr(skipped[i]);
        sk += "]";
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"module\":\"UE4Editor-ShooterGame.dll\",\"base\":\"" + nspy::Hex((uint64_t)mod.base)
            + "\",\"requested\":" + std::to_string(rvas.size()) + ",\"hooked\":" + std::to_string(r.attached)
            + ",\"too_small\":" + std::to_string(r.tooSmall) + ",\"failed\":" + std::to_string(r.failed)
            + ",\"skipped\":" + sk + ",\"threads\":" + std::to_string(r.threads) + ",\"ms\":" + shot::Num(ms, "%.1f")
            + ",\"stack\":" + (o.stack ? "true" : "false") + ",\"detail\":" + std::to_string(o.detail) + ",\"hot\":" + std::to_string(o.hot) + "}");
        return true;
    }

    // nspy_read : copie sous verrou, puis noms resolus hors verrou (fil de jeu).
    const int top = ArgInt(c->args, "top", 60), recent = ArgInt(c->args, "recent", 80), thisMax = ArgInt(c->args, "this_max", 6);
    const bool reset = ArgBool(c->args, "reset", false);
    std::vector<uint32_t> only;
    if (const JsonValue* ov = ArgStr(c->args, "only"))
        for (const std::string& tok : spy::SplitList(ov->str)) only.push_back((uint32_t)strtoull(tok.c_str(), nullptr, 16));
    auto wanted = [&](uint32_t rva) { return only.empty() || std::find(only.begin(), only.end(), rva) != only.end(); };

    std::vector<nspy::Hook> hooks; std::vector<nspy::Event> events; uint64_t ringTotal = 0;
    const bool running = s.recording != 0;
    const double elapsed = running ? nspy::Now(s) : (s.stoppedAt >= 0 ? s.stoppedAt : 0.0);
    const int base = s.base;
    nspy::Snapshot(hooks, events, ringTotal, reset);

    std::map<void*, nspy::Label> labels;                              // un objet n'est decrit qu'une fois par lecture
    auto describe = [&](void* p, const nspy::Identity* known) -> const nspy::Label& {
        auto it = labels.find(p);
        if (it == labels.end()) it = labels.emplace(p, nspy::Describe(p, known)).first;
        return it->second;
    };

    uint64_t total = 0; int attached = 0, called = 0;
    std::vector<int> order;
    for (size_t i = 0; i < hooks.size(); ++i) {
        total += (uint64_t)hooks[i].calls; attached += hooks[i].attached ? 1 : 0;
        if (hooks[i].calls > 0) { ++called; if (wanted(hooks[i].rva)) order.push_back((int)i); }
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return hooks[(size_t)a].calls > hooks[(size_t)b].calls; });
    std::string functions = "[";
    for (size_t i = 0; i < order.size() && (int)i < top; ++i) {
        const nspy::Hook& h = hooks[(size_t)order[i]];
        std::string self = "[";
        for (int k = 0; k < h.nThis && k < thisMax; ++k) {
            const nspy::Label& L = describe(h.self[k].ptr, &h.self[k].id);
            self += (k ? "," : "") + std::string("{\"ptr\":\"") + nspy::Hex((uint64_t)h.self[k].ptr) + "\",\"count\":" + std::to_string(h.self[k].count)
                  + (L.isObj ? ",\"is\":" + nspy::LabelJson(L) : "") + "}";
        }
        self += "]";
        functions += (i ? "," : "") + std::string("{\"rva\":\"") + nspy::Hex(h.rva, false) + "\",\"calls\":" + std::to_string((uint64_t)h.calls)
                   + ",\"first_s\":" + shot::Num(h.first, "%.3f") + ",\"last_s\":" + shot::Num(h.last, "%.3f")
                   + ",\"events\":" + std::to_string(h.events) + ",\"distinct_this\":" + std::to_string(h.nThis)
                   + ",\"other_this_calls\":" + std::to_string(h.otherThis) + ",\"this\":" + self + "}";
    }
    functions += "]";
    std::string never = "["; int nNever = 0; std::string notHooked = "[";  int nNot = 0;
    for (const nspy::Hook& h : hooks) {
        if (!h.attached && h.calls == 0 && running) { notHooked += (nNot++ ? "," : "") + std::string("\"") + nspy::Hex(h.rva, false) + "\""; continue; }
        if (h.calls == 0 && wanted(h.rva)) never += (nNever++ ? "," : "") + std::string("\"") + nspy::Hex(h.rva, false) + "\"";
    }
    never += "]"; notHooked += "]";

    std::map<HMODULE, std::string> modNames;
    std::vector<const nspy::Event*> tl;
    for (const nspy::Event& e : events) {
        const int k = (int)e.slot - base;
        if (k >= 0 && (size_t)k < hooks.size() && wanted(hooks[(size_t)k].rva)) tl.push_back(&e);
    }
    const size_t from = tl.size() > (size_t)(std::max)(0, recent) ? tl.size() - (size_t)(std::max)(0, recent) : 0;
    std::string tlJson = "[";
    for (size_t i = from; i < tl.size(); ++i) {
        const nspy::Event& e = *tl[i];
        const nspy::Hook& h = hooks[(size_t)((int)e.slot - base)];
        std::string a = "[", st = "[", x = "[", objs = "{"; int nObj = 0;
        for (int k = 0; k < 4; ++k) {
            a += (k ? "," : "") + std::string("\"") + nspy::Hex(e.a[k]) + "\"";
            st += (k ? "," : "") + std::string("\"") + nspy::Hex(e.s[k]) + "\"";
            x += (k ? "," : "") + std::string("\"") + nspy::Hex(e.x[k]) + "\"";
        }
        for (int k = 0; k < 8; ++k) {                                  // 0..3 = registres, 4..7 = pile
            void* p = (void*)(k < 4 ? e.a[k] : e.s[k - 4]);
            const nspy::Identity* known = nullptr;
            if (k == 0) for (int q = 0; q < h.nThis; ++q) if (h.self[q].ptr == p) { known = &h.self[q].id; break; }
            const nspy::Label& L = describe(p, known);
            if (L.isObj) objs += (nObj++ ? "," : "") + std::string("\"") + std::to_string(k) + "\":" + nspy::LabelJson(L);
        }
        std::string stack = "[";
        for (uint32_t k = 0; k < e.nframes && k < (uint32_t)nspy::kFrames; ++k) stack += (k ? "," : "") + nspy::AddrJson(e.frames[k], modNames);
        tlJson += (i > from ? "," : "") + std::string("{\"t\":") + shot::Num(e.t, "%.4f") + ",\"rva\":\"" + nspy::Hex(h.rva, false)
                + "\",\"thread\":\"" + (e.tid == g_mainThreadId ? "game" : "other") + "\",\"tid\":" + std::to_string(e.tid)
                + ",\"a\":" + a + "],\"s\":" + st + "],\"x\":" + x + "],\"objs\":" + objs + "},\"ret\":" + nspy::AddrJson(e.ret, modNames)
                + ",\"stack\":" + stack + "]}";
    }
    tlJson += "]";

    c->reply = MakeReply(c->idJson, true, "\"result\":{\"running\":" + std::string(running ? "true" : "false")
        + ",\"module\":\"UE4Editor-ShooterGame.dll\",\"elapsed_s\":" + shot::Num(elapsed, "%.1f")
        + ",\"functions_total\":" + std::to_string(hooks.size()) + ",\"hooked\":" + std::to_string(attached)
        + ",\"total_calls\":" + std::to_string(total) + ",\"functions_called\":" + std::to_string(called)
        + ",\"never_called_count\":" + std::to_string(nNever) + ",\"timeline_total\":" + std::to_string(ringTotal)
        + ",\"functions\":" + functions + ",\"never_called\":" + never + ",\"not_hooked\":" + notHooked
        + ",\"timeline\":" + tlJson + (reset ? ",\"reset\":true" : "") + "}");
    return true;
}
