"""Spore's Settings dialog with the Lineages Graphic page (decision 3I): it must look the same every time it opens
(BUG-9380, BUG-9211). Clicks in the QA game's window (the console's `click`).

    py tools/qa_win/settings_page.py <instance|msi> [--rounds N] [--shots <folder>] [--scale 1.25]

Start with the menu that holds the Settings button on screen: the galaxy menu's Options (the Spore button) or the
pause menu in a game. The script opens Settings, reads the page from the UI tree, then for every round: Accept, open
again, compare; Cancel, open again, compare; every tab and back to Graphic, compare. Compared: the 21 quality buttons
shown, Defaults and Full Screen Mode where they were, the Screen Size list closed, our controls there.
`coop.fix ui.resolution_fresh off` before the run is the FAIL twin (the page breaks at the first Accept).
--scale: the Interface Size in use (the UI tree's places are those of the layout; a click needs the screen's).
Exit code 1 on a difference.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
import qa  # noqa: E402

SETTINGS, GRAPHIC, ACCEPT, CANCEL = 0x043DE590, 0x0437A968, 0x043B7A18, 0x043C8FD8
DEFAULTS, FULL, COMBO = 0x05CACA50, 0x05B591C0, 0x046170A1
PAGES = [('Audio', 0x0437A960), ('Game & Capture', 0x046C1800), ('Control', 0x0679E383), ('Online', 0x0437A978),
         ('Credits', 0x0463F008), ('Graphic', GRAPHIC)]  # (Control: only in a game; greyed in the galaxy menu)
OURS = [0xC00F0111, 0xC00F0112, 0xC00F0114, 0xC00F0115]  # Frame Rate, Borderless Mode, the slider, the Interface box
LINE = re.compile(r"^(\s*)\S+ ([0-9A-F]{8}) id=0x([0-9A-F]{8}) cmd=0x([0-9A-F]{8}) fl=0x([0-9A-F]+) "
                  r"\[(-?[\d.]+) (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)\].*?'(.*)$")


def tree(con):
    """the shown windows of the UI tree as nodes: depth, id, cmd, area, caption, parent index
    (the command lists a window only when it and every parent are shown; with `all` its answer is cut at 60 000
    characters, which lost the Options menu behind the Settings dialog's hidden pages)"""
    nodes, stack = [], []
    out = qa.call(con, 'coop.ui tree 40')
    if len(out) >= 59990:
        print('warning: the UI tree was cut at 60 000 characters')
    for line in out.splitlines():
        m = LINE.match(line)
        if not m:
            continue
        depth = len(m.group(1)) // 2
        while stack and nodes[stack[-1]]['depth'] >= depth:
            stack.pop()
        nodes.append({'depth': depth, 'id': int(m.group(3), 16), 'cmd': int(m.group(4), 16), 'shown': True,
                      'area': tuple(float(m.group(i)) for i in (6, 7, 8, 9)), 'caption': m.group(10).rstrip("'"),
                      'up': stack[-1] if stack else None})
        stack.append(len(nodes) - 1)
    return nodes


def under(nodes, i, top):
    while i is not None:
        if i == top:
            return True
        i = nodes[i]['up']
    return False


def page(con):
    """what the open Graphic page looks like, or None when no Settings dialog is shown"""
    nodes = tree(con)
    tops = [i for i, n in enumerate(nodes) if n['id'] == SETTINGS and n['shown']]
    if not tops:
        return None
    top = tops[0]
    mine = [n for i, n in enumerate(nodes) if under(nodes, i, top)]
    one = lambda ident: next((n for n in mine if n['id'] == ident), None)  # noqa: E731
    combo = next((i for i, n in enumerate(nodes) if n['id'] == COMBO and under(nodes, i, top)), None)
    radios = [n for n in mine if n['id'] == 0 and n['cmd'] in (1, 2, 3) and n['shown'] and
              n['area'][3] - n['area'][1] < 30 and 200 < n['area'][0] < 430]
    rows = [n for i, n in enumerate(nodes) if combo is not None and nodes[i]['up'] == combo and n['shown'] and
            re.match(r'\s*\d+ x\s*\d+', n['caption'])]
    d, f = one(DEFAULTS), one(FULL)
    return {'quality buttons shown': len(radios),
            'Defaults': (d['area'], d['shown']) if d else None,
            'Full Screen Mode': (f['area'], f['shown']) if f else None,
            'Screen Size list rows open': len(rows),
            'our controls shown': sum(1 for ident in OURS if (one(ident) or {}).get('shown')),
            'graphic page shown': bool((one(GRAPHIC) or {}).get('shown'))}


def where(con, ident):
    out = qa.call(con, 'coop.ui where %08X' % ident).split()
    return None if len(out) < 5 or out[1] == 'none' else tuple(float(v) for v in out[1:5])


SCALE = [1.0]


def click(con, rect):
    qa.call(con, 'click %d %d' % ((rect[0] + rect[2]) / 2 * SCALE[0], (rect[1] + rect[3]) / 2 * SCALE[0]))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    opt = lambda name, default: sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default  # noqa: E731
    if not args:
        sys.exit(__doc__)
    con, rounds, shots = qa.console(args[0]), int(opt('--rounds', '2')), opt('--shots', '')
    SCALE[0] = float(opt('--scale', '1'))
    # the menu's Settings button: the first shown button with that caption (its id differs between the menus)
    button = next((n for n in tree(con) if n['caption'] == 'Settings' and n['shown'] and n['id'] not in (0, SETTINGS)), None)
    if not button or not where(con, button['id']):
        sys.exit('no shown "Settings" button: open the Options menu (the Spore button) or the pause menu first')
    open_at = where(con, button['id'])
    failed, n_shot = [], [0]

    def shot(name):
        if shots:
            n_shot[0] += 1
            qa.call(con, 'shot %s' % os.path.join(shots, '%02d_%s.png' % (n_shot[0], name)).replace('\\', '/'))

    def opened(step):
        click(con, open_at)
        for _ in range(20):
            time.sleep(0.5)
            p = page(con)
            if p and p['our controls shown']:
                time.sleep(1.5)  # our refresh has run on it
                p = page(con)
                shot(step.replace(' ', '_'))
                return p
        failed.append(step + ': Settings did not open with our controls')
        return page(con)

    def same(step, now, first):
        bad = ['%s: %s (first: %s)' % (k, now.get(k) if now else None, v) for k, v in first.items()
               if not now or now.get(k) != v]
        print('%-28s %s' % (step, 'same' if not bad else 'DIFFERENT: ' + '; '.join(bad)))
        if bad:
            failed.append(step)

    def close(ident):
        r = where(con, ident)
        if r:
            click(con, r)
        time.sleep(2.5)

    first = opened('first opening')
    print('first opening:', first)
    if not first or first['quality buttons shown'] != 21 or first['Screen Size list rows open'] or \
            first['our controls shown'] != len(OURS):
        failed.append('first opening')
    for r in range(1, rounds + 1):
        close(ACCEPT)
        same('round %d after Accept' % r, opened('round %d after Accept' % r), first)
        close(CANCEL)
        same('round %d after Cancel' % r, opened('round %d after Cancel' % r), first)
        for name, ident in PAGES:
            tab = next((n for n in tree(con) if n['cmd'] == ident and n['shown']), None)
            spot = where(con, tab['id']) if tab else None
            if name == 'Control' and (not tab or 'enabled=0' in qa.call(con, 'coop.ui where %08X' % tab['id'])):
                continue
            if not spot:
                failed.append('no %s tab' % name)
                continue
            click(con, spot)
            time.sleep(1.5)
            if not where(con, ident):
                failed.append('round %d: the %s page is not shown (the dialog gone?)' % (r, name))
                print('round %d tab %-16s NOT SHOWN' % (r, name))
            shot('round%d_tab_%s' % (r, name.split()[0]))
        same('round %d after the tabs' % r, page(con), first)
    close(CANCEL)
    print('FAIL: ' + '; '.join(failed) if failed else 'PASS')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
