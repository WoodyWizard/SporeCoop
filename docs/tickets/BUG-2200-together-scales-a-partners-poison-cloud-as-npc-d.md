---
id: BUG-2200
title: Together scales partner poison clouds as NPC damage when friendly fire is enabled
status: fixed
kind: bug
stage: Cell
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-actor
commits: 56913b1b
tests: tests/cell_tests.cpp
switch: none (party difficulty scope invariant; player damage never scales as NPC damage)
signature:
docs:
related: BUG-0958, BUG-1552, BUG-1685, BUG-2076
---

## Report
In Cell Together with friendly fire on, poison created by a partner can deal the NPC damage multiplier to a
player. At 200 percent, a two-HP hit removes four HP. The rule in mods/coop/party_difficulty_logic.h:10-13
reserves these multipliers for player versus NPC damage.

## Root cause
mods/coop/cellsync_combat.cpp:792-815 allows the cloud and records its player owner for revive exclusion, but
sets rivals_poison_pvp only in Rivals. At 844 this narrower flag is passed as the generic player-hit exclusion
to apply_cell_party_extra_damage at 692-716. A cloud is distinct from its owner's puppet, so the direct pointer
match in mods/coop/coop.cpp:3881-3886 does not exclude it. The Together hit therefore changes HP and the NPC
fractional carry.

## Fix
Added `cell_logic::PoisonCloudHit`, `cell_logic::classify_poison_cloud_hit`, and
`cell_logic::cell_party_extra_damage` in `mods/coop/cell_logic.h` and wired `h_DamageCell` and
`apply_cell_party_extra_damage` in `mods/coop/cellsync_combat.cpp` to use them. Allowed player-owned poison
clouds (`mirror_product || partner_cloud`) are now classified via `player_owned_poison` independently of
`rivals_pvp_kill`, so Together friendly-fire partner poison (including legacy hosts without owner bits) is
excluded from party NPC difficulty scaling and fractional carry mutation, while NPC poison scaling,
friendly-fire refusal, FF revive exclusion (`note_ff_attacker`), and Rivals War kill attribution remain intact.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/cell_tests.cpp`, `tests/cell_rivals_tests.cpp`); live Wine lab (`cell_partner_poison_ff`) queued for integration pass.
switch: none (party difficulty scope invariant; player damage never scales as NPC damage)
- Pre-fix probe (`out/review-main-c4c41e0d/modules/core/partner_poison.py`): `partner=1 friendly_fire=1 percent=200 marked=1 damage=4` (2-HP partner poison hit scaled to 4 HP).
- Pre-fix FAIL (`build/host/asan-ubsan/cell_tests` under ASan+UBSan): `together partner poison cloud scaling (BUG-2200)` reported `cell_tests: 3 FAILED` across Together 200% + FF on (took 4 instead of 2 HP), Together 150% fractional carry leak, and legacy-host player-product cloud scaling, while 100%, FF-off, NPC poison, and Rivals controls passed.
- Post-fix PASS (`56913b1b`, `build/host/asan-ubsan/cell_tests` and `cell_rivals_tests` under ASan+UBSan): `cell_tests: all passed` and `cell_rivals_tests: 525 passed, 0 failed`, verifying 2-HP player poison stays 2 HP at 200% Together with FF on and 0.0 carry change, NPC poison scales 2 -> 4 HP, FF off blocks the hit, revive exclusion marks owner 1, and Rivals War lethal poison credits killer 1.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`, `python3 tools/refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `56913b1b` on `fix/l5a-actor` and verified with ASan+UBSan unit tests (`tests/cell_tests.cpp`, `tests/cell_rivals_tests.cpp`).
- 2026-12-30: released in 0.8.16.
