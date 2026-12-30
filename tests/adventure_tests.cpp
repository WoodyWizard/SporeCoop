// Native unit tests for co-op Galactic Adventures (WP-A of 0.7.99, BUG-1474 / BUG-0793):
//   - marker + class signature determinism
//   - E-A HostJournal / GuestJournal ordering, deduplication, late join replay, Replay reset, outcome hold
//   - E-B ActorPairing (marker, class) within 12 m, 5 s unpaired expiry, stream timeout AI handback
//   - per-captain puppet scale (1.0x vs legacy 1.15x fallback)
//   - wire/adventure.h roundtrips, strict prefix truncation rejection, invalid value rejection
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <vector>

#include "adventure_logic.h"
#include "wire/adventure.h"

#define MIRROR_FX_RULES_ONLY
#include "mirror_fx.cpp"

static bool g_test_fx_is_leader = false;
bool adventure::fx_is_leader() { return g_test_fx_is_leader; }

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

template <class T>
static std::vector<uint8_t> encode_msg(const T& m)
{
    net::Writer w;
    m.write(w);
    return w.data;
}

template <class T>
static void check_roundtrip_and_prefixes(const T& m)
{
    auto bytes = encode_msg(m);
    CHECK(!bytes.empty());
    net::Reader r(bytes.data(), bytes.size());
    T out;
    CHECK(out.read(r));
    CHECK(r.left() == 0);
    CHECK(encode_msg(out) == bytes);
    // Every strict prefix must be rejected
    for (size_t k = 0; k < bytes.size(); k++) {
        net::Reader rp(bytes.data(), k);
        T tmp;
        CHECK(!tmp.read(rp));
    }
}

static void test_marker_sig()
{
    printf("adventure: marker + class signature determinism\n");
    uint8_t m1[0x24] = {};
    uint8_t m2[0x24] = {};
    m1[4] = 0x11;
    m2[4] = 0x11;
    uint32_t s1 = adventure::marker_sig(m1, 3);
    uint32_t s2 = adventure::marker_sig(m2, 3);
    CHECK(s1 != 0 && s1 == s2);
    // Different class or marker bytes yield different signatures
    CHECK(adventure::marker_sig(m1, 4) != s1);
    m2[4] = 0x22;
    CHECK(adventure::marker_sig(m2, 3) != s1);
    // Null marker (wave spawner creature) still produces deterministic non-zero hash per class
    uint32_t n0 = adventure::marker_sig(nullptr, 2);
    uint32_t n1 = adventure::marker_sig(nullptr, 2);
    uint32_t n2 = adventure::marker_sig(nullptr, 5);
    CHECK(n0 != 0 && n0 == n1 && n0 != n2);
}

static void test_journal_and_late_join()
{
    printf("adventure: E-A host journal, ordered guest replay, late join, replay reset, outcome hold\n");
    using namespace adventure;
    wire::Key3 mission{{0xBF0CE0D0u, 0x366A930Du, 0x408A0000u}};

    HostJournal hj;
    hj.start_run(mission, 0x101u, 0);
    CHECK(hj.active() && hj.run_id == 0x101u && hj.next_seq == 0 && hj.current_act == 0);

    // A party wipe received before the frame tick queues ApplyOutcome while the native game is still playing.
    HostJournal wipe;
    wipe.start_run(mission, 0x102u, 1);
    CHECK(wipe.commit_outcome(6));
    CHECK(!wipe.needs_restart(1, 3, true));
    CHECK(wipe.needs_restart(0, 3, true)); // native act rewind is still a restart
    CHECK(!wipe.needs_restart(1, 6));
    CHECK(wipe.needs_restart(1, 3, false)); // fresh play after failure has been applied
    CHECK(wipe.outcome == 6 && wipe.entries.back().outcome_state == 6);

    // Goal credit in act 0, slot 0 (1/2, then duplicate ignored, then 2/2)
    wire::adventure::GoalData g0{0, 0, 2, 7, 0, 2, 0, 1};
    const JournalEntry* e1 = hj.commit_goal(g0);
    CHECK(e1 && e1->seq == 1 && e1->goal.count == 1);
    CHECK(hj.commit_goal(g0) == nullptr); // duplicate count 1 ignored
    g0.count = 2;
    const JournalEntry* e2 = hj.commit_goal(g0);
    CHECK(e2 && e2->seq == 2 && e2->goal.count == 2);

    // Act transition 0 -> 1
    const JournalEntry* e3 = nullptr;
    CHECK(hj.commit_act(1, &e3) == HostJournal::ActResult::Committed && e3 && e3->seq == 3 && e3->act == 1);
    CHECK(hj.commit_act(1, &e3) == HostJournal::ActResult::Ignored);

    // Goal credit in act 1 + building death
    wire::adventure::GoalData g1{1, 1, 3, 12, 0, 1, 0, 1};
    const JournalEntry* e4 = hj.commit_goal(g1);
    CHECK(e4 && e4->seq == 4 && e4->goal.act == 1 && e4->goal.slot == 1);
    const JournalEntry* e5 = hj.commit_death(0xAABBCCDDu, 1);
    CHECK(e5 && e5->seq == 5 && e5->deaths == 1);
    CHECK(hj.commit_death(0xAABBCCDDu, 1) == nullptr); // monotonic dedupe

    // Outcome sealing: first 5/6 wins, invalid states rejected, further goals blocked
    CHECK(hj.commit_outcome(4) == nullptr);
    const JournalEntry* e6 = hj.commit_outcome(5);
    CHECK(e6 && e6->seq == 6 && e6->outcome_state == 5);
    CHECK(hj.commit_outcome(6) == nullptr); // already sealed
    wire::adventure::GoalData g_after{1, 2, 1, 0, 0, 1, 0, 1};
    CHECK(hj.commit_goal(g_after) == nullptr); // sealed

    CHECK(!hj.needs_restart(1, 5));
    CHECK(hj.needs_restart(1, 3));
    CHECK(hj.needs_restart(0, 3));
    // Backwards act triggers Replay reset signal
    CHECK(hj.commit_act(0) == HostJournal::ActResult::ResetNeeded);

    // Late join: guest joins after seq 6 with last_seq = 0
    auto all = hj.entries_after(0);
    CHECK(all.size() == 6);
    auto tail = hj.entries_after(3);
    CHECK(tail.size() == 3 && tail[0].seq == 4 && tail[2].seq == 6);

    // Guest out-of-order enqueue + ordered drain with act jump
    GuestJournal gj;
    CHECK(gj.on_welcome(mission, 0x101u, 1, 3, 6));
    CHECK(!gj.on_welcome(mission, 0x101u, 1, 3, 6)); // same run: does not reset

    // Enqueue out of order: 6, 4, 3, 5, 2, 1
    CHECK(gj.enqueue(all[5]));
    CHECK(gj.enqueue(all[3]));
    CHECK(gj.enqueue(all[2]));
    CHECK(gj.enqueue(all[4]));
    CHECK(gj.enqueue(all[1]));
    // Before seq 1 arrives, nothing fires (strict sequence order)
    CHECK(gj.next_action(0, 3).kind == GuestJournal::ActionKind::None);

    CHECK(gj.enqueue(all[0]));
    // While guest is still on intro card (state 1), nothing applies
    CHECK(gj.next_action(0, 1).kind == GuestJournal::ActionKind::None);

    // Now playing in act 0: seq 1, seq 2 apply
    auto a1 = gj.next_action(0, 3);
    CHECK(a1.kind == GuestJournal::ActionKind::ApplyGoal && a1.seq == 1 && a1.entry.goal.count == 1);
    auto a2 = gj.next_action(0, 3);
    CHECK(a2.kind == GuestJournal::ActionKind::ApplyGoal && a2.seq == 2 && a2.entry.goal.count == 2);

    // Seq 3 is Act 1 while guest is still in Act 0: requests JumpToAct(1) and holds seq 3 until guest is in Act 1
    auto a3 = gj.next_action(0, 3);
    CHECK(a3.kind == GuestJournal::ActionKind::JumpToAct && a3.target_act == 1);
    // Still in act 0 -> still requests JumpToAct(1), does NOT apply outcome early!
    auto a3_again = gj.next_action(0, 3);
    CHECK(a3_again.kind == GuestJournal::ActionKind::JumpToAct && a3_again.target_act == 1);

    // Guest completes JumpToAct(1): seq 3 consumed, seq 4 (Goal act 1) applies next!
    auto a4 = gj.next_action(1, 3);
    CHECK(a4.kind == GuestJournal::ActionKind::ApplyGoal && a4.seq == 4 && a4.entry.goal.slot == 1);
    auto a5 = gj.next_action(1, 3);
    CHECK(a5.kind == GuestJournal::ActionKind::ApplyDeath && a5.seq == 5 && a5.entry.object_id == 0xAABBCCDDu);
    CHECK(gj.apply_death(a5.seq, 1, [](auto id, auto deaths) { return id == 0xAABBCCDDu && deaths == 1; }));
    auto a6 = gj.next_action(1, 3);
    CHECK(a6.kind == GuestJournal::ActionKind::ApplyOutcome && a6.seq == 6 && a6.entry.outcome_state == 5);
    CHECK(gj.applied_seq == 6 && gj.outcome_applied == 5);
    CHECK(gj.next_action(1, 3).kind == GuestJournal::ActionKind::None);

    // Guest hold and native defeat pass-through rules
    CHECK(should_hold_guest_state(6, true, false));
    CHECK(!should_hold_guest_state(6, true, true));
    CHECK(!should_hold_guest_state(6, false, false));
    CHECK(!should_hold_guest_state(5, true, false));
    CHECK(should_pass_credit_natively(kGoalKindDefeat, true));
    CHECK(!should_pass_credit_natively(kGoalKindDefeat, false));
    CHECK(!should_pass_credit_natively(2, true));
}

static void test_actor_pairing_and_expiry()
{
    printf("adventure: E-B (marker, class) pairing within 12 m and 5 s unpaired expiry\n");
    using namespace adventure;
    ActorPairing ap;

    std::vector<LocalCandidate> cands = {
        {101, 0x1111u, 2, {10.f, 0.f, 0.f}, false}, // 10 m from origin
        {102, 0x1111u, 2, {3.f, 0.f, 0.f}, false},  // 3 m from origin (nearest!)
        {103, 0x1111u, 2, {12.5f, 0.f, 0.f}, false}, // 12.5 m (> 12 m limit)
        {104, 0x2222u, 2, {1.f, 0.f, 0.f}, false},  // wrong marker_hash
        {105, 0x1111u, 5, {1.f, 0.f, 0.f}, false},  // wrong class_id
        {106, 0x1111u, 2, {0.5f, 0.f, 0.f}, true},  // dead: skipped
    };

    float origin[3] = {0.f, 0.f, 0.f};
    // First host actor pairs with nearest eligible (102 at 3 m)
    CHECK(ap.pair(5001, 0x1111u, 2, origin, cands) == 102);
    CHECK(ap.local_for_host(5001) == 102 && ap.host_for_local(102) == 5001 && ap.is_local_paired(102));

    // Second host actor with same (marker, class) pairs with next nearest unpaired within 12 m (101 at 10 m)
    CHECK(ap.pair(5002, 0x1111u, 2, origin, cands) == 101);
    // Third host actor at origin cannot pair 103 (12.5 m > 12 m) or 104/105/106
    CHECK(ap.pair(5003, 0x1111u, 2, origin, cands) == 0);
    // If host actor 5003 is at x=12.0, 103 is only 0.5 m away -> pairs!
    float near103[3] = {12.f, 0.f, 0.f};
    CHECK(ap.pair(5003, 0x1111u, 2, near103, cands) == 103);

    // Unpaired 5 s expiry: 104 and 105 are unpaired; stream must warm up for 3 s first
    ap.note_stream_rx(10.0);
    CHECK(ap.stream_active(10.5) && !ap.stream_warmed(12.5));
    CHECK(ap.collect_expired_unpaired(12.5, cands).empty());

    // Stream warmed at t = 13.0 -> unpaired timers start at 13.0
    ap.note_stream_rx(13.0);
    CHECK(ap.stream_warmed(13.0));
    CHECK(ap.collect_expired_unpaired(13.0, cands).empty());
    ap.note_stream_rx(17.9);
    CHECK(ap.collect_expired_unpaired(17.9, cands).empty()); // 4.9 s < 5.0 s

    // At t = 18.0 (5.0 s unpaired): 104 and 105 expire, paired (101, 102, 103) and dead (106) do NOT!
    ap.note_stream_rx(18.0);
    auto exp = ap.collect_expired_unpaired(18.0, cands);
    CHECK(exp.size() == 2);
    bool saw104 = false, saw105 = false;
    for (uint32_t id : exp) {
        if (id == 104) saw104 = true;
        if (id == 105) saw105 = true;
    }
    CHECK(saw104 && saw105);

    // Stream timeout (> 5 s silent): stream_active becomes false (AI handed back) and unpaired timers clear
    CHECK(!ap.stream_active(23.1));
    CHECK(ap.collect_expired_unpaired(23.1, cands).empty());
    CHECK(ap.unpaired_since.empty());

    // Prune dead locals cleans up stale pairings
    ap.prune_dead_locals({101});
    CHECK(ap.local_for_host(5001) == 0 && ap.local_for_host(5002) == 101 && ap.local_for_host(5003) == 0);
}

static void test_captain_scale_and_compat()
{
    printf("adventure: per-captain puppet scale and creature 1.4 compat gate\n");
    using namespace adventure;
    // Exact 1.0x scale when fix is on, 1.15x when off
    CHECK(std::fabs(captain_puppet_scale(2.5f, 3.0f, true) - 2.5f) < 1e-5f);
    CHECK(std::fabs(captain_puppet_scale(2.5f, 3.0f, false) - 2.5f * 1.15f) < 1e-5f);
    // Fallback to own scale when remote body is missing / invalid / NaN
    CHECK(std::fabs(captain_puppet_scale(0.f, 3.0f, true) - 3.0f) < 1e-5f);
    CHECK(std::fabs(captain_puppet_scale(std::numeric_limits<float>::quiet_NaN(), 2.2f, true) - 2.2f) < 1e-5f);
    CHECK(std::fabs(captain_puppet_scale(99.f, 1.8f, true) - 1.8f) < 1e-5f);
    CHECK(std::fabs(captain_puppet_scale(0.f, 0.f, true) - 1.0f) < 1e-5f);

    // Creature 1.4 compatibility gate
    std::vector<net::FamilyRev> old_peer = {{(uint8_t)net::Family::creature, 1, 3}};
    std::vector<net::FamilyRev> new_peer = {{(uint8_t)net::Family::creature, 1, 4}};
    CHECK(!peer_supports(old_peer, true));
    CHECK(!peer_supports(new_peer, false));
    CHECK(peer_supports(new_peer, true));
}

static void test_wire_codecs()
{
    printf("adventure: wire/adventure.h roundtrips, truncation, and validation\n");
    namespace wa = wire::adventure;
    wa::RunHeader hdr{{{0x11223344u, 0x366A930Du, 0x408A0000u}}, 0xCAFEBABEu};

    check_roundtrip_and_prefixes(wa::Hello{hdr, 0x55AAu, 12});
    check_roundtrip_and_prefixes(wa::Welcome{hdr, 0x55AAu, 2, 3, 14});
    check_roundtrip_and_prefixes(wa::Propose{hdr, {1, 0, 2, 5, 0, 3, 0, 1}});
    check_roundtrip_and_prefixes(wa::Commit{hdr, 7, {1, 0, 2, 5, 0, 3, 0, 2}});
    check_roundtrip_and_prefixes(wa::ActChange{hdr, 8, 2});
    check_roundtrip_and_prefixes(wa::Outcome{hdr, 9, 5});
    check_roundtrip_and_prefixes(wa::Outcome{hdr, 10, 6});
    check_roundtrip_and_prefixes(wa::Death{hdr, 11, 0xDEADBEEFu, 3});
    check_roundtrip_and_prefixes(wa::Hit{hdr, 0x12345678u, 4, 9001u, 17.5f, 2});

    wa::ActorBatch batch;
    batch.hdr = hdr;
    batch.time_ms = 42000;
    for (int i = 0; i < 3; i++) {
        wa::ActorSample s;
        s.host_key = 1000u + (uint32_t)i;
        s.marker_hash = 0xAA00u + (uint32_t)i;
        s.class_id = i;
        s.pos[0] = (float)i * 2.5f; s.pos[1] = -3.f; s.pos[2] = 500.f;
        s.rot[0] = 0.f; s.rot[1] = 0.f; s.rot[2] = 0.f; s.rot[3] = 1.f;
        s.vel[0] = 1.f; s.vel[1] = 0.f; s.vel[2] = 0.f;
        s.hp = 45.f;
        s.max_hp = 50.f;
        s.flags = (i == 2) ? wa::kActorFlagDead : 0;
        batch.actors.push_back(s);
    }
    check_roundtrip_and_prefixes(batch);

    // Invalid payload rejection checks
    {
        auto b = encode_msg(wa::Outcome{hdr, 1, 4}); // invalid outcome state 4
        net::Reader r(b.data(), b.size());
        wa::Outcome o;
        CHECK(!o.read(r));
    }
    {
        auto b = encode_msg(wa::Hit{hdr, 1, 0, 99, std::numeric_limits<float>::quiet_NaN(), 0});
        net::Reader r(b.data(), b.size());
        wa::Hit h;
        CHECK(!h.read(r));
    }
    {
        auto b = encode_msg(wa::Hit{hdr, 1, 0, 99, -5.f, 0});
        net::Reader r(b.data(), b.size());
        wa::Hit h;
        CHECK(!h.read(r));
    }
    {
        auto b = encode_msg(wa::Death{hdr, 1, 0x1234u, 0}); // deaths == 0 invalid
        net::Reader r(b.data(), b.size());
        wa::Death d;
        CHECK(!d.read(r));
    }
    {
        // ActorBatch with n > kMaxActorsPerBatch rejected
        net::Writer w;
        hdr.write(w);
        w.u32(100);
        w.u8(wa::kMaxActorsPerBatch + 1);
        net::Reader r(w.data.data(), w.data.size());
        wa::ActorBatch ab;
        CHECK(!ab.read(r));
    }
    {
        // MTU guard: a full K_ACTORS batch (kMaxActorsPerBatch actors) MUST fit inside net::kMaxPacket (1200 B)
        // including 1-byte kind, 3-byte message header (type + u16 len), and 31-byte Connection packet header.
        wa::ActorBatch full;
        full.hdr = hdr;
        full.time_ms = 1;
        for (uint8_t i = 0; i < wa::kMaxActorsPerBatch; i++) {
            wa::ActorSample s;
            s.host_key = i + 1;
            s.marker_hash = 0x1000u + i;
            s.class_id = i;
            s.hp = 100.f;
            s.max_hp = 100.f;
            full.actors.push_back(s);
        }
        auto bytes = encode_msg(full);
        constexpr size_t kUdpFrameOverhead = 31 + 3 + 1; // Connection header + msg header + kind byte
        CHECK(bytes.size() + kUdpFrameOverhead <= 1200);
    }
}

static void test_content_identity_and_host_adv()
{
    printf("adventure: BUG-0963 content signature & BUG-1607 K_HOST_ADV codec\n");
    using namespace adventure;
    namespace wa = wire::adventure;

    // Empty summary returns false
    ContentSummary empty;
    uint32_t lo = 0, hi = 0;
    CHECK(!content_signature(empty, lo, hi));

    // Two copies of the same adventure with markers in different pool slot orders yield identical signature
    ContentSummary a, b;
    a.num_acts = 3;
    a.num_classes = 12;
    a.set_spawn(10.04f, -20.02f, 5.01f);
    a.add_marker(1, 1.0f, 2.0f, 3.0f, 1.0f);
    a.add_marker(2, -4.5f, 0.25f, 8.75f, 1.5f);
    a.add_marker(5, 12.0f, 3.0f, -1.0f, 0.8f);

    b.num_acts = 3;
    b.num_classes = 12;
    b.set_spawn(10.01f, -19.99f, 5.03f); // sub-0.05 m float noise quantizes identically
    b.add_marker(5, 12.0f, 3.0f, -1.0f, 0.8f);
    b.add_marker(1, 1.0f, 2.0f, 3.0f, 1.0f);
    b.add_marker(2, -4.5f, 0.25f, 8.75f, 1.5f);

    uint32_t alo = 0, ahi = 0, blo = 0, bhi = 0;
    CHECK(content_signature(a, alo, ahi));
    CHECK(content_signature(b, blo, bhi));
    CHECK(alo == blo && ahi == bhi);
    CHECK((alo & 1u) == 1u && (ahi & 1u) == 1u);
    CHECK(content_place(alo) == content_place(blo));
    CHECK(content_mission_key(alo, ahi) == content_mission_key(blo, bhi));

    // Different adventure (extra act or moved marker) produces a distinct signature
    ContentSummary c = a;
    c.num_acts = 4;
    uint32_t clo = 0, chi = 0;
    CHECK(content_signature(c, clo, chi));
    CHECK(clo != alo || chi != ahi);

    ContentSummary d = a;
    d.add_marker(7, 50.0f, 10.0f, -5.0f, 1.0f);
    uint32_t dlo = 0, dhi = 0;
    CHECK(content_signature(d, dlo, dhi));
    CHECK(dlo != alo || dhi != ahi);

    // K_HOST_ADV roundtrip + prefix truncation + invalid active rejection
    wa::HostAdventure ha;
    ha.active = 1;
    ha.raw_key = {{0xBF0CE0D0u, 0x366A930Du, 0x408A0000u}};
    ha.mission = content_mission_key(alo, ahi);
    ha.title = "The Arena of Oorama";
    check_roundtrip_and_prefixes(ha);

    wa::HostAdventure ha_off;
    ha_off.active = 0;
    check_roundtrip_and_prefixes(ha_off);

    {
        net::Writer w;
        w.u8(2); // invalid active (> 1)
        wire::put_key(w, ha.raw_key);
        wire::put_key(w, ha.mission);
        w.str8("Test");
        net::Reader r(w.data.data(), w.data.size());
        wa::HostAdventure bad;
        CHECK(!bad.read(r));
    }
}

static void test_two_pass_pairing()
{
    printf("adventure: two-pass pairing (12 m pass 1, 250 m exact fallback pass 2) and act grace reset\n");
    using namespace adventure;
    ActorPairing ap;

    // Pass 1 must let close host actor H2 (at x=100) claim L2 (at x=102, 2 m away)
    // before Pass 2 lets far host actor H1 (at x=0) claim L1 (at x=180, 180 m away).
    // L3 (at x=251) is > 250 m from H3 (at x=0) and must be rejected.
    // L4 (wrong class) and L5 (wrong marker) and L6 (dead) must be rejected.
    std::vector<LocalCandidate> locals = {
        {201, 0xAAAAu, 4, {180.f, 0.f, 0.f}, false}, // 180 m from H1 (eligible in Pass 2)
        {202, 0xAAAAu, 4, {102.f, 0.f, 0.f}, false}, // 2 m from H2 (must be claimed in Pass 1!)
        {203, 0xBBBBu, 7, {251.f, 0.f, 0.f}, false}, // 251 m (> 250 m limit)
        {204, 0xBBBBu, 8, {5.f, 0.f, 0.f}, false},   // wrong class_id
        {205, 0xCCCCu, 7, {5.f, 0.f, 0.f}, false},   // wrong marker_hash
        {206, 0xBBBBu, 7, {1.f, 0.f, 0.f}, true},    // dead
        {207, 0xDDDDu, 9, {250.f, 0.f, 0.f}, false}, // exactly 250 m (accepted in Pass 2)
    };
    std::vector<HostCandidate> hosts = {
        {9001, 0xAAAAu, 4, {0.f, 0.f, 0.f}},   // far from both 202 (102 m) and 201 (180 m)
        {9002, 0xAAAAu, 4, {100.f, 0.f, 0.f}}, // close to 202 (2 m) -> wins 202 in Pass 1
        {9003, 0xBBBBu, 7, {0.f, 0.f, 0.f}},   // 203 is 251 m away; 204/205/206 invalid -> unpaired
        {9004, 0xDDDDu, 9, {0.f, 0.f, 0.f}},   // 207 is exactly 250 m away -> pairs in Pass 2
    };

    ap.pair_batch(hosts, locals);
    CHECK(ap.local_for_host(9002) == 202);
    CHECK(ap.local_for_host(9001) == 201);
    CHECK(ap.local_for_host(9003) == 0);
    CHECK(ap.local_for_host(9004) == 207);

    // Act transition grace reset clears unpaired_since timers
    ap.note_stream_rx(10.0);
    ap.note_stream_rx(14.0); // warmed
    CHECK(ap.collect_expired_unpaired(14.0, locals).empty());
    CHECK(!ap.unpaired_since.empty());
    ap.reset_unpaired_timers();
    CHECK(ap.unpaired_since.empty());
    // Must wait full 5 s again after reset
    ap.note_stream_rx(18.0);
    CHECK(ap.collect_expired_unpaired(18.0, locals).empty());
    ap.note_stream_rx(22.9);
    CHECK(ap.collect_expired_unpaired(22.9, locals).empty());
    ap.note_stream_rx(23.0);
    CHECK(!ap.collect_expired_unpaired(23.0, locals).empty());

    // force_pair immediately binds a spawned local creature and clears its unpaired timer
    ap.force_pair(9003, 203);
    CHECK(ap.local_for_host(9003) == 203 && ap.host_for_local(203) == 9003);
    CHECK(ap.unpaired_since.count(203) == 0);
}

static void test_unpaired_host_tracker()
{
    printf("adventure: UnpairedHostTracker 1.0 s grace window, rate limit, cooldown, and clear\n");
    using namespace adventure;
    UnpairedHostTracker tr;

    auto make_sample = [](uint32_t hk, int32_t cls, float hp, uint8_t flags = 0) {
        wire::adventure::ActorSample s;
        s.host_key = hk;
        s.marker_hash = 0x1000u + hk;
        s.class_id = cls;
        s.pos[0] = (float)hk;
        s.hp = hp;
        s.max_hp = 100.f;
        s.flags = flags;
        return s;
    };

    // Dead or invalid samples are ignored
    tr.note_unpaired(make_sample(0, 1, 50.f), 100, 10.0);
    tr.note_unpaired(make_sample(1, -1, 50.f), 100, 10.0);
    tr.note_unpaired(make_sample(2, 1, 0.f), 100, 10.0);
    tr.note_unpaired(make_sample(3, 1, 50.f, wire::adventure::kActorFlagDead), 100, 10.0);
    CHECK(tr.size() == 0);

    // Add 3 live unpaired actors staggered slightly
    tr.note_unpaired(make_sample(10, 2, 80.f), 100, 10.0);
    tr.note_unpaired(make_sample(11, 2, 80.f), 100, 10.1);
    tr.note_unpaired(make_sample(12, 2, 80.f), 100, 10.2);
    CHECK(tr.size() == 3);

    // Before 1.0 s grace window elapses, nothing is ready
    tr.note_unpaired(make_sample(10, 2, 75.f), 190, 10.95);
    CHECK(tr.collect_ready(10.95, 2).empty());

    // At t = 11.25 all three have >= 1.0 s elapsed; max_count = 2 yields oldest two (10, 11)
    auto r1 = tr.collect_ready(11.25, 2);
    CHECK(r1.size() == 2 && r1[0].host_key == 10 && r1[1].host_key == 11);
    CHECK(std::fabs(r1[0].hp - 75.f) < 1e-4f);

    // Next frame (t = 11.30): 10 and 11 are on cooldown (3.0 s), so only 12 is returned
    auto r2 = tr.collect_ready(11.30, 2);
    CHECK(r2.size() == 1 && r2[0].host_key == 12);

    // Still on cooldown at t = 14.0 (2.75 s since 11.25)
    tr.note_unpaired(make_sample(10, 2, 70.f), 400, 14.0);
    tr.note_unpaired(make_sample(11, 2, 70.f), 400, 14.0);
    tr.note_unpaired(make_sample(12, 2, 70.f), 400, 14.0);
    CHECK(tr.collect_ready(14.0, 2).empty());

    // Mark 10 paired and 11 dead (via dead sample) -> removed immediately
    tr.mark_paired(10);
    tr.note_unpaired(make_sample(11, 2, 0.f, wire::adventure::kActorFlagDead), 410, 14.1);
    CHECK(!tr.contains(10) && !tr.contains(11) && tr.contains(12));

    // After cooldown expires for 12 (11.30 + 3.0 = 14.30), 12 is eligible for retry
    auto r3 = tr.collect_ready(14.35, 2);
    CHECK(r3.size() == 1 && r3[0].host_key == 12 && r3[0].attempts == 2);

    // Stale entry not seen for > 5 s is pruned automatically
    CHECK(tr.collect_ready(20.0, 2).empty());
    CHECK(tr.size() == 0);

    ActorPairing pairing;
    tr.note_unpaired(make_sample(31, 2, 80.f), 100, 21);
    auto ready = tr.collect_ready(22, 2);
    CHECK(ready.size() == 1);
    if (ready.empty())
        return;
    UnpairedHostActor resolved;
    CHECK(tr.resolve_spawn(ready.front(), pairing, 22.5, resolved) && resolved.hp == 80.f);
    tr.note_unpaired(make_sample(31, 2, 35.f), 1200, 22.1);
    CHECK(tr.resolve_spawn(ready.front(), pairing, 22.5, resolved) && resolved.hp == 35.f);
    tr.note_unpaired(make_sample(31, 2, 0.f), 1300, 22.2);
    CHECK(!tr.resolve_spawn(ready.front(), pairing, 22.5, resolved)); // death while the native job was queued
    tr.note_unpaired(make_sample(31, 2, 80.f), 1500, 22.4);
    CHECK(!tr.resolve_spawn(ready.front(), pairing, 22.5, resolved)); // new actor with the same key
    pairing.force_pair(31, 42);
    CHECK(!tr.resolve_spawn(ready.front(), pairing, 22.5, resolved) && !tr.contains(31));

    tr.note_unpaired(make_sample(32, 2, 80.f), 2000, 23);
    tr.note_unpaired(make_sample(32, 2, 35.f), 13000, 34);
    CHECK(tr.collect_ready(34, 2).empty()); // a stream gap restarts the grace period
    auto resumed = tr.collect_ready(35, 2);
    CHECK(resumed.size() == 1);
    CHECK(!resumed.empty() && !tr.resolve_spawn(resumed.front(), pairing, 40, resolved));
    std::vector<LocalCandidate> locals{{77, 12, 1}};
    pairing.note_stream_rx(1);
    pairing.note_stream_rx(4);
    CHECK(pairing.collect_expired_unpaired(4, locals).empty());
    pairing.note_stream_rx(14); // no tick during the interruption
    pairing.note_stream_rx(17);
    CHECK(pairing.collect_expired_unpaired(17, locals).empty());
}

static void test_queued_extra_destruction()
{
    using namespace adventure;
    ActorPairing pairing;
    std::vector<LocalCandidate> locals{{77, 12, 1}};
    pairing.note_stream_rx(1);
    pairing.note_stream_rx(4);
    CHECK(pairing.collect_expired_unpaired(4, locals).empty());
    pairing.note_stream_rx(9);
    CHECK(pairing.collect_expired_unpaired(9, locals).size() == 1);
    const double queued = pairing.unpaired_since.at(77);
    CHECK(pairing.can_destroy_extra(77, queued, 0, 0, 9));
    CHECK(!pairing.can_destroy_extra(77, queued, 0, 1, 9));
    CHECK(!pairing.can_destroy_extra(77, queued, 0, 0, 15)); // no packet yet
    pairing.note_stream_rx(15); // Esc closed after a stream gap without a tick
    CHECK(!pairing.can_destroy_extra(77, queued, 0, 0, 15));
    pairing.note_stream_rx(18);
    CHECK(pairing.collect_expired_unpaired(18, locals).empty());
    CHECK(!pairing.can_destroy_extra(77, queued, 0, 0, 18));
    pairing.note_stream_rx(23);
    CHECK(pairing.collect_expired_unpaired(23, locals).size() == 1);
    CHECK(!pairing.can_destroy_extra(77, queued, 0, 0, 23)); // even after a fresh grace interval
    CHECK(pairing.can_destroy_extra(77, 18, 0, 0, 23));
    pairing.reset_unpaired_timers(); // SetCurrentAct
    CHECK(!pairing.can_destroy_extra(77, 18, 0, 0, 23));
}

static void test_guest_journal_host_state_gate()
{
    printf("adventure: GuestJournal::next_action host_state gate & finish/pause catch-up (BUG-1738)\n");
    using namespace adventure;
    wire::Key3 mission{{0x12345678u, 0x366A930Du, 0x408A0000u}};

    // Case 1: Late-join welcome ahead of local_act with empty pending: intro (1) and ended (6) do not jump;
    // playing (3) and paused (4) allow JumpToAct.
    GuestJournal gj;
    CHECK(gj.on_welcome(mission, 0x201u, 2, 1, 0));
    CHECK(gj.next_action(0, 3).kind == GuestJournal::ActionKind::None);
    CHECK(!gj.on_welcome(mission, 0x201u, 2, 6, 0));
    CHECK(gj.next_action(0, 3).kind == GuestJournal::ActionKind::None);
    CHECK(!gj.on_welcome(mission, 0x201u, 2, 4, 0));
    auto jp = gj.next_action(0, 3);
    CHECK(jp.kind == GuestJournal::ActionKind::JumpToAct && jp.target_act == 2);
    CHECK(!gj.on_welcome(mission, 0x201u, 2, 3, 0));
    auto j1 = gj.next_action(0, 3);
    CHECK(j1.kind == GuestJournal::ActionKind::JumpToAct && j1.target_act == 2);

    // Case 2: Pending Act entry and Goal entry ahead of local_act blocked while host_state is intro (0/1/2),
    // allowed while host_state is playing (3), paused (4), or finished (5/6) so follower never deadlocks (BUG-1738).
    GuestJournal gj2;
    CHECK(gj2.on_welcome(mission, 0x202u, 0, 1, 0));
    JournalEntry act_e;
    act_e.seq = 1;
    act_e.kind = EntryKind::Act;
    act_e.act = 1;
    CHECK(gj2.enqueue(act_e));
    JournalEntry goal_e;
    goal_e.seq = 2;
    goal_e.kind = EntryKind::Goal;
    goal_e.goal = {2, 0, 2, 5, 0, 1, 0, 1};
    CHECK(gj2.enqueue(goal_e));

    // Host state 1 (intro) -> blocked
    CHECK(gj2.next_action(0, 3).kind == GuestJournal::ActionKind::None);
    // Host state 4 (paused) -> Act jump allowed (no pause deadlock)
    gj2.on_welcome(mission, 0x202u, 1, 4, 2);
    auto j_pause = gj2.next_action(0, 3);
    CHECK(j_pause.kind == GuestJournal::ActionKind::JumpToAct && j_pause.target_act == 1);
    // Host state 5 (win) without Outcome yet -> Act jump allowed (no win deadlock)
    gj2.on_welcome(mission, 0x202u, 1, 5, 2);
    auto j_win = gj2.next_action(0, 3);
    CHECK(j_win.kind == GuestJournal::ActionKind::JumpToAct && j_win.target_act == 1);
    // Host state 3 -> Act jump allowed
    gj2.on_welcome(mission, 0x202u, 1, 3, 2);
    auto j2 = gj2.next_action(0, 3);
    CHECK(j2.kind == GuestJournal::ActionKind::JumpToAct && j2.target_act == 1);
    // After reaching act 1, seq 1 is consumed and seq 2 (goal in act 2) needs JumpToAct(2);
    // verify intro state 2 blocks it while state 6 (loss) and state 3 allow it.
    gj2.on_welcome(mission, 0x202u, 2, 2, 2);
    CHECK(gj2.next_action(1, 3).kind == GuestJournal::ActionKind::None);
    gj2.on_welcome(mission, 0x202u, 2, 6, 2);
    auto j_loss = gj2.next_action(1, 3);
    CHECK(j_loss.kind == GuestJournal::ActionKind::JumpToAct && j_loss.target_act == 2);
    gj2.on_welcome(mission, 0x202u, 2, 3, 2);
    auto j3 = gj2.next_action(1, 3);
    CHECK(j3.kind == GuestJournal::ActionKind::JumpToAct && j3.target_act == 2);
}

static void test_should_guest_restart_for_new_run()
{
    printf("adventure: should_guest_restart_for_new_run decision table\n");
    using namespace adventure;

    // Win/loss screens (state 5 or 6) always restart
    CHECK(should_guest_restart_for_new_run(5, false, 0, 0, 0));
    CHECK(should_guest_restart_for_new_run(6, false, 0, 0, 0));

    // Dead avatar restarts even if local_state is still 3 (SetState(6) was held)
    CHECK(should_guest_restart_for_new_run(3, true, 0, 0, 0));
    CHECK(should_guest_restart_for_new_run(1, true, 0, 0, 0));

    // Act regression restarts (guest ahead of host act)
    CHECK(should_guest_restart_for_new_run(3, false, 1, 0, 0));
    CHECK(should_guest_restart_for_new_run(3, false, 2, 0, 1));

    // Completed goals/acts > 0 restarts even at act 0
    CHECK(should_guest_restart_for_new_run(3, false, 0, 1, 0));
    CHECK(should_guest_restart_for_new_run(1, false, 0, 2, 0));

    // Fresh guest at act 0 with 0 completed and alive avatar does NOT restart (state 0, 1, or 3)
    CHECK(!should_guest_restart_for_new_run(0, false, 0, 0, 0));
    CHECK(!should_guest_restart_for_new_run(1, false, 0, 0, 0));
    CHECK(!should_guest_restart_for_new_run(3, false, 0, 0, 0));
    CHECK(!should_guest_restart_for_new_run(3, false, 0, 0, 2)); // host ahead: jump acts instead of restart
    CHECK(!should_guest_restart_for_new_run(0, false, -1, 0, 0));
}

static void test_actor_holding_flag_and_anim_batch()
{
    printf("adventure: kActorFlagHoldingItem & K_ACTOR_ANIMS ActorAnimBatch codec\n");
    namespace wa = wire::adventure;
    wa::RunHeader hdr{{{0x22334455u, 0x366A930Du, 0x408A0000u}}, 0xFEEDFACEu};

    // ActorSample with kActorFlagHoldingItem and combined flags round-trips cleanly
    {
        wa::ActorBatch batch;
        batch.hdr = hdr;
        batch.time_ms = 5555;
        wa::ActorSample s1;
        s1.host_key = 101;
        s1.marker_hash = 0x1111u;
        s1.class_id = 0;
        s1.hp = 100.f;
        s1.max_hp = 100.f;
        s1.flags = wa::kActorFlagHoldingItem;
        wa::ActorSample s2 = s1;
        s2.host_key = 102;
        s2.flags = wa::kActorFlagDead | wa::kActorFlagHoldingItem;
        batch.actors = {s1, s2};
        check_roundtrip_and_prefixes(batch);

        auto bytes = encode_msg(batch);
        net::Reader r(bytes.data(), bytes.size());
        wa::ActorBatch out;
        CHECK(out.read(r));
        CHECK(out.actors.size() == 2);
        CHECK(out.actors[0].flags == wa::kActorFlagHoldingItem);
        CHECK(out.actors[1].flags == (wa::kActorFlagDead | wa::kActorFlagHoldingItem));
    }
    // Unknown flag bit (4) rejected
    {
        wa::ActorSample bad;
        bad.host_key = 103;
        bad.class_id = 1;
        bad.hp = 10.f;
        bad.max_hp = 10.f;
        bad.flags = 4;
        auto bytes = encode_msg(bad);
        net::Reader r(bytes.data(), bytes.size());
        wa::ActorSample out;
        CHECK(!out.read(r));
    }

    // K_ACTOR_ANIMS = 10 round-trip and strict prefix truncation checks
    CHECK(wa::K_ACTOR_ANIMS == 10);
    {
        wa::ActorAnimBatch ab;
        ab.hdr = hdr;
        ab.anims = {
            {1001u, 0xB31EB92Cu, 0, 1, -1},
            {1002u, 0x731EA3EAu, 1, 0, 2},
            {1003u, 0x12345678u, 2, 1, 0},
        };
        check_roundtrip_and_prefixes(ab);
    }
    // Oversized count (> 64) rejected
    {
        net::Writer w;
        hdr.write(w);
        w.u8(wa::kMaxActorAnimsPerBatch + 1);
        net::Reader r(w.data.data(), w.data.size());
        wa::ActorAnimBatch out;
        CHECK(!out.read(r));
    }

    // Edge-triggered held-item drop gate and UnpairedHostTracker flag preservation
    CHECK(!adventure::should_drop_npc_held_item(false, 0));
    CHECK(!adventure::should_drop_npc_held_item(false, wa::kActorFlagHoldingItem));
    CHECK(!adventure::should_drop_npc_held_item(true, wa::kActorFlagHoldingItem));
    CHECK(adventure::should_drop_npc_held_item(true, 0));
    {
        adventure::UnpairedHostTracker tr;
        wa::ActorSample s;
        s.host_key = 501;
        s.marker_hash = 0xCAFEu;
        s.class_id = 3;
        s.hp = 80.f;
        s.max_hp = 100.f;
        s.flags = wa::kActorFlagHoldingItem;
        tr.note_unpaired(s, 900, 10.0);
        auto ready = tr.collect_ready(11.5, 4);
        CHECK(ready.size() == 1 && ready[0].flags == wa::kActorFlagHoldingItem);
    }
    // Zero run_id rejected
    {
        wa::ActorAnimBatch bad;
        bad.hdr = {hdr.mission, 0};
        bad.anims = {{1001u, 0x1111u, 0, 1, -1}};
        auto bytes = encode_msg(bad);
        net::Reader r(bytes.data(), bytes.size());
        wa::ActorAnimBatch out;
        CHECK(!out.read(r));
    }
    // Malformed entry (how > 2, anim == 0, host_key == 0) rejected
    for (int tc = 0; tc < 3; tc++) {
        wa::ActorAnimBatch bad;
        bad.hdr = hdr;
        wa::ActorAnim e{1001u, 0x1111u, 0, 1, -1};
        if (tc == 0)
            e.how = 3;
        else if (tc == 1)
            e.anim = 0;
        else
            e.host_key = 0;
        bad.anims = {e};
        auto bytes = encode_msg(bad);
        net::Reader r(bytes.data(), bytes.size());
        wa::ActorAnimBatch out;
        CHECK(!out.read(r));
    }
    // Full batch (64 anims) fits within net::kMaxPacket (1200 B)
    {
        wa::ActorAnimBatch full;
        full.hdr = hdr;
        for (uint8_t i = 0; i < wa::kMaxActorAnimsPerBatch; i++)
            full.anims.push_back({1000u + i, 0xAA0000u + i, 0, 1, -1});
        auto bytes = encode_msg(full);
        constexpr size_t kUdpFrameOverhead = 31 + 3 + 1;
        CHECK(bytes.size() + kUdpFrameOverhead <= 1200);
    }
}

static void test_replay_detector_and_goal_clamp()
{
    printf("adventure: is_completed_drop_replay & HostJournal goal clamping\n");
    using namespace adventure;
    namespace wa = wire::adventure;

    // Mid-act UncreditGoal decrement (e.g. dropping an item) must NEVER trigger a replay reset
    CHECK(!is_completed_drop_replay(0, 0, 1, 0, false));
    CHECK(!is_completed_drop_replay(0, 1, 2, 0, false));
    CHECK(!is_completed_drop_replay(1, 0, 1, 1, false));
    CHECK(!is_completed_drop_replay(1, 1, 2, 1, false));
    CHECK(!is_completed_drop_replay(2, 0, 3, 2, false));

    // Actual replay: act == 0 && completed == 0 && (prev journal_act > 0 || from_end)
    CHECK(is_completed_drop_replay(0, 0, 2, 1, false));
    CHECK(is_completed_drop_replay(0, 0, 1, 2, false));
    CHECK(is_completed_drop_replay(0, 0, 1, 0, true));

    // Non-drop does not trigger even if act == 0 && journal_act > 0
    CHECK(!is_completed_drop_replay(0, 0, 0, 1, false));
    CHECK(!is_completed_drop_replay(0, 0, -1, 1, false));

    // Goal count/required sentinel clamping before commit_goal (e.g. 0xFFFFFFFF -> kMaxGoalCount)
    wire::Key3 mission{{0xAAAABBBBu, 0x366A930Du, 0x408A0000u}};
    HostJournal hj;
    hj.start_run(mission, 0x42u, 0);
    wa::GoalData sentinel{0, 0, 2, 7, 0, 0xFFFFFFFFu, 0, 0xFFFFFFFFu};
    const JournalEntry* e = hj.commit_goal(sentinel);
    CHECK(e != nullptr);
    CHECK(e->goal.required == wa::kMaxGoalCount);
    CHECK(e->goal.count == wa::kMaxGoalCount);

    // Clamped Commit encodes and decodes cleanly through wire::adventure::Commit::read
    wa::Commit msg{{mission, hj.run_id}, e->seq, e->goal};
    auto bytes = encode_msg(msg);
    net::Reader r(bytes.data(), bytes.size());
    wa::Commit decoded;
    CHECK(decoded.read(r));
    CHECK(decoded.goal.required == wa::kMaxGoalCount);
    CHECK(decoded.goal.count == wa::kMaxGoalCount);
}

static void test_guest_leader_mission_exit()
{
    using namespace adventure;
    const wire::Key3 mission{{11, 22, 33}};
    PeerElection host;
    RunVisitors host_visitors, leader_visitors;
    host_visitors.presence(host, 1, mission, {});
    host_visitors.presence(host, 2, mission, {});
    CHECK(host.leader_of(mission) == 1);
    CHECK(leader_visitors.welcome(2, 37));
    PartyLivesState party;
    party.set_downed(1, true);
    party.set_active(2, true);
    Kind6HoldTracker holds;
    holds.add_hold(0, 0, 2);
    CHECK(!party.should_fail_mission());

    // Peer 2 leaves only the mission. Host sends the old mission key and the departing id.
    auto change = host_visitors.presence(host, 2, {}, {});
    CHECK(change.previous == mission && !change.left_run);
    ext::LeaderInfo old{change.previous, host.leader_of(change.previous), 1};
    auto bytes = encode_msg(old);
    bytes.push_back(2);
    net::Reader r(bytes.data(), bytes.size());
    ext::LeaderInfo info;
    CHECK(info.read(r) && r.left() == 0);
    CHECK(encode_msg(info) == bytes);
    CHECK(!info.apply_departure(1, {}, leader_visitors));
    CHECK(!info.apply_departure(3, mission, leader_visitors));
    CHECK(!old.apply_departure(1, mission, leader_visitors));
    CHECK(info.apply_departure(1, mission, leader_visitors));
    CHECK(!leader_visitors.welcomed.count(2) && leader_visitors.departed.count(2));
    party.set_active(info.departed_peer, false);
    auto dropped = holds.clear_peer(info.departed_peer);
    CHECK(dropped.size() == 1 && !holds.any_holds(0, 0));
    CHECK(party.should_fail_mission() && party.active_mask == (1u << 1));
    CHECK(!info.apply_departure(1, mission, leader_visitors));
    CHECK(leader_visitors.welcome(2, 38) && !leader_visitors.departed.count(2));
}

static void test_deferred_adventure_join()
{
    using namespace adventure;
    const wire::adventure::HostAdventure invite{1, {{42, 1, 2}}, {{4, 5, 6}}, "quest"};
    const wire::Key3 captain{{7, 8, 9}};
    DeferredAdventureJoin pending;
    auto queue = [&] { return pending.queue(11, invite, captain); };
    auto withdrawn = invite;
    withdrawn.active = 0;
    CHECK(!pending.take(queue(), 11, true, withdrawn));
    CHECK(!pending.take(queue(), 11, false, invite));
    CHECK(!pending.take(queue(), 12, true, invite)); // same invitation in a new session
    auto other = invite;
    ++other.raw_key.v[2];
    CHECK(!pending.take(queue(), 11, true, other));
    other = invite;
    ++other.mission.v[0];
    CHECK(!pending.take(queue(), 11, true, other));
    auto old = queue();
    pending.queued = false;
    auto fresh = pending.queue(12, invite, captain);
    CHECK(!pending.take(old, 12, true, invite) && pending.queued);
    CHECK(pending.take(fresh, 12, true, invite) && pending.captain == captain);
    CHECK(!pending.take(fresh, 12, true, invite));
}

static void test_host_joins_guest_run()
{
    printf("adventure: F9 host joins two guests in Act 2 without resetting the run\n");
    using namespace adventure;
    const wire::Key3 mission{{11, 22, 33}};
    PeerElection election;
    RunVisitors visitors;
    visitors.presence(election, 2, mission, {});
    visitors.presence(election, 3, mission, {});
    HostJournal leader;
    leader.start_run(mission, 71, 2);
    GuestJournal existing, joining;
    CHECK(existing.on_welcome(mission, 71, 2, 3, 0));
    visitors.presence(election, 0, mission, {});
    CHECK(election.leader_of(mission) == 2);
    // A new leader starts a fresh journal from its own native act.
    if (election.leader_of(mission) == 0)
        leader.start_run(mission, 72, 0);
    Kind6HoldTracker holds;
    leader.broadcast_welcome(holds, 3, true, [&](const auto& msg) {
        const auto& w = msg.base;
        const bool reset = existing.on_welcome(mission, w.hdr.run_id, w.act, w.state, w.seq);
        CHECK(!reset && existing.run_id == 71 && existing.host_act == 2);
        CHECK(!(reset && should_guest_restart_for_new_run(3, false, 2, 1, w.act)));
        CHECK(joining.on_welcome(mission, w.hdr.run_id, w.act, w.state, w.seq));
        const auto action = joining.next_action(0, 3);
        CHECK(action.kind == GuestJournal::ActionKind::JumpToAct && action.target_act == 2);
    });
    visitors.presence(election, 1, mission, {});
    CHECK(election.leader_of(mission) == 2);
    CHECK(election.leave(2) && election.leader_of(mission) == 0);
    CHECK(election.leave(0) && election.leader_of(mission) == 1);
}

static void test_peer_election_without_host()
{
    printf("adventure: deterministic PeerElection without Host & failover (BUG-1653)\n");
    using namespace adventure;
    PeerElection el;
    wire::Key3 m1{{0x1111u, 0x366A930Du, 0x408A0000u}};
    wire::Key3 m2{{0x2222u, 0x366A930Du, 0x408A0000u}};
    wire::Key3 empty{{0, 0, 0}};

    CHECK(el.join(1, empty) == kNoLeader);
    CHECK(el.leader_of(m1) == kNoLeader);

    RunVisitors visitors;
    CHECK(visitors.presence(el, 1, m1, m1).previous == empty);
    CHECK(visitors.welcome(1, 123));
    CHECK(!visitors.welcome(1, 123));
    CHECK(visitors.presence(el, 1, m1, m1).previous == empty && visitors.welcomed.count(1));
    CHECK(visitors.presence(el, 1, m2, m1).previous == m1 && el.has_member(m2, 1));
    CHECK(visitors.departed.count(1));
    CHECK(!visitors.welcomed.count(1)); // still in the session, now playing a different mission
    CHECK(visitors.presence(el, 1, m1, m1).previous == m2);
    CHECK(!visitors.departed.count(1));
    CHECK(visitors.welcome(1, 123)); // re-entering the same run needs a full replay
    CHECK(visitors.presence(el, 1, empty, m1).previous == m1 && !el.has_member(m1, 1));
    CHECK(visitors.welcomed.empty());
    PartyLivesState party;
    party.set_downed(0, true);
    for (const auto& entry : visitors.welcomed)
        party.set_active(entry.first, true);
    CHECK(party.should_fail_mission());
    CHECK(!visitors.presence(el, 1, empty, m1).left_run); // duplicate leave
    CHECK(!visitors.presence(el, 2, m2, m1).left_run); // unrelated adventure
    CHECK(!visitors.presence(el, 2, empty, m1).left_run);
    CHECK(visitors.welcome(3, 321)); // HELLO before the first presence
    CHECK(visitors.presence(el, 3, empty, m1).left_run);
    CHECK(visitors.departed.count(3) && visitors.welcome(3, 321) && !visitors.departed.count(3));
    visitors.reset();
    CHECK(visitors.departed.empty());
    CHECK(visitors.welcomed.empty());

    // Plain join is used by editor drafts, where the lowest ID still wins.
    CHECK(el.join(2, m1) == 2);
    CHECK(el.join(1, m1) == 1);
    CHECK(el.leader_of(m1) == 1);
    auto mem = el.members_of(m1);
    CHECK(mem.size() == 2 && mem[0] == 1 && mem[1] == 2);

    // The host takes priority in the draft.
    CHECK(el.join(0, m1) == 0);
    CHECK(el.leader_of(m1) == 0);

    // Host leaves -> Guest 1 deterministically regains leadership
    wire::Key3 old_k;
    CHECK(el.leave(0, &old_k) && old_k == m1);
    CHECK(el.leader_of(m1) == 1);

    // Guest 1 moves to draft m2, leaving Guest 2 in charge of m1.
    CHECK(el.join(1, m2) == 1);
    CHECK(el.leader_of(m1) == 2);
    CHECK(el.leader_of(m2) == 1);
    wire::Key3 g1;
    CHECK(el.group_of(1, g1) && g1 == m2);

    // Guest 2 leaves m1 -> empty
    CHECK(el.leave(2, &old_k) && old_k == m1);
    CHECK(el.leader_of(m1) == kNoLeader);
    CHECK(!el.leave(2));
}

static void test_delta_goals_uncredit_and_deaths()
{
    printf("adventure: delta goals, UncreditGoal, & concurrent same-obj_id deaths (BUG-1653/1670)\n");
    using namespace adventure;
    namespace wa = wire::adventure;

    wire::Key3 mission{{0xBEEFu, 0x366A930Du, 0x408A0000u}};
    HostJournal hj;
    hj.start_run(mission, 0x1234u, 0);

    // Two concurrent +1 goal credits on slot 0 (required 3) accumulate to 2 instead of collapsing to 1
    wa::GoalData g0{0, 0, 1, 7, 0, 3, 0, 1};
    const JournalEntry* e1 = hj.commit_goal_delta(g0, 1);
    CHECK(e1 != nullptr && e1->seq == 1 && e1->kind == EntryKind::Goal && e1->goal.count == 1);
    const JournalEntry* e2 = hj.commit_goal_delta(g0, 1);
    CHECK(e2 != nullptr && e2->seq == 2 && e2->kind == EntryKind::Goal && e2->goal.count == 2);

    // UncreditGoal (-1) decrements 2 -> 1 as EntryKind::GoalUncredit
    const JournalEntry* e3 = hj.commit_goal_delta(g0, -1);
    CHECK(e3 != nullptr && e3->seq == 3 && e3->kind == EntryKind::GoalUncredit && e3->goal.count == 1);

    // Uncrediting below 0 clamps to 0 and second -1 is a no-op
    const JournalEntry* e4 = hj.commit_goal_delta(g0, -1);
    CHECK(e4 != nullptr && e4->seq == 4 && e4->kind == EntryKind::GoalUncredit && e4->goal.count == 0);
    CHECK(hj.commit_goal_delta(g0, -1) == nullptr);

    // Concurrent same-obj_id deaths accumulate via commit_death_delta
    const JournalEntry* d1 = hj.commit_death_delta(0x9999u, 1);
    CHECK(d1 != nullptr && d1->seq == 5 && d1->kind == EntryKind::Death && d1->deaths == 1);
    const JournalEntry* d2 = hj.commit_death_delta(0x9999u, 1);
    CHECK(d2 != nullptr && d2->seq == 6 && d2->kind == EntryKind::Death && d2->deaths == 2);

    // GuestJournal replays Goal, Goal, GoalUncredit, GoalUncredit, Death, Death in strict seq order
    GuestJournal gj;
    CHECK(gj.on_welcome(mission, 0x1234u, 0, 3, 6));
    for (const auto& entry : hj.entries_after(0))
        gj.enqueue(entry);

    auto a1 = gj.next_action(0, 3);
    CHECK(a1.kind == GuestJournal::ActionKind::ApplyGoal && a1.entry.goal.count == 1);
    auto a2 = gj.next_action(0, 3);
    CHECK(a2.kind == GuestJournal::ActionKind::ApplyGoal && a2.entry.goal.count == 2);
    auto a3 = gj.next_action(0, 3);
    CHECK(a3.kind == GuestJournal::ActionKind::ApplyGoalUncredit && a3.entry.goal.count == 1);
    auto a4 = gj.next_action(0, 3);
    CHECK(a4.kind == GuestJournal::ActionKind::ApplyGoalUncredit && a4.entry.goal.count == 0);
    auto a5 = gj.next_action(0, 3);
    CHECK(a5.kind == GuestJournal::ActionKind::ApplyDeath && a5.entry.deaths == 1);
    CHECK(gj.apply_death(a5.seq, 0, [](auto id, auto deaths) { return id == 0x9999u && deaths == 1; }));
    auto a6 = gj.next_action(0, 3);
    CHECK(a6.kind == GuestJournal::ActionKind::ApplyDeath && a6.entry.deaths == 2);
    CHECK(gj.apply_death(a6.seq, 0, [](auto id, auto deaths) { return id == 0x9999u && deaths == 2; }));
    CHECK(gj.next_action(0, 3).kind == GuestJournal::ActionKind::None);
}

static void test_guest_pause_abort_and_respawn()
{
    printf("adventure: Guest Pause Abort (4->6) & GuestRespawnState (BUG-1653/1670)\n");
    using namespace adventure;

    // Play-mode local failure (3 -> 6) is held while run active without leader outcome
    CHECK(should_hold_guest_state_ex(3, 6, true, false));
    // Pause-menu explicit Abort (4 -> 6) is NOT held so guest can exit cleanly
    CHECK(!should_hold_guest_state_ex(4, 6, true, false));
    // Leader outcome received -> never held
    CHECK(!should_hold_guest_state_ex(3, 6, true, true));

    // Teammate revive within 4 m after 0.5 s + 3 s grace window + 45 s revive cooldown (BUG-1816 GD-18)
    GuestRespawnState rs;
    CHECK(rs.lives_remaining == GuestRespawnState::kDefaultLives);
    float p[3] = {10.f, 20.f, 30.f};
    CHECK(!rs.is_protected(10.0));
    CHECK(rs.on_lethal_hit(10.0, p));
    CHECK(!rs.on_lethal_hit(10.1, p)); // already downed
    CHECK(rs.is_protected(10.2));
    CHECK(rs.tick(10.3, 2.0f) == GuestRespawnState::Event::None); // < 0.5 s delay
    CHECK(rs.tick(10.6, 5.0f) == GuestRespawnState::Event::None); // > 4 m away
    CHECK(rs.tick(10.7, 3.5f) == GuestRespawnState::Event::RevivedByTeammate);
    CHECK(!rs.downed);
    CHECK(rs.lives_remaining == GuestRespawnState::kDefaultLives); // teammate revive preserves shared lives
    CHECK(rs.on_revive_cooldown(20.0));
    CHECK(rs.is_protected(12.5));  // inside 3 s grace
    CHECK(!rs.is_protected(14.0)); // grace expired

    // Auto-respawn after 5 s when no teammate is near (consumes 1 shared life)
    CHECK(rs.on_lethal_hit(20.0, p));
    CHECK(!rs.allow_teammate_revive); // inside 45 s revive cooldown
    CHECK(rs.tick(24.9, 50.f) == GuestRespawnState::Event::None);
    CHECK(rs.tick(25.0, 50.f) == GuestRespawnState::Event::RespawnAtSpawn);
    CHECK(rs.lives_remaining == GuestRespawnState::kDefaultLives - 1);
    CHECK(!rs.downed && rs.is_protected(27.0) && !rs.is_protected(28.5));
}

static void test_ext_wire_codecs()
{
    printf("adventure: extended wire codecs (BUG-1653/1670)\n");
    using namespace adventure::ext;
    wire::Key3 mission{{0x12345678u, 0x366A930Du, 0x408A0000u}};
    wire::adventure::RunHeader hdr{mission, 0xABCDu};

    {
        Presence pr{1, 3, mission, mission, "Test Adventure"};
        check_roundtrip_and_prefixes(pr);
        CHECK(pr.offers_invite());
        pr.state = 4;
        CHECK(pr.offers_invite()); // Esc
        for (uint8_t state : {5, 6}) {
            pr.state = state;
            CHECK(!pr.offers_invite()); // a legacy sender still advertises its key at the result screen
            CHECK(pr.active && pr.mission == mission);
        }
        pr.state = 3;
        CHECK(pr.offers_invite()); // Play Again
        pr.active = 0;
        CHECK(!pr.offers_invite());
        pr.active = 1;
        pr.raw_key = {};
        CHECK(!pr.offers_invite());
    }
    {
        LeaderInfo li{mission, 1, 3};
        check_roundtrip_and_prefixes(li);
    }
    {
        RelayEnvelope env{2, 1, 17, 1, {0xDE, 0xAD, 0xBE, 0xEF}};
        check_roundtrip_and_prefixes(env);
    }
    {
        ProposeDelta pd{hdr, {0, 1, 1, 7, 0, 2, 0, 5}, -1};
        check_roundtrip_and_prefixes(pd);
        // Zero delta rejected
        pd.delta = 0;
        auto b = encode_msg(pd);
        net::Reader r(b.data(), b.size());
        ProposeDelta out;
        CHECK(!out.read(r));
    }
    {
        Uncredit uc{hdr, 7, {0, 1, 0, 7, 0, 1, 0, 5}};
        check_roundtrip_and_prefixes(uc);
    }
    {
        DeathDelta dd{hdr, 0x55AAu, 1, 1};
        check_roundtrip_and_prefixes(dd);
    }
    {
        PropEvent ev{hdr, PROP_GATE_OPEN, 0x1111u, 4, {1.f, 2.f, 3.f}, 50.f, 100.f, 2, 0x2222u};
        check_roundtrip_and_prefixes(ev);
    }
    {
        AbilityFx fx{hdr, AB_POISON_DOT, 777u, 3, 0x1Fu, 6.f, 12.f, {1.f, 0.f, 0.f}};
        check_roundtrip_and_prefixes(fx);
    }
    {
        TimeSync ts1{hdr, TIME_PAUSE, 1};
        check_roundtrip_and_prefixes(ts1);
        TimeSync ts2{hdr, TIME_SPEED, 2};
        check_roundtrip_and_prefixes(ts2);
        // Out-of-range speed rejected
        TimeSync bad{hdr, TIME_SPEED, 5};
        auto b = encode_msg(bad);
        net::Reader r(b.data(), b.size());
        TimeSync out;
        CHECK(!out.read(r));
    }
    {
        VehicleBatch vb;
        vb.hdr = hdr;
        vb.time_ms = 42000;
        vb.vehicles.push_back({901u, 0xFACEu, 5, {10.f, 20.f, 30.f}, {0.f, 0.f, 0.f, 1.f}, 80.f, 100.f, 0});
        check_roundtrip_and_prefixes(vb);
    }
}

static void test_v0871_pause_compat_echo_and_finiteness()
{
    printf("adventure: BUG-1696/BUG-1697 pause token, 0.8.6 compat gating, 3-4p guest-leader echo, NaN guards\n");
    using namespace adventure;
    using namespace adventure::ext;

    // 1. Registered Spore "gameplay" pause token (0x04BF38A7), never unregistered "SCGA" (0x53434741)
    CHECK(kGaPauseToken == 0x04BF38A7u);
    CHECK(kGaPauseToken != 0x53434741u);

    // 2. 0.8.6 <-> 0.8.7 play_full compat gating (without bumping messages.def)
    std::vector<net::FamilyRev> v086_host = {
        {(uint8_t)net::Family::creature, 1, 7},
        {(uint8_t)net::Family::space, 1, 10},
    };
    std::vector<net::FamilyRev> v087_host = {
        {(uint8_t)net::Family::creature, 1, 7},
        {(uint8_t)net::Family::space, 1, 11},
    };
    std::vector<net::FamilyRev> pre_ga_host = {
        {(uint8_t)net::Family::creature, 1, 3},
        {(uint8_t)net::Family::space, 1, 11},
    };
    CHECK(peer_supports(v086_host, true));
    CHECK(!peer_supports_play_full(v086_host, true, false));  // v0.8.6 host -> fall back to K_PROPOSE / K_DEATH
    CHECK(peer_supports_play_full(v087_host, true, false));   // v0.8.7 host -> delta kinds enabled
    CHECK(peer_supports_play_full(v086_host, true, true));    // explicit K_LEADER_INFO seen -> enabled
    CHECK(!peer_supports_play_full(v087_host, false, false)); // no families negotiated -> false
    CHECK(!peer_supports_play_full(pre_ga_host, true, false));

    // 3. 3-4p elected Guest leader relay targets & self-echo suppression
    {
        // 3p: Host 0 (outside), Guest 1 (elected leader), Guest 2 (author) -> zero relay targets!
        auto t3 = guest_leader_relay_targets({0, 1, 2}, /*self=*/1, /*except=*/2);
        CHECK(t3.empty());

        // 4p: Host 0, Guest 1 (leader), Guest 2 (author), Guest 3 (other) -> only Guest 3
        auto t4 = guest_leader_relay_targets({0, 1, 2, 3}, /*self=*/1, /*except=*/2);
        CHECK(t4.size() == 1 && t4[0] == 3);

        // 4p broadcast with no exclusion (except=0xFF) -> Guests 2 and 3, never Host 0 or self 1
        auto tb = guest_leader_relay_targets({0, 1, 2, 3}, /*self=*/1, /*except=*/0xFF);
        CHECK(tb.size() == 2 && tb[0] == 2 && tb[1] == 3);

        CHECK(is_self_echo(2, 2));
        CHECK(!is_self_echo(2, 3));
        CHECK(!is_self_echo(2, 0xFF));
    }

    // 4. Non-finite floats rejected on wire decoders
    wire::Key3 m{{0x1234u, kAdventureResourceType, kAdventureGroup}};
    wire::adventure::RunHeader hdr{m, 0x99u};
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();
    {
        PropEvent ev{hdr, PROP_DAMAGE, 0x11u, 1, {nan_f, 0.f, 0.f}, 10.f, 100.f, 2, 0};
        auto b = encode_msg(ev);
        net::Reader r(b.data(), b.size());
        PropEvent out;
        CHECK(!out.read(r));
    }
    {
        AbilityFx fx{hdr, AB_KNOCKBACK, 5u, 1, 0x1Fu, 0.f, 10.f, {inf_f, 0.f, 0.f}};
        auto b = encode_msg(fx);
        net::Reader r(b.data(), b.size());
        AbilityFx out;
        CHECK(!out.read(r));
    }
    {
        VehicleBatch vb;
        vb.hdr = hdr;
        vb.time_ms = 100;
        vb.vehicles.push_back({1u, 2u, 0, {0.f, nan_f, 0.f}, {0.f, 0.f, 0.f, 1.f}, 10.f, 100.f, 0});
        auto b = encode_msg(vb);
        net::Reader r(b.data(), b.size());
        VehicleBatch out;
        CHECK(!out.read(r));
    }
}

static void test_v0873_bug1737_1738_1740_ga_play()
{
    printf("adventure: BUG-1737/1738/1740 multi-step credit, rapid pickups, outcome catch-up, mid-run handoff, caps\n");
    using namespace adventure;
    namespace wa = wire::adventure;

    // 1. BUG-1737: credit_goal_steps advances multiple steps up to 16
    CHECK(credit_goal_steps(0, 0, 3) == 3);
    CHECK(credit_goal_steps(0, 2, 5) == 3);
    CHECK(credit_goal_steps(0, 0, 30) == 16);
    CHECK(credit_goal_steps(0, 0, 0) == 1);
    CHECK(credit_goal_steps(0, 3, 3) == 0);
    CHECK(credit_goal_steps(1, 0, 5) == 0);

    // 2. BUG-1737: FollowerProposalDedup allows rapid distinct-item pickups within 0.75 s
    FollowerProposalDedup dedup;
    CHECK(dedup.accept(10, 0, 1, 0x1001u, 5, 100.0));
    // Distinct item collected in same tick and 0.1 s later must NOT be dropped
    CHECK(dedup.accept(10, 0, 1, 0x1002u, 5, 100.0));
    CHECK(dedup.accept(10, 0, 1, 0x1003u, 5, 100.1));
    // Same item pointer within 0.75 s IS suppressed, then accepted after 0.75 s
    CHECK(!dedup.accept(10, 0, 1, 0x1001u, 5, 100.2));
    CHECK(dedup.accept(10, 0, 1, 0x1001u, 5, 100.8));
    // Null spatial: same tick suppressed, distinct tick allowed for required > 1, throttled for required == 1
    CHECK(dedup.accept(10, 0, 2, 0u, 5, 101.0));
    CHECK(!dedup.accept(10, 0, 2, 0u, 5, 101.0));
    CHECK(dedup.accept(10, 0, 2, 0u, 5, 101.05));
    CHECK(dedup.accept(10, 0, 3, 0u, 1, 102.0));
    CHECK(!dedup.accept(10, 0, 3, 0u, 1, 102.2));
    // New run_id resets history immediately
    CHECK(dedup.accept(11, 0, 3, 0u, 1, 102.2));

    // 3. BUG-1738: GuestJournal fast-forwards contiguous Act + Outcome directly to ApplyOutcome on win/loss
    wire::Key3 mission{{0xAABBCCDDu, kAdventureResourceType, kAdventureGroup}};
    {
        GuestJournal gj;
        CHECK(gj.on_welcome(mission, 0x301u, 1, 5, 2));
        JournalEntry e1;
        e1.seq = 1;
        e1.kind = EntryKind::Act;
        e1.act = 1;
        JournalEntry e2;
        e2.seq = 2;
        e2.kind = EntryKind::Outcome;
        e2.outcome_state = 5;
        CHECK(gj.enqueue(e1));
        CHECK(gj.enqueue(e2));
        auto a = gj.next_action(0, 3);
        CHECK(a.kind == GuestJournal::ActionKind::ApplyOutcome && a.seq == 2 && a.entry.outcome_state == 5);
        CHECK(gj.applied_seq == 2 && gj.pending.empty() && gj.outcome_applied == 5);
    }
    // With a missing sequence gap before Outcome, GuestJournal does NOT skip seq 2; it still emits JumpToAct(1)
    {
        GuestJournal gj;
        CHECK(gj.on_welcome(mission, 0x302u, 1, 6, 3));
        JournalEntry e1;
        e1.seq = 1;
        e1.kind = EntryKind::Act;
        e1.act = 1;
        JournalEntry e3;
        e3.seq = 3;
        e3.kind = EntryKind::Outcome;
        e3.outcome_state = 6;
        CHECK(gj.enqueue(e1));
        CHECK(gj.enqueue(e3));
        auto a = gj.next_action(0, 3);
        CHECK(a.kind == GuestJournal::ActionKind::JumpToAct && a.target_act == 1);
    }

    // 4. BUG-1738: should_guest_restart_for_new_run does NOT restart surviving followers on mid-run leader handoff
    CHECK(!should_guest_restart_for_new_run(3, false, 1, 1, 1));
    CHECK(!should_guest_restart_for_new_run(3, false, 1, 2, 2));
    CHECK(should_guest_restart_for_new_run(3, false, 2, 2, 1));  // act ahead -> restart
    CHECK(should_guest_restart_for_new_run(3, false, 0, 1, 0));  // fresh act-0 run with completed -> restart

    // 5. BUG-1740: HostJournal positive delta cap by g.required & entries cap (4096)
    {
        HostJournal hj;
        hj.start_run(mission, 0x401u, 0);
        wa::GoalData g{0, 0, 7, 1, 0, 2, 0, 0};
        CHECK(hj.commit_goal_delta(g, 1) != nullptr);
        CHECK(hj.commit_goal_delta(g, 1) != nullptr);
        // Already at required (2/2): further +1 must be rejected
        CHECK(hj.commit_goal_delta(g, 1) == nullptr);

        // Entries cap at kMaxEntries (4096) via alternating +1 / -1 deltas
        for (size_t i = 0; i < HostJournal::kMaxEntries + 100; i++) {
            int32_t d = (i % 2 == 0) ? -1 : 1;
            hj.commit_goal_delta(g, d);
        }
        CHECK(hj.entries.size() == HostJournal::kMaxEntries);
    }

    // 6. BUG-1740: GuestJournal::pending capped at kMaxPending (512) and prioritizes lower seqs
    {
        GuestJournal gj;
        CHECK(gj.on_welcome(mission, 0x402u, 0, 3, 0));
        for (uint32_t s = 2; s <= GuestJournal::kMaxPending + 20; s++) {
            JournalEntry e;
            e.seq = s;
            e.kind = EntryKind::Death;
            e.object_id = s;
            e.deaths = 1;
            gj.enqueue(e);
        }
        CHECK(gj.pending.size() == GuestJournal::kMaxPending);
        // Seq 1 (the next needed entry!) must still be accepted by evicting the highest-seq entry
        JournalEntry e1;
        e1.seq = 1;
        e1.kind = EntryKind::Death;
        e1.object_id = 1;
        e1.deaths = 1;
        CHECK(gj.enqueue(e1));
        CHECK(gj.pending.size() == GuestJournal::kMaxPending);
        auto a = gj.next_action(0, 3);
        CHECK(a.kind == GuestJournal::ActionKind::ApplyDeath && a.seq == 1);
    }

    // 7. BUG-1740: PeerElection::has_member verifies unicast relay target membership
    {
        PeerElection el;
        wire::Key3 mA{{1u, 2u, 3u}}, mB{{4u, 5u, 6u}};
        el.join(1, mA);
        el.join(2, mA);
        el.join(3, mB);
        CHECK(el.has_member(mA, 1));
        CHECK(el.has_member(mA, 2));
        CHECK(!el.has_member(mA, 3));
        CHECK(el.has_member(mB, 3));
        CHECK(!el.has_member(mB, 1));
    }
}

static void test_v0875_bug1789_1790_ga_and_editor_ext()
{
    using namespace adventure;
    wire::Key3 mission = {{0xAA11BB22u, 0x030BDEE3u, 0x408A0000u}};

    // 1. BUG-1789 (GAW-02): HostJournal::seed_goal_count prevents mid-act leader handoff goal softlock
    {
        HostJournal hj;
        // Inactive journal ignores seed
        hj.seed_goal_count(1, 0, 2);
        CHECK(hj.goal_counts.empty());

        hj.start_run(mission, 0x777u, 1);
        hj.seed_goal_count(1, 0, 2);
        hj.seed_goal_count(1, 0, 1); // never downgrades higher seeded count
        CHECK(hj.goal_counts[HostJournal::goal_key(1, 0)] == 2u);

        // Out-of-bounds act/slot ignored, oversized count clamped
        hj.seed_goal_count(wire::adventure::kMaxAct + 1, 0, 1);
        hj.seed_goal_count(1, wire::adventure::kMaxGoalSlot + 1, 1);
        hj.seed_goal_count(1, 2, wire::adventure::kMaxGoalCount + 50);
        CHECK(hj.goal_counts[HostJournal::goal_key(1, 2)] == wire::adventure::kMaxGoalCount);

        // Delta +1 on seeded 2/3 completes to 3/3 instead of stalling at 1/3
        wire::adventure::GoalData g;
        g.act = 1;
        g.slot = 0;
        g.required = 3;
        const JournalEntry* e1 = hj.commit_goal_delta(g, 1);
        CHECK(e1 != nullptr && e1->goal.count == 3u);
        // Further +1 past required=3 is ignored
        CHECK(hj.commit_goal_delta(g, 1) == nullptr);
        // Uncredit (-1) drops cleanly from 3 -> 2
        const JournalEntry* e2 = hj.commit_goal_delta(g, -1);
        CHECK(e2 != nullptr && e2->kind == EntryKind::GoalUncredit && e2->goal.count == 2u);
    }

    // 2. BUG-1790 (GAW-08): EdPresence optional trailing prev_draft_key wire compatibility & migration
    {
        wire::Key3 old_dk = {{0x00000000u, 0x00000000u, 0x00000000u}};
        wire::Key3 new_dk = {{0x12345678u, 0x030BDEE3u, 0x408A0000u}};

        // Legacy 13-byte EdPresence (no trailing prev_draft_key)
        adv_editor_ext::EdPresence legacy;
        legacy.draft_key = new_dk;
        legacy.active = 1u;
        net::Writer w_old;
        legacy.write(w_old);
        CHECK(w_old.data.size() == 13u);

        adv_editor_ext::EdPresence decoded_old;
        net::Reader r_old(w_old.data.data(), w_old.data.size());
        CHECK(decoded_old.read(r_old));
        CHECK(decoded_old.draft_key == new_dk && decoded_old.active == 1u && !decoded_old.has_prev_draft_key);

        // New 25-byte EdPresence carrying prev_draft_key migration hint
        adv_editor_ext::EdPresence mig;
        mig.draft_key = new_dk;
        mig.active = 1u;
        mig.has_prev_draft_key = true;
        mig.prev_draft_key = old_dk;
        net::Writer w_mig;
        mig.write(w_mig);
        CHECK(w_mig.data.size() == 25u);

        adv_editor_ext::EdPresence decoded_mig;
        net::Reader r_mig(w_mig.data.data(), w_mig.data.size());
        CHECK(decoded_mig.read(r_mig));
        CHECK(decoded_mig.draft_key == new_dk && decoded_mig.active == 1u);
        CHECK(decoded_mig.has_prev_draft_key && decoded_mig.prev_draft_key == old_dk);

        // Older 0.8.7.4 decoder reading only first 13 bytes still succeeds cleanly
        net::Reader r_compat(w_mig.data.data(), w_mig.data.size());
        wire::Key3 compat_dk = wire::get_key(r_compat);
        uint8_t compat_active = r_compat.u8();
        CHECK(r_compat.ok() && compat_dk == new_dk && compat_active == 1u);

        // 3-4p Guest Leader Save migration keeps all guests in one group under Guest Leader 1
        PeerElection el;
        wire::Key3 unsaved_ek = {{0xED000001u, 0u, 0u}};
        el.join(1, unsaved_ek);
        el.join(2, unsaved_ek);
        el.join(3, unsaved_ek);
        CHECK(el.leader_of(unsaved_ek) == 1);
        el.migrate_group(unsaved_ek, new_dk);
        CHECK(el.members_of(unsaved_ek).empty());
        auto members = el.members_of(new_dk);
        CHECK(members.size() == 3 && el.leader_of(new_dk) == 1);
    }
}

static void test_v0882_bug1816_ga_play_design()
{
    printf("adventure: BUG-1816 GD-18/GD-44/GD-63 shared lives, revive CD, symmetric scaling, pickups, heal, time, gather\n");
    using namespace adventure;
    wire::Key3 mission = {{0xBB22CC33u, 0x030BDEE3u, 0x408A0000u}};
    wire::adventure::RunHeader hdr{mission, 0x55AAu};

    // 1. GD-18: Finite shared lives, 50% revive HP, 45 s revive cooldown, anchor pose, OutOfLives
    {
        GuestRespawnState rs;
        CHECK(GuestRespawnState::kDefaultLives == 4u);
        CHECK(GuestRespawnState::kReviveCooldownSec == 45.0);
        CHECK(std::fabs(GuestRespawnState::revive_health(200.f) - 100.f) < 1e-4f);
        CHECK(std::fabs(GuestRespawnState::revive_health(1.f) - 1.f) < 1e-4f);
        CHECK(std::fabs(GuestRespawnState::revive_health(0.f) - 1.f) < 1e-4f);

        float pos[3] = {5.f, 6.f, 7.f};
        float rot[4] = {0.f, 0.7071f, 0.f, 0.7071f};
        CHECK(rs.on_lethal_hit(10.0, pos, rot));
        CHECK(rs.downed && rs.allow_teammate_revive);
        CHECK(std::fabs(rs.anchor_rot[1] - 0.7071f) < 1e-4f);
        CHECK(rs.tick(10.6, 2.0f) == GuestRespawnState::Event::RevivedByTeammate);
        CHECK(!rs.downed && rs.lives_remaining == 4u);
        CHECK(rs.on_revive_cooldown(55.0) && rs.revive_cooldown_left(55.0) > 0.5);
        CHECK(!rs.on_revive_cooldown(56.0));

        // Second down during 45 s revive CD blocks teammate revive even at 1 m; forces 5 s auto-respawn costing 1 life
        CHECK(rs.on_lethal_hit(20.0, pos, rot));
        CHECK(!rs.allow_teammate_revive);
        CHECK(rs.tick(21.0, 1.0f) == GuestRespawnState::Event::None);
        CHECK(rs.tick(25.0, 1.0f) == GuestRespawnState::Event::RespawnAtSpawn);
        CHECK(rs.lives_remaining == 3u); // 4 -> 3; revive CD reset to 25 + 45 = 70 s

        // After 45 s cooldown expires (t=70.5), teammate revive works again
        CHECK(!rs.on_revive_cooldown(70.5));
        CHECK(rs.on_lethal_hit(70.5, pos));
        CHECK(rs.allow_teammate_revive);
        CHECK(rs.tick(71.1, 2.5f) == GuestRespawnState::Event::RevivedByTeammate);
        CHECK(rs.lives_remaining == 3u);

        // BUG-1871: All 4 default shared lives are usable (4->3, 3->2, 2->1, 1->0 all respawn; 5th fails).
        rs.reset(GuestRespawnState::kDefaultLives);
        for (int i = 0; i < 4; i++) {
            double t0 = 100.0 + i * 20.0;
            CHECK(rs.on_lethal_hit(t0, pos));
            CHECK(rs.tick(t0 + GuestRespawnState::kRespawnDelaySec, 50.f) == GuestRespawnState::Event::RespawnAtSpawn);
            CHECK(rs.lives_remaining == (uint8_t)(3 - i));
        }
        CHECK(rs.lives_remaining == 0u);
        CHECK(!rs.on_lethal_hit(200.0, pos)); // 5th death cannot enter downed state at 0 lives

        // If lives drop to 0 externally while downed (teammate took last life), auto-respawn fires OutOfLives.
        rs.reset(1u);
        CHECK(rs.on_lethal_hit(300.0, pos));
        rs.lives_remaining = 0u;
        CHECK(rs.tick(305.0, 50.f) == GuestRespawnState::Event::OutOfLives);
        CHECK(rs.lives_remaining == 0u);
        rs.reset();
        CHECK(rs.lives_remaining == GuestRespawnState::kDefaultLives);
    }

    // 2. GD-18: PartyLivesState symmetric Leader & Follower rescue / wipe / out-of-lives rules
    {
        PartyLivesState pl;
        pl.set_active(0, true);
        pl.set_active(1, true);
        CHECK(pl.active_count() == 2u);
        CHECK(pl.has_standing_teammate(0) && pl.has_standing_teammate(1));
        CHECK(!pl.should_fail_mission());

        // Leader (0) goes down while Follower (1) is standing -> rescueable, NOT mission fail
        pl.set_downed(0, true);
        CHECK(pl.is_downed(0) && !pl.is_downed(1));
        CHECK(!pl.all_downed() && !pl.should_fail_mission());
        CHECK(!pl.has_standing_teammate(1)); // Follower has no standing teammate left
        CHECK(pl.has_standing_teammate(0));  // Leader still has standing Follower

        // Follower (1) also goes down -> all players downed -> fail mission!
        pl.set_downed(1, true);
        CHECK(pl.all_downed() && pl.should_fail_mission());

        // Reviving Leader clears wipe
        pl.set_downed(0, false);
        CHECK(!pl.all_downed() && !pl.should_fail_mission());

        // BUG-1871: All 4 shared lives (4->3->2->1->0) succeed; standing captains at 0 lives do NOT fail!
        // Only a 5th consume_life() attempt at 0 lives (or all_downed() at 0 lives) fails the mission.
        CHECK(pl.consume_life() && pl.lives_remaining == 3u && !pl.should_fail_mission()); // 4 -> 3
        CHECK(pl.consume_life() && pl.lives_remaining == 2u && !pl.should_fail_mission()); // 3 -> 2
        CHECK(pl.consume_life() && pl.lives_remaining == 1u && !pl.should_fail_mission()); // 2 -> 1
        CHECK(pl.consume_life() && pl.lives_remaining == 0u && !pl.should_fail_mission()); // 1 -> 0 (still standing!)
        CHECK(!pl.consume_life() && pl.lives_remaining == 0u && pl.should_fail_mission()); // 5th attempt fails!

        // Standing alive at 0 lives fails only when all captains go down
        pl.reset(0u);
        pl.set_active(0, true);
        pl.set_active(1, true);
        CHECK(!pl.should_fail_mission());
        pl.set_downed(0, true);
        CHECK(!pl.should_fail_mission());
        pl.set_downed(1, true);
        CHECK(pl.all_downed() && pl.should_fail_mission());

        // Leaving peer clears active + downed bits
        pl.reset();
        pl.set_active(0, true);
        pl.set_active(1, true);
        pl.set_downed(0, true);
        pl.set_active(1, false);
        CHECK(pl.active_count() == 1u && pl.all_downed() && pl.should_fail_mission());
    }

    // 3. GD-18: PartyLifeMsg wire roundtrip, prefixes, and validation
    {
        ext::PartyLifeMsg m{hdr, ext::LIFE_STATE, 0u, 3u, 0x05u};
        check_roundtrip_and_prefixes(m);
        for (uint8_t bad_op : {uint8_t(0), uint8_t(6)}) {
            ext::PartyLifeMsg bad = m;
            bad.op = bad_op;
            auto b = encode_msg(bad);
            net::Reader r(b.data(), b.size());
            ext::PartyLifeMsg out;
            CHECK(!out.read(r));
        }
        {
            ext::PartyLifeMsg bad = m;
            bad.lives_remaining = 33u;
            auto b = encode_msg(bad);
            net::Reader r(b.data(), b.size());
            ext::PartyLifeMsg out;
            CHECK(!out.read(r));
        }
    }

    // 4. GD-44 + BUG-2076: Symmetric GA Play party difficulty scaling across Host Leader, Guest Leader, and Followers
    {
        // Solo always 100%
        for (int c = 0; c <= 6; c++)
            CHECK(adventure_party_percent(c, 1) == 100);
        // Fixed choices for 2..4p (including 250% and 300% tiers)
        CHECK(adventure_party_percent(0, 2) == 100);
        CHECK(adventure_party_percent(1, 2) == 125);
        CHECK(adventure_party_percent(2, 3) == 150);
        CHECK(adventure_party_percent(3, 4) == 200);
        CHECK(adventure_party_percent(5, 2) == 250);
        CHECK(adventure_party_percent(6, 4) == 300);
        // Auto (4): +25% per extra captain (capped at 200%)
        CHECK(adventure_party_percent(4, 2) == 125);
        CHECK(adventure_party_percent(4, 3) == 150);
        CHECK(adventure_party_percent(4, 4) == 175);
        CHECK(adventure_party_percent(4, 10) == 200);

        // Verify exact damage symmetry: Host Leader direct hit + npc.cpp == Guest Leader direct hit == Follower K_HIT
        const float raw_dmg = 40.0f;
        // 2p auto: want_pct = 125, Host npc_pct = 135, Guest Leader npc_pct = 100
        float follower_2p_auto = scale_player_hit_npc(raw_dmg, 125);
        float host_ldr_2p_auto = scale_player_hit_npc(scale_leader_direct_hit_compensation(raw_dmg, 125, 135), 135);
        float guest_ldr_2p_auto = scale_leader_direct_hit_compensation(raw_dmg, 125, 100);
        CHECK(std::fabs(follower_2p_auto - host_ldr_2p_auto) < 1e-4f);
        CHECK(std::fabs(follower_2p_auto - guest_ldr_2p_auto) < 1e-4f);

        // 3p auto: want_pct = 150, Host npc_pct = 170
        float follower_3p_auto = scale_player_hit_npc(raw_dmg, 150);
        float host_ldr_3p_auto = scale_player_hit_npc(scale_leader_direct_hit_compensation(raw_dmg, 150, 170), 170);
        float guest_ldr_3p_auto = scale_leader_direct_hit_compensation(raw_dmg, 150, 100);
        CHECK(std::fabs(follower_3p_auto - host_ldr_3p_auto) < 1e-4f);
        CHECK(std::fabs(follower_3p_auto - guest_ldr_3p_auto) < 1e-4f);

        // 2p fixed 250%: Host npc_pct = 250 (no double-scaling!), Guest Leader npc_pct = 100
        float follower_250 = scale_player_hit_npc(raw_dmg, 250);
        float host_ldr_250 = scale_player_hit_npc(scale_leader_direct_hit_compensation(raw_dmg, 250, 250), 250);
        float guest_ldr_250 = scale_leader_direct_hit_compensation(raw_dmg, 250, 100);
        CHECK(std::fabs(follower_250 - host_ldr_250) < 1e-4f);
        CHECK(std::fabs(follower_250 - guest_ldr_250) < 1e-4f);
    }

    // 5. GD-63: Per-captain pickups, bounded Ally Heal (35 m), Leader-only time sync, Act-jump gather, Quick Join captain key
    {
        // MedKit(1) & EnergyKit(2) stay per-captain; buff pads (3..5) sync
        CHECK(!should_sync_powerup_destroy(0u));
        CHECK(!should_sync_powerup_destroy(1u));
        CHECK(!should_sync_powerup_destroy(2u));
        CHECK(should_sync_powerup_destroy(3u));
        CHECK(should_sync_powerup_destroy(4u));
        CHECK(should_sync_powerup_destroy(5u));
        CHECK(!should_sync_powerup_destroy(6u));

        // Ally Heal bounded to <= 35.0 m
        float cpos[3] = {10.f, 0.f, 0.f};
        float near_p[3] = {45.f, 0.f, 0.f}; // exactly 35 m
        float far_p[3] = {45.1f, 0.f, 0.f}; // > 35 m
        float nan_p[3] = {std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f};
        CHECK(within_ally_heal_range(cpos, near_p));
        CHECK(!within_ally_heal_range(cpos, far_p));
        CHECK(!within_ally_heal_range(cpos, nan_p));

        // Time sync restricted to Run Leader
        CHECK(should_accept_time_sync(true, ext::TIME_PAUSE));
        CHECK(should_accept_time_sync(true, ext::TIME_SPEED));
        CHECK(!should_accept_time_sync(true, 99u));
        CHECK(!should_accept_time_sync(false, ext::TIME_PAUSE));
        CHECK(!should_accept_time_sync(false, ext::TIME_SPEED));

        // Act-jump gather threshold (> 50 m, standing, not cinematic)
        CHECK(!should_gather_on_act_jump(49.9f, false, false));
        CHECK(!should_gather_on_act_jump(50.0f, false, false));
        CHECK(should_gather_on_act_jump(50.1f, false, false));
        CHECK(!should_gather_on_act_jump(120.0f, true, false));
        CHECK(!should_gather_on_act_jump(120.0f, false, true));

        // On a platform above bare terrain, all four slots must be beside the leader, not below the deck.
        const net::Vec3 platforms[] = {{500, 0, 0}, {0, -500, 0}, {0, 0, 500}, {180, 240, -400}};
        for (const auto& p : platforms) {
            net::Vec3 seats[4]{};
            for (uint8_t i = 0; i < 4; ++i) {
                auto& q = seats[i];
                CHECK(act_gather_destination(p, i, q));
                float dx = q.x - p.x, dy = q.y - p.y, dz = q.z - p.z;
                CHECK(std::fabs((p.x * dx + p.y * dy + p.z * dz) / 500.f) < 0.001f);
                CHECK(std::fabs(std::sqrt(dx * dx + dy * dy + dz * dz) - 2.5f) < 0.001f);
                for (int j = 0; j < i; ++j)
                    CHECK(std::hypot(q.x - seats[j].x, q.y - seats[j].y, q.z - seats[j].z) > 3.5f);
            }
        }
        net::Vec3 invalid{};
        CHECK(!act_gather_destination({}, 1, invalid));
        CHECK(!act_gather_destination({0, 0, std::numeric_limits<float>::quiet_NaN()}, 1, invalid));

        // A previous mission's hero must not shadow the current lobby selection.
        CHECK(quick_join_captain(false, true, true) == QuickJoinCaptain::Selected);
        CHECK(quick_join_captain(false, true, false) == QuickJoinCaptain::Selected);
        CHECK(quick_join_captain(true, false, true) == QuickJoinCaptain::Mission);
        CHECK(quick_join_captain(true, false, false) == QuickJoinCaptain::Mission);
        CHECK(quick_join_captain(false, false, true) == QuickJoinCaptain::Previous);
        CHECK(quick_join_captain(false, false, false) == QuickJoinCaptain::Search);

        // Quick Join local own captain key filter
        CHECK(!is_local_own_captain_key(0u));
        CHECK(!is_local_own_captain_key(0x7A001234u)); // partner captain copy
        CHECK(!is_local_own_captain_key(0x7D005678u)); // host world remap
        CHECK(is_local_own_captain_key(0x06543210u));
    }
}

static void test_bug2015_2016_party_lives_security_and_handoff()
{
    printf("adventure: BUG-2015/BUG-2016 LIFE_RESPAWNED downed guard & leader handoff lives preservation\n");
    using namespace adventure;

    // 1. BUG-2015: LIFE_RESPAWNED is only valid when the sender is currently downed; duplicate/spurious respawn cannot drain lives.
    {
        PartyLivesState pl;
        pl.set_active(0, true);
        pl.set_active(1, true);
        CHECK(!pl.is_downed(1) && pl.lives_remaining == 4u);
        // Spurious LIFE_RESPAWNED while standing: leader gate checks is_downed(1) -> must not consume_life()
        if (pl.is_downed(1)) {
            pl.set_downed(1, false);
            pl.consume_life();
        }
        CHECK(pl.lives_remaining == 4u && !pl.should_fail_mission());

        // Legitimate LIFE_DOWNED -> LIFE_RESPAWNED consumes 1 life; duplicate LIFE_RESPAWNED is blocked by !is_downed(1)
        pl.set_downed(1, true);
        CHECK(pl.is_downed(1));
        if (pl.is_downed(1)) {
            pl.set_downed(1, false);
            CHECK(pl.consume_life());
        }
        CHECK(pl.lives_remaining == 3u && !pl.is_downed(1));
        if (pl.is_downed(1)) {
            pl.set_downed(1, false);
            pl.consume_life();
        }
        CHECK(pl.lives_remaining == 3u && !pl.should_fail_mission());
    }

    // 2. BUG-2016: On 2p leader handoff while follower 1 is downed with 2 lives left, preserving party lives
    // and refreshing active members to {1} immediately detects all_downed() -> should_fail_mission().
    {
        PartyLivesState pl;
        pl.reset(2u);
        pl.set_active(0, true);
        pl.set_active(1, true);
        pl.set_downed(1, true);
        CHECK(!pl.should_fail_mission());
        // Leader 0 disconnects -> Guest 1 elected leader, preserves pl and refreshes active_mask to {1}
        pl.set_active(0, false);
        CHECK(pl.lives_remaining == 2u && pl.is_downed(1));
        CHECK(pl.active_count() == 1u && pl.all_downed() && pl.should_fail_mission());
    }

    // 3. BUG-2016: On 3p leader handoff (0 leaves, 1 downed, 2 standing, 1 life left), preserving state keeps
    // 1 life and downed status for new leader 1 without wiping or granting a free self-revive.
    {
        PartyLivesState pl;
        pl.reset(1u);
        pl.set_active(0, true);
        pl.set_active(1, true);
        pl.set_active(2, true);
        pl.set_downed(1, true);
        GuestRespawnState rs;
        rs.reset(1u);
        float p[3] = {1.f, 2.f, 3.f};
        CHECK(rs.on_lethal_hit(50.0, p) && rs.downed);

        pl.set_active(0, false);
        rs.lives_remaining = pl.lives_remaining;
        if (rs.downed)
            pl.set_downed(1, true);
        CHECK(pl.lives_remaining == 1u && pl.is_downed(1) && rs.downed);
        CHECK(pl.active_count() == 2u && !pl.all_downed() && !pl.should_fail_mission());
    }
}

static void test_bug2049_2050_hud_timers_dialog_and_downed()
{
    printf("adventure: BUG-2049 / BUG-2050 timer clamp, fail reason, talk bubble compat, downed/lives HUD\n");
    using namespace adventure;

    wire::adventure::RunHeader hdr{{0x1111u, 0x2222u, 0x3333u}, 0x7777u};

    // 1. Act countdown timer clamp >= 1000 ms on active timed acts (never freezes at 0:00, never invents untimed clock).
    auto clamp_act_timer = [](int32_t incoming_ms, int32_t local_ms) -> int32_t {
        int32_t clamped = incoming_ms;
        if (clamped > 0 && clamped < 1000)
            clamped = 1000;
        else if (clamped <= 0 && local_ms > 0)
            clamped = 1000;
        return clamped;
    };
    CHECK(clamp_act_timer(250, 5000) == 1000);
    CHECK(clamp_act_timer(0, 1200) == 1000);
    CHECK(clamp_act_timer(0, 0) == 0);
    CHECK(clamp_act_timer(42000, 39000) == 42000);

    // 2. K_TIME_SYNC optional 8-byte timer tail (act_timer_ms, elapsed_ms) stays 100% backward-compatible.
    {
        net::Writer w;
        ext::TimeSync base{hdr, ext::TIME_SPEED, 1};
        base.write(w);
        w.u32(42000u);
        w.u32(18500u);
        net::Reader r(w.data.data(), w.data.size());
        ext::TimeSync out;
        CHECK(out.read(r));
        CHECK(out.op == ext::TIME_SPEED && out.value == 1 && r.left() == 8u);
        int32_t act_ms = (int32_t)r.u32();
        int32_t elap_ms = (int32_t)r.u32();
        CHECK(r.ok() && act_ms == 42000 && elap_ms == 18500 && r.left() == 0);
    }

    // 3. K_OUTCOME optional 4-byte fail_reason tail on defeat (state == 6), plus legacy 21-byte compat.
    {
        net::Writer wl;
        wire::adventure::Outcome{hdr, 9u, 6u}.write(wl);
        net::Reader rl(wl.data.data(), wl.data.size());
        wire::adventure::Outcome out_l;
        CHECK(out_l.read(rl) && out_l.state == 6u && rl.left() == 0);

        net::Writer we;
        wire::adventure::Outcome{hdr, 10u, 6u}.write(we);
        we.u32(3u); // fail_reason (e.g. timer expired / captain died)
        net::Reader re(we.data.data(), we.data.size());
        wire::adventure::Outcome out_e;
        CHECK(out_e.read(re) && out_e.state == 6u && re.left() == 4u);
        int32_t reason = (int32_t)re.u32();
        CHECK(re.ok() && reason == 3 && re.left() == 0);
    }

    // 4. Talk-To speech bubble sub-op (10) on ext::K_ABILITY_FX is silently rejected by legacy AbilityFx::read.
    {
        ext::AbilityFx talk;
        talk.hdr = hdr;
        talk.op = 10u; // kAbTalkBubble
        talk.target_host_key = 0x5555u;
        talk.class_id = 4;
        talk.ability_type = 0xABCD1234u;
        talk.dir[0] = 10.f;
        talk.dir[1] = 20.f;
        talk.dir[2] = 30.f;
        net::Writer w;
        talk.write(w);
        net::Reader r_legacy(w.data.data(), w.data.size());
        ext::AbilityFx legacy_out;
        CHECK(!legacy_out.read(r_legacy)); // older peers safely drop sub-op 10 without corrupting state
    }

    // 5. GA downed captain HUD countdown/revive progress and shared party lives counter formatting.
    {
        PartyLivesState pl;
        pl.reset();
        pl.set_active(0, true);
        pl.set_active(1, true);
        GuestRespawnState rs;
        rs.reset();
        float pos[3] = {10.f, 20.f, 30.f};
        CHECK(rs.on_lethal_hit(100.0, pos) && rs.downed && rs.allow_teammate_revive);
        pl.set_downed(1, true);
        CHECK(pl.is_downed(1) && !pl.is_downed(0));

        double now = 100.25;
        double rem = GuestRespawnState::kRespawnDelaySec - (now - rs.downed_at);
        float revive_pct = (float)((now - rs.downed_at) / 0.5);
        CHECK(std::fabs(rem - 4.75) < 1e-6 && std::fabs(revive_pct - 0.5f) < 1e-6f);

        char lives_buf[64];
        snprintf(lives_buf, sizeof lives_buf, "Lives: %u/%u", (unsigned)pl.lives_remaining,
                 (unsigned)PartyLivesState::kDefaultLives);
        CHECK(std::string(lives_buf) == "Lives: 4/4");

        // Teammate arrives within kTeammateReviveDist (4.0 m) at 0.5 s -> revived without spending a shared life.
        CHECK(rs.tick(100.5, 3.0f) == GuestRespawnState::Event::RevivedByTeammate);
        CHECK(!rs.downed && rs.lives_remaining == PartyLivesState::kDefaultLives);
    }
}

static void test_p0_22_23_gate_unlink_and_ability_hit()
{
    using namespace adventure;
    // P0-22: Kind 6 (Bring Key to Gate) matches both (gate, key) and (key, gate); Kind 8 (Pick Up Key) matches key.
    CHECK(should_unlink_goal_on_gate_open(6u, 3, 7, 3, 7));
    CHECK(should_unlink_goal_on_gate_open(6u, 7, 3, 3, 7));
    CHECK(!should_unlink_goal_on_gate_open(6u, 3, 9, 3, 7));
    CHECK(!should_unlink_goal_on_gate_open(6u, 3, 7, -1, 7));
    CHECK(!should_unlink_goal_on_gate_open(6u, 3, 7, 3, -1));
    CHECK(should_unlink_goal_on_gate_open(8u, 7, 0, -1, 7));
    CHECK(should_unlink_goal_on_gate_open(8u, 7, 99, 3, 7));
    CHECK(!should_unlink_goal_on_gate_open(8u, 3, 7, 3, 7));
    CHECK(!should_unlink_goal_on_gate_open(8u, 7, 0, 3, -1));
    CHECK(!should_unlink_goal_on_gate_open(7u, 7, 3, 3, 7));
    CHECK(!should_unlink_goal_on_gate_open(3u, 3, 7, 3, 7));

    // P0-23: ApplyAttackEffect returns bTargetDead (false on living hits); tracking must run for both false and true.
    CHECK(should_track_ability_hit(true, false));
    CHECK(should_track_ability_hit(true, true));
    CHECK(!should_track_ability_hit(false, false));
    CHECK(!should_track_ability_hit(false, true));

    // P0-23: Mind Meld timer defaults to 15000 ms (0x3A98) and converts finite durations cleanly.
    CHECK(mind_meld_duration_ms(15.f) == 15000u);
    CHECK(mind_meld_duration_ms(0.f) == 15000u);
    CHECK(mind_meld_duration_ms(-5.f) == 15000u);
    CHECK(mind_meld_duration_ms(std::numeric_limits<float>::quiet_NaN()) == 15000u);
    CHECK(mind_meld_duration_ms(0.2f) == 1000u);
    CHECK(mind_meld_duration_ms(120.f) == 60000u);

    // P0-23: Cone Stun (effectType == 4) detection with chance gating.
    const uint32_t eff_cone[] = {1u, 4u};
    const float ch_ok[] = {0.5f, 1.0f};
    const float ch_zero[] = {1.0f, 0.0f};
    const float ch_nan[] = {1.0f, std::numeric_limits<float>::quiet_NaN()};
    CHECK(ability_has_cone_stun(eff_cone, 2u, ch_ok, 2u));
    CHECK(ability_has_cone_stun(eff_cone, 2u, nullptr, 0u));
    CHECK(!ability_has_cone_stun(eff_cone, 2u, ch_zero, 2u));
    CHECK(!ability_has_cone_stun(eff_cone, 2u, ch_nan, 2u));
    const uint32_t eff_other[] = {0u, 1u, 2u, 3u};
    const float ch_all[] = {1.f, 1.f, 1.f, 1.f};
    CHECK(!ability_has_cone_stun(eff_other, 4u, ch_all, 4u));
    CHECK(!ability_has_cone_stun(nullptr, 0u, nullptr, 0u));
}

static void test_wave2_ga_p1_44_45_46_47()
{
    using namespace adventure;

    // P1-44: BehaviorTarget kind 1 ("Team") requires avatar political_id match; kind 8 ("The Captain")
    // matches any living non-downed partner puppet regardless of target_id / avatar_pol_id.
    CHECK(should_match_partner_behavior_target(1u, 0x100u, 0x100u, true, false));
    CHECK(!should_match_partner_behavior_target(1u, 0x100u, 0x200u, true, false));
    CHECK(!should_match_partner_behavior_target(1u, 0x100u, 0x100u, true, true));
    CHECK(!should_match_partner_behavior_target(1u, 0x100u, 0x100u, false, false));
    CHECK(should_match_partner_behavior_target(8u, 0u, 0x100u, true, false));
    CHECK(should_match_partner_behavior_target(8u, 0x999u, 0u, true, false));
    CHECK(!should_match_partner_behavior_target(8u, 0u, 0x100u, true, true));
    CHECK(!should_match_partner_behavior_target(8u, 0u, 0x100u, false, false));
    CHECK(!should_match_partner_behavior_target(0u, 0u, 0u, true, false));
    CHECK(!should_match_partner_behavior_target(2u, 0x100u, 0x100u, true, false));

    // P1-45: Fail reasons 2 (Defend-Failed) and 3 (Impossible-Goal) require PB::SetMode (EP1 0x00F1B610);
    // reasons 0, 1, 4 use PB::SetText (0x00F1B520).
    CHECK(!outcome_uses_set_fail_mode(0));
    CHECK(!outcome_uses_set_fail_mode(1));
    CHECK(outcome_uses_set_fail_mode(2));
    CHECK(outcome_uses_set_fail_mode(3));
    CHECK(!outcome_uses_set_fail_mode(4));

    // P1-45 wire backward compatibility: legacy (21 B, no tail), v1 (25 B, fail_reason only), v2 (33 B, reason+slot+type).
    const wire::Key3 mk = {{0x1111u, 0x2222u, 0x3333u}};
    {
        // Legacy peer: K_OUTCOME(6) with no optional tail
        wire::adventure::Outcome base{{mk, 42u}, 7u, 6u};
        net::Writer w;
        base.write(w);
        net::Reader r(w.data.data(), w.data.size());
        wire::adventure::Outcome dec;
        CHECK(dec.read(r));
        OutcomeFailDetail fd;
        read_outcome_fail_tail(r, dec.state, fd);
        CHECK(!fd.has_reason && !fd.has_goal && fd.goal_slot == -1 && fd.goal_type == 0);
    }
    {
        // v1 peer (BUG-2049): K_OUTCOME(6) with 4-byte fail_reason only (reason 1 = timeout)
        wire::adventure::Outcome base{{mk, 42u}, 8u, 6u};
        OutcomeFailDetail tx;
        tx.has_reason = true;
        tx.fail_reason = 1;
        net::Writer w;
        base.write(w);
        write_outcome_fail_tail(w, base.state, tx);
        CHECK(w.data.size() == 25u);
        net::Reader r(w.data.data(), w.data.size());
        wire::adventure::Outcome dec;
        CHECK(dec.read(r));
        OutcomeFailDetail rx;
        read_outcome_fail_tail(r, dec.state, rx);
        CHECK(rx.has_reason && rx.fail_reason == 1 && !rx.has_goal && rx.goal_slot == -1);
    }
    {
        // v2 peer (P1-45): K_OUTCOME(6) with Defend-Failed (reason 2, goal_slot 3, goal_type 11)
        wire::adventure::Outcome base{{mk, 42u}, 9u, 6u};
        OutcomeFailDetail tx;
        tx.has_reason = true;
        tx.fail_reason = 2;
        tx.has_goal = true;
        tx.goal_slot = 3;
        tx.goal_type = 11;
        net::Writer w;
        base.write(w);
        write_outcome_fail_tail(w, base.state, tx);
        CHECK(w.data.size() == 33u);
        net::Reader r(w.data.data(), w.data.size());
        wire::adventure::Outcome dec;
        CHECK(dec.read(r));
        OutcomeFailDetail rx;
        read_outcome_fail_tail(r, dec.state, rx);
        CHECK(rx.has_reason && rx.fail_reason == 2 && rx.has_goal && rx.goal_slot == 3 && rx.goal_type == 11);

        // Old v1 reader reads base + fail_reason and leaves trailing 8 bytes unread without failing.
        net::Reader r_old(w.data.data(), w.data.size());
        wire::adventure::Outcome dec_old;
        CHECK(dec_old.read(r_old));
        CHECK(r_old.left() >= 4u);
        CHECK((int32_t)r_old.u32() == 2);
        CHECK(r_old.ok());
    }
    {
        // v2 peer: out-of-range goal_slot (-1) preserves fail_reason and goal_type while setting has_goal=false.
        wire::adventure::Outcome base{{mk, 42u}, 10u, 6u};
        OutcomeFailDetail tx{true, 3, true, -1, 5};
        net::Writer w;
        base.write(w);
        write_outcome_fail_tail(w, base.state, tx);
        net::Reader r(w.data.data(), w.data.size());
        wire::adventure::Outcome dec;
        CHECK(dec.read(r));
        OutcomeFailDetail rx;
        read_outcome_fail_tail(r, dec.state, rx);
        CHECK(rx.has_reason && rx.fail_reason == 3 && !rx.has_goal && rx.goal_slot == -1 && rx.goal_type == 5);
    }
    {
        // Victory (state 5) writes no fail tail even if detail is populated.
        wire::adventure::Outcome base{{mk, 42u}, 11u, 5u};
        OutcomeFailDetail tx{true, 2, true, 1, 10};
        net::Writer w;
        base.write(w);
        write_outcome_fail_tail(w, base.state, tx);
        CHECK(w.data.size() == 21u);
    }

    // P1-46: Unregistered SpawnMissingActor entries are pruned on act change; mTabB-registered entries stay managed natively.
    CHECK(should_prune_spawned_missing_for_act(0, 1, false));
    CHECK(should_prune_spawned_missing_for_act(2, 0, false));
    CHECK(!should_prune_spawned_missing_for_act(1, 1, false));
    CHECK(!should_prune_spawned_missing_for_act(0, 1, true));
    CHECK(!should_prune_spawned_missing_for_act(1, 1, true));

    // P1-47: Talk bubbles accept living creatures AND non-creature scenario objects (buildings, vehicles, gates, props).
    CHECK(talk_bubble_target_allowed(true, true, false, false, true));   // living creature
    CHECK(!talk_bubble_target_allowed(true, true, true, false, true));   // dead creature
    CHECK(!talk_bubble_target_allowed(true, true, false, true, true));   // destroyed creature
    CHECK(talk_bubble_target_allowed(true, false, true, false, true));   // talking building/prop (creature_dead ignored!)
    CHECK(talk_bubble_target_allowed(true, false, false, false, true));  // talking vehicle/gate
    CHECK(!talk_bubble_target_allowed(true, false, false, true, true));  // destroyed building/prop
    CHECK(!talk_bubble_target_allowed(true, false, false, false, false));// no scenario identity
    CHECK(!talk_bubble_target_allowed(false, false, false, false, true));// unlisted object
}

static void test_pass2_ga_play_audit_fixes()
{
    using namespace adventure;

    // P0 #278 #4: Mind Meld (0x49) skips AB_POSSE_RECRUIT emission when creature+0xE68 != 0.
    CHECK(should_emit_posse_recruit(false));
    CHECK(!should_emit_posse_recruit(true));

    // P1 #278 #28: g_suppress_goal_credit blocks mirrored CreditGoal double-credits (0 -> 2).
    CHECK(!should_suppress_credit_goal(false));
    CHECK(should_suppress_credit_goal(true));

    // P0 #302 #2: GA vehicle HP sync predicate (paired with g_buildings[lser].hp refresh).
    CHECK(should_sync_vehicle_hp(100.f, 80.f));
    CHECK(should_sync_vehicle_hp(80.f, 80.1f));
    CHECK(!should_sync_vehicle_hp(80.f, 80.02f));
    CHECK(!should_sync_vehicle_hp(80.f, 0.f));
    CHECK(!should_sync_vehicle_hp(80.f, std::numeric_limits<float>::quiet_NaN()));

    // P0 #302 #3: Kind6HoldTracker prevents Bring X to Y / Proximity Hold ping-pong.
    {
        Kind6HoldTracker k6;
        // Single-count (required = 1): Peer 1 enters; Peer 0 outside tries uncredit -> suppressed.
        k6.add_hold(0, 2, 1, 1);
        CHECK(k6.peer_holds(0, 2, 1));
        CHECK(!k6.peer_holds(0, 2, 0));
        CHECK(k6.any_holds(0, 2));
        CHECK(k6.peer_mask(0, 2) == (uint8_t)(1u << 1));
        CHECK(!k6.remove_hold(0, 2, 0, 1)); // Peer 0 did not hold -> suppressed!
        // Peer 0 also enters; Peer 1 leaves -> still held by Peer 0 -> suppressed!
        k6.add_hold(0, 2, 0, 1);
        CHECK(k6.peer_mask(0, 2) == (uint8_t)((1u << 0) | (1u << 1)));
        CHECK(!k6.remove_hold(0, 2, 1, 1));
        CHECK(k6.any_holds(0, 2));
        // Peer 0 leaves -> nobody holds -> uncredit fires!
        CHECK(k6.remove_hold(0, 2, 0, 1));
        CHECK(!k6.any_holds(0, 2));

        // Multi-count (required = 2): Leader brings 2 items; Peer 1 outside suppressed; dropping 1 uncredits.
        k6.add_hold(1, 0, 0, 2);
        k6.add_hold(1, 0, 0, 2);
        CHECK(k6.total_holds(1, 0) == 2u);
        CHECK(!k6.remove_hold(1, 0, 1, 2));
        CHECK(k6.remove_hold(1, 0, 0, 2)); // 2 -> 1 (< required)
        CHECK(k6.remove_hold(1, 0, 0, 2)); // 1 -> 0
        CHECK(!k6.any_holds(1, 0));

        // Departing peer holding Kind 6 drops effective credit on clear_peer.
        k6.add_hold(0, 3, 2, 1);
        k6.add_hold(0, 4, 2, 1);
        k6.add_hold(0, 4, 0, 1);
        auto dropped = k6.clear_peer(2);
        CHECK(dropped.size() == 1u);
        CHECK(dropped[0].act == 0u && dropped[0].slot == 3u && dropped[0].drop_count == 1u);
        CHECK(!k6.any_holds(0, 3));
        CHECK(k6.any_holds(0, 4)); // Peer 0 still holds slot 4
    }
    {
        // FollowerProposalDedup::clear_goal lets a follower re-propose immediately after leaving/re-entering.
        FollowerProposalDedup dedup;
        CHECK(dedup.accept(10, 0, 2, 0x100u, 1, 1.0));
        CHECK(!dedup.accept(10, 0, 2, 0x100u, 1, 1.1));
        dedup.clear_goal(0, 2);
        CHECK(dedup.accept(10, 0, 2, 0x100u, 1, 1.1));
    }

    // P0 #303 #4: GA Esc menu (state == 4) under no-MP-pause is live play, while state==3-gated jobs defer.
    CHECK(is_live_play_state(3, false));
    CHECK(is_live_play_state(3, true));
    CHECK(!is_live_play_state(4, false));
    CHECK(is_live_play_state(4, true));
    CHECK(!is_live_play_state(5, true));
    CHECK(!is_live_play_state(6, true));
    CHECK(!is_live_play_state(0, true));

    // SGA-05: ALL g_adv_jobs entries defer FIFO-intact while Esc menu (state == 4) is open under no-MP-pause.
    CHECK(should_hold_adv_jobs_queue(4, true));
    CHECK(should_hold_adv_jobs_queue(4, false));
    CHECK(!should_hold_adv_jobs_queue(3, true));
    CHECK(!should_hold_adv_jobs_queue(5, true));
    CHECK(!should_hold_adv_jobs_queue(6, true));
    CHECK(!should_hold_adv_jobs_queue(0, true));

    CHECK(!adv_job_requires_state3(0));
    CHECK(adv_job_requires_state3(1));                 // CreditGoal
    CHECK(adv_job_requires_state3(2));                 // UncreditGoal
    CHECK(adv_job_requires_state3(3));                 // KillBuilding (must defer on state == 4!)
    CHECK(adv_job_requires_state3(4));                 // ApplyOutcome (must defer, never discard!)
    CHECK(adv_job_requires_state3(5, ext::PROP_GATE_OPEN));
    CHECK(adv_job_requires_state3(5, ext::PROP_EXPLODE)); // PROP_EXPLODE (must defer on state == 4!)
    CHECK(adv_job_requires_state3(6));                 // AbilityFx (must defer on state == 4!)
    CHECK(adv_job_requires_state3(7));                 // SpawnMissingActor
    CHECK(adv_job_requires_state3(10));                // VehicleKill (must defer on state == 4!)
    CHECK(adv_job_requires_state3(12));                // SyncTimers
    CHECK(adv_job_requires_state3(13));                // TimeSync
    CHECK(adv_job_requires_state3(14));                // ApplyHit (SGA-05 / SGA-22 / PRB-08)
    CHECK(adv_job_requires_state3(15));                // MirrorCreatureDeath (SGA-22)
    CHECK(adv_job_requires_state3(16));                // PlayActorAnim (PRB-08)
    CHECK(adv_job_requires_state3(17));                // SyncVehicles (PRB-08)

    // P1 #278 #30: Poison DoT dedup, 0.25 s cadence, damageType = 7, inclusive final tick; Charge 0x1F 10.0f & !baby.
    CHECK(kPoisonDotDamageType == 7);
    CHECK(std::fabs(kPoisonDotRateSec - 0.25) < 1e-9);
    {
        PoisonDotTracker pd;
        for (int i = 0; i < 10; i++)
            pd.apply_or_refresh(77u, 500u, 20.f, 2.0, 10.0);
        CHECK(pd.size() == 1u); // deduplicated, never stacked 10x!
        float total_dmg = 0.f;
        int total_ticks = 0;
        for (int ms = 250; ms <= 2500; ms += 250) {
            auto due = pd.step(77u, 10.0 + (double)ms / 1000.0);
            for (const auto& t : due) {
                CHECK(t.target_serial == 500u);
                CHECK(std::fabs(t.damage - 5.f) < 1e-4f); // 20 dps * 0.25 s = 5 dmg/tick
                total_dmg += t.damage;
                total_ticks++;
            }
        }
        CHECK(total_ticks == 8); // inclusive final tick at t=12.0 s!
        CHECK(std::fabs(total_dmg - 40.f) < 1e-4f);
        CHECK(pd.empty());

        // Run change prunes stale DoTs.
        pd.apply_or_refresh(77u, 501u, 10.f, 2.0, 20.0);
        CHECK(pd.step(78u, 20.25).empty());
        CHECK(pd.empty());
    }
    CHECK(std::fabs(charge_knockback_strength(100.f, false) - 10.f) < 1e-5f);
    CHECK(std::fabs(charge_knockback_strength(50.f, false) - 5.f) < 1e-5f);
    CHECK(std::fabs(charge_knockback_strength(5.f, false) - 1.f) < 1e-5f);
    CHECK(std::fabs(charge_knockback_strength(500.f, false) - 10.f) < 1e-5f);
    CHECK(charge_knockback_strength(100.f, true) == 0.f); // avatar/baby skipped!
    CHECK(charge_knockback_strength(std::numeric_limits<float>::quiet_NaN(), false) == 0.f);

    // P1 #302 #16: GoalVisitedTracker deduplicates Kind 1 (Move To) & Kind 9 (Give/Deliver) per (act, slot, obj_id).
    {
        GoalVisitedTracker gv;
        CHECK(gv.mark_visited(0, 1, 0xABCDu));
        CHECK(!gv.mark_visited(0, 1, 0xABCDu)); // duplicate visit blocked!
        CHECK(gv.is_visited(0, 1, 0xABCDu));
        CHECK(gv.mark_visited(0, 1, 0xABCEu));  // different landmark allowed
        CHECK(gv.mark_visited(0, 2, 0xABCDu));  // different goal slot allowed
        CHECK(gv.mark_visited(1, 1, 0xABCDu));  // different act allowed
        CHECK(gv.mark_visited(0, 1, 0u));       // obj_id == 0 never blocked
        CHECK(gv.mark_visited(0, 1, 0u));
    }

    // P1 #303 #2 (ga-side): Unified GA party difficulty for solo-in-GA & Space Rivals runs,
    // plus Host vs Guest party_tuning resolution (Guests still scale even when party::percent_now() == 100).
    CHECK(adventure_party_percent(3 /*k200*/, 1, false) == 100); // solo-in-GA -> 100%
    CHECK(adventure_party_percent(4 /*kAuto*/, 1, false) == 100);
    CHECK(adventure_party_percent(3 /*k200*/, 4, true) == 100);  // Space Rivals -> 100%
    CHECK(adventure_party_percent(4 /*kAuto*/, 4, true) == 100); // Space Rivals -> 100%
    CHECK(adventure_party_percent(4 /*kAuto*/, 2, false) == 125);
    CHECK(adventure_party_percent(4 /*kAuto*/, 4, false) == 175);
    CHECK(adventure_party_percent(3 /*k200*/, 2, false) == 200);

    // Guest (elected Run Leader or Follower) with party::percent_now() == 100 still scales 125%-200% in 2p-4p GA.
    CHECK(resolve_ga_party_percent(false, 4 /*kAuto*/, 2, 100, false) == 125);
    CHECK(resolve_ga_party_percent(false, 4 /*kAuto*/, 3, 100, false) == 150);
    CHECK(resolve_ga_party_percent(false, 4 /*kAuto*/, 4, 100, false) == 175);
    CHECK(resolve_ga_party_percent(false, 3 /*k200*/, 2, 100, false) == 200);
    // Guest stays 100% in solo-in-GA and Space Rivals.
    CHECK(resolve_ga_party_percent(false, 4 /*kAuto*/, 1, 100, false) == 100);
    CHECK(resolve_ga_party_percent(false, 3 /*k200*/, 1, 100, false) == 100);
    CHECK(resolve_ga_party_percent(false, 4 /*kAuto*/, 4, 100, true) == 100);
    CHECK(resolve_ga_party_percent(false, 3 /*k200*/, 4, 100, true) == 100);
    // Host respects core.party_tuning off (party_percent_now == 100 with choice != k100) and scales when enabled.
    CHECK(resolve_ga_party_percent(true, 4 /*kAuto*/, 2, 100, false) == 100);
    CHECK(resolve_ga_party_percent(true, 3 /*k200*/, 2, 100, false) == 100);
    CHECK(resolve_ga_party_percent(true, 4 /*kAuto*/, 2, 125, false) == 125);
    CHECK(resolve_ga_party_percent(true, 4 /*kAuto*/, 4, 200, false) == 175);
    CHECK(resolve_ga_party_percent(true, 3 /*k200*/, 2, 200, false) == 200);
    CHECK(resolve_ga_party_percent(true, 4 /*kAuto*/, 1, 200, false) == 100); // solo-in-GA on Host -> 100%
    CHECK(resolve_ga_party_percent(true, 3 /*k200*/, 4, 200, true) == 100);  // Space Rivals on Host -> 100%

    // NPC->avatar pre-scale compensation: 4p lobby pre-scaled 20 dmg -> 40 dmg (200%), solo-in-GA restores 20 dmg (100%).
    CHECK(std::fabs(scale_npc_hit_player_compensation(40.f, 100, 200) - 20.f) < 1e-4f);
    // 2p GA in 4p auto lobby: pre-scaled 20 -> 35 (175%), compensated to 25 (125%).
    CHECK(std::fabs(scale_npc_hit_player_compensation(35.f, 125, 175) - 25.f) < 1e-4f);
    // Equal pct is exact no-op.
    CHECK(scale_npc_hit_player_compensation(20.f, 100, 100) == 20.f);
    // Leader->NPC compensation cancels 4p lobby npc_pct=200 back to 100% for solo-in-GA.
    float comp_hit = scale_leader_direct_hit_compensation(20.f, 100, 200);
    CHECK(std::fabs(scale_player_hit_npc(comp_hit, 200) - 20.f) < 1e-4f);
}

static void test_pass3_sga_play_fixes()
{
    printf("adventure: Pass 3 SGA-05, SGA-21, SGA-25 fixes\n");
    using namespace adventure;

    // SGA-05: Freeze PoisonDotTracker timer accumulation while Esc menu (state == 4) is open under no-MP-pause.
    {
        PoisonDotTracker pd;
        pd.apply_or_refresh(99u, 700u, 20.f, 2.0, 10.0); // 8 ticks of 5 dmg from 10.25 to 12.00
        auto d1 = pd.step(99u, 10.25);
        auto d2 = pd.step(99u, 10.50);
        CHECK(d1.size() == 1u && d2.size() == 1u);

        // Esc opens at t = 10.60 and stays open for 10.0 s (until t = 20.60).
        pd.pause(10.60);
        CHECK(pd.paused);
        pd.pause(15.00); // repeated pause calls while state == 4 must not reset paused_at!
        pd.pause(20.00);

        // Esc closes at t = 20.60: shifted next_tick = 10.75 + 10.0 = 20.75, end_at = 22.00.
        // Zero ticks burst at t = 20.60!
        auto d_resume = pd.step(99u, 20.60);
        CHECK(!pd.paused);
        CHECK(d_resume.empty());

        // Remaining 6 ticks fire cleanly at 20.75..22.00 (no lost ticks, no burst!).
        int rem_ticks = 0;
        float rem_dmg = 0.f;
        for (int ms = 750; ms <= 2500; ms += 250) {
            auto due = pd.step(99u, 20.0 + (double)ms / 1000.0);
            for (const auto& t : due) {
                CHECK(t.target_serial == 700u);
                rem_ticks++;
                rem_dmg += t.damage;
            }
        }
        CHECK(rem_ticks == 6);
        CHECK(std::fabs(rem_dmg - 30.f) < 1e-4f);
        CHECK(pd.empty());

        // Applying a new DoT while paused shifts existing entries up to now without over-shifting the new entry.
        pd.apply_or_refresh(99u, 701u, 10.f, 1.0, 30.0); // next=30.25, end=31.00
        pd.pause(30.10);
        pd.apply_or_refresh(99u, 702u, 10.f, 1.0, 35.10); // 701 shifted +5.0 -> 35.25..36.00; 702 -> 35.35..36.10
        auto d_at_38_10 = pd.step(99u, 38.10);            // resumed after +3.0 -> 701: 38.25, 702: 38.35
        CHECK(d_at_38_10.empty());
        auto d_at_38_25 = pd.step(99u, 38.25);
        CHECK(d_at_38_25.size() == 1u && d_at_38_25[0].target_serial == 701u);
        auto d_at_38_35 = pd.step(99u, 38.35);
        CHECK(d_at_38_35.size() == 1u && d_at_38_35[0].target_serial == 702u);

        pd.pause(39.0);
        pd.clear();
        CHECK(!pd.paused && pd.empty());
    }

    // SGA-21: Unified GA party scaling directly respects core.party_tuning on both Host and Guests
    // (no double-scaling and no is_host()-only tuning probe).
    {
        // core.party_tuning off -> always 100% on both Host and Guests across all choices and party sizes.
        CHECK(resolve_ga_party_percent_tuned(false, 4 /*kAuto*/, 2, false) == 100);
        CHECK(resolve_ga_party_percent_tuned(false, 4 /*kAuto*/, 4, false) == 100);
        CHECK(resolve_ga_party_percent_tuned(false, 3 /*k200*/, 4, false) == 100);
        CHECK(resolve_ga_party_percent_tuned(false, 6 /*k300*/, 4, false) == 100);

        // core.party_tuning on -> exact unified scaling for active GA participants; 100% solo or Space Rivals.
        CHECK(resolve_ga_party_percent_tuned(true, 4 /*kAuto*/, 1, false) == 100);
        CHECK(resolve_ga_party_percent_tuned(true, 3 /*k200*/, 1, false) == 100);
        CHECK(resolve_ga_party_percent_tuned(true, 4 /*kAuto*/, 4, true) == 100);
        CHECK(resolve_ga_party_percent_tuned(true, 6 /*k300*/, 4, true) == 100);
        CHECK(resolve_ga_party_percent_tuned(true, 4 /*kAuto*/, 2, false) == 125);
        CHECK(resolve_ga_party_percent_tuned(true, 4 /*kAuto*/, 3, false) == 150);
        CHECK(resolve_ga_party_percent_tuned(true, 4 /*kAuto*/, 4, false) == 175);
        CHECK(resolve_ga_party_percent_tuned(true, 3 /*k200*/, 2, false) == 200);
        CHECK(resolve_ga_party_percent_tuned(true, 6 /*k300*/, 2, false) == 300);

        // Single-scaling check: 20 raw NPC damage at 200% must scale once to 40 (never squared to 80).
        const int pct = resolve_ga_party_percent_tuned(true, 3 /*k200*/, 2, false);
        const float scaled_once = 20.f * (float)pct / 100.f;
        CHECK(std::fabs(scaled_once - 40.f) < 1e-4f);
    }

    // SGA-25: Spawner-created instance detection and visited-object ID resolution for Kind 1 / Kind 9 goals.
    {
        // Marker-placed object: readable marker whose class_id at +0x00 matches obj+0x1C.
        CHECK(!is_spawner_created_instance(true, 7, 7));
        // Spawner-created object: null/unreadable marker OR spawner marker class_id != spawned class_id.
        CHECK(is_spawner_created_instance(false, -1, 7));
        CHECK(is_spawner_created_instance(true, 2 /*spawner*/, 7 /*spawned creature*/));

        uint8_t spawner_mk[0x24] = {};
        int32_t spawner_cls = 2;
        std::memcpy(spawner_mk, &spawner_cls, sizeof(spawner_cls));
        const uint32_t shared_sig = marker_sig(spawner_mk, 7);
        CHECK(shared_sig != 0u);

        // Non-spawner object preserves exact marker_sig and still deduplicates repeated credits on same landmark.
        const uint32_t landmark_id = resolve_goal_visited_object_id(shared_sig, false, 1001u);
        CHECK(landmark_id == shared_sig);
        GoalVisitedTracker gv;
        CHECK(gv.mark_visited(0, 0, landmark_id));
        CHECK(!gv.mark_visited(0, 0, landmark_id));

        // Paired spawner-created creatures (#1 host_key=1001, #2 host_key=1002, #3 host_key=1003) sharing
        // the exact same spawner marker_sig resolve to distinct stable IDs across Leader and Follower!
        const uint32_t sp1 = resolve_goal_visited_object_id(shared_sig, true, 1001u);
        const uint32_t sp2 = resolve_goal_visited_object_id(shared_sig, true, 1002u);
        const uint32_t sp3 = resolve_goal_visited_object_id(shared_sig, true, 1003u);
        CHECK(sp1 != 0u && sp2 != 0u && sp3 != 0u);
        CHECK(sp1 != sp2 && sp2 != sp3 && sp1 != sp3);
        CHECK(gv.mark_visited(0, 1, sp1));  // 1st spawned creature credited
        CHECK(!gv.mark_visited(0, 1, sp1)); // same spawned creature #1 still deduplicated across peers!
        CHECK(gv.mark_visited(0, 1, sp2));  // 2nd spawned creature accepted (never dropped!)
        CHECK(gv.mark_visited(0, 1, sp3));  // 3rd spawned creature accepted

        // Non-creature / unpaired spawner instances (paired_host_key == 0) bypass marker_sig dedup (object_id == 0)
        // so 2nd+ Follower Move-To / Give/Deliver credits are never dropped.
        const uint32_t prop_id = resolve_goal_visited_object_id(shared_sig, true, 0u);
        CHECK(prop_id == 0u);
        CHECK(gv.mark_visited(0, 2, prop_id));
        CHECK(gv.mark_visited(0, 2, prop_id));
        CHECK(gv.mark_visited(0, 2, prop_id));
    }
}

static void test_pass4_sga15_sga16_ga_play_fixes()
{
    using namespace adventure;

    // SGA-15: Follower Poison Blade DoT (type == kPoisonDotDamageType == 7) is owned by Leader's
    // g_poison_dots via AB_POISON_DOT when play_full + leader_supports_play_full are active; suppressing
    // Follower K_HIT forwarding for type == 7 prevents 2x DoT and Esc pause bypass while preserving
    // melee hits and legacy Leaders.
    {
        auto should_suppress_follower_poison_hit = [](int dmg_type, bool play_full, bool leader_play_full) {
            return (dmg_type == kPoisonDotDamageType) && play_full && leader_play_full;
        };
        CHECK(kPoisonDotDamageType == 7);
        CHECK(should_suppress_follower_poison_hit(kPoisonDotDamageType, true, true));
        CHECK(!should_suppress_follower_poison_hit(0 /*melee*/, true, true));
        CHECK(!should_suppress_follower_poison_hit(2 /*energy*/, true, true));
        CHECK(!should_suppress_follower_poison_hit(kPoisonDotDamageType, true, false));
        CHECK(!should_suppress_follower_poison_hit(kPoisonDotDamageType, false, true));

        // Leader's PoisonDotTracker pauses cleanly while Esc (state == 4, no_mp_pause) is open:
        // with Follower K_HIT type==7 suppressed, zero ticks leak through during Esc.
        PoisonDotTracker pd;
        pd.apply_or_refresh(77u, 501u, 12.f, 2.0, 10.0);
        CHECK(should_hold_adv_jobs_queue(4, true));
        pd.pause(10.10);
        // Frozen across 5 seconds of Esc menu -> zero ticks until resume at state == 3.
        CHECK(pd.paused);
        auto ticks = pd.step(77u, 15.10); // resumes at 15.10, shifted next_tick = 15.25
        CHECK(ticks.empty());
        auto due = pd.step(77u, 15.25);
        CHECK(due.size() == 1u && std::fabs(due[0].damage - 3.f) < 1e-4f);
    }

    // SGA-16: Under core.no_mp_pause, Leader Esc menu holds [pm+0x90] == 4 where native ScenarioCreditGoal
    // returns without incrementing goal+0x04. Deferred Esc credits commit monotonically via HostJournal
    // and compute exact native credit_goal_steps when drained on 4 -> 3 before CheckGoalProgress.
    {
        HostJournal hj;
        hj.start_run(wire::Key3{0xA1u, 0xB2u, 0xC3u}, 42u, 0u);
        wire::adventure::GoalData defeat{};
        defeat.act = 0;
        defeat.slot = 0;
        defeat.kind = kGoalKindDefeat;
        defeat.target = 5;
        defeat.required = 3;
        defeat.count = 0;

        // 1 target died before Esc (native count == 1).
        hj.seed_goal_count(defeat.act, defeat.slot, 1u);
        // 2 more targets die natively while Leader has Esc open (state == 4, no_mp_pause == true):
        // native goal+0x04 stays 1 while Esc is open, yet HostJournal advances 1 -> 2 -> 3!
        CHECK(is_live_play_state(4, true));
        CHECK(should_hold_adv_jobs_queue(4, true));
        const JournalEntry* e1 = hj.commit_goal_delta(defeat, 1);
        CHECK(e1 != nullptr && e1->goal.count == 2u);
        const JournalEntry j1 = *e1;
        const JournalEntry* e2 = hj.commit_goal_delta(defeat, 1);
        CHECK(e2 != nullptr && e2->goal.count == 3u);
        const JournalEntry j2 = *e2;
        // Extra kill beyond required=3 is ignored cleanly.
        CHECK(hj.commit_goal_delta(defeat, 1) == nullptr);

        // On Esc close (4 -> 3), queued CreditGoal jobs drain synchronously before CheckGoalProgress:
        CHECK(!should_hold_adv_jobs_queue(3, true));
        int32_t native_have = 1;
        uint8_t native_done = 0;
        int steps1 = credit_goal_steps(native_done, native_have, j1.goal.count);
        CHECK(steps1 == 1);
        native_have += steps1;
        int steps2 = credit_goal_steps(native_done, native_have, j2.goal.count);
        CHECK(steps2 == 1);
        native_have += steps2;
        CHECK(native_have == 3);
    }
}

static void test_paused_bring_handoff()
{
    using namespace adventure;
    using namespace wire::adventure;
    const wire::Key3 mission{{11, 22, 33}};
    PeerElection election;
    RunVisitors visitors;
    for (uint8_t peer : {0, 1, 2})
        visitors.presence(election, peer, mission, {});
    HostJournal leader;
    leader.start_run(mission, 71, 1);
    Kind6HoldTracker holds;
    GuestJournal follower;
    CHECK(follower.on_welcome(mission, 71, 1, 3, 0));
    GoalData goal{1, 0, kGoalKindBring, 12, 0, 2, 0, 0};
    holds.add_hold(1, 0, 2, 2);
    const auto* pickup = leader.commit_goal_delta(goal, 1);
    auto bytes = encode_msg(WithBringHolds{Commit{{mission, 71}, pickup->seq, pickup->goal}, holds, 1u});
    net::Reader plus(bytes.data(), bytes.size());
    Commit credit;
    CHECK(credit.read(plus) && follower.shared_holds.read_tail(plus));
    CHECK(follower.enqueue({credit.seq, EntryKind::Goal, credit.goal}));
    const auto applied = follower.next_action(1, 3);
    CHECK(applied.kind == GuestJournal::ActionKind::ApplyGoal && applied.entry.goal.count == 1);
    const auto native_count = applied.entry.goal.count;

    // Guest 1 pauses. Guest 2 drops the only item before host 0 leaves.
    CHECK(holds.remove_hold(1, 0, 2, 2));
    const auto* drop = leader.commit_goal_delta(goal, -1);
    bytes = encode_msg(WithBringHolds{ext::Uncredit{{mission, 71}, drop->seq, drop->goal}, holds, 1u});
    net::Reader minus(bytes.data(), bytes.size());
    ext::Uncredit uncredit;
    CHECK(uncredit.read(minus) && follower.shared_holds.read_tail(minus));
    CHECK(follower.enqueue({uncredit.seq, EntryKind::GoalUncredit, uncredit.goal}));
    CHECK(follower.next_action(1, 4).kind == GuestJournal::ActionKind::None && follower.pending.size() == 1);
    CHECK(election.leave(0) && election.leader_of(mission) == 1);
    auto inherited = follower.take_handoff_holds(mission, true);
    follower.reset();
    CHECK(!inherited.any_holds(1, 0));
    HostJournal next;
    next.start_run(mission, 72, 1);
    next.seed_goal_count(1, 0, native_count);
    next.adopt_bring(inherited, kNoLeader, [] {}, [](const JournalEntry& e) {
        CHECK(e.seq == 1 && e.kind == EntryKind::GoalUncredit && e.goal.count == 0);
    });
    CHECK(next.goal_counts.at(HostJournal::goal_key(1, 0)) == 0);
    CHECK(next.entries_after(0).size() == 1);
    inherited.add_hold(1, 0, 2, 2);
    const auto* again = next.commit_goal_delta(goal, 1);
    CHECK(again && again->goal.count == 1);
}

static void test_large_bring_departure()
{
    using namespace adventure;
    using wire::adventure::GoalData;
    const wire::Key3 mission{{11, 22, 33}};
    const GoalData goal{1, 0, kGoalKindBring, 12, 0, 20, 0, 18};
    struct Job {
        bool restore;
        GoalData goal;
    };
    for (bool confirmed : {true, false}) {
        GuestJournal follower;
        CHECK(follower.on_welcome(mission, 71, 1, 3, 0));
        for (int i = 0; i < 17; ++i)
            follower.shared_holds.add_hold(1, 0, 1, 20);
        follower.shared_holds.add_hold(1, 0, 2, 20);
        // The WELCOME-only case must still uncredit the native seed over two ticks.
        if (confirmed)
            CHECK(follower.enqueue({1, EntryKind::Goal, goal}));
        CHECK(follower.next_action(1, 4).kind == GuestJournal::ActionKind::None);
        auto holds = follower.take_handoff_holds(mission, true);
        HostJournal host;
        host.start_run(mission, 72, 1);
        uint32_t native = confirmed ? 0 : 18;
        host.seed_goal_count(1, 0, native);
        std::deque<Job> jobs;
        host.adopt_bring(holds, 1, [&] { CHECK(holds.total_holds(1, 0) == (confirmed ? 1u : 18u)); },
                         [&](const JournalEntry& e) { jobs.push_back({true, e.goal}); });
        for (const auto& drop : holds.clear_peer(1)) {
            const auto* e = host.commit_departure(drop, goal, 4, false);
            CHECK(e);
            if (e)
                jobs.push_back({false, e->goal});
        }
        CHECK(host.goal_counts.at(HostJournal::goal_key(1, 0)) == 1);
        CHECK(jobs.size() == 1 && jobs.front().goal.count == 1 && jobs.front().restore == confirmed);
        auto drain = [&](int state) {
            if (should_hold_adv_jobs_queue(state, false))
                return;
            while (!jobs.empty()) {
                auto job = jobs.front();
                jobs.pop_front();
                if (drain_goal_job(jobs, job, job.restore, native, [&](bool credit) {
                        if (credit)
                            native += credit_goal_steps(0, native, job.goal.count);
                        else
                            native -= uncredit_goal_steps(native, job.goal.count);
                        return native;
                    }))
                    return;
            }
        };
        drain(4);
        CHECK(native == (confirmed ? 0u : 18u));
        drain(3);
        if (confirmed)
            CHECK(native == 1 && jobs.empty());
        else
            CHECK(native == 2 && jobs.size() == 1);
        drain(3);
        printf("adventure: Bring %s after Esc, native %u/20, pending %zu\n",
               confirmed ? "handoff" : "uncredit", native, jobs.size());
        CHECK(native == 1 && jobs.empty());
    }
}

static void test_bring_local_delta_between_ticks()
{
    using namespace adventure;
    using wire::adventure::GoalData;
    enum class Kind { CreditGoal, UncreditGoal, RestoreGoal };
    struct Job {
        Kind kind;
        uint32_t run_id;
        GoalData goal;
    };
    for (int delta : {1, -1}) {
        HostJournal host;
        host.start_run({{11, 22, 33}}, 72, 1);
        const GoalData goal{1, 0, kGoalKindBring, 12, 0, 20, 0, 18};
        uint32_t native = goal.count;
        host.seed_goal_count(1, 0, native);
        Kind6HoldTracker holds;
        holds.add_hold(1, 0, 0, 20);
        for (int i = 0; i < 17; ++i)
            holds.add_hold(1, 0, 1, 20);
        std::deque<Job> jobs;
        CHECK(should_hold_adv_jobs_queue(4, true));
        for (const auto& drop : holds.clear_peer(1)) {
            const auto* e = host.commit_departure(drop, goal, 4, true);
            CHECK(e && e->goal.count == 1);
            if (e)
                jobs.push_back({Kind::UncreditGoal, host.run_id, e->goal});
        }
        holds.add_hold(1, 0, 2, 20);
        const auto* remote = host.commit_goal_delta(goal, 1);
        CHECK(remote && remote->goal.count == 2);
        if (remote)
            jobs.push_back({Kind::CreditGoal, host.run_id, remote->goal});
        auto tick = [&] {
            while (!jobs.empty()) {
                auto job = jobs.front();
                jobs.pop_front();
                if (job.kind == Kind::CreditGoal)
                    native += credit_goal_steps(0, native, job.goal.count);
                else if (drain_goal_job(jobs, job, job.kind == Kind::RestoreGoal, native, [&](bool credit) {
                    if (credit)
                        native += credit_goal_steps(0, native, job.goal.count);
                    else
                        native -= uncredit_goal_steps(native, job.goal.count);
                    return native;
                }))
                    return;
            }
        };
        tick();
        CHECK(native == 2 && jobs.size() == 2 && jobs.front().goal.count == 1);
        native += delta;
        const auto* local = host.commit_goal_delta(goal, delta);
        CHECK(local && local->goal.count == native);
        if (local)
            retarget_bring_jobs(jobs, host.run_id, local->goal);
        tick();
        const auto journal = host.goal_counts.at(HostJournal::goal_key(1, 0));
        printf("Bring 18/20 -17 +1 local %+d: native=%u journal=%u pending=%zu\n", delta, native, journal, jobs.size());
        CHECK(native == journal && journal == (delta > 0 ? 3u : 1u) && jobs.empty());
    }
}

static void test_bring_leader_handoff()
{
    using namespace adventure;
    const wire::Key3 mission{{11, 22, 33}};
    PeerElection election;
    CHECK(election.join(1, mission) == 1);
    CHECK(election.join(2, mission) == 1);
    HostJournal leader;
    leader.start_run(mission, 71, 1);
    Kind6HoldTracker leader_holds;
    leader_holds.add_hold(1, 0, 1, 2);
    wire::adventure::GoalData goal{1, 0, kGoalKindBring, 12, 0, 2, 0, 0};
    const auto* e = leader.commit_goal_delta(goal, 1);
    CHECK(e && e->goal.count == 1);
    wire::adventure::Commit msg{{mission, 71}, e->seq, e->goal};
    auto bytes = encode_msg(WithBringHolds{msg, leader_holds, 1u});

    GuestJournal follower;
    CHECK(follower.on_welcome(mission, 71, 1, 3, 0));
    net::Reader r(bytes.data(), bytes.size());
    wire::adventure::Commit received;
    CHECK(received.read(r));
    CHECK(follower.shared_holds.read_tail(r) && r.left() == 0);
    CHECK(follower.shared_holds.peer_holds(1, 0, 1));
    CHECK(follower.enqueue({received.seq, EntryKind::Goal, received.goal}));
    const auto applied = follower.next_action(1, 3);
    CHECK(applied.kind == GuestJournal::ActionKind::ApplyGoal && applied.entry.goal.count == 1);

    // Peer 1 leaves while carrying the only item. Peer 2 starts a fresh journal seeded from native 1/2.
    CHECK(election.leave(1));
    ext::LeaderInfo handoff{mission, election.leader_of(mission), 1, 1};
    RunVisitors visitors;
    CHECK(follower.take_handoff_holds({}, true).slots.empty());
    CHECK(follower.take_handoff_holds(mission, false).slots.empty());
    auto inherited = follower.take_handoff_holds(mission, true);
    follower.reset();
    HostJournal next;
    next.start_run(mission, 72, 1);
    next.seed_goal_count(1, 0, applied.entry.goal.count);
    CHECK(handoff.apply_departure(2, next.mission, visitors));
    for (const auto& drop : inherited.clear_peer(handoff.departed_peer))
        CHECK(next.commit_departure(drop, applied.entry.goal, 3, false));
    CHECK(next.goal_counts.at(HostJournal::goal_key(1, 0)) == 0);
    CHECK(next.entries.size() == 1 && next.entries[0].kind == EntryKind::GoalUncredit &&
          next.entries[0].goal.count == 0);
    const auto* credit = next.commit_goal_delta(goal, 1);
    CHECK(credit && credit->goal.count == 1); // The next pickup must not finish the goal.

    // A survivor's item remains credited, including when the snapshot came via WELCOME.
    leader_holds.add_hold(1, 0, 2, 2);
    wire::adventure::Welcome welcome{{mission, 71}, 123, 1, 3, 2};
    bytes = encode_msg(WithBringHolds{welcome, leader_holds, 1u});
    net::Reader wr(bytes.data(), bytes.size());
    CHECK(welcome.read(wr) && inherited.read_tail(wr));
    auto dropped = inherited.clear_peer(1);
    CHECK(dropped.size() == 1 && dropped[0].drop_count == 1 && inherited.total_holds(1, 0) == 1);
    net::Reader truncated(bytes.data(), bytes.size() - 1);
    CHECK(welcome.read(truncated) && !inherited.read_tail(truncated) && !inherited.peer_holds(1, 0, 1));
    auto legacy = encode_msg(msg);
    net::Reader old(legacy.data(), legacy.size());
    CHECK(received.read(old) && follower.shared_holds.read_tail(old) && follower.shared_holds.slots.empty());
}

static void test_saturated_bring_handoff()
{
    using namespace adventure;
    const wire::Key3 mission{{11, 22, 33}};
    HostJournal leader;
    leader.start_run(mission, 71, 1);
    Kind6HoldTracker holds;
    GuestJournal follower;
    unsigned snapshots = 0;
    auto receive = [&](const auto& msg) {
        auto bytes = encode_msg(msg);
        net::Reader r(bytes.data(), bytes.size());
        wire::adventure::Welcome w;
        CHECK(w.read(r));
        follower.on_welcome(w.hdr.mission, w.hdr.run_id, w.act, w.state, w.seq, false);
        CHECK(follower.shared_holds.read_tail(r) && !r.left());
        ++snapshots;
    };
    wire::adventure::GoalData goal{1, 0, kGoalKindBring, 12, 0, 1, 0, 0};
    holds.add_hold(1, 0, 1);
    CHECK(leader.commit_goal_delta(goal, 1));
    leader.broadcast_welcome(holds, 3, true, receive);
    CHECK(follower.shared_holds.peer_holds(1, 0, 1));

    // The second holder has no count delta to broadcast. Replicate ownership exactly once.
    holds.add_hold(1, 0, 2);
    CHECK(!leader.commit_goal_delta(goal, 1));
    leader.broadcast_welcome(holds, 3, false, receive);
    holds.add_hold(1, 0, 2);
    leader.broadcast_welcome(holds, 3, false, receive);
    CHECK(snapshots == 2 && leader.next_seq == 1 && follower.host_seq == 1);
    auto inherited = follower.take_handoff_holds(mission, true);
    HostJournal next;
    next.start_run(mission, 72, 1);
    next.seed_goal_count(1, 0, 1);
    for (const auto& drop : inherited.clear_peer(1))
        next.commit_departure(drop, goal, 3, false);
    CHECK(inherited.peer_holds(1, 0, 2) && next.goal_counts.at(HostJournal::goal_key(1, 0)) == 1);
    CHECK(next.entries.empty());

    // A drop and a departure while still saturated must also refresh the snapshot.
    CHECK(!holds.remove_hold(1, 0, 2));
    leader.broadcast_welcome(holds, 3, false, receive);
    CHECK(snapshots == 3 && !follower.shared_holds.peer_holds(1, 0, 2));
    holds.add_hold(1, 0, 2);
    leader.broadcast_welcome(holds, 3, false, receive);
    CHECK(holds.clear_peer(1).empty());
    leader.broadcast_welcome(holds, 3, false, receive);
    CHECK(snapshots == 5 && follower.shared_holds.peer_mask(1, 0) == (1u << 2));
}

static void test_bring_welcome_own_holds()
{
    using namespace adventure;
    const wire::Key3 mission{{11, 22, 33}};
    Kind6HoldTracker holds, local;
    holds.add_hold(1, 0, 2);
    holds.add_hold(1, 0, 3);
    holds.add_hold(1, 1, 3, 2);
    holds.add_hold(1, 1, 3, 2);
    GuestJournal follower;
    CHECK(follower.on_welcome(mission, 71, 1, 3, 1));
    wire::adventure::Welcome welcome{{mission, 72}, 0, 1, 3, 0};
    auto bytes = encode_msg(WithBringHolds{welcome, holds, 1u});
    net::Reader r(bytes.data(), bytes.size());
    CHECK(welcome.read(r));
    CHECK(follower.on_welcome(welcome.hdr.mission, welcome.hdr.run_id, welcome.act, welcome.state, welcome.seq, false));
    CHECK(follower.shared_holds.read_tail(r));
    follower.reset_local_holds(local, 3, true);
    CHECK(local.peer_mask(1, 0) == (1u << 3));
    CHECK(local.remove_hold(1, 0, 3)); // must send -1 even when another peer holds the same goal
    CHECK(!local.remove_hold(1, 0, 3));
    CHECK(local.remove_hold(1, 1, 3, 2) && local.remove_hold(1, 1, 3, 2));
    CHECK(follower.shared_holds.total_holds(1, 0) == 2);
    follower.reset_local_holds(local, 3, false);
    CHECK(local.slots.empty());
}

static void test_paused_departure()
{
    using namespace adventure;
    for (bool no_mp_pause : {false, true}) {
        HostJournal host;
        host.start_run({{11, 22, 33}}, 77, 1);
        Kind6HoldTracker holds;
        wire::adventure::GoalData goal{1, 0, kGoalKindBring, 12, 0, 1, 0, 1};
        holds.add_hold(1, 0, 2);
        CHECK(host.commit_goal(goal));
        const auto drop = holds.clear_peer(2).at(0);
        CHECK(!host.commit_departure(drop, goal, 6, no_mp_pause));
        auto stale = goal;
        stale.act = 2;
        CHECK(!host.commit_departure(drop, stale, 4, no_mp_pause));
        const auto* undo = host.commit_departure(drop, goal, 4, no_mp_pause);
        CHECK(undo && undo->kind == EntryKind::GoalUncredit && undo->goal.count == 0);
        CHECK(host.commit_outcome(6));
        CHECK(should_hold_adv_jobs_queue(4, no_mp_pause));
        CHECK(!host.needs_restart(1, 3, true));
        CHECK(!should_hold_adv_jobs_queue(3, no_mp_pause));
        const auto replay = host.entries_after(1);
        CHECK(replay.size() == 2 && replay[0].kind == EntryKind::GoalUncredit && replay[1].kind == EntryKind::Outcome);
    }
}

static void test_duplicate_building_death()
{
    using namespace adventure;
    using Kind = GuestJournal::ActionKind;
    const wire::Key3 mission{{11, 22, 33}};
    for (uint8_t state : {3, 5, 6}) {
        HostJournal host;
        host.start_run(mission, 91);
        CHECK(host.commit_death_delta(42, 1));
        CHECK(host.commit_death_delta(42, 1)); // same unique building destroyed concurrently
        CHECK(host.commit_act(1) == HostJournal::ActResult::Committed);
        if (state != 3)
            CHECK(host.commit_outcome(state));
        GuestJournal guest;
        CHECK(guest.on_welcome(mission, 91, 1, state, host.next_seq));
        for (const auto& entry : host.entries)
            CHECK(guest.enqueue(entry));
        auto kill = [](uint32_t id, uint8_t count) { return id == 42 && count <= 1; };
        CHECK(guest.apply_death(guest.next_action(0, 3).seq, 0, kill));
        const auto duplicate = guest.next_action(0, 3);
        CHECK(duplicate.kind == Kind::ApplyDeath && duplicate.entry.deaths == 2);
        // An active mission allows time to spawn. A sealed one must progress on the first miss.
        for (int i = 0; i < (state == 3 ? 150 : 1) && guest.applied_seq == 1; ++i)
            guest.apply_death(duplicate.seq, 0, kill);
        CHECK(guest.applied_seq == 2 && guest.death_floor(42, 1) == 2);
        if (state == 3) {
            CHECK(guest.next_action(0, 3).kind == Kind::JumpToAct);
            CHECK(guest.next_action(1, 3).kind == Kind::None && guest.applied_seq == 3);
            CHECK(guest.enqueue(*host.commit_outcome(5)));
            guest.host_state = 5;
        }
        auto end = guest.next_action(state == 3 ? 1 : 0, 3);
        CHECK(end.kind == Kind::ApplyOutcome && end.entry.outcome_state == host.outcome);
        CHECK(guest.pending.empty() && guest.applied_seq == host.next_seq && guest.outcome_applied == host.outcome);
    }

    // A late join must not wait to load a finished act just to look for a missing building.
    HostJournal host;
    host.start_run(mission, 92);
    CHECK(host.commit_act(1) == HostJournal::ActResult::Committed);
    CHECK(host.commit_death(42, 2));
    CHECK(host.commit_outcome(5));
    GuestJournal late;
    CHECK(late.on_welcome(mission, 92, 1, 5, host.next_seq));
    for (const auto& entry : host.entries)
        CHECK(late.enqueue(entry));
    CHECK(late.next_action(0, 3).kind == Kind::ApplyOutcome && late.outcome_applied == 5);
}

static void test_compact_multi_act_death()
{
    using namespace adventure;
    using Kind = GuestJournal::ActionKind;
    const wire::Key3 mission{{11, 22, 33}};
    HostJournal host;
    host.start_run(mission, 91);
    CHECK(host.commit_act(1) == HostJournal::ActResult::Committed);
    CHECK(host.commit_death(42, 1));
    CHECK(host.commit_act(2) == HostJournal::ActResult::Committed);
    wire::adventure::GoalData goal{2, 0, kGoalKindCollect, 1, 0, 2, 0, 0};
    for (size_t n = 0; n < HostJournal::kMaxEntries; ++n)
        CHECK(host.commit_goal_delta(goal, n % 2 ? -1 : 1));
    CHECK(host.entries.front().seq == 4);
    const auto replay = host.entries_after(0, 3);
    CHECK(replay.size() == 3 && replay[0].kind == EntryKind::Act && replay[0].act == 1 &&
          replay[1].kind == EntryKind::Death && replay[1].act == 1 && replay[1].object_id == 42 &&
          replay[2].kind == EntryKind::Act && replay[2].act == 2);
    GuestJournal guest;
    CHECK(guest.on_welcome(mission, 91, 2, 3, host.next_seq));
    for (const auto& e : replay)
        CHECK(guest.enqueue(e));
    const auto first = guest.next_action(0, 3);
    CHECK(first.kind == Kind::JumpToAct && first.target_act == 1);
    const auto death = guest.next_action(1, 3);
    CHECK(death.kind == Kind::ApplyDeath && death.entry.object_id == 42 && death.entry.act == 1);
    // The kill is deferred until the object is live. Do not queue the next jump ahead of it.
    CHECK(guest.pending.count(2) && guest.applied_seq == 1);
    unsigned kills = 0;
    auto kill = [&](uint32_t id, uint8_t count) {
        ++kills;
        return id == 42 && count == 1;
    };
    CHECK(!guest.apply_death(death.seq, 0, kill) && !guest.apply_death(death.seq, 2, kill) && kills == 0);
    CHECK(!guest.apply_death(death.seq, 1, [](auto, auto) { return false; })); // delayed spawn
    CHECK(guest.next_action(1, 3).kind == Kind::ApplyDeath);
    CHECK(guest.apply_death(death.seq, 1, kill));
    CHECK(!guest.apply_death(death.seq, 1, kill) && kills == 1);
    const auto second = guest.next_action(1, 3);
    CHECK(second.kind == Kind::JumpToAct && second.target_act == 2 && guest.applied_seq == 2);

    // Reusing the object id in the next act must not overwrite Act 1's evicted death.
    CHECK(host.commit_death_delta(42, 1));
    for (size_t n = 0; n < HostJournal::kMaxEntries; ++n)
        CHECK(host.commit_goal_delta(goal, n % 2 ? -1 : 1));
    const auto both = host.entries_after(0, 5);
    CHECK(both.size() == 5 && both[1].kind == EntryKind::Death && both[1].act == 1 &&
          both[4].kind == EntryKind::Death && both[4].act == 2);

    // A guest already in Act 2 must skip Act 1's kill, then apply only one
    // additional death for the second instance of the same marker id.
    GuestJournal late;
    CHECK(late.on_welcome(mission, 91, 2, 3, host.next_seq));
    for (const auto& e : both)
        CHECK(late.enqueue(e));
    const auto goal2 = late.next_action(2, 3);
    CHECK(goal2.kind == Kind::ApplyGoalUncredit && goal2.entry.goal.act == 2);
    const auto death2 = late.next_action(2, 3);
    CHECK(death2.kind == Kind::ApplyDeath && death2.entry.act == 2 && death2.entry.deaths == 2);
    CHECK(late.apply_death(death2.seq, 2, [&](uint32_t id, uint8_t count) {
        return id == 42 && count - late.death_floor(id, 0) == 1;
    }));
    CHECK(late.pending.empty() && late.applied_seq == death2.seq);
    late.reset();
    CHECK(late.death_floor(42, 0) == 0);

    DeathWithAct msg{{{mission, 91}, 2, 42, 1}, 1};
    auto bytes = encode_msg(msg);
    net::Reader r(bytes.data(), bytes.size());
    DeathWithAct decoded;
    CHECK(decoded.read(r) && r.left() == 0 && decoded.act == 1);
    net::Reader old(bytes.data(), bytes.size());
    wire::adventure::Death legacy;
    CHECK(legacy.read(old) && old.left() == 1 && legacy.object_id == 42);
    net::Reader prefix(bytes.data(), bytes.size() - 1);
    CHECK(decoded.read(prefix) && decoded.act == DeathWithAct::kLegacyAct);
    bytes.back() = 255;
    net::Reader malformed(bytes.data(), bytes.size());
    CHECK(!decoded.read(malformed));
}

static void test_compact_evicted_baseline()
{
    using namespace adventure;
    using Kind = GuestJournal::ActionKind;
    wire::Key3 mission{{11, 22, 33}};
    HostJournal host;
    host.start_run(mission, 17);
    CHECK(host.commit_death(42, 1));
    CHECK(host.commit_death(42, 2));
    wire::adventure::GoalData goal{0, 0, kGoalKindBring, 1, 0, 3, 0, 0};
    CHECK(host.commit_goal_delta(goal, 3));
    CHECK(host.commit_goal_delta(goal, -1)); // a fresh guest must still receive positive progress
    goal.slot = 1;
    CHECK(host.commit_goal_delta(goal, 3)); // completed
    goal.slot = 2;
    for (size_t n = 0; n < HostJournal::kMaxEntries + 100; ++n)
        CHECK(host.commit_goal_delta(goal, n % 2 == 0 ? 1 : -1));
    CHECK(host.commit_outcome(5));
    CHECK(host.entries.size() == HostJournal::kMaxEntries);
    auto replay = host.entries_after(0);
    CHECK(replay.size() == HostJournal::kMaxEntries + 4);
    CHECK(replay.front().kind == EntryKind::Death && replay.front().object_id == 42 && replay.front().deaths == 2);
    CHECK(host.entries_after(2).size() + 1 == replay.size());

    GuestJournal guest;
    std::map<uint32_t, uint8_t> deaths;
    auto kill = [&](uint32_t id, uint8_t count) {
        deaths[id] = count;
        return true;
    };
    std::map<uint32_t, uint32_t> progress;
    CHECK(guest.on_welcome(mission, 17, 0, 5, host.next_seq));
    // The replay may arrive many frames after WELCOME. Never skip the prefix just because the queue is empty.
    CHECK(guest.next_action(0, 3).kind == Kind::None && guest.applied_seq == 0);
    for (int page = 0; page < 12 && !guest.outcome_applied; ++page) {
        guest.on_welcome(mission, 17, 0, 5, host.next_seq);
        for (const auto& entry : host.entries_after(guest.applied_seq))
            guest.enqueue(entry);
        for (;;) {
            auto a = guest.next_action(0, 3);
            if (a.kind == Kind::None)
                break;
            if (a.kind == Kind::ApplyDeath)
                CHECK(guest.apply_death(a.seq, 0, kill));
            else if (a.kind == Kind::ApplyGoal)
                progress[a.entry.goal.slot] = a.entry.goal.count;
            else if (a.kind == Kind::ApplyGoalUncredit)
                progress[a.entry.goal.slot] = std::min(progress[a.entry.goal.slot], a.entry.goal.count);
        }
    }
    CHECK(guest.applied_seq == host.next_seq && guest.outcome_applied == 5);
    CHECK(deaths[42] == 2);
    CHECK(progress[0] == 2 && progress[1] == 3 && progress[2] == 0);
    CHECK(goal_restore_in_progress(0, 16, 33));
    CHECK(goal_restore_in_progress(33, 17, 2));
    CHECK(!goal_restore_in_progress(16, 16, 33));
    CHECK(!goal_restore_in_progress(32, 33, 33));
    host.start_run(mission, 18);
    CHECK(host.entries_after(0).empty());

    // A broadcast WELCOME has no replay. A live delta or an already buffered high seq cannot stand
    // in for the missing prefix. Retry on HELLO even if the sparse prefix spans multiple pages.
    for (uint32_t id = 1; id <= GuestJournal::kMaxPending + 7; ++id) {
        CHECK(host.commit_death(id, 1));
        CHECK(host.commit_death(id, 2));
    }
    for (size_t n = 0; n < HostJournal::kMaxEntries; ++n)
        CHECK(host.commit_goal_delta(goal, n % 2 == 0 ? 1 : -1));
    CHECK(guest.on_welcome(mission, 18, 0, 3, host.next_seq, false));
    CHECK(guest.enqueue(host.entries.back()));
    CHECK(guest.next_action(0, 3).kind == Kind::None && guest.applied_seq == 0);
    deaths.clear();
    for (int page = 0; page < 4 && deaths.size() < GuestJournal::kMaxPending + 7; ++page) {
        guest.on_welcome(mission, 18, 0, 3, host.next_seq);
        auto batch = host.entries_after(guest.applied_seq, GuestJournal::kMaxPending);
        CHECK(batch.size() == GuestJournal::kMaxPending);
        for (const auto& entry : batch)
            guest.enqueue(entry);
        for (;;) {
            auto a = guest.next_action(0, 3);
            if (a.kind != Kind::ApplyDeath)
                break;
            CHECK(guest.apply_death(a.seq, 0, kill));
        }
    }
    CHECK(deaths.size() == GuestJournal::kMaxPending + 7 && deaths[42] == 2);
}

static void test_evicted_run_prefix()
{
    using namespace adventure;
    using Kind = GuestJournal::ActionKind;
    wire::Key3 mission{{11, 22, 33}};
    HostJournal host;
    host.start_run(mission, 1);
    wire::adventure::GoalData goal{0, 0, 7, 1, 0, 2, 0, 0};
    for (size_t i = 0; i < HostJournal::kMaxEntries; ++i)
        CHECK(host.commit_goal_delta(goal, i % 2 ? -1 : 1));
    GuestJournal guest;
    CHECK(guest.on_welcome(mission, 1, 0, 3, host.next_seq));
    CHECK(guest.enqueue(host.entries[1]));
    CHECK(guest.next_action(0, 3).kind == Kind::None); // seq 1 is still recoverable

    CHECK(host.commit_outcome(5));
    CHECK(host.entries.front().seq == 2);
    GuestJournal late;
    for (auto* g : {&guest, &late}) {
        unsigned outcomes = 0;
        // Repeat the actual HELLO/WELCOME exchange across the bounded guest queue.
        for (int i = 0; i < 10 && !g->outcome_applied; ++i) {
            g->on_welcome(mission, 1, 0, 5, host.next_seq);
            for (const auto& entry : host.entries_after(g->applied_seq))
                g->enqueue(entry);
            for (size_t n = 0; n < GuestJournal::kMaxPending; ++n) {
                auto a = g->next_action(0, 3);
                if (a.kind == Kind::None)
                    break;
                if (a.kind == Kind::ApplyOutcome)
                    ++outcomes;
            }
        }
        CHECK(g->applied_seq == host.next_seq && g->pending.empty());
        CHECK(outcomes == 1 && g->outcome_applied == 5);
    }

    // Preserve buffered entries below the host's retention floor, then skip only the missing prefix.
    guest.on_welcome(mission, 2, 0, 3, 1);
    CHECK(guest.enqueue({1, EntryKind::Goal}));
    guest.on_welcome(mission, 2, 0, 3, HostJournal::kMaxEntries + 3);
    CHECK(guest.enqueue({5, EntryKind::Goal}));
    CHECK(guest.next_action(0, 3).seq == 1);
    CHECK(guest.next_action(0, 3).kind == Kind::None && guest.applied_seq == 3);
    CHECK(guest.enqueue({4, EntryKind::Goal}));
    CHECK(guest.next_action(0, 3).seq == 4);
    CHECK(guest.next_action(0, 3).seq == 5);
}

static void test_bug2154_departed_captain_rescue_filter()
{
    printf("adventure: BUG-2154 departed and inactive captains excluded from rescue and respawn targeting\n");
    using namespace adventure;
    const wire::Key3 mission{{2, 3, 4}};

    PeerElection election;
    RunVisitors visitors;
    PartyLivesState party;
    GuestRespawnState respawn;

    for (uint8_t id : {uint8_t(0), uint8_t(1), uint8_t(2)}) {
        election.join_mission(id, mission);
        if (id != 0)
            visitors.welcome(id, id);
        party.set_active(id, true);
    }
    const float anchor[3] = {10.f, 0.f, 0.f};
    CHECK(respawn.on_lethal_hit(10.0, anchor));
    party.set_downed(0, true);

    // Control: both standing teammates are eligible; self is excluded.
    CHECK(!is_rescue_candidate(party, visitors, 0, 0));
    CHECK(is_rescue_candidate(party, visitors, 0, 1));
    CHECK(is_rescue_candidate(party, visitors, 0, 2));
    // Downed teammate is excluded.
    party.set_downed(2, true);
    CHECK(!is_rescue_candidate(party, visitors, 0, 2));
    party.set_downed(2, false);
    CHECK(is_rescue_candidate(party, visitors, 0, 2));
    // Inactive (never joined) session peer is excluded even if not in departed.
    CHECK(!is_rescue_candidate(party, visitors, 0, 3));
    CHECK(!is_rescue_candidate(party, visitors, 0, PartyLivesState::kMaxPlayers));

    // Captain 1 leaves mission while staying in session: active bit cleared and marked departed.
    auto change = visitors.presence(election, 1, {}, mission);
    CHECK(change.left_run);
    party.set_active(1, false);
    CHECK(!party.is_active(1) && visitors.departed.count(1) == 1u);
    CHECK(!is_rescue_candidate(party, visitors, 0, 1));
    CHECK(is_rescue_candidate(party, visitors, 0, 2));

    // Even if active_mask were stale, departed status still blocks captain 1.
    PartyLivesState stale_party = party;
    stale_party.set_active(1, true);
    CHECK(!is_rescue_candidate(stale_party, visitors, 0, 1));

    // Simulate rescue/respawn selection with lingering puppet for captain 1 at 1 m and present captain 2 at 30 m.
    struct Cand { uint8_t id; float x; };
    const Cand cands[] = {{0, 10.f}, {1, 11.f}, {2, 40.f}};
    auto pick_nearest = [&](uint8_t& out_id) -> float {
        float best = 1e9f;
        out_id = kNoLeader;
        for (const auto& c : cands) {
            if (!is_rescue_candidate(party, visitors, 0, c.id))
                continue;
            float d = std::fabs(c.x - anchor[0]);
            if (d < best) {
                best = d;
                out_id = c.id;
            }
        }
        return best;
    };
    uint8_t picked = kNoLeader;
    float d = pick_nearest(picked);
    CHECK(picked == 2u && std::fabs(d - 30.f) < 1e-4f);
    CHECK(respawn.tick(10.55, d) == GuestRespawnState::Event::None);
    CHECK(respawn.downed && respawn.lives_remaining == 4u);
    // At 5.1 s, auto-respawn consumes 1 life and selects present teammate 2 (not departed 1) for relocation.
    CHECK(respawn.tick(15.1, d) == GuestRespawnState::Event::RespawnAtSpawn);
    CHECK(!respawn.downed && respawn.lives_remaining == 3u && picked == 2u);

    // Guest-leader departure via LeaderInfo: departed peer remains ineligible until valid re-entry welcome.
    RunVisitors guest_leader_visitors;
    guest_leader_visitors.welcome(2, 10);
    PartyLivesState gl_party;
    gl_party.set_active(1, true);
    gl_party.set_active(2, true);
    ext::LeaderInfo dep{mission, 1, 1, 2};
    CHECK(dep.apply_departure(1, mission, guest_leader_visitors));
    gl_party.set_active(2, false);
    CHECK(!is_rescue_candidate(gl_party, guest_leader_visitors, 1, 2));
    // Re-entry through valid welcome restores eligibility once active bit is refreshed.
    CHECK(guest_leader_visitors.welcome(2, 11));
    CHECK(!guest_leader_visitors.departed.count(2));
    gl_party.set_active(2, true);
    CHECK(is_rescue_candidate(gl_party, guest_leader_visitors, 1, 2));
}

static void test_bug2158_paused_collect_handoff()
{
    printf("adventure: BUG-2158 paused Collect leader handoff reconciles confirmed and queued progress\n");
    using namespace adventure;
    using namespace wire::adventure;
    enum class JobKind { CreditGoal, UncreditGoal, RestoreGoal };
    struct Job {
        JobKind kind;
        uint32_t run_id;
        GoalData goal;
    };
    const wire::Key3 mission{{11, 22, 33}};
    const GoalData collect_goal{0, 0, kGoalKindCollect, 10, 0, 2, 0, 0};

    // 1. Regression: paused future leader (state 4) receives committed Collect 1/2, gets promoted,
    // resumes (4 -> 3) restoring native 0 -> 1 once, then collects 2nd item -> finishes at 2/2.
    {
        HostJournal old_leader;
        old_leader.start_run(mission, 71, 0);
        const auto* c1 = old_leader.commit_goal_delta(collect_goal, 1);
        CHECK(c1 && c1->seq == 1 && c1->goal.count == 1);

        GuestJournal follower;
        CHECK(follower.on_welcome(mission, 71, 0, 3, 0));
        CHECK(follower.enqueue(*c1));
        CHECK(follower.next_action(0, 4).kind == GuestJournal::ActionKind::None);
        CHECK(follower.pending.size() == 1u);

        uint32_t native = 0;
        std::deque<Job> jobs;
        auto saved_collect = follower.take_handoff_collect(mission, true);
        merge_queued_collect_jobs(saved_collect, jobs, follower.run_id);
        follower.reset();
        jobs.clear();

        HostJournal next_leader;
        next_leader.start_run(mission, 72, 0);
        next_leader.seed_goal_count(0, 0, native);
        next_leader.adopt_collect(
            saved_collect, [&](uint32_t act, uint32_t slot) { return (act == 0 && slot == 0) ? native : 0u; },
            [](const JournalEntry&) {},
            [&](const GoalData& g) { jobs.push_back({JobKind::RestoreGoal, next_leader.run_id, g}); });

        CHECK(next_leader.goal_counts[HostJournal::goal_key(0, 0)] == 1u);
        CHECK(jobs.size() == 1u && jobs.front().kind == JobKind::RestoreGoal && jobs.front().goal.count == 1u);

        // Held while Esc remains open (state 4), then restored exactly once on resume (4 -> 3).
        CHECK(should_hold_adv_jobs_queue(4, true));
        CHECK(native == 0u);
        CHECK(!should_hold_adv_jobs_queue(3, true));
        unsigned native_credits = 0;
        while (!jobs.empty()) {
            auto job = jobs.front();
            jobs.pop_front();
            drain_goal_job(jobs, job, job.kind == JobKind::RestoreGoal, native, [&](bool credit) {
                if (credit) {
                    int s = credit_goal_steps(0, (int32_t)native, job.goal.count);
                    native += (uint32_t)s;
                    native_credits += (unsigned)s;
                } else {
                    native -= (uint32_t)uncredit_goal_steps((int32_t)native, job.goal.count);
                }
                return native;
            });
        }
        CHECK(native == 1u && native_credits == 1u && jobs.empty());

        // Second item collected -> reaches 2/2 with no duplicate.
        const auto* c2 = next_leader.commit_goal_delta(collect_goal, 1);
        CHECK(c2 && c2->goal.count == 2u);
        native += (uint32_t)credit_goal_steps(0, (int32_t)native, c2->goal.count);
        CHECK(native == 2u);
        CHECK(next_leader.commit_goal_delta(collect_goal, 1) == nullptr);
    }

    // 2. Queued native job case: commit popped in state 3 into g_adv_jobs, then Esc opened before drain.
    {
        std::deque<Job> queued;
        GoalData g = collect_goal;
        g.count = 1;
        queued.push_back({JobKind::CreditGoal, 88u, g});
        queued.push_back({JobKind::CreditGoal, 99u, GoalData{0, 0, kGoalKindCollect, 10, 0, 2, 0, 2}}); // wrong run_id ignored
        std::map<uint64_t, ConfirmedGoal> saved;
        merge_queued_collect_jobs(saved, queued, 88u);
        CHECK(saved.size() == 1u && saved.at(HostJournal::goal_key(0, 0)).goal.count == 1u);

        HostJournal next_leader;
        next_leader.start_run(mission, 89u, 0);
        uint32_t native = 0;
        std::deque<Job> restored;
        next_leader.adopt_collect(
            saved, [&](uint32_t, uint32_t) { return native; }, [](const JournalEntry&) {},
            [&](const GoalData& gd) { restored.push_back({JobKind::RestoreGoal, next_leader.run_id, gd}); });
        CHECK(next_leader.goal_counts[HostJournal::goal_key(0, 0)] == 1u);
        CHECK(restored.size() == 1u && restored.front().goal.count == 1u);
    }

    // 3. Control: non-paused follower already at native 1/2 needs no redundant restore job, reaches 2/2.
    {
        GuestJournal follower;
        CHECK(follower.on_welcome(mission, 71, 0, 3, 0));
        GoalData g = collect_goal;
        g.count = 1;
        CHECK(follower.enqueue({1, EntryKind::Goal, g}));
        auto a = follower.next_action(0, 3);
        CHECK(a.kind == GuestJournal::ActionKind::ApplyGoal && a.entry.goal.count == 1u);
        uint32_t native = a.entry.goal.count;

        auto saved = follower.take_handoff_collect(mission, true);
        HostJournal next_leader;
        next_leader.start_run(mission, 72, 0);
        next_leader.seed_goal_count(0, 0, native);
        size_t restore_jobs = 0;
        next_leader.adopt_collect(
            saved, [&](uint32_t, uint32_t) { return native; }, [](const JournalEntry&) {},
            [&](const GoalData&) { ++restore_jobs; });
        CHECK(restore_jobs == 0u);
        CHECK(next_leader.goal_counts[HostJournal::goal_key(0, 0)] == 1u);
        const auto* c2 = next_leader.commit_goal_delta(collect_goal, 1);
        CHECK(c2 && c2->goal.count == 2u);
    }

    // 4. Isolation controls: genuine restart (continuing=false), wrong mission, wrong act, and reset clear state.
    {
        GuestJournal follower;
        CHECK(follower.on_welcome(mission, 71, 0, 3, 0));
        GoalData g = collect_goal;
        g.count = 1;
        CHECK(follower.enqueue({1, EntryKind::Goal, g}));
        CHECK(follower.take_handoff_collect(mission, false).empty());
        CHECK(follower.take_handoff_collect(wire::Key3{{99, 88, 77}}, true).empty());
        auto saved = follower.take_handoff_collect(mission, true);
        CHECK(saved.size() == 1u);

        // Act mismatch (new run already in Act 1) must ignore Act 0 Collect state.
        HostJournal act1_leader;
        act1_leader.start_run(mission, 73, 1);
        size_t jobs = 0;
        act1_leader.adopt_collect(saved, [](uint32_t, uint32_t) { return 0u; }, [](const JournalEntry&) {},
                                  [&](const GoalData&) { ++jobs; });
        CHECK(jobs == 0u && act1_leader.goal_counts.empty());

        // Genuine restart via reset() leaves confirmed_collect empty.
        CHECK(follower.enqueue({2, EntryKind::Goal, g}));
        CHECK(!follower.confirmed_collect.empty());
        follower.reset();
        CHECK(follower.confirmed_collect.empty());
    }
}

static void test_bug2159_collect_handoff_late_join_replay()
{
    printf("adventure: BUG-2159 Collect progress after leader handoff replays to late joins without double credit\n");
    using namespace adventure;
    using namespace wire::adventure;
    const wire::Key3 mission{{11, 22, 33}};
    const GoalData collect_goal{0, 0, kGoalKindCollect, 0x1234u, 0x5678u, 2, 0, 0};

    // Old leader 0 commits 1/2 Collect. Follower 1 and Follower 2 both apply 1/2 natively (no pause).
    HostJournal leader0;
    leader0.start_run(mission, 71, 0);
    const auto* c1 = leader0.commit_goal_delta(collect_goal, 1);
    CHECK(c1 && c1->seq == 1 && c1->goal.count == 1);

    GuestJournal f1, f2;
    CHECK(f1.on_welcome(mission, 71, 0, 3, 0));
    CHECK(f2.on_welcome(mission, 71, 0, 3, 0));
    CHECK(f1.enqueue(*c1) && f2.enqueue(*c1));
    auto a1 = f1.next_action(0, 3);
    auto a2 = f2.next_action(0, 3);
    CHECK(a1.kind == GuestJournal::ActionKind::ApplyGoal && a1.entry.goal.count == 1);
    CHECK(a2.kind == GuestJournal::ActionKind::ApplyGoal && a2.entry.goal.count == 1);
    uint32_t f1_native = (uint32_t)credit_goal_steps(0, 0, a1.entry.goal.count);
    uint32_t f2_native = (uint32_t)credit_goal_steps(0, 0, a2.entry.goal.count);
    CHECK(f1_native == 1u && f2_native == 1u);

    // Promote Follower 1 -> Leader 1 (run_id 72). No further Collect updates occur.
    auto saved1 = f1.take_handoff_collect(mission, true);
    f1.reset();
    HostJournal leader1;
    leader1.start_run(mission, 72, 0);
    leader1.seed_goal_count(0, 0, f1_native);
    size_t restore1 = 0;
    std::vector<JournalEntry> broadcast1;
    leader1.adopt_collect(
        saved1, [&](uint32_t, uint32_t) { return f1_native; },
        [&](const JournalEntry& e) { broadcast1.push_back(e); },
        [&](const GoalData&) { ++restore1; });
    CHECK(restore1 == 0u && broadcast1.size() == 1u);
    CHECK(leader1.goal_counts[HostJournal::goal_key(0, 0)] == 1u);

    // Regression: Leader 1 must have a replayable journal entry with preserved metadata for late-joining Visitor 3.
    CHECK(leader1.next_seq >= 1u);
    auto replay_for_v3 = leader1.entries_after(0);
    CHECK(replay_for_v3.size() == 1u);
    if (!replay_for_v3.empty()) {
        CHECK(replay_for_v3[0].kind == EntryKind::Goal);
        CHECK(replay_for_v3[0].goal.kind == kGoalKindCollect);
        CHECK(replay_for_v3[0].goal.target == 0x1234u && replay_for_v3[0].goal.secondary == 0x5678u);
        CHECK(replay_for_v3[0].goal.required == 2u && replay_for_v3[0].goal.count == 1u);
    }

    // Late-joining Visitor 3 connects to Leader 1 with no further goal updates -> sees 1/2.
    GuestJournal v3;
    CHECK(v3.on_welcome(mission, leader1.run_id, 0, 3, leader1.next_seq));
    for (const auto& e : replay_for_v3)
        CHECK(v3.enqueue(e));
    auto av3 = v3.next_action(0, 3);
    CHECK(av3.kind == GuestJournal::ActionKind::ApplyGoal && av3.entry.goal.count == 1u);
    uint32_t v3_native = av3.kind == GuestJournal::ActionKind::ApplyGoal
                             ? (uint32_t)credit_goal_steps(0, 0, av3.entry.goal.count)
                             : 0u;
    CHECK(v3_native == 1u);

    // Existing Follower 2 switches to Leader 1, replays Leader 1's journal -> stays 1/2 (zero double credit!).
    CHECK(f2.on_welcome(mission, leader1.run_id, 0, 3, leader1.next_seq));
    for (const auto& e : leader1.entries_after(0))
        CHECK(f2.enqueue(e));
    auto af2 = f2.next_action(0, 3);
    if (af2.kind == GuestJournal::ActionKind::ApplyGoal)
        f2_native += (uint32_t)credit_goal_steps(0, (int32_t)f2_native, af2.entry.goal.count);
    CHECK(f2_native == 1u && v3_native == 1u);

    // Repeated promotion: Leader 1 -> Follower 2 (Leader 2, run_id 73) without further goal updates.
    auto saved2 = f2.take_handoff_collect(mission, true);
    f2.reset();
    HostJournal leader2;
    leader2.start_run(mission, 73, 0);
    leader2.seed_goal_count(0, 0, f2_native);
    size_t restore2 = 0;
    std::vector<JournalEntry> broadcast2;
    leader2.adopt_collect(
        saved2, [&](uint32_t, uint32_t) { return f2_native; },
        [&](const JournalEntry& e) { broadcast2.push_back(e); },
        [&](const GoalData&) { ++restore2; });
    CHECK(restore2 == 0u && broadcast2.size() == 1u && leader2.next_seq == 1u);
    // Visitor 3 switches to Leader 2 -> stays 1/2 (no double credit); Visitor 4 joins late -> reaches 1/2.
    CHECK(v3.on_welcome(mission, leader2.run_id, 0, 3, leader2.next_seq));
    for (const auto& e : leader2.entries_after(0))
        CHECK(v3.enqueue(e));
    auto av3_again = v3.next_action(0, 3);
    if (av3_again.kind == GuestJournal::ActionKind::ApplyGoal)
        v3_native += (uint32_t)credit_goal_steps(0, (int32_t)v3_native, av3_again.entry.goal.count);
    CHECK(v3_native == 1u);
    GuestJournal v4;
    CHECK(v4.on_welcome(mission, leader2.run_id, 0, 3, leader2.next_seq));
    for (const auto& e : leader2.entries_after(0))
        CHECK(v4.enqueue(e));
    auto av4 = v4.next_action(0, 3);
    CHECK(av4.kind == GuestJournal::ActionKind::ApplyGoal && av4.entry.goal.count == 1u);
    CHECK(av4.entry.goal.target == 0x1234u && av4.entry.goal.secondary == 0x5678u && av4.entry.goal.required == 2u);

    // Control: native-seeded fallback (e.g. legacy prior leader) merges nonzero native Collect metadata,
    // while zero-count native rows emit nothing.
    std::map<uint64_t, ConfirmedGoal> native_only;
    merge_native_collect_goal(native_only, GoalData{0, 1, kGoalKindCollect, 0xAAAAu, 0, 3, 0, 0}); // count 0 ignored
    merge_native_collect_goal(native_only, GoalData{0, 0, kGoalKindCollect, 0xBBBBu, 0xCCCCu, 3, 0, 2});
    CHECK(native_only.size() == 1u);
    HostJournal leader3;
    leader3.start_run(mission, 74, 0);
    size_t pub3 = 0, rest3 = 0;
    leader3.adopt_collect(
        native_only, [](uint32_t, uint32_t) { return 2u; }, [&](const JournalEntry&) { ++pub3; },
        [&](const GoalData&) { ++rest3; });
    CHECK(pub3 == 1u && rest3 == 0u && leader3.entries_after(0).size() == 1u);
    CHECK(leader3.entries_after(0)[0].goal.target == 0xBBBBu && leader3.entries_after(0)[0].goal.count == 2u);
}

static void test_bug2162_move_to_visited_handoff_and_compaction()
{
    printf("adventure: BUG-2162 credited MoveTo/Give object IDs preserved across double handoff, compaction, and reset\n");
    using namespace adventure;
    using namespace wire::adventure;
    const wire::Key3 mission{{11, 22, 33}};
    const uint32_t kLandmarkA = 1234u;
    const uint32_t kLandmarkB = 2345u;
    const uint32_t kLandmarkC = 3456u;
    const GoalData move_a{0, 0, kGoalKindMoveTo, 10, 0, 2, kLandmarkA, 1};
    const GoalData move_b{0, 0, kGoalKindMoveTo, 10, 0, 2, kLandmarkB, 1};

    // 1. Regression: visit landmark A under Leader 0, change leader TWICE (0 -> 1 -> 2), revisit A then B.
    // Count must stay 1 on revisiting A and advance to 2 only on B.
    {
        HostJournal leader0;
        leader0.start_run(mission, 71, 0);
        Kind6HoldTracker holds0;
        const auto* e1 = leader0.commit_goal_delta(move_a, 1);
        CHECK(e1 && e1->seq == 1 && e1->goal.count == 1 && e1->goal.object_id == kLandmarkA);
        CHECK(leader0.commit_goal_delta(move_a, 1) == nullptr); // duplicate on same leader rejected

        GuestJournal f1, f2;
        CHECK(f1.on_welcome(mission, 71, 0, 3, 0));
        CHECK(f2.on_welcome(mission, 71, 0, 3, 0));
        CHECK(f1.enqueue(*e1) && f2.enqueue(*e1));
        CHECK(f1.visited_objects.is_visited(0, 0, kLandmarkA));
        CHECK(f2.visited_objects.is_visited(0, 0, kLandmarkA));

        // First handoff: Leader 0 -> Follower 1 (Leader 1, run_id 72).
        auto vis1 = f1.take_handoff_visited(mission, true);
        f1.reset();
        HostJournal leader1;
        leader1.start_run(mission, 72, 0);
        leader1.seed_goal_count(0, 0, 1);
        leader1.adopt_visited(vis1);
        CHECK(leader1.commit_goal_delta(move_a, 1) == nullptr); // Leader 1 rejects revisiting A!
        CHECK(leader1.goal_counts[HostJournal::goal_key(0, 0)] == 1u);

        // Follower 2 resets for Leader 1 and receives Leader 1's K_WELCOME (carrying visited tail).
        std::vector<uint8_t> welcome_bytes;
        leader1.broadcast_welcome(holds0, 3, true, [&](const auto& msg) { welcome_bytes = encode_msg(msg); });
        CHECK(!welcome_bytes.empty());
        f2.reset();
        {
            net::Reader r(welcome_bytes.data(), welcome_bytes.size());
            Welcome w;
            CHECK(w.read(r));
            CHECK(f2.on_welcome(w.hdr.mission, w.hdr.run_id, w.act, w.state, w.seq, false));
            CHECK(f2.shared_holds.read_tail(r));
            CHECK(f2.visited_objects.read_tail(r) && r.left() == 0);
        }
        CHECK(f2.visited_objects.is_visited(0, 0, kLandmarkA));

        // Second handoff: Leader 1 -> Follower 2 (Leader 2, run_id 73) with no intermediate MoveTo updates.
        auto vis2 = f2.take_handoff_visited(mission, true);
        f2.reset();
        HostJournal leader2;
        leader2.start_run(mission, 73, 0);
        leader2.seed_goal_count(0, 0, 1);
        leader2.adopt_visited(vis2);

        // Revisit A -> stays 1; visit B -> advances to 2!
        CHECK(leader2.commit_goal_delta(move_a, 1) == nullptr);
        CHECK(leader2.goal_counts[HostJournal::goal_key(0, 0)] == 1u);
        const auto* e2 = leader2.commit_goal_delta(move_b, 1);
        CHECK(e2 && e2->goal.count == 2u && e2->goal.object_id == kLandmarkB);
        CHECK(leader2.goal_counts[HostJournal::goal_key(0, 0)] == 2u);
    }

    // 2. Compaction beyond journal capacity (kMaxEntries = 4096):
    // Visit A and B on a 3-landmark MoveTo goal, churn > kMaxEntries entries so A is evicted from baseline,
    // admit late-joining Visitor 3, promote Visitor 3 -> both A and B remain rejected, only C reaches 3/3.
    {
        HostJournal leader;
        leader.start_run(mission, 81, 0);
        Kind6HoldTracker holds;
        GoalData m3_a{0, 0, kGoalKindMoveTo, 10, 0, 3, kLandmarkA, 1};
        GoalData m3_b{0, 0, kGoalKindMoveTo, 10, 0, 3, kLandmarkB, 1};
        GoalData m3_c{0, 0, kGoalKindMoveTo, 10, 0, 3, kLandmarkC, 1};
        CHECK(leader.commit_goal_delta(m3_a, 1) != nullptr);
        CHECK(leader.commit_goal_delta(m3_b, 1) != nullptr);
        GoalData churn{0, 2, kGoalKindBring, 99, 0, 2, 0, 0};
        for (size_t i = 0; i < HostJournal::kMaxEntries + 64; ++i)
            CHECK(leader.commit_goal_delta(churn, (i % 2 == 0) ? 1 : -1) != nullptr);
        CHECK(leader.entries.size() == HostJournal::kMaxEntries);
        // Baseline only keeps the last entry for slot 0 (landmark B), yet HostJournal::visited keeps both A and B!
        CHECK(leader.visited.is_visited(0, 0, kLandmarkA) && leader.visited.is_visited(0, 0, kLandmarkB));

        // Late-joining Visitor 3 receives K_WELCOME (with visited tail) + compacted replay.
        Welcome w{{mission, leader.run_id}, 55, leader.current_act, 3, leader.next_seq};
        auto wbytes = encode_msg(WithBringHolds{w, holds, leader.current_act, &leader.visited});
        GuestJournal visitor;
        {
            net::Reader r(wbytes.data(), wbytes.size());
            Welcome dec;
            CHECK(dec.read(r));
            CHECK(visitor.on_welcome(dec.hdr.mission, dec.hdr.run_id, dec.act, dec.state, dec.seq));
            CHECK(visitor.shared_holds.read_tail(r));
            CHECK(visitor.visited_objects.read_tail(r) && r.left() == 0);
        }
        for (const auto& e : leader.entries_after(0, GuestJournal::kMaxPending))
            visitor.enqueue(e);
        CHECK(visitor.visited_objects.is_visited(0, 0, kLandmarkA));
        CHECK(visitor.visited_objects.is_visited(0, 0, kLandmarkB));

        // Promote late-joining Visitor 3 -> A and B still rejected; C advances 2 -> 3.
        auto vis = visitor.take_handoff_visited(mission, true);
        HostJournal promoted;
        promoted.start_run(mission, 82, 0);
        promoted.seed_goal_count(0, 0, 2);
        promoted.adopt_visited(vis);
        CHECK(promoted.commit_goal_delta(m3_a, 1) == nullptr);
        CHECK(promoted.commit_goal_delta(m3_b, 1) == nullptr);
        CHECK(promoted.goal_counts[HostJournal::goal_key(0, 0)] == 2u);
        const auto* ec = promoted.commit_goal_delta(m3_c, 1);
        CHECK(ec && ec->goal.count == 3u && promoted.goal_counts[HostJournal::goal_key(0, 0)] == 3u);
    }

    // 3. Scoping & fresh-run controls: act/slot scoping, Give/Deliver, restart isolation, and new run lets A count again.
    {
        HostJournal hj;
        hj.start_run(mission, 90, 0);
        CHECK(hj.commit_goal_delta(move_a, 1) != nullptr);
        // Same object_id in different slot is allowed.
        GoalData slot1{0, 1, kGoalKindMoveTo, 10, 0, 2, kLandmarkA, 1};
        CHECK(hj.commit_goal_delta(slot1, 1) != nullptr);
        // Give/Deliver also deduplicates by object_id.
        GoalData give_a{0, 2, kGoalKindGive, 10, 0, 2, kLandmarkA, 1};
        CHECK(hj.commit_goal_delta(give_a, 1) != nullptr);
        CHECK(hj.commit_goal_delta(give_a, 1) == nullptr);
        // Act scoping: advancing to Act 1 allows kLandmarkA in Act 1, and adopt_visited in Act 1 drops Act 0 entries.
        CHECK(hj.commit_act(1) == HostJournal::ActResult::Committed);
        GoalData act1_a{1, 0, kGoalKindMoveTo, 10, 0, 2, kLandmarkA, 1};
        CHECK(hj.commit_goal_delta(act1_a, 1) != nullptr);
        CHECK(hj.commit_goal_delta(act1_a, 1) == nullptr);

        GuestJournal gj;
        CHECK(gj.on_welcome(mission, 90, 0, 3, 0));
        CHECK(gj.enqueue({1, EntryKind::Goal, move_a}));
        CHECK(gj.take_handoff_visited(mission, false).visited.empty());
        CHECK(gj.take_handoff_visited(wire::Key3{{9, 9, 9}}, true).visited.empty());
        auto act0_vis = gj.take_handoff_visited(mission, true);
        HostJournal act1_new;
        act1_new.start_run(mission, 91, 1);
        act1_new.adopt_visited(act0_vis);
        CHECK(!act1_new.visited.is_visited(0, 0, kLandmarkA));
        CHECK(!act1_new.visited.is_visited(1, 0, kLandmarkA));

        // Fresh run on Act 0 allows landmark A to count again!
        hj.start_run(mission, 92, 0);
        const auto* ef = hj.commit_goal_delta(move_a, 1);
        CHECK(ef && ef->goal.count == 1u);
        CHECK(hj.commit_goal_delta(move_b, 1) != nullptr);
        CHECK(hj.goal_counts[HostJournal::goal_key(0, 0)] == 2u);
    }

    // 4. Wire compatibility and truncation rejection for GoalVisitedTracker tail on K_WELCOME.
    {
        Kind6HoldTracker holds;
        GoalVisitedTracker empty_vis, non_empty;
        non_empty.mark_visited(0, 0, kLandmarkA);
        non_empty.mark_visited(0, 0, kLandmarkB);
        Welcome w{{mission, 95}, 7, 0, 3, 2};

        // Empty visited set adds zero trailing bytes (100% legacy identical).
        auto legacy_bytes = encode_msg(WithBringHolds{w, holds, 0u});
        auto empty_bytes = encode_msg(WithBringHolds{w, holds, 0u, &empty_vis});
        CHECK(legacy_bytes == empty_bytes);

        // Non-empty visited tail: legacy 0.8.15 reader still reads Welcome + Kind6HoldTracker cleanly.
        auto with_vis = encode_msg(WithBringHolds{w, holds, 0u, &non_empty});
        CHECK(with_vis.size() > legacy_bytes.size());
        {
            net::Reader old_r(with_vis.data(), with_vis.size());
            Welcome dec;
            Kind6HoldTracker dec_holds;
            CHECK(dec.read(old_r) && dec_holds.read_tail(old_r));
        }

        // New reader reading legacy K_WELCOME (no visited tail) succeeds and keeps existing visited entries.
        {
            GoalVisitedTracker keep = non_empty;
            net::Reader r(legacy_bytes.data(), legacy_bytes.size());
            Welcome dec;
            Kind6HoldTracker dec_holds;
            CHECK(dec.read(r) && dec_holds.read_tail(r) && keep.read_tail(r));
            CHECK(keep.is_visited(0, 0, kLandmarkA) && keep.is_visited(0, 0, kLandmarkB));
        }

        // Every strict prefix of the visited tail is rejected without mutating existing state.
        const size_t tail_off = legacy_bytes.size();
        for (size_t cut = tail_off + 1; cut < with_vis.size(); ++cut) {
            GoalVisitedTracker probe;
            probe.mark_visited(0, 1, 9999u);
            net::Reader r(with_vis.data(), cut);
            Welcome dec;
            Kind6HoldTracker dec_holds;
            CHECK(dec.read(r) && dec_holds.read_tail(r) && !probe.read_tail(r));
            CHECK(probe.is_visited(0, 1, 9999u) && !probe.is_visited(0, 0, kLandmarkA));
        }

        // Malformed tag / zero object_id rejected.
        auto bad_tag = with_vis;
        bad_tag[tail_off] = 0xFFu;
        {
            GoalVisitedTracker probe;
            net::Reader r(bad_tag.data(), bad_tag.size());
            Welcome dec;
            Kind6HoldTracker dec_holds;
            CHECK(dec.read(r) && dec_holds.read_tail(r) && !probe.read_tail(r));
        }
    }
}

static void test_bug2178_guest_leader_scenario_mirror_fx()
{
    printf("adventure: BUG-2178 elected guest Run Leader relays scenario NPC effects, sneak, and sprint\n");
    using namespace adventure;
    using namespace mirror_fx;
    const wire::Key3 mission{{11, 22, 33}};

    // 1. ext::ScenarioMirrorFx wire roundtrip, strict prefix rejection, and bounds validation.
    {
        net::Writer body_fx, body_voice, body_sprint;
        body_fx.u8(0); body_fx.u8(S_ADV); body_fx.u16(42); body_fx.u8(0); body_fx.u8(1); body_fx.u32(11); body_fx.u32(22);
        body_voice.u8(1); body_voice.u8(S_ADV); body_voice.u16(42); body_voice.u8(1);
        body_sprint.u8(2); body_sprint.u8(S_ADV); body_sprint.u16(42); body_sprint.u8(1);

        for (const auto& body : {body_fx.data, body_voice.data, body_sprint.data}) {
            ext::ScenarioMirrorFx msg{{mission, 71u}, body};
            check_roundtrip_and_prefixes(msg);
        }

        // Reject run_id == 0, body shorter than 5 B, and oversized body.
        ext::ScenarioMirrorFx bad_run{{mission, 0u}, body_voice.data};
        {
            auto b = encode_msg(bad_run);
            net::Reader r(b.data(), b.size());
            ext::ScenarioMirrorFx out;
            CHECK(!out.read(r));
        }
        ext::ScenarioMirrorFx bad_short{{mission, 71u}, {0, S_ADV, 1, 0}};
        {
            auto b = encode_msg(bad_short);
            net::Reader r(b.data(), b.size());
            ext::ScenarioMirrorFx out;
            CHECK(!out.read(r));
        }
        {
            net::Writer w;
            wire::adventure::RunHeader{mission, 71u}.write(w);
            w.u16(ext::ScenarioMirrorFx::kMaxBody + 1u);
            for (size_t i = 0; i < ext::ScenarioMirrorFx::kMaxBody + 1u; ++i)
                w.u8(0);
            net::Reader r(w.data.data(), w.data.size());
            ext::ScenarioMirrorFx out;
            CHECK(!out.read(r));
        }
    }

    // 2. Role predicates: Guest Run Leader sends S_ADV; Host/Guest followers apply S_ADV;
    // ordinary Creature/Tribe (S_NPC, S_MEMBER) stay strictly Host-only on MSG_MIRROR_FX.
    {
        // Guest 1 is elected Run Leader in scenario (is_host = false, fx_is_leader = true):
        g_test_fx_is_leader = true;
        CHECK(can_send_in_mode(/*scenario=*/true, /*is_host=*/false));
        CHECK(can_send(S_ADV));
        CHECK(!can_apply(S_ADV)); // self-echo guard: leader never applies scenario mirror events
        CHECK(!can_receive_scenario_relay(S_ADV, true, true));
        // Guest cannot send ordinary Creature or Tribe mirror events!
        CHECK(!can_send_in_mode(/*scenario=*/false, /*is_host=*/false));

        // Host outside or in Creature/Tribe: Host owns S_NPC / S_MEMBER exclusively.
        g_test_fx_is_leader = false;
        CHECK(can_send_in_mode(/*scenario=*/false, /*is_host=*/true));
        CHECK(can_receive_legacy_mirror_fx(0, /*is_guest=*/true, S_NPC, false));
        CHECK(can_receive_legacy_mirror_fx(0, /*is_guest=*/true, S_MEMBER, false));
        CHECK(!can_receive_legacy_mirror_fx(1, /*is_guest=*/true, S_NPC, false));  // guest cannot send MSG_MIRROR_FX
        CHECK(!can_receive_legacy_mirror_fx(0, /*is_guest=*/false, S_NPC, false)); // host never receives MSG_MIRROR_FX

        // Follower (either Guest 2 OR Host 0 after entering Guest 1's run) receives S_ADV via scenario relay!
        CHECK(!can_send_in_mode(/*scenario=*/true, /*is_host=*/false));
        CHECK(!can_send_in_mode(/*scenario=*/true, /*is_host=*/true));
        CHECK(can_receive_scenario_relay(S_ADV, /*connected=*/true, /*sender_ok=*/true));
        CHECK(!can_receive_scenario_relay(S_ADV, /*connected=*/true, /*sender_ok=*/false)); // non-leader/departed
        CHECK(!can_receive_scenario_relay(S_NPC, /*connected=*/true, /*sender_ok=*/true));  // Creature blocked from GA relay
        CHECK(!can_receive_scenario_relay(S_MEMBER, /*connected=*/true, /*sender_ok=*/true)); // Tribe blocked from GA relay

        // Legacy 0.8.15 host-leader S_ADV over MSG_MIRROR_FX stays accepted only when host 0 is our active leader.
        CHECK(can_receive_legacy_mirror_fx(0, true, S_ADV, true));
        CHECK(!can_receive_legacy_mirror_fx(0, true, S_ADV, false));
        CHECK(!can_receive_legacy_mirror_fx(1, true, S_ADV, true));
    }

    // 3. Mission-scoped relay topology: Host outside, Guests 1 & 2 inside -> Guest 1 leads ->
    // relays to Guest 2 (no self-echo, not to outside Host) -> Host enters -> relays to Guest 2 AND Host ->
    // Guest 1 leaves -> handoff to Host 0 (or Guest 2) blocks stale Guest 1 events.
    {
        PeerElection election;
        RunVisitors host_visitors;
        host_visitors.presence(election, 1, mission, {});
        host_visitors.presence(election, 2, mission, {});
        CHECK(election.leader_of(mission) == 1u);
        CHECK(!election.has_member(mission, 0u));

        auto relay_recipients = [&](uint8_t from) {
            std::vector<uint8_t> dst;
            wire::Key3 m;
            if (!election.group_of(from, m) || election.leader_of(m) != from)
                return dst;
            for (uint8_t pid : election.members_of(m)) {
                if (pid != from)
                    dst.push_back(pid);
            }
            return dst;
        };

        // Host outside: Guest 1 relays ONLY to Guest 2 (no self-echo, no outside Host); non-leader Guest 2 blocked.
        auto r1 = relay_recipients(1u);
        CHECK(r1.size() == 1u && r1[0] == 2u);
        CHECK(relay_recipients(2u).empty());
        CHECK(relay_recipients(0u).empty());

        // Host 0 enters Guest 1's run: Guest 1 remains incumbent leader; relay now reaches both Host 0 and Guest 2!
        host_visitors.presence(election, 0, mission, {});
        CHECK(election.leader_of(mission) == 1u);
        auto r2 = relay_recipients(1u);
        CHECK(r2.size() == 2u && r2[0] == 0u && r2[1] == 2u);

        // Guest 1 departs: Host 0 (lowest remaining ID) takes over; departed Guest 1 can no longer relay!
        host_visitors.presence(election, 1, {}, mission);
        CHECK(election.leader_of(mission) == 0u);
        CHECK(relay_recipients(1u).empty());
        auto r3 = relay_recipients(0u);
        CHECK(r3.size() == 1u && r3[0] == 2u);
    }
}

static void test_bug2167_vehicle_streaming_rotation_and_coalescing()
{
    printf("adventure: BUG-2167 vehicle streaming rotation, coalescing, and dead/deleted non-revival\n");
    using namespace adventure;
    const wire::Key3 mission{{7, 8, 9}};

    auto mk_veh = [](uint32_t key, float x, float hp = 100.f, float mhp = 100.f, uint8_t flags = 0u) {
        ext::VehicleSample s;
        s.host_key = key;
        s.marker_hash = 1000u + key;
        s.class_id = 5;
        s.pos[0] = x;
        s.hp = hp;
        s.max_hp = mhp;
        s.flags = flags;
        return s;
    };

    // 1. Rotation sweep bounds at 15, 16, 17 (forward and reversed), 24, 32, 33, and 50 vehicles,
    //    plus wire VehicleBatch round-trip and recipient PendingVehicleSync coalescing.
    auto check_sweep = [&](size_t n, bool reverse) {
        VehicleStreamRotator rot;
        const size_t sweep = VehicleStreamRotator::planned_sweep_batches(n);
        CHECK(sweep == (n + ext::kMaxVehiclesPerBatch - 1u) / ext::kMaxVehiclesPerBatch);

        PendingVehicleSync coalesced;
        std::set<uint32_t> wire_seen;
        for (size_t step = 1; step <= sweep; ++step) {
            std::vector<ext::VehicleSample> eligible;
            eligible.reserve(n);
            for (size_t i = 1; i <= n; ++i)
                eligible.push_back(mk_veh((uint32_t)i, (float)(step * 100 + i), 80.f, 100.f, 0u));
            if (reverse)
                std::reverse(eligible.begin(), eligible.end());
            auto picked = rot.select_batch(std::move(eligible));
            CHECK(!picked.empty() && picked.size() <= ext::kMaxVehiclesPerBatch);
            if (n <= ext::kMaxVehiclesPerBatch)
                CHECK(picked.size() == n);

            // Wire codec round-trip preserves the 16-vehicle per-message limit.
            ext::VehicleBatch batch;
            batch.hdr = {mission, 42u};
            batch.time_ms = (uint32_t)(step * 100u);
            batch.vehicles = std::move(picked);
            net::Writer w;
            batch.write(w);
            net::Reader r(w.data.data(), w.data.size());
            ext::VehicleBatch dec;
            CHECK(dec.read(r) && r.left() == 0);

            std::set<uint32_t> batch_keys;
            for (const auto& s : dec.vehicles) {
                CHECK(batch_keys.insert(s.host_key).second); // no duplicates within one batch
                wire_seen.insert(s.host_key);
            }
            PendingVehicleSync one;
            one.merge(dec);
            coalesced.merge_from(one);
        }
        CHECK(wire_seen.size() == n);
        CHECK(coalesced.size() == n);
        for (size_t i = 1; i <= n; ++i)
            CHECK(coalesced.by_key.count((uint32_t)i) == 1u);

        // Any subsequent sliding window of `sweep` sends also covers every single vehicle.
        std::set<uint32_t> second_window;
        for (size_t step = sweep + 1; step <= sweep * 2; ++step) {
            std::vector<ext::VehicleSample> eligible;
            for (size_t i = 1; i <= n; ++i)
                eligible.push_back(mk_veh((uint32_t)i, (float)(step * 100 + i)));
            if (reverse)
                std::reverse(eligible.begin(), eligible.end());
            for (const auto& s : rot.select_batch(std::move(eligible)))
                second_window.insert(s.host_key);
        }
        CHECK(second_window.size() == n);
    };

    check_sweep(15, false);
    check_sweep(16, false);
    check_sweep(17, false);
    check_sweep(17, true);
    check_sweep(24, false);
    check_sweep(32, false);
    check_sweep(33, true);
    check_sweep(50, false);

    // 2. Churn under rotation: deleting vehicles across the cursor and spawning new ones never skips survivors,
    //    dead wrecks cannot starve alive vehicles, and UINT32_MAX / duplicate keys behave safely.
    {
        VehicleStreamRotator rot;
        std::vector<ext::VehicleSample> list;
        for (uint32_t k = 1; k <= 33; ++k)
            list.push_back(mk_veh(k, 1.f));
        auto b1 = rot.select_batch(list); // [1..16], cursor=16
        CHECK(b1.size() == 16 && b1.front().host_key == 1 && b1.back().host_key == 16);

        // Remove 1..5 and 16 (including cursor key!), spawn 34 and UINT32_MAX, and mark 20 dead.
        list.clear();
        for (uint32_t k = 6; k <= 15; ++k)
            list.push_back(mk_veh(k, 2.f));
        for (uint32_t k = 17; k <= 34; ++k)
            list.push_back(mk_veh(k, 2.f, k == 20 ? 0.f : 100.f, 100.f,
                                  k == 20 ? wire::adventure::kActorFlagDead : 0u));
        list.push_back(mk_veh(UINT32_MAX, 2.f));
        // Add a duplicate key 17 (defensive deduplication check) and invalid key 0.
        list.push_back(mk_veh(17, 2.5f));
        list.push_back(mk_veh(0, 9.f));

        auto b2 = rot.select_batch(list); // starts at 17 (not skipped!) through 32
        CHECK(b2.size() == 16 && b2.front().host_key == 17 && b2.back().host_key == 32);
        bool saw_dead_20 = false;
        for (const auto& s : b2) {
            CHECK(s.host_key != 0 && s.host_key != 16);
            if (s.host_key == 20)
                saw_dead_20 = (s.flags & wire::adventure::kActorFlagDead) != 0;
        }
        CHECK(saw_dead_20);

        // Remove dead 20 before next send; 33, 34, UINT32_MAX wrap cleanly to 6..15.
        std::erase_if(list, [](const ext::VehicleSample& s) { return s.host_key == 20 || s.host_key == 0; });
        auto b3 = rot.select_batch(list);
        CHECK(b3.size() == 16 && b3[0].host_key == 33 && b3[1].host_key == 34 && b3[2].host_key == UINT32_MAX &&
              b3[3].host_key == 6);
        for (const auto& s : b3)
            CHECK(s.host_key != 20);

        // 16 dead wrecks + 4 alive vehicles: alive vehicles all appear within 2 sends (never starved).
        rot.reset();
        std::vector<ext::VehicleSample> mixed;
        for (uint32_t k = 1; k <= 16; ++k)
            mixed.push_back(mk_veh(k, 1.f, 0.f, 100.f, wire::adventure::kActorFlagDead));
        for (uint32_t k = 17; k <= 20; ++k)
            mixed.push_back(mk_veh(k, 1.f, 100.f, 100.f, 0u));
        std::set<uint32_t> alive_seen;
        for (int t = 0; t < 2; ++t) {
            for (const auto& s : rot.select_batch(mixed)) {
                if ((s.flags & wire::adventure::kActorFlagDead) == 0)
                    alive_seen.insert(s.host_key);
            }
        }
        CHECK(alive_seen.size() == 4u);
    }

    // 3. PendingVehicleSync coalescing: out-of-order UDP timestamps, 32-bit wrap, sticky death, run reset, cap.
    {
        PendingVehicleSync q;
        ext::VehicleBatch b_new{{mission, 55u}, 200u, {mk_veh(5, 20.f, 70.f), mk_veh(6, 60.f, 0.f, 100.f, wire::adventure::kActorFlagDead)}};
        ext::VehicleBatch b_old{{mission, 55u}, 100u, {mk_veh(5, 10.f, 95.f), mk_veh(6, 61.f, 90.f, 100.f, 0u), mk_veh(7, 70.f, 80.f)}};
        ext::VehicleBatch b_later_alive_for_dead{{mission, 55u}, 300u, {mk_veh(6, 62.f, 50.f, 100.f, 0u)}};

        q.merge(b_new);
        q.merge(b_old);
        CHECK(q.size() == 3u);
        // Key 5 kept newer t=200 pose/HP despite older t=100 arriving later.
        CHECK(q.by_key.at(5).sample.pos[0] == 20.f && q.by_key.at(5).sample.hp == 70.f);
        // Key 7 from b_old was still preserved.
        CHECK(q.by_key.at(7).sample.pos[0] == 70.f);
        // Key 6 keeps death sticky + hp=0 even when a newer alive packet arrives!
        q.merge(b_later_alive_for_dead);
        CHECK((q.by_key.at(6).sample.flags & wire::adventure::kActorFlagDead) != 0);
        CHECK(q.by_key.at(6).sample.hp == 0.f);

        // 32-bit timestamp wrap-around accepts 0x00000020u after 0xFFFFFFF0u.
        PendingVehicleSync wrap_q;
        wrap_q.merge({{mission, 56u}, 0xFFFFFFF0u, {mk_veh(1, 1.f, 90.f)}});
        wrap_q.merge({{mission, 56u}, 0x00000020u, {mk_veh(1, 2.f, 85.f)}});
        CHECK(wrap_q.by_key.at(1).sample.pos[0] == 2.f && wrap_q.by_key.at(1).sample.hp == 85.f);

        // Changing run_id replaces stale vehicles from the prior run.
        q.merge({{mission, 57u}, 10u, {mk_veh(99, 9.f, 100.f)}});
        CHECK(q.size() == 1u && q.by_key.count(99) == 1u && q.hdr.run_id == 57u);

        // Bounded capacity evicts oldest non-dead entries and preserves death entries.
        PendingVehicleSync flood;
        flood.merge({{mission, 58u}, 1u, {mk_veh(1, 1.f, 0.f, 100.f, wire::adventure::kActorFlagDead)}});
        for (uint32_t k = 2; k <= PendingVehicleSync::kMaxPendingVehicles + 20u; ++k)
            flood.merge({{mission, 58u}, k, {mk_veh(k, (float)k, 100.f)}});
        CHECK(flood.size() == PendingVehicleSync::kMaxPendingVehicles);
        CHECK(flood.by_key.count(1) == 1u); // dead vehicle preserved over oldest alive entries
    }

    // 4. Dead/deleted non-revival: should_sync_vehicle_hp, RetiredVehicleKeys, decide_vehicle_sample_apply.
    {
        CHECK(!should_sync_vehicle_hp(0.f, 100.f));
        CHECK(!should_sync_vehicle_hp(-1.f, 50.f));
        CHECK(should_sync_vehicle_hp(100.f, 80.f));
        CHECK(should_sync_vehicle_hp(60.f, 80.f));

        const auto live_s = mk_veh(10, 5.f, 90.f, 100.f, 0u);
        const auto dead_s = mk_veh(10, 5.f, 0.f, 100.f, wire::adventure::kActorFlagDead);
        const auto prop_s = mk_veh(11, 5.f, 0.f, 0.f, 0u);

        // Retired or destroyed object: always Skip (cannot revive or hijack).
        CHECK(decide_vehicle_sample_apply(true, true, true, 100.f, 100.f, live_s) == VehicleApplyAction::Skip);
        CHECK(decide_vehicle_sample_apply(false, false, true, 100.f, 100.f, live_s) == VehicleApplyAction::Skip);
        // Locally dead combatant (hp <= 0, max_hp > 0): delayed live sample must Skip (cannot revive!).
        CHECK(decide_vehicle_sample_apply(false, true, true, 0.f, 100.f, live_s) == VehicleApplyAction::Skip);
        // Remote dead while local combatant is still alive: QueueKill.
        CHECK(decide_vehicle_sample_apply(false, true, true, 50.f, 100.f, dead_s) == VehicleApplyAction::QueueKill);
        // Remote dead while local is already dead or non-combatant: Skip.
        CHECK(decide_vehicle_sample_apply(false, true, true, 0.f, 100.f, dead_s) == VehicleApplyAction::Skip);
        CHECK(decide_vehicle_sample_apply(false, true, false, 0.f, 0.f, dead_s) == VehicleApplyAction::Skip);
        // Live combatant with HP delta: UpdatePoseAndHp; equal HP or invulnerable (max_hp == 0): UpdatePoseOnly.
        CHECK(decide_vehicle_sample_apply(false, true, true, 100.f, 100.f, live_s) == VehicleApplyAction::UpdatePoseAndHp);
        CHECK(decide_vehicle_sample_apply(false, true, true, 90.f, 100.f, live_s) == VehicleApplyAction::UpdatePoseOnly);
        CHECK(decide_vehicle_sample_apply(false, true, true, 0.f, 0.f, prop_s) == VehicleApplyAction::UpdatePoseOnly);
        CHECK(decide_vehicle_sample_apply(false, true, false, 0.f, 0.f, prop_s) == VehicleApplyAction::UpdatePoseOnly);

        RetiredVehicleKeys ret;
        ret.retire(10u);
        CHECK(ret.contains(10u) && !ret.contains(11u) && !ret.contains(0u));
        ret.clear();
        CHECK(!ret.contains(10u));
    }
}

static void test_bug2172_multi_source_adventure_invites()
{
    printf("adventure: BUG-2172 per-source adventure invitations, stable selection, and withdrawal\n");
    using namespace adventure;

    auto decode_presence = [](const ext::Presence& in) {
        net::Writer w;
        in.write(w);
        net::Reader r(w.data.data(), w.data.size());
        ext::Presence out;
        CHECK(out.read(r) && r.ok());
        return out;
    };

    struct HostHarness {
        InviteBook book;
        DeferredAdventureJoin join;
        std::deque<std::string> feed;
        int notices = 0;

        void push_feed(const std::string& msg)
        {
            feed.push_back(msg);
            if (feed.size() > 8)
                feed.pop_front();
        }

        InviteUpdate on_presence(uint8_t peer, const ext::Presence& wire_msg)
        {
            InviteUpdate upd;
            if (wire_msg.offers_invite())
                upd = book.upsert(peer, wire_msg.raw_key, wire_msg.mission, wire_msg.title, true);
            else
                upd = book.withdraw(peer);
            if (upd.selection_changed)
                join.cancel();
            if (upd.should_announce) {
                notices++;
                push_feed("invite:" + std::to_string((unsigned)peer) + ":" + wire_msg.title);
            }
            return upd;
        }
    };

    const ext::Presence pA{1, 3, {{11, 2, 3}}, {{11, 4, 5}}, "A"};
    const ext::Presence pB{1, 3, {{22, 2, 3}}, {{22, 4, 5}}, "B"};
    const ext::Presence pC{1, 3, {{33, 2, 3}}, {{33, 4, 5}}, "C"};
    const ext::Presence pOff{0, 0, {}, {}, ""};

    // 1. Regression (BUG-2172): two guests repeat two distinct unchanged offers 5 times each.
    // Displayed F9 selection must remain stable ("AAAAAAAAAA"), emit only 2 notices (once per distinct mission),
    // preserve unrelated feed history, and not spam a 3rd guest's relayed offer.
    {
        HostHarness h;
        h.push_feed("previous message");
        std::string shown;
        for (int i = 0; i < 5; i++) {
            auto u1 = h.on_presence(1, decode_presence(pA));
            CHECK(i == 0 ? (u1.offer_changed && u1.should_announce && u1.selection_changed)
                         : (!u1.offer_changed && !u1.should_announce && !u1.selection_changed));
            CHECK(h.book.selected() != nullptr);
            shown += h.book.selected()->title;

            auto u2 = h.on_presence(2, decode_presence(pB));
            CHECK(i == 0 ? (u2.offer_changed && u2.should_announce && !u2.selection_changed)
                         : (!u2.offer_changed && !u2.should_announce && !u2.selection_changed));
            CHECK(h.book.selected() != nullptr);
            shown += h.book.selected()->title;
        }
        CHECK(shown == "AAAAAAAAAA");
        CHECK(h.notices == 2);
        CHECK(!h.feed.empty() && h.feed.front() == "previous message");
        CHECK(h.book.size() == 2);

        // Relayed offer for 3rd guest (peer 3) stays pinned to selected source 1 (A), while peer 1 gets B and peer 2 gets A.
        CHECK(h.book.offer_for_peer(3) && h.book.offer_for_peer(3)->source == 1 && h.book.offer_for_peer(3)->title == "A");
        CHECK(h.book.offer_for_peer(1) && h.book.offer_for_peer(1)->source == 2 && h.book.offer_for_peer(1)->title == "B");
        CHECK(h.book.offer_for_peer(2) && h.book.offer_for_peer(2)->source == 1 && h.book.offer_for_peer(2)->title == "A");

        // Deliberate switching moves selection to source 2 (B) and updates peer 3's preferred offer.
        CHECK(h.book.select(2));
        CHECK(h.book.selected() && h.book.selected()->source == 2 && h.book.selected()->title == "B");
        CHECK(h.book.offer_for_peer(3) && h.book.offer_for_peer(3)->source == 2);

        // Queued join on source 2 (B) survives an unchanged refresh from source 1 (A).
        void* tokB = h.join.queue_offer(7, *h.book.selected(), {{9, 1, 2}});
        h.on_presence(1, decode_presence(pA));
        CHECK(h.book.selected() && h.book.selected()->source == 2);
        CHECK(h.join.take_offer(tokB, 7, true, h.book));

        // Mission change on source 2 (B -> C) announces ONCE and cancels any queued join for old mission B;
        // repeated C does not re-announce.
        void* tokB2 = h.join.queue_offer(7, *h.book.selected(), {});
        auto uC1 = h.on_presence(2, decode_presence(pC));
        CHECK(uC1.offer_changed && uC1.should_announce && uC1.selection_changed);
        CHECK(h.notices == 3);
        CHECK(!h.join.take_offer(tokB2, 7, true, h.book));
        auto uC2 = h.on_presence(2, decode_presence(pC));
        CHECK(!uC2.offer_changed && !uC2.should_announce && !uC2.selection_changed);
        CHECK(h.notices == 3);

        // Withdrawal of source 2 cancels queued join on source 2, advances selection to valid source 1 (A),
        // and launching the remaining valid offer A succeeds.
        void* tokC = h.join.queue_offer(7, *h.book.selected(), {});
        auto uW = h.on_presence(2, decode_presence(pOff));
        CHECK(uW.offer_changed && uW.selection_changed);
        CHECK(!h.join.take_offer(tokC, 7, true, h.book));
        CHECK(h.book.selected() && h.book.selected()->source == 1 && h.book.selected()->title == "A");
        void* tokA = h.join.queue_offer(7, *h.book.selected(), {{5, 6, 7}});
        CHECK(h.join.take_offer(tokA, 7, true, h.book));
        // Revalidates session generation and connection state.
        void* tokSess = h.join.queue_offer(7, *h.book.selected(), {});
        CHECK(!h.join.take_offer(tokSess, 8, true, h.book));
        void* tokDisc = h.join.queue_offer(8, *h.book.selected(), {});
        CHECK(!h.join.take_offer(tokDisc, 8, false, h.book));
    }

    // 2. Adjacent controls: two guests announcing the SAME mission produce one notice, and withdrawing the
    // queued source still cancels its queued click even when the other source offers the same mission.
    {
        HostHarness h;
        for (int i = 0; i < 5; i++) {
            h.on_presence(1, decode_presence(pA));
            h.on_presence(2, decode_presence(pA));
        }
        CHECK(h.notices == 1);
        CHECK(h.book.size() == 2 && h.book.selected_source() == 1);
        CHECK(h.book.cycle() && h.book.selected_source() == 2);
        CHECK(h.book.cycle() && h.book.selected_source() == 1);

        void* tok1 = h.join.queue_offer(10, *h.book.selected(), {});
        h.on_presence(1, decode_presence(pOff));
        CHECK(!h.join.take_offer(tok1, 10, true, h.book)); // source 1 withdrew
        CHECK(h.book.selected() && h.book.selected()->source == 2);
        void* tok2 = h.join.queue_offer(10, *h.book.selected(), {});
        CHECK(h.join.take_offer(tok2, 10, true, h.book)); // source 2 remains launchable
    }
}

int main()
{
    test_bug2172_multi_source_adventure_invites();
    test_bug2167_vehicle_streaming_rotation_and_coalescing();
    test_bug2154_departed_captain_rescue_filter();
    test_bug2158_paused_collect_handoff();
    test_bug2159_collect_handoff_late_join_replay();
    test_bug2162_move_to_visited_handoff_and_compaction();
    test_bug2178_guest_leader_scenario_mirror_fx();
    test_paused_bring_handoff();
    test_large_bring_departure();
    test_bring_local_delta_between_ticks();
    test_bring_leader_handoff();
    test_saturated_bring_handoff();
    test_bring_welcome_own_holds();
    test_paused_departure();
    test_duplicate_building_death();
    test_compact_multi_act_death();
    test_compact_evicted_baseline();
    test_evicted_run_prefix();
    test_marker_sig();
    test_journal_and_late_join();
    test_actor_pairing_and_expiry();
    test_captain_scale_and_compat();
    test_wire_codecs();
    test_content_identity_and_host_adv();
    test_two_pass_pairing();
    test_unpaired_host_tracker();
    test_queued_extra_destruction();
    test_guest_journal_host_state_gate();
    test_should_guest_restart_for_new_run();
    test_actor_holding_flag_and_anim_batch();
    test_replay_detector_and_goal_clamp();
    test_guest_leader_mission_exit();
    test_deferred_adventure_join();
    test_host_joins_guest_run();
    test_peer_election_without_host();
    test_delta_goals_uncredit_and_deaths();
    test_guest_pause_abort_and_respawn();
    test_ext_wire_codecs();
    test_v0871_pause_compat_echo_and_finiteness();
    test_v0873_bug1737_1738_1740_ga_play();
    test_v0875_bug1789_1790_ga_and_editor_ext();
    test_v0882_bug1816_ga_play_design();
    test_bug2015_2016_party_lives_security_and_handoff();
    test_bug2049_2050_hud_timers_dialog_and_downed();
    test_p0_22_23_gate_unlink_and_ability_hit();
    test_wave2_ga_p1_44_45_46_47();
    test_pass2_ga_play_audit_fixes();
    test_pass3_sga_play_fixes();
    test_pass4_sga15_sga16_ga_play_fixes();
    // Audit 0.8.10: GuestRespawnState with allow_zero_lives transitions cleanly to downed instead of returning false
    {
        adventure::GuestRespawnState grs;
        grs.reset();
        grs.lives_remaining = 0;
        const float p[3] = {1.f, 2.f, 3.f};
        CHECK(grs.on_lethal_hit(10.0, p, nullptr, true));
        CHECK(grs.downed);
        CHECK(!grs.on_lethal_hit(10.5, p, nullptr, true)); // already downed: no duplicate spam
    }
    printf(g_fail ? "adventure_tests: FAILED (%d)\n" : "adventure_tests: ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
