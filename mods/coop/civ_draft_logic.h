// Civ Rivals draft delivery. Guest key lookups depend on packages
// that may still be arriving long after the draft message.
#pragma once

#include <map>
#include <utility>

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
        // Only the exact offered shared key is immutable. A later edit belongs to another offer.
        if (sk == raw && sk.instance && known(sk))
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

struct AppliedDesign {
    uint32_t orig[3] = {};
    uint32_t applied[3] = {};
    uint32_t stripped_pol = 0;

    // Return true when the native key must stay parked because Air re-locked during the save.
    bool save_slot(bool start, uint32_t* slot, uint32_t pol, bool locked)
    {
        if (start) {
            stripped_pol = std::equal(slot, slot + 3, applied) && !std::equal(slot, slot + 3, orig) ? pol : 0;
            if (stripped_pol)
                std::copy_n(orig, 3, slot);
        } else if (std::exchange(stripped_pol, 0u) == pol && pol && std::equal(slot, slot + 3, orig)) {
            if (locked) {
                std::fill_n(slot, 3, 0u);
                return true;
            }
            if (applied[0])
                std::copy_n(applied, 3, slot);
        }
        return false;
    }
};

inline std::array<uint32_t, 3> air_restore_key(const uint32_t* cur, const AppliedDesign* record)
{
    if (record && std::equal(cur, cur + 3, record->applied))
        cur = record->orig;
    return {cur[0], cur[1], cur[2]};
}

struct HostDraftPick {
    uint8_t actor;
    uint32_t item_id;
    std::string label;
    std::string buyer;
    uint32_t pol_id = 0;
    unsigned attempts = 0;
};

inline bool same_delivery(const DraftApplyMsg& a, const DraftApplyMsg& b)
{
    return a.target_pid == b.target_pid && a.design_id == b.design_id && a.winner_pid == b.winner_pid &&
           std::equal(a.key, a.key + 3, b.key);
}

struct HostDraftQueue {
    bool (*apply)(const HostDraftPick&);
    bool (*show)();
    void (*dropped)(const HostDraftPick&) = nullptr;
    static constexpr unsigned kMaxAttempts = 120; // playable outside-frame drains only
    bool shown = false;
    bool show_due = false;
    std::vector<HostDraftPick> pending;
    uint8_t winner = 255;
    std::string owner;
    std::map<uint32_t, dbpf::Key> offered;

    // SaveStrip removes paid keys from shared saves. Keep the exact offer until campaign
    // reset or reclaim. Only the delivery state belongs to the current visit to Civ.
    enum class Entry { Due, Sent, Confirmed };
    struct Delivery {
        DraftApplyMsg msg;
        Entry entry;
    };
    std::map<std::pair<uint8_t, uint32_t>, Delivery> deliveries;

    void sent(const DraftApplyMsg& msg, bool here)
    {
        if (msg.target_pid)
            deliveries[{msg.target_pid, msg.design_id}] = {msg, here ? Entry::Sent : Entry::Due};
    }

    void confirm(uint8_t from, const DraftApplyMsg& msg)
    {
        auto it = deliveries.find({from, msg.design_id});
        // An old ACK can never cancel the first send of a new entry.
        if (it != deliveries.end() && it->second.entry == Entry::Sent && same_delivery(it->second.msg, msg))
            it->second.entry = Entry::Confirmed;
    }

    void leave_world(uint8_t pid)
    {
        for (auto& [slot, delivery] : deliveries)
            if (slot.first == pid)
                delivery.entry = Entry::Due;
    }

    template <class Here, class Send>
    void retry(Here here, Send send)
    {
        for (auto& [slot, delivery] : deliveries) {
            if (!here(slot.first))
                delivery.entry = Entry::Due;
            // Reliable transport. Legacy guests never ACK, so send only once per visit.
            else if (delivery.entry == Entry::Due && send(delivery.msg))
                delivery.entry = Entry::Sent;
        }
    }

    // The winner's nation may already have reverted to NPC ownership at delivery.
    template <class ReadKey>
    auto snapshot(uint8_t pid, const std::string& stable_key, ReadKey read)
    {
        winner = pid;
        owner = stable_key;
        offered.clear();
        std::vector<uint32_t> ids;
        for (const auto& sp : civ_draft_specs()) {
            const dbpf::Key key = read(sp.design_id);
            if (!key.instance || key.instance == 0xFFFFFFFFu)
                continue;
            offered.emplace(sp.design_id, key);
            ids.push_back(sp.design_id);
        }
        // The generic builder's empty-list fallback has no captured keys to deliver.
        return ids.empty() ? std::vector<rivals::Draft::Item>{} : build_civ_draft_items(ids);
    }

    // A reused slot cannot supply a species line for the former winner. Use the host copy.
    uint8_t source(const std::string& current) const
    {
        return !owner.empty() && current == owner ? winner : 0;
    }

    // Read-only preflight before the generic draft consumes the pick and pays the winner.
    template <class Resolve, class Unlocked>
    bool can_pick(uint8_t actor, uint32_t did, const std::array<PlayerNation, kMaxPlayers>& nations,
                  bool away, Resolve resolve, Unlocked unlocked) const
    {
        if (actor >= kMaxPlayers || !nations[actor].assigned || !offered.count(did) || pending.size() >= 32)
            return false;
        if (away)
            return !is_air_vehicle_design(did); // cannot verify the live unlock in an editor
        auto civ = resolve(actor);
        return civ && (!is_air_vehicle_design(did) || unlocked(civ));
    }

    void receive(const HostDraftPick& pick)
    {
        if (pending.size() < 32)
            pending.push_back(pick);
    }

    void tick(bool ready, bool drafting)
    {
        show_due = should_show_planet_won(ready, drafting, shown);
    }

    bool has_buyer() const
    {
        return std::any_of(pending.begin(), pending.end(), [](const auto& p) { return p.actor < kMaxPlayers; });
    }
    bool needs_drain() const { return has_buyer() || show_due; }

    // Run only outside Present. Apply the last picks before opening the advance UI.
    void drain(bool (*air_locked)(const HostDraftPick&) = nullptr)
    {
        bool retrying = false;
        std::vector<HostDraftPick> picks;
        picks.swap(pending);
        for (auto& pick : picks) {
            // A lost fourth city can lock a paid design indefinitely. Retry when unlocked.
            if (pick.actor < kMaxPlayers && !(is_air_vehicle_design(pick.item_id) && air_locked && air_locked(pick))) {
                if (apply(pick))
                    continue;
                if (++pick.attempts >= kMaxAttempts) {
                    if (dropped)
                        dropped(pick);
                    continue;
                }
                retrying = true;
            }
            pending.push_back(std::move(pick));
        }
        // Neither a disconnected buyer nor a locked design can hold up everyone else's advance UI.
        if (show_due && !retrying && show()) {
            show_due = false;
            shown = true;
        }
    }

    void clear()
    {
        pending.clear();
        deliveries.clear();
        winner = 255;
        owner.clear();
        offered.clear();
        shown = false;
        show_due = false;
    }

    void forget(uint8_t pid)
    {
        std::erase_if(deliveries, [pid](const auto& e) { return e.first.first == pid; });
        for (auto& p : pending)
            if (p.actor == pid)
                p.actor = 255;
    }

    void resolve_claims(NationMemory& memory, const std::vector<BaseCandidate>& live, const std::vector<uint32_t>& taken)
    {
        memory.resolve_claims(live, taken, [&](const std::string& buyer, uint32_t old_pol, uint32_t new_pol) {
            for (auto& pick : pending)
                if (pick.buyer == buyer && pick.pol_id == old_pol)
                    pick.pol_id = new_pol;
        });
    }

    void reclaim(uint8_t pid, const std::string& key, uint32_t pol)
    {
        for (auto& p : pending)
            if (p.actor == 255 && !key.empty() && p.buyer == key && pol && p.pol_id == pol)
                p.actor = pid;
    }
};

class GuestDraftQueue {
    struct Pick {
        DraftApplyMsg msg;
        uint8_t winner;
        std::string owner;
        bool buyer;
        double attempted_at = -1;
        double elapsed = 0;
    };
    using Apply = bool (*)(const DraftApplyMsg&, uint8_t);
    using Owner = std::string (*)(uint8_t);
    using Ack = void (*)(const DraftApplyMsg&);
    Ack acknowledge;
    std::map<uint32_t, DraftApplyMsg> confirmed;
    Apply apply;
    Owner owner;
    std::vector<Pick> pending;
    bool queued = false;
    uint32_t queued_epoch = 0;

public:
    explicit GuestDraftQueue(Apply fn, Owner identity = nullptr, Ack ack = nullptr)
        : acknowledge(ack), apply(fn), owner(identity) {}

    void receive(const DraftApplyMsg& msg, uint8_t fallback_winner, uint8_t me = 255)
    {
        const bool buyer = acknowledge && msg.target_pid == me;
        if (buyer) {
            auto it = confirmed.find(msg.design_id);
            if (it != confirmed.end() && same_delivery(it->second, msg)) {
                acknowledge(msg);
                return;
            }
            for (const auto& p : pending)
                if (same_delivery(p.msg, msg))
                    return;
        }
        // BUG-2014: the wire winner survives a disconnect during the draft.
        uint8_t winner = msg.winner_pid < kMaxPlayers ? msg.winner_pid : fallback_winner;
        if (pending.size() < 32)
            pending.push_back({msg, winner, owner && winner < kMaxPlayers ? owner(winner) : std::string{}, buyer});
    }

    bool schedule(uint32_t epoch)
    {
        if (pending.empty() || queued)
            return false;
        queued = true;
        queued_epoch = epoch;
        return true;
    }

    void drain(double now, uint32_t epoch, bool can_apply, bool (*air_locked)(uint8_t) = nullptr)
    {
        if (!queued)
            return;
        queued = false;
        if (epoch != queued_epoch || !can_apply)
            return;
        std::erase_if(pending, [&](Pick& p) {
            if (is_air_vehicle_design(p.msg.design_id) && air_locked && air_locked(p.msg.target_pid)) {
                p.attempted_at = -1;
                return false;
            }
            // A late package must never pick up a new occupant's species line.
            const bool same = !owner || (!p.owner.empty() && owner(p.winner) == p.owner);
            if (p.buyer && p.elapsed >= 20.0 && now - p.attempted_at < 1.0)
                return false; // throttle a very late DBPF without losing the purchase
            if (apply(p.msg, same ? p.winner : 0)) {
                if (p.buyer) {
                    confirmed[p.msg.design_id] = p.msg;
                    acknowledge(p.msg);
                }
                return true;
            }
            // Charge only time between regular playable retries, never a visit to the editor.
            if (p.attempted_at >= 0)
                p.elapsed += std::clamp(now - p.attempted_at, 0.0, 0.25);
            p.attempted_at = now;
            return !p.buyer && p.elapsed >= 20.0;
        });
    }

    bool empty() const { return pending.empty(); }
    size_t size() const { return pending.size(); }
    size_t receipts() const { return confirmed.size(); }
    bool scheduled() const { return queued; }
    void cancel_callback() { queued = false; }
    void begin_load() { confirmed.clear(); }
    void clear()
    {
        cancel_callback();
        confirmed.clear();
        pending.clear();
    }
    void forget(uint8_t pid)
    {
        std::erase_if(confirmed, [pid](const auto& e) { return e.second.target_pid == pid; });
        std::erase_if(pending, [pid](const Pick& p) { return p.msg.target_pid == pid; });
    }
};

inline bool design_playable(bool in_civ, bool saving, bool leaving, bool planner)
{
    return in_civ && !saving && !leaving && !planner;
}

struct DraftWork {
    HostDraftQueue host;
    GuestDraftQueue guest;
    std::map<std::pair<uint8_t, uint32_t>, dbpf::Key> applied;
    std::map<std::pair<uint8_t, int>, uint32_t> specialties; // (player, specialty) -> political ID
    uint8_t race_winner = 255;
    uint32_t generation = 0;
    bool away_queued = false;
    uint32_t away_epoch = 0;
    bool sync_queued = false;
    uint32_t sync_epoch = 0;
    bool restore = false;
    std::string campaign; // full slot + planet, independent of the transient stage epoch
    bool suspended = false;

    template <class Set>
    bool apply(uint8_t pid, uint32_t did, dbpf::Key key, uint32_t& count, Set set)
    {
        if (!key.instance)
            return false;
        // Civ_SetDesign synchronously calls the visible-object sweep before it returns.
        const auto slot = std::make_pair(pid, did);
        const auto previous = preferred(pid, did, {});
        applied[slot] = key;
        if (!set(key)) {
            if (previous.instance)
                applied[slot] = previous;
            else
                applied.erase(slot);
            return false;
        }
        ++count;
        return true;
    }

    dbpf::Key preferred(uint8_t pid, uint32_t did, dbpf::Key regular) const
    {
        auto it = applied.find({pid, did});
        return it == applied.end() ? regular : it->second;
    }

    using Task = void (*)(void*);
    void schedule_sync(uint32_t epoch, void (*post)(Task, void*), Task run)
    {
        if (sync_queued)
            return;
        sync_queued = true;
        sync_epoch = epoch;
        post(run, (void*)(uintptr_t)generation);
    }

    bool begin_sync(uint32_t ticket, uint32_t epoch, bool playable)
    {
        if (!sync_queued || ticket != generation)
            return false;
        sync_queued = false;
        return sync_epoch == epoch && playable;
    }

    void forget(uint8_t pid, const std::string& buyer = {}, uint32_t pol = 0)
    {
        // The host retains the immutable offer. Replay delivery (including SK_DRAFT_APPLY)
        // on a matching reclaim without consuming another pick or paying the winner again.
        if (!buyer.empty() && pol)
            for (const auto& [slot, key] : applied)
                if (slot.first == pid)
                    host.receive({255, slot.second, "reclaim", buyer, pol});
        host.forget(pid);
        guest.forget(pid);
        if (race_winner == pid)
            race_winner = 255;
        std::erase_if(applied, [pid](const auto& entry) { return entry.first.first == pid; });
        std::erase_if(specialties, [pid](const auto& entry) { return entry.first.first == pid; });
    }

    void cancel_callbacks()
    {
        ++generation;
        guest.cancel_callback();
        specialties.clear();
        away_queued = sync_queued = restore = false;
    }

    size_t callbacks() const
    {
        return guest.scheduled() + specialties.size() + away_queued + sync_queued + restore;
    }

    size_t obligations() const
    {
        return host.pending.size() + host.show_due + host.shown + host.offered.size() + (host.winner < kMaxPlayers) +
               host.deliveries.size() + guest.size() + guest.receipts() + applied.size() + (race_winner < kMaxPlayers);
    }

    bool keep_on_change(bool in_session, bool loading, bool in_civ, const std::string& current)
    {
        return (in_session || (campaign.empty() && !guest.empty())) && keep_campaign(loading, in_civ, current);
    }

    // kLoad closes the engine world even on a vehicle editor return. Retain only campaign data.
    bool keep_campaign(bool loading, bool in_civ, const std::string& current)
    {
        // The first paid pick can arrive while the guest is already in the editor.
        if (loading) {
            guest.begin_load();
            suspended = true;
            return true;
        }
        if (in_civ && campaign.empty() && !guest.empty()) {
            // First world after reconnect. Wait for the full local slot identity.
            campaign = current;
            suspended = current.empty();
            return true;
        }
        // A same-slot anchor refresh also retains the assignment before any draft exists.
        if (!in_civ || (!suspended && campaign.empty()))
            return false;
        if (!current.empty() && current != campaign)
            return false;
        // A named campaign cannot resume until its full identity is readable again.
        suspended = !campaign.empty() && current.empty();
        return true;
    }

    void clear()
    {
        cancel_callbacks();
        host.clear();
        guest.clear();
        applied.clear();
        race_winner = 255;
        campaign.clear();
        suspended = false;
    }

    size_t held() const { return obligations() + callbacks() + !campaign.empty() + suspended; }
};

} // namespace civ_rivals_logic

namespace civ_rivals {
// One lookup for culture slots and visible models.
dbpf::Key preferred_design(uint8_t pid, uint32_t did);
} // namespace civ_rivals
