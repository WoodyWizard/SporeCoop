// Exception logger: records access violations and other faults (with nearest symbol)
// before the game's / Wine's handlers swallow them. Invaluable when a hook breaks a frame.
#include "core.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

namespace sk {

struct ExcRec {
    DWORD code;
    uintptr_t eip;
    uintptr_t addr; // faulting data address for AV
    DWORD tid;
    uint32_t count;
    std::string where;
    uint32_t regs[8];
    uint32_t stack[12];
    uint32_t rets[10]; // likely return addresses into the exe found deeper on the stack (0 = none)
    uint32_t mrets[8]; // BUG-0977: the same into another module's code (our DLLs, the CRT, Wine's): who called in
    uint32_t mark;     // count at the start of the fault storm window (BUG-0676)
    bool storm;        // named as a fault storm already
};

// a dword on the stack that points just after a call instruction in the exe's code
// BUG-0977: a dword on the stack that points just after a call instruction in a loaded module other than the exe (a
// fault in ucrtbase's memcpy listed only exe addresses: the mod function that called it was not named)
static bool module_return_address(uint32_t v)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (v < 0x10000 || !VirtualQuery((const void*)(uintptr_t)(v - 7), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        mbi.Type != MEM_IMAGE || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        !(mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) ||
        (uintptr_t)mbi.BaseAddress + mbi.RegionSize < (uintptr_t)v ||
        mbi.AllocationBase == (void*)GetModuleHandleW(nullptr))
        return false;
    const uint8_t* c = (const uint8_t*)(uintptr_t)v;
    return c[-5] == 0xE8 || (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10) || (c[-2] == 0xFF && (c[-1] & 0xF8) == 0xD0) ||
           (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10);
}

static bool exe_return_address(uint32_t v)
{
    static uintptr_t lo, hi;
    if (!hi) {
        auto base = (const uint8_t*)GetModuleHandleW(nullptr);
        auto nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
        auto sec = IMAGE_FIRST_SECTION(nt);
        lo = (uintptr_t)base + sec->VirtualAddress;
        hi = lo + sec->Misc.VirtualSize;
    }
    if (v < lo + 7 || v >= hi)
        return false;
    const uint8_t* c = (const uint8_t*)v;
    return c[-5] == 0xE8 || (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10) || (c[-2] == 0xFF && (c[-1] & 0xF8) == 0xD0) ||
           (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10);
}

static std::mutex g_mu;
// the last fault (copies): a crash report when the game ends right after it (its own handler
// caught the exception and closed the game, so the unhandled-exception filter never ran)
static EXCEPTION_RECORD g_last_er;
static CONTEXT g_last_ctx;
static DWORD g_last_tid; // the thread of g_last_er (BUG-0248), written under g_mu with it
static std::atomic<double> g_last_t{-1};

bool exceptions_last(EXCEPTION_RECORD* er, CONTEXT* ctx, double* t, DWORD* tid)
{
    DWORD so_tid;
    if (exceptions_stack_overflow(er, ctx, &so_tid, t) && *t >= g_last_t.load()) {
        if (tid)
            *tid = so_tid;
        return true; // a stack overflow is never in g_last_* (BUG-0056)
    }
    if (g_last_t.load() < 0)
        return false;
    ThreadFlag tf(SK_TF_IN_EXC);
    std::lock_guard<std::mutex> lk(g_mu);
    *er = g_last_er;
    *ctx = g_last_ctx;
    *t = g_last_t.load();
    if (tid)
        *tid = g_last_tid;
    return true;
}
// a fault inside SporeKit or a mod (a DLL under mods\): told to the mods at the next frame
// 3-state atomic handshake: 0 = idle, 1 = writing, 2 = ready
static std::atomic<int> g_mod_fault_state{0};
static char g_mod_fault_text[256];

static bool in_our_code(uintptr_t eip, std::string& name)
{
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)eip, &m) || !m)
        return false;
    std::wstring w = module_path(m); // BUG-1033
    for (auto& c : w)
        c = (wchar_t)towlower(c);
    name = narrow(w.substr(w.find_last_of(L"\\/") + 1));
    return w.find(L"sporekit.dll") != std::wstring::npos || w.find(L"\\mods\\") != std::wstring::npos;
}
static std::vector<ExcRec> g_recs; // unique by (code, eip)
static std::atomic<uint32_t> g_total{0};

// A stack overflow (BUG-0056): the faulting thread has about one page of stack left. The handler
// only copies into these statics (no lock, no allocation, no log) and the crash report thread
// formats them on its own stack (diag.cpp).
static std::atomic<int> g_so_taken{0};
static std::atomic<bool> g_so_ready{false};
static EXCEPTION_RECORD g_so_er;
static CONTEXT g_so_ctx;
static DWORD g_so_tid;
static double g_so_t = -1;

bool exceptions_stack_overflow(EXCEPTION_RECORD* er, CONTEXT* ctx, DWORD* tid, double* t)
{
    if (!g_so_ready.load(std::memory_order_acquire))
        return false;
    *er = g_so_er;
    *ctx = g_so_ctx;
    *tid = g_so_tid;
    *t = g_so_t;
    return true;
}

// BUG-0956: esp outside the faulting thread's own stack (another allocation than the one of the TIB's StackBase):
// the game jumped into heap bytes that moved esp. Wine refuses to dispatch such a fault ("Exception frame is not in
// stack limits") and ends the process; the SEH frames on the real stack are never run.
static bool off_stack(uintptr_t esp, uintptr_t* lo, uintptr_t* hi)
{
    auto* tib = (const NT_TIB*)NtCurrentTeb();
    *hi = (uintptr_t)tib->StackBase;
    *lo = (uintptr_t)tib->StackLimit;
    MEMORY_BASIC_INFORMATION a, b;
    if (!*hi || !VirtualQuery((const void*)(*hi - 1), &b, sizeof b))
        return false;
    if (!VirtualQuery((const void*)esp, &a, sizeof a))
        return true;
    return a.AllocationBase != b.AllocationBase;
}

// the return addresses on the thread's real stack around its innermost SEH record: the live frames above it (the
// caller chain of the code that went astray), then the nearest ones below it (the call itself, or older frames);
// logged once per run for an off-stack fault
static void log_real_stack(uintptr_t lo, uintptr_t hi)
{
    auto* tib = (const NT_TIB*)NtCurrentTeb();
    uintptr_t seh = (uintptr_t)tib->ExceptionList;
    if (seh < lo || seh >= hi)
        seh = lo;
    logf(&g_kit_mod, SK_ERROR, "  the thread's stack %08X..%08X, innermost SEH record %08X; return addresses above it, then "
         "below it:", (unsigned)lo, (unsigned)hi, (unsigned)seh);
    for (int dir = 0; dir < 2; dir++) {
        char line[400];
        int len = 0, n = 0;
        for (int i = 0; i < 0x1000 && n < (dir ? 160 : 48); i++) {
            uintptr_t q = dir == 0 ? (seh & ~3u) + 4 * i : (seh & ~3u) - 4 * (i + 1);
            if (q < lo || q + 4 > hi)
                break;
            uint32_t v = *(const uint32_t*)q;
            if (!exe_return_address(v))
                continue;
            n++;
            std::string name = symbols_reverse(v);
            len += snprintf(line + len, sizeof line - len, " [%c%X]%08X %s", dir ? '-' : '+', (unsigned)(4 * i + 4 * dir), v,
                            name.empty() ? "?" : name.c_str());
            if (len > 280) {
                logf(&g_kit_mod, SK_ERROR, "   %s", line);
                len = 0;
            }
        }
        if (len)
            logf(&g_kit_mod, SK_ERROR, "   %s", line);
    }
    // the raw dwords just below the record (the innermost frames: locals, arguments, return addresses)
    for (int row = 0; row < 8; row++) {
        char line[160];
        int len = 0;
        uintptr_t q0 = (seh & ~3u) - 0x20 * (row + 1);
        if (q0 < lo)
            break;
        len += snprintf(line, sizeof line, "-%03X:", (unsigned)(seh - q0));
        for (int k = 0; k < 8; k++)
            len += snprintf(line + len, sizeof line - len, " %08X", *(const uint32_t*)(q0 + 4 * k));
        logf(&g_kit_mod, SK_ERROR, "   %s", line);
    }
}

// BUG-0956: a fault whose stack pointer is outside its thread's stack cannot be dispatched (the game ends at once): its
// real stack is logged and the crash report written from here, once per run
static void offstack_check(DWORD code, const CONTEXT* c, EXCEPTION_POINTERS* ep)
{
    uintptr_t lo, hi;
    static volatile LONG offstack_told;
    if (code != EXCEPTION_STACK_OVERFLOW && fixed(g_fix_offstack) && off_stack(c->Esp, &lo, &hi) &&
        InterlockedCompareExchange(&offstack_told, 1, 0) == 0) {
        logf(&g_kit_mod, SK_ERROR, "the stack pointer %08X is outside this thread's stack: this fault cannot be dispatched, "
             "the game ends now (BUG-0956)", (unsigned)c->Esp);
        log_real_stack(lo, hi);
        diag_offstack_report(ep);
    }
}

// The handler runs at the first chance of every fault, on the faulting thread, maybe inside a lock
// of SporeKit (BUG-0115):
//  * a fault inside the handler itself, or while this thread holds g_mu (SK_TF_IN_EXC), is not
//    handled again: g_mu is not recursive, taking it again would block the thread for good;
//  * a fault inside the log's lock is recorded, its log lines are dropped (logv checks SK_TF_IN_LOG);
//  * under g_mu only copies are made: the name lookup (GetModuleHandleExW takes the loader lock,
//    another thread holding the loader lock may fault and wait for g_mu) and the log come after.
static LONG CALLBACK veh(EXCEPTION_POINTERS* ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    // ignore debugger/C++/thread-naming noise
    if (code == 0x406D1388 || code == 0xE06D7363 || code == DBG_PRINTEXCEPTION_C ||
        code == 0x4001000A || code == STATUS_BREAKPOINT || code == STATUS_SINGLE_STEP)
        return EXCEPTION_CONTINUE_SEARCH;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (code == EXCEPTION_STACK_OVERFLOW && fixed(g_fix_stackov)) {
        int expected = 0;
        if (g_so_taken.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
            memcpy(&g_so_er, ep->ExceptionRecord, sizeof g_so_er);
            memcpy(&g_so_ctx, ep->ContextRecord, sizeof g_so_ctx);
            g_so_tid = GetCurrentThreadId();
            g_so_t = now_seconds();
            g_so_ready.store(true, std::memory_order_release);
        }
        g_total++;
        return EXCEPTION_CONTINUE_SEARCH;
    }
    bool fix = fixed(g_fix_reentry);
    if (fix && (thread_flags() & SK_TF_IN_EXC))
        return EXCEPTION_CONTINUE_SEARCH;
    ThreadFlag in_exc(SK_TF_IN_EXC);
    g_total++;
    CONTEXT* c = ep->ContextRecord;
    uintptr_t eip = c->Eip;
    ExcRec r{};
    r.code = code;
    r.eip = eip;
    r.addr = code == EXCEPTION_ACCESS_VIOLATION ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    r.tid = GetCurrentThreadId();
    r.count = 1;
    uint32_t regs[8] = {c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp};
    memcpy(r.regs, regs, sizeof regs);
    const uint32_t* sp = (const uint32_t*)c->Esp;
    // BUG-1028: the 12 dwords were copied after a check of esp's page only: with esp near the end of its region (an
    // off-stack fault into a heap block, BUG-0956) the copy read past it and faulted inside this handler; that second
    // fault was ignored (SK_TF_IN_EXC) and the first one never recorded. Now the fault is recorded first and the reads
    // stay inside the readable region. `kit.fix vehbounds 0`: as before.
    bool vb = fixed(g_fix_vehbounds);
    if (vb) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_last_er = *ep->ExceptionRecord;
        g_last_ctx = *c;
        g_last_tid = r.tid;
        g_last_t = now_seconds();
    }
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT &&
        (!vb || !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))) {
        uintptr_t left = (uintptr_t)mbi.BaseAddress + mbi.RegionSize - (uintptr_t)sp;
        int words = vb ? (int)std::min<uintptr_t>(12, left / 4) : 12;
        for (int i = 0; i < words; i++)
            r.stack[i] = sp[i];
        // the call chain (roughly): return addresses within 2 KB of the stack, same committed region
        uintptr_t end_addr = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        int n = 0, m = 0;
        for (int i = 0; i < 512 && (n < 10 || m < 8); i++) {
            uintptr_t qa = (uintptr_t)sp + (uintptr_t)i * sizeof(uint32_t);
            if (qa < (uintptr_t)sp || qa > end_addr || end_addr - qa < sizeof(uint32_t))
                break;
            uint32_t val = 0;
            memcpy(&val, (const void*)qa, sizeof val);
            if (exe_return_address(val)) {
                if (n < 10)
                    r.rets[n++] = val;
            } else if (m < 8 && module_return_address(val))
                r.mrets[m++] = val;
        }
    }
    bool seen = false; // a place seen before, or the 64 places full: not logged again
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!vb) {
            g_last_er = *ep->ExceptionRecord;
            g_last_ctx = *c;
            g_last_tid = r.tid;
            g_last_t = now_seconds();
        }
        for (auto& x : g_recs)
            if (x.code == code && x.eip == eip) {
                x.count++;
                seen = true;
                break;
            }
        if (!seen && g_recs.size() >= 64)
            seen = true;
        if (!seen)
            g_recs.push_back(r); // the name is filled in below
    }
    if (seen) {
        // KIT-13 (BUG-1520): the dedup and the cap returned before the off-stack check below: after 64 distinct fault
        // places in one run (the game's caught faults, IsBadReadPtr probes) a fault Wine cannot dispatch (BUG-0956) got
        // no crash report and no real stack. `kit.fix offstackcap 0`: 0.7.16.1
        if (fixed(g_fix_offstackcap))
            offstack_check(code, c, ep);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    r.where = symbols_reverse(eip);
    if (r.where.empty()) {
        HMODULE m = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCWSTR)eip, &m) && m) {
            std::wstring s = module_path(m); // BUG-1033
            if (s.empty())
                s = L"?";
            char off[32];
            snprintf(off, sizeof off, "+0x%X", (unsigned)(eip - (uintptr_t)m));
            r.where = narrow(s.substr(s.find_last_of(L"\\/") + 1)) + off;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& x : g_recs)
            if (x.code == code && x.eip == eip && x.where.empty())
                x.where = r.where;
    }
    std::string mod;
    if (g_mod_fault_state.load(std::memory_order_acquire) == 0 && in_our_code(eip, mod)) {
        int expected = 0;
        if (g_mod_fault_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
            snprintf(g_mod_fault_text, sizeof g_mod_fault_text, "0x%08X %s", (unsigned)eip, r.where.c_str());
            g_mod_fault_state.store(2, std::memory_order_release);
        }
    }
    // logging takes the log mutex only (and drops the lines when this thread already holds it)
    logf(&g_kit_mod, SK_ERROR,
         "exception 0x%08lX at 0x%08X %s (data 0x%08X) tid=%lu eax=%08X ebx=%08X ecx=%08X edx=%08X "
         "esi=%08X edi=%08X ebp=%08X esp=%08X",
         code, (unsigned)eip, r.where.c_str(), (unsigned)r.addr, r.tid, regs[0], regs[1], regs[2],
         regs[3], regs[4], regs[5], regs[6], regs[7]);
    if (r.rets[0])
        logf(&g_kit_mod, SK_ERROR, "  calls: %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X", r.rets[0], r.rets[1],
             r.rets[2], r.rets[3], r.rets[4], r.rets[5], r.rets[6], r.rets[7], r.rets[8], r.rets[9]);
    if (r.rets[0]) { // the same chain with names (the exe's symbols)
        std::string named;
        for (int i = 0; i < 6 && r.rets[i]; i++) {
            std::string n = symbols_reverse(r.rets[i]);
            named += (i ? " < " : "") + (n.empty() ? std::string("?") : n);
        }
        logf(&g_kit_mod, SK_ERROR, "  called from: %s", named.c_str());
    }
    if (r.mrets[0]) { // BUG-0977: return addresses into other modules (module+offset), innermost first
        std::string ms;
        for (int i = 0; i < 8 && r.mrets[i]; i++) {
            HMODULE hm = nullptr;
            char one[80];
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)(uintptr_t)r.mrets[i], &hm) && hm) {
                std::wstring w = module_path(hm); // BUG-1033
                if (w.empty())
                    w = L"?";
                snprintf(one, sizeof one, " %s+0x%X", narrow(w.substr(w.find_last_of(L"\\/") + 1)).c_str(),
                         (unsigned)(r.mrets[i] - (uintptr_t)hm));
            } else
                snprintf(one, sizeof one, " %08X", (unsigned)r.mrets[i]);
            ms += one;
        }
        logf(&g_kit_mod, SK_ERROR, "  module calls:%s", ms.c_str());
    }
    offstack_check(code, c, ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

// kit.test excfault: a fault while this thread holds the exception logger's lock (BUG-0115)
void exceptions_fault_test()
{
    volatile uint8_t* page = (volatile uint8_t*)test_fault_page();
    ThreadFlag tf(SK_TF_IN_EXC);
    std::lock_guard<std::mutex> lk(g_mu);
    page[0] = 1;
}

// ---- kit.test.vehedge (BUG-1028): a fault whose esp is 8 bytes below the end of its stack's committed region ----
// A thread of its own gets a stack in a block of ours (the TIB's limits point at it, so the fault is dispatched as
// usual): 192 KB committed, then reserved pages. It moves esp to 8 bytes below the committed end and reads address
// 0x10. A last vectored handler sends the thread back to its own stack (also from a second fault inside the fault
// logger). Recorded: the fault logger's last fault is this one.
} // namespace sk
extern "C" uintptr_t sk_edge_saved_sp;
uintptr_t sk_edge_saved_sp;
extern "C" void sk_edge_fault(uintptr_t new_sp);
extern "C" char sk_edge_fault_at[], sk_edge_resume[];
asm(".text\n"
    ".globl _sk_edge_fault\n"
    "_sk_edge_fault:\n"
    "  pushl %ebp\n"
    "  pushl %ebx\n"
    "  pushl %esi\n"
    "  pushl %edi\n"
    "  movl 20(%esp), %eax\n"
    "  movl %esp, _sk_edge_saved_sp\n"
    "  movl %eax, %esp\n"
    ".globl _sk_edge_fault_at\n"
    "_sk_edge_fault_at:\n"
    "  movl 0x10, %eax\n"
    ".globl _sk_edge_resume\n"
    "_sk_edge_resume:\n"
    "  movl _sk_edge_saved_sp, %esp\n"
    "  popl %edi\n"
    "  popl %esi\n"
    "  popl %ebx\n"
    "  popl %ebp\n"
    "  ret\n");
namespace sk {

static volatile DWORD g_edge_tid;
static uint8_t* g_edge_block;
static constexpr size_t kEdgeCommit = 192 * 1024, kEdgeReserve = 256 * 1024;
static volatile LONG g_edge_faults, g_edge_nested; // nested: a fault elsewhere (inside the fault logger)

static LONG CALLBACK edge_handler(EXCEPTION_POINTERS* ep)
{
    if (!g_edge_tid || GetCurrentThreadId() != g_edge_tid)
        return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&g_edge_faults);
    if ((uintptr_t)ep->ExceptionRecord->ExceptionAddress != (uintptr_t)sk_edge_fault_at)
        InterlockedIncrement(&g_edge_nested);
    ep->ContextRecord->Eip = (DWORD)(uintptr_t)sk_edge_resume;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static DWORD WINAPI edge_thread(void*)
{
    g_edge_tid = GetCurrentThreadId();
    auto* tib = (NT_TIB*)NtCurrentTeb();
    void *base = tib->StackBase, *limit = tib->StackLimit;
    tib->StackBase = g_edge_block + kEdgeCommit;
    tib->StackLimit = g_edge_block;
    sk_edge_fault((uintptr_t)(g_edge_block + kEdgeCommit - 8));
    tib->StackBase = base;
    tib->StackLimit = limit;
    return 0;
}

std::string exceptions_edge_test()
{
    static bool installed;
    if (!g_edge_block) {
        g_edge_block = (uint8_t*)VirtualAlloc(nullptr, kEdgeReserve, MEM_RESERVE, PAGE_NOACCESS);
        if (!g_edge_block || !VirtualAlloc(g_edge_block, kEdgeCommit, MEM_COMMIT, PAGE_READWRITE))
            return "no memory for the test stack";
    }
    if (!installed) {
        AddVectoredExceptionHandler(0, edge_handler);
        installed = true;
    }
    g_edge_faults = 0;
    g_edge_nested = 0;
    DWORD tid = 0;
    HANDLE t = CreateThread(nullptr, 0, edge_thread, nullptr, 0, &tid);
    if (!t)
        return "no thread";
    bool ended = WaitForSingleObject(t, 10000) == WAIT_OBJECT_0;
    CloseHandle(t);
    g_edge_tid = 0;
    bool recorded;
    {
        ThreadFlag tf(SK_TF_IN_EXC);
        std::lock_guard<std::mutex> lk(g_mu);
        recorded = g_last_tid == tid && (uintptr_t)g_last_er.ExceptionAddress == (uintptr_t)sk_edge_fault_at;
    }
    char b[200];
    snprintf(b, sizeof b, "vehedge: recorded=%d faults=%ld nested=%ld ended=%d at=%08X vehbounds=%d",
             recorded ? 1 : 0, (long)g_edge_faults, (long)g_edge_nested, ended ? 1 : 0, (unsigned)(uintptr_t)sk_edge_fault_at, fixed(g_fix_vehbounds) ? 1 : 0);
    return b;
}

// BUG-0676: a fault the game's handler catches lets the game go on; when the same place faults in every frame (the
// galaxy menu's exit cut off half-way: 22939 faults at 0xE01323 in 5 min, no crash, no report, a guest stuck in the
// menu) the log had one line at the first fault and nothing after it. Every 10 s the counts are compared: 300 more of
// one fault is a storm: one ERR line per place and one report per run. `kit.fix faultstorm 0`: nothing (0.3.12).
static const uint32_t kStormFaults = 300;
static const double kStormWindow = 10.0;
static void storm_check()
{
    static double since = -1;
    double now = now_seconds();
    if (since < 0)
        since = now;
    if (now - since < kStormWindow)
        return;
    double span = now - since;
    since = now;
    char text[320] = "";
    {
        ThreadFlag tf(SK_TF_IN_EXC);
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& r : g_recs) {
            uint32_t n = r.count - r.mark;
            r.mark = r.count;
            if (r.storm || n < kStormFaults || text[0]) // one per check; another one at the next
                continue;
            r.storm = true;
            snprintf(text, sizeof text, "fault storm: 0x%08lX at 0x%08X %s (data 0x%08X) %u times in %.0f s (%u in all, "
                     "%u faults of every kind): the game's handler catches it and the game cannot get past it",
                     r.code, (unsigned)r.eip, r.where.c_str(), (unsigned)r.addr, n, span, r.count, g_total.load());
        }
    }
    if (!text[0])
        return;
    logf(&g_kit_mod, SK_ERROR, "%s (BUG-0676)", text);
    diag_storm_report(text);
}

void exceptions_pump()
{
    if (fixed(g_fix_faultstorm))
        storm_check();
    if (g_mod_fault_state.load(std::memory_order_acquire) != 2)
        return;
    char t[256];
    memcpy(t, g_mod_fault_text, sizeof t);
    t[sizeof(t) - 1] = '\0';
    g_mod_fault_state.store(0, std::memory_order_release);
    logf(&g_kit_mod, SK_WARN, "a fault in SporeKit / mod code was caught: %s (the mods are told)", t);
    fire(SK_EV_FAULT, t);
}

void exceptions_install()
{
    AddVectoredExceptionHandler(1, veh);
}

std::string exceptions_report()
{
    ThreadFlag tf(SK_TF_IN_EXC);
    std::lock_guard<std::mutex> lk(g_mu);
    std::string s = "total faults: " + std::to_string(g_total.load()) + "\n";
    if (g_so_ready.load(std::memory_order_acquire)) {
        char b[160];
        snprintf(b, sizeof b, "0xC00000FD stack overflow at 0x%08X tid=%lu%s esp=%08X\n", (unsigned)g_so_ctx.Eip,
                 g_so_tid, g_so_tid == main_thread_id() ? " (main)" : "", (unsigned)g_so_ctx.Esp);
        s += b;
    }
    for (auto& r : g_recs) {
        char b[512];
        snprintf(b, sizeof b, "0x%08lX x%u at 0x%08X %s data=0x%08X tid=%lu%s\n  stack:", r.code, r.count,
                 (unsigned)r.eip, r.where.c_str(), (unsigned)r.addr, r.tid, r.tid == main_thread_id() ? " (main)" : "");
        s += b;
        for (int i = 0; i < 12; i++) {
            snprintf(b, sizeof b, " %08X", r.stack[i]);
            s += b;
        }
        if (r.rets[0]) {
            s += "\n  calls:";
            for (int i = 0; i < 10 && r.rets[i]; i++) {
                snprintf(b, sizeof b, " %08X", r.rets[i]);
                s += b;
            }
        }
        s += "\n";
    }
    return s;
}

void exceptions_clear()
{
    ThreadFlag tf(SK_TF_IN_EXC);
    std::lock_guard<std::mutex> lk(g_mu);
    g_recs.clear();
    g_total = 0;
}

} // namespace sk
