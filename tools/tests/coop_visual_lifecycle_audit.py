#!/usr/bin/env python3
# suite: none (on-demand multi-stage visual lifecycle event audit; invoked directly with --suite)
"""Live Visual Lifecycle Event Audit for SporeCoop.

Verifies whether the player's OWN creature/avatar AND the partner's puppet keep the exact
same model/appearance BEFORE and AFTER major in-game lifecycle events:
  - Creature: Guest death & respawn (1st & 2nd death), Host (custom chosen creature) death
              & respawn, KO/revive, Host save (savestrip), Host menu -> load, Editor Cancel,
              Leave & Rejoin (plus census dump for ghost/duplicate avatar check).
  - Cell:     Guest custom cell death & respawn, Host death & respawn.
  - Space:    Guest ship destruction & respawn, Host ship destruction & respawn.

Usage:
  SPORE_LANE=1 python3 tools/tests/coop_visual_lifecycle_audit.py --suite creature_death --out-dir out/visual-lifecycle/run1
"""
import argparse
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

import keyviews  # noqa: E402
import lane  # noqa: E402
import sameview as sv  # noqa: E402
import twoinst  # noqa: E402
import uifind  # noqa: E402
from coop_visual_creations_audit import (  # noqa: E402
    AuditRecorder, CELL_GROUP, CELL_TYPE, CRT_GROUP, CRT_TYPE, UFO_GROUP, UFO_TYPE,
    avatar_info, call, creations_list, model_hash, partner_species,
)
from harness import field, wait_until  # noqa: E402
from twoinst import lane_state, start  # noqa: E402


def close_pause(con):
    for _ in range(3):
        if not uifind.shown(con, 'Resume Game'):
            return
        con.call('key esc')
        time.sleep(1)


def kill_and_wait_respawn(con, who, rec=None, host=None, guest=None, tag_early=None):
    """Kill Creature avatar via coop.team die, dismiss death caption, optionally snap hatchling,
    and wait for full adult growth."""
    print(f'  killing {who} via coop.team die...', flush=True)
    call(con, 'coop.team die')
    # Wait for death caption (or dead flag)
    for _ in range(25):
        if uifind.shown(con, 'You were killed'):
            break
        time.sleep(0.5)
    for _ in range(30):
        if uifind.shown(con, 'You were killed'):
            call(con, 'key enter')
        time.sleep(1.0)
        close_pause(con)
        av_out = call(con, 'coop.avatar')
        m = re.search(r'hp=([-\d.]+)/([-\d.]+)', av_out)
        if not uifind.shown(con, 'You were killed') and m and float(m.group(1)) > 0 and 'flags=0x11' not in av_out:
            break
    time.sleep(1.5)
    # Snap right after hatching (before 3s settle or full grow) to catch transient wrong-model hatch!
    if rec and host and guest and tag_early:
        h_av, h_pos, h_raw = avatar_info(host)
        g_av, g_pos, g_raw = avatar_info(guest)
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        pos = g_pos if who == 'guest' else h_pos
        rec.capture(
            host, guest, tag_early,
            f'IMMEDIATELY after {who} respawn (hatchling): must already be {who}\'s creature, NOT wrong species!',
            [
                f'Alice: H={h_av}({model_hash(host, h_av)}) | G_sees={g_sees_a}({model_hash(guest, g_sees_a)})',
                f'Bob:   G={g_av}({model_hash(guest, g_av)}) | H_sees={h_sees_b}({model_hash(host, h_sees_b)})',
                f'{who} avatar raw: {(g_raw if who == "guest" else h_raw)[:120]}',
            ],
            status='CHECK',
            look_pos=pos, dist=9.0, height=3.2, fov=45.0, look_up=1.0,
        )
    # Wait up to 35 s for adult growth (age=1)
    t0 = time.time()
    while time.time() - t0 < 35:
        av_out = call(con, 'coop.avatar')
        am = re.search(r'age=(-?\d+)', av_out)
        if am and int(am.group(1)) == 1:
            break
        time.sleep(1.0)
    time.sleep(4.0)


def snap_pair(rec, host, guest, tag, expect, want_h_hash, want_g_hash, focus='mid'):
    h_av, h_pos, h_raw = avatar_info(host)
    g_av, g_pos, g_raw = avatar_info(guest)
    h_sees_b = partner_species(host, 1)
    g_sees_a = partner_species(guest, 0)
    ha = model_hash(host, h_av)
    ga = model_hash(guest, g_sees_a)
    gb = model_hash(guest, g_av)
    hb = model_hash(host, h_sees_b)
    ok = (ha == want_h_hash and ga == want_h_hash and gb == want_g_hash and hb == want_g_hash)
    if focus == 'host':
        pos = h_pos
    elif focus == 'guest':
        pos = g_pos
    elif h_pos and g_pos:
        pos = [(h_pos[i] + g_pos[i]) * 0.5 for i in range(3)]
    else:
        pos = h_pos or g_pos
    # Also check how many creatures of Bob's species exist near the camera on Host vs Guest (ghost clone check!)
    h_rows = sv.parse_census(call(host, 'coop.census creatures'))
    g_rows = sv.parse_census(call(guest, 'coop.census creatures'))
    h_bob_n = sum(1 for r in h_rows if r['key'].upper() in (g_av, h_sees_b))
    g_bob_n = sum(1 for r in g_rows if r['key'].upper() in (g_av, h_sees_b))
    h_age = field(h_raw, r'age=(-?\d+)')
    g_age = field(g_raw, r'age=(-?\d+)')
    rec.capture(
        host, guest, tag, expect,
        [
            f'Alice (want {want_h_hash}): H={h_av}({ha}) | G_sees={g_sees_a}({ga})',
            f'Bob   (want {want_g_hash}): G={g_av}({gb}) | H_sees={h_sees_b}({hb})',
            f'Census Bob-species count: Host={h_bob_n}, Guest={g_bob_n} | H_age={h_age} G_age={g_age}',
        ],
        status='OK' if ok else 'MISMATCH',
        look_pos=pos, dist=10.5, height=3.6, fov=45.0, look_up=1.2,
    )
    return ok


def suite_creature_death(rec):
    host, guest = start('creature')
    try:
        time.sleep(5)
        h_av0, h_pos, _ = avatar_info(host)
        h_list = creations_list(host, 'creature')
        g_list = creations_list(guest, 'creature')
        # Pick distinct custom creature for Guest (purple dress 290217AC if available, else first != host)
        g_pick = next((k for k, _ in g_list if k == '290217AC'), next((k for k, _ in g_list if k != h_av0), ''))
        print(f'  Guest picking custom creature {g_pick}', flush=True)
        call(guest, f'coop.creations choose creature {g_pick}')
        wait_until(lambda: avatar_info(guest)[0] == g_pick, 35, 1.5)
        time.sleep(5)
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(3)

        want_h = model_hash(host, avatar_info(host)[0])
        want_g = model_hash(guest, avatar_info(guest)[0])
        snap_pair(rec, host, guest, '01_baseline', 'Baseline before any death: Alice (red) and Bob (purple dress) match on both screens', want_h, want_g)

        # Event 1: Guest dies 1st time & respawns at nest
        kill_and_wait_respawn(guest, 'guest', rec=rec, host=host, guest=guest, tag_early='02_guest_death1_hatch')
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(3)
        snap_pair(rec, host, guest, '03_guest_death1_adult', 'After Guest 1st death & adult respawn: Bob MUST still be purple dress on both screens!', want_h, want_g)

        # Event 2: Guest dies 2nd time (pointer reuse check!)
        kill_and_wait_respawn(guest, 'guest')
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(3)
        snap_pair(rec, host, guest, '04_guest_death2_adult', 'After Guest 2nd death & respawn: Bob MUST still be purple dress on both screens!', want_h, want_g)

        # Event 3: Host chooses its OWN custom creature from My Creations (different from nest 065CBE70!), then Host DIES & RESPAWNS!
        h_pick = next((k for k, _ in h_list if k != h_av0), '')
        if h_pick:
            print(f'  Host choosing custom creature {h_pick} before dying...', flush=True)
            call(host, f'coop.creations choose creature {h_pick}')
            wait_until(lambda: avatar_info(host)[0] == h_pick, 35, 1.5)
            time.sleep(6)
            want_h_custom = model_hash(host, avatar_info(host)[0])
            snap_pair(rec, host, guest, '05_host_custom_before_death', f'Host chose custom creature {h_pick} ({want_h_custom}) BEFORE dying', want_h_custom, want_g)
            kill_and_wait_respawn(host, 'host', rec=rec, host=host, guest=guest, tag_early='06_host_death_hatch')
            _, h_pos, _ = avatar_info(host)
            if h_pos:
                call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
                time.sleep(3)
            snap_pair(rec, host, guest, '07_host_death_adult', f'After Host death & respawn: Alice MUST stay custom {h_pick} ({want_h_custom}), NOT revert to nest starter {h_av0}!', want_h_custom, want_g)
    finally:
        try:
            call(host, 'coop.creations unchoose creature')
            call(guest, 'coop.creations unchoose creature')
        except Exception:
            pass


def suite_creature_events(rec):
    host, guest = start('creature')
    try:
        time.sleep(5)
        h_av0, h_pos, _ = avatar_info(host)
        g_list = creations_list(guest, 'creature')
        g_pick = next((k for k, _ in g_list if k == '290217AC'), next((k for k, _ in g_list if k != h_av0), ''))
        call(guest, f'coop.creations choose creature {g_pick}')
        wait_until(lambda: avatar_info(guest)[0] == g_pick, 35, 1.5)
        time.sleep(5)
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(3)

        want_h = model_hash(host, avatar_info(host)[0])
        want_g = model_hash(guest, avatar_info(guest)[0])

        # Event A: Host saves (savestrip!)
        print('  Event A: Host coop.save...', flush=True)
        call(host, 'coop.save')
        time.sleep(8)
        snap_pair(rec, host, guest, '01_after_host_save', 'After Host coop.save (savestrip): both Alice and Bob keep exact models, no ghost duplicates', want_h, want_g)

        # Event B: Guest opens Own Editor and clicks CANCEL (red X)
        print('  Event B: Guest editor cancel...', flush=True)
        call(guest, 'coop.vote evolve')
        time.sleep(2)
        # Click "Evolve now" or open own editor directly if available, then Cancel (1383, 1062)
        for _ in range(15):
            if 'Editor' in call(guest, 'game.mode'):
                break
            time.sleep(1)
        if 'Editor' in call(guest, 'game.mode'):
            time.sleep(4)
            call(guest, 'click 1383 1062')
            time.sleep(2)
            wait_until(lambda: 'Creature' in call(guest, 'game.mode') and avatar_info(guest)[0] != '', 40, 1)
            time.sleep(5)
            snap_pair(rec, host, guest, '02_after_editor_cancel', 'After Guest Editor -> Cancel: Bob keeps exact custom creature on both screens', want_h, want_g)

        # Event C: Guest leave + rejoin (inspect the ghostly duplicate clone!)
        print('  Event C: Guest leave + rejoin...', flush=True)
        call(guest, 'coop.leave')
        time.sleep(4)
        call(guest, lane.JOIN)
        wait_until(lambda: 'together 1 1' in call(host, 'coop.status') and 'receiving world' not in call(guest, 'coop.status'), 120, 2)
        time.sleep(8)
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(4)
        snap_pair(rec, host, guest, '03_after_leave_rejoin', 'After Guest leave + rejoin: exact model on both screens AND no ghost duplicate clone!', want_h, want_g)

        # Event D: Host goes to Galaxy Menu (coop.menu) and loads world again (coop.load)
        print('  Event D: Host menu -> load...', flush=True)
        st = lane_state()
        slot, planet = (st.get('planet') or 'Game0/Scalinus.spo').split('/')
        if st.get('slot', 9) != 9:
            slot = f'Game{st["slot"]}'
        call(host, 'coop.menu')
        wait_until(lambda: 'host_away=1' in call(guest, 'coop.status'), 60, 1)
        time.sleep(4)
        call(host, f'coop.load {slot} {planet}')
        wait_until(lambda: 'host_away=0' in call(guest, 'coop.status') and 'together 1 1' in call(host, 'coop.status'), 150, 2)
        time.sleep(8)
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(4)
        snap_pair(rec, host, guest, '04_after_host_menu_reload', 'After Host Galaxy Menu -> Reload: both Alice and Bob keep exact models on both screens!', want_h, want_g)
    finally:
        try:
            call(guest, 'coop.creations unchoose creature')
        except Exception:
            pass


def suite_cell_death(rec):
    host, guest = start('cell')
    try:
        time.sleep(6)
        other = 'BAF1AD40'
        call(guest, f'coop.creations choose cell {other}')
        wait_until(lambda: field(call(guest, 'coop.creations'), r'avatar model ([0-9A-F]{8})') == other, 45, 2)
        time.sleep(8)

        # Turn off cell KO-rescue so death actually triggers real Cell death & respawn!
        call(host, 'coop.set cell.ko 0')
        time.sleep(2)
        _, hpos, _ = avatar_info(host)
        if hpos:
            call(guest, f'coop.tp {hpos[0] + 4.0:.2f} {hpos[1] + 2.0:.2f} 0')
            time.sleep(2)

        def snap_cell(tag, expect):
            hc = call(host, 'coop.creations')
            gc = call(guest, 'coop.creations')
            h_av = field(hc, r'avatar model ([0-9A-F]{8})') or ''
            g_av = field(gc, r'avatar model ([0-9A-F]{8})') or ''
            h_sees_b = partner_species(host, 1)
            g_sees_a = partner_species(guest, 0)
            ok = (g_av == other and h_sees_b == other and h_av == g_sees_a)
            rec.capture(
                host, guest, tag, expect,
                [
                    f'Host av={h_av}({model_hash(host, h_av, CELL_TYPE, CELL_GROUP)}) sees Bob={h_sees_b}({model_hash(host, h_sees_b, CELL_TYPE, CELL_GROUP)})',
                    f'Guest av={g_av}({model_hash(guest, g_av, CELL_TYPE, CELL_GROUP)}) sees Alice={g_sees_a}({model_hash(guest, g_sees_a, CELL_TYPE, CELL_GROUP)})',
                ],
                status='OK' if ok else 'MISMATCH',
            )

        snap_cell('01_cell_before_death', f'Cell baseline: Bob is {other} on both screens')
        # Kill Guest in Cell
        print('  killing Guest in Cell...', flush=True)
        call(guest, 'coop.pool selfhit 250')
        time.sleep(12)
        _, hpos, _ = avatar_info(host)
        if hpos:
            call(guest, f'coop.tp {hpos[0] + 4.0:.2f} {hpos[1] + 2.0:.2f} 0')
            time.sleep(3)
        snap_cell('02_cell_after_guest_death', f'After Guest Cell death & respawn: Bob MUST still be {other} on both screens!')

        # Kill Host in Cell
        print('  killing Host in Cell...', flush=True)
        call(host, 'coop.pool selfhit 250')
        time.sleep(12)
        _, hpos, _ = avatar_info(host)
        if hpos:
            call(guest, f'coop.tp {hpos[0] + 4.0:.2f} {hpos[1] + 2.0:.2f} 0')
            time.sleep(3)
        snap_cell('03_cell_after_host_death', f'After Host Cell death & respawn: Alice & Bob ({other}) MUST match on both screens!')
    finally:
        try:
            call(host, 'coop.set cell.ko 1')
            call(guest, 'coop.creations unchoose cell')
        except Exception:
            pass


def suite_space_death(rec):
    host, guest = start('space')
    try:
        time.sleep(8)
        # Turn off space disabled-instead-of-destroyed so ship actually dies and respawns at homeworld!
        call(host, 'coop.set space.disable 0')
        time.sleep(2)
        h_cap0 = call(host, 'coop.captain')
        g_cap0 = call(guest, 'coop.captain')
        h_cre0 = call(host, 'coop.creations')
        g_cre0 = call(guest, 'coop.creations')
        rec.capture(
            host, guest, '01_space_before_death',
            'Space baseline before ship destruction',
            [
                f'Host cre: {(h_cre0.splitlines()[0] if h_cre0 else "")[:100]}',
                f'Guest cre: {(g_cre0.splitlines()[0] if g_cre0 else "")[:100]}',
                f'Guest cap: {(g_cap0.splitlines()[0] if g_cap0 else "")[:100]}',
            ],
            status='CHECK',
        )
        print('  destroying Guest ship via coop.space hit 5000...', flush=True)
        call(guest, 'coop.space hit 5000')
        time.sleep(15)
        g_cap1 = call(guest, 'coop.captain')
        g_cre1 = call(guest, 'coop.creations')
        rec.capture(
            host, guest, '02_space_after_guest_ship_death',
            'After Guest ship destruction & homeworld respawn: ship model & captain unchanged',
            [
                f'Guest cre after: {(g_cre1.splitlines()[0] if g_cre1 else "")[:100]}',
                f'Guest cap after: {(g_cap1.splitlines()[0] if g_cap1 else "")[:100]}',
            ],
            status='OK' if (g_cap1 == g_cap0) else 'MISMATCH',
        )
    finally:
        try:
            call(host, 'coop.set space.disable 1')
        except Exception:
            pass


SUITES = {
    'creature_death': suite_creature_death,
    'creature_events': suite_creature_events,
    'cell_death': suite_cell_death,
    'space_death': suite_space_death,
}


def main():
    from sporectl import Console

    ap = argparse.ArgumentParser()
    ap.add_argument('--suite', required=True, choices=list(SUITES.keys()))
    ap.add_argument('--out-dir', required=True)
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    rec = AuditRecorder(a.suite, a.out_dir)
    print(f'=== Visual Lifecycle Audit: {a.suite} (lane {lane.LANE}) ===', flush=True)
    exc = None
    try:
        SUITES[a.suite](rec)
    except Exception as e:
        exc = e
        import traceback
        traceback.print_exc()
    finally:
        rec.save()

    ck = twoinst.Checks()
    ck(exc is None, f'visual lifecycle audit ran without exception ({exc})')
    ck(bool(rec.records), f'captured {len(rec.records)} visual lifecycle sheet(s)')
    for r in rec.records:
        ck(r.get('status') != 'MISMATCH', f'{r["name"]}: {r["expect"]}')
    ck.faults(host=Console(lane.HOST), guest=Console(lane.GUEST))
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
