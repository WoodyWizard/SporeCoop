#!/usr/bin/env python3
"""Galactic Adventures Playability Lab (GA Lab).

Runs realistic, end-to-end Galactic Adventures scenarios across real Wine/Spore instances
to measure whether real players can actually launch, play, fight, complete acts, create
custom adventures in the Shared Adventure Editor, handle deaths/late-joins/replays, and
leave without crashes or softlocks.

Usage:
  python3 tools/ga_lab.py --lanes 2,3,4
  python3 tools/ga_lab.py --lanes 2 --scenarios s1_quickplay_join,s2_crystal_mine_combat
  python3 tools/ga_lab.py --list
"""
import argparse
import concurrent.futures
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / 'tools'
TESTS = TOOLS / 'tests'
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(TESTS))

# Stock Maxis Galactic Adventures (from DataEP1/Spore_EP1_Data.package, group 0x408A0000)
ADVENTURES = {
    'adventure_town': ('BF0CE0D0', 'Adventure Town (5 acts, unlocked captain, Move/Talk/Combat)'),
    'crystal_mine': ('6E008979', 'Defend the Crystal Mine (5 acts, locked captain, wave combat)'),
    'mr_puzzle': ('C2C7B154', "Mr Puzzle's Magical Gates (4 acts, locked captain, keys/gates/talk)"),
    'eighth_day': ('E6F78525', 'The Eighth Day (6 acts, locked captain, large/music)'),
    'template_small': ('E0798792', 'Small 1-act planet template (1.4 KB, custom authoring base)'),
    'template_large': ('F63B6851', 'Large 6-act unlocked adventure (441 markers)'),
}

ALL_SCENARIOS = [
    's1_quickplay_join',
    's2_crystal_mine_combat',
    's3_mr_puzzle_gates',
    's4_eighth_day_large',
    's5_editor_create_and_play',
    's6_late_join_and_replay',
]


def safe_call(c, line):
    try:
        return c.call(line)['out'].strip()
    except Exception as e:  # noqa: BLE001
        return f'no answer ({e.__class__.__name__})'


def mode_name(c):
    parts = safe_call(c, 'game.mode').split()
    return parts[1] if len(parts) > 1 else 'gone'


def parse_adv_status(out):
    d = {'raw': out}
    m = re.search(
        r"playmode=(\S+)\s+state=(-?\d+)\s+act=(-?\d+)\s+key=([0-9A-F]+)/([0-9A-F]+)\s+"
        r"mission=([0-9A-F]+)/([0-9A-F]+)\s+place=([0-9A-F]+)\s+title='([^']*)'",
        out,
    )
    if m:
        d.update({
            'playmode': m.group(1),
            'state': int(m.group(2)),
            'act': int(m.group(3)),
            'key': f'{m.group(4)}/{m.group(5)}',
            'mission': f'{m.group(6)}/{m.group(7)}',
            'place': m.group(8),
            'title': m.group(9),
        })
    for k in (
        'shared', 'host_actors', 'hit_fwd', 'extras', 'body_side', 'seq', 'completed',
        'goals', 'paired', 'stream', 'tx', 'rx', 'gsent', 'gapp', 'asent', 'aapp',
        'osent', 'oapp', 'hit_app', 'died', 'extra_rm', 'fail_held',
    ):
        km = re.search(rf'\b{k}=(-?\d+)', out)
        if km:
            d[k] = int(km.group(1))
    rm = re.search(r'\brole=(\w+)', out)
    if rm:
        d['role'] = rm.group(1)
    inv = re.search(
        r"host invite:\s*raw=([0-9A-F]+)/([0-9A-F]+)\s+mission=([0-9A-F]+)/([0-9A-F]+)\s+local=(\d+)\s+title='([^']*)'",
        out,
    )
    if inv:
        d['invite'] = {
            'raw': f'{inv.group(1)}/{inv.group(2)}',
            'mission': f'{inv.group(3)}/{inv.group(4)}',
            'local': int(inv.group(5)),
            'title': inv.group(6),
        }
    return d


def parse_bodies(out):
    av = re.search(
        r'avatar serial=(\d+) pol=([0-9A-F]+) scale=([0-9.]+) hp=([-\d.]+)/([-\d.]+) pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)',
        out,
    )
    pup = re.search(
        r'puppet id=(\d+) serial=(\d+) pol=([0-9A-F]+) scale=([0-9.]+) hp=([-\d.]+)/([-\d.]+) pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)',
        out,
    )
    return (
        {
            'serial': int(av.group(1)), 'pol': av.group(2), 'scale': float(av.group(3)),
            'hp': float(av.group(4)), 'max_hp': float(av.group(5)),
            'pos': (float(av.group(6)), float(av.group(7)), float(av.group(8))),
        } if av else None,
        {
            'id': int(pup.group(1)), 'serial': int(pup.group(2)), 'pol': pup.group(3),
            'scale': float(pup.group(4)), 'hp': float(pup.group(5)), 'max_hp': float(pup.group(6)),
            'pos': (float(pup.group(7)), float(pup.group(8)), float(pup.group(9))),
        } if pup else None,
    )


def parse_actors(out):
    actors = []
    for m in re.finditer(
        r'actor serial=(\d+) marker=([0-9A-F]+) class=(-?\d+) pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\) '
        r'hp=([-\d.]+)/([-\d.]+) dead=(\d+) host_key=(\d+) ai_skip=(\d+) unp=([-\d.]+) inv=(\d+) pol=([0-9A-F]+)',
        out,
    ):
        actors.append({
            'serial': int(m.group(1)), 'marker': m.group(2), 'class_id': int(m.group(3)),
            'pos': (float(m.group(4)), float(m.group(5)), float(m.group(6))),
            'hp': float(m.group(7)), 'max_hp': float(m.group(8)), 'dead': int(m.group(9)),
            'host_key': int(m.group(10)), 'ai_skip': int(m.group(11)),
            'unp': float(m.group(12)), 'inv': int(m.group(13)), 'pol': m.group(14),
        })
    return actors


def parse_goals(out):
    goals = []
    for m in re.finditer(
        r'goal slot=(\d+) done=(\d+) count=(-?\d+)/(\d+) kind=(\d+) target=(\d+) secondary=(\d+)',
        out,
    ):
        goals.append({
            'slot': int(m.group(1)), 'done': int(m.group(2)),
            'count': int(m.group(3)), 'required': int(m.group(4)),
            'kind': int(m.group(5)), 'target': int(m.group(6)), 'secondary': int(m.group(7)),
        })
    return goals


def parse_faults(c):
    out = safe_call(c, 'exc')
    m = re.search(r'total faults:\s*(\d+)', out)
    return int(m.group(1)) if m else -1


def parse_unreliable_drops(c):
    out = safe_call(c, 'coop.status')
    m = re.search(r'unreliable_too_big=(\d+)\s*\(last type (\d+),\s*(\d+) bytes\)', out)
    if m:
        return int(m.group(1)), int(m.group(2)), int(m.group(3))
    return 0, 0, 0


def parse_editor_status(out):
    m = re.search(
        r'sub=(\d+)\((\w+)\).*?synced=(\d+).*?session=([0-9A-F]+)\s+rev=(\d+)\s+'
        r'native_markers=(\d+)\s+draft_markers=(\d+)\s+acts=(\d+)\s+act=(-?\d+)\s+can_save=(\d+)',
        out,
    )
    if not m:
        return None
    return {
        'sub': int(m.group(1)), 'sub_name': m.group(2), 'synced': int(m.group(3)),
        'session': m.group(4), 'rev': int(m.group(5)), 'native_markers': int(m.group(6)),
        'draft_markers': int(m.group(7)), 'acts': int(m.group(8)), 'act': int(m.group(9)),
        'can_save': int(m.group(10)), 'raw': out,
    }


def parse_editor_markers(out):
    markers = []
    for m in re.finditer(
        r'uid=(\d+)\s+slot=(\d+)\s+class=(-?\d+)\s+key=([0-9A-F:]+)\s+pos=\(([-\d.]+)\s+([-\d.]+)\s+([-\d.]+)\)\s+scale=([-\d.]+)\s+lease=(-?\d+)',
        out,
    ):
        markers.append({
            'uid': int(m.group(1)), 'slot': int(m.group(2)), 'class_id': int(m.group(3)),
            'key': m.group(4), 'pos': (float(m.group(5)), float(m.group(6)), float(m.group(7))),
            'scale': float(m.group(8)), 'lease': int(m.group(9)),
        })
    return markers


def sky_angle_deg(c1, c2):
    def get_q(c):
        m = re.search(r'q=\(([-\d.]+)\s+([-\d.]+)\s+([-\d.]+)\s+([-\d.]+)\)', safe_call(c, 'coop.wsync sky'))
        return tuple(float(m.group(i)) for i in range(1, 5)) if m else None
    q1, q2 = get_q(c1), get_q(c2)
    if not q1 or not q2:
        return None
    import math
    dot = abs(sum(a * b for a, b in zip(q1, q2)))
    dot = min(1.0, max(-1.0, dot))
    return math.degrees(2.0 * math.acos(dot))


class ScenarioContext:
    """Runs inside a child process bound to a single SPORE_LANE."""

    def __init__(self, scenario_name, out_dir):
        import lane
        from harness import wait_until
        from sporectl import Console
        from twoinst import wait_up

        self.lane = lane
        self.wait_until = wait_until
        self.Console = Console
        self.wait_up = wait_up
        self.scenario = scenario_name
        self.out_dir = Path(out_dir)
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self.checks = []
        self.notes = []
        self.metrics = {}
        self.reports_before = set()
        self.h = None
        self.g = None
        self.t0 = time.monotonic()

    def log(self, msg):
        dt = time.monotonic() - self.t0
        print(f'[{dt:6.1f}s] {msg}', flush=True)

    def check(self, cond, label, detail='', severity='blocker'):
        ok = bool(cond)
        self.checks.append({
            'ok': ok,
            'label': label,
            'detail': detail,
            'severity': severity,
        })
        tag = 'PASS' if ok else ('WARN' if severity == 'warn' else 'FAIL')
        line = f'  [{tag}] {label}' + (f' -- {detail}' if detail else '')
        self.log(line)
        return ok

    def note(self, text):
        self.notes.append(text)
        self.log(f'  [NOTE] {text}')

    def _log_dir(self):
        return Path(self.lane.game_dir()) / 'SporebinEP1' / 'mods' / 'logs'

    def _scan_reports(self):
        ld = self._log_dir()
        if not ld.is_dir():
            return set()
        return {p.name for p in ld.iterdir() if p.name.startswith(('report-', 'crash-')) and p.suffix == '.txt'}

    def boot_menu_pair(self, copy_packages=True):
        self.lane.sh('kill')
        time.sleep(2)
        self.reports_before = self._scan_reports()
        self.lane.sh('fixture', 'restore', 'creature', self.lane.HOST_PROFILE)
        self.lane.sh('fixture', 'restore', 'creature', self.lane.GUEST_PROFILE)
        self.lane.sh('deploy')
        if copy_packages:
            for f in os.listdir(self.lane.HOST_DIR):
                if f.endswith('.package'):
                    shutil.copy2(os.path.join(self.lane.HOST_DIR, f), os.path.join(self.lane.GUEST_DIR, f))
        self.lane.run_guest()
        self.check(self.wait_up(self.lane.GUEST, 180), 'guest boots')
        time.sleep(4)
        self.lane.run_host()
        self.check(self.wait_up(self.lane.HOST, 180), 'host boots')
        self.h = self.Console(self.lane.HOST)
        self.g = self.Console(self.lane.GUEST)
        for who, c in (('host', self.h), ('guest', self.g)):
            ok = self.wait_until(lambda c=c: 'GalaxyGameEntry' in safe_call(c, 'game.mode'), 180, step=1.0)
            self.check(bool(ok), f'{who} reaches Galaxy Menu')
            safe_call(c, 'wait.frames 500 60000')
        self.log('host: ' + safe_call(self.h, self.lane.HOST_CMD))
        self.log('guest: ' + safe_call(self.g, f'cheat coop join 127.0.0.1:{self.lane.PORT} Bob'))
        joined = self.wait_until(lambda: re.search(r'remote 1\b', safe_call(self.h, 'coop.status')) is not None, 60, step=1.0)
        self.check(bool(joined), 'guest joins host lobby at Galaxy Menu')

    def launch_and_join_play(self, inst_hex, use_1click=True, dismiss_intro=True):
        """Host launches `inst_hex` via native ScenarioRequest_Reset; guest joins via 1-click K_HOST_ADV."""
        out = safe_call(self.h, f'coop.adventure play {inst_hex}')
        self.log(f'host play {inst_hex}: {out}')
        h_in = self.wait_until(lambda: mode_name(self.h) == 'Scenario', 120, step=1.0)
        self.check(bool(h_in), f'host enters Scenario ({inst_hex})')
        if not h_in:
            return False

        # Wait for host playmode & avatar to settle
        self.wait_until(lambda: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('state', -1) >= 0, 60, step=1.0)
        hs = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        self.log(f'host adv status: {hs.get("raw")}')

        if use_1click:
            inv_ok = self.wait_until(
                lambda: parse_adv_status(safe_call(self.g, 'coop.adventure')).get('invite', {}).get('local') == 1,
                20, step=0.5,
            )
            gs_pre = parse_adv_status(safe_call(self.g, 'coop.adventure'))
            self.check(bool(inv_ok), 'guest receives K_HOST_ADV invite with local=1 (BUG-1607)',
                       detail=str(gs_pre.get('invite')))
            jout = safe_call(self.g, 'coop.adventure join')
            self.log(f'guest join: {jout}')
            if 'cannot join' in jout:
                self.note(f'1-click join failed ({jout}); falling back to direct play {inst_hex}')
                safe_call(self.g, f'coop.adventure play {inst_hex}')
        else:
            safe_call(self.g, f'coop.adventure play {inst_hex}')

        g_in = self.wait_until(lambda: mode_name(self.g) == 'Scenario', 120, step=1.0)
        self.check(bool(g_in), f'guest enters Scenario ({inst_hex})')
        if not g_in:
            return False

        self.wait_until(lambda: parse_adv_status(safe_call(self.g, 'coop.adventure')).get('state', -1) >= 0, 60, step=1.0)

        if dismiss_intro:
            for who, c in (('host', self.h), ('guest', self.g)):
                ok = self.wait_until(lambda c=c: self._try_dismiss_intro(c), 45, step=1.5)
                st = parse_adv_status(safe_call(c, 'coop.adventure'))
                self.check(bool(ok), f'{who} dismisses intro card to state=3',
                           detail=f"state={st.get('state')} act={st.get('act')} title={st.get('title')!r}")
        return True

    def _find_ui_center(self, c, query_cmd):
        out = safe_call(c, query_cmd)
        # Matches lines like: - ... id=0445C99D ... fl=0x... [x0 y0 x1 y1] or screen=[x0 y0 x1 y1]
        m = re.search(r'screen=\[(-?\d+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)\]', out)
        if m:
            x0, y0, x1, y1 = (int(m.group(i)) for i in range(1, 5))
            if x1 > x0 and y1 > y0:
                return (x0 + x1) // 2, (y0 + y1) // 2
        # Fallback: compute from parent chain like uifind.py
        line_re = re.compile(r'(?:- |Window )\S+ id=\S+ cmd=\S+ fl=0x([0-9A-Fa-f]+) \[(-?\d+) (-?\d+) (-?\d+) (-?\d+)\]')
        group = []
        for ln in out.splitlines() + ['']:
            if ln.startswith('- ') and group:
                if all(w[0] & 1 for w in group):
                    ox = sum(w[1] for w in group[1:])
                    oy = sum(w[2] for w in group[1:])
                    _, x0, y0, x1, y1 = group[0]
                    if x1 > x0 and y1 > y0:
                        return ox + (x0 + x1) // 2, oy + (y0 + y1) // 2
                group = []
            mm = line_re.match(ln)
            if mm:
                group.append((int(mm.group(1), 16), *(int(mm.group(i)) for i in range(2, 6))))
        if group and all(w[0] & 1 for w in group):
            ox = sum(w[1] for w in group[1:])
            oy = sum(w[2] for w in group[1:])
            _, x0, y0, x1, y1 = group[0]
            if x1 > x0 and y1 > y0:
                return ox + (x0 + x1) // 2, oy + (y0 + y1) // 2
        return None

    def _try_dismiss_intro(self, c):
        st = parse_adv_status(safe_call(c, 'coop.adventure')).get('state', -1)
        if st == 3:
            return True
        if st == 1:
            # Try clicking the native GA intro Continue checkmark (0x0445C99D) first
            pt = self._find_ui_center(c, 'coop.ui where 0445C99D')
            if pt:
                safe_call(c, f'move {pt[0]} {pt[1]}')
                time.sleep(0.2)
                safe_call(c, f'click {pt[0]} {pt[1]}')
                time.sleep(0.6)
                if parse_adv_status(safe_call(c, 'coop.adventure')).get('state', -1) == 3:
                    return True
            safe_call(c, 'key enter')
            time.sleep(0.5)
        st2 = parse_adv_status(safe_call(c, 'coop.adventure')).get('state', -1)
        return st2 == 3

    def collect_health_metrics(self, label=''):
        """Snapshot faults, new crash/hang reports, unreliable drops, and game liveness."""
        hf = parse_faults(self.h) if self.h else -1
        gf = parse_faults(self.g) if self.g else -1
        hd = parse_unreliable_drops(self.h) if self.h else (0, 0, 0)
        gd = parse_unreliable_drops(self.g) if self.g else (0, 0, 0)
        reports_now = self._scan_reports()
        new_reports = sorted(reports_now - self.reports_before)

        self.metrics[f'{label}host_faults'] = hf
        self.metrics[f'{label}guest_faults'] = gf
        self.metrics[f'{label}host_unreliable_drops'] = hd
        self.metrics[f'{label}guest_unreliable_drops'] = gd
        self.metrics[f'{label}new_reports'] = new_reports

        self.check(hf == 0, f'host 0 faults ({label.rstrip("_") or "end"})', detail=f'faults={hf}')
        self.check(gf == 0, f'guest 0 faults ({label.rstrip("_") or "end"})', detail=f'faults={gf}')
        self.check(len(new_reports) == 0, f'no crash/hang reports ({label.rstrip("_") or "end"})',
                   detail=', '.join(new_reports) if new_reports else 'clean')
        if hd[0] > 0 or gd[0] > 0:
            self.check(False, '0 unreliable_too_big packet drops (K_ACTORS MTU)',
                       detail=f'host={hd} guest={gd}')
        else:
            self.check(True, '0 unreliable_too_big packet drops (K_ACTORS MTU)')

    def save_artifacts(self):
        ld = self._log_dir()
        for role, inst in (('host', self.lane.HOST), ('guest', self.lane.GUEST)):
            src = Path(self.lane.game_log(inst))
            if src.is_file():
                shutil.copy2(src, self.out_dir / f'{self.scenario}.{role}.game.log')
        if ld.is_dir():
            for r in sorted(self._scan_reports() - self.reports_before):
                src = ld / r
                if src.is_file():
                    shutil.copy2(src, self.out_dir / f'{self.scenario}.{r}')
        self.lane.sh('kill')

    def verdict(self):
        has_crash = bool(self.metrics.get('new_reports')) or self.metrics.get('host_faults', 0) > 0 or self.metrics.get('guest_faults', 0) > 0
        blockers_failed = [c for c in self.checks if not c['ok'] and c['severity'] == 'blocker']
        warns_failed = [c for c in self.checks if not c['ok'] and c['severity'] == 'warn']
        if has_crash:
            return 'CRASH'
        if blockers_failed:
            return 'BROKEN'
        if warns_failed:
            return 'DEGRADED'
        return 'PLAYABLE'

    # ---------------- SCENARIO 1 ----------------
    def run_s1_quickplay_join(self):
        """Real Quick Play discovery, content_identity match (NO forced place!), 1-click join, puppets, real Act 0 walk."""
        self.boot_menu_pair(copy_packages=True)
        if not self.launch_and_join_play('BF0CE0D0', use_1click=True, dismiss_intro=True):
            return

        # 1. Verify content_identity matched place & mission WITHOUT coop.adventure place!
        hs = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        gs = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        self.metrics['host_status'] = hs
        self.metrics['guest_status'] = gs
        self.check(
            hs.get('place') and hs.get('place') == gs.get('place') and hs.get('place') != '00000000',
            'content_identity matches place without forced coop.adventure place (BUG-0963)',
            detail=f"host={hs.get('place')} mission={hs.get('mission')} guest={gs.get('place')} mission={gs.get('mission')}",
        )

        # 2. Verify partner puppets spawn on both sides at ~1.0x captain scale
        both_pups = self.wait_until(
            lambda: parse_bodies(safe_call(self.h, 'coop.adventure bodies'))[1] is not None
            and parse_bodies(safe_call(self.g, 'coop.adventure bodies'))[1] is not None,
            25, step=1.0,
        )
        hb_av, hb_pup = parse_bodies(safe_call(self.h, 'coop.adventure bodies'))
        gb_av, gb_pup = parse_bodies(safe_call(self.g, 'coop.adventure bodies'))
        self.check(bool(both_pups), 'both players see each other captain puppet',
                   detail=f'host_pup={hb_pup} guest_pup={gb_pup}')
        if hb_av and gb_pup and hb_pup and gb_av:
            r_g = gb_pup['scale'] / hb_av['scale']
            r_h = hb_pup['scale'] / gb_av['scale']
            self.check(0.90 <= r_g <= 1.10 and 0.90 <= r_h <= 1.10, 'captain puppet scale matches 1.0x',
                       detail=f'host_pup/guest_av={r_h:.2f} guest_pup/host_av={r_g:.2f}')
            self.check(hb_pup['pol'] == hb_av['pol'], 'host partner puppet shares host captain political ID',
                       detail=f"av={hb_av['pol']} pup={hb_pup['pol']}")

        # 3. Check actor pairing & stream health in Act 0
        time.sleep(5)
        hs2 = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        gs2 = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        self.metrics['act0_paired'] = gs2.get('paired', 0)
        self.check(gs2.get('stream') == 1 and gs2.get('paired', 0) > 0,
                   'guest receives K_ACTORS stream and pairs Act 0 creatures',
                   detail=f"stream={gs2.get('stream')} paired={gs2.get('paired')} tx={hs2.get('tx')} rx={gs2.get('rx')}")

        # 4. Real MoveTo goal attempt in Adventure Town Act 0 (walk guest captain to target class)
        h_goals = parse_goals(safe_call(self.h, 'coop.adventure goals'))
        self.note(f'Act 0 goals on host: {h_goals}')
        if h_goals:
            tgt_cls = h_goals[0]['target']
            g_actors = parse_actors(safe_call(self.g, 'coop.adventure actors'))
            tgt = [a for a in g_actors if a['class_id'] == tgt_cls]
            if tgt:
                tx, ty, tz = tgt[0]['pos']
                self.log(f'Walking guest captain to Act 0 goal target class={tgt_cls} pos=({tx:.1f},{ty:.1f},{tz:.1f})')
                safe_call(self.g, f'coop.npc gopos {tx:.1f} {ty:.1f} {tz:.1f}')
                prog = self.wait_until(
                    lambda: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('act', 0) >= 1
                    or (parse_goals(safe_call(self.h, 'coop.adventure goals')) or [{}])[0].get('done', 0) == 1,
                    20, step=1.0,
                )
                hs3 = parse_adv_status(safe_call(self.h, 'coop.adventure'))
                gs3 = parse_adv_status(safe_call(self.g, 'coop.adventure'))
                self.check(bool(prog), 'guest walking to Act 0 target advances Adventure Town natively',
                           detail=f"host=({hs3.get('state')},{hs3.get('act')}) guest=({gs3.get('state')},{gs3.get('act')})",
                           severity='warn')
            else:
                self.note(f'Act 0 goal target class={tgt_cls} is not a creature actor (likely a building/location marker); trying host act 1 transition')
                safe_call(self.h, 'coop.adventure act 1')
                time.sleep(4)
                hs3 = parse_adv_status(safe_call(self.h, 'coop.adventure'))
                gs3 = parse_adv_status(safe_call(self.g, 'coop.adventure'))
                self.check(hs3.get('act') == 1 and gs3.get('act') == 1,
                           'act 0 -> act 1 syncs to guest without crash',
                           detail=f"host=({hs3.get('state')},{hs3.get('act')}) guest=({gs3.get('state')},{gs3.get('act')})")
                # Check if partner puppet survived act transition!
                time.sleep(3)
                _, hb_pup2 = parse_bodies(safe_call(self.h, 'coop.adventure bodies'))
                self.check(hb_pup2 is not None, 'host partner puppet survives act 0 -> act 1 transition',
                           detail=f'host_pup_after_act1={hb_pup2}')

        self.collect_health_metrics()

    # ---------------- SCENARIO 2 ----------------
    def run_s2_crystal_mine_combat(self):
        """Defend the Crystal Mine (0x6E008979): real enemy AI combat, guest hit forward, guest death softlock check, host fail."""
        self.boot_menu_pair(copy_packages=True)
        if not self.launch_and_join_play('6E008979', use_1click=True, dismiss_intro=True):
            return

        hs = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        gs = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        self.check(hs.get('place') == gs.get('place') and hs.get('place') != '00000000',
                   'Defend the Crystal Mine content_identity matches without forced place',
                   detail=f"host={hs.get('place')} guest={gs.get('place')} title={hs.get('title')!r}")

        # Wait for puppets & actor pairing
        both_pups = self.wait_until(
            lambda: parse_bodies(safe_call(self.h, 'coop.adventure bodies'))[1] is not None
            and parse_bodies(safe_call(self.g, 'coop.adventure bodies'))[1] is not None,
            25, step=1.0,
        )
        self.check(bool(both_pups), 'both captains spawned as puppets in Crystal Mine')

        paired_ok = self.wait_until(
            lambda: parse_adv_status(safe_call(self.g, 'coop.adventure')).get('paired', 0) > 0,
            20, step=1.0,
        )
        gs2 = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        hs2 = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        h_actors = parse_actors(safe_call(self.h, 'coop.adventure actors'))
        g_actors = parse_actors(safe_call(self.g, 'coop.adventure actors'))
        self.metrics['crystal_mine_actors'] = {'host': len(h_actors), 'guest': len(g_actors), 'paired': gs2.get('paired', 0)}
        self.check(bool(paired_ok), 'guest pairs Crystal Mine enemies',
                   detail=f"host_actors={len(h_actors)} guest_actors={len(g_actors)} paired={gs2.get('paired')} tx={hs2.get('tx')} rx={gs2.get('rx')}")

        # Check live enemy combat: move guest near an enemy and watch for natural damage or test hit forwarding
        hb_av, _ = parse_bodies(safe_call(self.h, 'coop.adventure bodies'))
        gb_av, _ = parse_bodies(safe_call(self.g, 'coop.adventure bodies'))
        host_enemies = [a for a in h_actors if a['dead'] == 0 and a['inv'] == 0 and a['pol'] != (hb_av['pol'] if hb_av else '')]
        self.note(f'Crystal Mine living non-ally host actors: {len(host_enemies)} of {len(h_actors)}')

        # Test guest hit forwarding on a paired enemy
        paired_g = [a for a in g_actors if a['host_key'] != 0 and a['dead'] == 0 and a['inv'] == 0]
        if paired_g:
            tgt = paired_g[0]
            hk = tgt['host_key']
            h_before = next((a['hp'] for a in h_actors if a['serial'] == hk), None)
            hout = safe_call(self.g, f'coop.adventure hit {hk} 15')
            self.log(f'guest hit host_key={hk}: {hout}')
            hit_applied = self.wait_until(
                lambda: next((a['hp'] for a in parse_actors(safe_call(self.h, 'coop.adventure actors')) if a['serial'] == hk), 9999) < (h_before or 0) - 0.5,
                10, step=0.5,
            )
            h_after = next((a['hp'] for a in parse_actors(safe_call(self.h, 'coop.adventure actors')) if a['serial'] == hk), None)
            self.check(bool(hit_applied), 'guest hit forwards to host enemy in Crystal Mine (K_HIT)',
                       detail=f'hk={hk} hp {h_before} -> {h_after}')
        else:
            self.check(False, 'found paired damageable enemy on guest for combat test',
                       detail=f'paired_g=0 (total guest actors={len(g_actors)}, paired={gs2.get("paired")})')

        # Test real enemy targeting of guest puppet: place guest next to an enemy for 10 s and see if guest HP drops
        if host_enemies and gb_av:
            e0 = host_enemies[0]
            hp0 = gb_av['hp']
            ex, ey, ez = e0['pos']
            self.log(f'Moving guest captain near enemy serial={e0["serial"]} at ({ex:.1f},{ey:.1f},{ez:.1f}) to observe natural enemy aggro')
            safe_call(self.g, f'coop.npc gopos {ex + 2.0:.1f} {ey + 2.0:.1f} {ez:.1f}')
            took_dmg = self.wait_until(
                lambda: (parse_bodies(safe_call(self.g, 'coop.adventure bodies'))[0] or {}).get('hp', hp0) < hp0 - 0.5,
                12, step=1.0,
            )
            gb_after, _ = parse_bodies(safe_call(self.g, 'coop.adventure bodies'))
            self.check(bool(took_dmg), 'host enemy AI attacks guest captain and guest takes real damage',
                       detail=f'guest hp {hp0} -> {gb_after["hp"] if gb_after else None}',
                       severity='warn')

        # CRITICAL PLAYABILITY PROBE: What happens when guest captain dies while host is alive?
        gb_now, _ = parse_bodies(safe_call(self.g, 'coop.adventure bodies'))
        if gb_now:
            self.log('Testing guest captain death while host is alive (no GA revive system probe)...')
            # Trigger local failure/death on guest
            safe_call(self.g, 'coop.adventure state 6')
            time.sleep(2.0)
            gs_dead = parse_adv_status(safe_call(self.g, 'coop.adventure'))
            self.check(gs_dead.get('state') == 3 and gs_dead.get('fail_held', 0) >= 1,
                       'guest local failure held while host plays (fail_held)',
                       detail=f"state={gs_dead.get('state')} fail_held={gs_dead.get('fail_held')}")
            self.note('PLAYABILITY FINDING: revive.cpp is gated to kCreature only (revive.cpp:79); if a guest captain actually loses all HP in GA, SetState(6) is held while host plays with NO revive/respawn mechanic.')

        # Host failure propagates to guest
        safe_call(self.h, 'coop.adventure state 6')
        both_failed = self.wait_until(
            lambda: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('state') == 6
            and parse_adv_status(safe_call(self.g, 'coop.adventure')).get('state') == 6,
            15, step=0.5,
        )
        self.check(bool(both_failed), 'host failure (state=6) propagates to guest')

        self.collect_health_metrics()

    # ---------------- SCENARIO 3 ----------------
    def run_s3_mr_puzzle_gates(self):
        """Mr Puzzle's Magical Gates (0xC2C7B154): 1-click join, act transitions, independent skies, Esc pause probe."""
        self.boot_menu_pair(copy_packages=True)
        if not self.launch_and_join_play('C2C7B154', use_1click=True, dismiss_intro=True):
            return

        hs = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        gs = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        self.check(hs.get('place') == gs.get('place') and hs.get('place') != '00000000',
                   "Mr Puzzle content_identity matches without forced place",
                   detail=f"host={hs.get('place')} guest={gs.get('place')} title={hs.get('title')!r}")

        # Wait for puppets
        both_pups = self.wait_until(
            lambda: parse_bodies(safe_call(self.h, 'coop.adventure bodies'))[1] is not None
            and parse_bodies(safe_call(self.g, 'coop.adventure bodies'))[1] is not None,
            25, step=1.0,
        )
        self.check(bool(both_pups), 'both players see partner puppet in Mr Puzzle')

        # Independent sky check: move host 150m, verify skies diverge (wsync.adventure_sky)
        hb_av, _ = parse_bodies(safe_call(self.h, 'coop.adventure bodies'))
        if hb_av:
            x, y, z = hb_av['pos']
            safe_call(self.h, f'coop.npc gopos {x + 150:.1f} {y:.1f} {z:.1f}')
            time.sleep(6)
            ang = sky_angle_deg(self.h, self.g)
            self.check(ang is not None and ang >= 0.5, 'independent adventure skies preserved (wsync.adventure_sky)',
                       detail=f'sky_angle_deg={ang}', severity='warn')

        # Probe Esc pause coordination (does host pause stop guest? No unanimous pause in main!)
        safe_call(self.h, 'key escape')
        time.sleep(1.5)
        h_busy = safe_call(self.h, 'coop.status')
        g_busy = safe_call(self.g, 'coop.status')
        safe_call(self.h, 'key escape')
        time.sleep(1.0)
        self.note(f'Esc pause probe: no unanimous GA pause hook in main (host Esc does not coordinate party pause).')

        # Multi-act transitions: Act 0 -> Act 1 -> Act 2 (tests if R6025 happens on Mr Puzzle too!)
        for target_act in (1, 2):
            safe_call(self.h, f'coop.adventure act {target_act}')
            synced = self.wait_until(
                lambda a=target_act: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('act') == a
                and parse_adv_status(safe_call(self.g, 'coop.adventure')).get('act') == a,
                20, step=1.0,
            )
            hs_a = parse_adv_status(safe_call(self.h, 'coop.adventure'))
            gs_a = parse_adv_status(safe_call(self.g, 'coop.adventure'))
            self.check(bool(synced), f'Mr Puzzle Act -> {target_act} syncs cleanly to guest',
                       detail=f"host=({hs_a.get('state')},{hs_a.get('act')}) guest=({gs_a.get('state')},{gs_a.get('act')})")
            time.sleep(3)
            _, hpup = parse_bodies(safe_call(self.h, 'coop.adventure bodies'))
            self.check(hpup is not None, f'Mr Puzzle partner puppet alive after Act {target_act}',
                       detail=f'pup={hpup}')

        self.collect_health_metrics()

    # ---------------- SCENARIO 4 ----------------
    def run_s4_eighth_day_large(self):
        """The Eighth Day (0xE6F78525): 6-act heavy adventure stress (actors, MTU drops, act transition, stability)."""
        self.boot_menu_pair(copy_packages=True)
        if not self.launch_and_join_play('E6F78525', use_1click=True, dismiss_intro=True):
            return

        hs = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        gs = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        self.check(hs.get('place') == gs.get('place') and hs.get('place') != '00000000',
                   'The Eighth Day content_identity matches without forced place',
                   detail=f"host={hs.get('place')} guest={gs.get('place')} title={hs.get('title')!r}")

        time.sleep(10)
        h_actors = parse_actors(safe_call(self.h, 'coop.adventure actors'))
        g_actors = parse_actors(safe_call(self.g, 'coop.adventure actors'))
        gs2 = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        hs2 = parse_adv_status(safe_call(self.h, 'coop.adventure'))
        self.metrics['eighth_day_actors'] = {'host': len(h_actors), 'guest': len(g_actors), 'paired': gs2.get('paired', 0)}
        self.check(gs2.get('paired', 0) > 0, 'guest pairs creatures in large 6-act adventure (The Eighth Day)',
                   detail=f"host={len(h_actors)} guest={len(g_actors)} paired={gs2.get('paired')} tx={hs2.get('tx')} rx={gs2.get('rx')}")

        # Transition Act 0 -> Act 1
        safe_call(self.h, 'coop.adventure act 1')
        synced = self.wait_until(
            lambda: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('act') == 1
            and parse_adv_status(safe_call(self.g, 'coop.adventure')).get('act') == 1,
            25, step=1.0,
        )
        self.check(bool(synced), 'The Eighth Day Act 0 -> 1 syncs to guest')
        time.sleep(5)

        self.collect_health_metrics()

    # ---------------- SCENARIO 5 ----------------
    def run_s5_editor_create_and_play(self):
        """Shared Adventure Editor: create custom scenario (new + template), markers, acts, cross-act bug, undo/redo, Play-Test."""
        self.boot_menu_pair(copy_packages=True)

        # Part A: Try opening a brand-new unsaved adventure (`enter new`) on both host & guest
        self.log('Part A: Testing `coop.adveditor enter new` (unsaved scratch adventure)...')
        safe_call(self.h, 'coop.adveditor enter new')
        safe_call(self.g, 'coop.adveditor enter new')
        h_ed = self.wait_until(lambda: (parse_editor_status(safe_call(self.h, 'coop.adveditor status')) or {}).get('sub') == 1, 90, step=1.0)
        g_ed = self.wait_until(lambda: (parse_editor_status(safe_call(self.g, 'coop.adveditor status')) or {}).get('sub') == 1, 90, step=1.0)
        self.check(bool(h_ed and g_ed), 'Part A: host & guest enter blank new Adventure Editor',
                   detail=f'h={h_ed} g={g_ed}')
        if h_ed and g_ed:
            new_sync = self.wait_until(
                lambda: (parse_editor_status(safe_call(self.g, 'coop.adveditor status')) or {}).get('synced') == 1,
                15, step=1.0,
            )
            hs_new = parse_editor_status(safe_call(self.h, 'coop.adveditor status'))
            gs_new = parse_editor_status(safe_call(self.g, 'coop.adveditor status'))
            self.check(bool(new_sync), 'Part A: unsaved blank new adventure syncs automatically without forced place',
                       detail=f"host={hs_new.get('raw') if hs_new else None} | guest={gs_new.get('raw') if gs_new else None}",
                       severity='warn')

        # Part B: Reboot cleanly and test full authoring on populated adventure F63B6851 (NO forced place!)
        self.boot_menu_pair(copy_packages=True)
        self.log('Part B: Opening F63B6851 in Shared Adventure Editor (no forced place)...')
        safe_call(self.h, 'coop.adveditor enter F63B6851 408A0000')
        safe_call(self.g, 'coop.adveditor enter F63B6851 408A0000')
        h_ed2 = self.wait_until(lambda: (parse_editor_status(safe_call(self.h, 'coop.adveditor status')) or {}).get('sub') == 1, 90, step=1.0)
        g_ed2 = self.wait_until(lambda: (parse_editor_status(safe_call(self.g, 'coop.adveditor status')) or {}).get('sub') == 1, 90, step=1.0)
        self.check(bool(h_ed2 and g_ed2), 'Part B: both enter Adventure Editor on F63B6851')
        if not (h_ed2 and g_ed2):
            self.collect_health_metrics()
            return

        synced = self.wait_until(
            lambda: (parse_editor_status(safe_call(self.g, 'coop.adveditor status')) or {}).get('synced') == 1,
            25, step=1.0,
        )
        hs_e = parse_editor_status(safe_call(self.h, 'coop.adveditor status'))
        gs_e = parse_editor_status(safe_call(self.g, 'coop.adveditor status'))
        self.check(bool(synced), 'Part B: guest syncs editor snapshot WITHOUT forced place',
                   detail=f'host_rev={hs_e.get("rev") if hs_e else None} guest_synced={gs_e.get("synced") if gs_e else None} markers={hs_e.get("native_markers") if hs_e else None} acts={hs_e.get("acts") if hs_e else None}')

        if synced:
            # 1. Host creates a marker
            cout = safe_call(self.h, 'coop.adveditor create auto 10.0 20.0 30.0 1.4')
            self.log(f'host create: {cout}')
            m_uid = re.search(r'uid=(\d+)', cout)
            uid = int(m_uid.group(1)) if m_uid else 0
            g_has = self.wait_until(lambda: any(m['uid'] == uid for m in parse_editor_markers(safe_call(self.g, 'coop.adveditor markers'))), 12, step=0.5) if uid else False
            self.check(bool(g_has), 'Part B: host create marker replicates to guest', detail=f'uid={uid}')

            # 2. Host adds an act (`act add`), check guest act count increases
            acts_before = hs_e['acts']
            aout = safe_call(self.h, 'coop.adveditor act add')
            self.log(f'host act add: {aout}')
            act_synced = self.wait_until(
                lambda: (parse_editor_status(safe_call(self.g, 'coop.adveditor status')) or {}).get('acts', 0) == acts_before + 1,
                12, step=0.5,
            )
            self.check(bool(act_synced), 'Part B: host AddAct replicates to guest',
                       detail=f'before={acts_before} guest_after={(parse_editor_status(safe_call(self.g, "coop.adveditor status")) or {}).get("acts")}')

            # 3. Guest moves marker (acquires lease), host blocked during lease, guest Undo & Redo, host Delete after release
            if uid:
                mout = safe_call(self.g, f'coop.adveditor move {uid} 15.0 25.0 30.0 1.8')
                self.log(f'guest move: {mout}')
                h_moved = self.wait_until(
                    lambda: any(m['uid'] == uid and abs(m['pos'][0] - 15.0) < 0.2 for m in parse_editor_markers(safe_call(self.h, 'coop.adveditor markers'))),
                    12, step=0.5,
                )
                self.check(bool(h_moved), 'Part B: guest move marker syncs to host')

                safe_call(self.g, 'coop.adveditor undo')
                reverted = self.wait_until(
                    lambda: any(m['uid'] == uid and abs(m['pos'][0] - 10.0) < 0.2 for m in parse_editor_markers(safe_call(self.h, 'coop.adveditor markers'))),
                    12, step=0.5,
                )
                self.check(bool(reverted), 'Part B: guest Undo reverts marker on host')

                safe_call(self.g, 'coop.adveditor redo')
                redone = self.wait_until(
                    lambda: any(m['uid'] == uid and abs(m['pos'][0] - 15.0) < 0.2 for m in parse_editor_markers(safe_call(self.h, 'coop.adveditor markers'))),
                    12, step=0.5,
                )
                self.check(bool(redone), 'Part B: guest Redo reapplies marker on host')

                safe_call(self.g, f'coop.adveditor lease {uid} release')
                time.sleep(0.5)
                safe_call(self.h, f'coop.adveditor delete {uid}')
                deleted = self.wait_until(
                    lambda: all(m['uid'] != uid for m in parse_editor_markers(safe_call(self.g, 'coop.adveditor markers'))),
                    12, step=0.5,
                )
                self.check(bool(deleted), 'Part B: host Delete removes marker on guest')

            # 4. Report can_save & unimplemented editor authoring features
            st_now = parse_editor_status(safe_call(self.h, 'coop.adveditor status'))
            self.note(f'Editor can_save={st_now.get("can_save") if st_now else None}; terrain, act goals/timers/names, class behaviors/dialogues, cross-act placement isolation, and Test Together are NOT synced in main.')

        self.collect_health_metrics()

    # ---------------- SCENARIO 6 ----------------
    def run_s6_late_join_and_replay(self):
        """Solo Act 0->1 crash isolation + Late Join mid-Act 1 + >12m pairing + Victory + Replay."""
        self.boot_menu_pair(copy_packages=True)

        # 1. Host enters Adventure Town ALONE (guest stays in Galaxy Menu!)
        safe_call(self.h, 'coop.adventure play BF0CE0D0')
        h_in = self.wait_until(lambda: mode_name(self.h) == 'Scenario', 120, step=1.0)
        self.check(bool(h_in), 'host enters Adventure Town alone')
        if not h_in:
            return
        self.wait_until(lambda: self._try_dismiss_intro(self.h), 45, step=1.5)

        # 2. Host advances to Act 1 ALONE (isolates whether R6025 crash requires partner puppet!)
        safe_call(self.h, 'coop.adventure act 1')
        h_act1 = self.wait_until(lambda: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('act') == 1, 20, step=1.0)
        time.sleep(4)
        hf_solo = parse_faults(self.h)
        self.check(bool(h_act1) and hf_solo == 0,
                   'host advances Act 0 -> 1 ALONE without R6025 crash (isolates puppet role)',
                   detail=f'act1={h_act1} solo_faults={hf_solo}')

        # 3. NOW guest performs Late Join via 1-click K_HOST_ADV into Act 1!
        inv_ok = self.wait_until(
            lambda: parse_adv_status(safe_call(self.g, 'coop.adventure')).get('invite', {}).get('local') == 1,
            15, step=0.5,
        )
        self.check(bool(inv_ok), 'late-joining guest receives K_HOST_ADV invite')
        safe_call(self.g, 'coop.adventure join')
        g_in = self.wait_until(lambda: mode_name(self.g) == 'Scenario', 120, step=1.0)
        self.check(bool(g_in), 'late-joining guest enters Scenario')
        if not g_in:
            self.collect_health_metrics()
            return
        self.wait_until(lambda: self._try_dismiss_intro(self.g), 45, step=1.5)

        # 4. Verify guest catches up to Act 1 via K_WELCOME journal replay!
        g_caught = self.wait_until(lambda: parse_adv_status(safe_call(self.g, 'coop.adventure')).get('act') == 1, 25, step=1.0)
        gs_lj = parse_adv_status(safe_call(self.g, 'coop.adventure'))
        self.check(bool(g_caught), 'late-joining guest replays journal to Act 1 automatically',
                   detail=f"guest=({gs_lj.get('state')},{gs_lj.get('act')}) aapp={gs_lj.get('aapp')} paired={gs_lj.get('paired')}")

        # 5. Host triggers Victory (state=5), verify guest receives Victory
        safe_call(self.h, 'coop.adventure state 5')
        both_win = self.wait_until(
            lambda: parse_adv_status(safe_call(self.h, 'coop.adventure')).get('state') == 5
            and parse_adv_status(safe_call(self.g, 'coop.adventure')).get('state') == 5,
            15, step=0.5,
        )
        self.check(bool(both_win), 'host victory (state=5) propagates to late-joined guest')

        self.collect_health_metrics()


def run_one_scenario_worker(scenario_name, lane_num, run_dir):
    """Run one scenario in a fresh subprocess with SPORE_LANE=lane_num so lane.py binds cleanly."""
    cmd = [
        sys.executable, str(Path(__file__).resolve()),
        '--_worker', scenario_name,
        '--_out-dir', str(run_dir),
    ]
    env = os.environ.copy()
    env['SPORE_LANE'] = str(lane_num)
    log_path = Path(run_dir) / f'{scenario_name}.log'
    t0 = time.monotonic()
    with open(log_path, 'w', encoding='utf-8') as lf:
        p = subprocess.run(cmd, env=env, stdout=lf, stderr=subprocess.STDOUT, timeout=720)
    dt = time.monotonic() - t0
    res_file = Path(run_dir) / f'{scenario_name}.result.json'
    if res_file.is_file():
        data = json.loads(res_file.read_text(encoding='utf-8'))
        data['lane'] = lane_num
        data['elapsed_s'] = round(dt, 1)
        data['rc'] = p.returncode
        return data
    return {
        'scenario': scenario_name,
        'lane': lane_num,
        'verdict': 'CRASH',
        'elapsed_s': round(dt, 1),
        'rc': p.returncode,
        'checks': [{'ok': False, 'label': 'worker produced result JSON', 'detail': f'rc={p.returncode}', 'severity': 'blocker'}],
        'notes': [],
        'metrics': {},
    }


def write_report(run_dir, results):
    md = [
        f'# Galactic Adventures Playability Lab Report ({run_dir.name})',
        '',
        '| Scenario | Lane | Time (s) | Verdict | Passed | Failed (Blocker) | Failed (Warn) | Faults (H/G) | MTU Drops (H/G) |',
        '|---|---|---|---|---|---|---|---|---|',
    ]
    for r in results:
        cks = r.get('checks', [])
        ok_n = sum(1 for c in cks if c['ok'])
        blk_n = sum(1 for c in cks if not c['ok'] and c['severity'] == 'blocker')
        wrn_n = sum(1 for c in cks if not c['ok'] and c['severity'] == 'warn')
        m = r.get('metrics', {})
        hf, gf = m.get('host_faults', '?'), m.get('guest_faults', '?')
        hd = (m.get('host_unreliable_drops') or [0])[0]
        gd = (m.get('guest_unreliable_drops') or [0])[0]
        md.append(f"| `{r['scenario']}` | {r['lane']} | {r['elapsed_s']} | **{r['verdict']}** | {ok_n}/{len(cks)} | {blk_n} | {wrn_n} | {hf}/{gf} | {hd}/{gd} |")

    md.append('')
    for r in results:
        md.append(f"## {r['scenario']} ({r['verdict']}, {r['elapsed_s']}s)")
        for c in r.get('checks', []):
            tag = 'PASS' if c['ok'] else ('WARN' if c['severity'] == 'warn' else 'FAIL')
            det = f" ({c['detail']})" if c.get('detail') else ''
            md.append(f"- **[{tag}]** {c['label']}{det}")
        for n in r.get('notes', []):
            md.append(f"- *Note:* {n}")
        md.append('')

    report_path = run_dir / 'report.md'
    report_path.write_text('\n'.join(md), encoding='utf-8')
    (run_dir / 'results.json').write_text(json.dumps(results, indent=2), encoding='utf-8')
    return report_path


def main():
    ap = argparse.ArgumentParser(description='Galactic Adventures Playability Lab')
    ap.add_argument('--lanes', default='2,3,4', help='Comma-separated Wine Lab lane numbers (e.g. 2,3,4)')
    ap.add_argument('--scenarios', default='all', help='Comma-separated scenario names or "all"')
    ap.add_argument('--list', action='store_true', help='List available scenarios and stock adventures')
    ap.add_argument('--_worker', help=argparse.SUPPRESS)
    ap.add_argument('--_out-dir', help=argparse.SUPPRESS)
    args = ap.parse_args()

    if args.list:
        print('Scenarios:')
        for s in ALL_SCENARIOS:
            print(f'  {s}')
        print('\nStock adventures:')
        for k, (hx, desc) in ADVENTURES.items():
            print(f'  {k:16s} 0x{hx}  {desc}')
        return 0

    if args._worker:
        ctx = ScenarioContext(args._worker, args._out_dir)
        fn = getattr(ctx, f'run_{args._worker}')
        try:
            fn()
        except Exception as e:  # noqa: BLE001
            import traceback
            ctx.check(False, 'scenario completed without unhandled exception', detail=str(e))
            ctx.log(traceback.format_exc())
            try:
                ctx.collect_health_metrics(label='exc_')
            except Exception:  # noqa: BLE001
                pass
        finally:
            ctx.save_artifacts()
        out = {
            'scenario': args._worker,
            'verdict': ctx.verdict(),
            'checks': ctx.checks,
            'notes': ctx.notes,
            'metrics': ctx.metrics,
        }
        (Path(args._out_dir) / f'{args._worker}.result.json').write_text(json.dumps(out, indent=2), encoding='utf-8')
        return 0 if out['verdict'] in ('PLAYABLE', 'DEGRADED') else 1

    lanes = [int(x.strip()) for x in args.lanes.split(',') if x.strip()]
    scenarios = ALL_SCENARIOS if args.scenarios == 'all' else [s.strip() for s in args.scenarios.split(',') if s.strip()]
    for s in scenarios:
        if s not in ALL_SCENARIOS:
            print(f'Unknown scenario: {s}', file=sys.stderr)
            return 2

    ts = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    run_dir = ROOT / 'out' / 'ga-lab' / ts
    run_dir.mkdir(parents=True, exist_ok=True)
    print(f'GA Playability Lab run {ts}: {len(scenarios)} scenarios on lanes {lanes} -> {run_dir}', flush=True)

    # Queue scenarios across the lane pool so each lane runs one scenario at a time
    import queue
    lane_q = queue.Queue()
    for ln in lanes:
        lane_q.put(ln)

    def run_on_pool(sc):
        ln = lane_q.get()
        try:
            print(f'  START {sc} on lane {ln}', flush=True)
            res = run_one_scenario_worker(sc, ln, run_dir)
            print(f'  DONE  {sc:28s} lane {ln}  {res["elapsed_s"]:5.1f}s  {res["verdict"]}', flush=True)
            return res
        finally:
            lane_q.put(ln)

    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(lanes)) as ex:
        futs = [ex.submit(run_on_pool, sc) for sc in scenarios]
        for f in futs:
            results.append(f.result())

    # Preserve scenario order
    order = {s: i for i, s in enumerate(scenarios)}
    results.sort(key=lambda r: order.get(r['scenario'], 999))
    report = write_report(run_dir, results)
    print(f'\nReport written to {report}\n', flush=True)
    print(report.read_text(encoding='utf-8'), flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
