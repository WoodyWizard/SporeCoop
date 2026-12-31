// SporeKit entry point (called by the loader at the exe entry point) and the SkHost table.
#include "core.h"
#include "inifile.h"

#include <atomic>
#include <cstdio>

namespace sk {

SkMod g_kit_mod;
static std::wstring g_game_dir, g_mods_dir;
static std::string g_mods_dir_utf8;
static int g_instance = 1;
static bool g_dev_mode = false;

const std::wstring& game_dir() { return g_game_dir; }
const std::wstring& mods_dirw() { return g_mods_dir; }
int instance_id() { return g_instance; }
bool dev_mode() { return g_dev_mode; }

// mods\*.ini in Unicode (BUG-0142, sporekit/inifile.h; kit.fix iniutf 0: the old ANSI files)
int ini_int(const std::wstring& file, const char* section, const char* key, int def)
{
    return skini::read_int(file, section, key, def);
}

// the kit.fix switches of skini (inifile.cpp is also built into win_tests without SporeKit)
static void ini_fixes()
{
    skini::g_unicode_fix = fixed(g_fix_iniutf);
    skini::g_encode_fix = fixed(g_fix_iniencode);
    skini::g_lock_fix = fixed(g_fix_inilock);
    skini::g_log = [](const std::string& s) { SKLOG(SK_WARN, "%s", s.c_str()); };
}

std::string ini_str(const std::wstring& file, const char* section, const char* key, const char* def)
{
    ini_fixes();
    return skini::read_str(file, section, key, def);
}

bool ini_set_str(const std::wstring& file, const char* section, const char* key, const char* value)
{
    ini_fixes();
    return skini::write_str(file, section, key, value);
}

// ---------------- SkHost implementation ----------------
SK_PRINTF(3, 4) static void h_log(SkMod* m, int lvl, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    logv(m ? m : &g_kit_mod, lvl, fmt, ap);
    va_end(ap);
}
SK_PRINTF(3, 0) static void h_logv(SkMod* m, int lvl, const char* fmt, va_list ap) { logv(m ? m : &g_kit_mod, lvl, fmt, ap); }
static uintptr_t h_sym(const char* n) { return sym(n); }
static int h_sym_require(SkMod* m, const char* const* names, int count)
{
    int miss = 0;
    for (int i = 0; i < count; i++)
        if (!sym(names[i])) {
            logf(m, SK_ERROR, "missing symbol: %s", names[i]);
            miss++;
        }
    return miss;
}
static uintptr_t h_image_base() { return image_base(); }
static uintptr_t h_rebase(uintptr_t va) { return rebase(va); }
static int h_hook_create(SkMod* m, void* t, void* d, void** o) { return hook_create(m, t, d, o); }
static int h_hook_enable(SkMod* m, void* t, int e) { return hook_enable(m, t, e); }
static int h_hook_remove(SkMod* m, void* t) { return hook_remove(m, t); }
static int h_subscribe(SkMod* m, int ev, SkEventFn fn, void* u) { return subscribe(m, ev, fn, u); }
static void h_unsubscribe(SkMod* m, int ev, SkEventFn fn, void* u) { unsubscribe(m, ev, fn, u); }
static int h_command_add(SkMod* m, const char* n, const char* h, SkCommandFn fn, void* u, int f)
{
    return command_add(m, n, h, fn, u, f);
}
SK_PRINTF(2, 3) static void h_out_printf(SkOut* out, const char* fmt, ...)
{
    if (!out)
        return;
    va_list ap;
    va_start(ap, fmt);
    out_vappend(reinterpret_cast<Out*>(out), fmt, ap); // BUG-0388: not cut at 8 KB
    va_end(ap);
}
static int h_command_exec(const char* line, SkOut* out)
{
    std::string o;
    int r = command_exec_line(line, o, true);
    if (out)
        reinterpret_cast<Out*>(out)->text += o;
    return r;
}
static void h_run_on_main(SkTaskFn fn, void* u)
{
    run_on_main_from((const void*)fn, [fn, u] { fn(u); });
}
static std::wstring mod_ini(SkMod* m) { return g_mods_dir + L"\\" + widen(m ? m->name : "sporekit") + L".ini"; }
static int h_config_int(SkMod* m, const char* s, const char* k, int d) { return ini_int(mod_ini(m), s, k, d); }
static void h_config_str(SkMod* m, const char* s, const char* k, const char* d, char* buf, int sz)
{
    std::string v = ini_str(mod_ini(m), s, k, d ? d : "");
    if (sz > 0) {
        size_t n = v.size() < (size_t)sz - 1 ? v.size() : (size_t)sz - 1;
        if (n < v.size())
            while (n > 0 && ((unsigned char)v[n] & 0xC0) == 0x80) // never inside a UTF-8 character
                n--;
        memcpy(buf, v.data(), n);
        buf[n] = 0;
    }
}
static int h_config_set_str(SkMod* m, const char* s, const char* k, const char* v)
{
    ini_fixes();
    return skini::write_str(mod_ini(m), s, k, v) ? 0 : 1;
}
static void h_run_outside_frame(SkTaskFn fn, void* u)
{
    run_outside_frame_from((const void*)fn, [fn, u] { fn(u); });
}
static void* h_d3d_device() { return d3d_device(); }
static void* h_game_window() { return game_window(); }
static uint64_t h_frame_index() { return frame_index(); }
static double h_time() { return now_seconds(); }
static int h_instance() { return g_instance; }
static const char* h_mods_dir() { return g_mods_dir_utf8.c_str(); }
static void h_overlay_text(int x, int y, uint32_t c, const char* t) { overlay_text(x, y, c, t); }
static int h_w2s(const float* w, float* o) { return world_to_screen(w, o); }
static const char* h_exe_sha256()
{
    static std::string h = exe_sha256();
    return h.c_str();
}
static const char* h_kit_version() { return SK_VERSION; }
static const char* h_build_name() { return build_name(); }
static int h_diag_report(const char* reason, char* out, int cap)
{
    try {
        std::string p = diag_write_bundle(reason);
        if (out && cap > 0)
            snprintf(out, (size_t)cap, "%s", p.c_str());
        return (int)p.size();
    } catch (...) {
        if (out && cap > 0)
            out[0] = '\0';
        logf(&g_kit_mod, SK_ERROR, "diag_report failed (out of memory or exception)");
        return 0;
    }
}
static void h_diag_context(SkMod* mod, const char* (*fn)(void*), void* user) { diag_context(mod, fn, user); }
static const char* h_last_problem() { return diag_last_problem(); }
static void h_log_session_clock(double off, int on) { log_session_clock(off, on); }
static void h_diag_headline(SkMod* mod, const char* text) { diag_headline(mod, text); }
static const char* h_diag_files() { return diag_files_text().c_str(); }
static int h_report_shot(const char* tag, const char* caption, char* out, int cap)
{
    return report_shot_request(tag, caption, out, cap);
}
static int h_report_shot_pending() { return report_shot_pending(); }
static const char* h_logs_dir()
{
    static std::string d = diag_logs_dir();
    return d.c_str();
}

static const char* h_symbols_build()
{
    return symbols_build_cstr();
}

static int h_frame_target_get() { return frame_target_now(); }
static int h_frame_target_set(int fps) { return set_frame_target(fps, true); }
static int h_borderless_get() { return borderless_enabled() ? 1 : 0; }
static int h_borderless_set(int on) { return set_borderless(on != 0, true) ? 1 : 0; }
static int h_inside_frame() { return in_frame() ? 1 : 0; }
static void h_run_outside_frame_owned(SkTaskFn fn, SkTaskDestroyFn destroy, void* u)
{
    run_outside_frame_owned_from(fn, destroy, u);
}
static int h_background_mode_get() { return background_mode() ? 1 : 0; }
static int h_background_mode_set(int on)
{
    set_background_mode(on != 0, true);
    return background_mode() ? 1 : 0;
}
static int h_vsync_get() { return vsync_mode(); }
static int h_vsync_set(int mode) { return set_vsync_mode(mode, true); }

SkHost g_host = {
    SK_ABI_VERSION, sizeof(SkHost),
    h_log, h_logv,
    h_sym, h_sym_require, h_image_base, h_rebase,
    h_hook_create, h_hook_enable, h_hook_remove,
    h_subscribe, h_unsubscribe,
    h_command_add, h_out_printf, h_command_exec,
    h_run_on_main,
    h_config_int, h_config_str,
    h_d3d_device, h_game_window, h_frame_index, h_time, h_instance, h_mods_dir,
    h_overlay_text, h_w2s,
    h_exe_sha256,
    cheat_register,
    screen_size,
    h_run_outside_frame,
    h_config_set_str,
    ui_winproc_new,
    ui_winproc_disable,
    h_symbols_build,
    h_kit_version,
    h_build_name,
    h_diag_report,
    h_diag_context,
    h_logs_dir,
    h_last_problem,
    h_log_session_clock,
    h_diag_headline,
    h_diag_files,
    h_report_shot,
    h_report_shot_pending,
    overlay_tris,
    h_frame_target_get,
    h_frame_target_set,
    h_borderless_get,
    h_borderless_set,
    h_inside_frame,
    h_run_outside_frame_owned,
    h_background_mode_get,
    h_background_mode_set,
    h_vsync_get,
    h_vsync_set,
};

} // namespace sk

using namespace sk;

// ---- a packed exe (Steam DRM): the game-specific part of the boot waits for the unpacked code ----
// The loader runs the boot at the exe's entry point, which in a SteamStub exe is the unpacker in
// .bind: the game's .text is still encrypted there. The first call the game's own CRT start code
// makes (__security_init_cookie: GetSystemTimeAsFileTime; GetStartupInfoA as a second chance),
// coming from .text, is after the unpacking and before anything of the game runs: the symbols
// are checked and loaded there, then the lifecycle hooks and the mods (docs/05-re-notes.md 5.1.2).
// BUG-2008: Spore imports GetStartupInfoA (not W), and Win10/11 / Proton Experimental forward
// kernel32 exports to kernelbase.dll, so watch both modules independently and clean up once done.
static std::atomic<bool> g_late_done{false};
static uintptr_t g_text_lo, g_text_hi;
using GetSystemTimeAsFileTime_t = void(WINAPI*)(LPFILETIME);
using GetStartupInfoA_t = void(WINAPI*)(LPSTARTUPINFOA);
static GetSystemTimeAsFileTime_t o_GetSystemTimeAsFileTime_k32;
static GetSystemTimeAsFileTime_t o_GetSystemTimeAsFileTime_kb;
static GetStartupInfoA_t o_GetStartupInfoA_k32;
static GetStartupInfoA_t o_GetStartupInfoA_kb;
static void* g_late_targets[4];
static int g_late_target_count;

static void late_boot_remove()
{
    // hook_remove parks each stub back to its trampoline (BUG-0202) without freeing trampolines,
    // so unhooking inside the active detour is safe while o_* stays valid for the current call.
    for (int i = 0; i < g_late_target_count; i++) {
        if (g_late_targets[i]) {
            hook_remove(&g_kit_mod, g_late_targets[i]);
            g_late_targets[i] = nullptr;
        }
    }
    g_late_target_count = 0;
}

static void late_boot(uintptr_t caller)
{
    if (g_late_done.load(std::memory_order_acquire) || caller < g_text_lo || caller >= g_text_hi)
        return;
    if (g_late_done.exchange(true, std::memory_order_acq_rel))
        return;
    late_boot_remove();
    SKLOG(SK_INFO, "the game's code runs (first call from 0x%08X): the game-specific boot", (unsigned)caller);
    watchdog_mark("symbols");
    if (symbols_pending())
        symbols_try_unpacked();
    SKLOG(SK_INFO, "game build: %s", build_name());
    watchdog_mark("mods");
    gamehooks_install();
    mods_load_all();
    watchdog_mark("game");
    SKLOG(SK_INFO, "late boot complete");
}

static void WINAPI h_GetSystemTimeAsFileTime_k32(LPFILETIME ft)
{
    late_boot((uintptr_t)__builtin_return_address(0));
    o_GetSystemTimeAsFileTime_k32(ft);
}

static void WINAPI h_GetSystemTimeAsFileTime_kb(LPFILETIME ft)
{
    late_boot((uintptr_t)__builtin_return_address(0));
    o_GetSystemTimeAsFileTime_kb(ft);
}

static void WINAPI h_GetStartupInfoA_k32(LPSTARTUPINFOA si)
{
    late_boot((uintptr_t)__builtin_return_address(0));
    o_GetStartupInfoA_k32(si);
}

static void WINAPI h_GetStartupInfoA_kb(LPSTARTUPINFOA si)
{
    late_boot((uintptr_t)__builtin_return_address(0));
    o_GetStartupInfoA_kb(si);
}

static bool late_boot_install()
{
    auto* base = (uint8_t*)GetModuleHandleW(nullptr);
    auto* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sec[i].Name, ".text\0\0\0", 8)) {
            g_text_lo = (uintptr_t)base + sec[i].VirtualAddress;
            g_text_hi = g_text_lo + sec[i].Misc.VirtualSize;
        }
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    void* t_k32 = k32 ? (void*)GetProcAddress(k32, "GetSystemTimeAsFileTime") : nullptr;
    void* t_kb = kb ? (void*)GetProcAddress(kb, "GetSystemTimeAsFileTime") : nullptr;
    void* s_k32 = k32 ? (void*)GetProcAddress(k32, "GetStartupInfoA") : nullptr;
    void* s_kb = kb ? (void*)GetProcAddress(kb, "GetStartupInfoA") : nullptr;
    g_late_target_count = 0;
    auto try_hook = [&](void* target, void* detour, void** orig) {
        if (!target || g_late_target_count >= 4)
            return;
        for (int i = 0; i < g_late_target_count; i++)
            if (g_late_targets[i] == target)
                return;
        if (hook_create(&g_kit_mod, target, detour, orig) == 0)
            g_late_targets[g_late_target_count++] = target;
    };
    if (g_text_lo) {
        try_hook(t_k32, (void*)h_GetSystemTimeAsFileTime_k32, (void**)&o_GetSystemTimeAsFileTime_k32);
        if (t_kb && t_kb != t_k32)
            try_hook(t_kb, (void*)h_GetSystemTimeAsFileTime_kb, (void**)&o_GetSystemTimeAsFileTime_kb);
        try_hook(s_k32, (void*)h_GetStartupInfoA_k32, (void**)&o_GetStartupInfoA_k32);
        if (s_kb && s_kb != s_k32)
            try_hook(s_kb, (void*)h_GetStartupInfoA_kb, (void**)&o_GetStartupInfoA_kb);
    }
    bool ok = g_late_target_count > 0;
    SKLOG(ok ? SK_INFO : SK_ERROR, "late boot: %s (%d hooks, game code 0x%08X..0x%08X)",
          ok ? "waiting for the game's first call" : "cannot watch for the game's code", g_late_target_count,
          (unsigned)g_text_lo, (unsigned)g_text_hi);
    return ok;
}

extern "C" __declspec(dllexport) int __cdecl sporekit_boot(HMODULE loader)
{
    (void)loader;
    static bool booted = false;
    if (booted)
        return 0;
    booted = true;
    set_main_thread();

    wchar_t exe[MAX_PATH] = L"";
    DWORD exe_len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_game_dir = (exe_len > 0 && exe_len < MAX_PATH) ? std::wstring(exe, exe_len) : std::wstring();
    size_t slash = g_game_dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        g_game_dir.resize(slash);
    g_mods_dir = g_game_dir + L"\\mods";
    g_mods_dir_utf8 = narrow(g_mods_dir);
    CreateDirectoryW(g_mods_dir.c_str(), nullptr);
    CreateDirectoryW((g_mods_dir + L"\\logs").c_str(), nullptr);

    char env[16] = {0};
    bool has_env_instance = GetEnvironmentVariableA("SPOREKIT_INSTANCE", env, sizeof env) > 0 && env[0] != '\0';
    if (has_env_instance)
        g_instance = atoi(env) > 0 ? atoi(env) : 1;
    // Bottles filters environment variables, so also accept a command line switch:
    //   SporeApp.exe -sporekit-instance:2
    const wchar_t* cmdline = GetCommandLineW();
    bool has_cli_instance = false;
    if (const wchar_t* p = cmdline ? wcsstr(cmdline, L"-sporekit-instance:") : nullptr) {
        has_cli_instance = true;
        g_instance = _wtoi(p + 19) > 0 ? _wtoi(p + 19) : 1;
    }
    bool has_cli_profile = cmdline && wcsstr(cmdline, L"-sporekit-profile:") != nullptr;
    g_dev_mode = has_env_instance || has_cli_instance || has_cli_profile;

    g_kit_mod.name = "sporekit";
    g_kit_mod.builtin = true;
    std::wstring ini = g_mods_dir + L"\\sporekit.ini";
    g_log_level = ini_int(ini, "sporekit", "log_level", SK_DEBUG);
    std::wstring logname = g_instance > 1 ? L"\\logs\\sporekit." + std::to_wstring(g_instance) + L".log"
                                          : L"\\logs\\sporekit.log";
    log_init(g_mods_dir + logname);
    SKLOG(SK_INFO, "SporeKit %s booting (instance %d, pid %lu)", SK_VERSION, g_instance,
          GetCurrentProcessId());

    diag_read_last_problem(); // the previous run crashed / hung: its archive, told to the player
    report_shot_boot();       // the newest report screenshots stay, unfinished ones go
    watchdog_start();
    exceptions_install();
    watchdog_mark("hooks_init");
    hooks_init();
    diag_install(); // the crash report, the environment into the log
    watchdog_mark("symbols");
    symbols_load();
    if (!symbols_pending())
        SKLOG(SK_INFO, "game build: %s", build_name());
    // [sporekit] defer_symbols=1: the late boot of a packed exe on any exe (tests of the path)
    bool late = symbols_pending() || ini_int(ini, "sporekit", "defer_symbols", 0) != 0;
    watchdog_mark("instance");
    instance_install();
    focus_install_hooks();
    watchdog_mark("d3d9");
    d3d9_install();
    if (!late)
        gamehooks_install();
    register_builtin_commands();
    cheats_register_builtin();
    // Disabled by default for normal play; auto-enabled in lab/dev runs (-sporekit-profile,
    // -sporekit-instance, SPOREKIT_INSTANCE) or when console_enable=1 is explicitly set.
    int cfg_port = ini_int(ini, "sporekit", "console_port", 0);
    bool cfg_enable = ini_int(ini, "sporekit", "console_enable", 0) != 0;
    int port = 0;
    if ((g_dev_mode || cfg_enable) && cfg_port >= 0) {
        int base_port = cfg_port > 0 ? cfg_port : 47800;
        port = base_port + (g_instance - 1);
    }
    watchdog_mark("console");
    if (port > 0 && port <= 65535)
        console_start(port);
    else
        SKLOG(SK_INFO, "console: disabled (normal play; set console_enable=1 or start with -sporekit-profile / -sporekit-instance to enable)");
    if (late && late_boot_install()) {
        SKLOG(SK_INFO, "boot complete (the game-specific part waits for the game's code)");
        return 0;
    }
    g_late_done.store(true, std::memory_order_release);
    if (late)
        gamehooks_install();
    watchdog_mark("mods");
    mods_load_all();
    watchdog_mark("game");
    SKLOG(SK_INFO, "boot complete");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(inst);
    return TRUE;
}
