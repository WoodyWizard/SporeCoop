#!/usr/bin/env python3
"""BUG-1947: compare the F9 amount with both holds as a stack runs low."""
import time

from coop_space_map import no_movie, sp, wait
from coop_space_trade_restore import cargos
from coop_ui import Ui, VK_F9
from twoinst import Checks, start


def main():
    host, guest = start('space')
    ck = Checks()
    time.sleep(3)
    for con in (host, guest):
        no_movie(con)
        for key, count in cargos(con).items():
            sp(con, f'trade take {key} {count}')
    sp(host, 'trade spice 0 14')
    sp(guest, 'trade spice 0 1')
    ui = Ui(host, 'host')
    if ui.state().get('open') != '1':
        host.call(f'key {VK_F9}')
    for count, amount in [(14, 10), (4, 4)]:
        st = ui.wait(lambda s: s['open'] == '1' and s['give']['vis'] and str(count) in s['creation'],
                     8, f'cargo {count}')
        ck(st and st['give']['text'] == f'Give {amount} to Bob', f"{count} left: {(st or {}).get('give')}")
        if amount == 4:
            for lang, cap in [('ru', 'Дать 4: Bob'), ('hu', '4 adása: Bob'), ('es', 'Dar 4 a Bob'),
                              ('zh', '赠送4给 Bob'), ('en', 'Give 4 to Bob')]:
                host.call(f'coop.uistate lang {lang}')
                ck(ui.wait(lambda s: s['give']['vis'] and s['give']['text'] == cap, 4, lang),
                   f"{lang} shows the remainder and recipient: {ui.state()['give']['text']!r}")
        ck(ui.click('give'), 'clicked the displayed amount')
        ok = wait(lambda: sum(cargos(guest).values()) == 15 - count + amount, 10)
        ck(ok and sum(cargos(host).values()) == count - amount,
           f'transfer {amount}: {cargos(host)} and {cargos(guest)}')
    ck(ui.wait(lambda s: not s['give']['vis'], 6, 'empty cargo'), 'no offer with an empty hold')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
