// DevKitApi_Landscape.h — commandes new_map / save_level / create_landscape (2026-11-04).
// Inclus par DevKitApi.cpp APRES DevKitApi_Phase4.h. Tout passe par GetProcAddress (zero lien avec UE4Editor-*.dll).
//
// PREUVES (desassemblage capstone, aucun offset invente) :
//  * ALandscapeProxy::Import(FGuid, int VertsX, int VertsY, int ComponentSizeQuads, int NumSubsections, int SubsectionSizeQuads,
//      const uint16* HeightData, const TCHAR* HeightmapFileName, const TArray<FLandscapeImportLayerInfo>&)   [Engine RVA 0xD3C600]
//    Sequence copiee du bouton "Create" du mode Landscape (UE4Editor-LandscapeEditor.dll RVA 0x1324E0..0x132800) :
//    SpawnActor(ALandscape) -> LandscapeMaterial (+0x510 en dur chez eux, ICI par reflexion) -> SetActorRelativeScale3D(&vec)
//    -> FGuid::NewGuid -> Import(rcx=this, rdx=&guid, r8=VertsX, r9=VertsY, [20]=ComponentSizeQuads, [28]=NumSubsections,
//    [30]=SubsectionSizeQuads, [38]=heights, [40]=nullptr, [48]=&layers) -> GetLandscapeInfo(true) -> UpdateLayerInfoMap(proxy,false).
//  * FLandscapeImportLayerInfo = 0x40 octets (ICppStructOps(0x40,8)) : LayerName +0x00 (FName 12 o), LayerInfo +0x10,
//    ThumbnailMIC +0x18 (ajout PRIMAL), SourceFilePath +0x20 (FString), LayerData +0x30 (TArray<uint8>, seul membre restant)
//    [Z_Construct_UScriptStruct_ALandscapeProxy_FLandscapeImportLayerInfo, Engine RVA 0x1510D10].
//  * GWorldPtr() renvoie DEJA le UWorld* (ne pas re-dereferencer : AV dans GetOutermost, vecu 2026-11-04).
//  * UEditorEngine::NewMap() [UnrealEd RVA 0x2BE3B0] ; FEditorFileUtils::SaveLevel(ULevel*, const FString&) [UnrealEd RVA 0x2D51B0].
#pragma once
#include <cstddef>

struct FGuidRaw    { uint32_t A, B, C, D; };
struct FVectorRaw  { float X, Y, Z; };
struct FRotatorRaw { float Pitch, Yaw, Roll; };
// TArrayRaw { void* Data; int32 Num; int32 Max; } : deja defini dans DevKitApi_Phase4.h (16 octets)
struct FLandscapeImportLayerInfoRaw {
    FNameRaw   LayerName;      // +0x00 (12 o)
    uint32_t   pad;            // +0x0C
    void*      LayerInfo;      // +0x10 ULandscapeLayerInfoObject*
    void*      ThumbnailMIC;   // +0x18
    FStringRaw SourceFilePath; // +0x20
    TArrayRaw  LayerData;      // +0x30 TArray<uint8>
};
static_assert(sizeof(FLandscapeImportLayerInfoRaw) == 0x40, "FLandscapeImportLayerInfo = 0x40");
static_assert(offsetof(FLandscapeImportLayerInfoRaw, LayerInfo) == 0x10, "LayerInfo +0x10");
static_assert(offsetof(FLandscapeImportLayerInfoRaw, SourceFilePath) == 0x20, "SourceFilePath +0x20");
static_assert(offsetof(FLandscapeImportLayerInfoRaw, LayerData) == 0x30, "LayerData +0x30");

typedef void* (*LS_NewMap_t)(void* editor);
typedef bool  (*LS_SaveLevel_t)(void* level, const FStringRaw* defaultFilename);
typedef void  (*LS_SpawnParamsCtor_t)(void* self);
typedef void* (*LS_SpawnActor_t)(void* world, void* cls, const FVectorRaw* loc, const FRotatorRaw* rot, const void* params);
typedef void  (*LS_SetScale_t)(void* actor, const FVectorRaw* scale);   // FVector (12 o) par valeur = par adresse en x64
typedef void  (*LS_Import_t)(void* self, const FGuidRaw* guid, int vx, int vy, int csq, int nsub, int ssq,
                             const uint16_t* heights, const wchar_t* file, const TArrayRaw* layers);
typedef void* (*LS_GetLandscapeInfo_t)(void* self, bool bSpawnNewActor);
typedef bool  (*LS_UpdateLayerInfoMap_t)(void* info, void* proxy, bool bInvalidate);
typedef void* (*LS_GetLevelScriptBP_t)(void* level, bool bDontCreate);
typedef void  (*LS_UpdateAllMats_t)(void* proxy);
// --- feuillage instancie (2026-11-04) : FFoliageMeshInfo::AddInstance [Engine RVA 0x4E7980] desassemblee :
//   rcx=MeshInfo, rdx=IFA, r8=UFoliageType*, r9=&Instance, [pile]=HISM (nullptr -> la fonction cree le composant au 1er ajout) ;
//   l'instance est recopiee en bloc 4 x movups + 1 movsd = 0x48 octets ; Rotation lue a +0x0C (FRotator::Quaternion),
//   DrawScale3D lue a +0x24..+0x2C, Base (UActorComponent*) a +0x38.
struct FFoliageInstanceRaw {
    FVectorRaw  Location;          // +0x00
    FRotatorRaw Rotation;          // +0x0C
    FRotatorRaw PreAlignRotation;  // +0x18
    FVectorRaw  DrawScale3D;       // +0x24
    float       ZOffset;           // +0x30
    uint32_t    Flags;             // +0x34 (1 = AlignToNormal)
    void*       Base;              // +0x38 (nullptr = monde)
    int32_t     ClusterIndex;      // +0x40
    int32_t     pad;               // +0x44
};
static_assert(sizeof(FFoliageInstanceRaw) == 0x48, "FFoliageInstance = 0x48");
static_assert(offsetof(FFoliageInstanceRaw, DrawScale3D) == 0x24, "DrawScale3D +0x24");
static_assert(offsetof(FFoliageInstanceRaw, Base) == 0x38, "Base +0x38");
typedef void* (*LS_GetIFA_t)(void* world, bool bCreateIfNone);               // AInstancedFoliageActor::GetInstancedFoliageActorForCurrentLevel [0x517D00]
typedef void* (*LS_FindOrAddMesh_t)(void* ifa, void* foliageType);           // AInstancedFoliageActor::FindOrAddMesh(UFoliageType*) [0x50FFC0]
typedef void  (*LS_AddInstance_t)(void* meshInfo, void* ifa, void* foliageType, const FFoliageInstanceRaw* inst, void* hism);
typedef void  (*LS_RecaptureSky_t)(void* skyLightComponent);                 // USkyLightComponent::RecaptureSky (UFUNCTION BP)
typedef void  (*LS_UpdateSkyCapture_t)(void* world);                         // static USkyLightComponent::UpdateSkyCaptureContents(UWorld*)
// --- export du terrain (2026-11-06) : fonctions du bouton "Export to file" du mode Landscape, exportees par Engine.dll
typedef void  (*LS_ExportLayer_t)(void* info, void* layerInfo, const FStringRaw* filename);    // ULandscapeInfo::ExportLayer [Engine 0xD1E320]
typedef void  (*LS_ExportHeightmap_t)(void* info, const FStringRaw* filename);                 // ULandscapeInfo::ExportHeightmap [Engine 0xD1DDF0]
typedef bool  (*LS_SetActorLocation_t)(void* actor, const FVectorRaw* loc, bool bSweep);   // AActor::SetActorLocation [Engine RVA 0x2225F0]   // ALandscapeProxy::UpdateAllComponentMaterialInstances [Engine RVA 0xD68A50]   // ULevel::GetLevelScriptBlueprint [Engine RVA 0x5BB0E0]

struct LandscapeApi {
    LS_NewMap_t NewMap = nullptr; LS_SaveLevel_t SaveLevel = nullptr; LS_SpawnParamsCtor_t SpawnParamsCtor = nullptr;
    LS_SpawnActor_t SpawnActor = nullptr; LS_SetScale_t SetScale = nullptr; LS_Import_t Import = nullptr;
    LS_GetLandscapeInfo_t GetLandscapeInfo = nullptr; LS_UpdateLayerInfoMap_t UpdateLayerInfoMap = nullptr;
    LS_GetLevelScriptBP_t GetLevelScriptBP = nullptr; LS_UpdateAllMats_t UpdateAllMats = nullptr;
    LS_SetActorLocation_t SetActorLocation = nullptr;
    LS_GetIFA_t GetIFA = nullptr; LS_FindOrAddMesh_t FindOrAddMesh = nullptr; LS_AddInstance_t AddInstance = nullptr;
    LS_RecaptureSky_t RecaptureSky = nullptr; LS_UpdateSkyCapture_t UpdateSkyCapture = nullptr;
    LS_ExportLayer_t ExportLayer = nullptr; LS_ExportHeightmap_t ExportHeightmap = nullptr;
    std::string missing; bool ok = false;
    void Init() {
        if (ok) return;
        struct R { const wchar_t* dll; const char* sym; void** dst; } rows[] = {
            { L"UE4Editor-UnrealEd.dll", "?NewMap@UEditorEngine@@QEAAPEAVUWorld@@XZ", (void**)&NewMap },
            { L"UE4Editor-UnrealEd.dll", "?SaveLevel@FEditorFileUtils@@SA_NPEAVULevel@@AEBVFString@@@Z", (void**)&SaveLevel },
            { L"UE4Editor-Engine.dll", "??0FActorSpawnParameters@@QEAA@XZ", (void**)&SpawnParamsCtor },
            { L"UE4Editor-Engine.dll", "?SpawnActor@UWorld@@QEAAPEAVAActor@@PEAVUClass@@PEBVFVector@@PEBVFRotator@@AEBUFActorSpawnParameters@@@Z", (void**)&SpawnActor },
            { L"UE4Editor-Engine.dll", "?SetActorRelativeScale3D@AActor@@QEAAXVFVector@@@Z", (void**)&SetScale },
            { L"UE4Editor-Engine.dll", "?Import@ALandscapeProxy@@QEAAXVFGuid@@HHHHHPEBGPEB_WAEBV?$TArray@UFLandscapeImportLayerInfo@@VFDefaultAllocator@@@@@Z", (void**)&Import },
            { L"UE4Editor-Engine.dll", "?GetLandscapeInfo@ALandscapeProxy@@QEAAPEAVULandscapeInfo@@_N@Z", (void**)&GetLandscapeInfo },
            { L"UE4Editor-Engine.dll", "?UpdateLayerInfoMap@ULandscapeInfo@@QEAA_NPEAVALandscapeProxy@@_N@Z", (void**)&UpdateLayerInfoMap },
            { L"UE4Editor-Engine.dll", "?GetLevelScriptBlueprint@ULevel@@QEAAPEAVULevelScriptBlueprint@@_N@Z", (void**)&GetLevelScriptBP },
            { L"UE4Editor-Engine.dll", "?UpdateAllComponentMaterialInstances@ALandscapeProxy@@QEAAXXZ", (void**)&UpdateAllMats },
            { L"UE4Editor-Engine.dll", "?SetActorLocation@AActor@@QEAA_NAEBVFVector@@_N@Z", (void**)&SetActorLocation },
            { L"UE4Editor-Engine.dll", "?GetInstancedFoliageActorForCurrentLevel@AInstancedFoliageActor@@SAPEAV1@PEAVUWorld@@_N@Z", (void**)&GetIFA },
            { L"UE4Editor-Engine.dll", "?FindOrAddMesh@AInstancedFoliageActor@@QEAAPEAUFFoliageMeshInfo@@PEAVUFoliageType@@@Z", (void**)&FindOrAddMesh },
            { L"UE4Editor-Engine.dll", "?AddInstance@FFoliageMeshInfo@@QEAAXPEAVAInstancedFoliageActor@@PEAVUFoliageType@@AEBUFFoliageInstance@@PEAVUHierarchicalInstancedStaticMeshComponent@@@Z", (void**)&AddInstance },
            { L"UE4Editor-Engine.dll", "?RecaptureSky@USkyLightComponent@@QEAAXXZ", (void**)&RecaptureSky },
            { L"UE4Editor-Engine.dll", "?UpdateSkyCaptureContents@USkyLightComponent@@SAXPEAVUWorld@@@Z", (void**)&UpdateSkyCapture },
            { L"UE4Editor-Engine.dll", "?ExportLayer@ULandscapeInfo@@QEAAXPEAVULandscapeLayerInfoObject@@AEBVFString@@@Z", (void**)&ExportLayer },
            { L"UE4Editor-Engine.dll", "?ExportHeightmap@ULandscapeInfo@@QEAAXAEBVFString@@@Z", (void**)&ExportHeightmap },
        };
        missing.clear();
        for (auto& r : rows) { *r.dst = (void*)Resolve(r.dll, r.sym); if (!*r.dst) missing += std::string(r.sym) + " "; }
        ok = missing.empty();
        if (!ok) FileLog("LandscapeApi: symboles manquants : %s", missing.c_str());
    }
};
static LandscapeApi& LApi() { static LandscapeApi a; return a; }

static double LS_ArgNum(const JsonObject& o, const char* key, double def) { const JsonValue* v = JsonGet(o, key); return (v && v->isNum) ? v->num : def; }

static bool LS_ReadFile(const std::string& pathUtf8, std::vector<uint8_t>& out)
{
    HANDLE h = CreateFileW(Utf8ToWide(pathUtf8).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{}; GetFileSizeEx(h, &sz);
    out.resize((size_t)sz.QuadPart);
    DWORD got = 0; bool ok = out.empty() || (ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size());
    CloseHandle(h); return ok;
}

// Le monde courant doit etre un niveau neuf (/Temp/...) ou sous une racine de la liste blanche
static bool LS_WorldWritable(void* world, std::string& pkgPath, std::string& why)
{
    pkgPath = PathNameOf(Api3().GetOutermost(world));
    if (pkgPath.rfind("/Temp/", 0) == 0) return true;
    return IsWritablePackagePath(pkgPath, why);
}

static bool LS_Ready(Command* c)
{
    Api().Init(); Api3().Init(); LApi().Init();
    if (!Api().ok || !Api3().ok) { c->reply = ErrReply(c, "exports not resolved: " + Api3().missing); return false; }
    if (!LApi().ok) { c->reply = ErrReply(c, "landscape exports not resolved: " + LApi().missing); return false; }
    if (!EditorReady() || !GEditorPtr() || !GWorldPtr()) { c->reply = ErrReply(c, "editor not ready"); return false; }
    return true;
}

static bool LandscapeCommand(Command* c)
{
    if (c->cmd == "new_map") {
        // {"cmd":"new_map"} : UEditorEngine::NewMap() = monde vide /Temp/Untitled_N, AUCUNE boite de dialogue
        // (le niveau ouvert est remplace SANS proposer de le sauver : verifier avant cote Python).
        if (!LS_Ready(c)) return true;
        void* world = LApi().NewMap(GEditorPtr());
        FileLog("new_map -> %s", world ? PathNameOf(world).c_str() : "(null)");
        c->reply = MakeReply(c->idJson, world != nullptr, "\"result\":{\"world\":" + JsonStr(world ? PathNameOf(world) : "") + "}");
        return true;
    }
    if (c->cmd == "save_level") {
        // {"cmd":"save_level","package":"/Game/Mods/X/MonNiveau"} -> FEditorFileUtils::SaveLevel(GWorld->PersistentLevel, <Content>\Mods\X\MonNiveau.umap)
        if (!LS_Ready(c)) return true;
        const JsonValue* pv = ArgStr(c->args, "package");
        if (!pv) { c->reply = ErrReply(c, "missing package"); return true; }
        std::string why;
        if (!IsWritablePackagePath(pv->str, why)) { c->reply = ErrReply(c, "refused (whitelist): " + pv->str + " : " + why); return true; }
        void* world = GWorldPtr();
        void* level = world ? ReadObjectProp(world, "PersistentLevel") : nullptr;
        if (!level) { c->reply = ErrReply(c, "no PersistentLevel"); return true; }
        std::wstring file = PackageToFilename(pv->str, true);
        if (file.size() > 7 && file.compare(file.size() - 7, 7, L".uasset") == 0) file.replace(file.size() - 7, 7, L".umap");
        FStringRaw fs{ (wchar_t*)file.c_str(), (int32_t)file.size() + 1, (int32_t)file.size() + 1 };
        FileLog("save_level: %s -> %S", PathNameOf(level).c_str(), file.c_str());
        bool saved = LApi().SaveLevel(level, &fs);
        WIN32_FILE_ATTRIBUTE_DATA fad{}; long long fsize = -1;
        if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fad)) fsize = ((long long)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        void* w2 = GWorldPtr();
        c->reply = MakeReply(c->idJson, saved, "\"result\":{\"saved\":" + std::string(saved ? "true" : "false") + ",\"file\":"
            + JsonStr(WideToUtf8(file.c_str(), (int)file.size())) + ",\"file_size\":" + std::to_string(fsize)
            + ",\"world\":" + JsonStr(w2 ? PathNameOf(w2) : "") + "}");
        return true;
    }
    if (c->cmd == "level_blueprint") {
        // {"cmd":"level_blueprint","create":true} -> ULevel::GetLevelScriptBlueprint(bDontCreate=!create) sur GWorld->PersistentLevel
        // (= "Blueprints > Open Level Blueprint" sans ouvrir l'editeur). Niveau neuf /Temp ou sous liste blanche.
        if (!LS_Ready(c)) return true;
        void* world = GWorldPtr();
        std::string wpkg, why;
        if (!world || !LS_WorldWritable(world, wpkg, why)) { c->reply = ErrReply(c, "refused: world package " + wpkg + " " + why); return true; }
        void* level = ReadObjectProp(world, "PersistentLevel");
        if (!level) { c->reply = ErrReply(c, "no PersistentLevel"); return true; }
        void* bp = LApi().GetLevelScriptBP(level, !ArgBool(c->args, "create", true));
        if (bp) Api3().MarkPackageDirty(bp);
        FileLog("level_blueprint -> %s", bp ? PathNameOf(bp).c_str() : "(null)");
        c->reply = MakeReply(c->idJson, bp != nullptr, "\"result\":{\"blueprint\":" + JsonStr(bp ? PathNameOf(bp) : "") + "}");
        return true;
    }
    if (c->cmd == "landscape_update_materials") {
        // {"cmd":"landscape_update_materials","actor":"/Game/.../Niveau.Niveau:PersistentLevel.Landscape_0"}
        if (!LS_Ready(c)) return true;
        const JsonValue* av = ArgStr(c->args, "actor");
        void* actor = av ? ResolveObject(av->str, false) : nullptr;
        if (!actor) { c->reply = ErrReply(c, "landscape actor not found"); return true; }
        std::string wpkg, why;
        void* world = GWorldPtr();
        if (!world || !LS_WorldWritable(world, wpkg, why)) { c->reply = ErrReply(c, "refused: world package " + wpkg + " " + why); return true; }
        LApi().UpdateAllMats(actor);
        Api3().MarkPackageDirty(actor);
        FileLog("landscape_update_materials: %s", PathNameOf(actor).c_str());
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"actor\":" + JsonStr(PathNameOf(actor)) + "}");
        return true;
    }
    if (c->cmd == "set_actor_location") {
        // {"cmd":"set_actor_location","actor":P,"x":..,"y":..,"z":..} -> AActor::SetActorLocation (survit au construction script,
        // contrairement a set_property RelativeLocation sur la racine d'un acteur Blueprint, remise a 0 a la reconstruction)
        if (!LS_Ready(c)) return true;
        const JsonValue* av = ArgStr(c->args, "actor");
        void* actor = av ? ResolveObject(av->str, false) : nullptr;
        if (!actor) { c->reply = ErrReply(c, "actor not found"); return true; }
        std::string wpkg, why;
        if (!LS_WorldWritable(GWorldPtr(), wpkg, why)) { c->reply = ErrReply(c, "refused: world package " + wpkg + " " + why); return true; }
        FVectorRaw v{ (float)LS_ArgNum(c->args, "x", 0), (float)LS_ArgNum(c->args, "y", 0), (float)LS_ArgNum(c->args, "z", 0) };
        bool moved = LApi().SetActorLocation(actor, &v, false);
        Api3().MarkPackageDirty(actor);
        FileLog("set_actor_location: %s -> (%.1f,%.1f,%.1f) %d", PathNameOf(actor).c_str(), v.X, v.Y, v.Z, (int)moved);
        c->reply = MakeReply(c->idJson, moved, "\"result\":{\"actor\":" + JsonStr(PathNameOf(actor)) + ",\"moved\":" + std::string(moved ? "true" : "false") + "}");
        return true;
    }
    if (c->cmd == "recapture_sky") {
        // {"cmd":"recapture_sky","component":".../SkyLight1.SkyLightComponent0","world_path":"(opt) monde PIE"}
        // -> USkyLightComponent::RecaptureSky (marque la capture a refaire) + UpdateSkyCaptureContents(monde) (la fait tout de suite).
        // Fonction de JEU (BlueprintCallable) : utilisable aussi sur le monde PIE (aucune ecriture d'asset).
        if (!LS_Ready(c)) return true;
        const JsonValue* cv = ArgStr(c->args, "component");
        void* comp = cv ? ResolveObject(cv->str, false) : nullptr;
        if (!comp) { c->reply = ErrReply(c, "sky light component not found"); return true; }
        void* world = GWorldPtr();
        if (const JsonValue* wv = ArgStr(c->args, "world_path")) { world = ResolveObject(wv->str, false); if (!world) { c->reply = ErrReply(c, "world not found: " + wv->str); return true; } }
        std::string wpkg, why;
        if (!LS_WorldWritable(world, wpkg, why)) { c->reply = ErrReply(c, "refused: world package " + wpkg + " " + why); return true; }
        LApi().RecaptureSky(comp);
        LApi().UpdateSkyCapture(world);
        FileLog("recapture_sky: %s dans %s", PathNameOf(comp).c_str(), PathNameOf(world).c_str());
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"component\":" + JsonStr(PathNameOf(comp)) + ",\"world\":" + JsonStr(PathNameOf(world)) + "}");
        return true;
    }
    if (c->cmd == "add_foliage") {
        // {"cmd":"add_foliage","settings":"/Game/.../X_settings.X_settings" (UFoliageType officiel : porte AttachedComponentClass = recolte),
        //  "file":"C:\\...\\x.bin" (float32 LE x 10 par instance : X,Y,Z, Pitch,Yaw,Roll, ScaleX,ScaleY,ScaleZ, Flags(0/1)), "max":N (opt)}
        if (!LS_Ready(c)) return true;
        void* world = GWorldPtr();
        std::string wpkg, why;
        if (!world || !LS_WorldWritable(world, wpkg, why)) { c->reply = ErrReply(c, "refused: world package " + wpkg + " " + why); return true; }
        const JsonValue* sv = ArgStr(c->args, "settings"); const JsonValue* fv = ArgStr(c->args, "file");
        if (!sv || !fv) { c->reply = ErrReply(c, "missing settings or file"); return true; }
        void* ft = ResolveObject(sv->str, true);
        if (!ft) { c->reply = ErrReply(c, "foliage settings not found: " + sv->str); return true; }
        void* ftCls = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/Engine.FoliageType", false);
        if (!ftCls || !Api3().IsA(ft, ftCls)) { c->reply = ErrReply(c, "not a FoliageType: " + sv->str); return true; }
        std::vector<uint8_t> buf;
        if (!LS_ReadFile(fv->str, buf) || buf.size() % 40) { c->reply = ErrReply(c, "instances file missing or size not multiple of 40: " + fv->str); return true; }
        size_t n = buf.size() / 40, maxN = (size_t)ArgInt(c->args, "max", 0);
        if (maxN && n > maxN) n = maxN;
        void* ifa = LApi().GetIFA(world, true);
        if (!ifa) { c->reply = ErrReply(c, "no InstancedFoliageActor"); return true; }
        void* info = LApi().FindOrAddMesh(ifa, ft);
        if (!info) { c->reply = ErrReply(c, "FindOrAddMesh returned null"); return true; }
        const float* f = (const float*)buf.data();
        DWORD t0 = GetTickCount();
        for (size_t i = 0; i < n; ++i, f += 10) {
            FFoliageInstanceRaw inst{};
            inst.Location = FVectorRaw{ f[0], f[1], f[2] };
            inst.Rotation = FRotatorRaw{ f[3], f[4], f[5] };
            inst.PreAlignRotation = FRotatorRaw{ 0, f[4], 0 };
            inst.DrawScale3D = FVectorRaw{ f[6], f[7], f[8] };
            inst.Flags = f[9] > 0.5f ? 1u : 0u;
            inst.ClusterIndex = -1;
            LApi().AddInstance(info, ifa, ft, &inst, nullptr);
        }
        DWORD dt = GetTickCount() - t0;
        Api3().MarkPackageDirty(ifa);
        FileLog("add_foliage: %s x%zu dans %s (%lu ms)", sv->str.c_str(), n, PathNameOf(ifa).c_str(), dt);
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"ifa\":" + JsonStr(PathNameOf(ifa)) + ",\"settings\":" + JsonStr(sv->str)
            + ",\"added\":" + std::to_string(n) + ",\"ms\":" + std::to_string(dt) + "}");
        return true;
    }
    if (c->cmd == "landscape_export") {
        // {"cmd":"landscape_export","actor":"<chemin du Landscape/LandscapeProxy charge>","out_dir":"C:\\...\\weightmaps",
        //  "layers":["/Game/.../X_LayerInfo.X_LayerInfo", ...] (opt), "heightmap":"Heightmap.png" (opt), "ext":".png" (defaut)}
        // = clic droit "Export to file" sur chaque couche + export de la heightmap, SANS rien modifier ni sauver dans le niveau.
        // N'ecrit que des fichiers image dans out_dir (aucun package) : pas de controle de liste blanche.
        if (!LS_Ready(c)) return true;
        const JsonValue* av = ArgStr(c->args, "actor");
        const JsonValue* ov = ArgStr(c->args, "out_dir");
        if (!av || !ov) { c->reply = ErrReply(c, "missing actor or out_dir"); return true; }
        void* actor = ResolveObject(av->str, false);
        if (!actor) { c->reply = ErrReply(c, "landscape actor not found: " + av->str); return true; }
        void* info = LApi().GetLandscapeInfo(actor, false);
        if (!info) { c->reply = ErrReply(c, "no LandscapeInfo for " + av->str); return true; }
        std::wstring dir = Utf8ToWide(ov->str);
        if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
        CreateDirectoryW(dir.c_str(), nullptr);
        std::string ext = ".png";
        if (const JsonValue* ev = ArgStr(c->args, "ext")) ext = ev->str;
        auto fileSize = [](const std::wstring& f) -> long long {
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            return GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &fad) ? (((long long)fad.nFileSizeHigh << 32) | fad.nFileSizeLow) : -1;
        };
        std::string items; int done = 0, failed = 0;
        DWORD t0 = GetTickCount();
        if (const JsonValue* hv = ArgStr(c->args, "heightmap")) {
            std::wstring f = dir + Utf8ToWide(hv->str);
            FStringRaw fs{ (wchar_t*)f.c_str(), (int32_t)f.size() + 1, (int32_t)f.size() + 1 };
            LApi().ExportHeightmap(info, &fs);
            long long sz = fileSize(f);
            FileLog("landscape_export heightmap -> %S (%lld o)", f.c_str(), sz);
            items += std::string(items.empty() ? "" : ",") + "{\"heightmap\":" + JsonStr(WideToUtf8(f.c_str(), (int)f.size())) + ",\"size\":" + std::to_string(sz) + "}";
            if (sz > 0) ++done; else ++failed;
        }
        if (const JsonValue* lv = ArgStr(c->args, "layers")) {     // "chemin1;chemin2;..." (le parseur JSON de la DLL n'a pas de tableaux)
            std::string all = lv->str; size_t pos = 0;
            while (pos <= all.size()) {
                size_t semi = all.find(';', pos); if (semi == std::string::npos) semi = all.size();
                std::string path = all.substr(pos, semi - pos); pos = semi + 1;
                if (path.empty()) continue;
                void* layer = ResolveObject(path, true);
                std::string name = path.substr(path.find_last_of('.') + 1);
                if (!layer) { ++failed; items += std::string(items.empty() ? "" : ",") + "{\"layer\":" + JsonStr(path) + ",\"error\":\"not found\"}"; continue; }
                std::wstring f = dir + Utf8ToWide(name + ext);
                FStringRaw fs{ (wchar_t*)f.c_str(), (int32_t)f.size() + 1, (int32_t)f.size() + 1 };
                LApi().ExportLayer(info, layer, &fs);
                long long sz = fileSize(f);
                FileLog("landscape_export layer %s -> %S (%lld o)", path.c_str(), f.c_str(), sz);
                items += std::string(items.empty() ? "" : ",") + "{\"layer\":" + JsonStr(path) + ",\"file\":" + JsonStr(WideToUtf8(f.c_str(), (int)f.size())) + ",\"size\":" + std::to_string(sz) + "}";
                if (sz > 0) ++done; else ++failed;
            }
        }
        DWORD dt = GetTickCount() - t0;
        c->reply = MakeReply(c->idJson, failed == 0, "\"result\":{\"info\":" + JsonStr(PathNameOf(info)) + ",\"exported\":" + std::to_string(done)
            + ",\"failed\":" + std::to_string(failed) + ",\"ms\":" + std::to_string(dt) + ",\"items\":[" + items + "]}");
        return true;
    }
    if (c->cmd == "create_landscape") {
        // {"cmd":"create_landscape","heights":"C:\\...\\h.r16" (uint16 LE, VertsX*VertsY, ligne = Y),"verts_x":1009,"verts_y":1009,
        //  "component_size_quads":126,"sections":2,"section_quads":63,"loc_x":..,"loc_y":..,"loc_z":..,"scale_x":..,"scale_y":..,"scale_z":..,
        //  "material":"/Game/...MI.MI","layers":"Nom|/Game/...Info.Info|C:\\...\\w.raw;Nom2|...|..." (uint8, VertsX*VertsY ; somme = 255)}
        if (!LS_Ready(c)) return true;
        void* world = GWorldPtr();
        std::string wpkg, why;
        if (!world || !LS_WorldWritable(world, wpkg, why)) { c->reply = ErrReply(c, "refused: world package " + wpkg + " " + why); return true; }
        int vx = ArgInt(c->args, "verts_x", 0), vy = ArgInt(c->args, "verts_y", 0);
        int csq = ArgInt(c->args, "component_size_quads", 0), nsub = ArgInt(c->args, "sections", 1), ssq = ArgInt(c->args, "section_quads", 0);
        if (vx < 2 || vy < 2 || csq <= 0 || ssq <= 0 || csq != nsub * ssq || (vx - 1) % csq || (vy - 1) % csq) {
            c->reply = ErrReply(c, "bad sizes: need (verts-1) % component_size_quads == 0 and component_size_quads == sections*section_quads"); return true;
        }
        const JsonValue* hv = ArgStr(c->args, "heights");
        std::vector<uint8_t> hbytes;
        if (!hv || !LS_ReadFile(hv->str, hbytes) || hbytes.size() != (size_t)vx * vy * 2) {
            c->reply = ErrReply(c, "heights file missing or wrong size (need " + std::to_string((size_t)vx * vy * 2) + " bytes, got " + std::to_string(hbytes.size()) + ")"); return true;
        }
        void* mat = nullptr;
        if (const JsonValue* mv = ArgStr(c->args, "material")) {
            mat = ResolveObject(mv->str, true);
            if (!mat) { c->reply = ErrReply(c, "material not found: " + mv->str); return true; }
        }
        // couches
        std::vector<std::vector<uint8_t>> layerData;
        std::vector<FLandscapeImportLayerInfoRaw> layers;
        std::string layersLog;
        if (const JsonValue* lv = ArgStr(c->args, "layers")) {
            std::string s = lv->str; size_t p = 0;
            while (p < s.size()) {
                size_t e = s.find(';', p); if (e == std::string::npos) e = s.size();
                std::string item = s.substr(p, e - p); p = e + 1;
                if (item.empty()) continue;
                size_t a = item.find('|'), b = (a == std::string::npos) ? a : item.find('|', a + 1);
                if (b == std::string::npos) { c->reply = ErrReply(c, "bad layer item (Nom|Info|fichier): " + item); return true; }
                std::string name = item.substr(0, a), info = item.substr(a + 1, b - a - 1), file = item.substr(b + 1);
                FLandscapeImportLayerInfoRaw L{};
                if (!MakeFName(Utf8ToWide(name).c_str(), L.LayerName)) { c->reply = ErrReply(c, "bad layer name: " + name); return true; }
                L.LayerInfo = ResolveObject(info, true);
                if (!L.LayerInfo) { c->reply = ErrReply(c, "layer info not found: " + info); return true; }
                layerData.emplace_back();
                if (!LS_ReadFile(file, layerData.back()) || layerData.back().size() != (size_t)vx * vy) {
                    c->reply = ErrReply(c, "layer file missing or wrong size: " + file); return true;
                }
                layers.push_back(L);
                layersLog += name + " ";
            }
            for (size_t i = 0; i < layers.size(); ++i)   // pointeurs poses apres remplissage (vector stable)
                layers[i].LayerData = TArrayRaw{ layerData[i].data(), (int32_t)layerData[i].size(), (int32_t)layerData[i].size() };
        }
        // ARK : le Landscape est compile DANS le module Engine -> /Script/Engine.Landscape (constate 2026-11-04) ; repli UE4 standard
        void* cls = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/Engine.Landscape", false);
        if (!cls) cls = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/Landscape.Landscape", false);
        if (!cls) { c->reply = ErrReply(c, "class Landscape not found (/Script/Engine.Landscape, /Script/Landscape.Landscape)"); return true; }
        alignas(16) uint8_t params[0x100] = {};
        LApi().SpawnParamsCtor(params);
        FVectorRaw loc{ (float)LS_ArgNum(c->args, "loc_x", 0), (float)LS_ArgNum(c->args, "loc_y", 0), (float)LS_ArgNum(c->args, "loc_z", 0) };
        FRotatorRaw rot{ 0, 0, 0 };
        FVectorRaw scale{ (float)LS_ArgNum(c->args, "scale_x", 100), (float)LS_ArgNum(c->args, "scale_y", 100), (float)LS_ArgNum(c->args, "scale_z", 100) };
        FileLog("create_landscape: world=%s verts=%dx%d csq=%d nsub=%d ssq=%d loc=(%.0f,%.0f,%.0f) scale=(%.1f,%.1f,%.1f) layers=%s",
                PathNameOf(world).c_str(), vx, vy, csq, nsub, ssq, loc.X, loc.Y, loc.Z, scale.X, scale.Y, scale.Z, layersLog.c_str());
        void* actor = LApi().SpawnActor(world, cls, &loc, &rot, params);
        if (!actor) { c->reply = ErrReply(c, "SpawnActor(ALandscape) returned null"); return true; }
        int matOffset = -1;
        if (mat) {
            PropInfo pi;
            if (!FindProp(actor, "LandscapeMaterial", pi) || pi.size != 8) { c->reply = ErrReply(c, "LandscapeMaterial property not found"); return true; }
            matOffset = pi.offset;
            *(void**)((uint8_t*)actor + pi.offset) = mat;
        }
        LApi().SetScale(actor, &scale);
        FGuidRaw guid{};
        LARGE_INTEGER qpc; QueryPerformanceCounter(&qpc);
        guid.A = (uint32_t)GetTickCount64() ^ 0x0A5C3E11u; guid.B = (uint32_t)qpc.LowPart; guid.C = (uint32_t)qpc.HighPart ^ GetCurrentThreadId();
        guid.D = (uint32_t)(uintptr_t)actor ^ 0x4F70616Cu;   // "Opal"
        TArrayRaw arr{ layers.empty() ? nullptr : layers.data(), (int32_t)layers.size(), (int32_t)layers.size() };
        DWORD t0 = GetTickCount();
        LApi().Import(actor, &guid, vx, vy, csq, nsub, ssq, (const uint16_t*)hbytes.data(), nullptr, &arr);
        DWORD tImport = GetTickCount() - t0;
        void* info = LApi().GetLandscapeInfo(actor, true);
        bool upd = info ? LApi().UpdateLayerInfoMap(info, actor, false) : false;
        if (mat) LApi().UpdateAllMats(actor);   // Import ne cree pas les MaterialInstance des composants -> damier sans cet appel
        Api3().MarkPackageDirty(actor);
        FileLog("create_landscape: OK %s (import %lu ms, info=%p, updateLayerInfoMap=%d, LandscapeMaterial@+0x%X)", PathNameOf(actor).c_str(), tImport, info, (int)upd, matOffset);
        c->reply = MakeReply(c->idJson, true, "\"result\":{\"actor\":" + JsonStr(PathNameOf(actor)) + ",\"import_ms\":" + std::to_string(tImport)
            + ",\"landscape_info\":" + std::string(info ? "true" : "false") + ",\"layers\":" + std::to_string(layers.size())
            + ",\"material_offset\":" + std::to_string(matOffset) + ",\"world\":" + JsonStr(PathNameOf(world)) + "}");
        return true;
    }
    return false;
}
