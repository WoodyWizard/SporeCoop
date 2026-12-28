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

unsigned g_disable_off = 0; // space.disable off: a lethal hit next to a partner destroyed the ship
double g_down_until, g_repair_t, g_last_down;
bool g_down_fresh; // fresh: disabled since the last down_tick (BUG-0147)
bool g_helper_fix = true;   // coop.space helperfix 0: any partner here rescues, also a disabled or frozen one (BUG-0131)
bool g_repair_fix = true;   // coop.space repairfix 0: the old head start of up to 0.5 s (tests)
COOP_FIX("space.helper", "BUG-0131", g_helper_fix, "space: a disabled or frozen partner does not count as a rescuer");
COOP_FIX("space.repair", "BUG-0147", g_repair_fix, "space: a new disable starts its repair from 0");
// BUG-0257: the 60 s between two disables belong to the Space world they happened in: a load (a
// warm test reset, a rejoin that loads the host's world) starts a new game where the first lethal
// hit disables again. Off: the time of the last disable counts across loads (before).
static uint32_t g_last_down_epoch;
static bool g_down_epoch_fix = true;
COOP_FIX("space.down_epoch", "BUG-0257", g_down_epoch_fix, "space: the 60 s between two disables end with a load of the Space world");

// BUG-0228, BUG-0229: the ship the disabled state was set on, with its object serial and the Space
// world it lived in (spaceext::world_epoch). The invincible byte is cleared on that ship only, at
// once in Space or owed until the first Space frame back in the same world (an editor, an
// adventure, a session end outside Space); a trip to an editor pauses the 20 s, another world
// (a load, the galaxy menu) ends the state without a death.
// DownShip struct in spacecoop_internal.h.
DownShip g_down_ship;
static net::Vec3 g_down_pos{};
bool g_down_has_pos = false;
bool g_invincible_owed;
static bool g_down_clear_fix = true; // off: clear only when in Space at the moment the state ends (0.7.3.0)
static bool g_down_world_fix = true; // off: the 20 s run on outside Space, the first Space frame decides
COOP_FIX("space.down_clear", "BUG-0228", g_down_clear_fix,
         "space: the disabled ship's invincibility is cleared on the first Space frame back when the state ended outside Space");
COOP_FIX("space.down_world", "BUG-0229", g_down_world_fix,
         "space: a disabled state pauses in an editor / adventure and ends without a death in another Space world");
uint32_t g_down_world_ends, g_down_owed_cleared, g_down_owed_dropped;
// BUG-0836: down_tick set the invincible byte every frame on the current own ship, not on the one the state was set
// on (g_down_ship): a new ship object in the same world (a trip that rebuilds the player's UFO) got the byte, and the
// end cleared only g_down_ship's, so the new ship stayed invincible until the next load. Now the byte is written only
// on the recorded ship (or on any while no ship was recorded), and an end of the state that is not on the recorded
// ship clears it on the current own ship too. `coop.fix space.down_ship_only off`: as 0.7.12.
static bool g_down_ship_only_fix = true;
COOP_FIX("space.down_ship_only", "BUG-0836", g_down_ship_only_fix,
         "space: the disabled state's invincibility is set and cleared on the ship it was set on, not on a new ship");
uint32_t g_down_other_ship, g_down_other_cleared;
bool g_rescue_button_fix = true;
COOP_FIX("space.rescue_button", "BUG-1959", g_rescue_button_fix, "space: hide expired rescue actions and stop them in Rivals");

// ---------------- rescue ----------------
static void* my_combatant() { void* u = my_ufo(); return u ? (uint8_t*)u + kCombat : nullptr; }

bool disabled() { return g_down; }

int disable_cooldown_seconds()
{
    if (!H || !in_space() || g_down || !coop_bonuses_allowed() || !settings::on(settings::kSpaceDisable))
        return 0;
    if (g_last_down <= 0.0)
        return 0;
    if (g_down_epoch_fix && g_last_down_epoch != spaceext::world_epoch())
        return 0;
    double rem = 60.0 - (H->time_seconds() - g_last_down);
    return rem > 0.0 ? (int)std::ceil(rem) : 0;
}

// BUG-0228 / BUG-1995: the recorded disabled ship is the player's live ship of this Space world
static bool down_ship_here()
{
    void* u = g_down_ship.ref.p;
    return u && in_space() && u == my_ufo() && g_down_ship.epoch == spaceext::world_epoch() && game::ufo_listed(u) &&
           game::alive(g_down_ship.ref);
}

void note_down_ship(void* u)
{
    game::LiveRef ref = (u && game::ufo_listed(u)) ? game::live_ref(u, spacelogic::kUfoNoun) : game::LiveRef{};
    g_down_ship = {ref, spaceext::world_epoch()};
    g_invincible_owed = false;
}

float filter_own_damage(void* ufo, float dmg, int type)
{
    if (!in_space() || !connected() || ufo != my_ufo() || type == 10)
        return dmg;
    if (g_down)
        return 0.f;
    float hp = F<float>(ufo, kHp);
    double now = H->time_seconds();
    // (a ship whose HP got to 1 or less through small hits is disabled too: `hp <= 1` used to let
    // the next hit kill it next to the partner, play_space.py 2026-10-23)
    bool cooling = now - g_last_down < 60 && (!g_down_epoch_fix || g_last_down_epoch == spaceext::world_epoch());
    if (hp - dmg >= 1.f || F<int>(ufo, kState) == 2 || cooling)
        return dmg;
    if (!coop_bonuses_allowed())
        return dmg; // GD-20: no co-op rescue in Space Rivals
    auto here = helpers_here();
    if (here.empty())
        return dmg; // nobody can help: the native death
    if (!settings::on(settings::kSpaceDisable)) { // F3 (BUG-0768): space.disable off: destroyed as in a solo game
        g_disable_off++;
        return dmg;
    }
    // disabled instead of destroyed: HP stays at 1, no more damage, no shooting
    // GD-46: 60s cooldown starts on end_down(true) (rescue completion), not start of down.
    g_down = true;
    g_down_until = now + kDownTime;
    g_down_pos = ufo_pos(ufo);
    g_down_has_pos = true;
    note_down_ship(ufo);
    g_repair_t = 0; // invincible from the next frame on (down_tick): this hit still shows
    g_down_fresh = g_repair_fix;
    net::Writer w;
    wire::space_core::Down{1, (uint8_t)kDownTime}.write(w);
    send(K_DOWN, w);
    if (C.notice)
        C.notice(i18n::tr("your ship is disabled: a partner can repair it by flying close (20 s)"));
    return std::max(0.f, hp - 1.f);
}

// Pass 2 (#303 P2 #3): Defer end_down(false) StartPlayerDeathSequence and end_down(true) AddHealth
// out of Present() via run_outside_frame with a cinematic_playing() guard and world-epoch check.
static bool g_down_end_queued = false;
static bool g_down_death_pending = false;
static bool g_down_end_rescued = false;
static uint32_t g_down_end_epoch = 0;

static bool rescue_ui_blocked();

static void run_deferred_down_end(void*)
{
    g_down_end_queued = false;
    if (g_down || (!g_down_end_rescued && !g_down_death_pending))
        return; // superseded or cancelled at session end
    const bool rescued = g_down_end_rescued;
    g_down_end_rescued = false;
    if (!in_space() || spaceext::world_epoch() != g_down_end_epoch) {
        // Pass 3 (SGA-28): Preserve owed invincibility clear if Space exited before deferred rescue ran.
        clear_down_invincible();
        return;
    }
    void* u = my_ufo();
    if (!u || !game::ufo_listed(u) || !skg::readable(u, kInvincible + 4)) {
        clear_down_invincible();
        return;
    }
    using spacelogic::DownAction;
    const bool blocked = !rescued && (cinematic_playing() || rescue_ui_blocked());
    // The player's UFO can be rebuilt in the same save while a cinematic holds this task.
    const auto action = spacelogic::resolve_down_end(rescued, g_down_death_pending, connected(), blocked,
                                                     down_ship_here(), g_down_world_fix);
    if (action == DownAction::Repair) {
        g_down_death_pending = false;
        g_down_ship = {};
        g_invincible_owed = false;
        F<uint8_t>(u, kInvincible) = 0;
        if (a_AddHealth)
            thiscall<void>(a_AddHealth, (uint8_t*)u + kCombat, F<float>(u, kMaxHp) * 0.5f);
        return;
    }
    if (action == DownAction::Cancel) {
        g_down_death_pending = false;
        clear_down_invincible();
        return;
    }
    if (action == DownAction::Wait) {
        // Pass 3 (SGA-28): Wait for both active cinematics and planner/comm/modal UI before a_Destroyed.
        g_down_death_pending = true;
        return;
    }
    g_down_death_pending = false;
    g_down_ship = {};
    g_invincible_owed = false;
    F<uint8_t>(u, kInvincible) = 0;
    if (a_SetHealth)
        thiscall<void>(a_SetHealth, (uint8_t*)u + kCombat, 0.f);
    F<int>(u, kState) = 2;
    if (a_Destroyed)
        thiscall<void>(a_Destroyed, u);
}

static void end_down(bool rescued)
{
    void* u = my_ufo();
    g_down = false;
    g_down_has_pos = false;
    net::Writer w;
    wire::space_core::Down{(uint8_t)(rescued ? 2 : 3), 0}.write(w);
    send(K_DOWN, w);
    g_invincible_owed = false;
    // Preserve the identity captured by filter_own_damage through the deferred native call.
    if (u && (!g_down_world_fix || !g_down_ship.ref))
        note_down_ship(u);
    if (rescued && H) {
        g_last_down = H->time_seconds(); // GD-46: start 60s cooldown when rescue completes
        g_last_down_epoch = spaceext::world_epoch();
    }
    if (!u)
        return;
    if (rescued) {
        g_rescues++;
        if (C.notice)
            C.notice(i18n::tr("your ship is repaired"));
    } else {
        g_lost++;
    }
    g_down_end_rescued = rescued;
    g_down_end_epoch = spaceext::world_epoch();
    g_down_death_pending = !rescued;
    if (!g_down_end_queued && H) {
        g_down_end_queued = true;
        H->run_outside_frame(run_deferred_down_end, nullptr);
    }
}

void cancel_down_end_on_session_end()
{
    if (!g_down_death_pending && !g_down_end_rescued)
        return;
    g_down_end_rescued = false;
    g_down_death_pending = false;
    clear_down_invincible();
}

// BUG-0098: the rescue ends outside Space too (left the stage, a load, the session ended): the
// singleton's ship pointer may be freed then. Clear the invincible byte only on the live own ship;
// a new ship starts without it anyway.
// BUG-0228: and only on the ship the state was set on (same pointer, serial and Space world), at
// once in Space, else owed until the first Space frame back (down_owed_tick): in an editor or an
// adventure the ship lives on with the byte at 1.
void clear_down_invincible()
{
    g_down_death_pending = false;
    if (!g_down_clear_fix) {
        void* u = my_ufo();
        if (u && in_space() && game::ufo_listed(u) && game::object_alive(u))
            F<uint8_t>(u, kInvincible) = 0;
        return;
    }
    if (down_ship_here() && !cinematic_playing()) {
        F<uint8_t>(g_down_ship.ref.p, kInvincible) = 0;
        g_invincible_owed = false;
        g_down_ship = {};
        return;
    }
    g_invincible_owed = (bool)g_down_ship.ref;
}

// BUG-0228: an owed clear, at the top of the frame (also after the session ended)
void down_owed_tick()
{
    if (!g_invincible_owed || g_down || !in_space())
        return;
    if (g_down_ship.epoch != spaceext::world_epoch() || !game::ufo_listed(g_down_ship.ref.p) ||
        !game::alive(g_down_ship.ref)) {
        g_invincible_owed = false; // another world or the ship is gone: a new ship starts without the byte
        g_down_ship = {};
        g_down_owed_dropped++;
        return;
    }
    if (g_down_ship.ref.p != my_ufo() || cinematic_playing())
        return; // not the player's ship yet / a cinematic may hold the byte: next frame
    F<uint8_t>(g_down_ship.ref.p, kInvincible) = 0;
    g_invincible_owed = false;
    g_down_ship = {};
    g_down_owed_cleared++;
    H->log(M, SK_INFO, "space: the disabled state ended outside Space: the ship's invincibility cleared on return");
}

// BUG-0229: while disabled, every frame (before the early return of tick): another Space world
// ends the state without a death; outside Space in the same world (an editor, an adventure) the
// 20 s stand still
void down_world_tick(double now)
{
    static double last = now;
    double dt = std::min(0.5, std::max(0.0, now - last));
    last = now;
    if (g_down_death_pending) {
        if (!connected() || !in_space() || spaceext::world_epoch() != g_down_end_epoch) {
            g_down_death_pending = false;
            clear_down_invincible();
        } else if (!cinematic_playing() && !rescue_ui_blocked() && !g_down_end_queued && H) {
            g_down_end_rescued = false;
            g_down_end_queued = true;
            H->run_outside_frame(run_deferred_down_end, nullptr);
        }
    }
    if (!g_down || !g_down_world_fix)
        return;
    if (g_down_ship.epoch != spaceext::world_epoch()) {
        g_down = false;
        g_down_has_pos = false;
        g_down_world_ends++;
        H->log(M, SK_INFO, "space: the disabled state ended without a death: another Space world (epoch %u -> %u)",
               g_down_ship.epoch, spaceext::world_epoch());
        clear_down_invincible();
        return;
    }
    if (!in_space())
        g_down_until += dt;
}

void down_tick(double now)
{
    if (!g_down)
        return;
    void* u = my_ufo();
    if (!u || !in_space() || !connected()) {
        g_down = false;
        g_down_has_pos = false;
        clear_down_invincible();
        return;
    }
    if (!g_down_ship_only_fix || !g_down_ship.ref || down_ship_here())
        F<uint8_t>(u, kInvincible) = 1;
    else
        g_down_other_ship++; // BUG-0836: another ship than the disabled one: not made invincible
    // GD-46 (BUG-1814): Slow/damp disabled ship velocity so disabled ships are not mobile invincible aggro sponges.
    if (down_ship_here() && !cinematic_playing()) {
        if (skg::readable(u, kDest + 12)) {
            auto& nv = F<float[3]>(u, kNextVel);
            nv[0] = nv[1] = nv[2] = 0.0f;
            F<uint8_t>(u, kAtDest) = 1;
        }
        if (g_down_has_pos) {
            net::Vec3 cur = ufo_pos(u);
            if (net::finite3(&cur.x) && net::finite3(&g_down_pos.x)) {
                float prev_a[3] = {g_down_pos.x, g_down_pos.y, g_down_pos.z};
                float cur_a[3] = {cur.x, cur.y, cur.z};
                float dp[3] = {};
                spacelogic::damp_disabled_ship_pos(prev_a, cur_a, dp);
                g_down_pos = {dp[0], dp[1], dp[2]};
                if (skg::readable(u, kDest + 12)) {
                    F<float>(u, kDest) = dp[0];
                    F<float>(u, kDest + 4) = dp[1];
                    F<float>(u, kDest + 8) = dp[2];
                }
                if (skg::readable(u, kLoco + 4)) {
                    void* vt = *(void**)((uint8_t*)u + kLoco);
                    if (vt && skg::readable(vt, 0x40))
                        vcall<void>((uint8_t*)u + kLoco, 0x38 / 4, (const float*)dp);
                }
            }
        }
    }
    bool close_by = false;
    for (auto& p : helpers_here())
        if (repair_distance(p.pos, ufo_pos(u)) < g_repair_dist)
            close_by = true;
    static double last = now;
    if (g_down_fresh) { // BUG-0147: the first step of a new disable is 0, not up to 0.5 s from the last one
        g_down_fresh = false;
        last = now;
    }
    double dt = std::min(0.5, now - last);
    last = now;
    g_repair_t = close_by ? g_repair_t + dt : std::max(0.0, g_repair_t - dt);
    const bool repaired = g_repair_t >= kRepairHold;
    if (repaired || now > g_down_until) {
        if (g_down_world_fix && g_down_ship.ref && !down_ship_here()) {
            // BUG-0229: not the ship the state was set on (another world, a new ship): no death
            g_down = false;
            g_down_world_ends++;
            H->log(M, SK_INFO, "space: the disabled state ended without a death: not the ship it was set on");
            clear_down_invincible();
            if (g_down_ship_only_fix && F<uint8_t>(u, kInvincible) && !cinematic_playing()) { // BUG-0836
                F<uint8_t>(u, kInvincible) = 0;
                g_down_other_cleared++;
            }
            return;
        }
        end_down(repaired);
    }
}

// Verified EP1 VA (SporebinEP1/SporeApp.exe dc04aee5, rebased into a_UFOExitToSpace via H->rebase in spacecoop::init):
// cSPGameDataUFO::OnMessage = 0x00C3B6C0 (this = ufo + 0x5E8) checks [esi+0x208] (ufo+0x7F0 kCinematic) != 0,
// checks SpaceGameGet()->HasBits() (0x01002A70 -> 0x00B18D80, [sg+0x50] != 0), then calls 0x00C38440 with
// ecx = esi - 0x5E8 (cSPGameDataUFO*).
// cSPGameDataUFO::ExitToSpace = 0x00C38440 (thiscall void(cSPGameDataUFO*), plain ret at 0x00C38656;
// prologue bytes 83 EC 10 53 55 56 8B D9 57; null-checks [ebx+0x7F0] at 0x00C385FC..0x00C38611, resets
// [ebx+0x53C] = 0, restores max HP via 0x00F92480 and energy [ebx+0x7F4] = [ebx+0x7F8]).

// A destroyed ship waits for the end of its death cinematic (UFO message handler 0x00C3B6C0 ->
// ExitToSpace 0x00C38440). If that cinematic is gone but the ship is still dead with kCinematic != 0,
// post the handler's own retry message 0x67B2A95.
// BUG-1618 / P0-16: when kCinematic (ufo+0x7F0) == 0, cSPGameDataUFO::OnMessage unconditionally drops
// 0x67B2A95 (0x00C3B6D5 cmp dword ptr [esi+0x208], 0; je 0xC3B718), leaving the player softlocked dead
// (PLAYTEST-026). In that case, invoke cSPGameDataUFO::ExitToSpace (a_UFOExitToSpace) directly on the main loop.
static bool g_dead_respawn_fix = true;
COOP_FIX("space.dead_no_cinematic_respawn", "BUG-1618", g_dead_respawn_fix,
         "space: invoke ExitToSpace directly if the ship stays dead (hp<=0 or state=2) with no cinematic (kCinematic==0)");
static bool g_exit_to_space_queued = false;

static bool rescue_ui_blocked()
{
    static uintptr_t comm_active = H ? H->sym("Simulator::cCommManager::IsCommScreenActive") : 0;
    bool comm = false;
    if (a_CommMgrGet && comm_active) {
        void* cm = cdecl_call<void*>(a_CommMgrGet);
        comm = cm && skg::readable(cm, 0x24) && thiscall<bool>(comm_active, cm);
    }
    return spacelogic::space_transit_ui_blocked(pause_guard::any_planner_open(), comm, coop_ui::game_modal_up());
}

static void run_direct_exit_to_space(void*)
{
    g_exit_to_space_queued = false;
    if (!g_dead_respawn_fix || !a_UFOExitToSpace || !in_space() || cinematic_playing() || g_down ||
        rescue_ui_blocked())
        return;
    void* u = my_ufo();
    if (!u || !game::ufo_listed(u) || !skg::readable(u, kCinematic + 4))
        return;
    int st = F<int>(u, kState);
    uint32_t cin = F<uint32_t>(u, kCinematic);
    float hp = F<float>(u, kHp);
    float max_hp = F<float>(u, kMaxHp);
    if (spacelogic::choose_respawn_recovery(g_dead_respawn_fix, g_down, st, cin, hp, max_hp) !=
        spacelogic::RespawnRecoveryAction::DirectExitToSpace)
        return;
    // Match cSPGameDataUFO::OnMessage's HasBits() guard (0x00C3B6E5 -> 0x00B18D80: [sg+0x50] != 0)
    // and ensure SpaceGame, active star record, and player empire are live before ExitToSpace.
    void* sg = (a_SpaceGame && skg::readable((void*)a_SpaceGame, 4)) ? *(void**)a_SpaceGame : nullptr;
    if (!sg || !skg::readable(sg, 0x54) || F<uint32_t>(sg, 0x50) != 0u)
        return;
    void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
    void* star = a_ActiveStarRec ? cdecl_call<void*>(a_ActiveStarRec) : nullptr;
    if (!emp || !star)
        return;
    if (st != 2)
        F<int>(u, kState) = 2;
    H->log(M, SK_WARN,
           "space: the ship is destroyed (state=%d hp=%.0f/%.0f cin=0) with no death cinematic: invoking ExitToSpace (0x%08X)",
           st, hp, max_hp, (unsigned)a_UFOExitToSpace);
    thiscall<void>(a_UFOExitToSpace, u);
    g_respawns_forced++;
}

void respawn_tick(double now)
{
    static double stuck_since;
    void* u = my_ufo();
    if (!u || cinematic_playing() || rescue_ui_blocked()) {
        stuck_since = 0;
        return;
    }
    int st = F<int>(u, kState);
    uint32_t cin = F<uint32_t>(u, kCinematic);
    float hp = F<float>(u, kHp);
    float max_hp = F<float>(u, kMaxHp);
    auto action = spacelogic::choose_respawn_recovery(g_dead_respawn_fix, g_down, st, cin, hp, max_hp);
    if (action == spacelogic::RespawnRecoveryAction::None) {
        stuck_since = 0;
        return;
    }
    if (!stuck_since)
        stuck_since = now;
    if (now - stuck_since < 5)
        return;
    stuck_since = now; // once per 5 s until the ship is back
    if (action == spacelogic::RespawnRecoveryAction::DirectExitToSpace) {
        if (!g_exit_to_space_queued && H) {
            g_exit_to_space_queued = true;
            H->run_outside_frame(run_direct_exit_to_space, nullptr);
        }
        return;
    }
    if (!a_MessageMgr)
        return;
    H->log(M, SK_WARN, "space: the ship is destroyed (state=%d hp=%.0f/%.0f cin=%08X) with no death cinematic: respawn (msg 0x67B2A95)",
           st, hp, max_hp, cin);
    if (void* mm = cdecl_call<void*>(a_MessageMgr))
        vcall<void>(mm, 0x18 / 4, 0x67B2A95u, (void*)nullptr, (void*)nullptr, 0); // MessagePost
    g_respawns_forced++;
}


static std::vector<spaceext::Row> squad_rows()
{
    std::vector<spaceext::Row> v;
    if (!in_space() || !connected() || !C.partners || (g_rescue_button_fix && !coop_bonuses_allowed()))
        return v;
    uint32_t here = star_of(C.my_place ? C.my_place() : 0);
    for (auto& p : C.partners()) {
        uint32_t s = star_of(p.place);
        bool known = s || g_last_star.count(p.id);
        if (!s && known)
            s = g_last_star[p.id];
        spaceext::Row r;
        auto down = g_partner_down.find(p.id);
        if (down == g_partner_down.end())
            continue; // where the partner is: the row of space_map.cpp
        if (s && s == here)
            r.text = p.name + spaceext::tr(": in your system");
        else if (!p.place)
            r.text = p.name + spaceext::tr(": in the galaxy view");
        else
            r.text = p.name + spaceext::tr(": in another star system");
        r.text += spaceext::tr(" - ship disabled!");
        r.color = 0xFFFF6040;
        if (s && s != here && (!g_jump_ally_fix || !space_rivals_active() || partner_is_jump_ally(C.sess->my_id(), p.id))) {
            r.button = spaceext::tr("Jump there");
            uint8_t id = p.id;
            r.on_click = [id, until = down->second] {
                auto current = g_partner_down.find(id);
                if (g_rescue_button_fix && (!connected() || !coop_bonuses_allowed() || current == g_partner_down.end() ||
                                            current->second != until))
                    return;
                std::string e = jump(id);
                if (!e.empty() && C.notice)
                    C.notice(std::string(i18n::tr("can't jump: ")) + i18n::tr(e.c_str()));
            };
        }
        v.push_back(std::move(r));
    }
    return v;
}
static bool squad_reg = spaceext::add({.name = "squad", .rows = squad_rows});


} // namespace spacecoop
