#!/usr/bin/env python3
"""Lint of the game tests (make test, BUG-0430: tests and harness that hide failures).

  suite     every game test (tools/tests/coop_*.py, kit_*.py) runs in a lab suite (tools/tests/suite.py), is
            imported by one that does (a library of other tests), or says why not near its top:
            `# suite: none (<reason>)` (a measurement tool, a probe run by hand)
  counter   a check (`ck(...)`) whose condition rests on a counter of the mod (a `key=` of a mod status line
            printed from a g_ variable: `acts_sent=`, `cmds_done=`, ...) instead of the game's own state on the
            other machine (AGENTS.md 3: "assert player-visible game state, not internal mod counters"). Such a check
            needs a reason: `# counter: <reason>` on the check's line, or an entry of COUNTER_ALLOW below (the
            checks that were there when the lint came, each with why it may stay or what should replace it)
  names     every suite entry has a name of its own: the lab keys results, logs and flaky counts by name, a second
            entry of a name runs the test twice and hides one result (BUG-1886 / BUG-9282)
  copy      a test that copies a helper of tools/tests/harness.py (a def the codemod tools/harness_codemod.py would
            replace: a copy of mode / sp / num / faults / ..., the wait template): import it from harness instead
            (D4 of 0.7.15, BUG-1185, docs/06-testing.md#testing-harness)

  test_lint.py [--root <checkout>]    exit 1 on a problem
"""
import argparse
import ast
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# (test file, counter key): why the check may assert the mod's counter. "pending:" = it should assert the game's
# state instead (BUG-0430), the replacement named; the others assert the mod's own mechanism on purpose, next to a
# check of the game's state in the same test.
COUNTER_ALLOW = {
    ('coop_civ_designs.py', 'refused'):
        'the same check requires that the guest stayed in Civ after requesting the editor',
    ('coop_creature_social.py', 'refused'):
        'the refusal is the expected response to a second interaction after the species tables agree',
    ('coop_creature_e84.py', 'strays_removed'):
        'the same check also asserts the game objects (no untuned creature left); the counter says the removal ran',
    ('coop_creature_social.py', 'hidden_frames'):
        'the name tag is the mod\'s own overlay (no game state): its draw counter is what the player sees',
    ('coop_creature_social.py', 'acts_sent'):
        'the message to the host; the result is checked on the game state next (species impressed, DNA on both)',
    ('coop_creature_social.py', 'cards_refreshed'):
        'pending: the goal card text of the guest\'s game (coop.uistate) instead; DNA on both games checked before',
    ('coop_creature_social.py', 'goal_dna_paid'):
        'paid once: the DNA on both games is checked next (the game\'s value); the counter tells "once" apart',
    ('coop_creature_social_meter.py', 'visible_at_win'):
        'read from the game\'s meter window at the win message (the mod samples the game\'s flag)',
    ('coop_creature_social_meter.py', 'visible_after_win'):
        'read from the game\'s meter window half a second after the win (the mod samples the game\'s flag, BUG-1515)',
    ('coop_creature_social_meter.py', 'stage_win_msgs'):
        'the game\'s own message reached the game\'s handler (counted in the hook); the meter state is checked next',
    ('coop_creature_social_meter.py', 'open_for'):
        'with the game\'s own `visible=` flag of the meter window in the same check',
    ('coop_creature_social_prompts.py', 'prompt_fails'):
        'pending: the game\'s record of the Kook (not impressed, coop.social species) is checked on the line before',
    ('coop_exit_menu.py', 'solo_dna'):
        'pending: the guest\'s game DNA (coop.dna) after the host comes back instead of the mod\'s kept value',
    ('coop_join_other_world.py', 'local_removed'):
        'pending: the guest\'s own NPCs in its game (coop.npc creatures) instead of the removal counter',
    ('coop_migration.py', 'deferred'):
        'the order of the removal (after the cinematic) is the fix; the game\'s herd of the avatar is checked next',
    ('coop_migration.py', 'done_after'):
        'as deferred',
    ('coop_notify.py', 'shown'):
        'the panels\' screen rectangles (the game\'s UI windows) are checked on the next line',
    ('coop_rivals_tribe_polish.py', 'blocked'):
        'the same check verifies the food mat returned no native action for a neutral target',
    ('coop_select.py', 'guards'):
        'a crash guard: that the guarded path ran is the point (the crash itself is the lab\'s invariant)',
    ('coop_space_stale.py', 'down'):
        'not a counter: `coop.space hp` prints the ship\'s disabled state read from the game (spacecoop.cpp hp line)',
    ('coop_space_stale.py', 'repair'):
        'as down (the game\'s repair timer of the ship)',
    ('coop_tribe.py', 'cmds_done'):
        'pending: the host\'s member doing the order (coop.tribe: the member\'s action / target) instead',
    ('coop_tribe.py', 'rejected'):
        'pending: the host\'s member gathering at the tree (coop.tribe) instead of no rejection',
}


def _format_sources(root):
    """Scan each coop_cmds handler under its registered name, including inline lambdas."""
    registration = re.compile(r'\bcommand_add\s*\(\s*\w+\s*,\s*"coop\.(\w+)"\s*,\s*'
                              r'(?:"(?:[^"\\]|\\.)*"\s*)+,\s*(?:&?(\w+)\s*,|\[\]\s*\([^)]*\)\s*\{)')
    definition = re.compile(r'\bint\s+(\w+)\s*\([^;{}]*\)\s*\{')
    tokens = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|[{}]""", re.S)
    for f in glob.glob(os.path.join(root, 'mods', 'coop', '**', '*.cpp'), recursive=True):
        src = open(f, encoding='utf-8', errors='replace').read()
        module = os.path.splitext(os.path.basename(f))[0]
        if module != 'coop_cmds':
            yield module, src
            continue
        bodies = {m[1]: m.end() for m in definition.finditer(src)}
        for reg in registration.finditer(src):
            start = bodies.get(reg[2]) if reg[2] else reg.end()
            if start is None:
                continue
            depth = 1
            for tok in tokens.finditer(src, start):
                depth += (tok[0] == '{') - (tok[0] == '}')
                if depth == 0:
                    yield reg[1], src[start:tok.start()]
                    break


def _assign_cmds(target, value):
    """Pair unpacked names with their own expression, or with the single call returning them."""
    if isinstance(target, ast.Name):
        yield target.id, value
    elif isinstance(target, (ast.Tuple, ast.List)):
        paired = isinstance(value, (ast.Tuple, ast.List)) and len(target.elts) == len(value.elts)
        for i, child in enumerate(target.elts):
            yield from _assign_cmds(child, value.elts[i] if paired else value)


def mod_counter_keys(root):
    """Keep (command, key) for ambiguous fields and bare keys for unambiguous ones."""
    counters, other = set(), set()
    counter = re.compile(r'\(?g_(?:(?:n|lobby|wstate|diag_ui|transfer|vote_stats|puppet_stats|dna_stats)\.)?'
                         r'\w+(?:\.size\(\))?\)?')
    spec = re.compile(r'%[-+ #0-9.]*(?:ll|l|z|h)?[udixXfgcsp]')
    for module, src in _format_sources(root):
        for m in re.finditer(r'((?:"(?:[^"\\]|\\.)*"\s*)+),([^;]*?)\);', src, re.S):
            fmt = ''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1)))
            # Most commands live in their namesake module. A literal command
            # in the status line takes precedence over that convention.
            label = re.match(r'\s*coop\.(\w+)\b', fmt)
            command = label[1] if label else module
            specs = list(spec.finditer(fmt))
            if not specs or '=' not in fmt:
                continue
            args, depth, cur = [], 0, ''
            for ch in m.group(2):
                depth += ch in '([{'
                depth -= ch in ')]}'
                if ch == ',' and depth == 0:
                    args.append(cur.strip())
                    cur = ''
                else:
                    cur += ch
            args = [a for a in args + [cur.strip()] if a]
            if len(args) < len(specs):
                continue
            args = args[-len(specs):]
            for i, sm in enumerate(specs):
                km = re.search(r'(\w+)=$', fmt[:sm.start()])
                if km:
                    a = re.sub(r'^\((?:unsigned|int|double|float|long|uint32_t|size_t)\)\s*', '', args[i])
                    (counters if counter.fullmatch(a) else other).add((command, km[1]))
    # Unknown callers can use a bare field only if no command prints a game
    # value of that name. A known caller only competes with its own command.
    bare = {k for _, k in counters} - {k for _, k in other}
    return bare | {(cmd, k) for cmd, k in counters - other if k not in bare}


def counter_problems(root, keys):
    out, used = [], set()
    key_re = re.compile(r'(\w+)=\(')
    for f in sorted(glob.glob(os.path.join(root, 'tools', 'tests', 'coop_*.py'))):
        src = open(f, encoding='utf-8').read()
        try:
            tree = ast.parse(src)
        except SyntaxError as e:
            out.append(f'{os.path.relpath(f, root)}: does not parse ({e})')
            continue
        lines = src.split('\n')
        base = os.path.basename(f)

        def direct(node):
            text = ast.get_source_segment(src, node) or ''
            # Keep subcommand diagnostics (e.g. coop.tribe factions) apart
            # from the module's own status. coop.X rivals lives in X_rivals.cpp.
            commands = {cmd if sub in ('', 'status') else f'{cmd}_{sub}'
                        for cmd, sub in re.findall(r'\bcoop\.(\w+)(?:[ \t]+([a-z_]\w*))?', text)}
            for nm in ast.walk(node):
                if isinstance(nm, ast.Name) and nm.id in sources:
                    commands.update(sources[nm.id])
            ks = {k for k in key_re.findall(text) if k in keys or any((cmd, k) in keys for cmd in commands)}
            return ks, commands

        for fn in ast.walk(tree):
            if not isinstance(fn, (ast.FunctionDef, ast.AsyncFunctionDef)):
                continue
            assigned, sources = {}, {}
            events = [n for n in ast.walk(fn) if isinstance(n, (ast.Assign, ast.Call))]
            for n in sorted(events, key=lambda x: (x.lineno, x.col_offset)):
                if isinstance(n, ast.Assign):
                    # Evaluate the entire RHS before replacing any source (a, b = b, a).
                    updates = [(name, direct(expr)) for t in n.targets for name, expr in _assign_cmds(t, n.value)]
                    for name, (ks, commands) in updates:
                        assigned[name], sources[name] = ks, commands
                    continue
                if not (isinstance(n.func, ast.Name) and n.func.id == 'ck' and n.args):
                    continue
                ks, _ = direct(n.args[0])
                for nm in ast.walk(n.args[0]):
                    if isinstance(nm, ast.Name):
                        ks.update(assigned.get(nm.id, ()))
                if not ks:
                    continue
                text = '\n'.join(lines[n.lineno - 1:(n.end_lineno or n.lineno)])
                if re.search(r'#\s*counter:\s*\S', text):
                    continue
                left = [k for k in sorted(ks) if (base, k) not in COUNTER_ALLOW]
                used |= {(base, k) for k in ks}
                if left:
                    out.append(f'{os.path.relpath(f, root)}:{n.lineno}: the check rests on the mod\'s counter(s) '
                               f'{", ".join(left)}: assert the game\'s own state on the other machine, or say why '
                               f'(`# counter: <reason>` on the line, COUNTER_ALLOW in tools/tests/test_lint.py)')
    for k in sorted(k for k in set(COUNTER_ALLOW) - used if os.path.exists(os.path.join(root, 'tools', 'tests', k[0]))):
        out.append(f'tools/tests/test_lint.py: COUNTER_ALLOW {k} matches no check any more: remove it')
    return out


def suite_problems(root):
    sys.path.insert(0, os.path.join(root, 'tools', 'tests'))
    import suite  # noqa: E402
    cmds = ' '.join(t['cmd'] for t in suite.T)
    in_suite = {os.path.basename(f) for f in glob.glob(os.path.join(root, 'tools', 'tests', '*.py'))
                if re.search(r'(?:^|[\s/])' + re.escape(os.path.basename(f)) + r'\b', cmds)}
    imported = set()
    for name in in_suite:
        src = open(os.path.join(root, 'tools', 'tests', name), encoding='utf-8').read()
        imported |= {m + '.py' for m in re.findall(r'^\s*(?:from|import)\s+(\w+)', src, re.M)}
    out = []
    seen = set()
    for t in suite.T:  # BUG-1886 (BUG-9282)
        name = t.get('name')
        if name and name in seen:
            out.append(f'tools/tests/suite.py: the test name {name} is added twice: one entry per name')
        seen.add(name)
    for f in sorted(glob.glob(os.path.join(root, 'tools', 'tests', 'coop_*.py')) +
                    glob.glob(os.path.join(root, 'tools', 'tests', 'kit_*.py'))):
        name = os.path.basename(f)
        if name in in_suite or name in imported:
            continue
        head = open(f, encoding='utf-8').read().split('\n')[:40]
        if any(re.search(r'#\s*suite:\s*none\s*\(\s*\S', ln) for ln in head):
            continue
        out.append(f'tools/tests/{name}: in no lab suite (tools/tests/suite.py) and imported by no suite test: add it '
                   f'to a suite, or say why not near its top: `# suite: none (<reason>)`')
    return out


def copy_problems(root):
    """D4 (BUG-1185): a helper the tests share copied into a test again"""
    tools = os.path.join(root, 'tools')
    if not os.path.exists(os.path.join(tools, 'harness_codemod.py')):
        return []
    sys.path.insert(0, tools)
    import harness_codemod  # noqa: E402
    out = []
    for f in sorted(glob.glob(os.path.join(tools, 'tests', 'coop_*.py'))):
        p = harness_codemod.plan(f)
        if p and (p['imports'] or p['waits']):
            names = sorted(p['imports']) + ['wait'] * bool(p['waits'])
            out.append(f'{os.path.relpath(f, root)}: copies the harness helper(s) {", ".join(names)}: import them from '
                       f'tools/tests/harness.py (`tools/harness_codemod.py apply {os.path.relpath(f, root)}` does it)')
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', default=os.path.dirname(os.path.dirname(HERE)))
    a = ap.parse_args()
    keys = mod_counter_keys(a.root)
    problems = suite_problems(a.root) + counter_problems(a.root, keys) + copy_problems(a.root)
    for p in problems:
        print(p)
    print(f'test_lint: {len(keys)} mod counter keys, {len(problems)} problem(s)')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
