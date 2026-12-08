// DevKitApi_Shot.h — commande screenshot (2026-11-22) : capture l'image du jeu pendant un Play In Editor et l'ecrit
// dans un fichier (.png ou .bmp), pour que Claude VOIE le resultat d'un mod (HighResShot sort noir avec TrueSky).
//   {"cmd":"screenshot","out":"C:\\...\\essai.png","method":"auto|viewport|window","max_width":1280,"world":"<monde PIE>","crop":true}
// - method "viewport" : lit les pixels de la texture du viewport du jeu (FRenderTarget::ReadPixels) = l'image 3D + le HUD
//   Canvas, a la resolution de rendu, SANS les widgets Slate/UMG. Marche fenetre masquee.
// - method "window"   : photographie la fenetre Windows qui contient le jeu (PrintWindow + PW_RENDERFULLCONTENT) = ce que l'utilisateur
//   voit, widgets compris ; recadree sur le viewport du jeu quand sa geometrie Slate est coherente ("crop":false = fenetre entiere).
// - method "auto" (defaut) : viewport, puis window si le viewport est impossible ou noir.
// - max_width : reduit l'image (moyenne de zone) si elle est plus large ; 0 = taille reelle.
// - Reponse : file, width/height, src_width/src_height, method, format, bytes, mean_luma (0-255), black, tried, world.
//
// PREUVES (desassemblage capstone de UE4Editor-Engine.dll / SlateCore / Core, tools\disasm_rva.py, 2026-11-22) :
//  - UWorld::GetGameViewport() [Engine 0xACDED0] = GEngine->GetWorldContextFromWorld(this)->GameViewport (+0x208) ;
//    UWorld::GetGameViewportSceneViewport() [0xACDF00] = ce GameViewport->Viewport (+0xD0) = FViewport*. Les deux rendent
//    nullptr pour un monde sans contexte ou sans viewport (monde serveur UEDPIE_1, monde editeur).
//  - Le FViewport d'un PIE est un FSceneViewport = FViewportFrame(+0) + FViewport(+8) [GetViewport 0x4715C0]. ⚠️ Constate en
//    PIE « dans le viewport de l'editeur » (lecture memoire, 2026-11-22) : le 1er mot du FViewport n'est PAS la vtable exportee
//    ??_7FSceneViewport@@6BFRenderTarget@@@ mais une COPIE de cette vtable dans UE4Editor-LevelEditor.dll (ses slots sont
//    des « jmp [import] » vers les methodes FSceneViewport d'Engine) ; en revanche le mot a -8 est bien
//    ??_7FSceneViewport@@6BFViewportFrame@@@ d'Engine. On reconnait donc un FSceneViewport si l'UNE des deux vtables exportees
//    est en place, et on n'appelle AUCUN slot virtuel : tout est lu par offset.
//  - Offsets du FViewport (this = sous-objet FViewport) : RenderTargetTextureRHI +0x08 (FRenderTarget::GetRenderTargetTexture
//    0xA1DEE0), ViewportRHI +0xB0, SizeX +0xB8, SizeY +0xBC (GetSizeXY = slot 2, 0x46E4A0), bUseSeparateRenderTarget +0x25A
//    (FSceneViewport::BeginRenderFrame 0x10E0870 / EndRenderFrame 0x10F9000). Mesure en PIE dans l'editeur : texture non nulle,
//    ViewportRHI nul, 1016x890, octet +0x25A = 1.
//    Octet a 0 = le jeu dessine directement dans le backbuffer de sa fenetre : +0x08 n'est valable qu'ENTRE BeginRenderFrame et
//    EndRenderFrame -> ReadPixels hors de ce moment lirait une texture nulle sur le fil de rendu (plantage non rattrapable).
//    On REFUSE donc "viewport" si l'octet est a 0 ou si la texture est nulle, et on passe a "window".
//  - FRenderTarget::ReadPixels(TArray<FColor>&, FReadSurfaceDataFlags, FIntRect) [0xA50610] : flags et rect passes par pointeur
//    (structs > 8 o). FReadSurfaceDataFlags tel que construit par GetViewportScreenShot [0xA22870] : CubeFace=6 (+0),
//    CompressionMode=0 (+4), bLinearToGamma=1 (+8), MaxDepthRange=16000.0 (+0xC), bOutputStencil=0 (+0x10), MipLevel=0 (+0x11).
//  - Fenetre : FSceneViewport::FindWindow() [0x10FDC70, exportee sous le nom FindWindowW a cause de windows.h ; this =
//    FSceneViewport* = FViewport* - 8 ; ViewportWidget +0x240 -> FSlateApplication::FindWidgetWindow] -> TSharedPtr<SWindow> ;
//    SWindow::GetNativeWindow() [SlateCore 0x98BE0] -> TSharedPtr<FGenericWindow> (copie : compteur +0 du controleur
//    incremente) ; FWindowsWindow::GetHWnd() [Core 0x328E50] = [this+0x28].
//    ⚠️ UGameViewportClient::GetWindow() [0x10B0D0, TWeakPtr +0xE0] est VIDE en PIE dans l'editeur (constate) : repli seulement.
//    FSceneViewport::GetWindow() rend nullptr dans ce build. Dernier repli : fenetre « UnrealWindow » du processus qui contient
//    le centre du viewport (geometrie Slate, coordonnees bureau).
//  - Recadrage : FSceneViewport::UpdateCachedGeometry [0x113C480] ecrit FSceneViewport+0x1E0 = CachedGeometry ; FGeometry
//    (constructeur SlateCore 0x28F10) : Size +0, Scale +8, AbsolutePosition +0xC (espace bureau, mis a jour a chaque Tick).
//    Mesure en PIE : Size 1016.0x889.5, Scale 1.00, AbsolutePosition (879.5,152.0) pour un viewport 1016x890, fenetre a (-8,-8).
//    Utilise seulement si Size*Scale == taille du viewport (a 4 px pres) et si le rectangle tient dans la fenetre.
//  - PNG : FImageUtils::CompressImageArray(W, H, TArray<FColor>&, TArray<uint8>&) [0x4FA5F0] (celle des captures du moteur ;
//    echange R et B dans la source). Resultat vide -> PNG non compresse ecrit par la DLL (DevKitApi_ShotImage.h).
//  - GDI (gdi32.dll) resolu par GetProcAddress : la table d'imports de la DLL ne change pas (check_dll.py).
// ⚠️ Le processus du DevKit n'est pas « DPI aware » : tailles en pixels LOGIQUES (ecran 4K a 150 % -> fenetre 2576x1408).
#pragma once
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <string>
#include <vector>
#include "DevKitApi_ShotImage.h"

namespace shot {
    using shotimg::Image;
    constexpr size_t    kVpTexture = 0x08, kVpSizeX = 0xB8, kVpSizeY = 0xBC, kVpSeparateRT = 0x25A;
    constexpr ptrdiff_t kVpToSceneViewport = -8;             // FViewport* = FSceneViewport* + 8
    constexpr size_t    kSvCachedGeometry = 0x1E0;           // depuis le debut du FSceneViewport

    struct TArrayRaw   { void* Data; int32_t Num; int32_t Max; };
    struct FIntRectRaw { int32_t MinX, MinY, MaxX, MaxY; };
    struct FReadSurfaceDataFlagsRaw {
        int32_t CubeFace; int32_t CompressionMode; uint8_t bLinearToGamma; uint8_t pad0[3];
        float MaxDepthRange; uint8_t bOutputStencil; uint8_t MipLevel; uint8_t pad1[6];
    };
    static_assert(offsetof(FReadSurfaceDataFlagsRaw, MaxDepthRange) == 0x0C, "MaxDepthRange +0xC");
    static_assert(offsetof(FReadSurfaceDataFlagsRaw, bOutputStencil) == 0x10, "bOutputStencil +0x10");

    typedef void*          (*WorldGetPtr_t)(const void* world);
    typedef bool           (*ReadPixels_t)(void* renderTarget, TArrayRaw* out, FReadSurfaceDataFlagsRaw* flags, FIntRectRaw* rect);
    typedef void           (*CompressImageArray_t)(int w, int h, TArrayRaw* src, TArrayRaw* dst);
    typedef TSharedPtrRaw* (*GetSharedPtr_t)(void* self, TSharedPtrRaw* out);
    typedef HWND           (*GetHWnd_t)(const void* fwindowsWindow);

    typedef HDC     (WINAPI *CreateCompatibleDC_t)(HDC);
    typedef HBITMAP (WINAPI *CreateDIBSection_t)(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD);
    typedef HGDIOBJ (WINAPI *SelectObject_t)(HDC, HGDIOBJ);
    typedef BOOL    (WINAPI *DeleteObject_t)(HGDIOBJ);
    typedef BOOL    (WINAPI *DeleteDC_t)(HDC);
    typedef BOOL    (WINAPI *GdiFlush_t)();

    struct Api {
        WorldGetPtr_t        GetGameViewport = nullptr, GetGameViewportSceneViewport = nullptr;
        ReadPixels_t         ReadPixels = nullptr;
        CompressImageArray_t CompressImageArray = nullptr;
        GetSharedPtr_t       SvFindWindow = nullptr, GvcGetWindow = nullptr, SWindowGetNativeWindow = nullptr;
        GetHWnd_t            GetHWnd = nullptr;
        void*                vtRenderTarget = nullptr;       // ??_7FSceneViewport@@6BFRenderTarget@@@   (mot +0 du FViewport)
        void*                vtViewportFrame = nullptr;      // ??_7FSceneViewport@@6BFViewportFrame@@@  (mot -8 du FViewport)
        CreateCompatibleDC_t CreateCompatibleDC = nullptr;
        CreateDIBSection_t   CreateDIBSection = nullptr;
        SelectObject_t       SelectObject = nullptr;
        DeleteObject_t       DeleteObject = nullptr;
        DeleteDC_t           DeleteDC = nullptr;
        GdiFlush_t           GdiFlush = nullptr;
        bool init = false, okWorld = false, okViewport = false, okWindow = false;
    };
    static Api& Get()
    {
        static Api a;
        if (!a.init) {
            a.init = true;
            const wchar_t* E = L"UE4Editor-Engine.dll";
            a.GetGameViewport              = (WorldGetPtr_t)Resolve(E, "?GetGameViewport@UWorld@@QEBAPEAVUGameViewportClient@@XZ");
            a.GetGameViewportSceneViewport = (WorldGetPtr_t)Resolve(E, "?GetGameViewportSceneViewport@UWorld@@QEBAPEAVFViewport@@XZ");
            a.ReadPixels         = (ReadPixels_t)Resolve(E, "?ReadPixels@FRenderTarget@@QEAA_NAEAV?$TArray@VFColor@@VFDefaultAllocator@@@@VFReadSurfaceDataFlags@@UFIntRect@@@Z");
            a.CompressImageArray = (CompressImageArray_t)Resolve(E, "?CompressImageArray@FImageUtils@@SAXHHAEAV?$TArray@VFColor@@VFDefaultAllocator@@@@AEAV?$TArray@EVFDefaultAllocator@@@@@Z");
            a.SvFindWindow       = (GetSharedPtr_t)Resolve(E, "?FindWindowW@FSceneViewport@@QEAA?AV?$TSharedPtr@VSWindow@@$0A@@@XZ");
            a.GvcGetWindow       = (GetSharedPtr_t)Resolve(E, "?GetWindow@UGameViewportClient@@QEAA?AV?$TSharedPtr@VSWindow@@$0A@@@XZ");
            a.vtRenderTarget     = (void*)Resolve(E, "??_7FSceneViewport@@6BFRenderTarget@@@");
            a.vtViewportFrame    = (void*)Resolve(E, "??_7FSceneViewport@@6BFViewportFrame@@@");
            a.SWindowGetNativeWindow = (GetSharedPtr_t)Resolve(L"UE4Editor-SlateCore.dll", "?GetNativeWindow@SWindow@@QEAA?AV?$TSharedPtr@VFGenericWindow@@$0A@@@XZ");
            a.GetHWnd            = (GetHWnd_t)Resolve(L"UE4Editor-Core.dll", "?GetHWnd@FWindowsWindow@@QEBAPEAUHWND__@@XZ");
            HMODULE g = GetModuleHandleW(L"gdi32.dll"); if (!g) g = LoadLibraryW(L"gdi32.dll");
            if (g) {
                a.CreateCompatibleDC = (CreateCompatibleDC_t)GetProcAddress(g, "CreateCompatibleDC");
                a.CreateDIBSection   = (CreateDIBSection_t)GetProcAddress(g, "CreateDIBSection");
                a.SelectObject       = (SelectObject_t)GetProcAddress(g, "SelectObject");
                a.DeleteObject       = (DeleteObject_t)GetProcAddress(g, "DeleteObject");
                a.DeleteDC           = (DeleteDC_t)GetProcAddress(g, "DeleteDC");
                a.GdiFlush           = (GdiFlush_t)GetProcAddress(g, "GdiFlush");
            }
            a.okWorld    = a.GetGameViewport && a.GetGameViewportSceneViewport;
            a.okViewport = a.okWorld && a.ReadPixels && (a.vtRenderTarget || a.vtViewportFrame);
            a.okWindow   = a.okWorld && a.CreateCompatibleDC && a.CreateDIBSection && a.SelectObject && a.DeleteObject && a.DeleteDC;
            FileLog("screenshot: init world=%d viewport=%d window=%d png=%d (ReadPixels=%p vt FRenderTarget=%p vt FViewportFrame=%p FindWindow=%p GvcGetWindow=%p GetNativeWindow=%p GetHWnd=%p)",
                    a.okWorld ? 1 : 0, a.okViewport ? 1 : 0, a.okWindow ? 1 : 0, a.CompressImageArray ? 1 : 0,
                    a.ReadPixels, a.vtRenderTarget, a.vtViewportFrame, a.SvFindWindow, a.GvcGetWindow, a.SWindowGetNativeWindow, a.GetHWnd);
        }
        return a;
    }

    struct VpInfo {
        void* vt0; void* vtFrame; bool isScene; void* texture; uint8_t separate; int sizeX, sizeY;
        float geoSizeX, geoSizeY, geoScale, geoAbsX, geoAbsY;
    };
    // La geometrie Slate du viewport decrit-elle bien CE viewport ? (sinon : pas de recadrage, pas de recherche par point)
    static bool GeoOk(const VpInfo& vi)
    {
        if (!vi.isScene) return false;
        const float dw = vi.geoSizeX * vi.geoScale, dh = vi.geoSizeY * vi.geoScale;
        if (!(dw == dw) || !(dh == dh) || !(vi.geoAbsX == vi.geoAbsX) || !(vi.geoAbsY == vi.geoAbsY)) return false;     // NaN
        return std::fabs(dw - (float)vi.sizeX) <= 4.0f && std::fabs(dh - (float)vi.sizeY) <= 4.0f
            && std::fabs(vi.geoAbsX) < 100000.0f && std::fabs(vi.geoAbsY) < 100000.0f;
    }

    // --- acces moteur isoles (pas d'objet C++ a destructeur a cote d'un __try) ---
    static bool WorldPtrSEH(WorldGetPtr_t fn, const void* world, void** out)
    {
        __try { *out = fn(world); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { *out = nullptr; return false; }
    }
    static bool ReadVpInfoSEH(void* vp, const Api* a, VpInfo* o)
    {
        __try {
            o->vt0 = *(void**)vp;
            o->isScene = a->vtRenderTarget && o->vt0 == a->vtRenderTarget;
            if (!o->isScene && a->vtViewportFrame) {
                o->vtFrame = *(void**)((char*)vp + kVpToSceneViewport);
                o->isScene = o->vtFrame == a->vtViewportFrame;
            }
            if (!o->isScene) return true;                                 // pas un FSceneViewport : on ne lit RIEN d'autre
            o->texture  = *(void**)((char*)vp + kVpTexture);
            o->separate = *(uint8_t*)((char*)vp + kVpSeparateRT);
            o->sizeX    = *(int32_t*)((char*)vp + kVpSizeX);
            o->sizeY    = *(int32_t*)((char*)vp + kVpSizeY);
            const float* g = (const float*)((char*)vp + kVpToSceneViewport + kSvCachedGeometry);
            o->geoSizeX = g[0]; o->geoSizeY = g[1]; o->geoScale = g[2]; o->geoAbsX = g[3]; o->geoAbsY = g[4];
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static bool ReadPixelsSEH(ReadPixels_t fn, void* vp, TArrayRaw* out, FReadSurfaceDataFlagsRaw* fl, FIntRectRaw* rc, unsigned* code)
    {
        __try { return fn(vp, out, fl, rc); }
        __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static bool CompressSEH(CompressImageArray_t fn, int w, int h, TArrayRaw* src, TArrayRaw* dst)
    {
        __try { fn(w, h, src, dst); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // HWND d'un SWindow obtenu par `getWindow(self)` (TSharedPtr<SWindow> rendu par valeur). On rend nos references ; jamais
    // la derniere (le moteur garde les siennes) -> on ne detruit rien d'ici.
    static HWND HwndFromSEH(const Api* a, GetSharedPtr_t getWindow, void* self)
    {
        HWND h = nullptr;
        __try {
            TSharedPtrRaw sw{ nullptr, nullptr }, nw{ nullptr, nullptr };
            getWindow(self, &sw);
            if (sw.Object) {
                a->SWindowGetNativeWindow(sw.Object, &nw);               // TSharedPtr<FGenericWindow>
                if (nw.Object) h = a->GetHWnd(nw.Object);
                if (nw.Controller && nw.Controller[0] > 1) --nw.Controller[0];
            }
            if (sw.Controller && sw.Controller[0] > 1) --sw.Controller[0];
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { h = nullptr; }
        return h;
    }
    // Dernier repli : la fenetre « UnrealWindow » visible de CE processus, la plus haute dans l'ordre d'empilement, qui contient le point.
    struct FindByPoint { POINT pt; HWND found; };
    static BOOL CALLBACK EnumByPointProc(HWND h, LPARAM lp)
    {
        FindByPoint* f = (FindByPoint*)lp;
        DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || IsIconic(h)) return TRUE;
        wchar_t cls[64] = {}; GetClassNameW(h, cls, 63);
        if (wcscmp(cls, L"UnrealWindow") != 0) return TRUE;
        RECT r{}; if (!GetWindowRect(h, &r) || !PtInRect(&r, f->pt)) return TRUE;
        f->found = h; return FALSE;
    }

    static void FreeUE(void* p) { if (p && !Alloc().useCrt) Alloc().Free(p); }

    // Lecture des pixels du viewport du jeu. Refuse (sans appel moteur) les cas ou ReadPixels serait dangereux.
    static bool CaptureViewport(const Api& a, void* vp, const VpInfo& vi, Image& img, std::string& why)
    {
        if (!a.okViewport) { why = "exports not resolved"; return false; }
        if (!vi.isScene) { why = "the game viewport is not an FSceneViewport"; return false; }
        if (!vi.separate) { why = "the game draws straight into its window backbuffer (no texture of its own): ReadPixels is unsafe here"; return false; }
        if (!vi.texture) { why = "the viewport render target texture is null"; return false; }
        if (vi.sizeX < 16 || vi.sizeY < 16 || vi.sizeX > 16384 || vi.sizeY > 16384) {
            why = "unexpected viewport size " + std::to_string(vi.sizeX) + "x" + std::to_string(vi.sizeY); return false;
        }
        TArrayRaw px{ nullptr, 0, 0 };
        FReadSurfaceDataFlagsRaw fl{}; fl.CubeFace = 6; fl.CompressionMode = 0; fl.bLinearToGamma = 1; fl.MaxDepthRange = 16000.0f;
        FIntRectRaw rc{ 0, 0, vi.sizeX, vi.sizeY };
        unsigned code = 0;
        const bool ok = ReadPixelsSEH(a.ReadPixels, vp, &px, &fl, &rc, &code);
        if (code) { char b[64]; sprintf_s(b, "exception 0x%08X in ReadPixels", code); why = b; return false; }   // tampon dans un etat inconnu : fuite volontaire
        if (!ok || !px.Data || px.Num != vi.sizeX * vi.sizeY) {
            why = "ReadPixels returned " + std::string(ok ? "true" : "false") + " with " + std::to_string(px.Num) + " pixel(s) for "
                + std::to_string(vi.sizeX) + "x" + std::to_string(vi.sizeY);
            FreeUE(px.Data); return false;
        }
        img.w = vi.sizeX; img.h = vi.sizeY;
        img.px.assign((const uint32_t*)px.Data, (const uint32_t*)px.Data + px.Num);
        FreeUE(px.Data);
        return true;
    }

    // Photographie de la fenetre Windows du jeu (toute la fenetre), puis recadrage eventuel sur le viewport.
    static bool CaptureWindow(const Api& a, void* gvc, void* vp, const VpInfo& vi, bool wantCrop, Image& img, std::string& why, std::string& note)
    {
        if (!a.okWindow) { why = "exports not resolved"; return false; }
        const bool geo = GeoOk(vi);
        HWND h = nullptr; const char* how = "";
        if (vi.isScene && a.SvFindWindow && a.SWindowGetNativeWindow && a.GetHWnd) {
            h = HwndFromSEH(&a, a.SvFindWindow, (char*)vp + kVpToSceneViewport); how = "FSceneViewport::FindWindow";
        }
        if ((!h || !IsWindow(h)) && a.GvcGetWindow && a.SWindowGetNativeWindow && a.GetHWnd) {
            h = HwndFromSEH(&a, a.GvcGetWindow, gvc); how = "UGameViewportClient::GetWindow";
        }
        if ((!h || !IsWindow(h)) && geo) {
            FindByPoint f{ { (LONG)std::lround(vi.geoAbsX + vi.sizeX * 0.5f), (LONG)std::lround(vi.geoAbsY + vi.sizeY * 0.5f) }, nullptr };
            EnumWindows(EnumByPointProc, (LPARAM)&f);
            h = f.found; how = "window under the viewport centre";
        }
        if (!h || !IsWindow(h)) { why = "game window handle not found"; return false; }
        if (IsIconic(h)) { why = "the game window is minimized"; return false; }
        RECT wr{}; if (!GetWindowRect(h, &wr)) { why = "GetWindowRect failed"; return false; }
        const int W = wr.right - wr.left, H = wr.bottom - wr.top;
        if (W < 16 || H < 16 || W > 16384 || H > 16384) { why = "unexpected window size " + std::to_string(W) + "x" + std::to_string(H); return false; }

        HDC sdc = GetDC(nullptr);
        HDC mdc = sdc ? a.CreateCompatibleDC(sdc) : nullptr;
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = mdc ? a.CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        bool ok = false;
        if (bmp && bits) {
            HGDIOBJ old = a.SelectObject(mdc, bmp);
            ok = PrintWindow(h, mdc, 0x2 /*PW_RENDERFULLCONTENT*/) != 0;
            if (a.GdiFlush) a.GdiFlush();
            if (ok) { img.w = W; img.h = H; img.px.assign((const uint32_t*)bits, (const uint32_t*)bits + (size_t)W * H); }
            a.SelectObject(mdc, old);
        }
        if (bmp) a.DeleteObject(bmp);
        if (mdc) a.DeleteDC(mdc);
        if (sdc) ReleaseDC(nullptr, sdc);
        if (!ok) { why = "PrintWindow failed"; return false; }

        char b[240]; sprintf_s(b, "window %dx%d at (%ld,%ld) found by %s", W, H, wr.left, wr.top, how); note = b;
        if (!wantCrop) { note += ", crop off"; return true; }
        if (!geo) {
            sprintf_s(b, ", no crop (cached geometry %.1fx%.1f scale %.2f at (%.1f,%.1f) does not match viewport %dx%d)",
                      vi.geoSizeX, vi.geoSizeY, vi.geoScale, vi.geoAbsX, vi.geoAbsY, vi.sizeX, vi.sizeY);
            note += b; return true;
        }
        const int cw = vi.sizeX, ch = vi.sizeY;
        const int cx = (int)std::lround(vi.geoAbsX) - wr.left, cy = (int)std::lround(vi.geoAbsY) - wr.top;
        if (cx < 0 || cy < 0 || cx + cw > W || cy + ch > H) {
            sprintf_s(b, ", no crop (viewport rect %d,%d %dx%d outside the window)", cx, cy, cw, ch); note += b; return true;
        }
        std::vector<uint32_t> out((size_t)cw * ch);
        for (int y = 0; y < ch; ++y) memcpy(&out[(size_t)y * cw], &img.px[(size_t)(y + cy) * W + cx], (size_t)cw * 4);
        img.px.swap(out); img.w = cw; img.h = ch;
        sprintf_s(b, ", cropped to the game viewport %d,%d %dx%d", cx, cy, cw, ch); note += b;
        return true;
    }

    static bool MakeParentDirs(const std::wstring& file)
    {
        for (size_t i = 3; i < file.size(); ++i) {
            if (file[i] != L'\\') continue;
            const std::wstring dir = file.substr(0, i);
            if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
        }
        return true;
    }
    static bool WriteAll(const std::wstring& file, const void* data, size_t n)
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, file.c_str(), L"wb") != 0 || !f) return false;
        const bool ok = fwrite(data, 1, n, f) == n;
        fclose(f);
        return ok;
    }
    // PNG par le moteur (compresse). ⚠️ CompressImageArray echange R et B dans la source : on lui donne une COPIE, et cette
    // copie est un vrai tampon FMemory tenu par le TArray (si le moteur le vide ou le realloue, on libere ce qu'il en reste).
    static bool WritePngEngine(const Api& a, const std::wstring& file, const Image& img, size_t& bytes)
    {
        if (!a.CompressImageArray || Alloc().useCrt || img.px.empty()) return false;
        const size_t n = img.px.size();
        TArrayRaw src{ Alloc().Malloc(n * 4, 0), (int32_t)n, (int32_t)n }, dst{ nullptr, 0, 0 };
        if (!src.Data) return false;
        memcpy(src.Data, img.px.data(), n * 4);
        if (!CompressSEH(a.CompressImageArray, img.w, img.h, &src, &dst)) return false;      // tampons dans un etat inconnu : fuite volontaire
        bool ok = dst.Data && dst.Num > 8 && memcmp(dst.Data, "\x89PNG", 4) == 0;
        if (ok) { bytes = (size_t)dst.Num; ok = WriteAll(file, dst.Data, (size_t)dst.Num); }
        FreeUE(dst.Data); FreeUE(src.Data);
        return ok;
    }

    static std::string Num(double v, const char* fmt = "%.1f") { char b[48]; sprintf_s(b, fmt, v); return b; }
    static bool EndsWithI(const std::string& s, const char* suffix)
    {
        const size_t n = strlen(suffix);
        return s.size() >= n && _stricmp(s.c_str() + s.size() - n, suffix) == 0;
    }
}

static bool ShotCommand(Command* c)
{
    if (c->cmd != "screenshot") return false;
    Api().Init();
    if (!Api().ok || !EditorReady()) { c->reply = ErrReply(c, "editor not ready"); return true; }
    shot::Api& a = shot::Get();
    if (!a.okWorld) { c->reply = ErrReply(c, "exports not resolved (UWorld::GetGameViewport)"); return true; }

    const JsonValue* ov = ArgStr(c->args, "out");
    if (!ov) { c->reply = ErrReply(c, "missing out (absolute path ending in .png or .bmp)"); return true; }
    std::string outPath = ov->str;
    for (char& ch : outPath) if (ch == '/') ch = '\\';
    const bool isPng = shot::EndsWithI(outPath, ".png"), isBmp = shot::EndsWithI(outPath, ".bmp");
    if (outPath.size() < 8 || outPath[1] != ':' || outPath[2] != '\\' || (!isPng && !isBmp)) {
        c->reply = ErrReply(c, "out must be an absolute path (X:\\...) ending in .png or .bmp: " + ov->str); return true;
    }
    const JsonValue* mv = ArgStr(c->args, "method");
    const std::string method = mv ? mv->str : "auto";
    if (method != "auto" && method != "viewport" && method != "window") { c->reply = ErrReply(c, "method must be auto, viewport or window"); return true; }
    const int  maxWidth = ArgInt(c->args, "max_width", 1280);
    const bool wantCrop = ArgBool(c->args, "crop", true);
    const JsonValue* wv = ArgStr(c->args, "world");

    // Monde(s) PIE qui ont un viewport de jeu : objets UWorld dont le chemin contient "UEDPIE_" (ou le monde demande).
    struct Target { void* world; void* gvc; void* vp; std::string path; };
    std::vector<Target> targets;
    auto consider = [&](void* world) {
        void* gvc = nullptr; void* vp = nullptr;
        if (!shot::WorldPtrSEH(a.GetGameViewport, world, &gvc) || !gvc) return;
        if (!shot::WorldPtrSEH(a.GetGameViewportSceneViewport, world, &vp) || !vp) return;
        targets.push_back(Target{ world, gvc, vp, PathNameOf(world) });
    };
    void* worldClass = Api().StaticFindObject(nullptr, ANY_PACKAGE, L"/Script/Engine.World", false);
    if (!worldClass) { c->reply = ErrReply(c, "class /Script/Engine.World not found"); return true; }
    if (wv) {
        void* w = ResolveObject(wv->str, false);
        if (!w || Api().GetClass(w) != worldClass) { c->reply = ErrReply(c, "world not found (or not a UWorld): " + wv->str); return true; }
        consider(w);
        if (targets.empty()) { c->reply = ErrReply(c, "this world has no game viewport (server world or editor world?): " + wv->str); return true; }
    } else {
        unlock::FChunkedArrayRaw* arr = unlock::ObjArray();
        if (!arr || !arr->Objects || arr->NumElements <= 0) { c->reply = ErrReply(c, "GUObjectArray not resolved"); return true; }
        for (int i = 0; i < arr->NumElements; ++i) {
            void* o = unlock::ObjAt(arr, i);
            if (!o || unlock::At<void*>(o, unlock::kObjClass) != worldClass) continue;
            if (PathNameOf(o).find("UEDPIE_") == std::string::npos) continue;
            consider(o);
        }
        if (targets.empty()) { c->reply = ErrReply(c, "no Play In Editor game viewport found (start a PIE first)"); return true; }
    }
    const Target& t = targets[0];

    shot::VpInfo vi{};
    if (!shot::ReadVpInfoSEH(t.vp, &a, &vi)) { c->reply = ErrReply(c, "exception while reading the game viewport"); return true; }
    FileLog("screenshot: world=%s vp=%p vt0=%p vt-8=%p sceneViewport=%d separateRT=%d texture=%p size=%dx%d geometry=%.1fx%.1f*%.2f@(%.1f,%.1f) method=%s",
            t.path.c_str(), t.vp, vi.vt0, vi.vtFrame, vi.isScene ? 1 : 0, (int)vi.separate, vi.texture, vi.sizeX, vi.sizeY,
            vi.geoSizeX, vi.geoSizeY, vi.geoScale, vi.geoAbsX, vi.geoAbsY, method.c_str());

    const DWORD t0 = GetTickCount();
    shot::Image best; std::string used, tried, windowNote; double bestLuma = -1.0;
    auto attempt = [&](const char* name) {
        shot::Image img; std::string why, note;
        const bool ok = (name[0] == 'v') ? shot::CaptureViewport(a, t.vp, vi, img, why)
                                         : shot::CaptureWindow(a, t.gvc, t.vp, vi, wantCrop, img, why, note);
        if (!tried.empty()) tried += " ; ";
        if (!ok) { tried += std::string(name) + ": " + why; return; }
        const double luma = shotimg::FinishAndMeasure(img);              // mesure sur l'image pleine taille (alpha force a 255)
        tried += std::string(name) + ": ok " + std::to_string(img.w) + "x" + std::to_string(img.h) + " luma " + shot::Num(luma)
               + (note.empty() ? "" : " (" + note + ")");
        const bool better = used.empty() || (bestLuma < 4.0 && luma >= 4.0);
        if (better) { best.px.swap(img.px); best.w = img.w; best.h = img.h; used = name; bestLuma = luma; windowNote = note; }
    };
    if (method != "window") attempt("viewport");
    if (method == "window" || (method == "auto" && (used.empty() || bestLuma < 4.0))) attempt("window");
    if (used.empty()) {
        FileLog("screenshot: FAILED (%s)", tried.c_str());
        c->reply = MakeReply(c->idJson, false, "\"error\":" + JsonStr("capture failed: " + tried) + ",\"result\":{\"world\":" + JsonStr(t.path)
            + ",\"scene_viewport\":" + (vi.isScene ? "true" : "false") + ",\"separate_rt\":" + (vi.separate ? "true" : "false") + "}");
        return true;
    }

    const int srcW = best.w, srcH = best.h;
    shotimg::Downscale(best, maxWidth);
    const double luma = shotimg::FinishAndMeasure(best);

    const std::wstring wfile = Utf8ToWide(outPath);
    if (!shot::MakeParentDirs(wfile)) { c->reply = ErrReply(c, "cannot create the folder of " + outPath); return true; }
    size_t bytes = 0; std::string format = isPng ? "png" : "bmp", encoder;
    bool written = false;
    if (isPng) {
        written = shot::WritePngEngine(a, wfile, best, bytes); encoder = "engine";
        if (!written) {                                                  // repli : PNG non compresse ecrit par la DLL
            std::vector<uint8_t> buf; shotimg::EncodePngStored(best, buf);
            bytes = buf.size(); written = shot::WriteAll(wfile, buf.data(), buf.size()); encoder = "dll (uncompressed)";
        }
    } else {
        std::vector<uint8_t> buf; shotimg::EncodeBmp(best, buf);
        bytes = buf.size(); written = shot::WriteAll(wfile, buf.data(), buf.size()); encoder = "dll";
    }
    if (!written) { c->reply = ErrReply(c, "cannot write " + outPath); return true; }
    const DWORD dt = GetTickCount() - t0;
    FileLog("screenshot: %s -> %s (%dx%d from %dx%d, %s by %s, %zu o, luma %.1f, %lu ms) [%s]", used.c_str(), outPath.c_str(),
            best.w, best.h, srcW, srcH, format.c_str(), encoder.c_str(), bytes, luma, dt, tried.c_str());
    c->reply = MakeReply(c->idJson, true, "\"result\":{\"file\":" + JsonStr(outPath) + ",\"format\":\"" + format + "\",\"encoder\":" + JsonStr(encoder)
        + ",\"bytes\":" + std::to_string(bytes)
        + ",\"width\":" + std::to_string(best.w) + ",\"height\":" + std::to_string(best.h)
        + ",\"src_width\":" + std::to_string(srcW) + ",\"src_height\":" + std::to_string(srcH)
        + ",\"method\":\"" + used + "\",\"mean_luma\":" + shot::Num(luma) + ",\"black\":" + (luma < 4.0 ? "true" : "false")
        + ",\"world\":" + JsonStr(t.path) + ",\"pie_viewports\":" + std::to_string(targets.size())
        + ",\"scene_viewport\":" + (vi.isScene ? "true" : "false") + ",\"separate_rt\":" + (vi.separate ? "true" : "false")
        + ",\"viewport_size\":\"" + std::to_string(vi.sizeX) + "x" + std::to_string(vi.sizeY) + "\""
        + ",\"tried\":" + JsonStr(tried) + (windowNote.empty() ? "" : ",\"window\":" + JsonStr(windowNote))
        + ",\"ms\":" + std::to_string(dt) + "}");
    return true;
}
