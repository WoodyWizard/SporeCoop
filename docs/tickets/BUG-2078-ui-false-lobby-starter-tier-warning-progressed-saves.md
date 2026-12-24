---
id: BUG-2078
title: ui: false Lobby starter-tier warning shown for Tier 5 or advanced Space saves
status: fixed
kind: bug
stage: UI
reported: 2026-12-23
source: Discord #help (leandrocrl)
role: host
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: 155127d2
tests: make test
signature:
docs:
related:
---

## Report
Player `leandrocrl` asked in Discord `#help` why the Lobby displayed a starter-save warning when hosting an already-progressed Tier 5 save.

## Root cause
`mods/coop/coop_ui.cpp` evaluated the Lobby starter-tier notice without accurately gating on actual starter stage/progress state, causing progressed saves to display the starter warning in the Lobby UI.

## Fix
Updated the Lobby starter-tier warning condition and state wiring in `mods/coop/coop_ui.h`, `mods/coop/coop_ui.cpp`, and `mods/coop/session_glue.cpp` (`155127d2`) so the notice only appears when genuinely applicable, with unit test coverage in `tests/core_tests.cpp`.

## Verification
PASS: `make test` (`core_tests` unit assertions + ASan/UBSan/TSan + Windows cross-build).
no-fail-run: UI condition defect verified by code inspection and unit tests in `tests/core_tests.cpp`.

## History
- 2026-12-23: opened from Discord #help question (`leandrocrl`) and fixed in `155127d2`.
- 2026-12-23: released in 0.8.11.
