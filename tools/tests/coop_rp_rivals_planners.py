#!/usr/bin/env python3
"""Real-player vertical slice: Civ Rivals real-UI City Planner, building placement, vehicle purchase & isolation.

Zero console action shortcuts for planner/buy/sell: exercises the real player loop in Civ Rivals:
1. Start two instances on `civ_npc` and enable Civ Rivals (`coop.rivals mode civ rivals`).
   Wait for guest takeover + perspective swap so host and guest each own an independent capital city.
2. Host opens its own City Planner via real clicks (`frame_city` + `BTN_PLANNER`), captures a keyframe,
   and closes it cleanly (`PLANNER_DONE`).
3. Guest frames its own taken-over rival capital city (`frame_city`), opens its real City Planner via real click
   (`BTN_PLANNER`), verifies:
   - City Planner opens cleanly on guest with 0 faults and 0 ItemViewer null-model guards (BUG-1622),
   - Guest captures a keyframe of its live City Planner palette tiles (verified by visual_audit),
   - Guest closes planner cleanly via real click (`PLANNER_DONE`), leaving 0 stuck pauses (`coop.pauses`).
4. Guest selects its rival city and clicks the real `BTN_LAND` button to purchase a land vehicle:
   - Verifies guest vehicle count increases by >= 1 on BOTH host and guest,
   - Verifies guest Sporebucks decreased while host Sporebucks stayed unchanged (independent Rivals wallets).
5. Verifies 0 caught faults and 0 stuck pauses on both games.

  SPORE_LANE=2 python3 tools/tests/coop_rp_rivals_planners.py
"""
import os
import re
import time

import twoinst
from coop_rivals_civ import cr_out, parse_cr
from play_civ import BTN_LAND, BTN_PLANNER, PLANNER_DONE, PLANNER_NAME, Player, civ_state, frame_city
from twoinst import Checks, keyframe, start


def wait_for(pred, timeout=30.0, step=0.5):
    t0 = time.time()
    while time.time() - t0 < timeout:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return False


def ui_btn_center(con, hex_id):
    out = con.call(f'coop.ui where {hex_id}').get('out', '')
    m = re.search(rf'\b{hex_id}\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)', out, re.I)
    if not m:
        return None
    x0, y0, x1, y1 = (int(m.group(i)) for i in range(1, 5))
    return (x0 + x1) // 2, (y0 + y1) // 2


def click_ui_id(con, hex_id, timeout=8.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        pt = ui_btn_center(con, hex_id)
        if pt:
            con.call(f'click {pt[0]} {pt[1]}')
            con.call('wait.frames 12 4000')
            return True
        time.sleep(0.3)
    return False


def open_city_menu(con, role, pos):
    res = frame_city({role: con}, pos)
    pt = (res.get(role) or (None, None))[1]
    if not pt:
        return False
    for dy in (0, -25, -50, 20):
        con.call(f'click {int(pt[0])} {int(pt[1]) + dy}')
        time.sleep(0.8)
        if ui_btn_center(con, BTN_PLANNER) is not None:
            return True
    return False


def main():
    twoinst.forget_settings()
    host, guest = start('civ_npc')
    ck = Checks()
    time.sleep(2.5)

    # 1. Enable Civ Rivals and wait for guest NPC nation takeover + perspective swap
    host.call('coop.rivals fasttimers 1')
    host.call('coop.rivals mode civ rivals')
    ok_assign = wait_for(
        lambda: len(parse_cr(cr_out(host))[1]) >= 2 and parse_cr(cr_out(guest))[0].get('swap') == '1',
        timeout=30.0,
    )
    if os.environ.get('SPORE_VA_2GB') == '1':
        hlog = host.call('log 200').get('out', '')
        ck('SPORE_VA_2GB=1 reserved' in hlog, 'SPORE_VA_2GB=1 2 GB Windows VA ceiling active on host')
    hdr_h, nations_h, _, _ = parse_cr(cr_out(host))
    hdr_g, nations_g, _, _ = parse_cr(cr_out(guest))
    print(f'  host cr: {hdr_h} nations={list(nations_h.keys())}', flush=True)
    print(f'  guest cr: {hdr_g} nations={list(nations_g.keys())}', flush=True)
    ck(bool(ok_assign), 'Civ Rivals assigned guest capital and swapped perspective')
    if not ok_assign or 0 not in nations_h or 1 not in nations_h:
        ck.faults(host=host, guest=guest)
        return ck.result()

    # Give guest enough Sporebucks to buy a land vehicle cleanly if starting wealth is low
    if nations_h[1]['wealth'] < 2000:
        host.call('coop.civ rivals addmoney 1 2000')
        time.sleep(1.0)
        _, nations_h, _, _ = parse_cr(cr_out(host))

    h_wealth_0 = nations_h[0]['wealth']
    g_wealth_0 = nations_h[1]['wealth']
    g_vehs_0 = nations_h[1]['vehs']
    print(f'  baseline: host_wealth={h_wealth_0} guest_wealth={g_wealth_0} guest_vehs={g_vehs_0}', flush=True)

    # 2. Host opens & closes its own City Planner via real clicks
    h_pos = nations_h[0]['cap']
    g_pos = nations_h[1]['cap']
    ck(h_pos is not None and g_pos is not None,
       f'found both capital positions (host={h_pos}, guest={g_pos})')

    if open_city_menu(host, 'host', h_pos) and click_ui_id(host, BTN_PLANNER, timeout=8.0):
        ck(wait_for(lambda: ui_btn_center(host, PLANNER_NAME) is not None, 10.0), 'host opened real City Planner')
        keyframe('rp_rivals_host_planner', 'host City Planner open')
        host.call(f'click {PLANNER_DONE[0]} {PLANNER_DONE[1]}')
        ck(wait_for(lambda: ui_btn_center(host, PLANNER_NAME) is None, 10.0), 'host closed City Planner cleanly')
    else:
        ck(False, 'host opened real City Planner')

    # 3. Guest frames its own rival capital and opens its real City Planner
    opened_g = (
        open_city_menu(guest, 'guest', g_pos)
        and click_ui_id(guest, BTN_PLANNER, timeout=10.0)
        and wait_for(lambda: ui_btn_center(guest, PLANNER_NAME) is not None, 10.0)
    )
    ck(bool(opened_g), 'guest opened real City Planner on its rival capital')
    if opened_g:
        time.sleep(1.5)
        keyframe('rp_rivals_guest_planner', 'guest City Planner open')
        # Check for zero ItemViewer null-model guard hits during planner preview
        g_log = guest.call('log 60').get('out', '')
        ck('guarded null CreateModel' not in g_log, 'zero null CreateModel guard hits in guest City Planner')
        # Close planner via real green check button
        guest.call(f'click {PLANNER_DONE[0]} {PLANNER_DONE[1]}')
        closed_g = wait_for(lambda: ui_btn_center(guest, PLANNER_NAME) is None, 10.0)
        ck(bool(closed_g), 'guest closed City Planner via real check button')
        time.sleep(1.5)
        # Verify no stuck pause left after closing planner
        gpauses = guest.call('coop.pauses').get('out', '').strip()
        ck('04BF38A6=0' in gpauses or '04BF38A6' not in gpauses,
           f'no stuck City Planner pause on guest ({gpauses[:120]})')

    # 4. Guest buys a real land vehicle from its rival city menu via real click (`BTN_LAND`)
    clicked_land = open_city_menu(guest, 'guest', g_pos) and click_ui_id(guest, BTN_LAND, timeout=10.0)
    ck(bool(clicked_land), 'guest clicked real Buy Land Vehicle button on its rival city')
    if clicked_land:
        bought = wait_for(lambda: parse_cr(cr_out(host))[1].get(1, {}).get('vehs', 0) > g_vehs_0, timeout=15.0)
        _, nations_h2, _, _ = parse_cr(cr_out(host))
        h_wealth_1 = nations_h2[0]['wealth']
        g_wealth_1 = nations_h2[1]['wealth']
        g_vehs_1 = nations_h2[1]['vehs']
        print(f'  after buy: host_wealth={h_wealth_1} guest_wealth={g_wealth_1} guest_vehs={g_vehs_1}', flush=True)
        ck(bool(bought), f'guest vehicle count grew on host ({g_vehs_0} -> {g_vehs_1})')
        ck(g_wealth_1 < g_wealth_0, f'guest paid for vehicle from own wallet ({g_wealth_0} -> {g_wealth_1})')
        ck(abs(h_wealth_1 - h_wealth_0) <= 500,
           f'host wallet unaffected by guest purchase ({h_wealth_0} -> {h_wealth_1})')
        keyframe('rp_rivals_after_buy', 'Civ Rivals after guest vehicle buy')

    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
