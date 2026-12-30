// Portable Civilization Rivals mode logic (WP-R5 of 0.8.0, BUG-1549, docs/11-rivals.md 11.3.4, 11.4-11.9).
// No Windows or SporeKit dependencies so Linux ASan/UBSan unit tests cover every rule and codec.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "i18n.h"
#include "net/buffer.h"
#include "rivals_logic.h"

namespace civ_rivals_logic {

constexpr int kMaxPlayers = rivals::kMaxPlayers;
constexpr float kCapitalMatchRadius = 35.0f;       // position match radius for a player's capital city
constexpr float kCapitalSwProtectRadius = 155.0f;  // targeted superweapon exclusion radius around any rival capital (covers 150m+ SW AoE)
constexpr float kNpcRelMin = -10.0f;
constexpr float kNpcRelMax = 10.0f;
constexpr float kNpcRelStep = 2.5f;                // TurnAgainst (-2.5) and SmoothOver (+2.5) shift
constexpr float kNpcAllyThreshold = 3.0f;          // relation score counted as allied NPC nation
constexpr float kNpcHostileThreshold = -1.5f;      // relation score counted as hostile/annoyed NPC nation
constexpr float kNativeSyncEps = 0.05f;            // minimum native cRelationshipManager delta treated as a real change
constexpr float kDiplomacyImproveMinDelta = 1.0f;  // minimum positive native delta to earn real-diplomacy influence
constexpr float kStartingWealthFloor = 3000.0f;    // minimum starting wealth for a taken-over NPC nation
constexpr float kMaxGiftAmount = 500000.0f;
constexpr int32_t kCivMoneyPerInfluenceUnit = 10;  // 50 base price -> 500 Sporebucks
constexpr int32_t kCivDraftPayoutScale = 10;       // Tribe->Civ draft pick: 100 -> 1000, 150 -> 1500, 200 -> 2000
constexpr int32_t kTradeInfluenceGain = 5;
constexpr int32_t kCaptureInfluenceGain = 5;
constexpr int32_t kDiplomacyImproveInfluenceGain = 5;
constexpr int32_t kDiplomacyAllyInfluenceGain = 10;
constexpr uint16_t kMinSpaceHandoffCities = 1;
constexpr uint16_t kMaxSpaceHandoffCities = 3;     // docs/11-rivals.md 11.3.5: Space homeworld city cap (1..3)

enum class GiftKind : uint8_t {
    Money = 1,
    Spice = 2,
};

enum class CombatGate : uint8_t {
    Pass = 0,  // not a cross-player interaction (NPC or self)
    Allow = 1, // players at War: damage/attack allowed
    Block = 2, // Neutral/Allied players or capital superweapon protection: block
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline float dist3(const Vec3& a, const Vec3& b)
{
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// ---------------- R2: Base distance nation selection ----------------
struct BaseCandidate {
    uint32_t pol_id = 0;
    Vec3 cap_pos{};
    int city_count = 0;
    int building_slots = 0; // cCity building layout slot count (+0x43C, stride 0x18)
    bool is_small = false;  // cCity +0x519 (mbSmallCity): true = small city (fewer plots / lower cap)
    bool is_coastal = false; // cCity +0x32C harbor Vec3 non-zero (can build ships, BUG-1690)
    int8_t native_spec = -1; // cCity +0x540 native specialty (0=Mil, 1=Rel, 2=Eco, -1=unknown; BUG-2031)
};

// Filters candidates down to the best city-quality tier (!is_small -> is_coastal -> top building_slots tier)
// so guests never get forced into tiny landlocked NPC towns when large coastal cities exist (BUG-1581/BUG-1690).
inline std::vector<BaseCandidate> filter_best_capital_tier(const std::vector<BaseCandidate>& candidates,
                                                           const std::vector<uint32_t>& already_taken = {},
                                                           bool prefer_large = true)
{
    std::vector<BaseCandidate> pool;
    bool has_large = false;
    for (const auto& c : candidates) {
        if (!c.pol_id || c.city_count <= 0)
            continue;
        if (std::find(already_taken.begin(), already_taken.end(), c.pol_id) != already_taken.end())
            continue;
        pool.push_back(c);
        if (!c.is_small)
            has_large = true;
    }
    if (pool.empty() || !prefer_large)
        return pool;
    if (has_large) {
        std::vector<BaseCandidate> large_only;
        for (const auto& r : pool)
            if (!r.is_small)
                large_only.push_back(r);
        if (!large_only.empty())
            pool = std::move(large_only);
    }
    bool has_coastal = false;
    for (const auto& r : pool)
        if (r.is_coastal) {
            has_coastal = true;
            break;
        }
    if (has_coastal) {
        std::vector<BaseCandidate> coastal_only;
        for (const auto& r : pool)
            if (r.is_coastal)
                coastal_only.push_back(r);
        if (!coastal_only.empty())
            pool = std::move(coastal_only);
    }
    int pool_max = 0;
    int pool_min = 0x7fffffff;
    for (const auto& r : pool) {
        if (r.building_slots > pool_max)
            pool_max = r.building_slots;
        if (r.building_slots < pool_min)
            pool_min = r.building_slots;
    }
    if (pool_max > 0 && pool_max - pool_min >= 3) {
        std::vector<BaseCandidate> top_tier;
        for (const auto& r : pool)
            if (r.building_slots >= pool_max - 2)
                top_tier.push_back(r);
        if (!top_tier.empty())
            pool = std::move(top_tier);
    }
    return pool;
}

// Strict weak ordering distance key (quantized to integer millimeters so nearly-equal candidates
// never form an intransitive comparator cycle in std::sort across input permutations).
inline int64_t dist_key_mm(float d)
{
    if (!std::isfinite(d))
        return 0x7FFFFFFFFFFFFFFFLL;
    double c = std::clamp<double>((double)d, -1e12, 1e12);
    return (int64_t)std::llround(c * 1000.0);
}

// Picks a free NPC civilization matching `dist` (Near / Middle / Far) from `host_cap`.
// When `prefer_large` is true (BUG-1581/BUG-1690), prefers non-small, coastal, larger-slot cities so guests are
// not stuck in a tiny landlocked city when full-sized coastal cities exist. When `preferred_spec` is 0..2
// (BUG-2031), uses matching native specialty only as a tiebreaker inside the chosen distance band so specialty
// never overrides BaseDistance. Returns 0 if no free candidate exists.
inline uint32_t select_base_nation(const Vec3& host_cap, const std::vector<BaseCandidate>& candidates,
                                   rivals::BaseDistance dist, const std::vector<uint32_t>& already_taken = {},
                                   bool prefer_large = true, int preferred_spec = -1)
{
    struct Ranked {
        uint32_t pol_id;
        float d;
        int64_t dq;
        int8_t native_spec;
    };
    std::vector<BaseCandidate> filtered = filter_best_capital_tier(candidates, already_taken, prefer_large);
    if (filtered.empty())
        return 0;
    std::vector<Ranked> pool;
    pool.reserve(filtered.size());
    for (const auto& c : filtered) {
        float d = dist3(host_cap, c.cap_pos);
        pool.push_back({c.pol_id, d, dist_key_mm(d), c.native_spec});
    }
    std::sort(pool.begin(), pool.end(), [](const Ranked& a, const Ranked& b) {
        if (a.dq != b.dq)
            return a.dq < b.dq;
        return a.pol_id < b.pol_id;
    });
    size_t idx = 0;
    if (dist == rivals::BaseDistance::Near)
        idx = 0;
    else if (dist == rivals::BaseDistance::Far)
        idx = pool.size() - 1;
    else
        idx = pool.size() / 2;
    if (preferred_spec >= 0 && preferred_spec <= 2 && pool[idx].native_spec != preferred_spec && pool.size() > 1) {
        float span = std::max(0.0f, pool.back().d - pool.front().d);
        float band = std::max(40.0f, span * 0.15f);
        float target_d = pool[idx].d;
        size_t best_idx = idx;
        int64_t best_diff_q = dist_key_mm(band + 1.0f);
        for (size_t i = 0; i < pool.size(); i++) {
            if (pool[i].native_spec != preferred_spec)
                continue;
            float diff = std::fabs(pool[i].d - target_d);
            int64_t diff_q = dist_key_mm(diff);
            if (diff <= band && (diff_q < best_diff_q ||
                                 (diff_q == best_diff_q &&
                                  ((dist == rivals::BaseDistance::Far && pool[i].dq > pool[best_idx].dq) ||
                                   (dist == rivals::BaseDistance::Near && pool[i].dq < pool[best_idx].dq))))) {
                best_diff_q = diff_q;
                best_idx = i;
            }
        }
        idx = best_idx;
    }
    return pool[idx].pol_id;
}

// ---------------- BUG-1581: Persisted player_key -> nation memory across disconnect/reconnect ----------------
struct SavedNation {
    uint32_t pol_id = 0;
    Vec3 cap_pos{};
    int8_t cap_specialty = -1;
    bool starting_specialty_picked = false; // GD-37: one-time starting specialty pick persisted across rejoin/reload
    bool spec_pick_locked = false;          // BUG-2031: persisted lock once starting specialty window closes
};

struct NationMemory {
    std::map<std::string, SavedNation> by_key;

    void clear() { by_key.clear(); }

    void remember(const std::string& key, uint32_t pol_id, const Vec3& cap_pos, int8_t cap_specialty,
                  bool spec_picked = false, bool spec_locked = false)
    {
        if (key.empty() || !pol_id)
            return;
        bool picked = spec_picked;
        bool locked = spec_locked || spec_picked;
        if (auto it = by_key.find(key); it != by_key.end()) {
            if (it->second.starting_specialty_picked)
                picked = true;
            if (it->second.spec_pick_locked)
                locked = true;
        }
        by_key[key] = {pol_id, cap_pos, cap_specialty, picked, locked};
    }

    bool specialty_picked(const std::string& key) const
    {
        auto it = by_key.find(key);
        return it != by_key.end() && it->second.starting_specialty_picked;
    }

    bool specialty_locked(const std::string& key) const
    {
        auto it = by_key.find(key);
        return it != by_key.end() && (it->second.spec_pick_locked || it->second.starting_specialty_picked);
    }

    bool has(const std::string& key) const { return !key.empty() && by_key.count(key) != 0; }

    // Finds the player's original nation among live non-host candidates (first by exact pol_id,
    // then by capital position within kCapitalMatchRadius if pol_id changed after reload).
    uint32_t find_reclaim(const std::string& key, const std::vector<BaseCandidate>& live_civs,
                          const std::vector<uint32_t>& active_taken) const
    {
        if (key.empty())
            return 0;
        auto it = by_key.find(key);
        if (it == by_key.end() || !it->second.pol_id)
            return 0;
        const SavedNation& sv = it->second;
        auto is_taken = [&](uint32_t pol) {
            return std::find(active_taken.begin(), active_taken.end(), pol) != active_taken.end();
        };
        for (const auto& c : live_civs) {
            if (c.pol_id == sv.pol_id && c.city_count > 0 && !is_taken(c.pol_id))
                return c.pol_id;
        }
        // An absent saved position can identify the first city only by exact political ID.
        if (sv.cap_pos.x == 0 && sv.cap_pos.y == 0 && sv.cap_pos.z == 0)
            return 0;
        // Fallback: position match (e.g. after a save/reload)
        uint32_t best_pol = 0;
        float best_d = kCapitalMatchRadius;
        for (const auto& c : live_civs) {
            if (!c.pol_id || c.city_count <= 0 || is_taken(c.pol_id) || is_reserved_for_other(c.pol_id, key))
                continue;
            float d = dist3(c.cap_pos, sv.cap_pos);
            if (d <= best_d) {
                best_d = d;
                best_pol = c.pol_id;
            }
        }
        return best_pol;
    }

    // Resolve disconnected owners too. AI, ownership, capture and victory all consult this table.
    template <class OnRemap>
    void resolve_claims(const std::vector<BaseCandidate>& live_civs, const std::vector<uint32_t>& taken, OnRemap remap)
    {
        for (auto& [key, saved] : by_key) {
            if (key == "host" || std::find(taken.begin(), taken.end(), saved.pol_id) != taken.end())
                continue;
            uint32_t live = find_reclaim(key, live_civs, taken);
            if (live && live != saved.pol_id) {
                remap(key, saved.pol_id, live);
                saved.pol_id = live;
            }
        }
    }

    // True if `pol_id` is remembered for a DIFFERENT player key (prevents a newcomer stealing a reconnecting peer's nation).
    bool is_reserved_for_other(uint32_t pol_id, const std::string& requester_key) const
    {
        if (!pol_id)
            return false;
        for (const auto& [k, sv] : by_key)
            if (sv.pol_id == pol_id && k != requester_key)
                return true;
        return false;
    }

    std::vector<BaseCandidate> fresh_candidates(const std::string& key,
                                                const std::vector<BaseCandidate>& live_civs,
                                                const std::vector<uint32_t>& taken) const
    {
        // Apply the same ID and capital matching as a rejoin, regardless of roster order.
        // Leave an empty pool empty so the host can spawn a new site.
        auto pool = live_civs;
        for (const auto& [owner, saved] : by_key) {
            if (owner == "host" || owner == key || std::find(taken.begin(), taken.end(), saved.pol_id) != taken.end())
                continue;
            if (uint32_t pol = find_reclaim(owner, live_civs, taken))
                std::erase_if(pool, [pol](const BaseCandidate& c) { return c.pol_id == pol; });
        }
        return pool;
    }

    // True if ANY remembered player owns `pol_id` (keeps NPC AI paused during brief disconnects).
    bool is_reserved_pol(uint32_t pol_id) const
    {
        if (!pol_id)
            return false;
        for (const auto& [k, sv] : by_key)
            if (sv.pol_id == pol_id)
                return true;
        return false;
    }

    // RTS-06: True if `city_pos` matches any remembered player's capital position (protects disconnected players'
    // frozen capitals from capture/conversion/superweapons/sieges).
    bool is_reserved_capital_pos(const Vec3& city_pos) const
    {
        for (const auto& [k, sv] : by_key) {
            (void)k;
            if (!sv.pol_id)
                continue;
            if (dist3(city_pos, sv.cap_pos) <= kCapitalMatchRadius)
                return true;
        }
        return false;
    }

    // H12-C2: Offline RTS-06 reservation protects ONLY the disconnected player's capital (matched by
    // remembered capital position, or first city if no cap_pos was recorded), leaving non-capital cities contestable.
    bool is_reserved_offline_capital(uint32_t pol_id, const Vec3& city_pos, bool is_first_city) const
    {
        if (!pol_id)
            return false;
        for (const auto& [k, sv] : by_key) {
            (void)k;
            if (sv.pol_id != pol_id)
                continue;
            bool has_cap_pos = std::isfinite(sv.cap_pos.x) && std::isfinite(sv.cap_pos.y) &&
                               std::isfinite(sv.cap_pos.z) &&
                               (sv.cap_pos.x != 0.0f || sv.cap_pos.y != 0.0f || sv.cap_pos.z != 0.0f);
            if (has_cap_pos) {
                if (dist3(city_pos, sv.cap_pos) <= kCapitalMatchRadius)
                    return true;
            } else if (is_first_city) {
                return true;
            }
        }
        return false;
    }

    void adopt(const std::string& from, const std::string& to)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        auto it = by_key.find(from);
        if (it == by_key.end())
            return;
        by_key[to] = it->second;
        by_key.erase(it);
    }
};

// ---------------- BUG-1581: Superweapon tools (+0x470) & timers (+0x490) borrow validation ----------------
constexpr size_t kSwToolsMinBytes = 12u * 4u;    // 12 intrusive_ptr<cSpaceToolData>
constexpr size_t kSwTimersMinBytes = 12u * 32u;  // 12 cGameTime timers (stride 0x20)

inline bool sw_vec_valid(uint32_t begin, uint32_t end, size_t min_bytes)
{
    return begin != 0u && end >= begin && (size_t)(end - begin) >= min_bytes;
}

inline bool sw_borrow_needed(bool same_civ, uint32_t dst_begin, uint32_t dst_end, uint32_t src_begin, uint32_t src_end,
                             size_t min_bytes)
{
    return !same_civ && !sw_vec_valid(dst_begin, dst_end, min_bytes) && sw_vec_valid(src_begin, src_end, min_bytes);
}

// ---------------- BUG-1581 / BUG-1639: Capital siege softlock guard & vanilla diplomatic gift validation ----------------
constexpr uint32_t kEventCivDiplomaticGift = 0x0526E4F2u; // comm-screen Give Gift / Pay Tribute (FUN_00CFF010)
constexpr uint32_t kEventCivBribeDerrick = 0x0526E4FBu;   // hostile spice-derrick bribe/steal (FUN_00DCA740)
constexpr float kCapitalHallMinHpRatio = 0.25f;
constexpr int kCapitalMinProtectedBuildings = 2;

enum class CapitalDamageAction : uint8_t {
    Allow = 0,         // normal damage proceeds
    ClampHp = 1,       // player attacker on inviolable capital City Hall: clamp damage so Hall never falls below floor
    BlockAndRepel = 2, // NPC attacker trying to ruin protected capital City Hall or last buildings: block and repel NPC
};

inline CapitalDamageAction capital_siege_gate(bool is_capital, bool is_hall, bool attacker_is_npc, int alive_buildings,
                                              float cur_hp, float max_hp, float dmg)
{
    if (!is_capital)
        return CapitalDamageAction::Allow;
    if (is_hall) {
        if (attacker_is_npc)
            return CapitalDamageAction::BlockAndRepel;
        float floor_hp = (std::isfinite(max_hp) && max_hp > 0.0f) ? (max_hp * kCapitalHallMinHpRatio) : 0.0f;
        if (std::isfinite(cur_hp) && std::isfinite(dmg) && cur_hp - dmg < floor_hp)
            return CapitalDamageAction::ClampHp;
        return CapitalDamageAction::Allow;
    }
    // GD-61: extend kCapitalMinProtectedBuildings to PvP capital sieges too so War rivals cannot raze 100%
    // of a rival's inviolable capital to 0 income and 0 vehicle slots (NPC attackers still get repelled by caller).
    if (dmg > 0.0f && alive_buildings <= kCapitalMinProtectedBuildings)
        return CapitalDamageAction::BlockAndRepel;
    return CapitalDamageAction::Allow;
}

inline float clamped_hall_damage(float cur_hp, float max_hp, float dmg)
{
    if (!std::isfinite(cur_hp) || !std::isfinite(max_hp) || !std::isfinite(dmg) || max_hp <= 0.0f || dmg <= 0.0f)
        return 0.0f;
    float floor_hp = max_hp * kCapitalHallMinHpRatio;
    if (cur_hp <= floor_hp)
        return 0.0f;
    return std::min(dmg, cur_hp - floor_hp);
}

// BUG-1958: Rivals transfers clamp credits at 999999. Never debit the sender
// for a gift that would be truncated or lower the recipient's balance.
constexpr float kGiftWealthLimit = 999999.0f;
inline bool gift_credit_fits(float recipient, float amount)
{
    return std::isfinite(recipient) && recipient >= 0.0f && std::isfinite(amount) && amount > 0.0f &&
           (double)recipient + amount <= kGiftWealthLimit;
}

inline bool can_apply_diplo_gift(uint8_t from, uint8_t to, float amount, float sender_wealth)
{
    if (from >= kMaxPlayers || to >= kMaxPlayers || from == to)
        return false;
    if (!std::isfinite(amount) || amount <= 0.0f || amount > kMaxGiftAmount)
        return false;
    if (!std::isfinite(sender_wealth) || sender_wealth < amount)
        return false;
    return true;
}

// ---------------- BUG-1581 / BUG-1663 / BUG-1664: Atomic guest city planner sync & extended commands ----------------
constexpr uint8_t kCmdPlannerSync = 9;
constexpr uint8_t kCmdSellVehicle = 11;
constexpr uint8_t kCmdVehicleStance = 13; // BUG-1663: u16 vid, u8 stance (0=Aggressive, 1=Passive)
constexpr uint8_t kCmdPieAction = 14;     // BUG-1640: world-view pie commands (sell/repair/demolish)
constexpr uint8_t kCmdCommSurrender = 15; // BUG-1640: Together-mode Accept NPC Surrender (0x3EF09234)
constexpr uint32_t kPlannerOrnMagic = 0x4F524E31u; // "ORN1" optional backward-compatible ornament/wall tail
constexpr uint32_t kPlannerRotMagic = 0x524F5431u; // "ROT1" optional backward-compatible building rotation tail (BUG-1726)
constexpr uint32_t kPlannerTurretMagic = 0x54555231u; // "TUR1" optional backward-compatible added turret positions tail (BUG-1782)
constexpr uint32_t kPlannerTurretMoveMagic = 0x544D5631u; // "TMV1" optional backward-compatible free moved turrets tail (Pass 3 TC-03)
constexpr uint8_t kSkDiploGift = 17; // MSG_RIVALS_FACTION subkind: vanilla diplomacy Sporebucks gift
constexpr uint8_t kSkSpecPick = 18;  // MSG_RIVALS_FACTION subkind: guest starting specialty choice (BUG-1590)
constexpr uint8_t kSkDiploSpend = 19; // MSG_RIVALS_FACTION subkind: vanilla diplomacy spend (mercenary/tribute/peace/NPC gift, BUG-1612)
constexpr uint8_t kSkSwAck = 20;      // MSG_RIVALS_FACTION subkind: host -> guest ACK that CMD_SUPER fired (RTS-13)
constexpr uint8_t kSkCommAction = 22;  // BUG-1640: guest -> host native FUN_00CFF010 comm action relay
constexpr uint8_t kSkTradePrompt = 23; // BUG-1640: host -> guest native trade route Accept/Decline prompt
constexpr float kDefaultTurretCost = 500.0f;
constexpr float kMaxBuildingPrice = 100000.0f;
constexpr float kMinGiftAmount = 100.0f;         // BUG-1723: minimum alliance gift amount
constexpr float kMinGiftInfluenceAmount = 500.0f; // BUG-1723: minimum gift amount to earn Influence
constexpr double kGiftInfluenceCooldown = 30.0;  // BUG-1723: per-sender Influence cooldown (seconds)
constexpr double kReciprocalGiftWindow = 180.0;  // GD-38: suppress Ally gift Influence on reciprocal transfers
constexpr double kNpcOfferCooldown = 60.0;       // BUG-1780 (CIV-01): per-(actor, npc) comm offer cooldown
constexpr double kAlliedTradeInfluenceCooldown = 30.0; // BUG-1781 (CIV-05): per-player allied trade Influence cap window
constexpr double kTradeDeliveryInfluenceCooldown = 30.0; // GD-38: per-player TradeDelivery Influence cap window
constexpr float kMinHireAttackCost = 2000.0f;    // BUG-1723: minimum authoritative Hire Attack cost

struct Quat4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

inline bool finite_quat(const Quat4& q)
{
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
        return false;
    float n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return n2 > 0.25f && n2 < 4.0f;
}

inline bool quat_changed(const Quat4& a, const Quat4& b)
{
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::fabs(dot) < 0.9995f;
}

inline bool ornament_moved(const Vec3& a, const Vec3& b) { return dist3(a, b) > 0.5f; }

// P1-31: Native Spore difficulty-scaled building/turret sell refund multiplier
// (EP1 0x00CF7BB0: Easy 0 -> 1.0f, Normal 1 -> 0.75f, Hard 2 -> 0.5f, default Normal 0.75f).
inline float difficulty_sell_refund_ratio(int difficulty_level)
{
    switch (difficulty_level) {
    case 0: return 1.0f;
    case 1: return 0.75f;
    case 2: return 0.5f;
    default: return 0.75f;
    }
}

inline float building_sell_refund(float native_cost, bool ruined, float refund_ratio = 0.75f)
{
    if (ruined || !std::isfinite(native_cost) || native_cost <= 0.0f)
        return 0.0f;
    if (!std::isfinite(refund_ratio) || refund_ratio <= 0.0f)
        return 0.0f;
    float r = std::min(refund_ratio, 1.0f);
    return std::min(native_cost, kMaxBuildingPrice) * r;
}

inline float catalog_max_building_cost(uint32_t noun)
{
    switch (noun) {
    case 0x018EB106u: // house
    case 0x018EA2CCu: // factory
    case 0x01A56ABAu: // entertainment
        return 4000.0f;
    default:
        return 0.0f;
    }
}

inline bool valid_vehicle_order_type(int type) { return type >= 0 && type <= 11; }

// BUG-1725 / pass2: include type 8 (derrick/target capture/raid) and 11 (economic geyser buyout/bribe) in Civ Rivals attack gating.
inline bool is_hostile_vehicle_order(int type)
{
    return type == 1 || type == 2 || type == 3 || type == 8 || type == 11;
}

// Spice geyser hostile takeover gate (cCommodityNode::TakeDamage / Economic OfferToBuyCityOrder 11):
// blocks Peace/Alliance PvP geyser attacks/buyouts and offline-reserved geyser takeovers.
inline bool geyser_hostile_takeover_blocked(int attacker_pid, int owner_pid, bool at_war, bool owner_reserved)
{
    if (owner_reserved && owner_pid < 0)
        return attacker_pid >= 0 && attacker_pid < kMaxPlayers;
    if (attacker_pid >= 0 && attacker_pid < kMaxPlayers && owner_pid >= 0 && owner_pid < kMaxPlayers &&
        attacker_pid != owner_pid)
        return !at_war;
    return false;
}

// Only called for blocked orders against offline rivals. A group issues one command per vehicle.
// Send the English key so the receiver uses its own language in handle_notice_message.
inline const char* offline_order_notice(std::array<double, kMaxPlayers>& next, uint8_t actor, double now)
{
    if (actor >= kMaxPlayers || now < next[actor])
        return nullptr;
    next[actor] = now + 4.0;
    return "Order blocked. This player's capital and spice geysers are protected while they are offline.";
}

// CommRelPanel slot safety (EP1 AssignFreeCommRelPanel 0x00E06610 / AssignCommRelPanel 0x00E064D0):
// GlobalCivUI holds exactly 4 slots at +0x90..+0xBC; slot >= 4 overwrites mpProgressBarC0 (+0xC0) / mpFieldC4 (+0xC4).
inline bool comm_rel_panel_slot_allowed(int slot_idx, bool is_guest_rivals, bool is_my_civ)
{
    if (slot_idx < 0 || slot_idx >= 4)
        return false;
    if (is_guest_rivals && is_my_civ)
        return false;
    return true;
}

inline bool comm_rel_panel_has_free_slot(const bool active_slots[4])
{
    for (int i = 0; i < 4; i++)
        if (!active_slots[i])
            return true;
    return false;
}

// Guardrail #4 (CalculateRelationshipAbsolute EP1 0x00D05A60):
// Spoof mIsPlayerOwned (+0x89) = 1 STRICTLY when exactly ONE side is a Guest/reserved nation and the other is an NPC.
// NEVER spoof both sides of a PvP pair (triggers mutual recursion at 0x00D05AF4 -> stack overflow).
// Returns 0 = none, 1 = spoof side A, 2 = spoof side B.
inline int rel_calc_abs_spoof_side(bool a_guest_or_res, bool a_any_player, bool b_guest_or_res, bool b_any_player)
{
    if (a_any_player && b_any_player)
        return 0;
    if (a_guest_or_res && !b_any_player)
        return 1;
    if (b_guest_or_res && !a_any_player)
        return 2;
    return 0;
}

// EP1 StealEnemySpiceGeyser (0x00BF9FB0) Easy-mode protection: Easy (difficulty <= 0) protects player geysers
// while the owner has <= attacker's city count.
inline bool steal_geyser_easy_protected(int difficulty, int owner_cities, int attacker_cities)
{
    return difficulty <= 0 && owner_cities <= attacker_cities;
}

// Pass 2 (#303 #4): Whether cPlayer+0x10FC/+0x1100/+0x1104 should be swapped to target_card.
// When guest_owns is true (Guest has received its own history record), swap even when target_card == 0 so a
// Guest with a blank/Wanderer card never inherits Host's non-zero card.
inline bool should_swap_guest_card(bool guest_owns, uint32_t target_card, uint32_t current_card)
{
    if (target_card == current_card)
        return false;
    return guest_owns || target_card != 0u;
}

// Pass 2 (#278 #10): Apply Guest DiploDervish (SW 11) 90 s friendly floor without injecting permanent kRelDelta.
inline float apply_diplo_dervish_floor_score(bool has_entry, double now, double until, float raw_score, float rm_floor,
                                             float default_floor, bool* expired_out = nullptr)
{
    if (expired_out)
        *expired_out = false;
    if (!has_entry || !std::isfinite(raw_score))
        return raw_score;
    if (now > until) {
        if (expired_out)
            *expired_out = true;
        return raw_score;
    }
    float floor_v = (std::isfinite(rm_floor) && rm_floor >= 1.0f) ? rm_floor : default_floor;
    return raw_score < floor_v ? floor_v : raw_score;
}

// P1-36: Pure equivalent of SPCivComm::IsAllied (EP1 0x00CFEA90): returns true iff actor is already allied
// (attitude >= 4) with at least one OTHER civilization (other_pol != actor_pol && other_pol != speaker_pol).
inline bool is_allied_with_other_civ(uint32_t actor_pol, uint32_t speaker_pol,
                                     const std::vector<std::pair<uint32_t, int>>& other_attitudes)
{
    for (const auto& [other_pol, attitude] : other_attitudes) {
        if (!other_pol || other_pol == 0xFFFFFFFFu || other_pol == actor_pol || other_pol == speaker_pol)
            continue;
        if (attitude >= 4)
            return true;
    }
    return false;
}

// P1-36: Native Civ comm Tribute (0x23A2D684) and Gift (0x410C4A65/0x5EA6D3ED/0xD648ED4D) alliance-aware divisors
// (EP1 0x00CFF776 / 0x00CFFAE5): Gift divides by 3x and Tribute divides by 2x when allied with another civ.
inline float comm_gift_rel_scale(uint32_t action_id, float amount, bool allied_with_other)
{
    if (!std::isfinite(amount) || amount <= 0.0f)
        return 0.0f;
    if (action_id == 0x23A2D684u)
        return amount / (allied_with_other ? 800.0f : 400.0f);
    return amount / (allied_with_other ? 300.0f : 100.0f);
}

inline float authoritative_hire_attack_cost(float wire_amount, int target_cities)
{
    float floor_cost = std::max(kMinHireAttackCost, (float)std::max(1, target_cities) * 1000.0f);
    float w = (std::isfinite(wire_amount) && wire_amount > 0.0f) ? std::min(wire_amount, kMaxGiftAmount) : floor_cost;
    return std::min(kMaxGiftAmount, std::max(floor_cost, w));
}

inline bool trade_delivery_grants_influence(double now, double last_grant_at)
{
    return std::isfinite(now) && (last_grant_at < 0.0 || now - last_grant_at >= kTradeDeliveryInfluenceCooldown);
}

inline bool gift_grants_influence(float amount, double now, double last_grant_at,
                                  double last_received_from_target_at = -1000.0)
{
    if (!std::isfinite(amount) || amount < kMinGiftInfluenceAmount)
        return false;
    if (last_grant_at >= 0.0 && now - last_grant_at < kGiftInfluenceCooldown)
        return false;
    if (last_received_from_target_at >= 0.0 && now - last_received_from_target_at < kReciprocalGiftWindow)
        return false;
    return true;
}

// BUG-1723 / BUG-1780 (CIV-01): verify NPC nation surrender eligibility on Host before annexing.
inline bool npc_surrender_eligible(int actor_cities, int npc_cities, int total_cities, bool has_pending_offer,
                                   float rel = 0.0f, bool npc_under_siege = false)
{
    if (npc_cities <= 0 || actor_cities <= 0)
        return false;
    if (has_pending_offer)
        return true;
    if (npc_cities <= 3 && actor_cities >= 4 && actor_cities >= npc_cities * 2 &&
        actor_cities * 2 >= total_cities)
        return true;
    // Allow surrender under military/diplomatic pressure when NPC has <= 3 cities and actor is stronger.
    if (npc_cities <= 3 && actor_cities >= 2 && actor_cities > npc_cities &&
        (npc_under_siege || rel <= -5.0f || rel >= kNpcAllyThreshold))
        return true;
    return false;
}

// BUG-1780 (CIV-01): validate the 4 NPC comm offers against live NPC state/relations + per-(actor, npc) cooldown
// so Guests can accept valid NPC offers even when g_pending_npc_offers is not tracking Host-side popups.
inline bool npc_comm_offer_allowed(uint32_t action_id, bool has_pending_offer, int speaker_cities,
                                   float speaker_money, float rel_speaker_actor, float rel_speaker_target,
                                   bool target_alive, bool actor_has_trade_with_target, double now,
                                   double last_offer_at)
{
    if (speaker_cities <= 0)
        return false;
    float reward = (action_id == 0xE7977907u) ? 4000.0f : (action_id == 0x9F0FF4CBu ? 2000.0f : 0.0f);
    if (reward > 0.0f && (!std::isfinite(speaker_money) || speaker_money < reward))
        return false;
    if (has_pending_offer)
        return true;
    if (last_offer_at >= 0.0 && now - last_offer_at < kNpcOfferCooldown)
        return false;
    if (!target_alive || rel_speaker_actor <= -5.0f)
        return false;
    if (action_id == 0xE7977907u || action_id == 0xD50A1A6Du)
        return actor_has_trade_with_target;
    if (action_id == 0x9F0FF4CBu || action_id == 0x24E1525Du)
        return rel_speaker_target <= 0.0f;
    return false;
}

// BUG-1781 (CIV-05): cap allied trade Influence grants per player to once per 30 s tick window.
inline bool allied_trade_grants_influence(double now, double last_grant_at)
{
    return last_grant_at < 0.0 || now - last_grant_at >= kAlliedTradeInfluenceCooldown;
}

// BUG-1781 (CIV-11): estimated spend for away-queued comm actions so cached wealth is debited consistently.
inline float away_comm_spend_cost(uint32_t action_id, float wire_amount)
{
    float w = (std::isfinite(wire_amount) && wire_amount > 0.0f) ? std::min(wire_amount, kMaxGiftAmount) : 0.0f;
    switch (action_id) {
    case 0x410C4A65u: return 1000.0f;
    case 0x5EA6D3EDu: return 2000.0f;
    case 0xD648ED4Du: return 4000.0f;
    case 0x23A2D684u: return w;
    case 0x91386D6Cu: return std::max(kMinHireAttackCost, w);
    case 0x6668560Eu:
    case 0x8650BD5Bu: return w;
    default: return 0.0f;
    }
}

inline bool debit_cached_wealth(float& cached_wealth, float cost)
{
    if (!std::isfinite(cost) || cost <= 0.0f)
        return true;
    if (!std::isfinite(cached_wealth) || cached_wealth < cost)
        return false;
    cached_wealth = std::max(0.0f, cached_wealth - cost);
    return true;
}

struct PlannerBuildingItem {
    uint32_t noun = 0;
    Vec3 pos{};
    float price = 0.0f;
    Quat4 rot{};
    bool has_rot = false;
};

struct PlannerMoveItem {
    uint32_t noun = 0;
    Vec3 from{};
    Vec3 to{};
    Quat4 rot{};
    bool has_rot = false;
};

struct PlannerOrnamentItem {
    uint32_t prop_id = 0;
    Vec3 pos{};
};

struct PlannerTurretMoveItem {
    Vec3 from{};
    Vec3 to{};
};

struct PlannerSyncMsg {
    uint8_t ci = 0;
    std::vector<PlannerBuildingItem> removed;
    std::vector<PlannerMoveItem> moved;
    std::vector<PlannerBuildingItem> added;
    int8_t turret_delta = 0; // net turrets added (>0) or removed (<0)
    std::vector<Vec3> removed_turrets;
    float net_spend = 0.0f;  // positive = player spent Sporebucks, negative = net refund
    // Optional backward-compatible tail (BUG-1664): city ornaments & wall style
    uint32_t wall_style = 0;
    std::vector<Vec3> removed_ornaments;
    std::vector<PlannerOrnamentItem> added_ornaments;
    // Optional backward-compatible tail (BUG-1782 / CIV-16): placed turret positions
    std::vector<Vec3> added_turrets;
    // Optional backward-compatible tail (Pass 3 TC-03): free moved turret pairs (excluded from spend/refund math)
    std::vector<PlannerTurretMoveItem> moved_turrets;
};

inline bool finite_vec3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

inline void write_planner_sync(net::Writer& w, const PlannerSyncMsg& m)
{
    w.u8(kCmdPlannerSync);
    w.u8(m.ci);
    uint8_t nr = (uint8_t)std::min<size_t>(m.removed.size(), 32);
    w.u8(nr);
    for (uint8_t i = 0; i < nr; i++) {
        w.u32(m.removed[i].noun);
        w.f32(m.removed[i].pos.x);
        w.f32(m.removed[i].pos.y);
        w.f32(m.removed[i].pos.z);
        w.f32(m.removed[i].price);
    }
    uint8_t nm = (uint8_t)std::min<size_t>(m.moved.size(), 32);
    w.u8(nm);
    for (uint8_t i = 0; i < nm; i++) {
        w.u32(m.moved[i].noun);
        w.f32(m.moved[i].from.x);
        w.f32(m.moved[i].from.y);
        w.f32(m.moved[i].from.z);
        w.f32(m.moved[i].to.x);
        w.f32(m.moved[i].to.y);
        w.f32(m.moved[i].to.z);
    }
    uint8_t na = (uint8_t)std::min<size_t>(m.added.size(), 32);
    w.u8(na);
    for (uint8_t i = 0; i < na; i++) {
        w.u32(m.added[i].noun);
        w.f32(m.added[i].pos.x);
        w.f32(m.added[i].pos.y);
        w.f32(m.added[i].pos.z);
        w.f32(m.added[i].price);
    }
    w.u8((uint8_t)m.turret_delta);
    uint8_t nt = (uint8_t)std::min<size_t>(m.removed_turrets.size(), 32);
    w.u8(nt);
    for (uint8_t i = 0; i < nt; i++) {
        w.f32(m.removed_turrets[i].x);
        w.f32(m.removed_turrets[i].y);
        w.f32(m.removed_turrets[i].z);
    }
    w.f32(m.net_spend);
    if (m.wall_style != 0 || !m.removed_ornaments.empty() || !m.added_ornaments.empty()) {
        w.u32(kPlannerOrnMagic);
        w.u32(m.wall_style);
        uint8_t nro = (uint8_t)std::min<size_t>(m.removed_ornaments.size(), 32);
        w.u8(nro);
        for (uint8_t i = 0; i < nro; i++) {
            w.f32(m.removed_ornaments[i].x);
            w.f32(m.removed_ornaments[i].y);
            w.f32(m.removed_ornaments[i].z);
        }
        uint8_t nao = (uint8_t)std::min<size_t>(m.added_ornaments.size(), 32);
        w.u8(nao);
        for (uint8_t i = 0; i < nao; i++) {
            w.u32(m.added_ornaments[i].prop_id);
            w.f32(m.added_ornaments[i].pos.x);
            w.f32(m.added_ornaments[i].pos.y);
            w.f32(m.added_ornaments[i].pos.z);
        }
    }
    bool any_rot = false;
    for (uint8_t i = 0; i < nm && !any_rot; i++)
        any_rot = m.moved[i].has_rot && finite_quat(m.moved[i].rot);
    for (uint8_t i = 0; i < na && !any_rot; i++)
        any_rot = m.added[i].has_rot && finite_quat(m.added[i].rot);
    if (any_rot) {
        w.u32(kPlannerRotMagic);
        w.u8(nm);
        for (uint8_t i = 0; i < nm; i++) {
            bool ok = m.moved[i].has_rot && finite_quat(m.moved[i].rot);
            w.u8(ok ? 1u : 0u);
            if (ok) {
                w.f32(m.moved[i].rot.x);
                w.f32(m.moved[i].rot.y);
                w.f32(m.moved[i].rot.z);
                w.f32(m.moved[i].rot.w);
            }
        }
        w.u8(na);
        for (uint8_t i = 0; i < na; i++) {
            bool ok = m.added[i].has_rot && finite_quat(m.added[i].rot);
            w.u8(ok ? 1u : 0u);
            if (ok) {
                w.f32(m.added[i].rot.x);
                w.f32(m.added[i].rot.y);
                w.f32(m.added[i].rot.z);
                w.f32(m.added[i].rot.w);
            }
        }
    }
    if (!m.added_turrets.empty()) {
        uint8_t nat = (uint8_t)std::min<size_t>(m.added_turrets.size(), 32);
        w.u32(kPlannerTurretMagic);
        w.u8(nat);
        for (uint8_t i = 0; i < nat; i++) {
            w.f32(m.added_turrets[i].x);
            w.f32(m.added_turrets[i].y);
            w.f32(m.added_turrets[i].z);
        }
    }
    if (!m.moved_turrets.empty()) {
        uint8_t nmt = (uint8_t)std::min<size_t>(m.moved_turrets.size(), 32);
        w.u32(kPlannerTurretMoveMagic);
        w.u8(nmt);
        for (uint8_t i = 0; i < nmt; i++) {
            w.f32(m.moved_turrets[i].from.x);
            w.f32(m.moved_turrets[i].from.y);
            w.f32(m.moved_turrets[i].from.z);
            w.f32(m.moved_turrets[i].to.x);
            w.f32(m.moved_turrets[i].to.y);
            w.f32(m.moved_turrets[i].to.z);
        }
    }
}

inline bool read_planner_sync(net::Reader& r, PlannerSyncMsg& out)
{
    out = PlannerSyncMsg{};
    out.ci = r.u8();
    uint8_t nr = r.u8();
    if (!r.ok() || nr > 32)
        return false;
    out.removed.resize(nr);
    for (uint8_t i = 0; i < nr; i++) {
        out.removed[i].noun = r.u32();
        out.removed[i].pos = {r.f32(), r.f32(), r.f32()};
        out.removed[i].price = r.f32();
        if (!r.ok() || !finite_vec3(out.removed[i].pos) || !std::isfinite(out.removed[i].price) ||
            out.removed[i].price < 0.0f || out.removed[i].price > kMaxBuildingPrice)
            return false;
    }
    uint8_t nm = r.u8();
    if (!r.ok() || nm > 32)
        return false;
    out.moved.resize(nm);
    for (uint8_t i = 0; i < nm; i++) {
        out.moved[i].noun = r.u32();
        out.moved[i].from = {r.f32(), r.f32(), r.f32()};
        out.moved[i].to = {r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !finite_vec3(out.moved[i].from) || !finite_vec3(out.moved[i].to))
            return false;
    }
    uint8_t na = r.u8();
    if (!r.ok() || na > 32)
        return false;
    out.added.resize(na);
    for (uint8_t i = 0; i < na; i++) {
        out.added[i].noun = r.u32();
        out.added[i].pos = {r.f32(), r.f32(), r.f32()};
        out.added[i].price = r.f32();
        if (!r.ok() || !finite_vec3(out.added[i].pos) || !std::isfinite(out.added[i].price) ||
            out.added[i].price < 0.0f || out.added[i].price > 100000.0f)
            return false;
    }
    out.turret_delta = (int8_t)r.u8();
    uint8_t nt = r.u8();
    if (!r.ok() || nt > 32 || out.turret_delta < -32 || out.turret_delta > 32)
        return false;
    out.removed_turrets.resize(nt);
    for (uint8_t i = 0; i < nt; i++) {
        out.removed_turrets[i] = {r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !finite_vec3(out.removed_turrets[i]))
            return false;
    }
    out.net_spend = r.f32();
    if (!r.ok() || !std::isfinite(out.net_spend) || out.net_spend < -200000.0f || out.net_spend > 200000.0f)
        return false;
    if (r.left() >= 4) {
        net::Reader peek = r;
        if (peek.u32() == kPlannerOrnMagic) {
            r.u32();
            out.wall_style = r.u32();
            uint8_t nro = r.u8();
            if (!r.ok() || nro > 32)
                return false;
            out.removed_ornaments.resize(nro);
            for (uint8_t i = 0; i < nro; i++) {
                out.removed_ornaments[i] = {r.f32(), r.f32(), r.f32()};
                if (!r.ok() || !finite_vec3(out.removed_ornaments[i]))
                    return false;
            }
            uint8_t nao = r.u8();
            if (!r.ok() || nao > 32)
                return false;
            out.added_ornaments.resize(nao);
            for (uint8_t i = 0; i < nao; i++) {
                out.added_ornaments[i].prop_id = r.u32();
                out.added_ornaments[i].pos = {r.f32(), r.f32(), r.f32()};
                if (!r.ok() || !out.added_ornaments[i].prop_id || !finite_vec3(out.added_ornaments[i].pos))
                    return false;
            }
        }
    }
    if (r.left() >= 4) {
        net::Reader peek = r;
        if (peek.u32() == kPlannerRotMagic) {
            r.u32();
            uint8_t rnm = r.u8();
            if (!r.ok() || rnm != nm)
                return false;
            for (uint8_t i = 0; i < rnm; i++) {
                uint8_t has = r.u8();
                if (!r.ok() || has > 1)
                    return false;
                if (has) {
                    Quat4 q{r.f32(), r.f32(), r.f32(), r.f32()};
                    if (!r.ok() || !finite_quat(q))
                        return false;
                    out.moved[i].rot = q;
                    out.moved[i].has_rot = true;
                }
            }
            uint8_t rna = r.u8();
            if (!r.ok() || rna != na)
                return false;
            for (uint8_t i = 0; i < rna; i++) {
                uint8_t has = r.u8();
                if (!r.ok() || has > 1)
                    return false;
                if (has) {
                    Quat4 q{r.f32(), r.f32(), r.f32(), r.f32()};
                    if (!r.ok() || !finite_quat(q))
                        return false;
                    out.added[i].rot = q;
                    out.added[i].has_rot = true;
                }
            }
        }
    }
    if (r.left() >= 4) {
        net::Reader peek = r;
        if (peek.u32() == kPlannerTurretMagic) {
            r.u32();
            uint8_t nat = r.u8();
            if (!r.ok() || nat > 32)
                return false;
            out.added_turrets.resize(nat);
            for (uint8_t i = 0; i < nat; i++) {
                out.added_turrets[i] = {r.f32(), r.f32(), r.f32()};
                if (!r.ok() || !finite_vec3(out.added_turrets[i]))
                    return false;
            }
        }
    }
    if (r.left() >= 4) {
        net::Reader peek = r;
        if (peek.u32() == kPlannerTurretMoveMagic) {
            r.u32();
            uint8_t nmt = r.u8();
            if (!r.ok() || nmt > 32)
                return false;
            out.moved_turrets.resize(nmt);
            for (uint8_t i = 0; i < nmt; i++) {
                out.moved_turrets[i].from = {r.f32(), r.f32(), r.f32()};
                out.moved_turrets[i].to = {r.f32(), r.f32(), r.f32()};
                if (!r.ok() || !finite_vec3(out.moved_turrets[i].from) || !finite_vec3(out.moved_turrets[i].to))
                    return false;
            }
        }
    }
    return true;
}

// Pass 3 TC-03: Cap free moved turrets to the city's existing turret count so spoofed TMV1 tails cannot mint turrets.
inline size_t cap_moved_turrets(size_t requested, size_t existing_city_turrets)
{
    return std::min(requested, existing_city_turrets);
}

// Pass 3 TC-04: Decide when a pending Guest trade prompt must be swept and sender_civ+0x434/+0x438 cleared.
inline bool should_expire_trade_prompt(double now, double created_at, double expires_at, bool responded,
                                       bool target_player_assigned, bool target_city_live,
                                       bool target_city_owner_matches, bool has_proposing_vehicle)
{
    if (!std::isfinite(now) || !std::isfinite(expires_at) || now > expires_at)
        return true;
    if (!target_player_assigned || !target_city_live || !target_city_owner_matches)
        return true;
    if ((responded || (std::isfinite(created_at) && now - created_at >= 2.0)) && !has_proposing_vehicle)
        return true;
    return false;
}

// Pass 3 TC-04: Only reset sender_civ+0x434/+0x438 when +0x438 still points to the swept Guest prompt's target city
// (never clobbering a live Host-targeted native cCommEvent).
inline bool can_reset_sender_trade_slot(const void* cur_pending_city, const void* expected_city)
{
    return expected_city != nullptr && cur_pending_city == expected_city;
}

// Pass 3 TC-05: Apply temporary DiploDervish floor for gameplay/UI/AI/turrets while bypassing cleanly for unfloored
// diplomacy sync, rel_set, and NPC Influence reads.
inline float effective_diplo_dervish_score(bool bypass_floor, bool has_timer, double now, double until, float raw_score,
                                           float rm_floor, float fallback_floor, bool* out_expired = nullptr)
{
    if (bypass_floor) {
        if (out_expired)
            *out_expired = false;
        return raw_score;
    }
    return apply_diplo_dervish_floor_score(has_timer, now, until, raw_score, rm_floor, fallback_floor, out_expired);
}

inline float clamp_planner_net_spend(float reported_spend, float max_charge, float max_refund)
{
    if (!std::isfinite(reported_spend))
        return 0.0f;
    float hi = (std::isfinite(max_charge) && max_charge > 0.0f) ? max_charge : 0.0f;
    float lo = (std::isfinite(max_refund) && max_refund > 0.0f) ? -max_refund : 0.0f;
    return std::max(lo, std::min(hi, reported_spend));
}

// RTS-10: Prefer authoritative native cBuilding::GetCost() over client-reported wire price whenever native_price > 0.
inline float authoritative_building_price(float native_price, float wire_price)
{
    if (std::isfinite(native_price) && native_price > 0.0f)
        return std::min(native_price, kMaxBuildingPrice);
    if (std::isfinite(wire_price) && wire_price > 0.0f)
        return std::min(wire_price, kMaxBuildingPrice);
    return 0.0f;
}

// RTS-10: Authoritative planner settlement bounds: player must pay at least (applied_add - applied_rem_refund)
// (even if every removed building refunded 100%) and at most applied_add (if removals refunded 0%).
inline float authoritative_planner_net_spend(float reported_spend, float applied_add, float applied_rem_refund)
{
    float hi = (std::isfinite(applied_add) && applied_add > 0.0f) ? applied_add : 0.0f;
    float ref = (std::isfinite(applied_rem_refund) && applied_rem_refund > 0.0f) ? applied_rem_refund : 0.0f;
    float lo = hi - ref;
    if (!std::isfinite(reported_spend))
        return lo;
    return std::max(lo, std::min(hi, reported_spend));
}

// EXP-03: Normalize a freshly taken-over NPC nation's starting Sporebucks to match the host's budget
// (clamped to [kStartingWealthFloor, 999999]). Preserve exact saved wealth on reclaim.
inline float starting_rival_wealth(float npc_wealth, float host_wealth, bool reclaimed)
{
    if (reclaimed) {
        if (!std::isfinite(npc_wealth) || npc_wealth < 0.0f)
            return 0.0f;
        return npc_wealth;
    }
    if (std::isfinite(host_wealth) && host_wealth >= kStartingWealthFloor)
        return std::min(host_wealth, 999999.0f);
    return kStartingWealthFloor;
}

inline std::string format_rival_takeover_notice(const std::string& player_name, const char* color_name,
                                                int native_spec, bool reclaimed)
{
    char buf[256];
    if (reclaimed) {
        snprintf(buf, sizeof buf, i18n::tr("%s reclaimed their rival nation"), player_name.c_str());
        return buf;
    }
    const char* spec_raw =
        (native_spec == 0) ? "Military" : (native_spec == 1) ? "Religious" : (native_spec == 2) ? "Economic" : "";
    bool has_col = color_name && color_name[0] != '\0';
    bool has_spec = spec_raw[0] != '\0';
    const char* col = has_col ? i18n::tr(color_name) : "";
    const char* spec = has_spec ? i18n::tr(spec_raw) : "";
    if (has_col && has_spec) {
        snprintf(buf, sizeof buf, i18n::tr("%s took command of the %s %s rival nation"),
                 player_name.c_str(), col, spec);
        return buf;
    }
    if (has_spec) {
        snprintf(buf, sizeof buf, i18n::tr("%s took command of a %s rival nation"),
                 player_name.c_str(), spec);
        return buf;
    }
    if (has_col) {
        snprintf(buf, sizeof buf, i18n::tr("%s took command of a %s rival nation"),
                 player_name.c_str(), col);
        return buf;
    }
    snprintf(buf, sizeof buf, i18n::tr("%s took command of a rival nation"), player_name.c_str());
    return buf;
}

// ---------------- R1 / R2: Nation assignment table ----------------
constexpr int kCitySpecMilitary = 0;
constexpr int kCitySpecReligious = 1;
constexpr int kCitySpecEconomic = 2;

inline bool valid_native_specialty(int spec) { return spec >= kCitySpecMilitary && spec <= kCitySpecEconomic; }

// BUG-1563: returns true when a taken-over capital's native specialty differs from the desired specialty
// derived from the player's Tribe consequence card.
inline bool needs_specialty_conversion(int current_native_spec, int desired_native_spec)
{
    return valid_native_specialty(desired_native_spec) && current_native_spec != desired_native_spec;
}

// BUG-1563: land vehicle editor asset id matching a native cCity specialty (0=Mil, 1=Rel, 2=Eco; 0=unknown).
inline uint32_t land_vehicle_editor_for_specialty(int native_spec)
{
    switch (native_spec) {
    case kCitySpecMilitary: return 0x7D433FADu;
    case kCitySpecReligious: return 0x9AD7D4AAu;
    case kCitySpecEconomic: return 0xF670AA43u;
    default: return 0u;
    }
}

// BUG-1563: Spore GOG 2024 GetSuperweaponCost (0x00BF6DF0) cost table for types 0..11.
// Returns -1.0f for invalid types.
inline float superweapon_cost(int sw_type, int foreign_cities)
{
    switch (sw_type) {
    case 0:
    case 6:
    case 11:
        return 4000.0f;
    case 1:
    case 4:
    case 7:
        return 16000.0f;
    case 3:
    case 9:
    case 10:
        return 2000.0f;
    case 2:
    case 5:
    case 8:
        return 12000.0f * (float)std::max(1, foreign_cities);
    default:
        return -1.0f;
    }
}

inline bool can_afford_superweapon(float wealth, float cost)
{
    return std::isfinite(wealth) && std::isfinite(cost) && cost >= 0.0f && wealth >= cost;
}

// BUG-1563: authoritative post-fire wealth for a guest cCivilization (mIsPlayer == 0 on host).
// Clamps mWealth to max(0, before_wealth - cost) and clears NPC budgets so native SpendMoney / budget refill
// can neither double-spend nor refill from domestic/expansion budgets.
inline float finalize_superweapon_wealth(float before_wealth, float cost, float& domestic_budget,
                                         float& expansion_budget)
{
    float base = (std::isfinite(before_wealth) && before_wealth > 0.0f) ? before_wealth : 0.0f;
    float c = (std::isfinite(cost) && cost > 0.0f) ? cost : 0.0f;
    domestic_budget = 0.0f;
    expansion_budget = 0.0f;
    return std::max(0.0f, base - c);
}

struct PlayerNation {
    uint8_t player_id = 0;
    uint32_t pol_id = 0;
    Vec3 cap_pos{};
    float wealth = 0.0f;
    bool assigned = false;
    int8_t cap_specialty = -1; // native cCity specialty (+0x540): 0=Mil, 1=Rel, 2=Eco, -1=unknown
    bool can_pick_spec = true;     // BUG-2031: authoritative Host flag for starting specialty picker availability
    bool has_can_pick_spec = false; // true when decoded from SK_ASSIGN tail 0x50 or set by Host
};

inline bool is_global_superweapon(int sw_type)
{
    // Spore Civ global superweapons (docs/re/civ.md section F): 2=ICBM, 5=Fanatical Uprising, 8=Global Merger
    return sw_type == 2 || sw_type == 5 || sw_type == 8;
}

// GD-36 / BUG-1870: hostile targeted Civ superweapons that must stay blocked within kCapitalSwProtectRadius of a
// rival capital (including 9=Static Bomb, 0x01469290, an offensive disable weapon immobilizing enemy turrets,
// buildings, and vehicles). Friendly utility/buff superweapons (3=Healing Aura, 10=Invulnerability,
// 11=Diplo Dervish) remain usable everywhere.
inline bool is_hostile_targeted_superweapon(int sw_type)
{
    return sw_type == 0 || sw_type == 1 || sw_type == 4 || sw_type == 6 || sw_type == 7 || sw_type == 9;
}

// BUG-1780 (CIV-03): Reject targeted superweapons (not 2/5/8) with near-zero target vectors (< 1.0f len^2)
// that crash Spore in cPlanetModel::GetNearestCity+0x1B7.
inline bool valid_superweapon_target(int sw_type, const float pos[3])
{
    if (sw_type < 0 || sw_type > 11 || !pos)
        return false;
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]))
        return false;
    if (sw_type != 2 && sw_type != 5 && sw_type != 8) {
        float len2 = pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2];
        if (!std::isfinite(len2) || len2 < 1.0f)
            return false;
    }
    return true;
}

inline bool is_capital_city_pos(const Vec3& city_pos, const std::array<PlayerNation, kMaxPlayers>& nations,
                                uint8_t* owner_out = nullptr)
{
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!nations[i].assigned)
            continue;
        if (dist3(city_pos, nations[i].cap_pos) <= kCapitalMatchRadius) {
            if (owner_out)
                *owner_out = nations[i].player_id;
            return true;
        }
    }
    return false;
}

// ---------------- R7: Combat, capture & superweapon protection ----------------
// Superweapon / debuff damage types blocked on protected capitals:
// 0x4 (religious/cultural), 0xB (SW debuff/freeze), 0xC (targeted SW), 0xD (ICBM/AoE SW), 0xE (economic/bribe SW), 0x10 (DiploDervish).
inline bool is_capital_blocked_sw_damage_type(int dmg_type)
{
    return dmg_type == 0x4 || dmg_type == 0xB || dmg_type == 0xC || dmg_type == 0xD || dmg_type == 0xE ||
           dmg_type == 0x10;
}

// Cross-player damage gate for vehicles and buildings.
inline CombatGate pvp_damage_gate(uint8_t attacker_pid, uint8_t victim_pid, bool at_war, bool victim_is_capital,
                                  int dmg_type = 0)
{
    if (victim_is_capital && is_capital_blocked_sw_damage_type(dmg_type))
        return CombatGate::Block; // superweapon damage/debuffs never hurt any player's capital
    if (attacker_pid >= kMaxPlayers || victim_pid >= kMaxPlayers || attacker_pid == victim_pid)
        return CombatGate::Pass;
    return at_war ? CombatGate::Allow : CombatGate::Block;
}

// City capture / conversion / buy gate:
// - Any player's capital is strictly inviolable (cannot be captured, converted, or bought by anyone).
// - Ordinary rival cities can only be captured/converted/bought while at War.
inline bool city_capture_blocked(uint8_t attacker_pid, uint8_t defender_pid, bool at_war, bool is_capital)
{
    if (is_capital)
        return true;
    if (attacker_pid < kMaxPlayers && defender_pid < kMaxPlayers && attacker_pid != defender_pid)
        return !at_war;
    return false;
}

// BUG-2033 / P1-33: CanBuyCity gate in Civ Rivals: blocks buying any player capital, offline reserved capital,
// non-War rival city, or Economic NPC auto-buy targeting any human player's city (vanilla BuyCities skips
// Host via civ+0x89==1, while Guest nations keep +0x89==0 on Host).
inline bool can_buy_city_blocked(int buyer_pid, int owner_pid, bool at_war, bool is_capital, bool is_reserved)
{
    if (is_capital || is_reserved)
        return true;
    if (buyer_pid < 0 && owner_pid >= 0 && owner_pid < kMaxPlayers)
        return true;
    if (buyer_pid >= 0 && buyer_pid < kMaxPlayers && owner_pid >= 0 && owner_pid < kMaxPlayers &&
        buyer_pid != owner_pid)
        return !at_war;
    return false;
}

// BUG-2033: Trade route requests and TradeDelivery influence between rival players are blocked while at War.
inline bool war_blocks_trade_route(int trader_pid, int city_pid, bool at_war)
{
    return trader_pid >= 0 && trader_pid < kMaxPlayers && city_pid >= 0 && city_pid < kMaxPlayers &&
           trader_pid != city_pid && at_war;
}

// Superweapon targeting gate (GD-36):
// - Global superweapons (2=ICBM, 5=Fanatical Uprising, 8=Global Merger) are allowed to launch globally
//   (!has_target or zero target vector); player capitals and non-War rival cities are exempt inside
//   capture/convert/damage hooks instead of blocking the entire button.
// - The 120m rival-capital proximity guard applies strictly to HOSTILE targeted superweapons
//   (or an explicit non-zero target point placed directly onto a rival capital).
inline bool superweapon_blocked_by_capital(uint8_t attacker_pid, int sw_type, bool has_target, const Vec3& target,
                                           const std::array<PlayerNation, kMaxPlayers>& nations,
                                           uint8_t* protected_owner = nullptr)
{
    if (is_global_superweapon(sw_type)) {
        if (!has_target)
            return false;
        float len2 = target.x * target.x + target.y * target.y + target.z * target.z;
        if (!std::isfinite(len2) || len2 < 1.0f)
            return false;
    } else if (!is_hostile_targeted_superweapon(sw_type) || !has_target) {
        return false;
    }
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!nations[i].assigned || nations[i].player_id == attacker_pid)
            continue;
        if (dist3(target, nations[i].cap_pos) <= kCapitalSwProtectRadius) {
            if (protected_owner)
                *protected_owner = nations[i].player_id;
            return true;
        }
    }
    return false;
}

// RTS-06 / GD-36: Protect disconnected players' reserved capitals in NationMemory against hostile targeted superweapons
// (global superweapons launch freely and exempt reserved capitals inside capture/convert/damage hooks).
inline bool superweapon_blocked_by_reserved_capital(uint32_t attacker_pol, int sw_type, bool has_target,
                                                    const Vec3& target, const NationMemory& saved)
{
    if (is_global_superweapon(sw_type)) {
        if (!has_target)
            return false;
        float len2 = target.x * target.x + target.y * target.y + target.z * target.z;
        if (!std::isfinite(len2) || len2 < 1.0f)
            return false;
    } else if (!is_hostile_targeted_superweapon(sw_type) || !has_target) {
        return false;
    }
    for (const auto& [k, sv] : saved.by_key) {
        (void)k;
        if (!sv.pol_id || (attacker_pol != 0 && sv.pol_id == attacker_pol))
            continue;
        if (dist3(target, sv.cap_pos) <= kCapitalSwProtectRadius)
            return true;
    }
    return false;
}

// ---------------- R4: Per-player NPC nation relations & influence ----------------
inline float clamp_rel(float v)
{
    if (!std::isfinite(v))
        return 0.0f;
    return std::max(kNpcRelMin, std::min(kNpcRelMax, v));
}

inline int rel_category(float score)
{
    // Matches Spore's 0..4 diplomacy categories (0 Hostile .. 4 Allied)
    if (score <= -5.0f)
        return 0;
    if (score <= -1.5f)
        return 1;
    if (score < 1.5f)
        return 2;
    if (score < 5.0f)
        return 3;
    return 4;
}

enum class NativeSyncAction : uint8_t {
    None = 0,       // native unchanged and Rivals not dirty: do not overwrite native
    ReadInit = 1,   // first observation of (npc, pid): initialized from native
    ReadBack = 2,   // native changed since last_native: read back into authoritative table
    PushNative = 3, // Rivals modified score (dirty): caller must write target_native to cRelationshipManager
};

struct NativeSyncResult {
    NativeSyncAction action = NativeSyncAction::None;
    float target_native = 0.0f;
    float delta = 0.0f;
    int32_t influence_award = 0;
    bool newly_allied = false;
};

struct NpcRelationTable {
    // npc_pol -> per-player relation score [-10, +10]
    std::map<uint32_t, std::array<float, kMaxPlayers>> scores;
    // Per-(npc_pol, pid) native cRelationshipManager tracking (BUG-1555): avoids overwriting real in-game diplomacy.
    std::map<uint32_t, std::array<float, kMaxPlayers>> last_native;
    std::map<uint32_t, std::array<bool, kMaxPlayers>> has_native;
    std::map<uint32_t, std::array<bool, kMaxPlayers>> dirty_native;
    // GD-38: per-(npc_pol, pid) peak relation high-water mark so insult/compliment bouncing yields 0 Influence.
    std::map<uint32_t, std::array<float, kMaxPlayers>> peak_rel;

    void clear()
    {
        scores.clear();
        last_native.clear();
        has_native.clear();
        dirty_native.clear();
        peak_rel.clear();
    }

    void ensure_npc(uint32_t npc_pol, float initial = 0.0f)
    {
        if (!npc_pol || scores.count(npc_pol))
            return;
        float v = clamp_rel(initial);
        scores[npc_pol] = {v, v, v, v};
        last_native[npc_pol] = {v, v, v, v};
        has_native[npc_pol] = {false, false, false, false};
        dirty_native[npc_pol] = {false, false, false, false};
        peak_rel[npc_pol] = {v, v, v, v};
    }

    void remove_npc(uint32_t npc_pol)
    {
        scores.erase(npc_pol);
        last_native.erase(npc_pol);
        has_native.erase(npc_pol);
        dirty_native.erase(npc_pol);
        peak_rel.erase(npc_pol);
    }

    bool has_npc(uint32_t npc_pol) const { return scores.count(npc_pol) != 0; }

    float get(uint32_t npc_pol, uint8_t pid) const
    {
        if (pid >= kMaxPlayers)
            return 0.0f;
        auto it = scores.find(npc_pol);
        return it == scores.end() ? 0.0f : it->second[pid];
    }

    bool is_dirty_native(uint32_t npc_pol, uint8_t pid) const
    {
        if (pid >= kMaxPlayers)
            return false;
        auto it = dirty_native.find(npc_pol);
        return it != dirty_native.end() && it->second[pid];
    }

    bool set(uint32_t npc_pol, uint8_t pid, float value, bool mark_dirty = false)
    {
        if (!npc_pol || pid >= kMaxPlayers)
            return false;
        if (!scores.count(npc_pol))
            ensure_npc(npc_pol, 0.0f);
        float v = clamp_rel(value);
        scores[npc_pol][pid] = v;
        if (mark_dirty) {
            dirty_native[npc_pol][pid] = true;
        } else {
            bool had = has_native[npc_pol][pid];
            last_native[npc_pol][pid] = v;
            has_native[npc_pol][pid] = true;
            dirty_native[npc_pol][pid] = false;
            peak_rel[npc_pol][pid] = had ? std::max(peak_rel[npc_pol][pid], v) : v;
        }
        return true;
    }

    // Records the actual native cRelationshipManager value right after pushing a Rivals shift to native.
    void confirm_native_push(uint32_t npc_pol, uint8_t pid, float observed_native)
    {
        if (!npc_pol || pid >= kMaxPlayers || !scores.count(npc_pol))
            return;
        last_native[npc_pol][pid] = clamp_rel(observed_native);
        has_native[npc_pol][pid] = true;
        dirty_native[npc_pol][pid] = false;
    }

    // Bidirectional 1.0 s sync for one (npc_pol, pid) pair:
    //  - If Rivals modified the score (dirty_native), requests PushNative so caller writes target_native.
    //  - Otherwise if native changed since last_native, reads back the real in-game diplomacy change and
    //    awards influence for positive diplomacy improvements / new alliances.
    //  - Otherwise returns None (never overwrites native).
    NativeSyncResult sync_native_slot(uint32_t npc_pol, uint8_t pid, float native_val)
    {
        NativeSyncResult out;
        if (!npc_pol || pid >= kMaxPlayers)
            return out;
        float nv = clamp_rel(native_val);
        if (!scores.count(npc_pol))
            ensure_npc(npc_pol, nv);
        auto& sc = scores[npc_pol];
        auto& ln = last_native[npc_pol];
        auto& hn = has_native[npc_pol];
        auto& dn = dirty_native[npc_pol];

        if (dn[pid]) {
            out.action = NativeSyncAction::PushNative;
            out.target_native = sc[pid];
            return out;
        }
        if (!hn[pid]) {
            sc[pid] = nv;
            ln[pid] = nv;
            hn[pid] = true;
            peak_rel[npc_pol][pid] = nv;
            out.action = NativeSyncAction::ReadInit;
            return out;
        }
        float delta = nv - ln[pid];
        if (std::fabs(delta) >= kNativeSyncEps) {
            auto& pk = peak_rel[npc_pol];
            float prev_peak = pk[pid];
            sc[pid] = nv;
            ln[pid] = nv;
            out.action = NativeSyncAction::ReadBack;
            out.delta = delta;
            // GD-38: only award Influence when surpassing the player's all-time peak relation with this NPC.
            if (nv > prev_peak) {
                pk[pid] = nv;
                if (prev_peak < kNpcAllyThreshold && nv >= kNpcAllyThreshold) {
                    out.newly_allied = true;
                    out.influence_award = kDiplomacyAllyInfluenceGain;
                } else if (nv - prev_peak >= kDiplomacyImproveMinDelta) {
                    out.influence_award = kDiplomacyImproveInfluenceGain;
                }
            }
        }
        return out;
    }

    bool apply_turn_against(uint32_t npc_pol, uint8_t rival_pid, float step = kNpcRelStep, float* new_val = nullptr)
    {
        if (rival_pid >= kMaxPlayers)
            return false;
        auto it = scores.find(npc_pol);
        if (it == scores.end())
            return false;
        it->second[rival_pid] = clamp_rel(it->second[rival_pid] - std::fabs(step));
        dirty_native[npc_pol][rival_pid] = true;
        if (new_val)
            *new_val = it->second[rival_pid];
        return true;
    }

    bool apply_smooth_over(uint32_t npc_pol, uint8_t actor_pid, float step = kNpcRelStep, float* new_val = nullptr)
    {
        if (actor_pid >= kMaxPlayers)
            return false;
        auto it = scores.find(npc_pol);
        if (it == scores.end())
            return false;
        it->second[actor_pid] = clamp_rel(it->second[actor_pid] + std::fabs(step));
        dirty_native[npc_pol][actor_pid] = true;
        if (new_val)
            *new_val = it->second[actor_pid];
        return true;
    }

    uint16_t allied_count(uint8_t pid) const
    {
        if (pid >= kMaxPlayers)
            return 0;
        uint16_t n = 0;
        for (const auto& [pol, arr] : scores) {
            (void)pol;
            if (arr[pid] >= kNpcAllyThreshold)
                n++;
        }
        return n;
    }
};

inline float influence_buy_civ_cost(int32_t base_price)
{
    if (base_price <= 0)
        return 0.0f;
    return (float)(base_price * kCivMoneyPerInfluenceUnit);
}

// The generic ledger grants Influence immediately on success. A cached debit cannot authorize it.
template <class Charge>
bool charge_civ_influence(bool playable, uint8_t actor, int32_t price, Charge charge)
{
    return playable && charge(actor, influence_buy_civ_cost(price));
}

inline float civ_draft_payout_money(int32_t raw_payout)
{
    if (raw_payout <= 0)
        return 0.0f;
    int64_t scaled = (int64_t)raw_payout * kCivDraftPayoutScale;
    if (scaled > 500000LL)
        scaled = 500000LL;
    return (float)scaled;
}

inline uint16_t clamp_space_handoff_cities(int count)
{
    if (count < (int)kMinSpaceHandoffCities)
        return kMinSpaceHandoffCities;
    if (count > (int)kMaxSpaceHandoffCities)
        return kMaxSpaceHandoffCities;
    return (uint16_t)count;
}

// Direct wealth deduction for a guest cCivilization whose mIsPlayer == 0 on host (BUG-1555):
// native cCivilization::SpendMoney refills NPC domestic/expansion budgets instead of deducting mWealth.
inline bool deduct_direct_wealth(float& wealth, float& domestic_budget, float& expansion_budget, float cost)
{
    if (!std::isfinite(cost) || cost < 0.0f)
        return false;
    if (!std::isfinite(wealth) || wealth < cost)
        return false;
    wealth = std::max(0.0f, wealth - cost);
    domestic_budget = 0.0f;
    expansion_budget = 0.0f;
    return true;
}

inline void spend_direct_wealth(float& wealth, float& domestic_budget, float& expansion_budget, float cost)
{
    if (!std::isfinite(wealth) || wealth < 0.0f)
        wealth = 0.0f;
    if (std::isfinite(cost) && cost > 0.0f)
        wealth = std::max(0.0f, wealth - cost);
    domestic_budget = 0.0f;
    expansion_budget = 0.0f;
}

// ---------------- F9 Influence UI: readable NPC nation labels & action flags (BUG-1555) ----------------
inline const char* classify_civ_color(float r, float g, float b)
{
    if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b))
        return "";
    float mx = std::max({r, g, b});
    float mn = std::min({r, g, b});
    float delta = mx - mn;
    if (mx < 0.08f)
        return "Dark";
    if (delta < 0.12f) {
        if (mx > 0.78f)
            return "White";
        return "Gray";
    }
    float hue = 0.0f;
    if (mx == r)
        hue = 60.0f * std::fmod(((g - b) / delta) + 6.0f, 6.0f);
    else if (mx == g)
        hue = 60.0f * (((b - r) / delta) + 2.0f);
    else
        hue = 60.0f * (((r - g) / delta) + 4.0f);

    if (hue < 18.0f || hue >= 340.0f)
        return (mx < 0.55f && mn < 0.2f) ? "Crimson" : "Red";
    if (hue < 45.0f)
        return (mx < 0.55f) ? "Brown" : "Orange";
    if (hue < 72.0f)
        return "Yellow";
    if (hue < 160.0f)
        return "Green";
    if (hue < 200.0f)
        return "Teal";
    if (hue < 255.0f)
        return "Blue";
    if (hue < 300.0f)
        return "Purple";
    return "Pink";
}

inline const char* classify_civ_color_ru(float r, float g, float b)
{
    const char* en = classify_civ_color(r, g, b);
    if (!en || !en[0])
        return "";
    std::string s(en);
    if (s == "Dark") return "Темная";
    if (s == "White") return "Белая";
    if (s == "Gray") return "Серая";
    if (s == "Crimson") return "Багровая";
    if (s == "Red") return "Красная";
    if (s == "Brown") return "Коричневая";
    if (s == "Orange") return "Оранжевая";
    if (s == "Yellow") return "Желтая";
    if (s == "Green") return "Зеленая";
    if (s == "Teal") return "Бирюзовая";
    if (s == "Blue") return "Синяя";
    if (s == "Purple") return "Фиолетовая";
    if (s == "Pink") return "Розовая";
    return en;
}

inline int vehicle_design_specialty(uint32_t design_id)
{
    switch (design_id) {
    case 0x7D433FADu: // Military Land
    case 0x8F963DCBu: // Military Sea (EP1 table 0x0147496C)
    case 0x441CD3E6u: // Military Air (EP1 table 0x0147496C)
        return kCitySpecMilitary;
    case 0x9AD7D4AAu: // Religious Land
    case 0x1F2A25B6u: // Religious Sea (EP1 table 0x0147496C)
    case 0x449C040Fu: // Religious Air (EP1 table 0x0147496C)
        return kCitySpecReligious;
    case 0xF670AA43u: // Economic Land
    case 0x2A5147A9u: // Economic Sea (EP1 table 0x0147496C)
    case 0x1A4E0708u: // Economic Air (EP1 table 0x0147496C)
        return kCitySpecEconomic;
    default:
        return -1;
    }
}

inline int vehicle_design_loco(uint32_t design_id)
{
    switch (design_id) {
    case 0x7D433FADu: case 0x9AD7D4AAu: case 0xF670AA43u: return 0; // Land
    case 0x8F963DCBu: case 0x1F2A25B6u: case 0x2A5147A9u: return 1; // Sea (EP1 0x0147496C)
    case 0x441CD3E6u: case 0x449C040Fu: case 0x1A4E0708u: return 2; // Air (EP1 0x0147496C)
    default: return -1;
    }
}

// BUG-1688: Air vehicles unlock at civ level >= 3 (4+ cities in cCivilization::AddCity 0x00BF44B0).
inline bool civ_air_unlocked_level(int civ_level) { return civ_level >= 3; }

inline bool civ_air_unlocked_now(int civ_level, size_t cities)
{
    return civ_air_unlocked_level(civ_level) && cities >= 4;
}

inline bool vehicle_design_available(int loco, const uint32_t* key)
{
    return key && (loco != 2 || key[0] != 0);
}

inline bool is_air_vehicle_design(uint32_t design_id)
{
    return design_id == 0x441CD3E6u || design_id == 0x449C040Fu || design_id == 0x1A4E0708u;
}

// BUG-1688 / BUG-1690: cCity +0x32C harbor Vec3 is non-zero iff the city is coastal (RolloverCivCity 0x00E2BC14).
inline bool harbor_pos_is_coastal(const Vec3& harbor)
{
    return finite_vec3(harbor) && (harbor.x * harbor.x + harbor.y * harbor.y + harbor.z * harbor.z) > 0.01f;
}

inline const char* civ_specialty_name(int specialty)
{
    switch (specialty) {
    case 0: return "Military";
    case 1: return "Religious";
    case 2: return "Economic";
    default: return "";
    }
}

inline const char* civ_specialty_name_ru(int specialty)
{
    switch (specialty) {
    case 0: return "Военная";
    case 1: return "Религиозная";
    case 2: return "Торговая";
    default: return "";
    }
}

inline int parse_civ_specialty_arg(const char* s)
{
    if (!s)
        return -1;
    std::string lo;
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p)
        lo.push_back((char)std::tolower(*p));
    if (lo == "0" || lo == "mil" || lo == "military")
        return kCitySpecMilitary;
    if (lo == "1" || lo == "rel" || lo == "religious")
        return kCitySpecReligious;
    if (lo == "2" || lo == "eco" || lo == "econ" || lo == "economic")
        return kCitySpecEconomic;
    return -1;
}

constexpr double kStartingSpecPickWindow = 120.0; // GD-37: 120 s window after nation assignment/takeover

inline std::string specialty_hint(int sp)
{
    const char* sp_nm = i18n::tr(civ_specialty_name(sp), civ_specialty_name_ru(sp));
    char nb[256];
    std::snprintf(nb, sizeof nb, i18n::tr("F9 -> Rivals: %s. Change once in %d s, before buying a vehicle or taking a 2nd city."),
                  sp_nm[0] ? sp_nm : i18n::tr("Unknown"), (int)kStartingSpecPickWindow);
    return nb;
}

// BUG-1590 / GD-37: each player (Host or Guest) may change starting specialty AT MOST ONCE per Civ match,
// only while owning 1 city (their capital), within 120 s of takeover, and with 0 extra purchased specialty vehicles.
inline bool can_pick_starting_specialty(bool assigned, int owned_cities, int target_spec,
                                        bool already_picked = false, double elapsed_since_takeover = 0.0,
                                        int extra_specialty_vehicles = 0)
{
    if (!assigned || owned_cities != 1 || !valid_native_specialty(target_spec))
        return false;
    if (already_picked)
        return false;
    if (!std::isfinite(elapsed_since_takeover) || elapsed_since_takeover < 0.0 ||
        elapsed_since_takeover > kStartingSpecPickWindow)
        return false;
    if (extra_specialty_vehicles > 0)
        return false;
    return true;
}

struct StartingSpecialty {
    bool picked = false;
    bool locked = false;
    double takeover_at = -1.0;
    int extra_vehicles = 0;
    int pending_spec = -1; // One request per assignment, on both guest and host.

    bool busy() const { return picked || locked || pending_spec >= 0; }
    int take_pending() { return std::exchange(pending_spec, -1); }

    double elapsed(double now) const { return takeover_at >= 0.0 ? std::max(0.0, now - takeover_at) : 0.0; }

    void on_world_change(bool keep_assignment, uint8_t hosted_guest, auto resolve)
    {
        if (keep_assignment)
            return;
        // A guest still on this planet needs the rejection before we lose the requested specialty.
        if (hosted_guest && pending_spec >= 0)
            resolve(hosted_guest, false);
        *this = {};
    }
};

struct CivNpcSnapshot {
    uint32_t pol_id = 0;
    int specialty = -1; // 0=Military, 1=Religious, 2=Economic, -1=unknown
    int cities = 0;
    bool has_color = false;
    float color_r = 0.0f;
    float color_g = 0.0f;
    float color_b = 0.0f;
    float viewer_rel = 0.0f;
    bool any_rival_turnable = false;
};

struct CivNpcUiItem {
    uint32_t npc_id = 0;
    std::string label;
    bool allied = false;
    bool hostile = false;
    bool can_turn = false;
    bool can_protect = false;
    bool can_smooth = false;
};

inline std::string format_civ_npc_label_loc(const CivNpcSnapshot& s, int ordinal, bool ru)
{
    const char* col = s.has_color ? (ru ? classify_civ_color_ru(s.color_r, s.color_g, s.color_b)
                                        : classify_civ_color(s.color_r, s.color_g, s.color_b))
                                  : "";
    const char* spec = ru ? civ_specialty_name_ru(s.specialty) : civ_specialty_name(s.specialty);
    std::string name;
    if (col[0] && spec[0])
        name = std::string(col) + " " + spec;
    else if (col[0])
        name = std::string(col) + (ru ? " нация" : " Nation");
    else if (spec[0])
        name = std::string(spec) + (ru ? " нация #" : " Nation #") + std::to_string(ordinal);
    else
        name = (ru ? "Нация #" : "Nation #") + std::to_string(ordinal);

    char tail[64];
    float rel = clamp_rel(s.viewer_rel);
    if (s.cities > 0) {
        if (ru) {
            const char* noun = (s.cities % 10 == 1 && s.cities % 100 != 11)
                                   ? "город"
                                   : ((s.cities % 10 >= 2 && s.cities % 10 <= 4 &&
                                       (s.cities % 100 < 12 || s.cities % 100 > 14))
                                          ? "города"
                                          : "городов");
            snprintf(tail, sizeof tail, " (%d %s, %+.1f)", s.cities, noun, rel);
        } else {
            snprintf(tail, sizeof tail, " (%d %s, %+.1f)", s.cities, s.cities == 1 ? "city" : "cities", rel);
        }
    } else {
        snprintf(tail, sizeof tail, " (%+.1f)", rel);
    }
    return name + tail;
}

inline std::string format_civ_npc_label(const CivNpcSnapshot& s, int ordinal)
{
    return format_civ_npc_label_loc(s, ordinal, false);
}

inline std::vector<CivNpcUiItem> build_civ_npc_ui_list(std::vector<CivNpcSnapshot> snaps, bool has_rival, bool ru = false)
{
    std::sort(snaps.begin(), snaps.end(), [](const CivNpcSnapshot& a, const CivNpcSnapshot& b) {
        if (std::fabs(a.viewer_rel - b.viewer_rel) > 1e-3f)
            return a.viewer_rel > b.viewer_rel;
        return a.pol_id < b.pol_id;
    });
    std::vector<CivNpcUiItem> out;
    out.reserve(snaps.size());
    int ord = 1;
    for (const auto& s : snaps) {
        if (!s.pol_id)
            continue;
        float rel = clamp_rel(s.viewer_rel);
        CivNpcUiItem item;
        item.npc_id = s.pol_id;
        item.label = format_civ_npc_label_loc(s, ord++, ru);
        item.allied = rel >= kNpcAllyThreshold;
        item.hostile = rel <= kNpcHostileThreshold;
        item.can_turn = has_rival && s.any_rival_turnable;
        item.can_protect = item.allied;
        item.can_smooth = rel < (kNpcRelMax - 0.05f);
        out.push_back(std::move(item));
    }
    return out;
}

// ---------------- Alliance money/spice gift validation ----------------
inline bool can_send_gift(uint8_t from, uint8_t to, bool is_allied, GiftKind kind, float amount, float sender_wealth)
{
    if (from >= kMaxPlayers || to >= kMaxPlayers || from == to)
        return false;
    if (!is_allied)
        return false;
    if (kind != GiftKind::Money && kind != GiftKind::Spice)
        return false;
    if (!std::isfinite(amount) || amount < kMinGiftAmount || amount > kMaxGiftAmount)
        return false;
    if (!std::isfinite(sender_wealth) || sender_wealth < amount)
        return false;
    return true;
}

// ---------------- 11.3.4 / 11.5: Stage end (>50% NPC cities) ----------------
struct CityCounts {
    int total_cities[kMaxPlayers] = {};     // all cities owned by player's nation (capital + conquered)
    int non_cap_cities[kMaxPlayers] = {};   // conquered/subjugated non-capital cities owned by player
    float wealth[kMaxPlayers] = {};         // tie-breaker when no free NPC city remains
    bool present[kMaxPlayers] = {};
    int free_npc_cities = 0;                // cities currently owned by non-player NPC nations
    int total_contestable = 0;              // free_npc_cities + sum(non_cap_cities)
    int expansion_sites_left = 0;           // unspawned city sites remaining in cCivExpansion (+0xB0)
    bool allow_zero_contestable = true;     // H12-C2: allow tie-breaker when all non-capital cities are gone

    void count_city(int owner, bool protected_capital)
    {
        if (owner >= 0 && owner < kMaxPlayers) {
            ++total_cities[owner];
            if (!protected_capital)
                ++non_cap_cities[owner];
        } else if (!protected_capital) {
            ++free_npc_cities;
        }
        if (!protected_capital)
            ++total_contestable;
    }
};

struct StageWinEval {
    bool has_winner = false;
    uint8_t winner = 255;
    bool all_npc_taken = false;
    bool qualified[kMaxPlayers] = {}; // every player that meets the >50% condition
};

inline int cities_needed_to_win(int total_contestable)
{
    return total_contestable > 0 ? (total_contestable / 2) + 1 : 1;
}

inline bool should_show_planet_won(bool transition_ready, bool draft_active, bool already_shown)
{
    return transition_ready && !draft_active && !already_shown;
}

inline float player_relation_native_score(rivals::Relation r)
{
    return (r == rivals::Relation::Ally) ? 8.0f : (r == rivals::Relation::War ? -8.0f : 0.0f);
}

// Native Civ comm-screen hostility/war events (FUN_00cff010: insult, demand tribute/threaten, declare war,
// broken alliance, superweapon hostility 0x05776D99) that unilaterally declare Rivals War when used against a
// Neutral rival player. Note: 0x0526E4E5 is Compliment (positive) and must never declare war (BUG-1639/BUG-1664).
inline bool is_native_civ_war_event(uint32_t event_id)
{
    return event_id == 0x0526E4FEu || event_id == 0x0526E50Eu || event_id == 0x0526E512u || event_id == 0x05ADB0AAu ||
           event_id == 0x05776D99u;
}

inline StageWinEval evaluate_stage_win(const CityCounts& c)
{
    StageWinEval out;
    int remaining = c.expansion_sites_left > 0 ? c.expansion_sites_left : 0;
    int effective_contestable = c.total_contestable + remaining;
    // While cCivExpansion still has unspawned city sites, never declare a phantom winner on a fresh planet
    // (0 contestable cities after 45 s, or a single newly spawned NPC city before rivals can contest).
    if (remaining > 0 && c.total_contestable < 2)
        return out;
    if (effective_contestable <= 0 && !(c.free_npc_cities == 0 && remaining == 0 && c.allow_zero_contestable))
        return out;
    // GD-14: count unspawned expansion sites in total contestable cities so >50% majority is computed against
    // the full planet (prevents winning at 2/2 while 6 NPC cities have not spawned yet).
    int need = cities_needed_to_win(effective_contestable);
    int best_non_cap = -1;
    int best_total = -1;
    float best_wealth = -1.0f;
    uint8_t best_pid = 255;

    for (int i = 0; i < kMaxPlayers; i++) {
        if (!c.present[i])
            continue;
        if (effective_contestable > 0 && c.non_cap_cities[i] >= need) {
            out.qualified[i] = true;
            if (!out.has_winner || c.non_cap_cities[i] > c.non_cap_cities[out.winner]) {
                out.has_winner = true;
                out.winner = (uint8_t)i;
            }
        }
        bool better = false;
        if (best_pid == 255)
            better = true;
        else if (c.non_cap_cities[i] != best_non_cap)
            better = c.non_cap_cities[i] > best_non_cap;
        else if (c.total_cities[i] != best_total)
            better = c.total_cities[i] > best_total;
        else if (c.wealth[i] > best_wealth + 0.5f)
            better = true;
        if (better) {
            best_pid = (uint8_t)i;
            best_non_cap = c.non_cap_cities[i];
            best_total = c.total_cities[i];
            best_wealth = c.wealth[i];
        }
    }

    // GD-14: require remaining == 0 before falling back to the free_npc_cities == 0 tiebreaker.
    if (!out.has_winner && c.free_npc_cities == 0 && remaining == 0 && best_pid != 255) {
        out.has_winner = true;
        out.winner = best_pid;
        out.all_npc_taken = true;
        out.qualified[best_pid] = true;
    }
    return out;
}

// ---------------- 11.6: Civ Draft items (vehicle & building designs) ----------------
struct DraftDesignSpec {
    uint32_t design_id;
    uint8_t kind; // 1 = vehicle, 2 = building
    const char* label;
};

inline const std::vector<DraftDesignSpec>& civ_draft_specs()
{
    static const std::vector<DraftDesignSpec> kSpecs = {
        {0x7D433FADu, 1, "Military Land Vehicle"},
        {0x9AD7D4AAu, 1, "Religious Land Vehicle"},
        {0xF670AA43u, 1, "Economic Land Vehicle"},
        {0x8F963DCBu, 1, "Military Sea Vehicle"},
        {0x1F2A25B6u, 1, "Religious Sea Vehicle"},
        {0x2A5147A9u, 1, "Economic Sea Vehicle"},
        {0x441CD3E6u, 1, "Military Air Vehicle"},
        {0x449C040Fu, 1, "Religious Air Vehicle"},
        {0x1A4E0708u, 1, "Economic Air Vehicle"},
        {0x4E3F7777u, 2, "House Building"},
        {0x47C10953u, 2, "Factory Building"},
        {0x72C49181u, 2, "Entertainment Building"},
        {0x99E92F05u, 2, "City Hall Building"},
    };
    return kSpecs;
}

inline std::vector<rivals::Draft::Item> build_civ_draft_items(const std::vector<uint32_t>& available_design_ids)
{
    std::vector<rivals::Draft::Item> items;
    for (const auto& sp : civ_draft_specs()) {
        if (!available_design_ids.empty() &&
            std::find(available_design_ids.begin(), available_design_ids.end(), sp.design_id) ==
                available_design_ids.end())
            continue;
        items.push_back({sp.design_id, sp.kind, sp.label});
        if ((int)items.size() >= rivals::kMaxDraftItems)
            break;
    }
    if (items.empty()) {
        // Fallback: core starter set so a Civ draft always has copyable items
        items.push_back({0x7D433FADu, 1, "Military Land Vehicle"});
        items.push_back({0x4E3F7777u, 2, "House Building"});
        items.push_back({0x47C10953u, 2, "Factory Building"});
        items.push_back({0x72C49181u, 2, "Entertainment Building"});
    }
    return items;
}

// BUG-1784 (CIV-12): Mask enemy wealth on the wire and in F9 UI for non-self, non-allied viewers.
inline bool can_see_player_wealth(uint8_t viewer, uint8_t target, bool allied)
{
    return viewer == target || allied;
}

inline std::array<PlayerNation, kMaxPlayers> mask_assign_for_peer(
    const std::array<PlayerNation, kMaxPlayers>& nations, uint8_t peer,
    const std::array<bool, kMaxPlayers>& allied_with_peer)
{
    auto masked = nations;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!masked[i].assigned)
            continue;
        if (!can_see_player_wealth(peer, (uint8_t)i, allied_with_peer[i]))
            masked[i].wealth = 0.0f;
    }
    return masked;
}

// ---------------- Wire payloads inside MSG_RIVALS_FACTION (Stage::Civ) ----------------
// SK_ASSIGN (1): u8 count, count * {u8 pid, u32 pol_id, f32 cap_x, f32 cap_y, f32 cap_z, f32 wealth},
// followed by optional count * u8 cap_specialty (0=Mil, 1=Rel, 2=Eco, 0xFF=unknown; BUG-1563),
// followed by optional 2-byte tail {0x50, u8 can_pick_spec_mask} (BUG-2031; backward compatible).
inline void write_assign(net::Writer& w, const std::array<PlayerNation, kMaxPlayers>& nations)
{
    uint8_t n = 0;
    bool write_pick_mask = false;
    uint8_t pick_mask = 0;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!nations[i].assigned)
            continue;
        n++;
        if (nations[i].has_can_pick_spec || !nations[i].can_pick_spec)
            write_pick_mask = true;
        if (nations[i].can_pick_spec)
            pick_mask |= (uint8_t)(1u << i);
    }
    w.u8(n);
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!nations[i].assigned)
            continue;
        w.u8(nations[i].player_id);
        w.u32(nations[i].pol_id);
        w.f32(nations[i].cap_pos.x);
        w.f32(nations[i].cap_pos.y);
        w.f32(nations[i].cap_pos.z);
        w.f32(nations[i].wealth);
    }
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!nations[i].assigned)
            continue;
        w.u8(valid_native_specialty(nations[i].cap_specialty) ? (uint8_t)nations[i].cap_specialty : 0xFFu);
    }
    if (write_pick_mask) {
        w.u8(0x50u);
        w.u8(pick_mask);
    }
}

inline bool read_assign(net::Reader& r, std::array<PlayerNation, kMaxPlayers>& out)
{
    uint8_t n = r.u8();
    if (!r.ok() || n > kMaxPlayers)
        return false;
    std::array<PlayerNation, kMaxPlayers> tmp{};
    for (int i = 0; i < kMaxPlayers; i++)
        tmp[i].player_id = (uint8_t)i;
    uint8_t order[kMaxPlayers] = {};
    for (uint8_t i = 0; i < n; i++) {
        uint8_t pid = r.u8();
        uint32_t pol = r.u32();
        float x = r.f32(), y = r.f32(), z = r.f32(), wealth = r.f32();
        if (!r.ok() || pid >= kMaxPlayers || !pol || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
            !std::isfinite(wealth))
            return false;
        tmp[pid] = {pid, pol, {x, y, z}, wealth, true, -1, true, false};
        order[i] = pid;
    }
    if (r.left() >= n) {
        for (uint8_t i = 0; i < n; i++) {
            uint8_t sp = r.u8();
            if (!r.ok())
                return false;
            tmp[order[i]].cap_specialty = sp <= (uint8_t)kCitySpecEconomic ? (int8_t)sp : (int8_t)-1;
        }
    }
    if (r.left() >= 2) {
        uint8_t tag = r.u8();
        uint8_t mask = r.u8();
        if (r.ok() && tag == 0x50u) {
            for (int i = 0; i < kMaxPlayers; i++) {
                if (!tmp[i].assigned)
                    continue;
                tmp[i].can_pick_spec = (mask & (1u << i)) != 0;
                tmp[i].has_can_pick_spec = true;
            }
        }
    }
    out = tmp;
    return true;
}

// SK_NPC_RELS (2): u8 target_pid, u8 count, count * {u32 npc_pol, f32 score}
inline void write_npc_rels(net::Writer& w, uint8_t target_pid, const NpcRelationTable& tbl)
{
    w.u8(target_pid);
    uint8_t n = (uint8_t)std::min<size_t>(tbl.scores.size(), 64);
    w.u8(n);
    uint8_t written = 0;
    for (const auto& [pol, arr] : tbl.scores) {
        if (written >= n)
            break;
        w.u32(pol);
        w.f32(target_pid < kMaxPlayers ? arr[target_pid] : 0.0f);
        written++;
    }
}

inline bool read_npc_rels(net::Reader& r, uint8_t& target_pid, std::vector<std::pair<uint32_t, float>>& rows)
{
    target_pid = r.u8();
    uint8_t n = r.u8();
    if (!r.ok() || target_pid >= kMaxPlayers || n > 64)
        return false;
    rows.clear();
    rows.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
        uint32_t pol = r.u32();
        float score = r.f32();
        if (!r.ok() || !pol || !std::isfinite(score))
            return false;
        rows.push_back({pol, clamp_rel(score)});
    }
    return true;
}

// SK_GIFT (3): u8 target_pid, u8 gift_kind, f32 amount
struct GiftMsg {
    uint8_t target_pid = 0;
    GiftKind kind = GiftKind::Money;
    float amount = 0.0f;
};

inline void write_gift(net::Writer& w, const GiftMsg& g)
{
    w.u8(g.target_pid);
    w.u8((uint8_t)g.kind);
    w.f32(g.amount);
}

inline bool read_gift(net::Reader& r, GiftMsg& out)
{
    uint8_t t = r.u8();
    uint8_t k = r.u8();
    float amt = r.f32();
    if (!r.ok() || t >= kMaxPlayers || (k != (uint8_t)GiftKind::Money && k != (uint8_t)GiftKind::Spice) ||
        !std::isfinite(amt) || amt <= 0.0f || amt > kMaxGiftAmount)
        return false;
    out = {t, (GiftKind)k, amt};
    return true;
}

// SK_DRAFT_APPLY (7): u8 target_pid, u32 design_id, u32 key[3], optional trailing u8 winner_pid (255 = legacy/fallback)
struct DraftApplyMsg {
    uint8_t target_pid = 0;
    uint32_t design_id = 0;
    uint32_t key[3] = {0, 0, 0};
    uint8_t winner_pid = 255;
};

inline void write_draft_apply(net::Writer& w, const DraftApplyMsg& m)
{
    w.u8(m.target_pid);
    w.u32(m.design_id);
    w.u32(m.key[0]);
    w.u32(m.key[1]);
    w.u32(m.key[2]);
    if (m.winner_pid < kMaxPlayers)
        w.u8(m.winner_pid);
}

inline bool read_draft_apply(net::Reader& r, DraftApplyMsg& out)
{
    uint8_t t = r.u8();
    uint32_t did = r.u32();
    uint32_t k0 = r.u32(), k1 = r.u32(), k2 = r.u32();
    if (!r.ok() || t >= kMaxPlayers || !did)
        return false;
    uint8_t wp = 255;
    if (r.left() >= 1) {
        uint8_t raw_wp = r.u8();
        if (!r.ok())
            return false;
        if (raw_wp < kMaxPlayers)
            wp = raw_wp;
    }
    out = {t, did, {k0, k1, k2}, wp};
    return true;
}

// kSkDiploGift (17): u8 target_pid, f32 amount (BUG-1581: vanilla diplomacy gift relay)
struct DiploGiftMsg {
    uint8_t target_pid = 0;
    float amount = 0.0f;
};

struct AwayGift { uint8_t from; GiftMsg g; };
struct AwayDiploGift { uint8_t from; DiploGiftMsg dg; };

// BUG-1929: A queued gift reserves only the cached wealth. Cancel either direction
// on slot departure and release the reservation for any surviving sender.
inline void cancel_away_gifts(std::vector<AwayGift>& gifts, std::vector<AwayDiploGift>& diplo,
                              std::array<PlayerNation, kMaxPlayers>& nations, uint8_t pid)
{
    auto cancel = [&](uint8_t from, const auto& gift) {
        if (from == pid)
            return true;
        if (gift.target_pid != pid)
            return false;
        if (from < kMaxPlayers && nations[from].assigned)
            nations[from].wealth += gift.amount;
        return true;
    };
    std::erase_if(gifts, [&](const AwayGift& x) { return cancel(x.from, x.g); });
    std::erase_if(diplo, [&](const AwayDiploGift& x) { return cancel(x.from, x.dg); });
}

// BUG-2222: Pure mod-memory departure settlement for Civ Rivals (safe inside kPlayerLeave with
// game_ok = false so same-pass Leave+Join slot reuse cannot cancel gift refunds, prompt clears,
// or Influence cooldown resets). Captures pending trade-prompt native clears for game-phase flush.
struct TradePromptClear {
    uint32_t speaker_pol = 0;
    void* target_city = nullptr;
};

template <class PromptMap, class NpcOfferMap, class CooldownMap, class DiploSpends, class CommActions, class NpcInfs>
inline void settle_player_departure_state(uint8_t pid, std::vector<AwayGift>& away_gifts,
                                          std::vector<AwayDiploGift>& away_diplo_gifts,
                                          std::array<PlayerNation, kMaxPlayers>& nations,
                                          PromptMap& pending_trade_prompts, NpcOfferMap& pending_npc_offers,
                                          double (&last_gift_inf_at)[kMaxPlayers],
                                          double (&last_allied_trade_inf_at)[kMaxPlayers],
                                          double (&last_trade_delivery_inf_at)[kMaxPlayers],
                                          double (&last_gift_pair_at)[kMaxPlayers][kMaxPlayers],
                                          int& pending_spec, DiploSpends& away_diplo_spends,
                                          CommActions& away_comm_actions, NpcInfs& away_npc_infs,
                                          CooldownMap& npc_offer_cooldown,
                                          std::vector<TradePromptClear>& trade_clears_out)
{
    if (pid == 0 || pid >= kMaxPlayers)
        return;
    cancel_away_gifts(away_gifts, away_diplo_gifts, nations, pid);
    for (auto it = pending_trade_prompts.begin(); it != pending_trade_prompts.end();) {
        if (it->second.target_pid == pid) {
            if (it->second.target_city.p)
                trade_clears_out.push_back({it->first, it->second.target_city.p});
            it = pending_trade_prompts.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(pending_npc_offers, [pid](const auto& it) { return it.second.target_pid == pid; });
    last_gift_inf_at[pid] = -100.0;
    last_allied_trade_inf_at[pid] = -100.0;
    last_trade_delivery_inf_at[pid] = -100.0;
    for (int j = 0; j < kMaxPlayers; j++) {
        last_gift_pair_at[pid][j] = -1000.0;
        last_gift_pair_at[j][pid] = -1000.0;
    }
    pending_spec = -1;
    std::erase_if(away_diplo_spends, [pid](const auto& x) { return x.from == pid; });
    std::erase_if(away_comm_actions, [pid](const auto& x) { return x.from == pid; });
    std::erase_if(away_npc_infs, [pid](const auto& x) { return x.actor == pid || x.rival_id == pid; });
    for (auto it = npc_offer_cooldown.begin(); it != npc_offer_cooldown.end();)
        it = (it->first.first == pid) ? npc_offer_cooldown.erase(it) : std::next(it);
}

// BUG-2222: Revalidate world/epoch and original nation identity before executing deferred native cleanup.
inline bool should_apply_deferred_leave_nation_cleanup(uint32_t captured_world_serial, uint32_t cur_world_serial,
                                                       uint32_t captured_civ_epoch, uint32_t cur_civ_epoch,
                                                       uint32_t pol, int current_owner_of_pol)
{
    if (captured_world_serial != cur_world_serial || captured_civ_epoch != cur_civ_epoch)
        return false;
    return pol != 0 && current_owner_of_pol < 0;
}

inline void write_diplo_gift(net::Writer& w, const DiploGiftMsg& m)
{
    w.u8(m.target_pid);
    w.f32(m.amount);
}

inline bool read_diplo_gift(net::Reader& r, DiploGiftMsg& out)
{
    uint8_t t = r.u8();
    float amt = r.f32();
    if (!r.ok() || t >= kMaxPlayers || !std::isfinite(amt) || amt <= 0.0f || amt > kMaxGiftAmount)
        return false;
    out = {t, amt};
    return true;
}

// kSkSpecPick (18): u8 specialty (0=Military, 1=Religious, 2=Economic; BUG-1590)
struct SpecPickMsg {
    uint8_t specialty = 0;
};

inline void write_spec_pick(net::Writer& w, const SpecPickMsg& m) { w.u8(m.specialty); }

inline bool read_spec_pick(net::Reader& r, SpecPickMsg& out)
{
    uint8_t sp = r.u8();
    if (!r.ok() || !valid_native_specialty((int)sp))
        return false;
    out = {sp};
    return true;
}

inline bool receive_spec_pick(net::Reader& r, StartingSpecialty& start, uint8_t from, auto reply)
{
    SpecPickMsg msg;
    if (!read_spec_pick(r, msg) || r.left())
        return false;
    if (start.pending_spec >= 0) {
        // A guest returning from the menu may be waiting for a different specialty.
        reply(from, msg.specialty, false);
        return false;
    }
    start.pending_spec = msg.specialty;
    return true;
}

// The reverse direction of kSkSpecPick echoes the request plus the host's decision.
// A periodic SK_ASSIGN alone may predate the request and cannot acknowledge it.
inline void write_spec_result(net::Writer& w, int spec, bool accepted)
{
    write_spec_pick(w, {(uint8_t)spec});
    w.u8(accepted);
}

inline bool apply_spec_result(net::Reader& r, StartingSpecialty& start)
{
    SpecPickMsg msg;
    if (!read_spec_pick(r, msg) || r.left() != 1 || start.pending_spec != msg.specialty)
        return false;
    const uint8_t accepted = r.u8();
    if (accepted > 1)
        return false;
    start.pending_spec = -1;
    start.picked = accepted != 0;
    return true;
}

// kSkDiploSpend (19): f32 amount (BUG-1612: vanilla diplomacy SpendMoney relay for mercenary hires, tribute, peace, NPC gifts)
struct DiploSpendMsg {
    float amount = 0.0f;
};

inline void write_diplo_spend(net::Writer& w, const DiploSpendMsg& m) { w.f32(m.amount); }

inline bool read_diplo_spend(net::Reader& r, DiploSpendMsg& out)
{
    float amt = r.f32();
    if (!r.ok() || !std::isfinite(amt) || amt <= 0.0f || amt > kMaxGiftAmount)
        return false;
    out = {amt};
    return true;
}

// kSkSwAck (20): u8 sw_type (0..11; RTS-13: host -> guest ACK that CMD_SUPER fired so guest starts cooldown)
struct SwAckMsg {
    uint8_t sw_type = 0;
};

inline void write_sw_ack(net::Writer& w, const SwAckMsg& m) { w.u8(m.sw_type); }

inline bool read_sw_ack(net::Reader& r, SwAckMsg& out)
{
    uint8_t t = r.u8();
    if (!r.ok() || t > 11)
        return false;
    out = {t};
    return true;
}

inline bool can_apply_diplo_spend(uint8_t from, float amount, float sender_wealth)
{
    if (from == 0 || from >= kMaxPlayers)
        return false;
    if (!std::isfinite(amount) || amount <= 0.0f || amount > kMaxGiftAmount)
        return false;
    return std::isfinite(sender_wealth) && sender_wealth >= 0.0f;
}

// ---------------- BUG-1640: Native Civ comm actions, trade route prompts, and pie commands ----------------
enum class PieOp : uint8_t {
    SellBuilding = 1,
    RepairTurret = 2,
    RepairBuilding = 3,
    DemolishBuilding = 4,
};

struct PieActionMsg {
    PieOp op = PieOp::SellBuilding;
    uint8_t ci = 0;
    uint32_t noun = 0;
    Vec3 pos{};
};

inline void write_pie_action(net::Writer& w, const PieActionMsg& m)
{
    w.u8(kCmdPieAction);
    w.u8((uint8_t)m.op);
    w.u8(m.ci);
    w.u32(m.noun);
    w.f32(m.pos.x);
    w.f32(m.pos.y);
    w.f32(m.pos.z);
}

inline bool read_pie_action(net::Reader& r, PieActionMsg& out)
{
    uint8_t op = r.u8();
    uint8_t ci = r.u8();
    uint32_t noun = r.u32();
    Vec3 pos{r.f32(), r.f32(), r.f32()};
    if (!r.ok() || op < 1 || op > 4 || !finite_vec3(pos))
        return false;
    out = {(PieOp)op, ci, noun, pos};
    return true;
}

// EP1 0x00CFFCA3..0x00CFFD75: Economic City-Buy discrete bid tiers (32k/24k/16k/8k/4k), acceptance floor
// (real_price - 1200.0f), and BuyCityUnder (0x0526E50A, -1.0f) / BuyCityOver (0x0526E4F5, +2.0f) diplo events.
constexpr uint32_t kEventBuyCityUnder = 0x0526E50Au;
constexpr uint32_t kEventBuyCityOver = 0x0526E4F5u;
constexpr float kBuyCityTiers[5] = {32000.0f, 24000.0f, 16000.0f, 8000.0f, 4000.0f};

struct BuyCityBidResult {
    bool accepted = false;
    float charge = 0.0f;
    uint32_t diplo_event = 0;
    float diplo_scale = 0.0f;
};

inline bool is_discrete_buy_city_tier(float price)
{
    if (!std::isfinite(price))
        return false;
    for (float tier : kBuyCityTiers)
        if (std::fabs(price - tier) <= 0.5f)
            return true;
    return false;
}

inline BuyCityBidResult validate_buy_city_bid(float wire_price, float real_price)
{
    BuyCityBidResult out;
    if (!std::isfinite(real_price) || real_price <= 0.0f || !std::isfinite(wire_price) || wire_price < 0.0f)
        return out;
    // Legacy/debug callers passing 0.0f or exact real_price pay real_price with no under/over diplo event.
    if (wire_price == 0.0f) {
        out.accepted = true;
        out.charge = real_price;
        return out;
    }
    if (!is_discrete_buy_city_tier(wire_price)) {
        if (std::fabs(wire_price - real_price) <= 1.0f) {
            out.accepted = true;
            out.charge = real_price;
        }
        return out;
    }
    // Snap to exact tier value and evaluate EP1 acceptance and diplomacy thresholds against real_price.
    float tier_val = wire_price;
    for (float tier : kBuyCityTiers) {
        if (std::fabs(wire_price - tier) <= 0.5f) {
            tier_val = tier;
            break;
        }
    }
    if (tier_val < real_price - 1200.0f)
        return out; // rejected underbid
    out.accepted = true;
    out.charge = tier_val;
    if (tier_val < real_price - 120.0f) {
        out.diplo_event = kEventBuyCityUnder;
        out.diplo_scale = -1.0f;
    } else if (tier_val >= real_price + 1200.0f) {
        out.diplo_event = kEventBuyCityOver;
        out.diplo_scale = 2.0f;
    }
    return out;
}

// Classifier for FUN_00CFF010 (CivCommAction_Apply) hashes relayed from Guest to Host (BUG-1640).
inline bool is_relayed_civ_comm_action(uint32_t act)
{
    switch (act) {
    case 0x91386D6Cu: // -0x6EC79294 Hire Nation to Attack
    case 0xE7977907u: // -0x186886F9 Accept NPC offer (+4000 cut trade)
    case 0x9F0FF4CBu: // -0x60F00B35 Accept NPC offer (+2000 ally & attack)
    case 0xD50A1A6Du: // -0x2AF5E593 Accept NPC offer (break trade favor)
    case 0x24E1525Du: // Accept NPC offer (join war)
    case 0x3EF09234u: // Accept NPC Surrender
    case 0x70C14C34u: // Compliment
    case 0x410C4A65u: // Gift 1000
    case 0x5EA6D3EDu: // Gift 2000
    case 0xD648ED4Du: // -0x29B712B3 Gift 4000
    case 0x23A2D684u: // Pay Tribute
    case 0x26B14441u: // Insult
    case 0x0764C336u: // Threaten 1
    case 0x764EA37Cu: // Threaten 2
    case 0x789418DCu: // Threaten 3
    case 0x6668560Eu: // City-buy accept 1
    case 0x8650BD5Bu: // -0x79AF42A5 City-buy accept 2
    case 0xBF3B803Au: // -0x40C47FC6 City-buy reject 1
    case 0x96508A98u: // -0x69AF7568 City-buy reject 2
    case 0xCADAC8A0u: // -0x35253760 Trade Route Accept
    case 0x1125D6A9u: // Trade Route Decline
    case 0x6BA64250u: // Dismiss Pending NPC Request
        return true;
    default:
        return false;
    }
}

// BUG-1781 (CIV-06): In Together mode, block Guest Comm Screen diplomacy actions before o_CivCommAction
// so Guests never burn Sporebucks with zero Host effect (keep Surrender, City-Buy, and Dismiss allowed).
inline bool together_guest_comm_blocked(uint32_t act)
{
    if (!is_relayed_civ_comm_action(act))
        return false;
    switch (act) {
    case 0x3EF09234u: // Accept NPC Surrender (relayed via kCmdCommSurrender)
    case 0x6668560Eu: // City-buy accept 1 (relayed via h_CityBuy -> CMD_BUYCITY)
    case 0x8650BD5Bu: // City-buy accept 2 (relayed via h_CityBuy -> CMD_BUYCITY)
    case 0xBF3B803Au: // City-buy reject 1
    case 0x96508A98u: // City-buy reject 2
    case 0x6BA64250u: // Dismiss Pending NPC Request
        return false;
    default:
        return true;
    }
}

// P0-15: Exact UpdateHolomessiah (SPCity.cpp:16136-16169, EP1 0x00BEAD00) spherical wave cone check for Fanatical
// Uprising (SW 5). Returns > 0.0f iff target_pos lies inside the expanding wave cap at elapsed `secs` (< 20 s).
inline float holomessiah_wave_dot(float cx, float cy, float cz, float min_alt, float secs, float tx, float ty, float tz)
{
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz) || !std::isfinite(min_alt) ||
        !std::isfinite(secs) || !std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz))
        return -1.0f;
    float inv = 1.0f / std::sqrt(cx * cx + cy * cy + cz * cz + 1e-8f);
    float fwd_x = cx * inv, fwd_y = cy * inv, fwd_z = cz * inv;
    float ang = secs * 0.05f * 1.5707964f;
    float s = (1.0f - std::cos(ang)) * min_alt * 2.1f;
    float px = cx - fwd_x * s, py = cy - fwd_y * s, pz = cz - fwd_z * s;
    float dx = tx - px, dy = ty - py, dz = tz - pz;
    float d = 1.0f / std::sqrt(dx * dx + dy * dy + dz * dz + 1e-8f);
    return (dx * fwd_x + dy * fwd_y + dz * fwd_z) * d;
}

// P0-15: Whether a Fanatical Uprising (SW 5) wave tick should apply f762=1 + Swarm VFX 0xBBC37988 + ForceChange.
inline bool holomessiah_should_affect_city(bool same_owner, bool capture_blocked, float wave_dot)
{
    return !same_owner && !capture_blocked && wave_dot > 0.0f;
}

// BUG-2074: Incoming NPC-initiated Civ diplomacy option-picker dialog IDs (file 0xDBF385BF) that should be
// suppressed on Guests in Together mode (where diplomacy is Host-controlled), while preserving NPC Surrender
// offers (0x6B6AD65E / 0xD9597CC9), City-Buy negotiation (0xE05D0481), and player-opened comm screens (0x942BFB93).
inline bool together_guest_suppressed_npc_comm_dialog(uint32_t dialog_id)
{
    switch (dialog_id) {
    case 0x18371572u: // NPC request to declare war on / attack another civ (0x00BF15F0 -> 0x00BF187D)
    case 0x1AA5BFF0u: // NPC diplomatic offer / favor request (0x00BF13B0 -> 0x00BF15B2)
    case 0x832B3AA4u: // NPC incoming trade route proposal (Civ_RequestTradeRoute 0x00BF04F9)
    case 0x6EECEEF0u: // NPC tribute demand (0x00BF75E0 -> 0x00BF782C)
    case 0x822E8DE4u: // NPC pending diplomatic request dialog 0 (0x00BF0950 -> 0x00BF09B7)
    case 0xA1566B04u: // NPC pending diplomatic request dialog 1 (0x00BF0950 -> 0x00BF09B0)
    case 0x2AB3E3ADu: // NPC pending diplomatic request dialog 2 (0x00BF0950 -> 0x00BF099D)
        return true;
    default:
        return false;
    }
}

struct CommActionMsg {
    uint32_t action_id = 0;
    uint32_t speaker_pol = 0;
    uint32_t target_pol = 0;
    uint8_t city_idx = 0xFF;
    float amount = 0.0f;
};

inline void write_comm_action(net::Writer& w, const CommActionMsg& m)
{
    w.u32(m.action_id);
    w.u32(m.speaker_pol);
    w.u32(m.target_pol);
    w.u8(m.city_idx);
    w.f32(m.amount);
}

inline bool read_comm_action(net::Reader& r, CommActionMsg& out)
{
    uint32_t act = r.u32();
    uint32_t sp = r.u32();
    uint32_t tp = r.u32();
    uint8_t ci = r.u8();
    float amt = r.f32();
    if (!r.ok() || !is_relayed_civ_comm_action(act) || !std::isfinite(amt) || amt < -kMaxGiftAmount ||
        amt > kMaxGiftAmount)
        return false;
    out = {act, sp, tp, ci, amt};
    return true;
}

struct TradePromptMsg {
    uint32_t sender_pol = 0;
    uint8_t city_idx = 0xFF;
};

inline void write_trade_prompt(net::Writer& w, const TradePromptMsg& m)
{
    w.u32(m.sender_pol);
    w.u8(m.city_idx);
}

inline bool read_trade_prompt(net::Reader& r, TradePromptMsg& out)
{
    uint32_t sp = r.u32();
    uint8_t ci = r.u8();
    if (!r.ok() || !sp || ci == 0xFF)
        return false;
    out = {sp, ci};
    return true;
}

// BUG-1681: Host temporarily inside an editor during an active Civ Rivals session queues incoming Rivals ops
// instead of dropping them or letting Influence bypass payment.
inline bool should_queue_host_away(bool fix_on, bool in_civ_session, bool is_host, bool connected,
                                   bool stage_is_rivals, bool in_editor)
{
    return fix_on && in_civ_session && is_host && connected && stage_is_rivals && in_editor;
}

// Pure helper for Civ guest city catch-up stall detection (BUG-1612): if expansion claims founded >= host_total
// while live city count stays strictly below host_total for >= 15 s (lost timed spawn callback), allow recovery.
inline bool city_catchup_stalled(int founded, size_t have, size_t host_total, double short_elapsed_s)
{
    return founded >= 0 && (size_t)founded >= host_total && have < host_total && short_elapsed_s >= 15.0;
}

// Persisted store codec for NationMemory (world record "civ.rivals_nations" v1, BUG-1581 / GD-37 / BUG-2031 / BUG-2238)
// Backward-compatible optional 5-byte tails:
//   0x53 + u32 bitmask: starting_specialty_picked flags (GD-37)
//   0x4C + u32 bitmask: spec_pick_locked flags (BUG-2031)
constexpr size_t kMaxSavedNations = 32;

struct SavedNationRow {
    std::string key;
    SavedNation nation;
};

// BUG-2238: Select one canonical bounded ordered set (<= kMaxSavedNations) shared by nation encoding,
// specialty bitmasks, and civ.rivals_nation owner markers.
// Priority: live assignments (`live_keys` and "host") first, then historical entries ordered by most
// recent store activity (`seen_by_key` descending), tie-broken deterministically by key ascending.
// The final vector is sorted by key ascending so v1 bitmasks align 1-to-1 with read_saved_nations.
inline std::vector<SavedNationRow> select_saved_nations_for_store(
    const NationMemory& mem, const std::set<std::string>& live_keys = {},
    const std::map<std::string, int64_t>& seen_by_key = {}, size_t max_rows = kMaxSavedNations)
{
    const size_t cap = std::min<size_t>(max_rows, kMaxSavedNations);
    std::vector<SavedNationRow> active;
    struct HistCand {
        std::string key;
        int64_t seen = 0;
        SavedNation nation;
    };
    std::vector<HistCand> historical;
    for (const auto& [k, sv] : mem.by_key) {
        if (k.empty() || !sv.pol_id || !finite_vec3(sv.cap_pos))
            continue;
        if (k == "host" || live_keys.count(k)) {
            active.push_back({k, sv});
        } else {
            auto sit = seen_by_key.find(k);
            int64_t seen = (sit == seen_by_key.end()) ? 0 : sit->second;
            historical.push_back({k, seen, sv});
        }
    }
    std::sort(historical.begin(), historical.end(), [](const HistCand& a, const HistCand& b) {
        if (a.seen != b.seen)
            return a.seen > b.seen;
        return a.key < b.key;
    });

    std::vector<SavedNationRow> out;
    out.reserve(std::min<size_t>(cap, active.size() + historical.size()));
    for (auto& row : active) {
        if (out.size() >= cap)
            break;
        out.push_back(std::move(row));
    }
    for (auto& cand : historical) {
        if (out.size() >= cap)
            break;
        out.push_back({std::move(cand.key), cand.nation});
    }
    std::sort(out.begin(), out.end(), [](const SavedNationRow& a, const SavedNationRow& b) {
        return a.key < b.key;
    });
    return out;
}

inline void write_saved_nations(net::Writer& w, const std::vector<SavedNationRow>& rows)
{
    // Defensively deduplicate and order by key ascending to match read_saved_nations's std::map bitmask order.
    std::map<std::string, SavedNation> ordered;
    for (const auto& row : rows) {
        if (ordered.size() >= kMaxSavedNations)
            break;
        if (!row.key.empty() && row.nation.pol_id && finite_vec3(row.nation.cap_pos))
            ordered[row.key] = row.nation;
    }
    uint8_t n = (uint8_t)ordered.size();
    w.u8(n);
    uint8_t written = 0;
    uint32_t spec_picked_mask = 0;
    uint32_t spec_locked_mask = 0;
    for (const auto& [k, sv] : ordered) {
        w.str8(k);
        w.u32(sv.pol_id);
        w.f32(sv.cap_pos.x);
        w.f32(sv.cap_pos.y);
        w.f32(sv.cap_pos.z);
        w.u8(valid_native_specialty(sv.cap_specialty) ? (uint8_t)sv.cap_specialty : 0xFFu);
        if (sv.starting_specialty_picked)
            spec_picked_mask |= (1u << written);
        if (sv.spec_pick_locked || sv.starting_specialty_picked)
            spec_locked_mask |= (1u << written);
        written++;
    }
    if (spec_picked_mask != 0) {
        w.u8(0x53u);
        w.u32(spec_picked_mask);
    }
    if (spec_locked_mask != 0) {
        w.u8(0x4Cu);
        w.u32(spec_locked_mask);
    }
}

inline void write_saved_nations(net::Writer& w, const NationMemory& mem)
{
    write_saved_nations(w, select_saved_nations_for_store(mem));
}

inline bool read_saved_nations(net::Reader& r, NationMemory& out)
{
    uint8_t n = r.u8();
    if (!r.ok() || n > 32)
        return false;
    NationMemory tmp;
    for (uint8_t i = 0; i < n; i++) {
        std::string k = r.str8();
        uint32_t pol = r.u32();
        Vec3 pos{r.f32(), r.f32(), r.f32()};
        uint8_t sp = r.u8();
        if (!r.ok() || k.empty() || !pol || !finite_vec3(pos))
            return false;
        int8_t sp8 = sp <= (uint8_t)kCitySpecEconomic ? (int8_t)sp : (int8_t)-1;
        tmp.by_key[k] = {pol, pos, sp8, false, false};
    }
    while (r.left() >= 5) {
        uint8_t tag = r.u8();
        uint32_t mask = r.u32();
        if (!r.ok())
            break;
        if (tag == 0x53u || tag == 0x4Cu) {
            uint8_t idx = 0;
            for (auto& [k, sv] : tmp.by_key) {
                (void)k;
                if (idx < 32 && (mask & (1u << idx))) {
                    if (tag == 0x53u)
                        sv.starting_specialty_picked = true;
                    sv.spec_pick_locked = true;
                }
                idx++;
            }
        } else {
            break;
        }
    }
    out = std::move(tmp);
    return true;
}

} // namespace civ_rivals_logic
