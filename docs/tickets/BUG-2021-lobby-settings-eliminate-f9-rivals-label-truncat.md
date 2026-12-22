---
id: BUG-2021
title: Lobby/Settings: eliminate F9 Rivals label truncation, align Lobby disabled button state for Rivals-suppressed settings, preserve BaseDistance across lobby/save and warn on starter-tier Guest creature picks
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 6c6ea6b2
tests: tests/text_tests.cpp, tests/validate_tests.cpp, tests/rivals_tests.cpp, rivals_presets
switch: none (UI/settings/picker polish)
signature:
docs:
related:
---

## Report
In F9 Lobby and Settings under Rivals presets:
- Appending ` (выкл. в Соперниках)` directly to setting names truncated Russian setting labels to `Делить ДН...`, `Сложность ...`, `Нокаут вме...`.
- In Lobby (`kMenu`) with `All rivals` active, `off_in_rivals` settings (such as `Party difficulty`) still displayed their saved Together value (`200 %`) on an enabled button while saying they were off in Rivals, contradicting the in-stage masked view.
- `BaseDistance` edited in the lobby was wiped on session transitions or silently overwritten when loading an existing save, mid-stage changes in Tribe/Civ/Space gave no explanation that they apply to the next stage, and Civ Rivals catch-up could stall for 180-300 s after a player already held >50% of all contestable cities with no way for trailing players to skip.
- Guests in Lobby (`kMenu`) could pick an over-tier creature from My Creations without any warning, only to have it rejected after world load.

## Root cause
Observed in `coop_ui.cpp`, `rivals.cpp`, and `creations.cpp`:
- `coop_ui.cpp` appended ` (off in Rivals)` / ` (выкл. в Соперниках)` onto `D.set_label[i]`, only applied `masked ? 0 : v` and button disable to in-stage `masked` (not Lobby `riv_stage`), and allocated only 128 px to `D.set_tag[i]`.
- `rivals.cpp` cleared `g_lobby_config` in `SESSION_STATE("rivals.session")`, overwrote `g_state.config` unconditionally in `disk_load_if_opened()` without tracking explicit lobby `BaseDistance` edits or syncing `g_lobby_config.base_distance`, used the full 180-300 s catch-up timer even on mathematically decided Civ majority wins, and lacked a catch-up skip action.
- `creations.cpp` only checked starter-tier limits during active stage cycling/apply (`creation_exceeds_live_tier`), exposing no Lobby pre-check for `coop_ui.cpp`.

## Fix
- `mods/coop/coop_ui.cpp`: removed the inline ` (off in Rivals)` suffix from setting labels, widened `D.set_tag[i]` to 160 px with `off (Rivals)` / `выкл. (Соперн.)` while preserving full untruncated RU labels, displayed `value_label(id, 0)` and disabled clicks for both in-stage `masked` and Lobby `riv_stage` (preserving `BUG-1680` / `GD-65` `off_in_rivals` values and showing `Kept for Together: <val>` in the hover tooltip).
- `mods/coop/rivals.cpp`: preserved `g_lobby_config.base_distance` across session reset/offline->Host startup, tracked `g_lobby_dist_edited` so `disk_load_if_opened()` honors explicit lobby edits and syncs save values otherwise, annotated mid-stage Tribe/Civ/Space `Base distance` rows with `(next stage)` plus a localized notice on change, shortened mathematically decided Civ majority catch-up to 20 s, and added a wire-compatible `Skip catch-up` button for trailing players.
- `mods/coop/creations.cpp` & `mods/coop/coop_ui.cpp`: added `creation_exceeds_starter_tier()` / `choice_starter_blocked()` so Lobby (`kMenu`) immediately highlights over-tier Guest creature/cell picks in orange with `[high tier: blocked at start]` / `[высокий уровень: заблокируется на старте]` and a detailed hover tooltip.
- `tests/text_tests.cpp`, `tests/validate_tests.cpp`, `tests/rivals_tests.cpp`: added unit tests for RU label/tag widths, Lobby Rivals-suppressed settings parity, `BaseDistance` persistence, and Civ 20 s catch-up wrap-up + skip sentinel codec.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (0.8.8.7/0.8.9) visual verification + host unit suite
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `text_tests`, `validate_tests`, `rivals_tests`): PASS
- Live SPORE-lab PASS: `20261222-130733` (`rivals_presets`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 6c6ea6b2; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
