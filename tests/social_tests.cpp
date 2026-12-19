// Native regressions for the Creature guest's social controls.
#include <cassert>
#include <cstdio>
#include "social_logic.h"

static void test_queued_reply()
{
    using social_logic::ReplyRetry;

    // BUG-1941: Dance is still blocked by the last animation. A resend of this round can
    // unblock the retry, but a new round, even one with the same move, needs a fresh key.
    ReplyRetry dance{3, 7, 0, 0x22, 2, 11.2};
    assert(dance.pending(7, 0, 10.7));
    assert(dance.pending(7, 0, 11.2));
    assert(!dance.pending(7, 0, 11.21));
    assert(!dance.pending(7, 1, 10.7));
    assert(!dance.pending(8, 0, 10.7));
    assert(!dance.pending(-1, 0, 10.7));
    assert(dance.matches(0x22, 2));
    assert(!dance.matches(0x23, 4));
    assert(!dance.matches(0x22, 0));
    assert(!dance.matches(0x27, 2));

    dance.round = -1;
    assert(!dance.pending(7, 0, 10.7));
    dance = {};
    assert(!dance.pending(7, 0, 10.7));
}

static void test_prompt_target()
{
    using social_logic::current_prompt;
    assert(current_prompt(7, 7, 0, 1));
    assert(current_prompt(7, 7, 1, 2));
    assert(!current_prompt(9, 7, 0, 1)); // switched to another NPC
    assert(!current_prompt(-1, 7, 0, 1)); // cancelled
    assert(!current_prompt(-1, 65535, 0, 1));
    assert(!current_prompt(7, 7, 0, 0));
    assert(!current_prompt(7, 7, 2, 2));
}

int main()
{
    test_queued_reply();
    test_prompt_target();
    std::puts("social_tests: OK");
}
