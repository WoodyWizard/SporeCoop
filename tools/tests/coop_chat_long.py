#!/usr/bin/env python3
"""A reliable message bigger than one packet (BUG-0034) and host-to-guest reliable progress at low
host FPS (BUG-2129):
1. The guest sends a 1500-character chat line, then a short one. Both must reach the host's chat
   (what its chat window shows), and the guest's connection must not be stuck (pending messages) or
   flood the host with empty packets.
2. Under `frame.limit 125` on the host, the host sends a 300-byte chat line and a follow-up short
   line to the guest; both must reach the guest without stalling behind unreliable traffic, and
   `frame.limit auto` is always restored in cleanup.

  coop_chat_long.py [--without-fix]   (--without-fix: coop.fix net.big_reliable off on the guest, the
                                       code before the fix, so the test must FAIL)"""
import re
import sys
import time

from twoinst import Checks, start


def conn(con):
    """(sent, pending) of the first connection line of coop.status"""
    m = re.search(r'sent=(\d+) .*pending=(\d+)', con.call('coop.status')['out'])
    return (int(m.group(1)), int(m.group(2))) if m else (None, None)


def main():
    without = '--without-fix' in sys.argv
    host, guest = start()
    ck = Checks()
    host_limited = False
    try:
        if without:
            print(' ', guest.call('coop.fix net.big_reliable off')['out'].strip().replace('\n', ' '))
        long_text = 'L' + 'x' * 1498 + 'Z'
        print(' ', guest.call('coop.say ' + long_text)['out'].strip())
        print(' ', guest.call('coop.say after-the-long-one')['out'].strip())
        s0, _ = conn(guest)
        t0 = time.time()
        got_long = got_short = False
        while time.time() - t0 < 15 and not (got_long and got_short):
            hs = host.call('coop.status')['out']
            got_long = long_text in hs
            got_short = 'after-the-long-one' in hs
            time.sleep(1)
        time.sleep(3)
        s1, pending = conn(guest)
        t1 = time.time()
        rate = (s1 - s0) / (t1 - t0) if s0 is not None and s1 is not None else -1
        print(f'  host chat: long={got_long} short={got_short}; guest packets to the host {rate:.0f}/s, pending={pending}')
        ck(got_long, 'the host shows the 1500-character line')
        ck(got_short, 'the host shows the line sent after it')
        ck(pending is not None and pending < 5, f'nothing stays queued on the guest ({pending})')
        ck(0 <= rate < 300, f'no flood of empty packets ({rate:.0f} packets/s; a stuck message made ~5000/s on a LAN)')

        # BUG-2129: host-to-guest 300-byte chat + follow-up while host runs at 8 FPS (frame.limit 125)
        if not without:
            print('  host:', host.call('frame.limit 125')['out'].strip().replace('\n', ' '))
            host_limited = True
            host_300 = 'H' + 'y' * 298 + 'E'
            print(' ', host.call('coop.say ' + host_300)['out'].strip())
            print(' ', host.call('coop.say host-after-300b')['out'].strip())
            hs0, _ = conn(host)
            ht0 = time.time()
            got_h300 = got_hshort = False
            while time.time() - ht0 < 15 and not (got_h300 and got_hshort):
                gs = guest.call('coop.status')['out']
                got_h300 = host_300 in gs
                got_hshort = 'host-after-300b' in gs
                time.sleep(0.5)
            hs1, hpending = conn(host)
            ht1 = time.time()
            hrate = (hs1 - hs0) / max(0.01, ht1 - ht0) if hs0 is not None and hs1 is not None else -1
            print(f'  guest chat (host frame.limit 125): 300B={got_h300} short={got_hshort}; '
                  f'host packets {hrate:.0f}/s, pending={hpending}')
            ck(got_h300, 'the guest shows the host 300-byte line under frame.limit 125 (BUG-2129)')
            ck(got_hshort, 'the guest shows the host follow-up line under frame.limit 125 (BUG-2129)')
            ck(hpending is not None and hpending < 5, f'nothing stays queued on the host ({hpending})')
            ck(0 <= hrate < 300, f'no host packet flood under frame.limit 125 ({hrate:.0f} packets/s)')
    finally:
        if host_limited:
            print('  host:', host.call('frame.limit auto')['out'].strip().replace('\n', ' '))
        if without:
            guest.call('coop.fix net.big_reliable on')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
