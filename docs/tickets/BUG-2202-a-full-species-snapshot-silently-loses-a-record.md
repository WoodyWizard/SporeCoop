---
id: BUG-2202
title: A full species snapshot silently loses a record when the host adds its missing home species
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-social
commits: fb4fff5f
tests: tests/social_tests.cpp (test_bug2202_species_snapshot_limit)
signature:
docs:
related: BUG-0034, BUG-1561
---

## Report
The host can produce a 513-row relationship snapshot which the guest accepts
as a complete 512-row update. When the missing host species sorts last, the
guest never gets its forced allied relationship. Another sort order can instead
exclude a native species. This is a capacity edge case.

## Root cause
mods/coop/social.cpp:128-141 reads up to 512 native records. In a non-Rivals
Creature session, flush_species_table_now at 3346-3391 appends the host species
if missing, sorts, and hands all rows to send_table at 218-231. The guest loop
at 3742-3766 stops at 512 and publishes the prefix while the Reader remains OK.
The 14,366-byte payload fits the current reliable fragmentation limit in
net/connection.h:80. The discrepancy occurs in the application codec.

## Fix
Defined one unified species snapshot capacity including the synthetic allied home row (`kSpeciesNativeMax = 512`, `kSpeciesSnapshotMax = 513`, `kSpeciesLegacyMax = 512`) and extracted portable snapshot assembly, wire encoding/decoding, and per-peer reader capability tracking in `mods/coop/social_logic.h`, wired into `mods/coop/social.cpp`.

- `build_species_snapshot()` caps native rows at `kSpeciesNativeMax` (512), ensures the host's own species is present and allied (`relation = 6`) within `kSpeciesSnapshotMax` (513), and sorts canonically.
- `decode_species_table()` accepts complete snapshots up to `kSpeciesSnapshotMax` (513) on capable readers and explicitly rejects any payload whose row count exceeds the reader limit, truncates early, or leaves trailing unread bytes (`r.left() != 0`), preventing partial-prefix publication.
- Capable guests advertise `kSpeciesSnapshotMax` once per session via backward-compatible `MSG_SOCIAL` subkind `kSocialKindCaps = 12` (silently ignored by legacy <= 0.8.15 hosts, no `net/messages.def` change); host `send_table()` sends 513-row snapshots only to capable peers and explicitly skips legacy 512-limit peers (`g_table_legacy_refused` + warning) instead of sending a silent partial table, while broadcasting all `<= 512`-row snapshots normally.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/social_tests.cpp`); reaching 512 native species on a live planet is a capacity boundary verified deterministically at the codec and snapshot level (`species_table` lab control queued for integration pass).
switch: social.guest_befriend (existing BUG-1561 switch governs synthetic allied home row inclusion; unified 513-row codec and complete-payload validation are unconditional)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/social_tests`): `test_bug2202_species_snapshot_limit()` aborted with `Assertion 'r.left() == 0' failed` (exit 134), reproducing 28 unread trailing bytes and silent 512-row truncation on a 512-native + missing-home (513-row) snapshot.
- Post-fix PASS (`fb4fff5f`, ASan+UBSan): `social_tests: OK`, verifying 511 and 512 native rows plus missing home sorted both first and last round-trip all permitted rows on capable readers with `r.left() == 0` and home allied, legacy 512-limit peers explicitly reject 513-row snapshots without partial publication and host refuses to send 513-row snapshots to legacy peers until capability is advertised, existing-home 512-row snapshots work on all peers, local creation alias expansion preserves exact byte consumption, and oversized/truncated/trailing-garbage payloads are rejected cleanly.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py` (0 problems), `re_lint.py` (0 problems), `docs_lint.py` (0 problems), `labimpact.py --check`, `msg_manifest.py check`, `refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `fb4fff5f` on `fix/l5b-social` and verified with ASan+UBSan `social_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
