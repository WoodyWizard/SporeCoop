#!/usr/bin/env python3
"""Reproducible llvm-nm object-level dependency graph and cycle checker (Stage E1).

Inspects compiled translation-unit object files (default: build/obj/mods/coop/**/*.o,
excluding Windows resource objects *_rc.o) with `llvm-nm -A -g -P`:
  - Maps each external definition (T/B/D/R) to its defining translation unit.
  - Maps each undefined reference (U) to its user translation unit.
  - Excludes self-edges, external libraries (0 providers), and ambiguous definitions (>1 providers).
  - Reports object count, deduplicated directed edges, reciprocal pairs, largest SCC
    (both full and excluding central glue coop.cpp, game.cpp, session_glue.cpp), and net/
    independence.
  - Supports --tsv PATH for (caller, callee, symbols), --edge SRC:DST for exact symbol inspection,
    --forbid SRC:DST assertions (failing if the edge exists or a unit name is unknown),
    --includes for compiler .d dependency fan-in stats, and --self-test.
"""

import argparse
import collections
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OBJ_DIR = ROOT / 'build' / 'obj' / 'mods' / 'coop'
DEFAULT_EXCLUDE = ('coop.cpp', 'game.cpp', 'session_glue.cpp')
DEF_TYPES = frozenset(('T', 'B', 'D', 'R'))


def find_llvm_nm(explicit=None):
    """Locate llvm-nm from explicit path, Makefile toolchain-path, toolchain.env, PATH, or ~/.local/opt."""
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    else:
        try:
            out = subprocess.check_output(
                ['make', '-s', '-C', str(ROOT), 'toolchain-path'],
                stderr=subprocess.DEVNULL,
                text=True,
            ).strip()
            if out:
                candidates.append(Path(out) / 'bin' / 'llvm-nm')
        except (OSError, subprocess.SubprocessError):
            pass

        env_file = ROOT / 'tools' / 'toolchain.env'
        if env_file.is_file():
            for line in env_file.read_text(encoding='utf-8', errors='replace').splitlines():
                m = re.match(r'^\s*LLVM_MINGW_VERSION\s*=\s*(\S+)', line)
                if m:
                    ver = m.group(1)
                    candidates.append(
                        Path.home() / '.local' / 'opt' / f'llvm-mingw-{ver}-ucrt-ubuntu-22.04-x86_64' / 'bin' / 'llvm-nm'
                    )

        which_nm = shutil.which('llvm-nm')
        if which_nm:
            candidates.append(Path(which_nm))

        opt_glob = sorted(
            glob.glob(str(Path.home() / '.local' / 'opt' / 'llvm-mingw-*' / 'bin' / 'llvm-nm')),
            reverse=True,
        )
        candidates.extend(Path(p) for p in opt_glob)

    for cand in candidates:
        if cand.is_file() and os.access(cand, os.X_OK):
            return str(cand)
    return None


def find_cxxfilt(nm_path):
    """Locate llvm-cxxfilt next to llvm-nm or on PATH (optional, for readable symbol display)."""
    if nm_path:
        sibling = Path(nm_path).with_name('llvm-cxxfilt')
        if sibling.is_file() and os.access(sibling, os.X_OK):
            return str(sibling)
    found = shutil.which('llvm-cxxfilt') or shutil.which('c++filt')
    return found


def find_cross_cxx(nm_path):
    """Locate a C++ compiler matching llvm-nm (or host clang++/c++) for --self-test."""
    if nm_path:
        bin_dir = Path(nm_path).parent
        for name in ('i686-w64-mingw32-clang++', 'clang++'):
            cand = bin_dir / name
            if cand.is_file() and os.access(cand, os.X_OK):
                return str(cand)
    for name in ('clang++', 'g++', 'c++'):
        found = shutil.which(name)
        if found:
            return found
    return None


def demangle_symbols(syms, cxxfilt_path):
    """Return a dict mapping each mangled symbol to its demangled form (or itself if unavailable)."""
    unique = sorted(set(syms))
    if not unique or not cxxfilt_path:
        return {s: s for s in unique}
    try:
        proc = subprocess.run(
            [cxxfilt_path],
            input='\n'.join(unique) + '\n',
            capture_output=True,
            text=True,
            check=True,
        )
        lines = proc.stdout.splitlines()
        if len(lines) == len(unique):
            return dict(zip(unique, lines))
    except (OSError, subprocess.SubprocessError):
        pass
    return {s: s for s in unique}


def discover_objects(obj_dir):
    """Return dict {str(obj_path): unit_name} for compiled .o files under obj_dir (excluding *_rc.o)."""
    obj_dir = Path(obj_dir)
    if not obj_dir.is_dir():
        return {}
    obj_map = {}
    for p in sorted(obj_dir.rglob('*.o')):
        if p.name.endswith('_rc.o'):
            continue
        rel = p.relative_to(obj_dir).as_posix()
        unit = rel[:-2] + '.cpp'
        obj_map[str(p)] = unit
    return obj_map


def parse_nm_posix(nm_output, obj_to_unit):
    """Parse `llvm-nm -A -g -P` output into (edges, sym_types, stats).

    edges: dict[(caller, callee), set[symbol]]
    sym_types: dict[symbol, str]
    """
    defs = collections.defaultdict(set)
    refs = collections.defaultdict(set)
    sym_types = {}

    for line in nm_output.splitlines():
        if ': ' not in line:
            continue
        path_part, rest = line.split(': ', 1)
        unit = obj_to_unit.get(path_part)
        if unit is None:
            continue
        parts = rest.split()
        if len(parts) < 2:
            continue
        sym, sym_type = parts[0], parts[1]
        if sym_type in DEF_TYPES:
            defs[sym].add(unit)
            sym_types[sym] = sym_type
        elif sym_type == 'U':
            refs[sym].add(unit)

    edges = collections.defaultdict(set)
    ambiguous = 0
    external = 0
    self_refs = 0
    for sym, users in refs.items():
        providers = defs.get(sym)
        if not providers:
            external += 1
            continue
        if len(providers) != 1:
            ambiguous += 1
            continue
        callee = next(iter(providers))
        for caller in users:
            if caller == callee:
                self_refs += 1
            else:
                edges[(caller, callee)].add(sym)

    stats = {
        'external_symbols': external,
        'ambiguous_symbols': ambiguous,
        'self_refs': self_refs,
    }
    return dict(edges), sym_types, stats


def extract_graph(obj_dir, nm_path):
    """Run llvm-nm over all objects in obj_dir and return (units, edges, sym_types, extract_stats)."""
    obj_to_unit = discover_objects(obj_dir)
    if not obj_to_unit:
        raise RuntimeError(f'No .o files found under {obj_dir} (run `make` first)')
    cmd = [nm_path, '-A', '-g', '-P', *obj_to_unit.keys()]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
    edges, sym_types, extract_stats = parse_nm_posix(proc.stdout, obj_to_unit)
    units = sorted(obj_to_unit.values())
    return units, edges, sym_types, extract_stats


def tarjan_sccs(nodes, adj):
    """Iterative Tarjan strongly connected components algorithm (deterministic, no recursion limit)."""
    index = {}
    lowlink = {}
    on_stack = set()
    stack = []
    next_idx = 0
    sccs = []

    for start in sorted(nodes):
        if start in index:
            continue
        call_stack = [(start, iter(sorted(adj[start])))]
        index[start] = lowlink[start] = next_idx
        next_idx += 1
        stack.append(start)
        on_stack.add(start)

        while call_stack:
            v, it = call_stack[-1]
            try:
                w = next(it)
                if w not in index:
                    index[w] = lowlink[w] = next_idx
                    next_idx += 1
                    stack.append(w)
                    on_stack.add(w)
                    call_stack.append((w, iter(sorted(adj[w]))))
                elif w in on_stack:
                    if index[w] < lowlink[v]:
                        lowlink[v] = index[w]
            except StopIteration:
                call_stack.pop()
                if call_stack:
                    parent = call_stack[-1][0]
                    if lowlink[v] < lowlink[parent]:
                        lowlink[parent] = lowlink[v]
                if lowlink[v] == index[v]:
                    comp = []
                    while True:
                        w = stack.pop()
                        on_stack.remove(w)
                        comp.append(w)
                        if w == v:
                            break
                    comp.sort()
                    sccs.append(comp)

    sccs.sort(key=lambda c: (-len(c), c[0]))
    return sccs


def analyze_graph(units, edges, exclude=()):
    """Analyze a directed dependency graph, optionally excluding a set of units."""
    excl = set(exclude)
    active = [u for u in units if u not in excl]
    active_set = set(active)
    adj = {u: set() for u in active}
    rev = {u: set() for u in active}
    active_edges = {}

    for (caller, callee), syms in edges.items():
        if caller in active_set and callee in active_set:
            adj[caller].add(callee)
            rev[callee].add(caller)
            active_edges[(caller, callee)] = syms

    reciprocal = sorted(
        (a, b) for (a, b) in active_edges if a < b and (b, a) in active_edges
    )
    sccs = tarjan_sccs(active, adj)
    nontrivial_sccs = [c for c in sccs if len(c) > 1]
    max_scc = len(sccs[0]) if sccs else 0
    net_out = sorted(
        (a, b) for (a, b) in active_edges if a.startswith('net/') and not b.startswith('net/')
    )

    return {
        'objects': len(active),
        'edges': len(active_edges),
        'symbol_refs': sum(len(s) for s in active_edges.values()),
        'reciprocal_pairs': len(reciprocal),
        'reciprocal_list': reciprocal,
        'max_scc': max_scc,
        'other_sccs': [len(c) for c in nontrivial_sccs[1:]],
        'nontrivial_sccs': nontrivial_sccs,
        'net_out_edges': net_out,
        'top_fanout': sorted(((len(v), k) for k, v in adj.items()), key=lambda x: (-x[0], x[1]))[:10],
        'top_fanin': sorted(((len(v), k) for k, v in rev.items()), key=lambda x: (-x[0], x[1]))[:10],
    }


def analyze_includes(obj_dir, units):
    """Parse compiler .d dependency files under obj_dir to measure header fan-in."""
    obj_dir = Path(obj_dir)
    header_users = collections.defaultdict(set)
    unit_headers = {}
    parsed = 0
    for u in units:
        dfile = obj_dir / Path(u).with_suffix('.d')
        if not dfile.is_file():
            continue
        raw = dfile.read_text(encoding='utf-8', errors='replace').replace('\\\n', ' ')
        first = raw.splitlines()[0] if raw.splitlines() else ''
        if ':' in first:
            first = first.split(':', 1)[1]
        hdrs = set()
        for tok in first.split():
            if tok.endswith(('.h', '.hpp', '.def')):
                norm = os.path.normpath(tok).replace(os.sep, '/')
                hdrs.add(norm)
                header_users[norm].add(u)
        unit_headers[u] = len(hdrs)
        parsed += 1
    return parsed, dict(header_users), unit_headers


def write_tsv(path, edges, demangle_map=None):
    """Write TSV with columns: caller, callee, symbols."""
    out_path = Path(path)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open('w', encoding='utf-8', newline='\n') as fh:
        fh.write('caller\tcallee\tsymbols\n')
        for (caller, callee), syms in sorted(edges.items()):
            ordered = sorted(syms)
            if demangle_map:
                ordered = [demangle_map.get(s, s) for s in ordered]
            fh.write(f'{caller}\t{callee}\t{",".join(ordered)}\n')


def normalize_unit_name(name):
    name = name.strip().replace('\\', '/')
    if name.endswith('.o'):
        name = name[:-2] + '.cpp'
    return name


def parse_edge_spec(spec):
    if ':' not in spec:
        raise ValueError(f'Invalid edge spec {spec!r}: expected SRC:DST')
    src, dst = spec.split(':', 1)
    src = normalize_unit_name(src)
    dst = normalize_unit_name(dst)
    if not src or not dst:
        raise ValueError(f'Invalid edge spec {spec!r}: expected non-empty SRC:DST')
    return src, dst


def check_forbidden_edges(units, edges, specs):
    """Check --forbid SRC:DST rules. Returns list of failure messages (empty means pass)."""
    unit_set = set(units)
    failures = []
    for spec in specs:
        src, dst = parse_edge_spec(spec)
        missing = [u for u in (src, dst) if u not in unit_set]
        if missing:
            failures.append((spec, 'unknown_unit', missing))
            continue
        syms = sorted(edges.get((src, dst), ()))
        if syms:
            failures.append((spec, 'edge_present', syms))
    return failures


def run_self_test(nm_path):
    """Validate extraction, SCC, reciprocal detection, TSV, and --forbid on synthetic fixtures."""
    # Part 1: deterministic parser + graph + forbid unit checks
    obj_map = {
        '/tmp/a.o': 'a.cpp',
        '/tmp/b.o': 'b.cpp',
        '/tmp/c.o': 'c.cpp',
        '/tmp/d.o': 'd.cpp',
        '/tmp/glue.o': 'coop.cpp',
    }
    nm_sample = '\n'.join([
        '/tmp/a.o: _a_fn T 0 10',
        '/tmp/a.o: _b_fn U',
        '/tmp/a.o: _a_fn U',          # self-reference -> excluded
        '/tmp/a.o: _ambig T 0 4',     # defined in a.o and b.o -> ambiguous -> excluded
        '/tmp/a.o: _printf U',        # external lib -> excluded
        '/tmp/b.o: _b_fn T 0 10',
        '/tmp/b.o: _a_fn U',
        '/tmp/b.o: _ambig T 0 4',
        '/tmp/c.o: _c_fn T 0 10',
        '/tmp/c.o: _d_data U',
        '/tmp/c.o: _ambig U',         # ambiguous provider -> excluded
        '/tmp/d.o: _d_data D 0 4',
        '/tmp/glue.o: _g_fn T 0 10',
        '/tmp/glue.o: _a_fn U',
        '/tmp/glue.o: _c_fn U',
    ])
    edges, sym_types, ex_stats = parse_nm_posix(nm_sample, obj_map)
    units = sorted(obj_map.values())
    assert set(edges.keys()) == {
        ('a.cpp', 'b.cpp'),
        ('b.cpp', 'a.cpp'),
        ('c.cpp', 'd.cpp'),
        ('coop.cpp', 'a.cpp'),
        ('coop.cpp', 'c.cpp'),
    }, f'unexpected synthetic edges: {edges}'
    assert ex_stats['external_symbols'] == 1
    assert ex_stats['ambiguous_symbols'] == 1
    assert ex_stats['self_refs'] == 1
    assert sym_types['_d_data'] == 'D'

    full = analyze_graph(units, edges)
    assert full['objects'] == 5
    assert full['edges'] == 5
    assert full['reciprocal_pairs'] == 1
    assert full['reciprocal_list'] == [('a.cpp', 'b.cpp')]
    assert full['max_scc'] == 2
    assert full['nontrivial_sccs'] == [['a.cpp', 'b.cpp']]

    excl = analyze_graph(units, edges, exclude=DEFAULT_EXCLUDE)
    assert excl['objects'] == 4
    assert excl['edges'] == 3
    assert excl['reciprocal_pairs'] == 1
    assert excl['max_scc'] == 2

    # Forbid assertions: present edge fails, absent reverse edge passes, unknown unit fails
    f_cycle = check_forbidden_edges(units, edges, ['a.cpp:b.cpp'])
    assert len(f_cycle) == 1 and f_cycle[0][1] == 'edge_present'
    f_oneway = check_forbidden_edges(units, edges, ['c.cpp:d.cpp'])
    assert len(f_oneway) == 1 and f_oneway[0][1] == 'edge_present'
    f_reverse = check_forbidden_edges(units, edges, ['d.cpp:c.cpp', 'a.cpp:c.cpp'])
    assert not f_reverse, f'unexpected forbid failure: {f_reverse}'
    f_unknown = check_forbidden_edges(units, edges, ['missing.cpp:a.cpp'])
    assert len(f_unknown) == 1 and f_unknown[0][1] == 'unknown_unit'

    # net/ isolation check: clean net/ has 0 out-edges; a net/ -> game edge is caught
    net_units = ['net/session.cpp', 'net/udp.cpp', 'game.cpp']
    net_clean = analyze_graph(net_units, {('net/session.cpp', 'net/udp.cpp'): {'_u'}, ('game.cpp', 'net/session.cpp'): {'_s'}})
    assert net_clean['net_out_edges'] == [], net_clean['net_out_edges']
    net_dirty = analyze_graph(net_units, {('net/session.cpp', 'game.cpp'): {'_g'}})
    assert net_dirty['net_out_edges'] == [('net/session.cpp', 'game.cpp')], net_dirty['net_out_edges']

    # TSV serialization round-trip
    with tempfile.TemporaryDirectory(prefix='dep_cycles_selftest_') as td:
        tsv_path = Path(td) / 'edges.tsv'
        write_tsv(tsv_path, edges)
        rows = tsv_path.read_text(encoding='utf-8').splitlines()
        assert rows[0] == 'caller\tcallee\tsymbols'
        assert 'a.cpp\tb.cpp\t_b_fn' in rows
        assert 'c.cpp\td.cpp\t_d_data' in rows

        # Part 2: real compiled objects + llvm-nm end-to-end validation
        cxx = find_cross_cxx(nm_path)
        if not nm_path or not cxx:
            raise RuntimeError(f'self-test requires llvm-nm and C++ compiler (nm={nm_path}, cxx={cxx})')
        sources = {
            'a.cpp': (
                'int b_fn();\n'
                'int ambig_fn() { return 1; }\n'
                'int a_fn() { return b_fn(); }\n'
                'int a_self() { return a_fn(); }\n'
            ),
            'b.cpp': (
                'int a_fn();\n'
                'int ambig_fn() { return 2; }\n'
                'int b_fn() { return a_fn(); }\n'
            ),
            'c.cpp': (
                'extern int d_val;\n'
                'int ambig_fn();\n'
                'int external_missing();\n'
                'int c_fn() { return d_val + ambig_fn() + external_missing(); }\n'
            ),
            'd.cpp': (
                'int d_val = 42;\n'
            ),
        }
        obj_dir = Path(td) / 'obj'
        obj_dir.mkdir()
        for fname, code in sources.items():
            src = Path(td) / fname
            src.write_text(code, encoding='utf-8')
            obj = obj_dir / (Path(fname).stem + '.o')
            subprocess.run([cxx, '-std=c++20', '-O0', '-c', str(src), '-o', str(obj)], check=True)

        real_units, real_edges, _real_types, _real_stats = extract_graph(obj_dir, nm_path)
        real_full = analyze_graph(real_units, real_edges)
        assert real_full['objects'] == 4, real_full
        assert real_full['edges'] == 3, real_edges
        assert real_full['reciprocal_pairs'] == 1, real_full
        assert real_full['reciprocal_list'] == [('a.cpp', 'b.cpp')], real_full
        assert real_full['max_scc'] == 2, real_full
        assert ('c.cpp', 'd.cpp') in real_edges, real_edges
        assert ('d.cpp', 'c.cpp') not in real_edges, real_edges
        assert ('c.cpp', 'a.cpp') not in real_edges and ('c.cpp', 'b.cpp') not in real_edges, real_edges
        assert check_forbidden_edges(real_units, real_edges, ['a.cpp:b.cpp']), 'known cycle must fail'
        assert check_forbidden_edges(real_units, real_edges, ['c.cpp:d.cpp']), 'known one-way must fail'
        assert not check_forbidden_edges(real_units, real_edges, ['d.cpp:c.cpp', 'b.cpp:d.cpp'])

    print(f'dep_cycles self-test: PASS (synthetic + real llvm-nm via {Path(nm_path).name})')


def main():
    ap = argparse.ArgumentParser(description='llvm-nm object-level dependency graph and cycle checker')
    ap.add_argument('--obj-dir', default=str(DEFAULT_OBJ_DIR), help='Directory containing compiled .o files')
    ap.add_argument('--nm', default=None, help='Explicit path to llvm-nm binary')
    ap.add_argument(
        '--exclude',
        default=','.join(DEFAULT_EXCLUDE),
        help='Comma-separated TUs excluded from secondary SCC analysis',
    )
    ap.add_argument('--tsv', default=None, help='Write (caller, callee, symbols) TSV to this path')
    ap.add_argument('--edge', action='append', default=[], help='Inspect exact symbols on SRC:DST (repeatable)')
    ap.add_argument('--forbid', action='append', default=[], help='Fail if directed edge SRC:DST exists (repeatable)')
    ap.add_argument('--forbid-net-out', action='store_true', help='Fail if any net/ object depends on a non-net/ object')
    ap.add_argument('--demangle', action='store_true', help='Demangle symbols in --edge/--forbid/--tsv output')
    ap.add_argument('--includes', action='store_true', help='Also report header fan-in from compiler .d files')
    ap.add_argument('--json', action='store_true', help='Emit summary metrics as JSON')
    ap.add_argument('--self-test', action='store_true', help='Run built-in synthetic and real llvm-nm self-test')
    args = ap.parse_args()

    nm_path = find_llvm_nm(args.nm)
    if args.self_test:
        try:
            run_self_test(nm_path)
            return 0
        except Exception as exc:
            print(f'dep_cycles self-test: FAIL: {exc}', file=sys.stderr)
            return 1

    if not nm_path:
        print('ERROR: llvm-nm not found (checked Makefile toolchain-path, toolchain.env, PATH, ~/.local/opt/llvm-mingw-*)',
              file=sys.stderr)
        return 2

    try:
        units, edges, sym_types, extract_stats = extract_graph(args.obj_dir, nm_path)
    except Exception as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 2

    exclude = tuple(normalize_unit_name(x) for x in args.exclude.split(',') if x.strip())
    full = analyze_graph(units, edges)
    excl = analyze_graph(units, edges, exclude=exclude)
    cxxfilt = find_cxxfilt(nm_path)

    all_syms = set()
    if args.tsv and args.demangle:
        for s in edges.values():
            all_syms.update(s)
    for spec in list(args.edge) + list(args.forbid):
        try:
            src, dst = parse_edge_spec(spec)
            all_syms.update(edges.get((src, dst), ()))
        except ValueError:
            pass
    dem_map = demangle_symbols(all_syms, cxxfilt) if all_syms else {}

    if args.tsv:
        write_tsv(args.tsv, edges, dem_map if args.demangle else None)

    failures = []
    if args.forbid:
        try:
            failures = check_forbidden_edges(units, edges, args.forbid)
        except ValueError as exc:
            print(f'ERROR: {exc}', file=sys.stderr)
            return 2
    net_out_failed = bool(args.forbid_net_out and full['net_out_edges'])

    if args.json:
        payload = {
            'nm': nm_path,
            'obj_dir': str(args.obj_dir),
            'full': {
                'objects': full['objects'],
                'edges': full['edges'],
                'symbol_refs': full['symbol_refs'],
                'reciprocal_pairs': full['reciprocal_pairs'],
                'max_scc': full['max_scc'],
                'other_sccs': full['other_sccs'],
                'net_out_edges': full['net_out_edges'],
            },
            'excluded': {
                'exclude': list(exclude),
                'objects': excl['objects'],
                'edges': excl['edges'],
                'reciprocal_pairs': excl['reciprocal_pairs'],
                'max_scc': excl['max_scc'],
                'other_sccs': excl['other_sccs'],
            },
            'extract': extract_stats,
            'forbid_failures': [
                {'spec': spec, 'reason': reason, 'detail': detail}
                for spec, reason, detail in failures
            ],
            'net_out_failed': net_out_failed,
        }
        print(json.dumps(payload, indent=2))
        return 1 if (failures or net_out_failed) else 0

    print(
        f"dep_cycles: objects={full['objects']} edges={full['edges']} symbols={full['symbol_refs']} "
        f"reciprocal_pairs={full['reciprocal_pairs']} max_scc={full['max_scc']} "
        f"other_sccs={full['other_sccs']}"
    )
    print(
        f"dep_cycles (excl {','.join(exclude)}): objects={excl['objects']} edges={excl['edges']} "
        f"reciprocal_pairs={excl['reciprocal_pairs']} max_scc={excl['max_scc']} "
        f"other_sccs={excl['other_sccs']}"
    )
    print(f"dep_cycles net_out_edges={len(full['net_out_edges'])} {full['net_out_edges']}")

    if args.edge:
        for spec in args.edge:
            try:
                src, dst = parse_edge_spec(spec)
            except ValueError as exc:
                print(f'ERROR: {exc}', file=sys.stderr)
                return 2
            syms = sorted(edges.get((src, dst), ()))
            print(f'edge {src} -> {dst}: {len(syms)} symbols')
            for s in syms:
                t = sym_types.get(s, '?')
                d = dem_map.get(s, s)
                if d != s:
                    print(f'  [{t}] {s} | {d}')
                else:
                    print(f'  [{t}] {s}')

    if args.includes:
        parsed, hdr_users, unit_hdrs = analyze_includes(args.obj_dir, units)
        print(f'includes (.d parsed={parsed}):')
        watched = (
            'mods/coop/coop_state.h',
            'mods/coop/rivals.h',
            'mods/coop/space_ext.h',
            'mods/coop/species_line.h',
            'mods/coop/creations.h',
            'mods/coop/tribe_internal.h',
            'mods/coop/cellsync_internal.h',
            'mods/coop/net/session.h',
        )
        for h in watched:
            print(f'  {h}: {len(hdr_users.get(h, ()))} TUs')
        top_hdrs = sorted(((len(v), k) for k, v in hdr_users.items()), key=lambda x: (-x[0], x[1]))[:12]
        print('  top headers:', [(k, n) for n, k in top_hdrs])
        top_units = sorted(((n, u) for u, n in unit_hdrs.items()), key=lambda x: (-x[0], x[1]))[:8]
        print('  max headers per TU:', [(u, n) for n, u in top_units])

    if args.forbid:
        failed_specs = {spec for spec, _, _ in failures}
        for spec in args.forbid:
            if spec not in failed_specs:
                src, dst = parse_edge_spec(spec)
                print(f'PASS forbid {src} -> {dst}: absent')
        for spec, reason, detail in failures:
            src, dst = parse_edge_spec(spec)
            if reason == 'unknown_unit':
                print(f'FAIL forbid {src} -> {dst}: unknown unit(s) {detail}', file=sys.stderr)
            else:
                print(f'FAIL forbid {src} -> {dst}: {len(detail)} symbol(s) present:', file=sys.stderr)
                for s in detail:
                    t = sym_types.get(s, '?')
                    d = dem_map.get(s, s)
                    line = f'  [{t}] {s} | {d}' if d != s else f'  [{t}] {s}'
                    print(line, file=sys.stderr)
    if args.forbid_net_out:
        if net_out_failed:
            print(f"FAIL forbid-net-out: {len(full['net_out_edges'])} edge(s) out of net/: {full['net_out_edges']}",
                  file=sys.stderr)
        else:
            print('PASS forbid-net-out: net/ has 0 outgoing edges')

    if failures or net_out_failed:
        return 1

    return 0


if __name__ == '__main__':
    sys.exit(main())
