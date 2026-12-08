// DevKitApi_NativeSpyCore.h - core of the "engine spy" (2026-11-22): installs / removes hooks on C++ functions
// and records each call (argument registers, 4 stack arguments, thread, time, callers). Does NOT depend on the engine: the same
// file is compiled into the DLL (DevKitApi_NativeSpy.h) and into the test bench outside the DevKit (tools\nspy_bench\bench.cpp).
//
// Parts: DevKitApi_NativeStubs.asm (1024 relays of 10 bytes + nspy_common) and Detours 4.0.1 (third_party\, the library
// AseApi uses on the server) to move the start of the targeted function into a "trampoline".
//
// INSTALL / REMOVAL SAFETY (Transact) - everything happens on the calling thread, the OTHER threads of the process are suspended:
//  1. a handle is opened on every other thread BEFORE suspending anything (allocations are done here);
//  2. HeapLock(process heap): so no thread can be suspended while holding the heap lock that Detours needs
//     (new/delete of the static CRT = process heap) -> no deadlock;
//  3. DetourUpdateThread on each thread (suspension), then GetThreadContext on each (makes the suspension effective);
//  4. ON REMOVAL: a thread stopped in the window nspy_win_begin..nspy_win_end (trampoline address already read, not yet
//     used) is resumed briefly until it leaves it, because Detours ERASES the trampoline on removal;
//  5. DetourAttach / DetourDetach, then Commit (Detours itself moves stopped threads out of the replaced bytes).
// A function too short to receive the jump is ignored (DetourSetIgnoreTooSmall) and reported, without failing the batch.
// Relay numbers rotate from one session to the next: a late thread cannot jump to the function of ANOTHER session.
//
// HOT PATH (NSpyEnter, on the thread calling the function): an atomic counter, then - as long as the function has not
// exceeded `hot` calls - a very short SRW lock (1st/last call, table of the first 16 `this`, detailed event as long
// as the function has not written `detail` of them). No engine or game function is called: no reentrancy possible
// as long as only the game module is spied on. GetLastError is preserved.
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

    // Exact image of the area saved by nspy_common at [rsp+20h].
    struct Regs { uint64_t rax, rcx, rdx, r8, r9, r10, r11, pad; __m128i xmm[6]; };
    static_assert(sizeof(Regs) == 0xA0, "Regs = 0xA0");
    static_assert(offsetof(Regs, xmm) == 0x40, "xmm +0x40");

    // Identity of an engine object recorded at the 1st call (raw names = FName 12 bytes). Filled by the DLL layer; empty in the bench.
    struct Identity { int32_t valid; int32_t objIndex; void* cls; int32_t objName[3], clsName[3], pkgName[3]; };
    typedef bool (*IdentifyFn)(void* ptr, Identity* out);       // must be safe on any thread

    struct ThisRec { void* ptr; uint64_t count; Identity id; };
    struct Hook {
        void*    target;            // actual address of the function
        uint32_t rva;
        uint8_t  attached, seen;    // seen = at least one call recorded under lock (first valid)
        uint8_t  saved[16];         // first 16 bytes before install (checked on removal)
        volatile LONG64 calls;
        double   first, last;
        uint32_t events;            // detailed events already written (capped at `detail`)
        int32_t  nThis;
        uint64_t otherThis;         // calls whose `this` got no slot in the table
        ThisRec  self[kThisMax];
    };
    struct Event {
        double t; uint32_t slot, tid;
        uint64_t a[4];              // rcx rdx r8 r9
        uint64_t s[4];              // arguments 5 to 8 (stack)
        uint64_t x[4];              // low 64 bits of xmm0..xmm3 (float = low 32 bits, double = 64)
        void* ret; uint32_t nframes; void* frames[kFrames];
    };

    struct State {                  // POD: no dynamic initialization (nothing runs in DllMain)
        SRWLOCK lock;
        volatile LONG recording;
        volatile LONG inflight;
        int base, count;            // relays [base, base+count) for the current session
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
    void* g_nspy_tramp[nspy::kMaxHooks];        // trampoline of each relay (read by nspy_common)
    void  nspy_stubs();                         // asm: 1st relay (relay n = nspy_stubs + 10*n)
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

    // The assembled relays have the expected shape (fixed size, right number, jump to nspy_common).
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

// Called by nspy_common on entry of each spied function. No C++ object with a destructor, no call into the engine.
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
    if (s.wantStack && h.events < s.detail)          // read without lock: at worst a stack captured for nothing
        nf = RtlCaptureStackBackTrace(2, kFrames, frames, nullptr);   // skips NSpyEnter and nspy_common -> 1st = the caller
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
    struct Stats { volatile LONG dances, softLeft, busy; DWORD64 softRip[8], softLo[8]; DWORD softTid[8]; };   // threads resumed to leave a zone / left to Detours / postponed removals
    static Stats g_stats;
    // Attempts to get a thread out of a zone (40 busy waits of ~20 us then 1 ms per attempt). Meanwhile the
    // other threads of the process are paused: so the wait is bounded (install: ~80 ms per thread, removal: ~1 s).
    static int g_attachTries = 120, g_detachTries = 1000;

    // Makes the suspension of each thread effective (GetThreadContext), and briefly resumes any thread stopped INSIDE a forbidden
    // zone until it leaves it. hard = true: fail if a thread does not leave (always the case in production);
    // false: carry on anyway (only used for test bench experiments).
    static bool Settle(const std::vector<HANDLE>& th, const std::vector<Zone>& zones, int maxTries, bool hard)
    {
        for (HANDLE h : th) {
            for (int tries = 0; ; ++tries) {
                CONTEXT ctx; ctx.ContextFlags = CONTEXT_CONTROL;
                if (!GetThreadContext(h, &ctx)) break;                       // thread terminated in the meantime
                bool inside = false;
                for (const Zone& z : zones) if (ctx.Rip >= z.lo && ctx.Rip < z.hi) { inside = true; break; }
                if (!inside) break;
                if (tries >= maxTries) {
                    if (hard) { InterlockedIncrement(&g_stats.busy); return false; }
                    const LONG q = InterlockedIncrement(&g_stats.softLeft) - 1;          // test bench only: where the thread stayed
                    if (q < 8) {
                        g_stats.softRip[q] = ctx.Rip; g_stats.softTid[q] = GetThreadId(h);
                        for (const Zone& z : zones) if (ctx.Rip >= z.lo && ctx.Rip < z.hi) { g_stats.softLo[q] = z.lo; break; }
                    }
                    break;
                }
                InterlockedIncrement(&g_stats.dances);
                // The thread must REALLY execute a few instructions: resumed and immediately re-suspended, it may not move at
                // all (measured on the bench: 77 threads never got out in 200 attempts with a plain SwitchToThread). So we wait
                // for it to run on another core: ~20 microseconds of busy waiting, then 1 ms if that is not enough.
                ResumeThread(h);
                if (tries < 40) { for (int spin = 0; spin < 4000; ++spin) YieldProcessor(); } else Sleep(1);
                SuspendThread(h);
            }
        }
        return true;
    }

    // Installs (attach) or removes the hooks of relays `slots`. errs[i] = result per relay (ERROR_INVALID_BLOCK = too short).
    //
    // Zones forbidden to other threads at the time of the change (evidence: test bench, immediate crash without them):
    //  - REMOVAL: Detours ERASES the trampoline (memset) and, in 4.0.1, only moves a thread stopped inside it if it is in its first 8
    //    bytes. Yet the trampoline is used on the way in (target -> jmp -> trampoline.rbCodeIn -> jmp [relay]) AND on the way back
    //    (relay -> copied start of the function -> jmp to the rest). So no thread may be in a trampoline region
    //    (aligned 64 KB blocks) nor in the window nspy_win_begin..nspy_win_end (trampoline address already read).
    //  - INSTALL: no thread in the first 24 bytes of a targeted function. Detours could move such a thread into the
    //    trampoline, but we do NOT rely on it: on the bench, the only versions that gave a wrong result (2 in 1500
    //    cycles) were those where threads remained in these bytes at install time; since none remains there anymore,
    //    0 wrong in 6000 cycles. If a thread does not leave, the install is cancelled ("busy") and retried.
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

    // Protected read of the first 16 bytes (a wrong address must not crash the caller).
    static bool PeekBytes(const void* p, uint8_t* out, size_t n)
    {
        __try { memcpy(out, p, n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Installs the hooks on targets[0..n). why[i]: 0 = installed, 1 = too short, 2 = error. Only one session at a time (Stop first).
    static StartResult Start(void* const* targets, const uint32_t* rvas, int n, const StartOpts& o, std::vector<int>& why)
    {
        StartResult res; State& s = S();
        why.assign((size_t)(n > 0 ? n : 0), 2);
        if (n <= 0 || n > kMaxHooks || !StubsOk()) { res.error = ERROR_INVALID_PARAMETER; return res; }
        if (!s.ring) s.ring = (Event*)VirtualAlloc(nullptr, kRingSize * sizeof(Event), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!s.ring) { res.error = ERROR_NOT_ENOUGH_MEMORY; return res; }
        int base = s.base + s.count;                                 // relays rotate from one session to the next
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
        // A function that makes the whole batch fail (error other than "too short") is removed, then we retry.
        // "busy" (a thread does not leave the start of a targeted function): nothing was installed, retry a bit later.
        int busyTries = 0;
        for (int pass = 0; pass < 4 && !slots.empty(); ) {
            errs.assign(slots.size(), NO_ERROR);
            InterlockedExchange(&s.recording, 1);                    // the counters must be ready before the 1st call
            const TxResult tx = Transact(true, slots.data(), (int)slots.size(), errs.data());
            res.threads = tx.threads; res.error = tx.error;
            if (tx.busy) { if (++busyTries >= 6) break; Sleep(5); continue; }       // a thread looping there will never get out: give up quickly
            ++pass;
            if (tx.error == NO_ERROR) {
                for (size_t k = 0; k < slots.size(); ++k) {
                    Hook& h = s.hooks[slots[k]];
                    if (errs[k] == NO_ERROR) { h.attached = 1; why[(size_t)owner[k]] = 0; ++res.attached; }
                    else { g_nspy_tramp[slots[k]] = h.target; why[(size_t)owner[k]] = 1; ++res.tooSmall; }
                }
                return res;
            }
            // Failure: Detours cancelled everything. Drop the faulty ones and start again.
            std::vector<int> s2, o2; bool removed = false;
            for (size_t k = 0; k < slots.size(); ++k) {
                g_nspy_tramp[slots[k]] = s.hooks[slots[k]].target;
                if (errs[k] != NO_ERROR && errs[k] != ERROR_INVALID_BLOCK) { why[(size_t)owner[k]] = 2; ++res.failed; removed = true; }
                else { s2.push_back(slots[k]); o2.push_back(owner[k]); }
            }
            if (!removed) break;                                     // global failure (busy threads, memory...): stop
            slots.swap(s2); owner.swap(o2);
        }
        InterlockedExchange(&s.recording, 0);
        return res;
    }

    struct StopResult { int detached = 0, bytesOk = 0, bytesBad = 0; LONG error = NO_ERROR; bool busy = false; };

    // Removes all hooks of the session. The data stays readable until the next Start.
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
        if (tx.error != NO_ERROR) return res;                        // nothing was removed: the hooks stay in place
        for (size_t k = 0; k < slots.size(); ++k) {
            Hook& h = s.hooks[slots[k]];
            h.attached = 0; ++res.detached;
            uint8_t now[16];
            if (PeekBytes(h.target, now, 16) && memcmp(now, h.saved, 16) == 0) ++res.bytesOk; else ++res.bytesBad;
        }
        for (int i = 0; i < 200 && s.inflight > 0; ++i) Sleep(1);    // lets a call still inside NSpyEnter finish
        return res;
    }

    struct HookSnap { Hook h; };
    // Copy under lock of the session state (functions + events from oldest to newest).
    static void Snapshot(std::vector<Hook>& hooks, std::vector<Event>& events, uint64_t& ringTotal, bool reset)
    {
        State& s = S();
        hooks.clear(); events.clear();
        hooks.reserve((size_t)kMaxHooks); events.reserve(kRingSize);      // no allocation under the lock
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
