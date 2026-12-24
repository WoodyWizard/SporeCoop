---
id: BUG-2084
title: civ: fix 12 Civilization Stage bugs from spore-decomp audit (mAttackers UAF, Comm, ForceChange, Sell Ratio, Outfitter, AI, Trade Routes)
status: fixed
kind: bug
stage: Civ
reported: 2026-12-23
source: spore-decomp cross-audit (P0-02, P0-14, P0-15, P1-31..P1-37, P2-04, P2-05)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: de62a646 baad2eef
tests: make test, civ_coop
signature:
docs:
related: BUG-2033, BUG-2074
---

## Report
Cross-auditing Civilization Stage against `spore-decomp` uncovered 12 confirmed bugs:
- `P0-02`, `P0-14`, `P0-15`: `cCulturalTarget::mAttackers` (`+0x1F4`) UAF risk, `h_CreateCivCommEvent` / `0x942BFB93` greeting dialog handling, and `cCity::ForceChange` / `UpdateHolomessiah` sync gaps.
- `P1-31`: Hardcoded `kBuildingSellRefundRatio = 0.5f` ignored Spore's difficulty-scaled refund multiplier (`1.0f` Easy / `0.75f` Normal / `0.5f` Hard).
- `P1-32`: Civ Outfitter `ContinueLoading` overwrote every civ's `+0x268` species key without restoring non-owning nations or re-checking live `+0x268` on Host.
- `P1-33`: Economic NPC AI `BuyCities` skipped only `mIsPlayerOwned (+0x89) == 1` (Host), silently auto-buying Guest Rivals' non-capital cities.
- `P1-34`: Gadget Bomb (SW 1) broadcast `0x05776D99` planet-wide without `g_in_global_sw_launch`, auto-declaring War on Neutral human rivals.
- `P1-35`: `mConvertPercent` (`city+0x750`) is clamped to `[0.0f, 100.0f]`, making `civ_host.cpp`'s `>= 190.0f` religious capture check dead code.
- `P1-36`: Guest Gift/Tribute diplomacy math divided by 3x/2x when `at_war` instead of Spore's `IsAllied` with any OTHER civ (`attitude >= 4`).
- `P1-37`: `City_RemoveTradeRouteByPol` erases only the first matching route per call; `civ_rivals.cpp` called it once per city, leaving 2nd+ trade routes intact.
- `P2-04`: `h_CivAI` skipped `Civ::Update` for all civs on Guest including `my_civ`, silencing `mCityMusic` (`+0x274`).
- `P2-05`: Host NPC parity gaps: unhooked `RecordFoughtEnemyEvent` and `h_PickAttackTarget`/`h_PickNemesis` missing `g_saved_nations` and Easy `city+0x33C` shield spoofing.

## Root cause
Civilization AI, diplomacy, sell-refund tuning, conversion percent range, and trade-route removal internals differed from prior assumptions without retail source.

## Fix
1. Wave 1 (`de62a646`): Fixed `cCulturalTarget::mAttackers` (`+0x1F4`, `P0-02`), `h_CreateCivCommEvent` + `0x942BFB93` greeting dialog (`P0-14`), and `cCity::ForceChange` (`0x00BE9E00`) + `UpdateHolomessiah` (`0x00BEAD00`, `P0-15`).
2. Wave 2 (`baad2eef`):
   - Queried EP1 `GameCiv_GetBuildingSellRefundRatio` (`H->rebase(0x00CF7BB0u)`) with difficulty fallback (`1.0f/0.75f/0.5f`) in `civ.cpp` & `civ_rivals_logic.h` (`P1-31`).
   - Checked live `+0x268` in `host_apply_guest_species` and saved/restored non-owning nations around Civ Outfitter `o_CivMsg` in `civ_editors.cpp` (`P1-32`).
   - Hooked `CivAI_BuyCities` (`H->rebase(0x00BF12B0u)`) / blocked NPC buyouts of Guest cities (`P1-33`); held `g_in_global_sw_launch` for SW 1 Gadget Bomb (`P1-34`).
   - Fixed `mConvertPercent` thresholds (`190 -> 95` in `civ_host.cpp`, `200 -> 100` in `civ_influence.cpp`, `P1-35`).
   - Replaced `at_war` with `is_allied_with_other` for Guest Gift/Tribute math (`P1-36`), looped `a_CityRemoveTradeByPol` up to 32x (`P1-37`), ran `mCityMusic` (`H->rebase(0x00BDA0F0u)`) on Guest (`P2-04`), and hooked `RecordFoughtEnemyEvent` (`H->rebase(0x00D062B0u)`) + Easy `city+0x33C` / `g_saved_nations` (`P2-05`).
   - Added unit tests in `tests/civ_tests.cpp` and `tests/civ_rivals_tests.cpp`.

## Verification
PASS: `make test` (`civ_tests`, `civ_rivals_tests`, full 10-suite run) and live 2-instance lab run `out/lab/20261223-203616` (`civ_coop` PASS in 48 s, 0 faults).
no-fail-run: engine audit fixes verified against retail EP1 disassembly, unit tests, and live `civ_coop` run `out/lab/20261223-203616`.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `de62a646` (Wave 1) and `baad2eef` (Wave 2).
- 2026-12-23: released in 0.8.11.
