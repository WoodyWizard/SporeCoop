---
id: BUG-2157
title: Guests can lose the next mode from the vote banner across different languages
status: fixed
kind: bug
stage: UI
reported: 2026-12-29
source: Local systems review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-state
commits: 23dfd9f0
tests: tests/validate_tests.cpp (test_bug2157_vote_next_stage_cross_locale), tests/net_tests.cpp (test_bug2157_vote_next_stage_transport), tests/wire_tests.cpp (test_vote_wire), tests/wire_golden_tests.cpp (test_vote_golden)
signature:
docs: docs/04-netcode.md
related: BUG-1749, BUG-1852, BUG-1960
---

## Report
Start a Cell to Creature vote on a Russian host with an English guest and the Rivals feature enabled. The guest
cannot resolve the next stage and the banner falls back to the original vote text without the next Together or
Rivals mode. A ready reset after changing the mode does not fix the label.

## Root cause
mods/coop/vote.cpp:1581,1606 sets a localized sentence and a host-only stage. broadcast_vote at 1915-1944 writes
the sentence, editor, flags and round. The guest keeps the sentence in handle_vote_message at 2514-2521 and
2580-2585. For this action there is no stage-specific editor. vote_next_stage at 40-67 searches in English and
the local language only. In coop.cpp:2542-2561 the fallback branch omits the mode. The host retains its separate
stage, and this issue does not imply that vote counting failed.

## Fix
Extended `MSG_VOTE` with a backward-compatible optional trailing `u8 next_stage` field (`rivals::Stage` `0..4`,
or `255` for `Stage::None`) after `u32 round` in `mods/coop/vote.cpp` (documented in `mods/coop/net/messages.def`
and `docs/04-netcode.md`).

- Extracted portable `VoteMsg` wire codec and `resolve_vote_next_stage()` in `mods/coop/vote.cpp`.
- Added `start_action_vote_impl()` so Cell -> Creature votes set `g_vote_next_stage = Stage::Creature` and
  `g_vote_has_next_stage = true` before the initial `broadcast_vote()` sends the opening `MSG_VOTE` packet.
- Updated `broadcast_vote()` to append `next_stage` (`Stage::None` when inactive) and `handle_vote_message()` to
  refresh `g_vote_has_next_stage` and `g_vote_next_stage` on every message (start, periodic update, `kVoteResetReady`
  mode change, and end) while marking `g_lobby.dirty = true` on ready reset; `finish_vote()`, `drop_vote()`, and
  `core.vote_switch` session reset clear both fields.
- `resolve_vote_next_stage()` trusts the explicit wire `next_stage` when present (so non-transition votes never
  misclassify by prose and guests in all 5 locales render stage and Together/Rivals mode locally in `coop.cpp`
  `ui_world_line()`), while retaining editor + 5-locale text fallback for legacy `<= 0.8.15` senders; legacy
  `<= 0.8.15` guests ignore the trailing byte past `round`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `VoteMsg` and `resolve_vote_next_stage()` from `mods/coop/vote.cpp` linked with production `mods/coop/i18n.cpp` across all 25 (5x5) locale pairs (`tests/validate_tests.cpp`, `tests/net_tests.cpp`, `tests/wire_tests.cpp`, `tests/wire_golden_tests.cpp`); live Wine lab (`vote_caption`, `vote_mode_reset`) queued for integration pass.
switch: core.vote_reset (existing BUG-1960 switch governs ready reset on mode change; trailing `next_stage` encoding is an unconditional backward-compatible extension)
- Pre-fix FAIL (ASan+UBSan against unmodified `vote.cpp` resolution): `validate_tests` reported `150 FAILED` reproducing all 16 non-English host / different-language guest failures before and after `kVoteResetReady`, missing wire `next_stage`, and prose misclassification of a non-transition vote mentioning `"Creature stage"`.
- Post-fix PASS (`23dfd9f0`, ASan+UBSan): `validate_tests` (`validate tests OK`: all 25/25 locale pairs x initial & `kVoteResetReady`, all 4 stage transitions, non-transition votes, out-of-range normalization, legacy 0.8.15 senders, and legacy 0.8.15 guest parser), `wire_tests` (`156 message kinds, ALL OK`), `wire_golden_tests` (`214 golden vectors, 6297 checks passed`), `make unit-net` (8 shards + `net_runner_selftest` + `fakepeer_check`), and `make test-asan` (8 shards + `--nofix` + `--old-dbbf` + `--old-refpack`) all pass.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in `23dfd9f0` on `fix/l5a-state` and verified with 5x5 cross-locale ASan+UBSan `validate_tests`, `net_tests`, `wire_tests`, `wire_golden_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
