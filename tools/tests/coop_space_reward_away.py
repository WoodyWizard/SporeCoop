#!/usr/bin/env python3
"""Space: a deferred contract uses the guest's own rank and cargo (BUG-0694, BUG-1828).

An editor or adventure makes the inventory unavailable while preserving the Space world. Use the
same result path as MSG_SPACE kind 22. A rank-zero guest must not receive the host's Shield. After
the guest earns rank 3, an offer with no host tool must still grant the guest's missing Shield.
SPORE_FIX_OFF=space.reward_owed loses the second reward.
"""
import time

from coop_space_map import no_movie
from harness import num, sp, wait_until
from twoinst import Checks, start

SHIELD = '4542380A'


def grant_rank(con, rank):
    """Use the game's GiveBadge, then read BadgeManager_GetRank (docs/re/space.md#space-badges)."""
    print(' ', sp(con, 'badges give', f'58B7870{rank}'), flush=True)
    time.sleep(1)
    no_movie(con, 8)
    return num(sp(con, 'badges'), 'rank') == rank


def has(con):
    return ': have' in sp(con, 'contracts tool', SHIELD)


def award_while_away(con, ck, tool):
    try:
        sp(con, 'away 1')
        print(' ', sp(con, 'contracts result 0', tool), flush=True)
        ck(wait_until(lambda: 'owed 1 ' in sp(con, 'contracts owed'), 5), 'one result waits for the guest')
    finally:
        sp(con, 'away 0')
    ck(wait_until(lambda: 'owed 0 ' in sp(con, 'contracts owed'), 8), 'the deferred result was processed')


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(4)
    ck(num(sp(guest, 'badges'), 'rank') == 0 and not has(guest), 'the guest starts at rank 0 without Shield')
    award_while_away(guest, ck, SHIELD)
    ck(not has(guest), 'the host cannot grant Shield to a rank-zero guest while away')
    ck(grant_rank(guest, 3) and not has(guest), 'the guest reached rank 3 and still lacks Shield')
    award_while_away(guest, ck, '0')
    ck(has(guest), "the guest gets its missing Shield even when the host's tool list is complete")
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
