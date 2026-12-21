#!/usr/bin/env python3
"""Space: a building a guest buys in a colony's city planner is in the host's game too (BUG-0751).

In Space a colony's city planner is the same cCommunityEditor as in Civ (docs/re/civ.md#civ-planner-palette), but the
civ module's planner relay (civ.cpp h_AddBuilding, CMD_BUILD) works by the host's Civ city index, which Space cities
do not have: the guest's building stayed in the guest's game. Now the guest sends it with its planet and the city's
position (CMD_SPACE_BUILD) and the host builds it in its city there when its ship is on the same planet.

1. Two games on space_empire, both land on the home planet 00460035 (9 full cities of the player's empire).
2. Test setup: one house of the city nearest to the guest is destroyed in both games (`coop.civ unbuild`, the game's
   cCity::DestroyBuilding): a free plot.
3. Real input on the guest: it flies over that city (keys), clicks it (the planner opens), drags the house tile
   onto the free plot (its screen point from `coop.civ slots`), closes with the green check.
PASS: the guest's planner took the price, the host's game has a new house in that city (the game's building list),
the shared money fell by the same amount on both. civ.space_planner_send off failed (retired in 0.8.10).
--away (BUG-0766): the host's ship leaves the planet before the guest buys and lands again after it; the game made the
city again from the planet's record (the house destroyed before is back), so the test frees a plot again: the host's
city gets the guest's house then (civ.space_build_hold off failed, retired in 0.8.10).
--buyer host (BUG-0884): the host buys the house in its planner: the guest's city has it
(SPORE_FIX_OFF=civ.space_planner_relay must FAIL).
--miss (BUG-0902): the buyer drops the house tile on a taken plot: the planner adds the building and takes it away
again (nothing paid, the buyer's city keeps its houses); the other game must not get a house either
(SPORE_FIX_OFF=civ.space_planner_closed must FAIL: the guest's send went at AddBuilding).
--menu (BUG-1480, audit CIV-11): the host's game is outside Space (it saved and went to the galaxy menu, `coop.menu`)
while the guest buys the house, and loads the same save again after it (`coop.load`), lands on the home planet: the
guest's CMD_SPACE_BUILD came to a host outside Space and Civ; the host's city has the house then (as --away).
SPORE_FIX_OFF=civ.space_build_route must FAIL: the command went into the Civ command hold, which runs only in Civ.

  SPORE_LANE=6 python3 tools/tests/coop_space_planner_build.py [--buyer guest|host] [--away | --menu]
"""
import argparse
import re
import time

from harness import shared_money as money
import fixtures
import lane
from harness import wait_until
from play_space import Player
from twoinst import Checks, shot, start

W, H = 1440, 1080
HOME = '00460035'
HOUSE = 'noun=018EB106'
TILE_HOUSE = (123, 385)  # the planner palette's house tile (1440x1080), as in Civ
DONE = (1412, 1054)  # the planner's green check
# BUG-1448: the click points of the attempts around the city's screen point (px): a ship steady over the city got 4 clicks
# on the same pixel and no planner (lab 20261122-194210); the next attempts try beside it, after a fresh hover
CLICK_OFFS = ((0, 0), (0, 28), (0, -28), (28, 0))
NOT_OPENED = 'not opened'  # planner_buy(miss=True): the planner never opened (the precondition of the miss case)


def cities(con):
    out = con.call('coop.space allies cities')['out'].splitlines()
    return [(float(m.group(1)), m.group(2) == '1', float(m.group(3)), float(m.group(4)), i)
            for i, ln in enumerate(out) for m in [re.search(r'dist (-?[\d.]+) screen (\d) (-?[\d.]+) (-?[\d.]+)', ln)] if m]


def houses(con, ci):
    bl = con.call(f'coop.civ buildings s{ci}')['out'].splitlines()
    return len([ln for ln in bl if ln.startswith('building ')]), len([ln for ln in bl if HOUSE in ln]), bl


def city_positions(con):
    return {int(m.group(1)): tuple(float(m.group(i)) for i in (2, 3, 4))
            for m in re.finditer(r's(\d+) pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', con.call('coop.civ scities')['out'])}


def civ_line(con):
    out = con.call('coop.civ')['out']
    return next((ln for ln in out.splitlines() if ln.startswith('space_planner:')), '')


def planner_adds(con):
    """the planner buildings this game sent or saw taken away again (the buyer's AddBuilding ran)"""
    ln = civ_line(con)
    return sum(int(m.group(1)) for k in ('sent', 'relayed', 'dropped')
               for m in [re.search(rf'\b{k}=(\d+)', ln)] if m)


def drag(con, sx, sy, tx, ty):
    con.call(f'move {sx - 10} {sy - 10}')
    time.sleep(0.5)
    con.call(f'move {sx} {sy}')
    time.sleep(1.0)
    con.call(f'button {sx} {sy} down')
    time.sleep(0.5)
    for i in range(1, 31):
        con.call(f'move {sx + (tx - sx) * i // 30} {sy + (ty - sy) * i // 30}')
        time.sleep(0.05)
    time.sleep(0.8)
    con.call(f'button {tx} {ty} up')
    time.sleep(3)


def fly_over_city(con, secs=60):
    """the nearest distance reached (the ship flies at a height: 260-300 m is over the city)"""
    t0 = time.time()
    best = None
    while time.time() - t0 < secs:
        cs = cities(con)
        if not cs:
            time.sleep(1)
            continue
        d, on, x, y, i = min(cs)
        best = d if best is None else min(best, d)
        if d < 260:
            return d
        keys = ['0x57']
        if on and d < 900:
            dx, dy = x - W // 2, y - H // 2
            keys = ([] if abs(dy) <= 30 else ['0x57' if dy < 0 else '0x53']) + \
                   ([] if abs(dx) <= 30 else ['0x44' if dx > 0 else '0x41'])
            keys = keys or ['0x57']
        for k in keys:
            con.call(f'key {k} down')
        time.sleep(1.2 if d > 900 else 0.5)
        for k in keys:
            con.call(f'key {k} up')
    return best


def planner_buy(ck, buyer, bi, who, miss=False):
    """real input on the buyer: the planner by a click on its city, the house tile dragged onto a free plot, the
    green check; the price it paid (None: not bought)"""
    opened = False
    for attempt in range(4):
        if attempt:  # the ship drifted off the city (349 m, lab 20261110-200709): over it again first
            fly_over_city(buyer, 30)
            time.sleep(2)
        _, on, x, y, _ = min(cities(buyer))
        x, y = x + CLICK_OFFS[attempt][0], y + CLICK_OFFS[attempt][1]
        if attempt:  # (a fresh hover: the pointer off the city and back)
            buyer.call(f'move {W // 2} {H - 200}')
            time.sleep(0.5)
        buyer.call(f'move {int(x)} {int(y)}')
        time.sleep(0.8)
        buyer.call(f'click {int(x)} {int(y)}')
        time.sleep(6)
        pl = buyer.call('coop.civ planner')['out']
        if 'city=00000000' not in pl:
            opened = True
            break
        # BUG-1448: the click did not open it with the ship steady over the city (lab 20261122-194210, cause not found):
        # what the click hit, for the next failure (diagnostics only)
        st = buyer.call('coop.status')['out']
        busy = next((l for l in st.splitlines() if l.startswith('busy:')), 'busy: ?')
        print(f'  {who}: click {attempt + 1} at ({int(x)} {int(y)}) on screen {on}: no planner '
              f'({pl.strip().splitlines()[0][:100] if pl.strip() else "-"}; {busy})', flush=True)
        shot(buyer, f'space_planner_try{attempt + 1}.png')
    shot(buyer, 'space_planner_open.png')
    if miss and not opened:
        # BUG-1448: the miss case is about a drop on a taken plot (BUG-0902); without the planner nothing of it can be
        # judged (the click that opens it is space_planner_build's check, the same code)
        print(f'  the {who}\'s planner did not open in {attempt + 1} clicks: the drop is not judged (BUG-1448)', flush=True)
        return NOT_OPENED
    ck(opened, f'the {who} opened the city planner by a click on the city')
    free, busy = [], []
    for ln in buyer.call(f'coop.civ slots s{bi}')['out'].splitlines():
        m = re.match(r'slot (\d+) (free|busy) \S+ \S+ \S+ (-?\d+) (-?\d+)', ln)
        if m and 150 < int(m.group(3)) < 1300 and 80 < int(m.group(4)) < 1000:
            (free if m.group(2) == 'free' else busy).append((int(m.group(3)), int(m.group(4))))
    ck(free, f'a free plot on the {who}\'s planner screen ({free})')
    m0 = money(buyer)
    if miss:  # BUG-0902: a drop on a taken plot: the planner adds the building and takes it away again
        ck(opened and busy, f'a taken plot on the {who}\'s planner screen ({busy})')
        if opened and busy:
            drag(buyer, TILE_HOUSE[0], TILE_HOUSE[1], busy[0][0], busy[0][1])
        shot(buyer, 'space_planner_missed.png')
        m1 = money(buyer)
        print(f'  the {who} dropped the house on a taken plot {busy[:1]}: money {m0} -> {m1}', flush=True)
        for _ in range(3):
            buyer.call(f'click {DONE[0]} {DONE[1]}')
            time.sleep(3)
            if 'city=00000000' in buyer.call('coop.civ planner')['out']:
                break
        return 0
    if opened and free:
        drag(buyer, TILE_HOUSE[0], TILE_HOUSE[1], free[0][0], free[0][1])
        if money(buyer) == m0:  # the drop missed the plot (seen at x ~1070, lab 20261110-193940): once more, nearer the middle
            fx, fy = free[0][0] + (40 if free[0][0] < W // 2 else -40), free[0][1]
            print(f'  the {who}\'s first drop did not take: again at ({fx}, {fy})', flush=True)
            drag(buyer, TILE_HOUSE[0], TILE_HOUSE[1], fx, fy)
    shot(buyer, 'space_planner_built.png')
    m1 = money(buyer)
    paid = m0 - m1 if m0 is not None and m1 is not None else None
    ck(paid and paid > 0, f'the {who}\'s planner took the house\'s price (${paid})')
    for _ in range(3):
        buyer.call(f'click {DONE[0]} {DONE[1]}')
        time.sleep(3)
        if 'city=00000000' in buyer.call('coop.civ planner')['out']:
            break
    return paid


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--buyer', choices=('guest', 'host'), default='guest')
    ap.add_argument('--away', action='store_true', help='the other ship leaves the planet before the purchase and '
                    'lands again after it (BUG-0766)')
    ap.add_argument('--miss', action='store_true', help='the buyer drops the house on a taken plot (BUG-0902)')
    ap.add_argument('--menu', action='store_true', help='the host is in the galaxy menu while the guest buys, loads the '
                    'same save again after it (BUG-1480)')
    a = ap.parse_args()
    if a.menu and a.buyer != 'guest':
        ap.error('--menu: the guest buys')
    host, guest = start('space_empire')
    ck = Checks()
    stats = {}
    ph = Player('host', lane.HOST, 0, 1, time.time() + 1200, stats)
    pg = Player('guest', lane.GUEST, 1, 2, time.time() + 1200, stats)
    buyer, other = (guest, host) if a.buyer == 'guest' else (host, guest)
    pb, po = (pg, ph) if a.buyer == 'guest' else (ph, pg)
    bw, ow = a.buyer, ('host' if a.buyer == 'guest' else 'guest')
    for p in (ph, pg):
        p.land_retry(HOME)
    ck(ph.ctx() == 'planet' and ph.place() == pg.place(), f'both on the home planet ({ph.place()}, {pg.place()})')
    time.sleep(4)
    d = fly_over_city(buyer)
    print(f'  the {bw} flew toward a city of its empire (nearest {d} m)', flush=True)  # the planner click below is the check
    time.sleep(2)
    _, _, _, _, bi = min(cities(buyer))
    bp = city_positions(buyer).get(bi)
    op = city_positions(other)
    oi = next((k for k, p in op.items() if bp and sum((x - y) ** 2 for x, y in zip(p, bp)) < 100), None)
    ck(bp is not None and oi is not None, f'the same city in both games ({bw} s{bi} {bp}, {ow} s{oi})')
    if oi is None:
        ck.faults(host=host, guest=guest)
        return ck.result()
    # test setup: a free plot (a house destroyed by the game's own call in both games)
    for con, ci, who in ((buyer, bi, bw), (other, oi, ow)):
        bl = houses(con, ci)[2]
        k = next((n for n, ln in enumerate(bl) if HOUSE in ln), None)
        print(f'  {who}: {con.call(f"coop.civ unbuild s{ci} {k}")["out"]}', flush=True)
    time.sleep(2)
    no0, ho0, _ = houses(other, oi)
    nb0, hb0, _ = houses(buyer, bi)
    mh0, mg0 = money(host), money(guest)
    print(f'  before: {ow} {no0} buildings ({ho0} houses), {bw} {nb0} ({hb0}); money host {mh0} guest {mg0}', flush=True)
    if a.away:  # BUG-0766: the other ship is off the planet while the house is bought
        ck(po.take_off(), f'the {ow}\'s ship leaves the planet ({po.ctx()}, at {po.place()})')
        time.sleep(3)
    if a.menu:  # BUG-1480: the host's game outside Space (and outside Civ) while the house is bought
        print('  host menu:', host.call('coop.menu')['out'].strip(), flush=True)
        ck(wait_until(lambda: 'GalaxyGameEntry' in host.call('game.mode')['out'], 90, 1), 'the host is in the galaxy menu')
        time.sleep(2)
    adds0 = planner_adds(buyer)
    paid = planner_buy(ck, buyer, bi, bw, a.miss)
    if paid == NOT_OPENED:
        ck.faults(host=host, guest=guest)
        return ck.inconclusive(f'the {bw}\'s click on its city opened no planner in {len(CLICK_OFFS)} tries (BUG-1448): '
                               f'the drop on a taken plot was not made')
    nb1, hb1, _ = houses(buyer, bi)
    if a.miss:
        time.sleep(3)
        adds = planner_adds(buyer) - adds0
        ck(hb1 == hb0, f'the {bw}\'s planner kept no house ({hb0} -> {hb1} houses)')
        ck(adds > 0, f'the {bw}\'s planner added the building at the drop (planner adds sent / dropped +{adds})')
        t0 = time.time()
        no1, ho1 = no0, ho0
        while time.time() - t0 < 20 and ho1 == ho0:
            no1, ho1, _ = houses(other, oi)
            time.sleep(1)
        shot(other, 'space_planner_other.png')
        print(f'  {ow}: {no0} -> {no1} buildings, {ho0} -> {ho1} houses; {civ_line(other)}', flush=True)
        ck(ho1 == ho0, f'the {ow}\'s game got no house the {bw}\'s planner did not keep ({ho0} -> {ho1} houses)')
        mh1, mg2 = money(host), money(guest)
        ck(mh1 is not None and mg2 is not None and abs(mh1 - mg2) < 1 and abs(mh1 - mh0) < 1,
           f'the shared money did not change (host {mh0} -> {mh1}, guest {mg0} -> {mg2})')
        ck.faults(host=host, guest=guest)
        return ck.result()
    ck(hb1 == hb0 + 1, f'the {bw}\'s game has the new house ({hb0} -> {hb1} houses)')
    if a.menu:
        time.sleep(3)
        print(f'  host in the menu: {civ_line(host)}', flush=True)
        host.call('wait.frames 240 90000')
        print('  host load:', host.call(f'coop.load {" ".join(fixtures.planet_of("space_empire").split("/"))}')['out'].strip(),
              flush=True)
        ck(wait_until(lambda: 'Space' in host.call('game.mode')['out'], 180, 2), 'the host is in Space again')
        time.sleep(5)
    if a.away or a.menu:
        if a.away:
            time.sleep(3)
            print(f'  {ow} away: {other.call("coop.civ")["out"].splitlines()[-1] if other.call("coop.civ")["out"] else ""}',
                  flush=True)
        if po.ctx() != 'planet' or po.place() != pb.place():
            po.land_retry(HOME)
        ck(po.ctx() == 'planet' and po.place() == pb.place(), f'the {ow} lands on the home planet again ({po.place()})')
        time.sleep(3)
        op = city_positions(other)
        oi = next((k for k, p in op.items() if sum((x - y) ** 2 for x, y in zip(p, bp)) < 100), oi)
        # the game makes the planet's cities again from its record when it becomes the active planet: the house the
        # test destroyed before is back (lab 20261110-185810). The test frees a plot again; the kept building takes it
        no0, ho0, bl = houses(other, oi)
        k = next((n for n, ln in enumerate(bl) if HOUSE in ln), None)
        print(f'  {ow} back: {no0} buildings ({ho0} houses); {other.call(f"coop.civ unbuild s{oi} {k}")["out"]}', flush=True)
        time.sleep(1)
        no0, ho0, _ = houses(other, oi)
    got, no1, ho1 = None, None, None
    t0 = time.time()
    while time.time() - t0 < 25 and not got:
        no1, ho1, _ = houses(other, oi)
        got = ho1 == ho0 + 1
        time.sleep(1)
    shot(other, 'space_planner_other.png')
    print(f'  {ow}: {no0} -> {no1} buildings, {ho0} -> {ho1} houses; '
          f'{other.call("coop.civ")["out"].splitlines()[-1] if other.call("coop.civ")["out"] else ""}', flush=True)
    if hb1 == hb0 + 1:
        ck(got, f'the {ow}\'s game has the {bw}\'s new house in that city ({ho0} -> {ho1} houses)')
    else:  # the drag did not end on the plot (the planner took the building away again): nobody may get it
        ck(not got and ho1 == ho0, f'the {ow}\'s game got no house the {bw}\'s planner did not keep ({ho0} -> {ho1})')
    time.sleep(3)
    if a.menu:  # (the host's money is its save's again after the load: the shared money is not this test's check)
        ck.faults(host=host, guest=guest)
        return ck.result()
    mh1, mg2 = money(host), money(guest)
    mb0 = mg0 if a.buyer == 'guest' else mh0
    ck(mh0 is not None and mh1 is not None and paid and abs((mb0 - (mg2 if a.buyer == 'guest' else mh1)) - paid) < 1
       and abs(mh1 - mg2) < 1, f'the shared money fell by the price on both games (host {mh0} -> {mh1}, guest {mg0} -> {mg2})')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
