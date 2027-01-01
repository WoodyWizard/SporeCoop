#!/usr/bin/env python3
"""A puppet removed while a cinematic plays stays a puppet until it is destroyed (BUG-0066).

`game::destroy_creature` keeps creatures until the running cinematic is over (the 0xC6AE60 crash,
docs/re/creature.md 16). It used to take them out of the puppet list first: while it waited, the
game's AI ran the creature again and the host's NPC sync sent it to the guests as one of its NPCs
(a guest saw an AI-driven copy of its own creature).

The host plays CRG_ClaimNest (its caption keeps it running) and the guest picks another creation
(`coop.creations next creature`), so the host builds a new puppet and removes the old one during
the cinematic. While the cinematic plays, the old puppet must not be one of the host's NPCs (no net
id, so nothing is mirrored on the guest; h_NPCTickAI skips puppets, so no AI). Afterwards it is gone.

On the guest: no new creature of its old species appears in its game while the cinematic plays (the ghost
the players saw).

  coop_cinematic_puppet.py   (npc.deferpuppet off failed: retired in 0.7.15 with its toggle
                              command, BUG-1138, FAIL run 20261108-075500:cinematic_puppet;
                              the test runs PASS-only)"""
import re
import time

from harness import cinematic, eax, waiter
from twoinst import Checks, start

CLAIM = '63B7060A'  # CRG_ClaimNest


def avatar_species(con):
    m = re.search(r'key=0x([0-9A-F]{8})', con.call('coop.avatar')['out'])
    return m.group(1) if m else None


def species_objects(con, species):
    """the living creatures of that species in this game other than its own avatar (the game's object list)"""
    if not species:
        return set()
    return {m.group(1) for m in re.finditer(r'creature (\S+) species=\S+ .*', con.call(f'coop.npc creatures {species}')['out'])
            if ' avatar' not in m.group(0) and ' DEAD' not in m.group(0)}


def copies_of(host, guest, old, objs):
    """guest objects (of objs) that mirror the host's object `old`: the guest's proxy of a host NPC id whose object on
    the host is the old puppet (lab 20261108-075250: the guest's world species 065CBE70 is the nest family's too, so a
    new object of that species alone is no copy)"""
    if not objs:
        return set()
    mine = {int(m.group(2), 16): m.group(1) for m in
            re.finditer(r'#(\d+) species=\S+ spawned .*? ptr=([0-9A-Fa-fx]+)', guest.call('coop.npc list')['out'])}
    on_host = {i: p for p, i in host_ids(host).items()}
    return {o for o in objs if on_host.get(mine.get(int(o, 16))) == old}


def puppet(con):
    m = re.search(r'remote 1 .*?puppet=([0-9A-F]{8})', con.call('coop.status')['out'])
    return int(m.group(1), 16) if m else 0


def host_ids(con):
    """host: {ptr: id} of the NPCs it shares"""
    return {int(m.group(2), 16): m.group(1)
            for m in re.finditer(r'#(\d+) ([0-9A-F]{8}) ', con.call('coop.npc list')['out'])}


def creature_pos(con, ptr):
    for line in con.call('coop.npc creatures')['out'].splitlines():
        m = re.search(r'creature ([0-9A-F]{8}) .* pos=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', line)
        if m and int(m.group(1), 16) == ptr:
            return tuple(float(m.group(i)) for i in (2, 3, 4))
    return None


wait = waiter(step=0.5)


def main():
    host, guest = start()
    ck = Checks()
    old = wait(lambda: puppet(host), 20)
    ck(bool(old), f'the host has the guest\'s puppet ({old and hex(old)})')
    cm = eax(host, 'Simulator::cCinematicManager::Get cdecl')
    print(' ', host.call(f'call Simulator::cCinematicManager::PlayCinematic thiscall {cm:#x} s:CRG_ClaimNest 1 1 0 0 0')['out'].strip())
    ck(wait(lambda: cinematic(host) == CLAIM, 10), 'the host plays CRG_ClaimNest')
    old_sp = avatar_species(guest)
    base = species_objects(guest, old_sp)
    print(f'  guest species before the switch {old_sp}: {len(base)} creature(s) of it in its game', flush=True)
    # BUG-1817: starter fixture EditorSaves may only hold higher-tier creatures; lift live_swap_guard on this
    # test guest (matching own_creature.py) so `next creature` swaps the puppet during CRG_ClaimNest.
    guest.call('coop.fix creations.live_swap_guard off')
    try:
        print(' ', guest.call('coop.creations next creature')['out'].strip())
        new = wait(lambda: (lambda p: p if p and p != old else 0)(puppet(host)), 30)
        playing = cinematic(host) == CLAIM
        ck(bool(new) and playing, f'the host built a new puppet ({new and hex(new)}) while the cinematic plays ({playing})')
        if new and playing:
            st = re.search(r'deferred=(\d+) done_after=(\d+) pending=(\d+)', host.call('coop.npc')['out'])
            print('  host', st.group(0) if st else '?')
            p0 = creature_pos(host, old)
            ids, seen = [], 0
            t0 = time.time()
            ghosts, new_objs = set(), set()
            while time.time() - t0 < 6 and cinematic(host) == CLAIM:
                i = host_ids(host).get(old)
                seen += 1
                if i:
                    ids.append(i)
                new_objs |= species_objects(guest, old_sp) - base
                ghosts |= copies_of(host, guest, old, new_objs)
                time.sleep(0.5)
            p1 = creature_pos(host, old)
            print(f'  old puppet {old:08X}: pos {p0} -> {p1}, host npc ids {sorted(set(ids))} in {seen} reads')
            ck(p0 is not None, 'the old puppet waits in the world for the end of the cinematic')
            ck(not ids, f'the old puppet is no NPC of the host while it waits (ids {sorted(set(ids))})')
            # BUG-0430: what the guest sees: no new creature of its old species in its game (the host's NPC sync built
            # one there as an AI-driven copy of its own creature)
            print(f'  guest: new objects of {old_sp} while it waits {sorted(new_objs)} (the world species: a family NPC or the '
                  f'guest\'s old avatar is no copy), copies of the old puppet {sorted(ghosts)}', flush=True)
            ck(old_sp and not ghosts, f'the guest\'s game shows no copy of its old creature ({old_sp}: objects that mirror '
                                      f'the host\'s old puppet {sorted(ghosts)})')
            # (its position is no sign of AI: with the fix it still slid 1.4 m on its last velocity, and
            # 0.4 m without it, lane 5 2026-10-28)
        # the caption: Enter until the cinematic is over
        t0 = time.time()
        while time.time() - t0 < 40 and cinematic(host):
            host.call('key enter')
            time.sleep(2)
        ck(cinematic(host) is None, 'the cinematic is over')
        gone = wait(lambda: creature_pos(host, old) is None, 10)
        ck(gone, 'after the cinematic the old puppet is gone')
    finally:
        try:
            guest.call('coop.fix creations.live_swap_guard on')
            guest.call('coop.creations choose creature none')
            guest.call('coop.creations worlds forget')
        except OSError:
            pass
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
