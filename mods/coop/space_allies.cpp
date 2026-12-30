// Space feature "allies" (MSG_SPACE kinds 60..69): a partner's colonies as an allied empire in my
// copy of the galaxy (docs/re/space.md 15, docs/09-coop-design.md feature 4).
//
// Every player keeps the colonies of its own save. The colonies of a partner (space_map.h roster)
// appear in my galaxy as cities of a mirror empire "<partner>'s empire": its own political id, a
// cEmpire in the star manager, the stars owned by it (territory on the galaxy map), each colony
// planet at tech level 5 with the game's own record-level colony (cCivData + cCityData, the cities
// are generated when I land), allied with me (at war in rivals mode, spaceext::relation).
//
// Only stars nobody owns in my galaxy are mirrored (mine or an NPC empire's stay as they are: in
// the usual session my galaxy is a copy of the host's save, so the colonies the partner had when I
// joined are my own already). Every change is written down (the old fields of each star and
// planet) and undone before the game saves (hook on the save function) and when the session ends:
// a save never holds the mirror. A partner who leaves stays as a frozen ally until the session
// ends; a rejoin under the same name picks the mirror up again.
//
// Raids: the owner of a raided colony sends its raids (K_RAIDS, polled from the mission list). A
// partner on that planet in its own galaxy gets a raid of its own on the mirror colony (the game's
// `raid -start` code), fights it, and a win (K_DEFENDED) completes the owner's raid.
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include "call_guard.h"
#include "i18n.h"
#include "creations.h"
#include "designs.h"
#include "game.h"
#include "modes.h"
#include "net/compat.h"
#include "own_world.h"
#include "pause_guard_rt.h"
#include "rivals.h"
#include "savestrip.h"
#include "space_allies.h"
#include "space_ext.h"
#include "species_line.h"
#include "store.h"
#include "world.h"
#include "space_logic.h"
#include "space_map.h"
#include "space_rivals.h"
#include "space_rivals_logic.h"
#include "squadron.h"
#include "sporekit_game.hpp"
#include "wire/space_allies.h"
#include "wire/space_map.h"
#include "fixes.h"

using skg::cdecl_call;
using skg::thiscall;
using skg::vcall;

namespace spaceallies {

static const SkHost* H;
static SkMod* M;
static bool (*g_armada_planet_guard)(uint32_t) = nullptr;
void set_armada_planet_guard(bool (*fn)(uint32_t)) { g_armada_planet_guard = fn; }

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }
static bool readable(const void* p, size_t n) { return p && !IsBadReadPtr(p, n); }

enum Kind : uint8_t {
    K_RAIDS = 60,        // u8 n, n x {u32 PlanetID, u8 bombers}: the raids on my colonies right now
    K_DEFENDED = 61,     // u8 owner id, u32 PlanetID: I beat the raid on your colony (in my galaxy)
    K_PLACE_COLONY = 62, // u32 PlanetID, f32 pos[3]: live Space Together colony pod placement on the active planet
    K_KEPT_MIRRORS = 63, // host -> guests: offline/restoring kept guest colonies (BUG-1648)
};

// ---- symbols ----
static uintptr_t a_StarMgr, a_NextPol, a_GetEmpire, a_CreateEmpire, a_EmpireInit, a_AddStar, a_SetHomeStar,
    a_AddPlanet, a_SetSpecies, a_GetSpecies, a_PlanetTech, a_FillPlanet, a_MapErase, a_MapAt, a_HomeStarMap,
    a_RelMgr, a_RelMap, a_RelData, a_RelReset, a_EvIndex, a_AllyAdd, a_AllyRemove, a_EnemyAdd, a_EnemyRemove, a_StrAssign,
    a_Expand, a_PlayerEmpire, a_Color, a_NounMgr, a_GetData, a_MissionCb[4], a_SetState, a_StartRaid,
    a_Context, a_ActivePlanet, a_RequirePlanets, a_AllCities, a_GetPlanets, a_AddCivData, a_GetPlayer, a_FlagsAt, a_AllUFOs, a_TakeDamage, a_PlayerUFO, a_SpacePlayerData,
    a_SpaceGame, a_NearRebuild, a_NearVt, a_TransferStar, a_GameAlloc, a_GameFree, a_CityName, a_CityCtor, a_AddCityData,
    a_BuildingReserve, a_OrnamentReserve, a_CivDataDtor, a_ScoreStar,
    a_PickCreation, a_WriteCityData, a_PlaceColonyHit, a_ClearColonyArea, a_ColonySeqPtr,
    a_SimSingletonName, a_ColonySeqCtor, a_ColonySeqStart, a_PlaceColonyCb;

// Verified EP1 VAs (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// cCityData::mOrnaments::reserve(uint32_t cap): thiscall void(void* vec_at_0x90, uint32_t), ret 4 (0x34-byte POD stride)
constexpr uintptr_t kEP1_CityData_OrnamentReserve = 0x00FF1640u;
// cCivData::~cCivData(): thiscall void(void* civ), plain ret (destroys cities +0x3C and frees vectors)
constexpr uintptr_t kEP1_CivData_Dtor = 0x00FF2CE0u;
// cEmpireGrowthSim::ScoreStar(star, emp, out_rule, a4, a5): thiscall float(...), ret 0x14
constexpr uintptr_t kEP1_EmpireGrowthSim_ScoreStar = 0x00FE8E00u;

// ---- what each mirror changed (to undo it exactly) ----
struct StarSnap {
    uint32_t emp, tech, flags, species[3];
};
struct PlanetSnap {
    bool on = false;              // the mirror's colony is in the record now
    void* rec = nullptr;          // the cPlanetRecord, with our reference: the record stays in the
                                  // game's resource cache (the save writes every cached record,
                                  // also those of systems far away) and is restored by pointer
    uint32_t tech, flags;
    size_t civ_before;            // cCivData vector size before the mirror
    std::vector<void*> civ;       // the cCivData the mirror added (kept for the next apply)
    bool own = false;             // BUG-0543: a colony in my own star system: cities of my empire
    bool kept_host_home = false;  // BUG-1626: kept original civ[0] on relinquished host home/colony
    uint32_t city_blob_hash = 0;  // last partner city layout blob applied to this mirrored planet
};

struct RemoteRaid {
    uint8_t bombers = 0;
    uint32_t announcement = 0;
};

struct Mirror {
    std::string name;             // the partner's player name (the key: survives a rejoin)
    uint8_t id = 0;
    bool online = true;
    std::vector<uint32_t> wanted; // the partner's colonies (PlanetIDs), from its roster
    uint32_t color = 0;           // ARGB (spacemap::player_color)
    spaceext::Relation rel = spaceext::Relation::Ally;
    uint32_t contact_before = 0;  // cPlayer's flags for the mirror's political id before the mirror
    spaceext::Relation rel_on = spaceext::Relation::Ally; // the relation written into the game
    // applied state (valid while applied)
    bool applied = false;
    void* emp = nullptr;          // the cEmpire (kept alive by our reference, re-inserted on apply)
    void* galaxy = nullptr;       // the player's cEmpire when emp was made: another one = a reload (BUG-0038)
    uint32_t epoch = 0;           // spaceext::world_epoch() when emp was made: another one = a reload (BUG-0225)
    uint32_t pol = 0;
    std::map<uint32_t, StarSnap> stars;
    std::map<uint32_t, PlanetSnap> planets;
    std::map<uint32_t, std::string> skipped; // PlanetID -> why not mirrored
    std::map<uint32_t, RemoteRaid> raids;            // current raids by planet
    std::map<uint32_t, uint32_t> helper_announcements; // planet -> owner's raid announcement when we started fighting there
    // partner species, UFO key and culture-set designs applied to m.emp (cleared on reset_empire)
    void* species_set = nullptr;
    bool species_is_partner = false;
    uint32_t species_key_seen = 0;
    uint32_t ufo_key_seen = 0;
    uint32_t ufo_set[3] = {};
    uint32_t host_culture_seen = 0;
    bool host_culture_pending = false;
    std::map<uint32_t, std::array<uint32_t, 3>> culture_orig;
    std::map<uint32_t, std::array<uint32_t, 3>> culture_set;
};
static std::map<std::string, Mirror> g_m;
static bool g_ok, g_hold;            // g_hold: no apply (unmirrored for a save, until g_reapply_at)
static double g_reapply_at, g_next_sync, g_next_raid_scan, g_last_raids_sent, g_next_appearance_check;
static bool g_line_reg = species::on_change("space.allies", [](uint8_t) { g_next_sync = 0; });
static uint32_t g_roster_seen = ~0u;
static uint32_t g_saves, g_unmirrors, g_applies, g_raids_started, g_raids_won, g_raids_completed, g_growth_blocked;
struct AnnouncedRaid {
    spacelogic::ColonyRaid raid;
    uint32_t number = 0;
    bool operator==(const AnnouncedRaid&) const = default;
};
static std::map<uint32_t, AnnouncedRaid> g_my_raids_sent;
static uint32_t g_next_raid_number;
static bool g_defended_raid_fix = true;
COOP_FIX("allies.defended_raid", "BUG-1977", g_defended_raid_fix,
         "space: a delayed defense can complete only the original raid on a colony");
static std::string g_last;
static std::string hex(uint32_t v);
static uint32_t g_npc_stars_taken, g_npc_stars_refused; // BUG-1151 (colonize)
static uint32_t g_cities_read, g_cities_applied, g_cities_made; // BUG-1151 (cities_read / cities_apply)
static std::set<void*> g_aborted; // my raids I aborted (pointers only compared)
static bool g_aborted_fix = true;  // coop.space allies abortedfix 0: the set is never pruned (BUG-0136, tests)
COOP_FIX("allies.aborted", "BUG-0136", g_aborted_fix, "space: a won raid on a partner's colony does not count as aborted");
static bool g_end_pending;        // the session ended while I was on a mirror planet
// BUG-1036 (BUG-0038 trigger 5): the session ended on a mirror planet (g_end_pending), then the player left Space (the
// menu, a load): the tick returned outside Space before the pending end, so the old partners stayed in g_m; back in
// Space in a new session the pending end was dropped ("the mirrors are wanted again") and the old partners' colonies
// came back as frozen allies in the new galaxy. Now the pending end finishes outside Space once no mirror is applied
// (the galaxy went: nothing to undo), and a new session in Space ends the old mirrors first. Off: as 0.7.13.
static bool g_end_pending_fix = true;
COOP_FIX("space.allies_end_pending", "BUG-1036", g_end_pending_fix,
         "space: the old partners' mirrors go when a session ended on a mirror planet and the player left Space");
static uint32_t g_end_pending_done;
// BUG-0543: a partner's colony in a star system that is mine here (we start as one empire: the home
// system and every colony both had at the join are shared) was not shown at all ("your own star
// system"): in my game the planet stayed free, and I could found a colony of my own on it. Now it is
// a record-level colony of my empire (the star has one owner), undone before every save like the
// mirror. Off: skipped (before).
static bool g_own_star_fix = true;
COOP_FIX("allies.own_star", "BUG-0543", g_own_star_fix, "space: a partner's colony in a star system of mine is a colony here too");
// BUG-1635: set_relation() previously wrote only the Ally bit flag without any positive relationship score,
// allowing partner mirror empires to drift into "not friends / hostile" relations and triggering hostile AI quests.
static bool g_keep_friendly_fix = true;
COOP_FIX("allies.keep_friendly", "BUG-1635", g_keep_friendly_fix,
         "space: maintain positive allied relationship score on partner mirror empires so they never turn hostile");
static uint32_t g_ally_rel_boosts;
// BUG-1638: in Space Together, when a partner places a Colony Incredi-Pak on the same planet we are landed on,
// replay the native drop pod immediately instead of deferring mirroring until we leave the planet; also keep offline
// and restoring kept colonies mirrored on Host so reload gaps never hide colonies or expose their stars to NPCs.
static bool g_place_colony_fix = true;
COOP_FIX("allies.live_place_colony", "BUG-1638", g_place_colony_fix,
         "space: replay partner Colony Incredi-Pak drops live when both players are on the same planet in Space Together");
static bool g_keep_mirror_fix = true;
COOP_FIX("allies.keep_stored_mirrors", "BUG-1638", g_keep_mirror_fix,
         "space: keep stored/restoring guest colonies mirrored on Host across reloads to preserve visibility and block NPC expansion");
static uint32_t g_live_colonies_placed;
static bool g_applying_place_colony = false;
CALL_GUARD("space_allies.applying_place_colony", g_applying_place_colony); // BUG-1735: SEH recovery
static spacelogic::EpochQueue<wire::space_allies::PlaceColony> g_pending_place_colonies;
constexpr size_t kPendingPlaceColoniesMax = 64;
static bool g_place_colony_queued = false;
static void end_all();
static void forget_all();
static std::map<uint32_t, double> g_raid_quiet; // PlanetID -> no new raid of mine there before

// ---------------- game helpers ----------------
static void* star_mgr() { return a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr; }
static void* player_empire() { return a_PlayerEmpire ? cdecl_call<void*>(a_PlayerEmpire) : nullptr; }
static uint32_t my_pol()
{
    void* e = player_empire();
    return readable(e, 0x88) ? F<uint32_t>(e, 0x84) : 0xFFFFFFFFu;
}
static int context() { return spaceext::in_space() && a_Context ? cdecl_call<int>(a_Context) : -1; } // BUG-1881
static void* active_planet_record()
{
    void* p = spaceext::in_space() && a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
    return readable(p, 0x140) ? F<void*>(p, 0x13C) : nullptr;
}

static void* empire_of(uint32_t pol)
{
    void* sm = star_mgr();
    return sm && a_GetEmpire && pol != 0xFFFFFFFFu ? thiscall<void*>(a_GetEmpire, sm, pol) : nullptr;
}

static std::vector<void*> ptr_vec(void* v, size_t max = 4096)
{
    std::vector<void*> out;
    if (!readable(v, 8))
        return out;
    void** b = F<void**>(v, 0);
    void** e = F<void**>(v, 4);
    if (!b || e <= b || (size_t)(e - b) > max || !readable(b, (e - b) * 4))
        return out;
    out.assign(b, e);
    return out;
}

// the planets of a star: cStarRecord::GetPlanetRecords loads them (resources 0x5220CB8 from the
// save's planet DB or the cache) when the star's vector +0x84 was emptied; a star never visited
// (+0xAC planet count 0) gets them generated (docs/re/space.md 15.4)
static std::vector<void*> planets_of(void* s)
{
    if (!F<uint8_t>(s, 0xAC) && a_RequirePlanets)
        thiscall<void>(a_RequirePlanets, star_mgr(), s, 0);
    void* v = a_GetPlanets ? thiscall<void*>(a_GetPlanets, s) : (uint8_t*)s + 0x84;
    return ptr_vec(v, 64);
}

static void* planet_record(uint32_t planet)
{
    void* s = spacecoop::star_record(planet & 0xFFFFFFu);
    if (!s)
        return nullptr;
    auto v = planets_of(s);
    uint32_t i = planet >> 24;
    if (i >= v.size() || !readable(v[i], 0x1A4) || F<uint32_t>(v[i], 0x184) != planet)
        return nullptr;
    return v[i];
}

// the loaded cPlanet of a record (cStarManager +0x50 vector, docs/re/space.md 9.1), null if none
static void* loaded_planet(void* rec)
{
    void* sm = star_mgr();
    for (void* p : ptr_vec((uint8_t*)sm + 0x50, 64))
        if (readable(p, 0x140) && F<void*>(p, 0x13C) == rec)
            return p;
    return nullptr;
}
static void planet_set_pol(void* rec, uint32_t pol)
{
    // BUG-1626: never call SetPoliticalID(0xFFFFFFFFu) on a loaded cPlanet: it calls ConvertPlanetOwner
    // (0x00C73940) which overwrites star+0x54 and civ[0]+0x14 with 0xFFFFFFFF.
    if (pol == 0xFFFFFFFFu)
        return;
    void* p = loaded_planet(rec);
    if (p && readable((uint8_t*)p + 0xD4, 0x34))
        vcall<void>((uint8_t*)p + 0xD4, 0x48 / 4, pol); // cGameData::SetPoliticalID
}

static uint32_t blob_fnv1a(const std::vector<uint8_t>& b)
{
    if (b.empty())
        return 0;
    uint32_t h = 2166136261u;
    for (uint8_t c : b) {
        h ^= c;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static uint32_t hash_host_culture(const std::vector<designs::Val>& hc)
{
    if (hc.empty())
        return 0;
    uint32_t h = 2166136261u;
    for (const auto& w : hc) {
        uint32_t vals[4] = {w.key, w.v[0], w.v[1], w.v[2]};
        for (uint32_t x : vals) {
            h ^= x;
            h *= 16777619u;
        }
    }
    return h ? h : 1u;
}

static bool planet_needs_city_sanitize(void* rec)
{
    if (!readable(rec, 0x168))
        return false;
    for (void* civ : ptr_vec((uint8_t*)rec + 0x15C, 32)) {
        if (!readable(civ, 0x48))
            continue;
        for (void* c : ptr_vec((uint8_t*)civ + 0x3C, 64)) {
            if (!readable(c, 0x20))
                continue;
            if (spaceallies::city_pose_needs_sanitize(F<float>(c, 0x00), F<float>(c, 0x04), F<float>(c, 0x08),
                                                      F<float>(c, 0x0C), F<float>(c, 0x10), F<float>(c, 0x14),
                                                      F<float>(c, 0x18)))
                return true;
        }
    }
    return false;
}

static std::string cities_apply_into(void* rec, void* civ, const std::vector<uint8_t>& blob, bool check_active,
                                     bool preserve_spice);

static void str_assign(void* s, const std::u16string& v)
{
    if (a_StrAssign)
        thiscall<void>(a_StrAssign, s, v.data(), v.data() + v.size());
}

static std::u16string utf16(const std::string& s)
{
    std::u16string o;
    for (size_t i = 0; i < s.size();) {
        uint32_t c = (uint8_t)s[i];
        int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (n > 1)
            c &= (0xFF >> (n + 1));
        for (int k = 1; k < n && i + k < s.size(); k++)
            c = c << 6 | ((uint8_t)s[i + k] & 0x3F);
        i += n;
        if (c >= 0x10000) {
            c -= 0x10000;
            o += (char16_t)(0xD800 + (c >> 10));
            o += (char16_t)(0xDC00 + (c & 0x3FF));
        } else
            o += (char16_t)c;
    }
    return o;
}

// the game's 12 empire colours (ids 0x53DBCF3.. as UpdateAndGetColor uses them): the nearest one
static uint32_t palette_id(uint32_t argb)
{
    uint32_t best = 0x53DBCF3u;
    float bd = 1e9f;
    for (uint32_t i = 0; i < 12 && a_Color; i++) {
        float* c = cdecl_call<float*>(a_Color, 0x53DBCF3u + i);
        if (!readable(c, 12))
            continue;
        float d = 0;
        for (int k = 0; k < 3; k++) {
            float want = ((argb >> (16 - 8 * k)) & 0xFF) / 255.f;
            d += (c[k] - want) * (c[k] - want);
        }
        if (d < bd)
            bd = d, best = 0x53DBCF3u + i;
    }
    return best;
}

// relationship flags (+4 of the data: bit 0 war, bit 1 ally), both directions; the entry is made
// by ResetRelationship when missing (docs/re/space.md 15.3)
static void rel_flags(uint32_t a, uint32_t b, uint32_t set, uint32_t clear)
{
    void* rm = a_RelMgr ? cdecl_call<void*>(a_RelMgr) : nullptr;
    if (!rm)
        return;
    for (int dir = 0; dir < 2; dir++) {
        uint32_t x = dir ? b : a, y = dir ? a : b;
        void* map = thiscall<void*>(a_RelMap, rm, x, y);
        void* d = map ? thiscall<void*>(a_RelData, rm, map, x, y) : nullptr;
        if (!d && set) {
            thiscall<void>(a_RelReset, rm, x, y);
            map = thiscall<void*>(a_RelMap, rm, x, y);
            d = map ? thiscall<void*>(a_RelData, rm, map, x, y) : nullptr;
        }
        if (readable(d, 8))
            F<uint32_t>(d, 4) = (F<uint32_t>(d, 4) & ~clear) | set;
    }
}

// cPlayer (cGameNounManager +0x74) keeps per political id the flags of the contact: 0x2 contacted
// (PlayerContactedEmpire), 0x4 aware (EmpireIsAwareOfPlayer). An empire not contacted greets the
// player on arrival in its territory with an envoy (cEmpire 0xC31690 -> first contact comm event),
// and the first contact resets the relationship: "Your alliance with ... has been severed".
static uint32_t* contact_flags(uint32_t pol)
{
    void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
    void* pl = nm && a_GetPlayer ? thiscall<void*>(a_GetPlayer, nm) : nullptr;
    if (!readable(pl, 0x11F0) || !a_FlagsAt)
        return nullptr;
    uint32_t key = pol;
    return thiscall<uint32_t*>(a_FlagsAt, (uint8_t*)pl + 0x11D8, &key);
}

static void boost_ally_score(uint32_t m_pol, uint32_t mp)
{
    if (!g_keep_friendly_fix || !spaceext::in_space() || !a_EvIndex || !a_RelMgr || !a_RelMap || !a_RelData)
        return;
    void* rm = cdecl_call<void*>(a_RelMgr);
    if (!rm)
        return;
    // Write a positive diplomacy event directly into cRelationshipData::mEvents (+0x08) via RelEventMap_Index
    // without calling ApplyRelationship or CalculateRelationship (both call cEmpire::GetWeaponryLevel, which
    // faults on bare mirror empires or during Space exit).
    constexpr uint32_t kAllyEv = 0x0526E51Fu;
    bool boosted = false;
    for (int dir = 0; dir < 2; dir++) {
        uint32_t x = dir ? mp : m_pol, y = dir ? m_pol : mp;
        void* map = thiscall<void*>(a_RelMap, rm, x, y);
        void* d = map ? thiscall<void*>(a_RelData, rm, map, x, y) : nullptr;
        if (!d) {
            thiscall<void>(a_RelReset, rm, x, y);
            map = thiscall<void*>(a_RelMap, rm, x, y);
            d = map ? thiscall<void*>(a_RelData, rm, map, x, y) : nullptr;
        }
        if (!readable(d, 0x10))
            continue;
        float score = F<float>(d, 0);
        if (!should_boost_ally_score(g_keep_friendly_fix, true, score))
            continue;
        uint32_t ev = kAllyEv;
        float* v = thiscall<float*>(a_EvIndex, (uint8_t*)d + 8, &ev);
        if (v) {
            *v = 100.0f;
            F<float>(d, 0) = 100.0f;
            boosted = true;
        }
    }
    if (boosted)
        g_ally_rel_boosts++;
}

static void set_relation(Mirror& m, bool on)
{
    void* me = player_empire();
    if (!me || !m.emp)
        return;
    if (uint32_t* f = contact_flags(m.pol)) {
        if (on) {
            m.contact_before = *f;
            *f |= 0x6;
        } else
            *f = m.contact_before;
    }
    uint32_t mp = F<uint32_t>(me, 0x84);
    bool war = m.rel == spaceext::Relation::War, ally = m.rel == spaceext::Relation::Ally;
    if (on) {
        rel_flags(m.pol, mp, war ? 1 : ally ? 2 : 0, 3);
        if (ally) {
            if (g_keep_friendly_fix) {
                thiscall<void>(a_EnemyRemove, me, m.emp);
                thiscall<void>(a_EnemyRemove, m.emp, me);
            }
            thiscall<void>(a_AllyAdd, me, m.emp);
            thiscall<void>(a_AllyAdd, m.emp, me);
            boost_ally_score(m.pol, mp);
        } else if (war) {
            thiscall<void>(a_EnemyAdd, me, m.emp);
            thiscall<void>(a_EnemyAdd, m.emp, me);
            // Pass 2 (#278 #25): Clear any leftover +100 ally score when switching to War so
            // native attitude/alliance helpers never see a hostile mirror with +100 score.
            if (a_RelMgr && a_RelReset) {
                if (void* rm = cdecl_call<void*>(a_RelMgr)) {
                    thiscall<void>(a_RelReset, rm, m.pol, mp);
                    thiscall<void>(a_RelReset, rm, mp, m.pol);
                    rel_flags(m.pol, mp, 1, 3);
                }
            }
        } else {
            // Pass 2 (#278 #25): Clear leftover ally score when transitioning to Neutral.
            if (a_RelMgr && a_RelReset) {
                if (void* rm = cdecl_call<void*>(a_RelMgr)) {
                    thiscall<void>(a_RelReset, rm, m.pol, mp);
                    thiscall<void>(a_RelReset, rm, mp, m.pol);
                    rel_flags(m.pol, mp, 0, 3);
                }
            }
        }
    } else {
        rel_flags(m.pol, mp, 0, 3);
        thiscall<void>(a_AllyRemove, me, m.emp);
        thiscall<void>(a_AllyRemove, m.emp, me);
        thiscall<void>(a_EnemyRemove, me, m.emp);
        thiscall<void>(a_EnemyRemove, m.emp, me);
    }
}

bool is_ally_mirror_pol(uint32_t pol)
{
    if (!pol || pol == 0xFFFFFFFFu)
        return false;
    for (const auto& [n, m] : g_m)
        if (m.applied && m.pol == pol && m.rel == spaceext::Relation::Ally)
            return true;
    return false;
}

uint32_t mirror_pol_of(uint8_t player_id)
{
    for (const auto& [n, m] : g_m)
        if (m.online && m.id == player_id && m.applied && m.pol && m.pol != 0xFFFFFFFFu)
            return m.pol;
    return 0xFFFFFFFFu;
}

static std::string empire_name(const Mirror& m)
{
    return m.name + spaceext::tr("'s empire");
}

// BUG-0038: after a reload of the galaxy the mirror's cEmpire and political id belong to the old
// galaxy. ensure_empire put that object back into the new galaxy's map at the old id, where a real
// NPC empire of the new galaxy may live (ids come from the reloaded counter), with the old galaxy's
// star records still in its +0x88. Now the mirror starts over: a new cEmpire with an id of the new
// galaxy. The old object is not released (our reference is its last one, and its destructor would
// release the old galaxy's records): one cEmpire leaks per reload. `coop.space allies reloadfix 0`
// restores the old reuse (tests).
static bool g_reload_fix = true;
COOP_FIX("allies.reload", "BUG-0038", g_reload_fix, "space: the allies mirror starts over with a new cEmpire after a reload");
// BUG-0225: the player's cEmpire of a reloaded galaxy can have the freed old one's address; the
// Space world epoch (spaceext::world_epoch: a load or the galaxy menu shows non-Space frames) sees
// the reload whatever the address. `allies.reload_id` off: the pointer compare alone (0.7.3.0).
static bool g_reload_id_fix = true;
COOP_FIX("allies.reload_id", "BUG-0225", g_reload_id_fix, "space: a galaxy reload is seen by the Space world epoch, not the cEmpire address");
static uint32_t g_reload_resets;
static bool g_same_galaxy; // tests (allies samegalaxy 1): the new player cEmpire has the old one's address
// BUG-0838 (class BUG-0426): a mirror unmirrored before a reload of the world (a save on the way to the galaxy menu,
// `allies remove`) kept its snapshots: the old world's cPlanetRecord (our reference) and the cCivData the mirror had
// added to it. The first apply in the new world swapped the record (the old one released: our reference was its
// last, so it went with the cities it held) and put the kept cCivData pointers of the old world into the new world's
// record (AddCivData): freed objects in a planet the game draws and saves. Now the snapshots go with the galaxy (a
// reset of the empire forgets them) and the kept cities belong to the record they came from (another record of that
// planet: made again). Old (`coop.fix allies.snap_world off`): kept and re-added.
static bool g_snap_world_fix = true;
COOP_FIX("allies.snap_world", "BUG-0838", g_snap_world_fix, "space: after a reload of the world the allies mirror never puts the old world's cities into a planet of the new one (possible crash when landing there)");
static uint32_t g_snaps_dropped;
static void forget(Mirror& m);
static void reset_empire(Mirror& m)
{
    // a save also takes the unmirrored cEmpire out of the map (it is put back on the next apply):
    // only another player cEmpire (or another Space world) means another galaxy; none (the menu) =
    // not known yet
    void* pe = player_empire();
    if (!g_reload_fix || !m.emp || !pe)
        return;
    if ((pe == m.galaxy || g_same_galaxy) && !(g_reload_id_fix && m.epoch && m.epoch != spaceext::world_epoch()))
        return;
    m.emp = nullptr;
    m.galaxy = nullptr;
    m.epoch = 0;
    m.pol = 0;
    m.contact_before = 0;
    m.rel_on = spaceext::Relation::Ally;
    m.species_set = nullptr;
    m.species_is_partner = false;
    m.species_key_seen = 0;
    m.ufo_key_seen = 0;
    memset(m.ufo_set, 0, sizeof m.ufo_set);
    m.host_culture_seen = 0;
    m.host_culture_pending = false;
    m.culture_orig.clear();
    m.culture_set.clear();
    g_reload_resets++;
    if (g_snap_world_fix && !m.applied && !m.planets.empty()) { // BUG-0838: the old galaxy's snapshots go with it
        g_snaps_dropped += (uint32_t)m.planets.size();
        forget(m);
    }
}

// the mirror's cEmpire in the star manager: made once (then kept alive by our reference and put
// back into the map on every apply), so nothing in the game ever sees it freed
static bool ensure_empire(Mirror& m)
{
    void* sm = star_mgr();
    if (!sm)
        return false;
    if (m.emp && empire_of(m.pol) == m.emp)
        return true;
    // not in the map any more: after a save, or the galaxy was reloaded (also after a save on the
    // way to the menu unmirrored it, so no "applied" check saw the reload)
    reset_empire(m);
    if (!m.emp) {
        uint32_t pol = thiscall<uint32_t>(a_NextPol, sm, 1);
        void* e = thiscall<void*>(a_CreateEmpire, sm, pol); // new cEmpire, inserted into +0x150
        if (!readable(e, 0x158))
            return false;
        vcall<void>(e, 0); // our own reference (AddRef)
        thiscall<void>(a_EmpireInit, e, pol, 0);
        m.emp = e;
        m.pol = pol;
        m.galaxy = player_empire();
        m.epoch = spaceext::world_epoch();
    } else {
        uint32_t key = m.pol;
        void** slot = thiscall<void**>(a_MapAt, (uint8_t*)sm + 0x150, &key);
        if (!slot)
            return false;
        if (*slot != m.emp) {
            vcall<void>(m.emp, 0);
            void* old = *slot;
            *slot = m.emp;
            if (old)
                vcall<void>(old, 1);
        }
    }
    F<uint32_t>(m.emp, 0x10) = palette_id(m.color);
    str_assign((uint8_t*)m.emp + 0x3C, utf16(empire_name(m)));
    F<uint32_t>(m.emp, 0xB0) = 0xFFFFFFFFu; // home star: set by the first star
    F<uint32_t>(m.emp, 0xB4) = 0xFFFFFFFFu;
    return true;
}

static void erase_from_vec(void* vec, void* p)
{
    void** b = F<void**>(vec, 0);
    void** e = F<void**>(vec, 4);
    for (void** it = b; it && it < e; it++)
        if (*it == p) {
            memmove(it, it + 1, (e - it - 1) * sizeof(void*));
            F<void**>(vec, 4) = e - 1;
            vcall<void>(p, 1); // the vector's reference
            return;
        }
}

// BUG-0543: SpacePlayerData +0x20 is the player's colony list (vector<cPlanet*>, a reference each:
// vt+0xBC AddRef, vt+0xC0 Release), filled by cEmpire_AddPlanet (0x1022040): take rec's planet out
static void remove_colony(void* rec)
{
    void* spd = a_SpacePlayerData ? *(void**)a_SpacePlayerData : nullptr;
    if (!readable(spd, 0x2C))
        return;
    void** b = F<void**>(spd, 0x20);
    void** e = F<void**>(spd, 0x24);
    if (!b || e < b || e - b > 4096 || !readable(b, (e - b) * 4))
        return;
    for (void** it = b; it < e; it++)
        if (readable(*it, 0x140) && F<void*>(*it, 0x13C) == rec) {
            void* p = *it;
            memmove(it, it + 1, (e - it - 1) * sizeof(void*));
            F<void**>(spd, 0x24) = e - 1;
            vcall<void>(p, 0xC0 / 4); // the list's reference
            return;
        }
}

static void restore_planet(Mirror& m, uint32_t id)
{
    auto it = m.planets.find(id);
    if (it == m.planets.end() || !it->second.on)
        return;
    it->second.on = false;
    // Pass 3 (SGA-03): Never wipe cCivData or revert fields on a rival star conquered by local player.
    uint32_t sid = id & 0xFFFFFFu;
    void* star = spacecoop::star_record(sid);
    uint32_t cur_owner = readable(star, 0x58) ? F<uint32_t>(star, 0x54) : 0xFFFFFFFFu;
    uint32_t snap_owner = m.stars.count(sid) ? m.stars[sid].emp : 0xFFFFFFFFu;
    if (should_skip_mirror_restore_for_owner(it->second.own, cur_owner, snap_owner, my_pol())) {
        it->second.civ.clear();
        it->second.kept_host_home = false;
        return;
    }
    if (void* rec = it->second.rec) {
        PlanetSnap& s = it->second;
        auto civ = ptr_vec((uint8_t*)rec + 0x15C, 64);
        // keep what the mirror added (re-added on the next apply); never freed: a loaded planet may
        // still point at its cities
        s.civ.assign(civ.begin() + std::min(s.civ_before, civ.size()), civ.end());
        void** b = F<void**>(rec, 0x15C);
        F<void**>(rec, 0x160) = b + std::min(s.civ_before, civ.size());
        if (should_restore_host_home_civ(s.kept_host_home, m.online ? m.id : (uint8_t)0xFF,
                                         spacerivals::is_relinquished_host_home(id), s.civ_before)) {
            uint32_t mp = my_pol();
            for (size_t i = 0; i < std::min(s.civ_before, civ.size()); i++)
                if (readable(civ[i], 0x18))
                    F<uint32_t>(civ[i], 0x14) = mp;
        }
        s.kept_host_home = false;
        if (s.own)
            remove_colony(rec);
        F<uint32_t>(rec, 0x194) = s.tech;
        F<uint32_t>(rec, 0x2C) = s.flags;
        if (restore_planet_pol_needed(s.own))
            planet_set_pol(rec, my_pol()); // (the planets of a star of mine carry my pol; never pass 0xFFFFFFFFu)
    }
}

static void restore_star(Mirror& m, uint32_t id)
{
    auto it = m.stars.find(id);
    if (it == m.stars.end())
        return;
    if (void* s = spacecoop::star_record(id)) {
        StarSnap& z = it->second;
        uint32_t cur_owner = readable(s, 0x58) ? F<uint32_t>(s, 0x54) : 0xFFFFFFFFu;
        // Pass 3 (SGA-03): Guard against reverting a star conquered by local player back to unowned tech-0.
        if (should_skip_mirror_restore_for_owner(false, cur_owner, z.emp, my_pol())) {
            if (m.emp)
                erase_from_vec((uint8_t*)m.emp + 0x88, s);
            return;
        }
        F<uint32_t>(s, 0x54) = z.emp;
        F<uint32_t>(s, 0x4C) = z.tech;
        F<uint32_t>(s, 0x5C) = z.flags;
        memcpy((uint8_t*)s + 0x74, z.species, 12);
        if (m.emp)
            erase_from_vec((uint8_t*)m.emp + 0x88, s); // cEmpire::mStars
    }
}

static void free_detached_civs(std::vector<void*>& civs);

// Pass 3 (SGA-03): Detach conquered rival mirror star/planets from mirror tables without restoring
// star/planet fields or freeing the winner's conquered cCivData.
void release_captured_mirror_star(uint32_t star_id, uint32_t /*new_pol*/)
{
    if (!star_id)
        return;
    void* star = spacecoop::star_record(star_id);
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    for (auto& [n, m] : g_m) {
        bool touched = false;
        if (m.stars.erase(star_id) > 0) {
            if (m.emp && star)
                erase_from_vec((uint8_t*)m.emp + 0x88, star);
            touched = true;
        }
        for (auto it = m.planets.begin(); it != m.planets.end();) {
            if ((it->first & 0xFFFFFFu) == star_id && !it->second.own) {
                if (!it->second.on && !it->second.civ.empty() && it->second.rec != ap)
                    free_detached_civs(it->second.civ);
                else
                    it->second.civ.clear(); // Winner's rec+0x15C now owns the conquered cCivData.
                if (it->second.rec)
                    vcall<void>(it->second.rec, 1);
                it = m.planets.erase(it);
                touched = true;
            } else {
                ++it;
            }
        }
        m.wanted.erase(std::remove_if(m.wanted.begin(), m.wanted.end(),
                                      [star_id](uint32_t pid) { return (pid & 0xFFFFFFu) == star_id; }),
                       m.wanted.end());
        for (auto it = m.raids.begin(); it != m.raids.end();)
            it = ((it->first & 0xFFFFFFu) == star_id) ? m.raids.erase(it) : std::next(it);
        for (auto it = m.helper_announcements.begin(); it != m.helper_announcements.end();)
            it = ((it->first & 0xFFFFFFu) == star_id) ? m.helper_announcements.erase(it) : std::next(it);
        if (touched && H && M)
            H->log(M, SK_INFO, "allies: detached conquered mirror star %u from '%s'", star_id, m.name.c_str());
    }
}

// Pass 2 (#278 P2 #4): Destroy and free a detached cCivData* via Spore's cCivData::~cCivData
// (EP1 0x00FF2CE0) + GeneralAllocator::delete_ (matching cPlanetRecord::ClearCivData 0x00B8DFB0).
static void free_civ_data(void* civ)
{
    if (!civ || !a_CivDataDtor || !a_GameFree || !readable(civ, 0x50))
        return;
    thiscall<void>(a_CivDataDtor, civ);
    uint8_t* cb = (uint8_t*)civ;
    if (readable(cb - 4, 4) && *(const uint32_t*)(cb - 4) != 0)
        cdecl_call<void>(a_GameFree, civ);
}

static void free_detached_civs(std::vector<void*>& civs)
{
    for (void* c : civs)
        free_civ_data(c);
    civs.clear();
}

// drop the snapshots (after a reload of the galaxy, or once undone): our references go
static void forget(Mirror& m)
{
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    for (auto& [id, p] : m.planets) {
        if (!p.on && !p.civ.empty() && p.rec != ap)
            free_detached_civs(p.civ);
        else
            p.civ.clear();
        if (p.rec)
            vcall<void>(p.rec, 1);
    }
    m.planets.clear();
    m.stars.clear();
}

// BUG-1144: the Space game keeps a list of the stars near the current one that an empire owns (cSimulatorSpaceGame +0x30
// -> +0x7C, star flag 0x10 or 0x20; rebuilt by 0xFE6A50 only on the game's own star messages, docs/re/space.md#space-near-stars).
// The NPC visitor spawn 0x1009070 picks a star of that list and calls 0xC32810 on GetEmpire(its owner), with no null
// check: the game never lists a star nobody owns. unapply() gives the mirror's star back to nobody (a save, the
// session's end) while the list still holds it: the next visitor spawn faulted at 0xC32817 (data 0xB8). After the stars
// are restored the list is rebuilt the way the game rebuilds it. `coop.fix allies.near_rebuild off`: the list keeps the
// star until the game's next rebuild (entering another system).
static bool g_near_fix = true;
COOP_FIX("allies.near_rebuild", "BUG-1144", g_near_fix,
         "space: after the allies mirror goes (a save, the end of the session) the game's list of owned stars nearby is "
         "rebuilt without its star (possible crash when an NPC ship would visit)");
static uint32_t g_near_rebuilds;
// BUG-1484 (audit SPC-5): apply() gives a star back to its old owner (usually nobody) when the partner's colony there is
// lost or blocked and nothing else of the mirror uses it, but only unapply() rebuilt the list above: with the star
// visited (in the list) the next NPC visitor spawn could pick it and fault at 0xC32817 (BUG-1144's crash). Now apply()
// rebuilds the list too after it gave a star back. `coop.fix allies.apply_near_rebuild off`: 0.7.16.1.
static bool g_apply_near_fix = true;
COOP_FIX("allies.apply_near_rebuild", "BUG-1484", g_apply_near_fix,
         "space: when a partner's colony goes from the allies mirror its star leaves the game's list of owned stars nearby "
         "(possible crash when an NPC ship would visit)");
static uint32_t g_apply_star_back;

static void* near_stars()
{
    void* sg = a_SpaceGame ? cdecl_call<void*>(a_SpaceGame) : nullptr;
    void* ns = readable(sg, 0x34) ? F<void*>(sg, 0x30) : nullptr; // (`near` is a macro of windows.h)
    return readable(ns, 0x84) && a_NearVt && F<uintptr_t>(ns, 0) == a_NearVt ? ns : nullptr;
}

static void rebuild_near()
{
    if (!g_near_fix || !a_NearRebuild || !spaceext::in_space())
        return;
    if (void* ns = near_stars()) {
        thiscall<void>(a_NearRebuild, ns);
        g_near_rebuilds++;
    }
}

// undo everything of one mirror (the cEmpire leaves the star manager, our reference keeps it)
static void unapply(Mirror& m)
{
    if (!m.applied)
        return;
    m.applied = false;
    void* sm = star_mgr();
    if (!m.emp || !sm || empire_of(m.pol) != m.emp) { // the galaxy was reloaded: nothing of ours is left
        forget(m);
        reset_empire(m);
        return;
    }
    set_relation(m, false);
    for (auto& [id, s] : m.planets)
        restore_planet(m, id);
    bool had_stars = !m.stars.empty();
    for (auto& [id, s] : m.stars)
        restore_star(m, id);
    m.stars.clear();
    uint32_t key = m.pol;
    thiscall<void>(a_HomeStarMap, sm, m.pol, (void*)nullptr); // home star map +0x12C: erase
    thiscall<int>(a_MapErase, (uint8_t*)sm + 0x150, &key);   // the empire map: erase (releases its ref)
    g_unmirrors++;
    if (had_stars)
        rebuild_near(); // BUG-1144: no star of nobody in the game's list of owned stars nearby
}

static bool add_star(Mirror& m, void* s)
{
    uint32_t id = F<uint32_t>(s, 0x70);
    if (m.stars.count(id))
        return true;
    StarSnap z;
    z.emp = F<uint32_t>(s, 0x54);
    z.tech = F<uint32_t>(s, 0x4C);
    z.flags = F<uint32_t>(s, 0x5C);
    memcpy(z.species, (uint8_t*)s + 0x74, 12);
    m.stars[id] = z;
    F<uint32_t>(s, 0x54) = m.pol;
    if (z.emp == 0xFFFFFFFFu) {
        F<int>(s, 0x4C) = 5;
        F<uint32_t>(s, 0x5C) |= 0x100u;
        // BUG-1703: populate star species key immediately from mirror's active profile so no intermediate
        // cStarRecord_GetSpeciesProfile call before apply_mirror_appearance sees a tech-5 star with {0,0,0}.
        if (F<uint32_t>(s, 0x74) == 0 && m.species_set && readable((uint8_t*)m.species_set + 0x504, 12))
            memcpy((uint8_t*)s + 0x74, (uint8_t*)m.species_set + 0x504, 12);
    }
    thiscall<void>(a_AddStar, m.emp, s);
    if (F<uint32_t>(m.emp, 0xB0) == 0xFFFFFFFFu)
        thiscall<void>(a_SetHomeStar, m.emp, s);
    return true;
}

static const std::vector<uint8_t>* mirror_city_blob(const Mirror& m, uint32_t planet)
{
    if (m.online && m.id < net::kMaxPlayers) {
        if (const auto* b = spacemap::partner_city_blob(m.id, planet))
            return b;
    }
    return spacemap::partner_city_blob_by_name(m.name, planet);
}

static void add_planet(Mirror& m, void* rec)
{
    uint32_t id = F<uint32_t>(rec, 0x184);
    PlanetSnap& s = m.planets[id];
    if (s.on)
        return;
    s.on = true;
    if (s.rec != rec) {
        if (g_snap_world_fix && s.rec && !s.civ.empty()) { // BUG-0838: the kept cities are the other record's
            free_detached_civs(s.civ);
            g_snaps_dropped++;
        }
        vcall<void>(rec, 0); // AddRef
        if (s.rec)
            vcall<void>(s.rec, 1);
        s.rec = rec;
    }
    s.tech = F<uint32_t>(rec, 0x194);
    s.flags = F<uint32_t>(rec, 0x2C);
    s.civ_before = ptr_vec((uint8_t*)rec + 0x15C, 64).size();
    cdecl_call<void>(a_PlanetTech, rec, 5);
    bool keep_host_home = (m.online && m.id == 0 && spacerivals::is_relinquished_host_home(id) && s.civ_before > 0);
    s.kept_host_home = keep_host_home;
    const std::vector<uint8_t>* pblob = mirror_city_blob(m, id);
    uint32_t pblob_hash = pblob ? blob_fnv1a(*pblob) : 0u;
    if (keep_host_home) {
        if (!s.civ.empty())
            free_detached_civs(s.civ);
        F<uint32_t>(rec, 0x2C) |= 0x40;
        if (pblob && pblob_hash != s.city_blob_hash) {
            auto c0 = ptr_vec((uint8_t*)rec + 0x15C, 64);
            if (!c0.empty() && cities_apply_into(rec, c0[0], *pblob, true, false).empty())
                s.city_blob_hash = pblob_hash;
        }
    } else if (!s.civ.empty()) { // the cities of the last apply
        void* first_civ = s.civ[0];
        for (void* c : s.civ)
            thiscall<void>(a_AddCivData, rec, c);
        s.civ.clear(); // rec + 0x15C now owns these cCivData pointers
        F<uint32_t>(rec, 0x2C) |= 0x40;
        size_t existing = readable(first_civ, 0x48) ? ptr_vec((uint8_t*)first_civ + 0x3C, 64).size() : 0;
        if (pblob && should_reapply_partner_cities(pblob_hash, s.city_blob_hash, existing) &&
            cities_apply_into(rec, first_civ, *pblob, true, false).empty())
            s.city_blob_hash = pblob_hash;
    } else {
        cdecl_call<void>(a_FillPlanet, rec, 5); // cCivData of the star's empire + its cCityData
        bool applied_blob = false;
        if (pblob) {
            auto cnew = ptr_vec((uint8_t*)rec + 0x15C, 64);
            if (cnew.size() > s.civ_before &&
                cities_apply_into(rec, cnew[s.civ_before], *pblob, false, false).empty()) {
                s.city_blob_hash = pblob_hash;
                applied_blob = true;
            }
        }
        if (!applied_blob || planet_needs_city_sanitize(rec))
            spacerivals::sanitize_planet_cities(rec); // BUG-1617: FillPlanetDataForTechLevel leaves pos=(0,0,0) -> 0x00BBD808
    }
    auto civ = ptr_vec((uint8_t*)rec + 0x15C, 64);
    for (size_t i = keep_host_home ? 0 : s.civ_before; i < civ.size(); i++)
        if (readable(civ[i], 0x18))
            F<uint32_t>(civ[i], 0x14) = m.pol;
    thiscall<void>(a_AddPlanet, m.emp, rec);
    planet_set_pol(rec, m.pol);
}

// a colony of the partner in my own star system: record-level, my empire's cities, in my colony list
// (cEmpire_AddPlanet; without it the HUD of a planet of tech 5 that is not on the list read an empire
// it could not find: 4 faults at 0x107453A in the first try); the undo takes it out of the list again
static void add_planet_own(Mirror& m, void* rec)
{
    uint32_t id = F<uint32_t>(rec, 0x184);
    PlanetSnap& s = m.planets[id];
    if (s.on)
        return;
    s.on = true;
    s.own = true;
    s.kept_host_home = false;
    if (s.rec != rec) {
        if (g_snap_world_fix && s.rec && !s.civ.empty()) { // BUG-0838: the kept cities are the other record's
            free_detached_civs(s.civ);
            g_snaps_dropped++;
        }
        vcall<void>(rec, 0); // AddRef
        if (s.rec)
            vcall<void>(s.rec, 1);
        s.rec = rec;
    }
    s.tech = F<uint32_t>(rec, 0x194);
    s.flags = F<uint32_t>(rec, 0x2C);
    s.civ_before = ptr_vec((uint8_t*)rec + 0x15C, 64).size();
    cdecl_call<void>(a_PlanetTech, rec, 5);
    const std::vector<uint8_t>* pblob = mirror_city_blob(m, id);
    uint32_t pblob_hash = pblob ? blob_fnv1a(*pblob) : 0u;
    if (!s.civ.empty()) {
        void* first_civ = s.civ[0];
        for (void* c : s.civ)
            thiscall<void>(a_AddCivData, rec, c);
        s.civ.clear(); // rec + 0x15C now owns these cCivData pointers
        F<uint32_t>(rec, 0x2C) |= 0x40;
        size_t existing = readable(first_civ, 0x48) ? ptr_vec((uint8_t*)first_civ + 0x3C, 64).size() : 0;
        if (pblob && should_reapply_partner_cities(pblob_hash, s.city_blob_hash, existing) &&
            cities_apply_into(rec, first_civ, *pblob, true, false).empty())
            s.city_blob_hash = pblob_hash;
    } else {
        cdecl_call<void>(a_FillPlanet, rec, 5); // cCivData of the star's empire (mine) + its cCityData
        bool applied_blob = false;
        if (pblob) {
            auto cnew = ptr_vec((uint8_t*)rec + 0x15C, 64);
            if (cnew.size() > s.civ_before &&
                cities_apply_into(rec, cnew[s.civ_before], *pblob, false, false).empty()) {
                s.city_blob_hash = pblob_hash;
                applied_blob = true;
            }
        }
        if (!applied_blob || planet_needs_city_sanitize(rec))
            spacerivals::sanitize_planet_cities(rec); // BUG-1617: FillPlanetDataForTechLevel leaves pos=(0,0,0) -> 0x00BBD808
    }
    uint32_t pol = my_pol();
    auto civ = ptr_vec((uint8_t*)rec + 0x15C, 64);
    for (size_t i = s.civ_before; i < civ.size(); i++)
        if (readable(civ[i], 0x18))
            F<uint32_t>(civ[i], 0x14) = pol;
    thiscall<void>(a_AddPlanet, player_empire(), rec);
    planet_set_pol(rec, pol);
}

static const char* kOwnStar = "your own star system";
static bool g_reapplying_landed = false;
CALL_GUARD("space_allies.reapplying_landed", g_reapplying_landed); // Pass 3 (PRB-04)
static uint32_t g_landed_reapply_planet = 0; // Pass 4 (SGA-01)
static uint32_t g_saving_own_mirror_planet = 0; // Pass 4 (SGA-06)
static bool g_mirror_save_strip_fix = true;
COOP_FIX("allies.mirror_save_strip", "BUG-1675", g_mirror_save_strip_fix,
         "space: temporarily unapply a landed partner mirror empire around SaveGame so synthetic mirror state never leaks into saves");

// why a partner's colony in my own star system can not be shown here ("" = it can)
static std::string own_blocked(Mirror& m, uint32_t planet, void* rec)
{
    if (!g_own_star_fix || spaceext::rivals())
        return kOwnStar;
    bool on = m.planets.count(planet) && m.planets[planet].on;
    if (!on && F<uint32_t>(rec, 0x194) >= 4)
        return "a colony or civilization here already"; // a colony we both have: shared
    void* ap = active_planet_record();
    if (ap == rec && context() == 0 && !on && !g_reapplying_landed)
        return "you are on this planet now (it changes when you leave)";
    return "";
}

// why a colony of the partner can not be one of the mirror's here ("" = it can)
static std::string blocked(Mirror& m, uint32_t planet, void*& rec, void*& star)
{
    rec = planet_record(planet);
    star = rec ? spacecoop::star_record(planet & 0xFFFFFFu) : nullptr;
    if (!rec || !star)
        return "not in this galaxy";
    uint32_t owner = F<uint32_t>(star, 0x54);
    if (m.stars.count(planet & 0xFFFFFFu))
        owner = m.stars[planet & 0xFFFFFFu].emp;
    if (owner == my_pol())
        return kOwnStar;
    if (owner != 0xFFFFFFFFu)
        return "a star system of another empire here";
    if (F<uint32_t>(star, 0x5C) & 3)
        return "a home star";
    bool on = m.planets.count(planet) && m.planets[planet].on;
    bool relinq = (m.online && m.id == 0 && spacerivals::is_relinquished_host_home(planet));
    if (!on && !relinq && F<uint32_t>(rec, 0x194) >= 4)
        return "a civilization lives there";
    void* ap = active_planet_record();
    if (ap == rec && context() == 0 && !on && !g_reapplying_landed)
        return "you are on this planet now (it changes when you leave)";
    return "";
}

static bool is_temp_instance(uint32_t inst)
{
    uint32_t hi = inst & 0xFF000000u;
    return (hi == 0x7B000000u || hi == 0x7C000000u || hi == 0x7D000000u) && (inst & 0x00FFFFFFu) != 0;
}

// Resolve partner pid's own species profile (Civ/Tribe/Creature species line, then creations::player_species),
// falling back to player_empire()'s species only while the partner's species is not ready yet.
static void* resolve_partner_species(uint8_t pid, bool& from_partner)
{
    from_partner = false;
    if (pid < net::kMaxPlayers) {
        // BUG-1679: also resolve partner's Civ/Space outfit in Rivals mode under creature.mode host.
        if (species::own_mode() || spaceext::rivals() || spacerivals::active() || rivals::config().any_rivals()) {
            creations::Key sk = species::key(pid, species::Stage::Civ);
            if (sk.instance && creations::key_known(sk)) {
                if (void* sp = game::species_by_key({sk.instance, sk.type, sk.group})) {
                    game::model_baked({sk.instance, sk.type, sk.group}, true);
                    from_partner = true;
                    return sp;
                }
            }
        }
        creations::Key ck = creations::player_key(pid, creations::kCreature);
        if (ck.instance && creations::key_known(ck)) {
            if (void* sp = creations::player_species(pid)) {
                game::model_baked({ck.instance, ck.type, ck.group}, true);
                from_partner = true;
                return sp;
            }
        }
    }
    return player_empire() ? thiscall<void*>(a_GetSpecies, player_empire()) : nullptr;
}

// Apply partner species, spacecraft key (cEmpire::mUFOKey +0xB8), and building/vehicle designs
// (cEmpire::mCultureSet +0x108) to the mirror empire.
static void apply_mirror_appearance(Mirror& m, bool force_species)
{
    if (!m.emp)
        return;
    // Pass 3 (SGA-19): Offline frozen mirrors keep their previously applied species/designs and never
    // read a potentially reused player slot ID.
    uint8_t active_id = (m.online && m.id < net::kMaxPlayers) ? m.id : (uint8_t)0xFF;
    if (active_id < net::kMaxPlayers || !m.species_set) {
        bool from_partner = false;
        void* want_sp = resolve_partner_species(active_id, from_partner);
        if (want_sp && (force_species || want_sp != m.species_set)) {
            thiscall<void>(a_SetSpecies, m.emp, want_sp);
            m.species_set = want_sp;
            m.species_is_partner = from_partner;
        }
        if (active_id < net::kMaxPlayers)
            m.species_key_seen = creations::player_key(active_id, creations::kCreature).instance;
        str_assign((uint8_t*)m.emp + 0x3C, utf16(empire_name(m))); // SetSpeciesProfile renames it
    }
    if (active_id >= net::kMaxPlayers)
        return;

    if (readable((uint8_t*)m.emp + 0xB8, 12)) {
        creations::Key uk = creations::player_key(active_id, creations::kUfo);
        if (uk.instance && creations::key_known(uk)) {
            m.ufo_key_seen = uk.instance;
            creations::Model um = creations::ensure_model(uk, creations::kMkUfo);
            if (um.key.instance) {
                uint32_t k[3] = {um.key.instance, um.key.type, um.key.group};
                if (memcmp((uint8_t*)m.emp + 0xB8, k, 12) != 0)
                    memcpy((uint8_t*)m.emp + 0xB8, k, 12);
                memcpy(m.ufo_set, k, 12);
            }
        }
    }

    if (a_PickCreation && readable((uint8_t*)m.emp + 0x108, 0x20)) {
        std::set<uint32_t> active_dids;
        auto write_design = [&](uint32_t did, const creations::Key& resolved, creations::ModelKind mk) {
            creations::Model dm = creations::ensure_model(resolved, mk);
            creations::Key target = dm.key.instance ? dm.key : resolved;
            if (!target.instance)
                return;
            std::array<uint32_t, 3> want_k = {target.instance, target.type, target.group};
            uint32_t* slot = thiscall<uint32_t*>(a_PickCreation, (uint8_t*)m.emp + 0x108, did);
            if (!readable(slot, 12))
                return;
            if (!m.culture_orig.count(did))
                m.culture_orig[did] = {slot[0], slot[1], slot[2]};
            if (slot[0] != want_k[0] || slot[1] != want_k[1] || slot[2] != want_k[2]) {
                slot[0] = want_k[0];
                slot[1] = want_k[1];
                slot[2] = want_k[2];
                m.culture_set[did] = want_k;
            }
            active_dids.insert(did);
        };
        for (uint32_t did : species::design_ids(active_id)) {
            creations::Key dk = species::design(active_id, did);
            if (!dk.instance || !creations::key_known(dk))
                continue;
            creations::ModelKind mk = dk.type == 0x2399BE55u ? creations::kMkBuilding : creations::kMkVehicle;
            write_design(did, dk, mk);
        }
        // Host's building/vehicle designs come from wsync civ_design (designs::host_culture()), not species::design_ids(0).
        if (active_id == 0 && !spaceext::is_host()) {
            const auto hc = designs::host_culture();
            m.host_culture_seen = hash_host_culture(hc);
            m.host_culture_pending = false;
            for (const auto& w : hc) {
                if (!w.v[0] || active_dids.count(w.key))
                    continue;
                bool is_bld = (w.v[1] == 0x2399BE55u) || w.key == 0x99E92F05u || w.key == 0x4E3F7777u ||
                              w.key == 0x47C10953u || w.key == 0x72C49181u;
                creations::ModelKind mk = is_bld ? creations::kMkBuilding : creations::kMkVehicle;
                bool wait = false;
                creations::Key resolved = creations::host_design({w.v[0], w.v[1], w.v[2]}, mk, &wait);
                if (wait) {
                    m.host_culture_pending = true;
                    continue;
                }
                write_design(w.key, resolved, mk);
            }
        }
        // Restore any design entry that the partner cleared or that is no longer active (e.g. host mode).
        for (auto it = m.culture_set.begin(); it != m.culture_set.end();) {
            uint32_t did = it->first;
            if (active_dids.count(did) || (active_id == 0 && m.host_culture_pending)) {
                ++it;
                continue;
            }
            if (auto oit = m.culture_orig.find(did); oit != m.culture_orig.end()) {
                uint32_t* slot = thiscall<uint32_t*>(a_PickCreation, (uint8_t*)m.emp + 0x108, did);
                if (readable(slot, 12)) {
                    slot[0] = oit->second[0];
                    slot[1] = oit->second[1];
                    slot[2] = oit->second[2];
                }
            }
            it = m.culture_set.erase(it);
        }
    }
}

static void apply(Mirror& m)
{
    if (!g_ok || !spaceext::in_space() || !star_mgr() || !player_empire())
        return;
    if (m.applied && (!m.emp || empire_of(m.pol) != m.emp)) { // a reload threw it away
        m.applied = false;
        forget(m);
        reset_empire(m);
    }
    m.skipped.clear();
    std::vector<std::pair<void*, void*>> todo;
    std::vector<void*> own_todo;
    std::set<uint32_t> want;
    for (uint32_t p : m.wanted) {
        void *rec, *star;
        std::string why = blocked(m, p, rec, star);
        if (why == kOwnStar && (why = own_blocked(m, p, rec)).empty()) {
            want.insert(p);
            own_todo.push_back(rec);
            continue;
        }
        if (!why.empty()) {
            m.skipped[p] = why;
            continue;
        }
        want.insert(p);
        todo.push_back({star, rec});
    }
    // Pass 4 (SGA-01): When re-applying the landed mirror immediately after SaveGame, force the landed
    // planet back into want + todo/own_todo even if the partner lost it from m.wanted while we were
    // landed, so ensure_empire(m) re-inserts m.emp and restores rec+0x15C for the live cities.
    if (spacerivals::should_force_reapply_landed_mirror(g_reapplying_landed, g_landed_reapply_planet,
                                                        want.count(g_landed_reapply_planet) != 0,
                                                        m.planets.count(g_landed_reapply_planet) != 0)) {
        auto lit = m.planets.find(g_landed_reapply_planet);
        void* rec = planet_record(g_landed_reapply_planet);
        void* star = rec ? spacecoop::star_record(g_landed_reapply_planet & 0xFFFFFFu) : nullptr;
        if (lit != m.planets.end() && rec && star) {
            m.skipped.erase(g_landed_reapply_planet);
            want.insert(g_landed_reapply_planet);
            if (lit->second.own)
                own_todo.push_back(rec);
            else
                todo.push_back({star, rec});
        }
    }
    // colonies the partner lost (or that are blocked now): undone, unless I am on that planet
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    for (auto it = m.planets.begin(); it != m.planets.end();) {
        uint32_t id = it->first;
        if (want.count(id) || (ap && ap == planet_record(id) && it->second.on)) {
            ++it;
            continue;
        }
        restore_planet(m, id);
        if (!it->second.civ.empty() && (!ap || ap != it->second.rec))
            free_detached_civs(it->second.civ);
        if (it->second.rec)
            vcall<void>(it->second.rec, 1);
        it = m.planets.erase(it);
    }
    bool star_back = false;
    if (m.applied)
        for (auto it = m.stars.begin(); it != m.stars.end();) {
            bool used = false;
            for (auto& [pid, ps] : m.planets) // wanted ones, and a lost one I am on
                used |= (pid & 0xFFFFFFu) == it->first && (ps.on || want.count(pid));
            if (!used) {
                restore_star(m, it->first);
                it = m.stars.erase(it);
                star_back = true;
            } else
                ++it;
        }
    if (star_back && g_apply_near_fix) { // BUG-1484: no star of nobody in the game's list of owned stars nearby
        g_apply_star_back++;
        rebuild_near();
    }
    if (todo.empty() && own_todo.empty() && !m.applied)
        return;
    if (!ensure_empire(m))
        return;
    bool first = !m.applied;
    m.applied = true;
    size_t stars_before = m.stars.size();
    for (auto& [star, rec] : todo) {
        add_star(m, star);
        add_planet(m, rec);
    }
    for (void* rec : own_todo)
        add_planet_own(m, rec);
    // Apply updated partner city layouts off-planet so landing on an already-mirrored colony reflects latest buildings/turrets.
    for (auto& [pid, ps] : m.planets) {
        if (!ps.on || !ps.rec || (ap && ap == ps.rec))
            continue;
        const std::vector<uint8_t>* pblob = mirror_city_blob(m, pid);
        if (!pblob || pblob->empty())
            continue;
        uint32_t h = blob_fnv1a(*pblob);
        auto civs = ptr_vec((uint8_t*)ps.rec + 0x15C, 64);
        void* target_civ = nullptr;
        uint32_t want_pol = ps.own ? my_pol() : m.pol;
        for (void* cd : civs) {
            if (readable(cd, 0x50) && F<uint32_t>(cd, 0x14) == want_pol) {
                target_civ = cd;
                break;
            }
        }
        if (!target_civ && !civs.empty())
            target_civ = ps.kept_host_home ? civs[0] : (civs.size() > ps.civ_before ? civs[ps.civ_before] : nullptr);
        if (!target_civ)
            continue;
        size_t existing = ptr_vec((uint8_t*)target_civ + 0x3C, 64).size();
        if (!should_reapply_partner_cities(h, ps.city_blob_hash, existing))
            continue;
        if (cities_apply_into(ps.rec, target_civ, *pblob, true, false).empty())
            ps.city_blob_hash = h;
    }
    // Apply partner's own species, spacecraft key (+0xB8), and building/vehicle designs (+0x108);
    // falls back to player_empire()'s species only until partner's species arrives.
    apply_mirror_appearance(m, first || m.stars.size() != stars_before);
    if (first) {
        set_relation(m, true);
        m.rel_on = m.rel;
    } else if (m.rel != m.rel_on) { // rivals mode: an alliance or a war between the players
        spaceext::Relation want = m.rel;
        m.rel = m.rel_on;
        set_relation(m, false);
        m.rel = want;
        set_relation(m, true);
        m.rel_on = want;
    } else if (g_keep_friendly_fix && m.rel == spaceext::Relation::Ally) {
        // BUG-1635: keep allied mirror empires friendly even if stray weapon splash or archetype decay tries to erode score
        void* me = player_empire();
        if (me && m.emp) {
            uint32_t mp = F<uint32_t>(me, 0x84);
            if (uint32_t* f = contact_flags(m.pol))
                *f |= 0x6;
            rel_flags(m.pol, mp, 2, 3);
            thiscall<void>(a_EnemyRemove, me, m.emp);
            thiscall<void>(a_EnemyRemove, m.emp, me);
            thiscall<void>(a_AllyAdd, me, m.emp);
            thiscall<void>(a_AllyAdd, m.emp, me);
            boost_ally_score(m.pol, mp);
        }
    }
    g_applies++;
}

static void apply_all()
{
    if (g_hold || (!spaceext::is_host() && own_world::space_other()))
        return;
    for (auto& [n, m] : g_m)
        apply(m);
}

static void unapply_all()
{
    for (auto& [n, m] : g_m)
        unapply(m);
}

// ---------------- the save: never with the mirror in it ----------------
static Mirror* mirror_of_planet(uint32_t planet);
static bool mirror_pol(uint32_t pol);
struct LandedSaveStrip {
    void* emp = nullptr;
    bool had_ufo = false;
    uint32_t ufo_prev[3] = {};
    std::vector<std::pair<uint32_t*, std::array<uint32_t, 3>>> culture_prev;
    std::vector<std::pair<void*, std::array<uint32_t, 3>>> star_prev;
};
static LandedSaveStrip g_landed_strip;
static Mirror* g_landed_unapplied = nullptr;
static std::set<uint32_t> g_saving_mirror_pols;
[[maybe_unused]] static uint32_t g_mirror_nouns_stripped = 0;

// Pass 2 (#311 #1) + Pass 3 (SGA-04): Strip live mirror cCivilization/cCity/cBuilding/cTurret/
// cVehicle/cGameDataUFO/cCityWalls/cCityTerritory/cOrnament/cCreatureCitizen nouns carrying active
// or unapplied mirror political IDs during SaveGame so neither mirror nouns nor cCivilization with
// nullptr mCities slots are baked into .spo saves. Never strips cCommodityNode or unowned planet
// flora/decor cOrnaments (only checks 1-hop mpGameDataOwner +0x2C when +0x30 == 0xFFFFFFFF).
static bool strip_mirror_nouns(void* obj, uint32_t noun)
{
    if (!g_ok || !obj || !spacelogic::is_mirror_save_strip_noun(noun) || !readable(obj, 0x34))
        return false;
    uint32_t own_pol = F<uint32_t>(obj, 0x30);
    uint32_t owner_pol = 0xFFFFFFFFu;
    if (own_pol == 0xFFFFFFFFu) {
        void* owner = F<void*>(obj, 0x2C);
        if (owner && owner != obj && readable(owner, 0x34))
            owner_pol = F<uint32_t>(owner, 0x30);
    }
    uint32_t pol = spacelogic::resolve_mirror_strip_pol(own_pol, owner_pol);
    uint32_t mp = my_pol();
    bool is_mir = (pol != 0u && pol != 0xFFFFFFFFu) && (mirror_pol(pol) || g_saving_mirror_pols.count(pol) != 0);
    // Pass 4 (SGA-06): Also strip live my_pol() colony nouns (excluding kUfoNoun) while saving landed on an
    // unapplied own_star mirror so tech=0 saves never bake live my_pol() cities.
    if (spacerivals::should_strip_mirror_noun_pol(noun, pol, mp, is_mir, g_saving_own_mirror_planet != 0u,
                                                  spacelogic::kUfoNoun)) {
        g_mirror_nouns_stripped++;
        return true;
    }
    return false;
}

static void save_game_before()
{
    g_landed_strip = {};
    g_landed_unapplied = nullptr;
    g_landed_reapply_planet = 0;
    g_saving_own_mirror_planet = 0;
    g_saving_mirror_pols.clear();
    bool any = false;
    for (auto& [n, m] : g_m) {
        if (m.pol != 0u && m.pol != 0xFFFFFFFFu)
            g_saving_mirror_pols.insert(m.pol);
        any |= m.applied;
    }
    if (any) {
        if (spaceext::in_space() && on_mirror_planet()) {
            void* ap = active_planet_record();
            uint32_t ap_id = readable(ap, 0x188) ? F<uint32_t>(ap, 0x184) : 0;
            Mirror* landed = ap_id ? mirror_of_planet(ap_id) : nullptr;
            bool unapplied_any = false;
            for (auto& [n, m] : g_m) {
                if (&m == landed || !m.applied)
                    continue;
                unapply(m);
                unapplied_any = true;
            }
            if (g_mirror_save_strip_fix && landed && landed->applied) {
                // BUG-1675 + Pass 4 (SGA-01/SGA-06): temporarily unapply the landed mirror around synchronous
                // SaveGame (restore_planet keeps cCivData/cCityData alive without freeing them) and re-apply
                // it immediately after o_Save returns so neither synthetic cEmpire nor star/planet mutations
                // leak into stars.db or .spo. Track ap_id for forced reapply and own_star noun stripping.
                auto pit = landed->planets.find(ap_id);
                bool landed_own = (pit != landed->planets.end() && pit->second.own);
                unapply(*landed);
                g_landed_unapplied = landed;
                g_landed_reapply_planet = ap_id;
                if (landed_own)
                    g_saving_own_mirror_planet = ap_id;
                unapplied_any = true;
            }
            if (unapplied_any) {
                g_hold = true;
                g_reapply_at = H->time_seconds() + 3.0;
            }
            // Fallback temp-key strip when allies.mirror_save_strip is off.
            if (!g_landed_unapplied && landed && landed->emp) {
                g_landed_strip.emp = landed->emp;
                void* pe = player_empire();
                uint32_t fallback_ufo[3] = {};
                if (pe && readable((uint8_t*)pe + 0xB8, 12) && !is_temp_instance(F<uint32_t>(pe, 0xB8)))
                    memcpy(fallback_ufo, (uint8_t*)pe + 0xB8, 12);
                if (readable((uint8_t*)landed->emp + 0xB8, 12) && is_temp_instance(F<uint32_t>(landed->emp, 0xB8))) {
                    memcpy(g_landed_strip.ufo_prev, (uint8_t*)landed->emp + 0xB8, 12);
                    memcpy((uint8_t*)landed->emp + 0xB8, fallback_ufo, 12);
                    g_landed_strip.had_ufo = true;
                }
                if (a_PickCreation && readable((uint8_t*)landed->emp + 0x108, 0x20)) {
                    for (const auto& kv : landed->culture_set) {
                        uint32_t did = kv.first;
                        uint32_t* slot = thiscall<uint32_t*>(a_PickCreation, (uint8_t*)landed->emp + 0x108, did);
                        if (!readable(slot, 12) || !is_temp_instance(slot[0]))
                            continue;
                        g_landed_strip.culture_prev.push_back({slot, {slot[0], slot[1], slot[2]}});
                        auto oit = landed->culture_orig.find(did);
                        if (oit != landed->culture_orig.end() && !is_temp_instance(oit->second[0])) {
                            slot[0] = oit->second[0];
                            slot[1] = oit->second[1];
                            slot[2] = oit->second[2];
                        } else {
                            slot[0] = slot[1] = slot[2] = 0;
                        }
                    }
                }
                uint32_t fallback_sp[3] = {};
                void* pe_sp = pe ? thiscall<void*>(a_GetSpecies, pe) : nullptr;
                if (pe_sp && readable((uint8_t*)pe_sp + 0x504, 12) && !is_temp_instance(F<uint32_t>(pe_sp, 0x504)))
                    memcpy(fallback_sp, (uint8_t*)pe_sp + 0x504, 12);
                for (const auto& [sid, z] : landed->stars) {
                    void* s = spacecoop::star_record(sid);
                    if (!s || !readable((uint8_t*)s + 0x74, 12) || !is_temp_instance(F<uint32_t>(s, 0x74)))
                        continue;
                    std::array<uint32_t, 3> prev = {F<uint32_t>(s, 0x74), F<uint32_t>(s, 0x78), F<uint32_t>(s, 0x7C)};
                    g_landed_strip.star_prev.push_back({s, prev});
                    const uint32_t* rep = (z.species[0] && !is_temp_instance(z.species[0])) ? z.species : fallback_sp;
                    memcpy((uint8_t*)s + 0x74, rep, 12);
                }
            }
        } else {
            unapply_all();
            g_hold = true;
            g_reapply_at = H->time_seconds() + 3.0; // the game may finish writing after the call
        }
    }
    g_saves++;
    spaceext::note_save();
}

static void save_game_after(bool wrote)
{
    g_saving_own_mirror_planet = 0;
    if (g_landed_unapplied) {
        callguard::Hold reapply_guard(g_reapplying_landed);
        apply(*g_landed_unapplied);
        g_landed_unapplied = nullptr;
    }
    g_landed_reapply_planet = 0;
    if (g_landed_strip.emp) {
        if (g_landed_strip.had_ufo && readable((uint8_t*)g_landed_strip.emp + 0xB8, 12))
            memcpy((uint8_t*)g_landed_strip.emp + 0xB8, g_landed_strip.ufo_prev, 12);
        for (const auto& [slot, prev] : g_landed_strip.culture_prev)
            if (readable(slot, 12)) {
                slot[0] = prev[0];
                slot[1] = prev[1];
                slot[2] = prev[2];
            }
        for (const auto& [s, prev] : g_landed_strip.star_prev)
            if (readable((uint8_t*)s + 0x74, 12))
                memcpy((uint8_t*)s + 0x74, prev.data(), 12);
    }
    g_landed_strip = {};
    g_saving_mirror_pols.clear();
    if (wrote)
        spaceext::note_saved();
}

// NPC empires grow (colonise more stars) on their own: not the mirror (it would leave stars behind)
using Expand_t = void(SK_THISCALL*)(void*, uint32_t);
static Expand_t o_Expand;
static void SK_THISCALL h_Expand(void* self, uint32_t pol)
{
    for (auto& [n, m] : g_m)
        if (m.emp && m.pol == pol) {
            g_growth_blocked++;
            return;
        }
    o_Expand(self, pol);
}

// Pass 2 (#278 #26): Block AI empires' cEmpireGrowthSim::TakeTurn (via ScoreStar EP1 0x00FE8E00)
// from selecting partner mirror stars as raid, war, diplomacy, or colonization targets.
using ScoreStar_t = float(SK_THISCALL*)(void*, void*, void*, int*, int, int);
static ScoreStar_t o_ScoreStar;
static float SK_THISCALL h_ScoreStar(void* self, void* star, void* emp, int* out_rule, int a4, int a5)
{
    if (star && readable(star, 0x58) && mirror_pol(F<uint32_t>(star, 0x54))) {
        if (out_rule && readable(out_rule, 4))
            *out_rule = 5;
        g_growth_blocked++;
        return 0.0f;
    }
    if (emp && readable(emp, 0x88) && mirror_pol(F<uint32_t>(emp, 0x84))) {
        if (out_rule && readable(out_rule, 4))
            *out_rule = 5;
        g_growth_blocked++;
        return 0.0f;
    }
    return o_ScoreStar(self, star, emp, out_rule, a4, a5);
}

// Live Space Together Colony Incredi-Pak placement relay (BUG-1638):
// When a player drops a colony pod on a planet while another player is landed on that exact same planet,
// broadcast the drop coordinates so the partner sees the pod land and shares the colony immediately.
using PlaceColonyHit_t = uint8_t(SK_THISCALL*)(void*, void*, const float*, int, int);
static PlaceColonyHit_t o_PlaceColonyHit;
static uint8_t SK_THISCALL h_PlaceColonyHit(void* self, void* tool, const float* pos, int hit, int a4)
{
    uint8_t ok = o_PlaceColonyHit(self, tool, pos, hit, a4);
    if (!ok || !pos || !readable(pos, 12))
        return ok;
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    uint32_t pid = readable(ap, 0x188) ? F<uint32_t>(ap, 0x184) : 0;
    if (should_relay_live_colony_place(g_place_colony_fix, g_applying_place_colony, spaceext::connected(),
                                       spaceext::in_space(), spaceext::rivals(), spacerivals::active(), context(), pid,
                                       pos[0], pos[1], pos[2])) {
        wire::space_allies::PlaceColony msg;
        msg.planet = pid;
        msg.pos[0] = pos[0];
        msg.pos[1] = pos[1];
        msg.pos[2] = pos[2];
        net::Writer w;
        msg.write(w);
        spaceext::send(K_PLACE_COLONY, w);
        // BUG-1787 (SPACE-06): mark planet edited so Guest 1 still uploads its real city layout after Host adopts it.
        spacemap::sync_colony_cities_now(pid);
        H->log(M, SK_INFO, "space allies: relayed live colony placement on %08X at (%.1f, %.1f, %.1f)", pid, pos[0],
               pos[1], pos[2]);
    }
    return ok;
}

static bool has_live_city_near(const float pos[3], float radius)
{
    void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
    void* vec = nm && a_AllCities ? thiscall<void*>(a_AllCities, nm) : nullptr;
    float r2 = radius * radius;
    for (void* c : ptr_vec(vec, 256)) {
        if (!readable(c, 0x134))
            continue;
        float dx = F<float>(c, 0x124) - pos[0];
        float dy = F<float>(c, 0x128) - pos[1];
        float dz = F<float>(c, 0x12C) - pos[2];
        if (dx * dx + dy * dy + dz * dz < r2)
            return true;
    }
    return false;
}

static void flush_pending_place_colonies(void*)
{
    g_place_colony_queued = false;
    auto todo = g_pending_place_colonies.take_if_epoch(spaceext::world_epoch());
    if (!g_ok || (!spaceext::is_host() && own_world::space_other()) || todo.empty() || !a_ClearColonyArea ||
        !a_ColonySeqPtr || !a_ColonySeqStart || !a_PlaceColonyCb)
        return;
    for (const auto& msg : todo) {
        if (!std::isfinite(msg.pos[0]) || !std::isfinite(msg.pos[1]) || !std::isfinite(msg.pos[2]))
            continue;
        void* ap = context() == 0 ? active_planet_record() : nullptr;
        uint32_t ap_id = readable(ap, 0x188) ? F<uint32_t>(ap, 0x184) : 0;
        void* star = spacecoop::star_record(msg.planet & 0xFFFFFFu);
        if (!star || !readable(star, 0x60))
            continue;
        uint32_t owner = F<uint32_t>(star, 0x54);
        uint32_t mp = my_pol();
        Mirror* owner_mirror = nullptr;
        for (auto& [n, m] : g_m) {
            if (m.applied && m.emp && m.pol == owner) {
                owner_mirror = &m;
                break;
            }
        }
        bool near_city = has_live_city_near(msg.pos, 25.0f);
        if (!should_apply_live_colony_drop(g_place_colony_fix, spaceext::in_space(), spaceext::rivals(),
                                           spacerivals::active(), context(), ap_id, msg.planet, owner, mp,
                                           owner_mirror != nullptr, on_mirror_planet(), near_city))
            continue;
        if (owner_mirror)
            unapply(*owner_mirror);
        {
            callguard::Depth ra(spaceext::remote_action_depth());
            callguard::Hold placing(g_applying_place_colony);
            cdecl_call<void>(a_ClearColonyArea, msg.pos, 100.0f);
            void** seq_slot = (void**)a_ColonySeqPtr;
            void* seq = seq_slot ? *seq_slot : nullptr;
            if (!seq && seq_slot && a_GameAlloc && a_SimSingletonName && a_ColonySeqCtor) {
                void* mem = cdecl_call<void*>(a_GameAlloc, 0xC8u, (void*)a_SimSingletonName, 0, 0, 0, 0);
                if (mem)
                    seq = thiscall<void*>(a_ColonySeqCtor, mem);
                *seq_slot = seq;
            }
            if (seq) {
                thiscall<void*>(a_ColonySeqStart, seq, (void*)a_PlaceColonyCb, mp, msg.pos, 0u, 0xFD701F6Fu, 0u, 0u, 0u);
                g_live_colonies_placed++;
                g_last = "live colony pod dropped on " + hex(msg.planet);
                H->log(M, SK_INFO, "space allies: replayed partner colony pod on %08X at (%.1f, %.1f, %.1f)", msg.planet,
                       msg.pos[0], msg.pos[1], msg.pos[2]);
            }
        }
    }
}

// ---------------- raids ----------------
static std::vector<void*> missions()
{
    std::vector<void*> v;
    void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
    if (!nm || !a_GetData)
        return v;
    void* list = thiscall<void*>(a_GetData, nm, a_MissionCb[0], a_MissionCb[1], a_MissionCb[2], a_MissionCb[3],
                                 0x2AA5ADAu);
    return readable(list, 12) ? ptr_vec((uint8_t*)list + 4, 4096) : v;
}
static bool is_raid(void* m)
{
    if (!readable(m, 0x200))
        return false;
    uint32_t id = F<uint32_t>(m, 0x78);
    if (spacelogic::is_raid_mission_id(id))
        return true;
    return game::cast(m, 0x03960C0Au) != nullptr;
}
static void* mission_target(void* m)
{
    void* p = F<void*>(m, 0x1E8);
    return readable(p, 0x140) ? F<void*>(p, 0x13C) : nullptr;
}
// active raids on planet records: target record -> mission (accepted = 2 too: the manager makes a
// new raid active only at its next update, seconds later)
static std::map<void*, void*> active_raids(bool accepted = false)
{
    std::map<void*, void*> r;
    for (void* m : missions())
        if (is_raid(m) && (F<uint32_t>(m, 0x84) == 3 || (accepted && F<uint32_t>(m, 0x84) == 2)))
            if (void* rec = mission_target(m))
                r[rec] = m;
    return r;
}

static bool mirror_pol(uint32_t pol)
{
    for (auto& [n, m] : g_m)
        if (m.emp && m.pol == pol)
            return true;
    return false;
}

// Partner player id owning a mirror empire political id (-1 if none).
int owner_of_pol(uint32_t pol)
{
    if (pol == 0 || pol == 0xFFFFFFFFu)
        return -1;
    for (auto& [n, m] : g_m)
        if (m.emp && m.applied && m.pol == pol && m.online && m.id < net::kMaxPlayers)
            return (int)m.id;
    return -1;
}

// Partner player id owning a planet mirrored under allies.own_star (-1 if none).
int owner_of_own_mirror_planet(uint32_t planet)
{
    if (!planet)
        return -1;
    for (auto& [n, m] : g_m) {
        auto it = m.planets.find(planet);
        if (it != m.planets.end() && it->second.on && it->second.own && m.online && m.id < net::kMaxPlayers)
            return (int)m.id;
    }
    return -1;
}

// BUG-0197 x BUG-0195: a partner's colony I show as one of my empire (allies.own_star) is the
// partner's, not mine: my roster leaves it out (else the host's kept list lost the guest's colony)
static bool own_mirror(uint32_t planet)
{
    for (auto& [n, m] : g_m) {
        auto it = m.planets.find(planet);
        if (it != m.planets.end() && it->second.on && it->second.own)
            return true;
    }
    return false;
}

// BUG-1539: an allied partner has `planet` in its colony roster (whether mirrored under a partner empire or under
// add_planet_own): true only when the session is not in Rivals mode and the partner is not at war with us.
static bool partner_colonized(uint32_t planet)
{
    if (!planet || spaceext::rivals() || (!spaceext::is_host() && own_world::space_other()))
        return false;
    for (auto& [n, m] : g_m) {
        if (m.rel == spaceext::Relation::War)
            continue;
        for (uint32_t p : m.wanted)
            if (p == planet)
                return true;
    }
    return false;
}

} // namespace spaceallies
bool spaceext::allies_mirror_pol(uint32_t pol) { return spaceallies::mirror_pol(pol); }
bool spaceext::allies_own_mirror(uint32_t planet) { return spaceallies::own_mirror(planet); }
bool spaceext::allies_partner_colonized(uint32_t planet) { return spaceallies::partner_colonized(planet); }
std::vector<void*> spaceext::game_missions() { return spaceallies::missions(); }
namespace spaceallies {

static Mirror* mirror_of_planet(uint32_t planet)
{
    for (auto& [n, m] : g_m)
        if (m.applied && m.planets.count(planet) && m.planets[planet].on)
            return &m;
    return nullptr;
}

// owner: my raided colonies -> everybody
static void raids_tick(double now)
{
    // GD-01 (BUG-1815): In Space Rivals, rival empires are independent; suppress Together colony raid sharing.
    if (spacerivals::stage_rivals_wanted() || spacerivals::active())
        return;
    std::vector<std::pair<uint32_t, uint8_t>> mine;
    std::map<uint32_t, AnnouncedRaid> announced;
    uint32_t pol = my_pol();
    for (auto& [rec, m] : active_raids()) {
        if (!readable(rec, 0x1A4))
            continue;
        uint32_t id = F<uint32_t>(rec, 0x184);
        if (mirror_of_planet(id))
            continue; // a raid of my own on a partner's colony
        void* star = spacecoop::star_record(id & 0xFFFFFFu);
        if (!star || F<uint32_t>(star, 0x54) != pol)
            continue;
        mine.push_back({id, (uint8_t)std::min<uint32_t>(F<uint32_t>(m, 0x1F8), 30)});
        // Retain the announcement across periodic refreshes. A different mission at
        // the same colony gets a fresh number, including after address reuse.
        spacelogic::ColonyRaid raid{spaceext::world_epoch(), m, game::object_serial(m)};
        auto previous = g_my_raids_sent.find(id);
        if (previous != g_my_raids_sent.end() && previous->second.raid == raid)
            announced[id] = previous->second;
        else {
            if (++g_next_raid_number == 0)
                ++g_next_raid_number;
            announced[id] = {raid, g_next_raid_number};
        }
    }
    if (announced != g_my_raids_sent || now - g_last_raids_sent > 10.0) {
        g_my_raids_sent = std::move(announced);
        g_last_raids_sent = now;
        net::Writer w;
        wire::space_allies::Raids msg;
        msg.raids = mine;
        if (g_defended_raid_fix)
            for (auto& [planet, bombers] : mine)
                msg.announcements.push_back(g_my_raids_sent.at(planet).number);
        msg.write(w);
        spaceext::send(K_RAIDS, w);
    }
}

static spacelogic::EpochSet g_pending_host_shared_colonies; // BUG-1647 / BUG-1699: Guest-founded Together colonies queued for Host colonize_own
constexpr size_t kPendingHostColoniesMax = 64;
static std::vector<spacemap::KeptMirrorInfo> g_guest_kept_mirrors; // BUG-1648: kept/offline guest colonies received from Host
static double g_kept_mirrors_sent_at = -100;
static uint32_t g_kept_mirrors_hash = 0;

static std::map<void*, int> raid_ships();

static uint32_t hash_kept_mirrors(const std::vector<spacemap::KeptMirrorInfo>& v)
{
    uint32_t h = 2166136261u;
    for (const auto& k : v) {
        for (unsigned char c : k.name)
            h = (h ^ c) * 16777619u;
        h = (h ^ (uint32_t)k.restoring) * 16777619u;
        for (uint32_t p : k.planets)
            h = (h ^ p) * 16777619u;
    }
    return h;
}

static void host_broadcast_kept_mirrors(double now)
{
    if (!spaceext::is_host() || !g_keep_mirror_fix || !spaceext::connected())
        return;
    auto list = spacemap::host_kept_colonies();
    uint32_t h = hash_kept_mirrors(list);
    if (h == g_kept_mirrors_hash && now - g_kept_mirrors_sent_at < 5.0)
        return;
    g_kept_mirrors_hash = h;
    g_kept_mirrors_sent_at = now;
    net::Writer w;
    uint8_t n = (uint8_t)std::min<size_t>(list.size(), 16);
    w.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        const auto& k = list[i];
        uint8_t nl = (uint8_t)std::min<size_t>(k.name.size(), 63);
        w.u8(nl);
        if (nl)
            w.raw(k.name.data(), nl);
        w.u8(k.restoring ? 1 : 0);
        uint8_t pn = (uint8_t)std::min<size_t>(k.planets.size(), 64);
        w.u8(pn);
        for (uint8_t j = 0; j < pn; j++)
            w.u32(k.planets[j]);
    }
    spaceext::send(K_KEPT_MIRRORS, w);
}

static void flush_host_shared_colonies(void*)
{
    // BUG-1787 (SPACE-06): both Host and off-planet Together Guests adopt partner-founded shared colonies.
    if (!spaceext::in_space() || spaceext::rivals() || spacerivals::active() ||
        (!spaceext::is_host() && own_world::space_other()))
        return;
    if (g_pending_host_shared_colonies.drop_if_stale(spaceext::world_epoch()))
        return;
    for (auto it = g_pending_host_shared_colonies.items.begin(); it != g_pending_host_shared_colonies.items.end();) {
        uint32_t pid = *it;
        std::string why = spaceext::colonize_own(pid);
        if (why == "wait") {
            ++it;
        } else {
            if (why.empty()) {
                H->log(M, SK_INFO, "space allies: adopted partner-founded shared colony %08X (SPACE-06)", pid);
                // If partner's city layout already arrived, apply it immediately so it matches the founder's placement.
                uint8_t me = spaceext::my_id();
                for (uint8_t id : spacemap::roster_ids()) {
                    if (id == me)
                        continue;
                    if (const auto* blob = spacemap::partner_city_blob(id, pid); blob && !blob->empty()) {
                        apply_shared_colony_cities(pid, *blob);
                        break;
                    }
                }
            }
            it = g_pending_host_shared_colonies.items.erase(it);
        }
    }
}

bool own_raid_active_on(uint32_t planet_id)
{
    if (!planet_id || !spaceext::in_space())
        return false;
    for (auto& [rec, mi] : active_raids()) {
        uint32_t id = readable(rec, 0x188) ? F<uint32_t>(rec, 0x184) : 0;
        if (id == planet_id && !mirror_of_planet(id))
            return true;
    }
    return false;
}

// helper: a raid of my own on the mirror colony I am on, while its owner's raid runs
static void helper_raids()
{
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    uint32_t here = ap ? F<uint32_t>(ap, 0x184) : 0;
    auto act = active_raids(true);
    auto ships = raid_ships();
    std::set<uint32_t> raided; // PlanetIDs (the raid's target record need not be the same object
                               // as the active planet's: compare ids)
    // a raid of mine on a mirror colony lives only while I am on that planet and the owner's raid
    // runs: away from the planet the game would simulate it off-screen against the mirror's cities
    for (auto& [rec, mi] : act) {
        uint32_t id = readable(rec, 0x188) ? F<uint32_t>(rec, 0x184) : 0;
        if (id)
            raided.insert(id);
        Mirror* m = mirror_of_planet(id);
        // Pass 4 (SGA-11): Keep delegated Guest Armada waves alive on mirrored Host colonies.
        const bool armada_active = g_armada_planet_guard && g_armada_planet_guard(id);
        if (spacerivals::should_keep_helper_raid_for_armada(id, here, armada_active))
            continue;
        bool allied = m && m->online && m->id < net::kMaxPlayers && !spacerivals::stage_rivals_wanted() &&
                      !spacerivals::active() && spacerivals::can_jump_to_partner(m->id);
        bool keep_live_fight = allied && id == here && ships.count(mi) && ships[mi] > 0 && spaceext::is_host();
        if (m && (!allied || id != here || (!m->raids.count(id) && !keep_live_fight)) && a_SetState) {
            thiscall<void>(a_SetState, mi, 7); // aborted
            g_aborted.insert(mi);
            g_last = "raid on " + m->name + "'s colony aborted (here " + hex(here) + ", owner's raid " +
                     std::to_string(m->raids.count(id)) + ")";
        }
    }
    if (!ap || spacerivals::stage_rivals_wanted() || spacerivals::active())
        return;
    for (auto& [n, m] : g_m) {
        if (!m.applied || !m.online || m.id >= net::kMaxPlayers || !spacerivals::can_jump_to_partner(m.id) ||
            !m.planets.count(here) || !m.planets[here].on || !m.raids.count(here))
            continue;
        const spacemap::Roster* r = m.online ? spacemap::roster_of(m.id) : nullptr;
        // BUG-1645 / BUG-1647: only skip starting a helper raid when the raid owner is actually leading
        // our squadron mirrors on this planet (Host always leads squadron, so Host must start the helper raid).
        bool owner_here = r && (r->place & 0x40000000u) && (r->place & 0x3FFFFFFFu) == here;
        bool owner_leads = owner_here && !spaceext::is_host() && squadron::is_mirroring_leader(m.id);
        auto q = g_raid_quiet.find(here);
        if (q != g_raid_quiet.end() && H->time_seconds() < q->second)
            continue; // one ended just now (the owner's raid ends with my win's message)
        if (!owner_leads && !raided.count(here) && a_StartRaid) {
            int bombers = std::max(2, (int)m.raids[here].bombers);
            m.helper_announcements[here] = m.raids[here].announcement;
            thiscall<int>(a_StartRaid, nullptr, 0, ap, bombers); // the `raid -start` code: owner = star's empire
            g_raids_started++;
            g_last = "raid on " + m.name + "'s colony started here";
        }
    }
}

// a raid of mine on a mirror colony ended: a win completes the owner's raid. The manager takes a
// finished raid through 5 (completed) or 6 (failed) to 1 within one update, so the state does not
// tell; the ships do: a raid ends "completed" when none of its ships is left (docs/re/space.md 6),
// a failed one sends them away alive.
struct Watch {
    uint32_t planet = 0;
    uint32_t announcement = 0;
    uint32_t serial = 0;    // BUG-1736: cGameData::mID to detect mission pointer address reuse (ABA)
    int ships = 0;          // its living ships at the last look
    bool had_ships = false;
};
static std::map<void*, Watch> g_watch; // my raids on mirror colonies (serial-checked against ABA)

static std::map<void*, int> raid_ships()
{
    std::map<void*, int> n;
    void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
    void* vec = nm && a_AllUFOs ? thiscall<void*>(a_AllUFOs, nm) : nullptr;
    for (void* u : ptr_vec(vec, 1024))
        if (readable(u, 0x808) && F<void*>(u, 0x800) && F<float>(u, 0x540) > 0 && F<int>(u, 0x53C) != 2 &&
            !mirror_pol(F<uint32_t>(u, 0x30)) && F<uint32_t>(u, 0x30) != my_pol())
            n[F<void*>(u, 0x800)]++;
    return n;
}

static void watch_raids()
{
    auto act = active_raids();
    auto ships = raid_ships();
    std::set<void*> now;
    for (auto& [rec, mi] : act) {
        uint32_t id = F<uint32_t>(rec, 0x184);
        Mirror* mirror = mirror_of_planet(id);
        if (!mirror)
            continue;
        now.insert(mi);
        uint32_t ser = game::object_serial(mi);
        Watch& w = g_watch[mi];
        if (w.serial && ser && w.serial != ser) {
            // Address was recycled for a new raid mission: reset Watch & drop stale abort mark (BUG-1736).
            w = Watch{};
            g_aborted.erase(mi);
        }
        if (!w.planet) {
            auto ha = mirror->helper_announcements.find(id);
            if (ha != mirror->helper_announcements.end())
                w.announcement = ha->second;
            else if (auto rr = mirror->raids.find(id); rr != mirror->raids.end())
                w.announcement = rr->second.announcement;
        }
        w.planet = id;
        w.serial = ser;
        w.ships = ships.count(mi) ? ships[mi] : 0;
        w.had_ships |= w.ships > 0;
    }
    for (auto it = g_watch.begin(); it != g_watch.end();) {
        if (now.count(it->first)) {
            ++it;
            continue;
        }
        Watch w = it->second;
        g_raid_quiet[w.planet] = H->time_seconds() + 15.0;
        bool aborted = g_aborted.erase(it->first) != 0;
        bool left = ships.count(it->first) && ships[it->first] > 0;
        it = g_watch.erase(it);
        Mirror* m = mirror_of_planet(w.planet);
        if (m)
            m->helper_announcements.erase(w.planet);
        if (aborted || left || !w.had_ships || !m || !m->online || m->id >= net::kMaxPlayers ||
            !spacerivals::can_jump_to_partner(m->id) || !m->raids.count(w.planet))
            continue;
        if (g_defended_raid_fix && w.announcement != m->raids.at(w.planet).announcement)
            continue;
        net::Writer wr;
        wire::space_allies::Defended{m->id, w.planet, g_defended_raid_fix ? w.announcement : 0}.write(wr);
        spaceext::send(K_DEFENDED, wr);
        g_raids_won++;
        m->raids.erase(w.planet);
        g_last = "beat the raid on " + m->name + "'s colony";
        spaceext::notice(m->name + spaceext::tr("'s colony is safe: you beat the raid"));
    }
    if (g_aborted_fix) // BUG-0136: an aborted raid never watched (accepted, state 2) leaves the set
        spacelogic::prune_aborted(g_aborted, g_watch);
}

// Queued K_DEFENDED completions that arrived while this game was temporarily outside Space
// (e.g. in an editor) or before active_raids() exposed the raid mission; tagged with world_epoch (BUG-1736).
struct PendingDefended {
    spacelogic::ColonyRaid raid;
    double at = 0.0;
    uint8_t helper = 0xFF;
};
static std::map<uint32_t, PendingDefended> g_pending_defended;
static void flush_pending_defended()
{
    if (g_pending_defended.empty() || !spaceext::in_space() || !a_SetState)
        return;
    double now = H->time_seconds();
    uint32_t cur_ep = spaceext::world_epoch();
    auto raids = active_raids();
    for (auto it = g_pending_defended.begin(); it != g_pending_defended.end();) {
        const PendingDefended& win = it->second;
        if (!win.raid.epoch || win.raid.epoch != cur_ep) {
            it = g_pending_defended.erase(it);
            continue;
        }
        bool matched = false;
        for (auto& [rec, mi] : raids)
            if (readable(rec, 0x188) && F<uint32_t>(rec, 0x184) == it->first) {
                matched = true;
                bool permitted = !spacerivals::stage_rivals_wanted() && !spacerivals::active() &&
                                 spacerivals::can_jump_to_partner(win.helper);
                spacelogic::ColonyRaid active{cur_ep, mi, game::object_serial(mi)};
                if (!g_defended_raid_fix || win.raid.accepts_defense(active, now - win.at, permitted)) {
                    thiscall<void>(a_SetState, mi, 5); // completed: the native "defended" path
                    g_raids_completed++;
                }
                break;
            }
        if (matched || now - it->second.at > 300.0)
            it = g_pending_defended.erase(it);
        else
            ++it;
    }
}

// ---------------- sync with the rosters ----------------
static void sync_from_rosters()
{
    uint8_t me = spaceext::my_id();
    std::set<std::string> seen;
    for (uint8_t id : spacemap::roster_ids()) {
        if (id == me)
            continue;
        const spacemap::Roster* r = spacemap::roster_of(id);
        if (!r)
            continue;
        std::string name = spaceext::name_of(id);
        if (name.empty() || name == "?")
            continue;
        Mirror& m = g_m[name];
        m.name = name;
        m.id = id;
        m.online = true;
        m.color = spacemap::player_color(id);
        m.rel = spaceext::relation(me, id);
        m.wanted.clear();
        for (auto& c : r->colonies)
            m.wanted.push_back(c.planet);
        seen.insert(name);
    }
    if (g_keep_mirror_fix) {
        // BUG-1638 / BUG-1648: keep stored/restoring guest colonies mirrored on BOTH Host and Guests immediately
        // after reload/rejoin so colonies stay visible and their stars are claimed before NPCs expand into them.
        std::string my_name = spaceext::name_of(me);
        const auto kept_list = spaceext::is_host() ? spacemap::host_kept_colonies() : g_guest_kept_mirrors;
        for (const auto& k : kept_list) {
            if (k.name.empty() || k.planets.empty() || k.name == my_name)
                continue;
            if (seen.count(k.name)) {
                if (!k.restoring)
                    continue;
                Mirror& m = g_m[k.name];
                for (uint32_t p : k.planets) {
                    if (std::find(m.wanted.begin(), m.wanted.end(), p) == m.wanted.end())
                        m.wanted.push_back(p);
                }
            } else {
                Mirror& m = g_m[k.name];
                m.name = k.name;
                m.id = 0xFF;
                m.online = false;
                if (m.color == 0)
                    m.color = 0xFF60C8FFu;
                m.rel = spaceext::rivals() ? spaceext::Relation::Neutral : spaceext::Relation::Ally;
                m.wanted = k.planets;
                m.raids.clear();
                m.helper_announcements.clear();
            }
        }
    }
    for (auto& [n, m] : g_m)
        if (!seen.count(n) && m.online && m.id != 0xFF) {
            m.online = false; // left: a frozen ally until the session ends (or the partner is back)
            m.id = 0xFF;      // Pass 3 (SGA-19): clear player slot so slot reuse cannot hijack this frozen mirror
            m.raids.clear();
            m.helper_announcements.clear();
        }
}

static bool any_applied()
{
    for (auto& [n, m] : g_m)
        if (m.applied)
            return true;
    return false;
}

static bool g_prev_planner_open = false;
static bool g_landed_city_flush_queued = false;
static uint32_t g_landed_city_flush_planet = 0;
static double g_last_landed_city_flush_at = -100.0;
static bool g_in_landed_city_flush = false;
CALL_GUARD("space_allies.in_landed_city_flush", g_in_landed_city_flush);

static void flush_landed_city_data_task(void*)
{
    g_landed_city_flush_queued = false;
    uint32_t pid = g_landed_city_flush_planet;
    g_landed_city_flush_planet = 0;
    if (!g_ok || !spaceext::in_space() || context() != 0 || !a_WriteCityData || !a_NounMgr || !a_AllCities)
        return;
    void* ap = active_planet_record();
    if (!ap || !readable(ap, 0x188))
        return;
    uint32_t ap_id = F<uint32_t>(ap, 0x184);
    if (!ap_id || (pid && pid != ap_id))
        return;
    uint32_t mp = my_pol();
    if (mp == 0u || mp == 0xFFFFFFFFu)
        return;
    void* nm = cdecl_call<void*>(a_NounMgr);
    void* vec = nm ? thiscall<void*>(a_AllCities, nm) : nullptr;
    bool flushed = false;
    for (void* city : ptr_vec(vec, 256)) {
        if (!readable(city, 0x348) || F<uint32_t>(city, 0x30) != mp)
            continue;
        void* cd = F<void*>(city, 0x2F0);
        if (!readable(cd, 0xC4))
            continue;
        thiscall<void>(a_WriteCityData, city);
        flushed = true;
    }
    if (H)
        g_last_landed_city_flush_at = H->time_seconds();
    if (flushed) {
        callguard::Hold guard(g_in_landed_city_flush);
        spacemap::sync_colony_cities_now(ap_id);
    }
}

static void schedule_landed_city_flush(uint32_t pid)
{
    if (!pid || !H || g_landed_city_flush_queued)
        return;
    g_landed_city_flush_planet = pid;
    g_landed_city_flush_queued = true;
    H->run_outside_frame(flush_landed_city_data_task, nullptr);
}

static void tick(double now)
{
    if (!g_ok)
        return;
    if (!spaceext::in_space()) {
        g_prev_planner_open = false;
        // the galaxy may be gone (a load, the menu): forget the applied state; the save hook took
        // the mirror out of any save made on the way
        for (auto& [n, m] : g_m)
            if (m.applied && (!star_mgr() || empire_of(m.pol) != m.emp)) {
                m.applied = false;
                forget(m);
                reset_empire(m);
            }
        if (g_end_pending && g_end_pending_fix && !any_applied()) { // BUG-1036: nothing in a galaxy to undo
            g_end_pending = false;
            g_end_pending_done++;
            forget_all();
            H->log(M, SK_INFO, "allies: the ended session's mirrors forgotten outside Space (BUG-1036)");
        }
        return;
    }
    if (!spaceext::is_host() && own_world::space_other()) {
        g_pending_host_shared_colonies.clear();
        g_pending_place_colonies.clear();
        g_guest_kept_mirrors.clear();
        if (any_applied())
            H->run_outside_frame([](void*) {
                if (!spaceext::is_host() && own_world::space_other() && any_applied())
                    unapply_all();
            }, nullptr);
        return;
    }
    if (g_end_pending) {
        static double next;
        if (now < next)
            return;
        next = now + 1.0;
        if (!spaceext::connected() || g_end_pending_fix) // BUG-1036: a new session ends the old one's mirrors first
            H->run_outside_frame([](void*) { end_all(); }, nullptr);
        else
            g_end_pending = false; // a new session: the mirrors are wanted again
        return;
    }
    if (g_hold && now >= g_reapply_at) {
        g_hold = false;
        g_next_sync = 0;
    }
    if (spaceext::connected() && now >= g_next_raid_scan) {
        g_next_raid_scan = now + 1.0;
        raids_tick(now);
        host_broadcast_kept_mirrors(now);
        H->run_outside_frame([](void*) {
            watch_raids();
            helper_raids();
            flush_pending_defended();
            if (!g_pending_host_shared_colonies.empty())
                flush_host_shared_colonies(nullptr);
        }, nullptr);
    }
    // Pass 3 (SGA-32): When Colony Planner closes while landed on our own colony, flush live
    // cCity -> cCityData via WriteCityData outside Present() so populated-colony edits sync immediately.
    bool cur_planner = pause_guard::any_planner_open();
    if (g_prev_planner_open && !cur_planner && context() == 0 && spaceext::connected()) {
        if (void* ap = active_planet_record(); readable(ap, 0x188))
            schedule_landed_city_flush(F<uint32_t>(ap, 0x184));
    }
    g_prev_planner_open = cur_planner;

    if (!g_hold && spaceext::connected() && now >= g_next_appearance_check) {
        g_next_appearance_check = now + 1.0;
        for (const auto& [n, m] : g_m) {
            if (!m.applied || !m.online || m.id >= net::kMaxPlayers)
                continue;
            uint32_t ck = creations::player_key(m.id, creations::kCreature).instance;
            uint32_t uk = creations::player_key(m.id, creations::kUfo).instance;
            bool host_cult_dirty = m.id == 0 && !spaceext::is_host() &&
                                   (hash_host_culture(designs::host_culture()) != m.host_culture_seen ||
                                    m.host_culture_pending);
            if ((!m.species_is_partner && ck) || ck != m.species_key_seen || (uk && uk != m.ufo_key_seen) ||
                host_cult_dirty) {
                g_next_sync = 0;
                break;
            }
        }
    }
    uint32_t ch = spacemap::roster_changes();
    if (ch == g_roster_seen && now < g_next_sync)
        return;
    g_roster_seen = ch;
    g_next_sync = now + 5.0;
    if (spaceext::connected())
        sync_from_rosters();
    if (!g_hold)
        H->run_outside_frame([](void*) { apply_all(); }, nullptr);
}

// BUG-1626: when the allies feature is toggled off while mirrors are applied, unapply them cleanly once
// the player is not landed on a mirrored planet (and forget them if the galaxy was left).
static void tick_off(double now)
{
    if (!g_ok)
        return;
    if (!spaceext::in_space()) {
        for (auto& [n, m] : g_m)
            if (m.applied && (!star_mgr() || empire_of(m.pol) != m.emp)) {
                m.applied = false;
                forget(m);
                reset_empire(m);
            }
        return;
    }
    if (!any_applied())
        return;
    static double next_off = 0;
    if (now < next_off)
        return;
    next_off = now + 0.5;
    H->run_outside_frame(
        [](void*) {
            if (spaceext::in_space() && any_applied() && !on_mirror_planet())
                unapply_all();
        },
        nullptr);
}

static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    if (!spaceext::is_host() && own_world::space_other())
        return;
    if (kind == K_RAIDS) {
        wire::space_allies::Raids msg;
        if (!msg.read(r))
            return; // a cut list: keep the raids we know
        // BUG-1786 (SPACE-05) / GD-01: ignore raid lists/alerts in Space Rivals or from Neutral/War rivals.
        if (spacerivals::stage_rivals_wanted() || spacerivals::active() || !spacerivals::can_jump_to_partner(origin)) {
            for (auto& [nm, m] : g_m)
                if (m.online && m.id == origin) {
                    m.raids.clear();
                    m.helper_announcements.clear();
                }
            return;
        }
        std::map<uint32_t, RemoteRaid> raids;
        for (size_t i = 0; i < msg.raids.size(); i++) {
            auto [p, b] = msg.raids[i];
            raids[p] = {b, msg.announcements.empty() ? 0 : msg.announcements[i]};
        }
        for (auto& [nm, m] : g_m)
            if (m.online && m.id == origin) {
                for (auto& [p, b] : raids)
                    if (!m.raids.count(p) && m.planets.count(p))
                        spaceext::notice(m.name + spaceext::tr("'s colony is raided: fly there and fight in your galaxy"));
                m.raids = raids;
            }
    } else if (kind == K_DEFENDED) {
        wire::space_allies::Defended msg;
        if (!msg.read(r) || msg.owner != spaceext::my_id() || spacerivals::stage_rivals_wanted() ||
            spacerivals::active() || !spacerivals::can_jump_to_partner(origin))
            return;
        uint32_t planet = msg.planet;
        uint32_t ep = spaceext::world_epoch();
        // BUG-1736: always tag with world_epoch and recheck in_space()/epoch inside flush_pending_defended().
        auto sent = g_my_raids_sent.find(planet);
        if (!ep || (g_defended_raid_fix && (sent == g_my_raids_sent.end() || sent->second.raid.epoch != ep ||
                                             !msg.answers(sent->second.number))))
            return;
        auto raid = sent != g_my_raids_sent.end() ? sent->second.raid : spacelogic::ColonyRaid{ep};
        g_pending_defended[planet] = {raid, H->time_seconds(), origin};
        if (spaceext::in_space() && H)
            H->run_outside_frame([](void*) { flush_pending_defended(); }, nullptr);
        spaceext::notice(spaceext::name_of(origin) +
                         spaceext::tr(" beat the raid on your colony"));
    } else if (kind == K_PLACE_COLONY) {
        wire::space_allies::PlaceColony msg;
        if (!msg.read(r) || origin == spaceext::my_id() || !g_place_colony_fix || spaceext::rivals() ||
            spacerivals::active())
            return;
        // BUG-1647 / BUG-1787 (SPACE-06): when a partner places a colony in Space Together while we (Host or
        // another Guest) are off-planet or in an editor, queue it for colonize_own() so everyone shares ownership.
        void* ap = (spaceext::in_space() && context() == 0) ? active_planet_record() : nullptr;
        uint32_t ap_id = readable(ap, 0x188) ? F<uint32_t>(ap, 0x184) : 0;
        if (!spaceext::in_space() || ap_id != msg.planet) {
            g_pending_host_shared_colonies.insert(spaceext::world_epoch(), msg.planet, kPendingHostColoniesMax);
            if (spaceext::in_space())
                H->run_outside_frame(flush_host_shared_colonies, nullptr);
            return;
        }
        if (!spaceext::in_space())
            return;
        g_pending_place_colonies.push(spaceext::world_epoch(), msg, kPendingPlaceColoniesMax);
        if (!g_place_colony_queued) {
            g_place_colony_queued = true;
            H->run_outside_frame(flush_pending_place_colonies, nullptr);
        }
    } else if (kind == K_KEPT_MIRRORS && !spaceext::is_host() && origin == 0) {
        // BUG-1648: Host broadcasts offline/restoring kept guest colonies so Guests mirror them immediately too.
        uint8_t n = r.u8();
        if (!r.ok() || n > 16)
            return;
        std::vector<spacemap::KeptMirrorInfo> list;
        for (uint8_t i = 0; i < n && r.ok(); i++) {
            spacemap::KeptMirrorInfo k;
            uint8_t nl = r.u8();
            if (!r.ok() || nl > 63 || r.left() < nl)
                return;
            k.name.assign((const char*)r.cur(), nl);
            r.skip(nl);
            k.restoring = r.u8() != 0;
            uint8_t pn = r.u8();
            if (!r.ok() || pn > 64)
                return;
            for (uint8_t j = 0; j < pn && r.ok(); j++)
                k.planets.push_back(r.u32());
            if (!k.name.empty() && !k.planets.empty())
                list.push_back(std::move(k));
        }
        if (!r.ok())
            return;
        g_guest_kept_mirrors = std::move(list);
        g_next_sync = 0;
    }
}

// the session is over: every mirror goes. On a mirror planet itself that waits until I leave it
// (its cities live in the planet's simulation; a save is not possible there anyway)
bool on_mirror_planet()
{
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    return ap && mirror_of_planet(F<uint32_t>(ap, 0x184)) != nullptr;
}
static void end_all()
{
    if (spaceext::in_space() && on_mirror_planet()) {
        g_end_pending = true;
        return;
    }
    g_end_pending = false;
    unapply_all();
    forget_all();
}
static void forget_all()
{
    for (auto& [n, m] : g_m)
        forget(m);
    g_m.clear();
    g_watch.clear();
    g_prev_planner_open = false;
    g_landed_city_flush_queued = false;
    g_landed_city_flush_planet = 0;
    g_last_landed_city_flush_at = -100.0;
    if (g_aborted_fix)
        g_aborted.clear();
    g_raid_quiet.clear();
    g_pending_defended.clear();
    g_pending_place_colonies.clear();
    g_place_colony_queued = false;
    g_pending_host_shared_colonies.clear();
    g_guest_kept_mirrors.clear();
    g_kept_mirrors_hash = 0;
    g_landed_unapplied = nullptr;
    g_landed_reapply_planet = 0;
    g_saving_own_mirror_planet = 0;
}

// lifecycle-exempt: a Space feature (space_ext.h), run by spaceext::session_end_all from the spacecoop.session hook
static void on_session_end()
{
    H->run_outside_frame([](void*) { end_all(); }, nullptr);
    g_my_raids_sent.clear();
    g_pending_defended.clear();
    g_pending_place_colonies.clear();
    g_place_colony_queued = false;
    g_pending_host_shared_colonies.clear();
    g_guest_kept_mirrors.clear();
    g_kept_mirrors_hash = 0;
    g_landed_unapplied = nullptr;
    g_landed_reapply_planet = 0;
    g_saving_own_mirror_planet = 0;
}

// ---------------- the Space page ----------------
static int mirrored(const Mirror& m)
{
    int n = 0;
    for (auto& [p, s] : m.planets)
        n += s.on;
    return n;
}

static std::vector<spaceext::Row> rows()
{
    std::vector<spaceext::Row> v;
    if (!spaceext::is_host() && own_world::space_other())
        return v;
    for (auto& [n, m] : g_m) {
        if (!mirrored(m))
            continue; // nothing of that partner is mirrored (all shared, or nothing yet)
        spaceext::Row r;
        char b[200];
        const char* rel = m.rel == spaceext::Relation::War ? spaceext::tr("at war")
                          : m.rel == spaceext::Relation::Ally ? spaceext::tr("ally")
                                                               : spaceext::tr("neutral");
        snprintf(b, sizeof b, spaceext::tr("%s: colonies in your galaxy: %d (%s)%s"),
                 empire_name(m).c_str(), mirrored(m), rel,
                 m.online ? "" : spaceext::tr(", away"));
        r.text = b;
        bool can_fly = (m.online && m.id < net::kMaxPlayers)
                           ? spacerivals::can_jump_to_partner(m.id)
                           : (!spacerivals::active() && !spacerivals::stage_rivals_wanted() && !spaceext::rivals() &&
                              m.rel == spaceext::Relation::Ally);
        if (!m.planets.empty() && can_fly) {
            uint32_t star = m.planets.begin()->first & 0xFFFFFFu;
            for (auto& [p, s] : m.planets)
                if (m.raids.count(p))
                    star = p & 0xFFFFFFu;
            uint8_t pid = m.online ? m.id : (uint8_t)0xFF;
            bool was_online = m.online;
            r.button = spaceext::tr("Fly there");
            r.on_click = [star, pid, was_online] {
                bool allowed = was_online ? spacerivals::can_jump_to_partner(pid)
                                          : (!spacerivals::active() && !spacerivals::stage_rivals_wanted() &&
                                             !spaceext::rivals());
                if (!allowed) {
                    spaceext::notice(spaceext::tr("can't fly: allies only in Rivals mode"));
                    return;
                }
                std::string e = spacecoop::travel(star);
                if (!e.empty())
                    spaceext::notice(std::string(i18n::tr("can't fly: ")) + i18n::tr(e.c_str()));
            };
        }
        v.push_back(std::move(r));
        if (can_fly && m.online && m.id < net::kMaxPlayers)
            for (auto& [p, b2] : m.raids)
                if (m.planets.count(p)) {
                    spaceext::Row q;
                    q.text = m.name + spaceext::tr(": colony raided! Defend it on the planet");
                    q.color = 0xFFFF6040;
                    uint32_t star = p & 0xFFFFFFu;
                    uint8_t pid = m.id;
                    q.button = spaceext::tr("Jump there");
                    q.on_click = [star, pid] {
                        if (!spacerivals::can_jump_to_partner(pid)) {
                            spaceext::notice(spaceext::tr("can't fly: allies only in Rivals mode"));
                            return;
                        }
                        std::string e = spacecoop::travel(star);
                        if (!e.empty())
                            spaceext::notice(std::string(i18n::tr("can't fly: ")) + i18n::tr(e.c_str()));
                    };
                    v.push_back(std::move(q));
                }
    }
    return v;
}

static std::string status()
{
    char b[400];
    int ap = 0, pl = 0, st = 0;
    for (auto& [n, m] : g_m)
        ap += m.applied, pl += (int)m.planets.size(), st += (int)m.stars.size();
    snprintf(b, sizeof b,
             "allies: mirrors=%d applied=%d stars=%d planets=%d hold=%d saves=%u unmirrors=%u applies=%u growth_blocked=%u "
             "raids_started=%u raids_won=%u raids_completed=%u end_pending=%d end_pending_done=%u",
             (int)g_m.size(), ap, st, pl, (int)g_hold, g_saves, g_unmirrors, g_applies, g_growth_blocked,
             g_raids_started, g_raids_won, g_raids_completed, (int)g_end_pending, g_end_pending_done);
    return std::string(b) + " npc_stars_taken=" + std::to_string(g_npc_stars_taken) + " npc_stars_refused=" +
           std::to_string(g_npc_stars_refused) + " rel_boosts=" + std::to_string(g_ally_rel_boosts) + " live_placed=" +
           std::to_string(g_live_colonies_placed) + " cities_read=" + std::to_string(g_cities_read) + " cities_applied=" +
           std::to_string(g_cities_applied) + " cities_made=" + std::to_string(g_cities_made) + (g_last.empty() ? "" : " last='" + g_last + "'");
}

static std::string hex(uint32_t v)
{
    char b[12];
    snprintf(b, sizeof b, "%08X", v);
    return b;
}

static std::string str16(void* s)
{
    if (!readable(s, 12))
        return "";
    const wchar_t* b = F<const wchar_t*>(s, 0);
    const wchar_t* e = F<const wchar_t*>(s, 4);
    if (!b || e <= b || e - b > 200 || !readable(b, (size_t)(e - b) * 2))
        return "";
    int len = (int)(e - b);
    int n = WideCharToMultiByte(CP_UTF8, 0, b, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return "";
    std::string o((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, b, len, o.data(), n, nullptr, nullptr);
    return o;
}

// a record-level colony of my own empire on `planet` (docs/re/space.md 15.2: the star claimed, tech 5,
// the cCivData of my empire, AddPlanet). "" = done; else why not: "wait" (restore only: the ship is at that
// planet, its live planet is not changed from under it) or a lasting reason. `restore` (BUG-0195, a guest's colony the host
// kept for it): a planet that is a colony already counts as done when it is mine, as a conflict when not.
// BUG-1151: a guest's own colony on a star an NPC empire owns in the host's world (a system it bought or conquered in
// its own game) was refused at its restore ("the star belongs to another empire") and lost. The restore now takes the
// star in the guest's own copy of the world with the game's own TransferStarOwnership (0xC353A0, the function the game
// runs when a system changes hands: the old empire's RemoveStarOwnership, the new one's AddStarOwnership, which makes
// every colony of the star the new owner's). Never on the host (its save keeps the NPC's star), never a partner's
// mirror empire (an NPC's home or last star is taken as the guest's own game had it: the empire ends in that copy).
// `coop.fix space.npc_star_colonies off`: refused (0.7.14).
static bool g_npc_star_fix = true;
COOP_FIX("space.npc_star_colonies", "BUG-1151", g_npc_star_fix,
         "space: a guest's own colony on a star an NPC empire owns in the host's world comes back (the guest's game takes the star)");
static std::string take_npc_star(void* star, uint32_t owner, uint32_t pol, uint32_t restoring_planet,
                                 const std::set<uint32_t>* batch)
{
    if (spaceext::is_host())
        return "the host's own world keeps its stars";
    for (auto& [n, m] : g_m)
        if (m.pol == owner)
            return "the star is a partner's";
    void* old = empire_of(owner);
    if (!old || !empire_of(pol) || !a_TransferStar)
        return "no empire to take the star from";
    size_t other_npc_tech5 = 0;
    for (void* pr : planets_of(star)) {
        if (!readable(pr, 0x1A4) || F<uint32_t>(pr, 0x194) != 5)
            continue;
        uint32_t pid = F<uint32_t>(pr, 0x184);
        if (pid == restoring_planet || (batch && batch->count(pid)))
            continue;
        other_npc_tech5++;
    }
    if (!should_allow_npc_star_takeover(other_npc_tech5)) {
        H->log(M, SK_INFO,
               "space allies: refusing NPC star %u takeover (empire %08X has %u other colony planet(s) there)",
               F<uint32_t>(star, 0x70), owner, (unsigned)other_npc_tech5);
        return "another empire has other colonies in this star system";
    }
    // (an NPC's home or last star too: the guest conquered it in its own game, where that empire ended; seen in the lab:
    // the game ends the empire in that copy, no fault, docs/re/space.md#space-npc-star-colonies)
    spaceext::star_transfer_internal_push(true);
    cdecl_call<void>(a_TransferStar, star, pol);
    spaceext::star_transfer_internal_push(false);
    if (F<uint32_t>(star, 0x54) != pol)
        return "the game kept the star with its empire";
    g_npc_stars_taken++;
    H->log(M, SK_INFO, "space allies: star %u of empire %08X is mine again (a colony of mine there, BUG-1151)",
           F<uint32_t>(star, 0x70), owner);
    return "";
}

// Pass 4 (SGA-07): Permanently detach an own_star mirror entry once colonize() adopts the planet
// into our own empire so a subsequent SaveGame/unapply(m) never reverts rec+0x194 to tech=0.
static void detach_own_star_mirror(uint32_t id)
{
    void* ap = context() == 0 ? active_planet_record() : nullptr;
    for (auto& [n, m] : g_m) {
        auto it = m.planets.find(id);
        if (it == m.planets.end() || !it->second.own)
            continue;
        if (!it->second.on && !it->second.civ.empty() && it->second.rec != ap)
            free_detached_civs(it->second.civ);
        else
            it->second.civ.clear(); // rec+0x15C now permanently owns the colony cCivData
        if (it->second.rec)
            vcall<void>(it->second.rec, 1);
        m.planets.erase(it);
        m.wanted.erase(std::remove(m.wanted.begin(), m.wanted.end(), id), m.wanted.end());
        m.skipped.erase(id);
        if (H && M)
            H->log(M, SK_INFO, "space allies: detached adopted own-star mirror colony %08X from '%s'", id,
                   m.name.c_str());
    }
}

static std::string colonize(uint32_t id, bool restore, const std::set<uint32_t>* batch = nullptr)
{
    void* me = player_empire();
    void* rec = planet_record(id);
    void* star = rec ? spacecoop::star_record(id & 0xFFFFFFu) : nullptr;
    if (!me || !rec || !star)
        return "no such planet";
    uint32_t pol = F<uint32_t>(me, 0x84);
    if (restore && context() == 0 && active_planet_record() == rec) // (only while landed on the planet; BUG-1578)
        return "wait";
    // BUG-1787 (SPACE-06): in Space Together, if our own ally mirror temporarily owns this star, unapply
    // that mirror first so Host/Guest can reclaim the star cleanly into the shared empire.
    if (restore && !spaceext::rivals() && !spacerivals::active()) {
        uint32_t cur_owner = F<uint32_t>(star, 0x54);
        if (cur_owner != 0xFFFFFFFFu && cur_owner != pol) {
            for (auto& [n, m] : g_m) {
                if (m.applied && m.emp && m.pol == cur_owner) {
                    // Pass 4 (SGA-02): Refuse to unapply mirror `m` while landed on ANY planet belonging to `m`.
                    int ctx = context();
                    void* ap = ctx == 0 ? active_planet_record() : nullptr;
                    uint32_t ap_id = (ap && readable(ap, 0x188)) ? F<uint32_t>(ap, 0x184) : 0;
                    if (spacerivals::should_wait_colonize_mirror_unapply(ctx, ap_id,
                                                                         ap_id && mirror_of_planet(ap_id) == &m))
                        return "wait";
                    unapply(m);
                    break;
                }
            }
        }
    }
    if (F<uint32_t>(star, 0x54) != 0xFFFFFFFFu && F<uint32_t>(star, 0x54) != pol) {
        if (!restore || !g_npc_star_fix)
            return "the star belongs to another empire";
        std::string why = take_npc_star(star, F<uint32_t>(star, 0x54), pol, id, batch); // BUG-1151
        if (!why.empty()) {
            g_npc_stars_refused++;
            return why;
        }
    }
    if (restore && F<uint32_t>(rec, 0x194) == 5) {
        if (F<uint32_t>(star, 0x54) != pol)
            return "a colony of another empire";
        detach_own_star_mirror(id);
        return "";
    }
    if (F<uint32_t>(rec, 0x194) >= 4 && restore)
        return "a civilization lives there";
    uint32_t prev_emp = F<uint32_t>(star, 0x54);
    F<uint32_t>(star, 0x54) = pol;
    if (prev_emp == 0xFFFFFFFFu) {
        F<int>(star, 0x4C) = 5;
        F<uint32_t>(star, 0x5C) |= 0x100u;
    }
    thiscall<void>(a_AddStar, me, star);
    cdecl_call<void>(a_PlanetTech, rec, 5);
    cdecl_call<void>(a_FillPlanet, rec, 5);
    if (planet_needs_city_sanitize(rec))
        spacerivals::sanitize_planet_cities(rec); // BUG-1617: FillPlanetDataForTechLevel leaves pos=(0,0,0) -> 0x00BBD808
    thiscall<void>(a_AddPlanet, me, rec);
    planet_set_pol(rec, pol);
    return "";
}

// ---------------- BUG-1151: a guest colony's cities across its restore ----------------
// The restore made a record-level colony with FillPlanetDataForTechLevel: one or two generated cities, no buildings, no
// spice: what the guest built there was gone. The guest now sends its colony's cities as its game keeps them in the
// planet record (cCivData +0x3C: cCityData, the fields the game's own save writes, docs/re/space.md#space-colony-cities;
// wire/space_map.h City), the host keeps them with the colony (also on its disk), and the restore writes them back
// into the generated civilization: the same cities (a missing one made the way the game makes one: its allocator and
// constructor, then AddCityData), each with its position, size, turrets, spice, name and building entries. Only into a
// record whose planet is not the active one (the city maker builds the live cCity objects of the active planet only,
// docs/re/space.md#space-city-data; a planet of the system the ship is in has a cPlanet but no cities). The civilization's turret and building
// counts are made again from the cities. `coop.fix space.colony_cities off`: the generated city only (0.7.14).
static bool g_cities_fix = true;
COOP_FIX("space.colony_cities", "BUG-1151", g_cities_fix,
         "space: a guest's restored colony gets its own cities back (buildings, turrets, spice), not one generated city");
static void* my_civ(void* rec)
{
    uint32_t pol = my_pol();
    for (void* cd : ptr_vec((uint8_t*)rec + 0x15C, 32))
        if (readable(cd, 0x50) && F<uint32_t>(cd, 0x14) == pol)
            return cd;
    return nullptr;
}

bool peer_supports_cities_v2(uint8_t peer_id)
{
    if (!spaceext::connected() || !spaceext::ctx().sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> fam;
    if (spaceext::is_host()) {
        if (peer_id == spaceext::my_id())
            return true;
        return spaceext::peer_families(peer_id, has, fam) &&
               net::compat::has_minor(fam, has, (uint8_t)net::Family::space, 1, kCitiesV2SpaceMinor);
    }
    return spaceext::ctx().sess->host_families(has, fam) &&
           net::compat::has_minor(fam, has, (uint8_t)net::Family::space, 1, kCitiesV2SpaceMinor);
}

bool all_peers_support_cities_v2()
{
    if (!spaceext::connected() || !spaceext::ctx().sess)
        return false;
    if (spaceext::is_host()) {
        uint8_t me = spaceext::my_id();
        for (const auto& pl : spaceext::ctx().sess->players()) {
            if (pl.id == me)
                continue;
            if (!peer_supports_cities_v2(pl.id))
                return false;
        }
        return true;
    }
    bool has = false;
    std::vector<net::FamilyRev> fam;
    return spaceext::ctx().sess->host_families(has, fam) &&
           net::compat::has_minor(fam, has, (uint8_t)net::Family::space, 1, kCitiesV2SpaceMinor);
}

static std::vector<uint8_t> cities_read(uint32_t id)
{
    void* rec = planet_record(id);
    void* civ = rec ? my_civ(rec) : nullptr;
    if (!civ)
        return {};
    if (!g_in_landed_city_flush && context() == 0 && active_planet_record() == rec && a_WriteCityData && a_NounMgr &&
        a_AllCities) {
        void* nm = cdecl_call<void*>(a_NounMgr);
        void* vec = nm ? thiscall<void*>(a_AllCities, nm) : nullptr;
        uint32_t mp = my_pol();
        bool has_own_city = false;
        bool urgent_flush = false;
        for (void* city : ptr_vec(vec, 256)) {
            if (!readable(city, 0x348) || F<uint32_t>(city, 0x30) != mp)
                continue;
            void* cd = F<void*>(city, 0x2F0);
            if (!readable(cd, 0xC4))
                continue;
            has_own_city = true;
            bool bad_pose = spaceallies::city_pose_needs_sanitize(F<float>(cd, 0x00), F<float>(cd, 0x04),
                                                                  F<float>(cd, 0x08), F<float>(cd, 0x0C),
                                                                  F<float>(cd, 0x10), F<float>(cd, 0x14),
                                                                  F<float>(cd, 0x18));
            uint8_t* cb = F<uint8_t*>(cd, 0x7C);
            uint8_t* ce = F<uint8_t*>(cd, 0x80);
            size_t cd_blds = (cb && ce > cb) ? (size_t)(ce - cb) / wire::space_map::kBuildingBytes : 0;
            size_t live_blds = ptr_vec((uint8_t*)city + 0x340, 256).size();
            if (bad_pose || (cd_blds == 0 && live_blds > 0)) {
                urgent_flush = true;
                break;
            }
        }
        // Pass 3 (SGA-32): Flush WriteCityData outside Present() for populated landed colony edits
        // (rate-limited to >= 2.0 s between non-urgent periodic syncs, plus immediate on planner exit).
        double now = H ? H->time_seconds() : 0.0;
        if (urgent_flush || (has_own_city && now - g_last_landed_city_flush_at >= 2.0))
            schedule_landed_city_flush(id);
    }
    std::vector<wire::space_map::City> v;
    std::vector<CityExtra> extras;
    for (void* c : ptr_vec((uint8_t*)civ + 0x3C, wire::space_map::kCityMax)) {
        if (!readable(c, 0xC4))
            continue;
        wire::space_map::City x;
        memcpy(x.pos, (uint8_t*)c, 12);
        memcpy(x.rot, (uint8_t*)c + 0x0C, 16);
        x.spice = F<float>(c, 0x1C);
        x.max_size = F<int32_t>(c, 0x20);
        x.size = F<int32_t>(c, 0x24);
        x.turrets = F<uint8_t>(c, 0x28);
        x.income = F<int32_t>(c, 0x2C);
        x.happy = F<float>(c, 0x30);
        x.specialty = F<int32_t>(c, 0x34);
        x.wall = F<uint32_t>(c, 0xB8);
        x.name = str16((uint8_t*)c + 0x40);
        uint8_t* b = F<uint8_t*>(c, 0x7C);
        uint8_t* e = F<uint8_t*>(c, 0x80);
        size_t n = b && e > b ? (size_t)(e - b) / wire::space_map::kBuildingBytes : 0;
        if (n > wire::space_map::kBuildingMax || !readable(b, n * wire::space_map::kBuildingBytes))
            n = 0;
        for (size_t i = 0; i < n; i++)
            x.buildings.emplace_back(b + i * 0x38, b + (i + 1) * 0x38);
        // Pass 2 (#302 #6): Read cCityData::mSummary[14] (+0x60..+0x7B) and mOrnaments (+0x90, 0x34-byte POD).
        CityExtra ex;
        memcpy(ex.summary.data(), (uint8_t*)c + 0x60, kCitySummaryCount * sizeof(uint16_t));
        uint8_t* ob = F<uint8_t*>(c, 0x90);
        uint8_t* oe = F<uint8_t*>(c, 0x94);
        size_t on = ob && oe > ob ? (size_t)(oe - ob) / kCityOrnamentBytes : 0;
        if (on > kCityOrnamentMax || !readable(ob, on * kCityOrnamentBytes))
            on = 0;
        ex.ornaments.resize(on);
        for (size_t i = 0; i < on; i++)
            memcpy(ex.ornaments[i].data(), ob + i * kCityOrnamentBytes, kCityOrnamentBytes);
        v.push_back(std::move(x));
        extras.push_back(std::move(ex));
    }
    if (v.empty())
        return {};
    g_cities_read++;
    // Pass 3 (PRB-02 / SGA-32): Gate v2 on all connected peers supporting space >= 1.13.
    return put_cities_v2(v, extras, all_peers_support_cities_v2());
}

static int popcount8(uint8_t v)
{
    int n = 0;
    for (; v; v &= v - 1)
        n++;
    return n;
}

// Release a plain cCityData (0xC4, no vtable) matching Spore's cCityData::~cCityData (0x00FF1270):
// frees heap-owned EASTL vector (+0xA4/+0x90/+0x7C) and string16 (+0x50/+0x40) buffers, then c itself.
void free_city_data(void* c)
{
    if (!c || !a_GameFree || !readable(c, 0xC4))
        return;
    for (uintptr_t off : {uintptr_t(0xA4), uintptr_t(0x90), uintptr_t(0x7C)}) {
        uint8_t* p = F<uint8_t*>(c, off);
        if (p && readable(p - 4, 4) && *(const uint32_t*)(p - 4) != 0)
            cdecl_call<void>(a_GameFree, (void*)p);
        F<void*>(c, off) = nullptr;
        F<void*>(c, off + 4) = nullptr;
        F<void*>(c, off + 8) = nullptr;
    }
    for (uintptr_t off : {uintptr_t(0x50), uintptr_t(0x40)}) {
        uintptr_t b = (uintptr_t)F<void*>(c, off);
        uintptr_t cap = (uintptr_t)F<void*>(c, off + 8);
        // Empty eastl::string16 points to static sEmptyString with cap == b + 2 bytes; only free when > 2 bytes.
        if (b && cap > b && (((cap - b) & ~uintptr_t(1)) > 2u))
            cdecl_call<void>(a_GameFree, (void*)b);
        F<void*>(c, off) = nullptr;
        F<void*>(c, off + 4) = nullptr;
        F<void*>(c, off + 8) = nullptr;
    }
    uint8_t* cb = (uint8_t*)c;
    if (readable(cb - 4, 4) && *(const uint32_t*)(cb - 4) != 0)
        cdecl_call<void>(a_GameFree, c);
}

// "" written, "wait" (the planet is loaded), else why not
static std::string cities_apply_into(void* rec, void* civ, const std::vector<uint8_t>& blob, bool check_active,
                                     bool preserve_spice)
{
    if (!g_cities_fix)
        return "off";
    std::vector<wire::space_map::City> v;
    std::vector<CityExtra> extras;
    bool is_v2 = false;
    if (!get_cities_v2(blob, v, extras, &is_v2) || v.empty())
        return "no cities in the record";
    if (!rec)
        return "no such planet";
    if (check_active && context() == 0 && active_planet_record() == rec) // its cities are live only while landed (ctx 0, BUG-1578)
        return "wait";
    if (!civ)
        return "no civilization there";
    if (!a_GameAlloc || !a_CityName || !a_CityCtor || !a_AddCityData || !a_BuildingReserve || !a_StrAssign)
        return "symbols missing";
    auto cities = ptr_vec((uint8_t*)civ + 0x3C, 64);
    std::vector<float> old_spice;
    if (preserve_spice) {
        old_spice.reserve(cities.size());
        for (void* c : cities)
            old_spice.push_back(readable(c, 0x20) ? F<float>(c, 0x1C) : 0.f);
    }
    if (v.size() < cities.size()) {
        // SP-16: shrink civ+0x3C vector when fewer cities are restored than currently exist,
        // freeing truncated plain cCityData structs via GeneralAllocator::delete_.
        void** b = F<void**>(civ, 0x3C);
        void** e = F<void**>(civ, 0x40);
        if (b && e > b && (size_t)(e - b) == cities.size()) {
            for (size_t i = v.size(); i < cities.size(); i++) {
                free_city_data(b[i]);
                b[i] = nullptr;
            }
            F<void**>(civ, 0x40) = b + v.size();
            cities.resize(v.size());
        }
    }
    for (size_t i = 0; i < v.size(); i++) {
        const auto& x = v[i];
        void* c = i < cities.size() ? cities[i] : nullptr;
        bool fresh = !c;
        if (fresh) { // as FillPlanetDataForTechLevel makes one (0xB96FC3): the game's allocator, the constructor
            void* mem = cdecl_call<void*>(a_GameAlloc, 0xC4u, (void*)a_CityName, 0, 0, 0, 0);
            if (!mem)
                break;
            c = thiscall<void*>(a_CityCtor, mem);
            g_cities_made++;
        }
        if (!readable(c, 0xC4)) {
            if (fresh)
                free_city_data(c);
            continue;
        }
        memcpy((uint8_t*)c, x.pos, 12);
        memcpy((uint8_t*)c + 0x0C, x.rot, 16);
        F<float>(c, 0x1C) = (preserve_spice && i < old_spice.size()) ? old_spice[i] : x.spice;
        F<int32_t>(c, 0x20) = x.max_size;
        F<int32_t>(c, 0x24) = x.size;
        F<uint8_t>(c, 0x28) = x.turrets;
        F<int32_t>(c, 0x2C) = x.income;
        F<float>(c, 0x30) = x.happy;
        F<int32_t>(c, 0x34) = x.specialty;
        if (x.wall)
            F<uint32_t>(c, 0xB8) = x.wall; // (cCityData::SetWallStyle 0xFF0230 is this store)
        if (!x.name.empty()) {
            std::u16string w;
            int n = MultiByteToWideChar(CP_UTF8, 0, x.name.data(), (int)x.name.size(), nullptr, 0);
            if (n > 0) {
                w.resize((size_t)n);
                MultiByteToWideChar(CP_UTF8, 0, x.name.data(), (int)x.name.size(), (wchar_t*)w.data(), n);
                thiscall<void>(a_StrAssign, (uint8_t*)c + 0x40, w.data(), w.data() + w.size());
            }
        }
        // the building list: plain 0x38-byte entries (no destructor): emptied, room made by the game's own reserve
        // (its allocator), then the entries copied in (0xFF1500, the game's insert, takes a position before the end
        // only: an append through it ran past the vector's start, lab 20261115-132419)
        F<uint8_t*>(c, 0x80) = F<uint8_t*>(c, 0x7C);
        thiscall<void>(a_BuildingReserve, (uint8_t*)c + 0x7C, (uint32_t)x.buildings.size());
        uint8_t* end = F<uint8_t*>(c, 0x80);
        if (x.buildings.size() && (!end || F<uint8_t*>(c, 0x84) < end + x.buildings.size() * 0x38)) {
            if (fresh)
                free_city_data(c);
            continue; // (no room: the reserve failed)
        }
        for (auto& e : x.buildings) {
            memcpy(end, e.data(), 0x38);
            end += 0x38;
        }
        F<uint8_t*>(c, 0x80) = end;
        // Pass 2 (#302 #6) + Pass 3 (PRB-02 / SGA-32): Apply cCityData::mSummary[14] (+0x60..+0x7B)
        // and mOrnaments (+0x90, 0x34-byte POD) when receiving a v2 blob (including clearing stale
        // summary/ornaments when empty); never wipe them when receiving a legacy v0.8.11 v1 blob.
        if (is_v2) {
            const CityExtra empty_ex{};
            const CityExtra& ex = i < extras.size() ? extras[i] : empty_ex;
            memcpy((uint8_t*)c + 0x60, ex.summary.data(), kCitySummaryCount * sizeof(uint16_t));
            F<uint8_t*>(c, 0x94) = F<uint8_t*>(c, 0x90);
            if (!ex.ornaments.empty() && a_OrnamentReserve) {
                thiscall<void>(a_OrnamentReserve, (uint8_t*)c + 0x90, (uint32_t)ex.ornaments.size());
                uint8_t* oend = F<uint8_t*>(c, 0x94);
                if (oend && F<uint8_t*>(c, 0x98) >= oend + ex.ornaments.size() * kCityOrnamentBytes) {
                    for (const auto& oe : ex.ornaments) {
                        memcpy(oend, oe.data(), kCityOrnamentBytes);
                        oend += kCityOrnamentBytes;
                    }
                    F<uint8_t*>(c, 0x94) = oend;
                }
            }
        }
        if (fresh)
            thiscall<void>(a_AddCityData, civ, c);
    }
    if (planet_needs_city_sanitize(rec))
        spacerivals::sanitize_planet_cities(rec); // BUG-1617: guard against zero/NaN city poses from wire blobs
    // the civilization's counts as AddCityData keeps them: turrets, and the size without the turrets
    int turrets = 0, buildings = 0;
    for (void* c : ptr_vec((uint8_t*)civ + 0x3C, 64))
        if (readable(c, 0x2C)) {
            int t = popcount8(F<uint8_t>(c, 0x28));
            turrets += t;
            buildings += std::max(0, F<int32_t>(c, 0x24) - t);
        }
    F<int32_t>(civ, 0x20) = turrets;
    F<int32_t>(civ, 0x24) = std::max(0, buildings);
    g_cities_applied++;
    return "";
}

static std::string cities_apply(uint32_t id, const std::vector<uint8_t>& blob)
{
    void* rec = planet_record(id);
    if (!rec)
        return "no such planet";
    void* civ = my_civ(rec);
    if (!civ)
        return "no civilization of mine there";
    std::string why = cities_apply_into(rec, civ, blob, true, false);
    if (why.empty())
        H->log(M, SK_INFO, "space allies: colony %08X got its cities back (BUG-1151)", id);
    return why;
}

void on_partner_cities_updated(uint8_t /*owner*/, uint32_t /*planet*/) { g_next_sync = 0; }

std::string apply_shared_colony_cities(uint32_t planet, const std::vector<uint8_t>& blob)
{
    void* rec = planet_record(planet);
    if (!rec)
        return "no such planet";
    void* civ = my_civ(rec);
    if (!civ)
        return "no civilization of mine there";
    std::string why = cities_apply_into(rec, civ, blob, true, true);
    if (why.empty())
        H->log(M, SK_INFO, "space allies: persisted shared colony %08X cities off-planet", planet);
    return why;
}

static std::string describe_cities(uint32_t id)
{
    void* rec = planet_record(id);
    void* civ = rec ? my_civ(rec) : nullptr;
    if (!civ)
        return "cities " + hex(id) + ": no civilization of mine\n";
    char b[200];
    snprintf(b, sizeof b, "cities %08X n=%u civ_turrets=%d civ_buildings=%d\n", id,
             (unsigned)ptr_vec((uint8_t*)civ + 0x3C, 64).size(), F<int32_t>(civ, 0x20), F<int32_t>(civ, 0x24));
    std::string o = b;
    int i = 0;
    for (void* c : ptr_vec((uint8_t*)civ + 0x3C, 64)) {
        if (!readable(c, 0xC4))
            continue;
        uint8_t* bb = F<uint8_t*>(c, 0x7C);
        uint8_t* be = F<uint8_t*>(c, 0x80);
        size_t n = bb && be > bb ? (size_t)(be - bb) / 0x38 : 0;
        snprintf(b, sizeof b, "  city %d spice=%.1f size=%d max=%d turrets=%02X income=%d buildings=%u name='%s' classes", i++,
                 F<float>(c, 0x1C), F<int32_t>(c, 0x24), F<int32_t>(c, 0x20), F<uint8_t>(c, 0x28), F<int32_t>(c, 0x2C),
                 (unsigned)n, str16((uint8_t*)c + 0x40).c_str());
        o += b;
        for (size_t k = 0; k < n && k < 64 && readable(bb, n * 0x38); k++)
            o += " " + hex(F<uint32_t>(bb + k * 0x38, 0x34));
        o += "\n";
    }
    return o;
}

static std::string describe_star(uint32_t id)
{
    void* s = spacecoop::star_record(id);
    if (!s)
        return "star " + std::to_string(id) + ": not found\n";
    uint32_t pol = F<uint32_t>(s, 0x54);
    void* e = empire_of(pol);
    std::string o = "star " + std::to_string(id) + " '" + str16((uint8_t*)s + 0x60) + "' emp=" + hex(pol) +
                    " owner='" + (e ? str16((uint8_t*)e + 0x3C) : std::string("-")) + "'" +
                    (pol == my_pol() ? " (mine)" : "") + " tech=" + std::to_string(F<int>(s, 0x4C)) +
                    " flags=" + hex(F<uint32_t>(s, 0x5C)) + "\n";
    for (void* p : planets_of(s)) {
        if (!readable(p, 0x1A4))
            continue;
        o += "  planet " + hex(F<uint32_t>(p, 0x184)) + " '" + str16((uint8_t*)p + 0x18) +
             "' tech=" + std::to_string(F<int>(p, 0x194));
        if (void* lp = loaded_planet(p)) // the loaded cPlanet's political id (cGameData vt+0x4C)
            if (readable((uint8_t*)lp + 0xD4, 0x34))
                o += " loaded(pol=" + hex(vcall<uint32_t>((uint8_t*)lp + 0xD4, 0x4C / 4)) + ")";
        for (void* cd : ptr_vec((uint8_t*)p + 0x15C, 32))
            if (readable(cd, 0x48))
                o += " civ(pol=" + hex(F<uint32_t>(cd, 0x14)) + " cities=" +
                     std::to_string((F<uint8_t*>(cd, 0x40) - F<uint8_t*>(cd, 0x3C)) / 4) + ")";
        o += "\n";
    }
    return o;
}

static std::string debug(const std::vector<std::string>& a)
{
    if (a.empty() || a[0] == "status")
        return status();
    if (a[0] == "list") {
        std::string o = status() + "\n";
        for (auto& [n, m] : g_m) {
            o += "mirror '" + n + "' id=" + std::to_string(m.id) + (m.online ? " online" : " away") +
                 " pol=" + hex(m.pol) + " applied=" + std::to_string(m.applied) + " name='" +
                 (m.emp && m.applied ? str16((uint8_t*)m.emp + 0x3C) : std::string("")) + "' rel=" +
                 std::to_string((int)m.rel) + " wanted=" + std::to_string(m.wanted.size()) + "\n";
            for (auto& [s, z] : m.stars)
                o += "  star " + std::to_string(s) + "\n";
            for (auto& [p, z] : m.planets)
                o += "  planet " + hex(p) + (z.own ? " OWN" : "") + (m.raids.count(p) ? " RAIDED" : "") + "\n";
            for (auto& [p, why] : m.skipped)
                o += "  skipped " + hex(p) + ": " + why + "\n";
        }
        return o;
    }
    if (a[0] == "star" && a.size() > 1)
        return describe_star((uint32_t)strtoul(a[1].c_str(), nullptr, 0));
    if (a[0] == "planet" && a.size() > 1)
        return describe_star((uint32_t)strtoul(a[1].c_str(), nullptr, 16) & 0xFFFFFFu);
    if (a[0] == "fake" && a.size() > 2) { // tests: fake <name> <PlanetID hex>...: a mirror without a partner
        Mirror& m = g_m[a[1]];
        m.name = a[1];
        m.id = 0xFF;
        m.online = false;
        m.color = 0xFF40C0FF;
        m.wanted.clear();
        for (size_t i = 2; i < a.size(); i++)
            m.wanted.push_back((uint32_t)strtoul(a[i].c_str(), nullptr, 16));
        apply(m);
        return describe_star(m.wanted[0] & 0xFFFFFFu);
    }
    if (a[0] == "apply") {
        g_hold = false;
        apply_all();
        return status();
    }
    if (a[0] == "civ" && a.size() > 1) { // tests (BUG-0838): civ <PlanetID hex>: the record and its cCivData now
        uint32_t id = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        void* rec = planet_record(id);
        std::string out = "planet " + a[1] + " rec=" + hex((uint32_t)(uintptr_t)rec) + " civ=";
        for (void* c : rec ? ptr_vec((uint8_t*)rec + 0x15C, 64) : std::vector<void*>{})
            out += hex((uint32_t)(uintptr_t)c) + ",";
        for (auto& [n, m] : g_m)
            if (auto it = m.planets.find(id); it != m.planets.end())
                out += " kept_rec=" + hex((uint32_t)(uintptr_t)it->second.rec) + " kept_civ=" +
                       std::to_string(it->second.civ.size()) + " on=" + std::to_string((int)it->second.on);
        return out + " dropped=" + std::to_string(g_snaps_dropped) + "\n";
    }
    if (a[0] == "near") { // BUG-1144: the game's list of owned stars nearby (cSimulatorSpaceGame +0x30 -> +0x7C)
        void* ns = near_stars();
        if (!ns)
            return "no near list\n";
        std::vector<void*> v = ptr_vec((uint8_t*)ns + 0x7C, 256);
        uint32_t me = my_pol();
        std::string o = "near " + std::to_string(v.size()) + " rebuilds=" + std::to_string(g_near_rebuilds) +
                        " apply_star_back=" + std::to_string(g_apply_star_back) + "\n";
        int stale = 0;
        for (void* s : v) {
            if (!readable(s, 0x74))
                continue;
            uint32_t pol = F<uint32_t>(s, 0x54);
            bool ok = pol == me || empire_of(pol);
            stale += !ok;
            o += "star " + std::to_string(F<uint32_t>(s, 0x70)) + " owner=" + hex(pol) + " flags=" + hex(F<uint32_t>(s, 0x5C)) +
                 (pol == me ? " (mine)" : ok ? " empire" : " NO EMPIRE") + "\n";
        }
        return o + "stale=" + std::to_string(stale) + "\n";
    }
    if (a[0] == "remove") { // unmirror (as before a save), no re-apply until "apply"
        unapply_all();
        g_hold = true;
        g_reapply_at = 1e18;
        return status();
    }
    if (a[0] == "detach" && a.size() > 1) { // tests (BUG-0071): mirror <name> becomes a plain empire of this
        // galaxy: no contact, no alliance, its star and colony stay, the mod forgets it
        auto it = g_m.find(a[1]);
        if (it == g_m.end() || !it->second.applied)
            return "no such applied mirror\n";
        set_relation(it->second, false);
        for (auto& [id, p] : it->second.planets)
            if (p.rec)
                vcall<void>(p.rec, 1);
        std::string pol = hex(it->second.pol);
        g_m.erase(it);
        return "detached " + pol + "\n";
    }
    if (a[0] == "drop") { // forget every mirror (after unmirroring it)
        unapply_all();
        for (auto& [n, m] : g_m)
            forget(m);
        g_m.clear();
        return status();
    }
    if (a[0] == "empire" && a.size() > 1) {
        void* e = empire_of((uint32_t)strtoul(a[1].c_str(), nullptr, 16));
        if (!e)
            return "no empire\n";
        return "empire " + a[1] + " '" + str16((uint8_t*)e + 0x3C) + "' stars=" +
               std::to_string(ptr_vec((uint8_t*)e + 0x88).size()) + " home=" + std::to_string(F<uint32_t>(e, 0xB0)) +
               " color=" + hex(F<uint32_t>(e, 0x10)) + " allies=" + std::to_string(ptr_vec((uint8_t*)e + 0x70).size()) +
               " enemies=" + std::to_string(ptr_vec((uint8_t*)e + 0x5C).size()) + " at=" + hex((uint32_t)(uintptr_t)e) +
               "\n";
    }
    if (a[0] == "abortedfix" && a.size() > 1) { // BUG-0136: 0 = aborted raids stay in the set for good
        g_aborted_fix = a[1] != "0";
        return std::string("abortedfix ") + (g_aborted_fix ? "1" : "0") + " aborted=" + std::to_string(g_aborted.size()) + "\n";
    }
    if (a[0] == "samegalaxy" && a.size() > 1) { // tests (BUG-0225): as if a new galaxy's player cEmpire had the old address
        g_same_galaxy = a[1] != "0";
        return std::string("samegalaxy ") + (g_same_galaxy ? "1" : "0") + "\n";
    }
    if (a[0] == "reloadfix" && a.size() > 1) { // BUG-0038: 0 = reuse the old galaxy's cEmpire after a reload
        g_reload_fix = a[1] != "0";
        return std::string("reloadfix ") + (g_reload_fix ? "1" : "0") + " resets=" + std::to_string(g_reload_resets) +
               "\n";
    }
    if (a[0] == "nextpol") { // cStarManager +0x1D4: the next political id NextPoliticalID hands out
        void* sm = star_mgr();
        if (sm && a.size() > 1 && a[1] == "bump") // tests: take one id, as a new empire would
            thiscall<uint32_t>(a_NextPol, sm, 1);
        return sm ? "nextpol " + hex(F<uint32_t>(sm, 0x1D4)) + "\n" : "no star manager\n";
    }
    if (a[0] == "cities") { // on a planet: the cities and their owners
        void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
        void* vec = nm && a_AllCities ? thiscall<void*>(a_AllCities, nm) : nullptr;
        std::string o;
        for (void* c : ptr_vec(vec, 256))
            if (readable(c, 0x130)) {
                void* e = empire_of(F<uint32_t>(c, 0x30));
                // cCity +0x124 position; the own ship +0x38 (tests fly over it)
                float* p = &F<float>(c, 0x124);
                void* pm = a_PlayerUFO ? cdecl_call<void*>(a_PlayerUFO) : nullptr;
                void* me = readable(pm, 0x44) ? F<void*>(pm, 0x40) : nullptr;
                float d = -1, xy[2] = {-1, -1};
                if (readable(me, 0x48)) {
                    float* q = &F<float>(me, 0x38);
                    d = std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]));
                }
                int on = H->world_to_screen ? H->world_to_screen(p, xy) : 0;
                char t[96];
                snprintf(t, sizeof t, " dist %.0f screen %d %.0f %.0f", d, on, xy[0], xy[1]);
                o += "city pol=" + hex(F<uint32_t>(c, 0x30)) + " owner='" + (e ? str16((uint8_t*)e + 0x3C) : std::string("-")) +
                     "'" + t + "\n";
            }
        return o.empty() ? "no cities\n" : o;
    }
    if (a[0] == "fight") { // tests: hit the ships of my raids on mirror colonies (the game's damage, as my shots)
        float dmg = a.size() > 1 ? (float)atof(a[1].c_str()) : 1000.f;
        std::set<void*> mine;
        for (auto& [rec, mi] : active_raids())
            if (mirror_of_planet(F<uint32_t>(rec, 0x184)))
                mine.insert(mi);
        void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
        void* vec = nm && a_AllUFOs ? thiscall<void*>(a_AllUFOs, nm) : nullptr;
        void* pm = a_PlayerUFO ? cdecl_call<void*>(a_PlayerUFO) : nullptr;
        void* me = readable(pm, 0x44) ? F<void*>(pm, 0x40) : nullptr;
        if (!me || !a_TakeDamage)
            return "no ship\n";
        uint32_t pol = my_pol();
        int n = 0;
        float dir[3] = {0, 0, 1};
        for (void* u : ptr_vec(vec, 512))
            if (u != me && readable(u, 0x808) && mine.count(F<void*>(u, 0x800)) && F<float>(u, 0x540) > 0 &&
                F<uint32_t>(u, 0x30) != pol && !mirror_pol(F<uint32_t>(u, 0x30))) { // the raiders, not the defenders
                thiscall<void>(a_TakeDamage, (uint8_t*)u + 0x508, dmg, pol, 0, (const float*)dir, (uint8_t*)me + 0x508);
                n++;
            }
        return "hit " + std::to_string(n) + " raid ships\n";
    }
    if (a[0] == "missions") { // tests (BUG-0199): every mission noun of this game; "missions done <ptr>": SetState(5)
        if (a.size() > 2 && a[1] == "done" && a_SetState) {
            void* want = (void*)(uintptr_t)strtoul(a[2].c_str(), nullptr, 16);
            for (void* m : missions())
                if (m == want) {
                    thiscall<void>(a_SetState, m, 5); // completed: the mission's own OnCompleted pays (docs/re/space.md 7.5)
                    return "mission " + hex((uint32_t)(uintptr_t)m) + " state " + std::to_string(F<int>(m, 0x84)) + "\n";
                }
            return "no such mission\n";
        }
        std::string o;
        char b[200];
        for (void* m : missions())
            if (readable(m, 0x134)) {
                snprintf(b, sizeof b, "mission %08X id %08X state %d giver %08X reward %.0f flags %X\n",
                         (uint32_t)(uintptr_t)m, F<uint32_t>(m, 0x78), F<int>(m, 0x84), F<uint32_t>(m, 0x8C),
                         F<float>(m, 0xA0), F<uint32_t>(m, 0x130));
                o += b;
            }
        return o.empty() ? "no missions\n" : o;
    }
    if (a[0] == "raids") {
        std::string o;
        auto ships = raid_ships();
        for (auto& [rec, m] : active_raids())
            o += "raid " + hex(F<uint32_t>(m, 0x78)) + " on " + hex(F<uint32_t>(rec, 0x184)) + " state " +
                 std::to_string(F<int>(m, 0x84)) + " bombers " + std::to_string(F<int>(m, 0x1F8)) +
                 " ships " + std::to_string(ships.count(m) ? ships[m] : 0) +
                 (mirror_of_planet(F<uint32_t>(rec, 0x184)) ? " (mirror colony)" : "") + "\n";
        return o.empty() ? "no raids\n" : o;
    }
    if (a[0] == "raid" && a.size() > 1 && a_StartRaid) { // tests: a raid on a planet of my galaxy (`raid -start`)
        void* rec = planet_record((uint32_t)strtoul(a[1].c_str(), nullptr, 16));
        if (!rec)
            return "no such planet\n";
        thiscall<int>(a_StartRaid, nullptr, 0, rec, a.size() > 2 ? atoi(a[2].c_str()) : 3);
        return "raid started\n";
    }
    if (a[0] == "free") { // tests: unowned stars near mine (StarID distance)
        void* sm = star_mgr();
        uint32_t here = spacecoop::star_record(F<uint32_t>(player_empire(), 0xB0)) ? F<uint32_t>(player_empire(), 0xB0) : 0;
        void* hs = spacecoop::star_record(here);
        if (!sm || !hs)
            return "no home star\n";
        float* hp = &F<float>(hs, 0x3C);
        std::vector<std::pair<float, uint32_t>> c;
        uint8_t* b = F<uint8_t*>(sm, 0xC8);
        uint8_t* e = F<uint8_t*>(sm, 0xCC);
        for (uint8_t* sec = b; sec && sec + 20 <= e; sec += 20) {
            void** arr = *(void***)sec;
            void** end = *(void***)(sec + 4);
            for (void** it = arr; arr && it < end && it - arr < 4096; it++) {
                void* st = *it;
                if (!readable(st, 0xB0) || F<uint32_t>(st, 0x54) != 0xFFFFFFFFu || (F<uint32_t>(st, 0x5C) & 3))
                    continue;
                float* p = &F<float>(st, 0x3C);
                float d = std::sqrt((p[0] - hp[0]) * (p[0] - hp[0]) + (p[1] - hp[1]) * (p[1] - hp[1]) +
                                    (p[2] - hp[2]) * (p[2] - hp[2]));
                c.push_back({d, F<uint32_t>(st, 0x70)});
            }
        }
        std::sort(c.begin(), c.end());
        std::string o;
        for (size_t i = 0; i < c.size() && i < 8; i++) {
            char t[64];
            snprintf(t, sizeof t, "free %u %.2f\n", c[i].second, c[i].first);
            o += t;
        }
        return o.empty() ? "none\n" : o;
    }
    if (a[0] == "colonycities" && a.size() > 1) // the cities of my civilization on a planet (BUG-1151)
        return describe_cities((uint32_t)strtoul(a[1].c_str(), nullptr, 16));
    if (a[0] == "citytest" && a.size() > 1) { // tests (BUG-1151): my colony's cities as a player's would be after a while
        uint32_t id = (uint32_t)strtoul(a[1].c_str(), nullptr, 16);
        std::vector<wire::space_map::City> v;
        std::vector<CityExtra> extras_unused;
        if (!my_civ(planet_record(id)))
            return "no civilization of mine there\n";
        get_cities_v2(cities_read(id), v, extras_unused);
        if (v.empty()) { // FillPlanet made none (the planet's city count follows its ecosystem level): a plain one
            wire::space_map::City c;
            c.size = 4;
            c.income = 150;
            c.wall = 0x280852F1;
            v.push_back(c);
        }
        // buildings: the home planet's first city's real entries (their class ids), 3 of them
        std::vector<std::vector<uint8_t>> real;
        void* hr = planet_record((uint32_t)strtoul(a.size() > 2 ? a[2].c_str() : "00460035", nullptr, 16));
        if (void* hc = hr ? my_civ(hr) : nullptr)
            for (void* c : ptr_vec((uint8_t*)hc + 0x3C, 64)) {
                uint8_t* bb = readable(c, 0xC4) ? F<uint8_t*>(c, 0x7C) : nullptr;
                uint8_t* be = bb ? F<uint8_t*>(c, 0x80) : nullptr;
                for (uint8_t* e = bb; e && e + 0x38 <= be && real.size() < 3 && readable(e, 0x38); e += 0x38)
                    real.emplace_back(e, e + 0x38);
            }
        v[0].spice = 77;
        v[0].name = "Bobton";
        v[0].buildings = real;
        v[0].size = std::max<int>(v[0].size, (int)real.size());
        wire::space_map::City second = v[0];
        second.pos[0] += 30;
        second.name = "Bobville";
        second.spice = 33;
        second.turrets = 0x03;
        v.resize(1);
        v.push_back(second);
        std::string why = cities_apply(id, wire::space_map::put_cities(v));
        return (why.empty() ? std::string("citytest ok\n") : "citytest: " + why + "\n") + describe_cities(id);
    }
    if (a[0] == "npccolony") { // tests (BUG-1486): an NPC empire's colony near me (no change): npccolony <PlanetID> <star> <pol>
        void* ns = near_stars();
        uint32_t me = my_pol();
        std::vector<void*> cand = ns ? ptr_vec((uint8_t*)ns + 0x7C, 256) : std::vector<void*>{};
        void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
        void* player = nm && readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
        if (player && readable(player, 0x11E0)) // the empires met (as npcstar)
            for (auto p = F<uint32_t*>(player, 0x11D8); p && p < F<uint32_t*>(player, 0x11DC) && readable(p, 8); p += 2)
                if (p[0] != me && (p[1] & 2))
                    if (void* e = empire_of(p[0]))
                        for (void* st : ptr_vec((uint8_t*)e + 0x88, 256))
                            cand.push_back(st);
        for (void* st : cand) {
            if (!readable(st, 0x74))
                continue;
            uint32_t pol = F<uint32_t>(st, 0x54);
            if (pol == me || pol == 0xFFFFFFFFu || !empire_of(pol) || mirror_pol(pol))
                continue;
            for (void* r : planets_of(st))
                if (readable(r, 0x1A4) && F<uint32_t>(r, 0x194) == 5)
                    return "npccolony " + hex(F<uint32_t>(r, 0x184)) + " " + std::to_string(F<uint32_t>(st, 0x70)) + " " +
                           hex(pol) + "\n";
        }
        return "no NPC colony near\n";
    }
    if (a[0] == "npcstar") { // tests (BUG-1151): an NPC empire's star near me becomes mine, as a purchase or a conquest
        void* ns = near_stars();
        uint32_t me = my_pol();
        bool force = a.size() > 1 && a.back() == "force"; // force: also a home star or the empire's last one
        uint32_t want = a.size() > 1 && a[1] != "force" ? (uint32_t)strtoul(a[1].c_str(), nullptr, 0) : 0;
        void* pick = nullptr;
        std::string why = "no NPC star near";
        std::vector<void*> cand = ns ? ptr_vec((uint8_t*)ns + 0x7C, 256) : std::vector<void*>{};
        // ... and the stars of the empires the player has met (cPlayer +0x11D8: sorted {pol, flags}, bit 1 contacted)
        void* nm = a_NounMgr ? cdecl_call<void*>(a_NounMgr) : nullptr;
        void* player = nm && readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
        if (player && readable(player, 0x11E0))
            for (auto p = F<uint32_t*>(player, 0x11D8); p && p < F<uint32_t*>(player, 0x11DC) && readable(p, 8); p += 2)
                if (p[0] != me && (p[1] & 2))
                    if (void* e = empire_of(p[0]))
                        for (void* st : ptr_vec((uint8_t*)e + 0x88, 256))
                            cand.push_back(st);
        for (void* st : cand) {
            if (!readable(st, 0x74) || (want && F<uint32_t>(st, 0x70) != want))
                continue;
            uint32_t pol = F<uint32_t>(st, 0x54);
            void* e = pol != me && pol != 0xFFFFFFFFu ? empire_of(pol) : nullptr;
            bool mirror = false;
            for (auto& [n, m] : g_m)
                mirror |= m.pol == pol;
            if (!e || mirror || (!force && (F<uint32_t>(e, 0xB0) == F<uint32_t>(st, 0x70) || ptr_vec((uint8_t*)e + 0x88).size() <= 1)))
                continue;
            pick = st;
            break;
        }
        if (!pick)
            return why + "\n";
        uint32_t owner = F<uint32_t>(pick, 0x54), sid = F<uint32_t>(pick, 0x70);
        if (!a_TransferStar)
            return "no TransferStarOwnership\n";
        cdecl_call<void>(a_TransferStar, pick, me);
        std::string o = "npcstar " + std::to_string(sid) + " owner " + hex(owner) + " -> " + hex(F<uint32_t>(pick, 0x54)) +
                        " colonies";
        int n = 0;
        for (void* r : planets_of(pick))
            if (readable(r, 0x1A4) && F<uint32_t>(r, 0x194) == 5)
                o += " " + hex(F<uint32_t>(r, 0x184)), n++;
        if (!n) // none there: a colony of mine on its first free planet
            for (void* r : planets_of(pick))
                if (!n && readable(r, 0x1A4) && F<uint32_t>(r, 0x194) < 4 && colonize(F<uint32_t>(r, 0x184), false).empty())
                    o += " " + hex(F<uint32_t>(r, 0x184)) + "(new)", n++;
        return o + "\n" + describe_star(sid);
    }
    if (a[0] == "colonize") { // tests: colonize [PlanetID]: a colony of mine (record level), default: a planet here
        void* me = player_empire();
        void* rec = nullptr;
        if (a.size() > 1)
            rec = planet_record((uint32_t)strtoul(a[1].c_str(), nullptr, 16));
        else {
            // a planet of the star I am at: the active one, else the first without a civilization
            void* ap = active_planet_record();
            uint32_t here = ap ? F<uint32_t>(ap, 0x184) & 0xFFFFFFu : 0;
            if (ap && F<uint32_t>(ap, 0x194) < 4)
                rec = ap;
            else if (void* st = spacecoop::star_record(here))
                for (void* r : planets_of(st))
                    if (!rec && readable(r, 0x1A4) && F<uint32_t>(r, 0x194) < 4)
                        rec = r;
        }
        if (!rec || !me)
            return "no planet to colonize\n";
        uint32_t id = F<uint32_t>(rec, 0x184);
        std::string why = colonize(id, false);
        if (!why.empty())
            return why + "\n";
        return "colonized " + hex(id) + "\n" + describe_star(id & 0xFFFFFFu);
    }
    return "usage: coop.space allies [list | star <StarID> | planet <PlanetID> | empire <pol> | raids | raid <PlanetID> [n] |"
           " apply | remove | drop | near | fake <name> <PlanetID>... | free | colonize [PlanetID]]\n";
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    auto S = [](const char* n) { return H->sym(n); };
    a_StarMgr = S("Simulator::cStarManager::Get");
    a_NextPol = S("Simulator::cStarManager::NextPoliticalID");
    a_GetEmpire = S("Sim_StarManager_GetEmpire");
    a_CreateEmpire = S("SporeCoop::cStarManager_CreateEmpire");
    a_EmpireInit = S("SporeCoop::cEmpire_Init");
    a_AddStar = S("Simulator::cEmpire::AddStarOwnership");
    a_SetHomeStar = S("SporeCoop::cEmpire_SetHomeStar");
    a_AddPlanet = S("SporeCoop::cEmpire_AddPlanet");
    a_SetSpecies = S("Simulator::cEmpire::SetSpeciesProfile");
    a_GetSpecies = S("Simulator::cEmpire::GetSpeciesProfile");
    a_PlanetTech = S("SporeCoop::cPlanetRecord_SetTechLevel");
    a_FillPlanet = S("SporeCoop::cPlanetRecord_FillPlanetDataForTechLevel");
    a_MapErase = S("SporeCoop::MapUintPtr_Erase");
    a_MapAt = S("SporeCoop::MapUintPtr_At");
    a_HomeStarMap = S("SporeCoop::cStarManager_SetHomeStar");
    a_RelMgr = S("Simulator::cRelationshipManager::Get");
    a_RelMap = S("RelationshipManager_GetRelationshipMap");
    a_RelData = S("RelationshipManager_GetRelationshipData");
    a_RelReset = S("Simulator::cRelationshipManager::ResetRelationship");
    a_EvIndex = S("SporeCoop::RelEventMap_Index");
    a_AllyAdd = S("SporeCoop::cEmpire_AddAlly");
    a_AllyRemove = S("SporeCoop::cEmpire_RemoveAlly");
    a_EnemyAdd = S("SporeCoop::cEmpire_AddEnemy");
    a_EnemyRemove = S("SporeCoop::cEmpire_RemoveEnemy");
    a_StrAssign = S("wstring_copy");
    a_Expand = S("SporeCoop::cEmpireGrowth_Expand");
    a_PlayerEmpire = S("Simulator::GetPlayerEmpire");
    a_Color = S("Simulator::GetCachedColorFromId");
    a_NounMgr = S("Simulator::cGameNounManager::Get");
    a_GetData = S("Simulator::cGameNounManager::GetData");
    a_MissionCb[0] = S("SporeCoop::MissionNouns_Cb1");
    a_MissionCb[1] = S("SporeCoop::MissionNouns_Cb2");
    a_MissionCb[2] = S("SporeCoop::MissionNouns_Cb3");
    a_MissionCb[3] = S("SporeCoop::MissionNouns_Cb4");
    a_SetState = S("Simulator::cMission::SetState");
    a_StartRaid = S("SporeCoop::StartRaidCheat");
    a_Context = S("SporeCoop::Space_GetCurrentContext");
    a_ActivePlanet = S("SporeCoop::Space_GetActivePlanet");
    a_RequirePlanets = S("Simulator::cStarManager::RequirePlanetsForStar");
    a_AllCities = S("Simulator::cGameNounManager::GetAllCities");
    a_GetPlanets = S("Simulator::cStarRecord::GetPlanetRecords");
    a_AddCivData = S("SporeCoop::cPlanetRecord_AddCivData");
    a_GetPlayer = S("SporeCoop::cGameNounManager_GetPlayer");
    a_AllUFOs = S("Simulator::GetAllUFOs");
    a_TakeDamage = S("Simulator::cGameDataUFO::TakeDamage");
    a_PlayerUFO = S("Simulator::cSimulatorPlayerUFO::Get");
    a_SpacePlayerData = S("Simulator::SpacePlayerData::ptr");
    a_FlagsAt = S("SporeCoop::VectorMapUint_At");
    a_SpaceGame = S("Simulator::cSimulatorSpaceGame::Get");
    a_NearRebuild = S("SporeCoop::SpaceNearStars_Rebuild");
    a_NearVt = S("SporeCoop::SpaceNearStars_vftable");
    a_TransferStar = S("SporeCoop::TransferStarOwnership"); // BUG-1151 (optional)
    a_GameAlloc = S("SporeCoop::GameAlloc");                  // BUG-1151 (optional: the colony's own cities)
    a_GameFree = S("GeneralAllocator::delete_");
    a_CityName = S("SporeCoop::cCityData_AllocName");
    a_CityCtor = S("SporeCoop::cCityData_ctor");
    a_AddCityData = S("SporeCoop::cCivData_AddCityData");
    a_BuildingReserve = S("SporeCoop::cCityData_BuildingReserve");
    a_OrnamentReserve = H->rebase(kEP1_CityData_OrnamentReserve);
    a_CivDataDtor = H->rebase(kEP1_CivData_Dtor);
    a_ScoreStar = H->rebase(kEP1_EmpireGrowthSim_ScoreStar);
    a_PickCreation = S("Simulator::cCultureSet::PickCreation");
    a_WriteCityData = S("SporeCoop::City_WriteCityData");
    a_PlaceColonyHit = S("Simulator::cPlaceColonyToolStrategy::OnHit");
    a_ClearColonyArea = S("SporeCoop::PlaceColony_ClearArea");
    a_ColonySeqPtr = S("SporeCoop::ColonySequencer_ptr");
    a_SimSingletonName = S("SporeCoop::SimSingleton_AllocName");
    a_ColonySeqCtor = S("SporeCoop::ColonySequencer_ctor");
    a_ColonySeqStart = S("SporeCoop::ColonySequencer_StartDrop");
    a_PlaceColonyCb = S("SporeCoop::PlaceColony_OnLanded");
    uintptr_t need[] = {a_StarMgr, a_NextPol, a_GetEmpire, a_CreateEmpire, a_EmpireInit, a_AddStar, a_SetHomeStar,
                        a_AddPlanet, a_SetSpecies, a_GetSpecies, a_PlanetTech, a_FillPlanet, a_MapErase, a_MapAt,
                        a_HomeStarMap, a_RelMgr, a_RelMap, a_RelData, a_RelReset, a_AllyAdd, a_AllyRemove,
                        a_EnemyAdd, a_EnemyRemove, a_StrAssign, a_Expand, a_PlayerEmpire, a_Color,
                        a_Context, a_ActivePlanet, a_GetPlanets, a_AddCivData, a_RequirePlanets, a_GetPlayer, a_FlagsAt, a_NounMgr};
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++)
        if (!need[i]) {
            H->log(M, SK_WARN, "space allies: symbol #%d missing", (int)i);
            return false;
        }
    // BUG-1675 (#2): SaveGame is hooked globally by savestrip::init; keep allies off if that hook is absent.
    if (!savestrip::save_game_hooked()) {
        H->log(M, SK_WARN, "space allies: no save hook");
        return false;
    }
    savestrip::add_save_game_hooks(save_game_before, save_game_after);
    savestrip::add_filter(strip_mirror_nouns);
    H->hook_create(M, (void*)a_Expand, (void*)&h_Expand, (void**)&o_Expand);
    if (a_ScoreStar)
        H->hook_create(M, (void*)a_ScoreStar, (void*)&h_ScoreStar, (void**)&o_ScoreStar);
    if (a_PlaceColonyHit)
        H->hook_create(M, (void*)a_PlaceColonyHit, (void*)&h_PlaceColonyHit, (void**)&o_PlaceColonyHit);
    g_ok = true;
    return true;
}

static bool reg = spaceext::add({.name = "allies",
                                 .kind_lo = 60,
                                 .kind_hi = 69,
                                 .init = init,
                                 .tick = tick,
                                 .tick_off = tick_off,
                                 .on_message = on_message,
                                 .on_session_end = on_session_end,
                                 .rows = rows,
                                 .status = status,
                                 .debug = debug});

} // namespace spaceallies
std::string spaceext::colonize_own(uint32_t planet, const std::set<uint32_t>* batch)
{
    return spaceallies::colonize(planet, true, batch);
}
std::vector<uint8_t> spaceext::colony_cities(uint32_t planet) { return spaceallies::cities_read(planet); }
std::string spaceext::colony_cities_apply(uint32_t planet, const std::vector<uint8_t>& blob)
{
    return spaceallies::cities_apply(planet, blob);
}
bool spaceext::colony_cities_on() { return spaceallies::g_cities_fix; }
