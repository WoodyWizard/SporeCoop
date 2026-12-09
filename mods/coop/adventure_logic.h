// Pure portable logic for co-op Galactic Adventures (WP-A of 0.7.99, BUG-1474 / BUG-0793):
//   - E-A: host run journal (goals, act changes, host-decided outcome, object deaths) and guest ordered replay
//   - E-B: (marker, class) actor pairing within 12 m, unpaired 5 s expiry, stream timeout returning AI
//   - per-captain puppet scale (1.0x remote captain scale)
// No Windows or SporeKit dependencies: tested natively in tests/adventure_tests.cpp under ASan + UBSan.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <unordered_set>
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
constexpr uint32_t kGoalKindDefeat = 3;
constexpr uint32_t kAdventureResourceType = 0x366A930Du;
constexpr uint32_t kAdventureGroup = 0x408A0000u;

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

inline bool peer_supports(const std::vector<net::FamilyRev>& fams, bool has)
{
    return net::compat::has_minor(fams, has, (uint8_t)net::Family::creature, 1, wire::adventure::kCreatureMinor);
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

// Guest suppresses its own local failure (SetState 6) while connected to an active shared run without a host outcome.
inline bool should_hold_guest_state(int32_t state, bool connected_in_run, bool host_outcome_received)
{
    return connected_in_run && !host_outcome_received && state == 6;
}

// Guest must invoke native RestartPlayMode to align with a new host run when it is on the win/loss screen (5/6),
// its avatar is dead (e.g. SetState(6) was held), its act is ahead of the host's act, or it already has completed
// goals/acts (> 0) from a previous run.
inline bool should_guest_restart_for_new_run(int32_t local_state, bool avatar_dead, int32_t local_act,
                                             int32_t local_completed, uint32_t host_act)
{
    if (local_state == 5 || local_state == 6)
        return true;
    if (avatar_dead)
        return true;
    if (local_act >= 0 && (uint32_t)local_act > host_act)
        return true;
    if (local_completed > 0)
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

struct HostJournal {
    wire::Key3 mission;
    uint32_t run_id = 0;
    uint32_t next_seq = 0;
    uint32_t current_act = 0;
    uint8_t outcome = 0; // 0 playing, 5 success, 6 failure
    std::vector<JournalEntry> entries;
    // Per (act, slot) highest credited count recorded in this run (prevents duplicate commits)
    std::map<uint64_t, uint32_t> goal_counts;
    // Per non-creature object_id highest death count recorded
    std::unordered_map<uint32_t, uint8_t> object_deaths;

    static uint64_t goal_key(uint32_t act, uint32_t slot) { return ((uint64_t)act << 32) | slot; }

    void reset()
    {
        mission = {};
        run_id = 0;
        next_seq = 0;
        current_act = 0;
        outcome = 0;
        entries.clear();
        goal_counts.clear();
        object_deaths.clear();
    }

    void start_run(const wire::Key3& m, uint32_t new_run_id, uint32_t initial_act = 0)
    {
        reset();
        mission = m;
        run_id = new_run_id ? new_run_id : 1u;
        current_act = initial_act;
    }

    bool active() const { return run_id != 0; }

    // Records a goal credit; returns pointer to new entry or nullptr if duplicate/already satisfied/sealed.
    const JournalEntry* commit_goal(wire::adventure::GoalData g)
    {
        if (!active() || outcome != 0)
            return nullptr;
        if (g.act > wire::adventure::kMaxAct || g.slot > wire::adventure::kMaxGoalSlot)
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
        JournalEntry e;
        e.seq = ++next_seq;
        e.kind = EntryKind::Goal;
        e.goal = g;
        entries.push_back(e);
        return &entries.back();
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
        entries.push_back(e);
        if (out_entry)
            *out_entry = &entries.back();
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
        entries.push_back(e);
        return &entries.back();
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
        e.object_id = object_id;
        e.deaths = deaths;
        entries.push_back(e);
        return &entries.back();
    }

    std::vector<JournalEntry> entries_after(uint32_t seq) const
    {
        std::vector<JournalEntry> out;
        for (const auto& e : entries)
            if (e.seq > seq)
                out.push_back(e);
        return out;
    }
};

struct GuestJournal {
    wire::Key3 mission;
    uint32_t run_id = 0;
    uint32_t applied_seq = 0;
    uint32_t host_act = 0;
    uint32_t host_state = 0;
    uint8_t outcome_applied = 0;
    std::map<uint32_t, JournalEntry> pending;

    void reset()
    {
        mission = {};
        run_id = 0;
        applied_seq = 0;
        host_act = 0;
        host_state = 0;
        outcome_applied = 0;
        pending.clear();
    }

    bool on_welcome(const wire::Key3& m, uint32_t new_run_id, uint32_t h_act, uint32_t h_state, uint32_t /*h_seq*/)
    {
        if (new_run_id == 0)
            return false;
        bool new_run = (run_id != new_run_id || mission != m);
        if (new_run) {
            reset();
            mission = m;
            run_id = new_run_id;
        }
        host_act = h_act;
        host_state = h_state;
        return new_run;
    }

    bool enqueue(const JournalEntry& e)
    {
        if (run_id == 0 || e.seq == 0 || e.seq <= applied_seq)
            return false;
        if (pending.count(e.seq))
            return false;
        pending[e.seq] = e;
        return true;
    }

    enum class ActionKind : uint8_t {
        None,
        JumpToAct,
        ApplyGoal,
        ApplyDeath,
        ApplyOutcome,
    };

    struct Action {
        ActionKind kind = ActionKind::None;
        uint32_t seq = 0;
        uint32_t target_act = 0;
        JournalEntry entry;
    };

    // Inspects and pops (or requests JumpToAct for) the next ordered entry when the guest is playing (state == 3).
    // Strictly enforces sequence ordering: never skips over missing sequence numbers, and applies Outcome only after
    // all earlier entries have been applied.
    Action next_action(uint32_t local_act, uint32_t local_state)
    {
        if (run_id == 0 || local_state != 3)
            return {};
        // First: if there is an ordered entry ready (seq == applied_seq + 1), process it.
        auto it = pending.find(applied_seq + 1);
        if (it == pending.end()) {
            // If no pending entries, check if late-join welcome act is ahead of local_act (e.g., host jumped with no
            // journal entries yet, or initial act > 0). Only jump while host is actively playing (host_state == 3).
            if (pending.empty() && host_state == 3 && host_act > local_act) {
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
            if (e.act > local_act) {
                if (host_state != 3)
                    return {};
                // Keep entry in pending until local_act actually reaches e.act
                Action a;
                a.kind = ActionKind::JumpToAct;
                a.seq = e.seq;
                a.target_act = e.act;
                return a;
            }
            // Already at or past e.act: consume it and continue on next call
            applied_seq = e.seq;
            pending.erase(it);
            return next_action(local_act, local_state);

        case EntryKind::Goal:
            if (e.goal.act > local_act) {
                if (host_state != 3)
                    return {};
                Action a;
                a.kind = ActionKind::JumpToAct;
                a.seq = e.seq;
                a.target_act = e.goal.act;
                return a;
            }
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

        case EntryKind::Death:
            applied_seq = e.seq;
            pending.erase(it);
            {
                Action a;
                a.kind = ActionKind::ApplyDeath;
                a.seq = e.seq;
                a.entry = e;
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
        if (stream_first_rx < 0.0 || (stream_last_rx >= 0.0 && now - stream_last_rx > kStreamTimeoutSec))
            stream_first_rx = now;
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
        if (inserted || e.first_seen < 0.0) {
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

} // namespace adventure
