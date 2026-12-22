---
id: BUG-2043
title: "Civilization: Guest missing unclaimed spice geyser 5s capture progress bar and capture beam VFX"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-22
source: UI audit + binary census
role: Guest
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 6d0bb19d
tests: coop_civ_capture_credit.py, coop_rivals_civ.py, civ_tests.cpp
signature:
docs:
related: BUG-1549
---

## Report
In Civilization Stage, when a vehicle captured an unclaimed spice geyser on the Host, Guests never saw the native 5-second `CaptureBar` progress ring or capture beam VFX above the geyser; the derrick only popped into existence after capture completed.

## Root cause
Unclaimed spice geyser claiming runs on Host via `cCommodityNode_StartClaiming` (`0x00BFE590`, setting `+0x210=5000`, `+0x214=pol`, `+0x1E0=veh`, `+0x1EC=1`, starting timer `+0x1F0`) and `cCommodityNode_CancelClaiming` (`0x00BFE610`). Guest vehicles are mirrors without claiming AI, so the Guest's `cCommodityNode` never entered state `1` (`claiming`).

## Fix
Added `civ.geyser_capture_ui` (`BUG-2043`, default `true`) in `mods/coop/civ_logic.h`, `mods/coop/civ_internal.h`, `mods/coop/civ.cpp`, `mods/coop/civ_host.cpp`, and `mods/coop/civ_guest.cpp` with binary-verified `SporeCoop::cCommodityNode_StartClaiming` (`0x00BFE590`, exact arg order `(node, uint32_t pol, void* claimingVeh)`) and `SporeCoop::cCommodityNode_CancelClaiming` (`0x00BFE610`):
- Host detects active claiming state (`+0x1EC == 1`) and cancellation on unclaimed `cCommodityNode`s and replicates claiming nation political ID + claiming vehicle ID to Guests.
- Guest invokes `cCommodityNode_StartClaiming` / `cCommodityNode_CancelClaiming` on the matched local geyser so the native 5s capture progress bar and beam VFX render identically on Guests.
- Disable switch: `coop.fix civ.geyser_capture_ui off`.

## Verification
- Unit tests (`tests/civ_tests.cpp` under ASan/UBSan): verifies geyser claiming transition detection and wire serialization/validation.
- Live `SPORE-lab` verification (lane 5, 0 faults on Host & Guest): `coop_civ_capture_credit.py`, `coop_civ_planner.py`, and `coop_rivals_civ.py` all `RESULT: OK`.
- no-fail-run: missing Guest spice geyser capture progress UI found by binary audit of `0x00BFE590`/`0x00BFE610`; legacy behavior preserved behind `coop.fix civ.geyser_capture_ui off`.

## History
- 2026-12-22: opened and fixed (`civ.geyser_capture_ui`).
