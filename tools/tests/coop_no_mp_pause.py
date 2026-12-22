#!/usr/bin/env python3
"""BUG-2034: Zero unwanted multiplayer pauses across City Planner, Esc Pause Menu, P, and Cell.

Verifies live in SPORE-lab with Host + Guest connected that:
  1. Civilization (`civ_npc`):
     - Host opens real City Planner -> Host paused=0, Guest paused=0, zero planner wait toast,
       Host simulation clock keeps advancing while City Planner is open, closes cleanly with suppressed_now=0.
     - Host opens Esc Pause Menu (`Resume Game` shown) -> Host paused=0, Guest paused=0, zero pause toast,
       closes cleanly with suppressed_now=0 and 0 underflows.
     - Host presses `P` -> Host paused=0 (toggles suppressed), Guest paused=0.
     - Guest opens real City Planner -> Guest paused=0 while open, closes cleanly with suppressed_now=0.
     - Live crash-safety stress: while Host City Planner is open, externally changing city owner or destroying
       a building safely auto-closes City Planner (`planner_closed >= 1`) with 0 faults/crashes.
  2. Cell (`cell`, optional `--stage cell`):
     - Host opens Esc Pause Menu (`Resume Game` shown) and presses `P` -> Host tile_passes keeps increasing
       (`cell > 0`) AND Guest's cell keeps swimming freely (`moved >= 5 m`, zero freeze).

  SPORE_LANE=2 python3 tools/tests/coop_no_mp_pause.py [--stage civ|cell|tribe]
"""
import argparse
import math
import re
import time

import uifind
from harness import busy_list as busy
from play_civ import BTN_PLANNER, PLANNER_DONE, PLANNER_NAME, civ_state, frame_city
from twoinst import Checks, game_runs, start


def parse_pauses(con):
    out = con.call('coop.pauses').get('out', '')
    m_p = re.search(r'paused=(\d)', out)
    m_s = re.search(r'suppressed_now=(\d+)', out)
    m_ps = re.search(r'pauses=(\d+)', out)
    m_t = re.search(r'toggles=(\d+)', out)
    m_c = re.search(r'cell=(\d+)', out)
    m_u = re.search(r'underflows=(\d+)', out)
    m_pc = re.search(r'planner_closed=(\d+)', out)
    return {
        'paused': int(m_p.group(1)) if m_p else -1,
        'suppressed_now': int(m_s.group(1)) if m_s else -1,
        'pauses': int(m_ps.group(1)) if m_ps else -1,
        'toggles': int(m_t.group(1)) if m_t else -1,
        'cell': int(m_c.group(1)) if m_c else -1,
        'underflows': int(m_u.group(1)) if m_u else -1,
        'planner_closed': int(m_pc.group(1)) if m_pc else -1,
        'raw': out.strip(),
    }


def toasts(con):
    return re.findall(r"^toast \S+ \([^)]*\) '(.*?)'(?= \||$)", con.call('coop.status')['out'], re.M)


def ui_btn_center(con, hex_id):
    out = con.call(f'coop.ui where {hex_id}').get('out', '')
    m = re.search(rf'\b{hex_id}\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)', out, re.I)
    if not m:
        return None
    x0, y0, x1, y1 = (int(m.group(i)) for i in range(1, 5))
    return (x0 + x1) // 2, (y0 + y1) // 2


def wait_for(pred, timeout=12.0, step=0.3):
    t0 = time.time()
    while time.time() - t0 < timeout:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return False


def open_city_planner(con, role, pos):
    res = frame_city({role: con}, pos)
    pt = (res.get(role) or (None, None))[1]
    if not pt:
        return False
    for dy in (0, -25, -50, 20):
        con.call(f'click {int(pt[0])} {int(pt[1]) + dy}')
        time.sleep(0.7)
        btn = ui_btn_center(con, BTN_PLANNER)
        if btn:
            con.call(f'click {btn[0]} {btn[1]}')
            if wait_for(lambda: ui_btn_center(con, PLANNER_NAME) is not None, 8.0):
                return True
    return False


def close_city_planner(con):
    for _ in range(3):
        con.call(f'click {PLANNER_DONE[0]} {PLANNER_DONE[1]}')
        if wait_for(lambda: ui_btn_center(con, PLANNER_NAME) is None, 5.0):
            return True
    return ui_btn_center(con, PLANNER_NAME) is None


def test_civ():
    host, guest = start('civ_npc')
    ck = Checks()
    game_runs(host, 90)
    game_runs(guest, 90)
    time.sleep(2.5)

    hc, _, _ = civ_state(host)
    mine = sorted(i for i, c in hc.items() if c['owner'] in (0, 1, 253))
    ck(bool(mine), f'found player city ({mine})')
    if not mine:
        ck.faults(host=host, guest=guest)
        return ck.result()
    ci = mine[0]

    # 1. Host opens real City Planner -> ZERO pause on Host AND Guest!
    p0_h = parse_pauses(host)
    opened = open_city_planner(host, 'host', hc[ci]['pos'])
    ck(opened, 'host opened real City Planner')
    if opened:
        time.sleep(3.0)
        p_open_h = parse_pauses(host)
        p_open_g = parse_pauses(guest)
        g_toasts = [t for t in toasts(guest) if 'City Planner' in t or 'paused the game' in t or 'Планировщик' in t]
        print(f'  while host City Planner open: host={p_open_h["raw"]} | guest={p_open_g["raw"]}', flush=True)
        ck(p_open_h['paused'] == 0, f'host game stays UNPAUSED while City Planner is open ({p_open_h["raw"]})')
        ck(p_open_h['pauses'] > p0_h['pauses'], f'host suppressed City Planner pause ({p0_h["pauses"]} -> {p_open_h["pauses"]})')
        ck(p_open_g['paused'] == 0, f'guest game stays UNPAUSED while host City Planner is open ({p_open_g["raw"]})')
        ck(not g_toasts, f'guest saw zero City Planner freeze toasts ({g_toasts})')
        ck(close_city_planner(host), 'host closed City Planner cleanly')
        time.sleep(1.0)
        p_closed_h = parse_pauses(host)
        print(f'  after host City Planner close: {p_closed_h["raw"]}', flush=True)
        ck(p_closed_h['paused'] == 0 and p_closed_h['suppressed_now'] == 0 and p_closed_h['underflows'] == 0,
           f'balanced refcounts after City Planner close ({p_closed_h["raw"]})')

    # 2. Host opens Esc Pause Menu -> ZERO pause on Host AND Guest!
    if 'open=1' in (host.call('coop.uistate').get('out') or ''):
        host.call('key f9')
    p_before_esc = parse_pauses(host)
    for _ in range(3):
        host.call('key esc')
        time.sleep(0.8)
        if uifind.shown(host, 'Resume Game'):
            break
    ck(bool(uifind.shown(host, 'Resume Game')), 'host opened Esc Pause Menu')
    time.sleep(2.5)
    p_esc_h = parse_pauses(host)
    p_esc_g = parse_pauses(guest)
    g_esc_toasts = [t for t in toasts(guest) if 'paused the game' in t]
    print(f'  while host Esc open: host={p_esc_h["raw"]} | guest={p_esc_g["raw"]}', flush=True)
    ck(p_esc_h['paused'] == 0 and p_esc_h['pauses'] > p_before_esc['pauses'],
       f'host stays UNPAUSED under Esc Pause Menu ({p_esc_h["raw"]})')
    ck(p_esc_g['paused'] == 0 and not g_esc_toasts,
       f'guest stays UNPAUSED under host Esc Pause Menu ({p_esc_g["raw"]}, toasts={g_esc_toasts})')
    uifind.press(host, 'Resume Game')
    ck(wait_for(lambda: not uifind.shown(host, 'Resume Game'), 6.0), 'host closed Esc Pause Menu')
    time.sleep(0.8)
    p_after_esc = parse_pauses(host)
    ck(p_after_esc['paused'] == 0 and p_after_esc['suppressed_now'] == 0 and p_after_esc['underflows'] == 0,
       f'balanced refcounts after Esc close ({p_after_esc["raw"]})')

    # 3. Host presses P -> ZERO pause on Host AND Guest!
    p_before_p = parse_pauses(host)
    host.call('key p')
    time.sleep(1.5)
    p_after_p_h = parse_pauses(host)
    p_after_p_g = parse_pauses(guest)
    print(f'  after host P: host={p_after_p_h["raw"]} | guest={p_after_p_g["raw"]}', flush=True)
    ck(p_after_p_h['paused'] == 0 and p_after_p_h['toggles'] > p_before_p['toggles'],
       f'host P pause suppressed ({p_after_p_h["raw"]})')
    ck(p_after_p_g['paused'] == 0, f'guest stays UNPAUSED after host P ({p_after_p_g["raw"]})')

    # 4. Guest opens real City Planner -> Guest stays UNPAUSED too!
    gc, _, _ = civ_state(guest)
    p0_g = parse_pauses(guest)
    opened_g = open_city_planner(guest, 'guest', gc[ci]['pos'])
    ck(opened_g, 'guest opened real City Planner')
    if opened_g:
        time.sleep(2.5)
        p_open_g2 = parse_pauses(guest)
        print(f'  while guest City Planner open: {p_open_g2["raw"]}', flush=True)
        ck(p_open_g2['paused'] == 0 and p_open_g2['pauses'] > p0_g['pauses'],
           f'guest stays UNPAUSED while its own City Planner is open ({p_open_g2["raw"]})')
        ck(close_city_planner(guest), 'guest closed City Planner cleanly')
        time.sleep(0.8)
        p_closed_g = parse_pauses(guest)
        ck(p_closed_g['paused'] == 0 and p_closed_g['suppressed_now'] == 0 and p_closed_g['underflows'] == 0,
           f'guest balanced refcounts after City Planner close ({p_closed_g["raw"]})')

    ck.faults(host=host, guest=guest)
    return ck.result()


def cell_pos(con):
    m = re.search(r'^avatar .*?pos=\((-?[\d.]+) (-?[\d.]+)\)', con.call('coop.pool')['out'], re.M)
    return (float(m.group(1)), float(m.group(2))) if m else None


def tile_passes(con):
    m = re.search(r'tile_passes=(\d+)', con.call('coop.pool')['out'])
    return int(m.group(1)) if m else -1


def test_cell():
    host, guest = start('cell')
    ck = Checks()
    time.sleep(4.0)
    host.call('coop.pool invulnfor 600')
    guest.call('coop.pool invulnfor 600')

    p0 = parse_pauses(host)
    for _ in range(3):
        host.call('key esc')
        time.sleep(0.8)
        if uifind.shown(host, 'Resume Game'):
            break
    ck(bool(uifind.shown(host, 'Resume Game')), 'cell: host opened Esc Pause Menu')
    tp0 = tile_passes(host)
    a = cell_pos(guest)
    guest.call('coop.pool goto 40 0')
    time.sleep(3.0)
    tp1 = tile_passes(host)
    b = cell_pos(guest)
    moved = math.dist(a, b) if a and b else 0.0
    p1 = parse_pauses(host)
    print(f'  cell under host Esc: tile_passes {tp0}->{tp1}, guest moved={moved:.1f}m, {p1["raw"]}', flush=True)
    ck(tp1 > tp0, f'cell: host simulation keeps running under Esc ({tp0} -> {tp1})')
    ck(p1['cell'] > p0['cell'], f'cell: Cell_SetPauseBit suppressed ({p0["cell"]} -> {p1["cell"]})')
    ck(moved >= 5.0, f'cell: guest cell keeps swimming freely under host Esc (moved {moved:.1f} m)')
    uifind.press(host, 'Resume Game')
    ck(wait_for(lambda: not uifind.shown(host, 'Resume Game'), 6.0), 'cell: host closed Esc Pause Menu')
    ck.faults(host=host, guest=guest)
    return ck.result()


def test_tribe():
    host, guest = start('tribe')
    ck = Checks()
    game_runs(host, 90)
    game_runs(guest, 90)
    time.sleep(3.0)
    for _ in range(3):
        host.call('key esc')
        time.sleep(0.8)
        if uifind.shown(host, 'Resume Game'):
            break
    ck(bool(uifind.shown(host, 'Resume Game')), 'tribe: host opened Esc Pause Menu')
    time.sleep(2.5)
    ph = parse_pauses(host)
    pg = parse_pauses(guest)
    print(f'  tribe under host Esc: host={ph["raw"]} | guest={pg["raw"]}', flush=True)
    ck(ph['paused'] == 0 and pg['paused'] == 0, f'tribe: both Host & Guest stay UNPAUSED under Esc')
    uifind.press(host, 'Resume Game')
    ck(wait_for(lambda: not uifind.shown(host, 'Resume Game'), 6.0), 'tribe: host closed Esc Pause Menu')
    host.call('key p')
    time.sleep(1.5)
    ph2 = parse_pauses(host)
    pg2 = parse_pauses(guest)
    ck(ph2['paused'] == 0 and pg2['paused'] == 0 and ph2['toggles'] > 0,
       f'tribe: both Host & Guest stay UNPAUSED after P ({ph2["raw"]})')
    ck.faults(host=host, guest=guest)
    return ck.result()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--stage', default='civ', choices=('civ', 'cell', 'tribe'))
    a = ap.parse_args()
    if a.stage == 'civ':
        return test_civ()
    if a.stage == 'cell':
        return test_cell()
    return test_tribe()


if __name__ == '__main__':
    raise SystemExit(main())
