# Known issues

Bugs found and not fixed yet that a player or a developer can meet: what happens, how to reproduce it, what
is known, each with its ticket id. An entry stays while one of its tickets is open (or `game-bug`: Spore itself
does it and the mod works around it or cannot). When its tickets are closed (fixed, wontfix, not-reproduced,
duplicate), the entry moves to [archive/known-issues-2026.md](archive/known-issues-2026.md) (the history, with
its anchors; BUG-1126 moved 237 entries there on 2026-11-15). Every open ticket: `tools/tickets.py list
--status open`.

A new entry (and every branch that stops without a fix leaves one) uses this shape, with an
anchor so other docs can link to it:

```
## <Stage>: <what the player sees> (<date>, <source: player report / test / branch>)
<a id="issue-<slug>"></a>

* What happens: ...
* Reproduce: ... (test, fixture, steps)
* Known: ... (observed vs inferred, addresses, links to docs/re anchors)
* Not checked: ...
* Next steps: ... (branch, if any)
* Ticket: BUG-NNNN (tools/tickets.py new)
```

## Space contracts: what is not done (space_contracts.cpp, 2026-10-23)

<a id="issue-space-0191"></a>

* Armada requires a host-owned colony. The jump selects a star, so a guest may still have to
  fly to the correct planet. A defended colony can beat a wave with its turrets. A native badge
  dialog must be dismissed before using F9.
* A running contract fails if a departure leaves fewer than the required ships. There is no rejoin
  grace period. Only an open offer accepts players. Check leaving during a delegated wave and
  rejoining before a new offer.
* The available contracts are Armada and Survey. Joint terraforming was never implemented.
* [Review and tests](tickets/BUG-0191-space-contracts-what-is-not-done-space-contracts.md) (2026-12-19).

<details>
<summary>Historical notes, superseded by the 2026-12-19 review</summary>

* The armada attacks a colony of the host only: its waves are the game's raids, and a raid needs a
  planet of the raided empire in the host's save; the guests' colonies (feature 1's roster,
  `space_map.h`) are not in it. The host's NPC ships are the shared ones (squadron.cpp), so with three
  or four players the host has to be one of the two ships on the colony.
* The colony's turrets fight the raid too (on the homeworld they shot down 20 plain raid ships in
  ~25 s); the armada's ships have double HP, but a well-defended colony may still win a wave nearly
  alone. A raid the pirates win fails the contract; a raid still running at a timeout goes on as an
  ordinary raid.
* "Jump there" to the armada's star lands a guest next to a planet the travel picks (an own colony
  first): the host's colony is not the guest's, so the guest may have to fly to it in the system
  view before "Land" takes it to the right planet.
* SpawnUFO pirates do not fight (docs/re/space.md 10.2): an armada anywhere else than on an own colony
  (a neutral star, a partner's colony) would need the UFO AI's target selection, not found.
* While the game's badge panel ("Reward ... 2 badge points" + OK, after a defended raid) is up, the
  co-op window's buttons (all F9 pages) get no clicks; Enter or its OK closes the panel. The panel is
  modal (only it gets the mouse): bringing the co-op window to the front every refresh did not help
  (tried 2026-10-23, lane 3) and would have covered the panel's OK button, so it was reverted.
* A partner who leaves the session fails a running contract when the crew gets smaller than two
  (no grace time for a rejoin); a rejoining player sees the current contract within 5 s and can
  accept a running one again. Not covered by the test: a partner leaving, a rejoin.
* Joint terraforming contracts (a planet to a T-score together) are not done: the fixture has no
  terraforming tools to test them with.
* The reward tool is chosen from the host's cargo (the first one of the list it lacks); a guest who
  has it already gets only the money.

</details>

* Ticket: BUG-0191.

## Space rivals mode: limits (space_rivalry.cpp, 2026-10-23)

<a id="issue-space-0192"></a>

* War damage sent by the firing game is the amount received by the damage hook. A controlled
  comparison of boosted and unboosted shots against a player ship is still missing.
* A switch back to Allies uses the host's last known guest budgets. An absent guest cannot
  report a later local change before the merge. Check the boundary with a guest in an editor.
* [Review and tests](tickets/BUG-0192-space-rivals-mode-limits-space-rivalry-cpp-2026.md) (2026-12-19).

<details>
<summary>Historical notes, superseded by the 2026-12-19 review</summary>

* PvP damage is the raw damage of the shot: the shooter's damage-boost tool does not count (the base
  TakeDamage of the shooter's game is not called for the puppet, docs/re/space.md 11.2).
* Only hits of the own ship count: NPC ships and turrets of a player's game hit an enemy puppet only
  on the host (squadron relays NPC hits on puppets to their owner), not on a guest's game.
* A player who joins for the first time while rivals mode is on keeps the money of the host's save
  it loaded (it had no budget yet); a rejoining player gets its own budget back from the host.
* A guest that is not in space when the host switches the mode gets its share or merge when it is
  back in space; the merge counts its last reported budget.
* Spice gifts, tool gifts and the jump work between rivals as before (deliberate acts); mission
  rewards are shared between allies only; raid alerts reach everybody.

</details>

* Ticket: BUG-0192.

## Space diplomacy: what is not shared or may drift (space_diplomacy.cpp)

<a id="issue-space-0194"></a>

* In Together, independently generated events can still be counted twice if both simulations
  cause the same change outside the local-only event list. Compare the host's event totals
  before and after simultaneous AI attacks.
* A newly created empire can have different political IDs on the two copies. Test an uplift
  after joining and inspect the diplomacy unknown counter. First-contact names may differ
  while local creations are being resolved.
* The automated diplomacy path calls game functions for gifts, alliance, war and peace.
  A full click-through of the native communication screen is still unverified.
* [Review and tests](tickets/BUG-0194-space-diplomacy-what-is-not-shared-or-may-drift.md) (2026-12-19).

<details>
<summary>Historical notes, superseded by the 2026-12-19 review</summary>

* **Names and species of NPC empires differ between the copies**: each copy picks them at the first
  contact (from that player's creations). The relation, contact and war/alliance state are shared
  by political id; notices name both ("Kirgle Empire (Alice: Judge Empire)"). Sharing names would
  need the species too (docs/re/space.md 12.3).
* Events the game raises on every copy by itself are not sent (personality / archetype at contact,
  the empire AI's be nice / be nasty, embassies, super power, avoided contact). Any other event
  between the player and an NPC empire is sent, also when the local AI caused it (for example an
  NPC destroying the player's buildings): if both copies' AI do the same, the host counts it twice.
  Guests converge on the host's table within 20 s; the host's own copy is the reference.
* An empire created after the join (uplift of a civilization, ...) gets a political id on each copy
  by itself (`NextPoliticalID`), the ids may differ: its events are dropped as "unknown empire"
  (`coop.space diplomacy` counter `unknown`). Not seen in tests.
* The comm screen is not driven by clicks in the test: `coop_space_diplomacy.py` calls the same
  game functions its buttons do (ApplyRelationship with the gift event, DeclareAlliance,
  DeclareWar, DeclarePeace); the money of a gift goes through the shared budget. Attacks on an
  empire's ships, missions and trade use the same hook but are not played in the test.
* Rivals mode (feature 10) turns sharing off; it is not tested here (the switch belongs to
  space_rivalry.cpp).
* 2026-11-04 (fix/w42-space-play): partners' changes arriving while a game is out of Space (an editor) are kept
  and replayed (BUG-0544, `diplomacy.keep_away`); before, the host lost them and its next table took them from
  the guest too.

</details>

* Ticket: BUG-0194.

## Space trade: open ends (space_trade.cpp, 2026-10-23)

<a id="issue-space-0196"></a>

* If the final reply is lost after delivery, the sender knows the message reached a direct peer
  but cannot reconstruct a partial refusal. Check a nearly full tool at disconnect and a sale
  that only partly fits the remaining demand. A guest-to-guest transfer also depends on the
  receiver's final reply.
* Colony demand is shared per planet during play. Restarting the owner's process still clears
  the ten-minute history. The 30-unit limit applies to Together exports, not Rivals offers.
* [Review and tests](tickets/BUG-0196-space-trade-open-ends-space-trade-cpp-2026-10-23.md) (2026-12-19).

<details>
<summary>Historical notes, superseded by the 2026-12-19 review</summary>

* **Rivals mode is tested only in a local merge**: space_rivalry.cpp (feature 10) is not in this
  branch; coop_space_trade.py passed its rivals part (offer, accept by a real click, both own
  budgets, an open offer declined when the host ends rivals mode) on a throwaway merge with
  feat/space-rivalry 2515362 (lane 10, GOG 2024, 2026-10-23). Without space_rivalry the test
  prints "rivals mode: UNTESTED".
  ~ superseded (2026-10-27): space_rivalry.cpp is on main and coop_space_trade.py runs its rivals
  part (`rivals()`), BUG-0153.
* **The guest's UI clicks do not arrive on the new space fixture (GOG 2024, lane 10)**: after the
  join the guest's game sits in a HUD-less movie state (`coop.space hp` shows `movie=1`, Enter
  does not end it), the co-op window opens with F9 but a click on "Space >" changes nothing. The
  same state makes coop_space_page / coop_space_death / coop_space_rescue fail on lane 10, also on
  the plain feat/space-map build (not caused by space_trade). coop_space_trade.py therefore lets
  the host do every real click and presses the guest's offer row through `coop.space press`.
  ~ superseded (2026-10-27): the movie state is fixed (docs/re/space.md 7.9, see "Space (GOG 2024):
  zooming in" above); the test still presses the guest's row through `coop.space press`, BUG-0153.
* **A gift or sale on its way when the own session ends comes back** (the sender cannot know
  whether the partner already got it): leaving right after "Give" can duplicate the charges.
  A partner who leaves before answering is handled (the sender gets it back).
* **Demand cap is per seller game**: the 30 units / 10 minutes of a partner colony are counted by
  the seller and forgotten on a restart; two sellers each get their own 30.
* **The F9 Space page has 9 rows for every feature together** (coop_ui.cpp kSpaceRows): the trade
  rows (gift, next tool, other partner, sale, offers) come after the features registered before
  it and can fall off the page when many features show rows at once.
  ~ superseded (2026-10-27): the page has 12 rows with paging since 0.7.0 (coop_ui.cpp
  `kSpaceRows`), BUG-0153.
* Spice values are the game's own (`spacetrading~` 0x34F1A4A x the difficulty multiplier, about
  5 600 to 24 000 per unit on normal), so one sale of 10 is worth 110 000 to 490 000 at 2x: big
  next to the fixture's $100 000. NPC stores pay similar money for the spices they want.
* 2026-11-04 (fix/w42-space-play): "a gift or sale on its way when the own session ends comes back" is fixed
  (BUG-0542, `trade.delivered`): what the partner's side acknowledged stays there. The leftover that did not fit
  is lost when its answer is lost.

</details>

* Ticket: BUG-0196.

## Space allies: what the mirror of a partner's colonies does not do (space_allies.cpp)

<a id="issue-space-0197"></a>

* A regular mirror cannot replace an unrelated local NPC empire's colony. The colony restore
  path and synchronized ownership transfers have separate rules. A mirror can temporarily
  use local designs until the partner's species and creations arrive.
* The temporary empire's cleared relationship entry and the next political ID can survive
  a save. Offline colonies can stay visible as away while their owner is absent.
* Verify a plunder raid, the host defending a guest colony and three-player departures. A
  locally mirrored raid can still use the game's own-colony wording.
* [Review and tests](tickets/BUG-0197-space-allies-what-the-mirror-of-a-partner-s-colo.md) (2026-12-19).

<details>
<summary>Historical notes, superseded by the 2026-12-19 review</summary>

* Only stars nobody owns in my galaxy are mirrored. A partner's colony in a system that is mine or
  an NPC empire's in my copy is not shown (`coop.space allies list`: "skipped ... a star system of
  another empire here"); in the usual session (the guest plays a copy of the host's save) all
  colonies both had at the join are shared and need no mirror.
* The mirror empire has my own species (citizens, buildings, portrait): the partner's species is
  not in my files when the saves differ. Its colour is the palette colour nearest to the partner's.
* A mirror colony gets the game's own record-level colony: one city on landing (10 cCityData), not
  the partner's layout, buildings or spice.
* The relationship entry of the mirror (flags cleared) stays in a save, like the game's own entries
  of destroyed empires (there is no erase). The political id counter is not given back.
* Raids: only a raid while I am on that planet (the owner elsewhere) gets a raid of my own; the
  game's alert there says "your cities". Plunder raids (0xC4956AA7) are mirrored like raids
  (untested). A raid on a guest's colony helped by the host is untested (squadron makes the host's
  NPCs authoritative on both sides there).
* A partner who leaves stays mirrored ("away") until my session ends; with two players the host
  leaving ends the session, so the frozen ally is only seen on the host (a guest left) or with 3+
  players (untested).
* Rivals mode (feature 10): a war between the players makes the mirror an enemy (relationship war
  bit, enemies vectors); not tested here (feat/space-rivalry not merged).
  ~ superseded (2026-10-27): space_rivalry.cpp is on main now; whether this path is tested was not
  re-checked, BUG-0153.
* 2026-11-04 (fix/w42-space-play): a partner's colony in a star system that is mine here (both own it since the
  join) is now a record-level colony of my empire, undone before saves (BUG-0543, `allies.own_star`). Systems of an
  NPC empire in my copy are still skipped.

</details>

* Ticket: BUG-0197.

## Space: the galactic core finale, open ends (space_finale.cpp)

<a id="issue-space-0198"></a>

* The Core tests jump near the gate. A continuous trip through Grox territory with combat
  remains unverified. A guest joining a save after the host's entry can inherit the one-time
  cinematic flag.
* In Together, a player waiting for another ship can choose Enter now. There is no timeout.
  From system view the flight may require zooming out and choosing Fly to a second time.
* [Review and tests](tickets/BUG-0198-space-the-galactic-core-finale-open-ends-space-f.md) (2026-12-19).

<details>
<summary>Historical notes, superseded by the 2026-12-19 review</summary>

* A guest joins with a copy of the host's save, so it inherits the host's core flags: after the
  host entered the core, a guest that joins later has "entered" and gets the gift, but it can no
  longer see the cinematic itself (the game opens the core once per save).
* The core waits only for partners who are in the Space stage; a partner who never comes keeps
  it closed until "Enter now" (Space page). There is no timeout.
* "Fly to <name>" from a system jumps into the partner's system, or for a partner at the gate into
  the system it came from (the core is no solar system): the player zooms out and presses "Fly to"
  again in the galaxy view. The mod does not switch a system to the galaxy view itself (16.4 of
  docs/re/space.md). The flight skips the Grox: it is offered only to a partner who is there.
* The trip through the Grox space was not played in tests (the test teleports next to the core);
  the Grox fights there are squadron.cpp's normal NPC sync.
* GOG 2024: the addresses are ported and checked statically (docs/re/space.md 16), the test ran on
  GOG 2016 only.

</details>

* Ticket: BUG-0198.

## GOG 2024 guest: the game time stays paused for seconds after its world load (2026-10-30, fix/w13-net)
<a id="issue-2024-load-pause"></a>

* What happens: after its world load in the Tribe stage the GOG 2024 guest keeps its game time
  paused (cGameTimeManager +0x48 = 3, black screen, ~23 fps) for ~7 s, up to ~20 s on a loaded lab
  PC (20261030-133141); the GOG 2016 guest runs at once. Mirrors do not walk meanwhile.
* Reproduce: `SPORE_LANE=10 python3 tools/tests/coop_sync.py tribe` prints "game time running N s
  after the start".
* Not known: what holds the pause (planet still loading?). Players see a black screen, no mirror
  error.
* Ticket: BUG-0313.

## Editor: the game runs out of address space in the skin painter (2026-11-01, player report)
<a id="issue-editor-skin-painter-oom"></a>

* What happens: the host crashed in its creature editor at RenderWare::Raster::Fill+0x7 (a null
  raster, read of 0x4) from the skin painter (Skinner::cSkinPainterPipeline::ExecutePipeline) after
  55 minutes of play: 1554 of 2047 MB of the game's address space used (493 MB free), large-address
  flag off; 12 s before, 868 MB were free (largest block 346 MB). The editor before it had taken
  ~180 MB (939 -> 763 MB free, largest block 413 -> 181 MB).
* Reproduce: not reproduced; a long session (Cell > Creature, many editors) on a 32-bit game
  without the 4GB patch.
* Known: no coop.dll frame in the chain; the mod does not hook the skin painter or the texture
  manager; the host's own creature had no partner puppet in the editor. Inferred: the game's own
  allocation of a paint raster failed (the game does not check it). The mod's warning
  (`mem: the game's address space runs low`) fires at < 300 MB free or a block < 48 MB and was not
  reached at the last minute line.
* Next steps: measure the address space the editor's paint mode takes on lane 10; tell players with
  the large-address flag off to use the 4GB patch.
* Ticket: BUG-0371
* CORRECTION (2026-11-03, fix/w40-crashes): ~ superseded: the same host crashed twice more in 15
  minutes on 0.7.3.4 with 868+ MB free; the dumps show a texture the texture manager returned without a
  raster (the driver did not make it), not an allocation of ours or of the address space
  (docs/re/graphics.md#graphics-null-raster). Guarded (game.null_raster_fill, BUG-0454): the fill is
  skipped; why the driver refuses that texture is still not known.

## Creature: the partner's creature slides in its standing pose for a whole walk (2026-11-01, fix/w34-walk-stable)
<a id="issue-puppet-no-walk-anim"></a>

* What happens: on the host, the guest's creature moves on its path but keeps its standing animation (02481DE5,
  walk gait 0) for a whole 25-40 s walk.
* Reproduce: about 1 run in 10 of the cold tests puppet_walk / puppet_slope / puppet_under (host watches guest).
* Resolved (2026-11-04, fix/w41-puppet-look): in all three recorded runs the observer's camera was far away (a 30 m
  walk spanned 20-30 pixels, ~1 px/m; 25-90 px/m in the passing runs): its game animates a creature that far without a
  walk gait, its NPC proxies alike. A test artifact of a cold start, not the driving (inferred: the camera's state at
  that moment was not read). puppet_walk now judges the gait near the camera only (`coop.track` column ppm).
* Ticket: BUG-0436

## Civ: a credit can supersede an adopted wallet waiting for editor exit (2026-12-27, review/main-99cfca9b)
<a id="issue-civ-editor-credit-after-adoption"></a>

* What happens: An active guest can lose the adopted balance when the host credits the guest during an editor visit.
* Reproduce: Adopt 23500 over 2500 in Together with own money enabled. While the guest is editing, deliver K_SET sequence 2 and K_ADD sequence 3 for 100. The extracted handlers and real ledger produced 2600 instead of 23600 after return, report, save and reload. The same result occurred when the credit arrived before the first return tick. Controls without a credit retained 23500 and rejected the old sequence 1 report.
* Known: The deferred K_SET is skipped if K_ADD advances g_applied before tick (civ_wallet.cpp:722-753,831-845).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Preserve the authoritative pending base and apply later credits to that base in order.
* Ticket: BUG-2120

## Space Rivals: a loading status can let a budget response reach the wrong save (2026-12-27, review/main-99cfca9b)
<a id="issue-space-budget-host-load-window"></a>

* What happens: A guest in a known different Space save can apply co-op money if the last advertised host mode is Load and the host resumes Space before its next state transmission.
* Reproduce: Use distinct save IDs, unknown guest budget and a host state reporting Load. Resume Space before processing the guest request. Deliver the answer before a fresh host mode reaches the guest. With simulated delivery at 16 and 32 ms the extracted handlers changed 100000 to 58234. At 60 ms the new state had arrived and the guest kept 100000. No write to a game save was tested.
* Known: The guest guard treats Load as no mismatch (host_world.h:84).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Keep money writes suspended when a confirmed mismatch is followed by a transitional or unknown mode.
* Ticket: BUG-2121

## Rejoin: a temporary read failure at first join replaces the remembered identity (2026-12-27, review/main-99cfca9b)
<a id="issue-rejoin-read-failure-at-join"></a>

* What happens: The previous identity of one remembered host can be replaced after a transient read failure at join time.
* Reproduce: Remember two hosts, restart with an empty slot, fail the first ReadFile at join for a canonical address, then allow normal exit. In an isolated Win32 simulation the first identity differed both on join and after exit. Both the no-error control and failure only at exit preserved the original.
* Known: The lookup path in rejoin.cpp:168-175 returns the same absence result for unreadable and missing data.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Propagate the read result to the caller.
* Ticket: BUG-2122

## Space: the layout cache stops tracking new colonies after 200 distinct planets (2026-12-27, review/main-99cfca9b)
<a id="issue-space-city-cache-stale-cap"></a>

* What happens: Colonies above the first 200 can be saved without cities.
* Reproduce: Pass layouts through the real admission condition before running the save callback. The isolated probe persisted 200 layouts for 201 and 249 planets, and 200 for 200. Replace the full roster with a new planet in the same epoch. One colony ID and zero layouts were saved. Calling the packing helper alone bypasses this condition.
* Known: The receiving path limits the per-player map to 200 entries in space_map.cpp:535,2282.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Align the number of active layouts with the supported roster.
* Ticket: BUG-2123

## Space: a repeated restore reply can complete the next batch early (2026-12-27, review/main-99cfca9b)
<a id="issue-space-restore-duplicate-reply"></a>

* What happens: The host can save a partial roster as complete while the guest is still restoring the last colony.
* Reproduce: Restore 201 planets in FIFO order. Finish the first batch at 9.95 s and let the host retry it at 10.01 s before receiving the first reply. Deliver both replies and make planet 201 wait. At the next roster and save the extracted handlers persisted 200 IDs. Without the retry they kept 201. After the wait ended both controls converged to 201.
* Known: KeptDone has no batch identifier.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Correlate completion with the current transfer and batch.
* Ticket: BUG-2124

## Space: multi-tick restore forgets earlier successes and failures (2026-12-27, review/main-99cfca9b)
<a id="issue-space-restore-wait-history"></a>

* What happens: A restore split by a temporary wait can omit earlier failures from its final reply.
* Reproduce: In a 200-item first batch let planet 20 fail and 10 wait, then complete 10. The isolated guest reply reported zero failures. With one temporary wait followed by success only one of 200 IDs remained tracked. Replaying the first batch of a 201-planet restore produced 401 colony calls versus 201 for the split pass without replay.
* Known: The restore task recreates the failed list on every invocation and clears g_restored_in_epoch until completion (space_map.cpp:1106-1109).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Keep per-batch failures and completed planets across passes.
* Ticket: BUG-2125

## Space: an older guest acknowledges a second colony batch without applying it (2026-12-27, review/main-99cfca9b)
<a id="issue-space-older-guest-restore-tail"></a>

* What happens: The host in 0.8.14 can accept a shorter restored roster as complete from a 0.8.13 guest.
* Reproduce: Pair the current host handlers with the guest K_KEPT branch from 8383ab8c and the unchanged codec. For 249 IDs the simulated guest and subsequent host roster retained 200 with completion reported. Two current handlers retained 249. The 200-ID controls both passed. A separate simulation with current Session objects advertising the two versions accepted the join. No mixed live binaries were launched.
* Known: The two versions have matching family revisions.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Advertise a multi-batch capability and avoid replacing a longer stored roster when a peer lacks it.
* Ticket: BUG-2126

## Space: a quick slot change can carry the old roster into the new store (2026-12-27, review/main-99cfca9b)
<a id="issue-space-quick-same-name-slot"></a>

* What happens: A rapid switch between two slots with the same planet name and same player can replace the second stored colony list with the first.
* Reproduce: Model two parsed stores with matching planet names and one shared player. Change the anchor and slot 0.2 seconds after the previous poll without an observed menu. After the later poll and save, slot two changed from planet ID 222 to 111. With a 1.2 second interval it retained 222. The slot switch timing is synthetic and its reachability in gameplay is not established.
* Known: The one-second path poll in store.cpp:308-310 can leave the previous slot open across an anchor change.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Validate the current full slot key before hydration on a world change.
* Ticket: BUG-2127

## Space: the first spice pickup after a reload can be lost on an unchanged snapshot (2026-12-27, review/main-99cfca9b)
<a id="issue-space-unchanged-reload-spice"></a>

* What happens: A pickup can be undone when the first host update in a new world epoch looks identical to the previous one.
* Reproduce: Load again after one second with three cities and 12 spice in the first. In the handler simulation, collecting 10 before the first full update emitted no K_SPICE_TAKEN and the next snapshot left 12 on both sides. Changing a neighboring city on load induced a snapshot and both sides ended at 2.
* Known: The host restarts scanning but retains g_sent and g_last_send across epochs at space_planets.cpp:165-194.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Force a fresh snapshot on a confirmed new epoch or new guest and reconcile collections while the baseline is pending.
* Ticket: BUG-2128

## Cell: continuous snapshots can stall chat and reliable game updates (2026-12-27, review/main-99cfca9b)
<a id="issue-cell-reliable-queue-no-progress"></a>

* What happens: At low frame rates in a dense scene the reliable queue can stop making progress while positions and cell snapshots continue.
* Reproduce: Use two Session objects with LinkPace, 125 ms frames, a 300-byte chat message accepted by typed_text, another short message and simulated Cell payloads. With 900 cells per round and zero loss, 5200 chunks and 80 poses arrived in 10 s but neither chat nor any of five reliable food messages arrived. All seven arrived after snapshots stopped. With 250 cells, 240 bytes or 66 ms frames all arrived during the run.
* Known: At RTT above 40 ms the regular send budget in net/session.cpp:1386-1389 is 42 packets.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Guarantee progress of the oldest eligible reliable message within the frame budget.
* Ticket: BUG-2129

## Net: first player pose can be sent ahead of the welcome message (2026-12-27, review/main-99cfca9b)
<a id="issue-net-welcome-first-pose"></a>

* What happens: A guest can miss the first pose when the host accepts a join on a position update frame.
* Reproduce: Simulate two sessions without loss. Process HELLO and queue a position in the same host frame, then wait three 16 ms frames. One connection event but zero poses arrived. The old ordering produced one pose by 48 ms, as did the control where the guest had already joined.
* Known: The frame now queues the unreliable position before flushing (coop.cpp:1401-1426).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Send the welcome before the first pose for a newly accepted peer or explicitly schedule a fresh pose after acceptance.
* Ticket: BUG-2130

## Build: installer can stay stale after an included updater header changes (2026-12-27, review/main-99cfca9b)
<a id="issue-build-installer-header-deps"></a>

* What happens: After a header edit both test binaries rebuild correctly but the installer can stay up to date with older code.
* Reproduce: In a disposable 99cfca9b archive build the installer and both test targets. Plant compile errors in host_world.h and winupdate.h. Both test targets fail on the planted errors while make build/SporeCoopSetup.exe says it is up to date. Touching installer/install.cpp exposes the Windows header error during installer compilation.
* Known: The installer rule in Makefile:100 depends on a manual subset of headers.
* Not checked: Other toolchains.
* Next steps: Give the installer its own object and dependency files and preserve its version flags.
* Ticket: BUG-2131
