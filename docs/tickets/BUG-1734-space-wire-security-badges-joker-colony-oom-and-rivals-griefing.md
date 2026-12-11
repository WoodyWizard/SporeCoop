---
id: BUG-1734
title: "Space Wire Security: K_BADGE_PROGRESS Joker contagion & double-count, unbounded g_city_asm OOM, WC_COLONY_OP/TFX_ABDUCT/K_ENTITY_RENAME Rivals guards, decoder bounds"
status: fixed
kind: bug
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-1668, BUG-1669, BUG-1672, BUG-1702
---

## Report
Five verified Space wire-security, griefing, memory-DoS, and validation bugs:
1. **[HIGH - `K_BADGE_PROGRESS` JOKER CONTAGION, `mEventCounts` CORRUPTION & 2x-4x DOUBLE-COUNT] `mods/coop/space_badges.cpp:153-164, 376-386` (`SP-A03`):** Broadcasts and accepts any 32-bit `event_id != 0xC`, including `0x1D` (Joker cheat lock, permanently disabling badges on every partner's save) and arbitrary keys inserted into `cBadgeManager::mEventCounts`. Also re-broadcasts local badge progress triggered as a side effect of applying synced missions/trade/stars/terraforming/colonies, amplifying progress `N`x in co-op.
2. **[HIGH - UNBOUNDED `g_city_asm`/`g_cities`/`g_partner_cities` OOM & DUPLICATE-OFFSET CORRUPTION] `mods/coop/space_map.cpp:561-580, 1993-2026` (`SP-A12`):** `g_city_asm` has zero map-size cap or TTL (60 KB allocated per distinct `planet` packet -> rapid 32-bit OOM), `g_cities`/`g_partner_cities` lack per-player planet caps, and `a.got += m.bytes.size()` does not deduplicate duplicate/overlapping chunk offsets (causing premature half-zeroed assembly).
3. **[HIGH - `WC_COLONY_OP` REMOTE COLONY DEMOLISH/SELL IN SPACE RIVALS] `mods/coop/spacecoop.cpp:4239-4287` (`SP-A18`, `C6-2`):** Checks `is_protected_homeworld_planet(pid)` only for `kColonyOpDemolish` (not `kColonyOpSell` / `kColonyOpDestroyHall`), and never checks `!space_rivals_active()` or target ownership, letting any rival remotely destroy a victim's colony cities, halls, and turrets (including on protected homeworlds).
4. **[HIGH - `TFX_ABDUCT` & `K_ENTITY_RENAME` MISSING RIVALS/HOMEWORLD/OWNERSHIP GUARDS] `mods/coop/spacecoop.cpp:4370-4385, 4456-4475` (`C6-2`):** `TFX_ABDUCT` destroys any abductable object on receiver's active planet with zero protected-homeworld or Rivals-war check; `K_ENTITY_RENAME` lets any rival peer rename Host's homeworld or any star/planet in Space Rivals.
5. **[MEDIUM - HOSTILE WIRE VALIDATION GAPS (`BUG-1702` SIBLINGS)] `mods/coop/spacecoop.cpp:3650-3664`, `mods/coop/wire/space_core.h:147-173`, `mods/coop/wire/space_diplomacy.h:14-108`, `mods/coop/space_diplomacy.cpp:1234-1259, 1330-1332`, `mods/coop/space_finale.cpp:638-651`, `mods/coop/space_trade.cpp:492-517` (`SP-A20`):** Unvalidated `K_COLOUR` (`ramp`, `a`, `b`), missing `finite_transform` in `K_SCULPT`, unclamped `TrSetProgress` `prog` (`[0,1]`), unchecked `std::isfinite` on diplomacy `Event::scale`/`SnapRec` floats and `space_finale` `State::dist`/`zone`, unbounded `g_snap_in`, `g_peer[from]` inserted before `msg.read(r)` succeeds, and `space_trade::add_charges` missing `gift_denied(key.v[0])` / `0x20` flag check on `AddItemByKey` receive.

## Root cause
New v0.8.7 Space features trusted peer-supplied IDs/opcodes without Rivals isolation, event whitelists, chunk-bitmask/map bounds, or receiver-side validation.

## Fix
- Whitelist valid non-cheat, non-duplicated badge `event_id`s on both send and receive (excluding `0x1D`, `0xC`, and synced side-effect events) and expose `spaceext::applying_remote_action()`.
- Cap `g_city_asm` (64 entries + TTL), cap `g_cities`/`g_partner_cities` (`kMaxKept` per player), and track received chunks with a 128-bit mask instead of `a.got += bytes.size()`.
- Gate `WC_COLONY_OP` on `!space_rivals_active()`, target ownership (`player_pol()`), and `!is_protected_homeworld_planet(pid)`; gate `TFX_ABDUCT` on `!is_protected_homeworld_planet(pid)` + Rivals war/ally rules; gate `K_ENTITY_RENAME` in Space Rivals to stars/planets owned by `origin`'s mirror empire.
- Add all bounds/finite/cap/`gift_denied` checks across `K_COLOUR`, `K_SCULPT`, `wire/space_diplomacy.h`, `space_diplomacy.cpp`, `space_finale.cpp`, and `space_trade.cpp`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Extend `tests/fuzz_decoders.cpp` and `tests/space_tests.cpp` for badge whitelist, chunk dedup/caps, Rivals isolation, and decoder bounds; run `unit-fuzz`, `test-asan`, `test-tsan`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
