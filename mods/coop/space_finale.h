// Portable Space finale Together Staff of Life gift obligation & eligibility rules (BUG-2206).
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace spacefinale {

struct PendingCoreGift {
    bool active = false;
    uint32_t world_epoch = 0;
    std::string from; // captured visitor name, independent of live player slot IDs

    void record(uint32_t epoch, const std::string& who)
    {
        if (epoch == 0u || who.empty())
            return;
        if (active && world_epoch == epoch)
            return;
        active = true;
        world_epoch = epoch;
        from = who;
    }

    void clear()
    {
        active = false;
        world_epoch = 0;
        from.clear();
    }

    bool valid_for_world(uint32_t cur_epoch) const
    {
        return active && world_epoch != 0u && cur_epoch != 0u && world_epoch == cur_epoch;
    }
};

struct CoreRewardState {
    std::map<uint8_t, std::string> reached_by; // live session peers who entered the core
    PendingCoreGift pending_gift{};            // recipient-world Together gift obligation
    bool reward_pending = false;               // deferred give_reward callback queued
    bool reward_held = false;                  // give_reward waited for cargo restore
    uint32_t reward_held_world = 0;
    uint32_t reward_scheduled_world = 0;
    std::string reward_from;
    double reward_next = 0.0;
    uint32_t reward_fails = 0;
    uint32_t rewards = 0;
    uint32_t reward_skipped = 0;
    uint32_t reward_waits = 0;
    uint32_t reward_other_save = 0;
};

struct RewardTickInput {
    double now = 0.0;
    uint32_t world_epoch = 0;
    uint8_t my_id = 0;
    bool is_rivals = false;
    bool in_space = false;
    bool has_staff_flag = false;
    bool has_entered_flag = false;
    bool local_entered_this_session = false;
    bool busy = false;
    int context = -1;
    bool enter_pending = false;
    bool hold_grants = false;
    bool gate_solo_save = true;
    bool solo_other_save = false;
    std::string crew_label = "Your crew";
};

struct GiveRewardInput {
    uint32_t world_epoch = 0;
    bool in_space = false;
    bool has_player = false;
    bool is_rivals = false;
    bool busy = false;
    int context = -1;
    bool gate_solo_save = true;
    bool solo_other_save = false;
    bool hold_grants = false;
    bool has_core_tools = false;
    bool has_msg_mgr = false;
};

enum class GiveRewardAction : uint8_t {
    Drop = 0,
    Defer,
    HoldForRestore,
    AlreadyHasTool,
    SendToolMessage,
};

// Record an eligible Together Core entry as a recipient-world gift obligation decoupled from live
// player slot IDs so visitor departure during cargo restoration or cinematic UI never loses it (BUG-2206).
inline void on_partner_core_entry(CoreRewardState& st, uint8_t peer_id, const std::string& who, uint32_t world_epoch,
                                  bool is_rivals, bool solo_other_save, bool has_entered_core, bool has_core_tools)
{
    st.reached_by[peer_id] = who;
    if (!is_rivals && !solo_other_save && !has_entered_core && !has_core_tools && world_epoch != 0u)
        st.pending_gift.record(world_epoch, who);
}

inline void forget_peer(CoreRewardState& st, uint8_t peer_id) { st.reached_by.erase(peer_id); }

inline void cancel_for_rivals(CoreRewardState& st)
{
    st.pending_gift.clear();
    st.reward_held = false;
    st.reward_held_world = 0;
}

inline void reset_for_session_end(CoreRewardState& st)
{
    st.reached_by.clear();
    st.pending_gift.clear();
    st.reward_next = 0.0;
    st.reward_fails = 0;
    st.reward_held = false;
    st.reward_held_world = 0;
    st.reward_scheduled_world = 0;
}

inline void reset_for_world_change(CoreRewardState& st)
{
    reset_for_session_end(st);
    st.reward_from.clear();
}

inline bool schedule_direct_reward(CoreRewardState& st, const std::string& from, uint32_t world_epoch,
                                   bool has_core_tools)
{
    if (st.reward_pending || has_core_tools || st.reward_fails >= 3)
        return false;
    st.reward_pending = true;
    st.reward_from = from;
    st.reward_scheduled_world = world_epoch;
    return true;
}

inline bool evaluate_reward_tick(CoreRewardState& st, const RewardTickInput& in, std::string& from_out)
{
    if (in.is_rivals) {
        cancel_for_rivals(st);
        return false;
    }
    if (st.pending_gift.active && !st.pending_gift.valid_for_world(in.world_epoch)) {
        st.pending_gift.clear();
        st.reward_held = false;
        st.reward_held_world = 0;
    }
    if (in.has_staff_flag) {
        st.pending_gift.clear();
        st.reward_held = false;
        st.reward_held_world = 0;
        return false;
    }
    if (in.now < st.reward_next || st.reward_pending || !in.in_space || in.busy || in.context < 0 ||
        in.enter_pending || st.reward_fails >= 3)
        return false;
    st.reward_next = in.now + 3.0;
    if (in.hold_grants)
        return false;
    bool other_save = in.gate_solo_save && in.solo_other_save;
    if (other_save) {
        if ((!st.reached_by.empty() || st.pending_gift.active) && !in.has_entered_flag)
            st.reward_other_save++;
        return false;
    }
    std::string from;
    if (st.pending_gift.valid_for_world(in.world_epoch)) {
        from = st.pending_gift.from;
    } else if (st.reward_held) {
        st.reward_held = false;
        if (st.reward_held_world == in.world_epoch && !st.reward_from.empty())
            from = st.reward_from;
    } else {
        for (const auto& [id, n] : st.reached_by)
            if (id != in.my_id)
                from = n;
        if (!from.empty() && in.world_epoch != 0u)
            st.pending_gift.record(in.world_epoch, from);
        if (from.empty() && in.has_entered_flag && !in.local_entered_this_session)
            from = in.crew_label;
    }
    if (!from.empty() && schedule_direct_reward(st, from, in.world_epoch, in.has_staff_flag)) {
        from_out = from;
        return true;
    }
    return false;
}

inline GiveRewardAction begin_give_reward(CoreRewardState& st, const GiveRewardInput& in)
{
    st.reward_pending = false;
    if (in.is_rivals) {
        cancel_for_rivals(st);
        return GiveRewardAction::Drop;
    }
    if (!in.in_space || !in.has_player || in.busy || in.context < 0)
        return GiveRewardAction::Defer;
    if (in.gate_solo_save && in.solo_other_save)
        return GiveRewardAction::Drop;
    if ((st.reward_scheduled_world != 0u && st.reward_scheduled_world != in.world_epoch) ||
        (st.pending_gift.active && !st.pending_gift.valid_for_world(in.world_epoch))) {
        st.pending_gift.clear();
        st.reward_held = false;
        st.reward_held_world = 0;
        return GiveRewardAction::Drop;
    }
    if (in.hold_grants) {
        st.pending_gift.record(in.world_epoch, st.reward_from);
        st.reward_held = true;
        st.reward_held_world = in.world_epoch;
        st.reward_waits++;
        return GiveRewardAction::HoldForRestore;
    }
    if (in.has_core_tools) {
        st.pending_gift.clear();
        st.reward_held = false;
        st.reward_held_world = 0;
        st.reward_skipped++;
        return GiveRewardAction::AlreadyHasTool;
    }
    if (!in.has_msg_mgr)
        return GiveRewardAction::Defer;
    return GiveRewardAction::SendToolMessage;
}

inline void finish_give_reward(CoreRewardState& st, bool confirmed_tool_flag)
{
    if (confirmed_tool_flag) {
        st.pending_gift.clear();
        st.reward_held = false;
        st.reward_held_world = 0;
        st.rewards++;
    } else {
        st.reward_fails++;
    }
}

} // namespace spacefinale
