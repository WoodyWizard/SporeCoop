---
id: BUG-2095
title: net, session, world, vote: fix 33 networking, wsync ApplyProfile crash, persistence, lifecycle, and wire-manifest bugs (Pass 3)
status: fixed
kind: crash
stage: All
reported: 2026-12-26
source: Pass 3 full-codebase audit (NET-01..NET-31 excl. NET-05, PRB-02 manifest, PRB-08 own_progress, PRB-09, PRB-11 session_glue)
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: 5220516c 2eaa902e 8bceb885
tests: make test, make test-win, own_progress_rejoin, realign_creature_rejoin, realign_tribe_rejoin, rejoin_saved_puppet, dna_own_rejoin, save_hygiene
signature: 0x00C6E3A0
docs: docs/04-netcode.md
related: BUG-1989, BUG-1998, BUG-2087
---

## Report
Pass 3 auditing of `mods/coop/net/*`, `mods/coop/wire/*`, `wsync.cpp`, `world.cpp`, `slotfs.cpp`, `session_glue.cpp`, `rejoin.cpp`, `realign.cpp`, `vote.cpp`, `host_busy.cpp`, `settings.cpp`, `shared.cpp`, `own_progress.cpp`, `sreport.cpp`, `lifecycle.h`, `diag_*`, `mem_census.cpp`, `debug.cpp`, and `i18n.h` uncovered 33 verified bugs (including 1 P0 crash regression from v0.8.12):
- `NET-01` (P0, v0.8.12 regression): `wsync.cpp::deferred_herd_evo_task` passed `cSpeciesProfile*` directly into `cHerd::ApplyProfile` (EP1 `0x00C6E3A0`), which expects `cSpeciesArchetype*` (resolved via `0x004E00C0` on `Editors::cSpeciesManager::Get` `0x00401090`), reading `CapsMap` memory as `mSizeTarget` and causing an immediate OOM/heap-corruption crash on synced wild herd evolution.
- P1 fixes (`NET-02..04`, `NET-06..19`, `PRB-08` `own_progress`): expanded `Connection::sent_` window to avoid evicting unacked bulk-transfer packets; fixed `g_dna_pending` tail/spend/Own-Progress handling and deferred `host_away_tick` DNA writes; gated join world shares on `busy::kShareGate`; guarded `unwind_civ_ship_launch` on active launches/modes; kept `settings::g_open` open across Space GA (`modes::kScenario`); fixed GD-67 `handoff_own_progress_tick` slot ordering, `slotfs::collect_dir` sidecar filtering, `world::tick` Rivals import menu guard, Civ Rivals barrier reset across mid-match editors, `rejoin::clear()` on session switch, `realign.cpp` `Present()` deferrals, `vote_action_tick` stale/double-fire, `Fanout::game_queue` purge and `needs_game` lifecycle separation (`NET-16`), 3-4p Civ superweapon vote deadlock when a Guest is elsewhere, `sreport` low-VA exception handling and zip-bomb/filename validation (`NET-19`), and `own_progress` deferred `kGain`.
- P2 fixes (`NET-20..31`, `PRB-09`, `PRB-11`): bounded/sanitized `MSG_CHAT`, UTF-8-safe wire truncation (`utf8.h`), `wsync` `s_tlevel` `[0..2]` bounds + `0x18CC` readability, `own_progress` `g_recs` world reset, `shared.cpp` Host-in-GA `MSG_RES_ADD` queueing, `host_busy` `g_guest_long` cleanup and `civ_planner_wait` `kWhyPlanner` check, `ClientRoleSync` double-click/disconnect/role-clamp fixes, per-frame `diag_perf` multi-scope phase aggregation and overflow histogram, `diag_sync` leave cleanup, `mem_census`/`coop.sample` safety, `i18n::redact_ip_error` + 29 missing 5-language strings, `net/messages.def` codec tracking (`FAMILY(space) 1.13`, `PRB-02`/`PRB-09`), and `session_glue` residual checker.

## Root cause
Wrong engine pointer type passed to `cHerd::ApplyProfile` (`0x00C6E3A0`); undersized reliable ACK tracking window; missing stage/world/epoch/sync gates across session, vote, handoff, and lifecycle transitions; incomplete `messages.def` wire-header tracking.

## Fix
1. Resolved `cSpeciesArchetype*` via `cSpeciesManager_GetTuning` (`0x004E00C0`, 15-byte prologue check, `R(arch, 0x3E4)`) in `mods/coop/wsync.cpp` (`5220516c`, `2eaa902e`).
2. Fixed `NET-02..31`, `PRB-08` (`own_progress`), `PRB-09` (`messages.def`/`messages.lock`/`docs/04-netcode.md`), and `PRB-11` across `mods/coop/net/*`, `mods/coop/wire/*`, `session_glue.cpp`, `world.cpp`, `slotfs.cpp`, `vote.cpp`, `host_busy.cpp`, `settings.cpp`, `shared.cpp`, `rejoin.cpp`, `realign.cpp`, `own_progress.cpp`, `sreport.cpp`, `lifecycle.h`, `diag_*`, `mem_census.cpp`, `debug.cpp`, and `i18n.h`, with full unit-test coverage in `tests/net_tests.cpp`, `tests/core_tests.cpp`, `tests/validate_tests.cpp`, and `tests/sim_chaos_tests.cpp`.
3. Wired `dna_owe_spendable` / `Cause::Owed` and rebased `FAMILY(space)` `1.13` manifest in `8bceb885`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites including ASan/UBSan/TSan/fuzz/msg_manifest), `make test-win`, `make release-dry`, and live multi-instance lab scenarios (`own_progress_rejoin`, `realign_creature_rejoin`, `realign_tribe_rejoin`, `rejoin_saved_puppet`, `dna_own_rejoin`, `save_hygiene`, plus 24 additional stage tests; 0 faults).
no-fail-run: verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, C++ unit/sanitizer/chaos suites, and live multi-instance Spore lab runs.

## History
- 2026-12-26: identified in Pass 3 audit and fixed in `5220516c`, `2eaa902e`, and `8bceb885`.
- 2026-12-26: released in 0.8.13.
