#!/usr/bin/env python3
"""Real-player UI vertical slice: Settings dropdowns (#227), Escape/outside-click, Hide IP, and 5-language layout check.

1. Starts two instances on `creature` and opens F9 on host.
2. Walks every Settings page (`setprev` / `setnext`), finds multi-option dropdown rows (`dd0` + `dd1` appear on click),
   verifies:
   - real click on a dropdown button opens `dd0..ddN` options (`vis=True`) and hides hover tooltips,
   - real click on `dd1` updates the setting value and closes the dropdown,
   - reopening a dropdown and clicking outside (`dd_catch`) closes the dropdown cleanly while keeping F9 open,
   - reopening a dropdown and pressing `key esc` closes the dropdown first without opening the Pause Menu,
   - pressing `key esc` again closes F9 without opening the Pause Menu (`Resume Game` not shown).
3. Verifies streamer mode (`hide_ip=1`) masks IPv4 addresses on Lobby + Recent/Join without leaking raw octets.
4. Runs `layout_problems(host)` across ALL 5 languages (`en`, `ru`, `hu`, `es`, `zh`) on Lobby, Settings (every page),
   and Rivals tab, asserting 0 clipped buttons, 0 overlapping labels, and 0 `????` mojibake strings.
5. Captures keyframe screenshots for visual_audit and verifies 0 faults on both games.

  SPORE_LANE=2 python3 tools/tests/coop_ui_dropdowns_i18n.py
"""
import re
import time

import twoinst
import uifind
from coop_ui import Ui, layout_problems
from twoinst import Checks, keyframe, start

IPV4_RE = re.compile(r'\b\d{1,3}(?:\.\d{1,3}){3}\b')
LANGS = ('en', 'ru', 'hu', 'es', 'zh')


def wait_for(pred, timeout=8.0, step=0.25):
    t0 = time.time()
    while time.time() - t0 < timeout:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return False


def dropdown_opts(st):
    opts = []
    for i in range(16):
        w = st.get(f'dd{i}')
        if w and w.get('vis'):
            opts.append((f'dd{i}', w))
    return opts


def main():
    twoinst.forget_settings()
    host, guest = start('creature')
    ck = Checks()
    hu, gu = Ui(host, 'host'), Ui(guest, 'guest')
    time.sleep(1.5)

    host.call('coop.uistate lang en')
    guest.call('coop.uistate lang en')
    host.call('coop.uistate hide_ip 0')
    host.call('coop.uistate 1')
    time.sleep(0.5)

    # 1. Open Settings page via real click and discover all dropdown rows across all pages
    ck(hu.click('settings'), 'host opened Settings page by real click')
    time.sleep(0.4)
    st = hu.state()
    ck(st.get('page') == 'settings', f'host is on settings page (page={st.get("page")})')

    dropdown_rows_tested = []
    tested_escape_and_outside = False

    # Rewind to first settings page
    for _ in range(6):
        st = hu.state()
        if st.get('setprev') and st['setprev'].get('vis'):
            hu.click('setprev')
            time.sleep(0.3)
        else:
            break

    seen_pages = set()
    for page_idx in range(6):
        st = hu.state()
        sets = st.get('sets') or {}
        page_sig = tuple(sorted(sets.keys()))
        if page_sig in seen_pages:
            break
        seen_pages.add(page_sig)
        for key, info in sorted(sets.items(), key=lambda kv: kv[1]['row']):
            if not info.get('en') or key == 'display.borderless':
                continue
            btn_name = f"set{info['row']}"
            w = st.get(btn_name)
            if not w or not w.get('vis'):
                continue
            # Click setting button to see if it opens a dropdown overlay (GitHub #227)
            hu.click(btn_name)
            time.sleep(0.25)
            st2 = hu.state()
            opts = dropdown_opts(st2)
            if len(opts) >= 2:
                dropdown_rows_tested.append((key, len(opts)))
                print(f'  dropdown {key} (page {page_idx}): {len(opts)} options {[o[1]["text"] for o in opts]}',
                      flush=True)
                if len(dropdown_rows_tested) == 1:
                    keyframe('ui_dropdown_open', f'dropdown {key} open')
                # Verify tooltip is hidden while dropdown is open
                tip = st2.get('tooltip')
                ck(not tip or not tip.get('vis'), f'tooltip hidden while dropdown {key} is open')

                if not tested_escape_and_outside:
                    tested_escape_and_outside = True
                    # Outside-click on dialog corner (dd_catch) must close dropdown without closing F9
                    dlg = st2.get('window') or st2.get('back')
                    ox, oy = (dlg['rect'][0] + 12, dlg['rect'][1] + 12) if dlg else (380, 260)
                    host.call(f'click {ox} {oy}')
                    host.call('wait.frames 8 4000')
                    st_out = hu.state()
                    ck(not dropdown_opts(st_out) and st_out.get('open') == '1',
                       f'outside click closed dropdown {key} while keeping F9 open')

                    # Reopen dropdown -> Escape closes dropdown first, Pause Menu must NOT open
                    hu.click(btn_name)
                    time.sleep(0.25)
                    ck(len(dropdown_opts(hu.state())) >= 2, f'reopened dropdown {key} before Escape check')
                    host.call('key esc')
                    host.call('wait.frames 10 4000')
                    st_esc = hu.state()
                    ck(not dropdown_opts(st_esc) and st_esc.get('open') == '1' and not uifind.shown(host, 'Resume Game'),
                       f'first Escape closed dropdown {key} only (F9 open={st_esc.get("open")}, pause=False)')

                    # Reopen dropdown and pick a different option (dd1 or dd0) via real click
                    hu.click(btn_name)
                    time.sleep(0.25)
                    cur_opts = dropdown_opts(hu.state())
                    pick_name = next((nm for nm, ow in cur_opts if not ow['text'].startswith(('* ', '> '))), cur_opts[0][0])
                    old_val = info['v']
                    hu.click(pick_name)
                    time.sleep(0.3)
                    st_pick = hu.state()
                    new_val = (st_pick.get('sets') or {}).get(key, {}).get('v', old_val)
                    ck(not dropdown_opts(st_pick) and new_val != old_val,
                       f'picking {pick_name} on {key} changed value {old_val} -> {new_val} and closed dropdown')
                    # Restore original option so session stays clean
                    hu.click(btn_name)
                    time.sleep(0.25)
                    hu.click(cur_opts[0][0])
                    time.sleep(0.25)
                else:
                    # Pick current or close via Escape
                    host.call('key esc')
                    host.call('wait.frames 8 4000')
                    ck(not dropdown_opts(hu.state()), f'Escape closed dropdown {key}')
            else:
                # Was a toggle button; toggle it back so settings remain clean
                hu.click(btn_name)
                time.sleep(0.2)

        st = hu.state()
        if st.get('setnext') and st['setnext'].get('vis'):
            hu.click('setnext')
            time.sleep(0.3)
        else:
            break

    ck(len(dropdown_rows_tested) >= 4,
       f'exercised >= 4 multi-option Settings dropdowns by real click (found {len(dropdown_rows_tested)}: '
       f'{[k for k, _ in dropdown_rows_tested]})')
    ck(tested_escape_and_outside, 'verified outside-click and Escape-closes-dropdown-first behavior')

    # 2. Second Escape closes F9 without opening Pause Menu behind it
    host.call('key esc')
    host.call('wait.frames 12 4000')
    st_closed = hu.state()
    ck(st_closed.get('open') == '0' and not uifind.shown(host, 'Resume Game'),
       f'Escape closed F9 cleanly without opening Pause Menu (open={st_closed.get("open")})')

    # 3. Streamer mode hide_ip masks IP on Lobby and Recent lines (even if toggled while Settings was open)
    host.call('coop.uistate hide_ip 1')
    host.call('coop.uistate 1')
    time.sleep(0.4)
    if hu.state().get('page') == 'settings':
        hu.click('setback')
        time.sleep(0.3)
    raw_mask = host.call('coop.uistate')['out']
    st_mask = hu.state()
    haddr = st_mask.get('hostaddr', '')
    recent_lines = [ln for ln in raw_mask.splitlines() if ln.startswith('recent ')]
    ck('***.***.***.***:' in haddr and IPV4_RE.search(haddr) is None,
       f'hide_ip=1 masks Lobby hostaddr ({haddr!r})')
    ck(all(IPV4_RE.search(ln) is None for ln in recent_lines),
       f'hide_ip=1 masks all recent server entries ({recent_lines})')
    host.call('coop.uistate hide_ip 0')

    # 4. Layout & mojibake audit across ALL 5 languages (en, ru, hu, es, zh) on Lobby, Settings, and Rivals tab
    all_layout_probs = []
    mojibake_hits = []
    for lang in LANGS:
        host.call(f'coop.uistate lang {lang}')
        time.sleep(0.3)
        # Ensure we are on Lobby page
        pg_now = hu.state().get('page')
        if pg_now == 'settings':
            hu.click('setback')
            time.sleep(0.3)
        elif pg_now == 'rivals':
            hu.click('rback')
            time.sleep(0.3)
        raw_l = host.call('coop.uistate')['out']
        if '????' in raw_l:
            mojibake_hits.append(f'{lang}/lobby')
        for p in layout_problems(host):
            all_layout_probs.append(f'{lang}/lobby: {p}')

        # Settings pages (all pages)
        if hu.click('settings'):
            time.sleep(0.3)
            for _ in range(6):
                st = hu.state()
                if st.get('setprev') and st['setprev'].get('vis'):
                    hu.click('setprev')
                    time.sleep(0.2)
                else:
                    break
            for pg in range(6):
                raw_s = host.call('coop.uistate')['out']
                if '????' in raw_s:
                    mojibake_hits.append(f'{lang}/settings-p{pg}')
                for p in layout_problems(host):
                    all_layout_probs.append(f'{lang}/settings-p{pg}: {p}')
                if lang in ('ru', 'zh') and pg == 0:
                    keyframe(f'ui_settings_{lang}', f'Settings page 0 in {lang}')
                st = hu.state()
                if st.get('setnext') and st['setnext'].get('vis'):
                    hu.click('setnext')
                    time.sleep(0.25)
                else:
                    break
            hu.click('setback')
            time.sleep(0.3)

        # Rivals tab (if visible)
        if (hu.state().get('rivals') or {}).get('vis'):
            hu.click('rivals')
            time.sleep(0.3)
            raw_r = host.call('coop.uistate')['out']
            if '????' in raw_r:
                mojibake_hits.append(f'{lang}/rivals')
            for p in layout_problems(host):
                all_layout_probs.append(f'{lang}/rivals: {p}')
            if lang == 'ru':
                keyframe('ui_rivals_ru', 'Rivals tab in ru')
            hu.click('rback')
            time.sleep(0.3)

    if all_layout_probs:
        print('  layout problems:', flush=True)
        for p in all_layout_probs[:20]:
            print('   ', p, flush=True)
    ck(not all_layout_probs, f'0 layout problems across all 5 languages x Lobby/Settings/Rivals ({len(all_layout_probs)} found)')
    ck(not mojibake_hits, f'0 mojibake "????" hits across all 5 languages ({mojibake_hits})')

    host.call('coop.uistate lang en')
    host.call('coop.uistate 0')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
