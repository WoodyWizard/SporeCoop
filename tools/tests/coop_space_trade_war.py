"""A spice offer is valid only while the two Space rivals remain allies."""

import re
import time

from coop_space_trade import cargo, money, sp, wait
from coop_space_trade_restore import cargos, field
from twoinst import Checks, start


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(4)
    print('  rivals:', sp(host, 'rivalry mode rivals'))
    ck(wait(lambda: 'rivals=1' in sp(guest, 'rivalry')), 'guest enters Space Rivals')
    declarations = [line for line in sp(host, 'rows').splitlines() if ' | Declare war' in line]
    ck(bool(declarations) and all('Bob' in line for line in declarations),
       f'each declaration names its target even across a page break: {declarations}')
    print('  ally:', sp(host, 'rivalry ally 1'))
    time.sleep(1)
    print('  accept:', sp(guest, 'rivalry accept 0'))
    ck(wait(lambda: '1=ally' in sp(host, 'rivalry') and '0=ally' in sp(guest, 'rivalry')), 'both show an alliance')
    print('  stock:', sp(guest, 'trade spice 0 10'), sp(guest, 'trade spice 1 10'))
    # Delay an allied direct gift until war, independently of the colony offer.
    cargo_before = (cargos(host), cargos(guest))
    refunds = field(sp(guest, 'gift'), 'back_paid')
    print('  delay gift:', sp(host, 'gift hold 1'))
    ck('given 1' in sp(guest, 'give 1') and wait(lambda: field(sp(host, 'gift'), 'held') == 1, 5),
       'an allied direct gift is in flight')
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
        print('  release gift:', sp(host, 'gift hold 0'))
        ck(wait(lambda: field(sp(guest, 'gift'), 'back_paid') == refunds + 1, 5),
           'a direct gift already in flight is refunded once after war')
        ck((cargos(host), cargos(guest)) == cargo_before, 'both inventories match their pre-gift contents')
        ck('given 0' in sp(guest, 'give 1'), 'war blocks a new direct gift before taking spice')
        ck((cargos(host), cargos(guest)) == cargo_before, 'neither hold changes on a blocked gift')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
