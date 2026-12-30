// Pure portable logic for co-op Galactic Adventures (WP-A of 0.7.99, BUG-1474 / BUG-0793):
//   - E-A: host run journal (goals, act changes, host-decided outcome, object deaths) and guest ordered replay
//   - E-B: (marker, class) actor pairing within 12 m, unpaired 5 s expiry, stream timeout returning AI
//   - per-captain puppet scale (1.0x remote captain scale)
// No Windows or SporeKit dependencies: tested natively in tests/adventure_tests.cpp under ASan + UBSan.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "net/compat.h"
#include "wire/adventure.h"

namespace adventure {

// Pairing and stream timing rules (BUG-1474, docs/re/adventure.md#adventure-npc-proxies)
constexpr float kPairMaxDist = 12.0f;                 // m: Pass 1 max distance to pair a host actor with a local scenario creature
constexpr float kPairFallbackDist = 250.0f;           // m: Pass 2 fallback distance for exact (marker_hash, class_id) match
constexpr double kStreamWarmupSec = 3.0;              // s: host actor stream must flow this long before removing guest leftovers
constexpr double kStreamTimeoutSec = 5.0;             // s: stream silent longer than this hands NPCTickAI back to guest
constexpr double kUnpairedExpirySec = 5.0;            // s: unpaired guest leftover creature removed after this duration
constexpr double kUnpairedHostSpawnDelaySec = 1.0;    // s: live host creature unpaired this long before guest spawns it
constexpr double kUnpairedHostSpawnCooldownSec = 3.0; // s: retry cooldown between spawn attempts for the same host actor
constexpr double kUnpairedHostStaleSec = 5.0;         // s: drop tracked unpaired host actors absent from stream
constexpr float kLegacyPuppetScaleK = 1.15f;          // BUG-1254 legacy Creature puppet factor (used only with captain_scale off)
constexpr uint32_t kScenarioObjectTypeCreature = 0xE34E8A60u; // cScenarioClass::GetObjectType value for creatures

// Goal kinds in Spore Galactic Adventures (docs/re/adventure.md)
constexpr uint32_t kGoalKindMoveTo = 1;
constexpr uint32_t kGoalKindDefeat = 3;
constexpr uint32_t kGoalKindBring = 6;
constexpr uint32_t kGoalKindCollect = 7;
constexpr uint32_t kGoalKindGive = 9;
constexpr uint32_t kAdventureResourceType = 0x366A930Du;
constexpr uint32_t kAdventureGroup = 0x408A0000u;
// Spore registered "gameplay" pause token (slot 1, flags 3) for cGameTimeManager::Pause/Resume (BUG-1696).
constexpr uint32_t kGaPauseToken = 0x04BF38A7u;
// v0.8.7 shipped space minor 1.11 alongside GA play_full sub-kinds (v0.8.6 shipped space 1.10; BUG-1697).
constexpr uint8_t kV087SpaceMinor = 11;

// Deterministic FNV-1a 32-bit hash for scenario object signatures across machines
inline uint32_t fnv1a_32(const void* data, size_t len, uint32_t h = 2166136261u)
{
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

inline uint32_t fmix32(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

inline uint32_t rotl32(uint32_t v, unsigned r) { return (v << r) | (v >> (32u - r)); }

inline int32_t quantize_f(float v, float scale)
{
    if (!std::isfinite(v))
        return 0;
    double d = (double)v * (double)scale;
    if (d > 1e8)
        d = 1e8;
    else if (d < -1e8)
        d = -1e8;
    return (int32_t)std::llround(d);
}

// ---- BUG-0963: Stable content-based adventure identity ----
// Two players launching Quick Play copies of the same adventure can receive different local DBPF instance IDs
// (cScenarioResource +0x08). Hashing the immutable Play-mode blueprint (act count, class count, avatar spawn pos,
// and an order-independent mix of live marker placements) yields identical place & mission keys across machines
// without depending on local instance IDs or per-player captain keys.
struct ContentSummary {
    uint32_t num_acts = 0;
    uint32_t num_classes = 0;
    uint32_t live_markers = 0;
    int32_t spawn_q[3] = {};
    uint32_t marker_sum = 0;
    uint32_t marker_xor = 0;

    void set_spawn(float x, float y, float z)
    {
        spawn_q[0] = quantize_f(x, 10.f);
        spawn_q[1] = quantize_f(y, 10.f);
        spawn_q[2] = quantize_f(z, 10.f);
    }

    void add_marker(int32_t class_id, float x, float y, float z, float scale)
    {
        int32_t rec[5] = {class_id, quantize_f(x, 10.f), quantize_f(y, 10.f), quantize_f(z, 10.f),
                          quantize_f(scale, 100.f)};
        uint32_t h = fmix32(fnv1a_32(rec, sizeof(rec)));
        marker_sum += h;
        marker_xor ^= rotl32(h, 13u);
        live_markers++;
    }
};

inline bool content_signature(const ContentSummary& s, uint32_t& out_lo, uint32_t& out_hi)
{
    if (s.num_acts == 0 && s.num_classes == 0 && s.live_markers == 0)
        return false;
    uint32_t words[8] = {
        s.num_acts,
        s.num_classes,
        s.live_markers,
        (uint32_t)s.spawn_q[0],
        (uint32_t)s.spawn_q[1],
        (uint32_t)s.spawn_q[2],
        s.marker_sum,
        s.marker_xor,
    };
    uint32_t a = fmix32(fnv1a_32(words, sizeof(words), 2166136261u));
    uint32_t b = fmix32(fnv1a_32(words, sizeof(words), 0x9E3779B9u));
    out_lo = a | 1u;
    out_hi = b | 1u;
    return true;
}

inline wire::Key3 content_mission_key(uint32_t sig_lo, uint32_t sig_hi)
{
    return wire::Key3{{sig_lo | 1u, kAdventureResourceType, sig_hi | 1u}};
}

inline uint32_t content_place(uint32_t sig_lo) { return sig_lo | 1u; }

// Deterministic marker signature from scenario marker (+0x18, 0x24 bytes: class, pos, rot, scale) and class (+0x1C).
// Both machines load the same adventure resource so marker bytes 0..0x24 are identical; wave-spawned creatures with a
// null marker still produce a deterministic non-zero hash from class_id alone.
inline uint32_t marker_sig(const void* marker_bytes_36, int32_t class_id)
{
    uint32_t h = 2166136261u;
    if (marker_bytes_36)
        h = fnv1a_32(marker_bytes_36, 0x24, h);
    else {
        uint32_t zero = 0;
        h = fnv1a_32(&zero, sizeof(zero), h);
    }
    h = fnv1a_32(&class_id, sizeof(class_id), h);
    return h ? h : 1u;
}

// SGA-25: Detects spawner-created scenario instances (EP1 0x00F21EE1..0x00F21F0A -> 0x00EEDD40).
// Spawner-created objects carry either a null marker (+0x18) or the spawner's own cScenarioMarker*
// whose class_id at marker+0x00 differs from the spawned instance's class_id at obj+0x1C.
inline bool is_spawner_created_instance(bool has_readable_marker, int32_t marker_class_id, int32_t obj_class_id)
{
    return !has_readable_marker || marker_class_id != obj_class_id;
}

// SGA-25: Computes a stable visited-tracking object ID for Kind 1 (Move To) and Kind 9 (Give/Deliver) goals.
// Marker-placed instances use their unique marker_sig; spawner-created instances share the spawner's single
// marker_sig, so identify them by paired host_key (domain-mixed so it never collides with marker_sig) or
// return 0 to bypass marker_sig deduplication for unpaired/non-creature spawns.
inline uint32_t resolve_goal_visited_object_id(uint32_t marker_hash, bool spawner_created,
                                               uint32_t paired_host_key = 0)
{
    if (!spawner_created)
        return marker_hash;
    if (paired_host_key != 0) {
        uint32_t h = fmix32(paired_host_key ^ 0x5A3C96A5u);
        return h ? h : 1u;
    }
    return 0u;
}

inline bool peer_supports(const std::vector<net::FamilyRev>& fams, bool has)
{
    return net::compat::has_minor(fams, has, (uint8_t)net::Family::creature, 1, wire::adventure::kCreatureMinor);
}

// Gates v0.8.7+ GA play_full follower->leader sub-kinds (K_PROPOSE_DELTA, K_DEATH_DELTA, Uncredit) so v0.8.7.1
// guests remain 100% compatible with v0.8.6 hosts without bumping messages.def (BUG-1697).
inline bool peer_supports_play_full(const std::vector<net::FamilyRev>& fams, bool has, bool seen_v087_leader = false)
{
    if (seen_v087_leader)
        return true;
    return peer_supports(fams, has) &&
           net::compat::has_minor(fams, has, (uint8_t)net::Family::space, 1, kV087SpaceMinor);
}

// Computes peer IDs that an elected Guest leader should relay to when excluding `except_id` (3-4p self-echo fix,
// BUG-1697). Host (id 0), self, and `except_id` are never targeted.
inline std::vector<uint8_t> guest_leader_relay_targets(const std::vector<uint8_t>& player_ids, uint8_t self_id,
                                                       uint8_t except_id)
{
    std::vector<uint8_t> out;
    out.reserve(player_ids.size());
    for (uint8_t pid : player_ids) {
        if (pid == 0 || pid == self_id || pid == except_id)
            continue;
        out.push_back(pid);
    }
    return out;
}

// Defense-in-depth receiver check for relayed events carrying an origin actor slot (BUG-1697).
inline bool is_self_echo(uint8_t my_id, uint8_t origin_actor_id)
{
    return origin_actor_id != 0xFFu && origin_actor_id == my_id;
}

// Per-captain puppet scale in Galactic Adventures (BUG-0793):
// With exact_scale_fix on, renders the partner captain at its true 1.0x scale (PlayerState.body).
// With exact_scale_fix off, falls back to the legacy 1.15x Creature puppet factor (BUG-1254).
inline float captain_puppet_scale(float remote_body, float own_scale, bool exact_scale_fix)
{
    float base = (std::isfinite(remote_body) && remote_body > 0.05f && remote_body < 50.f)
                     ? remote_body
                     : ((std::isfinite(own_scale) && own_scale > 0.05f && own_scale < 50.f) ? own_scale : 1.0f);
    return exact_scale_fix ? base : base * kLegacyPuppetScaleK;
}

// Defeat goal (kind 3) of a named spatial object must pass natively in every game; holding it causes Spore to fail
// the mission ("You can no longer complete this goal").
inline bool should_pass_credit_natively(uint32_t goal_kind, bool has_spatial)
{
    return goal_kind == kGoalKindDefeat && has_spatial;
}

// Computes how many native o_CreditGoal steps are needed to advance a goal slot from `have` to `target_count`
// (capped at 16 per apply, matching apply_goal_uncredit_native, BUG-1737).
inline int credit_goal_steps(uint8_t done, int32_t have, uint32_t target_count)
{
    if (done != 0 || (target_count > 0 && have >= (int32_t)target_count))
        return 0;
    if (target_count == 0)
        return 1;
    return std::min<int>((int32_t)target_count - have, 16);
}

inline bool goal_restore_in_progress(uint32_t before, uint32_t after, uint32_t target)
{
    return (before < after && after < target) || (target < after && after < before);
}

inline int uncredit_goal_steps(int32_t have, uint32_t target)
{
    return have > (int32_t)target ? std::min(have - (int32_t)target, 16) : 0;
}

// A local pickup or drop already changed native progress. Pending targets
// from before that change must now converge to the journal in either direction.
inline void retarget_bring_jobs(auto& queue, uint32_t run_id, const wire::adventure::GoalData& goal)
{
    if (goal.kind != kGoalKindBring)
        return;
    for (auto& job : queue) {
        using Kind = decltype(job.kind);
        if (job.run_id == run_id && job.goal.kind == goal.kind && job.goal.act == goal.act && job.goal.slot == goal.slot &&
            (job.kind == Kind::CreditGoal || job.kind == Kind::UncreditGoal || job.kind == Kind::RestoreGoal)) {
            job.goal.count = goal.count;
            job.kind = Kind::RestoreGoal;
        }
    }
}

// Keep unfinished 16-step batches ahead of later deltas. Only a restore may add credits.
inline bool drain_goal_job(auto& queue, auto& job, bool restore, uint32_t before, auto apply)
{
    const auto target = job.goal.count;
    if (before == target || (before < target && !restore))
        return false;
    const auto after = apply(before < target);
    if (!goal_restore_in_progress(before, after, target))
        return false;
    queue.push_front(std::move(job));
    return true;
}

// Deduplicates follower K_PROPOSE_DELTA goal proposals by (goal, spatial1) so rapid pickups of distinct items
// within 0.75 s are never suppressed while repeated callbacks for the same item/trigger are throttled (BUG-1737).
struct FollowerProposalDedup {
    static constexpr size_t kMaxRecent = 16;
    static constexpr double kSameSpatialWindowSec = 0.75;

    struct Entry {
        uint32_t run_id = 0;
        uint32_t act = 0;
        uint32_t slot = 0;
        uintptr_t spatial = 0;
        double at = -1e9;
    };

    uint32_t last_run = 0;
    std::vector<Entry> recent;

    void reset()
    {
        last_run = 0;
        recent.clear();
    }

    void clear_goal(uint32_t act, uint32_t slot)
    {
        recent.erase(std::remove_if(recent.begin(), recent.end(),
                                    [act, slot](const Entry& e) { return e.act == act && e.slot == slot; }),
                     recent.end());
    }

    // Returns true if this proposal should be sent, false if it is a duplicate to suppress.
    bool accept(uint32_t run_id, uint32_t act, uint32_t slot, uintptr_t spatial, uint32_t required, double now)
    {
        if (run_id != last_run) {
            last_run = run_id;
            recent.clear();
        }
        // Prune stale entries older than the dedup window.
        for (auto it = recent.begin(); it != recent.end();) {
            if ((now - it->at) >= kSameSpatialWindowSec)
                it = recent.erase(it);
            else
                ++it;
        }
        for (const auto& e : recent) {
            if (e.act != act || e.slot != slot || e.spatial != spatial)
                continue;
            // Exact same (goal, spatial1) in the same tick is always a duplicate.
            if (e.at == now)
                return false;
            // Same non-null spatial object (e.g. avatar in Move-To zone or same item) is suppressed within 0.75 s.
            if (spatial != 0)
                return false;
            // Single-count goal with null spatial is suppressed within 0.75 s while waiting for K_COMMIT.
            if (required <= 1)
                return false;
        }
        if (recent.size() >= kMaxRecent)
            recent.erase(recent.begin());
        recent.push_back({run_id, act, slot, spatial, now});
        return true;
    }
};

// Guest suppresses its own local failure (SetState 6) while connected to an active shared run without a host outcome.
inline bool should_hold_guest_state(int32_t state, bool connected_in_run, bool host_outcome_received)
{
    return connected_in_run && !host_outcome_received && state == 6;
}

// Extended guest state hold check (BUG-1653, BUG-1670):
// Never hold an explicit Pause-menu Abort (prev_state == 4 -> state == 6) so a guest can leave the adventure cleanly.
inline bool should_hold_guest_state_ex(int32_t prev_state, int32_t state, bool connected_in_run,
                                       bool host_outcome_received)
{
    if (prev_state == 4 && state == 6)
        return false;
    return should_hold_guest_state(state, connected_in_run, host_outcome_received);
}

// Captain downed / respawn state machine in Galactic Adventures (BUG-1653, BUG-1816 GD-18):
// Symmetric for both Run Leader (when teammates are standing) and Followers: intercepts lethal damage while shared
// party lives remain, clamps to 1 HP and immobilizes at anchor_pos (suppressing movement, attacks, and goal triggers),
// restores 50% HP on recovery, enforces a 45.0 s revive cooldown, and consumes a shared life on auto-respawn (or fails
// with OutOfLives when 0 lives remain).
struct GuestRespawnState {
    static constexpr uint8_t kDefaultLives = 4;
    static constexpr double kRespawnDelaySec = 5.0;
    static constexpr double kProtectSec = 3.0;
    static constexpr double kReviveCooldownSec = 45.0;
    static constexpr float kTeammateReviveDist = 4.0f;
    static constexpr float kReviveHealthFrac = 0.5f;
    static constexpr float kAnchorSnapDist = 0.5f;

    bool downed = false;
    bool eliminated = false;
    bool allow_teammate_revive = true;
    double downed_at = -1e9;
    double protect_until = -1e9;
    double revive_cooldown_until = -1e9;
    float anchor_pos[3] = {};
    float anchor_rot[4] = {0.f, 0.f, 0.f, 1.f};
    uint8_t lives_remaining = kDefaultLives;

    enum class Event : uint8_t {
        None = 0,
        RevivedByTeammate = 1,
        RespawnAtSpawn = 2,
        OutOfLives = 3,
    };

    void reset(uint8_t initial_lives = kDefaultLives)
    {
        downed = false;
        eliminated = false;
        allow_teammate_revive = true;
        downed_at = -1e9;
        protect_until = -1e9;
        revive_cooldown_until = -1e9;
        anchor_pos[0] = anchor_pos[1] = anchor_pos[2] = 0.f;
        anchor_rot[0] = anchor_rot[1] = anchor_rot[2] = 0.f;
        anchor_rot[3] = 1.f;
        lives_remaining = initial_lives;
    }

    bool is_protected(double now) const { return downed || now < protect_until; }

    bool on_revive_cooldown(double now) const
    {
        return std::isfinite(now) && revive_cooldown_until > -1e8 && now < revive_cooldown_until;
    }

    double revive_cooldown_left(double now) const
    {
        return on_revive_cooldown(now) ? (revive_cooldown_until - now) : 0.0;
    }

    static float revive_health(float max_hp)
    {
        if (!std::isfinite(max_hp) || max_hp <= 0.f)
            return 1.f;
        return std::max(1.f, max_hp * kReviveHealthFrac);
    }

    bool on_lethal_hit(double now, const float pos[3], const float rot[4] = nullptr, bool allow_zero_lives = false)
    {
        if (downed || (!allow_zero_lives && lives_remaining == 0))
            return false;
        downed = true;
        eliminated = false;
        downed_at = now;
        allow_teammate_revive = !on_revive_cooldown(now);
        anchor_pos[0] = pos[0];
        anchor_pos[1] = pos[1];
        anchor_pos[2] = pos[2];
        if (rot && wire::adventure::finite4(rot)) {
            anchor_rot[0] = rot[0];
            anchor_rot[1] = rot[1];
            anchor_rot[2] = rot[2];
            anchor_rot[3] = rot[3];
        } else {
            anchor_rot[0] = anchor_rot[1] = anchor_rot[2] = 0.f;
            anchor_rot[3] = 1.f;
        }
        return true;
    }

    Event tick(double now, float nearest_teammate_dist)
    {
        if (!downed)
            return Event::None;
        if (allow_teammate_revive && std::isfinite(nearest_teammate_dist) && nearest_teammate_dist >= 0.f &&
            nearest_teammate_dist <= kTeammateReviveDist && (now - downed_at) >= 0.5) {
            downed = false;
            protect_until = now + kProtectSec;
            revive_cooldown_until = now + kReviveCooldownSec;
            return Event::RevivedByTeammate;
        }
        if ((now - downed_at) >= kRespawnDelaySec) {
            downed = false;
            if (lives_remaining == 0)
                return Event::OutOfLives;
            lives_remaining--;
            protect_until = now + kProtectSec;
            revive_cooldown_until = now + kReviveCooldownSec;
            return Event::RespawnAtSpawn;
        }
        return Event::None;
    }
};

// Shared party lives pool and downed-player tracking across Leader and Followers (BUG-1816 GD-18, BUG-1871).
// Mission fails when all active players are downed/dead OR a respawn attempt fails with 0 shared lives left.
struct PartyLivesState {
    static constexpr uint8_t kDefaultLives = GuestRespawnState::kDefaultLives;
    static constexpr uint8_t kMaxPlayers = 8;

    uint8_t lives_remaining = kDefaultLives;
    uint8_t active_mask = 0; // bit (1 << pid): active participant in this run
    uint8_t downed_mask = 0; // bit (1 << pid): currently downed/dead captain
    bool exhausted = false;  // true only after a respawn/death failed with 0 lives remaining

    void reset(uint8_t initial_lives = kDefaultLives)
    {
        lives_remaining = initial_lives;
        active_mask = 0;
        downed_mask = 0;
        exhausted = false;
    }

    void set_active(uint8_t pid, bool on)
    {
        if (pid >= kMaxPlayers)
            return;
        uint8_t bit = (uint8_t)(1u << pid);
        if (on) {
            active_mask |= bit;
        } else {
            active_mask &= (uint8_t)~bit;
            downed_mask &= (uint8_t)~bit;
        }
    }

    void set_downed(uint8_t pid, bool down)
    {
        if (pid >= kMaxPlayers)
            return;
        uint8_t bit = (uint8_t)(1u << pid);
        if (down) {
            active_mask |= bit;
            downed_mask |= bit;
        } else {
            downed_mask &= (uint8_t)~bit;
        }
    }

    bool is_active(uint8_t pid) const { return pid < kMaxPlayers && ((active_mask & (1u << pid)) != 0); }

    bool is_downed(uint8_t pid) const { return pid < kMaxPlayers && ((downed_mask & (1u << pid)) != 0); }

    uint8_t active_count() const
    {
        uint8_t c = 0;
        for (uint8_t i = 0; i < kMaxPlayers; i++)
            if (active_mask & (1u << i))
                c++;
        return c;
    }

    bool has_standing_teammate(uint8_t self_pid) const
    {
        uint8_t standing = (uint8_t)(active_mask & (uint8_t)~downed_mask);
        if (self_pid < kMaxPlayers)
            standing &= (uint8_t)~(1u << self_pid);
        return standing != 0;
    }

    bool all_downed() const { return active_mask != 0 && (active_mask & (uint8_t)~downed_mask) == 0; }

    // Consumes one shared life; returns true if a life was available (4->3, 3->2, 2->1, 1->0),
    // false if 0 lives remained before the attempt (BUG-1871).
    bool consume_life()
    {
        if (lives_remaining == 0) {
            exhausted = true;
            return false;
        }
        lives_remaining--;
        return true;
    }

    // Never fail while captains are standing alive at lives_remaining == 0; fail only on party wipe
    // (all_downed(), including lives_remaining == 0 && all_downed()) or after an out-of-lives respawn attempt.
    bool should_fail_mission() const { return exhausted || all_downed(); }
};

// Symmetric GA Play party difficulty scaling (BUG-1816 GD-44 + BUG-2076):
// Computes the scaling percentage from `all.party_difficulty` and active adventure participant count so Host and
// Guests (including when a Guest is elected Run Leader) scale identically. Under `auto` (choice == 4), applies
// +25% per extra captain (1p=100%, 2p=125%, 3p=150%, 4p=175%, cap 200%); fixed choices support 100%..300%.
// Suppressed to 100% for solo-in-GA runs (active_players <= 1) and Space Rivals sessions.
inline int adventure_party_percent(int choice, int active_players, bool rivals_mode = false)
{
    if (rivals_mode || active_players <= 1)
        return 100;
    switch (choice) {
    case 0: return 100; // party::k100
    case 1: return 125; // party::k125
    case 2: return 150; // party::k150
    case 3: return 200; // party::k200
    case 4: return std::min(200, 100 + 25 * (active_players - 1)); // party::kAuto (BUG-2076)
    case 5: return 250; // party::k250
    case 6: return 300; // party::k300
    default: return 100;
    }
}

// Resolves active GA party difficulty percent on Host or Guest:
// - Suppressed to 100% for solo-in-GA (active_players <= 1) and Space Rivals sessions.
// - On Host only, respects `coop.fix core.party_tuning off` (party::percent_now() == 100 despite choice != k100).
// - On Guests, never gated on party::percent_now() == 100 so elected Guest Leaders and Guest Followers
//   still scale cleanly in 2p-4p co-op GA runs.
inline int resolve_ga_party_percent(bool is_host, int choice, int active_players, int party_percent_now,
                                    bool rivals_mode = false)
{
    if (rivals_mode || active_players <= 1)
        return 100;
    if (is_host && choice != 0 && party_percent_now == 100)
        return 100;
    return adventure_party_percent(choice, active_players, rivals_mode);
}

// SGA-21: Unified GA party scaling resolver driven directly by the core.party_tuning switch on both Host and Guests.
// Returns 100 whenever tuning is disabled, in Space Rivals, or when running GA solo (active_players <= 1).
inline int resolve_ga_party_percent_tuned(bool tuning_on, int choice, int active_players, bool rivals_mode = false)
{
    if (!tuning_on)
        return 100;
    return adventure_party_percent(choice, active_players, rivals_mode);
}

inline float scale_player_hit_npc(float damage, int pct)
{
    if (!std::isfinite(damage) || damage <= 0.f || pct <= 0 || pct == 100)
        return damage;
    return damage * 100.f / (float)pct;
}

// Adjusts a Run Leader's direct hit in adventure::damage_filter before npc.cpp applies `npc_pct`
// so the combined multiplier equals `100 / want_pct` without double-scaling (BUG-1816 GD-44).
inline float scale_leader_direct_hit_compensation(float damage, int want_pct, int npc_pct)
{
    if (!std::isfinite(damage) || damage <= 0.f || want_pct <= 0 || npc_pct <= 0 || want_pct == npc_pct)
        return damage;
    return damage * (float)npc_pct / (float)want_pct;
}

// Adjusts an NPC->avatar hit in adventure::damage_filter after npc.cpp applied party::npc_hits_player at `npc_pct`
// so solo-in-GA and Space Rivals runs stay at 100% and co-op GA runs match `want_pct` symmetrically.
inline float scale_npc_hit_player_compensation(float damage, int want_pct, int npc_pct)
{
    if (!std::isfinite(damage) || damage <= 0.f || want_pct <= 0 || npc_pct <= 0 || want_pct == npc_pct)
        return damage;
    return damage * (float)want_pct / (float)npc_pct;
}

// Per-captain powerups: MedKit (1) and EnergyKit (2) are never broadcast as destructive deletions so every captain
// can collect their own health/energy pickup; buff pads (3..5) still sync normally (BUG-1816 GD-63).
inline bool should_sync_powerup_destroy(uint32_t pkind) { return pkind >= 3u && pkind <= 5u; }

// Bounded Ally Heal radius (m) so AB_ALLY_HEAL only heals nearby teammates/posse instead of map-wide (BUG-1816 GD-63).
constexpr float kAllyHealMaxRange = 35.0f;
inline bool within_ally_heal_range(const float caster_pos[3], const float target_pos[3],
                                   float max_range = kAllyHealMaxRange)
{
    if (!wire::finite3(caster_pos) || !wire::finite3(target_pos) || !std::isfinite(max_range) || max_range <= 0.f)
        return false;
    float dx = target_pos[0] - caster_pos[0];
    float dy = target_pos[1] - caster_pos[1];
    float dz = target_pos[2] - caster_pos[2];
    return (dx * dx + dy * dy + dz * dz) <= max_range * max_range;
}

// Only the Run Leader may change adventure speed (1x/2x/3x) or pause/resume the shared run (BUG-1816 GD-63).
inline bool should_accept_time_sync(bool sender_is_leader, uint8_t op)
{
    if (!sender_is_leader)
        return false;
    return op == 1u || op == 2u; // TIME_PAUSE or TIME_SPEED
}

// Gather threshold (m) when advancing to a new Act so far-away Followers are not stranded across the planet (BUG-1816 GD-63).
constexpr float kActJumpGatherDist = 50.0f;
inline bool should_gather_on_act_jump(float dist_to_leader, bool downed, bool cinematic)
{
    return !downed && !cinematic && std::isfinite(dist_to_leader) && dist_to_leader > kActJumpGatherDist;
}

// Offset in the leader's tangent plane. A world XY offset can put a follower 2.5 m
// below a raised platform, which the terrain-only ground correction cannot see.
inline bool act_gather_destination(const net::Vec3& target, uint8_t peer, net::Vec3& dst)
{
    float r = std::sqrt(target.x * target.x + target.y * target.y + target.z * target.z);
    if (!std::isfinite(r) || r < 1.f)
        return false;
    net::Vec3 up{target.x / r, target.y / r, target.z / r};
    // Cross a nonparallel axis with up, then rotate odd slots by a quarter turn.
    net::Vec3 t = std::fabs(up.y) < 0.9f ? net::Vec3{up.z, 0, -up.x} : net::Vec3{0, -up.z, up.y};
    if (peer & 1u)
        t = {up.y * t.z - up.z * t.y, up.z * t.x - up.x * t.z, up.x * t.y - up.y * t.x};
    float k = ((peer & 2u) ? -2.5f : 2.5f) / std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
    dst = {target.x + k * t.x, target.y + k * t.y, target.z + k * t.z};
    return true;
}

// Filters out zero and remapped remote-copy instance keys (0x7A...... partner captain, 0x7D...... host world remap)
// when selecting a joiner's own captain key for Quick Join (BUG-1816 GD-63).
inline bool is_local_own_captain_key(uint32_t instance)
{
    if (instance == 0)
        return false;
    uint32_t hi = instance & 0xFF000000u;
    return hi != 0x7A000000u && hi != 0x7D000000u;
}

enum class QuickJoinCaptain { Mission, Selected, Previous, Search };

inline QuickJoinCaptain quick_join_captain(bool follows_host, bool explicit_choice, bool cached)
{
    if (follows_host)
        return QuickJoinCaptain::Mission;
    if (explicit_choice)
        return QuickJoinCaptain::Selected;
    return cached ? QuickJoinCaptain::Previous : QuickJoinCaptain::Search;
}

// P0-22: Matches cScenarioPlayMode::Unlink (EP1 0x00F1B140): Kind 6 (Bring Key to Gate) checks unordered
// (gate_cls, key_cls) against (param_a, param_b); Kind 8 (Pick Up Key) checks param_a == key_cls.
inline bool should_unlink_goal_on_gate_open(uint32_t kind, int32_t param_a, int32_t param_b, int32_t gate_cls,
                                            int32_t key_cls)
{
    if (kind == 6u) {
        if (gate_cls < 0 || key_cls < 0)
            return false;
        return (param_a == gate_cls && param_b == key_cls) || (param_a == key_cls && param_b == gate_cls);
    }
    if (kind == 8u)
        return key_cls >= 0 && param_a == key_cls;
    return false;
}

// P0-23: Mind Meld (ApplyAttackEffect case 0x49, EP1 0x00C206F4..0x00C20702) sets +0xE68 = 1 and +0xE6C = 15000 ms.
constexpr uint32_t kMindMeldDefaultMs = 15000u;
inline uint32_t mind_meld_duration_ms(float duration_sec)
{
    if (!std::isfinite(duration_sec) || duration_sec <= 0.f)
        return kMindMeldDefaultMs;
    float clamped = std::clamp(duration_sec, 1.f, 60.f);
    return (uint32_t)std::lround(clamped * 1000.f);
}

// Mind Meld (0x49) calls cPosseSimulator::AddMember internally while creature+0xE68 != 0.
// Skip emitting AB_POSSE_RECRUIT on mind-melded targets so receivers do not apply Mind Meld twice and
// underflow mnUncountedMembers.
inline bool should_emit_posse_recruit(bool is_mind_melded) { return !is_mind_melded; }

// Suppresses native CreditGoal calls triggered as side effects of mirrored AB_SOCIAL_SUCCESS, AB_POSSE_RECRUIT,
// AB_CHARM, or PROP_GATE_OPEN so multi-count Befriend/Ally/Bring goals do not double-credit (0 -> 2).
inline bool should_suppress_credit_goal(bool suppress_flag) { return suppress_flag; }

// Vehicle HP sync threshold in follower_apply_vehicles: any update also refreshes g_buildings[lser].hp so
// poll_building_deaths does not echo PROP_DAMAGE back to the leader. Never revive a locally dead vehicle (BUG-2167).
inline bool should_sync_vehicle_hp(float local_hp, float remote_hp)
{
    return std::isfinite(local_hp) && std::isfinite(remote_hp) && local_hp > 0.f && remote_hp > 0.f &&
           std::fabs(local_hp - remote_hp) > 0.05f;
}

// Per-source Quick Play adventure invitation book (BUG-2172):
// Tracks active offers by source peer, preserves a stable displayed selection while its source stays unchanged,
// supports deliberate switching when multiple missions are active, and validates queued launches against
// source, mission, session generation, and withdrawal.
static constexpr uint8_t kNoInviteSource = 0xFF;

struct InviteOffer {
    uint8_t source = kNoInviteSource;
    wire::Key3 raw_key;
    wire::Key3 mission;
    std::string title;
    bool have_local = false;

    bool active() const { return source != kNoInviteSource && raw_key.v[0] != 0; }
    bool same_target(const InviteOffer& o) const { return raw_key == o.raw_key && mission == o.mission; }
    bool same_content(const InviteOffer& o) const { return same_target(o) && title == o.title; }
};

struct InviteUpdate {
    bool offer_changed = false;     // source added, removed, or changed (raw_key/mission/title)
    bool should_announce = false;   // announce once in feed/log (suppressed on unchanged repeats or identical live offer)
    bool selection_changed = false; // selected offer's (source, raw_key, mission) changed or was withdrawn
};

class InviteBook {
  public:
    void clear()
    {
        offers_.clear();
        selected_source_ = kNoInviteSource;
    }

    bool empty() const { return offers_.empty(); }
    size_t size() const { return offers_.size(); }
    uint8_t selected_source() const { return selected_source_; }

    const InviteOffer* find(uint8_t source) const
    {
        auto it = offers_.find(source);
        return it == offers_.end() ? nullptr : &it->second;
    }

    const InviteOffer* selected() const
    {
        if (selected_source_ == kNoInviteSource)
            return nullptr;
        return find(selected_source_);
    }

    std::vector<InviteOffer> list() const
    {
        std::vector<InviteOffer> out;
        out.reserve(offers_.size());
        for (const auto& [src, offer] : offers_)
            out.push_back(offer);
        return out;
    }

    InviteUpdate upsert(uint8_t source, wire::Key3 raw_key, wire::Key3 mission, const std::string& title, bool have_local)
    {
        if (source == kNoInviteSource || raw_key.v[0] == 0)
            return withdraw(source);

        InviteOffer incoming;
        incoming.source = source;
        incoming.raw_key = raw_key;
        incoming.mission = mission;
        incoming.title = title;
        incoming.have_local = have_local;

        auto it = offers_.find(source);
        const bool had = (it != offers_.end());
        if (had && it->second.same_content(incoming)) {
            it->second.have_local = have_local;
            return {};
        }

        bool duplicate_elsewhere = false;
        for (const auto& [other_src, other] : offers_) {
            if (other_src != source && other.same_content(incoming)) {
                duplicate_elsewhere = true;
                break;
            }
        }

        const bool sel_target_changed = (selected_source_ == source) && (!had || !it->second.same_target(incoming));
        offers_[source] = std::move(incoming);

        InviteUpdate res;
        res.offer_changed = true;
        res.should_announce = !duplicate_elsewhere;
        if (selected_source_ == kNoInviteSource || !offers_.count(selected_source_)) {
            selected_source_ = source;
            res.selection_changed = true;
        } else if (sel_target_changed) {
            res.selection_changed = true;
        }
        return res;
    }

    InviteUpdate withdraw(uint8_t source)
    {
        auto it = offers_.find(source);
        if (it == offers_.end())
            return {};
        offers_.erase(it);
        InviteUpdate res;
        res.offer_changed = true;
        if (selected_source_ == source) {
            selected_source_ = offers_.empty() ? kNoInviteSource : offers_.begin()->first;
            res.selection_changed = true;
        }
        return res;
    }

    bool select(uint8_t source)
    {
        if (source == selected_source_ || !offers_.count(source))
            return false;
        selected_source_ = source;
        return true;
    }

    bool cycle()
    {
        if (offers_.size() <= 1)
            return false;
        auto it = offers_.find(selected_source_);
        if (it == offers_.end()) {
            selected_source_ = offers_.begin()->first;
            return true;
        }
        ++it;
        if (it == offers_.end())
            it = offers_.begin();
        selected_source_ = it->first;
        return true;
    }

    // Offer the host should relay to guest `peer_id` (prefers the host's selected source when it is not peer_id).
    const InviteOffer* offer_for_peer(uint8_t peer_id) const
    {
        if (selected_source_ != kNoInviteSource && selected_source_ != peer_id) {
            if (const auto* sel = find(selected_source_))
                return sel;
        }
        for (const auto& [src, offer] : offers_) {
            if (src != peer_id)
                return &offer;
        }
        return nullptr;
    }

  private:
    std::map<uint8_t, InviteOffer> offers_;
    uint8_t selected_source_ = kNoInviteSource;
};

// A callback can outlive its invite, even across reconnects to the same mission.
// A superseded callback must not consume a newer click.
struct DeferredAdventureJoin {
    bool queued = false;
    uintptr_t ticket = 0;
    uint32_t session = 0;
    uint8_t source = kNoInviteSource;
    wire::Key3 raw_key, mission, captain;

    void cancel() { queued = false; }

    void* queue(uint32_t generation, const auto& invite, wire::Key3 chosen)
    {
        queued = true;
        session = generation;
        source = kNoInviteSource;
        raw_key = invite.raw_key;
        mission = invite.mission;
        captain = chosen;
        return reinterpret_cast<void*>(++ticket);
    }

    bool take(void* token, uint32_t generation, bool connected, const auto& invite)
    {
        if (!queued || reinterpret_cast<uintptr_t>(token) != ticket)
            return false;
        queued = false;
        return session == generation && connected && invite.active &&
               invite.raw_key == raw_key && invite.mission == mission;
    }

    void* queue_offer(uint32_t generation, const InviteOffer& offer, wire::Key3 chosen)
    {
        queued = true;
        session = generation;
        source = offer.source;
        raw_key = offer.raw_key;
        mission = offer.mission;
        captain = chosen;
        return reinterpret_cast<void*>(++ticket);
    }

    bool take_offer(void* token, uint32_t generation, bool connected, const InviteBook& book)
    {
        if (!queued || reinterpret_cast<uintptr_t>(token) != ticket)
            return false;
        queued = false;
        if (session != generation || !connected)
            return false;
        const InviteOffer* cur = book.selected();
        if (!cur || !cur->active())
            return false;
        return cur->source == source && cur->raw_key == raw_key && cur->mission == mission;
    }
};

// Results close Quick Join, but captains still participate in leader election for Play Again.
inline bool quick_join_open(int32_t state) { return state != 5 && state != 6; }

// Under no-MP-pause (pause_guard), GA Esc menu (state == 4) keeps live simulation running;
// SGA-05: Hold the entire g_adv_jobs queue FIFO-intact in both Esc modes so destructive kills,
// befriends/allies, prop explosions, building/vehicle kills, and goal credits never execute while Spore's
// native state==3 gates (0x00F1ACF6, 0x00F1C83A, 0x00F1D316, 0x00F1D3E6, 0x00F1B474) silently drop credits.
inline bool is_live_play_state(int32_t state, bool no_mp_pause)
{
    return state == 3 || (state == 4 && no_mp_pause);
}

inline bool should_hold_adv_jobs_queue(int32_t state, bool /*no_mp_pause*/)
{
    return state == 4;
}

inline bool adv_job_requires_state3(uint8_t job_kind, uint8_t /*prop_subtype*/ = 0)
{
    return job_kind != 0u;
}

// Charge (0x1F) knockback matches retail EP1 sKnockbackScale (0x01582ED0 = 10.0f) and skips
// avatar-flagged (+0xB58 & 0x200) or baby (+0xB34 == 0) targets (EP1 0x00C20768).
constexpr float kChargeKnockbackScale = 10.0f;
inline float charge_knockback_strength(float power, bool is_avatar_or_baby)
{
    if (is_avatar_or_baby || !std::isfinite(power))
        return 0.f;
    return std::clamp(power * 0.01f, 0.1f, 1.0f) * kChargeKnockbackScale;
}

// Poison Blade DoT (SPCreatureBase.cpp:8242): deduplicated per target (refreshes active entry instead of
// stacking), ticks every 0.25 s dealing dps * 0.25f with damageType = 7 (kPoison) inclusive of final tick.
constexpr double kPoisonDotRateSec = 0.25;
constexpr int kPoisonDotDamageType = 7;

struct PoisonDotEntry {
    uint32_t run_id = 0;
    uint32_t target_serial = 0;
    float dps = 0.f;
    double next_tick = 0.0;
    double end_at = 0.0;
};

struct PoisonDotTracker {
    static constexpr size_t kMaxEntries = 32;
    std::vector<PoisonDotEntry> entries;
    bool paused = false;
    double paused_at = 0.0;

    void clear()
    {
        entries.clear();
        paused = false;
        paused_at = 0.0;
    }
    bool empty() const { return entries.empty(); }
    size_t size() const { return entries.size(); }

    void shift_entries(double dt)
    {
        if (!std::isfinite(dt) || dt <= 0.0)
            return;
        for (auto& e : entries) {
            e.next_tick += dt;
            e.end_at += dt;
        }
    }

    // SGA-05: Freeze DoT timer accumulation while Esc menu (state == 4) is open under no-MP-pause so
    // ticks neither fire during state == 4 nor burst all at once on Esc resume.
    void pause(double now)
    {
        if (!paused && std::isfinite(now)) {
            paused = true;
            paused_at = now;
        }
    }

    void resume(double now)
    {
        if (!paused)
            return;
        if (std::isfinite(now))
            shift_entries(now - paused_at);
        paused = false;
        paused_at = 0.0;
    }

    void apply_or_refresh(uint32_t run_id, uint32_t target_serial, float dps, double duration_sec, double now)
    {
        if (run_id == 0 || target_serial == 0 || !std::isfinite(dps) || dps <= 0.f ||
            !std::isfinite(duration_sec) || duration_sec <= 0.f || !std::isfinite(now))
            return;
        if (paused) {
            shift_entries(now - paused_at);
            paused_at = now;
        }
        float clamped_dps = std::clamp(dps, 0.5f, 200.f);
        double clamped_dur = std::clamp(duration_sec, kPoisonDotRateSec, 30.0);
        double end_at = now + clamped_dur;
        for (auto& e : entries) {
            if (e.target_serial == target_serial) {
                e.run_id = run_id;
                e.dps = clamped_dps;
                if (e.next_tick <= now || e.next_tick > now + kPoisonDotRateSec)
                    e.next_tick = now + kPoisonDotRateSec;
                e.end_at = end_at;
                return;
            }
        }
        if (entries.size() >= kMaxEntries)
            return;
        entries.push_back({run_id, target_serial, clamped_dps, now + kPoisonDotRateSec, end_at});
    }

    struct DueTick {
        uint32_t target_serial = 0;
        float damage = 0.f;
    };

    std::vector<DueTick> step(uint32_t active_run_id, double now)
    {
        if (paused)
            resume(now);
        std::vector<DueTick> due;
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->run_id != active_run_id) {
                it = entries.erase(it);
                continue;
            }
            while (it->next_tick <= now + 1e-6 && it->next_tick <= it->end_at + 1e-6) {
                due.push_back({it->target_serial, it->dps * (float)kPoisonDotRateSec});
                it->next_tick += kPoisonDotRateSec;
            }
            if (it->next_tick > it->end_at + 1e-6)
                it = entries.erase(it);
            else
                ++it;
        }
        return due;
    }

    void erase_target(uint32_t target_serial)
    {
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [target_serial](const PoisonDotEntry& e) {
                                         return e.target_serial == target_serial;
                                     }),
                      entries.end());
    }
};

// Tracks per-(act, slot) per-peer hold counts for Goal Kind 6 ("Bring X to Y" / Proximity Hold) so Leader
// never uncredits while any peer still holds satisfaction and Followers never uncredit a slot they did not hold.
struct Kind6HoldTracker {
    static constexpr uint8_t kMaxPeers = 8;
    struct SlotCounts {
        uint8_t by_peer[kMaxPeers] = {};
        uint32_t required = 1;
    };
    std::map<uint64_t, SlotCounts> slots;
    // COMMIT and UNCREDIT carry absolute counts. Keep the newest one even when
    // the last holder disappears or Esc prevents the native journal drain.
    struct Confirmed {
        uint32_t seq = 0;
        wire::adventure::GoalData goal;
    };
    std::map<uint64_t, Confirmed> confirmed;
    bool changed = false;

    static uint64_t key(uint32_t act, uint32_t slot) { return ((uint64_t)act << 32) | slot; }

    void reset()
    {
        slots.clear();
        confirmed.clear();
        changed = false;
    }

    bool peer_holds(uint32_t act, uint32_t slot, uint8_t peer_id) const
    {
        if (peer_id >= kMaxPeers)
            return false;
        auto it = slots.find(key(act, slot));
        return it != slots.end() && it->second.by_peer[peer_id] > 0;
    }

    uint32_t total_holds(uint32_t act, uint32_t slot) const
    {
        auto it = slots.find(key(act, slot));
        if (it == slots.end())
            return 0;
        uint32_t sum = 0;
        for (uint8_t c : it->second.by_peer)
            sum += c;
        return sum;
    }

    bool any_holds(uint32_t act, uint32_t slot) const { return total_holds(act, slot) > 0; }

    uint8_t peer_mask(uint32_t act, uint32_t slot) const
    {
        auto it = slots.find(key(act, slot));
        if (it == slots.end())
            return 0;
        uint8_t m = 0;
        for (uint8_t i = 0; i < kMaxPeers; i++)
            if (it->second.by_peer[i] > 0)
                m |= (uint8_t)(1u << i);
        return m;
    }

    // Records `peer_id` satisfying (act, slot). For single-count goals (required <= 1), each peer caps at 1 hold;
    // for multi-count goals (required > 1), allows up to `required` holds per peer.
    void add_hold(uint32_t act, uint32_t slot, uint8_t peer_id, uint32_t required = 1)
    {
        if (peer_id >= kMaxPeers)
            return;
        auto& sc = slots[key(act, slot)];
        uint32_t cap = std::clamp(required > 0 ? required : 1u, 1u, 255u);
        sc.required = std::max(sc.required, cap);
        if (sc.by_peer[peer_id] < cap) {
            sc.by_peer[peer_id]++;
            changed = true;
        }
    }

    // Removes one hold from `peer_id`. Returns true ONLY if `peer_id` held satisfaction AND removing it should
    // decrement the authoritative goal count (total becomes 0 for required <= 1, or drops below required for > 1).
    bool remove_hold(uint32_t act, uint32_t slot, uint8_t peer_id, uint32_t required = 1)
    {
        if (peer_id >= kMaxPeers)
            return false;
        auto it = slots.find(key(act, slot));
        if (it == slots.end() || it->second.by_peer[peer_id] == 0)
            return false;
        it->second.by_peer[peer_id]--;
        changed = true;
        uint32_t req = std::max(required > 0 ? required : 1u, it->second.required);
        uint32_t sum = 0;
        for (uint8_t c : it->second.by_peer)
            sum += c;
        if (sum == 0)
            slots.erase(it);
        return req <= 1u ? (sum == 0) : (sum < req);
    }

    struct DroppedHold {
        uint32_t act = 0;
        uint32_t slot = 0;
        uint32_t drop_count = 0;
    };

    // Optional reliable suffix on WELCOME and Bring journal updates. Mirror only
    // the current act, separately from speculative local pickup proposals.
    void write_tail(net::Writer& w, uint32_t act) const
    {
        static_assert(wire::adventure::kMaxGoalSlot < 16);
        uint16_t mask = 0;
        for (uint32_t slot = 0; slot <= wire::adventure::kMaxGoalSlot; ++slot)
            if (slots.count(key(act, slot)))
                mask |= (uint16_t)(1u << slot);
        w.u8((uint8_t)act);
        w.u16(mask);
        for (uint32_t slot = 0; slot <= wire::adventure::kMaxGoalSlot; ++slot) {
            if (!(mask & (1u << slot)))
                continue;
            const auto& sc = slots.at(key(act, slot));
            w.u8((uint8_t)sc.required);
            for (auto n : sc.by_peer)
                w.u8(n);
        }
    }

    bool read_tail(net::Reader& r)
    {
        if (!r.left())
            return true; // legacy leader
        const uint32_t act = r.u8();
        const uint16_t mask = r.u16();
        if (!r.ok() || act > wire::adventure::kMaxAct)
            return false;
        Kind6HoldTracker next;
        for (uint32_t slot = 0; slot <= wire::adventure::kMaxGoalSlot; ++slot) {
            if (!(mask & (1u << slot)))
                continue;
            auto& sc = next.slots[key(act, slot)];
            sc.required = r.u8();
            if (!sc.required)
                return false;
            for (auto& n : sc.by_peer) {
                n = r.u8();
                if (!r.ok() || n > sc.required)
                    return false;
            }
        }
        slots.swap(next.slots);
        return true;
    }

    // Clear a departing peer from matching slots and report only effective drops after saturation.
    std::vector<DroppedHold> clear_peer(uint8_t peer_id, bool confirmed_only = false)
    {
        std::vector<DroppedHold> out;
        if (peer_id >= kMaxPeers)
            return out;
        for (auto it = slots.begin(); it != slots.end();) {
            uint8_t had = it->second.by_peer[peer_id];
            if (had == 0 || (confirmed_only && !confirmed.count(it->first))) {
                ++it;
                continue;
            }
            uint32_t req = std::max(1u, it->second.required);
            uint32_t before_sum = 0;
            for (uint8_t c : it->second.by_peer)
                before_sum += c;
            it->second.by_peer[peer_id] = 0;
            changed = true;
            uint32_t after_sum = before_sum - had;
            uint32_t before_eff = std::min(before_sum, req);
            uint32_t after_eff = std::min(after_sum, req);
            if (after_eff < before_eff) {
                out.push_back({(uint32_t)(it->first >> 32), (uint32_t)(it->first & 0xFFFFFFFFu),
                               before_eff - after_eff});
            }
            if (after_sum == 0)
                it = slots.erase(it);
            else
                ++it;
        }
        return out;
    }
};

inline bool goal_tracks_visited_objects(uint32_t kind)
{
    return kind == kGoalKindMoveTo || kind == kGoalKindGive;
}

// Tracks visited scenario object identities per (act, slot) on Leader and Followers so multi-count Move-To (Kind 1)
// and Give/Deliver (Kind 9) goals never double-credit across captains, compaction, or leadership handoffs (BUG-2162).
struct GoalVisitedTracker {
    static constexpr uint8_t kTailTag = 0x56u; // 'V': optional trailing snapshot on K_WELCOME
    static constexpr uint8_t kMaxWirePerSlot = 64u;
    static constexpr size_t kMaxWireTotal = 200u;

    std::map<uint64_t, std::unordered_set<uint32_t>> visited;

    static uint64_t key(uint32_t act, uint32_t slot) { return ((uint64_t)act << 32) | slot; }

    void reset() { visited.clear(); }

    // Returns true if this object_id was not yet visited for (act, slot) (or obj_id == 0).
    bool mark_visited(uint32_t act, uint32_t slot, uint32_t obj_id)
    {
        if (obj_id == 0)
            return true;
        return visited[key(act, slot)].insert(obj_id).second;
    }

    bool is_visited(uint32_t act, uint32_t slot, uint32_t obj_id) const
    {
        if (obj_id == 0)
            return false;
        auto it = visited.find(key(act, slot));
        return it != visited.end() && it->second.count(obj_id) != 0;
    }

    // Optional trailing snapshot on K_WELCOME (written only when `act` has at least one visited object,
    // so empty sets keep K_WELCOME byte-identical and legacy 0.8.15 readers ignore the trailing bytes).
    void write_tail(net::Writer& w, uint32_t act) const
    {
        static_assert(wire::adventure::kMaxGoalSlot < 16);
        if (act > wire::adventure::kMaxAct)
            return;
        std::vector<uint32_t> by_slot[16];
        uint16_t mask = 0;
        size_t total = 0;
        for (uint32_t slot = 0; slot <= wire::adventure::kMaxGoalSlot && total < kMaxWireTotal; ++slot) {
            auto it = visited.find(key(act, slot));
            if (it == visited.end() || it->second.empty())
                continue;
            std::vector<uint32_t> ids(it->second.begin(), it->second.end());
            std::sort(ids.begin(), ids.end());
            ids.erase(std::remove(ids.begin(), ids.end(), 0u), ids.end());
            size_t cap = std::min<size_t>(kMaxWirePerSlot, kMaxWireTotal - total);
            if (ids.size() > cap)
                ids.resize(cap);
            if (ids.empty())
                continue;
            mask |= (uint16_t)(1u << slot);
            total += ids.size();
            by_slot[slot] = std::move(ids);
        }
        if (mask == 0)
            return;
        w.u8(kTailTag);
        w.u8((uint8_t)act);
        w.u16(mask);
        for (uint32_t slot = 0; slot <= wire::adventure::kMaxGoalSlot; ++slot) {
            if (!(mask & (1u << slot)))
                continue;
            w.u8((uint8_t)by_slot[slot].size());
            for (uint32_t id : by_slot[slot])
                w.u32(id);
        }
    }

    bool read_tail(net::Reader& r)
    {
        if (!r.left())
            return true; // legacy leader or no visited landmarks in this act
        const uint8_t tag = r.u8();
        const uint32_t act = r.u8();
        const uint16_t mask = r.u16();
        if (!r.ok() || tag != kTailTag || act > wire::adventure::kMaxAct || mask == 0)
            return false;
        std::map<uint64_t, std::unordered_set<uint32_t>> parsed;
        size_t total = 0;
        for (uint32_t slot = 0; slot <= wire::adventure::kMaxGoalSlot; ++slot) {
            if (!(mask & (1u << slot)))
                continue;
            const uint8_t count = r.u8();
            if (!r.ok() || count == 0 || count > kMaxWirePerSlot || total + count > kMaxWireTotal)
                return false;
            auto& dst = parsed[key(act, slot)];
            for (uint8_t i = 0; i < count; ++i) {
                const uint32_t obj = r.u32();
                if (!r.ok() || obj == 0)
                    return false;
                dst.insert(obj);
            }
            total += count;
        }
        for (auto it = visited.begin(); it != visited.end();) {
            if ((uint32_t)(it->first >> 32) == act)
                it = visited.erase(it);
            else
                ++it;
        }
        for (auto& kv : parsed)
            visited[kv.first] = std::move(kv.second);
        return true;
    }
};

template <class Message>
struct WithBringHolds {
    Message base;
    const Kind6HoldTracker& holds;
    uint32_t act;
    const GoalVisitedTracker* visited = nullptr;
    void write(net::Writer& w) const
    {
        base.write(w);
        if constexpr (requires { base.goal; })
            if (base.goal.kind != kGoalKindBring)
                return;
        holds.write_tail(w, act);
        if (visited)
            visited->write_tail(w, act);
    }
};
template <class Message>
WithBringHolds(Message, const Kind6HoldTracker&, uint32_t) -> WithBringHolds<Message>;
template <class Message>
WithBringHolds(Message, const Kind6HoldTracker&, uint32_t, const GoalVisitedTracker*) -> WithBringHolds<Message>;

// P0-23: ApplyAttackEffect (EP1 0x00C20390) returns bTargetDead (true ONLY when target died).
// Ability FX tracking must run on both lethal and non-lethal hits whenever want_track is true.
inline bool should_track_ability_hit(bool want_track, bool /*apply_attack_returned_dead*/) { return want_track; }

// P0-23: Returns true if an ability's combat effect table contains effectType == 4 (Cone Stun) with positive chance.
inline bool ability_has_cone_stun(const uint32_t* effect_types, size_t effect_count, const float* chances,
                                  size_t chance_count)
{
    if (!effect_types || effect_count == 0)
        return false;
    size_t n = std::min<size_t>(effect_count, 8u);
    for (size_t i = 0; i < n; i++) {
        if (effect_types[i] != 4u)
            continue;
        if (chances && i < chance_count) {
            float c = chances[i];
            if (!std::isfinite(c) || c <= 0.f)
                continue;
        }
        return true;
    }
    return false;
}

// P1-44: Pure predicate for h_MatchesBehaviorTarget (EP1 0x00C7D230).
// Author-placed behaviors targeting "Team" (kind 1) match when target_id == avatar_pol_id;
// behaviors targeting "The Captain" (kind 8) match any living, non-downed partner puppet.
inline bool should_match_partner_behavior_target(uint32_t kind, uint32_t target_id, uint32_t avatar_pol_id,
                                                 bool is_living_partner_puppet, bool is_downed)
{
    if (!is_living_partner_puppet || is_downed)
        return false;
    if (kind == 8u)
        return true;
    if (kind == 1u)
        return avatar_pol_id == target_id;
    return false;
}

// P1-45: cScenarioPlayMode::SetFailReason (EP1 0x00F1B520) only populates ws54 for fail reasons 0, 1, 4.
// Reasons 2 (Defend-Failed) and 3 (Impossible-Goal) must invoke PB::SetMode (EP1 0x00F1B610).
inline bool outcome_uses_set_fail_mode(int32_t fail_reason)
{
    return fail_reason == 2 || fail_reason == 3;
}

struct OutcomeFailDetail {
    bool has_reason = false;
    int32_t fail_reason = 0;
    bool has_goal = false;
    int32_t goal_slot = -1;
    int32_t goal_type = 0;
};

// Backward-compatible optional tail on wire::adventure::K_OUTCOME(6):
//   legacy: 0 bytes (21 B total)
//   v1 (BUG-2049): u32 fail_reason (+4 B)
//   v2 (P1-45): u32 fail_reason + i32 goal_slot + i32 goal_type (+12 B when reason is 2 or 3)
inline void write_outcome_fail_tail(net::Writer& w, uint8_t state, const OutcomeFailDetail& d)
{
    if (state != 6u || !d.has_reason)
        return;
    w.u32((uint32_t)d.fail_reason);
    if (d.has_goal && outcome_uses_set_fail_mode(d.fail_reason)) {
        w.u32((uint32_t)d.goal_slot);
        w.u32((uint32_t)d.goal_type);
    }
}

inline void read_outcome_fail_tail(net::Reader& r, uint8_t state, OutcomeFailDetail& out)
{
    out = OutcomeFailDetail{};
    if (state != 6u || r.left() < 4)
        return;
    out.fail_reason = (int32_t)r.u32();
    out.has_reason = r.ok();
    if (!out.has_reason) {
        out = OutcomeFailDetail{};
        return;
    }
    if (r.left() >= 8) {
        int32_t slot = (int32_t)r.u32();
        int32_t gtype = (int32_t)r.u32();
        if (r.ok()) {
            if (slot >= 0 && slot <= (int32_t)wire::adventure::kMaxGoalSlot) {
                out.goal_slot = slot;
                out.has_goal = true;
            }
            out.goal_type = gtype;
        }
    }
}

// P1-46: Unregistered SpawnMissingActor creatures are not tracked in cScenarioData::mTabB (+0xB0)
// and would leak across act transitions; prune them whenever the active act changes.
inline bool should_prune_spawned_missing_for_act(int32_t spawn_act, int32_t target_act, bool registered_in_tab)
{
    if (registered_in_tab)
        return false;
    return spawn_act != target_act;
}

// P1-47: Talk-To speech bubbles work on any listed cGameData* scenario object (creatures, buildings,
// vehicles, gates, props). Only creatures carry the cCreatureBase::mbDead byte at +0xB5E.
inline bool talk_bubble_target_allowed(bool is_listed_any, bool is_creature, bool creature_dead, bool obj_destroyed,
                                       bool has_scenario_identity)
{
    if (!is_listed_any || !has_scenario_identity || obj_destroyed)
        return false;
    if (is_creature && creature_dead)
        return false;
    return true;
}

// ---------------------------------------------------------------- Deterministic Leader Election (BUG-1653, BUG-1671)
// Elects one authoritative leader per mission / draft among participating peers.
// Drafts always prefer the lowest ID. Missions keep their incumbent until departure,
// so a new captain starting at Act 0 cannot replace the journal of a running adventure.
constexpr uint8_t kNoLeader = 0xFF;

struct Key3Less {
    bool operator()(const wire::Key3& a, const wire::Key3& b) const
    {
        for (int i = 0; i < 3; i++)
            if (a.v[i] != b.v[i])
                return a.v[i] < b.v[i];
        return false;
    }
};

struct PeerElection {
    std::map<wire::Key3, std::set<uint8_t>, Key3Less> groups;
    std::unordered_map<uint8_t, wire::Key3> peer_group;
    std::map<wire::Key3, uint8_t, Key3Less> incumbents;

    void reset()
    {
        groups.clear();
        peer_group.clear();
        incumbents.clear();
    }

    static bool is_empty_key(const wire::Key3& k) { return k.v[0] == 0 && k.v[1] == 0 && k.v[2] == 0; }

    // Registers or moves `peer_id` into `key`. Returns the newly elected leader for `key` (or kNoLeader).
    uint8_t join(uint8_t peer_id, const wire::Key3& key)
    {
        if (peer_id == kNoLeader || is_empty_key(key))
            return kNoLeader;
        auto pit = peer_group.find(peer_id);
        if (pit != peer_group.end()) {
            if (pit->second == key)
                return leader_of(key);
            leave(peer_id);
        }
        peer_group[peer_id] = key;
        groups[key].insert(peer_id);
        return leader_of(key);
    }

    void join_mission(uint8_t peer_id, const wire::Key3& key)
    {
        const auto leader = join(peer_id, key);
        if (leader != kNoLeader)
            incumbents[key] = leader;
    }

    // Removes `peer_id` from whichever group it belonged to. Writes the affected key to `out_old_key` if non-null.
    bool leave(uint8_t peer_id, wire::Key3* out_old_key = nullptr)
    {
        auto pit = peer_group.find(peer_id);
        if (pit == peer_group.end())
            return false;
        wire::Key3 old = pit->second;
        if (out_old_key)
            *out_old_key = old;
        peer_group.erase(pit);
        auto git = groups.find(old);
        if (git != groups.end()) {
            git->second.erase(peer_id);
            if (git->second.empty()) {
                groups.erase(git);
                incumbents.erase(old);
            } else if (auto it = incumbents.find(old); it != incumbents.end() && it->second == peer_id) {
                it->second = *git->second.begin();
            }
        }
        return true;
    }

    uint8_t leader_of(const wire::Key3& key) const
    {
        auto git = groups.find(key);
        if (git == groups.end() || git->second.empty())
            return kNoLeader;
        auto it = incumbents.find(key);
        return it != incumbents.end() ? it->second : *git->second.begin();
    }

    std::vector<uint8_t> members_of(const wire::Key3& key) const
    {
        std::vector<uint8_t> out;
        auto git = groups.find(key);
        if (git != groups.end())
            out.assign(git->second.begin(), git->second.end());
        return out;
    }

    bool group_of(uint8_t peer_id, wire::Key3& out_key) const
    {
        auto pit = peer_group.find(peer_id);
        if (pit == peer_group.end())
            return false;
        out_key = pit->second;
        return true;
    }

    bool has_member(const wire::Key3& key, uint8_t peer_id) const
    {
        auto git = groups.find(key);
        return git != groups.end() && git->second.count(peer_id) != 0;
    }

    // Moves all members of `from_key` into `to_key` (used on Host Save / Save-As draft-key change, BUG-1739).
    bool migrate_group(const wire::Key3& from_key, const wire::Key3& to_key)
    {
        if (is_empty_key(from_key) || is_empty_key(to_key) || from_key == to_key)
            return false;
        auto git = groups.find(from_key);
        if (git == groups.end() || git->second.empty())
            return false;
        std::set<uint8_t> moved = std::move(git->second);
        groups.erase(git);
        auto& dst = groups[to_key];
        for (uint8_t pid : moved) {
            dst.insert(pid);
            peer_group[pid] = to_key;
        }
        return true;
    }
};

// Elections cover all missions. Visitor ids belong only to the run we lead.
struct RunVisitors {
    std::unordered_map<uint8_t, uint32_t> welcomed;

    std::unordered_set<uint8_t> departed; // A puppet can outlive a reliable departure notice.

    void reset()
    {
        welcomed.clear();
        departed.clear();
    }
    bool welcome(uint8_t peer, uint32_t visitor)
    {
        departed.erase(peer);
        bool changed = welcomed[peer] != visitor;
        welcomed[peer] = visitor;
        return changed;
    }

    bool leave(uint8_t peer)
    {
        welcomed.erase(peer);
        return departed.insert(peer).second;
    }

    struct Change {
        wire::Key3 previous{};
        bool left_run = false;
    };

    Change presence(PeerElection& election, uint8_t peer, const wire::Key3& next, const wire::Key3& run)
    {
        wire::Key3 previous{};
        if (PeerElection::is_empty_key(next))
            election.leave(peer, &previous);
        else {
            election.group_of(peer, previous);
            election.join_mission(peer, next);
        }
        bool left = false;
        if (!PeerElection::is_empty_key(run)) {
            if (next == run)
                departed.erase(peer);
            else if (previous == run || welcomed.count(peer)) {
                left = leave(peer);
            }
        }
        return {previous != next ? previous : wire::Key3{}, left};
    }
};

// Filters standing rescue/respawn candidates to active, non-departed party members (BUG-2154).
inline bool is_rescue_candidate(const PartyLivesState& party, const RunVisitors& visitors, uint8_t self_pid,
                                uint8_t candidate_pid)
{
    return candidate_pid != self_pid && party.is_active(candidate_pid) && !party.is_downed(candidate_pid) &&
           visitors.departed.count(candidate_pid) == 0;
}

// Guest must invoke native RestartPlayMode to align with a new host run when it is on the win/loss screen (5/6),
// its avatar is dead (e.g. SetState(6) was held), its act is ahead of the host's act, or the host started a fresh
// act-0 run while the guest still has completed goals/acts (> 0) from a previous run (BUG-1738).
inline bool should_guest_restart_for_new_run(int32_t local_state, bool avatar_dead, int32_t local_act,
                                             int32_t local_completed, uint32_t host_act)
{
    if (local_state == 5 || local_state == 6)
        return true;
    if (avatar_dead)
        return true;
    if (local_act >= 0 && (uint32_t)local_act > host_act)
        return true;
    if (host_act == 0 && local_completed > 0)
        return true;
    return false;
}

// Detects whether a decrease in cScenarioPlayMode::mCompleted (+0x28) indicates an actual adventure replay rather
// than a mid-act UncreditGoal (0x00F199A0, called when a player drops a bring-goal item).
inline bool is_completed_drop_replay(int32_t act, int32_t completed, int32_t last_completed, uint32_t journal_act,
                                     bool from_end)
{
    bool dropped = (last_completed >= 0 && completed >= 0 && completed < last_completed);
    return dropped && act == 0 && completed == 0 && (journal_act > 0 || from_end);
}

// ---------------------------------------------------------------- E-A: Shared Run Journal

enum class EntryKind : uint8_t {
    Goal = 1,
    Act = 2,
    Outcome = 3,
    Death = 4,
    GoalUncredit = 5,
};

struct JournalEntry {
    uint32_t seq = 0;
    EntryKind kind = EntryKind::Goal;
    wire::adventure::GoalData goal;
    uint32_t act = 0;
    uint8_t outcome_state = 0; // 5 success, 6 failure
    uint32_t object_id = 0;
    uint8_t deaths = 0;
};

// The original K_DEATH prefix has no act. Legacy entries use the act reached
// by replaying ordered transitions, never the final act advertised by WELCOME.
struct DeathWithAct {
    static constexpr uint32_t kLegacyAct = UINT32_MAX;
    wire::adventure::Death base;
    uint32_t act = kLegacyAct;

    void write(net::Writer& w) const
    {
        base.write(w);
        w.u8((uint8_t)act);
    }

    bool read(net::Reader& r)
    {
        if (!base.read(r))
            return false;
        act = r.left() ? r.u8() : kLegacyAct;
        return r.ok() && (act == kLegacyAct || act <= wire::adventure::kMaxAct);
    }
};

struct ConfirmedGoal {
    uint32_t seq = 0;
    wire::adventure::GoalData goal;
};

// Reconciles queued Collect native goal jobs from an interrupted guest run when no newer
// journal-confirmed entry for that (act, slot) is already present (BUG-2158).
inline void merge_queued_collect_jobs(std::map<uint64_t, ConfirmedGoal>& out, const auto& queue, uint32_t run_id)
{
    if (run_id == 0)
        return;
    for (const auto& job : queue) {
        using Kind = decltype(job.kind);
        if (job.run_id != run_id || job.goal.kind != kGoalKindCollect)
            continue;
        if (job.kind != Kind::CreditGoal && job.kind != Kind::UncreditGoal && job.kind != Kind::RestoreGoal)
            continue;
        if (job.goal.act > wire::adventure::kMaxAct || job.goal.slot > wire::adventure::kMaxGoalSlot)
            continue;
        const uint64_t key = ((uint64_t)job.goal.act << 32) | job.goal.slot;
        auto it = out.find(key);
        if (it == out.end() || it->second.seq == 0)
            out[key] = {0u, job.goal};
    }
}

// Merges a live native Collect goal row into the handoff map only when no confirmed journal entry
// already covers that (act, slot) and the native counter is nonzero (BUG-2159).
inline void merge_native_collect_goal(std::map<uint64_t, ConfirmedGoal>& out, const wire::adventure::GoalData& gd)
{
    if (gd.kind != kGoalKindCollect || gd.count == 0 || gd.act > wire::adventure::kMaxAct ||
        gd.slot > wire::adventure::kMaxGoalSlot)
        return;
    const uint64_t key = ((uint64_t)gd.act << 32) | gd.slot;
    if (!out.count(key))
        out[key] = {0u, gd};
}

struct HostJournal {
    static constexpr size_t kMaxEntries = 4096;

    wire::Key3 mission;
    uint32_t run_id = 0;
    uint32_t next_seq = 0;
    uint32_t current_act = 0;
    uint8_t outcome = 0; // 0 playing, 5 success, 6 failure
    std::vector<JournalEntry> entries;
    // One absolute value per act and object/goal plus each transition and outcome. Keep original sequence
    // numbers so a follower can resume in the middle of this sparse prefix after a bounded queue fills.
    std::map<std::pair<EntryKind, uint64_t>, JournalEntry> baseline;
    // Per (act, slot) highest credited count recorded in this run (prevents duplicate commits)
    std::map<uint64_t, uint32_t> goal_counts;
    // Per (act, slot) credited MoveTo/Give object IDs preserved across compaction and handoffs (BUG-2162)
    GoalVisitedTracker visited;
    // Per non-creature object_id highest death count recorded
    std::unordered_map<uint32_t, uint8_t> object_deaths;

    static uint64_t goal_key(uint32_t act, uint32_t slot) { return ((uint64_t)act << 32) | slot; }

    const JournalEntry* append_entry(const JournalEntry& e)
    {
        if (entries.size() >= kMaxEntries) {
            JournalEntry old = entries.front();
            uint64_t key = 0;
            auto kind = old.kind;
            if (kind == EntryKind::Act)
                key = old.act;
            else if (kind == EntryKind::Death)
                key = ((uint64_t)old.act << 32) | old.object_id;
            else if (kind == EntryKind::Goal || kind == EntryKind::GoalUncredit) {
                key = goal_key(old.goal.act, old.goal.slot);
                kind = EntryKind::Goal;
                // A late joiner can start at zero even when the most recent change was a decrement.
                old.kind = old.goal.count ? EntryKind::Goal : EntryKind::GoalUncredit;
            }
            baseline[{kind, key}] = old;
            entries.erase(entries.begin());
        }
        entries.push_back(e);
        return &entries.back();
    }

    void reset()
    {
        mission = {};
        run_id = 0;
        next_seq = 0;
        current_act = 0;
        outcome = 0;
        entries.clear();
        baseline.clear();
        goal_counts.clear();
        visited.reset();
        object_deaths.clear();
    }

    void start_run(const wire::Key3& m, uint32_t new_run_id, uint32_t initial_act = 0)
    {
        reset();
        mission = m;
        run_id = new_run_id ? new_run_id : 1u;
        current_act = initial_act;
    }

    // Seeds an existing native goal counter after a mid-act leader handoff so subsequent
    // delta credits continue from current progress instead of restarting from 0 (BUG-1789).
    void seed_goal_count(uint32_t act, uint32_t slot, uint32_t count)
    {
        if (!active() || count == 0 || act > wire::adventure::kMaxAct || slot > wire::adventure::kMaxGoalSlot)
            return;
        uint32_t clamped = std::min(count, wire::adventure::kMaxGoalCount);
        uint32_t& cur = goal_counts[goal_key(act, slot)];
        if (clamped > cur)
            cur = clamped;
    }

    // Rebase the confirmed values onto the new run. Ordinary journal entries
    // also carry them through late joins and subsequent leader changes.
    void adopt_bring(Kind6HoldTracker& holds, uint8_t departed, auto welcome, auto publish)
    {
        // Fold the effective drop into the absolute target before either WELCOME or a native restore.
        // Slots with only a WELCOME snapshot still need the normal departure against the native seed.
        for (const auto& drop : holds.clear_peer(departed, true)) {
            auto& count = holds.confirmed.at(goal_key(drop.act, drop.slot)).goal.count;
            count -= std::min(count, drop.drop_count);
        }
        welcome();
        for (const auto& [key, value] : holds.confirmed) {
            const auto& g = value.goal;
            if (g.act != current_act)
                continue;
            goal_counts[key] = g.count;
            const auto kind = g.count ? EntryKind::Goal : EntryKind::GoalUncredit;
            publish(*append_entry({++next_seq, kind, g}));
        }
        holds.confirmed.clear();
    }

    // Reconciles confirmed and native-seeded Collect goal counts across a mid-run leader handoff:
    // publishes replayable absolute journal entries for late joins and surviving followers, and
    // queues a single native restore when local native progress differs (BUG-2158, BUG-2159).
    void adopt_collect(const std::map<uint64_t, ConfirmedGoal>& confirmed, auto native_count_of, auto publish,
                       auto restore)
    {
        if (!active())
            return;
        for (const auto& [key, value] : confirmed) {
            const auto& g = value.goal;
            if (g.kind != kGoalKindCollect || g.act != current_act || g.slot > wire::adventure::kMaxGoalSlot)
                continue;
            wire::adventure::GoalData clamped = g;
            clamped.required = std::min(clamped.required, wire::adventure::kMaxGoalCount);
            clamped.count = std::min(clamped.count, wire::adventure::kMaxGoalCount);
            goal_counts[key] = clamped.count;
            const auto kind = clamped.count ? EntryKind::Goal : EntryKind::GoalUncredit;
            publish(*append_entry({++next_seq, kind, clamped}));
            if (native_count_of(clamped.act, clamped.slot) != clamped.count)
                restore(clamped);
        }
    }

    // Adopts credited MoveTo/Give object IDs scoped to the current act across a same-mission handoff (BUG-2162).
    void adopt_visited(const GoalVisitedTracker& inherited)
    {
        if (!active())
            return;
        for (const auto& [k, objs] : inherited.visited) {
            const uint32_t act = (uint32_t)(k >> 32);
            const uint32_t slot = (uint32_t)(k & 0xFFFFFFFFu);
            if (act != current_act || slot > wire::adventure::kMaxGoalSlot)
                continue;
            for (uint32_t obj : objs)
                visited.mark_visited(act, slot, obj);
        }
    }

    bool active() const { return run_id != 0; }

    void broadcast_welcome(Kind6HoldTracker& holds, int32_t state, bool force, auto send) const
    {
        if (!active() || (!force && (!holds.changed || outcome)))
            return;
        wire::adventure::Welcome w{{mission, run_id}, 0, current_act, (uint32_t)std::max(0, state), next_seq};
        send(WithBringHolds{w, holds, current_act, &visited});
        holds.changed = false;
    }

    bool needs_restart(int32_t act, int32_t state, bool outcome_queued = false) const
    {
        // A party failure can seal the journal one frame before native SetState runs.
        return active() && state >= 0 && state <= 3 &&
               ((outcome != 0 && !outcome_queued) || (act >= 0 && (uint32_t)act < current_act));
    }

    // Records a goal credit; returns pointer to new entry or nullptr if duplicate/already satisfied/sealed.
    const JournalEntry* commit_goal(wire::adventure::GoalData g)
    {
        if (!active() || outcome != 0)
            return nullptr;
        if (g.act > wire::adventure::kMaxAct || g.slot > wire::adventure::kMaxGoalSlot)
            return nullptr;
        if (goal_tracks_visited_objects(g.kind) && g.object_id != 0 &&
            visited.is_visited(g.act, g.slot, g.object_id))
            return nullptr;
        if (g.required > wire::adventure::kMaxGoalCount)
            g.required = wire::adventure::kMaxGoalCount;
        if (g.count > wire::adventure::kMaxGoalCount)
            g.count = wire::adventure::kMaxGoalCount;
        uint64_t k = goal_key(g.act, g.slot);
        uint32_t& prev = goal_counts[k];
        if (g.count == 0)
            g.count = std::min(prev + 1, wire::adventure::kMaxGoalCount);
        if (g.count <= prev)
            return nullptr;
        prev = g.count;
        if (goal_tracks_visited_objects(g.kind) && g.object_id != 0)
            visited.mark_visited(g.act, g.slot, g.object_id);
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::Goal;
        e.goal = g;
        return append_entry(e);
    }

    enum class ActResult { Ignored, Committed, ResetNeeded };

    // Records an act transition. Backwards act means the adventure was replayed (ResetNeeded).
    ActResult commit_act(uint32_t act, const JournalEntry** out_entry = nullptr)
    {
        if (out_entry)
            *out_entry = nullptr;
        if (!active() || act > wire::adventure::kMaxAct)
            return ActResult::Ignored;
        if (act < current_act)
            return ActResult::ResetNeeded;
        if (act == current_act)
            return ActResult::Ignored;
        current_act = act;
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::Act;
        e.act = act;
        const JournalEntry* added = append_entry(e);
        if (out_entry)
            *out_entry = added;
        return ActResult::Committed;
    }

    // Seals the run with host outcome 5 (win) or 6 (loss). Returns new entry or nullptr if already sealed.
    const JournalEntry* commit_outcome(uint8_t state)
    {
        if (!active() || (state != 5 && state != 6) || outcome != 0)
            return nullptr;
        outcome = state;
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::Outcome;
        e.outcome_state = state;
        return append_entry(e);
    }

    // Records a delta-based goal credit (+delta) or uncredit (-delta, BUG-1653, BUG-1670).
    // Concurrent credits from multiple players add cleanly instead of dropping when both start from the same count.
    // Negative deltas support UncreditGoal (0x00F199A0) for dropped Pick-Up items, left Move-To zones, or lost Allies.
    const JournalEntry* commit_goal_delta(wire::adventure::GoalData g, int32_t delta)
    {
        if (!active() || outcome != 0 || delta == 0)
            return nullptr;
        if (g.act > wire::adventure::kMaxAct || g.slot > wire::adventure::kMaxGoalSlot)
            return nullptr;
        if (g.required > wire::adventure::kMaxGoalCount)
            g.required = wire::adventure::kMaxGoalCount;
        uint64_t k = goal_key(g.act, g.slot);
        uint32_t& prev = goal_counts[k];
        if (delta > 0) {
            if (goal_tracks_visited_objects(g.kind) && g.object_id != 0 &&
                visited.is_visited(g.act, g.slot, g.object_id))
                return nullptr;
            uint32_t cap = wire::adventure::kMaxGoalCount;
            if (g.required > 0 && g.required < cap)
                cap = g.required;
            uint32_t add = (uint32_t)std::min<int32_t>(delta, (int32_t)cap);
            uint32_t next = (prev >= cap - add) ? cap : prev + add;
            if (next <= prev)
                return nullptr;
            prev = next;
            if (goal_tracks_visited_objects(g.kind) && g.object_id != 0)
                visited.mark_visited(g.act, g.slot, g.object_id);
            g.count = prev;
            JournalEntry e;
            e.seq = ++next_seq;
            e.kind = EntryKind::Goal;
            e.goal = g;
            return append_entry(e);
        }
        uint32_t sub = (uint32_t)std::min<int64_t>(-(int64_t)delta, (int64_t)prev);
        if (sub == 0)
            return nullptr;
        prev -= sub;
        g.count = prev;
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::GoalUncredit;
        e.goal = g;
        return append_entry(e);
    }

    const JournalEntry* commit_departure(const Kind6HoldTracker::DroppedHold& drop,
                                         const wire::adventure::GoalData& goal, int32_t state, bool no_mp_pause)
    {
        // Record the drop before a possible party wipe seals the journal. Native application waits for resume.
        if (state != 3 && !should_hold_adv_jobs_queue(state, no_mp_pause))
            return nullptr;
        if (goal.act != drop.act || goal.slot != drop.slot || goal.kind != kGoalKindBring || !drop.drop_count)
            return nullptr;
        return commit_goal_delta(goal, -(int32_t)drop.drop_count);
    }

    // Records a monotonic death count for a non-creature scenario object (e.g. building).
    const JournalEntry* commit_death(uint32_t object_id, uint8_t deaths)
    {
        if (!active() || outcome != 0 || object_id == 0 || deaths < 1 || deaths > wire::adventure::kMaxDeaths)
            return nullptr;
        uint8_t& prev = object_deaths[object_id];
        if (deaths <= prev)
            return nullptr;
        prev = deaths;
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::Death;
        e.act = current_act;
        e.object_id = object_id;
        e.deaths = deaths;
        return append_entry(e);
    }

    // Records a delta-based death increment for a non-creature scenario object (BUG-1653, BUG-1670).
    // Two players simultaneously destroying two instances of the same obj_id increment 0 -> 1 -> 2 without dropping.
    const JournalEntry* commit_death_delta(uint32_t object_id, uint8_t delta)
    {
        if (!active() || outcome != 0 || object_id == 0 || delta == 0)
            return nullptr;
        uint8_t& prev = object_deaths[object_id];
        if (prev >= wire::adventure::kMaxDeaths)
            return nullptr;
        uint8_t next = (uint8_t)std::min<uint32_t>((uint32_t)prev + (uint32_t)delta, wire::adventure::kMaxDeaths);
        prev = next;
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::Death;
        e.act = current_act;
        e.object_id = object_id;
        e.deaths = prev;
        return append_entry(e);
    }

    std::vector<JournalEntry> entries_after(uint32_t seq, size_t limit = SIZE_MAX) const
    {
        std::vector<JournalEntry> out;
        if (!entries.empty() && seq < entries.front().seq - 1) {
            for (const auto& [key, e] : baseline)
                if (e.seq > seq)
                    out.push_back(e);
            std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.seq < b.seq; });
            if (out.size() > limit)
                out.resize(limit);
        }
        for (const auto& e : entries) {
            if (out.size() >= limit)
                break;
            if (e.seq > seq)
                out.push_back(e);
        }
        return out;
    }
};

struct GuestJournal {
    static constexpr size_t kMaxPending = 512;
    static constexpr unsigned kMaxDeathAttempts = 150; // about 2.5 s at 60 active drains per second

    wire::Key3 mission;
    uint32_t run_id = 0;
    uint32_t applied_seq = 0;
    uint32_t evicted_through = 0;
    uint32_t replay_floor = 0;
    uint32_t host_seq = 0;
    uint32_t host_act = 0;
    uint32_t host_state = 0;
    uint8_t outcome_applied = 0;
    std::map<uint32_t, JournalEntry> pending;
    Kind6HoldTracker shared_holds;
    std::map<uint64_t, ConfirmedGoal> confirmed_collect;
    GoalVisitedTracker visited_objects;
    std::unordered_map<uint32_t, uint8_t> skipped_deaths; // cumulative counts from obsolete or missing objects
    unsigned death_attempts = 0; // only the ordered head can be retried

    void reset()
    {
        mission = {};
        run_id = 0;
        applied_seq = evicted_through = replay_floor = host_seq = 0;
        host_act = 0;
        host_state = 0;
        outcome_applied = 0;
        pending.clear();
        shared_holds.reset();
        confirmed_collect.clear();
        visited_objects.reset();
        skipped_deaths.clear();
        death_attempts = 0;
    }

    void reset_local_holds(Kind6HoldTracker& local, uint8_t peer, bool continuing) const
    {
        local.reset();
        if (!continuing || peer >= Kind6HoldTracker::kMaxPeers)
            return;
        // Follower drops must propose -1 independently of other peers' holds.
        for (const auto& [key, counts] : shared_holds.slots) {
            if (!counts.by_peer[peer])
                continue;
            auto& own = local.slots[key];
            own.required = counts.required;
            own.by_peer[peer] = counts.by_peer[peer];
        }
    }

    Kind6HoldTracker take_handoff_holds(const wire::Key3& m, bool continuing)
    {
        if (!continuing || mission != m)
            return {};
        return std::move(shared_holds);
    }

    std::map<uint64_t, ConfirmedGoal> take_handoff_collect(const wire::Key3& m, bool continuing)
    {
        if (!continuing || mission != m)
            return {};
        return std::move(confirmed_collect);
    }

    GoalVisitedTracker take_handoff_visited(const wire::Key3& m, bool continuing)
    {
        if (!continuing || mission != m)
            return {};
        return std::move(visited_objects);
    }

    bool on_welcome(const wire::Key3& m, uint32_t new_run_id, uint32_t h_act, uint32_t h_state, uint32_t h_seq,
                    bool replay_follows = true)
    {
        if (new_run_id == 0)
            return false;
        bool new_run = (run_id != new_run_id || mission != m);
        if (new_run) {
            reset();
            mission = m;
            run_id = new_run_id;
        }
        host_seq = h_seq;
        replay_floor = replay_follows && h_seq > HostJournal::kMaxEntries
                           ? h_seq - (uint32_t)HostJournal::kMaxEntries : 0;
        host_act = h_act;
        host_state = h_state;
        return new_run;
    }

    bool enqueue(const JournalEntry& e)
    {
        if (run_id == 0 || e.seq == 0 || e.seq <= applied_seq)
            return false;
        if ((e.kind == EntryKind::Goal || e.kind == EntryKind::GoalUncredit) && e.goal.kind == kGoalKindBring) {
            auto& value = shared_holds.confirmed[Kind6HoldTracker::key(e.goal.act, e.goal.slot)];
            if (e.seq > value.seq)
                value = {e.seq, e.goal};
        } else if ((e.kind == EntryKind::Goal || e.kind == EntryKind::GoalUncredit) && e.goal.kind == kGoalKindCollect) {
            auto& value = confirmed_collect[HostJournal::goal_key(e.goal.act, e.goal.slot)];
            if (e.seq > value.seq)
                value = {e.seq, e.goal};
        }
        if (e.kind == EntryKind::Goal && goal_tracks_visited_objects(e.goal.kind) && e.goal.object_id != 0)
            visited_objects.mark_visited(e.goal.act, e.goal.slot, e.goal.object_id);
        if (!pending.count(e.seq) && pending.size() >= kMaxPending) {
            // A dropped baseline record must be requested again before skipping any further gaps.
            replay_floor = 0;
            if (e.seq >= pending.rbegin()->first)
                return false;
            evicted_through = std::min(evicted_through, pending.rbegin()->first - 1);
            pending.erase(std::prev(pending.end()));
        }
        // Only a targeted WELCOME is followed by a reliable ordered replay. Confirm sparse gaps
        // as each record arrives, never on WELCOME alone or a newer live broadcast.
        if (replay_floor && e.seq <= host_seq)
            evicted_through = std::max(evicted_through, std::min(replay_floor, e.seq));
        return pending.emplace(e.seq, e).second;
    }

    enum class ActionKind : uint8_t {
        None,
        JumpToAct,
        ApplyGoal,
        ApplyDeath,
        ApplyOutcome,
        ApplyGoalUncredit,
    };

    struct Action {
        ActionKind kind = ActionKind::None;
        uint32_t seq = 0;
        uint32_t target_act = 0;
        JournalEntry entry;
    };

    static bool host_state_allows_act_jump(uint32_t hs) { return hs == 3 || hs == 4 || hs == 5 || hs == 6; }

    bool find_contiguous_outcome(uint32_t& out_seq, JournalEntry& out_entry) const
    {
        for (uint32_t s = applied_seq + 1;; ++s) {
            auto it = pending.find(s);
            if (it == pending.end())
                return false;
            if (it->second.kind == EntryKind::Outcome) {
                out_seq = s;
                out_entry = it->second;
                return true;
            }
            if (it->second.kind != EntryKind::Act && it->second.kind != EntryKind::Death)
                return false;
        }
    }

    Action try_fast_forward_outcome_or_jump(uint32_t seq, uint32_t target_act)
    {
        uint32_t out_seq = 0;
        JournalEntry out_e;
        if ((host_state == 5 || host_state == 6) && find_contiguous_outcome(out_seq, out_e)) {
            pending.erase(pending.begin(), pending.upper_bound(out_seq));
            applied_seq = out_seq;
            if (outcome_applied != 0)
                return {};
            outcome_applied = out_e.outcome_state;
            Action a;
            a.kind = ActionKind::ApplyOutcome;
            a.seq = out_seq;
            a.entry = out_e;
            return a;
        }
        if (!host_state_allows_act_jump(host_state))
            return {};
        Action a;
        a.kind = ActionKind::JumpToAct;
        a.seq = seq;
        a.target_act = target_act;
        return a;
    }

    uint8_t death_floor(uint32_t id, uint8_t local) const
    {
        auto it = skipped_deaths.find(id);
        return it == skipped_deaths.end() ? local : std::max(local, it->second);
    }

    // Allow delayed spawns after a jump, but concurrent kills of one unique building
    // can produce an unreachable count. Never wait for spawns after the host finishes.
    bool apply_death(uint32_t seq, uint32_t local_act, auto kill, JournalEntry* skipped = nullptr)
    {
        auto it = pending.find(seq);
        if (it == pending.end() || seq != applied_seq + 1 || it->second.kind != EntryKind::Death ||
            it->second.act != local_act)
            return false;
        const auto run = run_id;
        const auto e = it->second;
        const bool satisfied = kill(e.object_id, e.deaths);
        if (run_id != run || !pending.count(seq))
            return false;
        if (!satisfied) {
            if (host_state != 5 && host_state != 6 && ++death_attempts < kMaxDeathAttempts)
                return false;
            skipped_deaths[e.object_id] = death_floor(e.object_id, e.deaths);
            if (skipped)
                *skipped = e;
        }
        death_attempts = 0;
        pending.erase(seq);
        applied_seq = seq;
        return true;
    }

    // Inspects and pops (or requests JumpToAct for) the next ordered entry when the guest is playing (state == 3).
    // Never skip a recoverable gap. Apply Outcome only after
    // all earlier entries have been applied (or fast-forwards contiguous entries to Outcome when host finished, BUG-1738).
    Action next_action(uint32_t local_act, uint32_t local_state)
    {
        if (run_id == 0 || local_state != 3)
            return {};
        // Skip only gaps already covered by the ordered baseline, preserving locally buffered entries.
        if (applied_seq < evicted_through)
            applied_seq = pending.empty() ? evicted_through : std::min(evicted_through, pending.begin()->first - 1);
        auto it = pending.find(applied_seq + 1);
        if (it == pending.end()) {
            // If no pending entries, check if late-join welcome act is ahead of local_act (e.g., host jumped with no
            // journal entries yet, or initial act > 0). Only jump while host is actively playing or paused (3 or 4).
            if (pending.empty() && applied_seq >= host_seq && (host_state == 3 || host_state == 4) && host_act > local_act) {
                Action a;
                a.kind = ActionKind::JumpToAct;
                a.target_act = host_act;
                return a;
            }
            return {};
        }

        const JournalEntry e = it->second;
        switch (e.kind) {
        case EntryKind::Act:
            if (e.act > local_act)
                return try_fast_forward_outcome_or_jump(e.seq, e.act);
            // Already at or past e.act: consume it and continue on next call
            applied_seq = e.seq;
            pending.erase(it);
            return next_action(local_act, local_state);

        case EntryKind::Goal:
            if (e.goal.act > local_act)
                return try_fast_forward_outcome_or_jump(e.seq, e.goal.act);
            applied_seq = e.seq;
            pending.erase(it);
            if (e.goal.act < local_act)
                return next_action(local_act, local_state); // past act: already completed
            {
                Action a;
                a.kind = ActionKind::ApplyGoal;
                a.seq = e.seq;
                a.entry = e;
                return a;
            }

        case EntryKind::GoalUncredit:
            if (e.goal.act > local_act)
                return try_fast_forward_outcome_or_jump(e.seq, e.goal.act);
            applied_seq = e.seq;
            pending.erase(it);
            if (e.goal.act < local_act)
                return next_action(local_act, local_state);
            {
                Action a;
                a.kind = ActionKind::ApplyGoalUncredit;
                a.seq = e.seq;
                a.entry = e;
                return a;
            }

        case EntryKind::Death:
            if (e.act == DeathWithAct::kLegacyAct)
                it->second.act = local_act;
            else if (e.act > local_act)
                return try_fast_forward_outcome_or_jump(e.seq, e.act);
            else if (e.act < local_act) {
                // A guest may already have passed the act on join. Never kill its
                // replacement in the new act. Wire death counts span the whole run.
                skipped_deaths[e.object_id] = death_floor(e.object_id, e.deaths);
                death_attempts = 0;
                applied_seq = e.seq;
                pending.erase(it);
                return next_action(local_act, local_state);
            }
            {
                Action a;
                a.kind = ActionKind::ApplyDeath;
                a.seq = e.seq;
                a.entry = it->second;
                return a;
            }

        case EntryKind::Outcome:
            applied_seq = e.seq;
            pending.erase(it);
            if (outcome_applied != 0)
                return {};
            outcome_applied = e.outcome_state;
            {
                Action a;
                a.kind = ActionKind::ApplyOutcome;
                a.seq = e.seq;
                a.entry = e;
                return a;
            }
        }
        return {};
    }
};

// ---------------------------------------------------------------- E-B: Host-Authoritative Actor Pairing

struct LocalCandidate {
    uint32_t local_id = 0; // local object serial (+0x24)
    uint32_t marker_hash = 0;
    int32_t class_id = -1;
    float pos[3] = {};
    bool dead = false;
};

struct HostCandidate {
    uint32_t host_key = 0;
    uint32_t marker_hash = 0;
    int32_t class_id = -1;
    float pos[3] = {};
};

struct ActorPairing {
    std::unordered_map<uint32_t, uint32_t> host_to_local; // host_key -> local_id
    std::unordered_map<uint32_t, uint32_t> local_to_host; // local_id -> host_key
    std::unordered_map<uint32_t, double> unpaired_since;  // local_id -> first time seen unpaired
    double stream_first_rx = -1.0;
    double stream_last_rx = -1.0;

    void reset()
    {
        host_to_local.clear();
        local_to_host.clear();
        unpaired_since.clear();
        stream_first_rx = -1.0;
        stream_last_rx = -1.0;
    }

    void note_stream_rx(double now)
    {
        if (stream_first_rx < 0.0 || (stream_last_rx >= 0.0 && now - stream_last_rx > kStreamTimeoutSec)) {
            reset_unpaired_timers();
            stream_first_rx = now;
        }
        stream_last_rx = now;
    }

    bool stream_active(double now) const
    {
        return stream_last_rx >= 0.0 && (now - stream_last_rx) <= kStreamTimeoutSec;
    }

    bool stream_warmed(double now) const
    {
        return stream_active(now) && stream_first_rx >= 0.0 && (now - stream_first_rx) >= kStreamWarmupSec;
    }

    void unpair_host(uint32_t host_key)
    {
        auto it = host_to_local.find(host_key);
        if (it == host_to_local.end())
            return;
        local_to_host.erase(it->second);
        host_to_local.erase(it);
    }

    void unpair_local(uint32_t local_id)
    {
        auto it = local_to_host.find(local_id);
        if (it == local_to_host.end())
            return;
        host_to_local.erase(it->second);
        local_to_host.erase(it);
    }

    bool is_local_paired(uint32_t local_id) const { return local_to_host.count(local_id) != 0; }

    uint32_t local_for_host(uint32_t host_key) const
    {
        auto it = host_to_local.find(host_key);
        return it != host_to_local.end() ? it->second : 0;
    }

    uint32_t host_for_local(uint32_t local_id) const
    {
        auto it = local_to_host.find(local_id);
        return it != local_to_host.end() ? it->second : 0;
    }

    // Prunes pairings whose local creature is no longer in live_locals.
    void prune_dead_locals(const std::unordered_set<uint32_t>& live_locals)
    {
        for (auto it = local_to_host.begin(); it != local_to_host.end();) {
            if (!live_locals.count(it->first)) {
                host_to_local.erase(it->second);
                it = local_to_host.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = unpaired_since.begin(); it != unpaired_since.end();) {
            if (!live_locals.count(it->first))
                it = unpaired_since.erase(it);
            else
                ++it;
        }
    }

    void reset_unpaired_timers() { unpaired_since.clear(); }

    void force_pair(uint32_t host_key, uint32_t local_id)
    {
        if (host_key == 0 || local_id == 0)
            return;
        unpair_host(host_key);
        unpair_local(local_id);
        host_to_local[host_key] = local_id;
        local_to_host[local_id] = host_key;
        unpaired_since.erase(local_id);
    }

    // Closest-pair-first matching pass over unpaired hosts and unpaired live locals with exact (marker_hash, class_id)
    // within max_dist.
    void pair_pass(const std::vector<HostCandidate>& hosts, const std::vector<LocalCandidate>& candidates,
                   float max_dist)
    {
        if (max_dist < 0.f || hosts.empty() || candidates.empty())
            return;
        float max_d2 = max_dist * max_dist;
        struct Edge {
            float d2;
            uint32_t host_key;
            uint32_t local_id;
        };
        std::vector<Edge> edges;
        for (const auto& h : hosts) {
            if (h.host_key == 0 || h.class_id < 0 || host_to_local.count(h.host_key))
                continue;
            for (const auto& c : candidates) {
                if (c.local_id == 0 || c.dead || local_to_host.count(c.local_id))
                    continue;
                if (c.marker_hash != h.marker_hash || c.class_id != h.class_id)
                    continue;
                float dx = c.pos[0] - h.pos[0];
                float dy = c.pos[1] - h.pos[1];
                float dz = c.pos[2] - h.pos[2];
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= max_d2)
                    edges.push_back({d2, h.host_key, c.local_id});
            }
        }
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
            if (a.d2 != b.d2)
                return a.d2 < b.d2;
            if (a.host_key != b.host_key)
                return a.host_key < b.host_key;
            return a.local_id < b.local_id;
        });
        for (const auto& e : edges) {
            if (host_to_local.count(e.host_key) || local_to_host.count(e.local_id))
                continue;
            host_to_local[e.host_key] = e.local_id;
            local_to_host[e.local_id] = e.host_key;
            unpaired_since.erase(e.local_id);
        }
    }

    // Two-pass batch pairing:
    //   Pass 1: match close actors within pass1_dist (12 m) first so nearby actors claim their natural partner.
    //   Pass 2: match remaining unpaired actors with exact (marker_hash, class_id) up to pass2_dist (250 m),
    //           picking the closest unique match.
    void pair_batch(const std::vector<HostCandidate>& hosts, const std::vector<LocalCandidate>& candidates,
                    float pass1_dist = kPairMaxDist, float pass2_dist = kPairFallbackDist)
    {
        pair_pass(hosts, candidates, pass1_dist);
        if (pass2_dist > pass1_dist)
            pair_pass(hosts, candidates, pass2_dist);
    }

    // Pairs host_key with the nearest unpaired local candidate matching (marker_hash, class_id) within max_dist.
    // Returns paired local_id, or 0 if no eligible candidate is within range.
    uint32_t pair(uint32_t host_key, uint32_t marker_hash, int32_t class_id, const float host_pos[3],
                  const std::vector<LocalCandidate>& candidates, float max_dist = kPairMaxDist)
    {
        if (host_key == 0 || class_id < 0)
            return 0;
        if (uint32_t existing = local_for_host(host_key))
            return existing;

        float best_d2 = max_dist * max_dist;
        uint32_t best_id = 0;
        for (const auto& c : candidates) {
            if (c.local_id == 0 || c.dead)
                continue;
            if (c.marker_hash != marker_hash || c.class_id != class_id)
                continue;
            if (local_to_host.count(c.local_id))
                continue;
            float dx = c.pos[0] - host_pos[0];
            float dy = c.pos[1] - host_pos[1];
            float dz = c.pos[2] - host_pos[2];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 <= best_d2) {
                best_d2 = d2;
                best_id = c.local_id;
            }
        }
        if (best_id != 0) {
            host_to_local[host_key] = best_id;
            local_to_host[best_id] = host_key;
            unpaired_since.erase(best_id);
        }
        return best_id;
    }

    bool can_destroy_extra(uint32_t local_id, double since, int32_t queued_act, int32_t act, double now) const
    {
        // The timestamp identifies one uninterrupted unpaired interval. Pairing, act changes and
        // stream gaps all remove that interval, even if a replacement expires before the queue drains.
        const auto it = unpaired_since.find(local_id);
        return act >= 0 && act == queued_act && stream_warmed(now) && !is_local_paired(local_id) &&
               it != unpaired_since.end() && it->second == since && now - since >= kUnpairedExpirySec;
    }

    // Updates unpaired timers and returns local_ids that have been unpaired for >= expiry_sec while stream is warmed.
    // When stream stops, clears unpaired timers so nothing is removed after a disconnect/stall.
    std::vector<uint32_t> collect_expired_unpaired(double now, const std::vector<LocalCandidate>& live_candidates,
                                                   double expiry_sec = kUnpairedExpirySec)
    {
        std::vector<uint32_t> expired;
        if (!stream_warmed(now)) {
            if (!stream_active(now))
                unpaired_since.clear();
            return expired;
        }
        std::unordered_set<uint32_t> seen;
        for (const auto& c : live_candidates) {
            if (c.local_id == 0 || c.dead)
                continue;
            seen.insert(c.local_id);
            if (local_to_host.count(c.local_id)) {
                unpaired_since.erase(c.local_id);
                continue;
            }
            auto [it, inserted] = unpaired_since.emplace(c.local_id, now);
            if (!inserted && (now - it->second) >= expiry_sec)
                expired.push_back(c.local_id);
        }
        for (auto it = unpaired_since.begin(); it != unpaired_since.end();) {
            if (!seen.count(it->first))
                it = unpaired_since.erase(it);
            else
                ++it;
        }
        return expired;
    }
};

// Edge-triggered NPC held-item drop gate: only drop a guest NPC's held item after the host has confirmed holding it
// and subsequently released it (prevents premature drops on pairing/spawn/act-start races).
inline bool should_drop_npc_held_item(bool host_ever_held, uint8_t last_flags)
{
    return host_ever_held && (last_flags & wire::adventure::kActorFlagHoldingItem) == 0;
}

// Tracks live host actors that could not be paired on the guest. After remaining alive and unpaired for >= 1.0 s,
// collect_ready() yields up to max_count actors per frame for native spawning, respecting a retry cooldown and
// clearing entries as soon as they are paired, die, or leave the stream.
struct UnpairedHostActor {
    uint32_t host_key = 0;
    uint32_t marker_hash = 0;
    int32_t class_id = -1;
    float pos[3] = {};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float vel[3] = {};
    float hp = 0.f;
    float max_hp = 0.f;
    uint8_t flags = 0;
    uint32_t time_ms = 0;
    double first_seen = -1.0;
    double last_seen = -1.0;
    double last_attempt = -1e9;
    uint32_t attempts = 0;
};

struct UnpairedHostTracker {
    std::unordered_map<uint32_t, UnpairedHostActor> entries;

    void reset() { entries.clear(); }
    size_t size() const { return entries.size(); }
    bool contains(uint32_t host_key) const { return entries.count(host_key) != 0; }

    void mark_paired(uint32_t host_key) { entries.erase(host_key); }
    void mark_dead(uint32_t host_key) { entries.erase(host_key); }

    bool resolve_spawn(const UnpairedHostActor& queued, const ActorPairing& pairing, double now,
                       UnpairedHostActor& out)
    {
        if (pairing.local_for_host(queued.host_key) != 0) {
            mark_paired(queued.host_key);
            return false;
        }
        // A death, new incarnation or timeout while Esc held the job invalidates this spawn.
        auto it = entries.find(queued.host_key);
        if (it == entries.end() || it->second.first_seen != queued.first_seen ||
            now - it->second.last_seen > kUnpairedHostStaleSec)
            return false;
        out = it->second; // copy before calling the engine, which can re-enter the tracker
        return true;
    }

    void note_unpaired(const wire::adventure::ActorSample& s, uint32_t time_ms, double now)
    {
        if (s.host_key == 0 || s.class_id < 0)
            return;
        bool dead = (s.flags & wire::adventure::kActorFlagDead) != 0 || s.hp <= 0.f;
        if (dead) {
            entries.erase(s.host_key);
            return;
        }
        auto [it, inserted] = entries.emplace(s.host_key, UnpairedHostActor{});
        auto& e = it->second;
        if (inserted || e.first_seen < 0.0 || now - e.last_seen > kUnpairedHostStaleSec ||
            e.class_id != s.class_id || e.marker_hash != s.marker_hash) {
            e.first_seen = now;
            e.last_attempt = -1e9;
            e.attempts = 0;
        }
        e.host_key = s.host_key;
        e.marker_hash = s.marker_hash;
        e.class_id = s.class_id;
        for (int i = 0; i < 3; i++) {
            e.pos[i] = s.pos[i];
            e.vel[i] = s.vel[i];
        }
        for (int i = 0; i < 4; i++)
            e.rot[i] = s.rot[i];
        e.hp = s.hp;
        e.max_hp = s.max_hp;
        e.flags = s.flags;
        e.time_ms = time_ms;
        e.last_seen = now;
    }

    std::vector<UnpairedHostActor> collect_ready(double now, size_t max_count,
                                                 double delay_sec = kUnpairedHostSpawnDelaySec,
                                                 double cooldown_sec = kUnpairedHostSpawnCooldownSec,
                                                 double stale_sec = kUnpairedHostStaleSec)
    {
        std::vector<UnpairedHostActor> ready;
        for (auto it = entries.begin(); it != entries.end();) {
            if (now - it->second.last_seen > stale_sec)
                it = entries.erase(it);
            else
                ++it;
        }
        if (max_count == 0 || entries.empty())
            return ready;

        std::vector<UnpairedHostActor*> eligible;
        eligible.reserve(entries.size());
        for (auto& kv : entries) {
            auto& e = kv.second;
            if ((now - e.first_seen) < delay_sec)
                continue;
            if ((now - e.last_attempt) < cooldown_sec)
                continue;
            eligible.push_back(&e);
        }
        std::sort(eligible.begin(), eligible.end(), [](const UnpairedHostActor* a, const UnpairedHostActor* b) {
            if (a->first_seen != b->first_seen)
                return a->first_seen < b->first_seen;
            return a->host_key < b->host_key;
        });
        size_t take = std::min(max_count, eligible.size());
        ready.reserve(take);
        for (size_t i = 0; i < take; i++) {
            eligible[i]->last_attempt = now;
            eligible[i]->attempts++;
            ready.push_back(*eligible[i]);
        }
        return ready;
    }
};

// ---------------------------------------------------------------- Extended MSG_ADVENTURE Protocol (BUG-1653, BUG-1670)
// Sub-kinds >= 11 live here so wire/adventure.h stays frozen for Wave 1 (older peers ignore unknown kinds).
namespace ext {

enum ExtKind : uint8_t {
    K_PRESENCE = 11,      // peer -> host (R): announce Play-mode presence (mission, raw key, active, state, title)
    K_LEADER_INFO = 12,   // host -> peers (R): deterministic leader_id for mission
    K_RELAY = 13,         // peer -> host -> target/mission peers (R/U): guest-to-guest relay when host is outside
    K_PROPOSE_DELTA = 14, // follower -> leader (R): delta-based goal credit (+1) or UncreditGoal (-1)
    K_UNCREDIT = 15,      // leader -> followers (R): authoritative journaled goal uncredit (seq)
    K_DEATH_DELTA = 16,   // follower -> leader (R): delta-based non-creature object death
    K_PROP_EVENT = 17,    // any -> leader / leader -> followers (R): partial damage, explosion, powerup, gate, collect, item, pad FX
    K_ABILITY_FX = 18,    // follower -> leader / leader -> followers (R): stun, knockback, charm, fear, heal, poison DoT, social, posse
    K_TIME_SYNC = 19,     // leader -> followers (R): GA Pause (SetState 4/3) and Speed 1x/2x/3x (SetSpeed)
    K_VEHICLES = 20,      // leader -> followers (U, 10 Hz): GA vehicle (0x018C6DE8) positions, rotations, HP
    K_PARTY_LIVES = 21,   // any -> leader / leader -> followers (R): shared party lives pool & downed bitmask (BUG-1816)
    K_MIRROR_FX = 22,     // leader -> followers (R/U): scenario NPC mirror effect, sneak, or sprint relay (BUG-2178)
};

constexpr uint16_t kMaxRelayPayload = 1080;
constexpr uint8_t kMaxVehiclesPerBatch = 16;

enum PropEventType : uint8_t {
    PROP_DAMAGE = 1,          // partial building/turret/crate/barrel/vehicle HP update
    PROP_EXPLODE = 2,         // destructible crate/barrel/mine/grenade explosion & destruction
    PROP_POWERUP = 3,         // 5 powerups: extra = 1 MedKit, 2 EnergyKit, 3 SpeedBoost, 4 DamageBoost, 5 ArmorBoost
    PROP_GATE_OPEN = 4,       // gate opened (0x00F23AB0/0x00F238C0); extra = key obj_id
    PROP_COLLECT_DESTROY = 5, // Goal Kind 7 Collect item destroyed (0x00F19480)
    PROP_ITEM_PICKUP = 6,     // captain picked up scenario item (OnPickUp 0x00F1AED0)
    PROP_ITEM_DROP = 7,       // captain dropped/delivered scenario item (OnDrop 0x00F1B060)
    PROP_PAD_FX = 8,          // Jump Pad (extra=7) or Teleporter (extra=8) activation FX
};

enum AbilityOp : uint8_t {
    AB_STUN = 1,           // Stun (vt+0x94)
    AB_KNOCKBACK = 2,      // Knockback (ApplyImpulse 0x00C44830)
    AB_CHARM = 3,          // Charm (0x49 -> PosseRecruit + charm flag)
    AB_FEAR = 4,           // Fear / Raging Roar (0x31) stimulus
    AB_ALLY_HEAL = 5,      // Legacy ally heal wire op (0x1D is Scan, NOT heal; BUG-1871)
    AB_POISON_DOT = 6,     // Poison Blade DoT (0x00C20390 case 2 -> 0x00BCA980)
    AB_SOCIAL_SUCCESS = 7, // Captain social abilities -> OnBefriend (0x00F1D310)
    AB_POSSE_RECRUIT = 8,  // GA Posse recruitment (0x00D542E0 / OnAlly 0x00F1D3E0)
    AB_POSSE_DISMISS = 9,  // GA Posse dismissal / loss (OnLoseAlly 0x00F1B470)
};

enum TimeOp : uint8_t {
    TIME_PAUSE = 1, // value: 1 = paused (SetState 4), 0 = resumed (SetState 3)
    TIME_SPEED = 2, // value: 0 = 1x, 1 = 2x, 2 = 3x (cGameTimeManager::SetSpeed)
};

enum PartyLifeOp : uint8_t {
    LIFE_STATE = 1,        // leader -> followers: authoritative lives_remaining + downed_mask
    LIFE_DOWNED = 2,       // follower -> leader: peer entered downed state
    LIFE_REVIVED = 3,      // follower -> leader: peer revived by teammate
    LIFE_RESPAWNED = 4,    // follower -> leader: peer auto-respawned (consumes 1 shared life)
    LIFE_OUT_OF_LIVES = 5, // follower -> leader: peer hit lethal damage with 0 lives remaining
};

struct Presence {
    uint8_t active = 0;
    uint8_t state = 0;
    wire::Key3 raw_key;
    wire::Key3 mission;
    std::string title;

    bool offers_invite() const { return active && raw_key.v[0] && quick_join_open(state); }

    void write(net::Writer& w) const
    {
        w.u8(active ? 1u : 0u);
        w.u8(state);
        wire::put_key(w, raw_key);
        wire::put_key(w, mission);
        std::string t = title.size() > wire::adventure::kMaxTitleLen ? title.substr(0, wire::adventure::kMaxTitleLen) : title;
        w.str8(t);
    }
    bool read(net::Reader& r)
    {
        active = r.u8();
        state = r.u8();
        raw_key = wire::get_key(r);
        mission = wire::get_key(r);
        title = r.str8();
        return r.ok() && active <= 1u && state <= 10u && title.size() <= wire::adventure::kMaxTitleLen;
    }
};

struct LeaderInfo {
    wire::Key3 mission;
    uint8_t leader_id = kNoLeader;
    uint8_t active_count = 0;
    uint8_t departed_peer = kNoLeader; // Optional tail on reliable old-mission updates. Legacy readers ignore it.

    bool apply_departure(uint8_t me, const wire::Key3& run, RunVisitors& visitors) const
    {
        return me == leader_id && mission == run && departed_peer != me && departed_peer != kNoLeader &&
               visitors.leave(departed_peer);
    }

    void write(net::Writer& w) const
    {
        wire::put_key(w, mission);
        w.u8(leader_id);
        w.u8(active_count);
        if (departed_peer != kNoLeader)
            w.u8(departed_peer);
    }
    bool read(net::Reader& r)
    {
        mission = wire::get_key(r);
        leader_id = r.u8();
        active_count = r.u8();
        departed_peer = r.left() ? r.u8() : kNoLeader;
        return r.ok() && active_count <= 16u;
    }
};

struct RelayEnvelope {
    uint8_t target_peer = 0xFF; // 0xFF = broadcast to all other peers in same mission/draft
    uint8_t orig_sender = 0xFF;
    uint8_t inner_kind = 0;
    uint8_t reliable = 1;
    std::vector<uint8_t> payload;

    void write(net::Writer& w) const
    {
        w.u8(target_peer);
        w.u8(orig_sender);
        w.u8(inner_kind);
        w.u8(reliable ? 1u : 0u);
        uint16_t n = (uint16_t)std::min<size_t>(payload.size(), kMaxRelayPayload);
        w.u16(n);
        if (n > 0)
            w.raw(payload.data(), n);
    }
    bool read(net::Reader& r)
    {
        payload.clear();
        target_peer = r.u8();
        orig_sender = r.u8();
        inner_kind = r.u8();
        reliable = r.u8();
        uint16_t n = r.u16();
        if (!r.ok() || reliable > 1u || n > kMaxRelayPayload || r.left() < n)
            return false;
        payload.resize(n);
        if (n > 0 && !r.raw(payload.data(), n)) {
            payload.clear();
            return false;
        }
        return true;
    }
};

struct ProposeDelta {
    wire::adventure::RunHeader hdr;
    wire::adventure::GoalData goal;
    int8_t delta = 1; // +1 for credit, -1 for UncreditGoal

    void write(net::Writer& w) const
    {
        hdr.write(w);
        goal.write(w);
        w.u8((uint8_t)delta);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r) || !goal.read(r))
            return false;
        delta = (int8_t)r.u8();
        return r.ok() && hdr.run_id != 0 && delta != 0 && delta >= -16 && delta <= 16;
    }
};

struct Uncredit {
    wire::adventure::RunHeader hdr;
    uint32_t seq = 0;
    wire::adventure::GoalData goal;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u32(seq);
        goal.write(w);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r))
            return false;
        seq = r.u32();
        return goal.read(r) && hdr.run_id != 0 && seq != 0;
    }
};

struct DeathDelta {
    wire::adventure::RunHeader hdr;
    uint32_t object_id = 0;
    uint8_t delta = 1;
    uint8_t prop_kind = 0; // 0 = building/turret, 1 = prop/crate/barrel/mine/grenade, 2 = vehicle

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u32(object_id);
        w.u8(delta);
        w.u8(prop_kind);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r))
            return false;
        object_id = r.u32();
        delta = r.u8();
        prop_kind = r.u8();
        return r.ok() && hdr.run_id != 0 && object_id != 0 && delta >= 1 && delta <= 16 && prop_kind <= 4;
    }
};

struct PropEvent {
    wire::adventure::RunHeader hdr;
    uint8_t subtype = 0; // PropEventType
    uint32_t obj_id = 0;
    int32_t class_id = -1;
    float pos[3] = {};
    float hp = 0.f;
    float max_hp = 0.f;
    uint8_t actor_id = 0;
    uint32_t extra = 0;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u8(subtype);
        w.u32(obj_id);
        w.u32((uint32_t)class_id);
        for (float f : pos)
            w.f32(f);
        w.f32(hp);
        w.f32(max_hp);
        w.u8(actor_id);
        w.u32(extra);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r))
            return false;
        subtype = r.u8();
        obj_id = r.u32();
        class_id = (int32_t)r.u32();
        for (float& f : pos)
            f = r.f32();
        hp = r.f32();
        max_hp = r.f32();
        actor_id = r.u8();
        extra = r.u32();
        return r.ok() && hdr.run_id != 0 && subtype >= PROP_DAMAGE && subtype <= PROP_PAD_FX &&
               wire::finite3(pos) && std::isfinite(hp) && std::isfinite(max_hp) &&
               hp >= 0.f && max_hp >= 0.f && hp <= wire::adventure::kMaxHealth && max_hp <= wire::adventure::kMaxHealth;
    }
};

struct AbilityFx {
    wire::adventure::RunHeader hdr;
    uint8_t op = 0; // AbilityOp
    uint32_t target_host_key = 0;
    int32_t class_id = -1;
    uint32_t ability_type = 0;
    float duration = 0.f;
    float magnitude = 0.f;
    float dir[3] = {};

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u8(op);
        w.u32(target_host_key);
        w.u32((uint32_t)class_id);
        w.u32(ability_type);
        w.f32(duration);
        w.f32(magnitude);
        for (float f : dir)
            w.f32(f);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r))
            return false;
        op = r.u8();
        target_host_key = r.u32();
        class_id = (int32_t)r.u32();
        ability_type = r.u32();
        duration = r.f32();
        magnitude = r.f32();
        for (float& f : dir)
            f = r.f32();
        return r.ok() && hdr.run_id != 0 && op >= AB_STUN && op <= AB_POSSE_DISMISS &&
               std::isfinite(duration) && duration >= 0.f && duration <= 600.f &&
               std::isfinite(magnitude) && magnitude >= 0.f && magnitude <= wire::adventure::kMaxHitDamage &&
               wire::finite3(dir);
    }
};

struct TimeSync {
    wire::adventure::RunHeader hdr;
    uint8_t op = 0; // TimeOp
    int32_t value = 0;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u8(op);
        w.u32((uint32_t)value);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r))
            return false;
        op = r.u8();
        value = (int32_t)r.u32();
        if (!r.ok() || hdr.run_id == 0)
            return false;
        if (op == TIME_PAUSE)
            return value == 0 || value == 1;
        if (op == TIME_SPEED)
            return value >= 0 && value <= 2;
        return false;
    }
};

struct VehicleSample {
    uint32_t host_key = 0;
    uint32_t marker_hash = 0;
    int32_t class_id = -1;
    float pos[3] = {};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float hp = 0.f;
    float max_hp = 0.f;
    uint8_t flags = 0; // bit 0 = dead

    void write(net::Writer& w) const
    {
        w.u32(host_key);
        w.u32(marker_hash);
        w.u32((uint32_t)class_id);
        for (float f : pos)
            w.f32(f);
        for (float f : rot)
            w.f32(f);
        w.f32(hp);
        w.f32(max_hp);
        w.u8(flags);
    }
    bool read(net::Reader& r)
    {
        host_key = r.u32();
        marker_hash = r.u32();
        class_id = (int32_t)r.u32();
        for (float& f : pos)
            f = r.f32();
        for (float& f : rot)
            f = r.f32();
        hp = r.f32();
        max_hp = r.f32();
        flags = r.u8();
        return r.ok() && host_key != 0 && class_id >= 0 && wire::finite3(pos) && wire::adventure::finite4(rot) &&
               std::isfinite(hp) && std::isfinite(max_hp) && hp >= 0.f && max_hp >= 0.f &&
               hp <= wire::adventure::kMaxHealth && max_hp <= wire::adventure::kMaxHealth && (flags & ~1u) == 0;
    }
};

struct VehicleBatch {
    wire::adventure::RunHeader hdr;
    uint32_t time_ms = 0;
    std::vector<VehicleSample> vehicles;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u32(time_ms);
        uint8_t n = (uint8_t)std::min<size_t>(vehicles.size(), kMaxVehiclesPerBatch);
        w.u8(n);
        for (uint8_t i = 0; i < n; i++)
            vehicles[i].write(w);
    }
    bool read(net::Reader& r)
    {
        vehicles.clear();
        if (!hdr.read(r))
            return false;
        time_ms = r.u32();
        uint8_t n = r.u8();
        if (!r.ok() || hdr.run_id == 0 || n > kMaxVehiclesPerBatch)
            return false;
        vehicles.reserve(n);
        for (uint8_t i = 0; i < n; i++) {
            VehicleSample s;
            if (!s.read(r)) {
                vehicles.clear();
                return false;
            }
            vehicles.push_back(s);
        }
        return true;
    }
};

struct PartyLifeMsg {
    wire::adventure::RunHeader hdr;
    uint8_t op = 0; // PartyLifeOp
    uint8_t actor_id = 0;
    uint8_t lives_remaining = GuestRespawnState::kDefaultLives;
    uint8_t downed_mask = 0;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u8(op);
        w.u8(actor_id);
        w.u8(lives_remaining);
        w.u8(downed_mask);
    }
    bool read(net::Reader& r)
    {
        if (!hdr.read(r))
            return false;
        op = r.u8();
        actor_id = r.u8();
        lives_remaining = r.u8();
        downed_mask = r.u8();
        return r.ok() && hdr.run_id != 0 && op >= LIFE_STATE && op <= LIFE_OUT_OF_LIVES && lives_remaining <= 32u;
    }
};

struct ScenarioMirrorFx {
    static constexpr uint16_t kMinBody = 5u;
    static constexpr uint16_t kMaxBody = 64u;

    wire::adventure::RunHeader hdr;
    std::vector<uint8_t> body;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        uint16_t n = (uint16_t)std::min<size_t>(body.size(), kMaxBody);
        w.u16(n);
        if (n > 0)
            w.raw(body.data(), n);
    }
    bool read(net::Reader& r)
    {
        body.clear();
        if (!hdr.read(r))
            return false;
        uint16_t n = r.u16();
        if (!r.ok() || hdr.run_id == 0 || n < kMinBody || n > kMaxBody || r.left() < n)
            return false;
        body.resize(n);
        if (!r.raw(body.data(), n)) {
            body.clear();
            return false;
        }
        return true;
    }
};

} // namespace ext

// Rotates bounded K_VEHICLES wire batches (<= ext::kMaxVehiclesPerBatch = 16 per send)
// across all eligible scenario vehicles ordered by host_key so vehicles beyond position 16
// are never permanently skipped and list removals/reversals/spawns cannot starve survivors (BUG-2167).
struct VehicleStreamRotator {
    uint32_t last_sent_key = 0;

    void reset() { last_sent_key = 0; }

    static size_t planned_sweep_batches(size_t eligible_count)
    {
        if (eligible_count == 0)
            return 0;
        const size_t cap = ext::kMaxVehiclesPerBatch;
        return (eligible_count + cap - 1u) / cap;
    }

    // Selects up to `ext::kMaxVehiclesPerBatch` distinct samples from `eligible`, advancing
    // past `last_sent_key` and wrapping around so every surviving vehicle is emitted within
    // `planned_sweep_batches(eligible.size())` sends.
    std::vector<ext::VehicleSample> select_batch(std::vector<ext::VehicleSample> eligible)
    {
        std::vector<ext::VehicleSample> out;
        eligible.erase(std::remove_if(eligible.begin(), eligible.end(),
                                      [](const ext::VehicleSample& s) { return s.host_key == 0; }),
                       eligible.end());
        if (eligible.empty()) {
            last_sent_key = 0;
            return out;
        }
        std::stable_sort(eligible.begin(), eligible.end(),
                         [](const ext::VehicleSample& a, const ext::VehicleSample& b) {
                             return a.host_key < b.host_key;
                         });
        size_t w = 0;
        for (size_t i = 0; i < eligible.size(); ++i) {
            if (w > 0 && eligible[w - 1].host_key == eligible[i].host_key) {
                const bool was_dead = (eligible[w - 1].flags & wire::adventure::kActorFlagDead) != 0;
                eligible[w - 1] = eligible[i];
                if (was_dead) {
                    eligible[w - 1].flags |= wire::adventure::kActorFlagDead;
                    eligible[w - 1].hp = 0.f;
                }
            } else {
                eligible[w++] = eligible[i];
            }
        }
        eligible.resize(w);

        const size_t cap = ext::kMaxVehiclesPerBatch;
        if (eligible.size() <= cap) {
            last_sent_key = eligible.back().host_key;
            return eligible;
        }

        auto it = std::upper_bound(eligible.begin(), eligible.end(), last_sent_key,
                                   [](uint32_t k, const ext::VehicleSample& s) { return k < s.host_key; });
        const size_t start = (it == eligible.end()) ? 0u : (size_t)(it - eligible.begin());
        out.reserve(cap);
        for (size_t i = 0; i < cap; ++i)
            out.push_back(eligible[(start + i) % eligible.size()]);
        last_sent_key = out.back().host_key;
        return out;
    }
};

// Coalesces multiple incoming K_VEHICLES batches queued before drain_adv_jobs_task runs
// without truncating distinct host_keys to ext::kMaxVehiclesPerBatch, rejecting strictly older
// out-of-order timestamps while keeping death sticky per vehicle (BUG-2167).
struct PendingVehicleSync {
    static constexpr size_t kMaxPendingVehicles = 1024u;

    struct Entry {
        ext::VehicleSample sample;
        uint32_t time_ms = 0;
        uint64_t arrival_seq = 0;
    };

    wire::adventure::RunHeader hdr;
    uint32_t latest_time_ms = 0;
    uint64_t next_seq = 0;
    std::map<uint32_t, Entry> by_key;

    void clear()
    {
        hdr = {};
        latest_time_ms = 0;
        next_seq = 0;
        by_key.clear();
    }

    bool empty() const { return by_key.empty(); }
    size_t size() const { return by_key.size(); }

    void merge_sample(const ext::VehicleSample& s, uint32_t sample_time_ms)
    {
        if (s.host_key == 0)
            return;
        const bool incoming_dead = (s.flags & wire::adventure::kActorFlagDead) != 0;
        auto it = by_key.find(s.host_key);
        if (it == by_key.end()) {
            if (by_key.size() >= kMaxPendingVehicles) {
                auto victim = by_key.end();
                for (auto cur = by_key.begin(); cur != by_key.end(); ++cur) {
                    const bool cur_dead = (cur->second.sample.flags & wire::adventure::kActorFlagDead) != 0;
                    if (victim == by_key.end()) {
                        victim = cur;
                    } else {
                        const bool vic_dead = (victim->second.sample.flags & wire::adventure::kActorFlagDead) != 0;
                        if (!cur_dead && vic_dead)
                            victim = cur;
                        else if (cur_dead == vic_dead && cur->second.arrival_seq < victim->second.arrival_seq)
                            victim = cur;
                    }
                }
                if (victim != by_key.end())
                    by_key.erase(victim);
            }
            ext::VehicleSample stored = s;
            if (incoming_dead)
                stored.hp = 0.f;
            by_key.emplace(s.host_key, Entry{stored, sample_time_ms, ++next_seq});
            return;
        }

        auto& e = it->second;
        const bool was_dead = (e.sample.flags & wire::adventure::kActorFlagDead) != 0;
        const bool newer_or_equal = (int32_t)(sample_time_ms - e.time_ms) >= 0;
        if (newer_or_equal) {
            e.sample = s;
            e.time_ms = sample_time_ms;
            e.arrival_seq = ++next_seq;
            if (was_dead || incoming_dead) {
                e.sample.flags |= wire::adventure::kActorFlagDead;
                e.sample.hp = 0.f;
            }
        } else if (incoming_dead && !was_dead) {
            e.sample.flags |= wire::adventure::kActorFlagDead;
            e.sample.hp = 0.f;
        }
    }

    void merge(const ext::VehicleBatch& batch)
    {
        if (batch.hdr.run_id == 0)
            return;
        if (hdr.run_id == 0) {
            hdr = batch.hdr;
            latest_time_ms = batch.time_ms;
        } else if (hdr.run_id != batch.hdr.run_id || hdr.mission != batch.hdr.mission) {
            clear();
            hdr = batch.hdr;
            latest_time_ms = batch.time_ms;
        } else if ((int32_t)(batch.time_ms - latest_time_ms) >= 0) {
            latest_time_ms = batch.time_ms;
        }
        for (const auto& s : batch.vehicles)
            merge_sample(s, batch.time_ms);
    }

    void merge_from(const PendingVehicleSync& other)
    {
        if (other.hdr.run_id == 0)
            return;
        if (hdr.run_id == 0) {
            hdr = other.hdr;
            latest_time_ms = other.latest_time_ms;
        } else if (hdr.run_id != other.hdr.run_id || hdr.mission != other.hdr.mission) {
            clear();
            hdr = other.hdr;
            latest_time_ms = other.latest_time_ms;
        } else if ((int32_t)(other.latest_time_ms - latest_time_ms) >= 0) {
            latest_time_ms = other.latest_time_ms;
        }
        for (const auto& [k, e] : other.by_key)
            merge_sample(e.sample, e.time_ms);
    }
};

// Bounded set of retired (dead or deleted) vehicle host_keys in the active run so delayed
// K_VEHICLES packets can never re-pair, hijack a sibling vehicle, or revive a deleted object (BUG-2167).
struct RetiredVehicleKeys {
    static constexpr size_t kMaxEntries = 2048u;
    std::unordered_set<uint32_t> keys;
    std::deque<uint32_t> order;

    void clear()
    {
        keys.clear();
        order.clear();
    }

    bool contains(uint32_t host_key) const { return host_key != 0 && keys.count(host_key) != 0; }

    void retire(uint32_t host_key)
    {
        if (host_key == 0 || !keys.insert(host_key).second)
            return;
        order.push_back(host_key);
        while (order.size() > kMaxEntries) {
            keys.erase(order.front());
            order.pop_front();
        }
    }
};

enum class VehicleApplyAction : uint8_t {
    Skip = 0,
    UpdatePoseOnly = 1,
    UpdatePoseAndHp = 2,
    QueueKill = 3,
};

inline VehicleApplyAction decide_vehicle_sample_apply(bool key_retired, bool local_object_alive, bool has_combatant,
                                                      float local_hp, float local_max_hp,
                                                      const ext::VehicleSample& sample)
{
    if (key_retired || !local_object_alive)
        return VehicleApplyAction::Skip;
    const bool remote_dead = (sample.flags & wire::adventure::kActorFlagDead) != 0;
    const bool local_dead = has_combatant && std::isfinite(local_hp) && std::isfinite(local_max_hp) &&
                            local_max_hp > 0.f && local_hp <= 0.f;
    if (local_dead)
        return VehicleApplyAction::Skip;
    if (remote_dead) {
        if (has_combatant && std::isfinite(local_hp) && local_hp > 0.f)
            return VehicleApplyAction::QueueKill;
        return VehicleApplyAction::Skip;
    }
    if (has_combatant && should_sync_vehicle_hp(local_hp, sample.hp))
        return VehicleApplyAction::UpdatePoseAndHp;
    return VehicleApplyAction::UpdatePoseOnly;
}

// Cross-module mirror_fx bridge declarations (implemented in adventure.cpp, consumed by mirror_fx.cpp)
using FxRecvFn = void (*)(uint8_t from, net::Reader& r);
bool fx_ident(void* creature, uint16_t& out_id);
void* fx_mirror(uint16_t id);
bool fx_is_leader();
void fx_set_recv(FxRecvFn fn);
bool fx_broadcast(const std::vector<uint8_t>& body, bool reliable);
bool fx_accept_from(uint8_t from);
uint32_t fx_run_id();
wire::Key3 fx_mission();

} // namespace adventure

// ---------------------------------------------------------------- Extended MSG_ADV_EDITOR Protocol (BUG-1653, BUG-1671)
// Sub-kinds >= 7 live here so wire/adv_editor.h stays frozen for Wave 1 (older peers ignore unknown kinds).
namespace adv_editor_ext {

enum ExtKind : uint8_t {
    K_ED_PRESENCE = 7,    // peer -> host (R): announce Edit-mode presence (draft_key, active)
    K_ED_LEADER = 8,      // host -> peers (R): deterministic leader_id for draft_key
    K_ED_RELAY = 9,       // peer -> host -> target/draft peers (R/U): guest-to-guest editor relay without host
    K_ED_BLOB_CHUNK = 10, // any -> leader / leader -> followers (R): chunked cScenarioResource / Terraform PropertyList blob
    K_ED_TEST_PLAY = 11,  // leader -> followers (R): synchronized Test Play enter (1) & exit back to Edit Mode (0)
    K_ED_META = 12,       // any -> leader / leader -> followers (R): Adventure Title / Description / Tags UTF-16 strings
};

enum BlobKind : uint8_t {
    BLOB_RESOURCE = 1,  // cScenarioResource::Write/Read (acts, goals, cast stats/behaviors/renames/disguises/palettes/dialogues, waypoints, captain lock/HP/crew, metadata)
    BLOB_TERRAFORM = 2, // App::PropertyList::Write/Read (terrain sculpt/paint, colors, themes, water/temp/atmo/sun sliders, flora, music/soundscape/sky FX/lighting)
};

constexpr uint16_t kMaxChunkData = 960;
constexpr uint32_t kMaxBlobBytes = 2u * 1024u * 1024u; // 2 MiB hard cap
constexpr uint16_t kMaxBlobChunks = (uint16_t)((kMaxBlobBytes + kMaxChunkData - 1) / kMaxChunkData);

inline uint32_t crc32_bytes(const uint8_t* data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

struct EdPresence {
    wire::Key3 draft_key;
    uint8_t active = 0;
    // Optional trailing migration hint (0.8.7.5+, backwards-compatible with 0.8.6..0.8.7.4):
    // when an elected Guest Leader saves / Save-As's a shared draft, carries the previous draft key
    // so Host migrates the entire election group prev -> new without split-brain (BUG-1790).
    bool has_prev_draft_key = false;
    wire::Key3 prev_draft_key;

    void write(net::Writer& w) const
    {
        wire::put_key(w, draft_key);
        w.u8(active ? 1u : 0u);
        if (has_prev_draft_key)
            wire::put_key(w, prev_draft_key);
    }
    bool read(net::Reader& r)
    {
        draft_key = wire::get_key(r);
        active = r.u8();
        has_prev_draft_key = false;
        prev_draft_key = {};
        if (!r.ok() || active > 1u)
            return false;
        if (r.left() >= 12) {
            prev_draft_key = wire::get_key(r);
            if (!r.ok())
                return false;
            has_prev_draft_key = true;
        }
        return true;
    }
};

struct EdLeader {
    wire::Key3 draft_key;
    uint8_t leader_id = adventure::kNoLeader;
    uint8_t active_count = 0;

    void write(net::Writer& w) const
    {
        wire::put_key(w, draft_key);
        w.u8(leader_id);
        w.u8(active_count);
    }
    bool read(net::Reader& r)
    {
        draft_key = wire::get_key(r);
        leader_id = r.u8();
        active_count = r.u8();
        return r.ok() && active_count <= 16u;
    }
};

struct BlobChunk {
    wire::Key3 draft_key;
    uint32_t session_id = 0;
    uint32_t blob_id = 0;
    uint8_t blob_kind = 0;
    uint8_t actor_id = 0;
    uint16_t chunk_idx = 0;
    uint16_t chunk_total = 0;
    uint32_t total_bytes = 0;
    uint32_t crc32 = 0;
    std::vector<uint8_t> data;
    // Optional trailing base_rev (0.8.10+, backwards-compatible with 0.8.6..0.8.9.1):
    // carries the sender's DraftState::rev so Leader can reject stale follower BLOB_RESOURCE snapshots.
    bool has_base_rev = false;
    uint32_t base_rev = 0;

    void write(net::Writer& w) const
    {
        wire::put_key(w, draft_key);
        w.u32(session_id);
        w.u32(blob_id);
        w.u8(blob_kind);
        w.u8(actor_id);
        w.u16(chunk_idx);
        w.u16(chunk_total);
        w.u32(total_bytes);
        w.u32(crc32);
        uint16_t n = (uint16_t)std::min<size_t>(data.size(), kMaxChunkData);
        w.u16(n);
        if (n > 0)
            w.raw(data.data(), n);
        if (has_base_rev)
            w.u32(base_rev);
    }
    bool read(net::Reader& r)
    {
        data.clear();
        has_base_rev = false;
        base_rev = 0;
        draft_key = wire::get_key(r);
        session_id = r.u32();
        blob_id = r.u32();
        blob_kind = r.u8();
        actor_id = r.u8();
        chunk_idx = r.u16();
        chunk_total = r.u16();
        total_bytes = r.u32();
        crc32 = r.u32();
        uint16_t n = r.u16();
        if (!r.ok() || session_id == 0 || blob_id == 0 || (blob_kind != BLOB_RESOURCE && blob_kind != BLOB_TERRAFORM) ||
            chunk_total == 0 || chunk_total > kMaxBlobChunks || chunk_idx >= chunk_total ||
            total_bytes == 0 || total_bytes > kMaxBlobBytes || n == 0 || n > kMaxChunkData || r.left() < n)
            return false;
        data.resize(n);
        if (!r.raw(data.data(), n)) {
            data.clear();
            return false;
        }
        if (r.left() >= 4) {
            base_rev = r.u32();
            if (!r.ok()) {
                data.clear();
                return false;
            }
            has_base_rev = true;
        }
        return true;
    }
};

struct TestPlayMsg {
    wire::Key3 draft_key;
    uint32_t session_id = 0;
    uint8_t entering_play = 1;

    void write(net::Writer& w) const
    {
        wire::put_key(w, draft_key);
        w.u32(session_id);
        w.u8(entering_play ? 1u : 0u);
    }
    bool read(net::Reader& r)
    {
        draft_key = wire::get_key(r);
        session_id = r.u32();
        entering_play = r.u8();
        return r.ok() && session_id != 0 && entering_play <= 1u;
    }
};

// Synchronizes cScenarioData +0x4C (mName), +0x5C (mDescription), +0x6C (mTags) UTF-16 strings,
// which live outside cScenarioResource and are omitted by cScenarioResource::Write.
struct AdventureMeta {
    static constexpr size_t kMaxNameUnits = 128;
    static constexpr size_t kMaxDescUnits = 256;
    static constexpr size_t kMaxTagsUnits = 128;

    wire::Key3 draft_key;
    uint32_t session_id = 0;
    uint8_t actor_id = 0;
    std::vector<uint16_t> name;
    std::vector<uint16_t> description;
    std::vector<uint16_t> tags;

    static void write_u16_vec(net::Writer& w, const std::vector<uint16_t>& v, size_t cap)
    {
        uint16_t n = (uint16_t)std::min(v.size(), cap);
        w.u16(n);
        for (uint16_t i = 0; i < n; i++)
            w.u16(v[i]);
    }

    static bool read_u16_vec(net::Reader& r, std::vector<uint16_t>& v, size_t cap)
    {
        v.clear();
        uint16_t n = r.u16();
        if (!r.ok() || n > cap || r.left() < (size_t)n * 2u)
            return false;
        v.reserve(n);
        for (uint16_t i = 0; i < n; i++)
            v.push_back(r.u16());
        return r.ok();
    }

    void write(net::Writer& w) const
    {
        wire::put_key(w, draft_key);
        w.u32(session_id);
        w.u8(actor_id);
        write_u16_vec(w, name, kMaxNameUnits);
        write_u16_vec(w, description, kMaxDescUnits);
        write_u16_vec(w, tags, kMaxTagsUnits);
    }

    bool read(net::Reader& r)
    {
        draft_key = wire::get_key(r);
        session_id = r.u32();
        actor_id = r.u8();
        if (!r.ok() || session_id == 0)
            return false;
        return read_u16_vec(r, name, kMaxNameUnits) && read_u16_vec(r, description, kMaxDescUnits) &&
               read_u16_vec(r, tags, kMaxTagsUnits);
    }
};

// Splits a serialized editor blob into <= 960-byte wire chunks with CRC32 integrity metadata.
inline std::vector<BlobChunk> split_blob(const wire::Key3& draft_key, uint32_t session_id, uint32_t blob_id,
                                         uint8_t blob_kind, uint8_t actor_id, const std::vector<uint8_t>& bytes,
                                         bool has_base_rev = false, uint32_t base_rev = 0)
{
    std::vector<BlobChunk> out;
    if (session_id == 0 || blob_id == 0 || bytes.empty() || bytes.size() > kMaxBlobBytes)
        return out;
    uint32_t crc = crc32_bytes(bytes.data(), bytes.size());
    uint16_t total = (uint16_t)((bytes.size() + kMaxChunkData - 1) / kMaxChunkData);
    out.reserve(total);
    for (uint16_t i = 0; i < total; i++) {
        size_t off = (size_t)i * kMaxChunkData;
        size_t len = std::min<size_t>(kMaxChunkData, bytes.size() - off);
        BlobChunk c;
        c.draft_key = draft_key;
        c.session_id = session_id;
        c.blob_id = blob_id;
        c.blob_kind = blob_kind;
        c.actor_id = actor_id;
        c.chunk_idx = i;
        c.chunk_total = total;
        c.total_bytes = (uint32_t)bytes.size();
        c.crc32 = crc;
        c.data.assign(bytes.begin() + (ptrdiff_t)off, bytes.begin() + (ptrdiff_t)(off + len));
        c.has_base_rev = has_base_rev;
        c.base_rev = base_rev;
        out.push_back(std::move(c));
    }
    return out;
}

// Reassembles chunked editor blobs per (blob_kind) with CRC32 verification and automatic stale-blob replacement.
struct BlobAssembler {
    uint32_t active_blob_id = 0;
    uint8_t active_kind = 0;
    uint8_t active_actor = 0;
    uint16_t expected_total = 0;
    uint32_t expected_bytes = 0;
    uint32_t expected_crc = 0;
    uint32_t received_bytes = 0;
    std::map<uint16_t, std::vector<uint8_t>> chunks;

    void reset()
    {
        active_blob_id = 0;
        active_kind = 0;
        active_actor = 0;
        expected_total = 0;
        expected_bytes = 0;
        expected_crc = 0;
        received_bytes = 0;
        chunks.clear();
    }

    // Accepts a validated chunk. Returns true and populates `out_blob` when all chunks arrive and CRC32 matches.
    bool push(const BlobChunk& c, std::vector<uint8_t>& out_blob)
    {
        out_blob.clear();
        if (c.blob_id == 0 || c.chunk_total == 0 || c.chunk_idx >= c.chunk_total || c.total_bytes == 0 ||
            c.total_bytes > kMaxBlobBytes || c.data.empty() || c.data.size() > c.total_bytes)
            return false;
        if (active_blob_id != c.blob_id || active_kind != c.blob_kind) {
            // Only accept strictly newer blob_id if same kind, or fresh start
            if (active_blob_id != 0 && active_kind == c.blob_kind && (int32_t)(c.blob_id - active_blob_id) < 0)
                return false;
            reset();
            active_blob_id = c.blob_id;
            active_kind = c.blob_kind;
            active_actor = c.actor_id;
            expected_total = c.chunk_total;
            expected_bytes = c.total_bytes;
            expected_crc = c.crc32;
        } else if (expected_total != c.chunk_total || expected_bytes != c.total_bytes || expected_crc != c.crc32) {
            return false;
        }
        uint32_t prev_sz = 0;
        if (auto it = chunks.find(c.chunk_idx); it != chunks.end())
            prev_sz = (uint32_t)it->second.size();
        uint64_t next_bytes = (uint64_t)received_bytes - (uint64_t)prev_sz + (uint64_t)c.data.size();
        if (next_bytes > (uint64_t)expected_bytes)
            return false;
        received_bytes = (uint32_t)next_bytes;
        chunks[c.chunk_idx] = c.data;
        if (chunks.size() < expected_total)
            return false;
        if (received_bytes != expected_bytes) {
            reset();
            return false;
        }
        std::vector<uint8_t> assembled;
        assembled.reserve(expected_bytes);
        for (uint16_t i = 0; i < expected_total; i++) {
            auto it = chunks.find(i);
            if (it == chunks.end())
                return false;
            assembled.insert(assembled.end(), it->second.begin(), it->second.end());
        }
        uint32_t want_crc = expected_crc;
        uint32_t want_len = expected_bytes;
        reset();
        if (assembled.size() != want_len || crc32_bytes(assembled.data(), assembled.size()) != want_crc)
            return false;
        out_blob = std::move(assembled);
        return true;
    }
};

// cScenarioResource binary header verification (ScenarioResource_Read 0x00F2FC40: magic 0xB523D4F9, version >= 3; BUG-1696).
constexpr uint32_t kScenarioResourceMagic = 0xB523D4F9u;
constexpr uint32_t kScenarioResourceMinVersion = 3u;

inline bool valid_scenario_resource_header(const uint8_t* data, size_t len)
{
    if (!data || len < 8u)
        return false;
    uint32_t magic = (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
                     ((uint32_t)data[3] << 24);
    uint32_t ver = (uint32_t)data[4] | ((uint32_t)data[5] << 8) | ((uint32_t)data[6] << 16) |
                   ((uint32_t)data[7] << 24);
    return magic == kScenarioResourceMagic && ver >= kScenarioResourceMinVersion && ver <= 0x100u;
}

// Clamps current editor act index into [0, clamp(num_acts, 1, max_acts) - 1] before RebuildScene (BUG-1696).
inline int clamp_editor_act(int act, int num_acts, int max_acts = 8)
{
    int clamped_count = std::clamp(num_acts, 1, std::max(1, max_acts));
    return std::clamp(act, 0, clamped_count - 1);
}

// Bounded multi-stream blob reassembler keyed by (sender_slot, blob_kind) so 3-4p concurrent edits and
// interleaved BLOB_RESOURCE / BLOB_TERRAFORM transfers never reset or corrupt each other (BUG-1697, BUG-1740).
struct MultiBlobAssembler {
    static constexpr size_t kMaxStreams = 16;
    static constexpr size_t kMaxCompletedHistory = 64;

    struct StreamEntry {
        BlobAssembler assembler;
        uint64_t last_touch = 0;
    };

    std::map<uint16_t, StreamEntry> streams;
    std::map<uint16_t, uint32_t> last_completed_blob_id;
    uint64_t touch_seq = 0;

    static uint16_t stream_key(uint8_t sender_slot, uint8_t blob_kind)
    {
        return (uint16_t)(((uint16_t)sender_slot << 8) | (uint16_t)blob_kind);
    }

    void clear()
    {
        streams.clear();
        last_completed_blob_id.clear();
        touch_seq = 0;
    }

    void reset() { clear(); }

    size_t active_streams() const { return streams.size(); }

    void erase_sender(uint8_t sender_slot)
    {
        for (auto it = streams.begin(); it != streams.end();) {
            if ((uint8_t)(it->first >> 8) == sender_slot)
                it = streams.erase(it);
            else
                ++it;
        }
        for (auto it = last_completed_blob_id.begin(); it != last_completed_blob_id.end();) {
            if ((uint8_t)(it->first >> 8) == sender_slot)
                it = last_completed_blob_id.erase(it);
            else
                ++it;
        }
    }

    bool push(uint8_t sender_slot, const BlobChunk& c, std::vector<uint8_t>& out_blob)
    {
        out_blob.clear();
        if (c.blob_id == 0 || (c.blob_kind != BLOB_RESOURCE && c.blob_kind != BLOB_TERRAFORM) ||
            c.chunk_total == 0 || c.chunk_total > kMaxBlobChunks || c.chunk_idx >= c.chunk_total ||
            c.total_bytes == 0 || c.total_bytes > kMaxBlobBytes || c.data.empty() || c.data.size() > c.total_bytes)
            return false;

        uint16_t key = stream_key(sender_slot, c.blob_kind);
        if (auto lit = last_completed_blob_id.find(key); lit != last_completed_blob_id.end()) {
            if ((int32_t)(c.blob_id - lit->second) <= 0)
                return false;
        }
        auto it = streams.find(key);
        if (it == streams.end()) {
            if (streams.size() >= kMaxStreams) {
                auto victim = streams.begin();
                for (auto cur = streams.begin(); cur != streams.end(); ++cur) {
                    if (cur->second.last_touch < victim->second.last_touch)
                        victim = cur;
                }
                streams.erase(victim);
            }
            it = streams.emplace(key, StreamEntry{}).first;
        }
        it->second.last_touch = ++touch_seq;
        if (!it->second.assembler.push(c, out_blob))
            return false;
        if (last_completed_blob_id.size() >= kMaxCompletedHistory && !last_completed_blob_id.count(key))
            last_completed_blob_id.erase(last_completed_blob_id.begin());
        last_completed_blob_id[key] = c.blob_id;
        streams.erase(it);
        return true;
    }
};

// Per-peer paced outgoing K_ED_BLOB_CHUNK queue with stale-kind superseding (BUG-1740).
struct PacedBlobQueue {
    std::map<uint8_t, std::vector<BlobChunk>> queues;

    void clear() { queues.clear(); }
    bool empty() const { return queues.empty(); }

    size_t pending_chunks() const
    {
        size_t n = 0;
        for (const auto& [peer, q] : queues)
            n += q.size();
        return n;
    }

    void erase_peer(uint8_t peer) { queues.erase(peer); }

    // Appends chunks for `peer`, first discarding any unsent queued chunks of the same `blob_kind`.
    void enqueue(uint8_t peer, const std::vector<BlobChunk>& chunks)
    {
        if (chunks.empty())
            return;
        uint8_t kind = chunks[0].blob_kind;
        auto& q = queues[peer];
        q.erase(std::remove_if(q.begin(), q.end(), [kind](const BlobChunk& c) { return c.blob_kind == kind; }),
                q.end());
        q.insert(q.end(), chunks.begin(), chunks.end());
    }

    // Pops up to `max_chunks` from `peer`'s queue while `can_send()` returns true.
    template <class CanSendFn, class EmitFn>
    size_t drain_peer(uint8_t peer, size_t max_chunks, CanSendFn&& can_send, EmitFn&& emit)
    {
        auto it = queues.find(peer);
        if (it == queues.end())
            return 0;
        auto& q = it->second;
        size_t sent = 0;
        while (sent < max_chunks && sent < q.size() && can_send()) {
            emit(q[sent]);
            sent++;
        }
        if (sent > 0)
            q.erase(q.begin(), q.begin() + (ptrdiff_t)sent);
        if (q.empty())
            queues.erase(it);
        return sent;
    }
};

} // namespace adv_editor_ext
