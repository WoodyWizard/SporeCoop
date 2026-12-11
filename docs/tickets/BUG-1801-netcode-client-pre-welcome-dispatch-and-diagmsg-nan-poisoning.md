---
id: BUG-1801
title: "Netcode & Sync-Check: Client dispatches host messages before MSG_WELCOME (CORE-05) and NaN totals/timestamps poison ClockSync & sync-check OK verdicts (CORE-14)"
status: open
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CORE-05, CORE-14)
role: both
versions: 0.8.7.4
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related:
---

## Report
1. CORE-05 (`net/session.cpp:1089`): Client `handle_msg()` has no `!welcomed_` guard, dispatching reordered host packets while `my_id() == 0` and before `cb.connected()`.
2. CORE-14 (`net/diagmsg.h:62,213,458`): `Digest::read` omits `std::isfinite` on `totals` (`compare()` reports false `OK` on `NaN`); `ClockAns::read`/`ClockSync::add` accept `NaN`, poisoning RTT/offset and violating `StrictWeakOrdering` in `std::min_element`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Reject all Client messages except `MSG_WELCOME`/`MSG_REJECT` while `!welcomed_` in `Session::handle_msg()`; validate `std::isfinite` in `ClockAns::read`, `ClockSync::add`, `Digest::read`, and fail `compare()` on non-finite totals.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
