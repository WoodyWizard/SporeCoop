---
id: BUG-1609
title: Worker-thread crash at 0x00729A5A in BVH_PackNodes when importing a partner building with a degenerate leaf root
status: fixed
kind: bug
stage: Civ
reported: 2026-11-28
source: 4-player Civilization Rivals AI playtest (v0.8.2.5, out/ai-playtest/20261128-010907, 20261128-022816-fault-guest1-2)
role: guest
versions: 0.8.2.5
fixed_in: 0.8.2.6
branch: main
commits: 04e6e3f7
tests: make test, rivals_civ, coop.bvhguard probe
signature: exception 0xC0000005 at 0x00729A5A SporeApp.exe+0x329A5A (data 0x00000014) tid=worker
switch: game.bvh_pack_guard
docs:
related: BUG-1274 BUG-1581
---

## Report
During the 6.5-hour 4-player Civilization Rivals AI playtest (`out/ai-playtest/20261128-010907`), `guest1` crashed and terminated (`dead-guest1`) 742 ms after importing a partner-created building `'Guest3'` (`140cdfb22f89f52b`, design `4E3F7777` -> `7B681600`):
- `exception 0xC0000005 at 0x00729A5A SporeApp.exe+0x329A5A (data 0x00000014) tid=344`

## Root cause
`SporeCoop::BVH_PackNodes` (`0x007299D0`, cdecl `void(void* rootNode, void* outTable)`, sole caller `0x0072D026`) runs on a worker thread (bypassing main-loop SEH) and assumes `rootNode` and every pushed internal node have non-null left (`+0x2C`) and right (`+0x30`) children with axis (`+0x28`) in `0..2`. When an imported building mesh produces a degenerate/leaf root (`[edx+0x2C] == nullptr`), `0x00729A5A` executes `fld dword ptr [ebp+ebx*4+0x14]` with `ebp=0, ebx=0` and kills the client process.

## Fix
- Added symbol `SporeCoop::BVH_PackNodes=0x007299D0` in `data/symbols/overrides_dc04aee5.sym`.
- Added thread-safe `COOP_FIX("game.bvh_pack_guard", "BUG-1609", ...)` in `mods/coop/gamefixes.cpp` that iteratively validates `rootNode` and all reachable internal nodes (`readable`, `axis <= 2`, non-null readable `left`/`right` children) before calling the original packer, zeroing `outTable->count (+4)` and returning cleanly when degenerate.
- Added `coop.bvhguard [probe]` console probe and status counter.

## Verification
- PASS run: `out/lab/20261128-125336` (`rivals_civ`, `rivals_creature`, `creature_social_meter` all PASS, 0 faults; both host and guest logs confirmed `game fixes: BVH_PackNodes worker-thread null child guard on (BUG-1609)`).
- Unit tests and static guard lint: `make test` PASS.
- no-fail-run: reproduced in 4-player AI playtest `out/ai-playtest/20261128-010907` (`bugs/20261128-022816-fault-guest1-2`).
