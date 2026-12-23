---
id: BUG-2018
title: UI, Network, Tests: add NAT/custom-port UX, 5-language i18n keys, dynamic vote row, Wine VPN adapters, and align Civ/Cell/Creature lab tests
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: Wave 2 UX/Discord audit & Wave 1 lab triage
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 601932b3
tests: make test, display_settings, party_space_names, party_civ_trade, civ_buy_city, puppet_tuning, party_cell_ko, cell_spawn_slots
signature:
docs:
switch: none (UI/i18n/NAT UX, adapter detection, and test-harness alignment)
related: BUG-1723, BUG-1814, BUG-1849, BUG-1853
---

## Report
Wave 2 UI/network UX audit (including Dec 21 Discord NAT/custom-port reports) and Wave 1 lab regression triage identified several UX and test-harness gaps:
1. Hosting on private RFC1918 LAN IPs gave no clear NAT/VPN hint, custom port input accepted invalid ports silently, F9 captions/tags (`128px`) and the 4-button vote row clipped in RU/HU/ES, 5 gameplay strings were missing from `i18n.h`, and `coop.cpp` did not cap `g_marks`.
2. `adapters.cpp` missed Tailscale/Radmin/Hamachi/`172.16.x.x` adapter detection heuristics under Wine/Proton.
3. Live lab regression caught four harness drifts against newer gameplay rules: `coop_party_space.py` still expected pre-`BUG-1814` spice duplication; 11 Civ `coop.civ buycity` tests lacked host-side trade/buy-meter setup required by `BUG-1723`'s authoritative `CanBuyCity` check; `own_creature.py` did not account for `BUG-1849`'s Brain-0 starter-tier guard on mid-tier fixture saves; and `coop_party_cell.py` / `coop_cell_spawn_slots.py` teleported guests before both guests finished `joins_after_load` (causing chronic flake).

## Root cause
UI layout used fixed widths for localized vote captions, `adapters.cpp` omitted common virtual-LAN ranges under Wine, and test scripts had not been updated after `BUG-1723`, `BUG-1814`, and `BUG-1849` tightened live game rules.

## Fix
- Updated `mods/coop/coop_ui.cpp` with RFC1918 NAT/VPN hosting hint, strict port validation, `cut_caption`, dynamic width sizing for the 4-button vote row, and 128 px `set_tag`; added the missing 5-language entries to `mods/coop/i18n.h` (verified 0 printf format mismatches across EN/RU/HU/ES/ZH); capped `g_marks` in `mods/coop/coop.cpp`.
- Extended `mods/coop/adapters.cpp` for Tailscale/Radmin/Hamachi/`172.16` targets under Wine/Proton.
- Added host-only `coop.civ readybuy <city>` test command (`mods/coop/civ_influence.cpp`, `mods/coop/civ_debug.cpp`) to establish a real trade route + 100% buy meter so `BUG-1723`'s `CanBuyCity` check stays 100% intact while updating the Civ test scripts (`coop_civ_buy_city.py`, `coop_party_civ_trade.py`, etc.).
- Updated `tools/tests/coop_party_space.py`, `tools/tests/own_creature.py`, `tools/tests/coop_party_cell.py`, and `tools/tests/coop_cell_spawn_slots.py`.

## Verification
- FAIL before fix: Wave 1 lab (`out/lab/20261222-093116`) failed `party_space_names`, `party_civ_trade`, `puppet_tuning`, `party_cell_ko`, and `cell_spawn_slots`.
- PASS after fix: `make test` and live lab `out/lab/20261222-105725` (`display_settings`, `party_space_names`, `puppet_tuning`, `party_cell_ko`, `cell_spawn_slots`) and `out/lab/20261222-111122` (`party_civ_trade`, `civ_buy_city`, `civ_owners_reload`, `civ_owners_session`).

## History
- 2026-12-22: filed and fixed during Wave 2 UX audit and Wave 1 lab triage.
- 2026-12-22: released in 0.8.10.
