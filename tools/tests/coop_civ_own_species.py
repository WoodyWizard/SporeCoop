#!/usr/bin/env python3
"""Civilization: the citizens of a city are of its owner's species (WP-C1 of docs/plan-0.7.16.md, BUG-1273).

A city's citizens are the game's pool of the city near the camera; CityCitizens_Sync gives each the species
City_Species answers (the civilization's key), so before 0.7.16 every city of the players was the host's species.
civ.own_species hooks City_Species: a city a guest owns answers the guest's Civ species (species::key(guest, civ) of
its species line, docs/01-architecture.md#arch-species-line: its Civ outfit, else its tribe line), on every game; the shared capital is its founder's (the host's), a captured city its captor's
(docs/re/civ.md#civ-own-citizens).

1. Two games on civ_npc (the players' capital only, shared; NPC cities). The guest picks its own creature (its newest,
   `coop.creations choose`, as in the co-op window) and sets a Civ outfit through its species line (`coop.species test
   civ next`: another own creature as the stand-in for the Civ outfitter's result, WP-C3); both games know the guest's
   Civ line (the outfit's shared key 0x7B......, `coop.civ citizens` and `coop.species key 1 civ` agree) and it is not
   the civilization's species.
2. Both cameras at the capital: its citizens (the game's own objects, their species key +0xB28) are the civilization's
   species on both games.
3. Both cameras at the nearest NPC city (its citizens there: the NPC species), the host's game captures it for the guest
   (`coop.civ siege <city> 1 150 pc`: the guest's capture damage). PASS: within 30 s every citizen of that city is the
   guest's species on both games (the owner change resynced the pool); key frames of the city (a close-up of one
   citizen, the same camera on both games).
4. The host saves with the guest's citizens in its world: no record of its newest save names the guest's key.
5. Both cameras back at the capital: its citizens are still the civilization's species (the founder's) on both games;
   key frames of the capital.

   BUG-1321: and each game has baked the model of that species when its citizens take it (the game's own bake state,
   Editors::IBakeManager, `coop.civ citizens` rows `baked=`): a citizen made of an unbaked species is drawn white, no
   paint (lab 20261119-114816 frames 02 / 03 on the guest, 20261119-095414 frame 02 on the host).

   BUG-1457: and the city's citizens walk at the same places on both games (the guest's copies bound to the host's,
   worldobj `citizen`): at most 2 of the host's citizens within 100 m of the city without a guest citizen within 15 m
   (the detector's rule) and at most 2 without their own copy (the guest's citizen bound to it) within 15 m, in one
   sample within 20 s of the capture. The guest's pointer is unplaced at the start (`coop.npc marker
   unplace`: (0 0 0), no mouse move over its window, as the lab's guest had now and then: lab 20261122-194210).

SPORE_FIX_OFF=civ.pointer_view (civ_own_species_pointer_off): step 3's citizen pairing FAILs (the guest's pointer stays
at (0 0 0), the host sends it the citizens of the host's capital only, 12-14 of 19 of the captured city unpaired).
SPORE_FIX_OFF=civ.own_species_bake: step 3's bake check FAILs on a game that had not baked the line's model yet (the
citizens white on its key frames).
SPORE_FIX_OFF=civ.own_species: step 3 FAILs (the guest's city keeps the civilization's species).
(SPORE_FIX_OFF=species.line: step 1 FAILs, the guest has no line.)
civ.own_species_save off failed at step 4 (retired in 0.8.10; the host's citizen records name the guest's key; also seen before the
strip existed, lab 20261118-180539).
--host-mode (suite civ_own_species_hostmode): the host sets creature.mode host after step 1 (F5: everybody plays the
host's creature): no game has a line for the guest and every city, the guest's too, keeps the civilization's species
(today's behaviour); the setting is put back to own at the end.

  SPORE_LANE=6 python3 tools/tests/coop_civ_own_species.py
"""
import math
import os
import re
import sys
import time

import lane
import settings_lib
import sameview as sv
import twoinst
import worlddiff
from coop_civ import civ, dist
from coop_civ_citizens import bound_map
from coop_creature_e84 import close_boxes
from coop_nest_species import read_pkg, write_pkg
from coop_tribe_outfit import keys_in_save
from play_civ import frame_city
from twoinst import Checks, keyframe, start

CITIZEN = '18EB4B7'
HOST_MODE = '--host-mode' in sys.argv
# BUG-1321: the Civ outfit is a fresh copy of one of the guest's creatures (its metadata's time changed per run), so its
# line key (from the content) is new on every run and no game has baked it yet: a lane's graphics cache keeps the bake
# of a key once made (lab 20261119-140235: the twin passed after the fixed run on the same games had baked 7B635F66).
# Only on a cold start (the guest's My Creations are written before the games start); warm: `test civ next`.
FRESH = 0x29F00000 | (int(time.time()) & 0xFFFF)
BEM, META, CRT_GROUP = 0x1A99B06B, 0x030BDEE3, 0x40626200
_orig_restore = twoinst.restore_creations


def restore_with_fresh(guest=True):
    _orig_restore(guest)
    p = os.path.join(lane.GUEST_DIR, 'EditorSaves.package')
    if not guest or not os.path.exists(p):
        return
    recs = [r for r in read_pkg(p) if r[2] >> 20 != 0x29F]
    src = min(i for t, g, i, _ in recs if t == BEM and g == CRT_GROUP)
    add = []
    for t, g, i, d in recs:
        if i != src:
            continue
        d = bytearray(d)
        if t == META and len(d) >= 0x44:
            if int.from_bytes(d[0x14:0x18], 'big') == src:
                d[0x14:0x18] = FRESH.to_bytes(4, 'big')  # (its own key)
            for o in (0x34, 0x3C):  # (the creation and modification times: another content)
                d[o:o + 8] = (int.from_bytes(d[o:o + 8], 'big') + (FRESH & 0xFFFF) + 1).to_bytes(8, 'big')
        add.append((t, g, FRESH, bytes(d)))
    write_pkg(p, recs + add)
    print(f'  (the guest\'s My Creations: {FRESH:08X}, a fresh copy of {src:08X} for the Civ outfit, '
          f'{len(add)} records)', flush=True)


def species(con):
    """this game's lines {pid: key}, the civilization's key, {city: {key: n}} of the citizen objects, the status line"""
    out = con.call('coop.civ citizens')['out']
    lines = {int(m.group(1)): int(m.group(2), 16) for m in re.finditer(r'^line (\d+) key=(\w+)', out, re.M)}
    m = re.search(r'^civ species key=(\w+)', out, re.M)
    per = {}
    for c, k, n in re.findall(r'^citizens city=(-?\d+) key=(\w+) n=(\d+)', out, re.M):
        per.setdefault(int(c), {})[int(k, 16)] = int(n)
    return lines, int(m.group(1), 16) if m else 0, per, out.splitlines()[0] if out else ''


def paint(con, city):
    """BUG-1321: {species key: the game's bake state of its model (1 baked, 0 not: drawn white, -1 unknown)} of the
    citizens of `city` on this game"""
    out = con.call('coop.civ citizens')['out'] or ''
    return {int(k, 16): int(b) for c, k, _, b in
            re.findall(r'^citizens city=(-?\d+) key=(\w+) n=(\d+) baked=(-?\d+)', out, re.M) if int(c) == city}


def check_paint(ck, players, city, what):
    """BUG-1321: every game's citizens of `city` are of a species whose model the game has baked (painted, not white)"""
    got = {r: paint(c, city) for r, c in players.items()}
    shown = {r: {f'{k:08X}': b for k, b in v.items()} for r, v in got.items()}
    return ck(all(v and all(b == 1 for b in v.values()) for v in got.values()),
              f'{what}: the citizens are drawn from a baked model, painted, on both games (the game\'s bake state per '
              f'species: {shown})')


def fmt(d):
    return {k: {f'{s:08X}': n for s, n in v.items()} for k, v in d.items()}


def wait_city(players, city, want, secs):
    """until every game's citizens of `city` are all of key `want` (at least 3): {role: {key: n}} at the end"""
    t0 = time.time()
    last = {}
    while True:
        last = {r: species(c)[2].get(city, {}) for r, c in players.items()}
        if all(sum(v.values()) >= 3 and set(v) == {want} for v in last.values()) or time.time() - t0 > secs:
            return last, time.time() - t0
        time.sleep(1)


def unpaired(host, guest, centre, r=100.0):
    """BUG-1457: (host citizens within r of centre, those without a guest citizen within 15 m (the detector's greedy
    pairs), those whose own copy (the guest's citizen bound to it, `coop.wobj list citizen`) is not within 15 m, the
    guest's pointer)"""
    hw, gw = worlddiff.dump(host, 250, centre), worlddiff.dump(guest, 250, centre)

    def near(w, lim):
        return [x for x in w.rows if x['kind'] == 'g' and x['noun'] == int(CITIZEN, 16) and not worlddiff._origin(x['pos'])
                and math.dist(x['pos'], centre) < lim]
    h, g = near(hw, r), near(gw, r * 1.3)
    _, uh, _ = worlddiff._match(h, g, 15.0)
    gmap = bound_map(guest, centre)  # guest serial -> the host citizen's serial it is bound to
    gs = {y['ser']: y for y in g}
    copy_of = {hid: gs[gser] for gser, hid in gmap.items() if hid and gser in gs}
    lost = [x for x in h if x['ser'] not in copy_of or math.dist(x['pos'], copy_of[x['ser']]['pos']) > 15.0]
    return len(h), len(uh), len(lost), gw.me


def check_paired(ck, host, guest, centre, what, secs=20):
    """BUG-1457: within secs, a sample with at least 10 host citizens of the city near `centre` in which at most 2 have
    no guest citizen within 15 m and at most 2 have no own copy within 15 m (a crowd paired by chance has no copies:
    the twin's best sample was 3 of 19 by the first rule alone, lab 20261123-095727)"""
    t0 = time.time()
    best = None
    while True:
        n, u, lost, me = unpaired(host, guest, centre)
        print(f'    {what}: host {n} citizens, {u} without a guest citizen within 15 m, {lost} without their copy '
              f'within 15 m (guest pointer {worlddiff._fmt(me) if me else None}) after {time.time() - t0:.0f} s', flush=True)
        if n >= 10 and (best is None or max(u, lost) < max(best[1], best[2])):
            best = (n, u, lost)
        if (best and max(best[1], best[2]) <= 2) or time.time() - t0 > secs:
            break
        time.sleep(2)
    wo = ' '.join(ln.strip() for ln in (guest.call('coop.wobj')['out'] or '').splitlines() if ln.startswith('kind citizen'))
    print(f'    guest: {wo}', flush=True)
    return ck(best is not None and max(best[1], best[2]) <= 2,
              f'{what}: the citizens walk at the same places on both games (best sample of {secs} s: host '
              f'{best[0] if best else 0} citizens, {best[1] if best else "-"} without a guest citizen within 15 m, '
              f'{best[2] if best else "-"} without their copy within 15 m, at most 2 each)')


def closeup(players, centre, tag, note):
    """key frames of one citizen of the city near `centre` up close, the same camera on every game: a citizen walking
    25-90 m from the centre (out of the buildings of the middle), seen from 12 m and 7 m up, from two sides"""
    rows = [tuple(float(x) for x in m.groups()) for m in re.finditer(
        r'^obj \S+ (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)', players['host'].call(f'coop.civ nouns {CITIZEN}')['out'], re.M)]
    near = sorted((p for p in rows if 25 < math.dist(p, centre) < 90), key=lambda p: math.dist(p, centre))
    if not near:
        print(f'  ({tag}: no citizen of the host 25-90 m from the city for a close-up)', flush=True)
        return
    for k in (0, 2):
        eye, target = sv.camera_at(near[0], k, 4, 12.0, 7.0, 0.8)
        if all('now=1' in (c.call(sv.view_cmd(eye, target, 55)).get('out') or '') for c in players.values()):
            time.sleep(0.5)
            keyframe(f'{tag}{k // 2 + 1}', note, kind='sameview', settle=0)
    for c in players.values():
        c.call('coop.view off')


def main():
    twoinst.restore_creations = restore_with_fresh
    host, guest = start('civ_npc')
    players = {'host': host, 'guest': guest}
    ck = Checks()
    # BUG-1457: the guest's pointer as a game has it before any mouse move over its window (the lab's guest now and then)
    print('  guest:', guest.call('coop.npc marker unplace')['out'].strip(), flush=True)
    time.sleep(4)
    hc, _ = civ(host)
    cap = [k for k, v in hc.items() if v['player']]
    npc = [k for k, v in hc.items() if not v['player']]
    if not ck(len(cap) == 1 and npc, f'one player city {cap} and NPC cities {npc}'):
        return ck.result()
    cap = cap[0]
    tgt = min(npc, key=lambda i: dist(hc[i]['pos'], hc[cap]['pos']))
    # 1. the guest plays its own creature (a player's pick in the co-op window; a guest that played it in Creature has
    # it recorded for this world, BUG-0345; the fixture's guest never did): the newest of its My Creations
    mine = re.findall(r'^creature (\w{8}) ', guest.call('coop.creations list')['out'], re.M)
    fresh = f'{FRESH:08X}' in [m.upper() for m in mine]
    mine = [m for m in mine if int(m, 16) >> 20 != 0x29F]
    if not ck(mine, f'the guest has creatures of its own ({len(mine)})'):
        return ck.result()
    print('  guest:', guest.call(f'coop.creations choose creature {mine[0]}')['out'].strip(), mine[0], flush=True)
    time.sleep(3)
    # the guest's Civ outfit (WP-C3's stand-in): the fresh copy (a key never baked, BUG-1321), warm: another creature
    out = guest.call(f'coop.species test civ {FRESH:08X}' if fresh else 'coop.species test civ next')['out'].strip()
    print(f'  (Civ outfit: {"the fresh copy, a key no game has baked" if fresh else "next (warm start: no fresh copy)"})',
          flush=True)
    print('  guest:', out, flush=True)
    ck(out.startswith('set'), f'the guest\'s species line takes a Civ outfit ({out})')
    gkey, ckey, skey = {}, {}, {}
    t0 = time.time()
    while time.time() - t0 < 60:  # (the guest's row goes out after the host's store answer: up to 10 s)
        for r, c in players.items():
            lines, ckey[r], _, st = species(c)
            gkey[r] = lines.get(1, 0)
            m = re.search(r'key=([0-9A-F]{8})/', c.call('coop.species key 1 civ')['out'] or '')
            skey[r] = int(m.group(1), 16) if m else 0
        if all(k >> 24 == 0x7B for k in gkey.values()) and gkey == skey:
            break
        time.sleep(1)
    print(f'  {st}', flush=True)
    print(f'  guest line: {({r: f"{k:08X}" for r, k in gkey.items()})}, civilization: '
          f'{({r: f"{k:08X}" for r, k in ckey.items()})}', flush=True)
    g = gkey['host']
    ok = ck(g >> 24 == 0x7B and gkey['guest'] == g and skey == gkey,
            f'both games know the guest\'s Civ line, its outfit ({g:08X}; the species line {skey})')
    ok = ck(ckey['host'] and ckey['guest'] == ckey['host'] and ckey['host'] != g,
            f'the civilization\'s species ({ckey["host"]:08X}) is another species') and ok
    if not ok:
        return ck.result()
    civkey = ckey['host']
    want = g  # the species of the guest's city
    if HOST_MODE:
        ck(settings_lib.force(host, [guest], 'creature.mode', 'host'), 'the guest got creature.mode host')
        time.sleep(3)
        left = {r: species(c)[0] for r, c in players.items()}
        ck(not any(left.values()), f'creature.mode host: no game keeps a species line for the guest ({left})')
        want = civkey

    # 2. the capital (shared, the founder's: the host's)
    frame_city(players, hc[cap]['pos'])
    seen, t = wait_city(players, cap, civkey, 20)
    print(f'  capital {cap}: {fmt(seen)} after {t:.0f} s', flush=True)
    ck(all(set(v) == {civkey} for v in seen.values()) and all(seen.values()),
       f'the shared capital\'s citizens are the civilization\'s species on both games ({fmt(seen)})')

    # 3. the NPC city, captured by the guest
    frame_city(players, hc[tgt]['pos'])
    time.sleep(6)
    before = {r: species(c)[2].get(tgt, {}) for r, c in players.items()}
    print(f'  city {tgt} before the capture: {fmt(before)}', flush=True)
    print('  host:', host.call(f'coop.civ siege {tgt} 1 150 pc')['out'].strip(), flush=True)
    owners = {}
    t0 = time.time()
    while time.time() - t0 < 20:
        owners = {r: civ(c)[0].get(tgt, {}).get('owner') for r, c in players.items()}
        if all(o == 1 for o in owners.values()):
            break
        time.sleep(1)
    ck(all(o == 1 for o in owners.values()), f'city {tgt} is the guest\'s on both games ({owners})')
    frame_city(players, hc[tgt]['pos'])  # (answers the specialty box; the capture's cinematic may have moved the camera)
    seen, t = wait_city(players, tgt, want, 30)
    print(f'  city {tgt} after the capture: {fmt(seen)} after {t:.0f} s', flush=True)
    for r, c in players.items():
        print(f'  {r}: {species(c)[3]}', flush=True)
    ck(all(set(v) == {want} for v in seen.values()) and all(seen.values()),
       f'the guest\'s city\'s citizens are the {"civilization" if HOST_MODE else "guest"}\'s species on both games '
       f'({want:08X}: {fmt(seen)})')
    check_paint(ck, players, tgt, f'city {tgt}')  # (at once: a citizen made white stays white)
    check_paired(ck, host, guest, hc[tgt]['pos'], f'city {tgt}')  # BUG-1457
    look = ('the civilization\'s species, as at the capital (creature.mode host)' if HOST_MODE else
            'the guest\'s creature (not the civilization\'s species of the capital)')
    keyframe('guest_city', f'the city {tgt} the guest captured, both games: its citizens walking about are {look}')
    closeup(players, hc[tgt]['pos'], 'guest_citizen', 'one citizen of the guest\'s city up close, the same camera on both '
                                                     f'games: {look} on both screens, painted (its colours, not '
                                                     f'plain white)')
    later = {r: {f'{k:08X}': b for k, b in paint(c, tgt).items()} for r, c in players.items()}
    print(f'  city {tgt} bake state after the key frames: {later}', flush=True)

    # 4. the host's save
    # BUG-1398: asked again while the mod refuses it for now (final check 20261121-003202: refused 1.5 s after the
    # previous save, the check below then read that older save, "saved 14 s ago"), and the save read is this one
    said, _, t_save = twoinst.save_taken(host, 30)
    print('  host:', said[:80], flush=True)
    close_boxes(host, 12)
    time.sleep(2)
    ck(twoinst.save_fresh(lane.HOST_DIR, t_save - 1, 30), 'the host\'s game wrote this save (its planet file is newer '
                                                        'than the request)')
    found = keys_in_save(lane.HOST_DIR, g)
    print(f'  host save: records naming {g:08X}: {found}', flush=True)
    for ln in (host.call('coop.civ citizens')['out'] or '').splitlines()[:1] + \
            [x for x in (host.call('coop.savestrip')['out'] or '').splitlines() if 'keys=' in x]:
        print(f'  host: {ln.strip()}', flush=True)  # (the citizens' strip and the save's key filter, BUG-1315)
    ck(found != ['no save'] and not found, f'the host\'s save names no key of the guest\'s species ({found or "none"}, '
                                           f'saved {time.time() - t_save:.0f} s ago)')

    # 5. the capital again
    frame_city(players, hc[cap]['pos'])
    seen, t = wait_city(players, cap, civkey, 20)
    print(f'  capital {cap} again: {fmt(seen)} after {t:.0f} s', flush=True)
    ck(all(set(v) == {civkey} for v in seen.values()) and all(seen.values()),
       f'the capital\'s citizens stay the civilization\'s species (its founder\'s, the host\'s) ({fmt(seen)})')
    keyframe('capital', 'the players\' capital on both games: its citizens are the civilization\'s (the host\'s) species')
    closeup(players, hc[cap]['pos'], 'capital_citizen', 'one citizen of the capital up close, the same camera on both '
                                                        'games: the host\'s species on both screens')
    if HOST_MODE:
        settings_lib.force(host, [guest], 'creature.mode', 'own')
    guest.call('coop.species test civ none')  # (no outfit for the next test of the warm games)
    guest.call('coop.creations unchoose creature')  # (the lane's profile as before for the next test)
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
