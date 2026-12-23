---
id: BUG-2069
title: rivals, shared, history, civ: GD-67 handoff loss, Tribe r.owed food race, double Space archetype tools, and Civ save_end mirror drop
status: fixed
kind: bug
stage: All
reported: 2026-12-23
source: teamwork-audit-0.8.10
role: both
versions: 0.8.10
fixed_in: 0.8.10.1
branch: main
commits: f1cf887a
tests: make test
signature:
docs:
related:
---

## Report
Four confirmed gameplay/save bugs on v0.8.10: (1) GD-67 Rivals handoff lost on Galaxy Menu load, direct host on already-open slot, and offline load -> do_host(); (2) shared.cpp deferred cTribe_AddFood broadcast 0 food and misattributed Host during r.owed payment, and concurrent MSG_RES_ADD overwrote g_food_pending_target; (3) history.cpp granted Space archetype consequence tools twice on delayed mid-game card pick; (4) civ_guest::save_end() kept kCiv mode gate and civ::exists() stage gate, dropping live vehicle mirrors on non-kCiv saves (incomplete BUG-2005).

## Root cause
Code inspection confirmed missing open-store/host-start handoff application in rivals.cpp, broadcast-before-r.owed ordering in shared.cpp, allow_picked bypass in history.cpp, and mode_id()==kCiv gate in civ_guest.cpp::save_end().

## Fix
Added classify_handoff_import()/should_apply_persisted_on_host_start() and apply_handoff_to_open_store()/maybe_apply_persisted_on_host_start() in rivals; added should_defer_res_broadcast()/host_food_add_mode() in shared_ledger.h/shared.cpp; added should_apply_space_archetype() in history_logic.h/history.cpp; added civ::exists_for_save() and removed kCiv gate in civ_guest::save_end().

## Verification
PASS: make test (rivals_tests, validate_tests, history_rivals_tests, civ_tests, ASan/UBSan).
no-fail-run: Teamwork audit fixes verified via unit tests and Gate 1/2.

## History
- 2026-12-23: opened and fixed in the post-0.8.10 Teamwork audit pass.
- 2026-12-23: released in 0.8.10.1.
