#include "autoupdate.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <exception>
#include <mutex>
#include <new>

#include "../../updater/winupdate.h"
#include "fixes.h"
#include "i18n.h"

namespace autoupdate {

static const SkHost* H;
static SkMod* M;
static std::string g_version, g_url;
static bool g_enabled;

enum State { Idle, Checking, UpToDate, Available, Downloading, Ready, Failed };
static std::mutex g_mu;
static State g_state = Idle;
static upd::Release g_rel;
static std::string g_err;
static std::atomic<uint32_t> g_got{0}, g_total{0};
static bool g_told_available, g_told_ready, g_told_failed;
static std::atomic<bool> g_busy{false};

static void (*g_feed)(const std::string&) = nullptr;

static std::wstring game_root()
{
    if (!H)
        return {};
    std::wstring m = upd::widen(H->mods_dir()); // ...\SporebinEP1\mods
    while (m.size() > 3 && (m.back() == L'\\' || m.back() == L'/'))
        m.pop_back();
    for (int i = 0; i < 2; i++) {
        size_t k = m.find_last_of(L"\\/");
        if (k == std::wstring::npos)
            return {};
        m.resize(k);
    }
    if (m.size() == 2 && m[1] == L':')
        m += L'\\'; // BUG-1765: D:\SporebinEP1\mods -> D:\ (matches SporeCoopSetup.exe)
    return m;
}

// BUG-0060: a hot reload (mod.reload coop) freed the DLL while this thread was blocked in WinHTTP
// (up to 30 s); it then returned into unmapped memory or into the next image at the same base.
// Every thread holds a reference to its own module and leaves through FreeLibraryAndExitThread,
// so the old image stays mapped until the thread is done. `g_unloaded` keeps an old image's thread
// quiet after on_unload (it only finishes its own copy of the state).
static std::atomic<bool> g_unloaded{false};
static std::atomic<int> g_threads{0};
bool g_pin_fix = true; // tests: `coop.fix core.update_pin off` = threads without a module reference
COOP_FIX_UNSAFE("core.update_pin", "BUG-0060", g_pin_fix, "update: its threads hold a reference to their module (hot reload)");

static bool start_thread(LPTHREAD_START_ROUTINE fn)
{
    HMODULE self = nullptr;
    if (g_pin_fix && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void*)&start_thread, &self))
        return false;
    g_threads++;
    HANDLE h = CreateThread(nullptr, 0, fn, self, 0, nullptr);
    if (!h) {
        g_threads--;
        if (self)
            FreeLibrary(self);
        return false;
    }
    CloseHandle(h);
    return true;
}

// BUG-1015: (a) a thread set its final state (Available, Failed, ...) and cleared g_busy only later in end_thread, so
// an Update click (start_update) in between was dropped without a word; (b) Try again showed the last attempt's
// "Downloading ... N %" until the first progress callback (g_got / g_total never reset). On: the final state and
// g_busy change together under g_mu (end_thread leaves g_busy alone: a new thread may own it already), and the
// progress starts at 0. Off (`coop.fix core.update_busy off`): as 0.7.13.
static bool g_busy_fix = true;
COOP_FIX("core.update_busy", "BUG-1015", g_busy_fix, "update: an Update click right after the check is taken; Try again starts its progress at 0");
static int g_test_apply_delay_ms; // tests (coop.update applydelay <ms>): a download waits this long before it starts
static int g_test_end_delay_ms; // tests (coop.update testdelay <ms>): a thread waits this long after its final state

[[noreturn]] static void end_thread(void* self)
{
    if (!g_busy_fix)
        g_busy = false;
    g_threads--;
    if (!self)
        ExitThread(0); // the old way (update_pin 0): the image may be gone under this thread
    FreeLibraryAndExitThread((HMODULE)self, 0);
}

static void set(State s, const std::string& err = {})
{
    std::lock_guard<std::mutex> l(g_mu);
    g_state = s;
    g_err = err;
}

// a thread's last state: with core.update_busy the thread is no longer busy from the same moment
static void set_final(State s, const std::string& err = {})
{
    {
        std::lock_guard<std::mutex> l(g_mu);
        g_state = s;
        g_err = err;
        if (g_busy_fix)
            g_busy = false;
    }
    if (g_test_end_delay_ms > 0)
        Sleep((DWORD)g_test_end_delay_ms); // tests: the old window between the state and end_thread, widened
}

// INF-02: match SporeKit's unsafe_commands_allowed() (dev/lab mode or [sporekit] allow_unsafe_commands=1).
static bool unsafe_commands_allowed()
{
    char env[16] = {0};
    if (GetEnvironmentVariableA("SPOREKIT_INSTANCE", env, sizeof env) > 0 && env[0] != '\0')
        return true;
    const wchar_t* cmdline = GetCommandLineW();
    if (cmdline && (wcsstr(cmdline, L"-sporekit-instance:") != nullptr ||
                    wcsstr(cmdline, L"-sporekit-profile:") != nullptr))
        return true;
    return H && H->config_int(nullptr, "sporekit", "allow_unsafe_commands", 0) != 0;
}

static void set_final_oom(State s)
{
    std::lock_guard<std::mutex> l(g_mu);
    g_state = s;
    if (s == Failed)
        g_err.assign("out of memory"); // <= 15 bytes: fits SSO without heap allocation
    else
        g_err.clear();
    if (g_busy_fix)
        g_busy = false;
}

// BUG-0241: ExitThread / FreeLibraryAndExitThread do not unwind the C++ stack: a thread function
// that called end_thread() with its locals in scope leaked them (the whole decoded update pack, several
// MB, at every Update / Try again). The work runs in a function of its own whose locals are destroyed
// when it returns; the thread functions hold no objects and only call it and end_thread().
static void check_work()
{
    try {
        upd::Release r;
        std::string err, url;
        {
            std::lock_guard<std::mutex> l(g_mu);
            url = g_url; // BUG-1765: local copy under g_mu avoids race/UAF with coop.update url
        }
        set(Checking);
        if (!upd::latest_release(url, r, err, &g_unloaded)) {
            if (!g_unloaded)
                H->log(M, SK_INFO, "update check: %s", err.c_str());
            set_final(Idle); // offline is normal: no message
        } else {
            State st;
            {
                std::lock_guard<std::mutex> l(g_mu);
                g_rel = r;
                st = upd::compare_versions(r.version, g_version) > 0 && !r.pack_url.empty() ? Available : UpToDate;
                if (!g_unloaded)
                    H->log(M, SK_INFO, "update check: latest %s, running %s%s", r.version.c_str(), g_version.c_str(),
                           r.from_web ? " (from the release page: the GitHub API refused, BUG-0392)" : "");
            }
            set_final(st);
        }
    } catch (const std::bad_alloc&) {
        if (!g_unloaded && H) {
            try {
                H->log(M, SK_WARN, "update check: out of memory");
            } catch (...) {
            }
        }
        set_final_oom(Idle);
    } catch (const std::exception& e) {
        if (!g_unloaded && H) {
            try {
                H->log(M, SK_WARN, "update check: exception: %s", e.what());
            } catch (...) {
            }
        }
        set_final_oom(Idle);
    } catch (...) {
        set_final_oom(Idle);
    }
}

static DWORD WINAPI check_thread(void* self)
{
    check_work();
    end_thread(self);
}

static void apply_work()
{
    try {
        upd::Release r;
        {
            std::lock_guard<std::mutex> l(g_mu);
            r = g_rel;
        }
        if (g_busy_fix)
            g_got = g_total = 0;
        set(Downloading);
        if (g_test_apply_delay_ms > 0)
            Sleep((DWORD)g_test_apply_delay_ms); // tests: the line before the first progress callback
        if (g_unloaded.load()) {
            set_final(Failed, "cancelled");
            return;
        }
        upd::Pack p;
        std::string err;
        bool ok = upd::download_pack(
            r, p, err,
            [](uint64_t got, uint64_t total) {
                g_got = (uint32_t)got;
                g_total = (uint32_t)total;
            },
            &g_unloaded);
        if (ok && upd::compare_versions(p.version, g_version) <= 0) {
            ok = false;
            err = "the release pack is not newer";
        }
        if (g_unloaded.load()) { // BUG-1765: never swap game files after unload or shutdown
            set_final(Failed, "cancelled");
            return;
        }
        std::wstring root = game_root();
        if (ok && root.empty()) {
            ok = false;
            err = "cannot find the game folder";
        }
        int later = 0;
        if (ok)
            ok = upd::apply_pack(root, p, err, &later); // files the game holds open: next start
        if (!g_unloaded)
            H->log(M, ok ? SK_INFO : SK_WARN, "update to %s: %s", r.version.c_str(), ok ? "installed" : err.c_str());
        set_final(ok ? Ready : Failed, err);
    } catch (const std::bad_alloc&) {
        if (!g_unloaded && H) {
            try {
                H->log(M, SK_WARN, "update apply: out of memory");
            } catch (...) {
            }
        }
        set_final_oom(Failed);
    } catch (const std::exception& e) {
        if (!g_unloaded && H) {
            try {
                H->log(M, SK_WARN, "update apply: exception: %s", e.what());
            } catch (...) {
            }
        }
        set_final_oom(Failed);
    } catch (...) {
        set_final_oom(Failed);
    }
}

static DWORD WINAPI apply_thread(void* self)
{
    apply_work();
    end_thread(self);
}

// BUG-0755: each retry of a download or of the release check goes to sporekit.log
static void log_retry(const std::string& s)
{
    if (!g_unloaded && H)
        H->log(M, SK_INFO, "%s", s.c_str());
}

void init(const SkHost* host, SkMod* mod, const char* version)
{
    H = host;
    M = mod;
    upd::g_log = log_retry;
    g_version = version;
    g_enabled = H->config_int(M, "update", "check", 1) != 0;
    char b[512];
    H->config_str(M, "update", "url", upd::kLatestUrl, b, sizeof b);
    {
        std::lock_guard<std::mutex> l(g_mu);
        g_url = b;
    }
    std::wstring root = game_root();
    if (!root.empty())
        upd::cleanup_old(root); // the files an update replaced last time
    if (g_enabled && !g_busy.exchange(true))
        if (!start_thread(check_thread))
            g_busy = false;
}

void set_feed(void (*f)(const std::string&)) { g_feed = f; }

int shutdown()
{
    g_unloaded = true;
    g_feed = nullptr;
    return g_threads;
}

void tick()
{
    State s;
    std::string v, err;
    {
        std::lock_guard<std::mutex> l(g_mu);
        s = g_state;
        v = g_rel.version;
        err = g_err;
    }
    if (!g_feed)
        return;
    char buf[256];
    if (s == Available && !g_told_available) {
        g_told_available = true;
        snprintf(buf, sizeof buf, i18n::tr("SporeCoop %s is available: open Co-op and press Update"), v.c_str());
        g_feed(buf);
    } else if (s == Ready && !g_told_ready) {
        g_told_ready = true;
        snprintf(buf, sizeof buf, i18n::tr("SporeCoop %s is installed: restart Spore to use it"), v.c_str());
        g_feed(buf);
    } else if (s == Failed && !g_told_failed) {
        g_told_failed = true;
        snprintf(buf, sizeof buf, i18n::tr("The update failed: %s"), err.c_str());
        g_feed(buf);
    }
}

// the co-op window's line while downloading (g_mu held)
static std::string download_line()
{
    uint32_t got = g_got, total = g_total;
    std::string prog = total ? std::to_string(got * 100ull / total) + " %" : std::to_string(got / 1024) + " KB";
    char buf[256];
    snprintf(buf, sizeof buf, i18n::tr("Downloading SporeCoop %s... %s"), g_rel.version.c_str(), prog.c_str());
    return buf;
}

bool ui(std::string& line, std::string& button)
{
    std::lock_guard<std::mutex> l(g_mu);
    char buf[256];
    switch (g_state) {
    case Available:
        snprintf(buf, sizeof buf, i18n::tr("SporeCoop %s is available (you have %s)"), g_rel.version.c_str(),
                 g_version.c_str());
        line = buf;
        button = i18n::tr("Update");
        return true;
    case Downloading:
        line = download_line();
        return true;
    case Ready:
        snprintf(buf, sizeof buf, i18n::tr("SporeCoop %s is installed: restart Spore to use it"),
                 g_rel.version.c_str());
        line = buf;
        return true;
    case Failed:
        snprintf(buf, sizeof buf, i18n::tr("Update failed: %s"), g_err.c_str());
        line = buf;
        button = i18n::tr("Try again");
        return true;
    default:
        return false;
    }
}

void start_update()
{
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (g_state != Available && g_state != Failed)
            return;
        g_told_failed = false;
    }
    if (!g_busy.exchange(true))
        if (!start_thread(apply_thread))
            g_busy = false;
}

std::string command(const std::string& arg, const std::string& val)
{
    if (arg == "url" || arg == "testdelay" || arg == "applydelay" || arg == "check" || arg == "apply") {
        if (!unsafe_commands_allowed())
            return "coop.update " + arg + " is disabled outside dev/lab mode";
    }
    if (arg == "url" && !val.empty()) { // tests (BUG-1015): a local release server
        std::lock_guard<std::mutex> l(g_mu);
        g_url = val;
        return "url " + g_url + "\n";
    }
    if (arg == "testdelay" || arg == "applydelay") { // tests (BUG-1015): the windows of the race, widened
        int ms = std::max(0, std::min(20000, atoi(val.c_str())));
        (arg == "testdelay" ? g_test_end_delay_ms : g_test_apply_delay_ms) = ms;
        return arg + " " + std::to_string(ms) + "\n";
    }
    if (arg == "check") {
        if (!g_busy.exchange(true))
            if (!start_thread(check_thread))
                g_busy = false;
        std::string url;
        {
            std::lock_guard<std::mutex> l(g_mu);
            url = g_url;
        }
        return "checking " + url;
    }
    if (arg == "apply") {
        start_update();
        return "updating";
    }
    static const char* names[] = {"idle", "checking", "up to date", "available", "downloading", "ready", "failed"};
    std::lock_guard<std::mutex> l(g_mu);
    return std::string("update: ") + names[g_state] + " running=" + g_version + " latest=" + g_rel.version +
           (g_rel.from_web ? " via=page" : "") +
           " check=" + (g_enabled ? "on" : "off") + " url=" + g_url + (g_err.empty() ? "" : " error=" + g_err) +
           " busy=" + std::to_string((int)g_busy.load()) +
           (g_state == Downloading ? " line='" + download_line() + "'" : std::string());
}

} // namespace autoupdate
