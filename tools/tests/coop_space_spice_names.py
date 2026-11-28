#!/usr/bin/env python3
"""Space: deterministic planet spice types and planet names across Host and Guest (BUG-1615, GitHub #224).

1. Two games connect in Space (`space_empire`).
2. Pick two ungenerated (`planets == none`) unvisited free stars A and B.
3. Host jumps to A while Guest jumps to B first (advancing global RNG and used-names differently),
   then Host jumps to B and Guest jumps to A.
4. Compare `coop.space planets <StarID>` on Host and Guest for both stars:
   - identical PlanetIDs, kinds, spice keys (non-zero on terrestrial planets), and planet names;
   - `spices_seeded > 0` and `names_seeded > 0` on both Host and Guest;
   - zero faults.

  SPORE_LANE=4 python3 tools/tests/coop_space_spice_names.py
"""
import re
import time

from coop_space_jump import arrived, settle, sp
from twoinst import Checks, start


def fresh_ungenerated(con, n=60):
    out = sp(con, 'empire', 'near', n)
    found = []
    for m in re.finditer(
        r'^free ([0-9A-F]{8}) pol=\S+ d=\S+ contact=0 flags=\S+ visited=0 planets=0\b', out, re.M
    ):
        found.append(int(m.group(1), 16))
    return found


def parse_detail(raw):
    out = []
    if not raw or raw in ('none', 'no such star'):
        return out
    for tok in raw.strip().split():
        parts = tok.split(':', 3)
        if len(parts) == 4:
            out.append((parts[0], parts[1], parts[2], parts[3]))
    return out


def jump_to(con, who, star_id):
    for _ in range(5):
        r = sp(con, 'jumpto', hex(star_id))
        print(f'  {who} jumpto {star_id:08X}: {r}', flush=True)
        if r == 'jumping':
            return True
        settle(con, who, 10)
        time.sleep(2)
    return False


def stat_val(con, key):
    for tok in sp(con).split():
        if tok.startswith(key + '='):
            return int(tok.split('=', 1)[1])
    return 0


def main():
    host, guest = start('space_empire')
    ck = Checks()
    for con, who in ((host, 'host'), (guest, 'guest')):
        settle(con, who, 20)

    # Pick two free unvisited stars whose planets have NOT been generated yet (+0xAC == 0) on either side.
    h_un = set(fresh_ungenerated(host, 60))
    g_un = set(fresh_ungenerated(guest, 60))
    cands = [sid for sid in fresh_ungenerated(host, 60) if sid in h_un and sid in g_un]
    ck(len(cands) >= 2, f'found 2 ungenerated unvisited free stars ({[hex(s) for s in cands[:4]]})')
    if len(cands) < 2:
        ck.faults(host=host, guest=guest)
        return ck.result()

    # Keep only stars that actually generate >= 1 planet (skip rare 0-planet stars / black holes).
    chosen = []
    idx = 0
    while len(chosen) < 2 and idx < len(cands):
        sid = cands[idx]
        idx += 1
        first, first_who = (host, 'host') if len(chosen) == 0 else (guest, 'guest')
        second, second_who = (guest, 'guest') if len(chosen) == 0 else (host, 'host')
        ck(jump_to(first, first_who, sid), f'{first_who} jumped to star {sid:08X}')
        arrived(ck, first, first_who, sid, f'star {sid:08X}')
        d1 = parse_detail(sp(first, 'planets', f'{sid:08X}'))
        if not d1:
            print(f'  star {sid:08X} generated 0 planets, trying next candidate', flush=True)
            continue
        chosen.append((sid, first_who, second, second_who))

    ck(len(chosen) == 2, f'generated 2 non-empty stars in opposite order ({[hex(x[0]) for x in chosen]})')
    for sid, _first_who, second, second_who in chosen:
        ck(jump_to(second, second_who, sid), f'{second_who} jumped to star {sid:08X}')
        arrived(ck, second, second_who, sid, f'star {sid:08X}')

    terrestrial_checked = 0
    for label, (sid, _, _, _) in zip(('A', 'B'), chosen):
        hd = parse_detail(sp(host, 'planets', f'{sid:08X}'))
        gd = parse_detail(sp(guest, 'planets', f'{sid:08X}'))
        print(f'  star {label} ({sid:08X}) host : {hd}', flush=True)
        print(f'  star {label} ({sid:08X}) guest: {gd}', flush=True)
        ck(len(hd) > 0 and len(hd) == len(gd), f'star {label} {sid:08X}: same planet count ({len(hd)} vs {len(gd)})')
        for h_row, g_row in zip(hd, gd):
            h_pid, h_k, h_sp, h_name = h_row
            g_pid, g_k, g_sp, g_name = g_row
            ck(h_pid == g_pid and h_k == g_k, f'star {label} planet {h_pid}: same id/kind ({h_row} vs {g_row})')
            ck(h_sp == g_sp, f'star {label} planet {h_pid}: same spice ({h_sp} vs {g_sp})')
            ck(h_name == g_name, f'star {label} planet {h_pid}: same name ({h_name!r} vs {g_name!r})')
            if h_k == 'k2':
                terrestrial_checked += 1
                ck(h_sp != 'sp00000000', f'star {label} planet {h_pid}: terrestrial planet got non-zero spice ({h_sp})')

    ck(terrestrial_checked > 0, f'checked at least one terrestrial planet with assigned spice ({terrestrial_checked})')
    for con, who in ((host, 'host'), (guest, 'guest')):
        ss = stat_val(con, 'spices_seeded')
        ns = stat_val(con, 'names_seeded')
        print(f'  {who}: spices_seeded={ss} names_seeded={ns}', flush=True)
        ck(ss > 0, f'{who}: spices_seeded > 0 ({ss})')
        ck(ns > 0, f'{who}: names_seeded > 0 ({ns})')

    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
