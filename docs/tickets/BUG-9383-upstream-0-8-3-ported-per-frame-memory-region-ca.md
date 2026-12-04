---
id: BUG-9383
title: Upstream 0.8.3 ported: per-frame memory region cache for readable() (native Windows stutter, upstream BUG-0791) and the City Planner guest crash in AdvancedItemViewer (upstream BUG-1622)
status: fixed
kind: bug
stage: all
reported: 2026-12-03
source: upstream SporeCoop 0.8.3 (2026-12-02; decision 9A A, owner 2026-12-03: check Woody's releases again)
role: local
versions: 0.7.14.1-lineages73-dev and before
fixed_in: 0.7.14.1-lineages74-dev
branch: feat/lineages-alpha
commits: 95e4109f
tests: tests/readable_cache_tests.cpp (upstream, built with llvm-mingw and run on TITAN: ALL OK); tools/qa_win (manual, 2026-12-03, Creature, host and guest): coop.perf readable with core.readable_cache on / off
signature:
docs:
related: BUG-0791 BUG-9257 BUG-9381
switch: core.readable_cache game.item_viewer_null_model
---

## Report
Owner 2026-12-03: "Check the woody releases again in case of new releases." Upstream released 0.8.3 on 2026-12-02 (9
commits after 0.8.2.10). Taken:

* Upstream BUG-0791 (reopened from native Windows player logs): skg::readable() makes a VirtualQuery system call on
  every check. Upstream measured about 93 us a call on those players' PCs: about 16 ms a frame in Creature, plus
  hitches from the parts census.
* Upstream BUG-1622 (a Discord report): a guest opening the Civ City Planner crashed in
  Palettes::AdvancedItemViewer (0x005F5A6D) when the game made no preview model for a tile's design (a host design
  or a key this game lacks).

Not taken: upstream BUG-1623 (its Rivals mode's war and influence controls; Lineages has no Rivals mode) and its F9
window polish (our co-op window differs); its AI playtest and log audit tools.

## Fix
* core.readable_cache: sdk/include/readable_cache.hpp as upstream, its change to sdk/include/sporekit_game.hpp merged
  into ours (upstream's call_probe, which we never took, stays out). A ReadRegionScope covers on_frame; the cache is
  dropped on DestroyInstance and the galaxy menu's SimReset (gamefixes.cpp, replayed) and on a mode change (coop.cpp).
  `coop.perf readable` also prints hits.
* Not taken from that commit: its parts.cpp census change. Our BUG-9257 (parts.census_cache, one census a poll) already
  does the same.
* game.item_viewer_null_model: upstream's gamefixes guard, replayed onto ours (no conflict), and
  creations::local_preview_instance (a guest's own key of a host design or species), without upstream's third step
  (its species-line packages). Not taken: upstream's remapping of host keys in the City Planner's tiles and buildings
  (civ.cpp, civ_editors.cpp, civ_host.cpp; our Civ code differs there). Without it the crash is guarded; a tile may
  show no preview instead of the host's design.

## Verification
* tests/readable_cache_tests.cpp (guard pages, freed memory, protection changes, spans over regions): ALL OK on
  TITAN (i686, llvm-mingw).
* Windows QA on TITAN 2026-12-03: two QA games in one Creature world (-NoShare- names), `coop.perf readable` over
  30 s each:

| Game | Cache on: queries a frame | Cache off | Answered from the cache |
|---|---|---|---|
| host | 166 | 641 | about 480 a frame |
| guest | 94 | 663 | about 560 a frame |

  On TITAN one query costs 0.6 us, so the frame rate did not change here (10 FPS cap). Upstream's players measured
  93 us a query: there the saving is tens of milliseconds a frame.
* The City Planner guard: installed in both games ("AdvancedItemViewer null CreateModel guard on"); the crash was not
  reproduced here.
* 0 faults and 0 errors in both logs.
no-fail-run: the stutter needs a PC with slow VirtualQuery and the crash needs a missing preview model; neither was reproduced on TITAN.

## History
- 2026-12-03: opened; ported and checked on feat/lineages-alpha.
- 2026-12-04: released in 0.7.14.1-lineages74-dev.
