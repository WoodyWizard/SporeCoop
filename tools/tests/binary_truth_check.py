#!/usr/bin/env python3
"""BUG-1873: Binary-truth regression guard (anti-tautological check against SporeApp.exe and Data/*.package).

Verifies C++ enum/table mappings in:
  - mods/coop/social_logic.h        (Creature social kinds 1..4: Sing/Dance/Charm/Pose)
  - mods/coop/cell_rivals_logic.h   (Cell part slots 0..12 vs SporeApp.exe .rdata 0x01483DD8)
  - mods/coop/space_logic.h         (Space badge events vs 0x00FE5440 & tool gifting kAlwaysDeny)
  - mods/coop/tribe_rivals_logic.h  (Tribe rack labels, linked abilities and draft fallback)
  - mods/coop/civ_rivals_logic.h    (Civ superweapons vs SporeApp.exe .rdata 0x01469290, incl. Static Bomb = 9)
  - mods/coop/creations.cpp, mods/coop/creature_rivals.cpp, mods/coop/species_line_core.h
                                    (Creature combat/social types 0x1E..0x25 & +0x3C magnitude -> level 1..5)
  - mods/coop/adventure.cpp         (GA captain abilities: no 0x1D Scan / 0x3B Stone Axes; keep 0x31, 0x4B, 0x55)
  - mods/coop/history_logic.h       (.rdata 0x013F3DF0 SpaceArchetype_FromTraits comment)
  - mods/coop/tribe_abilities.cpp   (cTribeHut::mpTribe +0x230 and SocialSession state +0x04, BUG-2004)
  - data/symbols/march2017_dc04aee5.sym (cScenarioData::GetMarkerForObject = 0x00F3DB10, BUG-2004)

Runs in two layers:
  1. Whenever a local Spore install is present (SPORE_DIR env var or main checkout parent containing
     SporebinEP1/SporeApp.exe and Data/PatchData.package), extracts live binary tables directly from
     SporeApp.exe and .package DBPF/PROP files and asserts they match our pinned ground truth.
  2. Always verifies every C++ source file against the ground-truth tables so GitHub Actions CI
     (without SporeApp.exe) catches any regression immediately.

Exit 0 on pass, exit 1 on mismatch.
"""
import os
import re
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
COOP = os.path.join(ROOT, 'mods', 'coop')

# ---------------- Pinned binary-extracted ground-truth tables ----------------
# Extracted from GOG 2024 SporeApp.exe + Data/PatchData.package + DataEP1/Spore_EP1_Data.package.

# SporeApp.exe .rdata @ 0x01483DD8: 12 (slot_id, part_hash) pairs for cCellSerializableData +0x34.
PINNED_CELL_PARTS_RDATA = [
    (11, 0x3824091B),  # Eyes (Eyespot / Button Eye / Beady Eye share slot 11)
    (11, 0x026D3C30),
    (11, 0x5683C01E),
    (6, 0x2FC35736),   # Electric
    (5, 0xBAAFF976),   # Poison
    (7, 0x2A889977),   # Spike
    (8, 0x12599FD4),   # Cilia
    (10, 0x7DD30832),  # Jet
    (9, 0x35916FD9),   # Flagella
    (4, 0x64028FE0),   # Proboscis
    (2, 0x2494A726),   # Jaw
    (3, 0xA1C47665),   # Filter Mouth
]
PINNED_CELL_SLOT_KEYWORDS = {
    2: ('jaw',),
    3: ('filter',),
    4: ('proboscis',),
    5: ('poison',),
    6: ('electric',),
    7: ('spike',),
    8: ('cilia',),
    9: ('flagella',),
    10: ('jet',),
    11: ('eye',),
}
PINNED_CELL_UNUSED_SLOTS = (0, 1, 12)

# SporeApp.exe .rdata @ 0x01469290: 12 (prop_hash, flag) pairs for Civ superweapons 0..11.
PINNED_CIV_SW_RDATA = [
    (0x2CDBD6A1, 0x00000000),  # 0: Mighty Bomb (hostile targeted)
    (0x008226D0, 0x00000000),  # 1: Gadget Bomb (hostile targeted)
    (0x36213C6A, 0x00000000),  # 2: ICBM (global)
    (0x045CDF1A, 0x00000000),  # 3: Healing Aura (friendly)
    (0xFD05AB6D, 0xFFFFFFFF),  # 4: Black Cloud (hostile targeted)
    (0x81299805, 0xFFFFFFFF),  # 5: Fanatical Uprising (global)
    (0x3221E759, 0x00000000),  # 6: Bribe Bomb (hostile targeted)
    (0x08A91F1E, 0x00000000),  # 7: Ad Blitz (hostile targeted)
    (0xFC716A94, 0xFFFFFFFF),  # 8: Global Merger (global)
    (0xC0617B2F, 0xFFFFFFFF),  # 9: Static Bomb (hostile targeted disable)
    (0x0756D422, 0x00000000),  # 10: Invulnerability (friendly)
    (0x4A78672C, 0x00000000),  # 11: Diplo Dervish (friendly)
]
PINNED_CIV_SW_GLOBAL = {2, 5, 8}
PINNED_CIV_SW_HOSTILE_TARGETED = {0, 1, 4, 6, 7, 9}
PINNED_CIV_SW_FRIENDLY = {3, 10, 11}

# SporeApp.exe .rdata @ 0x013F3DF0: first 4 entries of SpaceArchetype_FromTraits (Wanderer at (0,0,0,0)).
PINNED_HISTORY_TABLE_VA = 0x013F3DF0
PINNED_HISTORY_HEAD = [0xA5656E84, 0xD9C806E4, 0xB7CB9F7A, 0xCF6C2AB4]

# Data/PatchData.package group 0xD2FCB262: Creature social kinds 1..4 (AbilityBar_Column 0x00D48FA0).
# kind 1 -> col 0 -> 0x25 Sing; kind 2 -> col 1 -> 0x22 Dance; kind 3 -> col 2 -> 0x24 Charm; kind 4 -> col 3 -> 0x23 Pose.
PINNED_SOCIAL_KINDS = {
    1: (0x25, 'Sing'),
    2: (0x22, 'Dance'),
    3: (0x24, 'Charm'),
    4: (0x23, 'Pose'),
}

# Data/PatchData.package group 0xD2FCB262 + child group 0xDD91AC58: prop 0x01B8346A (+0x3C) Lv1..5 magnitudes.
PINNED_ABILITY_MAGS = {
    0x1E: ('Bite', [1.0, 1.5, 2.0, 2.5, 3.0]),
    0x1F: ('Charge', [1.0, 1.5, 2.0, 2.5, 3.0]),
    0x20: ('Spit', [0.5, 1.0, 1.5, 2.0, 2.5]),
    0x21: ('Strike', [3.0, 4.5, 6.0, 8.0, 9.0]),
    0x22: ('Dance', [1.0, 2.0, 3.0, 4.0, 5.0]),
    0x23: ('Pose', [1.0, 2.0, 3.0, 4.0, 5.0]),
    0x24: ('Charm', [1.0, 2.0, 3.0, 4.0, 5.0]),
    0x25: ('Sing', [1.0, 2.0, 3.0, 4.0, 5.0]),
}

# Space cBadgeManager event IDs (0x00FE5440):
# 0x07=Gopher, 0x08=Cleaner, 0x09=Eco Hero, 0x0A=Zoologist MUST be syncable;
# 0x0C=BadgePoints, 0x0E=Missions, 0x19=Trade Routes, 0x1A=Systems Bought, 0x1B=Planets Conquered, 0x1D=Joker MUST be blocked.
PINNED_SPACE_BADGE_MUST_ALLOW = {0x07, 0x08, 0x09, 0x0A}
PINNED_SPACE_BADGE_MUST_BLOCK = {0x0C, 0x0E, 0x19, 0x1A, 0x1B, 0x1D}

# Normal buyable Space ammo consumables that MUST NOT be in kAlwaysDeny (BUG-1870).
PINNED_SPACE_BUYABLE_CONSUMABLES = {
    0x957260CE, 0x6A913B86, 0xE463F2FC, 0xBDE7AB7E, 0xF5B4B113, 0xB1C81165, 0x1E180798,
    0x45C3D5E9, 0x4E71BFA6, 0xF06A8152, 0x3AAB4C0E, 0x405DC1DF, 0xCACA744A, 0x39D77A0C,
}


# ---------------- Live PE + DBPF/PROP readers (used when local Spore install is present) ----------------

def _pe_sections(exe_bytes):
    pe_off = struct.unpack_from('<I', exe_bytes, 0x3C)[0]
    num_sec = struct.unpack_from('<H', exe_bytes, pe_off + 6)[0]
    opt_sz = struct.unpack_from('<H', exe_bytes, pe_off + 20)[0]
    img_base = struct.unpack_from('<I', exe_bytes, pe_off + 24 + 28)[0]
    sec_off = pe_off + 24 + opt_sz
    out = []
    for i in range(num_sec):
        o = sec_off + i * 40
        vsz, va, rsz, roff = struct.unpack_from('<IIII', exe_bytes, o + 8)
        out.append((img_base + va, vsz, roff, rsz))
    return out


def _va_to_off(secs, va):
    for sva, vsz, roff, rsz in secs:
        if sva <= va < sva + max(vsz, rsz):
            return roff + (va - sva)
    raise ValueError(f'VA 0x{va:08X} outside PE sections')


def _refpack(d):
    if len(d) < 5 or d[1] != 0xFB:
        return d
    flags = d[0]
    p = 6 if (flags & 0x80) else 5
    out = bytearray()
    while p < len(d):
        b0 = d[p]
        if b0 < 0x80:
            b1 = d[p + 1]
            p += 2
            plain = b0 & 3
            n = ((b0 & 0x1C) >> 2) + 3
            off = ((b0 & 0x60) << 3) + b1 + 1
        elif b0 < 0xC0:
            b1, b2 = d[p + 1], d[p + 2]
            p += 3
            plain = (b1 & 0xC0) >> 6
            n = (b0 & 0x3F) + 4
            off = ((b1 & 0x3F) << 8) + b2 + 1
        elif b0 < 0xE0:
            b1, b2, b3 = d[p + 1], d[p + 2], d[p + 3]
            p += 4
            plain = b0 & 3
            n = ((b0 & 0x0C) << 6) + b3 + 5
            off = ((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1
        elif b0 < 0xFC:
            plain = ((b0 & 0x1F) << 2) + 4
            n = 0
            off = 0
            p += 1
        else:
            plain = b0 & 3
            p += 1
            out += d[p:p + plain]
            break
        out += d[p:p + plain]
        p += plain
        for _ in range(n):
            out.append(out[-off])
    return bytes(out)


def _dbpf_iter(path, groups, resource_type=0x00B1B104, instances=None):
    with open(path, 'rb') as f:
        hdr = f.read(96)
        if hdr[:4] != b'DBPF':
            raise ValueError(f'{path}: not a DBPF package')
        count = struct.unpack_from('<I', hdr, 36)[0]
        isize = struct.unpack_from('<I', hdr, 44)[0]
        ioff = struct.unpack_from('<I', hdr, 64)[0]
        f.seek(ioff)
        ix = f.read(isize)
        flags = struct.unpack_from('<I', ix, 0)[0]
        p = 4
        const = {}
        for i, name in enumerate(('type', 'group', 'unk')):
            if flags & (1 << i):
                const[name] = struct.unpack_from('<I', ix, p)[0]
                p += 4
        want = []
        for _ in range(count):
            e = {}
            for name in ('type', 'group', 'unk'):
                if name in const:
                    e[name] = const[name]
                else:
                    e[name] = struct.unpack_from('<I', ix, p)[0]
                    p += 4
            inst, off, csize, size = struct.unpack_from('<IIII', ix, p)
            p += 16
            comp = struct.unpack_from('<H', ix, p)[0]
            p += 4
            if e['type'] == resource_type and e['group'] in groups and (instances is None or inst in instances):
                want.append((e['group'], inst, off, csize & 0x7FFFFFFF, comp))
        for grp, inst, off, csize, comp in want:
            f.seek(off)
            raw = f.read(csize)
            yield grp, inst, (_refpack(raw) if comp == 0xFFFF else raw)


def _parse_prop(d):
    n = struct.unpack_from('>I', d, 0)[0]
    p = 4
    out = {}
    for _ in range(n):
        if p + 8 > len(d):
            break
        pid, t, fl = struct.unpack_from('>IHH', d, p)
        p += 8
        if fl & 0x30:
            cnt, isz = struct.unpack_from('>II', d, p)
            p += 8
            if t in (0x12, 0x13):
                w = 2 if t == 0x13 else 1
                vals = []
                for _i in range(cnt):
                    ln = struct.unpack_from('>I', d, p)[0]
                    p += 4
                    vals.append(d[p:p + ln * w].decode('utf-16-le' if t == 0x13 else 'latin1', 'replace'))
                    p += ln * w
                out[pid] = vals
            else:
                if t == 0x22 and cnt == 1 and isz == 0x208:
                    out[pid] = struct.unpack_from('<II', d, p)  # locale table and string ID
                p += cnt * isz
        else:
            if t in (0x12, 0x13):
                ln = struct.unpack_from('>I', d, p)[0]
                p += 4
                w = 2 if t == 0x13 else 1
                out[pid] = d[p:p + ln * w].decode('utf-16-le' if t == 0x13 else 'latin1', 'replace')
                p += ln * w
            elif t == 0x01:
                out[pid] = d[p]
                p += 1
            elif t == 0x09:
                out[pid] = struct.unpack_from('>i', d, p)[0]
                p += 4
            elif t == 0x0A:
                out[pid] = struct.unpack_from('>I', d, p)[0]
                p += 4
            elif t == 0x0D:
                out[pid] = struct.unpack_from('>f', d, p)[0]
                p += 4
            elif t == 0x20:
                out[pid] = struct.unpack_from('<III', d, p)
                p += 16
            elif t == 0x22:
                p += 0x208
            elif t == 0x30:
                p += 8
            elif t in (0x31, 0x32, 0x33, 0x34):
                p += 16
            elif t == 0x38:
                p += 56
            elif t == 0x39:
                p += 24
            else:
                break
    return out


# BUG-1969: specialized tool -> (English name, ability type, internal name).
# Do not infer this from the display order, old tickets or the PROP fallback text (e.g. "Aerophone").
TRIBE_TOOL_ABILITIES = {
    1: ('Flaming Torches', 0x3A, 'Tribe Hunt'),
    2: ('Stone Axes', 0x3B, 'Tribe Hunt'),
    3: ('Throwing Spears', 0x2B, 'Tribe Hunt'),
    4: ('Wooden Horns', 5, 'Tribe Social Horn'),
    5: ('Maracas', 6, 'Tribe Social Maraca'),
    6: ('Didgeridoos', 7, 'Tribe Social Didgeridoo'),
}


def _check_tribe_tool_abilities(spore_dir, racks, abilities, errors):
    path = os.path.join(spore_dir, 'Data', 'Locale', 'en-us', 'Text.package')
    strings = {}
    has_locale = os.path.isfile(path)
    if has_locale:
        for _, table, data in _dbpf_iter(path, {0x02FABF01}, 0x02FAC0B6, {0x5D770F10, 0x7153BBB1}):
            text = data.decode('utf-16' if data.startswith(b'\xff\xfe') else 'utf-8-sig')
            for key, name in re.findall(r'^0x([a-fA-F0-9]+)[\t ]+(.+)$', text, re.M):
                strings[table, int(key, 16)] = name.strip()
    for tool, (label, kind, internal) in TRIBE_TOOL_ABILITIES.items():
        rack = racks.get(tool, {})
        key = rack.get(0x051CDDBC)
        linked = isinstance(key, tuple) and len(key) == 3 and key[2] == 0xC85C1F8B
        ability = abilities.get(key[0], {}) if linked else {}
        actual = ability.get(0x01BA8C38), ability.get(0x00B2CCCA)
        if actual != (kind, internal):
            errors.append(f'PatchData tool {tool}: linked ability {actual}, expected {(kind, internal)}')
        if has_locale:
            labels = strings.get(rack.get(0x8F6FC401)), strings.get(ability.get(0x01B7C544))
            if labels != (label, label):
                errors.append(f'Text.package tool {tool}: rack and ability {labels}, expected {label!r}')


def verify_live_spore_install(spore_dir, errors):
    exe_path = os.path.join(spore_dir, 'SporebinEP1', 'SporeApp.exe')
    patch_pkg = os.path.join(spore_dir, 'Data', 'PatchData.package')
    ep1_pkg = os.path.join(spore_dir, 'DataEP1', 'Spore_EP1_Data.package')
    if not (os.path.isfile(exe_path) and os.path.isfile(patch_pkg)):
        return False

    with open(exe_path, 'rb') as f:
        exe = f.read()
    secs = _pe_sections(exe)

    def u32(va):
        return struct.unpack_from('<I', exe, _va_to_off(secs, va))[0]

    # DecodePNG loads arg 3 after 0xb8 bytes of locals and four pushes, then
    # hands ownership to the caller via *outStream when non-null.
    if u32(0x005FC32E) != 0xD424848B or u32(0x005FC341) & 0xFFFF != 0x3089:
        errors.append('DecodePNG stream output no longer matches the pinned EP1 instructions')

    # 1. Cell parts @ 0x01483DD8
    live_cell = [(u32(0x01483DD8 + i * 8), u32(0x01483DD8 + i * 8 + 4)) for i in range(12)]
    if live_cell != PINNED_CELL_PARTS_RDATA:
        errors.append(f'SporeApp.exe 0x01483DD8 mismatch: got {live_cell}, expected pinned {PINNED_CELL_PARTS_RDATA}')

    # 2. Civ superweapons @ 0x01469290
    live_civ = [(u32(0x01469290 + i * 8), u32(0x01469290 + i * 8 + 4)) for i in range(12)]
    if live_civ != PINNED_CIV_SW_RDATA:
        errors.append(f'SporeApp.exe 0x01469290 mismatch: got {live_civ}, expected pinned {PINNED_CIV_SW_RDATA}')

    # 3. History archetype table @ 0x013F3DF0
    live_hist = [u32(PINNED_HISTORY_TABLE_VA + i * 4) for i in range(4)]
    if live_hist != PINNED_HISTORY_HEAD:
        errors.append(f'SporeApp.exe 0x{PINNED_HISTORY_TABLE_VA:08X} mismatch: got {live_hist}')

    # 3b. Consequence ability cache property keys in 0x00D1F400 (BUG-1857 / BUG-1875)
    for va, want, label in (
        (0x00D1F459, 0x05FF7BAF, 'Tribe consequence cache lo32'),
        (0x00D1F461, 0x05FF7BB6, 'Tribe consequence cache hi32'),
        (0x00D1F490, 0x05FF7927, 'Creature consequence cache lo32'),
        (0x00D1F498, 0x05FF7928, 'Creature consequence cache hi32'),
    ):
        got = u32(va)
        if got != want:
            errors.append(f'SporeApp.exe 0x{va:08X} ({label}) mismatch: got 0x{got:08X}, expected 0x{want:08X}')

    # 4. PatchData.package (and Spore_EP1_Data.package if present): 0xD2FCB262 & 0xDD91AC58 & 0xC85C1F8B
    pkgs = [patch_pkg]
    if os.path.isfile(ep1_pkg):
        pkgs.append(ep1_pkg)
    base_by_type = {}
    base_by_inst = {}
    children_by_parent = {}
    scan_name = None
    tribe_3b_names = set()
    racks, abilities = {}, {}
    for pkg in pkgs:
        for grp, inst, blob in _dbpf_iter(pkg, {0xD2FCB262, 0xDD91AC58, 0xC85C1F8B, 0x04292F52}):
            pr = _parse_prop(blob)
            ab_type = pr.get(0x01BA8C38)
            name = pr.get(0x00B2CCCA, '')
            if grp == 0xD2FCB262 and isinstance(ab_type, int):
                base_by_type[ab_type] = (inst, name)
                base_by_inst[inst] = (ab_type, name)
            elif grp == 0xDD91AC58:
                if ab_type == 0x1D and isinstance(name, str):
                    scan_name = name
                par = pr.get(0x00B2CCCB)
                dmg = pr.get(0x01B8346A)
                if isinstance(par, tuple) and par and isinstance(dmg, float):
                    children_by_parent.setdefault(par[0], {})[inst] = round(dmg, 3)
            elif grp == 0xC85C1F8B:
                abilities[inst] = pr
                if ab_type == 0x3B and isinstance(name, str) and name:
                    tribe_3b_names.add(name)
            elif grp == 0x04292F52 and 0x04294750 in pr:
                racks[pr[0x04294750]] = pr

    _check_tribe_tool_abilities(spore_dir, racks, abilities, errors)

    for kind, (ab_type, exp_name) in PINNED_SOCIAL_KINDS.items():
        got = base_by_type.get(ab_type)
        if not got or got[1] != exp_name:
            errors.append(f'PatchData 0xD2FCB262 social kind {kind} (0x{ab_type:02X}): got {got}, expected {exp_name!r}')

    for ab_type, (exp_name, exp_mags) in PINNED_ABILITY_MAGS.items():
        got = base_by_type.get(ab_type)
        if not got or got[1] != exp_name:
            errors.append(f'PatchData 0xD2FCB262 ability 0x{ab_type:02X}: got {got}, expected {exp_name!r}')
            continue
        mags = sorted(children_by_parent.get(got[0], {}).values())
        if mags != exp_mags:
            errors.append(f'PatchData 0xDD91AC58 ability 0x{ab_type:02X} ({exp_name}) mags: got {mags}, expected {exp_mags}')

    if scan_name != 'Scan':
        errors.append(f'PatchData 0x1D expected Scan, got {scan_name!r}')
    if not tribe_3b_names:
        errors.append('PatchData 0x3B expected Tribal weapon ability in group 0xC85C1F8B')
    if os.path.isfile(ep1_pkg):
        for ab_type, exp_name in ((0x49, 'MindMeld'), (0x4B, 'Freeze'), (0x55, 'StunningDance')):
            got = base_by_type.get(ab_type)
            if not got or got[1] != exp_name:
                errors.append(f'EP1 0xD2FCB262 ability 0x{ab_type:02X}: got {got}, expected {exp_name!r}')
    return True


# ---------------- C++ source file parsing helpers ----------------

def _read(rel):
    with open(os.path.join(COOP, rel), 'r', encoding='utf-8') as f:
        return f.read()


def _strip_comments(src):
    src = re.sub(r'/\*.*?\*/', '', src, flags=re.S)
    src = re.sub(r'//[^\n]*', '', src)
    return src


def _extract_func(src, name_re):
    m = re.search(name_re + r'\s*\([^)]*\)[^{]*\{', src)
    if not m:
        return None
    i = m.end()
    depth = 1
    while i < len(src) and depth > 0:
        c = src[i]
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
        i += 1
    return src[m.start():i]


def check_social_logic(errors):
    body = _extract_func(_read('social_logic.h'), r'inline\s+const\s+char\*\s+social_kind_name')
    if not body:
        errors.append('social_logic.h: social_kind_name() not found')
        return
    clean = _strip_comments(body)
    got = {}
    for m in re.finditer(r'case\s+(\d+)\s*:\s*return\s+"([^"]+)"', clean):
        got[int(m.group(1))] = m.group(2)
    expected = {k: name for k, (_, name) in PINNED_SOCIAL_KINDS.items()}
    if got != expected:
        errors.append(f'social_logic.h: social_kind_name() mismatch: got {got}, expected {expected}')


def check_cell_rivals_logic(errors):
    body = _extract_func(_read('cell_rivals_logic.h'), r'inline\s+const\s+PartDesc&\s+part_desc')
    if not body:
        errors.append('cell_rivals_logic.h: part_desc() not found')
        return
    clean = _strip_comments(body)
    got = {}
    for m in re.finditer(r'\{\s*(\d+)\s*,\s*kPart\w+\s*,\s*"([^"]*)"\s*\}', clean):
        got[int(m.group(1))] = m.group(2)
    if len(got) != 13:
        errors.append(f'cell_rivals_logic.h: expected 13 part_desc entries, parsed {len(got)}')
        return
    for slot, keywords in PINNED_CELL_SLOT_KEYWORDS.items():
        name = got.get(slot, '').lower()
        if not any(kw in name for kw in keywords):
            errors.append(
                f'cell_rivals_logic.h: slot {slot} is {got.get(slot)!r}, expected name matching {keywords} '
                f'(SporeApp.exe 0x01483DD8)'
            )
    forbidden_on_unused = ('filter', 'jaw', 'proboscis', 'flagella', 'jet', 'cilia', 'spike', 'poison', 'electric', 'eye')
    for slot in PINNED_CELL_UNUSED_SLOTS:
        name = got.get(slot, '').lower()
        if any(tok in name for tok in forbidden_on_unused):
            errors.append(
                f'cell_rivals_logic.h: unused slot {slot} has active part name {got.get(slot)!r} '
                f'(SporeApp.exe 0x01483DD8)'
            )


def check_space_logic(errors):
    src = _read('space_logic.h')
    # 1. is_syncable_badge_event
    body = _extract_func(src, r'inline\s+bool\s+is_syncable_badge_event')
    if not body:
        errors.append('space_logic.h: is_syncable_badge_event() not found')
    else:
        clean = _strip_comments(body)
        # Extract switch block and find all case labels in blocks that return false
        sw = re.search(r'switch\s*\([^)]*\)\s*\{(.*)\}', clean, flags=re.S)
        if not sw:
            errors.append('space_logic.h: switch missing in is_syncable_badge_event()')
        else:
            blocked = set()
            pending = []
            for tok in re.finditer(r'case\s+(0x[0-9A-Fa-f]+|\d+)u?\s*:|default\s*:|return\s+(true|false)\s*;', sw.group(1)):
                if tok.group(1) is not None:
                    pending.append(int(tok.group(1), 0))
                elif tok.group(2) is not None:
                    if tok.group(2) == 'false':
                        blocked.update(pending)
                    pending.clear()
                else:
                    pending.clear()
            bad_blocked = sorted(PINNED_SPACE_BADGE_MUST_ALLOW & blocked)
            if bad_blocked:
                errors.append(
                    'space_logic.h: is_syncable_badge_event() blocks valid badge events '
                    + ', '.join(f'0x{x:02X}' for x in bad_blocked)
                    + ' (0x07=Gopher, 0x08=Cleaner, 0x09=Eco Hero, 0x0A=Zoologist)'
                )
            missing_blocked = sorted(PINNED_SPACE_BADGE_MUST_BLOCK - blocked)
            if missing_blocked:
                errors.append(
                    'space_logic.h: is_syncable_badge_event() fails to block '
                    + ', '.join(f'0x{x:02X}' for x in missing_blocked)
                )

    # 2. is_gift_denied_tool kAlwaysDeny
    gift_body = _extract_func(src, r'inline\s+bool\s+is_gift_denied_tool')
    if not gift_body:
        errors.append('space_logic.h: is_gift_denied_tool() not found')
    else:
        clean = _strip_comments(gift_body)
        denied = {int(m.group(1), 16) for m in re.finditer(r'0x([0-9A-Fa-f]{8})u?', clean)}
        bad_denied = sorted(PINNED_SPACE_BUYABLE_CONSUMABLES & denied)
        if bad_denied:
            errors.append(
                'space_logic.h: is_gift_denied_tool() denies normal buyable Space consumables: '
                + ', '.join(f'0x{x:08X}' for x in bad_denied)
            )


def check_tribe_rivals_logic(errors):
    src = _read('tribe_rivals_logic.h')
    name_body = _extract_func(src, r'inline\s+const\s+char\*\s+tribe_tool_name')
    if not name_body:
        errors.append('tribe_rivals_logic.h: tribe_tool_name() not found')
    else:
        clean = _strip_comments(name_body)
        names = {int(m.group(1)): m.group(2) for m in re.finditer(r'case\s+(\d+)\s*:\s*return\s+"([^"]+)"', clean)}
        for tool, (label, _, _) in TRIBE_TOOL_ABILITIES.items():
            if names.get(tool) != label:
                errors.append(f'tribe_rivals_logic.h: tool {tool} expected {label}, got {names.get(tool)!r}')

    draft_body = _extract_func(src, r'inline\s+std::vector<rivals::Draft::Item>\s+build_tribe_draft_items')
    if not draft_body:
        errors.append('tribe_rivals_logic.h: build_tribe_draft_items() not found')
    else:
        clean = _strip_comments(draft_body)
        m = re.search(r'if\s*\(\s*mask\s*==\s*0\s*\)\s*mask\s*=\s*([^;]+);', clean)
        if not m:
            errors.append('tribe_rivals_logic.h: fallback mask assignment not found in build_tribe_draft_items()')
        else:
            expr = m.group(1)
            bits = {int(x.group(1)) for x in re.finditer(r'1u?\s*<<\s*(\d+)', expr)}
            if 2 not in bits or 1 in bits:
                errors.append(
                    f'tribe_rivals_logic.h: build_tribe_draft_items() fallback bits {sorted(bits)} '
                    f'must include 2 (Stone Axes) and not 1 (Flaming Torches)'
                )


def check_civ_rivals_logic(errors):
    src = _read('civ_rivals_logic.h')
    glob_body = _extract_func(src, r'inline\s+bool\s+is_global_superweapon')
    if not glob_body:
        errors.append('civ_rivals_logic.h: is_global_superweapon() not found')
    else:
        clean = _strip_comments(glob_body)
        got = {int(m.group(1)) for m in re.finditer(r'sw_type\s*==\s*(\d+)', clean)}
        if got != PINNED_CIV_SW_GLOBAL:
            errors.append(f'civ_rivals_logic.h: is_global_superweapon() got {sorted(got)}, expected {sorted(PINNED_CIV_SW_GLOBAL)}')

    hostile_body = _extract_func(src, r'inline\s+bool\s+is_hostile_targeted_superweapon')
    if not hostile_body:
        errors.append('civ_rivals_logic.h: is_hostile_targeted_superweapon() not found')
    else:
        clean = _strip_comments(hostile_body)
        got = {int(m.group(1)) for m in re.finditer(r'sw_type\s*==\s*(\d+)', clean)}
        if got != PINNED_CIV_SW_HOSTILE_TARGETED:
            errors.append(
                f'civ_rivals_logic.h: is_hostile_targeted_superweapon() got {sorted(got)}, '
                f'expected {sorted(PINNED_CIV_SW_HOSTILE_TARGETED)} (Static Bomb = 9 is hostile disable)'
            )
        if got & PINNED_CIV_SW_FRIENDLY:
            errors.append(f'civ_rivals_logic.h: friendly superweapons in hostile set: {sorted(got & PINNED_CIV_SW_FRIENDLY)}')


def check_creature_starter_tier(errors):
    # 1. creations.cpp: species_profile_exceeds_tier
    cr_body = _extract_func(_read('creations.cpp'), r'static\s+bool\s+species_profile_exceeds_tier')
    if not cr_body:
        errors.append('creations.cpp: species_profile_exceeds_tier() not found')
    else:
        clean = _strip_comments(cr_body)
        if re.search(r'0x3[1-4]u?', clean):
            errors.append('creations.cpp: species_profile_exceeds_tier() still references 0x31..0x34 (Roar/Siren/Flock/Traps) instead of Social 0x22..0x25')
        if '0x22u' not in clean or '0x25u' not in clean:
            errors.append('creations.cpp: species_profile_exceeds_tier() missing Social range 0x22..0x25')
        if 'species_ability_level_from_mag' not in clean:
            errors.append('creations.cpp: species_profile_exceeds_tier() must map +0x3C via species_ability_level_from_mag()')

    # 2. creature_rivals.cpp: inspect_species_profile_stats
    rv_body = _extract_func(_read('creature_rivals.cpp'), r'static\s+bool\s+inspect_species_profile_stats')
    if not rv_body:
        errors.append('creature_rivals.cpp: inspect_species_profile_stats() not found')
    else:
        clean = _strip_comments(rv_body)
        if 'species_ability_level_from_mag' not in clean:
            errors.append('creature_rivals.cpp: inspect_species_profile_stats() must map +0x3C via species_ability_level_from_mag()')

    # 3. species_line_core.h: species_ability_level_from_mag
    sl_body = _extract_func(_read('species_line_core.h'), r'inline\s+int\s+species_ability_level_from_mag')
    if not sl_body:
        errors.append('species_line_core.h: species_ability_level_from_mag() not found')
    else:
        clean = _strip_comments(sl_body)
        for ab in (0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25):
            if f'case 0x{ab:02X}u:' not in clean and f'case 0x{ab:02x}u:' not in clean:
                errors.append(f'species_line_core.h: species_ability_level_from_mag() missing case 0x{ab:02X}u')


def check_adventure_abilities(errors):
    body = _extract_func(_read('adventure.cpp'), r'static\s+bool\s+SK_THISCALL\s+h_CreatureAbilityHit')
    if not body:
        errors.append('adventure.cpp: h_CreatureAbilityHit() not found')
        return
    clean = _strip_comments(body)
    if re.search(r'\b0x1[Dd]u?\b', clean):
        errors.append('adventure.cpp: h_CreatureAbilityHit() still checks 0x1D (Scan is NOT Ally Heal)')
    if re.search(r'\b0x3[Bb]u?\b', clean):
        errors.append('adventure.cpp: h_CreatureAbilityHit() still checks 0x3B (Tribe Stone Axes is NOT Fear/Roar)')
    for tok, label in (('0x1Fu', 'Charge/Knockback'), ('0x31u', 'Raging Roar'), ('0x49u', 'MindMeld'),
                       ('0x4Bu', 'Freeze'), ('0x55u', 'StunningDance')):
        if tok not in clean:
            errors.append(f'adventure.cpp: h_CreatureAbilityHit() missing {tok} ({label})')


def check_history_comment(errors):
    src = _read('history_logic.h')
    if '0x013F3E00' in src:
        errors.append('history_logic.h: still cites wrong .rdata address 0x013F3E00 (true table starts at 0x013F3DF0)')
    if '0x013F3DF0' not in src:
        errors.append('history_logic.h: missing verified .rdata address 0x013F3DF0')
    for tok, label in (
        ('0x05FF7927u', 'kPropCreatureConseqLo'),
        ('0x05FF7928u', 'kPropCreatureConseqHi'),
        ('0x05FF7BAFu', 'kPropTribeConseqLo'),
        ('0x05FF7BB6u', 'kPropTribeConseqHi'),
    ):
        if tok not in src:
            errors.append(f'history_logic.h: missing {label} ({tok})')
    hcpp = _extract_func(_read('history.cpp'), r'static\s+bool\s+invalidate_consequence_ability_cache')
    if not hcpp:
        errors.append('history.cpp: invalidate_consequence_ability_cache() not found')
    else:
        clean = _strip_comments(hcpp)
        for tok in ('kPropCreatureConseqLo', 'kPropCreatureConseqHi', 'kPropTribeConseqLo', 'kPropTribeConseqHi', 'a_BarRebuild'):
            if tok not in clean:
                errors.append(f'history.cpp: invalidate_consequence_ability_cache() missing {tok}')


def check_tribe_abilities_offsets(errors):
    src = _read('tribe_abilities.cpp')
    merge_body = _extract_func(src, r'void\*\s+find_together_social_merge_target')
    if not merge_body:
        errors.append('tribe_abilities.cpp: find_together_social_merge_target() not found')
    else:
        clean = _strip_comments(merge_body)
        if re.search(r'\b0x164u?\b', clean):
            errors.append('tribe_abilities.cpp: find_together_social_merge_target() still uses wrong cTribeHut::mpTribe offset 0x164 (must be 0x230)')
        if not re.search(r'kHutNoun[^\n]*0x230', clean) or not re.search(r'F<void\*>\s*\(\s*target\s*,\s*0x230\s*\)', clean):
            errors.append('tribe_abilities.cpp: find_together_social_merge_target() must read cTribeHut::mpTribe at 0x230 for kHutNoun')

    tick_body = _extract_func(src, r'void\s+tribe_social_host_tick')
    if not tick_body:
        errors.append('tribe_abilities.cpp: tribe_social_host_tick() not found')
    else:
        clean = _strip_comments(tick_body)
        if re.search(r'sess\.ss[^\n]*0x4[Cc]\b', clean):
            errors.append('tribe_abilities.cpp: tribe_social_host_tick() still uses float timer offset 0x4C instead of SocialSession state offset 0x04')
        if not re.search(r'skg::readable\s*\([^;\n]*sess\.ss\s*\+\s*(?:0x0?4|4)\b', clean):
            errors.append('tribe_abilities.cpp: tribe_social_host_tick() must check skg::readable(sess.ss + 0x04, 4)')
        if not re.search(r'F<int>\s*\(\s*sess\.ss\s*,\s*(?:0x0?4|4)\s*\)', clean):
            errors.append('tribe_abilities.cpp: tribe_social_host_tick() must read SocialSession state via F<int>(sess.ss, 0x04)')


def check_decode_png(errors):
    with open(os.path.join(ROOT, 'data', 'symbols', 'overrides_dc04aee5.sym'), encoding='utf-8') as f:
        line = next((line for line in f if line.startswith('App::Thumbnail_cImportExport::DecodePNG=')), '')
    if not re.search(r'=0x005FBB90\b.*\b(?:__)?thiscall bool\([^)]*, IO::IStream\*\* outStream\) ret 0xC\b', line):
        errors.append('DecodePNG: expected a stream output pointer in the last stack slot (ret 0xC)')


def check_march2017_symbols(errors):
    sym_path = os.path.join(ROOT, 'data', 'symbols', 'march2017_dc04aee5.sym')
    with open(sym_path, 'r', encoding='utf-8') as f:
        sym_src = f.read()
    m = re.search(r'^Simulator::cScenarioData::GetMarkerForObject=(0x[0-9A-Fa-f]+)\b', sym_src, re.M)
    if not m:
        errors.append('march2017_dc04aee5.sym: Simulator::cScenarioData::GetMarkerForObject entry not found')
    elif int(m.group(1), 16) != 0x00F3DB10:
        errors.append(
            f'march2017_dc04aee5.sym: Simulator::cScenarioData::GetMarkerForObject={m.group(1)}, expected 0x00F3DB10'
        )


def spore_install_dir(root):
    if os.environ.get('SPORE_DIR'):
        return os.environ['SPORE_DIR']
    parent = os.path.dirname(root)
    complete = (os.path.isfile(os.path.join(parent, 'SporebinEP1', 'SporeApp.exe')) and
                os.path.isfile(os.path.join(parent, 'Data', 'PatchData.package')))
    if complete or not os.path.isfile(os.path.join(root, '.git')):
        return parent
    # Linked checkout. Use the same install as the main tree even for a nested topic branch.
    common = subprocess.run(['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                            cwd=root, capture_output=True, text=True)
    path = common.stdout.strip()
    return os.path.dirname(os.path.dirname(path)) if common.returncode == 0 and path else parent


def main():
    errors = []
    spore_dir = spore_install_dir(ROOT)
    live_ok = verify_live_spore_install(spore_dir, errors)
    if not live_ok and os.environ.get('SPORE_DIR'):
        errors.append('SPORE_DIR must contain SporebinEP1/SporeApp.exe and Data/PatchData.package')

    check_social_logic(errors)
    check_cell_rivals_logic(errors)
    check_space_logic(errors)
    check_tribe_rivals_logic(errors)
    check_civ_rivals_logic(errors)
    check_creature_starter_tier(errors)
    check_adventure_abilities(errors)
    check_history_comment(errors)
    check_tribe_abilities_offsets(errors)
    check_decode_png(errors)
    check_march2017_symbols(errors)

    mode = f'live Spore install ({spore_dir}) + pinned ground truth' if live_ok else 'pinned ground truth (CI mode)'
    if errors:
        print(f'binary_truth_check: FAILED ({len(errors)} error(s), {mode}):', file=sys.stderr)
        for e in errors:
            print(f'  - {e}', file=sys.stderr)
        return 1
    print(f'binary_truth_check: OK ({mode})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
