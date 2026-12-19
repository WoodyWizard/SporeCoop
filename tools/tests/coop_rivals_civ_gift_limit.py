#!/usr/bin/env python3
"""BUG-1958: a Civ Rivals gift must fit in the receiving ally's treasury."""

import twoinst
from coop_rivals_civ import cr_out, parse_cr, rivals_out, wait_for
from twoinst import Checks, start


def main():
    twoinst.forget_settings()
    host, guest = start('civ_npc')
    ck = Checks()
    try:
        host.call('coop.rivals mode civ rivals')
        host.call('coop.rivals fasttimers 1')
        ready = wait_for(lambda: 'assigned=2' in cr_out(host) and 'swap=1' in cr_out(guest))
        if not ck(bool(ready), 'two nations assigned, guest controls its own nation'):
            return ck.result()
        host.call('coop.rivals ally 1')
        wait_for(lambda: '0->1:ally' in rivals_out(guest), 8.0)
        guest.call('coop.rivals accept 0')
        if not ck(bool(wait_for(lambda: '0-1=Ally' in rivals_out(host) and '0-1=Ally' in rivals_out(guest))),
                  'both nations are allies'):
            return ck.result()

        host.call('coop.civ rivals addmoney 0 2000')
        host.call('coop.civ rivals addmoney 1 999999')
        before = parse_cr(cr_out(host))[1]
        ck(before[1]['wealth'] >= 999999, 'recipient is at the gift balance limit')
        for kind in ('money', 'spice'):
            result = host.call(f'coop.civ rivals gift 1 {kind} 500')['out'].strip()
            hdr, after, _, _ = parse_cr(cr_out(host))
            ck(result.startswith('error') and hdr['gifts'].startswith('0/'),
               f'{kind} gift refused at the limit ({result}, gifts={hdr["gifts"]})')
            ck(after[0]['wealth'] >= before[0]['wealth'] and after[1]['wealth'] >= before[1]['wealth'],
               f'neither nation loses money ({before[0]["wealth"]} -> {after[0]["wealth"]}, '
               f'{before[1]["wealth"]} -> {after[1]["wealth"]})')

        # A valid gift still reaches the guest's live treasury when there is enough room.
        host.call('coop.civ rivals addmoney 1 -5000')
        before = parse_cr(cr_out(host))[1]
        result = host.call('coop.civ rivals gift 1 money 500')['out'].strip()
        after = parse_cr(cr_out(host))[1]
        ck(result == 'ok' and after[0]['wealth'] <= before[0]['wealth'] - 400
           and after[1]['wealth'] >= before[1]['wealth'] + 400, 'ordinary gift debits and credits both nations')
        synced = wait_for(lambda: abs(int(parse_cr(cr_out(guest))[0]['player_money']) - after[1]['wealth']) <= 100, 8)
        ck(bool(synced), 'guest sees the updated treasury')
        ck.faults(host=host, guest=guest)
        return ck.result()
    finally:
        twoinst.forget_settings()


if __name__ == '__main__':
    raise SystemExit(main())
