// Pure portable logic for the Shared Adventure Editor (WP-AE of 0.8.0, BUG-0863):
//   - Host-authoritative DraftState + monotonic revision counter (`rev`)
//   - Per-marker renewable leases with automatic 5 s inactivity expiry
//   - Per-player Undo/Redo gesture stacks (forward + inverse deltas so each player undoes only their own gestures)
//   - Chunked snapshot generation and late-join / delta reconciliation on the guest
// No Windows or SporeKit dependencies: tested natively in tests/adv_editor_tests.cpp under ASan + UBSan.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <unordered_map>
#include <vector>

#include "net/compat.h"
#include "wire/adv_editor.h"

namespace adv_editor {

constexpr double kLeaseTtlSec = 5.0;               // s: automatic lease expiry after inactivity
constexpr double kDragLeaseReleaseSettleSec = 0.25; // s: release drag lease shortly after final flushed transform
constexpr double kDragPreviewPeriodSec = 0.1;    // s: 10 Hz unreliable live drag preview rate
constexpr double kSelectionLeaseRenewSec = 2.0;  // s: soft selection lease renew interval
constexpr double kSelectionConflictNoticeSec = 2.5; // s: throttle peer-leased selection notice
constexpr size_t kMaxLeasesPerPlayer = 16;       // max concurrent active leases per player (BUG-1816 GD-50)
constexpr size_t kMaxUndoPerPlayer = 128;        // gestures per player
constexpr size_t kMaxOpHistory = 512;            // recent applied ops retained for delta catch-up
constexpr uint8_t kNoOwner = 0xFF;

inline bool peer_supports(const std::vector<net::FamilyRev>& fams, bool has)
{
    return net::compat::has_minor(fams, has, (uint8_t)net::Family::creature, 1, wire::adv_editor::kCreatureMinor);
}

struct OpExtra {
    bool has_elevation = false;
    float elevation = 0.f;
    uint32_t clone_src_uid = 0;
    bool cancel_create = false; // SGA-24: non-history delete of a cancelled Follower create
};

constexpr uint16_t kOpExtTag = 0xAE20u;
constexpr uint16_t kSnapElevTag = 0xAE21u;

inline bool valid_elevation(float e)
{
    return std::isfinite(e) && std::fabs(e) <= wire::adv_editor::kMaxCoord;
}

inline void write_op_extra_tail(net::Writer& w, const OpExtra& ex)
{
    uint8_t flags = 0;
    if (ex.has_elevation && valid_elevation(ex.elevation))
        flags |= 1u;
    if (ex.clone_src_uid != 0)
        flags |= 2u;
    if (ex.cancel_create)
        flags |= 4u;
    if (flags == 0)
        return;
    w.u16(kOpExtTag);
    w.u8(flags);
    if (flags & 1u)
        w.f32(ex.elevation);
    if (flags & 2u)
        w.u32(ex.clone_src_uid);
}

inline void read_op_extra_tail(net::Reader& r, OpExtra& out)
{
    out = OpExtra{};
    if (r.left() < 3)
        return;
    uint16_t tag = r.u16();
    uint8_t flags = r.u8();
    if (!r.ok() || tag != kOpExtTag || (flags & ~7u) != 0) {
        out = OpExtra{};
        return;
    }
    if (flags & 1u) {
        if (r.left() < 4) {
            out = OpExtra{};
            return;
        }
        float e = r.f32();
        if (r.ok() && valid_elevation(e)) {
            out.has_elevation = true;
            out.elevation = e;
        }
    }
    if (flags & 2u) {
        if (r.left() < 4) {
            out = OpExtra{};
            return;
        }
        uint32_t src = r.u32();
        if (r.ok())
            out.clone_src_uid = src;
    }
    if (flags & 4u)
        out.cancel_create = true;
}

inline void write_preview_elevation_tail(net::Writer& w, float elevation)
{
    if (!valid_elevation(elevation))
        return;
    w.u16(kOpExtTag);
    w.f32(elevation);
}

inline void read_preview_elevation_tail(net::Reader& r, float& out_elev, bool& out_has)
{
    out_elev = 0.f;
    out_has = false;
    if (r.left() < 6)
        return;
    uint16_t tag = r.u16();
    float e = r.f32();
    if (r.ok() && tag == kOpExtTag && valid_elevation(e)) {
        out_elev = e;
        out_has = true;
    }
}

inline void write_snapshot_elevations_tail(net::Writer& w, const std::vector<float>& elevs)
{
    if (elevs.empty() || elevs.size() > wire::adv_editor::kMaxMarkersPerChunk)
        return;
    w.u16(kSnapElevTag);
    w.u8((uint8_t)elevs.size());
    for (float e : elevs)
        w.f32(valid_elevation(e) ? e : 0.f);
}

inline void read_snapshot_elevations_tail(net::Reader& r, size_t expected_count, std::vector<float>& out)
{
    out.clear();
    if (expected_count == 0 || r.left() < 3 + expected_count * 4u)
        return;
    uint16_t tag = r.u16();
    uint8_t n = r.u8();
    if (!r.ok() || tag != kSnapElevTag || (size_t)n != expected_count)
        return;
    out.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
        float e = r.f32();
        if (!r.ok() || !valid_elevation(e)) {
            out.clear();
            return;
        }
        out.push_back(e);
    }
}

struct DraftState {
    wire::Key3 draft_key;
    uint32_t session_id = 0;
    uint32_t rev = 0;
    uint8_t num_acts = 1;
    uint8_t current_act = 0;
    wire::Key3 captain_key;
    std::map<uint32_t, wire::adv_editor::MarkerRec> markers;
    std::unordered_map<uint32_t, float> marker_elevations;

    void reset()
    {
        draft_key = {};
        session_id = 0;
        rev = 0;
        num_acts = 1;
        current_act = 0;
        captain_key = {};
        markers.clear();
        marker_elevations.clear();
    }

    bool active() const { return session_id != 0; }

    float elevation_of(uint32_t uid) const
    {
        auto it = marker_elevations.find(uid);
        return it == marker_elevations.end() ? 0.f : it->second;
    }

    void set_elevation(uint32_t uid, float elev)
    {
        if (uid != 0 && valid_elevation(elev))
            marker_elevations[uid] = elev;
    }

    // Removes all markers belonging to `class_id` (used on cScenarioData::RemoveClass).
    std::vector<uint32_t> prune_class(int32_t class_id)
    {
        std::vector<uint32_t> removed;
        for (auto it = markers.begin(); it != markers.end();) {
            if (it->second.class_id == class_id) {
                removed.push_back(it->first);
                marker_elevations.erase(it->first);
                it = markers.erase(it);
            } else {
                ++it;
            }
        }
        return removed;
    }

    // Removes markers whose class_id no longer exists in the reloaded resource before Pass D reconciliation.
    template <class ExistsFn>
    std::vector<uint32_t> prune_missing_classes(ExistsFn&& class_exists)
    {
        std::vector<uint32_t> removed;
        for (auto it = markers.begin(); it != markers.end();) {
            if (!class_exists(it->second.class_id)) {
                removed.push_back(it->first);
                marker_elevations.erase(it->first);
                it = markers.erase(it);
            } else {
                ++it;
            }
        }
        return removed;
    }
};

// Applies a validated concrete delta op (never OP_UNDO/OP_REDO) to `st`. Returns false if invalid.
inline bool apply_concrete_op(DraftState& st, const wire::adv_editor::OpData& op, const OpExtra* extra = nullptr,
                              size_t max_markers = wire::adv_editor::kMaxMarkers)
{
    using namespace wire::adv_editor;
    switch (op.kind) {
    case OP_CREATE_MARKER: {
        if (op.uid == 0 || st.markers.count(op.uid) || st.markers.size() >= max_markers)
            return false;
        MarkerRec m;
        m.uid = op.uid;
        m.class_id = op.class_id;
        m.class_key = op.key;
        m.act = op.act < st.num_acts ? op.act : 0;
        for (int i = 0; i < 3; i++)
            m.pos[i] = op.pos[i];
        for (int i = 0; i < 4; i++)
            m.rot[i] = op.rot[i];
        m.scale = op.scale;
        st.markers[m.uid] = m;
        if (extra && extra->has_elevation && valid_elevation(extra->elevation))
            st.marker_elevations[m.uid] = extra->elevation;
        else
            st.marker_elevations.erase(m.uid);
        return true;
    }
    case OP_DELETE_MARKER: {
        auto it = st.markers.find(op.uid);
        if (it == st.markers.end())
            return false;
        st.markers.erase(it);
        st.marker_elevations.erase(op.uid);
        return true;
    }
    case OP_TRANSFORM_MARKER: {
        auto it = st.markers.find(op.uid);
        if (it == st.markers.end())
            return false;
        for (int i = 0; i < 3; i++)
            it->second.pos[i] = op.pos[i];
        for (int i = 0; i < 4; i++)
            it->second.rot[i] = op.rot[i];
        it->second.scale = op.scale;
        if (extra && extra->has_elevation && valid_elevation(extra->elevation))
            st.marker_elevations[op.uid] = extra->elevation;
        return true;
    }
    case OP_ADD_ACT: {
        if (st.num_acts >= kMaxActs || op.act < 1 || op.act > st.num_acts)
            return false;
        const uint8_t prev_acts = st.num_acts;
        st.num_acts++;
        if (op.act < prev_acts) {
            if (st.current_act >= op.act && st.current_act + 1 < st.num_acts)
                st.current_act++;
            for (auto& [uid, m] : st.markers)
                if (m.act >= op.act && m.act + 1 < st.num_acts)
                    m.act++;
        }
        return true;
    }
    case OP_DELETE_ACT: {
        if (st.num_acts <= 1 || op.act >= st.num_acts)
            return false;
        st.num_acts--;
        if (st.current_act > op.act)
            st.current_act--;
        if (st.current_act >= st.num_acts)
            st.current_act = (uint8_t)(st.num_acts - 1);
        for (auto& [uid, m] : st.markers) {
            if (m.act > op.act)
                m.act--;
            if (m.act >= st.num_acts)
                m.act = (uint8_t)(st.num_acts - 1);
        }
        return true;
    }
    case OP_SET_CAPTAIN: {
        st.captain_key = op.key;
        return true;
    }
    default:
        return false;
    }
}

// ---------------------------------------------------------------- Leases

struct LeaseEntry {
    uint8_t owner = kNoOwner;
    double expires_at = 0.0;
};

struct ExpiredLease {
    uint32_t uid = 0;
    uint8_t owner = kNoOwner;
};

struct LeaseTable {
    std::map<uint32_t, LeaseEntry> leases;

    void clear() { leases.clear(); }

    uint8_t holder_of(uint32_t uid, double now) const
    {
        auto it = leases.find(uid);
        if (it == leases.end() || it->second.expires_at <= now)
            return kNoOwner;
        return it->second.owner;
    }

    bool can_edit(uint8_t actor, uint32_t uid, double now) const
    {
        uint8_t h = holder_of(uid, now);
        return h == kNoOwner || h == actor;
    }

    uint32_t remaining_ttl_ms(uint32_t uid, double now) const
    {
        auto it = leases.find(uid);
        if (it == leases.end() || it->second.expires_at <= now)
            return 0;
        double rem = (it->second.expires_at - now) * 1000.0;
        return (uint32_t)std::clamp(rem, 250.0, (double)wire::adv_editor::kMaxLeaseTtlMs);
    }

    size_t count_for_player(uint8_t actor, double now) const
    {
        size_t n = 0;
        for (const auto& [uid, e] : leases)
            if (e.owner == actor && e.expires_at > now)
                n++;
        return n;
    }

    // Attempts to acquire or renew lease on `uid` for `actor` (BUG-1816 GD-50: enforces kMaxLeasesPerPlayer
    // and supports Editor Leader preemption when `allow_preempt == true`).
    // On failure: `out_holder` receives the conflicting owner (or kNoOwner when per-player cap is reached).
    bool acquire_or_renew(uint32_t uid, uint8_t actor, double now, double ttl_sec = kLeaseTtlSec,
                          uint8_t* out_holder = nullptr, bool allow_preempt = false,
                          uint8_t* out_preempted = nullptr)
    {
        if (out_preempted)
            *out_preempted = kNoOwner;
        if (uid == 0 || actor == kNoOwner)
            return false;
        double clamped_ttl = std::clamp(ttl_sec, 0.25, (double)wire::adv_editor::kMaxLeaseTtlMs / 1000.0);
        auto it = leases.find(uid);
        bool already_held_by_actor = (it != leases.end() && it->second.expires_at > now && it->second.owner == actor);
        uint8_t existing_other = kNoOwner;
        if (it != leases.end() && it->second.expires_at > now && it->second.owner != actor) {
            if (!allow_preempt) {
                if (out_holder)
                    *out_holder = it->second.owner;
                return false;
            }
            existing_other = it->second.owner;
        }
        if (!already_held_by_actor && count_for_player(actor, now) >= kMaxLeasesPerPlayer) {
            if (out_holder)
                *out_holder = kNoOwner;
            return false;
        }
        if (out_preempted)
            *out_preempted = existing_other;
        leases[uid] = {actor, now + clamped_ttl};
        if (out_holder)
            *out_holder = actor;
        return true;
    }

    bool release(uint32_t uid, uint8_t actor)
    {
        auto it = leases.find(uid);
        if (it == leases.end() || it->second.owner != actor)
            return false;
        leases.erase(it);
        return true;
    }

    void force_grant(uint32_t uid, uint8_t owner, double now, double ttl_sec = kLeaseTtlSec)
    {
        if (uid == 0 || owner == kNoOwner)
            return;
        leases[uid] = {owner, now + ttl_sec};
    }

    void force_clear(uint32_t uid) { leases.erase(uid); }

    std::vector<ExpiredLease> release_player(uint8_t actor)
    {
        std::vector<ExpiredLease> out;
        for (auto it = leases.begin(); it != leases.end();) {
            if (it->second.owner == actor) {
                out.push_back({it->first, actor});
                it = leases.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }

    std::vector<ExpiredLease> expire(double now)
    {
        std::vector<ExpiredLease> out;
        for (auto it = leases.begin(); it != leases.end();) {
            if (it->second.expires_at <= now) {
                out.push_back({it->first, it->second.owner});
                it = leases.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }
};

struct DragLeaseState {
    bool dirty = true;
    double last_touch = 0.0;
    double flushed_at = 0.0;
};

// Tracks markers leased by local interactive drags so leases are released immediately on CommitHistory
// or shortly after the final flushed transform goes quiet (instead of waiting for the 5 s TTL).
struct DragLeaseTracker {
    std::map<uint32_t, DragLeaseState> active;

    void clear() { active.clear(); }
    bool empty() const { return active.empty(); }
    bool contains(uint32_t uid) const { return active.count(uid) != 0; }

    void on_drag_acquire(uint32_t uid, double now)
    {
        if (uid == 0)
            return;
        auto& st = active[uid];
        st.dirty = true;
        st.last_touch = now;
    }

    void on_drag_touch(uint32_t uid, double now)
    {
        auto it = active.find(uid);
        if (it == active.end())
            return;
        it->second.dirty = true;
        it->second.last_touch = now;
    }

    void on_transform_flushed(uint32_t uid, double now)
    {
        auto it = active.find(uid);
        if (it == active.end())
            return;
        it->second.dirty = false;
        it->second.flushed_at = now;
    }

    void forget(uint32_t uid) { active.erase(uid); }

    // Releases all tracked drag leases immediately (e.g. on CommitHistory after flushing dirty transforms).
    std::vector<uint32_t> take_all()
    {
        std::vector<uint32_t> out;
        out.reserve(active.size());
        for (const auto& [uid, st] : active)
            out.push_back(uid);
        active.clear();
        return out;
    }

    // Releases drag leases whose final transform has been flushed and stayed quiet for `settle_sec`.
    std::vector<uint32_t> take_settled(double now, double settle_sec = kDragLeaseReleaseSettleSec)
    {
        std::vector<uint32_t> out;
        for (auto it = active.begin(); it != active.end();) {
            if (!it->second.dirty && (now - it->second.flushed_at >= settle_sec)) {
                out.push_back(it->first);
                it = active.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }
};

struct DeferredRemoteBlob {
    uint32_t session_id = 0;
    uint8_t blob_kind = 0;
    uint8_t actor_id = kNoOwner;
    bool has_base_rev = false;
    uint32_t base_rev = 0;
    std::vector<uint8_t> bytes;
};

// Defers incoming remote BLOB_RESOURCE / BLOB_TERRAFORM reloads while the local player holds an active drag lease
// (keeping only the latest blob per kind) and flushes them right after drag release (BUG-1816 GD-49).
struct DeferredBlobQueue {
    std::map<uint8_t, DeferredRemoteBlob> by_kind;

    void clear() { by_kind.clear(); }
    bool empty() const { return by_kind.empty(); }
    size_t size() const { return by_kind.size(); }

    void enqueue(uint32_t session_id, uint8_t blob_kind, uint8_t actor_id, std::vector<uint8_t> bytes,
                 bool has_base_rev = false, uint32_t base_rev = 0)
    {
        if (bytes.empty() || blob_kind == 0)
            return;
        DeferredRemoteBlob b;
        b.session_id = session_id;
        b.blob_kind = blob_kind;
        b.actor_id = actor_id;
        b.has_base_rev = has_base_rev;
        b.base_rev = base_rev;
        b.bytes = std::move(bytes);
        by_kind[blob_kind] = std::move(b);
    }

    std::vector<DeferredRemoteBlob> take_ready(bool has_active_drag)
    {
        std::vector<DeferredRemoteBlob> out;
        if (has_active_drag || by_kind.empty())
            return out;
        out.reserve(by_kind.size());
        for (auto& [k, b] : by_kind)
            out.push_back(std::move(b));
        by_kind.clear();
        return out;
    }
};

// Leader-gated Test Play policy (BUG-1816 GD-64): only the Editor Leader transitions the group to Test Play;
// Guests clicking Test Play notify the Leader instead of yanking teammates out of active edits.
enum class TestPlayAction : uint8_t {
    Ignore = 0,
    LeaderBroadcastAndEnter = 1,
    GuestNotifyLeader = 2,
    LeaderShowGuestRequest = 3,
    FollowerEnterFromLeader = 4,
};

inline TestPlayAction decide_test_play_local(bool is_leader)
{
    return is_leader ? TestPlayAction::LeaderBroadcastAndEnter : TestPlayAction::GuestNotifyLeader;
}

inline TestPlayAction decide_test_play_remote(bool local_is_leader, bool from_leader)
{
    if (local_is_leader)
        return from_leader ? TestPlayAction::Ignore : TestPlayAction::LeaderShowGuestRequest;
    return from_leader ? TestPlayAction::FollowerEnterFromLeader : TestPlayAction::Ignore;
}

struct SelectionLeaseStep {
    uint32_t release_uid = 0;
    uint32_t acquire_uid = 0;
    bool notify_conflict = false;
    uint8_t conflict_holder = kNoOwner;
};

// Tracks local marker/inspector selection to acquire soft leases on selection, release on deselect
// (without dropping active drag leases), and throttle conflict notices on peer-leased markers (BUG-1816 GD-64).
struct SelectionLeaseTracker {
    uint32_t selected_uid = 0;
    double last_renew_at = -1e9;
    uint32_t last_conflict_uid = 0;
    double last_conflict_notice_at = -1e9;

    void clear()
    {
        selected_uid = 0;
        last_renew_at = -1e9;
        last_conflict_uid = 0;
        last_conflict_notice_at = -1e9;
    }

    SelectionLeaseStep update(uint32_t cur_uid, uint8_t me, const LeaseTable& lt, const DragLeaseTracker& drags,
                              double now, double renew_sec = kSelectionLeaseRenewSec,
                              double notice_throttle_sec = kSelectionConflictNoticeSec)
    {
        SelectionLeaseStep step;
        if (cur_uid != selected_uid) {
            if (selected_uid != 0 && !drags.contains(selected_uid) && lt.holder_of(selected_uid, now) == me)
                step.release_uid = selected_uid;
            selected_uid = cur_uid;
            last_renew_at = -1e9;
            if (cur_uid == 0)
                last_conflict_uid = 0;
        }
        if (cur_uid == 0)
            return step;

        uint8_t holder = lt.holder_of(cur_uid, now);
        if (holder != kNoOwner && holder != me) {
            if (cur_uid != last_conflict_uid || (now - last_conflict_notice_at) >= notice_throttle_sec) {
                step.notify_conflict = true;
                step.conflict_holder = holder;
                last_conflict_uid = cur_uid;
                last_conflict_notice_at = now;
            }
            return step;
        }

        if (holder != me || (now - last_renew_at) >= renew_sec) {
            step.acquire_uid = cur_uid;
            last_renew_at = now;
        }
        return step;
    }
};

enum class UndoRoute : uint8_t {
    None = 0,
    Native = 1,
    Synced = 2,
    CancelOnly = 3,
};

// Routes Ctrl+Z / Ctrl+Y between the shared Adventure Editor op log and Spore's native ScenarioEditHistory
// so native-only edits (terrain, atmosphere, goals, cast/marker properties) remain undoable with Ctrl+Z,
// while blocking stale native Ctrl+Z / Ctrl+Y that would silently overwrite newer remote commits (BUG-1816 GD-50).
struct UndoRouter {
    static constexpr size_t kMaxEntries = 256;

    std::vector<UndoRoute> undo_stack;
    std::vector<UndoRoute> redo_stack;
    std::vector<uint32_t> undo_revs;
    std::vector<uint32_t> redo_revs;
    bool pending_synced_gesture = false;
    bool pending_cancel_only = false;
    bool had_synced_commit = false;
    bool has_native_start_rev = false;
    uint32_t native_start_rev = 0;
    uint32_t last_remote_rev = 0;

    void clear()
    {
        undo_stack.clear();
        redo_stack.clear();
        undo_revs.clear();
        redo_revs.clear();
        pending_synced_gesture = false;
        pending_cancel_only = false;
        had_synced_commit = false;
        has_native_start_rev = false;
        native_start_rev = 0;
        last_remote_rev = 0;
    }

    // Records a remote teammate commit revision so older Native Undo/Redo snapshots are refused safely.
    void note_remote_commit(uint32_t rev)
    {
        if (rev > last_remote_rev)
            last_remote_rev = rev;
    }

    // Records the remote commit revision when Spore captures a native StartHistory "before" snapshot
    // so any remote commit arriving between StartHistory and CommitHistory marks the entry stale (GD-50).
    void on_native_start(uint32_t cur_remote_rev = 0)
    {
        pending_cancel_only = false;
        has_native_start_rev = true;
        native_start_rev = std::max(cur_remote_rev, last_remote_rev);
    }

    // Called from h_CancelHistory (EP1 0x00F3BF50) so aborted gestures never leak pending_synced_gesture
    // onto the next native Goal/Cast/Dialogue/Act edit.
    void on_cancel_history()
    {
        pending_synced_gesture = false;
        pending_cancel_only = false;
        has_native_start_rev = false;
    }

    // Called when any synced edit hook fires (Create/Clone/Delete/Transform marker, Add/Delete Act, SetCaptain).
    void mark_synced_gesture()
    {
        pending_synced_gesture = true;
        pending_cancel_only = false;
    }

    // Called when a history-wrapped hook denies a local edit (lease-denied Delete/Drag, Follower-denied
    // DeleteAct/SetCaptain) so h_CommitHistory invokes CancelHistoryEntry without o_CommitHistory or BLOB_RESOURCE.
    void mark_cancel_only() { pending_cancel_only = true; }

    // Called from h_CommitHistory after flushing dirty transforms.
    // Records whether this history commit belonged to a synced op, a cancelled denial, or a native-only edit.
    UndoRoute on_commit_history(uint32_t cur_remote_rev = 0)
    {
        if (pending_cancel_only && !pending_synced_gesture) {
            pending_cancel_only = false;
            has_native_start_rev = false;
            return UndoRoute::CancelOnly;
        }
        UndoRoute kind = pending_synced_gesture ? UndoRoute::Synced : UndoRoute::Native;
        pending_synced_gesture = false;
        pending_cancel_only = false;
        uint32_t rev = std::max(cur_remote_rev, last_remote_rev);
        if (kind == UndoRoute::Native && has_native_start_rev)
            rev = native_start_rev;
        has_native_start_rev = false;
        if (kind == UndoRoute::Synced)
            had_synced_commit = true;
        push_undo(kind, rev);
        return kind;
    }

    // Called when a native-only history commit happens outside ScenarioData_CommitHistory
    // (e.g. ScenarioTerraform_CommitHistory 0x00F34400 writes directly to cScenarioEditHistory, BUG-1739).
    void on_native_commit(uint32_t cur_remote_rev = 0)
    {
        pending_synced_gesture = false;
        pending_cancel_only = false;
        has_native_start_rev = false;
        push_undo(UndoRoute::Native, std::max(cur_remote_rev, last_remote_rev));
    }

    // Called when a synced op is submitted outside CommitHistory (e.g. console command)
    // so top-of-stack reflects the synced op without misclassifying a subsequent native CommitHistory.
    void on_synced_op_committed_directly(uint32_t cur_remote_rev = 0)
    {
        had_synced_commit = true;
        if (pending_synced_gesture)
            return;
        push_undo(UndoRoute::Synced, std::max(cur_remote_rev, last_remote_rev));
    }

    // True when executing UndoRoute::Native would revert past a newer remote teammate commit.
    bool is_native_undo_blocked() const
    {
        for (size_t i = undo_stack.size(); i-- > 0;) {
            if (undo_stack[i] == UndoRoute::Native) {
                uint32_t rev = i < undo_revs.size() ? undo_revs[i] : 0u;
                return rev < last_remote_rev;
            }
        }
        return last_remote_rev > 0;
    }

    bool is_native_redo_blocked() const
    {
        for (size_t i = redo_stack.size(); i-- > 0;) {
            if (redo_stack[i] == UndoRoute::Native) {
                uint32_t rev = i < redo_revs.size() ? redo_revs[i] : 0u;
                return rev < last_remote_rev;
            }
        }
        return last_remote_rev > 0;
    }

    // Discards the blocked top Native Undo entry without pushing to Redo so underlying Synced Undos stay reachable.
    bool discard_blocked_native_undo()
    {
        for (size_t i = undo_stack.size(); i-- > 0;) {
            if (undo_stack[i] == UndoRoute::Native) {
                uint32_t rev = i < undo_revs.size() ? undo_revs[i] : 0u;
                if (rev < last_remote_rev) {
                    undo_stack.erase(undo_stack.begin() + (ptrdiff_t)i);
                    if (i < undo_revs.size())
                        undo_revs.erase(undo_revs.begin() + (ptrdiff_t)i);
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    bool discard_blocked_native_redo()
    {
        for (size_t i = redo_stack.size(); i-- > 0;) {
            if (redo_stack[i] == UndoRoute::Native) {
                uint32_t rev = i < redo_revs.size() ? redo_revs[i] : 0u;
                if (rev < last_remote_rev) {
                    redo_stack.erase(redo_stack.begin() + (ptrdiff_t)i);
                    if (i < redo_revs.size())
                        redo_revs.erase(redo_revs.begin() + (ptrdiff_t)i);
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    // Decides which backend should handle CanUndo / Undo without mutating the stacks.
    UndoRoute peek_undo(uint8_t shared_undo_depth, bool native_can_undo) const
    {
        if (pending_synced_gesture && shared_undo_depth > 0)
            return UndoRoute::Synced;
        for (auto it = undo_stack.rbegin(); it != undo_stack.rend(); ++it) {
            if (*it == UndoRoute::Synced) {
                if (shared_undo_depth > 0)
                    return UndoRoute::Synced;
                continue; // synced op already consumed (e.g. console undo or rejected); check underneath
            }
            if (*it == UndoRoute::Native)
                return native_can_undo ? UndoRoute::Native : UndoRoute::None;
        }
        if (shared_undo_depth > 0)
            return UndoRoute::Synced;
        // Never fall back to native undo after synced edits or remote commits when no native entry exists
        // on our stack: Spore's native undo restores a full snapshot and would wipe remote changes (GD-50)
        // or deadlock the Undo button on an empty stack when last_remote_rev > 0.
        if (had_synced_commit || pending_synced_gesture || last_remote_rev > 0)
            return UndoRoute::None;
        return native_can_undo ? UndoRoute::Native : UndoRoute::None;
    }

    // Decides which backend should handle CanRedo / Redo without mutating the stacks.
    UndoRoute peek_redo(uint8_t shared_redo_depth, bool native_can_redo) const
    {
        for (auto it = redo_stack.rbegin(); it != redo_stack.rend(); ++it) {
            if (*it == UndoRoute::Synced) {
                if (shared_redo_depth > 0)
                    return UndoRoute::Synced;
                continue;
            }
            if (*it == UndoRoute::Native)
                return native_can_redo ? UndoRoute::Native : UndoRoute::None;
        }
        if (shared_redo_depth > 0)
            return UndoRoute::Synced;
        if (had_synced_commit || pending_synced_gesture || last_remote_rev > 0)
            return UndoRoute::None;
        return native_can_redo ? UndoRoute::Native : UndoRoute::None;
    }

    // Commits an Undo transition on the router stack after deciding the route.
    void consume_undo(UndoRoute route)
    {
        if (route == UndoRoute::None)
            return;
        if (route == UndoRoute::Synced && pending_synced_gesture) {
            pending_synced_gesture = false;
            push_redo(UndoRoute::Synced, last_remote_rev);
            return;
        }
        while (!undo_stack.empty() && undo_stack.back() != route)
            pop_undo_back();
        uint32_t rev = last_remote_rev;
        if (!undo_stack.empty()) {
            rev = !undo_revs.empty() ? undo_revs.back() : last_remote_rev;
            pop_undo_back();
        }
        push_redo(route, rev);
    }

    // Commits a Redo transition on the router stack after deciding the route.
    void consume_redo(UndoRoute route)
    {
        if (route == UndoRoute::None)
            return;
        while (!redo_stack.empty() && redo_stack.back() != route)
            pop_redo_back();
        uint32_t rev = last_remote_rev;
        if (!redo_stack.empty()) {
            rev = !redo_revs.empty() ? redo_revs.back() : last_remote_rev;
            pop_redo_back();
        }
        if (undo_stack.size() >= kMaxEntries) {
            undo_stack.erase(undo_stack.begin());
            if (!undo_revs.empty())
                undo_revs.erase(undo_revs.begin());
        }
        undo_stack.push_back(route);
        undo_revs.push_back(rev);
    }

    // Reverts a consumed Synced Undo/Redo if the host rejected the guest's OP_UNDO / OP_REDO.
    void rollback_undo()
    {
        if (!redo_stack.empty() && redo_stack.back() == UndoRoute::Synced) {
            uint32_t rev = !redo_revs.empty() ? redo_revs.back() : last_remote_rev;
            pop_redo_back();
            if (undo_stack.size() >= kMaxEntries) {
                undo_stack.erase(undo_stack.begin());
                if (!undo_revs.empty())
                    undo_revs.erase(undo_revs.begin());
            }
            undo_stack.push_back(UndoRoute::Synced);
            undo_revs.push_back(rev);
        }
    }

    void rollback_redo()
    {
        if (!undo_stack.empty() && undo_stack.back() == UndoRoute::Synced) {
            uint32_t rev = !undo_revs.empty() ? undo_revs.back() : last_remote_rev;
            pop_undo_back();
            push_redo(UndoRoute::Synced, rev);
        }
    }

  private:
    void pop_undo_back()
    {
        if (!undo_stack.empty())
            undo_stack.pop_back();
        if (!undo_revs.empty())
            undo_revs.pop_back();
    }

    void pop_redo_back()
    {
        if (!redo_stack.empty())
            redo_stack.pop_back();
        if (!redo_revs.empty())
            redo_revs.pop_back();
    }

    void push_undo(UndoRoute r, uint32_t rev)
    {
        if (undo_stack.size() >= kMaxEntries) {
            undo_stack.erase(undo_stack.begin());
            if (!undo_revs.empty())
                undo_revs.erase(undo_revs.begin());
        }
        undo_stack.push_back(r);
        undo_revs.push_back(rev);
        redo_stack.clear();
        redo_revs.clear();
    }

    void push_redo(UndoRoute r, uint32_t rev)
    {
        if (redo_stack.size() >= kMaxEntries) {
            redo_stack.erase(redo_stack.begin());
            if (!redo_revs.empty())
                redo_revs.erase(redo_revs.begin());
        }
        redo_stack.push_back(r);
        redo_revs.push_back(rev);
    }
};

// Evaluates CanUndo / CanRedo for both pending and non-pending cases so native_ok and
// is_native_*_blocked() stay respected when g_pending_undo_ops is non-empty.
inline bool can_undo_follower(uint8_t ud, uint8_t pend, bool native_ok, const UndoRouter& router)
{
    uint8_t eff = (ud > pend) ? (uint8_t)(ud - pend) : 0;
    UndoRoute r = router.peek_undo(eff, native_ok);
    if (r == UndoRoute::Native && router.is_native_undo_blocked())
        return eff > 0;
    return r != UndoRoute::None;
}

inline bool can_redo_follower(uint8_t rd, uint8_t pend, bool native_ok, const UndoRouter& router)
{
    uint8_t eff = (rd > pend) ? (uint8_t)(rd - pend) : 0;
    UndoRoute r = router.peek_redo(eff, native_ok);
    if (r == UndoRoute::Native && router.is_native_redo_blocked())
        return eff > 0;
    return r != UndoRoute::None;
}

// P0-21: Action taken by h_CommitHistory after UndoRouter classifies the gesture.
// On UndoRoute::Synced, skipping o_CommitHistory without CancelHistoryEntry leaves g_016065F8 == 0
// and leaks the pending snapshot at g_016065FC (breaking Undo/Redo/Save/Terraform and turning
// any invalid drop's AbortHistory into a full-adventure revert).
struct CommitHistoryAction {
    bool run_native_commit = false;
    bool cancel_pending_entry = false;
    bool bump_dirty_counter = false;
};

inline CommitHistoryAction decide_commit_history_action(UndoRoute route)
{
    if (route == UndoRoute::Native)
        return {true, false, false};
    if (route == UndoRoute::Synced)
        return {false, true, true};
    // UndoRoute::CancelOnly and UndoRoute::None: cancel pending native snapshot without pushing Undo or bumping dirty.
    return {false, true, false};
}

// Non-history callers of SetCaptainAsset (EP1 0x00ED108C, 0x00EF1F33) must not poison UndoRouter.
inline bool is_history_wrapped_captain_set(bool history_open, bool is_known_non_history_caller)
{
    return history_open && !is_known_non_history_caller;
}

// SGA-34: On Leader during a history-wrapped SetCaptainAsset with Lock Captain (res+0x14C) currently set,
// EP1 0x00ED3ABF unconditionally clears res+0x14C = 0 right after SetCaptainAsset returns. Leave UndoRouter
// as Native so CommitHistory broadcasts BLOB_RESOURCE carrying both captain_key and mbLockCaptain = 0.
inline bool should_route_captain_set_native(bool hist_open, bool lock_captain_set, bool editor_full_enabled = true)
{
    return hist_open && lock_captain_set && editor_full_enabled;
}

// SGA-35: Restore receiver's old terraform parent PropertyList ONLY if the incoming blob actually carried
// property 0x00B2CCCB (Planet Theme parent) and ApplyParentProperty + LoadProps failed to resolve it on
// the receiver (never re-attach orig_parent when switching to a legitimately parentless base theme).
inline bool should_restore_orig_terraform_parent(bool has_orig_parent, bool blob_had_parent_prop, bool has_new_parent)
{
    return has_orig_parent && blob_had_parent_prop && !has_new_parent;
}

// Both maps are bounded by the native marker limit. On wrap, skip zero and
// markers still waiting to be matched during a resource reload.
inline uint32_t allocate_marker_uid(uint32_t& next, const DraftState& state,
                                    const decltype(DraftState::markers)* fresh = nullptr)
{
    while (!next || state.markers.count(next) || (fresh && fresh->count(next)))
        ++next;
    return next++;
}

// SGA-23: Re-snapshots a DraftState from native markers after a full-resource reload or native Undo/Redo
// (such as Undoing RemoveClass), preserving UIDs for existing matching markers, adopting restored markers
// instead of deleting them, and pruning leases for markers removed by Redo.
inline std::vector<uint32_t> rebind_draft_markers(DraftState& st, LeaseTable* leases, uint32_t& next_uid,
                                                  const std::vector<wire::adv_editor::MarkerRec>& native_markers,
                                                  const std::vector<float>& native_elevs, uint8_t num_acts,
                                                  uint8_t fallback_act, const wire::Key3& captain_key,
                                                  const std::vector<uint32_t>* preferred_uids = nullptr)
{
    st.num_acts = std::clamp<uint8_t>(num_acts, 1, wire::adv_editor::kMaxActs);
    if (st.current_act >= st.num_acts)
        st.current_act = (uint8_t)(st.num_acts - 1);
    st.captain_key = captain_key;

    // The cursor may already have wrapped past live high UIDs. The allocator
    // skips occupied slots in both the old draft and the new bindings.
    uint32_t next_id = next_uid;

    std::map<uint32_t, wire::adv_editor::MarkerRec> fresh;
    std::unordered_map<uint32_t, float> fresh_elevs;
    std::unordered_map<uint32_t, bool> used_uid;
    std::vector<uint32_t> assigned;
    assigned.reserve(native_markers.size());

    const uint8_t clamped_fb = (uint8_t)std::min<int>((int)fallback_act, std::max(0, (int)st.num_acts - 1));
    for (size_t i = 0; i < native_markers.size(); i++) {
        const auto& info = native_markers[i];
        uint32_t best_uid = 0;
        uint8_t preserved_act = clamped_fb;
        if (preferred_uids && i < preferred_uids->size() && (*preferred_uids)[i] != 0) {
            uint32_t puid = (*preferred_uids)[i];
            auto pit = st.markers.find(puid);
            if (!used_uid[puid] && pit != st.markers.end() && pit->second.class_id == info.class_id) {
                float dx = pit->second.pos[0] - info.pos[0];
                float dy = pit->second.pos[1] - info.pos[1];
                float dz = pit->second.pos[2] - info.pos[2];
                if (dx * dx + dy * dy + dz * dz < 0.25f * 0.25f) {
                    best_uid = puid;
                    preserved_act = std::min<uint8_t>(pit->second.act, (uint8_t)(st.num_acts - 1));
                }
            }
        }
        if (best_uid == 0) {
            float best_d2 = 0.25f * 0.25f;
            for (const auto& [uid, m] : st.markers) {
                if (used_uid[uid] || m.class_id != info.class_id)
                    continue;
                float dx = m.pos[0] - info.pos[0];
                float dy = m.pos[1] - info.pos[1];
                float dz = m.pos[2] - info.pos[2];
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_uid = uid;
                    preserved_act = std::min<uint8_t>(m.act, (uint8_t)(st.num_acts - 1));
                }
            }
        }
        if (best_uid == 0) {
            best_uid = allocate_marker_uid(next_id, st, &fresh);
            preserved_act = std::min<uint8_t>(info.act, (uint8_t)(st.num_acts - 1));
        }
        used_uid[best_uid] = true;
        wire::adv_editor::MarkerRec r = info;
        r.uid = best_uid;
        r.act = preserved_act;
        fresh[best_uid] = r;
        float elev = (i < native_elevs.size() && valid_elevation(native_elevs[i])) ? native_elevs[i] : 0.f;
        fresh_elevs[best_uid] = elev;
        assigned.push_back(best_uid);
    }

    if (leases) {
        for (auto it = leases->leases.begin(); it != leases->leases.end();) {
            if (fresh.find(it->first) == fresh.end())
                it = leases->leases.erase(it);
            else
                ++it;
        }
    }

    st.markers = std::move(fresh);
    st.marker_elevations = std::move(fresh_elevs);
    next_uid = next_id;
    return assigned;
}

// Tracks Follower UI marker creates awaiting Leader K_OP_APPLIED / K_OP_REJECT so:
//   - Cursor moves during Paste (Ctrl+C/Ctrl+V) update the pending slot transform instead of snapping back to P_old;
//   - Invalid Paste / quick invalid drop (local h_DeleteMarker before K_OP_APPLIED) marks the pending create cancelled
//     so K_OP_APPLIED immediately emits OP_DELETE_MARKER instead of respawning a permanent ghost marker.
struct PendingLocalCreate {
    uint32_t client_op_id = 0;
    uint32_t slot_idx = 0;
    bool cancelled = false;
    bool transform_updated = false;
    float pos[3] = {};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float scale = 1.f;
    float elevation = 0.f;
};

struct PendingCreateTracker {
    std::unordered_map<uint32_t, PendingLocalCreate> by_op;

    void clear() { by_op.clear(); }
    bool empty() const { return by_op.empty(); }
    size_t size() const { return by_op.size(); }

    void add(uint32_t client_op_id, uint32_t slot_idx)
    {
        if (client_op_id == 0)
            return;
        PendingLocalCreate e;
        e.client_op_id = client_op_id;
        e.slot_idx = slot_idx;
        by_op[client_op_id] = e;
    }

    PendingLocalCreate* find_by_slot(uint32_t slot_idx)
    {
        PendingLocalCreate* best = nullptr;
        for (auto& [cid, e] : by_op) {
            if (!e.cancelled && e.slot_idx == slot_idx) {
                if (!best || cid > best->client_op_id)
                    best = &e;
            }
        }
        return best;
    }

    bool update_transform(uint32_t slot_idx, const float pos[3], const float rot[4], float scale, float elevation = 0.f)
    {
        PendingLocalCreate* e = find_by_slot(slot_idx);
        if (!e)
            return false;
        e->transform_updated = true;
        for (int i = 0; i < 3; i++)
            e->pos[i] = pos[i];
        for (int i = 0; i < 4; i++)
            e->rot[i] = rot[i];
        e->scale = scale;
        e->elevation = valid_elevation(elevation) ? elevation : 0.f;
        return true;
    }

    bool mark_cancelled_by_slot(uint32_t slot_idx)
    {
        PendingLocalCreate* e = find_by_slot(slot_idx);
        if (!e)
            return false;
        e->cancelled = true;
        return true;
    }

    bool take(uint32_t client_op_id, PendingLocalCreate& out)
    {
        auto it = by_op.find(client_op_id);
        if (it == by_op.end())
            return false;
        out = it->second;
        by_op.erase(it);
        return true;
    }
};

// Tracks Test Play session identity across Edit Mode -> Test Play -> Edit Mode transitions so when the
// Editor Leader exits Test Play (ScenarioMode_SwitchToEditMode 0x00EF1280), Followers return cleanly too.
struct TestPlayReturnCtx {
    bool active = false;
    bool was_leader = false;
    bool entered_play = false;
    uint8_t leader_id = kNoOwner;
    wire::Key3 draft_key;
    uint32_t session_id = 0;

    void reset()
    {
        active = false;
        was_leader = false;
        entered_play = false;
        leader_id = kNoOwner;
        draft_key = {};
        session_id = 0;
    }
};

inline bool should_follower_exit_test_play(const TestPlayReturnCtx& ctx, uint8_t from_peer, uint32_t msg_session_id,
                                           uint8_t entering_play, bool in_test_play_submode)
{
    return entering_play == 0u && in_test_play_submode && ctx.active && !ctx.was_leader &&
           from_peer == ctx.leader_id && msg_session_id != 0 && msg_session_id == ctx.session_id;
}

// Host must relay an elected Guest Leader's exit-Test-Play notice (entering_play == 0) to all other
// editor peers regardless of whether Host itself is in Edit Mode, Test Play, Space, or Menu.
inline bool should_host_relay_exit_test_play(bool is_host, uint8_t from_peer, uint8_t entering_play)
{
    return is_host && from_peer != 0 && entering_play == 0u;
}

// Exit-Test-Play messages (entering_play == 0) must be intercepted in on_message regardless of in_edit_mode().
inline bool should_intercept_exit_test_play(bool editor_full_fix, uint8_t entering_play)
{
    return editor_full_fix && entering_play == 0u;
}

// ---------------------------------------------------------------- Per-Player Undo/Redo & Host Authority

// Preserves marker act assignments, current_act, and pre-delete cScenarioResource blob
// so Undoing OP_DELETE_ACT restores act metadata, goals, and marker act bindings losslessly (BUG-1816 GD-50).
struct DeletedActSnapshot {
    bool valid = false;
    uint8_t act_index = 0;
    uint8_t prev_current_act = 0;
    std::vector<std::pair<uint32_t, uint8_t>> marker_acts;
    std::vector<uint8_t> resource_blob;
};

// Maps a post-delete marker's compacted pre-undo act back across `deleted_act_index` exactly once
// when Undoing OP_DELETE_ACT restores the deleted act slot (BUG-2149).
inline uint8_t map_act_across_restored_delete(uint8_t pre_undo_act, uint8_t deleted_act_index,
                                              uint8_t restored_num_acts)
{
    if (restored_num_acts == 0)
        return 0;
    uint8_t mapped = (pre_undo_act >= deleted_act_index && pre_undo_act + 1 < restored_num_acts)
                         ? (uint8_t)(pre_undo_act + 1)
                         : pre_undo_act;
    return std::min<uint8_t>(mapped, (uint8_t)(restored_num_acts - 1));
}

struct GestureEntry {
    wire::adv_editor::OpData forward;
    wire::adv_editor::OpData inverse;
    OpExtra forward_extra;
    OpExtra inverse_extra;
    DeletedActSnapshot deleted_act;
    uint32_t layout_before = 0;
    uint32_t layout_after = 0;
    uint32_t resource_generation = 0;
    std::pair<size_t, uint32_t> resource_after{}; // serialized byte count and CRC after a structural edit
};

struct PlayerHistory {
    std::vector<GestureEntry> undo;
    std::vector<GestureEntry> redo;

    void push_gesture(const GestureEntry& g)
    {
        if (undo.size() >= kMaxUndoPerPlayer)
            undo.erase(undo.begin());
        undo.push_back(g);
        redo.clear();
    }
};

struct HostEditor {
    DraftState state;
    LeaseTable leases;
    std::unordered_map<uint8_t, PlayerHistory> history;
    std::vector<wire::adv_editor::OpApplied> op_log;
    std::vector<OpExtra> op_extra_log;
    uint32_t next_uid = 1;
    uint32_t resource_generation = 0;
    uint32_t act_layout = 0; // revision of the last structural edit, reversible with the edit
    uint8_t leader_id = 0;
    size_t max_markers = wire::adv_editor::kMaxMarkers;

    static bool is_leader_only_op(uint8_t kind)
    {
        return kind == wire::adv_editor::OP_DELETE_ACT || kind == wire::adv_editor::OP_SET_CAPTAIN;
    }

    void reset()
    {
        state.reset();
        leases.clear();
        history.clear();
        op_log.clear();
        op_extra_log.clear();
        next_uid = 1;
        resource_generation = 0;
        act_layout = 0;
        leader_id = 0;
    }

    void start_session(const wire::Key3& draft_key, uint32_t session_id, uint8_t num_acts, uint8_t current_act,
                       const wire::Key3& captain_key, const std::vector<wire::adv_editor::MarkerRec>& initial_markers,
                       uint8_t leader = 0)
    {
        reset();
        leader_id = leader;
        state.draft_key = draft_key;
        state.session_id = session_id ? session_id : 1u;
        state.rev = 0;
        state.num_acts = std::clamp<uint8_t>(num_acts, 1, wire::adv_editor::kMaxActs);
        state.current_act = current_act < state.num_acts ? current_act : 0;
        state.captain_key = captain_key;
        uint32_t max_u = 0;
        const size_t cap = std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers);
        for (const auto& m : initial_markers) {
            if (m.uid == 0 || state.markers.size() >= cap)
                continue;
            state.markers[m.uid] = m;
            if (m.uid > max_u)
                max_u = m.uid;
        }
        next_uid = max_u + 1;
    }

    bool active() const { return state.active(); }

    uint8_t undo_depth(uint8_t actor) const
    {
        auto it = history.find(actor);
        if (it == history.end())
            return 0;
        return (uint8_t)std::min<size_t>(it->second.undo.size(), 255);
    }

    uint8_t redo_depth(uint8_t actor) const
    {
        auto it = history.find(actor);
        if (it == history.end())
            return 0;
        return (uint8_t)std::min<size_t>(it->second.redo.size(), 255);
    }

    // Builds chunked K_SNAPSHOT messages covering the entire authoritative DraftState.
    std::vector<wire::adv_editor::SnapshotChunk> build_snapshot_chunks() const
    {
        using namespace wire::adv_editor;
        std::vector<SnapshotChunk> chunks;
        if (!active())
            return chunks;
        std::vector<MarkerRec> all;
        all.reserve(state.markers.size());
        for (const auto& [uid, m] : state.markers)
            all.push_back(m);
        uint8_t total = all.empty()
                            ? 1
                            : (uint8_t)((all.size() + kMaxMarkersPerChunk - 1) / kMaxMarkersPerChunk);
        if (total > kMaxChunks)
            total = kMaxChunks;
        for (uint8_t ci = 0; ci < total; ci++) {
            SnapshotChunk c;
            c.hdr = {state.draft_key, state.session_id};
            c.rev = state.rev;
            c.num_acts = state.num_acts;
            c.current_act = state.current_act;
            c.captain_key = state.captain_key;
            c.chunk_idx = ci;
            c.chunk_total = total;
            size_t start = (size_t)ci * kMaxMarkersPerChunk;
            size_t end = std::min(all.size(), start + kMaxMarkersPerChunk);
            for (size_t i = start; i < end; i++)
                c.markers.push_back(all[i]);
            chunks.push_back(std::move(c));
        }
        return chunks;
    }

    // Prunes all markers of a deleted cast class and releases their leases (cScenarioData::RemoveClass).
    std::vector<uint32_t> on_class_removed(int32_t class_id)
    {
        auto removed = state.prune_class(class_id);
        for (uint32_t uid : removed)
            leases.force_clear(uid);
        return removed;
    }

    // Prunes markers whose class no longer exists in the reloaded resource before Pass D reconciliation.
    template <class ExistsFn>
    std::vector<uint32_t> prune_missing_classes(ExistsFn&& class_exists)
    {
        auto removed = state.prune_missing_classes(std::forward<ExistsFn>(class_exists));
        for (uint32_t uid : removed)
            leases.force_clear(uid);
        return removed;
    }

    // Returns elevations matching `chunk.markers` in exact order for optional K_SNAPSHOT trailing tail.
    std::vector<float> elevations_for_chunk(const wire::adv_editor::SnapshotChunk& chunk) const
    {
        std::vector<float> out;
        out.reserve(chunk.markers.size());
        for (const auto& m : chunk.markers)
            out.push_back(state.elevation_of(m.uid));
        return out;
    }

    void remember_act_resource(size_t size, uint32_t crc)
    {
        auto it = history.find(leader_id);
        if (it == history.end() || it->second.undo.empty())
            return;
        auto& g = it->second.undo.back();
        if (g.layout_before == g.layout_after || g.layout_after != act_layout || !size)
            return;
        if (g.layout_after == state.rev) {
            g.resource_after = {size, crc};
        } else if (g.resource_after == std::pair{size, crc}) {
            // A native goal Undo may still have included a marker that was undone later.
            // Recheck the original fingerprint without replacing it or advancing the revision.
            resource_generation = g.resource_generation;
        }
    }

    // Bumps rev out-of-band (e.g. after full cScenarioResource blob reload) and clears op_log so
    // ops_since never returns non-contiguous deltas across the reload boundary (BUG-1790).
    // Replaying our own deleted-act snapshot is reversible. Only independent
    // resource edits invalidate snapshots held by the shared history.
    void bump_rev_snapshot_only(bool resource_edit = true, std::pair<size_t, uint32_t> restored = {})
    {
        if (!active())
            return;
        state.rev++;
        if (resource_edit) {
            resource_generation = state.rev;
            // A native Undo/Redo may have restored the exact resource left by our
            // last structural edit. The network revision still advances normally.
            auto it = history.find(leader_id);
            if (restored.first && it != history.end()) {
                for (const auto& g : it->second.undo) {
                    if (g.layout_after == act_layout && g.resource_after == restored) {
                        resource_generation = g.resource_generation;
                        break;
                    }
                }
            }
        }
        op_log.clear();
        op_extra_log.clear();
    }

    bool undo_restores_resource() const
    {
        auto it = history.find(leader_id);
        return it != history.end() && !it->second.undo.empty() &&
               !it->second.undo.back().deleted_act.resource_blob.empty();
    }

    // Check again outside the frame. A different gesture must never consume
    // this request, even if the editor is still in the same session.
    bool matches_act_restore_target(uint32_t session_id, uint32_t rev) const
    {
        return active() && state.session_id == session_id && state.rev == rev && undo_restores_resource() &&
               act_layout == history.at(leader_id).undo.back().layout_after;
    }

    bool can_restore_act(uint32_t session_id, uint32_t rev) const
    {
        return matches_act_restore_target(session_id, rev) &&
               resource_generation == history.at(leader_id).undo.back().resource_generation;
    }

    bool is_stale_resource_blob(uint8_t actor_id, uint8_t local_id, bool has_base_rev, uint32_t base_rev) const
    {
        return active() && actor_id != kNoOwner && actor_id != local_id && has_base_rev && base_rev != state.rev;
    }

    // If `last_rev` is reachable contiguously in `op_log` up to `state.rev`, returns the exact delta ops
    // after `last_rev`; else returns false (caller should send a full chunked snapshot).
    bool ops_since(uint32_t last_rev, std::vector<wire::adv_editor::OpApplied>& out,
                   std::vector<OpExtra>* out_extras = nullptr) const
    {
        out.clear();
        if (out_extras)
            out_extras->clear();
        if (!active())
            return false;
        if (last_rev == state.rev)
            return true;
        if (last_rev > state.rev || op_log.empty())
            return false;
        if (op_log.front().rev > last_rev + 1)
            return false;
        uint32_t expected_rev = last_rev + 1;
        for (size_t i = 0; i < op_log.size(); i++) {
            const auto& a = op_log[i];
            if (a.rev <= last_rev)
                continue;
            if (a.rev != expected_rev) {
                out.clear();
                if (out_extras)
                    out_extras->clear();
                return false;
            }
            out.push_back(a);
            if (out_extras)
                out_extras->push_back(i < op_extra_log.size() ? op_extra_log[i] : OpExtra{});
            expected_rev++;
        }
        if (expected_rev != state.rev + 1) {
            out.clear();
            if (out_extras)
                out_extras->clear();
            return false;
        }
        return true;
    }

    // Finish a paste gesture at its final position without pushing a second Undo entry.
    bool fold_open_create_transform(uint8_t actor, const wire::adv_editor::OpData& xop, const OpExtra& xex,
                                    wire::adv_editor::OpApplied& applied)
    {
        const uint32_t uid = xop.uid;
        if (!active() || xop.kind != wire::adv_editor::OP_TRANSFORM_MARKER)
            return false;
        if (state.markers.find(uid) == state.markers.end())
            return false;
        auto hit = history.find(actor);
        if (hit == history.end())
            return false;
        auto& uvec = hit->second.undo;
        GestureEntry* create_entry = nullptr;
        for (size_t i = uvec.size(); i-- > 0;) {
            if (uvec[i].forward.kind == wire::adv_editor::OP_CREATE_MARKER && uvec[i].forward.uid == uid) {
                create_entry = &uvec[i];
                break;
            }
        }
        if (!create_entry)
            return false;
        const size_t cap = std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers);
        if (!apply_concrete_op(state, xop, &xex, cap))
            return false;
        for (int i = 0; i < 3; i++)
            create_entry->forward.pos[i] = xop.pos[i];
        for (int i = 0; i < 4; i++)
            create_entry->forward.rot[i] = xop.rot[i];
        create_entry->forward.scale = xop.scale;
        if (xex.has_elevation && valid_elevation(xex.elevation)) {
            create_entry->forward_extra.has_elevation = true;
            create_entry->forward_extra.elevation = xex.elevation;
        }
        record_applied(actor, 0, 0, xop, xex, applied);
        return true;
    }

    // Validates and applies `req` on behalf of `actor`. Handles normal ops and per-player OP_UNDO/OP_REDO.
    // BUG-1816 (GD-50): Restricts OP_DELETE_ACT & OP_SET_CAPTAIN to `leader_id` and preserves deleted-act
    // metadata + pre-delete cScenarioResource blob for lossless Undo.
    bool apply_op(uint8_t actor, uint32_t client_op_id, const wire::adv_editor::OpData& req, double now,
                  wire::adv_editor::OpApplied& out_applied, wire::adv_editor::OpReject& out_reject,
                  const std::vector<uint8_t>* pre_delete_blob = nullptr,
                  std::vector<uint8_t>* out_restore_blob = nullptr, const OpExtra* req_extra = nullptr,
                  OpExtra* out_applied_extra = nullptr)
    {
        using namespace wire::adv_editor;
        out_applied = {};
        out_reject = {{state.draft_key, state.session_id}, client_op_id, REJECT_NONE, kNoOwner, req.uid};
        if (out_restore_blob)
            out_restore_blob->clear();
        if (out_applied_extra)
            *out_applied_extra = OpExtra{};
        if (!active()) {
            out_reject.reason = REJECT_INVALID;
            return false;
        }
        leases.expire(now);

        if (req.kind == OP_UNDO || req.kind == OP_REDO)
            return apply_undo_redo(actor, client_op_id, req.kind == OP_UNDO, now, out_applied, out_reject,
                                   out_restore_blob, out_applied_extra);

        OpData concrete = req;
        OpData inverse = {};
        OpExtra fwd_extra = req_extra ? *req_extra : OpExtra{};
        fwd_extra.has_elevation = fwd_extra.has_elevation && valid_elevation(fwd_extra.elevation);
        OpExtra inv_extra;
        DeletedActSnapshot del_snap;
        bool cancel_create_erase = false;
        size_t cancel_create_idx = 0;
        const size_t cap = std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers);
        switch (req.kind) {
        case OP_CREATE_MARKER: {
            if (state.markers.size() >= cap) {
                out_reject.reason = REJECT_LIMIT;
                return false;
            }
            // Only the leader assigns identities. Undo and Redo restore their own concrete UIDs.
            concrete.uid = allocate_marker_uid(next_uid, state);
            if (concrete.act >= state.num_acts)
                concrete.act = 0;
            if (!fwd_extra.has_elevation && fwd_extra.clone_src_uid != 0) {
                auto eit = state.marker_elevations.find(fwd_extra.clone_src_uid);
                if (eit != state.marker_elevations.end()) {
                    fwd_extra.has_elevation = true;
                    fwd_extra.elevation = eit->second;
                }
            }
            inverse.kind = OP_DELETE_MARKER;
            inverse.uid = concrete.uid;
            break;
        }
        case OP_DELETE_MARKER: {
            auto it = state.markers.find(req.uid);
            if (it == state.markers.end()) {
                out_reject.reason = REJECT_NOT_FOUND;
                return false;
            }
            if (!leases.can_edit(actor, req.uid, now)) {
                out_reject.reason = REJECT_LEASE_HELD;
                out_reject.holder_id = leases.holder_of(req.uid, now);
                return false;
            }
            if (fwd_extra.cancel_create) {
                // SGA-24: Non-history cancel-create cleanup for an aborted Follower create.
                // Require a matching OP_CREATE_MARKER(req.uid) in history[actor].undo so peers cannot
                // abuse cancel_create to delete other players' markers without history tracking.
                auto hit = history.find(actor);
                if (hit != history.end()) {
                    const auto& uvec = hit->second.undo;
                    for (size_t i = uvec.size(); i-- > 0;) {
                        if (uvec[i].forward.kind == OP_CREATE_MARKER && uvec[i].forward.uid == req.uid) {
                            cancel_create_erase = true;
                            cancel_create_idx = i;
                            break;
                        }
                    }
                }
                if (!cancel_create_erase) {
                    out_reject.reason = REJECT_INVALID;
                    return false;
                }
            } else {
                const MarkerRec& m = it->second;
                inverse.kind = OP_CREATE_MARKER;
                inverse.uid = m.uid;
                inverse.class_id = m.class_id;
                inverse.key = m.class_key;
                inverse.act = m.act;
                for (int i = 0; i < 3; i++)
                    inverse.pos[i] = m.pos[i];
                for (int i = 0; i < 4; i++)
                    inverse.rot[i] = m.rot[i];
                inverse.scale = m.scale;
                inv_extra.has_elevation = true;
                inv_extra.elevation = state.elevation_of(m.uid);
            }
            leases.force_clear(req.uid);
            break;
        }
        case OP_TRANSFORM_MARKER: {
            auto it = state.markers.find(req.uid);
            if (it == state.markers.end()) {
                out_reject.reason = REJECT_NOT_FOUND;
                return false;
            }
            if (!leases.can_edit(actor, req.uid, now)) {
                out_reject.reason = REJECT_LEASE_HELD;
                out_reject.holder_id = leases.holder_of(req.uid, now);
                return false;
            }
            const MarkerRec& m = it->second;
            inverse.kind = OP_TRANSFORM_MARKER;
            inverse.uid = m.uid;
            for (int i = 0; i < 3; i++)
                inverse.pos[i] = m.pos[i];
            for (int i = 0; i < 4; i++)
                inverse.rot[i] = m.rot[i];
            inverse.scale = m.scale;
            inv_extra.has_elevation = true;
            inv_extra.elevation = state.elevation_of(m.uid);
            break;
        }
        case OP_ADD_ACT: {
            if (state.num_acts >= kMaxActs) {
                out_reject.reason = REJECT_LIMIT;
                return false;
            }
            if (concrete.act == 0 || concrete.act > state.num_acts)
                concrete.act = state.num_acts;
            inverse.kind = OP_DELETE_ACT;
            inverse.act = concrete.act;
            break;
        }
        case OP_DELETE_ACT: {
            if (actor != leader_id || state.num_acts <= 1 || req.act >= state.num_acts ||
                !pre_delete_blob || pre_delete_blob->empty()) {
                out_reject.reason = REJECT_INVALID;
                return false;
            }
            del_snap.valid = true;
            del_snap.act_index = req.act;
            del_snap.prev_current_act = state.current_act;
            del_snap.marker_acts.reserve(state.markers.size());
            for (const auto& [uid, m] : state.markers)
                del_snap.marker_acts.push_back({uid, m.act});
            del_snap.resource_blob = *pre_delete_blob;
            inverse.kind = OP_ADD_ACT;
            inverse.act = req.act == 0 ? 1 : req.act;
            break;
        }
        case OP_SET_CAPTAIN: {
            if (actor != leader_id) {
                out_reject.reason = REJECT_INVALID;
                return false;
            }
            inverse.kind = OP_SET_CAPTAIN;
            inverse.key = state.captain_key;
            break;
        }
        default:
            out_reject.reason = REJECT_INVALID;
            return false;
        }

        if (!apply_concrete_op(state, concrete, &fwd_extra, cap)) {
            out_reject.reason = REJECT_INVALID;
            return false;
        }
        if (cancel_create_erase) {
            auto& uvec = history[actor].undo;
            if (cancel_create_idx < uvec.size())
                uvec.erase(uvec.begin() + (ptrdiff_t)cancel_create_idx);
            fwd_extra.cancel_create = false;
        } else {
            const uint32_t before = act_layout;
            if (concrete.kind == OP_ADD_ACT || concrete.kind == OP_DELETE_ACT)
                act_layout = state.rev + 1;
            if (concrete.kind == OP_ADD_ACT && actor != leader_id) {
                // A follower insertion is permanent. Rebase marker gestures in the
                // current layout for every author, leaving structural conflicts intact.
                for (auto& [id, ph] : history) {
                    for (auto* stack : {&ph.undo, &ph.redo}) {
                        for (auto& g : *stack) {
                            if (g.layout_after != before ||
                                (g.forward.kind != OP_CREATE_MARKER && g.forward.kind != OP_DELETE_MARKER))
                                continue;
                            auto& create = g.forward.kind == OP_CREATE_MARKER ? g.forward : g.inverse;
                            if (create.act >= concrete.act)
                                ++create.act;
                            g.layout_before = g.layout_after = act_layout;
                        }
                    }
                }
            } else {
                history[actor].push_gesture({concrete, inverse, fwd_extra, inv_extra, std::move(del_snap),
                                            before, act_layout, resource_generation});
            }
        }
        if (out_applied_extra)
            *out_applied_extra = fwd_extra;
        record_applied(actor, client_op_id, 0, concrete, fwd_extra, out_applied);
        return true;
    }

  private:
    bool apply_undo_redo(uint8_t actor, uint32_t client_op_id, bool is_undo, double now,
                         wire::adv_editor::OpApplied& out_applied, wire::adv_editor::OpReject& out_reject,
                         std::vector<uint8_t>* out_restore_blob = nullptr, OpExtra* out_applied_extra = nullptr)
    {
        using namespace wire::adv_editor;
        auto& ph = history[actor];
        auto& src = is_undo ? ph.undo : ph.redo;
        auto& dst = is_undo ? ph.redo : ph.undo;
        if (src.empty()) {
            out_reject.reason = is_undo ? REJECT_NOTHING_TO_UNDO : REJECT_NOTHING_TO_REDO;
            return false;
        }
        GestureEntry g = src.back();
        const OpData& target = is_undo ? g.inverse : g.forward;
        const OpExtra& target_extra = is_undo ? g.inverse_extra : g.forward_extra;
        out_reject.uid = target.uid;

        // An act index (including the act on a restored marker) only identifies its
        // original target in the same layout. Another actor can undo the intervening
        // change, so keep both stacks intact when rejecting a conflict.
        const bool structural = target.kind == OP_ADD_ACT || target.kind == OP_DELETE_ACT;
        if ((structural || target.kind == OP_CREATE_MARKER || target.kind == OP_DELETE_MARKER) &&
            act_layout != (is_undo ? g.layout_after : g.layout_before)) {
            out_reject.reason = REJECT_INVALID;
            return false;
        }

        if ((is_leader_only_op(target.kind) && actor != leader_id) ||
            (structural && g.resource_generation != resource_generation)) {
            out_reject.reason = REJECT_INVALID;
            return false;
        }

        // Validate target against current state and leases before popping
        if (target.kind == OP_TRANSFORM_MARKER || target.kind == OP_DELETE_MARKER) {
            if (!state.markers.count(target.uid)) {
                out_reject.reason = REJECT_NOT_FOUND;
                return false;
            }
            if (!leases.can_edit(actor, target.uid, now)) {
                out_reject.reason = REJECT_LEASE_HELD;
                out_reject.holder_id = leases.holder_of(target.uid, now);
                return false;
            }
            // A lease may have expired since the gesture. Revert only the pose this
            // gesture actually left behind, including an inherited elevation.
            const auto& expected = is_undo ? g.forward : g.inverse;
            const auto& extra = is_undo ? g.forward_extra : g.inverse_extra;
            const auto& marker = state.markers.at(target.uid);
            const float elevation = extra.has_elevation && valid_elevation(extra.elevation) ? extra.elevation :
                (expected.kind == OP_TRANSFORM_MARKER ? g.inverse_extra.elevation : 0.f);
            // A resource reload can round large coordinates by one ULP and
            // choose the opposite sign for the entire rotation quaternion.
            auto near = [](float a, float b) {
                const float tol = std::max(1e-5f, std::numeric_limits<float>::epsilon() * std::fabs(b));
                return std::isfinite(b) && std::fabs(a - b) <= tol;
            };
            const bool same_rot = std::equal(marker.rot, marker.rot + 4, expected.rot, near) ||
                std::equal(marker.rot, marker.rot + 4, expected.rot, [near](float a, float b) { return near(a, -b); });
            if (!near(marker.scale, expected.scale) || !near(state.elevation_of(target.uid), elevation) ||
                !std::equal(marker.pos, marker.pos + 3, expected.pos, near) || !same_rot) {
                out_reject.reason = REJECT_INVALID;
                return false;
            }
            if (target.kind == OP_DELETE_MARKER)
                leases.force_clear(target.uid);
        } else if (target.kind == OP_CREATE_MARKER) {
            const size_t create_cap = std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers);
            if (state.markers.size() >= create_cap) {
                out_reject.reason = REJECT_LIMIT;
                return false;
            }
            if (state.markers.count(target.uid)) {
                out_reject.reason = REJECT_INVALID;
                return false;
            }
        }
        const size_t cap = std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers);
        const bool restoring_deleted_act = is_undo && g.forward.kind == OP_DELETE_ACT && g.deleted_act.valid;
        std::vector<std::pair<uint32_t, uint8_t>> pre_undo_acts;
        if (restoring_deleted_act) {
            pre_undo_acts.reserve(state.markers.size());
            for (const auto& [uid, m] : state.markers)
                pre_undo_acts.push_back({uid, m.act});
        }
        if (!apply_concrete_op(state, target, &target_extra, cap)) {
            out_reject.reason = REJECT_INVALID;
            return false;
        }
        if (structural)
            act_layout = is_undo ? g.layout_before : g.layout_after;
        if (out_applied_extra)
            *out_applied_extra = target_extra;
        if (restoring_deleted_act) {
            if (state.num_acts > 0) {
                state.current_act = std::min<uint8_t>(g.deleted_act.prev_current_act, (uint8_t)(state.num_acts - 1));
                for (const auto& [uid, pre_act] : pre_undo_acts) {
                    auto mit = state.markers.find(uid);
                    if (mit != state.markers.end())
                        mit->second.act =
                            map_act_across_restored_delete(pre_act, g.deleted_act.act_index, state.num_acts);
                }
                for (const auto& [uid, orig_act] : g.deleted_act.marker_acts) {
                    auto mit = state.markers.find(uid);
                    if (mit != state.markers.end() && orig_act < state.num_acts)
                        mit->second.act = orig_act;
                }
            }
            if (out_restore_blob && !g.deleted_act.resource_blob.empty())
                *out_restore_blob = g.deleted_act.resource_blob;
        }
        src.pop_back();
        if (dst.size() >= kMaxUndoPerPlayer)
            dst.erase(dst.begin());
        dst.push_back(std::move(g));
        record_applied(actor, client_op_id, is_undo ? kAppliedFlagFromUndo : kAppliedFlagFromRedo, target, target_extra,
                       out_applied);
        return true;
    }

    void record_applied(uint8_t actor, uint32_t client_op_id, uint8_t flags, const wire::adv_editor::OpData& op,
                        const OpExtra& extra, wire::adv_editor::OpApplied& out)
    {
        state.rev++;
        out.hdr = {state.draft_key, state.session_id};
        out.rev = state.rev;
        out.actor_id = actor;
        out.client_op_id = client_op_id;
        out.flags = flags;
        out.actor_undo_depth = undo_depth(actor);
        out.actor_redo_depth = redo_depth(actor);
        out.op = op;
        if (op_log.size() >= kMaxOpHistory) {
            op_log.erase(op_log.begin());
            if (!op_extra_log.empty())
                op_extra_log.erase(op_extra_log.begin());
        }
        op_log.push_back(out);
        op_extra_log.push_back(extra);
    }
};

// ---------------------------------------------------------------- Guest Reconciliation

struct GuestEditor {
    static constexpr size_t kMaxPendingOps = 512;

    DraftState state;
    LeaseTable leases;
    bool synced = false;
    uint8_t my_id = 0;
    uint8_t my_undo_depth = 0;
    uint8_t my_redo_depth = 0;
    size_t max_markers = wire::adv_editor::kMaxMarkers;
    std::map<uint32_t, wire::adv_editor::OpApplied> pending_ops;
    std::map<uint32_t, OpExtra> pending_op_extras;

    // Draft key adopted from host when host saves an unsaved draft or Save-As's a shared draft
    wire::Key3 adopted_draft_key;
    bool has_adopted_draft_key = false;

    // Last draft key synced while in Edit Mode, preserved across Play-Test resets (session_id == 0)
    // so a subsequent Save As by the host is still accepted on the guest.
    wire::Key3 last_synced_draft_key;
    bool has_last_synced_draft_key = false;

    // Chunked snapshot assembly buffer
    uint32_t snap_session_id = 0;
    uint32_t snap_rev = 0;
    uint8_t snap_num_acts = 1;
    uint8_t snap_cur_act = 0;
    wire::Key3 snap_draft_key;
    wire::Key3 snap_captain_key;
    uint8_t snap_total = 0;
    std::map<uint8_t, std::vector<wire::adv_editor::MarkerRec>> snap_chunks;
    std::map<uint8_t, std::vector<float>> snap_chunk_elevs;

    static bool is_empty_key(const wire::Key3& k) { return k.v[0] == 0 && k.v[1] == 0 && k.v[2] == 0; }

    wire::Key3 effective_draft_key(const wire::Key3& local_dk) const
    {
        return has_adopted_draft_key ? adopted_draft_key : local_dk;
    }

    // Whether the guest should accept a host message carrying `host_dk` given the guest's local `local_dk`.
    bool accepts_draft_key(const wire::Key3& host_dk, const wire::Key3& local_dk) const
    {
        if (host_dk == effective_draft_key(local_dk))
            return true;
        if (has_last_synced_draft_key &&
            (local_dk == last_synced_draft_key || effective_draft_key(local_dk) == last_synced_draft_key))
            return true;
        return is_empty_key(local_dk) || synced || has_adopted_draft_key;
    }

    void adopt_draft_key_if_needed(const wire::Key3& host_dk, const wire::Key3& local_dk)
    {
        if (!is_empty_key(host_dk) && host_dk != local_dk) {
            adopted_draft_key = host_dk;
            has_adopted_draft_key = true;
        } else if (host_dk == local_dk) {
            adopted_draft_key = {};
            has_adopted_draft_key = false;
        }
    }

    bool session_mismatch(const wire::adv_editor::DraftHeader& hdr) const
    {
        return synced && (hdr.session_id != state.session_id || hdr.draft_key != state.draft_key);
    }

    const wire::adv_editor::MarkerRec* find_marker(uint32_t uid) const
    {
        auto it = state.markers.find(uid);
        return it == state.markers.end() ? nullptr : &it->second;
    }

    void reset()
    {
        state.reset();
        leases.clear();
        synced = false;
        my_undo_depth = 0;
        my_redo_depth = 0;
        pending_ops.clear();
        pending_op_extras.clear();
        adopted_draft_key = {};
        has_adopted_draft_key = false;
        last_synced_draft_key = {};
        has_last_synced_draft_key = false;
        clear_snap();
    }

    // Handles a host session reset signal (session_id == 0 when host left edit mode, or a new session_id
    // after Save / Play-test re-entry). Clears synced state and adopts the new draft_key if applicable.
    // Returns true if accepted (caller should clear native bindings and re-send K_HELLO_SYNC when session_id != 0).
    bool on_session_reset(const wire::adv_editor::DraftHeader& hdr, const wire::Key3& local_dk)
    {
        if (!accepts_draft_key(hdr.draft_key, local_dk))
            return false;
        bool had_adopted = has_adopted_draft_key;
        wire::Key3 prev_adopted = adopted_draft_key;
        bool had_last_synced = has_last_synced_draft_key || synced;
        wire::Key3 prev_last_synced = synced ? state.draft_key : last_synced_draft_key;
        reset();
        if (had_last_synced) {
            last_synced_draft_key = prev_last_synced;
            has_last_synced_draft_key = true;
        }
        if (!is_empty_key(hdr.draft_key) && hdr.draft_key != local_dk) {
            adopted_draft_key = hdr.draft_key;
            has_adopted_draft_key = true;
        } else if (hdr.session_id == 0 && had_adopted && is_empty_key(hdr.draft_key)) {
            adopted_draft_key = prev_adopted;
            has_adopted_draft_key = true;
        }
        return true;
    }

    void clear_snap()
    {
        snap_session_id = 0;
        snap_rev = 0;
        snap_num_acts = 1;
        snap_cur_act = 0;
        snap_draft_key = {};
        snap_captain_key = {};
        snap_total = 0;
        snap_chunks.clear();
        snap_chunk_elevs.clear();
    }

    // Feeds one K_SNAPSHOT chunk. Returns true when all chunks for this snapshot have arrived and `state` is updated.
    bool on_snapshot_chunk(const wire::adv_editor::SnapshotChunk& c, const std::vector<float>* elevs = nullptr)
    {
        if (c.hdr.session_id == 0 || c.chunk_total == 0 || c.chunk_idx >= c.chunk_total)
            return false;
        if (snap_session_id != c.hdr.session_id || snap_rev != c.rev || snap_total != c.chunk_total) {
            clear_snap();
            snap_session_id = c.hdr.session_id;
            snap_rev = c.rev;
            snap_num_acts = c.num_acts;
            snap_cur_act = c.current_act;
            snap_draft_key = c.hdr.draft_key;
            snap_captain_key = c.captain_key;
            snap_total = c.chunk_total;
        }
        snap_chunks[c.chunk_idx] = c.markers;
        if (elevs && elevs->size() == c.markers.size())
            snap_chunk_elevs[c.chunk_idx] = *elevs;
        else
            snap_chunk_elevs.erase(c.chunk_idx);
        if (snap_chunks.size() < snap_total)
            return false;

        // Snapshot complete! If switching sessions, discard old leases, undo depths, and pending ops.
        bool session_changed = (state.session_id != snap_session_id);
        if (session_changed) {
            leases.clear();
            my_undo_depth = 0;
            my_redo_depth = 0;
            pending_ops.clear();
            pending_op_extras.clear();
        }
        state.draft_key = snap_draft_key;
        state.session_id = snap_session_id;
        state.rev = snap_rev;
        state.num_acts = snap_num_acts;
        state.current_act = snap_cur_act;
        state.captain_key = snap_captain_key;
        state.markers.clear();
        state.marker_elevations.clear();
        const size_t cap = std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers);
        for (const auto& [idx, vec] : snap_chunks) {
            auto eit = snap_chunk_elevs.find(idx);
            const bool has_e = (eit != snap_chunk_elevs.end() && eit->second.size() == vec.size());
            for (size_t i = 0; i < vec.size(); i++) {
                const auto& m = vec[i];
                if (m.uid != 0 && state.markers.size() < cap) {
                    state.markers[m.uid] = m;
                    if (has_e && valid_elevation(eit->second[i]))
                        state.marker_elevations[m.uid] = eit->second[i];
                }
            }
        }
        clear_snap();
        synced = true;
        last_synced_draft_key = state.draft_key;
        has_last_synced_draft_key = true;
        // Drop any pending ops already covered by the snapshot or from a different session
        for (auto it = pending_ops.begin(); it != pending_ops.end();) {
            if (it->first <= state.rev || it->second.hdr.session_id != state.session_id) {
                pending_op_extras.erase(it->first);
                it = pending_ops.erase(it);
            } else {
                ++it;
            }
        }
        return true;
    }

    // Buffers an incoming K_OP_APPLIED and drains all contiguous ready ops (`rev == state.rev + 1`) into `out_ready`.
    void on_op_applied(const wire::adv_editor::OpApplied& a, std::vector<wire::adv_editor::OpApplied>& out_ready,
                       const OpExtra* extra = nullptr, std::vector<OpExtra>* out_ready_extras = nullptr)
    {
        out_ready.clear();
        if (out_ready_extras)
            out_ready_extras->clear();
        if (!synced || a.hdr.session_id != state.session_id)
            return;
        if (a.rev <= state.rev)
            return;
        if (pending_ops.count(a.rev))
            return;
        if (pending_ops.size() >= kMaxPendingOps) {
            if (a.rev >= pending_ops.rbegin()->first)
                return;
            uint32_t drop_rev = pending_ops.rbegin()->first;
            pending_op_extras.erase(drop_rev);
            pending_ops.erase(std::prev(pending_ops.end()));
        }
        pending_ops[a.rev] = a;
        if (extra && (extra->has_elevation || extra->clone_src_uid != 0))
            pending_op_extras[a.rev] = *extra;
        while (true) {
            auto it = pending_ops.find(state.rev + 1);
            if (it == pending_ops.end())
                break;
            uint32_t cur_rev = it->first;
            wire::adv_editor::OpApplied cur = std::move(it->second);
            pending_ops.erase(it);
            OpExtra cur_ex;
            if (auto eit = pending_op_extras.find(cur_rev); eit != pending_op_extras.end()) {
                cur_ex = eit->second;
                pending_op_extras.erase(eit);
            }
            apply_concrete_op(state, cur.op, &cur_ex, std::max<size_t>(wire::adv_editor::kMaxMarkers, max_markers));
            state.rev = cur.rev;
            if (cur.actor_id == my_id) {
                my_undo_depth = cur.actor_undo_depth;
                my_redo_depth = cur.actor_redo_depth;
            }
            if (cur.op.kind == wire::adv_editor::OP_DELETE_MARKER)
                leases.force_clear(cur.op.uid);
            out_ready.push_back(std::move(cur));
            if (out_ready_extras)
                out_ready_extras->push_back(cur_ex);
        }
    }

    void on_lease(const wire::adv_editor::LeaseMsg& l, double now)
    {
        using namespace wire::adv_editor;
        if (!synced || l.hdr.session_id != state.session_id)
            return;
        if (l.action == LEASE_GRANT) {
            leases.force_grant(l.uid, l.owner_id, now, (double)l.ttl_ms / 1000.0);
        } else if (l.action == LEASE_DENY) {
            if (l.owner_id != kNoOwner && l.owner_id != my_id) {
                double ttl = l.ttl_ms > 0 ? (double)l.ttl_ms / 1000.0 : kLeaseTtlSec;
                leases.force_grant(l.uid, l.owner_id, now, ttl);
            }
        } else if (l.action == LEASE_RELEASE || l.action == LEASE_EXPIRED) {
            leases.force_clear(l.uid);
        }
    }

    // Handles K_OP_REJECT on the guest: records conflicting lease holder (if REJECT_LEASE_HELD) and writes
    // the authoritative MarkerRec to `out_snap_back` when `rej.uid` exists so the caller snaps it back.
    bool on_op_reject(const wire::adv_editor::OpReject& rej, double now,
                      wire::adv_editor::MarkerRec* out_snap_back = nullptr)
    {
        using namespace wire::adv_editor;
        if (!synced || rej.hdr.session_id != state.session_id)
            return false;
        if (rej.reason == REJECT_LEASE_HELD && rej.uid != 0 && rej.holder_id != kNoOwner && rej.holder_id != my_id)
            leases.force_grant(rej.uid, rej.holder_id, now, kLeaseTtlSec);
        if (rej.uid != 0) {
            if (const MarkerRec* m = find_marker(rej.uid)) {
                if (out_snap_back)
                    *out_snap_back = *m;
                return true;
            }
        }
        return false;
    }
};

// P2-08: Gate marker pool limit at UI placement/clone entry (CanPlaceClass EP1 0x00F3EB30 / CanCloneObject EP1 0x00F40D40)
// instead of returning nullptr from CreateMarker/CloneMarker (which dereferences 0x00000228 in FindMarkerObj 0x00F3D620).
// class_id == -2 (0xFFFFFFFE) places the Captain via 0x00F432C0 and does not consume a marker pool slot.
inline bool can_enter_marker_placement(bool hooks_active, int class_id, size_t occupied, size_t limit)
{
    if (!hooks_active || class_id == -2)
        return true;
    return occupied < limit;
}

inline bool can_enter_marker_clone(bool hooks_active, size_t occupied, size_t limit)
{
    if (!hooks_active)
        return true;
    return occupied < limit;
}

} // namespace adv_editor
