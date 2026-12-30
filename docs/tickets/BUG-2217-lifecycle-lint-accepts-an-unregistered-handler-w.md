---
id: BUG-2217
title: Lifecycle lint accepts an unregistered handler when a sibling namespace registers its namesake
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: 0c802aa9
tests: tools/ratchet_lint.py
signature:
docs:
related: BUG-1131, BUG-1998
---

## Report
The lifecycle lint accepts an unregistered beta::on_player_leave when alpha::on_player_leave has a hook in the
same source file. Moving the unregistered function into its own file causes a failure. A pure file
consolidation can therefore remove this diagnostic without any new registration.

## Root cause
tools/ratchet_lint.py:412-444 collects all registration argument strings for a source and then checks the bare
handler name against every registration. The scanner already knows the namespace used to report a failure but
does not constrain matching by it. The planted violation at 587-588 has no other same-named hook nearby.

## Fix
Updated `check_lifecycle()` in `tools/ratchet_lint.py` to record each `LIFE_MACROS` registration's enclosing
namespace and match handler references using C++ namespace lookup rules (`_reg_matches_handler`: explicit leading
`::`, relative qualified `ns::fn`, and enclosing-scope unqualified lookup stopping at a shadowing declaration).
Added sibling-namespace combined, cross-qualified, both-registered, and split-file self-test cases to
`tools/ratchet_lint.py --self-test`.

## Verification
- Pre-fix FAIL (`ef3ed5af`, `ratchet_namespace.py`): `combined` with `alpha` registered and `beta` unregistered
  exited 0 (`missed_beta=1`) while `split` failed with `rc=1`.
- Post-fix PASS (`0c802aa9`): `python3 tools/ratchet_lint.py` passes on the full repository (0 problems, 0
  unregistered lifecycle functions) and `python3 tools/ratchet_lint.py --self-test` catches `lifecycle_sibling_ns`
  in both combined and split files while accepting both-registered and cross-qualified registrations (8 planted
  violations, 0 problems).

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 0c802aa9 on fix/coop-815-integration; verified with `tools/ratchet_lint.py --self-test`.
- 2026-12-30: released in 0.8.16.
