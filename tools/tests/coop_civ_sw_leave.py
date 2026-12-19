#!/usr/bin/env python3
"""BUG-1961: a guest's superweapon request must not be paid from the host's wallet after leave."""
import time

import lane
from coop_civ_own_money import has_wallet, money, setting, wait, wallet, write_money
from coop_civ_sw_vote import approve, sw, unlock
from twoinst import Checks, start, wait_guest_in


def main():
    host, guest = start('civ')
    ck = Checks()
    guest.call('coop.leave')
    time.sleep(2)
    setting(host, 'on')
    write_money(host, 20000)
    guest.call(lane.JOIN)
    if not ck(wait_guest_in(host, guest) and wait(lambda: has_wallet(guest), 30), 'guest has its own wallet'):
        return ck.result()
    time.sleep(2)
    unlock(host, (3,))
    h0, g0 = money(host), money(guest)
    ck(min(h0, g0) > 3000, f'both wallets can cover the weapon: {h0}, {g0}')
    guest.call('coop.civ super 3')

    def active():
        return host.call('coop.vote')['out'].startswith('vote active')

    if not ck(wait(active, 8), 'the guest opens a vote'):
        return ck.result()
    guest.call('coop.leave')
    ck(wait(lambda: 'player 1: wallet=' not in wallet(host), 10), 'the requester left with its wallet')
    ck(wait(lambda: not active(), 3), 'the pending vote is cancelled')
    if active():
        print('  host approves remaining vote:', approve(host), flush=True)
    time.sleep(3)
    h1 = money(host)
    ck(sw(host)[0].get('fired') != 3, 'the departed player cannot fire')
    ck(h1 >= h0 - 100, f'the host never pays for the absent guest ({h0} -> {h1})')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
