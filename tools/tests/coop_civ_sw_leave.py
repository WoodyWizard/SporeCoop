#!/usr/bin/env python3
"""BUG-1961 and BUG-1963: keep a guest weapon bound to its own request and wallet until execution."""
import argparse
import time

import lane
from coop_civ_own_money import has_wallet, money, setting, wait, wallet, write_money
from coop_civ_sw_vote import approve, sw, unlock
from twoinst import Checks, game_runs, start, wait_guest_in


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--paused', action='store_true', help='the guest leaves after consent but before execution')
    ap.add_argument('--replace', action='store_true', help='try replacing the approved weapon while paused')
    ap.add_argument('--guest-replace', action='store_true', help='try firing a test command from the galaxy menu')
    args = ap.parse_args()
    paused = args.paused or args.replace
    host, guest = start('civ')
    ck = Checks()
    if args.guest_replace:
        # BUG-1964: a Civ pointer can remain available in the galaxy menu after a stage exit.
        guest.call('coop.menu')
        if not ck(wait(lambda: 'GalaxyGameEntry' in guest.call('game.mode')['out'], 30, 0.2), 'guest is in the menu'):
            return ck.result()
        result = guest.call('coop.civ super 9')
        ck('not in civ stage' in result.get('out', ''), f'menu rejects a Civ request ({result.get("out")!r})')
        ck(not host.call('coop.vote')['out'].startswith('vote active'), 'no request entered the host vote')
        ck.faults(host=host, guest=guest)
        return ck.result()

    guest.call('coop.leave')
    # A rejoin can report the old Civ avatar as present before the replacement save arrives.
    guest.call('coop.menu')
    if not ck(wait(lambda: 'GalaxyGameEntry' in guest.call('game.mode')['out'], 30), 'guest left the old world'):
        return ck.result()
    time.sleep(2)
    setting(host, 'on')
    write_money(host, 20000)
    guest.call(lane.JOIN)
    if not ck(wait_guest_in(host, guest) and wait(lambda: has_wallet(guest), 30), 'guest has its own wallet'):
        return ck.result()
    time.sleep(2)
    if not ck(game_runs(guest) is not None, 'the loaded guest world is running'):
        return ck.result()
    unlock(host, (3, 9))
    h0, g0 = money(host), money(guest)
    ck(min(h0, g0) > 3000, f'both wallets can cover the weapon: {h0}, {g0}')
    guest.call('coop.civ super 3')

    def active():
        return host.call('coop.vote')['out'].startswith('vote active')

    if not ck(wait(active, 8), 'the guest opens a vote'):
        return ck.result()

    def due():
        return 'action due 1' in host.call('coop.vote')['out']

    try:
        if paused:
            # Count one native P-key pause without changing the foreground F9 dialog.
            host.call('coop.pauses add 4BF38A8')
            ck(wait(lambda: 'paused=1' in host.call('coop.pauses')['out'], 5), 'the host game is paused')
            ck(approve(host), 'the host approves the guest weapon during the pause')
            ck(wait(due, 5), 'the approved shot waits for the game to resume')
        if args.replace:
            refused = sw(host)[0]['refused']
            guest.call('coop.civ super 9')
            ck(wait(lambda: sw(host)[0].get('last_request') == 9, 8), 'another request reached the host')
            ck(not active() and sw(host)[0]['refused'] == refused + 1, 'no second vote while a shot is pending')
            if active():
                ck(approve(host) and wait(lambda: not active(), 5), 'the host accepted the replacement')
        else:
            guest.call('coop.leave')
            ck(wait(lambda: 'player 1: wallet=' not in wallet(host), 10), 'the requester left with its wallet')
        if not paused:
            ck(wait(lambda: not active(), 3), 'the pending vote is cancelled')
            if active():
                print('  host approves remaining vote:', approve(host), flush=True)
    finally:
        if paused:
            host.call('coop.pauses sub 4BF38A8')
    if paused:
        ck(game_runs(host, 10) is not None and wait(lambda: not due(), 5), 'the game resumed and drained the queue')
    time.sleep(3)
    h1 = money(host)
    if args.replace:
        fired = sw(host)[0].get('fired')
        ck(fired == 3, f'the first approved type 3 fired after resume (fired={fired})')
        g1 = money(guest)
        ck(abs(g0 - g1 - 2000) < 600, f'guest paid for a single shot ({g0} -> {g1})')
    else:
        ck(sw(host)[0].get('fired') != 3, 'the departed player cannot fire')
    ck(h1 >= h0 - 100, f'the host never pays for the guest weapon ({h0} -> {h1})')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
