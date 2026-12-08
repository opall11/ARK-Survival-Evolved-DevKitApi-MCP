// DevKitApi_Call.h - call_function command (2026-11-22): calls any UFunction (native or Blueprint) on a live object,
// with its parameters, and returns the return value + the output parameters.
//   {"cmd":"call_function","object":"<path>","function":"<Name>","arg.<Param>":"<ImportText text>",...,"dry_run":false}
// - object: a loaded object (PIE actor, component, buff...). A UClass or a Blueprint -> its CDO (static functions
//   of libraries: /Script/ShooterGame.VictoryCore, /Script/Engine.KismetMathLibrary...).
// - arg.<Param>: value as text in ImportText format (like set_property); parameter name is case-insensitive.
//   A parameter not given stays zero / empty. An unknown name = error BEFORE the call (the reply lists the signature).
// - dry_run=true: does NOT make the call, only returns the signature (params, direction, type).
// - Reply: "return" (ExportText text of the return value), "out" {name: value} for non-const output parameters.
// Mechanism = the engine's own (UObject::CallFunctionByNameWithArguments, 4.5): zeroed buffer of PropertiesSize bytes,
// UProperty::ImportText per parameter, ProcessEvent, UProperty::ExportText, then destruction of the values.
//
// EVIDENCE:
//  - CoreUObject exports (exports\CoreUObject.txt): ?FindFunction@UObject@@QEBAPEAVUFunction@@VFName@@@Z (0x134F20),
//    ?ProcessEvent@UObject@@UEAAXPEAVUFunction@@PEAX@Z (0x152ED0), ?GetPropertiesSize@UStruct@@QEBAHXZ (0xA14A0),
//    ?DestroyValueInternal@UProperty@@MEBAXPEAX@Z (0x12EFE0), vtables ??_7UObject@@6B@ (0x211D48) and ??_7UProperty@@6B@ (0x2147E0).
//  - ProcessEvent is VIRTUAL (AActor::ProcessEvent overrides it: "world initialized" guard) -> we call through the object's
//    vtable. The slot is NOT hard-coded: it is found on the 1st call by looking for the export's address in UObject's
//    exported vtable. Checked offline (pefile, 2026-11-22): ProcessEvent = slot 72, DestroyValueInternal = slot 97.
//    Slot not found -> fall back to the direct export (UObject::ProcessEvent, without AActor's guard), reported in the reply.
//  - offsets UField::Next +0x38, UStruct::Children +0x48, UProperty::PropertyFlags +0x48, UFunction::FunctionFlags +0xA8:
//    editor PDB (see DevKitApi_Unlock.h). Flags from ObjectBase.h 4.5: CPF_ConstParm 0x2, CPF_Parm 0x80, CPF_OutParm 0x100,
//    CPF_ReturnParm 0x400, CPF_NoDestructor 0x1000000000.
//  - destruction: UProperty::DestroyValue() = "if not CPF_NoDestructor -> DestroyValueInternal (virtual)". The base
//    version does check(0); UBoolProperty does not override it -> never called on a BoolProperty, whatever the flag.
// WARNING: a function called out of context can crash the editor (an engine assertion cannot be caught by SEH).
// WARNING: on an EDITOR world actor (outside PIE), AActor::ProcessEvent does nothing (world not initialized): outputs are zero.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace callfn {
    enum : uint64_t { CPF_ConstParm = 0x2ull, CPF_Parm = 0x80ull, CPF_OutParm = 0x100ull, CPF_ReturnParm = 0x400ull,
                      CPF_NoDestructor = 0x1000000000ull };
    enum : uint32_t { FUNC_Net = 0x40u, FUNC_Native = 0x400u, FUNC_Static = 0x2000u, FUNC_NetMulticast = 0x4000u,
                      FUNC_NetServer = 0x200000u, FUNC_NetClient = 0x1000000u, FUNC_BlueprintPure = 0x10000000u };

    typedef void* (*FindFunction_t)(const void* obj, const FNameRaw* name);       // FName by value = pointer (12 bytes)
    typedef void  (*ProcessEvent_t)(void* obj, void* function, void* parms);
    typedef int   (*GetPropertiesSize_t)(const void* ustruct);
    typedef void  (*DestroyValueInternal_t)(const void* prop, void* dest);

    struct Api {
        FindFunction_t      FindFunction = nullptr;
        ProcessEvent_t      ProcessEventDirect = nullptr;
        GetPropertiesSize_t GetPropertiesSize = nullptr;
        int  processEventSlot = -1;   // slot of ProcessEvent in the UObject vtable (-1 = not found)
        int  destroySlot = -1;        // slot of DestroyValueInternal in the UProperty vtable (-1 = we do not destroy: leak)
        bool init = false, ok = false;
    };

    // Looks for the address of an exported function in an exported vtable -> slot index, or -1.
    static int FindVtableSlot(const char* vtableSym, const char* fnSym, int maxSlots)
    {
        void** vt = (void**)Resolve(L"UE4Editor-CoreUObject.dll", vtableSym);
        void*  fn = (void*)Resolve(L"UE4Editor-CoreUObject.dll", fnSym);
        if (!vt || !fn) return -1;
        for (int i = 0; i < maxSlots; ++i) if (vt[i] == fn) return i;
        return -1;
    }

    static Api& Get()
    {
        static Api a;
        if (!a.init) {
            a.init = true;
            a.FindFunction       = (FindFunction_t)Resolve(L"UE4Editor-CoreUObject.dll", "?FindFunction@UObject@@QEBAPEAVUFunction@@VFName@@@Z");
            a.ProcessEventDirect = (ProcessEvent_t)Resolve(L"UE4Editor-CoreUObject.dll", "?ProcessEvent@UObject@@UEAAXPEAVUFunction@@PEAX@Z");
            a.GetPropertiesSize  = (GetPropertiesSize_t)Resolve(L"UE4Editor-CoreUObject.dll", "?GetPropertiesSize@UStruct@@QEBAHXZ");
            a.processEventSlot   = FindVtableSlot("??_7UObject@@6B@", "?ProcessEvent@UObject@@UEAAXPEAVUFunction@@PEAX@Z", 128);
            a.destroySlot        = FindVtableSlot("??_7UProperty@@6B@", "?DestroyValueInternal@UProperty@@MEBAXPEAX@Z", 160);
            a.ok = a.FindFunction && a.ProcessEventDirect && a.GetPropertiesSize;
            FileLog("call_function: init ok=%d FindFunction=%p ProcessEvent=%p GetPropertiesSize=%p slot ProcessEvent=%d slot DestroyValueInternal=%d",
                    a.ok ? 1 : 0, a.FindFunction, a.ProcessEventDirect, a.GetPropertiesSize, a.processEventSlot, a.destroySlot);
        }
        return a;
    }

    struct Param { void* prop; std::string name, type; uint64_t flags; int offset, size; bool given; };

    static bool IEquals(const std::string& a, const std::string& b)
    {
        return a.size() == b.size() && _stricmp(a.c_str(), b.c_str()) == 0;
    }
    static const char* Dir(const Param& p)
    {
        if (p.flags & CPF_ReturnParm) return "return";
        if ((p.flags & CPF_OutParm) && !(p.flags & CPF_ConstParm)) return "out";
        return "in";
    }

    // Checks added after the 1st in-game test (2026-11-22): UProperty::ImportText silently ACCEPTS any text for
    // a number (-> 0) and an object path that does not exist (-> None). Both cases are refused BEFORE the call (a typo must
    // not run the function with 0 or a null object). ByteProperty is excluded (it accepts an enum name).
    static bool IsNumericClass(const std::string& t)
    {
        return t == "IntProperty" || t == "FloatProperty" || t == "DoubleProperty" || t == "Int8Property" || t == "Int16Property"
            || t == "Int64Property" || t == "UInt16Property" || t == "UInt32Property" || t == "UInt64Property";
    }
    static std::string Trim(const std::string& s)
    {
        size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }
    static bool LooksNumeric(const std::string& s)
    {
        std::string t = Trim(s);
        if (t.empty()) return false;
        char* end = nullptr;
        strtod(t.c_str(), &end);                      // accepts 5, -3, 2.5, 1e3, 0x10
        return end && end != t.c_str() && *end == '\0';
    }

    // Call isolated in a function with no C++ object (__try constraint): an AV in the game code is caught HERE,
    // which lets us return a precise message and free the buffer.
    static bool InvokeSEH(ProcessEvent_t pe, void* obj, void* fn, void* parms, unsigned* code)
    {
        __try { pe(obj, fn, parms); return true; }
        __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static void DestroySEH(DestroyValueInternal_t d, const void* prop, void* dest)
    {
        __try { d(prop, dest); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

static bool CallCommand(Command* c)
{
    if (c->cmd != "call_function") return false;
    Api().Init(); Api3().Init();
    callfn::Api& k = callfn::Get();
    if (!Api().ok || !Api3().ok || !k.ok) { c->reply = ErrReply(c, "exports not resolved: " + Api3().missing); return true; }
    if (!EditorReady()) { c->reply = ErrReply(c, "editor not ready"); return true; }
    const JsonValue* ov = ArgStr(c->args, "object"); const JsonValue* fv = ArgStr(c->args, "function");
    if (!ov || !fv) { c->reply = ErrReply(c, "missing object or function"); return true; }
    const bool dry = ArgBool(c->args, "dry_run", false);

    void* obj = ResolveObject(ov->str, true);
    if (!obj) { c->reply = ErrReply(c, "object not found: " + ov->str); return true; }
    std::string note; void* target = EditTarget(obj, true, note);   // UClass / Blueprint -> CDO; otherwise the object itself
    if (!target) { c->reply = ErrReply(c, note); return true; }

    FNameRaw fname; MakeFName(Utf8ToWide(fv->str).c_str(), fname);
    void* fn = k.FindFunction(target, &fname);
    if (!fn) {
        void* cls = Api().GetClass(target);
        c->reply = ErrReply(c, "function not found on " + (cls ? PathNameOf(cls) : std::string("?")) + ": " + fv->str);
        return true;
    }
    const uint32_t fflags = unlock::At<uint32_t>(fn, unlock::kFuncFlags);

    // PUBLIC VERSION: forbidden functions (name containing one of these words, case-insensitive). They can
    // write or delete files, close the editor or run an arbitrary console command. Refused even in dry_run.
    {
        static const char* const kBlocked[] = { "save", "delete", "rename", "upload", "cook", "quit", "exit",
                                                "shutdown", "restart", "consolecommand", "execcommand", "package" };
        std::string low = NameOf(fn);
        for (char& ch : low) ch = (char)tolower((unsigned char)ch);
        for (const char* w : kBlocked) {
            if (low.find(w) != std::string::npos) {
                c->reply = ErrReply(c, "refused: function '" + NameOf(fn) + "' is blocked for safety (name contains '" + w + "')");
                FileLog("call_function: refused %s (blocked word %s)", NameOf(fn).c_str(), w);
                return true;
            }
        }
    }

    // Parameters = CPF_Parm properties of the UFunction, in declaration order (Children -> Next).
    std::vector<callfn::Param> params;
    for (void* p = unlock::At<void*>(fn, unlock::kStructChildren); p; p = unlock::At<void*>(p, unlock::kFieldNext)) {
        void* pc = unlock::At<void*>(p, unlock::kObjClass);
        std::string cn = pc ? NameOf(pc) : "";
        if (cn.size() < 8 || cn.compare(cn.size() - 8, 8, "Property") != 0) continue;
        const uint64_t pf = unlock::At<uint64_t>(p, unlock::kPropFlags);
        if (!(pf & callfn::CPF_Parm)) continue;                    // local variable of a Blueprint function
        callfn::Param q{ p, NameOf(p), cn, pf, Api3().GetOffset(p), Api3().GetSize(p), false };
        params.push_back(q);
    }

    const int propsSize = k.GetPropertiesSize(fn);
    int needed = 0;
    for (const callfn::Param& q : params) if (q.offset + q.size > needed) needed = q.offset + q.size;
    if (propsSize < needed || propsSize < 0 || propsSize > (1 << 20)) {
        c->reply = ErrReply(c, "unexpected PropertiesSize " + std::to_string(propsSize) + " (params need " + std::to_string(needed) + ")");
        return true;
    }

    auto signatureJson = [&]() {
        std::string s = "[";
        for (size_t i = 0; i < params.size(); ++i) {
            const callfn::Param& q = params[i];
            if (i) s += ",";
            s += "{\"name\":" + JsonStr(q.name) + ",\"type\":" + JsonStr(q.type) + ",\"dir\":\"" + callfn::Dir(q) + "\""
               + ",\"given\":" + (q.given ? "true" : "false") + "}";
        }
        return s + "]";
    };
    auto headJson = [&]() {
        return "\"object\":" + JsonStr(PathNameOf(target)) + ",\"target\":" + JsonStr(note) + ",\"function\":" + JsonStr(PathNameOf(fn))
             + ",\"function_flags\":" + std::to_string(fflags)
             + ",\"native\":" + ((fflags & callfn::FUNC_Native) ? "true" : "false")
             + ",\"static\":" + ((fflags & callfn::FUNC_Static) ? "true" : "false")
             + ",\"pure\":" + ((fflags & callfn::FUNC_BlueprintPure) ? "true" : "false")
             + ",\"net\":\"" + ((fflags & callfn::FUNC_NetServer) ? "server" : (fflags & callfn::FUNC_NetClient) ? "client"
                               : (fflags & callfn::FUNC_NetMulticast) ? "multicast" : (fflags & callfn::FUNC_Net) ? "net" : "") + "\"";
    };

    // Parameter buffer: PropertiesSize zeroed bytes (std::vector -> the DLL's operator new -> FMemory, 16-aligned).
    std::vector<uint8_t> buf((size_t)propsSize + 16, 0);
    uint8_t* parms = buf.data();
    auto destroyAll = [&]() {
        if (k.destroySlot < 0) return;                               // unknown slot: a leak is better than a random call
        for (const callfn::Param& q : params) {
            if (q.flags & callfn::CPF_NoDestructor) continue;
            if (q.type == "BoolProperty") continue;                  // does not override DestroyValueInternal (base = check(0))
            void** vt = *(void***)q.prop;
            callfn::DestroySEH((callfn::DestroyValueInternal_t)vt[k.destroySlot], q.prop, parms + q.offset);
        }
    };

    // Arguments: keys "arg.<Param>" (case-insensitive). Unknown name or unreadable value = error, no call.
    std::string errText; FCaptureDevice errDev{ g_captureVtable, false, true, &errText, 0, false };
    for (const auto& kv : c->args) {
        if (kv.first.compare(0, 4, "arg.") != 0) continue;
        const std::string pname = kv.first.substr(4);
        callfn::Param* hit = nullptr;
        for (callfn::Param& q : params) if (callfn::IEquals(q.name, pname)) { hit = &q; break; }
        if (!hit || (hit->flags & callfn::CPF_ReturnParm)) {
            destroyAll();
            c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr("unknown parameter: " + pname) + ",\"result\":{" + headJson()
                + ",\"called\":false,\"params\":" + signatureJson() + "}");
            return true;
        }
        const JsonValue& v = kv.second;
        std::string valueStr = v.isNum ? std::to_string(v.num) : v.isBool ? (v.b ? "True" : "False") : v.str;
        if (dry) { hit->given = true; continue; }
        if (callfn::IsNumericClass(hit->type) && !callfn::LooksNumeric(valueStr)) {
            destroyAll();
            c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr("not a number for parameter " + hit->name + " (" + hit->type + "): " + valueStr)
                + ",\"result\":{" + headJson() + ",\"called\":false,\"params\":" + signatureJson() + "}");
            return true;
        }
        std::wstring wval = Utf8ToWide(valueStr);
        // OwnerObject = nullptr (fixed on 2026-11-22 after the PIE test): with an owner, UObjectPropertyBase::FindImportedObject
        // REFUSES any non-RF_Public object from another package ("Illegal TEXT reference to a private object in external package") ->
        // impossible to pass a PIE actor or world to a library function (CDO of /Script/...). Without an owner,
        // lookup by full path works and the engine still checks the parameter's class.
        const wchar_t* r = Api3().ImportText(hit->prop, wval.c_str(), parms + hit->offset, 0 /*PPF_None*/, nullptr, &errDev);
        if (r && (hit->type == "ObjectProperty" || hit->type == "ClassProperty") && hit->size == 8) {
            const std::string t = callfn::Trim(valueStr);
            if (!t.empty() && !callfn::IEquals(t, "None") && *(void**)(parms + hit->offset) == nullptr) {
                destroyAll();
                c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr("object not found for parameter " + hit->name + " (" + hit->type + "): " + valueStr)
                    + ",\"result\":{" + headJson() + ",\"called\":false,\"params\":" + signatureJson() + ",\"messages\":" + JsonStr(errText) + "}");
                return true;
            }
        }
        if (!r) {
            destroyAll();
            c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr("ImportText failed for parameter " + hit->name + " (" + hit->type + "): " + valueStr)
                + ",\"result\":{" + headJson() + ",\"called\":false,\"params\":" + signatureJson() + ",\"messages\":" + JsonStr(errText) + "}");
            return true;
        }
        hit->given = true;
    }

    if (dry) {
        c->reply = MakeReply(c->idJson, true, "\"result\":{" + headJson() + ",\"called\":false,\"dry_run\":true,\"params\":" + signatureJson() + "}");
        return true;
    }

    // Call: through the object's vtable (honors AActor::ProcessEvent and other overrides), otherwise the direct export.
    callfn::ProcessEvent_t pe = k.ProcessEventDirect; const char* dispatch = "direct";
    if (k.processEventSlot >= 0) { pe = (callfn::ProcessEvent_t)(*(void***)target)[k.processEventSlot]; dispatch = "virtual"; }
    FileLog("call_function: %s . %s (%s, %zu param(s), %d bytes)", PathNameOf(target).c_str(), fv->str.c_str(), dispatch, params.size(), propsSize);
    const DWORD t0 = GetTickCount();
    unsigned code = 0;
    if (!callfn::InvokeSEH(pe, target, fn, parms, &code)) {
        char b[96]; sprintf_s(b, "exception 0x%08X inside the called function", code);
        FileLog("call_function: %s . %s -> %s", PathNameOf(target).c_str(), fv->str.c_str(), b);
        // no destruction: the buffer state is unknown after an exception (deliberate leak of a few bytes)
        c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr(b) + ",\"result\":{" + headJson() + ",\"called\":true,\"dispatch\":\""
            + dispatch + "\",\"params\":" + signatureJson() + "}");
        return true;
    }
    const DWORD dt = GetTickCount() - t0;

    // Outputs: return value + non-const output parameters. Delta = the buffer itself -> ExportText ALWAYS writes
    // the value (with a null Delta, a value equal to the default comes out empty).
    std::string ret, outJson = "{"; bool hasRet = false, firstOut = true;
    for (const callfn::Param& q : params) {
        const char* d = callfn::Dir(q);
        if (d[0] == 'i') continue;
        FStringRaw out{};
        Api3().ExportText_InContainer(q.prop, 0, &out, parms, parms, target, 0 /*PPF_None*/, nullptr);
        std::string value = TakeFString(out);
        if (d[0] == 'r') { ret = value; hasRet = true; }
        else { if (!firstOut) outJson += ","; firstOut = false; outJson += JsonStr(q.name) + ":" + JsonStr(value); }
    }
    outJson += "}";
    destroyAll();
    FileLog("call_function: %s . %s -> ok (%lu ms)%s%s", PathNameOf(target).c_str(), fv->str.c_str(), dt, hasRet ? " return=" : "", hasRet ? ret.substr(0, 200).c_str() : "");
    c->reply = MakeReply(c->idJson, true, "\"result\":{" + headJson() + ",\"called\":true,\"dispatch\":\"" + dispatch + "\""
        + ",\"params\":" + signatureJson() + (hasRet ? ",\"return\":" + JsonStr(ret) : "") + ",\"out\":" + outJson
        + ",\"ms\":" + std::to_string(dt) + ",\"messages\":" + JsonStr(errText) + "}");
    return true;
}
