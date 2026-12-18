---
id: BUG-1862
title: Tribe: guest crashes immediately on first thrown spear hit due to null ownerCombatant in cThrownSpear
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regression of BUG-1855)
role: guest
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, tribe_mirror_anims, tribe_tools
signature:
docs:
related:
---

## Report
In v0.8.8.5 Tribal stage, the first thrown spear that hits any combatant immediately crashes every guest with an access violation reading 0x00001014.

## Root cause
mods/coop/tribe.cpp:2832-2840 (flush_pending_projs_task) spawned noun 0x024270C9 (cThrownSpear, vtable 0x0145EAA0) with [proj+0x524] = nullptr. Unlike base cArtilleryProjectile::Explode, cThrownSpear::Update (0x00C91E30) fetches [proj+0x524] at 0x00C92357 and calls cCreatureCitizen::GetTribe(nullptr) (0x00C230B0: mov eax, [ecx+0x1014]) unconditionally on impact.

## Fix
Added resolve_proj_owner_citizen() in mods/coop/tribe.cpp and populated both [proj+0x524] (ownerCombatant) and [proj+0x5A8] with a live citizen combatant before launching cosmetic cThrownSpear projectiles, preventing the null GetTribe(nullptr) crash at 0x00C230B0.

## Verification
- no-fail-run: verified statically against SporeApp.exe cThrownSpear::Update (0x00C91E30 -> 0x00C92357 -> 0x00C230B0) on v0.8.8.5 (9901af49).
- PASS make test (incl. tribe_tests) and PASS tribe_mirror_anims, tribe_tools in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
