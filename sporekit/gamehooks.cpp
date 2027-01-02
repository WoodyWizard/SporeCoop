// Game lifecycle hooks and a few game-aware helpers used by the devkit.
#include "core.h"

#include <atomic>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "../sdk/include/sporekit_game.hpp"

using namespace skg;

namespace sk {

typedef bool(SK_THISCALL* PreInit_t)(void*, int, int);
typedef bool(SK_THISCALL* Init1_t)(void*, int);
typedef bool(SK_THISCALL* Shutdown_t)(void*);

static PreInit_t o_PreInit;
static Init1_t o_AppSysInit, o_SporeAppInit;
static Shutdown_t o_Shutdown;

static void log_preinit_failure()
{
    wchar_t cwd[MAX_PATH * 2] = {};
    DWORD cwd_n = GetCurrentDirectoryW(MAX_PATH * 2, cwd);
    std::string cwd_s = cwd_n && cwd_n < MAX_PATH * 2 ? narrow(std::wstring(cwd, cwd_n))
                                                      : "(err " + std::to_string(GetLastError()) + ")";
    const wchar_t* cmd_w = GetCommandLineW();
    std::string cmd_s = cmd_w ? narrow(cmd_w) : "";

    std::string reg_s;
    HKEY hk = nullptr;
    LONG ro = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Electronic Arts\\SPORE", 0, KEY_QUERY_VALUE, &hk);
    if (ro != ERROR_SUCCESS) {
        reg_s = "open_err=" + std::to_string((unsigned long)ro);
    } else {
        DWORD type = 0, cb = 0;
        LONG rq = RegQueryValueExW(hk, L"DataDir", nullptr, &type, nullptr, &cb);
        if (rq != ERROR_SUCCESS) {
            reg_s = "query_err=" + std::to_string((unsigned long)rq);
        } else if (type == REG_SZ || type == REG_EXPAND_SZ) {
            std::wstring val(cb / sizeof(wchar_t) + 1, L'\0');
            DWORD cb2 = (DWORD)(val.size() * sizeof(wchar_t));
            rq = RegQueryValueExW(hk, L"DataDir", nullptr, &type, (LPBYTE)val.data(), &cb2);
            if (rq == ERROR_SUCCESS) {
                val.resize(wcsnlen(val.c_str(), val.size()));
                reg_s = "'" + narrow(val) + "' (type=" + std::to_string((unsigned long)type) +
                        ", len=" + std::to_string(val.size()) + ")";
            } else {
                reg_s = "read_err=" + std::to_string((unsigned long)rq);
            }
        } else {
            reg_s = "type=" + std::to_string((unsigned long)type) + " bytes=" + std::to_string((unsigned long)cb);
        }
        RegCloseKey(hk);
    }

    auto read_game_dir = [](const char* sym_name, std::wstring& out_w) -> std::string {
        uintptr_t fn = sym(sym_name);
        if (!fn)
            return "(no sym)";
        const wchar_t* p = cdecl_call<const wchar_t*>(fn);
        if (!p)
            return "(null)";
        if (!readable(p, sizeof(wchar_t)))
            return "(unreadable)";
        size_t len = 0;
        while (len < MAX_PATH * 2 && readable(p + len, sizeof(wchar_t)) && p[len] != L'\0')
            len++;
        out_w.assign(p, len);
        return "'" + narrow(out_w) + "' (len=" + std::to_string(len) + ")";
    };

    std::wstring app_w, data_w;
    std::string app_s = read_game_dir("SporeCoop::Paths_GetAppDir", app_w);
    std::string data_s = read_game_dir("SporeCoop::Paths_GetDataDir", data_w);

    auto fmt_attr = [](const std::wstring& p) -> std::string {
        if (p.empty())
            return "empty";
        SetLastError(0);
        DWORD a = GetFileAttributesW(p.c_str());
        DWORD e = GetLastError();
        char b[96];
        if (a == INVALID_FILE_ATTRIBUTES)
            snprintf(b, sizeof b, "INVALID (err=%lu)", (unsigned long)e);
        else
            snprintf(b, sizeof b, "0x%08lX (dir=%d)", (unsigned long)a, (a & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0);
        return b;
    };

    std::wstring sibling_data = game_dir();
    size_t slash = sibling_data.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        sibling_data.resize(slash);
    sibling_data += L"\\Data";

    SKLOG(SK_WARN, "PreInit diag: cwd='%s' cmd='%s'", cwd_s.c_str(), cmd_s.c_str());
    SKLOG(SK_WARN, "PreInit diag: reg DataDir=%s; AppDir=%s; DataDir=%s", reg_s.c_str(), app_s.c_str(), data_s.c_str());
    SKLOG(SK_WARN, "PreInit diag: attr(DataDir)=%s; attr(<game>\\Data)=%s", fmt_attr(data_w).c_str(),
          fmt_attr(sibling_data).c_str());
}

static bool SK_THISCALL h_PreInit(void* self, int a, int b)
{
    watchdog_mark("PreInit");
    bool r = o_PreInit(self, a, b);
    watchdog_mark("PreInit done");
    SKLOG(SK_INFO, "App::cAppSystem::PreInit -> %d", (int)r);
    if (!r)
        log_preinit_failure();
    fire(SK_EV_APP_PREINIT, nullptr);
    return r;
}

static bool SK_THISCALL h_AppSysInit(void* self, int a)
{
    watchdog_mark("AppSystem::Init");
    bool r = o_AppSysInit(self, a);
    watchdog_mark("AppSystem::Init done");
    SKLOG(SK_INFO, "App::cAppSystem::Init -> %d", (int)r);
    fire(SK_EV_APP_INIT, nullptr);
    return r;
}

static bool SK_THISCALL h_SporeAppInit(void* self, int a)
{
    // tests (BUG-0521): mods\test-initfail-<instance> (read and removed here) makes the game's start fail
    // as it did on a player's PC: Init returns 0 before doing anything (a 0 after a full Init makes the
    // game's teardown fault, not the clean ExitProcess(0) of that PC). "off" in it: kit.fix initfail off;
    // "postinit" in it: kit.fix postinit off (BUG-1021)
    bool fail_test = false;
    std::wstring marker = mods_dirw() + L"\\test-initfail-" + std::to_wstring(instance_id());
    if (GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES) {
        char b[64] = {};
        if (FILE* f = _wfopen(marker.c_str(), L"rb")) {
            fread(b, 1, sizeof b - 1, f);
            fclose(f);
        }
        DeleteFileW(marker.c_str());
        if (!strncmp(b, "off", 3))
            g_fix_initfail.on = 0;
        if (strstr(b, "postinit"))
            g_fix_postinit.on = 0;
        fail_test = true;
        SKLOG(SK_WARN, "tests: this start is made to fail (BUG-0521, initfail %s)", g_fix_initfail.on ? "on" : "off");
    }
    watchdog_mark("SporeApp::Init");
    bool r = fail_test ? false : o_SporeAppInit(self, a);
    watchdog_mark("SporeApp::Init done");
    SKLOG(SK_INFO, "App::cSporeApp::Init -> %d", (int)r);
    if (!r)
        diag_init_failed(r ? 1 : 0); // BUG-0521
    // BUG-1021: "main menu ready" only after a start that worked: a subscriber would run on a half-initialised game
    // that is about to exit. `kit.fix postinit 0`: fired whatever Init returned, as before
    if (r || !fixed(g_fix_postinit)) {
        // Mark deferred ModAPI-coexistence hooks ready to flush on the first main-loop CanvasTick,
        // AFTER SporeModAPI's outer cSporeApp::Init detour finishes running all AddPostInitFunction callbacks.
        hooks_mark_post_init_ready();
        SKLOG(SK_INFO, "SK_EV_POST_INIT fired");
        fire(SK_EV_POST_INIT, nullptr);
    } else
        SKLOG(SK_INFO, "SK_EV_POST_INIT not fired: the game's own Init failed (BUG-1021)");
    return r;
}

// App::Canvas::Tick: thiscall(canvas), plain ret, returns bool (AL), once per pass of the game loop (it pumps the
// window messages; minimized it sleeps 200 ms). The frame source when Present is lost (d3d9hook.cpp).
typedef bool(SK_THISCALL* CanvasTick_t)(void*);
static CanvasTick_t o_CanvasTick;
static bool SK_THISCALL h_CanvasTick(void* self)
{
    if (hooks_has_deferred_ready())
        hooks_flush_deferred();
    bool r = o_CanvasTick(self);
    watchdog_loop_tick();
    frame_from_game_loop();
    return r;
}

static bool SK_THISCALL h_Shutdown(void* self)
{
    SKLOG(SK_INFO, "App::cSporeApp::Shutdown");
    fire(SK_EV_SHUTDOWN, nullptr);
    mods_shutdown();
    return o_Shutdown(self);
}

static void try_hook(const char* name, void* detour, void** orig)
{
    uintptr_t a = sym(name);
    if (!a) {
        SKLOG(SK_WARN, "lifecycle hook skipped, symbol missing: %s", name);
        return;
    }
    hook_create(&g_kit_mod, (void*)a, detour, orig);
}

bool gamehooks_install()
{
    try_hook("App::cAppSystem::PreInit", (void*)h_PreInit, (void**)&o_PreInit);
    try_hook("App::cAppSystem::Init", (void*)h_AppSysInit, (void**)&o_AppSysInit);
    try_hook("App::cSporeApp::Init", (void*)h_SporeAppInit, (void**)&o_SporeAppInit);
    try_hook("App::cSporeApp::Shutdown", (void*)h_Shutdown, (void**)&o_Shutdown);
    try_hook("App::Canvas::Tick", (void*)h_CanvasTick, (void**)&o_CanvasTick);
    return true;
}

// ---- helpers ----
uint32_t game_mode_id()
{
    uintptr_t get = sym("App::IGameModeManager::Get");
    if (!get)
        return 0;
    void* mgr = cdecl_call<void*>(get);
    if (!mgr)
        return 0;
    return vcall<uint32_t>(mgr, 0x38 / 4); // GetActiveModeID
}

// BUG-1022: the mode for reports written off the main thread, cached by the main thread (frame_common)
static std::atomic<uint32_t> g_mode_cached{0};
void game_mode_cache_tick() { g_mode_cached = game_mode_id(); }
uint32_t game_mode_cached() { return g_mode_cached; }

const char* game_mode_name(uint32_t id)
{
    switch (id) {
    case 0: return "none";
    case 0x1654C00: return "Cell";
    case 0x1654C01: return "Creature";
    case 0x1654C02: return "Tribe";
    case 0x1654C04: return "Civ";
    case 0x1654C05: return "Space";
    case 0x1654C06: return "GameEditMode";
    case 0x1654C08: return "LoadGame";
    case 0x1654C10: return "Scenario";
    case 0x00DBDBA1: return "Editor";
    case 0x2CCD1D2: return "GalaxyGameEntry";
    case 0x8916F92D: return "Cinematics";
    default: return "unknown";
    }
}

// cViewer (IGameModeManager vtable 0x58): +0x00 camera-to-world matrix, rows are
// right, forward, up, position. cViewer+0x170 -> Camera: viewWindow (half size at
// distance 1) at +0x5C, D3DVIEWPORT9 at +0x78. See docs/05-re-notes.md.
struct GameView {
    float V[16];
    float vw[2];
    uint32_t vp[4];
};

static bool read_view(GameView& g)
{
    uintptr_t get = sym("App::IGameModeManager::Get");
    if (!get)
        return false;
    void* mm = cdecl_call<void*>(get);
    if (!mm || !readable(mm, 4) || !readable(*(void**)mm, 0x5C))
        return false;
    void* viewer = vcall<void*>(mm, 0x58 / 4);
    if (!viewer || !readable(viewer, 0x174))
        return false;
    const float* cam = field<const float*>(viewer, 0x170);
    if (!cam || !readable(cam, 0x88))
        return false;
    memcpy(g.V, viewer, sizeof g.V);
    g.vw[0] = cam[0x5C / 4], g.vw[1] = cam[0x60 / 4];
    memcpy(g.vp, &cam[0x78 / 4], sizeof g.vp);
    return true;
}

static int project_view(const GameView& g, const float* w, float* out)
{
    const float* V = g.V;
    float d[3] = {w[0] - V[12], w[1] - V[13], w[2] - V[14]};
    float x = d[0] * V[0] + d[1] * V[1] + d[2] * V[2];
    float z = d[0] * V[4] + d[1] * V[5] + d[2] * V[6];
    float y = d[0] * V[8] + d[1] * V[9] + d[2] * V[10];
    if (z < 0.1f)
        return 0;
    float vwx = g.vw[0], vwy = g.vw[1];
    const uint32_t* vp = g.vp;
    if (vwx <= 0 || vwy <= 0 || !vp[2] || !vp[3])
        return 0;
    float nx = x / (z * vwx), ny = y / (z * vwy);
    out[0] = vp[0] + (nx + 1.f) * 0.5f * vp[2];
    out[1] = vp[1] + (1.f - ny) * 0.5f * vp[3];
    return nx > -1.2f && nx < 1.2f && ny > -1.2f && ny < 1.2f;
}

int world_to_screen_game(const float* w, float* out)
{
    GameView g;
    if (!read_view(g))
        return 0;
    return project_view(g, w, out);
}

// ---- BUG-0948: the camera the frame was drawn with ----
// The overlay pass runs in Present after the game drew the frame. While the camera turned, the name tags stood 230 px
// and more beside their creature or over empty ground: the game draws a frame with the viewer as it was at the frame
// before's Present (every D3D view matrix it set in a frame was that viewer, lab 2026-11-12 lane 4: kit.cam) and moves
// the viewer to the next camera step before Present, so the viewer read in the overlay pass is one step ahead of the
// picture. The viewer is copied at the game's first SetTransform(VIEW) after a Present (d3d9hook.cpp), and the overlay
// pass projects with that copy. `kit.fix drawncam 0`: the viewer at Present, as before.
static std::mutex g_drawn_mu;
static GameView g_drawn;
static bool g_drawn_ok;
static uint64_t g_drawn_takes, g_drawn_frames, g_drawn_moved;
static float g_drawn_last_px, g_drawn_max_px;

void drawn_view_take()
{
    GameView v;
    bool ok = read_view(v);
    std::lock_guard<std::mutex> lk(g_drawn_mu);
    if (ok)
        g_drawn = v;
    g_drawn_ok = ok;
    g_drawn_takes++;
}
void drawn_view_drop()
{
    std::lock_guard<std::mutex> lk(g_drawn_mu);
    g_drawn_ok = false;
}

// at the overlay pass: how far the viewer at Present is from the copy (kit.cam): a point 10 m ahead of the copy and off
// its middle (the orbit camera looks at the avatar: a point straight ahead stays in the middle), projected with both
void drawn_view_measure()
{
    GameView drawn;
    {
        std::lock_guard<std::mutex> lk(g_drawn_mu);
        if (!g_drawn_ok)
            return;
        drawn = g_drawn;
    }
    GameView now;
    if (!read_view(now))
        return;
    const float* V = drawn.V;
    float p[3], a[2] = {0, 0}, b[2] = {0, 0};
    for (int i = 0; i < 3; i++)
        p[i] = V[12 + i] + V[4 + i] * 10.f + V[i] * 3.f + V[8 + i] * 2.f;
    project_view(drawn, p, a);
    bool jumped = !project_view(now, p, b) && memcmp(now.V, drawn.V, sizeof now.V);
    float d = jumped ? 1e4f : std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]));
    std::lock_guard<std::mutex> lk(g_drawn_mu);
    g_drawn_frames++;
    g_drawn_last_px = d;
    if (jumped) {
        g_drawn_moved++;
        return;
    }
    if (d > 0.5f)
        g_drawn_moved++;
    g_drawn_max_px = std::max(g_drawn_max_px, d);
}

std::string drawn_view_text(bool reset)
{
    uint64_t takes, frames, moved;
    float last_px, max_px;
    bool have;
    {
        std::lock_guard<std::mutex> lk(g_drawn_mu);
        takes = g_drawn_takes;
        frames = g_drawn_frames;
        moved = g_drawn_moved;
        last_px = g_drawn_last_px;
        max_px = g_drawn_max_px;
        have = g_drawn_ok;
        if (reset)
            g_drawn_frames = g_drawn_moved = 0, g_drawn_max_px = 0;
    }
    char b[320];
    snprintf(b, sizeof b, "drawncam fix=%d copies=%llu overlay_frames=%llu moved=%llu last_px=%.1f max_px=%.1f have=%d",
             (int)fixed(g_fix_drawncam), (unsigned long long)takes, (unsigned long long)frames,
             (unsigned long long)moved, last_px, max_px, (int)have);
    return b;
}

int world_to_screen_drawn(const float* w, float* out)
{
    GameView view;
    bool ok;
    {
        std::lock_guard<std::mutex> lk(g_drawn_mu);
        ok = g_drawn_ok;
        if (ok)
            view = g_drawn;
    }
    if (!ok)
        return world_to_screen_game(w, out);
    return project_view(view, w, out);
}

bool cheat_exec(const char* line)
{
    uintptr_t get = sym("App::ICheatManager::Get");
    if (!get)
        return false;
    void* cm = cdecl_call<void*>(get);
    if (!cm)
        return false;
    return vcall<bool>(cm, 0x20 / 4, line); // ProcessLine(const char*)
}

} // namespace sk
