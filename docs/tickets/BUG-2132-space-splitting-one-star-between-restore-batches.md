---
id: BUG-2132
title: Space: splitting one star between restore batches can drop both colonies
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-map
commits: b0f15d7d
tests: tests/space_tests.cpp (Space kept restore whole-star batch partitioning (BUG-2132))
signature:
docs:
related: BUG-1151, BUG-2124, BUG-2125, BUG-2126
---

## Report
Two colonies on the same star can block each other during restoration if one is the last planet of a batch and the other is the first of the next. In the model the saved list and layouts shrank from 201 to 199.

## Root cause
HostKeptTransfer::batch_planets slices the immutable list every 200 entries (space_logic.h:3080). GuestRestoreState::step passes only the current input_set to colonize_own (space_logic.h:2937 and space_map.cpp:1160). For a star owned by an NPC in the receiving copy, take_npc_star counts every other tech-5 planet outside that set as an unrelated colony (space_allies.cpp:2680). Each batch sees the other planet as a conflict. Confirmed failures are excluded from the final list and the layout cache is reconciled to it (space_map.cpp:1371).

## Fix
Added `spacelogic::kept_planet_star()` and `spacelogic::partition_kept_batches_by_star()` in `mods/coop/space_logic.h` to group kept planet IDs by their low-24-bit StarID (preserving first-seen star order and planet order within each star, deduplicating exact IDs) before packing tagged `K_KEPT` batches of at most 200 planets. `HostKeptTransfer::begin_transfer()` now freezes the partitioned `batches` vector on `HostKeptTransfer::Active` and derives `total_batches`, `batch_planets()`, retries, and failure validation directly from that frozen partition so sibling planets of one star are never split across batches (adjacent or non-adjacent). If a single star exceeds the 200-planet tagged batch cap, `HostKeptTransfer` explicitly enters `Mode::BlockedOversizeGroup` (`BeginOutcome::BlockedOversizeGroup`), keeping `is_protected(key)` true while `space_map.cpp` `send_kept()` holds `g_store.begin()` and logs/notifies so unresolved claims remain protected on disk and in memory. Legacy `<= 1.13` single-packet (`LegacySingle200` / `LegacySingle250`) transfers keep all planets in one batch without splitting, and actual unrelated third NPC colonies still block takeover.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/space_tests.cpp`) exercising production `HostKeptTransfer`, `GuestRestoreState`, `wire::space_map::Kept` / `KeptDone`, `spaceallies::should_allow_npc_star_takeover`, `ColonyLayoutCache`, and `stage_commit_space_colonies` + `pstore::Store` reload; live Wine lab (`space_kept_key`, `space_kept_own_save`) queued for integration pass.
switch: space.keep_colonies (existing BUG-0195 switch governs kept-colony restore; no new switch needed)
- Pre-fix FAIL (`tests/space_tests.cpp` under ASan+UBSan before `b0f15d7d`): `space_tests: 6 FAILED` (`nbad == expect_failed` and `after.first == expect_after && after.second == expect_after` on 200/201 boundary, non-adjacent 1st/201st siblings, and wait+retry 200/201 boundary, shrinking saved IDs and layouts from 201 to 199).
- Post-fix PASS (`b0f15d7d`, ASan+UBSan `build/host/asan-ubsan/space_tests` and `space_rivals_tests`): `space_tests: all passed` and `space_rivals_tests: 801 passed, 0 failed`, confirming 201 owned IDs and layouts survive reload for 199/200, 200/201 (frozen batch sizes 199 + 2), non-adjacent 1/201, wait+retry with frozen tags/membership, and legacy `LegacySingle250` untagged transfer; an unrelated third NPC colony on the same star still prevents takeover (199/199); an oversize 201-planet single-star group on a tagged 1.14 peer returns `BlockedOversizeGroup` and protects all 203 mixed claims across reload while fitting in a single legacy `LegacySingle250` packet without splitting.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp` (`net_out_edges=0`, forbidden edge absent), `python3 tools/refactor_oracle.py --verify`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, and `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed on `fix/l5a-map` (`b0f15d7d`) and verified with ASan+UBSan `space_tests`, `space_rivals_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
