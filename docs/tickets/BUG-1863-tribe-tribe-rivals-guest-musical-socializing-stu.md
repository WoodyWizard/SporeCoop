---
id: BUG-1863
title: Tribe: Tribe Rivals guest musical socializing stuck at 0% forever due to unisolated SocialMeterUI pending queue
status: open
kind: desync
stage: Tribe
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: guest
versions: 0.8.8.5
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
In Tribe Rivals, guest musical performances against NPC villages stayed at 0% forever, could never win/ally, and leaked guest notes into host's SocialMeterUI bar; in Tribe Together simultaneous village performances collided on the single SocialMeterUI.

## Root cause
SocialSession scoring calls SocialMeterUI::AddProgress (0x00E315B0), pushing pending deltas onto [ui+0x10..ui+0x14] which TribeUI::Update (0x00CCDECC) drains into [ui+0x68] outside h_BTTick. ScopedSocialUi (tribe.cpp:1160-1221) saved/restored only ui+0x68 and ui+0x7C without isolating [ui+0x10..0x18].

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
