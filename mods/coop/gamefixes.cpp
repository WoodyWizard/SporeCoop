#include "gamefixes.h"
#include "pause_guard_rt.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "call_guard.h"
#include "civ_editors.h"
#include "creations.h"
#include "fixes.h"
#include "game.h"
#include "sporekit_game.hpp"
#include "modes.h"
#include "world.h"

namespace gamefixes {

static const SkHost* H;
static SkMod* M;
using skg::readable;

// The texture job of a terrain sphere (docs/re/space.md 8.3): a one-shot render layer that the
// sphere queues in the render manager to draw its planet textures face by face (pass +0x10 0..3,
// cube face +0x14 0..5). Its DrawLayer (vtable slot 3, thiscall, 4 arguments, ret 0x10) reads the
// sphere (+0xC) without checks: the terrain state (sphere+0x20C, the sphere's vt 0x10) and the face
// render targets (sphere+0x148/+0x160 [face]). While a save loaded from the galaxy menu the game drew
// such a job for a sphere whose state and targets were already gone: first-chance AVs at 0xFB89D0
// (cTerrainStateMgr_GetTemperatureScore, ecx 0) and 0xF9E660 (the face target). The job's vtable
// slot goes to this guard, which skips the draw (as the game's own early return when +0x20 is
// null) when anything it reads is missing.
using DrawLayerFn = void(__thiscall*)(void*, int, int, void*, void*);
static DrawLayerFn g_draw_orig;
static uintptr_t* g_draw_slot;
static std::atomic<unsigned> g_skipped{0};
static std::string g_last; // the last skipped job (main thread only)

template <class T> static T at(const void* p, size_t off) { return p ? *(const T*)((const uint8_t*)p + off) : T{}; }

static bool sphere_ready(const void* job, const uint8_t* sphere)
{
    if (!sphere || !at<void*>(sphere, 0x20C))
        return false;
    int pass = at<int>(job, 0x10), face = at<int>(job, 0x14);
    if (pass >= 0 && pass <= 2 && face >= 0 && face < 6) {
        if (!at<void*>(sphere, 0x160 + 4 * face))
            return false;
        if (pass == 2 && !at<void*>(sphere, 0x148 + 4 * face))
            return false;
    }
    return true;
}

static void __fastcall draw_layer_guard(void* job, void*, int flags, int index, void* viewers, void* engine)
{
    const uint8_t* sphere = at<const uint8_t*>(job, 0xC);
    if (!at<void*>(job, 0x20) || sphere_ready(job, sphere)) {
        g_draw_orig(job, flags, index, viewers, engine);
        return;
    }
    if (sphere)
        *(int*)(sphere + 0x8A4) = -1; // what DrawLayer does first: this job is no longer queued
    unsigned n = ++g_skipped;
    if (n > 8)
        return;
    char b[320];
    snprintf(b, sizeof b,
             "job %p sphere %p pass %d face %d state %p targets %p/%p sphere job %p id %d tid %lu",
             job, sphere, at<int>(job, 0x10), at<int>(job, 0x14), sphere ? at<void*>(sphere, 0x20C) : nullptr,
             sphere ? at<void*>(sphere, 0x148 + 4 * (at<int>(job, 0x14) & 7)) : nullptr,
             sphere ? at<void*>(sphere, 0x160 + 4 * (at<int>(job, 0x14) & 7)) : nullptr,
             sphere ? at<void*>(sphere, 0x8A0) : nullptr, sphere ? at<int>(sphere, 0x8A4) : 0, GetCurrentThreadId());
    g_last = b;
    H->log(M, SK_WARN, "game fixes: skipped a planet texture job of a terrain sphere without terrain (%s)", b);
}

// The tribe stage's setup (TribeGame_Setup 0xCD78E0, one step after a load) points a simulator
// camera object ([0x167FAAC], null in the galaxy menu) at the tribe: LookAt (0xB12CE0, thiscall,
// 3 arguments) and then 0xB13A60 (thiscall, none) on it without a check. A guest of a 4-player tribe
// session got an AV there twice (0xB12D32, data 0x2B4: the object was null, a quit or load had come
// while the stage was still setting up). Both are skipped while the object is null.
using LookAtFn = void(__thiscall*)(void*, void*, int, int);
using CamUpdateFn = void(__thiscall*)(void*);
static LookAtFn g_lookat_orig;
static CamUpdateFn g_camupd_orig;
static std::atomic<unsigned> g_cam_skipped{0};
// BUG-0167 (0.7.11 N1): the guard as a lab switch; off calls the game's LookAt / 0xB13A60 on the null camera as before
// d605e96 (an access violation in the tribe setup: only for the FAIL side of coop_tribe_camera_null.py)
static bool g_cam_guard_fix = true;
COOP_FIX_UNSAFE("tribe.camera_guard", "BUG-0167", g_cam_guard_fix,
                "gamefixes: the tribe setup's LookAt / camera update are skipped while the simulator camera is null");

static void __fastcall lookat_guard(void* obj, void*, void* target, int a, int instant)
{
    if (!obj && g_cam_guard_fix) {
        // BUG-0656: the reason in the line: all 7 lab cases (2026-11-01..05) had the galaxy menu intro (8915F9BB)
        // playing into the stage (BUG-0607 / BUG-0626; none in 1905 Tribe loads since that fix)
        if (++g_cam_skipped <= 4)
            H->log(M, SK_WARN, "game fixes: skipped the tribe camera set-up without a simulator camera (mode %08X, cinematic %08X)",
                   game::mode_id(), world::cinematic_id());
        return;
    }
    if (!obj)
        H->log(M, SK_WARN, "game fixes: tribe camera guard off: the tribe setup points a null simulator camera (mode %08X)",
               game::mode_id());
    g_lookat_orig(obj, target, a, instant);
}

static void __fastcall camupd_guard(void* obj, void*)
{
    if (obj || !g_cam_guard_fix)
        g_camupd_orig(obj);
}

// The end of the respawn caption CVG2SPG(_short) (message 0x44F1189 in the cSimulatorSpaceGame
// handler 0x100B730, at 0x100C513) calls 0xFF59D0 (thiscall, no arguments: clears the set at +0x1E4
// that 0xFF5D90, which starts that caption, filled) on [cSimulatorSpaceGame+0x54], the high-LOD planet
// simulation, without a check. The pointer is null in a star system: a ship that left the planet while
// the caption played (or died there, or a jump of the partner took it away) faulted at 0x7CFCC0 (data
// 0x1E4) and the dispatch of that message stopped, so a death caption ended by the same OK never
// respawned the ship (docs/re/space.md 7.2.1). Without a planet there is nothing to clear: skip it.
using PlanetClearFn = void(__thiscall*)(void*);
static PlanetClearFn g_planet_clear_orig;
static std::atomic<unsigned> g_planet_clear_skipped{0};

static void __fastcall planet_clear_guard(void* sim, void*)
{
    if (sim) {
        g_planet_clear_orig(sim);
        return;
    }
    if (++g_planet_clear_skipped <= 4)
        H->log(M, SK_WARN, "game fixes: the end of the respawn caption without a planet (cleanup skipped)");
}

// Alt+Shift+Enter is the game's "next display adapter" key (AppShortcuts_OnKeyDown 0x814180 ->
// cAppSystem vt 0x68, flag +0x172). With two or more adapters (two monitors, or an integrated and
// a dedicated GPU) cAppSystem::Update then recreates the D3D9 device on the next one
// (Renderer_SetVideoMode 0x75E9A0), and Spore's own code for that is broken: ReleaseShaders
// (0x70E550) visits StandardShaders that its list holds twice and faults at 0x7777BE reading
// 0xFFFE0310 (a players' crash report, 2026-10-25; reproduced with SporeKit alone, no mod), and
// with that fixed the next frame calls Lock on a vertex buffer of the old device (a call through 0
// at 0x11F36A1). docs/re/graphics.md. A player gets there with Shift still held on Alt+Enter (Alt+
// Shift is also Windows' keyboard layout switch): the key toggles fullscreen like Alt+Enter instead
// (cAppSystem vt 0x64, flag +0x171).
using AppFlagFn = void(__thiscall*)(void*);
static AppFlagFn g_next_adapter_orig, g_toggle_fullscreen;
static std::atomic<unsigned> g_adapter_keys{0};
static bool g_adapter_fix = true; // off: the game's own next-adapter switch (faults at 0x7777BE, tests)
COOP_FIX("game.adapter_key", "BUG-0012", g_adapter_fix, "gamefixes: Alt+Shift+Enter toggles fullscreen, not the game's next-adapter switch");

static void __fastcall next_adapter_guard(void* app, void*)
{
    if (!g_adapter_fix) {
        g_next_adapter_orig(app);
        return;
    }
    if (++g_adapter_keys <= 4)
        H->log(M, SK_WARN, "game fixes: Alt+Shift+Enter (next display adapter) crashes Spore: toggling fullscreen instead");
    g_toggle_fullscreen(app);
}

// BUG-0270: the window manager's modal window (cWindowManager +0x82C, the window PushModal (WM vt
// 0x74) set; +0x830 its handler; +0x81C the list of modal windows under it) can point to a window
// the game already destroyed. Then the first mouse message (cWindowManager::Update -> ProcessMessage
// -> UpdateHover 0x958FB0) calls through the dead object's vtable: a guest loading a shared Space
// world after a forced leave to the galaxy menu faulted at 0x65 (eax 0x65: the destroyed object's
// vtable is the refcounted base 0x13EB92C, whose slot 0xF8 is past its end) and the rest of that
// frame's UI messages were lost. Before each UpdateHover the guard checks that the modal window's
// vtable slots 0xC4 and 0xF8 (the two UpdateHover calls) lead into executable code; when not, the
// modal window is dropped (as PopModal of the last one does, without calling its dead handler).
using HoverFn = void*(__thiscall*)(void*, void*, int);
static HoverFn g_hover_orig;
static std::atomic<unsigned> g_dead_modal{0};
static uintptr_t g_code_lo, g_code_hi; // the game's image (vtable bounds for in_image)
static uintptr_t g_text_lo, g_text_hi; // the game's executable .text section (BUG-1800 CORE-04)
static const bool* g_readable_cache_flag = nullptr; // BUG-1800 (CORE-18): core.readable_cache switch
static uintptr_t g_test_vt[0x100 / 4]; // tests: a vtable as the destroyed object's (slots past the code)
static uintptr_t g_test_obj[4];

void set_readable_cache_flag(const bool* enabled) { g_readable_cache_flag = enabled; }
bool readable_cache_enabled() { return !g_readable_cache_flag || *g_readable_cache_flag; }

// code of the game or of a DLL (a window class of another mod): executable committed memory
static bool executable(uintptr_t a)
{
    if (g_text_hi && a >= g_text_lo && a < g_text_hi)
        return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (a < 0x10000 || !VirtualQuery((const void*)a, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT)
        return false;
    if (mbi.Protect & PAGE_GUARD)
        return false;
    DWORD pr = mbi.Protect & 0xFF;
    if (pr == PAGE_NOACCESS)
        return false;
    return pr == PAGE_EXECUTE || pr == PAGE_EXECUTE_READ || pr == PAGE_EXECUTE_READWRITE ||
           pr == PAGE_EXECUTE_WRITECOPY;
}

bool modal_alive(const void* w)
{
    if (!readable(w, 4))
        return false;
    uintptr_t vt = *(const uintptr_t*)w;
    if (!readable((const void*)vt, 0xFC))
        return false;
    return executable(((const uintptr_t*)vt)[0x10 / 4]) && executable(((const uintptr_t*)vt)[0xC4 / 4]) &&
           executable(((const uintptr_t*)vt)[0xF8 / 4]);
}

// BUG-0956: the windows under the modal one (the list +0x81C, node {next, prev, window, handler}) can hold a destroyed
// window as well. PopModal of the top one makes the next listed window the modal one and calls its vt 0x10 at once:
// a guest that had earned a Space badge and loaded the host's world from the same game had the refcounted base's
// vtable 0x13EB92C there (slot 0x10 reads 0x00420065, the tail `mov esp,ebp; pop ebp; ret 4` of 0x420050), so the
// game ran on with esp in the heap and Wine ended it without a report (the fault could not be dispatched). Before
// each PopModal (and UpdateHover) such entries are unlinked (the node is left to the game's allocator: 16 bytes).
// `coop.fix game.dead_modal_list off`: not checked (0.7.12).
static bool g_dead_modal_list_fix = true;
COOP_FIX("game.dead_modal_list", "BUG-0956", g_dead_modal_list_fix,
         "gamefixes: a destroyed window in the window manager's list of modal windows is dropped before PopModal makes it the modal one");
static std::atomic<unsigned> g_dead_modal_listed{0};
static void drop_dead_listed(uint8_t* m, const char* when)
{
    if (!g_dead_modal_list_fix || !m)
        return;
    uintptr_t* head = (uintptr_t*)(m + 0x81C);
    int guard = 0;
    for (uintptr_t* n = (uintptr_t*)head[0]; n && n != head && guard < 256; guard++) {
        if (!readable(n, 16))
            break;
        uintptr_t* next = (uintptr_t*)n[0];
        void* w = (void*)n[2];
        if (!modal_alive(w)) {
            uintptr_t* prev = (uintptr_t*)n[1];
            if (!readable(prev, 8) || !readable(next, 8))
                break;
            prev[0] = (uintptr_t)next; // unlink, as PopModal does (0x9594A8)
            next[1] = (uintptr_t)prev;
            unsigned k = ++g_dead_modal_listed;
            if (k <= 8)
                H->log(M, SK_WARN, "game fixes: a destroyed window %p (vtable %08X) was listed under the modal window (%s): "
                       "dropped it (BUG-0956)", w, readable(w, 4) ? (unsigned)*(uintptr_t*)w : 0u, when);
        }
        n = next;
    }
}

using PopModalFn = bool(__thiscall*)(void*, void*, void*);
static PopModalFn g_popmodal_orig;
static bool __fastcall popmodal_guard(void* wm, void*, void* w, void* arg)
{
    drop_dead_listed((uint8_t*)wm, "PopModal");
    return g_popmodal_orig(wm, w, arg);
}

static void* __fastcall hover_guard(void* wm, void*, void* out, int flag)
{
    drop_dead_listed((uint8_t*)wm, "UpdateHover");
    uint8_t* m = (uint8_t*)wm;
    void* modal = m ? *(void**)(m + 0x82C) : nullptr;
    if (modal && !modal_alive(modal)) {
        uintptr_t* list = (uintptr_t*)(m + 0x81C);
        bool more = *list != (uintptr_t)list;
        // P1-05 (BUG-0270): zero handler (+0x830) and pop via native PopModal (EP1 0x00959410) so any
        // live queued modal in +0x81C is promoted (flag 0x40, BringToFront, SetFocusSlot, node freed)
        // without dereferencing the dead modal or calling its dead handler.
        *(void**)(m + 0x830) = nullptr;
        if (g_popmodal_orig) {
            g_popmodal_orig(wm, modal, nullptr);
        } else {
            *(void**)(m + 0x82C) = nullptr;
        }
        unsigned n = ++g_dead_modal;
        if (n <= 8)
            H->log(M, SK_WARN, "game fixes: the window manager's modal window %p was destroyed (vtable %08X)%s: %s",
                   modal, readable(modal, 4) ? (unsigned)*(uintptr_t*)modal : 0u,
                   more ? ", more modal windows listed" : "", g_popmodal_orig ? "popped it" : "dropped it");
    }
    return g_hover_orig(wm, out, flag);
}

// tests (BUG-0270): make the window manager's modal window a destroyed object, as the guest had it
std::string fake_dead_modal(void* wm)
{
    uint8_t* m = (uint8_t*)wm;
    if (!m || !g_hover_orig)
        return "no window manager or no guard\n";
    if (*(void**)(m + 0x82C))
        return "a modal window is open: not replaced\n";
    if (*(uintptr_t*)(m + 0x81C) != (uintptr_t)(m + 0x81C))
        return "modal windows listed: not replaced\n";
    for (auto& v : g_test_vt)
        v = 0x65; // what the destroyed object's slots held (UTF-16 text past the end of its vtable)
    g_test_obj[0] = (uintptr_t)g_test_vt;
    *(void**)(m + 0x82C) = g_test_obj;
    *(void**)(m + 0x830) = nullptr;
    return "the modal window is now a destroyed object\n";
}

// tests (BUG-0956): a destroyed window listed under a modal window, then that modal window popped (WM vt 0x78), as
// the game's mode switch does. The listed object's vtable slots hold 0x65 (the destroyed object's slot 0x10 led to
// 0x00420065 and the game ran on in the heap; a fault at 0x65 shows the same call without killing the stack)
static uintptr_t g_test_vt2[0x100 / 4];
static uintptr_t g_test_dead[4], g_test_top[4], g_test_node[4];
std::string fake_dead_listed(void* wm)
{
    uint8_t* m = (uint8_t*)wm;
    if (!m)
        return "no window manager\n";
    if (*(void**)(m + 0x82C))
        return "a modal window is open: not replaced\n";
    uintptr_t* head = (uintptr_t*)(m + 0x81C);
    if (head[0] != (uintptr_t)head)
        return "modal windows listed: not replaced\n";
    for (auto& v : g_test_vt2)
        v = 0x65;
    g_test_dead[0] = (uintptr_t)g_test_vt2;
    g_test_top[0] = (uintptr_t)g_test_vt2; // never called: PopModal calls only the window it makes modal
    g_test_node[0] = (uintptr_t)head;
    g_test_node[1] = (uintptr_t)head;
    g_test_node[2] = (uintptr_t)g_test_dead;
    g_test_node[3] = 0;
    head[0] = head[1] = (uintptr_t)g_test_node;
    *(void**)(m + 0x82C) = g_test_top;
    *(void**)(m + 0x830) = nullptr;
    void** vt = *(void***)m;
    using Pop = bool(__thiscall*)(void*, void*, void*);
    bool r = ((Pop)vt[0x78 / 4])(m, g_test_top, nullptr);
    bool clean = !*(void**)(m + 0x82C) && head[0] == (uintptr_t)head;
    if (!clean) { // the fake objects must not stay in the game's window manager
        *(void**)(m + 0x82C) = nullptr;
        head[0] = head[1] = (uintptr_t)head;
    }
    return std::string("popped the modal window over a destroyed listed one: ") + (r ? "1" : "0") +
           (clean ? ", the window manager has no modal window and nothing listed\n" : ", left over (cleared)\n");
}

// BUG-0285 / BUG-0310: Citizen_OffStageCheck (0xACA2A0, thiscall(mgr, object), ret 4) sends a
// citizen (noun 0x18EB4B7) on a new idle walk (0xD57680 -> 0xC27B00 -> DoAction -> WalkTo) when the
// game mode is no longer Tribe. In the frame the Tribe stage is left for the galaxy menu it was run
// for a citizen the stage had already cleaned up (CreatureBase_Cleanup 0xC1CA40 sets +0xB54 to 0),
// and WalkTo's CreatureBase_SetMoveScale (0xC0DB10) read +0x3C of that null pointer: a first-chance
// fault the game's own handler caught. That handler unwound past the rest of the mode change, and
// the next load from the menu crashed or never finished (BUG-0284: the player reset; BUG-0310: the
// space graphics init in cPlanet::GetRingEffect / cSpaceGfx_EnableHeatEffects). A cleaned-up citizen
// has nowhere to walk: the guard skips the check for it. docs/re/tribe.md#tribe-leave-walk-fault.
using OffStageFn = void(__thiscall*)(void*, void*);
using IdleWalkFn = void(__cdecl*)(void*);
static OffStageFn g_offstage_orig;
static IdleWalkFn g_idle_walk; // 0xD57680, what the check calls for a citizen with nowhere to go
constexpr uint32_t kCitizenNoun = 0x18EB4B7;
constexpr uint32_t kTribeMode = 0x1654C02;
static std::atomic<unsigned> g_offstage_calls{0}, g_offstage_citizens{0}, g_leave_walk_skipped{0};
static std::atomic<bool> g_leave_walk_test{false}; // tests: the next citizen checked while Tribe is left is made a cleaned-up one
static unsigned g_leave_walk_test_done;

static void __fastcall offstage_guard(void* mgr, void*, void* obj)
{
    g_offstage_calls++;
    uint8_t* c = (uint8_t*)obj;
    if (!c || skg::vcall<uint32_t>(c, 0x20 / 4) != kCitizenNoun) {
        g_offstage_orig(mgr, obj);
        return;
    }
    uint32_t mode = game::mode_id();
    bool leaving = mode != kTribeMode || game::leaving_stage();
    if (leaving) {
        unsigned n = ++g_offstage_citizens;
        if (n <= 8)
            H->log(M, SK_INFO, "game fixes: citizen %p checked off-stage while the stage is left (mode %08X, +0xB54 %p)", c,
                   mode, *(void**)(c + 0xB54));
    }
    void* saved = nullptr;
    bool test = leaving && g_leave_walk_test.exchange(false);
    if (test) { // the stand-in for the campaign's cleaned-up citizen: +0xB54 as the cleanup leaves it
        saved = *(void**)(c + 0xB54);
        *(void**)(c + 0xB54) = nullptr;
        g_leave_walk_test_done++;
        H->log(M, SK_WARN, "game fixes: tests: citizen %p made a cleaned-up one (+0xB54 %p -> 0) as the Tribe stage is left", c, saved);
    }
    if (*(void**)(c + 0xB54)) {
        g_offstage_orig(mgr, obj);
        return;
    }
    // (in the Tribe mode the check does nothing for a citizen: skipping it is the same)
    if (++g_leave_walk_skipped <= 8)
        H->log(M, SK_WARN, "game fixes: citizen %p was cleaned up (+0xB54 0) but is checked for a new walk: skipped (mode %08X)",
               c, mode);
    if (test)
        *(void**)(c + 0xB54) = saved;
}

// tests: the game's own path to the fault is a citizen in a certain action as the mode changes (a
// long session); none came in the lab's leaves (docs/re/tribe.md#tribe-offstage-action). So in the
// first frame the Tribe stage is being left (quit posted) the armed stand-in puts one player member
// through the guard as the game would have: +0xB54 cleared, then the guard skips it (BUG-0285).
// Returns whether it fired.
bool leave_walk_armed() { return g_leave_walk_test; }

bool leave_walk_tick(void* citizen)
{
    if (!g_leave_walk_test || !citizen || !g_offstage_orig || !game::leaving_stage() || game::mode_id() != kTribeMode)
        return false;
    offstage_guard(nullptr, nullptr, citizen); // mgr is only read by the original, not on these paths
    return true;
}

std::string arm_leave_walk()
{
    if (!g_offstage_orig || !g_idle_walk)
        return "no citizen off-stage guard\n";
    g_leave_walk_test = true;
    return "armed: the next citizen checked while the Tribe stage is left becomes a cleaned-up one\n";
}

// BUG-0449: the physics update (SporeCoop::PhysicsManager_Update 0xB4C370, thiscall(mgr, dt ms) ret 4,
// vtable slot 0x38 of the Simulator subsystem "Simulator/cPhysics") walks the body pool of the physics
// world (SporeCoop::PhysicsWorld_ptr, pool at +0x3C: base, free head, generation, count, high water,
// element size 0x138, capacity 0x1000). A body of kind 0 or 1 (+4) is read through its owner (+0x40)
// without a check: `mov eax,[esi+0x40]; cmp byte [eax+0x75],0` at 0xB4C5B4. A guest in tribe_walk had
// a live body (index word +0 matching its slot, as cObjectPool_::Iterate tests) of kind 0 with a null
// owner: the game faulted at 0xB4C5B4 in every frame from then on (1819 caught faults in 30 s), its
// handler unwound the rest of the physics update each frame. Who left the body without an owner is not
// known (docs/re/tribe.md#tribe-physics-orphan). The guard looks for such bodies before the update and
// gives them kind 3, which no physics loop handles (0xB4C370, 0xB46E10 and the contact check 0xB3FD80
// skip any kind but 0..2): the body is left out, the rest of the world is updated.
using PhysUpdateFn = void(__thiscall*)(void*, uint32_t);
static PhysUpdateFn g_phys_orig;
static uintptr_t g_phys_world; // address of the physics world pointer
constexpr uint32_t kBodySize = 0x138, kBodyKindOff = 0x4, kBodyOwnerOff = 0x40, kBodyKindSkip = 3;
static std::atomic<unsigned> g_phys_orphans{0}, g_phys_scans{0};
static std::atomic<bool> g_phys_test{false}; // tests: the next update first gets a body without an owner

struct BodyPool {
    uint32_t* f; // the pool's fields (+0 base ... +0x18 capacity)
    uint8_t* base;
    uint32_t head, count, high, size, cap;
};

static bool body_pool(BodyPool& p)
{
    uint8_t* w = g_phys_world && readable((void*)g_phys_world, 4) ? *(uint8_t**)g_phys_world : nullptr;
    if (!w || !readable(w + 0x3C, 7 * 4))
        return false;
    uint32_t* f = (uint32_t*)(w + 0x3C);
    p = {f, (uint8_t*)(uintptr_t)f[0], f[1], f[3], f[4], f[5], f[6]};
    return p.base && p.size == kBodySize && p.high <= p.cap && p.cap <= 0x10000 &&
           readable(p.base, (size_t)p.high * p.size);
}

static bool body_live(const BodyPool& p, uint32_t i) { return (*(uint32_t*)(p.base + (size_t)i * p.size) & 0xFFFF) == i; }

// tests: a live body of kind 0 without an owner that no owner refers to, as the one the guest's game faulted
// on: the next slot past the pool's high water made live as cObjectPool_::CreateObject does (zeroed, handle
// generation << 16 | index), kind 0, owner 0. No hash entry or broadphase proxy knows it (one slot is lost).
static void make_orphan(BodyPool& p)
{
    uint32_t i = p.high;
    if (i >= p.cap || !readable(p.base + (size_t)i * p.size, p.size)) { // (count and high go up together: free slots stay)
        H->log(M, SK_WARN, "game fixes: tests: no slot for a physics body without an owner (count %u high %u cap %u)", p.count,
               p.high, p.cap);
        return;
    }
    uint8_t* e = p.base + (size_t)i * p.size;
    memset(e, 0, p.size);
    uint32_t gen = ++p.f[2];
    *(uint32_t*)e = gen << 16 | i;
    p.f[3] = ++p.count;
    p.f[4] = ++p.high;
    H->log(M, SK_WARN, "game fixes: tests: physics body %u (word %08X, kind 0) made without an owner (BUG-0449)", i, *(uint32_t*)e);
}

static void __fastcall phys_update_guard(void* mgr, void*, uint32_t dt)
{
    BodyPool p;
    if (body_pool(p)) {
        if (g_phys_test.exchange(false))
            make_orphan(p);
        g_phys_scans++;
        for (uint32_t i = 0; i < p.high; i++) {
            uint8_t* e = p.base + (size_t)i * p.size;
            int kind = at<int>(e, kBodyKindOff);
            if ((kind != 0 && kind != 1) || at<void*>(e, kBodyOwnerOff) || !body_live(p, i))
                continue;
            unsigned n = ++g_phys_orphans;
            if (n <= 8) // (head == the slot: freed twice, the pool's free list points at itself)
                H->log(M, SK_WARN, "game fixes: physics body %u (word %08X, kind %d) has no owner: left out of the physics "
                       "update (pool head %u count %u high %u%s)", i, at<uint32_t>(e, 0), kind, p.head, p.count, p.high,
                       p.head == i ? ", the free list's head: freed twice?" : "");
            *(int*)(e + kBodyKindOff) = kBodyKindSkip;
        }
    }
    g_phys_orig(mgr, dt);
    game::after_physics(); // BUG-0434
}

// BUG-0719 (class BUG-0432, tests): the fill of the game's fixed object pools every stage uses (the physics
// world's body pool +0x3C, 0x1000 slots, and contact pool +0x08, 0x800; docs/re/tribe.md#tribe-physics-orphan) and the
// world's objects by kind (game::for_each_object), so a stress run can show how far co-op object counts take them
std::string pools_report()
{
    std::string out;
    char b[200];
    uint8_t* w = g_phys_world && readable((void*)g_phys_world, 4) ? *(uint8_t**)g_phys_world : nullptr;
    if (w && readable(w, 0xBC)) {
        for (int off : {0x3C, 0x08}) {
            uint8_t* p = w + off;
            snprintf(b, sizeof b, "pool %s: count=%u high=%u cap=%u\n", off == 0x3C ? "physics_bodies" : "physics_contacts",
                     *(uint32_t*)(p + 0xC), *(uint32_t*)(p + 0x10), *(uint32_t*)(p + 0x18));
            out += b;
        }
    } else
        out += "pool physics_bodies: none\n";
    struct Acc {
        uint32_t creatures = 0, all = 0;
    } a;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* a = (Acc*)u;
            (void)o;
            a->all++;
            a->creatures += noun == 0x18EB45Eu;
            return true;
        },
        &a);
    snprintf(b, sizeof b, "objects: all=%u creatures=%u\n", a.all, a.creatures);
    return out + b;
}

std::string arm_physics_orphan()
{
    if (!g_phys_orig)
        return "no physics update guard\n";
    g_phys_test = true;
    return "armed: the next physics update gets a body of kind 0 without an owner\n";
}

// BUG-0453: the tick of the creature attack node 0x02D852E6 (SporeCoop::BT_AttackTick 0xD67CD0, cdecl,
// BT action table .data 0x1583F30 {id, enter 0xD67980, tick, exit 0xD672A0}; tree owner first) reads
// the NPC's target (+0xE7C, the target's combatant, set by enter through vt 0x84). Its own check for a
// missing target (0xD65980: null -> the node ends) is skipped while the node's attack animation
// (data +0x30) still plays, and then 0xD65BE0 calls target->vt 8 on null at 0xD65D23 (host crashes on
// 0.7.3.3 and 0.7.3.4). The game clears the target of every NPC aimed at a creature that is destroyed
// (seen in the lab when a partner's puppet went on the partner's death): an attack on our puppet that
// is cut by the puppet's removal hits this. With no target the guard ends the node as the game's own
// check does (return 0), animation or not.
using AttackTickFn = int(__cdecl*)(void*, void*, void*, void*, void*, void*, void*, void*, void*, void*);
static AttackTickFn g_attack_orig;
static std::atomic<unsigned> g_attack_ended{0};
static std::atomic<int> g_attack_cut_test{0}; // tests: armed by coop.attackcut
static unsigned g_attack_cuts = 0;

// tests: the state the hosts crashed in, made on purpose: the node's attack animation (+0x30) plays, no
// other animation of it (+0x34 / +0x38 / +0x3C: 0xD65BE0 returns before the target is read), the AI's
// node data (+0x600) set; the target is cleared by the creature's own SetTarget (vt 0x84, (null, 1, 0))
static void attack_cut(void* c, const uint8_t* data)
{
    uint8_t* ai = at<uint8_t*>(c, 0xB4C);
    if (!data || !readable(data, 0x48) || !at<uint32_t>(data, 0x30) || at<uint32_t>(data, 0x34) ||
        at<uint32_t>(data, 0x38) || at<uint32_t>(data, 0x3C) || !ai || !readable(ai + 0x600, 4) || !at<void*>(ai, 0x600))
        return;
    g_attack_cut_test = 0;
    g_attack_cuts++;
    H->log(M, SK_WARN, "game fixes: tests: NPC %p loses its target %p in its attack animation %08X (BUG-0453)", c,
           at<void*>(c, 0xE7C), at<uint32_t>(data, 0x30));
    skg::vcall<void>(c, 0x84 / 4, (void*)nullptr, 1, 0);
}

static int __cdecl attack_tick_guard(void* c, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8,
                                     void* a9, void* a10)
{
    if (g_attack_cut_test && c && readable(c, 0xE80) && at<void*>(c, 0xE7C))
        attack_cut(c, (const uint8_t*)a6);
    if (c && readable(c, 0xE80) && !at<void*>(c, 0xE7C)) {
        unsigned n = ++g_attack_ended;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_INFO, "game fixes: NPC %p is in its attack with no target (removed): the attack ends (BUG-0453, %u)",
                   c, n);
        return 0;
    }
    // (the game's tick is cdecl: the caller cleans the stack, the extra arguments are its own words)
    return g_attack_orig(c, a2, a3, a4, a5, a6, a7, a8, a9, a10);
}

// BUG-0456 (class G9, BUG-0426): a creature's behaviour tree keeps up to 8 stimuli (AI block +0xB4C, +8:
// slots of 0x38 bytes, masks +0 / +4, value +8, sender +0x2C with a reference; union of the masks at
// +0x1C0 / +0x1C4; BT_PostStimulus 0xBC9960, the game's clear 0xBC9A60). A stimulus outlives its sender
// by seconds (it decays): the game never destroys a creature in the middle of a fight (corpses stay
// 60 s), co-op does (a partner's puppet when the partner dies, hides, leaves or rejoins). In the lab the
// "noticed the player" stimulus named a destroyed puppet for 4 s after its destroy; a host aborted with
// a pure virtual call (0x40000015 at 0xD8F2AD) where the herd-help node 0xD8F1C0 read the sender of an
// "attacked" stimulus whose object had been destroyed (its vtables were the base class's). Before any
// creature or citizen is destroyed (cGameNounManager::DestroyInstance), every stimulus naming it is
// cleared as 0xBC9A60 clears one (masks, value, the sender released), the others stay.
using DestroyFn = void(__thiscall*)(void*, void*);
static DestroyFn g_destroy_orig;
static std::atomic<unsigned> g_senders_cleared{0}, g_destroys_scanned{0};
constexpr uint32_t kAnimalNoun = 0x018EB45Eu; // (kCitizenNoun 0x18EB4B7: above)
constexpr size_t kAiOff = 0xB4C, kStimOff = 8, kStimSlot = 0x38, kStimSender = 0x2C, kStimUnion = 0x1C0;
constexpr size_t kCreatureSpan = 0x1700; // the sender may be a sub-object (combatant +0x5A8, spatial +0xC0)

struct Scrub {
    uint8_t* dying;
    unsigned cleared;
};

// BUG-0926: a stimulus also names a second creature, at +0x10, with no reference: in the "attacked" stimulus 0x200
// that TakeDamage posts to the victim's herd the sender (+0x2C) is the victim and +0x10 is the ATTACKER. The scrub of
// BUG-0456 looked at the sender only, so the herd mates of an NPC the partner had hit kept naming the partner's
// destroyed puppet as the attacker; the puppet's block lives on while references to it remain and is freed when the
// last one goes, and the herd-help node (BT_HerdHelpEval 0xD8F1C0) then called +0xC0 vt 0x58 / +0x5A8 vt 0xC of the
// freed creature: a pure virtual call (R6025, the game ends; lab 20261111-064457 and the 0.7.12 final check's
// long_creature, 0.4-2 s after the partner's death; on Windows 0x40000015 at 0xD8F2AD, BUG-0456's own signature).
// A stimulus whose +0x10 names the creature being destroyed is cleared as a whole, like one sent by it.
// Old (`coop.fix npc.stale_attacker off`): the sender only.
static bool g_stale_attacker_fix = true;
COOP_FIX("npc.stale_attacker", "BUG-0926", g_stale_attacker_fix,
         "creature: a destroyed creature is also taken out of the NPCs' stimuli that name it as the attacker (the herd-help AI called it after it was freed: runtime error R6025, the game ended)");
static std::atomic<unsigned> g_attackers_cleared{0};
constexpr size_t kStimOther = 0x10;

static unsigned scrub_stimuli(uint8_t* stim, const uint8_t* dying)
{
    unsigned n = 0;
    for (int i = 0; i < 8; i++) {
        uint8_t* s = stim + i * kStimSlot;
        uint8_t* snd = at<uint8_t*>(s, kStimSender);
        uint8_t* other = at<uint8_t*>(s, kStimOther);
        bool by_sender = snd >= dying && snd < dying + kCreatureSpan;
        bool by_other = g_stale_attacker_fix && other >= dying && other < dying + kCreatureSpan;
        if (by_other) // (no reference to drop; also in a slot that is not live: the next post need not write it)
            *(void**)(s + kStimOther) = nullptr;
        if (!(at<uint32_t>(s, 0) | at<uint32_t>(s, 4)) || (!by_sender && !by_other))
            continue;
        if (!by_sender)
            g_attackers_cleared++;
        *(uint32_t*)s = 0;
        *(uint32_t*)(s + 4) = 0;
        *(uint32_t*)(s + 8) = 0;
        *(void**)(s + kStimSender) = nullptr;
        if (snd && readable(snd, 4) && readable(*(void**)snd, 8)) // Release, as the game's clear does
            ((void(__thiscall*)(void*))(*(void***)snd)[1])(snd);
        n++;
    }
    if (n) { // the union of what is left
        uint32_t lo = 0, hi = 0;
        for (int i = 0; i < 8; i++) {
            lo |= at<uint32_t>(stim + i * kStimSlot, 0);
            hi |= at<uint32_t>(stim + i * kStimSlot, 4);
        }
        *(uint32_t*)(stim + kStimUnion) = lo;
        *(uint32_t*)(stim + kStimUnion + 4) = hi;
    }
    return n;
}

unsigned clear_stimuli_from(void* c, void* sender)
{
    if (!c || !sender || !readable(c, kAiOff + 4))
        return 0;
    uint8_t* ai = at<uint8_t*>(c, kAiOff);
    return ai && readable(ai + kStimOff, kStimUnion + 8) ? scrub_stimuli(ai + kStimOff, (const uint8_t*)sender) : 0;
}

static void forget_sender(void* dying)
{
    Scrub sc{(uint8_t*)dying, 0};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* sc = (Scrub*)u;
            if ((noun != kAnimalNoun && noun != kCitizenNoun) || o == sc->dying || !game::object_alive(o) ||
                !readable(o, kAiOff + 4))
                return true;
            uint8_t* ai = at<uint8_t*>(o, kAiOff);
            if (ai && readable(ai + kStimOff, kStimUnion + 8))
                sc->cleared += scrub_stimuli(ai + kStimOff, sc->dying);
            return true;
        },
        &sc);
    g_destroys_scanned++;
    if (sc.cleared) {
        unsigned n = g_senders_cleared += sc.cleared;
        if (n <= 16 || n % 100 < sc.cleared)
            H->log(M, SK_INFO, "game fixes: %u stimulus(es) of NPCs named %p, destroyed now: cleared (BUG-0456, %u in all)",
                   sc.cleared, dying, n);
    }
}

// BUG-0918 (found with BUG-0917): the avatar's combat target (+0xE7C, the target's combatant) outlives the target. The game clears the
// target of every NPC aimed at a creature it destroys, not the avatar's (vanilla never destroys a creature the player
// fights: corpses stay 60 s); co-op destroys a partner's puppet (the partner dies, hides, leaves) and a guest's
// proxies. Lab 20261111-030815: the host's avatar, its target the partner's puppet (a click on it), named the
// removed puppet for the whole 1.5 s watched, and the puppet's memory was given to a later puppet. The game's own
// ability use (Ability_Use 0xD1E930, a combat key) casts that pointer (vt 0x5C) and measures the gap to it
// (Ability_TargetGap): a use of freed memory. Before a creature is destroyed, an avatar aimed at it loses its target
// through the creature's own SetTarget (vt 0x84, null: the reference is released while the target still lives).
static bool g_avatar_target_fix = true;
COOP_FIX("game.avatar_stale_target", "BUG-0918", g_avatar_target_fix,
         "creature: the avatar's combat target is cleared when the creature it names is destroyed (a combat key then used freed memory)");
static std::atomic<unsigned> g_avatar_targets_cleared{0};
static void forget_avatar_target(void* dying)
{
    void* av = game::in_creature_stage() ? game::avatar() : nullptr;
    if (!av || av == dying || !readable(av, 0xE80))
        return;
    const uint8_t* t = at<const uint8_t*>(av, 0xE7C);
    if (!t || t < (const uint8_t*)dying || t >= (const uint8_t*)dying + kCreatureSpan)
        return;
    skg::vcall<void>(av, 0x84 / 4, (void*)nullptr, 1, 0);
    unsigned n = ++g_avatar_targets_cleared;
    if (n <= 16 || n % 100 == 0)
        H->log(M, SK_INFO, "game fixes: the avatar's target was %p, destroyed now: cleared (BUG-0918, %u in all)", dying, n);
}

// BUG-0930: the creature a creature was hit by last is kept at its combatant +0x28 (creature +0x5D0) with a reference.
// When co-op destroys a partner's puppet in a fight, the NPC it hit last keeps that reference: the destroyed puppet's
// block lives on (vtables intact, destroyed flag set, count 1) until that NPC is hit by another creature or goes, 25 s
// and more in the lab (lab lane 2, coop_stale_refs.py --watch). Vanilla never destroys a creature in a fight (corpses
// stay 60 s). Right after a creature is destroyed, every listed creature whose last attacker it was lets go of it (the
// reference released, the field null, as a creature never hit has it), so the block is freed with its other references.
// BUG-0930: clear NPCs' last_attacker reference when a dying puppet or creature is destroyed.
static std::atomic<unsigned> g_last_attackers_cleared{0};
constexpr size_t kLastAttackerOff = 0x5A8 + 0x28; // combatant (+0x5A8) +0x28

static void forget_last_attacker(void* dying)
{
    struct LA {
        uint8_t* dying;
        unsigned n;
    } la{(uint8_t*)dying, 0};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* la = (LA*)u;
            if ((noun != kAnimalNoun && noun != kCitizenNoun) || o == la->dying || !readable(o, kLastAttackerOff + 4))
                return true;
            uint8_t* a = at<uint8_t*>(o, kLastAttackerOff);
            if (a < la->dying || a >= la->dying + kCreatureSpan)
                return true;
            *(void**)((uint8_t*)o + kLastAttackerOff) = nullptr;
            // the combatant's own Release (vt 0x64; AddRef 0x60): cCombatant::TakeDamage 0xBFCF10 replaces +0x28 so.
            // (vt 4 of a combatant is no Release: the thunk 0xC06640 to the creature's Write 0xC04380 faulted)
            if (readable(a, 4) && readable(*(void**)a, 0x68))
                ((void(__thiscall*)(void*))(*(void***)a)[0x64 / 4])(a);
            la->n++;
            return true;
        },
        &la);
    if (la.n) {
        unsigned n = g_last_attackers_cleared += la.n;
        if (n <= 16 || n % 100 < la.n)
            H->log(M, SK_INFO, "game fixes: %u NPC(s) were last hit by %p, destroyed now: let go (BUG-0930, %u in all)", la.n,
                   dying, n);
    }
}

static DestroyListener g_destroy_listener; // BUG-0623 (civ.cpp, BUG-0539)
void set_destroy_listener(DestroyListener fn) { g_destroy_listener = fn; }
static void* g_count_obj; // tests (BUG-0850)
static std::atomic<unsigned> g_count_n{0};
bool count_destroys(void* obj)
{
    g_count_obj = obj;
    g_count_n = 0;
    return g_destroy_orig != nullptr;
}
unsigned destroys_counted() { return g_count_n; }
bool destroy_hooked() { return g_destroy_orig != nullptr; }
// BUG-0926 (RE, tests): who still names a destroyed creature. The last creatures destroyed (address, when, whether a
// puppet of ours) are kept; `coop.staleref [index]` scans the process's writable memory for pointers into such a
// creature's block and says where each one sits: inside a listed object (noun, offset), inside a creature's AI block,
// in a module's data (our own tables), elsewhere on the heap. A pointer into a freed creature that a live object
// still holds is a use of freed memory waiting for its reader (BUG-0453, BUG-0456, BUG-0918 were found one by one).
struct Destroyed {
    uint8_t* at;
    double when;
    bool puppet;
    uint32_t serial;
};
static Destroyed g_destroyed[8];
static unsigned g_destroyed_n;
static bool g_staleref_on;

struct StaleHit {
    uint32_t noun; // 0: not in a listed object
    uint32_t off;
    uint8_t kind;  // 0 object, 1 AI block, 2 module, 3 other, 4 cModifiers (BUG-0930)
    void* first;
    unsigned n;
    char mod[24];
};

static int c_staleref(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off"))) {
        g_staleref_on = argv[1][1] == 'n';
        H->out_printf(out, "staleref %s\n", g_staleref_on ? "on" : "off");
        return 0;
    }
    if (!g_destroyed_n) {
        H->out_printf(out, "no creature destroyed since `coop.staleref on`\n");
        return 0;
    }
    uint8_t* want = argc > 1 ? (uint8_t*)strtoul(argv[1], nullptr, 16) : nullptr; // a creature's address: that one
    const Destroyed* d = nullptr;
    for (unsigned k = 0; k < g_destroyed_n && k < 8 && !d; k++) { // the newest first
        const Destroyed& c = g_destroyed[(g_destroyed_n - 1 - k) % 8];
        if (!want || c.at == want)
            d = &c;
    }
    if (!d) {
        H->out_printf(out, "%p was not destroyed since `coop.staleref on` (or 8 creatures ago)\n", want);
        return 0;
    }
    // the listed objects and the creatures' AI blocks, sorted by address
    struct Blk {
        uint8_t* at;
        uint32_t size, noun;
        uint8_t kind;
    };
    static std::vector<Blk> blks;
    blks.clear();
    game::for_each_object(
        [](void* o, uint32_t noun, void*) {
            bool creature = noun == kAnimalNoun || noun == kCitizenNoun;
            blks.push_back({(uint8_t*)o, creature ? (uint32_t)kCreatureSpan : 0x400u, noun, 0});
            // BUG-0930: the AI block (cBehaviorTreeData) is 0x670 bytes (GeneralAllocator::new_ at 0xC1FF76); the next
            // heap block is usually the creature's cModifiers (+0xB48, 0x230 bytes, 0xC0B797): its own kind here
            if (creature && readable(o, kAiOff + 4))
                if (uint8_t* ai = at<uint8_t*>(o, kAiOff); ai && readable(ai, 0x670))
                    blks.push_back({ai, 0x670, noun, 1});
            if (creature && readable(o, 0xB48 + 4))
                if (uint8_t* md = at<uint8_t*>(o, 0xB48); md && readable(md, 0x230))
                    blks.push_back({md, 0x230, noun, 4});
            return true;
        },
        nullptr);
    std::sort(blks.begin(), blks.end(), [](const Blk& a, const Blk& b) { return a.at < b.at; });
    std::vector<StaleHit> hits;
    unsigned total = 0, in_self = 0;
    uintptr_t lo = (uintptr_t)d->at, hi = lo + kCreatureSpan;
    volatile uint32_t marker = 0;
    MEMORY_BASIC_INFORMATION mi;
    for (uint8_t* a = (uint8_t*)0x10000; a < (uint8_t*)0x7FFF0000 && VirtualQuery(a, &mi, sizeof mi) == sizeof mi;
         a = (uint8_t*)mi.BaseAddress + mi.RegionSize) {
        if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(mi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)))
            continue;
        uint32_t* p = (uint32_t*)mi.BaseAddress;
        uint32_t* e = (uint32_t*)((uint8_t*)mi.BaseAddress + mi.RegionSize);
        if ((uint8_t*)&marker >= (uint8_t*)p && (uint8_t*)&marker < (uint8_t*)e) // our own stack
            continue;
        for (; p < e; p++) {
            uint32_t v = *p;
            if (v < lo || v >= hi)
                continue;
            total++;
            if ((uintptr_t)p >= lo && (uintptr_t)p < hi) { // the block's own pointers into itself
                in_self++;
                continue;
            }
            StaleHit h{0, 0, 3, p, 1, ""};
            auto it = std::upper_bound(blks.begin(), blks.end(), (uint8_t*)p, [](uint8_t* x, const Blk& b) { return x < b.at; });
            if (it != blks.begin() && (uint8_t*)p < (it - 1)->at + (it - 1)->size) {
                h.noun = (it - 1)->noun;
                h.kind = (it - 1)->kind;
                h.off = (uint32_t)((uint8_t*)p - (it - 1)->at);
            } else if (mi.Type == MEM_IMAGE) {
                h.kind = 2;
                h.off = (uint32_t)((uint8_t*)p - (uint8_t*)mi.AllocationBase);
                char path[MAX_PATH] = "";
                GetModuleFileNameA((HMODULE)mi.AllocationBase, path, sizeof path);
                const char* b = strrchr(path, '\\');
                snprintf(h.mod, sizeof h.mod, "%s", b ? b + 1 : path);
            } else
                h.off = v - (uint32_t)lo; // elsewhere: grouped by what part of the creature is named
            bool merged = false;
            for (auto& o : hits)
                if (o.kind == h.kind && o.noun == h.noun && o.off == h.off && !strcmp(o.mod, h.mod)) {
                    o.n++;
                    merged = true;
                    break;
                }
            if (!merged && hits.size() < 400)
                hits.push_back(h);
        }
    }
    H->out_printf(out, "staleref %p puppet=%d serial=%u destroyed %.2f s ago: %u pointers into it (%u its own), listed now %d\n", d->at,
                  (int)d->puppet, d->serial, H->time_seconds() - d->when, total, in_self, (int)game::creature_listed(d->at));
    if (readable(d->at, 0x5B0)) // what the block is now: the creature's vtables (alive or a zombie), a base class's (destructed), other
        H->out_printf(out, "  block now: vt %08X +4 %08X +8 %08X destroyed byte %u, +0xC0 vt %08X +0xC4 %08X, +0x5A8 vt %08X +0x5AC %08X\n",
                      at<uint32_t>(d->at, 0), at<uint32_t>(d->at, 4), at<uint32_t>(d->at, 8), (unsigned)at<uint8_t>(d->at, 0x21),
                      at<uint32_t>(d->at, 0xC0), at<uint32_t>(d->at, 0xC4), at<uint32_t>(d->at, 0x5A8), at<uint32_t>(d->at, 0x5AC));
    static const uint8_t rank[] = {0, 1, 3, 4, 2}; // object, ai, modifiers, module, other
    std::sort(hits.begin(), hits.end(), [](const StaleHit& a, const StaleHit& b) {
        return a.kind != b.kind ? rank[a.kind] < rank[b.kind] : a.off < b.off;
    });
    static const char* kinds[] = {"object", "ai", "module", "other", "modifiers"};
    unsigned shown = 0;
    for (auto& h : hits) {
        if (h.kind == 3 && shown >= 80)
            break;
        if (h.kind == 3)
            H->out_printf(out, "  other names +0x%X x%u first at %p\n", h.off, h.n, h.first);
        else if (h.kind == 2)
            H->out_printf(out, "  module %s+0x%X x%u\n", h.mod, h.off, h.n);
        else
            H->out_printf(out, "  %s noun=%08X +0x%X x%u first at %p -> +0x%X\n", kinds[h.kind], h.noun, h.off, h.n, h.first,
                          (unsigned)(*(uint32_t*)h.first - lo));
        shown++;
    }
    return 0;
}

// BUG-1325: cGameNounManager::DestroyInstance (thiscall(mgr, obj) ret 4) writes obj +0x20 first, with no null check: a
// null object faults at DestroyInstance+0x6 (data 0x20) and the caller never gets past it (TribeStage_Graduate destroys
// the player tribe's food mat without a check; when the end of Tribe ran a second time the mat was already gone: a
// fault storm, lab 20261119-120449). Destroying nothing is skipped (the caller goes on as after a destroy). Off: the
// game's own call (it faults).
static bool g_destroy_null_fix = true;
COOP_FIX("game.destroy_null", "BUG-1325", g_destroy_null_fix,
         "game: a destroy of nothing (a null object) is skipped instead of faulting in the game's DestroyInstance");
static std::atomic<unsigned> g_destroy_nulls{0};
static uintptr_t g_destroy_null_from;
unsigned destroy_nulls(uintptr_t* from)
{
    if (from)
        *from = g_destroy_null_from;
    return g_destroy_nulls;
}

// BUG-1427 (the analogue of BUG-9272, found and fixed by IltonBJSilva in their fork, PR #212 commit 6d94b4ae6: a
// guest's game stood 12-31 s, once past the 30 s watchdog, while it tore down its Tribe world at a rejoin). The destroy
// hook's stale-reference fixes walk the world for every creature or citizen destroyed: forget_sender (BUG-0456) every
// object of the world (IsBadReadPtr, its noun's virtual call) and, for each live animal or citizen, two readable()
// (VirtualQuery each, a system call on Windows, BUG-0791); forget_last_attacker (BUG-0930) one more readable() per animal
// or citizen. A world reset destroys D creatures out of A, so it costs about 1.5 * D * A readable() calls and D walks of
// the whole object list: O(n^2) (their measurement: 283-314 creatures, 13.2 and 16.5 s off, 0.9-2.2 s on). The game's
// simulator reset of the galaxy menu (SporeCoop::GalaxyMenu_SimReset, which a guest leaving its world for the host's
// passes, as every quit to the menu) leaves no NPC whose stimuli or last attacker could name the dying creature (they
// all go, no AI runs inside the call, and the references they hold are counted), so the walks are skipped while it
// runs. The reset's time, its creatures and the walks are logged and counted (coop.status gamefixes line; tests).
// Off (`coop.fix game.reset_no_walks off`): a walk for every destroy, as 0.7.16.
static bool g_reset_walk_fix = true;
COOP_FIX("game.reset_no_walks", "BUG-1427", g_reset_walk_fix,
         "game: the galaxy menu's world reset does not walk every object for each creature it destroys (seconds of stall leaving a world)");
struct ResetStat {
    double secs = -1, walk_secs = 0; // the reset's time; the time inside the walks of the destroy hook
    unsigned creatures = 0, walks = 0, skipped = 0; // animals and citizens destroyed; destroys walked / not walked
    long readable = 0;                              // skg::readable calls of this module during the reset
};
static ResetStat g_reset_cur, g_reset_last;
static unsigned g_resets;
static bool g_in_sim_reset;
CALL_GUARD("gamefixes.in_sim_reset", g_in_sim_reset); // BUG-1753 (GAME-04)
using SimReset_t = void(SK_CDECL*)();
static SimReset_t g_sim_reset_orig;
static double qpc_now()
{
    LARGE_INTEGER q, f;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    return (double)q.QuadPart / (double)f.QuadPart;
}
static bool ensure_spatial_event_pool_reserved(); // BUG-1819

static void SK_CDECL sim_reset_guard()
{
    if (g_in_sim_reset || !game::on_main()) { // (a nested or another thread's call: as it is)
        g_sim_reset_orig();
        skg::invalidate_readable_cache(); // BUG-0791: world teardown may free memory regions
        return;
    }
    {
        callguard::Hold reset_hold(g_in_sim_reset);
        g_reset_cur = {};
        LONG rc0 = skg::readable_calls;
        double t0 = qpc_now();
        g_sim_reset_orig();
        skg::invalidate_readable_cache(); // BUG-0791: world teardown may free memory regions
        ensure_spatial_event_pool_reserved(); // BUG-1819: bump empty singleton capacity after world reset
        g_reset_cur.secs = qpc_now() - t0;
        g_reset_cur.readable = skg::readable_calls - rc0;
    }
    g_reset_last = g_reset_cur;
    g_resets++;
    H->log(M, SK_INFO, "game fixes: the world reset took %.2f s: %u creature(s) destroyed, %u walked (%.2f s), %u not "
                       "walked, %ld readable calls (BUG-1427, %s)",
           g_reset_last.secs, g_reset_last.creatures, g_reset_last.walks, g_reset_last.walk_secs, g_reset_last.skipped,
           g_reset_last.readable, g_reset_walk_fix ? "on" : "off");
}
std::string reset_status()
{
    char b[200];
    snprintf(b, sizeof b, "world resets %u (hooked %d), the last: secs=%.2f creatures=%u walked=%u walk_secs=%.2f skipped=%u readable=%ld",
             g_resets, g_sim_reset_orig ? 1 : 0, g_reset_last.secs, g_reset_last.creatures, g_reset_last.walks,
             g_reset_last.walk_secs, g_reset_last.skipped, g_reset_last.readable);
    return b;
}

static void __fastcall destroy_guard(void* nm, void*, void* obj)
{
    if (!obj && g_destroy_null_fix) {
        g_destroy_null_from = (uintptr_t)__builtin_return_address(0);
        if (g_destroy_nulls++ < 10)
            H->log(M, SK_WARN, "game fixes: DestroyInstance of nothing (a null object) from 0x%08X: skipped (BUG-1325)",
                   (unsigned)g_destroy_null_from);
        return;
    }
    const bool use_cache = !g_readable_cache_flag || *g_readable_cache_flag;
    skg::ReadRegionScope readable_scope(use_cache); // avoid 150-450 unscoped VirtualQuery syscalls in forget_sender/forget_last_attacker
    // P0-04: pin obj across pre-destroy cleanup (forget_sender, forget_avatar_target, pause_guard) and
    // g_destroy_orig so releasing a stimulus (+0x2C) or avatar target (+0xE7C) ref cannot drop refcount to 0
    // before cGameNounManager::DestroyInstance (EP1 0x00B22560) adds obj to mTempNouns via vt[0]/vt[1].
    struct ObjPin {
        void* p = nullptr;
        explicit ObjPin(void* o) {
            if (o && readable(o, 4) && readable(*(void**)o, 8)) {
                p = o;
                ((void(__thiscall*)(void*))(*(void***)p)[0])(p); // AddRef (vt+0x00)
            }
        }
        ~ObjPin() {
            if (p && readable(p, 4) && readable(*(void**)p, 8))
                ((void(__thiscall*)(void*))(*(void***)p)[1])(p); // Release (vt+0x04)
        }
        ObjPin(const ObjPin&) = delete;
        ObjPin& operator=(const ObjPin&) = delete;
    };
    ObjPin obj_pin(obj);
    const uint32_t noun = (obj && readable(obj, 0x30)) ? game::noun_id(obj) : 0;
    if (g_staleref_on && noun == kAnimalNoun)
        g_destroyed[g_destroyed_n++ % 8] = {(uint8_t*)obj, H->time_seconds(), game::is_puppet(obj), game::object_serial(obj)};
    if (obj && obj == g_count_obj)
        g_count_n++;
    if (obj && !g_in_sim_reset)
        pause_guard::before_object_destroyed(obj, noun); // BUG-2034: close live Planner/Comm before dangling ptr
    game::note_destroyed(obj); // (BUG-0426: the object list of this frame, game::listed)
    if (g_destroy_listener && obj)
        g_destroy_listener(obj, (uintptr_t)__builtin_return_address(0));
    bool creature = noun == kAnimalNoun || noun == kCitizenNoun;
    bool walk = creature && !(g_reset_walk_fix && g_in_sim_reset); // BUG-1427
    double w0 = g_in_sim_reset && walk ? qpc_now() : 0;
    if (g_in_sim_reset && creature) {
        g_reset_cur.creatures++;
        (walk ? g_reset_cur.walks : g_reset_cur.skipped)++;
    }
    if (walk)
        forget_sender(obj);
    if (g_avatar_target_fix && noun == kAnimalNoun)
        forget_avatar_target(obj);
    bool la = walk;
    if (w0)
        g_reset_cur.walk_secs += qpc_now() - w0;
    g_destroy_orig(nm, obj);
    if (g_in_sim_reset || creature)
        skg::invalidate_readable_cache(); // BUG-0791: avoid wiping on_frame cache on minor prop/effect destroys
    // after the destroy: a reference released before it may be the creature's last one (the game's destroy then ran on
    // a freed block: a fault at 0xC0439F, lab 20261112-134349); afterwards it frees the block as the game's own
    // replacement of the last attacker does
    if (la) {
        double l0 = g_in_sim_reset ? qpc_now() : 0;
        forget_last_attacker(obj);
        if (l0)
            g_reset_cur.walk_secs += qpc_now() - l0;
    }
}

// BUG-0454 (BUG-0371): the host's creature editor crashed three times at RenderWare::Raster::Fill+0x7
// (0x11F02C7, read 0x4): the skin painter's mip builder (0x7AFFC0, from ExecutePipeline 0x51CCE2) got a
// texture from the texture manager (vt 0x3C) whose raster (+0) was null and filled each level of that
// null raster. Fill (thiscall(raster, source, level) ret 8) has its own failure return (0, when the raster
// cannot be locked); a null raster takes that return instead of the fault. The editor then has a skin
// texture without pixels (not seen: the lab's GPU never failed a texture), not a crash.
using FillFn = int(__thiscall*)(void*, void*, int);
static FillFn g_fill_orig;
static bool g_null_raster_fix = true;
COOP_FIX("game.null_raster_fill", "BUG-0454", g_null_raster_fix,
         "gamefixes: filling a texture whose raster the graphics driver did not make fails like a raster that cannot be locked (the editor crashed at 0x11F02C7)");
static std::atomic<unsigned> g_null_fills{0};

static int __fastcall fill_guard(void* raster, void*, void* src, int level)
{
    if (!raster && g_null_raster_fix) {
        unsigned n = ++g_null_fills;
        if (n <= 4 || n % 100 == 0)
            H->log(M, SK_WARN, "game fixes: a texture without a raster was to be filled (level %d): skipped (BUG-0454, %u)",
                   level, n);
        return 0;
    }
    return g_fill_orig(raster, src, level);
}

// BUG-0546: an NPC empire's ship whose model this game's resources do not have. The ship gfx's SetModel
// (SporeCoop::UfoGfx_SetModel 0xE9A920, thiscall(gfx, const Key* model, bool bake) ret 8) asks the model world
// for the key (vt 0xC) and keeps a model only when one is made, then calls SetVisible (0xE98D90), which writes
// [GetModel()]+4 without a null check: a read of 0x4 at 0xE98DD0. The game's own init (0xE9B180) puts in the
// default UFO {0x9D5DB21A, 0x476A98C7, 0x40656200} only for a ship with no key at all; an NPC empire's ship whose
// key names a creation of the player's Sporepedia cache (Pollination.package) without its model record (the
// cache holds only the summary 0x02D5C9AF) keeps that key. Seen with one game and no co-op session (lab lane 5's
// cache). The guard gives such a key the default UFO when this game has it, else the last ship model key it had
// (the player's own ship is set up first); SetVisible on a gfx without a model is skipped (a backstop).
using UfoSetModelFn = void(__thiscall*)(void*, const uint32_t*, uint32_t);
using UfoSetVisibleFn = void(__thiscall*)(void*, uint32_t);
static UfoSetModelFn g_ufo_model_orig;
static UfoSetVisibleFn g_ufo_visible_orig;
static std::atomic<unsigned> g_ufo_defaulted{0}, g_ufo_invisible_skipped{0};
static const uint32_t kUfoModelType = 0x476A98C7, kDefaultUfo[3] = {0x9D5DB21A, kUfoModelType, 0x40656200};

static uint32_t g_ufo_good[3]; // the last ship model key this game had (the player's own ship comes first)
static bool g_default_known, g_default_checked;

static bool ufo_key_known(const uint32_t* key)
{
    creations::Key k;
    k.instance = key[0];
    k.type = key[1] ? key[1] : kUfoModelType;
    k.group = key[2];
    return creations::key_known(k);
}

// BUG-1363 (tests, `coop.ufoplant <n>`): the next n ship models asked for get a key no game has, as a ship picked from a
// Sporepedia cache that holds its summary but not its model (BUG-0546 / BUG-0686); the game's own pick of a ship is
// random and the lab saw no such ship for 3 runs in a row. The key goes through the guard as the game's would (the
// guard decides on it, the game's SetModel gets the guard's answer), so the case is the game's own null-model path
static std::atomic<unsigned> g_ufo_plant{0}, g_ufo_planted{0};
static const uint32_t kPlantedUfo[3] = {0x0BAD0546, kUfoModelType, 0x40656200};

static void __fastcall ufo_set_model_guard(void* gfx, void*, const uint32_t* key, uint32_t bake)
{
    if (key && readable(key, 12) && (key[0] || key[2]) && g_ufo_plant.load() > 0) {
        unsigned left = g_ufo_plant.load();
        while (left && !g_ufo_plant.compare_exchange_weak(left, left - 1)) {
        }
        if (left) {
            unsigned n = ++g_ufo_planted;
            H->log(M, SK_INFO, "game fixes: tests: ship model %08X/%08X/%08X replaced by the planted unknown %08X (BUG-1363, %u)",
                   key[0], key[1], key[2], kPlantedUfo[0], n);
            key = kPlantedUfo;
        }
    }
    if (key && readable(key, 12) && (key[0] || key[2])) {
        if (ufo_key_known(key)) {
            memcpy(g_ufo_good, key, sizeof g_ufo_good);
        } else {
            if (!g_default_checked) { // the game's own default UFO is not in every install (lane 5: not built)
                g_default_checked = true;
                g_default_known = ufo_key_known(kDefaultUfo);
            }
            const uint32_t* sub = g_default_known ? kDefaultUfo : (g_ufo_good[0] || g_ufo_good[2]) ? g_ufo_good : nullptr;
            unsigned n = ++g_ufo_defaulted;
            if (n <= 8 || n % 100 == 0)
                H->log(M, SK_WARN, "game fixes: ship model %08X/%08X/%08X is not in this game: %s %08X/%08X/%08X (BUG-0546, %u)",
                       key[0], key[1], key[2], g_default_known ? "the default UFO" : sub ? "the last known ship model" : "none known, kept",
                       sub ? sub[0] : 0, sub ? sub[1] : 0, sub ? sub[2] : 0, n);
            if (sub) {
                uint32_t k[3] = {sub[0], sub[1], sub[2]};
                g_ufo_model_orig(gfx, k, bake);
                return;
            }
        }
    }
    g_ufo_model_orig(gfx, key, bake);
}

static void __fastcall ufo_set_visible_guard(void* gfx, void*, uint32_t visible)
{
    if (gfx && readable(gfx, 4)) {
        void** vt = *(void***)gfx;
        using GetModelFn = void*(__thiscall*)(void*);
        if (vt && readable(vt + 0x2C / 4, 4) && !((GetModelFn)vt[0x2C / 4])(gfx)) {
            unsigned n = ++g_ufo_invisible_skipped;
            if (n <= 8 || n % 100 == 0)
                H->log(M, SK_WARN, "game fixes: a ship gfx without a model: SetVisible skipped (BUG-0546, %u)", n);
            return;
        }
    }
    g_ufo_visible_orig(gfx, visible);
}

// BUG-1111 (docs/re/space.md#space-captain-portrait-null): the creature portrait of a UI window
// (SporeCoop::CreatureDisplay_Show 0xAE8C80, thiscall(display, const Key* key, kind, const Vector3* scale,
// const char* name, int slot, IWindow*) ret 0x18) loads the animated creature with Anim::IAnimWorld::LoadCreature
// (by the key, or by the name when the key's instance is 0) and hands the result to the anim world's vt 0x40
// (0xA055A0), which writes [creature+0x54] without a null check: a write of 0x54 at 0xA055B5 when nothing was
// loaded. The Space captain screen (SporeCoop::SpaceGameUI_ShowCaptainScreen 0x1072810) shows the player
// empire's captain (cEmpire +0xC4) there; a player whose "Name Your Captain" gave no captain (the game sets the
// key to 0 when it cannot copy the world's player species) crashed on opening it (GitHub #202, a guest in the
// host's Space world). The guard gives a portrait that cannot load (no key and no name, or a key no database
// of this game has) the world's player species (cSpeciesManager +0xA4) when this game has it, else skips the
// portrait (the screen keeps its previous one; the game's 0xAE7D90 checks the slot). Off: the game's code (0.7.14).
using CreatureShowFn = void(__thiscall*)(void*, const uint32_t*, uint32_t, const void*, const char*, int, void*);
static CreatureShowFn g_creature_show_orig;
static bool g_portrait_fix = true;
COOP_FIX("game.captain_portrait", "BUG-1111", g_portrait_fix,
         "gamefixes: a creature portrait whose creature this game cannot load (the captain screen of a captain-less "
         "empire) shows the world's species or nothing instead of a crash at 0xA055B5");
static std::atomic<unsigned> g_portrait_species{0}, g_portrait_skipped{0};
static constexpr uint32_t kCreatureType = 0x2B978C46;

static bool creature_key_known(const uint32_t* key)
{
    creations::Key k;
    k.instance = key[0];
    k.type = key[1] ? key[1] : kCreatureType;
    k.group = key[2];
    return creations::key_known(k);
}

static void __fastcall creature_show_guard(void* display, void*, const uint32_t* key, uint32_t kind, const void* scale,
                                           const char* name, int slot, void* window)
{
    if (g_portrait_fix && key && readable(key, 12)) {
        bool by_name = !key[0] && name && readable(name, 1) && *name;
        if (!by_name && (!key[0] || !creature_key_known(key))) {
            static uintptr_t spm_get = H->sym("Editors::cSpeciesManager::Get");
            const uint8_t* spm = spm_get ? skg::cdecl_call<const uint8_t*>(spm_get) : nullptr;
            uint32_t sp[3] = {};
            if (spm && readable(spm + 0xA4, 12))
                memcpy(sp, spm + 0xA4, sizeof sp);
            bool use = sp[0] && creature_key_known(sp);
            unsigned n = use ? ++g_portrait_species : ++g_portrait_skipped;
            if (n <= 8 || n % 100 == 0)
                H->log(M, SK_WARN, "game fixes: a creature portrait of %08X/%08X/%08X (slot %d) cannot be loaded here: %s "
                       "%08X/%08X/%08X (BUG-1111, %u)", key[0], key[1], key[2], slot,
                       use ? "the world's species" : "skipped, the world's species is not here either", sp[0], sp[1], sp[2], n);
            if (!use)
                return;
            g_creature_show_orig(display, sp, kind, scale, name, slot, window);
            return;
        }
    }
    g_creature_show_orig(display, key, kind, scale, name, slot, window);
}

// BUG-0304 (docs/re/space.md#space-captain-items-null, GitHub #203): the captain screen's equipment palette
// (SporeCoop::CaptainItems_Palette 0xF179E0) loads the captain's item list from the captain's property list
// {captain, 0x00B1B104, captain group | 0xE500} (SporeCoop::CaptainProps_Get, SporeCoop::CaptainItems_Load) and calls
// SporeCoop::CollectableItems_5970D0 (thiscall(items, int n) ret 4, void) on the result without a null check: a read of
// 0x4D04 at 0x5971D4 when this game has no such list (a guest in the host's Space world: coop sends the host's captain
// creature, not that property list; a captain made without Galactic Adventures). The game's other users of the list
// take null as "no items" (0x5C6820 / 0x5C66E0: everything available, 0x5BF710, 0xFDBF80), so the guard returns at
// once for a null list, as the method does for an empty one. Callers: the palette 0xF17A19 (badge and accepted
// mission), 0xF16CED and 0xF125BB (the same palette's list). Wine's game survived the fault, Windows players crashed.
// Off: the game's code (0.7.15.2).
using ItemsMarkFn = void(__thiscall*)(void*, int);
static ItemsMarkFn g_items_mark_orig;
static bool g_captain_items_fix = true;
COOP_FIX("game.captain_items", "BUG-0304", g_captain_items_fix,
         "gamefixes: the captain screen of a captain whose item list this game does not have (a guest in the host's "
         "Space world) shows no item limits instead of a crash at 0x5971D4");
static std::atomic<unsigned> g_items_null{0};

static const uint32_t* player_captain_key()
{
    static uintptr_t emp_get = H->sym("Simulator::GetPlayerEmpire");
    const uint8_t* emp = emp_get ? skg::cdecl_call<const uint8_t*>(emp_get) : nullptr;
    return emp && readable(emp + 0xC4, 12) ? (const uint32_t*)(emp + 0xC4) : nullptr;
}

static void __fastcall items_mark_guard(void* items, void*, int n)
{
    if (!items && g_captain_items_fix) {
        unsigned c = ++g_items_null;
        if (c <= 8 || c % 100 == 0) {
            const uint32_t* ck = player_captain_key();
            H->log(M, SK_WARN, "game fixes: the captain's item list is not in this game (captain %08X/%08X/%08X): "
                   "no item limits shown (BUG-0304, %u)", ck ? ck[0] : 0, ck ? ck[1] : 0, ck ? ck[2] : 0, c);
        }
        return;
    }
    g_items_mark_orig(items, n);
}

// BUG-1278 (docs/re/space.md#space-captain-items-null): the captain panel 0xFE7560 (modes 0 and 2: the rank badge, an
// accepted mission) fills its stats with three cdecl void() helpers, SporeCoop::CaptainPanel_Stats1..3 (0xFE7140,
// 0xFE7250, 0xFE7330), each reading cSpeciesManager::GetSpeciesProfile(captain) without a null check (0xC02A14 /
// +0x644 / +0x648): a captain this game has no species profile of (captain 0, BUG-1111) faults there next, once
// BUG-0304's guard lets the panel go on. The guard skips a helper when the profile is null (its fields keep their
// text). Off: the game's code (0.7.15.2).
using VoidFn = void(__cdecl*)();
static VoidFn g_stats_orig[3];
static bool g_captain_stats_fix = true;
COOP_FIX("game.captain_stats", "BUG-1278", g_captain_stats_fix,
         "gamefixes: the captain panel's stats of a captain this game has no species of are left out instead of a "
         "crash at 0xC02A14");
static std::atomic<unsigned> g_stats_skipped{0};

template <int I> static void __cdecl stats_guard()
{
    if (g_captain_stats_fix) {
        const uint32_t* ck = player_captain_key();
        game::Key k{ck ? ck[0] : 0, ck ? ck[1] : 0, ck ? ck[2] : 0};
        if (!game::species_by_key(k)) { // the same lookup the helper makes next (the profile is cached after it)
            unsigned c = ++g_stats_skipped;
            if (c <= 8 || c % 100 == 0)
                H->log(M, SK_WARN, "game fixes: the captain %08X/%08X/%08X has no species profile here: captain stats %d "
                       "left out (BUG-1278, %u)", k.instance, k.type, k.group, I + 1, c);
            return;
        }
    }
    g_stats_orig[I]();
}

// coop.captain (BUG-1111): the player empire's captain, the world's species, the guard's counts; tests: `open` shows the
// captain screen as the game's Space update does (SpaceGameUI_ShowCaptainScreen(ui, 0, 0): a UI whose rank badge was
// never clicked builds it and goes on to the portrait, the reporter's path), `species <hex>` / `species restore` points
// the species manager's player species at another instance (a species this game cannot copy, as the "Name Your
// Captain" of the reporter's game met) and back
static uint32_t g_species_saved;
static int c_captain(void*, int argc, const char* const* argv, SkOut* out)
{
    static uintptr_t emp_get = H->sym("Simulator::GetPlayerEmpire"), spm_get = H->sym("Editors::cSpeciesManager::Get");
    static uintptr_t ui_get = H->sym("SporeCoop::SpaceGameUI_Get"), show = H->sym("SporeCoop::SpaceGameUI_ShowCaptainScreen");
    uint8_t* emp = emp_get ? skg::cdecl_call<uint8_t*>(emp_get) : nullptr;
    uint8_t* spm = spm_get ? skg::cdecl_call<uint8_t*>(spm_get) : nullptr;
    if (spm && !readable(spm + 0xA4, 12))
        spm = nullptr;
    if (argc > 2 && !strcmp(argv[1], "species") && spm) {
        uint32_t& inst = *(uint32_t*)(spm + 0xA4);
        if (!strcmp(argv[2], "restore")) {
            if (g_species_saved)
                inst = g_species_saved;
            g_species_saved = 0;
        } else {
            if (!g_species_saved)
                g_species_saved = inst;
            inst = (uint32_t)strtoul(argv[2], nullptr, 16);
        }
    } else if (argc > 1 && !strcmp(argv[1], "plant") && emp) {
        // tests (BUG-1279): the captain gets the property list of the galaxy menu's captain template (the game's own path
        // for a new captain: CaptainProps_Copy, saved into the captain's database), then the host sends it at once
        static uintptr_t copy = H->sym("SporeCoop::CaptainProps_Copy"), tmpl = H->sym("SporeCoop::GACaptain_PropsTemplate");
        void* list = nullptr;
        bool ok = copy && tmpl && skg::cdecl_call<bool>(copy, (const uint32_t*)(emp + 0xC4), (const uint32_t*)tmpl, &list,
                                                        (void*)nullptr);
        if (list)
            skg::vcall<void>(list, 1); // (the copy's reference: Release)
        creations::captain_list_recheck();
        H->out_printf(out, "captain list %s\n", ok ? "planted" : "not planted");
    } else if (argc > 1 && !strcmp(argv[1], "open")) {
        void* ui = ui_get ? skg::cdecl_call<void*>(ui_get) : nullptr;
        if (game::mode_id() != modes::kSpace || !ui || !show) {
            H->out_printf(out, "no Space UI\n");
            return 1;
        }
        skg::thiscall<void>(show, ui, 0, 0);
        H->out_printf(out, "captain screen shown\n");
    }
    const uint32_t* ck = emp && readable(emp + 0xC4, 12) ? (const uint32_t*)(emp + 0xC4) : nullptr;
    const uint32_t* sk = spm ? (const uint32_t*)(spm + 0xA4) : nullptr;
    // BUG-1279: whether this game has the captain's property list (the game's own lookup, SporeCoop::CaptainProps_Get)
    static uintptr_t props_get = H->sym("SporeCoop::CaptainProps_Get");
    void* props = nullptr;
    bool has_props = ck && ck[0] && props_get && skg::cdecl_call<bool>(props_get, ck, &props);
    if (props)
        skg::vcall<void>(props, 1); // (Release)
    H->out_printf(out, "props=%d ", (int)has_props);
    H->out_printf(out, "captain=%08X/%08X/%08X species=%08X/%08X/%08X%s portraits: species %u skipped %u fix=%d "
                  "items: none %u fix=%d stats: skipped %u fix=%d\n",
                  ck ? ck[0] : 0, ck ? ck[1] : 0, ck ? ck[2] : 0, sk ? sk[0] : 0, sk ? sk[1] : 0, sk ? sk[2] : 0,
                  g_species_saved ? " (species changed by a test)" : "", g_portrait_species.load(), g_portrait_skipped.load(),
                  (int)g_portrait_fix, g_items_null.load(), (int)g_captain_items_fix, g_stats_skipped.load(),
                  (int)g_captain_stats_fix);
    return 0;
}

// BUG-0686 (docs/re/space.md#space-ufo-gfx-null): the ship gfx factory (SporeCoop::UfoGfx_Create 0xE994D0, slot 2 of
// the gfx vtable 0x1486F6C, thiscall(any, cUFO*) ret 4) news a cUFOGfx (0xD8 bytes, ctor 0xE993A0), runs its
// InitFromUfo (vt 0x24), then, outside game mode 0x1654C10, writes GetModel() (vt 0x2C) +4 |= 0x20 without a null
// check: a read of 0x4 at 0xE99524 when the model world made no model for the ship's key (SetModel keeps none; the
// BUG-0546 substitute needs a known ship model, which a Creature game has not). Seen on the host when the
// Creature Drama Manager's UFO visit started while the evolution vote held the editor request (lab lanes 2 and 3,
// whose Sporepedia caches hold UFO summaries only). The gfx's message listener (this = gfx + 0x3C,
// SporeCoop::UfoGfx_HandleMessage 0xE9A7A0, thiscall(listener, id, data) ret 8) writes GetModel()+0x18 on message
// 0x604C6F4 without a check too (0xE9A908, data 0x18). The guard makes the gfx the game's way and skips the flag
// on a null model; the listener does nothing for 0x604C6F4 on a gfx without a model. Off: the game's code (0.7.10).
using UfoGfxCreateFn = void*(__thiscall*)(void*, void*);
using UfoGfxMsgFn = uint8_t(__thiscall*)(void*, uint32_t, void*);
using UfoGfxCtorFn = void*(__thiscall*)(void*);
using NewFn = void*(__cdecl*)(size_t, const char*, int, int, int, int);
using ModeFn = uint32_t(__cdecl*)();
static UfoGfxCreateFn g_ufo_create_orig;
static UfoGfxMsgFn g_ufo_msg_orig;
static UfoGfxCtorFn g_ufo_ctor;
static NewFn g_game_new;
static ModeFn g_game_mode;
static bool g_ufo_gfx_fix = true;
COOP_FIX("game.ufo_gfx", "BUG-0686", g_ufo_gfx_fix,
         "gamefixes: a ship gfx the model world made no model for is made and kept without the null model's writes (no fault at 0xE99524 / 0xE9A908)");
static std::atomic<unsigned> g_ufo_gfx_null{0}, g_ufo_msg_skipped{0};
static constexpr uint32_t kUfoGfxModeNoFlag = 0x1654C10, kUfoMsgModel = 0x604C6F4;

static void* ufo_gfx_model(void* gfx)
{
    if (!gfx || !readable(gfx, 4))
        return nullptr;
    void** vt = *(void***)gfx;
    if (!vt || !readable(vt + 0x2C / 4, 4))
        return nullptr;
    using GetModelFn = void*(__thiscall*)(void*);
    return ((GetModelFn)vt[0x2C / 4])(gfx);
}

static void* __fastcall ufo_gfx_create_guard(void* self, void*, void* ufo)
{
    if (!g_ufo_gfx_fix || !g_ufo_ctor || !g_game_new || !g_game_mode)
        return g_ufo_create_orig(self, ufo);
    void* mem = g_game_new(0xD8, "Simulator/cUFOGfx", 0, 0, 0, 0);
    if (!mem)
        return g_ufo_create_orig(self, ufo); // (the game's own path: it faults on a null gfx too)
    void* gfx = g_ufo_ctor(mem);
    void** vt = *(void***)gfx;
    using InitFn = void(__thiscall*)(void*, void*);
    ((InitFn)vt[0x24 / 4])(gfx, ufo);
    void* model = ufo_gfx_model(gfx);
    if (model) {
        if (g_game_mode() != kUfoGfxModeNoFlag)
            *(uint32_t*)((uint8_t*)model + 4) |= 0x20;
    } else {
        unsigned n = ++g_ufo_gfx_null;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_WARN, "game fixes: a ship gfx was made without a model (ship %p): kept, no fault (BUG-0686, %u)", ufo, n);
    }
    return gfx;
}

static uint8_t __fastcall ufo_gfx_msg_guard(void* listener, void*, uint32_t id, void* data)
{
    if (g_ufo_gfx_fix && id == kUfoMsgModel && listener && !ufo_gfx_model((uint8_t*)listener - 0x3C)) {
        unsigned n = ++g_ufo_msg_skipped;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_WARN, "game fixes: a ship gfx without a model: its message %08X skipped (BUG-0686, %u)", id, n);
        return 1;
    }
    return g_ufo_msg_orig(listener, id, data);
}

std::string ufo_plant(unsigned n)
{
    g_ufo_plant = n;
    char b[128];
    snprintf(b, sizeof b, "the next %u ship model(s) get the planted unknown key %08X/%08X/%08X (planted so far %u)\n", n,
             kPlantedUfo[0], kPlantedUfo[1], kPlantedUfo[2], g_ufo_planted.load());
    return b;
}

std::string ufo_forget()
{
    char b[96];
    snprintf(b, sizeof b, "forgot the last known ship model %08X/%08X/%08X\n", g_ufo_good[0], g_ufo_good[1], g_ufo_good[2]);
    memset(g_ufo_good, 0, sizeof g_ufo_good);
    return b;
}

std::string arm_attack_cut()
{
    if (!g_attack_orig)
        return "no attack node guard\n";
    g_attack_cut_test = 1;
    return "armed: the next NPC in its attack animation loses its target (" + std::to_string(g_attack_cuts) + " so far)\n";
}

// BUG-0582: the Tribe creature attack's attackers (behaviour update 0xD73FD0, its state 3: walk to a spot round
// the attacked place) take a free spot with 0xD72720 cdecl(bool, const Vector3* a, const Vector3* b, rec*, u32* out):
// rec is the spot record of the place's planet cell from a global sorted table (0xC945C0 by the cell id the
// behaviour's start 0xD73930 stored at +0xC0, null when the cell has no record) and is read without a check
// (rec+0x40 / +0x44 the spots, 0x1C bytes each). Its sibling 0xD72690 (giving a spot back) checks the null. A host
// faulted there every frame after its own creature attack (lab, tribe_bounce_world). With no record the guard
// answers "no free spot" (out = -1, false), the game's own branch that ends the attacker's behaviour.
using TakeSpotFn = uint32_t(__cdecl*)(const float*, const float*, void*, uint32_t*);
static TakeSpotFn g_spot_orig;
static std::atomic<unsigned> g_spots_missing{0};
static std::atomic<int> g_spot_cut_test{0}; // tests: coop.spotcut (the next lookup finds no record)
static unsigned g_spot_cuts = 0;

static uint32_t __cdecl take_spot_guard(const float* a, const float* b, void* rec, uint32_t* out)
{
    if (g_spot_cut_test && rec) {
        g_spot_cut_test = 0;
        g_spot_cuts++;
        H->log(M, SK_WARN, "game fixes: tests: an attacker's spot record %p is left out (BUG-0582)", rec);
        rec = nullptr;
    }
    if (!rec) {
        unsigned n = ++g_spots_missing;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_INFO, "game fixes: a creature attack's attacker has no spot record: its attack ends (BUG-0582, %u)", n);
        if (out)
            *out = 0xFFFFFFFFu;
        return 0xFFFFFF00u; // AL = 0, as the game's own "no free spot"
    }
    return g_spot_orig(a, b, rec, out);
}

std::string arm_spot_cut()
{
    if (!g_spot_orig)
        return "no attack spot guard\n";
    g_spot_cut_test = 1;
    return "armed: the next attacker's spot lookup finds no record (" + std::to_string(g_spot_cuts) + " so far)\n";
}

// ---- BUG-0575: an attached effect of a model whose effect object is broken ----
// A model (a creature's spatial at +0xC0, a projectile's view, ...) keeps its attached effects in a vector at +0xC0 /
// +0xC4 (0x3C bytes each: +0 key, +4 effect id, +8 enabled, +9 / +0xA restart flags, +0xC distance threshold, +0x38
// the effect, a counted reference; SpatialEffects_Add 0xC8AFB0). SpatialEffects_UpdateByDistance 0xC8ABF0
// (thiscall(owner), every view update) starts an effect that came into the camera's range (vt 8(0) =
// VisualEffect_Start 0xA82660) and stops one that left it (vt 0xC(0)); SpatialEffects_SetTransform 0xC89EF0 moves
// them. Start calls vt 8 of every component of the effect (vector +0x144..+0x148, 0x5C bytes, object at +0x38)
// without a check. A guest crashed there after the home camera jump (0xA826F3, read of 0x94: the first component's
// call returned through a freed object's vtable with esi = 1, edi = 0). Before either loop the guard checks every
// listed effect: its vtable and slots in the game, and for a VisualEffect its components (vector sane, each object's
// vtable in the game, slots 2 / 3 in its code). A broken one leaves the list without a call (no Release on freed
// memory: the reference is lost, not dropped twice); the game makes the effect again when it wants it.
// Not verified against the players' crash: who freed the component is not known (docs/re/tribe.md#tribe-model-fx-guard).
using OwnerFn = void(__thiscall*)(void*);
using OwnerXfFn = void(__thiscall*)(void*, void*);
static OwnerFn g_fx_dist_orig;
static OwnerXfFn g_fx_xf_orig;
static std::atomic<unsigned> g_model_fx_dropped{0};
static uintptr_t g_fx_vt, g_fx_start;
static uint8_t* g_fxcut_owner; // tests (coop.fxcut): the planted effect's list owner, entry index, effect
static int g_fxcut_entry = -1, g_fxcut_stage;
static uint8_t* g_fxcut_fx;
static uint32_t g_fxcut_thr, g_fxcut_saved[2];
static double g_fxcut_at;

static uintptr_t g_fxcut_vt[16];              // the freed component's "vtable": nulls (vt 8 = a call through null)
static uintptr_t g_fxcut_obj[0x60 / 4];       // the freed component
static uintptr_t g_fxcut_comp[0x5C / 4];      // one component record of 0x5C bytes, +0x38 = the object
static unsigned g_fxcut_done, g_fxcut_planted;

static bool heap_ptr(uintptr_t p) { return p >= 0x10000 && p < 0xFFFE0000u && !(p & 3); }
static bool in_image(uintptr_t p) { return p >= g_code_lo && p < g_code_hi; }
static bool in_text(uintptr_t p) { return p >= g_text_lo && p < g_text_hi; }
static bool vt_ok(uintptr_t obj, int slot_a, int slot_b)
{
    if (slot_a < 0 || slot_b < 0 || !heap_ptr(obj) || !readable((const void*)obj, sizeof(uintptr_t)))
        return false;
    uintptr_t vt = *(const uintptr_t*)obj;
    int max_slot = slot_a > slot_b ? slot_a : slot_b;
    size_t vt_bytes = (size_t)(max_slot + 1) * sizeof(uintptr_t);
    if (!in_image(vt) || (vt & 3) || vt > g_code_hi - vt_bytes || !readable((const void*)vt, vt_bytes))
        return false;
    return in_text(((const uintptr_t*)vt)[slot_a]) && in_text(((const uintptr_t*)vt)[slot_b]);
}

// the listed effect is one the loops may call (Start / Stop / IsRunning / SetTransform)
static bool model_fx_ok(uintptr_t fx)
{
    if (!vt_ok(fx, 2, 3) || !vt_ok(fx, 4, 6))
        return false;
    if (*(const uintptr_t*)fx != g_fx_vt) // another effect class: its components are not known
        return true;
    if (!readable((const void*)fx, 0x14C))
        return false;
    uintptr_t b = at<uintptr_t>((void*)fx, 0x144), e = at<uintptr_t>((void*)fx, 0x148);
    if (!b && !e)
        return true;
    if (!heap_ptr(b) || e < b || (e - b) % 0x5C || (e - b) / 0x5C > 512 || !readable((const void*)b, (size_t)(e - b)))
        return false;
    for (uintptr_t c = b; c < e; c += 0x5C)
        if (!vt_ok(at<uintptr_t>((void*)c, 0x38), 2, 3))
            return false;
    return true;
}

static void model_fx_scrub(void* owner, const char* where)
{
    if (!owner || !g_text_hi || !readable(owner, 0xC8))
        return;
    uintptr_t b = at<uintptr_t>(owner, 0xC0), e = at<uintptr_t>(owner, 0xC4);
    if (b == e || !heap_ptr(b) || e < b || (e - b) % 0x3C || (e - b) / 0x3C > 256 ||
        !readable((const void*)b, (size_t)(e - b)))
        return;
    for (uintptr_t ent = b; ent < e; ent += 0x3C) {
        uintptr_t fx = at<uintptr_t>((void*)ent, 0x38);
        if (!fx || model_fx_ok(fx))
            continue;
        *(uintptr_t*)(ent + 0x38) = 0; // the loops skip (or make again) an entry without an effect
        if ((uint8_t*)fx == g_fxcut_fx && readable((const void*)fx, 0x14C)) { // tests: the planted parts go, the real effect is whole again (leaked)
            *(uint32_t*)(fx + 0x144) = g_fxcut_saved[0];
            *(uint32_t*)(fx + 0x148) = g_fxcut_saved[1];
            g_fxcut_fx = nullptr;
            g_fxcut_done++;
        }
        unsigned n = ++g_model_fx_dropped;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_WARN, "game fixes: model %p: attached effect %08X (%p) has freed parts: dropped before %s (BUG-0575, %u)",
                   owner, at<uint32_t>((void*)ent, 4), (void*)fx, where, n);
    }
}

// tests (coop.fxcut): the state of the guest's crash, made on purpose, on the next list owner the range check sees
// with a running VisualEffect that may restart (+8 and +9 or +0xA). Its threshold is set to 0 for a moment (the
// game's own loop stops it); once stopped, its component vector is pointed at one component whose object has a
// vtable of nulls (a freed component) and the threshold is put back: the same range check starts it (as after the
// home camera jump) and calls through null in VisualEffect_Start, unless the guard drops it first.
static uint8_t* fxcut_entry(void* owner, int i)
{
    if (!owner || !readable(owner, 0xC8))
        return nullptr;
    uintptr_t b = at<uintptr_t>(owner, 0xC0), e = at<uintptr_t>(owner, 0xC4);
    if (!heap_ptr(b) || e < b || (e - b) % 0x3C || i < 0 || b + (i + 1) * 0x3C > e ||
        !readable((const void*)b, (size_t)(e - b)))
        return nullptr;
    return (uint8_t*)b + i * 0x3C;
}

static void fxcut_step(void* owner)
{
    if (!owner || !readable(owner, 0xC8))
        return;
    if (g_fxcut_stage == 1) { // find an owner and an entry
        uintptr_t b = at<uintptr_t>(owner, 0xC0), e = at<uintptr_t>(owner, 0xC4);
        if (b == e || !heap_ptr(b) || e < b || (e - b) % 0x3C || (e - b) / 0x3C > 256 ||
            !readable((const void*)b, (size_t)(e - b)))
            return;
        int i = 0;
        for (uintptr_t ent = b; ent < e; ent += 0x3C, i++) {
            uintptr_t fx = at<uintptr_t>((void*)ent, 0x38);
            if (!fx || !readable((const void*)fx, sizeof(uintptr_t)) || *(const uintptr_t*)fx != g_fx_vt ||
                !at<uint8_t>((void*)ent, 8) || !(at<uint8_t>((void*)ent, 9) | at<uint8_t>((void*)ent, 0xA)) ||
                !model_fx_ok(fx) || !skg::vcall<bool>((void*)fx, 0x10 / 4))
                continue;
            g_fxcut_owner = (uint8_t*)owner;
            g_fxcut_entry = i;
            g_fxcut_thr = at<uint32_t>((void*)ent, 0xC);
            *(float*)(ent + 0xC) = 0.0f; // out of range: this loop stops it
            g_fxcut_stage = 2;
            H->log(M, SK_WARN, "game fixes: tests: model %p effect %08X (%p, entry %d, threshold %.0f) is stopped for the test (BUG-0575)",
                   owner, at<uint32_t>((void*)ent, 4), (void*)fx, i, *(float*)&g_fxcut_thr);
            return;
        }
        return;
    }
    if (g_fxcut_stage != 2 || owner != g_fxcut_owner)
        return;
    uint8_t* ent = fxcut_entry(owner, g_fxcut_entry);
    uint8_t* fx = ent ? (uint8_t*)at<uintptr_t>(ent, 0x38) : nullptr;
    if (!fx || *(const uintptr_t*)fx != g_fx_vt) {
        g_fxcut_stage = 0;
        return;
    }
    if (skg::vcall<bool>(fx, 0x10 / 4)) // still fading out
        return;
    g_fxcut_vt[0] = 0; // all nulls
    g_fxcut_obj[0] = (uintptr_t)g_fxcut_vt;
    memset(g_fxcut_comp, 0, sizeof g_fxcut_comp);
    g_fxcut_comp[0x38 / 4] = (uintptr_t)g_fxcut_obj;
    g_fxcut_saved[0] = at<uint32_t>(fx, 0x144);
    g_fxcut_saved[1] = at<uint32_t>(fx, 0x148);
    *(uint32_t*)(fx + 0x144) = (uint32_t)(uintptr_t)g_fxcut_comp;
    *(uint32_t*)(fx + 0x148) = (uint32_t)(uintptr_t)g_fxcut_comp + 0x5C;
    g_fxcut_fx = fx;
    *(uint32_t*)(ent + 0xC) = g_fxcut_thr; // back in range: this check starts it
    g_fxcut_stage = 0;
    g_fxcut_planted++;
    H->log(M, SK_WARN, "game fixes: tests: model %p effect %p is stopped and has a freed part now: the range check starts it (BUG-0575)",
           owner, fx);
}

static void __fastcall fx_dist_guard(void* owner, void*)
{
    if (g_fxcut_stage)
        fxcut_step(owner);
    model_fx_scrub(owner, "the camera range check");
    g_fx_dist_orig(owner);
}

static void __fastcall fx_xf_guard(void* owner, void*, void* xf)
{
    model_fx_scrub(owner, "its move");
    g_fx_xf_orig(owner, xf);
}

static void fxcut_frame()
{
    if (g_fxcut_stage && H->time_seconds() - g_fxcut_at > 20) {
        if (g_fxcut_stage == 2)
            if (uint8_t* ent = fxcut_entry(g_fxcut_owner, g_fxcut_entry))
                *(uint32_t*)(ent + 0xC) = g_fxcut_thr;
        H->log(M, SK_WARN, "game fixes: tests: no model effect was planted in 20 s (stage %d, BUG-0575)", g_fxcut_stage);
        g_fxcut_stage = 0;
    }
}

static std::string fxcut_arm()
{
    if (!g_fx_dist_orig || !g_fx_vt)
        return "no model effect guard\n";
    g_fxcut_stage = 1;
    g_fxcut_at = H->time_seconds();
    return "armed: the next model with a running attached effect gets a freed part (" + std::to_string(g_fxcut_planted) +
           " planted so far)\n";
}

static int c_fxcut(void*, int, const char* const*, SkOut* out)
{
    H->out_printf(out, "%s", fxcut_arm().c_str());
    return 0;
}

// coop.fxlist <creature>: its attached effects (tests, RE)
static int c_fxlist(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "all")) { // every creature with attached effects: pointer, noun, count, running
        struct Acc { SkOut* out; unsigned shown; } acc{out, 0};
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* a = (Acc*)u;
                if ((noun != kCitizenNoun && noun != kAnimalNoun) || !game::object_alive(o) || a->shown >= 64)
                    return true;
                uint8_t* owner = (uint8_t*)o + 0xC0;
                uintptr_t b = at<uintptr_t>(owner, 0xC0), e = at<uintptr_t>(owner, 0xC4);
                if (!heap_ptr(b) || e <= b)
                    return true;
                unsigned run = 0, n = (unsigned)((e - b) / 0x3C);
                for (uintptr_t ent = b; ent < e; ent += 0x3C) {
                    uintptr_t fx = at<uintptr_t>((void*)ent, 0x38);
                    run += fx && model_fx_ok(fx) && skg::vcall<bool>((void*)fx, 0x10 / 4);
                }
                H->out_printf(a->out, "%p noun=%08X effects=%u running=%u\n", o, noun, n, run);
                a->shown++;
                return true;
            },
            &acc);
        H->out_printf(out, "%u creatures with attached effects\n", acc.shown);
        return 0;
    }
    void* c = argc > 1 ? (void*)strtoul(argv[1], nullptr, 16) : game::avatar();
    if (!c || !readable(c, 0x200)) {
        H->out_printf(out, "no such creature\n");
        return 1;
    }
    uint8_t* owner = (uint8_t*)c + 0xC0;
    uintptr_t b = at<uintptr_t>(owner, 0xC0), e = at<uintptr_t>(owner, 0xC4);
    H->out_printf(out, "creature %p: %u attached effects (dropped %u, planted %u, tests done %u)\n", c,
                  heap_ptr(b) && e >= b ? (unsigned)((e - b) / 0x3C) : 0u, g_model_fx_dropped.load(), g_fxcut_fx ? 1u : 0u,
                  g_fxcut_done);
    int i = 0;
    for (uintptr_t ent = b; heap_ptr(b) && ent < e && i < 32; ent += 0x3C, i++) {
        uintptr_t fx = at<uintptr_t>((void*)ent, 0x38);
        bool ok = fx && model_fx_ok(fx);
        H->out_printf(out, "  %d key=%08X id=%08X on=%u restart=%u/%u thr=%.0f fx=%p vfx=%d ok=%d running=%d parts=%d\n", i,
                      at<uint32_t>((void*)ent, 0), at<uint32_t>((void*)ent, 4), at<uint8_t>((void*)ent, 8),
                      at<uint8_t>((void*)ent, 9), at<uint8_t>((void*)ent, 0xA), at<float>((void*)ent, 0xC), (void*)fx,
                      fx && *(const uintptr_t*)fx == g_fx_vt, ok, ok ? (int)skg::vcall<bool>((void*)fx, 0x10 / 4) : -1,
                      ok && *(const uintptr_t*)fx == g_fx_vt ? (int)((at<uintptr_t>((void*)fx, 0x148) - at<uintptr_t>((void*)fx, 0x144)) / 0x5C) : -1);
    }
    return 0;
}

// ---- BUG-0584: a free fruit the plants' fruit take would free ----
// The flora (Flora_Get) keeps two counted vectors of cFruit (docs/re/creature.md#creature-fruit-pool-guard): free fruit
// +0x1B8F44..+0x1B8F4C (eaten, kept for reuse) and loose fruit +0x1B905C..+0x1B9064. Its drop maker 0xB09790 takes
// one with Flora_TakeFruitForDrop 0xB08DF0 (thiscall(flora) -> cFruit*: the last free one, else the loose one
// farthest from the camera) and calls its AddRef (vt 0) at once. The free path's pop drops the pool's reference and
// its own before it returns: a free fruit whose only reference was the pool's (+0x8 == 1: a fruit of the save eaten
// without the eat node's DestroyInstance, worldobj's wobj.fruit_saved) is freed there and the caller called through
// the freed memory (a host at 0xB097C2, lab 20261105-100942). Before the take the guard takes such free fruit, and any
// entry of the two vectors that is not a cFruit (its vtable), out of its vector without a Release (kept alive: a few
// hundred bytes lost); a null take is the game's own "no fruit" (nothing falls this time).
using TakeFruitFn = void*(__thiscall*)(void*);
static TakeFruitFn g_take_fruit_orig;
static std::atomic<unsigned> g_fruit_dropped{0};
static uintptr_t g_fruit_vt;
constexpr size_t kFreeFruit = 0x1B8F44, kLooseFruit = 0x1B905C;

static unsigned fruit_vec_scrub(uint8_t* flora, size_t off)
{
    if (!flora || !readable(flora + off, 8))
        return 0;
    uintptr_t* b = at<uintptr_t*>(flora, off);
    uintptr_t* e = at<uintptr_t*>(flora, off + 4);
    if (!b || !heap_ptr((uintptr_t)b) || e < b || e - b > 100000 ||
        !readable(b, (size_t)(e - b) * sizeof(uintptr_t)))
        return 0;
    const size_t need = (off == kFreeFruit) ? 12u : sizeof(uintptr_t);
    unsigned n = 0;
    for (uintptr_t* p = b; p < e;) {
        // a free fruit whose only reference is the pool's is freed by the take's pop (it releases the pool's
        // reference and its own): it leaves the pool without a Release (kept alive, a few hundred bytes lost)
        if (heap_ptr(*p) && readable((const void*)*p, need) && *(const uintptr_t*)*p == g_fruit_vt &&
            (off != kFreeFruit || at<uint32_t>((void*)*p, 8) > 1)) {
            p++;
            continue;
        }
        memmove(p, p + 1, (e - p - 1) * sizeof *p);
        e--;
        n++;
    }
    *(uintptr_t**)(flora + off + 4) = e;
    return n;
}

static void* __fastcall take_fruit_guard(void* flora, void*)
{
    if (flora && g_fruit_vt) {
        unsigned f = fruit_vec_scrub((uint8_t*)flora, kFreeFruit), l = fruit_vec_scrub((uint8_t*)flora, kLooseFruit);
        if (f + l) {
            unsigned n = g_fruit_dropped += f + l;
            H->log(M, SK_WARN, "game fixes: %u freed fruit in the fruit pool (free %u, loose %u): taken out before a fruit falls (BUG-0584, %u)",
                   f + l, f, l, n);
        }
    }
    return g_take_fruit_orig(flora);
}

// coop.fruitpool: the plants' free and loose fruit (pointer, vtable ok, references +0x8, flags +0x148, state +0x16C)
static int c_fruitpool(void*, int, const char* const*, SkOut* out)
{
    static uintptr_t flora_get = H->sym("SporeCoop::Flora_Get");
    uint8_t* fl = flora_get ? ((uint8_t*(__cdecl*)())flora_get)() : nullptr;
    if (!fl) {
        H->out_printf(out, "no flora\n");
        return 1;
    }
    for (size_t off : {kFreeFruit, kLooseFruit}) {
        uintptr_t* b = at<uintptr_t*>(fl, off);
        uintptr_t* e = at<uintptr_t*>(fl, off + 4);
        H->out_printf(out, "%s %d:", off == kFreeFruit ? "free" : "loose", b && e >= b ? (int)(e - b) : -1);
        for (uintptr_t* p = b; p && p < e && p - b < 64; p++) {
            bool ok = heap_ptr(*p) && *(const uintptr_t*)*p == g_fruit_vt;
            if (ok)
                H->out_printf(out, " %08X/r%u/f%X/s%u", (unsigned)*p, at<uint32_t>((void*)*p, 8), at<uint32_t>((void*)*p, 0x148),
                              at<uint32_t>((void*)*p, 0x16C));
            else
                H->out_printf(out, " %08X/bad", (unsigned)*p);
        }
        H->out_printf(out, "\n");
    }
    return 0;
}

static bool patch_slot(uintptr_t* slot, uintptr_t value)
{
    DWORD old;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old))
        return false;
    *slot = value;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return true;
}

// BUG-0506 (and GitHub issue #190): the game's Pictures / Movies / Animations save areas (0x11AC196..0x11AC198) are
// directory databases in Documents\My Spore Creations (dir id 0xA0214B), made once by the app's init
// (0x6B3760). When that folder cannot be made (Documents missing, redirected, blocked by Windows'
// controlled folder access, or a file of that name) the areas are never registered, and the game
// settings window (its builder 0x602070, from GameSettings::Show) calls
// Resource::GetDatabaseByID(0x11AC197)->vt 0x28 without a null check: a read of 0 at 0x6025A9.
// The editors read Pictures the same way (PlayModeBackgrounds 0x633750: GetDatabaseByID(0x11AC196)->vt 0x5C).
// Seen with the ru-ru Steam install, whose installer writes PlayerDir "??? ????????" (the Russian name lost
// in a code page): a folder name with '?' cannot be made. Right after the app's init has made them
// (SporeCoop::SaveAreas_Init 0x6B3760), a missing area gets a fallback directory database in the game's
// AppData folder (dir id 0xA02151, as Games\Game0 and Preferences), the way that init makes them; the
// first frame and the settings builder check again (a hot reload, an init that ran before the hook).
using SettingsBuildFn = void(__thiscall*)(void*, void*, void*, void*);
using CreateSaveAreaFn = bool(__cdecl*)(uint32_t dir, const wchar_t* name, void** out, uint32_t id);
using RegisterSaveAreaFn = void(__cdecl*)(uint32_t id, void* db, void* extra);
using GetDatabaseFn = void*(__cdecl*)(uint32_t id);
static SettingsBuildFn g_settings_orig;
using AreasInitFn = void(__cdecl*)();
static AreasInitFn g_areas_init_orig;
static bool g_areas_checked; // the startup check ran (after the app's init or in the first frame)
static CreateSaveAreaFn g_create_area;
static RegisterSaveAreaFn g_register_area;
static GetDatabaseFn g_get_db;
static std::atomic<unsigned> g_areas_made{0}, g_areas_failed{0};

static void ensure_save_areas()
{
    static const struct {
        uint32_t id;
        const wchar_t* name;
    } kAreas[] = {{0x011AC196, L"Pictures"}, {0x011AC197, L"Movies"}, {0x011AC198, L"Animations"}};
    if (!g_get_db || !g_create_area || !g_register_area)
        return;
    for (const auto& a : kAreas) {
        if (g_get_db(a.id))
            continue;
        void* db = nullptr;
        bool ok = g_create_area(0x00A02151, a.name, &db, a.id) && db;
        if (ok) {
            g_register_area(a.id, db, nullptr);
            // the creator's reference, released as the app's init does (secondary interface at +4, slot 1)
            void* ref = (uint8_t*)db + 4;
            ((void(__thiscall*)(void*))(*(uintptr_t**)ref)[1])(ref);
        }
        ok = ok && g_get_db(a.id);
        unsigned n = ok ? ++g_areas_made : ++g_areas_failed;
        if (n <= 4)
            H->log(M, ok ? SK_WARN : SK_ERROR, "game fixes: save area 0x%08X (%s) was missing (Documents\\<PlayerDir> "
                   "could not be made: a PlayerDir with '?' as the ru-ru Steam install writes, or a blocked Documents): %s", a.id, std::string(a.name, a.name + wcslen(a.name)).c_str(),
                   ok ? "made in the game's AppData folder" : "the fallback failed too");
    }
}

static void log_areas(const char* when)
{
    if (!g_get_db)
        return;
    H->log(M, SK_INFO, "game fixes: save areas %s: Pictures=%p Movies=%p Animations=%p", when, g_get_db(0x011AC196),
           g_get_db(0x011AC197), g_get_db(0x011AC198));
}

static void __cdecl areas_init_guard()
{
    g_areas_init_orig();
    g_areas_checked = true;
    log_areas("after the game's startup");
    ensure_save_areas();
}

// BUG-0676: the galaxy menu (GalaxyGameEntry, global [0x16A1344]) keeps the planet under the mouse at +0xF8 (the
// rollover, set by the planet set's vt 0x5C 0xDF7BF0) and the picked one at +0xFC, both pointers into the planet set's
// entry vector ([0x16A15FC] +0x08..+0x0C, 0xBC bytes each, +0xB8 the entry's info panel). Its planet rebuild
// (SporeCoop::GGE_RebuildPlanets 0xDF95A0, also on 0x625D27D, which cStarManager::ReadStarsFromSaveDB sends) clears every
// entry (+0xB8 = 0, the panels freed), resizes the vector (a reallocation frees the old one) and refills it, but leaves
// both pointers alone. Leaving the menu (its exit 0xDE8160) then rolls the old planet out (vt 0x5C(0)) and calls
// 0xDF6D80 on its panel without a check: a guest that loaded a received world while the mouse rested on a planet faulted
// at 0xDF6D93 (data 0x2C); the exit stopped half-way and the menu's frame faulted at 0xE01323 in every frame after
// (chaos_tribe_awful, 22939 faults). The guard rolls the planet out the game's own way before the rebuild and drops a
// pointer that names no entry of the new vector after it. Off: the game's code alone (0.7.9).
using MenuRebuildFn = void(__thiscall*)(void*);
static MenuRebuildFn g_menu_rebuild_orig;
static uintptr_t g_gge_ptr;
static bool g_menu_hover_fix = true;
COOP_FIX("game.menu_hover", "BUG-0676", g_menu_hover_fix,
         "gamefixes: the galaxy menu forgets the planet under the mouse when it rebuilds its planets (a load after it faulted at 0xDF6D93)");
static std::atomic<unsigned> g_menu_rollouts{0}, g_menu_dropped{0}, g_menu_rebuilds{0};
static int g_menu_hover_arm = -1; // tests (coop.menuhover arm <i>): the next rebuild first puts the mouse on entry i
static bool g_menu_hover_watch;   // tests: the armed rebuild logs the rollover before and after

struct MenuPlanets {
    uint8_t* gge = nullptr;
    void* set = nullptr;
    uint8_t *begin = nullptr, *end = nullptr, *cap = nullptr;
    size_t count() const { return begin && end > begin ? (size_t)(end - begin) / 0xBC : 0; }
    bool entry(const uint8_t* p) const // a live entry of the vector with its panel
    {
        return p && p >= begin && p < end && (size_t)(p - begin) % 0xBC == 0 && readable(p + 0xB8, 4) && at<void*>(p, 0xB8);
    }
};

static MenuPlanets menu_planets(void* set)
{
    MenuPlanets m;
    m.gge = g_gge_ptr && readable((void*)g_gge_ptr, 4) ? *(uint8_t**)g_gge_ptr : nullptr;
    if (m.gge && !readable(m.gge + 0xF8, 8))
        m.gge = nullptr;
    m.set = set;
    if (set && readable(set, 0x14)) {
        m.begin = at<uint8_t*>(set, 8);
        m.end = at<uint8_t*>(set, 0xC);
        m.cap = at<uint8_t*>(set, 0x10);
    }
    return m;
}

static void* menu_planet_set()
{
    uintptr_t p = H->sym("SporeCoop::GGE_PlanetSet_ptr");
    return p && readable((void*)p, 4) ? *(void**)p : nullptr;
}

static void __fastcall menu_rebuild_guard(void* set, void*)
{
    g_menu_rebuilds++;
    MenuPlanets m = menu_planets(set);
    if (g_menu_hover_arm >= 0 && m.gge && (size_t)g_menu_hover_arm < m.count() && !at<void*>(m.gge, 0xFC)) {
        uint8_t* e = m.begin + (size_t)g_menu_hover_arm * 0xBC;
        if (m.entry(e)) {
            skg::vcall<void>(set, 0x5C / 4, (void*)e); // the rollover, as the mouse over the planet
            H->log(M, SK_WARN, "game fixes: tests: the mouse is on menu planet %d (%p) before the rebuild (%u entries, room for %u)",
                   g_menu_hover_arm, e, (unsigned)m.count(), m.cap > m.begin ? (unsigned)((m.cap - m.begin) / 0xBC) : 0u);
        }
        g_menu_hover_arm = -1;
        g_menu_hover_watch = true;
    }
    void* hover = m.gge ? at<void*>(m.gge, 0xF8) : nullptr;
    if (g_menu_hover_fix && hover && !at<void*>(m.gge, 0xFC) && m.entry((uint8_t*)hover)) {
        skg::vcall<void>(set, 0x5C / 4, (void*)nullptr); // the game's roll-out: hides the panel, +0xF8 = 0
        unsigned n = ++g_menu_rollouts;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_INFO, "game fixes: the galaxy menu rebuilds its planets with the mouse on planet %p: rolled out first (BUG-0676, %u)",
                   hover, n);
    }
    void* hover_in = hover;
    g_menu_rebuild_orig(set);
    if (g_menu_hover_watch && m.gge) {
        g_menu_hover_watch = false;
        MenuPlanets now = menu_planets(set);
        uint8_t* h = at<uint8_t*>(now.gge, 0xF8);
        H->log(M, SK_WARN, "game fixes: tests: menu rollover %p before the rebuild, %p after (%s; panel %p; %u entries at %p, were at %p)",
               hover_in, h, now.entry(h) ? "a planet of the list" : "no planet of the list", h && readable(h + 0xB8, 4) ? at<void*>(h, 0xB8) : nullptr,
               (unsigned)now.count(), now.begin, m.begin);
    }
    if (!g_menu_hover_fix || !m.gge)
        return;
    MenuPlanets now = menu_planets(set);
    for (uint32_t off : {0xF8u, 0xFCu}) {
        uint8_t* p = at<uint8_t*>(now.gge, off);
        if (!p || now.entry(p))
            continue;
        *(void**)(now.gge + off) = nullptr;
        unsigned n = ++g_menu_dropped;
        if (n <= 8 || n % 100 == 0)
            H->log(M, SK_WARN, "game fixes: the galaxy menu's %s planet %p is no planet of the rebuilt list (%u entries at %p): dropped (BUG-0676, %u)",
                   off == 0xF8 ? "rollover" : "picked", p, (unsigned)now.count(), now.begin, n);
    }
}

// coop.menuhover [arm <i> | off]: the galaxy menu's planets, its rollover / picked planet; tests: arm the rollover
static int c_menuhover(void*, int argc, const char* const* argv, SkOut* out)
{
    char b[512];
    if (argc >= 3 && !strcmp(argv[1], "arm")) {
        g_menu_hover_arm = atoi(argv[2]);
        snprintf(b, sizeof b, "armed: the next planet rebuild of the galaxy menu puts the mouse on planet %d first\n", g_menu_hover_arm);
        H->out_printf(out, "%s", b);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "off"))
        g_menu_hover_arm = -1;
    MenuPlanets m = menu_planets(menu_planet_set());
    if (argc >= 2 && !strcmp(argv[1], "list")) { // BUG-1434: the menu's planet entries (docs/re/space.md#space-lineages-menu-card)
        for (size_t i = 0; i < m.count(); i++) {
            uint8_t* e = m.begin + i * 0xBC;
            if (!readable(e, 0xBC))
                continue;
            std::string name; // +0x00 the planet's name, an eastl::wstring {begin, end, capacity}
            const char16_t* nb = at<const char16_t*>(e, 0);
            const char16_t* ne = at<const char16_t*>(e, 4);
            if (nb && ne > nb && ne - nb < 64 && readable(nb, (size_t)(ne - nb) * 2))
                for (const char16_t* c = nb; c < ne; c++)
                    name += *c < 0x80 ? (char)*c : '?';
            snprintf(b, sizeof b, "planet %u '%s': has a save %u, shown %u, save state %u, tech level %u\n", (unsigned)i, name.c_str(),
                     (unsigned)at<uint8_t>(e, 0xAC), (unsigned)at<uint8_t>(e, 0xAD), at<uint32_t>(e, 0x8C), at<uint32_t>(e, 0xA8));
            H->out_printf(out, "%s", b);
        }
    }
    int panels = 0;
    for (size_t i = 0; i < m.count(); i++)
        panels += m.entry(m.begin + i * 0xBC);
    snprintf(b, sizeof b,
             "menu=%p set=%p planets=%u (panels %d, room %u) begin=%p rollover=%p picked=%p | rebuilds %u rolled out %u dropped %u%s\n",
             m.gge, m.set, (unsigned)m.count(), panels, m.cap > m.begin ? (unsigned)((m.cap - m.begin) / 0xBC) : 0u, m.begin,
             m.gge ? at<void*>(m.gge, 0xF8) : nullptr, m.gge ? at<void*>(m.gge, 0xFC) : nullptr, g_menu_rebuilds.load(),
             g_menu_rollouts.load(), g_menu_dropped.load(), g_menu_hover_arm >= 0 ? " (armed)" : "");
    H->out_printf(out, "%s", b);
    return 0;
}

// BUG-1073 / BUG-1079: the cinematic manager's enabled flag (+0x15F, written by cCinematicManager_SetEnabled 0xADF310;
// PlayCinematic plays nothing while it is 0). The live Creature -> Tribe change clears it after CRG2TRG and the Tribe start
// sets it again; the mod's own reload of the host's Tribe right after that change (tribe.host_reload, BUG-0332) can come
// first, and a load does not set it again: the whole Tribe ran without a cinematic, and so did every stage loaded later
// in that game (campaign_tribe_end lab 20261113-133534 lane 5: 0 from 13:40:52 on, through the galaxy menu and the reload). In Civ a
// capture's cinematic (CVG_Capture) never played, so the captured city never changed hands (its ChangeOwner waits for
// the cinematic's end); in Space a destroyed ship got no death cinematic. A save loaded into a stage starts with
// cinematics on (as after the game's start): when a load ends in a stage with the flag 0, it is set again.
// `coop.fix game.cinematics_on_load off`: left as the load found it (0.7.13).
static bool g_cine_load_fix = true;
COOP_FIX("game.cinematics_on_load", "BUG-1073", g_cine_load_fix,
         "game: a save loaded into a stage plays its cinematics again when an earlier stage change left them off");
static std::atomic<unsigned> g_cine_restored{0};
static uint32_t g_cine_prev_mode;
static uint8_t* cine_mgr()
{
    static uintptr_t get = H->sym("Simulator::cCinematicManager::Get");
    uint8_t* m = get ? skg::cdecl_call<uint8_t*>(get) : nullptr;
    return m && readable(m, 0x160) ? m : nullptr;
}
static void cine_load_frame()
{
    uint32_t mode = game::mode_id();
    uint32_t prev = g_cine_prev_mode;
    g_cine_prev_mode = mode;
    if (prev != modes::kLoad || mode == modes::kLoad || !g_cine_load_fix)
        return;
    if (mode != modes::kCreature && mode != modes::kTribe && mode != modes::kCiv && mode != modes::kSpace &&
        mode != modes::kCell)
        return;
    uint8_t* m = cine_mgr();
    static uintptr_t set = H->sym("SporeCoop::cCinematicManager_SetEnabled");
    if (!m || !set || at<uint8_t>(m, 0x15F))
        return;
    skg::thiscall<void>(set, m, 1);
    g_cine_restored++;
    H->log(M, SK_WARN, "game fixes: the cinematics were off after the load into mode %08X: on again (BUG-1073)", mode);
}
std::string cinematics_state()
{
    uint8_t* m = cine_mgr();
    char b[160];
    snprintf(b, sizeof b, "cinematics enabled=%d state=%u id=%08X restored_on_load=%u fix=%d", m ? (int)at<uint8_t>(m, 0x15F) : -1,
             m ? at<uint32_t>(m, 0x2C) : 0u, m ? at<uint32_t>(m, 0x148) : 0u, g_cine_restored.load(), (int)g_cine_load_fix);
    return b;
}
std::string cinematics_set(bool on)
{
    uint8_t* m = cine_mgr();
    static uintptr_t set = H->sym("SporeCoop::cCinematicManager_SetEnabled");
    if (!m || !set)
        return "no cinematic manager";
    skg::thiscall<void>(set, m, on ? 1 : 0);
    return cinematics_state();
}

static int c_cine(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off"))) { // tests: as the game's own stage changes
        H->out_printf(out, "%s\n", cinematics_set(!strcmp(argv[1], "on")).c_str());
        return 0;
    }
    H->out_printf(out, "%s\n", cinematics_state().c_str());
    return 0;
}

// BUG-1536: on Cell shutdown (0xE82060..0xE82079) the game unregisters static Cell fluid-field object 0x15A839C
// (surface id 0x01010003) and frees cCellGame (+0x4108 fluid/particle pool) WITHOUT clearing [0x16B3C04] (cCellGame::_ptr)
// BUG-1536: Cell fluid-field lifetime guard. CellWorld_Shutdown (0xE7F9B0, called by cCellGameMode::OnModeExit
// 0xE81BA0 on leaving Cell) frees the 0x30580-byte soft-body particle pool and fluid velocity grid [cCellGame+0x4108]
// (allocated by CellFluidPool_Alloc 0xE4ECA0 at 0xE80F57) via 0xE4DC60 without clearing [cCellGame+0x4108] or
// static bounds 0x16B3C88..0x16B3C9C; cCellGameMode::Shutdown (0xE8206E) also runs cCellGame_dtor (0xE63F90) without
// clearing [0x16B3C04] (because Cell_GetConsequenceTrait 0xE5C9D0 reads +0x5190 after Cell). Any Swarm particle effect
// created in Cell keeps its cached pointer [esi+0x1b0] = 0x15A839C; on the next Swarm update after Cell exit,
// vtable+0x18 (CellFluid_Contains 0xE5CA60) checks the stale static bounds and returns 1, and vtable+0x24/+0x28
// (CellFluid_Sample 0xE51850) dereferences freed [0x16B3C04]+0x4108 and faults at 0xE4E454 (host crash 146 ms after
// Cell -> Creature). Track the fluid pool's exact allocation/shutdown lifetime and guard the three vtable methods
// that read the bounds or [0x16B3C04]+0x4108. Off (`coop.fix game.cell_fluid_dtor off`): the unguarded game methods.
using CellFluidAllocFn = void*(__cdecl*)();
using CellWorldShutFn = void(__cdecl*)();
using CellGameDtorFn = void(__thiscall*)(void*);
using CellFluidContainsFn = int(__thiscall*)(void*, const float*);
using CellFluidApplyFn = void(__thiscall*)(void*, const float*);
using CellFluidSampleFn = float*(__thiscall*)(void*, float*, const float*);
static CellFluidAllocFn g_cell_fluid_alloc_orig;
static CellWorldShutFn g_cell_world_shut_orig;
static CellGameDtorFn g_cell_dtor_orig;
static CellFluidContainsFn g_cell_fluid_contains_orig;
static CellFluidApplyFn g_cell_fluid_apply_orig;
static CellFluidSampleFn g_cell_fluid_sample_orig;
static uintptr_t g_cell_fluid_obj, g_cell_fluid_bounds;
static std::atomic<bool> g_cell_fluid_alive{false};
static std::atomic<unsigned> g_cell_fluid_guarded{0};
static bool g_cell_fluid_fix = true;
COOP_FIX_UNSAFE("game.cell_fluid_dtor", "BUG-1536", g_cell_fluid_fix,
                "cell: Swarm effects lingering past Cell shutdown no longer sample the freed Cell fluid/particle pool (crash at 0x00E4E454)");

static void* __cdecl cell_fluid_alloc_guard()
{
    void* r = g_cell_fluid_alloc_orig();
    if (r)
        g_cell_fluid_alive.store(true, std::memory_order_release);
    return r;
}

static void __cdecl cell_world_shut_guard()
{
    g_cell_fluid_alive.store(false, std::memory_order_release);
    g_cell_world_shut_orig();
}

static void __fastcall cell_game_dtor_guard(void* self, void*)
{
    g_cell_fluid_alive.store(false, std::memory_order_release);
    g_cell_dtor_orig(self);
}

static int __fastcall cell_fluid_contains_guard(void* self, void*, const float* pos)
{
    if (g_cell_fluid_fix && !g_cell_fluid_alive.load(std::memory_order_acquire)) {
        unsigned n = ++g_cell_fluid_guarded;
        if (n <= 4)
            H->log(M, SK_INFO, "game fixes: skipped Swarm CellFluid_Contains after Cell shutdown (BUG-1536, #%u)", n);
        return 0;
    }
    return g_cell_fluid_contains_orig(self, pos);
}

static void __fastcall cell_fluid_apply_guard(void* self, void*, const float* pos)
{
    if (g_cell_fluid_fix && !g_cell_fluid_alive.load(std::memory_order_acquire)) {
        unsigned n = ++g_cell_fluid_guarded;
        if (n <= 4)
            H->log(M, SK_INFO, "game fixes: skipped Swarm CellFluid_Apply after Cell shutdown (BUG-1536, #%u)", n);
        return;
    }
    g_cell_fluid_apply_orig(self, pos);
}

static float* __fastcall cell_fluid_sample_guard(void* self, void*, float* out, const float* pos)
{
    if (g_cell_fluid_fix && !g_cell_fluid_alive.load(std::memory_order_acquire)) {
        unsigned n = ++g_cell_fluid_guarded;
        if (n <= 4)
            H->log(M, SK_INFO, "game fixes: skipped Swarm CellFluid_Sample after Cell shutdown (BUG-1536, #%u)", n);
        if (out)
            out[0] = out[1] = out[2] = 0.f;
        return out;
    }
    return g_cell_fluid_sample_orig(self, out, pos);
}

// tests (BUG-1536): `coop.cellfluid` status; `coop.cellfluid probe` exercises the exact Swarm call sequence
// (vtable+0x18 CellFluid_Contains -> vtable+0x24 CellFluid_Sample) on the static fluid-field object at its bounds centre
static int c_cellfluid(void*, int argc, const char* const* argv, SkOut* out)
{
    bool hooked = g_cell_fluid_alloc_orig && g_cell_world_shut_orig && g_cell_dtor_orig &&
                  g_cell_fluid_contains_orig && g_cell_fluid_apply_orig && g_cell_fluid_sample_orig;
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!hooked || !g_cell_fluid_obj || !g_cell_fluid_bounds || !readable((void*)g_cell_fluid_obj, 4) ||
            !readable((void*)g_cell_fluid_bounds, 24)) {
            H->out_printf(out, "cellfluid: symbols unavailable\n");
            return 1;
        }
        const float* b = (const float*)g_cell_fluid_bounds;
        float pos[3] = {0.5f * (b[0] + b[3]), 0.5f * (b[1] + b[4]), 0.f};
        float vel[3] = {1.f, 2.f, 3.f};
        void* obj = (void*)g_cell_fluid_obj;
        int contains = skg::vcall<int>(obj, 0x18 / 4, pos);
        float* res = skg::vcall<float*>(obj, 0x24 / 4, vel, pos);
        H->out_printf(out, "cellfluid probe: alive=%d fix=%d contains=%d vel=(%.3f %.3f %.3f) res=%d guarded=%u\n",
                      (int)g_cell_fluid_alive.load(), (int)g_cell_fluid_fix, contains, vel[0], vel[1], vel[2],
                      res == vel ? 1 : 0, g_cell_fluid_guarded.load());
        return 0;
    }
    H->out_printf(out, "cellfluid: hooked=%d alive=%d fix=%d guarded=%u\n", (int)hooked, (int)g_cell_fluid_alive.load(),
                  (int)g_cell_fluid_fix, g_cell_fluid_guarded.load());
    return 0;
}

// BUG-1544 (GitHub #222): Simulator::GetMainSpeciesImageKey (0x1065F10, called by SpaceGameUI::FillStarTooltipPlanetInfo
// when entering a star system) resolves star->GetEmpireID() -> StarManager::GetEmpire(id) for tech-5 planets and passes
// the result straight to cEmpire::IsContactedByPlayer (0xC30A70) with no null check (0xAE98E1 does the same), even though
// SpaceGameUI itself checks empireID != -1 and GetEmpire != nullptr eight instructions later (0x106D171..0x106D185). A
// save with a tech-5 planet on a star whose empire is missing or 0xFFFFFFFF crashes reading [ecx+0x84] at 0xC30A70.
// Guard cEmpire::IsContactedByPlayer so null this returns false (the caller then yields the standard unknown-species icon).
// `coop.fix space.null_empire_contact off`: calls the game's original with null this (reproduces #222 in tests).
using EmpireContactFn = bool(__thiscall*)(void*);
using PlanetOwnedFn = bool(__thiscall*)(void*);
using PlanetEmpireFn = void*(__thiscall*)(void*);
static EmpireContactFn g_empire_contact_orig;
static PlanetOwnedFn g_planet_owned_orig;
static PlanetEmpireFn g_planet_empire_fn;
static uintptr_t g_space_ui_update;
static std::atomic<unsigned> g_empire_contact_guarded{0};
static std::atomic<unsigned> g_planet_ui_guarded{0};
static bool g_empire_contact_fix = true;
COOP_FIX_UNSAFE("space.null_empire_contact", "BUG-1544", g_empire_contact_fix,
                "gamefixes: cEmpire::IsContactedByPlayer (0xC30A70) and SpaceGameUI empire badge (0x107453A) handle a null empire");

static bool __fastcall empire_contact_guard(void* emp, void*)
{
    if (!emp && g_empire_contact_fix) {
        unsigned n = ++g_empire_contact_guarded;
        if (n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: skipped cEmpire::IsContactedByPlayer on null empire (BUG-1544, mode %08X, #%u)",
                   game::mode_id(), n);
        return false;
    }
    return g_empire_contact_orig(emp);
}

static bool __fastcall planet_owned_guard(void* planet, void*)
{
    bool owned = g_planet_owned_orig(planet);
    if (!owned && g_empire_contact_fix && g_space_ui_update && g_planet_empire_fn) {
        uintptr_t ra = (uintptr_t)__builtin_return_address(0);
        if (ra >= g_space_ui_update && ra < g_space_ui_update + 0x200 && g_planet_empire_fn(planet) == nullptr) {
            unsigned n = ++g_planet_ui_guarded;
            if (n <= 8)
                H->log(M, SK_WARN,
                       "game fixes: hid SpaceGameUI empire badge for tech-5 planet with null empire (BUG-1544, #%u)", n);
            return true; // 0x1074531 jne 0x107454E -> hides badge 0x3FEA475 instead of reading [NULL+0x84]
        }
    }
    return owned;
}

// BUG-1567: two Space null-empire / unset-homestar engine faults observed in Space Rivals (and possible in any save
// with an orphaned tech-5 star or an empire colored before SetHomeStar):
// 1. SpaceGameUI cursor updater (0x0106C960, called by SpaceGameUI_Update+0xA9) and cAppModeSpace Galaxy click handler
//    (0x00FDC5F3, cAppModeSpace_OnGalaxyEntered+0x1A13) both call cStarManager::GetEmpire(star->mEmpireID) when
//    ctx == 2 and star->mTechLevel == 5, then dereference [emp + 0x84] (0x0106CA9F / 0x00FDC5FD) with no null check
//    before calling MissionManager::HasMissionFor(pol, starID) (0x00AE9B90). Returning a sentinel whose +0x84 holds
//    0xFFFFFFFE (non-wildcard, unlike 0xFFFFFFFF which 0x00AE9480 treats as wildcard) makes 0x00AE9B90 return false
//    and avoids the 65 Hz fault storm while still letting Galaxy clicks work normally.
// 2. cStarManager::GetEmpireForStar (0x00BB14D0) calls cEmpire::AddStarOwnership (0x00C34300) BEFORE
//    cEmpire::SetHomeStar (0x00C30D70). When the star already has a tech-5 planet with cCivData, AddStarOwnership
//    calls 0x00C73940 -> cEmpire::UpdateAndGetColor (0x00C32E30) while emp->mHomeStarID (+0xB0) is still 0xFFFFFFFF.
//    UpdateAndGetColor skips GetStarRecord, passes NULL to cStarRecord::GetPosition() -> 0x0000003C, and crashes in
//    cStarManager::FindStars -> 0x00BB0F22. Guard UpdateAndGetColor by temporarily supplying an owned star from
//    emp->mStars (+0x88) (or assigning a valid palette ID if mStars is empty) before calling the original.
using SmGetFn = void*(__cdecl*)();
using SmGetEmpireFn = void*(__thiscall*)(void*, uint32_t);
using SmGetStarFn = void*(__thiscall*)(void*, uint32_t);
using StarSpeciesProfileFn = void*(__thiscall*)(void*);
using EmpireUpdateColorFn = void*(__thiscall*)(void*, void*);
using SpaceUiToggleCommFn = bool(__thiscall*)(void*);

static SmGetFn g_sm_get_fn;
static SmGetEmpireFn g_sm_get_empire_orig;
static SmGetStarFn g_sm_get_star_fn;
static StarSpeciesProfileFn g_star_species_fn;
static EmpireUpdateColorFn g_update_color_orig;
static uintptr_t g_update_color_addr;
static SpaceUiToggleCommFn g_space_ui_toggle_comm_orig;
static uintptr_t g_space_ui_toggle_comm_addr;
static uintptr_t g_space_active_planet_addr;
static uintptr_t g_comm_mgr_get_fn;
static uintptr_t g_comm_screen_active_fn;
static uintptr_t g_galaxy_cursor_ra;
static uintptr_t g_galaxy_click_ra;
static uintptr_t g_space_ui_loop1_ra; // BUG-1752 (C2-1): 0x01073433
static uintptr_t g_space_ui_loop2_ra; // BUG-1752 (C2-1): 0x01073563
static std::atomic<unsigned> g_galaxy_null_empire_guarded{0};
static std::atomic<unsigned> g_space_ui_comm_guarded{0};
static std::atomic<unsigned> g_empire_color_guarded{0};
static bool g_comm_probe_null_planet = false;
static bool g_comm_probe_null_empire = false;

static bool g_galaxy_null_empire_fix = true;
COOP_FIX_UNSAFE("space.null_empire_galaxy", "BUG-1567", g_galaxy_null_empire_fix,
                "gamefixes: SpaceGameUI Galaxy cursor (0x106CA9F) and cAppModeSpace click (0xFDC5FD) handle null GetEmpire on tech-5 stars");
static bool g_empire_color_homestar_fix = true;
COOP_FIX_UNSAFE("space.empire_color_homestar", "BUG-1567", g_empire_color_homestar_fix,
                "gamefixes: cEmpire::UpdateAndGetColor (0xC32E30) handles unset or missing mHomeStarID instead of crashing at 0xBB0F22");

// Sentinel read only at +0x84 by 0x0106CA9F / 0x00FDC5FD; 0xFFFFFFFE never matches any political ID or 0xFFFFFFFF wildcard.
alignas(16) static uint32_t g_null_empire_sentinel[0x90 / 4];

static bool verify_rel32_call(uintptr_t call_site, uintptr_t expected_target)
{
    if (!readable((const void*)call_site, 5))
        return false;
    const uint8_t* p = (const uint8_t*)call_site;
    if (p[0] != 0xE8)
        return false;
    int32_t rel = 0;
    memcpy(&rel, p + 1, 4);
    return (uintptr_t)(call_site + 5 + rel) == expected_target;
}

static uintptr_t follow_rel32_call(uintptr_t call_site)
{
    if (!readable((const void*)call_site, 5))
        return 0;
    const uint8_t* p = (const uint8_t*)call_site;
    if (p[0] != 0xE8)
        return 0;
    int32_t rel = 0;
    memcpy(&rel, p + 1, 4);
    return (uintptr_t)(call_site + 5 + rel);
}

static void* __fastcall sm_get_empire_guard(void* sm, void*, uint32_t eid)
{
    void* emp = g_sm_get_empire_orig(sm, eid);
    if (!emp && g_galaxy_null_empire_fix) {
        uintptr_t ra = (uintptr_t)__builtin_return_address(0);
        if ((g_galaxy_cursor_ra && ra == g_galaxy_cursor_ra) || (g_galaxy_click_ra && ra == g_galaxy_click_ra) ||
            (g_space_ui_loop1_ra && ra == g_space_ui_loop1_ra) || (g_space_ui_loop2_ra && ra == g_space_ui_loop2_ra)) {
            unsigned n = ++g_galaxy_null_empire_guarded;
            if (n <= 8)
                H->log(M, SK_WARN,
                       "game fixes: guarded null cStarManager::GetEmpire(0x%08X) in Space UI (ra=%08X, BUG-1567/BUG-1752, #%u)",
                       eid, (unsigned)ra, n);
            return g_null_empire_sentinel;
        }
    }
    return emp;
}

// BUG-1752 (C2-2): SpaceGameUI_ToggleComm (0x01067B70) calls GetActivePlanet (0x01067C1D) and
// cPlanet::GetEmpire (0x01067C2C) then unconditionally dereferences [planet+0x13C] (0x01067C31) and
// [emp+0x84] (0x01067C37) when no comm screen is open. Allow closing an active comm screen normally;
// otherwise return true when active planet or its empire is null.
static bool __fastcall space_ui_toggle_comm_guard(void* ui, void*)
{
    if (g_galaxy_null_empire_fix) {
        bool comm_open = false;
        if (!g_comm_probe_null_planet && !g_comm_probe_null_empire && g_comm_mgr_get_fn && g_comm_screen_active_fn) {
            if (void* cm = skg::cdecl_call<void*>(g_comm_mgr_get_fn))
                comm_open = skg::thiscall<bool>(g_comm_screen_active_fn, cm);
        }
        if (!comm_open) {
            alignas(16) uint8_t fake_planet[0x150] = {};
            void* planet = g_comm_probe_null_planet
                               ? nullptr
                               : (g_comm_probe_null_empire
                                      ? (void*)fake_planet
                                      : (g_space_active_planet_addr
                                             ? skg::cdecl_call<void*>(g_space_active_planet_addr)
                                             : nullptr));
            void* emp = (planet && readable(planet, 0x140) && g_planet_empire_fn) ? g_planet_empire_fn(planet) : nullptr;
            if (!planet || !readable(planet, 0x140) || !emp || !readable(emp, 0x88)) {
                unsigned n = ++g_space_ui_comm_guarded;
                if (n <= 8 || (n & 0x3Fu) == 0)
                    H->log(M, SK_WARN,
                           "game fixes: skipped SpaceGameUI_ToggleComm with %s (planet=%p emp=%p, BUG-1752, #%u)",
                           (!planet || !readable(planet, 0x140)) ? "null active planet" : "null planet empire",
                           planet, emp, n);
                return true;
            }
        }
    }
    return g_space_ui_toggle_comm_orig(ui);
}

static bool star_has_species_profile(void* star)
{
    if (!star || !readable(star, 0x84))
        return false;
    if (!g_star_species_fn)
        return true;
    void* prof = g_star_species_fn(star);
    return prof != nullptr && readable(prof, 0x4F8);
}

static void* __fastcall empire_update_color_guard(void* emp, void*, void* out_color)
{
    if (g_empire_color_homestar_fix && readable(emp, 0xB4)) {
        uint32_t color_id = *(uint32_t*)((uint8_t*)emp + 0x10);
        if (color_id - 0x53DBCF3u > 0xBu) {
            uint32_t home_sid = *(uint32_t*)((uint8_t*)emp + 0xB0);
            void* sm = g_sm_get_fn ? g_sm_get_fn() : nullptr;
            void* home_star = (sm && g_sm_get_star_fn && home_sid != 0xFFFFFFFFu)
                                  ? g_sm_get_star_fn(sm, home_sid)
                                  : nullptr;
            if (!home_star || !star_has_species_profile(home_star)) {
                uint32_t fallback_sid = 0xFFFFFFFFu;
                void** sb = *(void***)((uint8_t*)emp + 0x88);
                void** se = *(void***)((uint8_t*)emp + 0x8C);
                if (sb && se > sb && (size_t)(se - sb) <= 4096 && readable(sb, (size_t)(se - sb) * 4)) {
                    for (void** it = sb; it < se; ++it) {
                        if (readable(*it, 0x74)) {
                            uint32_t sid = *(uint32_t*)((uint8_t*)(*it) + 0x70);
                            if (sid && sid != 0xFFFFFFFFu && sm && g_sm_get_star_fn) {
                                void* cand = g_sm_get_star_fn(sm, sid);
                                if (cand && star_has_species_profile(cand)) {
                                    fallback_sid = sid;
                                    break;
                                }
                            }
                        }
                    }
                }
                unsigned n = ++g_empire_color_guarded;
                if (fallback_sid != 0xFFFFFFFFu) {
                    if (n <= 8)
                        H->log(M, SK_WARN,
                               "game fixes: cEmpire::UpdateAndGetColor had %s (mHomeStarID=%08X); using owned star %u (BUG-1567/BUG-1752, #%u)",
                               home_star ? "null home-star species profile" : "unset mHomeStarID",
                               home_sid, fallback_sid, n);
                    void* slot = (uint8_t*)emp + 0xB0;
                    bool ledger = game::on_main();
                    size_t mark = ledger ? game::swap_open(game::swap_undo_u32, slot, home_sid, "empire_color_home") : 0;
                    *(uint32_t*)slot = fallback_sid;
                    void* ret = g_update_color_orig(emp, out_color);
                    *(uint32_t*)slot = home_sid;
                    if (ledger)
                        game::swap_close(mark);
                    return ret;
                }
                uint32_t pol = *(uint32_t*)((uint8_t*)emp + 0x84);
                uint32_t pal = 0x53DBCF3u + (pol % 12u);
                if (n <= 8)
                    H->log(M, SK_WARN,
                           "game fixes: cEmpire::UpdateAndGetColor had %s (mHomeStarID=%08X) and no star with species profile; using palette %08X (BUG-1567/BUG-1752, #%u)",
                           home_star ? "null home-star species profile" : "unset mHomeStarID",
                           home_sid, pal, n);
                *(uint32_t*)((uint8_t*)emp + 0x10) = pal;
            }
        }
    }
    return g_update_color_orig(emp, out_color);
}

// BUG-1626 (GitHub #228): two Space null-empire engine faults + defense-in-depth guard:
// 1. SpaceGameUI_UpdatePlanetRollover (0x0106BA30): at +0x4C7 calls cPlanet::GetTechLevel (0x00C70FA0); when it
//    returns 5, at +0x4CC..+0x4E0 it compares empires and reads [eax+0x84] at 0x0106BF0B without checking eax != nullptr.
//    Return 4 from GetTechLevel at that verified return address when cPlanet::GetEmpire(planet) is null.
// 2. LeavePlanet calls cEmpire::GetCultureSetCopy (0x00C35450) with emp == nullptr, crashing at 0x00AF0CE5 reading
//    [0x114]. When emp == nullptr, pass a zeroed 0x120-byte empty empire buffer so the copy constructs a valid empty
//    24-byte eastl::rbtree (root == 0).
// 3. Defense-in-depth: LeavePlanet calls cEmpire::SpawnVisitorUFO (0x00C32810) unchecked ~130 bytes later. Return a
//    static zero ResourceKey when emp == nullptr.
using PlanetTechLevelFn = int(__thiscall*)(void*);
using EmpireCultureCopyFn = void*(__thiscall*)(void*, void*);
using EmpireSpawnVisitorFn = const uint32_t*(__thiscall*)(void*);

static PlanetTechLevelFn g_planet_tech_orig;
static EmpireCultureCopyFn g_empire_culture_copy_orig;
static EmpireSpawnVisitorFn g_empire_spawn_visitor_orig;
static uintptr_t g_planet_rollover_ra;
static std::atomic<unsigned> g_rollover_null_empire_guarded{0};
static std::atomic<unsigned> g_culture_copy_null_guarded{0};
static std::atomic<unsigned> g_spawn_visitor_null_guarded{0};

static bool g_null_empire_rollover_fix = true;
COOP_FIX_UNSAFE("space.null_empire_rollover", "BUG-1626", g_null_empire_rollover_fix,
                "gamefixes: SpaceGameUI_UpdatePlanetRollover (0x106BF0B) skips [emp+0x84] when tech-5 planet has null empire");
static bool g_null_empire_leave_fix = true;
COOP_FIX_UNSAFE("space.null_empire_leave", "BUG-1626", g_null_empire_leave_fix,
                "gamefixes: cEmpire::GetCultureSetCopy (0xC35450) and SpawnVisitorUFO (0xC32810) handle null empire on LeavePlanet");

static int __fastcall planet_tech_level_guard(void* planet, void*)
{
    int ret = g_planet_tech_orig(planet);
    if (ret == 5 && g_null_empire_rollover_fix && g_planet_rollover_ra &&
        (uintptr_t)__builtin_return_address(0) == g_planet_rollover_ra && g_planet_empire_fn) {
        void* emp = planet ? g_planet_empire_fn(planet) : nullptr;
        if (!emp) {
            unsigned n = ++g_rollover_null_empire_guarded;
            if (n <= 8)
                H->log(M, SK_WARN,
                       "game fixes: guarded null empire in SpaceGameUI_UpdatePlanetRollover (planet=%p, BUG-1626, #%u)",
                       planet, n);
            return 4;
        }
    }
    return ret;
}

static void* __fastcall empire_culture_copy_guard(void* emp, void*, void* out_map)
{
    if (!emp && g_null_empire_leave_fix) {
        alignas(16) static const uint8_t kEmptyEmpireBuf[0x120] = {};
        unsigned n = ++g_culture_copy_null_guarded;
        if (n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: guarded null cEmpire::GetCultureSetCopy (out_map=%p, BUG-1626, #%u)", out_map, n);
        return g_empire_culture_copy_orig(const_cast<uint8_t*>(kEmptyEmpireBuf), out_map);
    }
    return g_empire_culture_copy_orig(emp, out_map);
}

static const uint32_t* __fastcall empire_spawn_visitor_guard(void* emp, void*)
{
    if (!emp && g_null_empire_leave_fix) {
        static const uint32_t kZeroKey[3] = {0, 0, 0};
        unsigned n = ++g_spawn_visitor_null_guarded;
        if (n <= 8)
            H->log(M, SK_WARN, "game fixes: guarded null cEmpire::SpawnVisitorUFO (BUG-1626, #%u)", n);
        return kZeroKey;
    }
    return g_empire_spawn_visitor_orig(emp);
}

// BUG-1703 (Discord crash-20261210-164620): landing on an orphaned tech-5 planet whose star record has no
// species key/empire causes cPlanet::GetSpeciesProfile (0x00C70A00 -> 0x00BBA670) to return nullptr.
// cSimPlanetHighLOD_Load (0x00FF981E) stores that null profile and passes it as arg2 to PlanetCiv_FromRecord
// (0x00FF6900), which then crashes in Simulator::cSpeciesProfile::GetSpeciesName (0x004DA3AF reading [0x520])
// and 160 bytes later passes arg2+0x504 (0x00000504) unchecked to Civ_SetSpeciesKey (0x00BEBF20).
using PlanetSpeciesProfileFn = void*(__thiscall*)(void*);
using SpeciesNameFn = void(__thiscall*)(void*, void*);
using CivSetSpeciesKeyFn = void(__thiscall*)(void*, const uint32_t*);
using PlayerEmpireFn = void*(__cdecl*)();
using EmpireSpeciesProfileFn = void*(__thiscall*)(void*);

static PlanetSpeciesProfileFn g_planet_species_orig;
static SpeciesNameFn g_species_name_orig;
static CivSetSpeciesKeyFn g_civ_species_key_orig;
static PlayerEmpireFn g_player_empire_fn;
static EmpireSpeciesProfileFn g_empire_species_fn;
static uintptr_t g_planet_species_load_ra;
static uintptr_t g_planet_species_civ_ra;
static uintptr_t g_species_name_addr;
static uintptr_t g_civ_species_key_addr;
static std::atomic<unsigned> g_planet_species_null_guarded{0};
static std::atomic<unsigned> g_species_name_null_guarded{0};
static std::atomic<unsigned> g_civ_species_key_guarded{0};

static bool g_null_species_land_fix = true;
COOP_FIX_UNSAFE("space.null_species_land", "BUG-1703", g_null_species_land_fix,
                "gamefixes: orphaned tech-5 planet load guards null cPlanet::GetSpeciesProfile / GetSpeciesName / Civ_SetSpeciesKey");

static void* __fastcall planet_species_profile_guard(void* planet, void*)
{
    void* prof = g_planet_species_orig(planet);
    if (!prof && g_null_species_land_fix) {
        uintptr_t ra = (uintptr_t)__builtin_return_address(0);
        if ((g_planet_species_load_ra && ra == g_planet_species_load_ra) ||
            (g_planet_species_civ_ra && ra == g_planet_species_civ_ra)) {
            void* fb = nullptr;
            if (g_player_empire_fn && g_empire_species_fn) {
                if (void* emp = g_player_empire_fn())
                    fb = g_empire_species_fn(emp);
            }
            if (fb) {
                unsigned n = ++g_planet_species_null_guarded;
                if (n <= 8)
                    H->log(M, SK_WARN,
                           "game fixes: guarded null cPlanet::GetSpeciesProfile on planet load (planet=%p, fallback=%p, BUG-1703, #%u)",
                           planet, fb, n);
                return fb;
            }
        }
    }
    return prof;
}

static void __fastcall species_name_guard(void* self, void*, void* out_str)
{
    if (g_null_species_land_fix && (!self || !readable(self, 0x528))) {
        unsigned n = ++g_species_name_null_guarded;
        if (n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: guarded null cSpeciesProfile::GetSpeciesName (self=%p, out=%p, BUG-1703, #%u)",
                   self, out_str, n);
        return;
    }
    g_species_name_orig(self, out_str);
}

static void __fastcall civ_species_key_guard(void* civ, void*, const uint32_t* key)
{
    if (civedit::should_block_set_species_key(civ))
        return;
    if (g_null_species_land_fix && (!key || !readable(key, 12))) {
        static const uint32_t kZeroKey[3] = {0, 0, 0};
        unsigned n = ++g_civ_species_key_guarded;
        if (n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: guarded bad key in Civ_SetSpeciesKey (civ=%p, key=%p, BUG-1703, #%u)",
                   civ, (const void*)key, n);
        g_civ_species_key_orig(civ, kZeroKey);
        return;
    }
    g_civ_species_key_orig(civ, key);
}

static int c_speciesguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc >= 2 && strcmp(argv[1], "probe") == 0) {
        unsigned n0 = g_species_name_null_guarded.load();
        unsigned k0 = g_civ_species_key_guarded.load();
        bool name_ok = false, key_ok = false;
        if (g_species_name_addr && g_species_name_orig) {
            uint16_t empty[2] = {0, 0};
            uint32_t fake_str[4] = {(uint32_t)(uintptr_t)empty, (uint32_t)(uintptr_t)empty,
                                    (uint32_t)(uintptr_t)(empty + 1), 0};
            ((SpeciesNameFn)g_species_name_addr)(nullptr, fake_str);
            name_ok = g_species_name_null_guarded.load() > n0;
        }
        if (g_civ_species_key_addr && g_civ_species_key_orig) {
            alignas(16) uint8_t fake_civ[0x280] = {};
            memset(fake_civ + 0x268, 0xAA, 12);
            ((CivSetSpeciesKeyFn)g_civ_species_key_addr)(fake_civ, (const uint32_t*)(uintptr_t)0x504);
            uint32_t wrote[3] = {};
            memcpy(wrote, fake_civ + 0x268, 12);
            key_ok = g_civ_species_key_guarded.load() > k0 && wrote[0] == 0 && wrote[1] == 0 && wrote[2] == 0;
        }
        H->out_printf(out,
                      "speciesguard probe: GetSpeciesName_null=%s Civ_SetSpeciesKey_504=%s (planet=%u name=%u key=%u)\n",
                      name_ok ? "ok" : "fail", key_ok ? "ok" : "fail",
                      g_planet_species_null_guarded.load(), g_species_name_null_guarded.load(),
                      g_civ_species_key_guarded.load());
        return (name_ok && key_ok) ? 0 : 1;
    }
    H->out_printf(out,
                  "speciesguard: fix=%d planet_hook=%d name_hook=%d key_hook=%d load_ra=%08X civ_ra=%08X guarded=%u/%u/%u\n",
                  (int)g_null_species_land_fix, (int)(g_planet_species_orig != nullptr),
                  (int)(g_species_name_orig != nullptr), (int)(g_civ_species_key_orig != nullptr),
                  (unsigned)g_planet_species_load_ra, (unsigned)g_planet_species_civ_ra,
                  g_planet_species_null_guarded.load(), g_species_name_null_guarded.load(),
                  g_civ_species_key_guarded.load());
    return 0;
}

// tests (BUG-1544): `coop.empirecontact` status; `coop.empirecontact orphan <planet_hex>` marks a planet on an unowned
// star as tech 5 (reproducing GitHub #222's save state); `coop.empirecontact probe <planet_hex>` calls
// Simulator::GetMainSpeciesImageKey on that planet record.
static int c_empirecontact(void*, int argc, const char* const* argv, SkOut* out)
{
    bool hooked = g_empire_contact_orig != nullptr && g_planet_owned_orig != nullptr;
    if (argc > 2 && (!strcmp(argv[1], "orphan") || !strcmp(argv[1], "probe"))) {
        uintptr_t sm_get = H->sym("Simulator::cStarManager::Get");
        uintptr_t get_pr = H->sym("Simulator::cStarManager::GetPlanetRecord");
        uintptr_t get_sr = H->sym("Simulator::cStarManager::GetStarRecord");
        void* sm = sm_get ? skg::cdecl_call<void*>(sm_get) : nullptr;
        uint32_t pid = (uint32_t)strtoul(argv[2], nullptr, 16);
        void* rec = (sm && get_pr) ? skg::thiscall<void*>(get_pr, sm, pid) : nullptr;
        void* star = (sm && get_sr) ? skg::thiscall<void*>(get_sr, sm, pid & 0xFFFFFFu) : nullptr;
        if (!rec || !star || !readable(rec, 0x198) || !readable(star, 0x58)) {
            H->out_printf(out, "empirecontact: planet %08X unavailable\n", pid);
            return 1;
        }
        if (!strcmp(argv[1], "orphan")) {
            uint32_t old_tech = *(uint32_t*)((uint8_t*)rec + 0x194);
            uint32_t eid = *(uint32_t*)((uint8_t*)star + 0x54);
            *(uint32_t*)((uint8_t*)rec + 0x194) = 5;
            H->out_printf(out, "empirecontact orphan %08X: tech %u -> 5, star_empire=%08X\n", pid, old_tech, eid);
            return 0;
        }
        uintptr_t get_key = H->sym("Simulator::GetMainSpeciesImageKey");
        if (!get_key) {
            H->out_printf(out, "empirecontact: GetMainSpeciesImageKey missing\n");
            return 1;
        }
        uint32_t key[3] = {0, 0, 0};
        skg::cdecl_call<void*>(get_key, key, rec);
        H->out_printf(out, "empirecontact probe %08X: key=%08X/%08X/%08X fix=%d guarded=%u ui_guarded=%u\n", pid,
                      key[0], key[1], key[2], (int)g_empire_contact_fix, g_empire_contact_guarded.load(),
                      g_planet_ui_guarded.load());
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "probe1752")) {
        bool loops_ok = g_sm_get_empire_orig != nullptr && g_space_ui_loop1_ra != 0 && g_space_ui_loop2_ra != 0;
        bool comm_planet_ok = false, comm_emp_ok = false, color_species_ok = false;
        if (g_space_ui_toggle_comm_addr && g_space_ui_toggle_comm_orig) {
            alignas(16) uint8_t dummy_ui[0x240] = {};
            unsigned c0 = g_space_ui_comm_guarded.load();
            g_comm_probe_null_planet = true;
            bool r1 = skg::thiscall<bool>(g_space_ui_toggle_comm_addr, (void*)dummy_ui);
            g_comm_probe_null_planet = false;
            comm_planet_ok = r1 && g_space_ui_comm_guarded.load() > c0;
            unsigned c1 = g_space_ui_comm_guarded.load();
            g_comm_probe_null_empire = true;
            bool r2 = skg::thiscall<bool>(g_space_ui_toggle_comm_addr, (void*)dummy_ui);
            g_comm_probe_null_empire = false;
            comm_emp_ok = r2 && g_space_ui_comm_guarded.load() > c1;
        }
        if (g_update_color_addr && g_update_color_orig && g_sm_get_fn && g_sm_get_star_fn && g_star_species_fn) {
            void* sm = g_sm_get_fn();
            uint32_t sid = argc > 2 ? (uint32_t)strtoul(argv[2], nullptr, 0) : 0;
            void* star = (sm && sid) ? g_sm_get_star_fn(sm, sid) : nullptr;
            if (star && readable(star, 0x84)) {
                uint32_t saved_type = *(uint32_t*)((uint8_t*)star + 0x4C);
                uint32_t saved_key[4] = {};
                memcpy(saved_key, (uint8_t*)star + 0x74, sizeof saved_key); // +0x74..+0x83 (key + cached profile)
                *(uint32_t*)((uint8_t*)star + 0x4C) = 0;
                memset((uint8_t*)star + 0x74, 0, sizeof saved_key);
                alignas(16) uint8_t fake_emp[0x100] = {};
                *(uint32_t*)(fake_emp + 0x10) = 0x53DBCF1u;
                *(uint32_t*)(fake_emp + 0x50) = 0x40u;
                *(uint32_t*)(fake_emp + 0x84) = 0x12345u;
                *(uint32_t*)(fake_emp + 0xB0) = sid;
                float rgb[3] = {-1.f, -1.f, -1.f};
                unsigned g0 = g_empire_color_guarded.load();
                skg::thiscall<void*>(g_update_color_addr, (void*)fake_emp, (void*)rgb);
                *(uint32_t*)((uint8_t*)star + 0x4C) = saved_type;
                memcpy((uint8_t*)star + 0x74, saved_key, sizeof saved_key);
                uint32_t want_pal = 0x53DBCF3u + (0x12345u % 12u);
                color_species_ok = g_empire_color_guarded.load() > g0 && *(uint32_t*)(fake_emp + 0x10) == want_pal;
            }
        }
        H->out_printf(out,
                      "empirecontact probe1752: loops=%s (loop1_ra=%08X loop2_ra=%08X) comm_null_planet=%s "
                      "comm_null_empire=%s color_null_species=%s comm_guarded=%u color_guarded=%u\n",
                      loops_ok ? "ok" : "fail", (unsigned)g_space_ui_loop1_ra, (unsigned)g_space_ui_loop2_ra,
                      comm_planet_ok ? "ok" : "fail", comm_emp_ok ? "ok" : "fail",
                      color_species_ok ? "ok" : "fail", g_space_ui_comm_guarded.load(),
                      g_empire_color_guarded.load());
        return (loops_ok && comm_planet_ok && comm_emp_ok && color_species_ok) ? 0 : 1;
    }
    bool galaxy_hooked = g_sm_get_empire_orig != nullptr &&
                         (g_galaxy_cursor_ra != 0 || g_galaxy_click_ra != 0 ||
                          g_space_ui_loop1_ra != 0 || g_space_ui_loop2_ra != 0);
    bool color_hooked = g_update_color_orig != nullptr;
    bool rollover_hooked = g_planet_tech_orig != nullptr && g_planet_rollover_ra != 0;
    bool leave_hooked = g_empire_culture_copy_orig != nullptr && g_empire_spawn_visitor_orig != nullptr;
    H->out_printf(out,
                  "empirecontact: hooked=%d fix=%d guarded=%u ui_guarded=%u galaxy_hooked=%d galaxy_fix=%d "
                  "galaxy_guarded=%u loop1_ra=%08X loop2_ra=%08X comm_hook=%d comm_guarded=%u "
                  "color_hooked=%d color_fix=%d color_guarded=%u "
                  "rollover_hooked=%d rollover_fix=%d rollover_guarded=%u "
                  "leave_hooked=%d leave_fix=%d culture_guarded=%u visitor_guarded=%u\n",
                  (int)hooked, (int)g_empire_contact_fix, g_empire_contact_guarded.load(), g_planet_ui_guarded.load(),
                  (int)galaxy_hooked, (int)g_galaxy_null_empire_fix, g_galaxy_null_empire_guarded.load(),
                  (unsigned)g_space_ui_loop1_ra, (unsigned)g_space_ui_loop2_ra,
                  (int)(g_space_ui_toggle_comm_orig != nullptr), g_space_ui_comm_guarded.load(),
                  (int)color_hooked, (int)g_empire_color_homestar_fix, g_empire_color_guarded.load(),
                  (int)rollover_hooked, (int)g_null_empire_rollover_fix, g_rollover_null_empire_guarded.load(),
                  (int)leave_hooked, (int)g_null_empire_leave_fix, g_culture_copy_null_guarded.load(),
                  g_spawn_visitor_null_guarded.load());
    return 0;
}

// BUG-1576: cCreatureBase::GetBoneTransform (0x00C11CB0, thiscall(creature, outPos, outQuat, boneIdx, worldSpace)
// ret 0x10) and cCreatureBase::AttachToBone (0x00C120B0, thiscall(creature, boneIdx, obj, a3, a4) ret 0x10) only check
// boneIdx == -1 before dereferencing [creature+0xB54] (mpAnimatedCreature), [ac+0x17C] (mpModel), and [mdl+0x2E4] +
// boneIdx*0x2BC. Caller cCreatureBase::cCombatant::GetHitPosition (0x00C199D0) skips its own +0xB54 null check when
// boneIdx != -1 (e.g. bone 25 on a cleaned-up/unbaked creature in Civ stage), crashing at 0x00C11CEF reading 0x17C
// (3 player crash reports in Civ Together & Civ Rivals). Return false cleanly when any pointer or bone slot is null.
using BoneXfFn = bool(__thiscall*)(void*, void*, void*, int, uint8_t);
using BoneAttachFn = bool(__thiscall*)(void*, int, void*, void*, void*);
static BoneXfFn g_bone_xf_orig;
static BoneAttachFn g_bone_attach_orig;
static uintptr_t g_bone_xf_addr;
static std::atomic<unsigned> g_bone_xf_guarded{0};
static std::atomic<unsigned> g_bone_attach_guarded{0};
static bool g_creature_bone_fix = true;
COOP_FIX_UNSAFE("game.creature_bone_null", "BUG-1576", g_creature_bone_fix,
                "gamefixes: cCreatureBase::GetBoneTransform (0xC11CB0) and AttachToBone (0xC120B0) return false when mpAnimatedCreature (+0xB54), mpModel (+0x17C), or bone entry is null");

static bool creature_bone_slot_ok(const void* creature, int bone_idx, bool check_entry_ptr)
{
    if (bone_idx == -1)
        return true; // original returns false cleanly without reading +0xB54
    if (bone_idx < 0 || bone_idx > 4096 || !readable(creature, 0xB58))
        return false;
    const void* ac = *(const void* const*)((const uint8_t*)creature + 0xB54);
    if (!ac || !readable(ac, 0x180))
        return false;
    const void* mdl = *(const void* const*)((const uint8_t*)ac + 0x17C);
    if (!mdl || !readable(mdl, 0x2EC))
        return false;
    const uint8_t* bones = *(const uint8_t* const*)((const uint8_t*)mdl + 0x2E4);
    const uint8_t* bones_end = *(const uint8_t* const*)((const uint8_t*)mdl + 0x2E8);
    if (!bones || !bones_end || bones_end <= bones)
        return false;
    const size_t span = (size_t)(bones_end - bones);
    if (span % 0x2BCu != 0 || (size_t)bone_idx >= span / 0x2BCu)
        return false;
    const uint8_t* slot = bones + (size_t)bone_idx * 0x2BCu;
    if (!readable(slot, 0x2BC))
        return false;
    if (check_entry_ptr) {
        const void* bone_obj = *(const void* const*)slot;
        if (!bone_obj || !readable(bone_obj, 0x144))
            return false;
    }
    return true;
}

static bool __fastcall bone_xf_guard(void* creature, void*, void* out_pos, void* out_quat, int bone_idx,
                                     uint8_t world_space)
{
    if (g_creature_bone_fix && !creature_bone_slot_ok(creature, bone_idx, false)) {
        unsigned n = ++g_bone_xf_guarded;
        if (n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: guarded null animated creature/model in GetBoneTransform (creature=%p bone=%d world=%u mode=%08X, BUG-1576, #%u)",
                   creature, bone_idx, (unsigned)world_space, game::mode_id(), n);
        return false;
    }
    return g_bone_xf_orig(creature, out_pos, out_quat, bone_idx, world_space);
}

static bool __fastcall bone_attach_guard(void* creature, void*, int bone_idx, void* obj, void* a3, void* a4)
{
    if (g_creature_bone_fix && (obj || a3) && !creature_bone_slot_ok(creature, bone_idx, true)) {
        unsigned n = ++g_bone_attach_guarded;
        if (n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: guarded null animated creature/model in AttachToBone (creature=%p bone=%d mode=%08X, BUG-1576, #%u)",
                   creature, bone_idx, game::mode_id(), n);
        return false;
    }
    return g_bone_attach_orig(creature, bone_idx, obj, a3, a4);
}

// tests (BUG-1576): `coop.boneguard` status; `coop.boneguard probe` invokes the hooked Creature_GetBoneTransform on a
// synthetic zeroed creature (+0xB54 == nullptr) with bone_idx = 25, world_space = 1 (reproduces 0x00C11CEF read of 0x17C).
static int c_boneguard(void*, int argc, const char* const* argv, SkOut* out)
{
    bool hooked = g_bone_xf_orig != nullptr && g_bone_attach_orig != nullptr;
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_bone_xf_addr) {
            H->out_printf(out, "boneguard: Creature_GetBoneTransform missing\n");
            return 1;
        }
        std::vector<uint8_t> fake_creature(0xC00, 0); // +0xB54 == nullptr
        float pos[3] = {1.0f, 2.0f, 3.0f};
        float quat[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        bool ok = skg::thiscall<bool>(g_bone_xf_addr, fake_creature.data(), pos, quat, 25, (uint8_t)1);
        H->out_printf(out, "boneguard probe: ret=%d fix=%d xf_guarded=%u attach_guarded=%u\n", (int)ok,
                      (int)g_creature_bone_fix, g_bone_xf_guarded.load(), g_bone_attach_guarded.load());
        return 0;
    }
    H->out_printf(out, "boneguard: hooked=%d fix=%d xf_hook=%d attach_hook=%d xf_guarded=%u attach_guarded=%u\n",
                  (int)hooked, (int)g_creature_bone_fix, (int)(g_bone_xf_orig != nullptr),
                  (int)(g_bone_attach_orig != nullptr), g_bone_xf_guarded.load(), g_bone_attach_guarded.load());
    return 0;
}

// BUG-1589 (Discord SporeCoop-report-20261127-061420.zip): Guest in Civilization stage crashed during
// world reset / leaving to galaxy menu to load host's Civ world at cCity::GetBoundingRadius+6 (GOG 0x00BD95C6,
// Steam 0x00E395C6, read of 0x0000025C with eax=0). cCity::GetBoundingRadius (cCity spatial vtable +0x70)
// unconditionally reads [city_spatial + 0x204] (cCity::mpCityWalls = city + 0x324) and loads [walls + 0x25C]
// without a null check; when UTFWin rollover/modal teardown (0x00B7CC70 -> 0x00B7CCC3) queries a city after
// GalaxyMenu_SimReset nulled mpCityWalls, it faults. Return 0.0f when mpCityWalls is null or unreadable.
static bool g_city_walls_null_fix = true;
COOP_FIX("game.city_walls_null", "BUG-1589", g_city_walls_null_fix,
         "game: guard cCity::GetBoundingRadius against null mpCityWalls (+0x324) during Civ world reset / teardown");
using CityRadiusFn = float(__thiscall*)(void*);
static CityRadiusFn g_city_radius_orig = nullptr;
static uintptr_t g_city_radius_addr = 0;
static std::atomic<unsigned> g_city_radius_guarded{0};

static float __fastcall city_radius_guard(void* city_spatial, void*)
{
    if (g_city_walls_null_fix) {
        if (!city_spatial || !readable((uint8_t*)city_spatial + 0x204, 4)) {
            unsigned n = ++g_city_radius_guarded;
            if (n <= 8)
                H->log(M, SK_WARN,
                       "game fixes: guarded unreadable city spatial in cCity::GetBoundingRadius (spatial=%p, BUG-1589, #%u)",
                       city_spatial, n);
            return 0.0f;
        }
        void* walls = *(void**)((uint8_t*)city_spatial + 0x204);
        if (!walls || !readable((uint8_t*)walls + 0x25C, 4)) {
            unsigned n = ++g_city_radius_guarded;
            if (n <= 8)
                H->log(M, SK_WARN,
                       "game fixes: guarded null/unreadable mpCityWalls in cCity::GetBoundingRadius (spatial=%p walls=%p mode=%08X, BUG-1589, #%u)",
                       city_spatial, walls, game::mode_id(), n);
            return 0.0f;
        }
    }
    return g_city_radius_orig(city_spatial);
}

static int c_cityradius(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_city_radius_addr) {
            H->out_printf(out, "cityradius: cCity_GetBoundingRadius missing\n");
            return 1;
        }
        std::vector<uint8_t> fake_spatial(0x220, 0); // +0x204 mpCityWalls == nullptr
        float r = skg::thiscall<float>(g_city_radius_addr, fake_spatial.data());
        H->out_printf(out, "cityradius probe: r=%.2f fix=%d guarded=%u\n", r, (int)g_city_walls_null_fix,
                      g_city_radius_guarded.load());
        return 0;
    }
    H->out_printf(out, "cityradius: hooked=%d fix=%d guarded=%u\n", (int)(g_city_radius_orig != nullptr),
                  (int)g_city_walls_null_fix, g_city_radius_guarded.load());
    return 0;
}

// BUG-1602: UTFWin::UILayout::FindWindowByID (0x00810650, thiscall void*(UILayout*, uint32_t id, bool recursive)
// ret 8) dereferences [ecx+0x14] without checking ecx != nullptr. When a Civ Rivals guest clicks the City Planner's
// Anthem (music) tab on an NPC-origin city, 0x00EA304B passes [esi+0x14]==nullptr into FindWindowByID and faults
// (0xC0000005, data=0x14). The caller at 0x00EA305A already checks `test eax, eax; je` and exits cleanly on nullptr.
static bool g_uilayout_find_null_fix = true;
COOP_FIX("game.uilayout_find_null", "BUG-1602", g_uilayout_find_null_fix,
         "game: guard UTFWin::UILayout::FindWindowByID against null this pointer (Civ Rivals City Planner Anthem tab crash)");
using UILayoutFindFn = void*(__thiscall*)(void*, uint32_t, bool);
static UILayoutFindFn g_uilayout_find_orig = nullptr;
static uintptr_t g_uilayout_find_addr = 0;
static std::atomic<unsigned> g_uilayout_find_guarded{0};

static void* __fastcall uilayout_find_guard(void* layout, void*, uint32_t id, bool recursive)
{
    if (g_uilayout_find_null_fix && (!layout || !readable(layout, 0x18))) {
        unsigned n = ++g_uilayout_find_guarded;
        if (n <= 8 || (n & 0xFFu) == 0)
            H->log(M, SK_WARN,
                   "game fixes: guarded null/unreadable UILayout in UTFWin::UILayout::FindWindowByID (layout=%p id=0x%08X mode=%08X, BUG-1602, #%u)",
                   layout, (unsigned)id, game::mode_id(), n);
        return nullptr;
    }
    return g_uilayout_find_orig(layout, id, recursive);
}

// Verified retail EP1 cCityMusicEditor::SetVisibility (0x00E9FFF0, thiscall void(void*, uint8_t) ret 4):
// When Init() fails (e.g. cNPCCityMusic on Civ Rivals Guests), mpLayout (+0xDC) has mpObjectCollection (+0x14)
// == nullptr so UILayout::IsVisible() always returns false. Calling SetVisibility(1) then permanently sets
// global audio duck 0x1D3D023A = 1.0f and registers 12 audio VU monitors while SetVisibility(0) early-returns.
constexpr uintptr_t kEp1CityMusicEditorSetVisibility = 0x00E9FFF0u;
using CityMusicVisFn = void(__thiscall*)(void*, uint8_t);
static CityMusicVisFn g_city_music_vis_orig = nullptr;
static std::atomic<unsigned> g_city_music_vis_guarded{0};

static void __fastcall city_music_vis_guard(void* self, void*, uint8_t visible)
{
    if (g_uilayout_find_null_fix && self && readable(self, 0xE0)) {
        void* layout = *(void**)((uint8_t*)self + 0xDC);
        if (!layout || !readable(layout, 0x18) || *(void**)((uint8_t*)layout + 0x14) == nullptr) {
            unsigned n = ++g_city_music_vis_guarded;
            if (n <= 8 || (n & 0xFFu) == 0)
                H->log(M, SK_WARN,
                       "game fixes: skipped cCityMusicEditor::SetVisibility(%u) with uninitialized mpLayout "
                       "(self=%p layout=%p mode=%08X, #%u)",
                       (unsigned)visible, self, layout, game::mode_id(), n);
            return;
        }
    }
    g_city_music_vis_orig(self, visible);
}

static int c_uilayoutguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_uilayout_find_addr) {
            H->out_printf(out, "uilayoutguard: UTFWin::UILayout::FindWindowByID missing\n");
            return 1;
        }
        void* r = skg::thiscall<void*>(g_uilayout_find_addr, (void*)nullptr, 0x04EFC540u, true);
        H->out_printf(out, "uilayoutguard probe: r=%p fix=%d guarded=%u\n", r, (int)g_uilayout_find_null_fix,
                      g_uilayout_find_guarded.load());
        return 0;
    }
    H->out_printf(out, "uilayoutguard: hooked=%d fix=%d guarded=%u\n", (int)(g_uilayout_find_orig != nullptr),
                  (int)g_uilayout_find_null_fix, g_uilayout_find_guarded.load());
    return 0;
}

// BUG-1609: BVH mesh node packer (0x007299D0, cdecl void(void* rootNode, void* outTable)) runs on worker threads
// during creation/building mesh import. It assumes rootNode and every internal node have non-null left (+0x2C) and
// right (+0x30) children, crashing at 0x00729A5A (fld [ebp+ebx*4+0x14], read 0x00000014) when an imported building
// yields a leaf/degenerate root with null children (bypasses main-loop SEH and kills the client process).
static bool g_bvh_pack_guard_fix = true;
COOP_FIX("game.bvh_pack_guard", "BUG-1609", g_bvh_pack_guard_fix,
         "game: guard worker-thread BVH node packer (0x007299D0) against null left/right children on imported building meshes");
using BvhPackFn = void(__cdecl*)(void*, void*);
static BvhPackFn g_bvh_pack_orig = nullptr;
static uintptr_t g_bvh_pack_addr = 0;
static std::atomic<unsigned> g_bvh_pack_guarded{0};

static bool bvh_tree_valid(const void* root)
{
    if (!root)
        return false;
    const void* stack[256];
    size_t sp = 0;
    stack[sp++] = root;
    unsigned visited = 0;
    while (sp > 0) {
        if (++visited > 65536)
            return false;
        const void* n = stack[--sp];
        if (!readable(n, 0x34))
            return false;
        uint32_t axis = at<uint32_t>(n, 0x28);
        const void* left = at<const void*>(n, 0x2C);
        const void* right = at<const void*>(n, 0x30);
        if (axis > 2u || !left || !right || !readable(left, 0x34) || !readable(right, 0x34))
            return false;
        if (at<const void*>(right, 0x2C) != nullptr) {
            if (sp >= 256)
                return false;
            stack[sp++] = right;
        }
        if (at<const void*>(left, 0x2C) != nullptr) {
            if (sp >= 256)
                return false;
            stack[sp++] = left;
        }
    }
    return true;
}

static void __cdecl bvh_pack_guard(void* root, void* out)
{
    if (g_bvh_pack_guard_fix) {
        if (!out || !readable(out, 8)) {
            ++g_bvh_pack_guarded;
            return;
        }
        uint32_t count = at<uint32_t>(out, 4);
        if (count > 0 && !bvh_tree_valid(root)) {
            *(uint32_t*)((uint8_t*)out + 4) = 0;
            unsigned n = ++g_bvh_pack_guarded;
            if (n <= 8 || (n & 0x3Fu) == 0)
                H->log(M, SK_WARN,
                       "game fixes: guarded degenerate BVH tree in BVH_PackNodes (root=%p count=%u tid=%lu, BUG-1609, #%u)",
                       root, (unsigned)count, (unsigned long)GetCurrentThreadId(), n);
            return;
        }
    }
    g_bvh_pack_orig(root, out);
}

static int c_bvhguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_bvh_pack_addr) {
            H->out_printf(out, "bvhguard: SporeCoop::BVH_PackNodes missing\n");
            return 1;
        }
        uint32_t fake_node[16] = {};
        uint32_t fake_out[4] = {0, 1, 0, 0};
        skg::cdecl_call<void>(g_bvh_pack_addr, (void*)fake_node, (void*)fake_out);
        H->out_printf(out, "bvhguard probe: out_count=%u fix=%d guarded=%u\n", (unsigned)fake_out[1],
                      (int)g_bvh_pack_guard_fix, g_bvh_pack_guarded.load());
        return 0;
    }
    H->out_printf(out, "bvhguard: hooked=%d fix=%d guarded=%u\n", (int)(g_bvh_pack_orig != nullptr),
                  (int)g_bvh_pack_guard_fix, g_bvh_pack_guarded.load());
    return 0;
}

// BUG-1610: cSpatialObject::SetBoundingBox (0x00C892F0, thiscall void(void*, const float bbox[6], float scale) ret 8)
// checks mpModel (+0x9C) at 0x00C8947A and jumps to 0x00C89496 when null, where bit 0x40 of +0x50 still dereferences
// [eax+0x6C] at 0x00C8949C (0xC0000005). During Civ guest reload/reconnect, vehicles without loaded models faulted 3x
// per load, aborting stage-entry frames and stranding the client on a black screen with leaked pause 04BF38A7=1.
static bool g_spatial_bbox_null_fix = true;
COOP_FIX("game.spatial_bbox_null_model", "BUG-1610", g_spatial_bbox_null_fix,
         "game: guard cSpatialObject::SetBoundingBox against null mpModel (+0x9C) when flag 0x40 (+0x50) is set");
using SpatialBboxFn = void(__thiscall*)(void*, const float*, float);
static SpatialBboxFn g_spatial_bbox_orig = nullptr;
static uintptr_t g_spatial_bbox_addr = 0;
static std::atomic<unsigned> g_spatial_bbox_guarded{0};

static void __fastcall spatial_bbox_guard(void* self, void*, const float* bbox, float scale)
{
    if (g_spatial_bbox_null_fix && self && readable(self, 0xA4)) {
        auto* bytes = (uint8_t*)self;
        void* model = *(void**)(bytes + 0x9C);
        uint8_t flags = bytes[0x50];
        if ((flags & 0x40u) && (!model || !readable(model, 0x70))) {
            bool ledger = game::on_main();
            size_t mark = ledger ? game::swap_open(game::swap_undo_or32, bytes + 0x50, 0x40u, "spatial_bbox_flag") : 0;
            bytes[0x50] = (uint8_t)(flags & ~0x40u);
            g_spatial_bbox_orig(self, bbox, scale);
            bytes[0x50] |= 0x40u;
            if (ledger)
                game::swap_close(mark);
            unsigned n = ++g_spatial_bbox_guarded;
            if (n <= 8 || (n & 0xFFu) == 0)
                H->log(M, SK_WARN,
                       "game fixes: guarded null mpModel (+0x9C) with flag 0x40 in cSpatialObject::SetBoundingBox (self=%p mode=%08X, BUG-1610, #%u)",
                       self, game::mode_id(), n);
            return;
        }
    }
    g_spatial_bbox_orig(self, bbox, scale);
}

static int c_bboxguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_spatial_bbox_addr) {
            H->out_printf(out, "bboxguard: SporeCoop::SpatialObject_SetBoundingBox missing\n");
            return 1;
        }
        alignas(16) uint8_t fake_spatial[0xB0] = {};
        fake_spatial[0x50] = 0x40;
        const float bbox[6] = {-1.f, -1.f, -1.f, 1.f, 1.f, 1.f};
        skg::thiscall<void>(g_spatial_bbox_addr, (void*)fake_spatial, bbox, 1.0f);
        H->out_printf(out, "bboxguard probe: flags=0x%02X fix=%d guarded=%u\n", (unsigned)fake_spatial[0x50],
                      (int)g_spatial_bbox_null_fix, g_spatial_bbox_guarded.load());
        return 0;
    }
    H->out_printf(out, "bboxguard: hooked=%d fix=%d guarded=%u\n", (int)(g_spatial_bbox_orig != nullptr),
                  (int)g_spatial_bbox_null_fix, g_spatial_bbox_guarded.load());
    return 0;
}

// BUG-1616 (Discord report by Alexeimon): EditorRigblock::Load (0x00441910, thiscall bool(..., partInstance,
// partGroup, ...), ret 0x20) fetches the part's property list via IBakeManager::vt+0x58(partInstance, partGroup)
// (0x00415650 -> PropManager::GetPropertyList). When the client lacks the part (e.g. RLE-compressed C&C part IDs
// 0x3E3A3A37 / 0x78BBEE40, SharedLibrary PNGs, Pollination downloads, Bot Parts, or modded parts), this+0xC
// stays null; 0x00441F1D sets local ok=0 but forgets to return and crashes at 0x00441F3B reading [eax].
// Substituting missing parts on the fly with creations::runtime_part_substitute eliminates 0x00441F3B from every
// code path.
static bool g_rigblock_part_guard_fix = true;
COOP_FIX("content.rigblock_part_guard", "BUG-1616", g_rigblock_part_guard_fix,
         "creations: substitute missing part property lists in EditorRigblock::Load (0x00441910) to prevent 0x00441F3B");
using EditorRigblockLoadFn = bool(__thiscall*)(void*, uint32_t, uint32_t, void*, void*, float, uint32_t, uint32_t,
                                               uint32_t);
static EditorRigblockLoadFn g_rigblock_load_orig = nullptr;
static uintptr_t g_bake_mgr_get_addr = 0;
static std::atomic<unsigned> g_rigblock_part_guarded{0};

bool rigblock_part_guard_active() { return g_rigblock_part_guard_fix && g_rigblock_load_orig != nullptr; }

static void* bake_mgr_part_prop(uint32_t id, uint32_t group)
{
    if (!g_bake_mgr_get_addr || !id)
        return (void*)1;
    void* bm = skg::cdecl_call<void*>(g_bake_mgr_get_addr);
    if (!bm || !readable(bm, 4))
        return (void*)1;
    return skg::vcall<void*>(bm, 0x58 / 4, id, group);
}

static bool __fastcall rigblock_load_guard(void* self, void*, uint32_t partInstance, uint32_t partGroup, void* a3,
                                           void* a4, float scale, uint32_t a6, uint32_t a7, uint32_t a8)
{
    if (g_rigblock_part_guard_fix && partInstance != 0 && !bake_mgr_part_prop(partInstance, partGroup)) {
        uint32_t sub = creations::runtime_part_substitute(partInstance, partGroup);
        uint32_t effGroup = partGroup;
        if (!sub || !bake_mgr_part_prop(sub, effGroup)) {
            constexpr uint32_t kCreatureDetailFallback = 0x0330D834u;
            constexpr uint32_t kCreaturePartGroup = 0x40626000u;
            if (bake_mgr_part_prop(kCreatureDetailFallback, kCreaturePartGroup)) {
                sub = kCreatureDetailFallback;
                effGroup = kCreaturePartGroup;
            } else {
                sub = 0;
            }
        }
        unsigned n = ++g_rigblock_part_guarded;
        if (n <= 16 || (n & 0x3Fu) == 0)
            H->log(M, SK_WARN,
                   "game fixes: EditorRigblock::Load missing part %08X (group %08X) -> %s %08X (group %08X, BUG-1616, #%u)",
                   partInstance, partGroup, sub ? "substituted with" : "aborted, no fallback", sub, effGroup, n);
        if (!sub)
            return false;
        if (self && readable(self, 0x24)) {
            if (*(uint32_t*)((uint8_t*)self + 0x1C) == partInstance)
                *(uint32_t*)((uint8_t*)self + 0x1C) = sub;
            if (*(uint32_t*)((uint8_t*)self + 0x20) == partGroup)
                *(uint32_t*)((uint8_t*)self + 0x20) = effGroup;
        }
        return g_rigblock_load_orig(self, sub, effGroup, a3, a4, scale, a6, a7, a8);
    }
    return g_rigblock_load_orig(self, partInstance, partGroup, a3, a4, scale, a6, a7, a8);
}

static int c_rigblockguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        uint32_t id = argc > 2 ? (uint32_t)strtoul(argv[2], nullptr, 16) : 0xDEADBEEFu;
        uint32_t grp = argc > 3 ? (uint32_t)strtoul(argv[3], nullptr, 16) : 0x40626000u;
        void* has = bake_mgr_part_prop(id, grp);
        uint32_t sub = creations::runtime_part_substitute(id, grp);
        void* sub_ok = sub ? bake_mgr_part_prop(sub, grp) : nullptr;
        H->out_printf(out, "rigblockguard probe: id=%08X grp=%08X has=%d sub=%08X sub_ok=%d hooked=%d fix=%d guarded=%u\n",
                      id, grp, (int)(has != nullptr), sub, (int)(sub_ok != nullptr),
                      (int)(g_rigblock_load_orig != nullptr), (int)g_rigblock_part_guard_fix,
                      g_rigblock_part_guarded.load());
        return 0;
    }
    H->out_printf(out, "rigblockguard: hooked=%d fix=%d guarded=%u\n", (int)(g_rigblock_load_orig != nullptr),
                  (int)g_rigblock_part_guard_fix, g_rigblock_part_guarded.load());
    return 0;
}

// BUG-1617 (GitHub #225, Space Rivals playtest): Planet_MarkPlacementMask (0x00BBD410, cdecl bool(const float pos[3],
// float radius, void* grid)) normalizes pos onto a 128x128 cubemap occupancy grid without checking for |pos| == 0.
// When a rival-mirrored planet created by FillPlanetDataForTechLevel has cCityData::pos == (0,0,0), 0/0 produces NaN,
// cvttss2si yields 0x80000000, and 0x00BBD808 crashes reading buffer+0x80000000. Returning false on degenerate poses
// prevents the crash unconditionally.
static bool g_planet_mask_guard_fix = true;
COOP_FIX("space.planet_mask_guard", "BUG-1617", g_planet_mask_guard_fix,
         "space: guard Planet_MarkPlacementMask (0x00BBD410) against zero/NaN city positions (0x00BBD808)");
using PlanetMaskFn = bool(__cdecl*)(const float*, float, void*);
static PlanetMaskFn g_planet_mask_orig = nullptr;
static uintptr_t g_planet_mask_addr = 0;
static std::atomic<unsigned> g_planet_mask_guarded{0};

static bool __cdecl planet_mask_guard(const float* pos, float radius, void* grid)
{
    if (g_planet_mask_guard_fix) {
        bool bad = !pos || !readable(pos, 12) || !grid || !readable(grid, 0x14) || !std::isfinite(radius);
        float x = 0.f, y = 0.f, z = 0.f;
        if (!bad) {
            x = pos[0];
            y = pos[1];
            z = pos[2];
            float len2 = x * x + y * y + z * z;
            bad = !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(len2) || len2 < 1e-4f;
        }
        if (bad) {
            unsigned n = ++g_planet_mask_guarded;
            if (n <= 8 || (n & 0xFFu) == 0)
                H->log(M, SK_WARN,
                       "game fixes: skipped degenerate Planet_MarkPlacementMask pos=(%.2f,%.2f,%.2f) r=%.2f grid=%p (BUG-1617, #%u)",
                       x, y, z, radius, grid, n);
            return false;
        }
    }
    return g_planet_mask_orig(pos, radius, grid);
}

static int c_planetmaskguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_planet_mask_addr) {
            H->out_printf(out, "planetmaskguard: SporeCoop::Planet_MarkPlacementMask missing\n");
            return 1;
        }
        const float zero_pos[3] = {0.f, 0.f, 0.f};
        uint32_t fake_grid[8] = {};
        fake_grid[2] = 128;
        bool r = skg::cdecl_call<bool>(g_planet_mask_addr, zero_pos, 10.f, (void*)fake_grid);
        H->out_printf(out, "planetmaskguard probe: ret=%d fix=%d guarded=%u\n", (int)r,
                      (int)g_planet_mask_guard_fix, g_planet_mask_guarded.load());
        return 0;
    }
    H->out_printf(out, "planetmaskguard: hooked=%d fix=%d guarded=%u\n", (int)(g_planet_mask_orig != nullptr),
                  (int)g_planet_mask_guard_fix, g_planet_mask_guarded.load());
    return 0;
}

// BUG-1619 (Space Rivals playtest):
//  1) MissionCtrl_CheckHomeworldMission (0x00FEEFD0, thiscall void(void*, void*) ret 4) calls
//     Simulator::GetActivePlanet() (0x01021110) at 0x00FEF19D and immediately reads [eax+0x13C] at 0x00FEF1A2
//     without a null check, causing a 772k caught-fault storm and aborted landings when no planet is active.
//  2) EmpireGrowth_ExpandStar (0x00FEB3A0, thiscall void(void*, void* star, void*) ret 8) passes a null
//     cStarRecord* to 0x00C30A30 (lea eax,[ecx+0x88]) and crashes reading [0x8C] at 0x00FEB3C1.
static bool g_space_null_guard_fix = true;
COOP_FIX("space.mission_and_growth_guards", "BUG-1619", g_space_null_guard_fix,
         "space: guard MissionCtrl_CheckHomeworldMission (0x00FEEFD0) on null active planet and EmpireGrowth_ExpandStar (0x00FEB3A0) on null star");
using MissionHomeCheckFn = void(__thiscall*)(void*, void*);
using EmpireExpandStarFn = void(__thiscall*)(void*, void*, void*);
static MissionHomeCheckFn g_mission_home_orig = nullptr;
static EmpireExpandStarFn g_empire_expand_orig = nullptr;
static uintptr_t g_mission_home_addr = 0;
static uintptr_t g_empire_expand_addr = 0;
static std::atomic<unsigned> g_mission_home_guarded{0};
static std::atomic<unsigned> g_empire_expand_guarded{0};
static bool g_mission_probe_null_planet = false;

static void __fastcall mission_home_check_guard(void* self, void*, void* arg1)
{
    if (g_space_null_guard_fix && g_space_active_planet_addr) {
        void* planet = g_mission_probe_null_planet ? nullptr : skg::cdecl_call<void*>(g_space_active_planet_addr);
        if (!planet || !readable(planet, 0x140)) {
            unsigned n = ++g_mission_home_guarded;
            if (n == 1 || (n & 0xFFFu) == 0)
                H->log(M, n == 1 ? SK_WARN : SK_INFO,
                       "game fixes: skipped MissionCtrl_CheckHomeworldMission with null active planet (BUG-1619, #%u)",
                       n);
            return;
        }
    }
    g_mission_home_orig(self, arg1);
}

static void __fastcall empire_expand_star_guard(void* self, void*, void* star, void* arg2)
{
    if (g_space_null_guard_fix && (!star || !readable(star, 0x90))) {
        unsigned n = ++g_empire_expand_guarded;
        if (n <= 8 || (n & 0x3Fu) == 0)
            H->log(M, SK_WARN,
                   "game fixes: skipped EmpireGrowth_ExpandStar with null/unreadable star %p (BUG-1619, #%u)",
                   star, n);
        return;
    }
    g_empire_expand_orig(self, star, arg2);
}

static int c_spacenullguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (g_empire_expand_addr) {
            uint8_t dummy[0x20] = {};
            skg::thiscall<void>(g_empire_expand_addr, (void*)dummy, (void*)nullptr, (void*)nullptr);
        }
        if (g_mission_home_addr && g_space_active_planet_addr) {
            uint8_t dummy[0x20] = {};
            g_mission_probe_null_planet = true;
            skg::thiscall<void>(g_mission_home_addr, (void*)dummy, (void*)nullptr);
            g_mission_probe_null_planet = false;
        }
        H->out_printf(out, "spacenullguard probe: mission_hook=%d expand_hook=%d fix=%d mission_guarded=%u expand_guarded=%u\n",
                      (int)(g_mission_home_orig != nullptr), (int)(g_empire_expand_orig != nullptr),
                      (int)g_space_null_guard_fix, g_mission_home_guarded.load(), g_empire_expand_guarded.load());
        return 0;
    }
    H->out_printf(out, "spacenullguard: mission_hook=%d expand_hook=%d fix=%d mission_guarded=%u expand_guarded=%u\n",
                  (int)(g_mission_home_orig != nullptr), (int)(g_empire_expand_orig != nullptr),
                  (int)g_space_null_guard_fix, g_mission_home_guarded.load(), g_empire_expand_guarded.load());
    return 0;
}

// BUG-1622 (Discord report by M0ng0r / Zadla): Palettes::AdvancedItemViewer preview model creator
// (SporeCoop::ItemViewer_CreateModel, 0x005F5A40, thiscall void*(void* self, uint32_t inst, uint32_t group) ret 8)
// calls IModelWorld::vt[3](inst, group, 0x26 or 0x22) and immediately executes `or dword ptr [esi+4], 0x2000`
// at 0x005F5A6D / 0x005F5AB7 without checking esi != nullptr. When a guest opens the Civilization City Planner
// (CommunityEditor) and a tile carries a raw host design key (BUG-1157, stored locally under 0x7D......) or a
// missing/unbaked creation key, CreateModel returns nullptr and crashes writing 0x00000004.
// The caller (0x005F5E5D -> 0x005F5E62) already handles a nullptr return via intrusive_ptr assign.
static bool g_item_viewer_null_fix = true;
COOP_FIX("game.item_viewer_null_model", "BUG-1622", g_item_viewer_null_fix,
         "game: remap host/line keys and guard null IModelWorld::CreateModel in AdvancedItemViewer (0x005F5A40)");
using ItemViewerModelFn = void*(__thiscall*)(void*, uint32_t, uint32_t);
static ItemViewerModelFn g_item_viewer_orig = nullptr;
static uintptr_t g_item_viewer_addr = 0;
static uintptr_t g_iv_mgr_fn = 0, g_iv_world_a_fn = 0, g_iv_add_a_fn = 0, g_iv_flag_a_fn = 0, g_iv_world_b_fn = 0;
static std::atomic<unsigned> g_item_viewer_remapped{0}, g_item_viewer_guarded{0};

static void* __fastcall item_viewer_model_guard(void* self, void*, uint32_t inst, uint32_t group)
{
    if (!g_item_viewer_null_fix || !self || !readable(self, 0x30))
        return g_item_viewer_orig(self, inst, group);
    uint32_t use_inst = creations::local_preview_instance(inst, group);
    if (use_inst && use_inst != inst)
        ++g_item_viewer_remapped;
    else
        use_inst = inst;

    void* sub_a = *(void**)((uint8_t*)self + 4);
    if (sub_a) {
        void* mgr = g_iv_mgr_fn ? skg::cdecl_call<void*>(g_iv_mgr_fn) : nullptr;
        void* world = (mgr && g_iv_world_a_fn && readable(mgr, 4)) ? skg::thiscall<void*>(g_iv_world_a_fn, mgr) : nullptr;
        void* model = (world && readable(world, 4)) ? skg::vcall<void*>(world, 3, use_inst, group, 0x26u) : nullptr;
        if (!model && use_inst != inst && world && readable(world, 4))
            model = skg::vcall<void*>(world, 3, inst, group, 0x26u);
        if (!model || !readable(model, 8)) {
            unsigned n = ++g_item_viewer_guarded;
            if (n <= 8 || (n & 0x3Fu) == 0)
                H->log(M, SK_WARN,
                       "game fixes: guarded null CreateModel in ItemViewer (inst=%08X use=%08X group=%08X branch=A mode=%08X, BUG-1622, #%u)",
                       inst, use_inst, group, game::mode_id(), n);
            return nullptr;
        }
        *(uint32_t*)((uint8_t*)model + 4) |= 0x2000u;
        skg::thiscall<void>(g_iv_add_a_fn, sub_a, model);
        skg::thiscall<void>(g_iv_flag_a_fn, sub_a, (uint32_t)*(uint8_t*)self);
        return model;
    }

    void* sub_b = *(void**)((uint8_t*)self + 0x2C);
    if (!sub_b)
        return nullptr;
    void* world = (g_iv_world_b_fn && readable(sub_b, 4)) ? skg::thiscall<void*>(g_iv_world_b_fn, sub_b) : nullptr;
    void* probe = (world && readable(world, 4)) ? skg::vcall<void*>(world, 3, use_inst, group, 0x22u) : nullptr;
    uint32_t chosen = use_inst;
    if (!probe && use_inst != inst && world && readable(world, 4)) {
        probe = skg::vcall<void*>(world, 3, inst, group, 0x22u);
        chosen = inst;
    }
    if (!probe || !readable(probe, 8)) {
        unsigned n = ++g_item_viewer_guarded;
        if (n <= 8 || (n & 0x3Fu) == 0)
            H->log(M, SK_WARN,
                   "game fixes: guarded null CreateModel in ItemViewer (inst=%08X use=%08X group=%08X branch=B mode=%08X, BUG-1622, #%u)",
                   inst, use_inst, group, game::mode_id(), n);
        return nullptr;
    }
    // Release the probe model using the exact IModelWorld destructor call at 0x005F5B09..0x005F5B20
    uint32_t fl = (*(uint32_t*)((uint8_t*)probe + 4) >> 31) & 1u;
    void* mw = *(void**)probe;
    if (mw && readable(mw, 4))
        skg::vcall<void>(mw, 0x170 / 4, probe, fl);
    return g_item_viewer_orig(self, chosen, group);
}

static int c_itemviewerguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        if (!g_item_viewer_addr) {
            H->out_printf(out, "itemviewerguard: SporeCoop::ItemViewer_CreateModel missing\n");
            return 1;
        }
        alignas(16) uint8_t fake_viewer[0x34] = {};
        *(uintptr_t*)(fake_viewer + 4) = 0x12345678u; // non-null sub_a; never touched when CreateModel returns null
        void* r = skg::thiscall<void*>(g_item_viewer_addr, (void*)fake_viewer, 0xDEADBEEFu, 0x40636200u);
        H->out_printf(out, "itemviewerguard probe: ret=%p hooked=%d fix=%d remapped=%u guarded=%u\n", r,
                      (int)(g_item_viewer_orig != nullptr), (int)g_item_viewer_null_fix,
                      g_item_viewer_remapped.load(), g_item_viewer_guarded.load());
        return 0;
    }
    H->out_printf(out, "itemviewerguard: hooked=%d fix=%d remapped=%u guarded=%u\n",
                  (int)(g_item_viewer_orig != nullptr), (int)g_item_viewer_null_fix,
                  g_item_viewer_remapped.load(), g_item_viewer_guarded.load());
    return 0;
}

// BUG-1819: SpatialEventPool (0x00BC8100, lazy singleton [0x0168AB6C]) reserves only 0x32 (50) 0x3C-byte
// slots in its backing vector [pool+0..8], while AddEvent (0x00BC861A) inserts raw pointers into that vector
// into the spatial tree [pool+0x1C]. Exceeding 50 concurrent 0xB9D14C31 events (Tribe Rivals with 39+ members)
// reallocates and frees the backing vector without updating spatial-tree pointers, causing a deterministic UAF
// read crash at 0x00D8B7A9 (SporeApp.exe+0x98B7A9). Pre-reserving 1024 slots prevents reallocation.
static constexpr uint32_t kMinSpatialEventPoolCap = 1024u;
using SpatialPoolReserveFn = void(__thiscall*)(void*, uint32_t);
static SpatialPoolReserveFn g_spatial_pool_reserve_orig = nullptr;
static uintptr_t g_spatial_pool_ptr_addr = 0;
static bool g_spatial_pool_fix = true;
COOP_FIX("game.spatial_event_pool_reserve", "BUG-1819", g_spatial_pool_fix,
         "gamefixes: pre-reserve 1024 slots in SpatialEventPool to prevent backing-vector reallocation UAF at 0x00D8B7A9");
static std::atomic<unsigned> g_spatial_pool_bumped{0};

static void __fastcall spatial_pool_reserve_guard(void* pool, void*, uint32_t count)
{
    if (g_spatial_pool_fix && count > 0 && count < kMinSpatialEventPoolCap) {
        count = kMinSpatialEventPoolCap;
        unsigned n = ++g_spatial_pool_bumped;
        if (n <= 4)
            H->log(M, SK_INFO, "game fixes: SpatialEventPool::Reserve bumped to %u slots (pool=%p, BUG-1819)",
                   (unsigned)count, pool);
    }
    g_spatial_pool_reserve_orig(pool, count);
}

static bool ensure_spatial_event_pool_reserved()
{
    if (!g_spatial_pool_fix || !g_spatial_pool_reserve_orig || !g_spatial_pool_ptr_addr)
        return false;
    if (!readable((const void*)g_spatial_pool_ptr_addr, 4))
        return false;
    void* holder = *(void**)g_spatial_pool_ptr_addr;
    if (!holder || !readable(holder, 4))
        return false;
    void* pool = *(void**)holder;
    if (!pool || !readable(pool, 0x1C))
        return false;
    uint8_t* beg = *(uint8_t**)((uint8_t*)pool + 0x00);
    uint8_t* end = *(uint8_t**)((uint8_t*)pool + 0x04);
    uint8_t* cap_p = *(uint8_t**)((uint8_t*)pool + 0x08);
    if (beg != end)
        return false; // live entries exist in spatial tree; never reallocate while non-empty
    uint32_t cap = (cap_p >= beg) ? (uint32_t)((cap_p - beg) / 0x3Cu) : 0u;
    if (cap >= kMinSpatialEventPoolCap)
        return false;
    g_spatial_pool_reserve_orig(pool, kMinSpatialEventPoolCap);
    ++g_spatial_pool_bumped;
    H->log(M, SK_INFO, "game fixes: reserved %u slots on empty existing SpatialEventPool (old_cap=%u, pool=%p, BUG-1819)",
           (unsigned)kMinSpatialEventPoolCap, (unsigned)cap, pool);
    return true;
}

static int c_spatialpool(void*, int argc, const char* const* argv, SkOut* out)
{
    void* holder = (g_spatial_pool_ptr_addr && readable((const void*)g_spatial_pool_ptr_addr, 4))
                       ? *(void**)g_spatial_pool_ptr_addr
                       : nullptr;
    void* pool = (holder && readable(holder, 4)) ? *(void**)holder : nullptr;
    uint32_t sz = 0, cap = 0;
    if (pool && readable(pool, 0x0C)) {
        uint8_t* beg = *(uint8_t**)((uint8_t*)pool + 0x00);
        uint8_t* end = *(uint8_t**)((uint8_t*)pool + 0x04);
        uint8_t* cap_p = *(uint8_t**)((uint8_t*)pool + 0x08);
        if (end >= beg)
            sz = (uint32_t)((end - beg) / 0x3Cu);
        if (cap_p >= beg)
            cap = (uint32_t)((cap_p - beg) / 0x3Cu);
    }
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        bool bumped_now = ensure_spatial_event_pool_reserved();
        if (pool && readable(pool, 0x0C)) {
            uint8_t* beg = *(uint8_t**)((uint8_t*)pool + 0x00);
            uint8_t* end = *(uint8_t**)((uint8_t*)pool + 0x04);
            uint8_t* cap_p = *(uint8_t**)((uint8_t*)pool + 0x08);
            sz = (end >= beg) ? (uint32_t)((end - beg) / 0x3Cu) : 0u;
            cap = (cap_p >= beg) ? (uint32_t)((cap_p - beg) / 0x3Cu) : 0u;
        }
        H->out_printf(out, "spatialpool probe: hooked=%d fix=%d pool=%p size=%u cap=%u bumped=%u bumped_now=%d\n",
                      (int)(g_spatial_pool_reserve_orig != nullptr), (int)g_spatial_pool_fix, pool, (unsigned)sz,
                      (unsigned)cap, g_spatial_pool_bumped.load(), (int)bumped_now);
        return 0;
    }
    H->out_printf(out, "spatialpool: hooked=%d fix=%d pool=%p size=%u cap=%u bumped=%u\n",
                  (int)(g_spatial_pool_reserve_orig != nullptr), (int)g_spatial_pool_fix, pool, (unsigned)sz,
                  (unsigned)cap, g_spatial_pool_bumped.load());
    return 0;
}

// BUG-1820: GalaxyGameEntry planet eco loading (0x00B2BDCA..0x00B2BE63) iterates planet->mPlantSpecies (+0xBC),
// calls PlantCargo_Template (0x00B90560), and immediately calls PlantCargo_SizeClass (0x00B8F9B0) and reads
// [tpl+0x7C..+0x88] without checking for null. When a joined host save references a flora key missing from the
// guest's local DBPF, PlantCargo_Template returns nullptr and crashes at 0x00B8F9B0 reading [0xA0].
// Substitute a valid base-game flora template for non-probe callers and guard null PlantCargo_SizeClass.
static constexpr uint32_t kBuiltinFallbackFlora[] = {
    0xD1B4BB56u, 0x8C9D0727u, 0xD78EBF78u, 0x8875AEC7u, 0xAB5B03F9u, 0x213B3D94u,
    0x995AE743u, 0x9E557DD8u, 0x202082C8u, 0x829AB8F3u, 0xF68A9A20u, 0x560AD6FDu,
    0x380AA723u, 0x122B9E41u, 0x77BE0B54u, 0xFD947988u, 0xFD05797Bu, 0xF8C6768Au,
};
static constexpr uint32_t kFallbackFloraType = 0x438F6347u;
static constexpr uint32_t kFallbackFloraGroup = 0x40666200u;
static constexpr uint32_t kDefaultPlantSizeClass = 0x6D60A1CCu;

using PlantTemplateFn = void*(__thiscall*)(void*, const uint32_t*);
using PlantSizeClassFn = uint32_t(__thiscall*)(void*);
static PlantTemplateFn g_plant_template_orig = nullptr;
static PlantSizeClassFn g_plant_sizeclass_orig = nullptr;
static uintptr_t g_plant_mgr_addr = 0;
static uintptr_t g_plant_template_addr = 0;
static uintptr_t g_plant_sizeclass_addr = 0;
static bool g_missing_plant_fix = true;
COOP_FIX("game.missing_plant_guard", "BUG-1820", g_missing_plant_fix,
         "gamefixes: substitute base-game flora template when PlantCargo_Template returns null on missing flora (crash at 0x00B8F9B0)");
static std::atomic<unsigned> g_missing_plant_substituted{0};
static std::atomic<unsigned> g_plant_sizeclass_null_guarded{0};
static std::atomic<uint32_t> g_known_good_flora_inst{0};
static int g_plant_probe_depth = 0;
CALL_GUARD_DEPTH("gamefixes.plant_probe_depth", g_plant_probe_depth);
static thread_local int g_plant_probe_depth_offmain = 0;

PlantProbeGuard::PlantProbeGuard()
{
    if (game::on_main())
        ++g_plant_probe_depth;
    else
        ++g_plant_probe_depth_offmain;
}
PlantProbeGuard::~PlantProbeGuard()
{
    if (game::on_main()) {
        if (!callguard::unwound(&g_plant_probe_depth) && g_plant_probe_depth > 0)
            --g_plant_probe_depth;
    } else if (g_plant_probe_depth_offmain > 0) {
        --g_plant_probe_depth_offmain;
    }
}

static void* __fastcall plant_template_guard(void* mgr, void*, const uint32_t* key)
{
    void* tpl = g_plant_template_orig(mgr, key);
    const int probe_depth = game::on_main() ? g_plant_probe_depth : g_plant_probe_depth_offmain;
    if (tpl || !g_missing_plant_fix || probe_depth > 0 || !mgr)
        return tpl;
    PlantProbeGuard reentrancy_guard;
    uint32_t cached = g_known_good_flora_inst.load(std::memory_order_relaxed);
    if (cached) {
        uint32_t fb[3] = {cached, kFallbackFloraType, kFallbackFloraGroup};
        if (void* r = g_plant_template_orig(mgr, fb)) {
            unsigned n = ++g_missing_plant_substituted;
            if (n <= 8 || (n & 0x3Fu) == 0) {
                uint32_t k0 = (key && readable(key, 12)) ? key[0] : 0u;
                uint32_t k1 = (key && readable(key, 12)) ? key[1] : 0u;
                uint32_t k2 = (key && readable(key, 12)) ? key[2] : 0u;
                H->log(M, SK_WARN,
                       "game fixes: PlantCargo_Template missing flora %08X:%08X:%08X -> fallback %08X (BUG-1820, #%u)",
                       k0, k1, k2, cached, n);
            }
            return r;
        }
    }
    for (uint32_t inst : kBuiltinFallbackFlora) {
        uint32_t fb[3] = {inst, kFallbackFloraType, kFallbackFloraGroup};
        if (void* r = g_plant_template_orig(mgr, fb)) {
            g_known_good_flora_inst.store(inst, std::memory_order_relaxed);
            unsigned n = ++g_missing_plant_substituted;
            if (n <= 8 || (n & 0x3Fu) == 0) {
                uint32_t k0 = (key && readable(key, 12)) ? key[0] : 0u;
                uint32_t k1 = (key && readable(key, 12)) ? key[1] : 0u;
                uint32_t k2 = (key && readable(key, 12)) ? key[2] : 0u;
                H->log(M, SK_WARN,
                       "game fixes: PlantCargo_Template missing flora %08X:%08X:%08X -> fallback %08X (BUG-1820, #%u)",
                       k0, k1, k2, inst, n);
            }
            return r;
        }
    }
    return nullptr;
}

static uint32_t __fastcall plant_sizeclass_guard(void* tpl, void*)
{
    if ((!tpl || !readable(tpl, 0xA4)) && g_missing_plant_fix) {
        unsigned n = ++g_plant_sizeclass_null_guarded;
        if (n <= 8 || (n & 0x3Fu) == 0)
            H->log(M, SK_WARN, "game fixes: guarded null PlantCargo_SizeClass(%p) -> %08X (BUG-1820, #%u)", tpl,
                   kDefaultPlantSizeClass, n);
        return kDefaultPlantSizeClass;
    }
    return g_plant_sizeclass_orig(tpl);
}

static int c_plantguard(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 1 && !strcmp(argv[1], "probe")) {
        void* mgr = g_plant_mgr_addr ? skg::cdecl_call<void*>(g_plant_mgr_addr) : nullptr;
        uint32_t bad[3] = {0xDEADBEEFu, kFallbackFloraType, kFallbackFloraGroup};
        void* sub_tpl = (mgr && g_plant_template_addr) ? skg::thiscall<void*>(g_plant_template_addr, mgr, bad) : nullptr;
        void* probe_tpl = nullptr;
        if (mgr && g_plant_template_addr) {
            PlantProbeGuard pg;
            probe_tpl = skg::thiscall<void*>(g_plant_template_addr, mgr, bad);
        }
        uint32_t sub_cls = (sub_tpl && g_plant_sizeclass_addr) ? skg::thiscall<uint32_t>(g_plant_sizeclass_addr, sub_tpl) : 0u;
        uint32_t null_cls = g_plant_sizeclass_addr ? skg::thiscall<uint32_t>(g_plant_sizeclass_addr, (void*)nullptr) : 0u;
        H->out_printf(out,
                      "plantguard probe: hooked=%d/%d fix=%d mgr=%p sub_tpl=%p sub_cls=%08X probe_tpl=%p null_cls=%08X substituted=%u sizeclass_guarded=%u\n",
                      (int)(g_plant_template_orig != nullptr), (int)(g_plant_sizeclass_orig != nullptr),
                      (int)g_missing_plant_fix, mgr, sub_tpl, sub_cls, probe_tpl, null_cls,
                      g_missing_plant_substituted.load(), g_plant_sizeclass_null_guarded.load());
        return 0;
    }
    H->out_printf(out, "plantguard: hooked=%d/%d fix=%d substituted=%u sizeclass_guarded=%u\n",
                  (int)(g_plant_template_orig != nullptr), (int)(g_plant_sizeclass_orig != nullptr),
                  (int)g_missing_plant_fix, g_missing_plant_substituted.load(), g_plant_sizeclass_null_guarded.load());
    return 0;
}

// BUG-1821: Extend the skg::ReadRegionScope VirtualQuery cache across the entire App::cAppSystem::Update
// simulation frame so hot Creature/Tribe hooks (h_SpecRelGet, h_BTTick, h_NPCTickAI, h_Update) share the
// committed-region cache instead of issuing 300-600 raw Windows VirtualQuery syscalls per frame (~30-45 ms/frame).
using AppUpdateFn = void(__thiscall*)(void*, uint32_t);
static AppUpdateFn g_app_update_orig = nullptr;
static bool g_sim_readable_cache_fix = true;
COOP_FIX("core.sim_readable_cache", "BUG-1821", g_sim_readable_cache_fix,
         "core: hold skg::ReadRegionScope across App::cAppSystem::Update so Creature/Tribe simulation hooks share the VirtualQuery cache");
// Present() -> on_frame() -> callguard::reset() and on_overlay() run nested inside App::cAppSystem::Update,
// so g_in_sim_update cannot use CALL_GUARD (callguard::reset would falsely clear it every normal frame).
// Instead track the x86 stack frame address (same pattern as sporekit/d3d9hook.cpp BUG-0667): if a Win32 SEH
// unwind skipped ~InSimGuard() and ~ReadRegionScope(), a later call at sp >= g_sim_update_sp detects the
// unwound frame and resets both g_in_sim_update and skg::active_readable_cache() immediately.
static thread_local bool g_in_sim_update = false;
static thread_local uintptr_t g_sim_update_sp = 0;
static std::atomic<unsigned> g_sim_update_seh_recoveries{0};

static void sim_update_recover_if_unwound(uintptr_t sp)
{
    if (g_in_sim_update && g_sim_update_sp != 0 && sp >= g_sim_update_sp) {
        g_in_sim_update = false;
        g_sim_update_sp = 0;
        skg::reset_readable_cache_root();
        unsigned n = ++g_sim_update_seh_recoveries;
        if (H && M && n <= 8)
            H->log(M, SK_WARN,
                   "game fixes: recovered unwound app_update_guard readable cache after SEH (sp=%08X, #%u)",
                   (unsigned)sp, n);
    }
}

bool sim_readable_cache_active()
{
    volatile uintptr_t anchor = 0;
    sim_update_recover_if_unwound((uintptr_t)&anchor);
    return g_in_sim_update && skg::active_readable_cache() != nullptr;
}

// Invalidate frame-wide ReadRegionScopes on any mid-frame VirtualFree (e.g. LightMemPool::Trim / Pool::FreeBlock)
// so positive MEM_COMMIT cache hits never outlive decommitted or released virtual pages.
using VirtualFreeFn = BOOL(WINAPI*)(LPVOID, SIZE_T, DWORD);
static VirtualFreeFn g_virtual_free_orig = nullptr;
static std::atomic<unsigned> g_virtual_free_invalidations{0};

static BOOL WINAPI virtual_free_guard(LPVOID addr, SIZE_T size, DWORD free_type)
{
    BOOL ok = g_virtual_free_orig(addr, size, free_type);
    if (ok && (free_type & (MEM_DECOMMIT | MEM_RELEASE)) != 0) {
        skg::bump_readable_cache_generation();
        g_virtual_free_invalidations.fetch_add(1u, std::memory_order_relaxed);
    }
    return ok;
}

static void __fastcall app_update_guard(void* self, void*, uint32_t dt_ms)
{
    volatile uintptr_t anchor = 0;
    const uintptr_t sp = (uintptr_t)&anchor;
    sim_update_recover_if_unwound(sp);
    if (!g_sim_readable_cache_fix || !readable_cache_enabled()) {
        g_app_update_orig(self, dt_ms);
        return;
    }
    const bool outermost = !g_in_sim_update;
    if (outermost)
        skg::reset_readable_cache_root();
    skg::ReadRegionScope sim_scope(true);
    struct InSimGuard {
        bool prev_in;
        uintptr_t prev_sp;
        InSimGuard(bool is_outer, uintptr_t cur_sp) : prev_in(g_in_sim_update), prev_sp(g_sim_update_sp)
        {
            g_in_sim_update = true;
            if (is_outer)
                g_sim_update_sp = cur_sp;
        }
        ~InSimGuard()
        {
            g_in_sim_update = prev_in;
            g_sim_update_sp = prev_sp;
        }
    } in_sim(outermost, sp);
    g_app_update_orig(self, dt_ms);
}

// BUG-1876: in the galaxy menu Sporepedia can draw a species card with in-game "discovery" data
// (vtable 0x147CA48, GetConsequenceTraits 0xDD1000) that passes cGameNounManager's player (+0x74)
// to cPlayer::GetConsequenceTrait (0x00C75880). Outside an active game that player pointer is null,
// causing an AV reading 0 + 0x10FC. Return 0 ("none") when player is null.
using ConsequenceTraitFn = uint32_t(SK_THISCALL*)(void*, uint32_t);
static ConsequenceTraitFn g_consequence_trait_orig = nullptr;
static bool g_trait_without_player_fix = true;
COOP_FIX("game.trait_without_player", "BUG-1876", g_trait_without_player_fix,
         "gamefixes: return 0 from cPlayer::GetConsequenceTrait when player is null (Galaxy Menu Sporepedia card crash)");
static std::atomic<unsigned> g_trait_without_player_guarded{0};

static uint32_t SK_THISCALL consequence_trait_guard(void* player, uint32_t stage)
{
    if (!player && g_trait_without_player_fix) {
        unsigned n = ++g_trait_without_player_guarded;
        if (n <= 5)
            H->log(M, SK_WARN,
                   "game fixes: cPlayer::GetConsequenceTrait called with null player (stage %08X): returning 0 (BUG-1876, #%u)",
                   stage, n);
        return 0;
    }
    return g_consequence_trait_orig(player, stage);
}

void frame()
{
    fxcut_frame();
    cine_load_frame();
    if (g_areas_checked || !g_get_db)
        return;
    g_areas_checked = true; // the init ran before our hook (hot reload, a late load): check once now
    H->run_outside_frame([](void*) {
        log_areas("at the first frame");
        ensure_save_areas();
    }, nullptr);
}

static void __fastcall settings_build_guard(void* self, void*, void* a, void* b, void* c)
{
    ensure_save_areas();
    g_settings_orig(self, a, b, c);
}

struct HookSpec {
    uintptr_t target;
    void* detour;
    void** orig;
};

static bool install_hook_group(const HookSpec* specs, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (!specs[i].target)
            return false;
    size_t installed = 0;
    for (; installed < n; installed++) {
        if (H->hook_create(M, (void*)specs[installed].target, specs[installed].detour, specs[installed].orig) != 0)
            break;
    }
    if (installed == n)
        return true;
    // BUG-1800 (CORE-03): remove every hook that succeeded before nulling its trampoline pointer
    for (size_t i = installed; i-- > 0;) {
        if (H->hook_remove)
            H->hook_remove(M, (void*)specs[i].target);
        *specs[i].orig = nullptr;
    }
    for (size_t i = installed; i < n; i++)
        *specs[i].orig = nullptr;
    return false;
}

void init(const SkHost* host, SkMod* mod)
{
    H = host;
    M = mod;
    uintptr_t vt = H->sym("Terrain::cTerrainSphereTextureJob::vftable");
    uintptr_t fn = H->sym("Terrain::cTerrainSphereTextureJob::DrawLayer");
    uintptr_t* slot = vt ? (uintptr_t*)(vt + 3 * 4) : nullptr;
    bool ok = slot && fn && !IsBadReadPtr(slot, 4) && *slot == fn && patch_slot(slot, (uintptr_t)&draw_layer_guard);
    if (ok) {
        g_draw_slot = slot;
        g_draw_orig = (DrawLayerFn)fn;
    }
    H->log(M, SK_INFO, "game fixes: planet texture job guard %s", ok ? "on" : "off (unknown code)");
    uintptr_t la = H->sym("SporeCoop::SimCamera_LookAt"), cu = H->sym("SporeCoop::SimCamera_Update");
    const HookSpec cam_hooks[] = {
        {la, (void*)&lookat_guard, (void**)&g_lookat_orig},
        {cu, (void*)&camupd_guard, (void**)&g_camupd_orig},
    };
    bool cam = install_hook_group(cam_hooks, 2);
    H->log(M, SK_INFO, "game fixes: tribe camera guard %s", cam ? "on" : "off");
    uintptr_t pc = H->sym("SporeCoop::cSimPlanetHighLOD_EndRespawnCaption");
    bool planet = pc && H->hook_create(M, (void*)pc, (void*)&planet_clear_guard, (void**)&g_planet_clear_orig) == 0;
    H->log(M, SK_INFO, "game fixes: respawn caption guard %s", planet ? "on" : "off");
    uintptr_t na = H->sym("SporeCoop::AppSystem_NextAdapter"), tf = H->sym("SporeCoop::AppSystem_ToggleFullscreen");
    g_toggle_fullscreen = (AppFlagFn)tf;
    bool keys = na && tf && H->hook_create(M, (void*)na, (void*)&next_adapter_guard, (void**)&g_next_adapter_orig) == 0;
    H->log(M, SK_INFO, "game fixes: Alt+Shift+Enter guard %s", keys ? "on" : "off");
    if (HMODULE exe = GetModuleHandleW(nullptr)) {
        auto* dos = (IMAGE_DOS_HEADER*)exe;
        auto* nt = (IMAGE_NT_HEADERS*)((uint8_t*)exe + dos->e_lfanew);
        g_code_lo = (uintptr_t)exe;
        g_code_hi = g_code_lo + nt->OptionalHeader.SizeOfImage;
        // BUG-1800 (CORE-04): cache the executable .text section bounds separately from full PE image
        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
            if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) {
                g_text_lo = (uintptr_t)exe + sec->VirtualAddress;
                g_text_hi = g_text_lo + sec->Misc.VirtualSize;
                break;
            }
        }
    }
    uintptr_t uh = H->sym("UTFWin::cWindowManager::UpdateHover");
    bool hover = uh && g_code_hi && H->hook_create(M, (void*)uh, (void*)&hover_guard, (void**)&g_hover_orig) == 0;
    H->log(M, SK_INFO, "game fixes: dead modal window guard %s", hover ? "on" : "off");
    uintptr_t pm = H->sym("UTFWin::cWindowManager::PopModal");
    bool pop = pm && g_code_hi && H->hook_create(M, (void*)pm, (void*)&popmodal_guard, (void**)&g_popmodal_orig) == 0;
    H->log(M, SK_INFO, "game fixes: dead listed modal window guard %s (BUG-0956)", pop ? "on" : "off");
    uintptr_t os = H->sym("SporeCoop::Citizen_OffStageCheck");
    g_idle_walk = (IdleWalkFn)H->sym("SporeCoop::Citizen_IdleWalk");
    bool walk = os && g_idle_walk && H->hook_create(M, (void*)os, (void*)&offstage_guard, (void**)&g_offstage_orig) == 0;
    if (!walk)
        g_offstage_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: cleaned-up citizen walk guard %s", walk ? "on" : "off");
    uintptr_t pu = H->sym("SporeCoop::PhysicsManager_Update");
    g_phys_world = H->sym("SporeCoop::PhysicsWorld_ptr");
    bool phys = pu && g_phys_world && H->hook_create(M, (void*)pu, (void*)&phys_update_guard, (void**)&g_phys_orig) == 0;
    if (!phys)
        g_phys_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: physics body owner guard %s", phys ? "on" : "off");
    uintptr_t at_ = H->sym("SporeCoop::BT_AttackTick");
    bool attack = at_ && H->hook_create(M, (void*)at_, (void*)&attack_tick_guard, (void**)&g_attack_orig) == 0;
    if (!attack)
        g_attack_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: attack without a target guard %s", attack ? "on" : "off");
    uintptr_t rf = H->sym("RenderWare::Raster::Fill");
    bool fill = rf && H->hook_create(M, (void*)rf, (void*)&fill_guard, (void**)&g_fill_orig) == 0;
    if (!fill)
        g_fill_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: null raster fill guard %s", fill ? "on" : "off");
    uintptr_t di = H->sym("Simulator::cGameNounManager::DestroyInstance");
    bool dest = di && H->hook_create(M, (void*)di, (void*)&destroy_guard, (void**)&g_destroy_orig) == 0;
    if (!dest)
        g_destroy_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: stale stimulus sender guard %s", dest ? "on" : "off");
    if (uintptr_t sr = H->sym("SporeCoop::GalaxyMenu_SimReset")) // BUG-1427
        if (H->hook_create(M, (void*)sr, (void*)&sim_reset_guard, (void**)&g_sim_reset_orig) != 0)
            g_sim_reset_orig = nullptr;
    uintptr_t ts = H->sym("SporeCoop::TribeAttack_TakeSpot");
    bool spot = ts && H->hook_create(M, (void*)ts, (void*)&take_spot_guard, (void**)&g_spot_orig) == 0;
    if (!spot)
        g_spot_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: creature attack spot guard %s", spot ? "on" : "off");
    uintptr_t sb = H->sym("SporeCoop::GameSettings_Build");
    g_get_db = (GetDatabaseFn)H->sym("Resource::GetDatabaseByID");
    g_create_area = (CreateSaveAreaFn)H->sym("Resource::Paths::CreateSaveAreaDirectoryDatabase");
    g_register_area = (RegisterSaveAreaFn)H->sym("Resource::Paths::RegisterSaveArea");
    bool areas = sb && g_get_db && g_create_area && g_register_area &&
                 H->hook_create(M, (void*)sb, (void*)&settings_build_guard, (void**)&g_settings_orig) == 0;
    if (!areas)
        g_settings_orig = nullptr;
    uintptr_t ai = H->sym("SporeCoop::SaveAreas_Init");
    if (!(ai && g_get_db && g_create_area && g_register_area &&
          H->hook_create(M, (void*)ai, (void*)&areas_init_guard, (void**)&g_areas_init_orig) == 0))
        g_areas_init_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: missing save area guard %s (startup hook %s)", areas ? "on" : "off",
           g_areas_init_orig ? "on" : "off");
    uintptr_t um = H->sym("SporeCoop::UfoGfx_SetModel"), uv = H->sym("SporeCoop::UfoGfx_SetVisible");
    const HookSpec ufo_hooks[] = {
        {um, (void*)&ufo_set_model_guard, (void**)&g_ufo_model_orig},
        {uv, (void*)&ufo_set_visible_guard, (void**)&g_ufo_visible_orig},
    };
    bool ufo = install_hook_group(ufo_hooks, 2);
    H->log(M, SK_INFO, "game fixes: ship model guard %s", ufo ? "on" : "off");
    uintptr_t ugc = H->sym("SporeCoop::UfoGfx_Create"), ugm = H->sym("SporeCoop::UfoGfx_HandleMessage");
    g_ufo_ctor = (UfoGfxCtorFn)H->sym("SporeCoop::UfoGfx_ctor");
    g_game_new = (NewFn)H->sym("GeneralAllocator::new_");
    g_game_mode = (ModeFn)H->sym("Simulator_GetCurrentGameMode");
    const HookSpec ufo_gfx_hooks[] = {
        {ugc, (void*)&ufo_gfx_create_guard, (void**)&g_ufo_create_orig},
        {ugm, (void*)&ufo_gfx_msg_guard, (void**)&g_ufo_msg_orig},
    };
    bool ufo_gfx = g_ufo_ctor && g_game_new && g_game_mode && install_hook_group(ufo_gfx_hooks, 2);
    H->log(M, SK_INFO, "game fixes: ship gfx null model guard %s (BUG-0686)", ufo_gfx ? "on" : "off");
    uintptr_t cs = H->sym("SporeCoop::CreatureDisplay_Show");
    bool portrait = cs && H->hook_create(M, (void*)cs, (void*)&creature_show_guard, (void**)&g_creature_show_orig) == 0;
    if (!portrait)
        g_creature_show_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: creature portrait guard %s (BUG-1111)", portrait ? "on" : "off");
    uintptr_t im = H->sym("SporeCoop::CollectableItems_5970D0");
    bool items = im && H->hook_create(M, (void*)im, (void*)&items_mark_guard, (void**)&g_items_mark_orig) == 0;
    if (!items)
        g_items_mark_orig = nullptr;
    static const char* const kStats[3] = {"SporeCoop::CaptainPanel_Stats1", "SporeCoop::CaptainPanel_Stats2",
                                          "SporeCoop::CaptainPanel_Stats3"};
    static void(__cdecl* const kStatsGuard[3])() = {&stats_guard<0>, &stats_guard<1>, &stats_guard<2>};
    unsigned stats = 0;
    for (int i = 0; i < 3; i++) {
        uintptr_t a = H->sym(kStats[i]);
        if (a && H->hook_create(M, (void*)a, (void*)kStatsGuard[i], (void**)&g_stats_orig[i]) == 0)
            stats++;
        else
            g_stats_orig[i] = nullptr;
    }
    H->log(M, SK_INFO, "game fixes: captain item list guard %s (BUG-0304), captain stats guard %u of 3 (BUG-1278)",
           items ? "on" : "off", stats);
    H->command_add(M, "coop.captain", "coop.captain [open | species <hex> | species restore] - the player empire's captain and the "
                   "world's species (BUG-1111); tests: open the captain screen as the game's Space update does, point the "
                   "player species at another instance and back; plant: the captain gets a captain's property list "
                   "(tests, BUG-1279)", c_captain, nullptr, SK_CMD_OUTSIDE_FRAME);
    uintptr_t fd = H->sym("SporeCoop::SpatialEffects_UpdateByDistance"), fs = H->sym("SporeCoop::SpatialEffects_SetTransform");
    g_fx_vt = H->sym("SporeCoop::VisualEffect_vftable");
    g_fx_start = H->sym("SporeCoop::VisualEffect_Start");
    const HookSpec fx_hooks[] = {
        {fd, (void*)&fx_dist_guard, (void**)&g_fx_dist_orig},
        {fs, (void*)&fx_xf_guard, (void**)&g_fx_xf_orig},
    };
    bool fxok = g_fx_vt && g_fx_start && g_text_hi && in_image(g_fx_vt) &&
                ((const uintptr_t*)g_fx_vt)[2] == g_fx_start && // the vtable is the one this build's Start is in
                install_hook_group(fx_hooks, 2);
    H->log(M, SK_INFO, "game fixes: model attached effect guard %s", fxok ? "on" : "off");
    uintptr_t tf_ = H->sym("SporeCoop::Flora_TakeFruitForDrop");
    g_fruit_vt = H->sym("SporeCoop::cFruit_vftable");
    bool fruit = tf_ && g_fruit_vt && in_image(g_fruit_vt) &&
                 H->hook_create(M, (void*)tf_, (void*)&take_fruit_guard, (void**)&g_take_fruit_orig) == 0;
    if (!fruit)
        g_take_fruit_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: fruit pool guard %s", fruit ? "on" : "off");
    uintptr_t mr = H->sym("SporeCoop::GGE_RebuildPlanets");
    g_gge_ptr = H->sym("SporeCoop::GalaxyGameEntry_ptr");
    bool menu = mr && g_gge_ptr && H->sym("SporeCoop::GGE_PlanetSet_ptr") &&
                H->hook_create(M, (void*)mr, (void*)&menu_rebuild_guard, (void**)&g_menu_rebuild_orig) == 0;
    if (!menu)
        g_menu_rebuild_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: galaxy menu rollover guard %s", menu ? "on" : "off");
    H->command_add(M, "coop.menuhover", "coop.menuhover [arm <i> | off | list] - the galaxy menu's planets and its rollover; tests: the next rebuild puts the mouse on planet i first (BUG-0676); list: each entry's name, has-a-save, shown, save state, tech level (BUG-1434)",
                   c_menuhover, nullptr, SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.staleref", "coop.staleref on | off | [creature] - RE / tests (BUG-0926): pointers into the creature destroyed last (or the one at that address), by where they sit",
                   c_staleref, nullptr, SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.cine", "coop.cine [on | off] - the cinematic manager's enabled flag and the restores after loads; "
                   "tests (BUG-1073): on / off as the game's own stage changes set it", c_cine, nullptr, SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.fxlist", "coop.fxlist [creature] - a creature's attached effects (BUG-0575)", c_fxlist, nullptr,
                   SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.fxcut", "coop.fxcut - tests (BUG-0575): the next model with a running attached effect has it stopped and given a freed part",
                   c_fxcut, nullptr, SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.fruitpool", "coop.fruitpool - the plants' free and loose fruit: references, flags, state (BUG-0584)",
                   c_fruitpool, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t ca = H->sym("SporeCoop::CellFluidPool_Alloc"), cw = H->sym("SporeCoop::CellWorld_Shutdown"),
              cd = H->sym("SporeCoop::cCellGame_dtor"), fc = H->sym("SporeCoop::CellFluid_Contains"),
              fa = H->sym("SporeCoop::CellFluid_Apply"), fs_ = H->sym("SporeCoop::CellFluid_Sample");
    g_cell_fluid_obj = H->sym("SporeCoop::CellFluid_obj");
    g_cell_fluid_bounds = H->sym("SporeCoop::CellFluid_bounds");
    g_cell_fluid_alive.store(game::mode_id() == modes::kCell, std::memory_order_release);
    const HookSpec cell_fluid_hooks[] = {
        {ca, (void*)&cell_fluid_alloc_guard, (void**)&g_cell_fluid_alloc_orig},
        {cw, (void*)&cell_world_shut_guard, (void**)&g_cell_world_shut_orig},
        {cd, (void*)&cell_game_dtor_guard, (void**)&g_cell_dtor_orig},
        {fc, (void*)&cell_fluid_contains_guard, (void**)&g_cell_fluid_contains_orig},
        {fa, (void*)&cell_fluid_apply_guard, (void**)&g_cell_fluid_apply_orig},
        {fs_, (void*)&cell_fluid_sample_guard, (void**)&g_cell_fluid_sample_orig},
    };
    bool cell_fluid = install_hook_group(cell_fluid_hooks, 6);
    H->log(M, SK_INFO, "game fixes: Cell fluid-field lifetime guard %s (BUG-1536)", cell_fluid ? "on" : "off");
    H->command_add(M, "coop.cellfluid", "coop.cellfluid [probe] - Cell fluid-field lifetime guard status / probe (BUG-1536)",
                   c_cellfluid, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t ec = H->sym("SporeCoop::cEmpire_IsContactedByPlayer");
    uintptr_t po = H->sym("SporeCoop::cPlanet_IsPlayerOwned");
    g_planet_empire_fn = (PlanetEmpireFn)H->sym("SporeCoop::cPlanet_GetEmpire");
    g_space_ui_update = H->sym("SporeCoop::SpaceGameUI_Update");
    bool emp_contact = ec && H->hook_create(M, (void*)ec, (void*)&empire_contact_guard, (void**)&g_empire_contact_orig) == 0;
    if (!emp_contact)
        g_empire_contact_orig = nullptr;
    bool planet_ui = po && g_planet_empire_fn && g_space_ui_update &&
                     H->hook_create(M, (void*)po, (void*)&planet_owned_guard, (void**)&g_planet_owned_orig) == 0;
    if (!planet_ui)
        g_planet_owned_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: null empire contact guard %s, SpaceGameUI badge guard %s (BUG-1544)",
           emp_contact ? "on" : "off", planet_ui ? "on" : "off");
    // BUG-1567 & BUG-1752: Space null cStarManager::GetEmpire guards (0x0106CA9F, 0x00FDC5FD, 0x01073433, 0x01073563),
    // SpaceGameUI_ToggleComm null active-planet / empire guard (0x01067C31 / 0x01067C37), and
    // cEmpire::UpdateAndGetColor unset-mHomeStarID / null-GetSpeciesProfile guard (0x00BB0F22 / 0x00C32EC0 / 0x00C3308F).
    memset(g_null_empire_sentinel, 0, sizeof g_null_empire_sentinel);
    g_null_empire_sentinel[0x84 / 4] = 0xFFFFFFFEu;
    g_sm_get_fn = (SmGetFn)H->sym("Simulator::cStarManager::Get");
    g_sm_get_star_fn = (SmGetStarFn)H->sym("Simulator::cStarManager::GetStarRecord");
    g_star_species_fn = (StarSpeciesProfileFn)H->sym("cStarRecord_GetSpeciesProfile");
    g_space_active_planet_addr = H->sym("SporeCoop::Space_GetActivePlanet");
    uintptr_t sm_get_emp = H->sym("Simulator::cStarManager::GetEmpire");
    uintptr_t on_gal_enter = H->sym("SporeCoop::cAppModeSpace_OnGalaxyEntered");
    uintptr_t space_ui_msg = H->sym("SporeCoop::SpaceGameUI_HandleUIMessage");
    if (sm_get_emp && g_space_ui_update) {
        uintptr_t cur_fn = follow_rel32_call(g_space_ui_update + 0xA9); // 0x01074479 -> 0x0106C960
        if (cur_fn && verify_rel32_call(cur_fn + 0x137, sm_get_emp) &&
            readable((const void*)(cur_fn + 0x13F), 6) &&
            memcmp((const void*)(cur_fn + 0x13F), "\x8B\x80\x84\x00\x00\x00", 6) == 0)
            g_galaxy_cursor_ra = cur_fn + 0x13C; // 0x0106CA9C
    }
    if (sm_get_emp && on_gal_enter) {
        uintptr_t call_site = on_gal_enter + 0x1A13; // 0x00FDC5F3
        if (verify_rel32_call(call_site, sm_get_emp) &&
            readable((const void*)(call_site + 0xA), 6) &&
            memcmp((const void*)(call_site + 0xA), "\x8B\x8F\x84\x00\x00\x00", 6) == 0)
            g_galaxy_click_ra = call_site + 5; // 0x00FDC5F8
    }
    if (sm_get_emp && space_ui_msg) {
        uintptr_t loop1_call = space_ui_msg + 0x6BE; // 0x0107342E
        if (verify_rel32_call(loop1_call, sm_get_emp) &&
            readable((const void*)(loop1_call + 5), 6) &&
            memcmp((const void*)(loop1_call + 5), "\x8B\xB0\x84\x00\x00\x00", 6) == 0)
            g_space_ui_loop1_ra = loop1_call + 5; // 0x01073433
        uintptr_t loop2_call = space_ui_msg + 0x7EE; // 0x0107355E
        if (verify_rel32_call(loop2_call, sm_get_emp) &&
            readable((const void*)(loop2_call + 5), 8) &&
            memcmp((const void*)(loop2_call + 5), "\x8B\xF0\x8B\xBE\x84\x00\x00\x00", 8) == 0)
            g_space_ui_loop2_ra = loop2_call + 5; // 0x01073563
    }
    bool gal_null_emp = sm_get_emp &&
                        (g_galaxy_cursor_ra || g_galaxy_click_ra || g_space_ui_loop1_ra || g_space_ui_loop2_ra) &&
                        H->hook_create(M, (void*)sm_get_emp, (void*)&sm_get_empire_guard,
                                       (void**)&g_sm_get_empire_orig) == 0;
    if (!gal_null_emp)
        g_sm_get_empire_orig = nullptr;
    uintptr_t toggle_comm = H->sym("SporeCoop::SpaceGameUI_ToggleComm");
    g_space_ui_toggle_comm_addr = toggle_comm;
    bool toggle_comm_sig = toggle_comm && g_space_active_planet_addr && g_planet_empire_fn &&
                           verify_rel32_call(toggle_comm + 0xAD, g_space_active_planet_addr) &&
                           verify_rel32_call(toggle_comm + 0xBC, (uintptr_t)g_planet_empire_fn) &&
                           readable((const void*)(toggle_comm + 0xC1), 12) &&
                           memcmp((const void*)(toggle_comm + 0xC1),
                                  "\x8B\x8E\x3C\x01\x00\x00\x8B\xB0\x84\x00\x00\x00", 12) == 0;
    if (toggle_comm_sig) {
        g_comm_mgr_get_fn = follow_rel32_call(toggle_comm + 0x8D);
        g_comm_screen_active_fn = follow_rel32_call(toggle_comm + 0x94);
    }
    bool toggle_comm_ok = toggle_comm_sig &&
                          H->hook_create(M, (void*)toggle_comm, (void*)&space_ui_toggle_comm_guard,
                                         (void**)&g_space_ui_toggle_comm_orig) == 0;
    if (!toggle_comm_ok)
        g_space_ui_toggle_comm_orig = nullptr;
    uintptr_t upd_col = 0;
    if (uintptr_t add_star = H->sym("Simulator::cEmpire::AddStarOwnership")) {
        // Verified call chain: AddStarOwnership+0x11F (0xC3441F) -> ConvertPlanetOwner (0xC73940) -> +0x9E (0xC739DE) -> UpdateAndGetColor (0xC32E30).
        uintptr_t conv_fn = follow_rel32_call(add_star + 0x11F);
        uintptr_t cand = conv_fn ? follow_rel32_call(conv_fn + 0x9E) : 0;
        if (cand && readable((const void*)cand, 0x14) &&
            memcmp((const void*)cand, "\x81\xEC\x84\x00\x00\x00", 6) == 0 &&
            memcmp((const void*)(cand + 0x0A), "\x8B\x45\x10\x8D\x88\x0D\x43\xC2\xFA", 9) == 0)
            upd_col = cand;
    }
    g_update_color_addr = upd_col;
    bool emp_col_home = upd_col && g_sm_get_fn && g_sm_get_star_fn &&
                        H->hook_create(M, (void*)upd_col, (void*)&empire_update_color_guard,
                                       (void**)&g_update_color_orig) == 0;
    if (!emp_col_home)
        g_update_color_orig = nullptr;
    H->log(M, SK_INFO,
           "game fixes: Space null-empire guard %s (cursor_ra=%08X click_ra=%08X loop1_ra=%08X loop2_ra=%08X), "
           "ToggleComm guard %s (ra=%08X), UpdateAndGetColor guard %s (BUG-1567/BUG-1752)",
           gal_null_emp ? "on" : "off", (unsigned)g_galaxy_cursor_ra, (unsigned)g_galaxy_click_ra,
           (unsigned)g_space_ui_loop1_ra, (unsigned)g_space_ui_loop2_ra, toggle_comm_ok ? "on" : "off",
           toggle_comm_sig ? (unsigned)(toggle_comm + 0xC1) : 0u, emp_col_home ? "on" : "off");
    // BUG-1626 (GitHub #228): SpaceGameUI_UpdatePlanetRollover null-empire guard (0x0106BF0B) and
    // LeavePlanet null cEmpire::GetCultureSetCopy / SpawnVisitorUFO guards (0x00AF0CE5 / 0x00C32810).
    uintptr_t ptl = H->sym("SporeCoop::cPlanet_GetTechLevel");
    uintptr_t rollover = H->sym("SporeCoop::SpaceGameUI_UpdatePlanetRollover");
    static const uint8_t kRolloverSig[21] = {0x83, 0xF8, 0x05, 0x75, 0x1A, 0x8B, 0x44, 0x24, 0x1C, 0x3B, 0x44,
                                             0x24, 0x20, 0x74, 0x10, 0x8B, 0x80, 0x84, 0x00, 0x00, 0x00};
    if (ptl && rollover && verify_rel32_call(rollover + 0x4C7, ptl) &&
        readable((const void*)(rollover + 0x4CC), sizeof kRolloverSig) &&
        memcmp((const void*)(rollover + 0x4CC), kRolloverSig, sizeof kRolloverSig) == 0)
        g_planet_rollover_ra = rollover + 0x4CC;
    bool rollover_ok = ptl && g_planet_rollover_ra && g_planet_empire_fn &&
                       H->hook_create(M, (void*)ptl, (void*)&planet_tech_level_guard, (void**)&g_planet_tech_orig) == 0;
    if (!rollover_ok)
        g_planet_tech_orig = nullptr;
    uintptr_t ecc = H->sym("SporeCoop::cEmpire_GetCultureSetCopy");
    bool ecc_ok = ecc &&
                  H->hook_create(M, (void*)ecc, (void*)&empire_culture_copy_guard,
                                 (void**)&g_empire_culture_copy_orig) == 0;
    if (!ecc_ok)
        g_empire_culture_copy_orig = nullptr;
    uintptr_t esv = H->sym("SporeCoop::cEmpire_SpawnVisitorUFO");
    bool esv_ok = esv &&
                  H->hook_create(M, (void*)esv, (void*)&empire_spawn_visitor_guard,
                                 (void**)&g_empire_spawn_visitor_orig) == 0;
    if (!esv_ok)
        g_empire_spawn_visitor_orig = nullptr;
    H->log(M, SK_INFO,
           "game fixes: Space null-empire rollover guard %s (ra=%08X), LeavePlanet culture=%s visitor=%s (BUG-1626)",
           rollover_ok ? "on" : "off", (unsigned)g_planet_rollover_ra, ecc_ok ? "on" : "off", esv_ok ? "on" : "off");
    // BUG-1703: Space orphaned tech-5 planet load null cSpeciesProfile* / GetSpeciesName / Civ_SetSpeciesKey guards.
    g_player_empire_fn = (PlayerEmpireFn)H->sym("Simulator::GetPlayerEmpire");
    g_empire_species_fn = (EmpireSpeciesProfileFn)H->sym("Simulator::cEmpire::GetSpeciesProfile");
    uintptr_t psp = H->sym("SporeCoop::cPlanet_GetSpeciesProfile");
    uintptr_t high_load = H->sym("SporeCoop::cSimPlanetHighLOD_Load");
    uintptr_t civ_from_rec = H->sym("SporeCoop::PlanetCiv_FromRecord");
    if (psp && high_load && verify_rel32_call(high_load + 0x16E, psp))
        g_planet_species_load_ra = high_load + 0x173;
    if (psp && civ_from_rec && verify_rel32_call(civ_from_rec + 0xD6, psp))
        g_planet_species_civ_ra = civ_from_rec + 0xDB;
    bool psp_ok = psp && (g_planet_species_load_ra || g_planet_species_civ_ra) &&
                  H->hook_create(M, (void*)psp, (void*)&planet_species_profile_guard,
                                 (void**)&g_planet_species_orig) == 0;
    if (!psp_ok)
        g_planet_species_orig = nullptr;
    uintptr_t sname = H->sym("Simulator::cSpeciesProfile::GetSpeciesName");
    g_species_name_addr = sname;
    bool sname_ok = sname &&
                    H->hook_create(M, (void*)sname, (void*)&species_name_guard,
                                   (void**)&g_species_name_orig) == 0;
    if (!sname_ok)
        g_species_name_orig = nullptr;
    uintptr_t csk = H->sym("SporeCoop::Civ_SetSpeciesKey");
    g_civ_species_key_addr = csk;
    bool csk_ok = csk &&
                  H->hook_create(M, (void*)csk, (void*)&civ_species_key_guard,
                                 (void**)&g_civ_species_key_orig) == 0;
    if (!csk_ok)
        g_civ_species_key_orig = nullptr;
    H->log(M, SK_INFO,
           "game fixes: Space null-species landing guards planet=%s (load_ra=%08X civ_ra=%08X) name=%s key=%s (BUG-1703)",
           psp_ok ? "on" : "off", (unsigned)g_planet_species_load_ra, (unsigned)g_planet_species_civ_ra,
           sname_ok ? "on" : "off", csk_ok ? "on" : "off");
    H->command_add(M, "coop.speciesguard",
                   "coop.speciesguard [probe] - null cPlanet::GetSpeciesProfile / GetSpeciesName / Civ_SetSpeciesKey guards (BUG-1703)",
                   c_speciesguard, nullptr, SK_CMD_MAIN_THREAD);
    H->command_add(M, "coop.empirecontact",
                   "coop.empirecontact [orphan <planet_hex> | probe <planet_hex> | probe1752 [star_id]] - null empire IsContactedByPlayer / Space UI / ToggleComm / UpdateAndGetColor guards (BUG-1544, BUG-1567, BUG-1752)",
                   c_empirecontact, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t bxf = H->sym("SporeCoop::Creature_GetBoneTransform");
    uintptr_t batt = H->sym("SporeCoop::Creature_AttachToBone");
    g_bone_xf_addr = bxf;
    bool bone_xf = bxf && H->hook_create(M, (void*)bxf, (void*)&bone_xf_guard, (void**)&g_bone_xf_orig) == 0;
    if (!bone_xf)
        g_bone_xf_orig = nullptr;
    bool bone_att = batt && H->hook_create(M, (void*)batt, (void*)&bone_attach_guard, (void**)&g_bone_attach_orig) == 0;
    if (!bone_att)
        g_bone_attach_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: creature bone null guard %s (GetBoneTransform=%d AttachToBone=%d, BUG-1576)",
           (bone_xf && bone_att) ? "on" : "off", (int)bone_xf, (int)bone_att);
    H->command_add(M, "coop.boneguard",
                   "coop.boneguard [probe] - cCreatureBase::GetBoneTransform / AttachToBone null +0xB54/+0x17C guard (BUG-1576)",
                   c_boneguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t cr = H->sym("SporeCoop::cCity_GetBoundingRadius");
    g_city_radius_addr = cr;
    bool city_r = cr && H->hook_create(M, (void*)cr, (void*)&city_radius_guard, (void**)&g_city_radius_orig) == 0;
    if (!city_r)
        g_city_radius_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: cCity::GetBoundingRadius null mpCityWalls guard %s (BUG-1589)",
           city_r ? "on" : "off");
    H->command_add(M, "coop.cityradius",
                   "coop.cityradius [probe] - cCity::GetBoundingRadius null mpCityWalls (+0x324) guard (BUG-1589)",
                   c_cityradius, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t uif = H->sym("UTFWin::UILayout::FindWindowByID");
    g_uilayout_find_addr = uif;
    bool uif_ok = uif && H->hook_create(M, (void*)uif, (void*)&uilayout_find_guard, (void**)&g_uilayout_find_orig) == 0;
    if (!uif_ok)
        g_uilayout_find_orig = nullptr;
    uintptr_t cmv = H->rebase(kEp1CityMusicEditorSetVisibility);
    bool cmv_ok = cmv && H->hook_create(M, (void*)cmv, (void*)&city_music_vis_guard, (void**)&g_city_music_vis_orig) == 0;
    if (!cmv_ok)
        g_city_music_vis_orig = nullptr;
    H->log(M, SK_INFO,
           "game fixes: UTFWin::UILayout::FindWindowByID null layout guard %s, cCityMusicEditor::SetVisibility guard %s (BUG-1602)",
           uif_ok ? "on" : "off", cmv_ok ? "on" : "off");
    H->command_add(M, "coop.uilayoutguard",
                   "coop.uilayoutguard [probe] - UTFWin::UILayout::FindWindowByID null layout guard (BUG-1602)",
                   c_uilayoutguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t bvh = H->sym("SporeCoop::BVH_PackNodes");
    g_bvh_pack_addr = bvh;
    bool bvh_ok = bvh && H->hook_create(M, (void*)bvh, (void*)&bvh_pack_guard, (void**)&g_bvh_pack_orig) == 0;
    if (!bvh_ok)
        g_bvh_pack_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: BVH_PackNodes worker-thread null child guard %s (BUG-1609)",
           bvh_ok ? "on" : "off");
    H->command_add(M, "coop.bvhguard",
                   "coop.bvhguard [probe] - BVH_PackNodes worker-thread degenerate tree guard (BUG-1609)",
                   c_bvhguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t sbb = H->sym("SporeCoop::SpatialObject_SetBoundingBox");
    g_spatial_bbox_addr = sbb;
    bool sbb_ok = sbb && H->hook_create(M, (void*)sbb, (void*)&spatial_bbox_guard, (void**)&g_spatial_bbox_orig) == 0;
    if (!sbb_ok)
        g_spatial_bbox_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: cSpatialObject::SetBoundingBox null mpModel guard %s (BUG-1610)",
           sbb_ok ? "on" : "off");
    H->command_add(M, "coop.bboxguard",
                   "coop.bboxguard [probe] - cSpatialObject::SetBoundingBox null mpModel (+0x9C) guard (BUG-1610)",
                   c_bboxguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t rbl = H->sym("SporeCoop::EditorRigblock_Load");
    g_bake_mgr_get_addr = H->sym("Editors::IBakeManager::Get");
    bool rbl_ok = rbl && g_bake_mgr_get_addr &&
                  H->hook_create(M, (void*)rbl, (void*)&rigblock_load_guard, (void**)&g_rigblock_load_orig) == 0;
    if (!rbl_ok)
        g_rigblock_load_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: EditorRigblock::Load missing-part guard %s (BUG-1616)", rbl_ok ? "on" : "off");
    H->command_add(M, "coop.rigblockguard",
                   "coop.rigblockguard [probe <part_hex> [group_hex]] - EditorRigblock::Load missing-part guard (BUG-1616)",
                   c_rigblockguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t pmk = H->sym("SporeCoop::Planet_MarkPlacementMask");
    g_planet_mask_addr = pmk;
    bool pmk_ok = pmk && H->hook_create(M, (void*)pmk, (void*)&planet_mask_guard, (void**)&g_planet_mask_orig) == 0;
    if (!pmk_ok)
        g_planet_mask_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: Planet_MarkPlacementMask zero/NaN guard %s (BUG-1617)", pmk_ok ? "on" : "off");
    H->command_add(M, "coop.planetmaskguard",
                   "coop.planetmaskguard [probe] - Planet_MarkPlacementMask zero/NaN pos guard (BUG-1617)",
                   c_planetmaskguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t mhc = H->sym("SporeCoop::MissionCtrl_CheckHomeworldMission");
    uintptr_t egs = H->sym("SporeCoop::EmpireGrowth_ExpandStar");
    g_mission_home_addr = mhc;
    g_empire_expand_addr = egs;
    g_space_active_planet_addr = H->sym("SporeCoop::Space_GetActivePlanet");
    bool mhc_ok = mhc && g_space_active_planet_addr &&
                  H->hook_create(M, (void*)mhc, (void*)&mission_home_check_guard, (void**)&g_mission_home_orig) == 0;
    if (!mhc_ok)
        g_mission_home_orig = nullptr;
    bool egs_ok = egs &&
                  H->hook_create(M, (void*)egs, (void*)&empire_expand_star_guard, (void**)&g_empire_expand_orig) == 0;
    if (!egs_ok)
        g_empire_expand_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: Space null guards %s (mission_home=%d empire_expand=%d, BUG-1619)",
           (mhc_ok && egs_ok) ? "on" : "off", (int)mhc_ok, (int)egs_ok);
    H->command_add(M, "coop.spacenullguard",
                   "coop.spacenullguard [probe] - Space MissionCtrl / EmpireGrowth null guards (BUG-1619)",
                   c_spacenullguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t ivm = H->sym("SporeCoop::ItemViewer_CreateModel");
    g_item_viewer_addr = ivm;
    bool ivm_sig = ivm && readable((const void*)ivm, 0x80) &&
                   memcmp((const void*)(ivm + 0x2D), "\x81\x4E\x04\x00\x20\x00\x00", 7) == 0 &&
                   memcmp((const void*)(ivm + 0x77), "\x81\x4E\x04\x00\x20\x00\x00", 7) == 0;
    if (ivm_sig) {
        g_iv_mgr_fn = follow_rel32_call(ivm + 0x0A);
        g_iv_world_a_fn = follow_rel32_call(ivm + 0x11);
        g_iv_add_a_fn = follow_rel32_call(ivm + 0x38);
        g_iv_flag_a_fn = follow_rel32_call(ivm + 0x44);
        g_iv_world_b_fn = follow_rel32_call(ivm + 0x5B);
    }
    bool ivm_ok = ivm_sig && g_iv_mgr_fn && g_iv_world_a_fn && g_iv_add_a_fn && g_iv_flag_a_fn && g_iv_world_b_fn &&
                  H->hook_create(M, (void*)ivm, (void*)&item_viewer_model_guard, (void**)&g_item_viewer_orig) == 0;
    if (!ivm_ok)
        g_item_viewer_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: AdvancedItemViewer null CreateModel guard %s (BUG-1622)", ivm_ok ? "on" : "off");
    H->command_add(M, "coop.itemviewerguard",
                   "coop.itemviewerguard [probe] - Palettes::AdvancedItemViewer null CreateModel guard (BUG-1622)",
                   c_itemviewerguard, nullptr, SK_CMD_MAIN_THREAD);
    uintptr_t spr = H->sym("SporeCoop::SpatialEventPool_Reserve");
    g_spatial_pool_ptr_addr = H->sym("SporeCoop::SpatialEventPool_Ptr");
    bool spr_ok = spr && H->hook_create(M, (void*)spr, (void*)&spatial_pool_reserve_guard,
                                        (void**)&g_spatial_pool_reserve_orig) == 0;
    if (!spr_ok)
        g_spatial_pool_reserve_orig = nullptr;
    else
        ensure_spatial_event_pool_reserved();
    H->log(M, SK_INFO, "game fixes: SpatialEventPool 1024-slot reserve guard %s (BUG-1819)", spr_ok ? "on" : "off");
    H->command_add(M, "coop.spatialpool",
                   "coop.spatialpool [probe] - SpatialEventPool 1024-slot pre-reserve guard (BUG-1819)",
                   c_spatialpool, nullptr, SK_CMD_MAIN_THREAD);
    g_plant_mgr_addr = H->sym("SporeCoop::PlantCargo_Manager");
    g_plant_template_addr = H->sym("SporeCoop::PlantCargo_Template");
    g_plant_sizeclass_addr = H->sym("SporeCoop::PlantCargo_SizeClass");
    bool pt_ok = g_plant_template_addr &&
                 H->hook_create(M, (void*)g_plant_template_addr, (void*)&plant_template_guard,
                                (void**)&g_plant_template_orig) == 0;
    if (!pt_ok)
        g_plant_template_orig = nullptr;
    bool ps_ok = g_plant_sizeclass_addr &&
                 H->hook_create(M, (void*)g_plant_sizeclass_addr, (void*)&plant_sizeclass_guard,
                                (void**)&g_plant_sizeclass_orig) == 0;
    if (!ps_ok)
        g_plant_sizeclass_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: missing PlantCargo fallback guard %s (template=%d sizeclass=%d, BUG-1820)",
           (pt_ok && ps_ok) ? "on" : "off", (int)pt_ok, (int)ps_ok);
    H->command_add(M, "coop.plantguard",
                   "coop.plantguard [probe] - PlantCargo_Template / SizeClass missing-flora fallback guard (BUG-1820)",
                   c_plantguard, nullptr, SK_CMD_MAIN_THREAD);
    void* vf_addr = nullptr;
    if (HMODULE kb = GetModuleHandleA("kernelbase.dll"))
        vf_addr = (void*)GetProcAddress(kb, "VirtualFree");
    if (!vf_addr) {
        if (HMODULE k32 = GetModuleHandleA("kernel32.dll"))
            vf_addr = (void*)GetProcAddress(k32, "VirtualFree");
    }
    bool vf_ok = vf_addr && H->hook_create(M, vf_addr, (void*)&virtual_free_guard, (void**)&g_virtual_free_orig) == 0;
    if (!vf_ok)
        g_virtual_free_orig = nullptr;
    uintptr_t app_upd = H->sym("App::cAppSystem::Update");
    bool app_upd_ok = app_upd && H->hook_create(M, (void*)app_upd, (void*)&app_update_guard,
                                                (void**)&g_app_update_orig) == 0;
    if (!app_upd_ok)
        g_app_update_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: frame-wide simulation ReadRegionScope %s (VirtualFree invalidation=%s, BUG-1821)",
           app_upd_ok ? "on" : "off", vf_ok ? "on" : "off");
    uintptr_t ct = H->sym("SporeCoop::cPlayer_GetConsequenceTrait");
    bool ct_ok = ct && H->hook_create(M, (void*)ct, (void*)&consequence_trait_guard,
                                      (void**)&g_consequence_trait_orig) == 0;
    if (!ct_ok)
        g_consequence_trait_orig = nullptr;
    H->log(M, SK_INFO, "game fixes: null cPlayer::GetConsequenceTrait guard %s (BUG-1876)", ct_ok ? "on" : "off");
}

void shutdown()
{
    if (g_draw_slot && patch_slot(g_draw_slot, (uintptr_t)g_draw_orig))
        g_draw_slot = nullptr;
}

std::string status()
{
    return std::string("game fixes: planet texture job guard ") + (g_draw_slot ? "on" : "off") + ", skipped " +
           std::to_string(g_skipped.load()) + (g_last.empty() ? "" : " (last: " + g_last + ")") +
           ", tribe camera skipped " + std::to_string(g_cam_skipped.load()) + ", respawn caption without a planet " +
           std::to_string(g_planet_clear_skipped.load()) + ", Alt+Shift+Enter turned into Alt+Enter " +
           std::to_string(g_adapter_keys.load()) + ", dead modal windows dropped " + std::to_string(g_dead_modal.load()) + ", dead listed modal windows dropped " + std::to_string(g_dead_modal_listed.load()) +
           ", off-stage checks " + std::to_string(g_offstage_calls.load()) + " (citizens while the stage is left " +
           std::to_string(g_offstage_citizens.load()) + "), cleaned-up citizen walks skipped " +
           std::to_string(g_leave_walk_skipped.load()) + ", test citizens " + std::to_string(g_leave_walk_test_done) +
           ", physics bodies without an owner left out " + std::to_string(g_phys_orphans.load()) + " (scans " +
           std::to_string(g_phys_scans.load()) + "), attacks ended without a target " + std::to_string(g_attack_ended.load()) +
           " (test cuts " + std::to_string(g_attack_cuts) + (g_attack_cut_test ? ", armed" : "") + ")" +
           ", null raster fills skipped " + std::to_string(g_null_fills.load()) +
           ", avatar targets cleared " + std::to_string(g_avatar_targets_cleared.load()) +
           ", stale stimulus senders cleared " + std::to_string(g_senders_cleared.load()) + " (as the attacker " +
           std::to_string(g_attackers_cleared.load()) + ", destroys " +
           std::to_string(g_destroys_scanned.load()) + "), missing save areas made " +
           std::to_string(g_areas_made.load()) + " (failed " + std::to_string(g_areas_failed.load()) + ")" +
           ", attack spots missing " + std::to_string(g_spots_missing.load()) + " (test cuts " +
           std::to_string(g_spot_cuts) + (g_spot_cut_test ? ", armed" : "") + ")" +
           ", ship models defaulted " + std::to_string(g_ufo_defaulted.load()) + " (SetVisible without a model skipped " +
           std::to_string(g_ufo_invisible_skipped.load()) + "), ship gfx made without a model " +
           std::to_string(g_ufo_gfx_null.load()) + " (their messages skipped " + std::to_string(g_ufo_msg_skipped.load()) +
           ")" + ", ship model keys planted " + std::to_string(g_ufo_planted.load()) + " (armed " +
           std::to_string(g_ufo_plant.load()) + ")" + ", creature portraits that cannot load: the world's species " + std::to_string(g_portrait_species.load()) +
           ", skipped " + std::to_string(g_portrait_skipped.load()) + ", broken model effects dropped " +
           std::to_string(g_model_fx_dropped.load()) + " (tests: planted " + std::to_string(g_fxcut_planted) + ", dropped " + std::to_string(g_fxcut_done) + ")" +
           ", freed fruit taken out of the pool " + std::to_string(g_fruit_dropped.load()) +
           ", galaxy menu rollovers rolled out before a rebuild " + std::to_string(g_menu_rollouts.load()) + " (stale dropped " +
           std::to_string(g_menu_dropped.load()) + "), Cell fluid calls guarded " +
           std::to_string(g_cell_fluid_guarded.load()) + ", null empire contacts guarded " +
           std::to_string(g_empire_contact_guarded.load()) + " (SpaceGameUI badges " +
           std::to_string(g_planet_ui_guarded.load()) + ", comm " +
           std::to_string(g_space_ui_comm_guarded.load()) + ", rollover " +
           std::to_string(g_rollover_null_empire_guarded.load()) + ", leave culture/visitor " +
           std::to_string(g_culture_copy_null_guarded.load()) + "/" +
           std::to_string(g_spawn_visitor_null_guarded.load()) + ", planet species/name/key " +
           std::to_string(g_planet_species_null_guarded.load()) + "/" +
           std::to_string(g_species_name_null_guarded.load()) + "/" +
           std::to_string(g_civ_species_key_guarded.load()) + "), creature bone nulls guarded " +
           std::to_string(g_bone_xf_guarded.load()) + "/" + std::to_string(g_bone_attach_guarded.load()) +
           ", city walls nulls guarded " + std::to_string(g_city_radius_guarded.load()) +
           ", null UILayouts guarded " + std::to_string(g_uilayout_find_guarded.load()) +
           ", uninitialized city music vis guarded " + std::to_string(g_city_music_vis_guarded.load()) +
           ", degenerate BVH packs guarded " + std::to_string(g_bvh_pack_guarded.load()) +
           ", spatial bbox null models guarded " + std::to_string(g_spatial_bbox_guarded.load()) +
           ", missing rigblock parts guarded " + std::to_string(g_rigblock_part_guarded.load()) +
           ", degenerate planet masks guarded " + std::to_string(g_planet_mask_guarded.load()) +
           ", space null mission/expand guarded " + std::to_string(g_mission_home_guarded.load()) + "/" +
           std::to_string(g_empire_expand_guarded.load()) + ", item viewer null models guarded " +
           std::to_string(g_item_viewer_guarded.load()) + " (remapped " +
           std::to_string(g_item_viewer_remapped.load()) + "), spatial event pools reserved " +
           std::to_string(g_spatial_pool_bumped.load()) + ", missing plants substituted " +
           std::to_string(g_missing_plant_substituted.load()) + " (null sizeclass " +
           std::to_string(g_plant_sizeclass_null_guarded.load()) + "), null player traits guarded " +
           std::to_string(g_trait_without_player_guarded.load()) + ", sim readable cache " +
           (g_app_update_orig ? "on" : "off") + " (VirtualFree invalidations " +
           std::to_string(g_virtual_free_invalidations.load()) + "), " +
           reset_status() + "\n";
}

} // namespace gamefixes
