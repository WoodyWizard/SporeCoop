// Space feature "eco" (MSG_SPACE kind 90): a planet's ecosystem, the plant and animal species placed on it, is the
// same in every game (BUG-1148, docs/re/space.md#space-ecosystem).
//
// The game keeps a planet's species in its record: cPlanetRecord +0xBC (plants) and +0xD0 (animals), vectors of
// species keys. The food web of the planet is read from them (row n = the n-th plant of each size class, the
// (2n-1)-th / 2n-th herbivore, the n-th carnivore), and so is the "stabilized" level: the highest T level up to the
// planet's T score with 3 animals per level (SporeCoop::PlanetRecord_EcoLevel 0xBBCFB0, which also decides how many
// colony cities the planet holds). A cargo drop that lands adds its species through PlanetEco_AddPlant 0xC81C50 /
// PlanetEco_AddAnimal 0xC82590 (thiscall on the planet's terrain data, the player flag set). Each game kept its own
// lists: a guest's planet with a full food web was empty and not stabilized on the host (no message carried them).
//
// Now, after the player's own placement (the two functions with the player flag), the planet's lists go to every
// player while they change (K_ECO, at most once a second, until 30 s after the last placement), with the drop
// position of each species. A player on that planet adds the missing species through the same game functions (the
// grid cell, the plants, and a herd of each new animal species, as the game makes them when a planet is entered); a
// player elsewhere sets its record's lists to them, so the planet is populated and stabilized when it arrives. A
// planet this game has not generated yet (or a message outside Space) waits and is applied when the planet exists
// (BUG-1155). The host keeps the latest lists of each planet and sends the ones of a star system to a player who
// enters it, and all of them to a player who joins. `coop.fix space.eco_sync off`: each game keeps its own (0.7.14).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "call_guard.h"
#include "creations.h"
#include "fixes.h"
#include "game.h"
#include "gamefixes.h"
#include "lifecycle.h"
#include "player_life.h"
#include "own_world.h"
#include "rivals.h"
#include "space_ext.h"
#include "space_logic.h"
#include "space_map.h"
#include "space_rivals.h"
#include "space_rivals_logic.h"
#include "sporekit_game.hpp"
#include "wire/space_eco.h"

using skg::cdecl_call;
using skg::thiscall;

namespace spacecoop {
bool events_and_eco_ui_enabled();
} // namespace spacecoop

namespace spaceeco {

enum Kind : uint8_t {
    K_ECO = 90,        // any: a planet's plant and animal species (wire/space_eco.h)
    K_ECO_MUTATE = 91, // BUG-1669: Species Eradicator (0x45C3D5E9 / 0x00BBCC80)
};

namespace we = wire::space_eco;

static const SkHost* H;
static SkMod* M;
static uintptr_t a_ActivePlanet, a_StarMgr, a_GetPlanetRec, a_AddPlant, a_AddAnimal, a_EcoLevel, a_Insert, a_SpawnHerd,
    a_HerdMgr, a_TScore, a_PlayerUFOGet, a_PlantMgr, a_PlantFind, a_PlantClass, a_DropAnimal, a_SetDiscovered,
    a_HomePlanet, a_Eradicate, a_EradicatePlant, a_PlanetObjErase;
// Verified EP1 VAs (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// - EradicatePlantSpecies = 0x00BBC6B0 (__stdcall void(const uint32_t* key, void* planet), ret 8 at 0x00BBC78E).
// - cPlanetRecord::mPlanetObjects::erase = 0x00B8E690 (thiscall void*(void* vec, void* elem), ret 4;
//   shifts 0x2C-byte entries and subtracts 0x2C from end; safe off-planet, unlike 0x01043C70).
constexpr uintptr_t kEP1_PlanetEco_EradicatePlant = 0x00BBC6B0u;
constexpr uintptr_t kEP1_PlanetObjects_Erase = 0x00B8E690u;
using Eradicate_t = void(__stdcall*)(const uint32_t*, void*);
static Eradicate_t o_Eradicate, o_EradicatePlant;
static bool g_applying_eradicate = false;
CALL_GUARD("space_eco.applying_eradicate", g_applying_eradicate);
[[maybe_unused]] static uint32_t g_erad_tx, g_erad_rx;

static bool g_fix = true;
COOP_FIX("space.eco_sync", "BUG-1148", g_fix,
         "space: the plants and animals placed on a planet (its ecosystem and stabilized level) are the same in every game");
// BUG-1224: where a partner placed a species is where this game shows it. A planet's flora is drawn from the terrain's
// grid (6 faces x 4 x 4 cells, one plant species per size class in each, docs/re/space.md#space-eco-spots): the record's
// lists alone gave this game the species but its own cells, so a tree the guest planted stood only in the guest's game.
// Now each species is put into the cell of the sender's spot through the game's own placement function (also on a later
// arrival: the cell exists only while the planet is loaded) and an animal's herd is made at its spot.
// `coop.fix space.eco_spots off`: the lists only (a herd of a new animal species on arrival), as BUG-1148 shipped.
static bool g_spots = true;
COOP_FIX("space.eco_spots", "BUG-1224", g_spots,
         "space: the plants and animals a partner placed on a planet stand where it placed them in every game");
// the herd of a partner's new animal species on a planet this game is on (the game's own planet-entry spawn); tests
static bool g_spawn = true;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

constexpr double kTick = 0.5, kSendGap = 1.0, kDirtyFor = 30.0;
constexpr size_t kKeptMax = 64, kPendingMax = 128, kSpotPlanetsMax = 256, kPosMax = 1024;
constexpr double kOwedAfter = 3.0; // s on the planet before an owed herd (the planet entry made its own)
constexpr double kAnimalFallbackAfter = 15.0; // s before an unresolvable remote animal falls back to local fauna

static bool g_applying;
CALL_GUARD("space_eco.applying", g_applying);

// ---- state ----
static uint32_t g_dirty_place;                  // PlanetID | 0x40000000 of the own placement
static double g_dirty_until, g_last_send, g_last_tick;
static std::vector<we::Species> g_sent_p, g_sent_a; // what went out last for g_dirty_place
static std::map<std::string, std::array<float, 3>> g_pos; // planet:species key -> where the own drop put it
static std::deque<std::string> g_pos_order;               // FIFO eviction order for g_pos (capped at kPosMax)
static std::map<uint32_t, we::Eco> g_kept;     // host: the latest lists of each planet (PlanetID)
static std::map<uint32_t, double> g_kept_t;
static std::set<uint32_t> g_synced_planets;    // BUG-1731: per-epoch planets already synced (prevents Guest overwrite)
static uint32_t g_guest_land_pid = 0;
static double g_guest_land_at = 0.0;
static uint32_t g_last_active_planet = 0;      // BUG-1736: clear g_done[pid] on planet leave to prevent terrain ptr ABA
static std::deque<std::pair<uint8_t, uint32_t>> g_resend_q; // BUG-1736: paced unicast (peer, planet) join/star queue
static std::map<uint32_t, std::vector<wire::Key3>> g_pending_erad_by_planet; // BUG-1731: off-planet eradications
constexpr size_t kSyncedPlanetsMax = 512, kResendQueueMax = 256, kPendingEradPlanetsMax = 64, kPendingEradKeysMax = 16;
static std::map<uint32_t, we::Eco> g_pending;  // lists for a planet not generated here yet / outside Space
static std::map<uint32_t, double> g_pending_since; // first-seen timestamp per pending planet (for animal fallback)
static std::set<uint32_t> g_pending_bulk; // BUG-2048: pending planets that came from an off-planet / initial bulk sync
static std::map<uint8_t, uint32_t> g_partner_star; // host: the star each partner was last seen in (0 = galaxy)
static std::map<uint32_t, std::vector<we::Species>> g_owed; // planet -> animal species set while away: herds owed
static double g_owed_since;
// BUG-1224: the spots of a partner's species per planet (the latest message's), and which of them this game's terrain
// of that planet has (a planet loaded again has a new terrain: its cells are put again)
struct Spot {
    we::Species s;
    bool animal = false;
};
static std::map<uint32_t, std::vector<Spot>> g_spot_list;
static std::map<uint32_t, double> g_spot_t; // last-touched timestamp for g_spot_list / g_done eviction
struct Done {
    void* terrain = nullptr;
    std::set<std::string> ids;
};
static std::map<uint32_t, Done> g_done;
static uint32_t g_spots_put, g_spot_herds;
static uint32_t g_epoch;
static uint32_t g_own, g_tx, g_rx, g_set, g_live_added, g_herds, g_pend, g_pend_applied, g_resent, g_bad;
// B9b: planet-entry eco sync (Host -> Guest) and local DB fallback for unknown/barren plants
static uint32_t g_host_synced_planet, g_guest_checked_planet, g_guest_animals_planet;
static std::map<uint8_t, uint32_t> g_partner_synced_planet;
PLAYER_STATE(
    "space_eco.partners",
    [](uint8_t id) {
        g_partner_star.erase(id);
        g_partner_synced_planet.erase(id);
        g_resend_q.erase(
            std::remove_if(g_resend_q.begin(), g_resend_q.end(), [id](const auto& kv) { return kv.first == id; }),
            g_resend_q.end());
    },
    [](uint8_t id) -> size_t {
        size_t n = g_partner_star.count(id) + g_partner_synced_planet.count(id);
        for (const auto& kv : g_resend_q)
            if (kv.first == id)
                n++;
        return n;
    });
static std::vector<wire::Key3> g_known_plants;
struct KnownAnimal {
    wire::Key3 key;
    bool carnivore = false;
};
static std::vector<KnownAnimal> g_known_animals;
static uint32_t g_entry_tx, g_plant_fallbacks, g_animal_fallbacks, g_animal_waits, g_discovered_calls;

// Base-game Spore_Content.package flora instances (type 0x438F6347 flr, group 0x40666200),
// always validated at runtime via PlantCargo_Template before use.
static constexpr uint32_t kBuiltinFlora[] = {
    0xD1B4BB56u, 0x8C9D0727u, 0xD78EBF78u, 0x8875AEC7u, 0xAB5B03F9u, 0x213B3D94u,
    0x995AE743u, 0x9E557DD8u, 0x202082C8u, 0x829AB8F3u, 0xF68A9A20u, 0x560AD6FDu,
    0x380AA723u, 0x122B9E41u, 0x77BE0B54u, 0xFD947988u, 0xFD05797Bu, 0xF8C6768Au,
};
static constexpr uint32_t kFloraType = 0x438F6347u, kFloraGroup = 0x40666200u;
static constexpr uint32_t kFloraClasses[3] = {0x3A8BE428u, 0x029C388Au, 0x6D60A1CCu};

static std::string kstr(const wire::Key3& k)
{
    char b[32];
    snprintf(b, sizeof b, "%08X:%08X:%08X", k.v[0], k.v[1], k.v[2]);
    return b;
}

static bool valid_key(const uint32_t* k) { return k && (k[0] || k[1] || k[2]); }

static std::string pos_key(uint32_t planet, const wire::Key3& k)
{
    char b[16];
    snprintf(b, sizeof b, "%08X:", planet & 0x3FFFFFFFu);
    return b + kstr(k);
}
static bool has_pos(const we::Species& s) { return std::fabs(s.pos[0]) + std::fabs(s.pos[1]) + std::fabs(s.pos[2]) > 1.f; }
// a species at a spot (1 m)
static std::string spot_id(const we::Species& s)
{
    char b[48];
    snprintf(b, sizeof b, "@%.0f,%.0f,%.0f", s.pos[0], s.pos[1], s.pos[2]);
    return kstr(s.key) + b;
}

// ---- the game's records ----
static void* active_planet()
{
    void* p = spaceext::in_space() && a_ActivePlanet ? cdecl_call<void*>(a_ActivePlanet) : nullptr;
    return p && skg::readable(p, 0x158) ? p : nullptr;
}
static void* record_of(void* planet)
{
    void* r = planet ? F<void*>(planet, 0x13C) : nullptr;
    return r && skg::readable(r, 0x1B0) ? r : nullptr;
}
static uint32_t my_place() { return spaceext::ctx().my_place ? spaceext::ctx().my_place() : 0; }

// the record of PlanetID `id` through the game, or null when the game would read past its data (BUG-1042's checks:
// the star of this galaxy, its planets generated here, the index under their count)
static void* record_checked(uint32_t id)
{
    void* sm = a_StarMgr ? cdecl_call<void*>(a_StarMgr) : nullptr;
    if (!sm || !a_GetPlanetRec || !spaceext::in_space())
        return nullptr;
    void* star = spacecoop::star_record(id & 0xFFFFFFu);
    uint32_t i = (id >> 24) & 0x3Fu;
    if (!star || !skg::readable(star, 0xB0) || i >= F<uint8_t>(star, 0xAC))
        return nullptr;
    void* r = thiscall<void*>(a_GetPlanetRec, sm, id & 0x3FFFFFFFu);
    return r && skg::readable(r, 0x1B0) && F<uint32_t>(r, 0x184) == (id & 0x3FFFFFFFu) ? r : nullptr;
}

// a record's key vector (+0xBC plants, +0xD0 animals): begin / end, null when it does not look like one
static bool vec_of(void* rec, uintptr_t off, uint32_t*& b, uint32_t*& e)
{
    b = F<uint32_t*>(rec, off);
    e = F<uint32_t*>(rec, off + 4);
    if (!b || !e)
        return b == e; // empty
    size_t n = (size_t)((uint8_t*)e - (uint8_t*)b);
    return e >= b && n % 12 == 0 && n / 12 <= 64 && skg::readable(b, n ? n : 1);
}
static std::vector<we::Species> list_of(void* rec, uintptr_t off)
{
    std::vector<we::Species> v;
    uint32_t *b, *e;
    if (!rec || !vec_of(rec, off, b, e))
        return v;
    uint32_t planet = F<uint32_t>(rec, 0x184);
    for (uint32_t* k = b; k && k < e && v.size() < we::kMaxSpecies; k += 3) {
        we::Species s;
        memcpy(s.key.v, k, 12);
        auto it = g_pos.find(pos_key(planet, s.key));
        if (it != g_pos.end())
            memcpy(s.pos, it->second.data(), 12);
        v.push_back(s);
    }
    return v;
}
static bool same_keys(const std::vector<we::Species>& a, const std::vector<we::Species>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i].key != b[i].key)
            return false;
    return true;
}
// BUG-1224: the same keys at the same spots
static bool same_spots(const std::vector<we::Species>& a, const std::vector<we::Species>& b)
{
    if (!same_keys(a, b))
        return false;
    for (size_t i = 0; i < a.size(); i++)
        if (memcmp(a[i].pos, b[i].pos, sizeof a[i].pos))
            return false;
    return true;
}
static bool has(const std::vector<we::Species>& v, const wire::Key3& k)
{
    return std::any_of(v.begin(), v.end(), [&](const we::Species& s) { return s.key == k; });
}

// B9b: check whether a plant species key resolves to a valid template in this game's local DB.
// Require verified PlantCargo symbols before accepting fallback plant keys.
static bool plant_known(const wire::Key3& k, uint32_t* out_class = nullptr)
{
    if (!valid_key(k.v) || !a_PlantMgr || !a_PlantFind)
        return false;
    void* mgr = cdecl_call<void*>(a_PlantMgr);
    if (!mgr)
        return false;
    uint32_t kk[3] = {k.v[0], k.v[1], k.v[2]};
    gamefixes::PlantProbeGuard pg; // BUG-1820: explicit existence check must observe true nullptr
    void* tpl = thiscall<void*>(a_PlantFind, mgr, kk);
    if (!tpl)
        return false;
    if (out_class)
        *out_class = a_PlantClass ? thiscall<uint32_t>(a_PlantClass, tpl) : 0u;
    return true;
}

static void remember_known_plants(void* rec)
{
    if (!rec)
        return;
    for (const auto& s : list_of(rec, 0xBC)) {
        if (g_known_plants.size() >= 32)
            break;
        if (!plant_known(s.key))
            continue;
        bool dup = std::any_of(g_known_plants.begin(), g_known_plants.end(),
                               [&](const wire::Key3& x) { return x == s.key; });
        if (!dup)
            g_known_plants.push_back(s.key);
    }
}

static wire::Key3 pick_fallback_plant(uint32_t want_class, const std::vector<we::Species>& avoid)
{
    if (!a_PlantMgr || !a_PlantFind)
        return {};
    auto try_key = [&](const wire::Key3& k, bool strict_class) -> bool {
        if (has(avoid, k))
            return false;
        uint32_t cls = 0;
        if (!plant_known(k, &cls))
            return false;
        return !strict_class || !want_class || cls == want_class;
    };
    for (int strict = 1; strict >= 0; strict--) {
        for (const auto& k : g_known_plants)
            if (try_key(k, strict != 0))
                return k;
        for (uint32_t inst : kBuiltinFlora) {
            wire::Key3 k;
            k.v[0] = inst;
            k.v[1] = kFloraType;
            k.v[2] = kFloraGroup;
            if (try_key(k, strict != 0))
                return k;
        }
    }
    return {};
}

// Replace any plant key that does not exist in this game's local DB with a verified known plant
// so a planet never renders with zero trees/flora due to missing host custom/DLC plant resources.
static bool sanitize_plants(std::vector<we::Species>& plants, uint32_t planet)
{
    if (!a_PlantMgr || !a_PlantFind)
        return false;
    bool changed = false;
    for (size_t i = 0; i < plants.size(); i++) {
        if (plant_known(plants[i].key))
            continue;
        uint32_t want_cls = kFloraClasses[i % 3];
        wire::Key3 sub = pick_fallback_plant(want_cls, plants);
        if (!valid_key(sub.v))
            continue;
        if (H && M)
            H->log(M, SK_INFO, "space_eco: planet %08X unknown plant %08X -> fallback %08X",
                   planet, plants[i].key.v[0], sub.v[0]);
        plants[i].key = sub;
        changed = true;
        g_plant_fallbacks++;
    }
    return changed;
}

static void remember_known_animals(void* rec)
{
    if (!rec)
        return;
    for (const auto& s : list_of(rec, 0xD0)) {
        if (g_known_animals.size() >= 64)
            break;
        if (!valid_key(s.key.v))
            continue;
        void* prof = game::species_by_key({s.key.v[0], s.key.v[1], s.key.v[2]});
        if (!prof || !skg::readable(prof, 0x60C))
            continue;
        bool dup = std::any_of(g_known_animals.begin(), g_known_animals.end(),
                               [&](const KnownAnimal& x) { return x.key == s.key; });
        if (!dup)
            g_known_animals.push_back({s.key, F<int>(prof, 0x608) != 0});
    }
}

static wire::Key3 pick_fallback_animal(bool want_carnivore, const std::vector<we::Species>& avoid)
{
    if (g_known_animals.empty() && a_HomePlanet)
        remember_known_animals(cdecl_call<void*>(a_HomePlanet));
    for (int strict = 1; strict >= 0; strict--) {
        for (const auto& ka : g_known_animals) {
            if (strict && ka.carnivore != want_carnivore)
                continue;
            if (has(avoid, ka.key))
                continue;
            if (game::species_by_key({ka.key.v[0], ka.key.v[1], ka.key.v[2]}))
                return ka.key;
        }
    }
    return {};
}

static void mark_species_discovered(void* planet, const uint32_t key[3])
{
    if (!a_SetDiscovered || !planet || !valid_key(key))
        return;
    uint32_t k[3] = {key[0], key[1], key[2]};
    thiscall<void>(a_SetDiscovered, planet, k, (uint32_t)1, (uint32_t)0);
    g_discovered_calls++;
}

// the record's list becomes `want` (keys, in order): emptied (keys need no destructor) and filled as the game's own
// push_back 0xC73460 does: in place while there is room, else the vector's insert at the end (it grows through the
// game's allocator). KeyVector_InsertValue moves the last element up first, so it is only for a full vector.
static bool set_list(void* rec, uintptr_t off, const std::vector<we::Species>& want)
{
    uint32_t *b, *e;
    if (!a_Insert || !vec_of(rec, off, b, e) || IsBadWritePtr((uint8_t*)rec + off, 12))
        return false;
    uint8_t* v = (uint8_t*)rec + off;
    F<uint32_t*>(v, 4) = b; // end = begin
    for (auto& s : want) {
        uint32_t k[3];
        memcpy(k, s.key.v, 12);
        uint32_t* end = F<uint32_t*>(v, 4);
        uint32_t* cap = F<uint32_t*>(v, 8);
        if (end && end < cap) {
            memcpy(end, k, 12);
            F<uint32_t*>(v, 4) = end + 3;
        } else
            thiscall<void>(a_Insert, v, end, k);
    }
    return true;
}

// a position for the game's grid (it divides by the larger coordinate): the sender's, else the own ship's
static void place_pos(const we::Species& s, float out[3])
{
    if (std::fabs(s.pos[0]) + std::fabs(s.pos[1]) + std::fabs(s.pos[2]) > 1.f) {
        memcpy(out, s.pos, 12);
        return;
    }
    out[0] = 0, out[1] = 0, out[2] = 100.f;
    void* mgr = a_PlayerUFOGet ? cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    void* u = mgr && skg::readable(mgr, 0x44) ? F<void*>(mgr, 0x40) : nullptr;
    if (u && skg::readable(u, 0x44)) {
        float* p = &F<float>(u, 0x38);
        if (std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) &&
            std::fabs(p[0]) + std::fabs(p[1]) + std::fabs(p[2]) > 1.f)
            memcpy(out, p, 12);
    }
}

// ---- hooks: the own placement ----
using Add_t = int(SK_THISCALL*)(void*, const uint32_t*, const float*, int);
static Add_t o_AddPlant, o_AddAnimal;
static void evict_spot_tables(uint32_t keep_planet)
{
    while (g_spot_list.size() > kSpotPlanetsMax) {
        uint32_t victim = 0;
        if (!g_spot_t.empty()) {
            auto old = std::min_element(g_spot_t.begin(), g_spot_t.end(),
                                        [](const auto& a, const auto& b) { return a.second < b.second; });
            victim = old->first;
            g_spot_t.erase(old);
        } else {
            victim = g_spot_list.begin()->first;
        }
        if (victim == keep_planet && g_spot_list.size() > 1) {
            for (const auto& [pid, _] : g_spot_list) {
                if (pid != keep_planet) {
                    victim = pid;
                    break;
                }
            }
            g_spot_t.erase(victim);
        }
        g_spot_list.erase(victim);
        g_done.erase(victim);
    }
    while (g_done.size() > kSpotPlanetsMax) {
        auto it = g_done.begin();
        if (it->first == keep_planet && g_done.size() > 1)
            ++it;
        uint32_t victim = it->first;
        g_done.erase(it);
        g_spot_t.erase(victim);
    }
}

static bool g_genesis_active = false;
CALL_GUARD("space_eco.genesis", g_genesis_active);

static void note_own(void* terrain, const uint32_t* key, const float* pos, int player)
{
    if (g_applying || (!(player & 0xFF) && !g_genesis_active) || !g_fix || !spaceext::in_space() ||
        !spaceext::connected() || own_world::space_other() || !valid_key(key))
        return;
    void* p = active_planet();
    if (!p || F<void*>(p, 0x154) != terrain)
        return;
    uint32_t place = my_place();
    if (!(place & 0x40000000u))
        return;
    wire::Key3 k;
    memcpy(k.v, key, 12);
    if (pos && std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2])) {
        std::string pk = pos_key(place, k);
        if (!g_pos.count(pk)) {
            while (g_pos.size() >= kPosMax && !g_pos_order.empty()) {
                g_pos.erase(g_pos_order.front());
                g_pos_order.pop_front();
            }
            while (g_pos.size() >= kPosMax && !g_pos.empty())
                g_pos.erase(g_pos.begin());
            g_pos_order.push_back(pk);
        }
        g_pos[pk] = {pos[0], pos[1], pos[2]};
        we::Species s;
        s.key = k;
        memcpy(s.pos, pos, sizeof s.pos);
        uint32_t pid = place & 0x3FFFFFFFu;
        auto& d = g_done[pid]; // the own spot is in this terrain already
        if (d.terrain != terrain)
            d = Done{terrain, {}};
        d.ids.insert(spot_id(s));
        g_spot_t[pid] = H ? H->time_seconds() : 0.0;
        evict_spot_tables(pid);
    }
    if (g_dirty_place != place)
        g_sent_p.clear(), g_sent_a.clear();
    g_dirty_place = place;
    g_dirty_until = H->time_seconds() + kDirtyFor;
    g_own++;
}
static int SK_THISCALL h_AddPlant(void* t, const uint32_t* key, const float* pos, int player)
{
    int r = o_AddPlant(t, key, pos, player);
    note_own(t, key, pos, player);
    return r;
}
static int SK_THISCALL h_AddAnimal(void* t, const uint32_t* key, const float* pos, int player)
{
    int r = o_AddAnimal(t, key, pos, player);
    if (!g_applying && (player & 0xFF) && g_fix && spaceext::in_space() && spaceext::connected() &&
        !own_world::space_other() && valid_key(key))
        creations::share_world_species(key);
    note_own(t, key, pos, player);
    return r;
}

// ---- send ----
static void keep(const we::Eco& m)
{
    if (!spaceext::is_host())
        return;
    g_kept[m.planet] = m;
    g_kept_t[m.planet] = H ? H->time_seconds() : 0.0;
    spacelogic::eco_lru_evict(g_kept, g_kept_t, kKeptMax);
}
static void note_synced_planet(uint32_t pid)
{
    if (!pid)
        return;
    if (g_synced_planets.size() >= kSyncedPlanetsMax && !g_synced_planets.count(pid))
        g_synced_planets.erase(g_synced_planets.begin());
    g_synced_planets.insert(pid);
}
static void send_eco(const we::Eco& m)
{
    net::Writer w;
    m.write(w);
    spaceext::send(K_ECO, w);
    g_tx++;
    note_synced_planet(m.planet);
}
static void send_eco_to(uint8_t peer, const we::Eco& m)
{
    net::Writer w;
    m.write(w);
    spaceext::send_to(peer, K_ECO, w);
    g_tx++;
}

static void send_tick(double now)
{
    if (own_world::space_other() || !g_dirty_place || now > g_dirty_until || now - g_last_send < kSendGap)
        return;
    void* rec = record_checked(g_dirty_place & 0x3FFFFFFFu); // also right after the ship left the planet
    if (!rec)
        return;
    we::Eco m;
    m.planet = g_dirty_place & 0x3FFFFFFFu;
    m.plants = list_of(rec, 0xBC);
    m.animals = list_of(rec, 0xD0);
    if (g_spots ? same_spots(m.plants, g_sent_p) && same_spots(m.animals, g_sent_a)
                : same_keys(m.plants, g_sent_p) && same_keys(m.animals, g_sent_a))
        return; // (BUG-1224: a known species placed at another spot goes out too)
    send_eco(m);
    keep(m);
    g_sent_p = m.plants;
    g_sent_a = m.animals;
    g_last_send = now;
    g_dirty_until = now + kDirtyFor;
}

// the game's creatures of an animal species on the planet this game is on (the cCreatureAnimal noun list; puppets
// and dead ones not counted): what the player sees of that species
static int creatures_of(const wire::Key3& k)
{
    struct U {
        uint32_t inst;
        int n;
    } u{k.v[0], 0};
    game::for_each_object(
        [](void* o, uint32_t noun, void* up) {
            auto* u = (U*)up;
            if (noun == 0x18EB45Eu && !game::is_destroyed(o) && !game::is_dead(o) && !game::is_puppet(o) &&
                game::species_instance(o) == u->inst)
                u->n++;
            return true;
        },
        &u);
    return u.n;
}

// one creature of an animal species at a spot on the ground, as a cargo drop makes it at its beam point
// (SporeCoop::PlanetEco_DropAnimal 0xAD0450: a herd of one, cCreatureAnimal::Create); null when it could not
static void* drop_animal(const wire::Key3& key, const float* at)
{
    void* mgr = a_HerdMgr ? cdecl_call<void*>(a_HerdMgr) : nullptr;
    void* prof = game::species_by_key({key.v[0], key.v[1], key.v[2]});
    if (!mgr || !a_DropAnimal || !prof || !skg::readable(prof, 0x60C))
        return nullptr;
    float pos[3] = {at[0], at[1], at[2]};
    net::Vec3 p{pos[0], pos[1], pos[2]};
    float r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), g = game::ground_radius(p);
    if (r > 1.f && g > 1.f && std::isfinite(g)) // (the sender's point may be its ship's: on the ground under it)
        for (float& v : pos)
            v *= (g + 0.5f) / r;
    return thiscall<void*>(a_DropAnimal, mgr, prof, pos); // (no placement function inside: no g_applying hold)
}

// a creature of a partner's animal species where it placed it; counted. BUG-1224: the drop's own creature (a normal
// adult); off: the planet entry's herd spawn PlanetEco_SpawnHerd, which made one epic-size creature (hp 3500, scale
// ~15: the spawn of the planet's epic objects), as BUG-1148 shipped
static void spawn_herd(const we::Species& sp)
{
    if (!g_spawn || !a_HerdMgr)
        return;
    float pos[3];
    place_pos(sp, pos);
    if (g_spots && a_DropAnimal) {
        if (drop_animal(sp.key, pos))
            g_herds++;
        return;
    }
    if (!a_SpawnHerd)
        return;
    void* mgr = cdecl_call<void*>(a_HerdMgr);
    if (!mgr)
        return;
    uint32_t k[3];
    memcpy(k, sp.key.v, 12);
    callguard::Hold applying(g_applying);
    thiscall<void>(a_SpawnHerd, mgr, k, pos);
    g_herds++;
}

// ---- the spots (BUG-1224) ----
// the terrain grid cell of a point, as PlanetEco_AddPlant 0xC81C50 finds it: the cube face of the largest coordinate,
// then 4 x 4 cells of 0x54 bytes from terrain +0x50 (+0 a count, +4 + class * 0x10 the plant species of a size class:
// key, amount). Null for 0,0,0 (the game would divide by zero).
static uint8_t* grid_cell(void* terrain, const float* q, int* index)
{
    float x = q[0], y = q[1], z = q[2], ax = std::fabs(x), ay = std::fabs(y), az = std::fabs(z);
    if (!(ax + ay + az > 1.f) || !std::isfinite(ax + ay + az))
        return nullptr;
    int i, j, face;
    if (az < ax || az < ay) {
        if (ay < ax)
            i = (int)((y / x + 1.f) * 2.f), j = (int)((z / ax + 1.f) * 2.f), face = x < 0 ? 3 : 2;
        else
            i = (int)((z / y + 1.f) * 2.f), j = (int)((x / ay + 1.f) * 2.f), face = y < 0 ? 5 : 4;
    } else
        i = (int)((x / z + 1.f) * 2.f), j = (int)((y / az + 1.f) * 2.f), face = z < 0 ? 1 : 0;
    i = std::clamp(i, 0, 3), j = std::clamp(j, 0, 3);
    int n = i + (j + face * 4) * 4;
    if (index)
        *index = n;
    return (uint8_t*)terrain + 0x50 + n * 0x54;
}
// the latest spots of a partner's species on a planet: one per species (the sender's last drop of it)
static void note_spots(const we::Eco& m)
{
    auto& v = g_spot_list[m.planet];
    g_spot_t[m.planet] = H ? H->time_seconds() : 0.0;
    for (int animal = 0; animal < 2; animal++)
        for (auto& s : animal ? m.animals : m.plants) {
            if (!has_pos(s))
                continue;
            auto it = std::find_if(v.begin(), v.end(), [&](const Spot& x) { return x.animal == (animal != 0) && x.s.key == s.key; });
            if (it != v.end())
                it->s = s;
            else if (v.size() < 2 * we::kMaxSpecies)
                v.push_back({s, animal != 0});
        }
    evict_spot_tables(m.planet);
}

// this game is on that planet: each spot's species put into the terrain cell of the spot through the game's own
// placement function (player 0: no food web event here) and an animal's herd made there when this game has none of it.
// A species no longer in the planet's lists (it died out here) is left out. Once per spot and terrain.
// Returns false if any animal spot is still waiting on species transfer/resolution.
static bool put_spots(uint32_t planet, void* p, void* rec, bool live, bool notify_player = false)
{
    auto it = g_spot_list.find(planet);
    void* terrain = p ? F<void*>(p, 0x154) : nullptr;
    if (it == g_spot_list.end() || !terrain || !skg::readable(terrain, 0x2034) || !a_AddPlant || !a_AddAnimal)
        return true;
    auto& d = g_done[planet];
    g_spot_t[planet] = H ? H->time_seconds() : 0.0;
    evict_spot_tables(planet);
    if (d.terrain != terrain)
        d = Done{terrain, {}};
    auto have_p = list_of(rec, 0xBC), have_a = list_of(rec, 0xD0);
    callguard::Hold applying(g_applying);
    bool all_ok = true;
    for (auto& sp : it->second) {
        std::string id = spot_id(sp.s);
        if (d.ids.count(id))
            continue;
        bool listed = has(sp.animal ? have_a : have_p, sp.s.key);
        if (!listed && !live)
            continue; // died out here since
        uint32_t k[3];
        memcpy(k, sp.s.key.v, 12);
        if (sp.animal && !game::species_by_key({k[0], k[1], k[2]})) {
            creations::want_peer_species(k);
            creations::want_species({k[0], k[1], k[2]});
            g_animal_waits++;
            all_ok = false;
            continue; // do not insert into d.ids so g_pending retries every 0.5 s
        }
        float pos[3];
        memcpy(pos, sp.s.pos, sizeof pos);
        int player_flag = (live && notify_player) ? 1 : 0; // BUG-2048: fire native food-web stabilization banner/chime
        thiscall<int>(sp.animal ? a_AddAnimal : a_AddPlant, terrain, k, pos, player_flag);
        if (sp.animal)
            mark_species_discovered(p, k);
        d.ids.insert(id);
        g_spots_put++;
        if (sp.animal && creatures_of(sp.s.key) == 0) {
            spawn_herd(sp.s);
            g_spot_herds++;
        }
    }
    return all_ok;
}

// ---- apply ----
// true: applied (or nothing to do); false: not possible now (pending)
static bool try_apply(const we::Eco& m_in, double now, double pending_since, bool bulk_sync = false)
{
    if (!spaceext::in_space() || own_world::space_other())
        return false;
    we::Eco m = m_in;
    sanitize_plants(m.plants, m.planet);
    bool wait_animals = false;
    bool animal_timeout = pending_since > 0.0 && (now - pending_since) >= kAnimalFallbackAfter;
    for (size_t i = 0; i < m.animals.size(); i++) {
        const auto& ak = m.animals[i].key;
        if (!valid_key(ak.v) || game::species_by_key({ak.v[0], ak.v[1], ak.v[2]}))
            continue;
        creations::want_peer_species(ak.v);
        creations::want_species({ak.v[0], ak.v[1], ak.v[2]});
        if (animal_timeout) {
            wire::Key3 sub = pick_fallback_animal((i % 3) == 2, m.animals);
            if (valid_key(sub.v)) {
                if (H && M)
                    H->log(M, SK_INFO, "space_eco: planet %08X unknown animal %08X -> fallback %08X after %.0f s",
                           m.planet, ak.v[0], sub.v[0], now - pending_since);
                m.animals[i].key = sub;
                g_animal_fallbacks++;
            } else {
                m.animals.erase(m.animals.begin() + (ptrdiff_t)i);
                i--;
            }
        } else {
            wait_animals = true;
            g_animal_waits++;
        }
    }
    void* p = active_planet();
    void* rec = record_of(p);
    if (rec && my_place() == (m.planet | 0x40000000u) && F<uint32_t>(rec, 0x184) == m.planet) {
        // on that planet: the missing species through the game's own functions (no removal here: a species placed
        // here a moment ago may not have reached the partner yet; dying out is the game's rule on both sides)
        void* terrain = F<void*>(p, 0x154);
        if (!terrain || !skg::readable(terrain, 0x2034) || !a_AddPlant || !a_AddAnimal)
            return false;
        auto have_p = list_of(rec, 0xBC), have_a = list_of(rec, 0xD0);
        if (sanitize_plants(have_p, m.planet)) {
            set_list(rec, 0xBC, have_p);
            callguard::Hold applying(g_applying);
            for (auto& s : have_p) {
                float pos[3];
                place_pos(s, pos);
                uint32_t k[3];
                memcpy(k, s.key.v, 12);
                thiscall<int>(a_AddPlant, terrain, k, pos, 0);
                g_live_added++;
            }
        }
        if (g_spots) {
            we::Eco ready_spots = m;
            ready_spots.animals.erase(
                std::remove_if(ready_spots.animals.begin(), ready_spots.animals.end(),
                               [](const we::Species& s) {
                                   return !game::species_by_key({s.key.v[0], s.key.v[1], s.key.v[2]});
                               }),
                ready_spots.animals.end());
            note_spots(ready_spots);
        }
        bool notify_player = !bulk_sync && spacecoop::events_and_eco_ui_enabled(); // BUG-2048
        callguard::Hold applying(g_applying);
        for (int animal = 0; animal < 2; animal++)
            for (auto& s : animal ? m.animals : m.plants) {
                if (g_spots && has_pos(s))
                    continue; // at its spot, below
                if (has(animal ? have_a : have_p, s.key))
                    continue;
                uint32_t k[3];
                memcpy(k, s.key.v, 12);
                if (animal && !game::species_by_key({k[0], k[1], k[2]})) {
                    creations::want_peer_species(k);
                    creations::want_species({k[0], k[1], k[2]});
                    wait_animals = true;
                    continue;
                }
                float pos[3];
                place_pos(s, pos);
                thiscall<int>(animal ? a_AddAnimal : a_AddPlant, terrain, k, pos, notify_player ? 1 : 0);
                if (animal)
                    mark_species_discovered(p, k);
                g_live_added++;
                if (animal && creatures_of(s.key) == 0)
                    spawn_herd(s);
            }
        bool spots_ok = !g_spots || put_spots(m.planet, p, rec, true, notify_player);
        return !wait_animals && spots_ok;
    }
    if (wait_animals)
        return false; // keep pending until remote animal species finishes transferring (or 15 s fallback)
    rec = record_checked(m.planet);
    if (!rec)
        return false;
    if (g_spots)
        note_spots(m); // (their cells when this game is on that planet: owed_tick)
    auto had_p = list_of(rec, 0xBC);
    auto had = list_of(rec, 0xD0);
    if (same_keys(had_p, m.plants) && same_keys(had, m.animals))
        return true;
    // In Space Rivals (or on a planet that already has valid locally terraformed/emigrated flora),
    // merge missing species instead of blindly overwriting existing valid lists.
    std::vector<we::Species> next_p = m.plants;
    std::vector<we::Species> next_a = m.animals;
    bool preserve_local = spaceext::rivals() || spacerivals::active() ||
                          spacerivals::is_protected_homeworld_planet(m.planet);
    if (preserve_local && (!had_p.empty() || !had.empty())) {
        auto er_it = g_pending_erad_by_planet.find(m.planet);
        auto is_eradicated = [&](const wire::Key3& k) {
            if (er_it == g_pending_erad_by_planet.end())
                return false;
            for (const auto& ek : er_it->second)
                if (ek == k)
                    return true;
            return false;
        };
        next_p.clear();
        for (const auto& s : had_p)
            if (!is_eradicated(s.key))
                next_p.push_back(s);
        for (const auto& s : m.plants)
            if (next_p.size() < we::kMaxSpecies && !has(next_p, s.key) && !is_eradicated(s.key))
                next_p.push_back(s);
        next_a.clear();
        for (const auto& s : had)
            if (!is_eradicated(s.key))
                next_a.push_back(s);
        for (const auto& s : m.animals)
            if (next_a.size() < we::kMaxSpecies && !has(next_a, s.key) && !is_eradicated(s.key))
                next_a.push_back(s);
        if (same_keys(had_p, next_p) && same_keys(had, next_a))
            return true;
    }
    {
        callguard::Depth ra(spaceext::remote_action_depth());
        if (set_list(rec, 0xBC, next_p) && set_list(rec, 0xD0, next_a))
            g_set++;
    }
    // the game makes no herd of a species it did not see placed (the planet entry 0xFF96B0 spawns only planet objects
    // and, with 2 % chance, one random species): the new ones get a herd when this game is on that planet (one with a
    // spot gets it there, BUG-1224)
    auto& owed = g_owed[m.planet];
    for (auto& a : next_a)
        if (!has(had, a.key) && !has(owed, a.key) && !(g_spots && has_pos(a)))
            owed.push_back(a);
    return true;
}

// the herds owed on the planet this game has been on for a few seconds (BUG-1148)
static void owed_tick(double now)
{
    uint32_t place = my_place();
    void* p = active_planet();
    void* rec = record_of(p);
    if (!(place & 0x40000000u) || !rec || F<uint32_t>(rec, 0x184) != (place & 0x3FFFFFFFu) || !F<void*>(p, 0x154)) {
        g_owed_since = 0;
        return;
    }
    if (!g_owed_since)
        g_owed_since = now;
    if (now - g_owed_since < kOwedAfter)
        return;
    if (g_spots) // BUG-1224: the partners' spots in this terrain (a planet entered now, or loaded again)
        put_spots(place & 0x3FFFFFFFu, p, rec, false);
    auto it = g_owed.find(place & 0x3FFFFFFFu);
    if (it == g_owed.end())
        return;
    auto list = list_of(rec, 0xD0); // still one of the planet's species (it may have died out since)
    for (auto& a : it->second)
        if (has(list, a.key) && creatures_of(a.key) == 0)
            spawn_herd(a);
    g_owed.erase(it);
}

static std::set<uint32_t> g_pending_initial;
static bool g_eco_apply_queued = false;
static void flush_eco_apply_task(void*);

static void schedule_eco_apply()
{
    if (!g_eco_apply_queued && H) {
        g_eco_apply_queued = true;
        H->run_outside_frame(flush_eco_apply_task, nullptr);
    }
}

static void on_eco(const we::Eco& m)
{
    g_rx++;
    if (!g_fix)
        return;
    note_synced_planet(m.planet);
    keep(m);
    double now = H ? H->time_seconds() : 0.0;
    bool bulk_sync = true;
    void* p = active_planet();
    void* rec = record_of(p);
    if (rec && my_place() == (m.planet | 0x40000000u) && F<uint32_t>(rec, 0x184) == m.planet) {
        auto have_p = list_of(rec, 0xBC), have_a = list_of(rec, 0xD0);
        size_t incoming = m.plants.size() + m.animals.size();
        bulk_sync = have_p.empty() && have_a.empty() && incoming > 3u;
    }
    // Defer try_apply (which fires native player_flag=1 UI banners/chimes and spawns herds) out of Present.
    if (g_pending.count(m.planet) || g_pending.size() < kPendingMax) {
        bool was_pending = g_pending.count(m.planet) != 0;
        g_pending[m.planet] = m;
        if (!g_pending_since.count(m.planet))
            g_pending_since[m.planet] = now;
        if (bulk_sync)
            g_pending_bulk.insert(m.planet);
        else
            g_pending_bulk.erase(m.planet);
        if (!was_pending)
            g_pending_initial.insert(m.planet);
        schedule_eco_apply();
    }
}

// GD-21 (BUG-1815): Gate hostile Species Eradicator (K_ECO_MUTATE / local h_Eradicate) in Rivals mode:
// block all non-owner mutations on protected homeworlds, and require War on rival-owned colonies.
static bool rivals_eco_mutate_allowed(uint8_t origin, uint32_t pid)
{
    bool riv = spacerivals::active() || spaceext::rivals();
    if (!riv || !pid)
        return true;
    bool prot = spacerivals::is_protected_homeworld_planet(pid);
    uint8_t owner_id = 0xFF;
    if (a_HomePlanet) {
        void* hp = cdecl_call<void*>(a_HomePlanet);
        if (hp && skg::readable(hp, 0x188) && F<uint32_t>(hp, 0x184) == pid)
            owner_id = spaceext::my_id();
    }
    if (owner_id == 0xFF) {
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
    uint8_t check_target = (owner_id != 0xFF) ? owner_id : spaceext::my_id();
    bool at_war = spacerivals::active()
                      ? rivals::at_war(check_target, origin)
                      : (spaceext::relation(check_target, origin) == spaceext::Relation::War);
    return spacerivals::allow_rivals_world_packet(riv, prot, sender_owns, target_rival_owned, at_war);
}

static uint32_t resolve_eradicate_pid(void* planet)
{
    void* target_pl = (planet && skg::readable(planet, 0x140)) ? planet : active_planet();
    if (void* rec = record_of(target_pl); rec && skg::readable(rec, 0x188)) {
        uint32_t pid = F<uint32_t>(rec, 0x184);
        if (pid)
            return pid;
    }
    if (!planet) {
        uint32_t place = my_place();
        if (place & 0x40000000u)
            return place & 0x3FFFFFFFu;
    }
    return 0u;
}

// Pass 3 (SGA-11) + Pass 4 (SGA-12): Remove an eradicated species key from spot/owed/kept/pending
// caches on ALL eradication paths so neither revisiting nor a queued K_ECO can resurrect it after
// flush_eco_apply_task() drains g_pending_erad_by_planet.
static void prune_eradicated_caches(uint32_t pid, const wire::Key3& k)
{
    if (!pid || !(k.v[0] | k.v[1] | k.v[2]))
        return;
    if (auto it = g_spot_list.find(pid); it != g_spot_list.end()) {
        it->second.erase(std::remove_if(it->second.begin(), it->second.end(),
                                        [&](const Spot& sp) { return sp.s.key == k; }),
                         it->second.end());
    }
    if (auto it = g_owed.find(pid); it != g_owed.end()) {
        it->second.erase(std::remove_if(it->second.begin(), it->second.end(),
                                        [&](const we::Species& s) { return s.key == k; }),
                         it->second.end());
    }
    if (auto it = g_kept.find(pid); it != g_kept.end()) {
        auto rm = [&](std::vector<we::Species>& list) {
            list.erase(std::remove_if(list.begin(), list.end(), [&](const we::Species& s) { return s.key == k; }),
                       list.end());
        };
        rm(it->second.plants);
        rm(it->second.animals);
    }
    if (auto it = g_pending.find(pid); it != g_pending.end()) {
        auto rm = [&](std::vector<we::Species>& list) {
            list.erase(std::remove_if(list.begin(), list.end(), [&](const we::Species& s) { return s.key == k; }),
                       list.end());
        };
        rm(it->second.plants);
        rm(it->second.animals);
    }
}

static void handle_eradicate_hook(const uint32_t* key, void* planet, bool is_plant, Eradicate_t orig)
{
    uint32_t pid = resolve_eradicate_pid(planet);
    if (!g_applying_eradicate && g_fix && spaceext::in_space() && spaceext::connected() && !own_world::space_other()) {
        if (pid && !rivals_eco_mutate_allowed(spaceext::my_id(), pid))
            return;
    }
    orig(key, planet);
    if (g_applying_eradicate || !g_fix || !spaceext::in_space() || !spaceext::connected() || own_world::space_other() ||
        !key || !skg::readable(key, 12) || !pid)
        return;
    // Pass 3 (SGA-11): Reject empty {0,0,0} keys emitted by EradicateTScoreRow for unfilled slots.
    if (!(key[0] | key[1] | key[2]))
        return;
    wire::Key3 ek;
    memcpy(ek.v, key, 12);
    prune_eradicated_caches(pid, ek);
    net::Writer w;
    w.u32(pid);
    w.u32(key[0]); w.u32(key[1]); w.u32(key[2]);
    w.u8(is_plant ? 1u : 0u); // optional tail: 1 = plant eradication, 0 = animal eradication
    spaceext::send(K_ECO_MUTATE, w);
    g_erad_tx++;
    uint32_t place = my_place();
    if ((place & 0x40000000u) && (place & 0x3FFFFFFFu) == pid)
        spaceext::sync_eco_active_planet_now();
}

static void __stdcall h_Eradicate(const uint32_t* key, void* planet)
{
    handle_eradicate_hook(key, planet, false, o_Eradicate);
}

static void __stdcall h_EradicatePlant(const uint32_t* key, void* planet)
{
    handle_eradicate_hook(key, planet, true, o_EradicatePlant);
}

struct PendingEradicate {
    uint32_t pid = 0;
    uint32_t key[3] = {};
    uint8_t kind = 2; // 0 = animal, 1 = plant, 2 = unknown (legacy sender)
};
static spacelogic::EpochQueue<PendingEradicate> g_pending_eradicates;
static bool g_eradicate_queued = false;
constexpr size_t kPendingEradicateMax = 64;

static void flush_eradicates(void*)
{
    g_eradicate_queued = false;
    auto todo = g_pending_eradicates.take_if_epoch(spaceext::world_epoch());
    if (todo.empty() || (!o_Eradicate && !o_EradicatePlant) || !spaceext::in_space() || own_world::space_other())
        return;
    uint32_t place = my_place();
    if (!(place & 0x40000000u))
        return;
    uint32_t cur_pid = place & 0x3FFFFFFFu;
    for (const auto& item : todo) {
        if (item.pid != cur_pid || !(item.key[0] | item.key[1] | item.key[2]))
            continue;
        void* p = active_planet();
        if (!p)
            break;
        wire::Key3 ek;
        memcpy(ek.v, item.key, 12);
        bool use_plant = (item.kind == 1u);
        if (item.kind == 2u) {
            if (void* rec = record_of(p)) {
                auto pl = list_of(rec, 0xBC);
                use_plant = std::any_of(pl.begin(), pl.end(), [&](const we::Species& s) { return s.key == ek; });
            }
        }
        Eradicate_t fn = (use_plant && o_EradicatePlant) ? o_EradicatePlant : o_Eradicate;
        if (!fn)
            continue;
        g_erad_rx++;
        {
            callguard::Hold guard(g_applying_eradicate);
            fn(item.key, p);
        }
        prune_eradicated_caches(item.pid, ek); // Pass 3 (SGA-11)
    }
}

static bool apply_offplanet_eradicate(uint32_t pid, const wire::Key3& k)
{
    if (!(k.v[0] | k.v[1] | k.v[2]))
        return true;
    void* rec = record_checked(pid);
    if (!rec)
        return false;
    auto remove_key = [&](std::vector<we::Species>& list) -> bool {
        size_t before = list.size();
        list.erase(std::remove_if(list.begin(), list.end(), [&](const we::Species& s) { return s.key == k; }), list.end());
        return list.size() != before;
    };
    auto pl = list_of(rec, 0xBC);
    auto an = list_of(rec, 0xD0);
    bool ch_p = remove_key(pl);
    bool ch_a = remove_key(an);
    if (ch_p || ch_a) {
        callguard::Depth ra(spaceext::remote_action_depth());
        if (ch_p)
            set_list(rec, 0xBC, pl);
        if (ch_a)
            set_list(rec, 0xD0, an);
        g_set++;
    }
    // Pass 2 (#311 #5, Guardrail #5) + Pass 3 (SGA-10): On Wildlife Sanctuary planets (+0x2C & 0x800),
    // match the full 12-byte species ResourceKey at entry +0x1C/+0x20/+0x24 in a bounded loop and erase
    // via EP1 0x00B8E690. NEVER call 0x01043C70 off-planet.
    if (a_PlanetObjErase && skg::readable(rec, 0x140) && (F<uint32_t>(rec, 0x2C) & 0x800u) != 0u) {
        for (int guard = 0; guard < 32; ++guard) {
            uint8_t* ob = F<uint8_t*>(rec, 0x134);
            uint8_t* oe = F<uint8_t*>(rec, 0x138);
            if (!ob || oe <= ob || (size_t)(oe - ob) > 512u * 0x2Cu || !skg::readable(ob, (size_t)(oe - ob)))
                break;
            ptrdiff_t off = spacelogic::find_sanctuary_species_obj(ob, oe, k.v);
            if (off < 0)
                break;
            thiscall<void*>(a_PlanetObjErase, (uint8_t*)rec + 0x134, ob + off);
        }
    }
    prune_eradicated_caches(pid, k);
    return true;
}

static void on_message(uint8_t kind, uint8_t origin, net::Reader& r)
{
    if (own_world::space_other())
        return;
    if (kind == K_ECO_MUTATE) {
        uint32_t pid = r.u32();
        uint32_t key[3] = {r.u32(), r.u32(), r.u32()};
        uint8_t is_plant = 2u;
        if (r.ok() && r.left() >= 1)
            is_plant = r.u8() ? 1u : 0u;
        // BUG-1785 (SPACE-17): accept K_ECO_MUTATE while off-Space (editor/adventure) and queue in g_pending_erad_by_planet.
        if (!r.ok() || !pid || !(key[0] | key[1] | key[2]))
            return;
        if (!rivals_eco_mutate_allowed(origin, pid))
            return;
        uint32_t place = spaceext::in_space() ? my_place() : 0;
        if (spaceext::in_space() && (o_Eradicate || o_EradicatePlant) && (place & 0x40000000u) &&
            (place & 0x3FFFFFFFu) == pid && active_planet()) {
            wire::Key3 k;
            memcpy(k.v, key, 12);
            prune_eradicated_caches(pid, k);
            PendingEradicate pe{pid, {key[0], key[1], key[2]}, is_plant};
            g_pending_eradicates.push(spaceext::world_epoch(), pe, kPendingEradicateMax);
            if (!g_eradicate_queued && H) {
                g_eradicate_queued = true;
                H->run_outside_frame(flush_eradicates, nullptr);
            }
        } else {
            // BUG-1731 + Pass 4 (SGA-12): queue off-planet Species Eradicator removals and immediately prune
            // cached/pending K_ECO lists so queued K_ECO never resurrects eradicated species.
            wire::Key3 k;
            memcpy(k.v, key, 12);
            prune_eradicated_caches(pid, k);
            if (g_pending_erad_by_planet.count(pid) || g_pending_erad_by_planet.size() < kPendingEradPlanetsMax) {
                auto& v = g_pending_erad_by_planet[pid];
                if (std::find(v.begin(), v.end(), k) == v.end() && v.size() < kPendingEradKeysMax)
                    v.push_back(k);
            }
        }
        return;
    }
    if (kind != K_ECO)
        return;
    we::Eco m;
    if (!m.read(r) || !(m.planet & 0xFFFFFFu)) {
        g_bad++;
        return;
    }
    // Pass 4 (SGA-12): Gate incoming K_ECO with the same Rivals permission check as K_ECO_MUTATE
    // so non-War rivals cannot inject flora/fauna onto protected homeworlds or rival colonies.
    if (!rivals_eco_mutate_allowed(origin, m.planet))
        return;
    on_eco(m);
}

// host: what a partner that joined or entered a star system has to know (BUG-1736: paced unicast per peer)
static void resend_tick()
{
    if (!spaceext::is_host() || !spaceext::ctx().partners)
        return;
    std::map<uint8_t, uint32_t> now;
    for (auto& p : spaceext::ctx().partners()) {
        uint32_t s = (p.place & 0xC0000000u) ? (p.place & 0xFFFFFFu) : 0;
        now[p.id] = s;
        auto it = g_partner_star.find(p.id);
        bool joined = it == g_partner_star.end();
        if (!joined && it->second == s)
            continue;
        for (auto& [id, m] : g_kept)
            if ((joined || (s && (id & 0xFFFFFFu) == s)) && g_resend_q.size() < kResendQueueMax)
                g_resend_q.emplace_back(p.id, id);
    }
    g_partner_star = now;
    // Drain at most 2 unicast eco packets per 0.5 s tick (backpressure-aware), skipping stalled peers (BUG-1787 SPACE-15).
    size_t sent_now = 0;
    for (auto it = g_resend_q.begin(); it != g_resend_q.end() && sent_now < 2;) {
        auto [peer, pid] = *it;
        if (!now.count(peer)) {
            it = g_resend_q.erase(it);
            continue;
        }
        // pending_to() returns reliable message count, not bytes.
        if (spaceext::ctx().sess && spaceext::ctx().sess->pending_to(peer) > 256u) {
            ++it;
            continue;
        }
        it = g_resend_q.erase(it);
        auto kit = g_kept.find(pid);
        if (kit == g_kept.end())
            continue;
        for (const auto& a : kit->second.animals)
            creations::share_world_species(a.key.v);
        send_eco_to(peer, kit->second);
        g_resent++;
        sent_now++;
    }
}

// B9b: planet-entry / world-load plant sync from Host to Guest, and Guest local fallback for
// unresolvable plant keys or barren habitable colonized planets.
static void entry_sync_tick(double now)
{
    if (!spaceext::in_space() || own_world::space_other())
        return;
    uint32_t place = my_place();
    void* p = active_planet();
    void* rec = record_of(p);
    if (rec) {
        remember_known_plants(rec);
        remember_known_animals(rec);
    }

    if (spaceext::is_host()) {
        // Sync active planet's existing ecosystem once on planet entry / world load.
        if ((place & 0x40000000u) && rec && F<uint32_t>(rec, 0x184) == (place & 0x3FFFFFFFu)) {
            uint32_t pid = place & 0x3FFFFFFFu;
            if (pid != g_host_synced_planet) {
                g_host_synced_planet = pid;
                if (!g_kept.count(pid)) {
                    we::Eco m;
                    m.planet = pid;
                    m.plants = list_of(rec, 0xBC);
                    m.animals = list_of(rec, 0xD0);
                    if (!m.plants.empty() || !m.animals.empty()) {
                        for (const auto& a : m.animals)
                            creations::share_world_species(a.key.v);
                        send_eco(m);
                        g_entry_tx++;
                    }
                }
            }
        } else if (!(place & 0x40000000u)) {
            g_host_synced_planet = 0;
        }
        // Also send a planet's existing ecosystem when a partner lands on it (even if host is off-planet).
        if (spaceext::ctx().partners) {
            std::map<uint8_t, uint32_t> cur_p;
            for (auto& pt : spaceext::ctx().partners()) {
                uint32_t pid = (pt.place & 0x40000000u) ? (pt.place & 0x3FFFFFFFu) : 0;
                cur_p[pt.id] = pid;
                if (!pid)
                    continue;
                auto it = g_partner_synced_planet.find(pt.id);
                if (it != g_partner_synced_planet.end() && it->second == pid)
                    continue;
                if (g_kept.count(pid))
                    continue; // resend_tick handles kept player-placed lists
                if ((spaceext::rivals() || spacerivals::active()) && spacerivals::is_protected_homeworld_planet(pid))
                    continue; // do not overwrite a rival's emigrated homeworld with Host's unvisited record
                void* prec = record_checked(pid);
                if (!prec)
                    continue;
                we::Eco m;
                m.planet = pid;
                m.plants = list_of(prec, 0xBC);
                m.animals = list_of(prec, 0xD0);
                if (!m.plants.empty() || !m.animals.empty()) {
                    for (const auto& a : m.animals)
                        creations::share_world_species(a.key.v);
                    send_eco_to(pt.id, m);
                    g_entry_tx++;
                }
            }
            g_partner_synced_planet = cur_p;
        }
        return;
    }

    // Guest: verify active planet's plant and animal lists resolve locally after landing,
    // and (BUG-1648 / BUG-1731) after a brief settle window, only broadcast if Host has NOT already synced
    // this planet in the current epoch (g_synced_planets), so Guests never overwrite Host's authoritative eco.
    if (!(place & 0x40000000u) || !rec || F<uint32_t>(rec, 0x184) != (place & 0x3FFFFFFFu)) {
        g_guest_checked_planet = 0;
        g_guest_animals_planet = 0;
        g_host_synced_planet = 0;
        g_guest_land_pid = 0;
        g_guest_land_at = 0.0;
        return;
    }
    {
        uint32_t pid = place & 0x3FFFFFFFu;
        if (pid != g_guest_land_pid) {
            g_guest_land_pid = pid;
            g_guest_land_at = now;
        }
        if (pid != g_host_synced_planet && now - g_guest_land_at >= 1.5) {
            g_host_synced_planet = pid;
            bool protected_hw = (spaceext::rivals() || spacerivals::active()) &&
                                spacerivals::is_protected_homeworld_planet(pid);
            if (!g_synced_planets.count(pid) && !protected_hw) {
                we::Eco m;
                m.planet = pid;
                m.plants = list_of(rec, 0xBC);
                m.animals = list_of(rec, 0xD0);
                if (!m.plants.empty() || !m.animals.empty()) {
                    for (const auto& a : m.animals)
                        creations::share_world_species(a.key.v);
                    send_eco(m);
                    g_entry_tx++;
                }
            }
        }
    }
    uint32_t pid = place & 0x3FFFFFFFu;
    if (g_guest_animals_planet != pid) {
        auto animals = list_of(rec, 0xD0);
        bool all_animals_ready = true;
        for (const auto& a : animals) {
            if (!valid_key(a.key.v))
                continue;
            if (!game::species_by_key({a.key.v[0], a.key.v[1], a.key.v[2]})) {
                creations::want_peer_species(a.key.v);
                creations::want_species({a.key.v[0], a.key.v[1], a.key.v[2]});
                all_animals_ready = false;
            } else {
                mark_species_discovered(p, a.key.v);
            }
        }
        if (all_animals_ready)
            g_guest_animals_planet = pid;
    }
    if (g_guest_checked_planet == pid)
        return;
    void* terrain = p ? F<void*>(p, 0x154) : nullptr;
    if (!terrain || !skg::readable(terrain, 0x2034) || !a_AddPlant)
        return;
    auto plants = list_of(rec, 0xBC);
    bool fixed = sanitize_plants(plants, pid);
    if (fixed) {
        set_list(rec, 0xBC, plants);
        callguard::Hold applying(g_applying);
        for (auto& s : plants) {
            float pos[3];
            place_pos(s, pos);
            uint32_t k[3];
            memcpy(k, s.key.v, 12);
            thiscall<int>(a_AddPlant, terrain, k, pos, 0);
            g_live_added++;
        }
        g_guest_checked_planet = pid;
        return;
    }
    // Wait briefly (kOwedAfter) for host's entry sync before applying a local barren-colony fallback.
    if (plants.empty()) {
        int tscore = a_TScore ? cdecl_call<int>(a_TScore, F<float>(rec, 0xB0), F<float>(rec, 0xB4)) : 0;
        int tech = F<int32_t>(rec, 0x194);
        if (tech >= 5 && tscore >= 1) {
            if (!g_owed_since || now - g_owed_since < kOwedAfter)
                return;
            std::vector<we::Species> fill;
            for (int c = 0; c < 3; c++) {
                wire::Key3 sub = pick_fallback_plant(kFloraClasses[c], fill);
                if (!valid_key(sub.v))
                    continue;
                we::Species s;
                s.key = sub;
                fill.push_back(s);
            }
            if (!fill.empty()) {
                callguard::Hold applying(g_applying);
                for (auto& s : fill) {
                    float pos[3];
                    place_pos(s, pos);
                    uint32_t k[3];
                    memcpy(k, s.key.v, 12);
                    thiscall<int>(a_AddPlant, terrain, k, pos, 0);
                    g_live_added++;
                    g_plant_fallbacks++;
                }
                if (H && M)
                    H->log(M, SK_INFO, "space_eco: populated %zu fallback plants on barren colonized planet %08X (T%d)",
                           fill.size(), pid, tscore);
            }
        }
        g_guest_checked_planet = pid;
        return;
    }
    g_guest_checked_planet = pid;
}

static void clear_all()
{
    g_dirty_place = 0;
    g_sent_p.clear();
    g_sent_a.clear();
    g_pos.clear();
    g_pos_order.clear();
    g_kept.clear();
    g_kept_t.clear();
    g_synced_planets.clear();
    g_guest_land_pid = 0;
    g_guest_land_at = 0.0;
    g_last_active_planet = 0;
    g_resend_q.clear();
    g_pending_erad_by_planet.clear();
    g_pending.clear();
    g_pending_since.clear();
    g_pending_bulk.clear();
    g_pending_initial.clear();
    g_partner_star.clear();
    g_owed.clear();
    g_owed_since = 0;
    g_spot_list.clear();
    g_spot_t.clear();
    g_done.clear();
    g_host_synced_planet = 0;
    g_guest_checked_planet = 0;
    g_guest_animals_planet = 0;
    g_partner_synced_planet.clear();
    g_known_plants.clear();
    g_known_animals.clear();
    g_pending_eradicates.clear();
    g_eradicate_queued = false;
}

static void flush_eco_apply_task(void*)
{
    g_eco_apply_queued = false;
    if (!g_fix || !spaceext::connected())
        return;
    uint32_t ep = spaceext::world_epoch();
    if (ep != g_epoch)
        return;
    double now = H ? H->time_seconds() : 0.0;
    uint32_t cur_place = spaceext::in_space() ? my_place() : 0;
    uint32_t cur_pid = (cur_place & 0x40000000u) ? (cur_place & 0x3FFFFFFFu) : 0;
    // BUG-1731 / BUG-1785 (SPACE-17): drain queued off-planet and live cur_pid Species Eradicator removals.
    if (spaceext::in_space() && !g_pending_erad_by_planet.empty()) {
        for (auto it = g_pending_erad_by_planet.begin(); it != g_pending_erad_by_planet.end();) {
            if (it->first == cur_pid) {
                if (active_planet() && o_Eradicate) {
                    for (const auto& k : it->second) {
                        PendingEradicate pe{cur_pid, {k.v[0], k.v[1], k.v[2]}};
                        g_pending_eradicates.push(ep, pe, kPendingEradicateMax);
                    }
                    flush_eradicates(nullptr);
                    it = g_pending_erad_by_planet.erase(it);
                } else {
                    ++it;
                }
                continue;
            }
            bool all_ok = true;
            for (const auto& k : it->second)
                if (!apply_offplanet_eradicate(it->first, k)) {
                    all_ok = false;
                    break;
                }
            if (all_ok) {
                g_erad_rx++;
                it = g_pending_erad_by_planet.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto it = g_pending.begin(); it != g_pending.end();) {
        double since = g_pending_since.count(it->first) ? g_pending_since[it->first] : now;
        bool bulk = g_pending_bulk.count(it->first) != 0;
        bool initial = g_pending_initial.erase(it->first) != 0;
        if (try_apply(it->second, now, since, bulk)) {
            if (!initial)
                g_pend_applied++;
            g_pending_since.erase(it->first);
            g_pending_bulk.erase(it->first);
            it = g_pending.erase(it);
        } else {
            if (initial)
                g_pend++;
            ++it;
        }
    }
    if (spaceext::in_space()) {
        owed_tick(now);
        entry_sync_tick(now);
    }
}

static void tick(double now)
{
    if (now - g_last_tick < kTick)
        return;
    g_last_tick = now;
    uint32_t ep = spaceext::world_epoch();
    if (ep != g_epoch) { // another Space world: its planets are other planets
        clear_all();
        g_epoch = ep;
    }
    if (!g_fix || !spaceext::connected())
        return;
    // BUG-1736: clear g_done[pid] whenever leaving a planet so revisited terrain pointers never suffer ABA.
    uint32_t cur_place = spaceext::in_space() ? my_place() : 0;
    uint32_t cur_pid = (cur_place & 0x40000000u) ? (cur_place & 0x3FFFFFFFu) : 0;
    if (g_last_active_planet && g_last_active_planet != cur_pid)
        g_done.erase(g_last_active_planet);
    g_last_active_planet = cur_pid;
    send_tick(now);
    resend_tick();
    if (!g_pending.empty() || !g_pending_erad_by_planet.empty() || spaceext::in_space())
        schedule_eco_apply();
}

// a session's lists (mod state only): they belong to the session that sent them
SESSION_STATE("space_eco", nullptr, clear_all, []() -> size_t {
    return g_kept.size() + g_pending.size() + g_pending_bulk.size() + g_pending_initial.size() +
           g_partner_star.size() + g_owed.size() + g_spot_list.size() + g_done.size() +
           g_partner_synced_planet.size() + (g_dirty_place ? 1 : 0);
});

static std::string status()
{
    char b[440];
    snprintf(b, sizeof b,
             "eco: fix=%d own=%u tx=%u rx=%u set=%u live_added=%u herds=%u pending=%zu pend=%u pend_applied=%u kept=%zu "
             "resent=%u bad=%u spots=%d put=%u spot_herds=%u entry_tx=%u fallbacks=%u animal_fb=%u animal_waits=%u disc=%u",
             (int)g_fix, g_own, g_tx, g_rx, g_set, g_live_added, g_herds, g_pending.size(), g_pend, g_pend_applied,
             g_kept.size(), g_resent, g_bad, (int)g_spots, g_spots_put, g_spot_herds, g_entry_tx, g_plant_fallbacks,
             g_animal_fallbacks, g_animal_waits, g_discovered_calls);
    return b;
}

// a species' food web column: a plant's size class (PlantCargo_SizeClass: 6D60A1CC, 029C388A, 3A8BE428), an animal's
// diet (species profile +0x608: carnivore)
static std::string kind_of(bool animal, const wire::Key3& k)
{
    char b[16];
    if (animal) {
        void* prof = game::species_by_key({k.v[0], k.v[1], k.v[2]});
        return prof && skg::readable(prof, 0x60C) ? (F<int>(prof, 0x608) ? "/c" : "/h") : "/?";
    }
    void* mgr = a_PlantMgr ? cdecl_call<void*>(a_PlantMgr) : nullptr;
    uint32_t kk[3] = {k.v[0], k.v[1], k.v[2]};
    gamefixes::PlantProbeGuard pg; // BUG-1820: diagnostic lookup observes true local presence
    void* item = mgr && a_PlantFind ? thiscall<void*>(a_PlantFind, mgr, kk) : nullptr;
    snprintf(b, sizeof b, "/%08X", item && a_PlantClass ? thiscall<uint32_t>(a_PlantClass, item) : 0u);
    return b;
}

static std::string dump(void* rec)
{
    char b[160];
    float b0 = F<float>(rec, 0xB0), b4 = F<float>(rec, 0xB4);
    int ts = a_TScore ? cdecl_call<int>(a_TScore, b0, b4) : -1;
    int eco = a_EcoLevel ? thiscall<int>(a_EcoLevel, nullptr, rec) : -1;
    snprintf(b, sizeof b, "planet %08X type=%d b0=%.3f b4=%.3f tscore=%d eco=%d flags=%X\n", F<uint32_t>(rec, 0x184),
             F<int>(rec, 0x28), b0, b4, ts, eco, F<uint32_t>(rec, 0x2C));
    std::string s = b;
    // the record's planet objects (cPlanetObjectData, 0x2C bytes: +0 type, +4 position, +0x12 artifact type, +0x1C key,
    // +0x28 flags; flag 4: an animal the planet entry 0xFF96B0 makes a herd of)
    uint8_t* ob = F<uint8_t*>(rec, 0x134);
    uint8_t* oe = F<uint8_t*>(rec, 0x138);
    if (ob && oe > ob && (oe - ob) % 0x2C == 0 && (oe - ob) / 0x2C < 512 && skg::readable(ob, (size_t)(oe - ob))) {
        snprintf(b, sizeof b, "objects %d:", (int)((oe - ob) / 0x2C));
        s += b;
        for (uint8_t* o = ob; o < oe && o < ob + 0x2C * 24; o += 0x2C) {
            snprintf(b, sizeof b, " [t%X f%02X a%u %08X]", F<uint32_t>(o, 0), F<uint8_t>(o, 0x28), F<uint8_t>(o, 0x12),
                     F<uint32_t>(o, 0x1C));
            s += b;
        }
        s += "\n";
    }
    for (int animal = 0; animal < 2; animal++) {
        auto v = list_of(rec, animal ? 0xD0 : 0xBC);
        snprintf(b, sizeof b, "%s %zu:", animal ? "animals" : "plants", v.size());
        s += b;
        bool here = animal && rec == record_of(active_planet());
        for (auto& x : v)
            s += " " + kstr(x.key) + kind_of(animal, x.key) + (here ? "#" + std::to_string(creatures_of(x.key)) : "");
        s += "\n";
    }
    return s;
}

static std::string debug(const std::vector<std::string>& a)
{
    // coop.space eco [PlanetID hex]: the planet's record (T score, stabilized level, species); the active one without
    // coop.space eco place <plant|animal> <i> <PlanetID>: tests: the i-th species of that planet's list is placed on the
    //   active planet at the own ship, through the game's own function with the player flag (as a landed cargo drop)
    //   (an animal also gets a herd there, as the drop's own creature; `noherd` after the PlanetID: none)
    // coop.space eco cell <x> <y> <z>: the terrain grid cell of a point on the active planet (its plant species)
    // coop.space eco spawn 0|1: tests: a partner's new animal species also gets a herd here
    char b[200];
    if (a.size() > 1 && a[0] == "spawn") {
        g_spawn = atoi(a[1].c_str()) != 0;
        return std::string("eco: spawn ") + (g_spawn ? "on" : "off") + "\n";
    }
    if (a.size() > 3 && a[0] == "cell") { // cell x y z: the terrain grid cell of a point (BUG-1224)
        void* p = active_planet();
        void* terrain = p ? F<void*>(p, 0x154) : nullptr;
        float pos[3] = {(float)atof(a[1].c_str()), (float)atof(a[2].c_str()), (float)atof(a[3].c_str())};
        int ci = -1;
        uint8_t* cell = terrain && skg::readable(terrain, 0x2034) ? grid_cell(terrain, pos, &ci) : nullptr;
        if (!cell)
            return "eco: no active planet or no cell for that point\n";
        std::string out;
        snprintf(b, sizeof b, "cell %d n=%d", ci, F<int>(cell, 0));
        out = b;
        for (int i = 0; i < 3; i++) { // one plant species per size class: 3A8BE428, 029C388A, 6D60A1CC
            wire::Key3 k;
            memcpy(k.v, cell + 4 + i * 0x10, 12);
            snprintf(b, sizeof b, " p%d=%s/%d", i, kstr(k).c_str(), F<int>(cell, 0x10 + i * 0x10));
            out += b;
        }
        out += " rest";
        for (int off = 0x34; off < 0x54; off += 4) {
            snprintf(b, sizeof b, " %08X", F<uint32_t>(cell, off));
            out += b;
        }
        return out + "\n";
    }
    if (a.size() > 3 && a[0] == "place") {
        bool animal = a[1] == "animal";
        void* src = record_checked((uint32_t)strtoul(a[3].c_str(), nullptr, 16));
        void* p = active_planet();
        void* terrain = p ? F<void*>(p, 0x154) : nullptr;
        if (!src || !terrain)
            return "eco: no such planet record here, or no active planet\n";
        auto v = list_of(src, animal ? 0xD0 : 0xBC);
        size_t i = (size_t)atoi(a[2].c_str());
        if (i >= v.size())
            return "eco: the source planet has no such species\n";
        we::Species s = v[i];
        memset(s.pos, 0, sizeof s.pos);
        float pos[3];
        place_pos(s, pos);
        uint32_t k[3];
        memcpy(k, s.key.v, 12);
        int r = thiscall<int>(animal ? a_AddAnimal : a_AddPlant, terrain, k, pos, 1);
        // a cargo drop makes the creature at the beam point itself (0xAD0450); the seam makes a herd there (BUG-1224:
        // the placing game's own animal, at the spot every other game makes its herd)
        bool herd = animal && !(a.size() > 4 && a[4] == "noherd") && drop_animal(s.key, pos);
        snprintf(b, sizeof b, "eco: placed %s %s at %.0f %.0f %.0f (%d)%s\n", animal ? "animal" : "plant",
                 kstr(s.key).c_str(), pos[0], pos[1], pos[2], r, herd ? " herd" : "");
        return b;
    }
    void* rec = nullptr;
    if (!a.empty())
        rec = record_checked((uint32_t)strtoul(a[0].c_str(), nullptr, 16));
    else
        rec = record_of(active_planet());
    std::string s = status() + "\n";
    return rec ? s + dump(rec) : s + "no planet record\n";
}

static bool init(const SkHost* h, SkMod* m)
{
    H = h;
    M = m;
    auto S = [](const char* n) { return H->sym(n); };
    a_ActivePlanet = S("SporeCoop::Space_GetActivePlanet");
    a_StarMgr = S("Simulator::cStarManager::Get");
    a_GetPlanetRec = S("Simulator::cStarManager::GetPlanetRecord");
    a_AddPlant = S("SporeCoop::PlanetEco_AddPlant");
    a_AddAnimal = S("SporeCoop::PlanetEco_AddAnimal");
    a_EcoLevel = S("SporeCoop::PlanetRecord_EcoLevel");
    a_Insert = S("SporeCoop::KeyVector_InsertValue");
    a_SpawnHerd = S("SporeCoop::PlanetEco_SpawnHerd");
    a_HerdMgr = S("SporeCoop::PlanetEco_HerdSpawner");
    a_TScore = S("Simulator::cTerraformingManager::CalculateTScore");
    a_PlayerUFOGet = S("Simulator::cSimulatorPlayerUFO::Get");
    a_PlantMgr = S("SporeCoop::PlantCargo_Manager");
    a_PlantFind = S("SporeCoop::PlantCargo_Template");
    a_PlantClass = S("SporeCoop::PlantCargo_SizeClass");
    a_DropAnimal = S("SporeCoop::PlanetEco_DropAnimal");
    a_SetDiscovered = S("SporeCoop::cPlanet_SetSpeciesDiscovered");
    a_HomePlanet = S("SporeCoop::GetPlayerHomePlanetRecord");
    a_Eradicate = S("SporeCoop::PlanetEco_EradicateSpecies");
    a_EradicatePlant = H->rebase(kEP1_PlanetEco_EradicatePlant);
    a_PlanetObjErase = H->rebase(kEP1_PlanetObjects_Erase);
    if (a_AddPlant)
        H->hook_create(M, (void*)a_AddPlant, (void*)h_AddPlant, (void**)&o_AddPlant);
    if (a_AddAnimal)
        H->hook_create(M, (void*)a_AddAnimal, (void*)h_AddAnimal, (void**)&o_AddAnimal);
    if (a_Eradicate)
        H->hook_create(M, (void*)a_Eradicate, (void*)h_Eradicate, (void**)&o_Eradicate);
    if (a_EradicatePlant)
        H->hook_create(M, (void*)a_EradicatePlant, (void*)h_EradicatePlant, (void**)&o_EradicatePlant);
    return a_ActivePlanet && a_StarMgr && a_GetPlanetRec && o_AddPlant && o_AddAnimal && a_Insert;
}

static bool reg = spaceext::add({.name = "eco",
                                 .kind_lo = 90,
                                 .kind_hi = 94,
                                 .init = init,
                                 .tick = tick,
                                 .on_message = on_message,
                                 .status = status,
                                 .debug = debug});

} // namespace spaceeco

namespace spaceext {
void set_genesis_eco_active(bool on) { spaceeco::g_genesis_active = on; }
void sync_eco_active_planet_now()
{
    if (!spaceeco::g_fix || !spaceext::in_space() || !spaceext::connected() || own_world::space_other())
        return;
    void* p = spaceeco::active_planet();
    void* rec = spaceeco::record_of(p);
    uint32_t place = spaceeco::my_place();
    if (!rec || !(place & 0x40000000u))
        return;
    uint32_t pid = place & 0x3FFFFFFFu;
    if (spaceeco::F<uint32_t>(rec, 0x184) != pid)
        return;
    wire::space_eco::Eco m;
    m.planet = pid;
    m.plants = spaceeco::list_of(rec, 0xBC);
    m.animals = spaceeco::list_of(rec, 0xD0);
    for (const auto& a : m.animals)
        creations::share_world_species(a.key.v);
    spaceeco::send_eco(m);
    spaceeco::keep(m); // BUG-1731: always keep g_kept and g_kept_t synchronized for LRU eviction
}
} // namespace spaceext
