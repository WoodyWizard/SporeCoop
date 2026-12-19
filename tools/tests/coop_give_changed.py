#!/usr/bin/env python3
"""BUG-1965: a departure between two lobby redraws must not redirect the visible Gift button."""
import time

from coop_space_give_pick import spice, wait
from party import Party
from twoinst import Checks


def main():
    party = Party.start('space_free', 3)
    ck = Checks()
    try:
        host, bob, carol = party.host, party.byname('Bob'), party.byname('Carol')
        ui, _ = party.open_window(host)
        st = ui.wait(lambda s: s['give']['vis'] and s['givenext']['vis'], 10, 'recipient picker')
        if not ck(st, 'two possible recipients'):
            return ck.result()
        if 'Carol' not in st['give']['text']:
            ui.click('givenext')
        if not ck(ui.wait(lambda s: 'Carol' in s['give']['text'], 6, 'Carol'), 'Carol is selected'):
            return ck.result()
        before = (spice(host), spice(bob))
        host.call('coop.uistate holdlobby 1')
        try:
            ck(party.leave(carol, 4), 'Carol left')
            ck('Bob' in host.call('coop.give target'), 'the roster now defaults to Bob')
            cap = ui.state()['give']['text']
            ck('Carol' in cap and ui.click('give'), f'the displayed button still names Carol ({cap})')
            time.sleep(1)
            after = (spice(host), spice(bob))
            ck(before == after, f'no redirected gift ({before} -> {after})')
        finally:
            host.call('coop.uistate holdlobby 0')
        ck(ui.wait(lambda s: s['give']['vis'] and 'Bob' in s['give']['text'], 6, 'updated recipient')
           and ui.click('give'), 'the refreshed button gives to Bob')
        ck(wait(lambda: spice(bob) == after[1] + 10 and spice(host) == after[0] - 10, 10),
           'only the explicit gift goes to Bob')
        for x in party.all:
            ck.faults(**{x.name: x.con})
        return ck.result()
    finally:
        party.stop()


if __name__ == '__main__':
    raise SystemExit(main())
