// Civ Rivals draft delivery. Guest key lookups depend on packages
// that may still be arriving long after the draft message.
#pragma once

#include "civ_rivals_logic.h"
#include "net/dbpf.h"

namespace civ_rivals_logic {

template <class WinnerDesign, class HostDesign, class Known, class Ensure>
dbpf::Key resolve_draft_model(const DraftApplyMsg& m, uint8_t winner, WinnerDesign winner_design,
                              HostDesign host_design, Known known, Ensure ensure)
{
    dbpf::Key raw{m.key[0], m.key[1], m.key[2]};
    dbpf::Key resolved{};
    if (winner >= 1 && winner < kMaxPlayers) {
        dbpf::Key sk = winner_design(winner, m.design_id);
        if (sk.instance && known(sk))
            resolved = sk;
    }
    if (!resolved.instance) {
        bool wait = false;
        dbpf::Key hk = host_design(raw, &wait);
        if (wait)
            return {};
        if (hk.instance && known(hk))
            resolved = hk;
        else if (winner >= 1 && known(raw))
            resolved = raw;
    }
    if (!resolved.instance || !known(resolved))
        return {};
    // An empty model key means refused. Retry through the queue without rebuilding the rejected original.
    return ensure(resolved);
}

struct HostDraftPick {
    uint8_t actor;
    uint32_t item_id;
    std::string label;
};

struct HostDraftQueue {
    void (*apply)(const HostDraftPick&);
    void (*show)();
    bool shown = false;
    bool show_due = false;
    std::vector<HostDraftPick> pending;

    void receive(const HostDraftPick& pick)
    {
        if (pending.size() < 32)
            pending.push_back(pick);
    }

    void tick(bool ready, bool drafting)
    {
        show_due = should_show_planet_won(ready, drafting, shown);
    }

    bool needs_drain() const { return !pending.empty() || show_due; }

    // Run only outside Present. Apply the last picks before opening the advance UI.
    void drain()
    {
        std::vector<HostDraftPick> picks;
        picks.swap(pending);
        for (const auto& pick : picks)
            apply(pick);
        if (show_due && pending.empty()) {
            show_due = false;
            shown = true;
            show();
        }
    }

    void clear()
    {
        pending.clear();
        shown = false;
        show_due = false;
    }

    void forget(uint8_t pid)
    {
        std::erase_if(pending, [pid](const HostDraftPick& p) { return p.actor == pid; });
    }
};

class GuestDraftQueue {
    struct Pick {
        DraftApplyMsg msg;
        uint8_t winner;
        double queued_at;
    };
    using Apply = bool (*)(const DraftApplyMsg&, uint8_t);
    Apply apply;
    std::vector<Pick> pending;
    bool queued = false;
    uint32_t queued_epoch = 0;

public:
    explicit GuestDraftQueue(Apply fn) : apply(fn) {}

    void receive(const DraftApplyMsg& msg, uint8_t fallback_winner, double now)
    {
        // BUG-2014: the wire winner survives a disconnect during the draft.
        uint8_t winner = msg.winner_pid < kMaxPlayers ? msg.winner_pid : fallback_winner;
        if (pending.size() < 32)
            pending.push_back({msg, winner, now});
    }

    bool schedule(uint32_t epoch)
    {
        if (pending.empty() || queued)
            return false;
        queued = true;
        queued_epoch = epoch;
        return true;
    }

    void drain(double now, uint32_t epoch, bool can_apply)
    {
        if (!queued)
            return;
        queued = false;
        if (epoch != queued_epoch || !can_apply)
            return;
        std::erase_if(pending, [&](const Pick& p) { return now - p.queued_at > 20.0 || apply(p.msg, p.winner); });
    }

    bool empty() const { return pending.empty(); }
    void clear()
    {
        queued = false;
        pending.clear();
    }
    void forget(uint8_t pid)
    {
        std::erase_if(pending, [pid](const Pick& p) { return p.msg.target_pid == pid; });
    }
};

} // namespace civ_rivals_logic
