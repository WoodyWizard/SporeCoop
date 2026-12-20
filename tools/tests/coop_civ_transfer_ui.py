#!/usr/bin/env python3
"""BUG-1970, BUG-1971: exercise the F9 gift controls with a mixed three-player roster."""
import argparse

from coop_civ_own_money import counter, has_wallet, money, setting, wait, write_money
from party import Party
from twoinst import Checks


def named(s, name):
    return s['civsend']['vis'] and name in s['civsend']['text']


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--players', type=int, default=3, choices=[3])
    party = Party.start('civ', parser.parse_args().players)
    ck = Checks()
    try:
        host, bob, carol = party.host, party.byname('Bob'), party.byname('Carol')
        if not party.check_together(ck, 'start'):
            return ck.result()
        for player in (bob, carol):
            ck(party.leave(player), f'{player} left before changing the session setting')
        bob.call('coop.manifest plant civ 1 1')
        setting(host.con, 'on')
        write_money(host.con, 6000)
        # The old world briefly looks ready until the rejoin loads the new copy.
        if not ck(party.join(bob), 'the legacy guest joined first'):
            return ck.result()
        if not ck(party.join(carol) and wait(lambda: has_wallet(carol.con), 40), 'Carol has a wallet'):
            return ck.result()
        ids = party.ids()
        print('  roster:', ids, 'Carol:', money(carol.con), 'host:', money(host.con), flush=True)
        ck(not has_wallet(bob.con), 'Bob plays with shared money')
        ui, _ = party.open_window(host)
        if named(ui.state(), 'Carol'):
            ui.click('civsendnext')
        st = ui.wait(lambda s: named(s, 'Bob') and s['civsendnext']['vis'], 5, 'picker without a wallet')
        ck(st, 'Alice can cycle past Bob without sending him money')
        if st:
            ui.click('civsend')
            ck(counter(host.con, 'transfers') == 0 and 'no wallet' not in ui.state().get('status', ''),
               'the unavailable payment button is disabled')
        before = money(carol.con)
        if ck(ui.click('civsendnext') and ui.wait(lambda s: named(s, 'Carol'), 5, 'Carol'),
              'select Carol from the wallet row'):
            ck(ui.click('civsend') and wait(lambda: counter(host.con, 'transfers') == 1
                                           and money(carol.con) >= before + 500, 8),
               'the gift reaches Carol in her game')
        guest, _ = party.open_window(carol)
        if not ck(guest.wait(lambda s: s['civsendnext']['vis'], 8, 'guest picker'), 'Carol has two partners'):
            return ck.result()
        if not named(guest.state(), 'Bob'):
            guest.click('civsendnext')
        if not ck(guest.wait(lambda s: named(s, 'Bob'), 5, 'Bob') and guest.click('civsend'),
                  'Carol requests a gift for Bob'):
            return ck.result()
        line = guest.state().get('status', '')
        print('  guest status:', line, flush=True)
        ck('Sent $500' not in line, 'a guest request is not reported as paid')
        ck(guest.wait(lambda s: any('Partner has no wallet' in t for t in s['chat']), 7, 'host refusal'),
           'Carol receives the reason for refusal')
        ck(not any('Partner has no wallet' in t for t in ui.state()['chat']), 'the refusal is private')
        ck(counter(carol.con, 'transfers') == 0, 'no completed transfer counted on submission')
        n = counter(host.con, 'transfers')
        before = money(host.con)
        ck(guest.click('civsendnext') and guest.wait(lambda s: named(s, 'Alice'), 5, 'Alice')
           and guest.click('civsend'), 'Carol sends a valid gift to Alice')
        ck(wait(lambda: counter(host.con, 'transfers') == n + 1 and money(host.con) >= before + 500, 8),
           'the host accepts the valid request and receives the money')
        ck(guest.wait(lambda s: any('Carol sent $500 to Alice' in t for t in s['chat']), 6, 'confirmation'),
           'the guest sees confirmation for the accepted transfer')
        ck.faults(host=host.con, bob=bob.con, carol=carol.con)
        return ck.result()
    finally:
        party.stop()


if __name__ == '__main__':
    raise SystemExit(main())
