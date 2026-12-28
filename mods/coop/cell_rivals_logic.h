// Portable logic for Cell stage Rivals mode (WP-R2 of 0.8.0, BUG-1546, docs/11-rivals.md 11.3.1, 11.5, 11.6).
// No Windows or SporeKit dependencies so native Linux ASan/UBSan unit tests cover every rule and wire codec.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cell_logic.h"
#include "net/buffer.h"
#include "rivals_logic.h"

namespace cell_rivals_logic {

constexpr int32_t kCellFullFood = 1000;
constexpr int32_t kMaxFood = 2000;
constexpr int32_t kMaxDna = 100000;
constexpr int kCellParts = 13;
constexpr int kPvpMeatChunks = 3;
constexpr float kMeatDropRadius = 2.0f;
constexpr float kMeatDropSpeed = 2.5f;

// Stage-custom MSG_RIVALS_FACTION (81) subkinds for Stage::Cell (wire/rivals_faction.h SK_STAGE_CUSTOM = 16).
constexpr uint8_t kSubPvpKill = 16;          // victim guest -> host: rival cell killed at War, drop physical meat
constexpr uint8_t kSubFoodRollback = 17;     // host -> guest: chunk already eaten first by someone else, refund food
constexpr uint8_t kSubRestoreProgress = 18;  // host -> guest: restore persisted Cell Rivals food & unlocked parts after rejoin (BUG-1603)
constexpr uint8_t kSubPayoutAck = 19;        // guest -> host: ACK after applying Cell draft Creature DNA payout (EARLY-03)
constexpr uint8_t kSubPvpMeat = 20;          // host -> guests in solo pool: spawn rival PvP kill meat locally (BUG-1649)
constexpr uint8_t kSubCellCarryover = 21;    // host -> guest: final Cell parts & leftover Cell DNA for Cell->Creature transition
constexpr uint8_t kSubCellCarryoverAck = 22; // guest -> host: ACK after applying Cell->Creature carryover

// Optional trailing cause byte on kSubPvpKill (older guests omit it and default to direct).
constexpr uint8_t kPvpKillCauseDirect = 0;
constexpr uint8_t kPvpKillCausePoison = 1;

// Optional trailing flag byte on kSubRestoreProgress (after guest_world): exact restore lowers food and relocks Host-only parts.
constexpr uint8_t kRestoreFlagExact = 1;

// Operations carried by wire::rivals_faction::SK_DRAFT_APPLY (7) for Stage::Cell.
constexpr uint8_t kDraftOpUnlockPart = 1; // u32 part_idx (0..12)
constexpr uint8_t kDraftOpPayout = 2;     // u32 creature DNA payout amount

enum PartKind : uint8_t {
    kPartNone = 0,
    kPartMouth = 1,
    kPartMovement = 2,
    kPartWeapon = 3,
    kPartSensory = 4,
};

struct PartDesc {
    uint8_t index;
    PartKind kind;
    const char* name;
};

// SporeApp.exe table 0x01483DD8 (Simulator::Cell::CollectPart 0x00E5D7B0):
// Slots 0, 1, and 12 are unused in Spore; slots 2..11 are the 10 real unlockable Cell parts.
constexpr uint16_t kValidPartsMask = 0x0FFCu; // bits 2..11

inline constexpr bool is_valid_part_slot(int index)
{
    return index >= 2 && index <= 11;
}

// The 13 Cell part slots at cCellSerializableData +0x34 (SporeApp.exe table 0x01483DD8, CollectPart 0x00E5D7B0).
inline const PartDesc& part_desc(int index)
{
    static constexpr PartDesc kParts[kCellParts] = {
        {0, kPartNone, ""},
        {1, kPartNone, ""},
        {2, kPartMouth, "Jaw"},
        {3, kPartMouth, "Filter Mouth"},
        {4, kPartMouth, "Proboscis"},
        {5, kPartWeapon, "Poison"},
        {6, kPartWeapon, "Electric"},
        {7, kPartWeapon, "Spike"},
        {8, kPartMovement, "Cilia"},
        {9, kPartMovement, "Flagella"},
        {10, kPartMovement, "Jet"},
        {11, kPartSensory, "Eyes"},
        {12, kPartNone, ""},
    };
    if (index < 0 || index >= kCellParts)
        return kParts[0];
    return kParts[index];
}

// ---- Per-player bar, DNA and parts ----
inline float bar_fraction(int32_t food)
{
    if (food <= 0)
        return 0.0f;
    if (food >= kCellFullFood)
        return 1.0f;
    return (float)food / (float)kCellFullFood;
}

inline int bar_percent(int32_t food)
{
    if (food <= 0)
        return 0;
    if (food >= kCellFullFood)
        return 100;
    return (int)((int64_t)food * 100 / kCellFullFood);
}

inline bool bar_is_full(int32_t food) { return food >= kCellFullFood; }

inline uint16_t mask_from_states(const int* states, int count = kCellParts)
{
    if (!states || count <= 0)
        return 0;
    int n = std::min(count, kCellParts);
    uint16_t m = 0;
    for (int i = 0; i < n; i++)
        if (states[i] != 0)
            m |= (uint16_t)(1u << i);
    return m;
}

inline uint16_t popcount16(uint16_t mask)
{
    uint16_t n = 0;
    for (uint16_t v = mask; v; v &= (uint16_t)(v - 1))
        n++;
    return n;
}

// BUG-1822: In Cell Rivals, Host's SpawnLoot (0xE771D0) and SoftBodyLod (0xE78C00) consult Host's own
// S->unlockedParts[0..12] array to decide whether to drop or auto-destroy type-6 part fragments.
// Return the bitmask of part slots that Host has already unlocked while at least one connected Guest
// still lacks (unreported connected Guests conservatively need all parts until their first progress message).
inline uint16_t peer_needed_parts_mask(uint16_t host_mask, const uint16_t* guest_masks, const bool* guest_present,
                                       const bool* guest_reported, size_t n)
{
    constexpr uint16_t kAll = (uint16_t)((1u << kCellParts) - 1u);
    uint16_t needed_by_any_guest = 0;
    for (size_t i = 0; i < n; i++) {
        if (!guest_present || !guest_present[i])
            continue;
        uint16_t gmask = (guest_reported && guest_reported[i] && guest_masks) ? (uint16_t)(guest_masks[i] & kAll) : 0u;
        needed_by_any_guest |= (uint16_t)((~gmask) & kAll);
    }
    return (uint16_t)((host_mask & kAll) & needed_by_any_guest);
}

// BUG-1822 / BUG-1865: In Cell Rivals, decide whether a local avatar's kind 0x12 (CollectPart) interaction on a
// type-6 part fragment should be downgraded to contact push (1) so the shared fragment is preserved for peers.
// On Host: downgrade when Host already owns the part while at least one connected Guest still lacks it.
// On Guest: downgrade whenever the Guest already owns the part (zero benefit from destroying a shared fragment).
inline bool should_preserve_part_fragment(bool fix_on, bool rivals_active, bool is_host, int unlock_type,
                                          uint16_t peer_needed_mask, uint16_t local_owned_mask)
{
    if (!fix_on || !rivals_active || unlock_type < 0 || unlock_type >= kCellParts)
        return false;
    uint16_t bit = (uint16_t)(1u << unlock_type);
    if (is_host)
        return (peer_needed_mask & bit) != 0;
    return (local_owned_mask & bit) != 0;
}

// Rollback delta applied when a guest's bite arrived after someone else already ate the physical chunk.
// Returns a negative adjustment clamped so local food never drops below 0 (0 if nothing to roll back).
inline int32_t clamp_food_rollback(int32_t cur_food, int32_t delta)
{
    if (delta >= 0 || cur_food <= 0)
        return 0;
    int32_t neg = std::max(delta, -cur_food);
    return neg < 0 ? neg : 0;
}

// BUG-1538 / BUG-1552: after rolling back late food, cap spent DNA at DNAForFood(new_food) so the Cell editor budget
// never drops below 0 (preserving negative spent from selling starting parts).
inline int32_t clamp_spent_after_rollback(int32_t cur_spent, int32_t dna_for_food)
{
    if (dna_for_food < 0)
        return cur_spent;
    return std::min(cur_spent, dna_for_food);
}

// BUG-1552: when a guest wins Cell first and both catch-up and draft have completely finished, unlock the host's
// local Cell->Creature evolution bar (1000 food) if the host is still below 1000 so the party is never stranded.
inline bool should_unlock_host_stage_end(bool is_host, bool rivals_active, bool race_end_handled, bool stage_finished,
                                         bool catchup_active, bool draft_active, uint8_t winner, int32_t host_food,
                                         bool already_unlocked)
{
    if (!is_host || !rivals_active || !race_end_handled || !stage_finished || catchup_active || draft_active ||
        already_unlocked)
        return false;
    if (!rivals::valid_player(winner) || winner == 0)
        return false;
    return host_food < kCellFullFood;
}

// BUG-1807 (GD-53): when unlocking a losing Host's Cell->Creature evolve bar (food -> 1000) after a Guest win,
// add the unearned DNAForFood windfall to Host's spent ledger (S+0x2C) so Host's spendable Cell DNA budget does
// not jump above other losing Guests (while preserving legitimate part-sell refunds when cur_spent < 0).
inline int32_t host_unlock_adjusted_spent(int32_t cur_spent, int32_t dna_before, int32_t dna_after)
{
    if (dna_before < 0 || dna_after <= dna_before)
        return cur_spent;
    int64_t next = (int64_t)cur_spent + (int64_t)(dna_after - dna_before);
    if (next > (int64_t)dna_after)
        next = dna_after;
    return (int32_t)std::clamp<int64_t>(next, -kMaxDna, kMaxDna);
}

// BUG-1552: bits 4..6 of MSG_CELL_STATE cell flags carry the player owner ID (0..3) of a player's poison cloud
// (bit 4 = owner present, bits 5..6 = owner ID 0..3). Older guests ignore bits 4..7; older hosts leave bit 4 clear.
constexpr uint8_t kCloudFlagHasOwner = 0x10u;
constexpr uint8_t kCloudFlagOwnerShift = 5u;
constexpr uint8_t kCloudFlagOwnerMask = 0x03u;

inline uint8_t encode_cloud_owner_flags(uint8_t base_flags, uint8_t owner)
{
    if (!rivals::valid_player(owner))
        return base_flags;
    return (uint8_t)(base_flags | kCloudFlagHasOwner | ((owner & kCloudFlagOwnerMask) << kCloudFlagOwnerShift));
}

inline bool decode_cloud_owner_flags(uint8_t flags, uint8_t* out_owner)
{
    if ((flags & kCloudFlagHasOwner) == 0)
        return false;
    if (out_owner)
        *out_owner = (uint8_t)((flags >> kCloudFlagOwnerShift) & kCloudFlagOwnerMask);
    return true;
}

// BUG-1552: 3-4 player poison cloud PvP permission. In Cell Rivals, when the cloud owner is known, damage is allowed
// strictly when victim and cloud owner are at War (never self-damage, never hurting neutral players while at war with a
// third player). Falls back to `can_pvp_any` only when talking to an older host that omitted owner bits.
inline bool allow_poison_cloud_pvp(bool cell_rivals_active, uint8_t victim_id, bool has_owner, uint8_t owner_id,
                                   bool at_war_with_owner, bool can_pvp_any_now, bool together_allow)
{
    if (!cell_rivals_active)
        return together_allow;
    if (has_owner) {
        if (!rivals::valid_player(owner_id) || owner_id == victim_id)
            return false;
        return at_war_with_owner;
    }
    return can_pvp_any_now;
}

// BUG-1552 / BUG-1686: during Cell Rivals when host and guest world scales diverge by a growth tier (>2.2x or <0.45x;
// Spore scales worldScale ~3x per tier: 0.5 -> 1.5 -> 5.0 -> 15.0 ...), stop mirroring over-scaled host cells and let
// the guest play its own size-tier local pool so small cells drop edible meat and giant host-tier chunks never cause
// 0-DNA bites or late rollbacks, while same-tier scale lag (~1.37x) stays shared.
constexpr float kScaleDivergeHigh = 2.2f;
constexpr float kScaleDivergeLow = 0.45f;
constexpr float kScaleConvergeHigh = 1.5f;
constexpr float kScaleConvergeLow = 0.67f;

inline bool scale_diverged(float host_scale, float own_scale)
{
    if (!std::isfinite(host_scale) || !std::isfinite(own_scale) || host_scale <= 1e-6f || own_scale <= 1e-6f)
        return false;
    float r = host_scale / own_scale;
    return !std::isfinite(r) || r > kScaleDivergeHigh || r < kScaleDivergeLow;
}

inline bool should_use_local_pool(bool cell_rivals_active, float host_scale, float own_scale, bool currently_local)
{
    if (!cell_rivals_active)
        return false;
    if (!std::isfinite(host_scale) || !std::isfinite(own_scale) || host_scale <= 1e-6f || own_scale <= 1e-6f)
        return currently_local;
    float r = host_scale / own_scale;
    if (!std::isfinite(r))
        return true;
    if (currently_local)
        return r > kScaleConvergeHigh || r < kScaleConvergeLow;
    return r > kScaleDivergeHigh || r < kScaleDivergeLow;
}

// BUG-1568: during Cell Rivals wscale divergence (e.g. host advances to food=1000 wscale=4.7..15000 while a rival
// guest is still at wscale=0.5), cell_drive scales the rival's puppet by peer_scale/own_scale (up to 999 m wide).
// Allowing HandleCollisionPair between our avatar and that over-scaled War rival puppet creates a huge penetration
// contact that blasts our avatar across the map (~660 m/s), where float32 precision loss in ViewBoxes at |x|>=8182.4
// or |y|>=4088.7 overflows 0x00E4E320's 9-int stack buffer (0xC0000005 storm at 0x00E4E384).
constexpr float kPuppetCollisionMaxRatio = 8.0f;
constexpr float kPuppetCollisionMinRatio = 0.125f;
constexpr float kPuppetCollisionMaxAbsSize = 15.0f;
constexpr float kFluidViewMaxWidth = 20.0f;
constexpr float kFluidViewMaxHeight = 15.0f;
constexpr float kFluidInvCols = 0.05000000074505806f; // 1/20 at 0x01483AE8
constexpr float kFluidInvRows = 0.06666667014360428f; // 1/15 at 0x01483AEC
constexpr float kFluidEps = 1.52587890625e-5f;        // 2^-16 at 0x01483AF4

// BUG-1830: PvP has no preferred direction. Compare larger / smaller in both games, since the local pool's
// directional 0.45 cutoff is not exactly the reciprocal of 2.2. Keep the pool's hysteresis independent.
inline bool pvp_scales_diverged(bool cell_rivals_active, bool scale_solo_pair, float scale_a, float scale_b)
{
    if (!cell_rivals_active)
        return false;
    if (scale_a < scale_b)
        std::swap(scale_a, scale_b);
    return scale_solo_pair || scale_diverged(scale_a, scale_b);
}

// BUG-1568 / BUG-1807 (GD-05): use the same growth-tier guard for collisions and damage.
inline bool puppet_scale_collision_unsafe(bool fix_on, bool cell_rivals_active, bool scale_solo, bool puppet_is_host,
                                          float own_size, float puppet_size, float peer_scale, float own_scale)
{
    if (!fix_on || !cell_rivals_active)
        return false;
    if (pvp_scales_diverged(cell_rivals_active, puppet_is_host && scale_solo, peer_scale, own_scale))
        return true;
    if (!std::isfinite(own_size) || !std::isfinite(puppet_size) || own_size <= 1e-4f || puppet_size <= 1e-4f)
        return true;
    if (puppet_size > kPuppetCollisionMaxAbsSize)
        return true;
    float r = puppet_size / own_size;
    return !std::isfinite(r) || r > kPuppetCollisionMaxRatio || r < kPuppetCollisionMinRatio;
}

// BUG-1807 (GD-05): fallback scale estimate from Cell food total when an older peer or 3-4p sibling guest has
// not reported its exact live world_scale yet (~3x per 100-food growth tier: 0..99 -> 0.5, 100..199 -> 1.5, ...).
inline float approx_scale_for_food(int32_t food)
{
    int tier = cell_logic::level_of_food(food) - 1; // BUG-1830: 900 and 1000 food both use level 10.
    float sc = 0.5f;
    for (int i = 0; i < tier; i++)
        sc *= 3.0f;
    return sc;
}

inline float clamp_puppet_size_for_scale(float own_size, float puppet_size)
{
    if (!std::isfinite(own_size) || own_size <= 1e-4f)
        return std::isfinite(puppet_size) ? std::clamp(puppet_size, 0.1f, kPuppetCollisionMaxAbsSize) : 0.55f;
    float hi = std::min(kPuppetCollisionMaxAbsSize, own_size * kPuppetCollisionMaxRatio);
    float lo = std::max(0.05f, own_size * kPuppetCollisionMinRatio);
    if (lo > hi)
        lo = hi;
    if (!std::isfinite(puppet_size))
        return own_size;
    return std::clamp(puppet_size, lo, hi);
}

// BUG-1568: Spore's Cell fluid grid helper 0x00E4E210 computes half_cols = ceil((maxX - minX) * 0.05 - 2^-16) and
// half_rows = ceil((maxY - minY) * (1/15) - 2^-16) into a fixed 9-int (3x3) stack buffer in 0x00E4E320.
// When |cam.x| >= 8182.4 or |cam.y| >= 4088.7, float32 rounding makes (cam+10)-(cam-10) > 20.0 or (cam+7.5)-(cam-7.5) >
// 15.0, pushing half_cols/half_rows to 2 (15 or 25 ints) and smashing 0x00E4E320's stack (0x00E4E384 crash).
// Shrinking max by 1+ ULP so max-min <= 20.0 / 15.0 keeps 0x00E4E210 strictly <= 9 cells at any finite coordinate.
inline bool sanitize_fluid_viewbox(float& min_x, float& max_x, float& min_y, float& max_y)
{
    auto clamp_axis = [](float& lo, float& hi, float max_span, float inv_cells) -> bool {
        if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo))
            return false;
        if ((hi - lo) * inv_cells - kFluidEps <= 1.0f)
            return false;
        float cand = lo + max_span;
        if (!std::isfinite(cand) || cand > hi)
            cand = hi;
        for (int i = 0; i < 8 && ((cand - lo) > max_span || (cand - lo) * inv_cells - kFluidEps > 1.0f) && cand > lo; i++)
            cand = std::nextafter(cand, lo);
        hi = cand;
        return true;
    };
    bool cx = clamp_axis(min_x, max_x, kFluidViewMaxWidth, kFluidInvCols);
    bool cy = clamp_axis(min_y, max_y, kFluidViewMaxHeight, kFluidInvRows);
    return cx || cy;
}

// ---- Policy gates (11.3.1) ----
inline bool active_for_stage(bool cell_configured, rivals::Stage current)
{
    // The campaign keeps Cell configured after graduation. Only its open stage owns progress.
    return cell_configured && current == rivals::Stage::Cell;
}

inline bool can_pvp_damage(bool cell_rivals_active, bool war_between_pair, bool friendly_fire_on)
{
    if (cell_rivals_active)
        return war_between_pair;
    return friendly_fire_on;
}

// B10.2: rate-limit the localized "declare war in F9 -> Rivals" hint when biting a neutral/allied rival.
constexpr double kPvpWarHintCooldown = 20.0;
// BUG-1807 (GD-05): rate-limit the localized "different growth tiers" PvP block hint.
constexpr double kPvpScaleHintCooldown = 15.0;

inline bool pvp_war_hint_ready(double now, double last_hint_at, double cooldown = kPvpWarHintCooldown)
{
    if (!std::isfinite(now) || !std::isfinite(last_hint_at))
        return false;
    return last_hint_at <= 0.0 || (now - last_hint_at) >= cooldown;
}

inline bool pvp_scale_hint_ready(double now, double last_hint_at, double cooldown = kPvpScaleHintCooldown)
{
    return pvp_war_hint_ready(now, last_hint_at, cooldown);
}

// B10.7: in multiplayer Cell Rivals, advancing from Cell to Creature is blocked until the race/catch-up timer and
// winner draft have both finished (intercepted at CellStage_End before anim 0x2E locks avatar movement).
inline bool can_advance_stage(bool cell_rivals_active, bool multi_player, bool catchup_active, bool draft_active,
                              bool stage_finished)
{
    if (!cell_rivals_active)
        return true;
    if (catchup_active || draft_active)
        return false;
    if (multi_player && !stage_finished)
        return false;
    return true;
}

inline bool ko_allowed(bool cell_rivals_active, bool setting_ko_on)
{
    return !cell_rivals_active && setting_ko_on;
}

inline bool regen_allowed(bool cell_rivals_active, bool setting_regen_on)
{
    return !cell_rivals_active && setting_regen_on;
}

inline bool parts_auto_share_allowed(bool cell_rivals_active, bool setting_parts_shared_cell)
{
    return !cell_rivals_active && setting_parts_shared_cell;
}

inline bool pool_food_shared(bool cell_rivals_active, bool own_progress_active)
{
    return !cell_rivals_active && !own_progress_active;
}

inline bool level_clip_allowed(bool cell_rivals_active, bool own_progress_active)
{
    return !cell_rivals_active && own_progress_active;
}

inline bool influence_allowed_in_cell(bool cell_rivals_active)
{
    (void)cell_rivals_active;
    return false; // 11.3.1: no NPC diplomacy or influence in the Cell stage
}

// ---- Host-authoritative War PvP routing ----
enum class WarHitAction : uint8_t {
    Refuse = 0,
    HurtHost = 1,
    ForwardGuest = 2,
};

inline WarHitAction route_war_pvp_hit(bool cell_rivals_active, bool at_war, uint8_t from, uint8_t attacker,
                                      uint8_t victim, bool victim_present)
{
    if (!cell_rivals_active || !at_war)
        return WarHitAction::Refuse;
    if (from != attacker)
        return WarHitAction::Refuse;
    if (!rivals::valid_player(attacker) || !rivals::valid_player(victim) || attacker == victim)
        return WarHitAction::Refuse;
    if (victim == 0)
        return WarHitAction::HurtHost;
    return victim_present ? WarHitAction::ForwardGuest : WarHitAction::Refuse;
}

// ---- Meat drop placement on rival kill ----
struct MeatSpot {
    float dx = 0.0f;
    float dy = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
};

inline void meat_drop_spots(int count, float radius, MeatSpot* out, float speed = kMeatDropSpeed)
{
    if (!out || count <= 0)
        return;
    if (!std::isfinite(radius) || radius < 0.25f || radius > 20.0f)
        radius = kMeatDropRadius;
    if (!std::isfinite(speed) || speed < 0.0f || speed > 20.0f)
        speed = kMeatDropSpeed;
    constexpr float kTwoPi = 6.2831853071795864769f;
    for (int i = 0; i < count; i++) {
        float ang = kTwoPi * (float)i / (float)count;
        float ca = std::cos(ang);
        float sa = std::sin(ang);
        out[i] = {radius * ca, radius * sa, speed * ca, speed * sa};
    }
}

inline int meat_drop_level(int victim_level)
{
    return std::clamp(victim_level - 1, 0, 15);
}

// BUG-1807 (GD-24): Per-(killer, victim) PvP meat-drop diminishing returns within a 60 s rolling window
// to prevent kill-trading farms: 1st kill = 3 chunks, 2nd kill within 60 s = 1 chunk, 3rd+ = 0 chunks.
constexpr double kPvpMeatWindowSec = 60.0;

struct PvpMeatLimiter {
    static constexpr int kMaxRecent = 4;
    struct Pair {
        double times[kMaxRecent] = {};
        int count = 0;
    };
    // BUG-1891: keep the penalty with a player across slot changes, and expire abandoned pairs.
    using PlayerPair = std::pair<std::string, std::string>;
    std::map<PlayerPair, Pair> pairs;

    void clear() { pairs.clear(); }

    int chunks_for_kill(uint8_t killer, uint8_t victim, double now,
                        const std::string& killer_key = {}, const std::string& victim_key = {})
    {
        if (!rivals::valid_player(killer) || !rivals::valid_player(victim) || killer == victim || !std::isfinite(now))
            return 0;
        for (auto it = pairs.begin(); it != pairs.end();) {
            const Pair& history = it->second;
            if (!history.count || now - history.times[history.count - 1] >= kPvpMeatWindowSec)
                it = pairs.erase(it);
            else
                ++it;
        }
        Pair& p = pairs[{killer_key.empty() ? "slot:" + std::to_string(killer) : killer_key,
                         victim_key.empty() ? "slot:" + std::to_string(victim) : victim_key}];
        int kept = 0;
        for (int i = 0; i < p.count; i++) {
            double age = now - p.times[i];
            if (age >= 0.0 && age < kPvpMeatWindowSec)
                p.times[kept++] = p.times[i];
        }
        p.count = kept;
        int prior = p.count;
        if (p.count < kMaxRecent) {
            p.times[p.count++] = now;
        } else {
            for (int i = 1; i < kMaxRecent; i++)
                p.times[i - 1] = p.times[i];
            p.times[kMaxRecent - 1] = now;
        }
        if (prior == 0)
            return kPvpMeatChunks;
        if (prior == 1)
            return 1;
        return 0;
    }
};

// BUG-1807 (GD-24): Relay kSubPvpMeat ONLY when chunks > 0, target is a non-victim guest whose scale matches
// the kill, and either Host did not already spawn chunks in the shared pool (Host away/editor or scale-diverged
// from the kill) OR that guest is in a diverged local solo pool instead of mirroring Host's shared pool.
inline bool should_relay_pvp_meat(int want_chunks, int host_spawned_chunks, uint8_t guest_id, uint8_t victim_id,
                                  bool host_in_cell, float host_scale, float guest_scale, float kill_scale)
{
    if (want_chunks <= 0 || !rivals::valid_player(guest_id) || guest_id == 0 || guest_id == victim_id)
        return false;
    if (scale_diverged(kill_scale, guest_scale))
        return false;
    if (!host_in_cell || host_spawned_chunks <= 0)
        return true;
    return scale_diverged(host_scale, guest_scale);
}

inline float convert_scale_coord(float v, float from_scale, float to_scale)
{
    if (!std::isfinite(v))
        return 0.0f;
    if (!std::isfinite(from_scale) || !std::isfinite(to_scale) || from_scale <= 1e-6f || to_scale <= 1e-6f)
        return v;
    float r = v * (from_scale / to_scale);
    return std::isfinite(r) ? r : v;
}

// ---- Cell part draft (11.6) ----
// Draft item IDs are 1..13 (part index + 1) so item ID 0 is never used.
inline uint32_t part_index_to_item_id(int part_idx)
{
    return (part_idx >= 0 && part_idx < kCellParts) ? (uint32_t)(part_idx + 1) : 0u;
}

inline int item_id_to_part_index(uint32_t item_id)
{
    return (item_id >= 1u && item_id <= (uint32_t)kCellParts) ? (int)(item_id - 1u) : -1;
}

inline bool picker_needs_part(uint16_t picker_mask, int part_idx)
{
    if (!is_valid_part_slot(part_idx))
        return false;
    return (picker_mask & (uint16_t)(1u << part_idx)) == 0;
}

// BUG-1552 / BUG-1865: union of valid winner parts (slots 2..11; slots 0, 1, 12 unused in Spore) missing from at
// least one non-winner picker. Returns `winner_mask & kValidPartsMask` only when no picker masks were supplied
// (`picker_count == 0`); if every picker already owns every valid winner part, returns 0 so no no-op draft starts.
inline uint16_t draft_missing_union_mask(uint16_t winner_mask, const uint16_t* picker_masks, size_t picker_count)
{
    winner_mask &= kValidPartsMask;
    if (!picker_masks || picker_count == 0)
        return winner_mask;
    uint16_t missing_union = 0;
    for (size_t i = 0; i < picker_count; i++)
        missing_union |= (uint16_t)(winner_mask & (uint16_t)(~picker_masks[i]));
    return missing_union;
}

// Builds the Cell part draft list for a 2-4 player race from the winner's unlocked part mask and each non-winner
// picker's owned mask. Unused Spore slots (0, 1, 12) are skipped; only valid parts (2..11) missing from at least one
// picker are offered, ordered with parts lacking on the most pickers first (tie-breaking in slot order 2..11).
inline std::vector<rivals::Draft::Item> build_draft_items_for_pickers(uint16_t winner_mask,
                                                                      const uint16_t* picker_masks,
                                                                      size_t picker_count)
{
    std::vector<rivals::Draft::Item> items;
    uint16_t offer = draft_missing_union_mask(winner_mask, picker_masks, picker_count);
    if (offer == 0)
        return items;
    static constexpr int kOrder[] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    constexpr int kOrderCount = (int)(sizeof(kOrder) / sizeof(kOrder[0]));
    struct Cand {
        int idx;
        size_t missing_by;
        int order_pos;
    };
    std::vector<Cand> cands;
    cands.reserve(kOrderCount);
    for (int i = 0; i < kOrderCount; i++) {
        int idx = kOrder[i];
        if ((offer & (uint16_t)(1u << idx)) == 0)
            continue;
        size_t miss = 0;
        if (picker_masks && picker_count > 0) {
            for (size_t p = 0; p < picker_count; p++)
                if (picker_needs_part(picker_masks[p], idx))
                    miss++;
        }
        cands.push_back({idx, miss, i});
    }
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.missing_by != b.missing_by)
            return a.missing_by > b.missing_by;
        return a.order_pos < b.order_pos;
    });
    items.reserve(cands.size());
    for (const auto& c : cands) {
        const PartDesc& pd = part_desc(c.idx);
        if (pd.kind == kPartNone || !pd.name || !pd.name[0])
            continue;
        rivals::Draft::Item it;
        it.id = part_index_to_item_id(c.idx);
        it.kind = (uint8_t)pd.kind;
        it.label = pd.name;
        items.push_back(std::move(it));
    }
    return items;
}

// Builds the Cell part draft list from the winner's 13-bit unlocked Cell part mask.
// Only real unlockable Spore part slots (2..11) are offered; unused slots (0, 1, 12) are skipped.
// `common_mask` optionally excludes parts already owned by every picker (if all winner parts are excluded, returns empty).
inline std::vector<rivals::Draft::Item> build_draft_items(uint16_t winner_mask, uint16_t common_mask = 0)
{
    if (common_mask == 0)
        return build_draft_items_for_pickers(winner_mask, nullptr, 0);
    return build_draft_items_for_pickers(winner_mask, &common_mask, 1);
}

// BUG-1552 / BUG-1865: resolves a picker's draft pick against the winner's valid parts (slots 2..11) and the picker's
// own owned parts so a 3-4p draft never wastes a pick on an already-owned or unused slot (substitutes the first valid
// winner part the picker still lacks, or returns -1 if the picker already owns every valid winner part).
inline int resolve_draft_pick(uint16_t winner_mask, uint16_t picker_mask, int requested_part)
{
    winner_mask &= kValidPartsMask;
    if (is_valid_part_slot(requested_part) &&
        (winner_mask & (uint16_t)(1u << requested_part)) != 0 &&
        picker_needs_part(picker_mask, requested_part)) {
        return requested_part;
    }
    uint16_t missing = (uint16_t)(winner_mask & (uint16_t)(~picker_mask));
    if (missing == 0)
        return -1;
    for (int idx = 2; idx <= 11; idx++) {
        if ((missing & (uint16_t)(1u << idx)) != 0)
            return idx;
    }
    return -1;
}

// ---- Wire codecs (carried inside MSG_RIVALS_FACTION = 81, Stage::Cell) ----
// BUG-1903: keep the optional spent field four bytes wide and 0xFFFFFFFF as the legacy missing value.
// A refund carries its magnitude with the high bit set. Older peers skip it and still read world_scale.
inline void write_progress_spent(net::Writer& w, std::optional<int32_t> spent)
{
    if (!spent || *spent < -kMaxDna || *spent > kMaxDna)
        w.u32(0xFFFFFFFFu);
    else if (*spent < 0)
        w.u32(0x80000000u | (uint32_t)-*spent);
    else
        w.u32((uint32_t)*spent);
}

inline std::optional<int32_t> read_progress_spent(net::Reader& r)
{
    if (r.left() < 4)
        return std::nullopt;
    uint32_t raw = r.u32();
    if (raw <= kMaxDna)
        return (int32_t)raw;
    if (raw > 0x80000000u && raw <= 0x80000000u + kMaxDna)
        return -(int32_t)(raw & 0x7FFFFFFFu);
    return std::nullopt;
}

struct ProgressMsg {
    int32_t food = 0;
    int32_t dna = 0;
    uint16_t parts_mask = 0;
    int32_t plant = -1; // BUG-1706: optional trailing plant food count (-1 if omitted by older peer)
};

inline void write_progress(net::Writer& w, const ProgressMsg& m)
{
    w.u32((uint32_t)std::clamp(m.food, 0, kMaxFood));
    w.u32((uint32_t)std::clamp(m.dna, 0, kMaxDna));
    w.u16((uint16_t)(m.parts_mask & ((1u << kCellParts) - 1u)));
    if (m.plant >= 0)
        w.u32((uint32_t)std::clamp(m.plant, 0, kMaxFood));
}

inline bool read_progress(net::Reader& r, ProgressMsg& out)
{
    int32_t food = (int32_t)r.u32();
    int32_t dna = (int32_t)r.u32();
    uint16_t mask = r.u16();
    if (!r.ok() || food < 0 || food > kMaxFood || dna < 0 || dna > kMaxDna)
        return false;
    int32_t plant = -1;
    if (r.left() >= 4) {
        int32_t p = (int32_t)r.u32();
        if (!r.ok() || p < 0 || p > kMaxFood)
            return false;
        plant = std::min(p, food);
    }
    out.food = food;
    out.dna = dna;
    out.parts_mask = (uint16_t)(mask & ((1u << kCellParts) - 1u));
    out.plant = plant;
    return true;
}

struct PvpHitMsg {
    uint8_t attacker = 0;
    uint8_t victim = 0;
    uint8_t dmg = 1;
    uint8_t type = 4;
};

inline void write_pvp_hit(net::Writer& w, const PvpHitMsg& m)
{
    w.u8(m.attacker);
    w.u8(m.victim);
    w.u8(m.dmg == 0 ? 1 : m.dmg);
    w.u8(m.type);
}

constexpr uint8_t kMaxPvpHitDmg = 10;

// Clamp outbound War PvP damage to the wire-accepted range [1, kMaxPvpHitDmg] so high-damage hits
// (including `coop.pool rivals hit <id> <dmg>`) are never silently rejected by read_pvp_hit.
inline uint8_t clamp_pvp_hit_dmg(int dmg)
{
    if (dmg < 1)
        return 1;
    if (dmg > (int)kMaxPvpHitDmg)
        return kMaxPvpHitDmg;
    return (uint8_t)dmg;
}

inline bool read_pvp_hit(net::Reader& r, PvpHitMsg& out)
{
    uint8_t att = r.u8();
    uint8_t vic = r.u8();
    uint8_t dmg = r.u8();
    uint8_t type = r.u8();
    if (!r.ok() || !rivals::valid_player(att) || !rivals::valid_player(vic) || att == vic || dmg == 0 ||
        dmg > kMaxPvpHitDmg)
        return false;
    out = {att, vic, dmg, type};
    return true;
}

struct PvpKillMsg {
    uint8_t killer = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float scale = 1.0f;
    uint8_t level = 1;
};

inline void write_pvp_kill(net::Writer& w, const PvpKillMsg& m)
{
    w.u8(m.killer);
    w.f32(std::isfinite(m.x) ? m.x : 0.0f);
    w.f32(std::isfinite(m.y) ? m.y : 0.0f);
    w.f32(std::isfinite(m.z) ? m.z : 0.0f);
    w.f32(std::isfinite(m.scale) && m.scale > 0.0f ? m.scale : 1.0f);
    w.u8(m.level);
}

inline bool read_pvp_kill(net::Reader& r, PvpKillMsg& out)
{
    PvpKillMsg m;
    m.killer = r.u8();
    m.x = r.f32();
    m.y = r.f32();
    m.z = r.f32();
    m.scale = r.f32();
    m.level = r.u8();
    if (!r.ok() || !rivals::valid_player(m.killer) || !std::isfinite(m.x) || !std::isfinite(m.y) ||
        !std::isfinite(m.z) || !std::isfinite(m.scale) || m.scale <= 0.0f || m.scale > 1e9f || m.level > 16)
        return false;
    out = m;
    return true;
}

struct DraftApplyMsg {
    uint8_t op = 0;
    uint32_t value = 0;
    uint32_t world = 0; // Optional target Creature save on payout, absent on older hosts.
};

inline void write_draft_apply(net::Writer& w, const DraftApplyMsg& m)
{
    w.u8(m.op);
    w.u32(m.value);
    if (m.op == kDraftOpPayout && m.world)
        w.u32(m.world);
}

inline bool read_draft_apply(net::Reader& r, DraftApplyMsg& out)
{
    uint8_t op = r.u8();
    uint32_t val = r.u32();
    if (!r.ok())
        return false;
    if (op == kDraftOpUnlockPart) {
        if (!is_valid_part_slot((int)val))
            return false;
    } else if (op == kDraftOpPayout) {
        if (val == 0 || val > (uint32_t)kMaxDna)
            return false;
    } else {
        return false;
    }
    out = {op, val};
    if (op == kDraftOpPayout && r.left()) {
        out.world = r.u32();
        if (!r.ok() || !out.world)
            return false;
    }
    return true;
}

// BUG-1907: a report sent before the guest applies a denied meal still contains the disputed food.
// Only an updated guest echoes the last applied rollback after world_scale in SK_PROGRESS.
struct RollbackTracker {
    bool supports_ack = false;
    uint32_t waiting_for = 0;
    double expires_at = 0.0;
    double hard_expires_at = 0.0;
    uint32_t guest_world = 0;

    // BUG-1916/1917: compare successive serials from the same guest. Editors keep the world open.
    bool observe_world(uint32_t world)
    {
        const bool changed = guest_world && world && guest_world != world;
        if (changed)
            waiting_for = 0;
        guest_world = world;
        return changed;
    }

    void sent(uint32_t serial, double now, uint32_t timeout_ms)
    {
        waiting_for = serial;
        // BUG-1915: a save or network stall can last the full session timeout.
        // Keep a finite ceiling even when guest_world is known so a dropped rollback cannot freeze progress forever.
        const double base = std::max(10.0, timeout_ms / 1000.0);
        expires_at = now + base;
        hard_expires_at = now + std::max(180.0, base * 3.0);
    }

    bool accept(std::optional<uint32_t> applied, double now)
    {
        supports_ack = applied.has_value();
        const double deadline = guest_world ? hard_expires_at : expires_at;
        if (waiting_for && applied && *applied != waiting_for && now <= deadline)
            return false;
        waiting_for = 0;
        return true;
    }
};

struct FoodRollbackMsg {
    int32_t delta = 0; // negative food refund (-999..-1)
    bool plant = false; // BUG-1686: preserve diet axis on late food rollback
    uint32_t serial = 0; // optional, absent on older hosts
    uint32_t guest_world = 0;

    bool applies_to(uint32_t world) const { return !guest_world || guest_world == world; }
};

// BUG-1912: only this world's corrections survive a cancelled step. Retain order for the diet and the receipt.
struct PendingRollbacks {
    std::vector<FoodRollbackMsg> meals;

    bool empty() const { return meals.empty(); }
    size_t size() const { return meals.size(); }
    void clear() { meals.clear(); }

    void push(FoodRollbackMsg meal)
    {
        // Each correction removes at least one point. After kMaxFood only the last receipt matters.
        if (meals.size() < kMaxFood)
            meals.push_back(meal);
        else
            meals.back().serial = meal.serial;
    }

    template<class Apply> void drain(Apply apply)
    {
        std::vector<FoodRollbackMsg> ready;
        ready.swap(meals);
        for (const auto& meal : ready)
            apply(meal);
    }
};

inline void write_food_rollback(net::Writer& w, int32_t delta, bool plant = false, uint32_t serial = 0,
                                uint32_t guest_world = 0)
{
    int32_t clamped = std::clamp(delta, -999, -1);
    w.u32((uint32_t)clamped);
    w.u8(plant ? 1u : 0u);
    if (serial) {
        w.u32(serial);
        if (guest_world)
            w.u32(guest_world);
    }
}

inline bool read_food_rollback(net::Reader& r, FoodRollbackMsg& out)
{
    int32_t d = (int32_t)r.u32();
    if (!r.ok() || d >= 0 || d < -999)
        return false;
    out.delta = d;
    out.plant = (r.left() >= 1) ? (r.u8() != 0) : false;
    out.serial = r.left() >= 4 ? r.u32() : 0;
    out.guest_world = r.left() >= 4 ? r.u32() : 0;
    return true;
}

// ---- BUG-1603 / BUG-1706: Per-player Cell Rivals rejoin progress persistence ----
struct SavedCellEntry {
    int32_t food = 0;
    uint16_t parts_mask = 0;
    uint16_t kills = 0;
    int32_t plant = -1; // BUG-1706: saved plant food (-1 if unknown from older peer)

    // BUG-1910: equal totals and unlocks do not identify the guest's personal diet or editor balance.
    // Only compare on the first report. Later spend changes at the same food total are legitimate.
    bool restore_equal(bool first, const ProgressMsg& report, std::optional<int32_t> spent,
                       std::optional<int32_t> saved_spent) const
    {
        return first && food == report.food && plant >= 0 && report.plant >= 0 && spent && saved_spent &&
               (plant != report.plant || spent != saved_spent);
    }
};

// BUG-1919: a guest may repeat its inherited values while waiting for a restore or visiting an editor.
// Retry only this exact input. Acknowledgement, a new edit or a meal ends the attempt.
struct EqualRestore {
    int32_t food = -1;
    int32_t plant = -1;
    std::optional<int32_t> spent;

    bool needed(bool first, const SavedCellEntry& saved, const ProgressMsg& report,
                std::optional<int32_t> current_spent, int32_t saved_spent)
    {
        const bool repeated = food == report.food && plant == report.plant && spent == current_spent;
        if (!saved.restore_equal(first || repeated, report, current_spent, saved_spent)) {
            *this = {};
            return false;
        }
        *this = {report.food, report.plant, current_spent};
        return true;
    }
};

struct CellProgressMemory {
    std::map<std::string, SavedCellEntry> by_key;

    void clear() { by_key.clear(); }

    void remember(const std::string& key, int32_t food, uint16_t parts_mask, uint16_t kills, int32_t plant = -1)
    {
        if (key.empty())
            return;
        auto& e = by_key[key];
        int32_t clamped = std::clamp(food, 0, kCellFullFood);
        if (clamped > e.food) {
            e.food = clamped;
            e.plant = (plant >= 0) ? std::clamp(plant, 0, clamped) : -1;
        } else if (clamped == e.food && plant >= 0) {
            e.plant = std::clamp(plant, 0, clamped);
        }
        e.parts_mask = (uint16_t)((e.parts_mask | parts_mask) & ((1u << kCellParts) - 1u));
        if (kills > e.kills)
            e.kills = kills;
    }

    const SavedCellEntry* find(const std::string& key) const
    {
        if (key.empty())
            return nullptr;
        auto it = by_key.find(key);
        return it == by_key.end() ? nullptr : &it->second;
    }

    // BUG-1889: kills belong to the host scoreboard, even when the guest needs no food or parts restored.
    // A kill before the first report belongs to this connection and has not been saved yet.
    const SavedCellEntry* begin_report(const std::string& key, bool first, uint16_t& kills) const
    {
        const auto* saved = find(key);
        if (saved && first)
            kills = (uint16_t)std::min<int>(UINT16_MAX, saved->kills + kills);
        return saved;
    }

    // Legitimate host-authoritative food rollback (rival ate chunk first) lowers the saved floor too.
    void apply_rollback(const std::string& key, int32_t amount, bool is_plant = false)
    {
        if (key.empty() || amount <= 0)
            return;
        auto it = by_key.find(key);
        if (it == by_key.end())
            return;
        it->second.food = std::max(0, it->second.food - amount);
        if (it->second.plant >= 0) {
            if (is_plant)
                it->second.plant = std::max(0, it->second.plant - amount);
            it->second.plant = std::min(it->second.plant, it->second.food);
        }
    }
};

struct RestoreProgressMsg {
    int32_t food = 0;
    uint16_t parts_mask = 0;
    int32_t plant = -1; // BUG-1706: optional trailing plant count (-1 if omitted by older host)

    // BUG-1910: optional suffix after spent on an equal-total rejoin. Only replace the exact
    // diet and spend seen in the first report. A meal or an editor visit can overtake the reply.
    bool matches_report(net::Reader& r, const ProgressMsg& current, int32_t spent) const
    {
        if (r.left() != 8 || food != current.food || current.plant < 0)
            return false;
        const uint32_t reported_plant = r.u32();
        return reported_plant == (uint32_t)current.plant && read_progress_spent(r) == spent;
    }

    // BUG-1890: an older food total also dates the accompanying spent DNA and plant count.
    bool needs_spent_restore(int32_t current_food, int32_t current_spent, std::optional<int32_t> saved_spent) const
    {
        return food == current_food && saved_spent && *saved_spent > current_spent;
    }
};

inline void write_restore_progress(net::Writer& w, const RestoreProgressMsg& m)
{
    int32_t clamped = std::clamp(m.food, 0, kCellFullFood);
    w.u32((uint32_t)clamped);
    w.u16((uint16_t)(m.parts_mask & ((1u << kCellParts) - 1u)));
    if (m.plant >= 0)
        w.u32((uint32_t)std::clamp(m.plant, 0, clamped));
}

inline bool read_restore_progress(net::Reader& r, RestoreProgressMsg& out)
{
    int32_t food = (int32_t)r.u32();
    uint16_t mask = r.u16();
    if (!r.ok() || food < 0 || food > kCellFullFood)
        return false;
    int32_t plant = -1;
    if (r.left() >= 4) {
        int32_t p = (int32_t)r.u32();
        if (!r.ok() || p < 0 || p > kCellFullFood)
            return false;
        plant = std::min(p, food);
    }
    out.food = food;
    out.parts_mask = (uint16_t)(mask & ((1u << kCellParts) - 1u));
    out.plant = plant;
    return true;
}

// BUG-1706 (CELL-04): Fog-of-war privacy gate for Cell Rivals F9 UI panel rows.
inline bool show_private_ui_fields(uint8_t viewer_id, uint8_t target_id, bool allied)
{
    return viewer_id == target_id || allied;
}

// ---- EARLY-03: Stable-keyed Creature DNA draft payout ledger (survives disconnect/rejoin until ACKed) ----
struct DeliveryTask {
    uint32_t scheduled = 0;

    template<class Host> void request(Host* host, void (*apply)(void*), uint32_t& generation)
    {
        if (scheduled)
            return;
        // Issue a fresh ticket for every post, including a retry in the same world after an editor.
        if (++generation == 0)
            ++generation;
        scheduled = generation;
        host->run_outside_frame(apply, reinterpret_cast<void*>((uintptr_t)generation));
    }

    bool begin(void* ticket)
    {
        // An earlier world can still have a posted callback after the same object was rescheduled.
        if (!scheduled || scheduled != reinterpret_cast<uintptr_t>(ticket))
            return false;
        scheduled = 0;
        return true;
    }
};

struct DraftReward : DeliveryTask {
    int32_t queued = 0;
    int32_t paid = 0;

    template<class Host> void request(Host* host, void (*apply)(void*), uint32_t& generation)
    {
        if (queued > 0)
            DeliveryTask::request(host, apply, generation);
    }

    int32_t take(void* ticket, bool ready)
    {
        if (!begin(ticket) || !ready)
            return 0;
        return std::exchange(queued, 0);
    }
};

struct DraftPayoutLedger {
    std::map<std::string, int32_t> by_key;
    // BUG-1829: only an exact receipt for this connection's delivery can credit the host's DNA wallet.
    struct Delivery {
        std::string key;
        int32_t amount = 0;
    };
    Delivery in_flight[rivals::kMaxPlayers];

    void clear()
    {
        by_key.clear();
        for (auto& delivery : in_flight)
            delivery = {};
    }

    void add(const std::string& key, int32_t amount)
    {
        if (key.empty() || amount <= 0)
            return;
        int64_t next = (int64_t)by_key[key] + (int64_t)amount;
        by_key[key] = (int32_t)std::clamp<int64_t>(next, 0, kMaxDna);
    }

    int32_t pending_for(const std::string& key) const
    {
        if (key.empty())
            return 0;
        auto it = by_key.find(key);
        return it == by_key.end() ? 0 : it->second;
    }

    // Amount owed to connected guest slot `pid` that has not yet been sent on this connection.
    int32_t peek_delivery(uint8_t pid, const std::string& key) const
    {
        if (!rivals::valid_player(pid) || pid == 0 || in_flight[pid].amount)
            return 0;
        for (const auto& delivery : in_flight)
            if (delivery.amount && delivery.key == key)
                return 0;
        return pending_for(key);
    }

    void mark_sent(uint8_t pid, const std::string& key, int32_t amount)
    {
        if (amount > 0 && peek_delivery(pid, key) == amount)
            in_flight[pid] = {key, amount};
    }

    void on_slot_disconnect(uint8_t pid)
    {
        if (rivals::valid_player(pid))
            in_flight[pid] = {};
    }

    // Return the host's recorded amount once. A disconnect drops only the delivery, leaving the debt for rejoin.
    int32_t ack(uint8_t pid, const std::string& key, int32_t applied_amount)
    {
        if (!rivals::valid_player(pid) || pid == 0 || key.empty() || applied_amount <= 0)
            return 0;
        auto& delivery = in_flight[pid];
        if (delivery.key != key || delivery.amount != applied_amount)
            return 0;
        auto it = by_key.find(key);
        if (it == by_key.end() || it->second < delivery.amount)
            return 0;
        const int32_t credited = delivery.amount;
        delivery = {};
        it->second -= credited;
        if (it->second == 0)
            by_key.erase(it);
        return credited;
    }
};

// Pass 2C P2 #4: Allow Guest-vs-Guest (or Host-in-Editor lingering) poison-cloud kSubPvpKill when Host
// cannot observe the killer's poison cloud in Host's own Cell pool (Host in Editor or scale-diverged),
// verified against Poison part unlock (slot 5) and matching peer growth scales.
inline bool allow_pvp_kill_away_poison(uint8_t kill_cause, bool host_in_cell, bool host_scale_diverged,
                                       uint8_t killer_id, uint8_t victim_id, bool killer_in_cell,
                                       bool victim_in_cell, bool killer_victim_scale_diverged,
                                       uint16_t killer_parts_mask)
{
    if (kill_cause != kPvpKillCausePoison)
        return false;
    if (!rivals::valid_player(killer_id) || !rivals::valid_player(victim_id) || killer_id == victim_id)
        return false;
    if (host_in_cell && !host_scale_diverged)
        return false;
    if (!killer_in_cell || !victim_in_cell || killer_victim_scale_diverged)
        return false;
    return (killer_parts_mask & (1u << 5)) != 0; // slot 5 = Poison (SporeApp.exe 0x01483DD8)
}

// Pass 2C #7: Detect whether a rejoined guest's first post-rejoin SK_PROGRESS differs from its saved state
// in ANY field (food higher OR lower, extra Host-only parts OR missing saved parts, plant diet, or spent DNA).
inline bool rejoin_progress_differs(const SavedCellEntry& saved, const ProgressMsg& report,
                                    std::optional<int32_t> report_spent, std::optional<int32_t> saved_spent)
{
    if (saved.food != report.food)
        return true;
    if ((uint16_t)(saved.parts_mask & kValidPartsMask) != (uint16_t)(report.parts_mask & kValidPartsMask))
        return true;
    if (saved.plant >= 0 && report.plant >= 0 && saved.plant != report.plant)
        return true;
    if (saved_spent && report_spent && *saved_spent != *report_spent)
        return true;
    return false;
}

// Pass 2C #7: Exact rejoin restore state machine on Host (extends EqualRestore to also lower food and
// re-lock Host-only parts when a trailing Guest reconnects onto a Host save that is ahead).
struct ExactRejoinRestore {
    bool active = false;
    uint32_t guest_world = 0;

    void reset()
    {
        active = false;
        guest_world = 0;
    }

    // Evaluate whether Host should send an exact restore of `saved` instead of accepting `report`.
    // Arms on `first` (initial post-join or post-load report) whenever `saved != report`, and stays active
    // across retries within the rejoin window until the guest reports values matching `saved`.
    bool evaluate(bool first, bool in_window, uint32_t cur_guest_world, const SavedCellEntry& saved,
                  const ProgressMsg& report, std::optional<int32_t> report_spent,
                  std::optional<int32_t> saved_spent)
    {
        if (first) {
            active = in_window && rejoin_progress_differs(saved, report, report_spent, saved_spent);
            guest_world = cur_guest_world;
            return active;
        }
        if (!active)
            return false;
        if (!in_window || (guest_world != 0 && cur_guest_world != 0 && cur_guest_world != guest_world)) {
            reset();
            return false;
        }
        if (!rejoin_progress_differs(saved, report, report_spent, saved_spent)) {
            reset();
            return false;
        }
        return true;
    }
};

// Pass 2C #7: Decide whether Host should append kRestoreFlagExact on kSubRestoreProgress.
// Preserves v0.8.11 wire compat for higher-food, missing-parts, and guarded `equal` cases while also
// covering equal-food plant-only restores when `!saved_sp` (where `equal` is false and `missing_parts == 0`).
inline bool should_send_exact_restore_flag(bool exact, int32_t saved_food, int32_t report_food,
                                           uint16_t missing_parts, uint16_t extra_parts, bool equal)
{
    if (!exact)
        return false;
    if (saved_food < report_food || extra_parts != 0)
        return true;
    return !equal && saved_food == report_food && missing_parts == 0;
}

// Pass 2C #7: True if Guest's exact rejoin restore needs to call set_food_and_spent().
inline bool exact_restore_needs_food(const RestoreProgressMsg& rm, const ProgressMsg& cur,
                                     std::optional<int32_t> rm_spent, bool have_cur_spent, int32_t cur_spent)
{
    if (rm.food != cur.food)
        return true;
    if (rm.plant >= 0 && cur.plant >= 0 && rm.plant != cur.plant)
        return true;
    if (rm_spent && have_cur_spent && *rm_spent != cur_spent)
        return true;
    return false;
}

// Pass 2C #7: Only latch the guest world once food/diet/spent apply actually succeeded
// (or was unneeded), so a transient `!avatar()` spawn/respawn frame leaves retries unlatched.
inline bool should_latch_exact_restore_world(bool need_food, bool food_applied)
{
    return !need_food || food_applied;
}

// Exact rejoin restores can spend a frame waiting for the next Cell food step.
template<class Read, class Unlock, class Relock>
inline std::optional<uint16_t> finish_exact_restore(const RestoreProgressMsg& rm, Read read_local_progress,
                                                     Unlock unlock, Relock relock)
{
    ProgressMsg now_prog{};
    if (!read_local_progress(now_prog))
        return std::nullopt;
    const uint16_t target = rm.parts_mask & kValidPartsMask;
    const uint16_t current = now_prog.parts_mask & kValidPartsMask;
    for (int idx = 0; idx < kCellParts; idx++) {
        if ((current & ~target) & (1u << idx))
            relock(idx);
        if ((target & ~current) & (1u << idx))
            unlock(idx);
    }
    return current;
}

struct GuestRestore {
    uint32_t applied_world = 0;

    bool applied(uint32_t world) const { return world && applied_world == world; }

    template<class Enqueue, class Food, class Finish>
    void request(uint32_t world, bool need_food, Enqueue enqueue, Food food, Finish finish)
    {
        if (applied(world))
            return;
        // The food queue can be cleared on editor entry or warm resume. A cancelled step
        // must leave the world unlatched so the host's next restore can still run.
        auto commit = [this, world, need_food, food, finish] {
            if (applied(world))
                return;
            const bool food_applied = need_food && food();
            if (!should_latch_exact_restore_world(need_food, food_applied))
                return;
            if (finish())
                applied_world = world;
        };
        if (need_food)
            enqueue(commit);
        else
            commit();
    }
};

// Pass 2C #8: Retail EP1 0x01483DD8 (Cell part slot) paired 1-to-1 with 0x01485FE8 (TranslateCellToCreature
// 0x00E83910 gVerbTable Creature twin instance IDs, group 0x40626000).
constexpr uint32_t kCreaturePartGroup = 0x40626000u;

struct CellToCreatureTwin {
    uint8_t cell_slot;
    uint32_t creature_inst;
};

constexpr size_t kCellToCreatureTwinCount = 12;
inline constexpr CellToCreatureTwin kCellToCreatureTwins[kCellToCreatureTwinCount] = {
    {11, 0x02B3EDDBu}, // Eyes (Eyespot / Button Eye / Beady Eye share Cell slot 11)
    {11, 0x7E262CF0u},
    {11, 0xBE830BDEu},
    {6, 0x4908E576u},  // Electric
    {5, 0xB70894B6u},  // Poison
    {7, 0xC5744537u},  // Spike
    {8, 0x1610AD94u},  // Cilia
    {10, 0x30E66572u}, // Jet
    {9, 0xDEF1C7FFu},  // Flagella
    {4, 0x32AC9620u},  // Proboscis
    {2, 0xFE534766u},  // Jaw
    {3, 0x3A3C49A5u},  // Filter Mouth
};

struct CellCarryoverMsg {
    uint16_t guest_parts_mask = 0; // Guest's final Cell parts (slots 2..11, incl. Cell draft unlocks)
    uint16_t host_parts_mask = 0;  // Host's final Cell parts (slots 2..11)
    int32_t guest_leftover_dna = 0;
    int32_t host_leftover_dna = 0;
    uint32_t world = 0; // Optional target Creature save.
};

inline void write_cell_carryover(net::Writer& w, const CellCarryoverMsg& m)
{
    w.u16((uint16_t)(m.guest_parts_mask & kValidPartsMask));
    w.u16((uint16_t)(m.host_parts_mask & kValidPartsMask));
    w.u32((uint32_t)std::clamp<int32_t>(m.guest_leftover_dna, 0, kMaxDna));
    w.u32((uint32_t)std::clamp<int32_t>(m.host_leftover_dna, 0, kMaxDna));
    if (m.world)
        w.u32(m.world);
}

inline bool read_cell_carryover(net::Reader& r, CellCarryoverMsg& out)
{
    uint16_t gm = r.u16();
    uint16_t hm = r.u16();
    int32_t gd = (int32_t)r.u32();
    int32_t hd = (int32_t)r.u32();
    if (!r.ok() || gd < 0 || gd > kMaxDna || hd < 0 || hd > kMaxDna)
        return false;
    out.guest_parts_mask = (uint16_t)(gm & kValidPartsMask);
    out.host_parts_mask = (uint16_t)(hm & kValidPartsMask);
    out.guest_leftover_dna = gd;
    out.host_leftover_dna = hd;
    out.world = 0;
    if (r.left()) {
        out.world = r.u32();
        if (!r.ok() || !out.world)
            return false;
    }
    return true;
}

inline void write_cell_carryover_ack(net::Writer& w, int32_t applied_dna_delta)
{
    w.u32((uint32_t)std::clamp<int32_t>(applied_dna_delta, -kMaxDna, kMaxDna));
}

inline bool read_cell_carryover_ack(net::Reader& r, int32_t& out_dna_delta)
{
    int32_t d = (int32_t)r.u32();
    if (!r.ok() || d < -kMaxDna || d > kMaxDna)
        return false;
    out_dna_delta = d;
    return true;
}

// A transition changes the wallet without spending on an editor purchase.
template<class Sample, class Set, class Resync>
inline void set_transition_dna(float total, Sample sample, Set set_raw, Resync resync)
{
    sample(); // Preserve purchases since the previous sample, even if the reward hides the debit.
    set_raw(total);
    resync();
}

// Compute the exact Creature starting DNA after replacing Host's Cell leftover DNA with Guest's own leftover DNA.
inline float compute_carryover_creature_dna(float cur_creature_dna, int32_t guest_leftover_dna,
                                            int32_t host_leftover_dna, int32_t* out_delta = nullptr)
{
    const int32_t g = std::clamp<int32_t>(guest_leftover_dna, 0, kMaxDna);
    const int32_t h = std::clamp<int32_t>(host_leftover_dna, 0, kMaxDna);
    const int32_t delta = g - h;
    if (out_delta)
        *out_delta = delta;
    if (!std::isfinite(cur_creature_dna))
        return std::max(0.0f, (float)g);
    return std::clamp(cur_creature_dna + (float)delta, 0.0f, (float)kMaxDna);
}

// Compute unlock / lock twin lists for a Guest transitioning from Cell to Creature.
// `current_unlocked_bits` is a 12-bit bitmask of kCellToCreatureTwins[i] currently unlocked on Guest.
inline void compute_creature_twin_deltas(uint16_t guest_parts_mask, uint16_t current_unlocked_bits,
                                         std::vector<uint32_t>& out_unlock, std::vector<uint32_t>& out_lock)
{
    out_unlock.clear();
    out_lock.clear();
    const uint16_t gm = (uint16_t)(guest_parts_mask & kValidPartsMask);
    for (size_t i = 0; i < kCellToCreatureTwinCount; i++) {
        const bool want = (gm & (uint16_t)(1u << kCellToCreatureTwins[i].cell_slot)) != 0;
        const bool have = (current_unlocked_bits & (uint16_t)(1u << i)) != 0;
        if (want && !have)
            out_unlock.push_back(kCellToCreatureTwins[i].creature_inst);
        else if (!want && have)
            out_lock.push_back(kCellToCreatureTwins[i].creature_inst);
    }
}

// Stable-keyed per-player Cell->Creature carryover ledger on Host (persists across Cell->Creature world change,
// survives Guest disconnect/rejoin until ACKed, mirrors DraftPayoutLedger).
struct CellCarryoverLedger {
    struct Entry {
        uint16_t parts_mask = 0;
        uint16_t draft_parts_mask = 0;
        int32_t leftover_dna = 0;
        bool valid = false;
    };
    Entry host;
    std::map<std::string, Entry> by_key;
    struct Delivery {
        std::string key;
        bool sent = false;
        int32_t delta = 0;
        bool shared_pool = false;
    };
    Delivery in_flight[rivals::kMaxPlayers];

    void clear()
    {
        host = {};
        by_key.clear();
        for (auto& d : in_flight)
            d = {};
    }

    void record_host(uint16_t parts_mask, int32_t leftover_dna)
    {
        host.parts_mask = (uint16_t)((parts_mask | host.draft_parts_mask) & kValidPartsMask);
        host.leftover_dna = std::clamp<int32_t>(leftover_dna, 0, kMaxDna);
        host.valid = true;
    }

    void record_guest(const std::string& key, uint16_t parts_mask, int32_t leftover_dna)
    {
        if (key.empty())
            return;
        auto& e = by_key[key];
        e.parts_mask = (uint16_t)((parts_mask | e.draft_parts_mask) & kValidPartsMask);
        e.leftover_dna = std::clamp<int32_t>(leftover_dna, 0, kMaxDna);
        e.valid = true;
    }

    void add_guest_part(const std::string& key, int part_slot)
    {
        if (key.empty() || !is_valid_part_slot(part_slot))
            return;
        auto& e = by_key[key];
        e.draft_parts_mask |= (uint16_t)(1u << part_slot);
        e.parts_mask |= (uint16_t)(1u << part_slot);
        e.valid = true;
    }

    bool peek_delivery(uint8_t pid, const std::string& key, CellCarryoverMsg& out) const
    {
        if (!host.valid || !rivals::valid_player(pid) || pid == 0 || key.empty() || in_flight[pid].sent)
            return false;
        for (const auto& d : in_flight)
            if (d.sent && d.key == key)
                return false;
        auto it = by_key.find(key);
        if (it == by_key.end() || !it->second.valid)
            return false;
        out.guest_parts_mask = (uint16_t)((it->second.parts_mask | it->second.draft_parts_mask) & kValidPartsMask);
        out.host_parts_mask = (uint16_t)((host.parts_mask | host.draft_parts_mask) & kValidPartsMask);
        out.guest_leftover_dna = it->second.leftover_dna;
        out.host_leftover_dna = host.leftover_dna;
        return true;
    }

    void mark_sent(uint8_t pid, const std::string& key, bool shared_pool = false)
    {
        CellCarryoverMsg sent{};
        if (peek_delivery(pid, key, sent))
            in_flight[pid] = {key, true, sent.guest_leftover_dna - sent.host_leftover_dna, shared_pool};
    }

    void on_slot_disconnect(uint8_t pid)
    {
        if (rivals::valid_player(pid))
            in_flight[pid] = {};
    }

    bool ack(uint8_t pid, const std::string& key)
    {
        if (!rivals::valid_player(pid) || pid == 0 || key.empty())
            return false;
        auto& d = in_flight[pid];
        if (!d.sent || d.key != key)
            return false;
        d = {};
        by_key.erase(key);
        return true;
    }

    // A zero adjustment is a valid receipt for a shared pool or equal balances.
    std::optional<int32_t> receive_ack(uint8_t pid, const std::string& key, net::Reader& r)
    {
        int32_t reported = 0;
        if (!rivals::valid_player(pid) || !read_cell_carryover_ack(r, reported))
            return std::nullopt;
        const auto& delivery = in_flight[pid];
        // Older guests can echo the raw difference even for shared DNA. Neither form credits a shared pool.
        if (reported != delivery.delta && !(delivery.shared_pool && reported == 0))
            return std::nullopt;
        const int32_t adjustment = delivery.shared_pool ? 0 : delivery.delta;
        if (!ack(pid, key))
            return std::nullopt;
        return adjustment;
    }
};

inline void write_payout_ack(net::Writer& w, uint32_t applied_dna)
{
    w.u32(std::min<uint32_t>(applied_dna, (uint32_t)kMaxDna));
}

inline bool read_payout_ack(net::Reader& r, uint32_t& out_applied_dna)
{
    uint32_t v = r.u32();
    if (!r.ok() || v == 0 || v > (uint32_t)kMaxDna)
        return false;
    out_applied_dna = v;
    return true;
}

struct CreatureTransition {
    GuestRestore exact_restore;
    DraftReward reward;
    DeliveryTask carryover;
    uint32_t world = 0;
    uint32_t payout_ack = 0;
    std::optional<int32_t> carryover_ack;

    // Progress snapshots are provisional. Only a finished Cell race or an
    // authoritative delivery from the host identifies a real graduation.
    bool completed = false;

    bool discard_on_change(int next_stage, bool menu) const
    {
        return next_stage == 0 || (!world && (!completed || menu || next_stage > 1));
    }

    bool bind(uint32_t save, bool from_host = false)
    {
        if (!world && (completed || from_host))
            world = save;
        return world && world == save;
    }

    bool matches(uint32_t save, bool peer_here) const
    {
        return world && world == save && peer_here;
    }

    size_t held() const
    {
        return (exact_restore.applied_world != 0) + (reward.scheduled != 0) + (carryover.scheduled != 0);
    }

    void cancel_tasks()
    {
        exact_restore = {};
        reward.scheduled = 0;
        carryover.scheduled = 0;
    }

    template<class Send> void flush_acks(bool ready, Send send)
    {
        if (!ready)
            return;
        if (carryover_ack) {
            net::Writer aw;
            write_cell_carryover_ack(aw, *carryover_ack);
            if (send(kSubCellCarryoverAck, aw))
                carryover_ack.reset();
        }
        if (payout_ack) {
            net::Writer aw;
            write_payout_ack(aw, payout_ack);
            if (send(kSubPayoutAck, aw))
                payout_ack = 0;
        }
    }
};

} // namespace cell_rivals_logic
