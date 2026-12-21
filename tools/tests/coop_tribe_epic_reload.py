#!/usr/bin/env python3
"""Tribe: end-to-end save/reload verification that in-place savestrip omits the live co-op epic from .spo files
while keeping it live across quicksave, repeat save, and world share (BUG-1988, BUG-1992).

1. Load the Tribe fixture with Host + Guest connected and record the planet's baseline epic count (`base`).
2. Spawn a live co-op epic (`coop.tribe epic`) and verify `live_epics == base + 1` with non-null `tracked`.
3. Perform two consecutive saves (`coop.save`, dismissing the "game saved" dialog): after EACH save verify
   the exact same live co-op epic stays alive and tracked on Host (`live_epics == base + 1`, `saved_out` grows).
4. Share the world (`coop.share`) and verify Host STILL keeps the live co-op epic alive and tracked.
5. Return Host to the Galaxy Menu (`coop.menu`) and reload the saved `.spo` slot from disk (`coop.load <slot> <planet>`),
   then verify on BOTH Host and the re-entering Guest that `live_epics == base` and `tracked == 00000000`
   (proving no untracked co-op epic was written into the `.spo` file on disk).

  SPORE_LANE=1 python3 tools/tests/coop_tribe_epic_reload.py
"""
import re
import time

from harness import waiter
from twoinst import Checks, played_slot, save_taken, start, wait_guest_in

wait = waiter(step=1.0, final=True)


def herds(con):
    out = con.call('coop.tribe epic herds')['out']
    vals = {k: int(x) for k, x in re.findall(r'(\w+)=(\d+)', out)}
    m = re.search(r'tracked=([0-9A-Fa-f]+)', out)
    vals['tracked_hex'] = m.group(1) if m else '00000000'
    return vals, out.strip()


def mode(con):
    try:
        return con.call('game.mode')['out']
    except OSError:
        return ''


def main():
    host, guest = start('tribe')
    ck = Checks()
    time.sleep(4)

    # 1. Baseline epic count of the fixture planet (native planet epics only)
    h0, out0 = herds(host)
    base = h0.get('live_epics', 0)
    print(f'  baseline host: {out0}', flush=True)
    ck(h0.get('tracked_hex') == '00000000', f'no co-op epic tracked at start ({out0})')

    # 2. Spawn live co-op epic
    print('  spawn:', host.call('coop.tribe epic')['out'].strip(), flush=True)
    time.sleep(2)
    h1, out1 = herds(host)
    print(f'  after spawn: {out1}', flush=True)
    tracked_ptr = h1.get('tracked_hex', '00000000')
    if not ck(h1.get('live_epics', 0) == base + 1 and tracked_ptr != '00000000',
              f'live co-op epic spawned and tracked ({out1})'):
        ck.faults(host=host, guest=guest)
        return ck.result()

    # 3. First save + repeat save: live epic survives BOTH saves with identical pointer, saved_out increments each time
    prev_saved_out = h1.get('saved_out', 0)
    for idx in (1, 2):
        out, refused, _ = save_taken(host, 30, f'host save #{idx}')
        print(f'  save #{idx}: {out[:120]}' + (f' (after {refused} refusals)' if refused else ''), flush=True)
        time.sleep(3)
        host.call('key enter')  # dismiss "game saved" box
        time.sleep(1.5)
        hs, outs = herds(host)
        print(f'  after save #{idx}: {outs}', flush=True)
        ck(hs.get('live_epics', 0) == base + 1 and hs.get('tracked_hex') == tracked_ptr and
           hs.get('saved_out', 0) > prev_saved_out,
           f'save #{idx} kept the exact live co-op epic ({tracked_ptr}) while stripping it from .spo ({outs})')
        prev_saved_out = hs.get('saved_out', prev_saved_out)

    # 4. World share (save-before-share path, as on guest join / editor return) also strips in-place without
    #    destroying the host's live epic
    g_wc_before = herds(guest)[0].get('world_changes', 0)
    print('  share due:', host.call('coop.share due')['out'].strip(), flush=True)
    ck(wait(lambda: herds(guest)[0].get('world_changes', 0) > g_wc_before, 150), 'guest loaded the shared world')
    time.sleep(2)
    hsh, outsh = herds(host)
    print(f'  host after share: {outsh}', flush=True)
    ck(hsh.get('live_epics', 0) == base + 1 and hsh.get('tracked_hex') == tracked_ptr and
       hsh.get('saved_out', 0) > prev_saved_out,
       f'world share kept host co-op epic alive while stripping from shared .spo ({outsh})')
    prev_saved_out = hsh.get('saved_out', prev_saved_out)

    # 5. Reload the saved .spo from disk via Galaxy Menu -> verify ZERO co-op epic persisted inside the .spo
    slot, planet = played_slot()
    if not ck(slot and planet, f'host save slot is known ({slot} {planet})'):
        ck.faults(host=host, guest=guest)
        return ck.result()
    print('  host menu:', host.call('coop.menu')['out'].strip(), flush=True)
    ck(wait(lambda: 'GalaxyGameEntry' in mode(host), 90), 'host returned to galaxy menu')
    host.call('wait.frames 240 90000')
    print(f'  host reload {slot} {planet}:', host.call(f'coop.load {slot} {planet}')['out'].strip(), flush=True)
    ck(wait(lambda: 'Tribe' in mode(host), 180, 2), 'host reloaded the saved Tribe world')
    ck(wait_guest_in(host, guest, 180), 'guest joined the reloaded Tribe world')
    time.sleep(5)

    hr, outr = herds(host)
    gr, outgr = herds(guest)
    print(f'  reloaded host: {outr}', flush=True)
    print(f'  reloaded guest: {outgr}', flush=True)
    ck(hr.get('live_epics', 99) == base and hr.get('tracked_hex') == '00000000',
       f'reloaded .spo on host contains zero leaked co-op epics (live_epics={hr.get("live_epics")} vs base={base})')
    ck(gr.get('live_epics', 99) == base and gr.get('tracked_hex') == '00000000',
       f'reloaded .spo on guest contains zero leaked co-op epics (live_epics={gr.get("live_epics")} vs base={base})')

    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
