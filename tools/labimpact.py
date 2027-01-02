#!/usr/bin/env python3
"""Test impact selection (D5, TST-7; docs/06-testing.md#testing-impact): the tests a change can break, for the runs in
between (a fix branch, the integration run after merges). The final check and the release rule stay full.

  lab.py impact [--base <rev>] [--why]     print the selection and why each test is in it
  lab.py run impact [--base <rev>] ...     run it (the other `run` options as usual)

The change: `git diff <merge-base of base and HEAD>` (committed and uncommitted) plus untracked files. Default base: of
`main` and the local `rel/*` branches the one with the nearest merge base (a branch of rel/0.7.15 gets rel/0.7.15).

How a changed file maps to tests (map(), in this order):
  docs, *.md, .agents/, CHANGELOG         nothing beyond the always set
  tools/tests/suite.py                    the entries whose add(...) lines changed
  a test script or helper (tools/tests/*.py, tools/*.py)
                                          every suite entry whose script is it or imports it (transitively, by its
                                          `import x` / `from x import` lines); twoinst / lane / sporectl are imported by
                                          nearly every test, so a change there selects nearly all of them
  the lab's own tools (LAB_TOOLS)         `unit` (their self-tests run in make test)
  tests/*.cpp, tests/*                    `unit`
  a stage module (STAGE_FILES)            every `full` test of that stage, every `full` test without a known stage
                                          (cross-stage), plus tests naming a switch/message touched by the change
  a feature module (FEATURE_FILES)        every `full` test matching that feature tag (`ui`, `creations`, `editor`,
                                          `rivals`, `adventure`, `world_share`, `settings`, `diag`, `effects`),
                                          plus tests naming a switch/message touched by the change
  data/symbols/*.sym                      the stages / features of the files that ask for the changed names (a core
                                          file among them: everything)
  core / anything else (CORE_FILES, sporekit/, sdk/, loader/, updater/, Makefile, an unknown file)
                                          core: every `full` test
  always                                  the `smoke` suite and `unit`
  labimpact.py --check                    verify every `mods/coop/*.cpp/.h` is classified in STAGE_FILES,
                                          FEATURE_FILES, or explicitly listed in CORE_FILES (exit 1 on unclassified)
Changed lines of C++ files add: the tests that name a fix switch registered (COOP_FIX) by a name or variable on those
lines (`SPORE_FIX_OFF=<switch>` in suite.py, or the switch's name in the test's script), and the stages of the stage
modules that handle a MSG_* named on those lines.

The stage of a test: its fixture (tools/tests/fixtures.py), else `--fixture X` in its command, else a stage word in its
name (cell / creature / tribe / civ / space, play_tribe ...); without one it is cross-stage.

Limits: the map knows files, not behaviour. A change in a stage module can break another stage through shared state
(a cross-stage regression then shows in the final check); a core file selects all of full (coop.cpp is in most
merges: splitting it, B2, is what makes the selection smaller); a test that reaches code only through a console
command defined elsewhere is found only by its stage; tests outside `full` (nightly-only, players, extended, campaign)
are selected only when their own script or entry changed.
"""
import fnmatch
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
STAGES = ('Cell', 'Creature', 'Tribe', 'Civ', 'Space')
FEATURES = ('ui', 'creations', 'editor', 'rivals', 'adventure', 'world_share', 'settings', 'diag', 'effects', 'mods')

STAGE_FILES = {
    'Cell': [
        'mods/coop/cellsync.*', 'mods/coop/cellsync_*', 'mods/coop/cell_logic.h',
        'mods/coop/wire/cell.h',
        'mods/coop/cell_rivals.*', 'mods/coop/cell_rivals_logic.h',
        'mods/coop/lineage_cells.*', 'mods/coop/lineage_cells_logic.h',
        'mods/coop/own_progress.*', 'mods/coop/own_progress_logic.h',
        'mods/coop/dna.cpp', 'mods/coop/dna_*.h',
    ],
    'Creature': [
        'mods/coop/npc.*', 'mods/coop/npc_*',
        'mods/coop/nest.*', 'mods/coop/creature_hp.*', 'mods/coop/max_hp_rule.h',
        'mods/coop/creature_rivals.*', 'mods/coop/creature_rivals_logic.h',
        'mods/coop/hunt_hits.h', 'mods/coop/drama.*', 'mods/coop/social.*', 'mods/coop/social_logic.h',
        'mods/coop/wire/creature_social.h', 'mods/coop/wire/dna.h',
        'mods/coop/teamplay.*', 'mods/coop/parts.*', 'mods/coop/hud_portrait.*',
        'mods/coop/cocoon.*', 'mods/coop/guest_mating.cpp',
        'mods/coop/dna.cpp', 'mods/coop/dna_*.h',
        'mods/coop/revive.*', 'mods/coop/revive_logic.h',
        'mods/coop/own_progress.*', 'mods/coop/own_progress_logic.h',
    ],
    'Tribe': [
        'mods/coop/tribe.*', 'mods/coop/tribe_*', 'mods/coop/wire/tribe_*',
    ],
    'Civ': [
        'mods/coop/civ.*', 'mods/coop/civ_*', 'mods/coop/role_logic.h', 'mods/coop/wire/civ.h',
    ],
    'Space': [
        'mods/coop/space*', 'mods/coop/squadron.*', 'mods/coop/squadron_logic.h',
        'mods/coop/wire/space_*', 'mods/coop/worldobj_space.h', 'mods/coop/ship_editor_logic.h',
    ],
}

FEATURE_FILES = {
    'ui': [
        'mods/coop/coop_ui.*', 'mods/coop/ui_layout.h', 'mods/coop/ui_mods_layout.h', 'mods/coop/ui_theme.*', 'mods/coop/chat_state.h',
        'mods/coop/sui.*', 'mods/coop/notify.*', 'mods/coop/notify_text.h', 'mods/coop/hud_dock.h',
        'mods/coop/i18n.h', 'mods/coop/i18n.cpp', 'mods/coop/tooltip_wrap.h', 'mods/coop/typed_text.h',
        'mods/coop/recent_servers.h', 'mods/coop/mouse.*', 'mods/coop/fov.*', 'mods/coop/fov_logic.h',
        'mods/coop/autoupdate.*', 'mods/coop/adapters.*',
        'mods/coop/net/lobby.h', 'mods/coop/net/discovery.*', 'mods/coop/net/ipmask.h', 'mods/coop/net/utf8.h',
    ],
    'creations': [
        'mods/coop/creations.*', 'mods/coop/creations_*', 'mods/coop/creation_props.*',
        'mods/coop/designs.*', 'mods/coop/species_line.*', 'mods/coop/species_line_core.h',
        'mods/coop/own_captain.*', 'mods/coop/captain_logic.h',
        'mods/coop/content_packs.h', 'mods/coop/library_core.h', 'mods/coop/model_paint.h',
        'mods/coop/net/dbpf.*', 'mods/coop/net/partprops.*', 'mods/coop/net/manifest.h',
    ],
    'editor': [
        'mods/coop/editor_depth.*', 'mods/coop/editor_depth_logic.h',
        'mods/coop/adv_editor.*', 'mods/coop/adv_editor_logic.h', 'mods/coop/wire/adv_editor.h',
        'mods/coop/civ_editors.*', 'mods/coop/tribe_editors.h', 'mods/coop/ship_editor_logic.h',
        'mods/coop/vote.cpp',
    ],
    'rivals': [
        'mods/coop/rivals.*', 'mods/coop/rivals_logic.h',
        'mods/coop/wire/rivals.h', 'mods/coop/wire/rivals_faction.h',
        'mods/coop/history.*', 'mods/coop/history_logic.h', 'mods/coop/wire/history.h',
        'mods/coop/cell_rivals.*', 'mods/coop/cell_rivals_logic.h',
        'mods/coop/creature_rivals.*', 'mods/coop/creature_rivals_logic.h',
        'mods/coop/tribe_rivals.*', 'mods/coop/tribe_rivals_logic.h',
        'mods/coop/civ_rivals.*', 'mods/coop/civ_rivals_logic.h',
        'mods/coop/space_rivals.*', 'mods/coop/space_rivals_logic.h',
    ],
    'adventure': [
        'mods/coop/adventure.*', 'mods/coop/adventure_logic.h', 'mods/coop/wire/adventure.h',
        'mods/coop/adv_editor.*', 'mods/coop/adv_editor_logic.h', 'mods/coop/wire/adv_editor.h',
        'mods/coop/own_captain.*', 'mods/coop/captain_logic.h', 'mods/coop/creations_captain.cpp',
    ],
    'world_share': [
        'mods/coop/world.*', 'mods/coop/world_id.h', 'mods/coop/world_name.h',
        'mods/coop/world_path.h', 'mods/coop/world_resume.h', 'mods/coop/world_rx.h',
        'mods/coop/host_world.h', 'mods/coop/own_world.h',
        'mods/coop/share_logic.h', 'mods/coop/share_wait.h',
        'mods/coop/autosave.*', 'mods/coop/autosave_glue.h',
        'mods/coop/savestrip.*', 'mods/coop/savestrip_rule.h',
        'mods/coop/slotfs.*', 'mods/coop/rejoin.*', 'mods/coop/rejoin_kept.h',
        'mods/coop/realign.*', 'mods/coop/realign_rule.h',
        'mods/coop/host_busy.*', 'mods/coop/busy.h', 'mods/coop/busy_model.h',
        'mods/coop/pause_guard.*', 'mods/coop/pause_guard_rt.h',
        'mods/coop/arrival_rule.h', 'mods/coop/store.*', 'mods/coop/player_store.h',
        'mods/coop/kept_disk.h',
    ],
    'settings': [
        'mods/coop/settings.*', 'mods/coop/settings_core.h',
        'mods/coop/party_difficulty.*', 'mods/coop/party_difficulty_logic.h',
        'mods/coop/own_progress.*', 'mods/coop/own_progress_logic.h',
    ],
    'diag': [
        'mods/coop/diag_coop.h', 'mods/coop/diag_perf.h', 'mods/coop/diag_stats.cpp', 'mods/coop/diag_sync.cpp',
        'mods/coop/debug.cpp', 'mods/coop/census.*', 'mods/coop/mem_census.cpp',
        'mods/coop/sreport.*', 'mods/coop/net/sreport.h', 'mods/coop/net/diagmsg.h',
        'mods/coop/syncdbg.*', 'mods/coop/terrain_diag.*', 'mods/coop/test_view.*',
        'mods/coop/trace.*', 'mods/coop/trace_rate.h', 'mods/coop/view_centres.*',
        'mods/coop/worldobj.*', 'mods/coop/worldobj_corn.h', 'mods/coop/worldobj_orn.h',
    ],
    'effects': [
        'mods/coop/effects.*', 'mods/coop/mirror_fx.*', 'mods/coop/audio.*', 'mods/coop/bone_rules.h',
    ],
    'mods': [
        'mods/coop/modsdk.h', 'mods/coop/modsdk.cpp',
        'mods/coop/modsdk_types.h', 'mods/coop/modsdk_types.cpp',
        'mods/coop/modsdk_hooks.h', 'mods/coop/modsdk_hooks.cpp',
        'mods/coop/net/wire/mods.h',
    ],
}

# Explicit list of true core files in mods/coop/ that legitimately affect all stages (selecting all of `full`).
# Any new mods/coop/*.cpp/.h must be placed in STAGE_FILES, FEATURE_FILES, or here (`labimpact.py --check`).
CORE_FILES = [
    'mods/coop/actor_scope.h',
    'mods/coop/call_guard.h',
    'mods/coop/coop.cpp',
    'mods/coop/coop_cmds.cpp',
    'mods/coop/coop_state.h',
    'mods/coop/drive_plan.h',
    'mods/coop/driver.h',
    'mods/coop/fields.cpp',
    'mods/coop/fields.h',
    'mods/coop/fields_wire.h',
    'mods/coop/find.cpp',
    'mods/coop/find.h',
    'mods/coop/find_core.h',
    'mods/coop/fix_switch.h',
    'mods/coop/fix_table.cpp',
    'mods/coop/fixes.cpp',
    'mods/coop/fixes.h',
    'mods/coop/game.cpp',
    'mods/coop/game.h',
    'mods/coop/gamefixes.cpp',
    'mods/coop/gamefixes.h',
    'mods/coop/give_up.h',
    'mods/coop/lifecycle.h',
    'mods/coop/lobby_state.h',
    'mods/coop/mirror_registry.h',
    'mods/coop/modes.cpp',
    'mods/coop/modes.h',
    'mods/coop/net/buffer.h',
    'mods/coop/net/compat.h',
    'mods/coop/net/connection.cpp',
    'mods/coop/net/connection.h', 'mods/coop/net/packet.h',
    'mods/coop/net/crc32.cpp',
    'mods/coop/net/fixes.h',
    'mods/coop/net/give_target.h',
    'mods/coop/net/held_cmds.h',
    'mods/coop/net/ids.h',
    'mods/coop/net/interp.h',
    'mods/coop/net/kick.h',
    'mods/coop/net/protocol.h',
    'mods/coop/net/session.cpp',
    'mods/coop/net/session.h',
    'mods/coop/net/shared_ledger.h',
    'mods/coop/net/snapshot_rx.h',
    'mods/coop/net/transport.h',
    'mods/coop/net/udp.cpp',
    'mods/coop/net/udp.h',
    'mods/coop/net/validate.h',
    'mods/coop/off_main.h',
    'mods/coop/owner_claims.h',
    'mods/coop/player_life.h',
    'mods/coop/player_rules.cpp',
    'mods/coop/player_rules.h',
    'mods/coop/puppets.cpp',
    'mods/coop/session_glue.cpp',
    'mods/coop/shared.cpp',
    'mods/coop/shared.h',
    'mods/coop/stage_epoch.h',
    'mods/coop/swap_ledger.h',
    'mods/coop/wire/common.h',
    'mods/coop/wire/shared_res.h',
    'mods/coop/wstate.cpp',
    'mods/coop/wsync.cpp',
    'mods/coop/wsync.h',
]

FEATURE_TOKENS = {
    'ui': {'ui', 'menu', 'chat', 'notify', 'status', 'window', 'lan', 'tooltip', 'mouse', 'fov', 'update',
           'adapters', 'i18n', 'privacy', 'caption', 'modal', 'explain', 'layout', 'text', 'join', 'names', 'tod'},
    'creations': {'creation', 'creations', 'species', 'paint', 'paints', 'pack', 'packs', 'part', 'parts',
                  'content', 'design', 'designs', 'captain', 'lineage', 'choice', 'outfit', 'lookalike',
                  'library', 'evolve', 'model', 'models', 'missing', 'unknown'},
    'editor': {'editor', 'editors', 'evolve', 'vote', 'mating', 'cocoon', 'outfitter', 'adv', 'depth', 'budget'},
    'rivals': {'rival', 'rivals', 'rivalry', 'history', 'philosophy', 'archetype', 'cards', 'presets'},
    'adventure': {'adventure', 'adv', 'captain', 'ga'},
    'world_share': {'share', 'world', 'rejoin', 'leave', 'autosave', 'savestrip', 'copy', 'slot', 'realign',
                    'pause', 'save', 'busy', 'session', 'reload', 'migration', 'exit', 'away', 'arrival', 'store'},
    'settings': {'settings', 'setting', 'difficulty', 'presets', 'progress', 'wallet', 'money', 'dna', 'late'},
    'diag': {'diag', 'trace', 'census', 'mem', 'report', 'sreport', 'sync', 'perf', 'fix', 'lifecycle',
             'terrain', 'view', 'reset', 'warm', 'fingerprint', 'monitor', 'detect'},
    'effects': {'effect', 'effects', 'fx', 'audio', 'music', 'sound', 'sounds', 'footsteps', 'impacts', 'bone', 'rings'},
    'mods': {'mod', 'mods', 'modsdk', 'sdk'},
}

NOTHING = ['docs/*', '*.md', '.agents/*', '.claude/*', '.github/ISSUE_TEMPLATE/*', 'LICENSE', '.gitattributes', '.gitignore']
LAB_TOOLS = ['tools/lab.py', 'tools/labcov.py', 'tools/labverdict.py', 'tools/labimpact.py', 'tools/loggates.py',
             'tools/visual_audit.py', 'tools/log_audit.py', 'tools/mod_validate.py',
             'tools/tickets.py', 'tools/docs_lint.py', 'tools/re_lint.py', 'tools/glyph_lint.py', 'tools/wt_gc.py',
             'tools/tests/*_selftest.py', 'tools/tests/test_lint.py', 'tools/tests/state_fields_check.py',
             'tools/tests/shards.py', 'tools/tests/fakepeer_check.py', 'tools/crash_triage.py',
             'tools/detector_report.py', 'tools/frames_review.py', 'tools/harness_codemod.py']
UNIT_FILES = ['tests/*']
WORD_STAGE = {'cell': 'Cell', 'creature': 'Creature', 'tribe': 'Tribe', 'civ': 'Civ', 'space': 'Space'}


def git(*a, cwd=None):
    return subprocess.run(['git', *a], cwd=cwd or ROOT, capture_output=True, text=True, check=True).stdout


def default_base(cwd=None):
    """of main and the local rel/* branches, the one whose merge base with HEAD is the fewest commits back"""
    best = None
    for b in ['main'] + git('for-each-ref', '--format=%(refname:short)', 'refs/heads/rel', cwd=cwd).split():
        try:
            mb = git('merge-base', 'HEAD', b, cwd=cwd).strip()
            n = int(git('rev-list', '--count', f'{mb}..HEAD', cwd=cwd).strip())
        except (subprocess.CalledProcessError, ValueError):
            continue
        if best is None or n < best[0]:
            best = (n, b)
    return best[1] if best else 'main'


def changes(base, cwd=None):
    """({path: [changed lines, + and -]}) between the merge base of base and HEAD and the working tree, untracked
    files included (their whole text)"""
    mb = git('merge-base', base, 'HEAD', cwd=cwd).strip()
    out, cur = {}, None
    for ln in git('diff', '-U0', '--no-color', '--no-renames', mb, cwd=cwd).splitlines():
        if ln.startswith('diff --git '):
            cur = ln.split(' b/', 1)[1]
            out.setdefault(cur, [])
        elif cur and (ln.startswith('+') or ln.startswith('-')) and not ln.startswith(('+++', '---')):
            out[cur].append(ln[1:])
    for p in git('ls-files', '--others', '--exclude-standard', cwd=cwd).split('\n'):
        if p and p not in out:
            try:
                out[p] = open(os.path.join(cwd or ROOT, p), errors='replace').read().splitlines()
            except OSError:
                out[p] = []
    return out


def _match(path, pats):
    return any(fnmatch.fnmatch(path, p) for p in pats)


def file_stages(path):
    return [st for st, pats in STAGE_FILES.items() if _match(path, pats)]


def file_stage(path):
    sts = file_stages(path)
    return sts[0] if sts else None


def file_features(path):
    return [ft for ft, pats in FEATURE_FILES.items() if _match(path, pats)]


def is_core(path):
    return _match(path, CORE_FILES)


def test_features(t):
    """the set of feature tags matching a suite entry (token-based on name and test script name)"""
    toks = set(re.split(r'[_\W]+', t['name'].lower()))
    for m in re.findall(r'tools/tests/([\w]+)\.py', t.get('cmd', '')):
        toks |= set(re.split(r'[_\W]+', m.lower()))
    return {feat for feat, words in FEATURE_TOKENS.items() if toks & words}


def test_stage(t, fixtures=None):
    """the stage of a suite entry, or None (cross-stage)"""
    if fixtures is None:
        sys.path.insert(0, os.path.join(HERE, 'tests'))
        import fixtures as fx
        fixtures = fx.FIXTURES
    fx = t.get('fixture')
    if not fx:
        m = re.search(r'--fixture[ =](\w+)', t.get('cmd', ''))
        fx = m.group(1) if m else None
    if fx and fx in fixtures:
        return fixtures[fx]['stage']
    for w in re.split(r'[_\W]+', t['name']):
        if w in WORD_STAGE:
            return WORD_STAGE[w]
    return None


_IMPORT = re.compile(r'^\s*(?:from\s+([\w.]+)\s+import|import\s+([\w., ]+))', re.M)


def import_graph(tree):
    """{module: {modules it imports}} of tools/tests/*.py and tools/*.py (names only, the files of the two folders)"""
    mods, graph = {}, {}
    for d in ('tools', os.path.join('tools', 'tests')):
        for f in os.listdir(os.path.join(tree, d)):
            if f.endswith('.py'):
                mods[f[:-3]] = os.path.join(d, f)
    for m, rel in mods.items():
        try:
            text = open(os.path.join(tree, rel), errors='replace').read()
        except OSError:
            continue
        deps = set()
        for a, b in _IMPORT.findall(text):
            for name in ([a] if a else [x.strip().split(' ')[0] for x in b.split(',')]):
                name = name.split('.')[0]
                if name in mods and name != m:
                    deps.add(name)
        graph[m] = deps
    return mods, graph


def users(graph, changed):
    """the modules that are a changed module or import one, transitively"""
    rev = {}
    for m, deps in graph.items():
        for d in deps:
            rev.setdefault(d, set()).add(m)
    seen, todo = set(changed), list(changed)
    while todo:
        for u in rev.get(todo.pop(), ()):
            if u not in seen:
                seen.add(u)
                todo.append(u)
    return seen


def test_scripts(t):
    """the module names of the scripts a suite entry runs"""
    return {os.path.basename(m)[:-3] for m in re.findall(r'tools/(?:tests/)?[\w]+\.py', t.get('cmd', ''))}


_SWITCH_REG = re.compile(r'COOP_FIX(?:_UNSAFE)?\(\s*"([\w.]+)"\s*,\s*"[^"]*"\s*,\s*([\w:.]+)')
_MSG = re.compile(r'\bMSG_[A-Z0-9_]+\b')


def switch_table(tree):
    """{switch: variable} of every COOP_FIX registration in mods/coop"""
    out = {}
    base = os.path.join(tree, 'mods', 'coop')
    for dp, _, fs in os.walk(base):
        for f in fs:
            if f.endswith(('.cpp', '.h')):
                try:
                    text = open(os.path.join(dp, f), errors='replace').read()
                except OSError:
                    continue
                for name, var in _SWITCH_REG.findall(text):
                    out[name] = var.split('.')[-1].split('::')[-1]
    return out


def sources(tree):
    """{repo path: text} of mods/coop's C++ files"""
    out = {}
    base = os.path.join(tree, 'mods', 'coop')
    for dp, _, fs in os.walk(base):
        for f in fs:
            if f.endswith(('.cpp', '.h')):
                p = os.path.join(dp, f)
                try:
                    out[os.path.relpath(p, tree)] = open(p, errors='replace').read()
                except OSError:
                    pass
    return out


def select(tests, changed, tree=ROOT, fixtures=None, claims=None):
    """[(test entry, [why])] of the tests the change can break, in suite order; changed = changes()"""
    mods, graph = import_graph(tree)
    by_name = {t['name']: t for t in tests}
    why = {}

    def add(t, reason):
        why.setdefault(t['name'], [])
        if reason not in why[t['name']]:
            why[t['name']].append(reason)

    full = [t for t in tests if 'full' in t['suites']]
    for t in tests:
        if 'smoke' in t['suites'] or t['name'] == 'unit':
            add(t, 'always (smoke, unit)')
    core, stages, features, changed_mods, lines = [], set(), set(), set(), []
    src = None
    for path, ch in sorted(changed.items()):
        if _match(path, NOTHING):
            continue
        if path == 'tools/tests/suite.py':
            for ln in ch:
                m = re.match(r"\s*add\('(\w+)'", ln)
                if m and m.group(1) in by_name:
                    add(by_name[m.group(1)], 'its suite entry changed')
            continue
        if _match(path, LAB_TOOLS):
            if 'unit' in by_name:
                add(by_name['unit'], f'lab tool {path}')
            continue
        if path.endswith('.py') and path.startswith('tools/'):
            changed_mods.add(os.path.basename(path)[:-3])
            continue
        if _match(path, UNIT_FILES):
            if 'unit' in by_name:
                add(by_name['unit'], f'unit tests {path}')
            continue
        if path.startswith('data/symbols/') and path.endswith('.sym'):
            names = {m.group(1) for ln in ch for m in [re.match(r'\s*([\w:~<>]+)=', ln)] if m}
            src = src if src is not None else sources(tree)
            for f, text in src.items():
                if any(f'"{n}"' in text for n in names):
                    sts = file_stages(f)
                    fts = file_features(f)
                    if sts or fts:
                        for st in sts:
                            stages.add((st, f'symbol used by {f}'))
                        for ft in fts:
                            features.add((ft, f'symbol used by {f}'))
                    else:
                        core.append(f'{path} (a symbol used by {f})')
            continue
        sts = file_stages(path)
        fts = file_features(path)
        if sts or fts:
            for st in sts:
                stages.add((st, path))
            for ft in fts:
                features.add((ft, path))
            lines += ch
        else:
            core.append(path)
            if path.endswith(('.cpp', '.h')):
                lines += ch
    # test scripts and the helpers they import
    if changed_mods:
        hit = users(graph, changed_mods)
        for t in tests:
            s = test_scripts(t) & hit
            if s:
                add(t, f'its script imports a changed file ({", ".join(sorted(s))})' if not test_scripts(t) & changed_mods
                    else 'its script changed')
    # switches and messages on the changed C++ lines
    if lines:
        table = switch_table(tree)
        text = '\n'.join(lines)
        hit = {sw for sw, var in table.items() if f'"{sw}"' in text or re.search(rf'\b{re.escape(var)}\b', text)}
        if hit:
            if claims is None:
                sys.path.insert(0, HERE)
                import labcov
                claims = labcov.claims(os.path.join(tree, 'tools', 'tests', 'suite.py'))
            named = {}
            for test, sw, _ in claims:
                named.setdefault(sw, set()).add(test)
            for sw in sorted(hit):
                for n in sorted(named.get(sw, ())):
                    if n in by_name:
                        add(by_name[n], f'names switch {sw}')
                for t in tests:
                    for m in test_scripts(t):
                        p = mods.get(m)
                        if p and sw in _read(tree, p):
                            add(t, f'its script names switch {sw}')
        msgs = set(_MSG.findall(text))
        if msgs:
            src = src if src is not None else sources(tree)
            for f, body in src.items():
                sts = file_stages(f)
                fts = file_features(f)
                if (sts or fts) and any(re.search(rf'\b{m}\b', body) for m in msgs):
                    for st in sts:
                        stages.add((st, f'message handled in {f}'))
                    for ft in fts:
                        features.add((ft, f'message handled in {f}'))
    if core:
        for t in full:
            add(t, f'core change ({", ".join(core[:3])}{" ..." if len(core) > 3 else ""})')
    for st, src_why in sorted(stages):
        for t in full:
            ts = test_stage(t, fixtures)
            if ts == st:
                add(t, f'{st} stage ({src_why})')
            elif ts is None:
                add(t, f'cross-stage, {st} changed ({src_why})')
    for ft, src_why in sorted(features):
        for t in full:
            if ft in test_features(t):
                add(t, f'{ft} feature ({src_why})')
    return [(t, why[t['name']]) for t in tests if t['name'] in why]


_cache = {}


def _read(tree, rel):
    k = (tree, rel)
    if k not in _cache:
        try:
            _cache[k] = open(os.path.join(tree, rel), errors='replace').read()
        except OSError:
            _cache[k] = ''
    return _cache[k]


def impact(base=None, tree=ROOT):
    """(base, [(test, [why])]) for the tree's change against base (default: default_base())"""
    sys.path.insert(0, os.path.join(tree, 'tools', 'tests'))
    import suite
    base = base or default_base(tree)
    return base, select(suite.T, changes(base, tree), tree)


def check_classification(tree=ROOT):
    """Audit all mods/coop/*.cpp/.h files: return (unclassified, overlap, missing_core, stats)."""
    coop_dir = os.path.join(tree, 'mods', 'coop')
    files = []
    for dp, _, fs in os.walk(coop_dir):
        for f in fs:
            if f.endswith(('.cpp', '.h')):
                files.append(os.path.relpath(os.path.join(dp, f), tree))
    files.sort()
    unclassified, overlap = [], []
    stage_n = feature_n = core_n = 0
    for f in files:
        sts = file_stages(f)
        fts = file_features(f)
        cr = is_core(f)
        if (sts or fts) and cr:
            overlap.append(f)
        if sts or fts:
            if sts:
                stage_n += 1
            if fts:
                feature_n += 1
        elif cr:
            core_n += 1
        else:
            unclassified.append(f)
    file_set = set(files)
    missing_core = [p for p in CORE_FILES if not any(ch in p for ch in '*?[') and p not in file_set]
    stats = dict(total=len(files), classified=len(files) - core_n - len(unclassified),
                 stage=stage_n, feature=feature_n, core=core_n, unclassified=len(unclassified))
    return unclassified, overlap, missing_core, stats


def cmd_check(tree=ROOT):
    unclassified, overlap, missing_core, stats = check_classification(tree)
    pct_core = (stats['core'] / stats['total'] * 100.0) if stats['total'] else 0.0
    pct_cls = (stats['classified'] / stats['total'] * 100.0) if stats['total'] else 0.0
    print(f"labimpact check: {stats['total']} mods/coop C++ files -> "
          f"{stats['classified']} stage/feature ({pct_cls:.1f}%), "
          f"{stats['core']} core ({pct_core:.1f}%), "
          f"{stats['unclassified']} unclassified")
    problems = 0
    for f in unclassified:
        print(f'  UNCLASSIFIED (silently falls into core): {f}')
        problems += 1
    for f in overlap:
        print(f'  OVERLAP (in both STAGE/FEATURE and CORE_FILES): {f}')
        problems += 1
    for f in missing_core:
        print(f'  STALE CORE_FILES entry (file does not exist): {f}')
        problems += 1
    return 1 if problems else 0


def cmd_impact(a, tree=ROOT):
    if getattr(a, 'check', False):
        return cmd_check(tree)
    base, sel = impact(getattr(a, 'base', None), tree)
    print(f'# impact against {base}: {len(sel)} tests')
    for t, why in sel:
        print(f'  {t["name"]}' + (f'  <- {"; ".join(why)[:200]}' if getattr(a, 'why', False) else ''))
    return 0


def main(argv=None):
    import argparse
    ap = argparse.ArgumentParser(description='Test impact selection and mods/coop classification check')
    ap.add_argument('--check', action='store_true',
                    help='Verify every mods/coop/*.cpp/.h is classified in STAGE_FILES, FEATURE_FILES, or CORE_FILES')
    ap.add_argument('--base', help='Compare against merge base with this rev')
    ap.add_argument('--why', action='store_true', help='Print why each test was selected')
    a = ap.parse_args(argv)
    return cmd_impact(a)


if __name__ == '__main__':
    sys.exit(main())
