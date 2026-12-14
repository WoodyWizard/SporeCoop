---
id: BUG-1827
title: Creature: a reused pack proxy address removes a different guest creature from the posse or save
status: fixed
kind: bug
stage: Creature
reported: 2026-12-13
source: Regression audit of BUG-0842, BUG-1709 and BUG-1823
role: guest
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 9160b99d
tests: tests/core_tests.cpp, guest_pack_recruit
signature:
docs:
related: BUG-0842, BUG-1709, BUG-1823
---

## Report
A guest can lose a different creature's pack card or save membership when the game reuses the address of a recruited proxy. Reproduce by recruiting a proxy, retiring its creature, reusing the address for a new creature and synchronizing the pack before the next recruitment. The address reuse itself was previously observed in BUG-0842.

## Root cause
The proxy registry correctly detached a stale object. The independent guest pack table kept only its address. During cleanup, `guest_pack_untrack_id` captured a new live reference at that address and scheduled both removal calls for the replacement. The save hook also captured the serial too late.

## Fix
Keep a single guest pack registry with the identity recorded at recruitment. Match the original id, address and serial during proxy retirement. Validate the saved reference before queuing removal and again before applying it. Check live pack membership for dismissal, save stripping and restoration, synchronization and editor handoff. No switch was added because the old behavior could alter unrelated creatures.

## Verification
- FAIL on 15503125, `out/ticket-audit/pack-before.log`. A native probe compiled the production `guest_pack_sync` and `guest_pack_untrack_id` functions with a stub game object list, UI and deferred queue. It recorded two removal calls for the replacement.
- PASS with the fix, `out/ticket-audit/pack-after.log`. The probe recorded zero removals for the replacement. A normal dismissal still made both calls.
- FAIL in `out/ticket-audit/core-before.log` and PASS in `out/ticket-audit/core-after.log` for the ASan/UBSan `registry_guest_pack` test in `tests/core_tests.cpp`. It covers removal, same-address reuse and a subsequent valid recruitment.
- The Windows x86 build of `npc.cpp` passed with warnings treated as errors. The native probe does not exercise the live game UI.
- PASS in out/lab/20261213-215425. The guest recruited, dismissed, recruited again and left. The host kept its own pack capacity and released both bindings.

## History
- 2026-12-13: opened while reviewing the guest pack handoff. Reproduced and corrected stale removal and filtering.
