#!/usr/bin/env python3
"""Real-player vertical slice: Cold restart -> Saved Co-op Worlds UI -> slot_cache mount -> Game0 return.

Verifies the real player "come back tomorrow" workflow that unit tests and warm-game tests never touch:
1. Start two instances on `creature`, guest joins and receives the shared world into `Game1` (co-op slot).
   Record the host's planet name and verify guest received the world + flushed `slot_cache` / saved co-op slot.
2. Host saves cleanly (`coop.save`) and BOTH games are cleanly shut down (`lane.sh('kill')`).
3. Cold-restart BOTH games from disk WITHOUT resetting `Games/` (`lane.run_guest()` + `lane.run_host()`).
4. On the cold-restarted guest in `GalaxyGameEntry`:
   - Open the Co-op window (`coop.uistate 1`), verify the `coopsaves` ("Saved co-op worlds") button is visible.
   - Click `coopsaves` by real click (and pick `dd0` if the worlds dropdown opens) -> wait for the saved co-op
     world to load into `Creature` stage!
   - Verify `coop.creations` / `coop.species` shows zero broken/missing models and `slot_cache` mounted cleanly.
   - Capture a keyframe screenshot of the resumed world.
5. Guest returns to `GalaxyGameEntry`, opens Co-op window -> clicks `coopsaves` -> picks the last dropdown item
   ("My own galaxy (Game0)") -> verifies active slot returns to `Game0` with zero faults!

  SPORE_LANE=2 python3 tools/tests/coop_save_restart_slot_cache.py
"""
import os
import re
import time

import lane
import twoinst
import uifind
from coop_ui import Ui, wait_up
from sporectl import Console
from twoinst import Checks, keyframe, start


def wait_for(pred, timeout=60.0, step=0.5):
    t0 = time.time()
    while time.time() - t0 < timeout:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return False


def mode_name(con):
    try:
        out = con.call('game.mode').get('out', '').strip()
        parts = out.split()
        return parts[1] if len(parts) >= 2 else (parts[0] if parts else '')
    except OSError:
        return ''


def dropdown_opts(st):
    opts = []
    for i in range(16):
        w = st.get(f'dd{i}')
        if w and w.get('vis'):
            opts.append((f'dd{i}', w))
    return opts


def main():
    twoinst.forget_settings()
    host, guest = start('creature')
    ck = Checks()
    time.sleep(3.0)

    # 1. Confirm guest received world into non-Game0 co-op slot and host saves cleanly
    games_dir = os.path.join(lane.GUEST_DIR, 'Games')
    coop_slots = sorted(
        d for d in (os.listdir(games_dir) if os.path.isdir(games_dir) else [])
        if d.startswith('Game') and d != 'Game0' and os.path.exists(os.path.join(games_dir, d, 'sporecoop.txt'))
    )
    gc_before = guest.call('coop.creations').get('out', '')
    print('  before restart guest co-op slots:', coop_slots, flush=True)
    print('  before restart guest creations:', gc_before.strip().splitlines()[:3], flush=True)
    ck(bool(coop_slots), f'guest wrote a saved co-op slot on disk ({coop_slots})')

    save_out = host.call('coop.save').get('out', '').strip()
    ck('saved' in save_out.lower(), f'host saved before shutdown ({save_out})')
    time.sleep(3.0)

    # 2. Cold shutdown of BOTH games (preserving Games/ and slot_cache on disk!)
    print('  shutting down both games for real cold restart...', flush=True)
    lane.sh('kill')
    time.sleep(3.0)

    # 3. Cold-restart BOTH games from disk
    lane.run_guest()
    ck(wait_up(lane.GUEST, 120), f'cold-restarted guest (inst {lane.GUEST}) came up')
    time.sleep(3.0)
    lane.run_host()
    ck(wait_up(lane.HOST, 120), f'cold-restarted host (inst {lane.HOST}) came up')

    host = Console(lane.HOST)
    guest = Console(lane.GUEST)
    gu = Ui(guest, 'guest')

    ck(wait_for(lambda: mode_name(guest) == 'GalaxyGameEntry', 90.0),
       f'guest reached GalaxyGameEntry after cold restart (mode={mode_name(guest)})')
    ck(wait_for(lambda: mode_name(host) == 'GalaxyGameEntry', 90.0),
       f'host reached GalaxyGameEntry after cold restart (mode={mode_name(host)})')
    time.sleep(2.0)

    # 4. On guest: open Co-op window on Choose step, click "Saved co-op worlds" (`coopsaves`)
    guest.call('coop.uistate 1')
    time.sleep(0.6)
    st = gu.state()
    # If on name step, click Continue; if on host/join step, click Back to Choose
    if st.get('page') == 'name' and (st.get('continue') or {}).get('vis'):
        gu.click('continue')
        time.sleep(0.5)
        st = gu.state()
    elif st.get('page') in ('host', 'join') and (st.get('back') or {}).get('vis'):
        gu.click('back')
        time.sleep(0.5)
        st = gu.state()

    saves_w = st.get('coopsaves')
    print(f'  cold guest page={st.get("page")} coopsaves={saves_w}', flush=True)
    ck(bool(saves_w and saves_w.get('vis')), f'Saved co-op worlds button visible after cold restart ({saves_w})')
    if saves_w and saves_w.get('vis'):
        keyframe('cold_restart_coopsaves_btn', 'Saved co-op worlds button after cold restart')
        gu.click('coopsaves')
        time.sleep(0.5)
        st_dd = gu.state()
        opts = dropdown_opts(st_dd)
        if opts:
            print(f'  coopsaves dropdown opened: {[o[1]["text"] for o in opts]}', flush=True)
            keyframe('cold_restart_coopsaves_dd', 'Saved co-op worlds dropdown')
            gu.click(opts[0][0])

        # Wait for the saved co-op world to load into Creature stage
        loaded = wait_for(lambda: mode_name(guest) == 'Creature', 75.0, step=1.0)
        ck(bool(loaded), f'guest loaded saved co-op world into Creature after cold restart (mode={mode_name(guest)})')
        if loaded:
            time.sleep(4.0)
            keyframe('cold_restart_loaded_creature', 'Creature stage loaded from cold restart')
            gc_after = guest.call('coop.creations').get('out', '')
            print('  after cold load guest creations:', gc_after.strip().splitlines()[:4], flush=True)
            m_mnt = re.search(r'slot_cache[^\n]*mounted=(\d+)', gc_after)
            # Check slot_cache mount status if slot_cache dir had files, plus verify 0 missing models
            cache_dir = os.path.join(lane.GUEST_DIR, 'slot_cache')
            has_cache_files = os.path.isdir(cache_dir) and any(
                f.endswith('.package') for _, _, fs in os.walk(cache_dir) for f in fs
            )
            if has_cache_files and m_mnt:
                ck(int(m_mnt.group(1)) >= 1, f'slot_cache mounted on cold restart ({m_mnt.group(0)})')
            ck('missing=0' in gc_after or 'not in this game' not in guest.call('log 80').get('out', ''),
               'zero missing creation models after cold restart load')

            # 5. Return to Galaxy Menu via real Pause Menu clicks (close F9 first so Escape opens Pause Menu)
            guest.call('coop.uistate 0')
            time.sleep(0.5)
            guest.call('key esc')
            time.sleep(1.2)
            if not uifind.shown(guest, 'Exit to Main Menu'):
                guest.call('key esc')
                time.sleep(1.0)
            exited = (
                uifind.press(guest, 'Exit to Main Menu', 'Do you want to save your game?', timeout=10)
                and uifind.press(guest, "Don't Save", 'Are you sure?', timeout=8)
                and uifind.press(guest, "Don't Save", timeout=8)
            )
            if not exited and uifind.shown(guest, "Don't Save"):
                uifind.press(guest, "Don't Save", timeout=6)
            back_gal = wait_for(lambda: mode_name(guest) == 'GalaxyGameEntry', 45.0, step=1.0)
            ck(bool(back_gal), f'guest returned to GalaxyGameEntry (mode={mode_name(guest)})')
            if back_gal:
                time.sleep(1.5)
                guest.call('coop.uistate 1')
                time.sleep(0.5)
                st_g = gu.state()
                if (st_g.get('coopsaves') or {}).get('vis'):
                    gu.click('coopsaves')
                    time.sleep(0.4)
                    opts2 = dropdown_opts(gu.state())
                    g0_opt = next((nm for nm, ow in opts2 if 'Game0' in ow['text'] or 'own galaxy' in ow['text'].lower() or 'своя галактика' in ow['text'].lower()), None)
                    print(f'  return-to-Game0 options: {[o[1]["text"] for o in opts2]} -> pick={g0_opt}', flush=True)
                    ck(g0_opt is not None, f'Return-to-Game0 option offered while in co-op slot ({[o[1]["text"] for o in opts2]})')
                    if g0_opt:
                        gu.click(g0_opt)
                        time.sleep(1.5)
                        st_ret = gu.state()
                        saves_after = (st_ret.get('coopsaves') or {}).get('text', '')
                        ck('Game0' not in saves_after, f'guest returned cleanly to Game0 (coopsaves={saves_after!r})')
                guest.call('coop.uistate 0')

    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
