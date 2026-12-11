#!/usr/bin/env python3
"""Paired-Log Post-Mortem Auditor for SporeCoop (deterministic scanner + optional DeepSeek review).

Scans host and guest `sporekit*.log` / `*.game.log` / `report-*.txt` / `crash-*.txt` files for
silent gameplay, sync, content, memory, and stability anomalies that pass `0 faults` checks:
  - Crashes, unhandled exceptions, watchdogs, frame cut-offs
  - Silent content/model skips (BUG-0469 `left out on this guest`, missing models, PNG failures)
  - Guard hits (`game fixes: guarded ...`) showing near-miss crashes
  - Sync checks (`OK` / `differed` / `mismatch`), `unreliable_too_big`, network spikes
  - 32-bit address space pressure & memory leak trends (`address space X of Y MB free`)
  - Long hitches and stuck pause / input-lock streaks
  - Host vs Guest cross-checks (version mismatch, stage/world/city/wallet divergence)

Optionally feeds the compact digest + targeted excerpts to DeepSeek (API or OpenCode Go) for a
structured post-mortem with severity ratings and repro steps.

Zero external pip dependencies (Python 3 stdlib only).

Usage:
  python3 tools/log_audit.py out/ai-playtest/<run>
  python3 tools/log_audit.py out/lab/<run> --backend opencode
  python3 tools/log_audit.py /path/to/logs --backend api --model deepseek-reasoner
"""
import argparse
import collections
import glob
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.request

# Regex patterns for SporeKit / SporeCoop log telemetry
RE_LEVEL = re.compile(r'\[(WRN|ERR)\]\s+(?:sporekit|coop):\s*(.+)')
RE_EXCEPTION = re.compile(r'(exception 0x[0-9A-Fa-f]+.*|the game crashed:.*|WATCHDOG \(.*)')
RE_CUTOFF = re.compile(r'(frame \d+ was cut off|Present was left by a fault|overlay pass was cut off)')
RE_SKIPPED_MODEL = re.compile(
    r'(cannot be built here:.*|is not in this game|ImportPNG failed.*|is not on this game any more: dropped)'
)
RE_GUARDED = re.compile(r'game fixes:\s*(guarded [^\r\n]+)')
RE_SYNC_OK = re.compile(r'sync-check:\s*OK\b')
RE_SYNC_DIFF = re.compile(r'sync-check:\s*(?:DIFFERED|differed|MISMATCH|mismatch)\b.*')
RE_UNRELIABLE_BIG = re.compile(r'unreliable_too_big=(\d+)')
RE_NET_SPIKE = re.compile(r'net:\s*spike\b.*rtt (\d+) ms.*loss ([0-9.]+)%')
RE_ADDR_SPACE = re.compile(
    r'address space (\d+) of (\d+) MB free,\s*largest free block (\d+) MB'
)
RE_ADDR_USED = re.compile(
    r'game address space (\d+) of (\d+) MB used'
)
RE_HITCH = re.compile(r'perf:\s*hitch (\d+) ms \(([^)]+)\)')
RE_TRACE = re.compile(
    r'trace:\s*(host|guest)\s+id=(\d+)\s+players=(\d+)\s+(.+?)\s+world=([0-9A-Fa-f]{8}|-)(?=\s|$)(.*)'
)
RE_VERSION = re.compile(r'(?:version=coop\s+|loaded coop v|SporeCoop\s+)([0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?)')
RE_CIV_SUMMARY = re.compile(r'civ\((host|guest)\):\s*(.+)')
RE_EMIG_FAIL = re.compile(r'(emigrat|travel_to_star).*(fail|refus|stuck|error)', re.IGNORECASE)
RE_POSSE_DAMAGE = re.compile(r'damage:\s*(.+?\bposse=1\s+amount=([0-9.]+).*)')
RE_PROXY_AUDIT = re.compile(r'\bproxy_under=(\d+)\s+proxy_stuck=(\d+)')
RE_PARTNER_TRACE = re.compile(
    r"trace:\s+partner\s+\d+\s+'([^']+)'\s+(\S+)\s+world=[0-9A-Fa-f]{8}.*?\bsame_place=([01])\s+puppet=(\w+)(?::\s*([^\r\n]*?))?(?=\s+hp=|\s*$)"
)
RE_SOCIAL_IMPRESSED = re.compile(r'social:\s*(?:relationship event|species [0-9A-Fa-f]+:.*impressed \d+ -> [1-9])')
RE_SOCIAL_HIT_DROP = re.compile(r'social:\s*a hit of the avatar on npc \d+ in the social stance is not sent')
RE_HEX_OR_NUM = re.compile(r'0x[0-9A-Fa-f]+|\b[0-9A-Fa-f]{8}\b|\b\d+(?:\.\d+)?\b')


def _norm_msg(msg):
    """Normalize addresses/numbers for deduplicating repeated warnings/errors."""
    s = re.sub(r'\(\s*#\d+\s*\)', '(#N)', msg.strip())
    s = RE_HEX_OR_NUM.sub('<N>', s)
    return s[:160]


def discover_logs(target_dir):
    """Discover SporeCoop log / report files inside a directory, returning {label: path}."""
    target_dir = os.path.abspath(target_dir)
    if os.path.isfile(target_dir):
        return {os.path.basename(target_dir): target_dir}

    found = {}
    search_patterns = [
        ('game_logs', '*.log'),
        ('logs', 'sporekit*.log'),
        ('', '*.game.log'),
        ('', 'sporekit*.log'),
        ('crashes', 'crash-*.txt'),
        ('', 'crash-*.txt'),
        ('', 'report-*.txt'),
        ('*', os.path.join('logs', 'sporekit*.log')),
        ('*', 'report-*.txt'),
        ('*', 'crash-*.txt'),
    ]
    if os.path.basename(target_dir) == 'game_logs':
        search_patterns.insert(0, ('', '*.log'))
    for sub, pat in search_patterns:
        if sub == '*':
            matches = sorted(glob.glob(os.path.join(target_dir, '*', pat)))
        else:
            base = os.path.join(target_dir, sub) if sub else target_dir
            if not os.path.isdir(base):
                continue
            matches = sorted(glob.glob(os.path.join(base, pat)))
        for p in matches:
            if not os.path.isfile(p) or os.path.getsize(p) == 0:
                continue
            rel = os.path.relpath(p, target_dir)
            label = os.path.splitext(os.path.basename(p))[0]
            if sub == 'game_logs' or (sub == '' and os.path.basename(target_dir) == 'game_logs'):
                key = label
            elif sub == 'crashes':
                key = f'crash:{label}'
            else:
                key = rel
            if key not in found:
                found[key] = p
    return found


def analyze_single_log(label, path):
    """Scan one SporeKit/SporeCoop log file and return a structured findings dict."""
    info = {
        'label': label,
        'path': path,
        'lines': 0,
        'version': '',
        'role': '',
        'last_stage': '',
        'last_world': '',
        'exceptions': [],
        'cutoffs': [],
        'skipped_models': [],
        'guard_hits': collections.Counter(),
        'guard_samples': [],
        'sync_ok': 0,
        'sync_bad': [],
        'unreliable_too_big': 0,
        'net_spikes': 0,
        'max_spike_rtt_ms': 0,
        'max_spike_loss_pct': 0.0,
        'addr_free_samples': [],  # list of (free_mb, total_mb, largest_block_mb)
        'hitch_count': 0,
        'hitch_250ms_count': 0,
        'max_hitch_ms': 0,
        'max_hitch_ctx': '',
        'max_paused_streak': 0,
        'paused_streaks_over_30s': 0,
        'posse_damage_events': [],
        'max_proxy_under': 0,
        'max_proxy_stuck': 0,
        'max_proxy_bad_streak': 0,
        'partner_hidden_streaks': {},
        'max_partner_hidden_streak': 0,
        'social_impressed_events': 0,
        'social_hits_dropped': 0,
        'emig_errors': [],
        'civ_anomalies': [],
        'warn_counts': collections.Counter(),
        'warn_examples': {},
        'err_counts': collections.Counter(),
        'err_examples': {},
        'flags': [],
    }
    try:
        with open(path, 'r', encoding='utf-8', errors='replace') as f:
            lines = f.readlines()
    except OSError as e:
        info['flags'].append(f'unreadable log: {e}')
        return info

    info['lines'] = len(lines)
    cur_paused_streak = 0
    cur_proxy_bad_streak = 0
    cur_partner_hidden = collections.Counter()

    for idx, raw in enumerate(lines, 1):
        line = raw.rstrip('\r\n')
        if not line:
            continue

        if not info['version']:
            mv = RE_VERSION.search(line)
            if mv:
                info['version'] = mv.group(1)

        me = RE_EXCEPTION.search(line)
        if me and len(info['exceptions']) < 20:
            info['exceptions'].append(f'L{idx}: {line[:220]}')

        mc = RE_CUTOFF.search(line)
        if mc and len(info['cutoffs']) < 15:
            info['cutoffs'].append(f'L{idx}: {line[:200]}')

        ms = RE_SKIPPED_MODEL.search(line)
        if ms and ': made it' not in line and len(info['skipped_models']) < 25:
            info['skipped_models'].append(f'L{idx}: {line[:200]}')

        mg = RE_GUARDED.search(line)
        if mg:
            nk = _norm_msg(mg.group(1))
            info['guard_hits'][nk] += 1
            if len(info['guard_samples']) < 15:
                info['guard_samples'].append(f'L{idx}: {mg.group(1)[:180]}')

        if RE_SYNC_OK.search(line):
            info['sync_ok'] += 1
        else:
            md = RE_SYNC_DIFF.search(line)
            if md and len(info['sync_bad']) < 20:
                info['sync_bad'].append(f'L{idx}: {line[:220]}')

        mu = RE_UNRELIABLE_BIG.search(line)
        if mu:
            info['unreliable_too_big'] = max(info['unreliable_too_big'], int(mu.group(1)))

        mn = RE_NET_SPIKE.search(line)
        if mn:
            info['net_spikes'] += 1
            info['max_spike_rtt_ms'] = max(info['max_spike_rtt_ms'], int(mn.group(1)))
            info['max_spike_loss_pct'] = max(info['max_spike_loss_pct'], float(mn.group(2)))

        ma = RE_ADDR_SPACE.search(line)
        if ma:
            info['addr_free_samples'].append((int(ma.group(1)), int(ma.group(2)), int(ma.group(3))))
        elif not info['addr_free_samples']:
            mau = RE_ADDR_USED.search(line)
            if mau:
                used, total = int(mau.group(1)), int(mau.group(2))
                info['addr_free_samples'].append((max(0, total - used), total, -1))

        mh = RE_HITCH.search(line)
        if mh:
            ms_val = int(mh.group(1))
            info['hitch_count'] += 1
            if ms_val >= 250:
                info['hitch_250ms_count'] += 1
            if ms_val > info['max_hitch_ms']:
                info['max_hitch_ms'] = ms_val
                info['max_hitch_ctx'] = mh.group(2)

        mpd = RE_POSSE_DAMAGE.search(line)
        if mpd:
            try:
                amt = float(mpd.group(2))
            except ValueError:
                amt = 0.0
            if amt > 0.0 and len(info['posse_damage_events']) < 15:
                info['posse_damage_events'].append(f'L{idx}: {mpd.group(1)[:200]}')

        if RE_SOCIAL_IMPRESSED.search(line):
            info['social_impressed_events'] += 1
        if RE_SOCIAL_HIT_DROP.search(line):
            info['social_hits_dropped'] += 1

        mpt = RE_PARTNER_TRACE.search(line)
        if mpt:
            pname, pstage, same_place, pstate = mpt.group(1), mpt.group(2), mpt.group(3), mpt.group(4)
            reason = (mpt.group(5) or '').strip()
            if pstage in ('Cell', 'Creature') and same_place == '1' and pstate == 'hidden' and reason != 'partner dead':
                cur_partner_hidden[pname] += 1
                prev_max = info['partner_hidden_streaks'].get(pname, 0)
                if cur_partner_hidden[pname] > prev_max:
                    info['partner_hidden_streaks'][pname] = cur_partner_hidden[pname]
                if cur_partner_hidden[pname] > info['max_partner_hidden_streak']:
                    info['max_partner_hidden_streak'] = cur_partner_hidden[pname]
            else:
                cur_partner_hidden[pname] = 0

        mt = RE_TRACE.search(line)
        if mt:
            info['role'] = mt.group(1)
            info['last_stage'] = mt.group(4).strip()
            info['last_world'] = mt.group(5)
            tail = mt.group(6)
            mpx = RE_PROXY_AUDIT.search(tail)
            if mpx:
                pu, ps = int(mpx.group(1)), int(mpx.group(2))
                info['max_proxy_under'] = max(info['max_proxy_under'], pu)
                info['max_proxy_stuck'] = max(info['max_proxy_stuck'], ps)
                if pu > 0 or ps > 0:
                    cur_proxy_bad_streak += 1
                    if cur_proxy_bad_streak > info['max_proxy_bad_streak']:
                        info['max_proxy_bad_streak'] = cur_proxy_bad_streak
                else:
                    cur_proxy_bad_streak = 0
            if 'busy=paused' in tail or 'busy=cinematic,input_lock,paused' in tail:
                cur_paused_streak += 1
                if cur_paused_streak > info['max_paused_streak']:
                    info['max_paused_streak'] = cur_paused_streak
                if cur_paused_streak == 4:  # ~40 s of continuous paused trace
                    info['paused_streaks_over_30s'] += 1
            else:
                cur_paused_streak = 0

        if RE_EMIG_FAIL.search(line) and len(info['emig_errors']) < 15:
            info['emig_errors'].append(f'L{idx}: {line[:200]}')

        mciv = RE_CIV_SUMMARY.search(line)
        if mciv:
            body = mciv.group(2)
            for metric in ('rejected', 'ruins_differ', 'incomplete', 'cmd_gone', 'buys_refused'):
                mm = re.search(rf'\b{metric}=(\d+)', body)
                if mm and int(mm.group(1)) > 0:
                    tag = f'{metric}={mm.group(1)}'
                    if tag not in info['civ_anomalies']:
                        info['civ_anomalies'].append(tag)

        ml = RE_LEVEL.search(line)
        if ml:
            lvl, body = ml.group(1), ml.group(2).strip()
            nk = _norm_msg(body)
            if lvl == 'ERR':
                info['err_counts'][nk] += 1
                info['err_examples'].setdefault(nk, f'L{idx}: {body[:180]}')
            else:
                info['warn_counts'][nk] += 1
                info['warn_examples'].setdefault(nk, f'L{idx}: {body[:180]}')

    # Compute memory pressure & leak flags
    samples = info['addr_free_samples']
    if samples:
        start_free = samples[0][0]
        end_free = samples[-1][0]
        min_free = min(s[0] for s in samples)
        blocks = [s[2] for s in samples if s[2] >= 0]
        min_block = min(blocks) if blocks else -1
        drop_mb = start_free - end_free
        # Skip early boot and planet-load warmup samples when checking steady-state memory leaks
        # (sample[0] is pre-planet ~4000 MB; sample[1..2] can still be mid-load before planet textures settle).
        if len(samples) >= 6:
            steady_base = samples[3][0]
        elif len(samples) >= 5:
            steady_base = samples[2][0]
        elif len(samples) >= 4:
            steady_base = samples[1][0]
        else:
            steady_base = start_free
        steady_drop_mb = steady_base - end_free
        info['mem_summary'] = {
            'start_free_mb': start_free,
            'steady_base_mb': steady_base,
            'end_free_mb': end_free,
            'min_free_mb': min_free,
            'min_block_mb': min_block,
            'drop_mb': drop_mb,
            'steady_drop_mb': steady_drop_mb,
            'samples': len(samples),
        }
        if min_free < 400 or (0 <= min_block < 150):
            info['flags'].append(
                f'CRITICAL 32-bit address space pressure: min_free={min_free} MB, min_block={min_block} MB'
            )
        elif len(samples) >= 4 and steady_drop_mb >= 300:
            info['flags'].append(
                f'Possible memory leak: steady-state address space free dropped {steady_drop_mb} MB ({steady_base} -> {end_free} MB)'
            )
    else:
        info['mem_summary'] = None

    if info['exceptions']:
        info['flags'].append(f'{len(info["exceptions"])} crash/exception/watchdog event(s)')
    if info['cutoffs']:
        info['flags'].append(f'{len(info["cutoffs"])} frame/Present fault cut-off(s)')
    if info['sync_bad']:
        info['flags'].append(f'{len(info["sync_bad"])} sync-check mismatch/differed event(s)')
    if info['skipped_models']:
        info['flags'].append(f'{len(info["skipped_models"])} missing/skipped creation model event(s)')
    if info['guard_hits']:
        info['flags'].append(f'{sum(info["guard_hits"].values())} near-miss engine guard hit(s)')
    if info['unreliable_too_big'] > 0:
        info['flags'].append(f'unreliable_too_big={info["unreliable_too_big"]}')
    if info['paused_streaks_over_30s'] > 0:
        info['flags'].append(
            f'stuck pause suspected ({info["paused_streaks_over_30s"]} streak(s), max {info["max_paused_streak"] * 10}s)'
        )
    if info['max_hitch_ms'] >= 2000:
        info['flags'].append(f'severe hitch {info["max_hitch_ms"]} ms ({info["max_hitch_ctx"]})')
    if info['hitch_250ms_count'] >= 10:
        info['flags'].append(f'stutter storm ({info["hitch_250ms_count"]} hitches >= 250 ms, max {info["max_hitch_ms"]} ms)')
    if info['posse_damage_events']:
        info['flags'].append(f'{len(info["posse_damage_events"])} friendly/posse damage event(s) (posse=1 amount>0)')
    if info['max_proxy_bad_streak'] >= 3:
        info['flags'].append(
            f'NPC proxy underground/stuck streak ({info["max_proxy_bad_streak"]} samples, '
            f'max_under={info["max_proxy_under"]}, max_stuck={info["max_proxy_stuck"]})'
        )
    if info['max_partner_hidden_streak'] >= 3:
        info['flags'].append(
            f'partner puppet hidden while same_place=1 ({info["max_partner_hidden_streak"]} consecutive traces: '
            f'{dict(info["partner_hidden_streaks"])})'
        )
    return info


def analyze_log_files(log_map):
    """Analyze a dict of {label: path} logs and compute paired cross-player checks."""
    per_player = {}
    for label, path in sorted(log_map.items()):
        per_player[label] = analyze_single_log(label, path)

    cross_flags = []
    versions = {lbl: d['version'] for lbl, d in per_player.items() if d['version']}
    if len(set(versions.values())) > 1:
        cross_flags.append(f'Version mismatch across peers: {versions}')

    stages = {lbl: d['last_stage'] for lbl, d in per_player.items() if d['last_stage']}
    all_space = bool(stages) and all(s == 'Space' for s in stages.values())
    worlds = {
        lbl: d['last_world']
        for lbl, d in per_player.items()
        if d['last_world'] and d['last_world'] not in ('BDBE3B52', '-')
    }
    if not all_space and len(set(worlds.values())) > 1:
        cross_flags.append(f'Final active world IDs differ across peers: {worlds}')

    if len(stages) >= 2 and len(set(stages.values())) > 1:
        cross_flags.append(f'Peers ended in different stages: {stages}')

    total_flags = sum(len(d['flags']) for d in per_player.values()) + len(cross_flags)
    return {
        'per_player': per_player,
        'cross_flags': cross_flags,
        'total_flags': total_flags,
    }


def format_digest_markdown(audit, max_chars=14000):
    """Render deterministic paired-log audit results as concise Markdown."""
    lines = ['### Deterministic Paired-Log Digest', '']
    per_player = audit.get('per_player') or {}
    if not per_player:
        return 'No game logs found for paired-log audit.\n'

    if audit.get('cross_flags'):
        lines.append('**Cross-Player Anomalies:**')
        for cf in audit['cross_flags']:
            lines.append(f'- {cf}')
        lines.append('')

    for lbl, d in per_player.items():
        role_s = d['role'] or 'unknown'
        ver_s = d['version'] or '-'
        stg_s = d['last_stage'] or '-'
        lines.append(f'#### `{lbl}` (role={role_s}, coop={ver_s}, stage={stg_s}, {d["lines"]} lines)')
        if d['flags']:
            lines.append('- **Flags:** ' + '; '.join(d['flags']))
        else:
            lines.append('- **Flags:** none (clean)')
        ms = d.get('mem_summary')
        if ms:
            lines.append(
                f'- Memory (32-bit address space free): start={ms["start_free_mb"]} MB, '
                f'min={ms["min_free_mb"]} MB, end={ms["end_free_mb"]} MB, '
                f'min_block={ms["min_block_mb"]} MB (delta={-ms["drop_mb"]:+d} MB over {ms["samples"]} samples)'
            )
        lines.append(
            f'- Sync & Perf: sync_ok={d["sync_ok"]}, sync_bad={len(d["sync_bad"])}, '
            f'net_spikes={d["net_spikes"]} (max_rtt={d["max_spike_rtt_ms"]} ms, max_loss={d["max_spike_loss_pct"]:.1f}%), '
            f'hitches={d["hitch_count"]} (>=250ms: {d["hitch_250ms_count"]}, max={d["max_hitch_ms"]} ms), '
            f'proxy_under_max={d["max_proxy_under"]}, proxy_stuck_max={d["max_proxy_stuck"]}'
        )
        if d['social_impressed_events'] or d['social_hits_dropped']:
            lines.append(
                f'- Social telemetry: impressed_events={d["social_impressed_events"]}, '
                f'social_stance_hits_blocked={d["social_hits_dropped"]}'
            )
        if d['posse_damage_events']:
            lines.append('- Friendly / posse damage events (`posse=1 amount>0`):')
            for item in d['posse_damage_events'][:6]:
                lines.append(f'  - `{item}`')
        if d['civ_anomalies']:
            lines.append('- Civ counters: ' + ', '.join(d['civ_anomalies']))
        if d['exceptions']:
            lines.append('- Crashes / Watchdogs:')
            for item in d['exceptions'][:6]:
                lines.append(f'  - `{item}`')
        if d['cutoffs']:
            lines.append('- Frame/Present cut-offs:')
            for item in d['cutoffs'][:5]:
                lines.append(f'  - `{item}`')
        if d['skipped_models']:
            lines.append('- Missing / skipped creation models:')
            for item in d['skipped_models'][:6]:
                lines.append(f'  - `{item}`')
        if d['guard_samples']:
            lines.append(f'- Near-miss engine guards ({sum(d["guard_hits"].values())} total):')
            for item in d['guard_samples'][:5]:
                lines.append(f'  - `{item}`')
        if d['sync_bad']:
            lines.append('- Sync-check mismatches:')
            for item in d['sync_bad'][:6]:
                lines.append(f'  - `{item}`')
        if d['emig_errors']:
            lines.append('- Emigration / jump issues:')
            for item in d['emig_errors'][:5]:
                lines.append(f'  - `{item}`')
        if d['err_counts']:
            lines.append('- Top `[ERR]` lines:')
            for nk, cnt in d['err_counts'].most_common(5):
                lines.append(f'  - ({cnt}x) `{d["err_examples"][nk]}`')
        if d['warn_counts']:
            lines.append('- Top `[WRN]` lines:')
            for nk, cnt in d['warn_counts'].most_common(6):
                lines.append(f'  - ({cnt}x) `{d["warn_examples"][nk]}`')
        lines.append('')

    out = '\n'.join(lines)
    if len(out) > max_chars:
        out = out[:max_chars] + '\n...(digest truncated)...\n'
    return out


def build_llm_audit_prompt(digest_md, agent_bugs=None, scenario='default'):
    """Build a concise prompt for DeepSeek to triage paired-log findings + agent bug reports."""
    bugs_block = ''
    if agent_bugs:
        items = []
        for b in agent_bugs[:15]:
            items.append(
                f'- [{b.get("severity", "P2")}] ({b.get("player", "?")}) {b.get("title", "")}: '
                f'expected="{b.get("expected", "")}" actual="{b.get("actual", "")}"'
            )
        bugs_block = '\n## Agent-Reported Gameplay / UX Bugs\n' + '\n'.join(items) + '\n'

    return (
        'You are a senior SporeCoop (C++ multiplayer mod for 32-bit Spore) QA & reverse-engineering auditor.\n'
        f'Playtest scenario: `{scenario}`.\n'
        'Review the paired Host vs Guest log digest below and produce a concise, high-signal post-mortem.\n'
        'Rules:\n'
        '- Do NOT invent issues not backed by log evidence. Ignore benign routine logs.\n'
        '- Focus on: (1) real crashes/watchdogs/cut-offs, (2) silent desyncs or skipped buildings/models '
        '(e.g. BUG-0469 / missing host design remaps), (3) 32-bit address space leaks (<400 MB free or >300 MB drop), '
        '(4) stuck pauses/input locks, (5) repeated near-miss guard hits, (6) concrete UX traps reported in blind tests.\n'
        '- Keep output concise (under 40 lines), grouped into:\n'
        '  1. **Actionable Bugs Found** (severity P0/P1/P2/UX, affected peer, log evidence, likely root cause)\n'
        '  2. **Memory / Network / Perf Health** (1-3 bullets)\n'
        '  3. **Recommended Next Automated Test** (1-2 concrete test ideas)\n'
        '- If the logs are genuinely clean with zero actionable issues, say so clearly in 3 lines.\n\n'
        f'{digest_md}\n'
        f'{bugs_block}'
    )


def run_deepseek_log_audit(digest_md, agent_bugs=None, scenario='default', backend='api',
                           api_key='', base_url='https://api.deepseek.com/v1', model='', mock=False,
                           timeout_s=120.0):
    """Run optional DeepSeek post-mortem review over the paired-log digest."""
    if mock:
        return (
            '### DeepSeek Post-Mortem Review (mock)\n\n'
            '1. **Actionable Bugs Found:** Mock audit completed over deterministic paired-log digest.\n'
            '2. **Memory / Network / Perf Health:** Verified offline in mock mode.\n'
            '3. **Recommended Next Automated Test:** Run with `--backend opencode` or `--backend api` on live logs.\n'
        )

    prompt = build_llm_audit_prompt(digest_md, agent_bugs=agent_bugs, scenario=scenario)
    if backend == 'opencode':
        use_model = model or 'opencode-go/deepseek-v4.1-flash'
        with tempfile.TemporaryDirectory(prefix='sporecoop-audit-') as tmpdir:
            cmd = [
                'opencode', 'run', '--standalone', '--auto', '--archived',
                '--model', use_model,
                '--title', f'SporeCoop Log Audit ({scenario})',
                prompt,
            ]
            try:
                r = subprocess.run(
                    cmd, cwd=tmpdir, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    text=True, timeout=timeout_s,
                )
                txt = (r.stdout or '').strip()
                if r.returncode == 0 and txt:
                    return f'### DeepSeek Post-Mortem Review (`{use_model}`)\n\n{txt}\n'
                return f'### DeepSeek Post-Mortem Review\n\nAudit command failed (rc={r.returncode}): `{txt[-240:]}`\n'
            except Exception as e:
                return f'### DeepSeek Post-Mortem Review\n\nAudit skipped (opencode error: {e})\n'

    # Direct OpenAI-compatible DeepSeek HTTP API
    if not api_key:
        return '### DeepSeek Post-Mortem Review\n\nSkipped (no `DEEPSEEK_API_KEY` set; deterministic digest above still ran).\n'
    use_model = model or 'deepseek-chat'
    url = f'{base_url.rstrip("/")}/chat/completions'
    body = {
        'model': use_model,
        'messages': [{'role': 'user', 'content': prompt}],
        'max_tokens': 1200,
    }
    if 'reasoner' not in use_model:
        body['temperature'] = 0.2
    req = urllib.request.Request(
        url,
        data=json.dumps(body, ensure_ascii=False).encode('utf-8'),
        headers={'Content-Type': 'application/json', 'Authorization': f'Bearer {api_key}'},
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout_s) as resp:
            data = json.loads(resp.read().decode('utf-8'))
        txt = (data['choices'][0]['message'].get('content') or '').strip()
        return f'### DeepSeek Post-Mortem Review (`{use_model}`)\n\n{txt}\n'
    except Exception as e:
        return f'### DeepSeek Post-Mortem Review\n\nAudit skipped (API error: {e})\n'


def audit_directory(target_dir, agent_bugs=None, scenario='default', run_llm=False,
                    backend='api', api_key='', base_url='https://api.deepseek.com/v1',
                    model='', mock=False, out_md=''):
    """Discover logs in `target_dir`, run deterministic scan + optional DeepSeek review."""
    logs = discover_logs(target_dir)
    audit = analyze_log_files(logs)
    digest_md = format_digest_markdown(audit)
    llm_md = ''
    if run_llm and logs:
        llm_md = run_deepseek_log_audit(
            digest_md, agent_bugs=agent_bugs, scenario=scenario,
            backend=backend, api_key=api_key, base_url=base_url, model=model, mock=mock,
        )
    full_md = digest_md + ('\n' + llm_md if llm_md else '')
    if out_md:
        os.makedirs(os.path.dirname(os.path.abspath(out_md)), exist_ok=True)
        with open(out_md, 'w', encoding='utf-8') as f:
            f.write('# SporeCoop Paired-Log Audit\n\n' + full_md)
    return audit, full_md


def main(argv=None):
    ap = argparse.ArgumentParser(description='Audit paired SporeCoop host/guest logs (+ optional DeepSeek review)')
    ap.add_argument('target', help='Directory (run dir / logs dir) or single log/report file')
    ap.add_argument('--llm', action='store_true', help='Also run DeepSeek post-mortem review over the digest')
    ap.add_argument('--backend', default='api', choices=['api', 'opencode'])
    ap.add_argument('--model', default=os.environ.get('DEEPSEEK_AUDIT_MODEL', ''))
    ap.add_argument('--base-url', default=os.environ.get('DEEPSEEK_BASE_URL', 'https://api.deepseek.com/v1'))
    ap.add_argument('--api-key', default=os.environ.get('DEEPSEEK_API_KEY', ''))
    ap.add_argument('--scenario', default='standalone')
    ap.add_argument('--mock', action='store_true')
    ap.add_argument('--out', default='', help='Optional path to write Markdown audit report')
    args = ap.parse_args(argv)

    audit, md = audit_directory(
        args.target, scenario=args.scenario, run_llm=args.llm or args.mock,
        backend=args.backend, api_key=args.api_key, base_url=args.base_url,
        model=args.model, mock=args.mock, out_md=args.out,
    )
    print(md)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
