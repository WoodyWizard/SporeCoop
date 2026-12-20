---
id: BUG-1968
title: Adventure: a queued campaign load interrupts an active mission
status: fixed
kind: crash
stage: Adventure
reported: 2026-12-19
source: BUG-0427 follow-up audit of world.cpp
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ab1ee51d, 5f8dc187
tests: adventure_save, world_queue
signature: 0xC0000005 at 0x004D8F7C (SporeApp.exe+0xD8F7C), data 0x17C
docs:
related: BUG-0427, BUG-0854, BUG-0157, BUG-1793
---

## Report
Start a tutorial mission from Galactic Adventures with the Creature test fixture installed.
Request `coop.load Game0 Scalinus` while the captain is playing. The campaign must wait
for the player to leave the mission. A guest receiving a host campaign also uses this queue.

## Root cause
In world.cpp, `in_stage` excludes Scenario and the editor check only included Scenario
submode 1. During play, `via_menu_tick` therefore selected the immediate load path for
other modes. This bypassed the adventure save and quit guards in BUG-0854. A request
held during editing could also leave the queue when playtesting started.

## Fix
Apply the same campaign load guard to incoming worlds, queued requests, the deferred
retry timer and the callback outside Present. Keep the held world and its host so the
usual settle delay and cancellation on Leave still apply. `coop.fix world.adventure_load off`
restores the previous Scenario submode check.

## Verification
`adventure_save` checks the game mode and playable captain eight seconds after the
accepted request, plus the pending load in `coop.status`. `world_queue` checks that a
host world held for an editor is still cancelled when leaving the session.

- FAIL in out/lab/20261219-144606, GOG 2024, lane 9, `SPORE_FIX_OFF=world.adventure_load`.
  The save and quit guards passed. The accepted Scalinus load changed Scenario to Creature
  within eight seconds. The game then logged 364 access violations at 0x004D8F7C and
  produced a crash report.
- PASS in out/lab/20261219-145505, GOG 2024, lane 7, `adventure_save`. The same
  request was accepted. Eight seconds later the captain remained playable in
  Scenario, the world was waiting for adventure exit and the game reported zero
  faults. This checks the hold during play. The test ends before the mission exit.

## History
- 2026-12-19: opened.
- 2026-12-19: verified the crash with the switch off and the active mission with it on.
- 2026-12-19: released in 0.8.9.
