---
id: BUG-9380
title: Settings: the owner's Graphic page layout (3I) is off since 54; after Accept the reopened page lost the quality buttons, Defaults and Full Screen (the resolution list tidied windows of the dialog before)
status: fixed
kind: bug
stage: all
reported: 2026-12-01
source: owner report 2026-12-01 (72-dev)
role: local
versions: 0.7.8-lineages54-dev to 0.7.14.1-lineages72-dev
fixed_in: 0.7.14.1-lineages73-dev
branch: feat/lineages-alpha
commits: 1effb9e8
tests: tools/qa_win/settings_page.py (Windows QA, 2026-12-01): galaxy menu 1280 x 960 at 100 % and 125 %, pause menu in Creature, 800 x 600; coop.fix ui.resolution_fresh off = FAIL
signature: Settings reopened: the quality table without its buttons, Defaults drawn as a list row at [0 220 217 240], the Screen Size list open
docs: docs/06-testing.md#test-settings-page docs/re/graphics.md#graphics-settings-dialog-lifetime
related: BUG-9211 BUG-9191 BUG-9120
switch: ui.resolution_fresh ui.resolution_on_screen ui.settings_layout
---

## Report
Owner, 2026-12-01 (72-dev): "the options menu seems to have rewinded back to our old settings layout and does not work
fully in every scenario."

Two things were true:
* The old layout is what every build since 54 shows. The owner's own Graphic page (decision 3I: the Interface box with
  the Interface Size slider, Frame Rate in the Screen Size box, a Borderless Mode box under Full Screen Mode) was
  switched off in 54 (BUG-9211, `ui.settings_layout`) because the page broke after Accept, "on again once that is
  understood". It never was.
* With the new layout on, the Screen Size list ran below the screen from a small current resolution: the larger
  resolutions could not be picked.

## Root cause
Observed 2026-12-01 on a QA game (72-dev, `coop.fix ui.settings_layout on`, 1280 x 960, the UI tree after Accept and
a second opening):
* The game frees the Settings dialog when it closes (Accept or Cancel) and builds a new one at the next opening. The
  new combo box of the Screen Size list often gets the address of the old one (19BCDCE8 both times).
* `tidy_resolution_list` (decision 3J) remembered the list's buttons in a static and read them again only when the
  combo's address changed. With the same address it kept the buttons of the freed dialog. Those addresses now held
  other buttons of the new dialog: the quality table's radio buttons, Defaults, Full Screen Mode (and, on the MSI in
  BUG-9211, the Options menu's buttons: "the Options buttons as pills over it").
* Treated as list entries they were hidden (the entries that are not kept) or shown and moved into the list's rows
  (Defaults at [0 220 217 240], Player Model Quality's High at [0 180 217 200]), and the list counted as open.
* BUG-9211's two guesses (the page laid out twice in a kept dialog; a second hidden dialog found first) were not what
  happened here: the log shows "Graphic page laid out" for each opening and one Settings window in the tree.
* The old layout never ran this code (it runs only with the slider): this is why switching the layout off "fixed" it.

The list running off the screen: the short list is placed like Spore's own (the current resolution beside the combo),
but Spore's own list scrolls and ours shows every entry. From 1176 x 664 in a 1280 x 960 window the entries from
1920 x 1200 on were below the screen. Spore's scroll arrow (a small button without a caption) also stayed over an
entry.

## Fix
* `ui.resolution_fresh` (on): the list's buttons are read again for every dialog our controls are built in, and
  whenever a remembered button is no longer among the combo's windows. A renamed entry (no Hz) counts as the kept
  one. Off: remembered by the combo's address (the bug).
* `ui.resolution_on_screen` (on): the open list is moved up or down until all of it is on the screen (the screen
  divided by the Interface Size); when it is taller than the screen its lower end stays reachable. Spore's scroll
  arrows are hidden while our list is open. Off: where it fell.
* `ui.settings_layout` is on by default again: the owner's layout (3I) is what players get.
* tools/qa_win/settings_page.py: opens Settings, then Accept / open, Cancel / open and every tab for N rounds and
  compares the page with its first opening (21 quality buttons shown, Defaults and Full Screen Mode in place, the
  list closed, our four controls shown).

## Verification
Windows QA on TITAN, one QA game (profile DuoQACreatureHost), 2026-12-01, build of this change:
* FAIL (`coop.fix ui.resolution_fresh off`): `settings_page.py 9 --rounds 1`: the first opening after an earlier
  dialog already has 0 quality buttons, Defaults at [0 220 217 240], no Full Screen Mode, 17 list rows open.
* PASS (switch on): galaxy menu 1280 x 960, 2 rounds (7 openings): all "same". At Interface Size 125 % (`--scale
  1.25`), 1 round: PASS. Pause menu in a Creature game, 2 rounds with the Control tab: PASS. 800 x 600, 1 round: PASS.
* By hand: the Frame Rate arrows (144, 160, 170, back), saved and shown again after Accept (lineages-graphics.ini
  display=120,1, the field 120 at the next opening); Full Screen Mode and Borderless Mode untick each other; the list
  opened twice in one dialog, 1920 x 1440 (the second last entry) picked at 100 % and the whole list on the screen at
  100 %, 125 % and 800 x 600; the slider to 125 %, Accept, the UI at 125 %, back to 100 %.
* Not covered: a resolution change accepted (it needs a restart of the game), Full Screen Mode accepted, the MSI.
no-fail-run: Windows QA by hand and by tools/qa_win/settings_page.py (no lab on this PC).

## History
- 2026-12-01: reported by the owner; root cause found in the UI tree; fixed on feat/lineages-alpha.
- 2026-12-01: released in 0.7.14.1-lineages73-dev.
