---
id: BUG-1702
title: "Hostile Wire Validation & Full v0.8.7 Decoder Fuzz Coverage (WC_DAMAGE off, Transform/pos isfinite, noun whitelists, tests/fuzz_decoders.cpp)"
status: open
kind: bug
stage: All
reported: 2026-12-09
source: Post-v0.8.7 Static Cluster Audit (Auditor 4 - wire parser safety & fuzzer coverage)
role: both
versions: 0.8.7
fixed_in:
branch:
commits:
tests: tests/fuzz_decoders.cpp, tests/space_tests.cpp
switch: none
signature:
docs:
related: BUG-1657, BUG-1658, BUG-1666, BUG-1669, BUG-1671
---

## Report
Post-release wire security and fuzzer audit found untrusted field handling in new v0.8.7 packet handlers and zero fuzzer coverage for new v0.8.7 decoders:
1. **[HIGH - ARBITRARY OFFSET VTABLE CALL] `mods/coop/spacecoop.cpp:4024-4090` (`WC_DAMAGE`):** Applies a network-supplied `off` value directly into an object pointer / vtable call without whitelisting valid damage-method offsets or validating the target object class.
2. **[HIGH - NON-FINITE TRANSFORM/POS & UNWHITELISTED NOUNS] `mods/coop/spacecoop.cpp:4024-4246`, `mods/coop/civ.cpp:3371, 5028`, `mods/coop/tribe.cpp:6620, 6712`:** Missing `std::isfinite` checks on 56-byte `Transform` and 3D `pos` vectors before passing them to native physics/spatial setters, and missing noun whitelists on `WC_DESTROY_CITY`, `WC_COLONY_OP`, and `TFX_ABDUCT`.
3. **[HIGH - ZERO v0.8.7 FUZZER COVERAGE] `tests/fuzz_decoders.cpp`:** None of the new v0.8.7 wire decoders (GA `K_PROPOSE_DELTA`/`K_DEATH_DELTA`/editor blobs, Space `WC_*`/`TFX_*`/badges/squadron, Civ ornaments/walls/superweapons/rivals away, Tribe social/gift/trap/ability, etc.) are exercised in `tests/fuzz_decoders.cpp`.

## Root cause
Rapid v0.8.7 feature additions trusted peer-sent fields and omitted matching fuzz harness entries.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from post-v0.8.7 static cluster audit.
