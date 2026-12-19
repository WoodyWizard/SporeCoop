#!/usr/bin/env python3
"""BUG-1908. Together badge progress during a same-world editor visit, in both directions."""
import re
import time

from harness import sp, wait_until
from twoinst import Checks, start


def count(con, event):
    out = sp(con, 'badges')
    if 'rank=' not in out or 'unreadable' in out:
        return None
    m = re.search(rf'^event {event} (-?\d+)$', out, re.M)
    return int(m.group(1)) if m else 0


def exercise(sender, peer, label, ck):
    # Gopher is shared, Empires Met is already accounted for by diplomacy and must stay local.
    event, local = 7, 4
    old, personal = count(peer, event), count(peer, local)
    source = count(sender, event)
    if not ck(None not in (source, old, personal), f'{label} has both badge managers'):
        return
    sp(sender, 'badges event', event, 1)
    ck(wait_until(lambda: count(peer, event) == old + 1, 8), f'{label} receives normal shared credit')
    try:
        sp(peer, 'away 1')
        ck('no badge manager' in sp(peer, 'badges'), f'{label} editor has no active badge manager')
        sp(sender, 'badges event', event, 2)
        sp(sender, 'badges event', local, 1)
        sp(sender, 'badges event', event, 3)
        time.sleep(2)
    finally:
        sp(peer, 'away 0')
    delivered = wait_until(lambda: count(peer, event) == old + 6, 6)
    time.sleep(1)
    got = count(peer, event)
    ck(delivered and got == old + 6, f'{label} received both increments once ({old} -> {got}, expected {old + 6})')
    ck(count(sender, event) == source + 6, f'{label} did not echo credit to the sender')
    ck(count(peer, local) == personal, f'{label} ignored the local diplomacy counter')


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(5)
    exercise(host, guest, 'guest', ck)
    exercise(guest, host, 'host', ck)
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
