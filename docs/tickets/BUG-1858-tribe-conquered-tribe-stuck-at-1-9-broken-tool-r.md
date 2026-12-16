---
id: BUG-1858
title: Tribe: conquered tribe stuck at 1/9, broken tool rack clamped to 1 HP, leaked Creature eggs/cocoons, and Outfitter wipes pets/Epic
status: fixed
kind: desync
stage: Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:42:28, 00:55:44, 02:46:54, 02:55:52, 02:56:26)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3, 5a1c217e
tests: make test, tribe_tools, tribe_epic, rivals_tribe_abilities_pets
signature:
docs:
related:
---

## Report
Conquered enemy villages stayed at 1/9 population; a broken tool rack (Fishing Spear) showed 1 HP on guest vs 0 HP on host; glowing Creature eggs/nests persisted only for guests in Tribe; opening Tribal Outfitter despawned domesticated pets/Epic and showed a 'playing alone' toast.

## Root cause
(1) KO'd enemy Chieftains (+0xB5E == 1) remained in mTribeMembers/+0x354 and mpLeader (+0x11C) after mConquered (+0x556) became 1; (2) realign.cpp:375 applied the kHut std::max(1.f, ...) clamp to kTool as well and omitted kFlDown (+0x154 == 2) for kTool, while make_tool_in omitted +0x84|=8 and +0xA2=1; (3) cocoon.cpp:314-328 skipped release_session_fx() on kWorldChange, nest.cpp:1017-1025 leaked g_mirrors/g_own and mirrored eggs in kTribe, and realign.cpp:386 did not remove excess kNest in kStTribe; (4) npc_proxy_rules.h:89-92 returned guest_editor_hold == false in kTribe so npc.cpp:4478 destroyed all pet/Epic proxies on host Outfitter entry without away_locals(), and tribe.cpp:8395-8414 destroyed host's Epic on Outfitter save.

## Fix
Removed KO'd members and cleared mpLeader (+0x11C) on conquered enemy tribes (+0x556 != 0) on host and guest; encoded/applied kFlDown (+0x154 == 2) and allowed 0 HP for kTool in realign.cpp (keeping 1 HP floor for kHut only) plus native tool flags +0x84|=8/+0xA2=1; removed excess kNest in kStTribe, released cocoon VFX on kWorldChange, and cleaned egg mirrors on world change / kTribe; held Tribal pet/Epic proxies during host Outfitter in npc_proxy_rules.h, stashed/restored host Epic across Outfitter save, and localized Tribal Outfitter toast.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4, 00:42:28, 00:55:44, 02:46:54, 02:56:26).
- PASS make test and PASS tribe_tools, tribe_epic, rivals_tribe_abilities_pets in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3, 5a1c217e and verified for 0.8.8.5.
