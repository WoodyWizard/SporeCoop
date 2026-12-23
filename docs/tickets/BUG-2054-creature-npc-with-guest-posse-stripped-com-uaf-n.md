---
id: BUG-2054
title: creature, npc: with_guest_posse_stripped COM UAF, npc on_world_change g_px leak, MSG_NPC_MEAT, and drama shift UB
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 325211c3
tests: make test
signature:
docs:
related:
---

## Report
with_guest_posse_stripped compacted and memcpy-restored eastl::vector<intrusive_ptr<cCreatureAnimal>> without COM refcounting, bit 0x100 updates, or SEH safety; npc::on_world_change omitted g_px.clear(); MSG_NPC_MEAT lacked target/distance/amount bounds; drama.cpp shifted kHostOnly >> 99 when ev == nullptr before checking kind < 9.

## Root cause
Disassembly of AddPosseMember (0x00B23430) and RemovePosseMember (0x00B20330) confirmed nm+0x5C..+0x64 manages intrusive COM refs and bit 0x100 at +0xB58; npc::on_world_change detached entries leaving g_px non-empty across worlds.

## Fix
Rewrote with_guest_posse_stripped using a_NmRemovePosse/a_NmAddPosse, LiveRef, CALL_GUARD, and game::swap_open SEH restore; added g_px.clear() in on_world_change; hardened MSG_NPC_MEAT and deferred away_locals out of Present(); moved kind < 9 guard ahead of shift in drama.cpp.

## Verification
PASS: make test (npc_tests, ASan/UBSan).
no-fail-run: static/disassembly UAF and UB fix verified via make test.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
