// Portable Space diplomacy causal inbox and snapshot assembly logic (BUG-2191).
// Keeps partially assembled K_SNAP chunks outside the causal replay stream and enqueues
// completed snapshots alongside K_EVENT / K_STATE / K_CONTACT / K_TRIBUTE / K_ASK deltas
// in exact receipt order with each entry's own world epoch and reply target.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "space_logic.h"
#include "wire/space_diplomacy.h"

namespace diplo {

enum Kind : uint8_t {
    K_EVENT = 30,
    K_STATE = 31,
    K_SNAP = 32,
    K_ASK = 33,
    K_CONTACT = 34,
    K_TRIBUTE = 35,
    K_STAR_OWNER = 36,
    K_TRADE_ROUTE = 37,
    K_HIRED_RAID = 38,
};

// Rec::flags besides war / alliance: the two levels of a first contact (cPlayer flags, see contact_flags)
constexpr uint32_t kMet = 0x10;       // cPlayer 0x20: met (cEmpire_MakeContact, arriving at its star)
constexpr uint32_t kContacted = 0x20; // cPlayer 0x02: contacted (cEmpire_SetContactedByPlayer, the first-contact talk)

enum What : uint8_t { W_WAR = 1, W_ALLY = 2, W_PEACE = 3, W_BREAK = 4, W_RESET = 5, W_RESET_RECONTACT = 6 };

constexpr size_t kKeepMax = 512;
constexpr size_t kMaxSnapIn = 512;
constexpr double kRecentLocalGuardSec = 8.0;

struct Rec {
    uint32_t npc = 0;
    uint32_t flags = 0; // bit 0 war, bit 1 alliance, kMet, kContacted
    std::vector<std::pair<uint32_t, float>> ev; // sorted by id
};

struct Out {
    uint8_t kind = 0;
    uint32_t npc = 0;
    uint8_t first = 0;
    uint32_t ev = 0; // event id, or What for K_STATE
    float scale = 0.f;
    std::string name; // the empire's name in the sender's copy (names and species are chosen per copy)
};

struct CompletedSnap {
    std::vector<Rec> recs;
    uint8_t reply_to = 0xFF;
    uint32_t epoch = 0;
};

struct InboxItem {
    bool is_snapshot = false;
    uint32_t epoch = 0;
    uint8_t origin = 0;
    Out msg{};
    CompletedSnap snap{};
};

inline bool recent_local_action_guards_reconcile(bool asked, bool has_recent, double now, double recent_at)
{
    return !asked && has_recent && (now - recent_at) < kRecentLocalGuardSec;
}

struct CausalInbox {
    std::deque<InboxItem> stream;   // causally ordered deltas and completed snapshots
    std::vector<Rec> partial_snap;  // partially assembled K_SNAP chunks (kept outside stream)
    uint32_t partial_snap_epoch = 0;
    bool partial_snap_active = false;
    bool partial_snap_aborted = false;

    bool empty() const { return stream.empty(); }
    size_t size() const { return stream.size(); }

    void clear_partial_snap()
    {
        partial_snap.clear();
        partial_snap_epoch = 0;
        partial_snap_active = false;
        partial_snap_aborted = false;
    }

    // Abort an in-progress multi-chunk K_SNAP so trailing chunks up through `last != 0` are discarded
    // instead of being promoted as a truncated CompletedSnap.
    void abort_partial_snap(uint32_t cur_epoch)
    {
        partial_snap.clear();
        partial_snap_epoch = cur_epoch;
        partial_snap_active = true;
        partial_snap_aborted = true;
    }

    uint32_t clear_stream()
    {
        const uint32_t n = (uint32_t)stream.size();
        stream.clear();
        return n;
    }

    void clear_all()
    {
        stream.clear();
        clear_partial_snap();
    }

    uint32_t prune_other_epochs(uint32_t cur_epoch)
    {
        if (partial_snap_active && partial_snap_epoch != cur_epoch)
            clear_partial_snap();
        uint32_t dropped = 0;
        std::deque<InboxItem> kept;
        while (!stream.empty()) {
            InboxItem item = std::move(stream.front());
            stream.pop_front();
            if (item.epoch == cur_epoch)
                kept.push_back(std::move(item));
            else
                ++dropped;
        }
        stream = std::move(kept);
        return dropped;
    }

    void push_item(uint32_t cur_epoch, InboxItem item, uint32_t& dropped_out)
    {
        dropped_out += prune_other_epochs(cur_epoch);
        if (stream.size() >= kKeepMax) {
            stream.pop_front();
            ++dropped_out;
        }
        item.epoch = cur_epoch;
        if (item.is_snapshot)
            item.snap.epoch = cur_epoch;
        stream.push_back(std::move(item));
    }

    void push_msg(uint32_t cur_epoch, uint8_t origin, Out msg, uint32_t& dropped_out)
    {
        InboxItem item;
        item.is_snapshot = false;
        item.epoch = cur_epoch;
        item.origin = origin;
        item.msg = std::move(msg);
        push_item(cur_epoch, std::move(item), dropped_out);
    }

    // Feed a decoded K_SNAP chunk into the separate partial-chunk assembler.
    // Returns true only when `msg.last != 0` completes the snapshot and enqueues it in causal order.
    bool push_snap_chunk(uint32_t cur_epoch, const wire::space_diplomacy::Snap& msg, uint32_t& dropped_out)
    {
        if (partial_snap_active && partial_snap_epoch != cur_epoch)
            clear_partial_snap();
        if (!spacelogic::is_valid_dip_snap_counts(msg.recs.size())) {
            if (msg.last)
                clear_partial_snap();
            else
                abort_partial_snap(cur_epoch);
            return false;
        }
        if (partial_snap_aborted) {
            if (msg.last)
                clear_partial_snap();
            return false;
        }
        partial_snap_active = true;
        partial_snap_epoch = cur_epoch;
        for (const auto& m : msg.recs) {
            if (m.ev.size() > wire::space_diplomacy::kMaxEvents)
                continue;
            Rec h{m.npc, m.flags & (3u | kMet | kContacted), {}};
            bool bad_float = false;
            for (const auto& e : m.ev) {
                if (!std::isfinite(e.second)) {
                    bad_float = true;
                    break;
                }
                h.ev.push_back({e.first, e.second});
            }
            if (bad_float)
                continue;
            std::sort(h.ev.begin(), h.ev.end());
            if (partial_snap.size() < kMaxSnapIn)
                partial_snap.push_back(std::move(h));
        }
        if (!msg.last)
            return false;
        InboxItem item;
        item.is_snapshot = true;
        item.epoch = cur_epoch;
        item.snap.recs = std::move(partial_snap);
        item.snap.reply_to = msg.reply_to;
        item.snap.epoch = cur_epoch;
        clear_partial_snap();
        push_item(cur_epoch, std::move(item), dropped_out);
        return true;
    }

    std::deque<InboxItem> take_stream(uint32_t cur_epoch, uint32_t& dropped_out)
    {
        if (partial_snap_active && partial_snap_epoch != cur_epoch)
            clear_partial_snap();
        std::deque<InboxItem> out;
        while (!stream.empty()) {
            InboxItem item = std::move(stream.front());
            stream.pop_front();
            if (item.epoch != cur_epoch) {
                ++dropped_out;
                continue;
            }
            out.push_back(std::move(item));
        }
        return out;
    }
};

} // namespace diplo
