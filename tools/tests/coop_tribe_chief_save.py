"""Tribe co-op size bonuses must not survive a solo reload of a multiplayer save."""

import re
import time

from coop_tribe_epic import scales
from coop_tribe_chief_removed import chiefs, lifetime
from coop_tribe_owners_reload import mode, wait
from twoinst import Checks, played_slot, save_taken, start


def sizes(con):
    # GetDesiredScale samples a new random size on ordinary adults. Compare actual
    # spatial sizes from the same save, independent of member order and network ID.
    return sorted(float(x) for x in re.findall(r' \d+:([\d.]+)/', scales(con)[1]))


def main():
    host, guest = start('tribe')
    ck = Checks()
    if not ck(wait(lambda: scales(host)[0][1] >= 2, 30), 'two chiefs have their co-op size'):
        return ck.result()
    time.sleep(3)
    active = sizes(host)
    said, _, _ = save_taken(host)
    if not ck(said.startswith('saved (mode'), f'the game accepted the save ({said})'):
        return ck.result()
    time.sleep(4)
    host.call('key enter')
    slot, planet = played_slot()
    if not ck(slot and planet, f'known slot {slot} {planet}'):
        return ck.result()
    ck(sizes(host) == active, f'co-op sizes preserved across the save {active} -> {sizes(host)}')
    # The menu saves again. Stay connected through that write, then leave.
    leaders = chiefs(host)
    _, ratios, _ = lifetime(host)
    bonus = {i: ratios.get(owner, 0) for owner, i in leaders.items()}
    if not ck(len(bonus) == 2 and all(abs(r - 1.3) < 0.03 for r in bonus.values()), f'active bonuses {bonus}'):
        return ck.result()
    solo = sorted(float(x) / bonus.get(i, 1) for i, x in re.findall(r' (\d+):([\d.]+)/', scales(host)[1]))
    host.call('coop.menu')
    if not ck(wait(lambda: 'GalaxyGameEntry' in mode(host), 90), 'the host is in the galaxy menu'):
        return ck.result()
    host.call('coop.leave')
    host.call('wait.frames 240 90000')
    print('  load:', host.call(f'coop.load {slot} {planet}')['out'].strip())
    if not ck(wait(lambda: 'Tribe' in mode(host) and sizes(host), 120), 'the host loaded the save alone'):
        return ck.result()
    time.sleep(4)
    loaded = sizes(host)
    ck(len(loaded) == len(solo) == len(active) and all(abs(a - b) < 0.02 for a, b in zip(loaded, solo)),
       f'no size bonus in the solo save (expected {solo}, loaded {loaded})')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
