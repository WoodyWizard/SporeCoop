---
id: BUG-2139
title: Lab suite omits the wallet adoption and first spice pickup regression cases
status: fixed
kind: test
stage: Civ, Space
reported: 2026-12-29
source: Local follow-up review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: df6ee347 c1702818
tests: tools/tests/gates_selftest.py
signature:
docs:
related: BUG-2120, BUG-2128
---

## Report
Two standalone gameplay regressions that passed manually are absent from the lab registry. Selecting the normal
named scenarios does not exercise these branches.

## Root cause
tools/tests/coop_civ_own_money.py implements adopt_editor and defaults to main.
tools/tests/coop_space_colony_spice.py implements reload_pickup and requires an explicit case. The suite entries
at tools/tests/suite.py:1191 and 1646 invoke other cases.

## Fix
Registered `civ_own_money_adopt_editor` (`coop_civ_own_money.py --case adopt_editor`, fixture `civ`, 8 min) and
`space_spice_reload_pickup` (`coop_space_colony_spice.py --case reload_pickup`, fixture `space`, 6 min) in
`tools/tests/suite.py` in the `full`/`nightly` suites, and added regression assertions in
`tools/tests/gates_selftest.py` verifying command arguments, fixtures, `labimpact` selection for
`mods/coop/civ_wallet.cpp` and `mods/coop/space_planets.cpp`, and retention of `civ_own_money_old` and
`space_spice_away` controls.

## Verification
- Pre-fix FAIL (`ef3ed5af`): `suite.T` contained neither `--case adopt_editor` nor `--case reload_pickup`, while
  controls `civ_own_money_old` and `space_spice_away` were present.
- Post-fix PASS (`df6ee347`, `c1702818`, `tools/tests/gates_selftest.py`, `tools/labimpact.py --check`): both entries
  resolve with exact `--case` arguments and fixtures, appear in `full`/`nightly`, and are selected by `labimpact`
  for `civ_wallet.cpp` and `space_planets.cpp`. Live lab execution will be appended upon lane run completion.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-30: Registered both cases in df6ee347 and added suite/impact checks in c1702818 on fix/coop-815-integration.
- 2026-12-30: released in 0.8.16.
