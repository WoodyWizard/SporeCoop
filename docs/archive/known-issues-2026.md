# Known issues: the archive (2026)

The entries of [../known-issues.md](../known-issues.md) whose tickets are closed (fixed, wontfix, not-reproduced,
duplicate), moved here on 2026-11-15 (BUG-1126) as they were, anchors included, so links to them keep working.
History, not the current state: check a ticket's status with `tools/tickets.py show BUG-NNNN`. New closed
entries are appended at the end.

## Session: cleanup differs between leave, disconnection and unload (2026-10-27, code review)
<a id="issue-session-cleanup-paths"></a>

* [BUG-0033](../tickets/BUG-0033-leaving-re-hosting-and-hot-reload-each-clean-up.md): fixed
  (unreleased) for the stage modules: every way a session ends now runs the same cleanup. Still
  open: `g_host_away` is not reset on any path. The vote (BUG-0043)
  and the world share queue (BUG-0140) are reset by the same cleanup since fix/w1-core; the
  `shared` resources (BUG-0049) and `g_roles` (BUG-0064) since fix/w2-civ.
* CORRECTION (2026-10-28, fix/w5-tools): `g_host_away` is reset at every session end since
  BUG-0085 (0.7.3.0). Since BUG-0214 the core resets run on every path also with `coop.sessionfix
  0` (`end_session` in coop.cpp, docs/06-testing.md#testing-fix-rules): only the module calls of
  before BUG-0033 depend on that switch.

## Creature: a guest that gets the world right after the host's editor stays a hatchling

* After an evolution that starts a migration, the host's game plays CRG_SpeciesMigrate; the world
  the host sends then is saved during it, with the host's creature still a hatchling (+0xB34 age 0)
  and the migration at state 1. The guest's game loads that and its creature stays at age 0: its
  game never sets the goal "Migrate to a new nest" (needs age 1) and never claims a nest (seen 6
  times on lane 6, 2026-10-25, `coop_migration.py` steps 1-2; a save made after the host's caption
  has age 1 and state 2). Not looked into: whether the hatchling grows later (another editor, a
  load) and what the guest sees (size). docs/re/creature.md 16.
* While a cinematic plays the creatures the mod removes on a guest (its own game's NPCs, proxies,
  puppets) stay where they are until it is over (the fix for the guest crash at 0xC6AE60): they
  stand still, a proxy the host replaced in that time can be seen twice for the cinematic.
  ~ superseded (2026-10-27): see BUG-0066 (#44).
* CORRECTION (2026-10-27, claude/clever-fermi-h57l81): such a creature does not simply stand still: `game.cpp`
  `destroy_creature` unregisters the puppet or proxy before the cinematic deferral, so its
  NPCTickAI runs again and it can move, and the host may send it to the guests as an NPC (code
  reading, verified by a second reviewer; not seen in the game yet). BUG-0066.
* FIXED (2026-10-28, fix/w2-creature): seen in the game (`coop_cinematic_puppet.py`: the host's old
  puppet got NPC id 23 during CRG_ClaimNest); a puppet or proxy that waits for the end of the
  cinematic now stays a puppet (no AI, no host NPC id) until it is destroyed. Local NPCs the guest
  removes in that time still run their AI until then. BUG-0066.
* FIXED (2026-10-28, fix/w3-creature): the host's world after an evolution now waits until its
  cinematic is over (the caption confirmed, at most 120 s): the guest's creature grows up and its
  game migrates as the host's (`coop_evolve_world.py`). BUG-0019.
* Ticket: BUG-0019.

## Guest: fault in the tribe setup with a null simulator object (seen once)

* `exception 0xC0000005 at 0x00B12D32` (data 0x2B4) on a guest of a 4-player tribe churn
  (`coop_multi.py`, 2026-10-23): the tribe setup 0xCD78E0, one step after a load, calls 0xB12CE0 on
  `[0x167FAAC]` (getter 0xB3D350), which was null (it is null in the galaxy menu). Not reproduced on
  2 players (`coop_rejoin_loop.py` plain, `--race`, `--reshare`, `--menu`: 0 of about 250 rounds).
  Since 2026-10-23 a load leaves a stage only when it has been playable for 3 s (`world.cpp`
  `kStageSettle`), which should avoid a quit during the setup; if it comes back, the fault log now
  shows the call chain (`exc`: "calls:"). docs/re/space.md 8.3.
* 2026-10-23: it came back once more (4-player tribe, `coop_multi.py`). Since then `gamefixes.cpp`
  skips `SimCamera_LookAt` and `SimCamera_Update` while the camera object is null (`coop.status`:
  "tribe camera skipped N"); the stage setup goes on without pointing that camera.
* 2026-10-27 (fix/w1-tribe-civ): closed as fixed by that guard (commit d605e96): the null object
  is the only cause seen, and the guard is on in every tribe run (`game fixes: tribe camera guard
  on`, GOG 2024). Not seen since in the lab (tribe_play, chaos_tribe, tribe tests).
* FIXED, cause found (2026-11-07, fix/w46-n1-crashes): the galaxy menu's intro timer fires in the first frames of the
  guest's Tribe stage (a join ~12.5 s after its menu came up) and nulls the camera before the setup's LookAt;
  reproduced with the guard off (`tribe.camera_guard`, test tribe_camera_null), and the intro no longer starts
  outside the menu since 0.7.9 (`world.intro_at_once`). docs/re/tribe.md#tribe-camera-null.
* Ticket: BUG-0167.

## Creature: NPC aggression towards a partner is untested end to end

* Since 2026-10-25 an NPC on the host that is nearer to a partner's creature ticks its AI with that
  creature as the player (docs/re/creature.md 14.2): it notices the partner (checked: the "noticed"
  stimulus names the puppet, `coop_creature_kills.py`), and retaliation and epics hurt the partner
  (they did before too). That an NPC of an aggressive archetype then attacks the partner on sight
  is not checked: no such species in the `creature` fixture attacked even the host's avatar on
  sight, and spawned epics (`coop.npc epic`) do not attack the avatar.
* To check it: a save with an aggressive (red face) nest nearby, the guest next to it and the host
  60 m away: `damage_in` on the guest should grow. Side effects to watch: avatar-only UI of the
  host (hints, music) while an NPC hunts the partner.
* Ticket: BUG-0168.

## Creature: puppets still go into saves (removed after a load)

* Mostly fixed since 2026-10-25 (docs/re/creature.md 12): a puppet reuses the herd of its species
  (no new herd per spawn), and every creature without tuning in a herd like ours that is not ours
  is removed once a second in the creature stage (`strays_removed=` in `coop.npc`), so a puppet a
  save brought back (the 0xD48634 crash: "these guys appeared after I loaded the save and crashed
  my game after I killed them") is gone right after the load, also from saves made before.
* Fixed 2026-10-28 (fix/w3-cell, docs/re/creature.md#creature-save-strip): our herds and the
  creatures in them are written as null references into saves (`coop.savestrip`), so a new save
  holds no puppet and no herd of ours. Older saves keep what they have (the removal above handles
  their creatures). Still saved: a puppet in the host's avatar herd (next point) and, in a guest's
  own save during a session, the proxies in the game's nest herds (a null member in a game herd was
  not tried).
* ? A guest without an own creature has its puppet in the host's avatar herd (host species, with
  tuning): a save probably keeps it as an extra member of the host's family, which the removal
  does not touch (not checked).
* Ticket: BUG-0020.

## Creature: one NPC 4 m off on every guest for 30+ s (seen once)

* `out/join_desync.py`-style probe, 4 players, 2026-10-23 (after the menu-load fix): NPC n11 stayed
  4 m from the host's on Bob, Carol and Dave alike from 8 s to the end (36 s); the 19 others < 1 m.
  The same offset on every guest points at the host side or at a spot the proxy cannot stand on
  (pushed out by collision after each stuck-teleport of `drive::step`). Not seen again in 5 min of
  watching nor in 4 more sessions. Hunt: `coop.npc list` on host and guests for that id (err, want).
* 2026-10-28 (fix/w2-creature): not reproduced (no runs of the 4-player probe). Code reading of
  `drive::step` (driver.h) gives a candidate (inferred, not observed): a proxy 4 m off is under the
  8 m snap, and the stuck teleport fires only while the host's NPC reports less than 0.3 m/s. An NPC
  of the host that pushes against something (velocity reported, position fixed) keeps the proxy
  walking towards a spot it cannot reach on any guest (collision), for as long as it pushes. A
  second candidate was fixed on the way: a reused creature object kept its net id (BUG-0044), but
  that shows the old species or a corpse, not an offset. Next time: `coop.npc list` on the host
  for that id (its vel: `coop.npc` sync entries) and on a guest (err, want).
* FIXED (2026-10-28, fix/w3-creature): the candidate cause: an NPC proxy that stays more than 2.5 m
  off for 3 s without getting closer is now teleported whatever speed the host's NPC reports
  (`drive_plan.h`, unit test in `make test`). Not reproduced in the game; if an offset like this is
  seen again, `coop.npc list` on a guest shows whether the proxy's teleports grow. BUG-0169.
* Ticket: BUG-0169.

## Creature chaos: a guest crashed with a corrupted heap (seen once)

* `coop_multi.py --fixture creature --players 4 --minutes 6`, seed 1035603402, lanes 1+8, 2026-10-23
  (branch fix/npc-lag): Bob (lane A guest, never rejoined) got a first-chance AV at 0x009ABB5C
  (`test byte [eax],1` after `call 0x9AC1B0`, eax 0xC8124380) 0.1 s after "Carol pings a place",
  then an AV in `GeneralAllocator_FreeInternal`+0xAD 3 s later, and froze in `MallocInternal` (watchdog:
  no frames). Looks like heap corruption from earlier; the bot's last actions on Bob were clicks,
  wheel and `coop.targets`. Not seen in 4 other runs of the same test. Replay with the seed above.
* 2026-10-27 (fix/w1-creature, lane 4, GOG 2024): not reproduced in 2 runs of `coop_chaos.py
  --fixture creature --minutes 6` (2 players; seed 417787344 on main 88341cf and seed 71370752
  with the BUG-0082/0091 fixes; 904 + 839 actions, 4 + 8 rejoins, 0 faults on both games; lab run
  20261027-183439). The 4-player replay of seed 1035603402 needs two
  lanes and was not run. Two freed-pointer paths that fit "heap corruption from earlier" were fixed
  on the way: BUG-0091 (15 animations played on freed puppets in 6 rounds of a guest's world
  teardown) and BUG-0082 (the guest's kill list kept across the host's absence).
* 2026-11-08 (fix/w46-n1-crashes, 0.7.11 N1): the 4-player replay of seed 1035603402 run 6 times on rel/0.7.11 (also
  at 20 fps over the players' networks, and with `core.frame` / `npc.kill` off): no fault on any game. Closed as
  not-reproduced (multi4_creature_seed, multi4_creature_slow).
* Ticket: BUG-0170.

## Tribe: the host froze once while the epic creature was being killed

* `coop_tribe_play.py` on branch feat/net-window, lane 2 (2026-10-22): the host stopped drawing
  during `coop.tribe epic hit` (monitor: FROZE); not reproduced in 14 more runs. The game logs of
  that run were lost (now kept by lab.py). Hunt: `lab.py run tribe_play,chaos_tribe --repeat 10`.
* 2026-10-27 (fix/w1-tribe-civ): not reproduced on main in 4 tribe_play + 4 chaos_tribe runs (lab
  run 20261027-183142, GOG 2024). Hardened on the way: the epic is checked against the game's object
  list, `epic hit` stops at a dead victim, the epic state ends with the session and the world.
  If it comes back: the game logs are kept by lab.py now.
* 2026-11-07 (fix/w46-n1-crashes, 0.7.11 N1): the candidate (the test loop's blows on the epic at hp 0) tried on
  purpose with the old command (`tribe.hit_dead` off, tribe_epic_dying, also at 20 fps over the player network): no
  freeze; the 2026-10-22 lane 2 was a GOG 2016 lane. Closed as not-reproduced.
* Ticket: BUG-0171.

## Tribe: host fault and freeze when a member is added during the game-over caption

* When the player tribe dies out the game shows "Alas! Your population has fallen below the
  minimum needed to survive ... Bounce back in time" and waits for OK (the bounce back reloads the
  last save; with co-op the guest follows, checked 3x in play_tribe work, 2026-10-23). If a member
  is added to the player tribe while that caption is up, pressing OK faults at **0x00C0DAE3**
  (in 0xC0DAD0, a creature method reading `this+0xB54` and the species `this+0xB20`, both null for
  the new member; callers 0xC09CAE in cCreatureAnimal::Create, 0xC0AB99, 0xC0E74D, 0xC1CEAB,
  0xD410F8) and the host stops drawing for good (2 of 2 tries).
* Reproduce (lane N): host kills its own members through the damage path
  (`coop.tribe pincer <own id> <enemy id> 300`, a few times each, until only the knocked-out
  chieftain is left and the caption shows), then `coop.tribe spawn 2`, then `key enter` on the
  host. Without the spawn the bounce back works (frames go on, both machines have the same 3
  members afterwards).
* Only the test command adds members at that moment today; a guest adds mirrors (SpawnMember)
  whenever the host has members it lacks, so a guest that shows its own game-over caption while
  the host already bounced back could hit the same path (not seen: the guest showed no caption in
  4 tries, once it did while the host had none left alive).
* 2026-10-27 (fix/w1-tribe-civ): not reproduced on GOG 2024: caption up, `coop.tribe spawn 2`, OK,
  4 of 4 tries without a fault, the bounce back worked (`coop_tribe_gameover.py --nofix`). The
  2026-10-23 tries were probably on the GOG 2016 lanes. The mod now adds no member to a player tribe
  without health (`coop.tribe fix gameover 0`: the old way).
* 2026-11-07 (fix/w46-n1-crashes, 0.7.11 N1): not reproduced on GOG 2024 with the guard off either (the caption, 6
  members at 20 fps over the player network, spawns 0.5 s and 2.5 s into the bounce back's reload; lab
  20261107-231709). 0xC0DAE3 is the GOG 2016 address of GOG 2024 0xC0DB23 (SetMoveScale+0x13, the BUG-0285 site);
  no GOG 2024 lab log of 2026-11-04..07 has a fault there. Closed as not-reproduced.
* Ticket: BUG-0172.

## Cell: a guest far from the host swims in an empty pool

* The host simulates and sends only the cells around its own cell (its active tiles, docs/re/cell.md
  5; `host_tick` sends cells within 120 m of the host's avatar), the guest spawns none of its own. A
  guest more than ~100 m away meets no NPCs and no food until it comes back (play_cell seed 9,
  2026-10-23: partner 211 m away at the end, the guest's 538 local cells were all around the host;
  the pair was over 60 m apart half the session). Not unfair in itself (no NPC there to hunt either
  player), but the guest eats less there. A fix needs the host to populate and keep tiles around
  each partner (PopulateTiles 0xE7D370 around `G+0x4128` is the host's view only).
* Reproduce: `SPORE_LANE=N python3 tools/tests/play_cell.py --minutes 10 --seed 9` and watch
  `partner` distances and the guest's `local_gameplay_cells` vs where its cell is.
* Ticket: BUG-0174.
* CORRECTION (2026-10-29, fix/w7-eat): the empty pool starts much nearer: the host's game keeps only
  about one screen around its own cell populated (PopulateTiles, docs/re/cell.md#cell-new-players-food).
  A guest swimming away from the host (level 2) saw 41-51 food cells on its screen up to 42 m and none
  from 44 m on; right after a new game's start none from 23 m on. Most likely what two new players reported on Discord ("even at stage 1 only 1 of us
  could eat", BUG-0279): the guest, exploring on its own, finds no food at all while the host does.
  Measure: `SPORE_LANE=N python3 tools/tests/coop_cell_new_game.py --diet carn --minutes 1 --apart 70`
  (its last check fails while this is open).
* FIXED (2026-10-30, fix/w9-cell-food, unreleased): the host populates and keeps the tiles around
  every partner (`coop.fix cell.partner_tiles`, docs/re/cell.md#cell-partner-tiles); test
  `cell_far_guest`. Left: a host level-up wipes and repopulates the areas around partners too.

## Creature: the mating call did not lead to the editor in the bot

* Backspace (Mating Call) at the nest with DNA shows "Mate: Locate your Mate!" and a thought bubble,
  but clicking the family members around did not open the editor within 30 s. Not a confirmed bug:
  how a player answers the call is not explored yet (docs/re/creature.md 5). The evolution vote is
  covered by `coop_vote.py` through `coop.vote editor`. The Cell stage's mating call is driven for
  real since 2026-10-24 (`coop_editor_desync.py`, docs/re/cell.md 12), and the Creature stage's first
  editor through the stage switch, not the creature mating call.
* Ticket: BUG-0177.

## Editors: what is still open after the 2026-10-24 report (item 4)

* The Cell -> Creature switch itself has no vote (9.3 wants one): the host's click on the history's
  check starts the Creature stage at once and the guests follow; only the first creature editor waits
  for the vote.
  Done (2026-11-08, fix/w46-e1-features, BUG-0315): the check starts a vote now (`core.switch_vote`).
* A guest without own creations gets its own editor on the host's creature as it was before the
  host's editor (the legless one at the start of the Creature stage). If it saves an edit, that
  edited creature becomes its own while the host plays the legged one: by design (everybody evolves
  its own creature). Done without a change, cancel and Don't Save keep the world's species (the
  host's evolved one after the reload). Fixed (BUG-0278): the guest no longer ends up with the
  host's legless creature itself (0.7.3.0 pinned it in `choices.ini` after Replace, and Save New kept
  the host's key), and the co-op window's arrows lead back to "the world's own". Still open: that
  editor is the "edit a creation" one (save dialogs, a red cross), not the evolution editor the host
  gets. (BUG-0283, "it shows the host's new parts while it is open", was the test's own edit: its
  `--guest cancel` added legs and pressed the save dialog's Cancel, BUG-0317.)
* The guest's mating-call button needs a collected part (`S+0x69`): whether a guest touching a host's
  part token (a mirror) sets it was not checked; the test sets it by console (BUG-0316).
* The report's Creature case ("3 rejoins did not fix it") did not reproduce as such on lane 5 with
  0.7.2.1: the guest saw the host's legged creature after the editor, also after a rejoin. Fixed
  causes that can show a stale creature: a creation sent without its records (the guest then shows
  its own body for the host), a rejoin applying the same version again (writing its package failed,
  nothing was applied).
* Ticket: BUG-0178 (closed 2026-10-30: the vote for the switch is BUG-0315, the part token check BUG-0316).

## Creature (guest): the social game is simplified

* Since 2026-10-23 a guest befriends a mirrored NPC (click in the social stance, a social ability
  key; the host applies the native win, docs/re/creature.md 8.3), but the guest does not see the
  native social meter and the NPC's ability prompts (they belong to the NPC's behaviour tree, which
  runs only on the host): any social ability counts as the answer, one press per round (a key or,
  since BUG-0518, a click on the ability's button of the bar). The host's own
  game is native. The success message 0x60B4123 (CreatureStageEventHandler) is not posted for a
  guest's win. Reproduce: `tools/tests/coop_creature_social.py`.
* 2026-11-03 (fix/w41-creature-left): the meter and the win message are shown / posted on the guest now
  (BUG-0179, social.guest_meter); still open: the NPC's prompts and any social ability counting as the
  answer (BUG-0525, docs/re/creature.md#creature-guest-meter).
* Ticket: BUG-0179 (meter, message: fixed), BUG-0525 (prompts: open).

## Creature: while the host is in the main menu the guest's planet fills up slowly

* The host leaves to the main menu: the guests are told and play on alone (their own game runs
  their NPCs again, `coop.npc` host_away=1), but the game respawns the removed NPCs only a few at a
  time (`local_alive` 0-1 after 30 s in `coop_exit_menu.py`). Making the mirrors local NPCs
  instead failed (a mirror with AI leaves its herd and is destroyed, docs/re/creature.md 8.3).
* Ticket: BUG-0180.
* Fixed (2026-10-30, fix/w13-creature, `npc.away_locals`): the guest replaces the host's NPCs it
  showed last (in nest herds of its game) by creatures of its own game at the same places in the
  same nest herds (docs/re/creature.md#creature-proxy-guest-side). `coop_away_refill.py`: 0 own NPCs
  near the guest for 25 s without the fix, 11 of 11 at once with it.

## Space: no test save after the tutorial missions

* The `space` fixture starts at the first mission ("Fly to planet Vulpica", the wreck): the ship has
  no interstellar drive (tests add it with `coop.space tool add interstellardrive`), no
  terraforming tools, no colony besides home and no other empire has been met. `space_empire`
  (docs/06-testing.md 6.15) adds the drive, money, two colonies with spice and two contacts, made
  with test commands; it is still inside the tutorial (travel to stars that are not own stars is
  refused there), and has no raids, missions or trade. A save played through the tutorial would
  still be better.
* 2026-11-08 (fix/w46-g4b-coverage): FIXED as a fixture: `space_free` = `space_empire` + `cheat spaceCreate`
  (the tutorial lock mbMission201Finished = 1, docs/re/space.md#space-tutorial-lock-runtime) + the interstellar
  drive again; `coop_space_free.py` (suite `space_free`): galaxy clicks on unowned stars fly both ships there.
* Ticket: BUG-0181.

## Space (GOG 2024): zooming in does not land in the first minute after a load

* On lane 10 (GOG 2024, `space` fixture), right after `twoinst.start('space')` the ship of the host
  and of the guest flies to the home planet on a click but zooming in (wheel at the ship) does not
  land on it; the same zoom lands 50-80 s later. Also with the menu intro fix disabled (so not the
  intro of docs/re/space.md 7.9, which only lasts ~10 s); `movie=0` and the HUD answers meanwhile.
  Made round 1 of `coop_space_rescue.py` fail ("both on the home planet"); the test retries the first
  landing for 150 s now. Not seen on GOG 2016 lanes (rescue round 1 passed there); cause unknown
  (tutorial state of the fixture, planet LOD loading at ~66 fps?). Reproduce: SPORE_LANE=10, `start
  ('space')`, then `Player.land(home)` at once. (The guest "movie" that made the guest's clicks
  vanish on this fixture, described on feat/space-trade, is fixed: docs/re/space.md 7.9.)
* The extra zoom-ins of those retries leave the two players at different heights over the planet
  (a ship's height is its zoom, docs/re/space.md 7.10). That made the rescue fail on GOG 2024 (the
  3D distance never got under 60 m): fixed, the repair measures along the ground now, and the bot
  zooms to the partner's height. The landing delay itself is still not understood.
* 2026-10-30 (fix/w13-space): not reproduced. `coop_space_land_early.py` (both players click the
  home planet and zoom in right after `start('space')`, the game's own landing conditions printed by
  `coop.space landcheck`) landed 7-16 s after the load in 3 direct runs on lane 9 and 2 lab runs on
  lane 8 (GOG 2024). The conditions are in docs/re/space.md#space-seed-profile. A landing itself
  shows `paused 1` for about a second (the planet loads).
* Ticket: BUG-0182.

## Galaxy menu: a host that stopped answering right after "Co-op" during the intro (once)

* `coop_ui.py` on lane 9 (GOG 2024, branch fix/gog2024-tests, 2026-10-24): once in 12 runs of the
  final code the host's console timed out right after its click on "Co-op" during the menu intro
  (the mod posts Escape to skip the intro, docs/re/space.md 7.9); the game log was overwritten by
  the next test before it was read. The other 11 runs (8 of them in a row) passed. An earlier version
  that ended the intro with EndCinematic in the menu broke the menu twice (an access violation in
  `UTFWin::Window::SetFlag`, a game that stopped reacting): that one is gone. If it comes back, keep
  `out/lab/<run>/ui.host.game.log` and look for what the main thread did after "Co-op clicked
  during the menu intro".
* 2026-10-28 (fix/w1-core, lane 2): 3 of 3 more runs passed with the click during the intro: not
  reproduced.
* 2026-11-08 (fix/w46-n1-crashes, 0.7.11 N1): the Escape candidate is disproved (menu_escape: Escape with no intro and
  at its start, "Co-op" clicked 0-7 s into the menu's own intro: the frames go on, the window opens); coop_ui.py 3 of
  3 with the click during the intro. Closed as not-reproduced.
* Ticket: BUG-0184.
* 2026-10-30 (fix/w13-net, lane 10): 3 of 3 passed, but the intro was not playing at the click in
  any of them (path not exercised). Candidate (not verified): the posted Escape reaching the menu
  outside the intro, see the ticket.

## Space: an unvisited star's planets can still differ between the two games

* Each game generates the planets of a star the first time it is needed (a flight there, the jump);
  the generation draws from the game's global random generator, so host and guest made different
  planets for the same star (count and PlanetIDs, e.g. 4 and 6). Since fix/space-jump the generation of
  the generating thread draws from a private generator seeded by the star (docs/re/space.md 7.3): the
  same planets in 8 of 8 probe sessions and in most `coop_space_jump.py` runs, but once the host made 10
  planets of 0046101B and the guest 6 (lane 7, GOG 2016, 2026-10-23). Not found: which draw still
  differs (another generator object, `rand()`, or state such as star +0x0C = play minutes, set right
  before the generation, or the empire's state read by 0xC309F0). `coop_space_jump.py` prints "same" or
  "DIFFERENT planets" without failing. A sure fix: the host sends the planet records of a newly
  generated star (or the guest asks for them before entering).
* 2026-10-30 (fix/w13-space): FIXED. The draw that differed: a first load of the star's species
  profile inside RequirePlanetsForStar drew on the seeded generator (docs/re/space.md#space-seed-profile).
  Test `coop_space_seed_profile.py`. Left open: `GenerateRandomName` draws stay on the global
  generator, so planet names may still differ (not compared).
* Ticket: BUG-0185.

## Civilization: single vehicle sync outliers of 20-27 m

* `play_civ.py` sessions: p90 of the vehicle position error 0.9-1.5 m, but the maximum of ~2500
  samples was 22-27 m in three sessions (one sample each). Not traced yet: candidates are a guest
  mirror bound to a nearby local vehicle of the same kind right after a purchase (the 25 m bind
  radius in guest_state) or the velocity estimate around a capture caption pause. Reproduce:
  `SPORE_LANE=N python3 tools/tests/play_civ.py --minutes 10 --seed 9` (it prints the outliers):
  `v13 22.7 m host (-497, 27, 66) guest (-493, 45, 79)` three samples in a row, an NPC vehicle on
  the far side of the planet; not seen on player vehicles.
* 2026-10-28 (fix/w2-civ): seed 9 again on lane 7 (GOG 2024): n=2430, p90 0.34 m, max 17.4 m
  (`v2`, one sample). Both candidates are being removed by other fixes: the receive-time velocity
  estimate (BUG-0122, fix/w2-net) and the guest's own NPC AI vehicles that could be bound as a
  mirror (BUG-0188, fix/w2-civ: one of two such spawns was bound, not killed, in
  `coop_civ_ai_spawn.py --nofix`). Re-measure after both are merged.
  2026-10-28 (fix/w2-net): BUG-0122 removed one candidate, the velocity from the arrival time
  (one late packet put a mirror 22 units ahead at 100 u/s); the snapshots now carry the host's
  time. Not re-measured with play_civ.py yet.
* 2026-10-28 (fix/w2-civ), with both fixes merged: seed 9 gave p90 0.15 m, max 17.4 m, and the max
  is a standing vehicle (v2) with the same ~17 m offset at the same place in both seed 9 runs: a
  different cause, open (details in the ticket).
* Ticket: BUG-0186.

## Civilization: no building placement through the city planner in tests

* In `civ_npc` (a new game) the planner's house / factory / entertainment have no design yet; a
  click on a tile opens the building editor (co-op vote). The bots only open and close the planner;
  guest buildings are tested through `coop.civ build` (coop_civ.py). A fixture with designs (or a
  bot that makes one in the editor) is needed.
* 2026-11-08 (fix/w46-g4b-coverage): FIXED: `coop_civ_planner_build.py` (suite `civ_planner_build`) gives the
  player civ the NPC cities' house design (`coop.civ bdesign`), then the guest drags the house tile onto a plot
  with real mouse input; the host's game has the house, the money fell on both (docs/re/civ.md#civ-planner-palette-runtime).
* Ticket: BUG-0189.

## coop_sync.py space: the ships' p90 sits near its 10 m limit

* 2026-10-23, 4 runs: ships p90 7.4-10.6 m (one run over the limit), single samples up to 690 m.
  Ships fly fast and the test reads host and guest one after the other, so most of it is the time
  between the two reads plus the interpolation delay; the 690 m sample is the first sample after the start:
  the host's new ship still stands at its default spot (0, 0, 699) for that moment (play_space.py
  saw one 412 m sample in 2 h). The p90 of real play is
  1.2-8.3 m (docs/stability/space.md). Since then the test compares the guest with the host's path between
  its two reads (the guest is read in between); if it still fails, look at the samples, not at the limit.
* Ticket: BUG-0190.

## Space tests on the new `space` fixture (Madas): two flaky runs seen (lane 6, 2026-10-23)

* `coop_space_rescue.py` round 1 failed once: the host had flown ~550 m off with 2.5 s of W and came
  back too late (repair 1.0 of 2.0 s when the 20 s ran out); round 2 then started 1330 m apart. Passed
  in the next run and on the base branch. The ship of the new fixture is faster: a shorter flight off
  would make it stable.
* `coop_space_death.py` failed once in the forced-jump step: after the OK the ship stayed dead for 47 s
  and the guard "respawn caption without a planet" did not fire (0), so the respawn caption had ended
  some other way; passed in the next run and on the base branch.
* 2026-11-04 (fix/w42-space-play): coop_space_rescue.py flies off in 0.3 s pulses until the repair distance is
  120 m (at most 2.5 s), not 2.5 s of W at once.
* Ticket: BUG-0193.

## Space map: a guest's colonies last only until it rejoins

* Every player flies in a copy of the host's save: a colony the guest founds exists only in the
  guest's running game. When the guest leaves and joins again it loads the host's world and the
  colony is gone (`coop_space_map.py` checks exactly this). The host's own colonies survive (they
  are in the save the guests get). Shared colony ownership is not done (docs/re/space.md 5.3).
* The names of stars nobody named differ between the copies (docs/re/space.md 13.1): the roster
  sends the owner's names, the map shows mine for stars without a roster name.
* The test colony is founded with `coop.space map colonize` (the tool's effect without the aiming
  check): the real aiming refused every planet of the `space` fixture but the home planet ("Can't use
  in this system", "Colonies must be placed near spice"). A fixture with a planet with spice
  geysers would let the test aim like a player.
* The map is overlay text (a ring of dots, a name tag), not the game's own star marks; tags are not
  hidden behind the game's own galaxy panels (the star info card), only under the pause menu, the
  co-op window, comm screens and cinematics.
* 2026-11-04 (fix/w42-space-life): the rejoin is fixed (BUG-0195, `space.keep_colonies`, test
  space_colony_rejoin): the host keeps a guest's own colonies and gives them back when it rejoins. Still open: a
  host that restarts its game keeps nothing (memory only), the colony comes back with one city and no stored
  spice, the list is keyed by the player's name.
* Ticket: BUG-0195.

## Not covered by tests yet

* Tribe: duet and healer bonus in real play (play_tribe.py plays real raids since 2026-10-23:
  pincer, the chief's aura and rescues happen there; the fixture's tribe has no instruments and
  no healer tool, so a social click on another tribe's hut is a food gift, CitizenAction 9, and
  nobody can heal: a fixture of a later tribe save is needed). Civilization: the religious role
  and trade in real play (play_civ.py plays military vehicles: the military role and joint sieges
  by real vehicles are covered). Space: raids and missions (no live mission in
  the fixture), spice trading with NPC stores (selling to a partner colony is covered by coop_space_trade.py), terraforming with the tools, buying in the city planner (the bot
  opens and closes it only).
* 2026-11-08 (fix/w46-g4b-coverage): healer bonus `tribe_healer` (found and fixed BUG-0745), NPC spice store
  `space_store` (BUG-0747 open: each game its own store), Civ planner buy `civ_planner_build` (BUG-0189); the rest are
  concrete tickets: duet BUG-0748 (test tribe_duet since 2026-11-08), terraforming with a tool BUG-0749, NPC missions BUG-0750, Space colony planner
  BUG-0751.
* Ticket: BUG-0199.

## Creature stage: a crash after dying and skipping the cutscene (player report, not reproduced)

* Reddit, 2026-10-24: "in the second phase (playing alone), every time I die and skip the cutscene my
  game crashes". Build, system and SporeCoop version not known yet.
* Not reproduced on GOG 2024 under Wine (SporeCoop 0.7.2, alone with the mod loaded): 16 deaths
  through the game's damage path (`coop.team die`) with the death caption and the respawn cutscene
  skipped by Esc during the caption, clicks on the cutscene, Esc after OK and Enter spam, with frames
  from Present and from the game loop (`frames=loop`): no fault, the creature always respawned.
  Regression test: `tools/tests/coop_creature_death.py` (suite `creature_death`).
* Next: the player's `mods\logs\sporekit.log` (a crash inside the mod is logged with its module and
  address; "exception ... calls:"), the game build (GOG / Steam) and Windows or Linux.
* 2026-11-07 (fix/w46-n1-crashes, 0.7.11 N1): not reproduced on rel/0.7.11 either: alone (creature_death) and in a
  session, host and guest dying, also at 20 fps over the player network (creature_death_coop, _slow): closed as
  not-reproduced with the runs in the ticket.
* Ticket: BUG-0026.

## Creature: "he is my species from my view", "I don't see his changes" (player report 2026-10-25)

* Not reproduced on 0.7.2.2 (lane 4, `coop_creature_desync.py`, the players' order: editors, both
  games crash, the host loads its save, the guest joins again; the guest with and without own
  creations): the host showed the guest's edited creature after the editors, after a rejoin and
  after the reload. Two 0.7.2.1 causes fit the report and are fixed in 0.7.2.2: a rejoin of the
  guest into a host that kept running did not apply the guest's creation again (writing its
  package failed: the host's puppet of the guest fell back to the host's own species, `modes.cpp`
  `creature_spawn`), and a new creation sent before it was on disk went out without its records
  (unknown on the host: the same fallback until the next send).
* ~ The guest's crash at 14:13 (the host's crash ended the session; fixed on fix/crash-reports-0725)
  may have come while the guest was in its own editor: an edit not saved by "done" is lost, and a
  guest without own creations then plays the world's species again, which the host shows as its own.
* Still so: a puppet whose player's creation cannot be used here (no records and an unknown key)
  is built from the local avatar's species, without any notice.
* Ticket: BUG-0011.

## Creature: "Game puts me underground after I use Alt + Enter" (player report 2026-10-25, not reproduced)

* The host (Windows, AMD GPU driver AMDXN32.DLL, SporeCoop 0.7.2.3) after Alt+Enter to fullscreen.
  Its two crashes the same day were Alt+Shift+Enter (the game's "next display adapter" key, a game
  bug, fixed: docs/re/graphics.md 3), so Shift was likely held on some of the Alt+Enter presses.
* Not reproduced under Wine/DXVK (lane 2, `coop_alt_enter.py` and by hand): every Alt+Enter is one
  device Reset, the avatar's height over the terrain (`coop.avatar` `above=`) stays 0.0 while it
  walks, the ground radius under it does not change. The game puts a creature below the terrain back
  on it within a frame, so a fix that lifts the avatar would do nothing: on that machine the terrain
  is most likely drawn higher than its collision height after the Reset (the terrain redraws on
  message 0x44EDD9C). SporeCoop does not move the local avatar.
* Next: the player's `mods\logs\sporekit.log` around the toggle ("device Reset -> 0x..." lines:
  how many, which result), a screenshot, whether saving and loading again (or leaving to the galaxy
  and back) fixes it, and whether it happens with SporeCoop removed. Until then: set fullscreen in
  the game's options before loading a planet instead of using Alt+Enter in game.
* Ticket: BUG-0013.

## Creature: the host's own creations on the guest, what is still open (2026-10-25)

* Since fix/nest-species a guest builds the host's NPCs of the host's own creations from the host's
  records under a key of its own (0x7D......, docs/re/creature.md 15). The host's world on the guest
  still names them by the host's key, which is the guest's own creation there: a card the guest's
  game makes from a nest (not from a creature) shows the guest's creation's name (with the host's
  relation). Rewriting the save to the guest's key lost those herds at the load and crashed the
  pack panel (section 15 there). Both players need this version: an older host sends nothing (the
  guest shows its own creation of the key, as before), an older guest drops kind 5.
* Not checked: a real nest (with an archetype) of a host creation on the guest (the fixture planet
  has Maxis species only).
* Ticket: BUG-0200.
* FIXED (2026-11-07, fix/w46-p4-creature, unreleased): the guest's species manager answers for the host's keys with
  the host's creation (`creations.host_key_alias`, docs/re/creations.md#creations-species-map); nests and their cards
  of the host's creations show the host's creature. `tools/lab.py run nest_species`.

## All stages: 138 bugs from the code review of main 563f72d (2026-10-27, claude/clever-fermi-h57l81)
<a id="issue-code-review-2026-10-27"></a>

Two read-only reviews of main at 563f72d (round 1 per area, round 2 per cross-cutting concern
with independent verification) found these bugs. None was checked in the running game yet.
Each line is one open ticket: what happens, how to reproduce it, what is known (confidence), the
suggested fix and the planned test are in the ticket and in its GitHub issue. The tracking issue
WoodyWizard/SporeCoop#82 orders them by priority. When a fix lands, its line goes (the ticket
keeps the history).

**All stages (netcode, core, UI, SporeKit, updater, tools, tests, docs)**

* BUG-0033 (#11, bug): leaving, re-hosting and hot reload each clean up a different subset of the co-op state.
* BUG-0035 (#13, bug): a received world can move and overwrite the save slot the guest is playing (auto_load_world=0)
* BUG-0034 (#12, desync): one reliable message bigger than a packet stalls all reliable traffic and floods empty packets.
* BUG-0056 (#34, bug): a stack overflow ends the game without a crash report.
* BUG-0053 (#31, bug): partner's puppet freezes when the sender's millisecond clock wraps (49.7 days uptime)
* BUG-0057 (#35, tooling): tickets.py new reuses ticket ids of branches whose worktree is gone.
* BUG-0062 (#40, tooling): tickets.py new --private in a worktree writes to that worktree's out/ and the ticket is lost.
* BUG-0068 (#46, test): twoinst Monitor reads the wrong game log in worktrees, world loads over 10 s become FROZE.
* BUG-0073 (#51, tooling): a lab test that FAILs and then passes on retry counts as passed.
* BUG-0074 (#52, bug): after leaving a session, the game quits to the menu and loads the old host world once the editor closes.
* BUG-0076 (#54, desync): a new player is shown with the creature or ship of the player who had their id before.
* BUG-0096 (#74, test): coop.vote editor submits the editor request inside Present, a path the real game never takes.
* BUG-0097 (#75, tooling): release job does not check tag against COOP_VERSION, and notes for vX.Y.Z take every X.Y.Z.N section.
* BUG-0101 (#79, tooling): spore.sh kill SIGKILLs half-dead SporeApp processes of every lane, not only its own.
* BUG-0102 (#80, tooling): spore.sh fixture restore with profile "-" deletes the player's own saves.
* BUG-0103 (#81, tooling): more places that can kill the owner's own Spore on lane 1 (BUG-0025)
* BUG-0100 (#78, tooling): a test that prints RESULT: SKIP is counted as passed by the lab.
* BUG-0105 (#84, bug): a received world is loaded even when writing its files failed (disk full, locked or read-only file)
* BUG-0106 (#85, bug): shared money can be spent twice in one round trip, and Civ/Space money goes negative.
* BUG-0112 (#91, bug): with 2+ guests waiting for the world, the host posts one save per guest in the same frame.
* BUG-0109 (#88, desync): with 3+ players a departed player's last state arrives after PLAYER_LEAVE and leaves a ghost partner.
* BUG-0116 (#95, test): the required fix switch `coop.fix NAME off` does not exist, and several 0.7.2.x fixes have no switch.
* BUG-0124 (#103, test): a fixture that lacks its facts never fails the test (check_fixture result ignored)
* BUG-0130 (#109, bug): a guest in another world gets the host's DNA, NPCs, tribe and cells applied to its own game, which is then saved.
* BUG-0133 (#112, desync): after the latency rises, partners and NPCs move in steps for about 50 s.
* BUG-0135 (#114, test): coop_team.py checks the joint-hunt bonus only by a mod counter, never the extra damage on the NPC.
* BUG-0134 (#113, tooling): new_stage_game.py --npc-cities uses GOG 2016-only symbols, and 0xAE3A80 has two contradicting signatures.
* BUG-0137 (#116, bug): crash dumps, reports and report zips (up to 24 MB each) pile up in mods\logs and are never removed.
* BUG-0142 (#121, bug): a Cyrillic or CJK player name becomes "????" after a restart, and a name typed into coop.ini by hand is garbled.
* BUG-0143 (#122, bug): 43 game symbols the code uses (several hooked) have no checked signature on any build.
* BUG-0202 (crash): making a hook while another thread runs the first bytes of the hooked function can crash that thread (hot reload re-hooks RandomInt).
* BUG-0138 (#117, bug): a pasted host address with a leading space fails as "cannot resolve", and a wrong port is silently accepted.
* BUG-0144 (#123, bug): the netcode message table lists PING/PONG, a mod version and fields the protocol does not send.
* BUG-0152 (#131, test): most 3-4 player gameplay paths have no test, and coop_multi runs in no lab suite.
* BUG-0205 (bug): host in an editor or a loading screen: Cell mirrors freeze (cellsync has no host-away state, also not for the main menu). The goal reward part is fixed and the Creature side counts an editor or a load as away since fix/w4-census (not proven in game, see the ticket).
* BUG-0153 (#132, bug): known-issues.md has a merge-damaged entry, stale "fixed" and outdated entries, and no ticket ids.
* BUG-0162 (#141, test): hot reload and every 3-4 player test are outside the lab suites, so they never run.
* BUG-0156 (#135, test): test profiles redirect only AppData, so tests on lane 1 can write into the owner's own Documents (My Spore Creations)
* BUG-0158 (#137, bug): the triage-crash skill and tools/crash_triage.py are referenced but do not exist.
* BUG-0165 (#144, bug): INSTALL check line, README latest version and stability-report lane count are out of date.

**Creature**

* BUG-0119 (#98, bug): after a load the guest may keep the host's species, or get SetSpecies on a world still loading (avatar pointer used as world identity)
* BUG-0125 (#104, bug): a guest that rejoins while the host is paused sees no animals near it.
* BUG-0256 (crash, caught): a guest that rejoins and loads a host save written while its puppet existed faults every frame in Herd_Update (cCreatureAnimal::Update+0xAA2) after the stray removal. Fixed on fix/w9-creature (savestrip.pending, npc.herd_nulls).

**Tribe**

* BUG-0067 (#45, bug): chiefs stay 1.3x big after the session ends, and the epic creature state survives a leave or a load.
* BUG-0121 (#100, bug): every co-op epic creature leaves a mod-made herd in the world, and a live epic can go into the host's save.
* BUG-0146 (#125, bug): a member of an NPC tribe counts as a second player hitting the epic creature (80 food instead of 30)

**Tribe, Civ**

* BUG-0075 (#53, bug): gifts can go to a player who is not there, and with 3+ players the Give button only reaches one player.

**Civ**

* BUG-0031 (#9, bug): vehicles of a player who left stay theirs, nobody can order them, and captured cities can go to them.
* BUG-0117 (#96, bug): a second superweapon request changes the weapon and target of the vote already running.
* BUG-0161 (#140, bug): the "under attack" / "being converted" city beacons probably start with an empty box instead of the swords or cross symbol.

**Space, Cell**

* BUG-0131 (#110, bug): a disabled, knocked-out, dead or frozen partner counts as the partner who rescues you.
**Space**

* BUG-0046 (#24, bug): armada contract starts a second raid when the host comes back, and the old raid decides the wave.
* BUG-0063 (#41, bug): flying to a partner who is in the galaxy view costs energy, can damage the ship and works while disabled.
* BUG-0072 (#50, bug): with 3 or more players the "Jump to" button fails, and the jump message names the wrong player.
* BUG-0090 (#68, bug): galaxy map name tags react to mouse clicks in other windows.
* BUG-0111 (#90, bug): the guest sees an empire's defender ships twice, because any UfoType 6 ship counts as "our puppet".
* BUG-0123 (#102, bug): planet seeding flags are shared by all threads, so another thread can switch the seeding off.
* BUG-0126 (#105, bug): coop.space empire contact leaks one x87 register per call (ApplyRelationship called as void)
* BUG-0136 (#115, bug): a won raid on a partner's colony can count as aborted, so the owner's raid is never completed.
* BUG-0145 (#124, bug): with swapped mouse buttons, a click on a partner tag does nothing and a camera drag flies the ship.

**Installer**

None open (BUG-0077, BUG-0080, BUG-0094 and BUG-0139 fixed on fix/w4-installer).

## Co-op window: a host on the network with two addresses is listed twice (2026-10-28, fix/rel-flaky)
<a id="issue-lan-host-twice"></a>

* What happens: under "Games on your network" a host whose PC has two addresses on the network
  (cable and Wi-Fi) shows up in two rows, one per address. Both rows join the same game.
* Reproduce: lab runs with several lanes on the lab PC (wired and Wi-Fi address):
  out/lab/20261028-043811/ui_status.log lists every other lane's host at 192.168.1.113 and at
  192.168.1.138.
* Known: `net::Discovery::on_reply` keeps one entry per address and port; the discovery answer has
  no host or session id to merge them by.
* Not checked: two separate PCs.
* Ticket: BUG-0210.
* 2026-10-30 (fix/w13-net): fixed (switch `coop.fix net.lan_dedup`): the LAN answer carries a game
  id, one row per id; a host of 0.7.3.1 or older (no id) is still listed once per address.

## Space trade: an owed refund can be paid into another game (BUG-0225, fixed on fix/w9-space)
Fixed (unreleased): owed trade and spice refunds go by the Space world and its save file
(docs/re/space.md#space-owed-refund-identity). Left: a save that fails to write is still taken as
saved (the game's SaveGame reports nothing), and the owed queue is memory only (a hot reload or a
game restart drops it).
* Ticket: BUG-0225.
## Cell: a guest may bite one NPC more often than the host can (2026-10-28, fix/w5-cell)
<a id="issue-cell-guest-bite-lock"></a>

* What happens: after a bite of the host's own cell the game does not let the same NPC be hurt
  again for a moment (a lock). A guest's bite is applied by the host as an hp change and sets no
  lock, so a guest biting fast may take hp more often than the host.
* Reproduce: not measured. Host `coop.pool kill c<key> hit` twice within 0.5 s, then the guest the
  same, and compare the hp the host's game lost.
* Known: Bite sets +0x178 on both cells before DamageCell; DamageCell refuses while the victim's
  +0x17C or +0x111 is set (docs/re/cell.md#cell-damage-gate). Who sets +0x17C and who clears the
  locks is open. The cell type and AI type part of the gate is fixed (BUG-0240,
  docs/re/cell.md#cell-ko-grace).
* Not checked: whether the guest's own collision code starts bites faster than the host's.
* Next steps: measure the lock bytes per frame after a host bite; making a guest bite take the
  game's own path (DamageCell on the host with the puppet as attacker) is a separate design.
* Ticket: BUG-0240 (the lock part left open there).

## Space: one caught fault in the game's UI code while a guest loads a shared world (2026-10-29, fix/w6-campaign2)

* What happens: right after the load of a shared Space world (the campaign's jump to the space
  fixture) a guest caught `0xC0000005 at 0x00000065` from the game's UI code (0x0095904B, near
  UTFWin::Image / UILayout). The game handled it and played on; seen once in three campaigns.
* Reproduce: not reproduced. Lab 20261029-093233 campaign#2, out/lane4/campaign/20261029-093248.
* Contained (2026-10-30, fix/w9-space): the window manager's modal window was a destroyed object;
  a guard now drops such a window before a mouse message uses it (`game.dead_modal`,
  docs/re/space.md#space-owed-refund-identity). Still open: which game window it was and why the
  game destroyed it without PopModal (the guard logs "the window manager's modal window ... was
  destroyed" when it happens again).
* Ticket: BUG-0270.

## Tests: the smoke test `select` sometimes finds the partner off the screen (2026-10-29, fix/w6-cell)
<a id="issue-select-partner-off-screen"></a>

* What happens: `coop_select.py` fails with "the partner is on the screen (point 0 X Y)": the
  partner projects outside the 1440x1080 window (x 1859, 2395, 4078, -151).
* Reproduce: `tools/lab.py run select --lane 4 --repeat 3`, about 1 in 3 (lab 20261029-121511,
  20261029-121818, also with `SPORE_FIX_OFF=core.stale_local`).
* Known: older than BUG-0271's change (lab history 20261027-230552, 20261028-011940).
* Not checked: where the partner stands relative to the camera at that moment.
* Next steps: wait until the partner is on the screen (or turn the camera) before clicking.
* Ticket: BUG-0272.

## Four-player campaign: findings of the final run (2026-10-29, main)

Lab 20261029-122937 (4 players, three full games, three Cell -> Creature games; no crash, no fault).
All fixed in wave 7: the lost "I'm ready" clicks under a caption (BUG-0273), the proxy of a pooled
host NPC (BUG-0274; what is left: [the entry below](#issue-npcs-only-around-host), BUG-0280), the
3rd and 4th players' false desyncs (BUG-0275, the check; BUG-0281 and BUG-0282 are what the
per-player measurement found), the stale world share right after a stage change (BUG-0276).
Reproduce a full game: `tools/lab.py run campaign --lane N` (about 85 min) or `campaign_short` (9 min).

## Creature: NPCs live only around the host; a guest far from it sees an empty world (2026-10-29, fix/w7-npc)
<a id="issue-npcs-only-around-host"></a>

* What happens: the host's game puts every NPC farther than about 150-200 m from the host's own
  avatar back into its creature pool, also the ones right next to a guest. The guest then sees no
  NPCs there, and a nest that misses a member spawns it again and the game pools it again 1-3 s
  later: on the guest a family member appears at the nest and vanishes every 3-6 s (a new net id
  each time).
* Reproduce: creature fixture, the guest at the nest, the host 300 m away (`coop_npc_pooled.py`
  does it; its "matched proxies" stop while the host stands far away).
* Known: observed on lane 4 (2026-10-29), docs/re/creature.md#creature-npc-pool-cull. The cull
  distance and the game function were not looked up.
* Not checked: whether the guests could keep the NPCs of their own area (their game runs them
  while the host is away) or the host's game can be made to keep creatures around the puppets.
* Ticket: BUG-0280.
* Fixed (2026-10-30, fix/w9-creature, `npc.view_centres`): the cull is the game's relevance pass
  around the local camera (docs/re/creature.md#creature-view-centres); the host now adds a sphere
  per partner, in Creature and (npc.view_centres_tribe) Tribe; in Tribe the host also sends a guest
  the animals around its pointer (BUG-0291, npc.rts_views). Still open: the herds' brain range
  filter uses the host's brain level (matters for Rivals); Civ is not covered.

## Creature: an NPC proxy next to a guest's avatar stays ~4 m off (2026-10-29, fix/w7-sync)

* One host NPC standing 3-5 m from the guests' avatars was 3.8-4.3 m from its interpolation target
  on every guest at once (`coop.npc list` on a guest: `err=4.33`). Likely pushed by the guest's own
  avatar (inferred). Reproduce: `SPORE_LANE=N python3 tools/tests/coop_sync_multi.py --fixture
  creature --rounds 45` and `coop.npc list` on a guest. Ticket: BUG-0281.
* Not reproduced (2026-10-30, fix/w9-creature): with 2 players a guest's avatar 0.3-3 m beside
  a standing host NPC did not push its proxy (0.1-0.6 m off); a 4-player measurement showed large
  errors only for moving NPCs in a fight (2-19 m on 1-3 guests).
* Checked again (2026-10-30, fix/w13-creature, lane 5, docs/re/creature.md#creature-proxy-guest-side):
  standing NPCs next to a 15 fps guest's avatar stayed within 0.5 m; two NPCs running side by side
  at 4 m/s were p90 6.2 m off on a 15 fps guest without `npc.trail` and 3.1-3.4 m with it (Tribe
  0.7-0.95 m): Creature proxies of that species hardly walk by themselves. Measure:
  `SPORE_LANE=N DASH_FIXTURE=creature python3 tools/tests/coop_tribe_npc_dash.py`.
* Fixed (2026-10-30, fix/w14-creature, `npc.kinematic`): the proxies of running NPCs did not walk (a
  walk order every 0.1 s restarts the walk); they now follow the host's path (p90 0.3 m at 15 fps,
  docs/re/creature.md#creature-kinematic-proxies). Standing NPCs 4 m off were never reproduced.

## Cell: a guest's mirrors trail the host's cells at a low frame rate (2026-10-29, fix/w7-sync)

* At 15 fps (`frame.limit 66`) 283 of 13165 compared cells were 1.2-2.3 m behind the host's (about
  0.65 s of their way), at 30 fps 2, at 65 fps 1. Reproduce: `FPSLIM=Carol:66 SPORE_LANE=N python3
  tools/tests/coop_sync_multi.py --fixture cell --rounds 25`. Ticket: BUG-0282.
* 2026-10-30 (fix/w9-cell-food): the 4-player campaign's "Bob:c:2.2" (BUG-0289) was not this: Bob's
  pause menu was open (no simulation, mirrors moved only by the 3 m jumps). The campaign check now
  skips a paused guest.
* 2026-10-30 (fix/w13-cell): not reproduced on 5d7f20e (2 players at 15 fps: 0 of 16 616 cells over
  1.2 m; 4 players at 15 / 30 fps after level-ups: p90 <= 0.05 m). BUG-0282 is not-reproduced, guard
  test `cell_lowfps`.

## Tribe: a handled game fault in a citizen's walk while the stage is left (2026-10-29, 4-player campaign)
<a id="issue-tribe-leave-hears-fault"></a>

* What happens: in the frame the host's Tribe stage is left for the galaxy menu, the game faults in
  `CreatureHearsTarget+0x463` (0x00C0DB23, read of +0x3C of null) under
  `cCreatureCitizen::DoAction > cCreatureBase::WalkTo`, and its own handler goes on. The handler
  unwinds past the menu's player reset; the next load from the menu crashed until BUG-0284.
* Reproduce: not reproduced; seen once (lab campaign 20261029-174717, lane 7, 4 players, after 30
  min of tribe with raids and an epic creature).
* Known: docs/re/space.md#space-menu-player-reset (what the unwind skips).
* Not checked: which object is null; whether a mod object is involved; what else of the menu
  reset (0xB32C30) is skipped besides the player record.
* Next steps: probe 0xC0DB10 during `coop_tribe_*` leaves to the menu with 4 players.
* Update (2026-10-30, fix/w9-tribe): the null object is the citizen's own `+0xB54`, released by its
  cleanup 0xC1CA40; the game updates it once more through a handler that runs only when the mode is
  no longer Tribe (0xD673B0 -> 0xACA2A0 -> 0xD57680 -> WalkTo -> 0xC0DB10). No coop.dll frame in the
  chain; members spawned by `coop.tribe spawn` have +0xB54 and 4 leaves with 28 of them caught no
  fault (lane 8). The co-op epic destroyed by the quit's save is an animal (another branch).
  docs/re/tribe.md#tribe-leave-walk-fault. Still not reproduced; no fix. Its consequence is
  contained by BUG-0284 (world.menu_player).
* Update (2026-10-30, fix/w13-tribe-civ): seen a second time (BUG-0310, campaign#3 of lab
  20261030-104149): the next load from the menu then faulted in the space graphics and never ended.
  Guarded since (`tribe.leave_walk`: a cleaned-up citizen is not checked for a new walk); the
  stand-in test `tribe_leave_walk` reproduces fault and freeze with the guard off. Which citizen the
  game cleaned up before its action ended is still not known (docs/re/tribe.md#tribe-offstage-action).
* Ticket: BUG-0285
## Space: guests' ships go down to the home planet after the first world share (2026-10-29, fix/w8-stuck)
<a id="issue-space-share-first-frame"></a>

* What happens: after Civ -> Space with four players the host leaves its home planet; the guests
  load its world into the solar system and 2 s later their ships are on the home planet, apart from
  the host, until they rejoin (lab 20261029-174717 campaign#2).
* Reproduce: `tools/lab.py run campaign_space --lane N --repeat 2` with
  `SPORE_FIX_OFF=world.share_settle_reset`; not reproduced so far (the save must land in the first
  frames of the solar system).
* Known: the save was posted 9 ms after the host reached the system
  ([space.md](../re/space.md#space-share-save-at-context-change)); the share save now waits 2 s after
  every place change (`world.share_settle_reset`). Inferred, not proven, that this was the cause.
* Next steps: if it is seen again with the fix in, the "saving for the share" line of the host's log
  says how long the host had been in the system.
* Ticket: BUG-0287.
## Wine: other programs of the same prefix can still collide with the address lookup (2026-10-29, fix/w8-adapters)
<a id="issue-wine-nsi-other-callers"></a>

* SporeCoop no longer calls iphlpapi under Wine (BUG-0286), but Wine's own code inside the game
  (ws2_32 `gethostbyname` of the own host name, winhttp proxy detection) and an older SporeCoop in
  the same prefix still use Wine's nsi device. Seen only with several games in one
  bottle (lab). Reproduce the collision: two games of a lane, `coop.fix core.adapters off` on both,
  `coop.adapters stress 300` on both at once. Ticket: BUG-0286.

## Cell: a guest's cell position became NaN, then a crash in PopulateTile (2026-10-30, fix/w9-cell-food)
<a id="issue-cell-guest-nan-populate"></a>

* What happens: once in four `cell_new_game` runs the guest's own cell position became NaN after a
  handled fault at PopulateTile+0x8A (0xE7C74A); its game crashed there at the next level change.
* Reproduce: `tools/lab.py run cell_new_game --lane N` (seen in lab 20261030-012925 only).
* Known: a NaN view point gives PopulateTiles a garbage tile range (inferred to be the consequence,
  not the cause). The host had no fault.
* Not checked: where the NaN comes from; whether main has it.
* Guarded (2026-10-30, fix/w9-cell-food, `pool.finite_state`): non-finite cell poses are not sent or
  mirrored and non-finite positions are no view centres; not reproduced since (15 runs). If a log
  shows "our own cell's position is not finite" or "pose that is not finite", reopen with it.
* Ticket: BUG-0292.
## Tribe: guests miss host objects while the host's tribe is knocked out (2026-10-30, fix/w9-tribe)
<a id="issue-tribe-coverage-before-bounce"></a>

* What happens: in the 4-player campaign (lab 20261029-203821 campaign#2) two guests had less than
  85 % of the host's objects at two checks (21:07:27 and 21:07:57 lab clock), while the host's
  player tribe was being knocked out (members 13 -> 5, then the game-over caption's cinematic).
* Reproduce: not reproduced apart from the part after the bounce back (BUG-0288, fixed).
* Known: the guests' mirror counts followed the host's member counts in the 30 s trace lines; the
  coverage check counts the host's members (t) and the host's animals within 90 m of the guest's
  pointer (n). Which kind was missing is not logged. Candidates: a new member of the host (born or
  saved) refused by the guest's BUG-0172 guard while every mirror was dead (fixed by
  `tribe.mirror_out`), or animals near a guest's pointer far from the village (BUG-0291).
* Next steps: the campaign's coverage finding now names the missing keys per kind; read them in the
  next 4-player campaign.
* Ticket: BUG-0288 (fixed part), BUG-0291

## Cell, 4 players at high levels: the partners' areas are thinner than the host's (2026-10-30, fix/w10-cell-4p)
<a id="issue-cell-4p-budget"></a>

* What happens: with four players apart at level 4 the host already holds 1000-1400 cells, so the
  cell budget (BUG-0295: partner tiles populated only below 1100 host cells, its screen below 1300, the game's collision
  step holds ~2048) leaves part of the partners' new tiles empty until cells die or the host's
  area shrinks. Since bea15ec every player's screen (the host's too) is filled first, up to 1300
  cells, and the rings around the screens only below 1100: food appears at the edge of a screen a few
  frames late when the host's pool is busy. Seen in `cell_4p` (lab 20261030-052856):
  542 tile populations postponed, 99 done later; the far guests still had 185-322 host cells within
  60 m, but food on a screen was sometimes 0.
* Reproduce: `SPORE_LANE=2 python3 tools/tests/coop_cell_4p.py`, read `starved=` and `fed=` in the
  host's `coop.pool`.
* Known: docs/re/cell.md#cell-broadphase-cap. A fair split (each centre's own share of the budget,
  shedding cells around the centre that holds the most) would need cells destroyed by us on the
  host, not done.
* Not checked: Rivals (0.8) with every player far away at level 5.
* Next steps: per-centre shares before Rivals (docs/11-rivals.md).
* Ticket: BUG-0295

## Cell: a guest's own cell becomes NaN without a NaN mirror (2026-10-30, fix/w10-cell-4p)
<a id="issue-cell-own-nan"></a>

* What happens: once in a 4-player campaign_short (lab 20261030-053709, guest Bob, level 4, 900
  mirrors, none of them NaN) the guest's own cell position became NaN. Before BUG-0299's guard its
  game then faulted in PopulateTiles and crashed at the next level-up; with the guard the cell is
  put back at its last finite position.
* Reproduce: not reproduced on purpose; `coop.pool nanself` (tests) makes the state
  (`coop_cell_nan.py`).
* Known: docs/re/cell.md#cell-broadphase-cap (end). BUG-0292's guard (no NaN mirror) did not catch it.
* Not checked: the soft-body step with hundreds of overlapping mirrors (the guest's steering of
  mirror particles, cellsync guest_tick) as the source.
* Next steps: log the own cell's particles and the nearest mirrors on the first NaN frame.
* Ticket: BUG-0299

## Tribe, 4 players: one animal stands ~4 m off on every guest at once (2026-10-30, fix/w11-finale)
<a id="issue-tribe-npc-4m"></a>

* What happens: the campaign's sync check finds one host animal 3.4-4.4 m off on all three guests at
  once for a minute or more; with few animals near the guests two such objects make a [desync]
  finding (lab 20261030-075052 campaign#3, n212).
* Reproduce: `SPORE_LANE=N python3 tools/tests/coop_sync_multi.py --fixture tribe --rounds 30 --jsonl x.jsonl`
  (an animal off by 4-5 m on two guests in the same round, about once in 30 rounds).
* Known: not caused by the view centres merged on 2026-10-30: the same rate with
  `SPORE_FIX_OFF=npc.rts_views,npc.view_centres_tribe` (2.2 % vs 2.6 % of animals over 1.5 m). The
  same pattern as BUG-0281 in the Creature stage.
* Not checked: the proxy's own error (`coop.npc list` err=) and the host animal's speed at that moment.
* FIXED (2026-10-30, fix/w12-tribe-npc): the proxies of a running herd push each other off the path
  on a guest and never run faster than the animal, so one trailed 2-4 m on every guest
  (docs/re/tribe.md#tribe-animal-proxy-trail). A proxy 1.5 m off for 0.5 s is put on its path and
  held there for 1 s (`npc.trail`). Test: `tribe_npc_dash`.
* Ticket: BUG-0305.

## Cell, 4 players: a guest's own cell goes NaN again and again, then its game slows down and drains memory (2026-10-30, fix/w12-cell-fault)
<a id="issue-cell-nan-repeat"></a>

* What happens: lab 20261030-104149 campaign#2, guest Carol (3rd player, 900 mirrors, far from the
  host): the own cell NaN 26 times in 6 minutes despite BUG-0299's heal, the mirror count swings
  900 / 300 / 40, fps 26 -> 1-3, free address space 3502 -> 1427 MB. See
  #issue-cell-own-nan for the NaN itself.
* Reproduce: not on purpose; a 4-player `campaign` (Cell, level 4) on a loaded machine showed it.
  The repetition is reproduced and fixed (`cell.nan_heal_all`, cell_nan_all): the old heal left
  NaN matrices / rest offsets that made the position NaN again (docs/re/cell.md#cell-nan-fields).
* Still open: what makes the first NaN (the own_probe log lines name the step) and what drains the
  address space (not the mirror churn, not the NaN state: cell_churn and cell_nan_all measured 0 MB).
* 2026-11-06 (fix/w45-cell): one natural case logged: a 2-player guest's level-up (lab 20261105-142923
  cell_new_game#1), velocity and particle velocities NaN (mask 0x104) for 17 frames, after the collisions and
  before our guest tick; its camera stayed NaN (BUG-0604, fixed by cell.camera_heal). The writer of the NaN
  velocity is still not known (docs/re/cell.md#cell-view-nan).
* 2026-11-06 (fix/w45-cell-nan): the writer found and fixed: the collision contact solver after the pair loop, fed
  an unset (non-unit) contact normal when two collision spheres share a centre (docs/re/cell.md#cell-contact-nan,
  `cell.contact_finite`). The address space drain is BUG-0621 now.
* 2026-10-30 (fix/w13-cell): the coverage loss was the jumps of the NaN heals leaving background
  cells behind until the guest's pool hit its mirror cap (BUG-0314, fixed by `cell.bg_cull`). The
  first NaN and the address space drain are still not reproduced (docs/re/cell.md#cell-bg-leftovers).
* 2026-11-06 (fix/w46-addr-space): the address space drain is BUG-0355's per-frame soft body calls on a full cell
  graphics pool (8.3 MB/min with cell.gfx_full off in a crowd of 1000 cells, 0 with it on: test
  mem_census_cell_crowd; docs/re/graphics.md#graphics-address-space), fixed in 0.7.3.2.
* Ticket: BUG-0307 (the NaN, fixed), BUG-0621 (the address space drain, fixed by BUG-0355 in 0.7.3.2)

## Cell, 4 players: two one-off faults of the 4th player (2026-10-30, fix/w12-cell-fault)
<a id="issue-cell-4th-player-faults"></a>

* A rejoined guest leaving Cell for the host's world found a corrupt heap when the cell pool was
  freed (`GeneralAllocator_FreeInternal` under `cObjectPool::_dtor` < SimUpdate+0x6ED), lab
  20261030-104149 campaign_short#3. Ticket: BUG-0308.
  Fixed (2026-11-05, fix/w45-crashes): the guest sat in its pause menu while its mirrors churned, BUG-0348's
  broadphase overflow (fixed by `cell.sap_pending` in 0.7.3.2); the path is test `cell_pause_rejoin`
  (docs/re/cell.md#cell-rejoin-paused-heap).
* A guest 6 s into Cell jumped to address 0 in UI code right after its test window was moved and its
  main thread stopped, lab 20261030-104149 campaign#1. Ticket: BUG-0309.
  CORRECTION (2026-11-01, fix/w33-null-call): not UI code; SporeKit's GetAsyncKeyState detour
  called its still-null original while the input hooks were being made (inferred from the registers;
  BUG-0398, fixed by `kit.fix hookorig`; esi = 0x78 = VK_F9, polled by coop every frame).
* Both seen once, on an overloaded machine. Reproduce: not yet.

## Civilization: the campaign's end of Civ never comes after the last city changed hands by a talk (2026-10-30, fix/w13-tribe-civ)
<a id="issue-civ-end-after-talk"></a>

* What happens: campaign_space#1 (lab 20261030-104149): every city of the planet was the players'
  (`owned_cities=10` of 10 on the host), the last one without a capture (a nation's talk was answered,
  another closed with Esc), and the game's end of Civ (spaceship editor vote) did not come in 14 min.
* Reproduce: not reproduced; `coop_campaign.py --from civ --to space` (1 of 3 runs that day).
* Known: the shortcut's "Capture of 0 city (0 of other nations listed)" is right (nothing left to
  capture), it is not blind to other nations. In passing runs the last city was a capture and the
  vote came 8 s after its cinematic.
* Not checked: whether the game ends Civ only through a capture, or the Esc closed its prompt.
* Next steps: log `coop.ui` dialogs on every player when all cities are owned and no end comes.
* Ticket: BUG-0311

## Civilization: an NPC city founded late in a session is missing on the guest for up to a minute (2026-10-30, fix/w13-tribe-civ)
<a id="issue-civ-late-npc-city"></a>

* What happens: in the last minute of a `play_civ.py --seed 9` session the guest lacked one new NPC
  city and two vehicles for 40-60 s (every audit); it caught up afterwards (`cities_caught_up=4`).
* Reproduce: `SPORE_LANE=N python3 tools/tests/play_civ.py --minutes 10 --seed 9` (1 of 3 runs).
* Known: vehicle positions of the same run were in sync (p90 0.64 m).
* Not checked: the guest's city catch-up timing, whether it was in the city planner then.
* Ticket: BUG-0319
* 2026-10-30 (fix/w13-cell): BUG-0308 got a guard (`cell.leave_guard`: none of our cell work runs on
  the pool while the stage is being left); the crash itself is still not reproduced. BUG-0309: the
  stack words are stale frames, nothing to go on (docs/re/cell.md#cell-leave-guard).
## Creature, 4 players: a guest misses one of the host's NPCs although it has the rest of its herd (2026-10-30, fix/w13-creature)
<a id="issue-proxy-not-in-world"></a>

* What happens: campaign_short (lab 20261030-060122 on fix/w10-cell-4p): for 30 s and more a guest
  lacked one NPC 90 m from it (census and sync-check), while three members of the same herd 77-84 m
  away were there. The guest's proxy list had it (states arriving), its world had no creature for it.
* Reproduce: not reproduced (2-player rejoins, guest camera far from its proxies); seen once in 4-player
  `campaign_short`.
* Known: not a range edge; the guest's relevance pass never pools proxies (`+0xB67` = 0); since
  fix/w13-creature the guest logs "the proxy's creature ... is no creature of this world any more"
  or "... has no species" and makes such a proxy again (`npc.proxy_listed`).
* Next steps: when the line shows in a campaign, follow what freed or emptied that creature.
* Ticket: BUG-0300.
## Space finale: the host's "entered with the partner" counter after a wait (2026-10-30, fix/w13-space)
<a id="issue-finale-entries-with"></a>

* `coop_space_finale.py` failed once (lab 20261030-142729, lane 9): both entered the core
  together, but the host's `entries_with` stayed 0 because it entered before the guest's "reached"
  message came (the wait flag is cleared when everybody is at the gate). Players see nothing wrong;
  the test's check reads the counter. Reproduce: run `space_finale` a few times.
* 2026-10-30 (fix/w14-space): FIXED (space.finale_waited), test `coop_space_finale_wait.py`.
* Ticket: BUG-0320.

## Space: a guest fault at 0xE98DD0 when the host's ship appears, lane 8 only (2026-10-30, fix/w13-space)
<a id="issue-space-e98dd0-lane8"></a>

* Since ~15:00 on 2026-10-30 every `space_jump` / `space_seed_profile` run on lane 8 had a caught
  guest fault `0xC0000005 at 0x00E98DD0` (labelled cPlanetGfx_Create+0x8F0; a null from a virtual
  getter in 0xE98D90, gfx/effects code) ~1.4 s after the host's ship appeared in the NPC system the
  guest had jumped to; also with main 4dbacc5 (lab 20261030-151438). Lane 9 is clean with the same
  code. Reproduce: `tools/lab.py run space_jump --lanes 1 --skip 1,2,3,4,5,6,7,9,10`.
* 2026-10-30 (fix/w14-space): FIXED. A host NPC ship model (from the host's Pollination.package)
  the guest's game lacked: docs/re/space.md#space-mirror-model. Test `coop_space_mirror_model.py`.
* Ticket: BUG-0323.

## Civilization: a guest's gift or command is refused now and then in play_civ (2026-10-30, fix/w14-tribe-civ)
<a id="issue-civ-rejected-commands"></a>

* What happens: `play_civ.py` seeds 11 and 5: 1-2 guest commands rejected by the host per 10 min, once
  a gift of one vehicle that did not reach the host.
* Reproduce: `SPORE_LANE=N python3 tools/tests/play_civ.py --minutes 10 --seed 11` (2 of 3 runs).
* Known: the host logs each rejection with its kind since fix/w14-tribe-civ.
* Not checked: which command kinds, and whether the vehicle changed owner or died first.
* Ticket: BUG-0325

## Tribe: a rejoined guest lacked 6 of the host's NPCs (2026-10-30, fix/w16-tribe)
<a id="issue-tribe-rejoin-npcs"></a>

* What happens: after a guest's rejoin in Tribe (final lab 20261030-175722 campaign_tribe#1) it had
  75 % of the host's nearby objects, 6 NPCs missing, for the last ~50 s of the play.
* Reproduce: not reproduced (3 replays of seed 612535391, `coop_tribe_rejoin_npcs.py`).
* Known: suspected window while the guest loads the host's world (docs/tickets BUG-0328). Not reproduced in 9 rejoins
  (2026-11-06, fix/w45-tribe): ticket status not-reproduced.
* Fixed (2026-11-08, fix/w46-n2-desyncs): the state it shows (a guest without proxies of NPCs the host counts as
  known) is what npc.resync (BUG-0487, 0.7.4) repairs; shown in Tribe by npc_resync_tribe (SPORE_FIX_OFF=npc.resync
  fails). Ticket status fixed (0.7.4).
* Ticket: BUG-0328

## Tribe: in a long campaign every guest shows tribe members 4-6 m off (2026-10-30, fix/w16-tribe)
<a id="issue-tribe-members-offset"></a>

* What happens: campaign#3 of labs 20261030-104149 and 20261030-175722: kind t p90 3.9-5.9 m on all
  guests at every check of tribe/play (members varying), sometimes an animal too.
* Reproduce: not reproduced with the tribe fixture (2 and 4 players, `coop.tribe spawn 12`) or the
  campaign_tribe replay; only in the full campaign's own evolved world.
* Known: the guests agree with each other; the campaign now prints the worst member's lines.
* Ticket: BUG-0329

## Creature: a guest's avatar ~14 m from where it joined (2026-10-30, fix/w17-creature)
<a id="issue-guest-avatar-drift"></a>

* What happens: in 2 of ~60 `team` runs the guest's avatar stood ~14 m from where it joined, both
  times at the same spot (-159 -471 -86 on the creature fixture), a few seconds after its own
  creature was put on it.
* Reproduce: `tools/lab.py run team --repeat 10` (cold); the log line "players N m apart before the
  regen check" with N > 5.
* Known: not the debug hit, not npc.kinematic, not the editor wait (BUG-0330 analysis).
* Ticket: BUG-0333.
* NOT REPRODUCED (2026-11-07, fix/w46-p4-creature): on rel/0.7.11 the guest no longer swaps to its newest own creation in a
  world it never played it in (BUG-0345, BUG-0638); with the swap forced (`SPORE_FIX_OFF=creations.guest_world_species`)
  16 runs (team, `tools/lab.py run guest_spot,guest_spot_swap`) kept the guest within 0.4 m. Closed as not-reproduced.
## Tribe: the village ground is up to 5 m higher or lower on the guests (2026-10-30, fix/w17-tribe)
<a id="issue-tribe-village-ground"></a>

* What happens: after the host's live Creature -> Tribe the guests (who load its save) have the ground
  around the village up to 5 m higher or lower; members and animals stand on each game's ground
  (drive.own_height, BUG-0329), so they look right, but the ground itself differs.
* Reproduce: the full campaign (cell -> tribe); not on flat ground (creature_cadian fixture).
* Ticket: BUG-0332
* FIXED (2026-11-06, fix/w45-village-ground, unreleased): the host's live render of the Tribe start's terrain stamps
  differs from the render every load gives; the host now loads its own share save after the live change
  (tribe.host_reload). docs/re/tribe.md#tribe-terrain-stamps. Reproduced on creature_cadian with ground maps
  (`tools/lab.py run tribe_village_cadian`).

## Cell: a guest's cell broadphase left ~1024 objects open (2026-10-31, fix/w20-cell)
<a id="issue-cell-sap-broken-order"></a>

* What happens: in lab 20261031-054758 campaign#1 a 4-player guest (927 cells, 900 mirrors) ended
  every broadphase sweep with ~1024 objects still open (EDX at its faults 0x3F9-0x407): more than
  its live cells, so the endpoint arrays held entries of removed objects or a broken order. That
  overran the game's open list (BUG-0337, fixed by `cell.sap_sweep`: no fault any more). The broken
  order itself may still give extra collision pairs.
* Reproduce: not reproduced (three replays of that Cell stage, seed 755764009, lanes 5 / 6: 0 left
  open, 0 duplicate entries). `coop.pool sap` shows the state; with the fix the game logs "N
  broadphase objects left open by the sweep (BUG-0337): sap: ..." when it happens.
* Known: docs/re/cell.md#cell-sap-active-list (RemoveObject marks entries by the indices stored in
  the object record; stale indices would leave entries behind; the pending sort never says equal).
* Next steps: read the logged report the next time a campaign hits it.
* Ticket: BUG-0337 (follow-up)
* CORRECTION (2026-10-31, fix/w22-cell): explained and fixed by BUG-0348: a guest in its pause menu
  kept creating mirrors, the broadphase's pending arrays overflowed (docs/re/cell.md#cell-sap-pending).

## Cell: a guest faults at 0x00E4E384 next to a pack of 1100 host cells (2026-10-31, fix/w20-cell)
<a id="issue-cell-advect-fault"></a>

* What happens: 161 faults at 0x00E4E384 (advect grid query, a garbage output pointer) on a guest
  mirroring 1100 host cells packed on one 40 m line; once in two runs.
* Reproduce: `coop_cell_sap.py` with the guests left next to the host (lab 20261031-075645-fix-w20-cell #1).
* Known: BUG-0338 (stack arrays of the advect grid, not analysed). Also on the host (0x00E4DBD9, 1332
  faults, lab 20261031-124047-fix-w22-cell): `cell_sap` fails now and then because of it.
* Ticket: BUG-0338
* CORRECTION (2026-10-31, fix/w23-cell): fixed (BUG-0338, `cell.particles`): the soft-body particle
  pool of 1500 got full; docs/re/cell.md#cell-particle-pool.

## Creature, 4 players: proxies 511 m from host NPCs at the planet's centre (2026-10-31, fix/w21-creature)
<a id="issue-npc-at-centre"></a>

* What happens: four host NPCs of one herd at (0 0 0) still updated by the host's game; one guest
  kept their proxies on the surface (census "511 m apart") and missed two other NPCs 81-88 m away.
* Reproduce: seen once (lab 20261031-083425 campaign#2, after that guest rejoined, died 170 m from
  the host and respawned at the nest); not reproduced by the pool call or a pinned NPC.
* Known: docs/re/creature.md#creature-npc-at-centre; the host logs such NPCs now.
* Ticket: BUG-0339.
* CORRECTION (2026-11-06, fix/w45-leftovers): fixed (`npc.frozen_pooled`): NPCs the host's game pools while it
  stands still were never despawned; docs/re/creature.md#creature-freeze-edges.

## Cell: the view is off centre after a co-op small respawn (2026-10-31, player report)
<a id="issue-cell-respawn-camera"></a>

* What happens: after a knockout and "respawned small next to <partner>" the host's view stayed off
  the cell.
* Reproduce: not tried; knock the host out with a partner, wait for the 10 s respawn.
* Ticket: BUG-0343
* CORRECTION (2026-11-04, fix/w41-cell-left): fixed (BUG-0343, `cell.camera_snap`): the cell camera's target
  follows a stopped cell only while it swims; every jump of the own cell by the mod now resets the camera as the
  game's own jumps do (docs/re/cell.md#cell-camera).

## All: the watchdog dumps stacks while the game is minimized (2026-10-31, player report)
<a id="issue-watchdog-minimized"></a>

* What happens: `WATCHDOG (no frames ...)` with a stack dump each time a player's game is minimized
  (main thread in Canvas::Tick's minimized sleep); harmless, noisy in reports.
* Ticket: BUG-0347
## Cell: after a world reload a guest starts at the pool's start, far from the host (2026-10-31, player reports)
<a id="issue-cell-reload-own-cell"></a>

* What happens: after a reload of the host's Cell world the guest starts at the pool's start, far
  from the host. The part where the guest kept the world's cell (BUG-0349) is fixed on
  fix/w22-reports (`creations.cell_reapply`).
* Ticket: BUG-0352
## Cell: a guest's bites show no health ring of the host's creature (2026-10-31, player report)
* What happens: a guest with an own cell (choices.ini or its newest creation) gets it applied only at
  the first world load of a session; after the next load (the host's evolution, a manual share) its
  game keeps the world's cell while the host draws the guest's own one. The guest's next own editor
  then edits the host's species.
* Reproduce: guest with an own cell, host loads a Cell world, then shares it again; guest log
  `own avatar cell model <own> -> <world's> ... (DIFFERENT)` without `level rebuilt`.
* Known: `creations.cpp apply_own_cell` skips a key equal to `g_cell_set`, cleared only at the
  session end (code). Observed in two sessions of the 2026-10-31 reports.
* Next steps: re-apply after every load once the Cell game has settled (BUG-0342).
* Ticket: BUG-0349 (BUG-0352, the guest left at the pool's start after such a load, is fixed).

## Cell: no hurt or eating animations across machines (2026-10-31, player report)
<a id="issue-cell-guest-bite-ring"></a>

* What happens: a guest's bite on a host creature shows the health ring since BUG-0350, but not the
  creature's hurt animation (the host plays it); the host's picture of a guest (its puppet) shows no
  eating or biting.
* Reproduce: guest with a weapon cell bites a creature next to the host (coop_cell_bite_ring.py setup).
* Known: docs/re/cell.md#cell-guest-bite-ring (the hurt animation's event 2 runs the after-hurt
  reaction, not wanted on a passive mirror; puppets get no animation from the mod).
* Ticket: BUG-0350 (the ring fixed, the animations open). Open question "a bunch of DNA" after a
  cell editor: BUG-0351 (the log now has the numbers).

## Tribe: the host froze 0.25 s into Tribe after a heap fault freeing a tree's grid node (2026-10-31, lab campaign)
<a id="issue-host-heap-creature-tribe"></a>

* What happens: in a 4-player campaign the host faulted at `GeneralAllocator_FreeInternal+0x64`
  (from 0x702C44) 0.25 s after the game entered Tribe, while a world share was waiting to save
  again; the host then froze (no frames). The guests were fine.
* Reproduce: not reproduced. Seen once in 72 Creature -> Tribe changes in the lab's logs (lab
  20261031-185843 campaign#3, seed 132463235). Stress: `tools/lab.py run campaign_ct,campaign_tribe
  --lane N --repeat N --retry 0`.
* Known: the flora rebuilds its trees as Tribe begins and frees their spatial-grid nodes; one node's
  heap header held the float 0.51 (written over by someone earlier). Not today's Cell switches (Cell
  only code, host left Cell 11 min before). docs/re/tribe.md#tribe-flora-grid-free.
* Not checked: who wrote the float; whether the heap was damaged in Creature or in the editors.
* Next steps: a heap walk tripwire (PPMalloc chunk sizes) run once a second in a stress campaign
  would date the damage.
* 2026-11-05 (fix/w45-crashes): not reproduced in 5 more Creature -> Tribe changes (2 x campaign_tribe, 3 x
  campaign_ct, SPORE_DETECTOR=20; none took the original path, a share save during the change); the signature is in no other lab log; the grid's slot layout is
  in docs/re/tribe.md#tribe-flora-grid-slots.
* 2026-11-08 (fix/w46-n2-desyncs): the original path forced (`CAMPAIGN_SHARE_SPAM=1`, suite campaign_tribe_share: the
  host's share posted every ~1.5 s through the change) and reached 4 times in 12 four-player Creature -> Tribe changes
  (2 with Cell first, 4 over SPORE_NET=players): 0 faults. Ticket closed as not-reproduced; the tripwire idea stays.
* Ticket: BUG-0359

## Creature: running NPCs probably slide without a walk gait on guests (2026-11-01, fix/w29-puppet-move)
<a id="issue-proxy-no-gait"></a>

* FIXED (2026-11-01, fix/w30-npc-walk): measured (gait 3-5 % of the moving frames on screen) and fixed by
  `npc.walk` / `npc.walk_tribe` (docs/re/creature.md#creature-npc-walk).

* What happens (inferred): `npc.kinematic` teleports the proxy of a running host NPC onto the host's
  path every frame; a creature teleported every frame has no walk gait (measured on the partner's
  puppet: gait state 0 in 97-100 % of its moving frames), so it slides.
* Reproduce: `creature_npc_dash` with `coop.track` extended to proxies (not done).
* Known: teleport (vt 0x44) sets +0xB5D and restarts the gait; `game::place` (teleport, then
  +0xB5D = 0) keeps it (docs/re/creature.md#creature-puppet-walk).
* Next steps: the `creature.puppet_walk` technique (MoveTo ahead + speed, `game::place` every frame).
* Ticket: BUG-0361

## Lab: two runs started in the same second share one run directory (2026-11-01, fix/w29-puppet-move)
<a id="issue-lab-run-id"></a>

* What happens: `out/lab/<YYYYMMDD-HHMMSS>-<branch>` is the same for both runs; the second run's
  `summary.md` / `results.json` replace the first's.
* Reproduce: start two `lab.py run ... --branch <b>` in one second.
* Next steps: a suffix when the directory exists. Meanwhile start parallel runs a few seconds apart.
* Ticket: BUG-0362

## Tests: creature_npc_dash fails about 1 in 3 runs (2026-11-01, fix/w29-puppet-move)
<a id="issue-npc-dash-flaky"></a>

* What happens: p90 2.4-6.4 m against the 1.2 m limit in 4 of 9 runs, also with the partner puppet
  driving of 0.7.3.2 (`SPORE_FIX_OFF=creature.puppet_walk`); other lanes were busy.
* Reproduce: `tools/lab.py run creature_npc_dash --repeat 3 --retry 0`.
* Not checked: whether main fails as often on an idle machine; the cause.
* Ticket: BUG-0363

## Creature: eggs at other species' nests differ between host and guest (2026-11-01, fix/w30-npc-walk)
<a id="issue-nest-eggs"></a>

* What happens: the nest food objects (noun 0x2C9CC91, most likely the eggs) are each game's own; their
  numbers differed at 3 of 3 nests (14/13, 6/9, 12/8); at one nest 4 of them were 3-4 m over the ground on
  both games. A player saw eggs "desynced and flying mid air".
* Reproduce: `SPORE_LANE=N python3 tools/tests/coop_nest_objects.py` (lists both games' objects per nest).
* Not checked: that these objects are the eggs; why some float.
* Ticket: BUG-0384

## Creature: corpses reported out of sync (not reproduced) (2026-11-01, fix/w30-npc-walk)
<a id="issue-corpses"></a>

* What happens (player report): bodies of killed NPCs in other places or states on the two machines.
* Reproduce: not reproduced; `coop_npc_corpse.py [--by guest]` compares the bodies (0.00 m apart in 6 kills).
* Not checked: a corpse eaten on one machine, NPCs killed by NPCs, low frame rates.
* Ticket: BUG-0383

## Tests: puppet_walk fails when the observer runs below ~40 fps (2026-11-01, fix/w30-npc-walk)
<a id="issue-puppet-walk-low-fps"></a>

* FIXED (2026-11-01, fix/w30-npc-walk): duplicate of BUG-0394; causes and fixes in
  docs/re/creature.md#creature-walk-30fps (creature.puppet_path, npc.path, the tests' timing and windows).

* What happens: at 25-37 fps the walked puppet moves at 0.6-1.4x the walker's speed in 76-82 % of the
  0.1 s windows (limit 85 %); at 42-55 fps 93-99 %. Seen while other lanes ran games.
* Reproduce: `tools/lab.py run puppet_walk` with other lanes busy (`PUPPET_WALK_CMDS="frame.limit 33"` not tried).
* Ticket: BUG-0387
## Tribe: a walking mirror held back on the guest lurches to catch up (2026-11-01, fix/w30-tribe-walk)
<a id="issue-tribe-mirror-held"></a>

* What happens: seen once by tribe_walk_mobile (30 fps, mobile network): a guest's mirror walking at
  9 m/s fell 3.6 m behind its target in 0.8 s although it was placed on the path every frame (its game
  pushed it back), then moved ~1 m per frame for three frames to catch up. Cause not found (an obstacle
  on the guest is the guess).
* Reproduce: `tools/lab.py run tribe_walk_mobile --repeat 5 --retry 0`, look for "no jump" failures.
* Seen again (2026-11-06, fix/w45-remote-bodies-2): the detector's trail rows (BUG-0609) caught one member mirror
  over 2 m off for 2.34 s in play_tribe (out/lab/20261106-071756); what holds it is still not found.
* Ticket: BUG-0386
## Creature: after an editor a guest asks the host for its own previous creature and gets nothing (2026-11-01, player report)
<a id="issue-own-old-species"></a>

* What happens: right after the host's evolution (both players evolved), the host's world share
  still held a creature of the guest's previous creature (its key on the host, 7CA388E5). The guest
  asked the host for that species ("creations: player 1 asks for species 7CA388E5: not found here" on
  the host), could not build that NPC ("npc 142: proxy spawn failed (unknown species)") and the
  sync-check reported it missing for one check; the next world share fixed it (OK 30 s later).
* Reproduce: not tried. The player's logs: the guest's own editor gave it a new creature
  (7CC73097), the host had registered the old one (7CA388E5) for player 1 and no longer finds it;
  the host removed "a creature of species 7CA388E5 ... from a save made while a partner's puppet
  existed" at the same moment.
* Known (inferred): the host's `records_from_game` finds only creations still registered; a
  partner's replaced creature is not, while a leftover of its puppet can still be in the world.
* Not checked: whether the leftover NPC is the guest's old puppet or a herd member made from it.
* Ticket: BUG-0370
* FIXED (2026-11-01, fix/w31-creature-gate, unreleased): reproduced (`coop_old_species.py`: the guest
  switches its creature, the host's game still makes creatures of the old key); the host now keeps the
  records of the players' last creatures and answers from them (creations.old_species,
  docs/re/creations.md#creations-old-species).

## Creature: the partner's jumps are mostly not shown (2026-11-01, fix/w30-puppet-jump)
<a id="issue-puppet-jumps"></a>

* What happens: when the partner's creature leaves the ground (a jump, a fall), its puppet placed
  in the air every frame (0.7.3.3) is put back on the ground by the game while it is grounded: in
  21-22 of 24 simulated hops it stayed on the ground, in 2-3 it fell with the partner.
* Reproduce: `coop_puppet_walk.py --dir guest --jumps 0.6` (hops by `coop.abilities lift 1.5`; the
  fixture's creatures cannot jump), compare the walker's and the puppet's airborne episodes in the
  track json (docs/re/creature.md#creature-puppet-ground).
* Known: the game keeps a grounded creature (+0x137 = 1) on the terrain; the partner sends no
  airborne flag (PF_JUMPING is never set).
* Next steps: send the airborne state and put the puppet into the game's fall (or play the jump)
* FIXED (2026-11-04, fix/w41-puppet-look, unreleased): the partner's game sends PF_JUMPING while its creature is off
  the terrain; the puppet is placed in the air and marked not grounded (`creature.puppet_air`, suite `puppet_air`).
  Not checked with a creature that can really jump (the fixture's cannot).
* FIXED (2026-11-13, fix/w49-puppet, unreleased): at a hop's start the puppet stepped up to the partner's full
  height in one frame while its interpolated target rose over 2-3 frames (puppet_air "no jump of the puppet while it
  walks", also on v0.7.13); the height over the ground is now blended with the position (`drive.agl_lerp`,
  BUG-1092, docs/re/creature.md#creature-puppet-agl-lerp).
  on the observer; check with a creature that can jump.
* Ticket: BUG-0376

## Space: a fast partner ship is drawn off its path for a moment when it turns or stops (2026-11-01, fix/w31-space-gate)
<a id="issue-space-fast-overshoot"></a>

* What happens: in the galactic core's system the guest's ship (moved by the core's orbit at up to
  ~210 m/s) was drawn on the host 20-31 m away from every point of its own path over the 0.5 s
  before, for ~0.2 s, while it stopped (lab 20261101-100032, 11 of 84 `coop.fleet track` rows; the
  run before: within 0.1 m at 207-235 m/s).
* Reproduce: `lab.py run space_finale_wait`, the printed line `core: the guest ship on the host`
  (not checked by the test).
* Known: the pin itself is right (the host's still ship is drawn within 0.0 m on the guest);
  inferred: the partner interpolation (extrapolation up to 0.25 s with the last velocity) or late
  snapshots during the host's cinematic.
* Not checked: a frame-by-frame look at the received states around the moment.
* 2026-11-04 (fix/w42-space-life): not a drawing error (BUG-0388): the console cut the track dumps at 8 KB, the
  guest's path had gaps and the check measured against the chord across them; with complete rows the ship is
  drawn within 0.17 m (docs/re/space.md#space-fast-ship-track). SporeKit `kit.fix longout`.
* Ticket: BUG-0388.
## Tests: the creature test's hit lands on the host's family and is dropped (2026-11-01, fix/w30-tribe-walk)
<a id="issue-creature-test-party-hit"></a>

* What happens: coop_two_instances.py (suite `creature`) sometimes hits an NPC of the host's family; since
  BUG-0374 the host drops a partner's hit on it, and the check `hits applied 0 -> 1` fails (2 of 4 runs).
* Reproduce: `tools/lab.py run creature --repeat 4 --retry 0`; a failing run prints `host hp 10.0 -> 10.0`.
* Ticket: BUG-0390

## Lab gate: sync-check "p: 1 apart" in Tribe while the view jumps (2026-11-01, fix/w30-tribe-walk)
<a id="issue-tribe-p-gate"></a>

* What happens: chaos_tribe and tribe_walk_mobile fail on the sync-check gate with only the players' RTS
  point apart (p0 20-70 m), every member and animal matching; the tests move the view by the minimap.
* Reproduce: `tools/lab.py run chaos_tribe,tribe_walk_mobile --repeat 3 --retry 0`.
* Ticket: BUG-0393

## Creature: nest eggs "flying mid air" not reproduced (2026-11-01, player report, fix/w32-nest-eggs)
<a id="issue-nest-eggs-floating"></a>

* What happens: a host's note (0.7.3.3) said the eggs at other species' nests were "bugged (flying mid
  air)". The desync part is fixed (`nest.eggs`, BUG-0384: the guest had none of the host's eggs).
* Reproduce: not reproduced. On lanes 9/10 every egg lay on the ground or in the nest bowl (0.74-1.2 m
  over the terrain: the nest model, screenshots of both games); a freshly laid egg can be ~1 m up for a
  few seconds and then falls (physics). The objects 3-4 m up seen on fix/w30-npc-walk were cFruit
  (noun 0x2C9CC91, hanging fruit at the same places on both games), not eggs.
* Known: NPC eggs are laid where the layer stands, not snapped (cHerd::LayEgg from 0xD6CDB0); a hatch
  or an eat snaps them onto the collision surface (docs/re/creature.md#creature-nest-eggs).
* Not checked: the guest's own eggs while its game runs its NPCs (the host in the main menu: no
  snapshots, so the guest's own herds may lay eggs nobody else has); eggs laid by a layer on a slope,
  rock or in the water; the player's world.
* UPDATE (2026-11-01, fix/w35-egg-kick, BUG-0443): the floating is reproduced and fixed on the host
  (`nest.egg_ground`): an asleep egg has no gravity, and the eggs the game lays settle up to 0.5 m over
  the surface (docs/re/creature.md#creature-egg-gravity). Still open: eggs laid while the host is far
  from the nest (a guest keeps the herd running) lie inside the nest mound on the host, on the mound on
  the guest.
* Also open: a guest eating a host egg does not change the guest's relation to that species (the
  host's eat node does that for the avatar only).
* Ticket: BUG-0384

## A world transfer to a guest that loads resends most of its packets (2026-11-01, feat/w33-tests-session)
<a id="known-transfer-resends"></a>

* Seen: rejoin_race_long on a clean loopback link: while the host sent its world (3.4 MB) to a guest whose
  frames stalled in a load, `resends=4673/6838` and `pending=600` on the host's partner line, 324 KB/s
  instead of ~2.6 MB/s. The transfer completed every time.
* Reproduce: `SPORE_LANE=N python3 tools/tests/coop_rejoin_loop.py --rounds 40 --race 1:9`, the host's
  trace lines around each `world: sharing`.
* Ticket: BUG-0405

## Tribe: the player tribe's citizens trail on the guest in play (2026-11-01, feat/w33-tests-session)
<a id="known-tribe-citizens-trail"></a>

* Seen: play_tribe, citizens on the guest p90 1.89 / 1.98 m from the host's (limit 1.5 m) in both runs;
  animals 1.0 m.
* Reproduce: `SPORE_LANE=N python3 tools/tests/play_tribe.py --minutes 10 --seed 789470738`.
* Ticket: BUG-0410 (fixed on fix/w45-remote-bodies, unreleased: drive.lead, the 0.2 s mirror delay was the trail;
  docs/re/tribe.md#tribe-remote-lead)

## Creature: a guest that left, or rejoins while the host edits, has no creatures (2026-11-01, feat/w33-tests-session)
<a id="known-empty-planet-after-leave"></a>

* Seen: join_during_host_editor: after its Leave the guest plays its copy without any creature (the host's 20
  proxies destroyed, none kept as its own NPCs); rejoining while the host is in its editor, `0 of 0`
  creatures until the host is back.
* Reproduce: `SPORE_LANE=N python3 tools/tests/coop_join_during.py --case editor`.
* Ticket: BUG-0412

## Creature: the guest loses the host's NPCs under the brain-upgrade caption (2026-11-01, feat/w33-tests-session)
<a id="known-npcs-lost-in-caption"></a>

* Seen: transition_net (1 of 2 runs): after the host's AddEvolutionPoints 3000 the guest's mirrored NPCs went
  13 -> 1 -> 0 under the caption while the host kept 13; sync-check `n: 15 missing on the guest`.
* Reproduce: two games on the creature fixture, `AddEvolutionPoints f:3000` on the host, `coop.npc` on the guest.
* Ticket: BUG-0413
* CORRECTION (2026-11-06, fix/w45-leftovers): the loss after a freeze is BUG-0611 (the guest's stale rule counted
  the frozen time), fixed (`npc.thaw_stale`); docs/re/creature.md#creature-freeze-edges.

## Crash: hosting before the main menu (2026-11-01, feat/w33-tests-session)
<a id="known-host-before-menu"></a>

* Seen: a test host whose world load failed was told `cheat coop host` while its game was still starting
  (game mode none); 3 ms later it crashed at 0x01020F35 (TimeOfDay_Unavailable, read 0x10) from the host's
  time-of-day sync.
* Reproduce: `cheat coop host <port> Alice` on a game before its galaxy menu is up.
* Fixed on feat/w33-tests-session (core.tod_guard): no time-of-day read before SpacePlayerData exists.
* Ticket: BUG-0433

## Civ: a vehicle trails under loss bursts (2026-11-01, feat/w33-tests-session)
<a id="known-civ-vehicle-bursts"></a>

* Seen: sync_burst / sync_fps15burst, `civ/vehicles` p90 4.3-7.3 m (limit 3 m), one vehicle sampled.
* Reproduce: `SPORE_LANE=N SPORE_NET=burst python3 tools/tests/coop_sync.py`.
* Ticket: BUG-0438
## Tribe: one animal 8-25 m apart on every guest for minutes (2026-11-01, lab log gates, fix/w32-tribe-sync)
<a id="issue-tribe-npc-apart"></a>

* What happens: in long 4-player campaigns one NPC animal stands 8-25 m from where the host has it, on
  every guest, for up to 10 minutes (sync-check `n: 1 apart (n327 24.0)`); in the clearest run it began
  6 s after the co-op epic came.
* Reproduce: not reproduced on lane 7 (play_tribe, chaos_tribe, tribe_coop, campaign_tribe once); seen in
  recorded `campaign` runs (out/lab/20261031-024148 campaign#1).
* Known: the three kinds and the run ids in BUG-0402; inferred: the epic's proxy does not keep up.
* Not checked: which NPC it was; since fix/w32-tribe-sync a MISMATCH names it on each game (`sync-check:
  nNNN here: ...`).
* Next steps: the next campaign run with the gates; the proxies' walking (npc.cpp) is reworked on another
  branch.
* Update (2026-11-01, fix/w33-proxy-ground): not reproduced on the current code (campaign_tribe 4 players, play_tribe
  10 min with the co-op epic, tribe_epic: no `n apart`); every recorded case predates npc.walk_tribe (BUG-0361). An
  epic hit now and then kept its proxy within 2.6 m with both drivings. Ticket status not-reproduced.
* Ticket: BUG-0402
## Creature: the guest's own creature under the terrain after the species swap (2026-11-01, feat/w32-monitor-diag)
<a id="issue-creature-own-under"></a>

* What happens: when the guest's own creature replaces the host's species as its avatar, it stood
  0.94 m under the terrain (own trace line `agl=-0.94`) in one warm creature test on lane 6.
* Reproduce: not reliably; the lab's ground rule reports it (allowed in the lab).
* Ticket: BUG-0400
* Fixed (2026-11-01, fix/w33-unlocks): not the swap. The `team` test's `coop.npc gopos` to host x + 1.5 m
  (a chord of the planet, 0.5 m nearer its centre there) put the creature under the terrain, where the
  game leaves a grounded creature; gopos now puts it onto the ground (`tools.gopos_ground`), the lab
  allowance is gone.

## Creature: the host's part unlocks never reach the guests (2026-11-01, feat/w32-monitor-diag)
<a id="issue-creature-unlocks-sync"></a>

* What happens: parts the host unlocks during a session stay locked in the guests' games (their own
  editor offers the collected parts of the save they loaded).
* Reproduce: `coop.parts unlock 3` on the host, `coop.parts` on both (monitor_plant does it).
* Ticket: BUG-0401

## SporeKit: a function hooked after boot can catch a thread in its first bytes (2026-11-01, fix/w33-null-call)
<a id="issue-late-first-hook"></a>

* What happens: nothing seen yet. The first hook of a function writes MinHook's 5-byte jmp without
  stopping other threads (BUG-0202); hooks made at boot are safe, but the devkit input hooks
  (GetAsyncKeyState / GetKeyState at the first injected input, test games only) and coop's Cell
  SimUpdate / GetModelKey hooks (at the first cell, main thread) are made while the game runs.
* Reproduce: not reproduced; `kit.test.hooknew` avoids this race on purpose (targets start with a
  5-byte jmp). Its first version, whose targets started with two short instructions, crashed at an
  eip 4 bytes into a target (lab 20261101-134603 / 134623-fix-w33-null-call).
* Known: inferred from the code; the window is nanoseconds per call.
* Next steps: make the input hooks at boot or on the main thread.
* Fixed (2026-11-05, fix/w45-crashes): an int3 gate and a 50 ms window before the bytes are written
  (`kit.fix hookfirst`, test `kit_hooksplit`, docs/02-modkit.md#modkit-hook-first-write).
* Ticket: BUG-0403

## Creature: a hit animal is held off its path on the guest for a second (2026-11-01, fix/w34-walk-stable)
<a id="issue-npc-hit-held"></a>

* What happens: after the host hits an animal, the guest's game moves its copy 3-4 m in one frame (or throws it at
  8-11 m/s) against the placing; it stands 4.8 m off for 1.1 s or is put back 2.4-4 m in one frame.
* Reproduce: npc_walk's flee phase (`coop.npc hosthit`), a few runs in 20.
* Not reproduced (2026-11-06, fix/w45-remote-bodies-2): the guest's game never throws a living proxy (locomotion mode
  column of coop.npctrack); after a push the copy is up to ~4 m off for under 0.2 s (the host's throw seen one state
  period late), never held (body_trail_hits, 13 runs; docs/re/creature.md#creature-hit-throw).
* Ticket: BUG-0409

## Creature: the partner's creature slides past a stop (2026-11-01, fix/w34-walk-stable)
<a id="issue-puppet-stop-slide"></a>

* What happens: when the partner stops, its creature on the other screen slides 0.3-0.7 m past the spot in ~2 % of
  the stops; on a slope it may play the fall animation for 0.2 s there.
* Reproduce: puppet_walk prints the stops (`stops: N, drawn past the stop by more than 0.3 m in M`).
* Not reproduced again (2026-11-04, fix/w41-puppet-look): 21 stops of `coop_puppet_walk.py --stop-walk` on the slope
  (guest 30 fps, `player` network), 10 of them abrupt (`coop.abilities halt`): none slid on more than 0.05 m with the
  0.7.4 driving, so the hold after a stop (creature.puppet_stop, tried) was not kept.
* FIXED (2026-11-06, fix/w45-remote-bodies-2, unreleased): seen again on both games' own positions (puppet_stops,
  0.50 / 0.88 m past the stop, lab 20261106-053105; FAIL 20261106-083248 off, PASS 20261106-083011); `creature.puppet_stop` holds the puppet where the partner stopped
  from the moment its own speed falls (see BUG-0408).
* Ticket: BUG-0408
* Fixed (2026-11-01, fix/w33-unlocks): the party shares its collected parts (`parts.shared`, test
  `parts_shared`).

## Cell: editor_desync, the guest finds no mate after the host's evolution (2026-11-01, fix/w33-unlocks)
<a id="issue-cell-guest-mate-after-evolution"></a>

* What happens: after the host evolved its cell (vote, editor), the guest's mating call shows the button
  but no mate comes (`mate=00000000`), so the guest's own cell editor does not open.
* Reproduce: `tools/lab.py run editor_desync --lane 6` (4 of 4 on 2026-11-01, also on main f0cf695).
* Ticket: BUG-0411

## Creature: a vote during the evolution's cinematic leaves the host in an editor without buttons (2026-11-01, feat/w33-tests-creature)
<a id="issue-vote-during-evolution-cinematic"></a>

* What happens: right after a vote's editors were left, the host's game plays the evolution cinematic
  F4F96E43. A second vote started then (`coop.vote editor` + the guest's ready) took both games into their
  editors; the guest left with "done", the host's editor had no buttons (no "done", no top bar), the cinematic
  stayed "playing" with the input lock on, and the host's game stayed in the editor for minutes.
* Reproduce: creature fixture, `coop.vote editor`, the guest's ready, "done" on both, and at once the same again
  (coop_editor_soak.py before it waited for the cinematic).
* Known: the creature stage's cinematic does not end in the editor mode; a deferred creature removal waits for it.
* Not checked: whether a player can start a vote during this cinematic (the mating call, a guest's vote).
* Ticket: BUG-0404
* FIXED (2026-11-01, fix/w34-vote-cinematic, unreleased): the vote's editor waits at one busy gate
  (mods/coop/busy.h: a cinematic, the input lock, the game time paused); the guest's own editor and an
  action vote's result use the same gate, the share after an evolution its cinematic part (BUG-0019). Switches
  `core.editor_cinematic`, `core.own_editor_busy`, `core.vote_action_busy`; tests `vote_during_cinematic`,
  `busy_gate`.

## Creature: the partner's creature pops 1 m away and back when it uses an ability (2026-11-01, feat/w33-tests-creature)
<a id="issue-puppet-ability-pop"></a>

* What happens: a guest at 30 fps over the `player` network sees the host's standing creature drawn ~1 m off for
  0.13 s and back while the host uses an ability (its animation 02481DE5).
* Reproduce: `puppet_fight_player` (coop_puppet_fight.py with SPORE_FPS=guest:30 SPORE_NET=player): `drawn jumps
  within the bound` fails, 2 of 2 runs.
* Not checked: which abilities, whether the frame cap or the network is needed.
* Resolved (2026-11-01, fix/w34-ability-pop): not an ability. The steps were out of the observer's view (the
  game puts a creature outside the view on the plain terrain, under a nest mound); the test now judges what is on
  screen. What remains visible: [issue-puppet-mound-entry](#issue-puppet-mound-entry) (BUG-0434).
* Ticket: BUG-0414

## Creature: the partner's creature on a nest mound is drawn 1 m low for one frame when it comes into view (2026-11-01, fix/w34-ability-pop)
<a id="issue-puppet-mound-entry"></a>

* What happens: the partner stands on the raised ground of a nest mound (up to 1 m over the plain terrain); when
  the observer turns its camera so that the partner's creature comes into view, its first frame is drawn on the
  plain terrain (up to 1 m low), the next one on the mound.
* Reproduce: docs/tickets BUG-0434 (the host on the fixture's nest mound, the guest turning its camera);
  coop_puppet_fight.py prints these steps as `entry`.
* Known: the game puts every creature of ours outside the view on the plain terrain; writes at the mod's frame
  cannot keep it up (docs/re/creature.md#creature-out-of-view-ground).
* FIXED (2026-11-06, fix/w45-remote-bodies-2, unreleased): `creature.culled_ground` lifts the puppet back after the
  physics update (puppet_mound_view: 0 low frames, 200 with it off; docs/re/creature.md#creature-culled-ground-fix).
* Ticket: BUG-0434

## Creature: on the lower part of a nest mound the partner's creature stands 0.4 m in the ground (2026-11-01, fix/w34-ability-pop)
<a id="issue-puppet-mound-sink"></a>

* What happens: a partner standing 0-0.5 m over the plain terrain on a mound is drawn 5 cm into the plain terrain,
  i.e. up to 0.45 m under the mound's surface; crossing 0.5 m it steps 0.4-0.5 m up or down.
* Cause: `creature.puppet_ground` takes the plain terrain (`GetHeightAt`, without the mound) as the ground.
* FIXED (2026-11-04, fix/w41-puppet-look, unreleased): a grounded partner 0.1-0.5 m over `GetHeightAt` is put 5 cm
  under its own height (`creature.puppet_mound`, suite `puppet_mound`).
* Ticket: BUG-0435
## Creature: parts not shared after Cell -> Creature the players' way (2026-11-01, feat/w33-tests-session)
<a id="known-parts-after-cell"></a>

* Seen: transition_net on main 6ac351e: host `parts=55`, guest `parts=49` for the whole Creature stage, no
  `parts:` log line on either game (monitor rule `unlocks`).
* Reproduce: `SPORE_LANE=N SPORE_NET=player SPORE_FPS=guest:30 python3 tools/tests/coop_transition_net.py --to creature`.
* FIXED (2026-11-01, fix/w36-parts-transition, unreleased): not a missing sync. The 6 parts were the
  creature twins of the host's Cell parts, which the live Cell -> Creature start adds to its unlockable
  map; the guest's loaded world had them unlocked in its item states (its editor offered them) and the
  census counted the map only. `parts.census_states` counts both
  (docs/re/creations.md#creations-cell-twins).
* Ticket: BUG-0441
## Tribe: walked animals step ~3 m in one frame on the guest's screen (2026-11-01, fix/w35-monitor-gates)
<a id="issue-tribe-proxy-step"></a>

* What happens: while the host walks its animals (`coop.npctrack walk`), a guest sometimes draws a walked animal
  2.6-3.1 m further in one 15 ms frame, at times several animals in the same frame.
* Reproduce: `tools/lab.py run npc_walk_tribe --repeat 3`: "no jump of a moving proxy" fails in about 2 of 3 runs
  on lane 7 (also with main's own test file).
* Not checked: whether the host's states arrive bunched (late) then, or the walk driving.
* Not reproduced (2026-11-06, fix/w45-remote-bodies-2): 8 of 8 npc_walk_tribe runs passed on 0.7.9 (see BUG-0445).
* Ticket: BUG-0445
## Civ: the mirror vehicles (and other objects the mod creates on a guest) go into the guest's save (2026-11-02, fix/w39-content-all)
<a id="issue-civ-mirrors-in-save"></a>

* What happens: the mod's save filter only knows creatures and herds, so the mirror vehicles a guest shows
  for the host's civilization are written into the guest's own save (the mod's objects, CLAUDE.md 2). They
  come back as ordinary vehicles of the loaded world without a co-op session, and nothing updates them.
* Reproduce: `tools/tests/coop_content_civ.py` steps 6-7 (save with `coop.save`, restart without a session,
  load): the reloaded world lists 2 vehicles. Seen in out/lab/20261102-213135.
* Not fixed: a strip needs the civ / tribe / space object registry and a null-safe removal from
  `civ+0xB0` / `civ+0xD4` and the city's lists (BUG-0020's null rule), with a save + reload test per stage.
* Ticket: BUG-0470
## Civ: city citizens have another size on each game (2026-11-03, fix/w40-scale)
<a id="issue-civ-citizen-scale"></a>

* What happens: the detector's `Civilization:scale:citizen` (50 % of the Civ comparisons). Each game simulates
  its own city citizens (BUG-0476): the citizen the detector pairs by position is another individual with its
  own random size (GetDesiredScale vt 0x80), not a mirror. The replicated-field engine
  (docs/sync-architecture-plan.md#sync-fields) needs a mirror to apply a size to.
* Not fixed: comes with mirrored citizens (BUG-0476): then they are one more field kind.
* Fixed (2026-11-04, fix/w41-civ-citizens): citizens near a guest follow the host's (`civ.citizens`) and get their
  size (`civ.citizen_scale`). Left: the detector's greedy pairs cross in a crowd of citizens, so a few
  `scale:citizen` rows remain without a real difference (docs/re/civ.md#civ-roads-citizens).
* Ticket: BUG-0475 (its Tribe half is fixed), BUG-0476
## Commodity nodes at scale 10 on the host only (2026-11-03, fix/w40-scale)
<a id="issue-node-scale"></a>

* What happens: after the live Cell -> Creature transition the host's game has one node (noun 0x0403DF5C,
  vtable 0x1469AC0) at scale 10.0 near the players, the guest's copy (from the shared world) 1.0
  (`Creature:scale:node` / `Tribe:scale:node`, campaign_short, campaign_ct). On the `creature` / `tribe`
  fixtures (loaded saves) all 16 nodes are 1.0 on both games: the 10 is set at runtime, not saved.
* Not fixed: who sets it and what a player sees are not known; the SetScale hook (squadron.cpp) logs
  `scale 10 set on an object with vtable ... from ...` once per caller, so the next campaign run names it.
* Reproduce: `tools/lab.py run campaign_short` with SPORE_DETECTOR=20 (detector line `scale:node`).
* Ticket: BUG-0485
* 2026-11-06 (fix/w45-placement): fixed (`wobj.node_scale`, test node_scale): the setter is the live node placement
  0xBC02F0 (return address 0xBC0641); the scale is not saved, so loads give 1.0 (docs/re/creature.md#creature-node-scale).
* 2026-11-03 (fix/w40-civ-crashes): the Civ half is fixed (`civ.save_strip`, test `civ_save_strip`):
  the guest's mirror vehicles stay out of its saves and leave no null in the civilizations' lists. Still
  open: the Tribe mirrors (SpawnNpcTribe tribes and their members) and the Space UFO mirrors / puppets
  (BUG-0495).

## Civ: roads between cities built on the host are missing on the guest (2026-11-03, fix/w40-civ-crashes)
<a id="issue-civ-roads-not-mirrored"></a>

* What happens: the detector finds `noun_only_host:inter_city_road` in 10% of the Civ comparisons: the
  host's game has a road (noun 0x02B8A4E7) between two cities, the guest's has none. Cosmetic (no
  gameplay of the guest depends on it as far as known).
* Not fixed: the code that makes a road in the host's game is not traced (docs/re/civ.md#civ-planner-lifetime);
  a fix needs that function (and its arguments: the two cities) to replay it on the guest from the
  host's snapshot.
* Fixed (2026-11-04, fix/w41-civ-citizens): the road is a trade route's object (cCity::AddTradeRoute); the guests
  add the host's routes (`civ.roads`, test `civ_roads`, docs/re/civ.md#civ-roads-citizens). Left: a route the host
  removes without a capture stays on the guest (removal not replayed).
* Ticket: BUG-0494 (split from BUG-0478, whose vehicle half is fixed: `civ.mirror_remove`).

## play_creature: a puppet once far off, no joint hunt (2026-11-03, fix/w40-effects)
<a id="issue-play-creature-puppet-far"></a>

* One sample of ~140 per player: the partner's puppet 11-177 m from where its own game has it,
  speed 0 (BUG-0499); some runs have no joint hunt or the host's creature 0.71 m under the ground
  for 2 log lines (BUG-0500). Both with and without the effect relay (out/lab/20261103-124913 in
  SporeCoop-wt/fix/w40-effects, relay off) and on main.
* Reproduce: `tools/lab.py run play_creature --repeat 4` (about 1 run in 4).
* Tickets: BUG-0499, BUG-0500
* UPDATE (2026-11-10, fix/w47-play-bots): the "no joint hunt" runs that came back after BUG-0500's fix (4 of 10
  runs on 2026-11-10) were the bots, not a puppet far from its player: BUG-0618 third round,
  docs/06-testing.md#testing-w47-play-bots (7 of 7 runs pass with the new bot).

## Creature / Tribe: world objects not yet owned by the host (2026-11-03, fix/w40-world-objects)
<a id="issue-world-objects-left"></a>

What mods/coop/worldobj.cpp does not cover yet (docs/re/creature.md#creature-world-objects):
* A fruit that fell in the host's game where the guest's tree had no fruit left in that slot (the guest's
  own fall came first) is not shown on the guest: the mechanism does not make fruit, it only binds, eats and
  drops them. Trees that grow fruit again (not seen, ~) would not be copied either. Ticket: BUG-0497.
* Plants and rocks (`game_plant` 0x18C84A9, `rock`): not a desync (2026-11-03, fix/w40-cell-evo): each game
  makes them around its own player's camera (tools/tests/coop_world_lod.py, docs/06-testing.md#testing-world-lod);
  the detector leaves them out. Tickets: BUG-0473, BUG-0498.
* The guest's home nest heal ("I don't get any heals from it", BUG-0496, split from BUG-0460) is not reproduced or analysed;
  only the extinct nests are copied.
* A Cell part a guest collects (BUG-0467, open) is not unlocked for the host: parts.shared polls the creature
  parts (cCollectableItems) in Creature only; the Cell game keeps its parts in its own state
  (`S+0x34+4*part = 2`, the token pickup 0xE5D7B0, docs/re/cell.md section 12). A Cell variant needs a poll
  of that array and the host's unlock of it with the game's own pickup path (not the world object table:
  it is a ledger, like the creature parts).
* Ornaments in Tribe: no reward handler there (no cCreatureModeStrategy), the kind runs in Creature only.

## Creature: after the host's evolution editor a guest may still show the host's previous creature (2026-11-03, fix/w40-editor)
* Report 2026-11-02 (0.7.3.4): the guest's screen showed the host's creature from before its editor.
* Reproduce: not reproduced on 0.7.4 (2026-11-03, fix/w40-cell-evo): `coop.vote evolve` does apply the
  host's evolution once the editor really adds a part (the test dragged a locked one before), every evolution
  gives the host a new species key, and the guest's game draws the host with it (`editor_sync_host`,
  `editor_sync_host2`: one and two evolutions in a row; docs/re/creations.md#creations-host-evolution).
* Still suspected, not seen: a host species changed under the same key (a key-only bundle, the guest's cached
  species profile), or a bundle the guest cannot use (another build's parts) on the reporter's PCs.
* Ticket: BUG-0457

## Creature: what fix/w40-creature-acts left open (2026-11-03, fix/w40-creature-acts)

- Creature: a picked-up and thrown stick (or rock) moves in each player's game separately (BUG-0458).
- Creature: the animals' own animations (eating, social, a nest's evolution) do not show on a guest; its copies
  only walk and stand (BUG-0464, test tools/tests/coop_npc_anims.py fails). Fixed on fix/w40-npc-anims (npc.anims,
  2026-11-03); a nest's real evolution (the herd's new generation) is not reproduced in a test.
- Creature: the sea monster ("kraken") of a player in deep water shows only on that player's screen (BUG-0465).
- Creature: a guest's roar does nothing to the animals (BUG-0501).

## Player reports of 2026-11-04 still open after rel/0.7.4 (2026-11-03, fix/w40-reports)

- ~~Galaxy menu (Steam build, no session): opening the game settings can crash the game (null resource database
  0x011AC197 at 0x6025A9) (BUG-0506).~~ Fixed on fix/w40-misc (game.save_areas).
- Creature: a guest's game can crash right after a long freeze (minimized / alt-tab) when the partner's creature
  it draws was freed (BUG-0507).
- Cell and Creature: every host evolution sends the whole world again; the guest goes to the galaxy menu and
  loads it (BUG-0508).
- Cell: a knocked-out cell can still bite and kill (BUG-0509).
- Cell and Creature: far more DNA than single player; a guest's meals land at once in the host's open editor
  (BUG-0510).
- Cell: other cells float around very fast on the guest after the cell grows (BUG-0511).
- Creature: the host's pack attacks the guest when the host targets it (BUG-0512).
- Creature: a guest whose game stops drawing for many seconds is shown sunk into the ground on the host (BUG-0513).
- Tribe: the guest's members cannot pick up tools from the host's tool buildings (BUG-0514).
- Tribe: epic creatures deal only 8 damage (unclear which side, BUG-0515).
Found by fix/w40-play (2026-11-03), not fixed:
* Tribe: an animal proxy that the guest places on the host's path can stay 3.5-8 m off the host's NPC for
  2-11 s (the lab's monitor rule `proxies`; play_tribe 1 of 3, campaign_tribe 1 of 3 in 20261103-012624).
  Ticket: BUG-0503. Fixed on fix/w43-tests (2026-11-04): on a guest at a low frame rate the placing was capped at
  0.1 s frames and fell behind (npc.proxy_slow_frames); not yet confirmed with a long session.
* Creature: under the brain upgrade caption both own creatures read 0.63-0.71 m under the ground once (monitor
  rule `ground`, 20261103-124913 play_creature#2); not reproduced at the fixture's nest. Ticket: BUG-0504. Fixed on fix/w44-height (2026-11-05) through
  creature.own_ground (BUG-0592); the caption itself not rerun.
* play_tribe: in 2 of 3 runs the guest's members stayed idle on 7-12 orders the host took, and the host's bot
  gave only 8-9 orders (its minimap look missed 24 times once). Ticket: BUG-0505.

## The game closes at start with the mod installed: the game's own start fails (2026-11-03, fix/w40-gh-issues)
<a id="issue-game-start-fails"></a>

* BUG-0521 (GitHub #193, 0.7.3.6, GOG 2024, Windows build 26300): SporeKit and the mod boot, then the game's own
  App::cSporeApp::Init returns 0 and the game ends with ExitProcess(0) at the first frame. Before it, the main
  thread sat 31 s in a modal window during App::cAppSystem::Init (a message of the game or of Windows). Cause not
  known (inferred: a damaged or partial game install or a data package the game cannot read; not checked
  whether the game starts there without the mod). From 0.7.4 SporeKit writes a report ("could not start") and
  shows a message with the checks: start once without mods (rename SporebinEP1\mods), repair the game files in
  GOG Galaxy / Steam, attach the report. To reproduce: not reproducible in the lab.

## Effects are not relayed in Tribe, Civilization and Space in 0.7.4 (2026-11-03, rel/0.7.4)
<a id="issue-effects-civ-space"></a>

* BUG-0451: in the final 0.7.4 check, effects_party_civ (3 players, Civilization) made the receiving games fault
  hundreds of times at Skinner::cSkinnerTexturePainter::StartRender+0x28 (read 0) and IO::ReadCString+0x3BA1, the
  chain EffectWorld_CreateEffect -> cSkinPainterPipeline::ExecutePipeline (out/lab/20261103-215559, both repeats).
  A relayed world effect starts the game's skin painter without its context there. So 0.7.4 relays effect starts
  only in Cell and Creature (`coop.fix effects.other_stages`, off by default; stops always pass); effects_party_tribe faulted the same way (out/lab/20261103-223036). To
  reproduce: `coop.fix effects.other_stages on` on every game, then tools/tests/coop_effects_party.py --fixture civ.
  To check for 0.7.5 (Civ) and 0.7.6 (Space): which effect ids need the painter, and whether a per-id allow list
  or the painter's context check is the right fix.
* 2026-11-04 (fix/w41-effects-stages): Tribe and Civilization fixed for 0.7.5. The relayed id was the skin
  painter's own paint effect `D723B947` (made in the painter's effect world, sent by the test's workload), not a
  game effect; such effects are never sent or played now (`coop.fix effects.main_world`) and
  `effects.other_stages` is on (docs/re/creature.md#creature-effects-painter). Space stays off
  (`coop.fix effects.space`, not verified). The fault itself did not come back on lane 4 even with the 0.7.4 build.
* 2026-11-12 (fix/w48-space): Space verified and on by default (BUG-0895: effects_party_space passes, fails with
  `SPORE_FIX_OFF=effects.space`).
## Space: the partners' UFO puppets may go into a guest's save (2026-11-03, fix/w41-tribe-world)
<a id="issue-space-objects-in-save"></a>

* What happens: the save filter knows creatures, herds, Civ mirror vehicles (civ.save_strip) and Tribe mirrors
  and made tribes (tribe.save_strip), not the Space objects the mod makes (the partners' UFO puppets). Not
  checked whether a Space save writes them at all.
* Not fixed: needs a Space save + reload test as tribe_save_strip.
* 2026-11-04 (fix/w42-space-life): fixed (BUG-0522, `space.save_strip`, test space_save_strip): a Space save
  did write them (they came back as plain Defenders of the guest's empire); now null references
  (docs/re/space.md#space-save-strip). Still open: the Creature-stage fallback puppet in the avatar's herd.
* Ticket: BUG-0522
## Tribe: tools stand elsewhere on each game; an emptied village keeps its hut (2026-11-03, fix/w41-tribe-world)
<a id="issue-tribe-tools"></a>

* What happens: the mod syncs no tribe tool: a tool bought after the world was shared is made by each game at its
  own spot (the detector's `Tribe:unmatched:tribe_tool`). A guest's tribe the host no longer has loses its members
  (tribe.guest_tribes) but its hut, tools and food mat stay: no game function to remove a whole tribe is known.
* Ticket: BUG-0523, BUG-0483
* Update (2026-11-04, fix/w42-tribe-left): the tools are synced now (BUG-0523 fixed: every tribe's tools are the
  host's; a guest's own tools the host has not are removed with the game's RemoveTool, so an emptied village loses
  its tools too). Its hut and food mat still stay (BUG-0483). Left: a tool made by the mod is in no village layout
  slot; a guest selling a tool is not sent (the host keeps it).
## Tribe: a member stalled in the gather behaviour, the chiefs at a 4-player arrival (2026-11-04, fix/w42-tribe-left)
<a id="issue-tribe-gather-chiefs"></a>

* What happens: play_tribe saw a member in the gather node (state 1, standing, its walk goal the old tree) that did
  not act on new orders (BUG-0531); with 4 players the chiefs arrive close together and the game's idle behaviour
  brings them back next to each other (BUG-0340).
* Not reproduced with 2 players: a guest's walk order took a gathering member out of the node in 7 of 7 runs
  (tribe_gather_stall), and chiefs put in each other after the arrival were parted by the game within 14 s
  (tribe_chiefs_apart check 5). Both tests are regression checks; next step a 4-player campaign
  (`coop_campaign.py --from creature --to tribe --players 4`) and play_tribe's idle order lines (`coop.tribe ai`).
* Ticket: BUG-0531, BUG-0340
* Update (2026-11-08, fix/w46-member-stall): BUG-0531 fixed. The standing members were the host's conquest caption
  (TRG_TotemPole_Conquer) waiting for the host's OK with the game time standing; it now closes itself after 8 s with
  guests in the session (tribe.conquer_caption, docs/re/tribe.md#tribe-conquer-caption). BUG-0340 stays as above.

## Space: ornaments by a colony city in one game only (2026-11-04, fix/w42-space-planets)
<a id="issue-space-ornaments"></a>

BUG-0541: on the `space` fixture's home planet one game can have 9 ornaments (noun 0x18C88E4) next to city 0 that the
other has not (both landed, `coop.census all 3000 0 0 0`); not the camera's level of detail. Cosmetic; not traced.
## Civ: the old tribe village stands in the guest's Civ world only (2026-11-04, fix/w42-civ-left)
<a id="issue-civ-tribe-leftovers"></a>

* What happens: in play_civ on civ_npc the guest's game has the Tribe stage's tribes, huts, tools, food mats and
  bundles at the old village (-234 -34 482) that the host's game does not have (the detector's
  `Civilization:noun_only_guest:tribe*`, `game_bundle`, 7-10 % of the comparisons). How to reproduce:
  `SPORE_DETECTOR=20 tools/lab.py run play_civ`.
* Fixed on fix/w42-civ-left (civ.tribe_ruins): the host's vehicles raid the villages, the guest now removes them too.
  Ticket: BUG-0539
## Space: a city's cultural targets stand at other places in each game (2026-11-04, fix/w42-civ-left)
<a id="issue-space-cultural-targets"></a>

* What happens: the 4 cultural targets per city (city setup 0xBE7D40) are placed by each game on its own; the
  detector's `unmatched:cultural_target` in campaign_space. Not seen in play_civ.
* Not fixed. Ticket: BUG-0540
- BUG-0550: Creature: an NPC 9 m over the ground on the host is drawn on the ground on the guest (seen once in play_creature, sync-check `n: 1 apart`). Fixed on fix/w44-height (2026-11-05, npc.air).
- BUG-0551: Creature: a chat line typed while the host pauses to save the world for a returning guest can be lost (seen once in play_creature).

Player reports 2026-11-04 (0.7.5, Discord bug-reports; not analysed yet):
- BUG-0554: Creature: the guest's creature is not stunned by an NPC's charge (fixed on fix/w43-guest-player, unreleased)
- BUG-0555: Creature: NPCs bite and charge the guest's creature while it flies (glides) (fixed on fix/w43-guest-player, unreleased)
- BUG-0556: Creature: creatures the host summons with Summon Flock are not friendly (green) to the guest (fixed on fix/w43-guest-player, unreleased)
- BUG-0557: Creature: the guest cannot eat some bodies of creatures the players killed
- BUG-0558: Creature: the UFO that picks up the players at the end of Creature cannot pick up the guest (the guest does not see the ship)
- BUG-0559: Creature: parts of a pack the guest lacks (Creepy & Cute) are drawn as big blocks, and the host's colours are another shade on the guest
- BUG-0560: Cell: the host gets a lot of DNA again after going into the cell editor
- BUG-0561: Creature: an allied nest has no ally (green) icon on the guest's minimap, only the grey discovered mark (fixed on fix/w43-guest-player, unreleased)
- BUG-0562: Creature: an NPC creature backing away from the guest gets stuck inside its nest (video)
- BUG-0563: Tribe: the guest's creature from Creature stage appears as an enemy monster at the start of Tribe; killed, it leaves meat that never runs out
- BUG-0564: Tribe: after the guest dies, its map still shows villages that do not exist any more (reproduce: tribe_bounce_world, the host's game over and reload; BUG-0566, 0567, 0569 the same class)
- BUG-0565: Tribe: every village's relation is neutral on the guest, while the host sees them aggressive and slightly aggressive
- BUG-0566: Tribe: the guest does not see an enemy village's hut (hub) health go down when the players attack it
- BUG-0567: Tribe: a building is broken (bugged) on the guest after the guest dies
- BUG-0568: Tribe: no music in the guest's Tribe game (fixed on fix/w44-tribe-guest, unreleased: tribe.theme_music, the hunt / fight theme)
- BUG-0569: Tribe: the guest sees no animations (fixed on fix/w44-tribe-guest, unreleased: tribe.mirror_anims)
- BUG-0570: Tribe: no red target circle under an enemy the guest targets (fixed on fix/w43-guest-player, unreleased)
- BUG-0571: Tribe: villages are founded (spawn) much faster than in the single-player game (fixed on fix/w44-tribe-guest, unreleased: tribe.form_pace)
- BUG-0572: Tribe: the guest's food counter is 0 while the host's tribe has food (reproduce: tribe_food_zero; the guest's game spends its last food, shared.cpp cannot write into an empty bundle list) (from about an hour into the session)
- BUG-0573: Tribe: the guest's tribe members do not eat on their own, they must be ordered to eat
- BUG-0574: Tribe: two buildings stand right next to each other on the guest (fixed in 0.7.6 by BUG-0523: tribe_tools_all, 2026-11-04 replay)
- BUG-0575: Tribe: the guest crashed after double-clicking the home icon (3010a413:SporeApp.exe+0x6826F3)
- BUG-0576: Tribe -> Civ: black screen after evolving from Tribe into the city stage
- BUG-0577: After a rejoin the game shows the Cell and Creature stages as not done yet (stage progress lost)
- BUG-0578: Crash at Graphics::cModelWorld::FinishBackgroundLoad+0x2735 on 0.7.3.6 (3010a413, mode none) (not reproduced: the game's own exit with the editor held or open is clean, exit_editor_held, 2026-11-07)
- BUG-0579: Tribe: day and night differ: the guest's world is at night while the host's is in daylight
- BUG-0582: Tribe: the host's game faults at 0xD72745 every frame during its own creature attack event (lab, ~1 run in 3 of tribe_bounce_world; its game-over caption may not come then)
- BUG-0583: Tribe: a guest faulted in a citizen's Update (GetAbilityIndexByType) after leaving and joining again (lab, once in realign_tribe_rejoin)
- BUG-0580: Tribe: the NPC tribes' food differs between the host and the guest (detector `Tribe:state:tribe_food`; `SPORE_DETECTOR=20 tools/lab.py run play_tribe`)
- BUG-0584: Creature: a caught fault on the host, a call through null from 0xB097C4 (once in a 44 min `long_creature`, lab 20261104-214938)

## Content one game lacks: what the lookalike parts do not cover yet (2026-11-04, fix/w43-content)
<a id="issue-content-lookalike-gaps"></a>

* [BUG-0424](../tickets/BUG-0424-class-content-parts-paints-designs-the-other-gam.md) (open, class): since BUG-0559 a
  part a guest's game lacks in a player's creature, cell or UFO, or in a species of the host's world, is shown as
  the most similar part that game has (the sender's description of the part, docs/re/creations.md#creations-lookalike).
  Not covered: civ mirror vehicles, buildings and host ships in Space (`ensure_model` builds them from a key, no
  description comes with it: the 0.7.6 tables, a part of no table becomes a fixed detail); cell and UFO parts use the
  same code but have no test; an animation that only the missing part has is not played.
* Reproduce: `content_lookalike` with the host's creature changed to use a vehicle part of `Spore_Pack_03` in a civ
  mirror (not written yet).

## Tests: what G1 of 0.7.7 left open (2026-11-04, fix/w43-tests)
<a id="issue-g1-open"></a>

* Space: sync-check MISMATCH p0 46 m while the host flies a rescue with key pulses (BUG-0547); the speed slack uses
  the speed at the read. Not reproduced or changed here.
* Space: coop_space_death once kept the ship dead 47 s after the forced jump (BUG-0193); not seen since.
* Tribe: tribe_guest_tribes' fix-off forming failed 12 of 13 times on fix/w43-world-state's lanes 4/5; the test now
  says why the controller formed nothing (bake, tribe nouns, spawn markers) and retries only while it bakes; the
  cause on those lanes is not confirmed (BUG-0587).

## Creature: the host's drama UFO tries to take the guest's creature, the guest sees no ship (2026-11-04, player report 0.7.5)
<a id="issue-ufo-puppet"></a>

* What happens: in Creature the host's game starts its UFO visit (Drama Manager event kind 2); its ship beams at the
  guest's creature in the host's game, which does not rise; the guest's game shows no ship.
* Reproduce: creature fixture, `coop.drama start 2` on the host next to the guest's creature (lab: not run with a
  partner nearby yet).
* Known: docs/re/creature.md#creature-ufo-puppet (the start posts BT stimulus 2, the abduct tool's hit 0x10323E0
  gives a beam locomotion; the puppet is placed every frame by the mod). The guest's own event is held back on
  purpose (BUG-0486).
* Not checked: how the ship picks its creature; what the game does with an abducted avatar.
* Next steps: find the target pick of cAbductToolStrategy, keep puppets out of it on the host, or relay the visit.
* 2026-11-05 (fix/w44-guest-player2): the pick is the ship's BT node 0x0519E372 (docs/re/creature.md#creature-ufo-pick);
  `creature.ufo_puppet` keeps puppets out of it (not verified: in the lab the ship's BT stops after ~7 s and never
  picks). Still open: the guest does not see the host's ship.
* Ticket: BUG-0558

## Tribe: a guest's game crashes in a model's effect list after a camera jump (2026-11-04, player report 0.7.5)
<a id="issue-tribe-effect-list-crash"></a>

* What happens: the guest's game crashed (0xC0000005 at GOG 2024 0xA826F3) right after a double-click on the home
  icon in Tribe, after it had given members to the host.
* Reproduce: not reproduced (step 0: 8 gifts and the HUD's home button, which did not move the lab camera).
* Known: docs/re/tribe.md#tribe-model-effects-crash; the crash's own frames (GOG 2024): 0xC88F20+0x14,
  QuaternionToMatrix, 0xC8ABF0+0xD4 (the model's attached-effect loop), 0xE8C100 and the view update 0xE8E5B0
  (+0x23, +0x495), 0xC69BA0, 0xE8CD10: an object view brought into the camera's range starts its model's effects,
  one of which has a freed component.
* Not checked: which object's model (a mirror given to the host, an effect the relay attached).
* Next steps: a test that gives members and jumps the camera with the minimap's house icon (55, 918) double-click.
* Ticket: BUG-0575

## Tribe -> Civ: the evolve-in-place path and a sync-check MISMATCH between the two Civ editors (2026-11-04, test tribe_civ)
<a id="issue-tribe-civ-between-editors"></a>

* What happens: between the City Hall and the vehicle editor the host logs the Creature evolve-in-place lines for
  the Tribe editors, and its sync check reports its own NPCs at (0, 0, 0) (MISMATCH, 46 apart).
* Reproduce: `tools/lab.py run tribe_civ --lane N`; the host's log between the editors.
* Known: docs/re/tribe.md#tribe-civ-transition (last item). Both games still reach Civ.
* Not checked: whether a guest sees anything wrong then; whether the sync-check gate of a lab test trips on it.
* Fixed on fix/w44-world-state2 (unreleased): diag.stage_end and the notice, docs/re/tribe.md#tribe-stage-end.
* Ticket: BUG-0588
- BUG-0582: Tribe: the host's game faults at 0xD72745 every frame during its own creature attack event (lab, ~1 run in 3 of tribe_bounce_world; its game-over caption may not come then) (fixed on fix/w43-crashes, unreleased: tribe.attack_spot)
- BUG-0583: Tribe: a guest faulted in a citizen's Update (GetAbilityIndexByType) after leaving and joining again (lab, once in realign_tribe_rejoin) (guard on fix/w43-crashes, unreleased: tribe.leader_tool; not reproduced)
- BUG-0580: Tribe: the NPC tribes' food differs between the host and the guest (detector `Tribe:state:tribe_food`; `SPORE_DETECTOR=20 tools/lab.py run play_tribe`) (fixed on fix/w43-crashes, unreleased: wsync.tribe_food)
- BUG-0584: Creature: a caught fault on the host, a call through null from 0xB097C4 (once in a 44 min `long_creature`, lab 20261104-214938; analysed, not reproduced: docs/re/creature.md#creature-fruit-pool)
- BUG-0591: Tribe: in play_tribe the wsync rows tribe_rel and tribe_food stop reaching some villages on the guest from about 400 s on (detector rows; `SPORE_DETECTOR=20 tools/lab.py run play_tribe`)
- BUG-0592: Creature: after the guest returns from the main menu, the host's standing creature can stand 0.7 m under the ground for about 20 s, until it walks (`SPORE_DETECTOR=20 tools/lab.py run long_creature_short`). Fixed on fix/w44-height (2026-11-05, creature.own_ground)
- BUG-0593: Civilization: a city the player took can stay the NPC's on the guest, with that civilization's relations and money (detector rows; `SPORE_DETECTOR=20 tools/lab.py run campaign_space`)
- BUG-0594: Tribe: a totem pole on the guest only before the move to Civ (`SPORE_DETECTOR=20 tools/lab.py run tribe_civ`)
- BUG-0595: Space: the guest's money reads nan in the detector's state row (`SPORE_DETECTOR=20 tools/lab.py run campaign_space`)
- BUG-0596: Creature: a species has a relation in one game only (`SPORE_DETECTOR=20 tools/lab.py run long_creature_short`)
- BUG-0575: Tribe: the guest crashed after double-clicking the home icon (0xA826F3) (guard on fix/w44-crashes, unreleased: game.model_fx; not reproduced, the freeing of the effect's part not found: docs/re/tribe.md#tribe-model-fx-guard)
- BUG-0584: Creature: a fault on the host, a call through null from 0xB097C4 (fixed on fix/w44-crashes, unreleased: wobj.fruit_saved + game.fruit_pool; reproduced by `crash_fruit_eat`: docs/re/creature.md#creature-fruit-pool-guard)
- BUG-0600: Tribe: a guest's game plays none of the hit and fight sounds of the members' fights (the host's 40+ in a
  40 s fight, the guest's 0; `coop.audio list` on both after `coop.tribe act 7`).
- BUG-0591: Tribe: in play_tribe the wsync rows tribe_rel and tribe_food stop reaching some villages on the guest from about 400 s on (detector rows; `SPORE_DETECTOR=20 tools/lab.py run play_tribe`) (fixed on fix/w44-world-state2, unreleased: wsync.tribe_pos)
- BUG-0592: Creature: after the guest returns from the main menu, the host's standing creature can stand 0.7 m under the ground for about 20 s, until it walks (`SPORE_DETECTOR=20 tools/lab.py run long_creature_short`)
- BUG-0593: Civilization: a city the player took can stay the NPC's on the guest, with that civilization's relations and money (detector rows; `SPORE_DETECTOR=20 tools/lab.py run campaign_space`) (fixed on fix/w44-world-state2, unreleased: wsync.city_owner, wsync.civ_rel, wsync.civ_money)
- BUG-0594: Tribe: a totem pole on the guest only before the move to Civ (`SPORE_DETECTOR=20 tools/lab.py run tribe_civ`) (fixed on fix/w44-world-state2, unreleased: a detector read of the host's end of Tribe, docs/re/tribe.md#tribe-stage-end)
- BUG-0595: Space: the guest's money reads nan in the detector's state row (`SPORE_DETECTOR=20 tools/lab.py run campaign_space`) (fixed on fix/w44-world-state2, unreleased: a detector parse)
- BUG-0596: Creature: a species has a relation in one game only (`SPORE_DETECTOR=20 tools/lab.py run long_creature_short`) (fixed on fix/w44-world-state2, unreleased: detector reads, docs/re/creature.md#creature-species-only)
- BUG-0575: Tribe: the guest crashed after double-clicking the home icon (0xA826F3) (guard on fix/w44-crashes, unreleased: game.model_fx; not reproduced, the freeing of the effect's part not found: docs/re/tribe.md#tribe-model-fx-guard)
- BUG-0584: Creature: a fault on the host, a call through null from 0xB097C4 (fixed on fix/w44-crashes, unreleased: wobj.fruit_saved + game.fruit_pool; reproduced by `crash_fruit_eat`: docs/re/creature.md#creature-fruit-pool-guard)
- BUG-0602: Civilization: one building of a city stands at another place in the guest's game (detector `Civilization:planet:building_*`; `SPORE_DETECTOR=20 tools/lab.py run campaign_space`)
  Fixed on fix/w44-guest-player3 (unreleased, `mirror.fx`) except the attack animations' hit impacts: BUG-0603.
- BUG-0603: Tribe: a guest's game plays none of the hit impact effects of the members' attack animations (the
  animation event's per-target effects 0x682E8D4B / 0xF0D5A994 / 0xCFECC623, sound 0xD05B58ED; `coop_tribe_fight_sounds.py`
  prints the host's plays). docs/re/tribe.md#tribe-mirror-fx. (fixed on fix/w45-tribe, unreleased: effects.hit_targets,
  the event's object is the attack's target: docs/re/tribe.md#tribe-hit-impacts)
- BUG-0604: Cell: after the guest's level-up its screen showed only water (no cell drawn, nothing on screen for 7 min) in one cell_new_game run (`tools/lab.py run cell_new_game`; not analysed)
- BUG-0606: Cell -> Creature, 4 players: every guest's sync-check found the host's cell 359-740 apart right after the
  campaign's food 1000 shortcut in the Cell advance (lab 20261105-233139 campaign_ct#1, once; not analysed).
- BUG-0608: Tribe / Creature: a relayed world effect (a hit impact of BUG-0603) is made at the sender's absolute
  position: on a guest whose village ground is 5-6 m off the host's (BUG-0332, campaign planets only) it would be
  under or over the copies' feet (inferred, not seen; `CAMPAIGN_GROUND=1 tools/lab.py run campaign_ct` shows the
  ground difference when it happens)

## A remote body's error at the start of a walk over a bad network (2026-11-06, fix/w45-remote-bodies)
<a id="known-walk-start-latency"></a>

* Seen: body_trail_tribe_player (SPORE_NET=player): with drive.lead the guest's copies are within 0.2-0.8 m of the
  host's bodies once they walk, but 1.9-2.3 m (p90) in the first 0.75 s of a Tribe member's walk: the guest knows a
  start one latency (and a spike) late. What is left is the latency itself.
* Reproduce: `tools/lab.py run body_trail_tribe_player`; per-time analysis of the track JSON it writes
  (docs/re/creature.md#creature-remote-lead).
* Tickets: BUG-0425 (fixed part), BUG-0612 (the class's other parts)
  ground difference when it happens) (fixed on fix/w45-village-ground, unreleased: one ground for everybody,
  tribe.host_reload of BUG-0332)
- BUG-0617: Tribe / Civ: food a tribe member carries lies 1-3.5 m behind on the guest while the member walks, a guest
  member's own carried food is not in the host's game, and a few Civ bundles in other containers stay each game's own
  (the detector's `game_bundle` rows left after BUG-0548; `SPORE_DETECTOR=20 tools/lab.py run play_tribe`)

<a id="issue-tribe-lone-citizen"></a>

* What happens: in play_tribe the host's game sometimes has a citizen near the guest that stands still for 10-20 s and
  belongs to no tribe's member list; the mod does not mirror it, so the guest's game has nothing there (detector
  `Tribe:unmatched:citizen`, 1-3 of ~31 samples a run). What it is is not known yet.
* Reproduce: play_tribe with `SPORE_DETECTOR=20` and `coop_tribe_member_place.py --attach` (prints the object).
* Ticket: BUG-0620

- BUG-0622: Cell: once (lab 20261106-110218, a heavily loaded PC, the first load of a fresh game 4 s after the galaxy
  menu) the host's game faulted in its own Cell mode entry (the effect preload list at 0xE67610 ran past its block)
  and looped on faults; no co-op code was involved and 13 cold loads did not repeat it
  (docs/re/cell.md#cell-preload-fault). Reproduce: `tools/lab.py run cell_gone_play --cold --repeat N` under load.

## Player reports of 2026-11-06 (Discord, 0.7.8, Cell to Civ, two players) (2026-11-06, fix/w45-intake)
<a id="issue-discord-2026-11-06"></a>

Each line: what the players saw, what the logs show; reproduce and details in the ticket.
- Creature: every editor spend lowers the other player's evolution bar by the amount: the mod moves the shared DNA
  through AddEvolutionPoints, which also adds negative deltas to cPlayer +0x10F0 (the guest's bar fell to almost 0,
  the host's halved; the bars differ by one tier) (BUG-0630, docs/re/creature.md#creature-evolution-bar).
- Civ: the host's game crashed after ~2 h in one process with its 2 GB address space full (largest block 12 MB), in a
  model's vertex blend writing through a null buffer at +0x3995F0; ~740 MB of the drain in Creature (BUG-0631, see
  BUG-0621). 2026-11-06 (fix/w46-addr-space): the drain is the game's own cache of what it loaded (skins, models), the
  host filling it with its partner's surroundings too (no leak of the mod); core.mem_reserve gives a kept block back
  with a notice to save and restart (docs/re/graphics.md#graphics-address-space). Still open by nature: a long
  session on the 2 GB space (large-address flag off) can still fill it; see the ticket for the flag.
- Cell: a guest's kill is applied twice on the host (a giant piece of meat) (BUG-0632).
- Cell: the host cannot collect the part a kill dropped (BUG-0633).
- Cell: the guest's cell swims through other cells (BUG-0634).
- Cell: after the guest's level-up the bigger cells near it vanish and others appear (not BUG-0604) (BUG-0635).
- Cell: the guest can eat the same plant or meat piece twice: no tombstone of an eaten mirror (BUG-0636).
- Cell: after a guest's rejoin and the host's own-cell change at level 10, cells of another level (BUG-0637).
- Creature: a guest still in its own Cell editor when the host enters Creature plays its creature from another world
  (BUG-0345's rule, BUG-0638).
- Creature: the guest can attack the creatures of a nest evolving on the host (BUG-0639).
- Creature: the host's species migrates, the guest's game never claims the nest (respawn at the old nest, no DNA, no
  cutscene); the in-place path logged "migration 0 -> 0" (BUG-0640).
- Creature: spit does not interrupt charges between a guest and NPCs; some NPC strikes miss the guest (BUG-0641).
- Creature: a creature chosen in the co-op window changes only the avatar, not the nest and family (BUG-0642).
- Tribe: the guest's roster shows white squares instead of the member portraits (BUG-0643).
- Tribe: the NPC villages the guest's game makes have other colours (no colour copied in make_npc_tribes) (BUG-0644).
- Tribe: the guest cannot have more than 6 members, its village shows 12/6 (BUG-0645).
- Tribe: the guest does not hear the music of the dance around the fire (BUG-0646).
- Civ: the guest sees the host's ground vehicles as creature-like monsters (BUG-0647).
- Civ: the guest's military vehicles cannot shoot an enemy city hall nor capture it (BUG-0648).
- Civ: the guest does not see the host's name at the host's camera (BUG-0649).
- Also seen on 0.7.8, fixed unreleased in 0.7.9: the guest does not see the drama UFO (BUG-0558), city buildings
  rebuilt again and again after captures (BUG-0602).

## Tribe: a guest that joins while a member's body lies on the host shows no body (2026-11-07, fix/w46-tribe-missing)
<a id="issue-tribe-join-body"></a>

* What happens: tribe.member_body (BUG-0620) lets a mirror the guest already has lie where the host's body lies, but
  a guest spawns no mirror for a body entry: a guest that joins or reloads the world while the body lies on the host
  (10-20 s, at most 60 s) has none for it (the sync-check leaves bodies out since BUG-0664).
* Reproduce: tribe_dead_rejoin (`coop_tribe_dead_member.py --rejoin`): the guest's `coop.sync` never lists the body's
  key; watch the victim's place with `coop.census all` on both games.
* Known: inferred from the code (tribe.cpp, "no new mirror for a body"); not checked whether the shared save (written
  before the death in the test) or a later one holds the body as an object of the guest's own world.
* Not checked: what the guest's screen shows at the body's place.
* Fixed (2026-11-08, fix/w46-k8-open): `tribe.join_body` makes the body's mirror on the joined guest (test
  tribe_join_body).
* Ticket: BUG-0665
## Cell: no part token can be collected after the Goldie's demise tutorial (2026-11-07, fix/w46-part-token)
<a id="issue-cell-goldie-locks"></a>

* What happens: in the lab, after the shared food passes 120-150 (the game's one-time tutorial goldies_demise), both
  avatars keep +0x178 (and +0x16C, +0x17B, +0x17C) set and neither game collects a part token.
* Reproduce: Cell fixture, `coop.pool food 50` four times, `coop.pool tokens` shows `own_locks=0010`.
* Known: docs/re/cell.md#cell-goldie.
* Closed (2026-11-08, fix/w46-k8-open): not a mod bug. The cinematic waits for its button; the player's click or Esc
  ends it and frees the avatar, in a session too (cell_goldie, docs/re/cell.md#cell-goldie-button). Tests that pump
  food across 120-150 must press Esc or mark the tutorial played (`coop.pool mate nogoldie`).
* Ticket: BUG-0666
## Tests: the detector compares Cell positions across two world scales in a level change (2026-11-06, fix/w46-cell-p0)
<a id="issue-detector-cell-scale"></a>

* What happens: a `Cell:pos:cell` row (80-552 cells 7-14 m apart) in the one comparison that falls into a world
  scale tier change; filed under BUG-0480 by detector_report.py.
* Reproduce: `SPORE_DETECTOR=20 tools/lab.py run cell_levelup_view --lane N` (lab 20261106-224058 #1).
* Known: inferred to be BUG-0606's cause (raw positions of two games in different scales); worlddiff has no
  diag.cell_scale conversion. The guest draws the cells where they are.
* Ticket: BUG-0662
## Creature: each game evolves the NPC nests by itself (2026-11-07, fix/w46-creature-p0)
<a id="issue-herd-evolution-apart"></a>

* What happens: after the pack's DNA crosses the nests' evolution thresholds, every NPC herd gets its next
  generation (a new species) in each game at its own threshold; a nest the host's game keeps extinct evolves to a
  new species in the guest's game.
* Reproduce: `tools/lab.py run nest_evolve_probe --lane N` (lab 20261107-081734), compare the `coop.nest evolve` rows.
* Known: docs/re/creature.md#creature-herd-evolution-desync. Not known: what advances the generation +0xF0, and what
  the guest's screen shows at such a nest (the creatures are the host's NPCs).
* Ticket: BUG-0668

## Tribe: the guest does not hear the music of the dance at the fire (2026-11-07, player report 2026-11-06)
<a id="issue-tribe-dance-music"></a>

* What happens: the host hears music while its members dance around the fire, the guest does not.
* Reproduce: not reproduced in the lab (3 min idle with a 30 s day, a party order at the fire pit).
* Known: no theme music played on the host in those runs; the guest's mirrors play the same animations
  (docs/re/tribe.md#tribe-dance-music).
* Not checked: the dance at night with a goal open (the report's moment).
* Next steps: one host run with the dance, `coop.audio` on both games.
* Fixed unreleased (2026-11-07, fix/w46-tribe-dance): the party music 0x19DC06DF is relayed (`tribe.party_music`,
  docs/re/tribe.md#tribe-party-music).
* Ticket: BUG-0646

## Tribe: the guest's mirrors make almost no footstep sounds (2026-11-07, fix/w46-tribe-civ)
<a id="issue-tribe-mirror-footsteps"></a>

* What happens: footstep sound 0x4A776923 436 times on the host, 36 on the guest in 3 min.
* Known: FUN_009A6BD0 plays them while the animated creature's velocity (+0x1660) is above 0.1; mirrors have none.
* CORRECTION (2026-11-07, fix/w46-misc): 0x4A776923 is the foot's sound type, not a sound id; the host's footsteps were
  its epic's (the animation's epic flag), the guest's proxy of the epic had no flag. The mirrors' velocity was not it.
* Fixed unreleased (2026-11-07, fix/w46-misc): `npc.epic_steps`, docs/re/tribe.md#tribe-epic-steps.
* Ticket: BUG-0669

## Civ: the host's own building designs show as the guest's own creations (2026-11-07, fix/w46-tribe-civ)
<a id="issue-civ-host-buildings"></a>

* What happens (inferred): buildings of the host's own designs resolve to the guest's creation of the same id.
* Known: SetBuildingModel 0xBDB940 reads the civ's design key itself; vehicles are fixed (BUG-0647).
* Fixed unreleased (2026-11-07, fix/w46-misc): reproduced in the lab and fixed (`civ.host_buildings`,
  docs/re/civ.md#civ-host-buildings).
* Ticket: BUG-0670

## Tribe: a member the guest buys never reaches the host (2026-11-07, fix/w46-tribe-civ)
<a id="issue-tribe-guest-member"></a>

* What happens: the guest's game makes the member, the mirror reconcile removes it, the host has none.
* Fixed unreleased (2026-11-07, fix/w46-tribe-dance): the host makes it and it is the guest's (`tribe.guest_baby`,
  docs/re/tribe.md#tribe-guest-baby).
* Ticket: BUG-0671
* Fixed (2026-11-07, fix/w46-herd-evo): the host owns the evolution (wsync.herd_evo, test nest_evolve);
  docs/re/creature.md#creature-herd-evolution-owner.

## Space: a guest does not see the beam shots of the host's ships (2026-11-07, fix/w46-s1-sweep)
<a id="issue-space-beams"></a>

* What happens: the ships the host's game runs (the host's own, pirates, allies) fight in a guest's game without their
  beams; the hits still come from the host. Mirrors never fire in a guest's game (squadron.cpp h_FireTool) and only Civ
  shots are relayed (civ.shots, BUG-0477).
* Reproduce: play_space with SPORE_DETECTOR=20; `tools/detector_report.py <run>` lists
  `Space:host_only:default_beam_projectile`.
* Ticket: BUG-0677
* Fixed (unreleased, fix/w46-k56-space): the host relays its NPC ships' shots and a guest's mirrors fire them
  (`space.shots`, docs/re/space.md#space-ship-shots).
## Space: what the kept guest cargo hold does not cover (2026-11-07, fix/w46-space-items)
<a id="issue-space-kept-hold-limits"></a>

* What happens: a guest's own hold comes back after a rejoin (BUG-0678), but not when the host restarted its game
  meanwhile (memory only), not with changes made while the guest was not connected, cargo slots only grow, and a
  non-spice cargo item the host's copy lacks cannot be made again.
* Reproduce: `coop_space_items_rejoin.py` with the host restarted between the guest's leave and its join.
* Known: docs/re/space.md#space-kept-hold.
* Not checked: a guest that joins under another name (another player to the host).
* Next steps: a side file on the host per Space save (as docs/11-rivals.md#rivals-guest-colonies designs for colonies).
* Ticket: BUG-0679
* Fixed (unreleased, fix/w46-k56-space): the guest keeps its own record per host world on its disk (host restarts,
  changes while away), extra free slots go, plant / animal / artifact cargo is made by the game's factories
  (`space.keep_items_local`, `space.keep_items_slots`, `space.keep_items_cargo`,
  docs/re/space.md#space-kept-hold-limits). Still not covered: a guest that joins under another name or from another
  PC's profile.

## Monitor: the Cell drawn invariant during a level change (2026-11-07, fix/w46-detector-scale)
<a id="known-monitor-cell-drawn-scale"></a>

* What happens: cell_levelup_view can fail the lab gate on `MONITOR-VIOLATION drawn ... (limit 17.0 m, Cell)` right
  after a level change (1 of 4 runs, lab 20261107-143741 #1, 18.0 m).
* Inferred: the monitor's drawn invariant compares positions of two games in two world scales while the rescale runs
  (the class of BUG-0662 / BUG-0606); the partner line carries no scale.
* Reproduce: `tools/lab.py run cell_levelup_view --repeat 4`.
* Next steps: add the sender's scale to the partner line (or skip a pair whose scales differ) as worlddiff does.
* Fixed (unreleased, fix/w46-k7-findings): the own Cell trace line carries `wscale=` and the drawn rule compares in
  one scale (docs/06-testing.md#testing-monitor-cell-scale).
* Ticket: BUG-0681

## Creature: the host freezes after a guest's rejoin while its share save is never written (2026-11-07, fix/w46-advance-reg)
<a id="issue-creature-rejoin-share-freeze"></a>

* What happens: 4 players in Creature, a guest leaves and joins again; the host sends no state from then on (the
  guests hide its creature), its save for the rejoined guest's share writes no file ("no saved box and no file
  written ... saving again (try 2)", "(try 3)"), and about 30 s later the host stops for good (FROZE).
* Reproduce: seen once, campaign_tribe on lane 3 (lab 20261107-182231 #2, rel/0.7.10 4c1d891f);
  `SPORE_LANE=3 python3 tools/tests/coop_campaign.py --from creature --to tribe --minutes 2.0 --seed 953406079`.
* Known: the host's frames ran on between the rejoin and the last save post (DNA and save lines in its log).
* Not checked: the cause; whether v0.7.9 does the same (inferred not a 0.7.10 regression: nothing merged after
  e7d1734c touches the share path).
* CORRECTION (2026-11-08, fix/w46-k7-findings): the host's frames did NOT run on. Its last state reached the guests at
  s 86.3, 0.1 s after it handled Bob's leave, and its trace lines (end of on_frame) stop after s 80; every later line
  (the rejoin, the share save and its retries, DNA from the guests' messages) comes from the keepalive
  (coop.cpp keepalive_task: g_sess.update and world::tick from the window procedure when no frame came for 0.5 s).
  Inferred: the main thread sat in a nested message loop that was neither App::Canvas::Tick (SporeKit's game-loop
  fallback frame never started) nor Present; the share save needs the game's update, hence no file. The watchdog's
  dump (30 s) never reached the log (inferred: its SuspendThread + VirtualQuery stack walk can hang under Wine).
* Diagnostics since then: the keepalive logs, once per stall of 3 s, the main thread's call chain (return addresses
  into the game, user32 frames) and its windows (`keepalive: no frame for ...`, `keepalive: the main thread's
  windows ...`; test keepalive_stall). The next occurrence names the loop.
* Not reproduced in 4 more runs of the report's seed on fix/w46-k7-findings (see the ticket).
* Ticket: BUG-0687

## Tribe: the host's creature attack marker is not on the guests' maps (2026-11-08, fix/w46-n2-desyncs)
<a id="issue-tribe-attack-marker"></a>

* What happens: when the host's game runs a creature attack on the village (the Drama Manager's kind 7), its marker (an
  ornament of model 0x356EB8A) and minimap blip are only in the host's game; the guests see the attacking animals but not
  the marker. The detector reports it as `Tribe:unmatched:ornament` / `host_only:ornament`.
* Reproduce: campaign_tribe with SPORE_DETECTOR=20 (3 of 16 four-player campaigns on 2026-11-08); not yet on the fixture.
* Known: docs/re/tribe.md#tribe-attack-marker (the maker 0xD73930 -> 0xC9B140 -> 0xC911C0).
* Not checked: how the game removes the marker; why `coop.drama start 7` on the tribe fixture made none.
* Ticket: BUG-0740 (from BUG-0528)

## All stages: a model in a database the mod cannot read is built unchecked (2026-11-08, fix/w46-k2b-content-b)
<a id="issue-content-unreadable-model"></a>

* What happens: creations::ensure_model checks the parts of a model through the package file that answers it; a
  database without a file location (a folder database) cannot be read, and such a model is built as it is (log
  "creations: content: <kind> model ...: its records cannot be read here: built as it is").
* Reproduce: not reproduced (0 of 32157 lab logs; content_audit_<stage> shows no unreadable model).
* Known: every database of the GOG 2024 and Steam installs and of the profiles is a package file.
* Next steps: a mod installed as a folder database would show it; then read the record through the database's
  OpenRecord stream.
* Ticket: BUG-0727

## Creature: a guest's Summon Flock follows the host's creature after it came (2026-11-08, fix/w46-k2b-content-b)
<a id="issue-flock-follows-host"></a>

* What happens: since BUG-0736 the host's game makes a guest's Summon Flock next to the guest's creature and the flock
  joins the party's pack; the pack (cPosseSimulator, one per game) follows the host's creature, so the flock walks to
  the host over time. It defends the guest too (BUG-0735).
* Reproduce: flock_relay with the guest far from the host, then watch the members' distances (`coop.hp pack`).
* Known: the posse follows cGameNounManager +0x54; per-member following of a puppet is not in the game.
* Ticket: BUG-0736
## Cell: whether a guest's poison clouds hurt the host's creatures is not shown in the lab (2026-11-08, fix/w46-k2b-content-a)
<a id="issue-cell-guest-poison-damage"></a>

* What happens: since BUG-0716 the host's game makes a guest's poison clouds (from the guest's creation, through the
  game's own poison step). Whether they hurt a creature as the host's own clouds do is not seen: the lab fixture has no
  creation with a poison part, and the part written into a model's data (`coop.pool borrow poison graft`) makes clouds
  that hurt nothing even for the host's own avatar.
* Reproduce: a guest whose own cell has a poison part, next to a host creature (`coop.pool borrow status x p<id>` on
  the host: `puppet_clouds=`), the creature's health in the host's game (`coop.pool cell c<key>`).
* Known: docs/re/cell.md#cell-electric-attack (the poison step, the clouds, what the graft sets).
* Ticket: BUG-0716 (the clouds fixed; the damage not verified).
* Update (2026-11-12, fix/w48-small, BUG-0892): verified. A host creature put onto the clouds the host's game makes for
  the guest's puppet (`coop.pool place`) lost 6 hp in the host's game and the guest's mirror showed it (lab
  20261112-125720, 20261112-130016; with cell.puppet_poison off no cloud and no loss, 20261112-125843). The earlier "no
  loss" (lab 20261108-044202) had the creature only next to the clouds. Test cell_poison asserts it; nothing open here.
## Space: an NPC empire's store pays a different price in each game (2026-11-08, fix/w46-g4b-coverage)
<a id="issue-space-npc-store-prices"></a>

* Two players at the same NPC empire see different stores: each game generates its own (wanted spices and price
  factor at random). `coop_space_store.py`: the guest sold a Red Spice for 281, the host for 4,779 to the same empire.
  Both earnings go into the shared money, so nothing is lost, but the trade screens disagree.
* Fixed (unreleased, fix/w46-b1-space, `space.store_seed`): the store's fill is seeded from its planet in a session
  (docs/re/space.md#space-npc-store-seed). Left: a store the host's game made before the session started.
* Ticket: BUG-0747.
## Space: the host's copy of a guest's ship fails the sync-check while it flies key pulses (2026-11-08, fix/w46-final11-triage)
<a id="issue-space-guest-ship-path"></a>

* `sync-check: MISMATCH ... p: 1 apart (pN 30-80 m)` with N a guest's own id: the host's puppet of that guest's ship is
  a state behind on its path while the ship brakes or turns; `sync.own_path` (BUG-0547) takes back only the host's
  own ship (p0). Seen in campaign / campaign_space / play_space since 0.7.3. Nothing wrong to see in the game.
* Update (2026-11-08, fix/w46-b1-space): not reproduced in two-player runs (about 520 checks of a guest flying pulses,
  reversals, a disabled ship, spikes, a 12 fps host: 0 differences, docs/re/space.md#space-guest-ship-path); the lag
  explanation does not hold for a guest's own key (copy and digest share the link). The campaign cases persisted over
  the recheck and came while the host waited to share its world with a newcomer. `sync.own_path_guests` now logs a
  detail line for each p<guest> difference (copy and ship against the guest's received path): the next sighting says
  whether the copy was on the path. Ticket closed not reproduced; reopen with that line.
* Ticket: BUG-0758.
## Tribe: the host's chief jumps (~120 m/s) and a guest's mirror stays 10-12 m off (2026-11-08, fix/w46-final11-triage)
<a id="issue-tribe-chief-jump"></a>

* campaign_tc2, 4 players: `t: 1 apart (t4 11.5)`, the host's leader at 119.7 m/s, the guest's mirror at 0; once per
  run at most (0.7.10 and 0.7.11).
* Ticket: BUG-0759.
* 2026-11-08 (fix/w46-b1-tribe): not reproduced with 2 players (a teleport of 10-11.5 m, the chief and an NPC chief
  sleeping in the hut, the velocity held at 120 m/s, a 100 ms link: the mirror followed each time,
  docs/re/tribe.md#tribe-mirror-jump); the ticket is closed not-reproduced, the regression test is tribe_mirror_jump.
  Reproduce: campaign_tc2 (40 min, rare); next time save both games' coop.bodyrec rows (SPORE_BODYREC_DIAG=1).
## Tribe: a raid takes the NPC hut to health 0 and no conquest follows (2026-11-08, fix/w46-final11-triage)
<a id="issue-tribe-conquest-missing"></a>

* tribe_conquer_orders: 1 of 5 runs of 0.7.11 played no conquest cinematic in 60 s after the hut's health 0.
* Ticket: BUG-0761.
## Space: sculpting and colouring tools change the planet in one game only (2026-11-08, fix/w46-b1-space)
<a id="issue-space-sculpt-colour"></a>

* What happens: the tool palette's terrain sculpting (raise / lower / flatten) and planet colouring tools are not
  relayed; only the atmosphere / water / temperature deltas are (spacecoop.cpp K_TERRA). Inferred from the code.
* Reproduce: two games on `space_free` on planet 01460035, a sculpting tool used by the host (tab W-226).
* Ticket: BUG-0763.
* FIXED (2026-11-10, fix/w47-b2-space, unreleased): both are relayed to partners on the same planet
  (`space.terra_sculpt`, coop_space_sculpt_tool.py). Done with nobody else on the planet: still one game only (BUG-0900,
  below).
## Space: a guest's colony planner building is lost while the host is on another planet (2026-11-08, fix/w46-b1-space)
<a id="issue-space-planner-away"></a>

* What happens: since BUG-0751 the host builds a guest's planner building only when its own ship is on that planet;
  otherwise the host's world never gets it (the money is spent for both). Log `civ: space planner: ... not built`.
* Reproduce: coop_space_planner_build.py with the host's ship elsewhere.
* Ticket: BUG-0766.
* FIXED (2026-11-10, fix/w47-b2): the host keeps it until its ship is on that planet (civ.space_build_hold); the
  host's own colony buildings reach the guests too (BUG-0884). Open: whether a building the mod makes is kept when
  the planet is left and made again (BUG-0901).
* 2026-11-08 (fix/w46-b1-tribe): a test problem, fixed in the test (the hut at 0.25-0.5 still stood, raiders left the
  raid; docs/re/tribe.md#tribe-hut-fall).
## Found in the audit of fork PR #196: not fixed yet (2026-11-10, plan/w47-pr196)
<a id="issue-pr196-audit"></a>

Each line is one open ticket with its reproduction in "How to test" (plan 0.7.13):
* Creature guest crash risks from cached pointers: a proxy driven between the 1 s noun-list checks (BUG-0842), a
  freed cached nest herd (BUG-0843); 0.7.11 regression: destroy_proxy destroys an already destroyed proxy (BUG-0850,
  hotfix candidate).
* Tribe guest: RemoveMember through a stale mirror citizen (BUG-0844); a baby mirror spawned mid-growth (BUG-0857,
  suspected).
* Tribe -> Civ: a share save between the City Hall and vehicle editors (BUG-0849, suspected); a null animal pen at
  graduation (BUG-0856, suspected for our saves). Civ -> Space: the spacecraft editor under the launch pause
  (BUG-0855, suspected).
* Saves and shares: the watcher takes the specialty question (window 0x06318E78) for the saved box (BUG-0846);
  unreadable save files are left out of a share (BUG-0847); Windows staged slot move fails on a brief lock (BUG-0848).
* Adventures: two captains, the host crashes at the act change (BUG-0845, suspected); saves and the quit message in a
  standalone adventure (BUG-0854).
* Other: uninstaller weaknesses (BUG-0851), run-compressed paint headers skipped (BUG-0852), win_tests close race
  (BUG-0853), co-op buttons under a native modal with input_lock 0 (BUG-0858, suspected).

## Civ: vehicles get faster and faster during long sieges (2026-11-10, plan/w47-reports)
<a id="issue-civ-boost-stacking"></a>
* The city-alarm boost can take an already boosted speed as the vehicle's own (x1.5 per alarm cycle), and a boost
  forgotten while its vehicle lives is never taken back (docs/re/civ.md#civ-boost-stacking).
* Reproduce: a continuous NPC siege of a player city for several minutes; the defenders' `+0x218` grows.
* Tickets: BUG-0771, BUG-0773.

## Captures and conquests shown on one game only (2026-11-10, plan/w47-reports)
<a id="issue-capture-one-game"></a>
* Civ: a captured city goes to the player with the nearest vehicle, not the one who took it (BUG-0775, suspected).
* Tribe: a conquered village has no conquest row for the guests (BUG-0777, suspected).
* Reproduce: not yet; the player report had no files and no stage.

## Space: a guest's badges are the host's after a rejoin (2026-11-10, plan/w47-reports)
<a id="issue-space-badges-rejoin"></a>
* The badges and rank live in the host's save the guest loads again; nothing keeps the guest's own (as the cargo
  hold before BUG-0678).
* Reproduce: earn a badge as a guest, leave, join again.
* Ticket: BUG-0786.
## Core: session report and settings state survive a voluntary leave (0.7.12 only) (2026-11-10, plan/w47-core)
<a id="issue-core-sreport-leave"></a>

* What happens: after Leave / host / join (not a disconnect) a guest keeps its report upload and the previous host's
  settings table into the next session; a host keeps a running report round. Inferred from the code.
* Reproduce: the guest leaves while `coop.sreport status` says `guest=sending`, joins again (BUG-0770 How to test).
* Tickets: BUG-0770 (and BUG-0783: an Ask while busy waits 120 s; BUG-0780: the zip written in one main-thread call, suspected).
## Core: a leaver's I'm ready flag passes to the next player of its id (2026-11-10, plan/w47-core)
<a id="issue-core-ready-reuse"></a>

* What happens: a player that never sent a state keeps `g_ready` after leaving; the newcomer with its id counts as
  ready in the vote. Inferred from the code.
* Reproduce: BUG-0772 How to test.
* Ticket: BUG-0772.
## Net: hardening of untrusted input (names, discovery, half-open peers, device names) (2026-11-10, plan/w47-core)
<a id="issue-net-hardening"></a>

* What happens: received player names are not cleaned (BUG-0774); discovery answers any internet source (BUG-0776);
  16 half-open peers block joins (BUG-0778); `safe_rel` accepts DOS device names (BUG-0785). Inferred from the code.
* Reproduce: the How to test sections of the tickets.
* Tickets: BUG-0774, BUG-0776, BUG-0778, BUG-0785.

## Cell and Creature: findings of the code audit for 0.7.13 (2026-11-10, plan/w47-cellcreature)
<a id="issue-audit-cell-creature-2026-11-10"></a>

Read-only audit of main e49e1e23 (0.7.11.1); not checked in the running game. Each line is one open ticket (root cause,
fix idea, test in the ticket); "suspected" ones need a reproduction first.

* BUG-0795 (crash): a partner's effect message is played on a puppet freed between two frames (effects.cpp, BUG-0091 sibling).
* BUG-0796 (crash): a partner's animation is played on a Cell or Tribe puppet around a stage switch (on_remote_anim).
* BUG-0797 (bug): a Cell guest in another world (or still in Cell while the host is in Creature) gets an emptying pool.
* BUG-0798 (bug): a downed cell is held at its pre-rescale spot across a level change: no revive.
* BUG-0799 (bug): a knocked-out cell's poison still hurts and kills NPCs.
* BUG-0800 (bug): the guest's Summon Flock event is never forgotten: the host's own flock follows the guest.
* BUG-0801 (bug): votes wait 60 s when a guest plays another world (3-4 players).
* BUG-0803 (bug): NPC nests never evolve in a connected guest's own world.
* BUG-0805 (crash): proxy pointers used by MSG_DAMAGE / social handlers without a liveness check.
* BUG-0808 (bug): the social meter stays on screen after a leave mid social game.
* BUG-0811 (bug): the own editor's flags stay set after a refused Submit.
* BUG-0814 (crash, suspected): a carried rock stays held by a destroyed puppet.
* BUG-0817 (bug): the guest's mirror of the host's drama UFO goes into the guest's saves.
* BUG-0819 (bug, suspected): the BUG-0200 species alias also runs in the guest's own world.
* BUG-0821 (bug): the host's Cell kill ledger records a kill before refusing it.
* BUG-0823 (bug, suspected): cellsync::puppet_cell() without the pool index check.
* BUG-0825 (bug, suspected): a deferred destroy can hit a real creature at a reused address.
* BUG-0827 (desync, suspected): a whole swallow of a host cell feeds the guest while the cell lives on.
* BUG-0829 (desync, suspected): away DNA may move the guest's evolution bar twice.
* BUG-0831 (bug): a departed guest's social game goes on on the host.
* BUG-0833 (bug, suspected): nest egg mirrors leak their references at each guest world change.
* BUG-0835 (desync, suspected): touching a mirrored poison cloud counts as eating it.
* BUG-0837 (tooling): 0xC1B030 has two names in the .sym (docs/re/creature.md#creature-c1b030-two-names).
* BUG-0839 (bug): game::world_epoch() counts only Creature worlds (Tribe users of the epoch).

## Cell: a rename of an imported cell sends only metadata, the host crashes at 0xE83EC8 (2026-11-10, plan/w47-lineages)
<a id="issue-cell-metadata-only-rename"></a>

* What happens (fork finding, code audit on ours): a guest renames an imported cell in the Cell editor; the bundle
  has no bem record and the host faults building it (creations.cpp share_own / apply).
* Reproduce: see the ticket (2 instances, Cell, free rename of an imported cell).
* Ticket: BUG-0802.

## The mouse after the game saved box (2026-11-10, plan/w47-lineages)
<a id="issue-saved-box-cursor"></a>

* What happens: after every save the mod clicks the box's OK and the game reads the mouse at that point for ~5 s
  (sporekit virtual cursor); an OK button outside the window is clicked forever and never confirmed.
* Reproduce: `coop.save`, then watch the cursor / the box (tickets).
* Tickets: BUG-0804, BUG-0806.

## Smaller findings from the Lineages fork review (2026-11-10, plan/w47-lineages)
<a id="issue-fork-review-small"></a>

* Live Cell state goes to a guest still loading the world (suspected bandwidth cost): BUG-0809.
* `coop.ui show|btn|font|tree` cast a typed number to a window pointer (console crash): BUG-0812.
* A nest mate roaming beyond the native reply radius never answers the mating call (suspected): BUG-0815.

## Space: a colony building the mod builds may not survive leaving the planet (2026-11-10, fix/w47-b2)
<a id="issue-space-mod-building-kept"></a>

* What happens (suspected): the game makes a planet's cities again from its record when it becomes the active planet
  (a house destroyed at run time came back); a building made by build_in_city (a partner's planner building) may not
  be in that record, so it would vanish when the ship leaves and lands again. Not checked.
* Reproduce: docs/tickets BUG-0901 (How: free the plot with the planner's own demolish, not `coop.civ unbuild`).
* Ticket: BUG-0901.
* FIXED (2026-11-10, fix/w47-colony, unreleased): confirmed (lab 20261110-201410: the mod's building gone after leaving
  and landing); the game writes a live city into its cCityData only through City_WriteCityData (the planner's exit),
  the mod now calls it after its colony building (`civ.space_city_data`, coop_space_city_keep.py).
## Space: sculpting and colouring done alone stay in one game (2026-11-10, fix/w47-b2-space)
<a id="issue-space-sculpt-alone"></a>

* What happens: the sculpting / colouring relay (BUG-0763) reaches only partners whose ship is on that planet at the
  hit; a partner who lands later or rejoins sees the old terrain and colours. Inferred from the code.
* Reproduce: space_free, the guest sculpts / recolours 01460035 alone (coop_space_sculpt_tool.py's clicks), then the
  host lands there: coop.ground at the spot and `coop.space sculpt` colours differ.
* Ticket: BUG-0900.
* FIXED (2026-11-10, fix/w47-colony, unreleased): a partner's hits for a planet this game is not on are kept and done
  5 s after landing there (`space.sculpt_hold`, coop_space_sculpt_tool.py --away). Still open: a player who joins or
  rejoins after the hits does not get them.

## Tribe looks the review of key frames found (2026-11-10, feat/w47-visual)
<a id="issue-tribe-review-looks"></a>

* What happens: with the same fixed camera on both games (same_view_tribe), the guest draws the host's chief without
  the chief's staff the host's game shows (BUG-0906), and the guest shows a partner's name tag over empty ground with
  no member under it (BUG-0907; also seen in play_tribe's start frame).
* Reproduce: `tools/lab.py run same_view_tribe --lane N`, then `tools/frames_review.py <run>` and open the
  same_view_tribe sheets (lab 20261110-201619).
* Tickets: BUG-0906, BUG-0907.
* FIXED (2026-11-10, fix/w47-tribe-looks, unreleased): the members' handheld item is replicated (`tribe.held_item`,
  docs/re/tribe.md#tribe-held-item), the pointer has no name in Tribe (`tribe.pointer_tag`,
  docs/re/tribe.md#tribe-name-tags); tests tribe_held_item, tribe_name_tags.

## Tribe: the chief's staff is bigger on the guest's screen; a test's guest-side chief size check (2026-11-10, fix/w47-tribe-looks)
<a id="issue-tribe-staff-size"></a>

* What happens: with the held items replicated (BUG-0906) the guest draws the host's chief's staff about 1.2-1.3x
  bigger than the host does (sheet 008 of lab 20261110-214352). `tribe_chief_removed` fails its check "guest: the new
  chief is 1.3x its size" (1.58, 1.20; also with the branch's switches off).
* Reproduce: `tools/lab.py run tribe_held_item --lane N` + `tools/frames_review.py <run>`; `tools/lab.py run
  tribe_chief_removed --lane N --retry 0`.
* Known: inferred only: the item model is sized at the attach, the mod's 1.3x chief size comes after the host's attach
  and before the guest's; the guest's chief ratio is read against the guest's own base size while the scale field
  sets the host's size. docs/re/tribe.md#tribe-held-item.
* Not checked: citizen vt 0xE0, the model's scale on both games.
* Tickets: BUG-0911 (the test), BUG-0912 (the staff).
* FIXED (2026-11-10, fix/w47-tribe-looks-2, unreleased): the held model's size is replicated (`tribe.item_scale`,
  docs/re/tribe.md#tribe-item-size); the test compares the guest's chief sizes with the host's game.
* Still open: a guest's copy does not play the host member's staff swing (BUG-0914).
* FIXED (2026-11-10, fix/w47-colony, unreleased): a partner's hits for a planet this game is not on are kept and done
  5 s after landing there (`space.sculpt_hold`, coop_space_sculpt_tool.py --away). Still open: a player who joins or
  rejoins after the hits does not get them.

## Creature: the second attacker stops behind the partner's creature (2026-11-10, fix/w47-play-bots)
<a id="issue-creature-attack-behind-partner"></a>

* A player who attacks an animal the partner already fights, coming from the partner's side: the attack key walks
  the creature up and stops it about 2 m short, behind the partner's creature; further presses do nothing until the
  player walks around by hand. A click on the animal often picks the partner's creature in front of it (the attack
  key then does nothing). docs/re/creature.md#creature-walk-and-use-blocked, #creature-combat-click-target.
* Reproduce: two games on the creature fixture, combat stance; the host clicks an animal and presses 1, then the
  guest clicks the same animal from the host's side and presses 1 (the probes of fix/w47-play-bots, 2026-11-10).
* Ticket: BUG-0913.

## Creature: a caught fault in the game's reach check on a stale combat target (2026-11-11, fix/w47-lab-memory)
<a id="issue-creature-target-gap-fault"></a>

* In the campaign's Creature play with four players a guest's game caught one fault, `0xC0000005 at 0x3F800000`
  inside the game's `Ability_TargetGap` (the reach of an attack on the avatar's combat target): one of the two
  creatures was no live object any more. The game went on. Not known whether the caller was the play bot's test
  command `coop.abilities reach` or the game's own ability use (then a player can hit it). Seen twice in one night
  (campaign: a guest at 18 min; long_creature: the host at 27 min), each a second after a hunt's kill; both tests fail.
* Reproduce: `SPORE_DETECTOR=20 tools/lab.py run campaign --lane 9` (lab 20261111-002733 of fix/w47-lab-memory, the
  first guest at 18 min); not reproduced on purpose yet.
* Ticket: BUG-0917.
* CORRECTION (2026-11-11, fix/w47-target-gap): fixed (unreleased). The caller was the test command
  `coop.abilities reach` (the return address above the game function's frame is coop.dll `c_abilities`); it now
  calls the game only on a live creature of the object list (BUG-0917). The game's own ability use reads the same
  stale field (the game never clears the avatar's target when its creature is destroyed): the mod clears it at the
  destroy (BUG-0918). docs/re/creature.md#creature-avatar-stale-target, test `avatar_stale_target`.

## Tests: commands that read last tick's tables without the game's object list (2026-11-11, fix/w47-target-gap)
<a id="issue-test-commands-stale-tables"></a>

* What happens: nothing seen yet. A code audit for BUG-0917 (console commands run between frames) found two more
  commands of the play bots that use pointers of the mod's tables of the last tick with only `object_alive` (a read
  of the pointer's own +0x21) or no check: `coop.targets all` (npc::sync_entries, npc.cpp: `g_host_npcs` with
  `g_seen_now`, the proxies; tribe.cpp's entries: reads of position and orientation only, no calls) and
  `coop.status` in Tribe (tribe.cpp status: `game::scale(c)`, a virtual call, on the chiefs of `g_chief` without
  `active()`; coop_long_session.py asks it right after stage changes).
* Reproduce: not reproduced. `g_seen_now` is not rebuilt while the simulation stands (pause, the death caption, a
  cinematic); the guest's proxy table is checked against the object list once a second.
* Known: `coop.npc list` had the same pattern with virtual calls (body_print, noun_id on a cached herd) and checks
  the object list since BUG-0917. Safe by the audit: `coop.targets` (plain), `coop.npc`, `coop.team`, `coop.avatar`,
  `coop.status` in Creature, `coop.social`, `coop.dna`, `coop.cam`, the other forms of `coop.abilities`.
* Not checked: `coop.uistate`, civ::for_each_target, spacecoop::nav_entries.
* Next steps: the same one-pass check against `game::for_each_object` in sync_entries and the tribe status.
* Ticket: BUG-0919. FIXED 2026-11-12 (fix/w48-rest, `npc.entries_listed`): reproduced for the Tribe status (a drop and
  the status in the same pump); the entries and the status ask the game's object list.

## Key-frame review of the 0.7.12 final check (2026-11-11, plan/w47-frames)
<a id="known-keyframes-0712"></a>

Found by eye in the sheets of lab 20261111-044257 (54 sheets); details and how to test in the tickets.
* Creature, creature.mode host: the guest's screen is black with no HUD 15 s after the host's evolution and the
  guest's own refused evolution request (one_creature, 3 of 4 runs; the test passes on the mode). Ticket: BUG-0920.
  FIXED 2026-11-11 (fix/w47-one-creature-black, `core.evo_flag_clear`): the refused request left the game's
  editor-pending flag set (docs/re/creature.md#creature-editor-pending-flag).
* Tribe: after a Creature -> Tribe change in the session the guests' roster shows white squares for every member,
  the host's has the portraits (campaign, campaign_ct; not with the Creature fixture's species). Ticket: BUG-0921.
  Fixed 2026-11-11 (fix/w47-roster-portraits, creations.bundle_png).
* Tribe: the host sat in the game-over caption ("Alas! Your population...") for the last 40 s of play_tribe while the
  guest played on; the test's game-over rule counts the guest's members and never pressed OK. Ticket: BUG-0922.
* The host shows "X appeared in the world" twice within 0.4 s at a join (cosmetic). Ticket: BUG-0923.
  Fixed 2026-11-11 (fix/w47-roster-portraits, notify.appeared_once).
* Tests: seven key frames are shot in an editor, a cinematic or a pause menu, or with the camera on a bare slope.
  Ticket: BUG-0924. FIXED 2026-11-12 (fix/w48-rest): key frames wait for the games to settle (docs/06-testing.md#testing-w48-rest).

## Creature: a partner's name tag floats well over a low, long creature (2026-11-11, fix/w47-one-creature-black)
<a id="issue-creature-tag-height"></a>

* What happens: the name tag of a partner stands 1.5-2 m over its creature when the creature is low and long (the
  Creature fixture's red species): with the camera close and steep the tag is drawn over the background, about a
  body length away from the creature, and reads as a tag with no creature under it.
* Reproduce: `one_creature`, key frames `host_creature` and `evolved` (host: "Bob", guest: "Alice"); the same
  place on the screen in lab 20261111-044257 and 20261111-064331, so not a timing of the puppet's
  respawn. A tall creature (play_creature, the guest's own) has the tag just over its head.
* Known: the tag's height is `bounding_radius * 1.3 + 0.3` over the creature's origin (modes.cpp creature_tag):
  the radius of a long body is its half length, not its height.
* Not checked: the model's real height (a bounding box) as the source.
* Next steps: none planned (cosmetic).
* Ticket: BUG-0929 (fixed on fix/w48-labels, unreleased: `creature.tag_height`, the tag at the creature's posed head;
  the radius was not the cause: the rest-pose box and the radius are both a metre over the crouched body,
  docs/re/creature.md#creature-posed-top-portrait)
## Creature: NPCs keep plain pointers to a partner's puppet that was destroyed in a fight (2026-11-11, fix/w47-final12)
<a id="issue-creature-stale-puppet-pointers"></a>

* What happens: nothing seen yet (no fault, no stop in 20 removals with the puppet's block freed). The fields are a
  use of freed memory if the game reads them later; the stimulus fields of the same kind ended the host's game
  (BUG-0456, BUG-0926).
* Reproduce: `SPORE_LANE=2 python3 tools/tests/coop_stale_refs.py --rounds 6 [--kill-first --watch 6]`: the lines
  `ai noun=018EB45E +0x694 / +0x6D8 / +0x68C`, `object noun=018EB45E +0x354..+0x370`, `+0x5D0`.
* Known: docs/re/creature.md#creature-stimulus-attacker (the holders, the block's lifetime).
* Not checked: what the fields are, who reads them.
* Next steps: name the writers in Ghidra, clear the fields in the destroy hook (mods/coop/gamefixes.cpp).
* Ticket: BUG-0930. FIXED 2026-11-12 (fix/w48-rest, `npc.stale_last_attacker`): the "ai" holders were the creature's
  cModifiers (free slots' stale data, never read); the last attacker's reference kept the block alive and is released
  now (docs/re/creature.md#creature-stale-holders).
## Seen in the key frames of the second 0.7.12 final check (2026-11-11, plan/w47-frames2)
<a id="issue-frames2-0712"></a>

* Tribe: the guest's roster shows its members' cards red with an empty health bar after minutes of play while the
  host's roster has them healthy (play_tribe mid and end, campaign guests 2 and 3; lab 20261111-090547 and
  20261111-044257). Not analysed. Ticket: BUG-0935
* Tribe: members at rest at the fire sit or crouch on one game and stand on the other, both ways (same_view_tribe
  views 2 and 3, tribe_name_tags). Probably the idle animations are not relayed, as in BUG-0914. Ticket: BUG-0936
* Creature: the guest's HUD portrait keeps the first species after its creature changed (appeared_once) or after the
  host's evolution in creature.mode host (one_creature). Ticket: BUG-0937 (fixed on fix/w48-labels, unreleased:
  `creature.hud_portrait`, docs/re/creature.md#creature-posed-top-portrait)
* Civ: the galaxy menu's logo and legal lines over the play of a guest that joined 11 s after its menu came up
  (campaign_space, seen once). Ticket: BUG-0938. FIXED 2026-11-12 (fix/w48-rest, `world.menu_splash`,
  docs/re/creature.md#creature-menu-splash)
* Tribe: right after Creature -> Tribe the host draws an arrow "504 m" to the planet's centre for a guest that has
  no chief yet (campaign, one frame). Ticket: BUG-0939
* (2026-11-11, fix/w47-arrow-origin) BUG-0939 fixed: a partner without a place in this world (no chief yet and its
  pointer never put on the planet: position 0 0 0) has no arrow, blip or name (`find.placed`).

## Civ: a guest's vehicle purchase made no vehicle and no refusal while four players bought at once (2026-11-11, campaign, fix/w47-final12b)
<a id="issue-civ-buy-lost-at-once"></a>

* What happens: play_civ printed `PROBLEM Bob bought a vehicle in city 0 ... and the host made none (money 1000.0 ->
  0.0)` once (rel/0.7.12 lab 20261111-090547, campaign, 09:56).
* Reproduce: not reproduced; four bots buying vehicles in the first seconds of the Civ play with 3000 shared money.
* Known: three purchases of 1000 were made on the host in 14 s, `rejected=0`, `buys_refused=0`, the guest's
  `cmds_sent=0` shortly before; the last 1000 went to another player's purchase around the click. Inferred: the
  guest's own game refused the click for lack of money and nothing was sent (a race the bot's check does not know).
* Not checked: the guest's button state and money at the click.
* Next steps: play_civ `buy` counts "the money ran out meanwhile" by the guest's own money and `cmds_sent`.
* Ticket: BUG-0940. FIXED 2026-11-12 (fix/w48-rest): the race made on purpose (civ_buy_race): the guest's own game refuses
  the click, nothing is sent or lost; play_civ counts it as buy_broke.

## Space: a connected guest is not taken along when the host loads another Space save (2026-11-11, fix/w47-final12b)
<a id="issue-space-load-not-followed"></a>

* What happens: the host loads another Space save while a guest is connected in Space; the guest keeps playing its
  copy of the old save (the host's ship is shown there) until it leaves and joins again.
* Reproduce: two games in the space fixture; copy the host's slot to Game9 with the .spo renamed; `coop.load Game9
  <name>` on the host (lab 20261111-105829, 20261111-105831: no "receiving world" on the guest before its rejoin).
* Known: since BUG-0933 the guest hears the host's new save and holds the shared money meanwhile (docs/07-modes.md#modes-host-save-follow).
* Not checked: whether the host offers the world at all in this case, what a guest in another star system does.
* Next steps: decide whether the guest follows (as in the gated stages) or is told.
* Ticket: BUG-0941
* Fixed (2026-11-12, fix/w48-space): the guest follows; the host shares its world when it loads another Space save
  file (`space.load_follow`, docs/re/space.md#space-s1-0713).

## Tribe: a fault storm in the game's resource code on a guest after the host loaded its Tribe world again (2026-11-11, campaign, fix/w47-final12b)
<a id="issue-tribe-reload-fault-storm"></a>

* What happens: 813 caught faults `0xC0000005 at 0x008E8230 Resource::PFIndexModifiable::GetFileCount (read 0x154)` on
  a guest in Tribe, a 2 s hitch and a fault storm report; the game goes on.
* Reproduce: seen once, fix/w47-final12b lab 20261111-113158 (campaign, lane 2, Bob), 14 s after the host's reload of
  its Tribe world while the guest realigned (villages and tools removed, BUG-0564).
* Known: calls 00C90741 00C30069 00CD3770 00BA266E 00BA1EE0 00B5D229 00CDF46C; in no other log on this machine.
* Not checked: the callers, which index is null.
* Next steps: Ghidra on the callers; a test with a host reload in Tribe and a realigning guest.
* Ticket: BUG-0942 (fixed on fix/w47-getfilecount, unreleased: realign.village_goal. Not resource code: the
  guest's goal card was on a village its realign destroyed, the card's text function reads the hut of a tribe without
  members with no null check; docs/re/tribe.md#tribe-gone-village-mission; test tribe_bounce_goal)

## Tribe: a member thrown up by a hard blow stays on the ground on the guests' screens (2026-11-11, fix/w47-final12c)
<a id="issue-tribe-member-toss-guests"></a>

* What happens: on the host a member that takes a blow of 60 hp and more flies about 5 m up and lands 1.5-3 s later;
  the guests see it stand where it was.
* Reproduce: tribe_member_air (prints "the guest's mirror of #1 was at most 0.0x m over its ground"), or
  `coop.tribe pincer <leader> <other member> 100` on the host of the tribe fixture.
* Known: the mirrors keep their own height (BUG-0329, BUG-0444); the host's height over its ground is not sent for
  members. docs/re/tribe.md#tribe-member-toss.
* Not checked: the mirror's animation during the throw.
* Next steps: 0.7.13: a height-over-ground trailer for members while they are up.
* Ticket: BUG-0946

## Tribe: after a rejoin in Tribe the guest's ground round a village the host made live is 4.5-4.9 m off (2026-11-11, fix/w47-final12c)
<a id="issue-tribe-rejoin-village-ground"></a>

* What happens: the rejoined guest's animals (and whatever stands there) are 4.5-4.9 m lower than on the host round
  the village; everything stands on its own ground, so it shows as objects cut by or floating over the other
  player's view of the slope only where the two views are compared (the campaign's "ground height differs" note).
* Reproduce: seen once, rel/0.7.12 lab 20261111-151535 (campaign, Carol, rejoin at s 1473 in the Tribe play, the
  village made by the host at s 1290.9 at (-43.37 -504.67 -98.57)).
* Known: the host's stamp came from 0x0109DFBF, the rejoined guest's from 0x01091981
  (docs/re/tribe.md#tribe-terrain-stamps); the guests that were there when the village was made agree with the host.
* Not checked: the share save's stamp list at the rejoin; whether a second load on the guest evens it out.
* Next steps: 0.7.13: a two-game test (the host forms a village, the guest leaves and joins, `coop.terrain` round it).
* Ticket: BUG-0947

## Creature: the host's name tag over empty grass on the guest's screen (2026-11-11, plan/w47-frames3)
<a id="issue-creature-tag-empty-grass"></a>

* What happens: on the guest the tag "Alice" stands on an open slope with no creature under it; the only creature of
  the host's species in the picture is about 450 px away. On the host both creatures stand 2-3 m apart, tagged.
* Reproduce: seen once, rel/0.7.12 lab 20261111-151535, play_creature "mid" frame
  (`out/lab/20261111-151535/frames/sheets/038_play_creature_02_mid.jpg`).
* Cause (2026-11-11): not a missing or stale puppet. The labels of the overlay (name tags, arrows) are projected with
  the viewer as it is at Present, which is ahead of the picture just drawn while the camera turns; at rest the tag
  is over the creature. The same in v0.7.11.2. The play bots' camera drags make it hundreds of px; for a player it
  should be a tag that slides a little during a turn (not measured).
* Reproduce: `tools/lab.py run tag_camera` (shots inside a camera turn: `frames/tag_camera/tagcam_turn_N.jpg`).
* Ticket: BUG-0948 (fixed on fix/w48-labels, unreleased: SporeKit `kit.fix drawncam`, the labels projected with the
  camera the frame was drawn with, docs/re/graphics.md#graphics-drawn-camera)

## Find each other: arrows and name tags drawn over each other and over the HUD (2026-11-11, plan/w47-frames3)
<a id="issue-find-labels-overlap"></a>

* What happens: two partners in one direction get their arrow labels on top of each other (unreadable); an arrow can
  sit inside a notification card; Civ unit tags stand on the minimap and the bottom bar.
* Reproduce: 3-4 players; rel/0.7.12 lab 20261111-151535 sheets 016 (campaign_ct play-tribe, Bob), 017
  (campaign_short play-cell, Bob), 019 (campaign_short play-creature, host), 036 (play_civ end, host).
* Next steps: a layout pass for the labels and HUD rectangles they keep out of.
* Ticket: BUG-0949 (fixed on fix/w48-labels, unreleased: `find.layout`, docs/08-ui.md#ui-label-layout)

## Tribe and Civ: kept pointers checked by the object's own memory (2026-11-12, fix/w48-freed)
<a id="issue-tribe-civ-kept-pointers"></a>

* What happens: nothing seen yet; about 60 places in tribe.cpp and civ.cpp keep a game pointer across frames (chiefs,
  the target ring, the epic, held tools, vehicle and city tables) and check it with `object_alive`, which a freed
  block or a new object of the same type at that address passes (the class of BUG-0842 / BUG-0844, which crashed
  players' games).
* Reproduce: not tried per site; the tools are `coop.npc reusehunt` / `coop.tribe reusehunt`
  (docs/06-testing.md#testing-freed-block-reuse).
* Known: docs/re/creature.md#creature-freed-block-reuse (a block comes back within 0.3-1.3 s).
* Next steps: `game::LiveRef` at each site, a lint against `object_alive` on stored pointers.
* Ticket: BUG-0951
* Fixed on fix/w48-freed2 (2026-11-12): checked per site (BUG-0951's six groups); the reachable ones were the Tribe
  mirrors' other users (BUG-0955); the kept tables and references keep the serial now (`tribe.kept_refs`,
  `civ.mirror_lifetime`).
## Fixed on fix/w48-saves (2026-11-12): saves and the world share
<a id="issue-saves-w48-fixed"></a>

* Fixed (0.7.13): BUG-0846 (the saved box watcher and the game's questions), BUG-0804 (the mouse after the box),
  BUG-0806 (an OK outside the window), BUG-0847 (unreadable save files in a share), BUG-0848 (the staged move on a
  brief lock), BUG-0849 (a share save in the end of Tribe: reproduced as the fault at 0xBCAB07), BUG-0854 (saves and
  the quit in an adventure: reproduced at GetPlanetRecord+0x2D). The entries above that name them are history.
* Not reproduced: BUG-0817 (the guest's UFO mirror does not come back from a Creature save).

## Space: a guest that earned a badge faults when it loads the host's world at a rejoin from the same game (2026-11-12, test, fix/w48-reports)
<a id="issue-space-badge-rejoin-fault"></a>

* What happens: the guest earns a badge, leaves, joins again from the same running game; 4 ms into its load of the
  host's world (slot Game2) it faults at a changing address outside the exe (0xC0000005 / 0xC0000096 / 0xC000001D,
  edx=0x00420065) and dies without a crash report. With space.keep_badges on and off.
* Reproduce: `BADGES_RESTART=0 SPORE_DETECTOR=20 python3 tools/lab.py run space_badges_rejoin --lane 4 --retry 0`
  (9 of 10 runs).
* Known: not with the guest's game restarted before the rejoin; not for a host that earned a badge and loads its own
  save; not without an earned badge (space_items_rejoin). Inferred: something made at the badge's earning (its
  caption, card or event log entry) is used after the old Space world is gone.
* Next steps: why no crash report is written; the same in a solo game.
* Ticket: BUG-0956
## Cell: a partner's poison clouds hurt the other player (2026-11-12, test: fix/w48-cell)
<a id="issue-cell-partner-poison"></a>

* What happens: next to a player whose cell has a poison part, the partner's cell takes damage from those clouds in its
  own game and is knocked out, although players do not hurt each other in Cell.
* Reproduce: `coop_cell_ko_poison.py --who guest` without the guest's `coop.pool invulnfor` (the host's cell grafted
  with the poison part, the guest 6 m away): knocked out within ~20 s (lab 20261112-070110).
* Known: the host's clouds reach the guest as mirrors; the guest's game applies their contact to its own cell
  (inferred). docs/re/cell.md#cell-c1-0713.
* Not checked: the guest's clouds (made by the host for its puppet) on the host's cell.
* Ticket: BUG-0958
* Fixed (unreleased, fix/w48-pass, 2026-11-12): cell.partner_poison; the guest's clouds never hurt the host's cell
  (the game spares its avatar from them). docs/re/cell.md#cell-partner-poison.

## Cell: the host's trace calls a refused kill "applied" (2026-11-12, test: fix/w48-cell)
<a id="issue-cell-kill-trace"></a>

* What happens: the support trace's eat line says "applied" for a knocked-out guest's kill that the next line refuses.
* Reproduce: `coop_cell_kill_refused.py`, the host's game log.
* Ticket: BUG-0959
* Fixed (unreleased, fix/w48-pass, 2026-11-12): the line says "refused (knocked out)" (cell.ko_trace).
* Fixed (unreleased, fix/w48-new, 2026-11-12): a destroyed window in the window manager's list of modal windows that
  PopModal made the modal one (game.dead_modal_list); no report because Wine cannot dispatch a fault with esp outside
  the stack (kit.fix offstack writes one now). docs/re/space.md#space-modal-list-crash.

## Creature: the attack key sometimes does nothing; a stop beside the partner without a bite (2026-11-12, test: fix/w48-pass)
<a id="issue-creature-walk-use-stuck"></a>

* What happens: (a) after the attack key the guest's creature does not move toward its target at all, also on further
  presses (12 s); (b) with friendly fire off, coming past the partner's creature it stops beside it 1.4-2 m from the
  animal and does not bite.
* Reproduce: `coop_creature_partner_pass.py` prints them ("stopped by: no start", "beside the partner"), about 1
  round in 5 for (a) and 1 in 15 for (b). docs/re/creature.md#creature-partner-pass-rel.
* Ticket: BUG-0964, BUG-0965
* Fixed (unreleased, fix/w48-walk, 2026-11-12): not a player bug. The test's `coop.npc gopos` put the guest's creature
  at the terrain's height under a nest mound; inside the mound's collision Havok held it in every direction (a), also
  after a few steps toward the animal (b). gopos puts the point onto the game's surface (tools.gopos_surface); test
  walk_start. docs/re/creature.md#creature-walk-held-in-mound.

## Tests: unit's LAN discovery check can fail while another lane runs unit (2026-11-12, test: fix/w48-walk)
<a id="issue-unit-discovery-parallel"></a>

* What happens: `unit` fails in tests/net_tests.cpp test_discovery (`found.size() == 1`) once in a smoke while other
  lanes ran their smokes; a rerun passes.
* Reproduce: `unit` on two lanes at the same moment (the test hosts on a fixed port of 127.0.0.1).
* Ticket: BUG-0969

## Civ: wild creatures drift apart between host and guest (2026-11-12, rel/0.7.13)
<a id="known-civ-wild-creatures"></a>

* What happens: in the Civ stage wild creatures are not synced. Herds move, flee and die separately in each game, so the
  guest can see (and click) a creature the host's game no longer has there. Since BUG-0970 such an order is not lost.
* Reproduce: play_civ for ~9 min, compare `coop.census creatures` on both games near a herd.
* Ticket: BUG-0973
* Fixed (unreleased, fix/w49-civ, 2026-11-13): the host owns them (npc.civ_wild, the Tribe stage's NPC proxies), test
  civ_wild_sync (docs/re/civ.md#civ-wild-sync).
* Fixed (unreleased, fix/w48-last, 2026-11-12): the checks hosted on the fixed port kDefaultPort + 19 and asked the
  whole range, where another copy of the tests and the other lanes' games (they answer 127.0.0.1) live. They host on
  an ephemeral port and ask only it (Discovery::ports); test unit_parallel (3 copies at once).

## Tribe: a same-view still shows the host's avatar and a chief in other poses on the guest (2026-11-12, test: fix/w48-last)
<a id="issue-tribe-same-view-avatar-pose"></a>

* What happens: same_view_tribe view 1 (lab 20261112-172240, run 1 of 3): the host's creature crouches at the fire on
  the host, its puppet on the guest stands about 1 m off in a stepping pose; Bob's chief is mid-step on the guest only.
* Reproduce: `lab.py run same_view_tribe --repeat 3`, compare the 01_view1 pairs.
* Known: seen once; the other runs' views agree. Not checked whether it is an animation phase at the still's moment.
* Ticket: BUG-0972
* Fixed (unreleased, fix/w49-mirror, 2026-11-13): a relayed restart of a gesture that waited behind the running one
  came back after the next relayed animation and the idle fix left it (it was not the last relayed start): the guest's
  copy of the chief stayed in a gesture for up to 37 s while the host's stood. Such an animation is ended now
  (`tribe.mirror_stale_anim`, test tribe_mirror_stale); the gesture's moment follows the host's too (BUG-0988,
  `tribe.mirror_phase`, test tribe_mirror_phase). docs/re/tribe.md#tribe-mirror-pose-phase.
* Fixed (unreleased, feat/lab-speed, 2026-11-12): the test hosts on a free port of the discovery range under its own
  process's name and counts only that game (docs/06-testing.md#testing-lab-speed).

## Cell: a guest at a high level dies when it joins a host world at a lower one (2026-11-12, crash: feat/lab-speed)
<a id="issue-cell-join-lower-level"></a>

* What happens: the guest's food drops from the level it had (327, level 4) to the host's (0) at the join, and the
  next tile pass faults in `Simulator::Cell::ShouldCullCell+0x190` (0xC0000005 at 0x00E5FA50, from PopulateTiles);
  the guest's game is gone without a crash report.
* Reproduce: two games in the `cell` fixture, food raised to level 4 (cell_particles does this), then the host loads
  the fixture again and the guest rejoins (the lab's warm reset). 27 more games lost in warm resets of the recorded
  runs, 25 in Cell (mostly cell_coop), probably the same.
* Ticket: BUG-0975
* Fixed (unreleased, fix/w48-cellcull, 2026-11-12): the game's own bug (a game alone dies on the same fall), reached
  only through the mod's shared food total. PopulateTiles writes its active set into a stack buffer of 511 without
  a bound; after a fall of several levels the world scale is still the old one for ~3 s and the set has thousands
  of tiles. No tile pass runs now while the scale is more than one level above its target (`cell.tile_cap`); test cell_level_drop. docs/re/cell.md#cell-level-fall.

## Tests: cell_levelup_view fails about half its runs on the level-ups (2026-11-12, test: fix/w48-cellcull)
<a id="issue-cell-levelup-view-ups"></a>

* What happens: on a +150 change the guest loses 70-100 % of the cells on its screen while the host's game loses
  0-60 %; the test's average check fails in about half the runs (also before BUG-0975's fix, and with its switch off).
* Reproduce: `tools/lab.py run cell_levelup_view --lane N --repeat 4`.
* Ticket: BUG-0976

## Civilization: a guest's city purchase asks the host for the city's specialty (2026-11-12, test: fix/w48-fmisc)
<a id="issue-civ-guest-buy-specialty"></a>

* What happens: the guest buys an NPC city; the host's game shows "You've bought out this military city ... Choose
  the city's specialty" (a modal box) and stands paused until the host answers; the guest is never asked.
* Reproduce: `tools/lab.py run civ_buy_city` (it prints `specialty question: host Military | guest None`); key
  frame 026 of rel/0.7.13 lab 20261112-175447 (the box on the host only, `busy host: paused` for 20 s).
* Known: the purchase is made in the host's game for the guest (`buys_done` on the host, civ.buy_city BUG-0877), so
  the game's own question (0xCF7A30, capture type != specialty: box 0xBD9330 + Pause, docs/re/civ.md section on
  GameCiv_IsPlanetOwned) comes up there. In civ_owners_reload a box left up by the test survived the host's quit to
  the galaxy menu and the load of the save (key frame 030); a player cannot quit with the box up the same way (not
  checked).
* Next steps: answer the box on the host by the guest's choice (forward the question to the buyer), or take the
  city's own specialty for a guest's purchase.
* Ticket: BUG-0982
* Fixed (unreleased, fix/w49-civ, 2026-11-13): the question goes to the city's owner (civ.specialty_buyer), test
  civ_buy_city (docs/re/civ.md#civ-specialty-buyer).
## Tests: walk_start_walkin with every fix off crashed in DXVK after two caught memcpy faults (2026-11-12, test: fix/w48-d3d9)
<a id="issue-fixoff-dxvk-crash"></a>

* What happens: 18 ms after `coop.fix all off` (solo, Creature, the partner gone 3 s before) the host's game catches
  a fault in ucrtbase memcpy on the main thread (the console's frame), another 1 s later, then crashes in DXVK 3.1.1's
  CS thread (d3d9.dll+0x11395B, a command list with a null command pool: damaged heap). Seen once (lab
  20261112-175447); the same test passed on fix/w48-walk. Only with every fix off; not seen with fixes on.
* Reproduce: `tools/lab.py run walk_start_walkin --lane N --repeat 10` (not reproduced yet).
* 2026-11-12 (fix/w48-fui): seen again on lane 3 (rerun 20261112-205503 #1, a caught fault only); 6 clean runs on lanes 4
  and 5 (walk_start_walkin, fixoff_clean). The fault log now prints `module calls:` (return addresses into our DLLs)
  to name the caller next time.
* FIXED (2026-11-12, fix/w48-fui): the cause was core.adapters' off side (Wine's GetAdaptersAddresses on the main
  thread, BUG-0286); the switch is unsafe now, `all off` leaves it on.
* Ticket: BUG-0977

## Creature: a joining guest's creature stands inside the host's creature (2026-11-12, key frames: fix/w48-fui)
<a id="issue-join-same-spot"></a>

* What happens: on a join into Creature both creatures stand at one point, drawn inside each other, until one walks;
  the two games show the pair in other poses.
* Reproduce: any test on the creature fixture (key frames of play_creature start, same_view, find_layout).
* Known: the guest's avatar starts where the host's save has the player's creature (inferred, not analysed).
* Next steps: put the joining avatar a few metres aside on the game's surface.
* Ticket: BUG-0989
* Fixed (unreleased, fix/w49-mirror, 2026-11-13): confirmed (a rejoin on the fixture: 0.06 m apart for 20 s). The
  guest's creature is put 5 m beside the host's once per arrival (`core.join_apart`, test creature_join_apart).
  docs/re/creature.md#creature-join-apart.

## Creature: the host's camera looked into the ground at the end of a campaign creature play (2026-11-12, key frames: fix/w48-fui)
<a id="issue-camera-in-ground"></a>

* What happens: the host's picture was only terrain (no own creature), the guests' normal. Seen once
  (lab 20261112-175447, campaign_short play-creature).
* Reproduce: not known.
* Ticket: BUG-0990
* Not reproduced (fix/w49-mirror, 2026-11-13): a scan of the key frames of every lab run on this machine (321 run
  folders, 886 Creature stage frames of host and guests) by sky and contrast found this one frame only; the other
  flagged frames were the death screen's top view or dark scenes. Closed; reopen with the camera's height over the
  ground when it shows again.

## Tests: play_tribe's planted desync no longer fails it (2026-11-12, test: feat/lab-speed)
<a id="issue-play-tribe-plant"></a>

* What happens: `PLAY_TRIBE_GUEST_CMDS="coop.tribe delay 0.6"` should make play_tribe fail its `sync t*` check (the
  guest's mirrors 0.6 s late); it passes at 5 and 10 min, the probe's best lag is 0.00 s. play_tribe has no known
  FAIL case.
* Reproduce: `PLAY_TRIBE_GUEST_CMDS="coop.tribe delay 0.6" tools/lab.py run play_tribe --lane N`.
* Ticket: BUG-0974
## Space: switching Rivals to Allies while a guest is joining gives the wrong shared money (2026-11-13, audit 0.7.14)
<a id="issue-rivals-merge-unknown-budget"></a>

* What happens: in Rivals a guest joins or rejoins; the host switches to Allies before the guest's game is in Space
  and has its budget back. The merge adds the guest's whole current money (the host's save money, or the shared
  total) instead of its budget; a rejoiner's own budget is lost.
* Reproduce: not run; switch to Allies while the guest loads (steps in the ticket).
* Known: by code (space_rivalry.cpp on_state / host_apply / apply_pending_money); the doubling case is inferred.
* Ticket: BUG-1029
* Fixed (unreleased, fix/w49-money, `space.merge_known_budget`): the merge credits every guest (a rejoiner its kept
  budget, a newcomer 0); a guest with an unknown budget sends no correction; a newcomer to Rivals starts with 0.

## Space: in Rivals at war, the host's escorts and a guest cannot damage each other (2026-11-13, audit 0.7.14)
<a id="issue-war-escort-hits"></a>

* What happens: a guest at war with the host is attacked by the host's escorts and Defenders, but its ship takes no
  damage; its shots at the host's escorts do nothing either.
* Reproduce: Rivals, declare war, fly near the host's escort; not run.
* Known: by code, the BUG-0420 friendly filter (squadron.cpp) and the host's empire id given as the attacker.
* Ticket: BUG-1032
* Fixed (unreleased, fix/w49-space, `space.war_npc_hits`): at War the hits count both ways (owner decision 1).

## Space: a gift or a sale right after a guest's rejoin is lost (2026-11-13, audit 0.7.14)
<a id="issue-trade-before-restore"></a>

* What happens: a tool gift, a spice sale to the guest's colony or an offer the guest accepts in the first seconds
  after its rejoin goes into the hold that its kept hold then replaces; the sender was told it arrived.
* Reproduce: give a tool within about 20 s of the guest's rejoin; not run.
* Known: by code, K_TOOL / K_SELL / answer_offer do not wait for inv_restore_pending (space_trade.cpp).
* Ticket: BUG-1034
* Fixed (unreleased, fix/w49-space2, 2026-11-13): gifts and sales wait for the restore, offers too (`space.trade_wait_restore`); FAIL lab 20261113-022524, PASS 20261113-022524-2.

## Space: old partners' colonies come back as allies in a new session (2026-11-13, audit 0.7.14)
<a id="issue-allies-end-pending"></a>

* What happens: if a session ends while the player is on an ally's mirror planet and the player then goes to the
  menu and joins or hosts another Space session, the old partners' mirror colonies appear as frozen allies.
* Reproduce: not run; the steps in the ticket.
* Known: by code (space_allies.cpp tick returns outside Space before the pending cleanup); trigger 5 of BUG-0038.
* Ticket: BUG-1036
* Fixed (unreleased, fix/w49-space2, 2026-11-13): `space.allies_end_pending`; FAIL lab 20261113-023145, PASS 20261113-023145-2.

## Space: a mission reward tool is never given while the host has Space contracts off (2026-11-13, audit 0.7.14)
<a id="issue-owed-tool-contracts-off"></a>

* What happens: a partner's mission reward tool that comes while the guest is outside Space is owed and never paid
  while the host's session settings have Space contracts off.
* Reproduce: not run.
* Known: by code, owed_tick runs only in the contracts feature's tick.
* Ticket: BUG-1037
* Fixed (unreleased, fix/w49-space2, 2026-11-13): `space.owed_always`; FAIL lab 20261113-022716, PASS 20261113-022655.

## Space: an armada wave without ships waits forever (2026-11-13, audit 0.7.14)
<a id="issue-armada-empty-wave"></a>

* What happens: if a wave's raid brings no ships in 30 s, the contract resumes the same raid every 30 s instead of
  starting a new one.
* Reproduce: not run (needs a raid that brings no ships).
* Known: by code, space_contracts.cpp armada_tick.
* Ticket: BUG-1038
* Not reproduced (fix/w49-space2, 2026-11-13): the game keeps no empty raid running for 30 s (labs 20261113-022716, 20261113-023145); the abort is kept as hardening (`space.armada_empty_wave`). BUG-1038.

## Space: the host's colony spice drops after a world load in the session (2026-11-13, audit 0.7.14)
<a id="issue-colony-spice-old-world"></a>

* What happens: after a guest loads another world in the same session (or after a Rivals period), its older and
  lower colony spice values are sent as "collected" and written into the host's colonies.
* Reproduce: not run.
* Known: by code, space_planets.cpp g_gc is not tied to the world epoch.
* Ticket: BUG-1039
* Fixed (unreleased, fix/w49-money, `space.colony_spice_epoch`): the guest's last-known values are cleared by another
  world or a Rivals period.

## Space: a partner's terraforming can make another player's game fault (2026-11-13, audit 0.7.14)
<a id="issue-terra-rec-unchecked"></a>

* What happens: when a partner terraforms, the other games write the planet's record through the game's
  GetPlanetRecord with no checks. A game that has not generated that star's planets, or is not in Space, can fault
  (a null read in the game).
* Reproduce: not seen. A partner terraforms a planet of a far star while you are elsewhere or load another world.
* Known: spacecoop.cpp apply_terra_rec (inferred from code; BUG-0284 shows the game's read does no checks).
* Ticket: BUG-1042
* Fixed (unreleased, fix/w49-space, `space.terra_rec_checked`): only a generated planet of a known star, in Space.

## Space: "Fly to" a partner at the galactic core costs energy (2026-11-13, audit 0.7.14)
<a id="issue-finale-fly-energy"></a>

* What happens: from the galaxy view the finale's "Fly to" uses the game's paid travel. Energy is spent, and a ship
  with no energy takes damage. A ship disabled after the order still flies.
* Reproduce: not seen. Near the core, galaxy view, low energy, "Fly to" a partner.
* Known: space_finale.cpp fly_step (observed in code).
* Ticket: BUG-1045
* Fixed (unreleased, fix/w49-space, `space.finale_fly_free`): the galaxy step goes through teleport_in_galaxy.

## Space: a guest sees a host NPC ship fire a burst of 4 shots for one (2026-11-13, audit 0.7.14)
<a id="issue-space-shot-burst"></a>

* What happens: a host ship that fires again 1 to 2.3 s after a pause shows 4 shots on the guest (or none).
  Cosmetic: the copies hurt nothing.
* Reproduce: not seen. Watch a host escort or pirate that fires in short bursts.
* Known: the host's shot count restarts at 1 while the guest still has the old count (observed in code).
* Ticket: BUG-1046
* Fixed (unreleased, fix/w49-space, `space.shot_count`): the host's shot count outlives the 1 s list.

## Space, 3-4 players: "Give 10 to <player>" gives the spice to someone else (2026-11-13, audit 0.7.14)
<a id="issue-space-give-recipient"></a>

* What happens: the button names co-op's give target (a pick made in Tribe or Civ stays), but the spice goes to the
  first other player of the session. In Space the ">" picker is hidden.
* Reproduce: not seen. 3 players: pick the third player with ">" in Civ, go to Space, click Give.
* Known: give_spice ignores the recipient (observed in code).
* Ticket: BUG-1050
* Fixed (unreleased, fix/w49-space, `space.give_pick`): the spice goes to the named player; ">" in Space.

## Creature, Tribe: a fight sound or effect can keep playing on a guest's copy of a host creature (2026-11-13, audit 0.7.14)
<a id="issue-mirror-fx-keys"></a>

* Fixed (unreleased, fix/w49-life, BUG-1049): the table ends with the session and the world, and a full table
  stops its oldest effect on the guest (`mirror.fx_keys`).
* What happens: the host's list of effects it relayed a start for is never cleared. When it fills (256), the stop
  of one effect is no longer sent, and that effect keeps running on the guest's copy.
* Reproduce: not seen; long Creature or Tribe sessions with many fights.
* Known: mirror_fx.cpp g_keys (observed); whether the list fills in real play is inferred.
* Ticket: BUG-1049

## Creature, Tribe: a host animal knocked aside slides back on the guest instead of jumping (2026-11-13, audit 0.7.14)
<a id="issue-npc-snap-dead"></a>
* Fixed (unreleased, fix/w49-small, BUG-0997): the snap compares this frame's path point, not the aim
  (`npc.place_now_snap`); test npc_snap (median 0.03 s with the fix).

* What happens: when the host's animal is thrown aside or put back by its game while it walks, the guest's copy
  closes the 2-7 m at catch-up speed over up to about 2 s instead of being placed there at once.
* Reproduce: not run; npc_walk_player with a host-side 5 m teleport of a walking NPC.
* Known: by code (high confidence): npc.place_now (BUG-0757) aims the proxy one frame ahead, so drive::walk_place's
  snap test (driver.h) never holds for a moving proxy.
* Ticket: BUG-0997

## Tribe: after joining another (or a restarted) host the guest sees no Tribe updates (2026-11-13, audit 0.7.14)
<a id="issue-tribe-cycle-not-reset"></a>

* Fixed (unreleased, fix/w49-life, BUG-1051): the tracker starts over with every session and world
  (`tribe.cycle_reset`, `civ.cycle_reset`).
* What happens: a guest that played Tribe with one host and joins another host, or the same host after it
  restarted its game, without restarting its own game drops every Tribe snapshot as an older cycle: the host's
  members do not move, appear or go on the guest until the new host's counter passes the old one.
* Reproduce: play Tribe as a guest, leave, restart the host's game, join again; `coop.status` on the guest shows
  `older_chunks=` growing.
* Known: tribe.cpp g_cyc / g_cycle_ids are never reset (code reading, not seen at runtime). Workaround: restart the
  guest's game before joining.
* Ticket: BUG-1051

## Tribe: a chief "saved" by a partner's member dies at the next blow (2026-11-13, audit 0.7.14)
<a id="issue-tribe-chief-rescue-hp"></a>
* Fixed (unreleased, fix/w49-small, BUG-1052): 30 % of game::max_health (`tribe.rescue_max`); test tribe_chief_rescue
  (168 hp chief: 50.4 on both games).

* What happens: with the Chief aura setting on (the default), "<A> saved <B>'s chief" leaves the chief 0.3 hit
  points instead of 30 % of its health.
* Reproduce: a partner's member next to a chief that takes a killing blow (code reading, not seen at runtime).
* Known: the rescue reads the maximum from the citizen's +0x5D4 (1.0), the field BUG-0745 found wrong for the heal.
* Ticket: BUG-1052

## Tribe: the host's game reloads its save once in a later session (2026-11-13, audit 0.7.14)
<a id="issue-tribe-stale-host-reload"></a>

* Fixed (unreleased, fix/w49-life, BUG-1054): the reload due is forgotten when the host's world changes
  (`tribe.host_reload_reset`); in the same live world it stays due on purpose (BUG-0332).
* What happens: if a session ended in the seconds after the host's live Creature to Tribe change (before the world
  went out), the first world share of a later session in Tribe makes the host's game load its own save again.
* Reproduce: the guests leave right after the host enters Tribe live; then a new join while the host plays Tribe
  (code reading, not seen at runtime).
* Known: world.cpp g_reload_due survives the session end.
* Ticket: BUG-1054

## Tribe: the guest's copy of a host member keeps a tool the host's member put down (2026-11-13, audit 0.7.14)
<a id="issue-tribe-tool-zero"></a>
* Fixed (unreleased, fix/w49-small, BUG-1043): each field has its own accepted range, tool and hunger take 0
  (`fields.zero_values`); test tribe_zero_fields.

* What happens: the field relay drops the value 0, so "no tool" (and hunger 0) never reaches the guest. The guest's
  copy keeps the old tool type.
* Reproduce: not seen. A host member takes a weapon, then goes back to no tool; read +0x102C on both games.
* Known: fields.cpp drops every value under 0.001 (observed in code).
* Ticket: BUG-1043

## Cell: a copy of a host cell on a guest can go NaN for good (2026-11-13, audit 0.7.14)
<a id="issue-cell-mirror-nan"></a>

* What happens: on a guest, a mirror whose own soft body went NaN in the guest's cell step is never repaired: it
  drifts away or vanishes, and the guest's own cell touching it can go NaN too (then the BUG-0299 heal puts it back).
* Reproduce: not seen at runtime; 3-4 player Cell sessions are the likely place. Planned test: NaN written into one
  mirror's particles.
* Known: by code (modes.cpp cell_move adds `want - pos` with a NaN pos to every particle; cellsync.cpp h_Soft turns
  the particles by a NaN angle); no NaN check for mirrors.
* Fixed (unreleased, fix/w49-cell, BUG-1006): a mirror with a non-finite field is rebuilt at the host's pose before
  it is moved, and the turn skips a NaN angle (`cell.mirror_nan_heal`).
* Ticket: BUG-1006

## Cell: a host creature a guest's jaw finishes off turns its kind against the host (2026-11-13, audit 0.7.14)
<a id="issue-cell-chunk-kill-host"></a>

* What happens: when the last chunk a guest's mouth tears off kills a host NPC, the host's game counts the kill as
  the host's own cell's, so that species turns on the host's cell, not on the guest.
* Reproduce: not seen at runtime; a guest with a jaw part kills a host NPC by chunks.
* Known: by code (cellsync.cpp MSG_CELL_HIT type 6 calls h_KillCell with the host's avatar as the killer; the eat
  path uses the guest's puppet).
* Fixed (unreleased, fix/w49-cell, BUG-1008): the kill is the guest's puppet's, and a dead cell refuses the hit
  (`cell.chunk_killer`).
* Ticket: BUG-1008

## Session: with late join off a new player with a name already seen (the default "Player") still joins (2026-11-13, audit 0.7.14)
<a id="issue-late-join-seen-name"></a>

* What happens: the host turned late join off and started; a new player whose name was used earlier in the session
  (two friends who kept the default "Player") joins as "Player 2". With a player limit below 4, a join with the name
  of a player that is loading (silent 2 s) goes over the limit.
* Reproduce: three games, late join off, two guests named Player; the second joins after the start (not run).
* Known: session.cpp counts any seen name as a rejoin even with the rejoin token on; the old entry of that name is
  not retired (observed in code).
* Ticket: BUG-1001
* 2026-11-13 (fix/w49-net): fixed (`coop.fix net.join_seen`): after the start a player comes back only by its rejoin
  token (kept for the same host and name on a leave), without a token by a name nobody has and that dropped recently;
  every live entry counts against the limit. Tests: net_tests test_join_seen, lab join_late_names
  (docs/04-netcode.md#netcode-n2-join-input).

## Civ, Space: a shared money line names the wrong player or a false "earned" after two spends at once (2026-11-13, audit 0.7.14)
<a id="issue-shared-cause-floor"></a>

* What happens: when the host and a guest spend the shared money at the same moment and the pool hits 0, the
  guests' feed can say the host earned money it did not earn, or credit the whole spend to the guest; the money
  itself is right.
* Reproduce: Civ, 300 in the pool, host and guest buy at once (not run).
* Known: shared.cpp adds the guest's full change to applied/causes although the floor cut it (observed in code).
* Ticket: BUG-1009
* Fixed (unreleased, fix/w49-money, `shared.cause_clamped`): the host counts what the floor let through.

## All: the last session summary is missing from reports when the game folder has non-Latin letters (Windows) (2026-11-13, audit 0.7.14)
<a id="issue-summary-non-ascii-path"></a>

* What happens: coop-last-session.txt is not written or read when the path to the mod's logs folder has letters
  outside the ANSI code page, so the next problem report has no summary line at its top.
* Reproduce: Spore in a folder with a Cyrillic or CJK name on Windows; end a co-op session; the file is absent.
* Known: diag_stats.cpp calls fopen on a UTF-8 path (observed in code).
* Ticket: BUG-1011
* Fixed (unreleased, fix/w49-ui, 2026-11-13): `diag.summary_wide`; FAIL lab 20261113-032710, PASS 20261113-032833.

## Session report: a long non-Latin host name ends in a broken character in the guest's report question (2026-11-13, audit 0.7.14)
<a id="issue-sreport-host-cut"></a>

* What happens: "<host> asks for your problem report" shows the host's name cut to 40 bytes, so a CJK name of 14
  or more characters ends in a broken character.
* Reproduce: a host named with 14 CJK characters, a session report round (not run).
* Known: sreport.cpp calls substr(0, 40) on the UTF-8 name (observed in code).
* Ticket: BUG-1013
* Fixed (unreleased, fix/w49-ui, 2026-11-13): `core.sreport_host_cut`; FAIL lab 20261113-032307, PASS 20261113-032426.

## Update: Try again shows the last download's progress for a moment (2026-11-13, audit 0.7.14)
<a id="issue-update-retry-progress"></a>

* What happens: after a failed update, Try again first shows the old "Downloading ... N %" until the new download
  reports progress.
* Reproduce: a failing update download, then Try again (not run).
* Known: autoupdate.cpp never resets g_got / g_total (observed in code).
* Ticket: BUG-1015
* Fixed (unreleased, fix/w49-ui, 2026-11-13): `core.update_busy`; FAIL lab 20261113-032710, PASS 20261113-032833.

## UI: text typed into the co-op window under a caption or the game saved box stops at half its length (2026-11-13, audit 0.7.14)
<a id="issue-locked-edit-utf8"></a>

* What happens: while a caption or a modal game box holds the input, the mod types the player's keys into the co-op
  text line itself. A name or chat line in Cyrillic, Greek or CJK stops at half its limit (a third for CJK), DEL is
  taken as a character, and an emoji becomes two replacement characters. Normal typing is not affected.
* Reproduce: type 30 Cyrillic letters and an emoji into the chat while a caption holds the input (not run).
* Known: locked_edit_apply (coop_ui.cpp) counts UTF-8 bytes against the UTF-16 limit and encodes each UTF-16 unit
  on its own (by code, not seen at runtime).
* Ticket: BUG-1027
* Fixed (unreleased, fix/w49-ui, 2026-11-13): `core.ui_locked_edit_utf16`; FAIL lab 20261113-032307, PASS 20261113-032426.

## All stages: after a caught fault inside the game's Present the co-op stops while the game draws on (2026-11-13, audit 0.7.14)
<a id="issue-present-depth-stuck"></a>

* What happens: a fault inside Direct3D's Present (in the driver, or in a SporeKit task pumped by a message
  dispatched inside Present) that the game's own handler catches leaves SporeKit's Present depth set: no SporeKit
  frame runs again, so no co-op ticks, no network updates and no outside-frame console commands, while the game
  keeps drawing. A fault in an overlay handler leaves the overlay's scene open instead.
* Reproduce: not seen at runtime; needs a test command that faults inside Present.
* Known: sporekit/d3d9hook.cpp (plain g_present_depth++/-- around o_Present / o_SwapPresent; frame_cut_off does not
  reset the depth); observed in code, reachability inferred. Related to BUG-0966 (there the frames went on).
* Ticket: BUG-1024
* Fixed (unreleased, fix/w49-kit, 2026-11-13): `kit.fix presentunwind` resets the depth after the unwind and ends
  the overlay pass's scene; seen at runtime before the fix (lab 20261113-010320: no frames; 20261113-010700-2: the
  overlay pass dead, the back buffer held). docs/02-modkit.md#modkit-present-unwind

## Creature: after a Cell session the partner's creature shows its own full health for a while (2026-11-13, fix/w49-life)
<a id="issue-puppet-hp-after-cell"></a>
* CORRECTION (2026-11-13, fix/w49-small, BUG-1061): not a game desync. Both games had the right health (host 10/10, the
  guest's puppet of it 10/10); the monitor matched the guest's Creature line at s 30 with the host's own line of the
  Cell session before it at s 30 (6/6): each session's clock starts at 0. Fixed in tools/tests/monitor.py
  (`same_session`: only own lines of the stage and world the partner line names).

* What happens: two players play Cell, end the session, load a Creature game and join again: for 10 s or more each
  game shows the partner's creature at its species' own full health (10/10, 18/18) while the partner has 6/6.
* Reproduce: `SPORE_STAGES=cell,creature python3 tools/tests/coop_lifecycle_reset.py` (the monitor's puppet_hp rule).
* Known: seen in 3 of 4 runs, also with `core.lifecycle_reset off`; not with Creature first.
* Ticket: BUG-1061

## Space: the Space lobby's "Give 10 to <player>" button wraps its caption (2026-11-13, fix/w49-space key frame)
<a id="issue-give-caption-wrap"></a>

* What happens: the co-op window's Space row shows "Give 10 to / Carol" on two lines, cut by the button's frame.
* Reproduce: tools/tests/coop_space_give_pick.py (or 2 players with spice in the cargo), F9.
* Known: seen at 150 and 170 px; the cause is not analysed (the button's wrap width).
* Ticket: BUG-1062
* Fixed (unreleased, fix/w49-space2, 2026-11-13): `core.ui_give_fit`; FAIL lab 20261113-024426, PASS 20261113-024531-2.

## Tribe: a member's thought bubble shows another icon on each game (2026-11-13, fix/w49-mirror)
<a id="issue-tribe-bubble-icons"></a>

* What happens: two members chatting (the animations 0x04FFA012..0x04FFA019) show a cloud with a pictogram (a fish, a
  spear, a horn, a ball, ...) over their heads at the same moment on both games, but each game shows its own
  pictogram. It is chat, not a member's wish: the pictogram changes with each bubble.
* Reproduce: `coop.tribe` probe of fix/w49-mirror: the host plays 0x04FFA012 on a member (its CreaturePlayAnim), both
  games' shots 1-3 s later; or tribe_mirror_idle's rest key frame.
* Known: docs/re/tribe.md#tribe-bubble-icons. The bubble is the animation event effect 0x883816C2, made on both
  games by the relayed animation; the pictogram is picked by the effect system while the effect runs. Not BUG-1043's
  cause (no field is involved). Setting the effects' random generator to one seed right before the effect is built,
  and before each of its updates, still gave other pictograms on the two games and on one game from bubble to bubble.
* Next steps: find the particle component's own random source (Swarm), or leave it (cosmetic chat).
* Ticket: BUG-0987 (wontfix)

## Tribe: a chief's staff in the hand on one game and in the grip on the other in a still (2026-11-13, fix/w49-mirror)
<a id="issue-tribe-still-staff-grip"></a>

* What happens: same_view_tribe stills after BUG-0972 / BUG-0988: the host's chief holds its staff in the hand, the
  guest's copy has it upright in the resting grip (or held another way) at the same moment.
* Reproduce: `lab.py run same_view_tribe --repeat 3`, compare the chief's staff; `coop.tribe anims` (`hold=`, `t=`).
* Known: the animation and its moment agree (tribe_mirror_phase); the hold tests pass. Not analysed.
* Ticket: BUG-1069
* Fixed (unreleased, fix/w49-tribe3, 2026-11-13): the chief's gesture from the load got no moment relay, a moment
  5 s+ off was never set, a restart over a just-bound hold dropped it (`tribe.mirror_phase_any`, `tribe.hold_restart`;
  docs/re/tribe.md#tribe-chief-load-gesture).

## Tribe: right after the session start a returned gesture of the chief's copy can stay (2026-11-13, fix/w49-mirror)
<a id="issue-tribe-stale-first"></a>

* What happens: one round of 12 in tribe_mirror_stale (the first of a session, the mirror's last relayed animation 0)
  kept the gesture for 9 s while the host's chief stood; every other round ended it within 0.5-2.1 s.
* Reproduce: `lab.py run tribe_mirror_stale --repeat 3`; `coop.tribe holdtrace 1` on the guest (Z / I events).
* Ticket: BUG-1071
* Fixed (unreleased, fix/w49-tribe3, 2026-11-13): no idle news went for a member with no behaviour start since the
  load (`tribe.mirror_idle_loco`).

## Tests: same_view_tribe's host game gone 7 s into Tribe (2026-11-13, fix/w49-mirror)
<a id="issue-same-view-tribe-host-gone"></a>

* What happens: lane 7, a cold start: the host's game log ends 6.7 s into Tribe, no fault, no crash report; the test's
  console call breaks. Seen once (out/lab/20261113-052132).
* Reproduce: `lab.py run same_view_tribe --lane 7 --repeat 5`.
* Ticket: BUG-1070
* Explained (fix/w49-tribe3, 2026-11-13): not the game or the mod: a second lab run started on lane 7 at that second
  and killed the lane's games (docs/06-testing.md#testing-lane-lock); the lab now refuses a run on a held lane.

## Tribe: the host's chief at the same moment of the same animation stands another way on the guest (2026-11-13, fix/w49-tribe3)
<a id="issue-tribe-chief-overlay-pose"></a>

* What happens: in two same_view_tribe stills of fix/w49-tribe3 (12 views each run), the chief's main animation and its time agree
  on both games (within 0.03 s) but the body is bent on one game and upright on the other, the staff at another angle.
* Reproduce: `lab.py run same_view_tribe --repeat 3` (the `host's chief at the still:` lines next to the sheets).
* Known: only the main track is relayed and timed; the other playing tracks are not compared yet.
* Ticket: BUG-1072

* **BUG-1078** (Tribe, guest, caught fault): a guest that leaves after the host's game over and reload faults once
  in its own creature_attack event (0x00D521BA, data 0x120): the event its Drama Manager held back as a guest starts
  alone after the leave. Found by the lab's warm resets (fix/w49-warm, lab 20261113-103507); tribe_bounce_world stays
  cold until it is fixed. Reproduce: `tools/lab.py run tribe_bounce_world,tribe_member_air --in-order --lane N`.
* **BUG-1077** (test): attacker_owner fails the monitor's posse_damage gate now and then (3 of 6 recent runs, cold).
## Tribe: a village only guests raided does not count for the stage's goal (2026-11-13, fix/w49-tests)
<a id="issue-tribe-guest-raid-goal"></a>

* What happens: a guest's raid takes an NPC village's hut down (the village is conquered in every game), but the
  stage's goal bar on the host stays where it was: no conquest cinematic, no goal. Only a village the host's player
  attacked itself at least once counts.
* Reproduce: tribe fixture, the guest box-selects members and right-clicks the NPC village's hut in attack mode until
  it falls (`coop.tribe huthp <x y z> 40` shortens it); `coop.wstate` `progress=` stays 0 on the host. The campaign's
  Tribe end needs the host's own click for this reason (coop_campaign.py tribe_clicks).
* Known: the village's cTribeToTribeMission is made by the host game's own input actions (TribeMission_SetTargetTribe,
  docs/re/tribe.md#tribe-wsync); a guest's order runs on the host as a DoAction without it (inferred, not traced in
  Ghidra). Observed in campaign_tc2 lab 20261113-050826 and the fix/w49-tests exploration on lane 4.
* Next steps: host_command calls SetTargetTribe for a guest's attack / gift on another tribe's object.
* Ticket: BUG-1068.
* Fixed (2026-11-13, fix/w49-drama) **BUG-1078** (Tribe, guest, caught fault): a guest that left after the host's game
  over and reload faulted once in its own creature_attack event (0x00D521BA, data 0x120): the event's attacked tribe
  was a village the re-alignment had removed (`tribe.attack_target` forgets it before the start;
  docs/re/tribe.md#tribe-attack-event-target). Test: tribe_attack_stale.
* Fixed (2026-11-13, fix/w49-drama) **BUG-1077** (test): attacker_owner failed the monitor's posse_damage gate now and
  then: the monitor's line read the UFO attacker as a creature (`npc.hit_log_object`); the gate was right.
* Fixed (2026-11-13, fix/w49-fault) **BUG-1076** (Tribe, guest, caught faults at 0xCE69F9): the players' hut dead in
  the host's game fell in the guest's game too, which ran its own defeat and reloads in a loop; a village caption after
  such a reload read the freed tribe (`realign.own_hut`; docs/re/tribe.md#tribe-caption-tribe-token). Test:
  tribe_own_hut_fall.
* Fixed (2026-11-13, fix/w49-hutwait; `tribe.hut_defeat_wait`, test tribe_hut_defeat_wait) **BUG-1081** (Tribe, host): the host's "Your tribal hut has been destroyed" caption holds the host's game only;
  the guests play on until the host's OK and reload (BUG-0960's wait covers the tribe knocked out only). Reproduce:
  `coop.tribe hutfall` on the players' hut in the host's game (docs/06-testing.md#testing-own-hut-fall).
* Open **BUG-1083** (test, Tribe): tribe_gameover_partner flakes about 1 run in 5: the host's game-over caption never
  comes because the host's knocked-out chief has health again (168) in phase 2 (lab 20261113-140322; the rerun
  20261113-141231 passed). Reproduce: run tribe_gameover_partner a few times on one lane.
* Fixed (2026-11-13, fix/w49-tctl2; `core.editor_now_tag`, tests stage_end_vote, stage_end_guest, editor_now)
  **BUG-1085** (Creature, all): `core.editor_now` (BUG-0516) acted on the stage-end editor (tag 0x64AA168), not on the
  mating editor (0x12191CA): the host's Creature -> Tribe editor opened without a vote and the guests got an "Evolve
  now" offer; mating evolutions waited for the vote; a guest's own stage-end press took it into a Tribe of its own
  (lab 20261113-154923). Reproduce: `SPORE_LAB_FIXOFF="stage_end_vote=core.editor_now_tag"`.
* Fixed (2026-11-13, fix/w49-tctl2; `tribe.host_pause_wait`, test tribe_host_pause) **BUG-1086** (Tribe, guest): while
  the host's game was paused (pause menu, Sporepedia, a modal) the guest's orders waited and its members stood, with
  no note on the guest. Reproduce: Tribe, the host's Esc, the guest's `busy` stays `-`.
* Fixed (2026-11-13, fix/w49-tctl2; `tribe.foreign_note`, test tribe_foreign_click) **BUG-1087** (Tribe, guest): a
  click on another player's member or its roster card selected nothing and said nothing (the split of the player tribe
  is by design). Reproduce: Tribe, two players, the guest clicks a host member.
## Cell: a level down removes more of the cells round a partner than round the host in the host's game (2026-11-13, fix/w49-cell2 test)
<a id="issue-cell-first-down-partner"></a>

* What happens: on a level down (+-150 food, the guest 60-70 m away) the host's game removed more of the cells in the
  box round the partner than of its own, pooled over three down changes 28 / 16 %, 87 / 24 %, 74 / 22 % (3 of 5 runs);
  the guest sees it as a big part of its screen replaced.
* Reproduce: `tools/lab.py run cell_levelup_area --lane N` (the printed area shares; `--strict` asserts them).
* Known: by the cull 0xE7C3E6 (a cell without a parent whose tile IsTileActive refuses, docs/re/cell.md#cell-levelup-partner-area).
  One cause is fixed (`cell.view_centre_scale`: the partner's view centre was 17-37 m off while the scale moved); the
  centre is right now (0.7-3.6 m) and the loss stays in some runs.
* Not checked: whether those cells had a parent, which tiles were active round the partner then, the camera lag (the
  host's view box trails its cell by up to 40 m right after a down change, the partner box is the host box moved).
* Ticket: BUG-1064 (BUG-1080 folded in)
* Resolved (2026-11-13, fix/w49-cell3): not a co-op loss. The test's guest stood 1-8 m from the host at every mark
  (its one `tp` did not hold), so the partner's area was the band outside the host's box, the cells a down change
  pushes out first. With the areas apart (the guest moved before each change) the partner's area lost no more than
  the host's beyond noise on the down changes in 20 runs (pooled -38 .. +9 points): the rest is the game's own cull at the edge of
  a whole-tile range (docs/re/cell.md#cell-levelup-cull-measured). `cell_levelup_area` asserts the shares now.

## Tribe: a guest's mirror of an NPC village member 114 m off the host's during raids (2026-11-13, fix/w49-camp)
<a id="issue-tribe-npc-member-apart"></a>

* What happens: one NPC village member of the host's game is drawn 114 m away on one guest for two sync checks in a
  row (sync-check MISMATCH, `t: 1 apart`), the other guests match.
* Reproduce: campaign_tribe_end (lab 20261113-125221, 4 s after a `coop.tribe spawn 6` during the raids).
* Ticket: BUG-1082.
* Fixed (2026-11-13, fix/w49-raid2): the host's member was in the air (114 m and 12 m, purely radial), the guest's
  mirror on its ground: `tribe.mirror_hang` + `game.air_culled` (docs/re/tribe.md#tribe-member-hang), test
  tribe_member_hang. Why the host's game holds members up there is not known (below the ticket).

## Tribe: caught faults at 0xC23469 on a guest while the host edits the City Hall (2026-11-13, fix/w49-camp)
<a id="issue-tribe-holdbundle-fault"></a>

* What happens: BUG-0684's null bundle (Citizen_HoldBundle, from the heal / gather node) on a guest in Tribe while the
  host is in the Tribe end's editors; the game survives (caught), the lab fails the run on the fault count.
* Reproduce: campaign_tribe_end (lab 20261113-142311, Dave).
* Ticket: BUG-1084.

## Tribe: a player member stays several metres up for half a minute in a fight (2026-11-13, fix/w49-camp)
<a id="issue-tribe-member-up"></a>

* What happens: a member in the fight node (`bt=05218BB3`) is 3-8.75 m over the ground for 36 s on every game during
  the Tribe play; the monitor's ground gate fails the campaign.
* Reproduce: the full campaign (lab 20261113-142203, member #16 of Carol).
* Ticket: BUG-1088.
* Fixed (2026-11-13, fix/w49-raid2): the member was swimming (radius 499.77, the planet's water surface), the game's
  own; the mod's member heights count over the water's surface now (`monitor.tribe_water`,
  docs/re/tribe.md#tribe-member-swim), test tribe_member_air.

## Civ: a guest's proxies of host NPCs that the host has at the planet's centre (2026-11-13, fix/w49-camp)
<a id="issue-civ-npc-centre"></a>

* What happens: right after a guest's rejoin in Civ, 14 NPCs of the host's game stand at (0 0 0) while another guest
  shows their new proxies on the ground 525 m away (sync-check MISMATCH `n: 14 apart`).
* Reproduce: the full campaign (lab 20261113-160426, Civ, 17:00:23).
* Ticket: BUG-1089.

## Tribe: tribe_editor_world fails: the co-op epic outlives the editor's share save on the host (2026-11-13, fix/w49-bundle)
<a id="issue-tribe-editor-epic"></a>

* What happens: after the host's editor visit and the share that follows, the host's game still has the co-op epic
  alive and tracked (`live_epics=2`), where the test expects it to have left before the share save (BUG-0121's guard).
* Reproduce: `lab.py run tribe_editor_world` (3 of 3 on rel/0.7.14 + fix/w49-bundle, also with BUG-1084's switch off:
  lab 20261113-183059, -184241, -184244).
* Ticket: BUG-1090.
* Fixed (2026-11-13, fix/w49-proxy): creatures the host's game parked in its pool during a pause; `npc.frozen_pooled_rts`,
  test civ_wild_pooled (BUG-1089).

## Creature: a hit animal's copy steps about 1 m in single frames while it flees (2026-11-13, test npc_walk)
<a id="issue-npc-walk-hit-jumps"></a>

* What happens: npc_walk's check "no jump of a moving proxy" fails now and then: one of the two walkers the host hits
  steps 0.75-1.13 m in single frames on the guest's screen, in two bursts of 3 at t 45.3-45.6 s and 47.0-47.3 s.
* Reproduce: `tools/lab.py run npc_walk --lane 4 --repeat 3` (3 of 6 runs failed on fix/w49-proxy2, labs
  20261113-202612, -204146 #2, -204750).
* Known: also with BUG-0440's npc.proxy_hold off in Creature (-204750); not run on rel/0.7.14 itself.
* Cause (2026-11-13, fix/w49-npcwalk): not the test. The walker the hit throws is placed in the air every frame
  (drive::air_place); the guest's game puts it back where it was in ~6 of 7 frames at 52-67 fps and takes one placing
  every ~0.1 s (0.6-1.1 m steps). On 0.7.13's code too (rows back to 20261106). npc_walk now judges thrown proxies on
  and off the screen ("a thrown proxy flies with its NPC"), which fails in every run with a throw (live: lab
  20261113-221929 #2, #3: 128 of 166, 148 of 174 frames standing).
* Not fixed by: the teleport mark, putting the hold back after the creature and physics updates, no velocity, the
  animation relay off: all still stood (docs/re/creature.md#creature-air-place-lost).
* Fixed (fix/w49-throw, `coop.fix drive.agl_extrap`): the mod's own target height. The lead moved a thrown NPC's state
  on at its velocity but kept the newest state's height over the host's terrain (agl), and the air placing goes by
  that agl, so the proxy was put at one height for a whole state period. The agl now goes with the position.
* Ticket: BUG-1094

## Tests: npc_ai_lookup finds no freed proxy block reused on a well-used guest game (2026-11-14, fix/w49-warmfault)
<a id="issue-npc-ai-lookup-reuse"></a>

* What happens: `npc_ai_lookup` fails "a social click on a new creature at a freed proxy's address (0 reuses, 0
  posted)": the reuse hunt (`coop.npc reusehunt`, 150 creatures per proxy) found no new creature at any of the 21
  freed addresses (final check 20261114-005006, lane 4, warm run 7 of these games).
* Reproduce: not reproduced; seen once. It passed cold (20261114-022615, hit on the 5th proxy) and warm
  (20261113-025531, 20261114-030034, hit on the 1st).
* Known: not the fault inheritance of BUG-1097 (those faults are on the host, the hunt on the guest). Inferred:
  the guest's heap after many tests seldom hands the freed block to the next creature.
* Not checked: a heap census of the guest in the failing run.
* Next steps: `warm=False` for npc_ai_lookup and proxy_identity(_tribe), or a hunt that tries harder.
* Fixed (2026-11-14, fix/w49-reuse): the hunt waits for the free and the free check sees a merged chunk; see
  [06-testing](../06-testing.md#testing-w49-reuse). CORRECTION (2026-11-14, fix/w49-reuse): "seldom hands the freed block to
  the next creature" was the hunt: the block was freed and merged, the old check read a stale header
  ([re](../re/creature.md#creature-reuse-merged)).
* Ticket: BUG-1099
## Lab: broken textures, a white wedge, garbage geometry and a smeared HUD on key frames when the GPU memory is overcommitted (2026-11-14, fix/w49-spacegfx)
<a id="issue-gpu-overcommit-garbage"></a>

* What happens: on a loaded final check a game draws its scene with wrong buffer contents: flat coloured rectangles
  and a mosaic of small squares instead of textures, big translucent white wedges, stripes of garbage geometry, and
  the HUD smeared into streaks at its place (it looks gone). The game goes on, its logs are clean, the test passes.
  Seen: rel/0.7.14 final check 20261114-005006, campaign_space 02/03 (guest-Bob, guest-Carol), with 22 test games
  running at once.
* Reproduce: not on a quiet lane (campaign_space on lane 4 alone: 20261114-025653 and 20261114-031143, all frames
  clean). It needs the whole lab: more games than the 16 GB of VRAM hold (about 0.66 GB a game over a ~3.9 GB base;
  docs/06-testing.md#testing-gpu-overcommit) and little free RAM.
* Known: not a mod bug (no mod or SporeKit line, no fault, no hidden UI: the HUD is drawn, from a bad buffer); the same
  Space entry of the same build was clean on campaign_civ_jump 5 min later in the same run. How to tell it on a key
  frame: the garbage is in the 3D scene, the textures and the HUD at once, and the HUD's own colours are in the streaks.
  A mod bug that hides a UI layer leaves a clean scene without the panel.
* Not checked: the driver level (no amdgpu error in the kernel log); whether fewer games at once removes it for good.
* Next steps: keep the final check's games at once under ~18 (VRAM under the card), or repeat a test whose key frames
  show this alone on a quiet lane before judging it.
* Ticket: [BUG-1098](../tickets/BUG-1098-space-guests-screens-show-broken-textures-a-whit.md)
## Tribe: a guest's game time stays paused after a village caption it clicks as it closes itself (2026-11-14, final check 0.7.14)
<a id="issue-guest-caption-click-pause"></a>

* What happens: after a village conquest on the host, the guest's game plays TRG_TotemPole_Conquer and TRG_Upgrade too
  and the mod ends each after 8 s (BUG-0983). In campaign_tribe_noclick (lab 20261114-005006) Carol's game time then
  stood (`busy=paused`, no input lock, no cinematic) for the rest of Tribe (30 min), Dave's from a later conquest
  (16 min): its world frozen, an epic's proxy hanging 9 m up (sync-check n204 9.1).
* Known (logs): both began in the second where the campaign's driver clicked the caption's check ("Carol: caption ok"
  01:01:02, the forced end 01:01:02.486; "Dave: caption ok" 01:14:50, the end 01:14:50.030); the six other caption
  ends of the run (clicks a second or more apart) left nothing. BUG-1086's wait was balanced (up / gone pairs).
  Inferred: the OK and the forced EndCinematic both end the cinematic and the stage's end listener runs twice (a pause
  counted twice, lifted once).
* Reproduce: not yet; `coop_tribe_conquest_guest.py --click-at-close` (3 runs, lab 20261114-031126) had no caption in
  two runs and no stuck pause in the third. `coop.pauses` on the stuck guest names the reason left.
* Next steps: catch the reason with `coop.pauses`; then guard the forced end against a cinematic already ending.
* UPDATE (2026-11-14, fix/w49-pause): mitigated, the cause still unknown. A guest's game time that stands 20 s in
  Tribe with only a caption's or a UI modal's pause counted and nothing holding it is released and logged
  ("this game's time stood 20 s with nothing holding it (reasons: ...): released", `coop.fix tribe.guest_pause_net`):
  the stand now lasts about 20 s instead of the stage. Not reproduced with the click (9 conquests) nor with the caption's
  messages sent or posted around the forced end in the same call, slow frames or stalls
  (docs/re/tribe.md#tribe-caption-pause-leak); one way the game leaves such a pause is known (the cinematic's pause
  slot cleared without a Resume by the next start). Next hit: the net's log line names the reason; with
  `coop.pauses trace` on the guest also its caller.
* Ticket: [BUG-1101](../tickets/BUG-1101-tribe-a-guest-s-game-time-stays-paused-for-the-r.md)

## Tribe: a partner's member 1.0-1.5 m under the host's ground for 10-20 s (2026-11-14, final check 0.7.14)
<a id="issue-tribe-member-under-host"></a>

* What happens: the monitor's ground rule on the host: "the tribe members of partner 1 1.26 m under the ground (Tribe)
  on 2 lines" (campaign, lab 20261114-005006); single lines in campaign_tribe_end (Nov 13) and the 0.7.10 campaign.
* Known: not the water rule (BUG-1088); only in the 4-player campaigns under load; the member was never named.
* Next steps: the tribe watch logs the member now (BUG-1104): read its node and height over the water in the next hit.
* Known (2026-11-14, fix/w49-under, not reproduced): every hit falls in a raid on an NPC hut (campaign_tribe_end) or
  an epic fight (campaign); in three a member of the same player was launched 10 m up at 22 m/s seconds later (pushed
  out of the ground), in one a member of the same player stood 3.3 m up at the raided hut at speed 0 (the BUG-1082
  hold). The game's physics puts a member placed under the ground back within 0.3 s, so no placing (the mod's
  either) explains 10-20 s there: inferred the game's own crowd/collider state, on the host's screen only.
  The fixture's raids and epic fights do not show it (labs 20261114-034621 .. -042624, `tribe_under_probe`);
  docs/re/tribe.md#tribe-member-under.
* Ticket: [BUG-1104](../tickets/BUG-1104-tests-the-monitor-s-ground-rule-names-no-tribe-m.md)

## Tribe: a standing herd's animals stay 6-9 m off on one guest at one spot of the campaign planet (2026-11-14, rel/0.7.14 final check)
<a id="issue-tribe-proxy-spot-cadian"></a>

* What happens: in the full campaign's Tribe world (Cadian) one guest's proxies of a standing herd (6 animals) stay
  5.7-9.8 m from the host's NPCs for 70 s, at the same two points, although the driver teleports them about 5 times a
  second; the other guests are fine. The lab's monitor gate `proxies` failed `campaign` once (out/lab/20261114-050940,
  extra2, s 3340-3400, after the host came back from its Tribe editor).
* Reproduce: only in the full `campaign` (lane 2, about 55 min in). Seen at the same spot in rel/0.7.11
  (20261108-114435 campaign extra2 s 1584, one trace line).
* Known: not a 0.7.14 regression and not one of 0.7.14's Tribe proxy switches (BUG-1106 Root cause). Inferred: the
  host's NPCs stand where this guest's game does not let a creature stand (an object of this game only, near the
  host's village), and every teleport is pushed out again.
* Not checked: what stands at the host NPC's spot on that guest. The audit line prints it now (`objects within 3 m of
  its target`, `air hold`).
* Next steps: at the next occurrence read the audit line's new fields; a Tribe fixture of the campaign world near
  the host's village would make a focused test possible.
* Ticket: BUG-1106

## Space: "Name Your Captain" can leave the empire without a captain (2026-11-14, GitHub #202, fix/w50-captain)
<a id="issue-captain-uncopyable-species"></a>

* What happens: a Space world without a captain asks "Name Your Captain" after the load; when the game cannot copy
  the world's player species, the check button sets no captain (key 0) and the game does not ask again until the next
  load. The captain screen then shows the world's species as the portrait (BUG-1111 guard; before: a crash at
  0xA055B5), its equipment panel faults inside the game (handled, 0x5971D4 / 0xC02A14).
* Reproduce: `space_captain_none` (the species manager pointed at an unknown species with `coop.captain species`).
* Known: docs/re/space.md#space-captain-portrait-null. A host creation that the mod registered on the guest copies
  fine (lab).
* Not checked: why the reporter's species could not be copied on the guest (its log has no line on the species or
  the captain), and how the reporter's world lost its captain in the first place (the host's naming, or a guest's).
  Whether "Enter Outfitter" with captain 0 is safe.
* Next steps: a log line when the captain is set to 0 (hook `SporeCoop::cEmpire_SetCaptainKey`), so the next report
  names the species; then give such a world a captain from a species this game has.
* Ticket: BUG-1111

## Tools: tickets.py check fails on the other branches while a private ticket lists an unmerged branch's commits (2026-11-15, feat/w51-labverdict)
<a id="known-ticket-check-private"></a>

* `make test` (unit-lint) fails on every branch of a batch but one: tickets.py check applies the per-branch rules
  (commits in this branch's history, test names this tree knows) to the private tickets of the main checkout's
  out/tickets/, which every worktree shares; a private ticket fixed on a branch not merged yet lists that branch's
  commits.
* Reproduce: `python3 tools/tickets.py check` on a 0.7.15 branch other than the one that fixed the private tickets.
* Ticket: BUG-1129

## Two re-entrancy flags in game.cpp are no call guards (2026-11-15, feat/w51-guards)
<a id="issue-game-unregistered-guards"></a>

* What happens (inferred from the code, not seen yet): a fault the game catches inside the puppet / behaviour
  animation call or inside a relayed effect's creation leaves `g_in_puppet_anim` or the effect relay's `g_in_relay`
  set; the behaviour animations or the effects then stop reaching the partner for the rest of the session.
* Reproduce: not reproduced; `tools/ratchet_lint.py` lists both in its `guard` baseline.
* Ticket: BUG-1134 (fixed, unreleased, fix/w51-guards2): both are registered call guards (`game.puppet_anim`,
  `game.fx_relay`), test `call_guard_game`. CORRECTION (2026-11-15, fix/w51-guards2): they were never left set for
  the session: BUG-0882 (0.7.13) already cleared both once a frame under `game.lend_ledger`.

## A restarted guest gets none of its kept Space state back (2026-11-15, feat/w51-space)
<a id="issue-space-kept-restart"></a>

* What happens: a guest that leaves, closes and starts its game again and joins again gets the host's badges and rank,
  no kept colonies and no Rivals budget back: the host keeps them by the rejoin token (BUG-1107), and a restart after a
  clean leave sends a new token. A crash rejoin or a rejoin without a restart works.
* Reproduce: `space_badges_rejoin` (it restarts the guest) fails on rel/0.7.15; with `coop.fix space.kept_token off`
  it passes (the 0.7.14 name key).
* Ticket: BUG-1135 (fixed, unreleased, fix/w51-space2): the token of a clean leave is kept on disk for that host
  and name (`net.rejoin_disk`, docs/04-netcode.md#netcode-rejoin-restart).

## space_trade fails warm after space_rivalry (2026-11-15, feat/w51-space)
<a id="issue-space-trade-warm-page"></a>

* What happens (test only): the co-op window stays on the Space page from space_rivalry over the warm reset, the lobby's
  "Space >" button is hidden and space_trade's first step times out; cold it passes.
* Reproduce: `lab.py run space_rivalry,space_trade --lane N` (warm, in that order).
* Ticket: BUG-1139 (fixed, unreleased, fix/w51-space2): the warm reset sends `coop.uistate reset`.

## A caught game fault in cEmpire_MakeContact while a guest loads its own save (2026-11-15, feat/w51-space)
<a id="issue-space-makecontact-fault"></a>

* What happens: once in four space_allies runs the guest's game faulted (caught) in the planet populate of its own
  save after a co-op session, at cEmpire_MakeContact+0x3C7.
* Reproduce: not reproduced (space_allies passed on the same build and on rel/0.7.15 right after).
* Ticket: BUG-1144 (fixed, unreleased, fix/w51-space2). CORRECTION (2026-11-15, fix/w51-space2): not in the load of
  its own save and not MakeContact: the fault came in the guest's home system 2.7 s after a save during the session
  (the allies mirror out for the save), in 0xC32810 called by the NPC visitor spawn with a null empire; reproduced on
  purpose and fixed (`allies.near_rebuild`, docs/re/space.md#space-near-stars).

## The lab's together monitor fails space_allies after the galaxy view (2026-11-15, fix/w51-space2)
<a id="issue-monitor-together-galaxy"></a>

* What happens (lab only): space_allies passes every check, but the gate monitor reports "guest sees host elsewhere
  (same_place=0) for 10 s" over the stretch the test spends in the galaxy view (12 s that run).
* Reproduce: `lab.py run space_allies --repeat 12 --lane N` (1 of 4 runs in out/lab/20261115-042849 of fix/w51-space2).
* Ticket: BUG-1145 (fixed, unreleased, fix/w51-tests): the monitor reads the galaxy view's `world=-` lines and
  counts world `-` as no place (docs/06-testing.md#testing-monitor-nowhere).

## space_rivalry fails warm after space_rivalry (2026-11-15, fix/w51-space2)
<a id="issue-rivalry-warm-counters"></a>

* What happens (test only): the second space_rivalry on warm games sees the first one's hit counters (hits_got 43)
  and fails its neutral and lethal-hit checks; cold it passes.
* Reproduce: `lab.py run space_rivalry --repeat 2 --lane N` (warm, the second run), out/lab/20261115-042847.
* Ticket: BUG-1146 (fixed, unreleased, fix/w51-tests): the counters are diagnostics no player sees; the test reads
  them as deltas from its start (docs/06-testing.md#testing-monitor-nowhere).

## Civ: civ_owners_reload fails the lab's sync-check gate: vehicles of the cities founded during the test are missing on the guest (2026-11-15, test, feat/w51-civ)
<a id="issue-civ-owners-reload-sync-gate"></a>

* What happens: civ_owners_reload's own checks pass, but the sync-check about 45 s in reports "v: 1-2 missing on the
  guest": the host founded two cities a few seconds earlier and the guest's copies of them (and so the mirrors of
  their vehicles, which wait for the host's design) come after the check.
* Reproduce: `lab.py run civ_owners_reload --lane N --repeat 2` (2 of 2 FAIL on rel/0.7.15 9362bcdd and on
  feat/w51-civ, lab 20261115-192303).
* Known: a timing race between the check and the guest's catch-up of new cities (BUG-0319 / BUG-0380 class) and the
  design request of BUG-0647; not a change of feat/w51-civ (the same on 9362bcdd).
* Not checked: whether the guest's city catch-up is slower than it should be here, or the gate should wait for it.
* Ticket: BUG-1175 (fixed, unreleased, fix/w51-civveh): not a race of the test: the guest's specialty box paused
  its game, so the cities the host founded meanwhile (and their vehicles) waited for the answer; the guest now
  releases the box's pause (`civ.specialty_runs`, docs/re/civ.md#civ-specialty-runs).
## Lab: the guest's own creature in the fixture world depends on the lane's history (2026-11-15, fix/w51-evolve)
<a id="issue-lab-worlds-ini"></a>

* What happens: on a lane whose guest profile has `SporeCoop/worlds.ini` `[creature] 68AC222A=<creation>` (lanes 3,
  9, 10 on 2026-11-15) the guest of every Creature test plays its own creature 3 s after each world load; on a clean
  lane it plays the world's species. Tests that silently assumed one of the two passed or failed with the lane
  (editor_strays BUG-1170, evolve_world BUG-1173).
* Reproduce: `cat <lane guest profile>/SporeCoop/worlds.ini`; the guest's log says "from this world's record
  (worlds.ini)" after the load.
* Known: twoinst's cold start removes `choices.ini` only; an own editor's result or a choice writes `worlds.ini`
  (BUG-0345, BUG-0638).
* Next steps: the cold start removes `worlds.ini` and tests that need the own creature set it, then a Creature
  regression run.
* Ticket: BUG-1176 (fixed, unreleased, feat/w51-labstate): the cold start removes worlds.ini of both profiles,
  evolve_world chooses the own creature, the warm fingerprint covers the file (docs/06-testing.md#testing-warm-fingerprint).

## Cell tests that fail on rel/0.7.15 (2026-11-15, feat/w51-cellsplit)
<a id="known-cell-rel0715-fails"></a>

* What happens: cell_swallow_gone (2 of 3 swallowed creatures gone on the host), cell_unknown_model (the mirror never
  made once the model is known), cell_editor_timed (the guest's editor does not open at the mate) and cell_sap (the
  host under 1100 cells) failed twice in a row on lanes 6 / 7, on the C8 split build and on rel/0.7.15 7a733c60 alike;
  cell_kill_once once on each (a second break of one kill).
* Reproduce: `SPORE_DETECTOR=20 python3 tools/lab.py run cell_swallow_gone,cell_unknown_model,cell_editor_timed,cell_sap
  --lane N --retry 0 --no-build` (load average 20-30 at the time).
* Next steps: the same on v0.7.14 and on an idle machine; bisect rel/0.7.15 if only it fails.
* Ticket: BUG-1186 (fixed, unreleased, fix/w51-cell): swallow_gone was the 0.7.15 start (the settle ended inside
  the guest's hatch, A9), the other three were tests that broke on their own steps (unknown_model since 0.7.12,
  editor_timed since 2026-11-08 at the latest, sap since 0.7.13):
  [../06-testing.md#testing-cell-rel0715](../06-testing.md#testing-cell-rel0715)

## Civilization: after the host loads a save a few city citizens walk their own way on a guest (2026-11-16, fix/w51-t4)
<a id="issue-civ-citizens-reload"></a>

* What happens: after a reload of the world (the host loads its save, the guests follow) 2-5 of the city citizens near
  a guest never get a partner of the host's: they walk on their own for as long as the game runs.
* Reproduce: civ_citizens in warm runs (the lab reloads the fixture in running games): about 1 run in 4-5, v0.7.14.1
  the same.
* Known: the citizen kind binds within 30 m only and has no relocation (BUG-1221); a relocation within 60 m fixed the
  places but the size check then failed in 2 of 6 runs, so it was not kept.
* Next steps: nearest-pair binding after a reload, the host's size on a relocated citizen at once, a warm twin.
* Ticket: BUG-1221 (fixed, unreleased, fix/w51-citizens): new binds by nearest pairs and a relocation of the guest's free
  citizen within 120 m (`civ.citizen_rebind`); the first try's size failures were walking copies crossing (BUG-1227):
  [../06-testing.md#testing-civ-citizens-reload](../06-testing.md#testing-civ-citizens-reload)

## Civilization: a guest's walking city citizens trail the host's by a few metres (2026-11-17, fix/w51-citizens)
<a id="issue-civ-citizens-trail"></a>

* What happens: a city citizen that walks on the host's screen walks 3-6 m behind on a guest's; where two walk past each
  other the guest sees, for a few seconds, the other one (of another size) at a citizen's place.
* Reproduce: civ_citizens / civ_citizens_reload print `size pair host X / guest Y: the guest's is bound to host Z 4-6 m
  away` in about every second run; the size check fails when 10 % of the pairs are such (1 of 12 runs before 0.7.15's
  BUG-1221 change, 1 of 4 in lab 20261117-125035, 0 of 4 in -130515; the check now takes rounds until 20 pairs).
* Known: each copy has its host citizen's size; standing pairs never differ (0 of 172). The follow gives a MoveTo 1.5 s
  ahead, again after 2 m or 1.5 s, and puts only beyond 12 m (../re/civ.md#civ-citizens-reload).
* Next steps: a shorter lag for walking citizens, or a size check over pairs that stay together for two rounds.
* Ticket: BUG-1227 (fixed, unreleased, fix/w51-trail): the copies ran at the host citizen's own 8 m/s and kept the
  4-8 m lost at each start; now they glide to the host's place every frame while it walks and the citizens come every
  0.25 s (`civ.citizen_lead`, p90 7.3-7.9 m -> 1.4-1.7 m); civ_citizens compares sizes by identity:
  [../re/civ.md#civ-citizens-trail](../re/civ.md#civ-citizens-trail),
  [../06-testing.md#testing-civ-citizen-trail](../06-testing.md#testing-civ-citizen-trail)

## Civilization: a guest's copy of a running city citizen moves in its standing pose (2026-11-17, fix/w51-trail)
<a id="issue-civ-citizens-slide"></a>

* What happens: a city citizen that runs on the host's screen (8 m/s) is at the same place on a guest's, but there it
  often moves crouched in its standing pose instead of running.
* Reproduce: civ_citizen_trail prints `guest copies (moving, animation)`: copies that move while they play 0x02481DE5
  (the standing animation); the copies of running host citizens play the run (0x02481DB0) in 26-98 % (varies by session) of the samples
  (8-28 % with civ.citizen_lead off, so it is older than BUG-1227's fix); key frames run1 / run2.
* Known: the copy is walked by the game's MoveTo (and since BUG-1227 glided to the host's place); the host's citizens
  run by their own behaviour ([../re/civ.md#civ-citizens-trail](../re/civ.md#civ-citizens-trail)).
* Next steps: find the call that starts a citizen's run and give it to the copy, or play the host's animation on it.
* Ticket: BUG-1229 (fixed, unreleased, fix/w51-citanim): a copy kept the animation it had when it was bound (the run or
  the idle) for as long as the mod walked it; now it plays the citizens' run while it or its host citizen moves and the
  game's idle when both stand (`civ.citizen_run`; moving copies in the run 17-94 % -> 97-98 %, the host's 98-100 %):
  [../re/civ.md#civ-citizen-run](../re/civ.md#civ-citizen-run),
  [../06-testing.md#testing-civ-citizen-trail](../06-testing.md#testing-civ-citizen-trail)
## Civilization: animals on a guest's screen stand or walk 8-200 m from where the host has them (2026-11-16, fix/w51-t4)
<a id="issue-civ-npc-apart"></a>

* What happens: in the 4-player campaign's Civ, one guest (sometimes every guest) draws a few animals of a herd away
  from the host's: on its own ground where the host's ground is 10 m lower, 8 m in the air, or 120-200 m off.
* Fixed (BUG-1216, fix/w51-civsync): the copies the Civ game moves elsewhere are put there at once (npc.civ_jump: no
  flight through the air, no target through the planet), and the sync-check compares animals by their height over
  each game's own ground (sync.npc_agl).
* Left: where the host's live world and a guest's copy of its save differ in height and the guest's ground is a steep
  slope, a standing animal's copy slides and is put back every ~2.5 s (BUG-1228); seen once, in a live Tribe -> Civ
  campaign (campaign_tc2, final check 0.7.15); the segment runs from the saved Civ do not show it.
* Ticket: BUG-1228 (fixed, unreleased, fix/w51-slope): a standing copy its game slides is held where its creature
  stands (`npc.slope_hold`, test civ_npc_slope, docs/re/civ.md#civ-npc-slope); BUG-1216 fixed. Why the host's live
  terrain and the guests' copy of its save differ in height there is still not known.

## Civilization: a guest's copy of a city citizen that stops runs on past it and back (2026-11-17, fix/w51-citanim)
<a id="issue-civ-citizen-overrun"></a>

* What happens: a city citizen that stops running on the host's screen runs on 8-10 m on a guest's and comes back.
* Reproduce: civ_citizen_trail's json (rows z<id>): while the host's citizen stands its copy is over 3 m off in 5-24 % of
  the samples (max 10-12 m), in every recording (also with civ.citizen_lead off); not judged by the test.
* Known: citizen_follow's walk goal is 12 m ahead of a running citizen and is not replaced when the copy is within 1.5 m
  of the stop point (inferred, [../re/civ.md#civ-citizen-run](../re/civ.md#civ-citizen-run)).
* Next steps: a MoveTo to the stop point as soon as the host's citizen stands (drive::walk_end does this for the others).
* Ticket: BUG-1230 (fixed, unreleased, fix/w51-overrun): not the stop: the guest's own behaviour walked the copy of a
  standing host citizen off every 2-3 s and the mod walked it back only 1.5 s later; now the copy is held at its standing
  host citizen (`civ.citizen_hold`; standing samples p90 3.4-4.5 m -> 0.54 m):
  [../re/civ.md#civ-citizen-hold](../re/civ.md#civ-citizen-hold),
  [../06-testing.md#testing-civ-citizen-hold](../06-testing.md#testing-civ-citizen-hold)

## Tribe: the last NPC village never forms on some planets, the goal bar stays at 4 of 5 (2026-11-18, fix/w52-formtribe)
<a id="issue-tribe-species-list-short"></a>

* What happens: on a planet whose NPC tribe controller built its species list shorter than the villages it allows
  (the final check's campaign planet: 4 species, 5 NPC villages), the fifth village never forms after the fourth one
  is conquered; the goal bar stays at 4 of 5. Before 0.7.15 the game read past the list there every second and the
  host could crash (BUG-1233, fixed: the call is held now).
* Reproduce: the campaign's Tribe segment save of lab 20261117-154911 (`coop.load`), `coop.tribe form_species`
  says `tribes 5, property list 10 (x2 needed 10), species list 4: the next species would be read past the list`.
* Known: [../re/tribe.md#tribe-form-species](../re/tribe.md#tribe-form-species). Not checked: why the list is short, single player.
* Ticket: BUG-1238 (fixed, unreleased, fix/w52-formtribe): the villages after a used-up list now take its last
  species, as many as the planet allows (`tribe.form_last_species`); the game's own list repeats species too. Why the
  campaign planet's list was short at the stage's start is not known (33 rebuilds of its list in a session gave 5 each):
  [../re/tribe.md#tribe-form-last-species](../re/tribe.md#tribe-form-last-species),
  [../06-testing.md#testing-tribe-form-species](../06-testing.md#testing-tribe-form-species)

## Cell: the guest's mirrors of the host's NPC cells spin or dance in place (2026-11-18, players' video, fix/w53-cellfx)
<a id="issue-cell-mirror-spin"></a>

* What happens: in the guest's game every NPC cell around spins / dances in place while in the host's game they swim.
* Reproduce: not reproduced: `lab.py run cell_mirror_turn,cell_mirror_turn_net,cell_mirror_turn_bare` and
  `coop_cell_mirror_turn.py --fps 15 | --far 70 | --editor` (the drawn angle of each NPC cell's soft body on both
  screens, `coop.pool cloud`).
* Known: a mirror's soft body is turned to the host's heading after every soft-body step (BUG-0001's h_Soft); a mirror
  without one (a full particle pool) keeps the host's heading through the cell step;
  [../re/cell.md#cell-mirror-turn](../re/cell.md#cell-mirror-turn).
* Not checked: a guest at another world scale (level) than the host, three or more players, a long session, a warm reset.
* Ticket: BUG-1247 (not-reproduced)

## Cell: the partner's cell plays the attack animation of a player (2026-11-18, owner: players' video)
<a id="issue-partner-cell-attack-anim"></a>

* What happens: in the Cell stage, when one player attacks, the other player's cell plays the attack animation too.
* Reproduce: not reproduced: `lab.py run cell_attack_anim,cell_attack_electric` (BUG-1243).
* Known: no cell animation is relayed to puppets; the electric step never runs for a puppet cell (`coop.pool anims`
  puppet_zaps 0); the fixture's cell has no jaw or spike.
* Also not reproduced with both cells armed (jaw, spike, the herbivore mouth's chunk bites), either player attacking,
  nor on v0.7.14.1; cell puppets never animate (only the effects relay shows a partner's attack).
* Not checked: a partner's poison clouds, overlapping cells.
* Second look at the video: the HOST's cell, alone, was swept into a whirl while the guest fought far away.
* Ticket: BUG-1243 (fixed, unreleased, fix/w53-cellfx): a partner knocked out and revived or respawned played its
  hatch (cell_egg_L0_autohatch / cell_hatch_ice) in the other player's game, relayed and on its puppet: these effects
  black out the whole screen of whoever plays them and draw the egg over it (`effects.cell_own_only`). No attack
  animation of a partner was ever seen on a player's own cell:
  [../re/cell.md#cell-partner-hatch](../re/cell.md#cell-partner-hatch),
  [../06-testing.md#testing-cell-cellfx](../06-testing.md#testing-cell-cellfx)
## Cell: the host's screen is black behind its evolution vote (2026-11-18, fix/w53-cellvote)
<a id="issue-cell-vote-black"></a>

* What happens: after the host's mating scene in Cell the host's picture is black (the co-op window with the vote over
  it) until every guest pressed I'm ready, at most 60 s.
* Reproduce: `lab.py run evo_screens_cell_noready` (the guest never presses: 54-60 s black on the host).
* Known: the vote holds the host's editor request after the game faded out; the Cell vote opens nothing for the guests
  ([../re/cell.md#cell-editor-vote-timing](../re/cell.md#cell-editor-vote-timing)). Before BUG-1245 the repeated mating rounds broke the black every ~10 s.
* Next steps: open the host's Cell editor at once (as Creature's core.editor_now), design sketch in the ticket.
* Ticket: BUG-1263 (fixed, unreleased, fix/w53-cellnow): the host's Cell editor opens at once, the others get a
  notice (`cell.editor_now`, with the session setting `core.editor_now`; FAIL 20261118-134724: 54 s black, PASS
  20261118-134729: the editor 0 s after the mate):
  [../re/cell.md#cell-editor-now](../re/cell.md#cell-editor-now),
  [../06-testing.md#testing-cell-editor-now](../06-testing.md#testing-cell-editor-now)
## Menu: no main menu panel back in the galaxy menu after a very early load (2026-11-18, fix/w53-advorn)
<a id="issue-menu-panel-early-load"></a>

* What happens: a game that left the galaxy menu before its start-up video ended (a load or a join in the first
  ~16 s) shows no main menu panel (Galactic Adventures, Sporepedia, Co-op) when it comes back to the galaxy menu; only
  the galaxy, the Spore button and Register.
* Reproduce: start('creature') (the lab's quick fixture load), `coop.menu`, wait: `coop.ui find "Galactic Adventures"`
  shows the entry's panel 0x0615A5FF not visible.
* Known: the video's end message 0x49731AD came in the stage, where BUG-0626 refuses the menu's intro; the menu shows
  its panel at its intro's end. `coop.menuintro` (tests) sends the video's end in the menu: the panel comes 10 s later
  ([../re/adventure.md#adventure-puppet-herd](../re/adventure.md#adventure-puppet-herd)).
* Not checked: whether players meet it (they rarely load in the first 16 s, a guest joining at once may).
* Next steps: remember a refused GGE_intro and send the video's end (or the skip) when the menu comes back.
* Ticket: BUG-1260 (fixed, unreleased, fix/w53-menuintro): the refused intro left the menu's intro state at 5 for
  good, and the panel comes only at 6; back in the menu the mod now sends the intro's skip (`world.menu_intro_return`):
  [../re/space.md#space-menu-intro-state](../re/space.md#space-menu-intro-state),
  [../06-testing.md#testing-menu-panel](../06-testing.md#testing-menu-panel)

## Cell -> Creature: over a slow connection the host sees a black screen for up to a minute before its first editor (2026-11-18, test evo_screens_switch_slow)
<a id="issue-landfall-host-black-wait"></a>

* What happens: after the switch vote the host's game enters Creature and its first Creature editor waits up to 60 s
  for a guest that is still receiving the host's world; the host sees black (and the co-op window) meanwhile.
* Reproduce: `lab.py run evo_screens_switch_slow` (the guest's link at 512 kbit/s): "the host's screen is not black
  ... (longest black 60 s)".
* Known: since 0.7.15.1 the late guest gets its own editor when it arrives (BUG-1240), so the wait may no longer be
  needed; being worked on with the mating call's black screen.
* Ticket: BUG-1245
* Fixed 2026-11-18 (fix/w53-cellvote): core.arrival_nowait, the landfall editor no longer waits for a guest that opens its own editor on arrival.

## Cell: the host's electric zap looks like giant white rings on the guest's screen (2026-11-18, key-frame review)
<a id="issue-cell-zap-rings"></a>

* What happens: the host's cell zaps with an electric part; the host sees a small spark, the guest sees a trail of
  giant white rings around the host's cell covering half the screen. Visual only.
* Reproduce: `tools/lab.py run cell_attack_electric`, then `tools/frames_review.py <run> --test cell_attack_electric`.
* Ticket: BUG-1266
* Fixed 2026-11-18 (fix/w54-visual): effects.cell_held, a cell's own effects (the electric charge field, the zap's lightning) are no longer relayed as fixed copies.

## Cell -> Creature vote: the host's screen is white behind the lobby (2026-11-18, key-frame review)
<a id="issue-cell-end-white"></a>

* What happens: during the vote at the end of the Cell stage the host's screen stays plain white (the end of the Cell
  cinematic) until the vote ends; the guest still sees the cinematic.
* Reproduce: `tools/lab.py run evo_screens_switch`, key frame `01_switch_vote`.
* Ticket: BUG-1269
* Fixed 2026-11-18 (fix/w54-visual): core.switch_vote_world, the vote holds History's check before the game's white end sequence.

## Tribe: the end-of-Tribe guard does not know one of the three vehicle editors (2026-11-18, feat/w54-x1)
<a id="issue-tribe-vehicle-editor-id"></a>

* What happens: vote.cpp `tribe_civ_editor()` (the BUG-0849 guard: no world share or share save between the City Hall
  editor and Civ) lists 7CB21BAD as a vehicle editor; the game's third vehicle editor is 7D433FAD. Not seen at runtime;
  the guard's other half (`tribe::stage_end()`) probably covers that editor.
* Reproduce: the end of Tribe (tribe_civ_rejoin) with cPlayer +0x1104 neither C2CA9495 nor 60A78928.
* Ticket: BUG-1280
* Fixed 2026-11-19 (fix/w56-general): tribe.graduation_vehicle_id, the guard lists 7D433FAD (tribe_aggressive's vehicle editor, docs/re/tribe.md#tribe-end-editors).
## Space: opening the captain screen logs a caught fault in the game (2026-10-30, fix/w11-finale)
<a id="issue-captain-screen-fault"></a>

* What happens: every opening of the captain screen (the rank badge over the ship's picture) logs
  `0xC0000005 at 0x005971D4` (named Simulator::cCollectableItems::LockPart+0x3C4). The game handles
  it and plays on; the screen's left panel shows a missing string.
* Reproduce: `tools/lab.py run space_captain`, or click the badge (1390 890) in any lab Space save;
  also with `mod.unload coop`.
* Known: the game's own null object in the captain screen's update (../re/space.md#space-captain-screen-fault).
  A campaign [fault] finding with this address is this, not a coop bug.
* Not checked: a save with a Galactic Adventures captain, the GOG 2016 build.
* Ticket: BUG-0304 (game-bug).
* CORRECTION (2026-11-18, fix/w55-captain): on Windows the same fault ends the game (GitHub #203, a guest: the rank
  badge and Accept of an adventure mission). BUG-0304 is reopened and guarded in 0.7.15.3 (`game.captain_items`,
  ../re/space.md#space-captain-items-null); this entry moves to the archive when the night run confirms the fix.
* Fixed 2026-11-19 (fix/w55-captain, 0.7.15.3): `game.captain_items` (BUG-0304) and `game.captain_stats` (BUG-1278);
  lab PASS 20261119-111406, FAIL with the guards off 20261119-112022 / 20261119-112459.

## Cell: on a 512 kbit/s link the guest lacks hundreds of the host's cells for a while (2026-11-19, fix/w57-cellkin)
<a id="issue-cell-slow-link-missing"></a>

* What happens: with the guest's link capped at 512 kbit/s the sync-check finds 165-304 of the host's cells missing on
  the guest seconds after it arrives in the Cell world, and a dozen at the start of the Creature switch vote.
* Reproduce: `lab.py run evo_screens_switch_slow` (SPORE_NET=lowband): the lab's sync-check gate fails every run since
  2026-11-18, on 0.7.15.1 and 0.7.15.2 too (not a 0.7.16 regression); the test's own checks pass.
* Next steps: find out whether the guest's screen lacks them for long (a slow link's real gap) or only in the checked
  window; then a sender that fits the link, or a gate rule with its reason.
* Ticket: BUG-1309
* Fixed 2026-11-19 (fix/w57-cellslow): real, not the check's window (the guest's own game kept ~100 of ~400 cells for as long as the link was full); cell.slow_link paces each guest's Cell state nearest first (../re/cell.md#cell-slow-link). The four BUG-1269 lines that followed this entry were a union-merge leftover of the archived entry #issue-cell-end-white: removed.

## Tribe: the host's save names a guest's own outfit creation (2026-11-19, fix/w57-own-editors)
* What happens: after a guest's own Tribal Outfitter (creature.mode own) the host's next save holds the guest's raw
  creation key in lastSave.pld and PlanetScripts.pld, and the outfit's line key (0x7B......) in the .spo.
* Reproduce: `tools/lab.py run tribe_own_outfitter` (or own_editor_drop): the last check, "the host's save names no key
  of the guest's", lists the files (lab 20261119-122505).
* Known: the .spo hit is the save strip's class (BUG-1315); the .pld streams are not looked at yet.
* Ticket: BUG-1326.
* Fixed 2026-11-19 (fix/w58-savestrip2): no key of the guest's in the save; the test's raw-byte scan matched the index id of the host's own planet script, which the game's clock-seeded id counter gave the same value as the guest's new creation (../re/creations.md#creations-id-counter, ../06-testing.md#testing-save-key-scan).

## Civ: the end of a guest's own City Hall editor after it came back into the host's Civ world faults in the Tribe goal listener (2026-11-19, fix/w58-cityname)
* What happens: a guest that joins (or rejoins) the host's Civ world after the end of Tribe gets its own City Hall and
  vehicle editors (BUG-1290); when its City Hall editor ends (saved or left with the red cross) its game takes an access
  violation at 0x00645E4D (hash_map Find < cIdentityColorable::AssignNames < TribeStage_RemoveMemberCard <
  TribeGame_GoalListener) on the editor's result message. Wine's game goes on; on Windows it may end the game.
* Reproduce: `tools/lab.py run civ_late_arrival` and read the guest's log of the second instance (the test restarts the
  guest again afterwards and the lab keeps only the last one); every such run had it (lab 20261119-113002,
  20261119-130049, 20261119-201729). The live end of Tribe (civ_own_arrival) has not shown it.
* Known: inferred: the arrival editor carries the end of Tribe's tag 0x116DD1B and the Tribe game's goal listener, still
  listening in that game, reads tribe data that is gone.
* Ticket: BUG-1329.
* Fixed 2026-11-19 (fix/w58-assignnames): our arrival editors carried the end of Tribe's tag, which the Tribe stage's leftover listener acts on (a Tribe hint on a hint list gone in Civ); they carry a tag of our own now (`core.own_civ_tag`); the lab counts the faults of a killed game (lab 20261119-205546 FAIL, 20261119-205648 PASS).

## coop_sync.py: mirrors trail more at low frame rates, the GOG 2024 guest pauses after a load (the test failures were fixed 2026-10-24, fix/gog2024-sync)

* The full lab run 20261023-225702 (feat/space-07, lane 10, 9 lanes busy) failed `coop_sync` twice:
  cell/players facing p90 15.6°, tribe/citizens 2.39 / 2.13 m, civ/vehicles 4.4 / 6.0 m and 33.6°,
  space/ships 33 m (first run). It had never run on GOG 2024, and ran on the new fixtures.
* Cause 1 (GOG 2024, test timing): the 2024 guest keeps its game time paused (cGameTimeManager
  +0x48 = 3, black screen, ~23 fps) for ~7 s after its world load in the tribe stage, exactly the
  window the test measured in. Citizens do not get `Update` then (`coop.tribe` on a guest prints
  `ai_skipped=0/0`), so mirrors do not walk and follow the host by drive.h's per-frame 15 % nudge
  only: the error is speed x frame time / 0.15 (2.4 m at 5.5 m/s and 15 fps; the lab's load lowered
  the frame rate). Forcing 15 fps on both builds (`frame.limit 66`) reproduced it on 2024 (citizens
  2.7 m) and not on 2016 (0.6 m). No wrong symbol: once the game time runs the 2024 mirrors walk.
  Players do not see it (the screen is black then).
* Cause 2 (test, both builds): the facing checks counted the guest's designed lag. The cell host
  turns every 4th round and the civ fixture has a single vehicle that turns in place, so 1 of 8
  samples sat at 15-30° (raw p90 2016: 12-21.5°, 2024: 2.6-18°).
* Vehicles at a low frame rate trail by ~2 m on both builds (15 fps: 4.2 m on 2016 and 2024), which
  is where the lab's 4-6 m came from.
* Fix: coop_sync.py waits until neither game is paused and compares within a 0.15 s lag window
  (docs/06-testing.md 6.5 "Sync accuracy"). After: 3 of 3 passes on lane 10, 2 of 2 on lane 3.
* Not fixed: drive.h's nudge is per frame, so a mirror that cannot walk trails more at low frame
  rates; the 2024 guest's paused seconds after a load are not explained (planet still loading?).
* Ticket: BUG-0175.
* 2026-10-30 (fix/w13-net): drive::step's nudge is per second now (`coop.fix drive.nudge_dt`), the
  civ vehicle glide stays per frame (no measurable difference in the lab); the GOG 2024 guest's
  paused seconds after a load are BUG-0313 (below).

## Friendly fire only in the Creature stage (2026-11-10, feat/w46-settings-all)
<a id="issue-friendly-fire-stages"></a>

* What happens: the host's setting `all.friendly_fire` on lets players' creatures hurt each other in the Creature
  stage only; in Cell, Tribe and Civilization players still cannot hurt each other (Space has its rivals mode).
* Reproduce: `coop.settings force all.friendly_fire on` on the host in Cell: a bite on the partner's cell does nothing.
* Ticket: BUG-0899.

## Civilization: a guest's copies of standing city citizens never gesture (2026-11-17, fix/w51-citanim)
<a id="issue-civ-citizen-actions"></a>

* What happens: city citizens that cheer, work or talk on the host's screen just stand on a guest's.
* Reproduce: civ_citizen_trail prints `host citizens (moving, animation)` (standing ones play 0x04A1DD75, 0x04A3442D,
  0x050B5AB8, ...) and `guest copies (moving, animation)` (standing copies only 0x02481DE5).
* Known: a copy's animation does not change by itself while the mod walks it (docs/re/civ.md#civ-citizen-run); the
  citizen kind's snapshot carries no animation.
* Next steps: send the host citizen's action (a wire change for new guests) or relay its animations as Tribe does.
* Ticket: BUG-1231

## Creature: after a caption a host NPC near the guest is drawn 16-18 m off for a few seconds (2026-11-18, test npc_frozen_thaw)
<a id="issue-creature-thaw-proxy-off"></a>

* What happens: the host's game stood still under a caption (the brain upgrade); when it closes, one of the host's
  NPCs near the guest is drawn 16-18 m from where the host has it for about 3 s, then it is back in place.
* Reproduce: `lab.py run npc_frozen_thaw --repeat 6` (creature fixture, cold starts): about half the runs.
* Known: not a 0.7.15 regression (v0.7.14.1 the same rate on the same lanes); the proxy is not dropped (BUG-0611's
  case), it drifts. Runs after a warm reset pass.
* Not checked: which side moves (the host's NPC jumping on after the thaw or the guest's proxy lagging).
* Known (2026-11-23, fix/w76-motion): the guest's proxy lagged: the same cause as BUG-1376, fixed by `drive.lead_gap`
  in 0.7.16 (5 passing runs since); the twin npc_frozen_thaw_lead_gap_off waits for the lab. A read of an NPC at the
  50 m edge of the test's census is BUG-1534 (test only).
* Next steps: the night run of the twin.
* Ticket: BUG-1234

## Tribe: at 30 fps over a real network a guest sees a tribe member jump once or walk unevenly (2026-11-18, test tribe_walk_player)
<a id="issue-tribe-walk-player-jumps"></a>

* What happens: at 30 fps with the player network profile, the guest's copies of tribe members (its own and the
  host's) sometimes jump once while walking, or start and stop unevenly in 12-14% of the frames (the test allows 10%).
* Reproduce: `lab.py run tribe_walk_player --repeat 4` (about 3 of 4 runs fail on both builds).
* Known: not a 0.7.15 regression (v0.7.14.1 fails 4 of 4 the same night); worse when the headless Xwayland is saturated.
* Known (2026-11-21): the jump is a walk start driven by the smoothed target while the late lead catches up (13.4-13.7 m/s, no frame bound in that path since 0.7.9); bounded by `tribe.smooth_bound` (BUG-1235) in 0.7.16. The stop-and-go part is not explained yet.
* Known (2026-11-23, 0.7.16 final check): no jump in 5 runs on rel/0.7.16 5376d388 (lab 20261122-194210,
  20261122-193406), but 4 of 4 runs on fd28f88f (the same mod code) still had 1-3 jumps of 0.85-0.93 m in one frame
  (20261123-023643, 20261123-071312, 20261123-075458): the catch-up of a walk start that came late over the network
  (BUG-1451, `tribe.smooth_catch`, planned for 0.7.16.1).
* Known (2026-11-23, fix/w76-motion): those frames are the raw catch-up of a copy the game already walks at full
  speed, with no frame bound; the uneven frames are surges of 3 m/s at slow speeds. `drive.lead_cap` (0.7.17), waiting
  for the lab.
* Next steps: the night run of tribe_walk_player and its twin.
* Ticket: BUG-1235

## Civ: a guest gets an "earned money (shared)" card every few seconds (2026-11-18, key-frame review)
<a id="issue-civ-money-cards"></a>

* What happens: through the whole Civilization stage a guest's game shows "<host> earned N money (shared)" about every
  6 s: the cities' regular income is said as if it were an event.
* Reproduce: any Civ session with a guest (lab civ fixtures); the guests' logs of the 0.7.15 final check have about
  700 such lines.
* Known: old (since 0.7.10, BUG-0696); mods/coop/shared.cpp leaves changes under kCauseMin = 25 unsaid, but the
  income ticks are 40-380.
* Next steps: fixed on feat/w68-wallet (0.7.17, `civ.income_cause`: the three passive AddMoney callers are noted and
  taken out of the host's cause); open until the night run of civ_income_cause / civ_income_cause_off (BUG-1236).
* Ticket: BUG-1236

## Creature: the partner's creature sings along with the host and keeps the rings (2026-11-18, owner: players' video)
<a id="issue-partner-sings-along"></a>

* What happens: the host sings (social stance) with a creature; the other player's creature starts the sing animation
  too and keeps it, with a rings effect, while it runs about (seen on a players' video, before 0.7.15).
* Reproduce: not reproduced: `lab.py run social_sing,social_sing_partner,brain_rings` (BUG-1241 lists the runs).
* Known: the host's game keeps the guest's puppet out of its pack and family; the social win's and the brain
  upgrade's pool effects end on both creatures and puppets; the host's own sing is not even shown on its puppet
  (BUG-1244).
* Also not reproduced with the guest on its own creature, walking next to the singer, the host's pack by, the guest
  singing, nor on v0.7.14.1 (BUG-1241).
* Not checked: the mating call, low fps (the song did not start at 10 fps in the test).
* Third round (2026-11-18, fix/w53-puppet): the guest's OWN social games (a real click on a Kook and the sing key at
  each prompt; 1 and 3 Kooks, the key pressed again and again, both games at 10 fps, 250 ms delay with 5 % loss), then a
  minute of standing, running and standing: the host's puppet ended the ability host_act plays on it within 2.4 s
  (`coop.npc cur ability=`), played no social animation, kept no active pool effect (`coop.effects map active=`); the
  only pool effect the guest sent was the DNA gain D7BE955C (one-shot). Not reproduced
  (`lab.py run puppet_after_social,puppet_after_social_many,puppet_after_social_lowfps,puppet_after_social_net`).
* Found on the way: a relayed pool effect stayed on the puppet for good when its stop met an empty rate limit (a burst
  of effects, a fight): fixed by BUG-1252 (`effects.stop_always`). Inferred: one way to rings that stay, not shown to be
  the video's.
* Ticket: BUG-1241

## Cell: the wild cells of the players' species are all the host's design (2026-11-18, owner: players' video)
<a id="issue-cell-kin-host-species"></a>

* What happens: in the Cell stage the wild cells of the players' own species are all copies of the host's cell; none
  of the guest's design swim about (seen on a players' video).
* Why: the host's game fills the world (Simulator::Cell::PopulateTiles) from the world's one player species, and the
  guest's game shows the host's pool (cellsync.cpp). The world has no second player species.
* Planned: an own species per player in the shared world (the 0.8 Rivals work).
* Fixed on feat/w54-cellkin for 0.7.16 (`cell.kin_species`): the kin near each player are of that player's cell; the
  entry moves to the archive when the release is out.
* Ticket: BUG-1257

## Creature: the second player cannot take a creature into a pack (2026-11-18, owner: players' video)
<a id="issue-guest-pack-recruit"></a>

* What happens: the host recruits a creature of its kind into its pack; the guest tries the same with another one and
  sings: nothing happens.
* Reproduce: a guest's social game with a creature of its own kind or of an allied species (no test yet).
* Known: a guest's social game is the host's (social.cpp) and its win only impresses; the native recruit (session flag
  +0x1FC & 0x10, 0xD9F7A0 -> cPosseSimulator_AddMember) never runs for it. A design sketch (host-owned members that
  follow the guest's creature through the mpAvatar swap) is in the ticket.
* Not checked: where the native session sets its recruit flag (SocialPropose 0xDA43D0, likely).
* Next steps: a feature branch after 0.7.15.1.
* Ticket: BUG-1256

## Creature: bones the guest sees and the host does not (2026-11-18, fix/w53-advorn)
<a id="issue-creature-bones-guest-only"></a>

* What happens (players' video, BUG-1251): the guest sees bones the host does not have and cannot click them; the guest
  digs a fossil where the host sees empty grass.
* Reproduce: not reproduced. The creature fixture has the same 12 interactive ornaments in both games (from the
  save, the same serials and places); a copied dig changes the same fields as the game's own (lab lane 9, 2026-11-18).
* Known: the dug-up model of a fossil with a model list was not copied (fixed, `wobj.ornament_model`); a bone pile an
  eaten body may leave is not looked at (docs/re/creature.md#creature-ornament-models).
* Next steps: a save with fossils that change their model; eat a body to the bone in one game and list `coop.wobj orns`
  in both.
* 2026-11-23 (fix/w82-creature): a likely cause from the game's code (a dig fades and destroys the bone 3.5 s later; a
  part tier's cleanup destroys bones; the guest's copy stayed in both cases): fixed behind `wobj.ornament_fade`
  (docs/re/creature.md#creature-ornament-fadeout), waiting for the night run of `ornament_fade_*`.
* Ticket: BUG-1261 (split from BUG-1251)

## Adventure: the partner looks like a copy of the own captain (2026-11-18, fix/w53-advorn)
<a id="issue-adventure-captain-look"></a>

* What happens: two players in the same adventure see each other at the right place and size, but with the look of
  their own captain, not the partner's.
* Reproduce: `tools/tests/coop_adventure_tutorial.py` (key frames 02_played: two identical captains on each game).
* Known: the captains' species keys are made per game, the partner's is not found here; BUG-1254's fix uses the own
  captain as the stand-in (docs/re/adventure.md#adventure-puppet-herd).
* Next steps: send the captain's creation like the Creature stage's creations (co-op adventures, BUG-0793).
* Ticket: BUG-1262

## Space: with three or more players, two guests in a system without the host see their own enemy ships (2026-11-19, fix/w56-sync)
<a id="issue-space-fleet-leader"></a>

* What happens: the NPC ships of a star system are shared only where the host is (squadron.cpp host_tick; a guest's
  mirrors only while the host is in its place). Two guests together in another system each see their own game's ships
  and fights. Found by the Lineages fork (PR #196), its BUG-9197.
* Reproduce: three games in Space, the host in system A, two guests in system B: `coop.fleet list` differs on the guests.
* Next steps: a leader per place (design in the ticket), a three-instance Space test.
* Ticket: BUG-1288

## Space: a guest's captain screen shows no item limits for the host's captain (2026-11-18, fix/w55-captain)
<a id="issue-captain-items-guest"></a>

* What happens: a guest in the host's Space world opens the captain screen (the rank badge, or Accept of an
  adventure mission): since 0.7.15.3 it no longer crashes (BUG-0304), but the equipment palette shows every item as
  available, not the host captain's real item state.
* Reproduce: `tools/lab.py run space_captain` (the fixture's captain has no item list in either game); a host whose
  captain was made in Galactic Adventures and a guest joining its Space world.
* Known: coop sends the host's own creation without the captain's property list {captain, 0x00B1B104, group | 0xE500}
  (docs/re/space.md#space-captain-items-null).
* Seen at runtime (lane 3, 2026-11-19): the `space` fixture's guest gets a null list on every opening (`coop.captain`:
  `items: none` +1); not checked with a host captain made in Galactic Adventures.
* Next steps: send and register that resource under the host's key (BUG-1279 lists the pitfalls).
* Ticket: BUG-1279.

## Creature: at 30 fps a guest sees some fleeing animals slide in their standing pose for a few seconds (2026-11-20, fix/w60-misc)
<a id="issue-proxy-idle-30fps"></a>

* What happens: on a guest at about 30 fps, a host animal that runs straight at ~4 m/s (fleeing, or walked by the
  test) is drawn on its path but with its standing animation (0x02481DE5) for 1-6 s; at 60 fps almost never.
* Reproduce: `tools/lab.py run npc_walk_novel npc_walk_fps30` (walk gait 79-86 % of the on-screen moving frames; 98 %
  in npc_walk at 60 fps).
* Known (2026-11-23, fix/w76-motion): the mod walked such a copy at the speed of an earlier slow walk of its host
  animal (about 0.3 m/s, at which the game plays the standing idle); `npc.walk_gait` (0.7.17), waiting for the lab.
* Next steps: the night run of npc_walk_novel_stale and its twin.
* Ticket: BUG-1360

## Cell: after a level change one player's world can be moved away from the others' for the rest of the level (2026-11-21, fix/w62-core)
<a id="issue-cell-rescale-centre"></a>

* What happens: when a Cell level change (or the end of Cell) rescales the world while a game's camera point is over
  1000 m from the origin, that game moves its whole world (the game's precision recentre); the partners' games do not,
  so the players see each other far away until the next stage. Seen once: the host's cell 13 600 m from the guests'
  for the last 12 s of Cell (campaign_short#2, lab 20261121-094225).
* Reproduce: not reproduced on purpose; the log line `cell: the world scale change ... moves this game's world about
  the camera point` says when it happens.
* Next steps: the camera's state from that log line, then a co-op rule for the recentre.
* Ticket: BUG-1394

## Saves: "save and quit" right after one of the mod's saves still loses the save (2026-11-22, fix/w63-net)
<a id="issue-save-quit-dropped"></a>

* What happens: since BUG-1413 a save the player asks for within ~1.5 s after one of the mod's saves (a world share
  for a joining guest, an autosave) is made again once the game takes one. When the player quits in that moment
  (the pause menu's quit with "save"), the game has left the world before the save can be made: the mod does not save
  the galaxy menu and says so in the log (`could not be made again (the game left that mode first ...)`).
* Reproduce: not tried; quit with save within 1.5 s after the host's world-share save for a joining guest.
* Next steps: hold the game's quit message while a dropped save waits (its message id and handler are not known yet).
* Ticket: BUG-1413

## Saves: a guest's co-op slot is a copy of the host's whole galaxy (2026-11-22, fix/w64-share)
<a id="issue-copy-whole-galaxy"></a>

* What happens: a host shares its whole save slot (every planet of its `GameN`, old games too), so the guest's co-op
  slot holds the host's older planets. After a role swap the new host's galaxy menu shows that copy and the player can
  start one of those old planets (a player report: an old Cell save at full progress instead of the session's world).
  Each share is a 20 MB copy for a big galaxy. Since 0.7.16.1 the host is told whose copy it plays and for which planet
  it was made, and a copy saved in alone or as the host is never replaced by a later share (BUG-1434's safety part).
* Reproduce: host from a slot with several planets, join, then swap roles: the guest's galaxy menu shows them all.
* Next steps (0.7.17): share only the played planet's `.spo` plus the galaxy's own files (RE of GGEUserData.dat: a
  missing `.spo` shows "Bad or Missing Saved Game"); a "continue the last co-op world" entry for a new host.
* Fixed on fix/w75-share (0.7.17, waiting for the lab run copy_slot_planets and its twins): a share to a guest with
  world 1.1 sends the played planet's file and the galaxy's own files only (`world.share_planet`); a host in the galaxy
  menu gets "Continue <planet>" for its last co-op copy (`world.continue_coop`). The galaxy's files still list the old
  planets (not rewritten: docs/re/space.md#space-share-one-planet).
* Ticket: BUG-1434

## Tribe: on a guest's screen the host's chief sometimes holds its staff differently for about a second (2026-11-23, 0.7.16 final check)
<a id="issue-tribe-chief-grip"></a>

* What happens: while the host's chief swings or holds its staff, the guest's copy of the chief can show the staff in
  the resting grip (or none in the hand) for about 1-1.5 s.
* Reproduce: `tools/lab.py run tribe_chief_still` (failed 1 of 5 runs on rel/0.7.16 with the fix: lab 20261123-023643,
  a 1.4 s stretch at 83.4 s).
* Known: 0.7.16 attaches the staff again when the copy's first grip did not start (`tribe.hold_retry`, BUG-1347): the
  twin without it failed (lab 20261121-000724) and the test passed in 4 of 5 runs; in the failing run the guest had
  retried (retried=69) and the stretch still came, so another case remains.
* Next steps: the hold events of 20261123-023643 tribe_chief_still (the guest changed item 1.7 s before the host).
* Ticket: BUG-1347

## Space: on a colony planet a guest may see running citizens 3-4 m away from where the host has them (2026-11-23, 0.7.16 final check)
<a id="issue-space-colony-runners"></a>

* What happens: a host's colony citizen that starts or stops running can stand 3-4 m from its place on the guest's
  screen for a moment (the old final checks: 4 of 57 and 6 of 57 citizens off in space_planet_citizens).
* Reproduce: `tools/lab.py run space_planet_citizens --repeat 4` (about half of the runs before 0.7.16).
* Known: 0.7.16 sends the citizens' snapshots twice as often (`space.citizen_lead`, BUG-1404), but the lab cannot
  show it helps yet: space_planet_citizens passed also with it off (4 of 4, lab 20261122-192851), and the runner
  case space_planet_runners (BUG-1454) never found host citizens running near the guest (INCONCLUSIVE in every run).
* Next steps: a test that makes host citizens run near the guest, then both arms of the switch.
* Ticket: BUG-1404, BUG-1454

## Cell: a guest playing its own Cell world swims in a nearly empty pool for ~20 s every ~45 s (2026-11-23, fix/w84-tests)
<a id="issue-cell-own-pool-trough"></a>

* What happens: a guest that plays a Cell world of its own while it stays in the session (O1 of 0.7.13) sees its
  pool filled with ~150-180 cells, then within 5 s all but 0-25 gone, filled again 15-25 s later.
* Reproduce: `tools/lab.py run own_cell_steady --repeat 2` (FAILS while the defect is there; own_cell itself checks
  only that the pool fills). The fall is the game's tile cull (DestroyCell from 0xE7C3E6, lab 20261122-193406).
* Known: on a guest the mod's IsTileActive hook returns the game's own answer; which input of the game's tile check
  says "not active" while the guest's cell stands still is open (docs/tickets BUG-1408).
* Next steps: read the game's view box and the tile keys of the guest at a fall (`coop.pool areas`, the cull's last
  tile `g_last_tile`), then a mod fix with a switch; own_cell_steady is its test.
* 2026-11-23 (fix/w85-cell-pool): cause found: the tiles of entering the own world were made ~15 ms before the guest's
  own pool started, so their population was refused and never came (the game populates a tile only when it makes it);
  only a few edge tiles had cells. Fix `cell.solo_refill` (docs/re/cell.md#cell-own-pool-refill), waiting for the night
  run of own_cell_steady and its twin own_cell_steady_refill_off.
* Ticket: BUG-1408

## Civ: a credit can supersede an adopted wallet waiting for editor exit (2026-12-27, review/main-99cfca9b)
<a id="issue-civ-editor-credit-after-adoption"></a>

* What happens: An active guest can lose the adopted balance when the host credits the guest during an editor visit.
* Reproduce: Adopt 23500 over 2500 in Together with own money enabled. While the guest is editing, deliver K_SET sequence 2 and K_ADD sequence 3 for 100. The extracted handlers and real ledger produced 2600 instead of 23600 after return, report, save and reload. The same result occurred when the credit arrived before the first return tick. Controls without a credit retained 23500 and rejected the old sequence 1 report.
* Known: The deferred K_SET is skipped if K_ADD advances g_applied before tick (civ_wallet.cpp:722-753,831-845).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Preserve the authoritative pending base and apply later credits to that base in order.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): serialized guest wallet base and delta commits in `civwallet::GuestWallet` (`2a71588b`), verified in `tests/civ_tests.cpp`, live lab (`20261228-014250`, `20261228-032148`), and standalone `--case adopt_editor`.
* Ticket: BUG-2120

## Space Rivals: a loading status can let a budget response reach the wrong save (2026-12-27, review/main-99cfca9b)
<a id="issue-space-budget-host-load-window"></a>

* What happens: A guest in a known different Space save can apply co-op money if the last advertised host mode is Load and the host resumes Space before its next state transmission.
* Reproduce: Use distinct save IDs, unknown guest budget and a host state reporting Load. Resume Space before processing the guest request. Deliver the answer before a fresh host mode reaches the guest. With simulated delivery at 16 and 32 ms the extracted handlers changed 100000 to 58234. At 60 ms the new state had arrived and the guest kept 100000. No write to a game save was tested.
* Known: The guest guard treats Load as no mismatch (host_world.h:84).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Keep money writes suspended when a confirmed mismatch is followed by a transitional or unknown mode.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): added tri-state `host_world::SpaceWorldTracker` and `spacerivals::GuestWalletWorldPolicy` (`e13516ac`, `fbefeedc`), verified in `tests/validate_tests.cpp`, `tests/space_rivals_tests.cpp`, and live lab (`20261228-014250`, `20261228-021924`, `20261228-023946`).
* Ticket: BUG-2121

## Rejoin: a temporary read failure at first join replaces the remembered identity (2026-12-27, review/main-99cfca9b)
<a id="issue-rejoin-read-failure-at-join"></a>

* What happens: The previous identity of one remembered host can be replaced after a transient read failure at join time.
* Reproduce: Remember two hosts, restart with an empty slot, fail the first ReadFile at join for a canonical address, then allow normal exit. In an isolated Win32 simulation the first identity differed both on join and after exit. Both the no-error control and failure only at exit preserved the original.
* Known: The lookup path in rejoin.cpp:168-175 returns the same absence result for unreadable and missing data.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Propagate the read result to the caller.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): propagated `DiskRead::Unreadable` through `rejoin::SessionState` and bounded `PendingJoin` retry (`77b3d8b1`), verified in `tests/store_tests.cpp`, `win_unit` (`20261228-014204`), and live lab rejoin suites (`20261228-014250`).
* Ticket: BUG-2122

## Space: the layout cache stops tracking new colonies after 200 distinct planets (2026-12-27, review/main-99cfca9b)
<a id="issue-space-city-cache-stale-cap"></a>

* What happens: Colonies above the first 200 can be saved without cities.
* Reproduce: Pass layouts through the real admission condition before running the save callback. The isolated probe persisted 200 layouts for 201 and 249 planets, and 200 for 200. Replace the full roster with a new planet in the same epoch. One colony ID and zero layouts were saved. Calling the packing helper alone bypasses this condition.
* Known: The receiving path limits the per-player map to 200 entries in space_map.cpp:535,2282.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Align the number of active layouts with the supported roster.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): aligned `spacelogic::ColonyLayoutCache` to 250 active layouts with bounded staging and atomic multipart store commits (`f5c34e1d`, `67f4f3d3`), verified in `tests/space_tests.cpp`, `tests/store_tests.cpp`, and live lab (`20261228-014250`, `20261228-021924`).
* Ticket: BUG-2123

## Space: a repeated restore reply can complete the next batch early (2026-12-27, review/main-99cfca9b)
<a id="issue-space-restore-duplicate-reply"></a>

* What happens: The host can save a partial roster as complete while the guest is still restoring the last colony.
* Reproduce: Restore 201 planets in FIFO order. Finish the first batch at 9.95 s and let the host retry it at 10.01 s before receiving the first reply. Deliver both replies and make planet 201 wait. At the next roster and save the extracted handlers persisted 200 IDs. Without the retry they kept 201. After the wait ended both controls converged to 201.
* Known: KeptDone has no batch identifier.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Correlate completion with the current transfer and batch.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): added `space 1.14` correlation tags and `spacelogic::HostKeptTransfer` (`a22d4c09`, `e2f87a22`), verified in unit/wire tests and live lab (`20261228-014250`, `20261228-021924`).
* Ticket: BUG-2124

## Space: multi-tick restore forgets earlier successes and failures (2026-12-27, review/main-99cfca9b)
<a id="issue-space-restore-wait-history"></a>

* What happens: A restore split by a temporary wait can omit earlier failures from its final reply.
* Reproduce: In a 200-item first batch let planet 20 fail and 10 wait, then complete 10. The isolated guest reply reported zero failures. With one temporary wait followed by success only one of 200 IDs remained tracked. Replaying the first batch of a 201-planet restore produced 401 colony calls versus 201 for the split pass without replay.
* Known: The restore task recreates the failed list on every invocation and clears g_restored_in_epoch until completion (space_map.cpp:1106-1109).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Keep per-batch failures and completed planets across passes.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): implemented resumable `spacelogic::GuestRestoreState` (`01a9538c`), verified in `tests/space_tests.cpp` and live lab (`20261228-014250`, `20261228-021924`).
* Ticket: BUG-2125

## Space: an older guest acknowledges a second colony batch without applying it (2026-12-27, review/main-99cfca9b)
<a id="issue-space-older-guest-restore-tail"></a>

* What happens: The host in 0.8.14 can accept a shorter restored roster as complete from a 0.8.13 guest.
* Reproduce: Pair the current host handlers with the guest K_KEPT branch from 8383ab8c and the unchanged codec. For 249 IDs the simulated guest and subsequent host roster retained 200 with completion reported. Two current handlers retained 249. The 200-ID controls both passed. A separate simulation with current Session objects advertising the two versions accepted the join. No mixed live binaries were launched.
* Known: The two versions have matching family revisions.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Advertise a multi-batch capability and avoid replacing a longer stored roster when a peer lacks it.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): negotiated `space 1.14` multi-batch capability with single-packet `<= 250` legacy support and `> 250` protected block (`a22d4c09`), verified in unit/wire tests and same-version live lab (`20261228-014250`, `20261228-021924`).
* Ticket: BUG-2126

## Space: a quick slot change can carry the old roster into the new store (2026-12-27, review/main-99cfca9b)
<a id="issue-space-quick-same-name-slot"></a>

* What happens: A rapid switch between two slots with the same planet name and same player can replace the second stored colony list with the first.
* Reproduce: Model two parsed stores with matching planet names and one shared player. Change the anchor and slot 0.2 seconds after the previous poll without an observed menu. After the later poll and save, slot two changed from planet ID 222 to 111. With a 1.2 second interval it retained 222. The slot switch timing is synthetic and its reachability in gameplay is not established.
* Known: The one-second path poll in store.cpp:308-310 can leave the previous slot open across an anchor change.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Validate the current full slot key before hydration on a world change.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): bound `pstore::StoreHost` and `spacekept::disk_sync_from` to the verified full normalized slot before import/save (`3f2b8b79`, `67f4f3d3`), verified in `tests/store_tests.cpp`, `tests/space_tests.cpp`, and live lab (`20261228-014250`, `20261228-021924`).
* Ticket: BUG-2127

## Space: the first spice pickup after a reload can be lost on an unchanged snapshot (2026-12-27, review/main-99cfca9b)
<a id="issue-space-unchanged-reload-spice"></a>

* What happens: A pickup can be undone when the first host update in a new world epoch looks identical to the previous one.
* Reproduce: Load again after one second with three cities and 12 spice in the first. In the handler simulation, collecting 10 before the first full update emitted no K_SPICE_TAKEN and the next snapshot left 12 on both sides. Changing a neighboring city on load induced a snapshot and both sides ended at 2.
* Known: The host restarts scanning but retains g_sent and g_last_send across epochs at space_planets.cpp:165-194.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Force a fresh snapshot on a confirmed new epoch or new guest and reconcile collections while the baseline is pending.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): added epoch baseline invalidation and pre-baseline guest spice reconciliation (`space.colony_spice_reconcile`, `4eceee2e`, `7bd2bed1`), verified in `tests/space_tests.cpp`, live lab (`20261228-014250`), and standalone `--case reload_pickup`.
* Ticket: BUG-2128

## Cell: continuous snapshots can stall chat and reliable game updates (2026-12-27, review/main-99cfca9b)
<a id="issue-cell-reliable-queue-no-progress"></a>

* What happens: At low frame rates in a dense scene the reliable queue can stop making progress while positions and cell snapshots continue.
* Reproduce: Use two Session objects with LinkPace, 125 ms frames, a 300-byte chat message accepted by typed_text, another short message and simulated Cell payloads. With 900 cells per round and zero loss, 5200 chunks and 80 poses arrived in 10 s but neither chat nor any of five reliable food messages arrived. All seven arrived after snapshots stopped. With 250 cells, 240 bytes or 66 ms frames all arrived during the run.
* Known: At RTT above 40 ms the regular send budget in net/session.cpp:1386-1389 is 42 packets.
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Guarantee progress of the oldest eligible reliable message within the frame budget.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): reserved packet index 1 for `reliable_first` packing in `net::Session::flush()` (`9441c968`), verified in `tests/sim_chaos_tests.cpp` and live lab (`20261228-014250`).
* Ticket: BUG-2129

## Net: first player pose can be sent ahead of the welcome message (2026-12-27, review/main-99cfca9b)
<a id="issue-net-welcome-first-pose"></a>

* What happens: A guest can miss the first pose when the host accepts a join on a position update frame.
* Reproduce: Simulate two sessions without loss. Process HELLO and queue a position in the same host frame, then wait three 16 ms frames. One connection event but zero poses arrived. The old ordering produced one pose by 48 ms, as did the control where the guest had already joined.
* Known: The frame now queues the unreliable position before flushing (coop.cpp:1401-1426).
* Not checked: Incidence in a live game. The regression case uses an isolated simulation.
* Next steps: Send the welcome before the first pose for a newly accepted peer or explicitly schedule a fresh pose after acceptance.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): tracked `MSG_WELCOME` reliable sequence range and held freshest initial pose until WELCOME ACK (`54533748`), verified in `tests/net_tests.cpp` and live lab (`20261228-014250`).
* Ticket: BUG-2130

## Build: installer can stay stale after an included updater header changes (2026-12-27, review/main-99cfca9b)
<a id="issue-build-installer-header-deps"></a>

* What happens: After a header edit both test binaries rebuild correctly but the installer can stay up to date with older code.
* Reproduce: In a disposable 99cfca9b archive build the installer and both test targets. Plant compile errors in host_world.h and winupdate.h. Both test targets fail on the planted errors while make build/SporeCoopSetup.exe says it is up to date. Touching installer/install.cpp exposes the Windows header error during installer compilation.
* Known: The installer rule in Makefile:100 depends on a manual subset of headers.
* Not checked: Other toolchains.
* Next steps: Give the installer its own object and dependency files and preserve its version flags.
* Fixed 2026-12-28 (fix/coop-quality, unreleased): compiled per-TU setup objects with `-MMD -MP` dependency tracking and version stamp (`5f4789c6`, `17d36d97`), verified via incremental header-change build checks, `make test-win`, and `win_unit` (`20261228-014204`).
* Ticket: BUG-2131

## Space: splitting one star between restore batches can drop both colonies (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2132"></a>

Two colonies on the same star can block each other during restoration if one is the last planet of a batch and the other is the first of the next. In the model the saved list and layouts shrank from 201 to 199.

Start with 201 IDs and layouts. See [BUG-2132](../tickets/BUG-2132-space-splitting-one-star-between-restore-batches.md) for the isolated reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Space: a late restore reply leaves subsequent colony progress blocked (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2133"></a>

The guest can finish restoring a planet after the host stops retrying. The host then preserves the old list but refuses later valid progress from this guest within the same restore scope.

Start one tagged restore and make the current planet wait. See [BUG-2133](../tickets/BUG-2133-space-a-late-restore-reply-leaves-subsequent-col.md) for the isolated reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Civ: wallet records can cross slots when a save opens the next store before the wallet tick (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2134"></a>

If saving is the first operation to open slot B before the Civ wallet tick, a balance from slot A can be collected into B for the same guest. This is a conditional ordering risk.

Use two stores with the same planet name and guest key, balances 11100 and 22200. See [BUG-2134](../tickets/BUG-2134-civ-wallet-records-can-cross-slots-when-a-save-o.md) for the isolated reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Rejoin: a first session can lose its progress link on a recovery slot or exit read failure (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2135"></a>

In a first session without a persistent entry yet, one failed recovery-slot read after a crash or one failed kept-file read during exit can break the link to the original host-side progress on restart.

Use the current SessionState and a fake I/O adapter. See [BUG-2135](../tickets/BUG-2135-rejoin-a-first-session-can-lose-its-progress-lin.md) for the isolated reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Space: partner ship flags may apply twice or stay stale after a replacement (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2136"></a>

A single partner ship flag update can be applied twice. When a replacement ship reuses the same address or a queued task is cancelled, the applied-state cache can disagree with the actual ship.

With extracted event and frame paths, the current epoch queue and a simulated ship, a single bit change scheduled two setter calls. See [BUG-2136](../tickets/BUG-2136-space-partner-ship-flags-may-apply-twice-or-stay.md) for the isolated reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Fields: the host retains expired values for departed world objects (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2137"></a>

During a long session with object churn, the host retains obsolete field snapshots per guest until a world or player reset. This increases memory use with the number of past object identities.

In an extracted host_tick with the production codec, simulate 56 world objects with changing high serial bits every 0.5 seconds for 600 passes and three guests. See [BUG-2137](../tickets/BUG-2137-fields-the-host-retains-expired-values-for-depar.md) for the isolated reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Release documentation still identifies 0.8.14 as current after 0.8.15 (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2138"></a>

On the 0.8.15 tree check the README update recommendation and the Current release line. Both still name 0.8.14.
See [BUG-2138](../tickets/BUG-2138-release-documentation-still-identifies-0-8-14-as.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Lab suite omits the wallet adoption and first spice pickup regression cases (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2139"></a>

Check the lab registry for the explicit cases adopt_editor and reload_pickup. Both standalone code paths exist
but are absent from the registered commands.
See [BUG-2139](../tickets/BUG-2139-lab-suite-omits-the-wallet-adoption-and-first-sp.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Store adoption reports success or consumes the source when persistence fails (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2140"></a>

Move an offline player's records to a longer name when the original file is just below the size limit. Compare
the command result with the reloaded file and retry the same operation. The isolated model leaves the new owner
in memory and the original owner on disk.
See [BUG-2140](../tickets/BUG-2140-store-adoption-reports-success-or-consumes-the-s.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Space: a spice pickup can erase production in an untouched city (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2141"></a>

In a two-city shared colony, collect spice in the first city and let the second produce more before the host receives the report. A tagged zero deduction in the second city can overwrite its fresh production. See [BUG-2141](../tickets/BUG-2141-space-collecting-spice-in-one-city-can-erase-fre.md) for the native model and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Creature: a deferred Together nest migration can use the next occupant of a guest slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2142"></a>

In Creature Together, let a guest request a migration before the host streams in the nest. Have that guest leave and another take the same slot near the nest before it loads. The host can validate the old request with the replacement's position and forward the move to everyone except the replacement.

An isolated check recorded a host join and a relay to the observer. An empty slot or a distant replacement produced neither. See [BUG-2142](../tickets/BUG-2142-creature-a-deferred-together-nest-migration-can.md) for the setup and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Space: an old shared colony edit can overwrite the current one for a joining guest (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2143"></a>

Have a guest edit a shared city, then edit it again on the host and let a second guest join. The old partner layout can arrive after the current host layout and replace it on the joining side. See [BUG-2143](../tickets/BUG-2143-space-a-joining-guest-can-replay-an-older-shared.md) for the native reproduction, a queued-send variant and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Autosave announces completion before the queued save has been confirmed (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2144"></a>

Queue an autosave and delay or omit its completion. In the isolated check both participants received a
completion notice even in the case eventually counted as lost.
See [BUG-2144](../tickets/BUG-2144-autosave-announces-completion-before-the-queued.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## F9 shows the previous save time after the host switches to another slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2145"></a>

Save slot A, open B without restarting the process and check the host's F9 save age before saving B. The
formatter still reports A's recent save in the isolated check.
See [BUG-2145](../tickets/BUG-2145-f9-shows-the-previous-save-time-after-the-host-s.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Civ newcomer funding can create money after a planner purchase (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2146"></a>

In Together with individual wallets, have one guest spend 500 out of 600 on a turret and let another player join before the next balance report. With 600 held by the host, the isolated wallet model ends with 800 across all three wallets instead of 700. Joining after the report preserves 700.

See [BUG-2146](../tickets/BUG-2146-civ-newcomer-funding-creates-money-after-unrepor.md) for the timing, controls and remaining live check.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Cell: a world reload reuses guest meal IDs and silently drops fresh food or editor spends (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2147"></a>

With shared Cell progress, record several guest meals and an editor spend. Have the host save and share the same world again without disconnecting. After the guest loads, new food and spends can be ignored until the guest passes its old meal number.

An isolated check at acknowledgement 3 lost the next three actions. Reloading both sides still lost the editor spend. See [BUG-2147](../tickets/BUG-2147-cell-a-world-reload-reuses-guest-meal-ids-and-si.md) for the controls and proposed live check.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Civ planner updates can replay out of order after closing the planner (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2148"></a>

In a shared capital, keep the host planner open while a guest rotates one house. Deliver the guest's next rotation on the first frame the host detects its planner is closed. In the isolated check the host applied the older rotation last. Delivery one frame earlier or later preserved the correct order.

See [BUG-2148](../tickets/BUG-2148-civ-planner-updates-can-replay-in-reverse-order.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Undoing the first act deletion puts new guest markers in the restored act (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2149"></a>

Delete the first act, place a new marker alongside an existing one in the now-first act as guest, then undo the
deletion as leader. Their act bindings split in the published draft.
See [BUG-2149](../tickets/BUG-2149-undoing-the-first-act-deletion-puts-new-guest-ma.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Console adoption can write the previous slot before the next store tick (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2150"></a>

With a previous store still open, dispatch adoption before the frame that updates the store to a new or
unresolved slot. The legacy transfer can change the previous slot, and an asynchronous transfer can be dropped
after success.
See [BUG-2150](../tickets/BUG-2150-console-adoption-can-write-the-previous-slot-bef.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A delayed player pose can attach to the replacement before its first fresh pose (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2151"></a>

In a three-player session, delay one departing guest's last position until after another guest takes its slot but before the replacement moves. The observer can keep the old position when the departing clock was ahead. See [BUG-2151](../tickets/BUG-2151-a-delayed-player-pose-can-attach-to-the-replacem.md) for the controls and limits.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Tribe Rivals credits the host for guest conquests after a session restart (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2152"></a>

Rehost a planet with five NPC villages, one conquered by the host and two by a guest. In the isolated check the new host scan counted all three for the host and selected a winner, even though the guest assignment survived. See [BUG-2152](../tickets/BUG-2152-tribe-rivals-credits-the-host-for-guest-conquest.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A temporary settings read failure can replace a saved world preset with defaults (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2153"></a>

Open a saved world with all.max_players=2 and all.late_join=0. Simulate one failed or interrupted settings read
followed by a successful replacement. Reopening the file shows 4 and 1.
See [BUG-2153](../tickets/BUG-2153-a-temporary-settings-read-failure-can-replace-a.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A departed Adventure captain can revive the leader through a lingering puppet (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2154"></a>

Down the leader with one teammate nearby and another far away. Let the nearby teammate leave the adventure
without disconnecting. A lingering puppet can revive the leader for free after the departure is processed.
See [BUG-2154](../tickets/BUG-2154-adventure-a-departed-captain-can-revive-the-lead.md) for the controls and isolated reproduction.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Tribe Rivals drops earned guest totem segments during a pending save (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2155"></a>

Complete a new guest alliance while a host save is pending. If the totem task runs before the save clears, the recorded alliance can outlive its missing segment. See [BUG-2155](../tickets/BUG-2155-tribe-rivals-drops-earned-guest-totem-segments-d.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Party difficulty tooltips advertise the wrong auto scaling in Adventures (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2156"></a>

Compare the F9 party difficulty tooltip in each language with an auto Together Adventure. The two-, three- and
four-player values shown are 135, 170 and 200 percent while the Adventure helpers give 125, 150 and 175.
See [BUG-2156](../tickets/BUG-2156-party-difficulty-tooltips-advertise-the-wrong-au.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Guests can lose the next mode from the vote banner across different languages (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2157"></a>

Use a non-English host and a guest with another language for Cell to Creature. Check the mode in the banner
before and after the host changes it. The stage resolver returned no stage in 16 of 25 locale pairs.
See [BUG-2157](../tickets/BUG-2157-guests-can-lose-the-next-mode-from-the-vote-bann.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Adventure leader handoff drops confirmed Collect credit while the new leader is paused (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2158"></a>

Open Esc while another captain collects the first of two items. Promote the paused follower before its queued
credit runs. The second pickup can leave the shared count at one.
See [BUG-2158](../tickets/BUG-2158-adventure-leader-handoff-drops-confirmed-collect.md) for the controls and isolated reproduction.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Adventure late joins cannot replay Collect progress seeded after a leader change (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2159"></a>

Switch leaders after applying one of two Collect pickups, then bring a new captain into the mission. The counter
is retained on the leader, but the newcomer gets an empty replay.
See [BUG-2159](../tickets/BUG-2159-adventure-late-joins-cannot-replay-collect-progr.md) for the controls and isolated reproduction.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Tribe Together can give a pending birth to the next player in the same slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2160"></a>

In Together, let a guest leave with a pending birth and no matched hut effect. Have someone else join in the same slot within four seconds. The host can give the original player's child to the newcomer. See [BUG-2160](../tickets/BUG-2160-tribe-together-can-give-a-pending-birth-to-the-n.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Unrelated reliable traffic can keep a completed world share in flight (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2161"></a>

During a world transfer keep later reliable messages overlapping the guest's menu and load. The host can miss the transition even though all world messages were acknowledged. See [BUG-2161](../tickets/BUG-2161-unrelated-reliable-traffic-can-keep-a-completed.md) for the controls and limits.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Adventure leadership changes let captains count the same Move To landmark twice (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2162"></a>

Credit a landmark in a two-target Move To goal, change adventure leaders and have another captain visit the same
landmark. The journal can reach two credits from one distinct landmark.
See [BUG-2162](../tickets/BUG-2162-adventure-leadership-changes-let-captains-count.md) for the controls and isolated reproduction.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Reclaiming a governor role on reconnect restarts the cooldown only on the guest (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2163"></a>

Choose military at 100 seconds, reconnect and reclaim it at 200, then try to switch at 221. The client can block
another 99 seconds after the host cooldown expires.
See [BUG-2163](../tickets/BUG-2163-reclaiming-a-governor-role-on-reconnect-restarts.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A returning economic governor cannot reclaim the role one F9 click at a time (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2164"></a>

Rejoin as a former economic governor during cooldown. Let each F9 click finish. Either arrow returns to none,
while a direct request for the old economic role succeeds.
See [BUG-2164](../tickets/BUG-2164-a-returning-economic-governor-cannot-reclaim-the.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Paced creation relays survive the departure of their owner (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2165"></a>

Queue a creature selection for an observer whose outgoing window is full. Let the sender leave and its slot be reused before the observer queue drains. The old selection still reaches the player apply callback. See [BUG-2165](../tickets/BUG-2165-paced-creation-relays-survive-the-departure-of-t.md) for the controls and limits.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Tribe Together can charge twice for a birth when food arrives in the same frame (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2166"></a>

Have a guest pay 10 food for a baby and deliver a second guest's +1 before the next host food sample. Starting at 60, the isolated host model produced one child but ended at 41 instead of 51. See [BUG-2166](../tickets/BUG-2166-tribe-together-can-charge-twice-for-a-birth-when.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Adventure vehicle streaming can permanently skip every vehicle after the first sixteen (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2167"></a>

Keep 17 moving scenario vehicles in a stable enumeration order. The last vehicle can get no movement samples as
the first 16 are sent every time.
See [BUG-2167](../tickets/BUG-2167-adventure-vehicle-streaming-can-permanently-skip.md) for the controls and isolated reproduction.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Tribe Rivals adoption overwrites the old village with the temporary assignment (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2168"></a>

Rejoin with a new identity, wait for a temporary village, then adopt the old player. A successful save can contain the temporary village twice. Reconnecting selects that village instead of the original. See [BUG-2168](../tickets/BUG-2168-tribe-rivals-adoption-overwrites-the-old-village.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Repeated unconfirmed share saves can send an unchanged older world after retries (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2169"></a>

Keep an existing planet file unchanged while four share saves are posted but never confirmed. After three retries the pending loop can select the old file, mark the guest as shared and request a Tribe host reload. See [BUG-2169](../tickets/BUG-2169-repeated-unconfirmed-share-saves-can-send-an-unc.md) for the controls and limits.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Saving offline progress can evict the current player at the world record limit (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2170"></a>

Open a full world store with own progress enabled and add one new guest sorting before the stored guests. Save
the session and reload the records. The active guest can disappear, and repeated pruning can drop unrelated
records.
See [BUG-2170](../tickets/BUG-2170-saving-offline-progress-can-evict-the-current-pl.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Expired revive cooldowns accumulate for departed guests until the world or host session changes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2171"></a>

In Creature, let distinct guests leave while downed in the same world. Inspect the host cooldown map past the
last deadline. Expired entries remain even though none can still affect a revive.
See [BUG-2171](../tickets/BUG-2171-expired-revive-cooldowns-accumulate-for-departed.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Two unchanged Adventure invitations repeatedly replace each other in the F9 lobby (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2172"></a>

Keep two guests in different active Adventures while the host waits at the Galaxy Menu. Repeated presence
refreshes alternate the F9 invitation and can displace earlier feed entries even when neither guest changes
missions.
See [BUG-2172](../tickets/BUG-2172-two-unchanged-adventure-invitations-repeatedly-r.md) for the controls and isolated reproduction.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Tribe Rivals can assign an offline village twice after six automatic spawns (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2173"></a>

After six successful automatic formations, let a newcomer join when the only eligible village belongs to an offline player. The host can assign it twice and reset its food and tier. See [BUG-2173](../tickets/BUG-2173-tribe-rivals-can-assign-an-offline-village-twice.md) for the reproduction and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Lab reports success when a worker exits with tests left unreported (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2174"></a>

An exception opening a test log ended a worker with two cases unreported. The lab counted only the first pass and returned 0. See [BUG-2174](../tickets/BUG-2174-lab-reports-success-when-a-worker-exits-with-tes.md) for the controls and limits.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Lab accepts an empty lane set and negative counts can exceed the configured cap (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2175"></a>

The runner accepted an empty set of lanes as a passing run with zero tests. A negative count also selected nine IDs under a six-lane limit in an isolated scheduler probe. See [BUG-2175](../tickets/BUG-2175-lab-accepts-an-empty-lane-set-and-negative-count.md) for the controls and limits.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Automatic lab lane selection can include the owner-reserved lane with valid options (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2176"></a>

Evaluate automatic assignment for three ordinary worker lanes with the first five skipped. Lane 8 is selected
despite its owner reservation. Reproduce with the selector alone, without starting any lanes.
See [BUG-2176](../tickets/BUG-2176-automatic-lab-lane-selection-can-include-the-own.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A matching Armada snapshot cancels the guest's queued raid (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2177"></a>

Keep the host away and put two guest crew members on the target. Deliver START and the active
contract state before the guest's game callback. No wave starts and the host can wait over three
minutes. See [BUG-2177](../tickets/BUG-2177-space-armada-drops-a-delegated-wave-when-start-a.md) for the ordering controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## An elected guest Run Leader cannot send scenario NPC effects, sneak or sprint changes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2178"></a>

Start a mission on guests 1 and 2 with host 0 outside. Trigger a sneak or sprint on
the elected leader's NPC. None of the participants sends that change to the follower.
See [BUG-2178](../tickets/BUG-2178-an-elected-guest-run-leader-cannot-send-scenario.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Setup ignores the requested offline version when a newer local pack is present (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2179"></a>

With /S /version:0.8.13 offline, add a 0.8.15 pack beside a working 0.8.13 pack. The matching local install
fails.
See [BUG-2179](../tickets/BUG-2179-setup-ignores-the-requested-offline-version-when.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Setup loses an explicit version choice while waiting for the release list (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2180"></a>

Open graphical setup with /version:0.8.15 and a local 0.8.13 file. Let 0.8.15 appear in the release list and
inspect the job version without touching the selector.
See [BUG-2180](../tickets/BUG-2180-setup-loses-an-explicit-version-choice-while-wai.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A guest Cell card from a previous planet blocks reporting or picking it in a new campaign (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2181"></a>

Report a Cell diet, then switch planets while connected. With no prior history on the second planet the guest
can lose the Cell choice or suppress a matching diet report.
See [BUG-2181](../tickets/BUG-2181-a-guest-cell-card-from-a-previous-planet-blocks.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Armada can inherit progress from the previous contract (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2182"></a>

Finish a local raid or cancel a delegated one. Start another Armada and have a third crew member
accept before the first wave. The host can reject the request or keep the old guest leader and
skip delegation. See [BUG-2182](../tickets/BUG-2182-space-armada-carries-ship-progress-and-delegated.md) for controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## The downgrade confirmation can retry a different release after the setup list refreshes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2183"></a>

Start a local downgrade while release discovery runs. Refresh the automatic choice before accepting the prompt.
The retry can use the new selection instead of the version named in the question.
See [BUG-2183](../tickets/BUG-2183-the-downgrade-confirmation-can-retry-a-different.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## An unavailable latest redirect lets setup promote a preview from the fallback feed (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2184"></a>

Feed setup an Atom list led by a release candidate while both API and latest redirect are unavailable. The
preview becomes the default even with a stable entry present.
See [BUG-2184](../tickets/BUG-2184-an-unavailable-latest-redirect-lets-setup-promot.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A queued solo species event can outlive its guest slot in Creature Rivals (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2185"></a>

Queue a guest's solo impression on host return. Reuse the slot before the deferred
callback runs. It can credit the new occupant's Rivals species table.
See [BUG-2185](../tickets/BUG-2185-a-queued-solo-species-event-can-outlive-its-gues.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Rivals carries Influence and pending draft rewards into an unrelated campaign (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2186"></a>

Earn Influence and a draft payout on A, then open a fresh B in the same session before collection. The host can
include both balances in B.
See [BUG-2186](../tickets/BUG-2186-rivals-carries-influence-and-pending-draft-rewar.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Rivals extends active NPC protection whenever another player joins (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2187"></a>

Protect a bond, wait four seconds after a broadcast and admit another player. The existing protection can gain
four seconds without a purchase.
See [BUG-2187](../tickets/BUG-2187-rivals-extends-active-npc-protection-whenever-an.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A replacement guest can inherit the departed reporter exception on a delayed DNA goal (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2188"></a>

Receive a guest goal while the host has no avatar. Replace the reporter in the same
slot before payout. The host selects the newcomer even without a live DNA report.
See [BUG-2188](../tickets/BUG-2188-a-replacement-guest-can-inherit-the-departed-rep.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Guest pack sync treats an unperformed posse or UI addition as complete (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2189"></a>

Deliver a guest pack binding while the first outside-frame addition lacks a UI or
noun manager. Restore that service and refresh the same list. The missed call stays skipped.
See [BUG-2189](../tickets/BUG-2189-guest-pack-sync-treats-an-unperformed-posse-or-u.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Rivals loads an old alliance breakup into a different saved campaign (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2190"></a>

Start an alliance breakup, then switch within 60 seconds to another saved campaign where the same players are
allies. The first campaign's countdown can start a war in the second.
See [BUG-2190](../tickets/BUG-2190-rivals-loads-an-old-alliance-breakup-into-a-diff.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## An older diplomacy table reverses newer host changes (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2191"></a>

Deliver the host's periodic table and a later declaration of war or peace for the same NPC before
the guest drains its inbox. The guest restores the earlier relationship. See
[BUG-2191](../tickets/BUG-2191-space-diplomacy-replays-an-older-host-snapshot-a.md) for both delivery orders.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Turning borderless off cannot restore the window after a failed placement snapshot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2192"></a>

Fail the initial placement capture while applying borderless, then switch it off with working calls. The flag
clears but window position and borders do not recover.
See [BUG-2192](../tickets/BUG-2192-turning-borderless-off-cannot-restore-the-window.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A fourth finisher can win a Rivals race when second place leaves before first (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2193"></a>

Have three guests finish in order, disconnect second then first, and let the host finish. The remaining guest
loses first place to a later finisher.
See [BUG-2193](../tickets/BUG-2193-a-fourth-finisher-can-win-a-rivals-race-when-sec.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Repeated co-op warnings can stay invisible indefinitely after their first card is evicted (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2194"></a>

Queue six messages before building cards and retry the first message every two seconds. It can remain suppressed
indefinitely after the other cards disappear.
See [BUG-2194](../tickets/BUG-2194-repeated-co-op-warnings-can-stay-invisible-indef.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A covered notification expires during a long gap between frames (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2195"></a>

While a new info card is hidden by an overlay, skip animation callbacks for eight seconds. Resume under cover
and then uncover. The card has already expired.
See [BUG-2195](../tickets/BUG-2195-a-covered-notification-expires-during-a-long-gap.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A guest still editing 25 seconds after host return loses queued solo hunt and social events (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2196"></a>

Record a guest kill with the host away. Keep the guest editing until a minute after
the host returns. Its submission is discarded on both ends.
See [BUG-2196](../tickets/BUG-2196-a-guest-still-editing-25-seconds-after-host-retu.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Guests can report a Chronicle tie after a decisive stage win leaves the 32-row history (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2197"></a>

Tie two players on total points, retaining one extra stage win for one player. Fill the last 32 rows with equal
colony scores. F9 can label the game a tie only on guests.
See [BUG-2197](../tickets/BUG-2197-guests-can-report-a-chronicle-tie-after-a-decisi.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Guest Continue loses the originating stage of a pending Rivals draft payout (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2198"></a>

Export a guest snapshot containing an unpaid Tribe draft reward, then restore it as host. A Creature-source
request can consume the entire amount before a Tribe-source claim.
See [BUG-2198](../tickets/BUG-2198-guest-continue-loses-the-originating-stage-of-a.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Paced replay can undo live terraforming and renames (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2199"></a>

Queue five planet records or names for a guest. Change the remaining item after the first four
are sent. The older queued value arrives after the live update. See
[BUG-2199](../tickets/BUG-2199-queued-space-terraforming-replays-can-overwrite.md) for delivery controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Together scales partner poison clouds as NPC damage when friendly fire is enabled (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2200"></a>

With friendly fire enabled in Together, compare one partner poison hit at 100 and 200 percent party difficulty.
The multiplier applies even when the owner is correctly recorded.
See [BUG-2200](../tickets/BUG-2200-together-scales-a-partners-poison-cloud-as-npc-d.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Shared notices attribute prior spending to the next player in the same slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2201"></a>

Queue a second purchase, replace the player in the same slot during the ten-second notice window, then spend
again. The last notice combines both players' spending under the new name.
See [BUG-2201](../tickets/BUG-2201-shared-spending-notices-charge-the-previous-occu.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A full species snapshot silently loses a record when the host adds its missing home species (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2202"></a>

Generate 512 native species entries without the home species and append the host
key last in sort order. The guest accepts a snapshot missing that key.
See [BUG-2202](../tickets/BUG-2202-a-full-species-snapshot-silently-loses-a-record.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A species line from the previous campaign can overwrite the next save after kStored (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2203"></a>

Use two campaigns with distinct guest designs. Switch to B, issue its stored line, then save before the guest
replies. B's design can be replaced by A's.
See [BUG-2203](../tickets/BUG-2203-a-species-line-from-the-previous-campaign-can-ov.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A stored creature can block all guest design updates in Space (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2204"></a>

Load Space with a saved guest Creature and edit a local design. The guest accepts the change but publication can
wait indefinitely for a planet stage.
See [BUG-2204](../tickets/BUG-2204-a-stored-creature-can-block-all-guest-design-upd.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Avatar FX sends a keyed start without its matching stop once 64 keys are tracked (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2205"></a>

Send 65 distinct tracked starts at 10 per second, then stop the last one.
That start reaches the wire but its stop is filtered out.
See [BUG-2205](../tickets/BUG-2205-avatar-fx-sends-a-keyed-start-without-its-matchi.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A Core visitor leaving can cost a partner the Staff of Life (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2206"></a>

In Together, let one guest enter the Core while another is busy or restoring cargo away from
the gate. Have the visitor leave before the reward tick can schedule the gift. The remaining
player can miss the Staff. See [BUG-2206](../tickets/BUG-2206-space-finale-loses-the-pending-staff-of-life-if.md) for controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A burst of queued one-shot effects can discard an avatar stop before relay (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2207"></a>

Start one avatar effect and queue 255 hit effects before its stop in the next
drain interval. The ring drops the stop before the sender can apply its exemption.
See [BUG-2207](../tickets/BUG-2207-a-burst-of-queued-one-shot-effects-can-discard-a.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Two food totals before guest bundle creation can report a purchase that never happened (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2208"></a>

Start a guest with no food bundles and deliver 20 then 25 before the first bundle task. Check for an unsolicited
-20 change and only 5 food after the task.
See [BUG-2208](../tickets/BUG-2208-two-food-totals-before-guest-bundle-creation-can.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Host can acknowledge a food contribution then discard it during an editor visit (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2209"></a>

On an empty host stock, schedule +20 from a guest. Run bundle creation in an editor and resume the same Tribe.
The outgoing total can acknowledge the contribution without including it.
See [BUG-2209](../tickets/BUG-2209-host-can-acknowledge-a-food-contribution-then-di.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Pending pack rebinds can apply guest stance changes to a recycled creature (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2210"></a>

Keep a guest pack rebind pending, replace the object at its address with another
serial and deliver a sneak state before reconciliation. The replacement gets the call.
See [BUG-2210](../tickets/BUG-2210-pending-pack-rebinds-can-apply-guest-stance-chan.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Reloading a decided Civ Rivals majority restores a full catch-up timer (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2211"></a>

Reach a Civ majority and reload during wrap-up with one unranked player. The normal 20-second timer can restart
at 300 seconds.
See [BUG-2211](../tickets/BUG-2211-reloading-a-decided-civ-rivals-majority-restores.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A delayed Give can target the new occupant of a slot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2212"></a>

Defer the F9 Give button, replace the displayed partner in the same player slot and run the
action. The sender spends charges on the replacement. See
[BUG-2212](../tickets/BUG-2212-a-deferred-space-give-action-can-send-tool-charg.md) for the slot controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Out-of-order guest poses change pack stance and reset Space emigration before rejection (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2213"></a>

On one unchanged connection deliver sprint at 150 ms after standing at 200 ms.
The host keeps the newer pose yet issues the older sprint change to the pack.
See [BUG-2213](../tickets/BUG-2213-out-of-order-guest-poses-change-pack-stance-and.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Deferred lifecycle observers reorder nested events ahead of earlier queued transitions (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2214"></a>

Post two events from a deferred observer and a third from the first child. The third overtakes the second only
on the deferred path.
See [BUG-2214](../tickets/BUG-2214-deferred-lifecycle-observers-reorder-nested-even.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A temporary profile folder lookup failure can replace an existing world store with an empty snapshot (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2215"></a>

Fail only the initial profile directory lookup, recover it and save the same campaign. A valid existing
world file can be replaced before any read.
See [BUG-2215](../tickets/BUG-2215-a-temporary-profile-folder-lookup-failure-can-re.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A throwing lifecycle state reset can leave every later transition queued forever (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2216"></a>

Throw once in a world reset or held callback, catch outside fire, then post session end. The session observer
never runs and dispatch remains marked busy.
See [BUG-2216](../tickets/BUG-2216-a-throwing-lifecycle-state-reset-can-leave-every.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Lifecycle lint accepts an unregistered handler when a sibling namespace registers its namesake (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2217"></a>

Put two on_player_leave functions in sibling namespaces of one file and register only the first. ratchet_lint
accepts the missing second registration.
See [BUG-2217](../tickets/BUG-2217-lifecycle-lint-accepts-an-unregistered-handler-w.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## The session lifecycle log gate loses residual owners after the first line (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2218"></a>

Emit a session residual warning with test.planted_leftover first and a second owner. The normal line parser
misses the second owner, while a flattened warning triggers the gate.
See [BUG-2218](../tickets/BUG-2218-the-session-lifecycle-log-gate-loses-residual-ow.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Repeated outside-frame wakeups bypass the frame budget even without task requeueing (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2219"></a>

Queue 24 independent short outside-frame tasks. Dispatch all pending window messages before advancing the
frame. Each wake can spend another full budget.
See [BUG-2219](../tickets/BUG-2219-repeated-outside-frame-wakeups-bypass-the-frame.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A disconnect clears Creature cocoon effects before deferred teardown can stop them (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2220"></a>

Disconnect with active cocoon effects while remaining in the Creature world. Pump the deferred teardown and
compare stop and release calls with an ordinary Leave.
See [BUG-2220](../tickets/BUG-2220-a-disconnect-clears-creature-cocoon-effects-befo.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Dropping queued mod callbacks at unload leaves owned co-op actions unreleased (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2221"></a>

Queue an F9 action with captured state, release the original row and drop the pending callback during
reload. The queue empties but the captured state stays allocated.
See [BUG-2221](../tickets/BUG-2221-dropping-queued-mod-callbacks-at-unload-leaves-o.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Same-pass Civ slot reuse cancels the leave cleanup that returns reserved gifts and clears prompts (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2222"></a>

Reserve an away gift for slot 2, then process leave and reuse of slot 2 before the lifecycle pump. The
reservation and prompt survive even though the recipient departed.
See [BUG-2222](../tickets/BUG-2222-same-pass-civ-slot-reuse-cancels-the-leave-clean.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Same-pass slot reuse can preserve a departed Creature cocoon while a new puppet is pending (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2223"></a>

Start a silent puppet rebuild while the guest is in a cocoon. Let that guest leave and replace it in the same
slot before pumping. Check the surviving active entry and the next wrap request.
See [BUG-2223](../tickets/BUG-2223-same-pass-slot-reuse-can-preserve-a-departed-cre.md) for reproduction details.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## The stage compatibility table omits active world state and voting messages (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2224"></a>

Change just the advertised npc major revision in a compatibility fixture. WSTATE is active in Cell, Space and
Civ, but only Civ detects the disagreement among these three.
See [BUG-2224](../tickets/BUG-2224-the-stage-compatibility-table-omits-active-world.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A frame-only test task blocks unrelated main-thread work in game-loop frame mode (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2225"></a>

In a queue fixture enter loop frames, queue a frame-only counter followed by a normal counter and pump
for 60 frames. Neither runs until a Present frame.
See [BUG-2225](../tickets/BUG-2225-a-frame-only-test-task-blocks-unrelated-main-thr.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Guest DNA wallets cross save slots when the next campaign has no wallet for that player (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2226"></a>

Open two different slots named planet.spo in one session. If only the first has a guest wallet, saving the
second can copy the first wallet into it.
See [BUG-2226](../tickets/BUG-2226-guest-dna-wallets-cross-save-slots-when-the-next.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## The first named store can discard progress collected before the first campaign save (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2227"></a>

Report Creature progress with a known planet before its first store opens. Save before the next report and
reload. The first binding can discard the report.
See [BUG-2227](../tickets/BUG-2227-the-first-named-store-can-discard-progress-colle.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## The protocol check cannot detect field layout changes in Cell or Civ messages (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2228"></a>

In a scratch tree, change one serialized field width in the Civ wallet sender or Cell food sender. The manifest
check reports success. The equivalent edit to a registered shared codec fails.
See [BUG-2228](../tickets/BUG-2228-the-protocol-check-cannot-detect-field-layout-ch.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## A replacement player can inherit a previous slot warning and miss the stage compatibility notice (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2229"></a>

Warn slot 1 in Space, return to Creature, replace the player occupying slot 1, then return to Space. Compare the
host callbacks and outgoing notices with a second player joining a different slot.
See [BUG-2229](../tickets/BUG-2229-a-replacement-player-can-inherit-a-previous-slot.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## An earlier world state row can replace a newer guest target after delivery reordering (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2230"></a>

Reversing two valid world state packets can temporarily roll the guest target back until the host refreshes it.
See [BUG-2230](../tickets/BUG-2230-an-earlier-world-state-row-can-replace-a-newer-g.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## The world state marker row repeats the same twelve spots and never reaches later markers (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2231"></a>

A stable table of thirteen eligible Tribe markers omits the last one on every refresh, even without packet loss.
See [BUG-2231](../tickets/BUG-2231-the-world-state-marker-row-repeats-the-same-twel.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Saving a Civ campaign outside a host session erases persisted rival nation claims (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2232"></a>

Save a Civ Rivals campaign with a guest nation. Reload solo and save in Civilization before hosting. The
next load has lost the guest claim and its owner marker.
See [BUG-2232](../tickets/BUG-2232-saving-a-civ-campaign-outside-a-host-session-era.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Creature Rivals can silently omit a live guest at the world record limits (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2233"></a>

Save Creature Rivals with the host, 31 historical guest keys and a new guest sorting last. The new guest is
lost on reload. Separately, a snapshot exceeding 256 KiB can retain only the new owner marker. Both saves
return success.
See [BUG-2233](../tickets/BUG-2233-creature-rivals-can-silently-omit-a-live-guest-at.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## An F9 fallback click follows a reassigned row during the half-second input lock wait (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2234"></a>

Click a dynamic Space row under the input lock. Replace its action on the next refresh while keeping the
same button caption. The fallback can invoke the replacement.
See [BUG-2234](../tickets/BUG-2234-an-f9-fallback-click-follows-a-reassigned-row-du.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Two queued F9 fallback clicks can execute the later button twice (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2235"></a>

With input locked, resolve two different fallback clicks before running either queued handler. Both
invoke the later button.
See [BUG-2235](../tickets/BUG-2235-two-queued-f9-fallback-clicks-can-execute-the-la.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Queued F9 typing moves to the newly focused line when edit callbacks are delayed (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2236"></a>

Type A in the first F9 edit under input lock, then B in the second before running pending callbacks. The
second line receives AB while the first stays empty.
See [BUG-2236](../tickets/BUG-2236-queued-f9-typing-moves-to-the-newly-focused-line.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## Guest pack cleanup calls the game during player event dispatch before the game phase (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2237"></a>

The NPC hook can remove a recruited pack member inside receive dispatch before lifecycle::pump_game permits game
work.
See [BUG-2237](../tickets/BUG-2237-guest-pack-cleanup-calls-the-game-during-player.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.

## At the nation record limit Civ persists an owner marker without the matching claim (2026-12-29, review/main-c4c41e0d)
<a id="issue-coop-2238"></a>

At the 32-key Civ nation limit, a new guest can receive an owner marker even though the persisted claims omit
that guest.
See [BUG-2238](../tickets/BUG-2238-at-the-nation-record-limit-civ-persists-an-owner.md) for evidence and controls.
* Fixed 2026-12-29 (fix/coop-815-integration, unreleased): see linked ticket for commits and verification.
