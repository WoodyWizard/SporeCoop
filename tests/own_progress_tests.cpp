// Own progress regressions for Cell and Creature. No game required.
#include <cstdio>

#include "own_progress_logic.h"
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

int main()
{
    queued_rewards();
    restore_retries();
    world_changes();
    table_switches();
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
