#!/usr/bin/env python3
"""Knowledge check (docs/10-dev-pipeline.md): every game symbol the code asks for by name must be
in data/symbols/*.sym of EVERY supported build (<name>_<exe hash>.sym; GOG 2024 only since the GOG 2016 files went
in 0.7.15, BUG-1125; a missing name returns 0 and
silently turns a feature off on that build), and every entry of the hand-written overrides files
must say how sure it is (verified / likely / unknown)."""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
known = {}
by_build = {}  # exe hash (file name suffix) -> names
checked = {}  # exe hash -> names in the hand-written overrides file (a signature checked by a person)
for f in sorted(glob.glob(os.path.join(ROOT, 'data', 'symbols', '*.sym'))):
    build = os.path.basename(f)[:-4].rsplit('_', 1)[-1]
    for i, line in enumerate(open(f, errors='replace'), 1):
        m = re.match(r'\s*([^=;#\s]+)\s*=\s*(0x[0-9A-Fa-f]+)\s*(;.*)?$', line)
        if m:
            by_build.setdefault(build, set()).add(m.group(1))
            if os.path.basename(f).startswith('overrides'):
                checked.setdefault(build, set()).add(m.group(1))
            known.setdefault(m.group(1), (os.path.basename(f), i, (m.group(3) or '').strip()))
used = {}
SRC = sorted(glob.glob(os.path.join(ROOT, 'mods', '**', '*.cpp'), recursive=True)) + \
    sorted(glob.glob(os.path.join(ROOT, 'mods', '**', '*.h'), recursive=True)) + \
    sorted(glob.glob(os.path.join(ROOT, 'sporekit', '*.cpp'))) + sorted(glob.glob(os.path.join(ROOT, 'sporekit', '*.h')))
for f in SRC:
    for i, line in enumerate(open(f, errors='replace'), 1):
        where = f'{os.path.relpath(f, ROOT)}:{i}'
        for m in re.finditer(r'\b(?:sym|S|sym_addr|try_hook|hook_sig)\(\s*"([A-Za-z_][\w:]*)"\s*[,)]', line):
            used.setdefault(m.group(1), where)
        if 're_lint: not-a-sym' in line:
            continue
        # BUG-0216: names looked up through a table (`rets[i]`, `try_hook("App::...")`, `req[k]`): a
        # string literal that is exactly a qualified name of a .sym file, or any literal on a line
        # marked `// re_lint: sym`
        for lit in re.findall(r'"([A-Za-z_][\w:]*)"', line):
            if ('::' in lit and lit in known) or 're_lint: sym' in line:
                used.setdefault(lit, where)
# BUG-0430: the test tools ask the game for symbols by name too (`call Simulator::cCivExpansion::Get thiscall`,
# `sym`, `mem.read`, `probe`); a name missing from a .sym makes the console answer an error and the test check
# something else. tools_selftest.py holds made-up names on purpose.
for f in sorted(glob.glob(os.path.join(ROOT, 'tools', '*.py')) + glob.glob(os.path.join(ROOT, 'tools', 'tests', '*.py'))):
    if os.path.basename(f) in ('tools_selftest.py', 're_lint.py'):
        continue
    for i, line in enumerate(open(f, errors='replace'), 1):
        if 're_lint: not-a-sym' in line:
            continue
        where = f'{os.path.relpath(f, ROOT)}:{i}'
        for m in re.finditer(r'\b(?:sym|call|probe|mem\.read|mem\.write|mem\.ptr)\s+([A-Za-z_]\w*(?:::\w+)+)', line):
            used.setdefault(m.group(1), where)
        for lit in re.findall(r'''['"]([A-Za-z_]\w*(?:::\w+)+)['"]''', line):
            used.setdefault(lit, where)
bad = 0
for name, where in sorted(used.items()):
    if name not in known:
        print(f'missing symbol {name} (used at {where}): add it to data/symbols/overrides_*.sym')
        bad += 1
    else:
        for build, names in sorted(by_build.items()):
            if name not in names:
                print(f'missing symbol {name} (used at {where}) for build {build}: port it to '
                      f'data/symbols/overrides_{build}.sym (docs/05-re-notes.md 5.1.1)')
                bad += 1
# BUG-0143: a name only in a generated file (ModAPI's address, "high" / "medium") has no checked
# convention, argument count or return: every name the code uses needs an overrides entry of every
# supported build, with its confidence and signature
for name, where in sorted(used.items()):
    for build in sorted(by_build):
        if name not in by_build[build] or name in checked.get(build, ()):
            continue
        print(f'unchecked symbol {name} (used at {where}) for build {build}: only in a generated .sym; check its '
              f'signature in the disassembly and add it to data/symbols/overrides_{build}.sym')
        bad += 1
# every line of every hand-written overrides file, also when a generated file has the same name
# (the usual reason to write an override) or the name appears twice (BUG-0086)
for f in sorted(glob.glob(os.path.join(ROOT, 'data', 'symbols', 'overrides_*.sym'))):
    for i, line in enumerate(open(f, errors='replace'), 1):
        m = re.match(r'\s*([^=;#\s]+)\s*=\s*(0x[0-9A-Fa-f]+)\s*(;.*)?$', line)
        if m and not re.search(r'\b(verified|likely|unknown)\b', m.group(3) or '', re.I):
            print(f'{os.path.basename(f)}:{i} {m.group(1)}: say how sure it is (verified / likely / unknown) '
                  f'and what it does')
            bad += 1
# BUG-0430: the return type. A function that returns a float leaves it in ST0 (x87), not in EAX: called as
# `thiscall<int>` the caller reads garbage, and a call that ignores a float result leaves the x87 stack as the
# game's own callers do only when it pops it. Every name the code calls with a float / double result
# (`thiscall<float>(a_X, ...)`, `cdecl_call<double>(...)`, a cast to `float(__thiscall*)(...)`) says so in its
# overrides entry of every supported build (`returns: float (ST0)`, or the older `-> float`, `float in ST0`);
# and a name whose entry says it returns a float is not called with an integer or pointer result.
FLOAT_NOTE = re.compile(r'returns:\s*(?:float|double)|->\s*(?:float|double)\b|\bST\(?0\)?|\b(?:float|double)\s+in\s+st'
                        r'|\b(?:cdecl|thiscall|stdcall|fastcall)\s+(?:float|double)\b|\bfld\w*\s+(?:result|\[)', re.I)
CALL_T = re.compile(r'\b(?!vcall\b)\w*call<\s*([\w:]+\s*\**)\s*>\(\s*([A-Za-z_]\w*)\b')
CAST_T = re.compile(r'\(\s*(float|double)\s*\(\s*__\w+\s*\*\s*\)\s*\([^)]*\)\s*\)\s*([A-Za-z_]\w*)')
ASSIGN = re.compile(r'\b([A-Za-z_]\w*)\s*=\s*(?:[^;]*?\?\s*)?(?:H->)?(?:sym|S|sym_addr)\(\s*"([A-Za-z_][\w:]*)"\s*\)'
                    r'|\{\s*&\s*([A-Za-z_]\w*)\s*,\s*"([A-Za-z_][\w:]*)"\s*\}')
# Calling-convention check: compare explicit convention annotations in overrides_*.sym (__cdecl / cdecl,
# __thiscall / thiscall, __stdcall / stdcall, __fastcall / fastcall) against cdecl_call / thiscall /
# stdcall / fastcall calls and function-pointer casts in mods/ and sporekit/.
CC_NOTE = re.compile(r'\b(?:__)?(cdecl|thiscall|stdcall|fastcall)(?!-like)\b', re.I)
CALL_CC = re.compile(r'\b(cdecl_call|thiscall|stdcall_call|stdcall|fastcall_call|fastcall)\s*<[^>]+>\s*\(\s*([A-Za-z_]\w*)\b')
CALL_CC_DIRECT = re.compile(r'\b(cdecl_call|thiscall|stdcall_call|stdcall|fastcall_call|fastcall)\s*<[^>]+>\s*\(\s*'
                            r'(?:H->)?(?:sym|S|sym_addr)\(\s*"([A-Za-z_][\w:]*)"\s*\)')
CAST_CC = re.compile(r'\(\s*[\w:*\s]+?\(\s*__(cdecl|thiscall|stdcall|fastcall)\s*\*\s*\)\s*\([^)]*\)\s*\)\s*([A-Za-z_]\w*)')
REINT_CC = re.compile(r'reinterpret_cast\s*<\s*[\w:*\s]+?\(\s*__(cdecl|thiscall|stdcall|fastcall)\s*\*\s*\)\s*\([^)]*\)\s*>\s*\(\s*([A-Za-z_]\w*)\s*\)')


def _norm_cc(s):
    s = s.lower()
    return s[:-5] if s.endswith('_call') else s


def _sym_conv(cmt):
    head = cmt.split(':', 1)[0]
    m = CC_NOTE.search(head) or CC_NOTE.search(cmt)
    return m.group(1).lower() if m else None


def _cc_mismatch(call_cc, ov_cc, cmt):
    if call_cc == ov_cc:
        return False
    # x86-32: fastcall without an EDX input (1-arg ECX or ECX + stack args) is ABI-identical to thiscall
    if call_cc == 'thiscall' and ov_cc == 'fastcall':
        if not re.search(r'\bedx\b', re.sub(r'\bedx\s*:\s*eax\b', '', cmt, flags=re.I), re.I):
            return False
    if call_cc == 'thiscall' and ov_cc == 'stdcall' and re.search(r'\becx\s+unused\b', cmt, re.I):
        return False
    return True


notes = {}  # build -> name -> the overrides entry's comment
for f in sorted(glob.glob(os.path.join(ROOT, 'data', 'symbols', 'overrides_*.sym'))):
    build = os.path.basename(f)[:-4].rsplit('_', 1)[-1]
    for line in open(f, errors='replace'):
        m = re.match(r'\s*([^=;#\s]+)\s*=\s*(0x[0-9A-Fa-f]+)\s*(;.*)?$', line)
        if m:
            notes.setdefault(build, {})[m.group(1)] = m.group(3) or ''
ret_seen = set()
cc_seen = set()
for f in SRC:
    lines = open(f, errors='replace').read().split('\n')
    named = {}  # variable -> symbol name: the nearest assignment above, else any in the file (module globals)
    for ln in lines:
        for m in ASSIGN.finditer(ln):
            named.setdefault(m.group(1) or m.group(3), m.group(2) or m.group(4))
    near = {}
    for i, ln in enumerate(lines, 1):
        code = ln.split('//', 1)[0]
        for m in ASSIGN.finditer(code):
            near[m.group(1) or m.group(3)] = m.group(2) or m.group(4)
        where = f'{os.path.relpath(f, ROOT)}:{i}'
        calls = [(m.group(1).replace(' ', ''), m.group(2)) for m in CALL_T.finditer(code)] + \
            [(m.group(1), m.group(2)) for m in CAST_T.finditer(code)]
        for rtype, var in calls:
            name = near.get(var) or named.get(var)
            if not name:
                continue
            is_float = rtype in ('float', 'double')
            # Skip exempt void/pointer calls BEFORE ret_seen so they never mask a later integer mismatch (ARC-11).
            if not is_float and rtype in ('void', 'void*', 'float*'):
                continue
            for build in sorted(notes):
                if name not in notes[build] or (name, build, is_float) in ret_seen:
                    continue
                says_float = bool(FLOAT_NOTE.search(notes[build][name]))
                if is_float and not says_float:
                    print(f'overrides_{build}.sym {name}: called with a {rtype} result at {where}: say so in its entry '
                          f'(`returns: float (ST0)`) after checking the disassembly (fld / fstp before the ret)')
                    bad += 1
                elif not is_float and says_float:
                    print(f'{where}: {name} is called with a {rtype} result, its overrides_{build}.sym entry says it '
                          f'returns a float in ST0')
                    bad += 1
                ret_seen.add((name, build, is_float))
        if 're_lint: ok-conv' in ln:
            continue
        cc_calls = [(_norm_cc(m.group(1)), m.group(2)) for m in CALL_CC_DIRECT.finditer(code)]
        for m in CALL_CC.finditer(code):
            var = m.group(2)
            if var in ('sym', 'S', 'sym_addr'):
                continue
            name = near.get(var) or named.get(var)
            if name:
                cc_calls.append((_norm_cc(m.group(1)), name))
        for rx in (CAST_CC, REINT_CC):
            for m in rx.finditer(code):
                name = near.get(m.group(2)) or named.get(m.group(2))
                if name:
                    cc_calls.append((_norm_cc(m.group(1)), name))
        for call_cc, name in cc_calls:
            for build in sorted(notes):
                cmt = notes[build].get(name, '')
                ov_cc = _sym_conv(cmt)
                if not ov_cc or (where, name, build, call_cc) in cc_seen:
                    continue
                cc_seen.add((where, name, build, call_cc))
                if _cc_mismatch(call_cc, ov_cc, cmt):
                    print(f'{where}: {name} is called as {call_cc}, but overrides_{build}.sym says {ov_cc}')
                    bad += 1
print(f're_lint: {len(used)} symbols used by the code, {len(known)} known, builds {", ".join(sorted(by_build))}, {bad} problem(s)')
sys.exit(1 if bad else 0)
