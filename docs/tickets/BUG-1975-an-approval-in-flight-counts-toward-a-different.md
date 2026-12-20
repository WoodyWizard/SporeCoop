---
id: BUG-1975
title: An approval in flight counts toward a different vote or stage mode
status: fixed
kind: bug
stage: All
reported: 2026-12-19
source: Network replay of the F9 vote following BUG-1960 and BUG-1962
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 46e82715, b6beca4c
tests: vote_mode_reset
switch: none (wire question id checked on MSG_VOTE and MSG_READY; legacy 1-byte READY preserved)
signature:
docs: docs/04-netcode.md
related: BUG-1960, BUG-1962
---

## Report
Under network delay, a guest's `MSG_READY` approval or veto sent for an earlier vote question (or before the host switched the next-stage Together/Rivals mode) could arrive after the host reset approvals and silently count toward the new question.

## Root cause
`MSG_VOTE` and `MSG_READY` carried no question identifier, so the host could not distinguish a late reply to a previous vote round from a reply to the current vote round.

## Fix
- `mods/coop/net/messages.def`, `mods/coop/net/messages.lock`, `mods/coop/net/protocol.h`, `docs/04-netcode.md`: appended an optional trailing `u32 round` question ID to `MSG_VOTE` and `MSG_READY` (`session 1.6`, `creature 1.8`; older peers ignore the trailing field and 1-byte legacy `MSG_READY` remains accepted).
- `mods/coop/coop_state.h`, `mods/coop/vote.cpp`, `mods/coop/session_glue.cpp`: allocated a monotonic vote round on new votes and `reset_ready`, echoed it on `MSG_READY`, and rejected in-flight approvals/vetoes whose `round` does not match the active question.
- `tools/tests/coop_vote_mode_reset.py` & `tools/tests/suite.py`: ran 3-player `vote_mode_reset` with `SPORE_NET=delay=1` to cover delayed in-flight approvals across a mode switch.

## Verification
- FAIL pre-fix in `out/lab/20261219-145039` (`vote_mode_reset`, 3 players under `delay=1`): delayed approval counted after the host switched stage mode.
- PASS post-fix in `out/lab/20261219-182653` (`vote_mode_reset`, 3 players under `SPORE_NET=delay=1`, 37 s, 0 faults on all 3 games).

## History
- 2026-12-19: opened, fixed in `46e82715`, registered in `b6beca4c`, and verified live on 3 instances in `SPORE-lab`.
- 2026-12-19: released in 0.8.9.
