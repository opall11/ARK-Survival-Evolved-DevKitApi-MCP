// DevKitApi_Unlock.h - unlock_bp command (2026-11-05): makes callable/visible in Blueprint the native functions and properties
// that the DevKit hides (FUNC_BlueprintCallable / CPF_BlueprintVisible flags set IN MEMORY on the UFunction /
// UProperty of the /Script/<Package> classes). The cooked game never checked these flags (the VM calls the exec thunk by name)
// -> a mod that uses these nodes stays 100 % Blueprint. Must be run again at every editor start (nothing is written to disk).
// Included by DevKitApi.cpp AFTER DevKitApi_Landscape.h. Everything goes through GetProcAddress (zero link to UE4Editor-*.dll).
//
// PROOFS (PDB UE4Editor-ShooterGame.pdb read in Ghidra on 2026-11-05 = EDITOR build, not the server):
//  UObjectBase: ObjectFlags +0x08, InternalIndex +0x0C, Class +0x10, Name +0x18, Outer +0x28   (size 0x38)
//  UField::Next +0x38 ; UStruct::SuperStruct +0x40, Children +0x48, PropertyLink +0x70          (UStruct size 0xA8)
//  UFunction::FunctionFlags +0xA8 (uint32), NumParms +0xAE, Func +0xC0                            (size 0xC8)
//  UProperty::ArrayDim +0x40, ElementSize +0x44, PropertyFlags +0x48 (uint64), Offset_Internal +0x64 (size 0x88)
//  FUObjectArray (data export `?GUObjectArray@@3VFUObjectArray@@A`, CoreUObject 0x2EB138): ObjObjects +0x10 =
//  FChunkedFixedUObjectArray { Objects(FUObjectItem**) +0, PreAllocatedObjects +8, MaxElements +0x10, NumElements +0x14,
//  MaxChunks +0x18, NumChunks +0x1C } ; FUObjectItem 16 bytes { Object +0, SerialNumber +8 } ; 65 536 items per chunk
//  (IndexToObject: chunk = idx >> 16, see layouts.md).
//  Flags (ObjectBase.h 4.5, FUNC_BlueprintCallable 0x04000000 confirmed by the ExtraFlags of the S+ T3D = 201457664):
//  FUNC_Native 0x400, FUNC_Event 0x800, FUNC_Delegate 0x100000, FUNC_BlueprintCallable 0x04000000, FUNC_BlueprintEvent 0x08000000,
//  FUNC_BlueprintPure 0x10000000 ; CPF_BlueprintVisible 0x4, CPF_BlueprintReadOnly 0x10, CPF_Parm 0x80, CPF_Deprecated 0x20000000.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>

namespace unlock {
    enum : uint32_t { FUNC_Delegate = 0x00100000u, FUNC_BlueprintCallable = 0x04000000u };
    enum : uint64_t { CPF_BlueprintVisible = 0x4ull, CPF_BlueprintReadOnly = 0x10ull, CPF_Parm = 0x80ull, CPF_Deprecated = 0x20000000ull };
    constexpr size_t kObjClass = 0x10, kFieldNext = 0x38, kStructChildren = 0x48, kFuncFlags = 0xA8, kPropFlags = 0x48;

    struct FUObjectItemRaw { void* Object; int32_t SerialNumber; int32_t pad; };
    struct FChunkedArrayRaw { FUObjectItemRaw** Objects; FUObjectItemRaw* PreAllocated; int32_t MaxElements, NumElements, MaxChunks, NumChunks; };
    static_assert(sizeof(FUObjectItemRaw) == 16, "FUObjectItem = 16");
    static_assert(sizeof(FChunkedArrayRaw) == 0x20, "FChunkedFixedUObjectArray = 0x20");
    static_assert(offsetof(FChunkedArrayRaw, NumElements) == 0x14, "NumElements +0x14");

    static FChunkedArrayRaw* ObjArray()
    {
        static void* g = nullptr;
        if (!g) g = (void*)Resolve(L"UE4Editor-CoreUObject.dll", "?GUObjectArray@@3VFUObjectArray@@A");
        return g ? (FChunkedArrayRaw*)((char*)g + 0x10) : nullptr;
    }
    static inline void* ObjAt(const FChunkedArrayRaw* a, int i)
    {
        int c = i >> 16, k = i & 0xFFFF;
        if (c >= a->NumChunks) return nullptr;
        FUObjectItemRaw* ch = a->Objects[c];
        return ch ? ch[k].Object : nullptr;
    }
    template<class T> static inline T& At(void* o, size_t off) { return *(T*)((char*)o + off); }

    // Property types that Blueprint 4.5 can NOT represent as a pin (UEdGraphSchema_K2::ConvertPropertyToPinType):
    // a node placed on them would show "Unsupported param type" -> they are not exposed (option skip_unsupported).
    static bool IsUnsupportedPinClass(const std::string& n)
    {
        return n == "Int8Property" || n == "Int16Property" || n == "UInt16Property" || n == "UInt32Property"
            || n == "Int64Property" || n == "UInt64Property" || n == "DoubleProperty";
    }
}

static bool UnlockCommand(Command* c)
{
    if (c->cmd != "unlock_bp") return false;
    // {"cmd":"unlock_bp","packages":"/Script/ShooterGame;/Script/Engine"(def ShooterGame),"functions":true,"properties":true,
    //  "class":"PrimalDinoCharacter"(opt, a single class),"skip_unsupported":true,"read_only":false,"dry_run":false,"max_names":100}
    Api().Init();
    if (!Api().ok || !EditorReady()) { c->reply = ErrReply(c, "editor not ready"); return true; }
    unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
    if (!arr || !arr->Objects || arr->NumElements <= 0) { c->reply = ErrReply(c, "GUObjectArray not resolved"); return true; }
    void* classClass = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/CoreUObject.Class", false);
    void* funcClass  = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/CoreUObject.Function", false);
    if (!classClass || !funcClass) { c->reply = ErrReply(c, "UClass/UFunction class not found"); return true; }

    std::vector<std::string> prefixes;
    {
        const JsonValue* pv = ArgStr(c->args, "packages");
        std::string all = pv ? pv->str : "/Script/ShooterGame";
        size_t i = 0;
        while (i <= all.size()) {
            size_t j = all.find(';', i); if (j == std::string::npos) j = all.size();
            std::string p = all.substr(i, j - i);
            if (!p.empty()) prefixes.push_back(p + ".");
            i = j + 1;
        }
    }
    const bool doFn = ArgBool(c->args, "functions", true), doProp = ArgBool(c->args, "properties", true);
    const bool dry = ArgBool(c->args, "dry_run", false), skipUns = ArgBool(c->args, "skip_unsupported", true);
    const bool readOnly = ArgBool(c->args, "read_only", false);
    const int maxNames = ArgInt(c->args, "max_names", 100);
    const JsonValue* onlyClass = ArgStr(c->args, "class");

    std::unordered_map<void*, std::string> clsName;
    auto className = [&](void* k) -> const std::string& {
        auto it = clsName.find(k);
        if (it == clsName.end()) it = clsName.emplace(k, NameOf(k)).first;
        return it->second;
    };
    auto hasUnsupportedParam = [&](void* fn) -> bool {
        for (void* p = unlock::At<void*>(fn, unlock::kStructChildren); p; p = unlock::At<void*>(p, unlock::kFieldNext)) {
            void* pc = unlock::At<void*>(p, unlock::kObjClass);
            if (pc == funcClass) continue;
            const std::string& cn = className(pc);
            if (cn.size() < 8 || cn.compare(cn.size() - 8, 8, "Property") != 0) continue;
            if ((unlock::At<uint64_t>(p, unlock::kPropFlags) & unlock::CPF_Parm) && unlock::IsUnsupportedPinClass(cn)) return true;
        }
        return false;
    };

    // names_file (def true): FULL list of unlocked functions/properties written to <DLL folder>\DevKitApi_unlock_names.txt
    // (the JSON reply keeps only max_names of them). Each line: "F Class.Function" or "P Class.Property (TypeProperty)".
    const bool namesFile = ArgBool(c->args, "names_file", true);
    FILE* nf = nullptr;
    if (namesFile && !dry) {
        std::wstring nfp = DllDir() + L"DevKitApi_unlock_names.txt";
        if (_wfopen_s(&nf, nfp.c_str(), L"wb") != 0) nf = nullptr;
    }
    int classes = 0, fnNew = 0, fnAlready = 0, fnSkipped = 0, fnDelegate = 0, propNew = 0, propAlready = 0, propSkipped = 0;
    std::vector<std::string> names;
    const DWORD t0 = GetTickCount();
    const int n = arr->NumElements;
    for (int i = 0; i < n; ++i) {
        void* o = unlock::ObjAt(arr, i);
        if (!o || unlock::At<void*>(o, unlock::kObjClass) != classClass) continue;     // only UClass objects
        std::string path = PathNameOf(o);
        bool match = false;
        for (const std::string& p : prefixes) if (path.compare(0, p.size(), p) == 0) { match = true; break; }
        if (!match) continue;
        std::string cname = NameOf(o);
        if (onlyClass && cname != onlyClass->str) continue;
        ++classes;
        for (void* f = unlock::At<void*>(o, unlock::kStructChildren); f; f = unlock::At<void*>(f, unlock::kFieldNext)) {
            void* fc = unlock::At<void*>(f, unlock::kObjClass);
            if (fc == funcClass) {
                if (!doFn) continue;
                uint32_t& fl = unlock::At<uint32_t>(f, unlock::kFuncFlags);
                if (fl & unlock::FUNC_Delegate) { ++fnDelegate; continue; }
                if (fl & unlock::FUNC_BlueprintCallable) { ++fnAlready; continue; }
                if (skipUns && hasUnsupportedParam(f)) { ++fnSkipped; continue; }
                ++fnNew;
                if (!dry) fl |= unlock::FUNC_BlueprintCallable;
                std::string full = cname + "." + NameOf(f);
                if ((int)names.size() < maxNames) names.push_back(full);
                if (nf) fprintf(nf, "F %s\r\n", full.c_str());
            } else {
                const std::string& cn = className(fc);
                if (cn.size() < 8 || cn.compare(cn.size() - 8, 8, "Property") != 0) continue;
                if (!doProp) continue;
                uint64_t& pf = unlock::At<uint64_t>(f, unlock::kPropFlags);
                if (pf & (unlock::CPF_Parm | unlock::CPF_Deprecated)) continue;
                if (pf & unlock::CPF_BlueprintVisible) { ++propAlready; continue; }
                if (skipUns && unlock::IsUnsupportedPinClass(cn)) { ++propSkipped; continue; }
                ++propNew;
                if (!dry) { pf |= unlock::CPF_BlueprintVisible; if (readOnly) pf |= unlock::CPF_BlueprintReadOnly; }
                if (nf) fprintf(nf, "P %s.%s (%s)\r\n", cname.c_str(), NameOf(f).c_str(), cn.c_str());
            }
        }
    }
    if (nf) fclose(nf);
    const DWORD dt = GetTickCount() - t0;
    FileLog("unlock_bp%s: %d classes (%zu prefix(es)), functions +%d (already %d, unsupported %d, delegates %d), properties +%d (already %d, unsupported %d), %lu ms",
            dry ? " [dry_run]" : "", classes, prefixes.size(), fnNew, fnAlready, fnSkipped, fnDelegate, propNew, propAlready, propSkipped, dt);
    std::string arrJson = "[";
    for (size_t k = 0; k < names.size(); ++k) { if (k) arrJson += ","; arrJson += JsonStr(names[k]); }
    arrJson += "]";
    c->reply = MakeReply(c->idJson, true,
        "\"result\":{\"dry_run\":" + std::string(dry ? "true" : "false") + ",\"classes\":" + std::to_string(classes)
        + ",\"objects_scanned\":" + std::to_string(n)
        + ",\"functions\":{\"unlocked\":" + std::to_string(fnNew) + ",\"already\":" + std::to_string(fnAlready)
        + ",\"unsupported\":" + std::to_string(fnSkipped) + ",\"delegates\":" + std::to_string(fnDelegate) + "}"
        + ",\"properties\":{\"unlocked\":" + std::to_string(propNew) + ",\"already\":" + std::to_string(propAlready)
        + ",\"unsupported\":" + std::to_string(propSkipped) + "}"
        + ",\"ms\":" + std::to_string(dt) + ",\"names\":" + arrJson + "}");
    return true;
}

// AUTOMATIC run at startup (2026-11-05): called from HookProc (main thread) on every message
// while the editor is not ready; as soon as EditorReady() -> a single unlock_bp (defaults: /Script/ShooterGame, functions +
// properties, full list in DevKitApi_unlock_names.txt).
// PUBLIC VERSION: DISABLED BY DEFAULT. It only runs if the file DevKitApi_unlock_on.txt exists next to the DLL.
// Reason: the mod cooker recompiles Blueprints WITHOUT this unlock; a node that calls an unlocked function
// makes the cook fail ("should not be called from a Blueprint"). The unlock is for reading and testing in PIE, not for shipping.
static void ExecuteCommandSEH(Command* c);   // defined in DevKitApi.cpp (after the includes)
static void AutoUnlockOnce()
{
    static bool done = false;
    if (done) return;
    if (!EditorReady() || !GEditorPtr()) return;
    done = true;
    std::wstring on = DllDir() + L"DevKitApi_unlock_on.txt";
    if (GetFileAttributesW(on.c_str()) == INVALID_FILE_ATTRIBUTES) { FileLog("auto unlock_bp: off (create %ls to enable it)", on.c_str()); return; }
    Command* c = new Command();
    c->idJson = "\"auto\""; c->cmd = "unlock_bp";
    { JsonValue v; v.isNum = true; v.num = 0; c->args.emplace_back("max_names", v); }
    ExecuteCommandSEH(c);
    FileLog("auto unlock_bp at startup -> %s", c->reply.c_str());
    delete c;
}
