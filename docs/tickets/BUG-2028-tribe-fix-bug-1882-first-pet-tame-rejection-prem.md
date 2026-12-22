---
id: BUG-2028
title: Tribe: fix BUG-1882 first-pet tame rejection, premature DomesticateAnimal/Action 25 multi-dispatch, infinite taming bone-loop softlock and delayed idle animation flush
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 76a25883
tests: tests/tribe_tests.cpp, rivals_tribe_abilities_pets
switch: none (domestication order and bone-loop recovery)
signature:
docs:
related:
---

## Report
In Tribal Stage co-op:
1. A Guest's first pet tame order on a brand-new tribe was rejected on the Host (`tribe has no animal pen`).
2. Ordering a tame on a Friendly (not yet Allied) wild creature prematurely domesticated/painted it instead of feeding it first, and dispatching `Action 25` to multiple selected citizens caused conflicting orders.
3. Citizens could get stuck in an infinite bone-licking taming loop holding bone item `0xC` even after being ordered to walk or eat.
4. On Guests, finishing an action animation lingered for 1+ seconds before returning to idle/walk because `kind 10` idle updates only ran at 1 Hz over unreliable UDP.

## Root cause
Observed via `SporeApp.exe` disassembly and code inspection:
1. `BUG-1882` checked `tribe + 0x19C4 != nullptr` (animal pen) BEFORE calling `domesticate_animal()`. Disassembly of `DomesticateAnimal` (`0x00DB5E10`) and `cTribe::SetupDomesticatedHerd` (`0x00C90080`) shows `+0x19C4` is lazily created on the first pet whenever `tribe + 0x2D4 != nullptr`.
2. `decide_domesticate_order` treated `species_rel == 4` (Friendly) the same as `species_rel == 6` (Allied). Vanilla `DoActionGeneric` (`0x00CD13DF..0x00CD149D`) only calls `DomesticateAnimal` + `Action 25` for `species_rel == 6`, and issues `Action 20` (`FeedWild`, `0x00D9DC40`) for `species_rel != 6`. Furthermore, `Action 25` group `0x05656480` allows only 1 adult citizen, whereas `host_command` dispatched it to all selected members.
3. Overriding a citizen stuck in BT node `0x05655019` (`Action 25`) or holding bone `0xC` (`+0xFFC`) did not detach the handheld bone, cancel `Action 25` (`Citizen_CancelAction` `0x00DA61D0`, `bool cdecl(citizen*, int action)`), or force an idle refresh.
4. `send_member_anims` (`mods/coop/tribe_anims.cpp`) gated all `kind 10` idle messages behind the 1 Hz unreliable snapshot timer.

## Fix
- `mods/coop/tribe_logic.h`:
  - Restrict `is_domesticate_species_rel_ok` to `species_rel == 6` (Allied).
  - Update `decide_domesticate_order` to return `DomesticateAction::FeedWild` for `species_rel == 4` (Friendly) and `DomesticateNow` / `WalkOnly` only for `species_rel == 6` (Allied).
  - Add `should_clear_tame_bone` helper for BT node `0x05655019` / `Action 25` / bone `0xC` recovery.
- `mods/coop/tribe_host.cpp` & `mods/coop/tribe.cpp`:
  - For `Action 25`, pre-check `tribe + 0x2D4 != nullptr` instead of `+0x19C4`; rewrite `FeedWild` decisions to `Action 20`; verify `tribe + 0x19C4 != nullptr` after `domesticate_animal()` (or fall back to `CMD_WALK` if `WalkOnly` with no pen yet); and dispatch `Action 25` to only the 1 closest live adult.
  - Add `clear_tame_bone_loop(c, overridden)` calling `set_hand(c, 0)`, `SporeCoop::Citizen_CancelAction(c, 25)`, and `game::idle_refresh(c, true)`, invoked before walk/eat/non-tame overrides (Host local + Guest `host_command`) and periodically in `host_tick` for citizens holding bone `0xC` outside `Action 25`.
- `mods/coop/tribe_anims.cpp`:
  - Track per-member last drawn animation (`g_last_drawn_anim`) and flush `kind 10` reliably and immediately on non-loco to `loco_anim` transitions before the 1 Hz gate.
- `tests/tribe_tests.cpp`:
  - Add unit tests for `decide_domesticate_order` (`rel == 6` vs `4` vs `5`) and `should_clear_tame_bone`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:15:57-02:17:58) + SporeApp.exe disassembly (`0xCD13DF`, `0xC90080`, `0xDA61D0`)
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `tribe_tests` under ASan/UBSan): PASS
- Live SPORE-lab PASS: `20261222-125529` (`rivals_tribe_abilities_pets`, `rivals_tribe_polish`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 76a25883; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
