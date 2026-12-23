---
id: BUG-2012
title: Net, DBPF, Space: cap RefPack decompression bomb / 64-bit index overflow and validate non-finite floats across wire decoders and fuzzers
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 2 security & fuzzing audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 2366168f
tests: make test, tests/fuzz_decoders.cpp, tests/validate_tests.cpp
signature:
docs:
switch: none (wire/archive bounds and finite-float validation; always on)
related: BUG-0208
---

## Report
Wire-decoder and DBPF security audit uncovered two DoS / memory-corruption vectors plus missing finite-float checks:
1. `mods/coop/net/dbpf.cpp` could truncate 64-bit DBPF index sizes/offsets when casting to `uint32_t`, allowed unbounded index entry counts, and did not deduplicate overlapping RefPack `(offset, size)` spans or cap total decompressed bytes per scan, enabling a small crafted `.package` or creation bundle to trigger a RefPack decompression bomb (OOM).
2. `mods/coop/wire/space_allies.h`, `mods/coop/wire/space_planets.h`, `mods/coop/session_glue.cpp`, and `mods/coop/civ_guest.cpp` accepted non-finite (`NaN`/`Inf`) floats in quaternions, totals, and vectors, and `session_glue.cpp` did not sanitize control characters on text fields via `utf8::clean_text`.

## Root cause
`dbpf.cpp` performed 32-bit index arithmetic without a cumulative scan decompression budget, and several Space/Session/Civ wire decoders lacked `std::isfinite` checks and fuzzer coverage.

## Fix
- Hardened `mods/coop/net/dbpf.cpp` with 64-bit offset+size overflow checks, index entry count cap, overlapping `(offset, size)` span deduplication, and a 128 MiB cumulative RefPack decompression scan budget.
- Added `std::isfinite` checks to `mods/coop/wire/space_allies.h`, `mods/coop/wire/space_planets.h` (rebased `messages.lock`), `mods/coop/session_glue.cpp` (`Quat`/`Vec3`/`total` + `utf8::clean_text`), and `mods/coop/civ_guest.cpp`.
- Added 4 additional wire decoders to `tests/fuzz_decoders.cpp` and updated `tests/validate_tests.cpp`.

## Verification
- no-fail-run: verified under ASan+UBSan (`make test`, `fuzz_decoders`, `validate_tests`), 12.46M-exec `libFuzzer` campaign (0 crashes), and Wave 3 live Red-Team Peer (3,720 hostile NaN/Inf/RefPack/fuzzed UDP messages across all 5 stages, 0 faults).
- PASS `make test` and Wave 3 Red-Team Peer (5/5 stages PASS).

## History
- 2026-12-22: filed and fixed during Wave 2 wire/DBPF security audit.
- 2026-12-22: released in 0.8.10.
