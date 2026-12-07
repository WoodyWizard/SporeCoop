#!/usr/bin/env python3
"""Real-player vertical slice: Host edits in real Creature Editor for ~25s while Guest plays natively (Away-Play).

Tests the real-world co-op moment where one player spends half a minute in the Creature Editor while the partner
leaves early and keeps playing natively:
1. Start two instances on `creature` and trigger an evolution vote (`coop.vote editor`, guest clicks real "I'm ready").
2. Both enter the real Creature Editor; guest leaves immediately via real "Done" click (`DONE`) while host STAYS
   in its editor for ~25 s.
3. While host is inside the editor (away-play active):
   - Guest moves around with real WASD keys + camera drags and stays connected with 0 faults and 0 stuck pauses.
   - Verify guest's `coop.status` stays connected and frames advance smoothly while host is in Editor.
   - Capture keyframes of host in Editor and guest playing live.
4. Host exits its Creature Editor via real "Done" click (`DONE`):
   - Verify host returns cleanly to `Creature` stage,
   - Verify BOTH peers stay in the same session, puppets re-sync (`coop.status` shows remote partner),
   - Verify 0 caught faults and 0 stuck pauses on both games.

  SPORE_LANE=2 python3 tools/tests/coop_rp_away_play.py
"""
import time

import twoinst
from coop_ui import Ui
from harness import frame, mode
from twoinst import Checks, keyframe, start

DONE = (1416, 1062)  # green "Done" button in 1440x1080 Creature Editor


def wait_for(pred, timeout=60.0, step=0.5):
    t0 = time.time()
    while time.time() - t0 < timeout:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return False


def main():
    twoinst.forget_settings()
    host, guest = start('creature')
    ck = Checks()
    gu = Ui(guest, 'guest')
    time.sleep(5.0)

    m0 = mode(host)
    print(f'  baseline mode={m0}', flush=True)

    # 1. Start evolution vote; guest clicks real "I'm ready" button in F9
    host.call('coop.vote editor')
    ready_vis = gu.wait(lambda s: (s.get('ready') or {}).get('vis'), 12, 'guest ready button')
    ck(bool(ready_vis), 'guest F9 vote prompt showed "I\'m ready"')
    if not ready_vis:
        ck.faults(host=host, guest=guest)
        return ck.result()
    gu.click('ready')

    # Wait for BOTH to enter the real Creature Editor
    both_ed = wait_for(lambda: mode(host) != m0 and mode(guest) != m0, timeout=75.0, step=1.0)
    ck(bool(both_ed), f'both entered Creature Editor (host={mode(host)}, guest={mode(guest)})')
    if not both_ed:
        ck.faults(host=host, guest=guest)
        return ck.result()

    # 2. Guest exits its editor via real "Done" click; host stays in Editor
    guest.call('wait.frames 120 45000')
    guest.call(f'click {DONE[0]} {DONE[1]}')
    guest_back = wait_for(lambda: mode(guest) == m0, timeout=60.0, step=1.0)
    ck(bool(guest_back) and mode(host) != m0,
       f'guest returned to Creature while host stayed in Editor (host={mode(host)}, guest={mode(guest)})')
    if not guest_back:
        ck.faults(host=host, guest=guest)
        return ck.result()

    keyframe('rp_away_host_in_editor', 'host in editor, guest live', [host, guest])

    # 3. Guest plays natively for ~22s while host stays inside the Creature Editor
    f_start = frame(guest)
    for step_i in range(6):
        guest.call('key 0x57 down')  # W
        time.sleep(0.8)
        guest.call('key 0x57 up')
        guest.call('key 0x44 down' if step_i % 2 == 0 else 'key 0x41 down')  # D / A
        time.sleep(0.5)
        guest.call('key 0x44 up' if step_i % 2 == 0 else 'key 0x41 up')
        guest.call('click 720 540')
        time.sleep(1.5)

    f_mid = frame(guest)
    gs_away = guest.call('coop.status').get('out', '')
    gpauses_away = guest.call('coop.pauses').get('out', '')
    ck(f_mid > f_start + 30, f'guest frames advanced smoothly during 20s away-play ({f_start} -> {f_mid})')
    ck("remote 0 'Alice'" in gs_away, f'guest remained connected while host edited ({gs_away.strip()[:120]})')
    ck('paused=1' not in gpauses_away.lower(), f'guest not stuck paused during away-play ({gpauses_away.strip()[:100]})')
    keyframe('rp_away_guest_live_2', 'guest after 20s away-play', [guest])

    # 4. Host finishes editing via real "Done" click and returns to live Creature world
    host.call(f'click {DONE[0]} {DONE[1]}')
    host_back = wait_for(lambda: mode(host) == m0, timeout=60.0, step=1.0)
    ck(bool(host_back), f'host exited Editor cleanly back to Creature (mode={mode(host)})')
    if host_back:
        time.sleep(5.0)
        hs_after = host.call('coop.status').get('out', '')
        gs_after = guest.call('coop.status').get('out', '')
        hp_after = host.call('coop.pauses').get('out', '')
        gp_after = guest.call('coop.pauses').get('out', '')
        ck("remote 1 'Bob'" in hs_after and "remote 0 'Alice'" in gs_after,
           'both peers stayed synced in session after host exited Editor')
        ck('paused=1' not in hp_after.lower() and 'paused=1' not in gp_after.lower(),
           f'no stuck pause after host returned (host={hp_after.strip()[:60]}, guest={gp_after.strip()[:60]})')
        keyframe('rp_away_both_back', 'both synced after host exited editor', [host, guest])

    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
