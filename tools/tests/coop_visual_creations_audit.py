#!/usr/bin/env python3
# suite: none (on-demand multi-stage visual creation fidelity audit; invoked directly with --stage)
"""All-Stage Visual Creation & Appearance Fidelity Audit for SporeCoop.

Runs real host+guest Wine sessions across every stage and captures close-up, same-camera
Host-vs-Guest side-by-side comparison sheets plus exact model/species/BEM-hash telemetry
to expose visual mismatches, wrong-character substitutions, ID-collision hijacks, missing
outfits, and unsynced vehicles/buildings/ships.

Stages:
  cell                Cell: custom cell pick, real Cell Editor edits, close-up comparison
  creature            Creature: own distinct creatures, F9 switch, rejoin, mode=host, Creature Rivals
  creature_collision  Creature: EditorSaves ID collision (world's own & mode=host) + Pollination/Shared Library
  tribe               Tribe: Together host & guest Tribal Outfitter + Tribe Rivals host Outfitter
  civ                 Civ: Host colliding buildings & Land/Sea/Air vehicles + Guest editors + Civ Rivals
  space               Space: Host & Guest custom UFOs/ships + Space colony buildings + Space Rivals captain
  ga                  Galactic Adventures: Host & Guest captains side-by-side in shared adventure

Usage:
  SPORE_LANE=1 python3 tools/tests/coop_visual_creations_audit.py --stage creature --out-dir out/visual-audit/run1
"""
import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

from PIL import Image, ImageDraw, ImageFont  # noqa: E402
import keyviews  # noqa: E402
import lane  # noqa: E402
import part_substitutes as ps  # noqa: E402
import sameview as sv  # noqa: E402
import twoinst  # noqa: E402
from harness import field, fnv, wait_until  # noqa: E402
from sporectl import Console  # noqa: E402
from twoinst import start, wait_up  # noqa: E402

BEM = 0x1A99B06B
CRT_GROUP, CRT_TYPE = 0x40626200, 0x2B978C46
CELL_GROUP, CELL_TYPE = 0x40616200, 0x3D97A8E4
BLD_GROUP, BLD_TYPE = 0x40636200, 0x2399BE55
VEH_GROUP, VEH_TYPE = 0x40646200, 0x24682294
UFO_GROUP, UFO_TYPE = 0x40656200, 0x476A98C7


def call(con, cmd):
    try:
        r = con.call(cmd)
        return (r.get('out') or '').strip() if isinstance(r, dict) else str(r)
    except Exception as e:
        return f'<ERR:{e}>'


def model_hash(con, inst, typ=CRT_TYPE, grp=CRT_GROUP):
    if not inst:
        return 'none'
    hx = f'{inst:08X}' if isinstance(inst, int) else str(inst).upper()
    if hx == '00000000':
        return '00000000'
    thx = f'{typ:08X}' if isinstance(typ, int) else str(typ).upper()
    ghx = f'{grp:08X}' if isinstance(grp, int) else str(grp).upper()
    out = call(con, f'coop.creations modelhash {hx} {thx} {ghx}')
    m = re.search(r'model\s+[0-9A-Fa-f]{8}\s+([0-9A-Fa-f]{8})', out)
    if m:
        return m.group(1).upper()
    m2 = re.search(r'hash=([0-9A-Fa-f]{8})', out)
    if m2:
        return m2.group(1).upper()
    return out.splitlines()[0][:60] if out else 'empty'


def avatar_info(con):
    out = call(con, 'coop.avatar')
    k = field(out, r'key=0x([0-9A-Fa-f]{8})')
    pm = re.search(r'pos=\(\s*(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)\)', out)
    pos = [float(pm.group(i)) for i in (1, 2, 3)] if pm else None
    return (k.upper() if k else ''), pos, out


def partner_species(con, pid):
    out = call(con, 'coop.status')
    m = re.search(rf"remote {pid} '[^']*'.*\n.*species=([0-9A-Fa-f]{{8}})", out)
    return m.group(1).upper() if m else ''


def creations_list(con, kind='creature'):
    out = call(con, 'coop.creations list')
    return re.findall(rf'^{kind}\s+([0-9A-Fa-f]{{8}})\s+(.*)$', out, re.M)


def make_pair_sheet(host_png, guest_png, out_jpg, title, expect, diag_lines, status='CHECK'):
    imgs = []
    for label, path in (('HOST (Alice)', host_png), ('GUEST (Bob)', guest_png)):
        if path and os.path.exists(path):
            im = Image.open(path).convert('RGB')
        else:
            im = Image.new('RGB', (960, 720), (30, 10, 10))
            d = ImageDraw.Draw(im)
            d.text((20, 20), f'MISSING SHOT: {path}', fill=(255, 80, 80))
        im = im.resize((960, 720), Image.Resampling.LANCZOS)
        imgs.append((label, im))

    header_h = 34 + 22 * (2 + len(diag_lines))
    canvas = Image.new('RGB', (1928, header_h + 752), (22, 22, 26))
    draw = ImageDraw.Draw(canvas)
    try:
        font_b = ImageFont.truetype('/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf', 18)
        font_r = ImageFont.truetype('/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf', 14)
    except Exception:
        font_b = ImageFont.load_default()
        font_r = font_b

    badge_color = (70, 220, 110) if status == 'OK' else ((255, 90, 90) if status == 'MISMATCH' else (255, 200, 70))
    draw.text((12, 8), f'[{status}] {title}', fill=badge_color, font=font_b)
    draw.text((12, 34), f'EXPECT: {expect}', fill=(235, 235, 240), font=font_r)
    y = 58
    for ln in diag_lines:
        draw.text((12, y), ln[:185], fill=(195, 210, 230), font=font_r)
        y += 22

    for i, (lbl, im) in enumerate(imgs):
        x = 4 + i * 964
        draw.text((x + 6, header_h + 4), lbl, fill=(110, 190, 255), font=font_b)
        canvas.paste(im, (x, header_h + 28))

    os.makedirs(os.path.dirname(out_jpg), exist_ok=True)
    canvas.save(out_jpg, 'JPEG', quality=88)


class AuditRecorder:
    def __init__(self, stage, out_dir):
        self.stage = stage
        self.out_dir = os.path.abspath(out_dir)
        self.raw_dir = os.path.join(self.out_dir, 'raw', stage)
        os.makedirs(self.raw_dir, exist_ok=True)
        self.records = []
        self.seq = 0

    def capture(self, host, guest, tag, expect, diag_lines, status='CHECK',
                look_pos=None, dist=10.0, height=4.0, fov=45.0, look_up=1.5, clear=True):
        self.seq += 1
        name = f'{self.stage}_{self.seq:02d}_{tag}'
        hp = os.path.join(self.raw_dir, f'{name}_host.png')
        gp = os.path.join(self.raw_dir, f'{name}_guest.png')
        jpg = os.path.join(self.out_dir, f'{name}.jpg')
        cam_info = ''
        try:
            if look_pos is not None:
                if clear:
                    ok, info = keyviews.look_both_clear((host, guest), look_pos, dist=dist, height=height, fov=fov, look_up=look_up)
                else:
                    ok = keyviews.look_both((host, guest), look_pos, dist=dist, height=height, fov=fov, look_up=look_up)
                    info = f'fixed cam dist={dist} height={height}'
                cam_info = f'cam(ok={ok}): {info}'
            time.sleep(0.5)
            host.call('shot ' + hp)
            guest.call('shot ' + gp)
            time.sleep(0.3)
        finally:
            if look_pos is not None:
                keyviews.view_off(host, guest)

        lines = list(diag_lines)
        if cam_info:
            lines.append(cam_info)
        make_pair_sheet(hp, gp, jpg, name, expect, lines, status=status)
        rec = {
            'stage': self.stage,
            'name': name,
            'sheet': jpg,
            'expect': expect,
            'status': status,
            'diag': lines,
        }
        self.records.append(rec)
        print(f'  [SHOT] {name} [{status}] -> {jpg}', flush=True)
        for ln in lines:
            print(f'         {ln}', flush=True)
        return rec

    def save(self):
        p = os.path.join(self.out_dir, f'results_{self.stage}.json')
        with open(p, 'w') as f:
            json.dump(self.records, f, indent=2)
        print(f'Saved {len(self.records)} visual sheets -> {p}', flush=True)


def content_bems(group, count=3, min_len=400):
    path = os.path.join(lane.game_dir(lane.LANE), 'Data', 'Spore_Content.package')
    out = []
    for e in ps.entries(path):
        if e['type'] == BEM and e['group'] == group:
            d = ps.read(path, e)
            if len(d) >= min_len and all(d != o[1] for o in out):
                out.append((e['inst'], d))
            if len(out) >= count:
                break
    return out


# =====================================================================
# STAGE 1: CELL
# =====================================================================
def run_cell(rec):
    host, guest = start('cell')
    try:
        time.sleep(6)
        hc = call(host, 'coop.creations')
        gc = call(guest, 'coop.creations')
        h_av = field(hc, r'avatar model ([0-9A-F]{8})') or ''
        g_av = field(gc, r'avatar model ([0-9A-F]{8})') or ''
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        rec.capture(
            host, guest, 'initial_cells',
            'Both cells in pool: Alice and Bob match on both screens',
            [
                f'Host avatar={h_av} (sees Bob={h_sees_b}) | Guest avatar={g_av} (sees Alice={g_sees_a})',
                f'BEM hashes: H(Alice)={model_hash(host, h_av, CELL_TYPE, CELL_GROUP)} G(Alice)={model_hash(guest, g_sees_a, CELL_TYPE, CELL_GROUP)} | G(Bob)={model_hash(guest, g_av, CELL_TYPE, CELL_GROUP)} H(Bob)={model_hash(host, h_sees_b, CELL_TYPE, CELL_GROUP)}',
            ],
            status='OK' if (h_av == g_sees_a and g_av == h_sees_b) else 'MISMATCH',
        )

        # Guest switches to a totally distinct premade cell (BAF1AD40)
        other = 'BAF1AD40'
        print('  guest:', call(guest, f'coop.creations choose cell {other}'), flush=True)
        wait_until(lambda: field(call(guest, 'coop.creations'), r'avatar model ([0-9A-F]{8})') == other, 45, 2)
        time.sleep(10)
        # Bring guest right next to host so both cells are clearly visible on BOTH screens!
        _, hpos, _ = avatar_info(host)
        if hpos:
            call(guest, f'coop.tp {hpos[0] + 4.0:.2f} {hpos[1] + 2.0:.2f} 0')
            time.sleep(3)
        hc = call(host, 'coop.creations')
        gc = call(guest, 'coop.creations')
        h_av = field(hc, r'avatar model ([0-9A-F]{8})') or ''
        g_av = field(gc, r'avatar model ([0-9A-F]{8})') or ''
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        h_bh = model_hash(host, h_sees_b, CELL_TYPE, CELL_GROUP)
        g_bh = model_hash(guest, g_av, CELL_TYPE, CELL_GROUP)
        rec.capture(
            host, guest, 'guest_custom_cell',
            f'Guest switched to cell {other}: both screens show Bob as {other} and Alice as {h_av}',
            [
                f'Host av={h_av} sees Bob={h_sees_b} (hash={h_bh}) | Guest av={g_av} (hash={g_bh}) sees Alice={g_sees_a}',
            ],
            status='OK' if (g_av == other and h_sees_b == other and h_bh == g_bh) else 'MISMATCH',
        )
    finally:
        try:
            call(guest, 'coop.creations unchoose cell')
        except Exception:
            pass


# =====================================================================
# STAGE 2: CREATURE (own distinct, F9 switch, rejoin, mode=host, Rivals)
# =====================================================================
def run_creature(rec):
    host, guest = start('creature')
    try:
        time.sleep(5)
        h_av, h_pos, _ = avatar_info(host)
        g_list = creations_list(guest, 'creature')
        # Pick 2 distinct guest creatures != host avatar
        picks = [k for k, _ in g_list if k != h_av]
        print(f'  host={h_av}, guest options={g_list[:6]}', flush=True)

        if picks:
            c1 = picks[0]
            print('  guest choose #1:', call(guest, f'coop.creations choose creature {c1}'), flush=True)
            wait_until(lambda: avatar_info(guest)[0] == c1 or partner_species(host, 1) != h_av, 35, 1.5)
            time.sleep(5)
            _, h_pos, _ = avatar_info(host)
            _, g_pos, _ = avatar_info(guest)
            # Bring guest within 4 m of host so BOTH creatures appear in one close-up frame!
            if h_pos:
                call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
                time.sleep(4)
                _, g_pos, _ = avatar_info(guest)
            g_av, _, _ = avatar_info(guest)
            h_sees_b = partner_species(host, 1)
            g_sees_a = partner_species(guest, 0)
            hb_h = model_hash(host, h_sees_b)
            gb_h = model_hash(guest, g_av)
            ha_h = model_hash(host, h_av)
            ga_h = model_hash(guest, g_sees_a)
            mid = [(h_pos[i] + g_pos[i]) * 0.5 for i in range(3)] if (h_pos and g_pos) else g_pos
            rec.capture(
                host, guest, 'own_distinct_pair',
                f'creature.mode=own: Alice ({h_av}) and Bob ({c1}) side-by-side; IDENTICAL on both screens',
                [
                    f'Alice: H={h_av}({ha_h}) vs G_puppet={g_sees_a}({ga_h})',
                    f'Bob:   G={g_av}({gb_h}) vs H_puppet={h_sees_b}({hb_h})',
                ],
                status='OK' if (hb_h == gb_h and ha_h == ga_h and hb_h != 'none') else 'MISMATCH',
                look_pos=mid, dist=11.0, height=3.8, fov=45.0, look_up=1.3,
            )

        if len(picks) >= 2:
            c2 = picks[1]
            print('  guest choose #2 (switch):', call(guest, f'coop.creations choose creature {c2}'), flush=True)
            wait_until(lambda: avatar_info(guest)[0] == c2, 35, 1.5)
            time.sleep(6)
            g_av, g_pos, _ = avatar_info(guest)
            h_sees_b = partner_species(host, 1)
            hb_h = model_hash(host, h_sees_b)
            gb_h = model_hash(guest, g_av)
            rec.capture(
                host, guest, 'switch_second_creature',
                f'Guest switched creature to {c2}: Bob updated identically on both screens',
                [
                    f'Bob after switch: G={g_av}({gb_h}) vs H_puppet={h_sees_b}({hb_h})',
                ],
                status='OK' if (hb_h == gb_h and hb_h != 'none') else 'MISMATCH',
                look_pos=g_pos, dist=9.0, height=3.2, fov=45.0, look_up=1.2,
            )

        # Leave and rejoin check
        print('  guest leave + rejoin...', flush=True)
        call(guest, 'coop.leave')
        time.sleep(4)
        call(guest, lane.JOIN)
        wait_until(lambda: 'together 1 1' in call(host, 'coop.status') and 'receiving world' not in call(guest, 'coop.status'), 120, 2)
        time.sleep(8)
        _, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(4)
        g_av, g_pos, _ = avatar_info(guest)
        h_sees_b = partner_species(host, 1)
        hb_h = model_hash(host, h_sees_b)
        gb_h = model_hash(guest, g_av)
        rec.capture(
            host, guest, 'after_rejoin',
            'After leave + rejoin: Bob still shows chosen creature on both screens (not reverted)',
            [
                f'Bob after rejoin: G={g_av}({gb_h}) vs H_puppet={h_sees_b}({hb_h})',
            ],
            status='OK' if (hb_h == gb_h and hb_h != 'none') else 'MISMATCH',
            look_pos=g_pos, dist=9.5, height=3.2, fov=45.0, look_up=1.2,
        )

        # Creature Rivals check (tests Bug #3 guest_guard_starter_species + Bug #9A age=0 family!)
        print('  enabling Creature Rivals...', flush=True)
        call(host, 'coop.rivals mode creature rivals')
        time.sleep(10)
        g_av_rv, g_pos_rv, _ = avatar_info(guest)
        h_sees_b_rv = partner_species(host, 1)
        hb_rv = model_hash(host, h_sees_b_rv)
        gb_rv = model_hash(guest, g_av_rv)
        rv_st = call(guest, 'coop.rivals')
        rec.capture(
            host, guest, 'creature_rivals_own',
            'Creature Rivals: Bob keeps chosen creature (not silently replaced) and nestmates are full-size adults',
            [
                f'Bob in Rivals: G={g_av_rv}({gb_rv}) vs H_puppet={h_sees_b_rv}({hb_rv}) (before rivals was {g_av})',
                f'rivals status: {rv_st.splitlines()[0] if rv_st else ""}',
            ],
            status='OK' if (hb_rv == gb_rv and g_av_rv == g_av) else 'MISMATCH',
            look_pos=g_pos_rv, dist=12.0, height=4.2, fov=48.0, look_up=1.2,
        )
    finally:
        try:
            call(host, 'coop.rivals mode creature together')
            call(guest, 'coop.creations unchoose creature')
        except Exception:
            pass


# =====================================================================
# STAGE 3: CREATURE ID COLLISION (SMOKING GUN FOR AUDIT BUGS #1 & #2A!)
# =====================================================================
def run_creature_collision(rec):
    """Inject a completely different creature B into Guest's EditorSaves.package under the
    EXACT SAME instance ID as Host's world/own creature A, then test default 'world's own'
    and creature.mode=host!"""
    from coop_nest_species import fixtures_dir, read_pkg, write_pkg

    # Inject colliding custom creature into BOTH Host (model A) and Guest (model B) under a fresh ID X = 0x2903A777
    # (not reusing an existing fixture creation ID whose GraphicsCache.package already holds an older baked mesh).
    X = 0x2903A777
    bems = content_bems(CRT_GROUP, count=4, min_len=800)
    assert len(bems) >= 2, 'Need >= 2 distinct creature BEMs in Spore_Content.package'
    inst_a, data_a = bems[0]
    inst_b, data_b = bems[1]
    hash_a = f'{fnv(data_a):08X}'
    hash_b = f'{fnv(data_b):08X}'
    print(f'  Collision setup: ID={X:08X} | Host model A ({inst_a:08X} hash={hash_a}) vs Guest colliding model B ({inst_b:08X} hash={hash_b})', flush=True)

    orig_restore = twoinst.restore_creations

    def restore_colliding(guest=True):
        orig_restore(guest)
        # Put model A under X on Host, and model B under THE EXACT SAME X on Guest!
        for d, data in ((lane.HOST_DIR, data_a), (lane.GUEST_DIR, data_b)):
            p = os.path.join(d, 'EditorSaves.package')
            base = os.path.join(fixtures_dir(), 'creations-host.package' if d == lane.HOST_DIR else 'creations-guest.package')
            recs = [r for r in read_pkg(p if os.path.exists(p) else base) if r[2] != X]
            recs.append((BEM, CRT_GROUP, X, data))
            write_pkg(p, recs)

    twoinst.restore_creations = restore_colliding
    try:
        host, guest = start('creature')
    finally:
        twoinst.restore_creations = orig_restore

    try:
        time.sleep(5)
        # Host switches to its own creature X (model A)
        print('  host chooses colliding creature X (model A):', call(host, f'coop.creations choose creature {X:08X}'), flush=True)
        # Guest clears any prior choice / world memory -> should play host/world creature!
        print('  guest unchoose + forget:', call(guest, 'coop.creations unchoose creature'), '|',
              call(guest, 'coop.creations worlds forget'), flush=True)
        time.sleep(10)

        # Case 1: creature.mode=host (Guest MUST display Host's model A, NOT Guest's colliding model B!)
        print('  setting creature.mode host...', flush=True)
        call(host, 'coop.set creature.mode host')
        time.sleep(12)
        h_av, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 4.0:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(4)
        g_av, g_pos, _ = avatar_info(guest)
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        ha_h = model_hash(host, h_av)
        ga_h = model_hash(guest, g_sees_a)
        gb_h = model_hash(guest, g_av)
        hb_h = model_hash(host, h_sees_b)
        mid = [(h_pos[i] + g_pos[i]) * 0.5 for i in range(3)] if (h_pos and g_pos) else h_pos
        is_match = (ha_h == hash_a and ga_h == hash_a and gb_h == hash_a and hb_h == hash_a)
        rec.capture(
            host, guest, 'id_collision_mode_host',
            f'ID COLLISION (X={X:08X}) in creature.mode=host: BOTH Alice & Bob must show Host model A ({hash_a}), NOT Guest colliding model B ({hash_b})!',
            [
                f'Expected Host model A hash={hash_a} (Guest colliding trap B hash={hash_b})',
                f'Alice: H={h_av}({ha_h}) | G_sees_Alice={g_sees_a}({ga_h})',
                f'Bob:   G={g_av}({gb_h}) | H_sees_Bob={h_sees_b}({hb_h})',
            ],
            status='OK' if is_match else 'MISMATCH',
            look_pos=mid, dist=11.0, height=3.8, fov=45.0, look_up=1.3,
        )

        # Case 2: creature.mode=own, guest explicitly chooses own colliding creature X (model B)!
        call(host, 'coop.set creature.mode own')
        time.sleep(5)
        call(guest, f'coop.creations choose creature {X:08X}')
        time.sleep(12)
        h_av, h_pos, _ = avatar_info(host)
        g_av, g_pos, _ = avatar_info(guest)
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        ha_h = model_hash(host, h_av)
        ga_h = model_hash(guest, g_sees_a)
        gb_h = model_hash(guest, g_av)
        hb_h = model_hash(host, h_sees_b)
        mid = [(h_pos[i] + g_pos[i]) * 0.5 for i in range(3)] if (h_pos and g_pos) else h_pos
        is_match2 = (ha_h == hash_a and ga_h == hash_a and gb_h == hash_b and hb_h == hash_b)
        rec.capture(
            host, guest, 'id_collision_both_own',
            f'ID COLLISION (X={X:08X}) in creature.mode=own: Alice=model A ({hash_a}), Bob=model B ({hash_b}) on BOTH screens!',
            [
                f'Alice (want A={hash_a}): H={h_av}({ha_h}) | G_sees_Alice={g_sees_a}({ga_h})',
                f'Bob   (want B={hash_b}): G={g_av}({gb_h}) | H_sees_Bob={h_sees_b}({hb_h})',
            ],
            status='OK' if is_match2 else 'MISMATCH',
            look_pos=mid, dist=11.0, height=3.8, fov=45.0, look_up=1.3,
        )
    finally:
        try:
            call(host, 'coop.set creature.mode own')
            call(host, 'coop.creations unchoose creature')
            call(guest, 'coop.creations unchoose creature')
        except Exception:
            pass


# =====================================================================
# STAGE 4: TRIBE (Together + TRIBE RIVALS HOST OUTFITTER BUG #7!)
# =====================================================================
def run_tribe(rec):
    from coop_tribe_looks import members as tribe_members
    from coop_tribe_outfit import BADGE, DONE, EDITOR, ITEM, ONTO, TAB3, TRIBE, close_planner, drag, mode, open_outfitter
    from coop_tribe_own_species import species as tribe_species

    host, guest = start('tribe')
    try:
        time.sleep(5)
        # Switch to Tribe Rivals and have HOST edit its Tribal Outfitter!
        print('  enabling Tribe Rivals...', flush=True)
        call(host, 'coop.rivals mode tribe rivals')
        wait_until(lambda: 'swapped=1' in call(guest, 'coop.tribe rivals'), 25, 1)
        time.sleep(6)

        h_mems_before = tribe_members(host)
        h_chief_id = next((mid for mid, info in h_mems_before.items() if info.get('player') and info.get('leader')),
                          next((mid for mid, info in h_mems_before.items() if info.get('player')), next(iter(h_mems_before), None)))
        h_key_before, _, _ = tribe_species(host)
        h_key_before = h_key_before or 0
        h_hash_before = model_hash(host, h_key_before, CRT_TYPE, CRT_GROUP) if h_key_before else 'none'

        # Host opens Tribal Outfitter, adds clothing item, clicks Done
        print('  host opening Tribal Outfitter in Tribe Rivals...', flush=True)
        opened = open_outfitter(host)
        wait_until(lambda: mode(host) == EDITOR, 20, 1)
        if mode(host) == EDITOR:
            host.call('wait.frames 100 25000')
            host.call('click %d %d' % TAB3)
            time.sleep(1.5)
            drag(host, ITEM, ONTO)
            time.sleep(1.2)
            host.call('move %d %d' % DONE)
            time.sleep(0.5)
            host.call('click %d %d' % DONE)
            wait_until(lambda: mode(host) == TRIBE, 60, 1)
            time.sleep(4)
            close_planner(host)
        time.sleep(12)

        h_mems = tribe_members(host)
        h_chief = h_mems.get(h_chief_id) or next((v for v in h_mems.values() if v.get('player') and v.get('leader')), None)
        h_pos = h_chief['pos'] if h_chief else None

        # Verify outfit key & model hash via `coop.designs` (Tribal Outfitter updates SpeciesProfile::mModelKey,
        # not cCreatureBase::mSpeciesKey reported by coop.census). In Tribe Rivals, guest applies host's outfit
        # to host's tribe (orig_player_tribe) and keeps guest's own rival player_tribe isolated.
        h_des = call(host, 'coop.designs members')
        g_des = call(guest, 'coop.designs')
        hm = re.search(r'tribe profile \S+ key=([0-9A-Fa-f]{8})/\w+/\w+ model=([0-9A-Fa-f]{8})/([0-9A-Fa-f]{8})/([0-9A-Fa-f]{8})', h_des)
        gm = re.search(r'outfit fix=\d+ applied=(\d+) .*?here=([0-9A-Fa-f]{8}) host=([0-9A-Fa-f]{8})', g_des)
        g_own = re.search(r'tribe profile \S+ key=([0-9A-Fa-f]{8})/', g_des)

        hk = int(hm.group(1), 16) if hm else 0
        h_mod_inst = int(hm.group(2), 16) if hm else 0
        g_applied = int(gm.group(1)) if gm else 0
        g_here = int(gm.group(2), 16) if gm else 0
        g_host_key = int(gm.group(3), 16) if gm else 0
        g_own_key = int(g_own.group(1), 16) if g_own else 0

        h_hash = model_hash(host, h_mod_inst, CRT_TYPE, CRT_GROUP) if h_mod_inst else 'none'
        g_hash = model_hash(guest, g_here, CRT_TYPE, CRT_GROUP) if g_here else 'none'
        ok = (
            h_hash != 'none'
            and h_hash == g_hash
            and hk != 0
            and (hk != h_key_before or h_hash != h_hash_before)
            and g_applied >= 1
            and g_host_key == hk
            and g_own_key != hk
        )
        rec.capture(
            host, guest, 'rivals_host_outfitter',
            'Tribe Rivals: Host edited Tribal Outfitter (added chest leaf) -> Guest applies outfit to Host tribe while keeping Guest rival tribe isolated!',
            [
                f'Outfitter opened={opened} | Host tribe before={h_key_before:08X}({h_hash_before}) -> after={hk:08X} model={h_mod_inst:08X}({h_hash})',
                f'Guest outfit sync: applied={g_applied} host={g_host_key:08X} here={g_here:08X}({g_hash}) | guest own rival tribe={g_own_key:08X}',
            ],
            status='OK' if ok else 'MISMATCH',
            look_pos=h_pos, dist=10.0, height=3.8, fov=45.0, look_up=1.6,
        )
    finally:
        try:
            call(host, 'coop.rivals mode tribe together')
        except Exception:
            pass


# =====================================================================
# STAGE 5: CIVILIZATION (Host Buildings + Land/Sea/Air Vehicles + Civ Rivals)
# =====================================================================
def run_civ(rec):
    from coop_civ import civ as civ_parse
    from coop_nest_species import fixtures_dir, read_pkg, write_pkg

    XB = 0x2903A649  # colliding building ID
    XV = 0x2903A651  # colliding vehicle ID
    b_bems = content_bems(BLD_GROUP, count=2, min_len=400)
    v_bems = content_bems(VEH_GROUP, count=2, min_len=400)
    bh_a, bh_b = f'{fnv(b_bems[0][1]):08X}', f'{fnv(b_bems[1][1]):08X}'
    vh_a, vh_b = f'{fnv(v_bems[0][1]):08X}', f'{fnv(v_bems[1][1]):08X}'

    orig_restore = twoinst.restore_creations

    def restore_civ_colliding(guest=True):
        orig_restore(guest)
        for d, bd, vd in ((lane.HOST_DIR, b_bems[0][1], v_bems[0][1]),
                          (lane.GUEST_DIR, b_bems[1][1], v_bems[1][1])):
            p = os.path.join(d, 'EditorSaves.package')
            base = os.path.join(fixtures_dir(), 'creations-host.package' if d == lane.HOST_DIR else 'creations-guest.package')
            recs = [r for r in read_pkg(p if os.path.exists(p) else base) if r[2] not in (XB, XV)]
            recs.append((BEM, BLD_GROUP, XB, bd))
            recs.append((BEM, VEH_GROUP, XV, vd))
            write_pkg(p, recs)

    twoinst.restore_creations = restore_civ_colliding
    try:
        host, guest = start('civ_npc')
    finally:
        twoinst.restore_creations = orig_restore

    try:
        time.sleep(5)
        pol = '800021CA'
        # Set Host's colliding house design XB on both, build a house in city 0
        call(host, f'coop.civ bdesign {pol} house {XB:08X}')
        call(guest, f'coop.civ bdesign {pol} house {XB:08X}')
        time.sleep(2)
        print('  host build house:', call(host, 'coop.civ build 0 house nopay'), flush=True)
        time.sleep(10)

        h_bm = call(host, 'coop.civ bmodels')
        g_bm = call(guest, 'coop.civ bmodels')
        # Find city 0 position
        cities, _ = civ_parse(host)
        c0 = cities[0]['pos'] if 0 in cities else None
        # Check building hashes on city 0 houses
        h_hkeys = re.findall(r'city=0\s+.*noun=018EB106\s+.*model=([0-9A-Fa-f]{8})', h_bm)
        g_hkeys = re.findall(r'city=0\s+.*noun=018EB106\s+.*model=([0-9A-Fa-f]{8})', g_bm)
        h_bh = model_hash(host, h_hkeys[-1], BLD_TYPE, BLD_GROUP) if h_hkeys else 'none'
        g_bh = model_hash(guest, g_hkeys[-1], BLD_TYPE, BLD_GROUP) if g_hkeys else 'none'
        rec.capture(
            host, guest, 'host_colliding_building',
            f'Civ Together: Host custom colliding House A ({bh_a}, NOT Guest trap B {bh_b}) in capital city 0',
            [
                f'Host houses={h_hkeys[-3:]} (last hash={h_bh}) | Guest houses={g_hkeys[-3:]} (last hash={g_bh})',
            ],
            status='OK' if (h_bh == bh_a and g_bh == bh_a) else 'MISMATCH',
            look_pos=c0, dist=28.0, height=16.0, fov=48.0, look_up=3.0, clear=False,
        )

        # Spawn Land (0), Sea (1), and Air (2) vehicles and capture close-ups!
        for loco, lname in ((0, 'land'), (1, 'sea'), (2, 'air')):
            print(f'  host buy {lname}:', call(host, f'coop.civ buy 0 {loco}'), flush=True)
            time.sleep(4)
        time.sleep(5)
        raw_civ = call(host, 'coop.civ')
        vehs_by_loco = {}
        for line in raw_civ.splitlines():
            m = re.match(r'\s+veh #(\d+) \S+ pol=(\w+) owner=(-?\d+) purpose=(\d+) loco=(\d+) sel=(\d+) hp=\S+ pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', line)
            if m and m.group(1) != '0':
                vehs_by_loco[int(m.group(5))] = (int(m.group(1)), [float(m.group(i)) for i in (7, 8, 9)])
        for loco, lname in ((0, 'land'), (1, 'sea'), (2, 'air')):
            if loco in vehs_by_loco:
                vid, vpos = vehs_by_loco[loco]
                rec.capture(
                    host, guest, f'vehicle_{lname}',
                    f'Civ {lname.upper()} vehicle #{vid} close-up: identical model, parts, scale, and paint on both screens',
                    [
                        f'Host vehicle #{vid} loco={loco} ({lname}) pos={vpos}',
                    ],
                    status='CHECK',
                    look_pos=vpos, dist=14.0, height=6.5, fov=45.0, look_up=1.2, clear=False,
                )
    finally:
        pass


# =====================================================================
# STAGE 6: SPACE (Custom UFOs + Space Colony Buildings + Space Rivals Captain!)
# =====================================================================
def run_space(rec):
    from coop_nest_species import fixtures_dir, read_pkg, write_pkg
    from play_space import Player as SpacePlayer

    XU = 0x2903A659  # colliding UFO ID (Host=A, Guest=B)
    u_bems = content_bems(UFO_GROUP, count=3, min_len=400)
    uh_a, uh_b, uh_c = [f'{fnv(u[1]):08X}' for u in u_bems[:3]]

    orig_restore = twoinst.restore_creations

    def restore_space_ufos(guest=True):
        orig_restore(guest)
        # Host gets UFO A under XU; Guest gets colliding UFO B under XU AND distinct UFO C under XU+1
        for d, entries in (
            (lane.HOST_DIR, [(BEM, UFO_GROUP, XU, u_bems[0][1])]),
            (lane.GUEST_DIR, [(BEM, UFO_GROUP, XU, u_bems[1][1]), (BEM, UFO_GROUP, XU + 1, u_bems[2][1])]),
        ):
            p = os.path.join(d, 'EditorSaves.package')
            base = os.path.join(fixtures_dir(), 'creations-host.package' if d == lane.HOST_DIR else 'creations-guest.package')
            recs = [r for r in read_pkg(p if os.path.exists(p) else base) if r[2] not in (XU, XU + 1)]
            recs.extend(entries)
            write_pkg(p, recs)

    twoinst.restore_creations = restore_space_ufos
    try:
        host, guest = start('space_empire')
    finally:
        twoinst.restore_creations = orig_restore

    try:
        time.sleep(6)
        # Switch Host to UFO A (XU) and Guest to UFO C (XU+1)
        print('  host choose ufo A:', call(host, f'coop.creations choose ufo {XU:08X}'), flush=True)
        print('  guest choose ufo C:', call(guest, f'coop.creations choose ufo {XU + 1:08X}'), flush=True)
        time.sleep(10)

        # Land both on home planet 00460035 so we can photograph BOTH ships AND Space colony buildings!
        stats = {}
        hp = SpacePlayer('host', lane.HOST, 0, 1, time.time() + 900, stats)
        gp = SpacePlayer('guest', lane.GUEST, 1, 2, time.time() + 900, stats)
        hp.land_retry('00460035')
        gp.land_retry('00460035')
        time.sleep(10)

        h_av, h_pos, _ = avatar_info(host)
        g_av, g_pos, _ = avatar_info(guest)
        # Bring guest ship close to host ship so BOTH ships appear in one close-up frame!
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 10.0:.2f} {h_pos[1] + 5.0:.2f} {h_pos[2]:.2f}')
            time.sleep(4)
            g_av, g_pos, _ = avatar_info(guest)
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        ha_h = model_hash(host, h_av, UFO_TYPE, UFO_GROUP) if h_av else 'none'
        ga_h = model_hash(guest, g_sees_a, UFO_TYPE, UFO_GROUP) if g_sees_a else 'none'
        gb_h = model_hash(guest, g_av, UFO_TYPE, UFO_GROUP) if g_av else 'none'
        hb_h = model_hash(host, h_sees_b, UFO_TYPE, UFO_GROUP) if h_sees_b else 'none'

        mid = [(h_pos[i] + g_pos[i]) * 0.5 for i in range(3)] if (h_pos and g_pos) else h_pos
        rec.capture(
            host, guest, 'space_custom_ufos',
            f'Space custom UFOs: Host ship A ({uh_a}) & Guest ship C ({uh_c}) rendered identically on both screens (NOT colliding B {uh_b})',
            [
                f'Host ship:  H={h_av}({ha_h}) vs G_puppet={g_sees_a}({ga_h})',
                f'Guest ship: G={g_av}({gb_h}) vs H_puppet={h_sees_b}({hb_h})',
            ],
            status='OK' if (ha_h == ga_h and hb_h == gb_h and ha_h != 'none') else 'MISMATCH',
            look_pos=mid, dist=24.0, height=10.0, fov=50.0, look_up=0.0, clear=False,
        )

        # Colony buildings check on home planet 00460035
        h_bm = call(host, 'coop.civ bmodels')
        g_bm = call(guest, 'coop.civ bmodels')
        # Find a colony city position via coop.civ scities
        sc_out = call(host, 'coop.civ scities')
        cm = re.search(r's\d+\s+pos=\(\s*(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)\)', sc_out)
        cpos = [float(cm.group(i)) for i in (1, 2, 3)] if cm else h_pos
        rec.capture(
            host, guest, 'space_colony_city',
            'Space colony city buildings on home planet 00460035: identical buildings on both screens',
            [
                f'Host bmodels lines={len(h_bm.splitlines())} | Guest bmodels lines={len(g_bm.splitlines())}',
                f'Sample H: {(h_bm.splitlines()[0] if h_bm else "-")[:90]}',
                f'Sample G: {(g_bm.splitlines()[0] if g_bm else "-")[:90]}',
            ],
            status='CHECK',
            look_pos=cpos, dist=30.0, height=16.0, fov=48.0, look_up=2.0, clear=False,
        )

        # Space Rivals captain overwrite check (Audit Bug #9: own_captain.cpp)
        g_cap_before = call(guest, 'coop.captain')
        call(host, 'coop.rivals mode space rivals')
        time.sleep(10)
        g_cap_after = call(guest, 'coop.captain')
        g_own_cre = creations_list(guest, 'creature')
        rec.capture(
            host, guest, 'space_rivals_captain_check',
            'Space Rivals: own_captain must NOT overwrite Guest Space Rivals empire captain with raw Creature body',
            [
                f'Guest captain BEFORE rivals: {g_cap_before.splitlines()[0] if g_cap_before else ""}',
                f'Guest captain AFTER 10s rivals: {g_cap_after.splitlines()[0] if g_cap_after else ""}',
                f'Guest own creatures: {[k for k, _ in g_own_cre[:3]]}',
            ],
            status='CHECK',
        )
    finally:
        try:
            call(host, 'coop.rivals mode space together')
            call(host, 'coop.creations unchoose ufo')
            call(guest, 'coop.creations unchoose ufo')
        except Exception:
            pass


# =====================================================================
# STAGE 7: GALACTIC ADVENTURES (Host & Guest Captains Side-by-Side!)
# =====================================================================
def run_ga(rec):
    # Start both games cleanly in Galaxy Menu using lane.sh (same as coop_adventure_shared.py)
    lane.sh('kill')
    time.sleep(2)
    lane.sh('fixture', 'restore', 'creature', lane.HOST_PROFILE)
    lane.sh('fixture', 'restore', 'creature', lane.GUEST_PROFILE)
    lane.sh('deploy')
    twoinst.restore_creations()
    lane.sh('start', str(lane.HOST), lane.HOST_PROFILE)
    lane.sh('start', str(lane.GUEST), lane.GUEST_PROFILE)
    assert wait_up(lane.HOST, 120) and wait_up(lane.GUEST, 120), 'GA games failed to start'
    host, guest = Console(lane.HOST), Console(lane.GUEST)
    try:
        call(host, f'coop.host {lane.PORT}')
        time.sleep(2)
        call(guest, lane.JOIN)
        wait_until(lambda: 'players=2' in call(host, 'coop.status'), 30, 1)
        call(host, 'coop.adventure place 0ADF0E01')
        call(guest, 'coop.adventure place 0ADF0E01')

        p_h = subprocess.Popen([sys.executable, os.path.join(HERE, 'adventure_start.py'), '-i', str(lane.HOST)])
        assert wait_until(lambda: 'Scenario' in call(host, 'game.mode'), 90, 2), 'Host failed to enter adventure'
        p_h.wait(timeout=30)
        p_g = subprocess.Popen([sys.executable, os.path.join(HERE, 'adventure_start.py'), '-i', str(lane.GUEST)])
        assert wait_until(lambda: 'Scenario' in call(guest, 'game.mode'), 90, 2), 'Guest failed to enter adventure'
        p_g.wait(timeout=30)
        # Dismiss intro card (Enter)
        for c in (host, guest):
            call(c, 'key 0x0D')
        time.sleep(8)

        h_av, h_pos, _ = avatar_info(host)
        if h_pos:
            call(guest, f'coop.tp {h_pos[0] + 3.5:.2f} {h_pos[1]:.2f} {h_pos[2]:.2f}')
            time.sleep(4)
        g_av, g_pos, _ = avatar_info(guest)
        h_sees_b = partner_species(host, 1)
        g_sees_a = partner_species(guest, 0)
        ha_h = model_hash(host, h_av)
        ga_h = model_hash(guest, g_sees_a)
        gb_h = model_hash(guest, g_av)
        hb_h = model_hash(host, h_sees_b)
        mid = [(h_pos[i] + g_pos[i]) * 0.5 for i in range(3)] if (h_pos and g_pos) else h_pos
        rec.capture(
            host, guest, 'ga_captains_side_by_side',
            'Galactic Adventures: Host & Guest captains side-by-side at 1.0x scale with exact models & gear on both screens',
            [
                f'Host captain:  H={h_av}({ha_h}) vs G_puppet={g_sees_a}({ga_h})',
                f'Guest captain: G={g_av}({gb_h}) vs H_puppet={h_sees_b}({hb_h})',
            ],
            status='OK' if (ha_h == ga_h and hb_h == gb_h and ha_h != 'none') else 'MISMATCH',
            look_pos=mid, dist=10.0, height=3.5, fov=45.0, look_up=1.3, clear=False,
        )
    finally:
        lane.sh('kill')


# =====================================================================
# STAGE 8: HOST-IN-EDITOR LIVE GAMEPLAY (NPC AI + DAMAGE NOT FROZEN!)
# =====================================================================
def run_editor_play(rec):
    """Verify BUG-1630: while Host is in Creature Editor, Guest hands NPCs over to local AI
    (not frozen proxies!), NPCs move/react, and damage registers locally."""
    host, guest = start('creature')
    try:
        time.sleep(6)
        # Host opens Creature Editor
        print('  host opening Creature Editor...', flush=True)
        call(host, 'coop.vote evolve')
        wait_until(lambda: 'Editor' in call(host, 'game.mode'), 25, 1)
        time.sleep(6)  # past the 1.5 s editor-away delay

        g_st = call(guest, 'coop.status')
        g_npc = call(guest, 'coop.npc')
        away_on = 'host_away=1' in g_st
        # Measure local NPC movement over 5 s on Guest while Host sits in Editor!
        rows0 = sv.parse_census(call(guest, 'coop.census creatures'))
        time.sleep(5)
        rows1 = sv.parse_census(call(guest, 'coop.census creatures'))
        # Match nearest creatures between t0 and t1 to verify real local AI movement
        moved = 0
        for r0 in rows0:
            if r0['key'].upper() == avatar_info(guest)[0]:
                continue
            dists = [math.dist(r0['pos'], r1['pos']) for r1 in rows1 if r1['key'] == r0['key']]
            if dists:
                dmin = min(dists)
                if 0.3 < dmin < 25.0:
                    moved += 1
        # Check proxy count vs local_alive in coop.npc
        m_px = re.search(r'proxies=(\d+)', g_npc)
        m_loc = re.search(r'local(?:_alive)?=(\d+)', g_npc)
        px_n = int(m_px.group(1)) if m_px else -1
        loc_n = int(m_loc.group(1)) if m_loc else len(rows1)
        h_mode = call(host, 'game.mode')

        ok = away_on and ('Editor' in h_mode) and (px_n == 0 or moved >= 1) and len(rows1) >= 2
        rec.capture(
            host, guest, 'host_in_editor_guest_live',
            'While Host is in Creature Editor: Guest has host_away=1, proxies=0, local NPCs alive and moving!',
            [
                f'Host mode={h_mode} | Guest host_away={away_on} | proxies={px_n} local_creatures={len(rows1)} moved_in_5s={moved}',
                f'Guest coop.npc: {(g_npc.splitlines()[0] if g_npc else "")[:140]}',
            ],
            status='OK' if ok else 'MISMATCH',
        )

        # Host exits Editor (Cancel red X at 1383 1062 or Done at 1416 1062)
        call(host, 'click 1383 1062')
        time.sleep(2)
        if 'Editor' in call(host, 'game.mode'):
            call(host, 'click 1416 1062')
        wait_until(lambda: 'Creature' in call(host, 'game.mode'), 45, 1)
        time.sleep(8)
        g_st2 = call(guest, 'coop.status')
        g_npc2 = call(guest, 'coop.npc')
        ok2 = ('host_away=0' in g_st2) and ('together 1 1' in call(host, 'coop.status'))
        rec.capture(
            host, guest, 'after_host_editor_return',
            'After Host exits Creature Editor: Guest cleanly resumes mirroring Host NPCs (host_away=0, 0 faults)',
            [
                f'Guest host_away=0: {"host_away=0" in g_st2} | Host together 1 1: {"together 1 1" in call(host, "coop.status")}',
                f'Guest coop.npc: {(g_npc2.splitlines()[0] if g_npc2 else "")[:140]}',
            ],
            status='OK' if ok2 else 'MISMATCH',
        )
    finally:
        pass


STAGES = {
    'cell': run_cell,
    'creature': run_creature,
    'creature_collision': run_creature_collision,
    'tribe': run_tribe,
    'civ': run_civ,
    'space': run_space,
    'ga': run_ga,
    'editor_play': run_editor_play,
}


def main():
    from sporectl import Console

    ap = argparse.ArgumentParser()
    ap.add_argument('--stage', required=True, choices=list(STAGES.keys()))
    ap.add_argument('--out-dir', required=True)
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    rec = AuditRecorder(a.stage, a.out_dir)
    print(f'=== Visual Creation Fidelity Audit: {a.stage} (lane {lane.LANE}) ===', flush=True)
    exc = None
    try:
        STAGES[a.stage](rec)
    except Exception as e:
        exc = e
        import traceback
        traceback.print_exc()
    finally:
        rec.save()

    ck = twoinst.Checks()
    ck(exc is None, f'visual audit ran without exception ({exc})')
    ck(bool(rec.records), f'captured {len(rec.records)} visual audit sheet(s)')
    for r in rec.records:
        ck(r.get('status') != 'MISMATCH', f'{r["name"]}: {r["expect"]}')
    ck.faults(host=Console(lane.HOST), guest=Console(lane.GUEST))
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
