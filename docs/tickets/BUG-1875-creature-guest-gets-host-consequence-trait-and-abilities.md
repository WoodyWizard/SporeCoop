---
id: BUG-1875
title: Creature, Tribe: guests still receive host consequence trait and cached consequence abilities
status: fixed
kind: bug
stage: Creature, Tribe
reported: 2026-12-17
source: Discord #general report (2026-12-17) + binary & live SPORE-lab audits
role: both
versions: 0.8.8.6
fixed_in: 0.8.8.7
branch:
commits: bd8de3df
tests: make test, own_cards, own_cards_kills, own_cards_social, own_cards_space, own_cards_shared, rivals_creature
signature:
docs:
related: BUG-1470, BUG-1857
---

## Report
A player in Discord `#general` asked after v0.8.8.6 whether guests still receiving the host's consequence trait was fixed.

## Root cause
Binary analysis of `0x00D1F400`, `0x00D386A0` (`Creature_TraitScore`), and `0x00E3F7A0` (`Timeline_GetStageBias`), confirmed by live `SPORE-lab` reproduction in Creature Stage, exposed seven causes:
1. `mods/coop/history.cpp`: Creature Stage caches the 64-bit consequence ability bitmask (`0x31` Raging Roar / `0x32` Siren Song / `0x33` Summon Flock) in `cPlayer+0x698` keys `0x05FF7927` and `0x05FF7928`. `history.cpp` only cleared the Tribal keys (`0x05FF7BAF` / `0x05FF7BB6`), never cleared the Creature keys, never called `AbilityBar_Rebuild()` (`0x00D49400`), and only invalidated when `card_diff != 0` (missing stale keys loaded from the host's `world.spo` or written before `AbilityBar_ptr` existed).
2. `mods/coop/history.cpp` (`creature_card_for`): temporarily swapped `cPlayer+0x10FC` before calling `Creature_GetConsequenceTrait` (`0x00D38780`), but `Creature_TraitScore` (`0x00D386A0`) reads the Cell disposition bias from `UITimeline+0x250` via `0x00E3F7A0`, not `cPlayer+0x10FC`, so the host's Cell trait biased every guest's Creature consequence card.
3. `mods/coop/history.cpp` (`record_of`): seeded new guests with the host's `social`/`combat` progress even in Rivals mode, contaminating guests' Creature consequence score and locking `stage_pick_locked(kCreature)`.
4. `mods/coop/creature_rivals.cpp` (`handle_host_rel_event`): guest species alliances credited `history::social_win`, whereas guest species extinctions (`ko.became_extinct`) swallowed `o_RelEvent` without crediting combat progress.
5. `mods/coop/wsync.cpp` (`s_stages`): only skipped overwriting guest cards when `history::guest_owns()` (`g_have`) was already true, allowing an early `"stages"` packet to stamp the host's cards onto the guest before the first `K_RECORD` arrived.
6. `mods/coop/history.cpp` (`on_message(K_CELL)`): ignored a guest's final Cell-stage diet report arriving right after the host left `kCell` if `x->cell_own` was already set earlier in Cell Stage.
7. `mods/coop/history.cpp` (`book_load`): unlike `book_opened()`, did not bind an empty `g_book.world` on first store open, risking dropping in-memory Cell-stage guest records when a newly started world first bound its save store.

## Fix
- `data/symbols/overrides_dc04aee5.sym`: added binary- and runtime-verified symbols `SporeCoop::Creature_TraitDenom=0x01582E38` and `SporeCoop::Timeline_DispositionClamp=0x016ACE30`.
- `mods/coop/history_logic.h` + `mods/coop/history.h` + `mods/coop/history.cpp`: added `kPropCreatureConseqLo/Hi` (`0x05FF7927`/`0x05FF7928`), `kPropTribeConseqLo/Hi` (`0x05FF7BAF`/`0x05FF7BB6`), `invalidate_consequence_ability_cache()` (clearing all 4 keys + rebuilding `AbilityBar` on `card_diff` and once per `(world_epoch, mode)` once `AbilityBar_ptr` and avatar are ready), `creature_card_from_progress()` using live `Creature_TraitDenom` & `Timeline_DispositionClamp` whenever the guest's Cell card differs from host's `cPlayer+0x10FC`, `seed_for_mode()` (zeroing `social`/`combat` in Rivals), `combat_win()`, `guest_awaits_own()`, `book_load()` empty-world bind, and `K_CELL` late-transition acceptance.
- `mods/coop/creature_rivals.cpp`: call `history::combat_win(actor, 25.0f)` on guest wild species extinction (`ko.became_extinct`).
- `mods/coop/wsync.cpp`: guard `s_stages` with `history::guest_owns() || history::guest_awaits_own()`.

## Verification
- no-fail-run: reproduced directly via live SPORE-lab Creature Stage probe on v0.8.8.6 (0c3a8150) before fix (Host Cell=CFB01B93, Guest Cell=A8EC6F99 wrote Guest cPlayer+0x10FC with card_writes=2, yet Guest coop.social bar remained missing row-4 consequence ability due to stale cPlayer+0x698 cache and creature_card_for ignored Guest Cell bias) and confirmed fixed live after bd8de3df (Host bar shows 0x31 Raging Roar, Guest bar immediately shows 0x32 Siren Song with conseq_flushes=2, end creature at 0/0 awards Guest FD159D91 Social from Guest Herbivore bias while Host gets B9DE15F2, and switching Guest Cell to 5ECE4770 Omnivore immediately rebuilds Guest bar to 0x33 Summon Flock).
- PASS `make test` (incl. `test_history` in `tests/validate_tests.cpp`), `binary_truth_check.py` (verifying `0x05FF7BAF`/`0x05FF7BB6`/`0x05FF7927`/`0x05FF7928` directly in `SporeApp.exe` `0x00D1F400`), and `SPORE-lab` `own_cards`, `own_cards_kills`, `own_cards_shared` (`out/lab/20261218-203050`), `own_cards_social`, `own_cards_space`, `rivals_creature` (`out/lab/20261218-203600`).

## History
- 2026-12-17: reported in Discord `#general`.
- 2026-12-18: reproduced live in `SPORE-lab`, fixed across `history_logic.h`, `history.h`, `history.cpp`, `creature_rivals.cpp`, `wsync.cpp`, and `overrides_dc04aee5.sym`, and verified with unit tests, binary-truth checks, and live `SPORE-lab` runs.
- 2026-12-18: released in 0.8.8.7.
