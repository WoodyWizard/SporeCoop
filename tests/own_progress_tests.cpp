// Own progress regressions for Cell and Creature. No game required.
#include <cstdio>

#include "own_progress_logic.h"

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

int main()
{
    world_changes();
    table_switches();
    std::printf("own_progress_tests: %d failure(s)\n", failures);
    return failures != 0;
}
