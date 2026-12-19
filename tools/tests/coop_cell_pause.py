#!/usr/bin/env python3
"""Cell: a guest in its pause menu while its mirrors churn keeps the cell broadphase intact (BUG-0348).

The game's cell broadphase (SweepPrune at cCellGame+0x4104) queues each new cell's endpoints in
pending arrays of 2 x 4096 entries (AddObject 0xBBB290, no bound check) and empties them only in its
sweep, inside SimUpdate. In the pause menu SimUpdate does not run, but a guest still creates mirrors
for the host's cells (state rounds). Seen: a 4-player campaign guest sat in the pause menu for over a
minute (lab 20261031-120025 campaign#1, Bob): its broadphase then left 782 objects open per sweep
(BUG-0337's mystery) and its game found a corrupted heap when the Cell pools were freed on the way to
Creature, then froze.

1. Two players in Cell, food 300 on the host (more cells). The guest opens its pause menu (Esc).
2. While it is paused the guest's mirrors are removed --rounds times (`coop.pool zap 5000`); the
   host's next states create them again. The broadphase's pending count (`coop.pool sap` pending=,
   the game's own header) must stay within its arrays (8192 entries).
3. Resume: the broadphase's order is intact (no object left open at the end of the game's sweep
   order, `open_at_end=0`), the guest mirrors the host's cells again.
4. The guest leaves the session and then the Cell stage for the galaxy menu (`coop.menu`: the game
   frees the Cell pools and the broadphase, 0xE7F9B0): its game still answers, and no game faulted (the lab checks the logs and crash reports too).
cell.sap_pending off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-123042-fix-w22-cell:cell_pause) (pending grows past 20000 entries, objects left open).
The churn holds the guest's mirrors on purpose (BUG-0348: no new cell while the pending list is near
full): the guest really lacks the host's cells until it resumes, a sync-check MISMATCH the test makes
itself (BUG-0379: `c: 700 missing` in 6 of 6 runs). The rounds are marked `LAB-MARK sync-force`
for the lab's gate, and after the resume a sync-check of its own must find the two games equal.

--rejoin (BUG-0308, the campaign guest Dave of lab 20261030-104149 campaign_short#3: the pause menu
open for a minute while its mirrors churned, then a leave and join and the host's world): after the
churn, still paused, the guest leaves the session and joins again (all mirrors made at once), the
host's world arrives and the guest leaves the stage for the galaxy menu to load it (the teardown
0xE7F9B0 under SimUpdate, where Dave's game found the corrupted heap). Its game must come back with
the world in Cell and no game may fault. cell.sap_pending off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-123042-fix-w22-cell:cell_pause).

  SPORE_LANE=8 python3 tools/tests/coop_cell_pause.py [--rounds 12] [--rejoin]
"""
import argparse
import re
import time

from harness import pool_num as num
import lane
import uifind
from coop_cell_warm_reconnect import wait_cell_ready, warm_stats
from coop_rejoin_net import log_times
from twoinst import Checks, alive, lab_mark, start, wait_guest_in

CAP = 8192  # entries per pending array: 2 x the object capacity (4096)


def sap(con):
    out = con.call('coop.pool sap')['out']
    return {k: int(v) for k, v in re.findall(r'\b(endpoints|pending|held|removed|open_at_end|dup_min|live_objects)=(-?\d+)', out)}


def sync_counts(con):
    m = re.search(r'checks (\d+) ok (\d+) differs (\d+) mismatch (\d+)', con.call('coop.diag')['out'] or '')
    return tuple(int(x) for x in m.groups()) if m else None


def faults(con):
    m = re.search(r'total faults: (\d+)', con.call('exc')['out'] or '')
    return int(m.group(1)) if m else None


def rejoin_paused(ck, host, guest):
    """BUG-0308: the paused guest leaves and joins; the host's world arrives, the guest leaves Cell to load it"""
    before = warm_stats(guest)
    if not ck(before is not None, '5. guest exposes world transfer counters'):
        lab_mark('sync-force', 'off')
        return ck.result()
    print('  guest:', guest.call('coop.leave')['out'].strip()[:100], flush=True)
    time.sleep(5)
    t = time.time()
    # BUG-1936: do_join snapshots the resume receipt synchronously. Force a full transfer for this
    # join only, so the game must actually free the paused pool. Keep the host and later joins unchanged.
    try:
        if before['enabled']:
            guest.call('coop.fix cell.warm_reconnect off')
        guest.call(lane.JOIN)
    finally:
        if before['enabled']:
            guest.call('coop.fix cell.warm_reconnect on')
    time.sleep(1.5)
    if alive(lane.GUEST):
        s = sap(guest)
        print(f'  guest after the join (paused: {bool(uifind.shown(guest, "Resume Game"))}): {s}', flush=True)
    reloaded = None
    while time.time() - t < 150:
        if not (alive(lane.GUEST) and alive(lane.HOST)):
            break
        events = log_times(lane.GUEST, t, {'left': r'world: leaving the stage to the galaxy menu',
                                           'loading': r'world: loading from the galaxy menu'})
        if 'left' in events and 'loading' in events and wait_guest_in(host, guest, timeout=2):
            reloaded = time.time() - t
            break
        time.sleep(2)
    lab_mark('sync-force', 'off')
    up = alive(lane.GUEST)
    ck(up, '5. the guest\'s game answers after it left the Cell stage for the host\'s world')
    ck(reloaded is not None, f'5. the guest came back in Cell with the host\'s world ({reloaded and round(reloaded, 1)} s)')
    if up and alive(lane.HOST) and reloaded is not None:
        after = warm_stats(guest)
        ck(after and after['world_offers_recv'] > before['world_offers_recv']
           and after['warm_resumes'] == before['warm_resumes'] and after['enabled'] == before['enabled'],
           '5. a fresh world arrived and the original warm reconnect setting is intact')
        ck(wait_cell_ready(host, guest, timeout=20), '5. mirrors and both partner cells returned after reload')
        s = sap(guest)
        ck(0 <= s.get('pending', -1) <= CAP and s.get('open_at_end') == 0 and s.get('dup_min') == 0,
           f'5. reloaded broadphase has bounded pending entries and intact order ({s})')
    for name, con, inst in (('host', host, lane.HOST), ('guest', guest, lane.GUEST)):
        n = faults(con) if alive(inst) else None
        ck(n == 0, f'5. {name}: no caught fault ({n})')
    return ck.result()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rounds', type=int, default=12)
    ap.add_argument('--rejoin', action='store_true',
                    help='BUG-0308: still paused, the guest rejoins and leaves the stage for the host\'s world')
    a = ap.parse_args()
    ck = Checks()
    host, guest = start('cell')
    t0 = time.time()
    while time.time() - t0 < 30 and (num(guest, 'mirrors') or 0) < 10:
        time.sleep(1)
    host.call('coop.pool food 300')
    time.sleep(10)
    print('  guest before:', sap(guest), flush=True)
    guest.call('key esc')
    time.sleep(2)
    paused = uifind.shown(guest, 'Resume Game')
    ck(bool(paused), f'1. the guest\'s pause menu is open ({paused})')
    peak = 0
    lab_mark('sync-force', 'on')  # the churn holds the guest's mirrors: missing on purpose until the resume
    for i in range(a.rounds):
        guest.call('coop.pool zap 5000')
        time.sleep(2.5)
        s = sap(guest)
        peak = max(peak, s.get('pending', 0))
        print(f'  round {i + 1}: {s}', flush=True)
    ck(peak <= CAP, f'2. the broadphase\'s pending entries stay within its arrays while paused (peak {peak} of {CAP})')
    if a.rejoin:
        return rejoin_paused(ck, host, guest)
    for _ in range(3):
        if not uifind.shown(guest, 'Resume Game'):
            break
        uifind.press(guest, 'Resume Game')
        time.sleep(1.0)
    time.sleep(6)
    s = sap(guest)
    print('  guest after resume:', s, flush=True)
    ck(s.get('pending', -1) == 0 and s.get('open_at_end', -1) == 0 and s.get('dup_min', -1) == 0,
       f'3. the broadphase\'s order is intact after the pause (pending {s.get("pending")}, left open {s.get("open_at_end")}, '
       f'duplicates {s.get("dup_min")})')
    m = num(guest, 'mirrors') or 0
    ck(m > 100, f'3. the guest mirrors the host\'s cells again ({m})')
    time.sleep(4)
    lab_mark('sync-force', 'off')
    # the host's own sync-check: the guest has the host's cells again (an OK, no difference)
    c0 = sync_counts(host)
    host.call('coop.diag sync now')
    c1 = c0
    t0 = time.time()
    while time.time() - t0 < 20 and c0 and c1 and c1[1] == c0[1] and c1[3] == c0[3]:  # an OK or a MISMATCH
        time.sleep(1)
        c1 = sync_counts(host)
    print(f'  host sync-check counts (checks ok differs mismatch): {c0} -> {c1}', flush=True)
    ck(c0 and c1 and c1[1] > c0[1] and c1[3] == c0[3],
       f'3. after the resume the host\'s sync-check finds the guest equal ({c0} -> {c1})')
    print('  guest:', guest.call('coop.leave')['out'].strip()[:100], flush=True)
    time.sleep(3)
    # out of the Cell stage (the galaxy menu): the game frees the Cell pools and the broadphase
    # (0xE7F9B0), where the campaign's guest found the corrupted heap
    print('  guest:', (guest.call('coop.menu').get('out') or '').strip()[:100], flush=True)
    t0 = time.time()
    while time.time() - t0 < 40:
        time.sleep(2)
        try:
            if 'Cell' not in (guest.call('game.mode').get('out') or ''):
                break
        except (OSError, ValueError):
            break
    try:
        mode = (guest.call('game.mode').get('out') or '').strip()
    except (OSError, ValueError) as e:  # a frozen or dead game
        mode = ''
        print(f'  guest console: {e!r}', flush=True)
    print('  guest after leaving:', mode[:100], flush=True)
    ck(bool(mode) and 'Cell' not in mode, f'4. the guest\'s game answers after leaving the Cell stage ({mode[:40]})')
    for name, con in (('host', host), ('guest', guest)):
        n = faults(con)
        ck(n == 0, f'4. {name}: no caught fault ({n})')
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
