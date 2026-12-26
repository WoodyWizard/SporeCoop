#!/usr/bin/env python3
"""Static Refactor Oracle for SporeCoop (Phase 0 baseline & continuous regression gate).

Captures and verifies behavioral/structural invariants across refactoring waves:
  1. Hooked targets & symbols inventory (EP1 VAs via overrides_dc04aee5.sym + H->rebase /
     resolve_ep1_bytes / HookSpec / hook_sig / try_hook, plus all used H->sym() symbols).
  2. Wire manifest inventory (exact MSG_* rows, FAMILY rows, space FEATURE and KIND rows
     from mods/coop/net/messages.def and mods/coop/net/space_kinds.def).
  3. Settings & user console commands inventory (exact settings::k* IDs, keys, resolved
     defaults, bounds, scope from mods/coop/settings_core.h / settings.cpp, plus all
     registered command_add console commands).
  4. Lifecycle & CallGuard inventory (SESSION_STATE, WORLD_STATE, LIFECYCLE_STATE,
     LIFECYCLE_STATE_D, PLAYER_STATE, LIFECYCLE_HOOK, CALL_GUARD, CALL_GUARD_DEPTH).
  5. suite.py test-case coverage inventory (exact set of all non-twin registered test names).
  6. Exact LOC tracker (--loc) comparing Production C/C++, C++ Tests, Python Tools & Lab
     Tests, and Total Executable Code against tests/refactor_baseline.json.

Usage:
  python3 tools/refactor_oracle.py --capture
  python3 tools/refactor_oracle.py --verify          (default)
  python3 tools/refactor_oracle.py --loc
  python3 tools/refactor_oracle.py --self-test
"""

import argparse
import importlib.util
import json
import os
import re
import shutil
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BASELINE = os.path.join('tests', 'refactor_baseline.json')

PROD_DIRS = ('mods/coop', 'sporekit', 'updater', 'installer', 'sdk', 'loader')
CPP_EXTS = ('.c', '.cpp', '.cc', '.h', '.hpp')
PROD_LOC_EXTS = ('.c', '.cpp', '.cc', '.h', '.hpp', '.def')
TEST_LOC_EXTS = ('.c', '.cpp', '.cc', '.h', '.hpp')
TOOLS_LOC_EXTS = ('.py',)

# Core player-facing console commands that must never disappear.
CORE_USER_COMMANDS = (
    'coop.host',
    'coop.join',
    'coop.leave',
    'coop.status',
    'coop.say',
    'coop.name',
    'coop.give',
    'coop.save',
    'coop.menu',
    'coop.fix',
    'coop.settings',
    'coop.bug',
    'coop.vote',
    'coop.creations',
    'coop.role',
    'coop.ping',
    'coop.kick',
    'coop.password',
    'coop.recent',
    'coop.share',
    'coop.rivals',
    'coop.adventure',
    'coop.library',
    'coop.update',
    'coop.autosave',
    'coop.diag',
    'coop.sreport',
)

SKIP_HOOK_WRAPPER_FILES = {
    'sporekit/hooks.cpp',
    'sporekit/core.h',
    'sporekit/main.cpp',
    'sporekit/probe.cpp',
    'sdk/include/sporekit.h',
}

LIFECYCLE_MACROS = (
    'SESSION_STATE',
    'WORLD_STATE',
    'LIFECYCLE_STATE',
    'LIFECYCLE_STATE_D',
    'PLAYER_STATE',
    'LIFECYCLE_HOOK',
    'CALL_GUARD',
    'CALL_GUARD_DEPTH',
)

MSG_RE = re.compile(r'^MSG\((\d+),\s*(\w+),\s*(\w+),\s*(\w+),\s*(\w+),\s*(\w+),\s*(\w+),\s*(\w+),\s*"(.*)"\)\s*$')
FAM_RE = re.compile(r'^FAMILY\((\w+),\s*(\d+),\s*(\d+),\s*(\d+),\s*([^,]+),\s*"([^"]*)",\s*"([^"]*)"\)\s*$')
KIND_RE = re.compile(r'^KIND\((\d+),\s*(\w+),\s*(\w+),\s*(\w+)\)\s*$')
FEAT_RE = re.compile(r'^FEATURE\((\w+),\s*(\d+),\s*(\d+)\)\s*(//\s*(.*))?$')


# ---------------- parsing helpers ----------------

def read_text(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        return fh.read()


def strip_comments(text):
    """Strip C/C++ line and block comments while preserving string literals and newlines."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == 'R' and i + 1 < n and text[i + 1] == '"' and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
            m = re.match(r'R"([^(\s]*)\(', text[i:i + 32])
            if m:
                end_tok = ')' + m.group(1) + '"'
                j = text.find(end_tok, i + m.end())
                j = n if j < 0 else j + len(end_tok)
                out.append(text[i:j])
                i = j
                continue
        if ch in '"\'':
            if ch == "'" and i > 0 and text[i - 1].isalnum() and text[i - 1] not in 'uUL8':
                out.append(ch)
                i += 1
                continue
            j = i + 1
            while j < n and text[j] != ch and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j + 1, n)
            out.append(text[i:j])
            i = j
            continue
        if ch == '/' and i + 1 < n and text[i + 1] == '/':
            j = text.find('\n', i + 2)
            j = n if j < 0 else j
            i = j
            continue
        if ch == '/' and i + 1 < n and text[i + 1] == '*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append('\n' * text[i:j].count('\n'))
            i = j
            continue
        out.append(ch)
        i += 1
    return ''.join(out)


def extract_balanced(text, start_idx, open_ch='(', close_ch=')'):
    depth = 0
    in_str = None
    i = start_idx
    n = len(text)
    while i < n:
        ch = text[i]
        if in_str:
            if ch == '\\':
                i += 2
                continue
            if ch == in_str:
                in_str = None
        else:
            if ch in '"\'':
                in_str = ch
            elif ch == open_ch:
                depth += 1
            elif ch == close_ch:
                depth -= 1
                if depth == 0:
                    return text[start_idx + 1:i], i + 1
        i += 1
    return '', n


def split_top_level(s):
    args, cur = [], []
    d = b = sq = 0
    in_str = None
    i = 0
    while i < len(s):
        ch = s[i]
        if in_str:
            cur.append(ch)
            if ch == '\\' and i + 1 < len(s):
                i += 1
                cur.append(s[i])
            elif ch == in_str:
                in_str = None
        else:
            if ch in '"\'':
                in_str = ch
                cur.append(ch)
            elif ch == '(':
                d += 1
                cur.append(ch)
            elif ch == ')':
                d -= 1
                cur.append(ch)
            elif ch == '{':
                b += 1
                cur.append(ch)
            elif ch == '}':
                b -= 1
                cur.append(ch)
            elif ch == '[':
                sq += 1
                cur.append(ch)
            elif ch == ']':
                sq -= 1
                cur.append(ch)
            elif ch == ',' and d == 0 and b == 0 and sq == 0:
                args.append(''.join(cur).strip())
                cur = []
            else:
                cur.append(ch)
        i += 1
    tail = ''.join(cur).strip()
    if tail:
        args.append(tail)
    return args


def iter_files(root, dirs, exts):
    out = []
    for rel_dir in dirs:
        base = os.path.join(root, rel_dir)
        if not os.path.isdir(base):
            continue
        for cur_root, subdirs, fns in os.walk(base):
            subdirs[:] = sorted(d for d in subdirs if d not in ('__pycache__', '.git'))
            for fn in sorted(fns):
                if fn.endswith(exts):
                    full = os.path.join(cur_root, fn)
                    rel = os.path.relpath(full, root).replace(os.sep, '/')
                    out.append((rel, full))
    return out


def fmt_va(va):
    return f'0x{va:08X}'


# ---------------- 1. symbols & hooked targets ----------------

def load_symbol_tables(root):
    syms_all = {}
    syms_overrides = {}
    for rel, is_ov in (
        ('data/symbols/march2017_dc04aee5.sym', False),
        ('data/symbols/overrides_dc04aee5.sym', True),
    ):
        path = os.path.join(root, rel)
        if not os.path.isfile(path):
            continue
        for ln in read_text(path).splitlines():
            m = re.match(r'\s*([^=;#\s]+)\s*=\s*(0x[0-9A-Fa-f]+)', ln)
            if m:
                va = int(m.group(2), 16)
                syms_all[m.group(1)] = va
                if is_ov:
                    syms_overrides[m.group(1)] = va
    return syms_all, syms_overrides


def parse_hex_or_const(expr, consts):
    expr = expr.strip()
    m = re.match(r'^(0x[0-9A-Fa-f]+)[uUlL]*$', expr)
    if m:
        return int(m.group(1), 16)
    return consts.get(expr)


def resolve_var_to_va(entry, syms_all):
    kind, val = entry
    if kind == 'va':
        return val, None
    if kind == 'sym':
        return syms_all.get(val), val
    if kind == 'offset':
        base_entry, delta = val
        base_va, base_sym = resolve_var_to_va(base_entry, syms_all)
        if base_va is not None:
            sym_label = f'{base_sym}+0x{delta:X}' if base_sym else None
            return base_va + delta, sym_label
    return None, None


def collect_hooks_and_symbols(root):
    syms_all, syms_overrides = load_symbol_tables(root)
    prod_files = iter_files(root, PROD_DIRS, CPP_EXTS)

    file_codes = {}
    global_consts = {}
    # Cross-file fallback only for module-level `a_*` address globals (never short locals like a/b/p).
    extern_addr_vars = {}  # var_name -> [(rel, entry)]
    used_symbols = {}      # sym_name -> [rel, ...]

    for rel, full in prod_files:
        code = strip_comments(read_text(full))
        file_codes[rel] = code
        for m in re.finditer(r'\b(?:constexpr|const)\s+[\w:\s]+\b(\w+)\s*=\s*(0x[0-9A-Fa-f]+)[uUlL]*\s*;', code):
            global_consts[m.group(1)] = int(m.group(2), 16)
        # Collect every H->sym("..."), sym("..."), S("..."), sym_addr("..."), try_hook("..."), hook_sig("...")
        for m in re.finditer(r'\b(?:sym|S|sym_addr|try_hook|hook_sig)\s*\(\s*"([A-Za-z_][\w:]*)"', code):
            used_symbols.setdefault(m.group(1), set()).add(rel)
        # Also collect symbol table entries like {&a_Foo, "Simulator::..."} or {"SporeCoop::...", ...}
        for m in re.finditer(r'\{\s*&\s*(\w+)\s*,\s*"([A-Za-z_][\w:]*)"\s*\}', code):
            var, sname = m.group(1), m.group(2)
            used_symbols.setdefault(sname, set()).add(rel)
            if var.startswith('a_'):
                extern_addr_vars.setdefault(var, []).append((rel, ('sym', sname)))
        for m in re.finditer(r'\b(a_\w+)\s*=\s*(?:[^;]*?\?\s*)?(?:H->)?(?:sym|S|sym_addr)\s*\(\s*"([A-Za-z_][\w:]*)"\s*\)', code):
            extern_addr_vars.setdefault(m.group(1), []).append((rel, ('sym', m.group(2))))
        for m in re.finditer(r'"([A-Za-z_]\w*(?:::\w+)+)"', code):
            sname = m.group(1)
            if sname in syms_all:
                used_symbols.setdefault(sname, set()).add(rel)

    # Helper resolver functions `uintptr_t resolve_foo() { ... }`
    file_resolvers = {}
    for rel, code in file_codes.items():
        res_map = {}
        for m in re.finditer(r'\buintptr_t\s+(resolve_\w+)\s*\(\s*\)\s*\{', code):
            body, _ = extract_balanced(code, m.end() - 1, '{', '}')
            ms = re.search(r'(?:sym|S|sym_addr)\s*\(\s*"([A-Za-z_][\w:]*)"\s*\)', body)
            mr = re.search(r'(?:rebase|resolve_ep1_bytes)\s*\(\s*([0-9A-Za-z_]+)', body)
            if ms:
                res_map[m.group(1)] = ('sym', ms.group(1))
            elif mr:
                va = parse_hex_or_const(mr.group(1), global_consts)
                if va is not None:
                    res_map[m.group(1)] = ('va', va)
        file_resolvers[rel] = res_map

    def pick_extern_var(rel, var):
        cands = extern_addr_vars.get(var, [])
        if not cands:
            return None
        if len(cands) == 1:
            return cands[0][1]
        # Prefer file sharing longest basename prefix (e.g. tribe.cpp for tribe_selection.cpp)
        base = os.path.basename(rel).split('_')[0].split('.')[0]
        for cref, entry in cands:
            if os.path.basename(cref).startswith(base):
                return entry
        return cands[0][1]

    def resolve_expr(rel, expr, var_map, consts, res_map):
        expr = expr.strip()
        expr = re.sub(r'^\(\s*(?:const\s+)?void\s*\*\s*\)\s*', '', expr)
        expr = re.sub(r'^reinterpret_cast\s*<\s*void\s*\*\s*>\s*\((.*)\)$', r'\1', expr).strip()
        m = re.search(r'GetProcAddress\s*\([^,]+,\s*"([^"]+)"\s*\)', expr)
        if m:
            return ('winapi', m.group(1))
        m = re.search(r'(?:sym|S|sym_addr)\s*\(\s*"([A-Za-z_][\w:]*)"\s*\)', expr)
        if m:
            return ('sym', m.group(1))
        m = re.search(r'(?:rebase|resolve_ep1_bytes)\s*\(\s*([0-9A-Za-z_]+)', expr)
        if m:
            va = parse_hex_or_const(m.group(1), consts)
            if va is not None:
                return ('va', va)
        m = re.match(r'^"([A-Za-z_][\w:]*)"$', expr)
        if m:
            return ('sym', m.group(1))
        m = re.match(r'^(\w+)\s*\(\s*\)$', expr)
        if m and m.group(1) in res_map:
            return res_map[m.group(1)]
        va = parse_hex_or_const(expr, consts)
        if va is not None:
            return ('va', va)
        m = re.match(r'^(\w+)$', expr)
        if m:
            v = m.group(1)
            if v in var_map:
                return var_map[v]
            if v.startswith('a_'):
                return pick_extern_var(rel, v)
        return None

    hook_records = []       # (rel, kind, resolved_entry)
    winapi_hooks = set()    # Win32 API export names hooked via GetProcAddress
    unresolved_hooks = []   # dynamic/vtable/unknown targets

    for rel, code in file_codes.items():
        if rel in SKIP_HOOK_WRAPPER_FILES or rel.startswith('sdk/'):
            continue
        consts = dict(global_consts)
        for m in re.finditer(r'\b(?:constexpr|const)\s+[\w:\s]+\b(\w+)\s*=\s*(0x[0-9A-Fa-f]+)[uUlL]*\s*;', code):
            consts[m.group(1)] = int(m.group(2), 16)
        res_map = file_resolvers[rel]
        var_map = {}

        # Seed table assignments {&var, "Sym"}
        for m in re.finditer(r'\{\s*&\s*(\w+)\s*,\s*"([A-Za-z_][\w:]*)"\s*\}', code):
            var_map[m.group(1)] = ('sym', m.group(2))

        # Seed string arrays like kStats[3] = {"Sym1", ...}
        str_arrays = {}
        for m in re.finditer(r'\bconst\s+char\s*\*\s*(?:const\s+)?(\w+)\s*\[\s*\d*\s*\]\s*=\s*\{', code):
            body, _ = extract_balanced(code, m.end() - 1, '{', '}')
            items = re.findall(r'"([A-Za-z_][\w:]*)"', body)
            if items:
                str_arrays[m.group(1)] = items

        # 1a. Declarative HookSpec arrays (current & future forms: {var/sym/va, detour, orig})
        for m in re.finditer(r'\bHookSpec\s+\w+\s*\[\s*\d*\s*\]\s*=\s*\{', code):
            body, _ = extract_balanced(code, m.end() - 1, '{', '}')
            prefix = code[:m.start()]
            local_vars = dict(var_map)
            for am in re.finditer(r'\b(\w+)\s*=\s*(?:[^;]*?\?\s*)?(?:H->)?(?:sym|S|sym_addr)\s*\(\s*"([A-Za-z_][\w:]*)"\s*\)', prefix):
                local_vars[am.group(1)] = ('sym', am.group(2))
            for am in re.finditer(r'\b(\w+)\s*=\s*(?:H->)?(?:rebase|resolve_ep1_bytes)\s*\(\s*([0-9A-Za-z_]+)', prefix):
                va = parse_hex_or_const(am.group(2), consts)
                if va is not None:
                    local_vars[am.group(1)] = ('va', va)
            idx = 0
            while idx < len(body):
                p = body.find('{', idx)
                if p < 0:
                    break
                item, idx = extract_balanced(body, p, '{', '}')
                parts = split_top_level(item)
                if not parts:
                    continue
                r = resolve_expr(rel, parts[0], local_vars, consts, res_map)
                if r:
                    hook_records.append((rel, 'HookSpec', r))
                else:
                    unresolved_hooks.append(f'{rel}:HookSpec:{parts[0]}')

        # 1b. struct Opt { const char* name; void* hook; void** orig; } opts[] = { {"Sym", ...} }
        for m in re.finditer(r'\}\s*opts\s*\[\s*\]\s*=\s*\{', code):
            body, _ = extract_balanced(code, m.end() - 1, '{', '}')
            for sname in re.findall(r'\{\s*"([A-Za-z_][\w:]*)"', body):
                hook_records.append((rel, 'opts_table', ('sym', sname)))

        # 1c. try_hook("Sym", ...) (e.g. sporekit/gamehooks.cpp)
        for m in re.finditer(r'\btry_hook\s*\(\s*"([A-Za-z_][\w:]*)"', code):
            hook_records.append((rel, 'try_hook', ('sym', m.group(1))))

        # 1d. Future declarative hook_sig(...) calls
        for m in re.finditer(r'\bhook_sig\s*\(', code):
            arg_str, _ = extract_balanced(code, m.end() - 1, '(', ')')
            args = split_top_level(arg_str)
            found = None
            for a in args[:3]:
                r = resolve_expr(rel, a, var_map, consts, res_map)
                if r and r[0] in ('sym', 'va'):
                    found = r
                    break
            if found:
                hook_records.append((rel, 'hook_sig', found))
            elif args:
                unresolved_hooks.append(f'{rel}:hook_sig:{args[0]}')

        # 1e. Sequential walk for raw H->hook_create / hook_create calls
        lines = code.splitlines()
        for lineno, ln in enumerate(lines, 1):
            for am in re.finditer(r'\b(\w+)\s*=\s*[^;]*?GetProcAddress\s*\([^,]+,\s*"([^"]+)"\s*\)', ln):
                var_map[am.group(1)] = ('winapi', am.group(2))
            for am in re.finditer(r'\b(\w+)\s*=\s*(?:[^;]*?\?\s*)?(?:H->)?(?:sym|S|sym_addr)\s*\(\s*"([A-Za-z_][\w:]*)"\s*\)', ln):
                var_map[am.group(1)] = ('sym', am.group(2))
            for am in re.finditer(r'\b(\w+)\s*=\s*(?:H->)?(?:rebase|resolve_ep1_bytes)\s*\(\s*([0-9A-Za-z_]+)', ln):
                va = parse_hex_or_const(am.group(2), consts)
                if va is not None:
                    var_map[am.group(1)] = ('va', va)
            for am in re.finditer(r'\b(\w+)\s*=\s*(resolve_\w+)\s*\(\s*\)', ln):
                if am.group(2) in res_map:
                    var_map[am.group(1)] = res_map[am.group(2)]
            for am in re.finditer(r'\b(\w+)\s*=\s*(?:H->)?sym\s*\(\s*(\w+)\s*\[\s*\w+\s*\]\s*\)', ln):
                if am.group(2) in str_arrays:
                    var_map[am.group(1)] = ('sym_array', str_arrays[am.group(2)])
            # Var + offset: `cand = a_CityCaptureFromTalk + 0xF00u;`
            for am in re.finditer(r'\b(\w+)\s*=\s*(\w+)\s*\+\s*(0x[0-9A-Fa-f]+|\d+)[uUlL]*\s*;', ln):
                base_v = var_map.get(am.group(2))
                if base_v and base_v[0] in ('sym', 'va', 'offset'):
                    var_map[am.group(1)] = ('offset', (base_v, int(am.group(3), 0)))
            # Simple propagation: `lhs = rhs;`
            for am in re.finditer(r'\b(\w+)\s*=\s*(\w+)\s*;', ln):
                if am.group(2) in var_map and am.group(1) != am.group(2):
                    var_map[am.group(1)] = var_map[am.group(2)]

            if 'hook_create' not in ln:
                continue
            chunk = '\n'.join(lines[lineno - 1:lineno + 4])
            for hm in re.finditer(r'\bhook_create\s*\(', ln):
                p = chunk.find('(', hm.start())
                arg_str, _ = extract_balanced(chunk, p, '(', ')')
                args = split_top_level(arg_str)
                if len(args) < 2:
                    continue
                targ = args[1]
                # Skip wrapper loop bodies already expanded above
                if 'specs[' in targ:
                    continue
                if 'o.hook' in arg_str or ('detour' in arg_str and 'orig' in arg_str):
                    continue
                if 'kStatsGuard' in arg_str:
                    mv = re.match(r'^(?:\(\s*void\s*\*\s*\)\s*)?(\w+)$', targ)
                    if mv and mv.group(1) in var_map and var_map[mv.group(1)][0] == 'sym_array':
                        for sname in var_map[mv.group(1)][1]:
                            hook_records.append((rel, f'L{lineno}:sym_array', ('sym', sname)))
                    continue
                r = resolve_expr(rel, targ, var_map, consts, res_map)
                if r:
                    if r[0] == 'winapi':
                        winapi_hooks.add(r[1])
                    else:
                        hook_records.append((rel, f'L{lineno}', r))
                else:
                    unresolved_hooks.append(f'{rel}:L{lineno}:{targ}')

    hooked_vas = {}
    hooked_symbols = set()
    missing_hook_syms = []
    for rel, _kind, entry in hook_records:
        if entry[0] == 'sym':
            hooked_symbols.add(entry[1])
        va, sym_label = resolve_var_to_va(entry, syms_all)
        if va is None:
            if entry[0] == 'sym':
                missing_hook_syms.append(f'{rel}:{entry[1]}')
            continue
        va_key = fmt_va(va)
        rec = hooked_vas.setdefault(va_key, {'symbols': set(), 'files': set()})
        if sym_label:
            rec['symbols'].add(sym_label)
        rec['files'].add(rel)

    used_sym_map = {}
    missing_override_syms = []
    for sname in sorted(used_symbols):
        va = syms_overrides.get(sname)
        used_sym_map[sname] = fmt_va(va) if va is not None else None
        if va is None:
            missing_override_syms.append(sname)

    return {
        'hook_call_count': len(hook_records),
        'hooked_ep1_va_count': len(hooked_vas),
        'hooked_ep1_vas': {
            va: {'symbols': sorted(info['symbols']), 'files': sorted(info['files'])}
            for va, info in sorted(hooked_vas.items())
        },
        'hooked_symbols': sorted(hooked_symbols),
        'winapi_hooks': sorted(winapi_hooks),
        'dynamic_unresolved_hooks': sorted(unresolved_hooks),
        'used_symbol_count': len(used_sym_map),
        'used_symbols': used_sym_map,
        'missing_override_symbols': sorted(missing_override_syms),
        'missing_hook_symbols': sorted(missing_hook_syms),
    }


# ---------------- 2. wire manifest ----------------

def collect_wire_manifest(root):
    msgs, fams, kinds, feats = [], [], [], []
    msg_def = os.path.join(root, 'mods/coop/net/messages.def')
    if os.path.isfile(msg_def):
        for ln in read_text(msg_def).splitlines():
            if ln.startswith('MSG('):
                m = MSG_RE.match(ln)
                if m:
                    msgs.append({
                        'id': int(m.group(1)),
                        'name': f'MSG_{m.group(2)}',
                        'chan': m.group(3),
                        'dir': m.group(4),
                        'cls': m.group(5),
                        'route': m.group(6),
                        'recv': m.group(7),
                        'family': m.group(8),
                    })
            elif ln.startswith('FAMILY('):
                m = FAM_RE.match(ln)
                if m:
                    fams.append({
                        'name': m.group(1),
                        'id': int(m.group(2)),
                        'rev': int(m.group(3)),
                        'minor': int(m.group(4)),
                        'stages': [s.strip() for s in m.group(5).split('|')],
                        'files': m.group(7).split(),
                    })
    sk_def = os.path.join(root, 'mods/coop/net/space_kinds.def')
    if os.path.isfile(sk_def):
        for ln in read_text(sk_def).splitlines():
            if ln.startswith('FEATURE('):
                m = FEAT_RE.match(ln)
                if m:
                    feats.append({'name': m.group(1), 'lo': int(m.group(2)), 'hi': int(m.group(3))})
            elif ln.startswith('KIND('):
                m = KIND_RE.match(ln)
                if m:
                    kinds.append({
                        'id': int(m.group(1)),
                        'feature': m.group(2),
                        'name': f'K_{m.group(3)}',
                        'dir': m.group(4),
                    })
    return {
        'message_count': len(msgs),
        'family_count': len(fams),
        'space_feature_count': len(feats),
        'space_kind_count': len(kinds),
        'messages': msgs,
        'families': fams,
        'space_features': feats,
        'space_kinds': kinds,
    }


# ---------------- 3. settings & console commands ----------------

def eval_int_expr(expr, consts):
    expr = expr.strip()
    if re.match(r'^-?\d+$', expr):
        return int(expr, 10)
    if re.match(r'^0x[0-9A-Fa-f]+[uUlL]*$', expr):
        return int(expr.rstrip('uUlL'), 16)
    if expr in consts:
        return consts[expr]
    short = expr.split('::')[-1]
    if short in consts:
        return consts[short]
    return expr


def collect_settings(root):
    consts = {}
    # Load party:: constants referenced by settings_core.h
    party_hdr = os.path.join(root, 'mods/coop/party_difficulty_logic.h')
    if os.path.isfile(party_hdr):
        pcode = strip_comments(read_text(party_hdr))
        em = re.search(r'\benum\s+Choice\s*(?::\s*int)?\s*\{', pcode)
        if em:
            ebody, _ = extract_balanced(pcode, em.end() - 1, '{', '}')
            cur = 0
            for item in split_top_level(ebody):
                if '=' in item:
                    k, v = [x.strip() for x in item.split('=', 1)]
                    cur = eval_int_expr(v, consts)
                    consts[k] = cur
                    consts[f'party::{k}'] = cur
                else:
                    consts[item] = cur
                    consts[f'party::{item}'] = cur
                cur += 1
        for m in re.finditer(r'\bconstexpr\s+int\s+(\w+)\s*=\s*([^;]+);', pcode):
            val = eval_int_expr(m.group(2), consts)
            if isinstance(val, int):
                consts[m.group(1)] = val
                consts[f'party::{m.group(1)}'] = val

    # Parse settings_core.h (and settings.cpp as fallback if declarations ever merge)
    sc_text = ''
    for rel in ('mods/coop/settings_core.h', 'mods/coop/settings.cpp'):
        p = os.path.join(root, rel)
        if os.path.isfile(p):
            sc_text += '\n' + strip_comments(read_text(p))

    for m in re.finditer(r'\bconstexpr\s+int\s+(\w+)\s*=\s*([^;]+);', sc_text):
        val = eval_int_expr(m.group(2), consts)
        if isinstance(val, int):
            consts[m.group(1)] = val

    enum_ids = []
    em = re.search(r'\benum\s+Id\s*(?::\s*int)?\s*\{', sc_text)
    if em:
        ebody, _ = extract_balanced(sc_text, em.end() - 1, '{', '}')
        for item in split_top_level(ebody):
            name = item.split('=')[0].strip()
            if name and name != 'kCount':
                enum_ids.append(name)

    entries = []
    dm = re.search(r'\bkDefs\s*\[\s*kCount\s*\]\s*=\s*\{', sc_text)
    if dm:
        dbody, _ = extract_balanced(sc_text, dm.end() - 1, '{', '}')
        idx = 0
        row_idx = 0
        while idx < len(dbody):
            p = dbody.find('{', idx)
            if p < 0:
                break
            item, idx = extract_balanced(dbody, p, '{', '}')
            fields = split_top_level(item)
            if len(fields) >= 10:
                def unquote(s):
                    parts = re.findall(r'"((?:\\.|[^"\\])*)"', s)
                    return ''.join(parts) if parts else None

                sid = enum_ids[row_idx] if row_idx < len(enum_ids) else f'idx_{row_idx}'
                entries.append({
                    'id': f'settings::{sid}',
                    'key': unquote(fields[0]),
                    'group': unquote(fields[1]),
                    'default': eval_int_expr(fields[4], consts),
                    'min': eval_int_expr(fields[5], consts),
                    'max': eval_int_expr(fields[6], consts),
                    'scope': fields[7].strip(),
                    'ini': unquote(fields[8]) if fields[8].strip() != 'nullptr' else None,
                    'off_in_rivals': fields[9].strip() == 'true',
                })
                row_idx += 1

    return {
        'count': len(entries),
        'enum_count': len(enum_ids),
        'entries': entries,
    }


def collect_commands(root):
    coop_cmds = {}
    other_cmds = {}
    for rel, full in iter_files(root, PROD_DIRS, CPP_EXTS):
        code = strip_comments(read_text(full))
        for m in re.finditer(r'\bcommand_add\s*\(\s*[^,]+,\s*"([^"]+)"', code):
            name = m.group(1)
            if name.startswith('coop.'):
                coop_cmds.setdefault(name, []).append(rel)
            else:
                other_cmds.setdefault(name, []).append(rel)
    return {
        'coop_count': len(coop_cmds),
        'other_count': len(other_cmds),
        'coop_commands': sorted(coop_cmds),
        'other_commands': sorted(other_cmds),
    }


# ---------------- 4. lifecycle & callguard registrations ----------------

def collect_registrations(root):
    regs = {m: set() for m in LIFECYCLE_MACROS}
    macro_re = re.compile(r'\b(' + '|'.join(LIFECYCLE_MACROS) + r')\s*\(\s*"([^"]+)"')
    for rel, full in iter_files(root, PROD_DIRS, CPP_EXTS):
        code = strip_comments(read_text(full))
        # Blank preprocessor #define lines so macro definitions themselves are never matched
        lines = [ln for ln in code.splitlines() if not ln.lstrip().startswith('#')]
        cleaned = '\n'.join(lines)
        for m in macro_re.finditer(cleaned):
            regs[m.group(1)].add(m.group(2))
    return {k: sorted(v) for k, v in regs.items()}


# ---------------- 5. suite.py test coverage ----------------

def collect_suite_tests(root):
    suite_path = os.path.join(root, 'tools/tests/suite.py')
    if not os.path.isfile(suite_path):
        return {'total_count': 0, 'twin_count': 0, 'non_twin_count': 0, 'non_twin_names': []}
    spec = importlib.util.spec_from_file_location('_refactor_oracle_suite', suite_path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    tests = getattr(mod, 'T', [])
    non_twins = sorted({t['name'] for t in tests if 'twin' not in t.get('suites', ())})
    twins = sorted({t['name'] for t in tests if 'twin' in t.get('suites', ())})
    return {
        'total_count': len(tests),
        'twin_count': len(twins),
        'non_twin_count': len(non_twins),
        'non_twin_names': non_twins,
    }


# ---------------- 6. exact LOC tracker ----------------

def count_lines_in_dirs(root, dirs, exts):
    files = iter_files(root, dirs, exts)
    total_lines = 0
    for _rel, full in files:
        with open(full, 'rb') as fh:
            total_lines += sum(1 for _ in fh)
    return {'files': len(files), 'lines': total_lines}


def collect_loc(root):
    prod_breakdown = {}
    prod_files = 0
    prod_lines = 0
    for d in PROD_DIRS:
        info = count_lines_in_dirs(root, (d,), PROD_LOC_EXTS)
        prod_breakdown[d] = info
        prod_files += info['files']
        prod_lines += info['lines']
    cpp_tests = count_lines_in_dirs(root, ('tests',), TEST_LOC_EXTS)
    py_tools = count_lines_in_dirs(root, ('tools',), TOOLS_LOC_EXTS)
    total = {
        'files': prod_files + cpp_tests['files'] + py_tools['files'],
        'lines': prod_lines + cpp_tests['lines'] + py_tools['lines'],
    }
    return {
        'prod_cpp': {'files': prod_files, 'lines': prod_lines, 'by_dir': prod_breakdown},
        'cpp_tests': cpp_tests,
        'python_tools': py_tools,
        'total_executable': total,
    }


def print_loc_report(cur_loc, base_loc):
    print('=== Refactor Oracle LOC Report ===')
    print(f'{"Category":<28s} {"Base LOC":>10s} {"Curr LOC":>10s} {"Delta":>10s} {"Change":>9s} {"Files":>8s}')
    print('-' * 80)

    def row(label, b, c, files):
        delta = c - b
        pct = (delta * 100.0 / b) if b else 0.0
        sign = '+' if delta > 0 else ''
        print(f'{label:<28s} {b:>10,d} {c:>10,d} {sign + f"{delta:,d}":>10s} {pct:>+8.2f}% {files:>8,d}')

    b_by = base_loc.get('prod_cpp', {}).get('by_dir', {})
    c_by = cur_loc['prod_cpp']['by_dir']
    for d in PROD_DIRS:
        row(f'  {d}', b_by.get(d, {}).get('lines', 0), c_by[d]['lines'], c_by[d]['files'])
    print('-' * 80)
    row('Production C/C++',
        base_loc.get('prod_cpp', {}).get('lines', 0),
        cur_loc['prod_cpp']['lines'],
        cur_loc['prod_cpp']['files'])
    row('C++ Tests (tests/)',
        base_loc.get('cpp_tests', {}).get('lines', 0),
        cur_loc['cpp_tests']['lines'],
        cur_loc['cpp_tests']['files'])
    row('Python Tools & Lab (tools/)',
        base_loc.get('python_tools', {}).get('lines', 0),
        cur_loc['python_tools']['lines'],
        cur_loc['python_tools']['files'])
    print('=' * 80)
    row('TOTAL EXECUTABLE CODE',
        base_loc.get('total_executable', {}).get('lines', 0),
        cur_loc['total_executable']['lines'],
        cur_loc['total_executable']['files'])


# ---------------- snapshot & verification ----------------

def capture_snapshot(root):
    return {
        'schema_version': 1,
        'hooks_and_symbols': collect_hooks_and_symbols(root),
        'wire_manifest': collect_wire_manifest(root),
        'settings': collect_settings(root),
        'commands': collect_commands(root),
        'registrations': collect_registrations(root),
        'suite_tests': collect_suite_tests(root),
        'loc': collect_loc(root),
        'allow_removed_registrations': {},
        'allow_removed_debug_commands': [],
    }


def verify_against_baseline(cur, base, extra_allow=None):
    errors = []
    warnings = []
    allow_regs = {k: set(v) for k, v in base.get('allow_removed_registrations', {}).items()}
    allow_dbg_cmds = set(base.get('allow_removed_debug_commands', []))
    if extra_allow:
        for k, v in extra_allow.get('allow_removed_registrations', {}).items():
            allow_regs.setdefault(k, set()).update(v)
        allow_dbg_cmds.update(extra_allow.get('allow_removed_debug_commands', []))

    # 1. Hooked EP1 VAs & used symbols
    b_vas = set(base['hooks_and_symbols']['hooked_ep1_vas'].keys())
    c_vas = set(cur['hooks_and_symbols']['hooked_ep1_vas'].keys())
    lost_vas = sorted(b_vas - c_vas)
    if lost_vas:
        details = []
        for va in lost_vas[:20]:
            info = base['hooks_and_symbols']['hooked_ep1_vas'][va]
            syms = ','.join(info['symbols']) or '(rebase)'
            details.append(f'{va} ({syms})')
        more = f' (+{len(lost_vas) - 20} more)' if len(lost_vas) > 20 else ''
        errors.append(f'hooks: {len(lost_vas)} hooked EP1 VA(s) disappeared: {", ".join(details)}{more}')
    if cur['hooks_and_symbols']['missing_override_symbols']:
        miss = cur['hooks_and_symbols']['missing_override_symbols']
        errors.append(f'symbols: {len(miss)} used symbol(s) missing from overrides_dc04aee5.sym: {", ".join(miss[:15])}')
    if cur['hooks_and_symbols']['missing_hook_symbols']:
        miss = cur['hooks_and_symbols']['missing_hook_symbols']
        errors.append(f'hooks: {len(miss)} hooked symbol(s) unresolved: {", ".join(miss[:15])}')

    # 2. Wire manifest (100% identical)
    for key in ('messages', 'families', 'space_features', 'space_kinds'):
        if cur['wire_manifest'][key] != base['wire_manifest'][key]:
            errors.append(f'wire_manifest.{key}: differs from baseline '
                          f'(base={len(base["wire_manifest"][key])}, cur={len(cur["wire_manifest"][key])})')

    # 3a. Settings (100% identical)
    if cur['settings']['entries'] != base['settings']['entries']:
        errors.append(f'settings: table differs from baseline '
                      f'(base={len(base["settings"]["entries"])}, cur={len(cur["settings"]["entries"])})')
    if cur['settings']['count'] != cur['settings']['enum_count']:
        errors.append(f'settings: enum Id count ({cur["settings"]["enum_count"]}) != kDefs count ({cur["settings"]["count"]})')

    # 3b. Console commands
    c_coop = set(cur['commands']['coop_commands'])
    b_coop = set(base['commands']['coop_commands'])
    for core_cmd in CORE_USER_COMMANDS:
        if core_cmd in b_coop and core_cmd not in c_coop:
            errors.append(f'commands: core player command disappeared: {core_cmd}')
    lost_coop = sorted((b_coop - c_coop) - allow_dbg_cmds)
    if lost_coop:
        errors.append(f'commands: {len(lost_coop)} coop.* command(s) disappeared: {", ".join(lost_coop[:20])}')
    lost_other = sorted(set(base['commands']['other_commands']) - set(cur['commands']['other_commands']))
    if lost_other:
        errors.append(f'commands: {len(lost_other)} SporeKit command(s) disappeared: {", ".join(lost_other[:20])}')

    # 4. Lifecycle & CallGuard registrations
    for macro in LIFECYCLE_MACROS:
        b_set = set(base['registrations'].get(macro, []))
        c_set = set(cur['registrations'].get(macro, []))
        removed = sorted((b_set - c_set) - allow_regs.get(macro, set()))
        if removed:
            errors.append(f'registrations.{macro}: {len(removed)} registration(s) removed without allowlist: '
                          f'{", ".join(removed[:20])}')
        added = sorted(c_set - b_set)
        if added:
            warnings.append(f'registrations.{macro}: +{len(added)} new registration(s)')

    # 5. suite.py non-twin test coverage
    b_tests = set(base['suite_tests']['non_twin_names'])
    c_tests = set(cur['suite_tests']['non_twin_names'])
    lost_tests = sorted(b_tests - c_tests)
    if lost_tests:
        errors.append(f'suite_tests: {len(lost_tests)} non-twin test(s) disappeared from suite.py: '
                      f'{", ".join(lost_tests[:20])}')

    return errors, warnings


# ---------------- self-test ----------------

def run_self_test():
    tmp = tempfile.mkdtemp(prefix='refactor_oracle_selftest_')
    failures = 0
    try:
        def write(rel, text):
            full = os.path.join(tmp, rel)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, 'w', encoding='utf-8') as fh:
                fh.write(text)

        sym_a = 'SporeCoop::Alpha'  # re_lint: not-a-sym
        sym_b = 'SporeCoop::Beta'   # re_lint: not-a-sym
        write('data/symbols/overrides_dc04aee5.sym',
              f'{sym_a}=0x00AABB00 ; verified\n'
              f'{sym_b}=0x00AABB40 ; verified\n')
        write('mods/coop/mod_a.cpp',
              'static bool g_flag = false;\n'
              'CALL_GUARD("mod_a.flag", g_flag);\n'
              'SESSION_STATE("mod_a.sess", nullptr, []{}, []()->size_t{return 0;});\n'
              'void init() {\n'
              f'  uintptr_t a = H->sym("{sym_a}");\n'
              '  H->hook_create(M, (void*)a, (void*)h_A, (void**)&o_A);\n'
              '  uintptr_t b = H->rebase(0x00CCDD00u);\n'
              '  H->hook_create(M, (void*)b, (void*)h_B, (void**)&o_B);\n'
              '  H->command_add(M, "coop.host", "host", fn, nullptr, 0);\n'
              '}\n')
        write('mods/coop/net/messages.def',
              'FAMILY(session, 1, 1, 6, STAGE_ALWAYS, "session", "")\n'
              'MSG(1, HELLO, R, Guest, Session, None, Both, session, "hello")\n')
        write('mods/coop/net/space_kinds.def',
              'FEATURE(spacecoop, 1, 9)\n'
              'KIND(1, spacecoop, DOWN, Any)\n')
        write('mods/coop/settings_core.h',
              'namespace settings {\n'
              'enum Id : int { kAlpha, kCount };\n'
              'inline const Def kDefs[kCount] = {\n'
              '  {"all.alpha", "All", "Alpha", "help", 1, 0, 1, Scope::Live, nullptr, false},\n'
              '};\n}\n')
        write('tools/tests/suite.py',
              'T = [\n'
              '  {"name": "unit", "suites": {"smoke", "full"}},\n'
              '  {"name": "unit_off", "suites": {"twin"}},\n'
              ']\n')

        base = capture_snapshot(tmp)

        def expect(label, want_ok, allow=None):
            nonlocal failures
            cur = capture_snapshot(tmp)
            errs, _ = verify_against_baseline(cur, base, allow)
            ok = len(errs) == 0
            if ok != want_ok:
                print(f'  FAIL {label}: got ok={ok}, want={want_ok}, errs={errs}')
                failures += 1
            else:
                print(f'  ok   {label}')

        def mod_b_src(with_sig=True, with_cmd=True, with_sess=True):
            lines = ['static bool g_flag = false;', 'CALL_GUARD("mod_a.flag", g_flag);']
            if with_sess:
                lines.append('SESSION_STATE("mod_a.sess", nullptr, []{}, []()->size_t{return 0;});')
            lines.append('void init() {')
            lines.append(f'  const HookSpec specs[] = {{ {{"{sym_a}", (void*)h_A, (void**)&o_A}} }};')
            if with_sig:
                lines.append('  hook_sig(0x00CCDD00u, (void*)h_B, (void**)&o_B);')
            if with_cmd:
                lines.append('  H->command_add(M, "coop.host", "host", fn, nullptr, 0);')
            lines.append('}')
            return '\n'.join(lines) + '\n'

        expect('clean baseline', True)

        # Pure refactor: migrate raw hook_create to declarative HookSpec + hook_sig in another file -> MUST PASS!
        os.remove(os.path.join(tmp, 'mods/coop/mod_a.cpp'))
        write('mods/coop/mod_b.cpp', mod_b_src())
        expect('declarative HookSpec + hook_sig + cross-file move', True)

        # Plant 1: drop hooked EP1 VA
        write('mods/coop/mod_b.cpp', mod_b_src(with_sig=False))
        expect('planted dropped EP1 hook VA fails', False)

        # Restore mod_b, Plant 2: wire manifest change
        write('mods/coop/mod_b.cpp', mod_b_src())
        write('mods/coop/net/messages.def',
              'FAMILY(session, 1, 1, 6, STAGE_ALWAYS, "session", "")\n'
              'MSG(1, HELLO, R, Any, Session, None, Both, session, "hello")\n')
        expect('planted wire manifest change fails', False)
        write('mods/coop/net/messages.def',
              'FAMILY(session, 1, 1, 6, STAGE_ALWAYS, "session", "")\n'
              'MSG(1, HELLO, R, Guest, Session, None, Both, session, "hello")\n')

        # Plant 3: setting default changed
        write('mods/coop/settings_core.h',
              'namespace settings {\n'
              'enum Id : int { kAlpha, kCount };\n'
              'inline const Def kDefs[kCount] = {\n'
              '  {"all.alpha", "All", "Alpha", "help", 0, 0, 1, Scope::Live, nullptr, false},\n'
              '};\n}\n')
        expect('planted setting default drift fails', False)
        write('mods/coop/settings_core.h',
              'namespace settings {\n'
              'enum Id : int { kAlpha, kCount };\n'
              'inline const Def kDefs[kCount] = {\n'
              '  {"all.alpha", "All", "Alpha", "help", 1, 0, 1, Scope::Live, nullptr, false},\n'
              '};\n}\n')

        # Plant 4: dropped core command
        write('mods/coop/mod_b.cpp', mod_b_src(with_cmd=False))
        expect('planted dropped coop.host fails', False)

        # Plant 5: removed SESSION_STATE fails unless allowlisted
        write('mods/coop/mod_b.cpp', mod_b_src(with_sess=False))
        expect('planted removed SESSION_STATE fails', False)
        expect('allowlisted merged SESSION_STATE passes', True,
               allow={'allow_removed_registrations': {'SESSION_STATE': ['mod_a.sess']}})

        # Restore mod_b, Plant 6: dropped non-twin test from suite.py
        write('mods/coop/mod_b.cpp', mod_b_src())
        write('tools/tests/suite.py', 'T = [{"name": "unit_off", "suites": {"twin"}}]\n')
        expect('planted dropped suite.py test fails', False)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print(f'refactor_oracle --self-test: {"ALL OK" if not failures else f"{failures} FAILED"}')
    return 1 if failures else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description='Static Refactor Oracle for SporeCoop')
    ap.add_argument('--root', default=ROOT, help='Repository root path')
    ap.add_argument('--baseline', default=DEFAULT_BASELINE, help='Baseline JSON path (relative to --root or absolute)')
    ap.add_argument('--capture', action='store_true', help='Capture current tree into baseline JSON')
    ap.add_argument('--verify', action='store_true', help='Verify current tree against baseline JSON (default)')
    ap.add_argument('--loc', action='store_true', help='Print exact LOC delta report vs baseline')
    ap.add_argument('--allowlist', default=None, help='Optional JSON file with allow_removed_registrations')
    ap.add_argument('--self-test', action='store_true', help='Run built-in planted-regression self-test')
    args = ap.parse_args(argv)

    if args.self_test:
        return run_self_test()

    bpath = args.baseline if os.path.isabs(args.baseline) else os.path.join(args.root, args.baseline)

    if args.capture:
        snap = capture_snapshot(args.root)
        os.makedirs(os.path.dirname(bpath), exist_ok=True)
        with open(bpath, 'w', encoding='utf-8') as fh:
            json.dump(snap, fh, indent=2, sort_keys=False)
            fh.write('\n')
        hs = snap['hooks_and_symbols']
        wm = snap['wire_manifest']
        st = snap['settings']
        cm = snap['commands']
        rg = snap['registrations']
        su = snap['suite_tests']
        lc = snap['loc']
        reg_total = sum(len(v) for v in rg.values())
        print(f'refactor_oracle --capture: wrote {os.path.relpath(bpath, args.root)}')
        print(f'  hooks: {hs["hook_call_count"]} call sites, {hs["hooked_ep1_va_count"]} unique EP1 VAs, '
              f'{hs["used_symbol_count"]} used symbols ({len(hs["missing_override_symbols"])} missing overrides, '
              f'{len(hs["winapi_hooks"])} Win32 API hooks, {len(hs["dynamic_unresolved_hooks"])} dynamic/vtable)')
        print(f'  wire:  {wm["message_count"]} MSG types, {wm["family_count"]} families, '
              f'{wm["space_feature_count"]} space features, {wm["space_kind_count"]} space kinds')
        print(f'  cfg:   {st["count"]} settings, {cm["coop_count"]} coop.* commands, {cm["other_count"]} SporeKit commands')
        print(f'  regs:  {reg_total} lifecycle/callguard registrations '
              f'({", ".join(f"{k}={len(v)}" for k, v in rg.items())})')
        print(f'  suite: {su["total_count"]} total ({su["non_twin_count"]} non-twin, {su["twin_count"]} twin)')
        print(f'  loc:   prod={lc["prod_cpp"]["lines"]:,} ({lc["prod_cpp"]["files"]} files), '
              f'tests={lc["cpp_tests"]["lines"]:,} ({lc["cpp_tests"]["files"]} files), '
              f'tools={lc["python_tools"]["lines"]:,} ({lc["python_tools"]["files"]} files), '
              f'total={lc["total_executable"]["lines"]:,}')
        if args.loc:
            print_loc_report(lc, lc)
        return 0

    if not os.path.isfile(bpath):
        print(f'refactor_oracle: baseline not found at {bpath} (run --capture first)', file=sys.stderr)
        return 2
    with open(bpath, encoding='utf-8') as fh:
        base = json.load(fh)

    do_verify = args.verify or not args.loc
    cur = capture_snapshot(args.root)

    if args.loc:
        print_loc_report(cur['loc'], base['loc'])
        if not args.verify:
            return 0

    extra_allow = None
    if args.allowlist:
        with open(args.allowlist, encoding='utf-8') as fh:
            extra_allow = json.load(fh)

    errors, warnings = verify_against_baseline(cur, base, extra_allow)
    for w in warnings:
        print(f'refactor_oracle WARN: {w}')
    for e in errors:
        print(f'refactor_oracle FAIL: {e}', file=sys.stderr)

    hs = cur['hooks_and_symbols']
    wm = cur['wire_manifest']
    st = cur['settings']
    cm = cur['commands']
    su = cur['suite_tests']
    reg_total = sum(len(v) for v in cur['registrations'].values())
    status = 'PASS' if not errors else f'FAIL ({len(errors)} error(s))'
    print(f'refactor_oracle --verify: {status} '
          f'[ep1_hooks={hs["hooked_ep1_va_count"]}, syms={hs["used_symbol_count"]}, '
          f'msgs={wm["message_count"]}, space_kinds={wm["space_kind_count"]}, '
          f'settings={st["count"]}, coop_cmds={cm["coop_count"]}, regs={reg_total}, '
          f'non_twin_tests={su["non_twin_count"]}]')
    return 1 if errors else 0


if __name__ == '__main__':
    raise SystemExit(main())
