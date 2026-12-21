---
id: BUG-1648
title: "Space: Host-only star species, initial eco, tutorial sync, offline mirrors, Rivals live terraforming, and trade hop-1 ACK"
status: fixed
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of spacecoop.cpp, space_planets.cpp, space_eco.cpp, space_allies.cpp, space_trade.cpp, space_diplomacy.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d901576e, 476ccb62, b2d3e9d0
tests: space_coop, space_starter_tools, space_play, tests/space_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1559, BUG-1570, BUG-1626, BUG-1638
---

## Report
Several Space Stage synchronization paths work Host -> Guest only or rely on Host-only connections, causing Guest 1 <-> Guest 2 desyncs or edge-case loss:
1. **Unvisited star alien species (`K_STAR_SPECIES`) & initial planet ecosystem (`entry_sync_tick`):** When Guest 1 and Guest 2 visit a tech 2..5 star or planet that Host has not visited, neither syncs species or initial flora/fauna, so Guest 1 and Guest 2 see different NPC species and ecosystems from their local Sporepedias.
2. **Space tutorial / Interstellar Drive / starter tools sync (`tut_sync_tick`):** Syncs only Host -> Guests; if a Guest completes Flight School / unlocks Interstellar Drive first, Host and Guest 2 do not receive it.
3. **Offline/restoring kept colony mirroring (`g_keep_mirror_fix`):** Runs only on Host (`space_allies.cpp:1723`), so Guest 2 does not see offline/restoring Guest 1 colonies across a reload until Guest 1 finishes restoring.
4. **`space_trade.cpp` hop-1 delivery ACK:** `conn_for(to)` (`space_trade.cpp:627-632`) returns Host's connection for Guest 1 -> Guest 2 gifts/sales (`K_TOOL` / `K_SELL`), marking `o.delivered = true` on Host's ACK before Host forwards hop 2 to Guest 2. A disconnect in that window withholds Guest 1's refund or credits an undelivered sale.
5. **Space Rivals live terraforming (`K_TERRA`):** `partners_here(true)` (`spacecoop.cpp:247, 2394`) excludes Neutral/War rivals on the same planet, suppressing live terraforming animations.
6. **Hardcoded tribute return address (`space_diplomacy.cpp:87, 487-495`):** `kTributePayRet = 0x0102EFCDu` is hardcoded for GOG 2024 instead of symbolized per build.

## Root cause
- `mods/coop/net/space_kinds.def:87` (`KIND(83, planets, STAR_SPECIES, Host)`), `spacecoop.cpp:1058, 1169, 2238, 3045`, `space_planets.cpp:592`, `space_eco.cpp:931`, `space_allies.cpp:1723`, `space_trade.cpp:631, 1843, 1908`, `spacecoop.cpp:247`, `space_diplomacy.cpp:87`.

## Fix
- Opened `K_STAR_SPECIES` (`83`) to `Any` (`mods/coop/net/space_kinds.def`, `spacecoop.cpp`, `space_planets.cpp`) and enabled initial Guest planet ecosystem broadcast in `entry_sync_tick()` (`mods/coop/space_eco.cpp`) when visiting unvisited stars/planets.
- Made `tut_sync_tick()` and `K_MISSION` tutorial handling bidirectional in Space Together (`mods/coop/spacecoop.cpp`, guest echo mask fixed in `b2d3e9d0`), and added `K_KEPT_MIRRORS` (`63`) broadcast in `mods/coop/space_allies.cpp` so Guests mirror offline/restoring guest colonies too.
- Restricted reliable transport ACK (`o.delivered`) in `mods/coop/space_trade.cpp` (`send_out()`, `tick_pending()`) to direct 1-hop links (`direct_hop`), allowed Neutral/War rivals on the same planet in `terra_tick()` (`mods/coop/spacecoop.cpp`), and replaced hardcoded `kTributePayRet` with symbol `SporeCoop::cEmpire_ClearTributeDemand_PayRet` (`0x0102EFCD`) in `mods/coop/space_diplomacy.cpp` and `data/symbols/overrides_dc04aee5.sym`.
- Verification scope: `tests/validate_tests.cpp` manifest update (`d901576e`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`, `space_play`; `145728` `space_starter_tools`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop, space_play), out/lab/20261209-145728 (space_starter_tools).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Space audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
