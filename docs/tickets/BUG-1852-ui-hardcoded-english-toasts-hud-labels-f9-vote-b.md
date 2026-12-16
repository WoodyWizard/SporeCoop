---
id: BUG-1852
title: UI: hardcoded English toasts/HUD labels, F9 vote banner overlapping host address, and unclear Group Difficulty tooltip
status: fixed
kind: bug
stage: UI
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:39:25, 02:41:45) and full hardcoded-string audit
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 5a1c217e
tests: tests/text_tests.cpp, ui_dropdowns_i18n
signature:
docs:
related:
---

## Report
Russian sessions displayed dozens of hardcoded English toasts and an English top-right Pack HUD bar; long Russian stage-transition vote lines wrapped vertically over 'Адрес хоста:' in the F9 lobby; the Group Difficulty tooltip did not explain that 200% is a 4x swing and mixed English 'GA'.

## Root cause
(1) busy_model.h, host_busy.cpp, dna_ledger.h, social.cpp, tribe.cpp, puppets.cpp, creations.cpp, teamplay.cpp, coop.cpp, session_glue.cpp, and others bypassed i18n::tr; (2) coop_ui.cpp:1536-1537 placed D.address and D.world 2 px apart without cut_caption clamping, so 727 px Russian vote captions wrapped upward over D.address; (3) i18n.h:1932-1934 used 'GA' and understated 200% scaling.

## Fix
Added 214 5-language (EN/RU/HU/ES/ZH) i18n entries in mods/coop/i18n.h and localized all hardcoded toasts, HUD labels (including Pack HUD bar), lobby stages, vote banners, and save blockers; clamped D.world and D.address via cut_caption to <= 680 px in coop_ui.cpp so vote captions never wrap over Host address; updated all.party_difficulty labels/tooltips across all 5 languages to clarify 200% (4x combat swing) and Auto scaling and remove mixed 'GA'.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4, 00:39:25, 02:41:45).
- PASS make test (tests/text_tests.cpp, glyph_lint 0 problems) and PASS ui_dropdowns_i18n in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 5a1c217e and verified for 0.8.8.5.
