---
id: BUG-1804
title: "Civ/Tribe Rivals: sync-check reports persistent p0/pN mismatch for fog-of-war hidden cursors, and held guest Civ commands expire silently at 120s with no planner-wait toast"
status: fixed
kind: bug
stage: Tribe, Civ
reported: 2026-12-11
source: Overnight v0.8.8 DeepSeek playtest marathon (06-tribe-rivals-editors, 08-civ-rivals-4p)
role: both
versions: 0.8.8
fixed_in: 0.8.8.1
branch: main
commits: 2f5f784b
tests: make test, validate_tests, rivals_civ, rivals_tribe, civ_coop, rp_rivals_planners
switch: civ.cmd_hold
signature:
docs:
related: BUG-1692, BUG-0693, BUG-1690
---

## Report
1. In `06-tribe-rivals-editors` (`20261211-061345`) and `08-civ-rivals-4p` (`20261211-073640`), every `sync-check` (20/20) reported `MISMATCH: p: 1 missing on the guest (p0), p: 1 extra on the guest (p1/p2/p3)`.
2. In `08-civ-rivals-4p` (`PLAYTEST-001/004/007`), 11 Guest Civ commands held during Host Building Editor visits expired silently at 120 s with no log or notice, and Guests received no toast when sending commands while Host had City Planner open.

## Root cause
1. `mods/coop/puppets.cpp` (`BUG-1692`) hides non-allied rival 3D RTS cursors in Tribe Rivals and Civ Rivals for fog-of-war privacy, but `mods/coop/coop.cpp` (`p.players_out`) omitted that condition so `diagmsg.h` still compared hidden rival `p<id>` markers.
2. `mods/coop/net/held_cmds.h` hardcoded `kMaxAge = 120` s (shorter than typical 3-8 min Building Editor sessions) and dropped expired commands silently; `mods/coop/civ.cpp` checked only `local_play()` (not `host_busy::waiting()`) before calling `say_host_away()`, and held planner-paused commands without logging.

## Fix
1. Excluded non-allied Tribe/Civ Rivals fog-of-war hidden cursors from `p.players_out` in `mods/coop/coop.cpp` (allied rivals continue to be compared normally).
2. Increased `net::HeldCommands::kMaxAge` to `600` s and added an `on_drop(cmd, wrong_world)` callback to `HeldCommands::drain()` and `busy_model::HeldPump::tick()`.
3. Updated `mods/coop/civ.cpp` to log held commands during Host City Planner, log expired held commands, send a throttled localized `MSG_NOTICE` (`"your queued action expired while host was away"`, 5 languages in `mods/coop/i18n.h`), and trigger `say_host_away()` when `local_play() || host_busy::waiting()`.
4. Added unit tests in `tests/validate_tests.cpp` verifying 5-minute held command execution and `on_drop` callbacks.

## Verification
- FAIL run: overnight v0.8.8 playtest `out/ai-playtest/overnight-0.8.8-20261211-025418` (`06-tribe-rivals-editors` and `08-civ-rivals-4p`: 20/20 `sync-check` mismatches on `p0`/`pN`, 11 silent command drops).
- PASS run: `make test` (10/10 PASS including `validate_tests` and 0 missing `i18n.h` keys), live `SPORE-lab` runs `20261211-112832` (`rivals_civ`, `rivals_tribe`, `civ_coop` PASS with 0 `sync-check` mismatches) and `20261211-113814` (`rp_rivals_planners`: `sync-check: OK with player 1 'Bob' (Civilization BF000B7B, 14 objects compared)`).

## History
- 2026-12-11: Filed from forensic audit of v0.8.8 overnight marathon.
- 2026-12-11: Fixed in `2f5f784b`, verified in `make test` and live lab `20261211-112832` / `20261211-113814`.
