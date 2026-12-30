---
id: BUG-2193
title: A fourth finisher can win a Rivals race when second place leaves before first
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1694, BUG-1798, BUG-2056
---

## Report
In a four-player Rivals race, guests 1, 2 and 3 finish in order. Guest 2 disconnects and then guest 1
disconnects during catch-up. Guest 3 remains connected but the host finishing last can take first place, 100
Chronicle points and the winner slot. Reversing only the two disconnects preserves guest 3's win.

## Root cause
mods/coop/rivals.cpp:1698-1718 calls clear_player_slot on every departure. Race::clear_player in
rivals_logic.h:1136-1167 leaves a hole at second after guest 2 leaves. When first leaves it decrements third
once, leaving guest 3 at rank 2 as winner with rank1_claimed false. report_complete at 1187-1228 then assigns
first place and replaces the winner. rivals.cpp:2015-2041 scores and dispatches that result.

## Fix
Open. Maintain the invariant that the best remaining finisher owns rank 1 when the winner disconnects, including
gaps from earlier departures. Test every departure order and ensure finish order still decides the winner and
points. Preserve the case with no finishers.

## Verification
Compiled the actual host report_stage_complete and on_player_leave functions with real Race and Chronicle state.
A mock four-player roster and clock replaced the session and engine. No live transport, draft callbacks or game.
With departures 1 then 2, guest 3 retained first and the host earned 60 for second. With 2 then 1, guest 3
became rank 2, rank1_claimed was false and the last finisher took first and 100. Both races finished.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
