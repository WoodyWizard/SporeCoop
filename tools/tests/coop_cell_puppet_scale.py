#!/usr/bin/env python3
"""BUG-0519: Cell: the partner's own cell (its puppet) is drawn off while a level change rescales the
worlds.

A level change rescales each game's world over ~3.5 s (WorldScaleStep: every position times old / new
world scale G+0x514C about the origin, docs/re/cell.md#cell-world-scale), on each game at its own
moment. The players' own cells travel in MSG_PLAYER_STATE in the sender's scale; before the fix the
receiver drew them unchanged, so for those seconds the partner's cell was drawn where the sender's
scale put it, not where it is in the receiver's world.

Two games in the Cell fixture, both cells idle near (100, 100) (an idle cell's position times the
world scale stays the same through the change). The host's food goes up until its level changes,
twice; every 0.25 s during each change both games print their scale, their own cell and the
partner's puppet in one frame (`coop.pool scalepos`). The error is the distance between the puppet
and the partner's own cell in the drawing game's metres (both points times their game's scale,
divided by the drawing game's scale). Checks: under 1.5 m in 90 % of the samples of each direction
(host draws guest, guest draws host).

  coop_cell_puppet_scale.py --last-tier   (BUG-1834: levels 10 and 9 in Cell Rivals)
  coop_cell_puppet_scale.py   (SPORE_FIX_OFF=cell.puppet_scale: tens of metres, it FAILS)"""
import argparse
import math
import re
import time

from harness import waiter
from twoinst import Checks, forget_settings, start

LIMIT = 1.5


def scalepos(con):
    out = con.call('coop.pool scalepos')['out']
    sc = re.search(r'scale=([\d.]+)', out)
    me = re.search(r'me=\((-?[\d.]+) (-?[\d.]+)\)', out)
    pp = {int(i): (float(x), float(y)) for i, x, y in re.findall(r'p(\d)=\((-?[\d.]+) (-?[\d.]+)\)', out)}
    if not sc or not me:
        return None
    return float(sc.group(1)), (float(me.group(1)), float(me.group(2))), pp


def level(con):
    m = re.search(r'level=(-?\d+)', con.call('coop.pool')['out'])
    return int(m.group(1)) if m else None


def playing(con):
    m = re.search(r'input_lock=(-?\d+)', con.call('coop.uistate')['out'])
    return m and int(m.group(1)) == 0 and 'cine=0' in con.call('coop.pool')['out']


wait = waiter(step=0.5)


def errors(host, guest):
    """(host draws the guest, guest draws the host) in the drawing game's metres, None when missing"""
    h, g = scalepos(host), scalepos(guest)
    if not h or not g:
        return None, None, h, g
    hs, hme, hp = h
    gs, gme, gp = g
    e_h = math.dist([v * hs for v in hp[1]], [v * gs for v in gme]) / hs if 1 in hp else None
    e_g = math.dist([v * gs for v in gp[0]], [v * hs for v in hme]) / gs if 0 in gp else None
    return e_h, e_g, h, g


def p90(v):
    v = sorted(v)
    return v[int(0.9 * (len(v) - 1))] if v else None


def last_tier():
    # BUG-1834: the two games have different, stable scales. Check actual positions after
    # a fresh spawn and a move, far enough from the origin to distinguish a 3x error.
    forget_settings()
    host, guest = start('cell')
    ck = Checks()
    try:
        for con in (host, guest):
            con.call('coop.pool invulnfor 120')
        host.call('coop.rivals mode cell rivals')
        if not ck(wait(lambda: all('active=1' in c.call('coop.pool rivals')['out'] for c in (host, guest)), 15),
                  'Cell Rivals active on both games'):
            return ck.result()
        host.call('coop.pool food 920')
        guest.call('coop.pool food 820')

        def settled():
            h, g = scalepos(host), scalepos(guest)
            return h and g and h[0] == 15000 and 4000 <= g[0] <= 6000

        if not ck(wait(settled, 35), f'host at level 10, guest at level 9 ({scalepos(host)}, {scalepos(guest)})'):
            return ck.result()
        guest.call('coop.pool rivals tpabs -3 -2')
        for phase, xy in [('spawn', '4 2'), ('move', '2 4')]:
            host.call('coop.pool rivals tpabs ' + xy)
            if phase == 'spawn':
                guest.call('coop.puppet respawn')
            time.sleep(1)
            recent = []
            for _ in range(8):
                _, e, h, g = errors(host, guest)
                if e is not None:
                    recent.append(e)
                time.sleep(0.25)
            print(f'  {phase}: host={h} guest={g} distances={recent}', flush=True)
            ck(len(recent) >= 6 and p90(recent) < LIMIT, f'{phase}: level 10 partner within {LIMIT} guest metres')
        ck.faults(host=host, guest=guest)
        return ck.result()
    finally:
        forget_settings()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--last-tier', action='store_true')
    if parser.parse_args().last_tier:
        return last_tier()
    host, guest = start('cell')
    ck = Checks()
    ck(wait(lambda: playing(host) and playing(guest), 40), 'both games play (the hatch is over)')
    guest.call('coop.pool tp 6 3')  # apart from the host, both still
    time.sleep(3)
    e_h, e_g, h, g = errors(host, guest)
    print(f'  before: host draws the guest {e_h} m off, guest draws the host {e_g} m off  {h} {g}', flush=True)
    ck(e_h is not None and e_g is not None and e_h < LIMIT and e_g < LIMIT, 'both puppets in place before a level change')
    all_h, all_g = [], []
    for k in range(2):
        l0 = level(host)
        for _ in range(8):  # food until the level changes (the total is shared)
            host.call('coop.pool food 30')
            time.sleep(0.4)
            if level(host) != l0:
                break
        l1 = level(host)
        ck(l0 is not None and l1 is not None and l1 > l0, f'level change {k + 1}: the host grew ({l0} -> {l1})')
        t0 = time.time()
        eh, eg = [], []
        while time.time() - t0 < 6.0:
            e_h, e_g, h, g = errors(host, guest)
            if e_h is not None:
                eh.append(e_h)
            if e_g is not None:
                eg.append(e_g)
            if h and g:
                print(f'  level {l1} t+{time.time() - t0:.1f}: scale host {h[0]:.3f} guest {g[0]:.3f}  '
                      f'host draws the guest {e_h if e_h is None else round(e_h, 2)} m off, '
                      f'guest draws the host {e_g if e_g is None else round(e_g, 2)} m off', flush=True)
            time.sleep(0.25)
        print(f'  level change {k + 1}: p90 host draws the guest {p90(eh)}, guest draws the host {p90(eg)}', flush=True)
        all_h += eh
        all_g += eg
        time.sleep(2)
    ph, pg = p90(all_h), p90(all_g)
    ck(ph is not None and ph < LIMIT, f'the host draws the guest\'s cell where it is while the worlds rescale (p90 {ph} m)')
    ck(pg is not None and pg < LIMIT, f'the guest draws the host\'s cell where it is while the worlds rescale (p90 {pg} m)')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
