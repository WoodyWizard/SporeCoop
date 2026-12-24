---
id: BUG-2091
title: civ: fix 20 Civilization Stage & Civ Rivals bugs from Pass 2 spore-decomp audit (CommRelPanel OOB, Advance-to-Space softlock, Pie UAF, Sea/Air IDs, Diplomacy)
status: fixed
kind: crash
stage: Civ
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (#303 P0 #3, #302 P0 #5/#6, VA-P1-07, #278 P1 #1/#2/#8..#13, #302 P1 #24..#27, #303 P1 #4, #320 P1 #6, #278 P2 #2, #302 P2 #7, #320 P2 #2)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: 52387f93 3e861ba8 75471767 5ff0f711
tests: make test, make test-win, civ_coop, rivals_civ, rivals_civ_spec_sw
signature: 0x00E06630
docs:
related: BUG-1549, BUG-1703, BUG-2033, BUG-2046, BUG-2084
---

## Report
Pass 2 deep cross-auditing uncovered 20 confirmed Civilization Stage & Civ Rivals bugs (including 3 P0 crash/OOB/softlock bugs):
- `#303 P0 #3`: `cSPUIGlobalUICiv::AssignFreeCommRelPanel` (`EP1 0x00E06630`) wrote OOB at `nIndex == 4` directly over `mpProgressBarC0 (+0xC0)` / `mpFieldC4 (+0xC4)` on Civ Rivals Guests, crashing on dereference.
- `#302 P0 #5`: Clicking Advance-to-Space (`0x06453746`) while refused/dropped by `vote.cpp` leaked `Pause(0x04BF38A6)`, `mLockCount++`, `CameraManager+0x364 = 0`, and `ds:0x01686AF0 = 1`, permanently softlocking the client.
- `#302 P0 #6`: `h_CivPieCmd` returned `0` on Guest without calling `cSPPieMenu_HideUTFMenu(1)` or clearing raw `ui+0x10C`, causing a stuck Pie Menu and fall-through UAF crash after building demolition.
- 14 P1 & 3 P2 bugs: All 6 Sea & Air vehicle design IDs were inverted vs retail EP1 table `0x0147496C`; Civ Rivals Guest-vs-NPC `CalculateRelationshipAbsolute` (`0x00D05A60`, Guardrail #4: single-side Guest-vs-NPC spoof only + re-entrancy guard) and DiploDervish (`+0x4B8`) parity; `EstablishTradeRouteOrder_Tick` (`0x00DCA090`) unreachable `kSkTradePrompt` & War trade cancel; Spice geyser `cCommodityNode::TakeDamage` (`0x00BFFC10`) & Economic buy/bribe Rivals/Together wallet gates; `cCity::MilitaryCapture` (`0x00BE9AD0`) & `ReligiousCapture` (`0x00BEAB80`) pre-denial follower wipe / hall disable; `GetSuperweaponKind` (`0x00E053A0`) Guest cards; `guest_sw_fx` SW 0/2/5/8, ICBM/Global Merger protected-capital filtering & `city+0x762`, superweapon `damageType` capital/duration/heal gates, `GetCulturalTargetPosition` caster spoof, and discrete 5-tier `CMD_BUYCITY` bid pricing + `BuyCityUnder`/`BuyCityOver`; `civ_species` `+0xB20` save swap & `save_start()` perspective restore; Civ right-rail vehicle roster owner-change sync; `Civ_SetSpeciesKey` (`0x00BEBF20`) non-owning block during Civ Outfitter return (unified under `gamefixes::civ_species_key_guard` -> `civedit::should_block_set_species_key` in `75471767`); Guest `cCommodityNode` `mMineState == 1` cancel on save/disconnect; and `StealEnemySpiceGeyser` (`0x00BF9FB0`) Easy-shield & tribal-AI parity.
- Live lab verification (`out/lab/20261224-151259`) also caught and fixed a 0-indexed `game::swap_open` close bug (`if (m_player)` / `if (m0)` false on index `0`) in `civ_rivals.cpp` (`5ff0f711`) that caused a `0xC00000FD` stack overflow during War city capture.

## Root cause
Unbounded `AssignFreeCommRelPanel` slot indexing, unhooked pre-editor `0x00CF82C0` Advance-to-Space transition, raw `ui+0x10C` pie-menu lifetime, swapped EP1 Sea/Air design table constants, Host-only `mIsPlayerOwned`/`mbIsPlayerCity` checks in Civ diplomacy/trade/geyser logic, and 0-indexed `swap_open` return testing.

## Fix
Implemented all 20 fixes across `civ.cpp`, `civ_guest.cpp`, `civ_host.cpp`, `civ_shots.cpp`, `civ_species.cpp`, `civ_editors.{h,cpp}`, `civ_rivals.cpp`, `civ_rivals_logic.h`, and `gamefixes.cpp`; wired `pause_guard::ScopedSuppressedResume` into `civ.cpp::h_CityListener` and unified `Civ_SetSpeciesKey` / `CalculateRelationshipAbsolute` single hooks (`75471767`); replaced `if (mark)` with explicit `bool` flags on all 8 `swap_open` sites in `civ_rivals.cpp` (`5ff0f711`); added unit tests in `tests/civ_tests.cpp` and `tests/rivals_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `civ_coop` (`out/lab/20261224-151259`), `rivals_civ`, and `rivals_civ_spec_sw` (`out/lab/20261224-152143`) (0 hook errors, 0 swap-guard warnings, 0 faults).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance Civ lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `52387f93`, `3e861ba8`, `75471767`, and `5ff0f711`.
- 2026-12-24: released in 0.8.12.
