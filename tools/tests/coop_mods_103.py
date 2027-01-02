#!/usr/bin/env python3
# suite: none (exhaustive 103-mod isolated live Wine release verification run on demand)
"""Live isolated Wine 103/103 verification for every SporeCoop CompatHub mod profile.

Parses all 103 ModProfile definitions directly from mods/compathub/compathub_entries_{a,b,c}.cpp
and mods/compathub/compathub_catalog.h, deploys sporecoop.compathub into a dedicated lab lane
(default lane 3), launches ONE live Wine Spore instance, verifies vanilla baseline, then tests
EVERY SINGLE MOD #1..#103 in strict isolation:
  1. Writes a realistic synthetic artifact matching ONLY mod #i (valid minimal DBPF 3.0 archive
     in DataEP1/ or SporebinEP1/mLibs/ for package mods so coop.dll's real DBPF scanner discovers
     and hashes it; synthetic DLL in SporebinEP1/mLibs/, CoreLibs/, or ribosome/plugins/ for DLL
     mods so compathub.dll's real directory scanners discover it).
  2. Runs `coop.mods rescan`, `cheat compathub rescan`, `cheat compathub status`, and inspects
     live `coop.mods diag` (including live SC_LIMIT_* effective values reported by coop.dll).
  3. Asserts STRICTLY:
       - catalog == 103, matched == 1 (zero cross-matches with the other 102 mods), yielded == 0
       - active mods list == [expected_slug]
       - active gameplay slugs list == ([expected_slug] if gameplay tier else [])
       - active shims bitmask == expected_shims
       - all 9 live SC_LIMIT_* caps == max(vanilla_default[k], expected_limit[k])
  4. For 19 representative profiles spanning ALL 13 categories and ALL 9 SC_LIMIT_* types, also
     verifies live automatic hot-yield (`coop.mods sim_native register ...` -> yielded=1,
     matched=0, shims=0x0, all 9 limits back to vanilla defaults without manual rescan) and
     automatic un-yield (`coop.mods sim_native unregister ...` -> matched=1, yielded=0,
     shims and all 9 limits restored).
  5. Deletes the synthetic artifact, rescans, and asserts clean return to vanilla
     (matched=0, yielded=0, shims=0x0, all 9 limits at vanilla defaults).
  6. Audits live faults (`exc` == 0) and full sporekit.<inst>.log (0 MH_ERROR, 0 [ERR], 0 crashes),
     stops the Wine game cleanly, removes every temporary file/directory from the lane, and writes
     JSON + Markdown reports.

Usage:
  python3 tools/tests/coop_mods_103.py --lane 3 \\
      --report-json path/to/mods_103_wine_report.json \\
      --report-md path/to/mods_103_wine_report.md
"""
import argparse
import datetime
import json
import os
import re
import shutil
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
COMPATHUB_ID = 'sporecoop.compathub'

LIMIT_KEYS = (
    'cities',
    'colonies',
    'nests',
    'pack',
    'tribe',
    'gaprops',
    'gatext',
    'pradius',
    'spices',
)

VANILLA_LIMITS = {
    'cities': 10,
    'colonies': 3,
    'nests': 16,
    'pack': 3,
    'tribe': 12,
    'gaprops': 512,
    'gatext': 192,
    'pradius': 100,
    'spices': 6,
}

LIMIT_KIND_TO_KEY = {
    'SC_LIMIT_CITIES': 'cities',
    'SC_LIMIT_COLONIES': 'colonies',
    'SC_LIMIT_NESTS': 'nests',
    'SC_LIMIT_PACK_SIZE': 'pack',
    'SC_LIMIT_TRIBE_POP': 'tribe',
    'SC_LIMIT_GA_PROPS': 'gaprops',
    'SC_LIMIT_GA_TEXT_BYTES': 'gatext',
    'SC_LIMIT_PLANET_RADIUS_SCALE': 'pradius',
    'SC_LIMIT_CUSTOM_SPICES': 'spices',
}

TIER_NAMES = {
    'kTierClientOnly': 'client_only',
    'kTierContentPack': 'content_pack',
    'kTierGameplay': 'gameplay',
}

CATEGORY_NAMES = {
    'CAT_OVERHAUL': 'overhaul',
    'CAT_PARTS': 'parts',
    'CAT_EDITOR': 'editor',
    'CAT_FRAMEWORK': 'framework',
    'CAT_GRAPHICS_UI': 'graphics_ui',
    'CAT_QOL': 'qol',
    'CAT_CELL': 'cell',
    'CAT_CREATURE': 'creature',
    'CAT_TRIBE': 'tribe',
    'CAT_CIV': 'civ',
    'CAT_SPACE': 'space',
    'CAT_GA': 'ga',
    'CAT_DISCORD_COMMUNITY': 'discord_community',
}

# DLL-based mods placed in SporebinEP1/mLibs/, CoreLibs/, or ribosome/plugins/.
CORELIBS_INDICES = {75, 81}
DLL_MOD_INDICES = {11, 12, 13, 15, 16, 19, 20, 21, 28, 29, 30, 31, 41, 66, 74, 75, 77, 81, 102}

# 19 diverse representative mods spanning ALL 13 categories and ALL 9 SC_LIMIT_* kinds
# for live automatic hot-yield + un-yield verification.
AUTO_YIELD_INDICES = {
    1,    # overhaul: dark-injection (pack=8)
    6,    # parts: camben-color-pack (content_pack)
    16,   # editor: force-save (gameplay)
    19,   # framework: universal-property-enhancer (gameplay)
    20,   # qol: spore-crash-fix (client_only)
    32,   # cell: cell-stage-plus (gameplay)
    34,   # creature: davos-creature-overhaul (nests=32, pack=20)
    39,   # tribe: challenging-tribal-stage (tribe=32)
    40,   # civ: civ-insanity (cities=16)
    41,   # space: rattlerspore (spices=64)
    44,   # space: unlimited-colonies-on-planet (colonies=64)
    47,   # ga: project-worldcrafter (gaprops=4096)
    48,   # ga: spore-adventure-checkpoints (gameplay)
    50,   # ga: spore-adventure-text-limit-break (gatext=4096)
    51,   # overhaul: expanded-vanilla-party (cities/colonies/nests/pack/tribe)
    81,   # graphics_ui: reshade-d3d9-wrapper (client_only, CoreLibs/d3d9.dll)
    101,  # discord_community: sporeeat-spainter (nests=32, pradius=800, gaprops=4096)
    102,  # discord_community: ribosome (client_only, ribosome/plugins/graphics.dll)
    103,  # discord_community: spore-molecular-stage (gameplay)
}


def parse_catalog_from_cpp(root):
    """Parse all 103 ModProfile entries directly from compathub_catalog.h and compathub_entries_{a,b,c}.cpp."""
    cat_h_path = os.path.join(root, 'mods', 'compathub', 'compathub_catalog.h')
    cat_h = open(cat_h_path, encoding='utf-8').read()

    shim_vals = {'SHIM_NONE': 0}
    for m in re.finditer(r'\b(SHIM_[A-Z0-9_]+)\s*=\s*1u\s*<<\s*(\d+)', cat_h):
        shim_vals[m.group(1)] = 1 << int(m.group(2))
    if len(shim_vals) - 1 != 19:
        raise RuntimeError(f'Expected 19 SHIM_* bits in compathub_catalog.h, parsed {len(shim_vals) - 1}')
    if 'SHIM_NO_JOKER' not in shim_vals:
        raise RuntimeError('Missing SHIM_NO_JOKER in compathub_catalog.h')

    profiles = []
    entry_re = re.compile(
        r'\{\s*(\d+)u,\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]+)",\s*(CAT_[A-Z0-9_]+),\s*'
        r'(kTier[A-Za-z]+),\s*([^,]+),\s*([^,]+),\s*kPat_(\d+),\s*[^,]+,\s*'
        r'(kLim_\d+|nullptr),\s*[^,]+,\s*"([^"]+)"\s*\}',
        re.S,
    )

    for fn in ('compathub_entries_a.cpp', 'compathub_entries_b.cpp', 'compathub_entries_c.cpp'):
        src = open(os.path.join(root, 'mods', 'compathub', fn), encoding='utf-8').read()
        pats = {
            int(m.group(1)): re.findall(r'"([^"]+)"', m.group(2))
            for m in re.finditer(r'kPat_(\d+)\[\]\s*=\s*\{([^}]+)\}', src)
        }
        lims = {
            int(m.group(1)): [
                (k, int(v))
                for k, v in re.findall(r'\{(SC_LIMIT_[A-Z0-9_]+),\s*(\d+)u?\}', m.group(2))
            ]
            for m in re.finditer(r'kLim_(\d+)\[\]\s*=\s*\{(.*?)\};', src, re.S)
        }
        body = src.split('kEntries[', 1)[1].split('static_assert', 1)[0]
        for m in entry_re.finditer(body):
            idx = int(m.group(1))
            slug = m.group(2)
            display_name = m.group(3)
            author = m.group(4)
            cat_enum = m.group(5)
            tier_enum = m.group(6)
            shim_expr = m.group(8)
            pat_id = int(m.group(9))
            lim_ref = m.group(10)

            shim_tokens = re.findall(r'SHIM_[A-Z0-9_]+', shim_expr)
            shim_mask = 0
            for tok in shim_tokens:
                if tok not in shim_vals:
                    raise RuntimeError(f'Unknown shim token {tok!r} in mod #{idx} ({slug})')
                shim_mask |= shim_vals[tok]

            raw_limits = lims.get(int(lim_ref.split('_')[1]), []) if lim_ref.startswith('kLim_') else []
            expected_limits = dict(VANILLA_LIMITS)
            profile_limits = {}
            for lkind, lval in raw_limits:
                lkey = LIMIT_KIND_TO_KEY[lkind]
                profile_limits[lkey] = lval
                expected_limits[lkey] = max(VANILLA_LIMITS[lkey], lval)

            profiles.append({
                'index': idx,
                'slug': slug,
                'display_name': display_name,
                'author': author,
                'category': CATEGORY_NAMES[cat_enum],
                'tier': TIER_NAMES[tier_enum],
                'shim_flags': shim_mask,
                'shim_hex': f'0x{shim_mask:X}',
                'shim_names': shim_tokens,
                'patterns': pats[pat_id],
                'profile_limits': profile_limits,
                'expected_limits': expected_limits,
            })

    profiles.sort(key=lambda p: p['index'])
    if len(profiles) != 103:
        raise RuntimeError(f'Expected exactly 103 ModProfile entries, parsed {len(profiles)}')
    if [p['index'] for p in profiles] != list(range(1, 104)):
        raise RuntimeError('Parsed ModProfile indices are not contiguous 1..103')
    if len({p['slug'] for p in profiles}) != 103:
        raise RuntimeError('Duplicate slugs found in parsed catalog')
    no_joker_indices = [p['index'] for p in profiles if (p['shim_flags'] & shim_vals['SHIM_NO_JOKER']) != 0]
    if no_joker_indices != [89]:
        raise RuntimeError(f'Expected SHIM_NO_JOKER only on #89, got {no_joker_indices}')
    return profiles


def plan_synthetic_artifact(profile):
    """Build a realistic synthetic file path matching ONLY this mod's primary/path-context pattern."""
    idx = profile['index']
    pat0 = profile['patterns'][0]
    if idx == 102:
        # Path-scoped ribosome/plugins/graphics.dll
        return {
            'kind': 'dll',
            'rel_dir': os.path.join('SporebinEP1', 'ribosome', 'plugins'),
            'filename': 'graphics.dll',
            'logical_item': 'ribosome/plugins/graphics.dll',
        }
    if idx == 101:
        # ModAPI mLibs/*.package DBPF path context
        return {
            'kind': 'package',
            'rel_dir': os.path.join('SporebinEP1', 'mLibs'),
            'filename': 'SporeEat_Water.package',
            'logical_item': 'mLibs/SporeEat_Water.package',
        }
    if pat0.endswith('.dll'):
        rel_dir = (
            os.path.join('SporebinEP1', 'CoreLibs')
            if idx in CORELIBS_INDICES
            else os.path.join('SporebinEP1', 'mLibs')
        )
        return {
            'kind': 'dll',
            'rel_dir': rel_dir,
            'filename': pat0,
            'logical_item': pat0,
        }
    if idx in DLL_MOD_INDICES:
        rel_dir = (
            os.path.join('SporebinEP1', 'CoreLibs')
            if idx in CORELIBS_INDICES
            else os.path.join('SporebinEP1', 'mLibs')
        )
        fname = pat0 + '.dll'
        return {
            'kind': 'dll',
            'rel_dir': rel_dir,
            'filename': fname,
            'logical_item': fname,
        }
    fname = pat0 + '.package'
    return {
        'kind': 'package',
        'rel_dir': 'DataEP1',
        'filename': fname,
        'logical_item': f'DataEP1/{fname}',
    }


def build_dbpf_package(dst_path, entries):
    """Write a minimal valid DBPF 3.0 .package with uncompressed (type, group, inst, bytes) entries."""
    body = bytearray(96)
    offs = []
    for _t, _g, _i, data in entries:
        offs.append(len(body))
        body += data
    index = bytearray(struct.pack('<II', 4, 0))
    for (t, g, i, data), o in zip(entries, offs):
        index += struct.pack('<IIIIIIHH', t, g, i, o, len(data) | 0x80000000, len(data), 0, 1)
    index_off = len(body)
    body += index
    hdr = bytearray(96)
    struct.pack_into('<4sII', hdr, 0, b'DBPF', 3, 0)
    struct.pack_into('<I', hdr, 0x24, len(entries))
    struct.pack_into('<I', hdr, 0x2C, len(index))
    struct.pack_into('<I', hdr, 0x3C, 3)
    struct.pack_into('<I', hdr, 0x40, index_off)
    body[:96] = hdr
    with open(dst_path, 'wb') as f:
        f.write(body)


def pack_prop_list(items):
    """Encode a minimal valid Spore PropertyList payload for DBPF hashing."""
    items = sorted(items, key=lambda kv: kv[0])
    out = bytearray(struct.pack('>I', len(items)))
    for _, raw in items:
        out += raw
    return bytes(out)


def write_synthetic_artifact(game_dir, artifact, mod_index):
    """Create the synthetic DBPF .package or .dll file on disk and return its absolute path."""
    full_dir = os.path.join(game_dir, artifact['rel_dir'])
    os.makedirs(full_dir, exist_ok=True)
    full_path = os.path.join(full_dir, artifact['filename'])
    if artifact['kind'] == 'package':
        prop = pack_prop_list([
            (0x55550000 + mod_index, struct.pack('>IHHI', 0x55550000 + mod_index, 0x0A, 0x0000, mod_index)),
        ])
        build_dbpf_package(full_path, [(0x00B1B104, 0x40626000, 0x7F300000 + mod_index, prop)])
    else:
        # Minimal MZ stub marker; CompatHub directory scanner only enumerates filenames via FindFirstFileW.
        stub = bytearray(64)
        stub[0:2] = b'MZ'
        with open(full_path, 'wb') as f:
            f.write(stub)
    return full_path


def parse_compathub_diag(diag_text):
    """Extract structured CompatHub state from `coop.mods diag` output."""
    line = ''
    for ln in (diag_text or '').splitlines():
        if '[sporecoop.compathub]' in ln:
            line = ln.strip()
            break
    if not line:
        return None

    m_head = re.search(
        r'catalog=(\d+)\s+matched=(\d+)\s+shims=0x([0-9a-fA-F]+)\s+enabled=(\d+)\s+yielded=(\d+)',
        line,
    )
    m_lim = re.search(
        r'limits=cities:(\d+),colonies:(\d+),nests:(\d+),pack:(\d+),tribe:(\d+),'
        r'gaprops:(\d+),gatext:(\d+),pradius:(\d+),spices:(\d+)',
        line,
    )
    if not m_head or not m_lim:
        return None

    limits = {k: int(m_lim.group(i + 1)) for i, k in enumerate(LIMIT_KEYS)}
    m_mods = re.search(r'(?:^|\s)mods=([^\s]+)', line)
    m_slugs = re.search(r'(?:^|\s)slugs=([^\s]+)', line)
    m_ymap = re.search(r'(?:^|\s)yield_map=([^\s]+)', line)
    m_yshims = re.search(r'(?:^|\s)yshims=0x([0-9a-fA-F]+)', line)

    return {
        'raw': line,
        'catalog': int(m_head.group(1)),
        'matched': int(m_head.group(2)),
        'shims': int(m_head.group(3), 16),
        'shims_hex': f'0x{int(m_head.group(3), 16):X}',
        'enabled': int(m_head.group(4)),
        'yielded': int(m_head.group(5)),
        'yshims': int(m_yshims.group(1), 16) if m_yshims else 0,
        'limits': limits,
        'mods': [s for s in m_mods.group(1).split(',') if s] if m_mods else [],
        'slugs': [s for s in m_slugs.group(1).split(',') if s] if m_slugs else [],
        'yield_map': m_ymap.group(1) if m_ymap else '',
    }


def ensure_compathub_enabled_in_ini(ini_path):
    """Remove only sporecoop.compathub from [mods] disabled/opt.enabled=0 in coop.ini before boot."""
    if not os.path.isfile(ini_path):
        return None
    orig_bytes = open(ini_path, 'rb').read()
    # Support UTF-16 LE/BE (with BOM) or UTF-8 INI files cleanly.
    enc = 'utf-8'
    if orig_bytes.startswith(b'\xff\xfe') or orig_bytes.startswith(b'\xfe\xff'):
        enc = 'utf-16'
    text = orig_bytes.decode(enc, 'replace')
    nl = '\r\n' if '\r\n' in text else '\n'
    out_lines = []
    in_mods = False
    in_ch_opts = False
    kept_disabled_indexed = []
    for ln in text.splitlines():
        s = ln.strip()
        if s.startswith('[') and s.endswith(']'):
            if in_mods and kept_disabled_indexed:
                out_lines.append(f'disabled_count={len(kept_disabled_indexed)}')
                for idx_d, val_d in enumerate(kept_disabled_indexed):
                    out_lines.append(f'disabled_{idx_d}={val_d}')
                kept_disabled_indexed = []
            sec = s[1:-1].strip().lower()
            in_mods = sec == 'mods'
            in_ch_opts = sec in (f'mod.{COMPATHUB_ID}', f'mod_options.{COMPATHUB_ID}')
            out_lines.append(ln)
            continue
        if in_mods and re.match(r'^disabled\s*=', s, re.I):
            val = ln.split('=', 1)[1]
            kept = [tok.strip() for tok in val.split(',') if tok.strip() and tok.strip().lower() != COMPATHUB_ID]
            out_lines.append('disabled=' + ','.join(kept))
            continue
        if in_mods and re.match(r'^disabled_count\s*=', s, re.I):
            continue
        if in_mods and re.match(r'^disabled_\d+\s*=', s, re.I):
            val = ln.split('=', 1)[1].strip()
            if val and val.lower() != COMPATHUB_ID:
                kept_disabled_indexed.append(val)
            continue
        if (in_mods or in_ch_opts) and re.match(r'^(opt\.)?enabled\s*=\s*0\b', s, re.I):
            out_lines.append(ln.split('=', 1)[0] + '=1')
            continue
        out_lines.append(ln)
    if in_mods and kept_disabled_indexed:
        out_lines.append(f'disabled_count={len(kept_disabled_indexed)}')
        for idx_d, val_d in enumerate(kept_disabled_indexed):
            out_lines.append(f'disabled_{idx_d}={val_d}')
    new_text = nl.join(out_lines) + (nl if text.endswith(('\n', '\r')) else '')
    with open(ini_path, 'wb') as f:
        f.write(new_text.encode(enc))
    return orig_bytes


def find_compathub_artifacts(root):
    dll = os.path.join(root, 'build', 'coop_mods', COMPATHUB_ID, 'compathub.dll')
    manifest = os.path.join(root, 'build', 'coop_mods', COMPATHUB_ID, 'mod.json')
    if not os.path.isfile(dll):
        raise FileNotFoundError(f'Missing built CompatHub DLL: {dll}')
    if not os.path.isfile(manifest):
        raise FileNotFoundError(f'Missing CompatHub mod.json: {manifest}')
    return dll, manifest


def audit_sporekit_log(log_path, start_offset):
    """Audit sporekit log written during this run for errors, hooks failures, and crashes."""
    if not os.path.isfile(log_path):
        return {
            'log_path': log_path,
            'exists': False,
            'bytes_audited': 0,
            'mh_error_count': 0,
            'err_count': 0,
            'crash_count': 0,
            'status_lines': 0,
            'error_samples': [],
        }
    data = open(log_path, 'rb').read()
    chunk = data[start_offset:] if len(data) >= start_offset else data
    text = chunk.decode('utf-8', 'replace')
    lines = text.splitlines()

    mh_errors = []
    err_lines = []
    crash_lines = []
    status_lines = 0
    crash_re = re.compile(
        r'(EXCEPTION_[A-Z0-9_]+|fault inside|unhandled exception|minidump|fatal crash|\bVEH\s+fault\b|\bSEH\s+fault\b)',
        re.I,
    )

    for ln in lines:
        if 'compathub status:' in ln:
            status_lines += 1
        if 'MH_ERROR' in ln:
            mh_errors.append(ln[:220])
        if '[ERR]' in ln:
            err_lines.append(ln[:220])
        if crash_re.search(ln):
            crash_lines.append(ln[:220])

    return {
        'log_path': log_path,
        'exists': True,
        'bytes_audited': len(chunk),
        'mh_error_count': len(mh_errors),
        'err_count': len(err_lines),
        'crash_count': len(crash_lines),
        'status_lines': status_lines,
        'error_samples': (mh_errors[:10] + err_lines[:10] + crash_lines[:10]),
    }


def write_markdown_report(md_path, report):
    """Write human-readable Markdown verification report with all 103 per-mod rows (no em dashes)."""
    os.makedirs(os.path.dirname(os.path.abspath(md_path)), exist_ok=True)
    lines = [
        '# CompatHub Live Isolated 103/103 Wine Verification Report',
        '',
        f"- **Timestamp (UTC)**: {report['timestamp_utc']}",
        f"- **Git HEAD**: `{report['git_head']}`",
        f"- **Lab Lane**: lane {report['lane']} (`{report['game_dir']}`, instance {report['instance']})",
        f"- **Catalog Parsed**: {report['catalog_count']}/103",
        f"- **Vanilla Baseline**: {'PASS' if report['baseline']['passed'] else 'FAIL'} "
        f"(matched={report['baseline'].get('matched')}, yielded={report['baseline'].get('yielded')}, "
        f"shims={report['baseline'].get('shims_hex')})",
        f"- **Isolated Mod Checks**: **{report['passed']}/{report['catalog_count']} passed**, "
        f"**{report['failed']} failed**",
        f"- **Auto-Yield + Un-Yield Checks**: **{report['auto_yield_passed']}/{report['auto_yield_total']} passed**",
        f"- **Live Faults (`exc`)**: {report['live_faults']}",
        f"- **Log Audit (`{os.path.basename(report['log_audit']['log_path'])}`)**: "
        f"MH_ERROR={report['log_audit']['mh_error_count']}, "
        f"[ERR]={report['log_audit']['err_count']}, "
        f"crashes={report['log_audit']['crash_count']}, "
        f"compathub_status_lines={report['log_audit']['status_lines']}",
        f"- **Duration**: {report['duration_sec']:.2f} s",
        f"- **Overall Verdict**: **{'PASS' if report['overall_pass'] else 'FAIL'}**",
        '',
    ]

    if report['failures']:
        lines.append('## Failures')
        lines.append('')
        for f in report['failures']:
            lines.append(f"- {f}")
        lines.append('')

    lines.extend([
        '## Full 103/103 Per-Mod Live Wine Verification Table',
        '',
        '| # | Slug | Category | Tier | Synthetic Artifact | Live Matched | Shims (Exp / Got) | Elevated Limits | Auto-Yield | Teardown | Result |',
        '|---:|---|---|---|---|---:|---|---|---|---|---|',
    ])

    for r in report['mods']:
        elev = ', '.join(f'{k}:{v}' for k, v in r['profile_limits'].items()) if r['profile_limits'] else 'vanilla'
        ay = 'n/a'
        if r['auto_yield_tested']:
            ay = 'PASS' if r['auto_yield_passed'] else 'FAIL'
        td = 'PASS' if r['teardown_passed'] else 'FAIL'
        res = 'PASS' if r['passed'] else 'FAIL'
        got_shims = r.get('got_shims_hex', '?')
        lines.append(
            f"| {r['index']} | `{r['slug']}` | {r['category']} | {r['tier']} | "
            f"`{r['artifact_rel_path']}` | {r.get('got_matched', '?')} | "
            f"`{r['expected_shims_hex']}` / `{got_shims}` | {elev} | {ay} | {td} | **{res}** |"
        )

    lines.append('')
    with open(md_path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines))


def main():
    ap = argparse.ArgumentParser(description='Live isolated 103/103 Wine verification for SporeCoop CompatHub')
    ap.add_argument('--lane', type=int, default=int(os.environ.get('SPORE_LANE', '3')),
                    help='Lab lane number (default: 3)')
    ap.add_argument('--no-restart', action='store_true',
                    help='Reuse an already-running host game instance on the lane')
    ap.add_argument('--report-json', default='',
                    help='Path to write full JSON report')
    ap.add_argument('--report-md', default='',
                    help='Path to write full Markdown report')
    args = ap.parse_args()

    if args.lane < 2:
        print('ERROR: Refusing to run on lane 1 (real user install). Use a dedicated lab lane (e.g. --lane 3).',
              file=sys.stderr)
        return 2

    os.environ['SPORE_LANE'] = str(args.lane)
    tmp_dir = os.path.join(ROOT, 'build', 'tmp')
    os.makedirs(tmp_dir, exist_ok=True)
    os.environ['TMPDIR'] = tmp_dir

    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    sys.path.insert(0, HERE)

    import harness  # noqa: E402
    import lane  # noqa: E402
    import twoinst  # noqa: E402
    from sporectl import Console  # noqa: E402

    assert lane.LANE == args.lane, f'Expected lane {args.lane}, got {lane.LANE}'

    t0 = time.time()
    profiles = parse_catalog_from_cpp(ROOT)
    assert len(profiles) == 103
    print(f'[103-verify] Parsed {len(profiles)}/103 ModProfile entries from C++ sources.', flush=True)

    game_dir = lane.game_dir()
    bin_dir = os.path.join(game_dir, 'SporebinEP1')
    mods_root = os.path.join(bin_dir, 'mods', 'coop_mods')
    compathub_dst = os.path.join(mods_root, COMPATHUB_ID)
    coop_ini_path = os.path.join(bin_dir, 'mods', 'coop.ini')
    log_path = lane.game_log(lane.HOST)

    tracked_dirs = [
        os.path.join(bin_dir, 'mLibs'),
        os.path.join(bin_dir, 'CoreLibs'),
        os.path.join(bin_dir, 'ribosome'),
    ]
    preexisting_dirs = {d: os.path.isdir(d) for d in tracked_dirs}
    mods_root_existed = os.path.isdir(mods_root)
    backup_mods_root = None
    orig_coop_ini = open(coop_ini_path, 'rb').read() if os.path.isfile(coop_ini_path) else None
    created_files = set()
    con = None
    live_faults = -1
    log_start_offset = 0

    try:
        import subprocess
        git_head = subprocess.run(
            ['git', 'rev-parse', '--short', 'HEAD'],
            cwd=ROOT, capture_output=True, text=True, check=False,
        ).stdout.strip() or 'unknown'
    except OSError:
        git_head = 'unknown'

    report = {
        'timestamp_utc': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
        'git_head': git_head,
        'lane': lane.LANE,
        'instance': lane.HOST,
        'game_dir': game_dir,
        'catalog_count': len(profiles),
        'baseline': {'passed': False},
        'passed': 0,
        'failed': 0,
        'auto_yield_total': 0,
        'auto_yield_passed': 0,
        'live_faults': -1,
        'log_audit': {},
        'duration_sec': 0.0,
        'overall_pass': False,
        'failures': [],
        'mods': [],
    }

    backup_complete = False
    try:
        if mods_root_existed:
            backup_mods_root = mods_root + '.lab103_bak'
            if os.path.exists(backup_mods_root):
                shutil.rmtree(backup_mods_root)
            shutil.copytree(mods_root, backup_mods_root)
            backup_complete = True

        if not args.no_restart:
            print(f'[103-verify] Preparing clean lane {lane.LANE} (host instance {lane.HOST})...', flush=True)
            lane.sh('kill')
            twoinst.lane_down()
            lane.sh('deploy')
            lane.sh('fixture', 'restore', 'creature', lane.HOST_PROFILE)
            shutil.rmtree(mods_root, ignore_errors=True)
            os.makedirs(mods_root, exist_ok=True)
            ensure_compathub_enabled_in_ini(coop_ini_path)
            if os.path.isfile(log_path):
                try:
                    os.remove(log_path)
                except OSError:
                    pass
            log_start_offset = 0
        else:
            os.makedirs(mods_root, exist_ok=True)
            ensure_compathub_enabled_in_ini(coop_ini_path)
            if os.path.isfile(log_path):
                try:
                    os.remove(log_path)
                except OSError:
                    pass
            log_start_offset = 0

        # Deploy sporecoop.compathub into lane 3.
        dll_src, json_src = find_compathub_artifacts(ROOT)
        os.makedirs(compathub_dst, exist_ok=True)
        shutil.copy2(dll_src, os.path.join(compathub_dst, 'compathub.dll'))
        shutil.copy2(json_src, os.path.join(compathub_dst, 'mod.json'))
        print(f'[103-verify] Deployed {COMPATHUB_ID} into {compathub_dst}', flush=True)

        if not args.no_restart:
            lane.run_host()
            if not twoinst.wait_up(lane.HOST, t=120):
                raise RuntimeError(f'Host instance {lane.HOST} on lane {lane.LANE} did not start within 120s')

        con = Console(lane.HOST)
        ok_menu = harness.wait_until(
            lambda: 'GalaxyGameEntry' in harness.mode(con),
            180,
            step=1.0,
            what='GalaxyGameEntry',
        )
        if not ok_menu:
            raise RuntimeError(f'Game did not reach GalaxyGameEntry (mode={harness.mode(con)!r})')
        con.call('wait.frames 120 30000')

        # Ensure CompatHub is enabled & loaded.
        con.call('coop.mods rescan')
        con.call('wait.frames 10 10000')
        mod_list = harness.out(con, 'coop.mods list')
        if any(COMPATHUB_ID in ln and '[Disabled]' in ln for ln in mod_list.splitlines()):
            con.call(f'coop.mods enable {COMPATHUB_ID}')
            con.call('coop.mods rescan')
            con.call('wait.frames 15 10000')
        con.call('coop.mods sim_native clear')

        def rescan_and_read():
            con.call('coop.mods rescan')
            con.call('cheat compathub rescan')
            con.call('wait.frames 2 5000')
            con.call('cheat compathub status')
            con.call('wait.frames 1 5000')
            return parse_compathub_diag(harness.out(con, 'coop.mods diag'))

        # ---- Baseline check (GOG 2024 includes official BP1 Creepy & Cute DLC in bp1content/) ----
        has_builtin_bp1 = os.path.isfile(os.path.join(game_dir, 'bp1content', 'BoosterPack_01.package'))
        base_mods = ['creepy-and-cute'] if has_builtin_bp1 else []
        base_count = len(base_mods)
        base_shims = 0x6 if has_builtin_bp1 else 0x0

        base = rescan_and_read()
        base_errs = []
        if base is None:
            base_errs.append('missing [sporecoop.compathub] line in coop.mods diag')
        else:
            if base['catalog'] != 103:
                base_errs.append(f"catalog={base['catalog']} != 103")
            if base['enabled'] != 1:
                base_errs.append(f"enabled={base['enabled']} != 1")
            if base['matched'] != base_count or base['mods'] != base_mods:
                base_errs.append(f"matched={base['matched']} mods={base['mods']} != expected {base_mods}")
            if base['yielded'] != 0:
                base_errs.append(f"yielded={base['yielded']} != 0")
            if base['shims'] != base_shims:
                base_errs.append(f"shims={base['shims_hex']} != 0x{base_shims:x}")
            if base['limits'] != VANILLA_LIMITS:
                base_errs.append(f"limits={base['limits']} != vanilla {VANILLA_LIMITS}")

        report['baseline'] = {
            'passed': not base_errs,
            'errors': base_errs,
            'builtin_bp1': has_builtin_bp1,
            **(base or {}),
        }
        harness.check_line(
            not base_errs,
            f"baseline: catalog=103 matched={base_count}/103 mods={base_mods} yielded=0 shims=0x{base_shims:x} limits=vanilla ({base_errs or 'OK'})",
        )
        if base_errs:
            report['failures'].append(f'Baseline failed: {base_errs}')
            raise RuntimeError(f'Baseline verification failed: {base_errs}')

        # ---- Loop through ALL 103 mods one by one in strict isolation ----
        for prof in profiles:
            idx = prof['index']
            slug = prof['slug']
            artifact = plan_synthetic_artifact(prof)
            rel_path = os.path.join(artifact['rel_dir'], artifact['filename'])
            full_path = None
            mod_errors = []
            ay_tested = idx in AUTO_YIELD_INDICES
            ay_passed = False
            ay_errors = []
            teardown_passed = False
            teardown_errors = []
            got = None
            t_mod = time.time()

            try:
                full_path = write_synthetic_artifact(game_dir, artifact, idx)
                created_files.add(full_path)

                expected_mods_set = set(base_mods) | {slug}
                expected_count = len(expected_mods_set)
                expected_shims = prof['shim_flags'] | base_shims

                got = rescan_and_read()
                if got is None or got['matched'] != expected_count:
                    # Allow one short settle retry in case Wine FS timestamp lagged by a frame.
                    con.call('wait.frames 4 5000')
                    got = rescan_and_read()

                if got is None:
                    mod_errors.append('missing [sporecoop.compathub] diag output')
                else:
                    if got['catalog'] != 103:
                        mod_errors.append(f"catalog={got['catalog']} != 103")
                    if got['matched'] != expected_count:
                        mod_errors.append(f"matched={got['matched']} != {expected_count} (mods={got['mods']})")
                    if got['yielded'] != 0:
                        mod_errors.append(f"yielded={got['yielded']} != 0")
                    if set(got['mods']) != expected_mods_set:
                        mod_errors.append(f"mods={got['mods']} != {sorted(expected_mods_set)}")
                    expected_gp_slugs = [slug] if prof['tier'] == 'gameplay' else []
                    if got['slugs'] != expected_gp_slugs:
                        mod_errors.append(f"gameplay slugs={got['slugs']} != {expected_gp_slugs}")
                    if got['shims'] != expected_shims:
                        mod_errors.append(f"shims={got['shims_hex']} != 0x{expected_shims:x}")
                    for k in LIMIT_KEYS:
                        if got['limits'][k] != prof['expected_limits'][k]:
                            mod_errors.append(
                                f"limit {k}={got['limits'][k]} != expected {prof['expected_limits'][k]}"
                            )

                # Live automatic hot-yield + un-yield check on representative profiles
                if ay_tested and not mod_errors:
                    report['auto_yield_total'] += 1
                    sim_id = f'nat.mod{idx}'
                    sim_name = f'NativeMod{idx}'
                    claim = f'compathub.yield.{slug}'
                    y_exp_count = 0 if slug == 'creepy-and-cute' else base_count
                    y_exp_shims = 0 if slug == 'creepy-and-cute' else base_shims
                    reg_out = harness.out(con, f'coop.mods sim_native register {sim_id} {sim_name} {claim}')
                    if 'rc=0' not in reg_out:
                        ay_errors.append(f'sim_native register failed: {reg_out.strip()!r}')
                    else:
                        # Wait for CompatHub's live 0.5s automatic hot-yield tick watcher (no manual rescan!).
                        def yielded_pred():
                            st = parse_compathub_diag(harness.out(con, 'coop.mods diag'))
                            return st if (st and st['yielded'] == 1 and st['matched'] == y_exp_count) else None

                        y_st = harness.wait_until(yielded_pred, 8.0, step=0.15)
                        if y_st is None:
                            cur = parse_compathub_diag(harness.out(con, 'coop.mods diag'))
                            ay_errors.append(f'auto-yield did not trigger within 8s (last={cur})')
                        else:
                            if y_st['shims'] != y_exp_shims:
                                ay_errors.append(f"auto-yield shims={y_st['shims_hex']} != 0x{y_exp_shims:x}")
                            if y_st['limits'] != VANILLA_LIMITS:
                                ay_errors.append(f"auto-yield limits={y_st['limits']} != vanilla {VANILLA_LIMITS}")
                            expected_ym = f'{slug}->{sim_id}(claim:{claim})'
                            if expected_ym not in y_st['yield_map']:
                                ay_errors.append(
                                    f"auto-yield yield_map={y_st['yield_map']!r} missing {expected_ym!r}"
                                )

                        unreg_out = harness.out(con, f'coop.mods sim_native unregister {sim_id}')
                        if 'rc=0' not in unreg_out:
                            ay_errors.append(f'sim_native unregister failed: {unreg_out.strip()!r}')
                        else:
                            # Wait for CompatHub's live automatic un-yield tick watcher (no manual rescan!).
                            def unyielded_pred():
                                st = parse_compathub_diag(harness.out(con, 'coop.mods diag'))
                                return st if (st and st['yielded'] == 0 and st['matched'] == expected_count) else None

                            u_st = harness.wait_until(unyielded_pred, 8.0, step=0.15)
                            if u_st is None:
                                cur = parse_compathub_diag(harness.out(con, 'coop.mods diag'))
                                ay_errors.append(f'auto-unyield did not restore within 8s (last={cur})')
                            else:
                                if set(u_st['mods']) != expected_mods_set:
                                    ay_errors.append(f"un-yield mods={u_st['mods']} != {sorted(expected_mods_set)}")
                                if u_st['shims'] != expected_shims:
                                    ay_errors.append(f"un-yield shims={u_st['shims_hex']} != 0x{expected_shims:x}")
                                if u_st['limits'] != prof['expected_limits']:
                                    ay_errors.append(
                                        f"un-yield limits={u_st['limits']} != {prof['expected_limits']}"
                                    )

                    ay_passed = not ay_errors
                    if ay_passed:
                        report['auto_yield_passed'] += 1
                    else:
                        mod_errors.extend([f'auto-yield: {e}' for e in ay_errors])
                elif ay_tested:
                    report['auto_yield_total'] += 1
                    ay_errors.append('skipped due to primary detection failure')
            finally:
                # Delete mod #i's synthetic artifact and verify clean baseline teardown!
                if full_path and os.path.exists(full_path):
                    os.remove(full_path)
                    created_files.discard(full_path)
                if ay_tested:
                    con.call('coop.mods sim_native clear')
                td = rescan_and_read()
                if td is None:
                    teardown_errors.append('missing [sporecoop.compathub] diag on teardown')
                else:
                    if td['matched'] != base_count or td['mods'] != base_mods:
                        teardown_errors.append(f"teardown matched={td['matched']} mods={td['mods']} != expected {base_mods}")
                    if td['yielded'] != 0:
                        teardown_errors.append(f"teardown yielded={td['yielded']} != 0")
                    if td['shims'] != base_shims:
                        teardown_errors.append(f"teardown shims={td['shims_hex']} != 0x{base_shims:x}")
                    if td['limits'] != VANILLA_LIMITS:
                        teardown_errors.append(f"teardown limits={td['limits']} != vanilla {VANILLA_LIMITS}")
                teardown_passed = not teardown_errors
                if teardown_errors:
                    mod_errors.extend(teardown_errors)

            mod_passed = not mod_errors
            if mod_passed:
                report['passed'] += 1
            else:
                report['failed'] += 1
                report['failures'].append(f"#{idx} {slug} ({rel_path}): {'; '.join(mod_errors)}")

            mod_rec = {
                'index': idx,
                'slug': slug,
                'display_name': prof['display_name'],
                'category': prof['category'],
                'tier': prof['tier'],
                'artifact_kind': artifact['kind'],
                'artifact_rel_path': rel_path,
                'expected_shims_hex': f'0x{expected_shims:X}',
                'got_shims_hex': got['shims_hex'] if got else None,
                'got_matched': got['matched'] if got else None,
                'got_mods': got['mods'] if got else None,
                'got_slugs': got['slugs'] if got else None,
                'profile_limits': prof['profile_limits'],
                'expected_limits': prof['expected_limits'],
                'got_limits': got['limits'] if got else None,
                'auto_yield_tested': ay_tested,
                'auto_yield_passed': ay_passed,
                'auto_yield_errors': ay_errors,
                'teardown_passed': teardown_passed,
                'teardown_errors': teardown_errors,
                'passed': mod_passed,
                'errors': mod_errors,
                'elapsed_sec': round(time.time() - t_mod, 3),
            }
            report['mods'].append(mod_rec)

            tag = 'AY+TD' if ay_tested else 'TD'
            harness.check_line(
                mod_passed,
                f"#{idx:03d} {slug:35s} shims={prof['shim_hex']:7s} [{tag}] "
                f"({rel_path})" + ('' if mod_passed else f" -> {mod_errors}"),
            )

        # ---- Check live faults before shutdown ----
        live_faults = harness.faults(con)
        report['live_faults'] = live_faults
        harness.check_line(live_faults == 0, f'live Wine faults (exc): {live_faults}')
        if live_faults != 0:
            report['failures'].append(f'live Wine faults == {live_faults} (expected 0)')

    finally:
        # Clean teardown: disable CompatHub, stop Wine game, remove every temporary file/dir, restore coop.ini.
        if con is not None:
            try:
                con.call('coop.mods sim_native clear')
                con.call(f'coop.mods disable {COMPATHUB_ID}')
                con.call('wait.frames 10 5000')
            except Exception:
                pass
        if not args.no_restart:
            try:
                lane.sh('kill')
                twoinst.lane_down()
            except Exception:
                pass

        try:
            for p in list(created_files):
                if os.path.exists(p):
                    try:
                        os.remove(p)
                    except OSError:
                        pass

            for d in tracked_dirs:
                if not preexisting_dirs.get(d, False) and os.path.isdir(d):
                    shutil.rmtree(d, ignore_errors=True)

            if os.path.isdir(compathub_dst):
                shutil.rmtree(compathub_dst, ignore_errors=True)

            if backup_complete and backup_mods_root and os.path.isdir(backup_mods_root):
                shutil.rmtree(mods_root, ignore_errors=True)
                shutil.move(backup_mods_root, mods_root)
            elif backup_mods_root and os.path.isdir(backup_mods_root):
                shutil.rmtree(backup_mods_root, ignore_errors=True)
            elif not mods_root_existed and os.path.isdir(mods_root):
                shutil.rmtree(mods_root, ignore_errors=True)
        finally:
            if orig_coop_ini is not None:
                with open(coop_ini_path, 'wb') as f:
                    f.write(orig_coop_ini)
            elif os.path.exists(coop_ini_path):
                try:
                    os.remove(coop_ini_path)
                except OSError:
                    pass

    # Audit sporekit.<inst>.log after full shutdown so unload logs are audited too.
    log_audit = audit_sporekit_log(log_path, log_start_offset)
    report['log_audit'] = log_audit
    log_ok = (
        log_audit['exists']
        and log_audit['mh_error_count'] == 0
        and log_audit['err_count'] == 0
        and log_audit['crash_count'] == 0
        and log_audit['status_lines'] >= 103
    )
    harness.check_line(
        log_ok,
        f"sporekit log audit ({os.path.basename(log_path)}): "
        f"MH_ERROR={log_audit['mh_error_count']} [ERR]={log_audit['err_count']} "
        f"crashes={log_audit['crash_count']} status_lines={log_audit['status_lines']}",
    )
    if not log_ok:
        report['failures'].append(f"sporekit log audit failed: {log_audit}")

    report['duration_sec'] = round(time.time() - t0, 2)
    report['overall_pass'] = (
        report['baseline'].get('passed', False)
        and report['passed'] == 103
        and report['failed'] == 0
        and report['auto_yield_passed'] == report['auto_yield_total']
        and report['auto_yield_total'] >= 10
        and report['live_faults'] == 0
        and log_ok
    )

    if args.report_json:
        os.makedirs(os.path.dirname(os.path.abspath(args.report_json)), exist_ok=True)
        with open(args.report_json, 'w', encoding='utf-8') as f:
            json.dump(report, f, indent=2)
        print(f'[103-verify] Wrote JSON report: {args.report_json}', flush=True)

    if args.report_md:
        write_markdown_report(args.report_md, report)
        print(f'[103-verify] Wrote Markdown report: {args.report_md}', flush=True)

    print(
        f"[103-verify] SUMMARY: passed={report['passed']}/103 failed={report['failed']} "
        f"auto_yield={report['auto_yield_passed']}/{report['auto_yield_total']} "
        f"faults={report['live_faults']} duration={report['duration_sec']:.2f}s",
        flush=True,
    )
    return harness.result_line(report['overall_pass'])


if __name__ == '__main__':
    sys.exit(main())
