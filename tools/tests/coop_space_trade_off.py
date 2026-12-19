"""Space trade (BUG-1972): closing trade returns outstanding offers and refuses late gifts.

Force the session change without unloading either world to keep reservations and callbacks alive.
A guest still using the defaults imitates an order sent before the host's settings update arrived.
"""
import re
import time

import settings_lib as sl
from coop_space_buttons import press
from coop_space_trade import BOMB, ammo, money, sp, wait
from coop_space_trade_restore import cargos, field
from twoinst import Checks, forget_settings, start


def main():
    forget_settings()
    host, guest = start('space')
    try:
        return run(host, guest)
    finally:
        guest.call('coop.fix settings.all on')
        sl.reset([host], ['space.trade'])
        forget_settings()


def run(host, guest):
    ck = Checks()
    time.sleep(4)
    print('  rivals:', sp(host, 'rivalry mode rivals'))
    ck(wait(lambda: 'rivals=1' in sp(guest, 'rivalry')), 'both games use separate budgets')
    print('  ally:', sp(host, 'rivalry ally 1'))
    time.sleep(1)
    print('  accept:', sp(guest, 'rivalry accept 0'))
    ck(wait(lambda: '1=ally' in sp(host, 'rivalry') and '0=ally' in sp(guest, 'rivalry')), 'the players are allied')
    print('  charges:', sp(guest, 'tool add', '0x' + BOMB), sp(guest, 'trade ammo', BOMB, 12))
    print('  stock:', sp(guest, 'trade spice 0 10'), sp(guest, 'trade spice 1 10'))
    ck(wait(lambda: re.search(r' \| Offer \d+', sp(guest, 'rows'))), 'a deal is available')
    ck(press(guest, ' buys ', 'Offer ', True), 'keep a copy of the offer button')
    stock = cargos(host), cargos(guest)
    budgets = money(host), money(guest)
    print('  reserve:', sp(guest, 'trade sell 1'))
    ck(wait(lambda: field(sp(host, 'trade'), 'offers') == 1) and cargos(guest) != stock[1],
       'one offer is waiting and its spice is reserved')
    ck(sl.force(host, [guest], 'space.trade', 'off') and sl.get(guest, 'space.trade') == 0, 'trade disabled')

    def settled():
        return field(sp(host, 'trade'), 'offers') == 0 and field(sp(guest, 'trade'), 'pending') == 0

    ck(wait(settled, 5), 'the buyer declines its pending offer and the seller gets the reply')
    ck((cargos(host), cargos(guest)) == stock, 'the reserved spice returned without a timeout')
    ck('replayed' in sp(guest, 'press replay'), 'click the old Offer button')
    ck(field(sp(guest, 'trade'), 'offers_sent') == 1, 'the disabled button cannot send a new offer')

    # An old sender may still be using the defaults. The receiver must send a refusal.
    guest.call('coop.fix settings.all off')
    before = ammo(host)
    ck(ammo(guest) == 12 and sp(guest, 'trade give', BOMB, 5, 0).strip() == 'given', 'a late gift went out')
    ck(wait(lambda: ammo(guest) == 12 and settled(), 5), 'the sender recovered all five charges')
    ck(ammo(host) == before, 'the receiver kept no charges')
    ck((money(host), money(guest)) == budgets, 'neither budget changed')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
