---
id: BUG-1858
title: Tribe: conquered tribe stuck at 1/9, broken tool rack clamped to 1 HP, leaked Creature eggs/cocoons, and Outfitter wipes pets/Epic
status: open
kind: desync
stage: Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:42:28, 00:55:44, 02:46:54, 02:55:52, 02:56:26)
role: both
versions: 0.8.8.4
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Conquered enemy villages stayed at 1/9 population; a broken tool rack (Fishing Spear) showed 1 HP on guest vs 0 HP on host; glowing Creature eggs/nests persisted only for guests in Tribe; opening Tribal Outfitter despawned domesticated pets/Epic and showed a 'playing alone' toast.

## Root cause
(1) KO'd enemy Chieftains (+0xB5E == 1) remained in mTribeMembers/+0x354 and mpLeader (+0x11C) after mConquered (+0x556) became 1; (2) realign.cpp:375 applied the kHut std::max(1.f, ...) clamp to kTool as well and omitted kFlDown (+0x154 == 2) for kTool, while make_tool_in omitted +0x84|=8 and +0xA2=1; (3) cocoon.cpp:314-328 skipped release_session_fx() on kWorldChange, nest.cpp:1017-1025 leaked g_mirrors/g_own and mirrored eggs in kTribe, and realign.cpp:386 did not remove excess kNest in kStTribe; (4) npc_proxy_rules.h:89-92 returned guest_editor_hold == false in kTribe so npc.cpp:4478 destroyed all pet/Epic proxies on host Outfitter entry without away_locals(), and tribe.cpp:8395-8414 destroyed host's Epic on Outfitter save.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
