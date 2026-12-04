---
id: BUG-9382
title: Upstream fixes ported (batch 2): saves dropped right after another save, stuck in Tribe's City Hall editor (creation props of key 0), the NPC tribe controller reading past its species list (3-4 player Tribe)
status: fixed
kind: crash
stage: all
reported: 2026-12-01
source: upstream SporeCoop 0.8.2.10 (decision 9A A, owner 2026-12-01)
role: local
versions: 0.7.14.1-lineages73-dev and before
fixed_in: 0.7.14.1-lineages74-dev
branch: feat/lineages-alpha
commits: fa082199
tests: tools/qa_win (manual, 2026-12-01, Tribe, Jiff Peanutbutter, host and guest): coop.save twice in a row, coop.creationprops, coop.tribe form_species
signature:
docs: docs/re/creature.md (upstream BUG-1365 section)
related: BUG-9381 BUG-1111
switch: world.save_allowed game.creation_props_key0 tribe.form_species tribe.form_last_species tribe.form_species_fresh
---

## Report
Decision 9A A, batch 2: upstream SporeCoop fixes outside its gamefixes file.

| Upstream | What players saw | Lineages port |
|---|---|---|
| BUG-1365 (3ffe3266) | a save right after another one said "saved" and was never written (shares, autosave, `coop.save`) | world.cpp / world.h / debug.cpp as upstream (applied clean), its two symbols now "verified" |
| BUG-1328 (1b7c74b2) | a profile that once named a captain while the world's species could not be copied (BUG-1111) gets every key-less editor's name panel read-only: the end-of-Tribe City Hall editor can never be left | creation_props.cpp / .h as upstream, `creationprops::init` in coop.cpp, 6 symbols |
| BUG-1233, BUG-1238, BUG-1392 (7dcfcb0c, 48fb7f20, c1c0a136) | the NPC tribe controller reads past its species list once there are as many villages as species: caught faults every second and a host crash (upstream: a 4-player campaign); then no fifth village and a goal bar stuck at 4 of 5 | upstream's final code of the guard into our tribe.cpp (our file is not split), kept in that file; our h_Form keeps its Lineages lines (BUG-9002 guest order mode) before the guard |

## Root cause
Upstream's own analysis (their tickets): the game's Save handler 0xB29960 drops a Save message while its clock runs or
SaveGame_Allowed is 0; CaptainProps_Get returns the list written under key 0 to every editor without a creation key;
NpcTribeController_FormTribe 0xCC6440 indexes its species list with min(size, tribes - 1), one past its end.

## Fix
As in the table. Not taken: upstream's tests (coop_saved_box.py, coop_own_editors_robust.py, coop_tribe_form_species.py)
and upstream's `form_npc_tribe` test shortcut (our `coop.tribe form` already goes through the guarded hook).
New: `coop.tribe form_species` prints the guard's switches, counts and its reading of the controller.
All callers of world::save_game checked: the shares, the autosave and the Civ checkpoint try again later; the founder
messages and the evolution save show or log the reason once (a silent loss before).

## Verification
Windows QA on TITAN, 2026-12-01, host DuoQAJiffFresh (Tribe, Jiff Peanutbutter) and guest DuoQAStageGuest, -NoShare-
names: both in the Tribe world.
* BUG-1365 on: `coop.save` "saved", one second later "[not ok] the previous save is still finishing ... try again"
  (`coop.save box`: may_start=0 too_early=1), after the box closed "saved" again.
* BUG-1365 off: both answers "saved"; whether the second was written could not be told from the files (the first
  save was still writing). Upstream's proof is the handler's code (docs/re/creature.md).
* BUG-1328: `coop.creationprops`: fix=1 hooked=1, this profile has no list under key 0 (nothing to refuse).
* BUG-1233: `coop.tribe form_species`: "tribes 6, property list 10 (x2 needed 12), species list 5: in the list"
  (the game's own reading; this planet is full, so the case past the list did not come up).
* 0 faults and 0 errors in both logs.
no-fail-run: the species list and key-0 cases were not reproduced on this PC; upstream's lab tests are not ported.

## History
- 2026-12-01: opened; batch 2 ported and checked on feat/lineages-alpha.
- 2026-12-04: released in 0.7.14.1-lineages74-dev.
