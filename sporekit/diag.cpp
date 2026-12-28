// Diagnostics for players' bug reports (docs/02-modkit.md 2.7):
//  - the environment: SporeKit / game build, Windows or Wine, memory (Spore is a 32-bit game: its
//    address space is the usual limit), the exe's large-address flag (4GB patch), the GPU, other
//    DLLs that hook the game (overlays, wrappers, ModAPI)
//  - a crash report when the game dies of an exception nobody handles: logs/crash-<time>.txt
//    (exception, registers, the call chain with symbol names, every module, the last 300 log lines,
//    the first-chance faults, the mods' own state) and a minidump crash-<time>.dmp next to it
//  - a report on request (console `report`, the co-op window): the same without the exception
//  - ExitProcess is logged (a game that closes itself leaves its exit code in the log)
#include "core.h"
#include "inifile.h"
#include "../updater/pending.h"

#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>

namespace sk {

// ---------------- the game build ----------------
static std::string build_name_str()
{
    std::string b = symbols_build(), e = exe_sha256();
    if (*unsupported_build_text())
        return "GOG 2016 (not supported: co-op off)";
    if (b.rfind("dc04aee5", 0) == 0)
        return e.rfind("dc04aee5", 0) == 0   ? "GOG 2024"
               : e.rfind("3010a413", 0) == 0 ? "Steam (the GOG 2024 code)"
                                             : "the GOG 2024 code (" + e.substr(0, 8) + ")";
    if (symbols_pending())
        return "a packed exe (waiting for its code)";
    return "unknown build " + e.substr(0, 8) + " (co-op off)";
}

static std::mutex g_build_name_mu;
static std::vector<std::unique_ptr<std::string>> g_build_name_pool;
static std::atomic<const char*> g_build_name_cached{"unknown build"};

const char* build_name()
{
    std::string s = build_name_str();
    if (g_build_name_mu.try_lock()) {
        const char* out = nullptr;
        for (auto& p : g_build_name_pool) {
            if (*p == s) {
                out = p->c_str();
                break;
            }
        }
        if (!out) {
            g_build_name_pool.push_back(std::make_unique<std::string>(std::move(s)));
            out = g_build_name_pool.back()->c_str();
        }
        g_build_name_cached.store(out, std::memory_order_release);
        g_build_name_mu.unlock();
        return out;
    }
    return g_build_name_cached.load(std::memory_order_acquire);
}

// ---------------- the environment ----------------
static std::string os_text()
{
    char b[256];
    typedef LONG(WINAPI * RtlGetVersion_t)(OSVERSIONINFOW*);
    typedef const char*(CDECL * wine_get_version_t)();
    typedef void(CDECL * wine_get_host_version_t)(const char**, const char**);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    if (auto f = nt ? (RtlGetVersion_t)(void*)GetProcAddress(nt, "RtlGetVersion") : nullptr)
        f(&v);
    auto wv = nt ? (wine_get_version_t)(void*)GetProcAddress(nt, "wine_get_version") : nullptr;
    if (wv) {
        const char *sys = "?", *rel = "?";
        if (auto hv = (wine_get_host_version_t)(void*)GetProcAddress(nt, "wine_get_host_version"))
            hv(&sys, &rel);
        snprintf(b, sizeof b, "Wine %s on %s %s (Windows %lu.%lu.%lu emulated)", wv(), sys, rel, v.dwMajorVersion,
                 v.dwMinorVersion, v.dwBuildNumber);
    } else
        snprintf(b, sizeof b, "Windows %lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    return b;
}

static std::string memory_text()
{
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    auto* base = (uint8_t*)GetModuleHandleW(nullptr);
    auto* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    bool laa = (nt->FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0;
    char b[256];
    snprintf(b, sizeof b, "RAM %llu MB (%llu free), game address space %llu of %llu MB used, large-address flag %s",
             m.ullTotalPhys >> 20, m.ullAvailPhys >> 20, (m.ullTotalVirtual - m.ullAvailVirtual) >> 20,
             m.ullTotalVirtual >> 20, laa ? "on (4GB patch)" : "off");
    return b;
}

static std::mutex g_gpu_mu;
static std::string g_gpu; // read once on the main thread (a report from another thread must not call D3D)

static std::string gpu_cached()
{
    std::unique_lock<std::mutex> lk(g_gpu_mu, std::try_to_lock);
    if (!lk.owns_lock() || g_gpu.empty())
        return "GPU: not read yet";
    return g_gpu;
}

static std::string gpu_text()
{
    {
        std::lock_guard<std::mutex> lk(g_gpu_mu);
        if (!g_gpu.empty())
            return g_gpu;
    }
    auto* dev = (IDirect3DDevice9*)d3d_device();
    if (!dev)
        return "GPU: no device yet";
    IDirect3D9* d3d = nullptr;
    D3DADAPTER_IDENTIFIER9 id{};
    if (FAILED(dev->GetDirect3D(&d3d)) || !d3d)
        return "GPU: ?";
    HRESULT hr = d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id);
    d3d->Release();
    if (FAILED(hr))
        return "GPU: ?";
    int w = 0, h = 0;
    screen_size(&w, &h);
    char b[512];
    snprintf(b, sizeof b, "GPU %s (driver %s %u.%u.%u.%u), %dx%d", id.Description, id.Driver,
             HIWORD(id.DriverVersion.HighPart), LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart),
             LOWORD(id.DriverVersion.LowPart), w, h);
    if (GetCurrentThreadId() == main_thread_id()) {
        std::lock_guard<std::mutex> lk(g_gpu_mu);
        g_gpu = b;
    }
    return b;
}

struct Module {
    std::string name, path;
    uintptr_t base;
    uint32_t size;
};
static std::vector<Module> modules()
{
    std::vector<Module> v;
    typedef BOOL(WINAPI * Enum_t)(HANDLE, HMODULE*, DWORD, LPDWORD);
    typedef BOOL(WINAPI * Info_t)(HANDLE, HMODULE, void*, DWORD);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    auto en = (Enum_t)(void*)GetProcAddress(k, "K32EnumProcessModules");
    auto inf = (Info_t)(void*)GetProcAddress(k, "K32GetModuleInformation");
    if (!en || !inf)
        return v;
    HMODULE mods[512];
    DWORD need = 0;
    if (!en(GetCurrentProcess(), mods, sizeof mods, &need))
        return v;
    for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 512; i++) {
        std::wstring p = module_path(mods[i]); // BUG-1033: "" for a module unloaded meanwhile
        if (p.empty())
            continue;
        struct {
            void* base;
            DWORD size;
            void* entry;
        } mi{};
        inf(GetCurrentProcess(), mods[i], &mi, sizeof mi);
        std::string path = narrow(p);
        v.push_back({path.substr(path.find_last_of("\\/") + 1), path, (uintptr_t)mi.base, (uint32_t)mi.size});
    }
    return v;
}

static std::string lower(std::string s)
{
    for (auto& c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

// DLLs of other programs that hook the game (the usual suspects of crashes and lost frames)
std::string foreign_hooks()
{
    static const struct {
        const char* dll;
        const char* what;
    } known[] = {{"gameoverlayrenderer", "Steam overlay"},  {"discordhook", "Discord overlay"},
                 {"discord_hook", "Discord overlay"},       {"rtsshooks", "RivaTuner / MSI Afterburner"},
                 {"nvspcap", "NVIDIA overlay"},             {"igo32", "EA / Origin overlay"},
                 {"reshade", "ReShade"},                    {"dgvoodoo", "dgVoodoo"},
                 {"modapi", "Spore ModAPI"},                {"sporemodapi", "Spore ModAPI"},
                 {"fraps", "Fraps"},                        {"obs-", "OBS capture"},
                 {"graphics-hook", "OBS capture"}};
    std::string out;
    std::string game = lower(narrow(game_dir()));
    for (auto& m : modules()) {
        std::string n = lower(m.name), p = lower(m.path);
        for (auto& k : known)
            if (n.find(k.dll) != std::string::npos && out.find(k.what) == std::string::npos)
                out += std::string(out.empty() ? "" : ", ") + k.what;
        // a d3d9 / dxgi / dinput8 from the game folder: a wrapper (DXVK, ReShade, dgVoodoo, ...)
        if ((n == "d3d9.dll" || n == "dxgi.dll" || n == "dinput8.dll" || n == "d3d11.dll") &&
            p.rfind(game, 0) == 0)
            out += std::string(out.empty() ? "" : ", ") + m.name + " from the game folder";
    }
    return out.empty() ? "none found" : out;
}

std::string diag_env()
{
    std::string s;
    s += "SporeKit " SK_VERSION ", game " + build_name_str() + " (exe " + exe_sha256().substr(0, 16) +
         "), frames from " + frame_source() + "\n";
    s += os_text() + "\n";
    // which game wrote it (BUG-0249: the lab tells a test game on lane 1 from the owner's own Spore);
    // only a flag for the profile, never its name, no path
    s += "run: instance " + std::to_string(instance_id()) + ", profile " +
         (wcsstr(GetCommandLineW(), L"-sporekit-profile:") ? "set" : "own") + ", pid " +
         std::to_string(GetCurrentProcessId()) + "\n";
    s += memory_text() + "\n";
    s += gpu_cached() + "\n";
    std::string fh = foreign_hooks();
    s += "other hooks: " + fh + "\n";
    // BUG-0782: crashes at start reported with RivaTuner / MSI Afterburner running: the report says what to try
    if (fh.find("RivaTuner") != std::string::npos)
        s += "advice: RivaTuner Statistics Server (MSI Afterburner) hooks the game's Direct3D like SporeKit. If Spore "
             "crashes at start, give SporeApp.exe a profile in RivaTuner with \"Application detection level\" None "
             "(or close RivaTuner and Afterburner) and try again (docs/INSTALL.md#install-rtss)\n";
    // BUG-1022: off the main thread (the watchdog, the crash report thread, a fault storm on a worker) no call into
    // the game's mode manager and no walk of the mod list: the mode the main thread cached, the mods line kept by
    // mods.cpp. `kit.fix reportsafe 0`: as before.
    bool off_main = fixed(g_fix_reportsafe) && GetCurrentThreadId() != main_thread_id();
    s += "game mode: " + std::string(game_mode_name(off_main ? game_mode_cached() : game_mode_id())) + ", frame " +
         std::to_string(frame_index()) + ", up " + std::to_string((int)now_seconds()) + " s\n";
    std::string mods;
    if (off_main)
        mods = mods_line();
    else
        for (SkMod* m : mods_list())
            mods += m->name + (m->info && m->info->version ? std::string(" ") + m->info->version : "") + "  ";
    s += "mods: " + (mods.empty() ? std::string("none") : mods) + "\n";
    return s;
}

// ---------------- the mods' own state for reports ----------------
struct Ctx {
    SkMod* mod;
    const char* (*fn)(void*);
    void* user;
};
static std::mutex g_ctx_mu;
static std::vector<Ctx> g_ctx;

void diag_context(SkMod* mod, const char* (*fn)(void*), void* user)
{
    std::lock_guard<std::mutex> lk(g_ctx_mu);
    for (auto it = g_ctx.begin(); it != g_ctx.end();)
        it = it->mod == mod ? g_ctx.erase(it) : std::next(it);
    if (fn)
        g_ctx.push_back({mod, fn, user});
}

void diag_context_remove(SkMod* mod) { diag_context(mod, nullptr, nullptr); }

// a block at the top of reports (a mod's session summary), per mod
static std::vector<std::pair<SkMod*, std::string>> g_headlines; // under g_ctx_mu

void diag_headline(SkMod* mod, const char* text)
{
    std::lock_guard<std::mutex> lk(g_ctx_mu);
    for (auto it = g_headlines.begin(); it != g_headlines.end();)
        it = it->first == mod ? g_headlines.erase(it) : std::next(it);
    if (text && *text)
        g_headlines.push_back({mod, text});
}

std::string diag_headline_text()
{
    std::lock_guard<std::mutex> lk(g_ctx_mu);
    std::string s;
    for (auto& [m, t] : g_headlines)
        s += t + (t.empty() || t.back() == '\n' ? "" : "\n");
    return s;
}

// ---------------- reports ----------------
static std::string where(uintptr_t a)
{
    std::string s = symbols_reverse(a);
    if (!s.empty())
        return "SporeApp.exe " + s;
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)a, &m) &&
        m) {
        std::string p = narrow(module_path(m)); // BUG-1033
        if (p.empty())
            p = "?";
        char off[24];
        snprintf(off, sizeof off, "+0x%X", (unsigned)(a - (uintptr_t)m));
        return p.substr(p.find_last_of("\\/") + 1) + off;
    }
    return "?";
}

static bool readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD))
        return false;
    DWORD pr = mbi.Protect & 0xFF;
    if (pr != PAGE_READONLY && pr != PAGE_READWRITE && pr != PAGE_WRITECOPY &&
        pr != PAGE_EXECUTE_READ && pr != PAGE_EXECUTE_READWRITE && pr != PAGE_EXECUTE_WRITECOPY)
        return false;
    uintptr_t a = (uintptr_t)p;
    uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    return a >= (uintptr_t)mbi.BaseAddress && a <= end && end - a >= n;
}

// executable code of a loaded module just before v: a likely return address
static bool code_return(uint32_t v)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (v < 0x10000 || !VirtualQuery((void*)(uintptr_t)v, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        mbi.Type != MEM_IMAGE || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        !(mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    const uint8_t* c = (const uint8_t*)(uintptr_t)v;
    if (!readable(c - 7, 7))
        return false;
    return c[-5] == 0xE8 || (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10) || (c[-2] == 0xFF && (c[-1] & 0xF8) == 0xD0) ||
           (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10);
}

static std::string stamp()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[32];
    snprintf(b, sizeof b, "%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}

static const char* code_name(DWORD c)
{
    switch (c) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case 0xC0000409: return "stack buffer overrun / fast fail";
    case 0xC0000374: return "heap corruption";
    case 0xE06D7363: return "C++ exception";
    case 0x80000003: return "breakpoint";
    default: return "exception";
    }
}

static std::wstring logs_dir() { return mods_dirw() + L"\\logs"; }

std::string diag_logs_dir() { return narrow(logs_dir()); }

static void write_text(const std::wstring& path, const std::string& s)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD w = 0;
    WriteFile(f, s.data(), (DWORD)s.size(), &w, nullptr);
    CloseHandle(f);
}

// Preloaded in diag_install() so write_minidump() never calls LoadLibraryW (Loader Lock) during a crash.
typedef BOOL(WINAPI* MiniDumpWriteDump_t)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
static HMODULE g_dbghelp = nullptr;
static MiniDumpWriteDump_t g_minidump_fn = nullptr;
static std::mutex g_minidump_mu;

// tid: the thread that faulted (the crash report is written by a thread of its own)
static bool write_minidump(const wchar_t* path, EXCEPTION_POINTERS* ep, DWORD tid)
{
    MiniDumpWriteDump_t dump = g_minidump_fn;
    if (!dump || !path || !*path)
        return false;
    std::lock_guard<std::mutex> lk(g_minidump_mu);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    struct {
        DWORD tid;
        EXCEPTION_POINTERS* ep;
        BOOL client;
    } info{tid, ep, FALSE};
    // MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory: small, with the stacks' targets
    BOOL ok = dump(GetCurrentProcess(), GetCurrentProcessId(), f, 0x40 | 0x10, ep ? &info : nullptr, nullptr, nullptr);
    CloseHandle(f);
    if (!ok)
        DeleteFileW(path);
    return ok != FALSE;
}

static std::string report_base(bool crash)
{
    return std::string(crash ? "crash" : "report") + "-" + stamp() +
           (instance_id() > 1 ? "-i" + std::to_string(instance_id()) : "");
}

static std::string diag_write_report_as(const std::string& base, const char* reason, EXCEPTION_POINTERS* ep,
                                        bool dump = true, DWORD fault_tid = 0);
// > 0 while a crash, hang or exit report is written (report_step): no screenshot of that moment
static std::atomic<int> g_in_problem_report{0};

std::string diag_write_report(const char* reason, EXCEPTION_POINTERS* ep, DWORD fault_tid)
{
    return diag_write_report_as(report_base(ep != nullptr), reason, ep, true, fault_tid);
}

// BUG-0248: the report is written by a thread of its own (or the exiting thread): the exception line
// names the thread that faulted. 0 / kit.fix crashtid 0: the current thread, as before
static DWORD fault_thread(DWORD fault_tid) { return fault_tid && fixed(g_fix_crashtid) ? fault_tid : GetCurrentThreadId(); }

static std::string diag_write_report_as(const std::string& base, const char* reason, EXCEPTION_POINTERS* ep, bool dump,
                                        DWORD fault_tid)
{
    std::string kind = ep ? "crash" : "report";
    CreateDirectoryW(logs_dir().c_str(), nullptr);
    std::wstring txt = logs_dir() + L"\\" + widen(base) + L".txt";
    std::string s;
    s += "SporeCoop " + kind + " " + stamp() + (reason && *reason ? std::string(" (") + reason + ")" : "") + "\n";
    // one file for the player to send: the archive holds this report and its .dmp (docs/REPORTING.md)
    s += "Please send the file SporeCoop-report-<date-time>.zip from this folder (it holds this report and the .dmp)\n";
    s += "with an issue; send this file and the .dmp next to it only if there is no such .zip:\n";
    s += "https://github.com/WoodyWizard/SporeCoop/issues\n\n";
    if (std::string h = diag_headline_text(); !h.empty())
        s += "== Summary\n" + h + "\n";
    s += "== Environment\n" + diag_env() + diag_files_text() + "\n";
    if (ep && ep->ExceptionRecord && ep->ContextRecord) {
        EXCEPTION_RECORD* er = ep->ExceptionRecord;
        CONTEXT* c = ep->ContextRecord;
        char b[512];
        s += "== Exception\n";
        DWORD ft = fault_thread(fault_tid);
        snprintf(b, sizeof b, "0x%08lX %s at 0x%08X %s (thread %lu%s)\n", er->ExceptionCode,
                 code_name(er->ExceptionCode), (unsigned)c->Eip, where(c->Eip).c_str(), ft,
                 ft == main_thread_id() ? ", the game's main thread" : "");
        s += b;
        if (ft != GetCurrentThreadId()) {
            snprintf(b, sizeof b, "report written by thread %lu\n", GetCurrentThreadId());
            s += b;
        }
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
            snprintf(b, sizeof b, "%s of address 0x%08X\n",
                     er->ExceptionInformation[0] == 0 ? "read" : er->ExceptionInformation[0] == 1 ? "write" : "execute",
                     (unsigned)er->ExceptionInformation[1]);
            s += b;
        }
        snprintf(b, sizeof b, "eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX ebp=%08lX esp=%08lX\n\n",
                 c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
        s += b;
        s += "== Call chain (frame pointers, then return addresses found on the stack)\n";
        uintptr_t fp = c->Ebp;
        for (int i = 0; i < 24 && readable((void*)fp, 8); i++) {
            uintptr_t ret = ((uintptr_t*)fp)[1], next = ((uintptr_t*)fp)[0];
            if (!ret)
                break;
            snprintf(b, sizeof b, "  %08X %s\n", (unsigned)ret, where(ret).c_str());
            s += b;
            if (next <= fp)
                break;
            fp = next;
        }
        s += "  -- stack scan:\n";
        const uint32_t* sp = (const uint32_t*)(uintptr_t)c->Esp;
        int n = 0;
        for (int i = 0; i < 2048 && n < 40 && readable(sp + i, 4); i++)
            if (code_return(sp[i])) {
                snprintf(b, sizeof b, "  [esp+%03X] %08X %s\n", i * 4, sp[i], where(sp[i]).c_str());
                s += b;
                n++;
            }
        s += "\n";
    }
    {
        std::lock_guard<std::mutex> lk(g_ctx_mu);
        for (auto& c : g_ctx) {
            const char* t = c.fn ? c.fn(c.user) : nullptr;
            s += "== " + c.mod->name + "\n" + (t ? t : "") + "\n";
        }
    }
    s += "== Faults caught before (first chance; most are harmless and handled by the game)\n" +
         exceptions_report() + "\n";
    s += "== Modules\n";
    for (auto& m : modules()) {
        char b[600];
        snprintf(b, sizeof b, "  %08X %8X %s\n", (unsigned)m.base, m.size, m.path.c_str());
        s += b;
    }
    s += "\n";
    // the screenshots of the marks (reportshot.cpp); a crash or hang report, written outside the frame
    // (another thread, or a main thread stopped somewhere), never takes one of its own
    try {
        s += report_shots_text(ep != nullptr || g_in_problem_report.load() > 0);
    } catch (...) {
    }
    s += "== The last log lines\n";
    for (auto& l : log_tail(300))
        s += l + "\n";
    write_text(txt, mask_paths(s)); // no private path in full (the module list, a mod's state)
    if (ep && dump) {
        // the fault's thread when it still exists (the exit report runs on the exiting thread)
        DWORD dt = GetCurrentThreadId();
        if (fault_tid && fixed(g_fix_crashtid))
            if (HANDLE th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, fault_tid)) {
                CloseHandle(th);
                dt = fault_tid;
            }
        std::wstring dmp_path = logs_dir() + L"\\" + widen(base) + L".dmp";
        write_minidump(dmp_path.c_str(), ep, dt);
    }
    return narrow(txt);
}

// ---------------- the archive for a bug report ----------------
// One file a player can send: SporeCoop-report-<time>.zip in mods\logs with a fresh report, the
// current logs (every instance), the newest crash reports with their minidumps, the newest hang /
// problem reports, the logs of the previous runs and the mod settings (the last joined address is
// hidden). About 24 MB at most (GitHub takes 25 MB attachments): the older files go first.
static constexpr size_t kBundleMax = 24u << 20, kLogCap = 8u << 20;

static std::vector<std::wstring> files_in(const std::wstring& dir, const wchar_t* pattern)
{
    std::vector<std::wstring> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return v;
    do
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            v.push_back(fd.cFileName);
    while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end()); // names carry the time: oldest first
    return v;
}

// Sort by ftLastWriteTime ascending (oldest first) for files whose names embed PIDs rather than timestamps.
static std::vector<std::wstring> files_in_by_mtime(const std::wstring& dir, const wchar_t* pattern)
{
    struct Entry {
        uint64_t mtime;
        std::wstring name;
    };
    std::vector<Entry> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            uint64_t mt = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            v.push_back({mt, fd.cFileName});
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) {
        return a.mtime != b.mtime ? a.mtime < b.mtime : a.name < b.name;
    });
    std::vector<std::wstring> out;
    out.reserve(v.size());
    for (auto& e : v)
        out.push_back(std::move(e.name));
    return out;
}

// a settings file without the address of the last host joined (a friend's IP)
static std::vector<uint8_t> redacted_ini(const std::vector<uint8_t>& d)
{
    std::string s = skini::to_utf8_text(std::string(d.begin(), d.end())), out; // UTF-16 since BUG-0142
    // BUG-1791 (CORE-12): strip leading UTF-8 BOM on line 1 so key matching works on BOM-prefixed INI files
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    auto should_redact_key = [](const std::string& raw_key) {
        size_t a = 0, b = raw_key.size();
        while (a < b && (raw_key[a] == ' ' || raw_key[a] == '\t' || raw_key[a] == '\r' ||
                         raw_key[a] == '\v' || raw_key[a] == '\f'))
            a++;
        while (b > a && (raw_key[b - 1] == ' ' || raw_key[b - 1] == '\t' || raw_key[b - 1] == '\r' ||
                         raw_key[b - 1] == '\v' || raw_key[b - 1] == '\f'))
            b--;
        std::string k;
        k.reserve(b - a);
        for (size_t j = a; j < b; j++) {
            unsigned char c = (unsigned char)raw_key[j];
            k.push_back((char)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c));
        }
        if (k == "last_address" || k == "password")
            return true;
        if (k.size() > 6 && k.compare(0, 6, "server") == 0) {
            for (size_t j = 6; j < k.size(); j++)
                if (k[j] < '0' || k[j] > '9')
                    return false;
            return true;
        }
        return false;
    };
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find('\n', i);
        std::string line = s.substr(i, e == std::string::npos ? std::string::npos : e - i + 1);
        size_t eq = line.find('=');
        if (eq != std::string::npos && should_redact_key(line.substr(0, eq)))
            line = line.substr(0, eq + 1) + "(hidden in reports)\n";
        out += line;
        if (e == std::string::npos)
            break;
        i = e + 1;
    }
    out = mask_paths(out); // BUG-1124: a path in a setting (a save folder, a mod's path)
    return std::vector<uint8_t>(out.begin(), out.end());
}

// BUG-1124: the text files of an archive (logs, reports) without private paths, also those written by an older
// version or before the masks were right (logs of earlier runs); minidumps and screenshots stay as they are
static void masked_text(const std::string& name, std::vector<uint8_t>& d)
{
    auto ends = [&](const char* x) {
        size_t n = strlen(x);
        return name.size() >= n && name.compare(name.size() - n, n, x) == 0;
    };
    if (!ends(".log") && !ends(".txt"))
        return;
    std::string s(d.begin(), d.end()), m = mask_paths(s);
    if (m.size() != s.size() || m != s)
        d.assign(m.begin(), m.end());
}

// the archive of a problem the game had (a crash, a hang, a fault before the game ended): named in
// logs\last-problem.txt so the next start tells the player where it is
static void mark_problem(const std::string& zip, const char* what)
{
    write_text(logs_dir() + L"\\last-problem.txt", std::string(what) + "\n" + zip + "\n");
}

static std::string g_last_problem; // read at boot: "<what>\n<zip path>" of the previous run, or ""

// Only the newest files of each kind stay in mods\logs (BUG-0137): a crash on every start wrote a
// report, a minidump and an archive of up to 24 MB per start and nothing removed them. Names carry
// the time, so the name order is the age. The files named in last-problem.txt (this run's or the
// previous run's, which the player was told about) are never removed.
static constexpr size_t kKeepCrashes = 5, kKeepReports = 5, kKeepArchives = 3;

static std::wstring file_name_of(const std::string& path)
{
    std::wstring w = widen(path);
    size_t k = w.find_last_of(L"\\/");
    return k == std::wstring::npos ? w : w.substr(k + 1);
}

void diag_prune_logs()
{
    if (!fixed(g_fix_logprune))
        return;
    std::wstring dir = logs_dir();
    std::vector<std::wstring> keep;
    auto keep_lines = [&](const std::string& t) {
        size_t i = 0;
        while (i < t.size()) {
            size_t e = t.find('\n', i);
            std::string l = t.substr(i, e == std::string::npos ? std::string::npos : e - i);
            while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
                l.pop_back();
            if (!l.empty())
                keep.push_back(file_name_of(l));
            if (e == std::string::npos)
                break;
            i = e + 1;
        }
    };
    keep_lines(g_last_problem);
    std::vector<uint8_t> d;
    if (read_file_tail(dir + L"\\last-problem.txt", 4096, d))
        keep_lines(std::string(d.begin(), d.end()));
    int removed = 0;
    auto prune = [&](const wchar_t* pattern, size_t n) {
        std::vector<std::wstring> v = files_in(dir, pattern); // oldest first
        for (size_t i = 0; i + n < v.size(); i++) {
            bool kept = false;
            for (auto& k : keep)
                kept |= _wcsicmp(k.c_str(), v[i].c_str()) == 0;
            if (!kept && DeleteFileW((dir + L"\\" + v[i]).c_str()))
                removed++;
        }
    };
    prune(L"crash-*.txt", kKeepCrashes);
    prune(L"crash-*.dmp", kKeepCrashes);
    prune(L"report-*.txt", kKeepReports);
    prune(L"SporeCoop-report-*.zip", kKeepArchives);
    {
        // INF-09: prune stale fallback sporekit*.pid*.log files by mtime (skip our own PID log and live peers).
        std::wstring own_pid = L"sporekit" + (instance_id() > 1 ? L"." + std::to_wstring(instance_id()) : L"") +
                               L".pid" + std::to_wstring(GetCurrentProcessId()) + L".log";
        keep.push_back(own_pid);
        std::vector<std::wstring> pid_logs = files_in_by_mtime(dir, L"sporekit*.pid*.log"); // oldest first
        for (size_t i = 0; i + 2 < pid_logs.size(); i++) {
            bool kept = false;
            for (auto& k : keep)
                kept |= _wcsicmp(k.c_str(), pid_logs[i].c_str()) == 0;
            if (!kept && DeleteFileW((dir + L"\\" + pid_logs[i]).c_str()))
                removed++;
        }
    }
    if (fixed(g_fix_reportzip))
        prune(L"SporeCoop-report-*.zip.part", 0); // BUG-1521: a write the end of the game cut off
    if (removed)
        logf(&g_kit_mod, SK_INFO, "logs: %d old crash / report files removed (kept the newest %u crashes, %u reports, %u archives)",
             removed, (unsigned)kKeepCrashes, (unsigned)kKeepReports, (unsigned)kKeepArchives);
}

void diag_read_last_problem()
{
    std::vector<uint8_t> d;
    std::wstring m = logs_dir() + L"\\last-problem.txt";
    if (!read_file_tail(m, 4096, d) || d.empty())
        return;
    g_last_problem.assign(d.begin(), d.end());
    while (!g_last_problem.empty() && (g_last_problem.back() == '\n' || g_last_problem.back() == '\r'))
        g_last_problem.pop_back();
    DeleteFileW(m.c_str()); // told once
    logf(&g_kit_mod, SK_WARN, "the previous run had a problem: %s", g_last_problem.c_str());
}

const char* diag_last_problem() { return g_last_problem.c_str(); }

std::string diag_write_bundle(const char* reason) { return diag_write_bundle_with(reason, ""); }

// existing: a report already written (a crash report): it is the archive's report
// KIT-21 (BUG-1521): the archive is named by the second (SporeCoop-report-<stamp>.zip), and a crash builds it twice
// (before and after the minidump): when both builds fell into the same second the second one was written over the first
// in place (zip_write: CREATE_ALWAYS, the file deleted on a write error), so a failed or cut second write (the 15 s
// filter wait ending) lost the archive last-problem.txt names. On: the second archive of a second gets its own name
// (-2, -3, ...) and every archive is written to <name>.part and renamed when complete. `kit.fix reportzip 0`: 0.7.16.1.
// tests: crash.test zipfail2 (a crash whose second archive takes the first one's second and fails while writing)
static std::atomic<int> g_test_zipfail2{0};
static int g_test_zip_builds = 0;
static std::string g_test_zip_stamp;

std::string diag_write_bundle_with(const char* reason, const std::string& existing)
{
    std::string report = existing.empty() ? diag_write_report(reason, nullptr) : existing;
    try {
    std::wstring dir = logs_dir();
    std::vector<ZipEntry> z;
    size_t total = 0;
    std::vector<std::string> left_out;
    auto add = [&](const std::wstring& full, const std::string& name, size_t cap, bool optional) {
        if (optional && total >= kBundleMax) {
            left_out.push_back(name);
            return;
        }
        // INF-03: check file size against remaining kBundleMax BEFORE read_file_tail() resizes a large buffer.
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(full.c_str(), GetFileExInfoStandard, &fa))
            return;
        uint64_t fsz = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        uint64_t want = std::min<uint64_t>(fsz, cap);
        if (optional && want > kBundleMax - total) {
            left_out.push_back(name);
            return;
        }
        size_t read_cap = optional ? std::min(cap, kBundleMax - total) : cap;
        try {
            std::vector<uint8_t> d;
            if (!read_file_tail(full, read_cap, d))
                return;
            if (optional && d.size() > kBundleMax - total) {
                left_out.push_back(name);
                return;
            }
            masked_text(name, d); // BUG-1124
            if (optional && d.size() > kBundleMax - total) {
                left_out.push_back(name);
                return;
            }
            total += d.size();
            z.push_back({name, std::move(d)});
        } catch (const std::bad_alloc&) {
            if (optional)
                left_out.push_back(name);
        }
    };
    std::string stamp_now = stamp();
    bool fail_this = false; // tests (BUG-1521): the second archive of a crash.test zipfail2 crash
    if (g_test_zipfail2.load()) {
        if (g_test_zip_builds++ == 0)
            g_test_zip_stamp = stamp_now;
        else {
            stamp_now = g_test_zip_stamp; // the same second as the first one
            fail_this = true;
        }
    }
    std::string readme =
        "SporeCoop problem report " + stamp_now + "\n"
        "Please attach this .zip to an issue: https://github.com/WoodyWizard/SporeCoop/issues\n"
        "and say what you did when the problem happened.\n\n"
        "Inside:\n"
        "  report-*.txt      the latest co-op session summary, the game build, Windows / Wine, memory, graphics\n"
        "                    card, other overlays, mods and extra game files, the co-op session, faults,\n"
        "                    loaded modules, the last log lines\n"
        "  (maintainers: docs/REPORTING.md#reporting-support says where each answer is; tools/merge_logs.py lines up the logs\n"
        "   of all players by their session clock)\n"
        "  logs/             the logs of this run (sporekit.log; sporekit.N.log of other instances)\n"
        "  crashes/          crash reports and minidumps (.dmp: memory of the crashed game, no files of yours)\n"
        "  reports/          earlier reports (hangs, problems)\n"
        "  previous/         the logs of the last runs\n"
        "  shots/            screenshots of the game taken when a problem was marked (/bug, \"Report a problem\");\n"
        "                    off with [report] screenshot=0 in mods\\coop.ini\n"
        "  settings/         mods\\*.ini (your player name is in coop.ini; the last address you joined is hidden)\n";
    z.push_back({"README.txt", std::vector<uint8_t>(readme.begin(), readme.end())});
    std::wstring rep_w = widen(report);
    std::wstring rep_name = rep_w.substr(rep_w.find_last_of(L"\\/") + 1);
    add(rep_w, narrow(rep_name), kLogCap, false);
    std::wstring own_pid_log = L"sporekit" + (instance_id() > 1 ? L"." + std::to_wstring(instance_id()) : L"") +
                               L".pid" + std::to_wstring(GetCurrentProcessId()) + L".log";
    for (auto& f : files_in(dir, L"sporekit*.log")) {
        bool is_pid = f.find(L".pid") != std::wstring::npos;
        if (!is_pid || _wcsicmp(f.c_str(), own_pid_log.c_str()) == 0)
            add(dir + L"\\" + f, "logs/" + narrow(f), kLogCap, false);
    }
    std::vector<std::wstring> extra_pid_logs;
    for (auto& f : files_in_by_mtime(dir, L"sporekit*.pid*.log"))
        if (_wcsicmp(f.c_str(), own_pid_log.c_str()) != 0)
            extra_pid_logs.push_back(f);
    for (auto& [full, name] : report_shot_files()) // the newest few, each under 450 KB
        add(full, name, 1u << 20, true);
    auto newest = [](std::vector<std::wstring> v, size_t n) {
        if (v.size() > n)
            v.erase(v.begin(), v.end() - (ptrdiff_t)n);
        std::reverse(v.begin(), v.end()); // newest first: they win the space
        return v;
    };
    for (auto& f : newest(extra_pid_logs, 2))
        add(dir + L"\\" + f, "logs/" + narrow(f), kLogCap, true);
    for (auto& f : newest(files_in(dir, L"crash-*.txt"), 3)) {
        if (f != rep_name)
            add(dir + L"\\" + f, "crashes/" + narrow(f), kLogCap, true);
        std::wstring dmp = f.substr(0, f.size() - 4) + L".dmp";
        add(dir + L"\\" + dmp, "crashes/" + narrow(dmp), kBundleMax, true);
    }
    std::vector<std::wstring> reps;
    for (auto& f : files_in(dir, L"report-*.txt"))
        if (f != rep_name)
            reps.push_back(f);
    for (auto& f : newest(reps, 3))
        add(dir + L"\\" + f, "reports/" + narrow(f), kLogCap, true);
    std::wstring mods = mods_dirw();
    std::vector<std::string> packed_inis;
    auto sanitize_ini_name = [&](const std::wstring& wf) -> std::string {
        std::string raw = narrow(wf);
        // Strip trailing .ini (case-insensitive)
        if (raw.size() >= 4) {
            std::string ext = lower(raw.substr(raw.size() - 4));
            if (ext == ".ini")
                raw.resize(raw.size() - 4);
        }
        std::string stem;
        stem.reserve(raw.size());
        for (unsigned char ch : raw) {
            if (ch >= 'A' && ch <= 'Z')
                ch = (unsigned char)(ch + ('a' - 'A'));
            bool ok = ch >= 0x20 && ch <= 0x7E && !strchr("/\\:*?\"<>|", (char)ch);
            stem.push_back(ok ? (char)ch : '_');
        }
        // Collapse ".." sequences and strip leading/trailing dots or spaces (matches net/sreport.h plain_file)
        while (true) {
            size_t dd = stem.find("..");
            if (dd == std::string::npos)
                break;
            stem.replace(dd, 2, "_");
        }
        while (!stem.empty() && (stem.front() == '.' || stem.front() == ' '))
            stem.erase(stem.begin());
        while (!stem.empty() && (stem.back() == '.' || stem.back() == ' '))
            stem.pop_back();
        if (stem.empty())
            stem = "mod";
        // Avoid Windows reserved device names
        auto is_reserved_stem = [](const std::string& s) {
            std::string base = s.substr(0, s.find('.'));
            if (base == "con" || base == "prn" || base == "aux" || base == "nul")
                return true;
            if (base.size() == 4 &&
                (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) &&
                base[3] >= '1' && base[3] <= '9')
                return true;
            return false;
        };
        if (is_reserved_stem(stem))
            stem = "ini_" + stem;
        if (stem.size() > 108)
            stem.resize(108);
        while (!stem.empty() && (stem.back() == '.' || stem.back() == ' '))
            stem.pop_back();
        if (stem.empty())
            stem = "mod";
        std::string cand = stem + ".ini";
        for (int n = 2; std::find(packed_inis.begin(), packed_inis.end(), cand) != packed_inis.end(); n++)
            cand = stem + "-" + std::to_string(n) + ".ini";
        packed_inis.push_back(cand);
        return cand;
    };
    for (auto& f : files_in(mods, L"*.ini")) {
        bool core_ini = _wcsicmp(f.c_str(), L"coop.ini") == 0 || _wcsicmp(f.c_str(), L"sporekit.ini") == 0;
        std::string entry_name = "settings/" + sanitize_ini_name(f);
        if (!core_ini && total >= kBundleMax) {
            left_out.push_back(entry_name);
            continue;
        }
        size_t cap = core_ini ? (1u << 20) : std::min<size_t>(1u << 20, kBundleMax - total);
        try {
            std::vector<uint8_t> d;
            if (read_file_tail(mods + L"\\" + f, cap, d)) {
                std::vector<uint8_t> red = redacted_ini(d);
                d.clear();
                d.shrink_to_fit();
                if (!core_ini && red.size() > kBundleMax - total) {
                    left_out.push_back(entry_name);
                    continue;
                }
                total += red.size();
                z.push_back({entry_name, std::move(red)});
            }
        } catch (const std::bad_alloc&) {
            left_out.push_back(entry_name);
        }
    }
    for (auto& f : newest(files_in(dir + L"\\previous", L"*.log"), 6))
        add(dir + L"\\previous\\" + f, "previous/" + narrow(f), kLogCap, true);
    if (!left_out.empty()) {
        std::string s = "Left out (the archive would be over 24 MB):\n";
        for (auto& n : left_out)
            s += "  " + n + "\n";
        z.push_back({"LEFT_OUT.txt", std::vector<uint8_t>(s.begin(), s.end())});
    }
    std::wstring base = dir + L"\\SporeCoop-report-" + widen(stamp_now) +
                        (instance_id() > 1 ? L"-i" + std::to_wstring(instance_id()) : L"");
    std::wstring zip = base + L".zip";
    const bool part = fixed(g_fix_reportzip);
    for (int n = 2; part && n < 100 && GetFileAttributesW(zip.c_str()) != INVALID_FILE_ATTRIBUTES; n++)
        zip = base + L"-" + std::to_wstring(n) + L".zip"; // BUG-1521: never over an archive of the same second
    std::wstring target = part ? zip + L".part" : zip;
    bool written;
    if (fail_this) { // as zip_write on a write error: the file made (CREATE_ALWAYS), then deleted
        HANDLE f = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE)
            CloseHandle(f);
        DeleteFileW(target.c_str());
        written = false;
    } else
        written = zip_write(target, z);
    if (written && part && !MoveFileExW(target.c_str(), zip.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(target.c_str());
        written = false;
    }
    if (!written) {
        logf(&g_kit_mod, SK_ERROR, "report archive: cannot write %s", narrow(zip).c_str());
        return report;
    }
    logf(&g_kit_mod, SK_INFO, "report archive: %s (%u files, %u KB)", narrow(zip).c_str(), (unsigned)z.size(),
         (unsigned)(total >> 10));
    z.clear();
    diag_prune_logs();
    return narrow(zip);
    } catch (const std::bad_alloc&) {
        logf(&g_kit_mod, SK_ERROR, "report archive: out of memory");
        return report;
    }
}

// ---------------- the unhandled-exception filter ----------------
// SporeKit's filter stays on top: a later SetUnhandledExceptionFilter (the game's, the CRT's, or
// the NULL of __report_gsfailure) becomes the next filter in the chain instead of replacing it
static LPTOP_LEVEL_EXCEPTION_FILTER g_next_filter;
static std::atomic<int> g_crashed{0};
using SetUEF_t = LPTOP_LEVEL_EXCEPTION_FILTER(WINAPI*)(LPTOP_LEVEL_EXCEPTION_FILTER);
static SetUEF_t o_SetUEF_k32, o_SetUEF_kb;
using ExitProcess_t = void(WINAPI*)(UINT);
static ExitProcess_t o_ExitProcess;
using TerminateProcess_t = BOOL(WINAPI*)(HANDLE, UINT);
static TerminateProcess_t o_TerminateProcess;

// BUG-0127: a crash report runs in a process that may have crashed because memory ran out. Each
// step catches its own failure (a std::bad_alloc that left the thread ended the game through
// std::terminate before the minidump and the mark were written); the next step still runs.
static std::atomic<int> g_test_oom{0}; // crash.test oom: the archive fails like an allocation would

template <class F> static bool report_step(const char* what, F f)
{
    struct InProblem { // the report's screenshot section says none was taken of this moment
        InProblem() { g_in_problem_report++; }
        ~InProblem() { g_in_problem_report--; }
    } in_problem;
    if (!fixed(g_fix_crashsafe)) {
        f();
        return true;
    }
    try {
        f();
        return true;
    } catch (const std::exception& e) {
        try {
            logf(&g_kit_mod, SK_ERROR, "problem report: %s failed (%s), the next step goes on", what, e.what());
        } catch (...) {
        }
    } catch (...) {
        try {
            logf(&g_kit_mod, SK_ERROR, "problem report: %s failed, the next step goes on", what);
        } catch (...) {
        }
    }
    return false;
}

static std::string bundle_for_problem(const char* why, const std::string& report)
{
    if (g_test_oom.load())
        throw std::bad_alloc();
    return diag_write_bundle_with(why, report);
}

// BUG-1853 (GitHub #230): detect crashes inside RivaTuner Statistics Server (RTSSHooks.dll / MSI Afterburner)
// by checking both faulting EIP and top frame-pointer / stack return addresses, and inform the user once.
static bool is_rtss_where(const std::string& w)
{
    return lower(w).find("rtsshooks") != std::string::npos;
}

static bool is_rtss_fault(EXCEPTION_POINTERS* ep)
{
    if (!ep || !ep->ContextRecord)
        return false;
    CONTEXT* c = ep->ContextRecord;
    if (is_rtss_where(where(c->Eip)))
        return true;
    uintptr_t fp = c->Ebp;
    for (int i = 0; i < 24 && readable((void*)fp, 8); i++) {
        uintptr_t ret = ((uintptr_t*)fp)[1], next = ((uintptr_t*)fp)[0];
        if (!ret)
            break;
        if (is_rtss_where(where(ret)))
            return true;
        if (next <= fp)
            break;
        fp = next;
    }
    const uint32_t* sp = (const uint32_t*)(uintptr_t)c->Esp;
    int n = 0;
    for (int i = 0; i < 2048 && n < 40 && readable(sp + i, 4); i++) {
        if (code_return(sp[i])) {
            if (is_rtss_where(where(sp[i])))
                return true;
            n++;
        }
    }
    return false;
}

static std::atomic<int> g_rtss_dialog_shown{0};
static std::atomic<int> g_rtss_dialog_open{0};
static constexpr DWORD kRtssDialogWaitMs = 45000u; // BUG-1872: bounded 45 s wait (never 5 min or infinite)

static bool rtss_dialogs_allowed()
{
    return instance_id() <= 1 && GetEnvironmentVariableW(L"SPOREKIT_NO_DIALOGS", nullptr, 0) == 0;
}

static void hide_game_window_for_dialog()
{
    // BUG-1872: release exclusive D3D9 fullscreen before MessageBoxW so the dialog is never hidden behind a black screen.
    if (HWND gw = (HWND)game_window(); gw && IsWindow(gw)) {
        if (GetWindowThreadProcessId(gw, nullptr) == GetCurrentThreadId()) {
            ShowWindow(gw, SW_MINIMIZE);
            ShowWindow(gw, SW_HIDE);
        } else {
            ShowWindow(gw, SW_FORCEMINIMIZE);
            ShowWindowAsync(gw, SW_MINIMIZE);
            ShowWindowAsync(gw, SW_HIDE);
        }
    }
}

static void show_rtss_message_box()
{
    hide_game_window_for_dialog();
    bool ru = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
    if (ru) {
        MessageBoxW(
            nullptr,
            L"Spore аварийно завершилась из-за RivaTuner Statistics Server (RTSSHooks.dll / MSI Afterburner).\n\n"
            L"RivaTuner перехватывает Direct3D Spore и конфликтует со SporeKit / SporeCoop.\n\n"
            L"Как исправить:\n"
            L"  1. Откройте RivaTuner Statistics Server (RTSS).\n"
            L"  2. Нажмите Add и выберите SporeApp.exe (в папке SporebinEP1).\n"
            L"  3. Установите для SporeApp.exe \"Application detection level\" = None.\n"
            L"  4. Или закройте RivaTuner / MSI Afterburner перед запуском Spore.\n\n"
            L"Отчёт о сбое сохранён в папке SporebinEP1\\mods\\logs.",
            L"SporeCoop: конфликт с RivaTuner (RTSSHooks.dll)", MB_OK | MB_ICONERROR | MB_TOPMOST);
    } else {
        MessageBoxW(
            nullptr,
            L"Spore crashed inside RivaTuner Statistics Server (RTSSHooks.dll / MSI Afterburner).\n\n"
            L"RivaTuner hooks Spore's Direct3D pipeline and conflicts with SporeKit / SporeCoop.\n\n"
            L"How to fix:\n"
            L"  1. Open RivaTuner Statistics Server (RTSS).\n"
            L"  2. Click Add and select SporeApp.exe (in your SporebinEP1 folder).\n"
            L"  3. Set \"Application detection level\" to None for SporeApp.exe.\n"
            L"  4. Or close RivaTuner / MSI Afterburner before starting Spore.\n\n"
            L"A crash report was saved in SporebinEP1\\mods\\logs.",
            L"SporeCoop: RivaTuner (RTSSHooks.dll) crash detected", MB_OK | MB_ICONERROR | MB_TOPMOST);
    }
    g_rtss_dialog_open.store(0, std::memory_order_release);
}

static DWORD WINAPI rtss_dialog_thread(void*)
{
    show_rtss_message_box();
    return 0;
}

static void maybe_show_rtss_crash_dialog(EXCEPTION_POINTERS* ep, bool already_detected = false, bool bounded_thread = false)
{
    if (!already_detected && (!ep || !is_rtss_fault(ep)))
        return;
    if (!rtss_dialogs_allowed())
        return;
    if (g_rtss_dialog_shown.exchange(1, std::memory_order_acq_rel) != 0)
        return;
    g_rtss_dialog_open.store(1, std::memory_order_release);
    if (bounded_thread) {
        hide_game_window_for_dialog();
        HANDLE t = CreateThread(nullptr, 0, rtss_dialog_thread, nullptr, 0, nullptr);
        if (t) {
            WaitForSingleObject(t, kRtssDialogWaitMs);
            CloseHandle(t);
        }
        g_rtss_dialog_open.store(0, std::memory_order_release);
        return;
    }
    show_rtss_message_box();
}

// the game ends: after a fault of the last kFaultExitSec (its own handler caught it and closes the
// game, the unhandled filter never runs) or with an error code, a crash report of that fault
static constexpr double kFaultExitSec = 15.0;
static void exit_report(UINT code, const char* how)
{
    if (g_crashed.load(std::memory_order_acquire))
        return;
    EXCEPTION_RECORD er;
    CONTEXT ctx;
    double t = -1;
    DWORD ftid = 0;
    bool fault = exceptions_last(&er, &ctx, &t, &ftid) && now_seconds() - t < kFaultExitSec;
    if (!fault && !code)
        return;
    int expected = 0;
    if (!g_crashed.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
        return;
    char why[160];
    snprintf(why, sizeof why, "the game ends (%s %u)%s", how, code,
             fault ? ", seconds after a fault: the report shows that fault" : "");
    EXCEPTION_POINTERS ep{&er, &ctx};
    const char* what = fault ? "closed right after an error" : "closed with an error code";
    std::string p;
    if (!report_step("the report", [&] { p = diag_write_report(why, fault ? &ep : nullptr, ftid); }))
        return;
    report_step("the mark", [&] { mark_problem(p, what); });
    report_step("the archive", [&] { mark_problem(bundle_for_problem(why, p), what); });
    report_step("the log line", [&] { logf(&g_kit_mod, SK_ERROR, "%s; crash report: %s", why, p.c_str()); });
    if (fault)
        report_step("the RTSS dialog", [&] { maybe_show_rtss_crash_dialog(&ep, false, true); });
}

// the full report is written by a thread of its own: if the crashed thread holds a lock the report
// needs (the heap's, the loader's, a game lock), the filter still returns after kReportWaitMs and
// the short report written first stays
static constexpr DWORD kReportWaitMs = 15000;
struct CrashJob {
    char base[64]; // INF-08: fixed buffer (zero heap allocation in OOM crash reporting)
    EXCEPTION_POINTERS* ep;
    DWORD tid; // the crashed thread
    // BUG-1020: copies of the crash's record and registers. The filter waits kReportWaitMs for the report thread and
    // then returns; the thread read on through the EXCEPTION_POINTERS the system gave (the crashed thread's exception
    // frame), which a later handler that continues the thread, or the teardown, reuses. `kit.fix crashcopy 0`: the
    // raw pointer, as before. (The stack the walk reads stays the crashed thread's: best effort.)
    EXCEPTION_RECORD er;
    CONTEXT ctx;
    EXCEPTION_POINTERS eps;
};

// BUG-0056 / INF-03 / INF-08: pre-allocated standby thread and pre-cached logs paths so unhandled
// exceptions (stack overflow, OOM, heap corruption, Loader Lock faults) perform zero heap
// allocations and zero Loader Lock calls on the crashed thread and still persist a short report.
static CrashJob g_so_job;
static HANDLE g_so_go, g_so_done;
static const char* g_so_what = "stack overflow"; // BUG-0956: the same thread writes the report of an off-stack fault
static wchar_t g_logs_dir_w[MAX_PATH * 2];
static char g_logs_dir_u8[MAX_PATH * 3];

static bool build_logs_file_w(wchar_t* dst, size_t dst_cap, const char* base, const wchar_t* ext)
{
    if (!dst || !dst_cap || !base || !*base || !g_logs_dir_w[0] || !ext)
        return false;
    size_t dlen = wcslen(g_logs_dir_w);
    size_t blen = strlen(base);
    size_t elen = wcslen(ext);
    if (dlen + 1 + blen + elen + 1 > dst_cap)
        return false;
    memcpy(dst, g_logs_dir_w, dlen * sizeof(wchar_t));
    size_t pos = dlen;
    dst[pos++] = L'\\';
    for (size_t i = 0; i < blen; i++)
        dst[pos++] = (wchar_t)(unsigned char)base[i];
    memcpy(dst + pos, ext, (elen + 1) * sizeof(wchar_t));
    return true;
}

static void job_take(CrashJob& j, EXCEPTION_POINTERS* ep)
{
    j.ep = ep;
    if (!fixed(g_fix_crashcopy) || !ep || !ep->ExceptionRecord || !ep->ContextRecord)
        return;
    memcpy(&j.er, ep->ExceptionRecord, sizeof j.er);
    j.er.ExceptionRecord = nullptr; // a chained record stays the crashed thread's: not followed
    memcpy(&j.ctx, ep->ContextRecord, sizeof j.ctx);
    j.eps.ExceptionRecord = &j.er;
    j.eps.ContextRecord = &j.ctx;
    j.ep = &j.eps;
}
// the report, the archive and the mark first; the minidump last (the riskiest step: it suspends the
// other threads and walks the crashed one), then the archive again with it
static DWORD WINAPI crash_report_thread_old(void* p)
{
    auto* j = (CrashJob*)p;
    std::string path = diag_write_report_as(j->base, "unhandled exception", j->ep, false, j->tid);
    logf(&g_kit_mod, SK_ERROR, "crash report: %s", path.c_str());
    std::string zip = bundle_for_problem("the game crashed", path); // one file to send
    mark_problem(zip, "crashed");
    // BUG-1872: run is_rtss_fault() strictly on the worker thread AFTER report/archive is written, and flag open early.
    bool rtss = is_rtss_fault(j->ep);
    if (rtss && rtss_dialogs_allowed())
        g_rtss_dialog_open.store(1, std::memory_order_release);
    std::wstring dmp_path = logs_dir() + L"\\" + widen(j->base) + L".dmp";
    if (write_minidump(dmp_path.c_str(), j->ep, j->tid)) {
        std::string zip2 = diag_write_bundle_with("the game crashed", path);
        if (zip2 != path && zip2 != zip) {
            mark_problem(zip2, "crashed");
            DeleteFileW(widen(zip).c_str());
        }
    } else
        logf(&g_kit_mod, SK_ERROR, "crash report: no minidump (MiniDumpWriteDump failed)");
    if (rtss)
        maybe_show_rtss_crash_dialog(j->ep, true, false);
    g_rtss_dialog_open.store(0, std::memory_order_release);
    return 0;
}

// BUG-0127 / INF-08: every step guarded; zero heap allocations outside report_step so OOM crashes
// still write a minidump via stack-buffered paths.
static DWORD WINAPI crash_report_thread(void* p)
{
    if (!fixed(g_fix_crashsafe))
        return crash_report_thread_old(p);
    auto* j = (CrashJob*)p;
    std::string path;
    report_step("the short path", [&] { path = narrow(logs_dir() + L"\\" + widen(j->base) + L".txt"); });
    report_step("the crash report", [&] { path = diag_write_report_as(j->base, "unhandled exception", j->ep, false, j->tid); });
    if (!path.empty()) {
        report_step("the mark", [&] { mark_problem(path, "crashed"); });
        report_step("the log line", [&] { logf(&g_kit_mod, SK_ERROR, "crash report: %s", path.c_str()); });
    }
    std::string zip;
    if (!path.empty()) {
        report_step("the archive", [&] {
            zip = bundle_for_problem("the game crashed", path); // one file to send
            if (zip != path)
                mark_problem(zip, "crashed");
        });
    }
    // BUG-1872: detect RTSS strictly on this worker thread after report/archive and flag g_rtss_dialog_open early.
    bool rtss = false;
    report_step("RTSS check", [&] { rtss = is_rtss_fault(j->ep); });
    if (rtss && rtss_dialogs_allowed())
        g_rtss_dialog_open.store(1, std::memory_order_release);
    bool dumped = false;
    report_step("the minidump", [&] {
        wchar_t dmp_w[MAX_PATH * 2 + 80];
        if (build_logs_file_w(dmp_w, sizeof dmp_w / sizeof dmp_w[0], j->base, L".dmp")) {
            dumped = write_minidump(dmp_w, j->ep, j->tid);
        } else {
            std::wstring fb = logs_dir() + L"\\" + widen(j->base) + L".dmp";
            dumped = write_minidump(fb.c_str(), j->ep, j->tid);
        }
    });
    if (!dumped) {
        report_step("the log line", [&] { logf(&g_kit_mod, SK_ERROR, "crash report: no minidump (MiniDumpWriteDump failed)"); });
    } else if (!path.empty()) {
        report_step("the archive with the minidump", [&] {
            std::string zip2 = bundle_for_problem("the game crashed", path);
            if (zip2 != path && zip2 != zip) {
                mark_problem(zip2, "crashed");
                if (!zip.empty() && zip != path)
                    DeleteFileW(widen(zip).c_str());
            }
        });
    }
    if (rtss)
        report_step("the RTSS dialog", [&] { maybe_show_rtss_crash_dialog(j->ep, true, false); });
    g_rtss_dialog_open.store(0, std::memory_order_release);
    return 0;
}

static void write_emergency_short_report(char* base_out, size_t base_cap)
{
    if (!base_out || base_cap < 32)
        return;
    base_out[0] = '\0';
    SYSTEMTIME st{};
    GetLocalTime(&st);
    int inst = instance_id();
    int bn = inst > 1 ? snprintf(base_out, base_cap, "crash-%04d%02d%02d-%02d%02d%02d-i%d", st.wYear, st.wMonth,
                                 st.wDay, st.wHour, st.wMinute, st.wSecond, inst)
                      : snprintf(base_out, base_cap, "crash-%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth,
                                 st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (bn <= 0 || (size_t)bn >= base_cap || !g_logs_dir_w[0])
        return;
    wchar_t path_w[MAX_PATH * 2 + 80];
    if (!build_logs_file_w(path_w, sizeof path_w / sizeof path_w[0], base_out, L".txt"))
        return;
    size_t dlen = wcslen(g_logs_dir_w);

    EXCEPTION_RECORD* er = g_so_job.ep ? g_so_job.ep->ExceptionRecord : nullptr;
    CONTEXT* ctx = g_so_job.ep ? g_so_job.ep->ContextRecord : nullptr;
    DWORD code = er ? er->ExceptionCode : 0;
    uintptr_t eip = ctx ? ctx->Eip : 0;
    const char* bname = g_build_name_cached.load(std::memory_order_acquire);
    if (!bname || !*bname)
        bname = "unknown build";
    char av_line[96] = "";
    if (er && code == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
        const char* op = er->ExceptionInformation[0] == 0 ? "read" : er->ExceptionInformation[0] == 1 ? "write" : "execute";
        snprintf(av_line, sizeof av_line, "%s of address 0x%08X\n", op, (unsigned)er->ExceptionInformation[1]);
    }
    char reg_line[160] = "";
    if (ctx) {
        snprintf(reg_line, sizeof reg_line,
                 "eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX ebp=%08lX esp=%08lX\n",
                 ctx->Eax, ctx->Ebx, ctx->Ecx, ctx->Edx, ctx->Esi, ctx->Edi, ctx->Ebp, ctx->Esp);
    }
    char msg[1024];
    int mlen = snprintf(msg, sizeof msg,
                        "SporeCoop crash %s (short: the full report is being written over this file)\n"
                        "SporeKit " SK_VERSION ", game %s\n"
                        "exception 0x%08lX %s at 0x%08X ? (thread %lu)\n"
                        "%s%s",
                        base_out, bname, code, code_name(code), (unsigned)eip, g_so_job.tid, av_line, reg_line);
    if (mlen > 0) {
        size_t nwrite = (size_t)mlen < sizeof msg ? (size_t)mlen : sizeof msg - 1;
        HANDLE f = CreateFileW(path_w, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(f, msg, (DWORD)nwrite, &w, nullptr);
            CloseHandle(f);
        }
    }
    // Also record last-problem.txt with zero heap allocations in case later steps stall on heap/Loader Lock.
    if (g_logs_dir_u8[0]) {
        wchar_t lp_w[MAX_PATH * 2 + 32];
        static const wchar_t kLpTail[] = L"\\last-problem.txt";
        size_t tlen = (sizeof kLpTail / sizeof kLpTail[0]) - 1;
        if (dlen + tlen + 1 < (sizeof lp_w / sizeof lp_w[0])) {
            memcpy(lp_w, g_logs_dir_w, dlen * sizeof(wchar_t));
            memcpy(lp_w + dlen, kLpTail, (tlen + 1) * sizeof(wchar_t));
            char lp_txt[MAX_PATH * 3 + 96];
            int lplen = snprintf(lp_txt, sizeof lp_txt, "crashed\n%s\\%s.txt\n", g_logs_dir_u8, base_out);
            if (lplen > 0) {
                size_t lpw = (size_t)lplen < sizeof lp_txt ? (size_t)lplen : sizeof lp_txt - 1;
                HANDLE lf = CreateFileW(lp_w, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
                if (lf != INVALID_HANDLE_VALUE) {
                    DWORD w = 0;
                    WriteFile(lf, lp_txt, (DWORD)lpw, &w, nullptr);
                    CloseHandle(lf);
                }
            }
        }
    }
}

static DWORD WINAPI so_report_thread(void*)
{
    WaitForSingleObject(g_so_go, INFINITE);
    char base_buf[64] = "";
    write_emergency_short_report(base_buf, sizeof base_buf);
    // INF-08: copy into fixed buffer with zero heap allocation so OOM never skips crash_report_thread / write_minidump.
    snprintf(g_so_job.base, sizeof g_so_job.base, "%s", base_buf);
    report_step("the short report", [&] {
        if (!g_so_job.base[0])
            snprintf(g_so_job.base, sizeof g_so_job.base, "%s", report_base(true).c_str());
        DWORD code = g_so_job.ep->ExceptionRecord->ExceptionCode;
        uintptr_t eip = g_so_job.ep->ContextRecord->Eip;
        char b[512];
        std::string bname = build_name_str();
        std::string w = where(eip);
        snprintf(b, sizeof b,
                 "SporeCoop crash %s (short: the full report is being written over this file)\n"
                 "SporeKit " SK_VERSION ", game %s\nexception 0x%08lX %s at 0x%08X %s (thread %lu)\n",
                 g_so_job.base, bname.c_str(), code, code_name(code), (unsigned)eip, w.c_str(),
                 g_so_job.tid);
        CreateDirectoryW(logs_dir().c_str(), nullptr);
        write_text(logs_dir() + L"\\" + widen(g_so_job.base) + L".txt", b);
        logf(&g_kit_mod, SK_ERROR, "the game crashed: exception 0x%08lX (%s) at 0x%08X %s, thread %lu", code, g_so_what,
             (unsigned)eip, w.c_str(), g_so_job.tid);
    });
    if (g_so_job.base[0])
        crash_report_thread(&g_so_job);
    SetEvent(g_so_done);
    return 0;
}

// BUG-0956: a fault whose esp is outside its thread's stack (the game called through a freed object into heap
// bytes that moved esp) is never dispatched to the game's handlers or this filter: Wine ends the process with
// "Exception frame is not in stack limits" (Windows checks the stack the same way), so no report was written. The
// fault logger calls this at the first chance; the report thread made at boot writes the report while it waits.
void diag_offstack_report(EXCEPTION_POINTERS* ep)
{
    if (!g_so_go || !fixed(g_fix_offstack) || g_crashed++ != 0)
        return;
    g_so_what = "the stack pointer is outside the thread's stack";
    job_take(g_so_job, ep); // BUG-1020
    g_so_job.tid = GetCurrentThreadId();
    SetEvent(g_so_go);
    if (WaitForSingleObject(g_so_done, kReportWaitMs) == WAIT_TIMEOUT &&
        g_rtss_dialog_open.load(std::memory_order_acquire) != 0)
        WaitForSingleObject(g_so_done, kRtssDialogWaitMs);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep)
{
    bool is_so = ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW;
    bool use_standby = g_so_go && g_so_done && (!is_so || fixed(g_fix_stackov));
    if (ep && ep->ExceptionRecord && ep->ContextRecord && use_standby) {
        // BUG-0056 / INF-03: nothing but a copy, signal, and wait on the crashed thread (zero heap / Loader Lock).
        if (g_crashed++ == 0) {
            g_so_what = code_name(ep->ExceptionRecord->ExceptionCode);
            job_take(g_so_job, ep); // BUG-1020 (two memcpy, no stack of note)
            g_so_job.tid = GetCurrentThreadId();
            SetEvent(g_so_go);
            if (WaitForSingleObject(g_so_done, kReportWaitMs) == WAIT_TIMEOUT &&
                g_rtss_dialog_open.load(std::memory_order_acquire) != 0)
                WaitForSingleObject(g_so_done, kRtssDialogWaitMs);
        }
        return g_next_filter ? g_next_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
    }
    if (g_crashed++ == 0 && ep && ep->ExceptionRecord && ep->ContextRecord) {
        try {
            DWORD code = ep->ExceptionRecord->ExceptionCode;
            uintptr_t eip = ep->ContextRecord->Eip;
            std::string w = where(eip);
            static CrashJob job;
            snprintf(job.base, sizeof job.base, "%s", report_base(true).c_str());
            job_take(job, ep); // BUG-1020
            job.tid = GetCurrentThreadId();
            char b[512];
            std::string bname = build_name_str();
            snprintf(b, sizeof b,
                     "SporeCoop crash %s (short: the full report is being written over this file)\n"
                     "SporeKit " SK_VERSION ", game %s\nexception 0x%08lX %s at 0x%08X %s\n",
                     job.base, bname.c_str(), code, code_name(code), (unsigned)eip, w.c_str());
            CreateDirectoryW(logs_dir().c_str(), nullptr);
            write_text(logs_dir() + L"\\" + widen(job.base) + L".txt", b);
            logf(&g_kit_mod, SK_ERROR, "the game crashed: exception 0x%08lX at 0x%08X %s", code, (unsigned)eip,
                 w.c_str());
            HANDLE t = CreateThread(nullptr, 0, crash_report_thread, &job, 0, nullptr);
            if (t) {
                DWORD wr = WaitForSingleObject(t, kReportWaitMs);
                if (wr == WAIT_TIMEOUT && g_rtss_dialog_open.load(std::memory_order_acquire) != 0)
                    wr = WaitForSingleObject(t, kRtssDialogWaitMs);
                if (wr != WAIT_OBJECT_0)
                    logf(&g_kit_mod, SK_ERROR, "the full crash report did not finish in %lu s (the short one stays)",
                         (unsigned long)(kReportWaitMs / 1000));
                CloseHandle(t);
            }
        } catch (...) {
        }
    }
    return g_next_filter ? g_next_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI h_SetUEF(LPTOP_LEVEL_EXCEPTION_FILTER f)
{
    if (f == crash_filter)
        return o_SetUEF_kb ? o_SetUEF_kb(f) : o_SetUEF_k32(f);
    LPTOP_LEVEL_EXCEPTION_FILTER prev = g_next_filter;
    g_next_filter = f;
    return prev;
}

// BUG-0243: an in-game update swaps files under the update lock of the game folder; the game ending
// between a file's two moves left steam_api.dll missing (the game no longer started) or a mix of
// versions. The exit waits for the lock (at most 5 s) and releases it at once. A crash does not wait.
static void wait_for_update()
{
    if (!fixed(g_fix_exitwait))
        return;
    std::wstring root = mods_dirw();
    while (root.size() > 3 && (root.back() == L'\\' || root.back() == L'/'))
        root.pop_back();
    for (int i = 0; i < 2; i++) {
        size_t k = root.find_last_of(L"\\/");
        if (k == std::wstring::npos)
            return;
        root.resize(k);
    }
    if (root.size() == 2 && root[1] == L':')
        root += L'\\'; // BUG-1792 (CORE-08): D:\SporebinEP1\mods -> D:\ (matches autoupdate.cpp / setup)
    wchar_t name[160];
    if (!sc_lock_name(L"SporeCoopUpdate-", root.c_str(), name, 160))
        return;
    HANDLE h = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
    if (!h)
        return; // no update made the lock in this run
    DWORD r = WaitForSingleObject(h, 5000);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED)
        ReleaseMutex(h);
    CloseHandle(h);
}

static void WINAPI h_ExitProcess(UINT code)
{
    wait_for_update();
    logf(&g_kit_mod, code ? SK_WARN : SK_INFO, "the game exits (ExitProcess %u) after %d s, frame %llu", code,
         (int)now_seconds(), (unsigned long long)frame_index());
    exit_report(code, "ExitProcess");
    o_ExitProcess(code);
}

static BOOL WINAPI h_TerminateProcess(HANDLE h, UINT code)
{
    if (h == GetCurrentProcess() || GetProcessId(h) == GetCurrentProcessId()) {
        wait_for_update();
        logf(&g_kit_mod, SK_WARN, "the game terminates itself (TerminateProcess %u) after %d s", code,
             (int)now_seconds());
        exit_report(code, "TerminateProcess");
    }
    return o_TerminateProcess(h, code);
}

// the watchdog saw no frames for 30 s while the game window has the focus: a hang report, once
void diag_hang_report(const char* why)
{
    static std::atomic<int> once{0};
    HWND w = (HWND)game_window();
    if (!w || IsIconic(w) || GetForegroundWindow() != w || once++)
        return;
    std::string p;
    if (!report_step("the hang report", [&] { p = diag_write_report(why, nullptr); }))
        return;
    report_step("the mark", [&] { mark_problem(p, "stopped responding"); });
    report_step("the log line", [&] { logf(&g_kit_mod, SK_ERROR, "hang report: %s", p.c_str()); });
    report_step("the archive", [&] { mark_problem(bundle_for_problem(why, p), "stopped responding"); });
}

// BUG-0925: the main thread shows an error dialog of the C runtime (a pure virtual call, abort(), an assertion): no
// exception, no frames, the game ends when the box is closed. The report names the box's text; once per run.
void diag_dialog_report(const char* why)
{
    static std::atomic<int> once{0};
    if (once++)
        return;
    std::string p;
    if (!report_step("the dialog report", [&] { p = diag_write_report(why, nullptr); }))
        return;
    report_step("the mark", [&] { mark_problem(p, "stopped with an error message"); });
    report_step("the log line", [&] { logf(&g_kit_mod, SK_ERROR, "error dialog report: %s", p.c_str()); });
    report_step("the archive", [&] { mark_problem(bundle_for_problem(why, p), "stopped with an error message"); });
}

// BUG-0676: one fault the game's handler catches in every frame (a fault storm): the game runs on but cannot get past
// it (a mode whose exit stopped half-way keeps faulting in its frame). A report and a mark once per run, so the player
// and the lab get a report of a game that looks stuck but never crashes.
void diag_storm_report(const char* why)
{
    static std::atomic<int> once{0};
    if (once++)
        return;
    std::string p;
    if (!report_step("the fault storm report", [&] { p = diag_write_report(why, nullptr); }))
        return;
    report_step("the mark", [&] { mark_problem(p, "kept faulting"); });
    report_step("the log line", [&] { logf(&g_kit_mod, SK_ERROR, "fault storm report: %s", p.c_str()); });
}

// BUG-0521: the game's own start (App::cSporeApp::Init) failed and the game is about to end with
// ExitProcess(0): no fault, no error code, so neither the crash filter nor exit_report says anything
// and the player saw the game close. A report and a mark (the next start names it), a log line, and a
// message that says it is the game's own start that failed and what to check.
void diag_init_failed(int result)
{
    if (!fixed(g_fix_initfail))
        return;
    char why[200];
    snprintf(why, sizeof why, "the game's own start failed (App::cSporeApp::Init returned %d), the game ends", result);
    std::string p;
    report_step("the report", [&] { p = diag_write_report(why, nullptr); });
    report_step("the mark", [&] { mark_problem(p, "could not start"); });
    report_step("the archive", [&] { mark_problem(bundle_for_problem(why, p), "could not start"); });
    report_step("the log line", [&] {
        logf(&g_kit_mod, SK_ERROR,
             "%s. This is not a crash of a mod: the game stopped its own start (missing or damaged game files, a "
             "data package it cannot read, a message of the game before this line). Check: start the game once "
             "without mods (rename SporebinEP1\\mods), verify the game files in GOG Galaxy / Steam. Report: %s",
             why, p.c_str());
    });
    if (instance_id() <= 1 && !GetEnvironmentVariableW(L"SPOREKIT_NO_DIALOGS", nullptr, 0)) // (lab instances)
        MessageBoxW(nullptr,
                    L"Spore could not finish starting (the game's own start, App::cSporeApp::Init, failed).\n\n"
                    L"This is reported by SporeKit, the framework of SporeCoop; it is not a crash of the mod.\n"
                    L"Please check:\n"
                    L"  1. Start the game once without mods: rename the folder SporebinEP1\\mods and start it.\n"
                    L"     If it still does not start, the game itself needs a repair.\n"
                    L"  2. Verify / repair the game files in GOG Galaxy or Steam.\n"
                    L"  3. A message of the game or of Windows before this one names the cause.\n\n"
                    L"A report was saved in SporebinEP1\\mods\\logs (SporeCoop-report-*.zip):\n"
                    L"attach it to an issue at github.com/WoodyWizard/SporeCoop/issues.",
                    L"SporeKit: the game could not start", MB_OK | MB_ICONERROR | MB_TOPMOST);
}

static DWORD WINAPI crash_thread(void*)
{
    volatile int* p = (int*)0x10;
    *p = 1;
    return 0;
}

// a fault on a new thread that a test handler repairs (the thread goes on): the last fault of the
// fault logger comes from a worker thread; an exit within 15 s reports it (BUG-0248)
static DWORD WINAPI repaired_fault_thread(void*)
{
    volatile uint8_t* page = (volatile uint8_t*)test_fault_page();
    page[0] = 1;
    return 0;
}

// a recursion without end with 4 KB of locals per call: a stack overflow (BUG-0056)
static volatile int g_recurse_stop; // never set: the compiler must not see an endless recursion
static int __attribute__((noinline)) recurse_forever(int depth)
{
    volatile char pad[4096];
    pad[0] = (char)depth;
    pad[4095] = (char)depth;
    if (g_recurse_stop)
        return depth;
    return recurse_forever(depth + 1) + pad[depth & 4095];
}

static DWORD WINAPI stack_overflow_thread(void*) { return (DWORD)recurse_forever(0); }

// tests: crash.test thread (a fault nobody handles, in a thread of its own) | main (in the frame) |
// stackoverflow (a thread recursing without end, BUG-0056) | oom (thread, and every archive of the
// report fails like an allocation in a full address space, BUG-0127)
void diag_crash_test(const char* where_)
{
    if (where_ && !strcmp(where_, "stackoverflow")) {
        CreateThread(nullptr, 0, stack_overflow_thread, nullptr, 0, nullptr);
        return;
    }
    if (where_ && !strcmp(where_, "oom"))
        g_test_oom = 1;
    if (where_ && !strcmp(where_, "zipfail2")) { // BUG-1521: a thread crash, its second archive fails
        g_test_zip_builds = 0;
        g_test_zipfail2 = 1;
    }
    if (where_ && !strcmp(where_, "faultthread")) { // no crash: a repaired fault on a worker thread
        if (HANDLE t = CreateThread(nullptr, 0, repaired_fault_thread, nullptr, 0, nullptr)) {
            WaitForSingleObject(t, 5000);
            CloseHandle(t);
        }
        return;
    }
    if (where_ && !strcmp(where_, "main")) {
        volatile int* p = nullptr;
        *p = 1;
        return;
    }
    CreateThread(nullptr, 0, crash_thread, nullptr, 0, nullptr);
}

void diag_install()
{
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll"), kb = GetModuleHandleW(L"kernelbase.dll");
    void* a = k32 ? (void*)GetProcAddress(k32, "SetUnhandledExceptionFilter") : nullptr;
    void* b = kb ? (void*)GetProcAddress(kb, "SetUnhandledExceptionFilter") : nullptr;
    g_next_filter = SetUnhandledExceptionFilter(crash_filter);
    if (b && b != a)
        hook_create(&g_kit_mod, b, (void*)h_SetUEF, (void**)&o_SetUEF_kb);
    if (a)
        hook_create(&g_kit_mod, a, (void*)h_SetUEF, (void**)&o_SetUEF_k32);
    if (void* e = k32 ? (void*)GetProcAddress(k32, "ExitProcess") : nullptr)
        hook_create(&g_kit_mod, e, (void*)h_ExitProcess, (void**)&o_ExitProcess);
    if (void* e = k32 ? (void*)GetProcAddress(k32, "TerminateProcess") : nullptr)
        hook_create(&g_kit_mod, e, (void*)h_TerminateProcess, (void**)&o_TerminateProcess);
    logf(&g_kit_mod, SK_INFO, "%s; %s", os_text().c_str(), memory_text().c_str());
    // Pre-cache logs_dir paths at boot for zero-allocation emergency crash reporting (INF-03).
    std::wstring ld = logs_dir();
    CreateDirectoryW(ld.c_str(), nullptr);
    if (ld.size() < (sizeof g_logs_dir_w / sizeof g_logs_dir_w[0]) - 1) {
        wcsncpy(g_logs_dir_w, ld.c_str(), (sizeof g_logs_dir_w / sizeof g_logs_dir_w[0]) - 1);
        g_logs_dir_w[(sizeof g_logs_dir_w / sizeof g_logs_dir_w[0]) - 1] = L'\0';
    }
    std::string ld_u8 = narrow(ld);
    if (ld_u8.size() < sizeof g_logs_dir_u8 - 1) {
        strncpy(g_logs_dir_u8, ld_u8.c_str(), sizeof g_logs_dir_u8 - 1);
        g_logs_dir_u8[sizeof g_logs_dir_u8 - 1] = '\0';
    }
    // Preload dbghelp.dll once at boot so write_minidump() never takes the Loader Lock during a crash (BUG-1757).
    g_dbghelp = LoadLibraryW(L"dbghelp.dll");
    g_minidump_fn = g_dbghelp ? (MiniDumpWriteDump_t)(void*)GetProcAddress(g_dbghelp, "MiniDumpWriteDump") : nullptr;
    // BUG-0056 / BUG-0246 / BUG-2010: the stack overflow reporter waits from now on; keep a
    // configurable stack guarantee on the main thread (default 16 KB, 0 = do not call, clamped 0..64 KB).
    g_so_go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_so_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_so_go && g_so_done)
        CloseHandle(CreateThread(nullptr, 0, so_report_thread, nullptr, 0, nullptr));
    int want_kb = ini_int(mods_dirw() + L"\\sporekit.ini", "sporekit", "stack_guarantee_kb", 16);
    if (want_kb < 0)
        want_kb = 0;
    if (want_kb > 64)
        want_kb = 64;
    BOOL set_ok = TRUE;
    DWORD set_err = 0;
    ULONG actual = 0;
    BOOL query_ok = FALSE;
    if (want_kb > 0) {
        ULONG guarantee = (ULONG)want_kb * 1024u;
        set_ok = SetThreadStackGuarantee(&guarantee);
        if (!set_ok)
            set_err = GetLastError();
        query_ok = SetThreadStackGuarantee(&actual);
    }
    if (auto* dos = (IMAGE_DOS_HEADER*)GetModuleHandleW(nullptr)) {
        if (auto* nt = (IMAGE_NT_HEADERS32*)((uint8_t*)dos + dos->e_lfanew); nt->Signature == IMAGE_NT_SIGNATURE) {
            unsigned long reserve_kb = (unsigned long)(nt->OptionalHeader.SizeOfStackReserve / 1024);
            if (want_kb == 0) {
                logf(&g_kit_mod, SK_INFO,
                     "main thread stack: reserve %lu KB, guarantee unchanged (stack_guarantee_kb=0)", reserve_kb);
            } else if (!set_ok) {
                logf(&g_kit_mod, SK_WARN,
                     "main thread stack: reserve %lu KB, requested guarantee %d KB failed (err %lu), actual %lu KB",
                     reserve_kb, want_kb, (unsigned long)set_err, query_ok ? (unsigned long)(actual / 1024) : 0ul);
            } else if (query_ok) {
                logf(&g_kit_mod, SK_INFO, "main thread stack: reserve %lu KB, guarantee %lu KB (requested %d KB)",
                     reserve_kb, (unsigned long)(actual / 1024), want_kb);
            } else {
                logf(&g_kit_mod, SK_INFO, "main thread stack: reserve %lu KB, guarantee unknown (requested %d KB)",
                     reserve_kb, want_kb);
            }
        }
    }
    diag_prune_logs(); // BUG-0137: piles of earlier versions
}

void diag_after_device()
{
    static bool once;
    if (once)
        return;
    once = true;
    std::string fh = foreign_hooks();
    logf(&g_kit_mod, SK_INFO, "%s; other hooks: %s", gpu_text().c_str(), fh.c_str());
    if (fh.find("RivaTuner") != std::string::npos) // BUG-0782
        logf(&g_kit_mod, SK_WARN, "RivaTuner / MSI Afterburner hooks the game's Direct3D like SporeKit; if Spore "
                                  "crashes at start, give SporeApp.exe an RTSS profile with Application detection "
                                  "level None, or close RTSS (docs/INSTALL.md#install-rtss)");
    // other mods, extra packages, changed game files (docs/REPORTING.md#reporting-support-environment)
    const std::string& f = diag_files_text();
    for (size_t i = 0; i < f.size();) {
        size_t e = f.find('\n', i);
        logf(&g_kit_mod, SK_INFO, "files: %s", f.substr(i, e == std::string::npos ? std::string::npos : e - i).c_str());
        if (e == std::string::npos)
            break;
        i = e + 1;
    }
}

} // namespace sk
