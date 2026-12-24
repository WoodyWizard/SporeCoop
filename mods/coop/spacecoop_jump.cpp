#include "lifecycle.h"
#include "spacecoop.h"
#include "spacecoop_internal.h"
#include "call_guard.h"
#include "player_life.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "coop_ui.h"
#include "creations.h"
#include "game.h"
#include "i18n.h"
#include "modes.h"
#include "net/utf8.h"
#include "net/validate.h"
#include "own_world.h"
#include "pause_guard_rt.h"
#include "rivals.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_map.h"
#include "space_rivals.h"
#include "space_rivals_logic.h"
#include "squadron.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "settings.h"
#include "wire/space_core.h"
#include "wire/space_planets.h"

using skg::cdecl_call;
using skg::thiscall;
using skg::vcall;

namespace spacecoop {

// ---------------- jump ----------------
// travel_to() declared in spacecoop_internal.h.

// BUG-0072: the button of the co-op window shows the partner can_jump picks and presses jump(0xFF):
// both take the first partner with a known star that is not mine (the old jump(0xFF) took the first
// one with any known star, so a partner in my system made every press fail with 3 players), and
// the notice names that partner (it named player 0). `coop.space jumpfix 0`: the old pick (tests).
bool g_jump_fix = true;
COOP_FIX("space.jump", "BUG-0072", g_jump_fix, "space: Jump to picks a partner whose star is not mine, the notice names it");
// BUG-1562: in Space Rivals, Jump to only targets allied partners (Relation::Ally) and refuses Neutral/War rivals.
bool g_jump_ally_fix = true;
COOP_FIX("rivals.space_jump_ally", "BUG-1562", g_jump_ally_fix,
         "rivals: Space Jump to targets allied partners only and blocks jumping to Neutral or War rivals");

bool space_rivals_active() { return spaceext::rivals() || spacerivals::active(); }
bool partner_is_jump_ally(uint8_t me, uint8_t peer_id)
{
    if (!space_rivals_active())
        return true;
    if (spacerivals::active())
        return rivals::relation(me, peer_id) == rivals::Relation::Ally;
    return spaceext::relation(me, peer_id) == spaceext::Relation::Ally;
}

static bool pick_jump_target(uint8_t to, uint8_t& id, uint32_t& star, bool skip_mine, bool* blocked_rival = nullptr)
{
    std::vector<spacelogic::JumpPartner> v;
    const bool rivals_on = g_jump_ally_fix && space_rivals_active();
    const uint8_t me = C.sess ? C.sess->my_id() : 0;
    if (C.partners)
        for (auto& p : C.partners()) {
            uint32_t s = star_of(p.place);
            if (!s && g_last_star.count(p.id))
                s = g_last_star[p.id];
            bool allied = !rivals_on || partner_is_jump_ally(me, p.id);
            v.push_back({p.id, s, allied});
        }
    return spacelogic::pick_jump_target(v, star_of(C.my_place ? C.my_place() : 0), to, skip_mine, id, star, rivals_on,
                                        blocked_rival);
}

static bool g_jump_selected_fix = true;
COOP_FIX("space.jump_selected", "BUG-1945", g_jump_selected_fix, "space: offer Jump only for the selected reachable partner");

bool can_jump(std::string& to, uint8_t target)
{
    if (!in_space() || !connected() || !C.partners || (g_jump_selected_fix && g_down))
        return false;
    uint8_t id = 0;
    uint32_t star = 0;
    if (!pick_jump_target(g_jump_selected_fix ? target : 0xFF, id, star, true))
        return false;
    to = name(!g_jump_selected_fix && target != 0xFF ? target : id);
    return true;
}

std::string jump(uint8_t to)
{
    if (!in_space())
        return "not in space";
    if (g_down)
        return "the ship is disabled";
    uint8_t id = to;
    uint32_t star = 0;
    bool blocked_rival = false;
    // a chosen partner in my system is still found (and refused below); "any partner" skips them
    if (!pick_jump_target(to, id, star, to == 0xFF && g_jump_fix, &blocked_rival) && to == 0xFF && g_jump_fix) {
        bool blocked2 = false;
        pick_jump_target(to, id, star, false, &blocked2);
        blocked_rival = blocked_rival || blocked2;
    }
    if (!star) {
        if (blocked_rival) {
            g_jump_rivals_blocked++;
            return "cannot jump to a rival (allies only in Rivals mode)";
        }
        return "the partner's star is not known (in the galaxy view?)";
    }
    if (star == star_of(C.my_place ? C.my_place() : 0))
        return "already in the partner's system";
    std::string e = travel_to(star);
    if (e.empty() && C.notice) {
        char b[200];
        snprintf(b, sizeof b, i18n::tr("jumped to %s's star system"),
                 name(g_jump_fix ? id : (to == 0xFF ? 0 : to)).c_str());
        C.notice(b);
    }
    return e;
}

std::string travel(uint32_t star)
{
    if (!in_space())
        return "not in space";
    if (g_down)
        return "the ship is disabled";
    if (star == star_of(C.my_place ? C.my_place() : 0))
        return "already there";
    return travel_to(star);
}
// BUG-1490 (audit SPC-16): two ways to jump went past the disabled check of jump() / travel(): travel_to_star (the
// in-system step of the finale's "Fly to", which runs up to 30 s after its own check) and `jumpto` (the "Jump there"
// button of a co-op contract's row, space_contracts.cpp jump_to): a disabled ship escaped its rescue window by a jump.
// Now both refuse while the ship is disabled (`jumpto ... force` still jumps: tests). `coop.fix space.down_no_jump off`:
// 0.7.16.1.
bool g_down_jump_fix = true;
COOP_FIX("space.down_no_jump", "BUG-1490", g_down_jump_fix,
         "space: a disabled ship can not jump away by a contract's Jump there button or the finale's Fly to");
uint32_t g_down_jumps_refused;
std::string travel_to_star(uint32_t star)
{
    if (!in_space())
        return "not in space";
    if (g_down && g_down_jump_fix) {
        g_down_jumps_refused++;
        return "the ship is disabled";
    }
    return travel_to(star);
}

// P2-07: Verified in TravelToStarCharge (EP1 0x0100205F..0x01002068): checks
// cGameTimeManager::Get() +0x48 bit 0 (pauseBits & 1) and aborts without deducting -cost.
static bool is_game_paused()
{
    static uintptr_t time_mgr = H->sym("Simulator::cGameTimeManager::Get");
    if (!time_mgr)
        return false;
    void* tm = cdecl_call<void*>(time_mgr);
    return tm && skg::readable(tm, 0x4C) && (F<uint8_t>(tm, 0x48) & 1u) != 0;
}

// Pass 2 (#303 #9): Under pause_guard, tm+0x48 bit 0 is 0 while Colony Planner, Space Comm screen,
// or a native modal is open. Refuse scripted galaxy/star jumps while such UI is open.
static bool is_transit_ui_blocked()
{
    static uintptr_t comm_active = H->sym("Simulator::cCommManager::IsCommScreenActive");
    bool comm = false;
    if (a_CommMgrGet && comm_active) {
        void* cm = cdecl_call<void*>(a_CommMgrGet);
        comm = cm && skg::readable(cm, 0x24) && thiscall<bool>(comm_active, cm);
    }
    return spacelogic::space_transit_ui_blocked(pause_guard::any_planner_open(), comm, coop_ui::game_modal_up());
}

// BUG-0063: a click on a partner flying in the galaxy view teleports the ship next to it
// (SpaceTeleportTo); it went past the disabled check and spent energy (TravelToStar; with none
// left it damages the ship). The same guards and energy refund as travel_to.
// P2-07: Also guard on !paused and rec != active_rec so SpaceTeleportTo never pre-credits free
// Sporebucks when TravelToStarCharge aborts early.
std::string teleport_in_galaxy(uint32_t star)
{
    static uintptr_t teleport = H->sym("Simulator::SpaceTeleportTo"),
                     active_rec = H->sym("Simulator::GetActiveStarRecord");
    if (!in_space())
        return "not in space";
    if (g_down)
        return "the ship is disabled";
    if (is_transit_ui_blocked())
        return "close planner or dialog first";
    if (!teleport || !a_Context || !active_rec)
        return "symbols missing";
    void* u = my_ufo();
    if ((u && F<uint32_t>(u, kCinematic)) || cinematic_playing())
        return "a cinematic is playing";
    if (!u || cdecl_call<int>(a_Context) != 2)
        return "not in the galaxy view";
    void* rec = star_record(star);
    if (!rec)
        return "no star record";
    auto pre = spacelogic::check_teleport_preflight(is_game_paused(), rec == cdecl_call<void*>(active_rec));
    if (pre == spacelogic::TeleportPreflight::Paused)
        return "the game is paused";
    if (pre == spacelogic::TeleportPreflight::SameStar)
        return "already at that star";
    float energy = F<float>(u, 0x7F4);
    F<float>(u, 0x7F4) = std::max(energy, F<float>(u, 0x7F8));
    cdecl_call<void>(teleport, rec);
    F<float>(u, 0x7F4) = energy;
    g_jumps++;
    return "";
}

// cStarManager::GetStarRecord faults on an id that is not a star of this galaxy (seen with id 1,
// 2026-10-23: GetStarRecord+0x32): look the record up in its table (+0xC8, 20-byte sectors whose
// first dword is the record array, StarID = sector << 12 | index) and check the record's own id.
// BUG-0092: the index is checked against the sector's end (+4) before the array is read; an id from
// the network may name an index past it (`coop.space starfix 0`: the old read, for the tests).
bool g_star_fix = true;
COOP_FIX_UNSAFE("space.star", "BUG-0092", g_star_fix, "space: a star id's index is checked against its table");
uint32_t g_star_oob; // lookups whose index was past the sector's end (read or refused)
uint32_t g_star_oob_read; // ... and read anyway (the old path)
void* star_record(uint32_t id)
{
    if (!id || id == 0xFFFFFFFFu || !a_StarMgr)
        return nullptr;
    void* sm = cdecl_call<void*>(a_StarMgr);
    if (!sm || IsBadReadPtr((uint8_t*)sm + 0xC8, 8))
        return nullptr;
    uint8_t* b = F<uint8_t*>(sm, 0xC8);
    uint8_t* e = F<uint8_t*>(sm, 0xCC);
    uint32_t sec = id >> 12, idx = id & 0xFFF;
    if (!b || e < b || sec >= (uint32_t)((e - b) / 20) || IsBadReadPtr(b + sec * 20, 8))
        return nullptr;
    void** arr = F<void**>(b + sec * 20, 0);
    void** arr_end = F<void**>(b + sec * 20, 4);
    if (!arr)
        return nullptr;
    if (arr_end <= arr || idx >= (uint32_t)(arr_end - arr)) {
        g_star_oob++;
        if (g_star_fix)
            return nullptr;
        g_star_oob_read++;
    }
    if (IsBadReadPtr(arr + idx, 4))
        return nullptr;
    void* r = arr[idx];
    if (!r || IsBadReadPtr(r, 0x74) || F<uint32_t>(r, 0x70) != id)
        return nullptr;
    return r;
}

// coop.space jumpto <star> [force] [old]: "old" = the 0.6 jump (TravelToStarSystem), for comparisons
bool g_jump_old;

// The jump passes through the galaxy view for a moment. SystemToGalaxy posts 0x5E37A3B, whose handler
// 0xFDABE0 shows what belongs to the player's first look at the galaxy (in the tutorial the caption
// SPG_EnteredGalaxy_201 about the beacon, which waits for OK and then blocks the next jump, also in a
// save without the interstellar drive; hints). The player does not see that galaxy view: skip the
// handler once, right after the jump; a later real zoom-out shows it as usual.
// GalaxyEntered_t declared in spacecoop_internal.h.
GalaxyEntered_t o_GalaxyEntered;
static double g_galaxy_pass_until;
uint32_t g_galaxy_msgs_skipped;
void __fastcall h_GalaxyEntered(void* self, void*)
{
    if (H->time_seconds() < g_galaxy_pass_until) {
        g_galaxy_pass_until = 0;
        g_galaxy_msgs_skipped++;
        return;
    }
    o_GalaxyEntered(self);
}

std::string travel_to(uint32_t star, bool force)
{
    static uintptr_t to_galaxy = H->sym("SporeCoop::cAppModeSpace_SystemToGalaxy"),
                     teleport = H->sym("Simulator::SpaceTeleportTo"),
                     active_rec = H->sym("Simulator::GetActiveStarRecord");
    if (!a_ModeSpace || !a_EnterSystem || !a_LeavePlanet || !a_Context || !a_StarMgr || !a_GetStarRecord ||
        !to_galaxy || !teleport || !active_rec)
        return "symbols missing";
    // P2-07: Never call SpaceTeleportTo while paused (TravelToStarCharge aborts on pauseBits & 1
    // after SpaceTeleportTo has already pre-credited +GetTravelCharge() Sporebucks).
    if (is_game_paused())
        return "the game is paused";
    if (is_transit_ui_blocked())
        return "close planner or dialog first";
    void* u = my_ufo();
    // leaving the planet while the respawn caption still plays destroys the planet object its end
    // handler uses: the next cinematic end faults and the ship is never respawned (docs/re/space.md 7.2)
    if (((u && F<uint32_t>(u, kCinematic)) || cinematic_playing()) && !force)
        return "a cinematic is playing";
    void* mode = *(void**)a_ModeSpace;
    int ctx = cdecl_call<int>(a_Context);
    void* rec = star_record(star);
    if (!rec)
        return "no such star";
    if (!mode || ctx < 0 || !u)
        return "can't travel now";
    if (rec == cdecl_call<void*>(active_rec)) {
        if (ctx != 2)
            return "already in that system";
        thiscall<void>(a_EnterSystem, mode); // the galaxy view at that very star: just go in
        g_jumps++;
        return "";
    }
    // the player's own way (docs/re/space.md 7.3): planet -> system -> galaxy view, a free instant
    // flight to the star (the space -flyto cheat), then into its system
    if (ctx == 0) {
        void* planet = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        if (planet && a_PlanetCleanup && a_PlanetCleanupMgr && *(void**)a_PlanetCleanupMgr)
            thiscall<void>(a_PlanetCleanup, *(void**)a_PlanetCleanupMgr, planet);
        thiscall<void>(a_LeavePlanet, mode, 0);
        ctx = cdecl_call<int>(a_Context);
    }
    if (g_jump_old) {
        if (ctx == 2)
            thiscall<void>(a_EnterSystem, mode);
        thiscall<void>(a_TravelSystem, mode, rec, 1);
        g_jumps++;
        return "";
    }
    if (ctx == 1) {
        if (o_GalaxyEntered)
            g_galaxy_pass_until = H->time_seconds() + 5;
        thiscall<void>(to_galaxy, mode);
        ctx = cdecl_call<int>(a_Context);
    }
    if (ctx != 2) {
        g_galaxy_pass_until = 0; // BUG-0095: no galaxy pass, so no skip left for the player's own zoom-out
        return "can't reach the galaxy view";
    }
    // P2-07: Re-verify pause state and target star immediately before SpaceTeleportTo in case
    // LeavePlanet / SystemToGalaxy triggered a pause gate.
    if (is_transit_ui_blocked()) {
        g_galaxy_pass_until = 0;
        return "close planner or dialog first";
    }
    auto pre = spacelogic::check_teleport_preflight(is_game_paused(), rec == cdecl_call<void*>(active_rec));
    if (pre == spacelogic::TeleportPreflight::Paused) {
        g_galaxy_pass_until = 0;
        return "the game is paused";
    }
    if (pre == spacelogic::TeleportPreflight::SameStar) {
        thiscall<void>(a_EnterSystem, mode);
        g_jumps++;
        return "";
    }
    // the flight costs energy (cSimulatorPlayerUFO::TravelToStar; with none left it damages the
    // ship): the co-op jump is free, so the energy is put back afterwards
    float energy = F<float>(u, 0x7F4);
    F<float>(u, 0x7F4) = std::max(energy, F<float>(u, 0x7F8));
    cdecl_call<void>(teleport, rec); // refunds the money, TravelToStar, snaps to the star
    F<float>(u, 0x7F4) = energy;
    bool there = cdecl_call<void*>(active_rec) == rec;
    thiscall<void>(a_EnterSystem, mode); // the target's system, or back into the old one
    if (!there)
        return "the flight was refused";
    g_jumps++;
    return "";
}



} // namespace spacecoop
