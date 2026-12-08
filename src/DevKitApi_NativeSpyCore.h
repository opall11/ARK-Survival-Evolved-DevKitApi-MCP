// DevKitApi_NativeSpyCore.h — coeur de l'« espion du moteur » (2026-11-22) : pose / retire des hooks sur des fonctions C++
// et note chaque appel (registres d'arguments, 4 arguments de pile, fil, heure, appelants). Ne depend PAS du moteur : le meme
// fichier est compile dans la DLL (DevKitApi_NativeSpy.h) et dans le banc d'essai hors DevKit (tools\nspy_bench\bench.cpp).
//
// Pieces : DevKitApi_NativeStubs.asm (1024 relais de 10 o + nspy_common) et Detours 4.0.1 (third_party\, la bibliotheque
// qu'AseApi utilise sur le serveur) pour deplacer le debut de la fonction visee dans un « tremplin ».
//
// SECURITE DE POSE / RETRAIT (Transact) — tout se fait sur le fil appelant, les AUTRES fils du processus sont suspendus :
//  1. on ouvre un handle sur chaque autre fil AVANT de suspendre quoi que ce soit (les allocations sont faites ici) ;
//  2. HeapLock(tas du processus) : aucun fil ne peut donc etre suspendu en tenant le verrou du tas dont Detours a besoin
//     (new/delete du CRT statique = tas du processus) -> pas d'interblocage ;
//  3. DetourUpdateThread sur chaque fil (suspension), puis GetThreadContext sur chacun (rend la suspension effective) ;
//  4. AU RETRAIT : un fil arrete dans la fenetre nspy_win_begin..nspy_win_end (adresse du tremplin deja lue, pas encore
//     utilisee) est relance un instant jusqu'a en sortir, car Detours EFFACE le tremplin au retrait ;
//  5. DetourAttach / DetourDetach, puis Commit (Detours deplace lui-meme les fils arretes dans les octets remplaces).
// Une fonction trop courte pour recevoir le saut est ignoree (DetourSetIgnoreTooSmall) et signalee, sans faire echouer le lot.
// Les numeros de relais tournent d'une session a l'autre : un fil en retard ne peut pas sauter vers la fonction d'une AUTRE session.
//
// CHEMIN CHAUD (NSpyEnter, sur le fil qui appelle la fonction) : un compteur atomique, puis — tant que la fonction n'a pas
// depasse `hot` appels — un verrou SRW tres court (1er/dernier appel, table des 16 premiers `this`, evenement detaille tant
// que la fonction n'en a pas ecrit `detail`). Aucune fonction du moteur ou du jeu n'est appelee : pas de reentrance possible
// tant qu'on n'espionne que le module du jeu. GetLastError est preserve.
#pragma once
#include <windows.h>
#include <tlhelp32.h>
#include <emmintrin.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <vector>
#include "detours.h"

namespace nspy {
    constexpr int    kMaxHooks = 1024;
    constexpr int    kStubSize = 10;
    constexpr int    kThisMax  = 16;
    constexpr int    kFrames   = 10;
    constexpr size_t kRingSize = 16384;

    // Image exacte de la zone sauvee par nspy_common a [rsp+20h].
    struct Regs { uint64_t rax, rcx, rdx, r8, r9, r10, r11, pad; __m128i xmm[6]; };
    static_assert(sizeof(Regs) == 0xA0, "Regs = 0xA0");
    static_assert(offsetof(Regs, xmm) == 0x40, "xmm +0x40");

    // Identite d'un objet du moteur notee au 1er appel (noms bruts = FName 12 o). Remplie par la couche DLL ; vide au banc.
    struct Identity { int32_t valid; int32_t objIndex; void* cls; int32_t objName[3], clsName[3], pkgName[3]; };
    typedef bool (*IdentifyFn)(void* ptr, Identity* out);       // doit etre sure sur n'importe quel fil

    struct ThisRec { void* ptr; uint64_t count; Identity id; };
    struct Hook {
        void*    target;            // adresse reelle de la fonction
        uint32_t rva;
        uint8_t  attached, seen;    // seen = au moins un appel note sous verrou (first valide)
        uint8_t  saved[16];         // 16 premiers octets avant la pose (controle au retrait)
        volatile LONG64 calls;
        double   first, last;
        uint32_t events;            // evenements detailles deja ecrits (plafond `detail`)
        int32_t  nThis;
        uint64_t otherThis;         // appels dont le `this` n'a pas eu de place dans la table
        ThisRec  self[kThisMax];
    };
    struct Event {
        double t; uint32_t slot, tid;
        uint64_t a[4];              // rcx rdx r8 r9
        uint64_t s[4];              // arguments 5 a 8 (pile)
        uint64_t x[4];              // 64 bits bas de xmm0..xmm3 (float = 32 bits bas, double = 64)
        void* ret; uint32_t nframes; void* frames[kFrames];
    };

    struct State {                  // POD : aucune initialisation dynamique (rien ne tourne dans DllMain)
        SRWLOCK lock;
        volatile LONG recording;
        volatile LONG inflight;
        int base, count;            // relais [base, base+count) pour la session en cours
        uint32_t detail; uint64_t hot; int wantStack;
        LARGE_INTEGER t0, freq;
        IdentifyFn identify;
        Event* ring; size_t ringNext; uint64_t ringTotal;
        double stoppedAt;
        Hook hooks[kMaxHooks];
    };
    static State g_s;
    static inline State& S() { return g_s; }
}

extern "C" {
    void* g_nspy_tramp[nspy::kMaxHooks];        // tremplin de chaque relais (lu par nspy_common)
    void  nspy_stubs();                         // asm : 1er relais (relais n = nspy_stubs + 10*n)
    void  nspy_common();
    void  nspy_win_begin();
    void  nspy_win_end();
    void  NSpyEnter(uint64_t idx, const nspy::Regs* r, void** retSlot);
}

namespace nspy {
    static inline double Now(const State& s)
    {
        LARGE_INTEGER c; QueryPerformanceCounter(&c);
        return s.freq.QuadPart ? double(c.QuadPart - s.t0.QuadPart) / double(s.freq.QuadPart) : 0.0;
    }
    static inline void* StubAddr(int slot) { return (char*)(void*)&nspy_stubs + slot * kStubSize; }

    // Les relais assembles ont bien la forme attendue (taille fixe, bon numero, saut vers nspy_common).
    static bool StubsOk()
    {
        const uint8_t* base = (const uint8_t*)(void*)&nspy_stubs;
        const int probe[4] = { 0, 1, 513, kMaxHooks - 1 };
        for (int n : probe) {
            const uint8_t* q = base + n * kStubSize;
            int32_t idx, rel; memcpy(&idx, q + 1, 4); memcpy(&rel, q + 6, 4);
            if (q[0] != 0x68 || idx != n || q[5] != 0xE9 || q + kStubSize + rel != (const uint8_t*)(void*)&nspy_common) return false;
        }
        return true;
    }
}

// Appelee par nspy_common a l'entree de chaque fonction espionnee. Aucun objet C++ a destructeur, aucun appel au moteur.
extern "C" void NSpyEnter(uint64_t idx, const nspy::Regs* r, void** retSlot)
{
    using namespace nspy;
    State& s = S();
    if (idx >= (uint64_t)kMaxHooks) return;
    Hook& h = s.hooks[idx];
    const uint64_t n = (uint64_t)InterlockedIncrement64(&h.calls);
    if (!s.recording || n > s.hot) return;
    const DWORD lastError = GetLastError();
    InterlockedIncrement(&s.inflight);
    const double t = Now(s);
    void* frames[kFrames]; uint32_t nf = 0;
    if (s.wantStack && h.events < s.detail)          // lecture sans verrou : au pire une pile capturee pour rien
        nf = RtlCaptureStackBackTrace(2, kFrames, frames, nullptr);   // saute NSpyEnter et nspy_common -> 1er = l'appelant
    void* const self = (void*)r->rcx;
    bool needId = false;
    AcquireSRWLockExclusive(&s.lock);
    if (!h.seen) { h.seen = 1; h.first = t; }
    h.last = t;
    int k = 0;
    for (; k < h.nThis; ++k) if (h.self[k].ptr == self) break;
    if (k < h.nThis) ++h.self[k].count;
    else if (h.nThis < kThisMax) { h.self[k].ptr = self; h.self[k].count = 1; h.self[k].id.valid = 0; ++h.nThis; needId = s.identify != nullptr; }
    else ++h.otherThis;
    if (h.events < s.detail && s.ring) {
        Event& e = s.ring[s.ringNext];
        e.t = t; e.slot = (uint32_t)idx; e.tid = GetCurrentThreadId();
        e.a[0] = r->rcx; e.a[1] = r->rdx; e.a[2] = r->r8; e.a[3] = r->r9;
        for (int i = 0; i < 4; ++i) { e.s[i] = (uint64_t)retSlot[5 + i]; e.x[i] = (uint64_t)_mm_cvtsi128_si64(r->xmm[i]); }
        e.ret = retSlot[0]; e.nframes = nf;
        for (uint32_t i = 0; i < nf; ++i) e.frames[i] = frames[i];
        s.ringNext = (s.ringNext + 1) % kRingSize; ++s.ringTotal; ++h.events;
    }
    ReleaseSRWLockExclusive(&s.lock);
    if (needId) {
        Identity id; id.valid = 0;
        if (s.identify(self, &id) && id.valid) {
            AcquireSRWLockExclusive(&s.lock);
            for (int i = 0; i < h.nThis; ++i) if (h.self[i].ptr == self) { h.self[i].id = id; break; }
            ReleaseSRWLockExclusive(&s.lock);
        }
    }
    InterlockedDecrement(&s.inflight);
    SetLastError(lastError);
}

namespace nspy {
    struct TxResult { LONG error = NO_ERROR; int threads = 0; bool busy = false; };

    struct Zone { DWORD64 lo, hi; };
    struct Stats { volatile LONG dances, softLeft, busy; DWORD64 softRip[8], softLo[8]; DWORD softTid[8]; };   // fils relances pour sortir d'une zone / laisses a Detours / retraits reportes
    static Stats g_stats;
    // Essais pour faire sortir un fil d'une zone (40 attentes actives de ~20 us puis 1 ms par essai). Pendant ce temps les
    // autres fils du processus sont en pause : on borne donc l'attente (pose : ~80 ms par fil, retrait : ~1 s).
    static int g_attachTries = 120, g_detachTries = 1000;

    // Rend la suspension de chaque fil effective (GetThreadContext), et relance un instant tout fil arrete DANS une zone
    // interdite jusqu'a ce qu'il en sorte. hard = true : echec si un fil n'en sort pas (toujours le cas en service) ;
    // false : on continue quand meme (ne sert qu'aux experiences du banc d'essai).
    static bool Settle(const std::vector<HANDLE>& th, const std::vector<Zone>& zones, int maxTries, bool hard)
    {
        for (HANDLE h : th) {
            for (int tries = 0; ; ++tries) {
                CONTEXT ctx; ctx.ContextFlags = CONTEXT_CONTROL;
                if (!GetThreadContext(h, &ctx)) break;                       // fil termine entre-temps
                bool inside = false;
                for (const Zone& z : zones) if (ctx.Rip >= z.lo && ctx.Rip < z.hi) { inside = true; break; }
                if (!inside) break;
                if (tries >= maxTries) {
                    if (hard) { InterlockedIncrement(&g_stats.busy); return false; }
                    const LONG q = InterlockedIncrement(&g_stats.softLeft) - 1;          // banc d'essai seulement : ou est reste le fil
                    if (q < 8) {
                        g_stats.softRip[q] = ctx.Rip; g_stats.softTid[q] = GetThreadId(h);
                        for (const Zone& z : zones) if (ctx.Rip >= z.lo && ctx.Rip < z.hi) { g_stats.softLo[q] = z.lo; break; }
                    }
                    break;
                }
                InterlockedIncrement(&g_stats.dances);
                // Le fil doit VRAIMENT executer quelques instructions : relance aussitot re-suspendu, il peut ne pas avancer du
                // tout (mesure au banc : 77 fils jamais sortis en 200 essais avec un simple SwitchToThread). On attend donc
                // qu'il tourne sur un autre coeur : ~20 microsecondes d'attente active, puis 1 ms si ca ne suffit pas.
                ResumeThread(h);
                if (tries < 40) { for (int spin = 0; spin < 4000; ++spin) YieldProcessor(); } else Sleep(1);
                SuspendThread(h);
            }
        }
        return true;
    }

    // Pose (attach) ou retire les hooks des relais `slots`. errs[i] = resultat par relais (ERROR_INVALID_BLOCK = trop courte).
    //
    // Zones interdites aux autres fils au moment du changement (preuve : banc d'essai, plantage immediat sans elles) :
    //  - RETRAIT : Detours EFFACE le tremplin (memset) et, en 4.0.1, ne deplace un fil arrete dedans que s'il est dans ses 8
    //    premiers octets. Or le tremplin sert a l'aller (cible -> jmp -> tremplin.rbCodeIn -> jmp [relais]) ET au retour
    //    (relais -> debut copie de la fonction -> jmp suite). Aucun fil ne doit donc etre dans une region de tremplins
    //    (blocs de 64 Ko alignes) ni dans la fenetre nspy_win_begin..nspy_win_end (adresse du tremplin deja lue).
    //  - POSE : aucun fil dans les 24 premiers octets d'une fonction visee. Detours saurait deplacer un tel fil dans le
    //    tremplin, mais on ne s'appuie PAS dessus : au banc, les seules versions qui ont donne un resultat faux (2 en 1500
    //    cycles) etaient celles ou des fils restaient dans ces octets au moment de la pose ; depuis que plus aucun n'y reste,
    //    0 faux en 6000 cycles. Si un fil n'en sort pas, la pose est annulee (« busy ») et reessayee.
    static TxResult Transact(bool attach, const int* slots, int n, LONG* errs)
    {
        TxResult r;
        std::vector<HANDLE> th; th.reserve(1024);
        std::vector<Zone> zones; zones.reserve((size_t)n + 1);
        if (attach) {
            for (int i = 0; i < n; ++i) { const DWORD64 t = (DWORD64)S().hooks[slots[i]].target; zones.push_back(Zone{ t, t + 24 }); }
        } else {
            zones.push_back(Zone{ (DWORD64)(void*)&nspy_win_begin, (DWORD64)(void*)&nspy_win_end });
            for (int i = 0; i < n; ++i) {
                const DWORD64 region = (DWORD64)g_nspy_tramp[slots[i]] & ~(DWORD64)0xFFFF;
                bool known = false;
                for (const Zone& z : zones) if (z.lo == region) { known = true; break; }
                if (!known) zones.push_back(Zone{ region, region + 0x10000 });
            }
        }
        const DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te; te.dwSize = sizeof(te);
            if (Thread32First(snap, &te)) do {
                if (te.th32OwnerProcessID == pid && te.th32ThreadID != me) {
                    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
                    if (h) th.push_back(h);
                }
            } while (Thread32Next(snap, &te));
            CloseHandle(snap);
        }
        r.threads = (int)th.size();
        DetourSetIgnoreTooSmall(TRUE);
        HANDLE heap = GetProcessHeap();
        const BOOL locked = HeapLock(heap);
        r.error = DetourTransactionBegin();
        if (r.error == NO_ERROR) {
            for (HANDLE h : th) DetourUpdateThread(h);
            if (!Settle(th, zones, attach ? g_attachTries : g_detachTries, true)) { DetourTransactionAbort(); r.busy = true; r.error = ERROR_BUSY; }
            else {
                for (int i = 0; i < n; ++i) {
                    const int slot = slots[i];
                    errs[i] = attach ? DetourAttach(&g_nspy_tramp[slot], StubAddr(slot)) : DetourDetach(&g_nspy_tramp[slot], StubAddr(slot));
                }
                r.error = DetourTransactionCommit();
            }
        }
        if (locked) HeapUnlock(heap);
        for (HANDLE h : th) CloseHandle(h);
        return r;
    }

    struct StartOpts { uint32_t detail = 200; uint64_t hot = 500000; bool stack = false; };
    struct StartResult { int attached = 0, tooSmall = 0, failed = 0; int threads = 0; LONG error = NO_ERROR; };

    // Lecture protegee des 16 premiers octets (une adresse fausse ne doit pas planter l'appelant).
    static bool PeekBytes(const void* p, uint8_t* out, size_t n)
    {
        __try { memcpy(out, p, n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Pose les hooks sur targets[0..n). why[i] : 0 = pose, 1 = trop courte, 2 = erreur. Une seule session a la fois (Stop d'abord).
    static StartResult Start(void* const* targets, const uint32_t* rvas, int n, const StartOpts& o, std::vector<int>& why)
    {
        StartResult res; State& s = S();
        why.assign((size_t)(n > 0 ? n : 0), 2);
        if (n <= 0 || n > kMaxHooks || !StubsOk()) { res.error = ERROR_INVALID_PARAMETER; return res; }
        if (!s.ring) s.ring = (Event*)VirtualAlloc(nullptr, kRingSize * sizeof(Event), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!s.ring) { res.error = ERROR_NOT_ENOUGH_MEMORY; return res; }
        int base = s.base + s.count;                                 // les relais tournent d'une session a l'autre
        if (base + n > kMaxHooks) base = 0;
        AcquireSRWLockExclusive(&s.lock);
        s.recording = 0;
        for (int i = 0; i < n; ++i) {
            Hook& h = s.hooks[base + i];
            memset(&h, 0, sizeof(h));
            h.target = targets[i]; h.rva = rvas ? rvas[i] : 0;
            g_nspy_tramp[base + i] = targets[i];
        }
        s.base = base; s.count = n;
        s.ringNext = 0; s.ringTotal = 0;
        s.detail = o.detail; s.hot = o.hot; s.wantStack = o.stack ? 1 : 0;
        QueryPerformanceFrequency(&s.freq); QueryPerformanceCounter(&s.t0);
        s.stoppedAt = -1.0;
        ReleaseSRWLockExclusive(&s.lock);

        std::vector<int> slots; std::vector<int> owner; std::vector<LONG> errs;
        for (int i = 0; i < n; ++i) {
            if (!PeekBytes(targets[i], s.hooks[base + i].saved, 16)) { why[(size_t)i] = 2; ++res.failed; continue; }
            slots.push_back(base + i); owner.push_back(i);
        }
        // Une fonction qui fait echouer le lot entier (autre erreur que « trop courte ») est retiree, puis on reessaie.
        // « busy » (un fil ne sort pas du debut d'une fonction visee) : rien n'a ete pose, on reessaie un peu plus tard.
        int busyTries = 0;
        for (int pass = 0; pass < 4 && !slots.empty(); ) {
            errs.assign(slots.size(), NO_ERROR);
            InterlockedExchange(&s.recording, 1);                    // les compteurs doivent etre prets avant le 1er appel
            const TxResult tx = Transact(true, slots.data(), (int)slots.size(), errs.data());
            res.threads = tx.threads; res.error = tx.error;
            if (tx.busy) { if (++busyTries >= 6) break; Sleep(5); continue; }       // un fil qui boucle la n'en sortira pas : on renonce vite
            ++pass;
            if (tx.error == NO_ERROR) {
                for (size_t k = 0; k < slots.size(); ++k) {
                    Hook& h = s.hooks[slots[k]];
                    if (errs[k] == NO_ERROR) { h.attached = 1; why[(size_t)owner[k]] = 0; ++res.attached; }
                    else { g_nspy_tramp[slots[k]] = h.target; why[(size_t)owner[k]] = 1; ++res.tooSmall; }
                }
                return res;
            }
            // Echec : Detours a tout annule. On ecarte les fautives et on recommence.
            std::vector<int> s2, o2; bool removed = false;
            for (size_t k = 0; k < slots.size(); ++k) {
                g_nspy_tramp[slots[k]] = s.hooks[slots[k]].target;
                if (errs[k] != NO_ERROR && errs[k] != ERROR_INVALID_BLOCK) { why[(size_t)owner[k]] = 2; ++res.failed; removed = true; }
                else { s2.push_back(slots[k]); o2.push_back(owner[k]); }
            }
            if (!removed) break;                                     // echec global (fils occupes, memoire...) : on s'arrete
            slots.swap(s2); owner.swap(o2);
        }
        InterlockedExchange(&s.recording, 0);
        return res;
    }

    struct StopResult { int detached = 0, bytesOk = 0, bytesBad = 0; LONG error = NO_ERROR; bool busy = false; };

    // Retire tous les hooks de la session. Les donnees restent lisibles jusqu'au prochain Start.
    static StopResult Stop()
    {
        StopResult res; State& s = S();
        std::vector<int> slots;
        for (int i = 0; i < s.count; ++i) if (s.hooks[s.base + i].attached) slots.push_back(s.base + i);
        if (s.recording) { AcquireSRWLockExclusive(&s.lock); s.stoppedAt = Now(s); ReleaseSRWLockExclusive(&s.lock); }
        InterlockedExchange(&s.recording, 0);
        if (slots.empty()) return res;
        std::vector<LONG> errs(slots.size(), NO_ERROR);
        TxResult tx;
        for (int attempt = 0; attempt < 20; ++attempt) {
            tx = Transact(false, slots.data(), (int)slots.size(), errs.data());
            if (!tx.busy) break;
            Sleep(5);
        }
        res.error = tx.error; res.busy = tx.busy;
        if (tx.error != NO_ERROR) return res;                        // rien n'a ete retire : les hooks restent en place
        for (size_t k = 0; k < slots.size(); ++k) {
            Hook& h = s.hooks[slots[k]];
            h.attached = 0; ++res.detached;
            uint8_t now[16];
            if (PeekBytes(h.target, now, 16) && memcmp(now, h.saved, 16) == 0) ++res.bytesOk; else ++res.bytesBad;
        }
        for (int i = 0; i < 200 && s.inflight > 0; ++i) Sleep(1);    // laisse finir un appel encore dans NSpyEnter
        return res;
    }

    struct HookSnap { Hook h; };
    // Copie sous verrou de l'etat de la session (fonctions + evenements du plus ancien au plus recent).
    static void Snapshot(std::vector<Hook>& hooks, std::vector<Event>& events, uint64_t& ringTotal, bool reset)
    {
        State& s = S();
        hooks.clear(); events.clear();
        hooks.reserve((size_t)kMaxHooks); events.reserve(kRingSize);      // aucune allocation sous le verrou
        AcquireSRWLockExclusive(&s.lock);
        for (int i = 0; i < s.count; ++i) hooks.push_back(s.hooks[s.base + i]);
        ringTotal = s.ringTotal;
        if (s.ring) {
            const size_t n = (size_t)(ringTotal < kRingSize ? ringTotal : kRingSize);
            for (size_t k = 0; k < n; ++k) events.push_back(s.ring[(s.ringNext + kRingSize - n + k) % kRingSize]);
        }
        if (reset) {
            for (int i = 0; i < s.count; ++i) {
                Hook& h = s.hooks[s.base + i];
                InterlockedExchange64(&h.calls, 0);
                h.seen = 0; h.first = h.last = 0; h.events = 0; h.nThis = 0; h.otherThis = 0;
            }
            s.ringNext = 0; s.ringTotal = 0;
        }
        ReleaseSRWLockExclusive(&s.lock);
    }
}
