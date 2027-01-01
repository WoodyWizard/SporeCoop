---
id: BUG-2252
title: Gate premature own-species and appeared toasts and hide partner puppets during Creature cinematics
status: fixed
kind: bug
stage: Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-creature
commits: 0af3cdb8
tests: tests/core_tests.cpp, make test
switch: puppets.hide_in_cinematic
signature: "hidden: guest loading world"
docs:
related: BUG-0066, BUG-0345, BUG-0923, BUG-1435
---

## Report
Three presentation bugs appeared during Creature stage joins, reconnects, and cutscenes (W2-20, W2-40, W2-12, W1B2-05):
1. Guest's `"plays its own creature"` toast and world record could fire prematurely during intro/migration cinematics, unhatched egg, waiting hatchling, or active world transfer/load.
2. When a Guest reconnected from the same world while Host was sharing its save, Host spawned a puppet and fired `"appeared in the world"` from the Guest's stale pre-reload frames before the Guest reloaded.
3. Partner puppets remained visibly standing in frame during local Creature cinematics.

## Root cause
- `creations::own_world_tick()` in `mods/coop/creations.cpp` checked only `game::avatar()` in Creature stage, without checking cinematics, egg/hatchling state, world receive progress (`world::progress`), queued world load (`world::load_queued`), or stage teardown (`game::leaving_stage`). (Note: `world::load_in_progress(now)` is a 30 s UDP keepalive grace window that never clears early, so `world::progress` + `world::load_queued` + `game::leaving_stage` accurately represent active transfer/load without stalling post-load announcements.)
- `coop_core::drive_puppet()` and `spawn_task()` in `mods/coop/puppets.cpp` did not suppress Host visibility while `r.load_wait || world::share_in_flight(r.id)` was active.
- `drive_puppet()` had no visual-only hiding of Creature puppets during `world::cinematic_playing()`. Verified against `SporeApp.exe` (`cCreatureView::Update` `0x00E8C100..0x00E8C385`): clearing `[c+0x135]` causes `cCreatureView::Update` to return early without re-enabling `[model+4] & 1`, so `game::set_creature_visible(p, false/true)` toggles `+0x135`, `+0xB58 & 0x800`, `AnimatedCreature+0x80`, and `[model+4] & 1` cleanly without despawning the puppet.

## Fix
- Added pure helpers `own_world_creature_ready`, `puppet_visible_on_host_load`, and `should_hide_puppet_in_cinematic` in `mods/coop/game.h`.
- Gated `creations::own_world_tick()` for `kCreature` in `mods/coop/creations.cpp` via `game::own_world_creature_ready(...)`.
- Gated Host puppet visibility in `mods/coop/puppets.cpp` (`drive_puppet`, `spawn_task`, `puppet_why`) via `game::puppet_visible_on_host_load(...)`.
- Added `COOP_FIX("puppets.hide_in_cinematic", "BUG-2252")` (default on) and `sync_cinematic_puppet_visibility(Remote& r)` in `mods/coop/puppets.cpp` to visually hide partner Creature puppets via `game::set_creature_visible(p, false)` during local Creature cinematics without despawning/destroying them (preserving `coop.status` and `BUG-0066` cinematic invariants), tracking hidden puppets via `game::LiveRef` inside `puppets.models` lifecycle state and restoring visibility when the cinematic ends.
- Added unit tests in `tests/core_tests.cpp`.

## Verification
- no-fail-run: live Wine reproduction and pass runs deferred to post-merge lab verification; pure-logic unit tests verified under ASan/UBSan (`tests/core_tests.cpp`).
- Post-fix unit PASS: `make test` (`core_tests`).

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W2-20, W2-40, W2-12, W1B2-05).
- 2026-12-31: fixed in `0af3cdb8` on `fix-0817-creature`.
- 2026-12-31: released in 0.8.17.
