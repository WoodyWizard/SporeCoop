#!/usr/bin/env python3
"""BUG-1946: F9 must wait for a partner before spending shared money on a superweapon."""
import time

from coop_civ_sw_vote import COST, TOL, money, set_money, settle, unlock
from coop_ui import Ui, VK_F9
from harness import waiter
from twoinst import Checks, start

wait = waiter(step=0.4)


def active(host):
    vote = host.call('coop.vote')['out']
    return vote.startswith('vote active') and 'wants to fire a superweapon' in vote


def buttons(ui):
    return ui.wait(lambda s: s['open'] == '1' and s['votereject']['vis'], 8, 'vote buttons') or {}


def main():
    host, guest = start('civ')
    ck = Checks()
    time.sleep(3)
    hu, gu = Ui(host, 'host'), Ui(guest, 'guest')
    unlock(host, (3, 9))
    h0, g0 = set_money(host, guest, 20000.0)
    ck(h0 and g0 and min(h0, g0) > 19000, f'initial shared funds {h0}, {g0}')
    host.call('coop.civ super 3')
    hs, gs = buttons(hu), buttons(gu)
    for name, st in [('host', hs), ('guest', gs)]:
        ck(st and st['votereject']['text'] == 'Veto', f"{name} sees Veto: {st.get('votereject')}")
        ck(st and not st['share']['vis'], f"{name} has no unilateral Start now: {st.get('share')}")
    if hs and hs['share']['vis']:
        hu.click('share')
        time.sleep(2)
    ck(active(host) and abs(h0 - money(host)) < TOL, 'no shot without the guest')
    host.call('coop.vote go')
    ck(active(host), 'the host command also waits for the guest')
    ck(gu.click('votereject') and wait(lambda: not active(host), 8), 'guest veto ends the vote')
    time.sleep(2)
    h1 = money(host)
    ck(abs(h1 - h0) < TOL, f'a veto costs nothing ({h0} -> {h1})')

    host.call('coop.civ super 9')
    ck(buttons(gu) and gu.click('ready'), 'guest approves a fresh vote')
    h2, g2 = settle(host, guest, h1)
    ck(abs(h1 - h2 - COST[9]) < TOL and abs(h2 - g2) < 50,
       f'approval spends the price once in both games ({h1} -> {h2}, {g2})')

    host.call('coop.vote action')
    hs = buttons(hu)
    ck(hs and hs['share']['vis'] and hs['share']['text'] == 'Start now' and
       hs['votereject']['text'] == 'Not yet', f"ordinary action keeps Start now: {hs.get('share')}")
    ck(hu.click('share') and wait(lambda: not hu.state().get('votereject', {}).get('vis'), 8),
       'Start now completes the ordinary action')
    if hu.state().get('open') != '1':
        host.call(f'key {VK_F9}')
    st = hu.wait(lambda s: s['open'] == '1' and s['share']['vis'], 5, 'world controls')
    ck(st and st['share']['text'] == 'Send my world', 'original share button returns')
    ck(st and 'Sending the world' not in st.get('status', ''), f"action status: {(st or {}).get('status')}")
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
