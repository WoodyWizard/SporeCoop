---
id: BUG-2126
title: Space: an older guest acknowledges a second colony batch without applying it
status: fixed
kind: desync
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: a22d4c09
tests: tests/space_tests.cpp, tests/wire_tests.cpp, tests/wire_golden_tests.cpp, tests/validate_tests.cpp, space_colony_rejoin, space_editor_colonies
switch: none (space 1.14 capability negotiation and legacy single-packet <= 250 / protected > 250 protocol guard; no runtime disable switch)
signature:
docs: docs/04-netcode.md
related: BUG-1137, BUG-1578, BUG-2124, BUG-2125
---

## Report
The host in 0.8.14 can accept a shorter restored roster as complete from a 0.8.13 guest. The first 200 colonies are restored normally.

## Root cause
The two versions have matching family revisions. The 0.8.13 receiver at space_map.cpp:1271 treats any later K_KEPT in the same epoch as a duplicate and returns an empty failure list. The 0.8.14 host at lines 1299-1306 assumes that reply completes its newly added batch.

## Fix
Bumped `space` family minor to `1.14` (`mods/coop/net/messages.def`) and negotiated multi-batch support via `net::compat::has_minor(..., Family::space, 1, 14)`.
- Against `space >= 1.14` peers: host uses correlated 200-ID tagged batches (`HostKeptTransfer::Mode::TaggedMultiBatch`).
- Against `<= space 1.13` peers (0.8.13 and 0.8.14): audited both historical codecs (`9374b0d2` and `99cfca9b`) and confirmed `Kept::read` (`get_u32s8`) and `KeptDone::write` (`put_u32s8`) accept up to 255 IDs, while a single 250-ID packet is 1004 bytes on `MSG_SPACE` (`<= Connection::kMaxSingle` 1163 bytes) and a 250-ID `KeptDone` is 1003 bytes (`<= 1163`), with no 200-ID guest restore cap. Host sends `<= 200` IDs in exact legacy bytes (`LegacySingle200`), `201..250` IDs in a verified single untagged packet (`LegacySingle250`, avoiding batch-2 short-circuit completely), and blocks `> 250` IDs (`BlockedOldPeer`) with a rate-limited compatibility warning while keeping the full host roster protected against shorter guest rosters.
- New guests handle untagged requests, exact replays, and 0.8.14 untagged second batches safely via `GuestRestoreState`. Residual limit: a 0.8.13 host itself truncates `K_KEPT` at 200 IDs before sending, which a guest cannot recover without updating the host.

## Verification
FAIL -> PASS via native ASan+UBSan unit tests (`make unit-cpp unit-net unit-fuzz`) plus live same-version control runs:
- Pre-fix baseline (`checks/mixed.cpp`): pairing 0.8.14 host with 0.8.13 guest for 249 IDs silently shortened the host roster to 200 while reporting completion.
- Post-fix (`tests/space_tests.cpp`, `tests/wire_tests.cpp`, `tests/wire_golden_tests.cpp`, `tests/validate_tests.cpp`): verified `space 1.14` vs `space 1.13` negotiation (no join conflict), New Host <-> 0.8.13 Guest and New Host <-> 0.8.14 Guest for 200/201/249/250 IDs (all restored in a single `<= 1004 B` packet, including 250-ID `KeptDone` failure reply `<= 1003 B`) and 251 IDs (`BlockedOldPeer` retains all 251 protected IDs), simultaneous mixed session with 0.8.13 + 1.14 guests, New Host <-> New Guest (200..251), and 0.8.14/0.8.13 Host <-> New Guest (untagged multi-batch and exact replays).
- Live same-version `space 1.14` control runs PASS:
  - `out/lab/20261228-014250`: `space_colony_rejoin` and `space_colony_crash` PASSED.
  - `out/lab/20261228-021924`: `space_editor_colonies`, `space_kept_own_save`, and `space_session` PASSED.
- Unrun live edge: a live mixed-binary Wine run pairing a 0.8.13 guest binary with a candidate host binary was not run; cross-version compatibility and protection are verified against historical 0.8.13 (`9374b0d2`) and 0.8.14 (`99cfca9b`) wire codecs in `tests/space_tests.cpp` and `tests/wire_golden_tests.cpp`.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented `space 1.14` capability negotiation, single-packet `<= 250` legacy support, and `> 250` protected block on branch `cq/w2-space-b` (`a22d4c09`).
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after unit/wire FAIL->PASS and live same-version `space 1.14` lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-021924`), noting the unrun live mixed-binary 0.8.13 vs candidate Wine edge.
- 2026-12-28: released in 0.8.15.
