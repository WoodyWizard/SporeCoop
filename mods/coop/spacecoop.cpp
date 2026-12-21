#include "lifecycle.h"
#include "spacecoop.h"
#include "call_guard.h"
#include "player_life.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "creations.h"
#include "game.h"
#include "i18n.h"
#include "modes.h"
#include "net/utf8.h"
#include "net/validate.h"
#include "own_world.h"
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

static const SkHost* H;
static SkMod* M;
static Ctx C;
static bool g_ok;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

// cGameDataUFO (docs/re/space.md): locomotion +0x34, pos +0x38, combatant +0x508, max hp +0x534, state +0x53C,
// hp +0x540, invincible +0x588, next vel +0x724, at dest +0x74C, dest +0x750, death cinematic handle +0x7F0
constexpr uintptr_t kLoco = 0x34, kCombat = 0x508, kMaxHp = 0x534, kState = 0x53C, kHp = 0x540, kInvincible = 0x588,
                    kNextVel = 0x724, kAtDest = 0x74C, kDest = 0x750, kCinematic = 0x7F0, kPos = 0x38;
constexpr double kDownTime = 20.0, kRepairHold = 2.0;
static float g_repair_dist = 60.f; // coop.space repairdist <m> (tests: 0 = nobody can repair)

enum Kind : uint8_t {
    K_DOWN = 1,
    K_RAID = 2,
    K_MISSION = 3,
    K_TERRA = 4,
    K_GIFT = 5,
    K_GIFT_BACK = 6,
    K_SCULPT = 7,
    K_COLOUR = 8,
    K_TERRA_REC = 9,
    K_ADV_MISSION = 95,
    K_MISSION_CLAIM = 96,
    K_SUPERWEAPON = 97,
    K_PLACE_OBJECT = 98,
    K_WORLD_COMBAT = 99,
    K_TOOL_FX = 100,
    K_ENTITY_RENAME = 101,
    K_ESCORT_STATE = 102
};

static uintptr_t a_PlayerUFOGet, a_Context, a_ActivePlanet, a_StarMgr, a_GetStarRecord, a_ModeSpace, a_EnterSystem,
    a_LeavePlanet, a_TravelSystem, a_PlanetCleanup, a_PlanetCleanupMgr, a_AddHealth, a_SetHealth, a_Destroyed,
    a_SetState, a_TerraA, a_TerraW, a_TerraT, a_TerraMgr, a_SpaceGame, a_AddItemByKey, a_Trading, a_CreateTrading,
    a_AddMoney, a_PlayerEmpire, a_CinematicMgr, a_MessageMgr, a_MissionMgr, a_SetFlightSchool, a_SetMission201,
    a_CreateMission, a_MissionSetTarget, a_MissionAccept,
    a_RequirePlanets, a_GetPlanetRecords, a_EmpireRequireHome, a_HomePlanetRec, a_CommMgrGet, a_CommRemovePtr,
    a_MarkMissionCompleted, a_AdvanceEmpireMission, a_HasMissionsAvail, a_SetTechLevel;

struct Key {
    uint32_t v[3];
};

// ---- state ----
static unsigned g_disable_off = 0; // space.disable off: a lethal hit next to a partner destroyed the ship
static double g_down_until, g_repair_t, g_last_down;
static bool g_down, g_down_fresh; // fresh: disabled since the last down_tick (BUG-0147)
static bool g_helper_fix = true;   // coop.space helperfix 0: any partner here rescues, also a disabled or frozen one (BUG-0131)
static bool g_repair_fix = true;   // coop.space repairfix 0: the old head start of up to 0.5 s (tests)
COOP_FIX("space.helper", "BUG-0131", g_helper_fix, "space: a disabled or frozen partner does not count as a rescuer");
COOP_FIX("space.repair", "BUG-0147", g_repair_fix, "space: a new disable starts its repair from 0");
// BUG-0257: the 60 s between two disables belong to the Space world they happened in: a load (a
// warm test reset, a rejoin that loads the host's world) starts a new game where the first lethal
// hit disables again. Off: the time of the last disable counts across loads (before).
static uint32_t g_last_down_epoch;
static bool g_down_epoch_fix = true;
COOP_FIX("space.down_epoch", "BUG-0257", g_down_epoch_fix, "space: the 60 s between two disables end with a load of the Space world");
// BUG-1041: one direction table for every MSG_SPACE kind (net/validate.h space_dir): a kind used by the wrong side is
// dropped. Off: the list of six host-only kinds before
static bool g_dir_table = true;
COOP_FIX("space.dir_table", "BUG-1041", g_dir_table, "space: every Space message kind is checked against who may send it (one table)");
// BUG-0228, BUG-0229: the ship the disabled state was set on, with its object serial and the Space
// world it lived in (spaceext::world_epoch). The invincible byte is cleared on that ship only, at
// once in Space or owed until the first Space frame back in the same world (an editor, an
// adventure, a session end outside Space); a trip to an editor pauses the 20 s, another world
// (a load, the galaxy menu) ends the state without a death.
struct DownShip {
    void* u = nullptr;
    uint32_t serial = 0, epoch = 0;
};
static DownShip g_down_ship;
static net::Vec3 g_down_pos{};
static bool g_down_has_pos = false;
static bool g_invincible_owed;
static bool g_down_clear_fix = true; // off: clear only when in Space at the moment the state ends (0.7.3.0)
static bool g_down_world_fix = true; // off: the 20 s run on outside Space, the first Space frame decides
COOP_FIX("space.down_clear", "BUG-0228", g_down_clear_fix,
         "space: the disabled ship's invincibility is cleared on the first Space frame back when the state ended outside Space");
COOP_FIX("space.down_world", "BUG-0229", g_down_world_fix,
         "space: a disabled state pauses in an editor / adventure and ends without a death in another Space world");
static uint32_t g_down_world_ends, g_down_owed_cleared, g_down_owed_dropped;
// BUG-0836: down_tick set the invincible byte every frame on the current own ship, not on the one the state was set
// on (g_down_ship): a new ship object in the same world (a trip that rebuilds the player's UFO) got the byte, and the
// end cleared only g_down_ship's, so the new ship stayed invincible until the next load. Now the byte is written only
// on the recorded ship (or on any while no ship was recorded), and an end of the state that is not on the recorded
// ship clears it on the current own ship too. `coop.fix space.down_ship_only off`: as 0.7.12.
static bool g_down_ship_only_fix = true;
COOP_FIX("space.down_ship_only", "BUG-0836", g_down_ship_only_fix,
         "space: the disabled state's invincibility is set and cleared on the ship it was set on, not on a new ship");
static uint32_t g_down_other_ship, g_down_other_cleared;
static bool g_rescue_button_fix = true;
COOP_FIX("space.rescue_button", "BUG-1959", g_rescue_button_fix, "space: hide expired rescue actions and stop them in Rivals");
static std::unordered_map<uint8_t, double> g_partner_down; // partner -> until
static uint32_t g_rescues, g_lost, g_raids_seen, g_raids_told, g_raid_bonus, g_missions_sent, g_tools_got,
    g_terra_sent, g_terra_got, g_gifts_sent, g_gifts_got, g_jumps, g_jump_rivals_blocked, g_respawns_forced;
static uint32_t g_bad_origin; // MSG_SPACE dropped: a header that does not fit its sender
static std::unordered_map<uint8_t, uint32_t> g_last_star; // partner -> last known StarID
static uint64_t g_tut_last_peers; // BUG-1559: peers in Space already sent the host's tutorial mask
// Space Galactic Adventure mission sync & NPC empire quest completion/claim sync (0.8.5.6)
static bool g_adv_mission_fix = true;
COOP_FIX("space.adv_mission_sync", "BUG-1630", g_adv_mission_fix,
         "space: sync Space Galactic Adventure missions (cAdventureMission) to allied partners so everyone gets the same planet and scenario");
static bool g_mission_sync_fix = true;
COOP_FIX("space.mission_sync", "BUG-1631", g_mission_sync_fix,
         "space: sync NPC empire quest claims, completion cleanup, and planet mission cooldowns across allied players");
static bool g_in_mission_sync;
CALL_GUARD("spacecoop.in_mission_sync", g_in_mission_sync);
struct AdvMissionKey {
    uint32_t mission_id = 0, target_planet = 0, scenario_id = 0;
    bool operator==(const AdvMissionKey& o) const
    {
        return mission_id == o.mission_id && target_planet == o.target_planet && scenario_id == o.scenario_id;
    }
};
struct PendingAdvMission {
    uint8_t origin = 0;
    wire::space_core::AdvMission msg;
    uint32_t epoch = 0;
};
struct PartnerMissionClaim {
    uint8_t origin = 0;
    uint32_t owner_pol = 0;
    uint32_t mission_id = 0;
};
static std::vector<AdvMissionKey> g_adv_missions_sent;
static std::vector<PendingAdvMission> g_pending_adv_missions;
static std::unordered_map<uint32_t, double> g_partner_mission_cooldown;
static std::unordered_map<uint32_t, PartnerMissionClaim> g_partner_mission_claimed;
static uint32_t g_adv_missions_tx, g_adv_missions_rx, g_adv_missions_applied;
static uint32_t g_mission_claims_tx, g_mission_claims_rx, g_missions_cleaned, g_missions_blocked;
static void reset_mission_sync_state()
{
    g_adv_missions_sent.clear();
    g_pending_adv_missions.clear();
    g_partner_mission_cooldown.clear();
    g_partner_mission_claimed.clear();
}
// BUG-0422: a newcomer under a departed player's id: Jump-to went to the departed player's star, a down timer
// of the departed player kept the newcomer out of rescues
PLAYER_STATE("spacecoop",
             [](uint8_t id) {
                 g_partner_down.erase(id);
                 g_last_star.erase(id);
                 if (id < 64)
                     g_tut_last_peers &= ~(1ull << id);
                 for (auto it = g_partner_mission_claimed.begin(); it != g_partner_mission_claimed.end();)
                     it = it->second.origin == id ? g_partner_mission_claimed.erase(it) : std::next(it);
             },
             [](uint8_t id) -> size_t {
                 size_t n = g_partner_down.count(id) + g_last_star.count(id);
                 for (const auto& [pl, cl] : g_partner_mission_claimed)
                     if (cl.origin == id)
                         n++;
                 return n;
             });
static bool g_applying;
CALL_GUARD("spacecoop.applying", g_applying); // BUG-1047
static float g_terra_acc[3];
static uint32_t g_terra_planet;
static double g_terra_last;
static std::unordered_map<void*, double> g_raid_since; // raid mission -> start
static std::string g_last_raid_text;

static bool connected() { return C.sess && C.sess->connected(); }

// any cinematic of the game running (cCinematicManager +0x2C: 0 none, 2 playing; docs/re/space.md 7.2):
// the death caption, but also the respawn caption "We've built you a new ship..." (CVG2SPG_short)
static bool cinematic_playing()
{
    void* cm = a_CinematicMgr ? cdecl_call<void*>(a_CinematicMgr) : nullptr;
    return cm && F<uint32_t>(cm, 0x2C) != 0;
}
static bool in_space() { return g_ok && !spaceext::away() && game::mode_id() == modes::kSpace; }

static void* my_ufo()
{
    void* mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    return mgr ? F<void*>(mgr, 0x40) : nullptr;
}

static net::Vec3 ufo_pos(void* u)
{
    auto& p = F<float[3]>(u, kPos);
    return {p[0], p[1], p[2]};
}

// The distance that counts for a repair. On a planet the ships fly on spheres around the planet's
// centre (the origin of the planet scene) whose radius is each player's own zoom (cGameDataUFO
// mZoomAltitude, ~520 m zoomed in to ~970 m before leaving to the system on the home planet of the
// space fixture, docs/re/space.md 0 and 7.10): two ships over the same spot at different zooms were 200 m
// apart in 3D and never repaired, though the top-down camera showed them on top of each other
// (coop_space_rescue.py on GOG 2024, where the retried landings left the two players at different
// zooms). So on a planet: the distance along the lower sphere, ignoring the altitude.
static float repair_distance(const net::Vec3& a, const net::Vec3& b)
{
    uint32_t place = C.my_place ? C.my_place() : 0;
    float ra = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z), rb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
    if (!(place & 0x40000000u) || ra < 1.f || rb < 1.f)
        return net::dist(a, b);
    net::Vec3 ua{a.x / ra, a.y / ra, a.z / ra}, ub{b.x / rb, b.y / rb, b.z / rb};
    return net::dist(ua, ub) * std::min(ra, rb);
}

static uint32_t star_of(uint32_t place)
{
    if (place & 0x80000000u)
        return place & 0x7FFFFFFFu;
    if (place & 0x40000000u)
        return place & 0xFFFFFFu; // PlanetID: star in the low 24 bits
    return 0;
}

// GD-20 (BUG-1815): Co-op Space bonuses (rescue, raid/mission cash bonuses, mission tool cloning,
// synced AOE Repair/Rally Call) are strictly Space Together only (never leaked to Space Rivals Allies).
static bool coop_bonuses_allowed()
{
    return spacelogic::coop_space_bonus_allowed(spacerivals::active(), spacerivals::stage_rivals_wanted(),
                                                spaceext::rivals());
}

// the partners in our place; `friends`: in Space Together all partners, in Space Rivals NONE (GD-20)
// so rivals/allies in Rivals mode do not get co-op rescue or Together cash bonuses.
static std::vector<Partner> partners_here(bool friends = true)
{
    std::vector<Partner> r;
    if (friends && !coop_bonuses_allowed())
        return r;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    if (!mine || !C.partners)
        return r;
    for (auto& p : C.partners())
        if (p.place == mine && (!friends || spacerivals::can_jump_to_partner(p.id)))
            r.push_back(p);
    return r;
}

// BUG-0131: the partners who can rescue or repair us: playing (a recent state, in the world, not
// dead) and not disabled themselves. Two disabled ships next to each other repaired each other.
static std::vector<Partner> helpers_here()
{
    std::vector<Partner> r = partners_here();
    if (g_helper_fix)
        r.erase(std::remove_if(r.begin(), r.end(), [](const Partner& p) { return !p.playing || g_partner_down.count(p.id); }),
                r.end());
    return r;
}

static void send(uint8_t kind, const net::Writer& body)
{
    if (!connected())
        return;
    net::Writer w;
    w.u8(kind);
    w.u8(C.sess->my_id());
    w.raw(body.data.data(), body.data.size());
    if (C.sess->role() == net::Role::Host)
        C.sess->broadcast_reliable(net::MSG_SPACE, w);
    else
        C.sess->send_reliable_to(0, net::MSG_SPACE, w);
}

static void send_unreliable(uint8_t kind, const net::Writer& body)
{
    if (!connected())
        return;
    net::Writer w;
    w.u8(kind);
    w.u8(C.sess->my_id());
    w.raw(body.data.data(), body.data.size());
    if (C.sess->role() == net::Role::Host) {
        for (const auto& pl : C.sess->players())
            if (pl.id != 0)
                C.sess->send_unreliable_to(pl.id, net::MSG_SPACE, w);
    } else {
        C.sess->send_unreliable_to(0, net::MSG_SPACE, w);
    }
}

static void send_to(uint8_t peer, uint8_t kind, const net::Writer& body)
{
    if (!connected())
        return;
    net::Writer w;
    w.u8(kind);
    w.u8(C.sess->my_id());
    w.raw(body.data.data(), body.data.size());
    if (C.sess->role() == net::Role::Host) {
        if (peer != 0)
            C.sess->send_reliable_to(peer, net::MSG_SPACE, w);
    } else {
        C.sess->send_reliable_to(0, net::MSG_SPACE, w);
    }
}

static std::string name(uint8_t id) { return C.sess ? C.sess->name_of(id) : "?"; }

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

// BUG-0228: the recorded disabled ship is the player's live ship of this Space world
static bool down_ship_here()
{
    void* u = g_down_ship.u;
    return u && in_space() && u == my_ufo() && g_down_ship.epoch == spaceext::world_epoch() && game::ufo_listed(u) &&
           game::object_alive(u) && game::object_serial(u) == g_down_ship.serial;
}

static void note_down_ship(void* u)
{
    bool live = u && game::ufo_listed(u) && game::object_alive(u);
    g_down_ship = {live ? u : nullptr, live ? game::object_serial(u) : 0u, spaceext::world_epoch()};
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

static void end_down(bool rescued)
{
    void* u = my_ufo();
    g_down = false;
    g_down_has_pos = false;
    net::Writer w;
    wire::space_core::Down{(uint8_t)(rescued ? 2 : 3), 0}.write(w);
    send(K_DOWN, w);
    g_invincible_owed = false;
    g_down_ship = {};
    if (rescued && H) {
        g_last_down = H->time_seconds(); // GD-46: start 60s cooldown when rescue completes
        g_last_down_epoch = spaceext::world_epoch();
    }
    if (!u)
        return;
    F<uint8_t>(u, kInvincible) = 0;
    if (rescued) {
        g_rescues++;
        if (a_AddHealth)
            thiscall<void>(a_AddHealth, (uint8_t*)u + kCombat, F<float>(u, kMaxHp) * 0.5f);
        if (C.notice)
            C.notice(i18n::tr("your ship is repaired"));
        return;
    }
    // nobody came: the native death (cinematic, respawn at the nearest colony)
    g_lost++;
    if (a_SetHealth)
        thiscall<void>(a_SetHealth, (uint8_t*)u + kCombat, 0.f);
    F<int>(u, kState) = 2;
    if (a_Destroyed)
        thiscall<void>(a_Destroyed, u);
}

// BUG-0098: the rescue ends outside Space too (left the stage, a load, the session ended): the
// singleton's ship pointer may be freed then. Clear the invincible byte only on the live own ship;
// a new ship starts without it anyway.
// BUG-0228: and only on the ship the state was set on (same pointer, serial and Space world), at
// once in Space, else owed until the first Space frame back (down_owed_tick): in an editor or an
// adventure the ship lives on with the byte at 1.
static void clear_down_invincible()
{
    if (!g_down_clear_fix) {
        void* u = my_ufo();
        if (u && in_space() && game::ufo_listed(u) && game::object_alive(u))
            F<uint8_t>(u, kInvincible) = 0;
        return;
    }
    if (down_ship_here() && !cinematic_playing()) {
        F<uint8_t>(g_down_ship.u, kInvincible) = 0;
        g_invincible_owed = false;
        g_down_ship = {};
        return;
    }
    g_invincible_owed = g_down_ship.u != nullptr;
}

// BUG-0228: an owed clear, at the top of the frame (also after the session ended)
static void down_owed_tick()
{
    if (!g_invincible_owed || g_down || !in_space())
        return;
    if (g_down_ship.epoch != spaceext::world_epoch() || !game::ufo_listed(g_down_ship.u) ||
        !game::object_alive(g_down_ship.u) || game::object_serial(g_down_ship.u) != g_down_ship.serial) {
        g_invincible_owed = false; // another world or the ship is gone: a new ship starts without the byte
        g_down_ship = {};
        g_down_owed_dropped++;
        return;
    }
    if (g_down_ship.u != my_ufo() || cinematic_playing())
        return; // not the player's ship yet / a cinematic may hold the byte: next frame
    F<uint8_t>(g_down_ship.u, kInvincible) = 0;
    g_invincible_owed = false;
    g_down_ship = {};
    g_down_owed_cleared++;
    H->log(M, SK_INFO, "space: the disabled state ended outside Space: the ship's invincibility cleared on return");
}

// BUG-0229: while disabled, every frame (before the early return of tick): another Space world
// ends the state without a death; outside Space in the same world (an editor, an adventure) the
// 20 s stand still
static void down_world_tick(double now)
{
    static double last = now;
    double dt = std::min(0.5, std::max(0.0, now - last));
    last = now;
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

static void down_tick(double now)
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
    if (!g_down_ship_only_fix || !g_down_ship.u || down_ship_here())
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
    if (g_repair_t >= kRepairHold)
        end_down(true);
    else if (now > g_down_until) {
        if (g_down_world_fix && g_down_ship.u && !down_ship_here()) {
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
        end_down(false);
    }
}

// A destroyed ship waits for the end of its death cinematic (UFO message handler 0xC3B6A0 ->
// Respawn). If that cinematic is gone but the ship is still dead (the end message was lost, e.g. a
// fault in another listener of it), post the handler's own retry message 0x67B2A95: the game
// respawns the ship the native way (docs/re/space.md 7.2).
// BUG-1618: also catch a ship stuck at hp <= 0 (or state == 2) when kCinematic was already cleared to 0
// (seen in Space Rivals playtest PLAYTEST-026 where guest3 stayed dead forever at hp=0/1500).
static bool g_dead_respawn_fix = true;
COOP_FIX("space.dead_no_cinematic_respawn", "BUG-1618", g_dead_respawn_fix,
         "space: force native respawn (0x67B2A95) if the ship stays dead (hp<=0 or state=2) with no cinematic playing");
static void respawn_tick(double now)
{
    static double stuck_since;
    void* u = my_ufo();
    if (!u || cinematic_playing() || !a_MessageMgr) {
        stuck_since = 0;
        return;
    }
    int st = F<int>(u, kState);
    uint32_t cin = F<uint32_t>(u, kCinematic);
    float hp = F<float>(u, kHp);
    float max_hp = F<float>(u, kMaxHp);
    bool dead_stuck = (st == 2 && cin != 0) ||
                      (g_dead_respawn_fix && !g_down && (st == 2 || (max_hp > 0.f && hp <= 0.f)));
    if (!dead_stuck) {
        stuck_since = 0;
        return;
    }
    if (!stuck_since)
        stuck_since = now;
    if (now - stuck_since < 5)
        return;
    stuck_since = now; // once per 5 s until the ship is back
    if (g_dead_respawn_fix && st != 2)
        F<int>(u, kState) = 2;
    H->log(M, SK_WARN, "space: the ship is destroyed (state=%d hp=%.0f/%.0f cin=%08X) with no death cinematic: respawn (msg 0x67B2A95)",
           st, hp, max_hp, cin);
    if (void* mm = cdecl_call<void*>(a_MessageMgr))
        vcall<void>(mm, 0x18 / 4, 0x67B2A95u, (void*)nullptr, (void*)nullptr, 0); // MessagePost
    g_respawns_forced++;
}

// ---------------- jump ----------------
static std::string travel_to(uint32_t star, bool force = false);

// BUG-0072: the button of the co-op window shows the partner can_jump picks and presses jump(0xFF):
// both take the first partner with a known star that is not mine (the old jump(0xFF) took the first
// one with any known star, so a partner in my system made every press fail with 3 players), and
// the notice names that partner (it named player 0). `coop.space jumpfix 0`: the old pick (tests).
static bool g_jump_fix = true;
COOP_FIX("space.jump", "BUG-0072", g_jump_fix, "space: Jump to picks a partner whose star is not mine, the notice names it");
// BUG-1562: in Space Rivals, Jump to only targets allied partners (Relation::Ally) and refuses Neutral/War rivals.
static bool g_jump_ally_fix = true;
COOP_FIX("rivals.space_jump_ally", "BUG-1562", g_jump_ally_fix,
         "rivals: Space Jump to targets allied partners only and blocks jumping to Neutral or War rivals");

static bool space_rivals_active() { return spaceext::rivals() || spacerivals::active(); }
static bool partner_is_jump_ally(uint8_t me, uint8_t peer_id)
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
static bool g_down_jump_fix = true;
COOP_FIX("space.down_no_jump", "BUG-1490", g_down_jump_fix,
         "space: a disabled ship can not jump away by a contract's Jump there button or the finale's Fly to");
static uint32_t g_down_jumps_refused;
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

// BUG-0063: a click on a partner flying in the galaxy view teleports the ship next to it
// (SpaceTeleportTo); it went past the disabled check and spent energy (TravelToStar; with none
// left it damages the ship). The same guards and energy refund as travel_to.
std::string teleport_in_galaxy(uint32_t star)
{
    static uintptr_t teleport = H->sym("Simulator::SpaceTeleportTo");
    if (!in_space())
        return "not in space";
    if (g_down)
        return "the ship is disabled";
    if (!teleport || !a_Context)
        return "symbols missing";
    void* u = my_ufo();
    if ((u && F<uint32_t>(u, kCinematic)) || cinematic_playing())
        return "a cinematic is playing";
    if (!u || cdecl_call<int>(a_Context) != 2)
        return "not in the galaxy view";
    void* rec = star_record(star);
    if (!rec)
        return "no star record";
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
static bool g_star_fix = true;
COOP_FIX_UNSAFE("space.star", "BUG-0092", g_star_fix, "space: a star id's index is checked against its table");
static uint32_t g_star_oob; // lookups whose index was past the sector's end (read or refused)
static uint32_t g_star_oob_read; // ... and read anyway (the old path)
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
static bool g_jump_old;

// The jump passes through the galaxy view for a moment. SystemToGalaxy posts 0x5E37A3B, whose handler
// 0xFDABE0 shows what belongs to the player's first look at the galaxy (in the tutorial the caption
// SPG_EnteredGalaxy_201 about the beacon, which waits for OK and then blocks the next jump, also in a
// save without the interstellar drive; hints). The player does not see that galaxy view: skip the
// handler once, right after the jump; a later real zoom-out shows it as usual.
using GalaxyEntered_t = void(SK_THISCALL*)(void*);
static GalaxyEntered_t o_GalaxyEntered;
static double g_galaxy_pass_until;
static uint32_t g_galaxy_msgs_skipped;
static void __fastcall h_GalaxyEntered(void* self, void*)
{
    if (H->time_seconds() < g_galaxy_pass_until) {
        g_galaxy_pass_until = 0;
        g_galaxy_msgs_skipped++;
        return;
    }
    o_GalaxyEntered(self);
}

static std::string travel_to(uint32_t star, bool force)
{
    static uintptr_t to_galaxy = H->sym("SporeCoop::cAppModeSpace_SystemToGalaxy"),
                     teleport = H->sym("Simulator::SpaceTeleportTo"),
                     active_rec = H->sym("Simulator::GetActiveStarRecord");
    if (!a_ModeSpace || !a_EnterSystem || !a_LeavePlanet || !a_Context || !a_StarMgr || !a_GetStarRecord ||
        !to_galaxy || !teleport || !active_rec)
        return "symbols missing";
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

// ---------------- missions and raids ----------------
static bool is_raid(void* m)
{
    uint32_t id = F<uint32_t>(m, 0x78);
    return id == 0xA4B0A2DFu || id == 0xC4956AA7u || id == 0xD646C543u || id == 0x77184BAEu;
}

static uint32_t mission_place(void* m)
{
    void* planet = F<void*>(m, 0x1E8);
    void* rec = planet && !IsBadReadPtr(planet, 0x140) ? F<void*>(planet, 0x13C) : nullptr;
    return rec && !IsBadReadPtr(rec, 0x188) ? (F<uint32_t>(rec, 0x184) | 0x40000000u) : 0;
}

static void add_money(int n)
{
    void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
    if (emp && a_AddMoney)
        thiscall<void>(a_AddMoney, emp, n);
}

static void* inventory()
{
    if (!in_space() || spaceext::away()) // tests: as in the galaxy menu (no cargo hold, SP-11)
        return nullptr;
    void* sg = (a_SpaceGame && skg::readable((void*)a_SpaceGame, 4)) ? *(void**)a_SpaceGame : nullptr;
    if (!skg::readable(sg, 0x44))
        return nullptr;
    void* inv = F<void*>(sg, 0x40);
    return skg::readable(inv, 0x10) ? inv : nullptr;
}

static std::function<void(void*, uint32_t, int)> g_raid_listener;
void set_raid_listener(std::function<void(void* mission, uint32_t place, int state)> fn) { g_raid_listener = std::move(fn); }

// The planets of a star are generated the first time something needs them (a flight there, the
// jump, a mission: cStarManager::RequirePlanetsForStar 0xBB4C60 -> GeneratePlanetsForStar 0xBB4270)
// from the game's global random generator (Math::RandomNumberGenerator, one LCG dword at
// 0x1602760), so two games made different planets for the same unvisited star (count, PlanetIDs: a
// partner's planet place did not exist on the other side). Seeding the global generator was not
// enough (other draws in between: the names, cSpaceNames::GenerateRandomName, draw a number of times
// that depends on the names made before; 6 and 10 planets for the same seed): the generator's own
// draws (the calls whose return address is inside GeneratePlanetsForStar) use a private generator
// seeded from the star (StarID and galaxy position, the same in both games) instead (docs/re/space.md 7.3).
using RandomInt_t = uint32_t(SK_THISCALL*)(void*, uint32_t);
using RandomFloat_t = float(SK_THISCALL*)(void*);
using RequirePlanets_t = void(SK_THISCALL*)(void*, void*, void*);
static RandomInt_t o_RandomInt;
static RandomFloat_t o_RandomFloat;
static RequirePlanets_t o_RequirePlanets;
static uintptr_t a_Rng, a_SmGetEmpire, a_EmpireSetSpecies;
static uint32_t g_planets_seeded;

// BUG-0123: the generation state is per thread. It was process-wide: a GenerateRandomName or a
// RequirePlanetsForStar on another thread (or two threads changing the name counter at once, which
// could leave it non-zero for good) switched the seeding of the generating thread off, and its
// planets differed from the other game's. `coop.space seedfix 0`: the old shared state (tests).
struct GenState {
    uint32_t rng;
    uint32_t name_rng;  // BUG-1615: isolated per-call RNG for GenerateRandomName inside planet generation
    uint32_t star_seed; // BUG-1615: base seed of the active RequirePlanetsForStar call
    uint32_t name_seq;  // BUG-1615: sequential counter of GenerateRandomName calls inside this star
    bool generating;
    int in_names;
    int in_profile; // BUG-0185: inside cStarRecord_GetSpeciesProfile (a species load draws too)
    int in_eco;     // BUG-1614: inside PickPlantSpecies / PickAnimalSpecies (local Sporepedia picks)
    // BUG-1074: the frame addresses of the outermost hooks that set generating / in_names / in_profile / in_eco
    uintptr_t gen_sp, names_sp, profile_sp, eco_sp;
    uint32_t draws, hash, other; // BUG-0185 diagnosis: private draws, their results, global draws
    uint32_t trace[48][2];       // the first private draws: caller, result
};
static thread_local GenState t_gen;
static GenState g_gen_shared; // the old state (seedfix 0)
static DWORD g_gen_thread_shared;
static bool g_seed_fix = true;
COOP_FIX("space.seed", "BUG-0123", g_seed_fix, "space: planet seeding state is per thread");
static uint32_t g_gen_off_main, g_names_off_main; // hooks seen on other threads (logged once)
static GenState& gen() { return g_seed_fix ? t_gen : g_gen_shared; }

// BUG-1074: a fault the game catches inside a generation (or a name / profile draw) left the thread's flags set: with
// `generating` stuck every later draw of that thread was seeded and its later generations were taken for nested ones
// (not seeded), with `in_profile` stuck the profile's draws went on the seeded generator again (BUG-0185). The state
// is per thread, so BUG-1047's per-frame reset cannot clear it: each hook notes the frame address of the outermost
// call that set a flag; a later call at or above that address is not nested inside it (the stack grows down), so
// the flag is a leftover of a call a fault cut off and is cleared. `coop.fix space.gen_unwind off`: kept, as before.
static bool g_gen_unwind_fix = true;
COOP_FIX("space.gen_unwind", "BUG-1074", g_gen_unwind_fix,
         "space: the planet seeding's per-thread flags left by a generation a caught fault cut off are cleared");
static std::atomic<uint32_t> g_gen_unwound{0};

static void gen_unwind(GenState& g, uintptr_t sp)
{
    if (!g_gen_unwind_fix || !g_seed_fix) // the shared state (seedfix 0) mixes the threads' stacks
        return;
    bool any = false;
    if (g.generating && sp >= g.gen_sp) {
        g.generating = false;
        any = true;
    }
    if (g.in_names > 0 && sp >= g.names_sp) {
        g.in_names = 0;
        any = true;
    }
    if (g.in_profile > 0 && sp >= g.profile_sp) {
        g.in_profile = 0;
        any = true;
    }
    if (g.in_eco > 0 && sp >= g.eco_sp) {
        g.in_eco = 0;
        any = true;
    }
    if (any && !g_gen_unwound++)
        H->log(M, SK_WARN, "space: planet seeding flags left by a cut-off generation on thread %lu were cleared (BUG-1074)",
               (unsigned long)GetCurrentThreadId());
}

// BUG-0185: RequirePlanetsForStar calls cStarRecord_GetSpeciesProfile before the generation. When
// the star's species profile is not cached yet (star +0x80), the species manager loads it and
// draws from the global generator (0x4D4B30, once or twice: RandomInt(1)); with those draws on the
// private generator the planets depended on whether the profile was loaded before (the galaxy view,
// an empire's colour, a contact load it): 6 or 10 planets of 0046101B. The profile's draws stay on
// the global generator now, like the names'. `coop.fix space.seed_profile off`: the old way.
static bool g_seed_profile_fix = true;
COOP_FIX("space.seed_profile", "BUG-0185", g_seed_profile_fix,
         "space: a species profile load inside the planet generation does not draw from the seeded generator");
// BUG-1614: inside GeneratePlanetsForStar's planet loop (0xBB4724 -> 0xBADEA0 -> 0xBAD5D0), habitable
// planets call PickPlantSpecies (0xBAC9C0) and PickAnimalSpecies (0xBACE60), which query the local
// Sporepedia (0x50F800) and call cSpeciesManager::GetSpeciesProfile (0x4DF5C0) directly (bypassing
// cStarRecord_GetSpeciesProfile). Routing their draws onto the global RNG keeps local Sporepedia and
// species cache differences from shifting the seeded RNG for subsequent planets of the same star.
static bool g_seed_eco_fix = true;
COOP_FIX("space.seed_eco", "BUG-1614", g_seed_eco_fix,
         "space: local Sporepedia plant/animal picks and uncached species profile loads inside planet generation stay on the global RNG");
// BUG-1614: when a mission/tutorial caller invokes RequirePlanetsForStar with a non-null template (p3)
// and/or clears star +0x5C bit 0x1000 (e.g. 0xC5FBA2 -> 0xC5FBB1), broadcast those inputs (K_STAR_GEN 82)
// so other players who later visit the same unvisited star with p3 == nullptr generate the same planets.
static bool g_star_gen_sync_fix = true;
COOP_FIX("space.star_gen_sync", "BUG-1614", g_star_gen_sync_fix,
         "space: mission planet templates and 0x1000 flag changes in RequirePlanetsForStar are synced across players");
// BUG-1615 (GitHub #224): GenerateRandomName (0x5ED000) inside GeneratePlanetsForStar used to fall
// back to the unseeded global RNG so used-name retries could not shift planet geometry/count. Using
// a dedicated per-call name_rng seeded from (star_seed, ++name_seq, kind) keeps geometry isolated
// while giving players with the same locale matching planet names.
static bool g_name_seed_fix = true;
COOP_FIX("space.name_seed", "BUG-1615", g_name_seed_fix,
         "space: planet names inside planet generation are drawn from an isolated per-planet generator seeded from the star");
static uint32_t g_names_seeded;

// every draw of the generating thread while it generates, except the names', profiles', and local eco picks'
static bool generator_draw(void* rng)
{
    GenState& g = gen();
    return g.generating && !g.in_names && !(g.in_profile && g_seed_profile_fix) && !(g.in_eco && g_seed_eco_fix) &&
           rng == (void*)a_Rng && (g_seed_fix || GetCurrentThreadId() == g_gen_thread_shared);
}

// isolated per-name draw inside GenerateRandomName while planet generation is active (BUG-1615)
static bool name_draw(void* rng)
{
    GenState& g = gen();
    return g_name_seed_fix && g.generating && g.in_names > 0 && !(g.in_profile && g_seed_profile_fix) &&
           !(g.in_eco && g_seed_eco_fix) && rng == (void*)a_Rng &&
           (g_seed_fix || GetCurrentThreadId() == g_gen_thread_shared);
}

static void note_draw(bool mine, uint32_t v, void* from)
{
    GenState& g = gen();
    if (!g.generating)
        return;
    if (mine) {
        if (g.draws < 48) {
            g.trace[g.draws][0] = (uint32_t)(uintptr_t)from;
            g.trace[g.draws][1] = v;
        }
        g.draws++;
        g.hash = (g.hash ^ v) * 0x01000193u;
    } else {
        g.other++;
    }
}

static uint32_t SK_THISCALL h_RandomInt(void* rng, uint32_t n)
{
    bool mine = generator_draw(rng);
    bool nname = !mine && name_draw(rng);
    void* src = mine ? (void*)&gen().rng : nname ? (void*)&gen().name_rng : rng;
    uint32_t v = o_RandomInt(src, n);
    note_draw(mine, v, __builtin_return_address(0));
    return v;
}

static float SK_THISCALL h_RandomFloat(void* rng)
{
    bool mine = generator_draw(rng);
    bool nname = !mine && name_draw(rng);
    void* src = mine ? (void*)&gen().rng : nname ? (void*)&gen().name_rng : rng;
    float f = o_RandomFloat(src);
    uint32_t v;
    memcpy(&v, &f, 4);
    note_draw(mine, v, __builtin_return_address(0));
    return f;
}

static void off_main(uint32_t& n, const char* what)
{
    if (!game::main_thread() || game::on_main()) // A14: the one main-thread id
        return;
    if (!n++)
        H->log(M, SK_WARN, "space: %s runs on thread %lu, not on the main thread (BUG-0123)", what,
               (unsigned long)GetCurrentThreadId());
}

static void names_enter(uintptr_t sp, uint32_t kind = 0)
{
    GenState& g = gen();
    gen_unwind(g, sp);
    if (!g.in_names++) {
        g.names_sp = sp;
        if (g_name_seed_fix && g.generating && !(g.in_profile && g_seed_profile_fix) &&
            !(g.in_eco && g_seed_eco_fix)) {
            uint32_t seq = ++g.name_seq;
            g.name_rng = spacelogic::planet_name_seed(g.star_seed, seq, kind);
            g_names_seeded++;
        }
    }
}
static void names_leave() { gen().in_names--; }

using RandomName_t = void*(SK_THISCALL*)(void*, void*, uint32_t);
static RandomName_t o_RandomName;
static void* SK_THISCALL h_RandomName(void* names, void* out, uint32_t kind)
{
    off_main(g_names_off_main, "GenerateRandomName");
    names_enter((uintptr_t)__builtin_frame_address(0), kind);
    void* r = o_RandomName(names, out, kind);
    names_leave();
    return r;
}

static bool g_star_species_fix = true;
COOP_FIX("space.star_species_sync", "BUG-1626", g_star_species_fix,
         "space: sync tech 2..5 star and NPC empire species keys from host so guests see the same species");
static constexpr uint8_t kKindStarSpecies = 83; // space_planets.cpp K_STAR_SPECIES
static uint32_t g_star_species_epoch = 0;
static std::unordered_map<uint32_t, wire::Key3> g_star_species_cache;
static std::unordered_map<uint32_t, wire::Key3> g_star_species_pending;
static double g_star_species_last_tick = 0;
static uint32_t g_star_species_tx, g_star_species_rx, g_star_species_applied;

static std::mutex g_star_gen_mtx; // BUG-1735: protects g_star_species_*, g_star_gen, and worker-thread outbound queues
static std::atomic<uint32_t> g_cached_world_epoch{0};
static std::vector<std::pair<uint32_t, wire::Key3>> g_star_species_out_q;
static std::vector<wire::Key3> g_star_species_want_q;
static std::vector<spacelogic::StarGenParams> g_star_gen_out_q;

static void star_species_sync_epoch_locked(uint32_t ep)
{
    if (ep != g_star_species_epoch) {
        if (g_star_species_epoch == 0 && ep > 0 && (!g_star_species_cache.empty() || !g_star_species_pending.empty())) {
            g_star_species_epoch = ep;
            return;
        }
        g_star_species_cache.clear();
        g_star_species_pending.clear();
        g_star_species_epoch = ep;
    }
}

static void send_star_species(uint32_t star_id, const wire::Key3& key)
{
    // BUG-1648: allow both Host and Guests (first visitor of an unvisited tech 2..5 star) to sync star species.
    if (!connected() || !g_star_species_fix || !star_id || !key.v[0])
        return;
    net::Writer w;
    wire::space_planets::StarSpecies{star_id, key}.write(w);
    send(kKindStarSpecies, w);
    g_star_species_tx++;
}

static void send_star_species_to(uint8_t peer, uint32_t star_id, const wire::Key3& key)
{
    if (!connected() || !g_star_species_fix || C.sess->role() != net::Role::Host || peer == 0 || !star_id || !key.v[0])
        return;
    net::Writer body;
    wire::space_planets::StarSpecies{star_id, key}.write(body);
    send_to(peer, kKindStarSpecies, body);
    g_star_species_tx++;
}

static void enqueue_star_species_replay(uint8_t peer);
void replay_star_species_to(uint8_t peer) { enqueue_star_species_replay(peer); }

static bool apply_star_species(uint32_t star_id, const wire::Key3& key)
{
    if (!g_star_species_fix || !connected() || !in_space() || !star_id || !key.v[0])
        return false;
    void* prof = game::species_by_key({key.v[0], key.v[1], key.v[2]});
    if (!prof) {
        creations::want_species({key.v[0], key.v[1], key.v[2]});
        creations::want_peer_species(key.v);
        return false;
    }
    void* star = star_record(star_id);
    if (!star || IsBadReadPtr(star, 0x84) || IsBadWritePtr((uint8_t*)star + 0x74, 0x10))
        return false;
    bool changed = memcmp((uint8_t*)star + 0x74, key.v, 12) != 0 || F<void*>(star, 0x80) != prof;
    memcpy((uint8_t*)star + 0x74, key.v, 12);
    F<void*>(star, 0x80) = prof;
    uint32_t tech = F<uint32_t>(star, 0x4C);
    uint32_t pol = F<uint32_t>(star, 0x54);
    if (tech >= 5 && pol != 0xFFFFFFFFu && a_StarMgr && a_SmGetEmpire && a_EmpireSetSpecies &&
        !spaceext::allies_mirror_pol(pol)) {
        void* sm = cdecl_call<void*>(a_StarMgr);
        void* emp = sm ? thiscall<void*>(a_SmGetEmpire, sm, pol) : nullptr;
        void* me = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
        if (emp && emp != me)
            thiscall<void>(a_EmpireSetSpecies, emp, prof);
    }
    if (changed) {
        g_star_species_applied++;
        H->log(M, SK_INFO, "space: applied authoritative star %08X species %08X (tech=%u pol=%08X)",
               star_id, key.v[0], tech, pol);
    }
    return true;
}

void on_star_species(uint8_t origin, uint32_t star_id, const uint32_t key[3])
{
    if (!g_star_species_fix || !star_id || !key || !key[0])
        return;
    uint32_t ep = spaceext::world_epoch();
    wire::Key3 k;
    memcpy(k.v, key, 12);
    {
        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
        star_species_sync_epoch_locked(ep);
        // BUG-1648: Host wins ties if Host already cached a species for this star; otherwise adopt first visitor's species.
        if (origin != 0 && g_star_species_cache.count(star_id))
            return;
        g_star_species_rx++;
        if (g_star_species_cache.size() < 2048 || g_star_species_cache.count(star_id))
            g_star_species_cache[star_id] = k;
    }
    bool applied = apply_star_species(star_id, k);
    std::lock_guard<std::mutex> lk(g_star_gen_mtx);
    if (!applied) {
        if (g_star_species_pending.size() < 2048 || g_star_species_pending.count(star_id))
            g_star_species_pending[star_id] = k;
    } else {
        g_star_species_pending.erase(star_id);
    }
}

static void send_star_gen(const spacelogic::StarGenParams& sg);

static void flush_star_worker_queues()
{
    std::vector<std::pair<uint32_t, wire::Key3>> sp_out;
    std::vector<wire::Key3> sp_want;
    std::vector<spacelogic::StarGenParams> sg_out;
    {
        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
        sp_out.swap(g_star_species_out_q);
        sp_want.swap(g_star_species_want_q);
        sg_out.swap(g_star_gen_out_q);
    }
    for (const auto& k : sp_want) {
        creations::want_species({k.v[0], k.v[1], k.v[2]});
        creations::want_peer_species(k.v);
    }
    for (const auto& [sid, k] : sp_out) {
        send_star_species(sid, k);
        creations::share_world_species(k.v);
    }
    for (const auto& sg : sg_out)
        send_star_gen(sg);
}

static void star_species_tick(double now)
{
    g_cached_world_epoch.store(spaceext::world_epoch(), std::memory_order_relaxed);
    flush_star_worker_queues();
    if (now - g_star_species_last_tick < 1.0)
        return;
    g_star_species_last_tick = now;
    uint32_t ep = spaceext::world_epoch();
    std::vector<std::pair<uint32_t, wire::Key3>> pending_copy;
    {
        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
        star_species_sync_epoch_locked(ep);
        if (!g_star_species_fix || !connected() || !in_space() || g_star_species_pending.empty())
            return;
        pending_copy.assign(g_star_species_pending.begin(), g_star_species_pending.end());
    }
    std::vector<uint32_t> done;
    for (const auto& [sid, k] : pending_copy) {
        if (apply_star_species(sid, k))
            done.push_back(sid);
    }
    if (!done.empty()) {
        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
        for (uint32_t sid : done)
            g_star_species_pending.erase(sid);
    }
}

using SpeciesProfile_t = void*(SK_THISCALL*)(void*);
static SpeciesProfile_t o_SpeciesProfile;
static void* SK_THISCALL h_SpeciesProfile(void* star)
{
    if (!star) // BUG-1703: defense-in-depth against null cStarRecord* callers
        return nullptr;
    GenState& g = gen();
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp); // BUG-1074
    if (!g.in_profile++)
        g.profile_sp = sp;

    bool on_main = game::on_main();
    bool guest_active = g_star_species_fix && connected() && in_space() && C.sess->role() == net::Role::Client;
    bool host_active = g_star_species_fix && connected() && in_space() && C.sess->role() == net::Role::Host;
    uint32_t ep = on_main ? spaceext::world_epoch() : g_cached_world_epoch.load(std::memory_order_relaxed);
    uint32_t star_id = 0, tech = 0;
    if ((guest_active || host_active) && star && !IsBadReadPtr(star, 0x84)) {
        star_id = F<uint32_t>(star, 0x70);
        tech = F<uint32_t>(star, 0x4C);
    }

    if (guest_active && star_id) {
        wire::Key3 want{};
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(g_star_gen_mtx);
            star_species_sync_epoch_locked(ep);
            auto it = g_star_species_cache.find(star_id);
            if (it != g_star_species_cache.end()) {
                want = it->second;
                found = true;
            }
        }
        if (found) {
            void* prof = on_main ? game::species_by_key({want.v[0], want.v[1], want.v[2]}) : nullptr;
            if (prof && !IsBadWritePtr((uint8_t*)star + 0x74, 0x10)) {
                memcpy((uint8_t*)star + 0x74, want.v, 12);
                F<void*>(star, 0x80) = prof;
            } else if (!prof) {
                if (on_main) {
                    creations::want_species({want.v[0], want.v[1], want.v[2]});
                    creations::want_peer_species(want.v);
                }
                std::lock_guard<std::mutex> lk(g_star_gen_mtx);
                if (!on_main && g_star_species_want_q.size() < 256)
                    g_star_species_want_q.push_back(want);
                if (g_star_species_pending.size() < 2048 || g_star_species_pending.count(star_id))
                    g_star_species_pending[star_id] = want;
            }
        } else if (tech >= 2 && tech <= 5) {
            wire::Key3 cur;
            memcpy(cur.v, (uint8_t*)star + 0x74, 12);
            if (cur.v[0] && (!on_main || !game::species_by_key({cur.v[0], cur.v[1], cur.v[2]}))) {
                if (on_main) {
                    creations::want_species({cur.v[0], cur.v[1], cur.v[2]});
                    creations::want_peer_species(cur.v);
                }
                std::lock_guard<std::mutex> lk(g_star_gen_mtx);
                if (!on_main && g_star_species_want_q.size() < 256)
                    g_star_species_want_q.push_back(cur);
                if (g_star_species_pending.size() < 2048 || g_star_species_pending.count(star_id))
                    g_star_species_pending[star_id] = cur;
            }
        }
    }

    void* r = o_SpeciesProfile(star);

    if ((host_active || guest_active) && r && star_id && tech >= 2 && tech <= 5 && !IsBadReadPtr(star, 0x84)) {
        wire::Key3 k;
        memcpy(k.v, (uint8_t*)star + 0x74, 12);
        if (k.v[0]) {
            bool should_broadcast = false;
            {
                std::lock_guard<std::mutex> lk(g_star_gen_mtx);
                star_species_sync_epoch_locked(ep);
                auto it = g_star_species_cache.find(star_id);
                should_broadcast = (it == g_star_species_cache.end() && g_star_species_cache.size() < 2048) ||
                                   (host_active && it != g_star_species_cache.end() && it->second != k);
                if (should_broadcast) {
                    g_star_species_cache[star_id] = k;
                    if (!on_main && g_star_species_out_q.size() < 256)
                        g_star_species_out_q.emplace_back(star_id, k);
                }
            }
            if (should_broadcast && on_main) {
                send_star_species(star_id, k);
                creations::share_world_species(k.v);
            }
        }
    }

    g.in_profile--;
    return r;
}

// BUG-1614: direct Editors::cSpeciesManager::GetSpeciesProfile (0x4DF5C0, ret 4) and local Sporepedia
// PickPlantSpecies (0xBAC9C0, ret 0x18) / PickAnimalSpecies (0xBACE60, ret 0x18) inside GeneratePlanetsForStar
using MgrSpeciesProfile_t = void*(SK_THISCALL*)(void*, const void*);
using PickSpecies_t = uint32_t(SK_THISCALL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static MgrSpeciesProfile_t o_MgrSpeciesProfile;
static PickSpecies_t o_PickPlantSpecies, o_PickAnimalSpecies;

static void* SK_THISCALL h_MgrSpeciesProfile(void* mgr, const void* key)
{
    GenState& g = gen();
    if (!g_seed_eco_fix || !g.generating)
        return o_MgrSpeciesProfile(mgr, key);
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp);
    if (!g.in_profile++)
        g.profile_sp = sp;
    void* r = o_MgrSpeciesProfile(mgr, key);
    g.in_profile--;
    return r;
}

static uint32_t SK_THISCALL h_PickPlantSpecies(void* sm, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
                                               uint32_t a5, uint32_t a6)
{
    GenState& g = gen();
    if (!g_seed_eco_fix || !g.generating)
        return o_PickPlantSpecies(sm, a1, a2, a3, a4, a5, a6);
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp);
    if (!g.in_eco++)
        g.eco_sp = sp;
    uint32_t r = o_PickPlantSpecies(sm, a1, a2, a3, a4, a5, a6);
    g.in_eco--;
    return r;
}

static uint32_t SK_THISCALL h_PickAnimalSpecies(void* sm, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
                                                uint32_t a5, uint32_t a6)
{
    GenState& g = gen();
    if (!g_seed_eco_fix || !g.generating)
        return o_PickAnimalSpecies(sm, a1, a2, a3, a4, a5, a6);
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp);
    if (!g.in_eco++)
        g.eco_sp = sp;
    uint32_t r = o_PickAnimalSpecies(sm, a1, a2, a3, a4, a5, a6);
    g.in_eco--;
    return r;
}

static spacelogic::StarGenCache g_star_gen;
static uint32_t g_star_gen_tx, g_star_gen_rx, g_star_gen_applied;
static constexpr uint8_t kKindStarGen = 82; // space_planets.cpp K_STAR_GEN (BUG-1614)

static void send_star_gen(const spacelogic::StarGenParams& sg)
{
    if (!connected() || !g_star_gen_sync_fix)
        return;
    net::Writer w;
    wire::space_planets::StarGen msg{sg.star, sg.flags, {sg.tpl[0], sg.tpl[1], sg.tpl[2]}};
    msg.write(w);
    send(kKindStarGen, w);
    g_star_gen_tx++;
}

static void send_star_gen_to(uint8_t peer, const spacelogic::StarGenParams& sg)
{
    if (!connected() || !g_star_gen_sync_fix || C.sess->role() != net::Role::Host || peer == 0)
        return;
    net::Writer body;
    wire::space_planets::StarGen msg{sg.star, sg.flags, {sg.tpl[0], sg.tpl[1], sg.tpl[2]}};
    msg.write(body);
    send_to(peer, kKindStarGen, body);
    g_star_gen_tx++;
}

static void enqueue_star_gen_replay(uint8_t peer);
static void replay_star_gen_to(uint8_t peer) { enqueue_star_gen_replay(peer); }

void on_star_gen(uint8_t origin, uint32_t star, uint8_t flags, const uint32_t tpl[3])
{
    if (!g_star_gen_sync_fix || !star)
        return;
    spacelogic::StarGenParams sg{star, (uint8_t)(flags & 3u), {tpl[0], tpl[1], tpl[2]}};
    g_star_gen_rx++;
    bool noted = false;
    {
        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
        noted = g_star_gen.note(spaceext::world_epoch(), sg);
    }
    if (noted)
        H->log(M, SK_INFO, "space: cached peer %u star gen params for %08X (flags=0x%X tpl=[%08X %08X %08X], BUG-1614)",
               origin, star, sg.flags, sg.tpl[0], sg.tpl[1], sg.tpl[2]);
}

// BUG-0747: an NPC empire's store (cNPCStore, made by GenerateNPCStore 0x103E8F0 the first time a game needs it, one
// per planet, +0xC its PlanetID) picks the 3 spices it wants and their price factors in 0x103CD10: a shuffle of the
// trading manager's spice list (+0x20, in place: its order is what the shuffles before left) and RandomInt(10) per
// spice, from the game's global generator. Each game made its own store, so the same empire paid 281 in one game and
// 4,779 in the other for one Red Spice (coop_space_store.py). In a session the fill now draws from the private
// generator seeded from the PlanetID (the same in every game) and the spice list is sorted by key first, so every
// game makes the same store. Off: each game's own random store (0.7.11). docs/re/space.md#space-npc-store-seed
using StoreFill_t = void(SK_THISCALL*)(void*, void*);
static StoreFill_t o_StoreFill;
static bool g_store_seed_fix = true;
COOP_FIX("space.store_seed", "BUG-0747", g_store_seed_fix,
         "space: an NPC store's wanted spices and prices are drawn from a generator seeded from its planet in a session");
static uint32_t g_stores_seeded;

// BUG-1615 (GitHub #224): GeneratePlanetsForStar leaves cPlanetRecord::mSpiceGen (+0x198) zero.
// Spice is assigned lazily on solar-system entry (cPlanet::SetRecord 0xC718F0 -> AssignPlanetSpice
// 0x103CA50), outside RequirePlanetsForStar, by drawing RandomFloat from the global RNG and walking
// trading->mSpices (+0x20) in its current order (which FillNPCStore 0x103CD10 shuffles in place).
// In a session, populate and sort trading->mSpices first and seed the draw from PlanetID (+0x184).
using AssignPlanetSpice_t = void(SK_THISCALL*)(void*, void*, uint8_t);
static AssignPlanetSpice_t o_AssignPlanetSpice;
static uintptr_t a_BuildSpiceCommodities;
static bool g_spice_seed_fix = true;
COOP_FIX("space.spice_seed", "BUG-1615", g_spice_seed_fix,
         "space: planet spice is assigned from a generator seeded from its PlanetID with a sorted spice list in a session");
static uint32_t g_spices_seeded;

static void sort_trading_spices(void* trading)
{
    if (!trading || IsBadReadPtr(trading, 0x30))
        return;
    auto* kb = F<spacelogic::SpiceKey*>(trading, 0x20);
    auto* ke = F<spacelogic::SpiceKey*>(trading, 0x24);
    if (kb == ke && a_BuildSpiceCommodities) {
        thiscall<void>(a_BuildSpiceCommodities, trading);
        kb = F<spacelogic::SpiceKey*>(trading, 0x20);
        ke = F<spacelogic::SpiceKey*>(trading, 0x24);
    }
    if (kb && ke > kb && ke - kb <= 64 && !IsBadWritePtr(kb, (ke - kb) * sizeof(spacelogic::SpiceKey)))
        spacelogic::sort_spice_keys(kb, ke);
}

static void SK_THISCALL h_AssignPlanetSpice(void* trading, void* rec, uint8_t force)
{
    GenState& g = gen();
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp); // BUG-1074
    if (!g_spice_seed_fix || !connected() || g.generating || !trading || !rec || IsBadReadPtr(rec, 0x1A4)) {
        o_AssignPlanetSpice(trading, rec, force);
        return;
    }
    uint32_t s0 = F<uint32_t>(rec, 0x198), s1 = F<uint32_t>(rec, 0x19C), s2 = F<uint32_t>(rec, 0x1A0);
    if ((s0 || s1 || s2) && !force) {
        o_AssignPlanetSpice(trading, rec, force);
        return;
    }
    uint32_t planet = F<uint32_t>(rec, 0x184);
    if (!planet) {
        o_AssignPlanetSpice(trading, rec, force);
        return;
    }
    sort_trading_spices(trading);
    g.rng = spacelogic::spice_seed(planet);
    uint32_t seed = g.rng;
    g_gen_thread_shared = GetCurrentThreadId();
    g.draws = g.hash = g.other = 0;
    g.gen_sp = sp;
    g.generating = true;
    o_AssignPlanetSpice(trading, rec, force);
    g.generating = false;
    g_spices_seeded++;
    H->log(M, SK_INFO, "space: spice of planet %08X seeded (%08X, %u draws, force=%u): %08X (BUG-1615)", planet, seed,
           g.draws, (unsigned)force, F<uint32_t>(rec, 0x198));
}

static void SK_THISCALL h_StoreFill(void* trading, void* own_spice)
{
    GenState& g = gen();
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp); // BUG-1074
    void* store = nullptr;
    if (g_store_seed_fix && connected() && !g.generating && trading && !IsBadReadPtr(trading, 0xA0)) {
        void** sb = F<void**>(trading, 0x48);
        void** se = F<void**>(trading, 0x4C);
        uint32_t idx = F<uint32_t>(trading, 0x9C);
        if (sb && se > sb && idx < (uint32_t)(se - sb) && !IsBadReadPtr(sb, (se - sb) * 4) && sb[idx] &&
            !IsBadReadPtr(sb[idx], 0xA0))
            store = sb[idx];
    }
    if (!store) {
        o_StoreFill(trading, own_spice);
        return;
    }
    sort_trading_spices(trading);
    uint32_t planet = F<uint32_t>(store, 0xC);
    g.rng = (planet * 0x9E3779B1u ^ 0x570AE5EDu) | 1u;
    uint32_t seed = g.rng;
    g_gen_thread_shared = GetCurrentThreadId();
    g.draws = g.hash = g.other = 0;
    g.gen_sp = sp;
    g.generating = true;
    o_StoreFill(trading, own_spice);
    g.generating = false;
    g_stores_seeded++;
    char wants[160] = "";
    auto* wk = F<spacelogic::SpiceKey*>(store, 0x60);
    float* wp = F<float*>(store, 0x9C);
    if (wk && wp && !IsBadReadPtr(wk, 3 * sizeof(spacelogic::SpiceKey)) && !IsBadReadPtr(wp, 12))
        snprintf(wants, sizeof wants, "%08X %.0f, %08X %.0f, %08X %.0f", wk[0].i, wp[0], wk[1].i, wp[1], wk[2].i, wp[2]);
    H->log(M, SK_INFO, "space: the NPC store of planet %08X seeded (%08X, %u draws): wants %s (BUG-0747)", planet, seed,
           g.draws, wants);
}

static void SK_THISCALL h_RequirePlanets(void* sm, void* star, void* p3)
{
    off_main(g_gen_off_main, "RequirePlanetsForStar");
    GenState& g = gen();
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    gen_unwind(g, sp); // BUG-1074
    if (!star || IsBadReadPtr(star, 0xB0) || F<uint8_t>(star, 0xAC) || g.generating) {
        o_RequirePlanets(sm, star, p3);
        return;
    }
    uint32_t x, z;
    memcpy(&x, (uint8_t*)star + 0x3C, 4);
    memcpy(&z, (uint8_t*)star + 0x44, 4);
    g.rng = (F<uint32_t>(star, 0x70) * 0x9E3779B1u ^ x ^ (z << 16 | z >> 16)) | 1u;
    g_gen_thread_shared = GetCurrentThreadId();
    // BUG-0185: what the generation reads besides the draws (tech level +0x4C, flags +0x5C, the
    // star waiting in cStarManager +0xDC for its tech level), so two games' logs can be compared
    uint32_t seed = g.rng, tech0 = F<uint32_t>(star, 0x4C), flags0 = F<uint32_t>(star, 0x5C);
    bool pending = false;
    if (sm && !IsBadReadPtr((uint8_t*)sm + 0xDC, 8)) {
        void** b = F<void**>(sm, 0xDC);
        void** e = F<void**>(sm, 0xE0);
        for (void** q = b; q && q < e && !pending; q++)
            pending = *q == star;
    }
    // the star's empire object: GeneratePlanetsForStar reads it for an empire star (tech level 5):
    // "is this its home star", "is it the player's empire"; the game creates empires lazily
    void* emp0 = nullptr;
    uint32_t pol0 = F<uint32_t>(star, 0x54);
    if (a_SmGetEmpire && pol0 != 0xFFFFFFFFu)
        emp0 = thiscall<void*>(a_SmGetEmpire, sm, pol0);
    int home0 = emp0 ? (int)(F<uint32_t>(emp0, 0xB0) == F<uint32_t>(star, 0x70)) : -1;
    // the second argument goes to GeneratePlanetsForStar as a planet template (a forced kind for
    // one planet of the star's tech level: +0 kind, +4 tech level mask, +8 flags); the caller
    uint32_t star_id = F<uint32_t>(star, 0x70);
    uint32_t tpl[3] = {0, 0, 0};
    void* eff_p3 = p3;
    bool applied_from_peer = false;
    bool on_main = game::on_main();
    uint32_t cur_ep = on_main ? spaceext::world_epoch() : g_cached_world_epoch.load(std::memory_order_relaxed);
    if (p3 && !IsBadReadPtr(p3, 12)) {
        memcpy(tpl, p3, 12);
    } else if (g_star_gen_sync_fix && connected() && in_space()) {
        uint32_t synced_flags = flags0;
        uint32_t synced_tpl[3] = {0, 0, 0};
        bool use_tpl = false;
        bool applied = false;
        {
            std::lock_guard<std::mutex> lk(g_star_gen_mtx);
            // SP-14: promote pre-Space-entry K_STAR_GEN replay (received while epoch == 0) onto the new Space epoch.
            if (g_star_gen.epoch == 0 && cur_ep > 0 && !g_star_gen.entries.empty())
                g_star_gen.epoch = cur_ep;
            applied = g_star_gen.apply_to_call(cur_ep, star_id, false, synced_flags, synced_tpl, use_tpl);
        }
        if (applied) {
            if (!IsBadWritePtr((uint8_t*)star + 0x5C, 4))
                F<uint32_t>(star, 0x5C) = synced_flags;
            flags0 = synced_flags;
            if (use_tpl) {
                memcpy(tpl, synced_tpl, 12);
                eff_p3 = tpl;
            }
            applied_from_peer = true;
            g_star_gen_applied++;
            H->log(M, SK_INFO,
                   "space: star %08X generation synced from peer (f1000=%d tpl=[%08X %08X %08X], BUG-1614)",
                   star_id, (int)((synced_flags & 0x1000u) != 0), tpl[0], tpl[1], tpl[2]);
        }
    }
    void* caller = __builtin_return_address(0);
    g.star_seed = g.rng;
    g.name_seq = 0;
    g.draws = g.hash = g.other = 0;
    g.gen_sp = sp;
    g.generating = true;
    o_RequirePlanets(sm, star, eff_p3);
    g.generating = false;
    g_planets_seeded++;
    bool has_p3 = (p3 && !IsBadReadPtr(p3, 12));
    bool cleared_1000 = ((flags0 & 0x1000u) == 0);
    // SP-14 / BUG-1735: record K_STAR_GEN under mutex; flush outbound send on main thread if off-main.
    if (g_star_gen_sync_fix && connected() && in_space() && !applied_from_peer && (has_p3 || cleared_1000) &&
        F<uint8_t>(star, 0xAC) > 0) {
        uint8_t sg_flags = (uint8_t)((has_p3 ? 1u : 0u) | ((flags0 & 0x1000u) ? 2u : 0u));
        spacelogic::StarGenParams sg{star_id, sg_flags,
                                     {has_p3 ? tpl[0] : 0u, has_p3 ? tpl[1] : 0u, has_p3 ? tpl[2] : 0u}};
        bool noted = false;
        {
            std::lock_guard<std::mutex> lk(g_star_gen_mtx);
            noted = g_star_gen.note(cur_ep, sg);
            if (noted && !on_main && g_star_gen_out_q.size() < 256)
                g_star_gen_out_q.push_back(sg);
        }
        if (noted && on_main)
            send_star_gen(sg);
    }
    H->log(M, SK_INFO,
           "space: planets of star %08X generated (seeded %08X): %d (tech %u->%u flags %08X->%08X pending=%d "
           "empire=%08X %s home=%d draws=%u hash=%08X other=%u template=%p [%08X %08X %08X] from=%p)",
           star_id, seed, (int)F<uint8_t>(star, 0xAC), tech0, F<uint32_t>(star, 0x4C), flags0,
           F<uint32_t>(star, 0x5C), (int)pending, pol0, emp0 ? "made" : "not made", home0, g.draws, g.hash, g.other,
           eff_p3, tpl[0], tpl[1], tpl[2], caller);
    // each planet record: kind +0x28, flags +0x2C, the terrain scores +0xB0/+0xB4, tech +0x194
    std::string recs;
    void** rb = F<void**>(star, 0x84);
    void** re = F<void**>(star, 0x88);
    for (void** q = rb; q && q < re && q - rb < 16; q++) {
        void* r = *q;
        if (!r || IsBadReadPtr(r, 0x198))
            continue;
        char one[96];
        snprintf(one, sizeof one, " %08X:k%d f%X %.3f/%.3f t%d", F<uint32_t>(r, 0x184), F<int>(r, 0x28), F<uint32_t>(r, 0x2C),
                 F<float>(r, 0xB0), F<float>(r, 0xB4), F<int>(r, 0x194));
        recs += one;
    }
    H->log(M, SK_DEBUG, "space: planets of star %08X:%s", F<uint32_t>(star, 0x70), recs.c_str());
    std::string tr;
    for (uint32_t i = 0; i < g.draws && i < 48; i++) {
        char one[32];
        snprintf(one, sizeof one, " %X:%X", g.trace[i][0], g.trace[i][1]);
        tr += one;
    }
    H->log(M, SK_DEBUG, "space: draws of star %08X:%s", F<uint32_t>(star, 0x70), tr.c_str());
}

// tests (BUG-0123): another thread "inside GenerateRandomName" for `ms` (the hook's bookkeeping,
// no game call), while this game generates a star
static void names_held(int ms)
{
    std::thread([ms] {
        names_enter((uintptr_t)__builtin_frame_address(0));
        Sleep(ms);
        names_leave();
    }).detach();
}

using SetState_t = void(SK_THISCALL*)(void*, int);
static SetState_t o_SetState;
// BUG-1487 (audit SPC-13): the "only raids on my own colonies" filter below compares the star's owner with my empire, and
// a partner's own-star mirror colony (space_allies.cpp add_planet_own, BUG-0543: a colony of the partner in a star
// system of mine) passes it. A raid on it (the helper raid space_allies starts while I am on that planet, or any raid
// there) told everybody "<me>'s colony is raided / safe" for the partner's colony, reached the contracts' raid
// listener, and with 3+ players gave a third player there +2000 on top of the owner's own bonus. Now such raids are
// left to their owner. `coop.fix space.own_mirror_raids off`: 0.7.16.1.
static bool g_own_mirror_raid_fix = true;
COOP_FIX("space.own_mirror_raids", "BUG-1487", g_own_mirror_raid_fix,
         "space: a raid on a partner's colony in my own star system gives no raid notice or bonus as if it were my colony");
static uint32_t g_own_mirror_raids;

static uint32_t player_pol()
{
    void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
    return emp && skg::readable(emp, 0x88) ? F<uint32_t>(emp, 0x84) : 0;
}

static bool is_adventure_mission(void* m)
{
    if (!m || !skg::readable(m, 0x1F8))
        return false;
    void* vt = *(void**)m;
    if (!vt || !skg::readable(vt, 0x10))
        return false;
    return vcall<void*>(m, 0x0C / 4, 0x0463329Eu) != nullptr;
}

static uint32_t mission_owner_pid(void* m)
{
    if (!m || !skg::readable(m, 0xA0))
        return 0;
    void* pl = F<void*>(m, 0x9C);
    void* rec = pl && skg::readable(pl, 0x140) ? F<void*>(pl, 0x13C) : nullptr;
    return rec && skg::readable(rec, 0x188) ? F<uint32_t>(rec, 0x184) : 0;
}

static uint32_t mission_target_pid(void* m);

static bool adv_mission_seen(const AdvMissionKey& k)
{
    return std::find(g_adv_missions_sent.begin(), g_adv_missions_sent.end(), k) != g_adv_missions_sent.end();
}

static void note_adv_mission(const AdvMissionKey& k)
{
    if (adv_mission_seen(k))
        return;
    if (g_adv_missions_sent.size() >= 128)
        g_adv_missions_sent.erase(g_adv_missions_sent.begin());
    g_adv_missions_sent.push_back(k);
}

static void* resolve_planet_record_gen(uint32_t pid)
{
    if (!pid || !a_StarMgr)
        return nullptr;
    void* star = star_record(pid & 0xFFFFFFu);
    void* sm = cdecl_call<void*>(a_StarMgr);
    if (!star || !sm || !skg::readable(star, 0xB0))
        return nullptr;
    if (!F<uint8_t>(star, 0xAC) && a_RequirePlanets)
        thiscall<void>(a_RequirePlanets, sm, star, (void*)nullptr);
    void* vec = a_GetPlanetRecords ? thiscall<void*>(a_GetPlanetRecords, star) : (uint8_t*)star + 0x84;
    if (!skg::readable(vec, 8))
        return nullptr;
    void** beg = F<void**>(vec, 0);
    void** end = F<void**>(vec, 4);
    if (!beg || end <= beg || end - beg > 64 || !skg::readable(beg, (size_t)(end - beg) * sizeof(void*)))
        return nullptr;
    uint32_t idx = pid >> 24;
    if (idx < (uint32_t)(end - beg) && beg[idx] && skg::readable(beg[idx], 0x188) &&
        F<uint32_t>(beg[idx], 0x184) == pid)
        return beg[idx];
    for (void** it = beg; it < end; ++it)
        if (*it && skg::readable(*it, 0x188) && F<uint32_t>(*it, 0x184) == pid)
            return *it;
    return nullptr;
}

static std::string planet_name_utf8(void* rec, uint32_t pid)
{
    if (rec && skg::readable(rec, 0x20)) {
        const wchar_t* nb = F<const wchar_t*>(rec, 0x18);
        const wchar_t* ne = F<const wchar_t*>(rec, 0x1C);
        if (nb && ne > nb && ne - nb <= 64 && skg::readable(nb, (size_t)(ne - nb) * 2)) {
            int n = WideCharToMultiByte(CP_UTF8, 0, nb, (int)(ne - nb), nullptr, 0, nullptr, nullptr);
            if (n > 0 && n < 256) {
                std::string out((size_t)n, '\0');
                WideCharToMultiByte(CP_UTF8, 0, nb, (int)(ne - nb), &out[0], n, nullptr, nullptr);
                return out;
            }
        }
    }
    char b[32];
    snprintf(b, sizeof b, "%08X", pid);
    return b;
}

static void adv_mission_tick()
{
    if (g_pending_adv_missions.empty())
        return;
    if (!g_adv_mission_fix || space_rivals_active()) {
        g_pending_adv_missions.clear();
        return;
    }
    if (!in_space() || !connected() || !a_MissionMgr || !a_CreateMission || !a_MissionSetTarget || !a_MissionAccept ||
        !a_StarMgr)
        return;
    void* mm = cdecl_call<void*>(a_MissionMgr);
    void* sm = cdecl_call<void*>(a_StarMgr);
    if (!mm || !sm)
        return;
    uint32_t cur_epoch = spaceext::world_epoch();
    auto pending = std::move(g_pending_adv_missions);
    g_pending_adv_missions.clear();
    for (const auto& p : pending) {
        if (p.epoch != 0 && cur_epoch != 0 && p.epoch != cur_epoch)
            continue;
        bool dup = false;
        for (void* m : spaceext::game_missions()) {
            if (!is_adventure_mission(m))
                continue;
            int st = F<int>(m, 0x84);
            if (st != 2 && st != 3)
                continue;
            if (F<uint32_t>(m, 0x78) == p.msg.mission_id && F<uint32_t>(m, 0x1F4) == p.msg.scenario_id &&
                mission_target_pid(m) == p.msg.target_planet) {
                dup = true;
                break;
            }
        }
        if (dup)
            continue;
        void* target_rec = resolve_planet_record_gen(p.msg.target_planet);
        if (!target_rec) {
            H->log(M, SK_WARN, "space: adv mission sync skipped: target planet %08X not found", p.msg.target_planet);
            continue;
        }
        void* owner_emp = nullptr;
        if (p.msg.owner_empire != 0 && p.msg.owner_empire != 0xFFFFFFFFu && a_SmGetEmpire)
            owner_emp = thiscall<void*>(a_SmGetEmpire, sm, p.msg.owner_empire);
        if (!owner_emp && a_PlayerEmpire)
            owner_emp = cdecl_call<void*>(a_PlayerEmpire);
        void* owner_rec = p.msg.owner_planet ? resolve_planet_record_gen(p.msg.owner_planet) : nullptr;
        if (!owner_rec && owner_emp && a_EmpireRequireHome)
            owner_rec = thiscall<void*>(a_EmpireRequireHome, owner_emp);
        if (!owner_rec && a_HomePlanetRec)
            owner_rec = cdecl_call<void*>(a_HomePlanetRec);
        if (!owner_rec || !owner_emp) {
            H->log(M, SK_WARN, "space: adv mission sync skipped: missing owner empire/planet (%08X/%08X)",
                   p.msg.owner_empire, p.msg.owner_planet);
            continue;
        }
        note_adv_mission({p.msg.mission_id, p.msg.target_planet, p.msg.scenario_id});
        void* created = nullptr;
        {
            callguard::Hold sync(g_in_mission_sync);
            created = thiscall<void*>(a_CreateMission, mm, p.msg.mission_id, owner_rec, owner_emp, 0);
            if (created && skg::readable(created, 0x1F8)) {
                thiscall<void>(a_MissionSetTarget, created, target_rec);
                F<uint32_t>(created, 0x1F4) = p.msg.scenario_id;
                thiscall<void>(a_MissionAccept, created);
            }
        }
        if (!created) {
            H->log(M, SK_WARN, "space: adv mission CreateMission(%08X) returned null", p.msg.mission_id);
            continue;
        }
        g_adv_missions_applied++;
        std::string pname = planet_name_utf8(target_rec, p.msg.target_planet);
        H->log(M, SK_INFO, "space: synced adventure mission id=%08X scenario=%08X target=%08X (%s) from %s",
               p.msg.mission_id, p.msg.scenario_id, p.msg.target_planet, pname.c_str(), name(p.origin).c_str());
        if (C.notice)
            C.notice(name(p.origin) + spaceext::tr(" accepted an adventure mission on ",
                                                   " принял(а) задание-приключение на планете ") +
                     pname);
    }
}

using HasMissionsAvail_t = bool(SK_THISCALL*)(void*, void*, void*);
static HasMissionsAvail_t o_HasMissionsAvail;
static bool SK_THISCALL h_HasMissionsAvail(void* mm, void* emp, void* planetRec)
{
    // BUG-1646: partner mirror empires must NEVER offer missions (prevents leaking local synthetic mirror pol IDs).
    if (connected() && in_space() && emp != nullptr && skg::readable(emp, 0x88)) {
        uint32_t epol = F<uint32_t>(emp, 0x84);
        if (spaceext::allies_mirror_pol(epol))
            return false;
    }
    if (g_mission_sync_fix && connected() && in_space() && !space_rivals_active() &&
        emp != nullptr && planetRec != nullptr) {
        void* me = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
        if (emp != me && skg::readable(planetRec, 0x188)) {
            uint32_t pid = F<uint32_t>(planetRec, 0x184);
            if (pid != 0) {
                double now = H->time_seconds();
                auto cit = g_partner_mission_cooldown.find(pid);
                if (cit != g_partner_mission_cooldown.end()) {
                    if (now < cit->second) {
                        g_missions_blocked++;
                        return false;
                    }
                    g_partner_mission_cooldown.erase(cit);
                }
                if (g_partner_mission_claimed.count(pid)) {
                    g_missions_blocked++;
                    return false;
                }
            }
        }
    }
    return o_HasMissionsAvail(mm, emp, planetRec);
}

// BUG-1635: block AI combat/capture quests targeting an allied partner's mirror empire (and false eco-disaster
// events originating from a partner's mirror empire).
static bool g_ally_mission_guard_fix = true;
COOP_FIX("space.ally_mission_guard", "BUG-1635", g_ally_mission_guard_fix,
         "space: prevent AI missions from targeting an allied partner's mirror empire or firing false mirror events");
// BUG-1637: sync free starter tools granted on Space mission acceptance (e.g. terraforming quest starter tools).
static bool g_mission_starter_tools_fix = true;
COOP_FIX("space.mission_starter_tools", "BUG-1637", g_mission_starter_tools_fix,
         "space: sync free starter tools granted when a partner accepts a mission (e.g. terraforming quests)");
static uint32_t g_ally_missions_blocked, g_starter_tools_sent;

static std::vector<Key> snapshot_inventory_tools(void* inv)
{
    std::vector<Key> out;
    if (!inv || !skg::readable(inv, 0x10))
        return out;
    int n = vcall<int>(inv, 0x5C / 4);
    out.reserve((size_t)std::clamp(n, 0, 256));
    for (int i = 0; i < n && i < 256; i++) {
        uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
        if (!it || F<int>(it, 0x14) != 2)
            continue;
        const uint32_t* k = vcall<const uint32_t*>(it, 0x18 / 4);
        if (k && k[0]) {
            Key kk;
            memcpy(kk.v, k, 12);
            out.push_back(kk);
        }
    }
    return out;
}

static void SK_THISCALL h_SetState(void* m, int s)
{
    int old = m ? F<int>(m, 0x84) : -1;
    std::vector<Key> tools_before;
    const bool track_accept_tools = g_mission_starter_tools_fix && m && old != 2 && s == 2 && !g_in_mission_sync &&
                                    in_space() && connected() && coop_bonuses_allowed() && !is_raid(m) &&
                                    !is_adventure_mission(m);
    if (track_accept_tools)
        tools_before = snapshot_inventory_tools(inventory());
    o_SetState(m, s);
    if (!m || old == s || !in_space() || !connected())
        return;
    if (is_raid(m)) {
        uint32_t place = mission_place(m);
        // only raids on my own colonies: space_allies.cpp starts raids on a partner's mirror colony
        // in my galaxy (that partner gets its own alerts)
        void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
        void* star = star_record(place & 0xFFFFFFu);
        if (!emp || !star || F<uint32_t>(star, 0x54) != F<uint32_t>(emp, 0x84))
            return;
        if (g_own_mirror_raid_fix && spaceext::allies_own_mirror(place & 0x3FFFFFFFu)) {
            g_own_mirror_raids++; // BUG-1487: a partner's colony in my star system: its owner tells its own raid
            return;
        }
        if (g_raid_listener && (s == 3 || s == 5 || s == 6))
            g_raid_listener(m, place, s);
        if (s == 3) { // a raid starts on our colony
            g_raids_seen++;
            g_raid_since[m] = H->time_seconds();
            net::Writer w;
            wire::space_core::Raid{place, 3}.write(w);
            send(K_RAID, w);
        } else if (s == 7) {
            g_raid_since.erase(m); // aborted (BUG-0227: the armada contract ends a raid that brought no ships)
        } else if (s == 5 || s == 6) {
            g_raid_since.erase(m);
            bool helped = false;
            if (coop_bonuses_allowed())
                for (auto& p : partners_here())
                    (void)p, helped = true;
            if (s == 5 && helped) {
                add_money(2000); // money is shared: added once, here
                g_raid_bonus++;
                if (C.notice)
                    C.notice(i18n::tr("colony defended together: +2000"));
            }
            net::Writer w;
            wire::space_core::Raid{place, (uint8_t)s}.write(w);
            send(K_RAID, w);
        }
        return;
    }
    bool is_adv = is_adventure_mission(m);
    // BUG-1635: reject AI combat/capture quests targeting an allied partner's mirror empire, and suppress false
    // vanilla eco-disaster/event alerts originating from a partner's mirror empire.
    if (g_ally_mission_guard_fix && !g_in_mission_sync && !space_rivals_active() && (s == 2 || s == 3) &&
        skg::readable(m, 0x134)) {
        bool is_event = (F<uint32_t>(m, 0x130) & 1u) != 0;
        uint32_t giver_pol = F<uint32_t>(m, 0x8C);
        uint32_t tpid = mission_target_pid(m);
        void* tstar = tpid ? star_record(tpid & 0xFFFFFFu) : nullptr;
        uint32_t target_pol = (tstar && skg::readable(tstar, 0x58)) ? F<uint32_t>(tstar, 0x54) : 0xFFFFFFFFu;
        bool giver_ally = spaceallies::is_ally_mirror_pol(giver_pol);
        bool target_ally = spaceallies::is_ally_mirror_pol(target_pol);
        if (spaceallies::should_block_ally_mission(g_ally_mission_guard_fix, false, is_adv, space_rivals_active(),
                                                   is_event, giver_pol, target_pol, player_pol(), giver_ally,
                                                   target_ally)) {
            callguard::Hold sync(g_in_mission_sync);
            void* comm_mgr = a_CommMgrGet ? cdecl_call<void*>(a_CommMgrGet) : nullptr;
            if (skg::readable(m, 0x1E8)) {
                void* ce = F<void*>(m, 0x1E4);
                if (ce && comm_mgr && a_CommRemovePtr)
                    thiscall<void>(a_CommRemovePtr, comm_mgr, ce);
                ce = F<void*>(m, 0x1E4);
                if (ce && skg::readable(ce, 4)) {
                    F<void*>(m, 0x1E4) = nullptr;
                    vcall<void>(ce, 1);
                }
            }
            void* vt = *(void**)m;
            if (vt && skg::readable(vt, 0x88))
                vcall<void>(m, 0x84 / 4); // cMission::Cleanup
            o_SetState(m, 1);             // clean removal (no penalty)
            g_ally_missions_blocked++;
            H->log(M, SK_INFO,
                   "space: blocked invalid mission id=%08X (event=%d giver=%08X target=%08X) involving allied partner mirror empire (BUG-1635)",
                   F<uint32_t>(m, 0x78), (int)is_event, giver_pol, target_pol);
            return;
        }
    }
    if (track_accept_tools && !(F<uint32_t>(m, 0x130) & 1u)) {
        // BUG-1637: detect any free starter tools granted on mission accept (e.g. terraforming quests) and relay them.
        std::vector<Key> tools_after = snapshot_inventory_tools(inventory());
        wire::space_core::Mission msg;
        msg.reward = 0.f;
        msg.mission_id = 0;
        msg.owner_pol = 0;
        msg.source_planet = 0;
        msg.mission_flags = 0;
        for (const auto& k : tools_after) {
            bool had = false;
            for (const auto& b : tools_before)
                if (b.v[0] == k.v[0] && b.v[1] == k.v[1] && b.v[2] == k.v[2]) {
                    had = true;
                    break;
                }
            if (!had && msg.tools.size() < 8) {
                wire::Key3 k3;
                memcpy(k3.v, k.v, sizeof k3.v);
                msg.tools.push_back(k3);
            }
        }
        if (!msg.tools.empty()) {
            net::Writer w;
            msg.write(w);
            send(K_MISSION, w);
            g_starter_tools_sent += (uint32_t)msg.tools.size();
            H->log(M, SK_INFO, "space: relayed %u mission starter tool(s) granted on accept (mission id=%08X, BUG-1637)",
                   (unsigned)msg.tools.size(), F<uint32_t>(m, 0x78));
        }
    }
    if (is_adv && g_adv_mission_fix && !g_in_mission_sync && !space_rivals_active() &&
        (s == 2 || s == 3) && skg::readable(m, 0x1F8) && !(F<uint32_t>(m, 0x130) & 1)) {
        wire::space_core::AdvMission am;
        am.mission_id = F<uint32_t>(m, 0x78);
        am.owner_empire = F<uint32_t>(m, 0x8C);
        if (spaceext::allies_mirror_pol(am.owner_empire))
            am.owner_empire = 0; // BUG-1646: never leak synthetic mirror pol ID
        if (am.owner_empire == 0xFFFFFFFFu)
            am.owner_empire = 0;
        am.owner_planet = mission_owner_pid(m);
        am.target_planet = mission_target_pid(m);
        am.scenario_id = F<uint32_t>(m, 0x1F4);
        AdvMissionKey key{am.mission_id, am.target_planet, am.scenario_id};
        if (am.mission_id && am.target_planet && am.scenario_id && !adv_mission_seen(key)) {
            note_adv_mission(key);
            net::Writer w;
            am.write(w);
            send(K_ADV_MISSION, w);
            g_adv_missions_tx++;
            H->log(M, SK_INFO,
                   "space: broadcast adventure mission id=%08X emp=%08X owner_pl=%08X target_pl=%08X scenario=%08X (state=%d)",
                   am.mission_id, am.owner_empire, am.owner_planet, am.target_planet, am.scenario_id, s);
        }
    }
    if (g_mission_sync_fix && !g_in_mission_sync && !space_rivals_active() && !is_adv &&
        (s == 2 || s == 6 || s == 7 || s == 8) && skg::readable(m, 0x134) && !(F<uint32_t>(m, 0x130) & 1)) {
        uint32_t owner_pol = F<uint32_t>(m, 0x8C);
        uint32_t my_pol = player_pol();
        uint32_t src_pl = mission_owner_pid(m);
        if (owner_pol != 0 && owner_pol != 0xFFFFFFFFu && owner_pol != my_pol && src_pl != 0 &&
            !spaceext::allies_mirror_pol(owner_pol)) {
            net::Writer w;
            wire::space_core::MissionClaim cl{owner_pol, src_pl, F<uint32_t>(m, 0x78), (uint8_t)(s == 2 ? 1u : 0u)};
            cl.write(w);
            send(K_MISSION_CLAIM, w);
            g_mission_claims_tx++;
        }
    }
    if (s == 5 && !(F<uint32_t>(m, 0x130) & 1)) { // a mission (not an event) is completed
        if (!coop_bonuses_allowed())
            return; // GD-20: never clone mission tools or award +25% co-op bonus in Space Rivals
        uint32_t chk_pol = skg::readable(m, 0x90) ? F<uint32_t>(m, 0x8C) : 0;
        if (spaceext::allies_mirror_pol(chk_pol))
            return; // BUG-1646: never broadcast synthetic mirror empire mission completion
        net::Writer w;
        std::vector<Key> keys;
        Key k;
        memcpy(k.v, (uint8_t*)m + 0xA4, 12);
        if (k.v[0])
            keys.push_back(k);
        uint8_t* b = F<uint8_t*>(m, 0x11C);
        uint8_t* e = F<uint8_t*>(m, 0x120);
        for (uint8_t* it = b; it && it + 12 <= e && keys.size() < 8; it += 12) {
            memcpy(k.v, it, 12);
            if (k.v[0])
                keys.push_back(k);
        }
        wire::space_core::Mission msg;
        msg.reward = F<float>(m, 0xA0);
        msg.mission_id = F<uint32_t>(m, 0x78); // BUG-1539: optional tail for tutorial mission completion
        if (g_mission_sync_fix) {
            uint32_t owner_pol = skg::readable(m, 0x90) ? F<uint32_t>(m, 0x8C) : 0;
            if (owner_pol == 0xFFFFFFFFu)
                owner_pol = 0;
            msg.owner_pol = owner_pol;
            msg.source_planet = mission_owner_pid(m);
            msg.mission_flags = skg::readable(m, 0x134) ? F<uint32_t>(m, 0x130) : 0;
        }
        for (auto& kk : keys) {
            wire::Key3 k3;
            memcpy(k3.v, kk.v, sizeof k3.v);
            msg.tools.push_back(k3);
        }
        msg.write(w);
        send(K_MISSION, w);
        g_missions_sent++;
        if (!partners_here().empty()) {
            int bonus = (int)(F<float>(m, 0xA0) * 0.25f);
            if (bonus > 0) {
                add_money(bonus);
                if (C.notice) {
                    char b[160];
                    snprintf(b, sizeof b, i18n::tr("mission done with a partner nearby: +%d"), bonus);
                    C.notice(b);
                }
            }
        }
    }
}

// BUG-1539: Space colonize tutorial mission (`cMissionColonize`, vtable 0x146DF58, Cast 0x2BA2A01; initial tutorial id
// 0x398ACA5E). Its Update (0xC4EAD0) only checks the local player empire's colonies (`GetColonyPlanets().size() > 1` for
// 0x398ACA5E, `cPlanet_IsColonizedBy` for other targets or building phase). When an allied partner colonizes the target
// planet, space_allies mirrors the partner's colony onto that planet so other players cannot drop a Colony Incredi-Pak
// there without destroying the partner's colony. On: when an allied partner has colonized the target planet (or completed
// 0x398ACA5E in this galaxy), advance the active cMissionColonize via `cMissionColonize_FinishObjective` (0xC55650).
// Off (`coop.fix space.colonize_mission off`): unmodified Update (0.7.16/0.7.17).
static bool g_colonize_mission_fix = true;
COOP_FIX("space.colonize_mission", "BUG-1539", g_colonize_mission_fix,
         "space: a partner's colony on your colonize mission's target planet (or completing the initial colonize tutorial) advances your colonize mission too");
using ColonizeUpdate_t = int(SK_THISCALL*)(void*, float);
static ColonizeUpdate_t o_ColonizeUpdate;
static uintptr_t a_ColonizeFinish;
static uint32_t g_partner_colonize_tut_epoch; // BUG-1539: world_epoch in which an allied partner completed 0x398ACA5E
static uint32_t g_colonize_missions_partner;  // tests: cMissionColonize objectives completed via a partner
static uint32_t mission_target_pid(void* m)
{
    if (!m || !skg::readable(m, 0x1F8))
        return 0;
    void* pl = F<void*>(m, 0x1E8);
    void* rec = pl && skg::readable(pl, 0x140) ? F<void*>(pl, 0x13C) : nullptr;
    return rec && skg::readable(rec, 0x188) ? F<uint32_t>(rec, 0x184) : 0;
}
static int SK_THISCALL h_ColonizeUpdate(void* m, float dt)
{
    int st = o_ColonizeUpdate(m, dt);
    if (!m || !a_ColonizeFinish || !skg::readable(m, 0x1F8))
        return st;
    uint32_t col_state = F<uint32_t>(m, 0x1F0);
    uint32_t mid = F<uint32_t>(m, 0x78);
    uint32_t pid = mission_target_pid(m);
    bool target_by_partner = pid && spaceext::allies_partner_colonized(pid);
    bool tut_by_partner = g_partner_colonize_tut_epoch != 0 && g_partner_colonize_tut_epoch == spaceext::world_epoch();
    if (spacelogic::colonize_mission_done_by_partner(g_colonize_mission_fix, in_space(), connected(), spaceext::rivals(),
                                                     st, col_state, mid, target_by_partner, tut_by_partner)) {
        thiscall<void>(a_ColonizeFinish, m);
        g_colonize_missions_partner++;
        H->log(M, SK_INFO, "space: colonize mission %08X (target %08X) objective completed by partner (BUG-1539, #%u)",
               mid, pid, g_colonize_missions_partner);
        if (C.notice)
            C.notice(i18n::tr("colonize mission objective completed with your partner"));
    }
    return st;
}

// BUG-1559 (GitHub #221) & BUG-1570 (Discord Doctor): Space tutorial unlock, starter drives, and
// Flight School starter tools synchronization.
// Skipping the Space tutorial (or finishing Flight School / Story201 / scanning the wreck) sets
// cMissionManager +0x16/+0x17/+0x18, grants the 6 Flight School starter tools via
// cPlayerInventory::AddDefaultTools (0x00FF4590, prop 0xF0609EC3: scan, laserlevel1, abduct,
// dropcargo, healthupgrade1, energyupgrade1), and grants interstellardrive (0x2569FAE8) /
// interplanetarydrive (0x4133FE05) directly without a synced cMission::SetState reward broadcast.
// Monotonically sync host tutorial unlock flags, starter drives, and Flight School starter tools
// to guests in the host's Space world.
static bool g_tut_drive_sync_fix = true;
COOP_FIX("space.tutorial_drive_sync", "BUG-1559", g_tut_drive_sync_fix,
         "space: sync host tutorial unlock flags and interstellar/interplanetary drives to guests");
static bool g_starter_tools_fix = true;
COOP_FIX("space.starter_tools_sync", "BUG-1570", g_starter_tools_fix,
         "space: sync Flight School starter tools (scan, laser, abduct, dropcargo, health/energy) and never strip starter tools on kept-hold restore");
static uint32_t g_tut_sync_tx, g_tut_sync_rx, g_tut_flags_applied, g_tut_drive_granted, g_tut_starter_granted;
static uint8_t g_tut_last_mask, g_tut_host_mask;
static uint32_t g_tut_last_epoch;
static bool g_tut_host_valid;
static double g_tut_last_poll, g_tut_guest_last_apply;

static uint8_t* mission_mgr()
{
    uint8_t* mm = a_MissionMgr ? cdecl_call<uint8_t*>(a_MissionMgr) : nullptr;
    return mm && skg::readable(mm, 0x20) ? mm : nullptr;
}

static Key tool_key_for(void* inv, uint32_t hash)
{
    Key tk{{hash, 0u, 0u}};
    if (!inv || !skg::readable(inv, 0x10))
        return tk;
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
        if (!it || F<int>(it, 0x14) != 2)
            continue;
        const uint32_t* k = vcall<const uint32_t*>(it, 0x18 / 4);
        if (k) {
            tk.v[1] = k[1];
            tk.v[2] = k[2];
            break;
        }
    }
    return tk;
}

static bool has_tool(void* inv, uint32_t hash)
{
    if (!inv || !skg::readable(inv, 0x10))
        return false;
    Key tk = tool_key_for(inv, hash);
    return vcall<bool>(inv, 0x74 / 4, tk.v); // cPlayerInventory::HasTool
}

template <class Pred>
static bool has_tool_matching(void* inv, Pred pred)
{
    if (!inv || !skg::readable(inv, 0x10))
        return false;
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
        if (!it || F<int>(it, 0x14) != 2)
            continue;
        const uint32_t* k = vcall<const uint32_t*>(it, 0x18 / 4);
        if (k && pred(k[0]))
            return true;
    }
    return false;
}

static bool grant_tool(void* inv, uint32_t hash)
{
    if (!inv || !a_AddItemByKey || !skg::readable(inv, 0x10))
        return false;
    Key tk = tool_key_for(inv, hash);
    if (vcall<bool>(inv, 0x74 / 4, tk.v))
        return false;
    thiscall<void>(a_AddItemByKey, inv, tk.v);
    return vcall<bool>(inv, 0x74 / 4, tk.v);
}

static void read_tutorial_state(spacelogic::TutorialState& out, bool& has_mm, bool& has_inv)
{
    out = {};
    uint8_t* mm = mission_mgr();
    has_mm = mm != nullptr;
    if (mm) {
        out.first_comm = mm[0x16] != 0;
        out.flight_school = mm[0x17] != 0;
        out.mission201 = mm[0x18] != 0;
    }
    void* inv = inventory();
    has_inv = inv != nullptr && skg::readable(inv, 0x10);
    if (has_inv) {
        out.has_interstellar = has_tool_matching(inv, spacelogic::is_interstellar_tool);
        out.has_interplanetary = has_tool(inv, spacelogic::kToolInterplanetaryDrive);
        out.has_scan = has_tool(inv, spacelogic::kToolScan);
        out.has_laser = has_tool_matching(inv, spacelogic::is_laser_tool);
        out.has_abduct = has_tool(inv, spacelogic::kToolAbduct);
        out.has_drop_cargo = has_tool(inv, spacelogic::kToolDropCargo);
        out.has_health = has_tool_matching(inv, spacelogic::is_health_tool);
        out.has_energy = has_tool_matching(inv, spacelogic::is_energy_tool);
        out.has_starter_kit = out.flight_school || (out.has_scan && out.has_laser && out.has_abduct);
    } else {
        out.has_starter_kit = out.flight_school;
    }
}

static void tut_sync_apply_guest()
{
    if (!g_tut_host_valid)
        return;
    // BUG-1731: In Space Together, Host also accepts Guest tutorial unlocks; in Space Rivals, Host stays authoritative.
    if (spaceext::is_host() && space_rivals_active())
        return;
    spacelogic::TutorialState st;
    bool has_mm = false, has_inv = false;
    read_tutorial_state(st, has_mm, has_inv);
    auto a = spacelogic::tutorial_sync_decide(g_tut_drive_sync_fix, spaceext::is_host(), in_space(), connected(),
                                              own_world::elsewhere(), own_world::space_other(), spaceext::hold_grants(),
                                              has_mm, has_inv, g_tut_host_mask, st, g_starter_tools_fix);
    if (!a.any())
        return;
    uint32_t flags_now = 0, drives_now = 0, starters_now = 0;
    if (a.any_flag()) {
        if (uint8_t* mm = mission_mgr()) {
            if (a.set_first_comm) {
                mm[0x16] = 1;
                flags_now++;
            }
            if (a.set_flight_school) {
                if (a_SetFlightSchool)
                    thiscall<void>(a_SetFlightSchool, mm, (uint32_t)1);
                else
                    mm[0x17] = 1;
                flags_now++;
            }
            if (a.set_mission201) {
                if (a_SetMission201)
                    thiscall<void>(a_SetMission201, mm, (uint32_t)1);
                else
                    mm[0x18] = 1;
                flags_now++;
            }
        }
    }
    if (a.any_drive() || a.any_starter()) {
        if (void* inv = inventory()) {
            if (a.grant_interplanetary && grant_tool(inv, spacelogic::kToolInterplanetaryDrive))
                drives_now++;
            if (a.grant_interstellar && grant_tool(inv, spacelogic::kToolInterstellarDrive))
                drives_now++;
            if (a.grant_scan && grant_tool(inv, spacelogic::kToolScan))
                starters_now++;
            if (a.grant_laser && grant_tool(inv, spacelogic::kToolLaser1))
                starters_now++;
            if (a.grant_abduct && grant_tool(inv, spacelogic::kToolAbduct))
                starters_now++;
            if (a.grant_drop_cargo && grant_tool(inv, spacelogic::kToolDropCargo))
                starters_now++;
            if (a.grant_health && grant_tool(inv, spacelogic::kToolHealth1))
                starters_now++;
            if (a.grant_energy && grant_tool(inv, spacelogic::kToolEnergy1))
                starters_now++;
        }
    }
    if (flags_now)
        g_tut_flags_applied += flags_now;
    if (drives_now)
        g_tut_drive_granted += drives_now;
    if (starters_now)
        g_tut_starter_granted += starters_now;
    if (flags_now || drives_now || starters_now) {
        H->log(M, SK_INFO, "space: synced host tutorial state (mask=0x%02X flags+%u drives+%u starters+%u, BUG-1559/BUG-1570)",
               (unsigned)g_tut_host_mask, flags_now, drives_now, starters_now);
        if (C.notice) {
            if (a.grant_interstellar && drives_now)
                C.notice(i18n::tr("Host unlocked the Space tutorial: interstellar drive granted"));
            else if (starters_now)
                C.notice(i18n::tr("Host unlocked the Space tutorial: basic ship tools granted"));
            else if (a.set_mission201)
                C.notice(i18n::tr("Host unlocked the Space tutorial: galaxy travel unlocked"));
        }
    }
}

static void tut_sync_tick(double now)
{
    if (!g_tut_drive_sync_fix || !in_space() || !connected())
        return;
    // BUG-1648: bidirectional Space tutorial / drive / starter tool sync so a Guest completing Flight School
    // first also unlocks Interstellar Drive & starter tools for Host and other Guests in Space Together.
    if (g_tut_host_valid && now - g_tut_guest_last_apply >= 0.5) {
        g_tut_guest_last_apply = now;
        tut_sync_apply_guest();
    }
    if (now - g_tut_last_poll < 0.25)
        return;
    g_tut_last_poll = now;
    uint64_t peers = 0;
    if (C.partners)
        for (auto& p : C.partners())
            if (p.id < 64)
                peers |= 1ull << p.id;
    spacelogic::TutorialState st;
    bool has_mm = false, has_inv = false;
    read_tutorial_state(st, has_mm, has_inv);
    if (!has_mm && !has_inv)
        return;
    uint8_t cur_mask = spacelogic::tutorial_pack(st);
    uint32_t cur_epoch = spaceext::world_epoch();
    bool is_host_role = spaceext::is_host();
    bool should_send = false;
    if (is_host_role) {
        should_send = spacelogic::tutorial_sync_should_send(g_tut_drive_sync_fix, true, in_space(), connected(),
                                                            cur_mask, g_tut_last_mask, cur_epoch, g_tut_last_epoch,
                                                            peers, g_tut_last_peers);
    } else if (!space_rivals_active() && cur_epoch != 0) {
        if (cur_epoch != g_tut_last_epoch) {
            // Baseline guest tutorial mask on new epoch without echoing a stale pre-join save upward to Host.
            g_tut_last_epoch = cur_epoch;
            g_tut_last_mask = cur_mask;
        } else if (cur_mask != 0) {
            uint8_t known = (uint8_t)(g_tut_last_mask | (g_tut_host_valid ? g_tut_host_mask : 0));
            should_send = (cur_mask & ~known) != 0;
        }
    }
    if (should_send) {
        wire::space_core::Mission msg;
        msg.reward = 0.f;
        msg.mission_id = spacelogic::tutorial_sync_mission_id(cur_mask);
        void* inv = inventory();
        auto push_drive = [&](uint32_t hash) {
            Key tk = tool_key_for(inv, hash);
            wire::Key3 k3;
            memcpy(k3.v, tk.v, sizeof k3.v);
            msg.tools.push_back(k3);
        };
        if (st.has_interplanetary)
            push_drive(spacelogic::kToolInterplanetaryDrive);
        if (st.has_interstellar)
            push_drive(spacelogic::kToolInterstellarDrive);
        net::Writer w;
        msg.write(w);
        send(K_MISSION, w);
        g_tut_sync_tx++;
        g_tut_last_mask = cur_mask;
        g_tut_last_epoch = cur_epoch;
        g_tut_last_peers = peers;
        H->log(M, SK_INFO, "space: broadcast tutorial sync mask=0x%02X peers=0x%llX (#%u, BUG-1559/BUG-1648)",
               (unsigned)cur_mask, (unsigned long long)peers, g_tut_sync_tx);
    } else if (is_host_role) {
        // Drop bits for partners who left Space so re-entry triggers a fresh sync.
        g_tut_last_peers &= peers;
    }
}

// ---------------- terraforming ----------------
using Terra_t = void(SK_THISCALL*)(void*, void*, float);
static Terra_t o_Terra[3];
// BUG-0883: the deltas above go only to partners on the same planet (K_TERRA), and the game does not add a delta to
// the record as it is: the terrain tick integrates it over seconds with a decay (0xC7FC50), so a partner elsewhere
// could not add the sum to its record either. Terraforming done alone stayed in the user's game. Now, after the
// player's own terraforming, the planet record's values (+0xB0 atmosphere, +0xB4 temperature, +0xB8 water) go to
// everyone while they change (K_TERRA_REC, at most once a second, until 30 s after the last change); a partner who is
// not on that planet, or is on it without terraforming running there (flag +0x2030 off), sets its record of the
// planet to them. Off: deltas only, to partners on the planet (0.7.12 and before).
static bool g_terra_elsewhere_fix = true;
COOP_FIX("space.terra_elsewhere", "BUG-0883", g_terra_elsewhere_fix,
         "space: terraforming done with no partner on the planet reaches the partners' planet records too");
static uint32_t g_terra_rec_place, g_terra_rec_sent, g_terra_rec_got, g_terra_rec_set;
static double g_terra_rec_until, g_terra_rec_last_send;
static float g_terra_rec_last[3] = {-1, -1, -1};
static void note_terra(int which, void* planet, float d)
{
    if (g_applying || !in_space() || !connected() || !a_ActivePlanet || planet != cdecl_call<void*>(a_ActivePlanet))
        return;
    uint32_t place = C.my_place ? C.my_place() : 0;
    if (!(place & 0x40000000u))
        return;
    if (g_terra_planet != place) {
        g_terra_acc[0] = g_terra_acc[1] = g_terra_acc[2] = 0;
        g_terra_planet = place;
    }
    g_terra_acc[which] += d;
    if (g_terra_rec_place != place)
        g_terra_rec_last[0] = g_terra_rec_last[1] = g_terra_rec_last[2] = -1;
    g_terra_rec_place = place; // BUG-0883
    g_terra_rec_until = H->time_seconds() + 30;
}

// GD-21 (BUG-1815): Determine planet ownership & enforce Rivals War + protected homeworld gates.
static bool local_owns_planet(uint32_t pid)
{
    if (!pid)
        return false;
    void* sr = star_record(pid & 0xFFFFFFu);
    uint32_t sp = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
    uint32_t mp = player_pol();
    return mp != 0xFFFFFFFFu && sp == mp && !spaceext::allies_own_mirror(pid);
}

static bool block_non_owner_homeworld(uint32_t pid)
{
    bool riv = space_rivals_active() || spaceext::rivals();
    return pid && spacerivals::should_block_non_owner_homeworld_action(
                      riv, spacerivals::is_protected_homeworld_planet(pid), local_owns_planet(pid));
}

static bool rivals_world_packet_allowed(uint8_t origin, uint32_t pid)
{
    bool riv = space_rivals_active() || spaceext::rivals();
    if (!riv || !pid)
        return true;
    bool prot = spacerivals::is_protected_homeworld_planet(pid);
    uint8_t owner_id = 0xFF;
    if (local_owns_planet(pid)) {
        owner_id = C.sess ? C.sess->my_id() : 0;
    } else {
        for (uint8_t id : spacemap::roster_ids()) {
            const spacemap::Roster* ro = spacemap::roster_of(id);
            if (!ro)
                continue;
            if (ro->home_planet == pid) {
                owner_id = id;
                break;
            }
            for (const auto& c : ro->colonies) {
                if (c.planet == pid) {
                    owner_id = id;
                    break;
                }
            }
            if (owner_id != 0xFF)
                break;
        }
    }
    bool sender_owns = (owner_id == origin);
    bool target_rival_owned = (owner_id != 0xFF && owner_id != origin) || (prot && !sender_owns);
    uint8_t check_target = (owner_id != 0xFF) ? owner_id : (C.sess ? C.sess->my_id() : 0);
    bool at_war = space_rivals_active()
                      ? rivals::at_war(check_target, origin)
                      : (spaceext::relation(check_target, origin) == spaceext::Relation::War);
    return spacerivals::allow_rivals_world_packet(riv, prot, sender_owns, target_rival_owned, at_war);
}

static void SK_THISCALL h_TerraA(void* tm, void* p, float d)
{
    if (!g_applying && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    note_terra(0, p, d);
    o_Terra[0](tm, p, d);
}
static void SK_THISCALL h_TerraW(void* tm, void* p, float d)
{
    if (!g_applying && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    note_terra(1, p, d);
    o_Terra[1](tm, p, d);
}
static void SK_THISCALL h_TerraT(void* tm, void* p, float d)
{
    if (!g_applying && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    note_terra(2, p, d);
    o_Terra[2](tm, p, d);
}

// BUG-0883: the record of the planet the player terraformed, sent while it changes
static void* active_planet_record()
{
    void* p = in_space() && a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
    void* rec = p && !IsBadReadPtr(p, 0x140) ? F<void*>(p, 0x13C) : nullptr;
    return rec && !IsBadReadPtr(rec, 0xBC) ? rec : nullptr;
}
// BUG-1155: a K_TERRA_REC was skipped by a player whose game had not generated that star's planets or was not in Space
// (BUG-1042's checks), and it is sent only while the planet changes (30 s): a player who was in an editor, far away
// or not yet in the session never got the terraforming, and a guest's terraforming never reached the host's record
// (so not its save) when the host had not generated that star. Now a skipped record waits and is applied once the
// planet exists here in Space; the host keeps the latest values of each planet (its own and its guests') and sends
// the ones of a star system to a partner who enters it, all of them to a partner who joins.
// `coop.fix space.terra_rec_late off`: skipped, sent only while it changes (0.7.14).
static bool g_terra_late_fix = true;
COOP_FIX("space.terra_rec_late", "BUG-1155", g_terra_late_fix,
         "space: a partner's terraforming reaches a game that generates that planet later or was outside Space, and a player who arrives later");
struct TerraVals {
    float v[3];
};
static std::unordered_map<uint32_t, TerraVals> g_terra_kept, g_terra_pending; // PlanetID -> record values
static std::unordered_map<uint8_t, uint32_t> g_terra_partner_star;           // host: partner -> its star (0 galaxy)
PLAYER_STATE("spacecoop.terra_partners", [](uint8_t id) { g_terra_partner_star.erase(id); },
             [](uint8_t id) -> size_t { return g_terra_partner_star.count(id); });
static uint32_t g_terra_epoch, g_terra_pended, g_terra_pend_applied, g_terra_resent;
static double g_terra_late_last;
constexpr size_t kTerraKeptMax = 64, kTerraPendingMax = 128;
static void terra_keep(uint32_t planet, const float v[3])
{
    if (!g_terra_late_fix || !spaceext::is_host() || !(planet & 0xFFFFFFu))
        return;
    if (g_terra_kept.size() >= kTerraKeptMax && !g_terra_kept.count(planet))
        g_terra_kept.erase(g_terra_kept.begin());
    g_terra_kept[planet] = {{v[0], v[1], v[2]}};
}
static void terra_rec_tick(double now)
{
    if (!g_terra_elsewhere_fix || !g_terra_rec_place || now > g_terra_rec_until || now - g_terra_rec_last_send < 1.0)
        return;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    void* rec = mine == g_terra_rec_place ? active_planet_record() : nullptr;
    if (!rec)
        return;
    float v[3] = {F<float>(rec, 0xB0), F<float>(rec, 0xB4), F<float>(rec, 0xB8)};
    bool changed = false;
    for (int i = 0; i < 3; i++)
        changed |= std::fabs(v[i] - g_terra_rec_last[i]) > 0.0005f;
    if (!changed)
        return;
    net::Writer w;
    wire::space_core::TerraRec{g_terra_rec_place, {v[0], v[1], v[2]}}.write(w);
    send(K_TERRA_REC, w);
    terra_keep(g_terra_rec_place & 0x3FFFFFFFu, v); // BUG-1155
    memcpy(g_terra_rec_last, v, sizeof v);
    g_terra_rec_last_send = now;
    g_terra_rec_until = now + 30;
    g_terra_rec_sent++;
}

static void terra_tick(double now)
{
    if (now - g_terra_last < 0.5)
        return;
    g_terra_last = now;
    terra_rec_tick(now);
    if (!g_terra_planet || (!g_terra_acc[0] && !g_terra_acc[1] && !g_terra_acc[2]))
        return;
    bool here = false;
    // BUG-1648: include Neutral/War rivals on the same planet so live terraforming animations sync in Space Rivals too.
    for (auto& p : partners_here(false))
        (void)p, here = true;
    if (here) {
        net::Writer w;
        wire::space_core::Terra{g_terra_planet, {g_terra_acc[0], g_terra_acc[1], g_terra_acc[2]}}.write(w);
        send(K_TERRA, w);
        g_terra_sent++;
    }
    g_terra_acc[0] = g_terra_acc[1] = g_terra_acc[2] = 0;
}

// BUG-0749: the planet's terrain data (planet +0x154) integrates the atmosphere / temperature deltas into the planet
// record (+0xB0 / +0xB4) only while its terraforming flag +0x2030 is on (0xC83280 -> 0xC7FC50): the game sets it when
// the player's own terraforming tool hits (0x1050BC0 -> 0xC7E490(data, 1)) and clears it when the change is done. A
// partner's deltas came without it, so they waited in +0x1FD4 / +0x1FD8 and the planet never changed on the partner's
// game (terra_got counted, the record stayed). Now the received deltas switch the flag on as a tool does.
// Off: the deltas only (0.7.11).
static bool g_terra_apply_fix = true;
COOP_FIX("space.terra_apply", "BUG-0749", g_terra_apply_fix,
         "space: a partner's terraforming switches the planet's terraforming on, so its deltas change the planet");
static uintptr_t a_TerraSetActive;
static uint32_t g_terra_enabled;

// BUG-1489 (audit SPC-15): K_TERRA's deltas went into the game unchecked (wire/space_core.h leaves non-finite values to
// the handler, and only apply_terra_rec checked them): a NaN from a modified peer passes `d != 0` and the terrain tick
// integrates it into the active planet's record (atmosphere / temperature / water NaN, saved with the world). Now a
// non-finite delta refuses the message and a finite one is clamped to +-1 (spacelogic::terra_delta). Honest games send
// small deltas of their own tools: no change for them. `coop.fix space.terra_finite off`: 0.7.16.1.
static bool g_terra_finite_fix = true;
COOP_FIX("space.terra_finite", "BUG-1489", g_terra_finite_fix,
         "space: a partner's terraforming change with a non-finite value is refused, a huge one clamped");
static uint32_t g_terra_refused;
static void apply_terra(uint32_t planet_place, const float d_in[3])
{
    const float* d = d_in;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    if (mine != planet_place || !a_TerraMgr || !a_ActivePlanet)
        return;
    void* tm = cdecl_call<void*>(a_TerraMgr);
    void* p = cdecl_call<void*>(a_ActivePlanet);
    if (!tm || !p)
        return;
    float dv[3] = {d[0], d[1], d[2]};
    if (g_terra_finite_fix) // BUG-1489: a modified peer's NaN / inf / huge value never reaches the planet
        for (int i = 0; i < 3; i++)
            if (!spacelogic::terra_delta(d[i], dv[i])) {
                g_terra_refused++;
                return;
            }
    d = dv;
    {
        callguard::Hold applying(g_applying);
        for (int i = 0; i < 3; i++)
            if (d[i] != 0 && o_Terra[i])
                o_Terra[i](tm, p, d[i]);
        if (g_terra_apply_fix && a_TerraSetActive && (d[0] != 0 || d[2] != 0)) { // BUG-0749
            void* data = !IsBadReadPtr(p, 0x158) ? F<void*>(p, 0x154) : nullptr;
            if (data && !IsBadReadPtr(data, 0x2034) && !F<uint8_t>(data, 0x2030)) {
                thiscall<void>(a_TerraSetActive, data, 1);
                g_terra_enabled++;
            }
        }
    }
    g_terra_got++;
}

// BUG-0883: a partner's planet record values after its own terraforming
// BUG-1042: a partner's K_TERRA_REC was written through cStarManager::GetPlanetRecord with no check: it indexes the star
// table with no bound and reads records[i] of a star whose planets this game never generated (count +0xAC = 0: the null
// read of BUG-0284), and it ran outside Space too. Now the star comes from the bounded star_record, its planets must be
// generated here and the planet index under their count, and the game must be in Space; else the record is skipped.
// `coop.fix space.terra_rec_checked off`: the unchecked call (0.7.13).
static bool g_terra_rec_checked_fix = true;
COOP_FIX("space.terra_rec_checked", "BUG-1042", g_terra_rec_checked_fix,
         "space: a partner's terraforming record of a star not generated here, a bad id or one outside Space is skipped");
static uint32_t g_terra_rec_skipped;
// the record of PlanetID `planet` (index << 24 | star) through the game, or null when the game would read past its data
static void* planet_record_checked(uint32_t planet)
{
    static uintptr_t get_rec = H->sym("Simulator::cStarManager::GetPlanetRecord");
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    if (!sm || !get_rec)
        return nullptr;
    if (g_terra_rec_checked_fix) {
        void* star = star_record(planet & 0xFFFFFFu);
        uint32_t i = (planet >> 24) & 0x3Fu;
        if (!in_space() || !star || IsBadReadPtr(star, 0xB0) || i >= F<uint8_t>(star, 0xAC)) {
            g_terra_rec_skipped++;
            return nullptr;
        }
    }
    return thiscall<void*>(get_rec, sm, planet & 0x3FFFFFFFu);
}
static bool apply_terra_rec(uint32_t planet_place, const float v[3])
{
    if (!g_terra_elsewhere_fix || !(planet_place & 0x40000000u) || !a_StarMgr)
        return true;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    void* rec = nullptr;
    if (mine == planet_place) {
        void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        void* data = p && !IsBadReadPtr(p, 0x158) ? F<void*>(p, 0x154) : nullptr;
        if (data && !IsBadReadPtr(data, 0x2034) && F<uint8_t>(data, 0x2030))
            return true; // terraforming runs here: the live deltas (K_TERRA) move this record
        rec = active_planet_record();
    } else
        rec = planet_record_checked(planet_place & 0x3FFFFFFFu);
    if (!rec || IsBadWritePtr(rec, 0xBC))
        return false; // not generated here / outside Space (BUG-1155: waits)
    for (int i = 0; i < 3; i++)
        if (std::isfinite(v[i]))
            F<float>(rec, 0xB0 + 4 * i) = i < 2 ? std::min(1.f, std::max(0.f, v[i])) : v[i];
    g_terra_rec_set++;
    return true;
}
static void on_terra_rec(uint32_t planet_place, const float v[3])
{
    g_terra_rec_got++;
    uint32_t id = planet_place & 0x3FFFFFFFu;
    terra_keep(id, v); // BUG-1155
    if (apply_terra_rec(planet_place, v)) {
        g_terra_pending.erase(id);
        return;
    }
    if (g_terra_late_fix && g_terra_rec_checked_fix && (g_terra_pending.count(id) || g_terra_pending.size() < kTerraPendingMax)) {
        g_terra_pending[id] = {{v[0], v[1], v[2]}};
        g_terra_pended++;
    }
}
static void send_terra_rec(uint32_t planet, const TerraVals& t)
{
    net::Writer w;
    wire::space_core::TerraRec{planet | 0x40000000u, {t.v[0], t.v[1], t.v[2]}}.write(w);
    send(K_TERRA_REC, w);
    g_terra_resent++;
}
static void send_terra_rec_to(uint8_t peer, uint32_t planet, const TerraVals& t)
{
    net::Writer w;
    wire::space_core::TerraRec{planet | 0x40000000u, {t.v[0], t.v[1], t.v[2]}}.write(w);
    send_to(peer, K_TERRA_REC, w);
    g_terra_resent++;
}

enum SuperweaponOp : uint8_t { SW_GENESIS = 1, SW_BUSTER_DET = 2, SW_BUSTER_FIN = 3, SW_MONOLITH = 4 };
static spacelogic::EpochSet g_destroyed_planets; // BUG-1785 (SPACE-02): Host ledger of Planet-Bustered planets for rejoin replay
constexpr size_t kDestroyedPlanetsMax = 128;
static std::unordered_map<uint64_t, std::string> g_custom_renames; // BUG-1787 (SPACE-21): ((is_star<<32)|id) -> UTF-8 name
static uint32_t g_custom_renames_epoch = 0;
constexpr size_t kCustomRenamesMax = 256;
static std::unordered_map<uint32_t, std::u16string> g_pending_planet_renames; // off-star planet renames awaiting generation
static uint32_t g_pending_planet_renames_epoch = 0;
constexpr size_t kPendingPlanetRenamesMax = 64;
static std::unordered_map<uint8_t, uint16_t> g_partner_ufo_flags; // BUG-1785 (VIS-16): peer -> active 10-bit UFO flag mask
static std::unordered_map<uint8_t, std::pair<void*, uint16_t>> g_partner_ufo_flags_applied;
static double g_rally_flag_until = 0.0; // BUG-1785 (SPACE-16): auto-expire Rally Call bit 3
static uint32_t g_rally_flag_epoch = 0;

static void record_destroyed_planet(uint32_t pid)
{
    if (!pid || !connected() || C.sess->role() != net::Role::Host)
        return;
    g_destroyed_planets.insert(spaceext::world_epoch(), pid, kDestroyedPlanetsMax);
}

static void record_custom_rename(uint8_t is_star, uint32_t id, const std::string& name)
{
    if (!id || name.empty() || !connected() || C.sess->role() != net::Role::Host)
        return;
    uint32_t ep = spaceext::world_epoch();
    if (g_custom_renames_epoch != ep) {
        g_custom_renames.clear();
        g_custom_renames_epoch = ep;
    }
    uint64_t k = ((uint64_t)(is_star ? 1u : 0u) << 32) | id;
    if (g_custom_renames.count(k) || g_custom_renames.size() < kCustomRenamesMax)
        g_custom_renames[k] = name;
}

// BUG-1736: Consolidated, deduplicated, paced per-peer unicast replay queue for K_STAR_SPECIES, K_STAR_GEN,
// K_TERRA_REC, destroyed planets (SPACE-02), and custom renames (SPACE-21) on guest join/rejoin so 3-4p joins
// never burst thousands of reliable packets synchronously.
struct PeerReplayState {
    std::deque<std::pair<uint32_t, wire::Key3>> species;
    std::deque<spacelogic::StarGenParams> star_gen;
    std::deque<std::pair<uint32_t, TerraVals>> terra;
    std::deque<uint32_t> busters;
    std::deque<std::pair<uint64_t, std::string>> renames;
    bool species_queued = false;
    bool star_gen_queued = false;
    bool terra_queued = false;
    bool busters_queued = false;
    bool renames_queued = false;
};
static std::unordered_map<uint8_t, PeerReplayState> g_peer_replay;
static double g_peer_replay_last = 0.0;

static void enqueue_buster_replay(uint8_t peer)
{
    if (!connected() || C.sess->role() != net::Role::Host || peer == 0)
        return;
    auto& pr = g_peer_replay[peer];
    if (pr.busters_queued)
        return;
    pr.busters_queued = true;
    g_destroyed_planets.drop_if_stale(spaceext::world_epoch());
    for (uint32_t pid : g_destroyed_planets.items)
        pr.busters.push_back(pid);
}

static void enqueue_rename_replay(uint8_t peer)
{
    if (!connected() || C.sess->role() != net::Role::Host || peer == 0)
        return;
    auto& pr = g_peer_replay[peer];
    if (pr.renames_queued)
        return;
    pr.renames_queued = true;
    uint32_t ep = spaceext::world_epoch();
    if (g_custom_renames_epoch != ep) {
        g_custom_renames.clear();
        g_custom_renames_epoch = ep;
        return;
    }
    for (const auto& [k, nm] : g_custom_renames)
        pr.renames.emplace_back(k, nm);
}

static void enqueue_star_species_replay(uint8_t peer)
{
    if (!connected() || !g_star_species_fix || C.sess->role() != net::Role::Host || peer == 0)
        return;
    auto& pr = g_peer_replay[peer];
    if (pr.species_queued)
        return;
    pr.species_queued = true;
    uint32_t ep = spaceext::world_epoch();
    std::lock_guard<std::mutex> lk(g_star_gen_mtx);
    star_species_sync_epoch_locked(ep);
    for (const auto& [sid, k] : g_star_species_cache)
        pr.species.emplace_back(sid, k);
}

static void enqueue_star_gen_replay(uint8_t peer)
{
    if (!connected() || !g_star_gen_sync_fix || C.sess->role() != net::Role::Host || peer == 0)
        return;
    auto& pr = g_peer_replay[peer];
    if (pr.star_gen_queued)
        return;
    pr.star_gen_queued = true;
    uint32_t ep = spaceext::world_epoch();
    std::lock_guard<std::mutex> lk(g_star_gen_mtx);
    g_star_gen.sync_epoch(ep);
    for (const auto& [sid, sg] : g_star_gen.entries)
        pr.star_gen.push_back(sg);
}

static void enqueue_terra_replay(uint8_t peer, uint32_t star_only)
{
    if (!connected() || !g_terra_late_fix || C.sess->role() != net::Role::Host || peer == 0)
        return;
    auto& pr = g_peer_replay[peer];
    if (!star_only) {
        if (pr.terra_queued)
            return;
        pr.terra_queued = true;
    }
    for (const auto& [id, t] : g_terra_kept)
        if (!star_only || (id & 0xFFFFFFu) == star_only)
            pr.terra.emplace_back(id, t);
}

static void peer_replay_tick(double now)
{
    if (!connected() || C.sess->role() != net::Role::Host || g_peer_replay.empty())
        return;
    if (now - g_peer_replay_last < 0.1)
        return;
    g_peer_replay_last = now;
    std::unordered_set<uint8_t> alive_peers;
    for (const auto& pl : C.sess->players())
        if (pl.id != 0)
            alive_peers.insert(pl.id);
    for (auto it = g_peer_replay.begin(); it != g_peer_replay.end();) {
        uint8_t peer = it->first;
        if (!alive_peers.count(peer)) {
            it = g_peer_replay.erase(it);
            continue;
        }
        auto& pr = it->second;
        if (C.sess->pending_to(peer) < 256u * 1024u) {
            for (int i = 0; i < 4 && !pr.star_gen.empty(); i++) {
                send_star_gen_to(peer, pr.star_gen.front());
                pr.star_gen.pop_front();
            }
            for (int i = 0; i < 4 && !pr.terra.empty(); i++) {
                auto [pid, tv] = pr.terra.front();
                pr.terra.pop_front();
                send_terra_rec_to(peer, pid, tv);
            }
            for (int i = 0; i < 8 && !pr.species.empty(); i++) {
                auto [sid, k] = pr.species.front();
                pr.species.pop_front();
                send_star_species_to(peer, sid, k);
            }
            for (int i = 0; i < 4 && !pr.busters.empty(); i++) {
                uint32_t pid = pr.busters.front();
                pr.busters.pop_front();
                net::Writer w;
                w.u8(SW_BUSTER_FIN);
                w.u32(pid);
                w.f32(0.f); w.f32(0.f); w.f32(0.f);
                send_to(peer, K_SUPERWEAPON, w);
            }
            for (int i = 0; i < 4 && !pr.renames.empty(); i++) {
                auto [k, nm] = pr.renames.front();
                pr.renames.pop_front();
                net::Writer w;
                w.u8((uint8_t)(k >> 32));
                w.u32((uint32_t)(k & 0xFFFFFFFFu));
                w.str8(nm);
                send_to(peer, K_ENTITY_RENAME, w);
            }
        }
        ++it;
    }
}

// BUG-1155: pending records once the planet exists here; the host's kept records for a partner that joins (all) or
// enters a star system (that star's)
static void terra_late_tick(double now)
{
    if (now - g_terra_late_last < 1.0)
        return;
    g_terra_late_last = now;
    uint32_t ep = spaceext::world_epoch();
    if (ep != g_terra_epoch) { // another Space world: other planets
        g_terra_kept.clear();
        g_terra_pending.clear();
        g_terra_partner_star.clear();
        g_peer_replay.clear();
        g_terra_epoch = ep;
    }
    if (!g_terra_late_fix || !connected())
        return;
    if (in_space()) {
        for (auto it = g_terra_pending.begin(); it != g_terra_pending.end();) {
            if (apply_terra_rec(it->first | 0x40000000u, it->second.v)) {
                g_terra_pend_applied++;
                it = g_terra_pending.erase(it);
            } else
                ++it;
        }
    }
    if (!spaceext::is_host() || !C.partners)
        return;
    std::unordered_map<uint8_t, uint32_t> seen;
    for (auto& p : C.partners()) {
        uint32_t s = (p.place & 0xC0000000u) ? (p.place & 0xFFFFFFu) : 0;
        seen[p.id] = s;
        auto it = g_terra_partner_star.find(p.id);
        bool joined = it == g_terra_partner_star.end();
        if (!joined && it->second == s)
            continue;
        if (joined) {
            enqueue_terra_replay(p.id, 0);
            if (g_star_gen_sync_fix)
                replay_star_gen_to(p.id);
            if (g_star_species_fix)
                replay_star_species_to(p.id);
            enqueue_buster_replay(p.id);
            enqueue_rename_replay(p.id);
        } else if (s) {
            enqueue_terra_replay(p.id, s);
        }
        if (s && g_star_species_fix && in_space()) {
            wire::Key3 cached{};
            bool have_cached = false;
            {
                std::lock_guard<std::mutex> lk(g_star_gen_mtx);
                star_species_sync_epoch_locked(ep);
                auto sp_it = g_star_species_cache.find(s);
                if (sp_it != g_star_species_cache.end()) {
                    cached = sp_it->second;
                    have_cached = true;
                }
            }
            if (have_cached) {
                send_star_species_to(p.id, s, cached);
            } else if (void* sr = star_record(s); sr && !IsBadReadPtr(sr, 0x84)) {
                uint32_t tech = F<uint32_t>(sr, 0x4C);
                wire::Key3 k;
                memcpy(k.v, (uint8_t*)sr + 0x74, 12);
                if (tech >= 2 && tech <= 5 && k.v[0]) {
                    {
                        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
                        if (g_star_species_cache.size() < 2048)
                            g_star_species_cache[s] = k;
                    }
                    send_star_species_to(p.id, s, k);
                    creations::share_world_species(k.v);
                }
            }
        }
    }
    g_terra_partner_star.swap(seen);
}

// ---------------- terrain sculpting and planet colouring (BUG-0763) ----------------
// docs/re/space.md#space-sculpt-colour. Sculpting: the tool's hit posts message 0x4A32D09 {+0 the terrain effect's
// instance id, +0x28 -> a Transform (0x38 bytes: +4 position, +0x10 scale, +0x14 3x3 rotation)}; the Space tool
// listener 0x1051860 hands it to the active terrain's vt 0x64 (0xFA71D0), which starts that terrain effect at the
// transform and keeps it in the sphere's list +0x798 (50 at most). Colouring: cToolStrategy::OnHit 0x10593B0 calls
// the active terrain's SetColors (vt 0x74: terrain ramp 1..64 or 0 = reset, two colour indices < 16, -1 = keep) with
// the tool's +0x248 / +0x250 / +0x24C. Both changed the planet in the user's game only; now each one goes to the
// partners as the game's own call (K_SCULPT: the message, K_COLOUR: the SetColors arguments) and a partner on the
// same planet repeats it. Only what follows a hit of the player's own tool goes out. Off: not sent (0.7.12 and before).
static bool g_terra_sculpt_fix = true;
COOP_FIX("space.terra_sculpt", "BUG-0763", g_terra_sculpt_fix,
         "space: terrain sculpting and planet colouring tools change the planet in the partners' games too");
constexpr uint32_t kMsgSculpt = 0x04A32D09;
constexpr uint32_t kMsgTerrainStamp = 0x05E667A2;  // BUG-1666: volcanoes, atmo/drought generators, ice storms, craters
constexpr uint32_t kMsgEcoMutate = 0x06116922;     // BUG-1669: eco mutation tool
constexpr uint32_t kMsgSanctuary = 0x0643D5CB;     // BUG-1666: wildlife sanctuary creation
constexpr uint32_t kMsgMonolithUplift = 0x0643D5CC;// BUG-1646: monolith uplift
constexpr uint32_t kMsgBusterFinish = 0x066605A6;  // BUG-1646: planet buster finish
constexpr uint32_t kMsgBusterDetonate = 0x0668AF00;// BUG-1646: planet buster detonation
constexpr uint32_t kMsgSupersizer = 0x06565534;    // BUG-1669: Supersizer / Epicize creature
[[maybe_unused]] constexpr uint32_t kMsgBeamDown = 0x05E4F788; // BUG-1669: SpaceGameUI Beam Down (not SpaceToolListener)
constexpr uint32_t kPropWildlifeSanctuary = 0x405DC1DFu;
constexpr double kSculptAfterHit = 5.0; // s after the own tool's hit in which a sculpting message is the player's
using ToolMsg_t = bool(SK_THISCALL*)(void*, uint32_t, uint32_t*);
using ToolHit_t = bool(SK_THISCALL*)(void*, void*, const float*, int, int);
using SetColors_t = void(SK_THISCALL*)(void*, int, uint32_t, uint32_t);
using GenesisHit_t = uint8_t(SK_THISCALL*)(void*, void*, const float*, int, int);
using GenesisStart_t = void(SK_THISCALL*)(void*, const float*);
using GenesisUpdate_t = void(SK_THISCALL*)(void*, uint32_t, uint32_t);
using PlaceBldg_t = void(__cdecl*)(uint32_t, const float*, float);
using PlaceUber_t = void(__cdecl*)(uint32_t, const float*);
using StartMonolith_t = void(SK_THISCALL*)(void*, void*);
static ToolMsg_t o_ToolMsg;
static ToolHit_t o_ToolHit;
static SetColors_t o_SetColors;
static GenesisHit_t o_GenesisHit;
static GenesisUpdate_t o_GenesisUpdate;
static PlaceBldg_t o_PlaceBldg;
static PlaceUber_t o_PlaceUber;
static uintptr_t a_TerrainActive, a_StartGenesis, a_StartMonolith, a_SpaceGamePtr;
static void* g_tool_listener;
static uintptr_t a_MsgMgr;
static bool g_probing_tool_listener = false;
CALL_GUARD("spacecoop.probing_tool_listener", g_probing_tool_listener);
static uint32_t g_tool_listener_probed_epoch = 0;
static spacelogic::EpochSet g_pending_busters; // BUG-1731: off-planet SW_BUSTER_FIN for ungenerated planets / Editor visits
constexpr size_t kPendingBustersMax = 64;

static void probe_tool_listener()
{
    if (g_tool_listener || !in_space() || !a_MsgMgr || !o_ToolMsg)
        return;
    void* mm = cdecl_call<void*>(a_MsgMgr);
    if (!mm)
        return;
    uint32_t dummy[12] = {};
    callguard::Hold probe(g_probing_tool_listener);
    vcall<void>(mm, 0x14 / 4, kMsgSculpt, (void*)dummy, (void*)nullptr); // MessageSend -> captures g_tool_listener safely
}
static int g_tool_hit_depth;  // inside a hit of the player's own tool
CALL_GUARD_DEPTH("spacecoop.tool_hit_depth", g_tool_hit_depth); // BUG-1047
static bool g_applying_world_tool = false;
CALL_GUARD("spacecoop.applying_world_tool", g_applying_world_tool);
static double g_own_hit_at = -100;
static uint32_t g_sculpt_seen, g_sculpt_sent, g_sculpt_got, g_sculpt_applied, g_colour_seen, g_colour_sent,
    g_colour_got, g_colour_applied, g_own_hits;
static float g_sculpt_last[3];

// BUG-1646 / BUG-1665 / BUG-1666: Superweapons (Genesis, Planet Buster, Monolith, Frenzy) and
// Planetary Buildings / Terrain Props / Wildlife Sanctuary replication.
// SuperweaponOp declared earlier for PeerReplayState replay.
enum PlaceObjOp : uint8_t { PO_BUILDING = 1, PO_UBER_TURRET = 2, PO_TERRAIN_STAMP = 3, PO_SANCTUARY = 4 };

struct QueuedPlaceObj {
    uint8_t origin = 0;
    uint8_t op = 0;
    uint32_t planet = 0;
    uint32_t prop_id = 0;
    float pos[3] = {};
    float scale = 1.0f;
    uint8_t xf[0x38] = {};
};
static std::unordered_map<uint32_t, std::vector<QueuedPlaceObj>> g_pending_place_objs;
static std::unordered_map<uint32_t, std::array<float, 3>> g_pending_monoliths;
// GD-22 (BUG-1815): Off-planet WC_DESTROY_CITY queue (applied on next planet visit if still at War & non-homeworld).
struct QueuedDestroyCity {
    uint32_t epoch = 0;
    uint32_t pid = 0;
    uint32_t apol = 0;
    uint8_t origin = 0;
    uint8_t is_pl = 0;
    net::Vec3 pos{};
};
static std::vector<QueuedDestroyCity> g_pending_destroy_cities;
static std::unordered_map<uint8_t, double> g_aoe_repair_rx_at; // GD-46: receiver-side AOE Repair 1.0s throttle per sender
static spacelogic::EpochQueue<std::function<void()>> g_deferred_world_ops;
static bool g_deferred_world_ops_queued = false;
constexpr size_t kDeferredWorldOpsMax = 128;
[[maybe_unused]] static uint32_t g_sw_tx, g_sw_rx, g_po_tx, g_po_rx;

static bool readable_vt(void* obj, size_t obj_bytes, size_t vt_bytes)
{
    if (!obj || !skg::readable(obj, obj_bytes))
        return false;
    void* vt = *(void**)obj;
    return vt && skg::readable(vt, vt_bytes);
}

static void clear_combatant_last_attacker(void* combat)
{
    if (!combat || !skg::readable(combat, 0x30))
        return;
    void* att = F<void*>(combat, 0x28);
    if (!att)
        return;
    F<void*>(combat, 0x28) = nullptr;
    if (readable_vt(att, 4, 0x68))
        skg::vcall<void>(att, 0x64 / 4); // cCombatant::Release (BUG-0930 / BUG-1695)
}

static void clear_city_combatant_attackers(void* city)
{
    if (!city || !skg::readable(city, 0x360))
        return;
    auto clear_vec = [](void* vec_ptr, uintptr_t comb_off) {
        void** b = F<void**>(vec_ptr, 0);
        void** e = F<void**>(vec_ptr, 4);
        if (!b || !e || e < b)
            return;
        size_t n = (size_t)(e - b);
        if (n == 0 || n > 128 || !skg::readable(b, n * sizeof(void*)))
            return;
        for (size_t i = 0; i < n; i++) {
            void* elem = b[i];
            if (elem && skg::readable(elem, comb_off + 0x30))
                clear_combatant_last_attacker((uint8_t*)elem + comb_off);
        }
    };
    clear_vec((uint8_t*)city + 0x340, 0x120); // cCity::mBuildings (cCombatant at +0x120)
    clear_vec((uint8_t*)city + 0x354, 0x588); // cCity::mTurrets (cCombatant at +0x588)
}

static void flush_deferred_world_ops(void*)
{
    g_deferred_world_ops_queued = false;
    auto ops = g_deferred_world_ops.take_if_epoch(spaceext::world_epoch());
    if (ops.empty() || !in_space() || !connected())
        return;
    for (auto& fn : ops) {
        if (!in_space() || !connected())
            break;
        fn();
    }
}

static void defer_world_op(std::function<void()> fn)
{
    uint32_t ep = spaceext::world_epoch();
    if (!ep)
        return;
    g_deferred_world_ops.push(ep, std::move(fn), kDeferredWorldOpsMax);
    if (!g_deferred_world_ops_queued && H) {
        g_deferred_world_ops_queued = true;
        H->run_outside_frame(flush_deferred_world_ops, nullptr);
    }
}

// BUG-1668: Space player weapon damage to cities/buildings/turrets/creatures (via cCombatant::TakeDamage),
// Gravitation Wave / lethal DestroyCity, and world-view colony ops (cSimulatorSpaceGame::HandleMessage 0x0100B730).
enum WorldCombatOp : uint8_t { WC_DAMAGE = 1, WC_DESTROY_CITY = 2, WC_COLONY_OP = 3, WC_PLAYER_FX = 4 };
static bool g_world_combat_fix = true;
COOP_FIX("space.world_combat", "BUG-1668", g_world_combat_fix,
         "space: sync player weapon damage to cities/buildings/turrets/creatures, DestroyCity, and world-view colony ops");
using CombatantDamage_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const float*, void*);
using SpaceGameMsg_t = uint32_t(SK_THISCALL*)(void*, uint32_t, int*);
static CombatantDamage_t o_CombatantDamage;
static SpaceGameMsg_t o_SpaceGameMsg;
static uintptr_t a_DestroyCity;
static bool g_applying_combat = false;
CALL_GUARD("spacecoop.applying_combat", g_applying_combat);
[[maybe_unused]] static uint32_t g_wc_tx, g_wc_rx;

static int SK_THISCALL h_CombatantDamage(void* combat, float dmg, uint32_t pol, int type, const float* dir,
                                         void* attacker)
{
    if (in_space() && connected() && !g_applying_combat && squadron::is_cosmetic_player_fx_hit(attacker))
        return 0; // BUG-1668 / BUG-1730: cosmetic partner weapon FX (incl. deferred projectiles/AoE/beams) never deals local damage
    int ret = o_CombatantDamage(combat, dmg, pol, type, dir, attacker);
    if (!g_world_combat_fix || g_applying_combat || !in_space() || !connected() || !(dmg > 0.f) || !std::isfinite(dmg))
        return ret;
    if (!combat || !readable_vt(combat, 0x40, 0x10))
        return ret;
    void* obj = skg::vcall<void*>(combat, 0x0C / 4);
    if (!obj || !skg::readable(obj, 0x28))
        return ret;
    uintptr_t off = (uintptr_t)combat - (uintptr_t)obj;
    if (off == 0 || off > 0x800 || off == kCombat)
        return ret; // kCombat (0x508) is cGameDataUFO, synced by squadron.cpp
    void* u = my_ufo();
    uint32_t me_pol = player_pol();
    bool from_me = (attacker && u && (attacker == (uint8_t*)u + kCombat || attacker == u)) ||
                   (!attacker && me_pol != 0xFFFFFFFFu && pol == me_pol);
    if (!from_me)
        return ret;
    uint32_t pid = active_planet_id_now();
    uint32_t noun = game::noun_id(obj);
    net::Vec3 pos;
    if (!pid || !spacelogic::is_valid_world_combat_target(noun, (uint16_t)off) || !game::object_position(obj, pos) ||
        !net::finite3(&pos.x))
        return ret;
    float d3[3] = {0.f, 0.f, 0.f};
    if (dir && skg::readable(dir, 12) && net::finite3(dir)) {
        d3[0] = dir[0]; d3[1] = dir[1]; d3[2] = dir[2];
    }
    net::Writer w;
    w.u8(WC_DAMAGE);
    w.u32(pid);
    w.u32(noun);
    w.u16((uint16_t)off);
    w.f32(pos.x); w.f32(pos.y); w.f32(pos.z);
    w.f32(dmg);
    w.u32((uint32_t)type);
    w.f32(d3[0]); w.f32(d3[1]); w.f32(d3[2]);
    send(K_WORLD_COMBAT, w);
    g_wc_tx++;
    return ret;
}

static void flush_active_planet_city_data(uint32_t pid);

static uint32_t SK_THISCALL h_SpaceGameMsg(void* sg, uint32_t msg, int* data)
{
    bool is_col_op = (msg == spacelogic::kColonyOpSell || msg == spacelogic::kColonyOpDemolish ||
                      msg == spacelogic::kColonyOpRepairHall || msg == spacelogic::kColonyOpDestroyHall);
    uint32_t pid = 0, noun = 0;
    net::Vec3 pos{};
    bool captured = false;
    if (is_col_op && g_world_combat_fix && !g_applying_combat && in_space() && connected() && sg &&
        skg::readable(sg, 0x20)) {
        void* target = F<void*>(sg, 0x18);
        if (target && skg::readable(target, 0x28)) {
            // For Demolish Colony (0x035EEE4D), spaceGame+0x18 is the selected building: resolve its cCity.
            if (msg == spacelogic::kColonyOpDemolish && readable_vt(target, 0x28, 0x34)) {
                void* comm = skg::vcall<void*>(target, 0x30 / 4);
                void* city = comm ? game::cast(comm, spacelogic::kCityType) : game::cast(target, spacelogic::kCityType);
                if (city && skg::readable(city, 0x28))
                    target = city;
            }
            pid = active_planet_id_now();
            noun = game::noun_id(target);
            if (pid && spacelogic::is_valid_colony_op(msg, noun) && game::object_position(target, pos) &&
                net::finite3(&pos.x))
                captured = true;
        }
    }
    uint32_t res = o_SpaceGameMsg(sg, msg, data);
    if (captured) {
        net::Writer w;
        w.u8(WC_COLONY_OP);
        w.u32(pid);
        w.u32(msg);
        w.u32(noun);
        w.f32(pos.x); w.f32(pos.y); w.f32(pos.z);
        send(K_WORLD_COMBAT, w);
        g_wc_tx++;
        // BUG-1869: persist Space Together world-view Sell Building, Demolish Colony, and Destroy Hall edits
        // into cCityData and trigger K_COLONY city-blob sync so Host persists them even while off-planet.
        if (!space_rivals_active() && (msg == spacelogic::kColonyOpSell || msg == spacelogic::kColonyOpDemolish ||
                                       msg == spacelogic::kColonyOpDestroyHall)) {
            spacemap::sync_colony_cities_now(pid);
            defer_world_op([pid]() {
                if (!space_rivals_active()) {
                    flush_active_planet_city_data(pid);
                    spacemap::sync_colony_cities_now(pid);
                }
            });
        }
    }
    return res;
}

// ---------------- BUG-1669: unhooked Space tools & BUG-1672: live planet/star renames ----------------
enum ToolFxOp : uint8_t {
    TFX_UFO_FLAG = 1,
    TFX_SOOTHING_SONG = 2,
    TFX_MIND_ERASE = 3,
    TFX_ABDUCT = 4,
    TFX_DROP_CARGO = 5,
    TFX_AOE_REPAIR = 6,
    TFX_RALLY_CALL = 7,
    TFX_STATIC_CLING = 8,
    TFX_SUPERSIZER = 9,
    TFX_HOLOGRAM = 10,
    TFX_CROP_CIRCLE = 11,
    TFX_BEAM_DOWN = 12,
    TFX_STORE_TRADE = 13,
};
static bool g_tools_sync_fix = true;
COOP_FIX("space.tools_sync", "BUG-1669", g_tools_sync_fix,
         "space: sync Cloak, Soothing Song, Mind Erase, Static Cling, Abduct, Drop Cargo, AOE Repair, Rally Call, Supersizer, Hologram, Crop Circles, and Beam Down");
static bool g_rename_sync_fix = true;
COOP_FIX("space.rename_sync", "BUG-1672", g_rename_sync_fix,
         "space: sync live Planet and Star renames across partners");
static bool g_applying_tool_fx = false;
CALL_GUARD("spacecoop.applying_tool_fx", g_applying_tool_fx);
static bool g_applying_rename = false;
CALL_GUARD("spacecoop.applying_rename", g_applying_rename);
[[maybe_unused]] static uint32_t g_tfx_tx, g_tfx_rx, g_rename_tx, g_rename_rx;

using UFOSetFlag_t = void(SK_THISCALL*)(void*, uint32_t, uint8_t);
using SoothingSong_t = void(SK_THISCALL*)(void*);
using StrategyHit_t = uint8_t(SK_THISCALL*)(void*, void*, const float*, int, int);
using StrategyFire_t = uint8_t(SK_THISCALL*)(void*, void*, const float*, int);
using StoreCommit_t = void(SK_THISCALL*)(void*);
using RecordSetName_t = void(SK_THISCALL*)(void*, const void*);
static UFOSetFlag_t o_UFOSetFlag;
static SoothingSong_t o_SoothingSong;
static StrategyHit_t o_MindEraseHit, o_AbductHit, o_HologramHit, o_CropCircleHit;
static StrategyFire_t o_GlobalMindEraseFire, o_DropCargoFire, o_RepairAOEFire, o_RallyCallFire;
static StoreCommit_t o_StoreCommit;
static RecordSetName_t o_PlanetSetName, o_StarSetName;
static uintptr_t a_NounMgrSpace, a_AllCitiesSpace, a_WriteCityDataSpace;
static double g_last_aoe_repair_at = -100.0, g_last_rally_at = -100.0, g_last_drop_at = -100.0;

// BUG-1869: flush live player cCity objects on active planet `pid` into their cCityData records so
// spacemap::sync_colony_cities_now(pid) uploads post-Sell/Demolish/DestroyHall layouts immediately.
static void flush_active_planet_city_data(uint32_t pid)
{
    if (!pid || !in_space() || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
        return;
    if (!a_NounMgrSpace || !a_AllCitiesSpace || !a_WriteCityDataSpace)
        return;
    uint32_t mp = player_pol();
    if (mp == 0 || mp == 0xFFFFFFFFu)
        return;
    void* nm = cdecl_call<void*>(a_NounMgrSpace);
    void* vec = nm ? thiscall<void*>(a_AllCitiesSpace, nm) : nullptr;
    if (!vec || !skg::readable(vec, 8))
        return;
    void** b = F<void**>(vec, 0);
    void** e = F<void**>(vec, 4);
    if (!b || !e || e <= b)
        return;
    size_t n = std::min<size_t>((size_t)(e - b), 256);
    if (!skg::readable(b, n * sizeof(void*)))
        return;
    for (size_t i = 0; i < n; i++) {
        void* city = b[i];
        if (!city || !skg::readable(city, 0x348) || F<uint32_t>(city, 0x30) != mp)
            continue;
        void* cd = F<void*>(city, 0x2F0);
        if (cd && skg::readable(cd, 0xC4))
            thiscall<void>(a_WriteCityDataSpace, city);
    }
}

static void SK_THISCALL h_UFOSetFlag(void* ufo, uint32_t bit, uint8_t on)
{
    o_UFOSetFlag(ufo, bit, on);
    if (g_applying_tool_fx || !g_tools_sync_fix || !in_space() || !connected() || bit >= 10 || ufo != my_ufo())
        return;
    uint32_t place = C.my_place ? C.my_place() : 0u;
    if (!place)
        return;
    net::Writer w;
    w.u8(TFX_UFO_FLAG);
    w.u32(place);
    w.u8((uint8_t)bit);
    w.u8(on ? 1u : 0u);
    send(K_TOOL_FX, w);
    g_tfx_tx++;
}

static void SK_THISCALL h_SoothingSong(void* player)
{
    o_SoothingSong(player);
    if (g_applying_tool_fx || !g_tools_sync_fix || !in_space() || !connected() || space_rivals_active())
        return;
    net::Writer w;
    w.u8(TFX_SOOTHING_SONG);
    w.u32(active_planet_id_now());
    send(K_TOOL_FX, w);
    g_tfx_tx++;
}

static uint8_t SK_THISCALL h_MindEraseHit(void* strat, void* tool, const float* pos, int hit, int a4)
{
    uint8_t ok = o_MindEraseHit(strat, tool, pos, hit, a4);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected() && pos && skg::readable(pos, 12) &&
        net::finite3(pos)) {
        uint32_t pid = active_planet_id_now();
        if (pid) {
            net::Writer w;
            w.u8(TFX_MIND_ERASE);
            w.u32(pid);
            w.u8(0); // local
            w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_GlobalMindEraseFire(void* strat, void* tool, const float* aim, int dt)
{
    uint8_t ok = o_GlobalMindEraseFire(strat, tool, aim, dt);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected()) {
        uint32_t pid = active_planet_id_now();
        if (pid) {
            net::Writer w;
            w.u8(TFX_MIND_ERASE);
            w.u32(pid);
            w.u8(1); // global
            w.f32(0.f); w.f32(0.f); w.f32(0.f);
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_AbductHit(void* strat, void* tool, const float* pos, int hit, int a4)
{
    // Capture nearest non-UFO abductable object before OnHit removes/abducts it.
    struct Cand {
        net::Vec3 at;
        void* ufo;
        float best = 10.f;
        void* obj = nullptr;
        uint32_t noun = 0;
        net::Vec3 opos{};
    } cand{};
    bool check = !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected() && pos &&
                 skg::readable(pos, 12) && net::finite3(pos);
    if (check) {
        cand.at = {pos[0], pos[1], pos[2]};
        cand.ufo = my_ufo();
        game::for_each_object(
            [](void* o, uint32_t n, void* u) {
                auto& c = *(Cand*)u;
                if (o == c.ufo || n == spacelogic::kUfoNoun || !spacelogic::is_abductable_noun(n))
                    return true;
                net::Vec3 p;
                if (skg::readable(o, 0x24) && !F<uint8_t>(o, 0x21) && game::object_position(o, p) &&
                    net::finite3(&p.x)) {
                    float d = net::dist(p, c.at);
                    if (d < c.best) {
                        c.best = d;
                        c.obj = o;
                        c.noun = n;
                        c.opos = p;
                    }
                }
                return true;
            },
            &cand);
    }
    uint8_t ok = o_AbductHit(strat, tool, pos, hit, a4);
    if (ok && check && cand.obj && cand.noun) {
        bool gone = !skg::readable(cand.obj, 0x24) || F<uint8_t>(cand.obj, 0x21) != 0;
        uint32_t pid = active_planet_id_now();
        if (gone && pid) {
            net::Writer w;
            w.u8(TFX_ABDUCT);
            w.u32(pid);
            w.u32(cand.noun);
            w.f32(cand.opos.x); w.f32(cand.opos.y); w.f32(cand.opos.z);
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_DropCargoFire(void* strat, void* tool, const float* aim, int dt)
{
    uint8_t ok = o_DropCargoFire(strat, tool, aim, dt);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected()) {
        double now = H->time_seconds();
        if (now - g_last_drop_at >= 0.5) {
            g_last_drop_at = now;
            spaceext::sync_eco_active_planet_now();
            uint32_t pid = active_planet_id_now();
            if (pid && aim && skg::readable(aim, 12) && net::finite3(aim)) {
                net::Writer w;
                w.u8(TFX_DROP_CARGO);
                w.u32(pid);
                w.f32(aim[0]); w.f32(aim[1]); w.f32(aim[2]);
                send(K_TOOL_FX, w);
                g_tfx_tx++;
            }
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_RepairAOEFire(void* strat, void* tool, const float* aim, int dt)
{
    uint8_t ok = o_RepairAOEFire(strat, tool, aim, dt);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected() && coop_bonuses_allowed()) {
        double now = H->time_seconds();
        uint32_t place = C.my_place ? C.my_place() : 0u;
        void* u = my_ufo();
        if (place && u && skg::readable(u, kPos + 12) && spacelogic::aoe_repair_ready(g_last_aoe_repair_at, now)) {
            g_last_aoe_repair_at = now;
            net::Writer w;
            w.u8(TFX_AOE_REPAIR);
            w.u32(place);
            w.f32(F<float>(u, kPos)); w.f32(F<float>(u, kPos + 4)); w.f32(F<float>(u, kPos + 8));
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_RallyCallFire(void* strat, void* tool, const float* aim, int dt)
{
    uint8_t ok = o_RallyCallFire(strat, tool, aim, dt);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected() && coop_bonuses_allowed()) {
        double now = H->time_seconds();
        uint32_t place = C.my_place ? C.my_place() : 0u;
        void* u = my_ufo();
        if (place && u && skg::readable(u, kPos + 12) && now - g_last_rally_at >= 0.5) {
            g_last_rally_at = now;
            net::Writer w;
            w.u8(TFX_RALLY_CALL);
            w.u32(place);
            w.f32(F<float>(u, kPos)); w.f32(F<float>(u, kPos + 4)); w.f32(F<float>(u, kPos + 8));
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_HologramHit(void* strat, void* tool, const float* pos, int hit, int a4)
{
    uint8_t ok = o_HologramHit(strat, tool, pos, hit, a4);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected() && pos && skg::readable(pos, 12) &&
        net::finite3(pos)) {
        uint32_t pid = active_planet_id_now();
        if (pid) {
            net::Writer w;
            w.u8(TFX_HOLOGRAM);
            w.u32(pid);
            w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static uint8_t SK_THISCALL h_CropCircleHit(void* strat, void* tool, const float* pos, int hit, int a4)
{
    uint8_t ok = o_CropCircleHit(strat, tool, pos, hit, a4);
    if (ok && !g_applying_tool_fx && g_tools_sync_fix && in_space() && connected() && pos && skg::readable(pos, 12) &&
        net::finite3(pos)) {
        uint32_t pid = active_planet_id_now();
        if (pid) {
            net::Writer w;
            w.u8(TFX_CROP_CIRCLE);
            w.u32(pid);
            w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
    }
    return ok;
}

static void SK_THISCALL h_StoreCommit(void* store)
{
    o_StoreCommit(store);
    if (g_applying_tool_fx || !g_tools_sync_fix || !in_space() || !connected() || space_rivals_active())
        return;
    uint32_t place = C.my_place ? C.my_place() : 0u;
    uint32_t sid = star_of(place);
    if (sid) {
        net::Writer w;
        w.u8(TFX_STORE_TRADE);
        w.u32(sid);
        send(K_TOOL_FX, w);
        g_tfx_tx++;
    }
}

static std::string read_eastl_u16_utf8(const void* str16)
{
    if (!str16 || !skg::readable(str16, 8))
        return {};
    const uint16_t* b = F<const uint16_t*>((void*)str16, 0);
    const uint16_t* e = F<const uint16_t*>((void*)str16, 4);
    if (!b || !e || e <= b || e - b > 64 || !skg::readable(b, (size_t)(e - b) * 2))
        return {};
    std::string out;
    for (const uint16_t* p = b; p < e; p++) {
        uint16_t c = *p;
        if (c < 0x80)
            out += (char)c;
        else if (c < 0x800) {
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
        } else {
            out += (char)(0xE0 | (c >> 12));
            out += (char)(0x80 | ((c >> 6) & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

static std::u16string utf8_to_u16(const std::string& s)
{
    std::u16string out;
    size_t i = 0;
    while (i < s.size() && out.size() < 64) {
        uint8_t c = (uint8_t)s[i];
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | ((uint8_t)s[i + 1] & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) | (((uint8_t)s[i + 1] & 0x3F) << 6) | ((uint8_t)s[i + 2] & 0x3F);
            i += 3;
        } else {
            i += 1;
            continue;
        }
        if (cp <= 0xFFFF)
            out.push_back((char16_t)cp);
    }
    return out;
}

static void SK_THISCALL h_PlanetSetName(void* planet_rec, const void* str16)
{
    o_PlanetSetName(planet_rec, str16);
    // BUG-1787 (SPACE-21): suppress procedural generation renames during RequirePlanetsForStar and off-main calls.
    if (g_applying_rename || gen().generating || !game::on_main() || !g_rename_sync_fix || !in_space() ||
        !connected() || !planet_rec || !skg::readable(planet_rec, 0x188))
        return;
    uint32_t pid = F<uint32_t>(planet_rec, 0x184);
    std::string name = read_eastl_u16_utf8(str16);
    if (!pid || name.empty())
        return;
    record_custom_rename(0, pid, name);
    net::Writer w;
    w.u8(0); // planet
    w.u32(pid);
    w.str8(name);
    send(K_ENTITY_RENAME, w);
    g_rename_tx++;
}

static void SK_THISCALL h_StarSetName(void* star_rec, const void* str16)
{
    o_StarSetName(star_rec, str16);
    // BUG-1787 (SPACE-21): suppress procedural generation renames during RequirePlanetsForStar and off-main calls.
    if (g_applying_rename || gen().generating || !game::on_main() || !g_rename_sync_fix || !in_space() ||
        !connected() || !star_rec || !skg::readable(star_rec, 0x74))
        return;
    uint32_t sid = F<uint32_t>(star_rec, 0x70);
    std::string name = read_eastl_u16_utf8(str16);
    if (!sid || name.empty())
        return;
    record_custom_rename(1, sid, name);
    net::Writer w;
    w.u8(1); // star
    w.u32(sid);
    w.str8(name);
    send(K_ENTITY_RENAME, w);
    g_rename_tx++;
}

static void* active_high_lod()
{
    void* sg = (a_SpaceGamePtr && skg::readable((void*)a_SpaceGamePtr, 4)) ? *(void**)a_SpaceGamePtr : nullptr;
    return (sg && skg::readable(sg, 0x58)) ? F<void*>(sg, 0x54) : nullptr;
}

uint32_t active_planet_id_now()
{
    void* rec = active_planet_record();
    return (rec && skg::readable(rec, 0x188)) ? F<uint32_t>(rec, 0x184) : 0u;
}

static uint8_t SK_THISCALL h_GenesisHit(void* self, void* tool, const float* pos, int hit, int a4)
{
    uint8_t ok = o_GenesisHit(self, tool, pos, hit, a4);
    if (ok && !g_applying_world_tool && in_space() && connected() && pos && skg::readable(pos, 12)) {
        uint32_t pid = active_planet_id_now();
        if (pid && net::finite3(pos)) {
            net::Writer w;
            w.u8(SW_GENESIS);
            w.u32(pid);
            w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
            send(K_SUPERWEAPON, w);
            g_sw_tx++;
            // Kick K_TERRA_REC streaming immediately so off-planet partners receive the T3 terraforming too.
            g_terra_rec_place = pid | 0x40000000u;
            g_terra_rec_last[0] = g_terra_rec_last[1] = g_terra_rec_last[2] = -1.f;
            g_terra_rec_until = H->time_seconds() + 30.0;
        }
    }
    return ok;
}

static void SK_THISCALL h_GenesisUpdate(void* highLOD, uint32_t dtLo, uint32_t dtHi)
{
    // BUG-1665: during Genesis Device wave, allow space_eco.cpp to capture & sync PlanetEco_AddPlant/AddAnimal
    // calls with player_flag == 0, and keep K_TERRA_REC streaming T3 atmo/temp to all partners.
    bool sync = !g_applying_world_tool && in_space() && connected();
    if (sync)
        spaceext::set_genesis_eco_active(true);
    o_GenesisUpdate(highLOD, dtLo, dtHi);
    if (sync) {
        spaceext::set_genesis_eco_active(false);
        uint32_t pid = active_planet_id_now();
        if (pid) {
            g_terra_rec_place = pid | 0x40000000u;
            g_terra_rec_until = H->time_seconds() + 30.0;
        }
    }
}

static void __cdecl h_PlaceBldg(uint32_t prop_id, const float* pos, float scale)
{
    if (!g_applying_world_tool && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    o_PlaceBldg(prop_id, pos, scale);
    if (g_applying_world_tool || !in_space() || !connected() || !pos || !skg::readable(pos, 12))
        return;
    uint32_t pid = active_planet_id_now();
    if (!pid || !prop_id || !net::finite3(pos) || !std::isfinite(scale))
        return;
    net::Writer w;
    w.u8(PO_BUILDING);
    w.u32(pid);
    w.u32(prop_id);
    w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
    w.f32(scale);
    send(K_PLACE_OBJECT, w);
    g_po_tx++;
}

static void __cdecl h_PlaceUber(uint32_t prop_id, const float* pos)
{
    if (!g_applying_world_tool && in_space() && connected() && block_non_owner_homeworld(active_planet_id_now()))
        return;
    o_PlaceUber(prop_id, pos);
    if (g_applying_world_tool || !in_space() || !connected() || !pos || !skg::readable(pos, 12))
        return;
    uint32_t pid = active_planet_id_now();
    if (!pid || !prop_id || !net::finite3(pos))
        return;
    net::Writer w;
    w.u8(PO_UBER_TURRET);
    w.u32(pid);
    w.u32(prop_id);
    w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
    w.f32(1.0f);
    send(K_PLACE_OBJECT, w);
    g_po_tx++;
}

static void apply_place_obj_now(const QueuedPlaceObj& q)
{
    callguard::Depth ra(spaceext::remote_action_depth());
    callguard::Hold guard(g_applying_world_tool);
    if (q.op == PO_BUILDING && o_PlaceBldg) {
        o_PlaceBldg(q.prop_id, q.pos, q.scale);
        if (q.prop_id == kPropWildlifeSanctuary) {
            if (void* rec = active_planet_record(); rec && skg::readable(rec, 0x30))
                F<uint32_t>(rec, 0x2C) |= 0x800u;
        }
    } else if (q.op == PO_UBER_TURRET && o_PlaceUber) {
        o_PlaceUber(q.prop_id, q.pos);
    } else if (q.op == PO_TERRAIN_STAMP && o_ToolMsg) {
        if (!g_tool_listener)
            probe_tool_listener();
        if (!g_tool_listener)
            return;
        uint8_t xf[0x38];
        memcpy(xf, q.xf, sizeof xf);
        uint32_t m[11] = {};
        m[0] = q.prop_id;
        m[10] = (uint32_t)(uintptr_t)xf;
        callguard::Hold app(g_applying);
        o_ToolMsg(g_tool_listener, kMsgTerrainStamp, m);
    } else if (q.op == PO_SANCTUARY) {
        if (void* rec = active_planet_record(); rec && skg::readable(rec, 0x30))
            F<uint32_t>(rec, 0x2C) |= 0x800u;
        if (o_ToolMsg) {
            if (!g_tool_listener)
                probe_tool_listener();
            if (!g_tool_listener)
                return;
            uint8_t xf[0x38];
            memcpy(xf, q.xf, sizeof xf);
            uint32_t m[11] = {};
            m[0] = q.prop_id;
            m[10] = (uint32_t)(uintptr_t)xf;
            callguard::Hold app(g_applying);
            o_ToolMsg(g_tool_listener, kMsgSanctuary, m);
        }
    }
}

// BUG-1785 (SPACE-02): replicate real Planet Buster finish state off-planet, verified in SporeApp.exe 0x01004CF0:
// cPlanetRecord::SetDestroyed (0x00B8DAA0) sets +0x2C |= 0x100 (NOT 0x4, which is IsMoon 0x00B8DC10),
// cPlanetRecord_SetTechLevel(rec, 0) (0x00C70870) clears tech/cities/civs & updates star empire ownership,
// and cStarRecord 0x00BB9DB0 sets star +0x5C |= 0x40.
static bool apply_destroyed_planet_record(uint32_t pid)
{
    void* rec = in_space() ? planet_record_checked(pid) : nullptr;
    if (!rec || !skg::readable(rec, 0x198))
        return false;
    F<uint32_t>(rec, 0x2C) |= 0x100u;
    if (a_SetTechLevel) {
        callguard::Depth ra(spaceext::remote_action_depth());
        callguard::Hold guard(g_applying_world_tool);
        cdecl_call<void>(a_SetTechLevel, rec, 0);
    } else {
        F<int>(rec, 0x194) = 0;
    }
    if (void* sr = star_record(pid & 0xFFFFFFu); sr && skg::readable(sr, 0x60))
        F<uint32_t>(sr, 0x5C) |= 0x40u;
    return true;
}

static void world_tools_tick()
{
    if (!in_space() || !connected())
        return;
    uint32_t ep = spaceext::world_epoch();
    // BUG-1731: proactively resolve SpaceToolListener once per Space world epoch so partners who
    // have not used a tool locally still receive PO_TERRAIN_STAMP, PO_SANCTUARY, SW_BUSTER, TFX_SUPERSIZER.
    if (!g_tool_listener && ep && g_tool_listener_probed_epoch != ep) {
        g_tool_listener_probed_epoch = ep;
        defer_world_op([]() { probe_tool_listener(); });
    }
    // BUG-1731 / BUG-1785 (SPACE-02): drain queued off-planet SW_BUSTER_FIN destructions outside Present
    // once planet records exist / back in Space (never setting IsMoon bit 0x4).
    if (!g_pending_busters.empty()) {
        g_pending_busters.drop_if_stale(ep);
        for (auto it = g_pending_busters.items.begin(); it != g_pending_busters.items.end();) {
            uint32_t bpid = *it;
            if (planet_record_checked(bpid)) {
                it = g_pending_busters.items.erase(it);
                defer_world_op([bpid]() {
                    if (!apply_destroyed_planet_record(bpid))
                        g_pending_busters.insert(spaceext::world_epoch(), bpid, kPendingBustersMax);
                });
            } else {
                ++it;
            }
        }
    }
    // BUG-1787 (SPACE-21): drain queued custom planet renames once planet records exist.
    if (!g_pending_planet_renames.empty()) {
        if (g_pending_planet_renames_epoch != ep) {
            g_pending_planet_renames.clear();
            g_pending_planet_renames_epoch = ep;
        } else if (o_PlanetSetName) {
            for (auto it = g_pending_planet_renames.begin(); it != g_pending_planet_renames.end();) {
                if (planet_record_checked(it->first)) {
                    uint32_t rpid = it->first;
                    std::u16string u16 = std::move(it->second);
                    it = g_pending_planet_renames.erase(it);
                    defer_world_op([rpid, u16 = std::move(u16)]() {
                        if (!g_rename_sync_fix || !in_space() || !o_PlanetSetName)
                            return;
                        if (void* pr = planet_record_checked(rpid)) {
                            const char16_t* view[2] = {u16.data(), u16.data() + u16.size()};
                            g_rename_rx++;
                            callguard::Depth ra(spaceext::remote_action_depth());
                            callguard::Hold rg(g_applying_rename);
                            o_PlanetSetName(pr, view);
                        }
                    });
                } else {
                    ++it;
                }
            }
        }
    }
    // BUG-1785 (SPACE-16): auto-expire partner Rally Call flag (bit 3) after 30s or world change.
    if (g_rally_flag_until > 0.0 && H && (H->time_seconds() >= g_rally_flag_until || ep != g_rally_flag_epoch)) {
        g_rally_flag_until = 0.0;
        if (o_UFOSetFlag && my_ufo()) {
            defer_world_op([]() {
                if (void* u = my_ufo(); u && o_UFOSetFlag) {
                    callguard::Hold g(g_applying_tool_fx);
                    o_UFOSetFlag(u, 3, 0);
                }
            });
        }
    }
    // BUG-1785 (VIS-16): re-apply active partner UFO flags (cloak/shield) whenever their puppet spawns/transitions here.
    if (g_tools_sync_fix && o_UFOSetFlag && !g_partner_ufo_flags.empty()) {
        for (const auto& [peer_id, mask] : g_partner_ufo_flags) {
            void* pup = squadron::puppet_of(peer_id);
            if (!modes::space_puppet_ok(pup)) {
                g_partner_ufo_flags_applied.erase(peer_id);
                continue;
            }
            auto it = g_partner_ufo_flags_applied.find(peer_id);
            if (it == g_partner_ufo_flags_applied.end() || it->second.first != pup || it->second.second != mask) {
                uint16_t prev = (it != g_partner_ufo_flags_applied.end() && it->second.first == pup) ? it->second.second : 0u;
                g_partner_ufo_flags_applied[peer_id] = {pup, mask};
                defer_world_op([peer_id, mask, prev]() {
                    if (!g_tools_sync_fix || !o_UFOSetFlag)
                        return;
                    void* p = squadron::puppet_of(peer_id);
                    if (!modes::space_puppet_ok(p))
                        return;
                    callguard::Hold g(g_applying_tool_fx);
                    for (uint32_t b = 0; b < 10; b++) {
                        uint16_t bit = (uint16_t)(1u << b);
                        if ((mask & bit) != (prev & bit))
                            o_UFOSetFlag(p, b, (mask & bit) ? 1u : 0u);
                    }
                });
            }
        }
    }
    uint32_t pid = active_planet_id_now();
    if (!pid || !a_Context || cdecl_call<int>(a_Context) != 0)
        return;
    auto pit = g_pending_place_objs.find(pid);
    if (pit != g_pending_place_objs.end()) {
        auto list = std::move(pit->second);
        g_pending_place_objs.erase(pit);
        for (const auto& q : list) {
            if (!rivals_world_packet_allowed(q.origin, q.planet))
                continue;
            defer_world_op([q]() {
                if (a_Context && cdecl_call<int>(a_Context) == 0 && active_planet_id_now() == q.planet &&
                    rivals_world_packet_allowed(q.origin, q.planet))
                    apply_place_obj_now(q);
            });
        }
    }
    // GD-22 (BUG-1815): Drain queued off-planet WC_DESTROY_CITY actions upon landing on that planet.
    if (!g_pending_destroy_cities.empty() && a_DestroyCity) {
        std::vector<QueuedDestroyCity> keep;
        for (const auto& dc : g_pending_destroy_cities) {
            if (dc.epoch && ep && dc.epoch != ep)
                continue;
            if (dc.pid != pid) {
                keep.push_back(dc);
                continue;
            }
            if (spacerivals::is_protected_homeworld_planet(pid) || !rivals_world_packet_allowed(dc.origin, pid))
                continue;
            defer_world_op([dc]() {
                if (!g_world_combat_fix || !a_DestroyCity || !a_Context || cdecl_call<int>(a_Context) != 0 ||
                    active_planet_id_now() != dc.pid || spacerivals::is_protected_homeworld_planet(dc.pid) ||
                    !rivals_world_packet_allowed(dc.origin, dc.pid))
                    return;
                void* hl = active_high_lod();
                void* city = game::find_object(spacelogic::kCityNoun, dc.pos, 25.f);
                if (hl && city) {
                    uint32_t cpol = skg::readable(city, 0x34) ? F<uint32_t>(city, 0x30) : 0xFFFFFFFFu;
                    uint32_t eff_pol =
                        dc.is_pl ? spacelogic::remote_attack_pol(space_rivals_active(), player_pol(),
                                                                 spaceallies::mirror_pol_of(dc.origin), cpol)
                                 : dc.apol;
                    g_wc_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold cg(g_applying_combat);
                    thiscall<void>(a_DestroyCity, hl, city, eff_pol);
                }
            });
        }
        g_pending_destroy_cities = std::move(keep);
    }
    auto mit = g_pending_monoliths.find(pid);
    if (mit != g_pending_monoliths.end()) {
        g_pending_monoliths.erase(mit);
        defer_world_op([pid]() {
            if (!a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                return;
            void* sg = (a_SpaceGamePtr && skg::readable((void*)a_SpaceGamePtr, 4)) ? *(void**)a_SpaceGamePtr : nullptr;
            void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
            if (sg && p && a_StartMonolith) {
                callguard::Hold guard(g_applying_world_tool);
                thiscall<void>(a_StartMonolith, sg, p);
            }
        });
    }
}

static uint32_t sculpt_place()
{
    if (g_applying || !in_space() || !connected())
        return 0;
    uint32_t place = C.my_place ? C.my_place() : 0;
    return place & 0x40000000u ? place : 0;
}

static bool SK_THISCALL h_ToolMsg(void* self, uint32_t msg, uint32_t* m)
{
    g_tool_listener = self;
    if (g_probing_tool_listener)
        return false; // BUG-1731: proactive SpaceToolListener discovery without running o_ToolMsg
    // GD-21 (BUG-1815): Block non-owner hostile sculpt, terrain stamps, sanctuary, and eco-mutate on protected homeworlds.
    if ((msg == kMsgSculpt || msg == kMsgTerrainStamp || msg == kMsgSanctuary || msg == kMsgEcoMutate) &&
        !g_applying && !g_applying_world_tool && in_space() && connected() &&
        block_non_owner_homeworld(active_planet_id_now()))
        return false;
    // GD-47 (BUG-1814): Defense-in-depth block on Guest Planet Buster detonation/finish in Space Together on other empires' planets.
    if ((msg == kMsgBusterDetonate || msg == kMsgBusterFinish) && !g_applying && !g_applying_world_tool &&
        in_space() && connected()) {
        uint32_t pid = active_planet_id_now();
        void* sr = pid ? star_record(pid & 0xFFFFFFu) : nullptr;
        uint32_t so = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
        bool riv = space_rivals_active() || spacerivals::stage_rivals_wanted() || spaceext::rivals();
        if (spacelogic::guest_together_superweapon_blocked(true, true, spaceext::is_host(), riv,
                                                           spacelogic::kToolPlanetBuster, so, player_pol()))
            return false;
    }
    if (msg == kMsgSculpt && !g_applying && m && !IsBadReadPtr(m, 0x2C)) {
        const uint8_t* xf = (const uint8_t*)(uintptr_t)m[10];
        if (xf && !IsBadReadPtr(xf, 0x38)) {
            g_sculpt_seen++;
            memcpy(g_sculpt_last, xf + 4, 12);
            uint32_t place = sculpt_place();
            bool own = g_tool_hit_depth > 0 || H->time_seconds() - g_own_hit_at < kSculptAfterHit;
            if (place && own && g_terra_sculpt_fix) {
                net::Writer w;
                wire::space_core::Sculpt sm;
                sm.place = place;
                sm.effect = m[0];
                memcpy(sm.xf, xf, sizeof sm.xf);
                sm.write(w);
                send(K_SCULPT, w);
                g_sculpt_sent++;
            }
        }
    } else if ((msg == kMsgTerrainStamp || msg == kMsgSanctuary) && !g_applying && !g_applying_world_tool &&
               m && !IsBadReadPtr(m, 0x2C)) {
        // BUG-1666: sync persistent terrain stamp props (volcanoes, atmo/drought generators, ice storms, craters)
        // and Wildlife Sanctuary creation message (0x0643D5CB).
        const uint8_t* xf = (const uint8_t*)(uintptr_t)m[10];
        uint32_t pid = active_planet_id_now();
        if (pid && in_space() && connected() && xf && !IsBadReadPtr(xf, 0x38)) {
            net::Writer w;
            w.u8(msg == kMsgTerrainStamp ? PO_TERRAIN_STAMP : PO_SANCTUARY);
            w.u32(pid);
            w.u32(m[0]);
            w.raw(xf, 0x38);
            send(K_PLACE_OBJECT, w);
            g_po_tx++;
        }
    } else if (msg == kMsgSupersizer && !g_applying && !g_applying_world_tool && !g_applying_tool_fx &&
               g_tools_sync_fix && self && skg::readable(self, 0x1C)) {
        // SpaceToolListener_HandleMessage ignores param_3 for kMsgSupersizer and reads
        // key[3] at listener+0x04..0x0F and pos[3] at listener+0x10..0x18 (BUG-1695).
        uint32_t key[3] = {F<uint32_t>(self, 0x04), F<uint32_t>(self, 0x08), F<uint32_t>(self, 0x0C)};
        float pos[3] = {F<float>(self, 0x10), F<float>(self, 0x14), F<float>(self, 0x18)};
        uint32_t pid = active_planet_id_now();
        if (pid && in_space() && connected() && (key[0] | key[1] | key[2]) != 0 && net::finite3(pos) &&
            (pos[0] != 0.f || pos[1] != 0.f || pos[2] != 0.f)) {
            net::Writer w;
            w.u8(TFX_SUPERSIZER);
            w.u32(pid);
            w.u32(key[0]); w.u32(key[1]); w.u32(key[2]);
            w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
            send(K_TOOL_FX, w);
            g_tfx_tx++;
        }
        // Note: kMsgBeamDown (0x05E4F788) is handled in SpaceGameUI, never dispatched to SpaceToolListener.
    } else if ((msg == kMsgBusterDetonate || msg == kMsgBusterFinish || msg == kMsgMonolithUplift) &&
               !g_applying && !g_applying_world_tool && in_space() && connected()) {
        // BUG-1646: sync Planet Buster detonation/finish and Monolith uplift on non-protected planets.
        uint32_t pid = active_planet_id_now();
        if (pid && !spacerivals::is_protected_homeworld_planet(pid)) {
            uint8_t op = msg == kMsgBusterDetonate ? SW_BUSTER_DET
                       : msg == kMsgBusterFinish   ? SW_BUSTER_FIN
                                                   : SW_MONOLITH;
            if (op == SW_BUSTER_FIN)
                record_destroyed_planet(pid);
            net::Writer w;
            w.u8(op);
            w.u32(pid);
            float pos[3] = {0, 0, 0};
            if (msg == kMsgMonolithUplift && m && !IsBadReadPtr(m, 0x2C)) {
                const uint8_t* xf = (const uint8_t*)(uintptr_t)m[10];
                if (xf && !IsBadReadPtr(xf, 0x10))
                    memcpy(pos, xf + 4, 12);
            }
            w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
            send(K_SUPERWEAPON, w);
            g_sw_tx++;
        }
    }
    bool r = o_ToolMsg(self, msg, m);
    if (msg == kMsgEcoMutate && !g_applying && !g_applying_world_tool && in_space() && connected())
        spaceext::sync_eco_active_planet_now(); // BUG-1669: Eco Mutation rewrites planetRec+0xBC/+0xD0
    return r;
}

static bool SK_THISCALL h_ToolHit(void* self, void* tool, const float* pos, int hit, int x)
{
    // the tool's owner (cSpaceToolData +0x114, set by FireTool 0x1050080) is the player's ship: its cSpatialObject
    // part, cGameDataUFO +0x34 (runtime lane 5: owner = ufo + 0x34)
    void* u = my_ufo();
    void* owner = tool && !IsBadReadPtr(tool, 0x118) ? F<void*>(tool, 0x114) : nullptr;
    bool own = u && owner && (owner == (uint8_t*)u + 0x34 || owner == u);
    if (!own)
        return o_ToolHit(self, tool, pos, hit, x);
    g_own_hits++;
    g_own_hit_at = H->time_seconds();
    callguard::Depth d(g_tool_hit_depth);
    bool ok = o_ToolHit(self, tool, pos, hit, x);
    if (ok && !g_applying_world_tool && in_space() && connected() && pos && skg::readable(pos, 12) &&
        skg::readable(tool, 0x10)) {
        const uint32_t* key = skg::vcall<const uint32_t*>(tool, 0x18 / 4);
        uint32_t tid = (key && skg::readable(key, 4)) ? key[0] : 0u;
        if (tid == 0xD0E48980u) { // BUG-1667: Raider Rally (0xD0E48980 -> mission 0xBE436935)
            uint32_t pid = active_planet_id_now();
            if (pid)
                spaceext::notify_raider_rally(pid, pos);
        } else if (tid == 0x431F65E5u && g_tools_sync_fix && !g_applying_tool_fx && net::finite3(pos)) {
            // BUG-1669: Static Cling (0x431F65E5)
            uint32_t pid = active_planet_id_now();
            if (pid) {
                net::Writer w;
                w.u8(TFX_STATIC_CLING);
                w.u32(pid);
                w.f32(pos[0]); w.f32(pos[1]); w.f32(pos[2]);
                send(K_TOOL_FX, w);
                g_tfx_tx++;
            }
        } else if ((tid == 0x6A913B86u || tid == 0x957260CEu) && g_tools_sync_fix && !g_applying_tool_fx) {
            // BUG-1669: Creature Tweaker / Create Creature
            spaceext::sync_eco_active_planet_now();
        }
    }
    return ok;
}

static void SK_THISCALL h_SetColors(void* terrain, int ramp, uint32_t a, uint32_t b)
{
    if (g_tool_hit_depth > 0 && !g_applying && in_space() && connected() &&
        block_non_owner_homeworld(active_planet_id_now()))
        return;
    if (g_tool_hit_depth > 0 && !g_applying) {
        g_colour_seen++;
        uint32_t place = sculpt_place();
        if (place && g_terra_sculpt_fix) {
            net::Writer w;
            wire::space_core::Colour{place, (uint32_t)ramp, a, b}.write(w);
            send(K_COLOUR, w);
            g_colour_sent++;
        }
    }
    o_SetColors(terrain, ramp, a, b);
}

static void* active_terrain() { return a_TerrainActive ? cdecl_call<void*>(a_TerrainActive) : nullptr; }

// BUG-0900: a partner's sculpting / colouring for a planet this game is not on was dropped (apply_* return), so a
// player who sculpted alone, or a partner who landed later, had the old terrain and colours for good. This game now
// keeps such a hit with its planet (session state, 50 sculpts and 64 colours a planet, as the sphere keeps 50
// effects) and repeats it in the order it came 5 s after its ship is on that planet. Off: dropped (0.7.11).
static bool g_fix_sculpt_hold = true;
COOP_FIX("space.sculpt_hold", "BUG-0900", g_fix_sculpt_hold,
         "space: a partner's sculpting and colouring for a planet this game is not on is done when it lands there");
struct HeldTerrainHit {
    uint32_t place, world;
    bool colour;
    uint32_t effect; // sculpt: the terrain effect's id; colour: the ramp
    uint32_t a, b;   // colour indices
    uint8_t xf[0x38];
};
static std::vector<HeldTerrainHit> g_terrain_held;
static uint32_t g_terrain_held_n, g_terrain_held_done, g_terrain_place_seen;
static double g_terrain_place_since;
static void apply_sculpt(uint32_t place, uint32_t effect, const uint8_t xf_in[0x38]);
static void apply_colour(uint32_t place, int ramp, uint32_t a, uint32_t b);

static void terrain_hold(const HeldTerrainHit& h)
{
    size_t same = 0;
    for (auto& o : g_terrain_held)
        same += o.place == h.place && o.colour == h.colour;
    if (same >= (h.colour ? 64u : 50u) || g_terrain_held.size() >= 1024)
        for (auto it = g_terrain_held.begin(); it != g_terrain_held.end(); ++it)
            if (g_terrain_held.size() >= 1024 || (it->place == h.place && it->colour == h.colour)) {
                g_terrain_held.erase(it); // the oldest of that planet goes
                break;
            }
    g_terrain_held.push_back(h);
    g_terrain_held_n++;
}

// a received hit for a planet this game is not on (or just came to: its terrain settles first)
static bool terrain_hold_if_away(uint32_t place, bool colour, uint32_t effect, uint32_t a, uint32_t b,
                                 const uint8_t* xf)
{
    uint32_t mine = C.my_place ? C.my_place() : 0;
    bool here = mine == place && in_space() && active_terrain() && H->time_seconds() - g_terrain_place_since >= 5.0;
    if (here || !g_fix_sculpt_hold || g_applying || !(place & 0x40000000u))
        return false;
    HeldTerrainHit h{place, modes::current_world(), colour, effect, a, b, {}};
    if (xf)
        memcpy(h.xf, xf, sizeof h.xf);
    terrain_hold(h);
    return true;
}

// every frame in Space: the kept hits of the planet this game is on, 5 s after it came
static void terrain_hold_tick(double now)
{
    uint32_t mine = C.my_place ? C.my_place() : 0;
    if (mine != g_terrain_place_seen) {
        g_terrain_place_seen = mine;
        g_terrain_place_since = now;
    }
    if (g_terrain_held.empty() || !(mine & 0x40000000u) || now - g_terrain_place_since < 5.0 || !active_terrain())
        return;
    uint32_t world = modes::current_world();
    std::vector<HeldTerrainHit> due;
    for (auto it = g_terrain_held.begin(); it != g_terrain_held.end();) {
        if (it->world != world) // another world loaded
            it = g_terrain_held.erase(it);
        else if (it->place == mine) {
            due.push_back(*it);
            it = g_terrain_held.erase(it);
        } else
            ++it;
    }
    for (auto& h : due) {
        if (h.colour)
            apply_colour(h.place, (int)h.effect, h.a, h.b);
        else
            apply_sculpt(h.place, h.effect, h.xf);
        g_terrain_held_done++;
    }
    if (!due.empty())
        H->log(M, SK_INFO, "space: %u sculpting / colouring hits a partner made on %08X while this game was away done now (BUG-0900)",
               (unsigned)due.size(), mine);
}

// the listener's branch for 0x4A32D09 does not read `this` (0x1051A14: data only), so a game whose listener has not
// been seen yet can still repeat it
static void apply_sculpt(uint32_t place, uint32_t effect, const uint8_t xf_in[0x38])
{
    g_sculpt_got++;
    if (!spacelogic::finite_transform(xf_in))
        return;
    if (terrain_hold_if_away(place, false, effect, 0, 0, xf_in))
        return;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    if (mine != place || !in_space() || !o_ToolMsg || !active_terrain())
        return;
    std::array<uint8_t, 0x38> xf_copy;
    memcpy(xf_copy.data(), xf_in, 0x38);
    defer_world_op([place, effect, xf_copy]() {
        uint32_t now_place = C.my_place ? C.my_place() : 0;
        if (now_place != place || !in_space() || !o_ToolMsg || !active_terrain())
            return;
        alignas(4) uint8_t xf[0x38];
        memcpy(xf, xf_copy.data(), sizeof xf);
        uint32_t m[16] = {0};
        m[0] = effect;
        m[10] = (uint32_t)(uintptr_t)xf;
        {
            callguard::Hold applying(g_applying);
            o_ToolMsg(g_tool_listener, kMsgSculpt, m);
        }
        g_sculpt_applied++;
    });
}

static void apply_colour(uint32_t place, int ramp, uint32_t a, uint32_t b)
{
    g_colour_got++;
    // BUG-1734: reject out-of-range SetColors arguments (ramp 0..64 or -1, colour indices 0..15 or -1).
    uint32_t ur = (uint32_t)ramp;
    if ((ur != 0xFFFFFFFFu && ur > 64u) || (a != 0xFFFFFFFFu && a >= 16u) || (b != 0xFFFFFFFFu && b >= 16u))
        return;
    if (terrain_hold_if_away(place, true, ur, a, b, nullptr))
        return;
    uint32_t mine = C.my_place ? C.my_place() : 0;
    if (mine != place || !in_space() || !o_SetColors || !active_terrain())
        return;
    // BUG-1735: defer o_SetColors out of Present onto the game's main loop with world_epoch check.
    defer_world_op([place, ramp, a, b]() {
        uint32_t now_place = C.my_place ? C.my_place() : 0;
        void* t = active_terrain();
        if (now_place != place || !in_space() || !o_SetColors || !t)
            return;
        {
            callguard::Depth ra(spaceext::remote_action_depth());
            callguard::Hold applying(g_applying);
            o_SetColors(t, ramp, a, b);
        }
        g_colour_applied++;
    });
}

static std::string colours_text()
{
    void* t = active_terrain();
    if (!t)
        return "no terrain";
    int ramp = -1;
    uint32_t a = 0xFFFFFFFF, b = 0xFFFFFFFF;
    using Get_t = void(SK_THISCALL*)(void*, int*, uint32_t*, uint32_t*);
    (*(Get_t*)(F<uint8_t*>(t, 0) + 0x78))(t, &ramp, &a, &b);
    char s[96];
    snprintf(s, sizeof s, "colours ramp=%d a=%d b=%d", ramp, (int)a, (int)b);
    return s;
}

// ---------------- cargo ----------------
// the first spice (trading object, item type 4) in the cargo
static int find_spice(void* inv, Key& key, int& count)
{
    if (!inv)
        return -1;
    int n = vcall<int>(inv, 0x5C / 4);
    for (int i = 0; i < n && i < 256; i++) {
        uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
        if (!it || F<int>(it, 0x14) != 4)
            continue;
        const uint32_t* k = vcall<const uint32_t*>(it, 0x18 / 4);
        if (!k)
            continue;
        memcpy(key.v, k, 12);
        count = F<int>(it, 0x10);
        return i;
    }
    return -1;
}

// BUG-0226: spice of a co-op gift that comes back while we are not in Space waits here (memory
// only, never saved) and is put back on the first Space frame of the same Space world. Another
// world (a load, the galaxy menu) drops it: the loaded game may still have it (BUG-0225 is the
// finer "same game file, saved since" rule, not done yet).
struct GiftOut {
    uint8_t to;
    Key key;
    int n;
    uint32_t epoch;
    spacelogic::WorldTag tag; // BUG-0225: the Space world and save file it was taken from
};
static std::vector<GiftOut> g_gifts_out; // sent, no answer yet (the receiver answers only a failure)
struct GiftOwed {
    Key key;
    int n;
    uint32_t epoch;
    spacelogic::WorldTag tag;
};
static std::vector<GiftOwed> g_gifts_owed;
static bool g_gift_full_fix = true;
COOP_FIX("space.gift_full_hold", "BUG-1939", g_gift_full_fix, "space: return spice when the cargo restore queue is full");
static bool g_gift_refund_fix = true; // off: K_GIFT_BACK adds at once or drops; add_spice in any stage (0.7.3.0)
COOP_FIX("space.gift_refund", "BUG-0226", g_gift_refund_fix,
         "space: spice of a gift that comes back outside Space is put back once back in Space");
// BUG-0828: every gift stays in g_gifts_out (only a failure is answered), and an answer took the OLDEST entry of the
// same partner, amount and spice: one of an earlier, successful gift, maybe of another Space world, so the refund was
// kept owed for that world or dropped. Answers come in order: the newest such entry is the one answered, and entries
// of another Space world go when a new gift is sent. `coop.fix space.gift_match_newest off`: the oldest (0.7.12).
static bool g_gift_newest_fix = true;
COOP_FIX("space.gift_match_newest", "BUG-0828", g_gift_newest_fix,
         "space: a spice gift that comes back is matched to the newest gift of that amount, not an older one");
static uint32_t g_gift_pruned;
static bool g_gift_hold, g_gift_noroom; // tests: the receiver keeps gifts unanswered / has no room
struct GiftHeld {
    uint8_t origin;
    Key key;
    int n;
};
static std::vector<GiftHeld> g_gifts_held;
// BUG-1415: gifts that reached us while our own hold was still to come (spaceext::hold_grants), handled after the
// restore in the same Space world (another world: the gift went with the old one, as a received gift does)
struct GiftWait {
    GiftHeld g;
    uint32_t epoch;
};
static std::vector<GiftWait> g_gifts_wait;
static uint32_t g_gift_waited, g_gift_wait_dropped;
static uint32_t g_gift_back_paid, g_gift_back_owed, g_gift_back_dropped, g_gift_back_stray;

static bool add_spice(const Key& key, int n)
{
    if (g_gift_refund_fix && !in_space())
        return false; // outside Space cSimulatorSpaceGame +0x40 may be stale, not only null
    void* inv = inventory();
    void* tr = a_Trading ? cdecl_call<void*>(a_Trading) : nullptr;
    if (!inv || !tr || !a_CreateTrading || n <= 0)
        return false;
    void* item = nullptr;
    thiscall<void>(a_CreateTrading, tr, &item, key.v, n, 0.f);
    if (!item)
        return false;
    bool ok = vcall<bool>(inv, 0x80 / 4, item, (void*)nullptr, true);
    vcall<void>(item, 0x08 / 4); // Release
    return ok;
}

static bool g_gift_ally_fix = true;
COOP_FIX("space.gift_ally", "BUG-1943", g_gift_ally_fix, "space: require an alliance to send and receive direct spice gifts");
static bool gift_ally(uint8_t id) { return !g_gift_ally_fix || spacerivals::can_jump_to_partner(id); }

static uint8_t gift_target(uint8_t requested)
{
    if (C.sess)
        for (auto& p : C.sess->players())
            if (p.id != C.sess->my_id() && (requested == 0xFF || requested == p.id) && gift_ally(p.id))
                return p.id;
    return 0xFF;
}

int spice(std::string& to, uint8_t target)
{
    if (!in_space() || !connected() || spaceext::hold_outgoing_cargo())
        return -1;
    uint8_t t = gift_target(target);
    if (t == 0xFF)
        return -1;
    to = name(t);
    Key k;
    int c = 0;
    return find_spice(inventory(), k, c) >= 0 ? c : 0;
}

int give_spice(int n, uint8_t to)
{
    if (!in_space() || !connected() || spaceext::hold_outgoing_cargo())
        return 0;
    // Check the exact recipient again at click time. Never redirect a stale choice to a different ally.
    to = gift_target(to);
    if (to == 0xFF)
        return 0;
    void* inv = inventory();
    Key k;
    int c = 0;
    int i = find_spice(inv, k, c);
    if (i < 0 || n <= 0)
        return 0;
    n = std::min(n, c);
    void* out = nullptr;
    if (!vcall<bool>(inv, 0x7C / 4, i, &out, n == c ? -1 : n))
        return 0;
    if (out)
        vcall<void>(out, 0x08 / 4);
    net::Writer w;
    wire::space_core::Gift gm{to, {}, n};
    memcpy(gm.key.v, k.v, sizeof gm.key.v);
    gm.write(w);
    send(K_GIFT, w);
    g_gifts_sent++;
    if (g_gift_refund_fix) {
        if (g_gift_newest_fix) { // BUG-0828: gifts of another Space world will not be answered into this one
            uint32_t e = spaceext::world_epoch();
            size_t before = g_gifts_out.size();
            g_gifts_out.erase(std::remove_if(g_gifts_out.begin(), g_gifts_out.end(), [e](const GiftOut& g) { return g.epoch != e; }),
                              g_gifts_out.end());
            g_gift_pruned += (uint32_t)(before - g_gifts_out.size());
        }
        g_gifts_out.push_back({to, k, n, spaceext::world_epoch(), spaceext::world_tag()});
        if (g_gifts_out.size() > 16)
            g_gifts_out.erase(g_gifts_out.begin());
    }
    if (C.notice) {
        char b[160];
        snprintf(b, sizeof b, i18n::tr("%d spice sent to %s"), n, name(to).c_str());
        C.notice(b);
    }
    return n;
}

// ---------------- messages ----------------
static void on_gift(uint8_t kind, uint8_t origin, const Key& k, int n);

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_SPACE || !g_ok)
        return;
    const uint8_t* body = r.cur();
    size_t body_n = r.left();
    uint8_t kind = r.u8(), origin = r.u8();
    if (!r.ok())
        return;
    bool host = C.sess->role() == net::Role::Host;
    if (!net::space_origin_ok(host, from, origin, kind, g_dir_table)) {
        g_bad_origin++;
        return;
    }
    if (host) { // relay to the other guests
        net::Writer w;
        w.raw(body, body_n);
        // BUG-1730 / BUG-1736 / BUG-1769: relay ephemeral WC_PLAYER_FX and non-empty K_ESCORT_STATE poses (1..8)
        // unreliably; keep K_ESCORT_STATE clears (0) and War escort hit sub-packets (0xFF) reliable.
        bool unrel = (kind == K_WORLD_COMBAT && body_n >= 3 && body[2] == WC_PLAYER_FX) ||
                     (kind == K_ESCORT_STATE && body_n >= 7 && body[6] > 0 && body[6] <= 8);
        if (unrel) {
            for (const auto& pl : C.sess->players())
                if (pl.id != 0 && pl.id != from)
                    C.sess->send_unreliable_to(pl.id, net::MSG_SPACE, w);
        } else {
            C.sess->broadcast_reliable(net::MSG_SPACE, w, from);
        }
    }
    if (origin == C.sess->my_id())
        return;
    double now = H->time_seconds();
    switch (kind) {
    case K_DOWN: {
        wire::space_core::Down msg;
        if (!msg.read(r))
            break;
        bool ally = coop_bonuses_allowed() && spacerivals::can_jump_to_partner(origin);
        uint8_t st = msg.state, secs = msg.secs;
        if (st == 1) {
            if (!ally)
                break; // SP-12: do not alert non-ally rivals in Space Rivals
            g_partner_down[origin] = now + secs;
            if (C.notice) {
                char b[200];
                snprintf(b, sizeof b, i18n::tr("%s's ship is disabled: fly close to repair it"), name(origin).c_str());
                C.notice(b);
            }
        } else {
            bool was = g_partner_down.erase(origin) > 0;
            if ((ally || (!g_rescue_button_fix && was)) && C.notice) {
                char b[200];
                snprintf(b, sizeof b,
                         st == 2 ? i18n::tr("%s's ship is repaired") : i18n::tr("%s's ship was destroyed"),
                         name(origin).c_str());
                C.notice(b);
            }
        }
        break;
    }
    case K_RAID: {
        wire::space_core::Raid msg;
        if (!msg.read(r))
            break;
        if (!spacerivals::can_jump_to_partner(origin))
            break; // SP-12: never leak raid alerts or colony star coordinates to non-ally rivals
        uint32_t place = msg.place;
        uint8_t st = msg.state;
        if (st == 3) {
            g_raids_told++;
            if (star_of(place))
                g_last_star[origin] = star_of(place);
            char rb[200];
            snprintf(rb, sizeof rb, i18n::tr("%s's colony is raided"), name(origin).c_str());
            g_last_raid_text = rb;
            if (C.notice)
                C.notice(g_last_raid_text + i18n::tr(": jump there from the co-op window (coop.space jump)"));
        } else if (C.notice) {
            char b[200];
            snprintf(b, sizeof b,
                     st == 5 ? i18n::tr("%s's colony is safe") : i18n::tr("%s's colony was plundered"),
                     name(origin).c_str());
            C.notice(b);
        }
        break;
    }
    case K_MISSION: {
        wire::space_core::Mission msg;
        if (!msg.read(r))
            break; // cut: no notice, no tools
        uint8_t tut_mask = 0;
        if (spacelogic::is_tutorial_sync_mission_id(msg.mission_id, tut_mask)) {
            // BUG-1559 / BUG-1648: accept tutorial sync from Host always, and from Guests in Space Together.
            if (origin == 0 || !space_rivals_active()) {
                g_tut_sync_rx++;
                g_tut_host_mask = g_tut_host_valid ? (uint8_t)(g_tut_host_mask | tut_mask) : tut_mask;
                g_tut_host_valid = true;
                tut_sync_apply_guest();
            }
            break;
        }
        if (!coop_bonuses_allowed() || spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
            break; // GD-20: mission tool cloning and cleanup are Space Together only
        if (msg.mission_id == spacelogic::kColonizeTutorialId && !spaceext::rivals())
            g_partner_colonize_tut_epoch = spaceext::world_epoch(); // BUG-1539
        if (g_mission_sync_fix && !space_rivals_active() && msg.owner_pol != 0 &&
            msg.owner_pol != 0xFFFFFFFFu && msg.owner_pol != player_pol()) {
            double cooldown_sec = 300.0;
            uint8_t* mm = mission_mgr();
            if (mm && skg::readable(mm, 0xE8)) {
                uint32_t ms = F<uint32_t>(mm, 0xE4);
                if (ms >= 1000u && ms <= 3600000u)
                    cooldown_sec = (double)ms / 1000.0;
            }
            if (msg.source_planet != 0) {
                g_partner_mission_claimed.erase(msg.source_planet);
                if (g_partner_mission_cooldown.size() < 256 || g_partner_mission_cooldown.count(msg.source_planet))
                    g_partner_mission_cooldown[msg.source_planet] = now + cooldown_sec;
            }
            if (in_space() && o_SetState) {
                callguard::Hold sync(g_in_mission_sync);
                void* comm_mgr = a_CommMgrGet ? cdecl_call<void*>(a_CommMgrGet) : nullptr;
                for (void* m : spaceext::game_missions()) {
                    if (!m || !skg::readable(m, 0x1EC))
                        continue;
                    int st = F<int>(m, 0x84);
                    if (st != 2 && st != 3)
                        continue;
                    if (F<uint32_t>(m, 0x130) & 1)
                        continue;
                    uint32_t m_pol = F<uint32_t>(m, 0x8C);
                    if (m_pol != msg.owner_pol)
                        continue;
                    uint32_t m_id = F<uint32_t>(m, 0x78);
                    uint32_t m_src = mission_owner_pid(m);
                    if (m_id != msg.mission_id && !(msg.source_planet && m_src == msg.source_planet))
                        continue;
                    // Match cMission::OnCompleted (0x00C46F29..0x00C46F5D): remove comm event ptr, then Release(vt[1])
                    void* ce = F<void*>(m, 0x1E4);
                    if (ce && comm_mgr && a_CommRemovePtr)
                        thiscall<void>(a_CommRemovePtr, comm_mgr, ce);
                    ce = F<void*>(m, 0x1E4);
                    if (ce && skg::readable(ce, 4)) {
                        F<void*>(m, 0x1E4) = nullptr;
                        vcall<void>(ce, 1);
                    }
                    void* vt = *(void**)m;
                    if (vt && skg::readable(vt, 0x88))
                        vcall<void>(m, 0x84 / 4); // cMission::Cleanup
                    o_SetState(m, 1);             // state 1 = clean removal via RemoveMission (no reward, no penalty)
                    g_missions_cleaned++;
                    H->log(M, SK_INFO,
                           "space: cleaned duplicate NPC quest id=%08X emp=%08X planet=%08X completed by %s",
                           m_id, m_pol, m_src, name(origin).c_str());
                }
            }
            if ((msg.mission_flags & 0x08u) && msg.mission_id != 0 && mm && a_MarkMissionCompleted)
                thiscall<void>(a_MarkMissionCompleted, mm, msg.mission_id);
            if ((msg.mission_flags & 0x80u) && msg.mission_id != 0 && a_AdvanceEmpireMission && a_StarMgr &&
                a_SmGetEmpire) {
                void* sm = cdecl_call<void*>(a_StarMgr);
                void* giver_emp = sm ? thiscall<void*>(a_SmGetEmpire, sm, msg.owner_pol) : nullptr;
                void* nm = game::noun_manager();
                void* player = nm && skg::readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
                if (giver_emp && player)
                    thiscall<void>(a_AdvanceEmpireMission, player, giver_emp, msg.mission_id);
            }
        }
        void* inv = inventory();
        int got = 0, owed = 0;
        for (auto& k3 : msg.tools) {
            Key k;
            memcpy(k.v, k3.v, sizeof k.v);
            // BUG-0694; BUG-1415: also while our own hold is still to come (its restore would take the tool out)
            if ((!inv || !in_space() || spaceext::hold_grants()) && spaceext::owe_tool_key(k.v, name(origin) + "'s mission")) {
                owed++;
                continue;
            }
            if (!inv || !a_AddItemByKey)
                continue;
            if (vcall<bool>(inv, 0x74 / 4, k.v)) // HasTool: no second copy
                continue;
            thiscall<void>(a_AddItemByKey, inv, k.v);
            got++;
        }
        g_tools_got += got;
        const bool accept_tools_only = (msg.mission_id == 0 && msg.reward == 0.f && msg.owner_pol == 0);
        if (C.notice && (!accept_tools_only || got > 0 || owed > 0)) {
            std::string msg = name(origin) + (accept_tools_only ? i18n::tr(" accepted a mission")
                                                                : i18n::tr(" completed a mission"));
            if (got) {
                char tb[160];
                snprintf(tb, sizeof tb,
                         accept_tools_only ? i18n::tr(": you get its starter tools too (%d)")
                                           : i18n::tr(": you get its reward tools too (%d)"),
                         got);
                msg += tb;
            }
            if (owed) {
                char tb[200];
                snprintf(tb, sizeof tb,
                         accept_tools_only ? i18n::tr(": its starter tools (%d) are yours when you are back in space")
                                           : i18n::tr(": its reward tools (%d) are yours when you are back in space"),
                         owed);
                msg += tb;
            }
            C.notice(msg);
        }
        break;
    }
    case K_TERRA: {
        wire::space_core::Terra msg;
        if (msg.read(r) && rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu))
            apply_terra(msg.place, msg.v);
        break;
    }
    case K_TERRA_REC: { // BUG-0883
        wire::space_core::TerraRec msg;
        if (msg.read(r) && rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu))
            on_terra_rec(msg.place, msg.v);
        break;
    }
    case K_SCULPT: { // BUG-0763 / BUG-1734
        wire::space_core::Sculpt msg;
        if (msg.read(r) && spacelogic::finite_transform(msg.xf) &&
            rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu))
            apply_sculpt(msg.place, msg.effect, msg.xf);
        break;
    }
    case K_COLOUR: { // BUG-0763 / BUG-1734
        wire::space_core::Colour msg;
        if (msg.read(r) && spacelogic::is_valid_planet_colour(msg.ramp, msg.a, msg.b) &&
            rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu))
            apply_colour(msg.place, (int)msg.ramp, msg.a, msg.b);
        break;
    }
    case K_GIFT:
    case K_GIFT_BACK: {
        wire::space_core::Gift msg;
        if (!msg.read(r) || msg.to != C.sess->my_id())
            break;
        Key k;
        memcpy(k.v, msg.key.v, sizeof k.v);
        on_gift(kind, origin, k, msg.n);
        break;
    }
    case K_ADV_MISSION: {
        wire::space_core::AdvMission msg;
        if (!msg.read(r))
            break;
        if (!g_adv_mission_fix || space_rivals_active() ||
            spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
            break;
        g_adv_missions_rx++;
        if (g_pending_adv_missions.size() < 32)
            g_pending_adv_missions.push_back({origin, msg, spaceext::world_epoch()});
        break;
    }
    case K_MISSION_CLAIM: {
        wire::space_core::MissionClaim msg;
        if (!msg.read(r))
            break;
        if (!g_mission_sync_fix || space_rivals_active() ||
            spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
            break;
        if (msg.owner_pol == player_pol())
            break;
        g_mission_claims_rx++;
        if (msg.claimed) {
            if (g_partner_mission_claimed.size() < 256 || g_partner_mission_claimed.count(msg.source_planet))
                g_partner_mission_claimed[msg.source_planet] = {origin, msg.owner_pol, msg.mission_id};
        } else {
            auto it = g_partner_mission_claimed.find(msg.source_planet);
            if (it != g_partner_mission_claimed.end() && it->second.origin == origin)
                g_partner_mission_claimed.erase(it);
        }
        break;
    }
    case K_SUPERWEAPON: {
        uint8_t op = r.u8();
        uint32_t pid = r.u32();
        float pos[3] = {r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !pid || !net::finite3(pos) || spacerivals::is_protected_homeworld_planet(pid) ||
            !rivals_world_packet_allowed(origin, pid))
            break;
        g_sw_rx++;
        uint32_t cur_pid = (in_space() && a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
        std::array<float, 3> p_copy{pos[0], pos[1], pos[2]};
        if (op == SW_GENESIS) {
            if (cur_pid == pid && a_StartGenesis) {
                defer_world_op([pid, p_copy]() {
                    if (!a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid || !a_StartGenesis)
                        return;
                    if (void* hl = active_high_lod()) {
                        callguard::Hold guard(g_applying_world_tool);
                        thiscall<void>(a_StartGenesis, hl, p_copy.data());
                    }
                });
            }
        } else if (op == SW_BUSTER_DET || op == SW_BUSTER_FIN) {
            if (op == SW_BUSTER_FIN)
                record_destroyed_planet(pid);
            if (cur_pid == pid && o_ToolMsg) {
                defer_world_op([pid, op]() {
                    if (!a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid || !o_ToolMsg)
                        return;
                    if (!g_tool_listener)
                        probe_tool_listener();
                    if (!g_tool_listener)
                        return;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold guard(g_applying_world_tool);
                    callguard::Hold app(g_applying);
                    uint32_t dummy[11] = {};
                    o_ToolMsg(g_tool_listener, op == SW_BUSTER_DET ? kMsgBusterDetonate : kMsgBusterFinish, dummy);
                });
            } else if (op == SW_BUSTER_FIN) {
                // BUG-1731 / BUG-1785 (SPACE-02): defer real destroyed-planet state (SetDestroyed 0x100 +
                // SetTechLevel(0) + star 0x40) out of Present via g_pending_busters -> world_tools_tick().
                g_pending_busters.insert(spaceext::world_epoch(), pid, kPendingBustersMax);
            }
        } else if (op == SW_MONOLITH) {
            void* star = star_record(pid & 0xFFFFFFu);
            if (star && skg::readable(star, 0x60))
                F<uint32_t>(star, 0x5C) |= 0x8u; // monolith flag on star
            if (cur_pid == pid) {
                defer_world_op([pid]() {
                    if (!a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid || !a_StartMonolith)
                        return;
                    void* sg = (a_SpaceGamePtr && skg::readable((void*)a_SpaceGamePtr, 4)) ? *(void**)a_SpaceGamePtr : nullptr;
                    void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
                    if (sg && p) {
                        callguard::Hold guard(g_applying_world_tool);
                        thiscall<void>(a_StartMonolith, sg, p);
                    }
                });
            } else if (g_pending_monoliths.count(pid) || g_pending_monoliths.size() < 64) {
                g_pending_monoliths[pid] = p_copy;
            }
        }
        break;
    }
    case K_PLACE_OBJECT: {
        QueuedPlaceObj q;
        q.origin = origin;
        q.op = r.u8();
        q.planet = r.u32();
        q.prop_id = r.u32();
        if (!r.ok() || !q.planet || !rivals_world_packet_allowed(origin, q.planet))
            break;
        if (q.op == PO_BUILDING || q.op == PO_UBER_TURRET) {
            q.pos[0] = r.f32(); q.pos[1] = r.f32(); q.pos[2] = r.f32();
            q.scale = r.f32();
            if (!r.ok() || !net::finite3(q.pos) || !std::isfinite(q.scale))
                break;
            if (q.op == PO_BUILDING && q.prop_id == kPropWildlifeSanctuary) {
                void* rec = planet_record_checked(q.planet);
                if (rec && skg::readable(rec, 0x30))
                    F<uint32_t>(rec, 0x2C) |= 0x800u; // immediately flag Wildlife Sanctuary off-planet too
            }
        } else if (q.op == PO_TERRAIN_STAMP || q.op == PO_SANCTUARY) {
            if (r.left() < 0x38)
                break;
            memcpy(q.xf, r.cur(), 0x38);
            r.skip(0x38);
            if (!r.ok() || !spacelogic::finite_transform(q.xf))
                break;
            if (q.op == PO_SANCTUARY) {
                void* rec = planet_record_checked(q.planet);
                if (rec && skg::readable(rec, 0x30))
                    F<uint32_t>(rec, 0x2C) |= 0x800u;
            }
        } else {
            break;
        }
        g_po_rx++;
        uint32_t cur_pid = (in_space() && a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
        if (cur_pid == q.planet) {
            defer_world_op([q]() {
                if (a_Context && cdecl_call<int>(a_Context) == 0 && active_planet_id_now() == q.planet)
                    apply_place_obj_now(q);
            });
        } else {
            spacelogic::try_push_capped_map(g_pending_place_objs, q.planet, q, 128, 32);
        }
        break;
    }
    case K_WORLD_COMBAT: {
        uint8_t op = r.u8();
        if (!r.ok() || !g_world_combat_fix || !in_space())
            break;
        if (op == WC_DAMAGE) {
            uint32_t pid = r.u32(), noun = r.u32();
            uint16_t off = r.u16();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            float dmg = r.f32();
            int type = (int)r.u32();
            std::array<float, 3> dir{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !spacelogic::is_valid_world_combat_target(noun, off) || !net::finite3(&pos.x) ||
                !(dmg > 0.f) || !std::isfinite(dmg) || !net::finite3(dir.data()))
                break;
            if (spacerivals::is_protected_homeworld_planet(pid) || !rivals_world_packet_allowed(origin, pid))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            dmg = net::sane_damage(dmg, 100000.f);
            defer_world_op([origin, pid, noun, off, pos, dmg, type, dir]() {
                if (!g_world_combat_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid ||
                    spacerivals::is_protected_homeworld_planet(pid) || !rivals_world_packet_allowed(origin, pid))
                    return;
                void* target = game::find_object(noun, pos, 12.f);
                if (!target)
                    return;
                void* tc = (uint8_t*)target + off;
                void* cast_c = game::cast(target, spacelogic::kCombatantType);
                if (cast_c && cast_c != tc)
                    return;
                if (!readable_vt(tc, 0x40, 0x20) || skg::vcall<void*>(tc, 0x0C / 4) != target)
                    return;
                void* pup = squadron::puppet_of(origin);
                void* att = (modes::space_puppet_ok(pup) && skg::readable(pup, kCombat + 0x40)) ? (uint8_t*)pup + kCombat
                                                                                                 : nullptr;
                uint32_t vpol = skg::readable(target, 0x34) ? F<uint32_t>(target, 0x30) : 0xFFFFFFFFu;
                uint32_t apol = spacelogic::remote_attack_pol(space_rivals_active(), player_pol(),
                                                              spaceallies::mirror_pol_of(origin), vpol);
                g_wc_rx++;
                callguard::Depth ra(spaceext::remote_action_depth());
                callguard::Hold cg(g_applying_combat);
                skg::vcall<int>(tc, 0x18 / 4, dmg, apol, type, dir.data(), att);
            });
        } else if (op == WC_DESTROY_CITY) {
            uint32_t pid = r.u32(), noun = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            uint32_t apol = r.u32();
            uint8_t is_pl = r.u8();
            if (!r.ok() || !pid || !spacelogic::is_valid_destroy_city_noun(noun) || !net::finite3(&pos.x) ||
                !a_DestroyCity || spacerivals::is_protected_homeworld_planet(pid) ||
                !rivals_world_packet_allowed(origin, pid))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid) {
                // GD-22 (BUG-1815): Queue off-planet WC_DESTROY_CITY so War city destructions apply on next visit.
                if (g_pending_destroy_cities.size() < 64)
                    g_pending_destroy_cities.push_back({spaceext::world_epoch(), pid, apol, origin, is_pl, pos});
                break;
            }
            defer_world_op([origin, pid, pos, apol, is_pl]() {
                if (!g_world_combat_fix || !a_DestroyCity || !a_Context || cdecl_call<int>(a_Context) != 0 ||
                    active_planet_id_now() != pid || spacerivals::is_protected_homeworld_planet(pid) ||
                    !rivals_world_packet_allowed(origin, pid))
                    return;
                void* hl = active_high_lod();
                void* city = game::find_object(spacelogic::kCityNoun, pos, 25.f);
                if (hl && city) {
                    uint32_t cpol = skg::readable(city, 0x34) ? F<uint32_t>(city, 0x30) : 0xFFFFFFFFu;
                    uint32_t eff_pol =
                        is_pl ? spacelogic::remote_attack_pol(space_rivals_active(), player_pol(),
                                                              spaceallies::mirror_pol_of(origin), cpol)
                              : apol;
                    g_wc_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold cg(g_applying_combat);
                    thiscall<void>(a_DestroyCity, hl, city, eff_pol);
                }
            });
        } else if (op == WC_COLONY_OP) {
            uint32_t pid = r.u32(), msg = r.u32(), noun = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !spacelogic::is_valid_colony_op(msg, noun) || !net::finite3(&pos.x))
                break;
            // BUG-1734: WC_COLONY_OP is Space Together only (shared colonies); never allow rivals to sell/demolish
            // or destroy halls on a victim's colony, and never touch protected homeworlds.
            if (space_rivals_active() || spacerivals::is_protected_homeworld_planet(pid))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            defer_world_op([pid, msg, noun, pos]() {
                if (!g_world_combat_fix || space_rivals_active() || spacerivals::is_protected_homeworld_planet(pid) ||
                    !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                uint32_t mp = player_pol();
                if (mp == 0 || mp == 0xFFFFFFFFu)
                    return;
                if (msg == spacelogic::kColonyOpDemolish) {
                    void* city = nullptr;
                    if (noun == spacelogic::kCityNoun) {
                        city = game::find_object(spacelogic::kCityNoun, pos, 25.f);
                    } else if (void* b = game::find_object(noun, pos, 15.f)) {
                        if (readable_vt(b, 0x28, 0x34)) {
                            void* comm = skg::vcall<void*>(b, 0x30 / 4);
                            city = comm ? game::cast(comm, spacelogic::kCityType) : nullptr;
                        }
                        if (!city)
                            city = game::find_object(spacelogic::kCityNoun, pos, 25.f);
                    }
                    if (city && skg::readable(city, 0x34) && F<uint32_t>(city, 0x30) == mp) {
                        g_wc_rx++;
                        callguard::Depth ra(spaceext::remote_action_depth());
                        callguard::Hold cg(g_applying_combat);
                        game::destroy_instance(city);
                        if (spaceext::is_host()) {
                            flush_active_planet_city_data(pid);
                            spacemap::sync_colony_cities_now(pid);
                        }
                    }
                    return;
                }
                void* target = game::find_object(noun, pos, 15.f);
                if (!target || !skg::readable(target, 0x34) || F<uint32_t>(target, 0x30) != mp)
                    return;
                g_wc_rx++;
                callguard::Depth ra(spaceext::remote_action_depth());
                callguard::Hold cg(g_applying_combat);
                if (msg == spacelogic::kColonyOpRepairHall) {
                    void* tc = (uint8_t*)target + 0x120;
                    if (readable_vt(tc, 0x40, 0x5C) && skg::vcall<void*>(tc, 0x0C / 4) == target) {
                        skg::vcall<void>(tc, 0x2C / 4, 0); // clear ruin state (cCombatant::SetState(0))
                        float mhp = skg::vcall<float>(tc, 0x58 / 4);
                        if (mhp > 0.f && std::isfinite(mhp))
                            F<float>(tc, 0x38) = mhp;
                    }
                } else if (msg == spacelogic::kColonyOpSell || msg == spacelogic::kColonyOpDestroyHall) {
                    game::destroy_instance(target);
                    if (spaceext::is_host()) {
                        flush_active_planet_city_data(pid);
                        spacemap::sync_colony_cities_now(pid);
                    }
                }
            });
        } else if (op == WC_PLAYER_FX) {
            uint32_t place = r.u32(), tid = r.u32();
            std::array<float, 3> aim{r.f32(), r.f32(), r.f32()};
            int dp = (int)r.u32(), a5 = (int)r.u32();
            if (r.ok() && place && tid && net::finite3(aim.data())) {
                defer_world_op([origin, place, tid, aim, dp, a5]() {
                    squadron::replay_player_fx(origin, place, tid, aim.data(), dp, a5);
                });
            }
        }
        break;
    }
    case K_TOOL_FX: {
        uint8_t op = r.u8();
        if (!r.ok() || !g_tools_sync_fix || !in_space())
            break;
        g_tfx_rx++;
        if (op == TFX_UFO_FLAG) {
            uint32_t place = r.u32();
            uint8_t bit = r.u8(), on = r.u8();
            if (!r.ok() || bit >= 10 || !o_UFOSetFlag)
                break;
            // BUG-1785 (VIS-16): track partner's active UFO flag bitmask so cloak/shield persists across
            // puppet respawns and place transitions, and validate modes::space_puppet_ok before calling o_UFOSetFlag.
            uint16_t& mask = g_partner_ufo_flags[origin];
            if (on)
                mask |= (uint16_t)(1u << bit);
            else
                mask &= (uint16_t)~(1u << bit);
            defer_world_op([origin, place, bit, on]() {
                if (!g_tools_sync_fix || !o_UFOSetFlag || !C.my_place || C.my_place() != place)
                    return;
                void* pup = squadron::puppet_of(origin);
                if (modes::space_puppet_ok(pup)) {
                    callguard::Hold g(g_applying_tool_fx);
                    o_UFOSetFlag(pup, bit, on);
                    g_partner_ufo_flags_applied[origin] = {pup, g_partner_ufo_flags[origin]};
                }
            });
        } else if (op == TFX_SOOTHING_SONG) {
            uint32_t pid = r.u32();
            (void)pid;
            if (!r.ok() || space_rivals_active() || !o_SoothingSong || !a_NounMgrSpace)
                break;
            defer_world_op([]() {
                if (!g_tools_sync_fix || space_rivals_active() || !o_SoothingSong || !a_NounMgrSpace)
                    return;
                void* nm = cdecl_call<void*>(a_NounMgrSpace);
                void* pl = (nm && skg::readable(nm, 0x78)) ? F<void*>(nm, 0x74) : nullptr;
                if (pl) {
                    callguard::Hold g(g_applying_tool_fx);
                    o_SoothingSong(pl);
                }
            });
        } else if (op == TFX_MIND_ERASE) {
            uint32_t pid = r.u32();
            uint8_t is_global = r.u8();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || (!is_global && !net::finite3(&pos.x)))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            defer_world_op([pid, is_global, pos]() {
                if (!g_tools_sync_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                // Safely clear combatant last-attacker aggro memory on affected cCity buildings/turrets and
                // nearby NPC cGameDataUFOs without mutating cCity+0x2B8/+0x2BC/+0x2C0 peace-zone eastl::vector (BUG-1695).
                struct Wipe {
                    bool global;
                    net::Vec3 at;
                    void* self_ufo;
                } wipe{is_global != 0, pos, my_ufo()};
                game::for_each_object(
                    [](void* o, uint32_t n, void* u) {
                        auto& wp = *(Wipe*)u;
                        if (n != spacelogic::kCityNoun && n != spacelogic::kUfoNoun)
                            return true;
                        net::Vec3 p;
                        bool in_range = wp.global || (game::object_position(o, p) && net::dist(p, wp.at) < 45.f);
                        if (!in_range)
                            return true;
                        if (n == spacelogic::kCityNoun) {
                            clear_city_combatant_attackers(o);
                        } else if (n == spacelogic::kUfoNoun && o != wp.self_ufo && skg::readable(o, kCombat + 0x30)) {
                            clear_combatant_last_attacker((uint8_t*)o + kCombat);
                        }
                        return true;
                    },
                    &wipe);
            });
        } else if (op == TFX_ABDUCT) {
            uint32_t pid = r.u32(), noun = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !spacelogic::is_abductable_noun(noun) || !net::finite3(&pos.x))
                break;
            // BUG-1734: protect homeworlds and enforce Space Rivals ownership/war rules on TFX_ABDUCT.
            if (spacerivals::is_protected_homeworld_planet(pid))
                break;
            if (space_rivals_active()) {
                void* sr = star_record(pid & 0xFFFFFFu);
                uint32_t owner = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
                uint32_t mp = player_pol();
                bool at_war = spaceext::relation(C.sess->my_id(), origin) == spaceext::Relation::War;
                if (owner == mp && !at_war)
                    break;
            }
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            defer_world_op([origin, pid, noun, pos]() {
                if (!g_tools_sync_fix || spacerivals::is_protected_homeworld_planet(pid) || !a_Context ||
                    cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                if (space_rivals_active()) {
                    void* sr = star_record(pid & 0xFFFFFFu);
                    uint32_t owner = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
                    if (owner == player_pol() &&
                        spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::War)
                        return;
                }
                if (void* target = game::find_object(noun, pos, 10.f)) {
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold g(g_applying_tool_fx);
                    game::destroy_instance(target);
                }
            });
        } else if (op == TFX_DROP_CARGO) {
            uint32_t pid = r.u32();
            float pos[3] = {r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !net::finite3(pos))
                break;
            // BUG-1731: acknowledge partner cargo drop on same planet (ecosystem drop itself is synced via K_ECO).
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid == pid && H && M)
                H->log(M, SK_DEBUG, "space: partner %u dropped cargo on %08X at (%.1f, %.1f, %.1f)", origin, pid,
                       pos[0], pos[1], pos[2]);
        } else if (op == TFX_AOE_REPAIR || op == TFX_RALLY_CALL) {
            uint32_t place = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !net::finite3(&pos.x) || !C.my_place || C.my_place() != place || !coop_bonuses_allowed())
                break;
            if (op == TFX_AOE_REPAIR) {
                double& last_rx = g_aoe_repair_rx_at.emplace(origin, -100.0).first->second;
                if (!spacelogic::aoe_repair_ready(last_rx, now))
                    break; // GD-46: 1.0s receiver throttle (~7% Max HP/s)
                last_rx = now;
            }
            defer_world_op([op, place, pos]() {
                if (!g_tools_sync_fix || !C.my_place || C.my_place() != place || !coop_bonuses_allowed())
                    return;
                void* u = my_ufo();
                if (u && skg::readable(u, kPos + 12)) {
                    net::Vec3 myp{F<float>(u, kPos), F<float>(u, kPos + 4), F<float>(u, kPos + 8)};
                    // BUG-1785 (SPACE-16): ignore planet zoom altitude via repair_distance on planets, and auto-expire Rally Call bit 3.
                    float dist = (place & 0x40000000u) ? repair_distance(myp, pos) : net::dist(myp, pos);
                    if (dist < 90.f) {
                        callguard::Depth ra(spaceext::remote_action_depth());
                        callguard::Hold g(g_applying_tool_fx);
                        if (op == TFX_AOE_REPAIR && a_AddHealth && skg::readable(u, kMaxHp + 4)) {
                            float mhp = F<float>(u, kMaxHp);
                            if (mhp > 0.f && std::isfinite(mhp))
                                thiscall<void>(a_AddHealth, (uint8_t*)u + kCombat,
                                               mhp * spacelogic::kAoeRepairHealFrac);
                        } else if (op == TFX_RALLY_CALL && o_UFOSetFlag) {
                            o_UFOSetFlag(u, 3, 1);
                            if (H) {
                                g_rally_flag_until = H->time_seconds() + 30.0;
                                g_rally_flag_epoch = spaceext::world_epoch();
                            }
                        }
                    }
                }
            });
        } else if (op == TFX_STATIC_CLING) {
            uint32_t pid = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !net::finite3(&pos.x))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            // BUG-1731: halt nearby non-player creatures on the same planet when a partner fires Static Cling.
            defer_world_op([pid, pos]() {
                if (!g_tools_sync_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                struct Cling {
                    net::Vec3 at;
                } cling{pos};
                game::for_each_object(
                    [](void* o, uint32_t n, void* u) {
                        auto& cl = *(Cling*)u;
                        if (n != spacelogic::kCreatureNoun && n != spacelogic::kCitizenNoun)
                            return true;
                        net::Vec3 p;
                        if (game::object_position(o, p) && net::dist(p, cl.at) < 35.f)
                            game::stop(o);
                        return true;
                    },
                    &cling);
            });
        } else if (op == TFX_SUPERSIZER) {
            uint32_t pid = r.u32();
            std::array<uint32_t, 3> key{r.u32(), r.u32(), r.u32()};
            std::array<float, 3> pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || (key[0] | key[1] | key[2]) == 0 || !net::finite3(pos.data()))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            defer_world_op([pid, key, pos]() {
                if (!g_tools_sync_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid ||
                    !o_ToolMsg)
                    return;
                if (!g_tool_listener)
                    probe_tool_listener();
                if (!g_tool_listener || !skg::readable(g_tool_listener, 0x1C))
                    return;
                uint32_t saved_key[3] = {F<uint32_t>(g_tool_listener, 0x04), F<uint32_t>(g_tool_listener, 0x08),
                                         F<uint32_t>(g_tool_listener, 0x0C)};
                F<uint32_t>(g_tool_listener, 0x04) = key[0];
                F<uint32_t>(g_tool_listener, 0x08) = key[1];
                F<uint32_t>(g_tool_listener, 0x0C) = key[2];
                F<float>(g_tool_listener, 0x10) = pos[0];
                F<float>(g_tool_listener, 0x14) = pos[1];
                F<float>(g_tool_listener, 0x18) = pos[2];
                {
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold g(g_applying_tool_fx);
                    o_ToolMsg(g_tool_listener, kMsgSupersizer, nullptr);
                }
                F<uint32_t>(g_tool_listener, 0x04) = saved_key[0];
                F<uint32_t>(g_tool_listener, 0x08) = saved_key[1];
                F<uint32_t>(g_tool_listener, 0x0C) = saved_key[2];
            });
        } else if (op == TFX_CROP_CIRCLE) {
            uint32_t pid = r.u32();
            float pos[3] = {r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !net::finite3(pos))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid == pid && C.notice)
                C.notice(spaceext::name_of(origin) + spaceext::tr(" drew a crop circle nearby", " нарисовал(а) круги на полях"));
        } else if (op == TFX_STORE_TRADE) {
            uint32_t sid = r.u32();
            if (!r.ok() || !sid || space_rivals_active())
                break;
            if (H && M)
                H->log(M, SK_DEBUG, "space: partner %u committed NPC store trade in star %08X", origin, sid);
        } else if (op == TFX_BEAM_DOWN) {
            uint32_t pid = r.u32();
            if (r.ok() && pid && C.notice) {
                std::string who = spaceext::name_of(origin);
                C.notice(who + spaceext::tr(" beamed down to the planet surface", " высадился(лась) на поверхность планеты"));
            }
        } else if (op == TFX_HOLOGRAM) {
            uint32_t pid = r.u32();
            float pos[3] = {r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !net::finite3(pos))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid == pid && C.notice)
                C.notice(spaceext::name_of(origin) + spaceext::tr(" deployed a Hologram Scout", " запустил(а) голограмму-разведчика"));
        }
        break;
    }
    case K_ENTITY_RENAME: {
        uint8_t is_star = r.u8();
        uint32_t id = r.u32();
        std::string name = r.str8();
        if (!r.ok() || !g_rename_sync_fix || !in_space() || !id || name.empty() || name.size() > 64)
            break;
        std::u16string u16 = utf8_to_u16(name);
        if (u16.empty())
            break;
        // BUG-1734 / BUG-1735 / BUG-1787 (SPACE-21): in Space Rivals restrict renames to stars/planets owned by
        // origin's mirror empire, defer o_StarSetName / o_PlanetSetName out of Present, record on Host for rejoin
        // replay, and queue off-star planet renames until the star's planets are generated.
        defer_world_op([origin, is_star, id, name = std::move(name), u16 = std::move(u16)]() {
            if (!g_rename_sync_fix || !in_space())
                return;
            uint32_t sid = id & 0xFFFFFFu;
            if (space_rivals_active()) {
                void* sr = star_record(sid);
                uint32_t owner = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
                uint32_t origin_pol = spaceallies::mirror_pol_of(origin);
                if (!origin_pol || origin_pol == 0xFFFFFFFFu || owner != origin_pol)
                    return;
            }
            record_custom_rename(is_star, id, name);
            const char16_t* view[2] = {u16.data(), u16.data() + u16.size()};
            if (is_star && o_StarSetName) {
                if (void* sr = star_record(sid)) {
                    g_rename_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold rg(g_applying_rename);
                    o_StarSetName(sr, view);
                }
            } else if (!is_star && o_PlanetSetName) {
                if (void* pr = planet_record_checked(id)) {
                    g_rename_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold rg(g_applying_rename);
                    o_PlanetSetName(pr, view);
                } else {
                    uint32_t ep = spaceext::world_epoch();
                    if (g_pending_planet_renames_epoch != ep) {
                        g_pending_planet_renames.clear();
                        g_pending_planet_renames_epoch = ep;
                    }
                    if (g_pending_planet_renames.count(id) || g_pending_planet_renames.size() < kPendingPlanetRenamesMax)
                        g_pending_planet_renames[id] = u16;
                }
            }
        });
        break;
    }
    case K_ESCORT_STATE:
        squadron::on_escort_state(origin, r);
        break;
    default:
        spaceext::dispatch(kind, origin, r); // the features of space_ext.h
        break;
    }
}

// a gift (K_GIFT) or a gift that came back (K_GIFT_BACK) for us
static void on_gift(uint8_t kind, uint8_t origin, const Key& k, int n)
{
    if (g_gift_refund_fix && (n < 1 || n > 999))
        return;
    if (kind == K_GIFT && g_gift_hold) { // tests: the answer is still on its way
        g_gifts_held.push_back({origin, k, n});
        return;
    }
    // A war can start while a gift is in flight or waiting for a cargo restore. A refund is still owed.
    const bool blocked = kind == K_GIFT && !gift_ally(origin);
    const bool restoring = kind == K_GIFT && !blocked && spaceext::hold_grants();
    if (restoring && g_gifts_wait.size() < 64) { // BUG-1415: not into the replaced hold
        g_gifts_wait.push_back({{origin, k, n}, spaceext::world_epoch()});
        g_gift_waited++;
        H->log(M, SK_INFO, "space: %d spice from %s waits for the own hold's restore (BUG-1415)", n, name(origin).c_str());
        return;
    }
    if (kind == K_GIFT_BACK && g_gift_refund_fix) {
        auto same = [&](const GiftOut& g) { return g.to == origin && g.n == n && !memcmp(g.key.v, k.v, sizeof k.v); };
        auto it = std::find_if(g_gifts_out.begin(), g_gifts_out.end(), same);
        if (g_gift_newest_fix) { // BUG-0828: the newest one
            auto r = std::find_if(g_gifts_out.rbegin(), g_gifts_out.rend(), same);
            it = r == g_gifts_out.rend() ? g_gifts_out.end() : std::prev(r.base());
        }
        if (it == g_gifts_out.end()) {
            g_gift_back_stray++; // a duplicate or a stray answer: nothing was taken for it
            return;
        }
        GiftOut g = *it;
        g_gifts_out.erase(it); // before anything is paid: once
        // BUG-0225: another Space world in memory now (a load came between): gift_owed_tick decides
        bool other_world = spaceext::owed_id() && g.epoch != spaceext::world_epoch();
        if (other_world || spaceext::hold_grants() || !add_spice(k, n)) { // BUG-1415: not into the replaced hold
            g_gifts_owed.push_back({k, n, g.epoch, g.tag});
            g_gift_back_owed++;
            if (C.notice && gift_ally(origin)) {
                char b[220];
                snprintf(b, sizeof b, i18n::tr("%s had no room: %d spice comes back to your cargo hold in Space"),
                         name(origin).c_str(), n);
                C.notice(b);
            }
            return;
        }
        g_gift_back_paid++;
        if (C.notice) {
            char b[200];
            if (gift_ally(origin))
                snprintf(b, sizeof b, i18n::tr("%s had no room: %d spice came back"), name(origin).c_str(), n);
            else
                snprintf(b, sizeof b, i18n::tr("%d spice came back to your cargo hold"), n);
            C.notice(b);
        }
        return;
    }
    {
        // A full waiting queue must take the same return path as a full inventory.
        if (!blocked && !(restoring && g_gift_full_fix) && !(kind == K_GIFT && g_gift_noroom) && add_spice(k, n)) {
            if (kind == K_GIFT)
                g_gifts_got++;
            if (C.notice) {
                char b[200];
                snprintf(b, sizeof b,
                         kind == K_GIFT ? i18n::tr("%s gave you %d spice")
                                        : i18n::tr("%s had no room: %d spice came back"),
                         name(origin).c_str(), n);
                C.notice(b);
            }
        } else if (kind == K_GIFT) { // no alliance or no free cargo slot: send it back
            net::Writer w;
            wire::space_core::Gift gm{origin, {}, n};
            memcpy(gm.key.v, k.v, sizeof gm.key.v);
            gm.write(w);
            send(K_GIFT_BACK, w);
            if (!blocked && C.notice) {
                char b[200];
                snprintf(b, sizeof b, i18n::tr("no free cargo slot for %s's spice"), name(origin).c_str());
                C.notice(b);
            }
        }
    }
}

// BUG-0226: owed spice, back in Space (also after the session ended)
static void gift_owed_tick()
{
    if (!g_gifts_wait.empty() && in_space() && inventory() && !spaceext::hold_grants()) { // BUG-1415: the restore is done
        auto wait = std::move(g_gifts_wait);
        g_gifts_wait.clear();
        for (auto& w : wait)
            if (w.epoch == spaceext::world_epoch())
                on_gift(K_GIFT, w.g.origin, w.g.key, w.g.n);
            else {
                g_gift_wait_dropped++;
                H->log(M, SK_INFO, "space: %d spice that waited for the restore dropped: another Space world", w.g.n);
            }
    }
    if (g_gifts_owed.empty() || !in_space() || !inventory() || spaceext::hold_grants()) // BUG-1415
        return;
    auto owed = std::move(g_gifts_owed);
    g_gifts_owed.clear();
    for (auto& o : owed) {
        if (spaceext::owed_id()) { // BUG-0225: the same world, or its file saved after the gift
            auto a = spaceext::owed_action(o.tag);
            if (a == spacelogic::OwedAction::Keep) {
                g_gifts_owed.push_back(o); // another game: paid when that one is loaded again
                continue;
            }
            if (a == spacelogic::OwedAction::Drop) {
                g_gift_back_dropped++;
                H->log(M, SK_INFO, "space: %d spice owed from world %u (%s) dropped", o.n, o.tag.epoch,
                       o.tag.game.c_str());
                continue;
            }
        } else if (o.epoch != spaceext::world_epoch()) {
            g_gift_back_dropped++;
            H->log(M, SK_INFO, "space: %d spice owed from another Space world dropped", o.n);
            continue;
        }
        if (add_spice(o.key, o.n)) {
            g_gift_back_paid++;
            if (C.notice) {
                char b[160];
                snprintf(b, sizeof b, i18n::tr("%d spice came back to your cargo hold"), o.n);
                C.notice(b);
            }
        } else {
            g_gift_back_dropped++;
            if (C.notice) {
                char b[160];
                snprintf(b, sizeof b, i18n::tr("%d spice came back: no room, lost"), o.n);
                C.notice(b);
            }
        }
    }
    while (g_gifts_owed.size() > spacelogic::kOwedKeepMax) {
        g_gift_back_dropped++;
        g_gifts_owed.erase(g_gifts_owed.begin());
    }
}

// ---------------- frame ----------------
void tick(double now)
{
    spaceext::tick_all(now); // features check the stage and the session themselves (and the world epoch)
    down_world_tick(now);    // BUG-0229: first end or pause the disabled state,
    down_owed_tick();        // BUG-0228: then an owed clear of its invincibility
    gift_owed_tick();        // BUG-0226
    terra_late_tick(now);    // BUG-1155
    star_species_tick(now);  // BUG-1626
    peer_replay_tick(now);   // BUG-1736: paced per-peer unicast join replays
    if (!in_space() || !connected())
        return;
    if (C.partners)
        for (auto& p : C.partners())
            if (uint32_t s = star_of(p.place))
                g_last_star[p.id] = s;
    down_tick(now);
    respawn_tick(now);
    terra_tick(now);
    terrain_hold_tick(now); // BUG-0900
    tut_sync_tick(now);     // BUG-1559
    adv_mission_tick();     // BUG-1630
    world_tools_tick();     // BUG-1646 / BUG-1666: apply queued off-planet buildings/monoliths on landing
    for (auto it = g_partner_down.begin(); it != g_partner_down.end();)
        it = now > it->second + 2 ? g_partner_down.erase(it) : std::next(it);
    // a disabled partner here: a beacon on its ship
    if (C.beacon)
        for (auto& p : partners_here())
            if (g_partner_down.count(p.id)) {
                int left = (int)std::max(0.0, g_partner_down[p.id] - now);
                C.beacon(p.pos, "REPAIR " + p.name + " (" + std::to_string(left) + " s)", 0.25, 0xFFFF6040);
            }
}

void draw_overlay()
{
    spaceext::overlay_all();
    if (!g_down || !in_space())
        return;
    int sw = 0, sh = 0;
    H->screen_size(&sw, &sh);
    double now = H->time_seconds();
    int left = (int)std::max(0.0, g_down_until - now);
    char b[160];
    snprintf(b, sizeof b, "SHIP DISABLED  %d s  -  a partner repairs it by flying close", left);
    uint32_t col = ((int)(now * 3)) & 1 ? 0xFFFF5030 : 0xFFFFD040;
    H->overlay_text(sw / 2 - utf8::overlay_width(b) / 2, sh / 4, col, b); // cells, not bytes (BUG-0159)
    if (g_repair_t > 0) {
        std::string bar = "repair ";
        int n = (int)(g_repair_t / kRepairHold * 10);
        for (int i = 0; i < 10; i++)
            bar += i < n ? "■" : "□";
        H->overlay_text(sw / 2 - 80, sh / 4 + 26, 0xFF60FF60, bar.c_str());
    }
}

void on_session_end()
{
    if (g_down) {
        g_down = false;
        g_down_has_pos = false;
        clear_down_invincible();
    }
    g_down_has_pos = false;
    g_aoe_repair_rx_at.clear();
    g_pending_destroy_cities.clear();
    g_partner_down.clear();
    g_last_star.clear();
    g_raid_since.clear();
    g_terra_planet = 0;
    g_terra_rec_place = 0; // BUG-0883
    g_terra_kept.clear();  // BUG-1155
    g_terra_pending.clear();
    g_terra_partner_star.clear();
    g_peer_replay.clear();
    g_pending_busters.clear();
    g_destroyed_planets.clear();
    g_custom_renames.clear();
    g_custom_renames_epoch = 0;
    g_pending_planet_renames.clear();
    g_pending_planet_renames_epoch = 0;
    g_partner_ufo_flags.clear();
    g_partner_ufo_flags_applied.clear();
    g_rally_flag_until = 0.0;
    g_rally_flag_epoch = 0;
    {
        std::lock_guard<std::mutex> lk(g_star_gen_mtx);
        g_star_gen.clear(); // BUG-1614
        g_star_species_cache.clear();
        g_star_species_pending.clear();
        g_star_species_out_q.clear();
        g_star_species_want_q.clear();
        g_star_gen_out_q.clear();
        g_star_species_epoch = 0;
    }
    g_pending_place_objs.clear();
    g_pending_monoliths.clear();
    g_deferred_world_ops.clear();
    g_deferred_world_ops_queued = false;
    g_gifts_out.clear(); // unanswered gifts most likely arrived (only a failure is answered); g_gifts_owed stays
    g_gifts_held.clear();
    g_gift_hold = g_gift_noroom = false;
    g_partner_colonize_tut_epoch = 0; // BUG-1539
    g_tut_last_mask = 0;              // BUG-1559
    g_tut_host_mask = 0;
    g_tut_last_epoch = 0;
    g_tut_last_peers = 0;
    g_tut_host_valid = false;
    g_tut_last_poll = 0;
    g_tut_guest_last_apply = 0;
    reset_mission_sync_state();
    spaceext::session_end_all();
}
LIFECYCLE_HOOK("spacecoop.session", lifecycle::kSessionEnd, -40, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session (the Space features: spaceext::session_end_all)
LIFECYCLE_HOOK("spacecoop.mission_world", lifecycle::kWorldChange, -38,
               [](const lifecycle::Ctx&) {
                   reset_mission_sync_state();
                   g_pending_place_objs.clear();
                   g_pending_monoliths.clear();
                   g_pending_destroy_cities.clear();
                   g_pending_busters.clear();
                   g_destroyed_planets.clear();
                   g_custom_renames.clear();
                   g_custom_renames_epoch = 0;
                   g_pending_planet_renames.clear();
                   g_pending_planet_renames_epoch = 0;
                   g_partner_ufo_flags_applied.clear();
                   g_rally_flag_until = 0.0;
                   g_rally_flag_epoch = 0;
                   g_deferred_world_ops.clear();
                   g_deferred_world_ops_queued = false;
                   g_tool_listener = nullptr;
                   g_tool_listener_probed_epoch = 0;
                   g_peer_replay.clear();
               },
               true);
LIFECYCLE_HOOK("spacecoop.star_gen_join", lifecycle::kPlayerJoin, 10,
               [](const lifecycle::Ctx& c) {
                   g_peer_replay.erase(c.player);
                   g_partner_ufo_flags.erase(c.player);
                   g_partner_ufo_flags_applied.erase(c.player);
                   replay_star_gen_to(c.player);
                   replay_star_species_to(c.player);
                   enqueue_buster_replay(c.player);
                   enqueue_rename_replay(c.player);
               }, false); // SP-14 / BUG-1626 / BUG-1736 / BUG-1785 / BUG-1787: paced unicast replay on guest join
LIFECYCLE_HOOK("spacecoop.ufo_flags_leave", lifecycle::kPlayerLeave, 10,
               [](const lifecycle::Ctx& c) {
                   g_partner_ufo_flags.erase(c.player);
                   g_partner_ufo_flags_applied.erase(c.player);
                   g_aoe_repair_rx_at.erase(c.player);
               }, false);

bool init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    auto S = [](const char* n) { return H->sym(n); };
    a_PlayerUFOGet = S("Simulator::cSimulatorPlayerUFO::Get");
    a_Context = S("SporeCoop::Space_GetCurrentContext");
    a_ActivePlanet = S("SporeCoop::Space_GetActivePlanet");
    a_StarMgr = S("Simulator::cStarManager::Get");
    a_MsgMgr = S("App::IMessageManager::Get");
    a_GetStarRecord = S("Simulator::cStarManager::GetStarRecord");
    a_ModeSpace = S("Simulator::cAppModeSpace::ptr");
    a_EnterSystem = S("Simulator::cAppModeSpace::EnterSolarSystem");
    a_LeavePlanet = S("Simulator::cAppModeSpace::LeavePlanet");
    a_TravelSystem = S("Simulator::cAppModeSpace::TravelToStarSystem");
    a_PlanetCleanup = S("SporeCoop::PlanetModelCleanup");
    a_PlanetCleanupMgr = S("SporeCoop::PlanetModelMgr_ptr");
    a_AddHealth = S("Simulator::cCombatant::AddHealth");
    a_SetHealth = S("Simulator::cCombatant::SetHealth");
    a_Destroyed = S("Simulator::cGameDataUFO::PlayerDestroyed");
    a_SetState = S("Simulator::cMission::SetState");
    a_TerraA = S("Simulator::cTerraformingManager::AddAtmosphereDelta");
    a_TerraW = S("Simulator::cTerraformingManager::AddWaterDelta");
    a_TerraT = S("Simulator::cTerraformingManager::AddTemperatureDelta");
    a_TerraMgr = S("Simulator::cTerraformingManager::Get");
    a_TerraSetActive = S("SporeCoop::PlanetTerrain_SetTerraforming"); // BUG-0749
    a_SpaceGame = S("Simulator::cSimulatorSpaceGame::ptr");
    a_AddItemByKey = S("Simulator::cPlayerInventory::AddItemByKey");
    a_Trading = S("Simulator::cSpaceTrading::Get");
    a_CreateTrading = S("Simulator::cSpaceTrading::CreateTradingObject");
    a_AddMoney = S("Simulator::cEmpire::AddMoney");
    a_PlayerEmpire = S("Simulator::GetPlayerEmpire");
    a_CinematicMgr = S("Simulator::cCinematicManager::Get");
    a_MessageMgr = S("App::IMessageManager::Get");
    a_MissionMgr = S("Simulator::cMissionManager::Get");
    a_SetFlightSchool = S("SporeCoop::MissionManager_SetFlightSchoolFinished");
    a_SetMission201 = S("SporeCoop::MissionManager_SetMission201Finished");
    a_CreateMission = S("SporeCoop::cMissionManager_CreateMission");
    a_MissionSetTarget = S("SporeCoop::cMission_SetTargetPlanet");
    a_MissionAccept = S("SporeCoop::cMission_Accept");
    a_RequirePlanets = S("Simulator::cStarManager::RequirePlanetsForStar");
    a_GetPlanetRecords = S("Simulator::cStarRecord::GetPlanetRecords");
    a_EmpireRequireHome = S("cEmpire_RequireHomePlanet");
    a_HomePlanetRec = S("SporeCoop::GetPlayerHomePlanetRecord");
    a_CommMgrGet = S("Simulator::cCommManager::Get");
    a_CommRemovePtr = S("SporeCoop::cCommManager_RemoveCommEventPtr");
    a_MarkMissionCompleted = S("SporeCoop::cMissionManager_MarkMissionCompleted");
    a_AdvanceEmpireMission = S("SporeCoop::cPlayer_AdvanceEmpireMissionIndex");
    a_HasMissionsAvail = S("Simulator::cMissionManager::HasMissionsAvailable");
    a_SetTechLevel = S("SporeCoop::cPlanetRecord_SetTechLevel");
    g_ok = a_PlayerUFOGet && a_Context && a_ActivePlanet;
    if (a_SetState)
        H->hook_create(M, (void*)a_SetState, (void*)h_SetState, (void**)&o_SetState);
    if (a_HasMissionsAvail)
        H->hook_create(M, (void*)a_HasMissionsAvail, (void*)h_HasMissionsAvail, (void**)&o_HasMissionsAvail);
    a_ColonizeFinish = S("SporeCoop::cMissionColonize_FinishObjective");
    if (uintptr_t cu = S("SporeCoop::cMissionColonize_Update"); cu && a_ColonizeFinish)
        H->hook_create(M, (void*)cu, (void*)h_ColonizeUpdate, (void**)&o_ColonizeUpdate);
    if (uintptr_t ge = S("SporeCoop::cAppModeSpace_OnGalaxyEntered"))
        H->hook_create(M, (void*)ge, (void*)h_GalaxyEntered, (void**)&o_GalaxyEntered);
    a_Rng = S("Math::RandomNumberGenerator::global_ptr");
    a_SmGetEmpire = S("Sim_StarManager_GetEmpire");
    a_EmpireSetSpecies = S("Simulator::cEmpire::SetSpeciesProfile");
    uintptr_t ri = S("Math::RandomNumberGenerator::RandomInt"), rf = S("Math::RandomNumberGenerator::RandomFloat"),
              rp = S("Simulator::cStarManager::RequirePlanetsForStar"),
              rn = S("Simulator::cSpaceNames::GenerateRandomName");
    if (a_Rng && ri && rf && rp && rn && H->hook_create(M, (void*)ri, (void*)h_RandomInt, (void**)&o_RandomInt) == 0 &&
        H->hook_create(M, (void*)rf, (void*)h_RandomFloat, (void**)&o_RandomFloat) == 0 &&
        H->hook_create(M, (void*)rn, (void*)h_RandomName, (void**)&o_RandomName) == 0)
        H->hook_create(M, (void*)rp, (void*)h_RequirePlanets, (void**)&o_RequirePlanets);
    a_BuildSpiceCommodities = S("SporeCoop::cSpaceTrading_BuildSpiceCommodities"); // BUG-1615
    if (uintptr_t sf = S("SporeCoop::cSpaceTrading_FillNPCStore"); sf && o_RandomInt) // BUG-0747
        H->hook_create(M, (void*)sf, (void*)h_StoreFill, (void**)&o_StoreFill);
    if (uintptr_t as = S("Simulator::cSpaceTrading::AssignPlanetSpice"); as && o_RandomFloat) // BUG-1615
        H->hook_create(M, (void*)as, (void*)h_AssignPlanetSpice, (void**)&o_AssignPlanetSpice);
    if (uintptr_t prof = S("cStarRecord_GetSpeciesProfile"))
        H->hook_create(M, (void*)prof, (void*)h_SpeciesProfile, (void**)&o_SpeciesProfile);
    if (uintptr_t mprof = S("Editors::cSpeciesManager::GetSpeciesProfile")) // BUG-1614
        H->hook_create(M, (void*)mprof, (void*)h_MgrSpeciesProfile, (void**)&o_MgrSpeciesProfile);
    if (uintptr_t pp = S("Simulator::cStarManager::PickPlantSpecies")) // BUG-1614
        H->hook_create(M, (void*)pp, (void*)h_PickPlantSpecies, (void**)&o_PickPlantSpecies);
    if (uintptr_t pa = S("Simulator::cStarManager::PickAnimalSpecies")) // BUG-1614
        H->hook_create(M, (void*)pa, (void*)h_PickAnimalSpecies, (void**)&o_PickAnimalSpecies);
    if (a_TerraA && a_TerraW && a_TerraT) {
        H->hook_create(M, (void*)a_TerraA, (void*)h_TerraA, (void**)&o_Terra[0]);
        H->hook_create(M, (void*)a_TerraW, (void*)h_TerraW, (void**)&o_Terra[1]);
        H->hook_create(M, (void*)a_TerraT, (void*)h_TerraT, (void**)&o_Terra[2]);
    }
    a_TerrainActive = S("SporeCoop::Terrain_GetActive"); // BUG-0763
    if (uintptr_t tm = S("SporeCoop::SpaceToolListener_HandleMessage"))
        H->hook_create(M, (void*)tm, (void*)h_ToolMsg, (void**)&o_ToolMsg);
    if (uintptr_t th = S("Simulator::cToolStrategy::OnHit"))
        H->hook_create(M, (void*)th, (void*)h_ToolHit, (void**)&o_ToolHit);
    if (uintptr_t sc = S("Terrain::cTerrainSphere::SetColors"))
        H->hook_create(M, (void*)sc, (void*)h_SetColors, (void**)&o_SetColors);
    a_SpaceGamePtr = S("Simulator::cSimulatorSpaceGame::ptr");
    a_StartGenesis = S("SporeCoop::cSimPlanetHighLOD_StartGenesis");
    a_StartMonolith = S("SporeCoop::cSimulatorSpaceGame_StartMonolithUplift");
    if (uintptr_t gh = S("Simulator::cGenesisDeviceToolStrategy::OnHit"))
        H->hook_create(M, (void*)gh, (void*)h_GenesisHit, (void**)&o_GenesisHit);
    if (uintptr_t gu = S("SporeCoop::cSimPlanetHighLOD_UpdateGenesis"))
        H->hook_create(M, (void*)gu, (void*)h_GenesisUpdate, (void**)&o_GenesisUpdate);
    if (uintptr_t pb = S("SporeCoop::Planet_PlaceBuilding"))
        H->hook_create(M, (void*)pb, (void*)h_PlaceBldg, (void**)&o_PlaceBldg);
    if (uintptr_t pu = S("SporeCoop::Planet_PlaceUberTurret"))
        H->hook_create(M, (void*)pu, (void*)h_PlaceUber, (void**)&o_PlaceUber);
    a_DestroyCity = S("Simulator::cSimPlanetHighLOD::DestroyCity");
    if (uintptr_t cd = S("Simulator::cCombatant::TakeDamage"))
        H->hook_create(M, (void*)cd, (void*)h_CombatantDamage, (void**)&o_CombatantDamage);
    if (uintptr_t sgm = S("SporeCoop::cSimulatorSpaceGame_HandleMessage"))
        H->hook_create(M, (void*)sgm, (void*)h_SpaceGameMsg, (void**)&o_SpaceGameMsg);
    a_NounMgrSpace = S("Simulator::cGameNounManager::Get");
    a_AllCitiesSpace = S("Simulator::cGameNounManager::GetAllCities");
    a_WriteCityDataSpace = S("SporeCoop::City_WriteCityData");
    if (uintptr_t uf = S("SporeCoop::cGameDataUFO_SetFlag"))
        H->hook_create(M, (void*)uf, (void*)h_UFOSetFlag, (void**)&o_UFOSetFlag);
    if (uintptr_t ss = S("SporeCoop::cPlayer_StartSoothingSong"))
        H->hook_create(M, (void*)ss, (void*)h_SoothingSong, (void**)&o_SoothingSong);
    if (uintptr_t me = S("Simulator::cMindEraseToolStrategy::OnHit"))
        H->hook_create(M, (void*)me, (void*)h_MindEraseHit, (void**)&o_MindEraseHit);
    if (uintptr_t gme = S("Simulator::cGlobalMindEraseToolStrategy::WhileFiring"))
        H->hook_create(M, (void*)gme, (void*)h_GlobalMindEraseFire, (void**)&o_GlobalMindEraseFire);
    if (uintptr_t ab = S("Simulator::cAbductToolStrategy::OnHit"))
        H->hook_create(M, (void*)ab, (void*)h_AbductHit, (void**)&o_AbductHit);
    if (uintptr_t dc = S("Simulator::cDropCargoToolStrategy::WhileFiring"))
        H->hook_create(M, (void*)dc, (void*)h_DropCargoFire, (void**)&o_DropCargoFire);
    if (uintptr_t ar = S("Simulator::cRepairAOEToolStrategy::WhileFiring"))
        H->hook_create(M, (void*)ar, (void*)h_RepairAOEFire, (void**)&o_RepairAOEFire);
    if (uintptr_t rc = S("Simulator::cRallyCallToolStrategy::WhileFiring"))
        H->hook_create(M, (void*)rc, (void*)h_RallyCallFire, (void**)&o_RallyCallFire);
    if (uintptr_t hg = S("Simulator::cGetOutOfUFOToolStrategy::OnHit"))
        H->hook_create(M, (void*)hg, (void*)h_HologramHit, (void**)&o_HologramHit);
    if (uintptr_t cc = S("Simulator::cCropCirclesToolStrategy::OnHit"))
        H->hook_create(M, (void*)cc, (void*)h_CropCircleHit, (void**)&o_CropCircleHit);
    if (uintptr_t sc = S("SporeCoop::cNPCStore_CommitTrade"))
        H->hook_create(M, (void*)sc, (void*)h_StoreCommit, (void**)&o_StoreCommit);
    if (uintptr_t pn = S("SporeCoop::cPlanetRecord_SetName"))
        H->hook_create(M, (void*)pn, (void*)h_PlanetSetName, (void**)&o_PlanetSetName);
    if (uintptr_t sn = S("SporeCoop::cStarRecord_SetName"))
        H->hook_create(M, (void*)sn, (void*)h_StarSetName, (void**)&o_StarSetName);
    H->log(M, SK_INFO, "space co-op: rescue %s, jump %s, missions %s, terraform %s, cargo %s",
           a_AddHealth && a_Destroyed ? "on" : "off", a_TravelSystem && a_GetStarRecord ? "on" : "off",
           a_SetState ? "on" : "off", a_TerraA ? "on" : "off", a_CreateTrading && a_Trading ? "on" : "off");
    spaceext::init_all(H, M, &C);
    return g_ok;
}

std::vector<syncdbg::Entry> nav_entries()
{
    std::vector<syncdbg::Entry> v;
    if (!in_space() || !a_StarMgr || !a_Context)
        return v;
    int ctx = cdecl_call<int>(a_Context);
    void* sm = cdecl_call<void*>(a_StarMgr);
    if (!sm || IsBadReadPtr(sm, 0xD0))
        return v;
    char key[24];
    if (ctx == 0) {
        // on a planet: its cities (GetAllCities 0xACE1C0, cCity +0x124 position, +0x30 political
        // id), key T<index> for ours (a click opens the city planner), X<index> for others
        static uintptr_t all = H->sym("Simulator::cGameNounManager::GetAllCities");
        void* nm = game::noun_manager();
        void* vec = all && nm ? thiscall<void*>(all, nm) : nullptr;
        void* me = my_ufo();
        if (!vec || !me)
            return v;
        void** b = F<void**>(vec, 0);
        void** e = F<void**>(vec, 4);
        int i = 0;
        for (void** it = b; it && it < e && v.size() < 64; ++it, ++i) {
            void* c = *it;
            if (!c || IsBadReadPtr(c, 0x130) || !game::object_alive(c))
                continue;
            snprintf(key, sizeof key, "%c%d", F<uint32_t>(c, 0x30) == F<uint32_t>(me, 0x30) ? 'T' : 'X', i);
            auto& q = F<float[3]>(c, 0x124);
            v.push_back({key, {q[0], q[1], q[2]}, {0, 0, 0, 1}});
        }
    } else if (ctx == 1) {
        // the loaded cPlanet objects of the current system: cStarManager +0x50..+0x54 (the list
        // RecordToPlanet 0xBB5B20 searches); cPlanet +0x04 position, +0x13C record (docs/re/space.md 7.9).
        // The list also keeps the planets of the player's colonies in other systems (positions in
        // their own system): only the active star's planets (PlanetID & 0xFFFFFF = StarID)
        static uintptr_t active_rec = H->sym("Simulator::GetActiveStarRecord");
        void* star = active_rec ? cdecl_call<void*>(active_rec) : nullptr;
        uint32_t sid = star && !IsBadReadPtr(star, 0x74) ? F<uint32_t>(star, 0x70) : 0xFFFFFFFFu;
        void** b = F<void**>(sm, 0x50);
        void** e = F<void**>(sm, 0x54);
        for (void** it = b; it && it < e && v.size() < 64; ++it) {
            void* p = *it;
            if (!p || IsBadReadPtr(p, 0x140))
                continue;
            void* rec = F<void*>(p, 0x13C);
            if (!rec || IsBadReadPtr(rec, 0x198) || (F<uint32_t>(rec, 0x184) & 0xFFFFFFu) != sid)
                continue;
            snprintf(key, sizeof key, "%c%08X", F<int>(rec, 0x194) == 5 ? 'C' : 'P', F<uint32_t>(rec, 0x184));
            auto& q = F<float[3]>(p, 0x04);
            v.push_back({key, {q[0], q[1], q[2]}, {0, 0, 0, 1}});
        }
    } else if (ctx == 2) {
        // galaxy view: star records near the own ship. cStarManager +0xC8 = sectors (20 bytes each,
        // first dword = array of cStarRecord*, as GetStarRecord 0xBA6EB0 indexes them: StarID =
        // sector << 12 | index); cStarRecord +0x3C position (galaxy coordinates), +0x54 empire id,
        // +0x70 StarID (docs/re/space.md 7.9)
        void* me = my_ufo();
        if (!me)
            return v;
        net::Vec3 at = ufo_pos(me);
        uint8_t* sb = F<uint8_t*>(sm, 0xC8);
        uint8_t* se = F<uint8_t*>(sm, 0xCC);
        if (!sb || se <= sb || (se - sb) / 20 > 4096 || IsBadReadPtr(sb, se - sb))
            return v;
        // (stars are ~1 unit apart and the drive reaches a few units: only the neighbourhood; every
        // star of the galaxy would fill the list in sector order and miss the near ones)
        for (uint8_t* sec = sb; sec + 20 <= se && v.size() < 200; sec += 20) {
            void** b = F<void**>(sec, 0);
            void** e = F<void**>(sec, 4);
            if (!b || e <= b || e - b > 4096 || IsBadReadPtr(b, (e - b) * 4))
                continue;
            for (void** it = b; it < e && v.size() < 200; ++it) {
                void* r = *it;
                if (!r || IsBadReadPtr(r, 0x74))
                    continue;
                auto& q = F<float[3]>(r, 0x3C);
                net::Vec3 p{q[0], q[1], q[2]};
                if (net::dist(p, at) > 8.f)
                    continue;
                snprintf(key, sizeof key, "%c%08X", F<uint32_t>(r, 0x54) == F<uint32_t>(me, 0x30) ? 'H' : 'S',
                         F<uint32_t>(r, 0x70));
                v.push_back({key, p, {0, 0, 0, 1}});
            }
        }
    }
    return v;
}

std::string status()
{
    char b[1280];
    snprintf(b, sizeof b,
             "space co-op: down=%d rescues=%u lost=%u raids=%u raids_told=%u raid_bonus=%u missions_sent=%u "
             "tools_got=%u terra_sent=%u terra_got=%u terra_enabled=%u terra_rec_sent=%u terra_rec_got=%u terra_rec_set=%u terra_rec_skipped=%u terra_pending=%u terra_pended=%u terra_pend_applied=%u terra_kept=%u terra_resent=%u gifts_sent=%u gifts_got=%u jumps=%u jump_rivals_blocked=%u planets_seeded=%u stores_seeded=%u galaxy_msgs_skipped=%u respawns_forced=%u "
             "partners_here=%u partners_down=%u bad_origin=%u disable_off=%u own_mirror_raids=%u terra_refused=%u "
             "down_jumps_refused=%u tut_sync_tx=%u tut_sync_rx=%u tut_flags_applied=%u tut_drive_granted=%u tut_starter_granted=%u "
             "star_gen_tx=%u star_gen_rx=%u star_gen_applied=%u star_species_tx=%u star_species_rx=%u star_species_applied=%u spices_seeded=%u names_seeded=%u "
             "adv_tx=%u adv_rx=%u adv_applied=%u mclaim_tx=%u mclaim_rx=%u mcleaned=%u mblocked=%u ally_mblocked=%u mstarter_tools=%u\n",
             (int)g_down, g_rescues, g_lost, g_raids_seen, g_raids_told, g_raid_bonus, g_missions_sent, g_tools_got,
             g_terra_sent, g_terra_got, g_terra_enabled, g_terra_rec_sent, g_terra_rec_got, g_terra_rec_set, g_terra_rec_skipped, (unsigned)g_terra_pending.size(), g_terra_pended, g_terra_pend_applied, (unsigned)g_terra_kept.size(), g_terra_resent, g_gifts_sent, g_gifts_got, g_jumps, g_jump_rivals_blocked, g_planets_seeded, g_stores_seeded, g_galaxy_msgs_skipped, g_respawns_forced,
             (unsigned)partners_here().size(), (unsigned)g_partner_down.size(), g_bad_origin, g_disable_off, g_own_mirror_raids,
             g_terra_refused, g_down_jumps_refused, g_tut_sync_tx, g_tut_sync_rx, g_tut_flags_applied,
             g_tut_drive_granted, g_tut_starter_granted, g_star_gen_tx, g_star_gen_rx, g_star_gen_applied,
             g_star_species_tx, g_star_species_rx, g_star_species_applied, g_spices_seeded, g_names_seeded,
             g_adv_missions_tx, g_adv_missions_rx, g_adv_missions_applied, g_mission_claims_tx, g_mission_claims_rx,
             g_missions_cleaned, g_missions_blocked, g_ally_missions_blocked, g_starter_tools_sent);
    return b + spaceext::status_all();
}

// tests / fixtures (docs/re/space.md 9.6): what the player's empire has, and test setup that the
// tutorial does not allow early (a colony without the colony tool, a first contact without flying there)
//   coop.space empire                          money, drive, colonies (PlanetID, stored spice), contacts
//   coop.space empire colony <PlanetID> [spice] the record-level colony of docs/re/space.md 5.3
//   coop.space empire contact <StarID>          the first contact with the empire of that star
static bool g_fpu_fix = true; // coop.space fpufix 0: ApplyRelationship called as void (BUG-0126, tests)
COOP_FIX("space.fpu", "BUG-0126", g_fpu_fix, "space: ApplyRelationship is called with its float result popped");

// The x87 register stack: TOP (0 = empty, each value left on it lowers TOP by one) and the tag word
// (0xFFFF = all registers empty). Read from a command handler, between frames: any value there
// was leaked by someone (BUG-0126).
static std::string fpu_state()
{
    uint8_t env[28] = {};
    __asm__ volatile("fnstenv %0\n\tfldenv %0" : "+m"(env));
    uint16_t sw, tw;
    memcpy(&sw, env + 4, 2);
    memcpy(&tw, env + 8, 2);
    int used = 0;
    for (int i = 0; i < 8; i++)
        used += ((tw >> (2 * i)) & 3) != 3;
    char b[80];
    snprintf(b, sizeof b, "fpu top=%d tag=%04X used=%d", (sw >> 11) & 7, tw, used);
    return b;
}

static std::string empire_cmd(const std::vector<std::string>& a)
{
    static uintptr_t spd_ptr = H->sym("Simulator::SpacePlayerData::ptr"),
                     nouns = H->sym("Simulator::cGameNounManager::Get"),
                     planet_rec = H->sym("Simulator::cStarManager::GetPlanetRecord"),
                     add_star = H->sym("Simulator::cEmpire::AddStarOwnership"),
                     add_planet = H->sym("SporeCoop::cEmpire_AddPlanet"),
                     set_tech = H->sym("SporeCoop::cPlanetRecord_SetTechLevel"),
                     fill = H->sym("SporeCoop::cPlanetRecord_FillPlanetDataForTechLevel"),
                     empire_of = H->sym("Simulator::cStarManager::GetEmpireForStar"),
                     contacted = H->sym("SporeCoop::cEmpire_SetContactedByPlayer"),
                     rel_get = H->sym("Simulator::cRelationshipManager::Get"),
                     rel_apply = H->sym("Simulator::cRelationshipManager::ApplyRelationship");
    void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    if (!emp || !sm || !spd_ptr || !*(void**)spd_ptr)
        return "not in space";
    uint32_t pol = F<uint32_t>(emp, 0x84);
    char b[200];
    auto set_spice = [&](void* rec, float spice) { // every city of the player's cCivData on the planet
        int n = 0;
        auto civs = F<void**>(rec, 0x15C), civs_end = F<void**>(rec, 0x160);
        for (auto c = civs; c && c < civs_end; c++)
            if (*c && F<uint32_t>(*c, 0x14) == pol)
                for (auto city = F<void**>(*c, 0x3C); city && city < F<void**>(*c, 0x40); city++)
                    if (*city) {
                        F<float>(*city, 0x1C) = spice; // cCityData mSpiceProduction (stored spice)
                        n++;
                    }
        return n;
    };
    if (a.size() > 2 && a[1] == "colony") {
        if (!planet_rec || !add_star || !add_planet || !set_tech || !fill || !a_GetStarRecord)
            return "symbols missing";
        uint32_t id = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
        void* rec = thiscall<void*>(planet_rec, sm, id);
        void* star = thiscall<void*>(a_GetStarRecord, sm, id & 0xFFFFFFu);
        if (!rec || !star)
            return "no such planet";
        void* active = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        if (active && F<void*>(active, 0x13C) == rec)
            return "not on the planet the ship is at"; // SetTechLevel would change the live planet too
        if (F<int>(rec, 0x194) == 5)
            return "already a colony";
        if (F<uint32_t>(star, 0x54) != pol) { // the record-level star claim of 0xFE9AF3
            thiscall<void>(add_star, emp, star);
            F<uint32_t>(star, 0x54) = pol; // SetEmpireID
            F<int>(star, 0x4C) = 5;        // SetTechLevel(5)
            F<uint32_t>(star, 0x5C) |= 0x100;
        }
        cdecl_call<void>(set_tech, rec, 5);
        cdecl_call<void>(fill, rec, 5); // the player's cCivData + a cCityData (pol = star empire id)
        thiscall<void>(add_planet, emp, rec);
        int n = set_spice(rec, a.size() > 3 ? (float)atof(a[3].c_str()) : 0.f);
        snprintf(b, sizeof b, "colony %08X: tech %d, cities %d", id, F<int>(rec, 0x194), n);
        return b;
    }
    if (a.size() > 2 && a[1] == "contact") {
        if (!empire_of || !contacted || !rel_get || !rel_apply || !a_GetStarRecord)
            return "symbols missing";
        void* star = thiscall<void*>(a_GetStarRecord, sm, (uint32_t)strtoul(a[2].c_str(), nullptr, 16));
        if (!star)
            return "no such star";
        uint32_t e = F<uint32_t>(star, 0x54);
        if (e == 0xFFFFFFFFu || e == pol) // GetEmpireForStar would CREATE an empire for a free star
            return e == pol ? "an own star" : "no empire at that star";
        void* other = thiscall<void*>(empire_of, sm, star);
        if (!other)
            return "no empire";
        thiscall<void>(contacted, other);
        // the relationship event of the game's own first contact (message 0x3AC86B5 handler 0xFE3233)
        // BUG-0126: it returns a float in ST0; a `void` call never pops it and leaks one x87 register
        // per call (8 calls: every fld in the process gives NaN). `coop.space fpufix 0`: the old call.
        if (g_fpu_fix)
            (void)thiscall<float>(rel_apply, cdecl_call<void*>(rel_get), F<uint32_t>(other, 0x84), pol, 0x05B6CF09u,
                                  1.0f);
        else
            thiscall<void>(rel_apply, cdecl_call<void*>(rel_get), F<uint32_t>(other, 0x84), pol, 0x05B6CF09u, 1.0f);
        snprintf(b, sizeof b, "contact with %08X", F<uint32_t>(other, 0x84));
        return b;
    }
    // coop.space empire near [n]: the n nearest stars of NPC empires and the n nearest free stars
    // (no empire, not the Grox) around the active star, for tests of the jump (docs/re/space.md 7.3):
    // "npc|free <StarID> pol=<empire> d=<galaxy units> contact=<0|1> flags=<hex> visited=<star +0x5C & 0x30> planets=<+0xAC>"
    if (a.size() > 1 && a[1] == "near") {
        static uintptr_t active_rec = H->sym("Simulator::GetActiveStarRecord");
        void* here = active_rec ? cdecl_call<void*>(active_rec) : nullptr;
        if (!here)
            return "no active star";
        size_t n = a.size() > 2 ? (size_t)atoi(a[2].c_str()) : 3;
        const float* h = &F<float>(here, 0x3C);
        void* nm = nouns ? cdecl_call<void*>(nouns) : nullptr;
        void* player = nm ? F<void*>(nm, 0x74) : nullptr;
        auto contact = [&](uint32_t e) { // the cPlayer contact flags (bit 1 contacted, bit 2 aware)
            if (player)
                for (auto p = F<uint32_t*>(player, 0x11D8); p && p < F<uint32_t*>(player, 0x11DC); p += 2)
                    if (p[0] == e)
                        return p[1];
            return 0u;
        };
        std::vector<std::pair<float, void*>> npc, free_;
        uint8_t* sb = F<uint8_t*>(sm, 0xC8);
        uint8_t* se = F<uint8_t*>(sm, 0xCC);
        for (uint8_t* sec = sb; sb && sec + 20 <= se; sec += 20)
            for (void** it = F<void**>(sec, 0); it && it < F<void**>(sec, 4); ++it) {
                void* r = *it;
                if (!r || r == here || IsBadReadPtr(r, 0xB0))
                    continue;
                const float* q = &F<float>(r, 0x3C);
                float d = sqrtf((q[0] - h[0]) * (q[0] - h[0]) + (q[1] - h[1]) * (q[1] - h[1]) +
                                (q[2] - h[2]) * (q[2] - h[2]));
                uint32_t e = F<uint32_t>(r, 0x54), fl = F<uint32_t>(r, 0x5C);
                if (e == 0xFFFFFFFFu && !(fl & 0x8))
                    free_.push_back({d, r});
                else if (e != pol && F<int>(r, 0x4C) == 5 && !(fl & 0x8))
                    npc.push_back({d, r});
            }
        uint32_t he = F<uint32_t>(here, 0x54);
        snprintf(b, sizeof b, "here %08X pol=%08X contact=%d flags=%X visited=%d planets=%d\n", F<uint32_t>(here, 0x70),
                 he, (contact(he) & 2) ? 1 : 0, contact(he), (F<uint32_t>(here, 0x5C) & 0x30) ? 1 : 0,
                 (int)F<uint8_t>(here, 0xAC));
        std::string out = b;
        for (auto* v : {&npc, &free_}) {
            std::sort(v->begin(), v->end());
            for (size_t i = 0; i < v->size() && i < n; i++) {
                void* r = (*v)[i].second;
                uint32_t e = F<uint32_t>(r, 0x54);
                snprintf(b, sizeof b, "%s %08X pol=%08X d=%.1f contact=%d flags=%X visited=%d planets=%d\n",
                         v == &npc ? "npc" : "free", F<uint32_t>(r, 0x70), e, (*v)[i].first,
                         (contact(e) & 2) ? 1 : 0, contact(e),
                         (F<uint32_t>(r, 0x5C) & 0x30) ? 1 : 0, (int)F<uint8_t>(r, 0xAC));
                out += b;
            }
        }
        return out;
    }
    // the report
    std::string s;
    void* inv = inventory();
    uint32_t drive[3] = {0x2569FAE8u, 0, 0}; // interstellardrive
    bool has_drive = inv && vcall<bool>(inv, 0x74 / 4, drive);
    void* spd = *(void**)spd_ptr;
    auto col = F<void**>(spd, 0x20), col_end = F<void**>(spd, 0x24);
    int ncol = col && col_end > col ? (int)(col_end - col) : 0;
    std::string lines;
    for (int i = 0; i < ncol && i < 64; i++) {
        void* rec = col[i] ? F<void*>(col[i], 0x13C) : nullptr;
        if (!rec)
            continue;
        float spice = 0;
        auto civs = F<void**>(rec, 0x15C), civs_end = F<void**>(rec, 0x160);
        for (auto c = civs; c && c < civs_end; c++)
            if (*c && F<uint32_t>(*c, 0x14) == pol)
                for (auto city = F<void**>(*c, 0x3C); city && city < F<void**>(*c, 0x40); city++)
                    if (*city)
                        spice += F<float>(*city, 0x1C);
        snprintf(b, sizeof b, "colony %08X spice=%.0f\n", F<uint32_t>(rec, 0x184), spice);
        lines += b;
    }
    // cPlayer (game nouns +0x74) +0x11D8: sorted {pol, flags} pairs, bit 1 = contacted (0xC7A890)
    int ncon = 0;
    void* nm = nouns ? cdecl_call<void*>(nouns) : nullptr;
    void* player = nm ? F<void*>(nm, 0x74) : nullptr;
    if (player)
        for (auto p = F<uint32_t*>(player, 0x11D8); p && p < F<uint32_t*>(player, 0x11DC); p += 2)
            if (p[0] != pol && (p[1] & 2)) {
                snprintf(b, sizeof b, "contact %08X\n", p[0]);
                lines += b;
                ncon++;
            }
    snprintf(b, sizeof b, "empire %08X money=%d drive=%d colonies=%d contacts=%d\n", pol, F<int>(emp, 0xD0),
             (int)has_drive, ncol, ncon);
    return b + lines;
}

// tests: coop.space down | hp | jump [id] | give <n> | spice add <n> | terra <a> <w> <t> | money
std::string debug(const std::vector<std::string>& a)
{
    if (a.empty())
        return status();
    std::string ext;
    if (spaceext::debug(a, ext)) // coop.space features | rows | press <n> | <feature> ...
        return ext;
    // BUG-1905: editor transitions leave old objects visible before the Space mode is torn down.
    // Keep mod-only commands (notably away, downstate and the test switches) usable across that gap.
    const bool playing = in_space();
    if (!playing && (a[0] == "star" || a[0] == "planet" || a[0] == "planets" || a[0] == "profile" ||
                     a[0] == "landcheck" || a[0] == "empire" || a[0] == "terra" ||
                     (a[0] == "spice" && a.size() > 1 && a[1] == "make")))
        return "not in Space";
    void* u = playing ? my_ufo() : nullptr;
    char b[320];
    if (a[0] == "hit" && a.size() > 1 && u) { // the game's damage path on the own ship
        float hp0 = F<float>(u, kHp);
        static const float zero[3] = {0, 0, 0}; // the hit direction must not be null
        vcall<int>((uint8_t*)u + kCombat, 0x18 / 4, (float)atof(a[1].c_str()), 0xFFFFFFFFu, 0, zero,
                   (void*)nullptr);
        snprintf(b, sizeof b, "hp %.1f -> %.1f max %.1f down=%d invincible=%d state=%d", hp0, F<float>(u, kHp),
                 F<float>(u, kMaxHp), (int)g_down, (int)F<uint8_t>(u, kInvincible), F<int>(u, kState));
        return b;
    }
    if (a[0] == "hp" && u) {
        // cine=1: the death caption ("...you return to your homeworld") waits for the player's OK;
        // movie=1: any cinematic runs (also the respawn caption "We've built you a new ship...")
        snprintf(b, sizeof b, "hp %.1f max %.1f down=%d left=%.1f repair=%.1f state=%d cine=%d movie=%d",
                 F<float>(u, kHp), F<float>(u, kMaxHp), (int)g_down, g_down ? g_down_until - H->time_seconds() : 0.0,
                 g_repair_t, F<int>(u, kState), F<uint32_t>(u, kCinematic) ? 1 : 0, (int)cinematic_playing());
        return b;
    }
    if (a[0] == "jump") {
        std::string e = jump(a.size() > 1 ? (uint8_t)atoi(a[1].c_str()) : 0xFF);
        return e.empty() ? "jumping" : e;
    }
    if (a[0] == "star") { // the own star id; active: the planet the ship is at / flies to (PlanetID)
        uint32_t pl = C.my_place ? C.my_place() : 0;
        void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        void* rec = p && !IsBadReadPtr(p, 0x140) ? F<void*>(p, 0x13C) : nullptr;
        snprintf(b, sizeof b, "place %08X star %u active %08X", pl, star_of(pl),
                 rec && !IsBadReadPtr(rec, 0x188) ? F<uint32_t>(rec, 0x184) : 0u);
        return b;
    }
    if (a[0] == "planets") { // tests: the loaded planets of the system (cStarManager +0x50, on screen or not)
        if (a.size() > 1) {  // BUG-1615: `coop.space planets detail` or `coop.space planets <StarID>`: id, kind, spice, name
            uint32_t sid = a[1] == "detail" ? star_of(C.my_place ? C.my_place() : 0)
                                            : (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
            void* star = sid ? star_record(sid) : nullptr;
            if (!star || IsBadReadPtr(star, 0xB0))
                return "no such star";
            void** rb = F<void**>(star, 0x84);
            void** re = F<void**>(star, 0x88);
            std::string out;
            for (void** q = rb; q && q < re && q - rb < 16; q++) {
                void* r = *q;
                if (!r || IsBadReadPtr(r, 0x1A4))
                    continue;
                std::string pname = "-";
                const wchar_t* nb = F<const wchar_t*>(r, 0x18);
                const wchar_t* ne = F<const wchar_t*>(r, 0x1C);
                if (nb && ne > nb && ne - nb <= 64 && !IsBadReadPtr(nb, (size_t)(ne - nb) * 2)) {
                    int n = WideCharToMultiByte(CP_UTF8, 0, nb, (int)(ne - nb), nullptr, 0, nullptr, nullptr);
                    if (n > 0 && n < 256) {
                        pname.resize((size_t)n);
                        WideCharToMultiByte(CP_UTF8, 0, nb, (int)(ne - nb), &pname[0], n, nullptr, nullptr);
                    }
                }
                char one[320];
                snprintf(one, sizeof one, "%08X:k%d:sp%08X:%s ", F<uint32_t>(r, 0x184), F<int>(r, 0x28),
                         F<uint32_t>(r, 0x198), pname.c_str());
                out += one;
            }
            return out.empty() ? "none" : out;
        }
        std::string out;
        for (auto& e : nav_entries())
            if (e.key.size() == 9 && (e.key[0] == 'P' || e.key[0] == 'C'))
                out += e.key + " ";
        return out.empty() ? "none" : out;
    }
    if (a[0] == "profile" && a.size() > 1) { // tests (BUG-0185): load and cache a star's species profile now
        static uintptr_t prof = H->sym("cStarRecord_GetSpeciesProfile");
        void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
        void* star = sm && a_GetStarRecord ? thiscall<void*>(a_GetStarRecord, sm, (uint32_t)strtoul(a[1].c_str(), nullptr, 16))
                                           : nullptr;
        if (!star || !prof)
            return "no such star";
        void* before = F<void*>(star, 0x80);
        void* r = thiscall<void*>(prof, star);
        snprintf(b, sizeof b, "profile of %08X: %p (cached before: %p)", F<uint32_t>(star, 0x70), r, before);
        return b;
    }
    if (a[0] == "landcheck") { // BUG-0182: the conditions of the wheel's landing (system update 0x1009C90)
        static uintptr_t can_land = H->sym("SporeCoop::cSimulatorPlayerUFO_CanLandOnActivePlanet"),
                         ready = H->sym("SporeCoop::Space_ZoomLandReady"),
                         comm_get = H->sym("Simulator::cCommManager::Get"),
                         comm_active = H->sym("Simulator::cCommManager::IsCommScreenActive"),
                         time_get = H->sym("Simulator::cGameTimeManager::Get");
        if (!u)
            return "no ship";
        void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        void* tm = time_get ? cdecl_call<void*>(time_get) : nullptr;
        void* cm = comm_get ? cdecl_call<void*>(comm_get) : nullptr;
        static uintptr_t gmm_get = H->sym("App::IGameModeManager::Get"),
                         sg_get = H->sym("Simulator::cSimulatorSpaceGame::Get"),
                         gfx_get = H->sym("Simulator::cSpaceGfx::Get"), min_zoom = H->sym("SporeCoop::SpaceCam_MinZoom");
        // the system update's own gates: cSimulatorSpaceGame +0x50 (bits 2, 4 stop it), a cSpaceGfx +0x8C
        // job still running (it returns early), the space camera's zoom-in flag +0xD5 and its zoom
        void* sg = sg_get ? cdecl_call<void*>(sg_get) : nullptr;
        void* gfx = gfx_get ? cdecl_call<void*>(gfx_get) : nullptr;
        void* job = gfx ? F<void*>(gfx, 0x8C) : nullptr;
        int busy = job ? (int)vcall<bool>(job, 0x10 / 4) : -1;
        void* cam = nullptr;
        if (void* gmm = gmm_get ? cdecl_call<void*>(gmm_get) : nullptr)
            if (void* m = vcall<void*>(gmm, 0x50 / 4))
                if (void* v = vcall<void*>(m, 0x38 / 4))
                    cam = vcall<void*>(v, 0xC / 4, 0x303154CCu);
        char extra[160];
        snprintf(extra, sizeof extra, " sg50 %X gfxjob %d cam %d/%d zoom %.1f min %.1f", sg ? F<uint32_t>(sg, 0x50) : 0u, busy,
                 cam ? (int)F<uint8_t>(cam, 0xD5) : -1, cam ? (int)F<uint8_t>(cam, 0xD6) : -1,
                 cam ? vcall<float>(cam, 0x5C / 4) : -1.f, min_zoom ? *(float*)min_zoom : -1.f);
        snprintf(b, sizeof b,
                 "ctx %d planet %p arrived %d hp %.1f can_land %d ready %d comm %d paused %d cinematic %d%s",
                 a_Context ? cdecl_call<int>(a_Context) : -9, p, (int)F<uint8_t>(u, 0x74C), F<float>(u, kHp),
                 can_land ? (int)thiscall<bool>(can_land, u) : -1, ready ? (int)cdecl_call<bool>(ready) : -1,
                 cm && comm_active ? (int)thiscall<bool>(comm_active, cm) : -1, tm ? (int)(F<uint8_t>(tm, 0x48) & 1) : -1,
                 (int)cinematic_playing(), extra);
        return b;
    }
    if (a[0] == "land") { // tests: land on the active planet (the landing of Respawn)
        // BUG-1881: Space_GetCurrentContext AVs outside Space; also require ship arrival (+0x74C) and
        // CanLandOnActivePlanet so neither coop.space land nor Armada Land crashes in GetHeight on gas giants.
        if (!in_space())
            return "not in Space";
        uintptr_t f = H->sym("SporeCoop::cAppModeSpace_LandOnActivePlanet");
        void* mode = a_ModeSpace ? *(void**)a_ModeSpace : nullptr;
        if (!f || !mode || !a_Context || cdecl_call<int>(a_Context) != 1)
            return "not in a system";
        if (!a_ActivePlanet || !cdecl_call<void*>(a_ActivePlanet) || !skg::readable(u, kCinematic + 4) ||
            F<uint32_t>(u, kCinematic) || cinematic_playing() || F<int>(u, kState) == 2)
            return "no active planet / the ship is not flying";
        static uintptr_t can_land = H->sym("SporeCoop::cSimulatorPlayerUFO_CanLandOnActivePlanet");
        if (!F<uint8_t>(u, kAtDest) || !can_land || !thiscall<bool>(can_land, u))
            return "cannot land here now (the ship is still flying there, or the planet cannot be landed on)";
        thiscall<void>(f, mode);
        return "landing";
    }
    if (a[0] == "takeoff") { // tests: planet -> system view (the jump's first step, as a zoom out does)
        if (!in_space()) // BUG-1881: Space_GetCurrentContext AVs outside Space
            return "not in Space";
        void* mode = a_ModeSpace ? *(void**)a_ModeSpace : nullptr;
        if (!mode || !a_LeavePlanet || !a_Context || cdecl_call<int>(a_Context) != 0)
            return "not on a planet";
        if ((u && F<uint32_t>(u, kCinematic)) || cinematic_playing())
            return "a cinematic is playing";
        void* planet = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        if (planet && a_PlanetCleanup && a_PlanetCleanupMgr && *(void**)a_PlanetCleanupMgr)
            thiscall<void>(a_PlanetCleanup, *(void**)a_PlanetCleanupMgr, planet);
        thiscall<void>(a_LeavePlanet, mode, 0);
        return "left the planet";
    }
    if (a[0] == "helperfix" && a.size() > 1) { // BUG-0131: 0 = a disabled or frozen partner rescues too
        g_helper_fix = a[1] != "0";
        return std::string("helperfix ") + (g_helper_fix ? "1" : "0");
    }
    if (a[0] == "repairfix" && a.size() > 1) { // BUG-0147: 0 = a new disable starts with the old step
        g_repair_fix = a[1] != "0";
        return std::string("repairfix ") + (g_repair_fix ? "1" : "0");
    }
    if (a[0] == "heal" && u) { // tests (BUG-0991): the bots' repair before the finale: the ship's hp to its max
        if (F<int>(u, kState) != 2 && F<float>(u, kMaxHp) > 0)
            F<float>(u, kHp) = F<float>(u, kMaxHp);
        snprintf(b, sizeof b, "hp %.1f max %.1f state=%d", F<float>(u, kHp), F<float>(u, kMaxHp), F<int>(u, kState));
        return b;
    }
    if (a[0] == "energy" && u) { // tests (BUG-0063): the ship's energy (+0x7F4, max +0x7F8); "energy <v>" sets it
        if (a.size() > 1)
            F<float>(u, 0x7F4) = (float)atof(a[1].c_str());
        snprintf(b, sizeof b, "energy %.2f max %.2f hp %.1f max %.1f", F<float>(u, 0x7F4), F<float>(u, 0x7F8),
                 F<float>(u, kHp), F<float>(u, kMaxHp));
        return b;
    }
    if (a[0] == "disable" && a.size() > 1) { // tests (BUG-0063): the disabled flag alone, no rescue messages
        g_down = a[1] != "0";
        if (g_down) {
            g_down_until = H->time_seconds() + kDownTime;
            note_down_ship(in_space() ? u : nullptr);
        } else
            clear_down_invincible();
        return std::string("down=") + (g_down ? "1" : "0");
    }
    if (a[0] == "away" && a.size() > 1) { // tests (BUG-0226/0228/0229): act as outside Space, the world stays
        spaceext::set_away(a[1] != "0");
        return std::string("away=") + (spaceext::away() ? "1" : "0");
    }
    if (a[0] == "gift" && a.size() > 2 && (a[1] == "hold" || a[1] == "noroom")) { // tests (BUG-0226), receiver side
        bool on = a[2] != "0";
        (a[1] == "hold" ? g_gift_hold : g_gift_noroom) = on;
        if (a[1] == "hold" && !on) {
            auto held = std::move(g_gifts_held);
            g_gifts_held.clear();
            for (auto& h : held)
                on_gift(K_GIFT, h.origin, h.key, h.n);
        }
        snprintf(b, sizeof b, "gift hold=%d noroom=%d held=%u", (int)g_gift_hold, (int)g_gift_noroom,
                 (unsigned)g_gifts_held.size());
        return b;
    }
    if (a[0] == "gift") {
        snprintf(b, sizeof b, "gifts out=%u owed=%u back_paid=%u back_owed=%u back_dropped=%u stray=%u held=%u pruned=%u"
                 " wait=%u waited=%u wait_dropped=%u",
                 (unsigned)g_gifts_out.size(), (unsigned)g_gifts_owed.size(), g_gift_back_paid, g_gift_back_owed,
                 g_gift_back_dropped, g_gift_back_stray, (unsigned)g_gifts_held.size(), g_gift_pruned,
                 (unsigned)g_gifts_wait.size(), g_gift_waited, g_gift_wait_dropped);
        return b;
    }
    if (a[0] == "downstate") { // tests (BUG-0228/0229)
        snprintf(b, sizeof b, "down=%d left=%.1f owed=%d epoch=%u ship_epoch=%u world_ends=%u owed_cleared=%u owed_dropped=%u away=%d"
                 " ship=%p serial=%u down_ship=%p down_serial=%u inv=%d other_ship=%u other_cleared=%u",
                 (int)g_down, g_down ? g_down_until - H->time_seconds() : 0.0, (int)g_invincible_owed,
                 spaceext::world_epoch(), g_down_ship.epoch, g_down_world_ends, g_down_owed_cleared,
                 g_down_owed_dropped, (int)spaceext::away(), u, u && game::object_alive(u) ? game::object_serial(u) : 0u,
                 g_down_ship.u, g_down_ship.serial, u ? (int)F<uint8_t>(u, kInvincible) : -1, g_down_other_ship,
                 g_down_other_cleared);
        return b;
    }
    if (a[0] == "seedfix" && a.size() > 1) { // BUG-0123: 0 = one generation state for all threads (tests)
        g_seed_fix = a[1] != "0";
        return std::string("seedfix ") + (g_seed_fix ? "1" : "0");
    }
    if (a[0] == "namesheld" && a.size() > 1) { // tests (BUG-0123): another thread inside the name hook
        names_held(atoi(a[1].c_str()));
        snprintf(b, sizeof b, "names held %d ms on another thread; off-main: generations %u names %u", atoi(a[1].c_str()),
                 g_gen_off_main, g_names_off_main);
        return b;
    }
    if (a[0] == "jumpfix" && a.size() > 1) { // BUG-0072: 0 = jump(0xFF) takes a partner in my system (tests)
        g_jump_fix = a[1] != "0";
        return std::string("jumpfix ") + (g_jump_fix ? "1" : "0");
    }
    if (a[0] == "fpufix" && a.size() > 1) { // BUG-0126: 0 = empire contact leaks one x87 register (tests)
        g_fpu_fix = a[1] != "0";
        return std::string("fpufix ") + (g_fpu_fix ? "1" : "0");
    }
    if (a[0] == "fpu") // tests (BUG-0126): the x87 register stack between frames
        return fpu_state();
    if (a[0] == "starfix" && a.size() > 1) { // BUG-0092: 0 = the old unchecked index (tests)
        g_star_fix = a[1] != "0";
        return std::string("starfix ") + (g_star_fix ? "1" : "0");
    }
    if (a[0] == "starrec" && a.size() > 1) { // tests (BUG-0092): look a star id up; the sector's size
        uint32_t id = (uint32_t)strtoul(a[1].c_str(), nullptr, 0);
        void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
        uint8_t* sb = sm && !IsBadReadPtr((uint8_t*)sm + 0xC8, 8) ? F<uint8_t*>(sm, 0xC8) : nullptr;
        uint8_t* se = sb ? F<uint8_t*>(sm, 0xCC) : nullptr;
        uint32_t sec = id >> 12;
        long n = -1;
        if (sb && se > sb && sec < (uint32_t)((se - sb) / 20) && !IsBadReadPtr(sb + sec * 20, 8))
            n = (long)(F<void**>(sb + sec * 20, 4) - F<void**>(sb + sec * 20, 0));
        uint32_t o0 = g_star_oob_read;
        void* r = star_record(id);
        snprintf(b, sizeof b, "star %08X rec=%s sector_size=%ld read_outside=%u oob=%u", id, r ? "yes" : "none", n,
                 g_star_oob_read - o0, g_star_oob);
        return b;
    }
    if (a[0] == "jumpto" && a.size() > 1) { // "force": even during a cinematic (tests: the old jump)
        bool force = false;
        g_jump_old = false;
        for (size_t i = 2; i < a.size(); i++)
            force |= a[i] == "force", g_jump_old |= a[i] == "old";
        if (g_down && g_down_jump_fix && !force) { // BUG-1490: the contract row's "Jump there" comes here
            g_jump_old = false;
            g_down_jumps_refused++;
            return "the ship is disabled";
        }
        std::string e = travel_to((uint32_t)strtoul(a[1].c_str(), nullptr, 0), force);
        g_jump_old = false;
        return e.empty() ? "jumping" : e;
    }
    if (a[0] == "shipaway" && u && a.size() > 3) { // tests (F2, BUG-0764): the own ship moved by dx dy dz (off a partner's view)
        const float* p = (const float*)((uint8_t*)u + kPos);
        float q[3] = {p[0] + (float)atof(a[1].c_str()), p[1] + (float)atof(a[2].c_str()), p[2] + (float)atof(a[3].c_str())};
        memcpy((uint8_t*)u + kPos, q, 12);
        memcpy((uint8_t*)u + 0x718, q, 12); // next position
        memcpy((uint8_t*)u + 0x750, q, 12); // destination
        snprintf(b, sizeof b, "moved to (%.0f %.0f %.0f)", q[0], q[1], q[2]);
        return b;
    }
    if (a[0] == "goto" && u) { // put the own ship next to a partner (tests of the repair)
        for (auto& p : C.partners ? C.partners() : std::vector<Partner>{})
            if (C.my_place && p.place == C.my_place()) {
                float q[3] = {p.pos.x + 20.f, p.pos.y, p.pos.z};
                memcpy((uint8_t*)u + kPos, q, 12);
                memcpy((uint8_t*)u + 0x718, q, 12); // next position
                memcpy((uint8_t*)u + 0x750, q, 12); // destination
                snprintf(b, sizeof b, "moved next to %s (%.0f %.0f %.0f)", p.name.c_str(), q[0], q[1], q[2]);
                return b;
            }
        return "no partner here";
    }
    if (a[0] == "over" && u && a.size() > 3) { // tests (BUG-0490): on a planet, put the own ship over the point x y z at its height
        float t[3] = {(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        const float* p = (const float*)((uint8_t*)u + kPos);
        float r = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        float rt = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        if (!((C.my_place ? C.my_place() : 0) & 0x40000000u) || !(rt > 1.f) || !(r > 1.f))
            return "not on a planet";
        float q[3] = {t[0] * r / rt, t[1] * r / rt, t[2] * r / rt};
        memcpy((uint8_t*)u + kPos, q, 12);
        memcpy((uint8_t*)u + 0x718, q, 12); // next position
        memcpy((uint8_t*)u + 0x750, q, 12); // destination
        snprintf(b, sizeof b, "moved over (%.0f %.0f %.0f)", q[0], q[1], q[2]);
        return b;
    }
    if (a[0] == "repairdist" && a.size() > 1) { // tests: the repair range (0: a disabled ship is never repaired)
        g_repair_dist = (float)atof(a[1].c_str());
        snprintf(b, sizeof b, "repair range %.0f m", g_repair_dist);
        return b;
    }
    if (a[0] == "dist" && u) {
        std::string s;
        for (auto& p : partners_here(false)) {
            // (3D; then the distance a repair measures: on a planet without the altitude; and on a
            // planet the partner's height over ours: its zoom, ~15 m per wheel notch)
            net::Vec3 me = ufo_pos(u);
            int n = snprintf(b, sizeof b, "%s %.1f m; repair %.1f m; ", p.name.c_str(), net::dist(p.pos, me),
                             repair_distance(p.pos, me));
            if ((C.my_place ? C.my_place() : 0) & 0x40000000u)
                snprintf(b + n, sizeof b - n, "alt %+.0f m; ",
                         std::sqrt(p.pos.x * p.pos.x + p.pos.y * p.pos.y + p.pos.z * p.pos.z) -
                             std::sqrt(me.x * me.x + me.y * me.y + me.z * me.z));
            s += b;
        }
        return s.empty() ? "no partner here" : s;
    }
    if (a[0] == "give" && a.size() > 1)
        return "given " + std::to_string(give_spice(atoi(a[1].c_str())));
    if (a[0] == "spice") {
        Key k;
        int c = 0;
        int i = find_spice(inventory(), k, c);
        if (a.size() > 2 && a[1] == "add") {
            if (i < 0)
                return "no spice to copy the key from";
            return add_spice(k, atoi(a[2].c_str())) ? "added" : "not added";
        }
        if (a.size() > 2 && a[1] == "make") { // tests: spice of the local planet (record+0x198)
            uintptr_t home = H->sym("SporeCoop::GetPlayerHomePlanetRecord");
            void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
            void* recs[2] = {p ? F<void*>(p, 0x13C) : nullptr, home ? cdecl_call<void*>(home) : nullptr};
            for (void* rec : recs)
                if (rec && F<uint32_t>(rec, 0x198)) {
                    memcpy(k.v, (uint8_t*)rec + 0x198, 12);
                    return add_spice(k, atoi(a[2].c_str())) ? "made" : "not added (no cargo slot?)";
                }
            return "no planet spice key";
        }
        snprintf(b, sizeof b, "spice slot %d count %d key %08X %08X %08X", i, c, k.v[0], k.v[1], k.v[2]);
        return b;
    }
    if (a[0] == "tutorial") { // tests (BUG-0181, docs/re/space.md#space-tutorial-lock): the tutorial lock of galaxy travel
        uintptr_t get = H->sym("Simulator::cMissionManager::Get"), by_id = H->sym("Simulator::cMissionManager::GetMissionByID"),
                  set_state = H->sym("Simulator::cMission::SetState");
        uint8_t* mm = get ? cdecl_call<uint8_t*>(get) : nullptr;
        if (!mm || !skg::readable(mm, 0x20))
            return "no mission manager";
        // GetMissionByID: stack purge 4, ecx unused (thiscall-safe); the Story201 mission 0x7BDBB97D
        void* m201 = by_id ? skg::thiscall<void*>(by_id, mm, 0x7BDBB97Du) : nullptr;
        if (a.size() > 1 && a[1] == "done" && m201 && set_state)
            skg::thiscall<void>(set_state, m201, 5); // completed: the mission's own OnCompleted ends the lock
        if (a.size() >= 5 && a[1] == "set") { // tests (BUG-1559): set tutorial flags <first_comm> <flight_school> <m201>
            mm[0x16] = atoi(a[2].c_str()) ? 1 : 0;
            uint32_t fs = atoi(a[3].c_str()) ? 1u : 0u;
            uint32_t m2 = atoi(a[4].c_str()) ? 1u : 0u;
            if (a_SetFlightSchool)
                thiscall<void>(a_SetFlightSchool, mm, fs);
            else
                mm[0x17] = (uint8_t)fs;
            if (a_SetMission201)
                thiscall<void>(a_SetMission201, mm, m2);
            else
                mm[0x18] = (uint8_t)m2;
            if (!mm[0x16] && !fs && !m2) {
                g_tut_host_valid = false;
                g_tut_host_mask = 0;
                g_tut_last_mask = 0;
            }
        }
        snprintf(b, sizeof b, "tutorial first_comm=%d flight_school=%d m201=%d mission201=%p state=%d", mm[0x16], mm[0x17],
                 mm[0x18], m201, m201 && skg::readable((uint8_t*)m201 + 0x84, 4) ? *(int*)((uint8_t*)m201 + 0x84) : -1);
        return b;
    }
    if (a[0] == "colonize_mission") { // tests (BUG-1539, docs/re/space.md#space-colonize-tutorial)
        uintptr_t get = H->sym("Simulator::cMissionManager::Get"),
                  create = H->sym("SporeCoop::cMissionManager_CreateMission"),
                  set_target = H->sym("SporeCoop::cMission_SetTargetPlanet"),
                  accept = H->sym("SporeCoop::cMission_Accept"),
                  home_fn = H->sym("SporeCoop::GetPlayerHomePlanetRecord"),
                  req_pl = H->sym("Simulator::cStarManager::RequirePlanetsForStar"),
                  get_pl = H->sym("Simulator::cStarRecord::GetPlanetRecords");
        void* mm = get ? cdecl_call<void*>(get) : nullptr;
        void* emp = a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr;
        if (a.size() >= 3 && a[1] == "create" && mm && emp && create && set_target && accept && home_fn) {
            uint32_t pid = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
            void* star = star_record(pid & 0xFFFFFFu);
            void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
            void* target_rec = nullptr;
            if (star && sm) {
                if (!F<uint8_t>(star, 0xAC) && req_pl)
                    thiscall<void>(req_pl, sm, star, 0);
                void* vec = get_pl ? thiscall<void*>(get_pl, star) : (uint8_t*)star + 0x84;
                if (skg::readable(vec, 8)) {
                    void** beg = F<void**>(vec, 0);
                    void** end = F<void**>(vec, 4);
                    uint32_t idx = pid >> 24;
                    if (beg && end > beg && idx < (uint32_t)(end - beg) && skg::readable(beg + idx, 4) &&
                        beg[idx] && skg::readable(beg[idx], 0x1A4) && F<uint32_t>(beg[idx], 0x184) == pid)
                        target_rec = beg[idx];
                }
            }
            void* home_rec = cdecl_call<void*>(home_fn);
            if (!target_rec || !home_rec)
                return "colonize_mission: target or home planet record not found";
            void* m = thiscall<void*>(create, mm, spacelogic::kColonizeTutorialId, home_rec, emp, 0);
            if (!m) {
                // On fixtures whose local neighborhood does not match 0x398ACA5E's automatic FindTargetPlanet filter,
                // construct cMissionColonize (noun 0x02BA2A0E, Cast 0x02BA2A01) the same way CreateMission does,
                // setting our explicit target planet BEFORE OnCreate (vt+0x78) so OnCreate skips FindTargetPlanet.
                uintptr_t gnm_get = H->sym("Simulator::cGameNounManager::Get"),
                          mk_noun = H->sym("Simulator::cGameNounManager::CreateInstance"),
                          set_id = H->sym("SporeCoop::cMission_SetID"),
                          set_own_pl = H->sym("SporeCoop::cMission_SetOwnerPlanet"),
                          set_own_emp = H->sym("SporeCoop::cMission_SetOwnerEmpire");
                void* gnm = gnm_get ? cdecl_call<void*>(gnm_get) : nullptr;
                void* obj = (gnm && mk_noun) ? thiscall<void*>(mk_noun, gnm, 0x02BA2A0Eu) : nullptr;
                if (obj && set_id && set_own_pl && set_own_emp) {
                    m = vcall<void*>(obj, 0x0C / 4, 0x02BA2A01u);
                    if (m) {
                        thiscall<void>(set_id, m, spacelogic::kColonizeTutorialId);
                        thiscall<void>(set_own_pl, m, home_rec);
                        thiscall<void>(set_own_emp, m, emp);
                        thiscall<void>(set_target, m, target_rec);
                        (void)vcall<uint8_t>(m, 0x78 / 4); // cMissionColonize::OnCreate
                    }
                }
            }
            if (!m)
                return "colonize_mission: CreateMission returned null";
            thiscall<void>(set_target, m, target_rec);
            thiscall<void>(accept, m);
        }
        std::string out;
        int n = 0;
        for (void* m : spaceext::game_missions()) {
            if (!m || !skg::readable(m, 0x1F8))
                continue;
            if (!vcall<void*>(m, 0x0C / 4, 0x02BA2A01u)) // Cast(cMissionColonize)
                continue;
            n++;
            snprintf(b, sizeof b, "mission id=%08X state=%d col_state=%u target=%08X partner_col=%d\n",
                     F<uint32_t>(m, 0x78), F<int>(m, 0x84), F<uint32_t>(m, 0x1F0), mission_target_pid(m),
                     (int)spaceext::allies_partner_colonized(mission_target_pid(m)));
            out += b;
        }
        snprintf(b, sizeof b, "colonize_mission: count=%d fix=%d partner_done=%u tut_epoch=%u\n", n,
                 (int)g_colonize_mission_fix, g_colonize_missions_partner, g_partner_colonize_tut_epoch);
        return out + b;
    }
    if (a[0] == "terra" && a.size() > 3) { // as if the own tool changed the planet
        void* tm = a_TerraMgr ? cdecl_call<void*>(a_TerraMgr) : nullptr;
        void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        if (!tm || !p)
            return "not on a planet";
        h_TerraA(tm, p, (float)atof(a[1].c_str()));
        h_TerraW(tm, p, (float)atof(a[2].c_str()));
        h_TerraT(tm, p, (float)atof(a[3].c_str()));
        void* rec = F<void*>(p, 0x13C);
        snprintf(b, sizeof b, "planet b0=%.3f b4=%.3f b8=%.3f", F<float>(rec, 0xB0), F<float>(rec, 0xB4),
                 F<float>(rec, 0xB8));
        return b;
    }
    if (a[0] == "missiontool" && a.size() > 1) { // tests (BUG-1415): K_MISSION with this tool as its reward (0xhash)
        void* inv = inventory();
        Key tk{};
        int n = inv ? vcall<int>(inv, 0x5C / 4) : 0;
        for (int i = 0; i < n && i < 256 && !tk.v[0]; i++) { // the key's type / group from a tool we have
            uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
            const uint32_t* k = it && F<int>(it, 0x14) == 2 ? vcall<const uint32_t*>(it, 0x18 / 4) : nullptr;
            if (k)
                memcpy(tk.v, k, 12);
        }
        if (!tk.v[0] || !connected())
            return "no tool to copy the key from, or not connected";
        tk.v[0] = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        wire::space_core::Mission msg;
        wire::Key3 k3;
        memcpy(k3.v, tk.v, sizeof k3.v);
        msg.tools.push_back(k3);
        net::Writer w;
        msg.write(w);
        send(K_MISSION, w);
        g_missions_sent++;
        snprintf(b, sizeof b, "mission sent: tool %08X %08X %08X", tk.v[0], tk.v[1], tk.v[2]);
        return b;
    }
    if (a[0] == "tools" || (a[0] == "tool" && a.size() > 2 && (a[1] == "add" || a[1] == "remove"))) {
        // tests: the tools in the inventory (instance hash = FNV-1 of the tool file name, e.g. scan,
        // abduct, interplanetarydrive, interstellardrive) and adding/removing one by name (setup: the
        // fixture's ship has no interstellar drive yet, docs/re/space.md 7.7; BUG-1570 removes starter tools)
        void* inv = inventory();
        if (!inv)
            return "no inventory";
        Key tk{};
        std::string s;
        int n = vcall<int>(inv, 0x5C / 4);
        for (int i = 0; i < n && i < 256; i++) {
            uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
            if (!it || F<int>(it, 0x14) != 2)
                continue;
            const uint32_t* k = vcall<const uint32_t*>(it, 0x18 / 4);
            if (!k)
                continue;
            memcpy(tk.v, k, 12);
            snprintf(b, sizeof b, "tool %08X %08X %08X\n", k[0], k[1], k[2]);
            s += b;
        }
        if (a[0] == "tools")
            return s.empty() ? "no tools" : s;
        const std::string& nm = a[2];
        uint32_t h = 0x811C9DC5u;
        if (nm.size() > 2 && nm[0] == '0' && nm[1] == 'x')
            h = (uint32_t)strtoul(nm.c_str(), nullptr, 16);
        else
            for (char c : nm)
                h = (h * 0x01000193u) ^ (uint8_t)tolower((unsigned char)c);
        if (a[1] == "remove") {
            int idx = -1;
            for (int i = 0; i < n && i < 256 && idx < 0; i++) {
                uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
                if (!it || F<int>(it, 0x14) != 2)
                    continue;
                const uint32_t* k = vcall<const uint32_t*>(it, 0x18 / 4);
                if (k && k[0] == h)
                    idx = i;
            }
            if (idx < 0)
                return "not there";
            void* out = nullptr;
            bool ok = vcall<bool>(inv, 0x7C / 4, idx, &out, -1); // TakeItem
            if (out)
                vcall<void>(out, 0x08 / 4); // Release
            snprintf(b, sizeof b, "removed %08X: %s", h, ok ? "ok" : "failed");
            return b;
        }
        if (!a_AddItemByKey) // tool keys are {instance, 0, 0} in this build
            return "no AddItemByKey";
        tk.v[0] = h;
        if (vcall<bool>(inv, 0x74 / 4, tk.v)) // HasTool
            return "already there";
        thiscall<void>(a_AddItemByKey, inv, tk.v);
        snprintf(b, sizeof b, "added %08X: %s", h, vcall<bool>(inv, 0x74 / 4, tk.v) ? "ok" : "not in the inventory");
        return b;
    }
    if (a[0] == "empire")
        return empire_cmd(a);
    if (a[0] == "stores") { // tests (BUG-0747): this game's NPC stores: planet, the wanted spices and their prices
        void* tr = a_Trading ? cdecl_call<void*>(a_Trading) : nullptr;
        if (!tr || IsBadReadPtr(tr, 0xA0))
            return "no trading";
        void** sb = F<void**>(tr, 0x48);
        void** se = F<void**>(tr, 0x4C);
        std::string o;
        for (void** q = sb; sb && q < se && q - sb < 16; q++) {
            void* st = *q;
            if (!st || IsBadReadPtr(st, 0xA0))
                continue;
            const uint32_t* wk = F<const uint32_t*>(st, 0x60);
            const float* wp = F<const float*>(st, 0x9C);
            if (!wk || !wp || IsBadReadPtr(wk, 36) || IsBadReadPtr(wp, 12))
                continue;
            snprintf(b, sizeof b, "store planet %08X wants %08X %.0f %08X %.0f %08X %.0f\n", F<uint32_t>(st, 0xC), wk[0],
                     wp[0], wk[3], wp[1], wk[6], wp[2]);
            o += b;
        }
        return o.empty() ? "no stores\n" : o;
    }
    if (a[0] == "planet") { // [PlanetID]: that planet's record (BUG-0883), else the active one
        void* p = a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
        void* rec = p ? F<void*>(p, 0x13C) : nullptr;
        if (a.size() > 1)
            rec = planet_record_checked((uint32_t)strtoul(a[1].c_str(), nullptr, 16));
        if (!rec)
            return "not on a planet";
        snprintf(b, sizeof b, "planet b0=%.3f b4=%.3f b8=%.3f", F<float>(rec, 0xB0), F<float>(rec, 0xB4),
                 F<float>(rec, 0xB8));
        return b;
    }
    if (a[0] == "terrasend" && a.size() > 4) { // tests (BUG-1489): send a K_TERRA for <place hex> with <a> <w> <t> ("nan", "inf")
        auto num = [](const std::string& t) {
            return t == "nan" ? std::numeric_limits<float>::quiet_NaN()
                   : t == "inf" ? std::numeric_limits<float>::infinity()
                   : t == "-inf" ? -std::numeric_limits<float>::infinity()
                                 : (float)atof(t.c_str());
        };
        net::Writer w;
        wire::space_core::Terra{(uint32_t)strtoul(a[1].c_str(), nullptr, 16), {num(a[2]), num(a[3]), num(a[4])}}.write(w);
        send(K_TERRA, w);
        return "sent";
    }
    if (a[0] == "terrarec" && a.size() > 4) { // tests (BUG-1042): send a K_TERRA_REC for <place hex> as if we terraformed it
        net::Writer w;
        wire::space_core::TerraRec{(uint32_t)strtoul(a[1].c_str(), nullptr, 16),
                                   {(float)atof(a[2].c_str()), (float)atof(a[3].c_str()), (float)atof(a[4].c_str())}}
            .write(w);
        send(K_TERRA_REC, w);
        return "sent";
    }
    if (a[0] == "nogen") { // tests (BUG-1042): a star of this galaxy whose planets this game has not generated
        void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
        if (!sm || IsBadReadPtr((uint8_t*)sm + 0xC8, 8))
            return "no star manager";
        uint8_t* sb = F<uint8_t*>(sm, 0xC8);
        uint8_t* se = F<uint8_t*>(sm, 0xCC);
        uint32_t n = 0, found = 0;
        for (uint32_t sec = 0; sb && se > sb && sec < (uint32_t)((se - sb) / 20) && !found; sec++) {
            if (IsBadReadPtr(sb + sec * 20, 8))
                break;
            void** arr = F<void**>(sb + sec * 20, 0);
            void** end = F<void**>(sb + sec * 20, 4);
            for (uint32_t i = 0; arr && end > arr && i < (uint32_t)(end - arr) && i < 4096; i++) {
                void* r = IsBadReadPtr(arr + i, 4) ? nullptr : arr[i];
                if (!r || IsBadReadPtr(r, 0xB0))
                    continue;
                n++;
                if (!F<uint8_t>(r, 0xAC) && F<uint32_t>(r, 0x70) == (sec << 12 | i) && n > 50) { // (not one near home)
                    found = F<uint32_t>(r, 0x70);
                    break;
                }
            }
        }
        snprintf(b, sizeof b, "nogen %08X after %u stars", found, n);
        return b;
    }
    if (a[0] == "sculpt") { // BUG-0763: the sculpting / colouring relay and the active terrain's colours
        snprintf(b, sizeof b,
                 "sculpt seen=%u sent=%u got=%u applied=%u last=%.2f,%.2f,%.2f colour seen=%u sent=%u got=%u applied=%u "
                 "own_hits=%u listener=%d held=%u/%u held_done=%u ",
                 g_sculpt_seen, g_sculpt_sent, g_sculpt_got, g_sculpt_applied, g_sculpt_last[0], g_sculpt_last[1],
                 g_sculpt_last[2], g_colour_seen, g_colour_sent, g_colour_got, g_colour_applied, g_own_hits, g_tool_listener ? 1 : 0,
                 (unsigned)g_terrain_held.size(), g_terrain_held_n, g_terrain_held_done);
        return b + colours_text();
    }
    return "usage: coop.space [hit <dmg> | hp | jump [id] | give <n> | spice [add <n>] | terra <a> <w> <t> | planet | sculpt]";
}

} // namespace spacecoop

// ---------------- the Space page: a partner's disabled ship (space_map.cpp has the partners' places) ----------------
namespace spacecoop {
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
            r.text = p.name + spaceext::tr(": in your system", ": в вашей системе");
        else if (!p.place)
            r.text = p.name + spaceext::tr(": in the galaxy view", ": на карте галактики");
        else
            r.text = p.name + spaceext::tr(": in another star system", ": в другой звёздной системе");
        r.text += spaceext::tr(" - ship disabled!", " - корабль подбит!");
        r.color = 0xFFFF6040;
        if (s && s != here && (!g_jump_ally_fix || !space_rivals_active() || partner_is_jump_ally(C.sess->my_id(), p.id))) {
            r.button = spaceext::tr("Jump there", "Прыгнуть");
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

namespace spaceext {
bool starter_tools_sync() { return spacecoop::g_starter_tools_fix; }

void replay_raider_rally(uint32_t planet_id, const float pos[3])
{
    (void)pos;
    if (!spacecoop::in_space() || !spacecoop::a_MissionMgr || !spacecoop::a_CreateMission ||
        !spacecoop::a_MissionSetTarget || !spacecoop::a_MissionAccept || !planet_id)
        return;
    void* rec = spacecoop::planet_record_checked(planet_id);
    if (!rec)
        return;
    void* mm = cdecl_call<void*>(spacecoop::a_MissionMgr);
    if (!mm)
        return;
    callguard::Hold guard(spacecoop::g_applying_world_tool);
    void* m = thiscall<void*>(spacecoop::a_CreateMission, mm, 0xBE436935u, rec, (void*)nullptr, 0);
    if (!m)
        return;
    thiscall<void>(spacecoop::a_MissionSetTarget, m, rec);
    thiscall<void>(spacecoop::a_MissionAccept, m);
}

void notify_city_destroyed(void* city, uint32_t attacker_pol)
{
    if (!spacecoop::g_world_combat_fix || spacecoop::g_applying_combat || !spacecoop::in_space() ||
        !spacecoop::connected() || !city || !skg::readable(city, 0x28))
        return;
    uint32_t pid = spacecoop::active_planet_id_now();
    uint32_t noun = game::noun_id(city);
    net::Vec3 pos;
    if (!pid || !spacelogic::is_valid_destroy_city_noun(noun) || !game::object_position(city, pos) ||
        !net::finite3(&pos.x))
        return;
    uint32_t me_pol = spacecoop::player_pol();
    net::Writer w;
    w.u8(spacecoop::WC_DESTROY_CITY);
    w.u32(pid);
    w.u32(noun);
    w.f32(pos.x); w.f32(pos.y); w.f32(pos.z);
    w.u32(attacker_pol);
    w.u8((me_pol != 0xFFFFFFFFu && attacker_pol == me_pol) ? 1u : 0u);
    spacecoop::send(spacecoop::K_WORLD_COMBAT, w);
    spacecoop::g_wc_tx++;
}

void notify_player_fire_fx(uint32_t place, uint32_t tool_inst, const float aim[3], int dp, int a5)
{
    if (!spacecoop::g_world_combat_fix || !spacecoop::in_space() || !spacecoop::connected() || !place || !tool_inst ||
        !aim || !net::finite3(aim))
        return;
    net::Writer w;
    w.u8(spacecoop::WC_PLAYER_FX);
    w.u32(place);
    w.u32(tool_inst);
    w.f32(aim[0]); w.f32(aim[1]); w.f32(aim[2]);
    w.u32((uint32_t)dp);
    w.u32((uint32_t)a5);
    spacecoop::send_unreliable(spacecoop::K_WORLD_COMBAT, w); // BUG-1730: unreliable delivery for cosmetic weapon FX
}
} // namespace spaceext
