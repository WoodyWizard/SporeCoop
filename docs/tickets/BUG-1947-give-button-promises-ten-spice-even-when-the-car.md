---
id: BUG-1947
title: Give button promises ten spice even when the cargo has fewer
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: F9 audit following BUG-1050 and BUG-1518
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 6e6bd535, 2e0c3ef5
tests: ui_cargo, space_give_pick
switch: core.ui_cargo_amount
signature:
docs:
related: BUG-1050, BUG-1062, BUG-1518
---

## Report
In Space, give 10 units out of 14 and look at the same F9 button. It still offers 10 even though the next click only transfers four.

## Root cause
The button and its long-name fallback used the same hard-coded quantity. The inventory handler already clamped a gift to the first stack.

## Fix
Use the same limit for dispatch and display. Format the exact quantity once in the five supported languages, including when the recipient name is shortened.

## Verification
- FAIL in out/lab/20261219-134500. After 14 -> 4 the label still said Give 10 to Bob. The next click sent 4.
- PASS in out/lab/20261219-135243. The first button offered 10 and the second offered 4. The two inventories went from 14 and 1 to 0 and 15. The button disappeared on empty.
- PASS in out/lab/20261219-140517. F9 showed four units and the same partner in Russian, Hungarian, Spanish, Chinese and English before the second click.

## History
- 2026-12-19: opened, corrected in 6e6bd535 and verified.
- 2026-12-19: released in 0.8.9.
