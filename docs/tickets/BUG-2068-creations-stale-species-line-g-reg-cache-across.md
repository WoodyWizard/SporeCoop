---
id: BUG-2068
title: creations: stale species_line g_reg cache across sessions breaks 0x7B outfits and Civ designs
status: fixed
kind: bug
stage: All
reported: 2026-12-23
source: teamwork-audit-0.8.10
role: both
versions: 0.8.10
fixed_in: 0.8.10.1
branch: main
commits: 3dd1ac64
tests: make test
signature:
docs:
related:
---

## Report
creations::on_session_end() cleared g_line_pkgs while species_line.cpp::session_reset() left g_reg populated, causing session 2 take_bundle() to skip line_register() and break 0x7B...... outfits and Civilization designs.

## Root cause
species_line.cpp left g_reg intact across session reset even though creations cleared g_line_pkgs.

## Fix
Added session-scoped RegCache and should_register_shared_bundle() in species_line_core.h (rebased creations 1 3 hash in net/messages.lock with identical wire bytes), cleared g_reg in session_reset(), and tracked g_reg.size() in SESSION_STATE.

## Verification
PASS: make test (species_tests all passed, ASan/UBSan).
no-fail-run: Teamwork audit regression fix verified via unit tests and Gate 1/2.

## History
- 2026-12-23: opened and fixed in the post-0.8.10 Teamwork audit pass.
- 2026-12-23: released in 0.8.10.1.
