---
id: BUG-2203
title: A species line from the previous campaign can overwrite the next save after kStored
status: fixed
kind: bug
stage: Tribe, Civ
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-world
commits: fb8c26e3, 5b0290d0
tests: tests/species_tests.cpp
switch: none (campaign-bound species_line store authority and kStored acceptance invariant; no runtime disable switch)
signature:
docs:
related: BUG-1270, BUG-1793, BUG-1867
---

## Report
A guest has different saved designs in campaigns A and B. After switching from A to B in one session, the host
can offer B's correct line, then overwrite it with A's line on the next save without receiving a new row. A
guest retaining an outfit or design from A can also ignore the offered references for B.

## Root cause
mods/coop/species_line.cpp:802-815 resets the offered set on a store change but retains g_rows. host_tick marks
an offer sent at 893-895. That unlocks store_save at 831-846 even if the row belongs to A. On the receiving side
take_row at 1079-1091 accepts B's stored references only when g_own has none. Session reset clears these rows at
1189-1219. BUG-1793 protected a stored row before an offer, leaving this post-offer window.

## Fix
Updated `mods/coop/species_line.cpp` to bind host rows, offers, store writes, and guest references to the
active campaign:
- Tracked `g_store_world` (`"<slot>/<planet>"`), `g_store_serial`, and per-guest `g_row_confirmed` on the host.
  On a confirmed campaign switch (`g_store_serial != 0 && g_store_world != st->world`) or return to `kMenu`,
  `sync_store_serial()` retires prior `g_rows`, `g_offered`, `g_row_confirmed`, and `g_seen_at` via
  `retire_host_campaign_rows()`.
- Preserved live confirmed rows on first save of an unbound new empty campaign (`g_store_serial == 0` and no
  pre-existing record on disk for that guest) and across same-campaign stage changes / same-slot reopens
  (`g_store_world == st->world`), while clearing menu-time offers when loading an existing saved campaign.
- Updated `store_put()` and `store_save()` to write only guests in `g_row_confirmed` for the exact bound store,
  refused pre-offer `kRow` packets on the host, and cleared `g_row_confirmed` / `g_rows` on `store_adopt`.
- On the guest side, tracked `g_own_local_edit_before_stored` and Space-deferred `g_stored_creature_world`:
  `take_row(kStored)` authoritatively replaces or clears prior-campaign references (re-packing and
  re-publishing cleanly), while `LIFECYCLE_HOOK("species.world_change")` keeps host-authoritative campaign
  retirement on the host and preserves guest `g_stored_seen` / `g_own` across `kMenu` and local world loads
  (hot-join, stage transitions, evolution reloads, and loading campaign B after `kStored(B)` arrived), only
  clearing a Space-deferred `g_stored_creature` if the guest enters a different planet.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/species_line.cpp` (`tests/species_tests.cpp`); live Wine lab (`species_line`) queued for integration pass.
switch: none (campaign-bound species_line store authority and kStored acceptance invariant; no runtime disable switch)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/species_tests` `test_bug2203_campaign_switch_species_line`):
  6 FAILED: post-offer save of B overwrote design 202 with A's 101 in memory and after reload (2 checks),
  guest retaining A's 101 ignored B's `kStored` 202, saving empty C wrote B's 203, guest receiving empty C's
  `kStored` retained B's designs, and same-campaign stage reopen failed to persist Tribe outfit 505.
- Post-fix PASS (`fb8c26e3`, ASan+UBSan `build/host/asan-ubsan/species_tests`):
  `species_tests: all passed`, verifying A -> B post-offer saves and parsed reloads keep 202, guest accepts
  and publishes B's 202, empty C stays clean on both host and guest, pre-offer stale `kRow` from A is refused,
  first save + repeat save of a new campaign preserve 303, same-campaign Tribe -> Civ stage change / reopen
  preserves 505 + 303, `store_adopt` re-offers cleanly, and menu-to-saved-B preserves 202.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check`, and `python3 tools/dep_cycles.py --forbid creations.cpp:species_line.cpp`
  (PASS: 0 edges).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in fb8c26e3 on fix/l4b-world; verified pre-fix FAIL (6 failed) -> post-fix PASS in `tests/species_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: Full nightly suite caught hot-join and Tribe->Civ `kMenu` reload deadlock caused by wiping guest `g_stored_seen` on guest `kWorldChange` (`civ_own_species_hostmode`, `campaign_tc2`, `campaign_tribe_latecut`); fixed in `5b0290d0` by preserving host-authoritative `kStored` across guest `kMenu`/world loads while still guarding Space-deferred `g_stored_creature` via `g_stored_creature_world`. Verified LIVE PASS in `out/lab/20261230-144823` (`civ_own_species_hostmode` OK 97 s, `species_line` OK 56 s, `civ_guest_editors` OK 131 s; `line_stages` synced both Civ arrival designs in 46 ms with 0 lifecycle residuals).
- 2026-12-30: released in 0.8.16.
