---
id: BUG-2171
title: Expired revive cooldowns accumulate for departed guests until the world or host session changes
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local systems review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bound
commits: c2e3155e
tests: tests/revive_tests.cpp
switch: none (bounded host cooldown pruning invariant; verified by native pre-fix FAIL vs post-fix PASS tests)
signature:
docs:
related: BUG-1808, BUG-1923, BUG-1924
---

## Report
In a long Creature host session, different guests leaving while downed leave one cooldown entry each even after
those cooldowns expire. This is low-priority memory retention under churn. No performance regression was
measured in a typical party.

## Root cause
mods/coop/revive.cpp:76,405-423 records a deadline by stable player key. The host checks per-player deadlines
and erases specific keys on other events such as death at 904 or a cooldown verdict at 1286-1291. Passing the
deadline merely makes the test false in revive_logic.h:78-85. Nothing visits expired keys of departed players
for cleanup before the full reset at revive.cpp:371-395.

## Fix
Added `revive::HostCooldowns` in `mods/coop/revive_logic.h` and wired `g_host_cd_until` in `mods/coop/revive.cpp`
to prune strictly expired deadlines (`!on_cooldown(now, until, true)`) on bounded host operations (`extend` /
`set` on downed leave, revive, or `coop.revive cd`, ordinary `on_player_leave`, `consume_if_active` on `K_DOWN`,
and a `kCooldownS`-cadenced `maybe_prune(now)` at the end of `host_tick` after downed-pause shifting). Active
return penalties are preserved via `std::max` and never shortened; world change and host session end continue to
clear all entries.

## Verification
- Pre-fix FAIL (`72981df2` + BUG-2171 regression cases in `tests/revive_tests.cpp` under ASan+UBSan+LSan): 8 and
  32 distinct downed departures spaced 91 s apart retained 8 and 32 expired keys (`revive_tests: FAIL`, 4 failed
  retention/pruning checks), while active penalty, slot-reuse isolation, ordinary departure, and reset controls
  passed.
- Post-fix PASS (`c2e3155e`): `revive_tests` passes under ASan+UBSan+LSan. Distinct downed guest churn (8 and 32
  departures spaced 91 s apart) peaks at 1 entry and drains to 0 after expiry; same-identity repeat retains at
  most 1 key without shortening an active deadline; ordinary departures retain 0; rejoining just before deadline
  (`189.999 < 190.0`) enforces and consumes the penalty while rejoining at deadline (`220.0`) clears without
  penalty; a different key in the same slot inherits nothing; world reset clears all. `make -j$(nproc)`,
  `make test-win`, and all linters pass.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in c2e3155e on fix/l4-bound; verified with tests/revive_tests.cpp (ASan+UBSan+LSan), Windows cross-build, and repo linters.
- 2026-12-30: released in 0.8.16.
