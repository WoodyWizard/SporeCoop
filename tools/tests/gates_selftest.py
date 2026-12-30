#!/usr/bin/env python3
"""Self-test of the lab's judges, no game needed (make test; docs/06-testing.md#testing-log-gates,
#testing-monitor, #testing-degraded):

  loggates  the log gates' parsing: mismatch kinds, the time of day over midnight and an hour off
            (Wine's clock around a DST change), forced windows, allow entries
  monitor   every invariant of tools/tests/monitor.py on planted logs: caught when broken, quiet when
            not; the live thread over logs that grow
  netem     the bad network's statistics offline (netem.Model with its own clock): loss, Gilbert-Elliott
            bursts, latency spikes and steps, the bandwidth cap, duplicates; the presets; one port per guest
  fps       SPORE_FPS parsing (twoinst.fps_limits)
  labcov    lab.py coverage flags a test that never ran, the release rule finds a missing / failed test on
            a commit, lab.py fixcheck calls a "SPORE_FIX_OFF=x fails" claim contradicted when the test only
            passed with x off (the world.leave_avatar claim of 0.7.3.3: 5 PASS runs)
  suite     every allow(...) of suite.py names an existing ticket and a reason; the players variants
"""
import os
import re
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [HERE, os.path.join(ROOT, 'tools')]
import loggates  # noqa: E402
import monitor  # noqa: E402

FAILS = []


def check(cond, what):
    print(('  ok   ' if cond else '  FAIL ') + what, flush=True)
    if not cond:
        FAILS.append(what)


# ---------------------------------------------------------------- loggates
def loggates_cases():
    k = loggates.mismatch_kinds('t: 3 missing on the guest (t11 t12 t13), p: 1 apart (p1 22.3), dna: host 120.0, '
                                'guest 95.0, vote: host on, guest off')
    check(k == ['t missing', 'p apart', 'dna total', 'vote'], f'loggates: mismatch kinds {k}')
    check(loggates.mismatch_kinds('c: 2 extra on the guest (c1 c2)') == ['c extra'], 'loggates: extra kind')
    # time of day over midnight: the last line on the day of the end
    import datetime
    end = datetime.datetime(2026, 11, 1, 0, 2, 0).timestamp()
    lines = loggates.timed(['23:59:00.000 a', '00:01:00.000 b'], end)
    check(abs(lines[1].t - (end - 60)) < 1 and abs(lines[0].t - (end - 180)) < 1,
          'loggates: lines over midnight get the right days')
    # the game's clock an hour ahead of the lab's (2026-10-29: last line 23:01, the copy 22:01)
    end = datetime.datetime(2026, 10, 29, 22, 1, 28).timestamp()
    lines = loggates.timed(['21:38:31.000 boot', '23:01:19.550 last'], end)
    check(abs(lines[1].t - (end - 8.45)) < 1, f'loggates: a game clock an hour off is put on the lab\'s ({lines[1].t - end:.1f} s)')
    w = loggates.forced_windows('LAB-MARK sync-force on 100.0\nx\nLAB-MARK sync-force off 110.0\n'
                                'LAB-MARK sync-force off 111.0\nLAB-MARK sync-force on 200.0\n', 15)
    check(w == [(99.0, 125.0), (199.0, float('inf'))], f'loggates: forced windows {w}')
    f = dict(gate='sync-check', who='guest', stage='Tribe', kinds=['p apart'], line='x', detail='Tribe: p apart')
    a = [dict(gate='sync-check', ticket='BUG-0001', reason='r', stage='Tribe', kind='t missing', who=None, match=None),
         dict(gate='sync-check', ticket='BUG-0002', reason='r', stage='Tribe', kind='p apart', who=None, match=None)]
    check(loggates.allowed(f, a)['ticket'] == 'BUG-0002', 'loggates: an allow matches its stage and kind only')
    fails, notes = loggates.verdict([f], a[:1])
    check(fails and not notes, 'loggates: a finding no allow covers fails')
    # BUG-0448: the frame that opens an editor is a hitch of the stage it leaves, logged just before
    # the stage line (vote_net_4p 20261101-223011); the same hitch 3 s before the switch is a stall
    def hitches(gap):
        lines = loggates.timed(['12:00:00.000 x coop: stage: Galaxy -> Creature 68AC222A',
                                '12:01:00.000 x coop: perf: hitch 2522 ms (Creature)',
                                '12:01:%06.3f x coop: stage: Creature 68AC222A -> Editor 68AC222A' % gap], 1e9)
        return [x for x in loggates.scan(lines, 'host') if x['gate'] == 'hitch']
    check(not hitches(0.029), 'loggates: a hitch 29 ms before a stage line is the switch, not a stall')
    check(len(hitches(3.0)) == 1, 'loggates: a hitch 3 s before a stage line still fails')
    m = loggates.monitor_findings('x\nMONITOR-VIOLATION puppet guest: not shown\n')
    check(len(m) == 1 and m[0]['kinds'] == ['puppet'], 'loggates: monitor lines are findings of the monitor gate')
    # unrel-big: message drop line and non-zero summary counter both fail; 0 is quiet; allow covers it
    u_lines = loggates.timed([
        '12:00:01.000 [WRN] coop: net: an unreliable message of type 55 (1400 bytes) is too big for a packet: dropped (1 so far, peer 1)',
        '12:00:02.000 [INF] coop: peer 1: unreliable_too_big=3 (last type 55, 1400 bytes)',
        '12:00:03.000 [INF] coop: peer 2: unreliable_too_big=0 (last type 0, 0 bytes)',
    ], 1e9)
    uf = [x for x in loggates.scan(u_lines, 'host') if x['gate'] == 'unrel-big']
    check(len(uf) == 2, f'loggates: unrel-big catches drop line and non-zero counter, ignores 0 ({len(uf)})')
    u_allow = [dict(gate='unrel-big', ticket='BUG-0615', reason='fuzz')]
    check(not loggates.verdict(uf, u_allow)[0] and loggates.verdict(uf, u_allow)[1],
          'loggates: unrel-big can be allowed per test')
    # va-block: largest free block < 64 MB fails, >= 64 MB and -1 pass
    def perf_line(t_s, free_mb, blk_mb, act='Creature'):
        return (f'12:{t_s // 60:02d}:{t_s % 60:02d}.000 [INF] coop: perf: fps avg 60 min 55 (1 s windows), '
                f'longest frame 25 ms, hitches 0 | address space {free_mb} of 4095 MB free, '
                f'largest free block {blk_mb} MB | {act}')
    vb_bad = [x for x in loggates.scan(loggates.timed([perf_line(60, 800, 48)], 1e9), 'host') if x['gate'] == 'va-block']
    vb_ok = [x for x in loggates.scan(loggates.timed([perf_line(60, 800, 64), perf_line(120, 800, -1)], 1e9), 'host')
             if x['gate'] == 'va-block']
    check(len(vb_bad) == 1 and not vb_ok, f'loggates: va-block fails < 64 MB, passes >= 64 MB and -1 ({len(vb_bad)}, {len(vb_ok)})')
    # as-slope tightened default: 8.0 MB/min (10 MB/min fails, 5 MB/min passes)
    sl_bad = [x for x in loggates.scan(loggates.timed([perf_line(60 * k, 3500 - 10 * k, 2000) for k in range(6)], 1e9), 'host')
              if x['gate'] == 'as-slope']
    sl_ok = [x for x in loggates.scan(loggates.timed([perf_line(60 * k, 3500 - 5 * k, 2000) for k in range(6)], 1e9), 'host')
             if x['gate'] == 'as-slope']
    check(len(sl_bad) == 1 and not sl_ok, f'loggates: as-slope default 8.0 MB/min fails 10 MB/min, passes 5 MB/min ({len(sl_bad)}, {len(sl_ok)})')
    # hitch-mid: repeated medium hitches (250..2000 ms) in active play: > 3 in 60 s or > 6 total fail; busy/paused/settle pass
    def mid_scan(entries):
        raw = ['12:00:00.000 [INF] coop: stage: Galaxy -> Creature 68AC222A'] + [
            f'12:{ts // 60:02d}:{ts % 60:02d}.000 [INF] coop: perf: hitch {ms} ms ({act})' for ts, ms, act in entries]
        return [x for x in loggates.scan(loggates.timed(raw, 1e9), 'host') if x['gate'] == 'hitch-mid']
    check(len(mid_scan([(60, 400, 'Creature'), (70, 500, 'Creature'), (80, 600, 'Creature'), (90, 700, 'Creature')])) == 1,
          'loggates: hitch-mid fails on 4 medium hitches in 60 s')
    check(not mid_scan([(60, 400, 'Creature'), (70, 500, 'Creature'), (80, 600, 'Creature')]),
          'loggates: hitch-mid passes on 3 medium hitches in 60 s')
    check(len(mid_scan([(60 + 70 * k, 350, 'Creature') for k in range(7)])) == 1,
          'loggates: hitch-mid fails on 7 medium hitches spread over active play')
    check(not mid_scan([(60 + 70 * k, 350, 'Creature') for k in range(6)]),
          'loggates: hitch-mid passes on 6 medium hitches spread over active play')
    check(not mid_scan([(5, 400, 'Creature'), (6, 400, 'Creature'), (7, 400, 'Creature'), (8, 400, 'Creature'),
                        (60, 400, 'Creature, loading'), (65, 400, 'Creature, saving'), (70, 400, 'Creature, paused'),
                        (75, 400, 'Creature, editor'), (80, 200, 'Creature'), (85, 220, 'Creature')]),
          'loggates: hitch-mid ignores settle window, busy/paused/editor activities, and < 250 ms hitches')
    # ARC-08: swap-guard and lifecycle-residual log gates
    sg_lines = loggates.timed([
        '12:00:01.000 [INF] coop: swap guard on',
        '12:00:02.000 [WRN] coop: swap guard: 1 change(s) around a game call were not put back (a fault?), '
        'undone now (last: civ.sw_card_tribe)',
    ], 1e9)
    sg_f = [x for x in loggates.scan(sg_lines, 'host') if x['gate'] == 'swap-guard']
    check(len(sg_f) == 1 and 'civ.sw_card_tribe' in sg_f[0]['kinds'] and bool(loggates.verdict(sg_f, [])[0]),
          f'loggates: swap-guard catches swap guard: warning and ignores plain status line ({sg_f})')
    sg_forced = [(sg_lines[1].t - 1.0, sg_lines[1].t + 1.0)]
    check(not [x for x in loggates.scan(sg_lines, 'host', forced_swap=sg_forced) if x['gate'] == 'swap-guard'],
          'loggates: swap-guard skips deliberate LAB-MARK swap-unwind window')
    lr_lines = loggates.timed([
        '12:00:01.000 [WRN] coop: lifecycle: residual world state after opened: game.combat_music 1  (BUG-1998)',
        '12:00:02.000 [WRN] coop: lifecycle: residual session state after reset (leave): test.planted_leftover 7 (BUG-1998)',
        '12:00:03.000 [WRN] coop: lifecycle: residual session state after reset (leave): test.planted_leftover 7 tribe.world_map 2 (BUG-1998)',
    ], 1e9)
    lr_f = [x for x in loggates.scan(lr_lines, 'guest') if x['gate'] == 'lifecycle-residual']
    check(len(lr_f) == 2 and 'game.combat_music' in lr_f[0]['kinds'] and 'tribe.world_map' in lr_f[1]['kinds']
          and bool(loggates.verdict(lr_f, [])[0]),
          f'loggates: lifecycle-residual catches real residuals and ignores sole test.planted_leftover ({len(lr_f)})')
    # BUG-2218: per-owner lines and legacy multiline continuation lines in both owner orders
    lr_per_owner = loggates.timed([
        '12:00:04.000 [WRN] coop: lifecycle: residual session state after reset (leave): test.planted_leftover 1 (BUG-1998)',
        '12:00:04.001 [WRN] coop: lifecycle: residual session state after reset (leave): real.owner 3 (BUG-1998)',
        '12:00:05.000 [WRN] coop: lifecycle: residual session state after reset (leave): first.owner 1 (BUG-1998)',
        '12:00:05.001 [WRN] coop: lifecycle: residual session state after reset (leave): second.owner 2 (BUG-1998)',
    ], 1e9)
    lr_po_f = [x for x in loggates.scan(lr_per_owner, 'guest') if x['gate'] == 'lifecycle-residual']
    lr_po_names = [k for f in lr_po_f for k in f['kinds'] if k != 'lifecycle-residual']
    check(lr_po_names == ['real.owner', 'first.owner', 'second.owner'],
          f'loggates: per-owner residual lines catch real owners after planted and both ordinary owners ({lr_po_names}) (BUG-2218)')
    lr_multi = loggates.timed([
        '12:00:06.000 [WRN] coop: lifecycle: residual session state after reset (leave): test.planted_leftover 1',
        'second.owner 4',
        ' (BUG-1998)',
        '12:00:07.000 [WRN] coop: lifecycle: residual session state after reset (leave): alpha.owner 1',
        'beta.owner 2',
        ' (BUG-1998)',
    ], 1e9)
    lr_m_f = [x for x in loggates.scan(lr_multi, 'guest') if x['gate'] == 'lifecycle-residual']
    check(len(lr_m_f) == 2 and lr_m_f[0]['kinds'] == ['lifecycle-residual', 'second.owner']
          and lr_m_f[1]['kinds'] == ['lifecycle-residual', 'alpha.owner', 'beta.owner'],
          f'loggates: multiline residual continuations preserve all owners regardless of planted first ({[f["kinds"] for f in lr_m_f]}) (BUG-2218)')


# ---------------------------------------------------------------- monitor
def own(t, role='host', pid=0, stage='Creature', world='68AC222A', hp=10, maxhp=10, dna=50, res='', players=2,
        away=0, vote='off', avatar='yes', flags=1):
    return (f"12:00:00.000 [s {t:.3f}] [INF] coop: trace: {role} id={pid} players={players} {stage} world={world} "
            f"'X.spo' avatar={avatar} pos=(1.0 2.0 3.0) hp={hp}/{maxhp} species=1234ABCD flags=0x{flags:X} "
            f"dna={dna}{(' ' + res) if res else ''} host_away={away} vote={vote} input_lock=0 editor_pending=-")


def partner(t, pid=1, name='Bob', stage='Creature', world='68AC222A', same=1, puppet='shown', hp=10, maxhp=10, flags=1,
            age=0.1, rtt=30, link=(0, 1000, 0, 0)):
    lk = f' resends={link[0]}/{link[1]} silent={link[2]} ms pending={link[3]}' if link else ''
    return (f"12:00:00.000 [s {t:.3f}] [INF] coop: trace:   partner {pid} '{name}' {stage} world={world} d=5 "
            f"same_place={same} puppet={puppet} hp={hp}/{maxhp} species=1234ABCD flags=0x{flags:X} state_age={age} s "
            f"rtt={rtt} ms{lk}")


def scenario(tmp, name, host_lines, guest_lines, cfg=None):
    paths = {}
    for who, lines in (('host', host_lines), ('guest', guest_lines)):
        p = os.path.join(tmp, f'{name}.{who}.log')
        open(p, 'w').write('\n'.join(lines) + '\n')
        paths[who] = p
    return {inv for inv, _, _, _ in monitor.replay(paths, dict(cfg or {}))}


def clean_pair(n=8, **kw):
    """host (id 0) and guest (id 1) together in Creature for n trace periods"""
    h, g = [], []
    for k in range(n):
        t = 10.0 * k + 1
        link = (5 * k, 1000 * (k + 1), 0, 0)
        h += [own(t, **kw.get('host_own', {})), partner(t + 0.1, link=link, **kw.get('host_sees', {}))]
        g += [own(t + 2, role='guest', pid=1, **kw.get('guest_own', {})),
              partner(t + 2.1, pid=0, name='Alice', link=link, **kw.get('guest_sees', {}))]
    return h, g


def monitor_cases(tmp):
    got = scenario(tmp, 'clean', *clean_pair())
    check(not got, f'monitor: a clean pair has no violation ({got})')
    got = scenario(tmp, 'together', *clean_pair(host_sees=dict(same=0, puppet='hidden: partner in another world')))
    check('together' in got, f'monitor: together: same stage and world by their own games, seen elsewhere ({got})')
    # BUG-1145: the guest zooms out to the galaxy view (world=-) from s 8.2 to s 20.6, the timings of space_allies
    # 20261115-042849: its partner lines there say same_place=0 and are no violation; the same stretch with the
    # guest's own lines in the system (a real separation) still is
    for name, gw, want in (('together_galaxy', '-', False), ('together_space_apart', '80460035', True),
                           ('together_both_galaxy', '-', False)):
        hw = '-' if name == 'together_both_galaxy' else '80460035'
        sp = dict(stage='Space', world='80460035')
        h = [own(t, stage='Space', world=hw if 5 < t < 25 else '80460035') for t in (0.0, 10.0, 20.0, 30.0, 40.0)]
        h += [partner(t + 0.1, stage='Space', world=gw if 5 < t < 25 else '80460035',
                      same=0 if 5 < t < 25 else 1) for t in (0.0, 10.0, 20.0, 30.0, 40.0)]
        g = []
        for t in (5.0, 8.2, 10.0, 20.0, 20.6, 30.0, 40.0):
            inside = 8 < t < 20.5
            g += [own(t, role='guest', pid=1, stage='Space', world=gw if inside else '80460035'),
                  partner(t, pid=0, name='Alice', same=0 if inside else 1,
                          **dict(sp, world=hw if 5 < t < 25 and name == 'together_both_galaxy' else '80460035'))]
        got = scenario(tmp, name, h, g)
        check(('together' in got) == want, f'monitor: together: {name} ({got})')
    # BUG-1145 / BUG-1147: every trace line the mod writes is a record (a dropped line pairs the invariants with a
    # line seconds away): the galaxy view's world=-, a NaN position as Windows prints it, a state age of -0.0
    nan_own = own(30.0, role='guest', pid=1, stage='Space', world='4046000C').replace(
        'pos=(1.0 2.0 3.0)', 'pos=(-nan(ind) -nan(ind) -nan(ind))')
    for ln, kind in ((own(20.0, stage='Space', world='-'), 'own'), (nan_own, 'own'),
                     (partner(20.0, stage='Space', world='-', same=0), 'partner'),
                     (partner(20.0).replace('state_age=0.1 s', 'state_age=-0.0 s'), 'partner')):
        r = monitor.parse_line('guest', ln)
        check(r is not None and r['kind'] == kind, f'monitor: parses {kind} line {ln[40:140]!r}')
    got = scenario(tmp, 'puppet', *clean_pair(guest_sees=dict(puppet='hidden: not spawned (yet)')))
    check(got == {'puppet'}, f'monitor: puppet: a partner in the same place not shown ({got})')
    # Jumping across two different Space stars within one 10 s periodic interval emits two 0-ms entry
    # traces with different worlds; they must not be concatenated into a single missing-puppet run.
    h_jmp, g_jmp = clean_pair()
    g_jmp = [
        own(43.3, role='guest', pid=1, stage='Space', world='80460019'),
        partner(43.3, pid=0, name='Alice', stage='Space', world='80460019', same=1, puppet='hidden: not spawned (yet)'),
        own(48.5, role='guest', pid=1, stage='Space', world='8046001F'),
        partner(48.5, pid=0, name='Alice', stage='Space', world='8046001F', same=1, puppet='hidden: not spawned (yet)'),
        own(50.0, role='guest', pid=1, stage='Space', world='8046001F'),
        partner(50.0, pid=0, name='Alice', stage='Space', world='8046001F', same=1, puppet='shown'),
    ]
    got = scenario(tmp, 'puppet_star_hops', h_jmp, g_jmp)
    check(not got, f'monitor: puppet: single 0-ms entry traces in different stars are no violation ({got})')
    got = scenario(tmp, 'puppet_dead', *clean_pair(guest_sees=dict(puppet='hidden: partner dead', flags=17)))
    check(not got, f'monitor: puppet: a dead partner hidden is no violation ({got})')
    h, g = clean_pair()
    h = [x.replace('pending=0', 'pending=900') if 'partner' in x else x for x in h]
    got = scenario(tmp, 'link', h, g)
    check(got == {'link'}, f'monitor: link: pending 900 on a clean network ({got})')
    got = scenario(tmp, 'link_net', h, g, dict(netem=True))
    check(not got, f'monitor: link-degraded: pending 900 allowed under SPORE_NET ({got})')
    h_frz, g_frz = clean_pair()
    h_frz = [x.replace('pending=0', 'pending=1500') if 'partner' in x else x for x in h_frz]
    got = scenario(tmp, 'link_net_freeze', h_frz, g_frz, dict(netem=True))
    check('link' in got, f'monitor: link-degraded: sustained pending >= 1500 fails under SPORE_NET ({got})')
    h_age, g_age = clean_pair(host_sees=dict(age=15.0))
    got = scenario(tmp, 'link_net_age', h_age, g_age, dict(netem=True))
    check('link' in got, f'monitor: link-degraded: sustained state_age >= 15.0 fails under SPORE_NET ({got})')
    h_ld, g_ld = clean_pair(host_own=dict(stage='Load', avatar='no'))
    h_ld = [x.replace('pending=0', 'pending=1600') if 'partner' in x else x for x in h_ld]
    got = scenario(tmp, 'link_net_load', h_ld, g_ld, dict(netem=True))
    check(not got, f'monitor: link-degraded: pending 1600 during load is skipped ({got})')
    h, g = clean_pair()
    h = [x.replace('resends=', 'resends=9') if 'partner' in x else x for x in h]  # 90k, 95k, ...: ratio > 0.5
    h = [x.replace('resends=9', f'resends={900 * i}', 1) if 'partner' in x else x for i, x in enumerate(h)]
    got = scenario(tmp, 'resend', h, g)
    check('link' in got, f'monitor: link: a resend ratio over 0.5 for 3 lines ({got})')
    got = scenario(tmp, 'resend_net', h, g, dict(netem=True))
    check(not got, f'monitor: link-degraded: higher resend ratio allowed under SPORE_NET ({got})')
    # BUG-0405 / BUG-0415: a world transfer to the partner (and 15 s after it) is no link trouble; a storm that goes on
    # after it is
    share = ["12:00:00.000 [s 0.500] [INF] coop: world: sharing X\\Games\\Game0, planet Zorispe (10 files, 3523661 "
             "bytes, id 23E07504) with player 1"]
    got = scenario(tmp, 'resend_share', share + h + ["12:00:00.000 [s 60.0] [INF] coop: world: transfer to 1 queued "
                                                      "completely (3441 KB in 1.3 s, 2742 KB/s, rtt 25 ms)"], g)
    check(not got, f'monitor: link: resends while the host sends its world to the partner ({got})')
    got = scenario(tmp, 'resend_after', share + h + ["12:00:00.000 [s 10.0] [INF] coop: world: transfer to 1 queued "
                                                      "completely (3441 KB in 1.3 s, 2742 KB/s, rtt 25 ms)"], g)
    check('link' in got, f'monitor: link: a resend storm that goes on 15 s after the transfer ({got})')
    got = scenario(tmp, 'resend_other', [x.replace('with player 1', 'with player 2') for x in share] + h, g)
    check('link' in got, f'monitor: link: a transfer to another player does not cover this one ({got})')
    # BUG-0439: two world shares 18 s apart (busy_gate's share_cinematic + share_paused, 3.3 MB each): the resend
    # ratio over 0.5 on the three trace lines that span both transfers is the transfers', not the link's (the
    # BUG-0415 rule covers it); share_after=-1 (no share rule) shows that the case is the failing one
    h, g = clean_pair(n=8)
    hi = iter([0, 600, 1500, 2200, 2205, 2210, 2215, 2220])  # resends: +600, +900, +700 per 1000 sent at s 11-31
    h = [x.replace(f'resends={5 * k}/', f'resends={next(hi)}/') if 'partner' in x else x
         for k, x in zip([i // 2 for i in range(len(h))], h)]
    two = (["12:00:00.000 [s 0.500] [INF] coop: world: sharing X\\Games\\Game0, planet Zorispe (10 files, 3523661 "
            "bytes, id 23E07504) with player 1",
            "12:00:00.000 [s 3.0] [INF] coop: world: transfer to 1 queued completely (3441 KB in 2.6 s, 1300 KB/s, rtt 25 ms)",
            "12:00:00.000 [s 18.5] [INF] coop: world: sharing X\\Games\\Game0, planet Zorispe (10 files, 3523661 "
            "bytes, id 23E07505) with player 1",
            "12:00:00.000 [s 21.2] [INF] coop: world: transfer to 1 queued completely (3441 KB in 2.6 s, 1300 KB/s, rtt 25 ms)"])
    got = scenario(tmp, 'two_shares', two + h, g)
    check(not got, f'monitor: link: two world shares 18 s apart are no unhealthy link (BUG-0439) ({got})')
    got = scenario(tmp, 'two_shares_norule', two + h, g, dict(share_after=-1))
    check('link' in got, f'monitor: link: the same lines without the share rule are a violation (the case bites) ({got})')
    got = scenario(tmp, 'totals', *clean_pair(host_own=dict(res='food=40'), guest_own=dict(res='food=12')))
    check(got == {'totals'}, f'monitor: totals: food 40 on the host, 12 on the guest for a minute ({got})')
    got = scenario(tmp, 'dna', *clean_pair(host_own=dict(dna=120), guest_own=dict(dna=95)))
    check(got == {'totals'}, f'monitor: totals: dna 120 / 95 ({got})')
    # BUG-1310: own DNA per player (WP-D): the host's line lists each own wallet (dna_own=<id>:<v>), the guest's DNA is
    # compared with it and the bars (bar=, the party's) with each other; a guest it does not list plays the shared pool
    def own_pair(host_tail, guest_dna, guest_tail):
        h, g = clean_pair(host_own=dict(dna=150), guest_own=dict(dna=guest_dna))
        return ([x + host_tail if 'trace: host' in x else x for x in h],
                [x + guest_tail if 'trace: guest' in x else x for x in g])
    for name, args, want in (('own_dna_ok', (' bar=150 dna_own=1:120', 120, ' bar=150'), set()),
                             ('own_dna_wallet', (' bar=150 dna_own=1:120', 150, ' bar=150'), {'totals'}),
                             ('own_dna_bar', (' bar=150 dna_own=1:120', 120, ' bar=180'), {'totals'}),
                             ('own_dna_other_guest', (' bar=150 dna_own=2:120', 120, ' bar=150'), {'totals'}),
                             ('own_dna_shared', (' bar=150', 120, ' bar=150'), {'totals'}),
                             ('own_dna_two', (' bar=150 dna_own=2:90,1:120', 120, ' bar=150'), set()),
                             ('own_progress_ok', (' bar=3030 own_progress=1', 20, ' bar=20 own_progress=1'), set())):
        got = scenario(tmp, name, *own_pair(*args))
        check(got == want, f'monitor: totals: {name} ({got})')
    got = scenario(tmp, 'totals_ok', *clean_pair(host_own=dict(res='food=40'), guest_own=dict(res='food=40(unsynced)')))
    check(not got, f'monitor: totals: an unsynced value is not compared ({got})')
    got = scenario(tmp, 'hp', *clean_pair(guest_own=dict(hp=3), host_sees=dict(hp=10)))
    check(got == {'hp'}, f'monitor: hp: the guest at 3/10 by its own game, 10/10 on the host ({got})')
    got = scenario(tmp, 'maxhp', *clean_pair(guest_own=dict(hp=10, maxhp=16), host_sees=dict(hp=10, maxhp=10)))
    check(got == {'hp'}, f'monitor: hp: another max hp ({got})')
    # BUG-1386: the host's line of a guest that is not in a world (reloading: flags 0x0, hp 0/0) is not compared with
    # the guest's own line of the session it comes back to; the same 0/0 with the guest in the world still is
    got = scenario(tmp, 'hp_not_in_world', *clean_pair(host_sees=dict(hp=0, maxhp=0, flags=0,
                                                                      puppet='hidden: partner not in a world')))
    check('hp' not in got, f'monitor: hp: a partner not in a world (flags 0x0, hp 0/0) is no hp violation ({got})')
    got = scenario(tmp, 'hp_zero_in_world', *clean_pair(host_sees=dict(hp=0, maxhp=0, flags=1)))
    check('hp' in got, f'monitor: hp: hp 0/0 of a partner in the world still is one ({got})')
    got = scenario(tmp, 'apart', *clean_pair(n=14, guest_own=dict(stage='Tribe', world='11112222'),
                                             guest_sees=dict(same=0, puppet='hidden: partner in another mode'),
                                             host_sees=dict(same=0, puppet='hidden: partner in another mode')))
    check(got == {'stage_apart'}, f'monitor: stage_apart: the guest in Tribe for 2 minutes while the host plays Creature ({got})')
    got = scenario(tmp, 'apart_space', *clean_pair(n=14, host_own=dict(stage='Space', world='80460035'),
                                                   guest_own=dict(stage='Space', world='40460035'),
                                                   guest_sees=dict(same=0, stage='Space', puppet='hidden: partner in another world'),
                                                   host_sees=dict(same=0, stage='Space', puppet='hidden: partner in another world')))
    check(not got, f'monitor: stage_apart: two star systems in Space are no violation ({got})')
    # BUG-0382: the host's share waits for its ship to leave the planet (declared on its trace line)
    h, g = clean_pair(n=14, guest_own=dict(stage='Civilization', world='BF000B7B'),
                      host_own=dict(stage='Space', world='40AE3044'),
                      guest_sees=dict(same=0, stage='Space', puppet='hidden: partner in another mode'),
                      host_sees=dict(same=0, stage='Civilization', puppet='hidden: partner in another mode'))
    got = scenario(tmp, 'apart_civ_space', h, g)
    check(got == {'stage_apart'}, f'monitor: stage_apart: guests in Civ 2 minutes after the host entered Space ({got})')
    h = [x + ' share_wait=planet' if 'trace: host' in x else x for x in h]
    got = scenario(tmp, 'apart_planet', h, g)
    check(not got, f'monitor: stage_apart: no violation while the host says its share waits for the planet ({got})')
    # BUG-0380: a Civ treasury that grows 400 per 10 s; the guest's line lies between two host lines
    h, g = clean_pair(n=10, host_own=dict(stage='Civilization', world='BF000B7B'),
                      guest_own=dict(stage='Civilization', world='BF000B7B'))
    h = [x.replace('dna=50', f'dna=-1 money={1000 + 40 * float(x.split("[s ")[1].split("]")[0]):.0f}')
         if 'trace: host' in x else x for x in h]
    g = [x.replace('dna=50', f'dna=-1 money={1000 + 40 * (float(x.split("[s ")[1].split("]")[0]) + 3):.0f}')
         if 'trace: guest' in x else x for x in g]
    got = scenario(tmp, 'money_ramp', h, g)
    check(not got, f'monitor: totals: a growing treasury sampled between two host lines is no violation ({got})')
    g = [x.replace('money=', 'money=1') if 'trace: guest' in x else x for x in g]  # 1xxxx: 10000 more
    got = scenario(tmp, 'money_apart', h, g)
    check(got == {'totals'}, f'monitor: totals: a treasury 10000 apart while it grows is a violation ({got})')
    h, g = clean_pair()
    h.append('12:00:00.000 [s 50.0] [INF] coop: tiles: pool 125/512, host list 51, partner lists 3 (74 tiles), level 3, '
             'flushes 6, full 0; cell pool 3900/4096')
    got = scenario(tmp, 'pool', h, g)
    check(got == {'objects'}, f'monitor: objects: the cell pool at 95 % ({got})')
    # the hooks stay off until the mod writes their field, then they are available
    tl = monitor.Timeline()
    for line in clean_pair()[0]:
        tl.add(monitor.parse_line('host', line))
    hooks = {c.name: c(monitor.DEFAULTS).available(tl) for c in monitor.HOOKS}
    check(not any(hooks.values()), f'monitor: the hooks wait for their mod output ({hooks})')
    tl.add(monitor.parse_line('host', partner(99) + ' drawn=(1 2 3)'))
    check(monitor.HOOKS[0](monitor.DEFAULTS).available(tl), 'monitor: the drawn hook is available once a line has drawn=')
    check(all(monitor.NEEDS.get(c.name) for c in monitor.HOOKS), 'monitor: every hook says what mod output it needs')
    field_cases(tmp)
    # the live thread over growing logs, no console
    paths = {w: os.path.join(tmp, f'live.{w}.log') for w in ('host', 'guest')}
    for p in paths.values():
        open(p, 'w').write('12:00:00.000 [INF] sporekit: an older test\'s line\n')
    lines_out = []
    w = monitor.Watch({who: (0, p) for who, p in paths.items()}, dict(period=0.05), out=lines_out.append)
    w.start()
    h, g = clean_pair(guest_sees=dict(puppet='hidden: not spawned (yet)'))
    for a, b in zip(h, g):
        with open(paths['host'], 'a') as f:
            f.write(a + '\n')
        with open(paths['guest'], 'a') as f:
            f.write(b + '\n')
        time.sleep(0.02)
    time.sleep(0.3)
    v = w.stop()
    check(any(x.startswith('MONITOR-VIOLATION puppet guest:') for x in lines_out) and len(v) == len(lines_out),
          f'monitor: the live thread prints a violation once ({lines_out[:2]})')


def aligned_pair(n=8, host_own='', guest_own='', host_sees='', guest_sees='', **kw):
    """clean_pair with the trace lines on the session clock's 10 s marks (the monitor fields' timing) and
    the given monitor fields at the end of the lines (a callable: k -> the fields of the k-th line)"""
    f = lambda x, k: x(k) if callable(x) else x  # noqa: E731
    h, g = [], []
    for k in range(n):
        t = 10.0 * k + 0.01
        link = (5 * k, 1000 * (k + 1), 0, 0)
        h += [own(t, **kw.get('h', {})) + f(host_own, k), partner(t, link=link, **kw.get('hs', {})) + f(host_sees, k)]
        g += [own(t + 0.02, role='guest', pid=1, **kw.get('g', {})) + f(guest_own, k),
              partner(t + 0.02, pid=0, name='Alice', link=link) + f(guest_sees, k)]
    return h, g


def field_cases(tmp):
    """the invariants over the mod's monitor fields (monitor.FIELDS): quiet on a clean pair, caught on a
    planted problem"""
    # own pos=(1.0 2.0 3.0) on both machines' own lines
    got = scenario(tmp, 'f_clean', *aligned_pair(
        host_own=' agl=0.02 parts=40:0000ABCD', guest_own=' agl=-0.03 parts=40:0000ABCD proxy_under=0 proxy_stuck=0',
        host_sees=' drawn=(1.5 2.0 3.0) drawn_v=0.0 agl=0.00 puppet_hp=10/10',
        guest_sees=' drawn=(1.0 2.5 3.0) drawn_v=0.0 agl=-0.04 puppet_hp=10/10'))
    check(not got, f'monitor fields: a clean pair has no violation ({got})')
    got = scenario(tmp, 'f_drawn', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0'))
    check(got == {'drawn'}, f'monitor: drawn: the host draws the guest 8 m off its own position ({got})')
    got = scenario(tmp, 'f_drawn_fast', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=30.0'))
    check(not got, f'monitor: drawn: 8 m behind a partner running 30 m/s is the lag ({got})')
    # BUG-0711: a copy without news for 3.6 s (a dead link) is not judged; drawn_age -1 (the rule before it) judges it
    got = scenario(tmp, 'f_drawn_stale', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', hs=dict(age=3.6)))
    check(not got, f'monitor: drawn: a copy whose state is 3.6 s old is the link\'s, not the drawing\'s ({got})')
    got = scenario(tmp, 'f_drawn_stale_off', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', hs=dict(age=3.6)),
                   dict(drawn_age=-1))
    check(got == {'drawn'}, f'monitor: drawn: drawn_age -1 judges a stale copy as before ({got})')
    got = scenario(tmp, 'f_drawn_space', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0',
                                                       h=dict(stage='Space'), g=dict(stage='Space')))
    check(not got, f'monitor: drawn: 8 m in Space is within its limit ({got})')
    # BUG-0416: Tribe / Civ pointers: the copy at rest 8 m off a pointer that stood still is a violation, a pointer that
    # jumped 0.1 s before the mark is not (its copy still rests at the old point); without ptr_still= as before
    tr = dict(h=dict(stage='Tribe'), g=dict(stage='Tribe'), hs=dict(stage='Tribe'))
    got = scenario(tmp, 'f_drawn_ptr', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', guest_own=' ptr_still=30.0', **tr))
    check(got == {'drawn'}, f'monitor: drawn: a resting Tribe pointer drawn 8 m off ({got})')
    got = scenario(tmp, 'f_drawn_jump', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', guest_own=' ptr_still=0.1', **tr))
    check(not got, f'monitor: drawn: a Tribe pointer that jumped 0.1 s before the mark, its copy not yet ({got})')
    got = scenario(tmp, 'f_drawn_old', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', **tr))
    check(got == {'drawn'}, f'monitor: drawn: a Tribe log without ptr_still= is judged as before ({got})')
    # BUG-0681: Cell level change: the guest's own line in world scale 8, the host's in 1: the host draws the guest at its
    # own pos x 8 (the same point in the host's scale); a log without wscale= and drawn_scale 0 compare raw
    ce = dict(h=dict(stage='Cell'), g=dict(stage='Cell'), hs=dict(stage='Cell'))
    got = scenario(tmp, 'f_drawn_scale', *aligned_pair(host_sees=' drawn=(8.0 16.0 24.0) drawn_v=0.0', host_own=' wscale=1',
                                                       guest_own=' wscale=8', **ce))
    check(not got, f'monitor: drawn: Cell positions in two world scales are compared in one ({got})')
    got = scenario(tmp, 'f_drawn_scale_off', *aligned_pair(host_sees=' drawn=(8.0 16.0 24.0) drawn_v=0.0', host_own=' wscale=1',
                                                           guest_own=' wscale=8', **ce), dict(drawn_scale=0))
    check(got == {'drawn'}, f'monitor: drawn: drawn_scale=0 (the rule before BUG-0681) compares raw ({got})')
    got = scenario(tmp, 'f_drawn_scale_real', *aligned_pair(host_sees=' drawn=(16.0 16.0 24.0) drawn_v=0.0', host_own=' wscale=1',
                                                            guest_own=' wscale=8', **ce))
    check(got == {'drawn'}, f'monitor: drawn: a Cell puppet 8 m off in one scale is still a violation ({got})')
    got = scenario(tmp, 'f_drawn_scale_old', *aligned_pair(host_sees=' drawn=(8.0 16.0 24.0) drawn_v=0.0', **ce))
    check(got == {'drawn'}, f'monitor: drawn: a Cell log without wscale= is compared raw ({got})')
    got = scenario(tmp, 'f_drawn_off', *aligned_pair(host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', guest_own=' ptr_still=0.1', **tr),
                   dict(drawn_still=-1))
    check(got == {'drawn'}, f'monitor: drawn: drawn_still=-1 (the rule before BUG-0416) judges the jumped pointer ({got})')
    got = scenario(tmp, 'f_under', *aligned_pair(host_sees=' drawn=(1.0 2.0 3.0) drawn_v=0.0 agl=-0.90'))
    check(got == {'ground'}, f'monitor: ground: the guest\'s puppet 0.9 m under the host\'s ground ({got})')
    got = scenario(tmp, 'f_under_own', *aligned_pair(guest_own=' agl=-1.20'))
    check(got == {'ground'}, f'monitor: ground: the guest\'s own creature under the ground ({got})')
    got = scenario(tmp, 'f_over', *aligned_pair(guest_own=' agl=0.01', host_sees=' agl=4.50'))
    check(got == {'ground'}, f'monitor: ground: the puppet 4.5 m up while its player walks on the ground ({got})')
    got = scenario(tmp, 'f_over_rock', *aligned_pair(guest_own=' agl=6.00', host_sees=' agl=6.10'))
    check(not got, f'monitor: ground: puppet and player both on a rock 6 m over the terrain ({got})')
    got = scenario(tmp, 'f_tribe_hi', *aligned_pair(host_own=' agl=0.00 agl_hi=7.00', h=dict(stage='Tribe'),
                                                    g=dict(stage='Tribe')))
    check(got == {'ground'}, f'monitor: ground: a tribe member 7 m over the ground ({got})')
    # BUG-0945: a member that stays up (agl_held grows) is caught; members thrown by blows at two marks in a row
    # (each up for a second or two) are not; agl_hold=0 is the rule before
    tribe = dict(h=dict(stage='Tribe'), g=dict(stage='Tribe'))
    got = scenario(tmp, 'f_tribe_hang', *aligned_pair(
        host_own=lambda k: f' agl=0.00 agl_hi=5.60 agl_held={10.0 * k + 2.5:.1f}', **tribe))
    check(got == {'ground'}, f'monitor: ground: a tribe member up for 12 s and more without a break ({got})')
    toss = lambda k: f' agl=0.00 agl_hi={4.4 + k % 3:.2f} agl_held={0.5 + 0.5 * (k % 3):.1f}'  # noqa: E731
    got = scenario(tmp, 'f_tribe_toss', *aligned_pair(host_own=toss, **tribe))
    check(not got, f'monitor: ground: tribe members thrown up by blows at every mark, each for under 2 s ({got})')
    got = scenario(tmp, 'f_tribe_toss_old', *aligned_pair(host_own=toss, **tribe), dict(agl_hold=0))
    check(got == {'ground'}, f'monitor: ground: agl_hold=0 (the rule before BUG-0945) fails the thrown members ({got})')
    got = scenario(tmp, 'f_php', *aligned_pair(host_sees=' puppet_hp=10/10', g=dict(hp=4), hs=dict(hp=4)))
    check(got == {'puppet_hp'}, f'monitor: puppet_hp: the guest at 4/10, its creature on the host full ({got})')
    # BUG-0953: the puppet off its player's health in opposite directions on the lines in a row (the state lag at a
    # revive, then at the killing blow) is no puppet keeping a wrong health; php_same_way 0 (the rule before) fails it
    flip = lambda k: f' puppet_hp={0 if k % 2 else 10}/10'  # noqa: E731
    got = scenario(tmp, 'f_php_flip', *aligned_pair(host_sees=flip, g=dict(hp=5), hs=dict(hp=5)))
    check(not got, f'monitor: puppet_hp: lines off in opposite directions are the lag at health jumps ({got})')
    got = scenario(tmp, 'f_php_flip_old', *aligned_pair(host_sees=flip, g=dict(hp=5), hs=dict(hp=5)), dict(php_same_way=0))
    check(got == {'puppet_hp'}, f'monitor: puppet_hp: php_same_way 0 judges them as before ({got})')
    # BUG-1061: two sessions of one test share the session clock (each starts at s 0): the guest's lines of a Creature
    # session were judged against the guest's own Cell lines of the session before (6/6 at the same s) when those
    # came closer in time; same_session 0 (the rule before) fails it
    cell_h, cell_g = aligned_pair(h=dict(stage='Cell', world='9652F8AD', hp=6, maxhp=6),
                                  g=dict(stage='Cell', world='9652F8AD', hp=6, maxhp=6),
                                  hs=dict(stage='Cell', world='9652F8AD', hp=6, maxhp=6))
    cre_h, cre_g = aligned_pair(host_sees=' puppet_hp=18/18', g=dict(hp=18, maxhp=18), hs=dict(hp=18, maxhp=18))
    shift = lambda lines, d: [re.sub(r'\[s ([\d.]+)\]', lambda m: f'[s {float(m.group(1)) + d:.3f}]', ln) for ln in lines]  # noqa: E731
    two = (cell_h + shift(cre_h, 0.02), cell_g + shift(cre_g, -0.015))
    got = scenario(tmp, 'f_php_sessions', *two)
    check(not got, f'monitor: puppet_hp: a line is judged against the subject\'s own line of the same stage and world ({got})')
    got = scenario(tmp, 'f_php_sessions_old', *two, dict(same_session=0))
    check('puppet_hp' in got, f'monitor: puppet_hp: same_session 0 matches the session before at the same clock ({got})')
    # BUG-1194: two sessions of the same stage and world (the guest left and joined again, sreport_leave
    # 20261116-025154): the host's lines of the first were judged against the guest's own lines of the second at the
    # same s (closer by some ms), 8 m off; lines of one session share the wall clock's session start (wall - s), so
    # only the subject's lines of that session count; same_clock 0 (the rule before) fails it
    def walled(lines, start, pos=None):
        out = []
        for ln in lines:
            t = float(re.search(r'\[s ([\d.]+)\]', ln).group(1))
            w = start + t
            ln = f'{int(w // 3600):02d}:{int(w % 3600 // 60):02d}:{w % 60:06.3f}' + ln[len('12:00:00.000'):]
            out.append(ln.replace('pos=(1.0 2.0 3.0)', f'pos={pos}') if pos else ln)
        return out
    ce1 = dict(h=dict(stage='Cell', world='9652F8AD'), g=dict(stage='Cell', world='9652F8AD'),
               hs=dict(stage='Cell', world='9652F8AD'))
    a_h, a_g = aligned_pair(n=4, host_sees=' drawn=(1.0 2.0 3.0) drawn_v=0.0', **ce1)
    b_h, b_g = aligned_pair(n=4, host_sees=' drawn=(9.0 2.0 3.0) drawn_v=0.0', **ce1)
    two = (walled(a_h, 43200) + walled(b_h, 43320),
           walled(a_g, 43200) + walled(shift(b_g, -0.015), 43320, pos='(9.0 2.0 3.0)'))
    got = scenario(tmp, 'f_drawn_sessions', *two)
    check(not got, f'monitor: drawn: a line is judged against the subject\'s own line of the same session ({got})')
    got = scenario(tmp, 'f_drawn_sessions_old', *two, dict(same_clock=0))
    check('drawn' in got, f'monitor: drawn: same_clock 0 matches the next session at the same clock ({got})')
    h, g = aligned_pair()
    h.append("12:00:00.000 [s 33.0] [INF] coop: damage: 1 hit by pack owner=npc posse=1 amount=2.5 forwarded")
    g.append("12:00:00.000 [s 33.1] [INF] coop: damage: 1 hit by proxy owner=npc posse=? amount=2.5 from the host")
    got = scenario(tmp, 'f_posse', h, g)
    check(got == {'posse_damage'}, f'monitor: posse_damage: the host\'s pack hit the guest ({got})')
    h, g = aligned_pair()
    h.append("12:00:00.000 [s 33.0] [INF] coop: damage: 1 hit by pack owner=npc posse=1 amount=0.0 dropped (npc.party_peace)")
    h.append("12:00:00.000 [s 34.0] [INF] coop: damage: 0 hit by npc owner=npc posse=0 amount=3.0")
    got = scenario(tmp, 'f_posse_ok', h, g)
    check(not got, f'monitor: posse_damage: a dropped party hit and an NPC\'s hit are no violation ({got})')
    got = scenario(tmp, 'f_parts', *aligned_pair(n=14, host_own=lambda k: f' parts={40 if k < 3 else 42}:0000ABCD',
                                                 guest_own=' parts=40:0000ABCD'))
    check(got == {'unlocks'}, f'monitor: unlocks: the host unlocked 2 parts, the guest still at 40 a minute later ({got})')
    got = scenario(tmp, 'f_parts_ok', *aligned_pair(n=14, host_own=lambda k: f' parts={40 if k < 3 else 42}:0000ABCD',
                                                    guest_own=lambda k: f' parts={40 if k < 5 else 42}:0000ABCD'))
    check(not got, f'monitor: unlocks: the guest gets the host\'s new parts within a minute ({got})')
    got = scenario(tmp, 'f_proxy', *aligned_pair(guest_own=lambda k: f' proxy_under={1 if k > 3 else 0} proxy_stuck=0'))
    check(got == {'proxies'}, f'monitor: proxies: a proxy under the ground on 4 lines ({got})')
    got = scenario(tmp, 'f_proxy_once', *aligned_pair(guest_own=lambda k: f' proxy_under=0 proxy_stuck={1 if k == 3 else 0}'))
    check(not got, f'monitor: proxies: one line with a stuck proxy is no violation ({got})')


def netem_cases():
    import netem

    def run(spec, seconds=600, rate=100, size=200, seed=3):
        m = netem.Model(spec, seed, 0.0)
        sent, got = [], []
        n = int(seconds * rate)
        for i in range(n):
            t = i / rate
            d = m.decide(i % 2, size, t)
            sent.append(t)
            got.append(d)
        return m, sent, got
    m, sent, got = run('loss=0.1')
    loss = sum(not g for g in got) / len(got)
    check(0.09 < loss < 0.11, f'netem: loss=0.1 loses {loss:.3f}')
    m, sent, got = run('delay=50,jitter=20')
    d = [g[0] - t for t, g in zip(sent, got)]
    check(0.030 <= min(d) and max(d) <= 0.070 and abs(sum(d) / len(d) - 0.05) < 0.002,
          f'netem: delay 50 +- 20 ms ({min(d) * 1000:.0f}..{max(d) * 1000:.0f} ms)')
    m, sent, got = run('burst_every=20,burst_s=3,burst_loss=0.3', seconds=3000)
    loss = sum(not g for g in got) / len(got)
    want = 3 / 23 * 0.3
    # loss in 5 s windows: bursts, not a steady trickle
    win = {}
    for t, g in zip(sent, got):
        w = win.setdefault(int(t // 5), [0, 0])
        w[0] += 1
        w[1] += not g
    heavy = sum(1 for a, b in win.values() if b / a >= 0.1)
    clean = sum(1 for a, b in win.values() if b == 0)
    check(abs(loss - want) < want * 0.35 and 90 < m.stats['bursts'] < 170 and heavy >= 40 and clean >= 300,
          f'netem: Gilbert-Elliott bursts: loss {loss:.3f} (expected {want:.3f}), {m.stats["bursts"]} bursts, '
          f'{heavy} 5 s windows with >= 10 % loss, {clean} without loss')
    m, sent, got = run('delay=40,spike_every=30,spike_s=3,spike_ms=250', seconds=600)
    d = [g[0] - t for t, g in zip(sent, got)]
    hi = sum(1 for x in d if x > 0.25) / len(d)
    check(m.stats['spikes'] >= 15 and 0.05 < hi < 0.16, f'netem: spikes: {m.stats["spikes"]}, {hi:.1%} of the packets '
                                                       f'over 250 ms')
    m, sent, got = run('delay=35,step=30:200/60:35', seconds=90)
    d = {int(t): g[0] - t for t, g in zip(sent, got)}
    check(abs(d[10] - 0.035) < 1e-6 and abs(d[45] - 0.2) < 1e-6 and abs(d[80] - 0.035) < 1e-6,
          f'netem: a latency step at 30 s to 200 ms and back at 60 s ({d[10]:.3f}, {d[45]:.3f}, {d[80]:.3f})')
    m, sent, got = run('rate=512,queue=400', seconds=60, rate=200, size=1000)
    up = [g[0] for t, g, i in zip(sent, got, range(len(got))) if g and i % 2 == 0]
    thr = len(up) * 1000 * 8 / (max(up) - min(up)) / 1000
    worst = max(g[0] - t for t, g in zip(sent, got) if g)
    check(480 < thr < 530 and m.stats['rate_drop'] > 0 and worst <= 0.41,
          f'netem: rate=512 kbit/s carries {thr:.0f} kbit/s, drops {m.stats["rate_drop"]} past the 400 ms queue '
          f'(longest wait {worst * 1000:.0f} ms)')
    m, sent, got = run('dup=0.05')
    dups = sum(len(g) == 2 for g in got) / len(got)
    check(0.04 < dups < 0.06, f'netem: dup=0.05 duplicates {dups:.3f}')
    ok = all(netem.parse(k) for k in netem.PRESETS)
    try:
        netem.parse('delay=10,lsos=0.1')
        typo = False
    except ValueError:
        typo = True
    check(ok and typo, 'netem: every preset parses, a misspelt key is refused')
    ports = {(n, w): netem.port_of(n, w) for n in range(1, 11) for w in ('guest', 'extra1', 'extra2')}
    check(len(set(ports.values())) == 30, 'netem: every guest of every lane has its own proxy port')
    # two guests through their own proxies: the host sees two addresses, each guest gets its own answers
    import socket
    host = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    host.bind(('127.0.0.1', 0))
    host.settimeout(0.05)
    px = [netem.Proxy(0, host.getsockname()[1], 'delay=5', seed=i) for i in (1, 2)]
    gs = []
    for i, p in enumerate(px):
        g = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        g.bind(('127.0.0.1', 0))
        g.settimeout(1.0)
        g.sendto(f'hello {i}'.encode(), p.a.getsockname())
        gs.append(g)
    seen = {}
    t0 = time.time()
    while len(seen) < 2 and time.time() - t0 < 2:
        try:
            data, addr = host.recvfrom(100)
        except socket.timeout:
            continue
        seen[addr] = data
        host.sendto(b're ' + data, addr)
    answers = []
    for g in gs:
        try:
            answers.append(g.recvfrom(100)[0])
        except socket.timeout:
            answers.append(None)
    for p in px:
        p.stop = True
    check(len(seen) == 2 and answers == [b're hello 0', b're hello 1'],
          f'netem: two guests through two proxies: {len(seen)} host-side addresses, answers {answers}')
    # the players preset: rtt 70-150 ms most of the time (one-way delay doubled)
    m, sent, got = run('players', seconds=1200)
    rtt = sorted(2 * (g[0] - t) for t, g in zip(sent, got) if g)
    med, p99 = rtt[len(rtt) // 2], rtt[int(len(rtt) * 0.995)]
    check(0.07 <= med <= 0.15 and p99 >= 0.4, f'netem: players: median rtt {med * 1000:.0f} ms, 99.5 % {p99 * 1000:.0f} ms')
    # netem v2: mtu=1280 drops oversized datagrams (> 1280 B) and passes <= 1280 B
    m_mtu = netem.Model('mtu=1280', seed=1, now=0.0)
    ok_fit = len(m_mtu.decide(0, 1280, 0.1)) == 1
    drop_up = len(m_mtu.decide(0, 1281, 0.2)) == 0
    drop_dn = len(m_mtu.decide(1, 1400, 0.3)) == 0
    check(ok_fit and drop_up and drop_dn and m_mtu.stats['mtu_drop'] == 2 and m_mtu.stats['lost'] == 2,
          f'netem: mtu=1280 passes 1280 B and drops > 1280 B ({m_mtu.stats})')
    # netem v2: home_asym preset parses and exercises mtu + reorder
    hp = netem.parse('home_asym')
    m_ha = netem.Model('home_asym', seed=5, now=0.0)
    ha_big_drops = sum(not m_ha.decide(0, 1350, i * 0.01) for i in range(50))
    ha_ok = sum(bool(m_ha.decide(1, 500, 1.0 + i * 0.01)) for i in range(400))
    check(hp['mtu'] == 1280 and hp['up_rate'] == 1500 and hp['down_rate'] == 20000 and hp['shared_up_rate'] == 1500
          and ha_big_drops == 50 and m_ha.stats['mtu_drop'] == 50 and ha_ok > 350 and m_ha.stats['reordered'] > 0,
          f'netem: home_asym preset ({m_ha.stats})')
    # netem v2: reorder delays a fraction by reorder_ms and produces out-of-order deliveries
    m_ro = netem.Model('delay=20,reorder=0.25,reorder_ms=40', seed=7, now=0.0)
    ro_arr = [m_ro.decide(0, 200, i * 0.01)[0] for i in range(2000)]
    inversions = sum(1 for a, b in zip(ro_arr, ro_arr[1:]) if a > b)
    ro_frac = m_ro.stats['reordered'] / 2000
    check(0.20 < ro_frac < 0.30 and inversions > 200,
          f'netem: reorder=0.25 reordered {ro_frac:.3f} with {inversions} arrival inversions')
    # netem v2: asymmetric up_rate/down_rate + per-direction delay/loss overrides
    m_as = netem.Model('up_rate=500,down_rate=5000,queue=300', seed=2, now=0.0)
    as_up, as_dn = [], []
    for i in range(6000):
        t = i * 0.005  # 200 pkt/s per direction = 1600 kbit/s each at 1000 B
        du = m_as.decide(0, 1000, t)
        dd = m_as.decide(1, 1000, t)
        if du:
            as_up.append(du[0])
        if dd:
            as_dn.append(dd[0])
    up_thr = len(as_up) * 1000 * 8 / (max(as_up) - min(as_up)) / 1000
    dn_thr = len(as_dn) * 1000 * 8 / (max(as_dn) - min(as_dn)) / 1000
    m_dir = netem.Model('delay=50,loss=0.1,up_delay=10,down_delay=80,up_loss=0.0,down_loss=0.5', seed=4, now=0.0)
    d0 = [m_dir.decide(0, 200, i * 0.01) for i in range(1000)]
    d1 = [m_dir.decide(1, 200, i * 0.01) for i in range(1000)]
    l0 = sum(not x for x in d0) / 1000
    l1 = sum(not x for x in d1) / 1000
    del0 = d0[0][0] - 0.0
    del1 = next(x[0] - i * 0.01 for i, x in enumerate(d1) if x)
    check(450 < up_thr < 550 and dn_thr > 1500 and len(as_dn) == 6000 and l0 == 0.0 and 0.43 < l1 < 0.57
          and abs(del0 - 0.010) < 1e-6 and abs(del1 - 0.080) < 1e-6,
          f'netem: asymmetric up/down rate ({up_thr:.0f}/{dn_thr:.0f} kbit/s), loss ({l0:.2f}/{l1:.2f}), '
          f'delay ({del0 * 1000:.0f}/{del1 * 1000:.0f} ms)')
    # netem v2: shared_up_rate across 2 models sharing one SharedBucket caps combined host->guest egress
    sb = netem.SharedBucket(0.0)
    s1 = netem.Model('shared_up_rate=1000,queue=300', seed=1, now=0.0, shared_bucket=sb)
    s2 = netem.Model('shared_up_rate=1000,queue=300', seed=2, now=0.0, shared_bucket=sb)
    all_dn = []
    for i in range(3000):
        # 100 pkt/s * 1000 B = 800 kbit/s per model (staggered by 5 ms) -> 1600 kbit/s combined
        for off, sm in ((0.0, s1), (0.005, s2)):
            d = sm.decide(1, 1000, i * 0.01 + off)
            if d:
                all_dn.append(d[0])
    sh_thr = len(all_dn) * 1000 * 8 / (max(all_dn) - min(all_dn)) / 1000
    check(920 < sh_thr < 1080 and s1.stats['rate_drop'] > 0 and s2.stats['rate_drop'] > 0,
          f'netem: shared_up_rate=1000 across 2 models carries {sh_thr:.0f} kbit/s combined '
          f'(drops {s1.stats["rate_drop"]}/{s2.stats["rate_drop"]})')
    # netem v2: Proxy.rebind() rotates host-facing UDP port cleanly without breaking forwarding
    rb_host = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    rb_host.bind(('127.0.0.1', 0))
    rb_host.settimeout(1.0)
    rb_px = netem.Proxy(0, rb_host.getsockname()[1], 'delay=5', seed=9)
    rb_guest = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    rb_guest.bind(('127.0.0.1', 0))
    rb_guest.settimeout(1.0)
    rb_guest.sendto(b'before', rb_px.a.getsockname())
    d_pre, addr_pre = rb_host.recvfrom(100)
    rb_host.sendto(b'ok1', addr_pre)
    ans_pre, _ = rb_guest.recvfrom(100)
    new_addr = rb_px.rebind()
    rb_guest.sendto(b'after', rb_px.a.getsockname())
    d_post, addr_post = rb_host.recvfrom(100)
    rb_host.sendto(b'ok2', addr_post)
    ans_post, _ = rb_guest.recvfrom(100)
    rb_px.stop = True
    # periodic rebind_every timer
    rb_auto = netem.Proxy(0, rb_host.getsockname()[1], 'rebind_every=0.08', seed=10)
    time.sleep(0.25)
    auto_rebinds = rb_auto.stats['rebinds']
    rb_auto.stop = True
    for s in (rb_host, rb_guest):
        s.close()
    check(d_pre == b'before' and ans_pre == b'ok1' and d_post == b'after' and ans_post == b'ok2'
          and addr_pre != addr_post and addr_post == new_addr and rb_px.stats['rebinds'] == 1
          and auto_rebinds >= 1,
          f'netem: Proxy.rebind() rotated {addr_pre[1]}->{addr_post[1]} (rebinds={rb_px.stats["rebinds"]}, '
          f'auto={auto_rebinds})')


def fps_cases():
    import twoinst
    check(twoinst.fps_limits('host:15,guest:30,extra:20') == {'host': 15, 'guest': 30, 'extra': 20},
          'fps: host:15,guest:30,extra:20')
    lim = twoinst.fps_limits('15')
    check(lim == {'host': 15, 'guest': 15, 'extra': 15} and twoinst.fps_of('extra2', lim) == 15, 'fps: one number for all')
    check(twoinst.fps_of('extra1', twoinst.fps_limits('extra1:10')) == 10 and
          twoinst.fps_of('extra2', twoinst.fps_limits('extra1:10')) is None, 'fps: one extra guest')
    try:
        twoinst.fps_limits('gust:15')
        bad = False
    except ValueError:
        bad = True
    check(bad, 'fps: a misspelt role is refused')


def labcov_cases(tmp):
    import json
    import labcov
    lab = os.path.join(tmp, 'cov', 'out', 'lab')

    def rec(run, head, results):
        d = os.path.join(lab, run)
        os.makedirs(d, exist_ok=True)
        rs = []
        for name, ok, out in results:
            open(os.path.join(d, name + '.log'), 'w').write(out)
            rs.append(dict(name=name, ok=ok, seconds=10, log=os.path.join(d, name + '.log')))
        json.dump(dict(head=head, branch='main', results=rs), open(os.path.join(d, 'results.json'), 'w'))
    rec('20261101-010000', 'abc1234 x', [('a', True, 'RESULT: OK\n'), ('b', False, 'RESULT: FAIL\n')])
    rec('20261101-020000-fix-y', 'def5678 y', [('a#1', True, '  SPORE_FIX_OFF: sw.one off (BUG-1)\nRESULT: OK\n'),
                                              ('b', False, '  SPORE_FIX_OFF: sw.two off (BUG-2)\nRESULT: FAIL\n')])
    tests = [dict(name=n, suites={'smoke'} if n != 'c' else {'full'}) for n in ('a', 'b', 'c')]
    runs = labcov.runs_by_test([lab])
    cov = {r[0]: r for r in labcov.coverage(tests, runs)}
    check(cov['c'][6] == 'NEVER RUN' and cov['a'][4] == 2 and cov['a'][3] == 'ok',
          f'labcov: c never ran, a ran twice ({cov["c"][6]}, {cov["a"][4]})')
    rule = dict(labcov.commit_rule(tests, runs, 'abc1234', ['smoke']))
    check(rule == {'a': 'ok', 'b': 'FAIL'}, f'labcov: the release rule on abc1234 ({rule})')
    rule = dict(labcov.commit_rule(tests, runs, 'abc1234', ['smoke', 'full']))
    check(rule.get('c') == 'missing', 'labcov: a test of a required suite that did not run on the commit is missing')
    sp = os.path.join(tmp, 'suite_claims.py')
    open(sp, 'w').write("add('a', P + 'x.py')  # BUG-1 (SPORE_FIX_OFF=sw.one fails)\n"
                        "# BUG-2: the comment above names the switch: SPORE_FIX_OFF=sw.two / sw.three fail\n"
                        "add('b', P + 'y.py')\n")
    fc = {(r[0], r[1]): r[5] for r in labcov.fixcheck(sp, [lab])}
    check(fc == {('a', 'sw.one'): 'CONTRADICTED', ('b', 'sw.two'): 'confirmed', ('b', 'sw.three'): 'unverified'},
          f'labcov: fixcheck ({fc})')


def suite_cases():
    import suite
    tickets = {f.split('-')[0] + '-' + f.split('-')[1] for f in os.listdir(os.path.join(ROOT, 'docs', 'tickets'))
               if f.startswith('BUG-')}
    bad = []
    for t in suite.T:
        for a in list(t.get('allow') or []) + [dict(x, test='*') for x in suite.ALLOW_ALL]:
            if a['ticket'] not in tickets or not (a.get('reason') or '').strip() or a['gate'] not in loggates.GATES:
                bad.append((t['name'], a['ticket'], a['gate']))
        g = t.get('gates') or {}
        unknown = set(g) - set(loggates.DEFAULTS) - {'off'} or set(g.get('off', ())) - set(loggates.GATES)
        if unknown:
            bad.append((t['name'], 'gates', sorted(unknown)))
    names = [t['name'] for t in suite.T]
    pl = [t for t in suite.T if 'players' in t['suites']]
    check(len(names) == len(set(names)) and len(pl) >= 60 and all(not t['warm'] for t in pl if t.get('variant_of'))
          and all('full' not in t['suites'] for t in pl if t.get('variant_of')),
          f'suite: {len(pl)} players variants, cold, outside full; no name twice')
    check(not bad, f'suite: every allow names an existing ticket, a reason and a gate; gates= keys known ({bad[:5]})')
    # BUG-2139: verify adopt_editor and reload_pickup are registered in full with exact --case args and impact coverage
    import labimpact
    by_name = {t['name']: t for t in suite.T}
    ae = by_name.get('civ_own_money_adopt_editor')
    rp = by_name.get('space_spice_reload_pickup')
    check(ae is not None and 'coop_civ_own_money.py --case adopt_editor' in ae['cmd'] and ae.get('fixture') == 'civ'
          and 'full' in ae['suites'] and 'civ_own_money_old' in by_name,
          f'suite: civ_own_money_adopt_editor registered with civ fixture alongside old control ({ae}) (BUG-2139)')
    check(rp is not None and 'coop_space_colony_spice.py --case reload_pickup' in rp['cmd'] and rp.get('fixture') == 'space'
          and 'full' in rp['suites'] and 'space_spice_away' in by_name,
          f'suite: space_spice_reload_pickup registered with space fixture alongside away control ({rp}) (BUG-2139)')
    civ_sel = {t['name'] for t, _ in labimpact.select(suite.T, {'mods/coop/civ_wallet.cpp': ['int x = 1;']}, ROOT)}
    sp_sel = {t['name'] for t, _ in labimpact.select(suite.T, {'mods/coop/space_planets.cpp': ['int x = 1;']}, ROOT)}
    check('civ_own_money_adopt_editor' in civ_sel and 'space_spice_reload_pickup' in sp_sel,
          'suite: labimpact includes adopt_editor for civ_wallet.cpp and reload_pickup for space_planets.cpp (BUG-2139)')


def main():
    print('gates self-test', flush=True)
    loggates_cases()
    with tempfile.TemporaryDirectory(prefix='gatesselftest-') as tmp:
        monitor_cases(tmp)
        labcov_cases(tmp)
    netem_cases()
    fps_cases()
    suite_cases()
    print('RESULT:', 'OK' if not FAILS else f'FAIL ({len(FAILS)})')
    return 0 if not FAILS else 1


if __name__ == '__main__':
    sys.exit(main())
