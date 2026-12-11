#!/usr/bin/env python3
"""Self-test for SporeCoop MCP server (stdio + Streamable HTTP) and 4-agent DeepSeek playtest runner.

Runs completely offline using simulated SporeKit consoles (no Wine or API keys required).
"""
import io
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import ai_playtest  # noqa: E402
import spore_mcp    # noqa: E402


class FakeConsole:
    """Deterministic in-memory fake SporeKit console for MCP & playtest self-tests."""

    def __init__(self, inst, stage='Civ', faults=0):
        self.inst = inst
        self.stage = stage
        self.faults = faults
        self.frame = 100
        self.f9_open = False
        self.cmds = []

    def call(self, line):
        self.cmds.append(line)
        self.frame += 1
        if line == 'ping':
            return {'ok': True, 'out': 'pong'}
        if line == 'game.mode':
            return {'ok': True, 'out': self.stage}
        if line == 'frame':
            return {'ok': True, 'out': f'frame={self.frame} fps=60'}
        if line == 'exc':
            return {'ok': True, 'out': f'total faults: {self.faults}'}
        if line == 'coop.pauses':
            return {'ok': True, 'out': 'none'}
        if line == 'coop.status':
            return {'ok': True, 'out': f'client id={self.inst} connected players=4'}
        if line == 'coop.avatar':
            return {'ok': True, 'out': 'pos=(10.0 20.0 30.0) hp=100'}
        if line == 'coop.res':
            return {'ok': True, 'out': 'money=3000 food=50'}
        if line == 'coop.rivals':
            return {'ok': True, 'out': 'preset=AllRivals stage=Civ'}
        if line == 'coop.civ':
            return {'ok': True, 'out': 'city 0 0x1000 pol=2205 (player) owner=1 buildings=3 pos=(1 2 3) capture=0/0 convert=0 spec=2'}
        if line == 'coop.civ rivals':
            return {'ok': True, 'out': 'civ_rivals: fix=1 active=1 assigned=4 spec_picked=0'}
        if line == 'coop.uistate':
            if not self.f9_open:
                return {'ok': True, 'out': 'open=0 modal=0'}
            return {
                'ok': True,
                'out': '\n'.join([
                    'open=1 page=rivals modal=0',
                    "status 'Ready'",
                    "chat 'Alice: hi'",
                    'rpage first=0 rows=12',
                    "rrow 0 '  Military (tanks / conquer)' 'Choose'",
                    "rrow 1 '  Alice: Neutral' 'Declare war'",
                    "rbtn0 550 120 710 144 1 'Choose'",
                    "rbtn1 550 150 710 174 1 'Declare war'",
                    "rnext 650 548 720 588 1 '>'",
                ]),
            }
        if line == 'coop.targets objs':
            return {'ok': True, 'out': 'member 1 0 320 240\nobj hut1 12.5 510 300'}
        if line.startswith('coop.ui where '):
            return {
                'ok': True,
                'out': '\n'.join([
                    '062D5618 120 960 180 1020',
                    '062D6902 220 960 280 1020',
                ]),
            }
        if line.startswith('coop.ui find '):
            if '"OK"' in line:
                return {'ok': True, 'out': '- 0x1 id=0x1 cmd=0 fl=0x1 [500 300 600 340]'}
            if '"Done"' in line or '"Save"' in line:
                return {'ok': True, 'out': '- 0x2 id=0x2 cmd=0 fl=0x1 [350 400 420 430]'}
            return {'ok': True, 'out': 'no window'}
        if line.startswith('key f9'):
            self.f9_open = not self.f9_open
            return {'ok': True, 'out': 'ok'}
        if line.startswith(('move ', 'click ', 'drag ', 'key ', 'text ', 'wheel ', 'coop.say ', 'coop.bug ')):
            return {'ok': True, 'out': 'ok'}
        if line.startswith('shot '):
            path = line.split(' ', 1)[1].strip()
            with open(path, 'wb') as f:
                f.write(b'\x89PNG\r\n\x1a\nfake')
            return {'ok': True, 'out': 'saved'}
        if line.startswith('log '):
            return {'ok': True, 'out': '[INF] coop: ok'}
        return {'ok': True, 'out': ''}


def test_mcp_protocol_and_tools():
    tmp = tempfile.mkdtemp(prefix='spore_mcp_test_')
    try:
        eng = spore_mcp.SporeMcpEngine(out_root=tmp)
        fakes = {
            'host': FakeConsole(1, stage='Civ'),
            'guest1': FakeConsole(2, stage='Civ'),
            'guest2': FakeConsole(21, stage='Civ'),
            'guest3': FakeConsole(31, stage='Civ'),
        }
        eng.session_attach(fakes)

        # 1. JSON-RPC initialize & tools/list
        r_init = spore_mcp.handle_jsonrpc(eng, {'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}})
        assert r_init['result']['serverInfo']['name'] == 'sporecoop-mcp'
        r_list = spore_mcp.handle_jsonrpc(eng, {'jsonrpc': '2.0', 'id': 2, 'method': 'tools/list'})
        names = {t['name'] for t in r_list['result']['tools']}
        assert {'observe', 'click_ui', 'click_f9_row', 'click_target', 'report_bug', 'check_anomalies'} <= names

        # 2. observe + click_ui + press_key(f9) + click_f9_row (rrow -> rbtnN) + click_target
        obs = eng.observe('guest1')
        assert obs['ok'] and obs['stage'] == 'civ' and len(obs['screen_targets']) == 2
        assert any(d['caption'] == 'OK' for d in obs['visible_dialogs'])
        # Background HUD Done/Save must NOT be reported as visible_dialogs when modal=0
        assert not any(d['caption'] in ('Done', 'Save') for d in obs['visible_dialogs'])

        ok_click = eng.click_ui('guest1', 'OK')
        assert ok_click['ok'] and ok_click['source'] == 'native_ui' and ok_click['x'] == 550

        eng.press_key('guest1', 'f9')
        obs_f9 = eng.observe('guest1')
        assert len(obs_f9['f9_window']['rivals_rows']) == 2
        assert len(obs_f9['f9_window']['rows']) == 2
        row_click = eng.click_f9_row('guest1', 'Military')
        assert row_click['ok'] and row_click['button'] == 'Choose' and row_click['x'] == 630
        row_click2 = eng.click_f9_row('guest1', 'Alice')
        assert row_click2['ok'] and row_click2['button'] == 'Declare war' and row_click2['widget'] == 'rbtn1'

        # Also test Space tab `srow` -> `sbtnN` parsing and pause_buttons not triggering Done/Save when modal=0
        sp_ui = spore_mcp._parse_uistate(
            "open=1 page=space modal=0\npausebtn 100 100 200 130 'Resume Game'\n"
            "spage first=0 rows=12\nsrow 0 '  Bob: neutral' 'Propose alliance'\nsbtn0 550 200 710 227 1 'Propose alliance'\n"
        )
        assert len(sp_ui['rivals_rows']) == 1 and sp_ui['rivals_rows'][0]['btn_prefix'] == 'sbtn'
        assert len(sp_ui['rows']) == 1 and sp_ui['rows'][0][1] == 'Propose alliance'

        tgt_click = eng.click_target('guest1', 'hut1', button='right')
        assert tgt_click['ok'] and tgt_click['target']['x'] == 510

        # 2b. HUD buttons scan, click_hud, and perform_actions multi-step batching
        assert 'city_planner' in obs['hud_buttons'] and 'buy_land_vehicle' in obs['hud_buttons']
        assert obs['pause_menu_open'] is False and obs['planner_open'] is False
        hud_res = eng.click_hud('guest1', 'city_planner')
        assert hud_res['ok'] and hud_res['x'] == 150 and hud_res['y'] == 990

        batch = eng.perform_actions('guest1', [
            {'type': 'click_target', 'target_key': 'hut1', 'button': 'left'},
            {'type': 'click_target', 'key': 'hut1', 'button': 'right'},
            {'type': 'click_hud', 'name': 'buy_land_vehicle'},
            {'type': 'press_key', 'key': 'tab'},
            {'type': 'wheel', 'x': 720, 'y': 540, 'notches': -4},
            {'type': 'wheel', 'x': 720, 'y': 540, 'delta': 3},
            {'type': 'wheel', 'x': 720, 'y': 540, 'direction': 'up', 'amount': 2},
            {'type': 'wait', 'seconds': 0.1},
        ])
        assert batch['ok'] and batch['executed'] == 8 and batch['succeeded'] == 8
        assert batch['results'][5]['notches'] == 3 and batch['results'][6]['notches'] == 2
        assert 'cell_advance' in spore_mcp.STAGE_FIXED_HUD_1440['cell']
        assert 'mate_call' in spore_mcp.STAGE_FIXED_HUD_1440['cell']
        assert eng.get_player_stage('guest1') == 'civ'
        assert set(('cell', 'creature', 'tribe', 'civ', 'space', 'editor')) <= set(ai_playtest.STAGE_PLAYBOOKS.keys())

        # 2c. 5-hour quota pause & auto-resume controller + false-positive regression checks
        assert ai_playtest.is_quota_error('HTTP 429: 5-hour usage limit reached, resets in 1h 20m')
        assert not ai_playtest.is_quota_error('DONE: built a house and bought a tank')
        assert not ai_playtest.is_quota_error('Clicked fruit tree at (429, 540), food=429, try again in next round')
        assert not ai_playtest.is_opencode_quota_error('DONE: hit quota test at (429, 300)\nNEXT: keep playing', 0)
        assert ai_playtest.is_opencode_quota_error('Error: 5-hour usage limit reached, resets in 1h 20m', 1)
        assert ai_playtest.parse_retry_after_seconds('Quota exceeded, resets in 1h 20m') == 4800
        assert ai_playtest.parse_retry_after_seconds('Rate limit, try again in 15 minutes') == 900

        # 2d. Off-screen target filtering, Tribe planner_open detection, and pan_camera validation
        filt = spore_mcp._parse_targets('member 1 0 -124 300\nobj hut1 10.0 1500 200\nobj ok1 5.0 500 400',
                                        screen_wh=[1440, 1080])
        assert len(filt) == 1 and filt[0]['key'] == 'ok1'
        fakes['guest1'].cmds.clear()
        bad_pan = eng.pan_camera('guest1', direction=None)
        assert not bad_pan['ok']
        dx_pan = eng.pan_camera('guest1', dx=100, dy=0, duration_ms=100)
        assert dx_pan['ok'] and dx_pan['direction'] == 'right' and dx_pan['key'] == 'd'
        assert 'planner_done' in spore_mcp.STAGE_FIXED_HUD_1440['tribe']
        hud_t, _, pl_t = eng._scan_hud_buttons(eng._slot('guest1'), 'tribe', [1440, 1080], pauses_raw='04BF38A4=1')
        assert pl_t is True and 'planner_done' in hud_t
        probe_calls = []

        def fake_probe():
            probe_calls.append(1)
            return (len(probe_calls) >= 2, 'still limited' if len(probe_calls) == 1 else 'ok')

        qc = ai_playtest.QuotaPauseController(eng, engine=eng, probe_fn=fake_probe, probe_minutes=0.05)
        # Override sleep granularity by testing with tiny probe_minutes (3s would slow selftest; patch directly)
        qc.probe_minutes = 0.001
        stop_q = threading.Event()
        qc.handle_quota_hit('guest2', '5-hour usage limit reached', stop_q)
        assert qc.pause_count == 1 and not qc.paused and len(probe_calls) == 2
        assert eng.external_pause_active is False
        assert any('key esc' in c for c in fakes['host'].cmds)

        # 3. Oracle fault detection + evidence bundle creation
        assert eng.check_anomalies()['new_anomalies'] == []
        fakes['guest2'].faults = 1
        anom = eng.check_anomalies()
        assert len(anom['new_anomalies']) == 1
        assert anom['new_anomalies'][0]['kind'] == 'fault'
        assert os.path.exists(os.path.join(anom['new_anomalies'][0]['bundle_dir'], 'bundle.json'))

        # 4. Agent bug report with bundle & screenshots
        bug = eng.report_bug('guest1', 'Specialty button test', 'Switches to Military', 'Stayed Economic',
                             severity='P1', steps='Press F9 -> Click Choose')
        assert bug['ok'] and os.path.exists(os.path.join(bug['bug']['bundle_dir'], 'bundle.json'))

        # 5. Streamable HTTP MCP transport + RemoteMcpClient + 4-agent MockLLM parallel loop
        srv = spore_mcp.make_http_server(eng, '127.0.0.1', 0)
        port = srv.server_address[1]
        st = threading.Thread(target=srv.serve_forever, daemon=True)
        st.start()
        try:
            with urllib.request.urlopen(f'http://127.0.0.1:{port}/health', timeout=5) as r:
                health = json.loads(r.read().decode('utf-8'))
                assert health['ok'] and len(health['session']['players']) == 4

            remote = ai_playtest.RemoteMcpClient(f'http://127.0.0.1:{port}/mcp')
            tools = ai_playtest.mcp_tools_to_openai(remote.tool_definitions())
            assert all(t['function']['name'] in ai_playtest.PLAYER_TOOL_NAMES for t in tools)

            llm = ai_playtest.MockLLMClient()
            stop_evt = threading.Event()
            workers = []
            for slot in ('host', 'guest1', 'guest2', 'guest3'):
                th = threading.Thread(
                    target=ai_playtest.run_agent_loop,
                    args=(slot, ai_playtest.PERSONAS[slot], remote, llm, tools, 'civ_npc', 'rivals', stop_evt, 3, 0.01),
                )
                th.start()
                workers.append(th)
            for th in workers:
                th.join(timeout=10.0)
                assert not th.is_alive()

            assert llm.calls == 12  # 4 agents * 3 steps
            assert len(eng.bugs) >= 2  # manual report_bug + guest1 mock bug

            rpt = ai_playtest.write_markdown_report(
                eng.run_dir, eng.session_status(), eng.anomalies, eng.bugs, eng.actions, llm, 1.2
            )
            txt = open(rpt, encoding='utf-8').read()
            assert 'Mock test bug from guest1' in txt
            assert 'hit 1 new caught fault(s)' in txt
        finally:
            srv.shutdown()
            srv.server_close()

        # 6. Stdio transport round-trip
        orig_in, orig_out = sys.stdin, sys.stdout
        try:
            sys.stdin = io.StringIO(
                json.dumps({'jsonrpc': '2.0', 'id': 10, 'method': 'ping'}) + '\n'
                + json.dumps({'jsonrpc': '2.0', 'id': 11, 'method': 'tools/call',
                              'params': {'name': 'session_status', 'arguments': {}}}) + '\n'
            )
            buf = io.StringIO()
            sys.stdout = buf
            spore_mcp.serve_stdio(eng)
            lines = [json.loads(l) for l in buf.getvalue().splitlines() if l.strip()]
            assert len(lines) == 2 and lines[0]['id'] == 10 and lines[1]['id'] == 11
        finally:
            sys.stdin, sys.stdout = orig_in, orig_out

        # 7. _parse_uifind rejects collapsed zero-size ancestors (ghost Civ 'Decline' stub at (68, 9))
        ghost_raw = (
            '- 0x1000 id=0x1111 cmd=0x0 fl=0x1 [0 0 136 18]\n'
            '  Window 0x2000 id=0x2222 cmd=0x0 fl=0x1 [0 0 0 0]\n'
            '- 0x3000 id=0x3333 cmd=0x0 fl=0x1 [600 500 720 540]\n'
            '  Window 0x4000 id=0x4444 cmd=0x0 fl=0x1 [0 0 1440 1080]\n'
        )
        parsed_ui = spore_mcp._parse_uifind(ghost_raw)
        assert len(parsed_ui) == 2
        assert parsed_ui[0][2] is False  # collapsed parent -> not visible
        assert parsed_ui[1] == (660, 520, True)

        # 8. Targeted stress scenarios (editors / transitions / ux_blind / guest_core) + paired-log & visual auditors
        import log_audit
        import visual_audit
        for sc in ('editors', 'transitions', 'ux_blind', 'guest_core'):
            pm = ai_playtest.select_personas('gameplay', sc)
            assert set(('host', 'guest1', 'guest2', 'guest3')) <= set(pm.keys())
            pr = ai_playtest.build_system_prompt('host', pm['host'], 'civ_npc', 'rivals', focus='gameplay', scenario=sc)
            assert f'scenario={sc}' in pr
            if sc == 'ux_blind':
                assert 'CIVILIZATION STAGE PLAYBOOK' not in pr  # blind newcomer gets no internal cheat-sheet
                assert '[UX]' in pr
            else:
                assert 'SCENARIO FOCUS' in pr

        log_dir = os.path.join(tmp, 'audit_sample', 'game_logs')
        os.makedirs(log_dir, exist_ok=True)
        with open(os.path.join(log_dir, 'host.log'), 'w', encoding='utf-8') as f:
            f.write(
                '12:00:01.000 [INF] coop: loaded coop v0.8.2.10 (gen 1)\n'
                '12:00:10.000 [INF] coop: perf: fps avg 55 min 40 | address space 1200 of 2047 MB free, largest free block 800 MB | Civilization\n'
                '12:01:10.000 [INF] coop: perf: fps avg 50 min 35 | address space 700 of 2047 MB free, largest free block 400 MB | Civilization\n'
                '12:02:10.000 [INF] coop: perf: fps avg 45 min 30 | address space 350 of 2047 MB free, largest free block 120 MB | Civilization\n'
                '12:02:20.000 [INF] coop: trace: host id=0 players=2 Civilization world=86EDC77E \'Test.spo\' busy=paused\n'
                '12:02:30.000 [INF] coop: trace: host id=0 players=2 Civilization world=86EDC77E \'Test.spo\' busy=paused\n'
                '12:02:40.000 [INF] coop: trace: host id=0 players=2 Civilization world=86EDC77E \'Test.spo\' busy=paused\n'
                '12:02:50.000 [INF] coop: trace: host id=0 players=2 Civilization world=86EDC77E \'Test.spo\' busy=paused\n'
            )
        with open(os.path.join(log_dir, 'guest1.log'), 'w', encoding='utf-8') as f:
            f.write(
                '12:00:01.000 [INF] coop: loaded coop v0.8.2.9 (gen 1)\n'
                '12:00:15.000 [INF] coop: creations: content: building model 255B0374 is not in this game\n'
                '12:00:15.001 [INF] coop: civ: the model of the building design 255B0374 (noun 01A56ABA) cannot be built here: the building is left out on this guest (BUG-0469)\n'
                '12:00:20.000 [WRN] coop: game fixes: guarded null CreateModel in ItemViewer (inst=255B0374 use=7D48BB19 group=40636200 branch=A mode=01654C04, BUG-1622, #1)\n'
                '12:00:30.000 [INF] coop: sync-check: MISMATCH with the host (Civilization 86EDC77E)\n'
                '12:00:40.000 [INF] coop: trace: guest id=1 players=2 Civilization world=86EDC77E \'Test.spo\' proxy_under=2 proxy_stuck=0\n'
                '12:00:50.000 [INF] coop: trace: guest id=1 players=2 Civilization world=86EDC77E \'Test.spo\' proxy_under=2 proxy_stuck=1\n'
                '12:01:00.000 [INF] coop: trace: guest id=1 players=2 Civilization world=86EDC77E \'Test.spo\' proxy_under=1 proxy_stuck=1\n'
                '12:01:00.001 [INF] coop: trace:   partner 0 \'Alice\' Creature world=86EDC77E d=5 same_place=1 puppet=hidden: test\n'
                '12:01:10.001 [INF] coop: trace:   partner 0 \'Alice\' Creature world=86EDC77E d=5 same_place=1 puppet=hidden: test\n'
                '12:01:20.001 [INF] coop: trace:   partner 0 \'Alice\' Creature world=86EDC77E d=5 same_place=1 puppet=hidden: test\n'
                '12:01:25.000 [INF] coop: damage: 12 hit by pack owner=host posse=1 amount=7.5\n'
                '12:01:26.000 [INF] coop: social: species 065CB8AB: relation 0 -> 3, impressed 0 -> 1, killed 0 -> 0\n'
                '12:01:27.000 [INF] coop: social: a hit of the avatar on npc 21 in the social stance is not sent (engaged 21)\n'
                + ''.join(f'12:01:{30 + i:02d}.000 [INF] coop: perf: hitch 320 ms (frame {i})\n' for i in range(10))
                + '12:01:50.000 [ERR] sporekit: exception 0xC0000005 at 0x01195A6D Palettes::AdvancedItemViewer::RotateModel+0x3FD\n'
            )
        audit_dir = os.path.join(tmp, 'audit_sample')
        audit, md = log_audit.audit_directory(audit_dir, scenario='editors', run_llm=True, mock=True)
        assert audit['total_flags'] >= 9
        assert any('Version mismatch' in cf for cf in audit['cross_flags'])
        assert audit['per_player']['host']['paused_streaks_over_30s'] == 1
        assert audit['per_player']['host']['mem_summary']['min_free_mb'] == 350
        g1 = audit['per_player']['guest1']
        assert len(g1['skipped_models']) == 2
        assert sum(g1['guard_hits'].values()) == 1
        assert len(g1['sync_bad']) == 1
        assert len(g1['exceptions']) == 1
        assert len(g1['posse_damage_events']) == 1
        assert g1['max_proxy_bad_streak'] == 3 and g1['max_proxy_under'] == 2 and g1['max_proxy_stuck'] == 1
        assert g1['max_partner_hidden_streak'] == 3
        assert g1['hitch_250ms_count'] == 10
        assert g1['social_impressed_events'] == 1 and g1['social_hits_dropped'] == 1
        assert 'DeepSeek Post-Mortem Review (mock)' in md
        assert ai_playtest.main(['--audit-logs', audit_dir, '--mock']) == 0
        assert os.path.isfile(os.path.join(audit_dir, 'log_audit.md'))

        # BUG-1806: Space world=- updates last_stage, 6-sample boot+load plateau is not a leak,
        # and Tribe NPC spawn info ('is not in this game: made it') is not counted as skipped_models.
        space_dir = os.path.join(tmp, 'audit_space_ok', 'game_logs')
        os.makedirs(space_dir, exist_ok=True)
        for lbl, role, pid in (('host', 'host', 0), ('guest1', 'guest', 1)):
            with open(os.path.join(space_dir, f'{lbl}.log'), 'w', encoding='utf-8') as f:
                f.write(
                    f'12:00:01.000 [INF] coop: loaded coop v0.8.8.1 (gen 1)\n'
                    f'12:00:05.000 [INF] coop: perf: fps avg 60 min 55 | address space 4000 of 4095 MB free, largest free block 2000 MB | Menu\n'
                    f'12:01:05.000 [INF] coop: perf: fps avg 60 min 55 | address space 3636 of 4095 MB free, largest free block 1800 MB | Space\n'
                    f'12:02:05.000 [INF] coop: perf: fps avg 60 min 55 | address space 3300 of 4095 MB free, largest free block 1600 MB | Space\n'
                    f'12:03:05.000 [INF] coop: perf: fps avg 60 min 55 | address space 3240 of 4095 MB free, largest free block 1550 MB | Space\n'
                    f'12:04:05.000 [INF] coop: perf: fps avg 60 min 55 | address space 3220 of 4095 MB free, largest free block 1520 MB | Space\n'
                    f'12:05:05.000 [INF] coop: perf: fps avg 60 min 55 | address space 3200 of 4095 MB free, largest free block 1500 MB | Space\n'
                    f'12:05:10.000 [INF] coop: tribe: the host\'s NPC tribe 1 at (1 2 3) is not in this game: made it (species 12345678, archetype 0) (0.0 m from host)\n'
                    f'12:05:15.000 [INF] coop: trace: {role} id={pid} players=2 Loading world=4A30CE10 \'Test.spo\'\n'
                    f'12:05:25.000 [INF] coop: trace: {role} id={pid} players=2 Space world=- \'Test.spo\' (galaxy)\n'
                )
        sp_audit, _ = log_audit.audit_directory(os.path.join(tmp, 'audit_space_ok'), run_llm=False)
        assert sp_audit['total_flags'] == 0, f'unexpected Space audit flags: {sp_audit}'
        assert sp_audit['per_player']['host']['last_stage'] == 'Space'
        assert sp_audit['per_player']['guest1']['last_stage'] == 'Space'
        assert len(sp_audit['per_player']['host']['skipped_models']) == 0

        # 9. Visual & frame-pair auditor (black frame, frozen streak, host-vs-guest contact sheet)
        if visual_audit.HAS_PIL:
            from PIL import Image as _PILImage
            vdir = os.path.join(tmp, 'vis_sample')
            sdir = os.path.join(vdir, 'shots')
            os.makedirs(sdir, exist_ok=True)
            # Host: 1 normal colorful frame (gradient so std > 2.5)
            im_h = _PILImage.new('RGB', (160, 120))
            im_h.putdata([((x * 2) % 256, (y * 2) % 256, 120) for y in range(120) for x in range(160)])
            p_h = os.path.join(sdir, '0001-host-view.jpg')
            im_h.save(p_h, 'JPEG')
            # Guest: 1 black frame + 3 identical frozen frames
            _PILImage.new('RGB', (160, 120), (0, 0, 0)).save(os.path.join(sdir, '0002-guest1-black.jpg'), 'JPEG')
            im_g = _PILImage.new('RGB', (160, 120))
            im_g.putdata([((x * 3) % 256, 80, (y * 3) % 256) for y in range(120) for x in range(160)])
            for i in (3, 4, 5):
                im_g.save(os.path.join(sdir, f'000{i}-guest1-view.jpg'), 'JPEG')
            vres = visual_audit.audit_run_visuals(vdir, make_sheets=True)
            assert vres['total_shots'] == 5
            assert len(vres['blank_or_black']) == 1
            assert len(vres['frozen_streaks']) == 1
            assert len(vres['pair_sheets']) >= 1 and os.path.isfile(os.path.join(vdir, vres['pair_sheets'][0]))
            vmd = visual_audit.format_visual_markdown(vres)
            assert 'Black / blank frames' in vmd and 'Frozen screen streaks' in vmd

        print('mcp_selftest: ALL OK (stdio, HTTP, 4-agent concurrent mock playtest, scenarios, log_audit, visual_audit, Oracle, bug bundles)')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    test_mcp_protocol_and_tools()
