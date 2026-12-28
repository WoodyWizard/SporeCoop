// Space Rivals runtime module (WP-R6 of 0.8.0, BUG-1550, docs/11-rivals.md sections 11.3.5, 11.4, 11.7, 11.9).
// Implements R5 guest homeworld emigration, R7 homeworld inviolability (Planet Buster + capture protection),
// unified rivals.h integration, per-player Space NPC empire influence, Race stats, and Chronicle Galaxy Core finale.
#include "space_rivals.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "call_guard.h"
#include "fixes.h"
#include "game.h"
#include "gamefixes.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "own_world.h"
#include "player_life.h"
#include "rivals.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_map.h"
#include "space_rivalry.h"
#include "space_rivals_logic.h"
#include "spacecoop.h"
#include "sporekit_game.hpp"
#include "stage_epoch.h"
#include "store.h"
#include "wire/rivals_faction.h"
#include "world.h"

using skg::cdecl_call;
using skg::thiscall;
using skg::vcall;

namespace spacerivals {

static const SkHost* H = nullptr;
static SkMod* M = nullptr;

// Master switch for WP-R6 Space Rivals (BUG-1550).
// Off (SPORE_FIX_OFF=rivals.space): disables R5 emigration, R7 homeworld protection, Space NPC influence,
// Space race stats reporting, and Chronicle Galaxy Core finale bonus/summary.
static bool g_space_rivals_fix = true;
COOP_FIX("rivals.space", "BUG-1550", g_space_rivals_fix,
         "space rivals: guest homeworld emigration, inviolable homeworlds, NPC empire influence, race stats and core finale");

// BUG-1567: relinquishing the host's original home star previously cleared only mEmpireID (+0x54 = 0xFFFFFFFF)
// while leaving star mTechLevel (+0x4C) and planet mTechLevel (+0x194) at 5 and keeping the star in SpaceNearStars.
// When space.allies is off (Rivals preset) or before mirror apply, Galaxy hover/click faults at 0x0106CA9F/0x00FDC5FD
// and Jump -> EnterSolarSystem crashes at 0x00BB0F22 (GetEmpireForStar -> AddStarOwnership -> UpdateAndGetColor).
static bool g_relinquish_clean_fix = true;
COOP_FIX("rivals.space_relinquish_clean", "BUG-1567", g_relinquish_clean_fix,
         "space rivals: relinquishing host homeworld clears star/planet tech level 5 and rebuilds near-stars");

// BUG-1582: R7 homeworld protection HP floor + intro cinematic suppression, Civ->Space homeworld cleanup,
// spherical surface orientation for cities, and Space Rivals guest emigration starter/colony unlocks.
static bool g_r7_guard_fix = true;
COOP_FIX("rivals.space_r7_guard", "BUG-1582", g_r7_guard_fix,
         "space rivals: restore city HP floor on blocked DestroyCity and suppress R7 false positives during intro cinematics");
static bool g_home_cleanup_fix = true;
COOP_FIX("rivals.space_home_cleanup", "BUG-1582", g_home_cleanup_fix,
         "space rivals: sweep leftover foreign Civ vehicles and unify rival Civ cities on host homeworld upon entering Space");
static bool g_city_orient_fix = true;
COOP_FIX("rivals.space_city_orient", "BUG-1582", g_city_orient_fix,
         "space rivals: orient sanitized/emigrated cities along the planet radial normal instead of identity quaternion");
static bool g_emig_unlock_fix = true;
COOP_FIX("rivals.space_emig_unlock", "BUG-1582", g_emig_unlock_fix,
         "space rivals: unlock tutorial travel flags, starter drives/tools and a starter Colony Pack for emigrated guests");

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }
static bool readable(const void* p, size_t n) { return p && !IsBadReadPtr(p, n); }

// ---- Game symbols ----
static uintptr_t a_StarMgr, a_GetEmpire, a_RequirePlanets, a_GetPlanets, a_PlayerEmpire, a_PlayerEmpireID,
    a_ActivePlanetRec, a_ActiveStarRec, a_AddMoney, a_AddStar, a_AddPlanet, a_SetHomePlanet, a_PlanetTech,
    a_FillPlanet, a_GameAlloc, a_CityName, a_CityCtor, a_AddCityData, a_Context, a_SpacePlayerData, a_SpaceGame,
    a_PlayerUFOGet, a_RelMgr, a_ApplyRel, a_CalcRel, a_ToolMgr, a_GetTool, a_AddItemByKey,
    a_OnUseTool, a_DestroyPlanet, a_CaptureSystem, a_TransferStar, a_SetCaptureProgress, a_DestroyCity, a_NounMgr,
    a_NearRebuild, a_NearVt, a_GetAllCities, a_GetAllVehicles, a_DestroyInstance, a_VehicleRemove,
    a_CityChangeOwner, a_CitySetPlayerOwned, a_CivByPol, a_CombatantSetHealth, a_MissionMgr, a_SetFlightSchool,
    a_SetMission201, a_MarkMissionCompleted, a_MsgMgrGet,
    a_KeyVecInsert, a_PlantMgr, a_PlantFind, a_PlantClass, a_CalcMaxTravelDistance, a_PlanetClearCiv;
// Verified EP1 VAs (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// cMissionManager::SetTutorialMissionState3(uint32_t id): thiscall void, ret 4 (sets mm+0x5C[id] = 3 = completed)
// cPlanetRecord::ClearCivData(): thiscall void(void* rec), plain ret (destructs & frees cCivData entries)
constexpr uintptr_t kEP1_MissionMgr_MarkCompleted = 0x00FEDD10u;
constexpr uintptr_t kEP1_PlanetRecord_ClearCivData = 0x00B8DFB0u;
constexpr uint32_t kMissionFlight101 = 0x2AB57FACu;
constexpr uint32_t kMissionStory201 = 0x7BDBB97Du;
constexpr uint32_t kMsgColonyRemoved = 0x055BD8F7u;

// ---- R7 Hook originals ----
using OnUseTool_t = bool(SK_THISCALL*)(void*, void*, const float*, int);
using DestroyPlanet_t = void(SK_THISCALL*)(void*);
using CaptureSystem_t = void(__cdecl*)(void*, uint32_t);
using TransferStar_t = void(__cdecl*)(void*, uint32_t);
using SetCaptureProgress_t = void(SK_THISCALL*)(void*, uint32_t, float);
using DestroyCity_t = void(SK_THISCALL*)(void*, void*, uint32_t);

static OnUseTool_t o_OnUseTool = nullptr;
static DestroyPlanet_t o_DestroyPlanet = nullptr;
static CaptureSystem_t o_CaptureSystem = nullptr;
static TransferStar_t o_TransferStar = nullptr;
static SetCaptureProgress_t o_SetCaptureProgress = nullptr;
static DestroyCity_t o_DestroyCity = nullptr;

// ---- Runtime state ----
static bool g_hooks_ok = false;
static bool g_emigrating_guard = false;
CALL_GUARD("space_rivals.emigrating", g_emigrating_guard);
static bool g_applying_influence = false;
CALL_GUARD("space_rivals.influence", g_applying_influence);
// Pass 3 (SGA-03): Suppress nested h_TransferStar relay_war_colony_capture inside o_CaptureSystem.
static int g_capture_system_depth = 0;
CALL_GUARD_DEPTH("space_rivals.capture_depth", g_capture_system_depth);
static RecentStarOwnership g_recent_star_owners;

// R5 Emigration state
static EmigrationStore g_emig_store;                  // host: persisted by player_key
static std::string g_emig_store_world;
static uint32_t g_emig_store_serial = 0;
static std::map<uint8_t, EmigrationRecord> g_emig_by_id; // host: active guest id -> assignment
static std::map<uint8_t, uint16_t> g_guest_civ_cities;   // host: optional Civ city count per guest
static EmigrationRecord g_my_emig;                       // guest: received assignment
static bool g_my_emig_pending = false;
static GuestEmigMachine g_emig_sm;                       // guest: CreateHome -> RelinquishHost -> TeleportHome
static uint32_t g_relinquished_host_home_planet = 0;
static uint32_t g_relinquished_host_home_star = 0;
static std::set<uint32_t> g_relinquished_host_planets;   // BUG-1625: all relinquished tech-5 host planets (home + extra colonies)
static std::string g_active_space_world;                 // SP-17: lowercased current Space save filename
static uint32_t g_active_world_host_planet = 0;          // SP-17: host home planet ID of current campaign
static std::string g_last_emig_notice;

// R7 Protection state
static HomeProtectionTable g_homes;
static double g_last_prot_notice = 0.0;
static uint32_t g_buster_blocked = 0;
static uint32_t g_capture_blocked = 0;
static uint32_t g_city_hp_restored = 0;

// BUG-1582: Civ -> Space homeworld leftover cleanup & emigrated guest starter/colony unlock state
static uint32_t g_home_cleanup_epoch = 0;
static double g_home_cleanup_start = 0.0;
static double g_home_cleanup_last = 0.0;
static bool g_home_cleanup_done = false;
static bool g_home_cleanup_pending = false;
static uint32_t g_civ_vehicles_swept = 0;
static uint32_t g_civ_cities_unified = 0;
static uint32_t g_emig_unlock_epoch = 0;
static uint32_t g_emig_colony_pack_epoch = 0;
static bool g_emig_unlock_pending = false;
static uint32_t g_emig_unlocks_applied = 0;

// NPC Influence & Space budgets
static uint32_t g_inf_seq = 0;
static uint32_t g_inf_applied = 0;
static uint32_t g_draft_payouts = 0;
static int32_t g_queued_draft_money = 0;
static uint32_t g_queued_draft_seq = 0;
static std::set<uint32_t> g_applied_draft_seqs;
static DraftPayoutTracker g_draft_payout_tracker;
static bool g_draft_money_pending = false;
static bool g_host_draft_money_pending = false;
static std::map<uint32_t, double> g_inf_earn_cd;
static std::map<uint64_t, double> g_inf_earn_peer_cd; // (peer << 32) | npc_pol (GD-23: 60s per peer+npc)
static std::map<uint8_t, double> g_inf_earn_peer_last; // BUG-2015: per-player NPCREL_EARN_INF rate limit
static std::map<uint8_t, uint32_t> g_peer_share_serial;
static std::map<uint8_t, int32_t> g_guest_money;
static std::map<uint8_t, int32_t> g_guest_inf_debt; // host: remaining unpaid Space Influence debt per guest (GD-23)
static int32_t g_inf_money_debt = 0;                // guest: unpaid local Space Influence debt (GD-23)
static uint32_t g_inf_money_debt_epoch = 0;
static double g_last_trickle = 0.0;

// Wire-compatible SK_NPC_RELS op (older hosts ignore unknown op 5): guest syncs met NPC standing to Host
// so Host enforces GD-41 SmoothOver (hostile-only) and Protect (allied-only) for remote guests too.
static constexpr uint8_t kNpcRelSyncOp = 5;
static constexpr size_t kMaxGuestNpcRels = 64;
struct GuestNpcRel {
    bool allied = false;
    bool hostile = false;
    bool met = false;
    bool can_smooth = false;
    std::string label;
};
static std::map<uint8_t, std::map<uint32_t, GuestNpcRel>> g_guest_npc_rels;
static std::set<uint8_t> g_guest_npc_rels_synced;
static std::map<uint32_t, uint8_t> g_last_sent_npc_rels;
static bool g_npc_rels_sync_sent = false;
static double g_next_npc_rels_sync = 0.0;

// GD-22: Queued off-planet War colony losses (applied safely when not landed on that star).
struct PendingColonyLoss {
    uint32_t star_id = 0;
    uint32_t planet_id = 0;
    uint8_t winner_id = 0;
    uint32_t epoch = 0;
};
static std::vector<PendingColonyLoss> g_pending_colony_losses;
static bool g_colony_loss_pending = false;

// GD-43: Space Chronicle scoring hooks (colonies +10 capped at 10, allies +20 once/NPC, war capture +40).
static SpaceChronicleTracker g_chronicle_tracker;
static std::set<uint32_t> g_seen_allied_npcs;
static bool g_allied_npcs_seeded = false;
static double g_next_chronicle_scan = 0.0;

// Race stats & Chronicle Finale
static std::map<uint8_t, SpaceRaceStats> g_race_stats;
static SpaceRaceStats g_last_sent_stats{};
static bool g_have_sent_stats = false;
static double g_next_progress_send = 0.0;
static HostEmigrationSync g_host_sync;
static uint32_t g_core_star_id = 0;
static double g_core_scan_next = 0.0;
static FinaleState g_finale;
static std::string g_finale_summary;

// Cleanup per-player maps when a player leaves
PLAYER_STATE(
    "space_rivals",
    [](uint8_t id) {
        g_emig_by_id.erase(id);
        g_guest_civ_cities.erase(id);
        g_guest_money.erase(id);
        g_guest_inf_debt.erase(id);
        g_race_stats.erase(id);
        g_peer_share_serial.erase(id);
        g_guest_npc_rels.erase(id);
        g_guest_npc_rels_synced.erase(id);
        if (rivals::valid_player(id)) {
            g_chronicle_tracker.colonies[id].clear();
            g_chronicle_tracker.baseline_colonies[id].clear();
            g_chronicle_tracker.baseline_set[id] = false;
            g_chronicle_tracker.allies[id].clear();
            g_chronicle_tracker.baseline_allies[id].clear();
            g_chronicle_tracker.ally_baseline_set[id] = false;
            g_chronicle_tracker.wars_won[id].clear();
        }
        for (auto it = g_inf_earn_peer_cd.begin(); it != g_inf_earn_peer_cd.end();)
            it = ((it->first >> 32) == id) ? g_inf_earn_peer_cd.erase(it) : std::next(it);
        g_inf_earn_peer_last.erase(id);
        g_draft_payout_tracker.on_leave(id);
        g_recent_star_owners.on_leave(id);
        g_homes.mark_offline(id);
    },
    [](uint8_t id) -> size_t {
        size_t cd_cnt = 0;
        for (const auto& [k, _] : g_inf_earn_peer_cd)
            if ((k >> 32) == id)
                cd_cnt++;
        size_t chr_cnt = 0;
        if (rivals::valid_player(id)) {
            chr_cnt = g_chronicle_tracker.colonies[id].size() + g_chronicle_tracker.baseline_colonies[id].size() +
                      (g_chronicle_tracker.baseline_set[id] ? 1u : 0u) + g_chronicle_tracker.allies[id].size() +
                      g_chronicle_tracker.baseline_allies[id].size() +
                      (g_chronicle_tracker.ally_baseline_set[id] ? 1u : 0u) + g_chronicle_tracker.wars_won[id].size();
        }
        return g_emig_by_id.count(id) + g_guest_civ_cities.count(id) + g_guest_money.count(id) +
               g_guest_inf_debt.count(id) + g_race_stats.count(id) + g_peer_share_serial.count(id) +
               g_guest_npc_rels.count(id) + g_guest_npc_rels_synced.count(id) + chr_cnt + cd_cnt +
               g_recent_star_owners.count_for(id) +
               g_inf_earn_peer_last.count(id) + g_draft_payout_tracker.inflight.count(id);
    });

// Called by session_glue.cpp on Host when a peer enters kMenu or receives a fresh world::share_with,
// so re-entering Space re-emigrates the guest cleanly instead of stranding it on Host's homeworld.
void on_peer_menu_or_share(uint8_t peer)
{
    if (!spaceext::is_host())
        return;
    if (auto it = g_emig_by_id.find(peer); it != g_emig_by_id.end())
        it->second.applied = false;
}

// ---- Public queries ----
bool enabled() { return g_space_rivals_fix; }
bool stage_rivals_wanted() { return g_space_rivals_fix && rivals::enabled() && rivals::stage_is_rivals(rivals::Stage::Space); }
bool active() { return stage_rivals_wanted() && spaceext::in_space(); }

// BUG-1557: true while a Space Rivals guest is still waiting for or running Phase 1 homeworld emigration,
// so history::guest_space waits to call SpaceGame_SetArchetype until the emigrated homeworld is established.
bool emigration_in_progress()
{
    if (!active() || spaceext::is_host())
        return false;
    if (g_my_emig_pending || g_emigrating_guard)
        return true;
    if (g_my_emig.valid() && !g_emig_sm.home_created)
        return true;
    return false;
}

bool is_relinquished_host_home(uint32_t planet_id)
{
    return spaceext::in_space() && !spaceext::is_host() && planet_id != 0 &&
           (planet_id == g_relinquished_host_home_planet || g_relinquished_host_planets.count(planet_id) != 0);
}

bool can_jump_to_partner(uint8_t pid)
{
    uint8_t me = spaceext::my_id();
    if (pid == me)
        return true;
    bool u_riv = active();
    bool s_riv = spaceext::rivals();
    rivals::Relation u_rel = u_riv ? rivals::relation(me, pid) : rivals::Relation::Ally;
    uint8_t s_rel = (uint8_t)spaceext::relation(me, pid);
    return can_jump_to_partner_rel(s_riv, u_riv, u_rel, s_rel);
}

uint32_t host_home_star()
{
    auto it = g_homes.homes.find(0);
    if (it != g_homes.homes.end() && it->second.star_id)
        return it->second.star_id;
    if (g_relinquished_host_home_star)
        return g_relinquished_host_home_star;
    if (g_my_emig.orig_home_star)
        return g_my_emig.orig_home_star;
    return 0;
}

void set_guest_civ_cities(uint8_t player_id, uint16_t cities)
{
    if (rivals::valid_player(player_id) && player_id > 0)
        g_guest_civ_cities[player_id] = clamp_emig_cities((int)cities);
}

uint16_t guest_civ_cities(uint8_t player_id)
{
    auto it = g_guest_civ_cities.find(player_id);
    return it == g_guest_civ_cities.end() ? 0 : it->second;
}

// ---- Low-level game helpers ----
static double now_s() { return H ? H->time_seconds() : 0.0; }
static void* star_mgr() { return a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr; }
static void* player_empire() { return a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr; }
static uint32_t my_pol() { return a_PlayerEmpireID ? cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu; }
static int context() { return a_Context && spaceext::in_space() ? cdecl_call<int>(a_Context) : -1; }
static void* rel_mgr() { return a_RelMgr ? cdecl_call<void*>(a_RelMgr) : nullptr; }

static void* empire_of(uint32_t pol)
{
    void* sm = star_mgr();
    return sm && a_GetEmpire && pol != 0xFFFFFFFFu ? thiscall<void*>(a_GetEmpire, sm, pol) : nullptr;
}

static bool is_player_or_mirror_pol(uint32_t pol)
{
    if (spaceext::in_space()) {
        uint32_t mp = my_pol();
        if (mp != 0xFFFFFFFFu && pol == mp)
            return true;
    }
    return spaceext::allies_mirror_pol(pol);
}

static bool is_npc_empire_pol(uint32_t pol)
{
    return (pol & 0x80000000u) != 0 && pol != 0xFFFFFFFFu && pol != my_pol() && !spaceext::allies_mirror_pol(pol) &&
           empire_of(pol) != nullptr;
}

static std::vector<void*> ptr_vec(void* v, size_t max = 4096)
{
    std::vector<void*> out;
    if (!readable(v, 8))
        return out;
    void** b = F<void**>(v, 0);
    void** e = F<void**>(v, 4);
    if (!b || e <= b || (size_t)(e - b) > max || !readable(b, (size_t)(e - b) * 4))
        return out;
    out.assign(b, e);
    return out;
}

static std::string str16(void* s)
{
    if (!readable(s, 12))
        return "";
    const char16_t* b = F<const char16_t*>(s, 0);
    const char16_t* e = F<const char16_t*>(s, 4);
    if (!b || e <= b || e - b > 200 || !readable(b, (size_t)(e - b) * 2))
        return "";
    std::string out;
    for (const char16_t* p = b; p < e; p++) {
        uint32_t c = *p;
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

static std::vector<void*> planets_of(void* star)
{
    if (!readable(star, 0xB0))
        return {};
    if (!F<uint8_t>(star, 0xAC) && a_RequirePlanets && star_mgr())
        thiscall<void>(a_RequirePlanets, star_mgr(), star, 0);
    void* v = a_GetPlanets ? thiscall<void*>(a_GetPlanets, star) : (uint8_t*)star + 0x84;
    return ptr_vec(v, 64);
}

static void* planet_record(uint32_t planet_id)
{
    if (!planet_id)
        return nullptr;
    void* s = spacecoop::star_record(planet_id & 0xFFFFFFu);
    if (!s)
        return nullptr;
    auto ps = planets_of(s);
    uint32_t idx = planet_id >> 24;
    if (idx < ps.size() && readable(ps[idx], 0x1A4) && F<uint32_t>(ps[idx], 0x184) == planet_id)
        return ps[idx];
    for (void* p : ps)
        if (readable(p, 0x1A4) && F<uint32_t>(p, 0x184) == planet_id)
            return p;
    return nullptr;
}

static uint32_t active_planet_id()
{
    if (!spaceext::in_space() || !a_ActivePlanetRec)
        return 0;
    void* rec = cdecl_call<void*>(a_ActivePlanetRec);
    return readable(rec, 0x188) ? F<uint32_t>(rec, 0x184) : 0;
}

static uint32_t active_star_id()
{
    if (!spaceext::in_space() || !a_ActiveStarRec)
        return 0;
    void* st = cdecl_call<void*>(a_ActiveStarRec);
    return readable(st, 0x74) ? F<uint32_t>(st, 0x70) : 0;
}

static void* my_civ_on(void* rec, uint32_t pol)
{
    if (!readable(rec, 0x168))
        return nullptr;
    void* best = nullptr;
    size_t best_cities = 0;
    for (void* cd : ptr_vec((uint8_t*)rec + 0x15C, 32)) {
        if (!readable(cd, 0x50) || F<uint32_t>(cd, 0x14) != pol)
            continue;
        size_t n = ptr_vec((uint8_t*)cd + 0x3C, 64).size();
        if (!best || n > best_cities) {
            best = cd;
            best_cities = n;
        }
    }
    return best;
}

static uint16_t count_cities_on(void* rec, uint32_t pol)
{
    if (!readable(rec, 0x168))
        return 0;
    size_t total = 0;
    for (void* cd : ptr_vec((uint8_t*)rec + 0x15C, 32))
        if (readable(cd, 0x50) && F<uint32_t>(cd, 0x14) == pol)
            total += ptr_vec((uint8_t*)cd + 0x3C, 64).size();
    return (uint16_t)std::min<size_t>(total, 0xFFFFu);
}

static void erase_from_vec(void* vec, void* p)
{
    if (!readable(vec, 8))
        return;
    void** b = F<void**>(vec, 0);
    void** e = F<void**>(vec, 4);
    if (!b || e <= b || e - b > 4096 || !readable(b, (size_t)(e - b) * 4))
        return;
    for (void** it = b; it < e; it++) {
        if (*it == p) {
            memmove(it, it + 1, (size_t)(e - it - 1) * sizeof(void*));
            F<void**>(vec, 4) = e - 1;
            vcall<void>(p, 1); // Release
            return;
        }
    }
}

static void remove_colony_from_spd(void* rec)
{
    void* spd = a_SpacePlayerData ? *(void**)a_SpacePlayerData : nullptr;
    if (!readable(spd, 0x2C))
        return;
    void** b = F<void**>(spd, 0x20);
    void** e = F<void**>(spd, 0x24);
    if (!b || e <= b || e - b > 4096 || !readable(b, (size_t)(e - b) * 4))
        return;
    for (void** it = b; it < e; it++) {
        if (readable(*it, 0x140) && F<void*>(*it, 0x13C) == rec) {
            void* p = *it;
            memmove(it, it + 1, (size_t)(e - it - 1) * sizeof(void*));
            F<void**>(spd, 0x24) = e - 1;
            vcall<void>(p, 0xC0 / 4); // Release
            return;
        }
    }
}

// Walk an EASTL rb_tree map (root at map+0xC, right +0, left +4)
template <typename Fn>
static void walk_map(void* map, Fn fn)
{
    if (!readable(map, 0x18))
        return;
    void* root = F<void*>(map, 0xC);
    std::vector<void*> st;
    void* n = root;
    int guard = 0;
    while ((n || !st.empty()) && guard++ < 20000) {
        while (n) {
            if (!readable(n, 0x40) || st.size() > 64)
                return;
            st.push_back(n);
            n = F<void*>(n, 4);
        }
        n = st.back();
        st.pop_back();
        fn(n);
        n = F<void*>(n, 0);
    }
}

static uint8_t find_mirror_owner_id(uint32_t pol)
{
    if (!pol || pol == 0xFFFFFFFFu)
        return 0xFF;
    for (uint8_t pid = 0; pid < rivals::kMaxPlayers; pid++)
        if (spaceallies::mirror_pol_of(pid) == pol)
            return pid;
    return 0xFF;
}

// GD-23: True when this player has already met/contacted npc_pol (has a relationship record or cPlayer+0x11D8 met/contacted flag).
static bool is_npc_met(uint32_t npc_pol)
{
    if (!is_npc_empire_pol(npc_pol))
        return false;
    uint32_t me = my_pol();
    if (me == 0xFFFFFFFFu)
        return false;
    bool met = false;
    if (void* rm = rel_mgr()) {
        walk_map((uint8_t*)rm + 0x24, [&](void* node) {
            if (met)
                return;
            uint32_t a = F<uint32_t>(node, 0x10);
            uint32_t b = F<uint32_t>(node, 0x14);
            if ((a == me && b == npc_pol) || (b == me && a == npc_pol))
                met = true;
        });
    }
    if (met)
        return true;
    if (void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr) {
        void* pl = readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
        if (pl && readable((uint8_t*)pl + 0x11D8, 8)) {
            uint32_t* b = F<uint32_t*>(pl, 0x11D8);
            uint32_t* e = F<uint32_t*>(pl, 0x11DC);
            if (b && e > b && e - b <= 40000 && readable(b, (size_t)(e - b) * 4)) {
                for (uint32_t* q = b; q + 1 < e; q += 2) {
                    if (q[0] == npc_pol && (q[1] & 0x22u))
                        return true;
                }
            }
        }
    }
    return false;
}

static std::vector<uint32_t> allied_npc_pols()
{
    std::vector<uint32_t> out;
    void* rm = rel_mgr();
    uint32_t me = my_pol();
    if (!rm || me == 0xFFFFFFFFu)
        return out;
    walk_map((uint8_t*)rm + 0x24, [&](void* node) {
        uint32_t a = F<uint32_t>(node, 0x10);
        uint32_t b = F<uint32_t>(node, 0x14);
        uint32_t npc = a == me ? b : (b == me ? a : 0);
        if (!npc || !is_npc_empire_pol(npc))
            return;
        if (F<uint32_t>(node, 0x1C) & 2u)
            out.push_back(npc);
    });
    return out;
}

static uint16_t count_allied_npcs()
{
    return (uint16_t)allied_npc_pols().size();
}

static bool find_core_star_pos(float& cx, float& cy)
{
    void* sm = star_mgr();
    if (!sm)
        return false;
    void* core = g_core_star_id ? spacecoop::star_record(g_core_star_id) : nullptr;
    double now = now_s();
    if (!core && now >= g_core_scan_next) {
        g_core_scan_next = now + 10.0;
        if (readable((uint8_t*)sm + 0xC8, 8)) {
            uint8_t* b = F<uint8_t*>(sm, 0xC8);
            uint8_t* e = F<uint8_t*>(sm, 0xCC);
            if (b && e > b && (e - b) % 20 == 0 && readable(b, (size_t)(e - b))) {
                for (uint8_t* s = b; s < e && !core; s += 20) {
                    void** rb = *(void***)s;
                    void** re = *(void***)(s + 4);
                    if (!rb || re <= rb || !readable(rb, (size_t)((uint8_t*)re - (uint8_t*)rb)))
                        continue;
                    for (void** r = rb; r < re; r++) {
                        if (*r && readable(*r, 0x74) && F<int>(*r, 0x48) == 1) {
                            core = *r;
                            g_core_star_id = F<uint32_t>(*r, 0x70);
                            break;
                        }
                    }
                }
            }
        }
    }
    if (!core || !readable(core, 0x48))
        return false;
    cx = F<float>(core, 0x3C);
    cy = F<float>(core, 0x40);
    return std::isfinite(cx) && std::isfinite(cy);
}

static float calc_dist_to_core()
{
    float cx = 0.0f, cy = 0.0f;
    find_core_star_pos(cx, cy);
    float px = 0.0f, py = 0.0f;
    bool have_pos = false;
    if (context() == 2 && a_PlayerUFOGet) {
        void* mgr = cdecl_call<void*>(a_PlayerUFOGet);
        void* u = readable(mgr, 0x44) ? F<void*>(mgr, 0x40) : nullptr;
        if (readable(u, 0x44)) {
            px = F<float>(u, 0x38);
            py = F<float>(u, 0x3C);
            have_pos = true;
        }
    }
    if (!have_pos && a_ActiveStarRec) {
        void* act = cdecl_call<void*>(a_ActiveStarRec);
        if (readable(act, 0x48)) {
            px = F<float>(act, 0x3C);
            py = F<float>(act, 0x40);
            have_pos = true;
        }
    }
    if (!have_pos)
        return 0.0f;
    return std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
}

// ---- R7: Homeworld Protection Helpers & Hooks ----
static void refresh_homes_from_rosters()
{
    if (!active())
        return;
    double now = now_s();
    for (uint8_t id : spacemap::roster_ids()) {
        const spacemap::Roster* r = spacemap::roster_of(id);
        if (!r)
            continue;
        if (r->home_star && r->home_planet)
            g_homes.set(id, r->home_star, r->home_planet);
        if (spaceext::is_host()) {
            for (const auto& c : r->colonies) {
                uint32_t sid = c.planet & 0xFFFFFFu;
                if (sid)
                    g_recent_star_owners.note(id, sid, now);
            }
        }
    }
    if (void* emp = player_empire(); readable(emp, 0xB8)) {
        uint32_t hs = F<uint32_t>(emp, 0xB0);
        uint32_t hp = F<uint32_t>(emp, 0xB4);
        if (hs && hs != 0xFFFFFFFFu && hp && hp != 0xFFFFFFFFu)
            g_homes.set(spaceext::my_id(), hs, hp);
        if (spaceext::is_host() && readable(emp, 0x94)) {
            for (void* st : ptr_vec((uint8_t*)emp + 0x88, 1024)) {
                if (readable(st, 0x74))
                    g_recent_star_owners.note(0, F<uint32_t>(st, 0x70), now);
            }
        }
    }
    if (g_relinquished_host_home_star && g_relinquished_host_home_planet)
        g_homes.set(0, g_relinquished_host_home_star, g_relinquished_host_home_planet);
}

// Pass 3 (SGA-33): Verify on Host that loser_id actually owns (or recently owned within grace) star_id.
static bool host_verify_loser_owns_star(uint8_t loser_id, uint32_t star_id, double now)
{
    if (!rivals::valid_player(loser_id) || !star_id || star_id == 0xFFFFFFFFu)
        return false;
    if (loser_id == 0) {
        if (void* emp = player_empire(); emp && readable(emp, 0x94)) {
            for (void* st : ptr_vec((uint8_t*)emp + 0x88, 1024))
                if (readable(st, 0x74) && F<uint32_t>(st, 0x70) == star_id)
                    return true;
        }
        uint32_t mp = my_pol();
        if (mp != 0u && mp != 0xFFFFFFFFu) {
            if (void* st = spacecoop::star_record(star_id); readable(st, 0x74) && F<uint32_t>(st, 0x54) == mp)
                return true;
        }
    }
    if (const spacemap::Roster* r = spacemap::roster_of(loser_id)) {
        for (const auto& c : r->colonies)
            if ((c.planet & 0xFFFFFFu) == star_id)
                return true;
    }
    return g_recent_star_owners.owned_recently(loser_id, star_id, now);
}

bool is_protected_homeworld_planet(uint32_t planet_id)
{
    if (!active() || !planet_id)
        return false;
    return g_homes.is_protected_planet(planet_id);
}

bool is_protected_homeworld_star(uint32_t star_id)
{
    if (!active() || !star_id)
        return false;
    return g_homes.is_protected_star(star_id);
}

static void emit_prot_notice(uint32_t tool_inst, bool is_capture, bool has_rival_attacker = true)
{
    if (g_r7_guard_fix && !r7_should_emit_notice(world::cinematic_playing(), has_rival_attacker))
        return;
    double now = now_s();
    if (now - g_last_prot_notice < 2.0)
        return;
    g_last_prot_notice = now;
    std::string msg = format_protection_notice(tool_inst, is_capture, spaceext::russian());
    spaceext::notice(msg);
    if (H && M)
        H->log(M, SK_INFO, "space_rivals: R7 blocked (%s)", msg.c_str());
}

// BUG-1582: restore a protected homeworld city's City Hall and ruined buildings above 0 HP so Spore does not
// re-invoke DestroyCity every simulation tick forever (fixes 67x infinite R7 spam).
static void restore_protected_city_hp(void* city)
{
    if (!readable(city, 0x350))
        return;
    auto heal_building = [](void* bld) {
        if (!readable(bld, 0x160))
            return;
        float max_hp = F<float>(bld, 0x14C);
        float floor_hp = r7_city_hp_floor(max_hp);
        // cSimPlanetHighLOD::Update triggers DestroyCity on any non-zero cCombatant::GetState (+0x154).
        if (F<int>(bld, 0x154) != 0)
            F<int>(bld, 0x154) = 0;
        float cur_hp = F<float>(bld, 0x158);
        if (!std::isfinite(cur_hp) || cur_hp < floor_hp) {
            if (a_CombatantSetHealth)
                thiscall<void>(a_CombatantSetHealth, (uint8_t*)bld + 0x120, floor_hp);
            else
                F<float>(bld, 0x158) = floor_hp;
            g_city_hp_restored++;
        }
    };
    heal_building(F<void*>(city, 0x320)); // mpCityHall
    for (void* b : ptr_vec((uint8_t*)city + 0x340, 64))
        heal_building(b);
    if (o_SetCaptureProgress)
        o_SetCaptureProgress(city, 0xFFFFFFFFu, 0.0f);
}

static int count_spice_items(void* inv)
{
    if (!inv || !readable(inv, 0x10))
        return 0;
    void* vt = *(void**)inv;
    if (!vt || !readable(vt, 0x64))
        return 0;
    int n = vcall<int>(inv, 0x5C / 4);
    int total = 0;
    for (int i = 0; i < n && i < 256; i++) {
        uint8_t* it = vcall<uint8_t*>(inv, 0x60 / 4, i);
        if (it && readable(it, 0x18) && F<int>(it, 0x14) == 4)
            total += std::max(0, F<int>(it, 0x10));
    }
    return total;
}

static double g_spice_drop_hint_at = -1000.0;

static bool SK_THISCALL h_OnUseTool(void* mgr, void* tool, const float* aim_pos, int flags)
{
    uint32_t inst = 0;
    if (readable(tool, 0x10)) {
        const uint32_t* key = vcall<const uint32_t*>(tool, 0x18 / 4);
        inst = readable(key, 4) ? key[0] : 0;
    }
    if (active() && inst) {
        uint32_t ap = active_planet_id();
        if (g_homes.should_block_tool(inst, ap)) {
            if (inst == kToolPlanetBuster)
                g_buster_blocked++;
            else
                g_capture_blocked++;
            emit_prot_notice(inst, inst == kToolFanaticalFrenzy);
            return false;
        }
    } else if (!active() && !stage_rivals_wanted() && !spaceext::rivals() && inst) {
        // GD-47 (BUG-1814): In Space Together, block Guest Galactic Code superweapons on other empires' planets.
        uint32_t ap = active_planet_id();
        void* sr = ap ? spacecoop::star_record(ap & 0xFFFFFFu) : nullptr;
        uint32_t star_owner = (sr && readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
        if (spacelogic::guest_together_superweapon_blocked(spaceext::in_space(), spaceext::connected(),
                                                           spaceext::is_host(), false, inst, star_owner, my_pol(),
                                                           own_world::space_other())) {
            static double last_gc_notice = -100.0;
            double now = now_s();
            if (now - last_gc_notice > 2.0) {
                last_gc_notice = now;
                spaceext::notice(spaceext::tr(
                    "Only the host can declare war, break alliances, or use Galactic Code superweapons in Together mode"));
            }
            return false;
        }
    }
    int spice_before = -1;
    void* inv_for_hint = nullptr;
    if (!active() && inst == spacelogic::kToolDropCargo && spaceext::connected() && spaceext::in_space() &&
        a_Context && cdecl_call<int>(a_Context) == 0 && a_SpaceGame) {
        // BUG-1768: a_SpaceGame is Simulator::cSimulatorSpaceGame::Get (function pointer), not ::ptr.
        void* sg = cdecl_call<void*>(a_SpaceGame);
        if (readable(sg, 0x44)) {
            inv_for_hint = F<void*>(sg, 0x40);
            spice_before = count_spice_items(inv_for_hint);
        }
    }
    bool ok = o_OnUseTool(mgr, tool, aim_pos, flags);
    if (ok && spice_before > 0 && inv_for_hint && count_spice_items(inv_for_hint) < spice_before) {
        double now = H ? H->time_seconds() : 0.0;
        if (now - g_spice_drop_hint_at > 120.0) {
            g_spice_drop_hint_at = now;
            spaceext::notice(i18n::tr("Dropped spice is local: use the Co-op menu (F9 -> Space) to gift spice to partners"));
        }
    }
    return ok;
}

static void SK_THISCALL h_DestroyPlanet(void* self)
{
    if (active()) {
        uint32_t ap = active_planet_id();
        if (g_homes.is_protected_planet(ap)) {
            g_buster_blocked++;
            emit_prot_notice(kToolPlanetBuster, false);
            return;
        }
    }
    o_DestroyPlanet(self);
}

static void queue_lost_colony(uint32_t star_id, uint32_t planet_id, uint8_t winner_id);
static void relay_war_colony_capture(uint32_t star_id, uint32_t planet_id, uint8_t loser_id, uint8_t winner_id);

static uint32_t first_tech5_planet_on(void* star)
{
    for (void* pr : planets_of(star)) {
        if (readable(pr, 0x198) && F<uint32_t>(pr, 0x194) == 5u)
            return F<uint32_t>(pr, 0x184);
    }
    return 0u;
}

static void __cdecl h_CaptureSystem(void* star, uint32_t new_pol)
{
    uint32_t cur_owner = readable(star, 0x74) ? F<uint32_t>(star, 0x54) : 0u;
    uint32_t sid = readable(star, 0x74) ? F<uint32_t>(star, 0x70) : 0u;
    uint8_t loser_id = active() ? find_mirror_owner_id(cur_owner) : 0xFF;
    uint32_t cap_planet = (loser_id != 0xFF && star) ? first_tech5_planet_on(star) : 0u;
    if (g_space_rivals_fix && rivals::stage_is_rivals(rivals::Stage::Space) && readable(star, 0x74)) {
        uint8_t home_owner = 0xFF;
        bool prot_star = g_homes.is_protected_star(sid, &home_owner);
        // GD-21: Scope homeworld immunity strictly to rival player attackers so PvE Grox/NPCs/pirates work.
        bool is_rival_att = is_rival_homeworld_attacker(
            home_owner, spaceext::my_id(), new_pol, my_pol(), spaceext::allies_mirror_pol(new_pol),
            spaceext::applying_remote_action());
        if (new_pol == 0xFFFFFFFFu && home_owner != spaceext::my_id() && !g_emigrating_guard)
            is_rival_att = true;
        bool block = g_r7_guard_fix
                         ? r7_should_block_star_transfer(prot_star, g_emigrating_guard,
                                                         world::cinematic_playing(), cur_owner, new_pol, is_rival_att)
                         : (is_rival_att && g_homes.should_block_capture(sid, 0, g_emigrating_guard));
        if (block) {
            g_capture_blocked++;
            emit_prot_notice(0, true);
            return;
        }
    }
    if (!spaceext::star_transfer_pre(star, new_pol))
        return;
    spaceext::star_transfer_internal_push(true);
    {
        callguard::Depth cap_depth(g_capture_system_depth); // Pass 3 (SGA-03): suppress nested h_TransferStar relay
        o_CaptureSystem(star, new_pol);
    }
    spaceext::star_transfer_internal_push(false);
    spaceext::star_transfer_post(star, cur_owner, new_pol, 1);
    if (active() && readable(star, 0x74) && loser_id != 0xFF) {
        uint32_t after = F<uint32_t>(star, 0x54);
        uint8_t me = spaceext::my_id();
        if (after == my_pol() && cur_owner != my_pol())
            spaceallies::release_captured_mirror_star(sid, after); // Pass 3 (SGA-03)
        if (should_relay_war_colony_capture(true, g_homes.is_protected_star(sid), rivals::at_war(me, loser_id),
                                            after == my_pol() && cur_owner != my_pol(), loser_id, me))
            relay_war_colony_capture(sid, cap_planet, loser_id, me);
    }
}

static void __cdecl h_TransferStar(void* star, uint32_t new_pol)
{
    uint32_t cur_owner = readable(star, 0x74) ? F<uint32_t>(star, 0x54) : 0u;
    uint32_t sid = readable(star, 0x74) ? F<uint32_t>(star, 0x70) : 0u;
    uint8_t loser_id = active() ? find_mirror_owner_id(cur_owner) : 0xFF;
    uint32_t cap_planet = (loser_id != 0xFF && star) ? first_tech5_planet_on(star) : 0u;
    if (g_space_rivals_fix && rivals::stage_is_rivals(rivals::Stage::Space) && readable(star, 0x74)) {
        uint8_t home_owner = 0xFF;
        bool prot_star = g_homes.is_protected_star(sid, &home_owner);
        bool is_rival_att = is_rival_homeworld_attacker(
            home_owner, spaceext::my_id(), new_pol, my_pol(), spaceext::allies_mirror_pol(new_pol),
            spaceext::applying_remote_action());
        if (new_pol == 0xFFFFFFFFu && home_owner != spaceext::my_id() && !g_emigrating_guard)
            is_rival_att = true;
        bool block = g_r7_guard_fix
                         ? r7_should_block_star_transfer(prot_star, g_emigrating_guard,
                                                         world::cinematic_playing(), cur_owner, new_pol, is_rival_att)
                         : (is_rival_att && g_homes.should_block_capture(sid, 0, g_emigrating_guard));
        if (block) {
            g_capture_blocked++;
            emit_prot_notice(0, true);
            return;
        }
    }
    if (!spaceext::star_transfer_pre(star, new_pol))
        return;
    o_TransferStar(star, new_pol);
    // P0-20: CommManager::OnShutdown0 (EP1 0x00AE9ED0) executes deferred TryPurchaseOffer star purchases
    // through TransferStarOwnership; star_transfer_post promotes recorded purchases from mode=0 to mode=2.
    spaceext::star_transfer_post(star, cur_owner, new_pol, 0);
    if (active() && readable(star, 0x74) && loser_id != 0xFF) {
        uint32_t after = F<uint32_t>(star, 0x54);
        uint8_t me = spaceext::my_id();
        if (after == my_pol() && cur_owner != my_pol())
            spaceallies::release_captured_mirror_star(sid, after); // Pass 3 (SGA-03)
        if (g_capture_system_depth == 0 &&
            should_relay_war_colony_capture(true, g_homes.is_protected_star(sid), rivals::at_war(me, loser_id),
                                            after == my_pol() && cur_owner != my_pol(), loser_id, me))
            relay_war_colony_capture(sid, cap_planet, loser_id, me);
    }
}

static void SK_THISCALL h_SetCaptureProgress(void* city, uint32_t pol, float pct)
{
    if (active() && pct > 0.0f && pol != 0xFFFFFFFFu) {
        uint32_t ap = active_planet_id();
        uint32_t city_pol = readable(city, 0x34) ? F<uint32_t>(city, 0x30) : 0;
        uint8_t home_owner = 0xFF;
        bool prot_pl = g_homes.is_protected_planet(ap, &home_owner);
        bool is_rival_att = is_rival_homeworld_attacker(
            home_owner, spaceext::my_id(), pol, my_pol(), spaceext::allies_mirror_pol(pol),
            spaceext::applying_remote_action());
        bool block = g_r7_guard_fix
                         ? r7_should_block_city_capture(prot_pl, world::cinematic_playing(),
                                                        city_pol, pol, pct, is_rival_att)
                         : (prot_pl && is_rival_att);
        if (block) {
            g_capture_blocked++;
            emit_prot_notice(0, true);
            o_SetCaptureProgress(city, 0xFFFFFFFFu, 0.0f);
            return;
        }
    }
    o_SetCaptureProgress(city, pol, pct);
}

static void SK_THISCALL h_DestroyCity(void* self, void* city, uint32_t attacker_pol)
{
    if (active()) {
        uint32_t ap = active_planet_id();
        uint8_t home_owner = 0xFF;
        bool prot_pl = g_homes.is_protected_planet(ap, &home_owner);
        bool is_rival_att = is_rival_homeworld_attacker(
            home_owner, spaceext::my_id(), attacker_pol, my_pol(), spaceext::allies_mirror_pol(attacker_pol),
            spaceext::applying_remote_action());
        if (r7_should_block_destroy_city(prot_pl, is_rival_att)) {
            if (g_r7_guard_fix)
                restore_protected_city_hp(city);
            g_capture_blocked++;
            // Pass 2 (#320 #8a): Fix inverted has_attacker check so the attacker receives the R7 notice.
            bool has_attacker = r7_destroy_has_attacker(attacker_pol, my_pol(),
                                                        spaceext::allies_mirror_pol(attacker_pol),
                                                        spaceext::applying_remote_action());
            emit_prot_notice(0, false, has_attacker);
            return;
        }
    }
    spaceext::notify_city_destroyed(city, attacker_pol);
    o_DestroyCity(self, city, attacker_pol);
}

// ---- Wire send helpers (MSG_RIVALS_FACTION = 81, Stage::Space) ----
static void write_i32(net::Writer& w, int32_t v) { w.u32((uint32_t)v); }
static int32_t read_i32(net::Reader& r) { return (int32_t)r.u32(); }
static void write_str64(net::Writer& w, const std::string& s)
{
    w.str8(s.size() > 64 ? s.substr(0, 64) : s);
}
static std::string read_str64(net::Reader& r)
{
    std::string s = r.str8();
    if (s.size() > 64)
        s.resize(64);
    return s;
}

static void send_emig_msg(uint8_t target, EmigKind kind, const EmigrationRecord& r)
{
    net::Writer w;
    w.u8((uint8_t)kind);
    w.u8(r.player_id);
    w.u32(r.orig_home_star);
    w.u32(r.orig_home_planet);
    w.u32(r.new_home_star);
    w.u32(r.new_home_planet);
    w.u16(r.target_cities);
    write_str64(w, r.old_planet_name);
    write_str64(w, r.new_planet_name);
    w.u8(r.colony_pack_granted ? 1u : 0u); // GD-48: optional trailing byte (0.8.6..0.8.8.1 wire compatible)
    if (target == 255)
        rivals::broadcast_faction(rivals::Stage::Space, wire::rivals_faction::SK_EMIGRATE, w);
    else
        rivals::send_faction_to(target, rivals::Stage::Space, wire::rivals_faction::SK_EMIGRATE, w);
}

static void send_homes_sync()
{
    if (!spaceext::is_host())
        return;
    net::Writer w;
    w.u8((uint8_t)OP_HOMES_SYNC);
    w.u8((uint8_t)std::min<size_t>(g_homes.homes.size(), 4));
    size_t n = 0;
    for (const auto& [pid, h] : g_homes.homes) {
        if (n++ >= 4)
            break;
        w.u8(pid);
        w.u32(h.star_id);
        w.u32(h.planet_id);
    }
    uint8_t noff = (uint8_t)std::min<size_t>(g_homes.offline_homes.size(), kMaxOfflineProtectedHomes);
    w.u8(noff);
    size_t m = 0;
    for (const auto& [plid, h] : g_homes.offline_homes) {
        if (m++ >= noff)
            break;
        w.u32(h.star_id);
        w.u32(h.planet_id);
    }
    rivals::broadcast_faction(rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

static void send_finale_summary()
{
    if (!spaceext::is_host() || !g_finale.awarded)
        return;
    net::Writer w;
    w.u8((uint8_t)OP_FINALE_SUMMARY);
    w.u8(g_finale.first_player);
    w.u8(g_finale.winner);
    write_i32(w, g_finale.bonus);
    for (int i = 0; i < rivals::kMaxPlayers; i++)
        write_i32(w, g_finale.totals[i]);
    rivals::broadcast_faction(rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

// ---- R5: Host planet picker & assignment ----
static bool host_pick_emigration_for(uint8_t guest_id, EmigrationRecord& out)
{
    void* sm = star_mgr();
    void* emp = player_empire();
    if (!sm || !readable(emp, 0xD4))
        return false;
    uint32_t orig_star_id = F<uint32_t>(emp, 0xB0);
    uint32_t orig_planet_id = F<uint32_t>(emp, 0xB4);
    if (!orig_star_id || orig_star_id == 0xFFFFFFFFu || !orig_planet_id || orig_planet_id == 0xFFFFFFFFu)
        return false;
    void* orig_star = spacecoop::star_record(orig_star_id);
    void* orig_rec = planet_record(orig_planet_id);
    if (!orig_star || !orig_rec)
        return false;

    HomeRef ref;
    ref.star_id = orig_star_id;
    ref.planet_id = orig_planet_id;
    ref.type = F<int32_t>(orig_rec, 0x28);
    ref.is_moon = (F<uint32_t>(orig_rec, 0x2C) & 0x4u) != 0;
    ref.atmo = F<float>(orig_rec, 0xB0);
    ref.temp = F<float>(orig_rec, 0xB4);
    ref.water = F<float>(orig_rec, 0xB8);
    ref.spice_id = readable(orig_rec, 0x19C) ? F<uint32_t>(orig_rec, 0x198) : kSpiceRed;
    if (ref.spice_id == 0u)
        ref.spice_id = kSpiceRed;
    float cx = 0.0f, cy = 0.0f;
    bool have_core = find_core_star_pos(cx, cy);
    float* hp = &F<float>(orig_star, 0x3C);
    if (have_core)
        ref.dist_to_core = std::sqrt((hp[0] - cx) * (hp[0] - cx) + (hp[1] - cy) * (hp[1] - cy));
    uint16_t orig_cities = count_cities_on(orig_rec, my_pol());
    ref.cities = orig_cities > 0 ? clamp_emig_cities(orig_cities) : kDefaultEmigCities;
    if (auto it = g_guest_civ_cities.find(guest_id); it != g_guest_civ_cities.end())
        ref.cities = clamp_emig_cities(it->second);

    std::set<uint32_t> reserved;
    reserved.insert(orig_star_id);
    for (const auto& [k, r] : g_emig_store.by_key)
        if (r.valid())
            reserved.insert(r.new_home_star);
    for (const auto& [pid, r] : g_emig_by_id)
        if (r.valid())
            reserved.insert(r.new_home_star);

    // Collect nearby unowned normal stars sorted by preferred distance band + Galactic Core radial parity (GD-48)
    float pref_d = preferred_emigration_distance(rivals::base_distance());
    struct StarCand {
        float sort_key;
        float dist;
        float dist_to_core;
        void* star;
    };
    std::vector<StarCand> stars;
    if (readable((uint8_t*)sm + 0xC8, 8)) {
        uint8_t* b = F<uint8_t*>(sm, 0xC8);
        uint8_t* e = F<uint8_t*>(sm, 0xCC);
        if (b && e > b && (e - b) % 20 == 0 && readable(b, (size_t)(e - b))) {
            for (uint8_t* sec = b; sec < e; sec += 20) {
                void** arr = *(void***)sec;
                void** end = *(void***)(sec + 4);
                if (!arr || end <= arr || !readable(arr, (size_t)((uint8_t*)end - (uint8_t*)arr)))
                    continue;
                for (void** it = arr; it < end && it - arr < 4096; it++) {
                    void* st = *it;
                    if (!readable(st, 0xB0))
                        continue;
                    uint32_t sid = F<uint32_t>(st, 0x70);
                    if (!sid || reserved.count(sid))
                        continue;
                    if (F<uint32_t>(st, 0x54) != 0xFFFFFFFFu)
                        continue;
                    if (F<uint32_t>(st, 0x5C) & 7u)
                        continue;
                    int32_t stype = F<int32_t>(st, 0x48);
                    // BUG-1788 (SPACE-11): StarType 4..16 are real single/binary stars (1=core, 2=black hole, 3=proto-disk).
                    if (stype < 4 || stype > 16)
                        continue;
                    float* p = &F<float>(st, 0x3C);
                    float dx = p[0] - hp[0], dy = p[1] - hp[1], dz = p[2] - hp[2];
                    float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (d < 0.5f || d > 180.0f)
                        continue;
                    float sc_core = have_core ? std::sqrt((p[0] - cx) * (p[0] - cx) + (p[1] - cy) * (p[1] - cy)) : 0.0f;
                    float sort_k = std::fabs(d - pref_d) +
                                   (have_core ? std::fabs(sc_core - ref.dist_to_core) * 2.0f : 0.0f);
                    stars.push_back({sort_k, d, sc_core, st});
                }
            }
        }
    }
    std::sort(stars.begin(), stars.end(), [](const StarCand& a, const StarCand& b) { return a.sort_key < b.sort_key; });

    // Inspect planets of up to 24 best-distance stars
    std::vector<CandidatePlanet> cands;
    size_t limit = std::min<size_t>(stars.size(), 24);
    for (size_t i = 0; i < limit; i++) {
        void* st = stars[i].star;
        uint32_t sid = F<uint32_t>(st, 0x70);
        int32_t stype = F<int32_t>(st, 0x48);
        std::string sname = str16((uint8_t*)st + 0x60);
        for (void* pr : planets_of(st)) {
            if (!readable(pr, 0x1A4))
                continue;
            CandidatePlanet cp;
            cp.star_id = sid;
            cp.planet_id = F<uint32_t>(pr, 0x184);
            cp.star_type = stype;
            cp.planet_type = F<int32_t>(pr, 0x28);
            cp.tech_level = F<int32_t>(pr, 0x194);
            cp.is_moon = (F<uint32_t>(pr, 0x2C) & 0x4u) != 0;
            cp.star_owned = F<uint32_t>(st, 0x54) != 0xFFFFFFFFu;
            cp.star_is_home = (F<uint32_t>(st, 0x5C) & 7u) != 0;
            cp.dist_from_host = stars[i].dist;
            cp.dist_to_core = stars[i].dist_to_core;
            cp.spice_id = F<uint32_t>(pr, 0x198);
            cp.atmo = F<float>(pr, 0xB0);
            cp.temp = F<float>(pr, 0xB4);
            cp.water = F<float>(pr, 0xB8);
            cp.star_name = sname;
            cp.planet_name = str16((uint8_t*)pr + 0x18);
            cands.push_back(std::move(cp));
        }
    }

    int idx = pick_emigration_planet(cands, ref, rivals::base_distance(), reserved);
    if (idx < 0)
        return false;
    const auto& pick = cands[(size_t)idx];
    out = EmigrationRecord{};
    out.player_id = guest_id;
    out.orig_home_star = orig_star_id;
    out.orig_home_planet = orig_planet_id;
    out.new_home_star = pick.star_id;
    out.new_home_planet = pick.planet_id;
    out.target_cities = ref.cities;
    out.old_planet_name = str16((uint8_t*)orig_rec + 0x18);
    if (out.old_planet_name.empty())
        out.old_planet_name = str16((uint8_t*)orig_star + 0x60);
    out.new_planet_name = !pick.planet_name.empty() ? pick.planet_name : pick.star_name;
    out.applied = false;
    return out.valid();
}

static void host_ensure_guest_emigrations()
{
    if (!spaceext::is_host() || !active() || !spaceext::connected())
        return;
    void* emp = player_empire();
    if (!readable(emp, 0xB8))
        return;
    uint32_t hs = F<uint32_t>(emp, 0xB0);
    uint32_t hp = F<uint32_t>(emp, 0xB4);
    if (!hs || hs == 0xFFFFFFFFu || !hp || hp == 0xFFFFFFFFu)
        return;
    g_homes.set(0, hs, hp);
    g_homes.sync_from_store(g_emig_store);

    for (const auto& p : spaceext::ctx().sess->players()) {
        if (p.id == 0 || !rivals::valid_player(p.id))
            continue;
        uint32_t ser = world::share_serial(p.id);
        auto sit_ser = g_peer_share_serial.find(p.id);
        if (sit_ser == g_peer_share_serial.end()) {
            g_peer_share_serial[p.id] = ser;
        } else if (sit_ser->second != ser) {
            sit_ser->second = ser;
            if (auto eit = g_emig_by_id.find(p.id); eit != g_emig_by_id.end())
                eit->second.applied = false;
        }
        std::string key = spaceext::kept_key(p.id);
        auto it = g_emig_by_id.find(p.id);
        if (it == g_emig_by_id.end()) {
            // Check persisted store first
            if (!key.empty()) {
                if (auto sit = g_emig_store.by_key.find(key); sit != g_emig_store.by_key.end() && sit->second.valid()) {
                    EmigrationRecord r = sit->second;
                    r.player_id = p.id;
                    r.applied = false;
                    g_emig_by_id[p.id] = r;
                    it = g_emig_by_id.find(p.id);
                }
            }
        }
        if (it == g_emig_by_id.end()) {
            EmigrationRecord r;
            if (host_pick_emigration_for(p.id, r)) {
                g_emig_by_id[p.id] = r;
                if (!key.empty())
                    g_emig_store.by_key[key] = r;
                g_homes.set(p.id, r.new_home_star, r.new_home_planet);
                send_emig_msg(255, EMIG_ASSIGN, r);
                send_homes_sync();
                if (H && M)
                    H->log(M, SK_INFO, "space_rivals: assigned guest %u emigration -> star %u planet %08X '%s' (%u cities)",
                           p.id, r.new_home_star, r.new_home_planet, r.new_planet_name.c_str(), r.target_cities);
            }
        } else {
            g_homes.set(p.id, it->second.new_home_star, it->second.new_home_planet);
            if (!it->second.applied)
                send_emig_msg(p.id, EMIG_ASSIGN, it->second);
        }
    }
}

static void run_host_sync(void* data)
{
    // planets_of can generate records through RequirePlanetsForStar. Only do that outside Present.
    bool broadcast = false;
    if (!static_cast<HostEmigrationSync*>(data)->take(spaceext::world_epoch(), broadcast) ||
        !spaceext::connected() || !spaceext::is_host() || !active())
        return;
    host_ensure_guest_emigrations();
    if (broadcast)
        send_homes_sync();
}

// ---- R5: Guest applies its emigrated homeworld (runs outside frame) ----
static int popcount8_sr(uint8_t v)
{
    int n = 0;
    for (; v; v &= (uint8_t)(v - 1))
        n++;
    return n;
}

static void recompute_civ_city_totals(void* civ)
{
    if (!readable(civ, 0x48))
        return;
    int turrets = 0, buildings = 0;
    for (void* c : ptr_vec((uint8_t*)civ + 0x3C, 64)) {
        if (!readable(c, 0x2C))
            continue;
        int t = popcount8_sr(F<uint8_t>(c, 0x28));
        turrets += t;
        buildings += std::max(0, F<int32_t>(c, 0x24) - t);
    }
    F<int32_t>(civ, 0x20) = turrets;
    F<int32_t>(civ, 0x24) = buildings;
}

static void sanitize_city_pose(void* c, size_t idx)
{
    if (!readable(c, 0x20))
        return;
    float x = F<float>(c, 0x00), y = F<float>(c, 0x04), z = F<float>(c, 0x08);
    bool bad_pos = !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || (x * x + y * y + z * z < 1.0f);
    if (bad_pos) {
        // FillPlanetDataForTechLevel on unvisited planets leaves cCityData::pos at (0,0,0), which causes
        // 0/0 NaN cube-map projection faults at PlanetRecord_EcoLevel+0x858 (0x00BBD808) on landing (BUG-1555).
        float angle = (float)idx * 2.0943951f; // ~120 deg spacing
        float lat = (idx % 2 == 0) ? 0.35f : -0.35f;
        float rad = 160.0f;
        x = rad * std::cos(lat) * std::cos(angle);
        y = rad * std::cos(lat) * std::sin(angle);
        z = rad * std::sin(lat);
        F<float>(c, 0x00) = x;
        F<float>(c, 0x04) = y;
        F<float>(c, 0x08) = z;
    }
    float qx = F<float>(c, 0x0C), qy = F<float>(c, 0x10), qz = F<float>(c, 0x14), qw = F<float>(c, 0x18);
    if (g_city_orient_fix) {
        // BUG-1582: align city local +Z to outward radial surface normal so cities never tilt onto their sides.
        if (bad_pos || !city_quat_upright(x, y, z, qx, qy, qz, qw)) {
            float q[4];
            city_surface_quat(x, y, z, q);
            F<float>(c, 0x0C) = q[0];
            F<float>(c, 0x10) = q[1];
            F<float>(c, 0x14) = q[2];
            F<float>(c, 0x18) = q[3];
        }
    } else {
        float qn = qx * qx + qy * qy + qz * qz + qw * qw;
        if (!std::isfinite(qn) || qn < 0.01f) {
            F<float>(c, 0x0C) = 0.0f;
            F<float>(c, 0x10) = 0.0f;
            F<float>(c, 0x14) = 0.0f;
            F<float>(c, 0x18) = 1.0f;
        }
    }
}

static void sanitize_planet_city_poses(void* rec)
{
    // BUG-1732: never skip on !g_city_orient_fix so sanitize_city_pose()'s BUG-1555 (0,0,0) NaN-crash fallback still runs.
    if (!readable(rec, 0x188) ||
        (context() == 0 && active_planet_id() == F<uint32_t>(rec, 0x184)))
        return;
    for (void* civ : ptr_vec((uint8_t*)rec + 0x15C, 32)) {
        if (!readable(civ, 0x48))
            continue;
        auto cities = ptr_vec((uint8_t*)civ + 0x3C, 64);
        for (size_t i = 0; i < cities.size(); i++)
            sanitize_city_pose(cities[i], i);
    }
}

void sanitize_planet_cities(void* planet_record)
{
    sanitize_planet_city_poses(planet_record);
}

static void ensure_city_count(void* rec, uint32_t pol, uint16_t want)
{
    if (!readable(rec, 0x188) || (context() == 0 && active_planet_id() == F<uint32_t>(rec, 0x184)))
        return; // never mutate cCivData while live cCity objects point to its cCityData entries
    void* civ = my_civ_on(rec, pol);
    if (!civ)
        return;
    want = clamp_emig_cities((int)want);
    auto cities = ptr_vec((uint8_t*)civ + 0x3C, 64);
    for (size_t i = 0; i < cities.size() && i < want; i++)
        sanitize_city_pose(cities[i], i);
    if (cities.size() > want) {
        // P2-11: cCityData (0xC4, no vtable) owns heap EASTL vectors (+0x7C/+0x90/+0xA4) and string16s
        // (+0x40/+0x50); destroy and free truncated tail entries via spaceallies::free_city_data before
        // nulling slots and shrinking civ+0x40.
        void** b = F<void**>(civ, 0x3C);
        void** e = F<void**>(civ, 0x40);
        if (b && e > b && (size_t)(e - b) == cities.size()) {
            size_t kept = spaceallies::shrink_city_ptrs(b, cities.size(), want, spaceallies::free_city_data);
            F<void**>(civ, 0x40) = b + kept;
            recompute_civ_city_totals(civ);
        }
        return;
    }
    if (cities.size() == want || !a_GameAlloc || !a_CityName || !a_CityCtor || !a_AddCityData)
        return;
    void* tmpl = cities.empty() ? nullptr : cities[0];
    for (size_t i = cities.size(); i < want; i++) {
        void* mem = cdecl_call<void*>(a_GameAlloc, 0xC4u, (void*)a_CityName, 0, 0, 0, 0);
        if (!mem)
            break;
        void* c = thiscall<void*>(a_CityCtor, mem);
        if (!readable(c, 0xC4))
            break;
        // Distribute cities evenly around the planet sphere
        float angle = (float)i * 2.0943951f; // ~120 deg spacing
        float lat = (i % 2 == 0) ? 0.35f : -0.35f;
        float rad = 160.0f;
        float cx = rad * std::cos(lat) * std::cos(angle);
        float cy = rad * std::cos(lat) * std::sin(angle);
        float cz = rad * std::sin(lat);
        F<float>(c, 0x00) = cx;
        F<float>(c, 0x04) = cy;
        F<float>(c, 0x08) = cz;
        if (g_city_orient_fix) {
            float q[4];
            city_surface_quat(cx, cy, cz, q);
            F<float>(c, 0x0C) = q[0];
            F<float>(c, 0x10) = q[1];
            F<float>(c, 0x14) = q[2];
            F<float>(c, 0x18) = q[3];
        } else {
            F<float>(c, 0x0C) = 0.0f;
            F<float>(c, 0x10) = 0.0f;
            F<float>(c, 0x14) = 0.0f;
            F<float>(c, 0x18) = 1.0f;
        }
        F<int32_t>(c, 0x20) = tmpl && readable(tmpl, 0x38) ? std::max(4, F<int32_t>(tmpl, 0x20)) : 8;
        F<int32_t>(c, 0x24) = tmpl && readable(tmpl, 0x38) ? std::max(1, F<int32_t>(tmpl, 0x24)) : 4;
        F<int32_t>(c, 0x2C) = tmpl && readable(tmpl, 0x38) ? std::max(60, F<int32_t>(tmpl, 0x2C)) : 120;
        F<float>(c, 0x30) = 5.0f;
        F<uint32_t>(c, 0xB8) = tmpl && readable(tmpl, 0xBC) ? F<uint32_t>(tmpl, 0xB8) : 0x280852F1u;
        thiscall<void>(a_AddCityData, civ, c);
    }
}

// ---- BUG-1582: Emigrated guest Space tutorial / starter drives / Colony Pack unlock ----
struct ToolKey3 {
    uint32_t v[3] = {0, 0, 0};
};

static ToolKey3 sr_tool_key_for(void* inv, uint32_t hash)
{
    ToolKey3 tk{{hash, 0u, 0u}};
    if (!readable(inv, 0x10))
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

static bool sr_has_tool(void* inv, uint32_t hash)
{
    if (!readable(inv, 0x10))
        return false;
    ToolKey3 tk = sr_tool_key_for(inv, hash);
    return vcall<bool>(inv, 0x74 / 4, tk.v);
}

template <class Pred>
static bool sr_has_tool_matching(void* inv, Pred pred)
{
    if (!readable(inv, 0x10))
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

// Verified EP1 VA (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init()):
// cSPSimulatorPlayerUFO::CalcMaxTravelDistance = 0x00FFC580 (thiscall void(cSPSimulatorPlayerUFO*), plain ret;
// prologue 56 57 8B F9 E8 E7 64 00 00 85 C0; refreshes raw Interstellar Drive pointer mHandler at [this+0x1C]).
constexpr uintptr_t kEP1_PlayerUFO_CalcMaxTravelDistance = 0x00FFC580u;

static bool sr_grant_tool(void* inv, uint32_t hash)
{
    if (!readable(inv, 0x10) || !a_AddItemByKey)
        return false;
    ToolKey3 tk = sr_tool_key_for(inv, hash);
    if (vcall<bool>(inv, 0x74 / 4, tk.v))
        return false;
    thiscall<void>(a_AddItemByKey, inv, tk.v);
    if (spacelogic::is_interstellar_tool(hash)) {
        void* ufo_mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
        if (readable(ufo_mgr, 0x20)) {
            F<void*>(ufo_mgr, 0x1C) = nullptr;
            if (a_CalcMaxTravelDistance)
                thiscall<void>(a_CalcMaxTravelDistance, ufo_mgr);
        }
    }
    return vcall<bool>(inv, 0x74 / 4, tk.v);
}

static void apply_emig_unlocks()
{
    if (!g_emig_unlock_fix || !active() || spaceext::is_host() || !g_emig_sm.home_created || own_world::space_other())
        return;
    void* emp = player_empire();
    uint32_t epoch = spaceext::world_epoch();
    if (!readable(emp, 0xB8) || !g_emig_sm.can_unlock(epoch, g_my_emig, F<uint32_t>(emp, 0xB4)))
        return;
    uint8_t* mm = a_MissionMgr ? cdecl_call<uint8_t*>(a_MissionMgr) : nullptr;
    if (!readable(mm, 0x20))
        mm = nullptr;
    void* sg = a_SpaceGame ? cdecl_call<void*>(a_SpaceGame) : nullptr;
    void* inv = readable(sg, 0x44) ? F<void*>(sg, 0x40) : nullptr;
    if (!readable(inv, 0x10))
        inv = nullptr;

    bool first_comm = mm && mm[0x16] != 0;
    bool flight_school = mm && mm[0x17] != 0;
    bool mission201 = mm && mm[0x18] != 0;
    bool has_interplanetary = inv && sr_has_tool(inv, spacelogic::kToolInterplanetaryDrive);
    bool has_interstellar = inv && sr_has_tool_matching(inv, spacelogic::is_interstellar_tool);
    bool has_scan = inv && sr_has_tool(inv, spacelogic::kToolScan);
    bool has_laser = inv && sr_has_tool_matching(inv, spacelogic::is_laser_tool);
    bool has_abduct = inv && sr_has_tool(inv, spacelogic::kToolAbduct);
    bool has_drop_cargo = inv && sr_has_tool(inv, spacelogic::kToolDropCargo);
    bool has_health = inv && sr_has_tool_matching(inv, spacelogic::is_health_tool);
    bool has_energy = inv && sr_has_tool_matching(inv, spacelogic::is_energy_tool);
    bool has_colony = inv && sr_has_tool(inv, kToolPlaceColony);

    EmigUnlockPlan plan = emigration_unlock_plan(
        g_emig_unlock_fix, active(), spaceext::is_host(), g_emig_sm.home_created, spaceext::hold_grants(),
        mm != nullptr, inv != nullptr, first_comm, flight_school, mission201, has_interplanetary, has_interstellar,
        has_scan, has_laser, has_abduct, has_drop_cargo, has_health, has_energy, has_colony,
        g_my_emig.colony_pack_granted || g_emig_colony_pack_epoch == epoch);
    if (!plan.any()) {
        if (mm && inv && !spaceext::hold_grants())
            g_emig_unlock_epoch = epoch;
        return;
    }

    uint32_t applied = 0;
    if (mm) {
        if (plan.set_first_comm) {
            mm[0x16] = 1;
            applied++;
        }
        if (plan.set_flight_school) {
            if (a_SetFlightSchool)
                thiscall<void>(a_SetFlightSchool, mm, (uint32_t)1);
            else
                mm[0x17] = 1;
            // Pass 2 (#302 #13): Populate mTutorialMissionStates (+0x5C) for Flight101.
            if (a_MarkMissionCompleted)
                thiscall<void>(a_MarkMissionCompleted, mm, kMissionFlight101);
            applied++;
        }
        if (plan.set_mission201) {
            if (a_SetMission201)
                thiscall<void>(a_SetMission201, mm, (uint32_t)1);
            else
                mm[0x18] = 1;
            // Pass 2 (#302 #13): Populate mTutorialMissionStates (+0x5C) for Story201.
            if (a_MarkMissionCompleted)
                thiscall<void>(a_MarkMissionCompleted, mm, kMissionStory201);
            applied++;
        }
    }
    if (inv && !spaceext::hold_grants()) {
        if (plan.grant_interplanetary && sr_grant_tool(inv, spacelogic::kToolInterplanetaryDrive))
            applied++;
        if (plan.grant_interstellar && sr_grant_tool(inv, spacelogic::kToolInterstellarDrive))
            applied++;
        if (plan.grant_scan && sr_grant_tool(inv, spacelogic::kToolScan))
            applied++;
        if (plan.grant_laser && sr_grant_tool(inv, spacelogic::kToolLaser1))
            applied++;
        if (plan.grant_abduct && sr_grant_tool(inv, spacelogic::kToolAbduct))
            applied++;
        if (plan.grant_drop_cargo && sr_grant_tool(inv, spacelogic::kToolDropCargo))
            applied++;
        if (plan.grant_health && sr_grant_tool(inv, spacelogic::kToolHealth1))
            applied++;
        if (plan.grant_energy && sr_grant_tool(inv, spacelogic::kToolEnergy1))
            applied++;
        if (plan.grant_place_colony && sr_grant_tool(inv, kToolPlaceColony)) {
            g_emig_colony_pack_epoch = epoch;
            if (!g_my_emig.colony_pack_granted) {
                g_my_emig.colony_pack_granted = true;
                send_emig_msg(0, EMIG_ACK, g_my_emig);
            }
            applied++;
        } else if (has_colony) {
            g_emig_colony_pack_epoch = epoch;
            if (!g_my_emig.colony_pack_granted) {
                g_my_emig.colony_pack_granted = true;
                send_emig_msg(0, EMIG_ACK, g_my_emig);
            }
        }
        if (mm)
            g_emig_unlock_epoch = epoch;
    }
    if (applied > 0) {
        g_emig_unlocks_applied += applied;
        if (H && M)
            H->log(M, SK_INFO,
                   "space_rivals: unlocked emigrated guest travel/starter kit (+%u items, colony_pack=%d, BUG-1582)",
                   applied, (int)(g_emig_colony_pack_epoch == epoch));
    }
}

static void apply_emig_unlocks_task(void*)
{
    g_emig_unlock_pending = false;
    apply_emig_unlocks();
}

// ---- BUG-1582: Sweep leftover Civ Rivals vehicles & unify rival Civ cities on Host's homeworld ----
static void host_cleanup_homeworld_civ_leftovers_task(void*)
{
    g_home_cleanup_pending = false;
    if (!g_home_cleanup_fix || !active() || !spaceext::is_host() || world::cinematic_playing())
        return;
    if (context() != 0)
        return;
    void* emp = player_empire();
    if (!readable(emp, 0xB8))
        return;
    uint32_t hp = F<uint32_t>(emp, 0xB4);
    uint32_t ap = active_planet_id();
    if (!hp || hp == 0xFFFFFFFFu || ap != hp)
        return;
    uint32_t mp = my_pol();
    if (!mp || mp == 0xFFFFFFFFu)
        return;
    void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
    if (!nm)
        return;

    uint32_t veh_removed = 0;
    if (a_GetAllVehicles && (a_VehicleRemove || a_DestroyInstance)) {
        void* vvec = thiscall<void*>(a_GetAllVehicles, nm);
        auto vehs = ptr_vec(vvec, 256);
        for (void* v : vehs) {
            if (!readable(v, 0x34))
                continue;
            uint32_t vp = F<uint32_t>(v, 0x30);
            if (!should_cleanup_civ_vehicle(vp, mp))
                continue;
            if (a_VehicleRemove)
                thiscall<void>(a_VehicleRemove, v, (uint32_t)0);
            else if (a_DestroyInstance)
                thiscall<void>(a_DestroyInstance, nm, v);
            veh_removed++;
        }
    }

    uint32_t cities_unified = 0;
    // cCity::ChangeOwner (0x00BE8A20) unconditionally dereferences oldCiv = [city+0x590] and
    // newCiv = GetCivilizationByPoliticalID(nm, mp) inside cCivilization::AddCity.
    void* host_civ = a_CivByPol ? thiscall<void*>(a_CivByPol, nm, mp) : nullptr;
    if (a_GetAllCities && a_CityChangeOwner && host_civ) {
        callguard::Hold guard(g_emigrating_guard);
        void* cvec = thiscall<void*>(a_GetAllCities, nm);
        auto cities = ptr_vec(cvec, 64);
        for (void* c : cities) {
            if (!readable(c, 0x594))
                continue;
            uint32_t cp = F<uint32_t>(c, 0x30);
            if (!should_unify_civ_city(cp, mp))
                continue;
            if (!F<void*>(c, 0x590))
                continue;
            // Set city+0x2E2 so ChangeOwner (0x00BE8E72) runs City_SetPartsOwner (0x00BE4C80)
            // and switches buildings and turrets away from the rival polity.
            F<uint8_t>(c, 0x2E2) = 1;
            thiscall<void>(a_CityChangeOwner, c, mp, 0, 0);
            if (a_CitySetPlayerOwned)
                thiscall<void>(a_CitySetPlayerOwned, c, (uint32_t)1);
            cities_unified++;
        }
    }

    // Ensure homeworld cPlanetRecord has a host cCivData without creating duplicate pol == mp entries.
    // In Space mode, ChangeOwner (0x00BE8AAB -> 0x00BD9130) already moves cCityData into the host cCivData,
    // leaving emptied foreign entries behind; overwriting those with mp would duplicate pol == mp.
    if (void* rec = planet_record(hp); readable(rec, 0x168)) {
        auto civs = ptr_vec((uint8_t*)rec + 0x15C, 32);
        bool has_host_civ_data = false;
        void* adopt_cand = nullptr;
        size_t adopt_cities = 0;
        for (void* cd : civs) {
            if (!readable(cd, 0x48))
                continue;
            uint32_t cd_pol = F<uint32_t>(cd, 0x14);
            if (cd_pol == mp) {
                has_host_civ_data = true;
                break;
            }
            if (should_unify_civ_city(cd_pol, mp)) {
                size_t nc = ptr_vec((uint8_t*)cd + 0x3C, 64).size();
                if (nc > 0 && (!adopt_cand || nc > adopt_cities)) {
                    adopt_cand = cd;
                    adopt_cities = nc;
                }
            }
        }
        if (!has_host_civ_data && adopt_cand)
            F<uint32_t>(adopt_cand, 0x14) = mp;
    }

    g_civ_vehicles_swept += veh_removed;
    g_civ_cities_unified += cities_unified;
    double now = now_s();
    if (veh_removed || cities_unified) {
        if (H && M)
            H->log(M, SK_INFO,
                   "space_rivals: cleaned up host homeworld Civ leftovers (vehicles_removed=%u cities_unified=%u, BUG-1582)",
                   veh_removed, cities_unified);
    } else if (g_home_cleanup_start > 0.0 && now - g_home_cleanup_start >= 4.0) {
        g_home_cleanup_done = true;
    }
}

static void rebuild_near_stars()
{
    if (!a_NearRebuild || !a_NearVt || !a_SpaceGame || !spaceext::in_space())
        return;
    void* sg = cdecl_call<void*>(a_SpaceGame);
    void* ns = readable(sg, 0x34) ? F<void*>(sg, 0x30) : nullptr;
    if (readable(ns, 0x84) && F<uintptr_t>(ns, 0) == a_NearVt)
        thiscall<void>(a_NearRebuild, ns);
}

// Pass 2 (#320 #8c, Guardrail #6): Match vanilla RemoveColony (EP1 0x00C3444D..0x00C3446C) by
// resetting cEmpire::mWeaponryLevel (+0xD8 = -1) and broadcasting 0x055BD8F7 via IMessageManager.
// NEVER touch [sg+0x188]+0x48 (lives on cAppModeSpace, not cSimulatorSpaceGame).
static void notify_colony_removed(void* emp)
{
    if (emp && readable(emp, 0xDC))
        F<int32_t>(emp, 0xD8) = -1;
    if (a_MsgMgrGet) {
        if (void* mm = cdecl_call<void*>(a_MsgMgrGet))
            skg::vcall<void>(mm, 0x14 / 4, kMsgColonyRemoved, (void*)nullptr, (void*)nullptr);
    }
}

static bool relinquish_host_home_now()
{
    if (!g_my_emig.valid() || !g_my_emig.orig_home_star || !g_my_emig.orig_home_planet)
        return true; // nothing to relinquish
    void* emp = player_empire();
    void* orig_star = spacecoop::star_record(g_my_emig.orig_home_star);
    void* orig_rec = planet_record(g_my_emig.orig_home_planet);
    if (!emp || !orig_star || !orig_rec)
        return false;
    auto owned_stars = ptr_vec((uint8_t*)emp + 0x88, 1024);
    uint32_t act_pl = (context() == 0) ? active_planet_id() : 0;
    uint32_t act_st = act_pl ? (act_pl & 0xFFFFFFu) : 0;
    if (act_pl && act_st != g_my_emig.new_home_star) {
        if (act_pl == g_my_emig.orig_home_planet)
            return false; // deferred until liftoff off host's planet surface
        for (void* st : owned_stars)
            if (readable(st, 0x74) && F<uint32_t>(st, 0x70) == act_st)
                return false; // deferred until liftoff off host's colony surface
    }
    callguard::Hold emig_guard(g_emigrating_guard);
    // SP-06: relinquish all inherited host stars/colonies in emp+0x88 except g_my_emig.new_home_star
    // (not just orig_home_star) so late-joining/reconnecting guests never keep free copies of host colonies.
    const uint32_t me = my_pol();
    if (me == 0xFFFFFFFFu)
        return false;
    auto inherited = [me](void* st) {
        if (!readable(st, 0x74))
            return false;
        const uint32_t owner = F<uint32_t>(st, 0x54);
        return g_emig_sm.can_relinquish_star(F<uint32_t>(st, 0x70), g_my_emig.new_home_star, owner, me,
                                             spaceext::allies_mirror_pol(owner));
    };
    std::vector<void*> to_relinquish;
    bool have_orig = false;
    for (void* st : owned_stars) {
        if (!inherited(st))
            continue;
        if (st == orig_star)
            have_orig = true;
        to_relinquish.push_back(st);
    }
    if (!have_orig && inherited(orig_star))
        to_relinquish.push_back(orig_star);

    uint32_t extra_relinquished = 0;
    for (void* st : to_relinquish) {
        if (!inherited(st))
            continue;
        erase_from_vec((uint8_t*)emp + 0x88, st);
        F<uint32_t>(st, 0x54) = 0xFFFFFFFFu;
        F<uint32_t>(st, 0x5C) &= ~0x7u;
        for (void* pr : planets_of(st)) {
            if (!readable(pr, 0x198))
                continue;
            bool is_tech5 = F<uint32_t>(pr, 0x194) == 5u;
            if (pr == orig_rec || is_tech5)
                remove_colony_from_spd(pr);
            if (g_relinquish_clean_fix && is_tech5) {
                // BUG-1567 / BUG-1625 / BUG-1626: lower tech 5 -> 1 directly without calling
                // cPlanetRecord_SetTechLevel(1), preserving cCivData needed by space_allies' keep_host_home path,
                // and record every relinquished host colony planet ID so space_allies re-stamps civ[0] on all of them.
                // Never call cPlanet::SetPoliticalID(0xFFFFFFFFu): it invokes ConvertPlanetOwner (0x00C73940) which
                // zeroes star+0x54 (breaking sibling tech-5 planets) and civ[0]+0x14 (causing LeavePlanet null empire).
                F<uint32_t>(pr, 0x194) = kRelinquishedTechLevel;
                uint32_t pid_rel = F<uint32_t>(pr, 0x184);
                if (pid_rel != 0)
                    g_relinquished_host_planets.insert(pid_rel);
            }
            if (pr == orig_rec || is_tech5)
                sanitize_planet_city_poses(pr);
        }
        if (g_relinquish_clean_fix && F<uint32_t>(st, 0x4C) == 5u)
            F<uint32_t>(st, 0x4C) = kRelinquishedTechLevel;
        if (st != orig_star)
            extra_relinquished++;
    }
    if (g_relinquish_clean_fix)
        rebuild_near_stars();
    notify_colony_removed(emp);
    g_relinquished_host_home_star = g_my_emig.orig_home_star;
    g_relinquished_host_home_planet = g_my_emig.orig_home_planet;
    if (g_relinquished_host_home_planet != 0)
        g_relinquished_host_planets.insert(g_relinquished_host_home_planet);
    g_homes.set(0, g_my_emig.orig_home_star, g_my_emig.orig_home_planet);
    g_emig_sm.host_relinquished = true;
    if (H && M)
        H->log(M, SK_INFO,
               "space_rivals: guest relinquished host home star %u planet %08X (+%u extra stars) for rival mirror (clean=%d star_tech=%u planet_tech=%u)",
               g_my_emig.orig_home_star, g_my_emig.orig_home_planet, extra_relinquished, (int)g_relinquish_clean_fix,
               readable(orig_star, 0x50) ? F<uint32_t>(orig_star, 0x4C) : 0u,
               readable(orig_rec, 0x198) ? F<uint32_t>(orig_rec, 0x194) : 0u);
    return true;
}

// BUG-1618 (GitHub #225): unlock guest starter drive before teleporting away from host star, verify
// travel_to_star/teleport_in_galaxy succeeded (and actually moved off orig_home_star), and retry on refusal.
static bool g_emig_teleport_verify_fix = true;
COOP_FIX("rivals.space_emig_teleport_verify", "BUG-1618", g_emig_teleport_verify_fix,
         "space rivals: unlock starter drive before guest emigration jump and retry if the jump is refused");
static double g_emig_teleport_retry_at = 0.0;
static unsigned g_emig_teleport_retries = 0;

static bool sr_has_interstellar_drive()
{
    void* sg = a_SpaceGame ? cdecl_call<void*>(a_SpaceGame) : nullptr;
    void* inv = readable(sg, 0x44) ? F<void*>(sg, 0x40) : nullptr;
    return readable(inv, 0x10) && sr_has_tool_matching(inv, spacelogic::is_interstellar_tool);
}

static void teleport_to_new_home_now()
{
    if (!g_my_emig.valid() || !g_emig_sm.home_created || !g_emig_sm.host_relinquished || g_emig_sm.teleported)
        return;
    uint32_t act_sid = active_star_id();
    int ctx = context();
    if (act_sid == g_my_emig.orig_home_star) {
        if (ctx == 0)
            return; // still landed; retry after liftoff
        // SP-08: defer jump while cinematics play, cargo restore holds grants, or Interstellar Drive is not yet present.
        if (should_defer_emig_teleport(g_emig_teleport_verify_fix, world::cinematic_playing(),
                                       spaceext::hold_grants(), sr_has_interstellar_drive())) {
            g_emig_teleport_retry_at = now_s() + 0.5;
            return;
        }
        std::string err = (ctx == 2) ? spacecoop::teleport_in_galaxy(g_my_emig.new_home_star)
                                     : spacecoop::travel_to_star(g_my_emig.new_home_star);
        uint32_t after_sid = active_star_id();
        bool arrived = err.empty() && (after_sid == g_my_emig.new_home_star ||
                                       (ctx == 2 && after_sid != g_my_emig.orig_home_star));
        if (g_emig_teleport_verify_fix && !arrived) {
            g_emig_teleport_retries++;
            g_emig_teleport_retry_at = now_s() + 0.5;
            if (H && M && (g_emig_teleport_retries <= 5 || (g_emig_teleport_retries % 10) == 0))
                H->log(M, SK_WARN,
                       "space_rivals: guest jump from host star %u to emigrated home star %u deferred (%s, after=%u ctx=%d, retry #%u, BUG-1618)",
                       g_my_emig.orig_home_star, g_my_emig.new_home_star,
                       err.empty() ? "star unchanged" : err.c_str(), after_sid, ctx, g_emig_teleport_retries);
            return;
        }
        g_emig_sm.teleported = true;
        g_emig_teleport_retry_at = 0.0;
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: guest jumped from host star %u to emigrated home star %u (ctx=%d, after=%u)",
                   g_my_emig.orig_home_star, g_my_emig.new_home_star, ctx, after_sid);
    } else if (act_sid != 0) {
        g_emig_sm.teleported = true;
        g_emig_teleport_retry_at = 0.0;
    }
}

// Base-game Spore_Content.package flora instances (type 0x438F6347 flr, group 0x40666200),
// always validated at runtime via PlantCargo_Template before use.
static constexpr uint32_t kEmigBuiltinFlora[] = {
    0xD1B4BB56u, 0x8C9D0727u, 0xD78EBF78u, 0x8875AEC7u, 0xAB5B03F9u, 0x213B3D94u,
    0x995AE743u, 0x9E557DD8u, 0x202082C8u, 0x829AB8F3u, 0xF68A9A20u, 0x560AD6FDu,
    0x380AA723u, 0x122B9E41u, 0x77BE0B54u, 0xFD947988u, 0xFD05797Bu, 0xF8C6768Au,
};
static constexpr uint32_t kFloraType = 0x438F6347u, kFloraGroup = 0x40666200u;

static bool emig_key_vec_bounds(void* rec, uintptr_t off, uint32_t*& b, uint32_t*& e)
{
    if (!readable((uint8_t*)rec + off, 12))
        return false;
    b = F<uint32_t*>(rec, off);
    e = F<uint32_t*>(rec, off + 4);
    if (!b || !e)
        return b == e;
    size_t n = (size_t)((uint8_t*)e - (uint8_t*)b);
    return e >= b && n % 12 == 0 && n / 12 <= 64 && readable(b, n ? n : 1);
}

static bool emig_plant_known(const uint32_t k[3], uint32_t* out_class = nullptr)
{
    if (!(k[0] | k[1] | k[2]) || !a_PlantMgr || !a_PlantFind)
        return false;
    void* mgr = cdecl_call<void*>(a_PlantMgr);
    if (!mgr)
        return false;
    gamefixes::PlantProbeGuard pg; // BUG-1820: explicit existence check must observe true nullptr
    void* tpl = thiscall<void*>(a_PlantFind, mgr, k);
    if (!tpl)
        return false;
    if (out_class)
        *out_class = a_PlantClass ? thiscall<uint32_t>(a_PlantClass, tpl) : 0u;
    return true;
}

static bool emig_set_key_vec(void* rec, uintptr_t off, const std::vector<std::array<uint32_t, 3>>& want)
{
    uint32_t *b = nullptr, *e = nullptr;
    if (!a_KeyVecInsert || !emig_key_vec_bounds(rec, off, b, e) || IsBadWritePtr((uint8_t*)rec + off, 12))
        return false;
    uint8_t* v = (uint8_t*)rec + off;
    F<uint32_t*>(v, 4) = b; // end = begin
    for (const auto& k : want) {
        uint32_t* end = F<uint32_t*>(v, 4);
        uint32_t* cap = F<uint32_t*>(v, 8);
        if (end && end < cap) {
            memcpy(end, k.data(), 12);
            F<uint32_t*>(v, 4) = end + 3;
        } else {
            thiscall<void>(a_KeyVecInsert, v, end, k.data());
        }
    }
    return true;
}

// B9b: FillPlanetDataForTechLevel(rec, 5) only creates cCivData + cCityData and leaves cPlanetRecord +0xBC
// (plants) and +0xD0 (animals) empty when the emigrated homeworld candidate started at T0/low T-score.
// Copy known flora (and fauna if empty) from the original homeworld, falling back to verified base-game flora.
static void ensure_emigrated_eco(void* new_rec, uint32_t orig_home_planet)
{
    if (!new_rec || !a_KeyVecInsert)
        return;
    uint32_t *pb = nullptr, *pe = nullptr;
    if (!emig_key_vec_bounds(new_rec, 0xBC, pb, pe))
        return;
    std::vector<std::array<uint32_t, 3>> plants;
    auto has_key = [](const std::vector<std::array<uint32_t, 3>>& v, const uint32_t k[3]) {
        for (const auto& x : v)
            if (x[0] == k[0] && x[1] == k[1] && x[2] == k[2])
                return true;
        return false;
    };
    bool can_verify_plant = a_PlantMgr && a_PlantFind;
    auto plant_ok = [&](const uint32_t k[3]) {
        return (k[0] | k[1] | k[2]) != 0 && (!can_verify_plant || emig_plant_known(k));
    };
    size_t existing_total = (pb && pe > pb) ? (size_t)((pe - pb) / 3) : 0;
    for (uint32_t* k = pb; k && k < pe; k += 3) {
        if (plant_ok(k) && !has_key(plants, k))
            plants.push_back({k[0], k[1], k[2]});
    }
    bool need_plants = plants.size() < 3 || plants.size() < existing_total;
    if (need_plants) {
        void* orig_rec = planet_record(orig_home_planet);
        uint32_t *ob = nullptr, *oe = nullptr;
        if (orig_rec && orig_rec != new_rec && emig_key_vec_bounds(orig_rec, 0xBC, ob, oe)) {
            for (uint32_t* k = ob; k && k < oe && plants.size() < 9; k += 3)
                if (plant_ok(k) && !has_key(plants, k))
                    plants.push_back({k[0], k[1], k[2]});
        }
        // Fallback to verified built-in base-game flora covering all 3 food-web size classes.
        // Require verified PlantCargo symbols before injecting fallback keys.
        if (plants.size() < 3 && can_verify_plant) {
            static constexpr uint32_t kClasses[3] = {0x3A8BE428u, 0x029C388Au, 0x6D60A1CCu};
            for (uint32_t want_cls : kClasses) {
                if (plants.size() >= 9)
                    break;
                for (uint32_t inst : kEmigBuiltinFlora) {
                    uint32_t k[3] = {inst, kFloraType, kFloraGroup};
                    uint32_t cls = 0;
                    if (!has_key(plants, k) && emig_plant_known(k, &cls) && (cls == want_cls || cls == 0)) {
                        plants.push_back({k[0], k[1], k[2]});
                        break;
                    }
                }
            }
            for (uint32_t inst : kEmigBuiltinFlora) {
                if (plants.size() >= 3)
                    break;
                uint32_t k[3] = {inst, kFloraType, kFloraGroup};
                if (!has_key(plants, k) && emig_plant_known(k))
                    plants.push_back({k[0], k[1], k[2]});
            }
        }
        if (!plants.empty() && emig_set_key_vec(new_rec, 0xBC, plants) && H && M)
            H->log(M, SK_INFO, "space_rivals: populated %zu plant species on emigrated homeworld %08X (had %zu)",
                   plants.size(), F<uint32_t>(new_rec, 0x184), existing_total);
    }

    // Also copy animals (+0xD0) from the original homeworld if the emigrated T3 homeworld has none.
    uint32_t *ab = nullptr, *ae = nullptr;
    if (emig_key_vec_bounds(new_rec, 0xD0, ab, ae) && ab == ae) {
        void* orig_rec = planet_record(orig_home_planet);
        uint32_t *ob = nullptr, *oe = nullptr;
        if (orig_rec && orig_rec != new_rec && emig_key_vec_bounds(orig_rec, 0xD0, ob, oe) && ob && oe > ob) {
            std::vector<std::array<uint32_t, 3>> animals;
            for (uint32_t* k = ob; k && k < oe && animals.size() < 9; k += 3) {
                if ((k[0] | k[1] | k[2]) && !has_key(animals, k)) {
                    void* prof = game::species_by_key({k[0], k[1], k[2]});
                    if (prof)
                        animals.push_back({k[0], k[1], k[2]});
                }
            }
            if (!animals.empty() && emig_set_key_vec(new_rec, 0xD0, animals) && H && M)
                H->log(M, SK_INFO, "space_rivals: populated %zu animal species on emigrated homeworld %08X",
                       animals.size(), F<uint32_t>(new_rec, 0x184));
        }
    }
}

static void apply_guest_emigration_task(void*)
{
    g_my_emig_pending = false;
    if (!active() || spaceext::is_host() || !g_my_emig.valid())
        return;
    if (own_world::space_other())
        return;
    void* emp = player_empire();
    if (!readable(emp, 0xD4))
        return;
    uint32_t epoch = spaceext::world_epoch();
    uint32_t cur_hp = F<uint32_t>(emp, 0xB4);

    // EMIG_ASSIGN also queues this task directly, bypassing the tick's needs_task check.
    if (!g_emig_sm.matches_home(epoch, g_my_emig, cur_hp))
        return;

    // Phase 1: Create / re-apply guest's emigrated homeworld (on first arrival or rejoin reload).
    if (g_emig_sm.needs_reapply(epoch, g_my_emig.new_home_planet, cur_hp)) {
        void* new_star = spacecoop::star_record(g_my_emig.new_home_star);
        void* new_rec = planet_record(g_my_emig.new_home_planet);
        if (!new_star || !new_rec || !a_AddStar || !a_PlanetTech || !a_FillPlanet || !a_AddPlanet || !a_SetHomePlanet)
            return;

        callguard::Hold emig_guard(g_emigrating_guard);
        uint32_t mp = my_pol();

        // Ensure habitable T3 homeworld scores if the candidate started at lower T-score.
        if (F<int32_t>(new_rec, 0x28) < 5) {
            F<int32_t>(new_rec, 0x28) = 5;
            F<float>(new_rec, 0xB0) = 0.5f;
            F<float>(new_rec, 0xB4) = 0.5f;
            F<float>(new_rec, 0xB8) = 0.5f;
        }

        // BUG-1732: assign star empire ID BEFORE tech-5 promotion so FillPlanetDataForTechLevel(5)
        // resolves GetEmpire(new_star+0x54) == emp (avoiding null this in cEmpire_RequireHomePlanet),
        // then promote new_rec to tech 5 BEFORE a_AddStar so AddStarOwnership sees a tech-5 planet
        // and runs ConvertPlanetOwner on the first call, and set star+0x4C = 5 and star+0x5C |= 0x105 (kStarFlagColonized).
        F<uint32_t>(new_star, 0x54) = mp;
        F<uint32_t>(new_star, 0x4C) = 5u;
        if (F<int32_t>(new_rec, 0x194) != 5) {
            cdecl_call<void>(a_PlanetTech, new_rec, 5);
            cdecl_call<void>(a_FillPlanet, new_rec, 5);
        }
        ensure_emigrated_eco(new_rec, g_my_emig.orig_home_planet);
        auto civs = ptr_vec((uint8_t*)new_rec + 0x15C, 32);
        for (void* cd : civs)
            if (readable(cd, 0x18))
                F<uint32_t>(cd, 0x14) = mp;
        ensure_city_count(new_rec, mp, g_my_emig.target_cities);
        thiscall<void>(a_AddStar, emp, new_star);
        thiscall<void>(a_AddPlanet, emp, new_rec);
        thiscall<void>(a_SetHomePlanet, emp, new_rec);
        F<uint32_t>(new_star, 0x4C) = 5u;
        F<uint32_t>(new_star, 0x5C) |= 0x105u;

        if (!g_emig_sm.confirm_home(epoch, g_my_emig, F<uint32_t>(emp, 0xB4)))
            return;
        g_homes.set(spaceext::my_id(), g_my_emig.new_home_star, g_my_emig.new_home_planet);
        g_homes.set(0, g_my_emig.orig_home_star, g_my_emig.orig_home_planet);

        g_my_emig.applied = true;

        std::string old_n = g_my_emig.old_planet_name;
        std::string new_n = str16((uint8_t*)new_rec + 0x18);
        if (new_n.empty())
            new_n = g_my_emig.new_planet_name;
        g_last_emig_notice = format_emigration_notice(old_n, new_n, spaceext::russian());
        spaceext::notice(g_last_emig_notice);

        send_emig_msg(0, EMIG_ACK, g_my_emig);
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: emigrated homeworld to star %u planet %08X '%s' (%u cities)",
                   g_my_emig.new_home_star, g_my_emig.new_home_planet, new_n.c_str(),
                   (unsigned)count_cities_on(new_rec, mp));
    }

    // Phase 2: Relinquish host's original homeworld once off host's planet surface (deferred on Civ -> Space start).
    if (g_emig_sm.home_created && !g_emig_sm.host_relinquished) {
        if (!relinquish_host_home_now())
            return; // still on host planet surface; tick() will retry after liftoff
    }

    // BUG-1582 / BUG-1618: unlock tutorial travel gates, starter interstellar drive/tools, and Colony Pack
    // BEFORE teleporting so travel_to_star() is never refused for lacking an interstellar drive.
    if (g_emig_sm.home_created)
        apply_emig_unlocks();

    // Phase 3: Jump away from host's star to our new homeworld once relinquished, unlocked, and lifted off (BUG-1555, BUG-1618).
    if (g_emig_sm.home_created && g_emig_sm.host_relinquished && !g_emig_sm.teleported)
        teleport_to_new_home_now();
}

// ---- GD-22: War Colony Capture Relay & Off-Planet Colony Loss ----
static void drain_pending_colony_losses_task(void*)
{
    g_colony_loss_pending = false;
    if (!active() || !spaceext::in_space() || g_pending_colony_losses.empty())
        return;
    // Pass 4 (SGA-10): Never strip colonies from a Guest's personal solo Space save.
    if (!allow_rivals_world_mutation(spaceext::is_host(), own_world::space_other()))
        return;
    void* emp = player_empire();
    if (!emp)
        return;
    uint32_t cur_epoch = spaceext::world_epoch();
    uint32_t act_pl = (context() == 0) ? active_planet_id() : 0;
    uint32_t act_st = act_pl ? (act_pl & 0xFFFFFFu) : 0;
    bool removed_any = false;
    std::vector<PendingColonyLoss> deferred;
    for (const auto& loss : g_pending_colony_losses) {
        if (loss.epoch && cur_epoch && loss.epoch != cur_epoch)
            continue;
        if (!loss.star_id || g_homes.is_protected_star(loss.star_id) ||
            (loss.planet_id && g_homes.is_protected_planet(loss.planet_id)))
            continue;
        if (act_st && act_st == loss.star_id) {
            deferred.push_back(loss); // wait until liftoff off the captured star's planet surface
            continue;
        }
        void* st = spacecoop::star_record(loss.star_id);
        if (!readable(st, 0x74))
            continue;
        uint32_t mp = my_pol();
        if (F<uint32_t>(st, 0x54) != mp)
            continue;
        std::string sname = str16((uint8_t*)st + 0x60);
        callguard::Hold guard(g_emigrating_guard);
        erase_from_vec((uint8_t*)emp + 0x88, st);
        F<uint32_t>(st, 0x54) = 0xFFFFFFFFu;
        F<uint32_t>(st, 0x5C) &= ~0x7u;
        for (void* pr : planets_of(st)) {
            if (!readable(pr, 0x198))
                continue;
            if (F<uint32_t>(pr, 0x194) == 5u) {
                remove_colony_from_spd(pr);
                // Pass 3 (SGA-03): Clear loser's cCivData off-planet (act_st != loss.star_id guaranteed above)
                // so winner's subsequent mirror apply never overlaps stale loser cities.
                if (a_PlanetClearCiv)
                    thiscall<void>(a_PlanetClearCiv, pr);
                F<uint32_t>(pr, 0x194) = kRelinquishedTechLevel;
            }
        }
        if (F<uint32_t>(st, 0x4C) == 5u)
            F<uint32_t>(st, 0x4C) = kRelinquishedTechLevel;
        removed_any = true;
        spaceext::notice(spaceext::name_of(loss.winner_id) +
                         spaceext::tr(" captured your colony in ") +
                         (sname.empty() ? std::to_string(loss.star_id) : sname));
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: removed War-captured colony star %u planet %08X (winner=%u)",
                   loss.star_id, loss.planet_id, (unsigned)loss.winner_id);
    }
    g_pending_colony_losses = std::move(deferred);
    if (removed_any) {
        rebuild_near_stars();
        notify_colony_removed(emp);
    }
}

static void queue_lost_colony(uint32_t star_id, uint32_t planet_id, uint8_t winner_id)
{
    if (!star_id || g_homes.is_protected_star(star_id) ||
        (planet_id && g_homes.is_protected_planet(planet_id)))
        return;
    for (const auto& x : g_pending_colony_losses)
        if (x.star_id == star_id)
            return;
    if (g_pending_colony_losses.size() < 32)
        g_pending_colony_losses.push_back({star_id, planet_id, winner_id, spaceext::world_epoch()});
    if (spaceext::in_space() && !g_colony_loss_pending && H) {
        g_colony_loss_pending = true;
        H->run_outside_frame(drain_pending_colony_losses_task, nullptr);
    }
}

static void relay_war_colony_capture(uint32_t star_id, uint32_t planet_id, uint8_t loser_id, uint8_t winner_id)
{
    if (!star_id || !rivals::valid_player(loser_id) || !rivals::valid_player(winner_id) || loser_id == winner_id)
        return;
    if (spaceext::is_host()) {
        int32_t pts = g_chronicle_tracker.note_war_capture(winner_id, star_id, g_homes.is_protected_star(star_id));
        if (pts > 0)
            rivals::add_chronicle_points(winner_id, pts, "space war colony captured");
        if (loser_id == 0) {
            queue_lost_colony(star_id, planet_id, winner_id);
        } else {
            net::Writer w;
            w.u8((uint8_t)OP_COLONY_CAPTURED);
            w.u32(star_id);
            w.u32(planet_id);
            w.u8(loser_id);
            w.u8(winner_id);
            rivals::send_faction_to(loser_id, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
        }
    } else {
        net::Writer w;
        w.u8((uint8_t)OP_COLONY_CAPTURED);
        w.u32(star_id);
        w.u32(planet_id);
        w.u8(loser_id);
        w.u8(winner_id);
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
    }
}

// ---- Space NPC Empire Influence (TurnAgainst / Protect / SmoothOver) ----
static bool local_npc_rel_status(uint32_t npc_pol, bool& allied_out, bool& hostile_out)
{
    allied_out = false;
    hostile_out = false;
    if (!active() || !is_npc_empire_pol(npc_pol))
        return false;
    uint32_t me = my_pol();
    void* rm = rel_mgr();
    if (me == 0xFFFFFFFFu || !rm)
        return false;
    bool flag_war = false;
    bool flag_ally = false;
    bool found_node = false;
    walk_map((uint8_t*)rm + 0x24, [&](void* node) {
        if (found_node)
            return;
        uint32_t a = F<uint32_t>(node, 0x10);
        uint32_t b = F<uint32_t>(node, 0x14);
        if ((a == me && b == npc_pol) || (b == me && a == npc_pol)) {
            uint32_t flags = F<uint32_t>(node, 0x1C);
            flag_war = (flags & 1u) != 0;
            flag_ally = (flags & 2u) != 0;
            found_node = true;
        }
    });
    if (!found_node && !is_npc_met(npc_pol))
        return false;
    float rel = a_CalcRel ? thiscall<float>(a_CalcRel, rm, npc_pol, me, 0) : 0.0f;
    if (!std::isfinite(rel))
        rel = 0.0f;
    // Pass 3 (SGA-18): Gate allied status strictly on flag_ally (flags & 2), matching allied_npc_pols().
    allied_out = flag_ally;
    hostile_out = flag_war || (!allied_out && rel <= kSpaceNpcHostileRel);
    return true;
}

static void queue_local_npc_shift(uint32_t pol, uint8_t actor, bool hostile, const std::string& ename);

static bool apply_local_npc_shift(uint32_t npc_pol, bool hostile, const std::string& who_notice)
{
    if (!active() || !a_ApplyRel || !rel_mgr() || !is_npc_empire_pol(npc_pol))
        return false;
    void* emp = empire_of(npc_pol);
    if (!emp)
        return false;
    // GD-23 (BUG-1815): Disallow TurnAgainst on unmet NPC empires instead of forcing MakeContact.
    if (hostile && !is_npc_met(npc_pol)) {
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: TurnAgainst rejected for unmet NPC %08X", npc_pol);
        return false;
    }
    // GD-41 (BUG-1817): SmoothOver strictly requires a hostile local NPC empire (fail closed).
    if (!hostile) {
        bool allied = false, is_hostile = false;
        if (!local_npc_rel_status(npc_pol, allied, is_hostile) || !is_hostile) {
            if (H && M)
                H->log(M, SK_INFO, "space_rivals: SmoothOver rejected for non-hostile NPC %08X", npc_pol);
            return false;
        }
    }
    callguard::Hold hold(g_applying_influence);
    uint32_t mp = my_pol();
    float before = a_CalcRel ? thiscall<float>(a_CalcRel, rel_mgr(), npc_pol, mp, 0) : 0.0f;
    uint32_t ev = hostile ? hostile_influence_event(g_inf_seq++) : friendly_influence_event(g_inf_seq++);
    thiscall<float>(a_ApplyRel, rel_mgr(), npc_pol, mp, ev, 1.0f);
    float after = a_CalcRel ? thiscall<float>(a_CalcRel, rel_mgr(), npc_pol, mp, 0) : before;
    // If that event ID was already capped, apply the next distinct event ID so the shift takes effect.
    if (std::fabs(after - before) < 0.5f) {
        uint32_t ev2 = hostile ? hostile_influence_event(g_inf_seq++) : friendly_influence_event(g_inf_seq++);
        thiscall<float>(a_ApplyRel, rel_mgr(), npc_pol, mp, ev2, 1.0f);
        after = a_CalcRel ? thiscall<float>(a_CalcRel, rel_mgr(), npc_pol, mp, 0) : before;
    }
    g_inf_applied++;
    if (!who_notice.empty())
        spaceext::notice(who_notice);
    if (H && M)
        H->log(M, SK_INFO, "space_rivals: NPC influence %s on %08X '%s': rel %.1f -> %.1f",
               hostile ? "TurnAgainst" : "SmoothOver", npc_pol, str16((uint8_t*)emp + 0x3C).c_str(), before, after);
    return true;
}

static bool on_npc_influence(rivals::Stage stage, rivals::InfluenceAction action, uint8_t actor, uint32_t npc_id,
                             uint8_t rival_id)
{
    if (!g_space_rivals_fix || stage != rivals::Stage::Space)
        return false;
    if (actor != 0 && own_world::peer_elsewhere(actor))
        return false;
    bool host_local = (action == rivals::InfluenceAction::TurnAgainst && rival_id == 0) ||
                      (action == rivals::InfluenceAction::SmoothOver && actor == 0) ||
                      (action == rivals::InfluenceAction::Protect && actor == 0);
    std::string ename;
    if (host_local) {
        if (!active() || !is_npc_empire_pol(npc_id))
            return false;
        void* emp = empire_of(npc_id);
        if (!emp)
            return false;
        if (readable((uint8_t*)emp + 0x3C, 12))
            ename = str16((uint8_t*)emp + 0x3C);
        if (ename.empty())
            ename = "NPC";
    } else {
        // SP-05: guest actions may target NPC empires in the guest's emigrated region that the host
        // has not visited (or while the host is in an editor); validate the ID shape and synced guest rels here.
        if (!is_valid_space_npc_pol_id(npc_id) || is_player_or_mirror_pol(npc_id))
            return false;
        if (spaceext::in_space() && is_npc_empire_pol(npc_id)) {
            void* emp = empire_of(npc_id);
            if (emp && readable((uint8_t*)emp + 0x3C, 12))
                ename = str16((uint8_t*)emp + 0x3C);
        }
    }

    if (action == rivals::InfluenceAction::Protect) {
        if (actor == 0) {
            bool allied = false, hostile = false;
            return local_npc_rel_status(npc_id, allied, hostile) && allied;
        }
        if (g_guest_npc_rels_synced.count(actor)) {
            auto pit = g_guest_npc_rels.find(actor);
            if (pit == g_guest_npc_rels.end())
                return false;
            auto nit = pit->second.find(npc_id);
            return nit != pit->second.end() && nit->second.allied;
        }
        // Legacy peer fallback (0.8.6..0.8.9.1 guests that do not emit kNpcRelSyncOp).
        if (auto pit = g_guest_npc_rels.find(actor); pit != g_guest_npc_rels.end()) {
            if (auto nit = pit->second.find(npc_id); nit != pit->second.end())
                return nit->second.allied;
        }
        if (auto rit = g_race_stats.find(actor); rit != g_race_stats.end() && rit->second.allied_npcs == 0)
            return false;
        return true; // tracked & enforced by rivals.cpp
    }

    if (action == rivals::InfluenceAction::TurnAgainst) {
        if (!rivals::valid_player(rival_id) || rival_id == actor)
            return false;
        if (rival_id == 0) {
            if (!a_ApplyRel || !rel_mgr() || !is_npc_met(npc_id))
                return false;
            queue_local_npc_shift(npc_id, actor, true, ename);
            return true;
        }
        // Pass 3 (SGA-18): Check target Guest's synced met-NPC map before burning Influence + cooldown
        // (preserving legacy peer fallback when the target Guest has not emitted kNpcRelSyncOp).
        if (g_guest_npc_rels_synced.count(rival_id)) {
            auto pit = g_guest_npc_rels.find(rival_id);
            if (pit == g_guest_npc_rels.end())
                return false;
            auto nit = pit->second.find(npc_id);
            if (nit == pit->second.end() || !nit->second.met)
                return false;
        }
        net::Writer w;
        w.u8((uint8_t)NPCREL_TURN_AGAINST);
        w.u8(actor);
        w.u32(npc_id);
        write_i32(w, -1);
        write_str64(w, ename);
        return rivals::send_faction_to(rival_id, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
    }

    if (action == rivals::InfluenceAction::SmoothOver) {
        if (actor == 0) {
            bool allied = false, hostile = false;
            if (!a_ApplyRel || !rel_mgr() || !local_npc_rel_status(npc_id, allied, hostile) || !hostile)
                return false;
            queue_local_npc_shift(npc_id, 0, false, ename);
            return true;
        }
        if (g_guest_npc_rels_synced.count(actor)) {
            auto pit = g_guest_npc_rels.find(actor);
            if (pit == g_guest_npc_rels.end())
                return false;
            auto nit = pit->second.find(npc_id);
            if (nit == pit->second.end() || !nit->second.hostile)
                return false;
        } else if (auto pit = g_guest_npc_rels.find(actor); pit != g_guest_npc_rels.end()) {
            if (auto nit = pit->second.find(npc_id); nit != pit->second.end() && !nit->second.hostile)
                return false;
        }
        net::Writer w;
        w.u8((uint8_t)NPCREL_SMOOTH_OVER);
        w.u8(actor);
        w.u32(npc_id);
        write_i32(w, 1);
        write_str64(w, ename);
        return rivals::send_faction_to(actor, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
    }
    return false;
}

static bool on_buy_influence_space(uint8_t actor, int32_t price, int32_t /*gain*/)
{
    // SP-05: guests may buy influence even while the host is in an editor (!spaceext::in_space());
    // require host in_space() only when the host itself (actor == 0) is buying.
    if (!g_space_rivals_fix || !stage_rivals_wanted())
        return false;
    int32_t cost = influence_buy_space_cost(price);
    if (cost <= 0)
        return true;
    if (actor == 0) {
        if (!spaceext::in_space())
            return false;
        void* emp = player_empire();
        if (!readable(emp, 0xD4) || !a_AddMoney)
            return false;
        int32_t cur = F<int32_t>(emp, 0xD0);
        if (cur < cost)
            return false;
        thiscall<void>(a_AddMoney, emp, -cost);
        return true;
    }
    int32_t cur = 0;
    if (auto it = g_guest_money.find(actor); it != g_guest_money.end())
        cur = it->second;
    else if (const spacemap::Roster* r = spacemap::roster_of(actor))
        cur = r->money;
    int32_t debt = g_guest_inf_debt.count(actor) ? g_guest_inf_debt[actor] : 0;
    if (!can_buy_influence_with_debt(cur, cost, debt))
        return false;
    g_guest_money[actor] = cur - cost;
    net::Writer w;
    w.u8((uint8_t)OP_CHARGE_MONEY);
    write_i32(w, cost);
    return rivals::send_faction_to(actor, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

void on_npc_diplomacy_event(uint32_t npc_pol, uint32_t ev_id, float scale)
{
    if (!active() || g_applying_influence || scale <= 0.0f || !is_npc_empire_pol(npc_pol))
        return;
    std::string reason;
    int32_t gain = influence_gain_for_event(ev_id, &reason);
    if (gain <= 0)
        return;
    double now = now_s();
    double cd = (reason == "trade" || reason == "gift") ? kInfTradeGiftCooldownSecs : 5.0;
    auto it = g_inf_earn_cd.find(npc_pol);
    if (it != g_inf_earn_cd.end() && now - it->second < cd)
        return;
    g_inf_earn_cd[npc_pol] = now;
    if (spaceext::is_host()) {
        rivals::grant_influence(0, gain, reason);
    } else {
        g_next_npc_rels_sync = 0.0;
        net::Writer w;
        w.u8((uint8_t)NPCREL_EARN_INF);
        w.u8(spaceext::my_id());
        w.u32(npc_pol);
        write_i32(w, gain);
        write_str64(w, reason);
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
    }
}

// ---- Chronicle Galaxy Core Finale ----
static void display_finale_summary()
{
    std::string names[rivals::kMaxPlayers];
    bool present[rivals::kMaxPlayers] = {};
    for (int i = 0; i < rivals::kMaxPlayers; i++)
        names[i] = spaceext::name_of((uint8_t)i);
    if (spaceext::connected()) {
        for (const auto& p : spaceext::ctx().sess->players())
            if (rivals::valid_player(p.id)) {
                present[p.id] = true;
                names[p.id] = p.name;
            }
    }
    g_finale_summary = g_finale.format_summary(names, present, spaceext::russian());
    if (!g_finale_summary.empty()) {
        spaceext::notice(g_finale_summary);
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: %s", g_finale_summary.c_str());
    }
}

// BUG-1681: away queues for Guest-in-Editor/GA so OP_CHARGE_MONEY and NPCREL_TURN_AGAINST/SMOOTH_OVER
// never drop silently when player_empire() is temporarily null during an editor or adventure visit.
struct QueuedNpcShift {
    uint32_t pol = 0;
    uint8_t actor = 0;
    bool hostile = false;
    std::string ename;
    uint32_t epoch = 0;
};
static std::vector<QueuedNpcShift> g_queued_npc_shifts;
static int32_t g_queued_charge_money = 0;
static uint32_t g_queued_charge_epoch = 0;
static bool g_away_ops_pending = false;

static void drain_away_ops_task(void*);

static void queue_local_npc_shift(uint32_t pol, uint8_t actor, bool hostile, const std::string& ename)
{
    if (g_queued_npc_shifts.size() < 64)
        g_queued_npc_shifts.push_back({pol, actor, hostile, ename, spaceext::world_epoch()});
    if (spaceext::in_space() && !g_away_ops_pending && H) {
        g_away_ops_pending = true;
        H->run_outside_frame(drain_away_ops_task, nullptr);
    }
}

static void drain_away_ops_task(void*)
{
    g_away_ops_pending = false;
    if (!spaceext::in_space())
        return;
    // Pass 4 (SGA-10): Never drain Sporebucks or shift NPC relations on a Guest's personal solo Space save.
    if (!allow_rivals_world_mutation(spaceext::is_host(), own_world::space_other()))
        return;
    void* emp = player_empire();
    if (!readable(emp, 0xD4))
        return;
    uint32_t cur_epoch = spaceext::world_epoch();
    if (!spaceext::is_host()) {
        if (g_inf_money_debt > 0 && g_inf_money_debt_epoch && cur_epoch && g_inf_money_debt_epoch != cur_epoch) {
            g_inf_money_debt = 0;
            g_inf_money_debt_epoch = 0;
        }
        if (g_queued_charge_money > 0 || g_inf_money_debt > 0) {
            int32_t pr = g_queued_charge_money;
            uint32_t ep = g_queued_charge_epoch;
            g_queued_charge_money = 0;
            g_queued_charge_epoch = 0;
            if (pr > 0 && ep && cur_epoch && ep != cur_epoch)
                pr = 0;
            if (a_AddMoney && (pr > 0 || g_inf_money_debt > 0)) {
                int32_t prev_debt = g_inf_money_debt;
                int32_t cur = F<int32_t>(emp, 0xD0);
                int32_t deduct = apply_money_charge_with_debt(cur, pr, g_inf_money_debt);
                if (deduct > 0)
                    thiscall<void>(a_AddMoney, emp, -deduct);
                if (g_inf_money_debt > 0)
                    g_inf_money_debt_epoch = cur_epoch;
                else
                    g_inf_money_debt_epoch = 0;
                if (g_inf_money_debt != prev_debt) {
                    net::Writer w;
                    w.u8((uint8_t)OP_INF_DEBT);
                    write_i32(w, g_inf_money_debt);
                    rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
                }
            }
        }
    }
    if (!g_queued_npc_shifts.empty()) {
        auto shifts = std::move(g_queued_npc_shifts);
        g_queued_npc_shifts.clear();
        for (const auto& st : shifts) {
            if (st.epoch && cur_epoch && st.epoch != cur_epoch)
                continue;
            std::string ename = st.ename;
            void* nemp = empire_of(st.pol);
            if (nemp && readable((uint8_t*)nemp + 0x3C, 12)) {
                std::string loc = str16((uint8_t*)nemp + 0x3C);
                if (!loc.empty())
                    ename = std::move(loc);
            }
            if (ename.empty())
                ename = "NPC";
            std::string notice = st.hostile
                                     ? (spaceext::name_of(st.actor) +
                                        spaceext::tr(" turned ") + ename +
                                        spaceext::tr(" against you!"))
                                     : (spaceext::tr("Smoothed over relations with ") + ename);
            apply_local_npc_shift(st.pol, st.hostile, notice);
        }
    }
}

void on_core_entered(uint8_t player_id)
{
    // BUG-1681: use stage_rivals_wanted() so Host in Editor or GA Adventure still records Rivals Core victory.
    if (!stage_rivals_wanted() || !rivals::valid_player(player_id))
        return;
    if (spaceext::is_host()) {
        if (player_id != 0) {
            if (own_world::peer_elsewhere(player_id))
                return;
            if (spaceext::ctx().peer_mode && spaceext::ctx().peer_mode(player_id) != modes::kSpace)
                return;
            auto eit = g_emig_by_id.find(player_id);
            if (eit == g_emig_by_id.end() || !eit->second.applied)
                return;
        }
        if (!g_finale.claim_first(player_id))
            return;
        rivals::add_chronicle_points(player_id, kPtsCoreFinale, "galaxy core finale");
        g_finale.snapshot_chronicle(rivals::chronicle_state());
        display_finale_summary();
        send_finale_summary();
    } else if (player_id == spaceext::my_id()) {
        if (own_world::space_other() || !spaceext::in_space() || emigration_in_progress() ||
            (g_my_emig.valid() && !g_emig_sm.home_created))
            return;
        net::Writer w;
        w.u8((uint8_t)OP_CORE_ENTERED);
        w.u8(player_id);
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
    }
}

// ---- Space Race Stats Collection ----
static SpaceRaceStats read_local_stats()
{
    SpaceRaceStats s;
    void* emp = player_empire();
    if (!readable(emp, 0xD4))
        return s;
    s.money = F<int32_t>(emp, 0xD0);
    auto stars = ptr_vec((uint8_t*)emp + 0x88, 1024);
    s.stars = (uint16_t)stars.size();
    if (const spacemap::Roster* r = spacemap::roster_of(spaceext::my_id()))
        s.colonies = (uint16_t)r->colonies.size();
    if (s.colonies == 0 && s.stars > 0)
        s.colonies = 1;
    s.allied_npcs = count_allied_npcs();
    s.dist_to_core = calc_dist_to_core();
    return s;
}

static void update_race_progress(double now)
{
    if (!active() || !spaceext::connected())
        return;
    if (now < g_next_progress_send)
        return;
    g_next_progress_send = now + 2.0;

    SpaceRaceStats s = read_local_stats();
    uint8_t me = spaceext::my_id();
    g_race_stats[me] = s;

    bool changed = !g_have_sent_stats || s.money != g_last_sent_stats.money ||
                   s.colonies != g_last_sent_stats.colonies || s.stars != g_last_sent_stats.stars ||
                   s.allied_npcs != g_last_sent_stats.allied_npcs ||
                   std::fabs(s.dist_to_core - g_last_sent_stats.dist_to_core) >= 1.0f;

    if (spaceext::is_host()) {
        if (changed) {
            g_last_sent_stats = s;
            g_have_sent_stats = true;
            rivals::set_player_progress(0, build_player_progress(0, s));
        }
    } else if (changed && !own_world::space_other()) {
        g_last_sent_stats = s;
        g_have_sent_stats = true;
        // Do not report home star/planet until emigration has completed so Host's homeworld is never sent as ours.
        bool emig_done = g_emig_sm.home_created && g_emig_sm.applied_planet != 0;
        void* emp = player_empire();
        uint32_t hs = (emig_done && readable(emp, 0xB8)) ? F<uint32_t>(emp, 0xB0) : 0;
        uint32_t hp = (emig_done && readable(emp, 0xB8)) ? F<uint32_t>(emp, 0xB4) : 0;
        if (hp && (hp == g_relinquished_host_home_planet || g_relinquished_host_planets.count(hp)))
            hs = hp = 0;
        net::Writer w;
        write_i32(w, s.money);
        w.u16(s.colonies);
        w.u16(s.stars);
        w.u16(s.allied_npcs);
        w.f32(s.dist_to_core);
        w.u32(hs == 0xFFFFFFFFu ? 0u : hs);
        w.u32(hp == 0xFFFFFFFFu ? 0u : hp);
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_PROGRESS, w);
    }
}

// ---- MSG_RIVALS_FACTION (Stage::Space) Dispatcher ----
static void on_faction_msg(uint8_t from, uint8_t subkind, net::Reader& r)
{
    if (!g_space_rivals_fix)
        return;
    using namespace wire::rivals_faction;

    if (subkind == SK_EMIGRATE) {
        uint8_t kind = r.u8();
        uint8_t pid = r.u8();
        EmigrationRecord rec;
        rec.player_id = pid;
        rec.orig_home_star = r.u32();
        rec.orig_home_planet = r.u32();
        rec.new_home_star = r.u32();
        rec.new_home_planet = r.u32();
        rec.target_cities = clamp_emig_cities((int)r.u16());
        rec.old_planet_name = read_str64(r);
        rec.new_planet_name = read_str64(r);
        if (!r.ok())
            return;
        if (r.left() >= 1)
            rec.colony_pack_granted = (r.u8() != 0);

        if (kind == EMIG_ASSIGN && from == 0 && !spaceext::is_host()) {
            // A stale packet cannot discard the confirmed home needed by the next assignment.
            if (spaceext::space_open() && !g_emig_sm.accepts_campaign(spaceext::world_epoch(), rec))
                return;
            // SP-17: if host sent an emigration for a different campaign homeworld, drop stale home/relinquish state.
            if (rec.orig_home_planet && g_relinquished_host_home_planet &&
                rec.orig_home_planet != g_relinquished_host_home_planet) {
                g_homes.clear();
                g_relinquished_host_home_planet = 0;
                g_relinquished_host_home_star = 0;
                g_relinquished_host_planets.clear();
                g_emig_sm.reset();
            }
            if (rec.orig_home_star && rec.orig_home_planet)
                g_homes.set(0, rec.orig_home_star, rec.orig_home_planet);
            if (rec.valid())
                g_homes.set(pid, rec.new_home_star, rec.new_home_planet);
            if (pid == spaceext::my_id() && rec.valid()) {
                bool was_granted = g_my_emig.valid() && g_my_emig.new_home_planet == rec.new_home_planet &&
                                   g_my_emig.colony_pack_granted;
                g_my_emig = rec;
                g_my_emig.colony_pack_granted = rec.colony_pack_granted || was_granted;
                if (!g_my_emig_pending) {
                    g_my_emig_pending = true;
                    H->run_outside_frame(apply_guest_emigration_task, nullptr);
                }
            }
        } else if (kind == EMIG_ACK && spaceext::is_host() && from == pid) {
            auto it = g_emig_by_id.find(from);
            auto* current = it != g_emig_by_id.end() ? &it->second : nullptr;
            const std::string key = rec.colony_pack_granted ? spaceext::kept_key(from) : std::string{};
            if (!g_emig_store.acknowledge(current, key, rec))
                return;
            g_homes.set(from, current->new_home_star, current->new_home_planet);
            send_homes_sync();
        } else if (kind == EMIG_REQ && spaceext::is_host() && rivals::valid_player(from) && from > 0) {
            g_host_sync.request(now_s(), false, spaceext::world_epoch(), run_host_sync, H->run_outside_frame);
        }
        return;
    }

    if (subkind == SK_NPC_RELS) {
        uint8_t op = r.u8();
        uint8_t actor = r.u8();
        uint32_t npc_pol = r.u32();
        int32_t val = read_i32(r);
        std::string txt = read_str64(r);
        if (!r.ok())
            return;
        if ((op == NPCREL_TURN_AGAINST || op == NPCREL_SMOOTH_OVER) && from == 0 && !spaceext::is_host()) {
            // Pass 4 (SGA-10): Ignore Host NPC relation shifts while Guest is on a personal solo Space save.
            if (!allow_rivals_world_mutation(false, own_world::space_other()))
                return;
            bool hostile = (op == NPCREL_TURN_AGAINST);
            if (g_queued_npc_shifts.size() < 64)
                g_queued_npc_shifts.push_back({npc_pol, actor, hostile, txt, spaceext::world_epoch()});
            if (spaceext::in_space() && !g_away_ops_pending) {
                g_away_ops_pending = true;
                H->run_outside_frame(drain_away_ops_task, nullptr);
            }
        } else if (op == NPCREL_EARN_INF && spaceext::is_host() && stage_rivals_wanted() && rivals::valid_player(from) &&
                   from > 0 && !own_world::peer_elsewhere(from) && val > 0 && val <= 100) {
            if (npc_pol == 0u) {
                if (txt != "allied empires" || val > 20)
                    return;
            } else {
                // Emigrated guests interact with lazy NPC empires outside Host's visited sector, so validate
                // political ID shape and non-player/non-mirror ownership without requiring empire_of(npc_pol) on Host.
                if (!is_valid_space_npc_pol_id(npc_pol) || is_player_or_mirror_pol(npc_pol))
                    return;
            }
            double now = now_s();
            constexpr double kPeerInfEarnMinIntervalSecs = 1.0;
            if (auto pit = g_inf_earn_peer_last.find(from);
                pit != g_inf_earn_peer_last.end() && now - pit->second < kPeerInfEarnMinIntervalSecs)
                return;
            uint64_t cd_key = ((uint64_t)from << 32) | npc_pol;
            double cd = (txt == "trade" || txt == "gift") ? kPeerInfEarnCooldownSecs
                        : (npc_pol == 0u ? 50.0 : 5.0);
            auto it = g_inf_earn_peer_cd.find(cd_key);
            if (it != g_inf_earn_peer_cd.end() && now - it->second < cd)
                return;
            constexpr size_t kMaxPeerInfCdEntries = 256;
            if (it == g_inf_earn_peer_cd.end() && g_inf_earn_peer_cd.size() >= kMaxPeerInfCdEntries) {
                for (auto ci = g_inf_earn_peer_cd.begin(); ci != g_inf_earn_peer_cd.end();) {
                    if (now - ci->second >= kPeerInfEarnCooldownSecs)
                        ci = g_inf_earn_peer_cd.erase(ci);
                    else
                        ++ci;
                }
                if (g_inf_earn_peer_cd.size() >= kMaxPeerInfCdEntries)
                    return;
            }
            g_inf_earn_peer_last[from] = now;
            g_inf_earn_peer_cd[cd_key] = now;
            rivals::grant_influence(from, val, txt.empty() ? "space" : txt);
        } else if (op == NPCREL_ALLY_CHRONICLE && spaceext::is_host() && stage_rivals_wanted() &&
                   rivals::valid_player(from) && from > 0 && !own_world::peer_elsewhere(from) &&
                   is_valid_space_npc_pol_id(npc_pol) && !is_player_or_mirror_pol(npc_pol)) {
            if (g_chronicle_tracker.allies[from].size() >= SpaceChronicleTracker::kMaxAllyAwardsPerPlayer)
                return;
            auto& rels = g_guest_npc_rels[from];
            if (rels.count(npc_pol) || rels.size() < kMaxGuestNpcRels) {
                auto& entry = rels[npc_pol];
                entry.allied = true;
                entry.hostile = false;
                entry.met = true;
            }
            int32_t pts = g_chronicle_tracker.note_ally(from, npc_pol);
            if (pts > 0)
                rivals::add_chronicle_points(from, pts, "space npc ally");
        } else if (op == kNpcRelSyncOp && spaceext::is_host() && stage_rivals_wanted() && rivals::valid_player(from) &&
                   from > 0 && !own_world::peer_elsewhere(from)) {
            g_guest_npc_rels_synced.insert(from);
            if (npc_pol == 0u)
                return; // sentinel confirming guest sync support when met list is empty
            if (!is_valid_space_npc_pol_id(npc_pol) || is_player_or_mirror_pol(npc_pol))
                return;
            auto& rels = g_guest_npc_rels[from];
            if ((val & 0x10) != 0) {
                rels.erase(npc_pol);
            } else if (rels.count(npc_pol) || rels.size() < kMaxGuestNpcRels) {
                GuestNpcRel gr;
                gr.hostile = (val & 0x01) != 0;
                gr.allied = (val & 0x02) != 0;
                gr.met = (val & 0x04) != 0;
                gr.can_smooth = (val & 0x08) != 0;
                gr.label = txt;
                rels[npc_pol] = std::move(gr);
            }
        }
        return;
    }

    if (subkind == SK_PROGRESS) {
        if (!spaceext::is_host() || !rivals::valid_player(from) || from == 0 || own_world::peer_elsewhere(from))
            return;
        SpaceRaceStats s;
        s.money = read_i32(r);
        s.colonies = r.u16();
        s.stars = r.u16();
        s.allied_npcs = r.u16();
        s.dist_to_core = r.f32();
        uint32_t hs = r.u32();
        uint32_t hp = r.u32();
        if (!r.ok() || !sanitize_race_stats(s))
            return;
        g_race_stats[from] = s;
        g_guest_money[from] = s.money;
        // Never overwrite an already-assigned homeworld or allow spoofing Host's or another player's planet.
        if (hs && hp && hs != 0xFFFFFFFFu && hp != 0xFFFFFFFFu && g_homes.homes.find(from) == g_homes.homes.end()) {
            auto eit = g_emig_by_id.find(from);
            bool has_emig = (eit != g_emig_by_id.end() && eit->second.valid());
            bool conflict = g_homes.is_protected_star(hs) || g_homes.is_protected_planet(hp) ||
                            (g_active_world_host_planet && hp == g_active_world_host_planet) ||
                            (host_home_star() && hs == host_home_star());
            if (!has_emig && !conflict)
                g_homes.set(from, hs, hp);
        }
        rivals::set_player_progress(from, build_player_progress(from, s));
        return;
    }

    if (subkind == SK_STAGE_CUSTOM) {
        uint8_t op = r.u8();
        if (!r.ok())
            return;
        if (op == OP_CHARGE_MONEY && from == 0 && !spaceext::is_host()) {
            // Pass 4 (SGA-10): Ignore Host money charges while Guest is on a personal solo Space save.
            if (!allow_rivals_world_mutation(false, own_world::space_other()))
                return;
            int32_t price = read_i32(r);
            if (!r.ok() || price <= 0)
                return;
            int64_t sum = (int64_t)g_queued_charge_money + price;
            g_queued_charge_money = sum > kMaxSpaceMoney ? kMaxSpaceMoney : (int32_t)sum;
            g_queued_charge_epoch = spaceext::world_epoch();
            if (spaceext::in_space() && !g_away_ops_pending) {
                g_away_ops_pending = true;
                H->run_outside_frame(drain_away_ops_task, nullptr);
            }
        } else if (op == OP_GRANT_MONEY && from == 0 && !spaceext::is_host()) {
            int32_t amt = read_i32(r);
            uint32_t seq = r.left() >= 4 ? r.u32() : 0u;
            if (!r.ok() || amt <= 0 || amt > kMaxSpaceMoney)
                return;
            if (seq != 0) {
                if (g_applied_draft_seqs.count(seq)) {
                    net::Writer w;
                    w.u8((uint8_t)OP_GRANT_MONEY_ACK);
                    w.u32(seq);
                    rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
                    return;
                }
                if (g_queued_draft_seq == seq)
                    return;
                g_queued_draft_money = amt;
                g_queued_draft_seq = seq;
            } else {
                int64_t sum = (int64_t)g_queued_draft_money + amt;
                g_queued_draft_money = sum > kMaxSpaceMoney ? kMaxSpaceMoney : (int32_t)sum;
            }
            if (H && M)
                H->log(M, SK_INFO, "space_rivals: queued +%d Space Sporebucks from Civ draft payout (seq=%u)",
                       (int)amt, (unsigned)seq);
        } else if (op == OP_GRANT_MONEY_ACK && spaceext::is_host() && rivals::valid_player(from) && from > 0) {
            uint32_t seq = r.u32();
            if (!r.ok())
                return;
            if (g_draft_payout_tracker.on_ack(from, seq)) {
                int32_t raw = rivals::take_pending_draft_payout_for(rivals::Stage::Civ, from);
                g_draft_payouts++;
                if (H && M)
                    H->log(M, SK_INFO, "space_rivals: confirmed Civ draft payout ACK (raw=%d, seq=%u) from player %u",
                           (int)raw, (unsigned)seq, (unsigned)from);
            }
        } else if (op == OP_FINALE_SUMMARY && from == 0 && !spaceext::is_host()) {
            uint8_t first = r.u8();
            uint8_t win = r.u8();
            int32_t bonus = read_i32(r);
            int32_t totals[rivals::kMaxPlayers] = {};
            for (int i = 0; i < rivals::kMaxPlayers; i++)
                totals[i] = read_i32(r);
            if (!r.ok())
                return;
            g_finale.awarded = true;
            g_finale.first_player = first;
            g_finale.winner = win;
            g_finale.bonus = bonus;
            for (int i = 0; i < rivals::kMaxPlayers; i++)
                g_finale.totals[i] = totals[i];
            display_finale_summary();
        } else if (op == OP_HOMES_SYNC && from == 0 && !spaceext::is_host()) {
            uint8_t n = r.u8();
            if (!r.ok() || n > 4)
                return;
            std::vector<ProtectedHome> active_list;
            active_list.reserve(n);
            for (uint8_t i = 0; i < n; i++) {
                uint8_t pid = r.u8();
                uint32_t sid = r.u32();
                uint32_t plid = r.u32();
                if (!r.ok())
                    return;
                active_list.push_back({pid, sid, plid});
            }
            std::vector<std::pair<uint32_t, uint32_t>> offline_list;
            if (r.left() >= 1) {
                uint8_t noff = r.u8();
                if (!r.ok() || noff > kMaxOfflineProtectedHomes)
                    return;
                offline_list.reserve(noff);
                for (uint8_t i = 0; i < noff; i++) {
                    uint32_t sid = r.u32();
                    uint32_t plid = r.u32();
                    if (!r.ok())
                        return;
                    offline_list.push_back({sid, plid});
                }
            }
            // BUG-1732: rebuild g_homes cleanly so stale homeworlds from prior saves/emigrations are pruned.
            g_homes.rebuild(active_list, offline_list);
        } else if (op == OP_CORE_ENTERED && spaceext::is_host()) {
            uint8_t pid = r.u8();
            if (!r.ok() || pid != from)
                return;
            on_core_entered(from);
        } else if (op == OP_COLONY_CAPTURED) {
            uint32_t star_id = r.u32();
            uint32_t planet_id = r.u32();
            uint8_t loser_id = r.u8();
            uint8_t winner_id = r.u8();
            if (!r.ok() || !star_id || !rivals::valid_player(loser_id) || !rivals::valid_player(winner_id) ||
                loser_id == winner_id)
                return;
            if (spaceext::is_host()) {
                if (winner_id != from || !rivals::at_war(winner_id, loser_id))
                    return;
                if (g_homes.is_protected_star(star_id) ||
                    (planet_id && (g_homes.is_protected_planet(planet_id) || (planet_id & 0xFFFFFFu) != star_id)))
                    return;
                // Pass 3 (SGA-33): Verify loser_id owns (or recently owned) star_id before awarding +40 points.
                if (!host_verify_loser_owns_star(loser_id, star_id, now_s())) {
                    if (H && M)
                        H->log(M, SK_WARN,
                               "space_rivals: rejected OP_COLONY_CAPTURED star=%u from=%u: loser=%u does not own star",
                               star_id, (unsigned)from, (unsigned)loser_id);
                    return;
                }
                relay_war_colony_capture(star_id, planet_id, loser_id, winner_id);
            } else if (from == 0 && loser_id == spaceext::my_id() &&
                       allow_rivals_world_mutation(false, own_world::space_other())) {
                queue_lost_colony(star_id, planet_id, winner_id);
            }
        } else if (op == OP_INF_DEBT && spaceext::is_host() && rivals::valid_player(from) && from > 0) {
            int32_t debt = read_i32(r);
            if (!r.ok())
                return;
            g_guest_inf_debt[from] = std::clamp(debt, 0, kMaxSpaceMoney);
        }
    }
}

// ---- Per-world persistence (store.cpp: "space.rivals.emig" v2 with v1 read fallback, Pass 3 SGA-20) ----
static constexpr const char* kStoreFeature = "space.rivals.emig";

static void disk_load_if_opened()
{
    if (!g_space_rivals_fix || !spaceext::is_host())
        return;
    pstore::Store* w = store::world();
    uint32_t ser = store::serial();
    if (!w || ser == g_emig_store_serial)
        return;
    g_emig_store_serial = ser;
    const pstore::Record* rec = w->get_world(kStoreFeature);
    if (!rec || (rec->ver != 1 && rec->ver != 2)) {
        if (g_emig_store_world != w->world) {
            g_emig_store.by_key.clear();
            g_finale.reset();
            g_finale_summary.clear();
            g_chronicle_tracker.reset();
            g_emig_store_world = w->world;
        }
        return;
    }
    EmigrationStore loaded;
    FinaleState loaded_finale;
    SpaceChronicleTracker loaded_chr;
    if (decode_space_rivals_store(rec->ver, rec->data, loaded, loaded_finale, loaded_chr)) {
        g_emig_store = std::move(loaded);
        g_finale = loaded_finale;
        g_chronicle_tracker = std::move(loaded_chr);
        g_emig_store_world = w->world;
        g_homes.sync_from_store(g_emig_store);
        if (g_finale.awarded) {
            std::string names[rivals::kMaxPlayers];
            bool present[rivals::kMaxPlayers] = {};
            if (spaceext::connected() && spaceext::ctx().sess) {
                for (const auto& p : spaceext::ctx().sess->players())
                    if (rivals::valid_player(p.id)) {
                        names[p.id] = p.name;
                        present[p.id] = true;
                    }
            }
            g_finale_summary = g_finale.format_summary(names, present, spaceext::russian());
        } else {
            g_finale_summary.clear();
        }
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: loaded v%u state (%u emig, finale=%d) for %s", (unsigned)rec->ver,
                   (unsigned)g_emig_store.by_key.size(), (int)g_finale.awarded, w->world.c_str());
    }
}

static void disk_save(pstore::Store& s, int64_t now)
{
    if (!g_space_rivals_fix || !g_emig_store_serial || g_emig_store_serial != store::serial() || &s != store::world())
        return;
    // Pass 3 (SGA-20): Save whenever emigration records, finale state, or chronicle dedup sets exist.
    if (g_emig_store.by_key.empty() && !g_finale.awarded && !g_chronicle_tracker.has_any())
        return;
    if (!g_emig_store.by_key.empty()) {
        std::vector<std::string> owners;
        for (const auto& [k, r] : g_emig_store.by_key)
            owners.push_back(k);
        store::mark_owners(s, "space.rivals.emig.owner", owners, now);
    }
    s.put_world(kStoreFeature, 2, encode_space_rivals_store_v2(g_emig_store, g_finale, g_chronicle_tracker));
}

static void disk_adopt(const std::string& from, const std::string& to)
{
    if (!g_space_rivals_fix)
        return;
    g_emig_store.adopt_key(from, to);
}

static bool g_store_reg = store::add({kStoreFeature, disk_save, disk_adopt, [] { disk_load_if_opened(); }});

// ---- Civ -> Space Draft Payout Delivery (BUG-1555) ----
static void apply_queued_draft_money_task(void*)
{
    g_draft_money_pending = false;
    if (!g_space_rivals_fix || spaceext::is_host() || !spaceext::in_space() || own_world::space_other() ||
        g_queued_draft_money <= 0)
        return;
    void* emp = player_empire();
    if (!readable(emp, 0xD4) || !a_AddMoney)
        return;
    int32_t amt = g_queued_draft_money;
    uint32_t seq = g_queued_draft_seq;
    g_queued_draft_money = 0;
    g_queued_draft_seq = 0;
    thiscall<void>(a_AddMoney, emp, amt);
    g_draft_payouts++;
    if (seq != 0) {
        g_applied_draft_seqs.insert(seq);
        net::Writer w;
        w.u8((uint8_t)OP_GRANT_MONEY_ACK);
        w.u32(seq);
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w);
    }
    char b[160];
    snprintf(b, sizeof b,
             spaceext::russian() ? "Выплата драфта Цивилизации: +%d спорлингов!"
                                 : "Civ draft payout: +%d Sporebucks!",
             (int)amt);
    spaceext::notice(b);
    if (H && M)
        H->log(M, SK_INFO, "space_rivals: applied +%d Space Sporebucks Civ draft payout (seq=%u)", (int)amt,
               (unsigned)seq);
}

static void apply_host_draft_money_task(void*)
{
    g_host_draft_money_pending = false;
    if (!g_space_rivals_fix || !spaceext::is_host() || !spaceext::connected() || !rivals::enabled())
        return;
    bool want_rivals = stage_rivals_wanted();
    if (!host_can_deliver_civ_draft_payout(spaceext::in_space(), want_rivals, spaceext::rivals()))
        return;
    const auto& dr = rivals::draft_state();
    if (dr.pending_payout[0] <= 0 ||
        (dr.pending_payout_stage[0] != rivals::Stage::None && dr.pending_payout_stage[0] != rivals::Stage::Civ))
        return;
    void* emp = player_empire();
    if (!readable(emp, 0xD4) || !a_AddMoney)
        return;
    int32_t raw = rivals::take_pending_draft_payout_for(rivals::Stage::Civ, 0);
    int32_t amt = space_draft_payout_money(raw);
    if (amt > 0) {
        thiscall<void>(a_AddMoney, emp, amt);
        g_draft_payouts++;
        char b[160];
        snprintf(b, sizeof b,
                 spaceext::russian() ? "Выплата драфта Цивилизации: +%d спорлингов!"
                                     : "Civ draft payout: +%d Sporebucks!",
                 (int)amt);
        spaceext::notice(b);
        if (H && M)
            H->log(M, SK_INFO, "space_rivals: delivered Civ draft payout raw=%d (+%d Sporebucks) to host",
                   (int)raw, (int)amt);
    }
}

static void host_deliver_civ_draft_payouts(double now)
{
    if (!g_space_rivals_fix || !spaceext::is_host() || !spaceext::connected() || !rivals::enabled())
        return;
    bool want_rivals = stage_rivals_wanted();
    if (!host_can_deliver_civ_draft_payout(spaceext::in_space(), want_rivals, spaceext::rivals()))
        return;
    const auto& dr = rivals::draft_state();
    // Host payout: defer AddMoney out of Present onto the main loop.
    if (dr.pending_payout[0] > 0 &&
        (dr.pending_payout_stage[0] == rivals::Stage::None || dr.pending_payout_stage[0] == rivals::Stage::Civ) &&
        !g_host_draft_money_pending && player_empire() && a_AddMoney && H) {
        g_host_draft_money_pending = true;
        H->run_outside_frame(apply_host_draft_money_task, nullptr);
    }
    // Guest payouts: in Space Rivals gate on emigration ACK (g_emig_by_id[id].applied); hold pending_payout
    // until guest sends OP_GRANT_MONEY_ACK so a disconnect/reload before apply never loses the payout.
    for (const auto& p : spaceext::ctx().sess->players()) {
        if (p.id == 0 || !rivals::valid_player(p.id))
            continue;
        if (dr.pending_payout[p.id] <= 0)
            continue;
        if (dr.pending_payout_stage[p.id] != rivals::Stage::None &&
            dr.pending_payout_stage[p.id] != rivals::Stage::Civ)
            continue;
        if (!rivals::peer_reads_faction(p.id))
            continue;
        bool emig_applied = g_emig_by_id.count(p.id) && g_emig_by_id[p.id].applied;
        bool has_roster = spacemap::roster_of(p.id) != nullptr;
        if (!guest_ready_for_civ_draft_payout(want_rivals, emig_applied, has_roster))
            continue;
        int32_t amt = space_draft_payout_money(dr.pending_payout[p.id]);
        if (amt <= 0)
            continue;
        uint32_t seq = 0;
        if (!g_draft_payout_tracker.prepare_send(p.id, amt, now, seq))
            continue;
        net::Writer w;
        w.u8((uint8_t)OP_GRANT_MONEY);
        write_i32(w, amt);
        w.u32(seq);
        if (rivals::send_faction_to(p.id, rivals::Stage::Space, wire::rivals_faction::SK_STAGE_CUSTOM, w)) {
            if (H && M)
                H->log(M, SK_INFO, "space_rivals: sent Civ draft payout raw=%d (+%d Sporebucks, seq=%u) to player %u",
                       (int)dr.pending_payout[p.id], (int)amt, (unsigned)seq, (unsigned)p.id);
        }
    }
}

static std::string current_world_key_lower()
{
    std::string w = modes::current_world_name();
    for (auto& c : w)
        c = (char)std::tolower((unsigned char)c);
    return w;
}

static void clear_campaign_home_state()
{
    g_homes.clear();
    g_relinquished_host_home_planet = 0;
    g_relinquished_host_home_star = 0;
    g_relinquished_host_planets.clear();
    g_emig_by_id.clear();
    g_my_emig = EmigrationRecord{};
    g_my_emig_pending = false;
    g_emig_sm.reset();
    g_active_world_host_planet = 0;
    g_recent_star_owners.clear();
}

static std::vector<SpaceNpcSnapshot> collect_local_npc_snapshots();

static void guest_sync_npc_rels(double now)
{
    if (spaceext::is_host() || !active() || !spaceext::connected() || own_world::space_other() ||
        emigration_in_progress() || now < g_next_npc_rels_sync)
        return;
    g_next_npc_rels_sync = now + 2.0;
    // Pass 3 (SGA-18): Decouple guest_sync_npc_rels from the 16-entry F9 UI cap, prioritizing
    // Allied and Hostile empires up to kMaxGuestNpcRels so Host never receives spurious 0x10 evictions.
    bool has_rival = spaceext::ctx().sess && spaceext::ctx().sess->players().size() >= 2;
    auto list = build_space_npc_list_capped(collect_local_npc_snapshots(), has_rival, kMaxGuestNpcRels);
    std::map<uint32_t, std::pair<uint8_t, std::string>> cur;
    for (const auto& e : list) {
        if (!is_valid_space_npc_pol_id(e.npc_id))
            continue;
        uint8_t flags = (uint8_t)((e.hostile ? 0x01 : 0) | (e.allied ? 0x02 : 0) | 0x04 |
                                  ((e.hostile && e.can_smooth) ? 0x08 : 0));
        cur[e.npc_id] = {flags, e.label};
    }
    bool sent_any = false;
    for (const auto& [pol, fl] : cur) {
        auto pit = g_last_sent_npc_rels.find(pol);
        if (pit != g_last_sent_npc_rels.end() && pit->second == fl.first)
            continue;
        net::Writer w;
        w.u8(kNpcRelSyncOp);
        w.u8(spaceext::my_id());
        w.u32(pol);
        write_i32(w, (int32_t)fl.first);
        write_str64(w, fl.second);
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
        g_last_sent_npc_rels[pol] = fl.first;
        sent_any = true;
    }
    for (auto it = g_last_sent_npc_rels.begin(); it != g_last_sent_npc_rels.end();) {
        if (cur.count(it->first)) {
            ++it;
            continue;
        }
        net::Writer w;
        w.u8(kNpcRelSyncOp);
        w.u8(spaceext::my_id());
        w.u32(it->first);
        write_i32(w, 0x10); // removed
        write_str64(w, "");
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
        it = g_last_sent_npc_rels.erase(it);
        sent_any = true;
    }
    if (!g_npc_rels_sync_sent && !sent_any) {
        net::Writer w;
        w.u8(kNpcRelSyncOp);
        w.u8(spaceext::my_id());
        w.u32(0u);
        write_i32(w, 0);
        write_str64(w, "");
        rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
    }
    g_npc_rels_sync_sent = true;
}

// ---- Tick & Session Lifecycle ----
static void tick(double now)
{
    if (!g_space_rivals_fix || !spaceext::connected())
        return;
    if (spaceext::is_host()) {
        disk_load_if_opened();
    } else if (g_emig_store_serial != 0) {
        // Machine previously hosted a Space world and joined a new session as Guest: drop cached Host store state.
        g_emig_store.by_key.clear();
        g_emig_store_world.clear();
        g_emig_store_serial = 0;
        g_chronicle_tracker.reset();
        g_finale.reset();
        g_finale_summary.clear();
    }

    // Deliver pending Civ -> Space draft payouts in BOTH Space Rivals and Space Together.
    // BUG-1625: wait until rivalry::budget_known() on Space Rivals guest so K_SET initial budget sync never wipes it.
    if (spaceext::in_space() && rivals::enabled()) {
        if (spaceext::is_host()) {
            host_deliver_civ_draft_payouts(now);
        } else if (g_queued_draft_money > 0 && !g_draft_money_pending && player_empire() &&
                   guest_can_apply_civ_draft_payout(spaceext::in_space(), own_world::space_other(),
                                                    stage_rivals_wanted(), spaceext::rivals(),
                                                    rivalry::budget_known(), g_my_emig.valid(),
                                                    g_emig_sm.home_created)) {
            g_draft_money_pending = true;
            H->run_outside_frame(apply_queued_draft_money_task, nullptr);
        }
    }

    if (!active())
        return;

    // SP-17: on the host, detect genuine save/campaign changes in the same session and clear stale
    // homeworld/relinquish state. Guests never use save filename for this because Spore renames an
    // emigrated guest's local save to '<new_home>.spo' when quitting to reload the host's '<orig_home>.spo'.
    if (spaceext::is_host()) {
        std::string wk = current_world_key_lower();
        if (!wk.empty()) {
            if (!g_active_space_world.empty() && wk != g_active_space_world)
                clear_campaign_home_state();
            g_active_space_world = wk;
        }
        void* emp = player_empire();
        uint32_t hp = readable(emp, 0xB8) ? F<uint32_t>(emp, 0xB4) : 0;
        if (hp && hp != 0xFFFFFFFFu) {
            if (g_active_world_host_planet && hp != g_active_world_host_planet) {
                clear_campaign_home_state();
                g_finale.reset();
                g_finale_summary.clear();
            }
            g_active_world_host_planet = hp;
        }
    }

    refresh_homes_from_rosters();

    // Ensure Space rivalry mode stays synced with rivals.h Space stage mode.
    if (spaceext::is_host() && !spaceext::rivals() && player_empire())
        rivals::sync_space_rivalry();

    // Host assigns & syncs guest emigrations and protected homeworlds periodically.
    if (spaceext::is_host())
        g_host_sync.request(now, true, spaceext::world_epoch(), run_host_sync, H->run_outside_frame);

    // BUG-1582: Host Civ -> Space homeworld cleanup (remove leftover foreign Civ vehicles and unify rival Civ cities).
    if (g_home_cleanup_fix && spaceext::is_host() && !world::cinematic_playing() && !g_home_cleanup_pending &&
        context() == 0) {
        uint32_t epoch = spaceext::world_epoch();
        if (epoch != g_home_cleanup_epoch) {
            g_home_cleanup_epoch = epoch;
            g_home_cleanup_start = 0.0;
            g_home_cleanup_last = 0.0;
            g_home_cleanup_done = false;
        }
        void* emp = player_empire();
        uint32_t hp = readable(emp, 0xB8) ? F<uint32_t>(emp, 0xB4) : 0;
        if (!g_home_cleanup_done && hp && hp != 0xFFFFFFFFu && active_planet_id() == hp) {
            if (g_home_cleanup_start <= 0.0)
                g_home_cleanup_start = now;
            if (now - g_home_cleanup_start > 20.0) {
                g_home_cleanup_done = true;
            } else if (now - g_home_cleanup_last >= 1.0) {
                g_home_cleanup_last = now;
                g_home_cleanup_pending = true;
                H->run_outside_frame(host_cleanup_homeworld_civ_leftovers_task, nullptr);
            }
        }
    }

    // Guest: drive 3-phase emigration state machine (CreateHome -> RelinquishHost -> TeleportHome),
    // ensuring deferred post-liftoff retry runs both relinquishing and jumping to the new homeworld (BUG-1555).
    if (!spaceext::is_host() && g_my_emig.valid() && !g_my_emig_pending && !own_world::space_other()) {
        uint32_t epoch = spaceext::world_epoch();
        void* emp = player_empire();
        uint32_t cur_hp = readable(emp, 0xB8) ? F<uint32_t>(emp, 0xB4) : 0;
        int cur_ctx = context();
        uint32_t act_pl = active_planet_id();
        uint32_t act_st = active_star_id();
        // Pass 2 (#320 #8b): Match relinquish_host_home_now's check for landing on any other owned Host colony
        // in emp+0x88 != new_home_star so needs_task() does not spin at 60 Hz until liftoff.
        bool on_other_host_colony = false;
        if (!g_emig_sm.host_relinquished && cur_ctx == 0 && act_st != 0 && act_st != g_my_emig.new_home_star &&
            readable(emp, 0x94)) {
            for (void* st : ptr_vec((uint8_t*)emp + 0x88, 1024)) {
                if (readable(st, 0x74) && F<uint32_t>(st, 0x70) == act_st) {
                    on_other_host_colony = true;
                    break;
                }
            }
        }
        if (g_emig_sm.needs_task(epoch, g_my_emig, cur_hp, cur_ctx, act_pl, act_st, on_other_host_colony) &&
            (!g_emig_sm.host_relinquished || now >= g_emig_teleport_retry_at)) {
            g_my_emig_pending = true;
            H->run_outside_frame(apply_guest_emigration_task, nullptr);
        } else if (g_emig_unlock_fix && g_emig_sm.can_unlock(epoch, g_my_emig, cur_hp) && g_emig_unlock_epoch != epoch &&
                   !g_emig_unlock_pending && !spaceext::hold_grants()) {
            g_emig_unlock_pending = true;
            H->run_outside_frame(apply_emig_unlocks_task, nullptr);
        }
    }

    // BUG-1681 / GD-23 / Pass 4 (SGA-10): drain queued Space Rivals money charges, unpaid Influence debt,
    // and NPC shifts outside Present (never on a Guest's personal solo Space save).
    if (!g_away_ops_pending && player_empire() &&
        allow_rivals_world_mutation(spaceext::is_host(), own_world::space_other())) {
        bool guest_money_work = !spaceext::is_host() &&
                                (g_queued_charge_money > 0 ||
                                 (g_inf_money_debt > 0 && readable(player_empire(), 0xD4) &&
                                  F<int32_t>(player_empire(), 0xD0) > 0));
        if (guest_money_work || !g_queued_npc_shifts.empty()) {
            g_away_ops_pending = true;
            H->run_outside_frame(drain_away_ops_task, nullptr);
        }
    }

    // GD-22 + Pass 3 (SGA-03) + Pass 4 (SGA-10): drain queued off-planet War colony losses only when at least one
    // queued loss is on a star != currently landed planet's star (never on a Guest's personal solo Space save).
    if (!g_pending_colony_losses.empty() && !g_colony_loss_pending && player_empire() &&
        allow_rivals_world_mutation(spaceext::is_host(), own_world::space_other())) {
        uint32_t landed_st = (context() == 0) ? (active_planet_id() & 0xFFFFFFu) : 0u;
        std::vector<uint32_t> pending_stars;
        pending_stars.reserve(g_pending_colony_losses.size());
        for (const auto& loss : g_pending_colony_losses)
            pending_stars.push_back(loss.star_id);
        if (has_drainable_colony_loss(pending_stars, landed_st)) {
            g_colony_loss_pending = true;
            H->run_outside_frame(drain_pending_colony_losses_task, nullptr);
        }
    }

    // Sync guest met NPC empire standing to Host so GD-41 SmoothOver and Protect validate server-side.
    if (!spaceext::is_host())
        guest_sync_npc_rels(now);

    // GD-43: Space Chronicle scoring hooks (new non-homeworld colonies +10 capped at 10, new NPC allies +20 once/NPC).
    if (now >= g_next_chronicle_scan) {
        g_next_chronicle_scan = now + 2.0;
        if (spaceext::is_host() || (!own_world::space_other() && !emigration_in_progress())) {
            auto cur_allies = allied_npc_pols();
            if (!g_allied_npcs_seeded) {
                g_allied_npcs_seeded = true;
                g_seen_allied_npcs.insert(cur_allies.begin(), cur_allies.end());
                if (spaceext::is_host())
                    g_chronicle_tracker.seed_allies(0, cur_allies);
            } else {
                for (uint32_t npc : cur_allies) {
                    if (g_seen_allied_npcs.insert(npc).second) {
                        if (spaceext::is_host()) {
                            int32_t pts = g_chronicle_tracker.note_ally(0, npc);
                            if (pts > 0)
                                rivals::add_chronicle_points(0, pts, "space npc ally");
                        } else {
                            net::Writer w;
                            w.u8((uint8_t)NPCREL_ALLY_CHRONICLE);
                            w.u8(spaceext::my_id());
                            w.u32(npc);
                            write_i32(w, 1);
                            write_str64(w, "");
                            rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
                        }
                    }
                }
            }
        }
        if (spaceext::is_host()) {
            for (uint8_t id : spacemap::roster_ids()) {
                if (!rivals::valid_player(id))
                    continue;
                const spacemap::Roster* r = spacemap::roster_of(id);
                if (!r)
                    continue;
                if (id > 0 && (!g_emig_by_id.count(id) || !g_emig_by_id[id].applied))
                    continue; // wait until guest emigration applies before seeding colony baseline
                if (!g_chronicle_tracker.baseline_set[id]) {
                    std::vector<uint32_t> init_pls;
                    if (r->home_planet)
                        init_pls.push_back(r->home_planet);
                    for (const auto& c : r->colonies)
                        if (c.planet)
                            init_pls.push_back(c.planet);
                    g_chronicle_tracker.seed_colonies(id, init_pls);
                } else {
                    for (const auto& c : r->colonies) {
                        bool is_home = (c.planet == r->home_planet) || g_homes.is_protected_planet(c.planet);
                        int32_t pts = g_chronicle_tracker.note_colony(id, c.planet, is_home);
                        if (pts > 0)
                            rivals::add_chronicle_points(id, pts, "space colony");
                    }
                }
            }
        }
    }

    // Passive influence trickle from allied NPC empires (11.4: small amount over time while allied).
    if (g_last_trickle <= 0.0)
        g_last_trickle = now;
    if (now - g_last_trickle >= kInfAllyTrickleSecs) {
        g_last_trickle = now;
        uint16_t allies = count_allied_npcs();
        if (allies > 0) {
            int32_t gain = (int32_t)std::min<int>(allies * kInfAllyTrickle, 20);
            if (spaceext::is_host()) {
                rivals::grant_influence(0, gain, "allied empires");
            } else {
                net::Writer w;
                w.u8((uint8_t)NPCREL_EARN_INF);
                w.u8(spaceext::my_id());
                w.u32(0);
                write_i32(w, gain);
                write_str64(w, "allied empires");
                rivals::send_faction_to(0, rivals::Stage::Space, wire::rivals_faction::SK_NPC_RELS, w);
            }
        }
    }

    update_race_progress(now);
}

static void reset_world_state(const lifecycle::Ctx* ctx = nullptr)
{
    g_host_sync = {};
    g_home_cleanup_epoch = 0;
    g_home_cleanup_start = 0.0;
    g_home_cleanup_last = 0.0;
    g_home_cleanup_done = false;
    g_home_cleanup_pending = false;
    g_emig_unlock_epoch = 0;
    g_emig_colony_pack_epoch = 0;
    g_emig_unlock_pending = false;
    g_emig_teleport_retry_at = 0.0;
    g_emig_teleport_retries = 0;
    g_core_star_id = 0;
    g_core_scan_next = 0.0;

    // SP-17: clear g_homes and g_relinquished_* on a genuine stage change (both roles) or save switch
    // (host only; an emigrated guest's local save filename legitimately flips between host and new home).
    if (ctx) {
        bool switched_to_other_stage =
            ctx->to_stage >= 0 && ctx->to_stage != stage_epoch::index_of(modes::kSpace);
        std::string wk = spaceext::is_host() ? current_world_key_lower() : std::string{};
        bool switched_save =
            spaceext::is_host() && !wk.empty() && !g_active_space_world.empty() && wk != g_active_space_world;
        if (switched_to_other_stage || switched_save) {
            clear_campaign_home_state();
            g_active_space_world = switched_to_other_stage ? "" : wk;
            g_queued_npc_shifts.clear();
            g_queued_charge_money = 0;
            g_queued_charge_epoch = 0;
            g_inf_money_debt = 0;
            g_inf_money_debt_epoch = 0;
            g_guest_inf_debt.clear();
            g_pending_colony_losses.clear();
            g_colony_loss_pending = false;
            g_chronicle_tracker.reset();
            g_finale.reset();
            g_finale_summary.clear();
            g_inf_earn_peer_cd.clear();
            g_inf_earn_peer_last.clear();
            g_seen_allied_npcs.clear();
            g_allied_npcs_seeded = false;
            g_guest_npc_rels.clear();
            g_guest_npc_rels_synced.clear();
            g_last_sent_npc_rels.clear();
            g_npc_rels_sync_sent = false;
            g_next_npc_rels_sync = 0.0;
            g_away_ops_pending = false;
        }
    }
}

LIFECYCLE_HOOK("space_rivals.world", lifecycle::kWorldChange, -35,
               [](const lifecycle::Ctx& c) { reset_world_state(&c); }, false);

// lifecycle-exempt: a Space feature (space_ext.h), run by spaceext::session_end_all from the spacecoop.session hook
static void on_session_end()
{
    g_host_sync = {};
    // BUG-1788 (SPACE-10): preserve g_emig_store, g_emig_store_world, and g_emig_store_serial across
    // on_session_end() so Host's subsequent Spore save (disk_save) persists Rivals guest homeworlds;
    // disk_load_if_opened() clears/reloads them when the world or store serial actually switches.
    g_emig_by_id.clear();
    g_guest_civ_cities.clear();
    g_my_emig = EmigrationRecord{};
    g_my_emig_pending = false;
    g_emig_sm.reset();
    g_relinquished_host_home_planet = 0;
    g_relinquished_host_home_star = 0;
    g_relinquished_host_planets.clear();
    g_active_space_world.clear();
    g_active_world_host_planet = 0;
    g_last_emig_notice.clear();
    g_homes.clear();
    g_inf_earn_cd.clear();
    g_inf_earn_peer_cd.clear();
    g_inf_earn_peer_last.clear();
    g_peer_share_serial.clear();
    g_guest_money.clear();
    g_queued_draft_money = 0;
    g_queued_draft_seq = 0;
    g_applied_draft_seqs.clear();
    g_draft_payout_tracker.clear();
    g_draft_money_pending = false;
    g_queued_npc_shifts.clear();
    g_queued_charge_money = 0;
    g_queued_charge_epoch = 0;
    g_inf_money_debt = 0;
    g_inf_money_debt_epoch = 0;
    g_guest_inf_debt.clear();
    g_pending_colony_losses.clear();
    g_colony_loss_pending = false;
    // Pass 4 (SGA-08): Preserve persisted g_finale and g_chronicle_tracker dedup sets across on_session_end()
    // alongside g_emig_store whenever Host has an active store serial so a post-disconnect Spore Save
    // (disk_save) writes the full v2 record instead of overwriting finale/chronicle state with zeros.
    if (should_preserve_rivals_store_on_session_end(g_emig_store_serial)) {
        g_chronicle_tracker.clear_baselines();
    } else {
        g_chronicle_tracker.reset();
        g_finale.reset();
        g_finale_summary.clear();
    }
    g_seen_allied_npcs.clear();
    g_allied_npcs_seeded = false;
    g_guest_npc_rels.clear();
    g_guest_npc_rels_synced.clear();
    g_last_sent_npc_rels.clear();
    g_npc_rels_sync_sent = false;
    g_next_npc_rels_sync = 0.0;
    g_next_chronicle_scan = 0.0;
    g_away_ops_pending = false;
    g_race_stats.clear();
    g_have_sent_stats = false;
    g_last_trickle = 0.0;
    g_core_star_id = 0;
    g_core_scan_next = 0.0;
    g_recent_star_owners.clear();
    reset_world_state();
}

// ---- UI rows (F9 Rivals / Race page & Space page) ----
static std::vector<rivals::UiRow> extra_rivals_ui_rows()
{
    std::vector<rivals::UiRow> rows;
    if (!active())
        return rows;
    bool ru = spaceext::russian();
    uint32_t kGold = 0xFFF2D479, kGreen = 0xFF7BE882, kCyan = 0xFF80D8FF;
    char buf[220];

    // Homeworld status (R5 + R7)
    if (void* emp = player_empire(); readable(emp, 0xB8)) {
        uint32_t hp = F<uint32_t>(emp, 0xB4);
        void* hrec = hp != 0xFFFFFFFFu ? planet_record(hp) : nullptr;
        std::string hname = hrec ? str16((uint8_t*)hrec + 0x18) : "";
        snprintf(buf, sizeof buf, ru ? "Родная планета: %s (защищена)" : "Homeworld: %s (protected)",
                 hname.empty() ? "-" : hname.c_str());
        rows.push_back({buf, "", nullptr, kCyan});
    }

    // Per-player Space race stats (11.3.5: money, colonies, stars, NPC allies, distance to core)
    rows.push_back({ru ? "Космос (гонка):" : "Space Race stats:", "", nullptr, kGold});
    const auto& race = rivals::race_state();
    for (const auto& p : spaceext::ctx().sess->players()) {
        if (!rivals::valid_player(p.id))
            continue;
        const auto& pr = race.players[p.id];
        snprintf(buf, sizeof buf,
                 ru ? "  %s: $%.0f | кол=%.0f зв=%u союз=%u ядро=%.0f"
                    : "  %s: $%.0f | col=%.0f stars=%u allies=%u core=%.0f pc",
                 p.name.c_str(), pr.secondary, pr.primary, (unsigned)pr.stat_a, (unsigned)pr.stat_b, pr.extra);
        rows.push_back({buf, "", nullptr, 0});
    }

    // Chronicle Galaxy Core Finale summary (11.7)
    if (g_finale.awarded && !g_finale_summary.empty()) {
        rows.push_back({g_finale_summary, "", nullptr, kGreen});
    }
    return rows;
}

// Collect all locally met Space NPC empires without the 16-entry UI cap (shared by F9 UI & guest_sync_npc_rels).
static std::vector<SpaceNpcSnapshot> collect_local_npc_snapshots()
{
    std::vector<SpaceNpcSnapshot> snaps;
    if (!active())
        return snaps;
    uint32_t me = my_pol();
    void* rm = rel_mgr();
    if (me == 0xFFFFFFFFu)
        return snaps;

    std::map<uint32_t, SpaceNpcSnapshot> by_pol;
    if (rm) {
        walk_map((uint8_t*)rm + 0x24, [&](void* node) {
            uint32_t a = F<uint32_t>(node, 0x10);
            uint32_t b = F<uint32_t>(node, 0x14);
            uint32_t npc = (a == me) ? b : ((b == me) ? a : 0);
            if (!npc || !is_npc_empire_pol(npc))
                return;
            void* e = empire_of(npc);
            if (!e)
                return;
            uint32_t flags = F<uint32_t>(node, 0x1C);
            float rel = a_CalcRel ? thiscall<float>(a_CalcRel, rm, npc, me, 0) : 0.0f;
            SpaceNpcSnapshot s;
            s.pol_id = npc;
            s.name = str16((uint8_t*)e + 0x3C);
            s.rel = std::isfinite(rel) ? rel : 0.0f;
            s.flag_war = (flags & 1u) != 0;
            s.flag_ally = (flags & 2u) != 0;
            by_pol[npc] = std::move(s);
        });
    }

    // Also include met/contacted empires from cPlayer (+0x11D8) that do not yet have a relationship record.
    if (void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr) {
        void* pl = readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
        if (pl && readable((uint8_t*)pl + 0x11D8, 8)) {
            uint32_t* b = F<uint32_t*>(pl, 0x11D8);
            uint32_t* e = F<uint32_t*>(pl, 0x11DC);
            if (b && e > b && e - b <= 40000 && readable(b, (size_t)(e - b) * 4)) {
                for (uint32_t* q = b; q + 1 < e; q += 2) {
                    if (!(q[1] & 0x22u))
                        continue; // 0x20 = met, 0x02 = contacted
                    uint32_t npc = q[0];
                    if (by_pol.count(npc) || !is_npc_empire_pol(npc))
                        continue;
                    void* emp = empire_of(npc);
                    if (!emp)
                        continue;
                    float rel = (rm && a_CalcRel) ? thiscall<float>(a_CalcRel, rm, npc, me, 0) : 0.0f;
                    SpaceNpcSnapshot s;
                    s.pol_id = npc;
                    s.name = str16((uint8_t*)emp + 0x3C);
                    s.rel = std::isfinite(rel) ? rel : 0.0f;
                    by_pol[npc] = std::move(s);
                }
            }
        }
    }

    snaps.reserve(by_pol.size());
    for (auto& [pol, s] : by_pol)
        snaps.push_back(std::move(s));
    return snaps;
}

// Live discovered Space NPC empires for the F9 Influence UI (TurnAgainst / Protect / SmoothOver, BUG-1555).
static std::vector<rivals::NpcUiEntry> space_npc_ui_list(uint8_t viewer)
{
    std::vector<rivals::NpcUiEntry> out;
    if (!spaceext::connected())
        return out;
    bool has_rival = spaceext::ctx().sess && spaceext::ctx().sess->players().size() >= 2;
    if (viewer != spaceext::my_id()) {
        // Host exposes each guest's synced NPC empire standing so rivals.cpp enforces Protect/SmoothOver server-side.
        if (spaceext::is_host() && stage_rivals_wanted()) {
            auto pit = g_guest_npc_rels.find(viewer);
            if (pit != g_guest_npc_rels.end()) {
                out.reserve(pit->second.size());
                for (const auto& [pol, gr] : pit->second) {
                    out.push_back({pol, gr.label, gr.allied, gr.hostile, has_rival, gr.allied,
                                   gr.hostile && gr.can_smooth});
                }
            }
        }
        return out;
    }
    auto built = build_space_npc_ui_list(collect_local_npc_snapshots(), has_rival);
    out.reserve(built.size());
    for (auto& it : built)
        out.push_back(
            {it.npc_id, std::move(it.label), it.allied, it.hostile, it.can_turn, it.can_protect, it.hostile && it.can_smooth});
    return out;
}

static std::vector<spaceext::Row> space_page_rows()
{
    std::vector<spaceext::Row> v;
    if (!active())
        return v;
    if (!g_last_emig_notice.empty())
        v.push_back({g_last_emig_notice, "", nullptr, 0xFF80D8FF});
    if (g_finale.awarded && !g_finale_summary.empty())
        v.push_back({g_finale_summary, "", nullptr, 0xFF7BE882});
    return v;
}

// ---- Status & Debug Console (`coop.space rivals ...`) ----
static std::string status()
{
    void* emp = player_empire();
    uint32_t hs = readable(emp, 0xB8) ? F<uint32_t>(emp, 0xB0) : 0;
    uint32_t hp = readable(emp, 0xB8) ? F<uint32_t>(emp, 0xB4) : 0;
    uint16_t hcities = (hp && hp != 0xFFFFFFFFu) ? count_cities_on(planet_record(hp), my_pol()) : 0;
    char buf[640];
    snprintf(buf, sizeof buf,
             "space_rivals: fix=%d relinq_fix=%d active=%d hooks=%d home_star=%u home_planet=%08X home_cities=%u "
             "emigrated=%d relinq_host=%08X teleported=%d homes=%u buster_blocked=%u capture_blocked=%u "
             "city_hp_restored=%u civ_veh_swept=%u civ_cities_unified=%u emig_unlocks=%u "
             "inf_applied=%u draft_payouts=%u finale_awarded=%d finale_first=%u finale_winner=%u",
             (int)g_space_rivals_fix, (int)g_relinquish_clean_fix, (int)active(), (int)g_hooks_ok,
             hs == 0xFFFFFFFFu ? 0u : hs, hp == 0xFFFFFFFFu ? 0u : hp, (unsigned)hcities,
             (int)(g_emig_sm.applied_planet != 0), g_relinquished_host_home_planet, (int)g_emig_sm.teleported,
             (unsigned)g_homes.total_count(), g_buster_blocked, g_capture_blocked, g_city_hp_restored,
             g_civ_vehicles_swept, g_civ_cities_unified, g_emig_unlocks_applied, g_inf_applied, g_draft_payouts,
             (int)g_finale.awarded, (unsigned)g_finale.first_player, (unsigned)g_finale.winner);
    return buf;
}

static std::string debug(const std::vector<std::string>& a)
{
    if (a.empty() || a[0] == "status") {
        std::string out = status() + "\n";
        if (!g_last_emig_notice.empty())
            out += "emig_notice=" + g_last_emig_notice + "\n";
        if (!g_finale_summary.empty())
            out += "finale_summary=" + g_finale_summary + "\n";
        return out;
    }
    if (a[0] == "homes") {
        refresh_homes_from_rosters();
        std::string out;
        char b[128];
        for (const auto& [pid, h] : g_homes.homes) {
            snprintf(b, sizeof b, "home player=%u star=%u planet=%08X\n", (unsigned)pid, h.star_id, h.planet_id);
            out += b;
        }
        for (const auto& [plid, h] : g_homes.offline_homes) {
            snprintf(b, sizeof b, "home offline star=%u planet=%08X\n", h.star_id, h.planet_id);
            out += b;
        }
        return out.empty() ? "no homes\n" : out;
    }
    if (a[0] == "emigrate") {
        if (!g_space_rivals_fix)
            return "rivals.space is off\n";
        if (a.size() >= 2) {
            uint16_t c = clamp_emig_cities(atoi(a[1].c_str()));
            if (a.size() >= 3) {
                uint8_t pid = (uint8_t)atoi(a[2].c_str());
                if (!rivals::valid_player(pid) || pid == 0)
                    return "error: invalid guest pid (expected 1..3)\n";
                set_guest_civ_cities(pid, c);
            } else {
                for (uint8_t pid = 1; pid < rivals::kMaxPlayers; pid++)
                    set_guest_civ_cities(pid, c);
            }
        }
        if (spaceext::is_host()) {
            g_emig_by_id.clear();
            g_emig_store.by_key.clear();
            host_ensure_guest_emigrations();
            return "emigration assigned (" + std::to_string(g_emig_by_id.size()) + " guests)\n";
        }
        EmigrationRecord dummy{};
        send_emig_msg(0, EMIG_REQ, dummy);
        return "emigration requested\n";
    }
    if (a[0] == "test_buster") {
        if (!spaceext::in_space() || !player_empire())
            return "not in space\n";
        // Tests R7 Planet Buster protection through BOTH real hooks: cToolManager_OnUseTool and cSimPlanetHighLOD_DestroyPlanet.
        uint32_t ap = active_planet_id();
        bool on_prot = is_protected_homeworld_planet(ap);
        uint32_t before = g_buster_blocked;
        // 1. Test real cSimPlanetHighLOD_DestroyPlanet hook if active planet is protected (never blow up unprotected planet in test!).
        void* sg = a_SpaceGame ? cdecl_call<void*>(a_SpaceGame) : nullptr;
        void* hlod = readable(sg, 0x58) ? F<void*>(sg, 0x54) : nullptr;
        bool tool_blocked = false;
        // 2. Test real cToolManager_OnUseTool hook using a Planet Buster tool object if present or via live inventory.
        void* inv = readable(sg, 0x44) ? F<void*>(sg, 0x40) : nullptr;
        void* tm = a_ToolMgr ? cdecl_call<void*>(a_ToolMgr) : nullptr;
        if (inv && tm && a_GetTool && a_OnUseTool && on_prot) {
            uint32_t key[3] = {kToolPlanetBuster, 0, 0};
            void* tool = thiscall<void*>(a_GetTool, inv, (const void*)key);
            if (!tool && a_AddItemByKey) {
                thiscall<void>(a_AddItemByKey, inv, (const void*)key);
                tool = thiscall<void*>(a_GetTool, inv, (const void*)key);
            }
            if (tool) {
                float pos[3] = {0, 0, 0};
                bool fired = thiscall<bool>(a_OnUseTool, tm, tool, (const float*)pos, 0);
                tool_blocked = !fired;
            }
        }
        if (hlod && a_DestroyPlanet && on_prot) {
            thiscall<void>(a_DestroyPlanet, hlod);
        }
        char b[200];
        snprintf(b, sizeof b, "test_buster: active_planet=%08X protected=%d tool_blocked=%d blocked_delta=%u total=%u\n",
                 ap, (int)on_prot, (int)tool_blocked, g_buster_blocked - before, g_buster_blocked);
        return b;
    }
    if (a[0] == "test_capture" && a.size() >= 2) {
        if (!spaceext::in_space() || !player_empire())
            return "not in space\n";
        // Tests R7 homeworld capture protection through the real hooked cEmpire::CaptureSystem(star, my_pol).
        uint32_t sid = (uint32_t)strtoul(a[1].c_str(), nullptr, 0);
        void* star = spacecoop::star_record(sid);
        if (!star || !a_CaptureSystem)
            return "no star\n";
        uint32_t owner_before = F<uint32_t>(star, 0x54);
        uint32_t before = g_capture_blocked;
        cdecl_call<void>(a_CaptureSystem, star, my_pol());
        uint32_t owner_after = F<uint32_t>(star, 0x54);
        char b[200];
        snprintf(b, sizeof b, "test_capture: star=%u owner %08X -> %08X blocked_delta=%u total=%u\n", sid, owner_before,
                 owner_after, g_capture_blocked - before, g_capture_blocked);
        return b;
    }
    if (a[0] == "npc") {
        // List up to 8 real NPC empires with their pol IDs and current relation to this player.
        void* sm = star_mgr();
        if (!sm)
            return "no star manager\n";
        std::string out;
        char b[160];
        int shown = 0;
        walk_map((uint8_t*)sm + 0x150, [&](void* node) {
            if (shown >= 8)
                return;
            uint32_t pol = F<uint32_t>(node, 0x10);
            void* e = F<void*>(node, 0x14);
            if (!e || !is_npc_empire_pol(pol))
                return;
            float rel = (rel_mgr() && a_CalcRel) ? thiscall<float>(a_CalcRel, rel_mgr(), pol, my_pol(), 0) : 0.0f;
            snprintf(b, sizeof b, "npc %08X '%s' rel=%.2f\n", pol, str16((uint8_t*)e + 0x3C).c_str(), rel);
            out += b;
            shown++;
        });
        return out.empty() ? "no npc empires\n" : out;
    }
    if (a[0] == "race") {
        std::string out;
        char b[160];
        if (spaceext::is_host()) {
            g_race_stats[0] = read_local_stats();
            for (const auto& [pid, s] : g_race_stats) {
                snprintf(b, sizeof b, "p%u money=%d colonies=%u stars=%u allies=%u dist=%.1f\n", (unsigned)pid,
                         (int)s.money, (unsigned)s.colonies, (unsigned)s.stars, (unsigned)s.allied_npcs,
                         s.dist_to_core);
                out += b;
            }
        } else {
            SpaceRaceStats s = read_local_stats();
            snprintf(b, sizeof b, "p%u money=%d colonies=%u stars=%u allies=%u dist=%.1f\n",
                     (unsigned)spaceext::my_id(), (int)s.money, (unsigned)s.colonies, (unsigned)s.stars,
                     (unsigned)s.allied_npcs, s.dist_to_core);
            out += b;
        }
        return out.empty() ? "no race stats\n" : out;
    }
    if (a[0] == "star" && a.size() >= 2) {
        uint32_t sid = (uint32_t)strtoul(a[1].c_str(), nullptr, 0);
        void* star = spacecoop::star_record(sid);
        if (!readable(star, 0x74))
            return "no star\n";
        uint32_t owner = F<uint32_t>(star, 0x54);
        uint32_t stech = F<uint32_t>(star, 0x4C);
        uint32_t sflags = F<uint32_t>(star, 0x5C);
        uint32_t max_ptech = 0;
        uint32_t p0_id = 0;
        size_t civs = 0;
        for (void* pr : planets_of(star)) {
            if (!readable(pr, 0x198))
                continue;
            uint32_t pt = F<uint32_t>(pr, 0x194);
            size_t cn = ptr_vec((uint8_t*)pr + 0x15C, 64).size();
            if (pt >= max_ptech && (cn > 0 || p0_id == 0)) {
                max_ptech = pt;
                p0_id = F<uint32_t>(pr, 0x184);
                civs = cn;
            }
        }
        char b[220];
        snprintf(b, sizeof b,
                 "star=%u owner=%08X star_tech=%u flags=%08X planet=%08X planet_tech=%u civs=%u relinq_fix=%d\n",
                 sid, owner, stech, sflags, p0_id, max_ptech, (unsigned)civs, (int)g_relinquish_clean_fix);
        return b;
    }
    if (a[0] == "test_core") {
        uint8_t pid = a.size() >= 2 ? (uint8_t)atoi(a[1].c_str()) : spaceext::my_id();
        on_core_entered(pid);
        return "test_core: awarded=" + std::to_string((int)g_finale.awarded) + " first=" +
               std::to_string((unsigned)g_finale.first_player) + " winner=" +
               std::to_string((unsigned)g_finale.winner) + "\n";
    }
    return "usage: coop.space rivals [status | homes | emigrate [cities [pid]] | test_buster | test_capture <star> | npc | race | test_core [id]]\n";
}

// ---- Initialization ----
static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    auto S = [](const char* n) { return H->sym(n); };
    a_StarMgr = S("Simulator::cStarManager::Get");
    a_GetEmpire = S("Simulator::cStarManager::GetEmpire");
    a_RequirePlanets = S("Simulator::cStarManager::RequirePlanetsForStar");
    a_GetPlanets = S("Simulator::cStarRecord::GetPlanetRecords");
    a_PlayerEmpire = S("Simulator::GetPlayerEmpire");
    a_PlayerEmpireID = S("Simulator::GetPlayerEmpireID");
    a_ActivePlanetRec = S("Simulator::GetActivePlanetRecord");
    a_ActiveStarRec = S("Simulator::GetActiveStarRecord");
    a_AddMoney = S("Simulator::cEmpire::AddMoney");
    a_AddStar = S("Simulator::cEmpire::AddStarOwnership");
    a_AddPlanet = S("SporeCoop::cEmpire_AddPlanet");
    a_SetHomePlanet = S("SporeCoop::cEmpire_SetHomePlanet");
    a_PlanetTech = S("SporeCoop::cPlanetRecord_SetTechLevel");
    a_FillPlanet = S("SporeCoop::cPlanetRecord_FillPlanetDataForTechLevel");
    a_GameAlloc = S("SporeCoop::GameAlloc");
    a_CityName = S("SporeCoop::cCityData_AllocName");
    a_CityCtor = S("SporeCoop::cCityData_ctor");
    a_AddCityData = S("SporeCoop::cCivData_AddCityData");
    a_Context = S("SporeCoop::Space_GetCurrentContext");
    a_SpacePlayerData = S("Simulator::SpacePlayerData::ptr");
    a_SpaceGame = S("Simulator::cSimulatorSpaceGame::Get");
    a_PlayerUFOGet = S("Simulator::cSimulatorPlayerUFO::Get");
    a_RelMgr = S("Simulator::cRelationshipManager::Get");
    a_ApplyRel = S("Simulator::cRelationshipManager::ApplyRelationship");
    a_CalcRel = S("Simulator::cRelationshipManager::CalculateRelationship");
    a_ToolMgr = S("Simulator::cToolManager::Get");
    a_GetTool = S("Simulator::cPlayerInventory::GetTool");
    a_AddItemByKey = S("Simulator::cPlayerInventory::AddItemByKey");

    a_OnUseTool = S("SporeCoop::cToolManager_OnUseTool");
    a_DestroyPlanet = S("SporeCoop::cSimPlanetHighLOD_DestroyPlanet");
    a_CaptureSystem = S("Simulator::cEmpire::CaptureSystem");
    a_TransferStar = S("SporeCoop::TransferStarOwnership");
    a_SetCaptureProgress = S("Simulator::cCity::SetCaptureProgress");
    a_DestroyCity = S("Simulator::cSimPlanetHighLOD::DestroyCity");
    a_NounMgr = S("Simulator::cGameNounManager::Get");
    a_NearRebuild = S("SporeCoop::SpaceNearStars_Rebuild");
    a_NearVt = S("SporeCoop::SpaceNearStars_vftable");
    a_GetAllCities = S("Simulator::cGameNounManager::GetAllCities");
    a_GetAllVehicles = S("Simulator::cGameNounManager::GetAllVehicles");
    a_DestroyInstance = S("Simulator::cGameNounManager::DestroyInstance");
    a_VehicleRemove = S("SporeCoop::Vehicle_Remove");
    a_CityChangeOwner = S("Simulator::cCity::ChangeOwner");
    a_CitySetPlayerOwned = S("SporeCoop::City_SetIsPlayerOwned");
    a_CivByPol = S("Simulator::cGameNounManager::GetCivilizationByPoliticalID");
    a_CombatantSetHealth = S("Simulator::cCombatant::SetHealth");
    a_MissionMgr = S("Simulator::cMissionManager::Get");
    a_SetFlightSchool = S("SporeCoop::MissionManager_SetFlightSchoolFinished");
    a_SetMission201 = S("SporeCoop::MissionManager_SetMission201Finished");
    a_MarkMissionCompleted = H->rebase(kEP1_MissionMgr_MarkCompleted);
    a_MsgMgrGet = S("App::IMessageManager::Get");
    a_KeyVecInsert = S("SporeCoop::KeyVector_InsertValue");
    a_PlantMgr = S("SporeCoop::PlantCargo_Manager");
    a_PlantFind = S("SporeCoop::PlantCargo_Template");
    a_PlantClass = S("SporeCoop::PlantCargo_SizeClass");
    a_CalcMaxTravelDistance = H->rebase(kEP1_PlayerUFO_CalcMaxTravelDistance);
    a_PlanetClearCiv = H->rebase(kEP1_PlanetRecord_ClearCivData);

    bool ok = true;
    if (a_OnUseTool)
        ok = H->hook_create(M, (void*)a_OnUseTool, (void*)&h_OnUseTool, (void**)&o_OnUseTool) == 0 && ok;
    if (a_DestroyPlanet)
        ok = H->hook_create(M, (void*)a_DestroyPlanet, (void*)&h_DestroyPlanet, (void**)&o_DestroyPlanet) == 0 && ok;
    if (a_CaptureSystem)
        ok = H->hook_create(M, (void*)a_CaptureSystem, (void*)&h_CaptureSystem, (void**)&o_CaptureSystem) == 0 && ok;
    if (a_TransferStar)
        ok = H->hook_create(M, (void*)a_TransferStar, (void*)&h_TransferStar, (void**)&o_TransferStar) == 0 && ok;
    if (a_SetCaptureProgress)
        ok = H->hook_create(M, (void*)a_SetCaptureProgress, (void*)&h_SetCaptureProgress,
                            (void**)&o_SetCaptureProgress) == 0 &&
             ok;
    if (a_DestroyCity)
        ok = H->hook_create(M, (void*)a_DestroyCity, (void*)&h_DestroyCity, (void**)&o_DestroyCity) == 0 && ok;
    g_hooks_ok = ok && o_OnUseTool && o_DestroyPlanet && o_CaptureSystem && o_TransferStar && o_SetCaptureProgress &&
                 o_DestroyCity;

    // Register MSG_RIVALS_FACTION (81) handler, NPC influence callback, and StageHooks for Stage::Space.
    rivals::register_faction_handler(rivals::Stage::Space, on_faction_msg);
    rivals::register_npc_influence_callback(rivals::Stage::Space, on_npc_influence);
    rivals::StageHooks hooks;
    hooks.on_buy_influence = on_buy_influence_space;
    hooks.on_extra_ui_rows = extra_rivals_ui_rows;
    hooks.on_npc_ui_list = space_npc_ui_list;
    rivals::register_stage_hooks(rivals::Stage::Space, std::move(hooks));

    H->log(M, g_hooks_ok ? SK_INFO : SK_WARN, "space_rivals: initialized (fix=%d hooks=%d)", (int)g_space_rivals_fix,
           (int)g_hooks_ok);
    return true;
}

static bool reg = spaceext::add({.name = "rivals",
                                 .kind_lo = 0,
                                 .kind_hi = 0,
                                 .init = init,
                                 .tick = tick,
                                 .on_message = nullptr,
                                 .on_session_end = on_session_end,
                                 .rows = space_page_rows,
                                 .status = status,
                                 .debug = debug});

} // namespace spacerivals
