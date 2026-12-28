// Tier 2 Deterministic Multi-Peer Chaos & Protocol Simulator Tests (ASan + UBSan, runs in ~1-2 s).
// Exercises real net::Session + wire codecs + SnapshotReceiver + HostJournal/GuestJournal + world_resume
// across 2..4 peers under shared host-uplink bottlenecks, asymmetric loss, reordering, MTU=1200 hard clamp,
// NAT ephemeral-port rebinds, and 15-fps vs 60-fps asymmetric ticks.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "adventure_logic.h"
#include "cell_logic.h"
#include "mirror_registry.h"
#include "net/interp.h"
#include "net/snapshot_rx.h"
#include "sim_harness.h"
#include "typed_text.h"
#include "wire/adventure.h"
#include "world_resume.h"

static int g_checks = 0, g_fail = 0;
#define CHECK(cond, ...)                                                                                 \
    do {                                                                                                 \
        g_checks++;                                                                                      \
        if (!(cond)) {                                                                                   \
            g_fail++;                                                                                    \
            fprintf(stderr, "FAIL %s:%d: %s", __FILE__, __LINE__, #cond);                                \
            fprintf(stderr, " " __VA_ARGS__);                                                            \
            fprintf(stderr, "\n");                                                                       \
        }                                                                                                \
    } while (0)

static void step_cluster(sim::VirtualRouter& router, std::vector<sim::PeerNode*>& nodes, uint32_t total_ms,
                         uint32_t step_ms = 8, std::function<void(uint32_t)> on_step = nullptr)
{
    uint32_t end = router.now_ms + total_ms;
    while (router.now_ms < end) {
        router.advance(step_ms);
        for (auto* n : nodes)
            n->maybe_tick(router.now_ms);
        if (on_step)
            on_step(router.now_ms);
    }
}

// 1. 4-player concurrent bulk transfer + 20 Hz PLAYER_STATE over shared 1.5 Mbit/s host uplink + burst loss + MTU=1200
static void test_4p_shared_uplink_mtu()
{
    printf("sim: 4p shared 1.5 Mbit/s host uplink + burst loss + MTU=1200\n");
    sim::VirtualRouter router(101);
    router.host_up = {45, 20, 0.01, 0.01, 0.05, 35, 10000, 1500, 0.20, 1500, 128 * 1024, net::kMaxPacket};
    router.guest_up = {45, 15, 0.01, 0.00, 0.03, 30, 0, 0, 0.0, 20000, 128 * 1024, net::kMaxPacket};

    sim::PeerNode host(router, 16);
    sim::PeerNode g1(router, 16), g2(router, 33), g3(router, 66); // 60 fps, 30 fps, 15 fps guests
    std::vector<sim::PeerNode*> all = {&host, &g1, &g2, &g3};

    std::string err;
    CHECK(host.sess.host(47810, "Alice", err), "host failed: %s", err.c_str());
    CHECK(g1.sess.join("127.0.0.1:47810", "Bob", err));
    CHECK(g2.sess.join("127.0.0.1:47810", "Carol", err));
    CHECK(g3.sess.join("127.0.0.1:47810", "Dave", err));

    std::set<uint32_t> chunk_ids_rx[3];
    int chunk_dups_rx[3] = {0, 0, 0};
    int pstate_rx[3] = {0, 0, 0};
    sim::PeerNode* guests[3] = {&g1, &g2, &g3};
    for (int i = 0; i < 3; i++) {
        guests[i]->sess.cb.custom = [&, i](uint8_t type, uint8_t, net::Reader& r) {
            if (type == net::MSG_WORLD_CHUNK) {
                uint32_t cid = r.u32();
                if (r.ok()) {
                    if (!chunk_ids_rx[i].insert(cid).second)
                        chunk_dups_rx[i]++;
                }
            }
        };
        guests[i]->sess.cb.player_state = [&, i](const net::PlayerState&) {
            pstate_rx[i]++;
        };
    }

    // Wait for all 3 guests to connect
    step_cluster(router, all, 3000, 16);
    CHECK(host.sess.players().size() == 4, "expected 4 players, got %zu", host.sess.players().size());

    // Push 240 x 1024-byte reliable chunks (~240 KB per guest = 720 KB total through shared 1.5 Mbit/s uplink)
    // while simultaneously streaming true 20 Hz unreliable PLAYER_STATE via real net::state_due() (BUG-1994).
    int sent_chunks = 0;
    int pstate_tx = 0;
    double last_pstate_s = (double)router.now_ms / 1000.0;
    step_cluster(router, all, 20000, 16, [&](uint32_t now) {
        if (sent_chunks < 240) {
            for (int k = 0; k < 2 && sent_chunks < 240; k++, sent_chunks++) {
                net::Writer chunk_w;
                chunk_w.u32((uint32_t)sent_chunks);
                chunk_w.data.resize(1024, 0x5A);
                for (const auto& p : host.sess.players())
                    if (p.id != 0)
                        host.sess.send_reliable_to(p.id, net::MSG_WORLD_CHUNK, chunk_w);
            }
        }
        double now_s = (double)now / 1000.0;
        if (net::state_due(now_s, last_pstate_s)) {
            pstate_tx++;
            net::PlayerState ps{};
            ps.id = 0;
            ps.mode = 0x01654C02u;
            ps.pos = {10.f, 20.f, 30.f};
            host.sess.send_state(ps);
        }
    });

    // 20 s at 20 Hz with real net::state_due() produces 400 sends (previously 313 due to 16 ms + 50 ms = 64 ms drift).
    CHECK(pstate_tx >= 398 && pstate_tx <= 402, "expected ~400 20Hz state sends in 20s, got %d", pstate_tx);
    for (int i = 0; i < 3; i++) {
        CHECK(chunk_ids_rx[i].size() == 240, "guest %d got %zu/240 unique chunks", i + 1, chunk_ids_rx[i].size());
        CHECK(chunk_dups_rx[i] == 0, "guest %d applied %d duplicate reliable chunks", i + 1, chunk_dups_rx[i]);
        bool all_ids_ok = true;
        for (uint32_t cid = 0; cid < 240; cid++)
            if (!chunk_ids_rx[i].count(cid))
                all_ids_ok = false;
        CHECK(all_ids_ok, "guest %d missing specific chunk IDs in 0..239", i + 1);
        CHECK(pstate_rx[i] >= 200, "guest %d got too few player states (%d)", i + 1, pstate_rx[i]);
    }
    CHECK(router.stats.dropped_mtu == 0, "MTU violations: %llu (max=%u)",
          (unsigned long long)router.stats.dropped_mtu, router.stats.max_datagram);
    CHECK(router.stats.max_datagram <= net::kMaxPacket, "max datagram %u > %zu", router.stats.max_datagram,
          net::kMaxPacket);
    CHECK(host.sess.players().size() == 4, "guest dropped during 4p bulk share");
}

// 2. Tribe/Civ SnapshotReceiver under 20% UDP chunk reordering + duplication across true 4p (host + 3 guests):
// sweeps MUST complete with exact entity IDs and zero duplicate cycle sweeps (BUG-1994).
static void test_snapshot_rx_reordering_4p()
{
    printf("sim: 4p Tribe/Civ SnapshotReceiver under 20%% chunk reordering + duplication\n");
    sim::VirtualRouter router(202);
    router.host_up = {30, 20, 0.01, 0.03, 0.20, 50, 0, 0, 0.0, 0, 0, net::kMaxPacket};
    router.guest_up = {30, 10, 0.01, 0.0, 0.05, 25, 0, 0, 0.0, 0, 0, net::kMaxPacket};

    sim::PeerNode host(router, 16);
    sim::PeerNode g1(router, 16), g2(router, 33), g3(router, 66);
    std::vector<sim::PeerNode*> all = {&host, &g1, &g2, &g3};
    std::string err;
    CHECK(host.sess.host(47810, "Alice", err));
    CHECK(g1.sess.join("127.0.0.1:47810", "Bob", err));
    CHECK(g2.sess.join("127.0.0.1:47810", "Carol", err));
    CHECK(g3.sess.join("127.0.0.1:47810", "Dave", err));
    step_cluster(router, all, 2000, 16);
    CHECK(host.sess.players().size() == 4, "expected 4 players in reorder test, got %zu", host.sess.players().size());

    net::SnapshotReceiver<uint16_t> rx[3]; // default policy: complete_on_last = false (Tribe/Civ fix!)
    std::map<uint16_t, int> live[3];
    std::set<uint16_t> swept_cycles[3];
    int dup_sweeps[3] = {0, 0, 0};
    int sweeps[3] = {0, 0, 0};
    sim::PeerNode* gs[3] = {&g1, &g2, &g3};
    for (int i = 0; i < 3; i++) {
        gs[i]->sess.cb.custom = [&, i](uint8_t type, uint8_t, net::Reader& r) {
            if (type != net::MSG_TRIBE_STATE)
                return;
            uint16_t cyc = r.u16();
            uint8_t ch = r.u8();
            uint8_t chs = r.u8();
            uint8_t n = r.u8();
            if (!r.ok() || !rx[i].begin(cyc, ch, chs))
                return;
            for (int k = 0; k < n && r.ok(); k++) {
                uint16_t id = r.u16();
                if (r.ok()) {
                    rx[i].saw(id);
                    live[i][id] = 1;
                }
            }
            if (rx[i].end(r.ok())) {
                sweeps[i]++;
                if (!swept_cycles[i].insert(cyc).second)
                    dup_sweeps[i]++;
                for (auto it = live[i].begin(); it != live[i].end();) {
                    if (!rx[i].seen(it->first))
                        it = live[i].erase(it);
                    else
                        ++it;
                }
            }
        };
    }

    // Send 40 cycles of 4 chunks each (16 entities IDs 1..16 in cycles 1..20, then 8 entities IDs 1..8 in cycles 21..40)
    uint16_t cycle = 0;
    uint32_t next_snap = router.now_ms;
    step_cluster(router, all, 10000, 16, [&](uint32_t now) {
        if (cycle < 40 && now >= next_snap) {
            next_snap += 200;
            cycle++;
            int count = cycle <= 20 ? 16 : 8;
            for (uint8_t c = 0; c < 4; c++) {
                net::Writer w;
                w.u16(cycle);
                w.u8(c);
                w.u8(4);
                int per = count / 4;
                w.u8((uint8_t)per);
                for (int k = 0; k < per; k++)
                    w.u16((uint16_t)(c * per + k + 1));
                for (const auto& p : host.sess.players())
                    if (p.id != 0)
                        host.sess.send_unreliable_to(p.id, net::MSG_TRIBE_STATE, w);
            }
        }
    });

    CHECK(cycle == 40, "expected 40 snapshot cycles sent, got %u", (unsigned)cycle);
    CHECK(router.stats.reordered > 10, "expected reordering to trigger, got %llu",
          (unsigned long long)router.stats.reordered);
    for (int i = 0; i < 3; i++) {
        CHECK(sweeps[i] >= 30, "guest %d completed only %d/40 reordered cycles", i + 1, sweeps[i]);
        CHECK(dup_sweeps[i] == 0, "guest %d swept %d duplicate cycles", i + 1, dup_sweeps[i]);
        CHECK(live[i].size() == 8, "guest %d leaked ghost entities after sweep: live=%zu", i + 1, live[i].size());
        bool exact_ids = true;
        for (uint16_t id = 1; id <= 8; id++)
            if (!live[i].count(id))
                exact_ids = false;
        for (uint16_t id = 9; id <= 16; id++)
            if (live[i].count(id))
                exact_ids = false;
        CHECK(exact_ids, "guest %d live entity set != {1..8}", i + 1);
    }
}

// 3. Galactic Adventures 60-actor K_ACTORS MTU check + HostJournal/GuestJournal late-join replay
static void test_ga_60_actors_and_late_join()
{
    printf("sim: GA 60-actor K_ACTORS batching (MTU=1200) + journal late-join\n");
    sim::VirtualRouter router(303);
    router.host_up = {35, 15, 0.02, 0.0, 0.05, 30, 0, 0, 0.0, 0, 0, net::kMaxPacket};
    router.guest_up = {35, 15, 0.02, 0.0, 0.05, 30, 0, 0, 0.0, 0, 0, net::kMaxPacket};

    sim::PeerNode host(router, 16);
    sim::PeerNode guest(router, 16);
    std::vector<sim::PeerNode*> all = {&host, &guest};
    std::string err;
    CHECK(host.sess.host(47810, "Alice", err));
    CHECK(guest.sess.join("127.0.0.1:47810", "Bob", err));
    step_cluster(router, all, 1500, 16);

    wire::Key3 mission{{0x69D33EE1u, 0x366A930Du, 0xF7B14965u}};
    adventure::HostJournal hj;
    hj.start_run(mission, 0xCAFE0001u, 0);
    const adventure::JournalEntry* e2 = nullptr;
    wire::adventure::GoalData gd;
    gd.act = 0; gd.slot = 0; gd.kind = 1; gd.required = 1; gd.count = 1;
    CHECK(hj.commit_goal(gd) != nullptr);
    CHECK(hj.commit_act(1, &e2) == adventure::HostJournal::ActResult::Committed);

    adventure::GuestJournal gj;
    int actor_batches_rx = 0, actors_rx = 0;
    std::set<uint32_t> actor_keys_rx;
    guest.sess.cb.custom = [&](uint8_t type, uint8_t, net::Reader& r) {
        if (type != net::MSG_ADVENTURE)
            return;
        uint8_t kind = r.u8();
        if (kind == wire::adventure::K_ACTORS) {
            wire::adventure::ActorBatch b;
            if (b.read(r)) {
                actor_batches_rx++;
                actors_rx += (int)b.actors.size();
                for (const auto& a : b.actors)
                    actor_keys_rx.insert(a.host_key);
            }
        } else if (kind == wire::adventure::K_WELCOME) {
            wire::adventure::Welcome w;
            if (w.read(r))
                gj.on_welcome(w.hdr.mission, w.hdr.run_id, w.act, w.state, w.seq);
        } else if (kind == wire::adventure::K_COMMIT) {
            wire::adventure::Commit c;
            if (c.read(r)) {
                adventure::JournalEntry je;
                je.seq = c.seq; je.kind = adventure::EntryKind::Goal; je.goal = c.goal;
                gj.enqueue(je);
            }
        } else if (kind == wire::adventure::K_ACT) {
            wire::adventure::ActChange ac;
            if (ac.read(r)) {
                adventure::JournalEntry je;
                je.seq = ac.seq; je.kind = adventure::EntryKind::Act; je.act = ac.act;
                gj.enqueue(je);
            }
        }
    };

    // Host sends K_WELCOME + journal replay + 10 frames of 60 actors batched by kMaxActorsPerBatch (16)
    {
        net::Writer w;
        w.u8(wire::adventure::K_WELCOME);
        wire::adventure::Welcome wm{{mission, hj.run_id}, 0, hj.current_act, 3, hj.next_seq};
        wm.write(w);
        host.sess.send_reliable_to(1, net::MSG_ADVENTURE, w);
        for (const auto& je : hj.entries_after(0)) {
            net::Writer ew;
            if (je.kind == adventure::EntryKind::Goal) {
                ew.u8(wire::adventure::K_COMMIT);
                wire::adventure::Commit{{mission, hj.run_id}, je.seq, je.goal}.write(ew);
            } else if (je.kind == adventure::EntryKind::Act) {
                ew.u8(wire::adventure::K_ACT);
                wire::adventure::ActChange{{mission, hj.run_id}, je.seq, je.act}.write(ew);
            }
            host.sess.send_reliable_to(1, net::MSG_ADVENTURE, ew);
        }
    }

    int ticks_sent = 0;
    uint32_t next_tx = router.now_ms;
    step_cluster(router, all, 2500, 16, [&](uint32_t now) {
        if (ticks_sent < 10 && now >= next_tx) {
            next_tx += 100;
            ticks_sent++;
            for (int base = 0; base < 60; base += wire::adventure::kMaxActorsPerBatch) {
                wire::adventure::ActorBatch b;
                b.hdr = {mission, hj.run_id};
                b.time_ms = now;
                int end = std::min(60, base + (int)wire::adventure::kMaxActorsPerBatch);
                for (int k = base; k < end; k++) {
                    wire::adventure::ActorSample s;
                    s.host_key = (uint32_t)(100 + k);
                    s.marker_hash = (uint32_t)(0x1000 + k);
                    s.class_id = k;
                    s.hp = 100.f; s.max_hp = 100.f;
                    b.actors.push_back(s);
                }
                net::Writer w;
                w.u8(wire::adventure::K_ACTORS);
                b.write(w);
                host.sess.send_unreliable_to(1, net::MSG_ADVENTURE, w);
            }
        }
    });

    CHECK(router.stats.dropped_mtu == 0, "GA K_ACTORS hit MTU drop: %llu", (unsigned long long)router.stats.dropped_mtu);
    CHECK(actor_batches_rx >= 30, "expected >=30 GA actor batches, got %d (actors=%d)", actor_batches_rx, actors_rx);
    CHECK(actor_keys_rx.size() == 60, "expected all 60 distinct GA actor keys 100..159, got %zu", actor_keys_rx.size());
    bool ga_keys_ok = true;
    for (uint32_t k = 100; k < 160; k++)
        if (!actor_keys_rx.count(k))
            ga_keys_ok = false;
    CHECK(ga_keys_ok, "GA actor keys outside expected 100..159 set");
    auto a1 = gj.next_action(0, 3);
    CHECK(a1.kind == adventure::GuestJournal::ActionKind::ApplyGoal, "expected ApplyGoal first");
    auto a2 = gj.next_action(0, 3);
    CHECK(a2.kind == adventure::GuestJournal::ActionKind::JumpToAct && a2.target_act == 1, "expected JumpToAct(1)");
}

// 4. NAT ephemeral-port rebind mid-session + rejoin_token recovery + churn
static void test_nat_rebind_and_churn()
{
    printf("sim: NAT ephemeral-port rebind & rejoin_token recovery\n");
    sim::VirtualRouter router(404);
    router.host_up = {20, 5, 0.0, 0.0, 0.0, 0, 0, 0, 0.0, 0, 0, net::kMaxPacket};
    router.guest_up = router.host_up;

    sim::PeerNode host(router, 16);
    sim::PeerNode guest(router, 16);
    host.sess.timeout_ms = 3000;
    guest.sess.timeout_ms = 3000;
    guest.sess.rejoin_token = 0xDEADBEEFCAFE1234ull;
    std::vector<sim::PeerNode*> all = {&host, &guest};

    std::string err;
    CHECK(host.sess.host(47810, "Alice", err));
    CHECK(guest.sess.join("127.0.0.1:47810", "Bob", err));
    step_cluster(router, all, 1000, 16);
    CHECK(host.sess.players().size() == 2);

    // Rebind guest's NAT source port mid-session!
    uint16_t old_port = guest.transport->local_port();
    uint16_t new_port = guest.transport->nat_rebind();
    CHECK(new_port != 0 && new_port != old_port);

    // Host ignores non-HELLO packets from unknown endpoint until timeout fires cleanly
    step_cluster(router, all, 4500, 16);
    CHECK(host.sess.players().size() == 1, "host should evict stale NAT peer cleanly, got %zu",
          host.sess.players().size());
    CHECK(guest.sess.role() == net::Role::None, "guest should disconnect after NAT blackout");

    // Rejoin with the same rejoin_token succeeds cleanly with 0 zombie peers
    CHECK(guest.sess.join("127.0.0.1:47810", "Bob", err));
    step_cluster(router, all, 1000, 16);
    CHECK(host.sess.players().size() == 2, "rejoin after NAT rebind failed, players=%zu", host.sess.players().size());
}

// 5. Cell warm reconnect exhaustive matrix: HostLedger wrap (> kMaxReceipts=32) + all reject reasons
static void test_cell_warm_resume_matrix()
{
    printf("sim: Cell warm_resume HostLedger wrap (>32) & reject reasons\n");
    world_resume::HostLedger ledger;
    auto mk = [](uint64_t r) {
        world_resume::HostEntry e;
        e.receipt = r;
        e.slot_key = "Game0/PlanetA";
        e.world_id = 0x1111u;
        e.stage_epoch = 1;
        e.slot_mtime = 5000;
        e.save_gen = 5;
        e.food_total = 100; // tier 2
        e.transfer_world_id = 0x2222u;
        return e;
    };
    ledger.record(mk(100));
    for (int i = 1; i <= 40; i++)
        ledger.record(mk(100u + (uint64_t)i));

    world_resume::HostQuery q;
    q.enabled = true;
    q.mode = world_resume::kCellMode;
    q.slot_key = "Game0/PlanetA";
    q.world_id = 0x1111u;
    q.stage_epoch = 1;
    q.slot_mtime = 5000;
    q.save_gen = 5;
    q.check_food_tier = true;
    q.cur_food_total = 150; // tier 2

    // Oldest receipt 100 must now be rejected (evicted from 32-entry ring)
    auto check_old = ledger.validate(100, q);
    CHECK(!check_old.ok && check_old.reason == world_resume::RejectReason::UnknownReceipt);
    // Latest receipt 140 must succeed
    auto check_ok = ledger.validate(140, q);
    CHECK(check_ok.ok);
    // Tier divergence (>=2 tiers) must reject (BUG-0869)
    auto q_tier = q;
    q_tier.cur_food_total = 450; // tier 5 vs tier 2
    auto check_tier = ledger.validate(140, q_tier);
    CHECK(!check_tier.ok && check_tier.reason == world_resume::RejectReason::TierDiverged);
    // Save occurred (save_gen bumped) must reject
    auto q_saved = q;
    q_saved.save_gen = 6;
    auto check_saved = ledger.validate(140, q_saved);
    CHECK(!check_saved.ok && check_saved.reason == world_resume::RejectReason::SaveOccurred);
    // Save in flight must reject
    auto q_inflight = q;
    q_inflight.save_in_flight = true;
    auto check_inflight = ledger.validate(140, q_inflight);
    CHECK(!check_inflight.ok && check_inflight.reason == world_resume::RejectReason::SaveInFlight);
}

// 6. 20-seed randomized 4p chaos sweep (asymmetric FPS 15/30/60, bursts, reordering, MTU=1200)
static void test_20seed_4p_chaos_sweep()
{
    printf("sim: 20-seed 4p randomized chaos sweep (15/30/60 fps, bursts, reorder, MTU=1200)\n");
    for (uint64_t seed = 1; seed <= 20; seed++) {
        sim::VirtualRouter router(1000 + seed);
        router.host_up = {25 + (uint32_t)(seed % 40), 15, 0.02, 0.01, 0.10, 30, 4000, 600, 0.25, 2500, 128 * 1024, net::kMaxPacket};
        router.guest_up = {25 + (uint32_t)(seed % 30), 10, 0.02, 0.01, 0.05, 20, 0, 0, 0.0, 10000, 128 * 1024, net::kMaxPacket};

        sim::PeerNode host(router, 16);
        sim::PeerNode g1(router, 16), g2(router, 33), g3(router, 66);
        std::vector<sim::PeerNode*> all = {&host, &g1, &g2, &g3};
        std::string err;
        CHECK(host.sess.host(47810, "Host", err));
        CHECK(g1.sess.join("127.0.0.1:47810", "G1", err));
        CHECK(g2.sess.join("127.0.0.1:47810", "G2", err));
        CHECK(g3.sess.join("127.0.0.1:47810", "G3", err));

        std::set<std::string> rel_seen[3];
        int rel_dups[3] = {0, 0, 0};
        sim::PeerNode* gs[3] = {&g1, &g2, &g3};
        for (int i = 0; i < 3; i++) {
            gs[i]->sess.cb.chat = [&, i](uint8_t, const std::string& msg) {
                if (!rel_seen[i].insert(msg).second)
                    rel_dups[i]++;
            };
        }
        step_cluster(router, all, 1500, 16);
        CHECK(host.sess.players().size() == 4, "seed %llu: join failed (%zu)", (unsigned long long)seed,
              host.sess.players().size());

        for (int k = 0; k < 25; k++) {
            host.sess.send_chat("chaos-msg-" + std::to_string(k));
            step_cluster(router, all, 80, 16);
        }
        step_cluster(router, all, 2500, 16);
        for (int i = 0; i < 3; i++) {
            CHECK(rel_seen[i].size() == 25, "seed %llu guest %d got %zu/25 unique reliable msgs",
                  (unsigned long long)seed, i + 1, rel_seen[i].size());
            CHECK(rel_dups[i] == 0, "seed %llu guest %d applied %d duplicate chat msgs", (unsigned long long)seed,
                  i + 1, rel_dups[i]);
            bool all_chat_ok = true;
            for (int k = 0; k < 25; k++)
                if (!rel_seen[i].count("chaos-msg-" + std::to_string(k)))
                    all_chat_ok = false;
            CHECK(all_chat_ok, "seed %llu guest %d missing specific chat message IDs", (unsigned long long)seed, i + 1);
        }
        CHECK(router.stats.dropped_mtu == 0, "seed %llu MTU drop!", (unsigned long long)seed);
    }
}

// 7. BUG-2129: reliable chat and gameplay updates must make progress during continuous Cell snapshots
// using the real split frame order: update_receive -> stage enqueue -> send_state -> flush_now.
static void test_bug2129_cell_snapshot_reliable_progress()
{
    printf("sim: BUG-2129 reliable progress during continuous Cell snapshots\n");
    struct CaseResult {
        uint32_t long_chat_during = 0;
        uint32_t short_chat_during = 0;
        uint32_t food_during = 0;
        uint32_t food_after = 0;
        uint32_t sustained_during = 0;
        uint32_t dups = 0;
        uint32_t poses = 0;
        uint32_t chunks = 0;
        uint32_t max_rel_latency_ms = 0;
        uint32_t max_pending_during = 0;
        uint64_t mtu_drops = 0;
    };

    auto run_case = [&](const char* label, int num_guests, int cells, unsigned cjk_chars, int dt, bool sustained,
                        bool lossy, bool bottleneck_1500k) -> std::vector<CaseResult> {
        sim::VirtualRouter router(2129u + (uint64_t)cells + (uint64_t)num_guests * 17u + (uint64_t)dt);
        if (bottleneck_1500k) {
            router.host_up = {35, 10, 0.01, 0.0, 0.02, 20, 0, 0, 0.0, 1500, 128 * 1024, net::kMaxPacket};
            router.guest_up = {35, 10, 0.01, 0.0, 0.02, 20, 0, 0, 0.0, 10000, 128 * 1024, net::kMaxPacket};
        } else if (lossy) {
            router.host_up = {25, 8, 0.03, 0.0, 0.02, 15, 0, 0, 0.0, 0, 128 * 1024, net::kMaxPacket};
            router.guest_up = {25, 8, 0.03, 0.0, 0.02, 15, 0, 0, 0.0, 0, 128 * 1024, net::kMaxPacket};
        }

        sim::PeerNode host(router, (uint32_t)dt);
        std::vector<std::unique_ptr<sim::PeerNode>> guests;
        std::string err;
        CHECK(host.sess.host(47810, "Host", err), "%s: host failed: %s", label, err.c_str());
        for (int g = 0; g < num_guests; g++) {
            guests.push_back(std::make_unique<sim::PeerNode>(router, (uint32_t)dt));
            CHECK(guests.back()->sess.join("127.0.0.1:47810", "Guest" + std::to_string(g + 1), err),
                  "%s: guest %d join failed", label, g + 1);
        }
        for (int i = 0; i < 40; i++) {
            router.advance((uint32_t)dt);
            host.sess.update();
            bool all_conn = true;
            for (auto& g : guests) {
                g->sess.update();
                if (!g->sess.connected())
                    all_conn = false;
            }
            if (all_conn && i >= 10)
                break;
        }
        CHECK(host.sess.players().size() == (size_t)(num_guests + 1), "%s: expected %d players, got %zu", label,
              num_guests + 1, host.sess.players().size());

        unsigned typed = 0;
        bool enter = false;
        std::string long_msg =
            typed_text::apply("", std::u16string(cjk_chars, u'\u65E5') + u"\r", 120, enter, typed);
        CHECK(enter && typed == cjk_chars && long_msg.size() == cjk_chars * 3u, "%s: typed_text size mismatch", label);

        struct RxTrack {
            uint32_t long_chat = 0;
            uint32_t short_chat = 0;
            std::set<uint32_t> food_ids;
            std::set<uint32_t> sustained_ids;
            uint32_t dups = 0;
            uint32_t poses = 0;
            uint32_t chunks = 0;
            uint32_t max_rel_latency_ms = 0;
            uint32_t max_pending = 0;
        };
        std::vector<RxTrack> rx((size_t)num_guests);
        uint32_t long_sent_ms = router.now_ms;
        uint32_t short_sent_ms = 0;

        for (int g = 0; g < num_guests; g++) {
            guests[g]->sess.cb.chat = [&, g](uint8_t, const std::string& msg) {
                if (msg == long_msg) {
                    if (rx[g].long_chat > 0)
                        rx[g].dups++;
                    rx[g].long_chat++;
                    rx[g].max_rel_latency_ms = std::max(rx[g].max_rel_latency_ms, router.now_ms - long_sent_ms);
                } else if (msg == "Hi") {
                    if (rx[g].short_chat > 0)
                        rx[g].dups++;
                    rx[g].short_chat++;
                    rx[g].max_rel_latency_ms = std::max(rx[g].max_rel_latency_ms, router.now_ms - short_sent_ms);
                }
            };
            guests[g]->sess.cb.player_state = [&, g](const net::PlayerState&) { rx[g].poses++; };
            guests[g]->sess.cb.custom = [&, g](uint8_t t, uint8_t, net::Reader& r) {
                if (t == net::MSG_CELL_STATE) {
                    rx[g].chunks++;
                } else if (t == net::MSG_CELL_FOOD) {
                    uint32_t seq = r.u32();
                    uint32_t sent_ms = r.u32();
                    if (r.ok()) {
                        if (!rx[g].food_ids.insert(seq).second)
                            rx[g].dups++;
                        rx[g].max_rel_latency_ms = std::max(rx[g].max_rel_latency_ms, router.now_ms - sent_ms);
                    }
                } else if (t == net::MSG_CELL_EAT) {
                    uint32_t seq = r.u32();
                    uint32_t sent_ms = r.u32();
                    if (r.ok()) {
                        if (!rx[g].sustained_ids.insert(seq).second)
                            rx[g].dups++;
                        rx[g].max_rel_latency_ms = std::max(rx[g].max_rel_latency_ms, router.now_ms - sent_ms);
                    }
                }
            };
        }

        // Enqueue the 300B UTF-8 host chat right as streaming begins (matches perf-pace.cpp)
        host.sess.send_chat(long_msg);

        std::vector<cell_logic::LinkPace> paces((size_t)num_guests);
        std::vector<uint64_t> cellbytes((size_t)num_guests, 0);
        net::PlayerState st{};
        st.mode = 0x01654C00u;
        st.pos = {77.f, 0.f, 1.f};
        uint32_t prev_snap_ms = 0;
        uint32_t food_seq = 0;
        uint32_t sustained_seq = 0;
        const int nframes = 10000 / dt;
        const int food_period = 2100 / dt;
        const int sky_period = 1100 / dt;

        for (int i = 0; i < nframes; i++) {
            router.advance((uint32_t)dt);
            // Real split frame order: update_receive -> stage enqueue -> send_state -> flush_now
            host.sess.update_receive();
            if (i == 1000 / dt) {
                short_sent_ms = router.now_ms;
                host.sess.send_chat("Hi");
            }
            if (i % food_period == 0) {
                food_seq++;
                for (int g = 0; g < num_guests; g++) {
                    uint8_t gid = guests[g]->sess.my_id();
                    net::Writer f;
                    f.u32(food_seq);
                    f.u32(router.now_ms);
                    f.data.resize(21, 0x33);
                    host.sess.send_reliable_to(gid, net::MSG_CELL_FOOD, f);
                }
            }
            if (sustained && i >= 1 && i <= 40) {
                sustained_seq++;
                for (int g = 0; g < num_guests; g++) {
                    uint8_t gid = guests[g]->sess.my_id();
                    net::Writer sw;
                    sw.u32(sustained_seq);
                    sw.u32(router.now_ms);
                    sw.data.resize(128, 0x44);
                    host.sess.send_reliable_to(gid, net::MSG_CELL_EAT, sw);
                }
            }
            if (i % sky_period == 0) {
                for (int g = 0; g < num_guests; g++) {
                    uint8_t gid = guests[g]->sess.my_id();
                    net::Writer sky;
                    sky.data.resize(16, 0x11);
                    host.sess.send_unreliable_to(gid, net::MSG_WORLD_TIME, sky);
                }
            }
            if ((router.now_ms - prev_snap_ms) >= 100u) {
                double snap_dt = prev_snap_ms ? (double)(router.now_ms - prev_snap_ms) / 1000.0 : 0.1;
                prev_snap_ms = router.now_ms;
                for (int g = 0; g < num_guests; g++) {
                    uint8_t gid = guests[g]->sess.my_id();
                    net::Connection* conn = host.sess.conn_to(gid);
                    if (!conn)
                        continue;
                    paces[g].observe((double)router.now_ms / 1000.0, conn->stats.packets_sent, conn->stats.lost,
                                     cellbytes[g]);
                    paces[g].refill(snap_dt);
                    int count = paces[g].round_cells(std::min(900, cells));
                    if (!lossy && !bottleneck_1500k)
                        CHECK(count == cells && !paces[g].limited(), "%s: unexpected pace limit count=%d", label, count);
                    for (int k = 0; k < count && paces[g].may_send(); k += 14) {
                        net::Writer w;
                        w.data.resize((size_t)(9 + 63 * std::min(14, count - k)), 0x22);
                        paces[g].spent(w.size() + 4);
                        cellbytes[g] += w.size() + 4;
                        CHECK(host.sess.send_unreliable_to(gid, net::MSG_CELL_STATE, w), "%s: send cell chunk failed",
                              label);
                    }
                }
            }
            host.sess.send_state(st);
            host.sess.flush_now();
            for (int g = 0; g < num_guests; g++) {
                uint8_t gid = guests[g]->sess.my_id();
                rx[g].max_pending = std::max(rx[g].max_pending, (uint32_t)host.sess.pending_to(gid));
                guests[g]->sess.update();
            }
        }

        std::vector<CaseResult> res((size_t)num_guests);
        for (int g = 0; g < num_guests; g++) {
            res[g].long_chat_during = rx[g].long_chat;
            res[g].short_chat_during = rx[g].short_chat;
            res[g].food_during = (uint32_t)rx[g].food_ids.size();
            res[g].sustained_during = (uint32_t)rx[g].sustained_ids.size();
            res[g].poses = rx[g].poses;
            res[g].chunks = rx[g].chunks;
            res[g].max_rel_latency_ms = rx[g].max_rel_latency_ms;
            res[g].max_pending_during = rx[g].max_pending;
            res[g].mtu_drops = router.stats.dropped_mtu;
        }
        // Drain briefly after streaming stops to confirm no permanently lost reliable items under loss/bottleneck
        for (int i = 0; i < 20; i++) {
            router.advance((uint32_t)dt);
            host.sess.update();
            for (auto& g : guests)
                g->sess.update();
        }
        for (int g = 0; g < num_guests; g++) {
            res[g].food_after = (uint32_t)rx[g].food_ids.size();
            res[g].dups = rx[g].dups;
            res[g].mtu_drops = router.stats.dropped_mtu;
        }
        printf("  %-26s g0: long=%u short=%u food=%u/%u sust=%u poses=%u chunks=%u max_lat=%ums max_pend=%u dups=%u\n",
               label, res[0].long_chat_during, res[0].short_chat_during, res[0].food_during, res[0].food_after,
               res[0].sustained_during, res[0].poses, res[0].chunks, res[0].max_rel_latency_ms,
               res[0].max_pending_during, res[0].dups);
        return res;
    };

    // Primary failing cases on baseline: 125 ms/frame x 10 s, 300B UTF-8 chat + short chat + 5 food
    for (int cells : {588, 900}) {
        for (int ng : {1, 3}) {
            std::string lbl = std::to_string(cells) + "c_" + std::to_string(ng + 1) + "p_125ms_300B";
            auto rs = run_case(lbl.c_str(), ng, cells, 100, 125, false, false, false);
            for (int g = 0; g < ng; g++) {
                CHECK(rs[g].long_chat_during == 1, "%s g%d: long chat stalled (%u)", lbl.c_str(), g,
                      rs[g].long_chat_during);
                CHECK(rs[g].short_chat_during == 1, "%s g%d: short chat stalled (%u)", lbl.c_str(), g,
                      rs[g].short_chat_during);
                CHECK(rs[g].food_during == 5, "%s g%d: food stalled during stream (%u/5)", lbl.c_str(), g,
                      rs[g].food_during);
                CHECK(rs[g].dups == 0, "%s g%d: duplicates=%u", lbl.c_str(), g, rs[g].dups);
                CHECK(rs[g].mtu_drops == 0, "%s g%d: mtu_drops=%llu", lbl.c_str(), g,
                      (unsigned long long)rs[g].mtu_drops);
                CHECK(rs[g].poses == 80, "%s g%d: expected 80 poses, got %u", lbl.c_str(), g, rs[g].poses);
                if (cells == 900)
                    CHECK(rs[g].chunks == 5200, "%s g%d: expected 5200 chunks, got %u", lbl.c_str(), g, rs[g].chunks);
                else
                    CHECK(rs[g].chunks == 3360, "%s g%d: expected 3360 chunks, got %u", lbl.c_str(), g, rs[g].chunks);
                CHECK(rs[g].max_rel_latency_ms <= 500, "%s g%d: high rel latency %ums", lbl.c_str(), g,
                      rs[g].max_rel_latency_ms);
            }
        }
    }

    // Controls: 240B chat, 250 cells, 66 ms frames
    {
        auto r240 = run_case("ctrl_900c_2p_125ms_240B", 1, 900, 80, 125, false, false, false);
        CHECK(r240[0].long_chat_during == 1 && r240[0].short_chat_during == 1 && r240[0].food_during == 5 &&
              r240[0].dups == 0 && r240[0].poses == 80 && r240[0].chunks == 5200);
        auto r250 = run_case("ctrl_250c_2p_125ms_300B", 1, 250, 100, 125, false, false, false);
        CHECK(r250[0].long_chat_during == 1 && r250[0].short_chat_during == 1 && r250[0].food_during == 5 &&
              r250[0].dups == 0 && r250[0].poses == 80);
        auto r66 = run_case("ctrl_900c_2p_66ms_300B", 1, 900, 100, 66, false, false, false);
        CHECK(r66[0].long_chat_during == 1 && r66[0].short_chat_during == 1 && r66[0].food_during == 5 &&
              r66[0].dups == 0);
    }

    // Sustained reliable traffic during continuous 900-cell snapshots
    {
        auto rs = run_case("sustained_900c_2p_125ms", 1, 900, 100, 125, true, false, false);
        CHECK(rs[0].long_chat_during == 1 && rs[0].short_chat_during == 1 && rs[0].food_during == 5);
        CHECK(rs[0].sustained_during == 40, "sustained reliable stalled (%u/40)", rs[0].sustained_during);
        CHECK(rs[0].dups == 0 && rs[0].poses == 80 && rs[0].chunks == 5200 && rs[0].mtu_drops == 0);
    }

    // Lossy link (3% packet loss) + continuous 900-cell snapshots
    {
        auto rs = run_case("loss3pct_900c_2p_125ms", 1, 900, 100, 125, false, true, false);
        CHECK(rs[0].long_chat_during == 1 && rs[0].short_chat_during == 1 && rs[0].food_during == 5 &&
              rs[0].dups == 0 && rs[0].mtu_drops == 0);
    }

    // Shared 1.5 Mbit/s host uplink bottleneck + continuous Cell snapshots + reliable traffic
    // (2p 900 cells = ~3.7 Mbit/s offered load, 4p 250 cells = ~3.1 Mbit/s offered load, both >2x bottleneck)
    {
        auto r2 = run_case("bottleneck1500k_2p_900c", 1, 900, 100, 125, false, false, true);
        CHECK(r2[0].long_chat_during == 1 && r2[0].short_chat_during == 1 && r2[0].food_after == 5 &&
              r2[0].food_during >= 4 && r2[0].dups == 0 && r2[0].mtu_drops == 0,
              "bottleneck 2p: long=%u short=%u food=%u/%u dups=%u", r2[0].long_chat_during,
              r2[0].short_chat_during, r2[0].food_during, r2[0].food_after, r2[0].dups);

        auto r4 = run_case("bottleneck1500k_4p_250c", 3, 250, 100, 125, false, false, true);
        for (int g = 0; g < 3; g++) {
            CHECK(r4[g].long_chat_during == 1 && r4[g].short_chat_during == 1 && r4[g].food_after == 5 &&
                  r4[g].food_during >= 4 && r4[g].dups == 0 && r4[g].mtu_drops == 0,
                  "bottleneck 4p g%d: long=%u short=%u food=%u/%u dups=%u", g, r4[g].long_chat_during,
                  r4[g].short_chat_during, r4[g].food_during, r4[g].food_after, r4[g].dups);
        }
    }
}

int main()
{
    test_4p_shared_uplink_mtu();
    test_snapshot_rx_reordering_4p();
    test_ga_60_actors_and_late_join();
    test_nat_rebind_and_churn();
    test_cell_warm_resume_matrix();
    test_20seed_4p_chaos_sweep();
    test_bug2129_cell_snapshot_reliable_progress();
    printf("sim_chaos_tests: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
