#!/usr/bin/env python3
"""Guest multi-round Creature social mid-state regression test (BUG-1624).

Previously all automated Creature social tests used 1-round Kooks or checked only the final
win state, so two bugs slipped into v0.8.3:
  1. `SocialMeter_AddSegment` received full `delta` on BOTH opposing arcs (bar 0 and bar 1),
     filling the visual circle 2x too fast (100% full at 50% progress on 2+ round creatures).
  2. Host `MSG_NPC_ANIM` packets could overwrite the guest's `K_PROMPT` social animation on
     the engaged proxy, and `K_PROMPT` played only the bare animation instead of the full
     social ability.

This test finds a 2+ round wild creature (an Alpha Kook on `creature` or a 2+ round animal),
plays Round 1 on the guest, inspects the live intermediate state at ~50% progress (`coop.social
meter` + `meter_mid` keyframe), asserts proportional half-span arc geometry (`hi <= drawn * 0.6`
instead of 2x overfill), verifies Prompt #2 plays cleanly without host animation stomp, and
completes the social game to verify impression on both host and guest.

Twin: `SPORE_FIX_OFF=social.guest_sync_polish` (`creature_social_midstate_off`) must FAIL on
the 2x arc overfill assertion at mid-progress."""
import re
import time

from coop_creature_social import KOOK, num, social
from coop_creature_social_ally import engage, guest_list, host_list, pos
from coop_creature_social_meter import SING, meter
from coop_creature_social_prompts import cur_anim, wait_prompt
from twoinst import Checks, keyframe, shot, start


def parse_meter(text):
    """Parse `coop.social meter` output into a dict of floats/ints."""
    out = {}
    for k in ('visible', 'visible_at_win', 'full', 'rounds', 'open_for', 'opened', 'bars',
              'segs', 'closed', 'win_msgs', 'stage_win_msgs', 'missed', 'visible_after_win'):
        m = re.search(rf'\b{k}=(-?\d+)', text)
        if m:
            out[k] = int(m.group(1))
    for k in ('bar0', 'drawn', 'frac_set'):
        m = re.search(rf'\b{k}=([-\d.]+)', text)
        if m:
            out[k] = float(m.group(1))
    m_raw = re.search(r'\braw=([-\d.]+)/([-\d.]+)/([-\d.]+)', text)
    if m_raw:
        out['lo'] = float(m_raw.group(1))
        out['pos'] = float(m_raw.group(2))
        out['hi'] = float(m_raw.group(3))
    m_sc = re.search(r'\bseg_cnt=(-?\d+)/(-?\d+)', text)
    if m_sc:
        out['seg0'] = int(m_sc.group(1))
        out['seg1'] = int(m_sc.group(2))
    return out


def main():
    host, guest = start('creature')
    ck = Checks()
    for c in (host, guest):
        c.call('coop.team hp 1000')
    time.sleep(2)

    gl = guest_list(guest)
    hl = host_list(host)
    kooks = [i for i, v in hl.items() if v[0] == KOOK and not v[2] and v[1] > 0 and not v[3] and gl.get(i, (False,))[0]]
    ck(len(kooks) >= 2, f'guest mirrors multiple Kooks ({kooks})')
    if len(kooks) < 2:
        ck.faults(host=host, guest=guest)
        return ck.result()

    host.call(f'coop.npc gonpc {kooks[0]} 10')
    time.sleep(1)
    hp = pos(host)
    guest.call('coop.npc gopos %.2f %.2f %.2f' % (hp[0] + 2, hp[1], hp[2]))
    time.sleep(3)

    # Scan mirrored Kooks (or nearby socializable species) for a 2+ round creature (e.g. Alpha Kook)
    target_nid = None
    open_meter = None
    for nid in kooks:
        n_before = num(r'prompts_in=(\d+)', social(guest), 0)
        if not engage(guest, nid, 35):
            print(f'  #{nid}: could not engage', flush=True)
            continue
        time.sleep(1.0)
        m_txt = meter(guest)
        md = parse_meter(m_txt)
        print(f'  #{nid} engaged: {m_txt.strip()}', flush=True)
        if md.get('rounds', 1) >= 2:
            target_nid = nid
            open_meter = (m_txt, md, n_before)
            break
        # 1-round Kook: step away briefly before trying next Kook
        guest.call('key esc')
        time.sleep(0.4)
        guest.call('key esc')
        time.sleep(0.5)

    ck(target_nid is not None, f'found and engaged a 2+ round creature on creature fixture (#{target_nid})')
    if target_nid is None:
        ck.faults(host=host, guest=guest)
        return ck.result()

    _, md0, n0 = open_meter
    w0 = md0.get('stage_win_msgs', 0)

    # Wait for Prompt #1 and verify prompt animation plays on the guest proxy
    anim1, seen1, _ = wait_prompt(guest, target_nid, n0, secs=10, host=host)
    fam1 = [a for a in seen1 if anim1 and abs(int(a, 16) - int(anim1, 16)) < 0x20]
    print(f'  #{target_nid} prompt #1: {anim1}, proxy saw {sorted(set(seen1))}', flush=True)
    ck(anim1 is not None and bool(fam1),
       f'guest proxy played prompt #1 animation ({anim1}: {sorted(set(fam1))})')

    # Answer Round 1 with Sing (real bar click) and inspect MID-PROGRESS state before Round 2
    n1 = num(r'prompts_in=(\d+)', social(guest), 0)
    guest.call(f'move {SING[0]} {SING[1]}')
    time.sleep(0.25)
    guest.call(f'click {SING[0]} {SING[1]}')

    mid_txt = ''
    mid = {}
    t0 = time.time()
    while time.time() - t0 < 6.0:
        time.sleep(0.2)
        mid_txt = meter(guest)
        mid = parse_meter(mid_txt)
        if mid.get('segs', 0) >= 1 and 0.05 < mid.get('drawn', 0.0) < 0.99:
            break
    print(f'  #{target_nid} mid-state: {mid_txt.strip()}', flush=True)
    shot(guest, 'social_meter_mid_guest.png')
    keyframe('meter_mid',
             'guest mid-progress social meter (~50%): opposing arcs must fill half-span, not 100%',
             {'guest': guest}, settle=0)

    drawn = mid.get('drawn', 0.0)
    hi = mid.get('hi', 0.0)
    pos_val = mid.get('pos', 0.0)
    ck(mid.get('visible') == 1, f'social meter stays visible at mid-progress ({mid_txt.strip()})')
    ck(0.10 <= drawn <= 0.85, f'reached genuine intermediate progress (drawn={drawn:.2f}, rounds={mid.get("rounds")})')
    ck(mid.get('seg0', 0) >= 1 and mid.get('seg1', 0) >= 1,
       f'both opposing arc bars pushed segments at mid-progress (seg_cnt={mid.get("seg0")}/{mid.get("seg1")})')
    # BUG-1624 core check: each opposing bar spans half the circle (bar_delta = delta * 0.5).
    # Old buggy code passed full delta to both bars, pushing hi/pos to ~drawn instead of ~drawn*0.5.
    expected_max_bar = drawn * 0.65 + 0.04
    ck(0.05 < hi <= expected_max_bar and pos_val <= expected_max_bar,
       f'mid-progress arc is proportional half-span, not 2x overfilled '
       f'(drawn={drawn:.2f}, raw_pos={pos_val:.3f}, raw_hi={hi:.3f}, max_allowed={expected_max_bar:.3f})')

    # Complete remaining rounds cleanly and verify win on both host and guest
    won = False
    for round_i in range(2, mid.get('rounds', 2) + 3):
        if host_list(host).get(target_nid, (0, 0, 0, False))[3]:
            won = True
            break
        anim_n, seen_n, _ = wait_prompt(guest, target_nid, n1, secs=10, host=host)
        n1 = num(r'prompts_in=(\d+)', social(guest), 0)
        print(f'  #{target_nid} prompt #{round_i}: {anim_n}, proxy saw {sorted(set(seen_n))}', flush=True)
        if round_i == 2:
            fam2 = [a for a in seen_n if anim_n and abs(int(a, 16) - int(anim_n, 16)) < 0x20]
            ck(anim_n is not None and bool(fam2),
               f'guest proxy played prompt #2 animation cleanly ({anim_n}: {sorted(set(fam2))})')
        guest.call(f'move {SING[0]} {SING[1]}')
        time.sleep(0.25)
        guest.call(f'click {SING[0]} {SING[1]}')
        t_wait = time.time()
        while time.time() - t_wait < 4.0:
            time.sleep(0.25)
            if host_list(host).get(target_nid, (0, 0, 0, False))[3]:
                won = True
                break
        if won:
            break

    time.sleep(1.5)
    m_end = parse_meter(meter(guest))
    print(f'  #{target_nid} final meter: {meter(guest).strip()}', flush=True)
    ck(won, f'guest completed multi-round social game and impressed #{target_nid} on host')
    ck(guest_list(guest).get(target_nid, (False, False))[1],
       f'guest proxy shows #{target_nid} impressed after multi-round win')
    ck(m_end.get('stage_win_msgs', 0) > w0,
       'guest creature-stage handler received social win message 0x60B4123')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
