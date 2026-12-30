---
id: BUG-2217
title: Lifecycle lint accepts an unregistered handler when a sibling namespace registers its namesake
status: open
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: ratchet_namespace.py (isolated source probe)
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
Open. Match handler references using their qualified name and the namespace of the enclosing registration.
Preserve explicitly qualified cross-namespace calls and exemptions. Add the same two callbacks to the
self-test in both one and two source files.

## Verification
Compiled synthetic handlers with the actual lifecycle header using g++ syntax checks, then ran the production
lint with an empty lifecycle baseline in a temporary tree. Both registered passed. Both missing failed. With
only beta missing, the split translation units failed and the combined translation unit passed. The probe
demonstrates a tooling blind spot without asserting that a production handler is currently missing.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
