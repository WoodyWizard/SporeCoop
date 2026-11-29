#!/usr/bin/env python3
"""BUG-1616 / BUG-1617 / BUG-1618 / BUG-1619 live lab verification:
  - BUG-1616: EditorRigblock::Load (0x00441910) missing-part runtime substitute guard (prevents 0x00441F3B)
              and RLE part ID decoding (C&C 0x3E3A3A37 / 0x78BBEE40).
  - BUG-1617: Planet_MarkPlacementMask (0x00BBD410) zero/NaN pos guard + space_allies FillPlanetDataForTechLevel
              city pose sanitization (prevents 0x00BBD808 PlanetRecord_EcoLevel+0x858 crash on rival planets).
  - BUG-1618: Space Rivals guest emigration unlocks starter drive before jumping, verifies arrival at
              emigrated home star, and retries if refused.
  - BUG-1619: MissionCtrl_CheckHomeworldMission (0x00FEEFD0) null GetActivePlanet guard (prevents 0x00FEF1A2)
              and EmpireGrowth_ExpandStar (0x00FEB3A0) null star guard (prevents 0x00FEB3C1).

  SPORE_LANE=4 python3 tools/tests/coop_v0828_guards.py
"""
import re
import sys
import time

from harness import sp, waiter
import twoinst
from twoinst import Checks, start

wait = waiter(timeout=35, step=0.5, final=True)


def parse_kv(text):
    return dict(re.findall(r'(\w+)=([0-9A-Fa-f.-]+)', text or ''))


def place_star(con):
    m = re.search(r'place ([0-9A-F]+) star (\d+)', sp(con, 'star'))
    return (int(m.group(1), 16), int(m.group(2))) if m else (0, 0)


def main():
    host, guest = start('space')
    ck = Checks()

    # 1. Verify all 4 new engine guard hooks are installed and survive direct live probes with 0 faults
    for who, con in (('host', host), ('guest', guest)):
        rb = parse_kv(con.call('coop.rigblockguard')['out'])
        ck(rb.get('hooked') == '1' and rb.get('fix') == '1',
           f'{who}: EditorRigblock::Load guard hooked ({rb})')

        rb_cc = parse_kv(con.call('coop.rigblockguard probe 3E3A3A37 40626000')['out'])
        ck(rb_cc.get('sub_ok') == '1' and rb_cc.get('sub') not in (None, '00000000'),
           f'{who}: RLE C&C part 3E3A3A37 resolves to valid substitute ({rb_cc})')

        rb_unk = parse_kv(con.call('coop.rigblockguard probe DEADBEEF 40626000')['out'])
        ck(rb_unk.get('has') == '0' and rb_unk.get('sub_ok') == '1',
           f'{who}: unknown part DEADBEEF resolves to valid fallback ({rb_unk})')

        pm = parse_kv(con.call('coop.planetmaskguard probe')['out'])
        ck(pm.get('ret') == '0' and int(pm.get('guarded', '0')) >= 1,
           f'{who}: Planet_MarkPlacementMask zero-pos probe guarded cleanly ({pm})')

        sn = parse_kv(con.call('coop.spacenullguard probe')['out'])
        ck(sn.get('mission_hook') == '1' and sn.get('expand_hook') == '1' and int(sn.get('expand_guarded', '0')) >= 1,
           f'{who}: Space null guards hooked and EmpireGrowth null-star probe guarded ({sn})')

    # 2. Switch to Space Rivals (all_rivals) and verify guest emigrates AND arrives at its own home star (BUG-1618)
    _, host_star0 = place_star(host)
    print(f'  host initial star: {host_star0}', flush=True)
    print('  host preset:', host.call('coop.rivals preset all_rivals')['out'].strip(), flush=True)

    # Wait for guest emigration + teleport completion
    def guest_emigrated_and_jumped():
        st = parse_kv(sp(guest, 'rivals status'))
        _, gs = place_star(guest)
        return st.get('emigrated') == '1' and st.get('teleported') == '1' and gs != 0 and gs != host_star0

    ok_emig = wait(guest_emigrated_and_jumped, timeout=35)
    gst = parse_kv(sp(guest, 'rivals status'))
    _, g_star = place_star(guest)
    ck(ok_emig, f'guest emigrated & jumped off host star {host_star0} -> {g_star} ({gst})')

    # Zoom guest out to galaxy view (GetActivePlanet() == nullptr) and probe MissionCtrl_CheckHomeworldMission (BUG-1619)
    for _ in range(12):
        p, _ = place_star(guest)
        if not (p & 0xC0000000):
            break
        guest.call('wheel 720 540 -10')
        time.sleep(0.6)
    sn_gal = parse_kv(guest.call('coop.spacenullguard probe')['out'])
    ck(int(sn_gal.get('mission_guarded', '0')) >= 1,
       f'guest: MissionCtrl_CheckHomeworldMission null-planet probe guarded in galaxy view ({sn_gal})')

    # Allow mirror sync (space_allies FillPlanetDataForTechLevel + BUG-1617 sanitize_planet_cities)
    time.sleep(3)

    # Have host jump to guest's emigrated home star and verify 0 faults (BUG-1617)
    if g_star and g_star != host_star0:
        print('  host jumpto guest star:', sp(host, f'jumpto {g_star}').strip(), flush=True)
        time.sleep(2.0)

    # Check 0 faults on both host and guest (no 0x00441F3B, 0x00BBD808, 0x00FEF1A2, 0x00FEB3C1)
    for who, con in (('host', host), ('guest', guest)):
        ex = con.call('exc')['out']
        ck('total faults: 0' in ex, f'{who}: zero caught faults ({ex.strip().splitlines()[0]})')

    print(f'RESULT: {"PASS" if ck.ok else "FAIL"}', flush=True)
    return 0 if ck.ok else 1


if __name__ == '__main__':
    sys.exit(main())
