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

## Space: splitting one star between restore batches can drop both colonies (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2132"></a>

Two colonies on the same star can block each other during restoration if one is the last planet of a batch and the other is the first of the next. In the model the saved list and layouts shrank from 201 to 199.

Start with 201 IDs and layouts. See [BUG-2132](tickets/BUG-2132-space-splitting-one-star-between-restore-batches.md) for the isolated reproduction and controls.


## Space: a late restore reply leaves subsequent colony progress blocked (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2133"></a>

The guest can finish restoring a planet after the host stops retrying. The host then preserves the old list but refuses later valid progress from this guest within the same restore scope.

Start one tagged restore and make the current planet wait. See [BUG-2133](tickets/BUG-2133-space-a-late-restore-reply-leaves-subsequent-col.md) for the isolated reproduction and controls.


## Civ: wallet records can cross slots when a save opens the next store before the wallet tick (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2134"></a>

If saving is the first operation to open slot B before the Civ wallet tick, a balance from slot A can be collected into B for the same guest. This is a conditional ordering risk.

Use two stores with the same planet name and guest key, balances 11100 and 22200. See [BUG-2134](tickets/BUG-2134-civ-wallet-records-can-cross-slots-when-a-save-o.md) for the isolated reproduction and controls.


## Rejoin: a first session can lose its progress link on a recovery slot or exit read failure (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2135"></a>

In a first session without a persistent entry yet, one failed recovery-slot read after a crash or one failed kept-file read during exit can break the link to the original host-side progress on restart.

Use the current SessionState and a fake I/O adapter. See [BUG-2135](tickets/BUG-2135-rejoin-a-first-session-can-lose-its-progress-lin.md) for the isolated reproduction and controls.


## Space: partner ship flags may apply twice or stay stale after a replacement (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2136"></a>

A single partner ship flag update can be applied twice. When a replacement ship reuses the same address or a queued task is cancelled, the applied-state cache can disagree with the actual ship.

With extracted event and frame paths, the current epoch queue and a simulated ship, a single bit change scheduled two setter calls. See [BUG-2136](tickets/BUG-2136-space-partner-ship-flags-may-apply-twice-or-stay.md) for the isolated reproduction and controls.


## Fields: the host retains expired values for departed world objects (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2137"></a>

During a long session with object churn, the host retains obsolete field snapshots per guest until a world or player reset. This increases memory use with the number of past object identities.

In an extracted host_tick with the production codec, simulate 56 world objects with changing high serial bits every 0.5 seconds for 600 passes and three guests. See [BUG-2137](tickets/BUG-2137-fields-the-host-retains-expired-values-for-depar.md) for the isolated reproduction and controls.

## Release documentation still identifies 0.8.14 as current after 0.8.15 (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2138"></a>

On the 0.8.15 tree check the README update recommendation and the Current release line. Both still name 0.8.14.
See [BUG-2138](tickets/BUG-2138-release-documentation-still-identifies-0-8-14-as.md) for evidence and controls.

## Lab suite omits the wallet adoption and first spice pickup regression cases (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2139"></a>

Check the lab registry for the explicit cases adopt_editor and reload_pickup. Both standalone code paths exist
but are absent from the registered commands.
See [BUG-2139](tickets/BUG-2139-lab-suite-omits-the-wallet-adoption-and-first-sp.md) for evidence and controls.

## Store adoption reports success or consumes the source when persistence fails (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2140"></a>

Move an offline player's records to a longer name when the original file is just below the size limit. Compare
the command result with the reloaded file and retry the same operation. The isolated model leaves the new owner
in memory and the original owner on disk.
See [BUG-2140](tickets/BUG-2140-store-adoption-reports-success-or-consumes-the-s.md) for evidence and controls.

## Space: a spice pickup can erase production in an untouched city (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2141"></a>

In a two-city shared colony, collect spice in the first city and let the second produce more before the host receives the report. A tagged zero deduction in the second city can overwrite its fresh production. See [BUG-2141](tickets/BUG-2141-space-collecting-spice-in-one-city-can-erase-fre.md) for the native model and controls.

## Creature: a deferred Together nest migration can use the next occupant of a guest slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2142"></a>

In Creature Together, let a guest request a migration before the host streams in the nest. Have that guest leave and another take the same slot near the nest before it loads. The host can validate the old request with the replacement's position and forward the move to everyone except the replacement.

An isolated check recorded a host join and a relay to the observer. An empty slot or a distant replacement produced neither. See [BUG-2142](tickets/BUG-2142-creature-a-deferred-together-nest-migration-can.md) for the setup and controls.

## Space: an old shared colony edit can overwrite the current one for a joining guest (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2143"></a>

Have a guest edit a shared city, then edit it again on the host and let a second guest join. The old partner layout can arrive after the current host layout and replace it on the joining side. See [BUG-2143](tickets/BUG-2143-space-a-joining-guest-can-replay-an-older-shared.md) for the native reproduction, a queued-send variant and controls.

## Autosave announces completion before the queued save has been confirmed (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2144"></a>

Queue an autosave and delay or omit its completion. In the isolated check both participants received a
completion notice even in the case eventually counted as lost.
See [BUG-2144](tickets/BUG-2144-autosave-announces-completion-before-the-queued.md) for evidence and controls.

## F9 shows the previous save time after the host switches to another slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2145"></a>

Save slot A, open B without restarting the process and check the host's F9 save age before saving B. The
formatter still reports A's recent save in the isolated check.
See [BUG-2145](tickets/BUG-2145-f9-shows-the-previous-save-time-after-the-host-s.md) for evidence and controls.

## Civ newcomer funding can create money after a planner purchase (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2146"></a>

In Together with individual wallets, have one guest spend 500 out of 600 on a turret and let another player join before the next balance report. With 600 held by the host, the isolated wallet model ends with 800 across all three wallets instead of 700. Joining after the report preserves 700.

See [BUG-2146](tickets/BUG-2146-civ-newcomer-funding-creates-money-after-unrepor.md) for the timing, controls and remaining live check.

## Cell: a world reload reuses guest meal IDs and silently drops fresh food or editor spends (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2147"></a>

With shared Cell progress, record several guest meals and an editor spend. Have the host save and share the same world again without disconnecting. After the guest loads, new food and spends can be ignored until the guest passes its old meal number.

An isolated check at acknowledgement 3 lost the next three actions. Reloading both sides still lost the editor spend. See [BUG-2147](tickets/BUG-2147-cell-a-world-reload-reuses-guest-meal-ids-and-si.md) for the controls and proposed live check.

## Civ planner updates can replay out of order after closing the planner (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2148"></a>

In a shared capital, keep the host planner open while a guest rotates one house. Deliver the guest's next rotation on the first frame the host detects its planner is closed. In the isolated check the host applied the older rotation last. Delivery one frame earlier or later preserved the correct order.

See [BUG-2148](tickets/BUG-2148-civ-planner-updates-can-replay-in-reverse-order.md) for the reproduction and controls.

## Undoing the first act deletion puts new guest markers in the restored act (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2149"></a>

Delete the first act, place a new marker alongside an existing one in the now-first act as guest, then undo the
deletion as leader. Their act bindings split in the published draft.
See [BUG-2149](tickets/BUG-2149-undoing-the-first-act-deletion-puts-new-guest-ma.md) for evidence and controls.

## Console adoption can write the previous slot before the next store tick (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2150"></a>

With a previous store still open, dispatch adoption before the frame that updates the store to a new or
unresolved slot. The legacy transfer can change the previous slot, and an asynchronous transfer can be dropped
after success.
See [BUG-2150](tickets/BUG-2150-console-adoption-can-write-the-previous-slot-bef.md) for evidence and controls.

## A delayed player pose can attach to the replacement before its first fresh pose (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2151"></a>

In a three-player session, delay one departing guest's last position until after another guest takes its slot but before the replacement moves. The observer can keep the old position when the departing clock was ahead. See [BUG-2151](tickets/BUG-2151-a-delayed-player-pose-can-attach-to-the-replacem.md) for the controls and limits.

## Tribe Rivals credits the host for guest conquests after a session restart (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2152"></a>

Rehost a planet with five NPC villages, one conquered by the host and two by a guest. In the isolated check the new host scan counted all three for the host and selected a winner, even though the guest assignment survived. See [BUG-2152](tickets/BUG-2152-tribe-rivals-credits-the-host-for-guest-conquest.md) for the reproduction and controls.

## A temporary settings read failure can replace a saved world preset with defaults (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2153"></a>

Open a saved world with all.max_players=2 and all.late_join=0. Simulate one failed or interrupted settings read
followed by a successful replacement. Reopening the file shows 4 and 1.
See [BUG-2153](tickets/BUG-2153-a-temporary-settings-read-failure-can-replace-a.md) for evidence and controls.

## A departed Adventure captain can revive the leader through a lingering puppet (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2154"></a>

Down the leader with one teammate nearby and another far away. Let the nearby teammate leave the adventure
without disconnecting. A lingering puppet can revive the leader for free after the departure is processed.
See [BUG-2154](tickets/BUG-2154-adventure-a-departed-captain-can-revive-the-lead.md) for the controls and isolated reproduction.

## Tribe Rivals drops earned guest totem segments during a pending save (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2155"></a>

Complete a new guest alliance while a host save is pending. If the totem task runs before the save clears, the recorded alliance can outlive its missing segment. See [BUG-2155](tickets/BUG-2155-tribe-rivals-drops-earned-guest-totem-segments-d.md) for the reproduction and controls.

## Party difficulty tooltips advertise the wrong auto scaling in Adventures (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2156"></a>

Compare the F9 party difficulty tooltip in each language with an auto Together Adventure. The two-, three- and
four-player values shown are 135, 170 and 200 percent while the Adventure helpers give 125, 150 and 175.
See [BUG-2156](tickets/BUG-2156-party-difficulty-tooltips-advertise-the-wrong-au.md) for evidence and controls.

## Guests can lose the next mode from the vote banner across different languages (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2157"></a>

Use a non-English host and a guest with another language for Cell to Creature. Check the mode in the banner
before and after the host changes it. The stage resolver returned no stage in 16 of 25 locale pairs.
See [BUG-2157](tickets/BUG-2157-guests-can-lose-the-next-mode-from-the-vote-bann.md) for evidence and controls.

## Adventure leader handoff drops confirmed Collect credit while the new leader is paused (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2158"></a>

Open Esc while another captain collects the first of two items. Promote the paused follower before its queued
credit runs. The second pickup can leave the shared count at one.
See [BUG-2158](tickets/BUG-2158-adventure-leader-handoff-drops-confirmed-collect.md) for the controls and isolated reproduction.

## Adventure late joins cannot replay Collect progress seeded after a leader change (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2159"></a>

Switch leaders after applying one of two Collect pickups, then bring a new captain into the mission. The counter
is retained on the leader, but the newcomer gets an empty replay.
See [BUG-2159](tickets/BUG-2159-adventure-late-joins-cannot-replay-collect-progr.md) for the controls and isolated reproduction.

## Tribe Together can give a pending birth to the next player in the same slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2160"></a>

In Together, let a guest leave with a pending birth and no matched hut effect. Have someone else join in the same slot within four seconds. The host can give the original player's child to the newcomer. See [BUG-2160](tickets/BUG-2160-tribe-together-can-give-a-pending-birth-to-the-n.md) for the reproduction and controls.

## Unrelated reliable traffic can keep a completed world share in flight (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2161"></a>

During a world transfer keep later reliable messages overlapping the guest's menu and load. The host can miss the transition even though all world messages were acknowledged. See [BUG-2161](tickets/BUG-2161-unrelated-reliable-traffic-can-keep-a-completed.md) for the controls and limits.

## Adventure leadership changes let captains count the same Move To landmark twice (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2162"></a>

Credit a landmark in a two-target Move To goal, change adventure leaders and have another captain visit the same
landmark. The journal can reach two credits from one distinct landmark.
See [BUG-2162](tickets/BUG-2162-adventure-leadership-changes-let-captains-count.md) for the controls and isolated reproduction.

## Reclaiming a governor role on reconnect restarts the cooldown only on the guest (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2163"></a>

Choose military at 100 seconds, reconnect and reclaim it at 200, then try to switch at 221. The client can block
another 99 seconds after the host cooldown expires.
See [BUG-2163](tickets/BUG-2163-reclaiming-a-governor-role-on-reconnect-restarts.md) for evidence and controls.

## A returning economic governor cannot reclaim the role one F9 click at a time (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2164"></a>

Rejoin as a former economic governor during cooldown. Let each F9 click finish. Either arrow returns to none,
while a direct request for the old economic role succeeds.
See [BUG-2164](tickets/BUG-2164-a-returning-economic-governor-cannot-reclaim-the.md) for evidence and controls.

## Paced creation relays survive the departure of their owner (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2165"></a>

Queue a creature selection for an observer whose outgoing window is full. Let the sender leave and its slot be reused before the observer queue drains. The old selection still reaches the player apply callback. See [BUG-2165](tickets/BUG-2165-paced-creation-relays-survive-the-departure-of-t.md) for the controls and limits.

## Tribe Together can charge twice for a birth when food arrives in the same frame (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2166"></a>

Have a guest pay 10 food for a baby and deliver a second guest's +1 before the next host food sample. Starting at 60, the isolated host model produced one child but ended at 41 instead of 51. See [BUG-2166](tickets/BUG-2166-tribe-together-can-charge-twice-for-a-birth-when.md) for the reproduction and controls.

## Adventure vehicle streaming can permanently skip every vehicle after the first sixteen (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2167"></a>

Keep 17 moving scenario vehicles in a stable enumeration order. The last vehicle can get no movement samples as
the first 16 are sent every time.
See [BUG-2167](tickets/BUG-2167-adventure-vehicle-streaming-can-permanently-skip.md) for the controls and isolated reproduction.

## Tribe Rivals adoption overwrites the old village with the temporary assignment (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2168"></a>

Rejoin with a new identity, wait for a temporary village, then adopt the old player. A successful save can contain the temporary village twice. Reconnecting selects that village instead of the original. See [BUG-2168](tickets/BUG-2168-tribe-rivals-adoption-overwrites-the-old-village.md) for the reproduction and controls.

## Repeated unconfirmed share saves can send an unchanged older world after retries (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2169"></a>

Keep an existing planet file unchanged while four share saves are posted but never confirmed. After three retries the pending loop can select the old file, mark the guest as shared and request a Tribe host reload. See [BUG-2169](tickets/BUG-2169-repeated-unconfirmed-share-saves-can-send-an-unc.md) for the controls and limits.

## Saving offline progress can evict the current player at the world record limit (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2170"></a>

Open a full world store with own progress enabled and add one new guest sorting before the stored guests. Save
the session and reload the records. The active guest can disappear, and repeated pruning can drop unrelated
records.
See [BUG-2170](tickets/BUG-2170-saving-offline-progress-can-evict-the-current-pl.md) for evidence and controls.

## Expired revive cooldowns accumulate for departed guests until the world or host session changes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2171"></a>

In Creature, let distinct guests leave while downed in the same world. Inspect the host cooldown map past the
last deadline. Expired entries remain even though none can still affect a revive.
See [BUG-2171](tickets/BUG-2171-expired-revive-cooldowns-accumulate-for-departed.md) for evidence and controls.

## Two unchanged Adventure invitations repeatedly replace each other in the F9 lobby (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2172"></a>

Keep two guests in different active Adventures while the host waits at the Galaxy Menu. Repeated presence
refreshes alternate the F9 invitation and can displace earlier feed entries even when neither guest changes
missions.
See [BUG-2172](tickets/BUG-2172-two-unchanged-adventure-invitations-repeatedly-r.md) for the controls and isolated reproduction.

## Tribe Rivals can assign an offline village twice after six automatic spawns (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2173"></a>

After six successful automatic formations, let a newcomer join when the only eligible village belongs to an offline player. The host can assign it twice and reset its food and tier. See [BUG-2173](tickets/BUG-2173-tribe-rivals-can-assign-an-offline-village-twice.md) for the reproduction and controls.

## Lab reports success when a worker exits with tests left unreported (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2174"></a>

An exception opening a test log ended a worker with two cases unreported. The lab counted only the first pass and returned 0. See [BUG-2174](tickets/BUG-2174-lab-reports-success-when-a-worker-exits-with-tes.md) for the controls and limits.

## Lab accepts an empty lane set and negative counts can exceed the configured cap (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2175"></a>

The runner accepted an empty set of lanes as a passing run with zero tests. A negative count also selected nine IDs under a six-lane limit in an isolated scheduler probe. See [BUG-2175](tickets/BUG-2175-lab-accepts-an-empty-lane-set-and-negative-count.md) for the controls and limits.

## Automatic lab lane selection can include the owner-reserved lane with valid options (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2176"></a>

Evaluate automatic assignment for three ordinary worker lanes with the first five skipped. Lane 8 is selected
despite its owner reservation. Reproduce with the selector alone, without starting any lanes.
See [BUG-2176](tickets/BUG-2176-automatic-lab-lane-selection-can-include-the-own.md) for evidence and controls.

## A matching Armada snapshot cancels the guest's queued raid (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2177"></a>

Keep the host away and put two guest crew members on the target. Deliver START and the active
contract state before the guest's game callback. No wave starts and the host can wait over three
minutes. See [BUG-2177](tickets/BUG-2177-space-armada-drops-a-delegated-wave-when-start-a.md) for the ordering controls.

## An elected guest Run Leader cannot send scenario NPC effects, sneak or sprint changes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2178"></a>

Start a mission on guests 1 and 2 with host 0 outside. Trigger a sneak or sprint on
the elected leader's NPC. None of the participants sends that change to the follower.
See [BUG-2178](tickets/BUG-2178-an-elected-guest-run-leader-cannot-send-scenario.md) for evidence and controls.

## Setup ignores the requested offline version when a newer local pack is present (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2179"></a>

With /S /version:0.8.13 offline, add a 0.8.15 pack beside a working 0.8.13 pack. The matching local install
fails.
See [BUG-2179](tickets/BUG-2179-setup-ignores-the-requested-offline-version-when.md) for evidence and controls.

## Setup loses an explicit version choice while waiting for the release list (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2180"></a>

Open graphical setup with /version:0.8.15 and a local 0.8.13 file. Let 0.8.15 appear in the release list and
inspect the job version without touching the selector.
See [BUG-2180](tickets/BUG-2180-setup-loses-an-explicit-version-choice-while-wai.md) for evidence and controls.

## A guest Cell card from a previous planet blocks reporting or picking it in a new campaign (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2181"></a>

Report a Cell diet, then switch planets while connected. With no prior history on the second planet the guest
can lose the Cell choice or suppress a matching diet report.
See [BUG-2181](tickets/BUG-2181-a-guest-cell-card-from-a-previous-planet-blocks.md) for evidence and controls.

## Armada can inherit progress from the previous contract (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2182"></a>

Finish a local raid or cancel a delegated one. Start another Armada and have a third crew member
accept before the first wave. The host can reject the request or keep the old guest leader and
skip delegation. See [BUG-2182](tickets/BUG-2182-space-armada-carries-ship-progress-and-delegated.md) for controls.

## The downgrade confirmation can retry a different release after the setup list refreshes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2183"></a>

Start a local downgrade while release discovery runs. Refresh the automatic choice before accepting the prompt.
The retry can use the new selection instead of the version named in the question.
See [BUG-2183](tickets/BUG-2183-the-downgrade-confirmation-can-retry-a-different.md) for evidence and controls.

## An unavailable latest redirect lets setup promote a preview from the fallback feed (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2184"></a>

Feed setup an Atom list led by a release candidate while both API and latest redirect are unavailable. The
preview becomes the default even with a stable entry present.
See [BUG-2184](tickets/BUG-2184-an-unavailable-latest-redirect-lets-setup-promot.md) for evidence and controls.

## A queued solo species event can outlive its guest slot in Creature Rivals (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2185"></a>

Queue a guest's solo impression on host return. Reuse the slot before the deferred
callback runs. It can credit the new occupant's Rivals species table.
See [BUG-2185](tickets/BUG-2185-a-queued-solo-species-event-can-outlive-its-gues.md) for evidence and controls.

## Rivals carries Influence and pending draft rewards into an unrelated campaign (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2186"></a>

Earn Influence and a draft payout on A, then open a fresh B in the same session before collection. The host can
include both balances in B.
See [BUG-2186](tickets/BUG-2186-rivals-carries-influence-and-pending-draft-rewar.md) for evidence and controls.

## Rivals extends active NPC protection whenever another player joins (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2187"></a>

Protect a bond, wait four seconds after a broadcast and admit another player. The existing protection can gain
four seconds without a purchase.
See [BUG-2187](tickets/BUG-2187-rivals-extends-active-npc-protection-whenever-an.md) for evidence and controls.

## A replacement guest can inherit the departed reporter exception on a delayed DNA goal (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2188"></a>

Receive a guest goal while the host has no avatar. Replace the reporter in the same
slot before payout. The host selects the newcomer even without a live DNA report.
See [BUG-2188](tickets/BUG-2188-a-replacement-guest-can-inherit-the-departed-rep.md) for evidence and controls.

## Guest pack sync treats an unperformed posse or UI addition as complete (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2189"></a>

Deliver a guest pack binding while the first outside-frame addition lacks a UI or
noun manager. Restore that service and refresh the same list. The missed call stays skipped.
See [BUG-2189](tickets/BUG-2189-guest-pack-sync-treats-an-unperformed-posse-or-u.md) for evidence and controls.

## Rivals loads an old alliance breakup into a different saved campaign (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2190"></a>

Start an alliance breakup, then switch within 60 seconds to another saved campaign where the same players are
allies. The first campaign's countdown can start a war in the second.
See [BUG-2190](tickets/BUG-2190-rivals-loads-an-old-alliance-breakup-into-a-diff.md) for evidence and controls.

## An older diplomacy table reverses newer host changes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2191"></a>

Deliver the host's periodic table and a later declaration of war or peace for the same NPC before
the guest drains its inbox. The guest restores the earlier relationship. See
[BUG-2191](tickets/BUG-2191-space-diplomacy-replays-an-older-host-snapshot-a.md) for both delivery orders.

## Turning borderless off cannot restore the window after a failed placement snapshot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2192"></a>

Fail the initial placement capture while applying borderless, then switch it off with working calls. The flag
clears but window position and borders do not recover.
See [BUG-2192](tickets/BUG-2192-turning-borderless-off-cannot-restore-the-window.md) for evidence and controls.

## A fourth finisher can win a Rivals race when second place leaves before first (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2193"></a>

Have three guests finish in order, disconnect second then first, and let the host finish. The remaining guest
loses first place to a later finisher.
See [BUG-2193](tickets/BUG-2193-a-fourth-finisher-can-win-a-rivals-race-when-sec.md) for evidence and controls.

## Repeated co-op warnings can stay invisible indefinitely after their first card is evicted (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2194"></a>

Queue six messages before building cards and retry the first message every two seconds. It can remain suppressed
indefinitely after the other cards disappear.
See [BUG-2194](tickets/BUG-2194-repeated-co-op-warnings-can-stay-invisible-indef.md) for evidence and controls.

## A covered notification expires during a long gap between frames (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2195"></a>

While a new info card is hidden by an overlay, skip animation callbacks for eight seconds. Resume under cover
and then uncover. The card has already expired.
See [BUG-2195](tickets/BUG-2195-a-covered-notification-expires-during-a-long-gap.md) for evidence and controls.

## A guest still editing 25 seconds after host return loses queued solo hunt and social events (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2196"></a>

Record a guest kill with the host away. Keep the guest editing until a minute after
the host returns. Its submission is discarded on both ends.
See [BUG-2196](tickets/BUG-2196-a-guest-still-editing-25-seconds-after-host-retu.md) for evidence and controls.

## Guests can report a Chronicle tie after a decisive stage win leaves the 32-row history (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2197"></a>

Tie two players on total points, retaining one extra stage win for one player. Fill the last 32 rows with equal
colony scores. F9 can label the game a tie only on guests.
See [BUG-2197](tickets/BUG-2197-guests-can-report-a-chronicle-tie-after-a-decisi.md) for evidence and controls.

## Guest Continue loses the originating stage of a pending Rivals draft payout (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2198"></a>

Export a guest snapshot containing an unpaid Tribe draft reward, then restore it as host. A Creature-source
request can consume the entire amount before a Tribe-source claim.
See [BUG-2198](tickets/BUG-2198-guest-continue-loses-the-originating-stage-of-a.md) for evidence and controls.

## Paced replay can undo live terraforming and renames (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2199"></a>

Queue five planet records or names for a guest. Change the remaining item after the first four
are sent. The older queued value arrives after the live update. See
[BUG-2199](tickets/BUG-2199-queued-space-terraforming-replays-can-overwrite.md) for delivery controls.

## Together scales partner poison clouds as NPC damage when friendly fire is enabled (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2200"></a>

With friendly fire enabled in Together, compare one partner poison hit at 100 and 200 percent party difficulty.
The multiplier applies even when the owner is correctly recorded.
See [BUG-2200](tickets/BUG-2200-together-scales-a-partners-poison-cloud-as-npc-d.md) for evidence and controls.

## Shared notices attribute prior spending to the next player in the same slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2201"></a>

Queue a second purchase, replace the player in the same slot during the ten-second notice window, then spend
again. The last notice combines both players' spending under the new name.
See [BUG-2201](tickets/BUG-2201-shared-spending-notices-charge-the-previous-occu.md) for evidence and controls.

## A full species snapshot silently loses a record when the host adds its missing home species (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2202"></a>

Generate 512 native species entries without the home species and append the host
key last in sort order. The guest accepts a snapshot missing that key.
See [BUG-2202](tickets/BUG-2202-a-full-species-snapshot-silently-loses-a-record.md) for evidence and controls.

## A species line from the previous campaign can overwrite the next save after kStored (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2203"></a>

Use two campaigns with distinct guest designs. Switch to B, issue its stored line, then save before the guest
replies. B's design can be replaced by A's.
See [BUG-2203](tickets/BUG-2203-a-species-line-from-the-previous-campaign-can-ov.md) for evidence and controls.

## A stored creature can block all guest design updates in Space (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2204"></a>

Load Space with a saved guest Creature and edit a local design. The guest accepts the change but publication can
wait indefinitely for a planet stage.
See [BUG-2204](tickets/BUG-2204-a-stored-creature-can-block-all-guest-design-upd.md) for evidence and controls.

## Avatar FX sends a keyed start without its matching stop once 64 keys are tracked (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2205"></a>

Send 65 distinct tracked starts at 10 per second, then stop the last one.
That start reaches the wire but its stop is filtered out.
See [BUG-2205](tickets/BUG-2205-avatar-fx-sends-a-keyed-start-without-its-matchi.md) for evidence and controls.

## A Core visitor leaving can cost a partner the Staff of Life (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2206"></a>

In Together, let one guest enter the Core while another is busy or restoring cargo away from
the gate. Have the visitor leave before the reward tick can schedule the gift. The remaining
player can miss the Staff. See [BUG-2206](tickets/BUG-2206-space-finale-loses-the-pending-staff-of-life-if.md) for controls.

## A burst of queued one-shot effects can discard an avatar stop before relay (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2207"></a>

Start one avatar effect and queue 255 hit effects before its stop in the next
drain interval. The ring drops the stop before the sender can apply its exemption.
See [BUG-2207](tickets/BUG-2207-a-burst-of-queued-one-shot-effects-can-discard-a.md) for evidence and controls.

## Two food totals before guest bundle creation can report a purchase that never happened (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2208"></a>

Start a guest with no food bundles and deliver 20 then 25 before the first bundle task. Check for an unsolicited
-20 change and only 5 food after the task.
See [BUG-2208](tickets/BUG-2208-two-food-totals-before-guest-bundle-creation-can.md) for evidence and controls.

## Host can acknowledge a food contribution then discard it during an editor visit (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2209"></a>

On an empty host stock, schedule +20 from a guest. Run bundle creation in an editor and resume the same Tribe.
The outgoing total can acknowledge the contribution without including it.
See [BUG-2209](tickets/BUG-2209-host-can-acknowledge-a-food-contribution-then-di.md) for evidence and controls.

## Pending pack rebinds can apply guest stance changes to a recycled creature (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2210"></a>

Keep a guest pack rebind pending, replace the object at its address with another
serial and deliver a sneak state before reconciliation. The replacement gets the call.
See [BUG-2210](tickets/BUG-2210-pending-pack-rebinds-can-apply-guest-stance-chan.md) for evidence and controls.

## Reloading a decided Civ Rivals majority restores a full catch-up timer (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2211"></a>

Reach a Civ majority and reload during wrap-up with one unranked player. The normal 20-second timer can restart
at 300 seconds.
See [BUG-2211](tickets/BUG-2211-reloading-a-decided-civ-rivals-majority-restores.md) for evidence and controls.

## A delayed Give can target the new occupant of a slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2212"></a>

Defer the F9 Give button, replace the displayed partner in the same player slot and run the
action. The sender spends charges on the replacement. See
[BUG-2212](tickets/BUG-2212-a-deferred-space-give-action-can-send-tool-charg.md) for the slot controls.

## Out-of-order guest poses change pack stance and reset Space emigration before rejection (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2213"></a>

On one unchanged connection deliver sprint at 150 ms after standing at 200 ms.
The host keeps the newer pose yet issues the older sprint change to the pack.
See [BUG-2213](tickets/BUG-2213-out-of-order-guest-poses-change-pack-stance-and.md) for evidence and controls.

## Deferred lifecycle observers reorder nested events ahead of earlier queued transitions (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2214"></a>

Post two events from a deferred observer and a third from the first child. The third overtakes the second only
on the deferred path.
See [BUG-2214](tickets/BUG-2214-deferred-lifecycle-observers-reorder-nested-even.md) for reproduction details.

## A temporary profile folder lookup failure can replace an existing world store with an empty snapshot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2215"></a>

Fail only the initial profile directory lookup, recover it and save the same campaign. A valid existing
world file can be replaced before any read.
See [BUG-2215](tickets/BUG-2215-a-temporary-profile-folder-lookup-failure-can-re.md) for evidence and controls.

## A throwing lifecycle state reset can leave every later transition queued forever (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2216"></a>

Throw once in a world reset or held callback, catch outside fire, then post session end. The session observer
never runs and dispatch remains marked busy.
See [BUG-2216](tickets/BUG-2216-a-throwing-lifecycle-state-reset-can-leave-every.md) for reproduction details.

## Lifecycle lint accepts an unregistered handler when a sibling namespace registers its namesake (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2217"></a>

Put two on_player_leave functions in sibling namespaces of one file and register only the first. ratchet_lint
accepts the missing second registration.
See [BUG-2217](tickets/BUG-2217-lifecycle-lint-accepts-an-unregistered-handler-w.md) for reproduction details.

## The session lifecycle log gate loses residual owners after the first line (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2218"></a>

Emit a session residual warning with test.planted_leftover first and a second owner. The normal line parser
misses the second owner, while a flattened warning triggers the gate.
See [BUG-2218](tickets/BUG-2218-the-session-lifecycle-log-gate-loses-residual-ow.md) for reproduction details.

## Repeated outside-frame wakeups bypass the frame budget even without task requeueing (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2219"></a>

Queue 24 independent short outside-frame tasks. Dispatch all pending window messages before advancing the
frame. Each wake can spend another full budget.
See [BUG-2219](tickets/BUG-2219-repeated-outside-frame-wakeups-bypass-the-frame.md) for evidence and controls.

## A disconnect clears Creature cocoon effects before deferred teardown can stop them (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2220"></a>

Disconnect with active cocoon effects while remaining in the Creature world. Pump the deferred teardown and
compare stop and release calls with an ordinary Leave.
See [BUG-2220](tickets/BUG-2220-a-disconnect-clears-creature-cocoon-effects-befo.md) for reproduction details.

## Dropping queued mod callbacks at unload leaves owned co-op actions unreleased (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2221"></a>

Queue an F9 action with captured state, release the original row and drop the pending callback during
reload. The queue empties but the captured state stays allocated.
See [BUG-2221](tickets/BUG-2221-dropping-queued-mod-callbacks-at-unload-leaves-o.md) for evidence and controls.

## Same-pass Civ slot reuse cancels the leave cleanup that returns reserved gifts and clears prompts (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2222"></a>

Reserve an away gift for slot 2, then process leave and reuse of slot 2 before the lifecycle pump. The
reservation and prompt survive even though the recipient departed.
See [BUG-2222](tickets/BUG-2222-same-pass-civ-slot-reuse-cancels-the-leave-clean.md) for reproduction details.

## Same-pass slot reuse can preserve a departed Creature cocoon while a new puppet is pending (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2223"></a>

Start a silent puppet rebuild while the guest is in a cocoon. Let that guest leave and replace it in the same
slot before pumping. Check the surviving active entry and the next wrap request.
See [BUG-2223](tickets/BUG-2223-same-pass-slot-reuse-can-preserve-a-departed-cre.md) for reproduction details.

## The stage compatibility table omits active world state and voting messages (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2224"></a>

Change just the advertised npc major revision in a compatibility fixture. WSTATE is active in Cell, Space and
Civ, but only Civ detects the disagreement among these three.
See [BUG-2224](tickets/BUG-2224-the-stage-compatibility-table-omits-active-world.md) for evidence and controls.

## A frame-only test task blocks unrelated main-thread work in game-loop frame mode (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2225"></a>

In a queue fixture enter loop frames, queue a frame-only counter followed by a normal counter and pump
for 60 frames. Neither runs until a Present frame.
See [BUG-2225](tickets/BUG-2225-a-frame-only-test-task-blocks-unrelated-main-thr.md) for evidence and controls.

## Guest DNA wallets cross save slots when the next campaign has no wallet for that player (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2226"></a>

Open two different slots named planet.spo in one session. If only the first has a guest wallet, saving the
second can copy the first wallet into it.
See [BUG-2226](tickets/BUG-2226-guest-dna-wallets-cross-save-slots-when-the-next.md) for evidence and controls.

## The first named store can discard progress collected before the first campaign save (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2227"></a>

Report Creature progress with a known planet before its first store opens. Save before the next report and
reload. The first binding can discard the report.
See [BUG-2227](tickets/BUG-2227-the-first-named-store-can-discard-progress-colle.md) for evidence and controls.

## The protocol check cannot detect field layout changes in Cell or Civ messages (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2228"></a>

In a scratch tree, change one serialized field width in the Civ wallet sender or Cell food sender. The manifest
check reports success. The equivalent edit to a registered shared codec fails.
See [BUG-2228](tickets/BUG-2228-the-protocol-check-cannot-detect-field-layout-ch.md) for evidence and controls.

## A replacement player can inherit a previous slot warning and miss the stage compatibility notice (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2229"></a>

Warn slot 1 in Space, return to Creature, replace the player occupying slot 1, then return to Space. Compare the
host callbacks and outgoing notices with a second player joining a different slot.
See [BUG-2229](tickets/BUG-2229-a-replacement-player-can-inherit-a-previous-slot.md) for evidence and controls.

## An earlier world state row can replace a newer guest target after delivery reordering (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2230"></a>

Reversing two valid world state packets can temporarily roll the guest target back until the host refreshes it.
See [BUG-2230](tickets/BUG-2230-an-earlier-world-state-row-can-replace-a-newer-g.md) for evidence and controls.

## The world state marker row repeats the same twelve spots and never reaches later markers (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2231"></a>

A stable table of thirteen eligible Tribe markers omits the last one on every refresh, even without packet loss.
See [BUG-2231](tickets/BUG-2231-the-world-state-marker-row-repeats-the-same-twel.md) for evidence and controls.

## Saving a Civ campaign outside a host session erases persisted rival nation claims (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2232"></a>

Save a Civ Rivals campaign with a guest nation. Reload solo and save in Civilization before hosting. The
next load has lost the guest claim and its owner marker.
See [BUG-2232](tickets/BUG-2232-saving-a-civ-campaign-outside-a-host-session-era.md) for evidence and controls.

## Creature Rivals can silently omit a live guest at the world record limits (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2233"></a>

Save Creature Rivals with the host, 31 historical guest keys and a new guest sorting last. The new guest is
lost on reload. Separately, a snapshot exceeding 256 KiB can retain only the new owner marker. Both saves
return success.
See [BUG-2233](tickets/BUG-2233-creature-rivals-can-silently-omit-a-live-guest-at.md) for evidence and controls.

## An F9 fallback click follows a reassigned row during the half-second input lock wait (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2234"></a>

Click a dynamic Space row under the input lock. Replace its action on the next refresh while keeping the
same button caption. The fallback can invoke the replacement.
See [BUG-2234](tickets/BUG-2234-an-f9-fallback-click-follows-a-reassigned-row-du.md) for evidence and controls.

## Two queued F9 fallback clicks can execute the later button twice (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2235"></a>

With input locked, resolve two different fallback clicks before running either queued handler. Both
invoke the later button.
See [BUG-2235](tickets/BUG-2235-two-queued-f9-fallback-clicks-can-execute-the-la.md) for evidence and controls.

## Queued F9 typing moves to the newly focused line when edit callbacks are delayed (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2236"></a>

Type A in the first F9 edit under input lock, then B in the second before running pending callbacks. The
second line receives AB while the first stays empty.
See [BUG-2236](tickets/BUG-2236-queued-f9-typing-moves-to-the-newly-focused-line.md) for evidence and controls.

## Guest pack cleanup calls the game during player event dispatch before the game phase (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2237"></a>

The NPC hook can remove a recruited pack member inside receive dispatch before lifecycle::pump_game permits game
work.
See [BUG-2237](tickets/BUG-2237-guest-pack-cleanup-calls-the-game-during-player.md) for evidence and controls.

## At the nation record limit Civ persists an owner marker without the matching claim (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2238"></a>

At the 32-key Civ nation limit, a new guest can receive an owner marker even though the persisted claims omit
that guest.
See [BUG-2238](tickets/BUG-2238-at-the-nation-record-limit-civ-persists-an-owner.md) for evidence and controls.
