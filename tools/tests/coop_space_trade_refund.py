#!/usr/bin/env python3
"""BUG-0058: tool charges that come back while the sender is not in Space are owed, not lost.

The host gives 5 of 17 charges to the guest, who takes them without replying (hold 2).
The next 5 are held before transport (hold 3). The host is then "outside Space" (`trade away 1`: the feature
acts as outside Space, no inventory, which is what an editor or the menu gives it) when the guest
leaves the session, so the gift comes back while the host cannot take it. Back in Space
(`away 0`) the host's tool must have its 12 charges again (the game's cSpaceToolData ammo).
Before the fix the refund ran at once into no inventory: "no room, lost", 7 charges.

The outside-Space state is forced by a switch: entering an editor from Space with a gift on its
way and the partner leaving in that window cannot be timed reliably in a test.

  coop_space_trade_refund.py [--without-fix]   (--without-fix: `trade refundfix 0` on the host,
                                                 the old immediate refund, so the test must FAIL)"""
import re
import sys
import time

from harness import sp, waiter
from twoinst import Checks, start

BOMB = '144DF50A'  # Antimatter Bomb


def ammo(con, inst=BOMB):
    m = re.search(r'tool %s \S+ \S+ \'[^\']*\' ammo=(-?\d+)' % inst, sp(con, 'trade all'))
    return int(m.group(1)) if m else None


wait = waiter(timeout=20, step=0.5, final=True)


def main():
    without = '--without-fix' in sys.argv
    host, guest = start('space')
    ck = Checks()
    time.sleep(5)
    if without:
        print(' ', sp(host, 'trade refundfix 0'))
    print('  host bomb:', sp(host, 'tool add', '0x' + BOMB), '|', sp(host, 'trade ammo', BOMB, 17))
    print('  guest bomb:', sp(guest, 'tool add', '0x' + BOMB), '|', sp(guest, 'trade ammo', BOMB, 10))
    ck(ammo(host) == 17 and ammo(guest) == 10, 'the two holds start with 27 charges')
    print(' ', sp(guest, 'trade hold 2'))
    print('  first gift:', sp(host, 'trade give', BOMB, 5))
    ck(wait(lambda: ammo(host) == 12 and ammo(guest) == 15 and 'delivered=1' in sp(host, 'trade'), 10),
       'five charges arrived at the guest without an application reply')
    print(' ', sp(guest, 'trade hold 0'))
    print(' ', sp(host, 'trade hold 3'))
    print('  second gift:', sp(host, 'trade give', BOMB, 5))
    ck(wait(lambda: ammo(host) == 7, 5), f'the second five left the host ({ammo(host)})')
    status = sp(host, 'trade')
    ck('pending=2' in status and 'delivered=1' in status and ammo(guest) == 15,
       'one gift was delivered, the other is still in flight')
    print(' ', sp(host, 'trade away 1'))
    print('  guest leaves:', guest.call('coop.leave')['out'].strip())
    ck(wait(lambda: 'pending=0' in sp(host, 'trade'), 20), 'the host saw the partner leave with the gift open')
    st = sp(host, 'trade')
    print('  host trade (away):', st)
    print(' ', sp(host, 'trade away 0'))
    ok = wait(lambda: ammo(host) == 12, 10)
    print('  host trade (back):', sp(host, 'trade'))
    ck(ok, f'back in Space the host\'s bomb has its 12 charges again ({ammo(host)})')
    time.sleep(2)
    ck(ammo(host) == 12 and ammo(guest) == 15, f'27 charges conserved ({ammo(host)} + {ammo(guest)})')

    sp(host, 'trade refundfix 1')
    sp(guest, 'trade hold 0')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
