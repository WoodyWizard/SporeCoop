#!/usr/bin/env python3
"""Tribe Rivals guest pop cap, hut tier progression (6/9/12), and baby purchase (BUG-1620).

1. Start two games on `tribe` fixture and enable Tribe Rivals (`coop.rivals mode tribe rivals`).
2. Verify guest's assigned NPC-origin tribe reports `my_tier=0`, `my_max_pop=6`, `hud_cap=6`
   (NOT the NPC archetype cap of 3-5 from 0x00C8EC70's table 0x1695460).
3. Give guest food and buy babies up to 6 (past NPC cap 4); verify 7th baby at tier 0 is capped.
4. Ally 1st NPC tribe for guest (`setrel 1 <npc1> 4`):
   - Verify guest upgrades to `my_tier=1`, `my_max_pop=9`, `hud_cap=9`, and can buy babies past 6 (to 7+).
5. Ally 2nd NPC tribe for guest (`setrel 1 <npc2> 4`):
   - Verify guest upgrades to `my_tier=2`, `my_max_pop=12`, `hud_cap=12`, and can buy babies past 9 (to 10+).
PASS: 1..5 with zero faults.
SPORE_FIX_OFF=rivals.tribe_guest_pop_cap: `my_max_pop` stays at NPC cap (<6), `my_tier` stays 0, and
`hud_cap` never reaches 9/12 -> FAIL.

  SPORE_LANE=6 python3 tools/tests/coop_rivals_tribe_pop_cap.py
"""
import re
import time

from coop_rivals_tribe import parse_assign, parse_int, tr_out, wait_for
import twoinst
from twoinst import Checks, start


def parse_npcs(out):
    return re.findall(r'npc pol=([0-9A-Fa-f]+)', out or '')


def main():
    twoinst.forget_settings()
    host, guest = start('tribe')
    ck = Checks()
    time.sleep(2.0)

    # 1. Enable Tribe Rivals & wait for assignment + perspective swap
    host.call('coop.rivals fasttimers 1')
    host.call('coop.rivals mode tribe rivals')
    ok_assign = wait_for(
        lambda: parse_assign(tr_out(host), 1) is not None and parse_int(tr_out(guest), 'swapped') == 1,
        25.0,
    )
    st_h = tr_out(host)
    st_g = tr_out(guest)
    ck(bool(ok_assign), f'Tribe Rivals assigned guest tribe and swapped perspective ({st_g.splitlines()[0]})')
    if not ok_assign:
        return ck.result()

    # 2. Check initial guest pop cap = 6 (NOT NPC archetype cap 3-5) and HUD cap = 6
    tier0 = parse_int(st_g, 'my_tier')
    max0 = parse_int(st_g, 'my_max_pop')
    hud0 = parse_int(st_g, 'hud_cap')
    print(f'  initial guest: tier={tier0} my_max_pop={max0} hud_cap={hud0}', flush=True)
    ck(tier0 == 0 and max0 == 6 and hud0 == 6,
       f'guest tier 0 has player pop cap 6 & hud_cap 6 (got tier={tier0} max={max0} hud={hud0})')

    # 3. Give guest food and buy babies up to 6, then confirm 7th is refused at tier 0
    host.call('coop.tribe rivals addfood 1 150')
    time.sleep(0.5)
    for _ in range(8):
        a1 = parse_assign(tr_out(host), 1)
        if a1 and a1['members'] >= 6:
            break
        host.call('coop.tribe rivals baby 1')
        time.sleep(0.25)
    a1 = parse_assign(tr_out(host), 1)
    print(f'  after tier-0 babies: host view members={a1["members"] if a1 else -1}', flush=True)
    ck(a1 is not None and a1['members'] == 6,
       f'guest grew cleanly to tier-0 cap 6 (got {a1["members"] if a1 else -1})')

    cap_before = parse_int(tr_out(host), 'babies_capped')
    b_over = (host.call('coop.tribe rivals baby 1').get('out') or '').strip()
    cap_after = parse_int(tr_out(host), 'babies_capped')
    print(f'  7th baby at tier 0: [{b_over}] babies_capped {cap_before}->{cap_after}', flush=True)
    ck(cap_after > cap_before, f'7th baby refused at tier-0 cap 6 ({b_over})')

    # Ensure >= 2 free NPC tribes exist
    for _ in range(4):
        if len(parse_npcs(tr_out(host))) >= 2:
            break
        host.call('coop.tribe rivals form_npc')
        time.sleep(0.8)
    npcs = parse_npcs(tr_out(host))
    print(f'  free NPC tribes: {npcs}', flush=True)
    ck(len(npcs) >= 2, f'at least 2 free NPC tribes available ({len(npcs)})')
    if len(npcs) < 2:
        ck.faults(host=host, guest=guest)
        return ck.result()

    # 4. Ally 1st NPC tribe -> tier 1, pop cap 9, hud_cap 9
    host.call(f'coop.tribe rivals setrel 1 0x{npcs[0]} 4')
    ok_t1 = wait_for(
        lambda: parse_int(tr_out(guest), 'my_tier') == 1
        and parse_int(tr_out(guest), 'my_max_pop') == 9
        and parse_int(tr_out(guest), 'hud_cap') == 9,
        8.0,
    )
    st_g1 = tr_out(guest)
    print(f'  after 1st NPC ally: {st_g1.splitlines()[0]}', flush=True)
    ck(bool(ok_t1), f'1st NPC ally upgraded guest to tier=1 max=9 hud=9 ({st_g1.splitlines()[0]})')

    # Grow guest from 6 to 9 at tier 1
    for _ in range(4):
        a1 = parse_assign(tr_out(host), 1)
        if a1 and a1['members'] >= 9:
            break
        host.call('coop.tribe rivals baby 1')
        time.sleep(0.25)
    a1 = parse_assign(tr_out(host), 1)
    print(f'  after tier-1 babies: members={a1["members"] if a1 else -1}', flush=True)
    ck(a1 is not None and a1['members'] == 9,
       f'guest grew cleanly to tier-1 cap 9 (got {a1["members"] if a1 else -1})')

    # 5. Ally 2nd NPC tribe -> tier 2, pop cap 12, hud_cap 12
    host.call(f'coop.tribe rivals setrel 1 0x{npcs[1]} 4')
    ok_t2 = wait_for(
        lambda: parse_int(tr_out(guest), 'my_tier') == 2
        and parse_int(tr_out(guest), 'my_max_pop') == 12
        and parse_int(tr_out(guest), 'hud_cap') == 12,
        8.0,
    )
    st_g2 = tr_out(guest)
    print(f'  after 2nd NPC ally: {st_g2.splitlines()[0]}', flush=True)
    ck(bool(ok_t2), f'2nd NPC ally upgraded guest to tier=2 max=12 hud=12 ({st_g2.splitlines()[0]})')

    b10 = (host.call('coop.tribe rivals baby 1').get('out') or '').strip()
    a1_final = parse_assign(tr_out(host), 1)
    print(f'  10th baby at tier 2: [{b10}] members={a1_final["members"] if a1_final else -1}', flush=True)
    ck(a1_final is not None and a1_final['members'] >= 10,
       f'guest grew past 9 to >=10 at tier-2 cap 12 (got {a1_final["members"] if a1_final else -1})')

    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
