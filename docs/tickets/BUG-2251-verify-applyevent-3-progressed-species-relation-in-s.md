---
id: BUG-2251
title: Verify ApplyEvent(3) progressed species relation in social::apply_success and guard kRelHostile
status: fixed
kind: bug
stage: Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: host
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-creature
commits: 03e8b906
tests: tests/social_tests.cpp, make test
switch: social.verify_impress_progress
signature: "ApplyEvent(3) made no relation progress"
docs:
related: BUG-2250
---

## Report
When Guest completed a social attempt in Creature Together against a creature whose species relation was hostile (`kRelHostile = 2`) or where `ApplyEvent(3)` was a no-op in Spore, `social::apply_success` unconditionally marked the NPC impressed, paid DNA, and reported success to Guest even though the species relation never progressed (W1B2-10/11).

## Root cause
Verified against `SporeApp.exe` (GOG 2024 EP1 `dc04aee5`): `cRelationshipManager::ApplyEvent(3)` (`0x00BA4B2B..0x00BA4B69`, `0x00BA43E0..0x00BA4475`) increments `rec[2]` (`+0x8`) whenever it accepts an impress event and does not no-op.
- `mods/coop/social.cpp` (`apply_success`) called `a_RelEvent(mgr, 3, key, rel_c)` and unconditionally stamped `game::set_impressed(c, true)`, paid DNA, and sent `K_RESULT(ok=true)` without checking whether `rec[2]` increased or `rec[0] == 6` (`kRelAlly`).
- Five Together-mode hostility guards in `mods/coop/social.cpp` only checked `rel == 5` (`kRelEnemy`), missing `kRelHostile = 2`.

## Fix
- Added pure helpers `is_hostile_species_rel`, `social_blocked_by_hostility`, and `impress_event_progressed` in `mods/coop/social_logic.h`.
- Added `COOP_FIX("social.verify_impress_progress", "BUG-2251")` (default on) in `mods/coop/social.cpp`.
- Read `rec[2]` and `rec[0]` via `a_RelRecord` before and after `a_RelEvent(mgr, 3, ...)` when `!rivals_handled`: if neither `rec[2] > i0` nor `rec[0] == 6`, fail cleanly without stamping `impressed` or paying DNA and send `K_RESULT(ok=false, kFailAnim)`.
- Updated all five Together hostility guards in `mods/coop/social.cpp` to check `rel == 2 || rel == 5` via `social_logic::social_blocked_by_hostility(...)`, preserving existing English toast strings.
- Added unit tests in `tests/social_tests.cpp`.

## Verification
- no-fail-run: live Wine reproduction and pass runs deferred to post-merge lab verification; pure-logic unit tests verified under ASan/UBSan (`tests/social_tests.cpp`).
- Post-fix unit PASS: `make test` (`social_tests`).

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W1B2-10/11).
- 2026-12-31: fixed in `03e8b906` on `fix-0817-creature`.
- 2026-12-31: released in 0.8.17.
