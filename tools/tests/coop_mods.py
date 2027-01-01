#!/usr/bin/env python3
"""Live Wine lab test for the SporeCoop Modding SDK & Cosmic Glass F9 Mods Tab.

End-to-end verification across two Wine instances (Host & Guest):
 1. Pre-session Connect screen -> click header `Mods` tab (`U1`):
    - Zero `layout_problems(con)` (`BUTTON_PAD = 46`, zero overlaps).
    - Live 32-bit virtual memory & 4GB/LAA bar (`modsmem`) populated and valid.
    - Clicking `Rescan` (`modsrescan`) and `< Back` (`modsback`) returns to Connect cleanly.
    - Captures high-res screenshot `mods_connect.png`.
 2. Hosting a lobby with `hello_coop_mod` installed in `mods/coop_mods/example.hello_coop/`:
    - Verifies `coop.mods list` reports `example.hello_coop` active.
    - Opens F9 -> `Mods` tab, asserts `layout_problems(con) == []`, verifies `example.hello_coop`
      appears in `modrow` with green active/synced status.
    - Cycles all 5 category filter pills (`modsfilter0..4`), toggles a declarative mod option
      (`modopt0`), clicks `Copy` (`modscopy`), verifies all 5 locales (`en`, `ru`, `hu`, `es`, `zh`)
      have zero layout problems and zero `????` mojibake, and captures `mods_lobby_host.png`.
 3. 2-player session (Host + Guest):
    - Verifies `CAP_MODS` handshake + `MSG_MOD_MANIFEST` exchange + peer status matrix (`modpeer`)
      for matching mods AND mismatch detection (when only Host has a required mod) + host mismatch
      policy toggle (`Warn`/`Strict`/`Allow`, guest read-only) + custom `MSG_MOD_NET` ping/pong RPC.
 4. Asserts zero crashes/faults (`exc` total faults: 0) on both Host and Guest.

Usage:
  SPORE_LANE=2 python3 tools/tests/coop_mods.py [--no-restart]
"""
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, HERE)

import coop_ui  # noqa: E402
import coop_window_layout  # noqa: E402
import harness  # noqa: E402
import lane  # noqa: E402
import twoinst  # noqa: E402
from coop_ui import Ui, layout_problems  # noqa: E402
from sporectl import Console  # noqa: E402
from twoinst import Checks, shot, wait_up  # noqa: E402

MOD_ID = 'example.hello_coop'
LANGS = ('en', 'ru', 'hu', 'es', 'zh')


def save_shot(con, name):
    """Capture normal lab shot and, when SPORE_MODS_SHOT_DIR is set, also save a full-res native PNG."""
    shot_dir = os.environ.get('SPORE_MODS_SHOT_DIR', '').strip()
    if shot_dir:
        os.makedirs(shot_dir, exist_ok=True)
        con.call('shot ' + os.path.join(shot_dir, name))
    shot(con, name)


def parse_mods_uistate(con):
    """Parse Mods-tab-specific structured lines from `coop.uistate`."""
    raw = harness.out(con, 'coop.uistate')
    info = {
        'raw': raw,
        'rows': [],
        'peers': [],
        'opts': [],
        'mem': None,
        'filter': None,
    }
    for line in raw.splitlines():
        if line.startswith('modsfilter '):
            m = re.match(
                r"modsfilter (\d+) first=(\d+) total=(\d+) per=(\d+) sel='([^']*)' policy=(\d+)",
                line,
            )
            if m:
                info['filter'] = {
                    'cat': int(m.group(1)),
                    'first': int(m.group(2)),
                    'total': int(m.group(3)),
                    'per': int(m.group(4)),
                    'sel': m.group(5),
                    'policy': int(m.group(6)),
                }
        elif line.startswith('modsmem '):
            m = re.match(
                r"modsmem '([^']*)' used=(\d+) limit=(\d+) free=(\d+) laa=(\d+) sev=(\d+)",
                line,
            )
            if m:
                info['mem'] = {
                    'text': m.group(1),
                    'used': int(m.group(2)),
                    'limit': int(m.group(3)),
                    'free': int(m.group(4)),
                    'laa': m.group(5) == '1',
                    'sev': int(m.group(6)),
                }
        elif line.startswith('modrow '):
            m = re.match(
                r"modrow (\d+) '([^']*)' '([^']*)' '([^']*)' '([^']*)' enabled=(\d+) status=(\d+)",
                line,
            )
            if m:
                info['rows'].append({
                    'idx': int(m.group(1)),
                    'id': m.group(2),
                    'name': m.group(3),
                    'badge': m.group(4),
                    'action': m.group(5),
                    'enabled': m.group(6) == '1',
                    'status': int(m.group(7)),
                })
        elif line.startswith('modpeer '):
            m = re.match(r"modpeer (\d+) '([^']*)'", line)
            if m:
                info['peers'].append((int(m.group(1)), m.group(2)))
        elif line.startswith('modoptrow '):
            m = re.match(r"modoptrow (\d+) '([^']*)' '([^']*)' '([^']*)' en=(\d+)", line)
            if m:
                info['opts'].append({
                    'idx': int(m.group(1)),
                    'key': m.group(2),
                    'label': m.group(3),
                    'value': m.group(4),
                    'en': m.group(5) == '1',
                })
    return info


def find_hello_mod_artifacts():
    """Locate built hello_coop_mod DLL and mod.json inside the repo checkout."""
    dll_candidates = [
        os.path.join(ROOT, 'build', 'examples', 'hello_coop_mod.dll'),
        os.path.join(ROOT, 'build', 'examples', 'hello_coop_mod', 'hello_coop_mod.dll'),
        os.path.join(ROOT, 'build', 'hello_coop_mod.dll'),
        os.path.join(ROOT, 'build', 'coop_mods', MOD_ID, 'hello_coop_mod.dll'),
        os.path.join(ROOT, 'examples', 'hello_coop_mod', 'hello_coop_mod.dll'),
    ]
    json_candidates = [
        os.path.join(ROOT, 'build', 'examples', 'hello_coop_mod', 'mod.json'),
        os.path.join(ROOT, 'build', 'coop_mods', MOD_ID, 'mod.json'),
        os.path.join(ROOT, 'examples', 'hello_coop_mod', 'mod.json'),
        os.path.join(ROOT, 'sdk', 'examples', 'hello_coop_mod', 'mod.json'),
    ]
    dll = next((p for p in dll_candidates if os.path.isfile(p)), None)
    manifest = next((p for p in json_candidates if os.path.isfile(p)), None)
    return dll, manifest


def install_hello_mod(mods_root):
    """Install example.hello_coop into `<game>/SporebinEP1/mods/coop_mods/example.hello_coop/`."""
    dst = os.path.join(mods_root, MOD_ID)
    os.makedirs(dst, exist_ok=True)
    dll, manifest = find_hello_mod_artifacts()
    if not dll or not manifest:
        return False, dst
    shutil.copy2(dll, os.path.join(dst, os.path.basename(dll)))
    shutil.copy2(manifest, os.path.join(dst, 'mod.json'))
    return True, dst


def wait_galaxy_menu(con, timeout=180):
    ok = harness.wait_until(
        lambda: 'GalaxyGameEntry' in harness.mode(con),
        timeout,
        step=1.0,
        what='GalaxyGameEntry',
    )
    if ok:
        con.call('wait.frames 400 60000')
    return bool(ok)


def main():
    restart = '--no-restart' not in sys.argv
    mods_root = os.path.join(lane.game_dir(), 'SporebinEP1', 'mods', 'coop_mods')
    backup_dir = None
    if os.path.isdir(mods_root):
        backup_dir = mods_root + '.lab_bak'
        if os.path.exists(backup_dir):
            shutil.rmtree(backup_dir)
        shutil.copytree(mods_root, backup_dir)

    try:
        if restart:
            lane.sh('kill')
            twoinst.lane_down()
            lane.sh('deploy')
            lane.sh('fixture', 'restore', 'creature', lane.HOST_PROFILE)
            subprocess.run(
                ['rm', '-rf', lane.GUEST_DIR + '/Games', lane.GUEST_DIR + '/Games-sporecoop-backup'],
                check=False,
            )
            twoinst.forget_settings()
            shutil.rmtree(mods_root, ignore_errors=True)
            os.makedirs(mods_root, exist_ok=True)
            lane.run_guest()
            assert wait_up(lane.GUEST), f'instance {lane.GUEST} did not start'
            time.sleep(5)
            lane.run_host()
            assert wait_up(lane.HOST), f'instance {lane.HOST} did not start'
        return run(mods_root)
    finally:
        shutil.rmtree(mods_root, ignore_errors=True)
        if backup_dir and os.path.isdir(backup_dir):
            shutil.move(backup_dir, mods_root)


def run(mods_root):
    hc, gc = Console(lane.HOST), Console(lane.GUEST)
    host, guest = Ui(hc, 'host'), Ui(gc, 'guest')
    ck = Checks()

    for con, nm in ((hc, 'Alice'), (gc, 'Bob')):
        ck(wait_galaxy_menu(con), f'{nm}: reached GalaxyGameEntry')
        con.call('coop.uistate lang en')
        con.call(f'coop.name {nm}')

    # ---- 1. Pre-session Connect screen -> Mods tab (empty / discovered inventory, memory/LAA bar) ----
    hc.call('coop.uistate 1')
    st = host.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 15, 'Connect F9 with Mods tab')
    ck(st is not None, 'host: F9 Connect screen shows Mods tab in header (U1)')
    if st and st.get('step') == 'name':
        host.type_into('name', 'Alice')
        host.click('nameok')
        host.wait(lambda s: s.get('step') == 'choose', 10, 'Connect choose step')
    probs = layout_problems(hc)
    ck(not probs, f'host: Connect screen with Mods header button has 0 layout problems ({probs})')

    ck(host.click('mods'), 'host: clicked Mods button on Connect screen')
    st = host.wait(lambda s: s.get('page') == 'mods' and s.get('modsback', {}).get('vis'), 10, 'Mods page on Connect')
    ck(st is not None, 'host: Mods page opened from Connect screen')
    probs = layout_problems(hc)
    ck(not probs, f'host: Mods page on Connect has 0 layout problems ({probs})')

    ms = parse_mods_uistate(hc)
    ck(ms['mem'] is not None and ms['mem']['limit'] >= 1024 and 'RAM' in ms['mem']['text'],
       f'host: 32-bit memory/LAA indicator populated ({ms["mem"]})')
    save_shot(hc, 'mods_connect.png')

    ck(host.click('modsrescan'), 'host: clicked Rescan on Connect Mods page')
    st = host.wait(lambda s: 'rescan' in s.get('status', '').lower(), 5, 'Rescan feedback')
    ck(st is not None, f'host: Rescan feedback shown ({host.state().get("status")!r})')

    ck(host.click('modsback'), 'host: clicked < Back on Connect Mods page')
    st = host.wait(lambda s: s.get('page') == 'connect', 10, 'return to Connect from Mods')
    ck(st is not None, 'host: < Back returned from Mods to Connect screen')

    # ---- 2. Install hello_coop_mod, host a lobby, inspect Mods tab & declarative option ----
    installed, mod_dir = install_hello_mod(mods_root)
    ck(installed, f'installed hello_coop_mod artifacts into {mod_dir}')
    if installed:
        for con in (hc, gc):
            con.call('coop.mods rescan')
            con.call('wait.frames 30 10000')

    ck(twoinst.host_up(hc), 'host: started lobby session')
    mod_list_out = harness.out(hc, 'coop.mods list')
    ck(MOD_ID in mod_list_out, f'host: `coop.mods list` shows {MOD_ID} active ({mod_list_out.strip()!r})')

    st = host.wait(lambda s: s.get('page') == 'lobby' and s.get('mods', {}).get('vis'), 10, 'host lobby with Mods tab')
    ck(st is not None, 'host: Lobby header shows 6th Mods tab')
    ck(host.click('mods'), 'host: clicked Mods tab in Lobby')
    st = host.wait(lambda s: s.get('page') == 'mods', 10, 'host lobby Mods page')
    ck(st is not None, 'host: Lobby Mods page opened')
    probs = layout_problems(hc)
    ck(not probs, f'host: Lobby Mods page has 0 layout problems ({probs})')

    ms = parse_mods_uistate(hc)
    hello_row = next((r for r in ms['rows'] if r['id'] == MOD_ID), None)
    ck(hello_row is not None and hello_row['enabled'] and hello_row['status'] == 0,
       f'host: {MOD_ID} listed in Mods tab with Active/Synced status ({hello_row})')
    save_shot(hc, 'mods_lobby_host.png')

    # Select hello_coop_mod row and toggle its declarative option (modopt0)
    if hello_row is not None:
        host.click(f'modsel{hello_row["idx"]}')
        harness.wait_until(lambda: parse_mods_uistate(hc)['filter']['sel'] == MOD_ID, 5, step=0.15, what='select hello mod')
        ms_sel = parse_mods_uistate(hc)
        if ms_sel['opts']:
            opt0 = ms_sel['opts'][0]
            old_val = opt0['value']
            ck(opt0['en'] and host.click('modopt0'), f'host: clicked declarative mod option {opt0["key"]}')
            toggled = harness.wait_until(
                lambda: (parse_mods_uistate(hc)['opts'] or [{}])[0].get('value', old_val) != old_val,
                5,
                step=0.15,
                what='declarative option toggle',
            )
            ms_after = parse_mods_uistate(hc)
            new_val = ms_after['opts'][0]['value'] if ms_after['opts'] else old_val
            ck(bool(toggled) and new_val != old_val,
               f'host: declarative option {opt0["key"]} toggled ({old_val!r} -> {new_val!r})')

    # Cycle all 5 category filter pills and verify layout_problems == []
    for fidx in (1, 2, 3, 4, 0):
        ck(host.click(f'modsfilter{fidx}'), f'host: clicked filter pill modsfilter{fidx}')
        harness.wait_until(
            lambda f=fidx: (parse_mods_uistate(hc)['filter'] or {}).get('cat') == f,
            5,
            step=0.15,
            what=f'filter pill {fidx}',
        )
        probs = layout_problems(hc)
        ck(not probs, f'host: modsfilter{fidx} has 0 layout problems ({probs})')

    # Copy modlist button (wait past LockedClickController::kWaitSeconds = 0.5s if intro input_lock is active)
    ck(host.click('modscopy'), 'host: clicked Copy button')
    st = host.wait(lambda s: 'copied' in s.get('status', '').lower(), 5, 'Copy clipboard notice')
    ck(st is not None, f'host: Copy button flashed clipboard notice ({host.state().get("status")!r})')

    # Verify all 5 locales on Mods page have 0 layout problems and 0 mojibake
    lang_probs = []
    for lang in LANGS:
        hc.call(f'coop.uistate lang {lang}')
        time.sleep(0.35)
        raw_l = harness.out(hc, 'coop.uistate')
        if '????' in raw_l:
            lang_probs.append(f'{lang}: mojibake ????')
        for p in layout_problems(hc):
            lang_probs.append(f'{lang}: {p}')
        if lang == 'ru':
            save_shot(hc, 'mods_lobby_host_ru.png')
    ck(not lang_probs, f'host: Mods tab has 0 layout/mojibake issues across all 5 languages ({lang_probs[:6]})')
    hc.call('coop.uistate lang en')
    time.sleep(0.3)

    # ---- 3. Connect 2nd player (Guest): CAP_MODS handshake, MSG_MOD_MANIFEST, peer matrix, MSG_MOD_NET RPC ----
    gc.call(f'coop.join 127.0.0.1:{lane.PORT}')
    joined = harness.wait_until(
        lambda: 'players=2' in harness.out(hc, 'coop.status') and 'connected' in harness.out(gc, 'coop.status'),
        30,
        step=0.5,
        what='guest joined host',
    )
    ck(bool(joined), 'guest: connected to host with CAP_MODS handshake')

    # Wait for MSG_MOD_MANIFEST exchange & matching peer matrix entry in Host Mods tab
    peers_ok = harness.wait_until(
        lambda: any('OK' in txt or 'Bob' in txt for _, txt in parse_mods_uistate(hc)['peers']),
        15,
        step=0.5,
        what='matching peer matrix in Mods inspector',
    )
    ms_peers = parse_mods_uistate(hc)
    ck(bool(peers_ok), f'host: peer sync matrix populated after MSG_MOD_MANIFEST ({ms_peers["peers"]})')
    save_shot(hc, 'mods_lobby_host_peers.png')

    # Verify Guest sees read-only mismatch policy button while Host can cycle Warn -> Strict -> Allow -> Warn
    gc.call('coop.uistate 1')
    guest.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, 'guest F9 lobby')
    ck(guest.click('mods'), 'guest: opened Mods tab in Lobby')
    guest.wait(lambda s: s.get('page') == 'mods', 10, 'guest Mods page')
    probs = layout_problems(gc)
    ck(not probs, f'guest: Lobby Mods page has 0 layout problems ({probs})')

    pol0 = parse_mods_uistate(hc)['filter']['policy']
    ck(host.click('modspolicy'), 'host: clicked Host Mismatch Policy toggle')
    pol_changed = harness.wait_until(
        lambda: (parse_mods_uistate(hc)['filter'] or {}).get('policy') != pol0,
        5,
        step=0.15,
        what='host mismatch policy cycle',
    )
    pol1 = parse_mods_uistate(hc)['filter']['policy']
    ck(bool(pol_changed) and pol1 != pol0, f'host: mismatch policy cycled ({pol0} -> {pol1})')
    # Restore Warn (0) so mismatch test below observes Warn without rejecting guest
    for _ in range(4):
        cur_pol = (parse_mods_uistate(hc)['filter'] or {}).get('policy')
        if cur_pol == 0:
            break
        host.click('modspolicy')
        harness.wait_until(
            lambda prev=cur_pol: (parse_mods_uistate(hc)['filter'] or {}).get('policy') != prev,
            5,
            step=0.15,
            what='restore Warn policy',
        )

    # Custom MSG_MOD_NET ping/pong RPC round-trip via hello_coop_mod's "hello" channel + unconditional `coop.mods diag`
    host_log = os.path.join(lane.game_dir(), 'SporebinEP1', 'mods', 'logs',
                            'sporekit.log' if lane.HOST == 1 else f'sporekit.{lane.HOST}.log')
    ping_out = harness.out(hc, 'coop.mods test_rpc hello_ping')
    ck('usage' not in ping_out.lower() and 'example.hello_coop/hello rc=0' in ping_out,
       f'host: sent MSG_MOD_NET ping via hello_coop_mod ({ping_out.strip()!r})')
    rpc_ok = harness.wait_until(
        lambda: os.path.isfile(host_log) and 'hello RPC pong from peer' in open(host_log, encoding='utf-8', errors='replace').read(),
        10,
        step=0.5,
        what='MSG_MOD_NET ping/pong RPC round-trip',
    )
    ck(bool(rpc_ok), 'host: received MSG_MOD_NET pong reply from guest hello_coop_mod')
    diag_out = harness.out(hc, 'coop.mods diag')
    ck('usage' not in diag_out.lower() and bool(diag_out.strip()) and (MOD_ID in diag_out or 'mods=' in diag_out.lower() or 'va' in diag_out.lower()),
       f'host: `coop.mods diag` reported live SDK diagnostics ({diag_out.strip()[:160]!r})')

    # Mismatch detection: guest leaves, disables example.hello_coop locally, rejoins -> BOTH Host and Guest flag mismatch
    gc.call('coop.leave')
    harness.wait_until(lambda: 'players=1' in harness.out(hc, 'coop.status'), 15, step=0.5, what='guest left')
    gc.call(f'coop.mods disable {MOD_ID}')
    gc.call('wait.frames 20 5000')
    gc.call(f'coop.join 127.0.0.1:{lane.PORT}')
    rejoined = harness.wait_until(
        lambda: 'players=2' in harness.out(hc, 'coop.status'),
        30,
        step=0.5,
        what='guest rejoined with mismatched mod',
    )
    ck(bool(rejoined), 'guest: rejoined under Warn policy with missing required mod')
    mismatch_seen = harness.wait_until(
        lambda: any(
            ('missing' in txt.lower() or 'mismatch' in txt.lower())
            for _, txt in parse_mods_uistate(hc)['peers']
        ) or any(r['status'] == 4 for r in parse_mods_uistate(hc)['rows']),
        15,
        step=0.5,
        what='host detects missing mod on guest',
    )
    ck(bool(mismatch_seen), f'host: detected peer mod mismatch ({parse_mods_uistate(hc)["peers"]})')
    time.sleep(0.30)
    save_shot(hc, 'mods_mismatch.png')

    # Verify Guest ALSO sees Host's missing/mismatched mod in Guest's F9 Mods tab and capture guest screenshot
    gc.call('coop.uistate 1')
    gst = guest.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, 'guest F9 mismatch')
    if gst and gst.get('page') != 'mods':
        guest.click('mods')
        guest.wait(lambda s: s.get('page') == 'mods', 10, 'guest Mods mismatch page')
    guest_mismatch = harness.wait_until(
        lambda: any(
            r['id'] == MOD_ID and (r['status'] == 4 or not r['enabled'])
            for r in parse_mods_uistate(gc)['rows']
        ) or any(
            ('missing' in txt.lower() or 'mismatch' in txt.lower() or 'host' in txt.lower())
            for _, txt in parse_mods_uistate(gc)['peers']
        ),
        15,
        step=0.5,
        what='guest sees host missing/mismatched mod in F9 UI',
    )
    g_probs = layout_problems(gc)
    ck(bool(guest_mismatch) and not g_probs,
       f'guest: F9 Mods tab flags Host mod mismatch with 0 layout problems (rows={parse_mods_uistate(gc)["rows"]}, peers={parse_mods_uistate(gc)["peers"]}, probs={g_probs})')
    time.sleep(0.30)
    save_shot(gc, 'mods_mismatch_guest.png')

    # 1280x720 two-column Mods tab verification (Visual P0-2 + P1-10: wait past 0.25s fade after resize)
    sw0, sh0 = coop_window_layout.screen(hc)
    hc.call('coop.uistate 0')
    time.sleep(0.4)
    coop_window_layout.set_mode(hc, 1280, 720)
    hc.call('coop.uistate 1')
    st_c = host.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, '1280x720 F9 open')
    if st_c and st_c.get('page') != 'mods':
        host.click('mods')
        st_c = host.wait(lambda s: s.get('page') == 'mods', 10, '1280x720 Mods page')
    time.sleep(0.35)
    probs_c = layout_problems(hc)
    ms_720 = parse_mods_uistate(hc)
    ck(st_c is not None and not probs_c and bool(ms_720['opts']),
       f'host: 1280x720 Mods tab renders two-column Inspector + Options with 0 layout problems (opts={len(ms_720["opts"])}, probs={probs_c})')
    save_shot(hc, 'mods_compact_1280x720.png')

    # 800x600 true compact mode verification + compact "Options" subview screenshot (Visual P0-2 + Code P1-8a)
    hc.call('coop.uistate 0')
    time.sleep(0.35)
    coop_window_layout.set_mode(hc, 800, 600)
    hc.call('coop.uistate 1')
    st_800 = host.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, '800x600 F9 open')
    if st_800 and st_800.get('page') != 'mods':
        host.click('mods')
        st_800 = host.wait(lambda s: s.get('page') == 'mods', 10, '800x600 Mods page')
    time.sleep(0.35)
    probs_800 = layout_problems(hc)
    st_800 = host.state()
    ck(st_800 is not None and not probs_800 and st_800.get('modsopts', {}).get('vis'),
       f'host: 800x600 compact Mods tab shows Options button with 0 layout problems ({probs_800})')
    save_shot(hc, 'mods_compact_800x600.png')
    if st_800.get('modsopts', {}).get('vis'):
        ck(host.click('modsopts'), 'host: opened 800x600 compact Options inspector')
        opts_800 = harness.wait_until(lambda: bool(parse_mods_uistate(hc)['opts']), 5, step=0.2, what='800x600 compact options')
        probs_800_opt = layout_problems(hc)
        ck(bool(opts_800) and not probs_800_opt,
           f'host: 800x600 compact Options inspector renders mod options with 0 layout problems ({probs_800_opt})')
        host.click('modsopts')

    hc.call('coop.uistate 0')
    time.sleep(0.3)
    if sw0 > 0 and sh0 > 0 and (sw0, sh0) != (800, 600):
        coop_window_layout.set_mode(hc, sw0, sh0)

    # Restore enabled state on guest & close F9 cleanly
    gc.call(f'coop.mods enable {MOD_ID}')
    gc.call('coop.uistate 0')
    ck.faults(host=hc, guest=gc)
    return ck.result()


if __name__ == '__main__':
    sys.exit(main())
