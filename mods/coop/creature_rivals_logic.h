// Portable Creature Rivals logic (WP-R3 of 0.8.0, BUG-1547, docs/11-rivals.md 11.3.2, 11.4-11.9).
// No Windows or SporeKit dependencies so native Linux ASan/UBSan unit tests cover every rule and codec.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "net/buffer.h"
#include "rivals_logic.h"

namespace creature_rivals_logic {

constexpr int kMaxBrainLevel = 4; // Spore Creature stage max brain level (Tribe threshold, SporeCoop::g_BrainLevel)
constexpr int32_t kInfPerImpress = 10;
constexpr int32_t kInfPerAlly = 25;
constexpr int32_t kInfPerExtinct = 35;       // GD-08 (BUG-1809): symmetric predator reward on wild species extinction
constexpr float kNestCampRadiusM = 30.0f;    // GD-29 (BUG-1809): pause home-nest respawns while a War rival camps nearby
constexpr float kMinNestSeparation = 25.0f;  // m: avoid overlapping host home nest when farther nests exist
constexpr size_t kMaxSpeciesRecords = 512;
constexpr size_t kMaxReportedParts = 255; // BUG-1711 (CRE-35): raised from 64 to max u8 (255) so Guest Draft part lists are not truncated
constexpr uint8_t kPreservedNestOwner = 254; // BUG-1711 (CRE-22): disconnected player's preserved nest sentinel

// Species relationship table values (cSpeciesRelationshipManager::GetRelationship, 0x00BA40E0;
// verified in docs/re/creature.md#creature-npc-aggression, BUG-1553):
//   0 = unset (archetype tuning +0x390 decides)
//   1 = scared (flee; 0xD817A0 / 0xC0BA00)
//   2 = aggressive / hostile (red face, attacks on sight; 0xD81830 / 0xC0B9C0)
//   3 = neutral (0xD81680)
//   4 = friendly (0xD815F0 / 0xD6E730)
//   5 = aggressive / predator (also written on egg-eat event 7 and baby-kill event 5; NOT extinction)
//   6 = allied (and own species; 0xD815F0 / 0xD6E730)
// Extinction is tracked via SpeciesEntry::extinct and PerPlayerSpeciesTables::extinct_species
// (populated ONLY from MakeExtinct / mark_extinct / cHerd::mbExtinction +0x190, never from rel == 5).
constexpr int32_t kRelNone = 0;
constexpr int32_t kRelScared = 1;
constexpr int32_t kRelHostile = 2;
constexpr int32_t kRelNeutral = 3;
constexpr int32_t kRelFriendly = 4;
constexpr int32_t kRelPredator = 5;
constexpr int32_t kRelAllied = 6;

inline bool is_hostile_rel(int32_t rel) { return rel == kRelHostile || rel == kRelPredator; }
inline bool is_allied_rel(int32_t rel) { return rel == kRelAllied; }

// Subkinds inside MSG_RIVALS_FACTION (81) for rivals::Stage::Creature
constexpr uint8_t kSkAssign = 1;      // wire::rivals_faction::SK_ASSIGN
constexpr uint8_t kSkNpcRels = 2;     // wire::rivals_faction::SK_NPC_RELS
constexpr uint8_t kSkPvpHit = 4;      // wire::rivals_faction::SK_PVP_HIT
constexpr uint8_t kSkProgress = 6;    // wire::rivals_faction::SK_PROGRESS
constexpr uint8_t kSkDraftApply = 7;     // wire::rivals_faction::SK_DRAFT_APPLY
constexpr uint8_t kSkChargeDna = 16;     // wire::rivals_faction::SK_STAGE_CUSTOM
constexpr uint8_t kSkChargeDnaAck = 17;  // guest -> host ACK after applying kSkChargeDna (EARLY-13)
constexpr uint8_t kSkNestMigrate = 18;   // guest -> host {f32 x, f32 y, f32 z}: guest migrated to new nest (BUG-1652)

// Draft apply operations
constexpr uint8_t kDraftOpUnlockPart = 1;
constexpr uint8_t kDraftOpPayoutDna = 2;

inline float dist3(float x1, float y1, float z1, float x2, float y2, float z2)
{
    float dx = x1 - x2, dy = y1 - y2, dz = z1 - z2;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline bool finite3(float x, float y, float z)
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

// ---------------- R2: Nest & Family Herd Selection ----------------
constexpr float kWildNeighborRadius = 300.0f; // m: radius to count nearby wild nests for habitability (BUG-1583)
constexpr int kMinHabitableNeighbors = 2;     // minimum other non-epic wild nests nearby for a habitable continent
constexpr float kLandClusterRadius = 300.0f;  // m: proximity link radius for connected wild-nest landmass graph
constexpr float kStarterZoneRadius = 220.0f;  // m: neighboring low-tier nests near host's starting beach (BUG-1613)

struct NestCandidate {
    uint32_t id = 0; // unique local handle / serial
    float x = 0, y = 0, z = 0;
    uint32_t species_inst = 0;
    bool is_avatar_herd = false;
    bool has_nest = false;
    bool is_epic = false;
    bool is_extinct = false;
    int members = 0;
    bool water_between_host = false; // true if terrain samples between host and candidate drop below water_radius (BUG-1583)
    float avg_max_hp = 0.0f;         // average member max HP of this nest (0 = unknown; BUG-1613 starter-tier filtering)
};

// Pure helper for terrain water-crossing check along host -> candidate great-circle samples (BUG-1583).
// Requires at least 2 underwater samples (ground < water - margin) to avoid single-sample coastal puddle false positives.
inline bool has_water_on_samples(float water_r, const std::vector<float>& ground_radii, float margin = 0.5f)
{
    if (!std::isfinite(water_r) || water_r <= 1.0f || ground_radii.empty())
        return false;
    int wet = 0;
    for (float gr : ground_radii) {
        if (std::isfinite(gr) && gr > 1.0f && gr < water_r - margin) {
            if (++wet >= 2)
                return true;
        }
    }
    return false;
}

// Strict weak ordering distance key (quantized to integer millimeters so nearly-equal candidates
// never form an intransitive comparator cycle in std::sort across input permutations, ERL-25).
inline int64_t dist_key_mm(float d)
{
    if (!std::isfinite(d))
        return 0x7FFFFFFFFFFFFFFFLL;
    double c = std::clamp<double>((double)d, -1e12, 1e12);
    return (int64_t)std::llround(c * 1000.0);
}

// Deterministically pick a habitable, populated planet nest at the requested BaseDistance from host_nest (BUG-1583).
// Strongly prefers populated nests (members > 0) surrounded by >= kMinHabitableNeighbors wild non-epic nests,
// and on Near/Middle strongly prefers the host's connected landmass (no ocean crossing / connected wild-nest cluster).
// Returns candidate.id, or 0 if none eligible.
inline uint32_t select_nest_for_guest(const NestCandidate& host_nest, const std::vector<NestCandidate>& candidates,
                                      const std::vector<uint32_t>& already_taken_ids, rivals::BaseDistance pref,
                                      bool prefer_starter_zone = false, float host_max_hp = 0.0f)
{
    std::set<uint32_t> taken(already_taken_ids.begin(), already_taken_ids.end());

    // Collect all live non-epic, non-extinct wild nests to measure surrounding ecosystem & landmass connectivity.
    std::vector<size_t> wild_indices;
    wild_indices.reserve(candidates.size());
    for (size_t i = 0; i < candidates.size(); i++) {
        const auto& c = candidates[i];
        if (c.id == 0 || !c.has_nest || c.is_avatar_herd || c.is_epic || c.is_extinct)
            continue;
        if (!finite3(c.x, c.y, c.z))
            continue;
        wild_indices.push_back(i);
    }

    // BFS connected landmass cluster reachable from host_nest through dry-land wild-nest hops.
    std::vector<bool> in_host_cluster(candidates.size(), false);
    std::vector<size_t> queue;
    bool host_valid = finite3(host_nest.x, host_nest.y, host_nest.z);
    if (host_valid) {
        for (size_t idx : wild_indices) {
            const auto& c = candidates[idx];
            if (!c.water_between_host &&
                dist3(host_nest.x, host_nest.y, host_nest.z, c.x, c.y, c.z) <= kLandClusterRadius) {
                in_host_cluster[idx] = true;
                queue.push_back(idx);
            }
        }
        for (size_t qi = 0; qi < queue.size(); qi++) {
            const auto& a = candidates[queue[qi]];
            for (size_t idx : wild_indices) {
                if (in_host_cluster[idx])
                    continue;
                const auto& b = candidates[idx];
                // Do not bridge across water between dry-land and across-water nests
                if (b.water_between_host)
                    continue;
                if (dist3(a.x, a.y, a.z, b.x, b.y, b.z) <= kLandClusterRadius) {
                    in_host_cluster[idx] = true;
                    queue.push_back(idx);
                }
            }
        }
    }
    const bool any_in_host_cluster = !queue.empty();

    struct Entry {
        uint32_t id;
        float d;
        int64_t dq;
        int tier;
        float avg_max_hp;
    };
    std::vector<Entry> scored;
    scored.reserve(wild_indices.size());

    for (size_t idx : wild_indices) {
        const auto& c = candidates[idx];
        if (taken.count(c.id))
            continue;
        float d = dist3(host_nest.x, host_nest.y, host_nest.z, c.x, c.y, c.z);
        int nearby_wild = 0;
        for (size_t oidx : wild_indices) {
            if (oidx == idx)
                continue;
            const auto& o = candidates[oidx];
            if (dist3(c.x, c.y, c.z, o.x, o.y, o.z) <= kWildNeighborRadius)
                nearby_wild++;
        }
        bool populated = c.members > 0;
        bool habitable = nearby_wild >= kMinHabitableNeighbors;
        bool same_landmass = !c.water_between_host && (any_in_host_cluster ? in_host_cluster[idx] : true);

        int tier = 0;
        if (d < kMinNestSeparation) {
            tier = populated ? 7 : 8;
        } else if (pref == rivals::BaseDistance::Far) {
            // Do not gate Far on c.members > 0 (Host's ~200m active bubble), or Far collapses to ~2 nests away.
            if (habitable)
                tier = 0;
            else if (nearby_wild >= 1 && same_landmass)
                tier = 1;
            else if (nearby_wild >= 1)
                tier = 2;
            else if (populated)
                tier = 3;
            else
                tier = 4;
        } else { // Near or Middle
            // Rank same-landmass habitable nests first across ALL nests regardless of c.members > 0
            // so Middle picks mid-continent nests rather than collapsing into Host's ~200m bubble
            // or dropping onto empty foreign continents.
            if (habitable && same_landmass)
                tier = 0;
            else if (habitable)
                tier = 1;
            else if (same_landmass && (populated || nearby_wild >= 1))
                tier = 2;
            else if (same_landmass)
                tier = 3;
            else if (populated)
                tier = 4;
            else
                tier = 5;
        }
        scored.push_back({c.id, d, dist_key_mm(d), tier, c.avg_max_hp});
    }
    if (scored.empty())
        return 0;

    int best_tier = scored[0].tier;
    for (const auto& e : scored)
        if (e.tier < best_tier)
            best_tier = e.tier;

    std::vector<Entry> pool;
    for (const auto& e : scored)
        if (e.tier == best_tier)
            pool.push_back(e);

    std::sort(pool.begin(), pool.end(), [](const Entry& a, const Entry& b) {
        if (a.dq != b.dq)
            return a.dq < b.dq;
        return a.id < b.id;
    });

    // BUG-1613: On Creature stage start, high-tier creatures live deep inland while low-tier creatures live
    // near the host's starting beach. Unless players explicitly asked for Far, prefer neighboring starter-zone
    // nests with matching low HP so guests are not dropped straight into high-level predator zones.
    if (prefer_starter_zone && pref != rivals::BaseDistance::Far) {
        float hp_cap = (std::isfinite(host_max_hp) && host_max_hp > 0.0f) ? (host_max_hp * 2.0f + 15.0f) : 0.0f;
        std::vector<Entry> starter_pool;
        for (const auto& e : pool) {
            bool hp_ok = (hp_cap <= 0.0f || e.avg_max_hp <= 0.0f || e.avg_max_hp <= hp_cap);
            if (e.d <= kStarterZoneRadius && hp_ok)
                starter_pool.push_back(e);
        }
        if (starter_pool.empty()) {
            for (const auto& e : pool) {
                if (e.d <= kStarterZoneRadius)
                    starter_pool.push_back(e);
            }
        }
        if (starter_pool.empty() && hp_cap > 0.0f) {
            for (const auto& e : pool) {
                if (e.avg_max_hp > 0.0f && e.avg_max_hp <= hp_cap)
                    starter_pool.push_back(e);
            }
        }
        if (!starter_pool.empty()) {
            pool = std::move(starter_pool);
            if (pref == rivals::BaseDistance::Near)
                return pool[0].id;
            // Middle in starter zone: pick 2nd-nearest neighboring nest (or nearest if only 1 available)
            return pool[std::min<size_t>(1, pool.size() - 1)].id;
        }
        // Fallback if no nest sits within kStarterZoneRadius: stay in the closest quarter of the landmass
        if (pref == rivals::BaseDistance::Middle)
            return pool[std::min<size_t>(pool.size() - 1, std::max<size_t>(1, pool.size() / 4))].id;
    }

    size_t n = pool.size();
    size_t pick_idx = 0;
    if (pref == rivals::BaseDistance::Near) {
        pick_idx = 0;
    } else if (pref == rivals::BaseDistance::Middle) {
        pick_idx = n / 2;
    } else { // Far
        pick_idx = n - 1;
    }
    return pool[pick_idx].id;
}

// BUG-1824: Deterministic destination nest picker for Guest Creature Rivals nest migration.
// Spore's CreatureGame_NestHerdFor (0x00D40AF0) only matches herds with [+0xA4] == PlayerSpecies, which never
// matches any other herd on Host's world for a Guest playing a distinct species, causing AfterEditor (0x00D412CD)
// to delete migration goal 0x514A219 immediately. Pick a reachable, unoccupied, non-epic, non-extinct wild nest
// on the same landmass, preferring brain-tier matching nests at practical travel distance (60-260 m).
struct MigrationCandidate {
    uint32_t id = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    int32_t min_brain = 0;
    int32_t max_brain = kMaxBrainLevel;
    bool has_nest = false;
    bool is_epic = false;
    bool is_extinct = false;
    bool water_between_cur = false;
};

inline uint32_t select_migration_nest(const std::vector<MigrationCandidate>& candidates, float cur_x, float cur_y,
                                      float cur_z, int brain_level, const std::vector<uint32_t>& excluded_ids,
                                      const std::vector<std::array<float, 3>>& occupied_positions)
{
    constexpr float kIdealMinDist = 60.0f;
    constexpr float kIdealMaxDist = 260.0f;
    constexpr float kOccupiedClearance = 35.0f;

    std::set<uint32_t> excl(excluded_ids.begin(), excluded_ids.end());
    struct Entry {
        uint32_t id;
        int tier;
        int brain_dist;
        int64_t dist_score_q;
        int64_t raw_dist_q;
    };
    std::vector<Entry> scored;
    for (const auto& c : candidates) {
        if (!c.id || !c.has_nest || c.is_epic || c.is_extinct || excl.count(c.id))
            continue;
        float d = dist3(cur_x, cur_y, cur_z, c.x, c.y, c.z);
        if (d < kMinNestSeparation)
            continue;
        bool too_close_occupied = false;
        for (const auto& op : occupied_positions) {
            if (dist3(op[0], op[1], op[2], c.x, c.y, c.z) < kOccupiedClearance) {
                too_close_occupied = true;
                break;
            }
        }
        if (too_close_occupied)
            continue;

        bool range_valid = (c.min_brain >= 0 && c.max_brain >= c.min_brain);
        bool brain_match = range_valid && (brain_level >= c.min_brain && brain_level <= c.max_brain);
        bool exact_tier = brain_match && (c.min_brain == brain_level);
        int bdist = 0;
        if (!range_valid)
            bdist = 10;
        else if (brain_level < c.min_brain)
            bdist = c.min_brain - brain_level;
        else if (brain_level > c.max_brain)
            bdist = brain_level - c.max_brain;

        bool in_ideal_band = (d >= kIdealMinDist && d <= kIdealMaxDist);
        int tier = 0;
        if (!c.water_between_cur && exact_tier && in_ideal_band)
            tier = 0;
        else if (!c.water_between_cur && brain_match && in_ideal_band)
            tier = 1;
        else if (!c.water_between_cur && brain_match)
            tier = 2;
        else if (!c.water_between_cur && in_ideal_band)
            tier = 3;
        else if (!c.water_between_cur)
            tier = 4;
        else if (brain_match)
            tier = 5;
        else
            tier = 6;

        // Within the same tier, prefer distance close to ~140m (neither right next door nor opposite side of planet).
        float dist_score = std::fabs(d - 140.0f);
        scored.push_back({c.id, tier, bdist, dist_key_mm(dist_score), dist_key_mm(d)});
    }
    if (scored.empty())
        return 0;
    std::sort(scored.begin(), scored.end(), [](const Entry& a, const Entry& b) {
        if (a.tier != b.tier)
            return a.tier < b.tier;
        if (a.brain_dist != b.brain_dist)
            return a.brain_dist < b.brain_dist;
        if (a.dist_score_q != b.dist_score_q)
            return a.dist_score_q < b.dist_score_q;
        if (a.raw_dist_q != b.raw_dist_q)
            return a.raw_dist_q < b.raw_dist_q;
        return a.id < b.id;
    });
    return scored[0].id;
}

// ---------------- R4: Per-Player Wild Species Relations ----------------
struct SpeciesEntry {
    uint32_t key[3] = {0, 0, 0};
    int32_t relation = kRelNone;
    uint32_t x = 0;
    uint32_t impressed = 0;
    uint32_t killed = 0;
    bool extinct = false;

    bool operator==(const SpeciesEntry& o) const
    {
        return key[0] == o.key[0] && key[1] == o.key[1] && key[2] == o.key[2] && relation == o.relation && x == o.x &&
               impressed == o.impressed && killed == o.killed && extinct == o.extinct;
    }
};

// Step relation one notch toward aggressive/hostile (TurnAgainst / attack).
// Returns false if already aggressive/hostile (2 or 5).
inline bool step_toward_hostile(int32_t rel, int32_t& out)
{
    switch (rel) {
    case kRelAllied:
        out = kRelFriendly;
        return true;
    case kRelFriendly:
        out = kRelNeutral;
        return true;
    case kRelNeutral:
    case kRelScared:
    case kRelNone:
        out = kRelHostile; // 2 = aggressive / attacks on sight (NOT 1 = scared/flee)
        return true;
    default: // kRelHostile (2) or kRelPredator (5)
        out = rel;
        return false;
    }
}

// Step relation one notch toward allied (SmoothOver). Returns false if already allied (6).
inline bool step_toward_friendly(int32_t rel, int32_t& out)
{
    switch (rel) {
    case kRelHostile:
    case kRelPredator:
    case kRelScared:
    case kRelNone:
        out = kRelNeutral;
        return true;
    case kRelNeutral:
        out = kRelFriendly;
        return true;
    case kRelFriendly:
        out = kRelAllied;
        return true;
    default: // kRelAllied (6)
        out = rel;
        return false;
    }
}

struct ImpressOutcome {
    bool changed = false;
    bool became_allied = false;
    bool award_impress = false; // GD-08: true only on new high-water impress progress before ever allying
    bool award_ally = false;    // GD-08: true only on the first time this player allies this species
};

struct KillOutcome {
    bool changed = false;
    bool became_extinct = false;
    bool blocked_home = false;
};

struct PerPlayerSpeciesTables {
    std::map<uint32_t, SpeciesEntry> by_player[rivals::kMaxPlayers];
    std::set<uint32_t> extinct_species;
    std::map<uint32_t, uint32_t> shared_kills;
    uint32_t home_species[rivals::kMaxPlayers] = {};
    // GD-08 (BUG-1809): one-time Ally & Extinction reward tracking + high-water impress guard against 1-hit reset farming.
    std::set<uint32_t> ever_allied[rivals::kMaxPlayers];
    std::map<uint32_t, uint32_t> max_impressed[rivals::kMaxPlayers];
    std::set<uint32_t> extinct_rewarded;

    void reset()
    {
        for (int i = 0; i < rivals::kMaxPlayers; i++) {
            by_player[i].clear();
            home_species[i] = 0;
            ever_allied[i].clear();
            max_impressed[i].clear();
        }
        extinct_species.clear();
        shared_kills.clear();
        extinct_rewarded.clear();
    }

    void clear_player(uint8_t player)
    {
        if (!rivals::valid_player(player))
            return;
        by_player[player].clear();
        home_species[player] = 0;
        ever_allied[player].clear();
        max_impressed[player].clear();
    }

    size_t player_held_count(uint8_t player) const
    {
        if (!rivals::valid_player(player))
            return 0;
        return by_player[player].size() + ever_allied[player].size() + max_impressed[player].size();
    }

    bool has_ever_allied(uint8_t player, uint32_t species_inst) const
    {
        return rivals::valid_player(player) && species_inst != 0 && ever_allied[player].count(species_inst) != 0;
    }

    bool claim_ally_reward(uint8_t player, uint32_t species_inst)
    {
        if (!rivals::valid_player(player) || species_inst == 0 || is_home_species(species_inst))
            return false;
        return ever_allied[player].insert(species_inst).second;
    }

    bool claim_impress_step(uint8_t player, uint32_t species_inst, uint32_t cur_impressed)
    {
        if (!rivals::valid_player(player) || species_inst == 0 || is_home_species(species_inst))
            return false;
        uint32_t& hi = max_impressed[player][species_inst];
        if (cur_impressed > hi) {
            hi = cur_impressed;
            return true;
        }
        return false;
    }

    bool has_extinct_reward(uint32_t species_inst) const
    {
        return species_inst != 0 && extinct_rewarded.count(species_inst) != 0;
    }

    bool claim_extinct_reward(uint32_t species_inst)
    {
        if (species_inst == 0 || is_home_species(species_inst))
            return false;
        return extinct_rewarded.insert(species_inst).second;
    }

    void set_home_species(uint8_t player, uint32_t species_inst)
    {
        if (rivals::valid_player(player))
            home_species[player] = species_inst;
    }

    bool is_home_species(uint32_t species_inst) const
    {
        if (species_inst == 0)
            return false;
        for (int i = 0; i < rivals::kMaxPlayers; i++)
            if (home_species[i] == species_inst)
                return true;
        return false;
    }

    bool is_extinct(uint32_t species_inst) const { return extinct_species.count(species_inst) != 0; }

    int32_t get_relation(uint8_t player, uint32_t species_inst) const
    {
        if (!rivals::valid_player(player) || species_inst == 0)
            return kRelNone;
        auto it = by_player[player].find(species_inst);
        if (it != by_player[player].end())
            return it->second.relation;
        return extinct_species.count(species_inst) ? kRelPredator : kRelNone;
    }

    SpeciesEntry& ensure_entry(uint8_t player, const uint32_t key[3])
    {
        auto& tbl = by_player[player];
        auto it = tbl.find(key[0]);
        if (it == tbl.end()) {
            SpeciesEntry e{};
            e.key[0] = key[0];
            e.key[1] = key[1];
            e.key[2] = key[2];
            if (extinct_species.count(key[0])) {
                e.extinct = true;
                e.relation = kRelPredator;
            }
            it = tbl.emplace(key[0], e).first;
        } else if (it->second.key[1] == 0 && key[1] != 0) {
            it->second.key[1] = key[1];
            it->second.key[2] = key[2];
        }
        return it->second;
    }

    void mark_extinct(const uint32_t key[3], uint8_t killer = 255, uint32_t ext_need = 0)
    {
        if (key[0] == 0 || is_home_species(key[0]))
            return;
        extinct_species.insert(key[0]);
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            auto& e = ensure_entry((uint8_t)p, key);
            e.extinct = true;
            e.relation = kRelPredator; // Spore native table writes 5 when MakeExtinct fires
        }
        if (rivals::valid_player(killer) && ext_need > 0u) {
            auto& ke = ensure_entry(killer, key);
            if (ke.killed < ext_need)
                ke.killed = ext_need;
        }
    }

    // Sync host's native table entries into player 0.
    // Never infer extinction from r.relation == 5 (predator / egg-eat / baby-kill); only r.extinct propagates extinction.
    void sync_from_host_native(const std::vector<SpeciesEntry>& native)
    {
        for (const auto& r : native) {
            if (r.key[0] == 0 || is_home_species(r.key[0]))
                continue;
            if (r.extinct) {
                mark_extinct(r.key);
                by_player[0][r.key[0]].killed = std::max(by_player[0][r.key[0]].killed, r.killed);
                continue;
            }
            if (extinct_species.count(r.key[0])) {
                auto& e = ensure_entry(0, r.key);
                e.extinct = true;
                e.relation = kRelPredator;
                continue;
            }
            SpeciesEntry copy = r;
            copy.extinct = false;
            by_player[0][r.key[0]] = copy;
        }
    }

    ImpressOutcome record_impress(uint8_t player, const uint32_t key[3], uint32_t ally_need = 3,
                                  uint32_t friendly_need = 2)
    {
        ImpressOutcome out{};
        if (!rivals::valid_player(player) || key[0] == 0 || is_extinct(key[0]) || is_home_species(key[0]))
            return out;
        auto& e = ensure_entry(player, key);
        const bool was_ever_allied = has_ever_allied(player, key[0]);
        int32_t prev = e.relation;
        e.impressed++;
        if (ally_need > 0 && e.impressed >= ally_need)
            e.relation = kRelAllied;
        else if (friendly_need > 0 && e.impressed >= friendly_need &&
                 (e.relation < kRelFriendly || is_hostile_rel(e.relation)))
            e.relation = kRelFriendly;
        else if (e.relation < kRelNeutral || is_hostile_rel(e.relation))
            e.relation = kRelNeutral;
        out.changed = true;
        out.became_allied = (prev != kRelAllied && e.relation == kRelAllied);
        out.award_impress = !was_ever_allied && claim_impress_step(player, key[0], e.impressed);
        out.award_ally = out.became_allied && claim_ally_reward(player, key[0]);
        return out;
    }

    // Lower a player's relation to a wild species on attack (ApplyEvent event == 2).
    // Does not affect other players or mark the species extinct.
    // GD-08 (BUG-1809): unconditionally reset e.impressed to 0 so 1 bite + 1 impress cannot loop Allied.
    bool record_attack(uint8_t player, const uint32_t key[3])
    {
        if (!rivals::valid_player(player) || key[0] == 0 || is_extinct(key[0]) || is_home_species(key[0]))
            return false;
        auto& e = ensure_entry(player, key);
        int32_t nxt = e.relation;
        if (!step_toward_hostile(e.relation, nxt))
            return false;
        e.relation = nxt;
        e.impressed = 0;
        return true;
    }

    KillOutcome record_kill(uint8_t player, const uint32_t key[3], uint32_t extinct_need = 3)
    {
        KillOutcome out{};
        if (!rivals::valid_player(player) || key[0] == 0)
            return out;
        if (is_home_species(key[0])) {
            out.blocked_home = true;
            return out;
        }
        if (is_extinct(key[0]))
            return out;
        auto& e = ensure_entry(player, key);
        e.killed++;
        e.impressed = 0;
        e.relation = kRelHostile; // 2 = aggressive / attacks on sight
        out.changed = true;
        uint32_t& tot = shared_kills[key[0]];
        tot++;
        if (extinct_need > 0 && tot >= extinct_need) {
            mark_extinct(key, player, extinct_need);
            out.became_extinct = true;
        }
        return out;
    }

    bool apply_turn_against(uint8_t rival_id, const uint32_t key[3])
    {
        if (!rivals::valid_player(rival_id) || key[0] == 0 || is_extinct(key[0]) || is_home_species(key[0]))
            return false;
        auto& e = ensure_entry(rival_id, key);
        int32_t nxt = e.relation;
        if (!step_toward_hostile(e.relation, nxt))
            return false;
        e.relation = nxt;
        if (nxt < kRelFriendly || is_hostile_rel(nxt))
            e.impressed = 0;
        return true;
    }

    bool apply_smooth_over(uint8_t actor_id, const uint32_t key[3])
    {
        if (!rivals::valid_player(actor_id) || key[0] == 0 || is_extinct(key[0]) || is_home_species(key[0]))
            return false;
        auto& e = ensure_entry(actor_id, key);
        int32_t nxt = e.relation;
        if (!step_toward_friendly(e.relation, nxt))
            return false;
        e.relation = nxt;
        return true;
    }

    void count_stats(uint8_t player, uint16_t& allies_out, uint16_t& extinct_out) const
    {
        allies_out = 0;
        extinct_out = (uint16_t)std::min<size_t>(extinct_species.size(), 65535);
        if (!rivals::valid_player(player))
            return;
        for (const auto& [inst, e] : by_player[player]) {
            if (!is_home_species(inst) && !is_extinct(inst) && e.relation == kRelAllied)
                allies_out++;
        }
    }

    std::vector<SpeciesEntry> entries_for(uint8_t player) const
    {
        std::vector<SpeciesEntry> out;
        if (!rivals::valid_player(player))
            return out;
        out.reserve(by_player[player].size());
        for (const auto& [inst, e] : by_player[player]) {
            if (out.size() >= kMaxSpeciesRecords)
                break;
            if (!is_home_species(inst)) {
                SpeciesEntry copy = e;
                copy.extinct = is_extinct(inst);
                out.push_back(copy);
            }
        }
        return out;
    }
};

// ---------------- War PvP & R7 Home Nest Protection Policy ----------------
enum class TargetKind : uint8_t {
    WildNpc = 0,
    PlayerAvatar = 1,
    PlayerFamily = 2,
};

inline bool allow_creature_damage(bool rivals_active, bool friendly_fire_setting, uint8_t attacker_player,
                                  uint8_t target_player, TargetKind kind, bool at_war)
{
    if (kind == TargetKind::WildNpc)
        return true;
    // BUG-1711 (CRE-22): disconnected player's preserved nest/family is always protected
    if (attacker_player == kPreservedNestOwner || target_player == kPreservedNestOwner)
        return false;
    if (attacker_player == target_player)
        return false;
    if (!rivals_active) {
        if (kind == TargetKind::PlayerAvatar)
            return friendly_fire_setting;
        // Together mode: own family cannot be hit by own party
        return false;
    }
    // Creature Rivals (GD-02, BUG-1808): PvP and rival family damage are strictly War-gated
    // (ignoring all.friendly_fire, matching Cell/Tribe/Civ Rivals).
    return at_war;
}

inline bool block_extinction(bool rivals_active, bool is_player_home_species)
{
    return rivals_active && is_player_home_species;
}

// GD-29 (BUG-1809): pause home-nest family respawns while any War rival is camping within kNestCampRadiusM.
inline bool should_pause_nest_respawn(float nearest_war_rival_dist_m)
{
    return std::isfinite(nearest_war_rival_dist_m) && nearest_war_rival_dist_m >= 0.0f &&
           nearest_war_rival_dist_m <= kNestCampRadiusM;
}

// Symmetric relationship value between two players' creatures/families in Creature Rivals (GD-02, BUG-1808):
// Same player -> Allied (6); War -> Hostile (2); Allied -> Allied (6); else Neutral (3). Ignores friendly_fire_setting.
inline int32_t resolve_player_pair_relation(uint8_t pa, uint8_t pb, bool at_war, bool allied,
                                            bool /*friendly_fire_setting*/)
{
    if (pa == pb)
        return kRelAllied;
    if (at_war)
        return kRelHostile;
    return allied ? kRelAllied : kRelNeutral;
}

// Partner puppet pass-through / combat-hover filter policy (GD-02, BUG-1808):
// In Creature Rivals: strictly War-gated (ignore friendly_fire_setting). In Together: gated on friendly_fire_setting.
inline bool should_pass_through_puppet(bool rivals_active, bool friendly_fire_setting, bool at_war)
{
    if (rivals_active)
        return !at_war;
    return !friendly_fire_setting;
}

// Creature cursor override decision for PvP targeting symmetry (BUG-1583 / VA-P1-13 / CC-22):
// Spore cursor IDs (SPCreatureInputStrategy.cpp:2912-2986, 3781-3865):
//   7    = Select Target (SetCreatureTarget, when !is_target)
//   0x0A = Packmate Interact (EP1 0x00D30376 checks +0xB58 & 0x100 BEFORE Combat Stance / Throwable!)
//   0x0D = Throw At Target (when holding a throwable rock/ornament/fruit)
//   0x11 = Combat Attack (when is_target && combat_stance)
//   0x1C = Walk
// Returns:
//   0x0D when native returned 0x0A on a War rival packmate while holding a throwable,
//   0x11 (Combat Attack) when combat_stance && is_target && can_hit and native fell back to 0 / 0x1C / 0x10 / 0x0A,
//   7 (Select Target) when combat_stance && !is_target && can_hit and native fell back to 0 / 0x1C / 0x10 / 0x0A,
//   0x1C (Walk) when native cursor tried 0x11 on own/non-hostile target OR 0x0A on a rival's packmate when not attacking,
//   -1 when native cursor should stay unchanged (preserving 0x0A on own packmates and 7 on peaceful/own-family).
inline int evaluate_pvp_cursor_override(bool rivals_active, bool friendly_fire_setting, uint8_t viewer,
                                        uint8_t target_owner, TargetKind kind, bool at_war, bool combat_stance,
                                        int native_cursor, bool is_target = true, bool holding_throwable = false)
{
    if (kind == TargetKind::WildNpc || target_owner == 255 || viewer == 255)
        return -1;
    if (viewer == target_owner) {
        if (native_cursor == 0x11)
            return 0x1C;
        return -1; // Keep 0x0A untouched on viewer's own packmates
    }
    bool can_hit = allow_creature_damage(rivals_active, friendly_fire_setting, viewer, target_owner, kind, at_war);
    if (can_hit) {
        if (native_cursor == 0x0A) {
            if (holding_throwable)
                return 0x0D;
            if (combat_stance)
                return is_target ? 0x11 : 7;
            return 0x1C; // Never show Packmate Interact on a War rival's packmate
        }
        if (combat_stance) {
            if (is_target) {
                if (native_cursor == 0 || native_cursor == 0x1C || native_cursor == 0x10)
                    return 0x11;
            } else {
                if (native_cursor == 0 || native_cursor == 0x1C || native_cursor == 0x10)
                    return 7;
            }
        }
        return -1;
    }
    if (native_cursor == 0x11 || native_cursor == 0x0A)
        return 0x1C; // Block Combat Attack and Packmate Interact on Neutral/Allied/preserved rival packmates
    return -1;
}

// CC-24: Determine whether a wild species cHerd still represents living population that prevents extinction.
// Unloaded distant herds have mbExtinction (+0x190) == 0, mbEnabled (+0x218) == 0, and mHead (+0xF4) > 0 with
// empty materialized mHerd (+0x40..+0x44); live non-eaten/non-hatched eggs (mEggs +0x54..+0x58, state != 3 && != 4)
// also keep a nest alive.
inline bool herd_has_remaining_life(bool extinct, bool enabled, int32_t m_head, int alive_members, int live_eggs)
{
    if (extinct)
        return false;
    if (alive_members > 0 || live_eggs > 0)
        return true;
    return !enabled && m_head > 0;
}

// EARLY-08 (fix BUG-1606 regression): SporeApp CreatureSocialMode (0x00C0E917) returns 4 (recruit into pack)
// for own/allied family members when alive, not already in pack, and pack has room; otherwise 0.
inline int own_family_social_mode(bool alive, bool in_pack, int pack_count, int pack_max)
{
    return (alive && !in_pack && pack_count < pack_max) ? 4 : 0;
}

// EARLY-13: Tracks unacknowledged host -> guest DNA charges so an in-flight kSkProgress packet cannot
// overwrite a host-deducted Influence purchase before kSkChargeDna applies on the guest.
struct PendingDnaCharges {
    struct Entry {
        uint32_t seq = 0;
        float cost = 0.0f;
        double at = 0.0;
    };
    static constexpr double kChargeAckTtlSec = 10.0;

    uint32_t next_seq = 1;
    std::vector<Entry> inflight;

    void clear()
    {
        next_seq = 1;
        inflight.clear();
    }

    size_t size() const { return inflight.size(); }

    void prune_stale(double now)
    {
        for (auto it = inflight.begin(); it != inflight.end();) {
            if (now - it->at > kChargeAckTtlSec)
                it = inflight.erase(it);
            else
                ++it;
        }
    }

    float total_inflight(double now)
    {
        prune_stale(now);
        float sum = 0.0f;
        for (const auto& e : inflight)
            sum += e.cost;
        return sum;
    }

    float effective_dna(float raw_reported_dna, double now)
    {
        if (!std::isfinite(raw_reported_dna) || raw_reported_dna <= 0.0f)
            return 0.0f;
        float rem = raw_reported_dna - total_inflight(now);
        return rem > 0.0f ? rem : 0.0f;
    }

    uint32_t record_charge(float cost, double now)
    {
        prune_stale(now);
        uint32_t seq = next_seq++;
        if (seq == 0)
            seq = next_seq++;
        if (std::isfinite(cost) && cost > 0.0f)
            inflight.push_back({seq, cost, now});
        return seq;
    }

    void ack(uint32_t seq)
    {
        if (seq == 0)
            return;
        for (auto it = inflight.begin(); it != inflight.end();) {
            if (it->seq <= seq)
                it = inflight.erase(it);
            else
                ++it;
        }
    }
};

inline void write_charge_dna(net::Writer& w, float cost, uint32_t seq)
{
    w.f32(std::isfinite(cost) && cost > 0.0f ? cost : 0.0f);
    w.u32(seq);
}

inline bool read_charge_dna(net::Reader& r, float& out_cost, uint32_t& out_seq)
{
    float cost = r.f32();
    if (!r.ok() || !std::isfinite(cost) || cost <= 0.0f || cost > 100000.0f)
        return false;
    uint32_t seq = 0;
    if (r.left() >= 4)
        seq = r.u32();
    if (!r.ok())
        return false;
    out_cost = cost;
    out_seq = seq;
    return true;
}

inline void write_charge_dna_ack(net::Writer& w, uint32_t seq, float post_dna)
{
    w.u32(seq);
    w.f32(std::isfinite(post_dna) && post_dna >= 0.0f ? std::min(post_dna, 1000000.0f) : 0.0f);
}

inline bool read_charge_dna_ack(net::Reader& r, uint32_t& out_seq, float& out_post_dna)
{
    uint32_t seq = r.u32();
    float dna = r.f32();
    if (!r.ok() || seq == 0 || !std::isfinite(dna) || dna < 0.0f || dna > 1000000.0f)
        return false;
    out_seq = seq;
    out_post_dna = dna;
    return true;
}

// Guest pack recruitment policy in Creature Rivals (BUG-1553):
// Evaluates strictly against the guest's own family ownership, own species, and own wild species relation table.
inline bool can_guest_recruit_in_rivals(uint8_t guest_id, uint32_t npc_species_inst, uint8_t npc_family_owner,
                                        uint32_t guest_home_species, bool guest_allied_with_species)
{
    if (!rivals::valid_player(guest_id) || guest_id == 0 || npc_species_inst == 0)
        return false;
    if (npc_family_owner != 255)
        return npc_family_owner == guest_id;
    if (guest_home_species != 0 && npc_species_inst == guest_home_species)
        return true;
    return guest_allied_with_species;
}

// Per-player NPC impressed tracking in Creature Rivals (BUG-1553):
// Prevents one player impressing a wild creature from blocking rival players from impressing it.
// Keyed by (npc_id, object_serial) so NPC ID reuse automatically resets stale entries.
struct PerPlayerImpressed {
    struct Entry {
        uint32_t serial = 0;
        uint8_t mask = 0; // bit (1u << player_id)
    };
    std::map<uint16_t, Entry> entries;

    void clear() { entries.clear(); }

    void forget_npc(uint16_t npc_id) { entries.erase(npc_id); }

    void forget_player(uint8_t player_id)
    {
        if (!rivals::valid_player(player_id))
            return;
        uint8_t bit = (uint8_t)(1u << player_id);
        for (auto it = entries.begin(); it != entries.end();) {
            it->second.mask = (uint8_t)(it->second.mask & ~bit);
            if (it->second.mask == 0)
                it = entries.erase(it);
            else
                ++it;
        }
    }

    bool has(uint8_t player_id, uint16_t npc_id, uint32_t serial) const
    {
        if (!rivals::valid_player(player_id))
            return false;
        auto it = entries.find(npc_id);
        if (it == entries.end() || it->second.serial != serial)
            return false;
        return (it->second.mask & (uint8_t)(1u << player_id)) != 0;
    }

    void mark(uint8_t player_id, uint16_t npc_id, uint32_t serial)
    {
        if (!rivals::valid_player(player_id))
            return;
        auto& e = entries[npc_id];
        if (e.serial != serial) {
            e.serial = serial;
            e.mask = 0;
        }
        e.mask = (uint8_t)(e.mask | (uint8_t)(1u << player_id));
    }
};

// Automatic Creature -> Tribe transition trigger once catch-up and draft have both finished (BUG-1553).
// Waits a short settle window after draft ends so final draft unlock packets land before advancing.
inline bool should_auto_trigger_tribe_transition(bool is_host, bool rivals_active, bool race_finished,
                                                 bool catchup_active, bool draft_active, uint8_t winner,
                                                 bool race_end_handled, bool already_triggered,
                                                 bool cinematic_playing, double ready_since, double now,
                                                 double settle_secs = 2.0)
{
    if (!is_host || !rivals_active || already_triggered || cinematic_playing)
        return false;
    if (!race_end_handled || !race_finished || catchup_active || draft_active || winner == 255)
        return false;
    return ready_since > 0.0 && (now - ready_since) >= settle_secs;
}

// F9 Influence UI wild species list row (mirrors rivals::NpcUiEntry without runtime headers).
struct WildNpcUiRow {
    uint32_t npc_id = 0;
    std::string label;
    bool allied = false;
    bool hostile = false;
    bool can_turn = false;
    bool can_protect = false;
    bool can_smooth = false;
};

// Human-readable F9 Creature Rivals player nest status row (BUG-1583: no raw coordinates or hex sp= ids).
inline std::string format_player_nest_row(const std::string& player_name, bool is_me, const std::string& species_name,
                                          float dist_meters, int brain_level, bool russian)
{
    std::string out = "  ";
    out += player_name.empty() ? (russian ? "Игрок" : "Player") : player_name;
    if (is_me)
        out += russian ? " (вы)" : " (you)";
    out += ": ";
    if (!species_name.empty()) {
        out += species_name;
        out += " - ";
    }
    char buf[96];
    if (is_me) {
        if (brain_level >= 0) {
            snprintf(buf, sizeof buf, russian ? "Ваше гнездо, Мозг %d/%d" : "Your nest, Brain %d/%d",
                     std::clamp(brain_level, 0, kMaxBrainLevel), kMaxBrainLevel);
        } else {
            snprintf(buf, sizeof buf, "%s", russian ? "Ваше гнездо" : "Your nest");
        }
    } else {
        int dm = std::isfinite(dist_meters) && dist_meters >= 0.0f ? (int)std::lround(dist_meters) : -1;
        if (dm >= 0 && brain_level >= 0) {
            snprintf(buf, sizeof buf, russian ? "%d м, Мозг %d/%d" : "%d m, Brain %d/%d", dm,
                     std::clamp(brain_level, 0, kMaxBrainLevel), kMaxBrainLevel);
        } else if (dm >= 0) {
            snprintf(buf, sizeof buf, russian ? "%d м" : "%d m", dm);
        } else if (brain_level >= 0) {
            snprintf(buf, sizeof buf, russian ? "Мозг %d/%d" : "Brain %d/%d",
                     std::clamp(brain_level, 0, kMaxBrainLevel), kMaxBrainLevel);
        } else {
            snprintf(buf, sizeof buf, "%s", russian ? "Гнездо" : "Nest");
        }
    }
    out += buf;
    return out;
}

inline std::vector<WildNpcUiRow> build_wild_npc_ui_list(const PerPlayerSpeciesTables& tables, uint8_t viewer,
                                                        const std::vector<uint32_t>& discovered_species,
                                                        const std::map<uint32_t, std::string>* names = nullptr,
                                                        bool russian = false)
{
    std::vector<WildNpcUiRow> out;
    if (!rivals::valid_player(viewer))
        return out;
    std::set<uint32_t> ids;
    for (uint32_t sp : discovered_species)
        if (sp != 0)
            ids.insert(sp);
    for (int p = 0; p < rivals::kMaxPlayers; p++)
        for (const auto& [inst, e] : tables.by_player[p])
            if (inst != 0)
                ids.insert(inst);

    out.reserve(ids.size());
    unsigned fallback_idx = 0;
    for (uint32_t inst : ids) {
        if (tables.is_home_species(inst) || tables.is_extinct(inst))
            continue;
        int32_t rel = tables.get_relation(viewer, inst);
        bool allied = is_allied_rel(rel);
        bool hostile = is_hostile_rel(rel);
        WildNpcUiRow row{};
        row.npc_id = inst;
        if (names) {
            if (auto it = names->find(inst); it != names->end() && !it->second.empty())
                row.label = it->second;
        }
        if (row.label.empty()) {
            fallback_idx++;
            char buf[48];
            snprintf(buf, sizeof buf, russian ? "Дикий вид #%u" : "Wild species #%u", fallback_idx);
            row.label = buf;
        }
        row.allied = allied;
        row.hostile = hostile;
        row.can_turn = true; // !extinct
        row.can_protect = allied;
        row.can_smooth = hostile;
        out.push_back(std::move(row));
    }
    return out;
}

inline bool reached_tribe_threshold(int brain_level)
{
    return brain_level >= kMaxBrainLevel;
}

// ---------------- R6: Creature Part Draft Builder ----------------
using PartKey = std::pair<uint32_t, uint32_t>;

// GD-53 (BUG-1809): portable part metadata (parsed from rigblock prop via partprops::parse) for readable Draft labels.
struct PartLabelMeta {
    std::vector<uint32_t> roles; // 0xB00F0FXX role ids
    int cost = -1;               // 0x02166464 DNA cost (10/25/75/150/250)
    int max_ability = 0;         // highest 0x??C3E5XX ability level (1..5)
};

inline int infer_part_tier(int max_ability, int cost)
{
    if (max_ability >= 1 && max_ability <= 5)
        return max_ability;
    if (cost <= 0)
        return 0;
    if (cost <= 15)
        return 1;
    if (cost <= 40)
        return 2;
    if (cost <= 100)
        return 3;
    if (cost <= 175)
        return 4;
    return 5;
}

inline const char* part_role_category(const std::vector<uint32_t>& roles, bool ru)
{
    auto has = [&](uint32_t r) {
        return std::find(roles.begin(), roles.end(), r) != roles.end();
    };
    if (has(0xB00F0FECu))
        return ru ? "Рот" : "Mouth";
    if (has(0xB00F0FE9u))
        return ru ? "Глаз" : "Eye";
    if (has(0xB00F0FE2u))
        return ru ? "Кисть" : "Hand";
    if (has(0xB00F0FEFu))
        return ru ? "Стопа" : "Foot";
    if (has(0xB00F0FDFu))
        return ru ? "Конечность" : "Limb";
    if (has(0xB00F0FE5u))
        return ru ? "Ухо" : "Ear";
    if (has(0xB00F0FF4u))
        return ru ? "Рог" : "Horn";
    if (has(0xB00F0FF7u))
        return ru ? "Ударный шип" : "Weapon";
    if (has(0xB00F0FF2u))
        return ru ? "Шип" : "Spike";
    return ru ? "Деталь" : "Detail";
}

inline std::string format_creature_part_label(PartKey key, const PartLabelMeta* meta, bool ru)
{
    char buf[96];
    if (meta) {
        const char* cat = part_role_category(meta->roles, ru);
        int tier = infer_part_tier(meta->max_ability, meta->cost);
        if (tier > 0 && meta->cost > 0) {
            snprintf(buf, sizeof buf, ru ? "%s (ур. %d, %d ДНК)" : "%s (Tier %d, %d DNA)", cat, tier, meta->cost);
            return buf;
        }
        if (tier > 0) {
            snprintf(buf, sizeof buf, ru ? "%s (ур. %d)" : "%s (Tier %d)", cat, tier);
            return buf;
        }
        if (meta->cost > 0) {
            snprintf(buf, sizeof buf, ru ? "%s (%d ДНК)" : "%s (%d DNA)", cat, meta->cost);
            return buf;
        }
        return cat;
    }
    snprintf(buf, sizeof buf, ru ? "Деталь %04X" : "Detail %04X", (unsigned)(key.first & 0xFFFFu));
    return buf;
}

// GD-53 (BUG-1809): build Creature Draft items using readable category/tier labels and strictly excluding
// parts already owned by all eligible pickers (`all_pickers_owned`; if null, `shared_baseline` is excluded).
// Parts missing from EVERY picker (`!shared_baseline.count(k)`) are prioritized ahead of partially-owned parts.
inline void build_creature_draft_items(const std::vector<PartKey>& winner_parts,
                                       const std::set<PartKey>& shared_baseline,
                                       std::vector<rivals::Draft::Item>& out_items,
                                       std::vector<PartKey>& out_keys,
                                       const std::map<PartKey, PartLabelMeta>* meta = nullptr,
                                       bool ru = false,
                                       const std::set<PartKey>* all_pickers_owned = nullptr)
{
    out_items.clear();
    out_keys.clear();
    const std::set<PartKey>& excluded = all_pickers_owned ? *all_pickers_owned : shared_baseline;
    std::vector<PartKey> sorted = winner_parts;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    // Priority 1: parts no picker owns yet; Priority 2: parts at least one picker lacks (never parts all pickers own).
    std::vector<PartKey> picked;
    for (const auto& k : sorted) {
        if (k.first == 0 && k.second == 0)
            continue;
        if (excluded.count(k))
            continue;
        if (!shared_baseline.count(k)) {
            picked.push_back(k);
            if ((int)picked.size() >= rivals::kMaxDraftItems)
                break;
        }
    }
    if ((int)picked.size() < rivals::kMaxDraftItems && all_pickers_owned) {
        for (const auto& k : sorted) {
            if (k.first == 0 && k.second == 0)
                continue;
            if (excluded.count(k) || !shared_baseline.count(k))
                continue;
            picked.push_back(k);
            if ((int)picked.size() >= rivals::kMaxDraftItems)
                break;
        }
    }
    std::map<std::string, int> label_seen;
    for (size_t i = 0; i < picked.size(); i++) {
        const PartLabelMeta* pm = nullptr;
        if (meta) {
            auto it = meta->find(picked[i]);
            if (it != meta->end())
                pm = &it->second;
        }
        std::string lbl = format_creature_part_label(picked[i], pm, ru);
        int& cnt = label_seen[lbl];
        cnt++;
        if (cnt > 1)
            lbl += " #" + std::to_string(cnt);
        rivals::Draft::Item it{};
        it.id = (uint32_t)(i + 1);
        it.kind = 1; // Creature part
        it.label = std::move(lbl);
        out_items.push_back(std::move(it));
        out_keys.push_back(picked[i]);
    }
}

// ---------------- Wire Payloads (MSG_RIVALS_FACTION, Stage::Creature) ----------------
struct AssignEntry {
    uint8_t player_id = 0;
    float nest_x = 0, nest_y = 0, nest_z = 0;
    uint32_t species_key[3] = {0, 0, 0};
    uint8_t flags = 0; // bit 0 = assigned, bit 1 = species swapped
};

inline void write_assign(net::Writer& w, const std::vector<AssignEntry>& entries)
{
    uint8_t n = (uint8_t)std::min<size_t>(entries.size(), rivals::kMaxPlayers);
    w.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        const auto& e = entries[i];
        w.u8(e.player_id);
        w.f32(e.nest_x);
        w.f32(e.nest_y);
        w.f32(e.nest_z);
        w.u32(e.species_key[0]);
        w.u32(e.species_key[1]);
        w.u32(e.species_key[2]);
        w.u8(e.flags);
    }
}

inline bool read_assign(net::Reader& r, std::vector<AssignEntry>& out)
{
    out.clear();
    uint8_t n = r.u8();
    if (!r.ok() || n > rivals::kMaxPlayers)
        return false;
    for (uint8_t i = 0; i < n; i++) {
        AssignEntry e{};
        e.player_id = r.u8();
        e.nest_x = r.f32();
        e.nest_y = r.f32();
        e.nest_z = r.f32();
        e.species_key[0] = r.u32();
        e.species_key[1] = r.u32();
        e.species_key[2] = r.u32();
        e.flags = r.u8();
        if (!r.ok() || !rivals::valid_player(e.player_id) || !finite3(e.nest_x, e.nest_y, e.nest_z))
            return false;
        out.push_back(e);
    }
    return true;
}

inline void write_npc_rels(net::Writer& w, const std::vector<SpeciesEntry>& entries)
{
    uint16_t n = (uint16_t)std::min<size_t>(entries.size(), kMaxSpeciesRecords);
    w.u16(n);
    for (uint16_t i = 0; i < n; i++) {
        const auto& e = entries[i];
        w.u32(e.key[0]);
        w.u32(e.key[1]);
        w.u32(e.key[2]);
        w.u32((uint32_t)e.relation);
        w.u32(e.x);
        w.u32(e.impressed);
        w.u32(e.killed);
    }
    // Optional trailing per-entry flags (bit 0 = extinct; older readers ignore trailer).
    for (uint16_t i = 0; i < n; i++)
        w.u8(entries[i].extinct ? 1u : 0u);
}

inline bool read_npc_rels(net::Reader& r, std::vector<SpeciesEntry>& out)
{
    out.clear();
    uint16_t n = r.u16();
    if (!r.ok() || n > kMaxSpeciesRecords)
        return false;
    out.reserve(n);
    for (uint16_t i = 0; i < n; i++) {
        SpeciesEntry e{};
        e.key[0] = r.u32();
        e.key[1] = r.u32();
        e.key[2] = r.u32();
        e.relation = (int32_t)r.u32();
        e.x = r.u32();
        e.impressed = r.u32();
        e.killed = r.u32();
        if (!r.ok())
            return false;
        out.push_back(e);
    }
    if (n > 0 && r.left() >= n) {
        for (uint16_t i = 0; i < n; i++) {
            uint8_t fl = r.u8();
            if (!r.ok())
                return false;
            out[i].extinct = (fl & 1u) != 0;
        }
    }
    return true;
}

struct ProgressMsg {
    uint8_t brain_level = 0;
    float dna = 0;
    float evo_bar = 0;
    uint16_t parts_total = 0;
    std::vector<PartKey> parts;
};

inline void write_progress(net::Writer& w, const ProgressMsg& m)
{
    w.u8(m.brain_level);
    w.f32(m.dna);
    w.f32(m.evo_bar);
    w.u16(m.parts_total);
    uint8_t n = (uint8_t)std::min<size_t>(m.parts.size(), kMaxReportedParts);
    w.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        w.u32(m.parts[i].first);
        w.u32(m.parts[i].second);
    }
}

inline bool read_progress(net::Reader& r, ProgressMsg& out)
{
    out = ProgressMsg{};
    out.brain_level = r.u8();
    out.dna = r.f32();
    out.evo_bar = r.f32();
    out.parts_total = r.u16();
    uint8_t n = r.u8();
    if (!r.ok() || (size_t)n > kMaxReportedParts || out.brain_level > 10 ||
        !std::isfinite(out.dna) || out.dna < 0.0f || out.dna > 1e7f ||
        !std::isfinite(out.evo_bar) || out.evo_bar < -1e7f || out.evo_bar > 1e7f)
        return false;
    out.parts.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
        uint32_t lo = r.u32(), hi = r.u32();
        if (!r.ok())
            return false;
        out.parts.push_back({lo, hi});
    }
    return true;
}

struct DraftApplyMsg {
    uint8_t op = 0;
    uint32_t lo = 0;
    uint32_t hi = 0;
    int32_t amount = 0;
};

inline void write_draft_apply(net::Writer& w, const DraftApplyMsg& m)
{
    w.u8(m.op);
    w.u32(m.lo);
    w.u32(m.hi);
    w.u32((uint32_t)m.amount);
}

inline bool read_draft_apply(net::Reader& r, DraftApplyMsg& out)
{
    out.op = r.u8();
    out.lo = r.u32();
    out.hi = r.u32();
    out.amount = (int32_t)r.u32();
    return r.ok() && (out.op == kDraftOpUnlockPart || out.op == kDraftOpPayoutDna);
}

struct PvpHitMsg {
    uint8_t victim_player = 0;
    uint8_t attacker_player = 0;
    float damage = 0;
    int32_t dmg_type = 2;
};

inline void write_pvp_hit(net::Writer& w, const PvpHitMsg& m)
{
    w.u8(m.victim_player);
    w.u8(m.attacker_player);
    w.f32(m.damage);
    w.u32((uint32_t)m.dmg_type);
}

inline bool read_pvp_hit(net::Reader& r, PvpHitMsg& out)
{
    out.victim_player = r.u8();
    out.attacker_player = r.u8();
    out.damage = r.f32();
    out.dmg_type = (int32_t)r.u32();
    return r.ok() && rivals::valid_player(out.victim_player) && rivals::valid_player(out.attacker_player) &&
           std::isfinite(out.damage) && out.damage > 0.0f && out.damage <= 1000.0f;
}

// ---------------- Rivals Drama Isolation Policy (WP-081-5, BUG-1566) ----------------
enum class DramaAction : uint8_t {
    Allow = 0,        // keep normal Together / vanilla Drama Manager handling
    BlockRelay = 1,   // host: run locally only (no K_DRAMA relay); guest: drop incoming K_DRAMA
    BlockEvent = 2,   // refuse starting the event (guest duplicate local flock, Tribe Rivals raid)
    IsolateFlock = 3, // host: spawn Summon Flock for rival guest puppet, then detach from host's pack
};

struct DramaQuery {
    bool fix_enabled = false;         // COOP_FIX("rivals.drama_isolate", "BUG-1566")
    bool creature_rivals = false;     // creature_rivals::active()
    bool tribe_rivals = false;        // tribe_rivals::active()
    bool is_host = false;
    bool is_guest = false;
    unsigned kind = 99;               // cDramaManager event kind (0..8)
    bool is_relay_rx = false;         // guest handling K_DRAMA from host (drama::from_host)
    bool is_summon_for_guest = false; // host handling K_FLOCK for a guest puppet (drama::summon_for)
};

// Pure decision table for Rivals Drama Manager isolation:
//  - Creature Rivals:
//    * Host summon_for(guest_puppet) -> IsolateFlock (spawn flock for guest puppet, detach from host's pack)
//    * Guest local kind 8 (summon) -> BlockEvent (host runs isolated flock via K_FLOCK; avoid AI-less duplicate)
//    * Host own kind 8 (summon) -> Allow (host's own Summon Flock stays for host's own pack)
//    * Kind 3 (meteor) & kind 5 (rain) -> BlockRelay on host TX and guest RX (host-centered events
//      must not broadcast onto rival guests at distant nests)
//  - Tribe Rivals:
//    * Kind 7 (creature_attack) -> BlockEvent (host-centric wild animal village raids must not
//      unfairly target a rival player's converted NPC village)
//    * Kind 0 (food_raid) on Guest -> BlockEvent (host owns symmetric Tribe Rivals food raids)
//  - Together mode or fix disabled -> Allow (vanilla/Together behavior unchanged).
inline DramaAction evaluate_rivals_drama(const DramaQuery& q)
{
    if (!q.fix_enabled || (!q.creature_rivals && !q.tribe_rivals))
        return DramaAction::Allow;
    if (q.creature_rivals) {
        if (q.is_summon_for_guest)
            return DramaAction::IsolateFlock;
        if (q.kind == 8 && q.is_guest)
            return DramaAction::BlockEvent;
        if (q.kind == 3 || q.kind == 5) {
            if (q.is_relay_rx || q.is_host)
                return DramaAction::BlockRelay;
        }
    }
    if (q.tribe_rivals && (q.kind == 7 || (q.kind == 0 && q.is_guest)))
        return DramaAction::BlockEvent;
    return DramaAction::Allow;
}

// ---------------- Rivals Post-Editor World Share Skip Policy (WP-081-5, BUG-1566) ----------------
struct EditorShareQuery {
    bool fix_enabled = false;           // COOP_FIX("rivals.editor_no_reload", "BUG-1566")
    bool rivals_active = false;         // creature_rivals::active() or cellsync::rivals_active()
    bool is_manual_share = false;       // tag == 0 (coop.share / UI share_all / test queue)
    bool same_stage_editor = false;     // host returned from same-stage editor within return window
    bool is_stage_transition = false;   // stage changed (Cell->Creature, Creature->Tribe, etc.)
    bool world_changed = false;         // planet / save CRC changed from pre-editor world
    bool peer_already_in_world = false; // peer already received a share in this stage & world (same join_serial)
    bool peer_needs_recovery = false;   // peer is not active in this stage (e.g. left to menu / other stage)
};

// Decide whether to skip a host -> guest MSG_WORLD save/share after a host same-stage editor visit in Rivals.
// Never skips manual shares, first-join shares, stage transitions, planet switches, or menu recovery shares.
inline bool should_skip_editor_world_share(const EditorShareQuery& q)
{
    if (!q.fix_enabled || !q.rivals_active)
        return false;
    if (q.is_manual_share || q.is_stage_transition || q.world_changed)
        return false;
    if (!q.same_stage_editor)
        return false;
    if (!q.peer_already_in_world || q.peer_needs_recovery)
        return false;
    return true;
}

// ---------------- Starter Species Guard Policy (BUG-1583 / BUG-1630) ----------------
// Never overwrite an explicitly chosen creation (F9 / coop.creations choose), and never overwrite a normal
// low-HP starting creature (total_hp <= 16, bonus_hp <= 6) solely for a high combat ability level.
inline bool should_replace_rivals_starter(bool explicit_choice, float total_hp, float bonus_hp,
                                          bool is_known_outfit, bool has_outfitter_parts, bool core_flagged)
{
    if (explicit_choice || !core_flagged)
        return false;
    if (!is_known_outfit && !has_outfitter_parts && total_hp <= 16.0f && bonus_hp <= 6.0f)
        return false;
    return true;
}

// BUG-1711 (CRE-23): Spore's BrainScaleFactor (0x00C0B5A0, table at 0x0150C8E4: 1.0..1.5 by brain level 0..6).
// When Creature_ComputeScale runs on a rival family member with PlayerSpecies overridden, Spore multiplies by
// Host's avatar brain level scale; rescale by guest_brain / host_brain so rival families match Guest's brain level.
inline float brain_scale_factor(int brain_level)
{
    static constexpr float kTable[7] = {1.0f, 1.1f, 1.2f, 1.3f, 1.4f, 1.5f, 1.5f};
    return kTable[std::clamp(brain_level, 0, 6)];
}

inline float rescale_rival_family_scale(float scale, int guest_brain, int host_brain)
{
    if (!std::isfinite(scale) || scale <= 0.f)
        return scale;
    float hf = brain_scale_factor(host_brain);
    float gf = brain_scale_factor(guest_brain);
    if (!(hf > 0.f))
        return scale;
    return scale * (gf / hf);
}

// P0-09: cSPCreatureBase::IsAlliedWith (EP1 0x00C0EA30) override in Creature Rivals.
// Returns true (force IsAlliedWith -> 0) whenever two player-owned creatures (avatars, recruited
// pack members, or home families) belong to different players allowed to damage each other (at War,
// neither in a disconnected player's preserved nest).
inline bool should_force_not_allied(bool rivals_active, uint8_t owner_a, uint8_t owner_b, bool at_war)
{
    if (!rivals_active || owner_a == 255 || owner_b == 255 || owner_a == owner_b)
        return false;
    return allow_creature_damage(true, false, owner_a, owner_b, TargetKind::PlayerFamily, at_war);
}

// P0-10: Payload layout for Timeline show message 0x05120262.
// Verified in EP1 FUN_00e015f0 (0x00E01617): reads *(uint32_t*)(msg + 0x08) == 1 for stage-end
// consequence reveal & Tribal Stage advance (0 opens read-only History Timeline), and +0x10 as value.
struct TimelineAdvanceMsg {
    uint32_t vtable = 0;   // +0x00
    uint32_t refcount = 0; // +0x04
    uint32_t show_end = 1; // +0x08
    uint32_t pad0c = 0;    // +0x0C
    uint32_t value = 0;    // +0x10
};
static_assert(sizeof(TimelineAdvanceMsg) == 0x14, "TimelineAdvanceMsg size mismatch");

inline TimelineAdvanceMsg make_timeline_advance_msg(bool stage_end_advance = true, uint32_t val = 0)
{
    return TimelineAdvanceMsg{0u, 0u, stage_end_advance ? 1u : 0u, 0u, val};
}

// BUG-2248: Mate NestHerdFor routing for Guests across both Rivals and Together (own-species Guest
// during pending migration). Returns Native for non-mate callers so migration/minimap stay native.
enum class MateNestRoute : uint8_t { Native = 0, RivalOwnNest = 1, TogetherAvatarHerd = 2 };

inline MateNestRoute select_mate_nest_route(bool rivals_active, bool rivals_mate_fix, bool together_own_mate_fix,
                                            bool is_guest, bool is_mate_caller, bool plays_own_creature,
                                            bool av_herd_has_nest, bool native_has_nest, float dist_to_av_nest,
                                            float dist_to_native_nest)
{
    if (!is_guest)
        return MateNestRoute::Native;
    if (rivals_active)
        return (rivals_mate_fix && is_mate_caller) ? MateNestRoute::RivalOwnNest : MateNestRoute::Native;
    if (!together_own_mate_fix || !is_mate_caller || !plays_own_creature || !av_herd_has_nest)
        return MateNestRoute::Native;
    if (!native_has_nest)
        return MateNestRoute::TogetherAvatarHerd;
    if (std::isfinite(dist_to_av_nest) && std::isfinite(dist_to_native_nest) &&
        dist_to_av_nest < dist_to_native_nest)
        return MateNestRoute::TogetherAvatarHerd;
    return MateNestRoute::Native;
}

} // namespace creature_rivals_logic
