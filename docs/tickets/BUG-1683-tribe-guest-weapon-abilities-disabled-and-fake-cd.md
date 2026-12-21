---
id: BUG-1683
title: "Tribe: Guest combat tool abilities (Torch/Axe/Spear slots 0..2) permanently greyed out mid-combat, plus fake 2s consequence HUD cooldown"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 00:36:37-00:36:50, 720p frame 00:36:40) + SporeApp.exe 0x00D1FB30 disassembly
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 5f9bef23, ce416638, 81bb5617
tests: tribe_coop, tribe_play, rivals_tribe, tests/tribe_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1561, BUG-1587, BUG-1643, BUG-1661
---

## Report
Confirmed on YouTube VOD (`00:36:37`, 720p frame `00:36:40`): while a Guest's citizens are actively swinging axes in melee combat, the Axe combat ability button is greyed out with tooltip "Доступно только во время боя" ("Only available in combat").
1. **All 3 combat weapon abilities (`TribeAbilities[0..2]`: Torch tool 1, Axe tool 2, Spear tool 3) are permanently unusable on Guests:** `AbilityBar_Status` (`0x00D1FB30` @ `0x00D1FC87..0x00D1FD20`) requires selected citizens to have `GetCombatTarget() != nullptr` (`+0xE7C`) and active BT node `ai+0x1D8 == 0x05218BB3`. Because `h_BTTick` (`tribe.cpp:638-642`) skips BT ticks on Guest citizen mirrors, neither field is ever set. `tribe.cpp:4547-4561, 5003-5040` (`h_BarStatus`, `on_tribe_bar_use`) only hook consequence abilities (`52..57`) and social instruments (`3..5`), completely omitting weapon slots `0..2`. Also `tribe_social_guest_tick` (`4947-4956`) only rebuilds the ability bar on tools `4..6`, not `1..3`.
2. **Consequence ability HUD cooldown (`tribe.cpp:4443, 5016`)** uses a fake local 2.0 s timer instead of Host's real 30-120 s cooldown, so the HUD shows abilities ready while Host rejects them.

## Root cause
- Guest citizen mirrors skip BT ticks without replicating an `in_combat` bit or real Host ability cooldowns, and `tribe.cpp:5003-5040` ignores weapon ability slots `0..2`.

## Fix
- Replicated per-citizen combat weapon readiness (`member_in_combat()`, `member_tool_ability_ready()`) and real native chieftain consequence cooldowns (`chieftain_native_remaining_cd()`) from Host to Guests over `kAnimTribeCombat = 25` (`tribe_combat_host_tick()`, `on_tribe_combat_msg()`) in `mods/coop/tribe.cpp` and `mods/coop/tribe_logic.h`.
- Extended `tribe_social_guest_tick()`, `h_BarStatus`, `on_tribe_bar_use()`, and `host_social_play()` (`kCmdSocialPlay = 5`) in `mods/coop/tribe.cpp` to rebuild and activate weapon ability slots `0..2` (Axe/Spear/Torch, tools `1..3`) alongside instruments (`3..5`).
- Verification scope: New C++ unit test `v087_tribe_wave1_logic()` in `tests/tribe_tests.cpp` (`ce416638`: weapon/instrument slot mapping & `tribe_weapon_ability_status`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `tribe_coop`, `tribe_play`; `144554` `rivals_tribe`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (tribe_coop, tribe_play), out/lab/20261209-144554 (rivals_tribe).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and `0x00D1FB30` cluster expansion.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
