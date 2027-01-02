// Native unit tests for WP-AE Shared Adventure Editor (adv_editor_logic.h, wire/adv_editor.h, BUG-0863).
// Compiled with ASan + UBSan by `make unit-cpp`.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

#include "adv_editor_logic.h"
#include "adventure_logic.h"

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                            \
            g_fails++;                                                                                                 \
        }                                                                                                              \
    } while (0)

using namespace adv_editor;
using namespace wire::adv_editor;

static wire::Key3 mk_key(uint32_t a, uint32_t b = 0x2B978C46u, uint32_t c = 0x40626200u) { return {{a, b, c}}; }

static MarkerRec mk_marker(uint32_t uid, int32_t cid, float x, float y, float z, float scale = 1.f)
{
    MarkerRec m;
    m.uid = uid;
    m.class_id = cid;
    m.class_key = mk_key(0x1000u + (uint32_t)cid);
    m.act = 0;
    m.pos[0] = x;
    m.pos[1] = y;
    m.pos[2] = z;
    m.rot[0] = 0.f;
    m.rot[1] = 0.f;
    m.rot[2] = 0.f;
    m.rot[3] = 1.f;
    m.scale = scale;
    return m;
}

static OpData mk_create(int32_t cid, float x, float y, float z, float scale = 1.f)
{
    OpData o;
    o.kind = OP_CREATE_MARKER;
    o.uid = 0;
    o.class_id = cid;
    o.key = mk_key(0x2000u + (uint32_t)cid);
    o.act = 0;
    o.pos[0] = x;
    o.pos[1] = y;
    o.pos[2] = z;
    o.rot[3] = 1.f;
    o.scale = scale;
    return o;
}

static OpData mk_xform(uint32_t uid, float x, float y, float z, float scale = 1.f)
{
    OpData o;
    o.kind = OP_TRANSFORM_MARKER;
    o.uid = uid;
    o.pos[0] = x;
    o.pos[1] = y;
    o.pos[2] = z;
    o.rot[3] = 1.f;
    o.scale = scale;
    return o;
}

static void test_family_gating()
{
    std::vector<net::FamilyRev> old_peer = {{(uint8_t)net::Family::creature, 1, 4}};
    std::vector<net::FamilyRev> new_peer = {{(uint8_t)net::Family::creature, 1, 5}};
    CHECK(!peer_supports(old_peer, true));
    CHECK(!peer_supports(new_peer, false));
    CHECK(peer_supports(new_peer, true));
}

static void test_leases_conflict_and_expiry()
{
    LeaseTable lt;
    uint8_t holder = kNoOwner;

    // Actor 1 acquires uid 10 at t=100
    CHECK(lt.acquire_or_renew(10, 1, 100.0, kLeaseTtlSec, &holder));
    CHECK(holder == 1);
    CHECK(lt.holder_of(10, 102.0) == 1);
    CHECK(lt.can_edit(1, 10, 102.0));
    CHECK(!lt.can_edit(2, 10, 102.0));

    // Actor 2 is denied while actor 1's lease is active
    CHECK(!lt.acquire_or_renew(10, 2, 102.0, kLeaseTtlSec, &holder));
    CHECK(holder == 1);

    // Actor 1 renews at t=104 -> expires at 109
    CHECK(lt.acquire_or_renew(10, 1, 104.0, kLeaseTtlSec, &holder));
    CHECK(lt.holder_of(10, 108.5) == 1);

    // After 5 s of inactivity (t=109.1), lease expires automatically
    auto exp = lt.expire(109.1);
    CHECK(exp.size() == 1 && exp[0].uid == 10 && exp[0].owner == 1);
    CHECK(lt.holder_of(10, 109.1) == kNoOwner);
    CHECK(lt.can_edit(2, 10, 109.1));

    // Actor 2 acquires 10 and 11, then disconnects -> release_player frees both
    CHECK(lt.acquire_or_renew(10, 2, 110.0));
    CHECK(lt.acquire_or_renew(11, 2, 110.0));
    auto freed = lt.release_player(2);
    CHECK(freed.size() == 2);
    CHECK(lt.holder_of(10, 110.5) == kNoOwner && lt.holder_of(11, 110.5) == kNoOwner);
}

static void test_host_ops_and_per_player_undo_redo()
{
    HostEditor host;
    host.start_session(mk_key(0xABCDEF01u), 0x12345678u, 1, 0, mk_key(0x1111u), {});
    CHECK(host.active() && host.state.rev == 0 && host.state.markers.empty());

    OpApplied a;
    OpReject r;

    // 1. Host (actor 0) creates marker 1 at (10, 20, 30)
    CHECK(host.apply_op(0, 1, mk_create(0, 10.f, 20.f, 30.f, 1.5f), 1.0, a, r));
    uint32_t u1 = a.op.uid;
    CHECK(u1 == 1 && a.rev == 1 && host.undo_depth(0) == 1);
    CHECK(host.state.markers.size() == 1);
    CHECK(std::fabs(host.state.markers[u1].pos[0] - 10.f) < 1e-4f);

    // 2. Guest (actor 1) acquires lease on u1 and moves it to (40, 50, 60)
    CHECK(host.leases.acquire_or_renew(u1, 1, 2.0));
    // Host is blocked from moving u1 while guest holds the lease!
    CHECK(!host.apply_op(0, 2, mk_xform(u1, 99.f, 99.f, 99.f), 2.5, a, r));
    CHECK(r.reason == REJECT_LEASE_HELD && r.holder_id == 1);

    // Guest moves u1 -> succeeds
    CHECK(host.apply_op(1, 10, mk_xform(u1, 40.f, 50.f, 60.f, 2.0f), 2.5, a, r));
    CHECK(a.rev == 2 && a.actor_id == 1 && host.undo_depth(1) == 1);
    CHECK(std::fabs(host.state.markers[u1].pos[0] - 40.f) < 1e-4f);
    CHECK(std::fabs(host.state.markers[u1].scale - 2.0f) < 1e-4f);

    // 3. Host creates marker 2 at (1, 2, 3) concurrently
    CHECK(host.apply_op(0, 3, mk_create(1, 1.f, 2.f, 3.f, 1.0f), 3.0, a, r));
    uint32_t u2 = a.op.uid;
    CHECK(u2 == 2 && a.rev == 3 && host.undo_depth(0) == 2);

    // 4. Guest runs Undo -> ONLY u1 reverts to (10, 20, 30, scale 1.5); u2 is UNTOUCHED!
    OpData undo_op;
    undo_op.kind = OP_UNDO;
    CHECK(host.apply_op(1, 11, undo_op, 3.5, a, r));
    CHECK(a.rev == 4 && (a.flags & kAppliedFlagFromUndo) && a.op.kind == OP_TRANSFORM_MARKER);
    CHECK(host.undo_depth(1) == 0 && host.redo_depth(1) == 1);
    CHECK(std::fabs(host.state.markers[u1].pos[0] - 10.f) < 1e-4f);
    CHECK(std::fabs(host.state.markers[u1].scale - 1.5f) < 1e-4f);
    CHECK(host.state.markers.count(u2) == 1);

    // Second Undo by guest fails cleanly with REJECT_NOTHING_TO_UNDO
    CHECK(!host.apply_op(1, 12, undo_op, 3.6, a, r));
    CHECK(r.reason == REJECT_NOTHING_TO_UNDO);

    // 5. Guest Redoes -> u1 goes back to (40, 50, 60, scale 2.0)
    OpData redo_op;
    redo_op.kind = OP_REDO;
    CHECK(host.apply_op(1, 13, redo_op, 4.0, a, r));
    CHECK(a.rev == 5 && (a.flags & kAppliedFlagFromRedo) && host.undo_depth(1) == 1 && host.redo_depth(1) == 0);
    CHECK(std::fabs(host.state.markers[u1].pos[0] - 40.f) < 1e-4f);

    // 6. Lease expires after 5 s (t=10.0), host deletes u1, then host Undoes delete -> u1 restored!
    OpData del_op;
    del_op.kind = OP_DELETE_MARKER;
    del_op.uid = u1;
    CHECK(host.apply_op(0, 4, del_op, 10.0, a, r));
    CHECK(a.rev == 6 && host.state.markers.count(u1) == 0);

    CHECK(host.apply_op(0, 5, undo_op, 10.5, a, r));
    CHECK(a.rev == 7 && a.op.kind == OP_CREATE_MARKER && a.op.uid == u1);
    CHECK(host.state.markers.count(u1) == 1);
    CHECK(std::fabs(host.state.markers[u1].pos[0] - 40.f) < 1e-4f);

    // 7. Acts and captain asset + Undo
    OpData add_act;
    add_act.kind = OP_ADD_ACT;
    add_act.act = 1;
    CHECK(host.apply_op(0, 6, add_act, 11.0, a, r));
    CHECK(host.state.num_acts == 2);
    CHECK(host.apply_op(0, 7, undo_op, 11.5, a, r));
    CHECK(host.state.num_acts == 1);

    OpData set_cap;
    set_cap.kind = OP_SET_CAPTAIN;
    set_cap.key = mk_key(0x9999u);
    // BUG-1816 (GD-50): OP_SET_CAPTAIN is Editor-Leader only; Guest rejected, Leader succeeds & can Undo.
    CHECK(!host.apply_op(1, 14, set_cap, 12.0, a, r));
    CHECK(r.reason == REJECT_INVALID && host.state.captain_key == mk_key(0x1111u));
    CHECK(host.apply_op(0, 8, set_cap, 12.0, a, r));
    CHECK(host.state.captain_key == mk_key(0x9999u));
    CHECK(host.apply_op(0, 9, undo_op, 12.5, a, r));
    CHECK(host.state.captain_key == mk_key(0x1111u));
}

static void test_snapshot_chunking_and_guest_reconciliation()
{
    HostEditor host;
    std::vector<MarkerRec> initial;
    for (uint32_t i = 1; i <= 40; i++)
        initial.push_back(mk_marker(i, (int32_t)(i % 5), (float)i, (float)(i * 2), 0.f));
    host.start_session(mk_key(0xCAFEBABEu), 0x88776655u, 3, 1, mk_key(0x5555u), initial);

    auto chunks = host.build_snapshot_chunks();
    CHECK(chunks.size() == 3); // 16 + 16 + 8 = 40
    CHECK(chunks[0].markers.size() == 16 && chunks[1].markers.size() == 16 && chunks[2].markers.size() == 8);

    // Deliver snapshot chunks out of order (2, 0, 1) to late-joining guest
    GuestEditor guest;
    guest.my_id = 1;
    CHECK(!guest.on_snapshot_chunk(chunks[2]));
    CHECK(!guest.synced);
    CHECK(!guest.on_snapshot_chunk(chunks[0]));
    CHECK(!guest.synced);
    CHECK(guest.on_snapshot_chunk(chunks[1]));
    CHECK(guest.synced && guest.state.markers.size() == 40 && guest.state.num_acts == 3);
    CHECK(guest.state.captain_key == mk_key(0x5555u));

    // Host commits rev 1 and rev 2; deliver rev 2 BEFORE rev 1 to guest
    OpApplied a1, a2;
    OpReject r;
    CHECK(host.apply_op(0, 1, mk_xform(5, 100.f, 200.f, 300.f), 1.0, a1, r));
    CHECK(host.apply_op(1, 2, mk_create(2, 7.f, 8.f, 9.f), 2.0, a2, r));
    CHECK(a1.rev == 1 && a2.rev == 2);

    std::vector<OpApplied> ready;
    guest.on_op_applied(a2, ready);
    CHECK(ready.empty() && guest.state.rev == 0); // buffered waiting for rev 1

    guest.on_op_applied(a1, ready);
    CHECK(ready.size() == 2 && ready[0].rev == 1 && ready[1].rev == 2);
    CHECK(guest.state.rev == 2);
    CHECK(guest.state.markers.size() == 41);
    CHECK(std::fabs(guest.state.markers[5].pos[0] - 100.f) < 1e-4f);
    CHECK(guest.my_undo_depth == 1);

    // Delta catch-up via ops_since
    std::vector<OpApplied> delta;
    CHECK(host.ops_since(0, delta) && delta.size() == 2);
    CHECK(host.ops_since(1, delta) && delta.size() == 1 && delta[0].rev == 2);
    CHECK(host.ops_since(2, delta) && delta.empty());
    CHECK(!host.ops_since(99, delta));
}

template <class T> static bool roundtrip(const T& in, T& out)
{
    net::Writer w;
    in.write(w);
    net::Reader r(w.data.data(), w.size());
    return out.read(r);
}

static void test_wire_roundtrips_and_bounds()
{
    DraftHeader hdr{mk_key(0x11223344u), 0x55667788u};

    HelloSync hs{hdr, 42}, hs2;
    CHECK(roundtrip(hs, hs2) && hs2.last_rev == 42 && hs2.hdr.session_id == hdr.session_id);

    SnapshotChunk sc;
    sc.hdr = hdr;
    sc.rev = 7;
    sc.num_acts = 2;
    sc.current_act = 1;
    sc.captain_key = mk_key(0x99u);
    sc.chunk_idx = 0;
    sc.chunk_total = 1;
    sc.markers.push_back(mk_marker(1, 0, 1.f, 2.f, 3.f, 1.25f));
    SnapshotChunk sc2;
    CHECK(roundtrip(sc, sc2) && sc2.markers.size() == 1 && sc2.markers[0].uid == 1);

    OpReq req{hdr, 99, mk_create(3, 5.f, 6.f, 7.f, 2.f)}, req2;
    CHECK(roundtrip(req, req2) && req2.client_op_id == 99 && req2.op.kind == OP_CREATE_MARKER);

    OpApplied app{hdr, 12, 1, 99, kAppliedFlagFromUndo, 2, 1, mk_xform(1, 3.f, 4.f, 5.f)}, app2;
    CHECK(roundtrip(app, app2) && app2.rev == 12 && app2.flags == kAppliedFlagFromUndo);

    LeaseMsg lm{hdr, LEASE_GRANT, 7, 2, 5000}, lm2;
    CHECK(roundtrip(lm, lm2) && lm2.owner_id == 2 && lm2.ttl_ms == 5000);

    DragPreview dp;
    dp.hdr = hdr; dp.actor_id = 1; dp.uid = 7;
    dp.pos[0] = 1.f; dp.pos[1] = 2.f; dp.pos[2] = 3.f;
    dp.rot[3] = 1.f; dp.scale = 1.5f;
    DragPreview dp2;
    CHECK(roundtrip(dp, dp2) && dp2.uid == 7 && std::fabs(dp2.scale - 1.5f) < 1e-5f);

    OpReject rej{hdr, 55, REJECT_LEASE_HELD, 0, 7}, rej2;
    CHECK(roundtrip(rej, rej2) && rej2.reason == REJECT_LEASE_HELD);

    // Reject malformed payloads: NaN pos, raw OP_UNDO inside OpApplied, oversized scale, zero session
    DragPreview bad_nan = dp;
    bad_nan.pos[0] = std::numeric_limits<float>::quiet_NaN();
    DragPreview out_dp;
    CHECK(!roundtrip(bad_nan, out_dp));

    OpApplied bad_undo = app;
    bad_undo.op.kind = OP_UNDO;
    OpApplied out_app;
    CHECK(!roundtrip(bad_undo, out_app));

    DragPreview bad_scale = dp;
    bad_scale.scale = 99999.f;
    CHECK(!roundtrip(bad_scale, out_dp));

    LeaseMsg bad_ttl = lm;
    bad_ttl.ttl_ms = kMaxLeaseTtlMs + 1;
    LeaseMsg out_lm;
    CHECK(!roundtrip(bad_ttl, out_lm));

    // Truncated buffer must fail cleanly
    net::Writer w;
    sc.write(w);
    for (size_t cut = 0; cut < w.size(); cut++) {
        net::Reader r(w.data.data(), cut);
        SnapshotChunk tmp;
        CHECK(!tmp.read(r));
    }
}

static void test_session_reset_and_guest_resync()
{
    wire::Key3 unsaved_dk = {{0, 0, 0}};
    wire::Key3 saved_dk = mk_key(0xF63B6851u, 0x030BDEE3u, 0x408A0000u);
    wire::Key3 save_as_dk = mk_key(0x99887766u, 0x030BDEE3u, 0x408A0000u);
    wire::Key3 other_dk = mk_key(0xDEADBEEFu, 0x030BDEE3u, 0x408A0000u);

    HostEditor host;
    GuestEditor guest;
    guest.my_id = 1;

    // 1. Both start on unsaved draft {0,0,0}, session S1
    host.start_session(unsaved_dk, 0x11111111u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 5.f, 6.f, 7.f)});
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));
    CHECK(guest.synced && guest.state.session_id == 0x11111111u);

    // Guest makes an op and holds a lease on S1, plus buffers a future op rev=99
    OpApplied a1;
    OpReject r1;
    CHECK(host.apply_op(1, 1, mk_xform(1, 10.f, 11.f, 12.f), 1.0, a1, r1));
    std::vector<OpApplied> ready;
    guest.on_op_applied(a1, ready);
    CHECK(ready.size() == 1 && guest.my_undo_depth == 1 && guest.state.rev == 1);
    guest.on_lease(LeaseMsg{{unsaved_dk, 0x11111111u}, LEASE_GRANT, 1, 1, 5000}, 1.0);
    CHECK(guest.leases.holder_of(1, 2.0) == 1);

    // 2. Host saves unsaved draft -> draft_key changes to saved_dk and host mints S2
    host.start_session(saved_dk, 0x22222222u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 10.f, 11.f, 12.f)});
    DraftHeader save_rst{saved_dk, 0x22222222u};
    CHECK(guest.on_session_reset(save_rst, unsaved_dk));
    CHECK(!guest.synced && guest.state.session_id == 0 && guest.my_undo_depth == 0);
    CHECK(guest.leases.holder_of(1, 2.0) == kNoOwner);
    CHECK(guest.has_adopted_draft_key && guest.effective_draft_key(unsaved_dk) == saved_dk);

    // Guest resyncs from host's S2 snapshot even though guest's local draft_key is still {0,0,0}
    auto chunks2 = host.build_snapshot_chunks();
    CHECK(chunks2.size() == 1 && guest.accepts_draft_key(chunks2[0].hdr.draft_key, unsaved_dk));
    CHECK(guest.on_snapshot_chunk(chunks2[0]));
    guest.adopt_draft_key_if_needed(chunks2[0].hdr.draft_key, unsaved_dk);
    CHECK(guest.synced && guest.state.session_id == 0x22222222u && guest.state.draft_key == saved_dk);

    // Future ops on S2 apply cleanly instead of being dropped forever
    OpApplied a2;
    CHECK(host.apply_op(0, 2, mk_create(2, 20.f, 21.f, 22.f), 3.0, a2, r1));
    CHECK(!guest.session_mismatch(a2.hdr));
    guest.on_op_applied(a2, ready);
    CHECK(ready.size() == 1 && guest.state.markers.size() == 2 && guest.state.rev == 1);

    // 3. Host enters Play-test -> broadcasts reset with session_id == 0
    CHECK(guest.on_session_reset(DraftHeader{saved_dk, 0u}, unsaved_dk));
    CHECK(!guest.synced && guest.state.session_id == 0);
    CHECK(guest.effective_draft_key(unsaved_dk) == saved_dk);

    // Host returns from Play-test -> mints S3
    host.start_session(saved_dk, 0x33333333u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 10.f, 11.f, 12.f)});
    CHECK(guest.on_session_reset(DraftHeader{saved_dk, 0x33333333u}, unsaved_dk));
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));
    CHECK(guest.synced && guest.state.session_id == 0x33333333u);

    // 4. Defensive session mismatch detection if a reset packet was missed (host jumped to S4)
    host.start_session(save_as_dk, 0x44444444u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 10.f, 11.f, 12.f)});
    OpApplied a4;
    CHECK(host.apply_op(0, 3, mk_xform(1, 50.f, 51.f, 52.f), 5.0, a4, r1));
    CHECK(guest.session_mismatch(a4.hdr));
    CHECK(guest.on_session_reset(a4.hdr, unsaved_dk));
    CHECK(!guest.synced && guest.effective_draft_key(unsaved_dk) == save_as_dk);

    // Direct snapshot transition to S5 without prior reset also clears old leases and undo depth
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));
    guest.my_undo_depth = 3;
    guest.on_lease(LeaseMsg{{save_as_dk, 0x44444444u}, LEASE_GRANT, 1, 2, 5000}, 6.0);
    host.start_session(save_as_dk, 0x55555555u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 50.f, 51.f, 52.f)});
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));
    CHECK(guest.synced && guest.state.session_id == 0x55555555u);
    CHECK(guest.my_undo_depth == 0 && guest.leases.holder_of(1, 6.5) == kNoOwner);

    // 5. Isolation: an unsynced guest on a DIFFERENT saved adventure rejects host's unrelated draft_key
    GuestEditor other_guest;
    other_guest.my_id = 2;
    CHECK(!other_guest.accepts_draft_key(saved_dk, other_dk));
    CHECK(!other_guest.on_session_reset(DraftHeader{saved_dk, 0x66666666u}, other_dk));
    CHECK(!other_guest.has_adopted_draft_key);
}

static void test_drag_lease_release_on_commit_and_settle()
{
    DragLeaseTracker dlt;
    HostEditor host;
    host.start_session(mk_key(0x10u), 0x100u, 1, 0, mk_key(0x1u), {mk_marker(10, 0, 1.f, 2.f, 3.f)});

    // 1. Interactive drag acquires lease on uid 10; CommitHistory releases it immediately (no 5 s lockup!)
    CHECK(host.leases.acquire_or_renew(10, 1, 10.0));
    dlt.on_drag_acquire(10, 10.0);
    dlt.on_drag_touch(10, 10.1);
    CHECK(dlt.take_settled(10.5).empty()); // still dirty -> do not release mid-drag

    // CommitHistory flushes transform and calls take_all()
    dlt.on_transform_flushed(10, 10.2);
    auto rel = dlt.take_all();
    CHECK(rel.size() == 1 && rel[0] == 10 && dlt.empty());
    CHECK(host.leases.release(10, 1));
    // Another peer (actor 2) can edit immediately at t=10.21 instead of waiting until t=15.0
    CHECK(host.leases.can_edit(2, 10, 10.21));
    CHECK(host.leases.acquire_or_renew(10, 2, 10.21));

    // Remaining TTL helper for LEASE_DENY reports accurate remaining ms
    uint32_t rem = host.leases.remaining_ttl_ms(10, 12.21);
    CHECK(rem >= 2900 && rem <= 3100);
    CHECK(host.leases.remaining_ttl_ms(10, 20.0) == 0);

    // 2. Idle flush without CommitHistory: releases after kDragLeaseReleaseSettleSec (0.25 s) quiet period
    dlt.on_drag_acquire(20, 20.0);
    dlt.on_transform_flushed(20, 20.20);
    CHECK(dlt.take_settled(20.40).empty()); // only 0.20 s since flush
    // Resuming drag before settle keeps lease active
    dlt.on_drag_touch(20, 20.40);
    CHECK(dlt.take_settled(21.0).empty());
    // Final flush -> quiet >= 0.25 s -> released!
    dlt.on_transform_flushed(20, 21.10);
    auto settled = dlt.take_settled(21.36);
    CHECK(settled.size() == 1 && settled[0] == 20 && dlt.empty());

    // 3. forget() drops denied/deleted marker without scheduling a release
    dlt.on_drag_acquire(30, 30.0);
    dlt.forget(30);
    CHECK(dlt.empty() && dlt.take_all().empty());
}

static void test_lease_deny_and_op_reject_snapback()
{
    wire::Key3 dk = mk_key(0x42u);
    uint32_t sid = 0x77777777u;
    HostEditor host;
    host.start_session(dk, sid, 1, 0, mk_key(0x1u), {mk_marker(7, 0, 10.f, 20.f, 30.f, 1.5f)});

    GuestEditor guest;
    guest.my_id = 1;
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));

    // 1. Host denies guest's lease request because host (owner 0) holds marker 7 with 3.2 s left
    LeaseMsg deny{{dk, sid}, LEASE_DENY, 7, 0, 3200};
    guest.on_lease(deny, 10.0);
    CHECK(guest.leases.holder_of(7, 10.5) == 0);
    CHECK(!guest.leases.can_edit(1, 7, 10.5));
    // Expires after 3.2 s (at t=13.3)
    CHECK(guest.leases.holder_of(7, 13.3) == kNoOwner);
    // Authoritative marker is available to snap back the guest's diverged local transform
    const MarkerRec* auth = guest.find_marker(7);
    CHECK(auth != nullptr && std::fabs(auth->pos[0] - 10.f) < 1e-4f && std::fabs(auth->pos[1] - 20.f) < 1e-4f &&
          std::fabs(auth->pos[2] - 30.f) < 1e-4f && std::fabs(auth->scale - 1.5f) < 1e-4f);

    // 2. LEASE_DENY with ttl_ms == 0 (0.8.0 host compat) falls back to kLeaseTtlSec (5.0 s)
    LeaseMsg deny_zero_ttl{{dk, sid}, LEASE_DENY, 7, 2, 0};
    guest.on_lease(deny_zero_ttl, 20.0);
    CHECK(guest.leases.holder_of(7, 24.5) == 2);
    CHECK(guest.leases.holder_of(7, 25.1) == kNoOwner);

    // 3. K_OP_REJECT for OP_TRANSFORM_MARKER with REJECT_LEASE_HELD records holder AND yields authoritative snap-back
    OpReject rej_lease{{dk, sid}, 55, REJECT_LEASE_HELD, 0, 7};
    MarkerRec snap;
    CHECK(guest.on_op_reject(rej_lease, 30.0, &snap));
    CHECK(guest.leases.holder_of(7, 31.0) == 0);
    CHECK(!guest.leases.can_edit(1, 7, 31.0));
    CHECK(snap.uid == 7 && std::fabs(snap.pos[0] - 10.f) < 1e-4f && std::fabs(snap.scale - 1.5f) < 1e-4f);

    // 4. K_OP_REJECT with REJECT_INVALID still snaps back authoritative transform without fabricating a lease
    guest.leases.force_clear(7);
    OpReject rej_inv{{dk, sid}, 56, REJECT_INVALID, kNoOwner, 7};
    MarkerRec snap2;
    CHECK(guest.on_op_reject(rej_inv, 31.0, &snap2));
    CHECK(guest.leases.holder_of(7, 31.0) == kNoOwner);
    CHECK(snap2.uid == 7 && std::fabs(snap2.pos[2] - 30.f) < 1e-4f);

    // 5. K_OP_REJECT for unknown uid returns false (nothing to snap back)
    OpReject rej_missing{{dk, sid}, 57, REJECT_NOT_FOUND, kNoOwner, 999};
    CHECK(!guest.on_op_reject(rej_missing, 31.0, &snap2));
}

static void test_undo_router_mixed_synced_and_native()
{
    UndoRouter ur;

    // Empty state: falls through to native when shared depth is 0
    CHECK(ur.peek_undo(0, false) == UndoRoute::None);
    CHECK(ur.peek_undo(0, true) == UndoRoute::Native);
    CHECK(ur.peek_redo(0, true) == UndoRoute::Native);

    // Mixed edit sequence: Synced(marker) -> Native(terrain) -> Synced(drag) -> Native(goal)
    ur.mark_synced_gesture();
    CHECK(ur.on_commit_history() == UndoRoute::Synced);
    CHECK(ur.on_commit_history() == UndoRoute::Native);
    ur.mark_synced_gesture();
    CHECK(ur.on_commit_history() == UndoRoute::Synced);
    CHECK(ur.on_commit_history() == UndoRoute::Native);

    uint8_t shared_ud = 2, shared_rd = 0;

    // Undo #1: top is Native (goal) -> routes to Native
    CHECK(ur.peek_undo(shared_ud, true) == UndoRoute::Native);
    ur.consume_undo(UndoRoute::Native);

    // Undo #2: top is Synced (drag) -> routes to Synced
    CHECK(ur.peek_undo(shared_ud, true) == UndoRoute::Synced);
    ur.consume_undo(UndoRoute::Synced);
    shared_ud--;
    shared_rd++;

    // Undo #3: top is Native (terrain) -> routes to Native
    CHECK(ur.peek_undo(shared_ud, true) == UndoRoute::Native);
    ur.consume_undo(UndoRoute::Native);

    // Undo #4: top is Synced (marker) -> routes to Synced
    CHECK(ur.peek_undo(shared_ud, true) == UndoRoute::Synced);
    ur.consume_undo(UndoRoute::Synced);
    shared_ud--;
    shared_rd++;

    // Undo #5: both exhausted -> None
    CHECK(ur.peek_undo(shared_ud, false) == UndoRoute::None);

    // Redo sequence unwinds in exact reverse: Synced -> Native -> Synced -> Native
    CHECK(ur.peek_redo(shared_rd, true) == UndoRoute::Synced);
    ur.consume_redo(UndoRoute::Synced);
    shared_ud++;
    shared_rd--;

    CHECK(ur.peek_redo(shared_rd, true) == UndoRoute::Native);
    ur.consume_redo(UndoRoute::Native);

    CHECK(ur.peek_redo(shared_rd, true) == UndoRoute::Synced);
    ur.consume_redo(UndoRoute::Synced);
    shared_ud++;
    shared_rd--;

    CHECK(ur.peek_redo(shared_rd, true) == UndoRoute::Native);
    ur.consume_redo(UndoRoute::Native);
    CHECK(ur.peek_redo(shared_rd, false) == UndoRoute::None);

    // Rollback on rejected guest OP_UNDO / OP_REDO
    ur.mark_synced_gesture();
    ur.on_commit_history();
    shared_ud++;
    CHECK(ur.peek_undo(shared_ud, true) == UndoRoute::Synced);
    ur.consume_undo(UndoRoute::Synced);
    ur.rollback_undo();
    CHECK(ur.peek_undo(shared_ud, true) == UndoRoute::Synced);

    // Console synced op does NOT poison a following native CommitHistory
    ur.clear();
    ur.on_synced_op_committed_directly();
    CHECK(ur.on_commit_history() == UndoRoute::Native);
    CHECK(ur.peek_undo(1, true) == UndoRoute::Native);

    // Stale Synced entry (e.g. shared op already undone via console or rejected) falls through to Native underneath
    ur.clear();
    CHECK(ur.on_commit_history() == UndoRoute::Native);
    ur.mark_synced_gesture();
    CHECK(ur.on_commit_history() == UndoRoute::Synced);
    CHECK(ur.peek_undo(0, true) == UndoRoute::Native);
    ur.consume_undo(UndoRoute::Native);
    CHECK(ur.undo_stack.empty() && ur.redo_stack.size() == 1 && ur.redo_stack.back() == UndoRoute::Native);

    // EARLY-01: After synced-only edits, exhausted undo/redo must NOT fall back to Native even if native_can_undo is true
    ur.clear();
    ur.mark_synced_gesture();
    CHECK(ur.on_commit_history() == UndoRoute::Synced);
    CHECK(ur.peek_undo(1, true) == UndoRoute::Synced);
    ur.consume_undo(UndoRoute::Synced);
    CHECK(ur.peek_undo(0, true) == UndoRoute::None);
    CHECK(ur.peek_redo(1, true) == UndoRoute::Synced);
    ur.consume_redo(UndoRoute::Synced);
    CHECK(ur.peek_redo(0, true) == UndoRoute::None);

    // EARLY-01: In-flight pending synced gesture with shared_undo_depth == 0 does not fall back to Native
    ur.clear();
    ur.mark_synced_gesture();
    CHECK(ur.peek_undo(0, true) == UndoRoute::None);
}

static void test_playtest_then_save_as_accepts_new_draft_key()
{
    // EARLY-18: Both host and guest synced on saved draft A; host enters Play-Test (sid=0),
    // then Save As -> draft B. Guest with local_dk == A must still accept B.
    wire::Key3 draft_a = mk_key(0xAAAA1111u, 0x030BDEE3u, 0x408A0000u);
    wire::Key3 draft_b = mk_key(0xBBBB2222u, 0x030BDEE3u, 0x408A0000u);
    wire::Key3 unrelated_c = mk_key(0xCCCC3333u, 0x030BDEE3u, 0x408A0000u);

    HostEditor host;
    GuestEditor guest;
    guest.my_id = 1;

    host.start_session(draft_a, 0x10101010u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 1.f, 2.f, 3.f)});
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));
    CHECK(guest.synced && !guest.has_adopted_draft_key);

    // Host enters Play-Test -> session_id == 0 with same draft_key A
    CHECK(guest.on_session_reset(DraftHeader{draft_a, 0u}, draft_a));
    CHECK(!guest.synced && !guest.has_adopted_draft_key && guest.has_last_synced_draft_key);

    // If guest switched to a completely different local adventure C while unsynced, isolation holds
    CHECK(!guest.accepts_draft_key(draft_b, unrelated_c));

    // Host returns from Play-Test and immediately does Save As -> draft_b
    host.start_session(draft_b, 0x20202020u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 1.f, 2.f, 3.f)});
    CHECK(guest.accepts_draft_key(draft_b, draft_a));
    CHECK(guest.on_session_reset(DraftHeader{draft_b, 0x20202020u}, draft_a));
    CHECK(guest.has_adopted_draft_key && guest.effective_draft_key(draft_a) == draft_b);
    for (const auto& c : host.build_snapshot_chunks())
        CHECK(guest.on_snapshot_chunk(c));
    CHECK(guest.synced && guest.state.draft_key == draft_b && guest.state.session_id == 0x20202020u);
}

static void test_editor_leader_election_and_guest_to_guest()
{
    // BUG-1653: Guest 1 <-> Guest 2 shared Adventure Editor when Host is outside Edit Mode
    adventure::PeerElection ed_el;
    wire::Key3 dk = mk_key(0xED1234u, 0x030BDEE3u, 0x408A0000u);

    CHECK(ed_el.join(2, dk) == 2);
    CHECK(ed_el.join(1, dk) == 1);
    CHECK(ed_el.leader_of(dk) == 1);

    // Guest 1 runs HostEditor as leader, Guest 2 runs GuestEditor as follower
    HostEditor g1_leader;
    GuestEditor g2_follower;
    g2_follower.my_id = 2;

    g1_leader.start_session(dk, 0xA1A1A1A1u, 1, 0, mk_key(0x100u), {mk_marker(1, 0, 0.f, 0.f, 0.f)});
    for (const auto& c : g1_leader.build_snapshot_chunks())
        CHECK(g2_follower.on_snapshot_chunk(c));
    CHECK(g2_follower.synced && g2_follower.state.markers.size() == 1);

    // Guest 1 creates a marker (actor=1), Guest 2 creates a marker (actor=2), each undoes only their own op
    OpApplied a1, a2, a3;
    OpReject rej;
    CHECK(g1_leader.apply_op(1, 0, mk_create(1, 10.f, 0.f, 0.f), 1.0, a1, rej));
    CHECK(g1_leader.apply_op(2, 11, mk_create(2, 20.f, 0.f, 0.f), 1.5, a2, rej));
    std::vector<OpApplied> ready;
    g2_follower.on_op_applied(a1, ready);
    g2_follower.on_op_applied(a2, ready);
    CHECK(g2_follower.state.markers.size() == 3);
    CHECK(g1_leader.undo_depth(1) == 1 && g1_leader.undo_depth(2) == 1);

    OpData undo_op;
    undo_op.kind = OP_UNDO;
    CHECK(g1_leader.apply_op(1, 0, undo_op, 2.0, a3, rej));
    CHECK(a3.op.kind == OP_DELETE_MARKER && a3.op.uid == a1.op.uid);
    CHECK(g1_leader.state.markers.count(a2.op.uid) == 1);

    // Guest 1 leaves -> Guest 2 deterministically takes over as leader; Host joining takes over peer 0
    CHECK(ed_el.leave(1));
    CHECK(ed_el.leader_of(dk) == 2);
    CHECK(ed_el.join(0, dk) == 0);
    CHECK(ed_el.leader_of(dk) == 0);
}

static void test_editor_ext_blob_sync_and_wire()
{
    // BUG-1671: Full 14-subsystem editor blob chunking, CRC32 integrity, out-of-order reassembly, & Test Play wire
    using namespace adv_editor_ext;
    wire::Key3 dk = mk_key(0x55667788u, 0x030BDEE3u, 0x408A0000u);

    // EdPresence, EdLeader, TestPlayMsg roundtrips
    {
        EdPresence p{dk, 1};
        net::Writer w;
        p.write(w);
        net::Reader r(w.data.data(), w.data.size());
        EdPresence out;
        CHECK(out.read(r) && out.draft_key == dk && out.active == 1);
    }
    {
        EdLeader l{dk, 1, 2};
        net::Writer w;
        l.write(w);
        net::Reader r(w.data.data(), w.data.size());
        EdLeader out;
        CHECK(out.read(r) && out.draft_key == dk && out.leader_id == 1 && out.active_count == 2);
    }
    {
        TestPlayMsg tp{dk, 0x9999u, 1};
        net::Writer w;
        tp.write(w);
        net::Reader r(w.data.data(), w.data.size());
        TestPlayMsg out;
        CHECK(out.read(r) && out.draft_key == dk && out.session_id == 0x9999u && out.entering_play == 1);
    }

    // Multi-chunk BLOB_RESOURCE reassembly out of order + wire roundtrip per chunk
    std::vector<uint8_t> payload(3100);
    for (size_t i = 0; i < payload.size(); i++)
        payload[i] = (uint8_t)((i * 73u + 19u) & 0xFFu);

    auto chunks = split_blob(dk, 0x1111u, 1u, BLOB_RESOURCE, 0, payload);
    CHECK(chunks.size() == 4); // ceil(3100 / 960) = 4

    BlobAssembler asm1;
    std::vector<uint8_t> out_blob;
    // Deliver chunks out of order: 2, 0, 3, 1 via wire encode/decode
    int order[4] = {2, 0, 3, 1};
    for (int k = 0; k < 4; k++) {
        net::Writer w;
        chunks[order[k]].write(w);
        CHECK(w.data.size() + 36 <= 1200); // fits inside UDP MTU
        net::Reader r(w.data.data(), w.data.size());
        BlobChunk decoded;
        CHECK(decoded.read(r));
        bool done = asm1.push(decoded, out_blob);
        CHECK(done == (k == 3));
    }
    CHECK(out_blob == payload);

    // Corrupted CRC32 rejected cleanly
    auto tf_chunks = split_blob(dk, 0x1111u, 2u, BLOB_TERRAFORM, 1, payload);
    tf_chunks[1].data[10] ^= 0xFFu;
    bool ok_corrupt = false;
    for (const auto& c : tf_chunks)
        ok_corrupt = asm1.push(c, out_blob);
    CHECK(!ok_corrupt && out_blob.empty());

    // Newer blob_id preempts stale partial older blob_id; older blob_id ignored
    auto b3 = split_blob(dk, 0x1111u, 3u, BLOB_RESOURCE, 0, payload);
    auto b4 = split_blob(dk, 0x1111u, 4u, BLOB_RESOURCE, 0, payload);
    CHECK(!asm1.push(b3[0], out_blob)); // partial blob 3
    CHECK(!asm1.push(b4[0], out_blob)); // blob 4 preempts blob 3
    CHECK(!asm1.push(b3[1], out_blob)); // stale blob 3 chunk ignored
    for (size_t i = 1; i < b4.size(); i++) {
        bool done = asm1.push(b4[i], out_blob);
        CHECK(done == (i + 1 == b4.size()));
    }
    CHECK(out_blob == payload);

    // Oversized (> 2 MiB) refused by split_blob
    std::vector<uint8_t> huge(kMaxBlobBytes + 1, 0xAAu);
    CHECK(split_blob(dk, 0x1111u, 5u, BLOB_RESOURCE, 0, huge).empty());
}

static void test_multi_blob_assembler_echo_and_hardening()
{
    using namespace adv_editor_ext;
    wire::Key3 dk = mk_key(0x55443322u, 0x366A930Du, 0x408A0000u);

    // 1. Concurrent 3-4p interleaved streams across (sender_slot, blob_kind) never corrupt each other (BUG-1697)
    auto make_blob = [](size_t len, uint8_t seed) {
        std::vector<uint8_t> v(len);
        for (size_t i = 0; i < len; i++)
            v[i] = (uint8_t)((i * 37u + seed) & 0xFFu);
        return v;
    };
    auto p1_res = make_blob(2500, 0x11u);
    auto p1_tf = make_blob(2100, 0x22u);
    auto p2_res = make_blob(2600, 0x33u);
    auto p3_tf = make_blob(2200, 0x44u);

    auto c1_res = split_blob(dk, 0x7777u, 1u, BLOB_RESOURCE, 1, p1_res);
    auto c1_tf = split_blob(dk, 0x7777u, 1u, BLOB_TERRAFORM, 1, p1_tf);
    auto c2_res = split_blob(dk, 0x7777u, 1u, BLOB_RESOURCE, 2, p2_res);
    auto c3_tf = split_blob(dk, 0x7777u, 1u, BLOB_TERRAFORM, 3, p3_tf);
    CHECK(c1_res.size() == 3 && c1_tf.size() == 3 && c2_res.size() == 3 && c3_tf.size() == 3);

    MultiBlobAssembler ma;
    std::vector<uint8_t> out;
    // Interleave chunk 0 from all 4 streams
    CHECK(!ma.push(1, c1_res[0], out));
    CHECK(!ma.push(1, c1_tf[0], out));
    CHECK(!ma.push(2, c2_res[0], out));
    CHECK(!ma.push(3, c3_tf[0], out));
    CHECK(ma.active_streams() == 4);

    // Interleave chunk 2 (out of order) from all 4 streams
    CHECK(!ma.push(2, c2_res[2], out));
    CHECK(!ma.push(3, c3_tf[2], out));
    CHECK(!ma.push(1, c1_res[2], out));
    CHECK(!ma.push(1, c1_tf[2], out));
    CHECK(ma.active_streams() == 4);

    // Finish each stream in different order and verify exact bytes
    CHECK(ma.push(1, c1_tf[1], out) && out == p1_tf);
    CHECK(ma.active_streams() == 3);
    CHECK(ma.push(2, c2_res[1], out) && out == p2_res);
    CHECK(ma.active_streams() == 2);
    CHECK(ma.push(3, c3_tf[1], out) && out == p3_tf);
    CHECK(ma.active_streams() == 1);
    CHECK(ma.push(1, c1_res[1], out) && out == p1_res);
    CHECK(ma.active_streams() == 0);

    // 2. Replaying already-completed blob_id 1 is rejected (BUG-1740); fresh blob_id 2 works and erase_sender/clear clean up
    CHECK(!ma.push(1, c1_res[0], out));
    CHECK(ma.active_streams() == 0);
    auto c1_res2 = split_blob(dk, 0x7777u, 2u, BLOB_RESOURCE, 1, p1_res);
    auto c2_res2 = split_blob(dk, 0x7777u, 2u, BLOB_RESOURCE, 2, p2_res);
    auto c3_tf2 = split_blob(dk, 0x7777u, 2u, BLOB_TERRAFORM, 3, p3_tf);
    CHECK(!ma.push(1, c1_res2[0], out));
    CHECK(!ma.push(2, c2_res2[0], out));
    CHECK(!ma.push(3, c3_tf2[0], out));
    CHECK(ma.active_streams() == 3);
    ma.erase_sender(2);
    CHECK(ma.active_streams() == 2);
    ma.clear();
    CHECK(ma.active_streams() == 0);

    // 3. Bounded LRU eviction when more than kMaxStreams (16) streams arrive
    auto small_blob = make_blob(1500, 0x55u); // 2 chunks
    for (uint8_t s = 0; s < 18; s++) {
        auto cs = split_blob(dk, 0x7777u, 10u + s, BLOB_RESOURCE, s, small_blob);
        CHECK(cs.size() == 2);
        CHECK(!ma.push(s, cs[0], out));
    }
    CHECK(ma.active_streams() == MultiBlobAssembler::kMaxStreams);
    // Stream 0 and 1 were evicted (oldest), so pushing chunk 1 for sender 0 only starts an incomplete stream
    auto s0 = split_blob(dk, 0x7777u, 10u, BLOB_RESOURCE, 0, small_blob);
    CHECK(!ma.push(0, s0[1], out));
    // Stream 17 (newest) is still intact and completes on chunk 1
    auto s17 = split_blob(dk, 0x7777u, 27u, BLOB_RESOURCE, 17, small_blob);
    CHECK(ma.push(17, s17[1], out) && out == small_blob);

    // Malformed chunk cannot create a stream or evict active streams
    size_t before_bad = ma.active_streams();
    BlobChunk bad = s17[0];
    bad.blob_kind = 99;
    CHECK(!ma.push(200, bad, out));
    CHECK(ma.active_streams() == before_bad);

    // 4. Elected Guest leader relay target exclusion & origin actor self-echo check (BUG-1697)
    auto targets_3p = adventure::guest_leader_relay_targets({0, 1, 2}, 1, 2);
    CHECK(targets_3p.empty());
    auto targets_4p = adventure::guest_leader_relay_targets({0, 1, 2, 3}, 1, 2);
    CHECK(targets_4p.size() == 1 && targets_4p[0] == 3);
    CHECK(adventure::is_self_echo(2, c2_res[0].actor_id));
    CHECK(!adventure::is_self_echo(3, c2_res[0].actor_id));

    // 5. Act clamping before RebuildScene & cScenarioResource header validation before ClearScene (BUG-1696)
    CHECK(clamp_editor_act(-3, 3) == 0);
    CHECK(clamp_editor_act(0, 3) == 0);
    CHECK(clamp_editor_act(2, 3) == 2);
    CHECK(clamp_editor_act(5, 3) == 2);
    CHECK(clamp_editor_act(4, 0) == 0);
    CHECK(clamp_editor_act(9, 20, kMaxActs) == (int)kMaxActs - 1);

    uint8_t good_hdr[12] = {0xF9, 0xD4, 0x23, 0xB5, 0x11, 0x00, 0x00, 0x00, 0, 0, 0, 0};
    CHECK(valid_scenario_resource_header(good_hdr, sizeof(good_hdr)));
    uint8_t min_ver_hdr[8] = {0xF9, 0xD4, 0x23, 0xB5, 0x03, 0x00, 0x00, 0x00};
    CHECK(valid_scenario_resource_header(min_ver_hdr, sizeof(min_ver_hdr)));
    uint8_t bad_ver_hdr[8] = {0xF9, 0xD4, 0x23, 0xB5, 0x02, 0x00, 0x00, 0x00};
    CHECK(!valid_scenario_resource_header(bad_ver_hdr, sizeof(bad_ver_hdr)));
    uint8_t bad_magic[8] = {0xDE, 0xAD, 0xBE, 0xEF, 0x11, 0x00, 0x00, 0x00};
    CHECK(!valid_scenario_resource_header(bad_magic, sizeof(bad_magic)));
    CHECK(!valid_scenario_resource_header(good_hdr, 7));
    CHECK(!valid_scenario_resource_header(nullptr, 12));
}

static void test_v0873_bug1739_1740_editor_hardening()
{
    using namespace adv_editor_ext;
    wire::Key3 unsaved = mk_key(0xED000001u, 0u, 0u);
    wire::Key3 saved = mk_key(0x778899AAu, 0x366A930Du, 0x408A0000u);

    // 1. BUG-1739: UndoRouter::on_native_commit routes Ctrl+Z to Native terraform stroke even after synced marker edits
    {
        UndoRouter ur;
        ur.mark_synced_gesture();
        CHECK(ur.on_commit_history() == UndoRoute::Synced);
        ur.on_native_commit(); // h_TerraformCommitHistory
        CHECK(ur.peek_undo(/*shared_undo_depth=*/1, /*native_can_undo=*/true) == UndoRoute::Native);
        // Even with shared_undo_depth == 0, terraform stroke stays undoable
        CHECK(ur.peek_undo(/*shared_undo_depth=*/0, /*native_can_undo=*/true) == UndoRoute::Native);
        ur.consume_undo(UndoRoute::Native);
        CHECK(ur.peek_undo(/*shared_undo_depth=*/1, /*native_can_undo=*/true) == UndoRoute::Synced);
        CHECK(ur.peek_redo(/*shared_redo_depth=*/0, /*native_can_redo=*/true) == UndoRoute::Native);
    }

    // 2. BUG-1739: PeerElection::migrate_group moves all peers atomically on Host Save / Save-As
    {
        adventure::PeerElection el;
        el.join(0, unsaved);
        el.join(1, unsaved);
        el.join(2, unsaved);
        CHECK(el.leader_of(unsaved) == 0);
        CHECK(el.migrate_group(unsaved, saved));
        CHECK(el.leader_of(unsaved) == adventure::kNoLeader);
        CHECK(el.members_of(unsaved).empty());
        CHECK(el.leader_of(saved) == 0);
        CHECK(el.has_member(saved, 0) && el.has_member(saved, 1) && el.has_member(saved, 2));
        wire::Key3 g1k;
        CHECK(el.group_of(1, g1k) && g1k == saved);
    }

    // 3. BUG-1740: GuestEditor::pending_ops capped at 512 and snapshot skips uid==0 / caps at kMaxMarkers
    {
        GuestEditor ge;
        ge.my_id = 1;
        SnapshotChunk sc;
        sc.hdr = {saved, 100u};
        sc.rev = 1;
        sc.num_acts = 1;
        sc.chunk_idx = 0;
        sc.chunk_total = 1;
        MarkerRec zero_m;
        zero_m.uid = 0;
        zero_m.class_id = 1;
        MarkerRec good_m;
        good_m.uid = 7;
        good_m.class_id = 1;
        sc.markers = {zero_m, good_m};
        CHECK(ge.on_snapshot_chunk(sc));
        CHECK(ge.state.markers.size() == 1 && ge.state.markers.count(7) == 1 && ge.state.markers.count(0) == 0);

        std::vector<OpApplied> ready;
        for (uint32_t rev = 3; rev <= GuestEditor::kMaxPendingOps + 30; rev++) {
            OpApplied a;
            a.hdr = {saved, 100u};
            a.rev = rev;
            a.actor_id = 0;
            a.op.kind = OP_SET_CAPTAIN;
            a.op.key = mk_key(rev, 1, 2);
            ge.on_op_applied(a, ready);
            CHECK(ready.empty());
        }
        CHECK(ge.pending_ops.size() == GuestEditor::kMaxPendingOps);
        // Contiguous rev=2 arrives -> evicts highest (514) and drains 2..513 (512 ops) cleanly
        OpApplied a2;
        a2.hdr = {saved, 100u};
        a2.rev = 2;
        a2.actor_id = 0;
        a2.op.kind = OP_SET_CAPTAIN;
        a2.op.key = mk_key(2, 1, 2);
        ge.on_op_applied(a2, ready);
        CHECK(ready.size() == GuestEditor::kMaxPendingOps);
        CHECK(ge.pending_ops.empty());
    }

    // 4. BUG-1740: BlobAssembler rejects cumulative bytes > expected_bytes & MultiBlobAssembler rejects stale single-chunk replay
    {
        BlobAssembler ba;
        std::vector<uint8_t> out;
        BlobChunk c0;
        c0.draft_key = saved;
        c0.session_id = 1;
        c0.blob_id = 1;
        c0.blob_kind = BLOB_TERRAFORM;
        c0.chunk_idx = 0;
        c0.chunk_total = 2;
        c0.total_bytes = 100;
        c0.crc32 = 0x12345678u;
        c0.data.assign(80, 0x11u);
        CHECK(!ba.push(c0, out));
        BlobChunk c1 = c0;
        c1.chunk_idx = 1;
        c1.data.assign(50, 0x22u); // 80 + 50 = 130 > expected_bytes (100)
        CHECK(!ba.push(c1, out));
        CHECK(ba.chunks.size() == 1);

        // Single-chunk stale blob replay rejected after newer blob completed
        MultiBlobAssembler ma;
        std::vector<uint8_t> old_b(64, 0xAAu), new_b(64, 0xBBu);
        auto old_chunks = split_blob(saved, 1u, 5u, BLOB_TERRAFORM, 1, old_b);
        auto new_chunks = split_blob(saved, 1u, 6u, BLOB_TERRAFORM, 1, new_b);
        CHECK(old_chunks.size() == 1 && new_chunks.size() == 1);
        CHECK(ma.push(1, new_chunks[0], out) && out == new_b);
        CHECK(!ma.push(1, old_chunks[0], out)); // delayed lower blob_id must be dropped
        CHECK(!ma.push(1, new_chunks[0], out)); // duplicate same blob_id must be dropped
        // After erase_sender (peer reconnect), blob_id 1 is accepted again
        ma.erase_sender(1);
        auto fresh_chunks = split_blob(saved, 2u, 1u, BLOB_TERRAFORM, 1, old_b);
        CHECK(ma.push(1, fresh_chunks[0], out) && out == old_b);
    }

    // 5. BUG-1740: PacedBlobQueue paces per-peer sends and supersedes stale queued chunks of the same blob_kind
    {
        PacedBlobQueue q;
        std::vector<uint8_t> tf1(3000, 0x11u), tf2(2000, 0x22u), res1(2000, 0x33u);
        auto c_tf1 = split_blob(saved, 1u, 1u, BLOB_TERRAFORM, 0, tf1); // 4 chunks
        auto c_res1 = split_blob(saved, 1u, 2u, BLOB_RESOURCE, 0, res1); // 3 chunks
        auto c_tf2 = split_blob(saved, 1u, 3u, BLOB_TERRAFORM, 0, tf2); // 3 chunks
        q.enqueue(1, c_tf1);
        q.enqueue(1, c_res1);
        CHECK(q.pending_chunks() == c_tf1.size() + c_res1.size());
        // Superseding BLOB_TERRAFORM replaces tf1 (4) with tf2 (3) while keeping res1 (3) intact
        q.enqueue(1, c_tf2);
        CHECK(q.pending_chunks() == c_res1.size() + c_tf2.size());

        std::vector<BlobChunk> sent;
        size_t window = 2;
        size_t n1 = q.drain_peer(
            1, 16, [&]() { return sent.size() < window; }, [&](const BlobChunk& c) { sent.push_back(c); });
        CHECK(n1 == 2 && q.pending_chunks() == c_res1.size() + c_tf2.size() - 2);
        // Drain the rest once window opens
        window = 100;
        size_t n2 = q.drain_peer(
            1, 16, [&]() { return sent.size() < window; }, [&](const BlobChunk& c) { sent.push_back(c); });
        CHECK(n2 == c_res1.size() + c_tf2.size() - 2 && q.empty());
        // Verify none of the superseded blob_id=1 chunks were sent
        for (const auto& c : sent)
            CHECK(c.blob_id != 1u);

        q.enqueue(2, c_tf2);
        CHECK(!q.empty());
        q.erase_peer(2);
        CHECK(q.empty());
    }
}

static void test_v0875_bug1790_ops_since_contiguity_and_testplay_flush()
{
    using namespace adv_editor;
    using namespace wire::adv_editor;
    using namespace adv_editor_ext;

    wire::Key3 dk = mk_key(0x55667788u, 0x030BDEE3u, 0x408A0000u);

    // 1. BUG-1790 (GAW-10): HostEditor::bump_rev_snapshot_only & strict ops_since contiguity
    {
        HostEditor h;
        h.start_session(dk, 0x99u, 2, 0, mk_key(1, 2, 3), {});

        OpData op;
        op.kind = OP_SET_CAPTAIN;
        OpApplied applied;
        OpReject reject;
        for (uint32_t i = 1; i <= 3; i++) {
            op.key = mk_key(100 + i, 2, 3);
            CHECK(h.apply_op(0, i, op, 1.0 + i, applied, reject));
        }
        CHECK(h.state.rev == 3u);

        std::vector<OpApplied> delta;
        CHECK(h.ops_since(1, delta));
        CHECK(delta.size() == 2 && delta[0].rev == 2 && delta[1].rev == 3);
        CHECK(h.ops_since(3, delta) && delta.empty());

        // Out-of-band rev bump (resource blob reload) clears op_log -> forces full snapshot
        h.bump_rev_snapshot_only();
        CHECK(h.state.rev == 4u && h.op_log.empty());
        CHECK(!h.ops_since(3, delta));
        CHECK(h.ops_since(4, delta) && delta.empty());

        // Subsequent op at rev=5 allows delta from rev=4, still rejects pre-bump rev=3
        op.key = mk_key(105, 2, 3);
        CHECK(h.apply_op(0, 5, op, 6.0, applied, reject));
        CHECK(h.state.rev == 5u);
        CHECK(h.ops_since(4, delta) && delta.size() == 1 && delta[0].rev == 5u);
        CHECK(!h.ops_since(3, delta));

        // Direct contiguity guard: rev hole in op_log ([1, 2, 4] with state.rev=4) must fail and clear out
        HostEditor h2;
        h2.start_session(dk, 0x9Au, 1, 0, mk_key(1, 2, 3), {});
        for (uint32_t i = 1; i <= 3; i++) {
            op.key = mk_key(200 + i, 2, 3);
            CHECK(h2.apply_op(0, i, op, 1.0 + i, applied, reject));
        }
        h2.state.rev = 4; // simulate out-of-band bump that left a hole
        OpApplied a4 = applied;
        a4.rev = 4;
        h2.op_log.push_back(a4);
        h2.op_log.erase(h2.op_log.begin() + 2); // now revs are [1, 2, 4]
        CHECK(!h2.ops_since(1, delta) && delta.empty());

        // Truncated tail ([1, 2] while state.rev == 4) must also fail and clear out
        h2.op_log.pop_back();
        CHECK(!h2.ops_since(1, delta) && delta.empty());
    }

    // 2. BUG-1790 (GAW-07): >15 KB BLOB_RESOURCE flushes completely on Test Play without truncation
    {
        PacedBlobQueue q;
        std::vector<uint8_t> big(40u * 1024u); // 40 KiB (> 42 chunks at 960 B each)
        for (size_t i = 0; i < big.size(); i++)
            big[i] = (uint8_t)((i * 31u + 7u) & 0xFFu);
        auto chunks = split_blob(dk, 0x77u, 1u, BLOB_RESOURCE, 0u, big);
        CHECK(chunks.size() > 16u);
        q.enqueue(1u, chunks);

        // Unbounded Test Play flush sends ALL chunks in one pass
        std::vector<BlobChunk> flushed;
        size_t n = q.drain_peer(
            1u, (size_t)kMaxBlobChunks * 2u, []() { return true; },
            [&](const BlobChunk& c) { flushed.push_back(c); });
        CHECK(n == chunks.size() && q.empty());

        MultiBlobAssembler rx;
        std::vector<uint8_t> out;
        bool done = false;
        for (const auto& c : flushed)
            if (rx.push(0u, c, out))
                done = true;
        CHECK(done && out == big);
    }
}

static void test_v0882_bug1816_editor_design()
{
    using namespace adv_editor;
    using namespace wire::adv_editor;
    using namespace adv_editor_ext;

    wire::Key3 dk = mk_key(0x88112233u, 0x030BDEE3u, 0x408A0000u);

    // 1. GD-49: DeferredBlobQueue defers incoming remote blobs while local drag is active and flushes after release
    {
        DeferredBlobQueue dq;
        CHECK(dq.empty());
        dq.enqueue(0x10u, BLOB_RESOURCE, 1u, {1, 2, 3});
        dq.enqueue(0x10u, BLOB_TERRAFORM, 1u, {9, 8});
        // Newer BLOB_RESOURCE supersedes older queued BLOB_RESOURCE
        dq.enqueue(0x10u, BLOB_RESOURCE, 2u, {4, 5, 6, 7});
        CHECK(dq.size() == 2u);

        // Held while local drag is active
        auto during = dq.take_ready(true);
        CHECK(during.empty() && dq.size() == 2u);

        // Flushed right after drag release
        auto after = dq.take_ready(false);
        CHECK(after.size() == 2u && dq.empty());
        bool saw_res = false, saw_tf = false;
        for (const auto& b : after) {
            if (b.blob_kind == BLOB_RESOURCE) {
                saw_res = true;
                CHECK(b.actor_id == 2u && b.bytes == std::vector<uint8_t>({4, 5, 6, 7}));
            } else if (b.blob_kind == BLOB_TERRAFORM) {
                saw_tf = true;
                CHECK(b.actor_id == 1u && b.bytes == std::vector<uint8_t>({9, 8}));
            }
        }
        CHECK(saw_res && saw_tf);
    }

    // 2. GD-50: UndoRouter remote commit barrier blocks stale Native Ctrl+Z / Ctrl+Y while preserving Synced Undo
    {
        UndoRouter ur;
        // Local Synced op then local Native op at remote_rev == 0
        ur.mark_synced_gesture();
        CHECK(ur.on_commit_history(0) == UndoRoute::Synced);
        CHECK(ur.on_commit_history(0) == UndoRoute::Native);
        CHECK(!ur.is_native_undo_blocked());

        // Teammate commits remotely -> stale Native Ctrl+Z must be blocked!
        ur.note_remote_commit(1);
        CHECK(ur.peek_undo(1, true) == UndoRoute::Native);
        CHECK(ur.is_native_undo_blocked());
        // Discarding blocked Native entry exposes our Synced Undo safely underneath
        CHECK(ur.discard_blocked_native_undo());
        CHECK(ur.peek_undo(1, true) == UndoRoute::Synced);

        // New local Native edit AFTER remote rev 1 is safe to Undo
        ur.on_native_commit(1);
        CHECK(ur.peek_undo(1, true) == UndoRoute::Native);
        CHECK(!ur.is_native_undo_blocked());
        ur.consume_undo(UndoRoute::Native);
        CHECK(ur.peek_redo(0, true) == UndoRoute::Native);
        CHECK(!ur.is_native_redo_blocked());

        // Another teammate commit (rev 2) blocks stale Native Redo too
        ur.note_remote_commit(2);
        CHECK(ur.is_native_redo_blocked());
        CHECK(ur.discard_blocked_native_redo());
        CHECK(ur.redo_stack.empty());
    }

    // 3. GD-50: Leader-only OP_DELETE_ACT & OP_SET_CAPTAIN + lossless OP_DELETE_ACT Undo
    {
        HostEditor h;
        std::vector<MarkerRec> init;
        MarkerRec m0 = mk_marker(1, 0, 1.f, 0.f, 0.f);
        m0.act = 0;
        MarkerRec m1 = mk_marker(2, 0, 2.f, 0.f, 0.f);
        m1.act = 1;
        MarkerRec m2 = mk_marker(3, 0, 3.f, 0.f, 0.f);
        m2.act = 2;
        init = {m0, m1, m2};
        // Test with elected Guest Leader (leader_id = 1)
        h.start_session(dk, 0x77u, 3, 2, mk_key(0x1111u), init, 1u);

        OpApplied a;
        OpReject r;
        OpData del_act;
        del_act.kind = OP_DELETE_ACT;
        del_act.act = 2;
        // Peer 2 (non-leader) rejected on OP_DELETE_ACT and OP_SET_CAPTAIN
        CHECK(!h.apply_op(2u, 1u, del_act, 1.0, a, r));
        CHECK(r.reason == REJECT_INVALID && h.state.num_acts == 3u);
        OpData set_cap;
        set_cap.kind = OP_SET_CAPTAIN;
        set_cap.key = mk_key(0x2222u);
        CHECK(!h.apply_op(2u, 2u, set_cap, 1.5, a, r));
        CHECK(r.reason == REJECT_INVALID && h.state.captain_key == mk_key(0x1111u));

        // Elected Leader (1) deletes Act 2 with pre-delete cScenarioResource metadata blob
        std::vector<uint8_t> pre_blob = {0x53, 0x43, 0x45, 0x4E, 0xAA, 0xBB, 0xCC, 0xDD};
        CHECK(h.apply_op(1u, 3u, del_act, 2.0, a, r, &pre_blob));
        CHECK(h.state.num_acts == 2u && h.state.current_act == 1u);
        CHECK(h.state.markers[3].act == 1u); // clamped by OP_DELETE_ACT

        // Undo OP_DELETE_ACT restores act count, current_act, marker act bindings, AND exact pre_blob!
        OpData undo_op;
        undo_op.kind = OP_UNDO;
        std::vector<uint8_t> restore_blob;
        CHECK(h.apply_op(1u, 4u, undo_op, 3.0, a, r, nullptr, &restore_blob));
        CHECK(h.state.num_acts == 3u && h.state.current_act == 2u);
        CHECK(h.state.markers[1].act == 0u && h.state.markers[2].act == 1u && h.state.markers[3].act == 2u);
        CHECK(restore_blob == pre_blob);
    }

    // 4. GD-50: LeaseTable per-player cap (kMaxLeasesPerPlayer = 16) and Editor Leader preemption
    {
        LeaseTable lt;
        uint8_t holder = kNoOwner, preempted = kNoOwner;
        CHECK(kMaxLeasesPerPlayer == 16u);
        for (uint32_t i = 1; i <= kMaxLeasesPerPlayer; i++)
            CHECK(lt.acquire_or_renew(i, 1u, 10.0, kLeaseTtlSec, &holder));
        CHECK(lt.count_for_player(1u, 10.0) == 16u);
        // Renewing an already-held marker is allowed at the cap
        CHECK(lt.acquire_or_renew(5u, 1u, 11.0, kLeaseTtlSec, &holder));
        // Acquiring a 17th distinct marker fails with holder == kNoOwner (cap reached)
        holder = 99u;
        CHECK(!lt.acquire_or_renew(17u, 1u, 11.0, kLeaseTtlSec, &holder));
        CHECK(holder == kNoOwner);
        // Releasing one frees a slot for the 17th marker
        CHECK(lt.release(1u, 1u));
        CHECK(lt.acquire_or_renew(17u, 1u, 11.0, kLeaseTtlSec, &holder));

        // Non-leader cannot preempt peer 1's lease on marker 2
        CHECK(!lt.acquire_or_renew(2u, 2u, 11.0, kLeaseTtlSec, &holder, false, &preempted));
        CHECK(holder == 1u && preempted == kNoOwner);
        // Editor Leader (0) preempts peer 1's lease on marker 2 cleanly
        CHECK(lt.acquire_or_renew(2u, 0u, 11.0, kLeaseTtlSec, &holder, true, &preempted));
        CHECK(holder == 0u && preempted == 1u && lt.holder_of(2u, 11.0) == 0u);
        // Leader at 16-lease cap cannot preempt a 17th lease (Guest's lease on marker 3 stays intact)
        for (uint32_t i = 100; i < 115; i++)
            CHECK(lt.acquire_or_renew(i, 0u, 11.0, kLeaseTtlSec));
        CHECK(lt.count_for_player(0u, 11.0) == 16u);
        preempted = 99u;
        CHECK(!lt.acquire_or_renew(3u, 0u, 11.0, kLeaseTtlSec, &holder, true, &preempted));
        CHECK(holder == kNoOwner && preempted == kNoOwner && lt.holder_of(3u, 11.0) == 1u);
    }

    // 5. GD-64: Leader-gated Test Play & Soft Selection Leases
    {
        CHECK(decide_test_play_local(true) == TestPlayAction::LeaderBroadcastAndEnter);
        CHECK(decide_test_play_local(false) == TestPlayAction::GuestNotifyLeader);
        CHECK(decide_test_play_remote(true, false) == TestPlayAction::LeaderShowGuestRequest);
        CHECK(decide_test_play_remote(true, true) == TestPlayAction::Ignore);
        CHECK(decide_test_play_remote(false, true) == TestPlayAction::FollowerEnterFromLeader);
        CHECK(decide_test_play_remote(false, false) == TestPlayAction::Ignore);

        LeaseTable lt;
        DragLeaseTracker drags;
        SelectionLeaseTracker sel;

        // Selecting an unleased marker acquires a soft lease
        auto s1 = sel.update(10u, 0u, lt, drags, 100.0);
        CHECK(s1.acquire_uid == 10u && s1.release_uid == 0u && !s1.notify_conflict);
        lt.force_grant(10u, 0u, 100.0);

        // Steady selection within renew window does not re-acquire
        auto s2 = sel.update(10u, 0u, lt, drags, 101.0);
        CHECK(s2.acquire_uid == 0u && s2.release_uid == 0u && !s2.notify_conflict);

        // Renews after kSelectionLeaseRenewSec (2.0 s)
        auto s3 = sel.update(10u, 0u, lt, drags, 102.1);
        CHECK(s3.acquire_uid == 10u && s3.release_uid == 0u);

        // Deselecting releases soft lease when not actively dragged
        auto s4 = sel.update(0u, 0u, lt, drags, 102.5);
        CHECK(s4.release_uid == 10u && s4.acquire_uid == 0u);
        lt.force_clear(10u);

        // If marker IS actively dragged, deselecting does NOT release the drag lease
        lt.force_grant(11u, 0u, 103.0);
        drags.on_drag_acquire(11u, 103.0);
        CHECK(sel.update(11u, 0u, lt, drags, 103.0).acquire_uid == 11u);
        auto s5 = sel.update(0u, 0u, lt, drags, 103.2);
        CHECK(s5.release_uid == 0u);

        // Selecting a marker leased by peer 1 triggers throttled conflict notice (no acquire/preempt)
        lt.force_grant(20u, 1u, 104.0);
        auto c1 = sel.update(20u, 0u, lt, drags, 104.0);
        CHECK(c1.notify_conflict && c1.conflict_holder == 1u && c1.acquire_uid == 0u);
        auto c2 = sel.update(20u, 0u, lt, drags, 105.0);
        CHECK(!c2.notify_conflict); // throttled inside 2.5 s window
        auto c3 = sel.update(20u, 0u, lt, drags, 106.6);
        CHECK(c3.notify_conflict && c3.conflict_holder == 1u);
    }

    // Audit 0.8.10: OP_ADD_ACT / OP_DELETE_ACT marker act shifting, GD-50 StartHistory barrier,
    // empty-stack Undo unblock, and BlobChunk optional trailing base_rev wire compatibility.
    {
        HostEditor h;
        MarkerRec m0 = mk_marker(100, 0, 1.f, 0.f, 0.f);
        m0.act = 0;
        MarkerRec m1 = mk_marker(101, 0, 2.f, 0.f, 0.f);
        m1.act = 1;
        MarkerRec m2 = mk_marker(102, 0, 3.f, 0.f, 0.f);
        m2.act = 2;
        h.start_session(dk, 0x88u, 3, 2, mk_key(0x1111u), {m0, m1, m2}, 0u);
        OpApplied a;
        OpReject r;
        // Mid-list OP_ADD_ACT at act 1 shifts markers in acts >= 1 up by 1
        OpData add_mid;
        add_mid.kind = OP_ADD_ACT;
        add_mid.act = 1;
        CHECK(h.apply_op(0u, 1u, add_mid, 1.0, a, r));
        CHECK(h.state.num_acts == 4u);
        CHECK(h.state.markers[100].act == 0u);
        CHECK(h.state.markers[101].act == 2u);
        CHECK(h.state.markers[102].act == 3u);
        // OP_DELETE_ACT at act 1 shifts markers in acts > 1 back down by 1
        OpData del_mid;
        del_mid.kind = OP_DELETE_ACT;
        del_mid.act = 1;
        const std::vector<uint8_t> before_delete = {1, 2, 3, 4};
        CHECK(h.apply_op(0u, 2u, del_mid, 2.0, a, r, &before_delete));
        CHECK(h.state.num_acts == 3u);
        CHECK(h.state.markers[100].act == 0u);
        CHECK(h.state.markers[101].act == 1u);
        CHECK(h.state.markers[102].act == 2u);

        // GD-50: remote commit arriving between StartHistory and CommitHistory marks native entry stale
        UndoRouter ur;
        ur.on_native_start(5);
        ur.note_remote_commit(6);
        CHECK(ur.on_commit_history(6) == UndoRoute::Native);
        CHECK(ur.is_native_undo_blocked());
        // Empty stack with last_remote_rev > 0 never allows blind native undo
        ur.undo_stack.clear();
        ur.undo_revs.clear();
        CHECK(ur.peek_undo(0, true) == UndoRoute::None);

        // BlobChunk optional trailing base_rev round-trip
        std::vector<uint8_t> payload = {1, 2, 3, 4, 5};
        auto chunks = adv_editor_ext::split_blob(dk, 0x88u, 99u, adv_editor_ext::BLOB_RESOURCE, 1u, payload, true, 42u);
        CHECK(chunks.size() == 1);
        net::Writer w;
        chunks[0].write(w);
        net::Reader rd(w.data.data(), w.size());
        adv_editor_ext::BlobChunk dec{};
        CHECK(dec.read(rd) && dec.has_base_rev && dec.base_rev == 42u && dec.blob_id == 99u);
    }
}

static void test_bug6_leader_native_resource_rev_bump_and_bug7_follower_can_undo_redo()
{
    using namespace adv_editor;
    using namespace wire::adv_editor;
    using namespace adv_editor_ext;

    wire::Key3 dk = mk_key(0x66778899u, 0x030BDEE3u, 0x408A0000u);

    // Bug #6: Leader native resource broadcast bumps state.rev (R -> R+1), broadcasts K_SNAPSHOT at R+1,
    // rejects concurrent Follower BLOB_RESOURCE with stale base_rev == R, and forces snapshot on HandleHelloSync(R).
    {
        HostEditor leader;
        GuestEditor follower;
        follower.my_id = 1u;
        leader.start_session(dk, 0x44u, 1, 0, mk_key(1, 2, 3), {mk_marker(1, 0, 1.f, 2.f, 3.f)}, 0u);
        for (const auto& c : leader.build_snapshot_chunks())
            CHECK(follower.on_snapshot_chunk(c));

        OpApplied a;
        OpReject r;
        CHECK(leader.apply_op(0u, 1u, mk_xform(1u, 4.f, 5.f, 6.f), 1.0, a, r));
        std::vector<OpApplied> ready;
        follower.on_op_applied(a, ready);
        CHECK(leader.state.rev == 1u && follower.state.rev == 1u);

        // Leader executes native CommitHistory / native Undo / native Redo broadcasting BLOB_RESOURCE:
        // must call bump_rev_snapshot_only() BEFORE send_editor_blob() and broadcast K_SNAPSHOT.
        const uint32_t pre_rev = leader.state.rev; // R = 1
        leader.bump_rev_snapshot_only();
        CHECK(leader.state.rev == pre_rev + 1u);
        auto out_chunks = split_blob(dk, leader.state.session_id, 10u, BLOB_RESOURCE, 0u, {1, 2, 3}, true,
                                     leader.state.rev);
        CHECK(out_chunks.size() == 1u && out_chunks[0].base_rev == pre_rev + 1u);

        // Stale Follower BLOB_RESOURCE carrying pre_rev (R = 1) is rejected; current rev (R+1 = 2) is accepted
        CHECK(leader.is_stale_resource_blob(1u, 0u, true, pre_rev));
        CHECK(!leader.is_stale_resource_blob(1u, 0u, true, pre_rev + 1u));
        CHECK(!leader.is_stale_resource_blob(0u, 0u, true, pre_rev));

        // HandleHelloSync from a peer at last_rev == R sees ops_since == false -> resends snapshot
        std::vector<OpApplied> delta;
        CHECK(!leader.ops_since(pre_rev, delta));

        // K_SNAPSHOT broadcast advances Follower to rev == R+1
        for (const auto& c : leader.build_snapshot_chunks())
            CHECK(follower.on_snapshot_chunk(c));
        CHECK(follower.state.rev == pre_rev + 1u);
    }

    // Bug #7: can_undo_follower / can_redo_follower respect native_ok and is_native_*_blocked() when pend > 0
    {
        // Case 1: Mixed [Native, Synced] on stack with 1 pending remote undo (ud == 1, pend == 1 -> eff == 0)
        UndoRouter ur;
        CHECK(ur.on_commit_history(0) == UndoRoute::Native);
        ur.mark_synced_gesture();
        CHECK(ur.on_commit_history(0) == UndoRoute::Synced);
        CHECK(can_undo_follower(1u, 1u, true, ur));
        CHECK(!can_undo_follower(1u, 1u, false, ur));

        // Case 2: Synced-only stack with ud == 1, pend == 1 -> eff == 0 must stay false even if native_ok is true
        UndoRouter synced_only;
        synced_only.mark_synced_gesture();
        CHECK(synced_only.on_commit_history(0) == UndoRoute::Synced);
        CHECK(!can_undo_follower(1u, 1u, true, synced_only));

        // Case 3: ud == 2, pend == 1 -> eff == 1 stays true regardless of native_ok
        CHECK(can_undo_follower(2u, 1u, false, synced_only));

        // Case 4: Blocked Native entry on top (remote rev > native rev):
        //   eff == 0 with native_ok == true -> false; eff == 1 with native_ok == true -> true
        UndoRouter blocked_ur;
        blocked_ur.mark_synced_gesture();
        CHECK(blocked_ur.on_commit_history(0) == UndoRoute::Synced);
        CHECK(blocked_ur.on_commit_history(0) == UndoRoute::Native);
        blocked_ur.note_remote_commit(1u);
        CHECK(blocked_ur.is_native_undo_blocked());
        CHECK(!can_undo_follower(1u, 1u, true, blocked_ur));
        CHECK(can_undo_follower(2u, 1u, true, blocked_ur));
        CHECK(can_undo_follower(1u, 0u, true, blocked_ur));
        CHECK(!can_undo_follower(0u, 0u, true, blocked_ur));

        // Case 5: Redo equivalents (can_redo_follower): commit [Synced, Native] then undo Native then undo Synced
        // so redo_stack has [Native, Synced] (Synced on top)
        UndoRouter redo_ur;
        redo_ur.mark_synced_gesture();
        CHECK(redo_ur.on_commit_history(0) == UndoRoute::Synced);
        CHECK(redo_ur.on_commit_history(0) == UndoRoute::Native);
        redo_ur.consume_undo(UndoRoute::Native);
        redo_ur.consume_undo(UndoRoute::Synced);
        // redo_stack has [Native, Synced], rd == 1, pend == 1 -> eff == 0 falls through to unblocked Native
        CHECK(can_redo_follower(1u, 1u, true, redo_ur));
        CHECK(!can_redo_follower(1u, 1u, false, redo_ur));
        CHECK(can_redo_follower(2u, 1u, false, redo_ur));

        // Blocked Native Redo
        UndoRouter redo_blocked;
        CHECK(redo_blocked.on_commit_history(0) == UndoRoute::Native);
        redo_blocked.consume_undo(UndoRoute::Native);
        redo_blocked.note_remote_commit(2u);
        CHECK(redo_blocked.is_native_redo_blocked());
        CHECK(!can_redo_follower(1u, 1u, true, redo_blocked));
        CHECK(can_redo_follower(2u, 1u, true, redo_blocked));
    }
}

static void test_p0_21_synced_commit_history_action()
{
    // Native edit commits via o_CommitHistory without CancelHistoryEntry or manual dirty bump.
    CommitHistoryAction nat = decide_commit_history_action(UndoRoute::Native);
    CHECK(nat.run_native_commit);
    CHECK(!nat.cancel_pending_entry);
    CHECK(!nat.bump_dirty_counter);

    // Synced edit skips o_CommitHistory, MUST cancel the pending snapshot (releasing g_016065FC and restoring
    // g_016065F8 = 1), and MUST bump ScenarioEditHistory+0x18 (g_016065F0) so Save/IsDirty tracks synced edits.
    CommitHistoryAction syn = decide_commit_history_action(UndoRoute::Synced);
    CHECK(!syn.run_native_commit);
    CHECK(syn.cancel_pending_entry);
    CHECK(syn.bump_dirty_counter);

    // None still cancels any leaked open entry without falsely bumping the dirty counter.
    CommitHistoryAction none = decide_commit_history_action(UndoRoute::None);
    CHECK(!none.run_native_commit);
    CHECK(none.cancel_pending_entry);
    CHECK(!none.bump_dirty_counter);

    // End-to-end UndoRouter flow: StartHistory -> synced gesture -> CommitHistory routes to cancel + dirty bump,
    // followed by a native gesture that runs native CommitHistory cleanly.
    UndoRouter ur;
    ur.on_native_start(1u);
    ur.mark_synced_gesture();
    CommitHistoryAction a1 = decide_commit_history_action(ur.on_commit_history(1u));
    CHECK(!a1.run_native_commit && a1.cancel_pending_entry && a1.bump_dirty_counter);
    ur.on_native_start(1u);
    CommitHistoryAction a2 = decide_commit_history_action(ur.on_commit_history(1u));
    CHECK(a2.run_native_commit && !a2.cancel_pending_entry && !a2.bump_dirty_counter);
}

static void test_p2_08_marker_pool_ui_entry_gate()
{
    // Placement gate (CanPlaceClass EP1 0x00F3EB30): allows below limit, blocks at/above limit when hooks_active.
    CHECK(can_enter_marker_placement(true, 0, 0u, 1024u));
    CHECK(can_enter_marker_placement(true, 5, 1023u, 1024u));
    CHECK(!can_enter_marker_placement(true, 5, 1024u, 1024u));
    CHECK(!can_enter_marker_placement(true, 5, 1025u, 1024u));
    CHECK(!can_enter_marker_placement(true, 0, 16u, 16u));

    // Captain placement (class_id == -2, 0xFFFFFFFE) uses 0x00F432C0 and does not allocate from the marker pool.
    CHECK(can_enter_marker_placement(true, -2, 1024u, 1024u));

    // Inactive hooks do not override native complexity checks.
    CHECK(can_enter_marker_placement(false, 5, 1024u, 1024u));

    // Clone gate (CanCloneObject EP1 0x00F40D40 / Alt+drag ApplyPlacementEx): blocks at/above limit when hooks_active.
    CHECK(can_enter_marker_clone(true, 0u, 1024u));
    CHECK(can_enter_marker_clone(true, 1023u, 1024u));
    CHECK(!can_enter_marker_clone(true, 1024u, 1024u));
    CHECK(!can_enter_marker_clone(true, 1025u, 1024u));
    CHECK(can_enter_marker_clone(false, 1024u, 1024u));
}

static void test_pass2_ga_editor_audit_fixes()
{
    using namespace wire::adv_editor;

    // P0 #302 #4: RemoveClass & prune_missing_classes purge deleted-class markers, elevations, and leases before Pass D.
    {
        HostEditor host;
        MarkerRec m1;
        m1.uid = 1; m1.class_id = 10; m1.pos[0] = 1.f; m1.scale = 1.f;
        MarkerRec m2;
        m2.uid = 2; m2.class_id = 20; m2.pos[0] = 2.f; m2.scale = 1.f;
        MarkerRec m3;
        m3.uid = 3; m3.class_id = 10; m3.pos[0] = 3.f; m3.scale = 1.f;
        host.start_session({{1u, 2u, 3u}}, 100u, 1, 0, {{0u, 0u, 0u}}, {m1, m2, m3}, 0);
        host.state.set_elevation(1, 5.f);
        host.state.set_elevation(2, 7.f);
        host.state.set_elevation(3, 9.f);
        host.leases.acquire_or_renew(1, 1, 10.0);
        host.leases.acquire_or_renew(2, 1, 10.0);

        auto removed = host.on_class_removed(10);
        CHECK(removed.size() == 2u);
        CHECK(host.state.markers.size() == 1u);
        CHECK(host.state.markers.count(2) == 1u);
        CHECK(host.state.marker_elevations.count(1) == 0u);
        CHECK(host.state.marker_elevations.count(3) == 0u);
        CHECK(host.leases.holder_of(1, 10.0) == kNoOwner);
        CHECK(host.leases.holder_of(2, 10.0) == 1u);

        auto pruned = host.prune_missing_classes([](int32_t cid) { return cid != 20; });
        CHECK(pruned.size() == 1u && pruned[0] == 2u);
        CHECK(host.state.markers.empty());
        CHECK(host.leases.holder_of(2, 10.0) == kNoOwner);
    }

    // P1 #278 #31 + #278 #32 + #302 #19 + #302 #20: CancelHistoryEntry, CancelOnly, non-history SetCaptainAsset,
    // and Terraform parent resolution predicate.
    {
        UndoRouter ur;
        // CancelHistoryEntry clears leaked pending_synced_gesture so next native edit commits as Native.
        ur.on_native_start(2u);
        ur.mark_synced_gesture();
        ur.on_cancel_history();
        CHECK(!ur.pending_synced_gesture && !ur.has_native_start_rev);
        ur.on_native_start(2u);
        CHECK(ur.on_commit_history(2u) == UndoRoute::Native);
        CHECK(ur.undo_stack.size() == 1u);

        // Lease-denied / Follower-denied edit sets CancelOnly: CommitHistory returns CancelOnly without pushing
        // onto undo_stack or wiping redo_stack, and action cancels pending snapshot without o_CommitHistory or dirty bump.
        ur.consume_undo(UndoRoute::Native);
        CHECK(ur.redo_stack.size() == 1u);
        ur.on_native_start(2u);
        ur.mark_cancel_only();
        UndoRoute r = ur.on_commit_history(2u);
        CHECK(r == UndoRoute::CancelOnly);
        CHECK(ur.undo_stack.empty());
        CHECK(ur.redo_stack.size() == 1u); // redo stack preserved!
        CommitHistoryAction ca = decide_commit_history_action(r);
        CHECK(!ca.run_native_commit && ca.cancel_pending_entry && !ca.bump_dirty_counter);

        // Non-history SetCaptainAsset callers (0x00ED108C / 0x00EF1F33) are never treated as history-wrapped.
        CHECK(is_history_wrapped_captain_set(true, false));
        CHECK(!is_history_wrapped_captain_set(true, true));
        CHECK(!is_history_wrapped_captain_set(false, false));

        // Terraform parent restore predicate (SGA-35): only restore orig_parent when incoming blob
        // actually carried 0x00B2CCCB yet failed to resolve; parentless base themes never restore orig_parent.
        CHECK(!should_restore_orig_terraform_parent(true, true, true));
        CHECK(should_restore_orig_terraform_parent(true, true, false));
        CHECK(!should_restore_orig_terraform_parent(true, false, false));
        CHECK(!should_restore_orig_terraform_parent(false, true, false));
        CHECK(!should_restore_orig_terraform_parent(false, false, false));
    }

    // P1 #278 #31 + #311 #4: PendingCreateTracker tracks Paste moves and invalid Paste/drop cancellations.
    {
        PendingCreateTracker pct;
        pct.add(10u, 7u);
        const float p_new[3] = {12.f, 34.f, 56.f};
        const float q_new[4] = {0.f, 0.f, 0.f, 1.f};
        CHECK(pct.update_transform(7u, p_new, q_new, 1.5f, 4.25f));
        PendingLocalCreate taken;
        CHECK(pct.take(10u, taken));
        CHECK(!taken.cancelled && taken.transform_updated);
        CHECK(taken.pos[0] == 12.f && taken.pos[1] == 34.f && taken.pos[2] == 56.f);
        CHECK(taken.scale == 1.5f && taken.elevation == 4.25f);

        // Invalid Paste / quick drop: cancelled before K_OP_APPLIED; subsequent reuse of same slot stays distinct.
        pct.add(11u, 7u);
        CHECK(pct.mark_cancelled_by_slot(7u));
        pct.add(12u, 7u);
        CHECK(pct.find_by_slot(7u) && pct.find_by_slot(7u)->client_op_id == 12u);
        PendingLocalCreate t11, t12;
        CHECK(pct.take(11u, t11) && t11.cancelled);
        CHECK(pct.take(12u, t12) && !t12.cancelled);
    }

    // P1 #302 #20: mElevation (+0x220) & clone_src_uid wire tails, snapshot elevations, and Undo/Redo fidelity.
    {
        // OpExtra round-trip & legacy compatibility
        OpExtra tx{true, 13.75f, 42u};
        net::Writer w;
        write_op_extra_tail(w, tx);
        net::Reader r(w.data.data(), w.data.size());
        OpExtra rx;
        read_op_extra_tail(r, rx);
        CHECK(rx.has_elevation && std::fabs(rx.elevation - 13.75f) < 1e-4f && rx.clone_src_uid == 42u);

        // Legacy 0-byte tail decodes cleanly to defaults
        net::Reader r_empty(nullptr, 0);
        OpExtra rx_empty;
        read_op_extra_tail(r_empty, rx_empty);
        CHECK(!rx_empty.has_elevation && rx_empty.clone_src_uid == 0u);

        // DragPreview elevation tail round-trip
        net::Writer wp;
        write_preview_elevation_tail(wp, -6.5f);
        net::Reader rp(wp.data.data(), wp.data.size());
        float pe = 0.f;
        bool has_pe = false;
        read_preview_elevation_tail(rp, pe, has_pe);
        CHECK(has_pe && std::fabs(pe - (-6.5f)) < 1e-4f);

        // Host -> Guest Clone + Transform + Undo/Redo + Snapshot elevation sync
        HostEditor host;
        GuestEditor guest;
        guest.my_id = 1;
        host.start_session({{10u, 20u, 30u}}, 777u, 2, 0, {{0u, 0u, 0u}}, {}, 0);

        OpData c_op;
        c_op.kind = OP_CREATE_MARKER;
        c_op.class_id = 3;
        c_op.pos[0] = 5.f; c_op.scale = 1.f;
        OpExtra c_ex{true, 8.5f, 0u};
        OpApplied a1; OpReject rej; OpExtra a1_ex;
        CHECK(host.apply_op(0, 1, c_op, 1.0, a1, rej, nullptr, nullptr, &c_ex, &a1_ex));
        CHECK(std::fabs(host.state.elevation_of(a1.op.uid) - 8.5f) < 1e-4f);

        // Clone inherits source elevation and carries clone_src_uid
        OpData cl_op = c_op;
        cl_op.pos[0] = 9.f;
        OpExtra cl_ex{false, 0.f, a1.op.uid};
        OpApplied a2; OpExtra a2_ex;
        CHECK(host.apply_op(0, 2, cl_op, 2.0, a2, rej, nullptr, nullptr, &cl_ex, &a2_ex));
        CHECK(a2_ex.clone_src_uid == a1.op.uid);
        CHECK(a2_ex.has_elevation && std::fabs(a2_ex.elevation - 8.5f) < 1e-4f);
        CHECK(std::fabs(host.state.elevation_of(a2.op.uid) - 8.5f) < 1e-4f);

        // Snapshot chunks carry elevations cleanly to Guest
        auto chunks = host.build_snapshot_chunks();
        CHECK(chunks.size() == 1u);
        auto elevs = host.elevations_for_chunk(chunks[0]);
        net::Writer ws;
        chunks[0].write(ws);
        write_snapshot_elevations_tail(ws, elevs);
        net::Reader rs(ws.data.data(), ws.data.size());
        SnapshotChunk sc_rx;
        CHECK(sc_rx.read(rs));
        std::vector<float> elevs_rx;
        read_snapshot_elevations_tail(rs, sc_rx.markers.size(), elevs_rx);
        CHECK(elevs_rx.size() == 2u);
        CHECK(guest.on_snapshot_chunk(sc_rx, &elevs_rx));
        CHECK(std::fabs(guest.state.elevation_of(a1.op.uid) - 8.5f) < 1e-4f);
        CHECK(std::fabs(guest.state.elevation_of(a2.op.uid) - 8.5f) < 1e-4f);

        // Transform updates elevation; Undo restores old elevation; Redo re-applies new elevation
        OpData t_op;
        t_op.kind = OP_TRANSFORM_MARKER;
        t_op.uid = a1.op.uid;
        t_op.pos[0] = 6.f; t_op.scale = 1.f;
        OpExtra t_ex{true, 22.0f, 0u};
        OpApplied a3; OpExtra a3_ex;
        CHECK(host.apply_op(0, 3, t_op, 3.0, a3, rej, nullptr, nullptr, &t_ex, &a3_ex));
        CHECK(std::fabs(host.state.elevation_of(a1.op.uid) - 22.0f) < 1e-4f);

        std::vector<OpApplied> ready;
        std::vector<OpExtra> ready_ex;
        guest.on_op_applied(a3, ready, &a3_ex, &ready_ex);
        CHECK(ready.size() == 1u && ready_ex.size() == 1u);
        CHECK(std::fabs(guest.state.elevation_of(a1.op.uid) - 22.0f) < 1e-4f);

        OpData u_op; u_op.kind = OP_UNDO;
        OpApplied a4; OpExtra a4_ex;
        CHECK(host.apply_op(0, 4, u_op, 4.0, a4, rej, nullptr, nullptr, nullptr, &a4_ex));
        CHECK(std::fabs(host.state.elevation_of(a1.op.uid) - 8.5f) < 1e-4f);
        CHECK(a4_ex.has_elevation && std::fabs(a4_ex.elevation - 8.5f) < 1e-4f);
    }

    // P1 #302 #21: ScenarioMode_SwitchToEditMode (Test Play exit back to Edit Mode) gating & Host relay.
    {
        TestPlayReturnCtx ctx;
        ctx.active = true;
        ctx.was_leader = false;
        ctx.leader_id = 0;
        ctx.session_id = 555u;
        CHECK(should_follower_exit_test_play(ctx, 0, 555u, 0u, true));
        CHECK(!should_follower_exit_test_play(ctx, 0, 555u, 1u, true));   // entering_play == 1
        CHECK(!should_follower_exit_test_play(ctx, 0, 555u, 0u, false));  // not in Test Play
        CHECK(!should_follower_exit_test_play(ctx, 1, 555u, 0u, true));   // wrong sender
        CHECK(!should_follower_exit_test_play(ctx, 0, 556u, 0u, true));   // wrong session
        ctx.was_leader = true;
        CHECK(!should_follower_exit_test_play(ctx, 0, 555u, 0u, true));   // leader does not self-trigger

        // Elected Guest Leader (peer 1) exiting Test Play: Host intercepts entering_play == 0 regardless of
        // whether Host is in Edit Mode, Space, or Test Play, and relays to other editor peers (e.g. Guest 2).
        CHECK(should_intercept_exit_test_play(true, 0u));
        CHECK(!should_intercept_exit_test_play(true, 1u));
        CHECK(!should_intercept_exit_test_play(false, 0u));
        CHECK(should_host_relay_exit_test_play(true, 1u, 0u));   // Host relays Guest 1's exit even in Edit Mode
        CHECK(!should_host_relay_exit_test_play(true, 0u, 0u));  // Host does not re-relay self
        CHECK(!should_host_relay_exit_test_play(true, 1u, 1u));  // entering_play == 1 handled by Edit Mode dispatch
        CHECK(!should_host_relay_exit_test_play(false, 1u, 0u)); // Guests do not relay

        // Host in Edit Mode (in_tp == false) relays to Guest 2 without exiting itself;
        // Host as Follower in Test Play of Guest 1 (in_tp == true) both relays and exits Test Play.
        TestPlayReturnCtx host_ctx;
        host_ctx.active = true;
        host_ctx.was_leader = false;
        host_ctx.leader_id = 1u;
        host_ctx.session_id = 777u;
        CHECK(!should_follower_exit_test_play(host_ctx, 1u, 777u, 0u, false)); // Host in Edit Mode stays in Edit Mode
        CHECK(should_follower_exit_test_play(host_ctx, 1u, 777u, 0u, true));    // Host in Test Play exits to Edit Mode
    }

    // P2 #302 #5: AdventureMeta UTF-16 wire codec (Title / Description / Tags).
    {
        adv_editor_ext::AdventureMeta tx;
        tx.draft_key = {{0xAAu, 0xBBu, 0xCCu}};
        tx.session_id = 9001u;
        tx.actor_id = 1u;
        tx.name = {'M', 'y', ' ', 0x041F, 0x0440}; // ASCII + Cyrillic UTF-16
        tx.description = {'D', 'e', 's', 'c'};
        tx.tags = {'c', 'o', 'o', 'p', ',', 'g', 'a'};

        net::Writer w;
        tx.write(w);
        CHECK(w.data.size() <= adventure::ext::kMaxRelayPayload);
        net::Reader r(w.data.data(), w.data.size());
        adv_editor_ext::AdventureMeta rx;
        CHECK(rx.read(r));
        CHECK(rx.draft_key == tx.draft_key && rx.session_id == 9001u && rx.actor_id == 1u);
        CHECK(rx.name == tx.name && rx.description == tx.description && rx.tags == tx.tags);

        // Truncated packet rejected cleanly
        net::Reader r_trunc(w.data.data(), w.data.size() - 3u);
        adv_editor_ext::AdventureMeta rx_bad;
        CHECK(!rx_bad.read(r_trunc));
    }
}

static void test_pass3_sga_editor_fixes()
{
    using namespace wire::adv_editor;

    // SGA-23: Native Ctrl+Z / Ctrl+Y of RemoveClass re-snapshots DraftState from native markers
    // instead of letting Pass C delete restored markers, keeping K_SNAPSHOT aligned with BLOB_RESOURCE.
    {
        HostEditor host;
        MarkerRec m1 = mk_marker(1, 10, 1.f, 0.f, 0.f);
        MarkerRec m2 = mk_marker(2, 20, 2.f, 0.f, 0.f);
        MarkerRec m3 = mk_marker(3, 10, 3.f, 0.f, 0.f);
        host.start_session(mk_key(0x555u), 200u, 2, 0, mk_key(0x99u), {m1, m2, m3}, 0);
        host.state.set_elevation(1, 4.f);
        host.state.set_elevation(2, 6.f);
        host.state.set_elevation(3, 8.f);
        host.leases.acquire_or_renew(1, 1, 10.0);
        host.leases.acquire_or_renew(2, 1, 10.0);

        // RemoveClass(10) prunes m1 and m3 from DraftState.
        auto removed = host.on_class_removed(10);
        CHECK(removed.size() == 2u);
        CHECK(host.state.markers.size() == 1u && host.state.markers.count(2) == 1u);

        // Native Ctrl+Z restores m1, m2, m3 in the native pool: rebind_draft_markers adopts m1 & m3 back!
        std::vector<MarkerRec> restored_native = {m1, m2, m3};
        std::vector<float> restored_elevs = {4.f, 6.f, 8.f};
        std::vector<uint32_t> pref_uids = {0u, 2u, 0u};
        auto assigned = rebind_draft_markers(host.state, &host.leases, host.next_uid, restored_native,
                                             restored_elevs, 2, 0, mk_key(0x99u), &pref_uids);
        CHECK(assigned.size() == 3u);
        CHECK(assigned[1] == 2u);                         // surviving marker kept UID 2
        CHECK(assigned[0] != 0u && assigned[0] != 2u);    // restored m1 got fresh valid UID
        CHECK(assigned[2] != 0u && assigned[2] != 2u && assigned[2] != assigned[0]);
        CHECK(host.state.markers.size() == 3u);           // ALL restored markers preserved (never deleted!)
        CHECK(host.leases.holder_of(2, 10.0) == 1u);      // surviving lease intact
        CHECK(std::fabs(host.state.elevation_of(assigned[0]) - 4.f) < 1e-4f);
        CHECK(std::fabs(host.state.elevation_of(assigned[2]) - 8.f) < 1e-4f);

        // K_SNAPSHOT chunks now carry all 3 markers cleanly aligned with BLOB_RESOURCE.
        host.bump_rev_snapshot_only();
        auto chunks = host.build_snapshot_chunks();
        CHECK(chunks.size() == 1u && chunks[0].markers.size() == 3u);

        // Native Ctrl+Y re-deletes Class 10 (only m2 remains): leases on removed UIDs are pruned.
        host.leases.acquire_or_renew(assigned[0], 1, 10.0);
        std::vector<MarkerRec> redo_native = {m2};
        std::vector<float> redo_elevs = {6.f};
        std::vector<uint32_t> redo_pref = {2u};
        auto redo_assigned = rebind_draft_markers(host.state, &host.leases, host.next_uid, redo_native,
                                                  redo_elevs, 2, 0, mk_key(0x99u), &redo_pref);
        CHECK(redo_assigned.size() == 1u && redo_assigned[0] == 2u);
        CHECK(host.state.markers.size() == 1u);
        CHECK(host.leases.holder_of(assigned[0], 10.0) == kNoOwner);
        CHECK(host.leases.holder_of(2, 10.0) == 1u);
    }

    // SGA-24: Cancelled Follower create emits non-history cancel-create OP_DELETE_MARKER, erasing the
    // matching OP_CREATE_MARKER from history[actor].undo without pushing a second phantom undo entry.
    {
        // Wire compatibility of OpExtra::cancel_create tail (bit 4u).
        OpExtra tx_cancel;
        tx_cancel.cancel_create = true;
        net::Writer wc;
        write_op_extra_tail(wc, tx_cancel);
        CHECK(wc.data.size() == 3u);
        net::Reader rc(wc.data.data(), wc.data.size());
        OpExtra rx_cancel;
        read_op_extra_tail(rc, rx_cancel);
        CHECK(rx_cancel.cancel_create && !rx_cancel.has_elevation && rx_cancel.clone_src_uid == 0u);

        // Combined flags round-trip.
        OpExtra tx_all{true, 9.5f, 77u, true};
        net::Writer wa;
        write_op_extra_tail(wa, tx_all);
        net::Reader ra(wa.data.data(), wa.data.size());
        OpExtra rx_all;
        read_op_extra_tail(ra, rx_all);
        CHECK(rx_all.has_elevation && std::fabs(rx_all.elevation - 9.5f) < 1e-4f &&
              rx_all.clone_src_uid == 77u && rx_all.cancel_create);

        // Case 1: Zero prior edits -> cancelled Follower create leaves undo_depth == 0 & redo_depth == 0.
        HostEditor host;
        GuestEditor guest;
        guest.my_id = 1;
        host.start_session(mk_key(0x700u), 300u, 1, 0, mk_key(0u), {}, 0);
        auto snap = host.build_snapshot_chunks();
        CHECK(snap.size() == 1u && guest.on_snapshot_chunk(snap[0]));

        OpData create_bad = mk_create(5, 10.f, 20.f, 0.f);
        OpApplied a_create;
        OpReject rej;
        OpExtra a_create_ex;
        CHECK(host.apply_op(1, 101u, create_bad, 1.0, a_create, rej, nullptr, nullptr, nullptr, &a_create_ex));
        CHECK(a_create.actor_undo_depth == 1u);
        std::vector<OpApplied> ready;
        guest.on_op_applied(a_create, ready, &a_create_ex);
        CHECK(guest.my_undo_depth == 1u);

        // Follower sends cancel_create delete for the aborted create UID.
        OpData del_cancel;
        del_cancel.kind = OP_DELETE_MARKER;
        del_cancel.uid = a_create.op.uid;
        OpExtra del_ex;
        del_ex.cancel_create = true;
        OpApplied a_del;
        OpExtra a_del_ex;
        CHECK(host.apply_op(1, 102u, del_cancel, 1.1, a_del, rej, nullptr, nullptr, &del_ex, &a_del_ex));
        CHECK(host.state.markers.empty());
        CHECK(host.undo_depth(1) == 0u && host.redo_depth(1) == 0u);
        CHECK(a_del.actor_undo_depth == 0u && a_del.actor_redo_depth == 0u);
        CHECK(!a_del_ex.cancel_create); // outgoing K_OP_APPLIED is standard OP_DELETE_MARKER

        guest.on_op_applied(a_del, ready, &a_del_ex);
        CHECK(guest.state.markers.empty());
        CHECK(guest.my_undo_depth == 0u && guest.my_redo_depth == 0u);

        // Ctrl+Z on Follower must NOT resurrect the cancelled marker!
        UndoRouter ur;
        ur.on_native_start(0u);
        ur.mark_synced_gesture();
        ur.on_cancel_history();
        CHECK(ur.peek_undo(guest.my_undo_depth, false) == UndoRoute::None);
        OpData undo_op;
        undo_op.kind = OP_UNDO;
        OpApplied a_undo;
        CHECK(!host.apply_op(1, 103u, undo_op, 1.2, a_undo, rej));
        CHECK(rej.reason == REJECT_NOTHING_TO_UNDO);

        // Case 2: Prior real edit A followed by cancelled create B -> Ctrl+Z undoes real edit A (never resurrects B!).
        OpData create_a = mk_create(3, 1.f, 2.f, 0.f);
        OpApplied a_real;
        CHECK(host.apply_op(1, 201u, create_a, 2.0, a_real, rej));
        CHECK(host.undo_depth(1) == 1u);

        OpData create_b = mk_create(4, 99.f, 99.f, 0.f);
        OpApplied a_bad2;
        CHECK(host.apply_op(1, 202u, create_b, 2.1, a_bad2, rej));
        CHECK(host.undo_depth(1) == 2u);

        // Security check: Follower 2 cannot abuse cancel_create to delete Follower 1's marker!
        OpData spoof;
        spoof.kind = OP_DELETE_MARKER;
        spoof.uid = a_real.op.uid;
        OpApplied a_spoof;
        CHECK(!host.apply_op(2, 301u, spoof, 2.15, a_spoof, rej, nullptr, nullptr, &del_ex));
        CHECK(rej.reason == REJECT_INVALID);
        CHECK(host.state.markers.count(a_real.op.uid) == 1u);

        // Follower 1 cancels B cleanly -> undo_depth drops 2 -> 1; next Undo removes A!
        OpData cancel_b;
        cancel_b.kind = OP_DELETE_MARKER;
        cancel_b.uid = a_bad2.op.uid;
        OpApplied a_cb;
        CHECK(host.apply_op(1, 203u, cancel_b, 2.2, a_cb, rej, nullptr, nullptr, &del_ex));
        CHECK(host.undo_depth(1) == 1u && host.state.markers.size() == 1u);
        CHECK(host.state.markers.count(a_real.op.uid) == 1u);
        CHECK(host.state.markers.count(a_bad2.op.uid) == 0u);

        CHECK(host.apply_op(1, 204u, undo_op, 2.3, a_undo, rej));
        CHECK(a_undo.op.kind == OP_DELETE_MARKER && a_undo.op.uid == a_real.op.uid);
        CHECK(host.state.markers.empty() && host.undo_depth(1) == 0u);
    }

    // SGA-34: Leader SetCaptainAsset with Lock Captain (res+0x14C != 0) routes through Native CommitHistory
    // so BLOB_RESOURCE syncs both captain_key and mbLockCaptain = 0 (and native Undo restores both).
    {
        CHECK(should_route_captain_set_native(true, true, true));
        CHECK(!should_route_captain_set_native(true, false, true));
        CHECK(!should_route_captain_set_native(false, true, true));
        CHECK(!should_route_captain_set_native(true, true, false));

        UndoRouter ur;
        ur.on_native_start(0u);
        // When routed native, h_SetCaptainAsset does NOT call mark_synced_gesture():
        CHECK(ur.on_commit_history(0u) == UndoRoute::Native);
        CHECK(ur.peek_undo(0u, true) == UndoRoute::Native);
    }

    // SGA-35: apply_terraform_props_blob only restores orig_parent when blob carried 0x00B2CCCB and failed to resolve.
    {
        // Switching from child theme (has_orig=true) to parentless base theme (had_prop=false, has_new=false):
        // must NOT restore orig_parent!
        CHECK(!should_restore_orig_terraform_parent(true, false, false));
        // Switching to a child theme whose parent resolved cleanly: must NOT restore orig_parent.
        CHECK(!should_restore_orig_terraform_parent(true, true, true));
        // Switching to a child theme whose custom mod parent is missing on receiver: MUST restore orig_parent.
        CHECK(should_restore_orig_terraform_parent(true, true, false));
        // Receiver had no orig_parent: never restores.
        CHECK(!should_restore_orig_terraform_parent(false, true, false));
    }
}

static void test_pass4_sga17_to_sga20_editor_fixes()
{
    // SGA-17 (a): Leader invalid Paste/Drop passes OpExtra::cancel_create = true, erasing its open
    // OP_CREATE_MARKER from history[leader].undo so Ctrl+Z never resurrects the cancelled marker.
    {
        HostEditor host;
        host.start_session(mk_key(0x901u), 400u, 1, 0, mk_key(0u), {}, 0);
        const uint8_t leader = 0;

        // Prior real edit A on Leader.
        OpData create_a = mk_create(1, 5.f, 5.f, 0.f);
        OpApplied a_real;
        OpReject rej;
        CHECK(host.apply_op(leader, 0, create_a, 1.0, a_real, rej));
        CHECK(host.undo_depth(leader) == 1u);

        // Leader starts Paste / invalid drop: CloneMarker creates B, then DeleteMarker cancels with cancel_create=true.
        OpData create_b = mk_create(2, 99.f, 99.f, 0.f);
        OpApplied a_bad;
        CHECK(host.apply_op(leader, 0, create_b, 1.1, a_bad, rej));
        CHECK(host.undo_depth(leader) == 2u && host.state.markers.size() == 2u);

        OpData cancel_b;
        cancel_b.kind = OP_DELETE_MARKER;
        cancel_b.uid = a_bad.op.uid;
        OpExtra del_ex;
        del_ex.cancel_create = true;
        OpApplied a_cancel;
        CHECK(host.apply_op(leader, 0, cancel_b, 1.15, a_cancel, rej, nullptr, nullptr, &del_ex));
        CHECK(host.undo_depth(leader) == 1u && host.redo_depth(leader) == 0u);
        CHECK(host.state.markers.size() == 1u && host.state.markers.count(a_real.op.uid) == 1u);

        // Next Ctrl+Z on Leader undoes real edit A (does NOT resurrect cancelled B!).
        OpData undo_op;
        undo_op.kind = OP_UNDO;
        OpApplied a_undo;
        CHECK(host.apply_op(leader, 0, undo_op, 1.2, a_undo, rej));
        CHECK(a_undo.op.kind == OP_DELETE_MARKER && a_undo.op.uid == a_real.op.uid);
        CHECK(host.state.markers.empty() && host.undo_depth(leader) == 0u);
    }

    // SGA-17 (b): Valid Paste folds same-gesture transform into OP_CREATE_MARKER so 1 Paste = 1 Undo
    // (Ctrl+Z deletes pasted marker immediately; Ctrl+Y recreates it directly at P_new, not P_old).
    {
        HostEditor host;
        host.start_session(mk_key(0x902u), 401u, 1, 0, mk_key(0u), {}, 0);
        const uint8_t leader = 0;

        OpData paste_create = mk_create(3, 10.f, 20.f, 0.f); // P_old
        OpApplied a_create;
        OpReject rej;
        CHECK(host.apply_op(leader, 0, paste_create, 2.0, a_create, rej));
        CHECK(host.undo_depth(leader) == 1u);

        // Fold P_new transform directly into the open OP_CREATE_MARKER undo entry.
        OpData xop;
        xop.kind = OP_TRANSFORM_MARKER;
        xop.uid = a_create.op.uid;
        xop.pos[0] = 45.f;
        xop.pos[1] = 55.f;
        xop.pos[2] = 2.f;
        xop.rot[3] = 1.f;
        xop.scale = 1.5f;
        OpExtra xex;
        xex.has_elevation = true;
        xex.elevation = 3.25f;
        OpApplied moved;
        CHECK(!host.fold_open_create_transform(1, xop, xex, moved));
        CHECK(host.fold_open_create_transform(leader, xop, xex, moved));
        CHECK(moved.rev == a_create.rev + 1 && moved.actor_undo_depth == 1);
        std::vector<OpApplied> ops;
        std::vector<OpExtra> extras;
        CHECK(host.ops_since(a_create.rev, ops, &extras));
        CHECK(ops.size() == 1 && ops[0].op.pos[0] == 45.f);
        CHECK(extras.size() == 1 && extras[0].has_elevation && extras[0].elevation == 3.25f);
        CHECK(host.undo_depth(leader) == 1u);

        // Single Ctrl+Z deletes pasted marker; single Ctrl+Y restores it at P_new (45, 55, 2, elev=3.25).
        OpData undo_op;
        undo_op.kind = OP_UNDO;
        OpApplied a_undo;
        CHECK(host.apply_op(leader, 0, undo_op, 2.1, a_undo, rej));
        CHECK(a_undo.op.kind == OP_DELETE_MARKER && a_undo.op.uid == a_create.op.uid);
        CHECK(host.state.markers.empty() && host.undo_depth(leader) == 0u && host.redo_depth(leader) == 1u);

        OpData redo_op;
        redo_op.kind = OP_REDO;
        OpApplied a_redo;
        OpExtra redo_ex;
        CHECK(host.apply_op(leader, 0, redo_op, 2.2, a_redo, rej, nullptr, nullptr, nullptr, &redo_ex));
        CHECK(a_redo.op.kind == OP_CREATE_MARKER && a_redo.op.uid == a_create.op.uid);
        CHECK(std::fabs(a_redo.op.pos[0] - 45.f) < 1e-4f && std::fabs(a_redo.op.pos[1] - 55.f) < 1e-4f);
        CHECK(redo_ex.has_elevation && std::fabs(redo_ex.elevation - 3.25f) < 1e-4f);
    }

    // SGA-18 + SGA-19: Follower Undo RemoveClass adopts newly restored class markers on Leader before
    // Pass C, and stale paced BLOB_RESOURCE (base_rev <= g_guest.state.rev) never overwrites newer
    // K_OP_APPLIED state or diverges Follower UIDs.
    {
        HostEditor host;
        GuestEditor guest;
        guest.my_id = 1;
        MarkerRec m1 = mk_marker(1, 0, 1.f, 2.f, 0.f);
        MarkerRec m2 = mk_marker(2, 5, 10.f, 20.f, 0.f);
        host.start_session(mk_key(0x903u), 402u, 1, 0, mk_key(0u), {m1, m2}, 0);

        // Follower removes class 5 -> Leader prunes class 5.
        auto pruned = host.on_class_removed(5);
        CHECK(pruned.size() == 1u && pruned[0] == 2u);
        CHECK(host.state.markers.size() == 1u);

        // Follower undoes RemoveClass and sends BLOB_RESOURCE containing class 5 marker m2:
        // class 5 was absent in pre_classes ({0}), so Leader adopts it with fresh next_uid before Pass C!
        MarkerRec restored = mk_marker(host.next_uid++, 5, 10.f, 20.f, 0.f);
        host.state.markers[restored.uid] = restored;
        host.bump_rev_snapshot_only();
        CHECK(host.state.markers.size() == 2u && host.state.markers.count(restored.uid) == 1u);

        // Leader broadcasts K_SNAPSHOT(rev=1) ahead of paced BLOB_RESOURCE(base_rev=1).
        auto snap = host.build_snapshot_chunks();
        CHECK(snap.size() == 1u && guest.on_snapshot_chunk(snap[0]));
        const uint32_t blob_base_rev = host.state.rev; // rev=1

        // While paced BLOB_RESOURCE(base_rev=1) is still draining, Leader commits rev=2 (new marker #4).
        OpData create_new = mk_create(0, 80.f, 90.f, 0.f);
        OpApplied a_new;
        OpReject rej;
        CHECK(host.apply_op(0, 0, create_new, 3.0, a_new, rej));
        std::vector<OpApplied> ready;
        guest.on_op_applied(a_new, ready);
        CHECK(guest.state.rev == 2u && guest.state.markers.size() == 3u);

        // When paced BLOB_RESOURCE(base_rev=1) arrives, base_rev <= guest.state.rev -> Follower reconciles
        // against authoritative guest.state (preserving rev=2 marker and exact Leader UIDs).
        CHECK(blob_base_rev <= guest.state.rev);
        CHECK(guest.state.markers.count(a_new.op.uid) == 1u);
        CHECK(guest.state.markers.count(restored.uid) == 1u);
    }

    // SGA-20: While native drag history is open, drag lease stays active and DeferredBlobQueue stays held.
    {
        DeferredBlobQueue dq;
        dq.enqueue(402u, adv_editor_ext::BLOB_RESOURCE, 0, {1, 2, 3, 4}, true, 1u);
        // Simulate local_drag_active() == true while is_native_history_open() is true.
        CHECK(dq.take_ready(/*has_active_drag=*/true).empty());
        CHECK(!dq.empty());
        // Once CommitHistory / CancelHistory closes native history, deferred blobs flush cleanly.
        auto ready = dq.take_ready(/*has_active_drag=*/false);
        CHECK(ready.size() == 1u && dq.empty());
    }
}

static void test_marker_uid_allocation()
{
    HostEditor host;
    host.start_session(mk_key(1), 1, 1, 0, {}, {mk_marker(1, 12, 0, 0, 0)});
    OpApplied a;
    OpReject r;
    auto op = mk_create(8, 1, 2, 3);
    op.uid = UINT32_MAX;
    CHECK(host.apply_op(1, 1, op, 1, a, r));
    CHECK(a.op.uid == 2);
    op.uid = 0;
    CHECK(host.apply_op(1, 2, op, 2, a, r));
    CHECK(host.apply_op(1, 3, op, 3, a, r));
    CHECK(host.state.markers.size() == 4 && host.state.markers.at(1).class_id == 12);
    op.uid = 1;
    CHECK(!apply_concrete_op(host.state, op));
    CHECK(host.state.markers.at(1).class_id == 12);

    // A snapshot can also end exactly on the wrap boundary.
    host.start_session(mk_key(2), 2, 1, 0, {}, {mk_marker(1, 12, 0, 0, 0), mk_marker(UINT32_MAX, 7, 0, 0, 0)});
    op.uid = 0;
    CHECK(host.apply_op(0, 1, op, 1, a, r) && a.op.uid == 2);

    host.start_session(mk_key(3), 3, 1, 0, {}, {mk_marker(1, 12, 0, 0, 0)});
    host.next_uid = UINT32_MAX;
    auto ids = rebind_draft_markers(host.state, nullptr, host.next_uid,
                                    {mk_marker(0, 12, 0, 0, 0), mk_marker(0, 6, 0, 0, 0), mk_marker(0, 7, 0, 0, 0)},
                                    {}, 1, 0, {});
    CHECK(ids.size() == 3 && ids[0] == 1 && ids[1] == UINT32_MAX && ids[2] == 2);
    CHECK(host.state.markers.size() == 3);
    CHECK(host.next_uid == 3);

    // A live pre-wrap marker must not drag the allocator back to the end
    // once the UINT32_MAX marker disappears from the reloaded draft.
    host.start_session(mk_key(4), 4, 1, 0, {}, {mk_marker(UINT32_MAX - 1, 1, 0, 0, 0)});
    ids = rebind_draft_markers(host.state, nullptr, host.next_uid,
                               {mk_marker(0, 1, 0, 0, 0), mk_marker(0, 2, 0, 0, 0), mk_marker(0, 3, 0, 0, 0)},
                               {}, 1, 0, {});
    CHECK(ids.size() == 3 && ids[1] == UINT32_MAX && ids[2] == 1 && host.next_uid == 2);
    rebind_draft_markers(host.state, nullptr, host.next_uid, {mk_marker(0, 1, 0, 0, 0)}, {}, 1, 0, {});
    ids = rebind_draft_markers(host.state, nullptr, host.next_uid,
                               {mk_marker(0, 1, 0, 0, 0), mk_marker(0, 4, 0, 0, 0)}, {}, 1, 0, {});
    CHECK(ids.size() == 2 && ids[1] == 2 && host.next_uid == 3);
}

static void test_guest_add_act_marker_undo()
{
    HostEditor host;
    GuestEditor guest;
    guest.my_id = 2;
    host.start_session(mk_key(7), 7, 2, 1, {}, {}, 1);
    CHECK(guest.on_snapshot_chunk(host.build_snapshot_chunks().front()));
    OpApplied a;
    OpReject r;
    std::vector<OpApplied> ready;
    auto submit = [&](const OpData& op) {
        if (!host.apply_op(2, host.state.rev + 1, op, 1, a, r))
            return false;
        guest.on_op_applied(a, ready);
        return ready.size() == 1;
    };
    auto create = mk_create(3, 1, 2, 3);
    create.act = 1;
    CHECK(submit(create));
    OpData add, undo, redo;
    add.kind = OP_ADD_ACT;
    add.act = 1;
    undo.kind = OP_UNDO;
    redo.kind = OP_REDO;
    CHECK(submit(add));
    CHECK(guest.my_undo_depth == 1 && host.undo_depth(2) == 1);
    CHECK(submit(undo));
    CHECK(host.state.markers.empty() && guest.state.markers.empty());
    CHECK(guest.my_undo_depth == 0 && guest.state.num_acts == 3);
    CHECK(submit(redo));
    CHECK(host.state.markers.at(1).act == 2 && guest.state.markers.at(1).act == 2);
}

static void test_guest_insert_preserves_other_authors()
{
    HostEditor host;
    OpApplied a;
    OpReject r;
    OpData add, undo, redo;
    add.kind = OP_ADD_ACT;
    undo.kind = OP_UNDO;
    redo.kind = OP_REDO;
    host.start_session(mk_key(7), 7, 1, 0, {}, {}, 0);
    auto create = mk_create(3, 1, 2, 3);
    CHECK(host.apply_op(0, 1, create, 1, a, r));
    add.act = 1;
    CHECK(host.apply_op(1, 1, add, 2, a, r));
    CHECK(host.apply_op(0, 2, undo, 3, a, r));
    CHECK(host.state.markers.empty() && host.state.num_acts == 2);
    CHECK(host.apply_op(0, 3, redo, 4, a, r));
    CHECK(host.state.markers.at(1).act == 0);

    // A middle insertion shifts both an existing marker and a pending Redo.
    create.act = 1;
    CHECK(host.apply_op(0, 4, create, 5, a, r));
    CHECK(host.apply_op(2, 1, create, 6, a, r));
    CHECK(host.apply_op(2, 2, undo, 7, a, r));
    CHECK(host.apply_op(1, 2, add, 8, a, r));
    CHECK(host.apply_op(0, 5, undo, 9, a, r));
    CHECK(host.apply_op(0, 6, redo, 10, a, r));
    CHECK(host.apply_op(2, 3, redo, 11, a, r));
    CHECK(host.state.markers.at(2).act == 2);
    CHECK(host.state.markers.count(3) && host.state.markers.at(3).act == 2);
}

static void test_concurrent_undo_conflicts()
{
    HostEditor host;
    OpApplied a;
    OpReject r;
    OpData undo, redo, add;
    undo.kind = OP_UNDO;
    redo.kind = OP_REDO;
    add.kind = OP_ADD_ACT;
    add.act = 1;

    // Player 2 inserts before player 1's act. The inverse at index 1 now deletes the wrong act.
    host.start_session(mk_key(1), 1, 1, 0, {}, {}, 1);
    CHECK(host.apply_op(1, 1, add, 1, a, r));
    host.leader_id = 2; // Both structural edits must be undoable for this layout round trip.
    CHECK(host.apply_op(2, 1, add, 2, a, r));
    host.leader_id = 1;
    CHECK(!host.apply_op(2, 2, undo, 3, a, r) && r.reason == REJECT_INVALID);
    CHECK(!host.apply_op(1, 2, undo, 3, a, r) && r.reason == REJECT_INVALID);
    CHECK(host.state.num_acts == 3 && host.state.rev == 2 && host.undo_depth(1) == 1);
    // Exercise the layout round trip with permission to delete on each inverse.
    host.leader_id = 2;
    CHECK(host.apply_op(2, 2, undo, 4, a, r));
    host.leader_id = 1;
    CHECK(host.apply_op(1, 3, undo, 5, a, r) && host.state.num_acts == 1);
    CHECK(!host.apply_op(2, 3, redo, 6, a, r));
    CHECK(host.apply_op(1, 4, redo, 7, a, r));
    CHECK(host.apply_op(2, 4, redo, 8, a, r) && host.state.num_acts == 3);

    // A released lease allows a new move, not an older inverse over that move.
    host.start_session(mk_key(2), 2, 1, 0, {}, {mk_marker(1, 2, 0, 0, 0)});
    CHECK(host.apply_op(1, 1, mk_xform(1, 12, 0, 0), 1, a, r));
    CHECK(host.apply_op(2, 1, mk_xform(1, 42, 0, 0), 7, a, r));
    CHECK(!host.apply_op(1, 2, undo, 12, a, r) && r.reason == REJECT_INVALID);
    CHECK(host.state.markers.at(1).pos[0] == 42 && host.state.rev == 2 && host.undo_depth(1) == 1);
    CHECK(host.apply_op(2, 2, undo, 13, a, r));
    CHECK(host.apply_op(1, 3, undo, 14, a, r));
    CHECK(!host.apply_op(2, 3, redo, 15, a, r));
    CHECK(host.apply_op(1, 4, redo, 16, a, r));
    CHECK(host.apply_op(2, 4, redo, 17, a, r));
    CHECK(host.state.markers.at(1).pos[0] == 42);

    host.start_session(mk_key(3), 3, 1, 0, {}, {});
    CHECK(host.apply_op(1, 1, mk_create(1, 0, 0, 0), 1, a, r));
    const OpExtra raised{true, 8.f};
    CHECK(host.apply_op(2, 1, mk_xform(1, 0, 0, 0), 2, a, r, nullptr, nullptr, &raised));
    CHECK(!host.apply_op(1, 2, undo, 3, a, r)); // preserve another player's elevation-only edit
    CHECK(host.state.elevation_of(1) == 8.f);
}

static void test_deleted_act_resource_conflict()
{
    HostEditor host;
    OpApplied a;
    OpReject r;
    OpData del, undo, redo;
    del.kind = OP_DELETE_ACT;
    del.act = 1;
    undo.kind = OP_UNDO;
    redo.kind = OP_REDO;
    const std::vector<uint8_t> before = {1, 2, 3};
    std::vector<uint8_t> restore;

    host.start_session(mk_key(1), 11, 3, 2, {}, {}, 1);
    CHECK(host.apply_op(1, 1, del, 1, a, r, &before));
    const uint32_t queued_rev = host.state.rev;
    CHECK(host.can_restore_act(11, queued_rev));
    CHECK(!host.can_restore_act(10, queued_rev));
    host.bump_rev_snapshot_only(); // A peer's BLOB_RESOURCE changed goals in the remaining acts.
    CHECK(!host.can_restore_act(11, queued_rev) && !host.can_restore_act(11, host.state.rev));
    CHECK(!host.apply_op(1, 2, undo, 2, a, r, nullptr, &restore));
    CHECK(r.reason == REJECT_INVALID && restore.empty());
    CHECK(host.state.num_acts == 2 && host.state.rev == 2 && host.undo_depth(1) == 1 && host.redo_depth(1) == 0);

    // A marker-only edit is safe because the reload reconciles authoritative markers.
    host.start_session(mk_key(2), 12, 3, 2, {}, {}, 1);
    CHECK(host.apply_op(1, 1, del, 1, a, r, &before));
    CHECK(host.apply_op(2, 1, mk_create(3, 1, 2, 3), 2, a, r));
    CHECK(host.apply_op(1, 2, undo, 3, a, r, nullptr, &restore));
    CHECK(restore == before && host.state.num_acts == 3 && host.state.markers.size() == 1);
    host.bump_rev_snapshot_only(false); // The native reload of our own Undo.
    CHECK(host.apply_op(1, 3, redo, 4, a, r));
    CHECK(host.can_restore_act(12, host.state.rev));
    host.bump_rev_snapshot_only();
    CHECK(!host.apply_op(1, 4, undo, 5, a, r, nullptr, &restore));
    CHECK(host.state.num_acts == 2 && host.undo_depth(1) == 1 && restore.empty());
}

static void test_act_resource_undo()
{
    HostEditor host;
    OpApplied a;
    OpReject r;
    OpData add, del, undo;
    add.kind = OP_ADD_ACT;
    del.kind = OP_DELETE_ACT;
    add.act = del.act = 1;
    undo.kind = OP_UNDO;

    // A teammate added a goal to the new act. Inverting AddAct would delete it.
    host.start_session(mk_key(1), 1, 1, 0, {}, {}, 1);
    CHECK(host.apply_op(1, 1, add, 1, a, r));
    host.bump_rev_snapshot_only();
    CHECK(!host.apply_op(1, 2, undo, 2, a, r) && r.reason == REJECT_INVALID);
    CHECK(host.state.num_acts == 2 && host.undo_depth(1) == 1 && !host.redo_depth(1));

    // A follower's inverse must not bypass the leader-only DeleteAct rule.
    host.start_session(mk_key(2), 2, 1, 0, {}, {}, 1);
    CHECK(host.apply_op(2, 1, add, 1, a, r));
    CHECK(host.undo_depth(2) == 0);
    CHECK(!host.apply_op(2, 2, undo, 2, a, r) && r.reason == REJECT_NOTHING_TO_UNDO);
    CHECK(host.state.num_acts == 2);

    // A failed serialization is an empty vector (or no snapshot at all).
    host.start_session(mk_key(3), 3, 3, 0, {}, {}, 1);
    const std::vector<uint8_t> failed;
    CHECK(!host.apply_op(1, 1, del, 1, a, r, &failed) && r.reason == REJECT_INVALID);
    CHECK(!host.apply_op(1, 2, del, 2, a, r) && r.reason == REJECT_INVALID);
    CHECK(host.state.num_acts == 3 && host.state.rev == 0 && !host.undo_depth(1));

    // The leader undoes a native goal edit back to the post-delete resource.
    host.start_session(mk_key(4), 4, 3, 0, {}, {}, 1);
    const std::vector<uint8_t> before = {1, 2, 3};
    CHECK(host.apply_op(1, 1, del, 1, a, r, &before));
    const std::vector<uint8_t> after = {1, 3};
    const uint32_t crc = adv_editor_ext::crc32_bytes(after.data(), after.size());
    host.remember_act_resource(after.size(), crc);
    host.bump_rev_snapshot_only(); // Native goal edit
    CHECK(!host.can_restore_act(4, host.state.rev));
    host.bump_rev_snapshot_only(true, {after.size(), crc ^ 1}); // A different goal
    CHECK(!host.can_restore_act(4, host.state.rev));
    host.bump_rev_snapshot_only(true, {after.size(), crc}); // Native Undo
    CHECK(host.can_restore_act(4, host.state.rev));
    std::vector<uint8_t> restored;
    CHECK(host.apply_op(1, 2, undo, 2, a, r, nullptr, &restored));
    CHECK(restored == before && host.state.num_acts == 3);
}

static void test_act_restore_after_marker_and_goal_undo()
{
    HostEditor host;
    host.start_session(mk_key(8), 8, 3, 0, {}, {}, 1);
    OpApplied a;
    OpReject r;
    OpData del, undo;
    del.kind = OP_DELETE_ACT;
    del.act = 1;
    undo.kind = OP_UNDO;
    const std::vector<uint8_t> before = {1, 2, 3}, after = {1, 3}, with_marker = {1, 3, 7};
    const uint32_t crc = adv_editor_ext::crc32_bytes(after.data(), after.size());
    CHECK(host.apply_op(1, 1, del, 1, a, r, &before));
    host.remember_act_resource(after.size(), crc);
    CHECK(host.apply_op(1, 2, mk_create(7, 0, 0, 0), 2, a, r));
    host.bump_rev_snapshot_only(); // Edit a goal, then undo it while the marker still exists.
    const uint32_t marker_crc = adv_editor_ext::crc32_bytes(with_marker.data(), with_marker.size());
    host.bump_rev_snapshot_only(true, {with_marker.size(), marker_crc});
    CHECK(host.apply_op(1, 3, undo, 3, a, r) && host.state.markers.empty());

    // A different current resource must not replace the post-delete fingerprint.
    const auto rev = host.state.rev;
    CHECK(host.matches_act_restore_target(8, rev) && !host.can_restore_act(8, rev));
    CHECK(!host.matches_act_restore_target(8, rev - 1));
    host.remember_act_resource(after.size(), crc ^ 1);
    CHECK(!host.can_restore_act(8, rev));
    host.remember_act_resource(after.size() + 1, crc);
    CHECK(!host.can_restore_act(8, rev));
    host.remember_act_resource(after.size(), crc);
    CHECK(!host.can_restore_act(8, rev - 1));
    CHECK(host.can_restore_act(8, rev));
    std::vector<uint8_t> restored;
    CHECK(host.apply_op(1, 4, undo, 4, a, r, nullptr, &restored));
    CHECK(restored == before && host.state.num_acts == 3 && host.state.markers.empty());
}

static void test_marker_history_layout_and_reload()
{
    HostEditor host;
    OpApplied a;
    OpReject r;
    OpData add, undo, redo;
    add.kind = OP_ADD_ACT;
    add.act = 1;
    undo.kind = OP_UNDO;
    redo.kind = OP_REDO;

    // A create cannot be undone if the matching Redo would restore into a different layout.
    host.start_session(mk_key(1), 1, 1, 0, {}, {}, 2);
    CHECK(host.apply_op(1, 1, mk_create(3, 1, 2, 3), 1, a, r));
    CHECK(host.apply_op(2, 1, add, 2, a, r));
    CHECK(!host.apply_op(1, 2, undo, 3, a, r) && r.reason == REJECT_INVALID);
    CHECK(host.state.markers.count(1) && host.undo_depth(1) == 1 && host.redo_depth(1) == 0);
    CHECK(host.apply_op(2, 2, undo, 4, a, r));
    CHECK(host.apply_op(1, 3, undo, 5, a, r) && host.state.markers.empty());
    CHECK(host.apply_op(1, 4, redo, 6, a, r) && host.state.markers.count(1));

    // Invalid optional elevation was never applied. Undo must compare with the inherited value.
    host.start_session(mk_key(2), 2, 1, 0, {}, {mk_marker(1, 1, 0, 0, 0)});
    host.state.marker_elevations[1] = 3.f;
    OpExtra bad{true, std::numeric_limits<float>::quiet_NaN()}, applied;
    CHECK(host.apply_op(1, 1, mk_xform(1, 1, 2, 3), 1, a, r, nullptr, nullptr, &bad, &applied));
    CHECK(!applied.has_elevation && !host.history.at(1).undo.back().forward_extra.has_elevation);
    CHECK(host.state.elevation_of(1) == 3.f);
    CHECK(host.apply_op(1, 2, undo, 2, a, r) && host.state.markers.at(1).pos[0] == 0.f);
    CHECK(host.apply_op(1, 3, redo, 3, a, r) && host.state.elevation_of(1) == 3.f);

    // The native resource round trip can round every component and flip the quaternion sign.
    host.start_session(mk_key(3), 3, 1, 0, {}, {});
    auto create = mk_create(1, 8192.f, 2, 3);
    create.rot[0] = 0.6f;
    create.rot[3] = 0.8f;
    const OpExtra raised{true, 9.f};
    CHECK(host.apply_op(1, 1, create, 1, a, r, nullptr, nullptr, &raised));
    auto reloaded = host.state.markers.at(1);
    reloaded.pos[0] = std::nextafter(create.pos[0], 9000.f);
    reloaded.scale = std::nextafter(create.scale, 2.f);
    reloaded.rot[0] = -std::nextafter(create.rot[0], 1.f);
    reloaded.rot[3] = -create.rot[3];
    rebind_draft_markers(host.state, nullptr, host.next_uid, {reloaded},
                         {std::nextafter(raised.elevation, 10.f)}, 1, 0, {});
    host.bump_rev_snapshot_only();
    CHECK(host.apply_op(1, 2, undo, 2, a, r) && host.state.markers.empty());
    CHECK(host.apply_op(1, 3, redo, 3, a, r) && host.state.markers.count(1));
    host.state.markers.at(1).rot[0] *= -1.f;
    CHECK(!host.apply_op(1, 4, undo, 4, a, r) && r.reason == REJECT_INVALID);
}

static void test_bug2149_undo_delete_act_maps_new_markers()
{
    const std::vector<uint8_t> pre_blob = {0x53, 0x43, 0x45, 0x4E, 0x10, 0x20, 0x30};

    auto verify_case = [&](uint32_t sid, uint8_t num_acts, uint8_t del_idx, uint8_t start_cur_act,
                           const std::vector<uint8_t>& existing_acts,
                           const std::vector<std::pair<uint8_t, uint8_t>>& new_compacted_to_expected,
                           bool delete_one_existing = false, bool check_redo_undo_cycle = false) {
        HostEditor host;
        GuestEditor guest;
        guest.my_id = 1u;
        std::vector<MarkerRec> init;
        init.reserve(existing_acts.size());
        for (size_t i = 0; i < existing_acts.size(); i++) {
            MarkerRec m = mk_marker((uint32_t)(i + 1), 5, (float)i, 0.f, 0.f);
            m.act = existing_acts[i];
            init.push_back(m);
        }
        host.start_session(mk_key(sid), sid, num_acts, start_cur_act, mk_key(0xAAu), init, 0u);
        for (const auto& chunk : host.build_snapshot_chunks())
            guest.on_snapshot_chunk(chunk);
        CHECK(guest.synced && guest.state.num_acts == num_acts && guest.state.markers.size() == existing_acts.size());

        OpApplied a;
        OpReject r;
        std::vector<OpApplied> ready;
        uint32_t cid = 1u;

        OpData del;
        del.kind = OP_DELETE_ACT;
        del.act = del_idx;
        CHECK(host.apply_op(0u, cid++, del, 1.0, a, r, &pre_blob));
        guest.on_op_applied(a, ready);
        CHECK(ready.size() == 1 && host.state.num_acts == (uint8_t)(num_acts - 1));

        // Optionally delete the last pre-existing marker after act deletion to ensure Undo never resurrects it.
        const uint32_t deleted_existing_uid =
            (delete_one_existing && !existing_acts.empty()) ? (uint32_t)existing_acts.size() : 0u;
        if (deleted_existing_uid != 0u) {
            OpData del_m;
            del_m.kind = OP_DELETE_MARKER;
            del_m.uid = deleted_existing_uid;
            CHECK(host.apply_op(1u, cid++, del_m, 1.5, a, r));
            guest.on_op_applied(a, ready);
            CHECK(ready.size() == 1 && !host.state.markers.count(deleted_existing_uid));
        }

        // Follower places new markers on surviving compacted acts.
        std::vector<std::pair<uint32_t, uint8_t>> created_expected;
        for (size_t i = 0; i < new_compacted_to_expected.size(); i++) {
            OpData cr = mk_create(5, 10.f + (float)i, 1.f, 0.f);
            cr.act = new_compacted_to_expected[i].first;
            CHECK(host.apply_op(1u, cid++, cr, 2.0 + 0.1 * (double)i, a, r));
            guest.on_op_applied(a, ready);
            CHECK(ready.size() == 1);
            CHECK(host.state.markers.at(a.op.uid).act == new_compacted_to_expected[i].first);
            created_expected.push_back({a.op.uid, new_compacted_to_expected[i].second});
        }

        auto run_undo_and_verify = [&](double t) {
            OpData undo;
            undo.kind = OP_UNDO;
            std::vector<uint8_t> restored;
            CHECK(host.can_restore_act(sid, host.state.rev));
            CHECK(host.apply_op(0u, cid++, undo, t, a, r, nullptr, &restored));
            CHECK(restored == pre_blob);
            CHECK(host.state.num_acts == num_acts && host.state.current_act == start_cur_act);
            // Guest first receives K_OP_APPLIED, then host bumps rev on resource reload and publishes snapshot chunks.
            guest.on_op_applied(a, ready);
            CHECK(ready.size() == 1);

            host.bump_rev_snapshot_only(false);
            auto chunks = host.build_snapshot_chunks();
            CHECK(!chunks.empty());
            std::map<uint32_t, uint8_t> chunk_acts;
            bool snap_done = false;
            for (const auto& ch : chunks) {
                for (const auto& rec : ch.markers)
                    chunk_acts[rec.uid] = rec.act;
                snap_done = guest.on_snapshot_chunk(ch);
            }
            CHECK(snap_done && guest.state.rev == host.state.rev);
            CHECK(guest.state.num_acts == num_acts && guest.state.current_act == start_cur_act);
            CHECK(chunk_acts.size() == host.state.markers.size());
            CHECK(guest.state.markers.size() == host.state.markers.size());

            for (size_t i = 0; i < existing_acts.size(); i++) {
                uint32_t uid = (uint32_t)(i + 1);
                if (uid == deleted_existing_uid) {
                    CHECK(!host.state.markers.count(uid));
                    CHECK(!chunk_acts.count(uid));
                    CHECK(!guest.state.markers.count(uid));
                    continue;
                }
                CHECK(host.state.markers.at(uid).act == existing_acts[i]);
                CHECK(chunk_acts.at(uid) == existing_acts[i]);
                CHECK(guest.state.markers.at(uid).act == existing_acts[i]);
            }
            for (const auto& [uid, exp_act] : created_expected) {
                CHECK(host.state.markers.at(uid).act == exp_act);
                CHECK(chunk_acts.at(uid) == exp_act);
                CHECK(guest.state.markers.at(uid).act == exp_act);
            }
        };

        run_undo_and_verify(3.0);

        if (check_redo_undo_cycle) {
            OpData redo;
            redo.kind = OP_REDO;
            CHECK(host.apply_op(0u, cid++, redo, 4.0, a, r));
            guest.on_op_applied(a, ready);
            CHECK(ready.size() == 1 && host.state.num_acts == (uint8_t)(num_acts - 1));
            for (size_t i = 0; i < created_expected.size(); i++) {
                uint32_t uid = created_expected[i].first;
                CHECK(host.state.markers.at(uid).act == new_compacted_to_expected[i].first);
            }
            run_undo_and_verify(5.0);
        }
    };

    // Regression: 3-act draft, delete first act (0), follower creates markers on compacted acts 0 (orig 1) and 1 (orig 2).
    verify_case(214901u, 3, 0, 1, {0, 1, 2}, {{0, 1}, {1, 2}}, false, true);
    // Regression boundary: 2-act draft, delete first act (0), follower creates marker on compacted act 0 (orig 1).
    verify_case(214902u, 2, 0, 1, {0, 1}, {{0, 1}}, false, true);
    // Adjacent controls: middle act deletion on 3-act and 4-act drafts (must map once, never double-shift).
    verify_case(214903u, 3, 1, 2, {0, 1, 2}, {{0, 0}, {1, 2}}, false, true);
    verify_case(214904u, 4, 1, 2, {0, 1, 2, 3}, {{0, 0}, {1, 2}, {2, 3}}, true, true);
    // Adjacent control: last act deletion on 3-act draft.
    verify_case(214905u, 3, 2, 1, {0, 1, 2}, {{0, 0}, {1, 1}}, false, true);
    // Multi-chunk snapshot (> kMaxMarkersPerChunk = 16) after deleting first act (0).
    std::vector<uint8_t> many_existing(18, 1);
    many_existing[0] = 0;
    many_existing[17] = 2;
    verify_case(214906u, 3, 0, 1, many_existing, {{0, 1}, {0, 1}, {1, 2}}, false, false);
}

// P0-7: Elevated GA marker caps (>= 4096) must clamp chunk_total in size_t before narrowing to uint8_t
// so 4096 (256 chunks) and 8192 (512 chunks) never wrap to 0 chunks.
static void test_p0_7_elevated_marker_snapshot_chunks()
{
    const size_t counts[] = {0u, 1u, 1024u, 1025u, 4095u, 4096u, 4097u, 8192u};
    for (size_t count : counts) {
        HostEditor host;
        host.max_markers = 8192u;
        std::vector<MarkerRec> init;
        init.reserve(count);
        for (size_t i = 0; i < count; ++i)
            init.push_back(mk_marker((uint32_t)(i + 1u), 0, (float)i, 0.f, 0.f));

        wire::Key3 dk = mk_key(0x70070000u + (uint32_t)count, 0x030BDEE3u, 0x408A0000u);
        host.start_session(dk, 0x7007u, 1, 0, mk_key(0x100u), init);
        CHECK(host.state.markers.size() == count);

        auto chunks = host.build_snapshot_chunks();
        const size_t expected_chunks =
            count == 0u ? 1u
                        : std::min<size_t>((count + kMaxMarkersPerChunk - 1u) / kMaxMarkersPerChunk, kMaxChunks);
        const size_t expected_markers = std::min<size_t>(count, (size_t)kMaxChunks * kMaxMarkersPerChunk);

        CHECK(chunks.size() == expected_chunks);
        size_t total_markers = 0u;
        GuestEditor guest;
        guest.my_id = 1;
        for (size_t ci = 0; ci < chunks.size(); ++ci) {
            CHECK(chunks[ci].chunk_idx == (uint8_t)ci);
            CHECK(chunks[ci].chunk_total == (uint8_t)expected_chunks);
            CHECK(chunks[ci].markers.size() <= kMaxMarkersPerChunk);
            total_markers += chunks[ci].markers.size();
            const bool done = guest.on_snapshot_chunk(chunks[ci]);
            CHECK(done == (ci + 1u == chunks.size()));
        }
        CHECK(total_markers == expected_markers);
        CHECK(guest.synced);
        CHECK(guest.state.markers.size() == expected_markers);
    }
}

int main()
{
    test_p0_7_elevated_marker_snapshot_chunks();
    test_bug2149_undo_delete_act_maps_new_markers();
    test_marker_history_layout_and_reload();
    test_act_resource_undo();
    test_act_restore_after_marker_and_goal_undo();
    test_deleted_act_resource_conflict();
    test_guest_add_act_marker_undo();
    test_guest_insert_preserves_other_authors();
    test_concurrent_undo_conflicts();
    test_marker_uid_allocation();
    test_family_gating();
    test_leases_conflict_and_expiry();
    test_host_ops_and_per_player_undo_redo();
    test_snapshot_chunking_and_guest_reconciliation();
    test_wire_roundtrips_and_bounds();
    test_session_reset_and_guest_resync();
    test_drag_lease_release_on_commit_and_settle();
    test_lease_deny_and_op_reject_snapback();
    test_undo_router_mixed_synced_and_native();
    test_playtest_then_save_as_accepts_new_draft_key();
    test_editor_leader_election_and_guest_to_guest();
    test_editor_ext_blob_sync_and_wire();
    test_multi_blob_assembler_echo_and_hardening();
    test_v0873_bug1739_1740_editor_hardening();
    test_v0875_bug1790_ops_since_contiguity_and_testplay_flush();
    test_v0882_bug1816_editor_design();
    test_bug6_leader_native_resource_rev_bump_and_bug7_follower_can_undo_redo();
    test_p0_21_synced_commit_history_action();
    test_p2_08_marker_pool_ui_entry_gate();
    test_pass2_ga_editor_audit_fixes();
    test_pass3_sga_editor_fixes();
    test_pass4_sga17_to_sga20_editor_fixes();
    printf("adv_editor_tests: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
