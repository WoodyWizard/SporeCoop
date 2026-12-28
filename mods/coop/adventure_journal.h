// Ordered shared-run events and host/guest replay decisions. No engine dependencies.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

#include "wire/adventure.h"

namespace adventure {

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

struct HostJournal {
    static constexpr size_t kMaxEntries = 4096;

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

    const JournalEntry* append_entry(const JournalEntry& e)
    {
        if (entries.size() >= kMaxEntries)
            entries.erase(entries.begin());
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

    bool active() const { return run_id != 0; }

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
            uint32_t cap = wire::adventure::kMaxGoalCount;
            if (g.required > 0 && g.required < cap)
                cap = g.required;
            uint32_t add = (uint32_t)std::min<int32_t>(delta, (int32_t)cap);
            uint32_t next = (prev >= cap - add) ? cap : prev + add;
            if (next <= prev)
                return nullptr;
            prev = next;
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
        e.object_id = object_id;
        e.deaths = prev;
        return append_entry(e);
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
    static constexpr size_t kMaxPending = 512;

    wire::Key3 mission;
    uint32_t run_id = 0;
    uint32_t applied_seq = 0;
    uint32_t evicted_through = 0;
    uint32_t host_act = 0;
    uint32_t host_state = 0;
    uint8_t outcome_applied = 0;
    std::map<uint32_t, JournalEntry> pending;

    void reset()
    {
        mission = {};
        run_id = 0;
        applied_seq = evicted_through = 0;
        host_act = 0;
        host_state = 0;
        outcome_applied = 0;
        pending.clear();
    }

    bool on_welcome(const wire::Key3& m, uint32_t new_run_id, uint32_t h_act, uint32_t h_state, uint32_t h_seq)
    {
        if (new_run_id == 0)
            return false;
        bool new_run = (run_id != new_run_id || mission != m);
        if (new_run) {
            reset();
            mission = m;
            run_id = new_run_id;
        }
        if (h_seq > HostJournal::kMaxEntries)
            evicted_through = std::max(evicted_through, h_seq - (uint32_t)HostJournal::kMaxEntries);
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
        if (pending.size() >= kMaxPending) {
            if (e.seq >= pending.rbegin()->first)
                return false;
            pending.erase(std::prev(pending.end()));
        }
        pending[e.seq] = e;
        return true;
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

    // Inspects and pops (or requests JumpToAct for) the next ordered entry when the guest is playing (state == 3).
    // Never skip a recoverable gap. Apply Outcome only after
    // all earlier entries have been applied (or fast-forwards contiguous entries to Outcome when host finished, BUG-1738).
    Action next_action(uint32_t local_act, uint32_t local_state)
    {
        if (run_id == 0 || local_state != 3)
            return {};
        // HELLO retries cannot recover entries evicted by the host. Consume any locally
        // buffered part of that prefix in order before continuing with retained history.
        if (applied_seq < evicted_through)
            applied_seq = pending.empty() ? evicted_through : std::min(evicted_through, pending.begin()->first - 1);
        auto it = pending.find(applied_seq + 1);
        if (it == pending.end()) {
            // If no pending entries, check if late-join welcome act is ahead of local_act (e.g., host jumped with no
            // journal entries yet, or initial act > 0). Only jump while host is actively playing or paused (3 or 4).
            if (pending.empty() && (host_state == 3 || host_state == 4) && host_act > local_act) {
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

} // namespace adventure
