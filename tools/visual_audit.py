#!/usr/bin/env python3
"""Deterministic visual & frame-pair auditor for SporeCoop AI playtests and Wine lab runs.

Scans `shots/` and `bugs/*/` (or Wine lab `frames/`) to catch visual regressions that
text-only logs miss:
- Black / blank / single-color frames (broken renderer, black editor, stuck load screen)
- Frozen screen streaks (3+ consecutive screenshots of the same player with <0.4% mean pixel diff)
- Host/guest side-by-side contact sheets (paired by capture timestamp within 12s) saved to
  `visual_audit/` for quick human or multimodal review
- Bug bundle visual completeness (checks that every bug bundle has non-blank screenshots)

Usage:
  python3 tools/visual_audit.py out/ai-playtest/<run-id> [--out visual_audit.md]
"""
import argparse
import datetime
import os
import re
import sys

try:
    from PIL import Image, ImageChops, ImageDraw, ImageStat
    HAS_PIL = True
except Exception:
    HAS_PIL = False


RE_SHOT_NAME = re.compile(r'^(\d+)-([a-zA-Z0-9_]+)-(.*)\.(png|jpg|jpeg)$', re.I)


def _discover_shots(run_dir):
    """Return sorted list of shot dicts from run_dir/shots and run_dir/frames."""
    shots = []
    for sub in ('shots', 'screenshots', 'frames'):
        d = os.path.join(run_dir, sub)
        if not os.path.isdir(d):
            continue
        for root, _, files in os.walk(d):
            for fn in sorted(files):
                if not fn.lower().endswith(('.png', '.jpg', '.jpeg')):
                    continue
                if fn.startswith('contact_'):
                    continue
                full = os.path.join(root, fn)
                try:
                    st = os.stat(full)
                except OSError:
                    continue
                m = RE_SHOT_NAME.match(fn)
                if m:
                    seq = int(m.group(1))
                    player = m.group(2)
                    tag = m.group(3)
                else:
                    seq = 0
                    player = 'guest1' if 'guest' in fn.lower() else ('host' if 'host' in fn.lower() else 'frame')
                    tag = os.path.splitext(fn)[0]
                shots.append({
                    'path': full,
                    'rel': os.path.relpath(full, run_dir),
                    'name': fn,
                    'seq': seq,
                    'player': player,
                    'tag': tag,
                    'mtime': st.st_mtime,
                    'size': st.st_size,
                })
    shots.sort(key=lambda s: (s['mtime'], s['seq'], s['name']))
    return shots


def _discover_bug_shots(run_dir):
    """Return list of (bundle_name, player_name, path) inside run_dir/bugs/."""
    out = []
    bugs_dir = os.path.join(run_dir, 'bugs')
    if not os.path.isdir(bugs_dir):
        return out
    for bname in sorted(os.listdir(bugs_dir)):
        bdir = os.path.join(bugs_dir, bname)
        if not os.path.isdir(bdir):
            continue
        for fn in sorted(os.listdir(bdir)):
            if fn.lower().endswith(('.png', '.jpg', '.jpeg')):
                out.append((bname, os.path.splitext(fn)[0], os.path.join(bdir, fn)))
    return out


def _image_metrics(path):
    """Compute lightweight brightness/variance/thumbnail metrics for a screenshot."""
    if not HAS_PIL:
        return {'ok': True, 'mean_luma': -1.0, 'std_luma': -1.0, 'w': 0, 'h': 0, 'thumb': None}
    try:
        with Image.open(path) as im:
            w, h = im.size
            rgb = im.convert('RGB')
            gray = rgb.convert('L')
            st = ImageStat.Stat(gray)
            mean_luma = float(st.mean[0])
            std_luma = float(st.stddev[0])
            thumb = rgb.resize((160, 120))
            return {
                'ok': True,
                'mean_luma': mean_luma,
                'std_luma': std_luma,
                'w': w,
                'h': h,
                'thumb': thumb,
            }
    except Exception as e:
        return {'ok': False, 'error': str(e), 'mean_luma': -1.0, 'std_luma': -1.0, 'w': 0, 'h': 0, 'thumb': None}


def _thumb_diff_pct(t1, t2):
    """Mean normalized RGB difference percentage (0..100) between two 160x120 RGB thumbnails."""
    if t1 is None or t2 is None:
        return -1.0
    diff = ImageChops.difference(t1, t2)
    st = ImageStat.Stat(diff)
    return (sum(st.mean) / 3.0) * (100.0 / 255.0)


def _save_pair_sheet(pairs, out_dir, max_sheets=4, pairs_per_sheet=4):
    """Render side-by-side (host vs guest) contact sheets for fast visual inspection."""
    if not HAS_PIL or not pairs:
        return []
    os.makedirs(out_dir, exist_ok=True)
    created = []
    tile_w, tile_h = 480, 360
    hdr_h = 26
    for si in range(min(max_sheets, (len(pairs) + pairs_per_sheet - 1) // pairs_per_sheet)):
        chunk = pairs[si * pairs_per_sheet:(si + 1) * pairs_per_sheet]
        sheet = Image.new('RGB', (tile_w * 2 + 12, len(chunk) * (tile_h + hdr_h + 6) + 6), (22, 24, 30))
        draw = ImageDraw.Draw(sheet)
        for row_i, (s_a, s_b, dt_s) in enumerate(chunk):
            y0 = 6 + row_i * (tile_h + hdr_h + 6)
            lbl_a = f"{s_a['player']} | {s_a['name']}"
            lbl_b = f"{s_b['player']} | {s_b['name']} (dt={dt_s:.1f}s)"
            draw.text((8, y0 + 5), lbl_a[:62], fill=(240, 220, 120))
            draw.text((tile_w + 14, y0 + 5), lbl_b[:62], fill=(140, 230, 180))
            for col_i, s in enumerate((s_a, s_b)):
                x0 = 4 + col_i * (tile_w + 4)
                try:
                    with Image.open(s['path']) as im:
                        im_r = im.convert('RGB').resize((tile_w, tile_h))
                        sheet.paste(im_r, (x0, y0 + hdr_h))
                except Exception:
                    pass
        out_path = os.path.join(out_dir, f'contact_pair_{si + 1:02d}.jpg')
        sheet.save(out_path, quality=82)
        created.append(out_path)
    return created


def audit_run_visuals(run_dir, make_sheets=True):
    """Run deterministic visual audit on a playtest or lab run directory."""
    shots = _discover_shots(run_dir)
    bug_shots = _discover_bug_shots(run_dir)

    result = {
        'run_dir': run_dir,
        'pil_available': HAS_PIL,
        'total_shots': len(shots),
        'bug_shots': len(bug_shots),
        'corrupt': [],
        'blank_or_black': [],
        'frozen_streaks': [],
        'pair_sheets': [],
        'flags': [],
        'per_player_counts': {},
    }

    by_player = {}
    for s in shots:
        m = _image_metrics(s['path'])
        s['metrics'] = m
        p = s['player']
        result['per_player_counts'][p] = result['per_player_counts'].get(p, 0) + 1
        by_player.setdefault(p, []).append(s)
        if not m['ok']:
            result['corrupt'].append(f"{s['rel']}: {m.get('error', 'unreadable')}")
        elif HAS_PIL and (m['mean_luma'] < 6.0 or m['std_luma'] < 2.5):
            result['blank_or_black'].append(
                f"{s['rel']} (mean={m['mean_luma']:.1f}, std={m['std_luma']:.1f}, {m['w']}x{m['h']})"
            )

    for bname, pname, bpath in bug_shots:
        m = _image_metrics(bpath)
        if not m['ok']:
            result['corrupt'].append(f"bugs/{bname}/{pname}: {m.get('error', 'unreadable')}")
        elif HAS_PIL and (m['mean_luma'] < 6.0 or m['std_luma'] < 2.5):
            result['blank_or_black'].append(
                f"bugs/{bname}/{pname} (mean={m['mean_luma']:.1f}, std={m['std_luma']:.1f})"
            )

    # Detect frozen/unchanged streaks (>=3 consecutive shots of same player with <0.4% diff)
    if HAS_PIL:
        for p, plist in sorted(by_player.items()):
            streak = 1
            streak_start = None
            for i in range(1, len(plist)):
                d = _thumb_diff_pct(plist[i - 1]['metrics']['thumb'], plist[i]['metrics']['thumb'])
                if 0.0 <= d < 0.4:
                    if streak == 1:
                        streak_start = plist[i - 1]['name']
                    streak += 1
                else:
                    if streak >= 3:
                        result['frozen_streaks'].append(
                            f"{p}: {streak} nearly identical frames ({streak_start} .. {plist[i - 1]['name']})"
                        )
                    streak = 1
                    streak_start = None
            if streak >= 3 and plist:
                result['frozen_streaks'].append(
                    f"{p}: {streak} nearly identical frames ({streak_start} .. {plist[-1]['name']})"
                )

    # Pair host vs guest1 screenshots captured within 12s for contact sheets
    pairs = []
    host_shots = by_player.get('host') or []
    guest_shots = by_player.get('guest1') or by_player.get('guest') or []
    if host_shots and guest_shots:
        used_g = set()
        # Sample evenly across the run (up to 16 pairs)
        step = max(1, len(host_shots) // 16)
        for hs in host_shots[::step]:
            best_idx = -1
            best_dt = 12.1
            for gi, gs in enumerate(guest_shots):
                if gi in used_g:
                    continue
                dt = abs(hs['mtime'] - gs['mtime'])
                if dt < best_dt:
                    best_dt = dt
                    best_idx = gi
            if best_idx >= 0:
                used_g.add(best_idx)
                pairs.append((hs, guest_shots[best_idx], best_dt))
    if make_sheets and pairs:
        sheets = _save_pair_sheet(pairs, os.path.join(run_dir, 'visual_audit'))
        result['pair_sheets'] = [os.path.relpath(p, run_dir) for p in sheets]

    if result['corrupt']:
        result['flags'].append(f"{len(result['corrupt'])} corrupt/unreadable screenshot(s)")
    if result['blank_or_black']:
        result['flags'].append(f"{len(result['blank_or_black'])} black/blank frame(s) detected")
    if result['frozen_streaks']:
        result['flags'].append(f"{len(result['frozen_streaks'])} frozen/stuck visual streak(s)")
    return result


def format_visual_markdown(res):
    """Format deterministic visual audit as concise Markdown."""
    if not res:
        return ''
    lines = [
        '### Deterministic Visual & Frame-Pair Audit',
        '',
        f"- Screenshots analyzed: **{res['total_shots']}** (bug bundle shots: {res['bug_shots']})",
    ]
    if res['per_player_counts']:
        pc = ', '.join(f'`{k}`={v}' for k, v in sorted(res['per_player_counts'].items()))
        lines.append(f'- Per player: {pc}')
    if res['flags']:
        lines.append('- **Visual Flags:** ' + '; '.join(res['flags']))
    else:
        lines.append('- **Visual Flags:** none (0 black/blank frames, 0 corrupt shots, 0 frozen streaks)')
    if res['blank_or_black']:
        lines.append('- Black / blank frames:')
        for b in res['blank_or_black'][:10]:
            lines.append(f'  - `{b}`')
    if res['frozen_streaks']:
        lines.append('- Frozen screen streaks:')
        for fz in res['frozen_streaks'][:10]:
            lines.append(f'  - {fz}')
    if res['corrupt']:
        lines.append('- Corrupt screenshots:')
        for c in res['corrupt'][:10]:
            lines.append(f'  - `{c}`')
    if res['pair_sheets']:
        lines.append('- Host/guest comparison contact sheets: ' + ', '.join(f'`{p}`' for p in res['pair_sheets']))
    return '\n'.join(lines) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser(description='Audit SporeCoop playtest screenshots and generate host/guest contact sheets')
    ap.add_argument('run_dir', help='Path to a playtest or Wine lab run directory')
    ap.add_argument('--no-sheets', action='store_true', help='Skip generating host/guest contact sheet JPEGs')
    ap.add_argument('--out', default='', help='Optional path to write Markdown summary')
    args = ap.parse_args(argv)

    res = audit_run_visuals(args.run_dir, make_sheets=not args.no_sheets)
    md = format_visual_markdown(res)
    print(md)
    if args.out:
        with open(args.out, 'w', encoding='utf-8') as f:
            f.write(md)
        print(f'Visual audit written to: {args.out}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
