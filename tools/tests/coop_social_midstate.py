#!/usr/bin/env python3
"""Guest multi-round Creature social mid-state regression test (BUG-1624).

Previously all automated Creature social tests used 1-round starter Kooks or checked only the
final win state, so two bugs slipped into v0.8.3:
  1. `SocialMeter_AddSegment` received full `delta` on BOTH opposing arcs (bar 0 and bar 1),
     filling the visual circle 2x too fast (100% full at 50% progress on 2+ round creatures).
  2. Host `MSG_NPC_ANIM` packets could overwrite the guest's `K_PROMPT` social animation on
     the engaged proxy, and `K_PROMPT` played only the bare animation instead of the full
     social ability.

This test uses the mid-Creature campaign save (`creature_cadian`) where wild herds require
2+ social rounds, locates a 2+ round mirrored creature whose prompts the guest can answer
(reading native tuning +0x424 and alpha flag +0xB58 bit 0), plays Round 1 on the guest,
inspects the live intermediate state at ~50% progress (`coop.social meter` + `meter_mid`
keyframe), asserts proportional half-span arc geometry (not 2x overfill), verifies Prompt #2
plays cleanly without host animation stomp, and completes the social game on both host and
guest.

Twin: `SPORE_FIX_OFF=social.guest_sync_polish` (`creature_social_midstate_off`) must FAIL on
the 2x arc overfill assertion at mid-progress."""
import re
import time

from coop_creature_social import num, social
from coop_creature_social_ally import engage, guest_list, host_list, pos, social_stance
from coop_creature_social_kinds import answer, bar, herds, modes, own_social
from coop_creature_social_meter import SING, meter
from coop_creature_social_prompts import wait_prompt
from twoinst import Checks, keyframe, start


def _r32(con, addr):
    out = con.call(f'mem.read 0x{addr:X} 4')['out'].strip()
    m = re.search(r'^[0-9A-Fa-f]{8}\s+([0-9A-Fa-f]{2})\s+([0-9A-Fa-f]{2})\s+([0-9A-Fa-f]{2})\s+([0-9A-Fa-f]{2})', out)
    if not m:
        return 0
    return int.from_bytes(bytes(int(m.group(i), 16) for i in (1, 2, 3, 4)), 'little')


def host_ptrs(host):
    """{id: (ptr, species, hp, dead, impressed)} from `coop.npc list`."""
    out = {}
    for m in re.finditer(
        r'^\s*#(\d+) (?:0x)?([0-9A-Fa-f]+) species=(\S+) hp=([\d.]+) dist=[\d.]+( DEAD)? pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)(.*)$',
        host.call('coop.npc list')['out'],
        re.M,
    ):
        rest = m.group(9)
        imp = re.search(r'impressed=(\d)', rest)
        out[int(m.group(1))] = (
            int(m.group(2), 16),
            m.group(3),
            float(m.group(4)),
            bool(m.group(5)),
            bool(imp and imp.group(1) == '1'),
        )
    return out


def npc_rounds_needed(host, ptr):
    """Exact native rounds_needed: clamp(*(tuning+0x424), 1, 6) + (*(ptr+0xB58) & 1)."""
    tuning = _r32(host, ptr + 0xE84)
    base = _r32(host, tuning + 0x424) if tuning else 1
    base = max(1, min(6, base))
    alpha = 1 if (_r32(host, ptr + 0xB58) & 1) else 0
    return base + alpha, base, alpha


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


def _find_multiround_in_world(host, guest, species_filter=None):
    gl = guest_list(guest)
    hp_map = host_ptrs(host)
    md = modes(host)
    found = []
    for nid, (ptr, sp, hp_val, dead, imp) in sorted(hp_map.items()):
        if dead or hp_val <= 0 or imp or not gl.get(nid, (False,))[0]:
            continue
        if species_filter and sp != species_filter:
            continue
        mode = md.get(nid, ('', 0))[1]
        if mode not in (1, 2, 3):
            continue
        rds, base, alpha = npc_rounds_needed(host, ptr)
        if rds >= 2:
            found.append((rds, nid, sp, base, alpha))
    found.sort()  # prefer 2-round creatures for fast deterministic completion
    return found


def _click_prompt_answer(guest, buttons, retries=6):
    a0 = num(r'acts_sent=(\d+)', social(guest), 0)
    kind = int(num(r'prompt_kind=(\d+)', social(guest), 1))
    for _ in range(retries):
        if kind in buttons:
            answer(guest, kind, buttons)
        else:
            guest.call(f'move {SING[0]} {SING[1]}')
            time.sleep(0.25)
            guest.call(f'click {SING[0]} {SING[1]}')
        time.sleep(0.55)
        if num(r'acts_sent=(\d+)', social(guest), 0) > a0:
            return True
    return False


def main():
    host, guest = start('creature_cadian')
    ck = Checks()
    for c in (host, guest):
        c.call('coop.team hp 1000')
    time.sleep(2)

    own = own_social(guest)
    own_kinds = set(own.keys())
    print(f'  guest social kinds: {sorted(own_kinds)}', flush=True)

    # First check already-mirrored 2+ round creatures; otherwise visit nearby answerable herds
    candidates = _find_multiround_in_world(host, guest)
    if not candidates:
        hs = sorted(
            [h for h in herds(host) if h[5] and {k for k, _, _ in h[5]} <= own_kinds],
            key=lambda h: h[4],
        )
        print(f'  visiting answerable herds ({len(hs)} found)...', flush=True)
        for herd in hs[:8]:
            home = herd[3]
            host.call('coop.npc gopos %.2f %.2f %.2f' % (home[0] + 6, home[1], home[2]))
            time.sleep(2)
            hp = pos(host)
            guest.call('coop.npc gopos %.2f %.2f %.2f' % (hp[0] + 2, hp[1], hp[2]))
            t0 = time.time()
            while time.time() - t0 < 22:
                time.sleep(2)
                candidates = _find_multiround_in_world(host, guest)
                if candidates:
                    break
            if candidates:
                print(f'  found 2+ round candidates near herd {herd[0]} (dist={herd[4]} m): {candidates[:4]}', flush=True)
                break

    ck(bool(candidates), f'found mirrored 2+ round creature(s) on creature_cadian ({candidates[:4]})')
    if not candidates:
        ck.faults(host=host, guest=guest)
        return ck.result()

    expected_rounds, target_nid, target_sp, base_r, alpha_r = candidates[0]
    print(f'  selected #{target_nid} sp={target_sp} rounds={expected_rounds} (base={base_r} alpha={alpha_r})', flush=True)
    # Keep host ~35 m from the target so host pack bonus does not push a Lv1 guest into 1-shotting a 2-round Alpha.
    host.call(f'coop.npc gonpc {target_nid} 35')
    time.sleep(1)
    guest.call(f'coop.social goto {target_nid}')
    time.sleep(2.5)

    buttons, slots = {}, {}
    for _ in range(6):
        social_stance(guest)
        time.sleep(0.5)
        buttons, slots = bar(guest)
        if buttons and set(buttons) == set(slots):
            break
    print(f'  guest social bar buttons: {buttons}', flush=True)

    n0 = num(r'prompts_in=(\d+)', social(guest), 0)
    engaged_ok = engage(guest, target_nid, 40)
    ck(engaged_ok, f'guest engaged 2+ round creature #{target_nid} (species={target_sp}, expected_rounds={expected_rounds})')
    if not engaged_ok:
        ck.faults(host=host, guest=guest)
        return ck.result()

    time.sleep(0.8)
    m0_txt = meter(guest)
    md0 = parse_meter(m0_txt)
    print(f'  #{target_nid} engaged: {m0_txt.strip()}', flush=True)
    w0 = md0.get('stage_win_msgs', 0)
    ck(md0.get('rounds', 0) >= 2, f'meter opened with rounds >= 2 (got {md0.get("rounds")})')

    # Wait for Prompt #1 and verify prompt animation plays on the guest proxy
    anim1, seen1, _ = wait_prompt(guest, target_nid, n0, secs=10, host=host)
    fam1 = [a for a in seen1 if anim1 and abs(int(a, 16) - int(anim1, 16)) < 0x20]
    print(f'  #{target_nid} prompt #1: {anim1}, proxy saw {sorted(set(seen1))}', flush=True)
    ck(anim1 is not None and bool(fam1),
       f'guest proxy played prompt #1 animation ({anim1}: {sorted(set(fam1))})')

    # Answer Round 1 and inspect MID-PROGRESS state before Round 2.
    # If guest's own Sing level >= expected_rounds (e.g. Sing Lv4 vs Lv1 Alpha), first send a
    # non-matching ability so Round 1 produces deterministic partial progress (~10-40%) instead
    # of one-shotting the 2-round creature.
    n1 = num(r'prompts_in=(\d+)', social(guest), 0)
    pkind1 = int(num(r'prompt_kind=(\d+)', social(guest), 1))
    own_pts1 = own.get(pkind1, (0, 1.0, ''))[1]
    if own_pts1 >= expected_rounds:
        all_ab = [
            (int(m.group(1), 16), int(m.group(2)))
            for m in re.finditer(r'^ab \d+ type=0x([0-9A-Fa-f]+) key=(\d+)', guest.call('coop.social abil -1')['out'], re.M)
        ]
        other_ab = next((t for t, k in all_ab if k != pkind1), None)
        if other_ab:
            guest.call(f'coop.social answer {target_nid} {other_ab:X}')
        else:
            _click_prompt_answer(guest, buttons)
    else:
        _click_prompt_answer(guest, buttons)

    mid_txt = ''
    mid = {}
    t0 = time.time()
    while time.time() - t0 < 6.0:
        time.sleep(0.15)
        mid_txt = meter(guest)
        mid = parse_meter(mid_txt)
        if mid.get('segs', 0) >= 1 and 0.04 < mid.get('drawn', 0.0) < 0.99:
            break
    print(f'  #{target_nid} mid-state: {mid_txt.strip()}', flush=True)

    drawn = mid.get('drawn', 0.0)
    hi = mid.get('hi', 0.0)
    pos_val = mid.get('pos', 0.0)
    ck(mid.get('visible') == 1, f'social meter stays visible at mid-progress ({mid_txt.strip()})')
    ck(0.04 <= drawn <= 0.85, f'reached genuine intermediate progress (drawn={drawn:.2f}, rounds={mid.get("rounds")})')
    ck(mid.get('seg0', 0) >= 1 and mid.get('seg1', 0) >= 1,
       f'both opposing arc bars pushed segments at mid-progress (seg_cnt={mid.get("seg0")}/{mid.get("seg1")})')
    # BUG-1624 core check: Spore's social arch spans 1.890 rad total -> 0.945 rad per opposing bar.
    # With bar_delta = delta * 0.5, at progress `drawn`, each bar reaches `drawn * 0.945` rad.
    # Old buggy code passed full `delta` to both bars, pushing each bar to `drawn * 1.890` rad (2x overfill).
    expected_rad = drawn * 0.945
    ck(abs(hi - expected_rad) <= 0.09 and abs(pos_val - expected_rad) <= 0.09,
       f'mid-progress arc is proportional half-arch, not 2x overfilled '
       f'(drawn={drawn:.2f}, raw_pos={pos_val:.3f}, raw_hi={hi:.3f}, expected={expected_rad:.3f} rad)')

    # Wait for Prompt #2 BEFORE taking the mid-state screenshot so kPromptNext (0.9 s) is never missed during disk I/O
    won = False
    for round_i in range(2, mid.get('rounds', 2) + 4):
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
            keyframe('meter_mid',
                     'guest mid-progress social meter: opposing arcs must fill proportionally, not 2x overfill',
                     {'guest': guest}, settle=0)
        _click_prompt_answer(guest, buttons)
        t_wait = time.time()
        while time.time() - t_wait < 4.5:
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
    ck(0.85 <= m_end.get('hi', 0.0) <= 1.05,
       f'final arc span equals single half-arch ~0.945 rad, not 1.890 rad 2x overfill (raw_hi={m_end.get("hi", 0.0):.3f})')
    ck(guest_list(guest).get(target_nid, (False, False))[1],
       f'guest proxy shows #{target_nid} impressed after multi-round win')
    ck(m_end.get('stage_win_msgs', 0) > w0,
       'guest creature-stage handler received social win message 0x60B4123')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
