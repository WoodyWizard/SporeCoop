---
id: BUG-2144
title: Autosave announces completion before the queued save has been confirmed
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-save
commits: 1ee16133
tests: tests/store_tests.cpp (test_autosave_confirmed_completion_bug2144)
signature:
docs:
related: BUG-0864, BUG-1365, BUG-1413
---

## Report
The host feed and guest notice both say Autosave completed immediately after the engine accepts a posted
request. A request whose completion never arrives can still produce both success notices.

## Root cause
world::save_game posts a message and returns true before the game processes it (world.cpp:971-984).
autosave.cpp:76-89 treats that return as completion. The separate Clock::saved and Clock::tick logic counts
actual confirmations or a lost post after 30 seconds. Neither check gates the success message.

## Fix
Separated autosave queueing, retry, external save observation, and completion announcement across
`mods/coop/autosave.h`, `mods/coop/autosave.cpp`, `mods/coop/world.h`, `mods/coop/world.cpp`,
`mods/coop/player_store.h`, `mods/coop/store.h`, and `mods/coop/store.cpp`. Added `world::SaveReqTracker` and
optional `autosave_req` tagging on `world::save_game(err, req)` so `SaveGame_MessageHandler` and
`world::on_host_save()` prove whether a confirmed campaign write belongs to the outstanding autosave request
rather than a manual save, world-share save, dropped post, or snapshot. Added read-only `store::campaign_saves()`,
`store::last_saved_world()`, and `store::last_saved_at()` backed by `StoreHost::last_campaign_save` (preserving
`store.cpp -> world.cpp` = 0). `autosave::try_task()` now logs queueing silently and validates the captured slot
against the live world before posting, while `autosave::tick()` announces `"Autosave completed"` once per side
only when a confirmed campaign save matches both the active slot and `world::confirmed_autosave_req()`. External
manual/share saves still update `Clock::observed_save()` to preserve manual-save timer semantics without
completing an outstanding autosave post.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/autosave.cpp`, `mods/coop/store.cpp`, `pstore::StoreHost`, and `world::SaveReqTracker` (`tests/store_tests.cpp`); live Wine lab (`autosave_timer`, `autosave_milestone`) queued for integration pass.
switch: none (confirmation-correlation invariant; keeps existing `world.autosave` fix switch intact)
- Pre-fix FAIL (`tests/store_tests.cpp` `test_autosave_confirmed_completion_bug2144` under ASan+UBSan against pre-fix `mods/coop/autosave.cpp`): `store_tests: 13 FAILED`, reproducing immediate host+guest completion notices at post time, false notices on timed-out/expired posts, duplicate notices on retry, and cross-slot confirmation when `game2/planet.spo` saved.
- Post-fix PASS (`1ee16133`, ASan+UBSan `build/host/asan-ubsan/store_tests`): `store_tests: all passed`, verifying refused posts stay silent and retry cleanly, queued posts stay silent until matching confirmation (producing one notice per side once), expired posts stay silent and reject late saves before re-arming, manual saves / world-share saves / direct Save & Exit / snapshots / scenario saves / other-slot saves cannot complete an outstanding request while preserving manual-save timer semantics, deferred `try_task` aborts on slot switch, and `SaveReqTracker` handles drops, manual overrides, and trailing manual saves.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (`net_out_edges=0`, `store.cpp -> world.cpp` absent), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-29: Fixed on `fix/l4b-save` (`1ee16133`) and verified with ASan+UBSan `store_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
