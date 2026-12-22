---
id: BUG-2020
title: UI/i18n: fix Russian plurals in parts unlock, duplicate/incomplete evolution and Outfitter vote toasts, lowercase queued-order toast, Galaxy Race (None), Civ stray colon and toast right-edge clipping
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 6c6ea6b2, d92c94aa
tests: tests/text_tests.cpp, tests/rivals_tests.cpp, rivals_presets, rivals_civ
switch: none (UI text/plural/layout formatting)
signature:
docs:
related:
---

## Report
Several Russian-locale grammar, formatting, and toast layout issues were observed in playtests:
- Parts unlock notices showed broken Russian plural agreement (`2 новых частей` instead of `2 новые части`) and used singular `: она уже есть и в вашем редакторе` even when multiple parts unlocked.
- In `core.editor_now` mode, guests received two simultaneous evolution toasts (both the Evolve-now offer and the host's broadcast confirmation), the Russian offer text ended abruptly (`чтобы тоже`), Tribal Outfitter votes announced `начинается эволюция` instead of `Открывается редактор снаряжения племени`, and repeat clicks while an editor was opening could re-enter vote logic.
- Civ queued-order toasts started with lowercase Russian phrases (`ваш приказ`, `ваша покупка`, `продажа техники`, `покупка города`).
- The F9 Rivals page displayed `Прогресс гонки (Нет)` in the Galaxy Menu (`Stage::None`), and Civ/Tribe race rows rendered `захв. 6/5` when captured cities exceeded the win threshold.
- Wide uppercase/Cyrillic toasts (e.g. `У нации DERMOGEN новые постройки и техника`) clipped their rightmost letters inside the toast label box.

## Root cause
Observed in `parts.cpp`, `vote.cpp`, `i18n.h`, `rivals.cpp`, and `notify.cpp`:
- `parts.cpp` only branched on `n == 1` vs `n > 1` and always appended the singular `: it is in your editor too` key.
- `vote.cpp` used `notice(..., -1)` in the `now_ok` branch alongside `broadcast_offer`, omitted a `designs::outfit_texts` check in `start_vote` for `g_vote_done`, and did not guard `g_submit_later || g_submit_queued` inside the host vote branch.
- `i18n.h` stored lowercase translations for the Civ `say_host_away` subject keys and an incomplete Russian evolution offer phrase.
- `rivals.cpp` rendered Section C (Race progress) even when `!valid_stage(cur_st)` in the Galaxy Menu and formatted progress as `primary/need`.
- `notify.cpp` wrapped at `label_max - 34.f` and clamped each label window rect to `min(text_w(line), label_max)`, clipping lines whose actual Spore glyph advance exceeded the estimate.

## Fix
- `mods/coop/i18n.h` & `mods/coop/parts.cpp`: added `ru_plural_form()`, `parts_count_text()`, and `parts_in_editor_suffix()` plus 5-language `: they are in your editor too` so 1 / 2..4 / 5+ Russian plurals and singular/plural editor suffixes agree for both creature and cell parts.
- `mods/coop/vote.cpp` & `mods/coop/i18n.h`: completed the Russian `evolves now` offer copy (`чтобы присоединиться`), made the host's `evolves now (the others may evolve too)` confirmation local-only (`feed` + `chat_log`), set `g_vote_done` to capitalized `Tribal Outfitter opens` / `The editor opens` / `Evolution starts`, and guarded `if (g_submit_later || g_submit_queued) return false;` before starting a host vote.
- `mods/coop/i18n.h`: capitalized Russian/Hungarian/Spanish Civ queued-order phrases (`your command`, `your purchase`, `selling your vehicle`, `your purchase of the city`, plus aliases).
- `mods/coop/rivals.cpp`: gated Section C (Race progress) on `valid_stage(cur_st)` (omitted in Galaxy Menu) and formatted Civ/Tribe race counts as `(cap. N, goal M)` / `(захв. N, цель M)`.
- `mods/coop/notify.cpp`: tightened `wrap_px` to `label_max - 48.f` and sized left-aligned toast label rects to full `68.f + label_max`.
- `tests/text_tests.cpp` & `tests/rivals_tests.cpp`: added unit tests for RU plural forms, capitalization, toast wrapping, and `Stage::None` guard.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (0.8.8.7/0.8.9) frame verification + host unit suite
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `text_tests` RU plural/suffix checks and `rivals_tests`): PASS
- Live SPORE-lab PASS: `20261222-130733` (`rivals_presets`), `20261222-130347` (`rivals_civ`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 6c6ea6b2, d92c94aa; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
