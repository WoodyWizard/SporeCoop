#!/usr/bin/env python3
"""BUG-1819..BUG-1825 live lab verification (v0.8.8.3):
  - BUG-1819: SpatialEventPool::Reserve (0x00BC7CF0) pre-reserves >= 1024 slots (prevents 0x00D8B7A9 UAF crash).
  - BUG-1820: PlantCargo_Template (0x00B90560) / PlantCargo_SizeClass (0x00B8F9B0) missing-flora fallback guard
              (prevents 0x00B8F9B0 crash on LoadGame while preserving PlantProbeGuard nullptr for mod probes).
  - BUG-1821: App::cAppSystem::Update frame-wide skg::ReadRegionScope + cached herd_owner eliminates native-Windows
              VirtualQuery storm in Creature Rivals (per-frame readable_calls drops sharply vs fix off).
  - BUG-1822..BUG-1825: All 7 new COOP_FIX switches registered & active, zero caught faults.

  SPORE_LANE=4 python3 tools/tests/coop_v0883_guards.py
"""
import math
import re
import struct
import sys
import time

from harness import eax, waiter
from twoinst import Checks, start

wait = waiter(timeout=35, step=0.5, final=True)

VALID_PLANT_CLASSES = {'6D60A1CC', '029C388A', '3A8BE428'}
MIGRATION_PROP = 0x514A219


def mem(con, a, n):
    b = b''
    for line in con.call(f'mem.read {a:#x} {n}')['out'].splitlines():
        p = line.split()
        if len(p) > 1 and re.fullmatch(r'[0-9A-F]{8}', p[0]):
            b += bytes(int(x, 16) for x in p[1:17] if re.fullmatch(r'[0-9A-F]{2}', x))
    return b[:n] if len(b) >= n else None


def u32(con, a):
    b = mem(con, a, 4)
    return struct.unpack('<I', b)[0] if b else None


def vec3(con, a):
    b = mem(con, a, 12)
    return struct.unpack('<3f', b) if b else None


def dist3(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def player_ptr(con):
    nm = eax(con, 'Simulator::cGameNounManager::Get cdecl')
    return u32(con, nm + 0x74) if nm else None


def herd_pos(con, h):
    p = h and eax(con, f'SporeCoop::Herd_NestPosition thiscall {h:#x}')
    return vec3(con, p) if p else None


def parse_kv(text):
    return dict(re.findall(r'(\w+)=([0-9A-Fa-fx./-]+)', text or ''))


def measure_readable(con, secs=4.0):
    con.call('coop.perf readable')  # reset window
    time.sleep(secs)
    out = con.call('coop.perf readable')['out']
    m = re.search(r'since=(\d+) frames=(\d+) secs=([\d.]+) per_frame=([\d.]+) fps=([\d.]+)', out)
    if not m:
        return None
    return {
        'calls': float(m.group(1)),
        'frames': float(m.group(2)),
        'secs': float(m.group(3)),
        'per_frame': float(m.group(4)),
        'fps': float(m.group(5)),
        'raw': out.strip(),
    }


def main():
    host, guest = start('creature')
    ck = Checks()

    # 1. Switch to Creature Rivals so h_SpecRelGet / herd_owner / pack_spares_partners / SpatialEventPool are active
    host.call('coop.rivals preset all_rivals')
    wait(lambda: 'active=1' in host.call('coop.rivals status')['out'] and
         'active=1' in guest.call('coop.rivals status')['out'], timeout=25)
    time.sleep(2.0)

    # 2. Verify all 7 new COOP_FIX switches are present and enabled on both host and guest
    want_fixes = [
        'game.spatial_event_pool_reserve',
        'game.missing_plant_guard',
        'core.sim_readable_cache',
        'cell.rivals_peer_parts',
        'npc.away_pack_order',
        'rivals.creature_guest_migrate',
        'space.tribute_clear_gate',
    ]
    for who, con in (('host', host), ('guest', guest)):
        fx_out = con.call('coop.fix')['out']
        for name in want_fixes:
            m = re.search(rf'\b{re.escape(name)}\s+(on|off)\b', fx_out)
            ck(m is not None and m.group(1) == 'on', f'{who}: switch {name} is on ({m.group(0) if m else "missing"})')

    # 3. BUG-1819: SpatialEventPool 1024-slot reserve guard hooked and active
    for who, con in (('host', host), ('guest', guest)):
        sp = parse_kv(con.call('coop.spatialpool probe')['out'])
        print(f'  {who} spatialpool: {sp}', flush=True)
        ck(sp.get('hooked') == '1' and sp.get('fix') == '1', f'{who}: SpatialEventPool_Reserve hooked ({sp})')
        pool_ptr = sp.get('pool', '0')
        if pool_ptr not in ('0', '0x0', '00000000', '(nil)'):
            ck(int(sp.get('cap', '0')) >= 1024, f'{who}: SpatialEventPool capacity >= 1024 ({sp})')

    # 4. BUG-1820: PlantCargo_Template / SizeClass missing-flora fallback guard live probe
    for who, con in (('host', host), ('guest', guest)):
        pg = parse_kv(con.call('coop.plantguard probe')['out'])
        print(f'  {who} plantguard: {pg}', flush=True)
        ck(pg.get('hooked') == '1/1' and pg.get('fix') == '1', f'{who}: PlantCargo hooks installed ({pg})')
        ck(pg.get('null_cls', '').upper() == '6D60A1CC', f'{who}: null PlantCargo_SizeClass returns 6D60A1CC ({pg})')
        mgr = pg.get('mgr', '0')
        if mgr not in ('0', '0x0', '00000000', '(nil)'):
            ck(pg.get('sub_tpl') not in (None, '0', '0x0', '00000000', '(nil)'),
               f'{who}: missing flora resolves to valid fallback template ({pg})')
            ck(pg.get('sub_cls', '').upper() in VALID_PLANT_CLASSES,
               f'{who}: fallback template has valid size class ({pg})')
            ck(pg.get('probe_tpl') in ('0', '0x0', '00000000', '(nil)'),
               f'{who}: PlantProbeGuard still observes true nullptr for missing flora ({pg})')

    # 5. BUG-1821: Frame-wide App::cAppSystem::Update ReadRegionScope cuts VirtualQuery calls/frame in Creature Rivals
    on_stats = measure_readable(host, secs=4.0)
    host.call('coop.fix core.sim_readable_cache off')
    off_stats = measure_readable(host, secs=4.0)
    host.call('coop.fix core.sim_readable_cache on')
    print(f'  host readable ON : {on_stats}', flush=True)
    print(f'  host readable OFF: {off_stats}', flush=True)
    ck(on_stats is not None and off_stats is not None, 'host: coop.perf readable answered in both modes')
    if on_stats and off_stats:
        ck(on_stats['per_frame'] < off_stats['per_frame'],
           f'host: core.sim_readable_cache reduces VirtualQuery calls/frame ({on_stats["per_frame"]:.1f} < {off_stats["per_frame"]:.1f})')
        ck(on_stats['per_frame'] <= 80.0,
           f'host: VirtualQuery calls/frame stays <= 80 with sim_readable_cache on ({on_stats["per_frame"]:.1f})')

    # 6. BUG-1824: Guest Creature Rivals nest migration picks a distinct, reachable, unoccupied destination nest
    wait(lambda: 'persp=1' in guest.call('coop.crivals')['out'] or 'perspective=1' in guest.call('coop.crivals')['out'], timeout=15)
    host_h0 = eax(host, 'SporeCoop::CreatureGame_NestHerdFor cdecl 0')
    guest_h0 = eax(guest, 'SporeCoop::CreatureGame_NestHerdFor cdecl 0')
    host_p0 = herd_pos(host, host_h0)
    guest_p0 = herd_pos(guest, guest_h0)
    gp = player_ptr(guest)
    ck(bool(guest_h0 and guest_p0 and gp), f'guest: initial rival nest resolved ({guest_h0:#x} @ {guest_p0}, player={gp})')
    if guest_h0 and guest_p0 and gp:
        guest.call('coop.crivals brain 1')
        guest.call(f'call SporeCoop::Player_SetProperty thiscall {gp:#x} {MIGRATION_PROP:#x} 1')
        mig_h = eax(guest, 'SporeCoop::CreatureGame_NestHerdFor cdecl 0')
        mig_p = herd_pos(guest, mig_h)
        d_self = dist3(guest_p0, mig_p) if mig_p else 0.0
        d_host = dist3(host_p0, mig_p) if (mig_p and host_p0) else 999.0
        print(f'  guest migration: h0={guest_h0:#x} -> mig={mig_h:#x} d_self={d_self:.1f}m d_host={d_host:.1f}m', flush=True)
        ck(bool(mig_h and mig_h != guest_h0 and mig_h != host_h0),
           f'guest: BUG-1824 migration NestHerdFor(0) picked distinct nest ({guest_h0:#x} -> {mig_h:#x}, host={host_h0:#x})')
        ck(bool(mig_p and d_self >= 35.0 and d_host >= 35.0),
           f'guest: BUG-1824 migration nest is >= 35 m from starter & host nests (d_self={d_self:.1f}m, d_host={d_host:.1f}m)')
        # Clear migration goal without moving and verify clean restoration back to starter nest
        guest.call(f'call SporeCoop::Player_SetProperty thiscall {gp:#x} {MIGRATION_PROP:#x} 0')
        time.sleep(0.5)
        after_h = eax(guest, 'SporeCoop::CreatureGame_NestHerdFor cdecl 0')
        ck(after_h == guest_h0, f'guest: clearing migration goal restores starter nest ({after_h:#x} == {guest_h0:#x})')

    # 7. Zero caught faults across all probes and stage activity
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    sys.exit(main())
