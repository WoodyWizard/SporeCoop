---
id: BUG-1651
title: "Creature: Host entering Creature Editor breaks Guest-to-Guest Revive, Rivals PvP, Draft picks/start, Influence, own_progress, and carry relay"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of revive.cpp, creature_rivals.cpp, npc.cpp, own_progress.cpp, player_rules.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 385318f7, 9331a44f, 83de8e81, f9f4b22c
tests: creature, dna_own, rivals_creature, tests/creature_rivals_tests.cpp, tests/revive_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1630, BUG-1632
---

## Report
Whenever Host opens the Creature Editor in a 3+ player session, nearly all Guest 1 <-> Guest 2 and Guest Rivals systems break:
1. **Creature Together Revive (`MSG_RESCUE`):** Guest 2 enters downed state (immobilized at 1 HP) because Guest 1 is in-world, but Host drops `K_DOWN`, broadcasts empty `K_LINES`, and stops running `host_tick()` proximity checks; Guest 1 cannot see or revive Guest 2 for 65 s.
2. **Creature Rivals War PvP:** Guest 1 and Guest 2 at War deal 0 PvP damage to each other (or with `all.friendly_fire` ON, allied guests can hurt each other).
3. **Creature Rivals Winner Draft pick permanently lost:** `rivals::current_stage()` stays `Stage::Creature`, so `g_state.draft.pick()` consumes the Guest's pick and pays the winner, then `creature_rivals::on_draft_pick()` returns early without sending `kSkDraftApply` (Guest loses the pick and unlocks no part).
4. **Creature Rivals Catch-up Draft permanently skipped:** If the catch-up timer expires while Host is in the editor, `on_stage_race_end()` returns early and skips the Draft.
5. **Buy Influence, NPC Influence, `own_progress` DNA, and rock/stick carry relay:** Buy Influence and Turn Against/Protect/Smooth Over fail; `own_progress` drops Guest `kReport` and answers `kAsk` with `has = 0` (resetting Guest DNA to Host's save); Guest rock/stick carry (`K_HOLD`/`K_DROP`/`K_PUT`) is dropped instead of relayed to Guest 2.

## Root cause
- `mods/coop/revive.cpp:585-623, 721-723`: Host `is_host() && in_editor()` clears `K_LINES`, skips `host_tick()`, and drops `K_DOWN`.
- `mods/coop/creature_rivals.cpp:218-222`: `creature_rivals::active()` requires `game::in_creature_stage()` on Host (unlike `cellsync::rivals_active()` which checks `rivals::active_in_mode(modes::kCell)`), breaking `npc.cpp:4211` (`pvp_allowed`), `creature_rivals.cpp:1796, 2264, 2312, 2337, 2375`, and `own_progress.cpp:781, 802`.
- `mods/coop/player_rules.cpp:797`: `carry_rx()` checks `!game::in_creature_stage()` before Host's relay to other Guests at lines 799-802.

## Fix
- Kept `revive::tick()` (`host_tick()` with `avatar = nullptr`) and `K_DOWN` active while Host is in Creature Editor in `mods/coop/revive.cpp` (guarding `charge()` from touching Host's editor DNA budget), and relayed Guest carry messages (`carry_rx()`) while Host is in Editor in `mods/coop/player_rules.cpp` (`385318f7`).
- Kept `creature_rivals::active()` true on Host during Creature Editor in `mods/coop/creature_rivals.cpp` (`87a24c3f`) so Guest-vs-Guest PvP, Draft picks/start, Buy Influence (blocking Host spending editor DNA), and NPC Influence stay live while `tick()` skips world-object work.
- Allowed `own_progress.cpp` `kAsk` / `kReport` for Cell & Creature Rivals while Host is in Editor (`83de8e81`).
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `dna_own`, `rivals_creature`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (dna_own, rivals_creature).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Creature audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
