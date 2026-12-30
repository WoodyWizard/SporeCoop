---
id: BUG-2160
title: Tribe Together can give a pending birth to the next player in the same slot
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-buy
commits: 4cf3a73e
tests: tests/tribe_tests.cpp (test_bug2160_together_baby_slot_reuse)
signature:
docs:
related: BUG-0422, BUG-0671, BUG-0824, BUG-1345, BUG-2142
---

## Report
In Tribe Together a guest can request a birth, disconnect before the host fallback runs, and have the child assigned to a different player. The replacement receives a child they never requested and, if no payment was observed yet, the fallback charges the shared food pool.

## Root cause
mods/coop/tribe.cpp:3884-3899 and 4316-4353 keep unmatched CMD_BABY requests by player number and position for a four-second pairing window. The player cleanup at 5436-5452 clears the quota refund timer but leaves the birth request intact. Session and world resets clear the queues at 4393-4401, 6927 and 6954. A single player leaving does not run that reset.

The session can allocate the same free number again (net/session.cpp:307-318). At tribe.cpp:4363-4389 the fallback checks only that the number is present and uses it for the birth species, food charge and ownership claim. See also tribe_host.cpp:331 and tribe.cpp:4069-4076.

## Fix
Bound Tribe Together baby requests (`g_buys`) and unmatched newborn buyer tags (`g_baby_made`) to the buyer's connection incarnation in `mods/coop/tribe_logic.h` and `mods/coop/tribe.cpp`:

- Added `tribe_logic::BabySlotIncarnation` and `tribe_logic::TogetherBabyState` storing buyer `incarnation` alongside `from`, `paid_food`, `relayed`, and `cancelled` tombstones on every pending buy and unmatched newborn record.
- Registered `LIFECYCLE_HOOK("tribe.baby_slot", lifecycle::kPlayerLeave | lifecycle::kPlayerJoin, -50, ...)` and wired `PLAYER_STATE("tribe", ...)` to advance/clear the slot's incarnation on leave or join (using `Ctx::join_serial` when present or a monotonic local fallback), cancel all pending buys for that departing slot, and strip unmatched `made` buyer tags without refunding already-born children.
- Tombstoned already-relayed `kHutBuyFx` requests (`cancelled=true`, `from=0xFF`, `incarnation=0`) so delayed native hut callbacks suppress the spawn cleanly (`allow_mating()` and return) instead of transferring or spawning a phantom baby.
- Reconciled already-paid pending requests once on departure into `pending_departure_refund`, flushed safely in `baby_tick(now)` via `bonus_food(refund)` outside `PLAYER_STATE`/`kPlayerLeave`, while keeping concurrent unrelated buyers' requests and ownership unaffected.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/tribe_tests.cpp` (`test_bug2160_together_baby_slot_reuse`) exercising `tribe_logic::BabySlotIncarnation` and `tribe_logic::TogetherBabyState` across unpaid and paid 4-second fallbacks, delayed hut effect callbacks, unmatched newborn tags, direct slot reuse (`kPlayerJoin`), and concurrent unrelated purchases; live Wine lab check of replacement inside the 4-second pairing window queued for integration pass.
switch: none (unconditional session-incarnation ownership and payment reconciliation invariant for Tribe Together baby requests)
- Pre-fix FAIL (ASan+UBSan against pre-fix slot-only matching): `tribe_tests` reported `20 FAILED` (all 3 controls passed: original buyer stays, vacant slot, world reset; all 6 regressions failed: unpaid fallback transfer to B, paid fallback double-loss/transfer, delayed hut effect transfer to B, unmatched newborn tag stolen by B, concurrent unrelated purchases + single settlement, direct `kPlayerJoin` slot reuse).
- Post-fix PASS (`4cf3a73e`, ASan+UBSan): `tribe_tests: all passed`, `civ_tests: all passed`, `store_tests: all passed`.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, `msg_manifest.py check`, and `refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
- 2026-12-30: Fixed in `4cf3a73e` on `fix/l5b-buy` and verified under ASan+UBSan `tribe_tests` and Windows `-Werror` cross-build.
- 2026-12-30: released in 0.8.16.
