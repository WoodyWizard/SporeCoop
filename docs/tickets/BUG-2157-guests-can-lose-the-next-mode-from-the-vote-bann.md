---
id: BUG-2157
title: Guests can lose the next mode from the vote banner across different languages
status: open
kind: bug
stage: UI
reported: 2026-12-29
source: Local systems review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1749, BUG-1852, BUG-1960
---

## Report
Start a Cell to Creature vote on a Russian host with an English guest and the Rivals feature enabled. The guest
cannot resolve the next stage and the banner falls back to the original vote text without the next Together or
Rivals mode. A ready reset after changing the mode does not fix the label.

## Root cause
mods/coop/vote.cpp:1581,1606 sets a localized sentence and a host-only stage. broadcast_vote at 1915-1944 writes
the sentence, editor, flags and round. The guest keeps the sentence in handle_vote_message at 2514-2521 and
2580-2585. For this action there is no stage-specific editor. vote_next_stage at 40-67 searches in English and
the local language only. In coop.cpp:2542-2561 the fallback branch omits the mode. The host retains its separate
stage, and this issue does not imply that vote counting failed.

## Fix
Open. Send a stable target stage as a backwards-compatible optional field and use the local language to render
it. Preserve the text fallback for old builds. Recheck the mode on a ready reset, and cover all language
combinations plus a non-transition action.

## Verification
A C++ probe linked the production translation tables and exercised the Cell transition text, extracted writer
and receiver fields, and production vote_next_stage for every ordered pair of five locales. Nine of 25 resolved
a target. All five English-host cases and every same-language pair succeeded. All 16 different-language cases
with a non-English host returned Stage::None. Repeating with kVoteResetReady set produced the same matrix. The
displayed fallback is inferred from the banner branch. No live UI was run.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
