#!/usr/bin/env python3
"""BUG-1960: changing the next stage mode revokes a guest's first Ready click on all three screens."""
import time

from coop_ui import Ui
from party import Party
from twoinst import Checks, forget_settings


def main():
    forget_settings()
    party = Party.start('civ', 3)
    ck = Checks()
    try:
        host, bob, carol = party.host, party.byname('Bob'), party.byname('Carol')
        host.call('coop.rivals preset all_together')
        time.sleep(2)
        print(host.call('coop.vote ship').splitlines()[:2], flush=True)
        hu, bu, cu = [Ui(p.con, p.name) for p in (host, bob, carol)]
        if not ck(hu.wait(lambda s: s['votemode']['vis'], 10, 'stage toggle'), 'the vote can change Space mode'):
            return ck.result()
        ck(bu.wait(lambda s: s['votereject']['vis'], 8, 'first vote') and bu.click('ready'),
           'Bob clicks Ready, Carol waits')
        ck(hu.wait(lambda s: 'ready 2/3' in s['world'], 6, 'ready 2/3'), 'host sees the first approval')
        before = hu.state()['votemode']['text']
        ck(hu.click('votemode'), 'host changes next stage mode')
        ck(hu.wait(lambda s: before != s['votemode']['text'], 6, 'changed mode'), 'host changed the stage rules')
        for ui in (hu, bu, cu):
            st = ui.wait(lambda s: 'ready 1/3' in s['world'] and 'Rivals' in s['world'], 5, 'Rivals and 1/3')
            ck(st, f"{ui.who} sees only the host ready: {ui.state().get('world')}")
        ck(bu.state()['ready']['text'] == "I'm ready", 'Bob sees an invitation to confirm the new rules')
        ck(bu.click('ready') and hu.wait(lambda s: 'ready 2/3' in s['world'], 5, 'renewed approval'),
           'a single click reconfirms the new mode')
        ck(host.call('coop.vote').startswith('vote active'), 'Carol still has a choice')
        for p in party.all:
            ck.faults(**{p.name: p.con})
        return ck.result()
    finally:
        party.stop()
        forget_settings()


if __name__ == '__main__':
    raise SystemExit(main())
