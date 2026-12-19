"""A rank gate on a new gift must not block the owner's refund."""

import time

from coop_space_trade import ammo, sp, wait
from harness import num
from twoinst import Checks, start

MONOLITH = '14A7D231'


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(4)
    ck(all(num(sp(c, 'badges'), 'rank') == 0 for c in (host, guest)), 'both empires start at rank zero')
    print('  owned tool:', sp(host, 'tool add', '0x' + MONOLITH), sp(host, 'trade ammo', MONOLITH, 4))
    before = ammo(host, MONOLITH)
    ck(before == 4 and not ammo(guest, MONOLITH), 'the sender alone owns four Monolith charges')
    for amount in (1, 4):
        returned = num(sp(host, 'trade'), 'charges_back')
        result = sp(host, 'trade give', MONOLITH, amount, 1)
        ck('given' in result, f'give {amount} charges: {result}')
        ck(wait(lambda: num(sp(host, 'trade'), 'charges_back') == returned + amount, 5),
           'the guest declined the restricted gift')
        ck(not ammo(guest, MONOLITH), 'the receiving empire did not get the tool')
        ck(ammo(host, MONOLITH) == before, f'the owner retained all four charges ({ammo(host, MONOLITH)})')
        if ammo(host, MONOLITH) != before:
            break
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
