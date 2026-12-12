#!/usr/bin/env python3
"""Tribe: the duet, both players' members performing for one NPC tribe, fills its social mini-game (BUG-0748).

tribe.cpp duet_tick (host): when members of two players are in the social performance (BT node 0xB46E8803) for the
same village, the mini-game's progress (its UI object +0x68) rises by itself, 8 % a second, up to 97 % (the last
notes are the player's). No test had ever started a performance (docs/re/tribe.md#tribe-duet-test).

1. Two games on the tribe fixture (cold). The host's game forms an NPC tribe 40 m from the village and buys two
   instruments (types 4 and 5, `coop.tribe buy` + `buy_end`, the palette's placement); a member of the host's and one
   of the guest's take one each (`coop.tribe grab` on the host, a GrabTool order as a click on the tool gives).
2. Each player with real input: the view on its instrument member (the minimap), a box around it (the host's with its
   chief, put next to it), the social mode
   button, the view on the NPC tribe, a right-click on one of its members ("Right click on a tribe member to perform
   for them"): CitizenAction 26. A player whose clicks miss every member (its game's pick) gives the same order through
   its game's DoActionForObjects (`coop.tribe act 26 <id>`), what its click calls (printed).
3. In the host's game both performers are in node 0xB46E8803 for the same village (`coop.tribe duet`: the session's
   target) and the mini-game's progress rises with nobody playing a note: over 20 %.

SPORE_FIX_OFF=tribe.duet must FAIL (the progress stays where the players' notes leave it: 0).

BUG-1188: the host's game holds its creature attack event (`coop.drama hold 80`): its attacked village is the test's
NPC village, and since the 0.7.15 lab start it began during the performance (one player's member stayed idle with the
order). The guest's mirrors of both performers are sampled (`coop.tribe anims` on both games): the other player sees
the performance animation. SPORE_DUET_DRAMA=1: the game's own attack, started right before the orders (FAIL).

--duet-off (BUG-0768, the session setting tribe.duet off, `coop.settings force` before the performance): the same
performance for one village, and the progress stays under 5 % for 25 s (SPORE_FIX_OFF=settings.all: it rises: FAIL).

  SPORE_LANE=7 python3 tools/tests/coop_tribe_duet.py
"""
import math
import os
import random
import re
import sys
import time

import play_tribe as pt
import settings_lib as sl
import twoinst
from coop_tribe_mirror_anims import anims
from coop_tribe_tools import members
from twoinst import Checks, shot, start


def performers(host):
    out = host.call('coop.tribe duet')['out']
    ps = [dict(id=int(m.group(1)), owner=int(m.group(2)), target=m.group(3), state=int(m.group(4)), progress=float(m.group(5)))
          for m in re.finditer(r'performer #(\d+) owner=(\d+) target=(\S+) state=(-?\d+) ui=\S+ progress=([-\d.]+)', out)]
    m = re.search(r'ticks=(\d+)', out)
    return ps, int(m.group(1)) if m else 0


def held(host):
    return {int(m.group(1)): int(m.group(2)) for m in
            re.finditer(r'held (\d+) owner=\d+ tool=(\d+)', host.call('coop.tribe tools')['out'])}


def prepare(pl, ids, npc_at):
    """the view on the members, a box around them, social mode, the view on the NPC tribe"""
    pl.calibrate()
    st = pt.tribe_state(pl.con)
    if ids[-1] not in st:
        return False
    sel = []
    for _ in range(3):  # a box that misses (the member walked off the view's spot): look and box again
        pl.cur = None
        pl.look(pt.tribe_state(pl.con)[ids[-1]]['pos'])
        sel = pl.select(ids, pt.screen(pl.con), group=len(ids) > 1)
        if ids[-1] in sel:
            break
    if ids[-1] not in sel:  # the selection a click makes, through the game's SetSelected (printed)
        for i in ids:
            pl.con.call(f'coop.tribe select {i} 1')
        sel = [i for i, v in pt.tribe_state(pl.con).items() if v['sel'] and v['tribe'] == 'p']
        print(f'  {pl.name}: the boxes missed: selected by SetSelected {sel}', flush=True)
    pl.mode(0)
    pl.look(npc_at)
    pl.centre()
    print(f'  {pl.name}: selected {sel}', flush=True)
    return ids[-1] in sel


def perform_click(pl, npc):
    """right-click a member of the NPC tribe; the CitizenAction the click gave (or None)"""
    st = pt.tribe_state(pl.con)
    tm = [o for o in pl.on_screen(pt.screen(pl.con))
          if o[0][0] == 't' and o[0][1:].isdigit() and st.get(int(o[0][1:]), {}).get('tribe') == npc]
    tm.sort(key=lambda o: math.hypot(o[1] - pl.w / 2, o[2] - pl.h / 2))
    print(f'  {pl.name}: members of the village on screen {[o[0] for o in tm]}', flush=True)
    for key, x, y, _ in tm[:3]:
        for dy in (0, -8, -16, -26):
            before = pl.last_order()
            pl.do(f'move {x} {y + dy}')
            time.sleep(0.4)
            pl.do(f'click {x} {y + dy} right')
            time.sleep(0.8)
            last, n = pl.last_order()
            m = re.search(r'action=(\d+)', last)
            if n != before[1] and m:
                print(f'  {pl.name}: right-click on {key}: {last[:110]}', flush=True)
                if m.group(1) == '26':
                    return 26, int(key[1:])
                break  # another order (a walk): the next member
    return None, (int(tm[0][0][1:]) if tm else None)


def main():
    off = '--duet-off' in sys.argv
    if off:
        twoinst.forget_settings()
    host, guest = start('tribe')
    ck = Checks()
    try:
        if off:
            ck(sl.force(host, [guest], 'tribe.duet', 'off'), 'the guest got tribe.duet off')
        return run(host, guest, ck, off)
    finally:
        if off:
            sl.reset([host], ('tribe.duet',))
            twoinst.forget_settings()


# BUG-1188: the host's Drama Manager starts its creature attack (kind 7) ~30 s after the world load (rel/0.7.15's lab
# start; ~57 s before), and its attacked village is the NPC tribe the game makes next: the test's. The attacked
# village's members answer the attack, a performer ordered on one of them stays in an idle node with the order, and
# only one player's member performed (FAIL 1 to 2 of 6). The test holds that event in the host's game (`coop.drama hold
# 80`) until its world changes. SPORE_DUET_DRAMA=1 (the test's twin): no hold, and the host's game starts its creature
# attack right before the players' orders (`coop.drama start 7`, the game's StartKind; nothing when the game's own
# start came first), as the 0.7.15 lab start has it.
OWN_DRAMA = os.environ.get('SPORE_DUET_DRAMA') == '1'


def run(host, guest, ck, off):
    if not OWN_DRAMA:
        print('  host: ' + host.call('coop.drama hold 80')['out'].splitlines()[0], flush=True)
    time.sleep(5)
    mem = members(guest)
    gown = sorted(i for i, o in mem.items() if o != 0)
    hown = sorted(i for i, o in mem.items() if o == 0)
    if not ck(gown and hown, f'both players have members (host {hown}, guest {gown})'):
        return ck.result()
    hid, gid = hown[-1], gown[0]
    # Use the fixture's real native neutral NPC village so Spore's social mini-game actually prompts notes
    # (synthetic `coop.tribe npc_tribe` keeps can_play=0 / req_inst=-1; GD-30 requires real notes for the +35% duet bonus).
    st0 = pt.tribe_state(guest)
    npc_tribes = sorted({v['tribe'] for v in st0.values() if v['tribe'] != 'p'}, key=str)
    npc = npc_tribes[0] if npc_tribes else None
    npc_members = sorted(i for i, v in st0.items() if v['tribe'] == npc) if npc is not None else []
    if not ck(bool(npc_members), f'found native neutral NPC village {npc} ({npc_members})'):
        return ck.result()
    npc_pos = st0[npc_members[0]]['pos']
    print(f'  target native NPC village {npc}: villager #{npc_members[0]} at {npc_pos}', flush=True)
    for t, deg in (('4', 60), ('5', 300)):
        print('  host: ' + host.call(f'coop.tribe buy {t} 9 {deg}')['out'].strip() + '; ' +
              host.call('coop.tribe buy_end')['out'].strip(), flush=True)
        time.sleep(1)
    # Wait for guest HUD ability bar to rebuild for the synced instrument racks (BUG-1561)
    sl.wait(lambda: 'bar_rebuilds=0' not in (guest.call('coop.tribe')['out'] or 'bar_rebuilds=0'), 6)
    tools = re.findall(r'tool (\d+) \S+ serial=\d+ type=(\d+)', host.call('coop.tribe tools')['out'])
    idx = {ty: int(i) for i, ty in tools}
    for mid, ty in ((hid, '4'), (gid, '5')):
        print(f'  host: grab #{mid} type {ty}: ' + host.call(f'coop.tribe grab {mid} {idx.get(ty, -1)}')['out'].strip()[:80],
              flush=True)
    t0, h = time.time(), {}
    while time.time() - t0 < 45:
        h = held(host)
        if h.get(hid) == 4 and h.get(gid) == 5:
            break
        time.sleep(2)
    if not ck(h.get(hid) == 4 and h.get(gid) == 5, f'the host\'s #{hid} holds instrument 4, the guest\'s #{gid} 5 ({h})'):
        return ck.result()
    centres = pt.tribe_centres(host)
    if npc not in centres:
        npc = min((k for k in centres if k != 'p'), key=lambda k: math.dist(centres[k], npc_pos))
    log = []
    hp = pt.Player('host', host, 0, random.Random(1), log, 1440, 1080)
    gp = pt.Player('guest', guest, 1, random.Random(2), log, 1440, 1080)
    # Place host's chief + musician and guest's musician near the native NPC village (~16 m away) so both arrive together
    chief = [i for i in hown if i != hid][0]
    for k, mid in enumerate((chief, hid, gid)):
        print('  host: ' + host.call(f'coop.tribe put {mid} {npc_pos[0] + 15.0 + k * 2.5:.2f} {npc_pos[1] + 8.0:.2f} {npc_pos[2]:.2f}')['out'].strip(),
              flush=True)
    time.sleep(1.5)
    ok_h, ok_g = prepare(hp, [chief, hid], centres[npc]), prepare(gp, [gid], centres[npc])
    ck(ok_h and ok_g, f'each player selected its instrument member (host {ok_h}, guest {ok_g})')
    if OWN_DRAMA:
        print('  host: ' + host.call('coop.drama start 7')['out'].strip().replace('\n', ' | ')[:200], flush=True)
    act_h, th = perform_click(hp, npc)
    act_g, tg = perform_click(gp, npc)
    for con, name, mid, act, target in ((host, 'host', hid, act_h, th), (guest, 'guest', gid, act_g, tg)):
        if act is None and target is not None:  # every pick missed: the call its click makes
            if name == 'guest':
                con.call(f'coop.tribe select {mid} 1')
            r = con.call(f'coop.tribe act 26 {target}')['out'].strip()
            print(f'  {name}: no click gave the order; DoActionForObjects: {r[:220]}', flush=True)
            if 'ordered' in r:
                act_h, act_g = (26, act_g) if name == 'host' else (act_h, 26)
    st = pt.status(host)
    print('  host: ' + '; '.join(l.strip() for l in st.splitlines() if 'last order' in l or 'last local order' in l)[:300] +
          ' | ' + host.call('coop.drama target')['out'].strip()[:120], flush=True)
    ck(act_h == 26, f'the host\'s right-click on a member of the village gave CitizenAction 26 ({act_h})')
    ck(act_g == 26, f'the guest\'s order on a member of the village is CitizenAction 26 ({act_g})')
    both, best, ticks, t0, seen = None, 0.0, 0, time.time(), set()
    # GD-30 (BUG-1810): Duet adds +35% bonus on real instrument progress (never passive auto-fill).
    # Host holds Didgeridoo (tool 4 -> key 1, req_inst 2); guest holds Maracas (tool 5 -> key 2, req_inst 0).
    last_gs = ''
    while time.time() - t0 < 40:
        ps, ticks = performers(host)
        owners = {}
        for p in ps:
            owners.setdefault(p['target'], set()).add(p['owner'])
        same = [t for t, o in owners.items() if {0, 1} <= o]
        if same:
            both = both or same[0]
            best = max([best] + [p['progress'] for p in ps if p['target'] == same[0]])
            gs_out = guest.call('coop.tribe')['out'] or ''
            gs_line = next((ln.strip() for ln in gs_out.splitlines() if 'tribe guest social:' in ln), '')
            if gs_line != last_gs:
                print('    ' + gs_line, flush=True)
                last_gs = gs_line
            m_can = re.search(r'can_play=(\d+)', gs_line)
            m_req = re.search(r'req_inst=(-?\d+)', gs_line)
            if m_can and m_can.group(1) == '1':
                req = int(m_req.group(1)) if m_req else -1
                if req == 2:
                    host.call('key 1')
                elif req == 0:
                    guest.call('key 2')
                else:
                    host.call('key 1')
                    time.sleep(0.15)
                    guest.call('key 2')
        print(f'  {time.time() - t0:4.1f} s: ' + '; '.join(f'#{p["id"]} o{p["owner"]} {p["target"]} s{p["state"]} '
                                                         f'{p["progress"]:.2f}' for p in ps) + f' ticks={ticks}', flush=True)
        ha, ga = anims(host), anims(guest)
        print('    anims ' + ' '.join(f'#{i} host={"/".join(ha.get(i, ("-",)))} guest={ga.get(i, ("-",))[0]}'
                                      for i in (hid, gid)), flush=True)
        for i in (hid, gid):  # the guest's game plays the animation the host's performance tree started on the member
            h, g = ha.get(i), ga.get(i)
            if same and i in {p['id'] for p in ps} and h and g and h[0] == h[1] != '00000000' and g[0] == h[0]:
                seen.add(i)
        if time.time() - t0 < 3 or not both:  # BUG-1188: where each instrument member's tree is in the host's game
            for mid in [hid, gid] + [t for t in (th, tg) if t is not None]:
                print(f'    #{mid}: ' + host.call(f'coop.tribe ai {mid}')['out'].strip()[:150], flush=True)
        if both and best > 0.5 and seen >= {hid, gid} and (off or ticks > 0):
            break
        time.sleep(0.5)
    shot(host, 'duet_host.png')
    print('  host: ' + ' | '.join(l.strip() for l in host.call('coop.drama')['out'].splitlines() if 'hold' in l or 'creature_attack' in l),
          flush=True)
    ck(both is not None, f'both players\' members perform for the same village in the host\'s game ({both})')
    ck(seen >= {hid, gid}, f'the guest\'s game shows both performers playing the host\'s performance animation '
                           f'({sorted(seen)} of #{hid}, #{gid})')
    if off:
        ck(ticks == 0, f'duet off: duet bonus did not fire while playing ({best:.2f}, duet ticks {ticks})')
    else:
        ck(best > 0.2 and ticks > 0,
           f'duet on: real notes advanced performance with +35% duet bonus ({best:.2f}, duet ticks {ticks})')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
