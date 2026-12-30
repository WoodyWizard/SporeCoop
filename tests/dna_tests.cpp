// Native tests of dna_own.h (WP-D of 0.7.16, BUG-1291): the own wallets of "party income, own wallet", the bar
// observer, the store record and MSG_DNA's tail (make test, under ASan / UBSan).
#include <cmath>
#include <cstdio>

#include "dna_ledger.h"
#include "host_world.h"
#define DNA_SESSION_PURE_ONLY
#include "session_glue.cpp"
#undef DNA_SESSION_PURE_ONLY
#include "dna_own.h"
#include "dna_pace.h"
#define GAME_PURE_HELPERS_ONLY
#include "game.h"
#include "own_progress_logic.h"
#include "player_store.h"

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

static void who()
{
    CHECK(dna_own::active(true, false, false));
    CHECK(!dna_own::active(false, false, false)); // creature.own_dna off: the shared pool (0.7.15)
    CHECK(!dna_own::active(true, true, false));   // all.shared_dna on
    CHECK(!dna_own::active(true, false, true));   // creature.mode host: one species, one pool
    // a 0.7.15.2 peer (creature 1.1) plays the shared pool; one without families (before 0.7.15) too
    CHECK(!dna_own::peer_reads(true, true, 1, 1, 1));
    CHECK(dna_own::peer_reads(true, true, 1, 2, 1));
    CHECK(dna_own::peer_reads(true, true, 1, 5, 1));
    CHECK(!dna_own::peer_reads(false, false, 1, 0, 1));
    CHECK(!dna_own::peer_reads(true, false, 0, 0, 1));
    CHECK(!dna_own::peer_reads(true, true, 2, 2, 1)); // another rev: never joined anyway
}

static void income_and_spends()
{
    dna_own::Book b;
    const uint32_t W = 0x1234;
    // first sight: the host's DNA now
    bool made = false;
    CHECK(near(b.budget("s:a", W, 120, &made), 120) && made);
    CHECK(near(b.budget("s:a", W, 999, &made), 120) && !made); // known: the host's number no longer matters
    // the bar's first read is a baseline, not a gain
    CHECK(b.observe(500, W, 1) == 0);
    // the party gains 20 (anybody's): every wallet of the world +20
    CHECK(near(b.observe(520, W, 1), 20));
    CHECK(near(b.budget("s:a", W, 0), 140));
    // a guest's own spend: its wallet only, never below 0
    CHECK(near(b.add("s:a", W, -30, 0), 110));
    b.budget("s:b", W, 140);
    CHECK(near(b.add("s:b", W, -500, 0), 0));
    // a spend never moves the bar; the same bar is no gain
    CHECK(b.observe(520, W, 1) == 0);
    // a lower bar (a load, a setback): not passed on, a new baseline
    CHECK(b.observe(400, W, 1) == 0);
    CHECK(near(b.observe(410, W, 1), 10));
    CHECK(near(b.budget("s:a", W, 0), 120) && near(b.budget("s:b", W, 0), 10));
    // a new store (the host's world opened again) and another world: new baselines
    CHECK(b.observe(900, W, 2) == 0);
    CHECK(near(b.observe(905, W, 2), 5));
    CHECK(b.observe(950, W + 1, 2) == 0);
    CHECK(near(b.observe(951, W + 1, 2), 1));
    CHECK(near(b.budget("s:a", W, 0), 125)); // (the other world's gain is not this world's)
    // another world: first sight again, from the host's DNA
    CHECK(near(b.budget("s:a", W + 1, 77, &made), 77) && made);
    // no bar (no player, a load): nothing, and the next read is a baseline
    CHECK(b.observe(NAN, W + 1, 2) == 0);
    CHECK(b.observe(2000, W + 1, 2) == 0);
    // a broken read (a huge step) is no gain
    CHECK(b.observe(2000 + 2 * dna_own::kMaxStep, W + 1, 2) == 0);
    // adopt (the host's word)
    b.adopt("s:a", "s:c");
    CHECK(!b.has_budget("s:a", W + 1) && b.has_budget("s:c", W + 1));
}

static void cell()
{
    dna_own::Book b;
    const uint32_t W = 7;
    bool made = false;
    CHECK(b.spent("s:a", W, 12, &made) == 12 && made); // first sight: the host's count
    CHECK(b.spend_cell("s:a", W, 6, 99) == 18);         // its own editor spent 6
    CHECK(b.spent("s:a", W, 40) == 18);                 // the host's own spends are not the guest's
    // Pass 2C #10: Cell editor part-sale refunds (d < 0) reduce spent below 0 down to kMinCellSpent
    CHECK(b.spend_cell("s:a", W, -33, 40) == -15);
    CHECK(b.spent("s:a", W, 40) == -15);
    CHECK(b.spend_cell("s:a", W, -1000, 40) == (int)dna_own::kMinCellSpent); // bounded floor
    // First sight also preserves a negative host_spent refund (clamped to kMinCellSpent)
    CHECK(b.spent("s:b", W, -25, &made) == -25 && made);
    CHECK(b.spent("s:c", W, -9999, &made) == (int)dna_own::kMinCellSpent && made);
    CHECK(b.spent("s:a", W + 1, 3, &made) == 3 && made);
}

static void record()
{
    dna_own::Wallet x;
    x.creature = {0xAABBCCDD, 123.5f};
    x.cell = {0x11, 42};
    auto d = dna_own::encode(x);
    CHECK(d.size() == 16);
    dna_own::Wallet y;
    CHECK(dna_own::decode(d, y));
    CHECK(y.creature.world == 0xAABBCCDD && near(y.creature.value, 123.5f) && y.cell.world == 0x11 &&
          near(y.cell.value, 42));
    // Pass 2C #10: bounded negative Cell spent persists cleanly through encode/decode
    x.cell = {0x22, -45};
    CHECK(dna_own::decode(dna_own::encode(x), y) && y.cell.world == 0x22 && near(y.cell.value, -45));
    x.cell = {0x22, dna_own::kMinCellSpent - 1.f};
    CHECK(!dna_own::decode(dna_own::encode(x), y)); // below refund floor rejected
    d.pop_back();
    CHECK(!dna_own::decode(d, y)); // cut: not taken
    dna_own::Wallet bad;
    bad.creature = {1, -5};
    CHECK(!dna_own::decode(dna_own::encode(bad), y));
    bad.creature = {1, NAN};
    CHECK(!dna_own::decode(dna_own::encode(bad), y));
}

static void tail()
{
    // the host's MSG_DNA: total, the causes, the pace byte, then the tail
    net::Writer w;
    w.f32(88);
    w.u8(0);
    w.u8(2);
    dna_own::Tail t;
    t.flags = dna_own::kFlagOwn;
    t.bar = 640;
    t.world = 0x99;
    t.write(w);
    net::Writer live;
    wire::dna::write(live, 88, {}, 2, t);
    CHECK(live.data == w.data);
    const std::vector<uint8_t> golden = {0, 0, 0xb0, 0x42, 0, 2, 1, 0, 0, 0x20, 0x44, 0x99, 0, 0, 0};
    CHECK(live.data == golden);
    wire::dna::Total total;
    net::Reader current(live.data.data(), live.size());
    CHECK(total.read(current) && total.target(0x99) == wire::dna::Target::Own);
    CHECK(total.total == 88 && total.pace == 2 && total.tail.bar == 640);
    CHECK(total.target(0x77) == wire::dna::Target::Ignore);
    CHECK(total.target(0) == wire::dna::Target::Own);
    total.tail.flags = 0;
    CHECK(total.target(0x77) == wire::dna::Target::Ignore);
    CHECK(total.target(0x99) == wire::dna::Target::Shared);
    // Only complete legacy layouts may end early. A partial cause or wallet loses the world tag.
    net::Writer one;
    wire::dna::write(one, 80, {{dna_ledger::Cause::Earned, 1, 10}}, 2, t);
    for (size_t n = 0; n <= one.size(); ++n) {
        net::Reader r(one.data.data(), n);
        bool accepted = total.read(r);
        CHECK(accepted == (n == 4 || n == 11 || n == 12 || n == 21));
        if (accepted && n < 21)
            CHECK(total.target(0x99) == wire::dna::Target::Shared);
    }
    CHECK(total.parts.size() == 1 && total.parts[0].amount == 10 && total.tail.world == 0x99);
    {   // a 0.7.15 guest reads total, causes, pace and stops: the tail does not disturb it
        net::Reader r(w.data.data(), w.data.size());
        float total = r.f32();
        unsigned n = r.u8();
        int pace = r.u8();
        CHECK(r.ok() && near(total, 88) && n == 0 && pace == 2);
    }
    {
        net::Reader r(w.data.data(), w.data.size());
        r.f32();
        r.u8();
        r.u8();
        dna_own::Tail g = dna_own::Tail::read(r);
        CHECK(g.has && g.own() && near(g.bar, 640) && g.world == 0x99);
    }
    {   // an older host (no tail): no own total
        net::Writer o;
        o.f32(5);
        o.u8(0);
        o.u8(1);
        net::Reader r(o.data.data(), o.data.size());
        r.f32();
        r.u8();
        r.u8();
        CHECK(!dna_own::Tail::read(r).has);
    }
}

static void apply()
{
    // after a reload the guest's game has the host's save value and bar: set the budget, raise the bar to the party's
    auto a = dna_own::apply_own(60, 700, 100, 650);
    CHECK(near(a.raise, 50) && a.set);
    // in step: nothing
    a = dna_own::apply_own(60, 700, 60, 700);
    CHECK(a.raise == 0 && !a.set);
    // the bar is never lowered (a guest bar ahead: only the budget)
    a = dna_own::apply_own(60, 690, 70, 700);
    CHECK(a.raise == 0 && a.set);
    // no bar to read: the budget only
    a = dna_own::apply_own(60, NAN, 70, 700);
    CHECK(a.raise == 0 && a.set);
    // BUG-1393: the party's setback under one point (the host's respawn: 36.9 -> 36.0) is followed when asked
    a = dna_own::apply_own(37, 36.0f, 37, 36.9f, true);
    CHECK(near(a.raise, -0.9f) && a.set);
    a = dna_own::apply_own(37, 36.0f, 37, 36.9f, false); // (the switch off: kept)
    CHECK(a.raise == 0 && !a.set);
    // within the compare's half point, or a fall of a point or more (a load): never down
    a = dna_own::apply_own(37, 36.6f, 37, 36.9f, true);
    CHECK(a.raise == 0 && !a.set);
    a = dna_own::apply_own(37, 35.5f, 37, 36.9f, true);
    CHECK(a.raise == 0 && !a.set);
    a = dna_own::apply_own(60, 690, 70, 700, true);
    CHECK(a.raise == 0 && a.set);
}

// ---- own progress (WP-P1 / P2 of 0.7.17, BUG-1469; own_progress_logic.h)
static void progress_mode()
{
    using namespace own_progress;
    CHECK(mode_of(0, true) == kOwnWallet && mode_of(1, true) == kShared && mode_of(2, true) == kOwnProgress);
    CHECK(mode_of(2, false) == kOwnWallet); // core.own_progress off: value 2 read as 0
    CHECK(mode_of(1, false) == kShared && mode_of(7, true) == kOwnWallet);
    // the old-peer gate: creature 1.3 and cell 1.2
    std::vector<net::FamilyRev> f = {{(uint8_t)net::Family::creature, 1, 3}, {(uint8_t)net::Family::cell, 1, 2}};
    CHECK(peer_reads(f, true));
    CHECK(!peer_reads(f, false));
    std::vector<net::FamilyRev> old = {{(uint8_t)net::Family::creature, 1, 2}, {(uint8_t)net::Family::cell, 1, 2}};
    CHECK(!peer_reads(old, true)); // 0.7.16.1: creature 1.2
    std::vector<net::FamilyRev> oldcell = {{(uint8_t)net::Family::creature, 1, 3}, {(uint8_t)net::Family::cell, 1, 1}};
    CHECK(!peer_reads(oldcell, true));
    CHECK(!peer_reads({{(uint8_t)net::Family::creature, 1, 3}}, true)); // no cell family at all
    // the start
    Start s = decide_start(true, {});
    CHECK(s.active && s.notice.empty());
    s = decide_start(true, {"Bob", "Ann"});
    CHECK(!s.active && s.notice.find("Bob and Ann play an older") != std::string::npos);
    s = decide_start(false, {"Bob"});
    CHECK(!s.active && s.notice.empty());
    CHECK(update_text().find("0.7.17") != std::string::npos);
}

static void progress_full()
{
    using namespace own_progress;
    Values c;
    c.mode = kCell;
    c.food = 640;
    CHECK(!full(c) && percent(c) == 64);
    c.food = 1000;
    CHECK(full(c) && percent(c) == 100);
    Values k;
    k.mode = kCreature;
    k.level = 3;
    CHECK(!full(k) && percent(k) == 75);
    k.level = 4;
    CHECK(full(k) && percent(k) == 100);
    CHECK(!full(Values{}) && percent(Values{}) == 0);
    // who is waited for
    std::vector<Player> ps = {{0, "Host", true, kCell, true, 100, 1000}, {1, "Bob", true, kCell, false, 64, 640},
                              {2, "Ann", false, 0, false, 0, 0}};
    std::string w;
    CHECK(!all_full(ps, kCell, 0, &w));
    CHECK(w == "Bob 64 %, Ann (not known yet)");
    CHECK(!all_full(ps, kCell, 1, &w) && w == "Ann (not known yet)"); // Bob's own line left out, the host is full
    ps[1].full = true, ps[1].pct = 100;
    ps[2] = {2, "Ann", true, kCell, true, 100, 1000};
    CHECK(all_full(ps, kCell, 0, &w) && w.empty());
    CHECK(!all_full(ps, kCreature, 0)); // another stage's reports do not count
    CHECK(all_full({{0, "Host", true, kCell, true, 100, 1000}}, kCell, 0)); // the host alone
    CHECK(!all_full({}, kCell, 0));
    // the stage-end gate: hold, a second click within 10 s forces, later a new hold
    EndGate g;
    CHECK(g.click(false, 100) == End::Hold);
    CHECK(g.click(false, 105) == End::Force);
    CHECK(g.click(false, 106) == End::Hold);
    CHECK(g.click(false, 120) == End::Hold);
    CHECK(g.click(true, 121) == End::Go);
    CHECK(g.click(false, 122) == End::Hold); // (the go cleared the refusal)
}

static void progress_levels()
{
    using namespace own_progress;
    int low = 0;
    CHECK(food_cap({}) == INT_MAX);
    CHECK(food_cap({24}, &low) == 99 && low == 1); // the guest on level 1: the host stays below 100
    CHECK(food_cap({99}) == 199);                  // every partner at the line: the next level opens
    CHECK(food_cap({150, 420}) == 199);
    CHECK(food_cap({1000}) == INT_MAX);
    CHECK(food_cap({950}) == INT_MAX); // level 10 is the last: the stage end waits instead
    CHECK(food_cap({850}) == 899);
    int bank = 0;
    CHECK(clip(30, 80, 99, bank) == 19 && bank == 11);
    CHECK(clip(30, 99, 99, bank) == 0 && bank == 41);
    CHECK(clip(5, 10, 99, bank) == 5 && bank == 41);
    CHECK(clip(30, 80, INT_MAX, bank) == 30 && bank == 41);
    CHECK(clip(-5, 98, 99, bank) == -5 && bank == 41); // a loss is never clipped
    CHECK(release(41, 99, 99) == 0);
    CHECK(release(41, 99, 199) == 41);
    CHECK(release(141, 99, 199) == 100);
    CHECK(release(41, 99, INT_MAX) == 41);
    CHECK(release(0, 0, INT_MAX) == 0);
    CHECK(level_of_food(0) == 1 && level_of_food(99) == 1 && level_of_food(100) == 2 && level_of_food(1000) == 10);
}

static void progress_wire()
{
    using namespace own_progress;
    Values v{kCreature, 125.f, 160.f, 0, 0, 2};
    net::Writer w;
    write_values(w, v);
    net::Reader r(w.data.data(), w.data.size());
    Values back;
    CHECK(read_values(r, back) && back == v);
    // a bad value is refused
    Values bad = v;
    bad.mode = 5;
    net::Writer wb;
    write_values(wb, bad);
    net::Reader rb(wb.data.data(), wb.data.size());
    CHECK(!read_values(rb, back) && back == v);
    // the table
    std::vector<Player> ps = {{0, "", true, kCell, false, 31, 310}, {2, "", false, 0, false, 0, 0}};
    net::Writer wt;
    write_table(wt, true, ps);
    net::Reader rt(wt.data.data(), wt.data.size());
    CHECK(rt.u8() == kTable);
    bool act = false;
    std::vector<Player> got;
    CHECK(read_table(rt, act, got) && act && got.size() == 2 && got[0].food == 310 && got[0].pct == 31 && got[0].known &&
          !got[0].full && got[1].id == 2 && !got[1].known && rt.left() == 0);
    net::Reader cut(wt.data.data(), wt.data.size() - 3);
    cut.u8();
    CHECK(!read_table(cut, act, got) && got.size() == 2);
    // the store record (29 bytes, v1)
    Record x{0xABCD, v, 0};
    auto d = encode(x);
    CHECK(d.size() == 29);
    Record y;
    CHECK(decode(d, y) && y == x);
    d.push_back(0);
    CHECK(!decode(d, y));
    Record neg = x;
    neg.debt = -1;
    CHECK(!decode(encode(neg), y));
    // what a guest gets back
    CHECK(restore_for(&x, 0xABCD, kCreature) == &x.v);
    CHECK(!restore_for(&x, 0xABCE, kCreature)); // another world
    CHECK(!restore_for(&x, 0xABCD, kCell));     // another stage
    CHECK(!restore_for(nullptr, 0xABCD, kCreature));
    // the restore order: the bar up through the game, a lower level written back
    CreatureApply a = creature_apply(3100.f, 4, v);
    CHECK(a.up == 0 && near(a.bar_write, 160.f) && near(a.dna, 125.f) && a.level == 2);
    a = creature_apply(100.f, 1, v);
    CHECK(near(a.up, 60.f) && std::isnan(a.bar_write) && a.level == -1);
    a = creature_apply(NAN, -1, v);
    CHECK(a.up == 0 && std::isnan(a.bar_write) && a.level == -1);
}

static void credit_queue()
{
    // BUG-1713 (CRE-14): FIFO per-kill consuming credit queue prevents Host DNA theft and 3-4p Guest overwrite
    dna_ledger::Credit c;
    c.kill(1, 10.0);
    c.kill(2, 10.2);
    CHECK(c.pending() == 2);
    auto p1 = c.consume_gain(15.f, 10.5);
    CHECK(p1.cause == dna_ledger::Cause::Hunt && p1.player == 1 && near(p1.amount, 15.f));
    auto p2 = c.consume_gain(20.f, 10.6);
    CHECK(p2.cause == dna_ledger::Cause::Hunt && p2.player == 2 && near(p2.amount, 20.f));
    // Subsequent Host gain within 2.5 s is NOT stolen!
    auto h = c.consume_gain(50.f, 10.7);
    CHECK(h.cause == dna_ledger::Cause::Host && h.player == 0 && near(h.amount, 50.f));
    // Synchronous kill consumed by actor::Scope(who) via consume_for leaves nothing behind for Host
    c.kill(1, 20.0);
    c.consume_for(1, 20.0);
    CHECK(c.pending() == 0);
    auto h2 = c.consume_gain(25.f, 20.1);
    CHECK(h2.cause == dna_ledger::Cause::Host && h2.player == 0);
    // Expired credit is pruned
    c.kill(3, 30.0);
    auto exp = c.consume_gain(10.f, 33.0);
    CHECK(exp.cause == dna_ledger::Cause::Host && exp.player == 0 && c.pending() == 0);
}

static void away_dna_cap_and_late_join_floor()
{
    using namespace dna_own;
    // GD-09 (BUG-1809): Host-away Guest DNA rate cap (<= 75 DNA/min with 75 DNA initial burst, max 300 DNA/visit)
    AwayDnaCap cap;
    CHECK(near(cap.take(11.f, 10.0), 11.f));  // short normal gain passes in full
    CHECK(near(cap.take(40.f, 11.0), 40.f));  // 51 earned <= 75 burst
    CHECK(near(cap.take(100.f, 12.0), 26.5f)); // at +2 s, cap = 75 + 2.5 = 77.5, remaining = 26.5
    CHECK(near(cap.take(50.f, 12.0), 0.f));   // capped immediately after exhausting burst
    // 60 s later (+60 s from start at t=10 -> t=70): budget = 75 + 75 = 150, earned = 77.5 -> 72.5 room
    CHECK(near(cap.take(100.f, 70.0), 72.5f));
    // Long away visit (20 min -> t=1210): hard max 300 DNA per visit (150 earned -> 150 remaining)
    CHECK(near(cap.take(500.f, 1210.0), 150.f));
    CHECK(near(cap.take(10.f, 1800.0), 0.f));
    cap.reset();
    CHECK(near(cap.take(20.f, 2000.0), 20.f)); // new away visit starts fresh

    // GD-55 (BUG-1809): late-join own-wallet floor by Host brain level
    CHECK(near(floor_for_brain_level(0), 0.f));
    CHECK(near(floor_for_brain_level(1), 50.f));
    CHECK(near(floor_for_brain_level(2), 100.f));
    CHECK(near(floor_for_brain_level(3), 175.f));
    CHECK(near(floor_for_brain_level(4), 250.f));
    CHECK(near(late_join_budget(0.f, 0), 0.f));
    CHECK(near(late_join_budget(0.f, 2), 100.f));   // Host spent to 0 at brain 2 -> late-joiner gets 100
    CHECK(near(late_join_budget(180.f, 2), 180.f)); // Host above floor -> late-joiner matches Host
    Book b;
    bool made = false;
    CHECK(near(b.budget("newcomer", 0xBEEFu, 0.f, &made, 3), 175.f) && made);
    CHECK(near(b.budget("newcomer", 0xBEEFu, 0.f, &made, 4), 175.f) && !made); // existing wallet untouched
    CHECK(near(b.add("newcomer", 0xBEEFu, -50.f, 0.f, 3), 125.f));
}

static void creature_dna_popup_full()
{
    // BUG-2037: Own Wallet paced gains override AddEvolutionPoints's floating "+N" gold popup from bar_step to full wallet delta.
    // 2p paced: +25 raw DNA, +12.5 bar_step -> one clean +25 popup
    CHECK(near(game::creature_dna_popup_override(true, 100.f, 125.f, 12.5f), 25.f));
    // 3p paced: +30 raw DNA, +10 bar_step -> +30 popup
    CHECK(near(game::creature_dna_popup_override(true, 0.f, 30.f, 10.f), 30.f));
    // 4p paced: +10 raw DNA, +2.5 bar_step -> +10 popup
    CHECK(near(game::creature_dna_popup_override(true, 50.f, 60.f, 2.5f), 10.f));
    // Fix disabled -> no override
    CHECK(near(game::creature_dna_popup_override(false, 100.f, 125.f, 12.5f), 0.f));
    // Unpaced gain (wallet_delta == bar_raise) -> no override needed (vanilla AddEvolutionPoints already shows +25)
    CHECK(near(game::creature_dna_popup_override(true, 100.f, 125.f, 25.f), 0.f));
    // Debt repayment (wallet_delta < bar_raise) -> no override
    CHECK(near(game::creature_dna_popup_override(true, 100.f, 105.f, 25.f), 0.f));
    // Save reload / wallet drop (total < cur_dna) -> no override
    CHECK(near(game::creature_dna_popup_override(true, 100.f, 60.f, 50.f), 0.f));
    // Setback or zero bar raise -> no override
    CHECK(near(game::creature_dna_popup_override(true, 100.f, 125.f, 0.f), 0.f));
    CHECK(near(game::creature_dna_popup_override(true, 100.f, 125.f, -10.f), 0.f));
    // Oversized / NaN / Inf guards
    CHECK(near(game::creature_dna_popup_override(true, 0.f, 10000.f, 50.f), 0.f));
    CHECK(near(game::creature_dna_popup_override(true, NAN, 125.f, 12.5f), 0.f));
    CHECK(near(game::creature_dna_popup_override(true, 100.f, INFINITY, 12.5f), 0.f));

    // Direct popup helper when bar_step <= 0
    CHECK(near(game::creature_dna_popup_direct(true, 25.f, 0.f), 25.f));
    CHECK(near(game::creature_dna_popup_direct(true, 25.f, -5.f), 25.f));
    CHECK(near(game::creature_dna_popup_direct(true, 25.f, 12.5f), 0.f)); // bar_step > 0 uses override path instead
    CHECK(near(game::creature_dna_popup_direct(false, 25.f, 0.f), 0.f));
    CHECK(near(game::creature_dna_popup_direct(true, 0.4f, 0.f), 0.f));
    CHECK(near(game::creature_dna_popup_direct(true, NAN, 0.f), 0.f));
}

// Pass 3 (CC-31, CC-32): Gain::Solo away bar pacing in Own Wallet + kMinCellSpent (-500) floor
static void solo_away_bar_and_cell_spent_clamp()
{
    CHECK(near(dna_pace::solo_away_bar_step(20.f, true, true, 2), 10.f));
    CHECK(near(dna_pace::solo_away_bar_step(20.f, true, true, 4), 5.f));
    CHECK(near(dna_pace::solo_away_bar_step(20.f, true, false, 2), 20.f)); // pace off -> unpaced
    CHECK(near(dna_pace::solo_away_bar_step(20.f, false, true, 2), 20.f)); // Shared Pool -> untouched
    CHECK(near(dna_pace::solo_away_bar_step(20.f, true, true, 1), 20.f));
    CHECK(near(dna_pace::solo_away_bar_step(0.f, true, true, 2), 0.f));

    // CC-32: negative host_spent (Cell->Creature surplus carryover) clamps to kMinCellSpent (-500), not 0
    CHECK(near(dna_own::kMinCellSpent, -500.f));
    float neg = std::clamp(-120.f, dna_own::kMinCellSpent, dna_own::kMaxValue);
    CHECK(near(neg, -120.f));
    CHECK(near(std::clamp(-900.f, dna_own::kMinCellSpent, dna_own::kMaxValue), -500.f));
}

static void shared_wallet_and_legacy_cache()
{
    using namespace coop_core;
    float wallet = 70, bar = 321;
    auto apply = [&](const dna_own::Tail& tail, float total) {
        return apply_shared_total(tail, total, wallet, bar, true,
                                  [&](float amount, float raise) { wallet = amount; bar += raise; },
                                  [&](float delta) { wallet += delta; bar += std::max(0.f, delta); });
    };
    CHECK(apply({true, 0, 321, 1}, 120));
    CHECK(wallet == 120 && bar == 321); // draft payout with no stage progress
    CHECK(apply({true, 0, 330, 1}, 140));
    CHECK(wallet == 140 && bar == 330);
    CHECK(apply({}, 155));
    CHECK(wallet == 155 && bar == 345); // a legacy gain still advances both

    for (bool sync : {false, true}) {
        float added = 0;
        CHECK(apply_shared_total({true, 0, 345, 1}, 180, 155, sync ? NAN : 345.f, sync,
                                 [](float, float) { CHECK(false); }, [&](float d) { added = d; }));
        CHECK(added == 25);
    }

    net::Writer old;
    old.f32(99);
    net::Reader reader(old.data.data(), old.size());
    wire::dna::Total live;
    CHECK(live.read(reader) && live.target(2) == wire::dna::Target::Shared);
    auto cached = cache_away_total(live, 1);
    CHECK(away_total_matches(cached, 1, 1));
    CHECK(!away_total_matches(cached, 2, 2)); // followed host from save A to B
    CHECK(!away_total_matches(cached, 1, 2)); // host moved before callback
    CHECK(!away_total_matches(cached, 1, 0));
    CHECK(cache_away_total(live, 0).total < 0);
    CHECK(live.target(2) == wire::dna::Target::Shared && !live.tail.has);
    LegacyDnaSync sync;
    sync.observe(1, true); // MSG_HOST_WORLD on the ordered stream.
    CHECK(sync.accept(live.tail, 1, true)); // Initial 0.7.15 host.
    for (uint32_t mode : {host_world::kLoad, host_world::kEditor}) {
        CHECK(host_world::classify(true, host_world::kCreature, 1, true, mode, 1, 1) ==
              host_world::HostWorld::NotGated);
        wallet = 155;
        bar = 345;
        sync.observe(0); // No current Creature world even when the previous save is known.
        if (live_total_matches(live, 1, 0) && sync.accept(live.tail, 1, false))
            apply(live.tail, live.total);
        CHECK(wallet == 155 && bar == 345);
    }
    CHECK(!live_total_matches(live, 0, 0));
    CHECK(!live_total_matches(live, 1, 2));
    CHECK(live_total_matches(live, 1, 1));
    sync.observe(2);
    CHECK(!sync.accept(live.tail, 1, false)); // A late A packet must not be stamped as B.
    CHECK(!sync.accept(live.tail, 2, false)); // No fresh in-world host yet.
    CHECK(!sync.accept(live.tail, 2, true)); // Multiple old reliable totals can trail PlayerState.
    CHECK(!sync.accept(live.tail, 2, true));
    sync.observe(2, true);
    sync.observe(2);
    wallet = 10;
    bar = 50;
    if (sync.accept(live.tail, 2, true))
        apply(live.tail, live.total);
    CHECK(wallet == 10 && bar == 50); // First untagged total could still be from A.
    CHECK(sync.accept(live.tail, 2, true) && apply(live.tail, 15));
    CHECK(wallet == 15 && bar == 55); // Next ordered refresh is from B.
    sync.observe(0);
    sync.observe(2);
    CHECK(sync.accept(live.tail, 2, true)); // Returning from the editor to B.
    sync.observe(3);
    live.tail = {true, 0, 321, 3};
    CHECK(live_total_matches(live, 3, 0) && !live_total_matches(live, 1, 0)); // Tagged.
    CHECK(sync.accept(live.tail, 3, true)); // Tagged current total needs no extra round trip.
    CHECK(!away_total_matches(cache_away_total(live, 1), 1, 1));
}

// Exercise the actual dna.cpp wallet store callbacks (book_load, book_save) with StoreHost.
namespace dna_store_book_harness {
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
#define LOG(...) do {} while (0)
namespace store {
static pstore::StoreHost active;
static pstore::Store* world() { return active.open ? &active.cur : nullptr; }
static std::string world_name() { return active.open ? active.cur.world : ""; }
static uint32_t serial() { return active.serial; }
static std::string key_of(uint8_t id)
{
    if (id == 0)
        return "host";
    if (id == 1)
        return "s:0000000000000001";
    if (id == 2)
        return "s:0000000000000002";
    return "";
}
} // namespace store
namespace coop_core {
static dna_own::Book g_book;
static uint32_t g_book_serial = 0;
static uint32_t g_own_loaded = 0;
static bool g_own_dna_store_fix = true;
static uint32_t g_wallet_world = 27;
static uint32_t wallet_world() { return g_wallet_world; }
#define DNA_STORE_BOOK_ONLY
#include "dna.cpp"
#undef DNA_STORE_BOOK_ONLY
} // namespace coop_core
#undef LOG
} // namespace dna_store_book_harness

// BUG-2226: guest DNA wallets must never cross save slots with identical planet names when the next campaign lacks
// a wallet for that player; unbound writes are rejected while same-slot and proven first-binding entries survive.
static void wallet_book_slot_binding_bug2226()
{
    using namespace dna_store_book_harness;
    using namespace dna_store_book_harness::coop_core;
    namespace st = dna_store_book_harness::store;

    const std::string slot_a = "game1/planet.spo";
    const std::string slot_b = "game2/planet.spo"; // Same planet name, different slot folder.
    const std::string k = st::key_of(1);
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
        g_sess.r = dna_store_book_harness::net::Role::Host;
        g_own_dna_store_fix = true;
        g_wallet_world = 27;
        book_reset_session();
        g_own_loaded = 0;
    };
    auto tick_slot = [&](const std::string& slot) {
        st::active.tick(slot, "planet.spo", false, false, 1.0, true, read_fn, noop, noop, noop, noop);
        book_load();
    };
    auto save_slot = [&](const std::string& dest) -> pstore::Store {
        auto& h = st::active;
        bool ok = h.after_save(
            dest, "planet.spo", false, false, 3.0, true, read_fn, noop, noop, noop, noop,
            []() { book_load(); },
            [&]() {
                book_save(h.cur, 3);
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
        CHECK(parsed.parse(disk[dest], dest) == pstore::Parsed::Ok);
        return parsed;
    };

    // 1. Repro (exact binding.py scenario): A has 345 DNA and 55 Cell spent; close through an unresolved tick;
    //    save B (same planet name, same place ID 27, B lacks guest k). B must NOT copy A's wallet; B initializes
    //    k to 80 and 2, and A reloads unchanged with 345 and 55!
    {
        reset_all();
        tick_slot(slot_a);
        CHECK(near(g_book.budget(k, wallet_world(), 345.f), 345.f));
        CHECK(g_book.spent(k, wallet_world(), 55) == 55);
        save_slot(slot_a);

        // Unresolved tick closes A, then save opens B.
        tick_slot("");
        pstore::Store saved_b = save_slot(slot_b);
        CHECK(saved_b.get(k, dna_own::kStoreFeature) == nullptr);
        CHECK(near(g_book.budget(k, wallet_world(), 80.f), 80.f));
        CHECK(g_book.spent(k, wallet_world(), 2) == 2);

        // Reopen A: A still has 345 and 55 unchanged.
        tick_slot(slot_a);
        CHECK(near(g_book.budget(k, wallet_world(), 80.f), 345.f));
        CHECK(g_book.spent(k, wallet_world(), 2) == 55);
    }

    // 2. Adjacent control: clean start on B creates no copied record and initializes to 80 and 2.
    {
        reset_all();
        pstore::Store saved_b = save_slot(slot_b);
        CHECK(saved_b.get(k, dna_own::kStoreFeature) == nullptr);
        CHECK(near(g_book.budget(k, wallet_world(), 80.f), 80.f));
        CHECK(g_book.spent(k, wallet_world(), 2) == 2);
    }

    // 3. Direct slot switch A -> B (without unresolved tick) also clears both purses.
    {
        reset_all();
        tick_slot(slot_a);
        g_book.budget(k, wallet_world(), 345.f);
        g_book.spent(k, wallet_world(), 55);
        save_slot(slot_a);
        pstore::Store saved_b = save_slot(slot_b);
        CHECK(saved_b.get(k, dna_own::kStoreFeature) == nullptr);
        CHECK(near(g_book.budget(k, wallet_world(), 80.f), 80.f));
        CHECK(g_book.spent(k, wallet_world(), 2) == 2);
    }

    // 4. Unbound book_save refuses to flush before binding or into a mismatched store.
    {
        reset_all();
        g_book.budget(k, wallet_world(), 345.f);
        book_note_mutation(k);
        pstore::Store foreign;
        foreign.reset(slot_b);
        book_save(foreign, 5);
        CHECK(foreign.get(k, dna_own::kStoreFeature) == nullptr);
    }

    // 5. Proven first binding (both first save and first tick) preserves provisional 345/55;
    //    quitting unsaved world 1 via world change discards 345/55 before binding slot B!
    for (bool via_tick : {false, true}) {
        reset_all();
        g_book.budget(k, wallet_world(), 345.f);
        g_book.spent(k, wallet_world(), 55);
        book_note_mutation(k);
        if (via_tick)
            tick_slot(slot_a);
        pstore::Store saved_a = save_slot(slot_a);
        const pstore::Record* r = saved_a.get(k, dna_own::kStoreFeature);
        dna_own::Wallet dec;
        CHECK(r && dna_own::decode(r->data, dec) && near(dec.creature.value, 345.f) && dec.cell.value == 55.f);
    }
    {
        reset_all();
        g_book.budget(k, wallet_world(), 345.f);
        g_book.spent(k, wallet_world(), 55);
        book_note_mutation(k);
        book_reset_world(); // Quit unsaved world 1 before slot B opens.
        pstore::Store saved_b = save_slot(slot_b);
        CHECK(saved_b.get(k, dna_own::kStoreFeature) == nullptr);
        CHECK(near(g_book.budget(k, wallet_world(), 80.f), 80.f));
        CHECK(g_book.spent(k, wallet_world(), 2) == 2);
    }

    // 6. Session end clears wallet book and binding; same-slot hold/reopen preserves live updates; adopt migrates key.
    {
        reset_all();
        tick_slot(slot_a);
        g_book.budget(k, wallet_world(), 345.f);
        g_book.spent(k, wallet_world(), 55);
        save_slot(slot_a);

        // Same-slot hold + live spend -> reopen preserves 295 instead of reverting to 345.
        st::active.set_hold(true);
        g_book.add(k, wallet_world(), -50.f, 80.f);
        book_note_mutation(k);
        pstore::Store saved_a2 = save_slot(slot_a);
        dna_own::Wallet dec;
        CHECK(saved_a2.get(k, dna_own::kStoreFeature) &&
              dna_own::decode(saved_a2.get(k, dna_own::kStoreFeature)->data, dec) && near(dec.creature.value, 295.f));

        // Session end clears memory; reopening B cannot inherit anything from A.
        book_reset_session();
        CHECK(g_book.w.empty());
        pstore::Store saved_b = save_slot(slot_b);
        CHECK(saved_b.get(k, dna_own::kStoreFeature) == nullptr);

        // Adopt migrates provisional key cleanly.
        reset_all();
        const std::string k2 = st::key_of(2);
        g_book.budget(k, wallet_world(), 345.f);
        book_note_mutation(k);
        book_adopt(k, k2);
        book_sync_before_mutation();
        pstore::Store saved_ad = save_slot(slot_a);
        CHECK(saved_ad.get(k, dna_own::kStoreFeature) == nullptr);
        CHECK(saved_ad.get(k2, dna_own::kStoreFeature) != nullptr);
    }
}

int main()
{
    shared_wallet_and_legacy_cache();
    wallet_book_slot_binding_bug2226();
    who();
    income_and_spends();
    cell();
    record();
    tail();
    apply();
    progress_mode();
    progress_full();
    progress_levels();
    progress_wire();
    credit_queue();
    away_dna_cap_and_late_join_floor();
    creature_dna_popup_full();
    solo_away_bar_and_cell_spent_clamp();
    if (g_fail) {
        printf("dna_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("dna_tests: all passed\n");
    return 0;
}
