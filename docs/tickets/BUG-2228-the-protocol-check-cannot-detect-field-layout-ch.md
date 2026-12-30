---
id: BUG-2228
title: The protocol check cannot detect field layout changes in Cell or Civ messages
status: fixed
kind: test
stage: Tools
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-wire
commits: 060d5f45
tests: tests/wire_tests.cpp, tests/wire_golden_tests.cpp, tools/msg_manifest.py
signature:
docs: docs/04-netcode.md
related: BUG-1137, BUG-1999, BUG-2095
---

## Report
The manifest gate reports no version change for edits to production serializers of Cell food and Civ wallets. It
checks the message metadata but has no codec sources registered for either family. This is a test coverage
defect, not evidence that the released sender and receiver disagree.

## Root cause
mods/coop/net/messages.def:106-108 declares empty codec file lists for cell and civ.
tools/msg_manifest.py:114-157 starts from those lists. It sees seven Cell and six Civ messages but none of the
payload writers, including mods/coop/cellsync_host.cpp:79-87 and mods/coop/civ_wallet.cpp:122-130. The check at
Makefile:288 cannot enforce a version decision for these field edits.

## Fix
Extracted paired `write`/`read` payload codecs for all 7 Cell messages (`CELL_STATE`, `CELL_HIT`, `CELL_EAT`,
`CELL_FOOD`, `CELL_KO`, `CELL_BITTEN`, `CELL_MATE`) into `mods/coop/wire/cell.h` and all 6 Civ messages
(`CIV_STATE` including all 13 auxiliary chunks, `CIV_CMD`, `CIV_BUILD`, `ROLE`, `CIV_ALARM`, `CIV_WALLET`) into
`mods/coop/wire/civ.h`, updating the production senders and receivers in `mods/coop/cellsync*.cpp`,
`mods/coop/civ*.cpp`, and `mods/coop/civ_wallet.cpp` while keeping every emitted byte 100% identical to 0.8.15.
Registered `wire/cell.h` on `cell` and `wire/civ.h` on `civ` via `WIRE_FILES` in `mods/coop/net/messages.def`,
enforced non-empty wire codec file coverage for every message-owning family in `tools/msg_manifest.py` (with
self-tests proving Cell food ACK `u32`->`u16` and Civ wallet `f64`->`f32` edits fail check while gameplay-only
edits in `cellsync_host.cpp` and `civ_wallet.cpp` still pass), rebased `mods/coop/net/messages.lock` for `cell`
and `civ` without a revision bump, classified both headers in `tools/labimpact.py`, and pinned legacy-writer and
golden-hex vectors in `tests/wire_tests.cpp` and `tests/wire_golden_tests.cpp`.

## Verification
- Pre-fix FAIL (`d7cc4b05`, `manifest_coverage.py` probe): `cell messages=7 tracked_files=0`, `civ messages=6
  tracked_files=0`, `civ_wallet.cpp w.f64(v); -> w.f32(v); detected=0`, `cellsync_host.cpp w.u32(ack); ->
  w.u16(ack); detected=0` (while `wire/shared_res.h w.f64(v); -> w.f32(v); detected=1`).
- Post-fix PASS (`060d5f45`): `cell` and `civ` each track 1 direct codec header (3 total tracked files including
  transitive `wire/common.h` and `net/buffer.h`). `python3 tools/msg_manifest.py check` passes (80 types, 72
  space kinds, 10 families locked, docs tables current); `python3 tools/msg_manifest.py --self-test` passes
  (empty codec list fails; `w.u32(ack)`->`w.u16(ack)` in `wire/cell.h` fails; `w.f64(v)`->`w.f32(v)` in
  `wire/civ.h` fails; gameplay-only edits to `cellsync_host.cpp` and `civ_wallet.cpp` pass). Under clang++
  ASan+UBSan+LSan: `wire_tests` passes (150 message kinds), `wire_golden_tests` passes (209 golden vectors, 6188
  checks), `cell_tests` and `civ_tests` pass. `make -j$(nproc) coop` builds cleanly with zero warnings;
  `labimpact.py --check`, `ratchet_lint.py`, and `refactor_oracle.py --verify` all pass.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 060d5f45 on fix/l3-wire; verified byte-identical golden tests and manifest self-test.
- 2026-12-30: released in 0.8.16.
