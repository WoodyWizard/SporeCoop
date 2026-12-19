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

int main()
{
    table_switches();
    std::printf("own_progress_tests: %d failure(s)\n", failures);
    return failures != 0;
}
