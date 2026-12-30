// Own progress regressions for Cell and Creature. No game required.
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "own_progress_logic.h"
#include "player_store.h"
#include "revive_logic.h"

using namespace own_progress;

static int failures;
#define CHECK(condition)                                                                                              \
    do {                                                                                                              \
        if (!(condition)) {                                                                                           \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition);                                            \
            ++failures;                                                                                               \
        }                                                                                                             \
    } while (0)

static void table_switches()
{
    TableThrottle table;
    CHECK(table.send(20, true, false));
    CHECK(table.send(20, false, false));  // BUG-1892: disabling previously wrote 120 into the send clock.
    CHECK(table.send(20.1, true, false)); // A fast re-enable must reach guests immediately.
    CHECK(!table.send(20.12, true, false));
    CHECK(table.send(20.5, true, false));
    CHECK(!table.send(21, true, true));
    CHECK(table.send(21.5, true, true));
    CHECK(table.send(0, true, true)); // Clock reset.
}

static void world_changes()
{
    const Values saved{kCreature, 777, 999};
    Record guest{1, saved, 80};
    guest.bind_world(1);
    CHECK(guest.debt == 80 && guest.v == saved);
    guest.bind_world(2);
    guest.debt += 5; // BUG-1893: a revive before the first report.
    CHECK(!restore_for(&guest, 2, kCreature));
    CHECK(guest.debt == 5);
    guest.bind_world(2);
    guest.v = {kCreature, 15, 30};
    CHECK(restore_for(&guest, 2, kCreature) && guest.v.dna == 15 && guest.debt == 5);
    guest.bind_world(0);
    guest.bind_world(3);
    CHECK(!restore_for(&guest, 3, kCreature) && guest.debt == 0);

    EndGate gate;
    CHECK(gate.click(false, 30) == End::Hold);
    gate.pending = gate.at_end = true;
    gate = {}; // BUG-1901: world reset cancels both the Cell click and its override window.
    CHECK(!gate.pending && !gate.at_end);
    CHECK(gate.click(false, 32) == End::Hold);
    CHECK(gate.click(false, 33) == End::Force);
}

static void restore_retries()
{
    const Values saved{kCreature, 100, 150}, copy{kCreature, 400, 500}, cell{kCell, 0, 0, 125, 7};
    int writes = 0;
    Values applied;
    auto write = [&](const Values& want, const Values&) {
        ++writes;
        applied = want;
        return true;
    };
    CHECK(!restore_guest(kCreature, &saved, nullptr, true, false, write));
    CHECK(!restore_guest(kCreature, nullptr, nullptr, true, false, write));
    CHECK(!restore_guest(kCreature, &cell, &copy, true, false, write));
    CHECK(!restore_guest(kCreature, &saved, &cell, true, false, write));
    CHECK(writes == 0);
    CHECK(!restore_guest(kCell, &cell, &cell, true, false, [](const Values&, const Values&) { return false; }));
    CHECK(restore_guest(kCreature, &saved, &copy, true, false, write));
    CHECK(writes == 1 && applied == saved);
    CHECK(restore_guest(kCreature, nullptr, &copy, true, false, write));
    CHECK(writes == 2 && applied == Values{kCreature});
    const Values starter{kCreature, 25, 50};
    CHECK(restore_guest(kCreature, nullptr, &starter, true, true, write));
    CHECK(restore_guest(kCreature, nullptr, &copy, false, false, write));
    CHECK(writes == 2); // Preserve Rivals starter and core.progress_restore off.
}

static void queued_rewards()
{
    GuestGains gains;
    Values game{kCreature, 100, 150}, report = game;
    float debt = 5;
    auto pay = [&](float gross) {
        game.dna += revive::pay_from_gain(debt, gross);
        game.bar += gross;
        ++game.level; // The game may grant an upgrade during AddEvolutionPoints.
    };
    auto read = [&](Values& v) {
        v = game;
        return true;
    };
    gains.queue(15, 1);
    gains.queue(5, 1);
    gains.awaiting_debt = true;
    CHECK(!gains.flush(1, report, pay, read));
    CHECK(gains.owed == 20 && game.dna == 100 && debt == 5);
    gains.awaiting_debt = false;
    CHECK(gains.flush(1, report, pay, read));
    CHECK(report == game && report.dna == 115 && report.bar == 170 && report.level == 1 && debt == 0);
    CHECK(gains.flush(1, report, pay, read));
    CHECK(report.dna == 115 && report.level == 1 && gains.owed == 0);

    gains.queue(10, 1);
    CHECK(!gains.flush(0, report, pay, read));
    CHECK(gains.flush(2, report, pay, read));
    CHECK(gains.owed == 0 && game.dna == 115);
    gains.queue(10, 1);
    gains.queue(5, 2);
    CHECK(!gains.flush(2, report, pay, [](Values&) { return false; }));
    CHECK(gains.owed == 0 && game.dna == 120); // Failed read suppresses this report without a second payout.

    // NET-23 / PRB-08: world mismatch suppresses stale deferred gains without mutating game state
    gains.queue(25, 2);
    CHECK(gains.flush(3, report, pay, read));
    CHECK(gains.owed == 0 && game.dna == 120);
}

// Exercise the actual own_progress store callbacks (recs_load, recs_save, recs_adopt, host_record) with StoreHost.
namespace own_progress_store_harness {
namespace net {
enum class Role { None, Host, Client };
}
struct FakePlayer {
    uint8_t id = 0;
    std::string name;
};
struct FakeSession {
    net::Role r = net::Role::Host;
    std::vector<FakePlayer> roster{{0, "Host"}, {1, "Guest"}, {2, "Guest2"}};
    net::Role role() const { return r; }
    const std::vector<FakePlayer>& players() const { return roster; }
};
static FakeSession g_sess;
struct {
    FakeSession* sess = &g_sess;
} C;
struct FakeHost {
    void log(int, int, const char*, ...) {}
};
static FakeHost g_host_log, *H = &g_host_log;
static constexpr int M = 1, SK_INFO = 0;

namespace store {
static pstore::StoreHost active;
static pstore::Store* world() { return active.open ? &active.cur : nullptr; }
static std::string world_name() { return active.open ? active.cur.world : ""; }
static uint32_t serial() { return active.serial; }
static std::string g_key1 = "s:0000000000000001";
static std::string g_key2 = "s:0000000000000002";
static std::string key_of(uint8_t id)
{
    if (id == 0)
        return "host";
    if (id == 1)
        return g_key1;
    if (id == 2)
        return g_key2;
    return "";
}
} // namespace store

namespace own_progress {
using ::own_progress::decode;
using ::own_progress::encode;
using ::own_progress::kCell;
using ::own_progress::kCreature;
using ::own_progress::kStoreVersion;
using ::own_progress::Record;
using ::own_progress::restore_for;
using ::own_progress::sane;
using ::own_progress::Values;
using store::key_of;
struct DebtGuard {
    uint32_t gen = 0;
};
static std::map<std::string, Record> g_recs;
static std::map<std::string, DebtGuard> g_debt_guard;
static uint32_t g_store_serial = 0;
static unsigned g_loaded = 0, g_saved = 0;
static uint32_t g_cur_world = 27;
static uint32_t world_now() { return g_cur_world; }
#define OWN_PROGRESS_STORE_ONLY
#include "own_progress.cpp"
#undef OWN_PROGRESS_STORE_ONLY
} // namespace own_progress
} // namespace own_progress_store_harness

// BUG-2227: first named store binding (via first save or first tick) must preserve provisional current-world progress
// collected before the slot resolved, merge with any previously saved record, and still discard unrelated progress on a
// genuine campaign switch.
static void first_store_binding_bug2227()
{
    using namespace own_progress_store_harness;
    using namespace own_progress_store_harness::own_progress;
    namespace st = own_progress_store_harness::store;

    const std::string slot_a = "game1/planet.spo";
    const std::string slot_b = "game2/planet.spo"; // Same planet name in another folder.
    const std::string k1 = st::key_of(1);
    const std::string k2 = st::key_of(2);
    auto noop = [](auto&&...) {};

    std::map<std::string, std::string> disk;
    auto read_fn = [&](const std::string& w, std::string& out) {
        auto it = disk.find(w);
        if (it == disk.end())
            return pstore::Got::Missing;
        out = it->second;
        return pstore::Got::Text;
    };
    auto reset_all = [&]() {
        disk.clear();
        st::active = {};
        g_sess.r = own_progress_store_harness::net::Role::Host;
        g_cur_world = 27;
        reset_session_store_binding();
        g_debt_guard.clear();
        g_loaded = 0;
        g_saved = 0;
    };
    auto open_tick = [&](const std::string& slot) {
        st::active.tick(slot, "planet.spo", false, false, 1.0, true, read_fn, noop, noop, noop, noop);
        recs_load();
    };
    auto do_save = [&](const std::string& slot) -> pstore::Store {
        auto& h = st::active;
        bool ok = h.after_save(
            slot, "planet.spo", false, false, 3.0, true, read_fn, noop, noop, noop, noop,
            []() { recs_load(); },
            [&]() {
                recs_save(h.cur, 3);
                h.cur.put_world("other", 1, {23});
            },
            [&]() {
                std::string text;
                if (h.prepare_write(false, true, 3, text) != pstore::StoreHost::WritePrep::Ready)
                    return false;
                return h.write_sync(text, [&](const std::string& w, const std::string& data) {
                    disk[w] = data;
                    return true;
                });
            });
        CHECK(ok);
        pstore::Store parsed;
        CHECK(parsed.parse(disk[slot], slot) == pstore::Parsed::Ok);
        return parsed;
    };

    const Values v234{kCreature, 234.f, 301.f, 0, 0, 2};
    CHECK(sane(v234));

    // 1. Report 234 DNA BEFORE first named save opens slot A -> must survive in memory AND in parsed save.
    {
        reset_all();
        host_record(1, v234);
        CHECK(g_recs.count(k1) == 1 && restore_for(&g_recs.at(k1), g_cur_world, kCreature) &&
              restore_for(&g_recs.at(k1), g_cur_world, kCreature)->dna == 234.f);
        pstore::Store saved_a = do_save(slot_a);
        CHECK(g_recs.count(k1) == 1 && restore_for(&g_recs.at(k1), g_cur_world, kCreature) &&
              restore_for(&g_recs.at(k1), g_cur_world, kCreature)->dna == 234.f);
        const pstore::Record* r = saved_a.get(k1, pstore::kRecProgress);
        Record row;
        CHECK(r != nullptr && decode(r->data, row) && row.v.dna == 234.f && row.v.bar == 301.f && row.v.level == 2);
    }

    // 2. Report 234 DNA BEFORE first tick opens slot A -> must survive in memory and subsequent save.
    {
        reset_all();
        host_record(1, v234);
        open_tick(slot_a);
        CHECK(g_recs.count(k1) == 1 && restore_for(&g_recs.at(k1), g_cur_world, kCreature) &&
              restore_for(&g_recs.at(k1), g_cur_world, kCreature)->dna == 234.f);
        pstore::Store saved_a = do_save(slot_a);
        const pstore::Record* r = saved_a.get(k1, pstore::kRecProgress);
        Record row;
        CHECK(r != nullptr && decode(r->data, row) && row.v.dna == 234.f);
    }

    // 3. Adjacent control: opening slot A first, then reporting 234 DNA, preserves it in both memory and save.
    {
        reset_all();
        open_tick(slot_a);
        host_record(1, v234);
        pstore::Store saved_a = do_save(slot_a);
        const pstore::Record* r = saved_a.get(k1, pstore::kRecProgress);
        Record row;
        CHECK(g_recs.count(k1) == 1 && r != nullptr && decode(r->data, row) && row.v.dna == 234.f);
    }

    // 4. First bind merge rule: disk already has older record (dna=100, debt=10) for k1 and offline k2 (dna=400);
    //    provisional live report (dna=234) for k1 must preserve 234 DNA, retain disk debt 10, AND keep offline k2!
    {
        reset_all();
        pstore::Store seed;
        seed.reset(slot_a);
        Record old_k1{27, Values{kCreature, 100.f, 150.f, 0, 0, 1}, 10.f};
        Record old_k2{27, Values{kCreature, 400.f, 500.f, 0, 0, 3}, 0.f};
        CHECK(seed.put(k1, "Guest", pstore::kRecProgress, kStoreVersion, encode(old_k1), 1));
        CHECK(seed.put(k2, "Guest2", pstore::kRecProgress, kStoreVersion, encode(old_k2), 1));
        disk[slot_a] = seed.text();

        host_record(1, v234);
        pstore::Store saved_a = do_save(slot_a);
        const pstore::Record* r1 = saved_a.get(k1, pstore::kRecProgress);
        const pstore::Record* r2 = saved_a.get(k2, pstore::kRecProgress);
        Record row1, row2;
        CHECK(r1 && decode(r1->data, row1) && row1.v.dna == 234.f && row1.debt == 10.f);
        CHECK(r2 && decode(r2->data, row2) && row2.v.dna == 400.f);
    }

    // 5. Genuine campaign switch A -> B (same planet name AND same place ID 27!): A's 234 DNA MUST NOT enter B.
    {
        reset_all();
        open_tick(slot_a);
        host_record(1, v234);
        do_save(slot_a);

        // Direct switch to B via save (or tick) with identical planet name and world_now()==27.
        pstore::Store saved_b = do_save(slot_b);
        CHECK(g_recs.count(k1) == 0);
        CHECK(saved_b.get(k1, pstore::kRecProgress) == nullptr);
        // Slot A on disk stays intact with 234 DNA.
        pstore::Store check_a;
        Record row_a;
        CHECK(check_a.parse(disk[slot_a], slot_a) == pstore::Parsed::Ok);
        CHECK(check_a.get(k1, pstore::kRecProgress) && decode(check_a.get(k1, pstore::kRecProgress)->data, row_a) &&
              row_a.v.dna == 234.f);
    }

    // 6. Unsaved world 1 collects 234 DNA, exits without saving (world change), then existing slot B opens with the
    //    same place ID 27: world 1's obsolete provisional record MUST NOT leak into slot B!
    {
        reset_all();
        host_record(1, v234);
        reset_world_store_binding();
        pstore::Store saved_b = do_save(slot_b);
        CHECK(g_recs.count(k1) == 0);
        CHECK(saved_b.get(k1, pstore::kRecProgress) == nullptr);
    }

    // 7. Bound slot A -> world change -> new unsaved campaign C reports 150 DNA -> first save opens slot B:
    //    A's 234 DNA is discarded while C's 150 DNA survives in memory and on disk!
    {
        reset_all();
        open_tick(slot_a);
        host_record(1, v234);
        do_save(slot_a);

        // Close A and start new unsaved world generation C.
        st::active.tick("", "", false, false, 2.0, true, read_fn, noop, noop, noop, noop);
        reset_world_store_binding();
        const Values v150{kCreature, 150.f, 200.f, 0, 0, 1};
        host_record(1, v150);
        pstore::Store saved_b = do_save(slot_b);
        const pstore::Record* rb = saved_b.get(k1, pstore::kRecProgress);
        Record row_b;
        CHECK(g_recs.count(k1) == 1 && rb && decode(rb->data, row_b) && row_b.v.dna == 150.f);
    }

    // 8. Debt-only provisional charge before first bind merges with saved progress; same-slot reopen does not double-add
    //    disk debt; recs_adopt moves provisional record cleanly; unbound recs_save refuses to write.
    {
        reset_all();
        pstore::Store seed;
        seed.reset(slot_a);
        Record old_k1{27, Values{kCreature, 100.f, 150.f, 0, 0, 1}, 10.f};
        CHECK(seed.put(k1, "Guest", pstore::kRecProgress, kStoreVersion, encode(old_k1), 1));
        disk[slot_a] = seed.text();

        // Unbound recs_save must write nothing.
        pstore::Store foreign;
        foreign.reset(slot_b);
        sync_store_before_mutation();
        apply_debt_charge(g_recs[k1], k1, 25.f);
        recs_save(foreign, 2);
        CHECK(foreign.get(k1, pstore::kRecProgress) == nullptr);

        // First bind merges debt 10 + 25 = 35 while keeping saved 100 DNA!
        pstore::Store saved_a = do_save(slot_a);
        Record row1;
        CHECK(saved_a.get(k1, pstore::kRecProgress) && decode(saved_a.get(k1, pstore::kRecProgress)->data, row1));
        CHECK(row1.v.dna == 100.f && row1.debt == 35.f);

        // Same-slot hold + live update + reopen must preserve new 300 DNA WITHOUT double-adding disk debt 35!
        st::active.set_hold(true);
        const Values v300{kCreature, 300.f, 350.f, 0, 0, 3};
        host_record(1, v300);
        pstore::Store saved_a2 = do_save(slot_a);
        CHECK(saved_a2.get(k1, pstore::kRecProgress) && decode(saved_a2.get(k1, pstore::kRecProgress)->data, row1));
        CHECK(row1.v.dna == 300.f && row1.debt == 35.f);

        // Adopt moves provisional record too.
        reset_all();
        host_record(1, v234);
        recs_adopt(k1, k2);
        pstore::Store saved_ad = do_save(slot_a);
        CHECK(saved_ad.get(k1, pstore::kRecProgress) == nullptr);
        CHECK(saved_ad.get(k2, pstore::kRecProgress) && decode(saved_ad.get(k2, pstore::kRecProgress)->data, row1) &&
              row1.v.dna == 234.f);
    }
}

// BUG-2170: At 63, 64, and 65 player candidates, saving own_progress and owner markers must never refresh
// offline timestamps, discard unrelated features, resurrect evicted rows, or evict connected players in either
// key order (including repeat saves before and after reload).
static void capacity_eviction_bug2170()
{
    using namespace own_progress_store_harness;
    using namespace own_progress_store_harness::own_progress;
    namespace st = own_progress_store_harness::store;

    auto make_key = [](int n) {
        char b[32];
        std::snprintf(b, sizeof b, "s:%016x", n);
        return std::string(b);
    };
    const std::string slot = "game3/planet.spo";
    auto noop = [](auto&&...) {};

    auto run_case = [&](int offline_count, const std::string& active_key, bool reverse_ages, int64_t save_time) {
        std::string disk;
        auto read_fn = [&](const std::string&, std::string& out) {
            if (disk.empty())
                return pstore::Got::Missing;
            out = disk;
            return pstore::Got::Text;
        };
        auto reset_runtime = [&]() {
            st::active = {};
            g_sess.r = own_progress_store_harness::net::Role::Host;
            g_cur_world = 23;
            reset_session_store_binding();
            g_debt_guard.clear();
            g_loaded = 0;
            g_saved = 0;
        };

        st::g_key1 = active_key;
        st::g_key2 = (active_key == "s:0000000000000001") ? "s:0000000000000002" : "s:fffffffffffffffd";
        g_sess.roster = {{0, "Host"}, {1, "Active"}};

        // Seed disk store with host + offline_count historical guests (each with progress + "other" + marker).
        pstore::Store seed;
        seed.reset(slot);
        Record host_row;
        host_row.world = 23;
        host_row.v.mode = kCell;
        host_row.v.food = 10;
        CHECK(seed.put("host", "Host", pstore::kRecProgress, kStoreVersion, encode(host_row), 50));

        std::map<std::string, int64_t> expected_seen;
        std::map<std::string, uint8_t> expected_other;
        for (int i = 1; i <= offline_count; i++) {
            const std::string k = make_key(100 + i);
            const int64_t seen_t = reverse_ages ? (100 + offline_count - i + 1) : (100 + i);
            Record off;
            off.world = 23;
            off.v.mode = kCell;
            off.v.food = i;
            CHECK(seed.put(k, "Offline" + std::to_string(i), pstore::kRecProgress, kStoreVersion, encode(off), seen_t));
            CHECK(seed.put(k, "Offline" + std::to_string(i), "other", 1, {(uint8_t)i}, seen_t));
            CHECK(seed.put(k, "Offline" + std::to_string(i), "civ.owner", 1, {1}, seen_t));
            expected_seen[k] = seen_t;
            expected_other[k] = (uint8_t)i;
        }
        disk = seed.text();

        const std::string oldest_key = make_key(100 + (reverse_ages ? offline_count : 1));
        const std::string second_oldest_key = make_key(100 + (reverse_ages ? (offline_count - 1) : 2));
        const size_t expected_total = std::min<size_t>(pstore::kMaxPlayers, (size_t)(offline_count + 2));
        const size_t expected_offline_left = expected_total - 2; // host + active guest

        auto save_and_parse = [&](int64_t now_ts, const std::map<std::string, std::string>& marker_owners) -> pstore::Store {
            auto& h = st::active;
            bool ok = h.after_save(
                slot, "planet.spo", false, false, (double)now_ts, true, read_fn, noop, noop, noop, noop,
                []() { recs_load(); },
                [&]() {
                    recs_save(h.cur, now_ts);
                    if (!marker_owners.empty())
                        h.cur.mark_owners("civ.owner", marker_owners, now_ts);
                },
                [&]() {
                    std::string text;
                    if (h.prepare_write(false, true, now_ts, text) != pstore::StoreHost::WritePrep::Ready)
                        return false;
                    return h.write_sync(text, [&](const std::string&, const std::string& data) {
                        disk = data;
                        return true;
                    });
                });
            CHECK(ok);
            pstore::Store parsed;
            CHECK(parsed.parse(disk, slot) == pstore::Parsed::Ok);
            return parsed;
        };

        auto check_snapshot = [&](const pstore::Store& parsed, bool expect_oldest_gone, int64_t forbidden_offline_seen) {
            CHECK(parsed.players.size() == expected_total);
            CHECK(parsed.players.count("host") == 1);
            const pstore::Record* ar = parsed.get(active_key, pstore::kRecProgress);
            Record ax;
            CHECK(ar != nullptr && decode(ar->data, ax) && ax.v.food == 345);
            CHECK(parsed.players.count(oldest_key) == (expect_oldest_gone ? 0u : 1u));
            size_t other_ok = 0;
            size_t offline_refreshed = 0;
            for (const auto& [k, exp_b] : expected_other) {
                if (expect_oldest_gone && k == oldest_key)
                    continue;
                const auto pit = parsed.players.find(k);
                CHECK(pit != parsed.players.end());
                if (pit == parsed.players.end())
                    continue;
                const pstore::Record* orr = parsed.get(k, "other");
                if (orr && orr->data.size() == 1 && orr->data[0] == exp_b)
                    other_ok++;
                if (pit->second.seen == forbidden_offline_seen && forbidden_offline_seen != expected_seen[k])
                    offline_refreshed++;
                CHECK(pit->second.seen == expected_seen[k]);
            }
            CHECK(other_ok == expected_offline_left);
            CHECK(offline_refreshed == 0);
        };

        // Load world, active guest reports Cell food 345, save 1 (with unrelated offline owner markers too).
        reset_runtime();
        st::active.tick(slot, "planet.spo", false, false, 1.0, true, read_fn, noop, noop, noop, noop);
        recs_load();
        CHECK(g_loaded == (unsigned)(offline_count + 1));

        Values active_v;
        active_v.mode = kCell;
        active_v.food = 345;
        host_record(1, active_v);

        // Pass all surviving offline markers (as a separate feature calling mark_owners during the same save).
        std::map<std::string, std::string> markers;
        for (const auto& [k, _] : expected_other)
            markers[k] = "";
        pstore::Store s1 = save_and_parse(save_time, markers);
        const bool over_cap = (offline_count + 2) > (int)pstore::kMaxPlayers;
        check_snapshot(s1, over_cap, save_time);

        // Repeat save WITHOUT reload: evicted oldest offline guest must NOT be resurrected and ages stay intact.
        std::map<std::string, std::string> surviving_markers;
        for (const auto& [k, _] : expected_other)
            if (!over_cap || k != oldest_key)
                surviving_markers[k] = "";
        pstore::Store s2 = save_and_parse(save_time + 50, surviving_markers);
        check_snapshot(s2, over_cap, save_time + 50);

        // Reload from disk and perform a second save after reload.
        reset_runtime();
        st::active.tick(slot, "planet.spo", false, false, 2.0, true, read_fn, noop, noop, noop, noop);
        recs_load();
        CHECK(g_loaded == (unsigned)expected_total);
        pstore::Store s3 = save_and_parse(save_time + 100, surviving_markers);
        check_snapshot(s3, over_cap, save_time + 100);

        // At capacity (65-candidate case): disconnect guest 1, add a second new guest G2 after reload.
        // Guest 1 (real recent activity) survives, G2 survives, and the SECOND-oldest offline guest loses priority.
        if (over_cap && save_time > 170) {
            g_sess.roster = {{0, "Host"}, {2, "Active2"}};
            Values g2_v;
            g2_v.mode = kCell;
            g2_v.food = 456;
            host_record(2, g2_v);
            pstore::Store s4 = save_and_parse(save_time + 150, {});
            CHECK(s4.players.size() == pstore::kMaxPlayers);
            const pstore::Record* r1 = s4.get(active_key, pstore::kRecProgress);
            const pstore::Record* r2 = s4.get(st::g_key2, pstore::kRecProgress);
            Record x1, x2;
            CHECK(r1 && decode(r1->data, x1) && x1.v.food == 345);
            CHECK(r2 && decode(r2->data, x2) && x2.v.food == 456);
            CHECK(s4.players.count(oldest_key) == 0);
            CHECK(s4.players.count(second_oldest_key) == 0);
            CHECK(s4.keys_with("other").size() == 61);
        }
    };

    // 63 candidates (61 offline), 64 candidates (62 offline), 65 candidates (63 offline)
    // in BOTH key orders (sorting first and sorting last) and BOTH offline age directions.
    for (int offline : {61, 62, 63}) {
        for (const std::string& active_key : {std::string("s:0000000000000001"), std::string("s:fffffffffffffffe")}) {
            run_case(offline, active_key, false, 200);
            run_case(offline, active_key, true, 200);
        }
    }
    // Connected-guest protection even when current clock lags behind historical timestamps (save_time=40 < 101).
    run_case(63, "s:0000000000000001", false, 40);
    run_case(63, "s:fffffffffffffffe", true, 40);

    // Restore harness defaults for any subsequent tests.
    st::g_key1 = "s:0000000000000001";
    st::g_key2 = "s:0000000000000002";
    g_sess.roster = {{0, "Host"}, {1, "Guest"}, {2, "Guest2"}};
}

int main()
{
    queued_rewards();
    restore_retries();
    world_changes();
    table_switches();
    first_store_binding_bug2227();
    capacity_eviction_bug2170();
    // VA-P1-16: brain-level side effects (max posse size clamped 0..3 and evolve button threshold >= 4)
    CHECK(brain_max_posse_size(-1) == 0);
    CHECK(brain_max_posse_size(0) == 0);
    CHECK(brain_max_posse_size(2) == 2);
    CHECK(brain_max_posse_size(3) == 3);
    CHECK(brain_max_posse_size(4) == 3);
    CHECK(!brain_evolve_button_visible(0));
    CHECK(!brain_evolve_button_visible(3));
    CHECK(brain_evolve_button_visible(4));
    std::printf("own_progress_tests: %d failure(s)\n", failures);
    return failures != 0;
}
