// BUG-2034: Zero-pause multiplayer engine + live overlay crash-safety guards.
// Hooks Simulator::cGameTimeManager::{Pause,Resume,Toggle,ClearAllPauses}, Cell_SetPauseBit,
// GlobalUI_HandleMessage (Sporepedia), CommunityEditor_{Enter,Exit}, cCity::DestroyBuilding,
// City_RemoveTurret, and cCity_ShowSpecialtyBox so multiplayer sessions never freeze when any player
// opens City/Tribe/Colony Planner, Esc Pause menu, P, Sporepedia, Diplomacy/Comm Screen, tutorials,
// or non-critical UI modals - while preserving 100% vanilla single-player behavior and protecting
// cCommunityEditor / cCommManager from UAF or null-deref crashes under live simulation.
#include "pause_guard.h"
#include "pause_guard_rt.h"

#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "call_guard.h"
#include "coop_state.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "sporekit.h"
#include "sporekit_game.hpp"

namespace pause_guard {

static bool g_no_mp_pause_fix = true;
COOP_FIX("core.no_mp_pause", "BUG-2034", g_no_mp_pause_fix,
         "core: keep gameplay running in multiplayer when any player opens Esc, P, Sporepedia, City/Tribe/Colony Planner, Diplomacy, tutorials, or UI modals");

static const SkHost* H = nullptr;
static SkMod* M = nullptr;
static PauseTracker g_tracker;
static bool g_trace = false;

static uintptr_t a_TimeMgrGet = 0;
static uintptr_t a_GetPauseCount = 0;
static uintptr_t a_PlannerInstance = 0;
static uintptr_t a_CommMgrGet = 0;
static uintptr_t a_CommActive = 0;
static uintptr_t a_CommClose = 0;
static uintptr_t a_GetCivByPol = 0;
static uintptr_t a_StarMgrGet = 0;
static uintptr_t a_StarGetEmpire = 0;
static uintptr_t a_ActivePlanet = 0;
static uintptr_t a_PlayerUfoGet = 0;
static uintptr_t a_SpaceGamePtr = 0;
static uintptr_t a_MsgMgrGet = 0;
static uintptr_t a_CommReleaseSelected = 0;
static uintptr_t a_SpaceTradingDeactivate = 0;

constexpr uintptr_t kUfoCombat = 0x508;

static void* local_player_ufo()
{
    if (!a_PlayerUfoGet)
        return nullptr;
    void* mgr = skg::cdecl_call<void*>(a_PlayerUfoGet);
    return (mgr && skg::readable(mgr, 0x44)) ? skg::field<void*>(mgr, 0x40) : nullptr;
}

static bool local_ufo_dead(void* u)
{
    if (!u || !skg::readable(u, kUfoCombat + 0x40))
        return true;
    float mh = skg::field<float>(u, kUfoCombat + 0x2C);
    float hp = skg::field<float>(u, kUfoCombat + 0x38);
    int st = skg::field<int>(u, kUfoCombat + 0x34);
    return st == 2 || (mh > 0.0f && hp <= 0.0f);
}

// Main-thread caller-context depths registered with CALL_GUARD_DEPTH so Win32 SEH unwinds never leak them.
static int g_in_planner_enter = 0;
static int g_in_planner_op = 0;
static int g_in_suppressed_resume = 0;
static int g_in_sporepedia_open = 0;
static int g_in_gameplay_ui = 0;
static int g_in_save_game = 0;
CALL_GUARD_DEPTH("pause_guard.planner_enter", g_in_planner_enter);
CALL_GUARD_DEPTH("pause_guard.planner_op", g_in_planner_op);
CALL_GUARD_DEPTH("pause_guard.suppressed_resume", g_in_suppressed_resume);
CALL_GUARD_DEPTH("pause_guard.sporepedia_open", g_in_sporepedia_open);
CALL_GUARD_DEPTH("pause_guard.gameplay_ui", g_in_gameplay_ui);
CALL_GUARD_DEPTH("pause_guard.save_game", g_in_save_game);

// Live Comm Screen tracking (for auto-closing before null-deref if target dies or UFO leaves planet).
struct CommWatch {
    bool active = false;
    void* ev = nullptr;       // active cCommEvent* (switching events resets watch cleanly)
    int type = -1;            // 0 = Space, 1 = Civ
    uint32_t pol = 0xFFFFFFFFu;
    void* civ = nullptr;      // Civ comm speaker cCivilization*
    void* city = nullptr;     // Civ comm speaker cCity*
    uint32_t city_pol = 0;    // speaker cCity mPoliticalID (+0x30) when comm opened
    void* start_planet = nullptr;
};
static CommWatch g_comm_watch;

struct PendingPlannerClose {
    bool pending = false;
    void* ed = nullptr;
    void* comm = nullptr;
    const char* why = "";
    bool notify_user = false;
};
static PendingPlannerClose g_pending_planner_close;

struct PendingCommClose {
    bool pending = false;
    void* ev = nullptr;
    const char* why = "";
    bool notify_user = false;
};
static PendingCommClose g_pending_comm_close;

static uint32_t g_planner_auto_closed = 0;
static uint32_t g_comm_auto_closed = 0;
static uint32_t g_prev_mode = 0;

// Original hook trampolines.
using TimeReason_t = int(SK_THISCALL*)(void*, uint32_t);
static TimeReason_t o_TimePause = nullptr;
static TimeReason_t o_TimeResume = nullptr;
static TimeReason_t o_TimeToggle = nullptr;
static TimeReason_t o_GetPauseCount = nullptr;

using ClearAllPauses_t = void(SK_THISCALL*)(void*);
static ClearAllPauses_t o_ClearAllPauses = nullptr;

using SetSpeedMultiplier_t = void(SK_THISCALL*)(void*, float);
static SetSpeedMultiplier_t o_SetSpeedMultiplier = nullptr;

using GlobalUiMsg_t = uint8_t(SK_THISCALL*)(void*, uint32_t, void*);
static GlobalUiMsg_t o_GlobalUiMsg = nullptr;

using CityInputMsg_t = bool(SK_THISCALL*)(void*, uint32_t, void*);
static CityInputMsg_t o_CityInputMsg = nullptr;

using CellSetPauseBit_t = void(__cdecl*)(uint32_t, uint8_t);
static CellSetPauseBit_t o_CellSetPauseBit = nullptr;

using CommEdEnter_t = uintptr_t(SK_THISCALL*)(void*, void*, uint8_t);
static CommEdEnter_t o_CommEdEnter = nullptr;

using CommEdExit_t = uintptr_t(SK_THISCALL*)(void*, int, uint8_t);
static CommEdExit_t o_CommEdExit = nullptr;

using ShowSpecBox_t = void(SK_THISCALL*)(void*);
static ShowSpecBox_t o_ShowSpecBox = nullptr;

using DestroyBuilding_t = void(SK_THISCALL*)(void*, void*);
static DestroyBuilding_t o_DestroyBuilding = nullptr;

using RemoveTurret_t = void(SK_THISCALL*)(void*, void*, uint8_t);
static RemoveTurret_t o_RemoveTurret = nullptr;

constexpr uintptr_t kEdCommunity = 0x40;
constexpr uintptr_t kEdHeld = 0xC0;
constexpr uintptr_t kEdSelected = 0xC4;      // mpSelectedObject (raw non-refcounted ptr, VA-P0-02)
constexpr uintptr_t kEdDisplaced = 0xC8;
constexpr uintptr_t kEdMovedAnchor = 0x118;
constexpr uintptr_t kEdMovedSize = 0x128;
constexpr uintptr_t kEdPreBuildings = 0x130; // mPreExistingBuildings eastl::vector<void*>
constexpr uintptr_t kEdPreNouns = 0x144;     // mPreExistingNouns eastl::vector<void*>
constexpr uintptr_t kEdPreTools = 0x1DC;     // mPreExistingTools/Turrets eastl::vector<void*>
constexpr uintptr_t kEdPrePlaced = 0x1F0;    // mPreExistingPlacedVehicles/Tools eastl::vector<void*>
constexpr uintptr_t kEdActivationMode = 0x204; // mActivationMode (1 = Planner -> Editor handoff, VA-P1-03)
constexpr uintptr_t kEdHeldAlt = 0x278;      // mpManipulatedObject_278 (VA-P0-02)
constexpr uint32_t kCityType = 0xEE9B2232u;
constexpr uint32_t kTribeType = 0x4F396A66u; // Simulator::cTribe Cast type ID (VA-P0-02)
constexpr uintptr_t kTribeHut = 0x368;       // cTribe::mpHut
constexpr uintptr_t kTribeTools = 0x36C;     // cTribe::mTools eastl::vector<AutoRefCount<cTribeTool>>
constexpr uintptr_t kTribeSocialTools = 0x380; // cTribe::mSocialTools
constexpr uintptr_t kTribeAbandoned = 0x556; // cTribe::mAbandoned (Main Hut destroyed without RemoveNoun)
constexpr uint32_t kCivNoun = 0x018C816Au;
constexpr uint32_t kCityNoun = 0x018C43E8u;
constexpr uintptr_t kCityPol = 0x30;   // cGameData::mPoliticalID (verified in civ_internal.h:69, game.h:338)
constexpr uintptr_t kCityCiv = 0x590;  // cCity::mpCivilization (verified in civ_internal.h:70)
constexpr uintptr_t kCivCities = 0x9C; // cCivilization::mCities eastl::vector<cCity*> (verified in civ_internal.h:74)
constexpr uintptr_t kSpatialOff = 0x34;

void push_planner_op() { g_in_planner_op++; }
void pop_planner_op()
{
    if (!callguard::unwound(&g_in_planner_op) && g_in_planner_op > 0)
        g_in_planner_op--;
}
void push_suppressed_resume() { g_in_suppressed_resume++; }
void pop_suppressed_resume()
{
    if (!callguard::unwound(&g_in_suppressed_resume) && g_in_suppressed_resume > 0)
        g_in_suppressed_resume--;
}
void push_gameplay_ui() { g_in_gameplay_ui++; }
void pop_gameplay_ui()
{
    if (!callguard::unwound(&g_in_gameplay_ui) && g_in_gameplay_ui > 0)
        g_in_gameplay_ui--;
}
void push_save_game() { g_in_save_game++; }
void pop_save_game()
{
    if (!callguard::unwound(&g_in_save_game) && g_in_save_game > 0)
        g_in_save_game--;
}

bool no_mp_pause_enabled() { return g_no_mp_pause_fix; }
bool civ_editor_return_pause_pending() { return g_tracker.civ_editor_return_pause_leaked; }
bool consume_civ_editor_return_pause(bool planner_open) { return g_tracker.consume_civ_editor_return_pause(planner_open); }
int suppressed_of(uint32_t reason) { return g_tracker.suppressed_of(reason); }
void set_trace(bool on) { g_trace = on; }
bool trace_enabled() { return g_trace; }

static bool mp_session_active()
{
    return g_no_mp_pause_fix && coop_core::g_sess.connected();
}

static void* active_planner()
{
    if (!a_PlannerInstance || !skg::readable((void*)a_PlannerInstance, 4))
        return nullptr;
    void* ed = *(void**)a_PlannerInstance;
    if (!ed || !skg::readable(ed, kEdMovedSize + 4))
        return nullptr;
    void* comm = skg::field<void*>(ed, kEdCommunity);
    return comm ? ed : nullptr;
}

bool any_planner_open() { return active_planner() != nullptr; }

static void* active_comm_mgr()
{
    if (!a_CommMgrGet || !a_CommActive)
        return nullptr;
    void* cm = skg::cdecl_call<void*>(a_CommMgrGet);
    if (!cm || !skg::readable(cm, 0x24))
        return nullptr;
    return skg::thiscall<bool>(a_CommActive, cm) ? cm : nullptr;
}

static bool civ_has_cities(void* civ)
{
    if (!civ || !skg::readable(civ, kCivCities + 8))
        return false;
    void** b = skg::field<void**>(civ, kCivCities);
    void** e = skg::field<void**>(civ, kCivCities + 4);
    if (!b || !e || e <= b)
        return false;
    size_t n = std::min<size_t>((size_t)(e - b), 512u);
    if (!skg::readable(b, n * sizeof(void*)))
        return false;
    for (size_t i = 0; i < n; ++i) {
        if (b[i] && game::listed(b[i], kCityNoun))
            return true;
    }
    return false;
}

static bool safe_exit_planner(void* ed, const char* why, bool notify_user)
{
    if (!ed || !o_CommEdExit || !skg::readable(ed, kEdCommunity + 4))
        return false;
    if (!skg::field<void*>(ed, kEdCommunity))
        return false;
    if (g_in_planner_op > 0)
        return false;
    g_planner_auto_closed++;
    if (H && M)
        H->log(M, SK_INFO, "pause_guard: safely closing live cCommunityEditor (%s, BUG-2034, #%u)", why,
               g_planner_auto_closed);
    {
        ScopedPlannerOp op;
        callguard::Depth sup_res(g_in_suppressed_resume);
        o_CommEdExit(ed, 0, 1);
    }
    if (notify_user && H)
        coop_core::feed(i18n::tr("City/Village Planner closed: target changed during live gameplay"));
    return true;
}

static bool safe_close_comm(void* cm, const char* why, bool notify_user)
{
    if (!cm || !a_CommClose)
        return false;
    g_comm_auto_closed++;
    g_comm_watch = {};
    if (H && M)
        H->log(M, SK_INFO, "pause_guard: safely closing live Comm Screen (%s, BUG-2034, #%u)", why,
               g_comm_auto_closed);
    // VA-P0-04: match vanilla SPUICommScreen leave path (EP1 0x00DD5783..0x00DD5898):
    // 1) deactivate SpaceGame+0x18 (cSPUISpaceTrading) if active in Space;
    // 2) call OnShutdown0 / a_CommClose(cm) + MessagePost(0x0490D429, 0, 0, 0);
    // 3) call ReleaseSelected(cm, ev) (EP1 0x00AEA7D0) ONLY when ev is in cm->mVec (+0x24..+0x28),
    //    otherwise clear [cm+0x20] and Release() ev so cm+0x20 never stays permanently non-null.
    if (game::mode_id() == modes::kSpace && a_SpaceGamePtr && a_SpaceTradingDeactivate &&
        skg::readable((void*)a_SpaceGamePtr, 4)) {
        void* sg = *(void**)a_SpaceGamePtr;
        if (sg && skg::readable((uint8_t*)sg + 0x18, 4)) {
            void* trading = skg::field<void*>(sg, 0x18);
            if (trading && skg::readable((uint8_t*)trading + 0x11C, 1) &&
                skg::field<uint8_t>(trading, 0x11C) != 0) {
                skg::thiscall<void>(a_SpaceTradingDeactivate, trading);
            }
        }
    }
    void* ev = skg::readable((uint8_t*)cm + 0x20, 4) ? skg::field<void*>(cm, 0x20) : nullptr;
    {
        callguard::Depth sup_res(g_in_suppressed_resume);
        skg::thiscall<void>(a_CommClose, cm);
    }
    if (a_MsgMgrGet) {
        if (void* mm = skg::cdecl_call<void*>(a_MsgMgrGet);
            mm && skg::readable(mm, 4) && skg::readable(*(void**)mm, 0x1C)) {
            constexpr uint32_t kMsgCommClosed = 0x0490D429u;
            skg::vcall<void>(mm, 0x18 / 4, kMsgCommClosed, (void*)nullptr, (void*)nullptr, (void*)nullptr);
        }
    }
    if (ev && skg::readable((uint8_t*)cm + 0x20, 0x0C)) {
        bool in_mvec = false;
        void** b = skg::field<void**>(cm, 0x24);
        void** e = skg::field<void**>(cm, 0x28);
        if (b && e > b && (size_t)(e - b) <= 256u && skg::readable(b, (size_t)(e - b) * sizeof(void*))) {
            for (void** p = b; p < e; ++p) {
                if (*p == ev) {
                    in_mvec = true;
                    break;
                }
            }
        }
        bool still_sel = skg::field<void*>(cm, 0x20) == ev;
        CommReleaseMode mode = decide_comm_release(ev != nullptr, in_mvec, still_sel);
        if (mode == CommReleaseMode::ReleaseSelected && a_CommReleaseSelected) {
            skg::thiscall<void>(a_CommReleaseSelected, cm, ev);
        } else if (mode == CommReleaseMode::ClearAndRelease && !IsBadWritePtr((uint8_t*)cm + 0x20, 4)) {
            skg::field<void*>(cm, 0x20) = nullptr;
            if (skg::readable(ev, 4) && skg::readable(*(void**)ev, 8))
                skg::vcall<int>(ev, 0x04 / 4); // Release()
        }
    }
    if (notify_user && H)
        coop_core::feed(i18n::tr("Diplomacy screen closed: speaker is no longer available"));
    return true;
}

static void deferred_exit_planner_task(void*)
{
    PendingPlannerClose req = g_pending_planner_close;
    g_pending_planner_close = {};
    if (!req.pending || !mp_session_active() || g_in_planner_op > 0)
        return;
    void* ed = active_planner();
    if (!ed || ed != req.ed)
        return;
    void* comm = skg::field<void*>(ed, kEdCommunity);
    if (!comm || comm != req.comm)
        return;
    safe_exit_planner(ed, req.why, req.notify_user);
}

static void defer_exit_planner(void* ed, const char* why, bool notify_user)
{
    if (!ed || !H || !H->run_outside_frame || g_pending_planner_close.pending)
        return;
    void* comm = skg::readable(ed, kEdCommunity + 4) ? skg::field<void*>(ed, kEdCommunity) : nullptr;
    if (!comm)
        return;
    g_pending_planner_close = {true, ed, comm, why, notify_user};
    H->run_outside_frame(deferred_exit_planner_task, nullptr);
}

static void deferred_close_comm_task(void*)
{
    PendingCommClose req = g_pending_comm_close;
    g_pending_comm_close = {};
    if (!req.pending || !mp_session_active())
        return;
    void* cm = active_comm_mgr();
    if (!cm)
        return;
    void* ev = skg::field<void*>(cm, 0x20);
    if (!ev || ev != req.ev || !g_comm_watch.active || g_comm_watch.ev != ev)
        return;
    safe_close_comm(cm, req.why, req.notify_user);
}

static void defer_close_comm(void* ev, const char* why, bool notify_user)
{
    if (!ev || !H || !H->run_outside_frame || g_pending_comm_close.pending)
        return;
    g_pending_comm_close = {true, ev, why, notify_user};
    H->run_outside_frame(deferred_close_comm_task, nullptr);
}

static bool spatial_matches_obj(void* sp, void* obj)
{
    if (!sp || !obj)
        return false;
    if (sp == obj)
        return true;
    uintptr_t a = (uintptr_t)obj;
    uintptr_t b = (uintptr_t)sp;
    return b == a + kSpatialOff || (b > a && b - a < 0x80u);
}

static bool vec_matches_obj(void* base, uintptr_t off, void* obj, size_t max_elems = 256u)
{
    if (!base || !obj || !skg::readable((uint8_t*)base + off, 8))
        return false;
    void** b = skg::field<void**>(base, off);
    void** e = skg::field<void**>(base, off + 4);
    if (!b || e <= b || (size_t)(e - b) > max_elems || !skg::readable(b, (size_t)(e - b) * sizeof(void*)))
        return false;
    for (void** p = b; p < e; ++p)
        if (spatial_matches_obj(*p, obj))
            return true;
    return false;
}

static bool planner_references_object(void* ed, void* obj, uint32_t noun)
{
    if (!ed || !obj || !skg::readable(ed, kEdMovedSize + 4))
        return false;
    void* comm = skg::field<void*>(ed, kEdCommunity);
    if (!comm)
        return false;
    if (comm == obj)
        return true;
    if (spatial_matches_obj(skg::field<void*>(ed, kEdHeld), obj))
        return true;
    if (spatial_matches_obj(skg::field<void*>(ed, kEdSelected), obj)) // VA-P0-02: raw mpSelectedObject (+0xC4)
        return true;
    if (spatial_matches_obj(skg::field<void*>(ed, kEdDisplaced), obj))
        return true;
    if (skg::readable((uint8_t*)ed + kEdHeldAlt, 4) &&
        spatial_matches_obj(skg::field<void*>(ed, kEdHeldAlt), obj)) // VA-P0-02: mpManipulatedObject_278 (+0x278)
        return true;
    // VA-P0-02: inspect mPreExistingBuildings/Nouns/Tools/PlacedVehicles (+0x130/+0x144/+0x1DC/+0x1F0).
    for (uintptr_t off : {kEdPreBuildings, kEdPreNouns, kEdPreTools, kEdPrePlaced}) {
        if (vec_matches_obj(ed, off, obj, 256u))
            return true;
    }
    // Check if obj is a building or turret belonging to the edited cCity (avoids adjacency-link null deref 0xD122A8).
    if (void* city = game::cast(comm, kCityType)) {
        if (city == obj)
            return true;
        if (planner_city_owns(noun, city, [obj](uintptr_t off) {
                return skg::readable(obj, off + sizeof(void*)) ? skg::field<void*>(obj, off) : nullptr;
            }))
            return true;
        // Also check cBuilding's mpCity / layout occupant list via cCity mBuildings (+0x340) & mTurrets (+0x354).
        for (uintptr_t off : {uintptr_t(0x340), uintptr_t(0x354)}) {
            if (vec_matches_obj(city, off, obj, 128u))
                return true;
        }
    }
    // VA-P0-02: check cTribe (0x4F396A66) Main Hut (+0x368), Tools (+0x36C), and SocialTools (+0x380).
    if (void* tribe = game::cast(comm, kTribeType)) {
        if (tribe == obj)
            return true;
        if (skg::readable((uint8_t*)tribe + kTribeHut, 4) &&
            spatial_matches_obj(skg::field<void*>(tribe, kTribeHut), obj))
            return true;
        for (uintptr_t off : {kTribeTools, kTribeSocialTools}) {
            if (vec_matches_obj(tribe, off, obj, 256u))
                return true;
        }
    }
    // Walk mMovedObjects (eastl::map<cSpatialObject*, Vector3> anchored at +0x118, size at +0x128).
    size_t n = skg::field<uint32_t>(ed, kEdMovedSize);
    if (n > 0) {
        uint8_t* anchor = (uint8_t*)ed + kEdMovedAnchor;
        uint8_t* root = skg::field<uint8_t*>(anchor, 8);
        std::vector<uint8_t*> stack;
        if (root && root != anchor)
            stack.push_back(root);
        size_t visited = 0;
        while (!stack.empty() && visited < std::min<size_t>(n, 256u)) {
            uint8_t* nd = stack.back();
            stack.pop_back();
            if (!nd || nd == anchor || !skg::readable(nd, 0x20))
                continue;
            visited++;
            void* sp = skg::field<void*>(nd, 0x10);
            if (spatial_matches_obj(sp, obj))
                return true;
            uint8_t* l = skg::field<uint8_t*>(nd, 0);
            uint8_t* r = skg::field<uint8_t*>(nd, 4);
            if (l && l != anchor)
                stack.push_back(l);
            if (r && r != anchor)
                stack.push_back(r);
        }
    }
    return false;
}

void before_object_destroyed(void* obj, uint32_t noun)
{
    if (!obj || !mp_session_active() || !game::on_main())
        return;
    if (g_in_planner_op == 0) {
        if (void* ed = active_planner()) {
            if (planner_references_object(ed, obj, noun))
                safe_exit_planner(ed, "referenced object destroyed", true);
        }
    }
    if (void* cm = active_comm_mgr()) {
        void* ev = skg::field<void*>(cm, 0x20);
        if (ev && skg::readable(ev, 0x2C)) {
            bool watch_match = g_comm_watch.active && g_comm_watch.ev == ev &&
                               (g_comm_watch.civ == obj || g_comm_watch.city == obj);
            if (skg::field<void*>(ev, 0x20) == obj || skg::field<void*>(ev, 0x28) == obj || watch_match)
                safe_close_comm(cm, "speaking city/civ destroyed", true);
        }
    }
}

void before_city_owner_change(void* city)
{
    if (!city || !mp_session_active() || !game::on_main())
        return;
    if (g_in_planner_op == 0) {
        if (void* ed = active_planner()) {
            void* comm = skg::field<void*>(ed, kEdCommunity);
            if (comm == city || (comm && game::cast(comm, kCityType) == city))
                safe_exit_planner(ed, "edited city captured / owner changed", true);
        }
    }
    if (void* cm = active_comm_mgr()) {
        void* ev = skg::field<void*>(cm, 0x20);
        if (ev && skg::readable(ev, 0x2C)) {
            bool watch_match = g_comm_watch.active && g_comm_watch.ev == ev && g_comm_watch.city == city;
            if (skg::field<void*>(ev, 0x20) == city || watch_match)
                safe_close_comm(cm, "speaking city owner changed", true);
        }
    }
}

static PauseContext current_ctx()
{
    uint32_t m = game::mode_id();
    PauseContext ctx;
    ctx.mp_active = mp_session_active();
    ctx.leaving_stage = game::leaving_stage();
    ctx.in_menu_or_load = (m == modes::kMenu || m == modes::kLoad || m == modes::kEditor || m == modes::kEdit);
    ctx.in_planner_enter = g_in_planner_enter > 0;
    ctx.in_sporepedia_open = g_in_sporepedia_open > 0;
    ctx.in_gameplay_ui = g_in_gameplay_ui > 0;
    ctx.in_save_game = g_in_save_game > 0;
    return ctx;
}

static uint32_t canonical_ep1_va(uintptr_t addr)
{
    if (!H)
        return 0;
    uintptr_t lo = H->rebase(kEp1TextStart);
    uintptr_t hi = H->rebase(kEp1TextEnd);
    if (addr < lo || addr >= hi)
        return 0;
    return (uint32_t)(kEp1TextStart + (addr - lo));
}

static int real_pause_count(void* tm, uint32_t reason)
{
    if (!tm)
        return 0;
    if (o_GetPauseCount)
        return o_GetPauseCount(tm, reason);
    if (!a_GetPauseCount)
        return 0;
    return skg::thiscall<int>(a_GetPauseCount, tm, reason);
}

static int SK_THISCALL h_GetPauseCount(void* tm, uint32_t reason)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    int real = o_GetPauseCount(tm, reason);
    uint32_t canon_ret = canonical_ep1_va(ret);
    int eff = effective_pause_count(reason, real, g_tracker.suppressed_of(reason), canon_ret);
    if (g_trace && eff != real && H && M)
        H->log(M, SK_INFO, "pauses: GetPauseCount(%08X) real=%d -> eff=%d from %08X (P1-01/02/03)", reason, real, eff,
               canon_ret ? canon_ret : (unsigned)ret);
    return eff;
}

static int SK_THISCALL h_TimePause(void* tm, uint32_t reason)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    uint32_t canon_ret = canonical_ep1_va(ret);
    PauseContext ctx = current_ctx();
    if (reason == kReasonGameplay && is_noncritical_gameplay_ui_pause_ret(canon_ret))
        ctx.in_gameplay_ui = true;
    if (g_tracker.on_pause(reason, ctx) == Action::Suppress) {
        int cur = real_pause_count(tm, reason);
        if (g_trace && H && M)
            H->log(M, SK_INFO, "pauses: Pause(%08X) SUPPRESSED (real=%d sup=%d) from %08X (BUG-2034)", reason, cur,
                   g_tracker.suppressed_of(reason), canon_ret ? canon_ret : (unsigned)ret);
        return cur;
    }
    int n = o_TimePause(tm, reason);
    const bool marked_civ_return = g_tracker.on_civ_editor_return_pause(reason, canon_ret);
    if (g_trace && H && M)
        H->log(M, SK_INFO, "pauses: Pause(%08X) -> %d from %08X%s (BUG-1101 trace)", reason, n,
               canon_ret ? canon_ret : (unsigned)ret,
               marked_civ_return ? " [civ-editor-return leak armed, BUG-2034]" : "");
    return n;
}

static int SK_THISCALL h_TimeResume(void* tm, uint32_t reason)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    uint32_t canon_ret = canonical_ep1_va(ret);
    int cur = real_pause_count(tm, reason);
    bool sup_owner = g_in_suppressed_resume > 0 ||
                     (reason == kReasonGameplay && is_noncritical_gameplay_ui_resume_ret(canon_ret));
    if (g_tracker.on_resume(reason, cur, sup_owner) == Action::Suppress) {
        if (g_trace && H && M)
            H->log(M, SK_INFO, "pauses: Resume(%08X) SUPPRESSED (real=%d sup=%d owner=%d) from %08X (BUG-2034)", reason,
                   cur, g_tracker.suppressed_of(reason), (int)sup_owner, canon_ret ? canon_ret : (unsigned)ret);
        return cur;
    }
    int n = o_TimeResume(tm, reason);
    if (reason == kReasonGameplay)
        g_tracker.on_gameplay_resume_passed(n);
    if (g_trace && H && M)
        H->log(M, SK_INFO, "pauses: Resume(%08X) -> %d from %08X (BUG-1101 trace)", reason, n,
               canon_ret ? canon_ret : (unsigned)ret);
    return n;
}

static bool SK_THISCALL h_CityInputMsg(void* self, uint32_t msgId, void* pMsg)
{
    constexpr uint32_t kMsgCivCalloutEnd = 0x0154B4EEu;
    if (msgId != kMsgCivCalloutEnd)
        return o_CityInputMsg(self, msgId, pMsg);
    void* tm = a_TimeMgrGet ? skg::cdecl_call<void*>(a_TimeMgrGet) : nullptr;
    bool real_paused = tm && skg::readable(tm, 0x4C) && (skg::field<uint32_t>(tm, 0x48) & 1u) != 0;
    uint32_t resumes_before = g_tracker.resumes_matched;
    bool r = o_CityInputMsg(self, msgId, pMsg);
    bool resume_called = g_tracker.resumes_matched != resumes_before;
    if (should_drain_conditional_gameplay_resume(real_paused, resume_called,
                                                 g_tracker.suppressed_of(kReasonGameplay))) {
        g_tracker.on_resume(kReasonGameplay, real_pause_count(tm, kReasonGameplay), true);
        if (g_trace && H && M)
            H->log(M, SK_INFO, "pauses: CityInputStrategy(0x0154B4EE) drained suppressed 0x04BF38A7 (sup=%d) (P1-02)",
                   g_tracker.suppressed_of(kReasonGameplay));
    }
    return r;
}

static int SK_THISCALL h_TimeToggle(void* tm, uint32_t reason)
{
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    int cur = real_pause_count(tm, reason);
    PauseContext ctx = current_ctx();
    if (g_tracker.on_toggle(reason, cur, ctx) == Action::Suppress) {
        if (g_trace && H && M)
            H->log(M, SK_INFO, "pauses: Toggle(%08X) SUPPRESSED (real=%d) from %08X (BUG-2034)", reason, cur,
                   (unsigned)ret);
        return 0;
    }
    int n = o_TimeToggle(tm, reason);
    if (g_trace && H && M)
        H->log(M, SK_INFO, "pauses: Toggle(%08X) -> %d from %08X (BUG-1101 trace)", reason, n, (unsigned)ret);
    return n;
}

static void SK_THISCALL h_ClearAllPauses(void* tm)
{
    g_tracker.clear_all();
    o_ClearAllPauses(tm);
}

// CORE-02: retail EP1 cGameTimeManager::SetSpeedMultiplier (0x00B323D0) inlines a toggle of
// kReasonUserToggle (0x04BF38A8) whenever [tm+0x48] & 1 is set, bypassing h_TimeToggle.
// Snapshot was_user_zero before calling original; if MP no-pause is enabled and kReasonUserToggle
// rose from 0 to >0 across the call, call o_TimeResume directly (bypassing h_TimeResume).
static void SK_THISCALL h_SetSpeedMultiplier(void* tm, float mult)
{
    const bool mp = mp_session_active();
    const bool was_user_zero = mp && tm && (real_pause_count(tm, kReasonUserToggle) == 0);
    o_SetSpeedMultiplier(tm, mult);
    if (mp && was_user_zero && tm && o_TimeResume && real_pause_count(tm, kReasonUserToggle) > 0) {
        o_TimeResume(tm, kReasonUserToggle);
        if (g_trace && H && M)
            H->log(M, SK_INFO, "pauses: SetSpeedMultiplier(%.2f) leaked 0x04BF38A8 pause -> resumed directly (CORE-02)",
                   mult);
    }
}

static uint8_t SK_THISCALL h_GlobalUiMsg(void* self, uint32_t msgId, void* msg)
{
    constexpr uint32_t kMsgSporepediaOpen = 0x539A4CEu;
    constexpr uint32_t kMsgSporepediaClose = 0x539A4CFu;
    if (msgId == kMsgSporepediaOpen && msg == nullptr) {
        callguard::Depth open_sp(g_in_sporepedia_open);
        return o_GlobalUiMsg(self, msgId, msg);
    }
    if (msgId == kMsgSporepediaClose && msg == nullptr) {
        callguard::Depth close_sp(g_in_suppressed_resume);
        return o_GlobalUiMsg(self, msgId, msg);
    }
    return o_GlobalUiMsg(self, msgId, msg);
}

static void __cdecl h_CellSetPauseBit(uint32_t bit, uint8_t set)
{
    double now = H ? H->time_seconds() : 0.0;
    bool ed_coming = coop_core::editor_coming(now);
    if (g_tracker.on_cell_pause(bit, set != 0, mp_session_active(), game::leaving_stage(), ed_coming) == Action::Suppress) {
        if (g_trace && H && M)
            H->log(M, SK_INFO, "pauses: Cell_SetPauseBit(%u, %u) SUPPRESSED (BUG-2034)", bit, (unsigned)set);
        return;
    }
    o_CellSetPauseBit(bit, set);
}

static uintptr_t SK_THISCALL h_CommEdEnter(void* ed, void* comm, uint8_t flag)
{
    int act_mode = (ed && skg::readable((uint8_t*)ed + kEdActivationMode, 4))
                       ? skg::field<int>(ed, kEdActivationMode)
                       : 0;
    if (comm)
        g_tracker.on_planner_reactivate_handoff(act_mode == 1);
    callguard::Depth enter_d(g_in_planner_enter);
    callguard::Depth op_d(g_in_planner_op);
    return o_CommEdEnter(ed, comm, flag);
}

static uintptr_t SK_THISCALL h_CommEdExit(void* ed, int a1, uint8_t a2)
{
    bool was_open = ed && skg::readable((uint8_t*)ed + kEdCommunity, 4) &&
                    skg::field<void*>(ed, kEdCommunity) != nullptr;
    uint32_t resumes_before = g_tracker.resumes_matched;
    uintptr_t r = 0;
    {
        callguard::Depth op_d(g_in_planner_op);
        callguard::Depth sup_d(g_in_suppressed_resume);
        r = o_CommEdExit(ed, a1, a2);
    }
    // VA-P1-03: Deactivate(a1 != 0, ...) skips DecPauseGate(0x4BF38A6) on Planner -> Editor transition.
    if (was_open && a1 != 0 && g_tracker.resumes_matched == resumes_before) {
        if (g_tracker.on_planner_deactivate_handoff() && g_trace && H && M)
            H->log(M, SK_INFO, "pauses: CommunityEditor::Deactivate(%d, %u) drained handoff 0x04BF38A6 (sup=%d)",
                   a1, (unsigned)a2, g_tracker.suppressed_of(kReasonEditor));
    }
    return r;
}

static void SK_THISCALL h_ShowSpecBox(void* city)
{
    ScopedGameplayUi ui;
    o_ShowSpecBox(city);
}

static void SK_THISCALL h_DestroyBuilding(void* city, void* building)
{
    if (mp_session_active() && game::on_main() && g_in_planner_op == 0 && city) {
        if (void* ed = active_planner()) {
            void* comm = skg::field<void*>(ed, kEdCommunity);
            if (comm == city || (comm && game::cast(comm, kCityType) == city))
                safe_exit_planner(ed, "building destroyed in edited city", true);
        }
    }
    o_DestroyBuilding(city, building);
}

static void SK_THISCALL h_RemoveTurret(void* city, void* turret, uint8_t quiet)
{
    if (mp_session_active() && game::on_main() && g_in_planner_op == 0 && city) {
        if (void* ed = active_planner()) {
            void* comm = skg::field<void*>(ed, kEdCommunity);
            if (comm == city || (comm && game::cast(comm, kCityType) == city))
                safe_exit_planner(ed, "turret removed in edited city", true);
        }
    }
    o_RemoveTurret(city, turret, quiet);
}

static void check_live_overlays(double)
{
    uint32_t m = game::mode_id();
    if (m != g_prev_mode) {
        if (m == modes::kMenu)
            g_tracker.clear_all();
        else if (m != modes::kCiv && m != modes::kEditor && m != modes::kEdit && m != modes::kLoad)
            g_tracker.on_leave_civ_editor_cycle();
        g_comm_watch = {};
        g_prev_mode = m;
    }
    if (!mp_session_active()) {
        g_comm_watch = {};
        return;
    }

    // 1. Live Space / Civ Planner health check (UFO death / planet leave / destroyed city).
    // Note: tick() runs inside Present(), so defer cCommunityEditor::Exit via run_outside_frame.
    if (void* ed = active_planner(); ed && g_in_planner_op == 0) {
        void* comm = skg::field<void*>(ed, kEdCommunity);
        if (m == modes::kSpace) {
            void* ufo = local_player_ufo();
            void* planet = a_ActivePlanet ? skg::cdecl_call<void*>(a_ActivePlanet) : nullptr;
            bool ufo_dead = local_ufo_dead(ufo);
            if (!planet || ufo_dead || (comm && !game::listed(comm)))
                defer_exit_planner(ed, !planet ? "left planet" : ufo_dead ? "UFO destroyed" : "colony gone", true);
        } else if (m == modes::kCiv) {
            if (comm && !game::listed(comm))
                defer_exit_planner(ed, "edited city no longer listed", true);
        } else if (m == modes::kTribe) {
            // VA-P0-02: Main Hut destruction sets cTribe+0x556 mAbandoned = 1 without RemoveNoun(tribe).
            if (comm) {
                bool is_listed = game::listed(comm);
                uint8_t abandoned = 0;
                if (is_listed) {
                    void* tribe = game::cast(comm, kTribeType);
                    if (tribe && skg::readable((uint8_t*)tribe + kTribeAbandoned, 1))
                        abandoned = skg::field<uint8_t>(tribe, kTribeAbandoned);
                }
                if (should_exit_tribe_planner(is_listed, abandoned))
                    defer_exit_planner(ed, abandoned ? "edited tribe abandoned" : "edited tribe no longer listed", true);
            }
        }
    }

    // 2. Live Civ / Space Diplomacy Comm Screen validity check (prevents 0xCFF09A/0xCFF0AA/0x102E00C null derefs).
    void* cm = active_comm_mgr();
    if (!cm) {
        g_comm_watch = {};
        return;
    }
    void* ev = skg::field<void*>(cm, 0x20);
    if (!ev || !skg::readable(ev, 0x38)) {
        g_comm_watch = {};
        return;
    }
    int type = skg::field<int>(ev, 0x0C);
    uint32_t pol = skg::field<uint32_t>(ev, 0x18);
    void* ev_city = skg::field<void*>(ev, 0x20);
    void* ev_civ = skg::field<void*>(ev, 0x28);
    void* cur_planet = (m == modes::kSpace && a_ActivePlanet) ? skg::cdecl_call<void*>(a_ActivePlanet) : nullptr;
    if (!g_comm_watch.active || g_comm_watch.ev != ev) {
        void* civ_obj = nullptr;
        void* city_obj = nullptr;
        uint32_t city_pol = 0;
        if (m == modes::kCiv && type == 1) {
            // CreateCivCommEvent (0x00AEB1C0) never writes [ev+0x18] (it stays 0xFFFFFFFF from cCommEvent ctor);
            // resolve speaker from [ev+0x28] (cCivilization*) and/or [ev+0x20] (cCity*).
            if (ev_civ && game::listed(ev_civ, kCivNoun))
                civ_obj = ev_civ;
            else if (ev_civ && game::listed(ev_civ, kCityNoun))
                city_obj = ev_civ;

            if (ev_city && game::listed(ev_city, kCityNoun)) {
                city_obj = ev_city;
            } else if (!civ_obj && ev_city && game::listed(ev_city, kCivNoun)) {
                civ_obj = ev_city;
            }

            if (city_obj) {
                if (skg::readable(city_obj, kCityPol + 4))
                    city_pol = skg::field<uint32_t>(city_obj, kCityPol);
                if (!civ_obj && skg::readable(city_obj, kCityCiv + 4)) {
                    void* cc = skg::field<void*>(city_obj, kCityCiv);
                    if (cc && game::listed(cc, kCivNoun))
                        civ_obj = cc;
                }
                if (!civ_obj && city_pol != 0u && city_pol != 0xFFFFFFFFu && a_GetCivByPol) {
                    if (void* nm = game::noun_manager()) {
                        void* cc = skg::thiscall<void*>(a_GetCivByPol, nm, city_pol);
                        if (cc && game::listed(cc, kCivNoun))
                            civ_obj = cc;
                    }
                }
            }
            if (!civ_obj && !city_obj && pol != 0xFFFFFFFFu && pol != 0u && a_GetCivByPol) {
                if (void* nm = game::noun_manager()) {
                    void* cc = skg::thiscall<void*>(a_GetCivByPol, nm, pol);
                    if (cc && game::listed(cc, kCivNoun))
                        civ_obj = cc;
                }
            }
        }
        g_comm_watch = {true, ev, type, pol, civ_obj, city_obj, city_pol, cur_planet};
        return;
    }
    if (m == modes::kCiv && type == 1) {
        CivCommTargetState st{};
        st.has_civ = g_comm_watch.civ != nullptr;
        if (st.has_civ) {
            st.civ_listed = game::listed(g_comm_watch.civ, kCivNoun);
            st.civ_has_cities = st.civ_listed && civ_has_cities(g_comm_watch.civ);
        }
        st.has_city = g_comm_watch.city != nullptr;
        if (st.has_city) {
            st.city_listed = game::listed(g_comm_watch.city, kCityNoun);
            st.city_owner_changed = st.city_listed && g_comm_watch.city_pol != 0u &&
                                    skg::readable(g_comm_watch.city, kCityPol + 4) &&
                                    skg::field<uint32_t>(g_comm_watch.city, kCityPol) != g_comm_watch.city_pol;
        }
        if (should_close_civ_comm(st)) {
            const char* why = (st.has_civ && (!st.civ_listed || !st.civ_has_cities))
                                  ? "civ eliminated"
                                  : "speaking city changed owner/gone";
            defer_close_comm(ev, why, true);
        }
    } else if (m == modes::kSpace && type == 0) {
        void* ufo = local_player_ufo();
        bool ufo_dead = local_ufo_dead(ufo);
        bool planet_lost = g_comm_watch.start_planet && cur_planet != g_comm_watch.start_planet;
        void* sm = a_StarMgrGet ? skg::cdecl_call<void*>(a_StarMgrGet) : nullptr;
        void* emp = (sm && a_StarGetEmpire && pol != 0xFFFFFFFFu) ? skg::thiscall<void*>(a_StarGetEmpire, sm, (int)pol)
                                                                  : (void*)1;
        if (ufo_dead || planet_lost || !emp)
            defer_close_comm(ev, ufo_dead ? "UFO destroyed" : planet_lost ? "left planet" : "empire eliminated", true);
    }
}

void tick(double now) { check_live_overlays(now); }

void init(const SkHost* host, SkMod* mod)
{
    H = host;
    M = mod;
    if (!H || !M)
        return;
    a_TimeMgrGet = H->sym("Simulator::cGameTimeManager::Get");
    a_GetPauseCount = H->sym("Simulator::cGameTimeManager::GetPauseCount");
    a_PlannerInstance = H->sym("SporeCoop::Planner_Instance");
    a_CommMgrGet = H->sym("Simulator::cCommManager::Get");
    a_CommActive = H->sym("Simulator::cCommManager::IsCommScreenActive");
    a_CommClose = H->sym("SporeCoop::cCommManager_CloseCommScreen");
    a_GetCivByPol = H->sym("Simulator::cGameNounManager::GetCivilizationByPoliticalID");
    a_StarMgrGet = H->sym("Simulator::cStarManager::Get");
    a_StarGetEmpire = H->sym("Simulator::cStarManager::GetEmpire");
    a_ActivePlanet = H->sym("SporeCoop::Space_GetActivePlanet");
    a_PlayerUfoGet = H->sym("Simulator::cSimulatorPlayerUFO::Get");
    a_SpaceGamePtr = H->sym("Simulator::cSimulatorSpaceGame::ptr");
    a_MsgMgrGet = H->sym("App::IMessageManager::Get");
    a_CommReleaseSelected = H->rebase(kEp1CommReleaseSelectedVA);
    a_SpaceTradingDeactivate = H->rebase(kEp1SpaceTradingDeactivateVA);

    int ok = 0;
    if (a_GetPauseCount)
        ok += H->hook_create(M, (void*)a_GetPauseCount, (void*)&h_GetPauseCount, (void**)&o_GetPauseCount) == 0;
    if (uintptr_t a = H->sym("Simulator::cGameTimeManager::Pause"))
        ok += H->hook_create(M, (void*)a, (void*)&h_TimePause, (void**)&o_TimePause) == 0;
    if (uintptr_t a = H->sym("Simulator::cGameTimeManager::Resume"))
        ok += H->hook_create(M, (void*)a, (void*)&h_TimeResume, (void**)&o_TimeResume) == 0;
    if (uintptr_t a = H->sym("Simulator::cGameTimeManager::Toggle"))
        ok += H->hook_create(M, (void*)a, (void*)&h_TimeToggle, (void**)&o_TimeToggle) == 0;
    if (uintptr_t a = H->sym("SporeCoop::GameTimeManager_ClearAllPauses"))
        ok += H->hook_create(M, (void*)a, (void*)&h_ClearAllPauses, (void**)&o_ClearAllPauses) == 0;
    if (uintptr_t a = H->rebase(kEp1SetSpeedMultiplierVA); a && skg::readable((const void*)a, 13)) {
        // Verified retail EP1 0x00B323D0 prologue: push ebp; mov ebp,esp; and esp,-8; sub esp,0x10; push ebx; push esi; mov esi,ecx
        static const uint8_t kSig[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x10, 0x53, 0x56, 0x8B, 0xF1};
        if (std::memcmp((const void*)a, kSig, sizeof kSig) == 0)
            ok += H->hook_create(M, (void*)a, (void*)&h_SetSpeedMultiplier, (void**)&o_SetSpeedMultiplier) == 0;
    }
    if (uintptr_t a = H->sym("SporeCoop::GlobalUI_HandleMessage"))
        ok += H->hook_create(M, (void*)a, (void*)&h_GlobalUiMsg, (void**)&o_GlobalUiMsg) == 0;
    if (uintptr_t a = H->rebase(kEp1CityInputHandleMsgVA))
        ok += H->hook_create(M, (void*)a, (void*)&h_CityInputMsg, (void**)&o_CityInputMsg) == 0;
    if (uintptr_t a = H->sym("SporeCoop::Cell_SetPauseBit"))
        ok += H->hook_create(M, (void*)a, (void*)&h_CellSetPauseBit, (void**)&o_CellSetPauseBit) == 0;
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Enter"))
        ok += H->hook_create(M, (void*)a, (void*)&h_CommEdEnter, (void**)&o_CommEdEnter) == 0;
    if (uintptr_t a = H->sym("SporeCoop::CommunityEditor_Exit"))
        ok += H->hook_create(M, (void*)a, (void*)&h_CommEdExit, (void**)&o_CommEdExit) == 0;
    if (uintptr_t a = H->sym("SporeCoop::cCity_ShowSpecialtyBox"))
        ok += H->hook_create(M, (void*)a, (void*)&h_ShowSpecBox, (void**)&o_ShowSpecBox) == 0;
    if (uintptr_t a = H->sym("Simulator::cCity::DestroyBuilding"))
        ok += H->hook_create(M, (void*)a, (void*)&h_DestroyBuilding, (void**)&o_DestroyBuilding) == 0;
    if (uintptr_t a = H->sym("SporeCoop::City_RemoveTurret"))
        ok += H->hook_create(M, (void*)a, (void*)&h_RemoveTurret, (void**)&o_RemoveTurret) == 0;

    H->log(M, SK_INFO, "pause_guard: installed %d/14 multiplayer zero-pause & live overlay hooks (BUG-2034)", ok);
}

std::string status()
{
    char b[320];
    snprintf(b, sizeof b,
             "pause_guard: fix=%d active=%d suppressed_now=%d pauses=%u matched=%u toggles=%u cell=%u underflows=%u "
             "planner_closed=%u comm_closed=%u\n",
             (int)g_no_mp_pause_fix, (int)mp_session_active(), g_tracker.total_suppressed(),
             g_tracker.pauses_suppressed, g_tracker.resumes_matched, g_tracker.toggles_suppressed,
             g_tracker.cell_suppressed, g_tracker.underflows_prevented, g_planner_auto_closed, g_comm_auto_closed);
    return b;
}

} // namespace pause_guard

// Note: intentionally do NOT clear g_tracker.suppressed on session end, so an overlay that was opened
// while connected and closed AFTER disconnecting still matches its suppressed Pause without underflowing
// cGameTimeManager's signed refcount. Only clear CommWatch on session/world reset.
LIFECYCLE_STATE(
    "core.pause_guard", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        pause_guard::g_comm_watch = {};
        pause_guard::g_pending_planner_close = {};
        pause_guard::g_pending_comm_close = {};
    },
    []() -> size_t {
        return (pause_guard::g_comm_watch.active ? 1u : 0u) +
               (pause_guard::g_pending_planner_close.pending ? 1u : 0u) +
               (pause_guard::g_pending_comm_close.pending ? 1u : 0u);
    });
