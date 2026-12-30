#!/usr/bin/env python3
"""Test lab: runs the automated tests on several lanes at once (docs/10-dev-pipeline.md).

  lab.py lanes 3                       create lanes 2..3 (lane 1 = the real install)
  lab.py run smoke --lanes 3           build, then the smoke suite on lanes 1..3
  lab.py run full --lanes 3 --branch feat/x   the same for a branch (its own worktree + build)
  lab.py run tribe_play,select         chosen tests (names: tools/tests/suite.py)
  lab.py reload --lane 2               build, deploy and hot-reload coop.dll in the lane's running games
  lab.py run tribe_play --repeat 6 --retry 0   hunt a flaky bug: 6 runs, no retries
  lab.py run nightly --quick           intermediate runs: the long play scenarios shortened (suite.py quick=,
                                       docs/06-testing.md#testing-lab-speed); never for the release rule
  lab.py coverage [--days 7]           every suite test with its last run (main + worktrees), never-run ones
  lab.py coverage --commit <rev> --require smoke,full,multi   the release rule (docs/06-testing.md#testing-release-rule)
  lab.py fixcheck                      "SPORE_FIX_OFF=x fails" claims of suite.py against recorded FAIL runs
  lab.py fixcheck --retire [--upto 0.7.9] [--all]   the fix switches that may retire, with their evidence (B1)
  lab.py gates [out/lab dirs]          the log gates over recorded results, report only (tools/loggates.py)
  lab.py flaky [--branch 'rel/*']      the flake ledger over every worktree's results (twins left out; tools/labverdict.py)
  lab.py impact --why [--base rev]     the tests a change can break (tools/labimpact.py); `run impact` runs them
  lab.py run X --repeat 20 [--until clear|fail|all]   stops once the verdict is clear, prints the rate
  lab.py run campaign_segment --segment <run>         a failed campaign's segment again, from its save
  lab.py kill [--lane N ... | --upto N | --lanes 2,3] [--include-lane-1]
                                       stop the games of lanes 2..10, of lane N, of lanes 2..N or of a list
                                       (lane 1: only with --include-lane-1, its test games only)

A lane runs one test at a time. Warm tests reuse the lane's running games (SPORE_WARM=1,
twoinst.start: ~10 s instead of ~40 s); after a failure the lane restarts cold. A test that dies
without a RESULT line (harness trouble: start, timeout) is retried once cold and marked flaky
when it passes then; a test that printed RESULT: FAIL is a failure, never retried (BUG-0073).
A test also fails when a game of its lane wrote a crash / hang report while it ran or in the
seconds after it, a game died right after it, or its log shows a non-zero fault count
(BUG-0036, BUG-0042; suite.py reports=True for tests that make them on purpose), or when the games'
own logs written during it break a log gate (tools/loggates.py: sync-check MISMATCH, a hitch over
2 s in play, address space running low or lost by the minute; suite.py gates= / allow=;
SPORE_GATES=report: report only, off: none). RESULT: INCONCLUSIVE
(or RESULT: SKIP) is INCONCLUSIVE, never a pass (BUG-0100); three in a row fail (A15,
docs/06-testing.md#testing-lab-verdicts). A timeout kills the test's whole process group (BUG-0052).
Exclusive tests run at the end, alone. Results: out/lab/<run>/ (one log per test, results.json,
summary.md).
"""
import argparse
import datetime
import glob
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import traceback

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'tests'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import suite  # noqa: E402
import loggates  # noqa: E402
import labbudget  # noqa: E402
import labverdict  # noqa: E402 (verdicts, reasons, the flaky ledger, the repeat rule)

TIMEOUT = 1800
AFTER = 5.0  # seconds after a test in which a game of its lane may still crash or die (BUG-0036)
REPORTS = ('crash-*.txt', 'crash-*.dmp', 'report-*.txt')  # SporeKit's crash / hang reports (sporekit/diag.cpp)


def git(*a, cwd=None):
    return subprocess.run(['git', *a], cwd=cwd or ROOT, capture_output=True, text=True, check=True).stdout.strip()


def worktree(branch):
    """the checkout of a branch: the main one if it is checked out there, else a worktree next to it.
    The branch line of a worktree must match exactly: fix/cell is not fix/cell-meat (BUG-0048)"""
    if git('branch', '--show-current') == branch:
        return ROOT
    for block in git('worktree', 'list', '--porcelain').split('\n\n'):
        lines = block.split('\n')
        if f'branch refs/heads/{branch}' in lines:
            return lines[0].split(' ', 1)[1]
    path = os.path.join(os.path.dirname(ROOT), 'SporeCoop-wt', branch.replace('/', '-'))
    git('worktree', 'add', path, branch)
    return path


def spore(tree, lane, *a, check=False):
    env = dict(os.environ, SPORE_LANE=str(lane))
    return subprocess.run([os.path.join(tree, 'tools', 'spore.sh'), *a], env=env, capture_output=True, text=True,
                          check=check)


def build(tree):
    r = subprocess.run(['make', '-j16'], cwd=tree, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout[-3000:], r.stderr[-3000:])
        sys.exit('build failed')


def ensure_lanes(lanes):
    for lane in lanes:
        if lane < 2:
            continue
        print(spore(ROOT, 1, 'lane', 'create', str(lane), check=True).stdout.strip())


def lane_game(lane):
    main = os.path.dirname(os.path.dirname(git('rev-parse', '--path-format=absolute', '--git-common-dir')))
    return main if lane == 1 else os.path.join(os.path.dirname(main), 'SPORE-lab', f'lane{lane}')


def game_logs(lane):
    """{who: the game log} of a lane's instances (the extra guests of a 4-player test: 20+N, 30+N; BUG-0266)"""
    logs = os.path.join(lane_game(lane), 'SporebinEP1', 'mods', 'logs')
    return {who: os.path.join(logs, 'sporekit.log' if inst == 1 else f'sporekit.{inst}.log')
            for inst, who in ((2 * lane - 1, 'host'), (2 * lane, 'guest'), (20 + lane, 'extra1'), (30 + lane, 'extra2'))}


def test_logs(lane, since):
    """the game logs a test of the lane wrote: host and guest, an extra guest's only when written since
    the test started (2 s: the kernel's coarse file clock)"""
    return {who: src for who, src in game_logs(lane).items()
            if os.path.exists(src) and (who in ('host', 'guest') or os.path.getmtime(src) >= since - 2)}


def save_game_logs(lane, logdir, name, since=0.0):
    """the games' own logs (SporeKit + mods) next to the test log: the next start overwrites them"""
    for who, src in test_logs(lane, since).items():
        shutil.copy(src, os.path.join(logdir, f'{name}.{who}.game.log'))


GATES_MODE = os.environ.get('SPORE_GATES', 'fail')  # fail | report | off (docs/06-testing.md#testing-log-gates)


def log_gates(t, lane, text, marks, since):
    """(fails, notes, marks) of the log gates over the lines the lane's games wrote during the test:
    from the offsets taken at its start (a game started again during it: its whole new log)"""
    cfg = t.get('gates') or {}
    if GATES_MODE == 'off' or t.get('gates') is suite.NO_GAME or set(loggates.GATES) <= set(cfg.get('off', ())):
        return [], [], {}
    logs = test_logs(lane, since)
    try:
        fails, notes, _ = loggates.check_logs(logs, cfg, list(t.get('allow') or []) + suite.ALLOW_ALL, text,
                                              {w: marks.get(w) for w in logs})
    except Exception as e:  # noqa: BLE001 (a broken gate must not lose the run; it is said)
        return [], [f'log gates: error {e!r}'], marks
    if GATES_MODE == 'report':
        notes = [f'report only (SPORE_GATES=report): {f[len("FAIL lab: "):]}' for f in fails] + notes
        fails = []
    return fails, notes, marks


def visual_audit_test(logdir, name):
    """Run deterministic visual checks over `<logdir>/frames/<name>/` (blank/corrupt/frozen frames)."""
    fdir = os.path.join(logdir, 'frames', name)
    if not os.path.isdir(fdir):
        return None
    try:
        import visual_audit
    except ImportError:
        return None
    shots = []
    for root, _, files in os.walk(fdir):
        for fn in sorted(files):
            if not fn.lower().endswith(('.png', '.jpg', '.jpeg')) or fn.startswith('contact_'):
                continue
            full = os.path.join(root, fn)
            try:
                st = os.stat(full)
            except OSError:
                continue
            m = visual_audit.RE_SHOT_NAME.match(fn)
            if m:
                seq, player = int(m.group(1)), m.group(2)
            else:
                low = fn.lower()
                seq = 0
                player = 'guest1' if 'guest' in low else ('host' if 'host' in low else 'frame')
            shots.append(dict(path=full, rel=os.path.relpath(full, logdir), name=fn,
                              seq=seq, player=player, mtime=st.st_mtime))
    if not shots:
        return None
    shots.sort(key=lambda s: (s['mtime'], s['seq'], s['name']))
    corrupt, blank_or_black, frozen_streaks = [], [], []
    by_player = {}
    for s in shots:
        m = visual_audit._image_metrics(s['path'])
        s['metrics'] = m
        by_player.setdefault(s['player'], []).append(s)
        if not m['ok']:
            corrupt.append(f"{s['rel']}: {m.get('error', 'unreadable')}")
        elif visual_audit.HAS_PIL and (m['mean_luma'] < 6.0 or m['std_luma'] < 2.5):
            blank_or_black.append(
                f"{s['rel']} (mean={m['mean_luma']:.1f}, std={m['std_luma']:.1f}, {m['w']}x{m['h']})"
            )
    if visual_audit.HAS_PIL:
        for p, plist in sorted(by_player.items()):
            streak, streak_start = 1, None
            for i in range(1, len(plist)):
                d = visual_audit._thumb_diff_pct(plist[i - 1]['metrics']['thumb'], plist[i]['metrics']['thumb'])
                if 0.0 <= d < 0.4:
                    if streak == 1:
                        streak_start = plist[i - 1]['name']
                    streak += 1
                else:
                    if streak >= 3:
                        frozen_streaks.append(f"{p}: {streak} nearly identical frames ({streak_start} .. {plist[i - 1]['name']})")
                    streak, streak_start = 1, None
            if streak >= 3 and plist:
                frozen_streaks.append(f"{p}: {streak} nearly identical frames ({streak_start} .. {plist[-1]['name']})")
    flags = []
    if corrupt:
        flags.append(f'{len(corrupt)} corrupt frame(s)')
    if blank_or_black:
        flags.append(f'{len(blank_or_black)} blank/black frame(s)')
    if frozen_streaks:
        flags.append(f'{len(frozen_streaks)} frozen streak(s)')
    return dict(total_shots=len(shots), corrupt=corrupt, blank_or_black=blank_or_black,
                frozen_streaks=frozen_streaks, flags=flags)


def post_run_audit_lines(logdir, results):
    """Build a concise '## Log & Visual Audit' section for summary.md using log_audit.py and visual_audit.py."""
    log_sec, vis_sec = [], []
    try:
        import log_audit
        logs = log_audit.discover_logs(logdir)
        if logs:
            audit = log_audit.analyze_log_files(logs)
            per = audit.get('per_player') or {}
            unrel_big = sum(d['unreliable_too_big'] for d in per.values())
            skipped = sum(len(d['skipped_models']) for d in per.values())
            guards = sum(sum(d['guard_hits'].values()) for d in per.values())
            paused30 = sum(d['paused_streaks_over_30s'] for d in per.values())
            hidden = {lbl: d['max_partner_hidden_streak'] for lbl, d in per.items()
                      if d['max_partner_hidden_streak'] >= 3}
            frees = [d['mem_summary']['min_free_mb'] for d in per.values() if d.get('mem_summary')]
            blks = [d['mem_summary']['min_block_mb'] for d in per.values()
                    if d.get('mem_summary') and d['mem_summary']['min_block_mb'] >= 0]
            min_free = f'{min(frees)} MB' if frees else 'n/a'
            min_blk = f'{min(blks)} MB' if blks else 'n/a'
            hidden_s = f'{len(hidden)} log(s) (max {max(hidden.values())} traces)' if hidden else '0'
            log_sec.append(
                f'- Game logs audited: **{len(per)}** | `unreliable_too_big`={unrel_big}, '
                f'`skipped_models`={skipped}, `guard_hits`={guards}, '
                f'`paused_streaks_over_30s`={paused30}, `partner_hidden_streaks`={hidden_s}, '
                f'`min_free_mb`={min_free}, `min_block_mb`={min_blk}'
            )
            flagged = [(lbl, d['flags']) for lbl, d in sorted(per.items()) if d['flags']]
            for lbl, fl in flagged[:10]:
                log_sec.append(f'  - `{lbl}`: {"; ".join(fl[:4])}')
            if len(flagged) > 10:
                log_sec.append(f'  - ... and {len(flagged) - 10} more flagged log(s)')
    except ImportError:
        pass
    except Exception as e:  # noqa: BLE001 (audit report must not lose the run)
        log_sec.append(f'- Log audit error: `{e!r}`')
    try:
        import visual_audit
        if os.path.isdir(os.path.join(logdir, 'frames')):
            va = visual_audit.audit_run_visuals(logdir, make_sheets=False)
            if va and va['total_shots'] > 0:
                vis_sec.append(
                    f'- Frames audited: **{va["total_shots"]}** | '
                    f'corrupt={len(va["corrupt"])}, blank/black={len(va["blank_or_black"])}, '
                    f'frozen_streaks={len(va["frozen_streaks"])}'
                )
                for item in va['corrupt'][:6]:
                    vis_sec.append(f'  - corrupt: `{item}`')
                for item in va['blank_or_black'][:6]:
                    vis_sec.append(f'  - blank/black: `{item}`')
                for item in va['frozen_streaks'][:6]:
                    vis_sec.append(f'  - frozen: {item}')
    except ImportError:
        pass
    except Exception as e:  # noqa: BLE001
        vis_sec.append(f'- Visual audit error: `{e!r}`')
    if not (log_sec or vis_sec):
        return []
    return ['', '## Log & Visual Audit', ''] + log_sec + vis_sec


def preflight():
    """the machine can start games: the Flatpak document portal (its FUSE mount) is needed by every
    Bottles launch; it vanished once for minutes (2026-10-22) and every start failed"""
    doc = f'/run/user/{os.getuid()}/doc/by-app/com.usebottles.bottles'
    if os.path.isdir(doc):
        return True
    print('  (environment: the document portal is gone - restarting it)', flush=True)
    subprocess.run(['systemctl', '--user', 'restart', 'xdg-document-portal'], capture_output=True)
    for _ in range(20):
        time.sleep(0.5)
        if os.path.isdir(doc):
            return True
    return False


def report_files(lane):
    """SporeKit's crash and hang reports in the lane's log folder"""
    import glob
    logs = os.path.join(lane_game(lane), 'SporebinEP1', 'mods', 'logs')
    return {p for pat in REPORTS for p in glob.glob(os.path.join(logs, pat))}


def test_game_report(lane, path):
    """does a new report count against the lane's test? Lane 1's folder is also the owner's own
    install: a report whose `run:` line says instance 1 without a test profile is the owner's Spore
    (BUG-0249). Without the line (an older SporeKit, a minidump) it counts: fail closed."""
    if lane != 1:
        return True
    if path.endswith('.dmp'):
        txt = path[:-4] + '.txt'
        if not os.path.exists(txt):
            return True
        path = txt
    try:
        text = open(path, errors='replace').read(64 << 10)
    except OSError:
        return True
    m = re.search(r'^run: instance (\d+), profile (set|own)', text, re.M)
    return not m or m.group(2) == 'set' or int(m.group(1)) > 1


def free_lane_lock(lane):
    """the BUG-0211 lane lock of update_check.py (the same path)"""
    return os.path.join(os.path.dirname(lane_game(lane)), f'.update_check-lane{lane}.lock')


_lane_locks = []  # BUG-1070: the open lock files of this process's run (held until the process ends)


def lane_run_lock(lane):
    """BUG-1070: the lock a lab run holds on each of its lanes for its whole life (next to the lane's game)"""
    return os.path.join(os.path.dirname(lane_game(lane)), f'.lab-run-lane{lane}.lock')


def release_lanes():
    """Release all per-lane flocks currently held by this lab process."""
    for f in _lane_locks:
        try:
            f.close()
        except OSError:
            pass
    _lane_locks.clear()


def take_lanes(lanes, run_id):
    """BUG-1070: a run's lanes are its own. A second run started on a lane that another run still uses ended
    that run's games with its start-of-run `spore.sh kill` (lab 20261113-052132: the host's game gone 7 s into
    Tribe, no crash report, both games' processes ended the second 20261113-054031-2 started on lane 7).
    Takes an exclusive flock per lane (released by the kernel when the process ends or via release_lanes());
    a lane held by another run: (None, lane, holder). The old behaviour (no lock): SPORE_LAB_NO_LANE_LOCK=1 (self-test)."""
    import fcntl
    release_lanes()
    if os.environ.get('SPORE_LAB_NO_LANE_LOCK') == '1':
        return []
    for lane in lanes:
        path = lane_run_lock(lane)
        f = open(path, 'a+')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            f.seek(0)
            holder = f.read().strip() or 'unknown'
            f.close()
            release_lanes()
            return None, lane, holder
        f.seek(0)
        f.truncate()
        f.write(f'run {run_id} pid {os.getpid()} since {datetime.datetime.now():%H:%M:%S}\n')
        f.flush()
        _lane_locks.append(f)
    return list(lanes)


def free_lane_watch(text):
    """(lane, since) of a uses_free_lane test's `LAB-WATCH lane=N since=T` line, or None"""
    m = re.search(r'^LAB-WATCH lane=(\d+) since=([\d.]+)', text, re.M)
    return (int(m.group(1)), float(m.group(2))) if m else None


def lane_alive(lane):
    """{instance: answers its console} for the two games of a lane"""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from sporectl import Console
    alive = {}
    for inst in (2 * lane - 1, 2 * lane):
        try:
            alive[inst] = bool(Console(inst, timeout=5).call('ping')['ok'])
        except (OSError, ValueError):
            alive[inst] = False
    return alive


_procs, _procs_lock = set(), threading.Lock()  # process groups of the running tests (Ctrl+C kills them)
_stopping = threading.Event()  # set by an interrupt: no new test starts (BUG-0250)


def kill_group(p):
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


def run_cmd(cmd, tree, env, f, timeout, lane=0, mem=None):
    """the test in its own session: a timeout kills its whole process group, not only /bin/sh
    (dash does not exec the command, the test would go on driving the lane: BUG-0052)"""
    p = subprocess.Popen(cmd, shell=True, cwd=tree, env=env, stdout=f, stderr=subprocess.STDOUT,
                         start_new_session=True)
    with _procs_lock:
        _procs.add(p)
        if _stopping.is_set():  # an interrupt came while it started (BUG-0250)
            kill_group(p)
    ms = MemSampler(p, lane)  # BUG-0916
    ms.start()
    try:
        rc = p.wait(timeout=timeout)
        if ms.over:
            f.write(f'\nLAB: MEMORY {ms.over}\n')
        return rc
    except subprocess.TimeoutExpired:
        kill_group(p)
        p.wait()
        f.write('\nLAB: TIMEOUT\n')
        return -9
    except KeyboardInterrupt:  # Ctrl+C / SIGTERM while this thread waits (the exclusive phase, BUG-0250)
        kill_group(p)
        p.wait()
        raise
    finally:
        if mem is not None:
            mem.update(ms.result())
        else:
            ms.stop_ev.set()
        with _procs_lock:
            _procs.discard(p)


def fault_count(line):
    m = re.search(r'\bfaults: total faults: (\d+)', line)
    return int(m.group(1)) if m else 0


# BUG-0663 (docs/06-testing.md#testing-xwayland-saturation): every lane's games draw through the one Xwayland of the
# headless shell; over ~90 % of a core it is saturated and the games of the heaviest stage starve (2-9 fps, "the
# console stopped answering"), whatever the mod does. Each test samples that Xwayland's CPU every 10 s; a failed test
# whose busiest window reached XW_LOAD is marked "(load)" in the summary with the numbers (still a failure: rerun it on
# a quiet machine before reading it as the mod's). SPORE_LAB_XWAYLAND=0: no sampling.
XW_LOAD = 0.9
XW_STEP = 10.0


def headless_xwayland(lane=None):
    """pid of the Xwayland that serves the headless shell lane `lane` draws on (A16, BUG-1113: one of
    SPORE_HEADLESS_DISPLAYS shells, labbudget.display_name; without a lane the first shell), or None"""
    got = labbudget.xwaylands().get(labbudget.display_name(lane or 1))
    return got[0] if got else None


def proc_ticks(pid):
    try:
        f = open(f'/proc/{pid}/stat').read().rsplit(')', 1)[1].split()
        return int(f[11]) + int(f[12])  # utime + stime
    except (OSError, IndexError, ValueError):
        return None


class XwSampler(threading.Thread):
    """the headless Xwayland's share of one core: the whole test and its busiest XW_STEP window"""
    def __init__(self, lane=None):
        super().__init__(daemon=True)
        self.display = labbudget.display_name(lane or 1)
        self.pid = headless_xwayland(lane) if os.environ.get('SPORE_LAB_XWAYLAND', '1') != '0' else None
        self.hz = os.sysconf('SC_CLK_TCK')
        self.stop_ev = threading.Event()
        self.first = self.last = None
        self.peak = 0.0

    def run(self):
        if not self.pid:
            return
        t, k = time.time(), proc_ticks(self.pid)
        self.first = (t, k)
        while k is not None and not self.stop_ev.wait(XW_STEP):
            t2, k2 = time.time(), proc_ticks(self.pid)
            if k2 is None:
                break
            self.peak = max(self.peak, (k2 - k) / self.hz / max(t2 - t, 1e-3))
            t, k = t2, k2
            self.last = (t, k)

    def result(self):
        self.stop_ev.set()
        self.join(2)
        if not self.first or not self.last or self.first[1] is None:
            return None
        avg = (self.last[1] - self.first[1]) / self.hz / max(self.last[0] - self.first[0], 1e-3)
        return {'avg': round(avg, 2), 'peak': round(self.peak, 2), 'display': self.display}


# BUG-0916 (docs/06-testing.md#testing-lab-memory): a test script (the python3 that drives the games) needs 25-150 MB.
# One that grows without bound (a paging loop that never ended: 17 GB in minutes, four of them took the machine's 62 GB)
# is killed at SCRIPT_RSS_MB and fails with a clear line; every result carries the script's and the lane's games' peak
# RSS and the lowest MemAvailable seen. SPORE_LAB_SCRIPT_RSS_MB=0: no limit (the peaks are still recorded).
SCRIPT_RSS_MB = float(os.environ.get('SPORE_LAB_SCRIPT_RSS_MB', '2048') or 0)
MEM_STEP = 2.0
# The memory gate: a test starts only when, with its games at their full size (MEM_GAME_GB each, suite.games(t) of
# them) and the games of the run's tests started in the last MEM_RAMP seconds grown to theirs, MemAvailable stays over
# MEM_FLOOR_GB. Otherwise it waits (other tests of the run end, other work frees memory); after MEM_WAIT seconds with
# no test of this run running it fails as not started. SPORE_LAB_MEM_FLOOR_GB=0: no gate.
# MEM_GAME_GB: measured 2026-11-11, a game of a 4-player campaign: 0.5 GB RSS in Cell, 0.8 GB in Space after 80 min;
# MemAvailable rose by 3.9 GB when the campaign's four games ended (the games, their Wine helpers, GPU buffers in RAM).
MEM_GAME_GB = float(os.environ.get('SPORE_LAB_GAME_GB', '1.0') or 0)
MEM_FLOOR_GB = float(os.environ.get('SPORE_LAB_MEM_FLOOR_GB', '8') or 0)
MEM_RAMP = 900.0
MEM_WAIT = float(os.environ.get('SPORE_LAB_MEM_WAIT', '1800') or 0)
MEM_POLL = 10.0
# BUG-1332: the reservation. A test that waits for memory MEM_RESERVE seconds or more has the right of way: no other
# test of the run starts (on any lane) until it fits; several such tests start in the order they began to wait. Without
# it a 4-game campaign never fitted while the other lanes kept starting their 2-game tests (each admitted into the
# room the campaign waited for): lanes 5 and 7 of the 0.7.16 final check (lab 20261119-214823) waited 5.4 h and 6.0 h
# for their first test. A test held back only by the reservation (it would fit) never fails as "not started".
# SPORE_LAB_MEM_RESERVE=0: no reservation (the old gate, the self-test's twin).
MEM_RESERVE = float(os.environ.get('SPORE_LAB_MEM_RESERVE', '300') or 0)


def mem_available_gb():
    try:
        with open('/proc/meminfo') as f:
            for ln in f:
                if ln.startswith('MemAvailable:'):
                    return int(ln.split()[1]) / 1048576
    except (OSError, ValueError, IndexError):
        pass
    return None


def _rss_kb(pid):
    try:
        with open(f'/proc/{pid}/statm') as f:
            return int(f.read().split()[1]) * (os.sysconf('SC_PAGE_SIZE') // 1024)
    except (OSError, ValueError, IndexError):
        return 0


def session_scripts(sid):
    """{pid: (rss kB, command)} of the python processes in the test's session (the test script and its helpers;
    the games are Wine processes, not counted here)"""
    out = {}
    for d in os.listdir('/proc'):
        if not d.isdigit():
            continue
        try:
            stat = open(f'/proc/{d}/stat').read()
            comm = stat[stat.index('(') + 1:stat.rindex(')')]
            if not comm.startswith('python') or int(stat.rsplit(')', 1)[1].split()[3]) != sid:
                continue
            cmd = open(f'/proc/{d}/cmdline', 'rb').read().replace(b'\0', b' ').decode('utf-8', 'replace').strip()
        except (OSError, ValueError, IndexError):
            continue
        out[int(d)] = (_rss_kb(d), cmd[:160])
    return out


def lane_games_rss(lane):
    """(count, RSS kB in all) of the SporeApp.exe processes whose working directory is the lane's game folder"""
    try:
        pids = subprocess.run(['pgrep', '-x', 'SporeApp.exe'], capture_output=True, text=True).stdout.split()
        game = os.path.realpath(lane_game(lane))
    except Exception:  # noqa: BLE001 (a number for the record, never the test's failure)
        return 0, 0
    n = kb = 0
    for pid in pids:
        try:
            cwd = os.readlink(f'/proc/{pid}/cwd')
        except OSError:
            continue
        if cwd == game or cwd.startswith(game + os.sep):
            n += 1
            kb += _rss_kb(pid)
    return n, kb


class MemSampler(threading.Thread):
    """the test script's memory while it runs: the peak RSS of a python process of its session, the peak of the
    lane's games, the lowest MemAvailable; over SCRIPT_RSS_MB the test's process group is killed (self.over)"""
    def __init__(self, proc, lane, limit_mb=None):
        super().__init__(daemon=True)
        self.proc, self.lane = proc, lane
        self.limit = SCRIPT_RSS_MB if limit_mb is None else limit_mb
        self.stop_ev = threading.Event()
        self.peak_kb, self.peak_cmd, self.over = 0, '', None
        self.games_kb, self.games_n, self.avail_min = 0, 0, None

    def sample(self):
        for pid, (kb, cmd) in session_scripts(self.proc.pid).items():
            if kb > self.peak_kb:
                self.peak_kb, self.peak_cmd = kb, cmd
        if self.limit and self.peak_kb > self.limit * 1024 and self.over is None:
            self.over = (f'the test script used {self.peak_kb // 1024} MB of memory (limit {self.limit:.0f} MB, '
                         f'SPORE_LAB_SCRIPT_RSS_MB): killed. Its python3: {self.peak_cmd}')
            kill_group(self.proc)
            return
        if self.lane:
            n, kb = lane_games_rss(self.lane)
            if kb > self.games_kb:
                self.games_kb, self.games_n = kb, n
        av = mem_available_gb()
        if av is not None:
            self.avail_min = av if self.avail_min is None else min(self.avail_min, av)

    def run(self):
        while not self.stop_ev.wait(MEM_STEP) and self.over is None:
            try:
                self.sample()
            except Exception:  # noqa: BLE001 (the sampler must not end a test)
                pass

    def result(self):
        self.stop_ev.set()
        self.join(5)
        return dict(script_rss_mb=self.peak_kb // 1024, games_rss_mb=self.games_kb // 1024, games=self.games_n,
                    avail_min_gb=None if self.avail_min is None else round(self.avail_min, 1), over=self.over)


class MemGate:
    """the run's memory gate (see MEM_GAME_GB and MEM_RESERVE above)"""
    def __init__(self, out=print):
        self.lock = threading.Lock()
        self.held = []  # [start time, GB] of the run's running tests
        self.waiting = []  # [since, test name, GB] of the tests waiting for memory, in the order they began to wait
        self.out = out

    def pending(self, now):
        """GB the games of the tests started lately will still take (their share falls to 0 over MEM_RAMP)"""
        return sum(gb * max(0.0, 1.0 - (now - t0) / MEM_RAMP) for t0, gb in self.held)

    def reserved(self, now):
        """BUG-1332: the waiting test that has the right of way (the first to wait, once it waited MEM_RESERVE s), or
        None"""
        if MEM_RESERVE and self.waiting and now - self.waiting[0][0] >= MEM_RESERVE:
            return self.waiting[0]
        return None

    def admit(self, t, stopping=None):
        """a token to give back with release() once the test may start; None after an interrupt; a string (why)
        when it could not start"""
        need = suite.games(t) * MEM_GAME_GB
        if not MEM_FLOOR_GB or not need:
            return []
        t0, said, said_first, said_held = time.time(), False, False, None
        idle_since = None
        me = None
        try:
            while True:
                with self.lock:
                    av = mem_available_gb()
                    now = time.time()
                    pend = self.pending(now)
                    fits = av is None or av - pend - need >= MEM_FLOOR_GB
                    head = self.reserved(now)
                    behind = head is not None and head is not me
                    if fits and not behind:
                        tok = [now, need]
                        self.held.append(tok)
                        if me in self.waiting:
                            self.waiting.remove(me)
                        if said:
                            self.out(f'  (memory: {t["name"]} starts after {now - t0:.0f} s: {av:.1f} GB available)')
                        return tok
                    if me is None:
                        me = [now, t['name'], need]
                        self.waiting.append(me)
                    running = len(self.held)
                    head_name, head_since = (head[1], now - head[0]) if behind else (None, 0)
                why = (f'{av:.1f} GB available, {pend:.1f} GB for the games of tests just started, {need:.1f} GB for its '
                       f'own {suite.games(t)} games, {MEM_FLOOR_GB:.0f} GB to stay free (docs/06-testing.md#testing-lab-memory)')
                if not said and not fits:
                    said = True
                    self.out(f'  (memory: {t["name"]} waits: {why})')
                if head is me and not said_first:
                    said_first = True
                    self.out(f'  (memory: {t["name"]} has waited {now - t0:.0f} s: no other test starts until it fits, '
                             f'BUG-1332)')
                if behind and fits and said_held != head_name:
                    said, said_held = True, head_name
                    self.out(f'  (memory: {t["name"]} would fit but waits: {head_name} waits since {head_since:.0f} s '
                             f'and starts first, BUG-1332)')
                # only a test that does not fit itself fails as not started (one held back by the reservation never)
                idle_since = None if running or fits else (idle_since or now)
                if idle_since is not None and now - idle_since >= MEM_WAIT:
                    return f'FAIL lab: not started, too little memory after {now - t0:.0f} s: {why}'
                if stopping is not None and stopping.wait(MEM_POLL):
                    return None
                if stopping is None:
                    time.sleep(MEM_POLL)
        finally:
            if me is not None:
                with self.lock:
                    if me in self.waiting:
                        self.waiting.remove(me)

    def release(self, tok):
        with self.lock:
            if tok in self.held:
                self.held.remove(tok)


def run_one(t, lane, tree, logdir, warm, suffix=''):
    preflight()
    env = dict(os.environ, SPORE_LANE=str(lane), SPORE_WARM='1' if warm else '0', PYTHONUNBUFFERED='1',
               # the test's key frames go into the run folder (twoinst.keyframe, docs/06-testing.md#testing-key-frames)
               SPORE_LAB_RUN=os.path.abspath(logdir), SPORE_LAB_TEST=t['name'] + suffix)
    # a quick run's shortened test knows it (docs/06-testing.md#testing-lab-speed); every other test runs full length
    env['SPORE_LAB_QUICK'] = '1' if t.get('quick_run') else '0'
    # w49-warm twin checks: SPORE_LAB_FIXOFF="<test>=<switch>[,<switch>];..." switches fixes off for the named tests of
    # the run only (SPORE_FIX_OFF would switch them off for every test, so no test of the run could start warm)
    for part in filter(None, (x.strip() for x in os.environ.get('SPORE_LAB_FIXOFF', '').split(';'))):
        name, _, sw = part.partition('=')
        if name.strip() == t['name'].split('#')[0] and sw.strip():
            env['SPORE_FIX_OFF'] = sw.strip()
    if t.get('monitor') is not None:  # the invariant monitor's settings (tools/tests/monitor.py)
        env['SPORE_MONITOR'] = t['monitor'] if isinstance(t['monitor'], str) else json.dumps(t['monitor'])
    run_env = env
    log = os.path.join(logdir, t['name'] + suffix + '.log')
    t0 = time.time()
    reports0 = report_files(lane)
    marks0 = {who: loggates.log_marks(p) for who, p in game_logs(lane).items()}  # where the test's lines begin
    xw = XwSampler(lane)
    xw.start()
    with open(log, 'w') as f:
        f.write(f'# {t["cmd"]}  (lane {lane}, {"warm" if warm else "cold"})\n')
        f.flush()
        mem = {}
        rc = run_cmd(t['cmd'], tree, env, f, t.get('timeout') or TIMEOUT, lane, mem)
    xwl = xw.result()
    # a crash after the checks is still a crash (AGENTS.md 3, BUG-0036): a game that answered at the
    # end must still answer a few seconds later, and no new crash / hang report may appear
    alive0 = lane_alive(lane)
    time.sleep(AFTER if any(alive0.values()) else 1.0)
    alive1 = lane_alive(lane) if any(alive0.values()) else alive0
    died = [i for i, up in alive0.items() if up and not alive1.get(i)]
    new_reports = sorted(p for p in report_files(lane) - reports0 if test_game_report(lane, p))
    text = open(log, errors='replace').read().split('\n', 1)[-1]  # the test's output, not the '# cmd' line
    watched = ''
    # BUG-0249: a test that plays on the free lane outside the run is watched there from the moment
    # it held the lane's lock (before that, another run may own the lane: no snapshot)
    w = free_lane_watch(text) if t.get('uses_free_lane') else None
    if w and w[0] != lane:
        fl, since = w
        watched = f' (+{fl})'
        f0 = {i: up for i, up in lane_alive(fl).items() if i == 2 * fl - 1}
        if any(f0.values()):
            time.sleep(AFTER)
            f1 = lane_alive(fl)
            died += [i for i, up in f0.items() if up and not f1.get(i)]
        for p in sorted(report_files(fl)):
            try:
                # 2 s: file times come from the kernel's coarse clock, a bit behind time.time()
                if os.path.getmtime(p) >= since - 2 and test_game_report(fl, p):
                    new_reports.append(p)
            except OSError:
                pass
    save_game_logs(lane, logdir, t['name'] + suffix, t0)
    for p in new_reports:  # the next start of the lane may prune them
        try:
            shutil.copy(p, os.path.join(logdir, f'{t["name"]}{suffix}.{os.path.basename(p)}'))
        except OSError:
            pass
    has_result = 'RESULT:' in text or t['cmd'].startswith('make')
    # A15 (docs/06-testing.md#testing-lab-verdicts): RESULT: INCONCLUSIVE (or the older RESULT: SKIP) is INCONCLUSIVE,
    # never a pass; `skipped` stays in results.json for the tools that read it
    inc, inc_why = labverdict.output_verdict(text)
    skipped = inc == labverdict.INCONCLUSIVE
    faults = [l.strip() for l in text.splitlines() if ' faults: ' in l and 'total faults: 0' not in l]
    lab_fails, lab_notes = [], []
    if not t.get('reports'):
        lab_fails += [f'FAIL lab: instance {i} stopped answering after the test (crash after the checks?)'
                      for i in died]
        lab_fails += [f'FAIL lab: new report {os.path.basename(p)}' for p in new_reports]
        lab_fails += [f'FAIL lab: faults in the log: {l}' for l in faults if fault_count(l) > 0]
        # BUG-0623: a hook the mod could not make (two hooks of one function: the second fails and its fix is off)
        for gl in sorted(glob.glob(os.path.join(logdir, f'{t["name"]}{suffix}.*game.log'))):
            try:
                with open(gl, errors='replace') as f:
                    bad = sorted({m.group(1) for m in re.finditer(r'hook_create ([0-9A-Fa-f]+) failed: (MH_ERROR_\w+)', f.read())})
            except OSError:
                bad = []
            lab_fails += [f'FAIL lab: hook not made in {os.path.basename(gl)}: {a}' for a in bad]
    # BUG-0975 (feat/lab-speed): a game that dies in the warm reset of the next test (the state the test before left
    # killed it) made twoinst start cold and the test passed: no one saw the crash. It fails the test now, with the
    # lane's logs the restart moved to logs/previous
    # (a console that timed out is only said: a slow game, not proven gone; 19 such lines in the recorded runs, against
    # 27 lost games before, 25 of them in Cell tests)
    m = re.search(r'\(warm reset failed: (?!cold start)(.*?) ?\)$', text, re.M)
    lost = m and ('Errno' in m.group(1) or 'closed' in m.group(1))
    if m and not lost:
        lab_notes.append(f'warm reset: {m.group(1)[:80]} (a game too slow to answer: cold start)')
    if lost and not t.get('reports'):
        lab_fails.append(f'FAIL lab: the warm reset lost a game ({m.group(1)[:80]}): a crash in the state the test '
                         f'before left? (logs/previous copied as {t["name"]}{suffix}.previous.*)')
        prev = os.path.join(lane_game(lane), 'SporebinEP1', 'mods', 'logs', 'previous')
        for p in glob.glob(os.path.join(prev, 'sporekit*.log')):
            try:
                if os.path.getmtime(p) >= t0 - 2:
                    shutil.copy(p, os.path.join(logdir, f'{t["name"]}{suffix}.previous.{os.path.basename(p)}'))
            except OSError:
                pass
    gate_fails, gate_notes, _ = log_gates(t, lane, text, marks0, t0)
    vis = None
    try:
        vis = visual_audit_test(logdir, t['name'] + suffix)
    except Exception as e:  # noqa: BLE001
        lab_notes.append(f'visual audit: error {e!r}')
    if vis and vis['total_shots'] > 0:
        skip_vis_fail = bool(t.get('reports') or t.get('allow_blank_frames') or t.get('gates') is suite.NO_GAME
                             or GATES_MODE == 'off')
        for kind, items in (('corrupt', vis['corrupt']), ('blank/black', vis['blank_or_black'])):
            if not items:
                continue
            msg = f'visual audit: {len(items)} {kind} frame(s): {items[0]}'
            if skip_vis_fail:
                lab_notes.append(f'ignored {msg}')
            elif GATES_MODE == 'report':
                lab_notes.append(f'report only (SPORE_GATES=report): {msg}')
            else:
                gate_fails.append(f'FAIL lab: {msg}')
        if vis['frozen_streaks']:
            lab_notes.append(f'visual audit: {len(vis["frozen_streaks"])} frozen streak(s): {vis["frozen_streaks"][0]}')
    gate_notes = lab_notes + gate_notes
    lab_fails += gate_fails
    if mem.get('over'):  # BUG-0916: also for a test that makes reports on purpose
        lab_fails.insert(0, 'FAIL lab: ' + mem['over'])
    ok = rc == 0 and 'RESULT: FAIL' not in text and 'Traceback' not in text and has_result and not lab_fails
    # the machine, not the mod: the game did not even start
    env = not ok and labverdict.env_trouble(text)  # BUG-1379: the harness's own lines only
    m = re.search(r'\((both games ready|warm reset) in (\d+) s', text)
    load = bool(not ok and xwl and xwl['peak'] >= XW_LOAD)  # BUG-0663
    if load:
        lab_fails.append(f'LOAD lab: the headless Xwayland used {xwl["peak"]:.0%} of a core in the busiest {XW_STEP:.0f} s '
                         f'({xwl["avg"]:.0%} on average): saturated, the fps of this run are the machine\'s (BUG-0663)')
    return dict(name=t['name'], lane=lane, watched=watched, ok=ok, rc=rc, env=env, skipped=skipped and ok, xwayland=xwl, load=load,
                verdict=labverdict.FAIL if not ok else labverdict.INCONCLUSIVE if skipped else labverdict.PASS,
                inconclusive=skipped and ok, why=inc_why if skipped and ok else '',
                # A7: a twin run (a fix switched off, an old behaviour planted) is left out of the flaky ledger
                fix_off=run_env.get('SPORE_FIX_OFF', '').strip(), twin=labverdict.twin_env(run_env),
                segment=labverdict.segment_of(text),  # A6: a failed campaign's segment and its save
                quick=bool(t.get('quick_run')),
                mem={k: v for k, v in mem.items() if k != 'over'},
                harness=(not has_result or 'Traceback' in text) and not lab_fails,
                seconds=round(time.time() - t0), start=f'{m.group(1)} {m.group(2)} s' if m else '',
                fails=(lab_fails + labverdict.reasons(text, failed=not ok and not lab_fails))[:8],
                faults=faults, reports=[os.path.basename(p) for p in new_reports], died=died, log=log,
                gates=gate_fails + gate_notes, visual=vis, log_marks={w: m for w, m in marks0.items() if m})


def measured_seconds(dirs=None, keep=5):
    """{(test, quick): median seconds of its last `keep` passed runs} over the recorded runs (out/lab of the main
    checkout and of the worktrees): the scheduler's estimate (docs/06-testing.md#testing-lab-speed). The suite's
    `minutes` were rough (play_space 14 said, 13 taken; long_creature 60 said, 46 taken; unit 1 said, 6 taken)"""
    try:
        dirs = dirs if dirs is not None else loggates.lab_dirs(
            os.path.dirname(git('rev-parse', '--path-format=absolute', '--git-common-dir')))
        seen = {}
        for rundir, _, r in loggates.recorded(dirs):
            if r.get('ok') and not r.get('skipped') and r.get('seconds'):
                seen.setdefault((r['name'].split('#')[0], bool(r.get('quick'))), []).append(
                    (os.path.basename(rundir), r['seconds']))
    except Exception:  # noqa: BLE001 (an estimate: without it the suite's minutes)
        return {}
    out = {}
    for k, v in seen.items():
        last = sorted(x[1] for x in sorted(v)[-keep:])
        out[k] = last[len(last) // 2]
    return out


def expected_seconds(t, took):
    """how long a test of this run will take: its recorded median, else the suite's minutes"""
    return took.get((t['name'].split('#')[0], bool(t.get('quick_run')))) or t['minutes'] * 60


def new_run_dir(branch=None, now=None):
    """BUG-0353 / BUG-0362: a run directory of this run only. The id is the start time to the second (and the
    branch); a run started in the same second as another one (two lab processes at once) gets the next free
    suffix -2, -3, ... The directory is taken with os.mkdir, which fails when it exists, so two processes that
    race for one name never both get it. COOP_FIX-like switch for the self-test: SPORE_LAB_SHARED_RUNDIR=1
    keeps the old behaviour (one shared directory)."""
    base = os.path.join(ROOT, 'out', 'lab')
    os.makedirs(base, exist_ok=True)
    stamp = (now or datetime.datetime.now()).strftime('%Y%m%d-%H%M%S')
    tail = '-' + branch.replace('/', '-') if branch else ''
    if os.environ.get('SPORE_LAB_SHARED_RUNDIR') == '1':  # the old behaviour, for the self-test's FAIL case
        os.makedirs(os.path.join(base, stamp + tail), exist_ok=True)
        return stamp + tail, os.path.join(base, stamp + tail)
    # BUG-1177: the id is also taken in the repository (every worktree's lab writes out/lab of its own tree): two runs
    # started in one second from two trees got the same id (20261115-193631 in fix/w51-evolve and rel/0.7.15), and
    # their reports and tickets could not tell them apart. An O_EXCL file per id in <git common dir>/lab-run-ids;
    # SPORE_LAB_RUNID_TREE_ONLY=1: the old way (unique in this tree only), the self-test's FAIL case
    ids = None if os.environ.get('SPORE_LAB_RUNID_TREE_ONLY') == '1' else run_id_registry()
    for k in range(1, 1000):
        run_id = stamp + ('' if k == 1 else f'-{k}') + tail
        if ids:
            try:
                os.close(os.open(os.path.join(ids, run_id), os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o644))
            except FileExistsError:
                continue
        try:
            os.mkdir(os.path.join(base, run_id))
        except FileExistsError:
            continue
        return run_id, os.path.join(base, run_id)
    raise RuntimeError(f'lab: no free run directory for {stamp}{tail}')


def run_id_registry():
    """BUG-1177: the directory of the run ids taken in this repository (all worktrees), None outside git"""
    try:
        common = subprocess.run(['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'], cwd=ROOT,
                                capture_output=True, text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return None
    if not common or not os.path.isdir(common):
        return None
    d = os.path.join(common, 'lab-run-ids')
    try:
        os.makedirs(d, exist_ok=True)
    except OSError:
        return None
    return d


def ledger_rows(dirs=None):
    """A7: the recorded results of the main checkout and every worktree as labverdict rows ([] when unreadable)"""
    try:
        if dirs is None:
            dirs = loggates.lab_dirs(os.path.dirname(git('rev-parse', '--path-format=absolute', '--git-common-dir')))
        return labverdict.rows_of(loggates.recorded(dirs),
                                  lambda rd, r: labverdict.fix_off_in_log(loggates.result_logs(rd, r)[1]))
    except Exception as e:  # noqa: BLE001 (the history is a note; without it the run still reports)
        print(f'  (flaky ledger: not read: {e!r})', flush=True)
        return []


def find_segment(spec, dirs=None):
    """A6: the segment.json of a failed campaign: spec is that file, a lab run directory, or a run id (looked up in
    every worktree's out/lab); the first result of the run that printed CAMPAIGN-SEGMENT"""
    if os.path.isfile(spec):
        return os.path.abspath(spec)
    runs = [spec] if os.path.isdir(spec) else []
    if not runs:
        if dirs is None:
            dirs = loggates.lab_dirs(os.path.dirname(git('rev-parse', '--path-format=absolute', '--git-common-dir')))
        runs = [os.path.join(d, spec) for d in dirs if os.path.isdir(os.path.join(d, spec))]
    for rd in runs:
        try:
            res = json.load(open(os.path.join(rd, 'results.json'))).get('results', [])
        except (OSError, ValueError):
            res = []
        for r in res:
            seg = r.get('segment') or (labverdict.segment_of(open(r['log'], errors='replace').read())
                                       if r.get('log') and os.path.exists(r['log']) else None)
            if seg and seg.get('file') and os.path.exists(seg['file']):
                return seg['file']
    return None


def streak_fails(results, rows, k=None):
    """A15 (owner decision 11): a test INCONCLUSIVE in this run and in the runs before it, k in a row in all (the
    ledger: every worktree, twins and quick runs left out), fails: its precondition never happens (a test or bot
    problem, or the mod prevents it); the failure line names it a ticket candidate"""
    k = k or labverdict.INCONCLUSIVE_STREAK
    run_seen = {}
    for r in results:
        if not r.get('inconclusive') or r.get('fix_off') or r.get('twin') or r.get('quick'):
            continue
        base = r['name'].split('#')[0]
        run_seen[base] = run_seen.get(base, 0) + 1
        n = labverdict.inconclusive_streak(rows, base) + run_seen[base]
        if n >= k:
            r.update(ok=False, skipped=False, verdict=labverdict.FAIL)
            r['fails'] = [f'FAIL lab: INCONCLUSIVE {n} runs in a row ({r.get("why") or "no reason"}): the precondition '
                          f'never happens; ticket candidate (A15, docs/06-testing.md#testing-lab-verdicts)'] + r['fails']


def summary_history(results, rows, repeats):
    """the summary's lines from the ledger: each failed or INCONCLUSIVE test's history, the ticket candidates"""
    out = []
    if repeats:
        out += ['', '## Repeats (--repeat, --until)', ''] + [f'- {x}' for x in repeats]
    if not rows:
        return out
    stats = labverdict.ledger(rows)
    bad = sorted({r['name'].split('#')[0] for r in results if not r['ok'] or r.get('skipped') or r.get('flaky')})
    if bad:
        out += ['', '## History of the failed and INCONCLUSIVE tests (all worktrees, before this run; `lab.py flaky`)', '']
        out += [f'- {n}: {labverdict.known_line(stats.get(n))}' for n in bad]
    # BUG-1362: the ledger is the history before this run; a test judged in this run (PASS or FAIL) ended its streak and
    # is no candidate (lab 20261120-133703 listed social_sing_partner / social_sing_own_lowfps, both judged OK in that
    # run); a test INCONCLUSIVE here too (or failed by streak_fails as one) counts this run in its streak
    here, judged = {}, set()
    for r in results:
        base = r['name'].split('#')[0]
        if r.get('fix_off') or r.get('twin') or r.get('quick'):
            continue  # left out of the ledger's streak too (streak_fails)
        if r.get('inconclusive') or r.get('skipped'):
            here[base] = here.get(base, 0) + 1
        else:
            judged.add(base)
    cand = sorted(((t, (stats[t].streak if t in stats else 0) + n) for t, n in here.items() if t not in judged),
                  key=lambda x: (-x[1], x[0]))
    cand = [(t, n) for t, n in cand if n >= labverdict.INCONCLUSIVE_STREAK]
    if cand:
        out += ['', '## Ticket candidates (INCONCLUSIVE in a row)', ''] + [
            f'- {t}: INCONCLUSIVE in its last {n} runs' for t, n in cand]
    return out


# BUG-2176 / BUG-0468: single reservation policy shared by automatic worker and auxiliary spare lane selection.
# Lane 8 is permanently reserved for the owner (AGENTS.md); lane 1 (real install) is also excluded from SPORE_FREE_LANE.
OWNER_RESERVED_LANES = frozenset({8})
FREE_LANE_RESERVED = OWNER_RESERVED_LANES | frozenset({1})


def select_lanes(lanes, skip_spec, explicit=None, cap=None, allow_reserved=False):
    """Validate and select worker lane IDs before creating run directories, taking locks or building (BUG-2175, BUG-2176)."""
    skip = {int(x) for x in skip_spec.split(',') if x.strip()} if isinstance(skip_spec, str) else set(skip_spec or ())
    if cap is None:
        cap = int(os.environ.get('SPORE_MAX_LANES', '6'))
    if cap < 1:
        sys.exit(f'lab: SPORE_MAX_LANES must be >= 1 (got {cap})')
    if explicit:
        bad = [n for n in explicit if not 1 <= n <= 10 or n in skip]
        if bad:
            sys.exit(f'lab: --lane {bad} is not a lane 1..10 outside --skip')
        reserved = sorted(set(explicit) & OWNER_RESERVED_LANES)
        if reserved and not allow_reserved:
            sys.exit(f'lab: lane {reserved} is owner-reserved (pass --allow-reserved to use it deliberately)')
        uniq = sorted(set(explicit))
        if len(uniq) > cap:
            print(f'lab: {len(uniq)} explicit lanes capped to {cap} (GPU load, docs/06-testing.md 6.19; SPORE_MAX_LANES)')
            uniq = uniq[:cap]
        if not uniq:
            sys.exit('lab: no lanes selected')
        return uniq, skip
    if lanes < 1:
        sys.exit(f'lab: --lanes must be >= 1 (got {lanes})')
    wanted = lanes
    if wanted > cap:
        print(f'lab: {wanted} lanes capped to {cap} (GPU load, docs/06-testing.md 6.19; SPORE_MAX_LANES)')
        wanted = cap
    avail = [n for n in range(1, 11) if n not in skip and n not in OWNER_RESERVED_LANES]
    if not avail:
        sys.exit(f'lab: no eligible lanes available (insufficient capacity; skipped={sorted(skip)}, '
                 f'owner-reserved={sorted(OWNER_RESERVED_LANES)})')
    lane_ids = avail[:wanted]
    if len(lane_ids) < wanted:
        print(f'lab: insufficient lane capacity: requested {wanted}, only {len(lane_ids)} eligible lane(s) available '
              f'{lane_ids} (owner-reserved={sorted(OWNER_RESERVED_LANES)})')
    return lane_ids, skip


def select_free_lane(lane_ids, skip):
    """Select an auxiliary spare lane for uses_free_lane tests using the shared reservation policy (BUG-0468, BUG-2176)."""
    for n in range(2, 11):
        if n in FREE_LANE_RESERVED or n in lane_ids or n in skip:
            continue
        try:
            if not any(lane_alive(n).values()):
                return str(n)
        except Exception:  # noqa: BLE001
            continue
    return ''


def cmd_run(a):
    tree = worktree(a.branch) if a.branch else ROOT
    if a.tests == 'impact':  # D5: the tests the tree's change can break (tools/labimpact.py); never for the final check
        import labimpact
        base, sel = labimpact.impact(getattr(a, 'base', None), tree)
        print(f'lab: impact against {base}: {len(sel)} tests (`lab.py impact --why` lists the reasons)')
        tests = [t for t, _ in sel]
        if not getattr(a, 'segment', None):  # BUG-1192: campaign_segment without --segment only fails
            need = [t['name'] for t in tests if '$CAMPAIGN_SEGMENT' in t['cmd']]
            if need:
                print(f'lab: impact: {", ".join(need)} left out (needs --segment <run>)')
                tests = [t for t in tests if t['name'] not in need]
    else:
        tests = suite.select(a.tests)
    if a.repeat < 1:
        sys.exit(f'lab: --repeat must be >= 1 (got {a.repeat})')
    if getattr(a, 'segment', None):  # A6: campaign_segment plays this failed campaign segment again from its save
        seg = find_segment(a.segment)
        if not seg:
            sys.exit(f'lab: no failed campaign segment in {a.segment} (a lab run id or dir with a CAMPAIGN-SEGMENT '
                     'result, or a segment.json)')
        os.environ['CAMPAIGN_SEGMENT'] = seg
        print(f'lab: CAMPAIGN_SEGMENT={seg}')
    quick = getattr(a, 'quick', False) or os.environ.get('SPORE_LAB_QUICK') == '1'
    if quick:  # docs/06-testing.md#testing-lab-speed: shorter play scenarios, marked in the results (labcov skips them)
        tests = [dict(t, cmd=suite.quick_cmd(t), quick_run=True, minutes=max(2, t['minutes'] // 2)) if t.get('quick') else t
                 for t in tests]
    if a.repeat > 1:  # hunting a flaky bug: the same tests many times
        tests = [dict(t, name=f'{t["name"]}#{k + 1}') for k in range(a.repeat) for t in tests]
    until = getattr(a, 'until', None) or 'clear'  # A8: when a --repeat stops (labverdict.repeat_stop)
    repeat_stopped = {}  # test -> why its copies still waiting were dropped
    dropped_repeats = set()  # exact copy names intentionally dropped by repeat_stop (BUG-2174)
    expected_names = [t['name'] for t in tests]
    head = git('log', '-1', '--format=%h %s', cwd=tree)
    tree_branch = git('branch', '--show-current', cwd=tree) or '(detached)'
    if a.branch and tree_branch != a.branch:  # never test another branch's tree under this name (BUG-0048)
        sys.exit(f'lab: the tree {tree} has {tree_branch} checked out, not {a.branch}')
    # BUG-2175 / BUG-2176: validate lane selection and reservation policy before creating run dir, taking locks or building.
    a.lane_ids, skip = select_lanes(a.lanes, a.skip, explicit=getattr(a, 'lane', None),
                                    allow_reserved=getattr(a, 'allow_reserved', False))
    a.lanes = len(a.lane_ids)
    os.environ['SPORE_FREE_LANE'] = select_free_lane(a.lane_ids, skip)
    run_id, logdir = new_run_dir(a.branch)
    print(f'lab run {run_id}: {len(tests)} tests on {a.lanes} lane(s) {a.lane_ids}, tree {tree} [{tree_branch}] ({head}), '
          f'logs {logdir}'
          + (f'; QUICK: {sum(bool(t.get("quick_run")) for t in tests)} shortened' if quick else ''))
    got = take_lanes(a.lane_ids, run_id)
    if isinstance(got, tuple):  # BUG-1070: never kill the games of a lane another run is using
        _, lane, holder = got
        sys.exit(f'lab: lane {lane} is in use by another lab run ({holder}): wait for it or pick another lane '
                 '(two runs on one lane kill each other\'s games, BUG-1070)')
    try:
        if not a.no_build:
            build(tree)
        ensure_lanes(a.lane_ids)
        for lane in a.lane_ids:  # a run starts from clean games
            spore(tree, lane, 'kill')
    except BaseException:
        release_lanes()
        raise
    took = measured_seconds()  # feat/lab-speed: longest first by what the tests took lately, not the rough minutes
    parallel = [t for t in tests if not t['exclusive']]
    if getattr(a, 'in_order', False):  # --in-order: as named (a warm predecessor before a twin check)
        order = [x.strip().lstrip('=') for x in a.tests.split(',')]
        parallel.sort(key=lambda t: order.index(t['name'].split('#')[0]) if t['name'].split('#')[0] in order else len(order))
    else:
        parallel.sort(key=lambda t: -expected_seconds(t, took))
    alone = [t for t in tests if t['exclusive']]
    pending = list(parallel)
    results, worker_errors, lock = [], [], threading.Lock()
    stopping = _stopping
    stopping.clear()
    free_used = []  # free lanes a uses_free_lane test of this run may have taken

    def take(last_fixture):
        """the next test for a lane: one on the save the lane has loaded (warm), else the longest"""
        with lock:
            if not pending or stopping.is_set():
                return None
            same = [t for t in pending if t['warm'] and last_fixture and t['fixture'] == last_fixture]
            t = same[0] if same else pending[0]
            pending.remove(t)
            return t

    def report(r):
        with lock:
            results.append(r)
            flag = 'INC ' if r.get('skipped') else 'OK  ' if r['ok'] else 'FAIL'
            extra = ' (flaky)' if r.get('flaky') else ''
            shown = r['fails'] + [x for x in r['faults'] if not any(x in y for y in r['fails'])] + \
                [x for x in r.get('gates', []) if not x.startswith('FAIL')]
            if r.get('segment') and not r['ok']:  # A6, owner decision 10
                shown.append(f'rerun only the failed segment ({r["segment"].get("stage")} -> {r["segment"].get("to")}, '
                             f'from its save): lab.py run campaign_segment --segment {run_id}')
            if r.get('skipped'):
                shown = [f'INCONCLUSIVE: {r.get("why") or "the precondition did not happen"} (not a pass)'] + shown
            if a.repeat > 1:  # A8: the copies of a test whose verdict is clear are not started
                base = r['name'].split('#')[0]
                got = [labverdict.verdict_of(x) for x in results if x['name'].split('#')[0] == base]
                stop, why = labverdict.repeat_stop(got, a.repeat, until)
                if stop and base not in repeat_stopped:
                    left = [t for t in pending if t['name'].split('#')[0] == base]
                    repeat_stopped[base] = why
                    for t in left:
                        pending.remove(t)
                        dropped_repeats.add(t['name'])
                    shown.append(f'{labverdict.repeat_line(base, got, a.repeat, why)}: {len(left)} copies not started')
            print(f'  {flag} {r["name"]:<15} lane {r["lane"]}{r.get("watched", "")}  {r["seconds"]:>4} s  {r["start"]}{extra}'
                  + ''.join(f'\n         {x}' for x in shown), flush=True)

    free_lock = threading.Lock()  # BUG-0468: two tests on the one free lane at once broke both
    gate = MemGate(lambda x: print(x, flush=True))  # BUG-0916
    budget = labbudget.Gate(lambda x: print(x, flush=True))  # D1 (BUG-1114): games, VRAM, displays of the machine

    def gated(t, lane, warm_ok):
        """attempt() behind the memory gate and the machine budget: (result, warm_ok), or None after an interrupt"""
        tok = gate.admit(t, stopping)
        if tok is None:
            return None
        if isinstance(tok, str):
            return dict(name=t['name'], lane=lane, ok=False, rc=-1, seconds=0, start='', faults=[], fails=[tok]), warm_ok
        try:
            btok = budget.admit(t, lane, stopping)
            if btok is None:
                return None
            if isinstance(btok, str):
                return dict(name=t['name'], lane=lane, ok=False, rc=-1, seconds=0, start='', faults=[],
                            fails=[btok]), warm_ok
            try:
                return attempt(t, lane, warm_ok)
            finally:
                budget.release(btok)
        finally:
            gate.release(tok)

    def attempt(t, lane, warm_ok):
        if t.get('uses_free_lane'):
            with free_lock:
                return attempt1(t, lane, warm_ok)
        return attempt1(t, lane, warm_ok)

    def attempt1(t, lane, warm_ok):
        if t.get('uses_free_lane') and os.environ.get('SPORE_FREE_LANE'):
            free_used.append(int(os.environ['SPORE_FREE_LANE']))
        r = run_one(t, lane, tree, logdir, t['warm'] and warm_ok and not a.cold)
        if stopping.is_set():
            return r, False
        if not r['ok'] or not t['warm']:
            spore(tree, lane, 'kill')  # a clean slate after a failure or a test with its own setup
            warm_ok = False
        else:
            warm_ok = True
        for k in range(2):  # environment trouble (the game did not start): again, not counted as flaky
            if r['ok'] or not r.get('env') or stopping.is_set():
                break
            spore(tree, lane, 'kill')
            time.sleep(5)
            if stopping.is_set():  # BUG-0250: an interrupt during the pause starts nothing new
                break
            r = run_one(t, lane, tree, logdir, False, f'.env{k + 1}')
            r['env_retries'] = k + 1
        # harness trouble only (no RESULT line, a traceback, a timeout): once more on a clean lane, passing
        # = flaky. A RESULT: FAIL, a crash or a fault is a failure of the run (BUG-0073)
        if not r['ok'] and a.retry and r['harness'] and not r.get('env') and not stopping.is_set():
            r2 = run_one(t, lane, tree, logdir, False, '.retry')
            r2['flaky'] = r2['ok']
            r2['first'] = r['fails'] or ['no RESULT (harness)']
            spore(tree, lane, 'kill')
            return r2, False
        return r, warm_ok

    def record_worker_error(lane, cur_test, exc, already_reported):
        tb = traceback.format_exc()
        err_msg = f'{type(exc).__name__}: {exc}'
        tname = cur_test['name'] if cur_test is not None else ''
        with lock:
            worker_errors.append(dict(lane=lane, test=tname, error=err_msg, traceback=tb))
        if cur_test is not None and not already_reported:
            fail_row = dict(name=cur_test['name'], lane=lane, ok=False, rc=-1, seconds=0, start='',
                            faults=[], fails=[f'FAIL lab: worker exception on lane {lane}: {err_msg}'],
                            verdict=labverdict.FAIL, worker_error=err_msg)
            try:
                report(fail_row)
            except Exception:  # noqa: BLE001
                with lock:
                    results.append(fail_row)

    def worker(lane):
        warm_ok, last = False, None  # every lane starts cold
        cur = None
        reported_cur = False
        try:
            while True:
                cur = take(last if warm_ok else None)
                reported_cur = False
                if cur is None:
                    # D1 (BUG-1114): a lane with nothing left ends its warm games now, not at the end of the run: they
                    # count against the machine's game budget of the lanes still running
                    if not stopping.is_set() and labbudget.enabled():
                        spore(tree, lane, 'kill')
                    return
                got = gated(cur, lane, warm_ok)
                if got is None:
                    return
                r, warm_ok = got
                last = cur['fixture']
                report(r)
                reported_cur = True
                cur = None
        except BaseException as exc:
            if isinstance(exc, KeyboardInterrupt):
                raise
            record_worker_error(lane, cur, exc, reported_cur)

    def shutdown():
        """BUG-0250: on Ctrl+C / SIGTERM in any phase: no new test, every test group of ours killed, the
        games of the run's lanes ended, the free lane only when nobody holds its lock. Idempotent."""
        if getattr(shutdown, 'done', False):
            return
        shutdown.done = True
        old_int = signal.signal(signal.SIGINT, signal.SIG_IGN)  # a second Ctrl+C must not cut this short
        try:
            stopping.set()
            with _procs_lock:
                for p in list(_procs):
                    kill_group(p)
            print('lab: interrupted: tests stopped, ending the games of lanes ' + ', '.join(map(str, a.lane_ids)),
                  flush=True)
            for lane in a.lane_ids:
                spore(tree, lane, 'kill')
            for fl in sorted(set(free_used) - set(a.lane_ids)):
                import fcntl
                try:
                    lk = open(free_lane_lock(fl), 'a')
                except OSError:
                    continue
                try:
                    fcntl.flock(lk, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except OSError:
                    print(f'lab: free lane {fl} is in use by another run: left alone', flush=True)
                    lk.close()
                    continue
                try:
                    spore(tree, fl, 'kill')
                finally:
                    fcntl.flock(lk, fcntl.LOCK_UN)
                    lk.close()
        finally:
            signal.signal(signal.SIGINT, old_int)

    def on_term(signum, frame):  # SIGTERM (a supervising agent stopping the lab): as Ctrl+C
        raise KeyboardInterrupt
    old_term = signal.signal(signal.SIGTERM, on_term) if threading.current_thread() is threading.main_thread() else None
    t0 = time.time()
    threads = [threading.Thread(target=worker, args=(lane,)) for lane in a.lane_ids]
    interrupted = False
    try:
        for th, lane in zip(threads, a.lane_ids):
            th.start()
            # Bottles sandboxes starting at the same moment can race: the next lane starts once this lane's first game
            # process runs (A9, BUG-1112), at most the old fixed 5 s (a test without a game: the 5 s)
            labbudget.until(lambda: lane_games_rss(lane)[0] > 0, 5.0, stopping)
        for th in threads:
            th.join()
        if alone:  # the machine alone: no game of another lane may be visible (LAN discovery)
            for lane in a.lane_ids:
                spore(tree, lane, 'kill')
        # exclusive tests run on a lane of this run (never on one --skip reserved for other work); LAN
        # discovery (the UI test) only sees hosts of lanes 1..5
        ex_lane = next((n for n in a.lane_ids if n <= 5), None)
        for t in alone:
            if stopping.is_set():
                break
            base = t['name'].split('#')[0]
            if a.repeat > 1 and base in repeat_stopped:
                dropped_repeats.add(t['name'])
                continue
            if ex_lane is None:
                report(dict(name=t['name'], lane=0, ok=True, skipped=True, rc=0, seconds=0, start='', faults=[],
                            fails=[f'exclusive: needs one of lanes 1-5 in this run (lanes {a.lane_ids})']))
                continue
            try:
                got = gated(t, ex_lane, False)
            except BaseException as exc:
                if isinstance(exc, KeyboardInterrupt):
                    raise
                record_worker_error(ex_lane, t, exc, False)
                continue
            if got is None:
                break
            report(got[0])
    except KeyboardInterrupt:  # the tests run in their own sessions: Ctrl+C does not reach them
        interrupted = True
        shutdown()
        for th in threads:
            if th.is_alive():
                th.join(timeout=60)
        raise
    finally:
        try:
            if old_term is not None:
                signal.signal(signal.SIGTERM, old_term)
            if not interrupted:
                for lane in a.lane_ids:
                    spore(tree, lane, 'kill')
        finally:
            release_lanes()
    # BUG-2174: account for every selected test instance (including repeat suffixes); fail if any worker died
    # or left selected tests unreported (intentional repeat_stop drops are tracked separately in dropped_repeats).
    seen_names = {r['name'] for r in results}
    unaccounted = [name for name in expected_names if name not in seen_names and name not in dropped_repeats]
    for name in unaccounted:
        r = dict(name=name, lane=0, ok=False, rc=-1, seconds=0, start='', faults=[],
                 fails=['FAIL lab: selected test did not run (unaccounted; worker exited early?)'],
                 verdict=labverdict.FAIL, unrun=True)
        results.append(r)
        print(f'  FAIL {name:<15} lane 0     0 s  \n         {r["fails"][0]}', flush=True)
    for err in worker_errors:
        print(f'  ERROR worker lane {err["lane"]} ({err["test"] or "idle"}): {err["error"]}', flush=True)
    total = time.time() - t0
    rows = ledger_rows()  # A7: the flake history of every worktree (before this run)
    streak_fails(results, rows)  # A15: INCONCLUSIVE several runs in a row is a failure
    ok = bool(results) and not worker_errors and not unaccounted and all(r['ok'] for r in results)
    passed = sum(r['ok'] and not r.get('skipped') for r in results)
    skipped = sum(bool(r.get('skipped')) for r in results)
    flaky = sum(bool(r.get('flaky')) for r in results)
    notes = ''.join([f', {skipped} INCONCLUSIVE (not passed)' if skipped else '',
                     f', {flaky} flaky (harness)' if flaky else ''])
    # flaky history across runs: which tests fail now and then (fix the test or the bug behind it)
    hist_path = os.path.join(ROOT, 'out', 'lab', 'flaky.json')
    import fcntl
    hist_lock = open(hist_path + '.lock', 'a')  # BUG-0362: two runs ending together each read-modify-write it
    fcntl.flock(hist_lock, fcntl.LOCK_EX)
    try:
        hist = json.load(open(hist_path))
    except (OSError, ValueError):
        hist = {}
    for r in results:
        h = hist.setdefault(r['name'], {'runs': 0, 'flaky': 0, 'failed': 0, 'last': []})
        h['runs'] += 1
        h['flaky'] += bool(r.get('flaky'))
        h['failed'] += not r['ok']
        if r.get('flaky') or not r['ok']:
            h['last'] = (h['last'] + [f'{run_id}: ' + '; '.join(r.get('first') or r['fails'])[:300]])[-5:]
    tmp_hist = f'{hist_path}.{os.getpid()}'
    with open(tmp_hist, 'w') as f:
        json.dump(hist, f, indent=1)
    os.replace(tmp_hist, hist_path)
    fcntl.flock(hist_lock, fcntl.LOCK_UN)
    hist_lock.close()
    repeats = [labverdict.repeat_line(b, [labverdict.verdict_of(r) for r in results if r['name'].split('#')[0] == b],
                                      a.repeat, repeat_stopped.get(b, ''))
               for b in sorted({r['name'].split('#')[0] for r in results})] if a.repeat > 1 else []
    # BUG-1177: written whole or not at all (a temporary file of this run, then renamed)
    tmp_res = os.path.join(logdir, f'.results.json.{os.getpid()}')
    with open(tmp_res, 'w') as f:
        json.dump(dict(run=run_id, tree=tree, branch=tree_branch, head=head, skipped=skipped, lanes=a.lanes,
                       lane_ids=a.lane_ids, expected=len(expected_names), dropped_repeats=sorted(dropped_repeats),
                       unaccounted=unaccounted,
                       worker_errors=[{k: v for k, v in e.items() if k != 'traceback'} for e in worker_errors],
                       seconds=round(total), ok=ok, quick=quick,
                       repeat=dict(n=a.repeat, until=until, lines=repeats) if repeats else None,
                       results=results), f, indent=1)
    os.replace(tmp_res, os.path.join(logdir, 'results.json'))
    lines = [f'# lab run {run_id}', '', f'{tree_branch} {head} - {len(results)} tests, {a.lanes} lanes, '
             f'{total / 60:.1f} min, ' + (f'**all passed**{notes}' if ok else f'**FAILED**{notes}'), '']
    if worker_errors or unaccounted:
        lines += ['## Worker errors and unaccounted tests', '']
        lines += [f'- worker lane {e["lane"]} ({e["test"] or "idle"}): {e["error"]}' for e in worker_errors]
        lines += [f'- unaccounted test: {n}' for n in unaccounted]
        lines += ['']
    if quick:
        lines += ['**QUICK run** (`--quick`): tests marked (quick) ran shortened; they do not count for the release rule '
                  '(docs/06-testing.md#testing-lab-speed).', '']
    lines += ['| test | result | lane | s | start |', '|---|---|---|---|---|']
    for r in sorted(results, key=lambda r: (r['ok'], r['name'])):
        res = 'INCONCLUSIVE' if r.get('skipped') else 'ok' if r['ok'] else 'FAIL'
        lines.append(f'| {r["name"]} | {res}{" (flaky)" if r.get("flaky") else ""}{" (load)" if r.get("load") else ""}'
                     f'{" (quick)" if r.get("quick") else ""} | {r["lane"]} '
                     f'| {r["seconds"]} | {r["start"]} |')
    mems = [r for r in results if (r.get('mem') or {}).get('script_rss_mb') or (r.get('mem') or {}).get('games_rss_mb')]
    if mems:  # docs/06-testing.md#testing-lab-memory
        lows = [r['mem']['avail_min_gb'] for r in mems if r['mem'].get('avail_min_gb') is not None]
        lines += ['', '## Memory', '', 'Peak RSS of each test\'s script and of its lane\'s games'
                  + (f'; lowest MemAvailable during the run {min(lows):.1f} GB' if lows else '') + '.', '',
                  '| test | script MB | games | games MB |', '|---|---|---|---|']
        lines += [f'| {r["name"]} | {r["mem"].get("script_rss_mb", 0)} | {r["mem"].get("games", 0)} | {r["mem"].get("games_rss_mb", 0)} |'
                  for r in sorted(mems, key=lambda r: -(r['mem'].get('script_rss_mb') or 0))]
    gated = [r for r in results if r.get('gates')]
    if gated:  # docs/06-testing.md#testing-log-gates: what the games' logs said, failed or allowed
        lines += ['', '## Log gates', ''] + [f'- {r["name"]}: {g}' for r in sorted(gated, key=lambda r: r['name'])
                                              for g in r['gates']]
    lines += post_run_audit_lines(logdir, results)
    hist_lines = summary_history(results, rows, repeats)
    lines += hist_lines
    open(os.path.join(logdir, 'summary.md'), 'w').write('\n'.join(lines) + '\n')
    for x in hist_lines:  # the repeat rates, each failed test's history (A7), the ticket candidates (A15)
        if x.startswith('- ') or x.startswith('## '):
            print(x[2:] if x.startswith('- ') else x[3:])
    print(f'{"PASSED" if ok else "FAILED"}: {passed}/{len(results)}{notes} in {total / 60:.1f} min '
          f'-> {os.path.join(logdir, "summary.md")}')  # BUG-1177: the full path (which tree's out/lab)
    return 0 if ok else 1


def cmd_flaky(a, rows=None, out=print):
    """A7 (docs/06-testing.md#testing-lab-verdicts): the flake ledger of every recorded result (main + worktrees):
    per test fails / runs, on rel/main, commits with both PASS and FAIL, INCONCLUSIVE and its streak, the twins left
    out; the ticket candidates (INCONCLUSIVE in a row)"""
    rows = ledger_rows() if rows is None else rows
    since = datetime.datetime.now() - datetime.timedelta(days=a.days) if getattr(a, 'days', None) else None
    stats = labverdict.ledger(rows, since=since, branch=getattr(a, 'branch', None))
    if getattr(a, 'test', None):
        s = stats.get(a.test)
        out(f'# {a.test}: {labverdict.known_line(s)}')
        if s:
            out(f'twin runs left out: {s.twins}, quick runs left out: {s.quick}')
            for x in s.reasons:
                out(f'- {x}')
        return 0
    n = sum(s.runs for s in stats.values())
    tw = sum(s.twins for s in stats.values())
    out(f'# Flaky ledger: {len(rows)} results, {n} counted ({tw} twin runs and {sum(s.quick for s in stats.values())} '
        f'quick runs left out), {len(stats)} tests' + (f', since {since:%Y-%m-%d}' if since else '')
        + (f', branches {a.branch}' if getattr(a, 'branch', None) else ''))
    out('')
    for ln in labverdict.table(stats, top=getattr(a, 'top', 40), only_failing=not getattr(a, 'all', False)):
        out(ln)
    cand = labverdict.ticket_candidates(stats)
    out('')
    out(f'## Ticket candidates: INCONCLUSIVE in the last {labverdict.INCONCLUSIVE_STREAK}+ runs in a row ({len(cand)})')
    for s in cand:
        out(f'- {s.test}: {s.streak} in a row, {s.inconclusive} of {s.runs} runs')
    return 0


def cmd_reload(a):
    """the dev loop: rebuild, copy the DLLs into each lane and hot-reload coop.dll in its games"""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from sporectl import Console
    build(ROOT)
    for lane in a.lane or [1]:
        spore(ROOT, lane, 'deploy')
        for inst in (2 * lane - 1, 2 * lane):
            try:
                c = Console(inst, timeout=30)
                out = c.call('mod.reload coop')['out'].strip()
                c.call('sym.reload')
                print(f'  lane {lane} instance {inst}: {out[:80]}')
            except OSError:
                print(f'  lane {lane} instance {inst}: not running')


def main():
    # BUG-0259: no prefix matching: `run --lane 2` was taken as `--lanes 2` and ran on lane 1
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                 allow_abbrev=False)
    sub = ap.add_subparsers(dest='cmd', required=True)
    _add = sub.add_parser
    sub.add_parser = lambda *x, **k: _add(*x, allow_abbrev=False, **k)
    r = sub.add_parser('run')
    r.add_argument('tests', nargs='?', default='smoke', help='smoke | full | nightly | name,name')
    r.add_argument('--lanes', type=int, default=int(os.environ.get('SPORE_LANES', '3')))
    r.add_argument('--skip', default='', help='lanes other work uses, e.g. 3,6: the run takes the next free ones')
    r.add_argument('--lane', type=int, action='append', help='exactly this lane (repeatable); overrides --lanes')
    r.add_argument('--allow-reserved', action='store_true',
                   help='allow an explicit --lane to use an owner-reserved lane (lane 8)')
    r.add_argument('--branch')
    r.add_argument('--cold', action='store_true', help='no warm reuse of running games')
    r.add_argument('--no-build', action='store_true')
    r.add_argument('--retry', type=int, default=1)
    r.add_argument('--in-order', action='store_true', help='run the named tests in the given order (not longest '
                   'first): a passing warm test before a twin check (SPORE_LAB_FIXOFF="<test>=<switch>")')
    r.add_argument('--repeat', type=int, default=1, help='run every test N times (flaky bug hunt); stops early per '
                   '--until')
    r.add_argument('--until', choices=labverdict.UNTIL, default='clear',
                   help='with --repeat: clear (default: stop once PASS and FAIL were both seen, or 3 FAILs / 3 '
                   'INCONCLUSIVE and nothing else), fail (fail fast: stop at the first FAIL), all (every copy, to '
                   'measure a rate); docs/06-testing.md#testing-lab-verdicts')
    r.add_argument('--segment', help='A6: campaign_segment plays the failed segment of this campaign run again from '
                   'its save (a lab run id or dir, or a segment.json); sets CAMPAIGN_SEGMENT')
    r.add_argument('--base', help='run impact: the change is against the merge base with this rev (default: the '
                   'nearest of main and rel/*)')
    r.add_argument('--quick', action='store_true', help='the long play scenarios shortened (suite.py quick=; also '
                   'SPORE_LAB_QUICK=1): intermediate runs only, the release rule does not count them')
    ln = sub.add_parser('lanes')
    ln.add_argument('n', type=int)
    rl = sub.add_parser('reload')
    rl.add_argument('--lane', type=int, action='append', help='lane(s) to reload (default 1)')
    k = sub.add_parser('kill', help='end the games of lanes 2..10 (lane 1: --include-lane-1, test games only)')
    k.add_argument('--lanes', default='', help='a list of lanes, e.g. 2,3 (one lane: 3, with the comma)')
    k.add_argument('--lane', type=int, action='append', help='one lane (repeatable)')
    k.add_argument('--upto', type=int, help='lanes 2..N')
    k.add_argument('--include-lane-1', action='store_true',
                   help='also lane 1 (the real install): its test games only, never the owner\'s own Spore')
    cv = sub.add_parser('coverage')
    cv.add_argument('--days', type=float, default=7.0)
    cv.add_argument('--commit')
    cv.add_argument('--require', default='smoke,full')
    fc = sub.add_parser('fixcheck')
    fc.add_argument('--retire', action='store_true', help='the switches that may retire, with their evidence '
                    '(tools/fix_retire.py list; docs/10-dev-pipeline.md#pipeline-fix-retire)')
    fc.add_argument('--upto', help='with --retire: only fixes released in this version or earlier')
    fc.add_argument('--all', action='store_true', help='with --retire: also the kept switches and why')
    fk = sub.add_parser('flaky', help='the flake ledger over every results.json of the main checkout and all worktrees')
    fk.add_argument('--days', type=float, help='only results of the last N days')
    fk.add_argument('--branch', help="only these branches (a glob: 'rel/*', main)")
    fk.add_argument('--test', help='one test: its history')
    fk.add_argument('--all', action='store_true', help='also tests that never failed')
    fk.add_argument('--top', type=int, default=40)
    im = sub.add_parser('impact', help='the tests the tree\'s change can break (D5, tools/labimpact.py)')
    im.add_argument('--base')
    im.add_argument('--why', action='store_true', help='why each test is selected')
    gt = sub.add_parser('gates')
    gt.add_argument('dirs', nargs='*')
    a = ap.parse_args()
    if a.cmd == 'fixcheck' and a.retire:
        import fix_retire
        return fix_retire.main(['list'] + (['--upto', a.upto] if a.upto else []) + (['--all'] if a.all else []))
    if a.cmd in ('coverage', 'fixcheck'):
        import labcov
        return labcov.cmd_coverage(a) if a.cmd == 'coverage' else labcov.cmd_fixcheck(a)
    if a.cmd == 'gates':
        return loggates.main(['report', *a.dirs])
    if a.cmd == 'flaky':
        return cmd_flaky(a)
    if a.cmd == 'impact':
        import labimpact
        return labimpact.cmd_impact(a)
    if a.cmd == 'run':
        return cmd_run(a)
    if a.cmd == 'lanes':
        ensure_lanes(range(2, a.n + 1))
    if a.cmd == 'reload':
        cmd_reload(a)
    if a.cmd == 'kill':
        return cmd_kill(a)
    return 0


def kill_lanes(a):
    """the lanes `lab.py kill` ends, or (None, message, exit code). BUG-0103: lane 1 (the owner's
    install) only on request. BUG-0253: `--lanes N` meant lanes 1..N up to 0.7.2 and lane N in
    0.7.3.0; a bare number is refused instead of guessed (parallel runs use other lanes)."""
    v = a.lanes.strip()
    if v and ',' not in v:
        return None, (f'lab kill: "--lanes {v}" is ambiguous (0.7.2: lanes 1..{v}; 0.7.3.0: lane {v}). Use '
                      f'--lane {v} for one lane, --upto {v} for lanes 2..{v}, or --lanes 2,{v} for a list.'), 2
    try:
        lanes = [int(x) for x in v.split(',') if x.strip()] if v else []
    except ValueError:
        return None, f'lab kill: --lanes {v}: lane numbers separated by commas', 2
    lanes += a.lane or []
    if a.upto is not None:
        lanes += list(range(2, a.upto + 1)) + ([1] if a.include_lane_1 else [])
    if not (v or a.lane or a.upto is not None):
        lanes = list(range(2, 11)) + ([1] if a.include_lane_1 else [])
    bad = [n for n in lanes if not 1 <= n <= 10]
    if bad:
        return None, f'lab kill: lane {bad[0]} is not one of 1..10', 2
    asked1 = 1 in lanes
    lanes = sorted(set(n for n in lanes if n != 1 or a.include_lane_1))
    note = 'lane 1 left out: --include-lane-1 to end its test games' if asked1 and not a.include_lane_1 else ''
    if not lanes:
        return None, (note + '; ' if note else '') + 'lab kill: no lane selected', 1
    return lanes, note, 0


def cmd_kill(a):
    lanes, msg, rc = kill_lanes(a)
    if msg:
        print(msg)
    if lanes is None:
        return rc
    print('lab kill: lanes ' + ', '.join(map(str, lanes)))
    for lane in lanes:  # a lane that does not exist has no processes: nothing happens
        spore(ROOT, lane, 'kill')
    return 0


if __name__ == '__main__':
    sys.exit(main())
