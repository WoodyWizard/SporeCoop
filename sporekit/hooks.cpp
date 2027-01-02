// MinHook wrapper with per-mod ownership so hot reload can remove a mod's hooks.
#include "core.h"

#include <atomic>
#include <mutex>

#include "MinHook.h"


namespace sk {

struct HookRec {
    SkMod* mod;
    void* target;
    void* detour;
    bool enabled;
};

struct DeferredHook {
    SkMod* mod;
    void* target;
    void* detour;
    void** original;
    bool enabled;
    bool cancelled;
    bool installed;
};

static std::mutex g_mu;
static std::vector<HookRec> g_hooks;
static std::vector<DeferredHook> g_deferred;
static std::atomic<bool> g_post_init_ready{false};
static std::atomic<bool> g_post_init_flushed{false};
static std::atomic<bool> g_has_deferred{false};

struct BatchGateWrite {
    uint8_t* dst;
    uint8_t bytes[32];
    size_t n;
    size_t ei;
    LONG slot;
    void* target;
    SkMod* mod;
    void** original;
};
static thread_local bool g_batch_gate_mode = false;
static thread_local std::vector<BatchGateWrite>* g_batch_writes = nullptr;
static thread_local void* g_batch_cur_target = nullptr;
static thread_local SkMod* g_batch_cur_mod = nullptr;
static thread_local void** g_batch_cur_original = nullptr;

// Third-party ModAPI DLLs (e.g., Beatuy!SpaceStage, Civ Challenge) verify raw stock prologue bytes
// in SporeApp.exe during ModAPI::AddPostInitFunction (inside App::cSporeApp::Init) before attaching
// MS Detours. When an external ModAPI loader is present, defer non-boot mod hooks on SporeApp.exe
// until hooks_flush_deferred() runs on the first main-loop tick / Present after App::cSporeApp::Init
// returns, so those mods pass build verification and MinHook chains cleanly over their detours.
static bool file_exists_w(const std::wstring& path)
{
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool has_modapi_dll_in_dir(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\SporeModAPI*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static bool external_modapi_present()
{
    static std::atomic<bool> cached_yes{false};
    if (cached_yes.load(std::memory_order_acquire))
        return true;
    static const wchar_t* const kModApiDlls[] = {
        L"SporeModAPI.dll",
        L"SporeModAPI.combined.dll",
        L"SporeModAPI.march2017.dll",
        L"SporeModAPI.disk.dll",
        L"SporeModAPI-march2017.dll",
        L"SporeModAPI-disk.dll",
        L"SporeModAPI-steam_patched.dll",
    };
    for (const wchar_t* m : kModApiDlls) {
        if (GetModuleHandleW(m) != nullptr) {
            cached_yes.store(true, std::memory_order_release);
            return true;
        }
    }
    wchar_t exe[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring dir(exe, n);
        size_t sl = dir.find_last_of(L"\\/");
        if (sl != std::wstring::npos) {
            dir.resize(sl);
            if (has_modapi_dll_in_dir(dir) || has_modapi_dll_in_dir(dir + L"\\CoreLibs")) {
                cached_yes.store(true, std::memory_order_release);
                return true;
            }
            const bool has_dinput8 = file_exists_w(dir + L"\\dinput8.dll");
            size_t sl2 = dir.find_last_of(L"\\/");
            if (sl2 != std::wstring::npos) {
                std::wstring root = dir.substr(0, sl2);
                if (has_dinput8 && has_modapi_dll_in_dir(root + L"\\SporeModLoader\\CoreLibs")) {
                    cached_yes.store(true, std::memory_order_release);
                    return true;
                }
            }
        }
    }
    return false;
}

static bool is_in_spore_exe(void* target)
{
    static uintptr_t lo = 0, hi = 0;
    if (lo == 0) {
        HMODULE exe = GetModuleHandleW(nullptr);
        if (exe) {
            auto* b = (const uint8_t*)exe;
            auto* dos = (const IMAGE_DOS_HEADER*)b;
            if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
                auto* nt = (const IMAGE_NT_HEADERS*)(b + dos->e_lfanew);
                if (nt->Signature == IMAGE_NT_SIGNATURE) {
                    lo = (uintptr_t)exe;
                    hi = lo + nt->OptionalHeader.SizeOfImage;
                }
            }
        }
    }
    uintptr_t a = (uintptr_t)target;
    return lo != 0 && a >= lo && a < hi;
}

static bool is_boot_critical_target(void* target)
{
    uintptr_t a = (uintptr_t)target;
    static const char* const kBootSyms[] = {
        "App::cAppSystem::PreInit",
        "App::cAppSystem::Init",
        "App::cSporeApp::Init",
        "SporeCoop::SaveAreas_Init",
        "SporeCoop::SpatialEventPool_Reserve",
        "SporeCoop::FeedItem_GetAssetKeys",
    };
    for (const char* name : kBootSyms) {
        uintptr_t s = sym(name);
        if (s != 0 && s == a)
            return true;
    }
    return false;
}

// Parked hooks (BUG-0202). Writing the 5-byte jmp over a function while another thread runs its first
// instructions crashes that thread (it continues inside the jmp; MinHook's thread freeze is off under
// Wine). So the code of a target is written once per process: the jmp goes to a stub of SporeKit,
// `jmp [cur]`, and making, enabling, disabling or removing the hook only changes `cur` (one aligned
// dword: atomic for the threads). A removed hook is parked (cur = the trampoline: the original code);
// the next hook on that target (the same mod after a hot reload) takes the stub over.
struct Stub {
    void* target;
    void* trampoline;      // MinHook's: the original first instructions, then a jmp back
    void* volatile cur;    // where the stub jumps: the detour, or the trampoline when parked
    SkMod* owner;          // nullptr = parked
    uint8_t* code;         // FF 25 <&cur>: jmp dword ptr [&cur]
};
static std::vector<Stub*> g_stubs;

static uint8_t* stub_code()
{
    static uint8_t* page;
    static size_t used;
    if (!page || used + 8 > 4096) {
        page = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        used = 0;
        if (!page)
            return nullptr;
    }
    uint8_t* c = page + used;
    used += 8;
    return c;
}

static Stub* stub_of(void* target)
{
    for (Stub* s : g_stubs)
        if (s->target == target)
            return s;
    return nullptr;
}

// the hook through a stub; 0 or a MinHook status
// The detour calls the original through *original, so *original is set before any thread can reach
// the detour (BUG-0398): the old order made the jmp live first, and a game thread calling the
// function in that window (the main thread polls GetAsyncKeyState every frame while the console
// thread hooks it at the first injected input) called address 0.
static int stub_hook(SkMod* mod, void* target, void* detour, void** original)
{
    bool first = fixed(g_fix_hookorig);
    if (Stub* s = stub_of(target)) {
        if (s->owner)
            return MH_ERROR_ALREADY_CREATED;
        s->owner = mod;
        if (original)
            *original = s->trampoline;
        std::atomic_signal_fence(std::memory_order_seq_cst); // the store above is not moved below
        s->cur = detour; // no code written: a thread in the function's first bytes is not hurt
        return 0;
    }
    auto* s = new Stub{target, nullptr, nullptr, mod, stub_code()};
    if (!s->code) {
        delete s;
        return MH_ERROR_MEMORY_ALLOC;
    }
    s->code[0] = 0xFF;
    s->code[1] = 0x25;
    void* volatile* slot = &s->cur;
    memcpy(s->code + 2, &slot, 4);
    void* before = original ? *original : nullptr;
    if (!first)
        s->cur = detour; // the old order: the detour is reachable before *original is set
    MH_STATUS st = MH_CreateHook(target, s->code, &s->trampoline);
    if (st == MH_OK && first) {
        // the jmp is not written yet: nothing reaches the stub until MH_EnableHook
        if (original)
            *original = s->trampoline;
        std::atomic_signal_fence(std::memory_order_seq_cst);
        s->cur = detour;
    }
    if (st == MH_OK && (st = MH_EnableHook(target)) != MH_OK)
        MH_RemoveHook(target);
    if (st != MH_OK) {
        if (original)
            *original = before;
        delete s; // its 8 bytes of code stay unused
        return (int)st;
    }
    if (original)
        *original = s->trampoline;
    g_stubs.push_back(s);
    return 0;
}

// ---- the first write of a hook made at run time (BUG-0403) ----
// MinHook writes the 5-byte jmp with plain stores. After boot other threads may run the function's
// first instructions at that moment (the main thread polls GetAsyncKeyState every frame while the
// console thread hooks it at the first injected input): a thread between two of those instructions
// continues inside the new jmp (BUG-0202's crash). MinHook's own fix (suspend every thread, move its
// IP) is off: it froze under Wine. No thread is suspended here:
//   1. one byte, int3, at the entry (where calls land): a thread that arrives traps, and the vectored
//      handler below sends it to the trampoline (the original first instructions, then back); nothing
//      can reach the other patched bytes any more;
//   2. a window (kGateWindowMs) for a thread that was between those bytes to run on out of them;
//   3. the other bytes, then the entry byte last. Boot (frame 0) keeps the plain stores.
// Left: a thread preempted inside the first bytes and not run again for the whole window.
// `kit.fix hookfirst 0` = MinHook's plain stores at any time.
struct Gate {
    std::atomic<uintptr_t> entry{0};
    std::atomic<uintptr_t> trampoline{0};
    std::atomic<uint32_t> active{0}; // 0 = free, 1 = active (0xCC patched), 2 = updating, 3 = draining (grace window)
    std::atomic<uint32_t> seq{0};    // odd while entry/trampoline are being updated
    std::atomic<DWORD> drain_ms{0};  // GetTickCount() when 0xCC was restored (BUG-1791 CORE-07)
};
static const int kGates = 4096;
static const DWORD kGateWindowMs = 50;
static const DWORD kGateDrainMs = 1000; // >= 500 ms grace for threads already in kernel/VEH after 0xCC restore
static Gate g_gates[kGates];
static std::mutex g_gate_claim_mu;
static std::atomic<LONG> g_ngates{0};
static std::atomic<uint32_t> g_live_writes{0}, g_live_traps{0}, g_live_fails{0};

static LONG CALLBACK gate_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT)
        return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = (uintptr_t)ep->ExceptionRecord->ExceptionAddress, ip = ep->ContextRecord->Eip;
    LONG n = g_ngates.load(std::memory_order_acquire);
    for (LONG i = 0; i < n && i < kGates; i++) {
        uint32_t s1 = g_gates[i].seq.load(std::memory_order_acquire);
        if (s1 & 1u)
            continue;
        uint32_t st = g_gates[i].active.load(std::memory_order_acquire);
        if (st != 1 && st != 3)
            continue;
        uintptr_t e = g_gates[i].entry.load(std::memory_order_relaxed);
        uintptr_t tr = g_gates[i].trampoline.load(std::memory_order_relaxed);
        DWORD dm = g_gates[i].drain_ms.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_gates[i].seq.load(std::memory_order_relaxed) != s1)
            continue;
        if ((a == e || ip == e || ip == e + 1) && tr) {
            if (st == 3) {
                if ((DWORD)(GetTickCount() - dm) >= kGateDrainMs)
                    continue;
                if (*(const uint8_t*)e == 0xCC)
                    continue; // debugger breakpoint installed after our restore: never hijack
            }
            ep->ContextRecord->Eip = (DWORD)tr;
            g_live_traps++;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static BOOL WINAPI live_writer(LPVOID dst, const UINT8* bytes, SIZE_T n, LPVOID entry, LPVOID trampoline)
{
    volatile uint8_t* d = (volatile uint8_t*)dst;
    size_t ei = (size_t)((uint8_t*)entry - (uint8_t*)dst);
    if (!fixed(g_fix_hookfirst) || (frame_index() == 0 && !g_batch_gate_mode) || ei >= n || !trampoline) {
        for (size_t i = 0; i < n; i++)
            d[i] = bytes[i]; // MinHook's plain stores
        return TRUE;
    }
    static std::once_flag veh_once;
    std::call_once(veh_once, [] {
        AddVectoredExceptionHandler(1, gate_veh); // before SporeKit's fault logger: no log per trap
    });
    // Claim a free slot or recycle a draining slot whose grace window has elapsed (BUG-1791 CORE-07)
    LONG slot = -1;
    {
        std::lock_guard<std::mutex> clk(g_gate_claim_mu);
        DWORD now = GetTickCount();
        for (LONG i = 0; i < kGates; i++) {
            uint32_t st = g_gates[i].active.load(std::memory_order_acquire);
            if (st == 0 || (st == 3 && (DWORD)(now - g_gates[i].drain_ms.load(std::memory_order_acquire)) >= kGateDrainMs)) {
                g_gates[i].active.store(2, std::memory_order_release);
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        g_live_fails++;
        return FALSE;
    }
    g_gates[slot].seq.fetch_add(1, std::memory_order_acq_rel); // odd: update in progress
    g_gates[slot].entry.store((uintptr_t)entry, std::memory_order_relaxed);
    g_gates[slot].trampoline.store((uintptr_t)trampoline, std::memory_order_relaxed);
    g_gates[slot].drain_ms.store(0, std::memory_order_relaxed);
    g_gates[slot].seq.fetch_add(1, std::memory_order_release); // even: coherent
    LONG cur_n = g_ngates.load(std::memory_order_acquire);
    while (slot + 1 > cur_n && !g_ngates.compare_exchange_weak(cur_n, slot + 1, std::memory_order_release))
        ;
    g_gates[slot].active.store(1, std::memory_order_release); // gate live before 0xCC is written
    d[ei] = 0xCC;
    FlushInstructionCache(GetCurrentProcess(), dst, n);
    if (g_batch_gate_mode && g_batch_writes && n <= sizeof(BatchGateWrite::bytes)) {
        BatchGateWrite bw{};
        bw.dst = (uint8_t*)dst;
        memcpy(bw.bytes, bytes, n);
        bw.n = n;
        bw.ei = ei;
        bw.slot = slot;
        bw.target = g_batch_cur_target;
        bw.mod = g_batch_cur_mod;
        bw.original = g_batch_cur_original;
        g_batch_writes->push_back(bw);
        g_live_writes++;
        return TRUE;
    }
    // a thread between the first instructions when the int3 landed leaves them within a few
    // instructions once it runs; the window lets a thread that was preempted there run again. No
    // thread is suspended to read its IP: GetThreadContext of a suspended thread waited forever under
    // Wine (the host froze when the main thread made the input hooks in Cell, 2026-11-05)
    Sleep(kGateWindowMs);
    for (size_t i = 0; i < n; i++)
        if (i != ei)
            d[i] = bytes[i];
    FlushInstructionCache(GetCurrentProcess(), dst, n);
    d[ei] = bytes[ei];
    FlushInstructionCache(GetCurrentProcess(), dst, n);
    // Keep slot draining for kGateDrainMs (>= 500 ms) so any thread already in kernel/VEH dispatch
    // for our 0xCC still redirects cleanly instead of crashing with STATUS_BREAKPOINT.
    g_gates[slot].drain_ms.store(GetTickCount(), std::memory_order_release);
    g_gates[slot].active.store(3, std::memory_order_release);
    g_live_writes++;
    return TRUE;
}

std::string hooks_live_stats()
{
    char b[256];
    snprintf(b, sizeof b, "live first writes %u, gate traps %u, refused %u (hookfirst %s)",
             g_live_writes.load(), g_live_traps.load(), g_live_fails.load(),
             fixed(g_fix_hookfirst) ? "on" : "off");
    return b;
}

static void stub_park(Stub* s)
{
    s->cur = s->trampoline;
    s->owner = nullptr;
}

bool hooks_init()
{
    MH_STATUS s = MH_Initialize();
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
        SKLOG(SK_ERROR, "MH_Initialize failed: %s", MH_StatusToString(s));
        return false;
    }
    MH_SetPatchWriter(live_writer);
    return true;
}

static int install_hook_locked(SkMod* mod, void* target, void* detour, void** original, bool enable_now)
{
    if (fixed(g_fix_hookpark) || stub_of(target)) {
        int r = stub_hook(mod, target, detour, original);
        if (r) {
            logf(mod, SK_ERROR, "hook_create %p failed: %s", target, MH_StatusToString((MH_STATUS)r));
            return r;
        }
        if (!enable_now) {
            if (Stub* st = stub_of(target))
                st->cur = st->trampoline;
        }
        g_hooks.push_back({mod, target, detour, enable_now});
        logf(mod, SK_DEBUG, "hooked %p %s (parked stub)", target, symbols_reverse((uintptr_t)target).c_str());
        return 0;
    }
    MH_STATUS s = MH_CreateHook(target, detour, original);
    if (s != MH_OK) {
        logf(mod, SK_ERROR, "hook_create %p failed: %s", target, MH_StatusToString(s));
        return (int)s;
    }
    if (enable_now) {
        s = MH_EnableHook(target);
        if (s != MH_OK) {
            logf(mod, SK_ERROR, "hook_enable %p failed: %s", target, MH_StatusToString(s));
            MH_RemoveHook(target);
            return (int)s;
        }
    }
    g_hooks.push_back({mod, target, detour, enable_now});
    std::string nm = symbols_reverse((uintptr_t)target);
    logf(mod, SK_DEBUG, "hooked %p %s", target, nm.c_str());
    return 0;
}

void hooks_mark_post_init_ready()
{
    g_post_init_ready.store(true, std::memory_order_release);
}

bool hooks_has_deferred_ready()
{
    return g_has_deferred.load(std::memory_order_acquire) && g_post_init_ready.load(std::memory_order_acquire) &&
           !g_post_init_flushed.load(std::memory_order_acquire);
}

void hooks_flush_deferred()
{
    size_t total = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_post_init_flushed.exchange(true, std::memory_order_acq_rel))
            return;
        total = g_deferred.size();
    }
    if (total == 0) {
        g_has_deferred.store(false, std::memory_order_release);
        return;
    }
    std::vector<BatchGateWrite> batch;
    batch.reserve(total);
    g_batch_writes = &batch;
    g_batch_gate_mode = true;
    size_t ok = 0, failed = 0, cancelled = 0;
    for (size_t i = 0;; i++) {
        watchdog_mark("hooks_flush");
        watchdog_loop_tick();
        std::lock_guard<std::mutex> lk(g_mu);
        if (i >= g_deferred.size())
            break;
        DeferredHook& d = g_deferred[i];
        if (d.cancelled || d.installed) {
            if (d.cancelled)
                cancelled++;
            continue;
        }
        g_batch_cur_target = d.target;
        g_batch_cur_mod = d.mod;
        g_batch_cur_original = d.original;
        const int rc = install_hook_locked(d.mod, d.target, d.detour, d.original, d.enabled);
        g_batch_cur_target = nullptr;
        g_batch_cur_mod = nullptr;
        g_batch_cur_original = nullptr;
        if (rc == 0) {
            d.installed = true;
            ok++;
        } else {
            if (d.original)
                *d.original = nullptr;
            failed++;
        }
    }
    g_batch_gate_mode = false;
    g_batch_writes = nullptr;

    size_t batch_committed = 0;
    if (!batch.empty()) {
        // One shared kGateWindowMs wait covers all armed 0xCC gates simultaneously (BUG-0403).
        Sleep(kGateWindowMs);
        const DWORD now = GetTickCount();
        for (const auto& bw : batch) {
            DWORD old_prot = 0;
            if (!VirtualProtect(bw.dst, bw.n, PAGE_EXECUTE_READWRITE, &old_prot)) {
                // Keep gate slot active (1) so threads hitting 0xCC continue redirecting to the trampoline
                // instead of crashing with STATUS_BREAKPOINT, and retire the unpatched hook cleanly.
                SKLOG(SK_ERROR, "coexistence: VirtualProtect(RWX) failed during deferred commit at %p (err=%lu)",
                      (void*)bw.dst, (unsigned long)GetLastError());
                if (ok > 0)
                    ok--;
                failed++;
                std::lock_guard<std::mutex> lk(g_mu);
                // Remove the stub from g_stubs (do not park) so future stub_hook() calls cannot
                // falsely reuse a target whose 0xCC gate was never replaced by the JMP.
                for (size_t si = 0; si < g_stubs.size(); si++) {
                    if (g_stubs[si]->target == bw.target) {
                        g_stubs[si]->cur = g_stubs[si]->trampoline;
                        g_stubs[si]->owner = nullptr;
                        g_stubs.erase(g_stubs.begin() + si);
                        break;
                    }
                }
                if (bw.original)
                    *bw.original = nullptr;
                for (size_t j = 0; j < g_hooks.size(); j++) {
                    if (g_hooks[j].target == bw.target && g_hooks[j].mod == bw.mod) {
                        g_hooks.erase(g_hooks.begin() + j);
                        break;
                    }
                }
                continue;
            }
            volatile uint8_t* dst = (volatile uint8_t*)bw.dst;
            for (size_t i = 0; i < bw.n; i++)
                if (i != bw.ei)
                    dst[i] = bw.bytes[i];
            FlushInstructionCache(GetCurrentProcess(), bw.dst, bw.n);
            dst[bw.ei] = bw.bytes[bw.ei];
            FlushInstructionCache(GetCurrentProcess(), bw.dst, bw.n);
            DWORD dummy_prot = 0;
            if (!VirtualProtect(bw.dst, bw.n, old_prot, &dummy_prot)) {
                SKLOG(SK_WARN, "coexistence: VirtualProtect(restore) failed at %p (err=%lu)", (void*)bw.dst,
                      (unsigned long)GetLastError());
            }
            g_gates[bw.slot].drain_ms.store(now, std::memory_order_release);
            g_gates[bw.slot].active.store(3, std::memory_order_release);
            batch_committed++;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_deferred.clear();
        g_has_deferred.store(false, std::memory_order_release);
    }
    watchdog_mark("hooks_flush_done");
    SKLOG(failed ? SK_ERROR : SK_INFO,
          "coexistence: flushed %zu deferred mod hooks after ModAPI PostInit (%zu ok, %zu failed, %zu batched)",
          total - cancelled, ok, failed, batch_committed);
}

int hook_create(SkMod* mod, void* target, void* detour, void** original)
{
    if (!target)
        return -1;
    std::lock_guard<std::mutex> lk(g_mu);
    if (mod != nullptr && !mod->builtin && !g_post_init_flushed.load(std::memory_order_acquire) &&
        external_modapi_present() && is_in_spore_exe(target) && !is_boot_critical_target(target)) {
        MEMORY_BASIC_INFORMATION mbi{};
        const DWORD exec_mask = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (VirtualQuery(target, &mbi, sizeof mbi) == 0 || mbi.State != MEM_COMMIT || (mbi.Protect & exec_mask) == 0) {
            logf(mod, SK_ERROR, "hook_create %p failed: target memory not executable (deferred)", target);
            return -1;
        }
        for (const auto& h : g_hooks) {
            if (h.target == target) {
                logf(mod, SK_ERROR, "hook_create %p failed: MH_ERROR_ALREADY_CREATED", target);
                return MH_ERROR_ALREADY_CREATED;
            }
        }
        for (const auto& d : g_deferred) {
            if (!d.cancelled && d.target == target) {
                logf(mod, SK_ERROR, "hook_create %p failed: MH_ERROR_ALREADY_CREATED (deferred)", target);
                return MH_ERROR_ALREADY_CREATED;
            }
        }
        if (original)
            *original = target;
        g_deferred.push_back({mod, target, detour, original, true, false, false});
        g_has_deferred.store(true, std::memory_order_release);
        logf(mod, SK_DEBUG, "deferred hook %p %s until post-init (ModAPI coexistence)", target,
             symbols_reverse((uintptr_t)target).c_str());
        return 0;
    }
    return install_hook_locked(mod, target, detour, original, true);
}

int hook_enable(SkMod* mod, void* target, int enable)
{
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& d : g_deferred)
        if (!d.cancelled && !d.installed && d.target == target && d.mod == mod) {
            d.enabled = enable != 0;
            return 0;
        }
    for (auto& h : g_hooks)
        if (h.target == target && h.mod == mod) {
            if (Stub* st = stub_of(target)) {
                st->cur = enable ? h.detour : st->trampoline;
                h.enabled = enable != 0;
                return 0;
            }
            MH_STATUS s = enable ? MH_EnableHook(target) : MH_DisableHook(target);
            if (s == MH_OK)
                h.enabled = enable != 0;
            return (int)s;
        }
    return -1;
}

int hook_remove(SkMod* mod, void* target)
{
    std::lock_guard<std::mutex> lk(g_mu);
    for (size_t i = 0; i < g_deferred.size(); i++)
        if (!g_deferred[i].cancelled && !g_deferred[i].installed && g_deferred[i].target == target &&
            g_deferred[i].mod == mod) {
            if (g_deferred[i].original)
                *g_deferred[i].original = nullptr;
            if (g_post_init_flushed.load(std::memory_order_acquire)) {
                g_deferred[i].cancelled = true;
            } else {
                g_deferred.erase(g_deferred.begin() + i);
                g_has_deferred.store(!g_deferred.empty(), std::memory_order_release);
            }
            return 0;
        }
    for (size_t i = 0; i < g_hooks.size(); i++)
        if (g_hooks[i].target == target && g_hooks[i].mod == mod) {
            if (Stub* st = stub_of(target)) {
                stub_park(st);
                g_hooks.erase(g_hooks.begin() + i);
                return 0;
            }
            MH_SetKeepTrampolines(fixed(g_fix_hookkeep));
            MH_DisableHook(target);
            MH_STATUS s = MH_RemoveHook(target);
            g_hooks.erase(g_hooks.begin() + i);
            return (int)s;
        }
    return -1;
}

// Hooks are removed without stopping the other threads (freezing them deadlocks under Wine). A game
// worker thread can be inside a detour at that moment (coop hooks RandomInt, which worker threads
// call): it may still call the original through the trampoline, so the trampoline's memory is kept
// (MinHook's free list wrote into it and reused it for the next hook; BUG-0132). Returns the count.
int hooks_remove_all(SkMod* mod)
{
    std::lock_guard<std::mutex> lk(g_mu);
    MH_SetKeepTrampolines(fixed(g_fix_hookkeep));
    int n = 0;
    const bool flushing = g_post_init_flushed.load(std::memory_order_acquire);
    for (size_t i = 0; i < g_deferred.size();) {
        if (!g_deferred[i].cancelled && !g_deferred[i].installed && g_deferred[i].mod == mod) {
            if (g_deferred[i].original)
                *g_deferred[i].original = nullptr;
            if (flushing) {
                g_deferred[i].cancelled = true;
                i++;
            } else {
                g_deferred.erase(g_deferred.begin() + i);
            }
            n++;
        } else
            i++;
    }
    if (!flushing)
        g_has_deferred.store(!g_deferred.empty(), std::memory_order_release);
    for (size_t i = 0; i < g_hooks.size();) {
        if (g_hooks[i].mod == mod) {
            if (Stub* st = stub_of(g_hooks[i].target))
                stub_park(st);
            else {
                MH_DisableHook(g_hooks[i].target);
                MH_RemoveHook(g_hooks[i].target);
            }
            g_hooks.erase(g_hooks.begin() + i);
            n++;
        } else
            i++;
    }
    return n;
}

// ---- kit.test hookchurn: threads call a hooked function while its hook is created and removed ----
static SkMod g_churn_mod;
static std::atomic<bool> g_churn_run{false};
static std::atomic<uint32_t> g_churn_calls{0};
using churn_fn = int (*)(int);
static churn_fn volatile o_churn;
static churn_fn volatile g_churn_ptr;

__attribute__((noinline)) static int churn_target(int x)
{
    volatile int y = x;
    y = y * 3 + 1;
    return y;
}
// a detour that takes a while before it calls the original: a thread is inside it most of the time
__attribute__((noinline)) static int churn_detour(int x)
{
    for (int i = 0; i < 400; i++)
        __asm__ volatile("" ::: "memory");
    return o_churn(x);
}
// the threads stop at a gate while the hook is made: making a hook while a thread runs the first bytes
// of the function is another race (BUG-0202); this test is about the removal (BUG-0132)
static std::atomic<bool> g_churn_go{false};
static std::atomic<int> g_churn_parked{0};
static DWORD WINAPI churn_thread(void*)
{
    while (g_churn_run.load()) {
        if (!g_churn_go.load()) {
            g_churn_parked++;
            while (!g_churn_go.load() && g_churn_run.load())
                Sleep(0);
            g_churn_parked--;
            continue;
        }
        g_churn_ptr(1);
        g_churn_calls++;
    }
    return 0;
}

// nogate: after the first round the hook is made while the threads run through the function
// (BUG-0202; the first hook of a process is made before anything calls it, like at the game start)
void hooks_churn_test(int rounds, int threads, std::string& out, bool nogate)
{
    g_churn_mod.name = "kit.test";
    g_churn_ptr = churn_target;
    g_churn_calls = 0;
    g_churn_go = false;
    g_churn_parked = 0;
    g_churn_run = true;
    std::vector<HANDLE> ts;
    for (int i = 0; i < threads && i < 8; i++)
        if (HANDLE t = CreateThread(nullptr, 0, churn_thread, nullptr, 0, nullptr))
            ts.push_back(t);
    int made = 0;
    for (int r = 0; r < rounds; r++) {
        g_churn_go = nogate && r > 0;
        for (int w = 0; w < 2000 && !g_churn_go.load() && g_churn_parked.load() < (int)ts.size(); w++)
            Sleep(1);
        void* orig = nullptr;
        if (hook_create(&g_churn_mod, (void*)churn_target, (void*)churn_detour, &orig) == 0)
            made++;
        o_churn = (churn_fn)orig;
        g_churn_go = true;
        Sleep(2);
        hooks_remove_all(&g_churn_mod); // the threads run through the detour meanwhile
        Sleep(1);
    }
    g_churn_run = false;
    if (!ts.empty())
        WaitForMultipleObjects((DWORD)ts.size(), ts.data(), TRUE, 5000);
    for (HANDLE t : ts)
        CloseHandle(t);
    char b[160];
    snprintf(b, sizeof b, "hookchurn: %d rounds (%d hooked%s), %u calls on %d threads, trampolines %s, hooks %s", rounds,
             made, nogate ? ", threads running" : "", g_churn_calls.load(), (int)ts.size(),
             fixed(g_fix_hookkeep) ? "kept" : "freed", fixed(g_fix_hookpark) ? "parked" : "rewritten");
    out = b;
}

// ---- kit.test hooknew: a NEW hook is made while threads call the function (BUG-0398) ----
// Every round hooks a function that was never hooked before (a fresh copy of a small function in an
// executable page), as the first injected input hooks GetAsyncKeyState while the game's main thread
// polls it. The detour calls the original through the pointer hook_create fills, like
// h_GetAsyncKeyState; when that pointer is still null the real detour calls address 0, this one
// counts it and returns. Each round has its own pointer (a thread still inside an older round's
// detour reads that round's pointer, which stays set) and its own detour thunk
// (mov eax, &pointer; jmp new_detour).
static SkMod g_new_mod;
using new_fn = int(__cdecl*)(int);
static const int kNewMax = 2000;
static new_fn volatile g_new_orig[kNewMax]; // filled by hook_create, as o_GetAsyncKeyState is
static new_fn volatile g_new_ptr;           // the function the threads call now
static std::atomic<bool> g_new_run{false};
static std::atomic<uint32_t> g_new_calls{0}, g_new_null{0}, g_new_bad{0};

__attribute__((noinline, regparm(1))) static int new_detour(new_fn volatile* orig, int x)
{
    new_fn o = *orig;
    if (!o) {
        g_new_null++; // the game's detour would call address 0 here
        return x + 1;
    }
    return o(x);
}
static DWORD WINAPI new_thread(void*)
{
    while (g_new_run.load()) {
        if (new_fn f = g_new_ptr)
            if (f(1) != 2)
                g_new_bad++; // the function ran wrong code
        g_new_calls++;
    }
    return 0;
}

// split (BUG-0403): the function starts with five 1-byte instructions (inc eax / dec eax / nop) before
// its body, so the jmp is written over several instructions: a thread between two of them when the
// jmp lands runs the jmp's operand bytes as code (a wrong result, a fault, or a crash of the game)
void hooks_new_test(int rounds, int threads, std::string& out, bool split)
{
    g_new_mod.name = "kit.test";
    if (rounds < 1)
        rounds = 1;
    if (rounds > kNewMax)
        rounds = kNewMax;
    // the function starts at +3 with `jmp +0` (E9 00000000) to its body at +8 (mov eax,[esp+4]; inc eax;
    // ret): MinHook's jmp replaces exactly that instruction with one aligned 4-byte store of the
    // operand (the opcode stays E9), so no thread is caught between instructions of the first 5 bytes
    // (that is BUG-0202, a different race); only the order of the jmp and *original is tested
    static const uint8_t body[16] = {0xCC, 0xCC, 0xCC, 0xE9, 0x00, 0x00, 0x00, 0x00,
                                     0x8B, 0x44, 0x24, 0x04, 0x40, 0xC3, 0xCC, 0xCC};
    size_t size = ((size_t)rounds * 32 + 4095) & ~(size_t)4095;
    auto* page = (uint8_t*)VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) {
        out = "hooknew: no memory";
        return;
    }
    for (int r = 0; r < rounds; r++) {
        memcpy(page + r * 16, body, 16);
        g_new_orig[r] = nullptr; // a static of the mod that nobody set yet
        uint8_t* t = page + rounds * 16 + r * 16; // the round's detour thunk
        uint32_t slot = (uint32_t)(uintptr_t)&g_new_orig[r];
        int32_t rel = (int32_t)((uintptr_t)(void*)new_detour - (uintptr_t)(t + 10));
        t[0] = 0xB8;
        memcpy(t + 1, &slot, 4);
        t[5] = 0xE9;
        memcpy(t + 6, &rel, 4);
        memset(t + 10, 0xCC, 6);
    }
    static const uint8_t split_body[16] = {0xCC, 0xCC, 0xCC, 0x40, 0x48, 0x40, 0x48, 0x90,
                                           0x8B, 0x44, 0x24, 0x04, 0x40, 0xC3, 0xCC, 0xCC};
    if (split)
        for (int r = 0; r < rounds; r++)
            memcpy(page + r * 16, split_body, 16);
    FlushInstructionCache(GetCurrentProcess(), page, size);
    g_new_calls = 0;
    g_new_null = 0;
    g_new_bad = 0;
    g_new_ptr = nullptr;
    g_new_run = true;
    std::vector<HANDLE> ts;
    for (int i = 0; i < threads && i < 8; i++)
        if (HANDLE t = CreateThread(nullptr, 0, new_thread, nullptr, 0, nullptr))
            ts.push_back(t);
    int made = 0, null_rounds = 0;
    for (int r = 0; r < rounds; r++) {
        void* target = page + r * 16 + 3;
        g_new_ptr = (new_fn)target;
        Sleep(1); // the threads run through the function now
        uint32_t n0 = g_new_null.load();
        if (hook_create(&g_new_mod, target, page + rounds * 16 + r * 16, (void**)&g_new_orig[r]) == 0)
            made++;
        Sleep(1);
        if (g_new_null.load() != n0)
            null_rounds++;
        hooks_remove_all(&g_new_mod); // parked: the stub of this target is never used again
    }
    g_new_ptr = nullptr;
    g_new_run = false;
    if (!ts.empty())
        WaitForMultipleObjects((DWORD)ts.size(), ts.data(), TRUE, 5000);
    for (HANDLE t : ts)
        CloseHandle(t);
    // the page stays: parked stubs jump to trampolines that run its code
    char b[512];
    snprintf(b, sizeof b,
             "hooknew%s: %d rounds (%d hooked), %u calls on %d threads, detour ran with a null original %u times "
             "in %d rounds, originals %s, wrong results %u; %s",
             split ? " split" : "", rounds, made, g_new_calls.load(), (int)ts.size(), g_new_null.load(), null_rounds,
             fixed(g_fix_hookorig) ? "set before the jump" : "set after the jump", g_new_bad.load(),
             hooks_live_stats().c_str());
    out = b;
}

std::vector<std::string> hooks_describe()
{
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<std::string> out;
    for (auto& h : g_hooks) {
        char b[256];
        snprintf(b, sizeof b, "%-10s %p %s %s", h.mod->name.c_str(), h.target,
                 h.enabled ? "on " : "off", symbols_reverse((uintptr_t)h.target).c_str());
        out.push_back(b);
    }
    for (auto& d : g_deferred) {
        char b[256];
        snprintf(b, sizeof b, "%-10s %p def %s", d.mod ? d.mod->name.c_str() : "kit", d.target,
                 symbols_reverse((uintptr_t)d.target).c_str());
        out.push_back(b);
    }
    return out;
}

} // namespace sk
