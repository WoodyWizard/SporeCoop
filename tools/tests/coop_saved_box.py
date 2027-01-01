#!/usr/bin/env python3
"""The mod's watcher of the game's "game saved" box (world.cpp box_task) against what the game shows.

  --case question   BUG-0846: the pause menu's "Do you want to save your game?" uses the saved box's window
                    (0x06318E78). A save of ours made while it is up must leave the question to the player (still
                    open 10 s later, the game still in the stage) and still confirm the real saved box. And a
                    second save while the first one's box is held up is refused. SPORE_FIX_OFF=world.saved_box_only
                    fails (the mod's Enter answers the question, the real box is left up).
  --case cursor     BUG-0804: after the mod's click on the box's OK the game reads the real mouse again within
                    1 s (the `cursor` command: GetCursorPos as the game gets it). SPORE_FIX_OFF=world.saved_box_cursor
                    fails (the game reads the OK's point for ~5 s).
  --case video      BUG-0806: the game's video mode goes to 800x600 (Renderer_SetVideoMode, as its options do); the
                    saved box keeps its 1440x1080 place, its OK (959..1001, 589..631) outside the 800x600 window. The
                    box must be confirmed within 10 s. SPORE_FIX_OFF=world.saved_box_offscreen fails (the click at the
                    OK's point hits nothing, the box stays up). (A box only moved past the edge with coop.ui area is
                    still hit by the click under Wine: not a reproduction.)

  --case twice     BUG-1365: a second save right after the first one's box was confirmed (the game's Save handler
                    drops the message for 1.5 s after the box's OK, SaveGame_Allowed): every save the mod reports as
                    made ("saved") is written into the slot (a file newer than the slot's newest before it); a save
                    refused for now says so and is taken a moment later. SPORE_FIX_OFF=world.save_allowed fails (the
                    second save says "saved" and nothing is written).

  --case player    BUG-1413: the player's own save (`coop.save asplayer`: the Save message as the pause menu's Save
                    button posts it, no check of the mod's) right after one of the mod's saves, while the game takes no
                    Save message (`coop.save box` may_start=0): the game drops it; the mod posts it again once the
                    game takes one: it is written into the slot within 20 s. SPORE_FIX_OFF=world.save_retry fails
                    (dropped, nothing written).

  SPORE_LANE=N python3 tools/tests/coop_saved_box.py --case question|cursor|video|twice|player
"""
import argparse
import re
import sys
import time

import os

import lane
import uifind
from coop_content_civ import save_slot
from twoinst import Checks, start

QUESTION = 'Do you want to save your game?'
SAVED = 'is saved.'


def mode(con):
    return con.call('game.mode')['out'].split()[1]


def where(con, hexid):
    """screen rect of the first visible window with this control id, or None"""
    m = re.search(hexid + r' (-?\d+) (-?\d+) (-?\d+) (-?\d+)', con.call(f'coop.ui where {hexid}')['out'])
    return tuple(int(m.group(i)) for i in range(1, 5)) if m else None


def saved_up(con):
    return bool(uifind.shown(con, SAVED))


def wait(pred, secs, step=0.3):
    t0 = time.time()
    while time.time() - t0 < secs:
        if pred():
            return True
        time.sleep(step)
    return pred()


def close_all(con):
    """leave the question, the pause menu and any saved box (for the next test on warm games)"""
    for _ in range(6):
        if uifind.shown(con, QUESTION):
            uifind.press(con, 'Cancel', timeout=4)
        elif saved_up(con):
            ok = where(con, 'FFFFFFF1')
            if ok and ok[2] < 1440:
                con.call(f'click {(ok[0] + ok[2]) // 2} {(ok[1] + ok[3]) // 2}')
            else:
                con.call('key enter')
        elif uifind.shown(con, 'Resume Game'):
            con.call('key esc')
        else:
            return
        time.sleep(1.5)


def case_question(ck, h):
    h.call('key esc')
    ck(wait(lambda: uifind.shown(h, 'Resume Game'), 6), 'the pause menu is open')
    ck(uifind.press(h, 'Exit to Main Menu', QUESTION, timeout=8), 'the game asks "Do you want to save your game?"')
    time.sleep(1)
    ck('saved' in h.call('coop.save')['out'], 'the host saves (a guest joining while the host is in that question)')
    t0 = time.time()
    saved_seen = saved_closed = False
    q_gone_at = None
    while time.time() - t0 < 12:
        q = bool(uifind.shown(h, QUESTION))
        s = saved_up(h)
        saved_seen |= s
        if saved_seen and not s:
            saved_closed = True
        if not q and q_gone_at is None:
            q_gone_at = time.time() - t0
        time.sleep(0.4)
    still = bool(uifind.shown(h, QUESTION))
    m = mode(h)
    print(f'  question gone at {q_gone_at}, saved box seen {saved_seen} closed {saved_closed}, mode {m}', flush=True)
    ck(still and m == 'Creature', f'the question is still open 12 s after the save, the game in its stage '
                                  f'(the mod did not answer it; open {still}, {m})')
    ck(saved_seen and saved_closed, f'the real saved box came up and the mod confirmed it (seen {saved_seen}, '
                                    f'closed {saved_closed})')
    ck(not saved_up(h), 'no saved box left up (the game is not paused under it)')
    close_all(h)
    ck(wait(lambda: not uifind.shown(h, QUESTION) and not uifind.shown(h, 'Resume Game'), 8) and mode(h) == 'Creature',
       'the player cancels the question and the pause menu: back in the game')
    # a second save while the first one's box is still up would take that box for its own confirmation
    ck('saved' in h.call('coop.save hold')['out'], 'a save whose box is held up (coop.save hold)')
    ck(wait(lambda: saved_up(h), 15), 'its saved box is up')
    time.sleep(1)
    second = h.call('coop.save')['out']
    print(f'  second save under the box: {second.strip()}', flush=True)
    ck('previous save' in second, f'a second save is refused while the first one\'s box is up ({second.strip()})')
    h.call('coop.save confirm')
    ck(wait(lambda: not saved_up(h), 10), 'the held box is confirmed')


def case_cursor(ck, h):
    ck('saved' in h.call('coop.save hold')['out'], 'the host saves (box held for the measurement)')
    ck(wait(lambda: saved_up(h), 15), 'the saved box is up')
    ok = where(h, 'FFFFFFF1')
    ck(ok is not None, f'its OK button is shown ({ok})')
    if not ok:
        return
    cx, cy = (ok[0] + ok[2]) // 2, (ok[1] + ok[3]) // 2
    h.call('coop.save confirm')
    ck(wait(lambda: not saved_up(h), 10, 0.1), 'the mod confirmed the box (it closed)')
    t_closed = time.time()
    samples = []
    while time.time() - t_closed < 7:
        m = re.search(r'virtual=(\d) x=(-?\d+) y=(-?\d+)', h.call('cursor')['out'])
        if m:
            samples.append((time.time() - t_closed, int(m.group(1)), int(m.group(2)), int(m.group(3))))
        time.sleep(0.2)
    at_ok = [t for t, v, x, y in samples if abs(x - cx) <= 3 and abs(y - cy) <= 3]
    held = max(at_ok) if at_ok else 0.0
    print(f'  OK at ({cx}, {cy}); {len(samples)} samples, the game read the OK point until {held:.1f} s after the box '
          f'closed; first {samples[:2]}, last {samples[-1:]}', flush=True)
    ck(samples, 'the cursor command answers')
    ck(held < 1.0, f'the game reads the real mouse again within 1 s after the box closed (OK point read until {held:.1f} s)')


def newest(folder):
    """the newest modification time of the slot's files (0 when none)"""
    t = 0.0
    for root, _, files in os.walk(folder):
        for name in files:
            try:
                t = max(t, os.path.getmtime(os.path.join(root, name)))
            except OSError:
                pass
    return t


def written_after(folder, base, secs):
    return wait(lambda: newest(folder) > base, secs, 0.5)


def case_twice(ck, h):
    """BUG-1365: a save asked for while the game's last save is still finishing"""
    _, folder, _ = save_slot(h, lane.HOST_DIR)
    ck(os.path.isdir(folder), f'the host\'s save slot is found ({folder})')
    base = newest(folder)
    first = h.call('coop.save')['out'].strip()
    ck(first.startswith('saved (mode'), f'the host saves ({first[:80]})')
    ck(wait(lambda: saved_up(h), 15, 0.2), 'its saved box is up')
    ck(wait(lambda: not saved_up(h), 10, 0.1), 'the mod confirmed the box (it closed)')
    ck(written_after(folder, base, 10), 'the first save is written')
    # BUG-1397 (final check 20261121-003202): the box's window closes before the mod's own look sees it (box_task, every
    # 0.2 s outside the frame): a save asked for right then was refused with the older BUG-0846 reason ("waiting for the
    # previous save's box to close") and the check below, which wants the BUG-1365 reason, failed although the mod did
    # the right thing. Wait for the mod's own view of the box (`coop.save box`: saved_box=0, set in the same look that
    # clears the box flag save_game reads), then ask at once: still inside the 1.5 s the game takes no Save message.
    ck(wait(lambda: 'saved_box=0' in h.call('coop.save box')['out'], 5, 0.05), 'the mod sees the box closed too')
    # at once: the game takes no Save message for 1.5 s after the box's OK
    base = newest(folder)
    t0 = time.time()
    second = h.call('coop.save')['out'].strip()
    print(f'  second save {time.time() - t0:.2f} s after the box closed: {second[:100]}; '
          f'{h.call("coop.save box")["out"].strip()}', flush=True)
    if second.startswith('saved (mode'):
        ck(written_after(folder, base, 20), 'the second save the mod reported as made is written (the game did not '
                                            'drop it)')
    else:
        ck('previous save is still finishing' in second, f'the second save is refused for now with its reason '
                                                         f'({second[:80]})')
        took = None
        while time.time() - t0 < 15:
            r = h.call('coop.save')['out'].strip()
            if r.startswith('saved (mode'):
                took = time.time() - t0
                break
            time.sleep(0.3)
        print(f'  taken {took} s after the box closed', flush=True)
        ck(took is not None and took < 5, f'the game takes the save a moment later ({took} s)')
        ck(written_after(folder, base, 20), 'and it is written')
    ck(wait(lambda: not saved_up(h), 20, 0.3), 'no saved box left up')


def case_player(ck, h):
    """BUG-1413: the player's own save while the game's last save is still finishing"""
    _, folder, _ = save_slot(h, lane.HOST_DIR)
    ck(os.path.isdir(folder), f'the host\'s save slot is found ({folder})')
    base = newest(folder)
    first = h.call('coop.save')['out'].strip()
    ck(first.startswith('saved (mode'), f'the host saves (as for a world share: {first[:80]})')
    ck(wait(lambda: saved_up(h), 15, 0.2), 'its saved box is up')
    ck(wait(lambda: not saved_up(h), 10, 0.1), 'the mod confirmed the box (it closed)')
    ck(written_after(folder, base, 10), 'the first save is written')
    ck(wait(lambda: 'saved_box=0' in h.call('coop.save box')['out'], 5, 0.05), 'the mod sees the box closed too')
    base = newest(folder)
    before = h.call('coop.save box')['out'].strip()
    t0 = time.time()
    posted = h.call('coop.save asplayer')['out'].strip()
    print(f'  the player\'s save {posted!r}; before it: {before}', flush=True)
    ck('may_start=0' in before, 'the player\'s save comes while the game takes no Save message (may_start=0)')
    ok = written_after(folder, base, 20)
    print(f'  {h.call("coop.save box")["out"].strip()} ({time.time() - t0:.1f} s)', flush=True)
    ck(ok, 'the player\'s save is written (the game dropped it, the mod made it again)')
    ck(wait(lambda: not saved_up(h), 20, 0.3), 'no saved box left up')


def set_mode(con, w, h):
    """the game's own video mode change (as its options do; coop_window_layout.py)"""
    r = re.search(r'eax=0x([0-9A-F]+)', con.call('call Graphics::IRenderer::Get cdecl')['out'])
    r = int(r.group(1), 16) if r else 0
    full = con.call(f'mem.read 0x{r + 0x6C:X} 1')['out'].split()
    fs = int(full[1], 16) if len(full) > 1 else 0
    print('  ', con.call(f'call SporeCoop::Renderer_SetVideoMode thiscall 0x{r:X} {fs} {w} {h} -1')['out'].strip(), flush=True)
    con.call('wait.frames 60 30000')


def case_video(ck, h):
    """the fork's way (BUG-0806): the window goes to 800x600, the box comes up past its right edge"""
    set_mode(h, 800, 600)
    try:
        st = re.search(r'^screen (\d+) (\d+)', h.call('coop.uistate')['out'], re.M)
        print(f'  screen now {st.group(0) if st else "?"}', flush=True)
        ck('saved' in h.call('coop.save')['out'], 'the host saves at 800x600')
        ck(wait(lambda: saved_up(h), 15, 0.2), 'the saved box is up')
        ok = where(h, 'FFFFFFF1')
        print(f'  OK at {ok}', flush=True)
        closed = wait(lambda: not saved_up(h), 10, 0.3)
        ck(closed, f'the box is confirmed within 10 s (OK at {ok})')
    finally:
        close_all(h)
        set_mode(h, 1440, 1080)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--case', choices=('question', 'cursor', 'video', 'twice', 'player'), required=True)
    a = ap.parse_args()
    h, g = start('creature')
    ck = Checks()
    try:
        # Tests specifically exercise legacy kSaveMsg + world.cpp box_task (BUG-2259 makes default save_game silent).
        h.call('coop.fix world.silent_save off')
        if a.case == 'question':
            h.call('coop.fix world.share_not_paused off')
        {'question': case_question, 'cursor': case_cursor, 'video': case_video, 'twice': case_twice,
         'player': case_player}[a.case](ck, h)
    finally:
        try:
            h.call('coop.fix world.silent_save on')
            h.call('coop.fix world.share_not_paused on')
        except OSError:
            pass
        close_all(h)
    ck(mode(h) == 'Creature', f'the host is in its game at the end ({mode(h)})')
    ck.faults(host=h, guest=g)
    return ck.result()


if __name__ == '__main__':
    sys.exit(main())
