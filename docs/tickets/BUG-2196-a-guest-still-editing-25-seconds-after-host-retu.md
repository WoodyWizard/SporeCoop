---
id: BUG-2196
title: A guest still editing 25 seconds after host return loses queued solo hunt and social events
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-social
commits: fca6bbf4
tests: tests/social_tests.cpp (test_bug2196_delayed_solo_handoff)
signature:
docs:
related: BUG-1422, BUG-1527, BUG-2016
---

## Report
Let a guest score a local kill or impression while the host is in the editor.
The guest starts editing before the host returns and stays there for another
minute. On rejoining the same world, the guest submits and forgets the stored
events. The host rejects the whole batch. The normal species table can then
overwrite the guest's progress.

## Root cause
mods/coop/coop.cpp:390-394,719-731 keeps the world through editor visits.
mods/coop/social.cpp:3403-3412 starts one return window on the host. The guest
cannot send until it has an avatar in Creature and the host is back (3470-3471).
send_solo clears the events after submitting them (3477-3501). host_solo checks
a global 25 second deadline at 3711-3717. The guest can spend the entire window
editing without any network failure. The three-second table hold in
social_logic.h:71-82 does not confirm acceptance.

## Fix
Replaced the global 25 s return deadline and fire-and-forget guest submission with portable per-guest handoff state machines (`HostSoloWindows`, `GuestSoloHandoff`) and backward-compatible `K_SOLO` acknowledgement helpers in `mods/coop/social_logic.h`, wired into `mods/coop/social.cpp`.

- Host `HostSoloWindows` opens a per-guest window bound to `(away_epoch, SlotToken)` on each host return, accumulating active-in-Creature time (`peer_here`, capped at 25 s) separately from total bounded editing wait (`kSoloEditorWaitMaxS = 600 s`), and retiring windows on player departure, slot reuse, world change, or session end.
- Guest `GuestSoloHandoff` retains the submitted batch in `inflight` (holding `enforce_table()`) until confirmed via backward-compatible `K_SOLO` ACK (`Accepted` / `Rejected` / `RetryLater`), negotiated without changing `net/messages.def` via an optional 6-byte trailing tag (`kSoloTailMagic` + `batch_id`) ignored by legacy <= 0.8.15 hosts and a `K_SOLO` ACK reply (`kSoloAckMagic`) sent only to tagged batches and ignored by legacy guests.
- Duplicate replays of an accepted `batch_id` return an idempotent `Accepted` ACK without double-applying; distinct second batches in the same away period and stale-world batches are refused; legacy <= 0.8.15 hosts that send no ACK complete cleanly after `kSoloLegacyAckFallbackS` (3 s) or a post-send table update.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/social_tests.cpp`); live two-instance delayed editor return test (`creature_solo_kills`, `species_table`) queued for integration pass.
switch: social.solo_table (existing BUG-1527 switch; per-guest window and negotiated ACK are unconditional under `social.solo_table`)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/social_tests`): `test_bug2196_delayed_solo_handoff()` aborted with `Assertion 'tx.size() == 2 && bid != 0' failed` (exit 134), reflecting immediate untagged discard and global 25 s cutoff.
- Post-fix PASS (`fca6bbf4`, ASan+UBSan): `social_tests: OK`, verifying delayed editor returns at 25.0 s, 25.01 s, and 60.0 s credit hunt (kill) and social (impress) events once on both cards, `RetryLater` retention and retry, idempotent same-batch replay and rejection of second distinct batch, 25 s active-in-world and 600 s editing bounds, world change and slot reuse invalidation, and mixed-version interop with both legacy guests and legacy hosts.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py` (0 problems), `re_lint.py` (0 problems), `docs_lint.py` (0 problems), `labimpact.py --check`, `msg_manifest.py check`, `refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `fca6bbf4` on `fix/l5b-social` and verified with ASan+UBSan `social_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
