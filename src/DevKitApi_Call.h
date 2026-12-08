// DevKitApi_Call.h — commande call_function (2026-11-22) : appelle n'importe quelle UFunction (native ou Blueprint) sur un objet
// vivant, avec ses parametres, et renvoie la valeur de retour + les parametres de sortie.
//   {"cmd":"call_function","object":"<chemin>","function":"<Nom>","arg.<Param>":"<texte ImportText>",...,"dry_run":false}
// - object : un objet charge (acteur du PIE, composant, buff...). Une UClass ou un Blueprint -> son CDO (fonctions statiques
//   des bibliotheques : /Script/ShooterGame.VictoryCore, /Script/Engine.KismetMathLibrary...).
// - arg.<Param> : valeur en texte au format ImportText (comme set_property) ; nom du parametre insensible a la casse.
//   Un parametre non donne reste a zero / vide. Un nom inconnu = erreur AVANT l'appel (la reponse liste la signature).
// - dry_run=true : ne fait PAS l'appel, renvoie seulement la signature (params, sens, type).
// - Reponse : "return" (texte ExportText de la valeur de retour), "out" {nom: valeur} pour les parametres de sortie non const.
// Mecanisme = celui du moteur (UObject::CallFunctionByNameWithArguments, 4.5) : tampon de PropertiesSize octets a zero,
// UProperty::ImportText par parametre, ProcessEvent, UProperty::ExportText, puis destruction des valeurs.
//
// PREUVES :
//  - exports CoreUObject (exports\CoreUObject.txt) : ?FindFunction@UObject@@QEBAPEAVUFunction@@VFName@@@Z (0x134F20),
//    ?ProcessEvent@UObject@@UEAAXPEAVUFunction@@PEAX@Z (0x152ED0), ?GetPropertiesSize@UStruct@@QEBAHXZ (0xA14A0),
//    ?DestroyValueInternal@UProperty@@MEBAXPEAX@Z (0x12EFE0), vtables ??_7UObject@@6B@ (0x211D48) et ??_7UProperty@@6B@ (0x2147E0).
//  - ProcessEvent est VIRTUELLE (AActor::ProcessEvent la surcharge : garde « monde initialise ») -> on appelle par la vtable de
//    l'objet. Le slot n'est PAS code en dur : on le retrouve au 1er appel en cherchant l'adresse de l'export dans la vtable
//    exportee de UObject. Verifie hors ligne (pefile, 2026-11-22) : ProcessEvent = slot 72, DestroyValueInternal = slot 97.
//    Slot introuvable -> repli sur l'export direct (UObject::ProcessEvent, sans la garde d'AActor), signale dans la reponse.
//  - offsets UField::Next +0x38, UStruct::Children +0x48, UProperty::PropertyFlags +0x48, UFunction::FunctionFlags +0xA8 :
//    PDB editeur (cf. DevKitApi_Unlock.h). Drapeaux ObjectBase.h 4.5 : CPF_ConstParm 0x2, CPF_Parm 0x80, CPF_OutParm 0x100,
//    CPF_ReturnParm 0x400, CPF_NoDestructor 0x1000000000.
//  - destruction : UProperty::DestroyValue() = « si pas CPF_NoDestructor -> DestroyValueInternal (virtuelle) ». La version de
//    base fait check(0) ; UBoolProperty ne la surcharge pas -> jamais appelee sur un BoolProperty, quel que soit le drapeau.
// ⚠️ Une fonction appelee hors contexte peut faire planter l'editeur (une assertion du moteur n'est pas rattrapable par SEH).
// ⚠️ Sur un acteur du monde EDITEUR (hors PIE), AActor::ProcessEvent ne fait rien (monde non initialise) : sorties a zero.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace callfn {
    enum : uint64_t { CPF_ConstParm = 0x2ull, CPF_Parm = 0x80ull, CPF_OutParm = 0x100ull, CPF_ReturnParm = 0x400ull,
                      CPF_NoDestructor = 0x1000000000ull };
    enum : uint32_t { FUNC_Net = 0x40u, FUNC_Native = 0x400u, FUNC_Static = 0x2000u, FUNC_NetMulticast = 0x4000u,
                      FUNC_NetServer = 0x200000u, FUNC_NetClient = 0x1000000u, FUNC_BlueprintPure = 0x10000000u };

    typedef void* (*FindFunction_t)(const void* obj, const FNameRaw* name);       // FName par valeur = pointeur (12 o)
    typedef void  (*ProcessEvent_t)(void* obj, void* function, void* parms);
    typedef int   (*GetPropertiesSize_t)(const void* ustruct);
    typedef void  (*DestroyValueInternal_t)(const void* prop, void* dest);

    struct Api {
        FindFunction_t      FindFunction = nullptr;
        ProcessEvent_t      ProcessEventDirect = nullptr;
        GetPropertiesSize_t GetPropertiesSize = nullptr;
        int  processEventSlot = -1;   // slot de ProcessEvent dans la vtable UObject (-1 = introuvable)
        int  destroySlot = -1;        // slot de DestroyValueInternal dans la vtable UProperty (-1 = on ne detruit pas : fuite)
        bool init = false, ok = false;
    };

    // Cherche l'adresse d'une fonction exportee dans une vtable exportee -> index du slot, ou -1.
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

    // Controles ajoutes apres le 1er test en jeu (2026-11-22) : UProperty::ImportText ACCEPTE en silence un texte quelconque pour
    // un nombre (-> 0) et un chemin d'objet introuvable (-> None). On refuse ces deux cas AVANT l'appel (une faute de frappe ne
    // doit pas lancer la fonction avec 0 ou un objet nul). ByteProperty est exclu (accepte un nom d'enum).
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
        strtod(t.c_str(), &end);                      // accepte 5, -3, 2.5, 1e3, 0x10
        return end && end != t.c_str() && *end == '\0';
    }

    // Appel isole dans une fonction sans objet C++ (contrainte __try) : une AV dans le code du jeu est rattrapee ICI,
    // ce qui permet de rendre un message precis et de liberer le tampon.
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
    std::string note; void* target = EditTarget(obj, true, note);   // UClass / Blueprint -> CDO ; sinon l'objet lui-meme
    if (!target) { c->reply = ErrReply(c, note); return true; }

    FNameRaw fname; MakeFName(Utf8ToWide(fv->str).c_str(), fname);
    void* fn = k.FindFunction(target, &fname);
    if (!fn) {
        void* cls = Api().GetClass(target);
        c->reply = ErrReply(c, "function not found on " + (cls ? PathNameOf(cls) : std::string("?")) + ": " + fv->str);
        return true;
    }
    const uint32_t fflags = unlock::At<uint32_t>(fn, unlock::kFuncFlags);

    // VERSION PUBLIQUE : fonctions interdites (nom contenant un de ces mots, sans tenir compte de la casse). Elles peuvent
    // ecrire ou effacer des fichiers, fermer l'editeur ou lancer une commande console arbitraire. Refus meme en dry_run.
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

    // Parametres = proprietes CPF_Parm de la UFunction, dans l'ordre de declaration (Children -> Next).
    std::vector<callfn::Param> params;
    for (void* p = unlock::At<void*>(fn, unlock::kStructChildren); p; p = unlock::At<void*>(p, unlock::kFieldNext)) {
        void* pc = unlock::At<void*>(p, unlock::kObjClass);
        std::string cn = pc ? NameOf(pc) : "";
        if (cn.size() < 8 || cn.compare(cn.size() - 8, 8, "Property") != 0) continue;
        const uint64_t pf = unlock::At<uint64_t>(p, unlock::kPropFlags);
        if (!(pf & callfn::CPF_Parm)) continue;                    // variable locale d'une fonction Blueprint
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

    // Tampon des parametres : PropertiesSize octets a zero (std::vector -> operator new de la DLL -> FMemory, aligne 16).
    std::vector<uint8_t> buf((size_t)propsSize + 16, 0);
    uint8_t* parms = buf.data();
    auto destroyAll = [&]() {
        if (k.destroySlot < 0) return;                               // slot inconnu : on prefere une fuite a un appel au hasard
        for (const callfn::Param& q : params) {
            if (q.flags & callfn::CPF_NoDestructor) continue;
            if (q.type == "BoolProperty") continue;                  // ne surcharge pas DestroyValueInternal (base = check(0))
            void** vt = *(void***)q.prop;
            callfn::DestroySEH((callfn::DestroyValueInternal_t)vt[k.destroySlot], q.prop, parms + q.offset);
        }
    };

    // Arguments : cles "arg.<Param>" (insensible a la casse). Nom inconnu ou valeur illisible = erreur, sans appel.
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
        // OwnerObject = nullptr (corrige le 2026-11-22 apres le test PIE) : avec un proprietaire, UObjectPropertyBase::FindImportedObject
        // REFUSE tout objet non RF_Public d'un autre package (« Illegal TEXT reference to a private object in external package ») ->
        // impossible de passer un acteur ou un monde PIE a une fonction de bibliotheque (CDO de /Script/...). Sans proprietaire,
        // la recherche par chemin complet marche et le controle de classe du parametre reste fait par le moteur.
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

    // Appel : par la vtable de l'objet (respecte AActor::ProcessEvent et les autres surcharges), sinon export direct.
    callfn::ProcessEvent_t pe = k.ProcessEventDirect; const char* dispatch = "direct";
    if (k.processEventSlot >= 0) { pe = (callfn::ProcessEvent_t)(*(void***)target)[k.processEventSlot]; dispatch = "virtual"; }
    FileLog("call_function: %s . %s (%s, %zu param(s), %d o)", PathNameOf(target).c_str(), fv->str.c_str(), dispatch, params.size(), propsSize);
    const DWORD t0 = GetTickCount();
    unsigned code = 0;
    if (!callfn::InvokeSEH(pe, target, fn, parms, &code)) {
        char b[96]; sprintf_s(b, "exception 0x%08X inside the called function", code);
        FileLog("call_function: %s . %s -> %s", PathNameOf(target).c_str(), fv->str.c_str(), b);
        // pas de destruction : l'etat du tampon est inconnu apres une exception (fuite volontaire de quelques octets)
        c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr(b) + ",\"result\":{" + headJson() + ",\"called\":true,\"dispatch\":\""
            + dispatch + "\",\"params\":" + signatureJson() + "}");
        return true;
    }
    const DWORD dt = GetTickCount() - t0;

    // Sorties : valeur de retour + parametres de sortie non const. Delta = le tampon lui-meme -> ExportText ecrit TOUJOURS
    // la valeur (avec Delta nul, une valeur egale au defaut sort vide).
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
