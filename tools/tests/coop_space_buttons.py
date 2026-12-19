"""Hold the same Space page button callbacks as F9 while offers and relations change."""

import re
import time

from coop_space_trade import sp, wait
from coop_space_trade_restore import cargos
from twoinst import Checks, start


def press(con, text, button, defer=False):
    for line in sp(con, 'rows').splitlines():
        if text in line and ' | ' + button in line:
            result = sp(con, 'press', line.split(':')[0], 'defer' if defer else '')
            print('  ', line, '->', result)
            return result.startswith(("deferred '" if defer else "pressed '") + button)
    return False


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(4)

    ck('offered' in sp(host, 'contracts offer survey 1'), 'the host offers a survey')
    ck(press(host, 'Contract:', 'Accept', True), 'save Accept for the first survey')
    ck('cancelled' in sp(host, 'contracts cancel') and 'offered' in sp(host, 'contracts offer survey 2'),
       'a different contract replaces it')
    ck('replayed' in sp(host, 'press replay'), 'click the old Accept button')
    ck('crew=-' in sp(host, 'contracts'), 'the replacement contract has no accidental participant')
    ck(press(host, 'Contract:', 'Accept') and 'crew=0' in sp(host, 'contracts'), 'fresh Accept joins the replacement')
    sp(host, 'contracts cancel')

    print('  rivals:', sp(host, 'rivalry mode rivals'))
    ck(wait(lambda: 'rivals=1' in sp(guest, 'rivalry')), 'guest enters Space Rivals')
    ck(press(host, '', 'Declare war', True), 'save Declare war for a neutral rival')
    print('  ally:', sp(host, 'rivalry ally 1'))
    time.sleep(1)
    print('  accept:', sp(guest, 'rivalry accept 0'))
    allied = lambda: '1=ally' in sp(host, 'rivalry') and '0=ally' in sp(guest, 'rivalry')
    ck(wait(allied), 'both show an alliance')
    print('  stock:', sp(guest, 'trade spice 0 10'), sp(guest, 'trade spice 1 10'))
    ck(wait(lambda: re.search(r' \| Offer \d+', sp(guest, 'rows'))), 'guest has a trade offer')
    ck(press(guest, ' buys ', 'Offer ', True), 'save an offer for an allied rival')
    ck('replayed' in sp(host, 'press replay'), 'click the old neutral-rival action')
    ck(allied(), 'a stale war button cannot break the new alliance')
    print('  allies:', sp(host, 'rivalry mode allies'))
    ck(wait(lambda: 'rivals=0' in sp(guest, 'rivalry') and ' | Sell ' in sp(guest, 'rows')),
       'trade now uses instant sales')
    before = cargos(guest)
    ck('replayed' in sp(guest, 'press replay'), 'click the old Offer button')
    ck(bool(before) and cargos(guest) == before, 'an old offer cannot become an instant sale')
    ck(press(guest, ' buys ', 'Sell ') and cargos(guest) != before, 'a fresh sale takes spice')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
