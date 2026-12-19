"""A spice offer is valid only while the two Space rivals remain allies."""

import re
import time

from coop_space_trade import cargo, money, sp, wait
from twoinst import Checks, start


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(4)
    print('  rivals:', sp(host, 'rivalry mode rivals'))
    ck(wait(lambda: 'rivals=1' in sp(guest, 'rivalry')), 'guest enters Space Rivals')
    print('  ally:', sp(host, 'rivalry ally 1'))
    time.sleep(1)
    print('  accept:', sp(guest, 'rivalry accept 0'))
    ck(wait(lambda: '1=ally' in sp(host, 'rivalry') and '0=ally' in sp(guest, 'rivalry')), 'both show an alliance')
    print('  stock:', sp(guest, 'trade spice 0 10'), sp(guest, 'trade spice 1 10'))
    deal = wait(lambda: re.search(r'spice (\S+) .* price (\d+)', sp(guest, 'trade deal')))
    ck(bool(deal), 'the guest can offer spice')
    if deal:
        key = deal.group(1)
        buyer, seller = cargo(host, key), cargo(guest, key)
        balances = (money(host), money(guest))
        ck(balances[0] >= int(deal.group(2)), 'the host could afford one unit')
        print('  offer:', sp(guest, 'trade sell 1'))
        offer = wait(lambda: re.search(r'offer ([0-9a-fA-F]+) from 1', sp(host, 'trade offers')))
        ck(bool(offer) and cargo(guest, key) == seller - 1, 'one unit waits on the offer')
        print('  war:', sp(host, 'rivalry war 1'))
        ck(wait(lambda: '1=war' in sp(host, 'rivalry') and '0=war' in sp(guest, 'rivalry')), 'war on both games')
        ck(wait(lambda: 'no offers' in sp(host, 'trade offers'), 3), 'the old offer is closed automatically')
        if offer:
            print('  stale accept:', sp(host, 'trade accept', offer.group(1)))
        ck(wait(lambda: 'pending=0' in sp(guest, 'trade'), 5), 'the guest received an answer')
        time.sleep(1)
        stock = (cargo(host, key), cargo(guest, key))
        after = (money(host), money(guest))
        ck(stock == (buyer, seller), f'spice returned to the seller: {(buyer, seller)} -> {stock}')
        ck(after == balances, f'neither budget changes: {balances} -> {after}')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
