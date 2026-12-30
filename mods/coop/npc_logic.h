// Portable decisions of the guest's NPC proxy walk (npc.cpp guest_tick), unit-tested in tests/npc_tests.cpp.
// No Windows, SporeKit or game headers.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace npc_logic {

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};
inline float speed(const Vec3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

constexpr float kReportedWalkMin = 0.3f; // m/s: a reported speed at or under this is none (BUG-0361)
constexpr float kPathGoOn = 0.5f;        // m/s: a walked proxy goes on at its path's speed over this (BUG-0361)
constexpr float kPathStart = 0.8f;       // m/s: an unreported walk starts at this frame's path speed (BUG-0394)
constexpr float kPathJump = 15.f;        // m/s: a path faster than this is a jump of the target (drive::path_velocity)

// BUG-1360 (`coop.fix npc.walk_gait`): px.walk_sp, the speed the host NPC reported while it last walked, clamps a
// walked proxy's path velocity in the frames whose state reports no speed (BUG-0361: at a stop the target can jump back
// up to 1 m, a 37 m/s "path" and a 0.8 m jump of the proxy). It was never cleared: a walk without a reported speed
// (BUG-0394: moves an animation carries, every walk of npc_walk_novel) was clamped to the speed of some earlier walk
// with one. Observed (npc_walk_novel 20261120-133703 lane 3, proxy #21): the game's own speed 0.28-0.31 m/s in every
// walked frame of the run while its path ran at 4 m/s, the placing carrying it 0.7-0.8 m behind; the game's
// locomotion at 0.3 m/s plays the standing idle 02481DE5 (78-80 % walk gait). With the fix walk_sp belongs to one
// walk: a proxy that is not walked and has no reported speed (it stands, or an unreported walk starts) forgets it, so
// an unreported walk follows its path's speed (a path jump over kPathJump is still no velocity, as
// drive::path_velocity has it); within a walk that reported its speed the stop clamp is the same. Off: 0.7.16.1.
struct WalkIn {
    bool kinematic = false;  // walked on the host's path last frame
    Vec3 vel{};              // the state's (reported) velocity
    Vec3 path_v{};           // drive::PathTrack::v: this frame's path velocity
    Vec3 path_v_ema{};       // drive::PathTrack::v_ema
    float path_sp_ema = 0.f; // drive::PathTrack::sp_ema
    float walk_sp = 0.f;     // px.walk_sp before this frame
};
struct WalkOut {
    Vec3 vel{};              // the velocity the walk uses (npc_rules::place, drive::walk_place)
    float walk_speed = -1.f; // WalkPlace::walk_speed (-1: the velocity's)
    float walk_sp = 0.f;     // px.walk_sp after this frame
};
inline WalkOut walk_velocity(const WalkIn& in, bool fix)
{
    WalkOut out;
    out.vel = in.vel;
    out.walk_sp = in.walk_sp;
    const float rep = speed(in.vel);
    if (in.kinematic && rep <= kReportedWalkMin) {
        // not faster than it walked (BUG-0361)
        const float ps = speed(in.path_v);
        if (ps > kPathGoOn) {
            if (!fix || in.walk_sp > kReportedWalkMin) {
                const float k = in.walk_sp > kReportedWalkMin && ps > in.walk_sp ? in.walk_sp / ps : 1.f;
                out.vel = {in.path_v.x * k, in.path_v.y * k, in.path_v.z * k};
            } else
                out.vel = ps < kPathJump ? in.path_v : Vec3{}; // an unreported walk: its path (no jump)
        }
    } else if (rep <= kReportedWalkMin) {
        // BUG-0394: a host NPC that moves without a speed of its own: its path's velocity (drive::path_velocity)
        if (fix)
            out.walk_sp = 0.f; // BUG-1360: no walk with a reported speed goes on
        if (speed(in.path_v_ema) > kPathGoOn)
            out.vel = in.path_v_ema;
        else {
            const float ps = speed(in.path_v);
            out.vel = ps > kPathStart && ps < kPathJump ? in.path_v : Vec3{};
        }
    } else {
        out.walk_sp = rep;
        // a host NPC that reports its speed but moves slower (pushed by its herd, against a rock, turning): the game
        // walks the proxy at the path's speed (only the walk: scaling the placing too made it trail at every start)
        const float ps = std::max(in.path_sp_ema * 1.1f, kPathGoOn);
        if (ps < out.walk_sp)
            out.walk_speed = ps;
    }
    return out;
}

// BUG-1388 (`coop.fix npc.creature_replace_snap`): when the host's game re-places a standing Creature NPC
// (e.g. post-editor nest members moved 5-6 m in one step with host velocity 0), the guest's proxy walked
// after it on the host's path instead of teleporting there, leaving it 5-7 m off for 2-3 s. Detect a > 3 m
// target displacement within a short window while the host NPC reports standing speed and the proxy is > 3 m off.
constexpr float kReplaceJumpM = 3.f;
constexpr double kReplaceWindowS = 0.30;

struct ReplaceTrack {
    Vec3 prev{};
    double prev_t = -1.0;
    Vec3 anchor{};
    double anchor_t = -1.0;
    Vec3 old_anchor{};
    double old_t = -1.0;
};

inline float dist(const Vec3& a, const Vec3& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline bool standing_replace(ReplaceTrack& tr, const Vec3& target, const Vec3& vel, const Vec3& drawn,
                             double now, bool fix)
{
    if (tr.prev_t < 0 || now < tr.prev_t || now - tr.prev_t > 1.0) {
        tr.prev = tr.anchor = tr.old_anchor = target;
        tr.prev_t = tr.anchor_t = tr.old_t = now;
        return false;
    }
    float jump = dist(target, tr.prev);
    if (tr.anchor_t >= 0 && now - tr.anchor_t <= kReplaceWindowS)
        jump = std::max(jump, dist(target, tr.anchor));
    if (tr.old_t >= 0 && now - tr.old_t <= kReplaceWindowS)
        jump = std::max(jump, dist(target, tr.old_anchor));
    const bool snap = fix && speed(vel) <= kReportedWalkMin && jump > kReplaceJumpM &&
                      dist(drawn, target) > kReplaceJumpM;
    if (snap) {
        tr.prev = tr.anchor = tr.old_anchor = target;
        tr.prev_t = tr.anchor_t = tr.old_t = now;
        return true;
    }
    tr.prev = target;
    tr.prev_t = now;
    if (now - tr.anchor_t >= kReplaceWindowS * 0.5) {
        tr.old_anchor = tr.anchor;
        tr.old_t = tr.anchor_t;
        tr.anchor = target;
        tr.anchor_t = now;
    }
    return false;
}

// BUG-1713 (CRE-11): Wire validation helpers for MSG_NPC_SPAWN, MSG_NPC_STATE, MSG_DAMAGE, and MSG_NPC_RESYNC.
constexpr float kMaxCoord = 1e5f;
constexpr float kMaxNpcHealth = 1e7f;
constexpr float kMaxNpcScale = 1e4f;
constexpr float kMaxPvpHitDmg = 250.f;
constexpr double kResyncMinIntervalS = 0.5;
constexpr size_t kResyncMaxUniqueIds = 64;

inline bool finite_vec3(float x, float y, float z, float max_abs = kMaxCoord)
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::fabs(x) <= max_abs &&
           std::fabs(y) <= max_abs && std::fabs(z) <= max_abs;
}

inline bool finite_quat(float x, float y, float z, float w)
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(w) &&
           (x * x + y * y + z * z + w * w) <= 100.f;
}

inline bool sane_npc_spawn(float px, float py, float pz, float rx, float ry, float rz, float rw, float scale,
                           float health, float max_health)
{
    return finite_vec3(px, py, pz) && finite_quat(rx, ry, rz, rw) && std::isfinite(scale) && scale > 0.f &&
           scale <= kMaxNpcScale && std::isfinite(health) && health >= 0.f && health <= kMaxNpcHealth &&
           std::isfinite(max_health) && max_health >= 0.f && max_health <= kMaxNpcHealth;
}

inline bool sane_npc_state(float px, float py, float pz, float rx, float ry, float rz, float rw, float health)
{
    return finite_vec3(px, py, pz) && finite_quat(rx, ry, rz, rw) && std::isfinite(health) && health >= 0.f &&
           health <= kMaxNpcHealth;
}

inline bool sane_wire_damage(float dmg, float max_dmg)
{
    return std::isfinite(dmg) && dmg > 0.f && dmg <= max_dmg;
}

inline bool resync_rate_ok(double now, double last_rx_at)
{
    if (!std::isfinite(now))
        return false;
    return last_rx_at <= 0.0 || (now - last_rx_at) >= kResyncMinIntervalS;
}

// BUG-1874: Pick the best nest herd for a proxy at `pos` among all live nest herds of the same species.
// Always prefers the nearest nest; when two nests are within `kNestEnableTieM` of each other, prefers
// an enabled (+0x218) nest so proxies are never dumped into a distant or disabled nest.
constexpr float kNestCacheReuseMaxM = 60.f;
constexpr float kNestEnableTieM = 15.f;

struct NestHerdCand {
    Vec3 home{};
    bool enabled = false;
};

inline int pick_best_nest_herd_index(const NestHerdCand* cands, size_t n, const Vec3& pos)
{
    if (!cands || n == 0)
        return -1;
    int best = -1;
    float best_d = 1e30f;
    bool best_en = false;
    for (size_t i = 0; i < n; i++) {
        const float d = dist(cands[i].home, pos);
        if (!std::isfinite(d))
            continue;
        const bool en = cands[i].enabled;
        bool take = (best < 0);
        if (!take) {
            if (d + kNestEnableTieM < best_d)
                take = true;
            else if (best_d + kNestEnableTieM < d)
                take = false;
            else if (en != best_en)
                take = en;
            else
                take = (d < best_d);
        }
        if (take) {
            best = (int)i;
            best_d = d;
            best_en = en;
        }
    }
    return best;
}

// BUG-2022: Wild NPC cocooned / hidden state (visible byte +0x135 == 0 or hidden bit +0xB58 & 0x800).
// Carried in bit 7 of NpcState::flags / NpcSpawn::flags (older guests safely ignore unknown flag bits).
constexpr uint8_t kNpcFlagCocoon = 0x80u;

inline bool is_wild_cocooned(bool dead, uint8_t visible_byte, uint32_t creature_flags)
{
    return !dead && (visible_byte == 0 || (creature_flags & 0x800u) != 0);
}

inline bool allow_damage_to_npc(bool dead, uint8_t visible_byte, uint32_t creature_flags)
{
    return !is_wild_cocooned(dead, visible_byte, creature_flags);
}

inline bool proxy_should_hide_cocoon(bool killed, uint8_t state_flags)
{
    return !killed && !(state_flags & 1u) && (state_flags & kNpcFlagCocoon) != 0;
}

// BUG-2024: Away-play packmate death detection (only confirmed dead while listed, never culled by distance),
// brief puppet hiccup grace in ai_target, and walk-pull / teleport tether thresholds.
constexpr double kPackHiccupGraceS = 2.0;
constexpr float kPackWalkPullM = 30.f;
constexpr float kPackTeleportM = 90.f;

inline bool away_packmate_confirmed_dead(bool listed, bool is_dead, float health)
{
    return listed && (is_dead || !std::isfinite(health) || health <= 0.f);
}

// P1-18: Cone-splash damage (ApplyAttackEffect case 3, EP1 0x00C20390) invokes TakeDamage with
// damageType == 2 (kMelee) and pAttacker == nullptr while h_AttackTarget holds player_rules::hit_attacker().
inline bool should_substitute_hit_attacker(const void* attacker, int damage_type, const void* hit_attacker,
                                           const void* victim)
{
    return attacker == nullptr && damage_type == 2 && hit_attacker != nullptr && hit_attacker != victim;
}

// P1-19: Spit / Poison DoT (FUN_00c0ccc0, damageType == 7) passes a non-null attacker with ability == 0
// from cAgentOrderManager::Tick and must bypass melee sneak/distance/unspawned-melee drops.
constexpr int kDamageTypePoisonDot = 7;

inline bool should_apply_melee_distance_checks(bool has_dot_src, int damage_type)
{
    return !has_dot_src && damage_type != kDamageTypePoisonDot;
}

inline bool pack_should_freeze_missing_owner(double now, double last_live_at)
{
    return !std::isfinite(now) || !std::isfinite(last_live_at) || last_live_at <= 0.0 ||
           (now - last_live_at) >= kPackHiccupGraceS;
}

enum class PackTether : uint8_t { None = 0, WalkPull = 1, Teleport = 2 };

inline PackTether pack_tether_action(float dist_m)
{
    if (!std::isfinite(dist_m) || dist_m < 0.f)
        return PackTether::None;
    if (dist_m > kPackTeleportM)
        return PackTether::Teleport;
    if (dist_m > kPackWalkPullM)
        return PackTether::WalkPull;
    return PackTether::None;
}

// VA-P0-03: Savestrip filter decision for npc.cpp so herdless non-posse Guest packmates and Guest proxies
// never serialize into .spo saves.
inline bool should_savestrip_creature(bool is_host, bool is_guest, bool in_pack_save_suspended,
                                      bool is_guest_pack_non_posse, bool in_guest_my_pack,
                                      bool in_guest_pack_suspended, bool in_away_pack_local, bool is_proxy)
{
    if (is_host)
        return in_pack_save_suspended || is_guest_pack_non_posse;
    if (is_guest)
        return is_proxy || in_guest_my_pack || in_guest_pack_suspended || in_away_pack_local;
    return false;
}

// VA-P1-17: cPosseSimulator::RemoveMember passes (a=1, b=0) on user dismiss / death, and (a=0, b=1) on RemoveOwner.
// Only explicit user dismisses (a != 0) should transmit social::send_dismiss to Host.
inline bool is_user_posse_dismiss(uint32_t a, uint32_t b)
{
    return a != 0u && b == 0u;
}

// pass2 #25 (#303 #2): Unified GA party difficulty percentage matching adventure_logic.h::adventure_party_percent.
// Suppresses scaling for Space Rivals, disabled party_tuning, and solo-in-GA runs (active_ga_players <= 1).
inline int ga_npc_damage_percent(bool space_rivals, bool party_tuning_on, int choice, int active_ga_players)
{
    if (space_rivals || !party_tuning_on || active_ga_players <= 1)
        return 100;
    switch (choice) {
    case 0: return 100;
    case 1: return 125;
    case 2: return 150;
    case 3: return 200;
    case 4: return std::min(200, 100 + 25 * (active_ga_players - 1));
    case 5: return 250;
    case 6: return 300;
    default: return 100;
    }
}

// Pass 3 (CC-01): on Host inside cPosseSimulator::Update (0x00D53740), strip ONLY dead Guest/Rival packmates and
// dead Summon Flock members (preserving Host death SFX/stats isolation) while keeping alive Guest packmates visible
// so EP1 0x00D537C7..0x00D537E0 promotes them to Posse BT 0x01590888.
inline bool should_strip_on_host_posse_tick(bool is_guest_pack_or_flock, bool is_dead)
{
    return is_guest_pack_or_flock && is_dead;
}

// Pass 3 (CC-08): resolve the owner to keep in mPosseMembers for ALLY_IN_NEED_FIGHT_Decide (0x00D8F1C0) from the
// actual stimulus attacker `ebp` rather than active GetAvatar(). Returns 0..7 for a player owner, or 255 to strip all
// posse members when `ebp` is null or a wild creature.
inline uint8_t ally_in_need_owner(bool has_attacker, bool attacker_is_puppet, uint8_t puppet_owner,
                                  bool attacker_has_avatar_flag, uint8_t attacker_pack_owner)
{
    if (!has_attacker)
        return 255u;
    if (attacker_is_puppet && puppet_owner >= 1 && puppet_owner < 8)
        return puppet_owner;
    if (!attacker_is_puppet && attacker_has_avatar_flag)
        return 0u;
    if (attacker_pack_owner < 8)
        return attacker_pack_owner;
    return 255u;
}

// Pass 3 (CC-11): only pre-push a Guest kill DNA credit when damage type subtracts HP (not stun type 3), the
// target is alive with hp <= dmg, and the effective attacker can actually trigger EP1 AddEvolutionPoints (0x00C07B76).
inline bool should_push_kill_credit(bool hp_damage_type, bool target_dead, float target_hp, float damage,
                                    bool has_effective_avatar_attacker)
{
    return hp_damage_type && !target_dead && target_hp > 0.f && target_hp <= damage && has_effective_avatar_attacker;
}

// BUG-2210: Shared live-serial record for host pending pack rebinds and transient Summon Flock members.
struct OwnedPackRef {
    uint32_t serial = 0;
    uint8_t owner = 0xFF;
};

template <class ListedFn, class SerialFn, class DeadFn>
inline bool owned_pack_ref_live(void* c, const OwnedPackRef& ref, ListedFn&& listed, SerialFn&& serial_of,
                                DeadFn&& is_dead, bool allow_dead = false)
{
    if (!c || ref.serial == 0 || !listed(c))
        return false;
    if (serial_of(c) != ref.serial)
        return false;
    return allow_dead || !is_dead(c);
}

template <class Map, class ListedFn, class SerialFn, class DeadFn>
inline uint8_t resolve_owned_pack_owner(const Map& entries, void* c, ListedFn&& listed, SerialFn&& serial_of,
                                        DeadFn&& is_dead, uint8_t no_owner, bool allow_dead = false)
{
    if (!c || entries.empty())
        return no_owner;
    auto it = entries.find(c);
    if (it == entries.end())
        return no_owner;
    if (!owned_pack_ref_live(c, it->second, listed, serial_of, is_dead, allow_dead))
        return no_owner;
    return it->second.owner;
}

template <class OwnerMap, class ResolveIdFn, class RebindMap, class FlockMap, class ListedFn, class SerialFn,
          class DeadFn, class Fn>
inline void for_each_guest_pack_target(uint8_t owner, const OwnerMap& pack_owners, ResolveIdFn&& resolve_id,
                                       const RebindMap& pack_rebind, const FlockMap& flock_members,
                                       ListedFn&& listed, SerialFn&& serial_of, DeadFn&& is_dead, Fn&& fn)
{
    std::vector<void*> seen;
    auto emit = [&](void* c) {
        if (!c || !listed(c) || is_dead(c))
            return;
        if (std::find(seen.begin(), seen.end(), c) != seen.end())
            return;
        seen.push_back(c);
        fn(c);
    };
    for (const auto& [id, ow] : pack_owners) {
        if (ow == owner)
            emit(resolve_id(id));
    }
    for (const auto& [c, rb] : pack_rebind) {
        if (rb.owner == owner && owned_pack_ref_live(c, rb, listed, serial_of, is_dead))
            emit(c);
    }
    for (const auto& [c, fm] : flock_members) {
        if (fm.owner == owner && owned_pack_ref_live(c, fm, listed, serial_of, is_dead))
            emit(c);
    }
}

enum class RebindResult : uint8_t { None = 0, Rebound = 1, StaleMismatch = 2, RemoveOriginal = 3 };

template <class RebindMap, class AddFn>
inline RebindResult try_rebind_pack_member(RebindMap& pack_rebind, void* c, uint32_t current_serial,
                                           bool enabled, bool is_dead, bool is_pack_member, AddFn&& add_owner)
{
    auto it = pack_rebind.find(c);
    if (it == pack_rebind.end())
        return RebindResult::None;
    const OwnedPackRef rb = it->second;
    pack_rebind.erase(it);
    const bool same_serial = (rb.serial != 0 && rb.serial == current_serial);
    if (!enabled || !same_serial || is_dead || !is_pack_member)
        return (same_serial && is_pack_member) ? RebindResult::RemoveOriginal : RebindResult::StaleMismatch;
    return add_owner(rb.owner) ? RebindResult::Rebound : RebindResult::RemoveOriginal;
}

// BUG-2237: Synchronous pack detachment + deferred validated native removal queue.
struct PendingPackRelease {
    void* ptr = nullptr;
    uint32_t serial = 0;
    uint32_t noun = 0;
    uint32_t world_serial = 0;
    bool clear_sneak = false;
    bool clear_sprint = false;
    bool require_pack_member = false;
};

struct PackReleaseQueue {
    std::vector<PendingPackRelease> pending;

    void enqueue(void* ptr, uint32_t serial, uint32_t noun, uint32_t world_serial, bool clear_sneak,
                 bool clear_sprint, bool require_pack_member)
    {
        if (!ptr || serial == 0)
            return;
        for (auto& e : pending) {
            if (e.ptr == ptr && e.serial == serial && e.noun == noun && e.world_serial == world_serial) {
                e.clear_sneak = e.clear_sneak || clear_sneak;
                e.clear_sprint = e.clear_sprint || clear_sprint;
                e.require_pack_member = e.require_pack_member && require_pack_member;
                return;
            }
        }
        pending.push_back({ptr, serial, noun, world_serial, clear_sneak, clear_sprint, require_pack_member});
    }

    template <class PackOwnersT, class LookupRefFn, class RebindMap, class FlockMap>
    size_t detach_player(uint8_t player, uint8_t& stance_mask, uint32_t world_serial, uint32_t creature_noun,
                         PackOwnersT& pack_owners, LookupRefFn&& lookup_id_ref, RebindMap& pack_rebind,
                         FlockMap& flock_members)
    {
        const bool clear_sneak = (stance_mask & 1u) != 0;
        const bool clear_sprint = (stance_mask & 2u) != 0;
        stance_mask = 0;

        size_t released = 0;
        auto ids = pack_owners.release_player(player);
        for (uint16_t id : ids) {
            void* p = nullptr;
            uint32_t ser = 0;
            uint32_t noun = creature_noun;
            if (lookup_id_ref(id, p, ser, noun))
                enqueue(p, ser, noun, world_serial, clear_sneak, clear_sprint, false);
            released++;
        }
        for (auto it = pack_rebind.begin(); it != pack_rebind.end();) {
            if (it->second.owner == player) {
                enqueue(it->first, it->second.serial, creature_noun, world_serial, clear_sneak, clear_sprint, false);
                it = pack_rebind.erase(it);
                released++;
            } else {
                ++it;
            }
        }
        for (auto it = flock_members.begin(); it != flock_members.end();) {
            if (it->second.owner == player) {
                enqueue(it->first, it->second.serial, creature_noun, world_serial, clear_sneak, clear_sprint, true);
                it = flock_members.erase(it);
            } else {
                ++it;
            }
        }
        return released;
    }

    template <class ResolveLiveFn, class StillOwnedFn, class ClearStanceFn, class IsPackMemberFn, class RemoveFn>
    size_t drain(bool in_creature_stage, uint32_t cur_world_serial, ResolveLiveFn&& resolve_live,
                 StillOwnedFn&& still_owned, ClearStanceFn&& clear_stance, IsPackMemberFn&& is_pack_member,
                 RemoveFn&& remove_creature, bool discard_outside_stage = false)
    {
        if (pending.empty())
            return 0;
        auto batch = std::move(pending);
        pending.clear();
        if (!in_creature_stage) {
            if (!discard_outside_stage && cur_world_serial != 0) {
                for (const auto& e : batch) {
                    if (e.world_serial == cur_world_serial)
                        pending.push_back(e);
                }
            }
            return 0;
        }
        size_t removed = 0;
        for (const auto& e : batch) {
            if (e.world_serial != cur_world_serial)
                continue;
            void* c = resolve_live(e.ptr, e.serial, e.noun);
            if (!c)
                continue;
            if (still_owned(c))
                continue;
            if (e.clear_sneak)
                clear_stance(c, false);
            if (e.clear_sprint)
                clear_stance(c, true);
            if (!e.require_pack_member || is_pack_member(c)) {
                remove_creature(c);
                removed++;
            }
        }
        return removed;
    }

    void clear() { pending.clear(); }
    size_t size() const { return pending.size(); }
    bool empty() const { return pending.empty(); }
};

} // namespace npc_logic
