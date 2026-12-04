# Changelog

## [Unreleased]

## [0.7.14.1-lineages74-dev] - 2026-12-04

Woody's crash, save and Space fixes up to upstream SporeCoop 0.8.3, ported by hand. Everyone in a session needs
the same build.

- Stability: crash guards from upstream SporeCoop 0.8.2.10 for the base game: Cell shutting down, a planet or star
  without an empire in Space, Civ cities without walls, the City Planner anthem, models without a body or bounding
  box, a creature part this game does not have (a stand-in part is used), Space missions and empire growth, and the
  galaxy menu's world reset (BUG-9381).
- Saves: a save asked for right after another one is no longer reported as saved and then lost; it waits and is
  tried again (from upstream SporeCoop, BUG-9382).
- Tribe: a profile whose captain was once named without a species no longer gets stuck in the City Hall editor at
  the end of Tribe (the name field and dice come back) (from upstream SporeCoop, BUG-9382).
- Tribe: with 3 or 4 players the NPC villages could use up the planet's list of species and the host's game read
  past it (faults, a crash); the next villages now take the list's last species (from upstream SporeCoop, BUG-9382).
- Performance (Windows): far fewer memory checks a frame (a quarter or less), which made some Windows PCs stutter
  (from upstream SporeCoop 0.8.3, BUG-9383).
- Civ: a guest no longer crashes in the City Planner when a design has no preview model (from upstream SporeCoop
  0.8.3, BUG-9383).
- Space: every player gets the same planets, planet names and spice at a star nobody visited yet, also after a
  mission changed that star in one game (from upstream SporeCoop, BUG-9384).
- Civ: the host no longer crashes when a shot's shooter or target is not a real game object (from upstream
  SporeCoop, BUG-9384).
- Tribe: the end of Tribe no longer gets stuck (and then crashes) when another cinematic plays as the City Hall
  cinematic starts (from upstream SporeCoop, BUG-9384).
- Saves: a world share no longer saves while the host has the pause menu or the Save and Exit question open (a
  broken save slot), and your own save right after an automatic one is made again instead of lost (from upstream
  SporeCoop, BUG-9384).
- Loading: a world load waits while the game window is minimized or the graphics device is lost, so the terrain
  matches the host's (from upstream SporeCoop, BUG-9384).
- Creations: shared creatures with some Creepy & Cute parts are no longer refused (from upstream SporeCoop,
  BUG-9384).

## [0.7.14.1-lineages73-dev] - 2026-12-01

Spore's Settings page has the Lineages layout again and no longer breaks after Accept. Everyone in a session needs
the same build.

- Settings: Spore's Graphic Settings page has the Lineages layout again (the Interface box with the Interface Size
  slider, Frame Rate in the Screen Size box, Borderless Mode under Full Screen Mode). It was switched off in 54
  because the page broke after Accept: the quality buttons, Defaults and Full Screen Mode vanished and the
  resolution list hung open. The cause is fixed (the list kept windows of the dialog before) (BUG-9380, BUG-9211).
- Settings: the Screen Size list stays on the screen, so every resolution can be picked from any current
  resolution (BUG-9380).
- Space: the captain screen no longer crashes on a captain this game has no item list or species profile of
  (from upstream SporeCoop, BUG-0304, BUG-1278).

## [0.7.14.1-lineages72-dev] - 2026-11-24

The game plays as 70-dev and 71-dev do; the change is in the galaxy server. Everyone in a session needs the same
build.

- Online worlds (alpha): the galaxy server's update follows the game on its PC. When that game already has the new
  build, the server updates by itself before it starts. When it has not, the server asks, and no answer within 10
  seconds means no, so the host and the players can go on playing on the build they have (decision 8Z, BUG-9379).

## [0.7.14.1-lineages71-dev] - 2026-11-24

The game plays as 70-dev does; the new part is in the installer. Everyone in a session needs the same build.

- Online worlds (alpha): the installer can add the galaxy server, the program that hosts online worlds: the box
  "Also install the galaxy server", off by default. It puts the program, a start file and a read-me into
  SporebinEP1/mods/galaxy-server (decision 8Y C, BUG-9377).
- Online worlds (alpha): each time it starts, the galaxy server looks for a newer Lineages build and offers to
  update itself (yes by itself after 30 seconds; a setting makes it automatic or switches it off). The download is
  checked as the game's own updates are; the host's settings and planets are not touched (BUG-9378).

## [0.7.14.1-lineages70-dev] - 2026-11-24

The Lineages alpha (online worlds on a galaxy server) becomes the live build (owner 2026-11-24). Direct co-op, hosting
and joining as before, plays as it did, the host's pause for everybody included (BUG-9376); everything under
"Online worlds" needs a galaxy server somebody runs (docs/12-server-and-players.md) and is an alpha. The galaxy server
program is not part of this release.

- Online worlds (alpha): a galaxy server keeps shared planets that stay when their players leave. Connected, the
  galaxy menu shows the server's planets and Play joins one; a new game started while connected becomes a new planet
  (BUG-9364). Up to 16 players on a planet; when a planet's host leaves, the next player takes it over with no reload.
  The traffic with the server is encrypted, and a server can send a creation ban list (BUG-9345).
- Online worlds (alpha): parties of four with a Social Menu (F8): invite, kick, a new leader, whispers, friends, a
  chat for everyone online (/p for the party). Each party has its own difficulty, its own relations with the planet's
  species and its own progress bar (BUG-9266, BUG-9267, BUG-9277). A party that ends its stage moves on together and
  the others stay where they are, from Cell to Space (BUG-9278, BUG-9292, BUG-9368). A party can ask for a private
  planet.
- Online worlds (alpha): a planet has one world per stage. Players of its other stages show as visitors: their
  creatures, a Civ stage's buildings and vehicles, a Space ship over the planet (BUG-9287, BUG-9290, BUG-9349); a
  Social Menu setting hides them (BUG-9334). Spore's own Choose A Stage screen picks a planet's stage or starts its
  next one (BUG-9337, BUG-9336, BUG-9343, BUG-9346). Extinct species come back and nests left behind get new species
  after a while (BUG-9285, BUG-9286).
- All stages: the Party cards, the partners' tags and the knock-out box are no longer drawn over Spore's History
  screen (BUG-9365).
- Creature: a partner's Siren Song charms the host's animals (BUG-9361); each party has its own Summon Flock on an
  online planet (BUG-9362).
- Tribe: a partner's two power buttons are its own powers again; they named powers it had not earned and did nothing
  (BUG-9366).
- A crash while a partner loaded a world in which a creature carried something (BUG-9360).
- Online worlds: a planet is never stored while its host's creature is dead, so nobody arrives on the death screen
  (BUG-9359); no black screen entering a Creature stage beside a Civ stage (BUG-9367); after leaving a galaxy server a
  direct game can be hosted or joined without a restart (BUG-9369).
- Known: a partner's "Eat" hint can name the host's diet (BUG-9370); in Civ a partner's camera starts on the host's
  city (BUG-9371); more in docs/known-issues.md.

## [0.7.14.1-lineages69-dev] - 2026-11-22

- All stages: the frame rate no longer falls to 1-3 fps while partners' rings are shown (Tribe with a partner's
  villagers: 300 ms a frame); finding the camera for each ring point cost a system call each time (BUG-9333).
- Lineages Cache: the ban list also takes out six early creatures that still showed their cell picture (shared before
  BUG-9213's fix); the same players' real creatures stay.
- Lineages Cache: a test copy of the game always plays with the -noshare tag (BUG-9331); the tag is "-noshare" in any
  case, and the old "-NoShare-" still counts (BUG-9332).

## [0.7.14.1-lineages68-dev] - 2026-11-21

- All stages: a soft ring in each player's colour under every unit a partner controls (creature and pack, villagers,
  vehicles, ships). It sits in the world, hidden behind units, and under the Spore Guide and other windows (BUG-9321,
  BUG-9319, BUG-9324, BUG-9325, BUG-9327). The co-op notices stay under the Spore Guide too (BUG-9322).
- All stages: reviving a downed teammate takes 5 s (BUG-9307).
- Creature: everyone sees the same visiting spaceship (BUG-9328).
- Creature: a partner's social answers other than sing count, so the impress bar fills; the meter fills smoothly on a
  partner's screen; a creature a partner wins in a social game joins that partner's pack (BUG-9297, BUG-9305,
  BUG-9308).
- Lineages Cache: leftover test creations are moved out of every player's cache into a "banned" folder (never
  deleted) and are never shared or picked by the game again. The ban list ships with the mod (BUG-9329).
- Tribe: a partner's village gets its own animal pen and egg pen, so taming by feeding works for partners (BUG-9326).
- Tribe: the chief's powers work for partners, and each village has its own tamed-animal cap of 5 (BUG-9306).
- Tribe: a partner's own totem gets its pieces for the party's wins (BUG-9318).
- Tribe: partner orders (repair, meat, raids) run on the host; an order the host refuses says why (BUG-9303).
- Tribe: an outfit vote no longer blocks saves and purchases; a partner's births are no longer refused; the member
  list shows only your own villagers; the host's outfit changes reach the partner; a partner's villagers carry their
  player's ring (BUG-9298, BUG-9299, BUG-9300, BUG-9301, BUG-9302).
- Tribe: no names over villagers (the ring is enough) and no green food line at the top right (BUG-9314, BUG-9315).
- Tribe: after the party's village is wiped, raiders stay away for 2 minutes (BUG-9320, still being tested).
- Saves: the campaign autosave no longer pauses both games and shows the saved box (BUG-9304).
- Civ: a newcomer who takes an offline player's seat founds a nation of their own (BUG-9309).
- Civ: a partner's superweapons work without crashing the host, everyone sees their effects, a global superweapon
  spares the party's nations and costs 12,000 per party nation (BUG-9310, BUG-9312, BUG-9313, BUG-9317).
- Civ: a partner's own card unlocks no longer unlock for the host; no false shared-money spend after a partner's
  reload; your own name tags no longer show the test tag (BUG-9311, BUG-9316, BUG-9323).

## [0.7.14.1-lineages67-dev] - 2026-11-20

- A partner's name plate edge and arrow are drawn in that player's colour, so you can tell players apart at a glance
  (BUG-9282).

## [0.7.14.1-lineages66-dev] - 2026-11-19

- Creature: a player joining a game makes their first creature in the stage's start editor (145 DNA, the starter
  parts), never the Creature Creator with 2,000 DNA and every part (BUG-9263).
- Creature: after the party migrates, every player has a nest and a creature of their own in the new place; a player
  without them gets them on loading in (BUG-9259).
- When the host pauses, connected players stop too, not only see "Paused by host" (BUG-9260).
- Loading screens are centred and sharp at high resolutions such as 1440p (BUG-9261).
- A loading screen no longer stays over the creature editor for two minutes when a new player joins from inside a
  game of their own (BUG-9274).
- Creature: the portrait at the bottom right shows the creature you play now (BUG-9264).
- Party card: a player with no creature of their own shows the host's creature, which they play (BUG-9275).
- Creature: a lost social game says it lost interest and how to fill the bar, not "does not want to socialize"
  (BUG-9258).

## [0.7.14.1-lineages65-dev] - 2026-11-18

- Creature: no more pause of about a quarter second every second for a connected player. The check that shares the
  creature parts asked Windows about every part in the game twice a second (BUG-9257).
- The host can remove players: chat commands /kick, /ban, /unban and /bans. A banned player is removed again whenever
  they join (BUG-9251).
- Party cards are smaller (80% of their old size, closer to Spore's own Pack list) with the name in the card's font.
- Name plates over partners: the name and distance are centred (a hidden -NoShare- tag no longer leaves its space).
- Co-op window: the join address and both ports are hidden by default (the eye buttons show them).
- Creature: the green Pack line at the top right is off by default ([coop] pack_line=1 shows it).
- A guest that leaves a stage to load the host's world is no longer stuck behind Spore's cinematic bars (BUG-9252).
- Diagnostics: a frame profiler writes the slowest parts of each minute to the log ("prof:" lines; [diag]
  frame_prof=0 turns it off), so a stutter report says what caused it.

## [0.7.14.1-lineages64-dev] - 2026-11-17

- Creature: every player has their own pack. A partner's Summon Flock and recruits join that partner's pack (not the
  host's), show in that partner's own Pack panel, and are kept when the host saves (decision 5CD).
- Creature: a partner's pack now fights: it runs on the partner's own PC, so it follows, defends the partner and
  attacks what the partner orders the way it does in single player; the host sees it move and bite (BUG-9248).
- Creature: only one Summon Flock can be out at a time in the party; a second press is refused with a line saying whose
  flock is out, instead of doing nothing (BUG-9250).
- Creature: after a partner's Summon Flock, Summon Flock works again for everyone (the summon never ended), also after
  loading a save made meanwhile (BUG-9245).
- Creature: a partner's pack no longer keeps a creature the game recycled as another species (BUG-9247).
- Creature: the host's pack no longer stays "full" from an old summon count kept in a save (BUG-9249).
- Creature: a partner's pack never attacks the host's creature.
- Creature: new nests for partners are made on dry land; a nest already under the sea stays (BUG-9246, open).
- Tests and diagnostics: `coop.gpack` (parties, own game, summon lock), `coop.gpack baruse`, `coop.gpack summonlimit`,
  `coop.drama summon|endsummon`, tools/qa_win/pack_own_game.py.

## [0.7.14.1-lineages63-dev] - 2026-11-16

- Creature: a guest's impress meter fills with the pink bars like the host's (it stayed empty, the progress only in
  notices); the "Impressing" and "Answer it" notices are gone while the meter shows (BUG-9230).
- Creature: no false "The ... species is extinct!" for a species a player used to play: the "best friends" mark of
  old player species is cleared once nobody plays them (BUG-9244).
- No "Spore runs at N fps without its frame cap" notice when you set a frame cap yourself (for example 120 or 144 fps);
  only when there is no cap at all (BUG-9242).
- Co-op window: "Searching your network..." starts inside its row, and the status line ("Lineages is up to date") sits
  level with Check for Updates, clear of the host box, on one line (BUG-9243).
- Tests and diagnostics: `coop.social meterfill`, `coop.social cards`, `coop.npc aifreeze`, `coop.hp callers`.

## [0.7.14.1-lineages62-dev] - 2026-11-16

- Creature: a guest sees every enemy again; some of the host's own creatures
  stayed invisible on the guest when its copy of them could not be built there
  (BUG-9231).
- Creature: no guest crash when the host's world arrives while the host is in
  the creature editor (BUG-9240).
- Interface Size other than 100 %: Spore's tooltips (for example "Buy Sea
  Vehicle") stay at the pointer instead of appearing down and to the right of it
  (BUG-9241).
- Diagnostics: `coop.nest herds [species]` lists the nests with their species
  and place.

## [0.7.14.1-lineages61-dev] - 2026-11-16

- Memory: when Spore's memory runs low a box shows a live bar of how full it
  is (its green, yellow and red zones light up as it fills) with Ignore and Continue; Continue
  saves, restarts Spore and reconnects by itself (a host loads its world again
  and hosts, its partners rejoin on their own). First at 15 % left, again at
  10 % (BUG-9239).

- Interface Size other than 100 %: the health bars over creatures stay over
  their creature, and the host's "game saved" box after a world share closes
  by itself again (it stayed up and paused everyone) (BUG-9238).

- Network: about 65 % less data to each guest in play: creature updates in a
  compact form, standing creatures once a second, far ones at half rate
  (BUG-9235), and unchanged world-object lists not sent again (BUG-9237).
- Network: during a world transfer the game's own messages (damage, effects)
  wait at most about a round trip + 0.2 s behind it (BUG-9236).
- Diagnostics: the log names traffic by message type each minute, the NPC AI's
  frame time, and `coop.sample` names the modules the main thread runs in.

## [0.7.14.1-lineages60-dev] - 2026-11-15

- Creature: the host can add creatures to its pack again after a guest used
  Summon Flock (the guest's flock kept the host's pack "full") (BUG-9233), and a
  guest's flock follows the guest (BUG-9229).
- Creature: during a nest migration a partner's own nest is made at the new
  nest right away, so the partner loads the world once instead of twice
  (BUG-9234; not tested in a real migration yet, `coop.fix
  creature.nest_at_migration_target off` turns it off).

## [0.7.14.1-lineages59-dev] - 2026-11-15

Fixes from the owner's play test of 2026-11-15.

- Creature: a guest's spending in their own editor stays spent (the DNA from
  before the editor came back after the mating call's editor and cocoon, so
  parts were free) (BUG-9223).
- Cell: the knocked-out ring now empties over the time left (it stayed full to
  the last second) (BUG-9224), and the spectator camera jumps to the partner
  instead of crawling there (BUG-9225).
- Cell and Creature: when the whole party is down, everyone respawns at once
  instead of waiting out their timers (BUG-9226).
- Guests see a "Paused by host" cover while the host's game is paused
  (BUG-9227).
- Editors: the Party cards are hidden while an editor is open, so they no
  longer cover the paint page's next-page button (BUG-9228).

## [0.7.14.1-lineages58-dev] - 2026-11-15

- Party cards: the host's picture no longer stays blank when its creature came
  from Sporepedia, another player or a shared save, and in Cell the card shows
  the cell (BUG-9216).
- Creature: a player who joins while the host is dead no longer arrives dead:
  their world waits until the host respawns (2 minutes at most), and the host
  is told someone is joining (BUG-9215).
- The "-NoShare-" tag is now hidden everywhere a name shows: name tags, Party
  cards, messages (BUG-9222).

## [0.7.14.1-lineages57-dev] - 2026-11-15

- Co-op window: even spacing throughout; Stop Hosting / Leave sit bottom right,
  "Copy Host Address" is now "Copy Server IP" in the row above, and long names
  are cut short instead of running into the stage column (BUG-9221).
- A player name with "-NoShare-" added (for example "MSI-NoShare-") shares none
  of its creations and none are kept in anyone's Lineages Cache; the tag is
  hidden in the player list. Test games use it (BUG-9222).
- Co-op window: Settings is a button of the World & Session box instead of
  floating above it; the Ask for Reports button is gone (Report Issue already
  asks every player for their report) (decision 4I A, BUG-9219).
- Co-op window: blue buttons go to another page (Settings, Space / Nations >,
  < Lobby, page arrows), grey ones are small helpers (the color button, Copy
  Host Address, arrows); "colour" now reads "color" (BUG-9220).

## [0.7.14.1-lineages56-dev] - 2026-11-15

- Built on upstream SporeCoop 0.7.14.1 (was 0.7.8): its crash guards and network
  fixes, player colours (the square button next to your name), a session
  settings page, a "report a problem" round, Evolve Now and stability fixes.
  Lineages keeps its own one-page Co-op window, Party, per-player villages and
  cities, the guest pack and the first creature (decisions 4E, 4F).
- Creature: leaving the Creature stage is the host's vote and takes the whole
  party to Tribe; every other Creature editor stays personal (decision 4F A).
- Space: sharing a Space world no longer fails with "Unexpected resource in
  saved Civilization designs" (found in the merge's stage tour).
- Civilization: shared money notices ("Host earned 40 money (shared)") are
  summed into one line every 10 seconds instead of one per city payout
  (BUG-9217).
- Co-op window: your colour button no longer covers the first letter of your
  name (BUG-9218).
- Every player in a session needs this build: the network messages changed.

## [0.7.8-lineages55-dev] - 2026-11-15

- Creature: the first creature's editor no longer opens under the galaxy menu's
  intro bars, which took the clicks meant for the name field. Leaving it
  without saving brings it back once, then the world loads (BUG-9209).
- Creature: a joining player's own nest is made before their world is sent, so
  they no longer load a second time ("Bringing your nest") after spawning
  (BUG-9210).
- Settings: the Settings window keeps Spore's own layout, so opening it again
  after Accept no longer shows the Options buttons over it, and the Borderless
  button shows its state again. The Interface Size stays within what the
  screen holds (BUG-9211).
- Lineages Cache: a creature fresh from the Cell stage is no longer shared
  while it still carries its cell picture (partners saw a cell as its icon and
  Sporepedia card) (BUG-9213).
- Stability: a crash guard (stale stimulus senders, BUG-0456) and the Civ guard
  that keeps relayed shots from hurting vehicles twice (BUG-0477) were silently
  off, because two hooks claimed the same game function. Both work again
  (BUG-9214, from upstream's BUG-0623).
- Creature: guests making their first creature while the host makes a new world get the host's own start editor
  with the same parts (the host's diet mouth), not the full Creature Creator (decision 3Z B, BUG-9207).
- Interface Size: checked in every stage and the galaxy menu; editors open at 100 % (BUG-9191). A new world from the
  galaxy wizard (its stage start editor) also sends waiting guests into their editor (BUG-9207).
- Interface Size: Spore's UI grows as one picture (laid out for a smaller screen, then scaled), so HUD pieces stay
  together and on the screen edges (decision 3X A, BUG-9191).
- Creature: a guest joining a world where it has no creature of its own makes its first one (the base creature)
  before the world loads, so no old body, family or cocoon shows at the host's nest (BUG-9208).
- Creature: guests waiting while the host makes a new world get the creature editor with the base creature; its
  check stays greyed until the host's world is ready, and what they save is their creature there (BUG-9207, decision 3U).
- Creature (owner play test 2026-11-14): a guest whose old co-op creature pick came along gets its own editor in a new
  world too (BUG-9203); the Party cards no longer cover the editor's stats (BUG-9191); one cocoon, the creature shrinking
  with the spin (BUG-9194); partners' bodies have their real size, and a guest's hatchling its hatchling size at once
  (BUG-9206); a loading screen over the black after the editor (BUG-9205); every party nest is discovered on the minimap
  (BUG-9204); a stalled mating restarts sooner and more often (BUG-9175).
- Joining: a partner who joins now sees the loading screen ("Joining <host>",
  the host saving, the world arriving, loading) instead of the plain galaxy
  menu and a black screen. It and the mid-game reload screen stay up until the
  world is really shown, and lift as soon as a Space partner can play their own
  homeworld (BUG-9202).
- Space: a partner's homeworld card shows the species' picture, not a blank
  white box (BUG-9188).
- Adventures: the host's game now runs the enemies for everyone, so all
  players see the same fight. The enemies attack a partner too (BUG-9200), a
  partner's hits count on the host, and a partner's game no longer keeps
  extra enemies or ones that should be dead (BUG-9201, BUG-9114).
- Space: enemy ships are as strong as the number of players in that system
  (raids: the players online), not the reserved seats (BUG-9199).
- Space: a partner who rejoins under another name keeps their wars,
  alliances and budget, and shows as one empire, not two (BUG-9198).
- Space: partners in a system without the host see the same enemy ships and
  fights: the first player there runs them for everyone (BUG-9197).
- Party: each partner has a card in the style of the stage they play
  (Cell, Creature, Tribe, Civ, Space) with their picture, name, place, health
  and hunger (Creature) or energy (Space), stacked above the game's own cards
  at the right edge; a click on the picture opens their Sporepedia card.
- Settings: the Graphic page has an Interface box with an Interface Size
  slider (50-200 %) that scales Spore's own menus, dialogs and HUD as well as
  the mod's; Frame Rate (with up / down steps) sits in the Screen Size box and
  Borderless Mode under Full Screen Mode (ticking one unticks the other).
  The Screen Size list shows each resolution once, at its highest refresh
  rate (the frame rate cap still holds the frame rate).
- Creature: enemies leave a downed player alone and go back to their own
  business (BUG-9192).
- Creature: a player joining late starts at their own nest, and a joiner
  still making their first creature no longer puts the host's family into
  cocoons (BUG-9193); a cocoon is one shell again (BUG-9194); the one reload
  that brings a new player's nest happens behind the loading screen instead
  of the galaxy menu (BUG-9195).
- A crash in the Sporepedia (My Creations in the galaxy menu after a game) is
  fixed (BUG-9196). A Party portrait opens that creature's own card.
- UI: the Party panel replaces the CO-OP player list: each player's name, where
  they are, their creature's picture and a health bar like the game's own;
  clicking a picture opens the Sporepedia. A UI Scale setting sits under
  Borderless in Spore's Settings (BUG-9191).
- Tribe: a guest whose own village is wiped out no longer gets the game's own
  game-over screen while the party plays on; the host decides (BUG-9183).
- Tribe: a guest's villagers hunt an animal and party at their fire pit by
  right-click; the host refused both before (BUG-9185).
- Space: a player's own colonies come back after the host restarts its game:
  the host keeps them per player in a file next to its save (BUG-9189).
- Space: a player who joins while the host is already in Space launches from
  the saved Civilization victory with 3-4 founders too (BUG-9187).
- Tribe: a guest gives food to a rival village by right-clicking its hut in
  the social stance, as the host does (BUG-9186).
- Creature / Adventure: the downed screen as the owner drew it: a SPECTATING
  box with the partner's name and arrows, a GIVE UP button and the revive ring
  at the bottom of the screen (BUG-9156). The box, arrows and button use the
  Co-op window's own colours and buttons (a rounded see-through panel, a red
  Leave-style button as wide as the panel).
- Creature: a crash when a player who joined dead confirmed the death message
  is fixed (BUG-9157).
- Creature: everyone evolves on their own (no vote): after the mating call
  the creature goes into the game's own cocoon, the editor opens, and the
  others see it in the cocoon at the nest until it comes out with the new
  design (BUG-9160).
- Creature: after a mating the egg scene no longer hangs; the editor opens
  (BUG-9161).
- Creature: every player has their own DNA to spend; the progress bar stays the
  party's (BUG-9162).
- Creature: when anyone's species starts migrating, everyone is warned and gets
  their editor 10 s later, and the party migrates together (BUG-9163).
- Creature: a player who joins without a creature of their own gets their own
  editor first; what they save is their creature, with its own nest (BUG-9164).
- Creature: a guest keeps their own DNA when the host's world is loaded again
  (BUG-9165).
- Creature: a partner who evolves keeps their nest; its family takes the new
  species (no second nest, no world reload) (BUG-9151).
- Creature: a migration started by a guest's own evolution now warns everyone,
  and one migration is one round of editors (BUG-9163).
- Creature: after a migration every player moves into their own new nest: its
  world waits for its first family member and a save of its own, and the guest's
  copies of the family go to the right nest (BUG-9166, BUG-9167, BUG-9168).
- Creature: a guest's own family wears the guest's own species (the mate offer),
  and the host's family stays out of a guest's own nest (BUG-9169).
- Creature: a guest evolves the game's own way: the mate answers and walks
  in, the dance, the egg; the family waits in cocoons while the player edits
  and comes out first; the player hatches from the egg (BUG-9181).
- Creature: a partner's mating call rings no longer stay on for good; the
  old ring of player nests round the host's nest is removed once (BUG-9182).
- Creature: a player's creature has one species id on every game, the same
  after a rejoin; its family needs no conversion and "your species is
  extinct" is gone (BUG-9180, BUG-9176).
- Brighter buttons across the mod: our own gold and a real red (the game's
  were dim and grimy), lighter under the mouse (BUG-9179).
- Every arrow button (the downed screen, the Co-op window) shows a triangle
  in the middle of the button; the downed box grows with the partner's name
  (one line).
- Creature: the mate's card shows the pink mate face again: the game's player
  species is the creature the player plays, on every game (BUG-9177).
- Creature: a guest can evolve through its own mate: the click on the mate
  ends in the cocoon and its editor (the game's pairing cannot run with the
  host's copy); a player's nest whose family died gets a member back in
  seconds (BUG-9175).
- Creature: a guest's nest offers a copy of its family as mate: the mate icon
  and hearts, as on the host (BUG-9174).
- Creature: a returning player gets their old nest back when their creature
  comes back under another species id, instead of a new nest each session;
  more spots for a new nest when old ones crowd the home (BUG-9173).
- Tests: `coop.evolve mates` in Cell no longer crashes the game (BUG-9172).
- Cell: a knocked-out cell watches a partner (SPECTATING <name>, Tab for the
  next one) until it is up again (BUG-9171).
- Civ: a late joiner without a creature of their own goes into the creature
  editor first; a loading screen shows while their capital is founded
  (BUG-9170).
- Tribe: no more native game over while the party plays on: a host alone keeps
  playing while a partner's village lives; when every founder village is down
  the party wipe applies and a villager returns to each empty village
  (BUG-9147).
- Tribe: a player who joins without a creature of their own goes straight
  into the creature editor; their village is founded with their creature when
  they save it, behind a "Founding your village" loading screen (BUG-9159).
- Tribe: a step lost to a party wipe shows red on the progress bar until the
  party wins it back (BUG-9155); a wipe right after a win now refreshes every
  player's world as soon as the game has saved.
- Tribe: a crash when a totem got more pieces than its five slots is fixed
  (BUG-9158).
- Tribe: a player's last villager is knocked out even when no partner
  villager is alive, so the host's game no longer ends; nobody reviving it
  leads to the party wipe instead (BUG-9147).
- Civ: the same party rule as in Tribe. When a player is about to lose their
  last city to another nation, they keep it, and the party gives up its newest
  captured city instead (with no captured city yet, every party nation loses
  10% of its money) (BUG-9155).
- Creature / Adventure: a downed creature lies in the game's own death pose
  until it is revived, and its player watches a partner meanwhile: SPECTATING
  and their name under the revive ring, Tab or the arrow buttons to switch, a
  red edge round the screen (BUG-9156).
- Tribe: when one player's whole village is wiped out and nobody revives
  their last villager in time, the whole party pays: the newest ally becomes a
  rival again (or the newest conquest stops counting), a totem piece and a step
  of progress are lost; with no win yet, every village loses 10% of its food.
  The village is no longer captured, so it never needs rebuilding (BUG-9155).
- Tribe: a connected player's camera now starts at their own village
  (BUG-9153).
- Tribe: the party shares its food. A quarter of every delivery into a
  player's village goes to the other players' villages, split evenly, each at
  least 1 food; the gatherer keeps three quarters. Food can be given to a party
  member's village: in the social stance, with your villagers selected,
  right-click their hut (10 food, the game's gift price) (BUG-9154).
- Tribe: the Co-op window's "Village >" page is gone: a connected player plays
  their own village with the game's own controls. Their game now treats their
  village as theirs: the food counter, the villager cards, the hut's Add Baby and
  the Tribal Planner's tool racks are their village's (the host checks and
  carries out each purchase, and tells them why when it can't) (BUG-9153).
- Creature: every player who plays their own creature gets their own nest,
  about 60 m from the host's. They hatch and respawn there, it moves with the
  host's nest when the species migrates, and if it died out while they were
  away it is made again when they come back. Nobody in the party can hunt
  another player's species (BUG-9135, roadmap phase 2).
- Tribe: up to four founders. Every partner with their own creature gets
  their own village (next to their Creature nest when it is still there,
  else the nearest free level spot by any founder's village), commands only
  that village, and sees its own food. A partner who leaves and comes back
  gets the same village back (BUG-9135, roadmap phase 3).
- Civilization: up to four founder nations, one capital per Tribe founder
  (BUG-9135, roadmap phase 5; not yet tested in a live game).
- Joining late: a player who joins a Tribe game without a creature of their own
  is told why they have no village and can pick one of their own creatures in
  the Co-op window (F9); their village is then founded right away and caught
  up to the host's (hut level, villagers, tool racks). In Civilization a late
  joiner gets one capital with the host capital's buildings and turrets, and
  one without a creature of their own gets the same choice in the Co-op window
  (BUG-9135, roadmap phase 4).
- Tribe: a partner on the host's species no longer stops the village founding
  of the partners who joined after them (BUG-9138).
- Co-op window: "Player Slots" with an Apply button. More slots apply at once
  in the middle of a stage, so a friend who joins late fits right away; the
  difficulty of the extra slots applies at once too. Fewer slots still apply
  from the next stage (BUG-9135, BUG-9144).
- Co-op window: no "Send World" button any more: the world goes to every
  player by itself. During a ready vote the host's "Start Now" stays
  (BUG-9144).
- A downed player's countdown is now a ring that drains as time runs out,
  with a green fill while a partner revives: in Cell, Creature, Adventures,
  Tribe and Space (BUG-9141).
- A downed player now waits a whole minute for a partner on every stage
  (was 30 seconds) (BUG-9149).
- Loading a save with fewer player slots than the players connected no longer
  ends the session: the slots rise to fit everyone, and the chat says so
  (BUG-9143).
- Co-op window: the "Give To" button is gone (BUG-9148).
- Tribe: a connected player's right-click orders now reach their own villagers
  with the game's own controls; before, only the Co-op window's Village page
  could order them (BUG-9152).
- Tribe: a friend who joins without a creature of their own gets their village
  right away, wearing the host's creature for now; when they choose or make
  their own creature, the same villagers take it on (BUG-9150).
- Creature and Adventures: with three or four players a downed player can be
  revived by any partner. Before, only two-player games had the knockout; with
  more players a lethal hit was a plain death (BUG-9146).
- Creature editor: the depth cube can be dragged in every view. When a part
  faced the camera or the screen's edge, the cube lit up but did not move; a
  part facing the camera now moves out when you drag up (BUG-9145).

## [0.7.8-lineages54-dev] - 2026-11-12

- Creature: a connected player's sing, dance, charm and pose no longer reach
  the host as a bite. Since Lineages 51 every social move hurt the creature,
  so creatures being befriended fought back and could not be befriended
  (BUG-9136).
- Tribe: a connected player's own village is founded with their own creature.
  It could take the host's creature they had played a moment before (after a
  rejoin in another world); such a village now switches to the connected
  player's own creature by itself (BUG-9137).
- Cell: when someone else respawns, your screen no longer fades to black as
  if you respawned (their own respawn effect was copied to every screen)
  (BUG-9122).
- Creature: Ctrl+Scroll widens the field of view again (it changed the setting
  since Lineages 36 but not the picture) (BUG-9130). The notification for each
  change is gone.
- Online: the host paces what it sends by what the other player actually
  receives, instead of sending everything at once each frame. On a slow or
  choked connection far fewer packets are lost and sent again (BUG-9098).
- Diagnostics for two reports that could not be reproduced: meat that stays
  huge after a partner ate it (BUG-9125) and a heal sound that keeps going at
  a nest (BUG-9133). If you see either, type /bug in the co-op chat right away.
- Groundwork for 3-4 players with their own villages: every player now has a
  permanent ID that survives a rejoin, and saves can hold up to 8 founders
  (gameplay is still 2 founders) (BUG-9135).

## [0.7.8-lineages53-dev] - 2026-11-11

- Creature: bones the other player digs up disappear on your screen too (they
  stayed and looked diggable) (BUG-9124).

## [0.7.8-lineages52-dev] - 2026-11-11

- Tribe / Civilization: a connected player who plays their own custom creature
  gets their own village again (with their creature as chief). Since Lineages
  46 the founding refused any custom creature (BUG-9134).

## [0.7.8-lineages51-dev] - 2026-11-11

- Creature: the connected player's Strike now hurts the host's creatures in
  full: its splash on the creatures around the target was dropped, so a
  Strike that only splashed did nothing (BUG-9132).
- Creature: meteors, rain storms and the UFO visit follow the host's world: the
  host's events show on the guest, and the guest's game no longer starts its
  own (nor its own night predator) (BUG-9131).
- Creature: the connected player has a pack of their own. Their Summon Flock
  now summons a flock that follows and fights for them, and they can recruit
  allied creatures; the host's game runs that pack (BUG-9129).

## [0.7.8-lineages50-dev] - 2026-11-11

- Creature: after the host migrates to a new nest, the connected player's
  home moves there too, so they respawn at the new nest (BUG-9128).
- Progress debt is now progression, not DNA: a death owes 10% of the stage's
  progress bar so far (Creature and Cell alike), so every death adds to it.
  Spendable DNA never changes (BUG-9119).
- Creature: the heal effect no longer loops forever. The pack regen starts
  below 95% health and stops at full (BUG-9126).
- Creature: being downed is visible: a red countdown for the downed player, a
  "Revive" line and a red arrow for the partner, and a "<name> is down!"
  message for everybody (BUG-9127).
- Cell: a partner's respawn no longer blacks out your screen (BUG-9122).
- Arrows to an off-screen partner (and map marks) point at them instead of
  straight down (BUG-9121).
- Cell: the shared DNA is explained: when a partner's editor spends it, the
  others see "A partner spent N of the shared DNA" (BUG-9123).
- Cell: your own creations make up 1 in 6 of a species' spawns (was 1 in 4).
- Creature: bones a partner used also move to their used look here, where the
  save's bones have one (BUG-9124, partly).

## [0.7.8-lineages49-dev] - 2026-11-11

- Spore's Settings no longer vanishes when you open Audio Settings (or Game &
  Capture, Online, Credits). The Lineages Frame Rate Cap controls confused
  Spore's tab switching since Lineages 41 (BUG-9120).

## [0.7.8-lineages48-dev] - 2026-11-11

- The Co-op window is tidier: labels sit beside their fields, rows are evenly
  spaced, the difficulty has a proper field, ping never wraps, the lobby drops
  the extra heading and lines that did not apply, and update messages are short
  ("Lineages 48 is available") (BUG-9117).
- A downed player now has 30 seconds for a partner to come (Space: 30 instead
  of 20), and can give up by holding G for a second: the same as the timer
  running out, including its loss (BUG-9118).
- Progress debt: a downed player who is not revived (or gives up) no longer
  costs the party DNA or food. The party owes the progress instead: a deep red
  stretch at the end of the progress bar that new DNA (Creature) or food (Cell)
  refills first, keeping the bar's tick marks and shine. Nothing earned is ever
  taken away. Creature: 10% of the DNA; Cell: 10% of the editor's DNA, as food
  (BUG-9119).

## [0.7.8-lineages47-dev] - 2026-11-11

- Creature editor depth cube: it now moves a part straight in and out of the
  skin where the part sits (it followed a slanted line from the spine), and it
  zooms with Spore's arrows and balls instead of staying one fixed size
  (BUG-9116).

## [0.7.8-lineages46-dev] - 2026-11-11

- Built on SporeCoop 0.7.8: every upstream fix from 0.7.4 to 0.7.8 is in,
  including creature relations (creatures no longer stay scared of a guest),
  the guest's social game with the game's own meter and prompts (no instant
  win), the guest's roar scaring the host's creatures, host-owned bones and
  skeletons, NPC animations on the guest, sneaking, and many crash guards.
- Alpha creatures are marked as alphas for guests too (BUG-9115).
- Inside a Lineages campaign its own workload setting paces DNA and Cell food;
  upstream's per-player pace applies only outside campaigns.
- Lineages keeps its own Tribe tool sync for the founders' villages.

## [0.7.3.6-lineages45-dev] - 2026-11-10

- Cell parts are shared: a part any player picks up in the Cell stage is
  unlocked for everyone, and when you join, the parts either of you already
  had are merged. Creature parts (bones, skeletons) were already shared
  (BUG-0467).

## [0.7.3.6-lineages44-dev] - 2026-11-10

- Combat adventures together: every goal is shared (destroy, defend and the
  rest), anything one player destroys is destroyed for everyone, and the host's
  success or failure ends the mission for all. A downed captain can be revived
  by a partner within 10 seconds, or gets back up beside them; the mission fails
  only if every captain is down (BUG-9089).
- Adventure partners are real captains now, the same size as your own, instead
  of a floating name tag (BUG-9113).
- Enemies in an Adventure still move separately in each game. Host-run enemy
  movement is in this build but switched off until enemies can attack a
  partner (BUG-9114).

## [0.7.3.6-lineages43-dev] - 2026-11-10

- Player Cells: cells from your group now swim in the Cell stage as native
  creatures, about one in four spawns of a species. They come from the host's
  older cells, the cells of everyone in the lobby, and, when the host turns on
  Foreign Creations, the other cells in its Lineages Cache. Nobody's current cell is used, and
  Spore's own spread of your species is untouched. A carnivore mouth hunts and
  a herbivore mouth grazes. Species that drop cell parts keep their own look.
  The host can switch it off in the lobby (Player Cells: On/Off) (BUG-9111).
- Cell difficulty: predator groups get one extra member from three reserved
  seats on, instead of one per extra seat, and extras no longer appear
  overlapping other cells, which could fling them across the pool (BUG-9109).
- Cell food: plant food is worth 25% more while those extra predators spawn,
  so finishing the stage as an omnivore stays within reach (BUG-9110).
- Foreign Creations replaces Share Onward: you always get your partners' own
  creations, and only with Foreign Creations on also the creations they got
  from other people. Off by default; the lobby button sits where Share Onward
  was (BUG-9112).

## [0.7.3.6-lineages42-dev] - 2026-11-10

- Creature editor: select a detail or weapon and drag the new depth cube to
  push it into the body or pull it out. Limbs, hands and feet keep their
  placement, mirrored parts move together, and Undo and saving work as usual
  (BUG-9103).
- Lineages Cache: creations received from partners move to their own tab and
  no longer fill My Creations. They still appear in your worlds (BUG-9104).
- Share Onward: choose in the lobby whether hosts may pass your creations on
  to players you have not met. It is off until you turn it on (BUG-9105).
- A received creation that failed to import once is tried again a minute
  later instead of being lost (BUG-9106).
- Co-op window buttons show short tooltips in Spore's own style after a short
  rest (BUG-9107).
- Developer console: `coop.ui` commands refuse a window that does not exist
  instead of crashing the game (BUG-9108).

## [0.7.3.6-lineages41-dev] - 2026-11-09

- Return the third-person field of view to normal when you leave Creature or
  Adventure play, show a message when it changes, and only react to Ctrl+Scroll
  while Ctrl is really held (BUG-9099).
- New campaigns: each extra seat adds 60% to stage progress at 100% Difficulty
  Scaling, and the slider now also scales enemy health and damage, hunger, city
  takeover effort and Space raid size. Difficulty Scaling goes up to 400%.
  Saved campaigns keep their rules (BUG-9100).
- Give the mouse back right after an autosave instead of about 5 seconds later,
  and confirm Spore's "game saved" box sooner (BUG-9101).
- Frame Rate Cap: click the field and type to replace the value (Delete clears
  it), and Settings opens again after you change it (BUG-9102).

## [0.7.3.6-lineages40-dev] - 2026-11-09

- Use Ctrl+Scroll for third-person field of view. Scroll down to widen and up to return to the native field of view.
- Match world clicks to the widened view while preserving native zoom travel.
- Prevent repeated restoration of the same Creature mating heart effect (BUG-0177).

## [0.7.3.6-lineages39-dev] - 2026-11-09

- Restore native mating hearts and allow the selected Creature-stage mate to respond just beyond its nest radius (BUG-0177).

## [0.7.3.6-lineages38-dev] - 2026-11-09

- Add a temporary clickable Mate marker that uses Spore's mating sequence (BUG-0177).
- Let Backspace edit the frame rate cap without closing Graphic Settings.
- Give full stage names enough room in the lobby roster.
- Allow Alt+Scroll in the Creature follow camera while the simulation is paused.
- Replace the preview toggle with Check for Updates.

## [0.7.3.6-lineages37-dev] - 2026-11-09

- Keep hidden connection fields editable with Spore's native masking.
- Reapply saved borderless mode if Spore restores window borders or resizes
  the game window during startup or a graphics reset.

## [0.7.3.6-lineages36-dev] - 2026-11-09

- Add the framed Co-op server browser and connection panels, saved server
  addresses, privacy toggles, and optional session passwords.
- Add the host seat selector, a live difficulty breakdown, and explicit
  Optimal (paced) and Fast (unmanaged) transfer choices.
- Show six servers at a time with wheel scrolling and a draggable scrollbar.
  Keep successfully joined servers in most-recent-first order, mark discovered
  hosts as LAN, and use eye icons for connection field visibility.
- Draw one background per connection field and show difficulty changes
  relative to vanilla rather than the resulting totals.

- Separate the Co-op connection screen into server, address, and host sections.
  Use the native Spore logo with the Lineages wordmark over the native header.
  Give the lobby a player roster, world panel, and Ready controls during votes.
  Move Report Issue to the top and use light captions on the muted red buttons.
- Add host checkpoints after campaign milestones and a ten-minute fallback
  when no checkpoint has completed. Show a confirmation after an autosave writes.
- Retry interrupted update asset downloads, including temporary GitHub server
  errors (upstream BUG-0755). Remove Co-op settings during uninstall.
- Add a live frame rate cap of 1–360 FPS and a borderless window setting to
  Spore's Graphic Settings. Setup can set both, and its Windows executable
  can carry the release pack for a standalone offline install.

## [0.7.3.6-lineages30-dev] - 2026-11-08

- Open personal Cell edits without a Ready vote. Partners get a passive notice
  and keep playing. Shared stage transitions still use the vote.
- Keep the Cell model when sharing a rename that saved only metadata. Reject
  incomplete bundles before rebuilding a partner's cell (BUG-0455).
- Restore the Cell DNA allowance when a co-op vote delays opening the editor
  (BUG-0560). This prevents new inflated balances after a save.
- Reuse a verified, unchanged Cell world on a warm reconnect. Save changes,
  stage changes and cold reconnects still follow the normal world-share path.
- Confirm the native save dialog with Enter if its OK button is off-screen
  after a video reset (BUG-9057).
- Hold Shift and scroll in the Creature and Adventure follow cameras to
  widen the local field of view by up to 18 degrees on Steam and GOG 2024.

- Add an opt-in Paced world transfer setting for constrained UDP links.
  Keep Normal transfer as the default. Send live Cell snapshots only after
  the guest has entered the host's Cell world. Use title case on Co-op action
  buttons and widen the report button to fit its localized label.

## Earlier Lineages previews

- Lineages 28: port upstream bulk acknowledgements and conservative retries
  for world transfers to loading guests (BUG-0405); recenter the Cell camera
  after teleport/respawn (BUG-0343). Keep joined Cell partners in their world
  after an editor visit while designs update live (BUG-9096). Add large partner
  direction arrows with names and distance (BUG-9097).

- Add the native Lineages Cache category and persistent bidirectional authored
  library sharing, including host relay, background transfers and reconnect
  deduplication. Fix native feed captions, stream lifetime and provisional
  Cell-to-Creature PNG exports (BUG-9093, BUG-9094, BUG-9095).

- Adapt upstream 0.7.9 snapshot ordering and chief arrival-placement fixes
  (BUG-9090, BUG-9091). Separate shared Creature DNA spending from earned
  stage progress while retaining shared death penalties (BUG-9092).

- Share required-once Adventure conversations through a host-ordered journal,
  including parallel goals and warm reconnect catch-up (BUG-9089, partial).
  Combat objectives, partner bodies and terminal rewards remain unfinished.

- Initialize missing native city preaching capacity for remote religious
  battles without moving the host camera or spawning visual crowds (BUG-9086).

- Use Lineages for new build labels. Synchronize native religious follower
  counts and conversion meters, including reconnect (BUG-9084). Give Civilization
  economy its own message ID so it cannot intercept Tribal combat (BUG-9085).

- Let guests negotiate economic city purchases as their own founder. The host
  validates and settles payment/capture once; refused offers reset shared
  trade eligibility without charging (BUG-9082).

- Synchronize Civilization trade routes, economic purchase meters and native
  pricing credits to guests, including route removal and reconnect (BUG-9081).

- Record full guest homeworld Space training, personal orbital handoff,
  reconnect and two-founder core-ending qualification (BUG-9071). The ending
  test uses drive/travel fixture shortcuts; uninterrupted campaign play
  remains unqualified. Package the religious bonus fix in Duo 22.

- Attribute religious governor conversion bonuses to their own religious
  vehicles, excluding economic vehicles and other nations (BUG-9078).

- Add 5% city takeover effort per extra reserved founder across military,
  religious and economic routes. Keep native prices/income and combat
  bonuses, and preserve fractional conversion across saves and joining
  guests (BUG-9077).

- Apply reserved-founder combat scaling to destructible Civilization
  buildings and synchronize their partial health. Native saves retain
  unscaled maximum HP and the wound fraction (BUG-9076).

- Defer an incoming city capture and building changes while the guest's
  native city planner holds its objects, then reconcile after closing it
  (BUG-9075). Native economic and religious city transfers also pass local
  two-game ownership checks (BUG-9074).

## [0.7.3.6-duo9] - 2026-11-03

- Guards a late Tribal layout callback after the
  native species cache is cleared (BUG-9009). Its positive and negative native
  regressions passed. Conquered-village refounding remains a lab prototype.
- An active Creature recovery survives a guest leaving. A departed victim's
  pending DNA penalty stays with the host world and cannot affect a reused
  player slot as an old knockout (BUG-9010).
- Creature guests validate wildlife proxy lifetime before each movement pass,
  avoiding a freed-object crash after a long native death screen (BUG-9012).

## [0.7.3.6-duo8] - 2026-11-03

### Added
- In experimental two-village mode, the last villager has ten seconds for a
  partner's nearby member to revive it. Expiry at an intact village returns
  the member to its food mat with a provisional 10% loss of its village's food.
  Both players see the timer. The co-op checkpoint command waits for recovery.

### Fixed
- A living second founding village can keep the world running through native
  host population loss (BUG-9007). Both founding populations lost still invoke
  the native rewind.
- Wildlife sync diagnostics and proxy creation resolve cached native herds
  through the current object list before using them (BUG-9008).
## [0.7.14.1] - 2026-11-14

A crash fix on top of 0.7.14. Only the player who opens the captain screen needs it, but both players should update
so the versions match.

### Fixed
- Space: opening the captain screen (or a Galactic Adventures mission screen) no longer crashes the game when your
  empire has no captain, as after a "Name Your Captain" that could not copy your species: the screen shows your
  species instead (BUG-1111, GitHub #202).

## [0.7.14] - 2026-11-14

A bug-fix update: problems found by a review of the code and by the tests, in every stage. Among them: wild
creatures in Civilization that differed between the players' games (the host's game now runs them for everyone), the
"choose the city's specialty" question that went to the host when a guest bought a city, a guest's game that stayed
paused for the rest of the Tribe stage, tribe members held up in the air that guests saw on the ground, smoother
jumps and falls of the other player's creature on slower PCs, and more checks on data from the network.
Both players should update: the versions can still play together, but several fixes need both sides.

### Fixed
- Tribe: a guest's game no longer stays paused for the rest of the stage when the game leaves a caption's pause behind
  (seen after a village conquest's caption closed by itself): a pause that nothing holds any more is lifted after
  20 seconds; your own pause (P, the pause menu) is never touched (BUG-1101).
- Tests: the two tests that need the game to build a new animal where a removed copy was (`npc_ai_lookup`,
  `proxy_identity`) no longer pass or fail by luck; their search waits until the game has let go of the old one and
  then makes new animals at once (BUG-1099).
- Tests: a test that the lab starts on running games right after one of the fault tests (`kit_cmd_fault`,
  `kit_present_fault`, `kit_overlay_fault`) no longer fails on the faults those tests make on purpose; the games'
  fault count starts again at each such start (BUG-1097).
- Civ: while the host's game is paused, a wild creature its game turns into another creature no longer stays on the
  guests' screens where the old one stood (690 m from the host's) until the host goes on (BUG-1100).
- Tests: tribe_away_bundle no longer fails the lab's sync-check gate in its own forced host-away rounds (BUG-1102);
  puppet_walk no longer dies on a partner line without a state (BUG-1103).
- Creature, Tribe: an animal the host's creature throws into the air with a hit now flies up and comes down on the
  guest's screen with it, instead of hanging still and jumping about a metre every tenth of a second (BUG-1094).
- Tests: the campaign bot no longer stays in an empty City Hall, vehicle or spaceship editor for 30 minutes when its
  drag of the parts or its click on the name's dice was lost on a slow, loaded PC; it now waits for the game's frames
  between its clicks and drag steps, and drags the parts again, slower, while the editor stays up (BUG-1096).
- Creature: on a slower PC (about 20-25 frames per second) your game now sends your creature's position 20 times a
  second as planned (it was 10), and at once when you stop; the other player no longer sees your creature walk on
  half a metre past where you stopped and step back (BUG-1093).
- Creature: the other player's creature in the air (a jump, a fall from a slope) keeps flying on your screen when
  its news comes late, instead of stopping in mid-air and jumping a metre on (BUG-1095).
- Tests: the Tribe editor-visit test (`tribe_editor_world`) waited for a world share after the host's editor that the
  game no longer makes since 0.7.10 (the guest keeps its world); it now checks the epic is still the co-op one and
  makes the share save itself (BUG-1090).
- Creature: when the other player's creature leaves the ground (a hop, a jump), your screen shows it rising with
  them instead of stepping up to its full height in one frame (BUG-1092).
- Tribe: a wild animal walking near its nest no longer shows on a guest's screen creeping several metres
  behind where the host has it for seconds (on every guest at once); the guest's game moved the copy back in each of
  its updates while the mod put it on the host's path, and now the copy is kept there through the update (BUG-0440).
- Tribe: a guest's members that were busy when the host came back from an editor or the main menu (taking up food
  from the ground, carrying it home) start afresh at the host's next editor visit, instead of going on with food that
  was taken away in between; that could make the guest's game fault (caught faults at 0xC23469, seen at the end of
  Tribe with the host in the City Hall editor) (BUG-1084).
- Civilization, Tribe: wild animals the host's game puts away while its game is paused (it keeps them only near the
  camera) now go from the guests' screens too; before, a guest kept them standing where they were for the whole pause
  (the co-op self-check reported them 525 m apart) (BUG-1089).
- Creature: the end of the stage (the evolve button to Tribe) waits for every player's "I'm ready" again ("Alice wants
  to move on to the Tribe stage"); before, the host went on alone and the guests got a pointless "Evolve now". The
  host's evolution after a mating now opens at once with an "Evolve now" offer to the others, as planned for 0.7.11
  (it waited for the vote). A guest's own press of the stage-end button no longer takes it into a Tribe stage of its
  own: it counts as its "I'm ready" during the vote (BUG-1085).
- Tribe: while the host's game is paused (its pause menu, the Sporepedia, a tutorial box), the guests' games wait too
  with the note "Alice paused the game", and go on with the host; before, a guest's orders waited silently and its
  members stood (BUG-1086).
- Tribe: a click on another player's tribe member (or its card) now says whose member it is ("That member is Alice's:
  you lead only your own members") instead of doing nothing (BUG-1087).
- Tribe: the host's chief now stands the same way on the guest's screen when it plays the same animation: its
  posture layers and its idle run at the host's moment too, not only its main animation (before, it could stand bent
  on one screen and upright on the other, the staff at another angle) (BUG-1072).
- Tribe: while the host's game shows "Your tribal hut has been destroyed" (the players' own hut fell), the guests'
  games wait with a note, as they already did for the tribe knocked out, and go on after the host's answer and reload
  (BUG-1081).
- Tribe: when the players' own hut falls in the host's game, a guest's game no longer destroys its own copy of the
  hut and runs its own defeat (the "Your tribal hut has been destroyed" caption and a reload of its own save, again
  and again); the host's game decides the defeat. The guest's faults while a village caption played after such a
  reload are gone with it (BUG-1076).
- Cinematics stay on after the host's Tribe reload that follows the Creature -> Tribe change: before, that reload
  could leave the game's cinematics off for the rest of the game: no Tribe cinematics, and after a later load of a Civ
  save a city taken by a siege, a conversion or a purchase never changed hands; a destroyed spaceship got no death
  scene (BUG-1073).
- Developer tools: unloading or hot-reloading the co-op mod while one of its console commands still runs on another
  thread (`coop.sample`) no longer crashes the game; the unload waits for the command (BUG-1018).
- Developer tools: `mod.reload`, `mod.load`, `mod.unload` and `coop.loadworld` run outside the frame; `coop.loadworld`
  checks the game's managers and reads non-ASCII paths correctly (BUG-1035).
- SporeKit: console input and frame commands (`frame.limit`, `move`, `button`, `bg`, ...) no longer race the game's
  main thread on unguarded state (BUG-1016); settings reads take the settings file's lock, so a read during another
  instance's conversion of the file no longer returns the default (BUG-1017).
- SporeKit: the "main menu ready" event is no longer sent after the game's own start failed (BUG-1021); `ftrace` no
  longer changes its filter under the file threads that read it (BUG-1031).
- The toast notifications' queue is closed when the mod unloads, so no panel is built after it (BUG-1023);
  `coop.memcensus` starts its tracker under a lock and its free hook is idle after `track off` (BUG-1060).
- Space: a fault the game survives inside a planet generation no longer leaves the planet seeding's per-thread
  state set, which could make a star's planets differ between the games afterwards (BUG-1074).
- One fault inside a game call that the game survives no longer switches a co-op feature off for the rest of the
  session: Space diplomacy, ship hits, terraforming, a guest's mirror sounds, Civ changes, Cell and Tribe relays and
  others now work again on the next frame (BUG-1047).
- Tribe: a village that only guests raided (or befriended with gifts) now counts for the stage's goal; before, it
  fell without moving the goal bar, so the Tribe stage could not end by the guests' conquests (BUG-1068).
- Tribe: the guest's copy of a chief holds its staff like the host's chief also in a gesture that began before the
  session or that the chief restarts with the staff in its hand (it stood at another moment of the gesture, or with
  the staff in the resting grip) (BUG-1069).
- Tribe: right after a session starts, the guest's copy of a chief no longer stays in a staff gesture for several
  seconds while the host's chief stands (BUG-1071).
- Tribe: a guest that leaves a session (or whose host leaves) after the host's game over and reload no longer faults
  when its own game starts a creature attack on a village the session had removed (BUG-1078).
- Test lab: the invariant monitor no longer reads a UFO's (or vehicle's, turret's, building's) hit on a player as a
  hit by the player's own pack, which failed attacker_owner now and then (BUG-1077).
- Test lab: a second test run started on a lane that another run uses is refused instead of ending that run's games
  (a test's game seemed to vanish without a crash report) (BUG-1070).
- Tribe: the guest's copy of a chief no longer goes back into a staff gesture after changing its item while the
  host's chief stands (it kept swinging for up to half a minute) (BUG-0972).
- Tribe: the guests' copies of the tribe members play a gesture at the same moment as on the host, so a staff or a
  lean points the same way on every screen (BUG-0988).
- Tribe: a staff that a guest's copy of a member takes into its hand by itself is put back within half a second also
  on a slow PC (BUG-0993).
- Creature: a guest who joins no longer starts inside the host's creature; it stands a few metres beside it (BUG-0989).
- Civilization: a save keeps the game's own herds of wild creatures; the empty ones were left out of every Civ save
  (they look like the herds the mod makes for a partner's creature), so after each load the game made new herds in
  other places and the wild animals' homes moved (BUG-1067).
- Co-op window: a chat line or name typed while a caption or a game message box holds the input now takes its full
  length in Cyrillic, Greek or CJK letters (it stopped at half or a third), keeps an emoji whole and ignores DEL
  (BUG-1027).
- Space: the player list no longer says "other world" for a partner at another star, or for everyone while your
  ship is in the galaxy view or respawning; it means a partner in another Space save (BUG-1063).
- Problem reports: a guest asked for its report by a host with a long CJK or mixed name sees the whole name, not one
  ending in a broken character (BUG-1013).
- The last session's summary line is written and shown at the top of the next problem report also when the game
  folder has Cyrillic or CJK letters in its path (Windows) (BUG-1011).
- Update: a click on Update right after the check found the new version is no longer ignored, and Try again starts
  its progress at 0 instead of showing the last attempt's (BUG-1015). A second update that has to wait for the next
  start no longer cuts a long list of waiting files (BUG-1019).
- Notification panels and the main menu's co-op item no longer keep their windows in memory after they are gone
  (BUG-1025).
- Civilization: wild creatures are now the same in every game: the host's game runs them and the guests show them
  (where they walk, their herds, their deaths), so a guest's click on a creature means the same creature for
  everyone; before, each game ran its own herds and they drifted apart (BUG-0973).
- Civilization: when a guest buys a city, the "choose the city's specialty" question now comes up on that guest's
  screen and its answer counts in every game; before, the host was asked (and its game paused) instead (BUG-0982).
- Cell: during a level change the host keeps the world round a guest at the guest's real place (it was off by up to
  30 m, and cells round the guest vanished). The extra loss still measured after that on level downs came from the
  test (the guest stood next to the host); with the two apart a guest loses no more than the host (BUG-1064).
- Cell: a level change that came from a partner's food no longer leaves tiles of the host's world behind that nothing
  cleans up (BUG-1066).
- Joining: with "joining after the start" off, a new player whose name was already used in the session (two
  friends both called "Player") is refused now, and a player who left comes back as itself; a player with the name
  of a loading player no longer joins over the player limit (BUG-1001).
- Joining: a joining guest gets in when the host's reply is longer than one packet (long names and versions in a
  4-player session) (BUG-1005).
- Network: one oversized datagram no longer stops the other packets of that frame from being read, in the session
  and in the LAN game list (BUG-1007).
- Network hardening: more checks on data received from other machines (BUG-1012, BUG-1048).
- Tribe: a chief saved by a partner's member ("<A> saved <B>'s chief") now keeps 30 % of its health; before, it kept
  0.3 hit points and fell at the next blow (BUG-1052).
- Tribe: a host's tribe member that puts its tool down, or starves, now shows that on the guests' screens too; before,
  the guest's copy kept the old tool and its last hunger (BUG-1043).
- Creature, Tribe: an animal of the host's that is thrown aside while it walks now jumps there on the guests' screens
  at once instead of sliding back over up to 2 s (BUG-0997).
- Creature: after the host evolves its creature in place, the guest's world takes the host's new species as the
  player species also when the new species arrives a few frames late (BUG-1057).
- Creature: a guest's social game shows the game's social meter also when the first try to open it came too early
  (BUG-1058).
- Civilization: while the host is in the menu or the editor, the guest's own game keeps the host's vehicles it now
  drives on ground they can use (BUG-1056).
- Creature and all stages: a creation of another player that changes often no longer runs out of package names
  ("cannot write the package") after a few dozen versions or rejoins in one game session (BUG-0996).
- Tribe, Civilization: a guest's order on a tribe member or vehicle that had just been removed in the host's game (it
  fell, was disbanded) no longer goes to the removed object in the host's game (BUG-1053).
- Creature: a guest's social click right after a creature change no longer starts the social game with the wrong
  animal, and an animal of the guest's world is no longer lifted into the air where a removed copy of a host animal
  floated (BUG-0994, BUG-0995).
- Space: a tool gift or a spice sale that reaches a guest who just rejoined, before its own cargo hold is back, is
  now added once the hold is restored; before, it went into the host's copy of the hold and was lost in both games.
  Accepting a trade offer in those seconds asks to accept a moment later (BUG-1034).
- Space: when a session ended while the player was on an ally's mirror planet and the player then went to the menu
  and joined another session, the old partner's colonies no longer come back as a frozen ally (BUG-1036).
- Space: a mission reward tool earned while outside Space is now given back in Space also when the host has Space
  contracts switched off in the session settings (BUG-1037).
- Co-op window: "Give 10 to <player>" (Space) and "Give to <player>" are as wide as their caption; before, the
  caption wrapped onto two lines cut by the button's frame (BUG-1062).
- Cell: in 3-4 player sessions a copy of a host cell on a guest's screen that broke into invalid numbers now comes
  back in its place at once; before, it drifted away or vanished for good and could break the guest's own cell
  (BUG-1006).
- Cell: when a guest's mouth tears the last chunk off a host creature, that creature's kind now turns on the guest
  who killed it, not on the host's cell (BUG-1008).
- Space, Rivals mode: switching back to Allies while a guest is rejoining (its game still loading the host's world)
  now merges that guest's own budget; before, its budget was lost and the host's save money was added instead. A
  player new to a Rivals session now starts its own empire with 0 money, not with a copy of the host's money
  (BUG-1029).
- Space: after a Rivals period, the first sync of the shared colonies no longer takes the guest's older spice
  amounts as collected and lowers the host's colonies to them (BUG-1039).
- Shared money and food: when the host and a guest spend at the same moment and the pool runs dry, the notices no
  longer say the host earned money or food it did not earn (BUG-1009).
- After an error inside the game's drawing that the game itself recovered from, the co-op no longer stops for good
  while the game draws on (the partner stood still, chat and console went silent); the on-screen tags and partner
  arrows no longer vanish for the rest of the game after an error in them (BUG-1024).
- A console command that hit an error the game recovered from now answers with an error instead of never answering
  (BUG-0966).
- The partner arrows come back after a display reset (Alt+Enter) when the game failed to set them up once (BUG-1026).
- Crash and hang reports are written more safely: the crashed thread's registers are copied first, reports written
  in the background no longer call into the game, a crash near the end of a stack is recorded, and a very long game
  folder path no longer overruns a buffer at start (BUG-1020, BUG-1022, BUG-1028, BUG-1033).
- Tribe: a guest that joins another host, or the same host after it restarted its game, now sees the host's tribe
  move again at once; before, its game dropped every update of the new host as "old" for up to an hour (BUG-1051).
- Tribe: the host's game no longer loads its save again a few seconds after a guest joins, when an earlier session
  ended right after the host entered the Tribe stage and the host had loaded another game since (BUG-1054).
- Creature, Tribe: a fight sound or effect of a host creature no longer keeps playing on the guest's copy after a long
  session with many fights (BUG-1049).
- Cell: the mod's per-session Cell state (a meal received in the last moment of a session, the move next to the host
  after joining, the own cell's last good position and its small size after a respawn) no longer carries over into
  the next session or Cell game (BUG-1002).
- Space, Rivals mode at war with the host: the host's escort ships and system Defenders and the guest's ship now
  really damage each other (before, their shots hit nothing on either side) (BUG-1032).
- Space: a host's NPC ship that fires again after a short pause no longer shows a burst of extra shots, or no shot,
  on the guests' screens (BUG-1046).
- Space finale: "Fly to" a partner at the galactic core from the galaxy view no longer costs health with no energy
  left, and a ship disabled after the order no longer flies (BUG-1045).
- Space: a partner's terraforming no longer makes another player's game fault when that player's game never
  loaded the planets of that star (BUG-1042).
- Space, 3-4 players: "Give 10 to <player>" now gives the spice to the player the button names, and ">" picks the
  recipient in Space too (BUG-1050).
- Tribe: a tribe member the host's game holds up in the air (during raids, at any height) is up in the air on the
  guests' screens too; before, a guest showed it standing on the ground below, also whenever the guest looked
  elsewhere or the host's game ran slowly (BUG-1082).
- Tests: a tribe member swimming counts as on the ground (its height over the water's surface, not over the sea bed);
  the lab's ground check no longer fails a campaign on members crossing a lake (BUG-1088).
- Tests: tribe_hold_cut measures a cut from the start of the hold it ended (the game can begin the hold a few tenths
  after the test's hand set) and waits for the host's chief and its copy to stand in their idle before each round, so
  it no longer fails on a late hold or skips when the host's chief swings its staff itself (BUG-1105).

## [0.7.13] - 2026-11-12

A bug-fix update: the players' reports from GitHub and Discord, problems found by a review of the code, and many
more found by the tests and by looking at their screenshots, in every stage. Among them: Civilization vehicles that
got faster and faster, a crash when a guest further on in the Cell stage joined a host, a guest stuck in the
conquest caption in the Tribe stage, partner tags drawn over cutscenes, and screen tearing with Spore ModAPI.
Both players should update: the versions can still play together, but several fixes need both sides.

### Fixed
- Tribe: when the host's tribe conquers a village, the guest's game no longer stands still in the "You have destroyed
  the village" caption until the guest clicks it: it closes itself after 8 s, as the host's does (BUG-0983).
- Partner name tags and edge arrows are no longer drawn over a cutscene that holds the game, such as the
  Creature stage's intro (BUG-0985).
- Tribe: a guest now sees the host's members hold their staff or torch in the hand also when the copy is still in an
  earlier gesture (a short hold in the change of items was missed) or got the same gesture again while it played it
  (a held staff of several seconds was missed) (BUG-0992).
- Cell: a guest whose own game was at a higher level (for example food 300, level 4) no longer crashes the
  moment it joins a host at a lower level; the game drew the tiles of the new level at the old level's scale and
  overran its own buffer (BUG-0975).
- Civilization: a guest's vehicles sent to attack a wild creature no longer ignore the order when the host's
  game has that creature elsewhere (wild creatures are not shared): they attack the host's creature near there or
  drive there (BUG-0970).
- Tribe: a guest now sees a tribe member hold its torch, staff or tool in the hand whenever the host sees it: the
  copy missed holds when it was in another animation at that moment (a chief raising its torch on one game only), and
  when the member took a new item, the copy played the change with an empty hand (BUG-0968, BUG-0971).
- Tests: the unit tests' LAN discovery checks no longer fail when another test lane runs at the same time (BUG-0969).
- Galaxy menu: the Spore logo, the "Online Interactions Not Rated by the ESRB" line and the copyright line no longer
  stay over the game after joining from the menu right after it came up (BUG-0938).
- Tribe: while the host's tribe is out and the host's game shows "Alas! Your population has fallen below the
  minimum", a guest's game waits with a note until the host answers, instead of playing on against a stopped
  host (BUG-0960).
- Tribe: a member that dies leaves the roster on the right of a guest's screen too; the guest kept its card for the
  rest of the play (BUG-0961).
- Tribe: a guest's copy of a member holds its staff or instrument in the hand only when the member does on the host;
  in some gestures the copy held it for a second and a half on its own (BUG-0962).
- Network: player names, LAN game names and planet names received from other players are cleaned to one line of
  printable text (control characters and broken text removed, names cut to 24 characters) before they are shown,
  logged or written to the co-op save slot (BUG-0774).
- Network: a host answers "Games on your network" queries only from local networks and virtual LANs, and only a few
  times a second (BUG-0776).
- Network: stray packets from unknown senders no longer take the host's connection slots, so a player can always
  join or rejoin (BUG-0778).
- World transfer: a received file named like a Windows device (such as con, nul or com1) is refused instead of
  being written to that device (BUG-0785).
- SporeKit: a hot reload of a mod destroys its queued tasks outside the task lock, so a task that queues another
  one on its way out cannot freeze the game (BUG-0860).
- Network: starting a new session (host or join) from inside the handling of a message no longer has the new
  session closed right after (BUG-0861).
- Creature, Tribe and Civilization: the guest's whole-planet comparison no longer loses a list when a late piece of
  an older list arrives (BUG-0886).
- A partner's name tag and arrow stay on the partner while you turn the camera; during a fast turn they used to
  jump beside it or over empty ground (BUG-0948).
- Creature: a partner's name tag stands just over its creature's head; over a crouching creature it floated a metre
  and more above it (BUG-0929).
- Partner arrows and name tags no longer cover each other, the minimap, the bottom bar or message cards: they move
  aside, and a tag whose creature is behind the HUD is hidden (BUG-0949).
- Creature: the portrait at the bottom right of a guest's screen shows the creature the guest plays now, also after it
  changed its creature or became the host's new one; it kept the first creature (BUG-0937).
- Tribe: the music of the dance at the fire pit stops for a guest when the dance ends, also when the guest was in
  an editor at that moment; it used to play on until the guest loaded another world (BUG-0890).
- Tribe: a baby tribe member grows up on a guest's screen when it grows up in the host's game, also when the guest
  joined or came back while the baby was growing; it stayed a baby there for a while longer (BUG-0857).
- Tribe: a tribe member the host buys at the hut is the host's. Before, every member the host bought went to a guest,
  and when a guest bought one in the same moment both could end up with the guest (BUG-0824).
- Civilization: a building a guest pays for in its city planner that the host's game cannot build (for example the last
  plot was just taken by the host's own building) gives its price back to the shared money, and the guest is told why;
  before, the money was lost and the building disappeared (BUG-0807).
- Tribe: a guest's tribe members no longer look starved in the roster after a few minutes of play (red cards with an
  empty bar); they are as hungry as in the host's game (BUG-0935).
- Tribe: a tribe member thrown into the air by a hard blow is in the air on the guests' screens too; it stayed on the
  ground there (BUG-0946).
- Tribe: tribe members at rest stand, sit or crouch the same way on every player's screen; a guest's copy no longer
  goes on with a gesture the host's member has already stopped (BUG-0936).
- Tribe: when a host's tribe member swings its staff or instrument, the guest's copy swings it too instead of holding
  it upright (BUG-0914).
- Tribe: a guest that joins again during Tribe has the same ground as everybody else round the villages that appeared
  during play; it was up to 8 m higher or lower there (BUG-0947).
- Cell: a player knocked out while a level change rescales the pool stays where it lay, next to the partner who can
  revive it; it was held far out in the pool (BUG-0798).
- Cell: a knocked-out cell no longer makes poison clouds that hurt and kill creatures for its owner while it is down
  (BUG-0799).
- Cell: a partner's poison clouds no longer hurt or knock out another player's cell while friendly fire is off
  (BUG-0958).
- Cell: the host's support log no longer says a knocked-out guest's refused kill was applied (BUG-0959).
- Cell: a guest's bite that the host refused or that did not kill no longer keeps that creature from being killed by
  any guest for the next 10 seconds (BUG-0821).
- Cell: a creature a guest swallows whole is gone in the host's game too; it lived on there and could be eaten again
  (BUG-0827).
- Cell: with three or four players the guests come back after a load or a knockout on spots of their own around the
  host, not on top of each other (BUG-0792).
- Cell: renaming a cell whose model came from elsewhere (a partner's or an imported cell) no longer crashes the host;
  the new name goes out with the model, and a cell without its model is not built (BUG-0802).
- Space: a guest that had earned a badge no longer crashes while it loads the host's world when it joins again from
  the same running game. A window the game had already destroyed was left in its list of open dialogs and was used
  when the next dialog closed (BUG-0956).
- SporeKit: a crash in which the game's stack pointer had left its stack (Windows and Wine end such a game at once)
  now writes a crash report as well; before, the game vanished without one (BUG-0956).
- Civilization: when the host saves and loads its world again, every player keeps the cities it had, captured and
  bought ones too; before, all cities were dealt out anew and a city the host had bought could become the guest's
  (BUG-0950).
- Cell: a guest that plays a Cell world of its own while connected (or is still in Cell while the host is already in
  the Creature stage) gets a living pool again: new cells and food appear, kills drop loot, predators hunt. Before, its
  pool only emptied (BUG-0797).
- Cell: the host no longer sends its live cells to a guest that is not in the host's Cell world yet (the menu, the
  loading screen, the world download, a world of its own); on a slow link they slowed the world transfer (BUG-0809).
- Creature: the computer creatures' nests evolve again in a world of a guest's own while it is connected (BUG-0803).
- Creature: in a world of its own a connected guest's game shows its own creations again, not the host's creature of
  the same id at its nests (BUG-0819).
- Creature: a guest that leaves the game in the middle of a social game no longer keeps the social meter on its
  screen (BUG-0808).
- Creature: when a guest leaves in the middle of a social game, the host's creature stops that game; it went on with
  its prompts and then played the failure reaction (BUG-0831).
- Creature: DNA a guest earns while the host is away (in the menu or loading) moves the guest's evolution bar once, as
  on the host; on a slow connection it could move it twice (BUG-0829).
- Creature: a hit by a UFO, a vehicle, a city turret or a tribe hut on a player's creature is credited to the right
  attacker; the mod read a wrong object as the attacker, for the pack's defence among others (BUG-0790).
- Creature: a guest's game no longer keeps the copies of the host's nest eggs in memory after a world load or a
  change of its creature (BUG-0833).
- Space: a guest that loads one of its own Space saves while connected keeps that save's cargo hold (tools, spice,
  cargo); it was replaced by the guest's co-op hold and saved that way (BUG-0816).
- Space: a guest's own Space save keeps its own stage history (the History bar and the archetype's cards); the host's
  was written into it (BUG-0818).
- Votes no longer wait their full 60 seconds for a guest that plays another world and cannot vote (BUG-0801).
- Civilization: vehicles no longer get faster and faster during sieges ("like flash", GitHub #199). Each new "city
  under attack" alarm took the already boosted speed as the vehicle's normal speed, so the +50 % boost piled up and
  stayed for good (BUG-0771).
- Civilization: a boosted vehicle gets its normal speed back when the mod stops tracking it while it still exists,
  instead of keeping the +50 % for good (BUG-0773).
- Civilization: the "city under attack" speed boost goes only to the players' vehicles, no longer to computer
  nations' vehicles, the attacking army included (BUG-0876).
- Civilization: a guest sees a fast host vehicle right where it is, not several metres behind it (a vehicle over twice
  as fast as the guest's copy of it, for example a boosted one) (BUG-0787).
- Civilization: a city a player captures stays that player's. With fewer cities than players the second city dealt
  every city out again, and the host's capture became the guest's a moment later; a capture that waits for its
  cinematic also lost its captor (BUG-0875).
- Civilization: a captured city goes to the player whose vehicles took it, not to the player whose vehicle stood
  nearest the city (BUG-0775).
- Civilization: a guest that buys another nation's city gets it in both games; before, the money was spent and the
  city changed hands nowhere (BUG-0877).
- Civilization: a city a guest captures while the host is away (a menu, an editor, a load) is captured in the host's
  game too when the host is back, instead of showing "won" on the guest's screen only (BUG-0878).
- Tribe: a village the host's tribe conquers is conquered in the guest's game too (the hut falls, the goal is done);
  it stood whole there (BUG-0777).
- Tribe: a village a guest conquers while the host is away stays conquered when the host is back; the host's game
  stood it up again (BUG-0879).
- Creature and Tribe: a guest's game could crash, or move one of its own animals as if it were the host's, when its
  game had just removed a copy of a host animal and built a new animal in the same place in memory (the mod now
  checks every kept animal against the game's object list and its serial number; it also covers Tribe now)
  (BUG-0842).
- Tribe: a guest could move a member of another tribe as the host's member, or remove it, when the game reused the
  memory of a removed copy (for example after the host was in an editor); the crash the PandizeLive fork reported
  here (BUG-0844).
- Tribe: a guest's game no longer faults when the game frees a copy of a host's member while the host's states pause
  (for example during the host's editor): the sizes, animations, held items and effects sent for that member no longer
  reach the freed copy (BUG-0955).
- Tribe and Civilization: the attack ring, the epic animal, the babies, the host's member and vehicle tables and a
  guest's vehicle copies now check that a kept object is still the same one, not another object the game built in its
  place (BUG-0951).
- Creature: a host's hit, an animal's social prompt or animation could reach a copy of an animal the guest's game
  had just removed; the removed animal was left in other animals' memory and could crash the game seconds later
  (BUG-0805).
- Creature: a partner's effect could be played on its creature in the frame the game removed it (BUG-0795), and a
  partner's animation on its cell or its Tribe marker around a stage change (BUG-0796).
- Creature: an animal of the world could disappear when a cinematic ended, if the game had put it where a partner's
  old creature waited to be removed (BUG-0825).
- Space: after the host loaded its world again, a partner's colony shown as an allied empire could bring the old
  world's cities into the planet of the new one (BUG-0838).
- Creature: an error caught inside the game's world-relevance pass or the own creature's size update could leave
  the game's list of view points on the mod's memory or the player's species changed for the rest of the session,
  and switch some effect and animation relays off (BUG-0882).
- Saves: when the mod saved while one of the game's questions was open (the pause menu's "Do you want to save your
  game?", the captured city's specialty question in Civilization), it answered that question with Enter and then left
  the real "game saved" box open with the game paused. The mod now confirms only the "game saved" box and leaves
  questions to the player (BUG-0846).
- Saves: after the mod confirms the "game saved" box the game follows your real mouse again at once; it kept reading
  the box's OK button as the mouse position for about 5 seconds (BUG-0804).
- Saves: the "game saved" box is also confirmed when its OK button lies outside the game window (after the
  resolution was lowered); it stayed open and the host's game stood still (BUG-0806).
- Sharing the world: a save file the host's PC cannot read at that moment (a virus scanner holds it) no longer
  makes the guest load an incomplete world; the share fails and is tried again (BUG-0847).
- Sharing the world on Windows: storing the received world no longer fails with "error 5" when a scanner looks at
  the new files for a moment; the move is tried again for a second and a half (BUG-0848).
- Tribe to Civilization: the host's game no longer saves for a joining player between the City Hall and the vehicle
  editors, while the game takes the village down; the world is sent in the Civilization stage (BUG-0849).
- Galactic Adventures: the mod no longer saves the campaign or posts its quit to the main menu while an adventure is
  played (BUG-0854).
- Space: a guest whose game crashed and who joins again at once gets its own colonies back, as after a normal rejoin
  (BUG-0810).
- Space, rivals mode: a guest's own money no longer jumps back after a visit to an editor or an adventure (a contract
  reward paid on the return was lost) (BUG-0813).
- Space: the galactic core no longer waits for a partner who already went in and flew away (BUG-0820).
- Space: spice a guest collects from a shared colony while the host is in an editor or an adventure can no longer be
  collected a second time (BUG-0822).
- Space: cargo that could not be put back into a guest's hold after a rejoin is no longer lost for good; it is tried
  again at the next rejoin (BUG-0826).
- Space: spice from a gift that comes back after the host loaded another game returns to the hold right away instead
  of being kept for the other game (BUG-0828).
- Space: with three or four players, a survey contract is completed when enough ships reach the stars, even if a
  player who joined the crew later stays at home (BUG-0830).
- Space: a spice sale that arrived is paid even when the seller was in an editor or an adventure as the session ended
  (BUG-0832).
- Space: the stored spice of every shared colony is kept in step, not only of the first 48 (BUG-0834).
- Space: a guest's own colony in a shared star system no longer loses its stored spice (BUG-0840).
- Space: the effects of a player's ship (world effects) now show on the partners' screens (BUG-0895).
- Space: when the host loads another Space save, the connected guests follow it into that game instead of playing on
  in the old one (BUG-0941).
- Space: a guest that leaves and joins again keeps its own badges and captain rank (and the counters the badges
  need); before, it got the host's badges back with the host's world (BUG-0786).
- Screen tearing: SporeKit no longer undoes a frame cap that another mod or program sets for Spore (it wrote the
  game's own cap back every few frames). The game now tells you once when it runs without its frame cap, and
  `vsync=1` under `[sporekit]` in `mods\sporekit.ini` turns on vsync: Spore itself asks for none. See
  docs/INSTALL.md, "The picture tears" (BUG-0779).
- RivaTuner / MSI Afterburner: the game tells you when RivaTuner is hooked into Spore and how to keep it out if Spore
  crashes at start; crash reports name it with the same advice, and docs/INSTALL.md has a section on it (BUG-0782).
- Creature: an NPC egg that hatches or is eaten in the host's game is shown so on the guests at once, not up to a
  second later. A guest's click at an egg that had already hatched on the host hit the hatchling inside it: a small
  body lay where the egg was and the host counted it as the guest's hunt (BUG-0896).
- Uninstall: the setup's Uninstall and uninstall.bat put the game's own steam_api.dll back also when an antivirus
  removed SporeCoop's loader, stop without changing anything while an update runs or when the game's original file
  is missing, say which file they could not remove instead of "removed", delete only SporeCoop's own symbol files,
  and uninstall.bat no longer puts an old backup over a steam_api.dll that Steam or GOG restored (BUG-0851).
- Tests: the setup test that closes the window after an install no longer fails now and then (BUG-0853).
- Creature: a creature with only a base paint (no coat and no detail layer) is checked for paints the other game does
  not have, like any other creature: a Creepy & Cute base paint now shows as a similar base game paint on a game
  without that pack instead of another colour (BUG-0852).
- The mod's hang diagnostics (the stack dump made when the game stops drawing) no longer risk turning a short stall
  into a freeze for good under Wine on Linux (BUG-0880).

### Changed
- Creature: while friendly fire is off (and outside Rivals) a player walks through a partner's creature and a click
  in the combat stance goes to the animal behind it; the partner's creature no longer stops the second hunter short of
  the prey. With friendly fire on nothing changes; players' creatures can now stand inside each other (BUG-0913).
- Antivirus warnings: every SporeCoop file now carries version information (product, version, description), each
  release file and the DLLs inside the zip get a signed build provenance from GitHub Actions (`gh attestation
  verify <file> --repo WoodyWizard/SporeCoop`), docs/INSTALL.md explains the false positives and how to check a
  release, and SECURITY.md lists what each file does (BUG-0784).
- tools/laa.py (optional, for big worlds): shows, sets and restores the Large Address Aware flag of SporeApp.exe with
  a verified backup; see docs/INSTALL.md (BUG-0862).

## [0.7.12] - 2026-11-11

A feature update built from the players' suggestions: a new co-op window, session settings chosen by the host,
arrows and minimap marks to find each other, player colours, and one report for the whole session.

### Added
- A new co-op window in steps. The first time it asks for your name (the one the other players see; *Change name*
  later), then *Host a game* or *Join a game*. Host: the port and the Host button, with the addresses to give your
  friends. Join: the games found on your network, and an address field that also takes a host name
  (`sporecoop.local`; port 47810 when you type none). The lobby shows each player's colour, stage, ping and ready
  state and the host's address, and has a **Settings** page (see below) (BUG-0765).
- "Report a problem" in the game's pause menu (Esc), below "Quit Spore": it makes the same report as the co-op
  window's button (BUG-0765).
- One report for the session: the host's "Report a problem" also asks every guest for its report, and the host's
  button "Ask the players for their reports" (lobby and F9) does it any time without the host's own report. Each
  guest's co-op window opens with "The host asks for your report: Send / Don't send" and says what is sent; nothing is
  sent without that click. The reports come to the host over the session and the host gets one file to send,
  `SporeCoop-session-report-<date-time>.zip`, with `Host-<name>.zip`, `Guest-<name>.zip` and a list of who sent, who
  did not, who did not answer and whose report was refused. A report over 25 MB or one that is not a SporeCoop report
  is refused (never unpacked or opened on the host's PC); no player's address goes into the file (BUG-0767).
- Session settings: the host decides which co-op mechanics are on, on the Settings page of the co-op window (or
  `coop.settings` in the console). The settings reach every player when they join and whenever the host changes one,
  and they are kept with the host's world, so the next session in that world plays with the same choices. Most can
  only be changed before the game starts; the "live" ones also during play (F9). Guests see them but cannot change
  them. The defaults keep today's behaviour (BUG-0762, BUG-0768). The settings:
  - all stages: partner arrows, partners on the minimap and name tags over players (live), progress at the
    single-player pace, NPC animals treating partners like the host's creature, how many players a session takes
    (2 to 4) and whether new players may join after the start (live; a player who lost the connection may always
    come back);
  - Cell: regeneration near a partner ("shared healing", live), the knock-out instead of death next to a partner,
    the respawn next to the partner as a small cell, the vote before the Creature stage;
  - Creature: pack rescue, partners healing each other (live), the joint hunt bonus, the host's evolution editor
    opening at once;
  - Tribe: the pincer bonus, the chief aura, the duet, the epic creature event;
  - Civilization: roles, the joint siege bonus, the superweapon vote;
  - Space: "disabled, not destroyed", trade, co-op contracts, shared diplomacy, partners as allies, the finale
    together, the rivals mode.
- Friendly fire (a setting, off by default): players' creatures can hurt each other in the Creature stage. Cell,
  Tribe and Civilization follow later; Space keeps its rivals mode (BUG-0768).
- One creature for everyone (a setting for Cell and Creature, off by default): every guest plays the host's species
  and only the host evolves it (its editor opens at once, no vote); the guests get no editor and no creation arrows,
  and every evolution of the host changes every player's creature at once (BUG-0769).
- Find each other: every partner who is off screen gets an arrow at the edge of the screen, in the partner's colour,
  with the name and the distance (Cell and Creature: the partner's creature, Tribe: its chief, Civilization: where
  the partner plays, else its capital, Space: its ship). On screen the name tag stays. Never in the Rivals mode
  (BUG-0764).
- Partners on the minimap: in Creature and Tribe every partner shows on the game's minimap as a mark in the
  partner's colour (BUG-0764).
- Player colours: every player gets one of four distinct colours (yellow, blue, pink, green), the same in every
  game; a player can pick another free one (eight in all) with the ">" next to the own colour in the lobby (or
  `coop.find color <name>`). Name tags, arrows, minimap marks, the galaxy map's tags and the chat lines show it
  (BUG-0764).

### Changed
- The co-op window's "Stop hosting" is now "Close session" (BUG-0765).
- The `coop.ini` lines `dna_pace`, `npcs_target_partners` and `teamplay` are now only the defaults for a new world;
  a world played before keeps the host's settings for it (BUG-0762).

### Fixed
- **Tribe: seconds of stutter and a "SporeCoop caught a problem" report on a guest after the host's game over.**
  When the host's game loaded its Tribe world again (a game over, or a load) and a guest's goal card was on a
  village that the host's world no longer had, the guest's game ran into the same error every frame once the
  village was removed there: a hitch of a few seconds and a problem report, until the goal moved to another
  village. The goal card now goes with the village (BUG-0942; since 0.7.7).
- **Space: shared money stopped for a guest after the host changed its save.** A guest that had joined before the
  host loaded another save (or went on into a save with another name) got none of the host's money in Space for
  the rest of the session, and its own earnings and purchases never reached the host; only leaving and joining
  again helped. The guest now follows the host's save (BUG-0933; since 0.7.11).
- **Creature: health after a change of the creature.** Switching to another creature (your own from F9, or
  the host's in a session) kept the old health number against the new maximum (16 of 10, or 10 of 16). The
  share of health is kept now (BUG-0928).
- Tribe: the guests' tribe roster (the member portraits at the right edge) showed white squares instead of the
  portraits when the tribe was of the host's own creature, which is the usual case after Cell or Creature. The
  host's creature now reaches the other players with its picture (BUG-0921; the fix of 0.7.10 covered only a creature
  the host was not playing).
- The host saw "<player> appeared in the world" twice when a player joined, and once more each time that player
  changed its creature. It is shown once (BUG-0923).
- Creature: a guest's game no longer stutters with "SporeCoop caught an error in its own code" when its baby is born
  after the evolution with animals nearby (the mod moved animals its own game had just removed) (BUG-0931).
- Creature: the host's game could end with a runtime error (a crash on Windows) a moment after a partner's creature
  died in a fight with a pack, mostly when the prey had just been killed: the pack's animals still wanted to help
  against the partner's creature that was no longer there (BUG-0926).
- Cell: while the host's game stands still (it reads a caption, a cinematic plays, the pause menu is open) a guest
  that swims on now gets the cells of the host's world around where it is. It kept getting the cells around the
  place it was at when the host stopped, and saw open water (BUG-0927).
- A game that stops with a runtime error message box (for example "pure virtual function call") now writes the
  message's text and where it came from into its log and makes a report, as it does for a crash (BUG-0925).
- Creature: a crash risk when you attack after your target is gone. If your creature's target was a partner's
  creature (you had clicked it) or an animal that then left your game (the partner died or left, the host's game
  removed the animal), the game kept aiming at it, and the next attack key read memory that was already freed. Your
  target is now cleared when its creature goes (BUG-0918).
- Space: terraforming now reaches your partners. The atmosphere, temperature and water tools (Atmosphere Generator,
  Ice Comet and the like) change the planet in the partners' games too (their game received the change but never
  applied it), also when no partner is on that planet at the time (before, the change was lost for them and the
  planet kept different T-scores); and the terrain sculpting tools (raise, lower, flatten...) and the planet
  colouring tools change it in the partners' games, at once when they are on the same planet, else when their ship
  lands there (before, only the user saw the new terrain and colours) (BUG-0749, BUG-0883, BUG-0763, BUG-0900).
- Space: buildings bought in a colony's city planner now appear in every player's game. A guest's building is built
  in the host's game (before, it stayed in the guest's game only while the money was spent for everybody), also when
  the host's ship is on another planet or in orbit (it is built once the ship gets there), and a building the host
  or a guest buys appears in every other player's colony city too; such a building stays when a ship leaves the
  planet and lands again, and in the saves (BUG-0751, BUG-0766, BUG-0884, BUG-0901).
- Tribe: on a guest's screen the members now hold what they hold in the host's game: the chief its staff with the
  skull, the others their weapons, instruments and healer's rods. Before, the copies of the host's members often
  stood empty-handed on the guest's screen (the host's chief without its staff) (BUG-0906).
- Tribe: the chief's staff has the same size on the guest's screen as in the host's game; it was about a third bigger
  there (BUG-0912).
- Tribe: a partner's name no longer hangs over empty ground. It was drawn at the spot under the partner's mouse
  pointer, with nobody under it; the partner's name is now only over its chief and its members (and on the arrow at
  the screen edge when the chief is off screen) (BUG-0907).
- Space: sculpting the ground and colouring a planet while no partner is on it now reaches the partners too: their
  game makes the same changes when their ship lands there; before, they kept the old terrain and colours (BUG-0900).
- Space: a colony building a partner bought (built in your game by the mod) is now kept when your ship leaves the
  planet and lands again, and in your saves; before, the game rebuilt the city without it (BUG-0901).
- Space: a guest's drag in a colony's city planner that does not end on a free plot no longer builds an unpaid
  building in the host's game (BUG-0902).
- Space: terraforming a planet (atmosphere, temperature, water) while no partner is on it now changes that planet in
  the partners' games too; before, the change was lost for them and the planet kept different T-scores (BUG-0883).
- Space: the terrain sculpting tools (raise, lower, flatten...) and the planet colouring tools now change the planet in
  the games of the partners on the same planet too; before, only the user saw the new terrain and colours (BUG-0763).
- Space: a building a guest buys in a colony's city planner is now built in the host's game too (when the host's ship
  is on the same planet); before, it stayed in the guest's game only while the money was spent for everybody
  (BUG-0751).
- Space: a colony building a guest buys while the host's ship is on another planet (or in orbit) is no longer lost
  for the host's world: the host's game builds it once its ship is on that planet (BUG-0766).
- Space: a building the host buys in a colony's city planner, and one a guest buys, now appear in every other
  player's colony city too (on their planet, or when their ship gets there); before, only the buyer and the host had
  it (BUG-0884).
- Space: terraforming with a tool (Atmosphere Generator, Ice Comet and the like) now changes the planet in your
  partners' games too. Their game received the change but never applied it to the planet (BUG-0749).
- Space: an NPC empire's store now wants the same spices and pays the same prices in every player's game (each game
  made its own random store: one player sold a Red Spice for 281, the other for 4,779 to the same empire) (BUG-0747).
- Cell: a knocked-out cell no longer swallows meat (or a plant) whole that drifts into its mouth, so it does not
  respawn bigger than "small again" (BUG-0746).
- Tribe: a guest's order to gather a fruit that the host's game no longer has at that spot is no longer ignored: the
  members gather from the nearest fruit tree there (BUG-0744).

### Tests
- The two play tests that failed now and then for no fault of the mod are settled: the Creature bots now really hunt
  the same animal together (they check which creature the game targeted, walk around the partner when it stands in
  the way, and bite together), and the Cell test checks that the host's creatures hunt a guest with a controlled
  trial instead of comparing how often each player happened to be hunted (BUG-0618, BUG-0910).
- Tribe: a test of the duet (both players' members performing for one village fill its social meter faster) (BUG-0748).
- The test lab watches memory: a test script that grows past 2 GB is stopped and fails with a clear line, every
  result records the script's and the games' memory, and a test waits when its games would not fit into the free
  memory. The cause of a run that filled the PC's memory (a read of the divergence detector that never ended in a
  four-player Cell stage) is fixed (BUG-0916).
- The play bots' reach command (`coop.abilities reach`) no longer calls the game on a target that is not a live
  creature (two long tests failed on a fault it caused), `coop.npc list` checks its creatures against the game's
  list, and a new test removes the creature the avatar targets (BUG-0917).
- One report for the session: the host's "Report a problem" also asks every guest for its report, and "Ask the
  players for their reports" in the host's lobby does it any time without the host's own report. Each guest's co-op
  window opens with "The host asks for your report: Send / Don't send" and says what is sent; nothing is sent without
  that click. The reports come to the host over the session and the host gets one file to send,
  `SporeCoop-session-report-<date-time>.zip`, with `Host-<name>.zip`, `Guest-<name>.zip` and a list of who sent, who
  did not, who did not answer and whose report was refused. A report over 25 MB or one that is not a SporeCoop report
  is refused (never unpacked or opened on the host's PC); no player's address goes into the file (BUG-0767).

## [0.7.11.2] - 2026-11-10

### Fixed
- Creature, Tribe: a guest's game could crash now and then when an animal's body was removed by the guest's own game
  (its tribe killed it, a cleanup) and the host's animal then left: the mod removed that body a second time. This came
  with 0.7.11 (BUG-0850).

## [0.7.11.1] - 2026-11-08

0.7.11 was tagged but never published (its release build failed on a test script); 0.7.11.1 is 0.7.11 with that
build fixed. Everything below is new since 0.7.10.1.

### Changed
- Cell: the move to the Creature stage is a vote now. When the host clicks the check in History at the end of the
  Cell stage, everybody gets "wants to move on to the Creature stage: press I'm ready (F9)"; the stage changes when
  everybody is ready, after 60 s or with the host's "Start now". The first creature editor that follows no longer
  asks again: a player who has arrived counts as ready. A guest's own click on the check is its "I'm ready" (BUG-0315).
- Creature: the host's evolution (the mating call) no longer waits for the others: the host's editor opens at once,
  and every guest gets "Evolve now" in the co-op window for 90 s, which opens its own editor whenever it wants (also
  after the host is done). A guest that does not evolve plays on and can evolve at its nest later (BUG-0516).

### Fixed
- Creature and Tribe: a running animal of the host is no longer shown a frame behind where the host has it on a
  slower PC (BUG-0757).
- Update: a short hiccup of GitHub's download server (an answer like 504, a dropped connection, a download that
  breaks off) no longer ends the update at once. The in-game update and SporeCoopSetup.exe try again up to 3 times,
  1 and 3 seconds apart; if it still fails, the message says how many tries were made (BUG-0755).
- The co-op sync self-check no longer reports a MISMATCH (in the log and the "Report a problem" text) while the host
  sends its world to a partner (BUG-0754).
- Tribe: after the host's tribe conquered or allied a village, the host's game showed the village's caption and every
  tribe member stood still (a guest's orders did nothing) until the host clicked it away. With guests in the session
  the caption now closes by itself after 8 s, and everybody is told why the tribe waits (BUG-0531).
- Creature: an animal standing near you is no longer left half in the ground after the host's evolution editor
  (BUG-0752).
- Tribe: the marker the host's game puts at a place a creature attack comes to (and its minimap blip) is now shown to
  every player, also to one who joins later (BUG-0740).
- Space: when both players are on the same planet, the guest now sees the same time of day (sky) as the host (BUG-0712).
- Creature: the eggs your family lays in your own nest are now there for every player, not only for the host (BUG-0660).
- Tribe: food a tribe member was carrying when it died now lies on the ground for every player, instead of
  staying in the hand of that member's copy on the other players' screens (BUG-0661).
- Civilization: an old tribe village the host's vehicles raid now disappears for the other players within about a
  second instead of five (BUG-0659).
- Tribe: a player who joins (or loads the world again) while a dead member of the host's tribe still lies on the
  ground now sees that body too (BUG-0665).
- All stages: F9 pressed in another program (a browser, a chat client) no longer shows or hides the co-op window;
  the social digits and the marker that shows partners where you point read only the game window too (BUG-0713).
- Space: a host ship without a model of its own is no longer drawn on a guest's screen as a copy of the guest's own
  ship; it gets the model of a ship of its empire, or the game's raider model (BUG-0723).
- Space: the ships of the host's empire (its escorts, its colonies' defenders) show the host's own ship designs on a
  guest's screen, not the guest's creation that happens to have the same id (BUG-0724).
- Civilization: a part of a host's vehicle or building design that a guest's game lacks is shown as the most similar
  part that game has, not as one fixed part (BUG-0725); a host's building with such a part is no longer missing from
  the guest's city (BUG-0726).
- Creature: a guest playing its own creature now grows with its brain upgrades like the host's creature (BUG-0732), and
  every player sees the other players' creatures at their real size after a brain upgrade (BUG-0733).
- Creature: the host's pack (with the creatures a guest recruited) defends a guest that an animal attacks (BUG-0735).
- Creature: a guest's Summon Flock is made in the shared world next to the guest's creature (both players see it, it
  joins the party's pack); before, it was made in the guest's own game only (BUG-0736).
- Cell: a guest's bite on a creature now plays the creature's hurt animation and reaction in the host's game, as the
  host's own bite does, and a lethal bite sent by a guest who was just knocked out no longer kills (BUG-0714).
- Cell: a guest's electric part now hurts the host's creatures; before, its zaps showed only on the guest's screen and
  the creature's health came back (BUG-0715).
- Cell: a guest's poison part now makes its poison clouds in the host's game, where the host's creatures meet them;
  before, the guest's own game removed each cloud at once and the host's made none (BUG-0716).
- Cell: a game with very many cells around (over about 2000, e.g. four players at a high level) no longer crashes in
  the game's collision step: the hard limit of the game's merge buffer is guarded now, not only the co-op budgets
  (BUG-0718).
- Tribe, Creature, Civilization and Space: a partner's tribe members, the host's animals, vehicles and ships no longer
  run on the old way through a latency spike when they turn or stop meanwhile (members were shown up to 8-9 m off,
  animals jumped, a ship's copy flew 11 m past where it had stopped) (BUG-0674).
- Creature: the copy of an animal thrown by a hit flies with it over a bad network instead of standing and stepping
  after it (BUG-0675).
- Tribe: over a home connection with latency spikes, or on a busy PC, the host's tribe members are shown where the
  host has them now again, not 0.2-0.4 s behind (BUG-0651).
- Creature: the partner's creature no longer walks on past where the partner stopped during a latency spike
  (BUG-0680).
- Space: a guest now sees the ships the host's game runs (pirates, raiders, NPC empires) fire their beams and
  projectiles; before, they fought without a shot on the guest's screen and only the damage came (BUG-0677).
- Space: a guest's own cargo hold also comes back when the host restarted its game between the guest's leave and its
  join, keeps what changed in it while the guest was away, keeps the guest's own number of cargo slots, and brings back
  plant, animal and artifact cargo the host's copy did not have (BUG-0679).
- Civilization: a guest's game could stall for a moment and log over a hundred caught errors next to an old tribe
  village whose members carried food; the co-op no longer takes food from, or hands food to, the guest's own
  creatures outside the Tribe stage (BUG-0684).
- Creature: after the evolution, while the brain upgrade caption played at the nest, a partner's creature could stand
  half in the ground on another player's screen until it walked; it is put back onto the ground now (BUG-0683).
- Space: a guest's game could hit an error (caught, logged as "SporeCoop caught an error in its own code") right
  after leaving a planet for the galaxy menu; the mod no longer reads the city planner the game has just freed
  (BUG-0682).
- Space: the co-op sync self-check no longer reports a MISMATCH (in the log and the "Report a problem" text) when
  the host's ship brakes or turns while its partner watches it, as in a rescue flight: the partner's copy is compared
  with the path the host's ship flew in the last second (BUG-0547).
- Creature: when the host's planet has creatures the host made, and the guest has made other creatures with the same
  numbers, the guest's game showed its own creature for the host's nests and their cards ("The ... are your
  allies!"); it shows the host's creature now (BUG-0200).
- A guest that plays another world of the host's stage while it stays in the session no longer gets the host's
  evolution vote screen and editor, and keeps its own species relations (BUG-0702, BUG-0703).
- Civilization: an NPC nation's army attacking the same city no longer counts as a second player of a joint siege
  (BUG-0704).
- A player who joins after another left no longer inherits the departed player's Space star (Jump-to), roster and
  budget, or the values and designs the host last sent to it (BUG-0706).
- Creature: a baby animal's health bar on the guest showed the adult maximum of its species (BUG-0710).
- Space: the host's shared money no longer goes into a guest that plays a Space save of its own (BUG-0709).
- Hit impacts and other world effects of a partner are played on your own ground where the two games' grounds differ
  (BUG-0608).
- Tribe and Civilization: food or money a guest earned while the host was loading or in the menu now reaches the
  host's game when it is back; before, the two games' totals stayed apart from then on (BUG-0691).
- Tribe and Civilization: a guest's purchase right after leaving an editor is no longer undone by the host's next
  total (the purchase made and the food or money back) (BUG-0692).
- Civilization and Tribe: a guest's purchase, planner building, gift or superweapon request made while the host is
  in an editor or the menu is made when the host is back, and the guest is told that it waits; before, it was dropped
  without a word (BUG-0693).
- Space: a contract or mission reward tool that arrives while the player is in an editor or an adventure is given
  when the player is back in space; before, it was lost (BUG-0694).
- Space: a contract's time no longer runs out while the host's game is paused or outside Space (BUG-0695).
- Shared food and money: a notice now says which player's purchase or earning changed the shared total (BUG-0696).
- Space: the partner's ship shows its real health on the other screen, not always full (BUG-0697).
- Creature: a change of the species relations (a kill, an impression, an alliance) reaches the guests within about a
  third of a second instead of up to one second (BUG-0699).

## [0.7.10.1] - 2026-11-07

### Fixed
- Civilization: a guest's game could crash about ten seconds into a fight with vehicles near a city whose defence
  turrets fired back; the guest now shows the host's turret shots without a crash (BUG-0688, #198).

## [0.7.10] - 2026-11-07

### Changed
- Civilization: the host's vehicles are drawn where the game is moving them on the guest's screen, no longer a step
  behind (found with BUG-0438).

### Fixed
- Creature: the host's game could crash when the UFO visit (the abduction event) came with a ship whose model its
  game did not have, as with a Sporepedia cache of ship summaries only; seen at the end of the Creature stage. Such a
  ship is now just not drawn (BUG-0686).
- Tribe: when the host's tribe was down to its chief, a hit in a guest's own game on that chief could end the guest's
  game on its own ("Alas! Your population has fallen below the minimum ...", its OK reloads the guest's own save), and
  the guest then no longer saw the host's chief; only the host's game decides now when a member falls (BUG-0685).
- Tribe and Creature: the guest hears the footsteps of the host's epic creatures (BUG-0669).
- Civilization: the guest sees the host's own city buildings (city hall, houses, factories, entertainment) as the
  host designed them, not some creation of its own with the same number (BUG-0670).
- Civilization: the guest sees the host's vehicles as the host designed them, not as some creation of its own with the
  same number (BUG-0647).
- Tribe: the guest's village grows with the host's hut upgrades: it no longer shows "12/6" and can have as many members
  as the host's tribe (BUG-0645).
- Tribe: the member portraits on the right of the guest's screen show the host's evolved creature, no white squares
  (BUG-0643).
- Tribe: the other villages have the same colours for the guest as for the host (BUG-0644).
- Tribe: a guest's game could fault and then stop responding to the co-op for good a moment after it loaded the
  host's Tribe world again (it built one of the host's tool buildings into a tribe of the world it had just left); and
  SporeKit now keeps the mod running after such a caught error even when a menu task was waiting (BUG-0672).
- Tribe: the guest hears the music of the dance when the tribe parties at the fire pit (BUG-0646).
- Tribe: a tribe member the guest buys at its hut always reaches the host's game and belongs to the guest
  (BUG-0671).
- Tribe: the other tribes have the same chief for the guest as for the host; the guest no longer sees a second chief
  with a staff in place of a musician (BUG-0652).
- Space: a player who leaves and joins again gets its own cargo hold back (its tools and their charges, spice and
  cargo), no longer the host's (BUG-0678).
- Joining: a guest whose mouse rested on a planet of the galaxy menu while the host's world arrived no longer stays
  stuck in the menu (it faulted in every frame); a game that faults over and over now writes a report (BUG-0676).
- Creature: a guest who was still in its own Cell editor when the host entered the Creature stage no longer plays a
  creature it once chose in another world; a creature chosen in the co-op window now holds only in the world it was
  chosen (or played) in (BUG-0638).
- Creature: when the species migrates to a new nest, the guest's game migrates too, even without loading the host's
  world: the goal, the "You have claimed this nest" scene and its DNA when the guest gets there, and its respawn at
  the new nest (BUG-0640).
- Creature: a spit now stops a charge between players: your spit stops a charging creature of the host's world, and
  a creature's spit stops your charge (BUG-0641).
- Cell: a guest's kill now happens once in the host's world: biting a dying creature again no longer kills it a
  second time with a second drop of meat (BUG-0632).
- Cell: a guest can no longer eat the same plant or piece of meat twice (it came back for a moment right after it
  was eaten) (BUG-0636).
- Cell: after a level change the cells on the guest's screen no longer all vanish and get replaced; the guest keeps
  what is on its screen as the host does (BUG-0635).
- Long sessions: the game keeps a block of memory for the end of a long session. When Spore (a 32-bit game) runs
  low on memory, it gets that block back and you are told to save and restart, instead of crashing a few minutes
  later (a host crashed in Civilization after two hours of play). Spore keeps every creature, model and texture it
  loads until it is closed, and in co-op the host also loads what lives around the other players (BUG-0631).
- Creature: the other species' nests evolve in the host's game only; a guest's nests show the same species as the
  host's at the same moment, and a nest whose species the host wiped out no longer comes back as a new species on the
  guest's map (BUG-0668).
- Tribe: on a connection with latency spikes or a busy PC the player tribe's citizens no longer trail 2-3 m behind on
  the guest's screen; they are shown where the host has them now (BUG-0410).
- Tribe: a citizen the guest's own game held back no longer falls up to 8 m behind and jumps back; it is kept on its
  path (BUG-0386).

## [0.7.9] - 2026-11-07

### Changed
- Tribe and Civilization: the citizens of the player tribe and the host's vehicles trail less on the guest's screen
  (the guest shows them nearer where the host has them); they can still fall 2-3 m behind on a busy connection, work
  on that continues (BUG-0410, BUG-0438).
- A crash report (`crash-*.txt`) now says to send the one `SporeCoop-report-*.zip` from the same folder (it holds the
  report and its `.dmp`); the `.txt` and `.dmp` alone are needed only when there is no such zip.
- SporeKit keeps running the mod after an error that the game itself catches; before, such an error could stop the mod
  for the rest of the session while the game went on (found with BUG-0667).

### Fixed
- Creature: spending DNA in an editor no longer lowers the other players' evolution bar (the bar could drop to almost
  nothing after both players used their editors, or be halved); a spend now takes only the shared DNA, as in a game
  of one, and the bar keeps everything the party earned (BUG-0630).
- Creature: when the partner stops, its creature on your screen stops where the partner stopped instead of sliding
  on half a metre or more (BUG-0408).
- Creature: the partner standing on a nest mound no longer drops to the ground for a frame each time it comes into
  your view when you turn the camera (BUG-0434).
- Tribe: in the first minute after a player joins, a chief walking past (or stopping next to) another player's chief
  is no longer teleported to the other side of the village, on both screens (BUG-0610).
- Tribe and Civilization: a late network packet no longer makes the guest's tribe members or vehicles jump back to an
  older place for a moment or skips the removal of ones that are gone (BUG-0616).
- A broken position from another player's game (not a number) can no longer be written into a creature, vehicle or
  ship; such a state is dropped (BUG-0614). Messages too big to send are now written to the log instead of being
  dropped without a word (BUG-0615).
- A guard against a crash when an NPC reacted to a creature that had just been destroyed (BUG-0456) was switched off
  by mistake since 0.7.5; it works again (BUG-0623).
- Tribe and other stages: when a game was loaded within a few seconds of the galaxy menu coming up, the menu's
  intro flight could take over the host's view for good (the minimap and clicks no longer moved it); the intro is
  now stopped the moment it starts outside the menu (BUG-0626). The same intro could leave a Creature guest's view on
  the planet seen from space after its join (BUG-0607).
- Civilization: a city the host's game founds instantly (and its vehicles) now appears on the guests' screens at
  once, not several seconds later (BUG-0624).
- Cell: two cells that end up exactly on top of each other no longer shoot off at hundreds of metres per second or
  break a player's own cell for a moment (the game's collision left their push direction unset) (BUG-0307).
- Creature: when the host's game stood still (its death or upgrade caption) and then went on, a guest could lose
  almost every creature around it at once, and they stayed gone while the next caption was up (BUG-0611).
- Creature: creatures the host's game puts away while it stands still (the host's respawn at its nest) no longer
  stay on a guest's screen where they were, as creatures nobody else has (BUG-0339).
- Tribe: a guest no longer sees tribe members carrying food that the host's members already put down (BUG-0617).
- Tribe: when a member of a player's tribe dies, its body now lies on every player's screen as long as it does on the
  host's; before, it vanished at once on the guests' screens (BUG-0620).
- Creature: an animal resting at its nest no longer looks stuck inside the nest mound on a guest's screen when the
  host is somewhere else on the planet (BUG-0562).
- Civilization: after the host takes a city, its buildings stand at the same places on the guests' screens; before,
  a guest's game could tear one building down and put it up again every two seconds a few metres away (BUG-0602).
- Spice geysers are now the same size on every player's screen (a geyser the host's game made during play was ten
  times bigger there than on the guests' screens) (BUG-0485).
- Civilization: the host's vehicles no longer show up ten times too big on a guest's screen (BUG-0549).
- The game no longer risks a crash when SporeKit hooks a function while the game is already running (the first
  test input, the first cell of Cell): the hook is written only once no game thread is inside the bytes it changes
  (BUG-0403).
- Cell: a guest whose pause menu was open while the others played, and who then left and joined again, no longer
  crashes when the host's world is loaded (BUG-0308; the fix came with 0.7.3.2, now tested on this path).
- Tribe: the guest now sees and hears the blows of the host's tribe members land on their victims (the hit flashes
  and their sounds), not only the swings (BUG-0603).
- Creature and Tribe: the host's animals and tribe members no longer trail behind where the host sees them on the
  guest's screen (they were 0.2-0.3 s late, 1-2 m behind a running animal or member): the guest now shows them where
  the host has them at that moment (BUG-0425).
- Creature: a body one player eats is eaten on the other player's screen too, so the guest can eat the bodies the
  players killed and no longer finds bodies it already ate standing whole on the host's screen (BUG-0557, BUG-0383).
- Creature: the guest now sees the UFO that visits the host's world, where the host sees it (BUG-0558).
- Creature: the sea monster that takes a player in deep water rises upright out of the water on the other player's
  screen, as the taken player sees it, instead of tilted into the water; other effects in the world now show at their
  game's orientation and size too (BUG-0465).
- Creature: a rock or stick one player picks up is carried by that player's creature on the other screen too, and lies
  where it landed in both games after it is thrown or dropped (BUG-0458).
- Cell: a player's screen no longer turns to plain water for the rest of the game after a level-up (the camera
  lost its place when the cell's movement glitched for a moment); the view comes back onto your cell (BUG-0604).
- Cell: the end of the Cell stage no longer makes the co-op sync-check report the host's cell hundreds of metres
  off on every guest when nothing was wrong (BUG-0606).
- Creature: while the host lies dead in its death caption (or its game stands still for another reason), a guest that
  walks or respawns somewhere else now sees the host's animals there, instead of an empty spot until the host goes on
  (BUG-0413).
- Creature: a guest that leaves the session keeps the animals around it and plays on with them, and a guest that joins
  again while the host is in its editor no longer finds a planet without creatures (BUG-0412).
- Creature / Tribe: a fruit lying on the ground in the host's game lies at the same place on the guest's screen too,
  also when the guest's own game had rolled it elsewhere or had already lost it (BUG-0497).
- Tribe / Civ: food dropped on the ground and food carried by the host's tribe members is in the guest's game too,
  at the same place, and food a guest's member picks up is gone for the host as well (BUG-0548).
- Civ: a city's cultural targets stand where the host's stand after a guest leaves and joins again (BUG-0540).
- Space: the decorations around a planet's cities are the same in every player's game (the same cities have them, at
  the same places), instead of a different set on each screen (BUG-0541).
- Tribe: the ground round the villages is now the same for every player after the Creature -> Tribe change: the
  host's game had its plateaus up to 14 m higher or lower than the guests' (tribe members and hit flashes there stood
  off the ground on the other screens). For this the host's game loads the new Tribe world once right after the
  change (about 10 s); the guests see "the host is loading the new world once" meanwhile (BUG-0332, BUG-0608).

## [0.7.8] - 2026-11-05

### Changed
- The GOG 2016 build of Spore is no longer supported: please update the game through GOG (the current download
  is the 2024 build). SporeCoop still starts on GOG 2016, but it is not tested there and its bugs are not fixed.

### Fixed
- Creature: the guest's Raging Roar now scares the host's animals: creatures of other species around the guest
  run away in both games, as they do from the host's roar (BUG-0501).
- Co-op window: *Send my world* is greyed out while no game is loaded or nobody has joined, instead of saying
  "Sending the world to everyone..." and doing nothing; the lobby of a host alone says that you can start or load a
  game now and friends can join any time (BUG-0597).
- Co-op window: the "My creature" / "My cell" row says whose creature you play ("the host's species") and, when you
  have none of your own, that making one in an editor gives you the choice (BUG-0598).
- Co-op window: a chat line typed while the host's game was saving the world for a joining player is no longer lost
  (BUG-0551).
- The host's game no longer stays paused on the "game saved" box while the co-op window is open (BUG-0599).
- Tribe: a guest's game should no longer crash when the camera jumps (the home button) to creatures whose effect
  was broken; the broken effect is left out instead (BUG-0575, a guard: the cause is not known).
- Creature / Tribe: the game no longer crashes when a fruit falls from a plant after the other player ate a fruit
  that was on the ground since the save was loaded (BUG-0584).
- Tribe: villages founded during play now show the host's mood and food in the guest's game too, instead of the
  values of another village (BUG-0591).
- Civilization: a city the host's player captured, bought or converted now has the player's buildings in the
  guest's game too, and the other nations' moods and money are the host's (BUG-0593).
- Tribe -> Civilization: the City Hall and vehicle editors of the end of Tribe no longer say "evolved the species",
  and the co-op sync check no longer reports a mismatch while the host's game prepares the Civilization stage
  (BUG-0588).

- Creature: an animal in the air in the host's game (a flier, a jump, thrown by a hit) is in the air at the same
  height in the guest's game too, instead of walking on the ground under it (BUG-0550).
- Creature: your own creature no longer stays half in the ground after the other player comes back at your spot
  (after a return from the main menu or an editor) or bumps into it on a slope (BUG-0592, BUG-0504).
- Tribe: a guest sees the members of every village fight, gather, dance and build, instead of standing still
  (BUG-0569).
- Tribe: a guest hears the stage's hunting and fighting music of its tribe, as the host does (BUG-0568).
- Tribe: a guest hears the fight's sounds of the host's villagers: their war cries going into a fight, their sighs
  coming out of it, the sprint and the effects of their attacks (BUG-0600; the hit impacts of the attack animations
  are still open, BUG-0603).
- Tribe: in co-op new villages no longer appear as soon as the whole party has gathered the food one player's tribe
  needs alone: they come at one player's pace (BUG-0571).

## [0.7.7] - 2026-11-05

### Fixed
- Creature: on a guest with a low frame rate the animals no longer trail metres behind where they walk in the
  host's game (BUG-0590).
- Tribe: the host's game no longer faults every frame when the animals of a creature attack go for a village that
  was founded during play (BUG-0582).
- Tribe: the other villages have the same food in the guest's game as in the host's (BUG-0580).
- Tribe: a guest's game no longer faults every frame when its tribe's leader would take a weapon or instrument a
  member took in the host's game (BUG-0583).
- Creature: an animal's charge now stuns the guest's creature as it stuns the host's (the stars, the stagger), and the
  guest's charge stuns the host's animals too (BUG-0554).
- Creature: animals can no longer bite or charge a guest's creature while it is in the air (BUG-0555).
- Creature: the creatures the host calls with Summon Flock are friendly to the guest too and show their hearts on the
  guest's screen; so are the members of the host's pack (BUG-0556).
- Creature: a nest of a species you allied with shows the ally face on the guest's minimap too (BUG-0561).
- Tribe: the guest sees the red circle under the enemy its selected members attack (BUG-0570).
- Creature: on a game without a parts pack (Creepy & Cute, or any other) the other player's creatures and their
  family no longer show big blocks where the pack's parts are; each part the game lacks is shown as the most similar
  part it has (an eye stays an eye, a foot a foot, of a similar size) (BUG-0559).
- Creature: a creature that kept a paint of the Cell stage (such as the cell stripes) has the same colours on every
  player's screen instead of another shade (BUG-0559).
- Tribe: on a guest whose game runs slowly the animals no longer trail several metres behind where the host's game
  has them while they walk (BUG-0503).
- Tribe: a guest's food no longer stays at 0 for good after its tribe spent the last of it; it shows the host's food
  again, so its members can eat on their own (BUG-0572, BUG-0573).
- Tribe: the villages feel about a guest's tribe as they do in the host's game (hostile after the host's raids,
  friendly after its gifts), instead of all staying neutral (BUG-0565).
- Tribe: a guest's goal card shows the host's current goal village and the host's goal progress (BUG-0564).
- Tribe and Civilization: day and night are the host's on a guest's screen, also after the host's game over and
  reload (BUG-0579).
- Cell: the host's editor after the evolution vote shows the DNA the stage earned instead of 100, and no longer gives
  DNA again on every visit; a guest's Cell DNA counts what the host's editor spent (BUG-0560).
- A guest's game shows the stages the host's game has done (BUG-0577).
- Tribe: after the host's game over and the reload of its last save (or a rejoin) a guest's game no longer keeps the
  villages the host's world does not have: their huts, tools, food mats and map marks are gone too (BUG-0564).
- Tribe: a guest sees an enemy village's hut lose health when the host's tribe attacks it, and a hut or tool damaged
  in the guest's old world is mended to the host's (BUG-0566, BUG-0567).
- Tribe: the co-op epic creature is never one of the players' own creatures from the Creature stage (BUG-0563).
- Tribe -> Civilization: after the evolution vote at the end of Tribe the host's City Hall editor (and then the
  vehicle editor) opens at once instead of after a minute or more on a black screen (BUG-0576).
- Tribe -> Civilization: the host's game no longer freezes in the vehicle editor when a guest's tribe gathers or
  eats food meanwhile (BUG-0585).

## [0.7.6] - 2026-11-04

### Fixed
- Space: a colony a guest founds in the host's home system is kept for it too when it leaves and joins again
  (BUG-0552).
- Civilization: when a guest looks at another city than the host, the people walking there are shown in the
  guest's game; they were all put back at the host's city and the guest's city stayed empty (BUG-0553).

- Space: the game no longer crashes when an NPC empire's ship uses a creation whose model is missing from your
  Sporepedia cache; the ship is shown with a known ship model instead (BUG-0546).
- Civilization: an old tribe village the host's vehicles raided is gone on every guest's screen too (BUG-0539).
- Civilization: a religious vehicle's area of conversion ends on a guest's screen when it ends on the host's, with no
  religious shots left behind (BUG-0530).
- Tribe: the tools of every tribe (the other tribes' fire pits, racks and huts too) now stand at the same places in
  every player's game; a guest's game no longer shows tools there the host's game does not have (BUG-0523).
- Tribe: a tool a guest buys and places now appears in the host's game too, at the same spot, and the guest's
  members can take the weapon or instrument from it (BUG-0524).
- Space: on a colony planet you and your partner now see the colony's citizens standing at the same spots and at
  the same size, and its vehicles driving at the same places (BUG-0490).
- Space: the spice stored in a shared colony's cities is collected once: when one player's ship collects it (by
  arriving in the colony's system), it is gone from the colony and from the spice pickups by its cities on every
  player's planet; before, the other player could collect the same spice again (BUG-0537).
- Civilization: a city the host's vehicles hit now shows its damage on every guest's screen too, not full health
  until a building falls (BUG-0529).
- Civilization: the host's shots (religious ones too) appear on a guest's screen about 0.2 s sooner, nearly at the
  same time as on the host's; a guest's game fires exactly the shots that left on the host (BUG-0530, BUG-0538).
- Civilization: a city's defence turrets are the same in every game: a guest's game no longer builds its own, and
  a turret the host's city builds appears for the guests (BUG-0484).
- Space: a guest's save no longer keeps the partners' ships and the host's ships its game showed; after loading it
  alone they came back as extra Defenders of your own empire (BUG-0522).
- Space: a guest's own colonies are no longer lost when it leaves and joins again: the host keeps them and gives
  them back (with one city; a host that restarts its game does not keep them yet) (BUG-0195).
- Creature: in a guest's social game the creature now shows what to do (it sings, dances ... first) and only an answer
  to its prompt counts, as in the host's own game; before, any social ability at any time counted (BUG-0525).
- Creature: your partner's creature in the middle of a jump or fall no longer drops to the ground for a frame and
  back up (BUG-0532).
- Space: a tool gift or a spice sale to a partner that is still waiting for the answer when you leave the session
  no longer comes back to you while your partner keeps it too (BUG-0542).
- Space: a colony your partner founds in a star system you both own (another planet of your home system, for
  example) now appears in your game too, as a colony of your empire; it stayed a free planet there (BUG-0543).
- Space: a gift, mission, war or alliance your partner makes with an alien empire while the host is in an editor
  is no longer lost when the host comes back to Space (BUG-0544).
- Space: right after the session restarts (a rejoin, a new load) a lethal hit next to your partner disables your
  ship again instead of destroying it (BUG-0257).

## [0.7.5] - 2026-11-04

### Fixed
- A guest in a new world now plays that world's species, not its cell or creature from another game; it plays its
  own creation when it picks it in the co-op window or already played it in this world, and everybody gets a
  notice "<name> plays its own creature" (BUG-0345).
- Creature: when your partner's creature jumps or falls, it now leaves the ground on your screen too instead of
  staying on the ground (BUG-0376).
- Creature: a partner standing on a nest mound is drawn on the mound, not half sunk into it (BUG-0435).
- Cell: after a knockout and the respawn next to your partner, and after your cell is put next to the host after a
  load or an editor, your view is centred on your cell again; it stayed off to the side until you swam a while
  (BUG-0343).
- Cell: while a level-up rescales the world, your partner's cell is drawn where it is; it was drawn several
  metres off for a few seconds (BUG-0519).
- Minimizing the game or switching away from it no longer writes a "WATCHDOG" stack dump into the log as if the
  game had frozen; a real freeze is still reported (BUG-0347).
- Joining a host whose world is sent while your game is still loading no longer sends most of the world twice:
  the transfer resends almost nothing on a good connection and is about twice as fast then (BUG-0405).
- Creature: a guest's game no longer starts its own UFO visit that the host's world does not have, so no UFO
  takes the host's creatures in the guest's game only (BUG-0486).
- Tribe: a weapon rack (or any tool building) the host builds now appears in the guests' games too, a guest's
  members can take the weapon from it, and a guest sees its members hold the weapons and tools they took
  (BUG-0514).
- Tribe: a tribe member sent to take a weapon or tool from a rack no longer stands still next to the rack for
  good when its walk stops short of its place there; it takes the tool (BUG-0505).
- Tribe: the epic creature that comes to the players' village now hits as hard as the game's own epics; it
  dealt only about 8 damage, like an ordinary animal (BUG-0515).
- Tribe: when you save as a guest and later load that save alone, your tribe no longer holds copies of the
  host's members, and the host's villages your game showed are not in it (BUG-0495).
- Tribe: a guest's game no longer makes new villages of its own that the host's world does not have, and the
  members of a village the host no longer has leave the guest's game too (BUG-0483).
- Civilization: the people walking in the cities are where the host's are and have their size on a guest's
  screen, instead of walking somewhere else (BUG-0476, BUG-0475).
- Civilization: roads between cities (trade routes) that appear in the host's game appear in the guest's game too
  (BUG-0494).
- Civilization: a guest sees the host's fights: vehicles and turrets fire their shots in the guest's game too,
  and those shots do no damage of their own there (BUG-0477).
- Creature: a guest's social game now shows the game's social meter, like the host's, and a win tells the
  guest's game that the creature became a friend (BUG-0179).
- A chat line typed in the co-op window while the game's "game saved" box (or another box of the game) is up
  is no longer lost; the window's buttons work then too (BUG-0482).
- Creature: after evolving in the editor your creature is the new species at once, also when you play alone;
  the host no longer saves the game after every evolution in co-op (BUG-0517).
- Tribe and Civilization: the effects of your tribe members and vehicles (a hit, a death, ...) now show on the
  other players' screens too, as in Cell and Creature (BUG-0451).

## [0.7.4] - 2026-11-03

### Fixed
- When Spore itself fails to start (the game closes at once after the mod was installed), you now get a
  message that says what to check and a report to attach, instead of the game just closing (BUG-0521).
- Cell: when the cells grow to the next size, the other cells no longer fly around on the guest's screen for a
  few seconds; they stay where the host's game has them (BUG-0511).
- The game no longer crashes when you open Settings in the galaxy menu or a Cell editor opens (for example from a
  mate) on a PC where Spore cannot make its Documents\My Spore Creations folders, as with the Russian Steam version;
  pictures and videos then go to the Spore folder in AppData (BUG-0506).
- Creature: a guest now sees the host's animals look around, eat, answer and fight as they do on the host,
  instead of standing still or only walking (BUG-0464).
- Creature: a partner whose game froze or was minimized is no longer shown sunk into the ground; you
  are told that the partner is not responding, and when it is back (BUG-0513).
- Cell: a knocked-out cell can no longer bite, spike or kill anything while it waits to be revived
  (BUG-0509).
- Creature: the host's pack no longer turns on a partner when the host targets the partner's creature or
  fights next to it (BUG-0512).
- Creature: a guest no longer crashes when its game removes the partner's creature by itself (seen after
  a long freeze or alt-tab); the partner is shown again (BUG-0507).
- Cell and Creature: after the host's editor a guest in the same world keeps playing: it no longer drops
  to the galaxy menu and loads the whole world again; the host's new creature and (when you play the host's
  species) your own new body arrive in place. A migration to a new nest still sends the world (BUG-0508).
- Creature: a guest can befriend creatures with the mouse too: a click on the social ability's button
  of the ability bar (sing, dance, ...) next to the creature now counts, not only the keys 1-4 (BUG-0518).
- Cell and Creature: a party no longer evolves two to four times faster than a single player: every
  player's DNA (and Cell food) now counts 1/N with N players in the world, so the shared total grows at
  the single-player pace; spending is not affected. Hosts who prefer the old sum set `dna_pace=0` in
  `mods\coop.ini` [coop] (BUG-0510).
- Creature: animals are neutral, hostile or allied to a guest as they are to the host; a guest playing its own
  creature no longer sees neutral species as hostile (BUG-0462).
- Creature: a partner who sneaks is shown sneaking (see-through) on your screen too, and the host's animals
  no longer hear a sneaking guest (BUG-0463).
- Co-op window: a chat line typed while a caption is on the screen (a new part, the brain upgrade, a nest)
  is no longer lost; the line takes the typing and Enter sends it (BUG-0482).
- Creature: after a death your partner's creature appears at the nest and steps out of its egg where its
  own game has it, instead of sliding there or standing a few metres away for a moment (BUG-0499).
- Creature: animals of other species now have the same size on every player's screen; young ones are no
  longer shown at an adult's size on the guest (BUG-0461).
- Tribe: tribe members (yours, your partners' and other tribes') have the same size on every screen; the
  guest no longer sees them bigger or smaller than the host does (BUG-0475).
- Space: your partner's ship is shown at a player ship's size, not at the smaller size of an NPC ship
  (BUG-0479).
- Creature: an animal near a guest no longer stays missing on its screen (or keeps living there after
  the host killed it) when its first message was lost; the guest asks the host for it again (BUG-0487).
- Civ: a guest no longer crashes in its city planner while the host's world goes on (attacks, new
  buildings, vehicles that die): the planner's city is left as it is until the planner closes, and a
  building outside its plot can no longer be picked up (BUG-0491, BUG-0493).
- Civ: a guest no longer crashes when it clicks a city of a nation its game does not know (BUG-0492).
- Civ: a guest's saves no longer keep the host's vehicles it was showing; the save loads cleanly on its
  own (BUG-0470).
- Civ: a vehicle that is gone on the host no longer stays behind as a wreck on the guest (BUG-0478).
- Cell and Creature: the effects of your cell or creature (mating-call hearts, being hit, death, a part
  found, the brain upgrade, ...) now show on the other players' screens too, while they play in the same
  place as you. Tribe, Civilization and Space follow in their own versions (BUG-0451, BUG-0471).
- Creature: a bone or skeleton one player takes is taken for everybody: the party gets one new part, not
  two (BUG-0459).
- Creature and Tribe: fruit one player eats is gone for the other players too, and fruit that falls from
  a tree falls in every game (BUG-0472).
- Creature: a nest whose species the host's game made extinct is extinct for every player (BUG-0460).
- Tribe: the eggs at the animal nests are now in every player's game, not only in the host's (BUG-0474).
- Cell: a part one player collects is now unlocked for the whole party (the host and every guest get
  it in their cell editor, with the mating call), not only in the game of the player who touched it
  (BUG-0467).
- Creature: the parts a guest adds in its own editor of an evolution vote now cost DNA, and the DNA a
  guest spends is taken off the party's total for everybody; before, the guest had the same DNA as
  before the editor (BUG-0466).
- Creature: the host's game no longer crashes when an animal was attacking the partner's creature at the
  moment that creature disappeared (the partner died, left or came back); the animal stops its attack
  (BUG-0453).
- Creature: the host's game no longer aborts ("pure virtual function call") when animals still
  remembered a partner's creature that had just disappeared (BUG-0456).
- Cell: a guest's game no longer crashes when the host comes back from its editor with a new cell before
  the new cell has reached the guest; such cells show up as soon as it arrives (BUG-0455).
- Editor: a skin texture the graphics driver could not make no longer crashes the creature editor
  (RenderWare::Raster::Fill) (BUG-0454).

## [0.7.3.6] - 2026-11-02

### Fixed
- Civ and Space: a partner's vehicle, building or ship whose model uses parts or paints from a pack, a
  mod or another profile's Sporepedia no longer crashes the game that does not have them. Such a model
  is shown with similar base game parts, a vehicle falls back to one of the game's own designs, and a
  building whose design cannot be shown is left out (the log names each unknown part once) (BUG-0469).

## [0.7.3.5] - 2026-11-02

### Fixed
- Creature: a guest whose game lacks a parts pack (for example the Bot Parts pack) no longer crashes
  when it loads a host world whose creature uses a part of that pack: the part is shown as a similar
  base game part (the Creepy & Cute parts first), an unknown paint as a base game paint, and an id that
  cannot be replaced makes the game use its own fallback instead of baking the model. Each unknown id is
  written to the log (BUG-0452).

## [0.7.3.4] - 2026-11-02

### Added
- Problem reports: when a player marks a problem (`/bug <text>` in the co-op chat, `coop.bug`, or F9
  "Report a problem"), the game keeps a screenshot of what that player saw, overlay included (JPEG, at
  most 1280 px wide, a few hundred KB; the newest 5). The report file includes them under `shots/`
  and lists each next to its mark; every player of the session keeps its own screenshot of a mark.
  Crash and hang reports take none of their own moment (not safe there). `[report] screenshot=0` in
  `mods\coop.ini` turns them off and removes the kept ones (BUG-0442). Needs SporeKit 0.3.6.
- Creature and Cell: DNA (and the cell's food) that a partner or the pack earned now says where it came
  from in a short notice: "+9 DNA from Bob's hunt", "+7 DNA shared by Alice's pack", "+10 food (DNA)
  from Bob's meals"; the game logs write each change with its cause (BUG-0389).
- Logs: in the Tribe and Civilization stages the 10 s `trace:` line now says how long the player's own
  pointer has stood still (`ptr_still=`), so a report shows whether the partner's copy of it could have
  caught up yet (BUG-0416).

### Fixed
- Tribe: the game could fault in its physics update in every frame (seen once on a guest, GOG 2024) when
  a physics body had lost its owner, skipping the rest of the physics each frame. Such a body is now left
  out of the update (BUG-0449).
- Tribe: a guest's own tribe members (and the host's) could walk 3-9 m inside the ground, or float over it, on
  the guest's screen when the host walked them up or down a slope in the first half minute after the guest
  joined (the guest's game is still paused then) or while the guest's game was paused; they stay on the
  ground now, and new members appear on it (BUG-0444).
- Creature: after Cell -> Creature the shared creature parts were counted differently in the host's game
  and the guests': the parts a cell brings into the Creature stage (the creature versions of its Cell
  parts) counted only for the host, although every guest's editor offered them too. Every game now counts
  the parts its editor offers, so the party's set agrees after the evolution, a load, a join and a rejoin
  (BUG-0441).
- A game told to host before it reached its main menu (a console line during the start) crashed in the
  host's first time-of-day message: the time of day is now read only once the game has its space player
  data. Players hosting from the co-op window were not affected: the window first shows in the galaxy
  menu (BUG-0433).
- Creature: eggs at the nests of other species could hang in the air on the host: the game lays them
  where the layer stands and an egg that is not touched has no gravity. The host now puts an egg that
  hangs over the ground onto it (BUG-0443).
- Tests: since the busy gate (BUG-0404) an action vote's result and the world share after an evolution can
  wait for a pause or a cinematic on the host. `vote_net_4p` and `party` read the action's result the instant
  the vote ended (it ran 0.9-1.8 s later), `vote` read the guest's body at a fixed time after the evolution
  (its reload came later). The tests wait for them now; the votes and their results were right (BUG-0447).
- Tests: the lab's hitch gate failed a test on the frame that opens an editor (logged just before the
  stage change); that frame now counts as the switch, not as a stall in play (BUG-0448).
- Tests: `editor_desync` failed about every second run in the Cell part after the host's evolution:
  the guest's mating call was pressed while the guest was still reloading the host's world or its
  cell was hatching (the game takes no click then). The test now waits like a player; not a bug of
  the mod (BUG-0411).
- Tests: `puppet_fight` counted steps of the other player's creature that the observer could not see: out of
  the view the game puts a creature on the plain terrain instead of on a nest mound, 1 m lower. Only steps on
  the observer's screen count now; it was not an ability (BUG-0414).
- Creature: an evolution vote that ended while the host's game played a cinematic (the evolution's own
  fade-in right after the last editor, a caption) left the host in an editor without its buttons. The
  vote's editor now waits until the cinematic is over and the game is not paused (the pause menu, the
  Sporepedia, My Collections); a guest's own editor after a vote waits through a pause instead of being
  dropped, and an action vote's result waits the same way (BUG-0404).
- SporeKit: a hook made while the game runs could let a game thread call address 0 (a handled
  fault, once followed by a frozen game): the hook's original function is now set before the hook is
  switched on. Seen in test games when the first simulated input was sent (BUG-0398).
- Creature: the creature parts a player finds (in a skeleton, from a creature, as a reward) are now the
  whole party's, like DNA: a part the host finds is in every guest's editor too, a part a guest finds
  is unlocked for the host and the others ("Bob found a new creature part"), and a guest keeps them
  after a rejoin. Before, each player's game kept its own, and a guest lost its finds at the next
  world load (BUG-0401). Both players need this version.
- Tests: the `team` test could leave the guest's creature 0.94 m under the ground (its move next to
  the host cut through the planet's curve); the test command now puts it onto the ground (BUG-0400).
- Tribe: right after joining, some of the host's animals could stand up to 1.7 m inside the ground on the
  other players' screens for up to half a minute; they are always shown on the ground now (BUG-0399).
- Creature: the host's animals walking downhill no longer keep hopping on the other players' screens
  (a short fall every few seconds) (BUG-0406).
- Creature and Tribe: animals of the host now walk and run on the other players' screens with their
  walk animation, on the host's path: in the Creature stage a moving animal slid over the ground in
  its standing pose, in the Tribe stage animals moved in small steps and jumps (BUG-0361).
- Creature: the other player's creature and the host's animals no longer stand still and then jump
  ahead when they move without walking themselves (carried by an animation): they move along with
  them (BUG-0394).

- Creature: the eggs at other species' nests are the same on every game: a guest now sees the eggs the
  host's nests lay (where the host has them, on the ground), and an egg eaten by either player is gone
  for both. Before, a guest saw none of them (BUG-0384).
- Tribe: the NPC tribes that form during play (the "a new tribe has appeared" event) were there only for
  the host: guests never saw them or their members. A guest now gets each of them where the host has it,
  of the same species, with its members (BUG-0381).
- Tests: the `creature` test's guest hit could land on a member of the host's family or pack, a hit the
  host drops on purpose since BUG-0374 ("hits applied 0 -> 0"); it now hits an NPC outside both (BUG-0390).
- Tests: play_tribe compared the chiefs' line of both games with the host's own counters in it (BUG-0397 still open: other play_tribe checks).
- Creature: a creature of a partner's earlier creature (before its editor) could be missing on the
  guest until the next world share: the host could not send its species any more (BUG-0370).
- Tests: npc_far / npc_pooled walked the host into the sea, where the game's deep water cinematic held
  it in the air (sync-check "p0 10.7" in every run); they now walk on land and check where the guest
  draws the host (BUG-0377).
- Setup: a Spore folder without Galactic Adventures (Steam's base game: `SporeBin`, no
  `SporebinEP1`) now says "Galactic Adventures is not installed" with what to install, instead of
  "choose the SPORE folder"; choosing `SporeBin` or `SporebinEP1` takes the folder above it, and the
  setup also looks in Steam's other library folders (BUG-0391).
- Setup: on Steam, Galactic Adventures (app 24720) has its own folder `steamapps\common\Spore 24720`
  next to base Spore's `steamapps\common\Spore`; the setup now finds it first, and when base Spore
  (or its `SporeBin`) is chosen it says "Galactic Adventures is installed in ...\Spore 24720: using
  that folder" and installs there, instead of saying Galactic Adventures is not installed (BUG-0391).
- Setup and in-game update: when GitHub's API refuses (403 / 429: its hourly limit per IP address,
  hit on VPNs and shared networks) the newest release now comes from the release page, checked
  against `SHA256SUMS.txt` as before; the setup could not install at all. If GitHub does not answer,
  the setup says how to install with the release zip and `install.bat` (BUG-0392).
- Space: in the galactic core's system each player saw the partner's ship 20-30 m above where it
  really was; partners' ships and the host's ships seen on a guest are now drawn exactly where the
  mod puts them (BUG-0378; BUG-0190 still open: NPC ships in the core not measured yet).
- Support sync-check: it no longer reports a difference for a fast Space ship that is only a moment
  behind (the allowed distance grows with the ship's speed), nor for players in the galaxy view,
  where nobody's ship is shown (BUG-0378).
- Civilization: a guest that missed several new cities of other nations (joining, or cities founded
  at once) now gets all of them and their vehicles within seconds; it used to get one city per
  15 s, and those nations' vehicles were missing meanwhile (BUG-0380).
- Civilization: the support sync-check no longer reports a partner's moving pointer as a desync
  (BUG-0380).
- Space: when the host's world cannot go out yet because its ship is on a planet (the Space stage
  saves only off a planet, as right after Civilization), every player is now told that the world
  follows when the host's ship leaves the planet (BUG-0382).
- Cell: a knocked-out cell no longer eats the food that floats into it, so it no longer comes back
  from its respawn bigger than "small again" and the shared food no longer grows while it is out
  (BUG-0364).
- Support: the sync self-check no longer reports a Cell food total that reached a guest a moment
  late, nor the cells at the edge of the 900 a guest is sent in a crowded pool; tests that remove a
  guest's cells on purpose mark it for the lab (BUG-0379).
- Tribe: on a guest's screen, tribe members (the host's and the guest's own) no longer stop and go,
  or jump ahead, when they start or end a walk: they walk smoothly on the host's path, also on a
  network with jitter (BUG-0365). Plays together with 0.7.x; the guest needs this version, and the
  host too for the smoothing over a network with jitter.
- Creature: each player now sees the partner's real health on the partner's creature (it always
  looked full, hits on the partner did not show) and its real max health (BUG-0373).
- Creature: the host's pack and family no longer attack and kill a partner (a partner's hit on a
  pack member made it fight the partner for good); a partner's hits no longer hurt them (BUG-0374).
- Creature: a player who plays its own creature in the host's world now gets the extra health of
  every brain upgrade (it stayed at the first level's health, 14 against the host's 44) (BUG-0375).
- Creature: a guest's own creature editor (after the host's evolution vote) offered every part, also
  the ones the species has not collected yet; it now locks them as the host's editor does (BUG-0368).
- Creature: a guest whose game lacks the Creepy & Cute pack saw the host's creature without the
  layers painted with the pack's paints (black or in other colours); they are now shown as similar
  base game paints in the host's colours (BUG-0369).
- Tools: crash_triage.py named the co-op version of an earlier session (from the crash file's
  summary) instead of the one that crashed (BUG-0372).
- Creature: the partner's creature no longer keeps "jumping" while it walks downhill: the game took
  it for falling for a moment again and again and played its fall animation (BUG-0366).
- Creature: the partner's creature is no longer drawn under the ground: it is now always put on
  your own game's ground when the partner walks or stands on the ground (BUG-0367).

## [0.7.3.3] - 2026-11-01

### Fixed
- Creature: the partner's creature no longer moves in steps and teleports while the partner walks:
  it walks with its walk animation exactly on the partner's path (before it stood or crept between
  restarted walk orders, fell up to 3.5 m behind and was put in place again; BUG-0360).

## [0.7.3.2] - 2026-11-01

### Fixed
- Creature: a guest whose own creature has fewer abilities than the world's creature got an error
  (caught by the game) at every key press, and its ability keys could use the world creature's
  slots: the ability bar was not built again after the guest's avatar took its own creature
  (BUG-0358).
- Space: a player who joined (or rejoined) while the host's ship was landing on a planet could get a
  world saved on that planet: their game then logged errors at every frame and stalled for seconds
  at a time. Such a save is now made again once the host's ship is off the planet (BUG-0357).
- Cell: with four players a guest's game could drop to 3 frames per second at the end of the Cell
  stage and never get into the Creature stage: a crowd of over 256 cells on its screen made the game
  lose soft-body particles every frame until its particle pool was full, and the cells that shared
  the last one were thrown around (BUG-0355).
- Cell: a guest playing its own cell is no longer a "ghost" after joining or a reload (it swam
  through everything and could not eat, bite or be hit): the mod took the rebuilt cell for the
  partner's old puppet (BUG-0342).
- Creature: a player whose game does not have the Creepy & Cute parts pack can now join a host whose
  creatures use its parts: on that player's screen those parts are shown as similar parts of the base
  game (eye for eye, mouth for mouth, the nearest abilities), with a notice; nothing of the pack is
  shared (BUG-0354, BUG-0341).
- Cell: a crowd of hundreds of cells next to a player no longer makes that game fault every frame or
  throw a cell thousands of metres away (the game's pool of cell particles ran full) (BUG-0338).
- Cell: a player who stays in the pause menu while the other players play no longer corrupts the
  game's memory (a broken collision state, then a crash or freeze when Cell ends; seen on the way
  to Creature with four players) (BUG-0348).
- Creature / Cell: the host keeps its world's species; an own creature or cell chosen in an earlier
  session (another world) no longer replaces the species the host just evolved (BUG-0344).
- Cell: after a reload of the world a guest plays its own cell again, as the others see it (BUG-0349).
- Tools: `crash_triage.py` finds the known ticket of a crash in a relocated `SporeApp.exe` (Windows,
  Steam) by its address numbered from 0x400000 (BUG-0346).
- Cell: after the host's world is loaded again (an evolution, "Send my world"), a guest's cell no
  longer starts alone up to 130 m from the host: it joins the host as after the first load
  (BUG-0352).
- Cell: a guest that bites a creature of the host now sees its health ring, as the host does
  (BUG-0350).
- Cell: the log names the food, the DNA spent and the editor's DNA budget at every cell editor and
  stage entry, to explain reports of unexpected DNA (diagnostics, BUG-0351 still open).
- Tribe: at the arrival and after a rejoin, a player's chief that stands in another one is moved to
  its own spot round the village; two chiefs that end up in each other later are moved apart
  (BUG-0340 still open: the chiefs can still start in each other in some runs).
- Cell: a game with more than 1024 cells in one column of the cell physics (seen on a guest of a
  four-player game, 0.7.3.1) no longer faults every frame with a half-second hitch each, a stopped
  simulation and a frozen game after the stage change (BUG-0337).
- Creature: an animal hit or killed while it runs now shows its health and its death on the other
  players' screens at once (BUG-0334).
- Creature: a player who leaves and joins again (or loads) within a minute of being saved by the
  pack is saved again in the new session; the rescue cooldown no longer carries over (BUG-0330).
- Tribe: where the village ground is higher or lower for the other players than for the host, the
  tribe members and animals no longer walk in place or jump around on their screens: they stand on
  their own ground where the host's stand (BUG-0329).
- Civilization: a vehicle of another nation standing on a spice node no longer flickers 13 m away
  on the other players' screens (their game moved it off ground it found invalid), and a fast
  vehicle is no longer thrown ahead of its place when the host stutters (BUG-0186).
- Civilization: a building the host's game rebuilt after a siege no longer stays a ruin for the
  other players (BUG-0324).
- Creature: animals running on the host are no longer shown metres behind on the other players'
  screens (their copies hardly walked: each new walk order restarted the walk); a running animal's
  copy now follows the host's path exactly (BUG-0281).
- Creature: an editor opened right after a rejoin on a slow PC no longer stays black for good: it
  opens once the player's creature is built (BUG-0318).
- Space: a guest's game no longer faults when the host's NPC ships use a ship model the guest does
  not have (the empires' ships come from each player's own Sporepedia cache); the guest shows such
  a ship with a model of that empire it has, or not at all (BUG-0323).
- Space finale: a host who waited at the galactic core and went in first is counted as entering
  together (a counter the tests read; players saw nothing wrong, BUG-0320).
- Co-op window: a host whose PC is on the network twice (cable and Wi-Fi) is listed once, not
  once per address (both hosts need this version; BUG-0210).
- Creature and Tribe: a partner's creature, an animal or a citizen that cannot keep up by walking
  no longer falls further behind on a player whose game runs at a low frame rate (the pull towards
  the host's position was per frame, now per second; BUG-0175).
- Tribe: leaving the Tribe stage (for example for the galaxy menu before loading another save) no
  longer faults when the game sends a tribe member it has already cleaned up on one more walk; that
  fault could leave the next load from the menu unfinished (BUG-0310, BUG-0285).
- Civilization: a vehicle the host's game moves in one step (not by driving) no longer flies past
  its place on the other players' screens for a moment (BUG-0186).
- Cell: a player leaving the Cell stage to load the host's world (after joining or rejoining) no
  longer has the mod create or move cells while the game is tearing the stage down (a guard after one
  crash seen in testing, BUG-0308 still open).
- Cell: a player whose cell was moved far again and again (for example put back after an invalid
  position) no longer fills its game with leftover background cells; a guest then stopped seeing
  the host's cells at all. Background cells far from the player are now removed (BUG-0314).
- Creature: when the host leaves to the main menu, the other players keep the animals they saw
  around them (their own game runs them now); before, their planet stood empty and the nests
  brought their members back one at a time (BUG-0180).
- Creature: a player's game checks every second that the copies of the host's animals are still in
  its world and makes a lost one again, with a log line saying what happened (diagnostics, BUG-0300
  still open).
- Tests: a test reusing running games no longer inherits fixes switched off by the previous test
  (BUG-0312); `coop_legless_guest.py --guest cancel` clicks the red cross as it says (BUG-0317).
- Space: a star nobody had visited could still get different planets in the two games (for
  example 6 and 10), so a partner's planet did not exist on the other side. The game loads the star's
  species on the way and that load drew from the same random numbers as the planets; it no longer
  does (BUG-0185). Test: `coop_space_seed_profile.py`.
- Tribe (and Creature): an animal running in a herd, for example one fleeing a hunt, no longer lags
  a few metres behind on the other players' screens: a copy pushed off its path by the animal beside
  it is now put back on it after half a second (BUG-0305).
- Space: players joining while the host is on a planet no longer end up on that planet when the
  host leaves it (their ships went back down a few seconds after loading the host's world while the
  host stayed in the solar system): the world is now saved 2 s after the host is in the system, also
  when the save would have gone out in the very frame the ship left the planet (BUG-0301, BUG-0287).
- Tests: a host that fails to start hosting is logged and retried at the start of a test (BUG-0302).
- Cell with three or four players: the games no longer fault and crash when the players spread
  out (the game's own collision step holds about 2000 cells; the host kept the area around every
  player alive and the pools grew past it). The host now fills the other players' areas only while
  it holds under 1100 cells (1300 for what that player sees), each player gets at most its 900 nearest cells, and the self-check no
  longer reports the cells around other players as missing (BUG-0295, BUG-0296, BUG-0297,
  BUG-0298). Test: `coop_cell_4p.py`.
- Cell: a player whose own cell ends up at an invalid position is put back where it was, and its
  game no longer fills the world from that position (a crash at the next level-up, BUG-0299).
- Cell: a player far from the host found no food and no other cells: the host's game kept only
  the area around its own cell alive. Now it populates and keeps the area around every player, and
  each player gets the cells around itself, so two players exploring apart can both eat (BUG-0174,
  BUG-0279).
- Cell: a cell whose position is invalid is no longer sent to or shown by the other players (a
  guard after one crash seen in testing, BUG-0292).
- All modules now use one rule for "is the host's world the one I play", and the host names its
  world when a player joins, so a guest joining in the host's Civ world no longer misses the first
  vehicle and city state (BUG-0231).
- A world share that failed after the host's save ("cannot share the world: ...") is retried up to
  3 times, 30 s apart; a guest in another world no longer stays there for the whole stage
  (BUG-0231).
- Space: a trade or spice gift that comes back after a galaxy reload is paid only into the game it
  was taken from: kept for that game while another one is loaded, paid when the same game was saved
  since, dropped when the reloaded game still has it or its save slot was replaced by a received
  world (BUG-0225, GitHub #159).
- A rare fault in the game's UI right after a guest loaded a shared world (a destroyed modal window
  left in the window manager) is caught before the next mouse message (BUG-0270).
- Tests: `space_rivalry` waits until both ships are on the home planet before its checks (BUG-0262).
- Tribe: after the host's tribe was wiped out and the host bounced back in time, the other players
  no longer lose the host's whole tribe for the rest of the session (BUG-0288).
- Cell: while the host is in the main menu, an editor or a loading screen, a guest now plays on in
  its own tide pool (the creatures swim, eat and are eaten, new ones appear) instead of a frozen
  one, and the food it eats meanwhile goes to the shared progress when the host is back; then the
  host's pool takes over again (BUG-0205, BUG-0151). Test: `coop_cell_away.py`.
- Creature: a guest far from the host no longer loses the animals around it. The host's game kept
  its world alive only around its own camera: farther than about 150 m it put the animals back
  into its pool, also next to a guest, and nest members there appeared and vanished every few
  seconds. The host now keeps the world alive around every player (BUG-0280).
- Tribe: the animals where a guest looks, far from the host's village, now live on the host's game
  and reach the guest (the host kept and sent them only around its own village) (BUG-0280,
  BUG-0291).
- Creature: a guest that rejoined and loaded the host's world could fault every frame in the herd
  update (a herd of the save with an empty member slot); such slots are dropped now (BUG-0256).

### Changed
- A guest that plays another world of the host's stage (joined from its own game, loaded one of its
  own saves, or kept its world with `auto_load_world=0`) now plays that world on its own: **DNA it
  earns there stays in that world and its save** and no longer goes to the host's world; when it
  then loads the host's world, its DNA becomes the host's total (the DNA earned meanwhile does not
  join the pack). Its money and tribe food stay its own there too, and a spend made in the shared
  world just before it left still counts once. Cities founded in such a world by 0.7.3.0 stay in
  the guest's save (BUG-0231).

### Tests
- The test monitor no longer reports a crash when a game's console is only busy with another
  command of the test (BUG-0261); `coop.tribe act` refuses hut and tool actions on a tribe member,
  which made the host's game fault (BUG-0260); the campaign's coverage finding names the missing
  objects per kind.
- Cell: `coop_cell_editor_timed.py` enters the own cell editor right after a real respawn or revive
  (BUG-0237: the stage is left ~10 s after touching the mate, the invulnerability is over by then,
  not reproduced); `coop_cell_respawn.py` also checks the death count (BUG-0221, not reproduced).
- Three and four players per stage in minutes: `tools/tests/party.py` (the helper for every test with
  more than two players) and `coop_party.py` in the new `multi` suite: two guests joining at once,
  each guest's game showing the others, shared totals, a vote with four, a leave and rejoin of the
  last guest, the host in the menu with several guests, a player joining during a vote; and one
  test per stage for the gameplay between guests: knockouts and revives (Cell), a joint hunt, one
  NPC impressed by two guests and noticing two partners (Creature), the tribe split and chiefs with
  four (Tribe), ownership, gifts, trade, roles and two superweapon requests (Civ), two players with
  the same name, gifts, a spice sale, a contract crew without the host, allies mirrors, rivals and
  rescue between guests (Space), leaves during another guest's transfer (BUG-0152).
- civ_reload and civ_sw_vote assert the game's own state (the boost speed, the order a vehicle took,
  the money a superweapon cost) and fail with their fixes switched off (BUG-0222).
- The campaign bot answers a captured city's specialty box before a nation's talk under it, and
  closes a talk that does not take its answer (BUG-0290); `select` waits for the partner to be on
  the screen (BUG-0272).
- The Space play bot no longer clicks under the rank badge (it opened the captain screen, which
  takes no mouse wheel), and the galactic core finale closes a captain screen before zooming out:
  a guest of the 4-player campaign stayed next to the core (BUG-0303, test `space_captain`). The
  captain screen's caught fault at 0x5971D4 is the game's own, also without the mod (BUG-0304).
  `coop_sync_multi.py --fixture tribe` measures the Tribe stage with four players.

## [0.7.3.1] - 2026-10-29

### Added
- Problem reports: type `/bug <what you see>` in the co-op chat when something goes wrong; every
  player's log gets a line with the text and the moment, and the chat says "marked for the report".
- Problem reports: the games of a session share one clock, so the logs of all players line up
  (`tools/merge_logs.py` merges them into one timeline). The host and the guests compare the shared
  world every 30 s and log what differs (`sync-check:`, `[coop] sync_check=0` turns it off). The log
  also has the frame rate and hitches, the game's free memory, the network quality per player, the
  saves and world transfers with their times, settings that are not the defaults, and a summary
  line of each session (also at the top of the report). The report lists other mods, extra
  `.package` files and game files of an unexpected size. Paths of your PC are masked in logs and
  reports ([support guide](docs/REPORTING.md#reporting-support)).
- Problem reports: the log now says what each player did and what the mod decided: a state line
  every 10 s (stage, world, position, partners and their distance, why a partner is hidden, link
  quality, the food on the screen in Cell, the creature's body and where it came from) and lines
  for eating, bites, bodies, votes, clicks in the co-op window, knockouts, stage changes, joins and
  leaves, about 0.5 MB an hour. `[coop] log_detail=0|1|2` in coop.ini (`coop.log detail N` in the
  console) sets how much. "Report a problem" reminds that the other players should send theirs too.
- Every game logs the SporeCoop, SporeKit and game versions of the other players when they join
  (and warns when they differ); `coop.status` lists them. Older versions show as unknown.

### Changed
- Logs and problem reports no longer contain other players' internet addresses: a public address
  is shown as a short tag ("public #3F2A"), a home network one by its class ("192.168.x.x").

### Fixed
- A load from the galaxy menu (a stage jump, a received world) could crash the game in
  `cStarRecord::GetPlanetRecord` when the stage was left with a game fault that kept the old
  world's player empire in the menu: the mod now clears it first (BUG-0284).
- Wine: the game could crash right after leaving a session, while the co-op window looked up the
  PC's network addresses (the "Friends connect to" line); Wine's network code returned garbage when
  several games of one Wine prefix asked. The lookup now runs in the background and rarely, does
  not use that part of Wine at all under Wine, and a fault in it no longer ends the game
  (BUG-0286).
- Votes: "I'm ready" in the co-op window did nothing while a caption of the game was on the
  screen (the brain-upgrade captions at the end of the Creature stage): the vote ran out of time.
  The window's buttons now work during captions and cinematics (BUG-0273).
- Stage changes: after the change to Tribe the guests could load a Creature save of the host and
  stay in Creature, and in Space their ships could go back down to the home planet, until they
  rejoined. The host's save for them now waits until it has been 2 s in the new stage or place, a
  save the game did not write is made again, and older files are no longer sent as the new save
  (BUG-0276, BUG-0287).
- Creature: when the host's game put away NPCs far from the host's creature, a guest standing
  near them still saw them for 2 s (again with every respawn of a nest member there). The host
  now removes such an NPC from the guests at once (BUG-0274).
- Tests: the four-player sync check no longer calls a whole kind of objects out of sync for one
  object off among a few, and allows for the guest's designed 0.15 s lag; measured per player, the
  3rd and 4th player were as close to the host as the 2nd (BUG-0275).
- Creature: a new guest (no creations of its own) that saved an edit in its own editor at the start
  of the Creature stage could be stuck with the host's legless creature from the Cell stage, on its
  own screen (and after "Replace" on the host's too), after every rejoin and restart. Only a
  creature the guest really made becomes its own now, and the co-op window's arrows can go back to
  the world's own creature (BUG-0278).
- Cell: the host's (or a guest's) game could crash while the Cell stage ended and the Creature
  planet loaded, when the co-op status or the player's position was asked for at that moment. The
  mod no longer reads the cells the game has already freed, nor anything else of a stage the game
  left since the last frame (BUG-0271).
- Creature: a guest's game could fault a second after it started to leave the stage for a world
  the host shared (all three guests of a 4-player game, right after the host's creature editor).
  The mod no longer touches the player's creature while the game tears the stage down (BUG-0264).
- Tribe: after the Creature stage ended the players' way, the host saw no guest in its Tribe world
  (no partners, "together" never reached) until its next save. The host now stays in its planet's
  world through the game's temporary save name (BUG-0258).
- Tribe: after the host visited an editor, the co-op epic creature was no longer tracked: it went
  into the shared save and the world of every guest, stayed after the session and a second one
  came later. An editor visit no longer counts as a new world (BUG-0217).
- Civilization: a single frame without the player's first city could make the host forget every
  vehicle and city owner (vehicles rebuilt on the guests, captured cities and bought vehicles given
  to someone else). Only a real world change does that now (BUG-0223).
- Civilization: with guests in the session only a capture's caption closes itself after 8 s; other
  cinematics of the host (city purchases, camera cinematics) play to the end again (BUG-0224).
- Saves no longer keep the empty herds made for a partner's creature after the partner left, and
  every save builds its own list of co-op objects to leave out (BUG-0255).
- Windows: a received world that could not replace its old copy (another program had a file of it
  open) now goes into another save slot instead of being dropped; leftovers of interrupted world
  writes are tidied, an old world moved aside is put back or kept as a backup (BUG-0254).
- **A cancelled evolution vote no longer opens every guest's editor**, and a guest who leaves (or
  loses the host) right after a vote no longer gets its editor opened offline. The Give recipient
  you picked is forgotten when that player leaves or the session ends (BUG-0234). Needs the new
  version on the guest.
- **Shared money or tribe food a guest spends right when another player joins is no longer given
  back** (it was spent twice: the purchase was made, the money returned, the host never counted it)
  (BUG-0220).
- **After an evolution, every waiting guest gets the world when the cinematic is over (at most
  120 s)**: with two or three guests the waits added up (120 / 240 / 360 s), and a leftover wait
  could send the world during the cinematic, so a guest got the hatchling creature again (BUG-0232).
- **Civilization: a guest who plays another world than the host's no longer gets the host's
  vehicles and cities applied to its own planet** (its own vehicles were taken over or removed and
  cities founded), and in Tribe and Civ its own tribe or vehicles play on under its own orders
  until it plays the host's world (BUG-0231, partly: the shared resources and DNA of such a guest are still open). Cities already founded that way stay in the
  guest's save.
- **"Host is in an editor / loading: you play on alone" is only shown in Creature, Tribe and Civ**,
  where the guest really plays on alone; in Cell and Space it is gone. DNA a guest earned while the
  host was away goes to the pack only when the host plays that stage again, and DNA the host owed
  is no longer paid into a different world it loads later (BUG-0233). Correction to 0.7.3.0: its
  BUG-0205 line says a guest plays on with its own creatures while the host edits; that
  holds for Creature, but Cell is still open (BUG-0205, BUG-0151).
- **Mixed versions: an older SporeCoop no longer loses long chat lines or gets an emptied species
  table** (BUG-0219): players tell each other at the join what they support; a long chat line
  reaches a 0.7.2.x or 0.7.3.0 player cut, a big species table does not reach them, and a
  notification names the player with the older version. A guest with a 0.7.2 host no longer keeps
  every Cell meal in memory.
- **A player who is loading or saving is no longer dropped when somebody with the same name joins**
  (BUG-0235): a rejoin after a crash is recognised by a token the game keeps until a clean leave,
  not by the name; such a rejoin now also works in a full 4-player session.
- **Pasting the co-op window's whole "Friends connect to: ..." line into Join works** (BUG-0236).
- **In-game update: a failed attempt no longer keeps the downloaded files in memory** (BUG-0241),
  a pack with two names for one file is refused (BUG-0242), and a second start of the mod or the
  game's exit no longer interrupts an update between two file moves (BUG-0243).
- **Settings: a coop.ini saved as UTF-16 BE is no longer destroyed**, and two games on one folder no
  longer lose a name written at the same time (BUG-0245).
- **Crash reports name the thread that crashed** (BUG-0248).
- **Space: a disabled ship is no longer destroyed when you come back from an editor or an
  adventure**: the 20 s for a repair stand still while you are out of Space, and a load or the
  galaxy menu ends the disabled state without a death (BUG-0229). A disabled state that ends while
  you are out of Space (the session ends) no longer leaves your ship invincible (BUG-0228).
- **Space: spice of the co-op gift that comes back while you are out of Space is no longer lost**:
  it goes back into your cargo hold once you are in Space again. A gift received in an editor or an
  adventure is now sent back like one received in the galaxy menu (BUG-0226).
- **Space: a partner's ship whose invincibility the game clears stays the partner's ship** instead
  of turning into an armed NPC ship next to a new one; a ship a game mission takes is held still
  and removed once the mission lets it go (BUG-0218).
- **Space armada contracts: a wave resumed after the host's return gets tough ships, is not won
  without a fight, and a raid lost while the host was away fails the contract** (BUG-0227).
- **Space allies: a galaxy reload is seen even when the new empire object gets the old one's
  address** (BUG-0225, the allies part; refunds after a galaxy reload are still open).
- **Cell: a knocked-out partner no longer flickers to "up" when one update is late** (BUG-0238):
  it stays translucent until its own 10 s run out, is not taken for a helper meanwhile, and its
  death effect does not play twice.
- **Cell: a guest's meal while the host is in its editor no longer drops the guest's food later**
  (BUG-0239): the guest is back at the shared total as soon as the host returns.
- **Cell: a guest's bite no longer hurts cells the host's own bite cannot** (BUG-0240): rocks,
  plants and meat are spared, as in the game.
- **Setup: a failed GitHub check can no longer overwrite the release an install just fetched** (the
  window said "GitHub not reachable" and the next Install asked again; BUG-0244).
- **Crash reports name the game instance and whether a test profile was used** (`run:` line, no
  names or paths), so the test lab no longer counts a crash of your own game against a test
  (BUG-0249).

## [0.7.3.0] - 2026-10-28

A big bug-fix release. A review of the whole mod and the test lab found about 180 problems; 158 of
them are fixed here, nearly all with an automated test that fails without its fix: crashes and freezes,
desyncs between the players in every stage, worlds and saves that could be overwritten or mixed,
the setup and the in-game update. 0.7.3.0 plays together with 0.7.x, but both players need 0.7.3.0 for
most of the fixes. Correction (BUG-0219): one wire feature is new, reliable messages bigger than
one packet are sent in pieces (BUG-0034), which 0.7.2.x cannot join: with a 0.7.2.x player a chat
line above about 1160 bytes is lost and a Creature species table of 42 or more species can arrive
empty. The version after 0.7.3.0 sends such messages only to players who can join them. What is still open is listed in
[docs/known-issues.md](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/known-issues.md).

**GOG 2016 build (`922af7c7`):** fixes that need new game addresses switch themselves off on it
(see the README); use the GOG 2024 or Steam build for them (BUG-0108). Correction (2026-10-28,
BUG-0216): two fixes of this release are off on GOG 2016 too: NPC nations no longer spawning
vehicles on a guest's game (BUG-0188) and keeping our creatures out of saves (BUG-0020); the list is
[data/symbols/frozen_off_922af7c7.txt](data/symbols/frozen_off_922af7c7.txt).

**Behaviour change (added 2026-10-28, BUG-0216):** a Tribe or Civilization host who stays 4 s in an
editor or on a loading screen now counts as away: guests play on alone ("... is in an editor: you
play on alone") until the host is back (BUG-0205).

### Fixed
- **Joining by host name no longer freezes the game while the name is looked up** (BUG-0204): the
  name is resolved in the background and the join goes on when the answer comes; an unknown name
  ends the join with "cannot resolve <name>". Numeric addresses never waited.
- **Setup: the newest update pack next to the setup is used, and an older version is never
  installed over a newer one without asking** (BUG-0094): the button says "Install older x.y.z"
  and asks first; silent mode refuses unless `/downgrade` is given.
- **Setup: the window cannot be closed while it installs or removes SporeCoop** (BUG-0139), which
  could leave the game without `steam_api.dll`; clicking Install before the GitHub check has
  answered can no longer corrupt the setup's memory (BUG-0077).
- **install.bat keeps your settings on a reinstall** (BUG-0080): `mods\coop.ini` (name, last address,
  `[update] check=0`) and `mods\sporekit.ini` are only copied when missing.
- **Docs: GOG 2016 players are told which fixes their build does not get**: the fixes since 0.7.2.2 that need new game addresses switch themselves off on the old GOG 2016 build; the README and these notes now say so (BUG-0108). `INSTALL.md` names the right log line to check an install (BUG-0165).
- **Creature: a goal card's reward a guest earns while the host is in its editor is no longer
  lost**; it is paid when the host's creature is back. A guest whose host stays in an editor or on a
  loading screen plays on with its own creatures, as when the host is in the main menu (BUG-0205).
  Correction (2026-10-28, BUG-0216): BUG-0205 is still open: the Creature part is not proven in a
  game test and the Cell part is not done.
- **A damaged creations package (My Creations) can no longer crash the game while it is read**:
  a 64-bit index offset could wrap the bounds check (BUG-0208, found by the new decoder fuzzer).
- **Space: the "Jump to" button of the co-op window jumps to the partner it names** (with 3 or more
  players a partner in your own system made every press fail), and the notice names that partner
  (BUG-0072). Flying to a partner in the galaxy view is refused while your ship is disabled
  (BUG-0063).
- **Space: galaxy map name tags react only to clicks on the game**: a click in another window over
  the game no longer starts a trip, and with swapped mouse buttons the primary button works, the
  secondary one (camera drags) no longer flies the ship (BUG-0090, BUG-0145).
- **Space: the guest no longer sees defender ships twice** in the host's system, and a game ship
  can no longer be taken for a partner's ship (BUG-0111).
- **Space: an armada contract wave goes on with its own raid when the host leaves the colony and
  comes back**, instead of starting a second raid whose end decided the wave (BUG-0046). A won raid
  on a partner's colony is no longer taken for an aborted one (BUG-0136).
- **Space: unvisited stars get the same planets on both games** even when another thread names
  things during the generation (BUG-0123); `coop.space empire contact` no longer breaks the game's
  float maths after 8 calls (BUG-0126).
- **Saves no longer keep the partners' creatures** (BUG-0020): a host save made while a partner
  played kept the partner's creature and the herd made for it; after a restart it came back as a
  strange creature of another species (the 0xD48634 crash came from attacking it). They are now left
  out of every save. Test: `coop_save_hygiene.py` (suite `save_hygiene`).
- **Cell: a guest's bites follow the game's rules** (BUG-0078): a guest could hurt creatures the
  host's own bite cannot (species that never attack the player, a creature just bitten or
  invulnerable), and such species turned on the guest. Test: `coop_cell_guest_bite.py`.
- **A downed partner no longer rescues you** (BUG-0131): in the Cell stage two knocked-out cells
  side by side revived each other, and in Space two disabled ships repaired each other (also a
  partner whose game froze or was loading counted). A lethal hit with nobody able to help is the
  normal death. Tests: `coop_cell_rescue.py`, `coop_space_helper.py`.
- **Cell: small display fixes** (BUG-0160): a cell no longer shows squashed for a moment when its
  rotation is not set yet, a dying creature no longer shows full health on the guest, and the
  partner arrows never get a broken position. Test: `make test`.
- **Joining over a lossy link no longer fails when the host's first answer is lost** (BUG-0030):
  the lost welcome counted as delivered and the join ended with "no answer from host (timeout)"
  after 10 s (about one join in ten at 10 % loss). Test: `make test`.
- **Co-op window: the address field and the status line** (BUG-0138, BUG-0104): an address pasted
  with spaces around it (or the whole "Friends connect to" line) joins the first address; a port
  that is not a number from 1 to 65535 is refused at once instead of a 10 s timeout. The status
  no longer says "Connecting to ..." for the whole session: it clears when you are in, shows why
  a session ended, and button messages go away after a few seconds, so the update line shows
  again. Test: `coop_ui_status.py` (suite `ui_status`).
- **Co-op window: more than three games on the network** (BUG-0183): "More >" pages through all
  of them; the list forgets hosts that stopped answering and holds at most 32 (BUG-0039).
- **No "player0 (host) is back: your N DNA go to the pack" after a disconnect** while the host was
  in the main menu (BUG-0085).
- **A partner no longer freezes when the other PC has been up for 49.7 days** (its millisecond
  clock wraps, BUG-0053). Test: `make test`.
- **Creature: a guest that gets the world right after the host evolved no longer stays a
  hatchling** (BUG-0019): the world went out while the host's evolution cinematic waited for OK,
  and the guest's creature never grew up nor migrated with the species. The host now sends it once
  the cinematic is over. Test: `coop_evolve_world.py` (suite `evolve_world`).
- **Creature: after a reload the guest plays its own creature again** (BUG-0119): the mod told the
  worlds apart by the avatar's memory address, which the game can reuse; the guest could keep the
  host's species, or get its creature applied while the world was still loading. Test:
  `coop_world_reload.py` (suite `world_reload`).
- **Creature: a guest that rejoins while the host is paused sees the animals around it**
  (BUG-0125) instead of an empty area until they walked away and back. Test:
  `coop_npc_rejoin_paused.py` (suite `npc_rejoin_paused`).
- **Creature: an animal that pushes against a rock on the host no longer stays a few metres off on
  every guest** (BUG-0169): its copy is put in place after 3 s. Unit test in `make test`.
- **A fault inside the game during a co-op adjustment no longer leaves the game in the adjusted
  state** (BUG-0110): the cell stage's player index, a selection flag, a creature's tuning and the
  Civilization capture attribution are put back on the next frame. Unit test in `make test`.
- **Creature: social ability keys are ignored while the cheat console is open**, and a digit typed
  in another window no longer plays one when the game comes back to the front (BUG-0149; correction
  2026-10-28: it has a game test now, `coop_social_console.py`, FAIL without the fix).
- **Crash reports in hard cases**: a stack overflow now writes a crash report (before, the game
  vanished without one), and a crash in a game that ran out of memory still writes the minidump and
  tells you at the next start where the report is (BUG-0056, BUG-0127). Test: `kit_crash.py`.
- **Old crash reports are removed**: `mods\logs` keeps the newest 5 crash reports with their
  dumps, 5 other reports and 3 report archives instead of collecting them for ever (BUG-0137).
- **Player names in any language**: a Cyrillic or Chinese name survives a restart (it was saved as
  "????"), and a name typed into `coop.ini` with a normal editor (UTF-8) is read correctly
  (BUG-0142); names set in the console are capped at 24 characters and cannot change during a
  session, long texts are never cut inside a character, the creations path in the log keeps its
  non-Latin letters (BUG-0164). Tests: `win_unit.py`, `make test`.
- **Chat and notifications**: a Russian or Chinese chat message gets the same room as an English
  one in the notification panel and never ends in a broken character; chat always looks like chat
  (a message with "lost" in it is no longer a red alert, a player named "Lost" joining neither),
  and the co-op window's chat wraps long lines and scrolls back through the last 50 lines with the
  arrows on its right (BUG-0129).
- **Name tags and banners with non-Latin text are centred** (Cyrillic names, the arrows of off-screen
  partners, the Russian contract banner) (BUG-0159).
- **The co-op window after a resolution change** opens centred on the new screen instead of partly
  off it, and the overlay's co-op status text is no longer drawn over the co-op window or the
  notification panels at 1280x720 / 1366x768 (BUG-0113, BUG-0155). Test: `coop_window_layout.py`.
- **Hot reload of the mod no longer risks crashing a game thread** that was running a re-hooked
  function at that moment (BUG-0202). Test: `kit_freeze.py` (hookrace).
- **Host in the main menu (Tribe, Civilization)**: guests now really play on alone: their tribe
  members and vehicles move and follow their orders until the host is back (before, everything
  stood still). DNA a guest earns while the host is in an editor, on a loading screen or in the
  menu now reaches the shared pool, also from goal cards (BUG-0151). Tests: `coop_tribe_away.py`,
  `coop_civ_away.py`, `coop_dna_away.py`.
- **Tribe epic creature**: an NPC tribe's villager hitting it no longer counts as a second player
  (30 food, not 80, for one player alone); the epic no longer leaves a new herd in the world each
  time and is not written into the host's saves; it ends with the session, and the next session's
  first epic comes after 8 minutes again (BUG-0146, BUG-0121, BUG-0067). Test: `coop_tribe_epic.py`.
- **Civilization: vehicles of a player who left** go to a player who is still there (the owner of
  the nearest city, else the host) instead of staying locked; a captured city never goes to an
  absent player (BUG-0031). Test: `coop_civ_leave.py`.
- **Civilization superweapon vote**: a second request during a running vote no longer changes the
  weapon and target of that vote; its sender is told to ask again later (BUG-0117). Test:
  `coop_civ_sw_vote.py`.
- **Civilization capture caption**: with guests in the session the host's caption closes by itself
  after 8 seconds, so a host who is away from the keyboard no longer stops everybody's game
  (BUG-0187). Test: `coop_civ_caption.py`.
- **Civilization city alarms** show symbols the overlay font has ("×" under attack, "†" being
  converted) instead of an empty box (BUG-0161).
- **Gifts with 3 or 4 players**: a ">" next to the co-op window's Give button picks which player
  receives the selected units (`coop.give next` in the console); before, a guest could only give to
  the host (BUG-0075).
- **Shared money and food**: money or food changed while out of a session (playing alone,
  another save) is no longer added to the next host's pool when joining; two players spending at
  the same moment can no longer push Civilization or Space money below 0, and a guest's money no
  longer jumps back up for a moment after a purchase (BUG-0049, BUG-0106). Tests: `coop_civ_shared.py`
  (suite `civ_shared`), unit tests in `make test`.
- **Civilization roles**: a player who joins under the id of a player who left no longer gets that
  player's role (and its bonuses) on the host, and guests no longer see the roles of other players
  swapped after someone rejoined (BUG-0064, BUG-0079).
- **Civilization: the other nations no longer buy vehicles on a guest's own game** that the next
  update removed again (BUG-0188). Test: `coop_civ_ai_spawn.py`.
- **Tribe: a member knocked out on the host lies down on the guest too** instead of standing with
  its last health (BUG-0173). Test: `coop_tribe_ko.py`.
- **Civilization: an NPC city founded while a guest joined or loaded** now appears on that guest
  a few seconds later instead of never (BUG-0120). Test: `coop_civ_city_join.py`.
- **Long chat lines and big tables no longer stop a player's network traffic** (BUG-0034): a message
  bigger than one network packet (a chat line of more than ~1100 characters, the species table of
  a rich planet) is now sent in pieces; before, it and everything reliable after it (damage, DNA,
  NPCs, chat) never arrived, and the connection flooded the other player with empty packets.
  Tests: `make test`, `coop_chat_long.py` (suite `chat_long`).
- **A player who joins under the id of a player who left is shown with their own look**
  (BUG-0076): the host and the others no longer show the newcomer with the previous player's
  creature, cell or ship, and do not hand that creation to later joiners. With 3 or more players a
  leaving player no longer leaves a frozen "ghost" behind on the others (in Space a ghost partner
  disabled instead of destroyed your ship and could "repair" it, BUG-0109). Tests: `make test`,
  `coop_creations_rejoin.py` (suite `creations_rejoin`).
- **Smoother partners, NPCs, ships and vehicles on unstable connections**: after the latency rose
  (a world sent to a third player, Wi-Fi), partners and NPCs moved in steps for up to a minute; now
  for about 3 s (BUG-0133). The host's ships and Civilization vehicles no longer jump up to 40 m
  ahead after a late packet (BUG-0122). Ship, vehicle and tribe member ids are never handed out
  twice in long sessions (BUG-0154). Tests: `make test`.
- **Cell: steadier sync on a lossy link**: one lost or late state packet made the guest delete and
  re-create up to 14 of the host's cells (they blinked, lost their facing, a dying creature died
  again); a guest's own meal over a level line could be taken back for a moment by an older total
  from the host (a level down and up again). The food and DNA totals reach a guest that was loading
  or just joined within 2 s. Tests: `coop_cell_net.py` (suite `cell_net`), `coop_cell_sync.py`
  (suite `cell_sync`), unit tests `tests/cell_tests.cpp` (BUG-0032, BUG-0051, BUG-0088, BUG-0128).
- **Cell: knockouts end cleanly**: a partner who left or whose "up again" was missed in an editor
  no longer stays translucent with a frozen "KO" label; a session ending or the stage changing
  during or right after a knockout no longer leaves the player's cell invulnerable, translucent or
  moved. After a small respawn, a level-up gives the cell its normal size instead of up to twice
  that (BUG-0061, BUG-0070, BUG-0041, BUG-0083).
- **A received world never overwrites your game**: a guest with `auto_load_world=0` playing its
  co-op slot had that slot moved away and rewritten when the host shared again (BUG-0035); a new host's
  world was written over an old co-op slot of another host and mixed with its planets (BUG-0087); a
  world whose files could not be written (disk full, a file in use) was still loaded (BUG-0105). A
  received world now goes into its own slot (same host and planet, or a free one), is written into a
  temporary folder, checked and moved into place as a whole, and is never loaded half-written.
  Test: `win_unit` (Windows file handling under Wine).
- **A guest in another world is left alone**: a player who joined from inside its own game (or loaded
  its own save while connected) got the host's DNA, its own creatures removed and the host's cells,
  tribe and relations applied, and the game then saved that (BUG-0130). Test: `coop_join_other_world.py`.
- **World sharing with several players**: one save is made for all guests waiting for the world, not
  one per guest in the same moment (BUG-0112); a share for a player who already left no longer saves
  the host's game or holds its editors (BUG-0166); a world load no longer starts inside an editor
  that opened just before (it waits until the editor is closed; it crashed the game, BUG-0157); after
  Leave, the old host's world is no longer loaded once the editor closes (BUG-0074). Test:
  `coop_world_queue.py`.
- **Updates keep your own files**: SporeCoop's update deleted every `*.old` file in the game folders at
  each start, also a player's `SporeApp.exe.old` backup (BUG-0114; its own backups are now
  `*.sporecoop-old`); a file that could not be replaced at the next start was never replaced later
  (BUG-0150); a pack listing a file twice could lose the original file on rollback (BUG-0089).
- **Creature: NPCs on the guest match the host's after the game reuses a creature**: when the game
  built a new NPC in the object of a freed one, guests kept showing the old one (another species,
  or its corpse dragged along the new creature's path); NPC ids no longer repeat in long sessions
  (BUG-0044, BUG-0023). Test: `coop_npc_reuse.py` (suite `npc_reuse`).
- **Creature: a partner's creature removed during a cinematic** no longer shows up for that partner
  as an extra AI-driven copy of itself (BUG-0066). Test: `coop_cinematic_puppet.py`.
- **Creature: an error in an NPC's AI next to a partner** can no longer leave the partner's creature
  as the host's player creature for good (BUG-0110). Test: `coop_npc_swap.py`.
- **After leaving a session, a guest's own creation is its own again**: the host's creation with the
  same id kept replacing it until the game was restarted (BUG-0055). Test: `coop_creation_leave.py`.
- **Joint-hunt bonus**: the hit table no longer grows for the whole session, and a new creature does
  not inherit the hits of a dead one (BUG-0099). Test: `tests/npc_tests.cpp` (`make test`).
- **Space: a lost network packet no longer blows up the host's ships on the guest**: with more
  than 18 NPC ships around, one lost ship-state packet made up to 18 of them explode (with loot)
  and reappear on the guest (BUG-0037). Test: `coop_space_fleet.py` (suite `space_fleet`).
- **Space: a guest keeps its own escort ships** (posse) while it is with the host (BUG-0084).
- **Space: tool charges, spice and offers that come back while you are not in Space** (an editor,
  the menu, a session end there) are given back once you are in Space again instead of being lost
  (BUG-0058). Test: `coop_space_trade_refund.py`.
- **Space allies: after a load the partner's mirror empire is made anew** instead of putting the
  old galaxy's empire back at its old id, where a real empire of the loaded galaxy could live
  (BUG-0038). Test: `coop_space_allies_reload.py`.
- **Space diplomacy no longer shares the allies mirror empire**: a guest could become allied with
  and contacted by an empire of its own galaxy it never met (BUG-0071). Test:
  `coop_space_diplo_mirror.py`.
- **Players with the same name are told apart**: the host adds " 2", " 3" to a name already in the
  session, so two "Player" guests no longer share one allies mirror, rivals relation or budget
  (BUG-0141). Test: `make test` (net_tests). A player who rejoins right after a crash keeps its
  name: its old silent entry is replaced (BUG-0209). Test: `coop_nest_species.py`.
- **Hardened the handling of network messages from other players** (BUG-0201). Tests: unit tests
  `tests/validate_tests.cpp` (`make test`), `coop_net_robust.py` (suite `net_robust`).
- **SporeKit's diagnostics never freeze the game**: `stack`, `hangdump` and the hang watchdog could
  stop the game for good when the game was allocating memory at that moment; `sk shot`,
  `sk wait.frames`, `sk stack`, `sk hangdump` in the cheat console froze it (they are now refused
  there); a fault inside the exception logger or the log froze the game without a crash report.
  Removing a mod's hooks (quit, hot reload) no longer frees code another thread may still run.
  Test: `kit_freeze.py` (suite `kit_freeze`, BUG-0050, BUG-0065, BUG-0115, BUG-0132).
- **Cell: leaving co-op** removes the guest's mirrored cells so they do not remain in its pool.
- **Leaving co-op cleans up every stage**: after a guest pressed Leave in Space the host's ships it
  showed stayed in its game and flew on by themselves; starting to host or join while still in a
  session kept the old players. Every way a session ends (Leave, the host gone, a new host or join,
  a mod reload) now cleans up the same way. Test: `coop_leave_cleanup.py` (suite `leave_cleanup`).
- **Space: possible crashes in fights and jumps**: a hit that arrived right after leaving a planet
  could hand a ship the game had already removed to the game's damage code (BUG-0054), and a star
  id from the network could make the mod read past the end of the star table (BUG-0092). The
  "ship disabled" state no longer writes to the ship after Space was left (BUG-0098). Test:
  `coop_space_stale.py` (suite `space_stale`).
- **Space: rescue timing**: from the second time a ship was disabled on, a partner repaired it in
  1.5 s instead of 2 s (BUG-0147). After a failed co-op jump, the player's own zoom-out to the
  galaxy no longer loses the game's galaxy caption and hints (BUG-0095).
- **Creature: fewer crashes around a world change**: a partner's animation (or leave) arriving while
  the guest's world was being reloaded went to the freed creature of the old world, and a guest kept
  pointers to its own creatures while the host was in the main menu and used them when the host
  came back. Tests: `coop_anim_teardown.py`, `coop_host_away_kill.py`.
- **Civilization: a load or a Leave no longer leaves old vehicles and cities behind in the mod**:
  after the host loaded another save (or left) during a city alarm, the defenders' speed boost could
  write into vehicles that no longer existed, and the host's and guest's vehicle and city tables
  kept the old world (new vehicles could inherit old owners). Test: `coop_civ_reload.py` (suite
  `civ_reload`).
- **Tribe: a chief that leaves the tribe** no longer gets its size put back through a removed
  citizen (possible crash), chiefs get their normal size back when the session ends, and no member
  is added to a tribe that is out while the game-over caption is up. Tests:
  `coop_tribe_chief_removed.py`, `coop_tribe_gameover.py`. Correction (2026-10-28, BUG-0215): the
  game-over part is a guard, not a fix: its bug was never reproduced (BUG-0172, its test passes
  without the guard too).
- **A host that left right after a guest joined could not leave its stage**: Leave within a few
  seconds of the save for the guest's world kept that save "in progress" for good, and the game's
  exit to the menu (and the load of another host's world) never happened (BUG-0140).
- **Votes from a stage or session that is gone**: an evolution or superweapon vote that was still
  open when the host left the stage or the session no longer runs later (an editor opening by
  itself after hosting again, a superweapon on the planet that was left) (BUG-0043).
- **Crashes**: a guest rejected by the host (other game build, full session) or whose host left
  used freed memory (BUG-0029); the game could end with an abort ("abort() has been called") when
  it closed itself without the normal shutdown (BUG-0107); a click right after leaving the galaxy
  menu could call into the freed "Co-op" item (BUG-0163).
- **Hot reload of coop.dll** (developers, the lab): the update check thread and tasks queued by the
  old DLL no longer run into the reloaded one (BUG-0060).

## [0.7.2.4] - 2026-10-25

**GOG 2016 build (`922af7c7`):** the fixes of 0.7.2.4 that need new game addresses are not in it (Alt+Shift+Enter, the hatchling growing up, the pack, the Cell bites, meat and spin): on GOG 2016 they switch themselves off, the rest works. Use the GOG 2024 or Steam build for them (BUG-0108).

More fixes from players' reports (Creature stage, Alt+Shift+Enter). 0.7.2.4 plays together with
0.7.x (the network protocol did not change); both players need 0.7.2.4 for the fixes on the guest's
side (the guest's respawn, deaths it sees, the host's species at the nests).

### Fixed
- **No more crash on Alt+Shift+Enter** (player crash report, 0x7777BE). It is Spore's own "next
  display adapter" key: on a PC with two or more display adapters (two monitors, or an integrated
  and a dedicated GPU) the game rebuilt its graphics device on the other one and crashed, also
  without SporeCoop loaded (a bug of the game). The key now toggles fullscreen like Alt+Enter
  (players hit it with Shift still held). Test: `coop_alt_enter.py` (suite `alt_enter`).
- **Creature: a guest grows up again after a death** (player report: "after my death I'm in
  constant state of growing up from egg ... can't move at all"). A respawn puts the creature back
  into the nest as a hatchling, and the game waits for a family member of the nest to greet it and
  make it grow up. A guest has no family of its own (its own NPCs are removed, the host's ones it
  shows run no AI), so the guest stayed a hatchling for good: half the health, the egg shell on its
  head on both screens, no control. The guest's hatchling now grows up a few seconds after the
  respawn (the host's only when its family has not come for 40 s). Test: `coop_creature_respawn.py`
  (suite `creature_respawn`).
- **Creature: a creature killed by anybody now dies on the guest's screen too** (player report:
  "enemies still seen as alive even when dead for quest"). The guest's copy of a host creature had
  no AI of its own, and in Spore the death itself (falling over, becoming a carcass) is done by the
  creature's AI: a killed creature stood on with an empty health bar, alive for the guest's game.
  Test: `coop_creature_kills.py` (suite `creature_kills`).
- **Creature: creatures notice the partner like the host's own creature** (player report:
  "aggressive enemies didn't target my friend"). The game's creature AI only ever looks at the
  player's creature; on the host a creature nearer to a partner now treats that partner as the
  player (notices, chases, attacks; its hits go to the partner). Host option
  `npcs_target_partners` (on by default).
- **Creature: the guest sees the host's species at the host's nests** (player report: at the same
  nest the host saw its "Woopsies", the guest other creatures and "The Datzu are your allies!").
  Spore populates a planet with the player's own creations, and creations are numbered per player:
  a guest who made creatures has other ones under the same numbers, and its game showed those (and
  their names and standing) instead of the host's. The host now sends its own creations that its
  world uses, and the guest shows the host's creatures with them, under numbers of their own, with
  the host's standings. Both players need this version. Test: `coop_nest_species.py` (suite
  `nest_species`).
- **Creature: the guest no longer crashes when it reaches the new nest after a migration** (player
  report: "My friend crashed after I completed migration to a new nest", guest crash at 0xC6AE60).
  The guest's own game claims the new nest too and plays its cinematic with the creatures of that
  nest; the mod was removing those creatures (on a guest the host owns the creatures) while the
  cinematic still placed them. Creatures the mod removes during a cinematic now go when it is over.
  Test: `coop_migration.py` (suite `migration`).

## [0.7.2.3] - 2026-10-25

**GOG 2016 build (`922af7c7`):** the fixes of 0.7.2.3 that need new game addresses are not in it (Alt+Shift+Enter, the hatchling growing up, the pack, the Cell bites, meat and spin): on GOG 2016 they switch themselves off, the rest works. Use the GOG 2024 or Steam build for them (BUG-0108).

Fixes from players' crash reports and screenshots (Cell and Creature stage). 0.7.2.3 plays
together with 0.7.x (the network protocol did not change); both players need 0.7.2.3 for the
species transfer (creatures of species only the host has).

### Fixed
- **Cell -> Creature: the guest's game no longer faults when the session ends.** A guest that had
  played the Cell stage together kept the host's cells it showed ("mirrors") after the stage was
  left; when the session then ended (the host left or its game crashed), it removed them from a
  cell pool the game had already torn down. The mirrors and the partners' cells are now forgotten
  once the Cell stage is left, and the cell console commands answer only in the Cell stage. Test:
  `coop_cell_leave.py` (suite `cell_leave`).
- **Creature: the guest no longer sees NPCs the host killed standing alive** (player report). After
  the host's editor or a load the host numbered its creatures anew, and the guest kept the old ones
  next to the new: a living copy of every creature, which a kill on the host did not touch. The
  guest now drops them. Test: `coop_creature_desync.py` (suite `creature_desync`).
- **Creature: the guest sees creatures of species it does not have** (player report: "he doesn't
  even see my companion"). The host's planet is populated from the host's own creations and
  Sporepedia downloads too; a guest without them could not build those creatures, also not an
  ally in the host's pack. The guest now gets them from the host. Both players need this version
  for it (an older host does not answer, an older guest does not ask).
- **Creature: no more crash of the host after an evolution, and no copies of the partner's
  creature left in the world** (player report, host crash at 0xB88BEA). After the editor the
  partner's old creature stayed on the planet as a wild creature next to the new one, and the
  herd made for the partner's creature could get its home deep inside the planet: when that
  creature looked for land around its home the game read past its map and crashed. The old
  creature is now removed when the players are back, a partner who comes back into the world
  appears where it is (not between its last position and the planet's centre), and the herd of
  a partner's creature stays under it. Test: `coop_editor_strays.py` (suite `editor_strays`).
- **Creature: no crash when you attack or kill the creatures a save brought back** (player report,
  host crash at 0xD48634, three times). A save made while the partner played kept the partner's
  creature; loaded again after a restart it was a wild creature ("these guys appeared after I
  loaded save"), and attacking it crashed the game. Such creatures are now removed when a world
  loads (also from saves you already have), the game no longer crashes on any creature that lacks
  that data, and the partner's creature no longer leaves a new herd in the world (and in every
  save) each time it appears. Test: `coop_creature_e84.py` (suite `creature_e84`).

## [0.7.2.2] - 2026-10-25

**GOG 2016 build (`922af7c7`):** the fixes of 0.7.2.2 that need new game addresses are not in it (Alt+Shift+Enter, the hatchling growing up, the pack, the Cell bites, meat and spin): on GOG 2016 they switch themselves off, the rest works. Use the GOG 2024 or Steam build for them (BUG-0108).

Fixes from a player report (two brothers playing the Cell and the Creature stage). 0.7.2.2 plays
together with 0.7.x (the network protocol did not change), but the fixes need both players on
0.7.2.2: host and guest share the work of kills, meat and editors.

### Fixed
- **Cell: the host's creatures no longer spin on the guest's screen, and the guest can kill them.**
  A creature now faces the same way for both players (it kept turning on the guest, between the
  host and the guest), so its mouth and spikes are where they are for the host. The guest's
  killing bite and bites with a mouth that eats chunks now reach the host (before, the guest could
  wound a creature but never finish it). Test: `coop_cell_spin.py` (suite `cell_spin`).
- **Cell: both players see the meat of a kill, and a chunk is eaten once.** When the guest killed a
  creature, its meat appeared only on the guest's screen for a moment and the host's creature just
  vanished; now the kill happens on the host with the game's own death and meat, which both see. A
  creature the host kills also dies on the guest's screen (before it stayed there as if alive). Food
  from a chunk both eat at the same moment counts once. Test: `coop_cell_meat.py` (suite `cell_meat`).
- **Joining sends the game the host plays now:** a guest that joined a host who had started a new game
  could be put into an older game of the host (the host had to delete it). Every game of a galaxy is
  in the same save folder, and a planet named with letters outside English (for example in Cyrillic)
  was not found, so another planet of that folder went out. Planet names in any letters now work on
  both sides, the host always names the planet it plays (saving again if its file is not written
  yet), and the guest never loads another planet instead.
- **Editors in the Cell and the Creature stage** (player report): a guest can call a mate in the Cell
  stage and evolve its own cell (its mate was removed by the pool sync at once); after the host's
  editor the guest no longer crashes and sees the host's new cell or creature right away (a new
  creation was sent once without its records: the guest's game faulted building the host's cell, or
  showed its own body for the host until the next send); the host's mating call starts one vote,
  not a second one that ran on in the editor; a rejoin applies the creations again (writing their
  files failed while the game had them open); after the own cell editor the new cell stays the own
  one; the guest's own creature editor after the vote opens once its world has loaded (opened right
  after the start-of-Creature world arrived, it came up without parts or buttons and the guest was
  stuck in it). Test: `coop_editor_desync.py` (suite `editor_desync`).
- **Crash reports:** the minidump of a crash came out empty on some systems and then the archive was
  not made; now the report, the archive and the mark for the next start come first, the minidump
  (of the crashed thread) last, and the archive is made again with it.

## [0.7.2.1] - 2026-10-24

Finding problems: crash reports ready to send, kept logs, the version in the game. 0.7.2.1 plays
together with 0.7.0-0.7.2 (the network protocol did not change).

### Finding problems
- **Crash reports, ready to send:** when the game crashes, freezes for 30 s or closes right after an
  error, SporeCoop packs `mods\logs\SporeCoop-report-<date-time>.zip` by itself (the crash report:
  what crashed, where, the call chain, the co-op session, other overlays and mods; a minidump; the
  logs; the settings), and the next start of the game tells the player its name.
- **Logs are kept:** the logs of the last 10 runs stay in `mods\logs\previous\` (restarting the game
  after a crash used to overwrite the crash's log).
- **"Report a problem"** in the co-op window (F9) packs everything into one file to send,
  `mods\logs\SporeCoop-report-<date-time>.zip` (the report, this run's and the last runs' logs, the
  newest crash reports with minidumps, the mod settings with the last joined address hidden), and
  opens its folder with the file selected.
- **The version in the game:** under the Co-op item of the main menu and at the bottom of the co-op
  window (with the game build: GOG 2024, Steam, ...).
- The log starts with the environment: Windows or Wine, memory and the 4GB flag, the graphics card,
  and other programs that hook the game (Steam / Discord / NVIDIA overlays, RivaTuner, ReShade, ModAPI).
- A fault inside SporeCoop's own code is told in the game once, with where the report is.
- SporeKit 0.3.4: `env`, `report`, `crash.test` console commands; mod API `kit_version`, `build_name`,
  `diag_report`, `diag_context`, `logs_dir`, event `SK_EV_FAULT` (docs/02-modkit.md 2.7).
- Tests: `diag_check.py` (suite `diag`), `coop_creature_death.py` (dying alone and skipping the
  respawn cutscene, a player report that did not reproduce) with the `coop.team die` test command.

## [0.7.2] - 2026-10-24

**No Co-op item on Windows with the Steam overlay** ([issue #4](https://github.com/WoodyWizard/SporeCoop/issues/4)).
The mod loaded, but after the menu came up SporeKit got no frames from the game: another overlay
(most likely the Steam overlay while Steam is online) took over the game's `Present` call, which
is where SporeKit's frame begins. Everything the mod does each frame stopped: no Co-op item in the
menu, F9 did nothing, no network. The log shows it as `WATCHDOG (no frames, ...)` while the game
still draws.

- SporeKit 0.3.3 has a second frame source: the game loop (`App::Canvas::Tick`). When `Present`
  has not reached SporeKit for 2 s while the game window has the focus and is not minimized, the
  frames come from the game loop, and back from `Present` when it returns. The log says
  `frames: Present has not reached SporeKit ...`. In that mode the mod's on-screen labels (names
  above players, notes drawn over the picture) are off; the menu item, the co-op window, F9 and
  the whole co-op work.
- Tested on Windows 11 with the Steam version (offline mode) and `[sporekit] frames=loop`, which
  ignores `Present` the way such an overlay does: the Co-op item appears, F9 opens the window, and a
  Steam guest in that mode played with a GOG 2024 host in the Creature stage (world transfer,
  puppets, NPC damage through the host, shared DNA), no faults. In the normal mode loads of saves
  (Creature, Space) and stage changes never switched to the game loop. Not tested with the Steam
  overlay online (the case of the issue): please report how it goes.
- First test of the Steam version on Windows 11 (0.7.1 and 0.7.2): every feature on, Steam and GOG
  players together.
- `sporekit.ini`: `background_mode` was under `[mods]` in the template (no effect when uncommented);
  new `frames=auto|loop`. Console: `frames.source [auto|loop]`; `info` names the frame source.
- `tools/tests/coop_frames_loop.py` (smoke): co-op with the guest's frames from the game loop.

## [0.7.1] - 2026-10-24

**The Steam version works.** Steam's `SporeApp.exe` (since its October 2024 update) is the GOG 2024
game wrapped in Steam's DRM: the game code is encrypted in the file and unpacked when the game
starts, so SporeCoop found no addresses for it and turned co-op off ("no symbol database for this
SporeApp.exe build", [issue #4](https://github.com/WoodyWizard/SporeCoop/issues/4)). Now SporeKit
recognises the exe by its data, waits for the unpacked code, checks that it is exactly the GOG 2024
code and then uses the GOG 2024 addresses. Steam and GOG players can play together.

- Tested on Linux with Steam (offline mode) and Proton: every feature on, a Steam guest joined a GOG
  2024 host in the Creature stage (world transfer, own creature, the host's NPCs), no faults. Not
  tested yet on Windows.
- Install as for GOG: into the Steam game's `SporebinEP1` (`SporeCoopSetup.exe` and `install.bat`
  now name the Steam build). 0.7.0 and 0.7.1 can play together (the network protocol did not change).
- SporeKit 0.3.2: `data_sha256` / `text_sha256` in symbol files, the late boot for packed exes,
  `[sporekit] defer_symbols=1` for tests; `tools/exe_info.py` prints both hashes.

## [0.7.0] - 2026-10-23

"A galaxy together": the Space stage becomes a game of two (to four) rulers of one galaxy who see
each other, help each other, trade and finish the game together. Everything is on the new
**Space** page of the co-op window (F9 in the Space stage, the "Space >" button).

**0.7 cannot play with 0.6.x** (the network protocol changed): every player needs 0.7.0.

**0.7.x is the last version for the old GOG 2016 build** (`SporeApp.exe` `922af7c7…`). From 0.8 only
the current GOG build (the 2024 update, `dc04aee5…`, the code of the March 2017 patch that Spore
ModAPI also targets) is supported: update the game through GOG.

### Space: new
- **Partners on the galaxy map**: a name tag in the partner's colour on their star (or on their
  ship while they fly in the galaxy view), an arrow at the screen edge when they are out of view;
  a click on the tag flies you there. The Space page lists where everybody is ("Bob: at Fibucius
  [Fly there]").
- **Your own territories**: the stars with a partner's own colonies get a ring in the partner's
  colour, and the Space page lists them one by one with "Fly there".
- **Partner colonies as an allied empire**: a partner's colonies founded after you joined exist in
  your galaxy too, as the cities of "Alice's empire", an ally you have already met. You can fly
  there, land at their city, and fight off a raid on that colony in your own game: winning it
  counts as defended in the owner's game. The mirrored empire never reaches your save.
- **Tool gifts**: give charges of consumable tools (bombs, terraforming charges, the colony tool,
  monoliths, colony boosters and turrets, fireworks ...) to a partner. Permanent tools (weapons,
  drives) stay with their owner.
- **Trade between players**: at a star with a partner's colony, sell spice to it for twice the
  market value (an export bonus paid by the galaxy into the shared budget, up to 30 units per
  colony every 10 minutes); the spice arrives in the partner's cargo.
- **Co-op contracts**: every 10 minutes the host's game offers a job made for two: a **pirate
  armada** that attacks one of the host's colonies only while two ships of the crew are there
  (two waves of tougher raiders), or a **joint survey** of 2-3 nearby stars that the whole crew
  has to visit together. Money and a tool for everybody in the crew.
- **Shared diplomacy**: the players are one people for the NPC empires. A first contact, a gift,
  a mission, a trade route, an attack, an alliance, a war or a peace by one player changes every
  player's galaxy the same way, with a notice. The host's relation table keeps all copies equal.
- **The galactic core together**: partners are told when someone reaches the Grox zone or the
  core, and can fly to a partner who is there. The core waits until everybody in Space has
  arrived (or "Enter now"); then everybody sees the ending and gets the Staff of Life. A partner
  who was not there gets the gift too, also when joining later.
- **Rivals mode** (a host option): every player becomes a separate empire with an own budget (the
  shared money is split; switching back adds them up). Players can propose alliances, declare war
  and make peace on the Space page; at war, ships really damage each other (with the game's own
  death and respawn), and an enemy never repairs your ship.

### Fixes
- A guest who joined (or a host who loaded) in the first ~16-26 s after the galaxy menu came up
  could be stuck without a HUD in every stage: the menu's intro cinematic was left playing by the
  world load and took every click. The mod now ends it.
- The jump to a partner (and every co-op jump) into a star system nobody had visited arrived
  without planets and without first contact. It now travels like a player through the galaxy view:
  planets load, empires meet you.
- Two games generated different planets for the same unvisited star (rarer now, see known issues).
- A jump to an id that is not a star of the galaxy crashed the game (GetStarRecord).
- The Space page and the jump buttons handle many rows (pages with "<" and ">").
- Rescue on a planet: a partner flying over your disabled ship at another zoom height could not
  repair it (the distance was measured in 3D, and a ship's height on a planet is its zoom). The
  repair distance is now measured along the ground.
- A click on the main menu's **Co-op** item while the galaxy menu's intro plays (about 16-30 s
  after the menu appears) did nothing: the mod now skips the intro (like Esc) and opens the window.
- LAN discovery asks 20 ports (it found hosts on ports 47810-47819 only).

### Testing
- New two-game tests for every feature (`coop_space_map`, `_allies`, `_trade`, `_contracts`,
  `_diplomacy`, `_finale`, `_rivalry`, `_jump`, `_guest_ui`, `_page`), all with real clicks on the
  Space page, on both supported builds (GOG 2016 lanes and the new GOG 2024 lanes 9 and 10 under
  Wine). All fixtures were made anew for the GOG 2024 install, plus `space_empire` (drive,
  colonies, empire contacts).
- `tools/re_lint.py` checks every symbol the code uses against every supported build.
- Release gate: the full suite (45 tests) on 6 lanes, three GOG 2024 and three GOG 2016: 43 of
  45, and the two others (`space_rivalry`, `space_puppet`: the GOG 2024 landing delay after a
  load, now retried by the tests) passed 4 of 4 on GOG 2024 lanes afterwards.

### Known issues
- On GOG 2024, zooming in to land on a planet can do nothing for up to ~80 s right after a world
  load; then it works.
- Two games can still generate different planets for a star nobody visited (rarely).
- While a game panel that waits for OK is open (for example the badge points after a raid), the
  co-op window gets no clicks: press Enter or OK first.
- Details and more: [docs/known-issues.md](docs/known-issues.md).


## [0.6.2] - 2026-10-23

Builds with the same code as a supported one, and a list of where SporeCoop has been tested.
0.6.0, 0.6.1 and 0.6.2 can play together (the network protocol did not change); all players need
the same game build.

### Where SporeCoop has been tested

| Game build | System | Tested |
|---|---|---|
| GOG 2016 (`SporeApp.exe` SHA-256 `922af7c7…`) | Linux, Wine / Bottles | Yes: developed on it; every stage, 2-4 players, the stability runs of 0.6.0 |
| GOG 2024, the current GOG download (`dc04aee5…`) | Windows 11 | Yes (0.6.1): every stage as host + guest, two game instances on one PC |
| GOG 2024 with a changed header (same code) | Windows 11 | Only with a modified copy of the GOG 2024 exe (0.6.2) |
| GOG 2016 | Windows | Not tested (0.6.0 and older could not work on Windows, fixed in 0.6.1) |
| GOG 2024 | Linux, Wine | Not tested |
| Steam, EA app / Origin, disc | any | Not tested: co-op stays off unless the exe's code matches a build above |
| Two different PCs over the internet or a VPN | Windows | Not tested with 0.6.1+ on Windows |

The same list, kept up to date: [INSTALL.md, section 2](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/INSTALL.md#where-sporecoop-has-been-tested).
Tried another build? An [issue](https://github.com/WoodyWizard/SporeCoop/issues) with
`mods\logs\sporekit.log` (it names the exe's `sha256` and `code_sha256`) helps.

### Game builds
- A `SporeApp.exe` that differs from a supported build only in the PE header, the resources or a
  signature now gets that build's addresses: symbol files carry a `code_sha256` (the code and
  data sections and their addresses, `tools/exe_info.py`), and SporeKit uses it when no file
  names the exact exe. Such a player counts as that build when joining. Tested with a modified
  copy of the GOG 2024 exe (loaded at another base, joined a GOG 2024 host); a copy with one
  changed code byte is still refused.
- SporeCoopSetup tells such a build apart ("same code as the GOG 2024 build").
- INSTALL.md lists which game builds and systems SporeCoop has been tested on.
- SporeKit 0.3.1: `SkHost::symbols_build`.

## [0.6.1] - 2026-10-23

Support for the current GOG build of Spore, and a fix that made the mod work on Windows at all.
Tested on Windows 11 with the GOG 2024 build: host and guest (two game instances on one PC) played
every stage: cell, creature, tribe, civilization and space (joining, world transfer, puppets,
NPC damage through the host, shared DNA / money / food, civ purchases, buildings and orders, tribe
orders, ship damage, saving), with no faults.

If you installed 0.6.0 on the current GOG build, the Co-op item was missing and
`mods\logs\sporekit.log` said "no symbol database for this SporeApp.exe build". Install 0.6.1 with
`SporeCoopSetup.exe` or `install.bat` (the in-game update cannot start there, because the mod was
off). 0.6.0 and 0.6.1 can play together (the network protocol did not change), but all players
need the same game build.

### The current GOG build and Windows
- The current GOG download of the SPORE Collection (the 2024 update, `SporeApp.exe` 24 895 536
  bytes, SHA-256 `dc04aee5…`) is supported: it has its own symbol files
  (`march2017_dc04aee5.sym`, `overrides_dc04aee5.sym`). Before, SporeKit found no symbols for it
  and the mod turned itself off. Players of one game still need the same build.
- Windows: every game address was off by the exe's relocation when Windows loaded the exe at
  another base (ASLR, e.g. 0x410000). SporeKit now reads the exe's preferred base from the file,
  not from the header in memory, which Windows rewrites. Wine does not move the exe.
- The last hard-coded game addresses in the mod (vehicle, citizen, tree and drawable vtables, the
  civ growth and city planner return addresses, the allocator) are symbols now.
- `tools/build_windows.sh` builds the DLLs on Windows (Git Bash + llvm-mingw, no make).

## [0.6.0] - 2026-10-23

Installer, updates from GitHub, and a full stability campaign: bots played every stage for hours,
4-player sessions with rejoins, long chaos runs and bad networks. About 40 bugs found and fixed;
the numbers are in [docs/stability-report.md](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/stability-report.md).

All players need 0.6.0 (the network protocol changed; 0.5.0 cannot join).

### Install and update
- `SporeCoopSetup.exe`: finds the game, tells whether the build is the tested one, installs,
  updates and uninstalls with one button; downloads the newest release from GitHub (or uses the
  update pack next to it, offline).
- Updates in the game: SporeCoop checks this repository's releases at the start; the Co-op window
  shows an Update button; files are checked against the release's SHA-256 sums and installed for
  the next start (`[update] check=0` in `mods\coop.ini` turns the check off).
- Releases also carry `SporeCoop-<version>.pack` (the update) and `SporeCoopSetup.exe`.

### Crashes and freezes fixed
- A guest loading the host's world could crash in the galaxy menu's planet view, or come up on a
  planet without its height map (ground 6 m low, animals falling through). Loads now always run
  outside the game's frame.
- A guest could hang in the loading screen for good when it left to the main menu during an
  evolution vote (a save written while the editor opened); saves and editors now wait for each
  other. The host's own save no longer breaks when it leaves the game while a guest joins.
- Tribe: a rare fault when the stage was set up right after a load.
- Space: a fault when the respawn caption ended after the ship had left the planet; the host could
  crash when the game removed a partner's ship.
- Civilization: a guest could crash and freeze on a vehicle the game had removed.
- Creature: a guest fault in the creature event handler.

### Sync fixes
- Busy Tribe and Civilization planets (24+ citizens, many vehicles) no longer lose their state on
  guests: snapshots were larger than one packet and dropped every time.
- Animals stand where the host has them on every guest (some proxies were never updated).
- Cell: the host no longer destroys cells nobody ate; mirrored cells no longer fly away; the
  partner's cell no longer blinks.
- Creature and Tribe: killed animals no longer fly into the sky.
- Civilization: NPC cities, captures, ruins, spice claims and new cities match on every machine;
  money from derricks is no longer counted twice.
- Creature: a guest's kill pays DNA; guests keep the animals while the host's game is paused;
  goal cards no longer call species extinct.

### Gameplay fixes
- The host no longer leaves the game by itself: the mod used to answer "Do you want to save your
  game?" for 30 s after each save. Only the "game saved" box is confirmed now.
- Cell: the host's creatures hunt every player, not only the host.
- Creature: guests can befriend animals and make alliances; when the host goes to the main menu,
  guests are told and play on; name labels hide under menus.
- Tribe: guests can gather from fruit trees; gifted members can no longer be ordered by the giver;
  a knocked-out chief is replaced.
- Space: a disabled guest ship can be repaired in real fights; partners' ships no longer fire on
  their own.

### Testing
- Bots that play each stage through real input (`tools/tests/play_*.py`), 4-player sessions
  (`coop_multi.py`), longer chaos runs, regression tests for every fix; tests run on an invisible
  display. See [docs/06-testing.md](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/06-testing.md).

### Known issues
See [docs/known-issues.md](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/known-issues.md). The ones players can meet: the
host's capture cinematic in Civilization pauses everybody until the host presses OK; in Cell a
guest far from the host swims in an empty pool; the guest's social game in Creature is simplified.

## [0.5.0] - 2026-10-23

The first public release: co-op in every stage of Spore, with a shared world, everybody's own
creations and mechanics that only work together.

Tested with the GOG "SPORE Collection" build (`SporebinEP1\SporeApp.exe`, SHA-256 `922af7c7…`).
Install: [docs/INSTALL.md](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/INSTALL.md) - extract the zip into `SporebinEP1`, run
`install.bat`. All players need this same version.

### Playing together
- **Co-op** item in Spore's main menu: host or join (LAN discovery, address, VPN), lobby with
  players, stage, ping, readiness and chat; **F9** in game. Notifications slide in as native panels.
- One world in every stage: the host simulates, guests mirror it and act through the host; the
  host's world is sent to guests and loaded automatically, including after evolving.
- Evolution by vote: everybody presses *I'm ready* before the editor or the next stage.
- Own creations: every player plays their own creature, cell and ship from *My Creations*.

### Stages
- **Cell: Symbiosis:** shared tide pool and food; a knocked-out cell is revived by a partner
  right next to it, otherwise it respawns small next to the partner.
- **Creature: Pack:** joint hunting +25 %, the pack saves a dying player, healing near a partner.
- **Tribe: Chiefs:** members split between players, a chief per player with an aura, pincer
  attacks +50 %, duet performances, healer food, epic creatures at the village, gifts of members.
- **Civilization: Governors:** own cities and vehicles, military / economic / religious roles,
  joint sieges, city alarms with beacons, superweapons by vote, trade and gifts between players.
- **Space: Squadron:** shared enemies, rescue of a disabled ship, jump to a partner's star, raid
  alerts, mission reward tools for partners, terraforming together, spice gifts.

### Fixed in this release
- Loading a world while the Space stage ran crashed the game (every guest rejoin in Space); loads
  now leave to the galaxy menu first.
- The host's "game saved" box could stay open and pause the host.
- The Co-op menu item could hang the game after several returns to the galaxy menu.
- Cell teleports and respawns landed metres away.
- World transfer is about 3× faster (128-packet acknowledgement window).

### Known issues
See [docs/known-issues.md](https://github.com/WoodyWizard/SporeCoop/blob/main/docs/known-issues.md): a rejoin over a very lossy connection can take
long; the guest's *Done* button in its own editor does nothing (*Cancel* works).

## [0.2.0] - 2026-10-21 (not published)

Co-op presence in every game mode: other players visible in Cell, Creature, Tribe, Civilization,
Space and Adventures, shared DNA, food and money, host world transfer.
