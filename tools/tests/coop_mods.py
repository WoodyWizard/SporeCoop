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
import json
import os
import re
import shutil
import struct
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
COMPATHUB_ID = 'sporecoop.compathub'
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


def find_compathub_artifacts():
    """Locate built sporecoop.compathub DLL and mod.json inside the repo checkout."""
    dll_candidates = [
        os.path.join(ROOT, 'build', 'coop_mods', COMPATHUB_ID, 'compathub.dll'),
        os.path.join(ROOT, 'build', 'compathub.dll'),
    ]
    json_candidates = [
        os.path.join(ROOT, 'build', 'coop_mods', COMPATHUB_ID, 'mod.json'),
        os.path.join(ROOT, 'mods', 'compathub', 'mod.json'),
    ]
    dll = next((p for p in dll_candidates if os.path.isfile(p)), None)
    manifest = next((p for p in json_candidates if os.path.isfile(p)), None)
    return dll, manifest


def install_compathub_mod(mods_root):
    """Install sporecoop.compathub into `<game>/SporebinEP1/mods/coop_mods/sporecoop.compathub/`."""
    dst = os.path.join(mods_root, COMPATHUB_ID)
    os.makedirs(dst, exist_ok=True)
    dll, manifest = find_compathub_artifacts()
    if not dll or not manifest:
        return False, dst
    shutil.copy2(dll, os.path.join(dst, 'compathub.dll'))
    shutil.copy2(manifest, os.path.join(dst, 'mod.json'))
    return True, dst


def build_synthetic_dds_bytes(payload_size=4096):
    """Build a valid 4+ KiB DDS-headered texture blob (128-byte DDS header + deterministic pixels)."""
    hdr = bytearray(128)
    hdr[0:4] = b'DDS '
    struct.pack_into('<IIIIIII', hdr, 4, 124, 0x00001007, 32, 32, 32 * 4, 0, 1)
    struct.pack_into('<II', hdr, 76, 32, 0x00000041)  # DDS_PIXELFORMAT size & RGBA flags
    struct.pack_into('<IIIII', hdr, 88, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    struct.pack_into('<I', hdr, 108, 0x00001000)      # DDSCAPS_TEXTURE
    pixels = bytes(((i * 37 + 13) & 0xFF) for i in range(payload_size))
    return bytes(hdr) + pixels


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
    ini_path = os.path.join(lane.game_dir(), 'SporebinEP1', 'mods', 'coop.ini')
    ini_backup = open(ini_path, 'rb').read() if os.path.isfile(ini_path) else None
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
        try:
            shutil.rmtree(mods_root, ignore_errors=True)
            if backup_dir and os.path.isdir(backup_dir):
                shutil.move(backup_dir, mods_root)
        finally:
            if ini_backup is not None:
                with open(ini_path, 'wb') as f:
                    f.write(ini_backup)
            elif os.path.exists(ini_path):
                try:
                    os.remove(ini_path)
                except OSError:
                    pass


def run(mods_root):
    hc, gc = Console(lane.HOST), Console(lane.GUEST)
    host, guest = Ui(hc, 'host'), Ui(gc, 'guest')
    ck = Checks()

    for con, nm in ((hc, 'Alice'), (gc, 'Bob')):
        ck(wait_galaxy_menu(con), f'{nm}: reached GalaxyGameEntry')
        con.call('coop.uistate lang en')
        con.call(f'coop.name {nm}')

    def click_and_wait(ui, btn, pred, what, timeout=5.0):
        # BUG-1385: GGE_intro starts ~15.85 s after GalaxyGameEntry loads; a click whose WM_LBUTTONDOWN
        # lands just before input_lock=1 and WM_LBUTTONUP lands just after is dropped by UTFWin while
        # LockedClickController only arms on WM_LBUTTONDOWN under input_lock>0. Retry once if no
        # locked-click fallback is pending after 1.8 s (> 3x kWaitSeconds=0.5 s).
        if not ui.click(btn):
            return False
        if harness.wait_until(pred, 1.8, step=0.15, what=what):
            return True
        if ui.state().get('locked_pending', '0') == '0':
            if not ui.click(btn):
                return False
        return bool(harness.wait_until(pred, timeout, step=0.15, what=what))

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
    ck(ms['mem'] is not None and ms['mem']['limit'] >= 1024 and ('VA' in ms['mem']['text'] or 'RAM' in ms['mem']['text']),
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

    st = host.wait(
        lambda s: s.get('page') == 'lobby' and s.get('mods', {}).get('vis') and s.get('settings', {}).get('vis'),
        10,
        'host lobby with Mods tab',
    )
    ck(st is not None, 'host: Lobby header shows 6th Mods tab')
    ok_lm = click_and_wait(host, 'mods', lambda: host.state().get('page') == 'mods', 'host lobby Mods page', timeout=10.0)
    ck(ok_lm, 'host: Lobby Mods page opened')
    probs = layout_problems(hc)
    ck(not probs, f'host: Lobby Mods page has 0 layout problems ({probs})')

    ms = parse_mods_uistate(hc)
    hello_row = next((r for r in ms['rows'] if r['id'] == MOD_ID), None)
    ck(hello_row is not None and hello_row['enabled'] and hello_row['status'] == 0,
       f'host: {MOD_ID} listed in Mods tab with Active/Synced status ({hello_row})')
    save_shot(hc, 'mods_lobby_host.png')

    # Select hello_coop_mod row (only click if not already selected so a pending locked-click cannot eat modopt0)
    if hello_row is not None:
        if (ms['filter'] or {}).get('sel') != MOD_ID:
            click_and_wait(
                host,
                f'modsel{hello_row["idx"]}',
                lambda: (parse_mods_uistate(hc)['filter'] or {}).get('sel') == MOD_ID,
                'select hello mod',
            )
        ms_sel = parse_mods_uistate(hc)
        if ms_sel['opts']:
            opt0 = ms_sel['opts'][0]
            old_val = opt0['value']
            toggled = opt0['en'] and click_and_wait(
                host,
                'modopt0',
                lambda: (parse_mods_uistate(hc)['opts'] or [{}])[0].get('value', old_val) != old_val,
                'declarative option toggle',
            )
            ck(opt0['en'], f'host: declarative mod option {opt0["key"]} is editable')
            ms_after = parse_mods_uistate(hc)
            new_val = ms_after['opts'][0]['value'] if ms_after['opts'] else old_val
            ck(bool(toggled) and new_val != old_val,
               f'host: declarative option {opt0["key"]} toggled ({old_val!r} -> {new_val!r})')

    # Cycle all 5 category filter pills and verify layout_problems == []
    for fidx in (1, 2, 3, 4, 0):
        ok_f = click_and_wait(
            host,
            f'modsfilter{fidx}',
            lambda f=fidx: (parse_mods_uistate(hc)['filter'] or {}).get('cat') == f,
            f'filter pill {fidx}',
        )
        ck(ok_f, f'host: filter pill modsfilter{fidx} activated')
        probs = layout_problems(hc)
        ck(not probs, f'host: modsfilter{fidx} has 0 layout problems ({probs})')

    # Copy modlist button (wait past LockedClickController::kWaitSeconds = 0.5s if intro input_lock is active)
    copied_ok = click_and_wait(
        host,
        'modscopy',
        lambda: 'copied' in host.state().get('status', '').lower(),
        'Copy clipboard notice',
    )
    ck(copied_ok, f'host: Copy button flashed clipboard notice ({host.state().get("status")!r})')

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
    ck(click_and_wait(guest, 'mods', lambda: guest.state().get('page') == 'mods', 'guest Mods page', timeout=10.0),
       'guest: opened Mods tab in Lobby')
    probs = layout_problems(gc)
    ck(not probs, f'guest: Lobby Mods page has 0 layout problems ({probs})')

    pol0 = parse_mods_uistate(hc)['filter']['policy']
    pol_changed = click_and_wait(
        host,
        'modspolicy',
        lambda: (parse_mods_uistate(hc)['filter'] or {}).get('policy') != pol0,
        'host mismatch policy cycle',
    )
    pol1 = parse_mods_uistate(hc)['filter']['policy']
    ck(bool(pol_changed) and pol1 != pol0, f'host: mismatch policy cycled ({pol0} -> {pol1})')
    # Restore Warn (0) so mismatch test below observes Warn without rejecting guest
    for _ in range(4):
        cur_pol = (parse_mods_uistate(hc)['filter'] or {}).get('policy')
        if cur_pol == 0:
            break
        click_and_wait(
            host,
            'modspolicy',
            lambda prev=cur_pol: (parse_mods_uistate(hc)['filter'] or {}).get('policy') != prev,
            'restore Warn policy',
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

    # ---- 3b. SDK v1.1 live Host<->Guest replication (MSG_MOD_BLOB, World Objects, Sidecars, Puppet Ext) ----
    if os.path.isfile(host_log):
        log_txt = open(host_log, encoding='utf-8', errors='replace').read()
        ck('hello_coop_mod v1.1 probe ok (blob=1 wfile=1 wobj=1 sidecar=1 pext=1 overlay=0)' in log_txt,
           'host: hello_coop_mod v1.1 startup probe succeeded')

    # 3b-1: Multi-chunk content-addressed blob transfer (80 KiB = 3 chunks over MSG_MOD_BLOB)
    blob_salt = int(time.time()) & 0xFFFF
    pub_out = harness.out(hc, f'coop.mods v11 blob_pub 80000 {blob_salt}')
    m_blob = re.search(r'rc=0\s+hash=([0-9a-fA-F]{16})\s+size=80000', pub_out)
    ck(m_blob is not None, f'host: v1.1 blob_pub 80 KiB succeeded ({pub_out.strip()!r})')
    blob_hash = m_blob.group(1) if m_blob else ''
    if blob_hash:
        req_out = harness.out(gc, f'coop.mods v11 blob_req 0 {blob_hash}')
        ck('rc=0' in req_out, f'guest: v1.1 blob_req sent to host ({req_out.strip()!r})')
        blob_done = harness.wait_until(
            lambda: 'has=1 size=80000 cb_status=0' in harness.out(gc, f'coop.mods v11 blob_status {blob_hash}'),
            20,
            step=0.3,
            what='v1.1 80 KiB MSG_MOD_BLOB Host->Guest transfer',
        )
        bst = harness.out(gc, f'coop.mods v11 blob_status {blob_hash}').strip()
        ck(bool(blob_done), f'guest: received & verified 80 KiB blob over MSG_MOD_BLOB ({bst!r})')

    # 3b-2: Custom replicated world objects (Host upsert -> Guest, Guest upsert -> Host, and removal sync)
    wu_h = harness.out(hc, 'coop.mods v11 wobj_upsert 5001 42 1.75 host_prop')
    ck('rc=0' in wu_h, f'host: v1.1 world_obj_upsert 5001 ({wu_h.strip()!r})')
    wobj_g_seen = harness.wait_until(
        lambda: 'rc=0 owner=0 planet=42 scale=1.75 custom=host_prop' in harness.out(gc, 'coop.mods v11 wobj_get 5001'),
        15,
        step=0.3,
        what='v1.1 world object 5001 Host->Guest sync',
    )
    ck(bool(wobj_g_seen), f'guest: received replicated world object 5001 ({harness.out(gc, "coop.mods v11 wobj_get 5001").strip()!r})')

    wu_g = harness.out(gc, 'coop.mods v11 wobj_upsert 5002 42 2.25 guest_prop')
    ck('rc=0' in wu_g, f'guest: v1.1 world_obj_upsert 5002 ({wu_g.strip()!r})')
    wobj_h_seen = harness.wait_until(
        lambda: 'rc=0 owner=1 planet=42 scale=2.25 custom=guest_prop' in harness.out(hc, 'coop.mods v11 wobj_get 5002'),
        15,
        step=0.3,
        what='v1.1 world object 5002 Guest->Host sync',
    )
    ck(bool(wobj_h_seen), f'host: received Guest world object 5002 with authoritative owner=1 ({harness.out(hc, "coop.mods v11 wobj_get 5002").strip()!r})')

    # Authority rejection: Guest attempting to remove Host-owned 5001 MUST fail with SC_ERR_PERMISSION (-5)
    rm_denied = harness.out(gc, 'coop.mods v11 wobj_remove 5001')
    ck('rc=-5' in rm_denied, f'guest: v11 world_obj_remove on Host-owned 5001 denied ({rm_denied.strip()!r})')
    ck('rc=0 owner=0 planet=42 scale=1.75 custom=host_prop' in harness.out(hc, 'coop.mods v11 wobj_get 5001'),
       'host: world object 5001 stays intact and Host-owned after denied Guest removal')

    hc.call('coop.mods v11 wobj_remove 5001')
    gc.call('coop.mods v11 wobj_remove 5002')
    wobj_rm_ok = harness.wait_until(
        lambda: ('rc=-2' in harness.out(gc, 'coop.mods v11 wobj_get 5001') and
                 'rc=-2' in harness.out(hc, 'coop.mods v11 wobj_get 5002')),
        15,
        step=0.3,
        what='v1.1 world object removal sync',
    )
    ck(bool(wobj_rm_ok), 'host & guest: world_obj_remove replicated cleanly for both objects')

    # 3b-3: Creation sidecar metadata sync (linked to 80 KiB blob hash)
    sc_blob = blob_hash if blob_hash else '0123456789abcdef'
    sc_set_out = harness.out(hc, f'coop.mods v11 sidecar_set 7F550001 40626200 {sc_blob} traits_v11_live')
    ck('rc=0' in sc_set_out, f'host: v1.1 creation_sidecar_set ({sc_set_out.strip()!r})')
    sc_g_seen = harness.wait_until(
        lambda: (f'rc=0 owner=0 blob={sc_blob} meta=traits_v11_live' in
                 harness.out(gc, 'coop.mods v11 sidecar_get 7F550001 40626200')),
        15,
        step=0.3,
        what='v1.1 creation sidecar Host->Guest sync',
    )
    ck(bool(sc_g_seen),
       f'guest: received creation sidecar with blob hash & metadata ({harness.out(gc, "coop.mods v11 sidecar_get 7F550001 40626200").strip()!r})')

    # 3b-4: 20 Hz Puppet extended state bidirectional replication (SYNC_PUPPET_EXT)
    hc.call('coop.mods v11 pext_set 5 1.25 -2.50 3.75')
    gc.call('coop.mods v11 pext_set a -0.50 2.00 4.25')
    pext_ok = harness.wait_until(
        lambda: ('rc=0 valid=1 flags=0x5 f=1.25,-2.50,3.75' in harness.out(gc, 'coop.mods v11 pext_get 0') and
                 'rc=0 valid=1 flags=0xa f=-0.50,2.00,4.25' in harness.out(hc, 'coop.mods v11 pext_get 1')),
        15,
        step=0.3,
        what='v1.1 SYNC_PUPPET_EXT bidirectional 20 Hz sync',
    )
    ck(bool(pext_ok),
       f'host & guest: 20 Hz puppet_ext replicated bidirectionally (guest_sees_host={harness.out(gc, "coop.mods v11 pext_get 0").strip()!r}, host_sees_guest={harness.out(hc, "coop.mods v11 pext_get 1").strip()!r})')
    hc.call('coop.mods v11 pext_set 0 0 0 0')
    gc.call('coop.mods v11 pext_set 0 0 0 0')

    # P0-3 security invariant: disabling a loaded DLL without restarting MUST mark Guest 'Restart req.' (status=3)
    # while continuing to advertise the still-loaded DLL honestly to Host (Bob: OK, no Strict bypass).
    gc.call('coop.leave')
    harness.wait_until(lambda: 'players=1' in harness.out(hc, 'coop.status'), 15, step=0.5, what='guest left')
    gc.call(f'coop.mods disable {MOD_ID}')
    gc.call('wait.frames 20 5000')
    gc.call(f'coop.join 127.0.0.1:{lane.PORT}')
    rejoined = harness.wait_until(
        lambda: 'players=2' in harness.out(hc, 'coop.status'),
        30,
        step=0.5,
        what='guest rejoined with disabled-pending-restart mod',
    )
    ck(bool(rejoined), 'guest: rejoined after disabling loaded mod (pending restart)')
    gc.call('coop.uistate 1')
    gst0 = guest.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, 'guest F9 pending restart')
    if gst0 and gst0.get('page') != 'mods':
        guest.click('mods')
        guest.wait(lambda s: s.get('page') == 'mods', 10, 'guest Mods pending restart page')
    p03_ok = harness.wait_until(
        lambda: any(r['id'] == MOD_ID and r['status'] == 3 and not r['enabled']
                    for r in parse_mods_uistate(gc)['rows'])
        and any('ok' in txt.lower() for _, txt in parse_mods_uistate(hc)['peers']),
        15,
        step=0.5,
        what='P0-3: guest shows Restart req. while Host still sees loaded DLL as OK',
    )
    ck(bool(p03_ok),
       f'P0-3 invariant: guest shows Restart req. (status=3) and Host honestly sees loaded DLL OK '
       f'(guest_rows={parse_mods_uistate(gc)["rows"]}, host_peers={parse_mods_uistate(hc)["peers"]})')
    gc.call(f'coop.mods enable {MOD_ID}')

    # True runtime mismatch detection: host registers a host-only GameplaySync mod via sim_native, guest rejoins
    # under Warn policy -> BOTH Host and Guest flag status=4 mismatch with accurate direction.
    MISMATCH_ID = 'test.host_mismatch'
    gc.call('coop.leave')
    harness.wait_until(lambda: 'players=1' in harness.out(hc, 'coop.status'), 15, step=0.5, what='guest left for mismatch')
    reg_out = harness.out(hc, f'coop.mods sim_native register {MISMATCH_ID} HostMismatchMod')
    ck('rc=0' in reg_out, f'host: registered host-only GameplaySync mismatch mod ({reg_out.strip()!r})')
    gc.call(f'coop.join 127.0.0.1:{lane.PORT}')
    rejoined2 = harness.wait_until(
        lambda: 'players=2' in harness.out(hc, 'coop.status'),
        30,
        step=0.5,
        what='guest rejoined with missing required host mod',
    )
    ck(bool(rejoined2), 'guest: rejoined under Warn policy with missing required host mod')
    mismatch_seen = harness.wait_until(
        lambda: any(r['id'] == MISMATCH_ID and r['status'] == 4 for r in parse_mods_uistate(hc)['rows']),
        15,
        step=0.5,
        what='host detects missing mod on guest',
    )
    if mismatch_seen:
        ms_h = parse_mods_uistate(hc)
        m_row = next((r for r in ms_h['rows'] if r['id'] == MISMATCH_ID), None)
        if m_row is not None and (ms_h['filter'] or {}).get('sel') != MISMATCH_ID:
            click_and_wait(
                host,
                f'modsel{m_row["idx"]}',
                lambda: (parse_mods_uistate(hc)['filter'] or {}).get('sel') == MISMATCH_ID,
                'select mismatched host mod',
            )
    host_peer_missing = harness.wait_until(
        lambda: any('missing' in txt.lower() for _, txt in parse_mods_uistate(hc)['peers']),
        10,
        step=0.5,
        what='host Inspector shows Bob: Missing',
    )
    ck(bool(mismatch_seen) and bool(host_peer_missing),
       f'host: detected peer mod mismatch (rows={parse_mods_uistate(hc)["rows"]}, peers={parse_mods_uistate(hc)["peers"]})')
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
            r['id'] == MISMATCH_ID and r['status'] == 4
            for r in parse_mods_uistate(gc)['rows']
        ),
        15,
        step=0.5,
        what='guest sees synthesized host missing mod in F9 UI',
    )
    g_probs = layout_problems(gc)
    ck(bool(guest_mismatch) and not g_probs,
       f'guest: F9 Mods tab flags Host mod mismatch with 0 layout problems (rows={parse_mods_uistate(gc)["rows"]}, peers={parse_mods_uistate(gc)["peers"]}, probs={g_probs})')
    time.sleep(0.30)
    save_shot(gc, 'mods_mismatch_guest.png')

    # Unregister synthetic mismatch mod so example.hello_coop (with declarative options) is selected for 720p/800x600 checks
    hc.call(f'coop.mods sim_native unregister {MISMATCH_ID}')
    hc.call('wait.frames 15 5000')
    ms_post = parse_mods_uistate(hc)
    h_row_post = next((r for r in ms_post['rows'] if r['id'] == MOD_ID), None)
    if h_row_post is not None and (ms_post['filter'] or {}).get('sel') != MOD_ID:
        click_and_wait(
            host,
            f'modsel{h_row_post["idx"]}',
            lambda: (parse_mods_uistate(hc)['filter'] or {}).get('sel') == MOD_ID,
            'reselect hello mod before 720p/800x600 checks',
        )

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
    def click_resized(con, rect, cur_w, cur_h):
        # Renderer_SetVideoMode downscales D3D9/HWND while UTFWin's 0xFFFFFFF0 root stays at sw0 x sh0
        # (BUG-0806), so Spore scales WM_LBUTTONDOWN client coords by (root_w/cur_w, root_h/cur_h).
        rw, rh = cur_w, cur_h
        m_root = re.search(r'id=0xFFFFFFF0\b[^\[]*\[\s*\d+\s+\d+\s+(\d+)\s+(\d+)\s*\]',
                           con.call('coop.ui').get('out', ''))
        if m_root:
            rw, rh = int(m_root.group(1)), int(m_root.group(2))
        cx = int(round(((rect[0] + rect[2]) * 0.5) * cur_w / max(1, rw)))
        cy = int(round(((rect[1] + rect[3]) * 0.5) * cur_h / max(1, rh)))
        con.call(f'click {cx} {cy}')
        con.call('wait.frames 12 5000')
        return True

    if st_800.get('modsopts', {}).get('vis'):
        ck(click_resized(hc, st_800['modsopts']['rect'], 800, 600), 'host: opened 800x600 compact Options inspector')
        opts_800 = harness.wait_until(lambda: bool(parse_mods_uistate(hc)['opts']), 5, step=0.2, what='800x600 compact options')
        probs_800_opt = layout_problems(hc)
        ck(bool(opts_800) and not probs_800_opt,
           f'host: 800x600 compact Options inspector renders mod options with 0 layout problems ({probs_800_opt})')
        save_shot(hc, 'mods_compact_800x600_opts.png')
        st_800_back = host.state()
        if st_800_back.get('modsopts', {}).get('vis'):
            click_resized(hc, st_800_back['modsopts']['rect'], 800, 600)

    hc.call('coop.uistate 0')
    time.sleep(0.3)
    if sw0 > 0 and sh0 > 0 and (sw0, sh0) != (800, 600):
        coop_window_layout.set_mode(hc, sw0, sh0)

    # Restore enabled state on guest & close F9 cleanly
    gc.call(f'coop.mods enable {MOD_ID}')
    gc.call('coop.uistate 0')

    # ---- 4. Live runtime audit tests (P1-3 PropertyList, P2-3, P2-9, P2-10, SDK v1.1 selftests, mLibs) ----
    st_out = harness.out(hc, 'coop.mods selftest')
    ck('selftest: OK' in st_out,
       f'host: live `coop.mods selftest` passed (v1.0 + v1.1 blobs/wfiles/pext/wobj/sidecars/manifest/overlay/auth) ({st_out.strip()!r})')

    def build_dbpf_package(dst_path, entries):
        """Write a minimal valid DBPF 3.0 .package with uncompressed (type, group, inst, bytes) entries."""
        body = bytearray(96)
        offs = []
        for t, g, i, data in entries:
            offs.append(len(body))
            body += data
        index = bytearray(struct.pack('<II', 4, 0))
        for (t, g, i, data), o in zip(entries, offs):
            index += struct.pack('<IIIIIIHH', t, g, i, o, len(data) | 0x80000000, len(data), 0, 1)
        index_off = len(body)
        body += index
        hdr = bytearray(96)
        struct.pack_into('<4sII', hdr, 0, b'DBPF', 3, 0)
        struct.pack_into('<I', hdr, 0x24, len(entries))
        struct.pack_into('<I', hdr, 0x2C, len(index))
        struct.pack_into('<I', hdr, 0x3C, 3)
        struct.pack_into('<I', hdr, 0x40, index_off)
        body[:96] = hdr
        with open(dst_path, 'wb') as f:
            f.write(body)

    def pack_prop_list(items):
        items = sorted(items, key=lambda kv: kv[0])
        out = bytearray(struct.pack('>I', len(items)))
        for _, raw in items:
            out += raw
        return bytes(out)

    # 4a. Mid-session loose managed .package rescan must mark Restart (never falsely Active while unmounted)
    mid_pkg = os.path.join(mods_root, 'lab_mid_session.package')
    dummy_prop = pack_prop_list([(0x55555555, struct.pack('>IHHI', 0x55555555, 0x0A, 0x0000, 7))])
    build_dbpf_package(mid_pkg, [(0x00B1B104, 0x40626000, 0x7F100099, dummy_prop)])
    hc.call('coop.mods rescan')
    hc.call('wait.frames 15 5000')
    mid_list = harness.out(hc, 'coop.mods list')
    ck('pkg.lab_mid_session' in mid_list and '[Restart req.]' in mid_list,
       f'host: mid-session loose managed .package shows [Restart req.] rather than [Active] ({mid_list.strip()!r})')
    os.remove(mid_pkg)

    # Leave session so pre-session rescan mounts new test packages & exercises Hybrid failure cleanly
    gc.call('coop.leave')
    hc.call('coop.leave')
    harness.wait_until(lambda: 'idle' in harness.out(hc, 'coop.status').lower() or 'disconnected' in harness.out(hc, 'coop.status').lower() or 'not connected' in harness.out(hc, 'coop.status').lower() or 'players=0' in harness.out(hc, 'coop.status').lower() or 'role=none' in harness.out(hc, 'coop.status').lower(),
                       10, step=0.3, what='host left lobby')
    hc.call('wait.frames 15 5000')

    # 4b. Gap #3 + P1-3 + P2-10: Prime negative g_key_cache -> mount loose .package -> cache cleared + PropertyList tests + toggle
    part_before = harness.out(hc, 'coop.mods selftest part 40626000 7F100002')
    ck('part_known=0' in part_before, f'host: synthetic part key absent before mount (primed negative cache): {part_before.strip()!r}')

    parent_prop = pack_prop_list([
        (0x11111111, struct.pack('>IHHf', 0x11111111, 0x0D, 0x0000, 1.5)),
        (0x22222222, struct.pack('>IHHII', 0x22222222, 0x0A, 0x001C, 2, 4) + struct.pack('>II', 10, 20)),
    ])
    child_prop = pack_prop_list([
        (0x00B2CCCB, struct.pack('>IHH', 0x00B2CCCB, 0x20, 0x0000) + struct.pack('<IIII', 0x7F100001, 0x00B1B104, 0x40626000, 0)),
        (0x33333333, struct.pack('>IHHII', 0x33333333, 0x0A, 0x001C, 2, 4) + struct.pack('>II', 1, 2)),
        (0x44444444, struct.pack('>IHHII', 0x44444444, 0x0D, 0x001C, 2, 4) + struct.pack('>ff', 1.0, 2.0)),
        (0x55555555, struct.pack('>IHHI', 0x55555555, 0x0A, 0x0000, 42)),
        (0x66666666, struct.pack('>IHHf', 0x66666666, 0x0D, 0x0000, 3.5)),
    ])
    loose_pkg = os.path.join(mods_root, 'lab_loose_test.package')
    build_dbpf_package(loose_pkg, [
        (0x00B1B104, 0x40626000, 0x7F100001, parent_prop),
        (0x00B1B104, 0x40626000, 0x7F100002, child_prop),
    ])
    hc.call('coop.mods rescan')
    hc.call('wait.frames 20 5000')

    part_after = harness.out(hc, 'coop.mods selftest part 40626000 7F100002')
    ck('part_known=1' in part_after, f'host: Gap #3 clear_negative_key_cache() exposed newly mounted .package part: {part_after.strip()!r}')

    prop_out = harness.out(hc, 'coop.mods selftest prop 40626000 7F100002 33333333 44444444 11111111 22222222 55555555 66666666')
    ck('selftest: OK' in prop_out,
       f'host: P1-3 live PropertyList array/mpParent/scalar-restore selftest passed ({prop_out.strip()!r})')

    dis_out = harness.out(hc, 'coop.mods disable pkg.lab_loose_test')
    ck('disabled' in dis_out.lower() and 'error' not in dis_out.lower(),
       f'host: P2-10 loose managed .package is toggleable ({dis_out.strip()!r})')
    coop_ini = os.path.join(lane.game_dir(), 'SporebinEP1', 'mods', 'coop.ini')
    ini_txt = open(coop_ini, encoding='utf-8', errors='replace').read() if os.path.isfile(coop_ini) else ''
    ck('pkg.lab_loose_test' in ini_txt, 'host: P2-10 disabled loose .package persisted in coop.ini')
    hc.call('coop.mods enable pkg.lab_loose_test')

    # 4c. P2-10: Corrupt Hybrid mod .package mount failure marks Conflict (never EF_LOADED / Active)
    bad_hyb_dir = os.path.join(mods_root, 'lab.broken_hybrid')
    os.makedirs(bad_hyb_dir, exist_ok=True)
    dll_src, _ = find_hello_mod_artifacts()
    if dll_src:
        shutil.copy2(dll_src, os.path.join(bad_hyb_dir, 'broken_hybrid.dll'))
    with open(os.path.join(bad_hyb_dir, 'corrupt.package'), 'wb') as f:
        f.write(b'NOT_A_VALID_DBPF_ARCHIVE_AT_ALL')
    with open(os.path.join(bad_hyb_dir, 'mod.json'), 'w', encoding='utf-8') as f:
        json.dump({
            'id': 'lab.broken_hybrid',
            'name': 'Broken Hybrid Test',
            'version': '1.0.0',
            'kind': 'hybrid',
            'tier': 'gameplay_sync',
            'entry': 'broken_hybrid.dll',
            'packages': ['corrupt.package'],
        }, f)
    hc.call('coop.mods rescan')
    hc.call('wait.frames 20 5000')
    hyb_list = harness.out(hc, 'coop.mods list')
    ck('lab.broken_hybrid' in hyb_list and '[Conflict]' in hyb_list,
       f'host: P2-10 Hybrid mod with corrupt .package marked [Conflict] (not Active/loaded) ({hyb_list.strip()!r})')
    shutil.rmtree(bad_hyb_dir, ignore_errors=True)
    if os.path.exists(loose_pkg):
        os.remove(loose_pkg)

    # 4d. SDK v1.1: mLibs/*.package discovery + hashing on rescan
    mlibs_dir = os.path.join(lane.game_dir(), 'SporebinEP1', 'mLibs')
    mlibs_existed = os.path.isdir(mlibs_dir)
    mlibs_pkg = os.path.join(mlibs_dir, 'lab_mlibs_v11_test.package')
    try:
        os.makedirs(mlibs_dir, exist_ok=True)
        build_dbpf_package(mlibs_pkg, [(0x00B1B104, 0x40626000, 0x7F100088, dummy_prop)])
        hc.call('coop.mods rescan')
        hc.call('wait.frames 15 5000')
        ml_list = harness.out(hc, 'coop.mods list')
        ck('pkg.lab_mlibs_v11_test' in ml_list,
           f'host: v1.1 mLibs/*.package discovered and listed ({ml_list.strip()!r})')
    finally:
        if os.path.exists(mlibs_pkg):
            os.remove(mlibs_pkg)
        if not mlibs_existed and os.path.isdir(mlibs_dir):
            try:
                os.rmdir(mlibs_dir)
            except OSError:
                pass

    # ---- 5. CompatHub (sporecoop.compathub): Top-100 + SporeEat detection, limit caps & Spainter DDS sync ----
    ch_dir = os.path.join(mods_root, COMPATHUB_ID)
    local_appdata = os.path.join(os.path.dirname(lane.APPDATA), 'Local')
    win_user = lane._user()
    se_host_dir = os.path.join(local_appdata, f'SporeEat_lab_host_{lane.LANE}')
    se_guest_dir = os.path.join(local_appdata, f'SporeEat_lab_guest_{lane.LANE}')
    se_host_win = rf'C:\users\{win_user}\AppData\Local\SporeEat_lab_host_{lane.LANE}'
    se_guest_win = rf'C:\users\{win_user}\AppData\Local\SporeEat_lab_guest_{lane.LANE}'
    ch_fixtures = [
        'DarkInjection_9r.package',
        'Civ-Insanity.package',
        'UnlimitedColoniesOnPlanet.package',
        'BP2_Data.package',
        'ExpandedVanillaParty_v10.1.package',
        'SporeEat_Water.package',
        'SporeEat_Parts.package',
    ]
    ch_created_pkgs = []
    ch_mlibs_existed = os.path.isdir(mlibs_dir)
    try:
        ch_installed, ch_dst = install_compathub_mod(mods_root)
        ck(ch_installed, f'installed {COMPATHUB_ID} artifacts into {ch_dst}')

        os.makedirs(mlibs_dir, exist_ok=True)
        for idx, pkg_name in enumerate(ch_fixtures, start=1):
            p = os.path.join(mlibs_dir, pkg_name)
            build_dbpf_package(p, [(0x00B1B104, 0x40626000, 0x7F200000 + idx, dummy_prop)])
            ch_created_pkgs.append(p)

        # Prepare isolated Host & Guest SporeEat directories + real 4+ KiB "DDS " sheet on Host only.
        shutil.rmtree(se_host_dir, ignore_errors=True)
        shutil.rmtree(se_guest_dir, ignore_errors=True)
        os.makedirs(os.path.join(se_host_dir, 'dibujos'), exist_ok=True)
        os.makedirs(os.path.join(se_guest_dir, 'dibujos'), exist_ok=True)
        dds_expected = build_synthetic_dds_bytes(4096)
        host_sheet_path = os.path.join(se_host_dir, 'dibujos', 'sheet_0A1B2C3D.dds')
        guest_sheet_path = os.path.join(se_guest_dir, 'dibujos', 'sheet_0A1B2C3D.dds')
        with open(host_sheet_path, 'wb') as f:
            f.write(dds_expected)

        for con in (hc, gc):
            con.call('coop.mods rescan')
            con.call('wait.frames 30 10000')
            ch_lines = [ln for ln in harness.out(con, 'coop.mods list').splitlines() if COMPATHUB_ID in ln]
            if any('[Disabled]' in ln for ln in ch_lines):
                con.call(f'coop.mods enable {COMPATHUB_ID}')
                con.call('coop.mods rescan')
                con.call('wait.frames 30 10000')

        ch_list_h = harness.out(hc, 'coop.mods list')
        ch_list_g = harness.out(gc, 'coop.mods list')
        ck(COMPATHUB_ID in ch_list_h and COMPATHUB_ID in ch_list_g,
           f'host & guest: {COMPATHUB_ID} auto-loaded and listed in `coop.mods list`')

        # Point Host & Guest SporeEat shims at isolated test dirs and force catalog rescan + selftest.
        hc.call(f'cheat compathub sporeeat_dir {se_host_win}')
        gc.call(f'cheat compathub sporeeat_dir {se_guest_win}')
        hc.call('cheat compathub rescan')
        gc.call('cheat compathub rescan')
        hc.call('cheat compathub selftest')
        hc.call('wait.frames 15 5000')
        gc.call('wait.frames 15 5000')

        ch_diag_h = harness.out(hc, 'coop.mods diag')
        m_matched = re.search(r'\[sporecoop\.compathub\][^\n]*catalog=103\s+matched=(\d+)\s+shims=0x([0-9a-fA-F]+)', ch_diag_h)
        m_limits = re.search(
            r'limits=cities:(\d+),colonies:(\d+),nests:(\d+),pack:(\d+),tribe:(\d+),gaprops:(\d+),gatext:(\d+),pradius:(\d+),spices:(\d+)',
            ch_diag_h,
        )
        matched_n = int(m_matched.group(1)) if m_matched else 0
        shims_mask = int(m_matched.group(2), 16) if m_matched else 0
        ck(m_matched is not None and matched_n >= 6 and (shims_mask & 0x4000) != 0,
           f'host: CompatHub detected Top-100 + SporeEat profiles (matched={matched_n}, shims=0x{shims_mask:X})')
        ck(
            m_limits is not None
            and int(m_limits.group(1)) > 10
            and int(m_limits.group(2)) > 3
            and int(m_limits.group(8)) >= 800,
            f'host: CompatHub raised SC_LIMIT_* caps (cities={m_limits.group(1) if m_limits else "?"}, '
            f'colonies={m_limits.group(2) if m_limits else "?"}, pradius={m_limits.group(8) if m_limits else "?"})',
        )
        ck('selftest=PASS' in ch_diag_h,
           f'host: `compathub selftest` passed ({ch_diag_h.strip()[-200:]!r})')

        # P2-6: Verify toggling CompatHub F9 option `enabled=0` releases raised SC_LIMIT_* back to vanilla defaults,
        # and re-enabling `enabled=1` restores the elevated caps.
        hc.call('coop.uistate 1')
        st_ch = host.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, 'host F9 for CompatHub toggle')
        if st_ch is not None:
            if st_ch.get('page') != 'mods':
                click_and_wait(host, 'mods', lambda: host.state().get('page') == 'mods', 'host Mods page for CompatHub', timeout=10.0)
            # Filter to Co-op SDK mods (modsfilter1) so sporecoop.compathub is always on page 1 even with 7+ fixture packages.
            click_and_wait(
                host,
                'modsfilter1',
                lambda: (parse_mods_uistate(hc)['filter'] or {}).get('cat') == 1,
                'filter Co-op SDK mods for CompatHub',
            )
            ms_ch = parse_mods_uistate(hc)
            ch_row = next((r for r in ms_ch['rows'] if r['id'] == COMPATHUB_ID), None)
            if ch_row is not None and (ms_ch['filter'] or {}).get('sel') != COMPATHUB_ID:
                click_and_wait(
                    host,
                    f'modsel{ch_row["idx"]}',
                    lambda: (parse_mods_uistate(hc)['filter'] or {}).get('sel') == COMPATHUB_ID,
                    'select CompatHub row',
                )
            ms_ch_sel = parse_mods_uistate(hc)
            en_opt = next((o for o in ms_ch_sel['opts'] if o['key'] == 'enabled'), None)
            if en_opt is not None:
                en_btn = f'modopt{en_opt["idx"]}'
                old_en_val = en_opt['value']
                toggled_off = click_and_wait(
                    host,
                    en_btn,
                    lambda: 'enabled=0 ' in harness.out(hc, 'coop.mods diag'),
                    'CompatHub enabled=0 toggle',
                )
                diag_off = harness.out(hc, 'coop.mods diag')
                m_lim_off = re.search(
                    r'limits=cities:(\d+),colonies:(\d+),nests:(\d+),pack:(\d+),tribe:(\d+),gaprops:(\d+),gatext:(\d+),pradius:(\d+),spices:(\d+)',
                    diag_off,
                )
                ck(
                    bool(toggled_off)
                    and m_lim_off is not None
                    and int(m_lim_off.group(1)) == 10
                    and int(m_lim_off.group(2)) == 3
                    and int(m_lim_off.group(8)) == 100,
                    f'host: F9 CompatHub enabled=0 released SC_LIMIT_* to vanilla defaults '
                    f'(cities={m_lim_off.group(1) if m_lim_off else "?"}, '
                    f'colonies={m_lim_off.group(2) if m_lim_off else "?"}, '
                    f'pradius={m_lim_off.group(8) if m_lim_off else "?"})',
                )
                toggled_on = click_and_wait(
                    host,
                    en_btn,
                    lambda: 'enabled=1 ' in harness.out(hc, 'coop.mods diag'),
                    'CompatHub enabled=1 restore',
                )
                diag_on = harness.out(hc, 'coop.mods diag')
                m_lim_on = re.search(
                    r'limits=cities:(\d+),colonies:(\d+),nests:(\d+),pack:(\d+),tribe:(\d+),gaprops:(\d+),gatext:(\d+),pradius:(\d+),spices:(\d+)',
                    diag_on,
                )
                ck(
                    bool(toggled_on)
                    and m_lim_on is not None
                    and int(m_lim_on.group(1)) > 10
                    and int(m_lim_on.group(2)) > 3
                    and int(m_lim_on.group(8)) >= 800,
                    f'host: F9 CompatHub enabled=1 restored elevated SC_LIMIT_* caps '
                    f'(old={old_en_val!r}, cities={m_lim_on.group(1) if m_lim_on else "?"}, '
                    f'colonies={m_lim_on.group(2) if m_lim_on else "?"}, '
                    f'pradius={m_lim_on.group(8) if m_lim_on else "?"})',
                )
            else:
                ck(False, f'host: CompatHub enabled option not found in Mods inspector ({ms_ch_sel["opts"]})')
            click_and_wait(
                host,
                'modsfilter0',
                lambda: (parse_mods_uistate(hc)['filter'] or {}).get('cat') == 0,
                'restore All mods filter',
            )
        else:
            ck(False, 'host: failed to open F9 Mods tab to verify CompatHub enabled toggle')
        hc.call('coop.uistate 0')
        hc.call('wait.frames 10 5000')

        # Native-First Auto-Yield live hot-yield & un-yield proof:
        # Register a simulated native ModAPI bridge mod for SporeEat -> CompatHub MUST
        # automatically hot-yield #101 sporeeat-spainter (pradius -> vanilla 100, yielded=1)
        # while keeping non-yielded profiles (civ-insanity -> cities > 10) active!
        reg_out = harness.out(
            hc,
            'coop.mods sim_native register luci.sporeeat SporeEat compathub.yield.sporeeat-spainter',
        )
        ck('rc=0' in reg_out, f'host: registered simulated native ModAPI bridge luci.sporeeat ({reg_out.strip()!r})')
        yielded_ok = harness.wait_until(
            lambda: (
                'yielded=1 ' in harness.out(hc, 'coop.mods diag')
                and 'pradius:100,' in harness.out(hc, 'coop.mods diag')
            ),
            10,
            step=0.25,
            what='CompatHub automatic hot-yield to native luci.sporeeat',
        )
        hc.call('cheat compathub status')
        diag_yield = harness.out(hc, 'coop.mods diag')
        m_lim_y = re.search(
            r'limits=cities:(\d+),colonies:(\d+),nests:(\d+),pack:(\d+),tribe:(\d+),gaprops:(\d+),gatext:(\d+),pradius:(\d+),spices:(\d+)',
            diag_yield,
        )
        ck(
            bool(yielded_ok)
            and 'yielded=1 ' in diag_yield
            and 'sporeeat-spainter->luci.sporeeat' in diag_yield
            and m_lim_y is not None
            and int(m_lim_y.group(8)) == 100
            and int(m_lim_y.group(1)) > 10,
            f'host: CompatHub automatically hot-yielded SporeEat to native luci.sporeeat while keeping civ-insanity active '
            f'(pradius={m_lim_y.group(8) if m_lim_y else "?"}, cities={m_lim_y.group(1) if m_lim_y else "?"}, '
            f'diag={diag_yield.strip()[-220:]!r})',
        )

        # Unregister the simulated native mod -> CompatHub MUST cleanly resume fallback (pradius=800, yielded=0)!
        unreg_out = harness.out(hc, 'coop.mods sim_native unregister luci.sporeeat')
        ck('rc=0' in unreg_out, f'host: unregistered simulated native luci.sporeeat ({unreg_out.strip()!r})')
        resumed_ok = harness.wait_until(
            lambda: (
                'yielded=0 ' in harness.out(hc, 'coop.mods diag')
                and 'pradius:800,' in harness.out(hc, 'coop.mods diag')
            ),
            10,
            step=0.25,
            what='CompatHub automatic resume fallback after native luci.sporeeat unload',
        )
        diag_resume = harness.out(hc, 'coop.mods diag')
        m_lim_r = re.search(
            r'limits=cities:(\d+),colonies:(\d+),nests:(\d+),pack:(\d+),tribe:(\d+),gaprops:(\d+),gatext:(\d+),pradius:(\d+),spices:(\d+)',
            diag_resume,
        )
        ck(
            bool(resumed_ok)
            and 'yielded=0 ' in diag_resume
            and m_lim_r is not None
            and int(m_lim_r.group(8)) >= 800
            and int(m_lim_r.group(1)) > 10,
            f'host: CompatHub cleanly resumed fallback after luci.sporeeat unload '
            f'(pradius={m_lim_r.group(8) if m_lim_r else "?"}, cities={m_lim_r.group(1) if m_lim_r else "?"})',
        )

        # Host & Guest connect in session -> replicate Spainter DDS sheet byte-for-byte via SDK v1.1 blobs + sidecars.
        ck(twoinst.host_up(hc), 'host: started session for CompatHub Spainter DDS replication')
        gc.call(f'coop.join 127.0.0.1:{lane.PORT}')
        ch_joined = harness.wait_until(
            lambda: 'players=2' in harness.out(hc, 'coop.status') and 'connected' in harness.out(gc, 'coop.status'),
            30,
            step=0.5,
            what='guest joined host for CompatHub DDS sync',
        )
        ck(bool(ch_joined), 'guest: connected to host for CompatHub Spainter DDS replication')

        hc.call('cheat compathub sporeeat_probe 0A1B2C3D')
        dds_arrived = harness.wait_until(
            lambda: os.path.isfile(guest_sheet_path) and os.path.getsize(guest_sheet_path) == len(dds_expected),
            20,
            step=0.3,
            what='Spainter DDS sheet_0A1B2C3D.dds replicated Host -> Guest',
        )
        dds_actual = open(guest_sheet_path, 'rb').read() if os.path.isfile(guest_sheet_path) else b''
        ck(bool(dds_arrived) and dds_actual == dds_expected and dds_actual[:4] == b'DDS ',
           f'guest: Spainter sheet_0A1B2C3D.dds replicated byte-for-byte (got {len(dds_actual)}/{len(dds_expected)} B)')
    finally:
        # P2-6: Clear sporeeat_dir override and leave session BEFORE deleting temp dirs,
        # and cleanly disable CompatHub before removing ch_dir and running final rescan.
        for con in (hc, gc):
            con.call('coop.uistate 0')
            con.call('coop.mods sim_native clear')
            con.call('cheat compathub sporeeat_dir')
        gc.call('coop.leave')
        hc.call('coop.leave')
        harness.wait_until(
            lambda: any(
                tok in harness.out(hc, 'coop.status').lower()
                for tok in ('idle', 'disconnected', 'not connected', 'players=0', 'role=none')
            ),
            10,
            step=0.3,
            what='host left CompatHub session',
        )
        for con in (hc, gc):
            con.call('wait.frames 15 5000')
        shutil.rmtree(se_host_dir, ignore_errors=True)
        shutil.rmtree(se_guest_dir, ignore_errors=True)
        for p in ch_created_pkgs:
            if os.path.exists(p):
                os.remove(p)
        if not ch_mlibs_existed and os.path.isdir(mlibs_dir):
            try:
                os.rmdir(mlibs_dir)
            except OSError:
                pass
        for con in (hc, gc):
            con.call('cheat compathub rescan')
            con.call(f'coop.mods disable {COMPATHUB_ID}')
            con.call('wait.frames 15 5000')
        shutil.rmtree(ch_dir, ignore_errors=True)
        for con in (hc, gc):
            con.call('coop.mods rescan')
            con.call('wait.frames 15 5000')

    ck.faults(host=hc, guest=gc)
    return ck.result()


if __name__ == '__main__':
    sys.exit(main())
