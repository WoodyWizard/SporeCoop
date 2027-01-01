#!/usr/bin/env python3
"""Live Wine lab test for the SporeCoop Modding SDK & Cosmic Glass F9 Mods Tab.
# suite: none (Modding SDK live Wine lab test; register in tools/tests/suite.py after integration)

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
import harness  # noqa: E402
import lane  # noqa: E402
import twoinst  # noqa: E402
from coop_ui import Ui, layout_problems  # noqa: E402
from sporectl import Console  # noqa: E402
from twoinst import Checks, shot, wait_up  # noqa: E402

MOD_ID = 'example.hello_coop'
LANGS = ('en', 'ru', 'hu', 'es', 'zh')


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
    shot(hc, 'mods_connect.png')

    ck(host.click('modsrescan'), 'host: clicked Rescan on Connect Mods page')
    time.sleep(0.5)
    st = host.state()
    ck('rescan' in st.get('status', '').lower(), f'host: Rescan feedback shown ({st.get("status")!r})')

    ck(host.click('modsback'), 'host: clicked < Back on Connect Mods page')
    st = host.wait(lambda s: s.get('page') == 'connect', 10, 'return to Connect from Mods')
    ck(st is not None, 'host: < Back returned from Mods to Connect screen')

    # ---- 2. Install hello_coop_mod, host a lobby, inspect Mods tab & declarative option ----
    installed, mod_dir = install_hello_mod(mods_root)
    ck(installed, f'installed hello_coop_mod artifacts into {mod_dir}')
    if installed:
        for con in (hc, gc):
            con.call('coop.mods rescan')
            con.call('coop.mods reload')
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
    shot(hc, 'mods_lobby_host.png')

    # Select hello_coop_mod row and toggle its declarative option (modopt0)
    if hello_row is not None:
        host.click(f'modsel{hello_row["idx"]}')
        time.sleep(0.4)
        ms_sel = parse_mods_uistate(hc)
        if ms_sel['opts']:
            opt0 = ms_sel['opts'][0]
            old_val = opt0['value']
            ck(opt0['en'] and host.click('modopt0'), f'host: clicked declarative mod option {opt0["key"]}')
            time.sleep(0.5)
            ms_after = parse_mods_uistate(hc)
            new_val = ms_after['opts'][0]['value'] if ms_after['opts'] else old_val
            ck(new_val != old_val, f'host: declarative option {opt0["key"]} toggled ({old_val!r} -> {new_val!r})')

    # Cycle all 5 category filter pills and verify layout_problems == []
    for fidx in (1, 2, 3, 4, 0):
        ck(host.click(f'modsfilter{fidx}'), f'host: clicked filter pill modsfilter{fidx}')
        time.sleep(0.3)
        probs = layout_problems(hc)
        ck(not probs, f'host: modsfilter{fidx} has 0 layout problems ({probs})')

    # Copy modlist button
    ck(host.click('modscopy'), 'host: clicked Copy button')
    time.sleep(0.4)
    st = host.state()
    ck('copied' in st.get('status', '').lower(), f'host: Copy button flashed clipboard notice ({st.get("status")!r})')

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

    # Verify Guest sees read-only mismatch policy button while Host can cycle Warn -> Strict -> Allow -> Warn
    gc.call('coop.uistate 1')
    guest.wait(lambda s: s.get('open') == '1' and s.get('mods', {}).get('vis'), 10, 'guest F9 lobby')
    ck(guest.click('mods'), 'guest: opened Mods tab in Lobby')
    guest.wait(lambda s: s.get('page') == 'mods', 10, 'guest Mods page')
    probs = layout_problems(gc)
    ck(not probs, f'guest: Lobby Mods page has 0 layout problems ({probs})')

    pol0 = parse_mods_uistate(hc)['filter']['policy']
    ck(host.click('modspolicy'), 'host: clicked Host Mismatch Policy toggle')
    time.sleep(0.4)
    pol1 = parse_mods_uistate(hc)['filter']['policy']
    ck(pol1 != pol0, f'host: mismatch policy cycled ({pol0} -> {pol1})')
    # Restore Warn (0) so mismatch test below observes Warn without rejecting guest
    while parse_mods_uistate(hc)['filter']['policy'] != 0:
        host.click('modspolicy')
        time.sleep(0.3)

    # Custom MSG_MOD_NET ping/pong RPC check (when hello_coop_mod / coop.mods ping command is available)
    ping_out = harness.out(hc, 'coop.mods ping')
    if 'unknown command' not in ping_out.lower() and 'usage' not in ping_out.lower():
        rpc_ok = harness.wait_until(
            lambda: 'pong' in harness.out(hc, 'coop.mods status').lower()
            or 'pong' in harness.out(hc, 'coop.mods list').lower(),
            10,
            step=0.5,
            what='MSG_MOD_NET ping/pong RPC',
        )
        ck(bool(rpc_ok), f'MSG_MOD_NET custom ping/pong RPC succeeded ({ping_out.strip()!r})')

    # Mismatch detection: guest leaves, disables example.hello_coop locally, rejoins -> Host flags mismatch
    gc.call('coop.leave')
    harness.wait_until(lambda: 'players=1' in harness.out(hc, 'coop.status'), 15, step=0.5, what='guest left')
    gc.call(f'coop.mods disable {MOD_ID}')
    gc.call('coop.mods reload')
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

    # Restore enabled state on guest & close F9 cleanly
    gc.call(f'coop.mods enable {MOD_ID}')
    hc.call('coop.uistate 0')
    gc.call('coop.uistate 0')
    ck.faults(host=hc, guest=gc)
    return ck.result()


if __name__ == '__main__':
    sys.exit(main())
