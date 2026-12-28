# 6. Testing

> Running the tests in parallel (lanes, `tools/lab.py`, warm resets, chaos bot, bad network):
> [10-dev-pipeline.md](10-dev-pipeline.md). This page covers the single-lane basics.

## 6.1 Environment

* The game is installed in the Bottles bottle **Games** (runner `caffe-10.0`, DXVK); the Spore registry entries are already there.
* Launch: `tools/spore.sh run [-p profile] [-i N]` → `bottles-cli run -b Games -e .../SporeApp.exe -- <args>`.
  Game arguments go after `--`. Bottles filters environment variables, so settings are passed
  as command-line switches (`-sporekit-profile:test`, `-sporekit-instance:2`).
* Build: llvm-mingw (`~/.local/opt/llvm-mingw-*/bin/i686-w64-mingw32-clang++`), `make`.

## 6.2 Profiles - tests don't touch your saves

`-sporekit-profile:<name>` redirects Spore's user data to
`AppData/Roaming/SporeKit-<name>/Spore`. `spore.sh run -p test` creates the profile from a copy of
your settings, but with a 1440×1080 window and no tutorials or hints. Instance `-i 2` uses the
`inst2` profile automatically. A fixture with a Creature stage save:

```bash
tools/spore.sh fixture save creature test       # capture
tools/spore.sh fixture restore creature inst2   # put into another profile
python3 tools/tests/load_game.py -i 2           # load it via the menu
```

Fixtures for other modes (`out/fixtures/*.tgz`) are made like this:

```bash
python3 tools/tests/new_stage_game.py <cell|creature|tribe|civ|space>  # new game via stage selection
python3 tools/tests/new_stage_game.py civ --npc-cities 3  # civ with cities of other nations
python3 tools/tests/space_setup.py      # space: new game, skip tutorial, leave the planet, save
tools/sporectl.py coop.save             # save (same as the menu button)
tools/spore.sh fixture save <name> test
tools/sporectl.py coop.load Game0 Planet   # load a profile save directly from the menu
```

`new_stage_game.py --name NAME` types the planet name in the last wizard step (`text` sends WM_CHAR,
so any letters: "Земля"). In the galaxy menu the discs of saved games are drawn with a dashed cyan
ring, free ones with a solid yellow ring; the slot windows of `coop.ui tree` do not tell them apart,
and their order changes after a planet card was opened (`--slot 0` is free in a fresh start with the
`creature` fixture). The creature wizard of GOG 2024 is the tribe one (a diet card opens the
Sporepedia: a creature, confirm, theme, difficulty, name). `SPORE_TUTORIALS=1 spore.sh run ...` starts a
test profile with tutorials and hints on, like a player's first game (default off).
`new_stage_game.py` wants a test profile without saves (empty `Games` folder) and the 1440x1080
window: it finds a free planet slot by itself (each slot ring of the galaxy menu has a 48x48 UI
window with id 0x02E5A4A8 in `coop.ui tree`; `--slot N` picks the N-th, `--slot X,Y` a point),
hovers before clicking and checks that "Choose A Stage" opened. The wizard after it clicks fixed
points; a run that ends with "FAILED: still GalaxyGameEntry" can simply be repeated.
The caption window "Choose A Stage" exists (and has its own visible bit) while the chooser is
closed; only its parents tell: closed `fl=0x2` at an off-screen rect, open `fl=0x3`. Until
2026-10-23 the check looked for the caption alone, so a first click that did nothing (a fresh
profile right after the galaxy intro) passed it and the wizard clicked into the void (two runs of
two failed); now every window of the `coop.ui find` chain must be visible.

The fixtures (tools/tests/fixtures.py lists planet and checked facts; tests take the planet from
there, never hard-code it: a fixture made anew gets a random planet name). All but `creature` were
made anew on 2026-10-23 (the old ones were lost with the game folder), on lanes 7/8 (GOG 2016 build):

| Fixture | Planet | What it has | Made by |
|---|---|---|---|
| `creature` | Game0/Scalinus | the host's red species at its nest (recovered from lane 1's test profile, so a few minutes played) | (old) |
| `cell` | Game0/Cadian | a new Cell game, ~330 cells in the pool, food 0, no weapon | `new_stage_game.py cell` |
| `tribe` | Game0/Zorispe | the player tribe (3 members) and one NPC tribe (it appears ~40 s after the intro caption, which is confirmed) | `new_stage_game.py tribe`, OK the caption, wait for `coop.tribe` to list 2 tribes |
| `civ` | Game0/Arigine | the player city only, intro text dismissed | `new_stage_game.py civ`, click 1410 1044 |
| `civ_npc` | Game0/Tavael | the player city (with its free vehicle) and three cities of other nations (nearest about 430 m away, the planet radius is about 500), intro text dismissed, $3000 | `new_stage_game.py civ --npc-cities 3` |
| `space` | Game0/Madas | in the home system (PlanetID 00460035), first mission ("Fly to planet Vulpica", P02460035, then scan the wreck there), $100 000, no interstellar drive | `space_setup.py` |
| `space_empire` | Game0/Madas | `space` + drive, $1 100 000, two colonies with spice, contact with two NPC empires (6.15) | `make_fixture.py space space_empire --cmd ...` (6.15) |

After each: `coop.save`, Enter on the "game saved" box, `spore.sh fixture save <name> test`. Both
players' creations (`creations-host.package` / `creations-guest.package`, the host's 11 creatures, the
guest's newest one is the Kirgle with the white bow of coop_guest_editor.py) were recovered on
2026-10-23 from lane 8's test profiles: they were byte copies made by `restore_creations` at the last
cold start (host and guest written in the same millisecond); the game later rewrites a loaded
package (same creations, ~150 bytes of the index differ), so other lanes had a different md5.

A new Civilization game has no other cities at first: they appear one by one when the player has
claimed spice and has money, after a timer (docs/re/civ.md "NPC cities"; about 18 minutes of play
in one test). `--npc-cities N` calls `cCitySimulator::AppearNextCity` N times instead.

Test runs don't get in the way of whoever is at the computer:
* **muted**: `prepare_profile` sets `AudioMuteAll true` and `AudioMasterVolume 0` in test
  profiles (the player's sound settings and PipeWire are left alone: PipeWire would remember
  the mute by application name and apply it to normal play too);
* **invisible**: `spore.sh run` starts the test games on a headless GNOME Shell
  (`tools/headless.sh up`: its own D-Bus session and runtime, config and state folders, a 5760x3240
  virtual monitor; its Xwayland display is passed to Bottles). Nothing appears on the user's
  desktop and the games keep drawing at 30 fps. SporeKit places each window in its own cell of a
  grid that fills the screen (`[sporekit] test_monitor = grid`: two 5760x3240 monitors, 8x3 cells, so
  every instance of lanes 1-8 has its own; a covered game window lags). Keep 5760x3240 per monitor:
  on 5760x4320 Wine offers no 1440x1080 and the games come up at 1920x1080 (fixed click coordinates
  then miss). `headless.sh` takes the display from its live Xwayland, never from a log: a stale
  display once made Bottles fall back to the user's desktop. The bus of the headless session must get
  its runtime folder too (env before dbus-run-session): its document portal otherwise mounts on the real
  /run/user/$UID/doc and unmounts it when stopped, and Bottles fails with "Can't find source path
  .../doc/by-app/com.usebottles.bottles" (fix: `systemctl --user restart xdg-document-portal`). Do not move test
  windows to a hidden workspace of the real desktop: GNOME sends them no frame callbacks, DXVK waits
  and the game stops at frame 1. `SPORE_HEADLESS=0` shows the games on the desktop (then SporeKit
  moves them to a non-primary monitor: `test_monitor = auto|primary|off`). `tools/headless.sh down`
  stops the headless shell. Sharing the real runtime folder with it would unmount the Flatpak
  document portal, so it never does.

* The test profiles' caches by key: a creation key a guest profile ever built (the host's "Judge"
  29020CC4, sent by `coop_creature_desync.py`) left its `creaturedata` in the guest's
  Pollination.package and a baked model in its graphics cache; the guest builds that body for the key
  whatever its own records hold (docs/re/creature.md 15). A test of "another creation under the same
  key" takes a key the guest never had (`coop_nest_species.py`: 290229B9).

## 6.3 Development loop

```bash
make && tools/spore.sh deploy
tools/spore.sh run -p test
python3 tools/tests/load_game.py                 # up to the Creature stage
make coop && tools/spore.sh deploy && tools/sporectl.py mod.reload coop
tools/sporectl.py shot                           # look at the screen
tools/sporectl.py exc                            # caught exceptions (address + symbol)
tools/sporectl.py hangdump                       # main thread stack to the log (hung before BUG-0050)
tools/sporectl.py stack.here 300 all            # main thread call chain, read ON the main thread
tools/sporectl.py stack.scan 300                 # exe return addresses on the main stack, no suspend
tools/spore.sh logs                              # tail of sporekit.log
```

New symbols in `data/symbols/*.sym` reach a running game only with `sym.reload` before the
`mod.reload coop` (mods resolve their symbols when they load; without it `H->sym` returns 0). A
`mod.reload coop` ends the co-op session (both sides show `offline`): to look at a two-player state
again, start the pair anew (`twoinst.start`, ~40 s). Cell stage: `coop.pool prey [r]` on the host
lists the NPCs within r m of a player with the game's own prey / threat answers for each player
(docs/re/cell.md 9), `coop.pool prey 30 sum` only the totals (play_cell.py samples them). `coop.pool realbite [r | c<key>]`
bites the nearest creature (or that one) through the game's Bite 0xE7B0A0 (DamageCell, or
BreakOrSwallow when lethal), as a bite event does; on a guest `coop.pool mirrorfix 0` turns the
2026-10-24 mirror fixes off (no facing correction, chunk and lethal bites stay local: the 0.7.2
guest) to show the difference in one session (`coop_cell_spin.py --without-fix` must fail).
`coop.pool` prints `cell_contacts: creature_pairs=… bite_events=…` (collision pairs of the own
cell with creatures, Bite calls of the own cell), on the host `own_bites` / `own_hits` /
`own_chunks`, on the guest `soft_turns`, `chunks_sent`, `chunks_taken`, `breaks_sent`.
Kills and meat (docs/re/cell.md 11, `coop_cell_meat.py`): `coop.pool kill [c<key>|-] [hit]` (one
bite through Bite, or DamageCell only; call it about once a second: a bitten cell is not hurt again
at once), `coop.pool meat` (all meat cells, `l…` = a guest's own), `coop.pool loot` (host: cells of
the last loot drops with age and position), `coop.pool eat <key>` (the game's EatFood on a cell: the
Karke fixture's cell is a herbivore, its mouth does not take meat; `coop.pool diet` prints the carnivore /
herbivore flags of the own cell and the partners'), `coop.pool swimto <key> [tp]`;
counters `npc_deaths`, `loot_calls`, `loot_cells`, `kills_in`, `eats_late` (host), `mirror_kills`,
`kills_sent`, `death_replays`, `loot_skipped` (guest). Loot cells are not kept alive: teleporting the
players away removes them (eat right after a kill). `play_cell.py` run warm right after other cell tests can fail its "partner
cell is not replaced" check: `puppet_new` / revive counters are per game run, not reset by a warm
reset (seen 2026-10-24: 4-6 after coop_cell.py's knockouts and two warm rejoins, 0 when cold).

## 6.4 Test levels

| Level | What | How |
|---|---|---|
| Unit (Linux) | serialization, reliable delivery under 30% loss, localhost session, rejoin through a relay with the goodbye lost, a world-sized transfer over a netem-like awful link, interpolation, fakepeer interoperability | `make test` (`fakepeer_check.py` adds about 5 s) |
| In-game loopback | a puppet mirrors your own avatar | `sporectl coop.echo on 6 0.3` |
| Protocol | host in the game + a fake Python guest (GOG 2024 build) | `python3 -I tools/fakepeer.py 127.0.0.1:47810 --mode circle --build dc04aee5` |
| Integration | two game instances on one machine, host/join, world transfer | `python3 tools/tests/coop_two_instances.py` |
| Cell co-op | shared pool, knockouts and voluntary leave; sampled mirror cells disappear while the guest's avatar remains in the pool | `python3 tools/lab.py run cell_coop --retry 0` |
| Space trade | a tool gift by a real click on the F9 Space page (Antimatter Bomb: 5 of 12 charges, a new tool for the guest), no room (the guest at 97/99 keeps 2, 3 come back), a spice sale to the guest's home colony from the roster (both games' shared money +10 x price, the spice moves from the host's cargo to the guest's), faults; rivals mode reported as untested without space_rivalry; about 1 min after the 45 s cold start | `coop_space_trade.py` |
| Creature desync | the players' order of 2026-10-25 from the `creature` fixture, the guest without own creations: the host's pack gets a companion of a species only the host has (`coop.npc spawn 29020CC4` + `coop.npc recruit <id>`), both evolve through the vote (real "I'm ready", a body drag, "done"), both games are killed, the host loads its save, the guest joins again; after the editors and after the reload: the guest builds the companion, mirrors no NPC the host does not have, sees the host's kill, the host shows the guest's edited creature (fails on 0.7.2.2: companion "pending" (unknown species), 22 living copies after the editors) | `coop_creature_desync.py` (~2.5 min, cold start) |
| Nest species | the guest's My Creations get its Kirgle also under the key of the host's TigerHorse (290229B9; the guest restarted with that package), the host spawns an NPC of it (`coop.npc spawn`), sets its species record (`coop.social record`), saves and sends the world again: the guest builds the NPC from the host's records (`coop.creations bem <key>` on both, before and after the world went again), the host's record reaches the guest under the NPC's key and the host's (fails on 0.7.2.3: the guest's own body) | `coop_nest_species.py` (~4 min, cold start) |
| New game join | the host has an old game (fixture `creature`), starts a new one with a typed planet name ("Земля"; `--stage creature`, `--name`), hosts; the guest joins from its menu and must play the new planet (before the 0.7.2.1 fix: the guest got no game or an old one) | `coop_join_new_game.py` (~5 min, cold start) |
| New players eat in a new Cell game | both profiles without saves or creations, the host starts a new Cell game through the stage wizard (`--diet herb|carn`: the leaf or the meat card, `new_stage_game.py --diet`), the guest joins from its menu (`--early`: during the stage intro); both play with the `play_cell.py` bots, then each swims to 6 cells of its diet (`coop.pool swimto`): its own game eats them (own points up) and the cell is gone (or shrunk) on both; `--apart N` lets the guest swim away from the host (food on its screen more than 50 m away, BUG-0174), `--far-probe N` then lets the far guest swim into food N times (its game eats it, the host applies the meal, the far food is the host's); suite `cell_far_guest`, cell.partner_tiles off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-004115-fix-w9-cell-food:cell_far_guest) | `coop_cell_new_game.py` (BUG-0279, ~8 min, cold start) |
| Modes | any mode from a fixture: guest joins from the menu, receives and loads the world, both puppets, movement | `coop_mode.py --fixture <cell\|tribe\|civ\|space> --planet GameN/Planet`, `coop_mode.py --adventure` |
| Bad network | the guest leaves and joins again (even rounds lose the goodbye), timings of handshake, world transfer and reload | `SPORE_NET=awful python3 tools/tests/coop_rejoin_net.py --rounds 4` |
| Rejoins and loads | the guest leaves and joins again many times, the host world is loaded again through the galaxy menu, both fault logs (`exc`) checked after every round; `--reshare a:b` sends the world again during the load, `--race a:b` rejoins at random moments, `--menu a:b [--clicks]` joins from the galaxy menu, `--local-load a:b --cold` loads a save right after the menu came up in fresh games (the planet-texture fault of docs/re/space.md 8.3: 4 of 17 such loads faulted before the fix); `--stop` ends at the first fault | `python3 tools/tests/coop_rejoin_loop.py --rounds 30 [--reshare 0:2.5]` |
| Manual | real game over the network | two PCs / VPN, package from `tools/package.sh` |

`cell_coop` enables the voluntary-leave fix by default. Run with `SPORE_CELL_LEAVE_FIX=0`
to reproduce the old behavior using the same test; the mirror-removal check should fail. The
test restores the default afterward. Run `cell_meat` and `cell_spin` too when checking warm
resets after this test, since they start by leaving the previous session.
`fakepeer.py` defaults to protocol 7 and the GOG 2024 build fingerprint (`dc04aee5`). Use
`--build 922af7c7` for a GOG 2016 host, and `--protocol 6` for a protocol 6 host. The protocol
and build must each match the host. When the protocol changes, check the message formats before
updating the tool.
It returns an error if no welcome arrives before the run ends. A real host may save and send its
world on join; fakepeer does not load the world or implement the stage-specific messages. Its
movement uses a sphere and is not suitable for testing the Cell stage's two-dimensional pool.

## 6.5 Startup speed

The two-instance test is ready for checks in about 40 s (it used to take about 90):
* both instances start right away (2 s apart), without waiting for the first one;
* instead of long frame-count waits after loading, a readiness check plus a 4 s pause;
* the host's "game saved" box (the host saves before sending the world) is confirmed by the
  mod once it is visible (docs/08-ui.md); `twoinst` also presses Enter when the host's frames
  stall. A box left open pauses the host's game without stopping its frames: the host's cell
  does not move (coop_cell checks that no box is left);
* over LAN/localhost the world is sent with a large window (600 messages in flight at ping
  < 40 ms, 4 MB socket buffers): 3.8 MB in ~2.5 s instead of 7.5 s.

The game caps itself at 30 frames per second (33 ms per frame, `App::FrameLimit_ptr`).
`[sporekit] test_frame_ms` speeds up menu frames in test instances, `frame_ms` does so everywhere;
console: `frame.limit <ms>|auto`. Off by default: cell physics is tuned for 30 fps
(at 130 fps the player's cell drifts on its own), and UI tests wait in frames.

### Sync accuracy

`tools/tests/coop_sync.py` compares, in every phase, the position and rotation of each
synchronized object on the host and on the guest (command `coop.sync`: players, animals, cells,
citizens, vehicles, ships). It first waits until neither game's time is paused
(`cGameTimeManager +0x48` bit 0, read through the console): the GOG 2024 guest keeps its game time
paused for ~7 s after its world load in the tribe stage (black screen, no citizen `Update`, ~23 fps;
the 2016 guest is already running when `start()` returns; both builds pause ~5 s in the creature
stage). Each round reads the host twice 0.15 s apart, then the guest, then the host again; a guest
pose counts as right when the host had it within that 0.15 s window (`LAG_WINDOW`: the 0.10 s
interpolation delay plus one 20 Hz snapshot interval), i.e. its position is compared with the host's
path and its facing with the host's turn over the window. The guest shows remote objects that late
on purpose; a desync (wrong pose, stuck or drifting object) is far from the whole path and still
fails. The old measure (no window, lag included) is printed as `raw p90`.

Measured 2026-10-24 on the new fixtures (p90 windowed / raw), GOG 2024 lane 10 (3 runs) and GOG 2016
lane 3: cells 0.00 m; cell players 0.01 m, 0.3-0.9° (raw 0.22-0.30 m, 16.5-21.5°: the host's cell
turns every 4th round and the guest shows the turn ~0.1 s late, so one sample in eight sits at
~20°, enough for the old p90 of two players to fail on both builds); creature NPCs 0.3-0.6 m, players
0.4-0.9 m; tribe animals 0.4-0.8 m, citizens 0.4-0.6 m; civ vehicle 0.1-2.0 m, 0.9-5.8° (raw up to
2.0 m, 29°: the fixture has one vehicle, it turns in place when the test reverses it); ships
0.3-2.0 m (raw 1-11 m).

`tools/tests/coop_npc_multi.py` (4 players from two lanes, nobody moves, ~4 min) checks the NPC
sync of every guest over 40 s (p90 of the living NPCs <= 1.5 m; typical 0.25-0.45 m), that each
guest's avatar stands at the host's height for it, and that no game caught a fault. A guest whose
planet loaded without its height map (docs/re/space.md 8.2) fails the height check with about -6 m
and its NPCs at 6-9 m. `coop_multi.py` (chaos) samples one moment per minute, so a fight or a
rejoin can push a single round over its 3 m limit; read its per-round `n p90` lines.

`coop.npc herds` (creature stage) prints the planet radius (the avatar's |pos|), every herd made by
the mod (`ours=1`) and every game herd whose home is below 0.8 x that radius, with nest, enabled,
target, members, home and its |home|, territory radius and whether the herd's land point is
computed (`land_cached`); then the members of nestless herds (`puppet=0` in a herd of ours is a
puppet the mod lost). `coop_editor_strays.py` (two evolutions, ~6 min) reads it: homes of our herds
on the surface, no puppet left over (docs/re/creature.md 10). `coop.status` "strays: pending
removed" counts the left-over puppets removed after an editor.

`coop.npc untuned` lists the living creatures without archetype tuning (+0xE84) with species, herd,
the herd's archetype and nest, `ours` for puppets and proxies (`creatures [species]`: all of them);
`coop.npc archless` the herds without an archetype (ours); `coop.npc attackmsg <id>` (host) posts
the game's attack message for the host avatar and host NPC `id` (it reaches
CreatureStageEventHandler); `coop.npc strays off|on` switches the removal of saved strays
(docs/re/creature.md 12). `coop_creature_e84.py` (~4 min, cold): saves with the guest's puppet,
**restarts both games** (only then the puppet comes back from the save: a load in the same process
does not bring it back), loads that save, attacks the restored creature (the old code crashed at
0xD48634, 3 of 3 runs), switches the removal on, lets the guest join and rejoin. The games are
killed and started again inside the test, so `twoinst._monitors` are stopped and `twoinst.watch`
restarted around it. Screenshots and other files from a Bottles game cannot be written to /tmp
(the sandbox does not see it): use `twoinst.shot` (out/laneN/shots).

## 6.6 Known Wine quirks

* **Flatpak document portal.** Every Bottles launch bind-mounts `/run/user/<uid>/doc/by-app/com.usebottles.bottles`
  (FUSE of `xdg-document-portal`). It vanishes now and then while many Bottles sandboxes exit at once (seen every 10–20 min during lab runs on 2026-10-22; systemd then shows the portal restarted), and every start fails with
  `bwrap: Can't find source path …` in `out/run.<inst>.log`. `systemctl --user restart xdg-document-portal`
  brings it back; `tools/lab.py` checks it before every test and retries such starts (not counted as flaky).

* MinHook must not freeze threads (`VirtualProtect` may hang).
* In the second process of the same wineserver, blocking sockets/`select()` and starting new threads
  sometimes hang - the console runs on non-blocking sockets in a single thread.
* Spore stops rendering without focus; test runs enable SporeKit's "background mode".
* **A window on a hidden workspace is minimized.** Mutter marks every X11 window on a workspace that
  is not shown as iconic, and Wine then minimizes it (`WM_SYSCOMMAND SC_MINIMIZE`, `IsIconic` = 1).
  A minimized Spore draws nothing: `App::Canvas::Tick` (0x848260) calls the canvas's IsMinimized
  (vtable +0x5C, `IsIconic(GetAncestor(hwnd, 3))`) and sleeps 200 ms per tick, so a test game on
  the agent-ws `sporecoop` workspace stalled at frame 1 to 70 (watchdog "no frames", main thread in
  `Canvas::Tick`, 2026-10-22). Background mode ignores `SC_MINIMIZE` now (log line "minimize
  ignored"); hooking `IsIconic` alone was not enough (the main thread then spun in the message loop).
* **Exiting one instance kills all instances in the bottle** (that's how launching through
  bottles-cli behaves). So tests restart both instances together: the guest first, then the host.
* **Stack of a frozen game.** `stack` and `hangdump` suspend the main thread; under Wine that hung
  the console for good (2026-10-22). When frames stop but the console still answers `game.mode`,
  the main thread is pumping messages in some nested loop: `stack.here 300 all` runs on the main
  thread itself and lists every return address from its own frame up (modules and offsets; coop.dll
  offsets: `llvm-symbolizer --obj=build/coop.dll 0x1000_0000+offset`). `stack.scan` reads the stack
  from the TEB without suspending (stale values mixed in). Filter exe values to real return
  addresses (a call instruction before them) - UTF-16 text looks like code addresses. `winedbg`
  attach from `flatpak enter <wineserver pid>` failed with error 5.
* A hung Wine process can be left half-dead (a zombie leader with live threads)
  and keep holding UDP port 47810. `spore.sh kill` finishes such processes off with `SIGKILL`.

## 6.7 Reading console output in tests

* Tests parse `coop.status` with regular expressions that span lines, e.g. coop_cell / coop_creations
  / coop_vote expect the `puppet pos=… species=…` line **right after** the `remote <id> '<name>'`
  line. New per-remote lines go after the puppet line (the `together <id> <0|1>` line that
  `twoinst` waits for is the last line of each remote's block). On 2026-10-22 a `together` line
  inserted between them made coop_cell report "sync samples taken: samples 0" on every run while the
  partner cell was there and exact - it looked like a missing puppet / timing bug.
* `coop_cell.py` reads `coop.pool` keys with `re.search(key + '=(-?\d+)')` (no word boundary): a new
  field whose name ends in an old key (`own_food=` before `food=`) is read instead of it. On
  2026-10-23 that turned "shared food progress" into "0 -> 0"; the field is `own_points=` now.
* Cross-check before hunting a "missing puppet": the `remote … puppet=<ptr>` value, and in the cell
  stage `local_gameplay_cells` (counts every foreground cell except the own avatar) = mirrors + 1
  when the partner's cell exists.
* A real missing partner (`partner_dist=-1` on the guest, no puppet, bites and food still work)
  was the host's "game saved" box left open (fixed 2026-10-22): look at the host screenshot
  first. A host that "moves" 0.00 m in the sync samples is paused the same way.

## 6.8 Editors in tests

* `coop_vote.py` and `coop_guest_editor.py` open the creature editor through the evolution vote
  (`coop.vote editor`). In the 1440x1080 test window "done" is at `click 1416 1062`, cancel at
  `click 1376 1062`.
* The fixture's DNA is 0, so a test cannot add parts. An edit that costs nothing: drag a part that
  is already on the creature (`drag 1110 480 1060 420` moves the bow of the guest's Kirgle); the
  undo button lights up. An edited creature is saved to My Creations under a new key when the
  editor is left with done (one `Editor_Save` 0x577650 after the thumbnail state machine).
* When "done" seems to do nothing, probe the exit chain (docs/re/creations.md 7):
  `probe 0x5DF4B0` (button), `probe 0x57AAA0` (finish state), `probe 0x4F3C80` (the blocking error
  bit, first argument), `probe 0x58A350` (leaving). `coop.vote` prints `own editor` and how often
  the part-list error was waived.
* Leaving the editor after the host has evolved: the guest is in the stage for ~2 s, then goes to
  the galaxy menu and loads the host's world (~5 s); its own body is set 3 s after that.
* `coop_editor_desync.py` (~6 min, cold) gets into the editors the players' way, from the `cell`
  fixture with a guest **without own creations** (`twoinst.start(..., guest_creations=False)`):
  * Cell: `coop.pool mate button` shows the mating-call button (what collecting a part does), a click
    on it (721, 1018) calls the mate, `coop.pool mate` prints the mate, its distance and its screen
    point; clicking at it swims there and the editor opens on contact (both at the same level: food
    added by hand or a co-op respawn as a small cell can leave them at different levels, then nothing
    happens). Free cell edit: drag the second eye from (866, 540) to (980, 552) with `button` /
    `move` (a plain `drag` is too fast for the editors), then the species name field asks for a name
    on the first save (`click 720 1055`, `click 720 810`, `text <name>`), done (1416, 1058), cancel
    (1383, 1062).
  * After the host's editor the guest reloads the host's world (~4-10 s after it got the host's new
    cell) and its cell may hatch (`coop.uistate input_lock=1`, `coop.pool cine=1`, 5-10 s): the heart
    takes no click then and `coop.pool mate` stays `mate=00000000`. Part 4 waits for that reload and
    for the HUD before each press, and calls again when the mate is gone (BUG-0411; `--old-wait`, the
    old 5 s pause, fails about every second run).
  * End of the Cell stage: `coop.pool food 1000`, the cinematic (~20 s) ends with the caption
    "Congratulations! You're on the path to sentience!" (check 1410, 1048); the button under the
    portrait (1396, 1063, 'History' before) opens the evolution history, its check (1415, 1055) starts
    the Creature stage. The game is in Creature mode with the legless creature first; the first creature
    editor comes as a request inside the stage (the vote). Legs: hold the button on the first leg of the
    palette (275, 300) and move to (1000, 560) in steps; the editor mirrors it (65 of 115 DNA).
  * The old code failed it (2 of 2): the guest's mate vanished, the guest's game faulted at
    0xE83EC8 when the host's new cell arrived (and hung). The second vote after the host's mating call
    is a race (one run of two). It also checks that the guest's own creature editor shows its
    interface (`coop.ui tree 4` > 15 windows; a stuck one had 2-15), since a quick "I'm ready" right
    after the Creature world arrived left the guest in an editor without parts or buttons.
* `coop_cell_leave.py` (suite `cell_leave`, ~4 min cold) takes the same end-of-Cell path with the
  guest mirroring the host's pool (~380 mirrors), then the host closes the session (`coop.leave`
  on the host sends BYE: the guest runs the same disconnected callback as on a timeout; killing one
  game would kill both games of the lane's bottle). The old code kept ~80 mirrors in the Creature
  stage and faulted once at session end in `modes::cell_at` (coop.dll, caught by the SporeKit
  handler under Wine: `exc` shows `total faults: 1`, the game runs on; on Windows it was a crash).

## 6.9 Captions that wait for the player

* Some cinematics stop with a caption and a green check button and wait for OK as long as it
  takes, e.g. the Space death caption ("...you return to your homeworld") and the respawn caption
  ("We've built you a new ship..."). The ship respawns only after OK. Tests press it with
  `key enter` (works on an unfocused window in background mode); `coop.space hp` shows `cine=1`
  while the death caption is up and `movie=1` while any cinematic runs. A test that waits for a
  respawn without pressing OK waits forever (that was the "respawn never came" of
  `coop_space_play.py`, 2026-10-22; see docs/re/space.md 7.2.1).
* `movie=1` that never goes away (no HUD, Enter does nothing, clicks lost) right after a join was
  the galaxy menu's intro cinematic GGE_Intro carried into the stage by a load from the menu
  (docs/re/space.md 7.9, fixed in world.cpp). The mod ends it now; `coop.status` prints "cinematic
  <id> playing (menu intro)" while it runs and "menu intro ended N" after. The intro starts ~16 s
  after the menu appears and runs ~10 s, so a test that joins or loads in that window meets it:
  `twoinst.start(fixture, join_in_intro=True)` starts the guest once the host is in its world and
  joins at the start of the guest's intro (deterministic; `coop_space_guest_ui.py`, ~1 min to ready,
  1.5 min in all). A host that loaded before the intro gets it in Space ~17 s after its menu (ended
  by the mod after 1 s).
* `space` fixture, Vulpica (P02460035, the open first mission "scan the wreck"): landing there shows
  ~5 tutorial captions ("Something is showing up on the ship's radar...", `movie=1`, a next arrow
  at the bottom right) on each game, and while they are up the mouse wheel does nothing, so the
  ship cannot take off. `coop_space_puppet.py` failed rounds 2-4 that way whenever its random
  planet pick was Vulpica (lab 20261023-224651, lane 8: both ships stayed on the planet, the mod was
  fine). `Player.take_off()` now confirms captions (`captions()`, Enter) before zooming out, and
  the puppet test lands on a fixed planet per round (P01, Vulpica, P03, home).
* GOG 2024 lanes: for up to ~80 s after the load, zooming in at the home planet does not land
  (measured on lane 10: the first zoom that landed came 50 s after `start()` returned, also with the
  intro fix disabled; not investigated further). `coop_space_rescue.py` retries the first landing
  for 150 s. The 2024 lanes run at ~66-69 fps, the 2016 lanes at ~31 fps: `wait.frames N` waits half
  as long on 2024.
* The galaxy menu drops every click while its intro plays (~16-26 s after the menu came up) and
  for ~2-3 s after it (docs/re/space.md 7.9). On GOG 2024 `wait.frames 700` after the menu is ~10 s,
  so `coop_ui.py` clicked "Co-op" inside the intro and the host's window never opened (lab
  20261023-225702). The mod now skips the intro (Escape) when Co-op is clicked during it and opens
  the window 3 s after; `coop_ui.py` clicks the host's item while the intro plays on purpose (checks
  "clicked during the menu intro", "the menu intro was skipped") and the guest's 4 s after its intro.
  It types the lane's port before Host: the port field shows the lane install's saved `host_port`
  (mods/coop.ini, 47810 on lane 2 because the lane was copied from lane 1), and hosting failed with
  "bind() failed on port 47810" whenever lane 1 hosted at the same time (lab runs).
* Ships on a planet fly at the height of their own zoom (docs/re/space.md 7.10): two bots that landed
  with different numbers of zoom-ins are 100-450 m apart in height, and a partner far above is not on
  the screen at all. `coop.space dist` prints `repair <m>` (the ground distance) and `alt <m>`;
  `Player.match_height()` zooms toward it step by step (one notch is ~15-30 m on GOG 2024, ~45 m on
  GOG 2016) and `Player.rescue()` stops inside 40 m of ground distance. With the screen distance
  alone (< 25 px) the host flew past the disabled guest or orbited it 60-150 m away.
  `coop_space_rescue.py` zooms the guest out 6 notches in round 1 so the rescue is always tested at
  different heights (it failed every time with the old 3D repair distance: lane 1, GOG 2024).
* The player's ship in a star system can not be moved away from a test: writing its position or
  calling the locomotive SetPosition is undone at once (the ship stays near the camera target);
  to test "nobody near", `coop.space repairdist 0` sets the repair range to 0.

## 6.10 Playing bots

* `tools/tests/play_cell.py [--minutes 10] [--seed N]`: host and guest play the Cell stage through
  real input (hold the mouse and steer with `button x y down` / `move` / `button up`, clicks,
  W/A/S/D) and measure sync, shared food, knockouts, revives and damage; results and the bugs it
  found: docs/stability/cell.md. Its eyes: `coop.pool see` (kind, size ratio, distance, screen
  position of what is on screen); `coop.pool why` lists who removed mirrors on a guest.
* A cinematic in the cell stage sets `cine=1` in `coop.pool`: the level-up zoom ends by itself
  (~1-2 s), captions wait for the green check (bottom right) or Enter.
* A 10-minute session takes ~11 minutes with the start; the bot reaches 300-650 food (alone: ~270).

## 6.11 Bots that play through real input (play_creature.py)

* `tools/tests/play_creature.py --minutes 10 [--seed N]`: host and guest play the Creature stage in
  two threads (walk, WASD, right-drag to look around, hunt NPCs found with `coop.targets all`,
  joint hunts, social, eating, pause menu, F9 window with chat, zoom; the guest once exits to the
  main menu). Measurements and findings: docs/stability/creature.md.
* Clicking menus: `tools/tests/uifind.py` (`shown(con, caption)`, `press(con, caption, expect)`)
  finds a window by caption with `coop.ui find` and adds up the parents' rectangles (each is
  relative to its parent; flag 0x1 = visible). A menu stays "visible" under a dialog it opened:
  `press` waits for what the click should open, it does not wait for the button to go away.
* The F9 window: hold F9 for ~0.25 s (`key 0x78 down`, `up`): the mod polls the key state, a tap
  is missed. `coop.uistate` prints every widget with its rectangle. Typing into the chat line: click
  it, wait ~0.5 s (the edit takes the focus a frame or two later), then `text "..."`.
* Ability keys: the stance buttons above the ability bar are at `(W/2 - 30, H - 82)` (social) and
  `(W/2 + 43, H - 82)` (combat); keys 1..4 use the current stance's abilities (docs/re/creature.md 1).
* Player sync in play: standing players match within 1.5 m (p90 ~0.6 m), moving ones trail by the
  interpolation and walking delay (median ~0.5 s); in fights a partner's puppet snaps at 4 m.
  coop.sync's 1.5 m limit for players is for walking (coop_sync.py), not for fights.
* Social games of a guest (`coop_creature_social.py`): social stance, a click on the mirrored NPC
  (`coop.social` shows `engaged=<id>`), then hold the ability key (`key 0x31 down`, 0.3 s, `up`):
  the mod polls keys 1-4 and a bare `key 0x31` tap is missed, like F9. `coop.social act <id> [slot]`
  does the same without input; `coop.social species` prints the species table (both machines must
  print the same). A guest idling at a nest gets attacked: the test sets `coop.team hp 1000`.
* The host leaving to the main menu (`coop_exit_menu.py` part 3): "Exit to Main Menu" goes straight
  to the menu when nothing changed since the last save (the world was just saved for the guest), so
  the "Don't Save" dialogs may not come.
* A game that never leaves `LoadGame` (0x1654C08) keeps its frames running: the monitor and
  `Checks.faults()` see no freeze and no fault, and the watchdog writes no stack. Tests that load
  worlds check `game.mode` themselves (`coop_exit_menu.py` part 4 fails after 30 s in LoadGame; a
  normal load leaves it within about 1 s). The race of part 4 (the vote ends on the frame the host
  saves for the guest) is forced by polling the host's log for "back to the world" and sending
  `coop.vote go` right then.
* Several agents on one machine: each one gets its own lane; temp files belong in a folder of
  your own (subagents of one session share the scratchpad folder: another agent's `up.py` there
  started the cell fixture in this lane, 2026-10-23).

* Rivals mode (`coop_space_rivalry.py`, ~6 min on lane 6 after a 45 s start): both land on the
  fixture's home planet, the buttons of the F9 Space page are found by their caption in
  `coop.space rows` (row n = widget `sbtn<n>`) and clicked for real. Real PvP shots: the host flies
  to the guest (`Player.regroup`, < 80 m), palette "combat", key 1, clicks on the guest's point from
  `coop.targets all`; about 1 damage per hit, ~100 hits in 20 s. `coop.space rivalry` prints mode,
  own money, relations, every player's last budget and the hit counters; `coop.space rivalry shoot
  <id> <dmg>` is a hit of the own ship on a player's puppet through the hooked TakeDamage (the lethal
  hit of the test), `pol` the political ids of the puppets (FFFFFFFF = at war). Money is changed with
  `coop.res add money <n>` (local, as if earned; shared again in allies mode).

## 6.12 Space game bots (play_space.py)

* `coop.targets all` lists what a bot can fly to: in a solar system its planets (`obj P/C<PlanetID>`),
  on a planet its cities (`obj T<n>` ours, `X<n>` others), in the galaxy view the stars near the ship
  (`obj S/H<StarID>`), and partners off the screen as `far player <id> x y` (their projected point).
  `coop.space star` prints `active <PlanetID>`, the planet a click sent the ship to (a moon next to a
  planet often takes the click). Inputs per view: docs/re/space.md 9.2.
* The space fixture's ship has no interstellar drive: the galaxy view stays locked. Tests give it
  with `coop.space tool add interstellardrive` (a badge cinematic and a tutorial caption follow:
  confirm them with Enter). `space_empire` (6.15) has it, plus colonies, contacts and money.
* Just after landing, damage to the player's ship is ignored for a few seconds (`coop.space hit`
  and relayed NPC hits alike); wait or retry.
* `coop.space hp` prints `hp <n> max <n> ...` (no `hp=`): a parser that looks for `hp=` gets
  nothing, and `coop.space hit <-1 - x>` then heals the ship (negative damage).
* The tool palette's state (open or closed) is read from a screenshot (tab icons on row H-151 or
  H-51); a blind click on the wrong row fires the selected weapon into the world. Never press Esc
  twice: the second one opens the pause menu.
* The bots run in two threads with their own console connections; the measurement loop uses a
  third pair. Each run prints its seed; `--seed N` replays the same choices (the game itself is not
  deterministic, so the same seed gives a similar, not the same, session).

* Co-op contracts (`coop_space_contracts.py`): `coop.space contracts` prints the state as
  `key=value` (state, crew, wave, ships_left, ships_up, targets, money, tool, rewards ...);
  `contracts period 0` stops the automatic offers, `limit <s>` shortens the time limit of the next
  contracts (the timeout case), `offer armada here` (a raid on the colony the host is at or the
  colony of its star) / `offer survey <n>`, `ships` prints the pointers of the armada's raid ships
  that `coop.fleet list` prints next to the ids `coop.fleet shoot` takes, `notices` the
  last notices of the feature, `money` the empire's money, `tool <hex>` whether a tool is in the
  cargo. The rows of the F9 Space page are `coop.space rows`; row n is the widget `sbtn<n>` of
  `coop.uistate` (a real click: coop_ui.Ui.click). Landing shows tutorial captions and a defended
  raid shows a badge panel: both take the clicks of the co-op window, close the window and press
  Enter first (the test's `captions()`). One run takes ~6 minutes (cold start ~45 s, armada ~90 s,
  survey ~60 s, timeout 25 s), 2026-10-23 on lane 3.

### Shared diplomacy (coop_space_diplomacy.py)
* `coop.space diplomacy list` (the empires with a name, events or a state; `list all` every one,
  60 lines at most), `near [n]` (the NPC empires nearest to the home star: `home=<StarID>` to fly
  to), `table` (records with events: `rec <pol> flags=<1 war, 2 alliance, 16 met, 32 contacted> rel=..
  <event>=<value>...`; compare two games with it), `log`, `sync`, and the game's own functions:
  `apply <pol> [event] [scale]` (default the gift event), `war|ally|peace|break|contact <pol>`;
  `local ...` does the same without sharing (tests: make the copies differ).
* The test runs on `space_empire`: it checks the fixture's two contacts in both copies, then flies
  to the two nearest empires not met yet; the host's first-contact talk is `coop.space empire
  contact <StarID hex>` (spacecoop.cpp, the same calls as the game's handler, shared by the hooks).
* A cold start under load once left one caught fault on both games at 0x11ECE4F (a null object in
  code called from 0xA0F687, a logger-like routine, outside any diplomacy code); the next cold run
  had none. `ck.faults` counts it because `exc` counts since the process started.
* The test takes ~3.5 min after a cold start of the pair (~45 s): the jumps to two empires' home
  stars take ~5 s each, the rejoin ~15 s. It passed twice in a row on lane 4 (GOG 2016).
* Use an event that stays in the map to make copies differ: CommunicatedMean 0x5F62736 applied by
  hand changed the relation once and left no event, so the tables looked equal again.
* The first contact shows a tutorial caption on the player who made it ("Drake's equation was
  right... open your Communications Panel", with OK) and the caption's input lock drops the clicks
  on the co-op window ("timeout waiting for Space page", lab 20261023-225702 lane 9 and an earlier
  run on lane 2): the test confirms captions (Enter) before its clicks.
* An alliance needs a relation of at least 3: below it the game's own periodic check breaks it in
  either copy (docs/re/space.md 12.5); with one gift the relation was 2.44 and the alliance was gone
  ~1 min later ("after the rejoin the guest is still allied" failed on both builds). The test gives
  a gift worth 3 before the alliance.
* The `diplomacy list` output of all 2120 empires is cut by the console (~16 KB): the command
  shows only the interesting ones.

## 6.12.1 The galaxy map test (coop_space_map.py, ~3.5 min on a cold lane)

* `coop.space map roster [id]` prints the rosters (`own` / `shared` colonies), `map tags` the tags
  drawn in the last frame (box and the projected star point), `map project <star>` a star's pixel,
  `map planets [star]` the stars near the ship with their planet records (tech, spice, nodes),
  `map cost <star>` the game's flight price, `map go <id>` / `map fly <star>` what a click does.
* A colony for the guest: `coop.space tool add placecolony`, land on a planet of the home system
  (Vulpica in the `space` fixture), `coop.space map colonize` (the colony tool's OnHit at the ground
  under the ship, docs/re/space.md 13.3), then confirm the drop's caption with Enter: the colony is
  in the host's roster of the guest ~14 s later. The real aiming refuses every planet of the fixture
  but the home planet ("near spice").
* The tags vanish under the pause menu (Esc in the galaxy view opens it at once) and come back with
  a second Esc.
* Runs (2026-10-23): lane 2 (GOG 2016) passed 6 times in a row, the last with the final code (~3.5 min each). Lane 1 (GOG
  2024) once: rosters, the tags in the galaxy view, hiding under the pause menu and the rejoin
  passed; the guest's part failed: after the drive's badge a caption with letterbox bars stayed on
  the guest for over a minute through Enter (`a cinematic is playing`), so it never picked the
  planet. The test now also clicks the caption's check button (1410, 1048); not run on GOG 2024 since.
* Before the rejoin the host goes back to a star system: a guest that joins while the host is in the
  galaxy view is not "together" with it, `wait_guest_in` times out.

## 6.13 Playing the Tribe stage through real input (play_tribe.py)

Learned while writing the tribe game bot (2026-10-23, docs/stability/tribe.md):
* `drag` and `click` return at once; the game sees the press a few frames later and a drag takes
  ~15 frames: read the selection (`coop.tribe` `sel=1`) ~1.2 s after a `drag`, not right away.
* Selection boxes are screen rectangles around `coop.targets` points (the feet): a box from
  `y-55` to `y+25`, `x±35` catches a walking member; boxes that start on the HUD (the roster at
  the right edge, x > ~1375, the bottom bar y > ~950) do nothing.
* `coop.targets objs` lists everything on screen: `member <id> <owner>`, `obj t<id>` (citizens of
  every tribe), `n<id>` (animals), `tree` (fruit trees), `o2C9CC91` (small food plants),
  `hut<i>[p]` (huts, `p` = the player tribe), `tribe<i>[p]` (tribe centres, also off screen),
  `fruittree` / `tree` (planet trees with / without fruit left), `o<noun>` for the rest.
* **Hover before a right-click on an object**: the game picks the object under the cursor once per
  frame; `click` jumps the cursor and presses 3 frames later, which often still hits whatever was
  under the old cursor position (the ground: a walk order). `move x y`, ~0.4 s, then `click x y
  right` picked fruit trees 37 of 40 times (base point, 10 and 20 px above it); without the move
  about 1 in 3. `world_to_screen` also projects points hidden behind hills and the horizon: a
  bot filters targets by the distance column of `coop.targets objs` (metres from the planet point
  under the mouse: `move` the mouse to the middle first), e.g. < 90 m for trees around the village.
  Objects in front (the fire pit, the hut, members) take the click instead: skip targets within
  ~70 px of them.
* Camera: the arrow keys pan (~30 m/s), the wheel zooms, a right-drag rotates. The Home key does
  nothing in the tribe stage and **`H` opens the Spore Guide**, which swallows every later click
  (close it at `click 1338 59`). The minimap is the way to look somewhere: a click there centres
  the view on that spot. `coop.avatar` prints the planet point under the mouse (`pos=`), so 3
  clicks calibrate a linear minimap -> world map (~3.7 m per pixel on Cohrach); one correction
  step lands within 30 m.
* The tribe UI interaction mode: social at `click 725 1030`, attack at `click 795 1030`;
  `coop.status` prints `tribe ui mode=0|1`. The tribe palette at the bottom is locked in the
  fixture ("Conquer or ally with other tribes to progress"): nothing can be bought there.
* `coop.status` prints `tribe last order:` (guest: what it sent, host: what a guest order became
  and why it was rejected) and `tribe last local order: #n` (the host's own orders): a click that
  changes neither gave no order (it missed the target).
* `coop.tribe spawn <n>` (host) adds adults to the player tribe: test setup only.
* `coop.tribe select <id> 1` only sets the member's selected flag: a walk order (`coop.tribe
  walk`, a right-click on the ground) uses it, but a right-click on an object takes the terrain
  cursor's selection set, which only a real click / box fills: such clicks then give no order at
  all. Select by `drag` for real-input tests (play_tribe.py `Game.select_idle`).
* Agents running in parallel share one scratchpad folder: give helper scripts unique names (one
  agent's `reload.sh` was overwritten by another's, which then hot-reloaded the wrong lane).

## 6.14 Game bots in the Civilization stage (play_civ.py)

* Find things on screen with `coop.targets` (`city <host index> <owner> x y`, owner -1 = another
  nation, 253 = shared capital; `vehicle <net id> <owner> x y`), buttons with `coop.ui where <id>`
  (screen rect + enabled) or `coop.ui at <x> <y>` (every window under a point), building plots with
  `coop.civ slots <city>`, any object kind with `coop.civ nouns [noun]` (spice nodes: 403DF5C).
* `coop.targets` / world_to_screen do not know the planet: a point behind it still gets screen
  coordinates. play_civ.py projects with the `coop.cam` view rows and tests the ray against the
  planet sphere itself, and pans with W/A/S/D until the point is in a box (`Player.look_at`).
  Wait until the camera stops before reading screen positions (it glides ~0.5 s after a key).
* A box selection (`drag`) only works on what is on screen right now; a right click on water or
  across the sea gives a land vehicle no order (on the host too: compare host and guest rates, do
  not count it as a lost order). Attacks go through the target city's menu (docs/re/civ.md 9.1).
* A capture caption stops the host's world until Enter (`coop.civ` status `movie=1`).
* Console connections are per thread: a bot thread and the audit must not share a `Console`
  (replies get mixed: a `coop.uistate` answer parsed as `coop.civ`).
* `update_check.py` restores lane 6 to the original game (no loader); `spore.sh deploy` installs
  the loader again in such a lane.
* `update_check.py` (BUG-0211) runs `tools/package.sh` itself, installs that pack offline and offers
  the next version (COOP_VERSION, last part + 1): never a fixed version, it goes stale with the next
  release. One run per lane at a time (flock `SPORE-lab/.update_check-lane<N>.lock`, port 47999 + lane).

## 6.15 The `space_empire` fixture (Space features beyond the tutorial)

Made 2026-10-23 on lane 8 from `space` with one command (the planet and star ids belong to the
`space` fixture's galaxy; after a new `space` fixture pick new ones, see below):

```bash
SPORE_LANE=8 python3 tools/tests/make_fixture.py space space_empire \
  --cmd "coop.space tool add interstellardrive" --cmd "coop.space tool add interstellardrive_upgrade4" \
  --cmd "coop.space tool add energyupgrade5" --cmd "coop.space tool add placecolony" \
  --cmd "cheat moreMoney" \
  --cmd "coop.space empire colony 01460035 25" --cmd "coop.space empire colony 00460014 40" \
  --cmd "coop.space empire contact 0046102D" --cmd "coop.space empire contact 00460038" \
  --cmd "coop.space spice make 20" \
  --cmd "wait.frames 300" --cmd "key enter" --cmd "wait.frames 200" --cmd "key enter" --cmd "wait.frames 200"
```

What it has (checked by the facts in fixtures.py, `coop.space empire` prints it all):
* the ship in the home system (Madas, PlanetID 00460035), the interstellar drive (the galaxy view
  opens), drive upgrade 4, energy upgrade 5, the colony tool (one charge), $1 100 000;
* two colonies besides the home planet: P01460035 (home system) and Gabar P00460014 (the tutorial's
  beacon star, now an own star `H00460014` in `coop.targets all`); after a load they hold 10 and 5
  spice (the game clamps the stored spice at load: 5 per city, the value given is lost), the home
  planet 11; visiting P01460035 shows a generated colony (several cities, a spice geyser);
* first contact with the empires 80001FCC (home star 0046102D, 5.4 galaxy units away) and
  80001F53 (00460038, 5.9), the two nearest NPC empires; no comm screen was seen, no war, no
  alliance, no missions from them;
* 20 spice of the home planet's kind in the cargo (`coop.space spice`).

What it does not have, and why:
* **The tutorial is not done**: the mission is still "scan the wreck" on Vulpica (P02460035).
  The first zoom-out to the galaxy plays the tutorial caption about the beacon (Enter). While the
  mission chain is open, galaxy clicks on stars that are not own stars show a red "Distance: 1 (pc)"
  and the ship does not go there (also with drive upgrade 4); the beacon star and own stars work. ?
  whether this is the tutorial lock or the drive range.
* **Colonies only through `coop.space empire colony`**: with the colony tool the game refused every
  spot on Vulpica ("Colonies must be placed near spice."): unvisited planets have no spice nodes;
  planets far from home get a spice kind (record +0x198) only when generated.
* **Contacts only through `coop.space empire contact`**: first contact the game's way needs a flight
  into the empire's system and a talk on the comm screen; since fix/space-jump `coop.space jumpto
  <StarID>` does that flight (docs/re/space.md 7.3, `coop_space_jump.py` makes two contacts by clicks),
  but the fixture was made before.
* No raids, no missions of other empires, no trade route, no terraforming tools.

New ids for a new `space` fixture: planets of the home system with `coop.targets all` in the
system view (`obj P<PlanetID>`); a planet of another star needs a generated record (a star near
home that the tutorial points at, or one the ship visited); the nearest NPC empires: walk
`cStarManager` +0x150 (docs/re/space.md 9.6).

## 6.16 `coop_space_allies.py` (a partner's colonies as an allied empire)

* Fixture `space`; takes ~7 min on a lane (start 40 s). Runs 2026-10-23: lane 9 (GOG 2024) 6 passes
  in a row with the last code, lane 8 (GOG 2016) 3 passes. The host founds the colony itself with
  `coop.space allies colonize` (record level, a planet of the system it is in) in a free star near
  home (`allies free`; the nearest one, 4587540, is the tutorial's ruined colony: the test takes the
  second). The colony must be founded **after** the guest joined: the guest plays a copy of the
  host's save, so earlier colonies are its own already (shown as `skipped ...: your own star system`).
* `coop.space allies star <StarID>` prints the star record as the guest's game has it (empire id,
  owner name, tech level, each planet's tech level and cCivData pol / cities); `allies empire
  <pol>`, `allies cities` (with distance and screen point of each city), `allies raids` (target,
  state, raider ships), `allies raid <PlanetID> [n]` (the game's `raid -start` on a planet of my
  galaxy), `allies fight [dmg]` (the game's damage on the raiders of my raids on mirror colonies),
  `allies fake <name> <PlanetID>...` (a mirror without a partner), `allies remove|apply|drop`.
* Captions: the fixture's system starts with an intro (the camera orbits the star, cinematic
  manager busy) that only Esc ends; an Esc while landing left the planet view black (HUD only), so
  later captions get Enter only. The interstellar drive's caption needs Enter too.
* A hot reload of coop.dll (`lab.py reload`) while a mirror is applied leaves it in the game with
  the mod no longer knowing it (the next mirror skips that star: "a star system of another empire
  here"): `coop.space allies drop` first, or restart the games.
* The test steers over the city with `allies cities` (distance and screen point; `coop.targets
  all` did not list it in the test runs).
* The guest's trip goes into a system it never visited: there the planet view stayed black after
  the landing in every test run (HUD drawn, the cities without a position: `dist -nan`), the jump bug
  of docs/known-issues.md (fixed on fix/space-jump). The same trip into a system visited before
  shows the colony city (out/shots `allies_city`, manual run). The checks read the game data.

## 6.17 The galactic core (coop_space_finale.py)

* Uses the `space` fixture; both players get the interstellar drive with `coop.space tool add
  interstellardrive`. The host zooms out with the mouse wheel (`wheel 720 540 -5`, ~6 notches),
  `coop.space finale goto near|core` flies like "Fly to" does (galaxy view: the free instant travel
  of SpaceTeleportTo; a system: the Space page jump), the wheel in at the core enters its system,
  a click at (720, 480) flies the ship into the centre and the wheel in opens the core.
* Captions: confirm a caption only after it has been up for ~6 s, alternate Enter and a click on
  the green check (1410, 1048); the core cinematic needs an Enter about every 8 s (scrolling texts)
  and takes ~2 minutes. `coop.space finale` prints ctx / busy / cin (cinematic id, 2F7C7BDA =
  SPG_CenterOfGalaxy), zone (1 far, 2 near, 3 gate), entered / staff / charges.
* The core opens once per save, so every run needs a fresh fixture (a cold start restores it; a
  warm reset reloads the fixture too). A run takes ~8-10 minutes.
* `--alone`: the host presses "Enter now"; the guest is near the core but not at the gate and gets
  Steve's gift by message.
* The wheel in at the core takes ~30 notches: one zoom-out of 5 notches leaves the system, but the
  core's system opened after 9 to 11 wheels of 3 notches (measured 2026-10-28, lanes 4-7). A cap of 10
  failed 3 of 4 runs under load; the test wheels until the system opens (up to 40) and prints the
  counts (BUG-0213).

## 6.18 `coop_space_jump.py`: jumps into unvisited systems

`SPORE_LANE=N python3 tools/tests/coop_space_jump.py` (suite `space_jump`, ~5 min with the start, the
`space_empire` fixture). It picks unvisited stars near home with `coop.space empire near [n]` (the n
nearest NPC empire stars and free stars around the active star, with the contact flags, visited and
planet count, plus a `here` line for the current star) and plays: guest system -> NPC system (planets,
active planet, empire flag 0x20, first contact through the comm by clicks), host follows with the F9
Space page "Jump there", guest lands and jumps from the planet into an empty system, host zooms out
(wheel) and jumps from the galaxy view with the page button, guest jumps from the galaxy view into a
second NPC system (second contact). It checks the loaded planets (`coop.space planets`: all of them,
`coop.targets all` only shows those on the screen), the partner rows ("in another star system" /
"in your system"), the jump counters and no faults, and prints whether both games made the same
PlanetIDs for the new stars (docs/known-issues.md).
* Captions on the way that wait for OK (6.9): SPG_FirstContact_Intercept in the first NPC system (once
  per game), the tutorial's beacon caption on the host's own zoom-out to the galaxy (the jump's own
  galaxy pass skips it, docs/re/space.md 7.3); `settle()` presses Enter while `coop.space hp` says
  `movie=1`.
* The comm clicks (1440x1080): the comm tab above the empire's card at (288, 914), the first answer at
  (720, 725) three times, Goodbye at (424, 882); the contact flag (bit 1) is set at the end of the talk.
* The old jump stays reachable for comparisons: `coop.space jumpto <StarID> force old`.
* After several hot reloads (`lab.py reload`) the co-op session of the running games was gone ("offline",
  seen once 2026-10-23): restart the games for checks on both games.

## 6.18.1 The Steam build (manual, docs/05-re-notes.md 5.1.2)

Not part of the lab: the Steam exe starts only through the Steam client. Procedure (2026-10-24,
passed): install the mod into the Steam game's `SporebinEP1` by hand (INSTALL.md section 5), set
`background_mode=1` in its `mods\sporekit.ini`, `steam steam://rungameid/24720`, `agent-ws assign
<window of steam_app_24720> sporecoop`, a GOG 2024 lane host (lane 2: instance 3, co-op port 47812)
in the creature fixture, then on the Steam game (console instance 1) `cheat coop join
127.0.0.1:47812 Steamy`: the world loads, `coop.avatar` controls the creature, `coop.status` shows the
host's NPC proxies, `exc` 0 faults on both. Remove `background_mode=1` afterwards.

## 6.19 GPU load: a GPU reset took the whole desktop down (2026-10-24)

* With up to 18 test games at once (9 lanes; the GOG 2024 lanes draw ~66 fps, the GOG 2016 ones
  ~31), one game's DXVK submit thread hung the graphics ring of the RX 7900 at 00:18 on
  2026-10-24: kernel `amdgpu: ring gfx_0.0.0 timeout ... Process SporeApp.exe ... thread
  dxvk-submit`, `Illegal opcode in command stream`, the ring and MES resets failed, then a full
  `GPU mode1 reset` with `VRAM is lost`. Every GPU client aborted: the headless test display's
  Xwayland and gnome-shell, and also the user's own GNOME Shell (the session restarted, other
  apps crashed). The mod builds no GPU commands: it is a driver / DXVK fault under load, but the
  test load caused it.
* Rule: at most 6 lanes (12 games) at once on this machine (`tools/lab.py run ... --lanes 6`),
  fewer when the user works on the desktop. `journalctl -k | grep amdgpu` shows such resets;
  `coredumpctl list` the aborted programs.

## 6.20 Fullscreen keys (coop_alt_enter.py)

* The headless test display has two monitors, so Wine reports two D3D9 adapters ([0x1712438] = 2):
  the game's adapter switch (Alt+Shift+Enter) works there as on a two-monitor PC (docs/re/graphics.md).
* `key alt down`, `key enter`, `key alt up` is a real Alt+Enter: the game reads the modifiers with
  GetKeyState, which SporeKit's input hook answers while a key is held. Each toggle is one device
  Reset in the game log ("sporekit: device Reset -> 0x00000000"); fullscreen under the headless
  shell works and keeps 1440x1080. The test reads the renderer's fullscreen flag (IRenderer +0x6C)
  and ends windowed.
* `coop.avatar` prints `ground=` (cPlanetModel::GetHeightAt under the avatar) and `above=` (its
  height over the terrain) in the planet stages. A creature moved under the terrain (set_position 3 m
  down) is back on it within a frame: the game clamps it.

## 6.21 Deaths and respawns in the Creature stage (coop_creature_respawn.py, ~5 min cold)

* `coop.team die` kills the own creature through the game's damage path (TakeDamage, no filter);
  `coop.team hit <dmg>` hits it through the mod's damage filter, so the pack rescue applies (40 %
  health, once a minute per machine) and a second lethal hit kills. The death caption comes ~6 s
  after the hit; `uifind.shown(con, 'You were killed')` is the reliable "dead": after a kill next to
  the nest the health may climb again while the caption waits (mbDead stays 0), so `hp <= 0` is not.
  `key enter` presses OK; the respawn is a hatchling (`coop.avatar` `age=0`, half the health), the
  host's grows up 13-19 s later (its family greets it), the guest's 4 s of simulated time after the
  respawn cinematic (~14 s after the OK; docs/re/creature.md 13).
* Movement is checked with W held 2 s (`key w down` / `key w up`): 5-8 m when the creature has
  control, 0 m while it is a waiting hatchling. Right after the join the first W may do nothing
  (the test tries 3 times).
* ✗ `coop.npc hurt <player> <npc> <dmg>` (a host NPC "hits" a partner's puppet) dealt no damage in
  the game here, also 100000 and on the host's own creature: TakeDamage with that NPC as the
  attacker (55 m away, no fight) took nothing off. It still runs the mod's filter and the rescue,
  which is what `coop_team.py` checks ("guest survived a lethal hit"); the game's damage of that hit
  is not tested there.

## 6.22 Creature tests that stand around (coop_creature_kills.py, 2026-10-25)

* `coop_creature_kills.py` (~2 min after the start): the guest hunts a host NPC with real input
  (`coop.social goto <id>` puts the guest next to the mirror, the combat stance button, a click on
  the target from `coop.targets all`, key 1: ~11 bites for a 7.5 hp Kook), then checks the game's
  death flag of the guest's mirror (`coop.npc creatures <species>` " DEAD", not our "DEAD" of
  `coop.npc list`, which is only our bookkeeping) and the kill counts (`coop.social species`). Then
  the guest stands next to an NPC 45+ m from the host and the test reads that NPC's behaviour-tree
  stimulus slots with `mem.read` (docs/re/creature.md 14.2): works on old builds too (no new
  console command needed), which is how it failed before the fix.
* Long manual sessions: the creature's food runs out after ~10-15 minutes and it loses ~0.05 hp/s
  until "You starved to death! Remember to eat regularly!" (a caption that waits for OK, `key
  enter`); `coop.team hp N` refills the health, not the food. A test that stands still for minutes
  needs a fresh start.
* `tools/lab.py reload` (hot reload of coop.dll) ends the session: host and join again (`cheat coop
  host <port> Alice`, `cheat coop join 127.0.0.1:<port> Bob`; the join re-sends and reloads the
  world on the guest).
* Test helpers (host): `coop.npc epic <player> [dist] [archetype] [species]` (an epic near a
  player's creature; it does not attack the avatar, docs/re/creature.md 14.2), `coop.npc goherd
  <herd> [d]`, `gonpc <id> [d]`, `gopos x y z` (teleport the own avatar), `coop.npc archless all`
  (every herd with archetype and distance), `coop.npc partners on|off`.
* `call` with a `thiscall` that writes through a pointer argument: pass a real buffer; a null (or
  a short `s:` string) made `cTimeOfDay` presets fault and the game stopped drawing for good.

## 6.23 Migration to a new nest (coop_migration.py, ~5 min cold)

* `call Simulator::cCreatureGameData::AddEvolutionPoints cdecl f:250` on the host: the DNA sync
  gives the guest the same total (cPlayer +0x10F0), both play CRG_BrainUpgrade1 (a caption: Enter).
  After the evolution vote and both editors the host plays CRG_SpeciesMigrate; 1000 DNA jumps to
  CRG_BrainUpgrade4 and blocks the vote for a while.
* `coop.status` names the running cinematic by its FNV id (docs/re/creature.md 16 lists them); a
  caption waits for Enter. `call SporeCoop::Player_GetProperty thiscall <player> 0x514A219` is the
  migration state (2 = goal set), `call SporeCoop::CreatureGame_NestHerdFor cdecl 1` the new nest's
  herd, `call SporeCoop::Herd_NestPosition thiscall <herd>` its position;
  `coop.avatar tp x y z` puts the local creature there (walking 380 m is not needed for the claim).
* The world the host sends right after its editor has the guest's creature as a hatchling (no goal,
  no claim): the test saves again after the host's caption (`coop.save`, Enter on the box,
  `coop.share`). `--without-fix` (`coop.npc cinedefer off` on the guest) must fail: 5 faults at
  0xC6AE60 when the guest claims (4 of 4 runs on lane 6, 2026-10-25).
* Starting a cinematic by hand on a guest: `call Simulator::cCinematicManager::PlayCinematic
  thiscall <cm> s:CRG_ClaimNest 1 1 0 0 0` (cm from `call Simulator::cCinematicManager::Get
  cdecl`), ended with `call SporeCoop::cCinematicManager_EndCinematic thiscall <cm>`.

## 6.24 coop_creature_social.py is flaky in its ally phase (2026-10-25)

* Not in suite.py. Runs on 0.7.2.2, 0.7.2.3 and main (2026-10-25, lanes 2-4): 3 OK, 3 FAIL, on
  every version. The failing runs end the ally phase with the Kooks at (4, 2 impressed, 0): one of
  the three social games was refused by the game (`refused=2` in `coop.social`), so the third
  impression never came and "allies on both", "the ally reward was paid once" and the guest's
  ally card fail together. A test timing (the NPC was still busy or out of the social range),
  not a co-op regression. One run also failed "the pause menu is up: the partner's name tag is not
  drawn" once (not seen again).
* 2026-10-28 (fix/w4-tests): a refused game is now played again with the same Kook; still 1 OK of
  4 runs (out/lab/20261028-030521 OK, out/lab/20261028-033546 3 FAIL). In the failing runs a Kook
  died during the ally phase (the Kooks' table went to killed=1) and the species' impressed count
  stayed below the host's `impressed`. Still not in suite.py (BUG-0021).

## editor_strays fails under a full lab load (2026-10-25)
<a id="testing-editor-strays-load"></a>

* `coop_editor_strays.py` failed once in a 32-test run on 6 lanes ("host after evolution 2: no
  puppet left over", two creatures of the guest's species in one herd, puppet=0) and its retry too;
  alone it passed 3 of 3 right after on the same tree (lanes 2-4). Treat a single failure under load
  as flaky until it fails alone.

## Space: forcing freed ships and bad star ids (coop_space_stale.py, 2026-10-27, fix/w1-space)
<a id="testing-space-stale"></a>

* `coop_space_stale.py` (suite `space_stale`, warm, ~3.5 min with the 62 s rescue cooldown):
  BUG-0054, BUG-0092, BUG-0147. `--without-fix` switches the fixes off (`coop.fleet hitfix 0`,
  `coop.space starfix 0`, `coop.space repairfix 0`) and must FAIL; it is not in a suite.
* The one-frame window between the game freeing a ship and `squadron::tick` dropping it cannot be
  hit by timing. `coop.fleet freemirror <id>` (guest) frees the mirror and keeps the pointer listed
  until the next MSG_UFO_DAMAGE; `coop.fleet freepuppet <p>` (host) makes the freed puppet the
  next MSG_UFO_HIT's attacker. `att_freed` in `coop.status` counts attackers handed to TakeDamage
  that are not in the UFO list (where the game is called).
* `coop.space starrec <id>`: the record, the sector size and `read_outside` for one lookup.
## SporeKit freezes: kit_freeze.py (2026-10-28, fix/w1-sporekit)
<a id="testing-kit-freeze"></a>

* `tools/tests/kit_freeze.py` (suite `kit_freeze`, one game, ~4 min): six cases, each forcing the
  condition of a SporeKit freeze or crash with a `kit.test.*` command, then checking that the call
  answers, frames go on and no crash report appears. `--old` switches each case's fix off first
  (`kit.fix stackdump|cheatwait|reentry|hookkeep 0`): every case must FAIL then (the game is
  restarted after a frozen case). `--case stack,cheat` runs some.
* `stack` / `hangdump` (BUG-0050): `kit.test.stackheap` makes the main thread take the CRT heap
  and the process heap (`HeapLock`) and sleep 3 s, then the console thread dumps its stack. Before
  the fix the dump allocated while the main thread was suspended: both threads stopped for good.
  This is likely what "`stack` and `hangdump` hung the console under Wine" (2026-10-22, above) was.
* `cheat` (BUG-0065): `cheat sk shot` etc. go through the game's cheat manager, the same path as
  typing them into Ctrl+Shift+C.
* `logfault` / `excfault` (BUG-0115): a page fault while the thread holds the log's / the exception
  logger's lock; a test vectored handler (the last one) repairs the page after SporeKit's logger
  (the first one) saw the fault.
* `hookchurn` (BUG-0132): a hook on a function of sporekit.dll is made and removed 200 times while
  3 threads call it through a detour that spins before it calls the original.
* Runs (2026-10-27, lane 3): with `--old` all six cases FAIL (stack / hangdump / logfault / excfault:
  no answer and frames stop; cheat: `sk shot` 15 s, `sk wait.frames 2` no answer; hookchurn: a crash
  in the freed trampoline); with the fixes all PASS, the whole test 38 s. A first hookchurn made
  the hook while the threads ran and crashed with the fix too: that is BUG-0202, the gate in
  `hooks_churn_test` keeps it out of this test.
## Freed-pointer tests of the creature stage: host_away_kill, anim_teardown (2026-10-27, fix/w1-creature)
<a id="testing-creature-freed-pointers"></a>

* `coop_host_away_kill.py` (BUG-0082, ~50 s, cold start): the host `coop.menu`, the guest pushes its
  avatar into the kill list (`coop.npc killhold`) and reads `kill_held=` in `coop.npc`; the host
  loads back with `coop.load`. `--without-fix` = `coop.npc killfix off`: FAILS (kill_held 1..5).
* `coop_anim_teardown.py` (BUG-0091, ~130 s): the host sends MSG_ANIM 10x a second
  (`coop.overlay animsend <hex>`) while the guest does 6 rounds of `coop.menu` (11-12 s each);
  `coop.framefix` prints the animations and despawns that met a puppet the game no longer lists.
  `--without-fix` = `coop.framefix 0`: FAILS (15 made in 6 rounds). The host's ability keys
  (`key 0x31` ...) play no animation without a target, so they cannot drive this test.
* Both use a second Console connection to the host from a thread (the main thread talks to it too):
  one `Console` must not be shared between threads.
## Tribe and civ lifetime tests (2026-10-27, fix/w1-tribe-civ)
<a id="testing-tribe-civ-lifetime"></a>

* `coop_civ_reload.py` (suite `civ_reload`, civ_npc, ~1 min cold): alarm, host reload of the same
  planet from a fresh slot while connected, alarm, `coop.leave`; asserts `coop.civ tables`. The
  reload updates `lane_state` (slot) like a warm reset. Its switches civ.boost and civ.world were retired in 0.7.15
  (BUG-1138, their FAIL runs in tools/fix_retired.txt): the test runs PASS-only.
* `coop_tribe_chief_removed.py` (suite `tribe_chief_removed`, tribe, ~1 min): `coop.tribe spawn 4`
  first (the fixture's guest has one adult only, so no second chief otherwise), `drop_chief`, then a
  forced reuse with `stale_chief`. `--nofix` (`coop.tribe fix chiefs 0`) must FAIL.
* `coop_tribe_gameover.py` (suite `tribe_gameover`, tribe, cold ~1.5 min): the caption comes some
  seconds after the last member is out: the test waits 15 s and finds it with `coop.ui find
  "Alas"`. The original fault did not come back on GOG 2024, also with `--nofix`: a regression test,
  not a proof of the fix.
## Core fix switches and the tests that need them (2026-10-28, fix/w1-core)
<a id="testing-core-fix-switches"></a>

* `coop.fix core.<name> off|on` sets the core's fix switches (the old alias command went in 0.7.15, BUG-1138); off
  restores the old behaviour so
  a test can show the bug (`--without-fix` of the tests below sets it): `vote_scope` (BUG-0043),
  `keepalive_ptr` (BUG-0107, used through `coop.exittest old`), `share_reset` (BUG-0140),
  `menu_drop` (BUG-0163), `update_pin` (BUG-0060; it applies to threads the current image starts).
* `make test` also runs the unit tests under AddressSanitizer (`make test-asan`, about 20 s more):
  a freed object used later fails there (BUG-0029). Leak detection is off.
* `coop_vote_stale.py` (two games, ~3 min): a vote from the previous session or stage must not
  run. `coop.vote action` starts an action vote like the superweapon's; `coop.vote` prints
  "actions run N, votes dropped N".
* `coop_leave_during_share.py` (two games, ~2 min): Leave 0.2 s after the share save was posted,
  then `coop.menu`; `coop.status` lists pending shares ("share for N saved, being written").
* `coop_exit_thread.py` (one game, ~1 min): `coop.exittest` ends the game with `ExitProcess(0)`
  without Shutdown; an abort on the way out writes "abort" into mods/logs/coop_exittest.txt. The
  game is gone afterwards (the lane restarts cold).
* `coop_ui_menu_leave.py` (one game, ~1.5 min): `coop.uistate` shows `in_menu=0|1`; the first answer
  after a load from the menu must say `menu_button=no`. Without the fix it said yes for one answer.
* `coop_reload_update.py` (one game, ~1.5 min): a local HTTP server on 47990 + lane holds the update
  check 8 s, `mod.reload coop` meanwhile. Under Wine the new shadow copy of coop.dll loads at the
  old base (the old one is unmapped), so an old thread does not fault: it runs on in the new
  image's identical code. The test therefore asserts the new image logs only its own result.

## Malformed messages from a joined player (coop_net_robust.py, 2026-10-27, fix/w1-net)
<a id="testing-net-robust"></a>

* `coop_net_robust.py` (suite `net_robust`, ~4 min cold) joins two scripted guests (the protocol
  of `tools/fakepeer.py`) to the host of a normal two-game session in the Creature stage. Guest A
  sends malformed and random messages of every type a guest sends; guest B checks what the host
  passes on. The host must keep running without a fault and the real guest must stay in the
  session.
* fakepeer packs every unacknowledged reliable message into one datagram: with more than a few
  dozen in flight the datagram is larger than the host reads and is never acknowledged (the first
  version of the test waited forever). Keep a scripted guest's reliable messages in flight small.
* Joining fake guests makes the host save and share its world (the modal "game saved" box stops
  the host's frames): the test presses Enter while the frames stand still, as `wait_guest_in`.
* The checks themselves (`mods/coop/net/validate.h`) are unit tested in `tests/validate_tests.cpp`
  (`make test`, built with ASan and UBSan).
* Seen on the way (lane 7, a 22-test run of 40 min): `coop_space_contracts.py` failed once with the
  known caught fault at 0x11ECE4F on both games after a cold start, and its retry once in the survey
  ("both at Kaver: surveyed (0/2)": the guest's page still listed Kaver while the host was at Rebel);
  two cold runs right after passed (out/lab/20261027-195928). Treat a single survey failure as flaky.

## Civ and tribe sync tests of wave 2 (2026-10-28, fix/w2-civ)
<a id="testing-civ-tribe-wave2"></a>

All take `--nofix` (the fix switches off) and must FAIL with it; logs of both runs in the tickets.
* `coop_civ_shared.py` (suite `civ_shared`, civ, ~1 min): two parts in one session. Crossing
  spends: the shared money set to 150, `coop.res add money -100` on both games in the same step
  (two threads, one Console each), the lowest money sampled for 2 s. Rejoin: guest `coop.role 1`,
  `coop.leave`, `coop.res add money 40000` offline, `lane.JOIN`; the host's money sampled for 12 s,
  then `coop.role` on both. Switches `coop.res fix reset|floor`, `coop.role fix`.
* `coop_civ_city_join.py` (suite `civ_city_join`, civ_npc, ~1 min): the guest rejoins; when its
  `coop.status` says "receiving world" the host calls `Simulator::cCivExpansion::SpawnNextCity`
  (instant 0, who 0: the hooked path that broadcasts). Cities compared by position (60 m).
* `coop_civ_ai_spawn.py` (suite `civ_ai_spawn`, civ_npc, ~1.5 min): two NPC cities founded on the
  host; each new city's tick buys a first vehicle at once, which is what the guest's own AI did
  too. Reads `coop.civ spawns` and `removed=` on the guest.
* `coop_tribe_ko.py` (suite `tribe_ko`, tribe, ~1.5 min): `coop.tribe pincer <npc> <own> 1000`,
  then `dead=` in the guest's `coop.tribe`. The member did not get up within 60 s in any run.
* Unit tests (`make test`): `test_lobby_roles`, `test_shared_ledger` in tests/net_tests.cpp; build
  them with `-DSPORECOOP_TEST_NOFIX=1` to see them fail on the old logic.
## Netcode wave 2: big messages, rejoin under a reused id (2026-10-28, fix/w2-net)
<a id="testing-net-w2"></a>

* Unit tests (`make test`): `test_big_reliable`, `test_state_after_leave` (three Sessions over
  localhost: the host queues two ~990-byte chunks for C, then B's last state and BYE arrive in one
  host update), `test_velocity_jitter`, `test_interp_latency_rise`, `test_alloc_id`.
  `build/host/net_tests --nofix` runs everything with the `net::g_fix` switches off (and the old
  inline id allocator): exactly these cases fail (12 checks), the older ones still pass.
* `coop_chat_long.py` (suite `chat_long`, warm, ~1 min): the guest sends a 1500-character
  `coop.say`, then a short one; the host's chat (coop.status `chat:` lines) must show both, the
  guest's `pending` stay low and its packets to the host stay ~33/s. `--without-fix`
  (`coop.fix net.big_reliable off` on the guest): neither line arrives, pending 8, 5280 packets/s.
* `coop_creations_rejoin.py` (suite `creations_rejoin`, cold, ~2 min): the guest plays its own
  creature, chooses "the world's own" (`coop.creations choose creature none`), leaves and joins
  again as id 1; the host's puppet of it (`species=` of the puppet) must be the world's species.
  After the rejoin the host shares its world again and the guest reloads it: the puppet first
  appears from the old world and is hidden during the reload, so the test waits 20 s and for
  `together` again before it reads the species. `--without-fix` (`creations_leave 0`,
  `id_reuse 0` on the host): the puppet is the old player's creature.
* Cell sync (fix/w2-cell): `coop_cell_sync.py` (suite `cell_sync`, ~1.5 min cold, two rejoins) and
  `coop_cell_net.py` (suite `cell_net`, runs over `SPORE_NET="delay=250,loss=0.05"`). Both take
  `SPORE_CELL_FIX=0`, which sets `coop.pool fix all 0` on both games (the old behaviour: the run
  that must fail). Pitfalls seen: after `coop.leave` the guest keeps its avatar, so a rejoin looks
  "in" (`wait_guest_in`) before the guest even started loading the host's world again: wait for
  `coop.avatar` to fail first. The avatar's `+0x358` is -1 (no level there): the level line is
  every 50 food points. Over the lossy link the guest's mirror map kept every local index for 20 s
  with the fix (157 rounds with a lost chunk).
## World sharing and updater files (2026-10-28, fix/w2-world)
<a id="testing-world-sharing"></a>

* `win_unit` (`tools/tests/win_unit.py`, ~10 s, no game): `make test-win` builds
  `build/win_tests.exe` (tests/win_tests.cpp + mods/coop/slotfs.cpp + the updater) and runs it
  under Wine in the lane's bottle (`bottles-cli run` of `cmd /c ... > file`: bottles-cli does not
  return the program's output); it works in `%TEMP%\sporecoop-win-tests` of the bottle. Real Win32
  file calls: where a received world goes and how it is written (BUG-0035, BUG-0087, BUG-0105),
  the updater's backups, pending list and duplicate paths (BUG-0114, BUG-0150, BUG-0089).
  `win_unit.py --old` switches every fix off and must FAIL. Wine enforces share modes on a file
  rename (a file opened without sharing cannot be moved: the pending test relies on it) but moves a
  folder that has a file open inside (Windows refuses), so the "file in use" case of a slot write
  only fails on Windows.
* `coop.worldfix [<name> 0|1 | all 0|1 | queue <id>... | autoload 0|1]`: the world sharing fix
  switches `busy_slot`, `slot_match`, `write_check`, `world_reset`, `share_drop_peer`,
  `share_one_save`, `load_in_editor`; `queue` queues shares with a save for those player ids in one
  frame (id 0 = the host itself, a stand-in for a second guest); `autoload` sets
  auto_load_world at runtime. `coop.status` prints "world saves posted N, for shares M, shares
  dropped, loads dropped, loads held" and whether a load is queued.
* `coop.fix core.same_place off|on` (BUG-0130); `coop.status` prints "host elsewhere=0|1, its world's
  messages dropped N, dna pending X".
* `coop_world_queue.py` (two games, ~2.5 min, `--without <names>|all`): one save for two shares,
  a share for a player who is gone, a load queued inside the editor, Leave while the host's world
  waits on the editor. The load-in-editor part without its fix loads from the editor and the
  guest logs ~170 caught faults: run `--without load_in_editor` alone.
* `coop_join_other_world.py` (two games, ~1.5 min, `--without-fix`): a second Creature world for
  the guest is the fixture slot copied with the planet renamed (`Otherworld.spo`): the game loads it
  under that name (another world id, same creatures). Only one fixture per stage exists otherwise.
* The test games' logs from a worktree: `twoinst.Monitor.game_log` derives the game folder from the
  repository root and points into the worktree's parent in a worktree; use the git common dir
  (`coop_rejoin_net.py`, `coop_world_queue.py`).
  Fixed 2026-10-28 (fix/w4-lab, BUG-0068): `lane.game_dir(n)` / `lane.game_log(inst)` give the
  lane's game folder and log from any checkout; twoinst, update_check, diag_check, kit_crash and
  kit_freeze use them.
## NPC ids, deferred puppets, the AI swap, creations after leaving (2026-10-28, fix/w2-creature)
<a id="testing-creature-npc-ids"></a>

* `coop_npc_reuse.py` (BUG-0044 / BUG-0023, ~1.5 min): the host kills an NPC (`coop.npc hosthit`),
  `coop.npc reuse <id>` makes the dead object alive again (a natural pool reuse could not be forced,
  docs/re/creature.md#creature-pool-ids); the guest's mirror of the host's id of that object must
  be alive and of its species in the guest's game (`coop.npc creatures`). Then `coop.npc nextid
  <id in use>` and `coop.npc epic 0 8`: no two NPCs with one id. `--without-fix` = `coop.npc
  reusefix off` + `idfix off`: FAILS (the mirror stays the corpse; id 1 twice).
* `coop_cinematic_puppet.py` (BUG-0066, ~1.5 min): the host plays CRG_ClaimNest (`call
  Simulator::cCinematicManager::PlayCinematic thiscall <cm> s:CRG_ClaimNest 1 1 0 0 0`, the caption
  keeps it running), the guest `coop.creations next creature` (the host builds a new puppet). The
  old puppet must have no host NPC id while it waits. The switch npc.deferpuppet and its toggle were
  retired in 0.7.15 (BUG-1138, FAIL run 20261108-075500:cinematic_puppet): the test runs PASS-only.
* `coop_npc_swap.py` (BUG-0110, ~1.5 min): the guest goes to NPCs far from the host (`coop.social
  goto`) until `ai_swaps` grows, `coop.npc swapfault` makes the next swapped tick skip its restore;
  `[cGameNounManager::Get() + 0x54]` must be the host's avatar again. `--without-fix` = `coop.npc
  swapguard off`: FAILS (the slot stays the puppet, ai_swaps stops).
* `coop_creation_leave.py` (BUG-0055, ~3 min, restarts the guest): the host chooses its TigerHorse,
  the guest gets the Kirgle under that key (`coop_nest_species.restart_guest`), joins and
  `coop.leave`s; `coop.creations bem 290229B9` on the guest must be the Kirgle's after leaving.
  `--without-fix` = `coop.creations worlddrop off`: FAILS (still the host's bem).
* `tests/npc_tests.cpp` (`make test`): the id allocator and the hit table, each with its old
  behaviour (`skip_used` false, `legacy`) checked to show the bug.
## Space wave 2 tests and their switches (2026-10-28, fix/w2-space)
<a id="testing-space-w2"></a>

Each runs on the Space fixture in ~1-3 min (warm) and has `--without-fix`, which must FAIL:

* `coop_space_fleet.py` (suite `space_fleet`): 25 x `coop.fleet spawn 2` on the host (about 20 stay
  listed: 2 chunks), `coop.fleet drop 0 5` on the host, the guest's game must keep the same ship
  objects (BUG-0037, switch `coop.fleet chunkfix 0`); a type 3 ship made on the guest
  (`coop.fleet spawn 3`, the posse) must stay (BUG-0084, `coop.fleet keepposse 0`). Type 2
  raiders fly off after ~30 s: keep the checks short after the spawn.
* `coop_space_trade_refund.py` (suite `space_trade_refund`): `coop.space trade hold 1` (the guest
  leaves gifts unanswered), `trade away 1` (the feature acts as in the galaxy menu: no inventory),
  `trade refundfix 0` (BUG-0058).
* `coop_space_allies_reload.py` (suite `space_allies_reload`, cold, ~5 min): `coop.menu` +
  `coop.load` of the fixture with an `allies fake` mirror; `allies reloadfix 0` (BUG-0038).
  `allies empire <pol>` prints the cEmpire pointer (`at=`), `allies nextpol [bump]` the id counter.
* `coop_space_diplo_mirror.py` (suite `space_diplo_mirror`): `allies detach <name>` turns a mirror
  into a plain empire of that galaxy (no contact, no alliance); `diplomacy mirrorfix 0` (BUG-0071).
* BUG-0141 (unique names) is a unit test in `make test`; `coop.fix core.unique_names off` switches it
  off in game.

## Space wave 3 tests and their switches (2026-10-28, fix/w3-space)
<a id="testing-space-w3"></a>

Each test takes `--without-fix` (switches the fixes off, must FAIL) and runs on the `space` fixture
(~3-6 min each on lane 6, GOG 2024):

* `coop_space_map_input.py` (`space_map_input`): `coop.space fpu` after 3 empire contacts
  (BUG-0126, switch `coop.space fpufix`), the jump notice (BUG-0072, `jumpfix`), `coop.space map go`
  while disabled (BUG-0063, `map teleportfix`; `coop.space disable 0|1`, `coop.space energy [v]`),
  the physical left button over a tag without a window message (`key 0x01 down/up`: `key 1` is the
  '1' key) and the message alone (`coop.space map postclick x y`) (BUG-0090, BUG-0145, `map clickfix`).
* `coop_space_seed_thread.py` (`space_seed_thread`): `coop.space namesheld <ms>` holds the name
  counter on another thread during the guest's generation (BUG-0123, `seedfix`). Stars from
  `empire near` with `visited=0 planets=0` only.
* `coop_space_defenders.py` (`space_defenders`): `coop.fleet spawn 6 own` on the guest,
  `coop.fleet impostor 1` / `puppet 1` on the host (BUG-0111, `coop.fleet typefix`). Do not give a
  ship an invalid model key in a test: every mirror of it costs a caught fault in
  cPlanetGfx_Create+0x8F0.
* `coop_space_armada_return.py` (`space_armada_return`): `coop.space takeoff` leaves the colony
  during the wave (the wheel did nothing then), `coop.space contracts raids` lists the raid
  missions on it (BUG-0046, `contracts wavefix`).
* Unit tests (`make test`, tests/space_tests.cpp): the jump target with 3 players (BUG-0072) and
  the aborted-raid set (BUG-0136, `coop.space allies abortedfix`).
## Wave 3 Cell, rescue and save tests (2026-10-28, fix/w3-cell)
<a id="testing-w3-cell"></a>

Each has an environment switch that turns its fix off; that run must FAIL:

* `coop_cell_guest_bite.py` (suite `cell_guest_bite`, Cell fixture, ~1 min warm,
  `SPORE_CELL_FIX=0`: `coop.pool fix guestbite 0`): the guest bites one NPC (`coop.pool kill c<key>
  hit`) after the host gives it hp 60 and then the species' "won't attack the player" flag or its own
  +0x111 (`coop.pool npcflag c<key> hp|spare|invuln`); the host's hp of it must not drop, as for the
  host's own bite. NPCs flee after a bite: both players `swimto <key> tp` before each one. BUG-0078.
* `coop_cell_rescue.py` (suite `cell_rescue`, ~1 min, `SPORE_CELL_FIX=0`: `fix rescue 0`): the guest
  knocked out (`coop.pool hurt 1 50` on the host), then `coop.pool selfhit 250` on the host: the
  game's death (`dying=1`), not a knockout. BUG-0131.
* `coop_space_helper.py` (suite `space_helper`, Space fixture, ~1 min, `SPORE_SPACE_FIX=0`:
  `coop.space helperfix 0`): the guest's ship disabled by `coop.space hit`, then a lethal hit on the
  host's ship: destroyed (state 2), not disabled. The frozen-partner part (a state over 3 s old)
  is not tested. BUG-0131.
* `coop_save_hygiene.py` (suite `save_hygiene`, cold, ~1.5 min, `SPORE_SAVE_FIX=0`:
  `coop.savestrip 0`): the host saves with the guest's puppet, both games restart, the host loads
  alone with `coop.npc strays off`: no creature without tuning, no herd without an archetype, no
  fault in 8 s (a null left in the behavior manager's list faulted at 0xB0EC8C every frame). BUG-0020.
* BUG-0160 is a unit test (`tests/cell_tests.cpp`, `numerics`): both the fixed and the old results.
## Netcode and the co-op window, wave 3 (2026-10-28, fix/w3-net)
<a id="testing-net-w3"></a>

* Unit tests in `make test` (each FAILS with `net_tests --nofix`): `test_lost_first_packet`
  (BUG-0030), `test_interp_wrap` (BUG-0053), `test_discovery_prune` (BUG-0039),
  `test_address_parse` (BUG-0138). `test_refpack_short` (BUG-0047) is a bounds check without a
  switch: the ASan build (`test-asan`) reports a heap-buffer-overflow with the old `dbpf.cpp`.
* In game, `coop.fix` switches: `net.first_ack`, `net.time_wrap`, `net.lan_prune`, `net.addr_check` (the
  `net::g_fix` fields), `core.host_away_reset` (BUG-0085), `core.ui_status` (BUG-0104), `core.lan_pages` (BUG-0183).
  `first_ack` is read when a connection sends its first packet.
* `coop.lanfake <n> [seconds]`: n made-up games (`fake1`..`fakeN` at 192.0.2.x, TEST-NET-1, never
  joinable) answer the LAN discovery for that long; other lanes' hosts may be listed too, so a
  test looks for its own `fakeN` rows instead of counting rows.
* `coop_ui_status.py` (suite `ui_status`, cold, ~6 min): the guest leaves and joins again through
  the co-op window (a wrong port, then the address with a leading space), checks the status and
  the lobby world line once in, pages through six fake games with "More >", rejoins, and the host
  leaves while it is in the main menu (`coop.menu`): no "(host) is back" line in the guest's log
  after `disconnected:`, and the window status starts with "Disconnected". `--without-fix` sets
  the four switches to 0.
## SporeKit crash reports, text and the co-op window (2026-10-28, fix/w3-sys)
<a id="testing-sys-w3"></a>

* `kit_crash.py` (suite `kit_crash`, one game): `crash.test stackoverflow` (a thread recursing
  without end: a report naming 0xC00000FD, BUG-0056), `crash.test oom` (every report archive fails
  like an allocation in a full address space: the minidump and `last-problem.txt` are still
  written, the next start tells the player, BUG-0127), `prune` (12 planted old crash reports, dumps,
  reports and archives: only 5 / 5 / 5 / 3 stay, the file `last-problem.txt` names stays, BUG-0137).
  `--old` switches `kit.fix stackov / crashsafe / logprune` off: every case fails. Under Wine a
  stack overflow in a worker thread kills only that thread: the game goes on (the report is
  written anyway with the fix).
* `kit_freeze.py hookrace`: `kit.test.hookchurn 200 3 nogate` makes the hook while 3 threads run
  through the function (BUG-0202); `kit.fix hookpark 0` crashes the game (eip two bytes into the
  hooked function). The `hookchurn` case switches `hookpark` off itself: it tests MinHook's removal
  (BUG-0132).
* `kit_freeze.py hooknew` (suite `kit_hooknew`, BUG-0398): `kit.test.hooknew 200 3` hooks 200 functions
  never hooked before (copies in an executable page, each starting with a 5-byte jmp so MinHook's
  write cannot catch a thread between instructions, BUG-0202) while 3 threads call them; every round
  has its own original pointer and detour thunk, the detour counts runs with a null original (the
  real detour calls address 0). `SPORE_FIX_OFF=hookorig` (kit_freeze reads it for SporeKit switches,
  as `--old` does for all) fails: ~34000 such runs in 200 of 200 rounds; with the fix 0 (about 30 s
  with the game start). In game logs the fault is `exception ... at 0x00000000` with a sporekit.dll /
  mod return address as the first stack word (docs/02-modkit.md#modkit-hook-original).
* `win_unit.py`: `test_ini_unicode` writes "Вася 太郎" through the profile API into an ASCII
  coop.ini, reads a UTF-8 file edited by hand (BUG-0142); `--old` reads "????" / "JÃ¶rg".
* `make test` runs `tests/text_tests.cpp` (net strings cut between characters, name caps, overlay
  widths by letter cells, notification lines; `text_tests --old` fails, BUG-0129/0159/0164).
* `coop_window_layout.py` (suite `window_layout`, one game in the main menu): the resolution goes
  to 1280x720 through `SporeCoop::Renderer_SetVideoMode` (`call ... thiscall <renderer> <fs> w h
  -1`); the window opened again has every widget on the screen (BUG-0113); hosting, the overlay's
  status block (`coop.status`: `status block (x1 y1 x2 y2)`) is not drawn while the window is open
  and the first panel starts below it (BUG-0155). `coop.fix core.window_recenter off` /
  `core.status_block off` (`--old`) fail. `coop.uistate` prints `screen W H`.
* New switches (now `coop.fix core.<name>`): `text_utf8`, `notify_text` (the byte-based text code),
  `window_recenter`, `status_block`; in `kit.fix`: `stackov`, `crashsafe`, `logprune`, `iniutf`,
  `hookpark`.
## Tribe and Civ tests of wave 3 (2026-10-28, fix/w3-civ)
<a id="testing-civ-tribe-wave3"></a>

All take `--nofix` (the fix switches off) and must FAIL with it; FAIL and PASS runs are in the
tickets. Each needs ~1.5-3 min on a warm lane.

| Test | Fixture | What it checks |
|---|---|---|
| `coop_tribe_epic.py` (`tribe_epic`) | tribe | NPC tribe hit + one player: 30 food; one epic herd for three epics; no co-op epic after a real save; chiefs back to their size after both leave (BUG-0146, BUG-0121, BUG-0067) |
| `coop_civ_leave.py` (`civ_leave`) | civ | a leaver's vehicle is the host's, stays selected, drives (BUG-0031) |
| `coop_civ_sw_vote.py` (`civ_sw_vote`) | civ | a second superweapon request during the vote: the vote fires its own type, the sender is told (BUG-0117) |
| `coop_civ_caption.py` (`civ_caption`) | civ_npc | a capture caption nobody confirms ends after 8 s, the world moves (BUG-0187) |
| `coop_tribe_away.py`, `coop_civ_away.py` (`tribe_away`, `civ_away`) | tribe, civ | host in the main menu: the guest's member walks / vehicle drives (BUG-0151) |
| `coop_dna_away.py` (`dna_away`) | creature | DNA sent while the host has no creature and while it is away reaches the host's total (BUG-0151) |

* The host's chief size is still 1.3x while the host hosts alone after the guest left (its session
  goes on): `coop_tribe_epic.py` ends the host's session too before checking the host.
* A capture for tests: `coop.civ capture <city index>` (the game's Capture, plays the caption).
* `glyph_lint.py` (in `make test`): every non-ASCII character in a string literal of mods/coop must
  be in the overlay font (Arial / WGL4 subset, BUG-0161).

## Setup, install.bat and join by name (2026-10-28, fix/w4-installer)
<a id="testing-installer-w4"></a>

* `win_unit.py` (suite `win_unit`) now also tests the setup and `install.bat` under Wine, in
  `%TEMP%\sporecoop-win-tests` of the lane's bottle (never a real game folder):
  * `test_setup_packs`: `inst::local_pack` takes the newest `SporeCoop-*.pack`, `inst::do_install`
    refuses a pack older than the installed version (`Result::Older`) unless `downgrade` (BUG-0094).
  * `test_setup_close`: starts the real `build/SporeCoopSetup.exe` with a hidden window
    (`SW_HIDE`, found by class `SporeCoopSetup` and process id), clicks Install, sends `WM_CLOSE` and
    Close during the swap and checks that every file has the new version (BUG-0139).
    `SPORECOOP_SETUP_TEST_DELAY=<ms>` makes the setup wait between a file's two moves (and skips the
    "Spore is running" question); `/oldfix` on the setup's command line brings back the old behaviour.
  * `test_install_bat`: runs `installer/install.bat` twice in a fake `SporebinEP1`
    (`cmd /c install.bat < NUL`): a changed `mods\coop.ini` stays, a missing `.ini` comes back, the
    other files are replaced (BUG-0080). `--old` runs the install.bat of 7874654 (taken from
    `tools/package.sh` by `win_unit.py`).
  * Wine pitfall: `xcopy /exclude:<file>` fails and copies nothing when the exclude file does not exist.
  * Bottles (flatpak) does not see the scratch folder under `/tmp`: Wine test files go under the
    repository (`out/`, `build/`) or the bottle's `%TEMP%`.
* `make test-tsan` (in `make test`): `tests/release_tsan.cpp`, two writers and a reader on the
  setup's `upd::ReleaseBox` under ThreadSanitizer; `build/host/release_tsan --old` (no lock) reports
  a data race and exits 66 (BUG-0077).
* `coop_join_name.py` (suite `join_name`, creature, ~1.5 min warm): the guest rejoins by
  `localhost:<port>` with `coop.slowdns 4000` (every name lookup waits 4 s): the frames go on
  (`frame` from a second console connection) and the guest gets into the world; an unknown name
  ends with "cannot resolve". `--without-fix` (`coop.fix net.async_resolve off`) fails: 0 frames in
  2 s, the join command takes 4 s (BUG-0204). Unit test: `net_tests` `test_join_by_name` (fake
  `net::g_lookup` of 1.5 s).
## Tests on the game's state, flaky fixes, the extended suite (2026-10-28, fix/w4-tests)
<a id="testing-w4-tests"></a>

* `coop_creature_desync.py`: a kill by the host is checked on the game's death flag of the guest's
  mirror (`coop.npc creatures`), not on the " DEAD" of the guest's `coop.npc list` (the mod's
  `px.killed`). `--seed-nodeath` (`coop.npc deathfix off`: no `play_death` on a killed proxy) must
  FAIL (BUG-0148).
* `coop_team.py`: the joint hunt bonus is the NPC's health drop in the host's game (a lone hit d,
  the partner's hit right after 1.25 d) and the mirror's health on the guest; `--seed-nobonus` must
  FAIL (BUG-0135). `coop.npc list` prints hp with two decimals for it.
* `coop_social_console.py` (suite `social_console`): the cheat console opens by injected
  Ctrl+Shift+C only while the cheat manager's flag +0x64 is set, which is 0 on games that loaded
  their save by command (docs/re/creature.md#creature-cheat-console-flag): the test sets it first.
  social.text off failed (BUG-0149; retired in 0.7.15, BUG-1138: FAIL run 20261112-122958): PASS-only now.
* `coop_creature_social.py`: a refused social game in the ally phase is played again with the same
  Kook; the test is still flaky (1 of 4) and stays out of suite.py (BUG-0021, see 6.24).
* `coop_civ_play.py`: the guest's "I'm ready" is clicked again (up to 3 times, 3 s apart) when the
  vote did not fire; the number of clicks is printed (BUG-0176).
* Suite `extended` (`lab.py run extended`, also nightly, not in full): hot reload
  (`hotreload_check.py`) and three players (`coop_multi.py --players 3`, `coop_npc_multi.py
  --players 3`). A third (and fourth) player runs in the test's own lane: instances 20+N and 30+N in
  lane N's bottle (`coop_multi.extra_instances`; console ports 47820..47839, co-op ports
  47830..47849, used by no lane). `SPORE_LANE_B=B` still takes another lane (its default was the
  next lane, which in the lab belongs to other work).
## Object census: coop.census and census.py (2026-10-28, fix/w4-census)
<a id="testing-census"></a>

* `coop.census` prints the shared objects of the current mode as the game has them, one line each:
  Creature stage: every live creature (`own=avatar|npc|proxy|puppet|local`, the net id of a host NPC
  or of a guest's proxy, species, dead flag, health, whether its own AI runs, position); Civilization:
  every vehicle (net id, owner, political id, position). Read-only. Format: mods/coop/census.h.
* `tools/tests/census.py`: `dump(con)`, `diff(host, guest)` (by net id: only on one side, dead on
  one side, another owner, more than N m apart) and `moved(a, b)` (objects of one machine that moved
  between two dumps: a frozen proxy shows as 0 m). `SPORE_LANE=N python3 tools/tests/census.py`
  prints the diff of a running lane.
* Not there yet (dev/census had them as a plan): Cell mirrors, tribe citizens, Space ships, the
  per-machine invariants ("inv" lines) and planted problems for a self-test.
* `coop_away_editor.py` (BUG-0205, creature fixture, ~5 min): uses `moved` as its oracle.
## One switch command for every fix: coop.fix (2026-10-28, fix/w4-registry)
<a id="testing-fix-registry"></a>

A bug fix's test must FAIL without the fix (AGENTS.md 3). Every fix switch of coop.dll is in one
registry (`mods/coop/fixes.h`, BUG-0116):

* `coop.fix` or `coop.fix list`: `N fixes (M off)`, then one line per switch:
  `<area>.<switch> on|off BUG-NNNN  what the fix does`.
* `coop.fix <name> on|off` (also `1|0`; without a state it shows the one line), `coop.fix all
  on|off`. Off = the code before the fix. A switch is not saved: a restart has every fix on.
* A module registers its bool with one line next to its definition:
  `COOP_FIX("pool.purge", "BUG-0032", g_fix_purge, "cell: ...");`. The registry only points at the
  bools: the old per-module commands (`coop.pool fix`, `coop.npc strays|cinedefer|...`,
  `coop.civ fix`, `coop.tribe fix`, `coop.res fix`, `coop.worldfix`, `coop.framefix`, `coop.savestrip`, `coop.fleet|space ... <x>fix`, `coop.role
  fix`, `coop.give fix`) keep working on the same bools. The area of a name is the old command's.
* SporeKit's own fixes stay under `kit.fix` (sporekit.dll has its own table).
* `SPORE_FIX_OFF=<name>[,<name>...]` (tools/tests/twoinst.py): any two-game test switches these
  off on both games right after `twoinst.start()` (after the join: a fix that acts while the guest
  joins is still on then). Example: `SPORE_LANE=6 SPORE_FIX_OFF=npc.play_death python3
  tools/tests/coop_creature_kills.py` must FAIL.
  A game the test starts again gets them through `twoinst.apply_fix_off(con, who)`, which asks until the answer
  says the switch is off (the mod's commands come some seconds after SporeKit's console answers) and fails the test
  when it never does (BUG-1314: before, one ask got "unknown command" and the twin ran with the fix on).
* Switches added for 0.7.2.x fixes that had none: `game.adapter_key` (BUG-0012, Alt+Shift+Enter;
  `coop_alt_enter.py --without-fix` faults at 0x7777BE), `pool.forget` (BUG-0006),
  `npc.stale_proxy` and `npc.world_despawn` (BUG-0009), `npc.play_death` (BUG-0015),
  `creations.own_species` (BUG-0017). No switch (too large or no single branch): BUG-0002 (cell
  meat), BUG-0003 (join the played planet), BUG-0010 (species request).
* `tests/fixes_tests.cpp` (in `make test`): the registry and the command, and a scan of
  mods/coop: every `COOP_FIX` has a unique `<area>.<switch>` name and a BUG-NNNN ticket, and every
  bool named like a fix switch (`g_fix_x`, `g_x_fix`, `x_fix`, `g_fix`) defined `= true` has a
  `COOP_FIX`. A new fix bool without one fails `make test`.
* `coop_fix_registry.py` (suite `fix_registry`, one game, ~20 s): `coop.fix list` names every
  `COOP_FIX` of the sources, all on; `all off` / `all on` round-trips; the old commands see the
  same bools both ways; an unknown name is refused.

## editor_strays waits for the evolution cinematic (2026-10-28, fix/rel-strays)
<a id="testing-editor-strays-cinematic"></a>

* After an evolution the host's game plays CRG_SpeciesMigrate for about 10 s. The host sends its
  world only after it (BUG-0019) and the old puppet's removal waits for it too (BUG-0018, deferred
  destroy). A check of the world in that time sees the guest in its galaxy menu (`coop.npc herds`:
  avatar |pos|=0, no herds) and the old puppet still standing (BUG-0212). `coop_editor_strays.py`
  waits until the host's `for shares` counter went up, no cinematic plays, no deferred destroy is
  pending and the guest's log has a new `world: loading <planet> from` before it checks.
* core.strays + npc.strays off failed (core.strays retired in 0.7.15, BUG-1138: FAIL run 20261028-052840-fix-rel-strays:editor_strays) (left-over puppets); lab run
  20261028-052840-fix-rel-strays did.
## Two flaky release tests: cell move direction, LAN pages (2026-10-28, fix/rel-flaky)
<a id="testing-cell-move-direction"></a>

* `cell` (coop_mode.py, cell fixture): the host's cell spawns at (100, 100) with an obstacle below
  it. Held towards 1000,760 (down-right on a 1440x1080 screen) it was pushed back and moved 0.1-0.6
  m in 2.5 s (lab 20261028-052417: 2 of 6 FAIL on "moved > 0.3"); towards 1250,540 or 1000,320 it
  swims about 6 m, towards 440,760 0.4 m. Screen up is +y, right is +x in cell coordinates. Away
  from the spawn the same hold moves the cell 5-8 m in any direction at ~68 fps. The cell test now
  holds towards 1250,540.
* The host of a fixture loaded straight from boot keeps the "galactic adventures" legal splash on
  screen in the Cell stage (seen for minutes, never on the guest, which joins from the menu); it
  does not take the mouse (a hold through it swims normally).
* `ui_status` part 3 (LAN pages): other lanes' hosts answer the discovery as well, each twice on
  the lab PC (wired and Wi-Fi address, BUG-0210), so with six lanes busy the list holds 18 games
  and the made-up ones are on pages 4-6. Part 3 starts while the guest still loads the host world
  (part 1's `wait_guest_in` returns before the transfer, the guest already plays a creature), so
  its leave sends the guest to the main menu, and the game drops the first click there (one lost
  click in each of 4 runs, lab 20261028-053914; on a guest that left 20 s before, every click
  turned the page). The test turns pages until every page was shown, and clicks "More >" again
  when the header did not change.

## creature: the guest walks with W, not with a click (2026-10-28, fix/rel-walk)
<a id="testing-creature-guest-walk"></a>

* `creature` (coop_two_instances.py --guest-menu) clicked at 300,700 to walk the guest. The guest
  spawns at the nest of the Scalinus fixture, at a slightly different place each run; from about
  (-168.8 -468.6 -84.5) that screen point is on the nest's rocks and twigs: the creature turns
  towards it (its rotation changes) and does not move, a second click neither (2 of 14 runs on
  lanes 2/3, lab 20261028-064630 #7 and #10; main 20261028-062902 2 of 3, 20261028-055128). From
  other spawn points the click walked only 1-4 m. W held for 2 s in the same stuck state walked
  8 m, so the guest's game was fine. The test now holds W for 2 s (5-8 m, lab
  20261028-065654 6/6); `--no-walk` sends no input and must FAIL ("walked 0.0 m").
* Clicks on the ground near a creature's nest are a bad walk input in general: the nest is an
  object, not walkable ground. Prefer W (camera forward, open grass at this fixture) or a point
  far up the screen.

## Wave 5 world tests (2026-10-28, fix/w5-world)
<a id="testing-w5-world"></a>

* `tribe_editor_world` (BUG-0217): the host opens an editor in Tribe through `coop.vote editor`
  (works in Tribe now: a member's species) and leaves with the red X (1380, 1062), since Done is
  blocked for the tribe species. Since BUG-0508 the guest keeps its world after that editor
  (evolved in place), so the test checks the epic is still tracked and then shares itself
  (`coop.share due`, BUG-1090). Checks the host's game: no co-op epic after the share save and
  after the session. tribe.editor_world off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-003144:save_hygiene_leave).
* `civ_null_local` (BUG-0223): `coop.civ nulllocal <frames>` forces Civ's/Tribe's local entity
  null (the real trigger of the old world change). Checks the guest's vehicle objects and its
  order on the host. civ.world_epoch off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-003144:save_hygiene_leave).
* `civ_caption` step 0 (BUG-0224): a camera cinematic started with PlayCinematic must still play
  after 13 s. civ.caption_only off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-003144:save_hygiene_leave).
* `save_hygiene_leave` (BUG-0255): `coop_save_hygiene.py --leave`, the partner leaves before the
  save. savestrip.empty_herds off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-003144:save_hygiene_leave).
* `win_unit` (BUG-0254): `test_slot_fallback` (`slotfs::g_test_held` makes a slot unmovable under
  Wine the way an open file does on Windows) and `test_slot_leftovers`; `--old` fails.
* Pitfall: a warm reuse keeps `coop.fix` switches of the run before (a `--nofix` run directly on a
  lane, then a warm run: still off). The lab restarts a lane cold after a failure.
## Core wave 5: votes, shared money at a join, host away, other worlds (2026-10-28, fix/w5-core)
<a id="testing-w5-core"></a>

New tests and test hooks (each FAILS with its `--nofix`, the fix switched off by `coop.fix`):

| Test | What | Hooks |
| --- | --- | --- |
| `coop_vote_drop_editor.py --case 1` (suite `vote_end_editor`) | a passed vote, the guest leaves while its own editor is due: its game stays in Creature (BUG-0234) | `coop.vote hold <s>`: a due own editor waits that long, so the Leave lands first (the editor otherwise opens 1-2 frames after the vote's end) |
| `coop_vote_drop_editor.py --case 2` (suite `vote_drop_editor`) | a cancelled vote (host to the galaxy menu) opens no guest editor (BUG-0234) | |
| `coop_civ_shared.py` step 3 (`--only-join` alone) | a guest's spend at another player's join counts once, both machines' game money (BUG-0220) | `coop.res joinsim add <name> <n>`: what a join runs on this machine, then the change, in one step |
| `coop_away_stages.py` (suite `away_stages`, Space fixture) | a host "editor" gives the Space guest no "you play on alone"; the menu still does (BUG-0233) | `coop.hoststate mode <hex> <s>`: our player states report that mode for a while |
| `coop_civ_other_world.py` (suite `civ_other_world`) | a guest in its own copy of the Civ planet (Otherworld) gets no host vehicle state applied (BUG-0231) | |

Unit tests: `npc_tests` test_share_wait (BUG-0232, `--nofix` = the global timer), `validate_tests`
test_dna_route and test_give_pick_leave (BUG-0233, BUG-0234; `validate_tests --nofix`), `net_tests`
test_shared_join_keep (BUG-0220).

Pitfalls seen:
* each case of `coop_vote_drop_editor.py` runs on fresh games: a rejoin between the cases loads a
  host save written while the guest's puppet existed, and the guest then faults every frame in
  `Herd_Update` (BUG-0256), which fails the run.
* `coop.vote go` while the guest is settled opens its own editor 1-2 frames after the vote's end
  message, so polling `coop.vote` for "own editor due 1" never sees it without `coop.vote hold`.
## Update leak and the updater's twin flags (2026-10-28, fix/w5-net)
<a id="testing-update-leak"></a>

* `tools/tests/coop_update_leak.py` (suite `update_leak`, one game, ~40 s, not exclusive: nothing is
  installed): a local server (port 47970 + lane) offers 99.0.0 whose pack calls itself the running
  version and holds one 20 MB file; 5 x `coop.update apply` stop at "the release pack is not
  newer". The SporeKit command `mem.commit` (VirtualQuery walk, any thread) gives the committed
  private memory; the `env` line under Wine is the working set and moves by tens of MB by itself.
  Seen: with the fix 231 -> 211 MB, with core.update_unwind off failed (retired in 0.7.15, BUG-1138: FAIL run 20261028-225154 (BUG-0241)) 233 -> 326 MB.
* `win_unit.py` passes `--old-<switch>` through to win_tests.exe, each turning one fix off while the
  others stay on: `--old-paths` (BUG-0242), `--old-lock` (BUG-0243), `--old-iniencode`,
  `--old-inilock` (BUG-0245). `--old` still turns everything off.
* `kit_crash.py` cases `thread_worker` and `thread_exit` (BUG-0248) compare the report's exception
  line with the fault logger's own `tid=`. `crash.test main` cannot make a main-thread crash report:
  the game's own handler swallows a fault in a console command on the main thread (no report, the
  game goes on); `crash.test faultthread` makes a repaired fault on a worker thread instead.
## Space test hooks of wave 5 (2026-10-28, fix/w5-space)
<a id="testing-space-away"></a>

* `coop.space away 1|0`: the Space modules act as outside Space (no cargo hold) while the Space
  world stays, as in an editor or an adventure entered from Space. Cleared at session end; a test
  that leaves it on breaks the later Space tests of the lane until the session ends. Used by
  `space_down_away` (BUG-0228/0229) and `space_gift_refund` (BUG-0226). `coop.space trade away`
  is trade's own older hook.
* `coop.space downstate` (disabled state, world epoch, owed clear), `coop.space gift` and
  `gift hold|noroom 0|1` (receiver side), `coop.fleet impostor_id|impostor_mission <p>` and
  `coop.fleet ident` (BUG-0218), `coop.space contracts tough_reuse|hideships 0|1` and
  `contracts wave` (BUG-0227), `coop.space allies samegalaxy` (BUG-0225).
* The owed spice, the owed invincibility clear and the disabled state are memory only: a hot
  reload of coop.dll drops them.
* `space_down_away` part (b) loads the fixture again from the galaxy menu (about 40 s).
## Cell wave 5 tests and the puppet move check (2026-10-28, fix/w5-cell)
<a id="testing-mode-puppet-pos"></a>

* `cell` / `space` (coop_mode.py, BUG-0251): the move check asks the guest's game where the host's
  cell / UFO is (`puppet pos=` after the host's `remote 0` line of coop.status) and polls up to 8 s
  after the move: within 1.5 m (Cell) / 8 m (Space) of the host, nearer than to the old place, moved
  by half the host's move. Seen on lane 2: Cell 0.3 m off after 6.4 m, Space 0.5 m off after 4 m.
  `--net-pos`: the old check (the network sample); `--hold`: seeded failure through `coop.puppet
  hold on|off` (the guest's remote puppets are not driven): FAILS with the new check, passes
  `--net-pos`. Tribe / Civ print a "cursor marker (network)" line: there the puppet is a mod marker
  at the network sample.
* `cell_ko_gap` (BUG-0238, ~1.5 min warm): `coop.pool kodrop <s>` on the host holds back the
  guest's knockout refreshes while its position states flow. The guest must be 30 m away and stay
  knocked out in its own game (`downed=1`) or the host revives it during the gap and the test
  proves nothing; the host is held with `coop.pool goto 0 0`. `SPORE_FIX_OFF=pool.ko_grace` FAILS.
* `cell_food_away` (BUG-0239, ~1 min warm): `coop.pool away 1|0` on the host. `SPORE_FIX_OFF=
  pool.food_ack_away` FAILS (guest 10 above, then a dip).
* `cell_guest_bite` (BUG-0078, BUG-0240): also bites a non-solid cell (rock first: a plant is often
  eaten while the test runs) and meat, each given hp 60, with `coop.pool kill <key|-> anyhit
  [kind]`. pool.guestbite_type off failed (retired in 0.7.15, BUG-1138: FAIL run 20261028-235236:cell_guest_bite).
* `cell_respawn` / `cell_respawn_swap` (BUG-0221, ~1.5 min warm): the game's death in a session and
  what follows, in both roles; prints `coop.cell pool` before and after
  (docs/re/cell.md#cell-rebuilds-in-session). A guard: nothing failed when it was written.
* `cell_editor_invuln` (BUG-0237, ~3 min, cold: `guest_creations=False`): invulnerable into the
  own cell editor, a host bite hurts 4 s after the return. A guard (passes on 0.7.3.0).
* `make test`'s net_tests "LAN game list: pruned and capped" (BUG-0039) failed once here while
  this lane's games ran (`d.stored() == 0` after 6 s): real discovery answers reach the test's
  socket. It passed on the next run.
## Fix registry rules and the session-end structure (2026-10-28, fix/w5-tools)
<a id="testing-fix-rules"></a>

BUG-0214 (GitHub #148) completed the registry of BUG-0116 (see
[the registry](#testing-fix-registry)). The rules every switch follows (mods/coop/fixes.h):

* **One source.** In a coop.dll-only file the bool has `COOP_FIX(...)` on the next line. In a
  portable file (mods/coop/net/*, updater/*: also built into net_tests, fuzz_decoders, win_tests,
  release_tsan and the setup, without fixes.cpp) the bool is `FIX_SWITCH(var);` (fix_switch.h) and
  is registered once in `mods/coop/fix_table.cpp`; the members of `net::Fixes` too.
* **Names** `<area>.<switch>`, unique, one bool per name and one name per bool (`fix::reg` refuses a
  second name for a bool). Area: the switch it completes, else the file's area (coop.cpp `core`,
  world.cpp `world`, net/ `net`, updater/ `update`, cellsync.cpp `pool`, npc.cpp / game.cpp `npc`,
  squadron.cpp `fleet`, spacecoop.cpp `space`, civ.cpp `civ`, tribe.cpp `tribe`, shared.cpp `res`,
  creations.cpp `creations`, teamplay.cpp `team`, ...).
* **One bug per switch**: the off side is the code before that one fix. `tribe.chiefs` now gates
  only the chief and pincer tables; the epic's end has `tribe.epic_herd`. `upd::g_old_fix` became
  `update.old_suffix` (BUG-0114) and `update.keep_failed` (BUG-0150), `win_tests --old-suffix` /
  `--old-keep` show them apart (`--old` sets both).
* **`COOP_FIX_UNSAFE`**: the off side can corrupt memory or lose data (the crash tickets' switches
  `fleet.hit`, `space.star`, `core.frame`, `npc.kill`, `civ.boost`, `civ.world`, `tribe.chiefs`,
  `core.vote_scope`, `core.menu_drop`, `core.update_pin`, `core.keepalive_ptr`, `pool.cellat`, and
  `update.old_suffix`). `coop.fix all off` skips them ("N fixes off, M unsafe skipped"), `coop.fix
  all off --unsafe` does not, `coop.fix <name> off` always works; `coop.fix list` marks them.
* **Unit-test only**: `net.dbbf_bounds` (BUG-0208) and `net.refpack_bound` (BUG-0047) read received
  data out of bounds when off: no runtime switch, listed in fix_table.cpp's `kUnitOnly[]`.
  `net_tests --nofix` keeps them on (it runs to the end under ASan); `--old-dbbf` / `--old-refpack`
  switch one off and `make test-asan` checks that ASan stops them.
* **Not a lab switch**: setup-only bools (`g_pick_fix`, `g_release_lock_fix`, `g_release_merge_fix`)
  carry `// not a lab switch: <reason>`.
* No new per-module aliases: new switches are reached through `coop.fix` and `SPORE_FIX_OFF` only.
* `SPORE_FIX_OFF` is strict: a name the game does not know fails the test at once (before, the run
  went on with the fix still on); an unsafe one prints a warning. `coop.fix session_end` answers
  "unknown fix ... (did you mean session.end)".
* The scan (`fixes_tests`, make test) reads mods/coop, mods/coop/net and updater (.cpp and .h):
  every `FIX_SWITCH` and `net::Fixes` member is registered or in `kUnitOnly[]`; a bool `= true`
  whose line or comment line above names a BUG-NNNN or says `tests:`, `(tests)`, "old behaviour" or
  "before the fix" (at struct scope: not the BUG-NNNN) is registered or marked; an inline self-test
  on made-up sources keeps the rules from silently dropping out. `fixes_tests --names` prints the
  registered names.
* Tickets name their switches in the front-matter field `switch:` (registry names), checked by
  `tools/tickets.py check`.
* Hot reload sets every switch on again (the registry is per image).

**Session-end structure** (`end_session(EndPath, cell)` in coop.cpp, paths Leave, Unload, Restart,
Disconnect): block 1 the module calls (with `session.end` off only what each path called before
BUG-0033; Disconnect always calls all), block 2 the remotes (kept only on Restart with the switch
off), block 3 the core resets, always, each behind its own switch. A new reset of a coop.cpp global
goes into block 3 (mod state only: it may run inside packet delivery, BUG-0029; idempotent); a
module's reset into that module's `on_session_end()`.

## make test needs (2026-10-28, fix/w5-tools)
<a id="testing-make-test-needs"></a>

* No `$USER` / `$HOME` needed any more (containers, `env -i`): lane.py and spore.sh fall back to the
  password database (BUG-0252).
* A host compiler with sanitizer runtimes: a probe (`tools/sanitizer_probe.sh`, a stamp per
  `HOSTCXX` in build/host) builds and runs an ASan/UBSan and a TSan program first and says what is
  missing (clang: compiler-rt, Ubuntu `libclang-rt-<N>-dev`, or `HOSTCXX=g++`). Where TSan only runs
  without address randomisation (`vm.mmap_rnd_bits=32` with an older compiler) `release_tsan` runs
  under `setarch -R`.
* `SKIP_SANITIZERS=1 make test` skips them on purpose, with a warning at the start and the end;
  refused when `CI` is set.

## Lab: the free lane and interrupts (2026-10-28, fix/w5-tools)
<a id="testing-lab-free-lane"></a>

* A suite entry with `uses_free_lane=True` (today `update`) plays on `SPORE_FREE_LANE` and prints
  `LAB-WATCH lane=<N> since=<time>` once it holds that lane's lock; the lab then also counts crash /
  hang reports there (newer than `since`) and a game that dies there (BUG-0249). Its result line
  shows the lane as `lane 1 (+6)`.
* Lane 1's log folder is also the owner's install: a report whose `run:` line (crash reports
  since 0.7.3.x: `run: instance <N>, profile set|own, pid <pid>`) says instance 1 without a test
  profile is the owner's own Spore and does not count; without the line it counts.
* Ctrl+C or SIGTERM in any phase: the lab kills every test group it started, starts no new test or
  retry, ends the games of the run's lanes and of the free lane only when no other run holds its
  lock, and exits non-zero (BUG-0250). SIGHUP is left alone (nohup keeps working).
* `lab.py kill --lanes 3` is refused as ambiguous: `--lane 3`, `--upto 3` (lanes 2..3) or
  `--lanes 2,3` (BUG-0253).

## The co-op campaign: a whole game of four bot players (2026-10-29, dev/campaign)
<a id="testing-campaign"></a>

`tools/tests/coop_campaign.py` (BUG-0152) plays one co-op game with four players from the Cell
stage to the galactic core, the way ordinary players play it, and writes down everything that goes
wrong. Suite `campaign` (in no other suite): `tools/lab.py run campaign --lanes 1 --skip 1,2,3,4,5,6,8,9,10`
(lane 7 only: `run` has no `--lane`, it is read as `--lanes`, BUG-0259) (the whole game,
~2.5 h) or `campaign_short` (Cell, the first stage change, Creature: ~25 min).

* **Players**: Alice (host) and Bob are the lane's two games, Carol and Dave are instances 20+N and
  30+N in the same bottle (`coop_multi.start_extra`, profiles `mp1` / `mp2`). Four games of one lane,
  nothing of other lanes.
* **Phases** (`campaign_lib.plan`): play Cell, advance, play Creature, advance, play Tribe, advance,
  play Civ, advance, play Space, the finale. `--from <stage>` resumes at a stage from its fixture
  (`campaign_lib.FIXTURE`: cell, creature, tribe, civ_npc, space), `--to <stage>` stops after one,
  `--minutes` is the play time per stage, `--advance-minutes` the time a stage change may take on the
  host, `--no-finale`, `--no-jump`, `--no-rejoins`, `--noise 0.06`, `--seed N` (printed; the game is
  not deterministic, a seed replays the bots' choices only).
* **Play**: every player runs the stage's own bot (play_cell / play_creature / play_tribe /
  play_civ / play_space Player classes, one thread each; the tribe Game steps its four players in
  turn) wrapped in `Hands`: between bot steps it answers captions (green check after 4-7 s), votes
  (F9 and a real click on "I'm ready"), editors ("done"), and with `--noise` chance does what players
  do besides: idles 10-45 s, opens and closes the co-op window, the pause menu (not in Space), the
  host saves. Once per stage a random guest leaves and joins again.
* **Checks** every 30 s on every machine: dead console, a new crash / report file of the four
  instances (by file time: the name has Wine's local time, which was an hour off), Monitor freezes,
  `exc` fault count up, the guests' stage (`game.mode`) and `together` on the host (not in Space:
  `together` there means the same star system, and players fly apart on purpose), per object kind
  the 90th percentile position error against the host (twice `coop_sync.LIMITS`, coverage >= 85%,
  `coop_multi.measure`), shared food / money (`coop.res`), the game's objects in Creature and Civ
  (`coop.census`, `campaign_lib.census_problems`: host NPCs within 90 m of the guest's avatar that the
  guest lacks, proxies the host lacks, alive/dead, owner, > 10 m apart). Stage, together, sync,
  resources and census count only when seen in two checks in a row (`Persist`): a rejoin or a world
  load is no desync. During rejoins and stage changes only the health checks run.
  A guest whose pause menu is open ("Resume Game" shown) is not compared for sync: its game runs no
  simulation and its cell mirrors move only by the 3 m jumps (BUG-0289, 2026-10-30).
* **Findings**: `out/lane<N>/campaign/<run>/findings.md` and `findings.jsonl`, one per key (repeats are
  counted), with the time, stage/phase, players and evidence: the last 30 log lines of each game
  involved and a screenshot of each (`<nn>_<kind>_<player>.log.txt`, `campaign_<nn>_<kind>_<player>.png`).
  Kinds: dead, crash, freeze, fault, stage, apart, desync, census, shared, stuck, info. Any kind but
  `info` fails the run; so does a run that did not reach `--to`. `summary.txt` has the timeline.
* **Shortcuts** (every stage change and co-op mechanic itself runs for real; listed in the
  docstring and printed in the timeline as `shortcut:`): Cell end `coop.pool food 1000`; Creature end
  `AddEvolutionPoints 3000` (never call it outside the Creature stage: in the Tribe stage it crashed
  the game in `AddEvolutionPoints+0x97`); Tribe `coop.tribe spawn` for more raiders; Civ
  `cCivExpansion::SpawnNextCity` for the cities still to come and `cCity::Capture` for the player's
  political id; Space the interstellar drive by `coop.space tool add` and `coop.space finale goto
  near|core` for the host's trip to the core. A stage change that does not finish in
  `--advance-minutes` (default per stage, `ADVANCE_MIN`) becomes a finding (`stuck`, for the Tribe
  stage `info`: its end by raids is not sure to come in time) and the host **jumps**: it loads the next stage's fixture with
  `coop.load` in game and the guests follow through the world share (coop_stage_switch.py's path).
* **The Creature -> Tribe change the players' way** (found while building it, lane 7): with the bar
  full the History button (1400, 1062) shows "Speed Demon" and its check (1415, 1055) starts the
  evolution vote ("Alice wants to evolve (Creature)"); after the vote the host's creature editor
  opens ("done" 1416, 1062); then the fire cinematic 2677CD86 plays and stops at the caption
  "Congratulations! You are about to enter the Tribal stage." (check 1410, 1048). The host sends its
  world to the guests during it ("a cinematic plays for 120 s, the world is sent anyway") and again
  in the Tribe stage, so each guest loads twice. The tribe intro cinematic 856F3820 ends with the
  caption "With a roof over your head ..." and ~50 s later "A rival tribe of ... has formed" (both
  wait for the check). `coop.status` `movie=1` (in the civ line) is up for any cinematic or caption
  in every stage: the campaign's caption detector.
* **The later stage ends the players' way** (debug runs on lane 7, 2026-10-29):
  * Tribe: raids by real right-click orders (play_tribe, plan `raid`) with the shortcut members do
    destroy an NPC village (badge cinematic), but new tribes form after each (1 -> 4 other tribes in
    two minutes); with the help of `coop.tribe pincer <victim> <attacker> 60` on the other tribes'
    members two villages fell in 30 minutes (run 20261029-011243) and the stage did not end, so the
    campaign gives it 20 minutes (`ADVANCE_MIN`) and then jumps to the civ_npc fixture (an `info`
    finding). An automated Tribe end needs a faster conquest or the alliance path (open).
    CORRECTION (2026-11-13, fix/w49-tests): the raids now end Tribe the players' way (every village's hut raided,
    the host's own attack click, the advance button, the City Hall and vehicle editors): see #testing-w49-tests.
  * Civ: `SpawnNextCity` gave 6 more cities (9 of other nations on civ_npc), `cCity::Capture(city,
    playerPol, 0, 0, 0, 0)` takes one per call (its capture caption, the city then belongs to a guest,
    owner=1 in `coop.civ`); a captured city may ask "choose the city's specialty" (Economic and
    Military, sometimes Religious too: a modal the campaign answers with the Military button found by
    caption with uifind inside the dialog's area; the HUD has a "Military" tab label too). A nation
    can also open its talk screen ("We can see the writing on the wall ...") and wait for the answer
    "We happily accept your surrender." (found by caption): History does nothing while it is up.
    With all cities taken the goal "Capture All Cities" is checked; History and its check start the
    vote ("Alice wants to edit a design (Civilization)"), then the spaceship editor opens **empty**:
    "done" says "You need at least 3 parts to Save" (three parts dragged slowly from the palette:
    (85,130), (350,405), (480,405) onto (1000, 470..650)), then "You must give your creation a name"
    (the name panel opened by "done": its dice at (614, 826) gives a random name). Civ -> Space took
    8 min with the 9 captures.
  * Space start: "Name Your Captain" (dice 915,555, check 936,630), then the host is on its home
    planet, where the game does not save: the host's log says "a player is waiting for the world:
    leave the planet to save" and the guests stay in the Civ stage until the host leaves (mission
    control 290,914 and its five answers, then the wheel out, as space_setup.py does; only after the
    captain's name and any caption, else the clicks are lost).
  * Finale: a host the Space play left on a planet must take off before the wheel takes it to the
    galaxy view (`coop.space finale` ctx 0 = planet, 1 = solar system, 2 = galaxy).
* Debug runs (lane 7, main 8f1944b + this branch): 20261029-000344 (Cell -> Creature, 7 min),
  -001119 (Creature -> Tribe: BUG-0258, then the jump), -002618 (Tribe -> Civ: two villages raided,
  the jump, Civ play: OK), -004238 (Civ -> Space -> finale: every player entered the core and got the
  Staff of Life), -011243 (the whole game in 81 min with 2-minute stages: BUG-0258 again, the Tribe
  jump; no crash, fault, freeze, desync or shared-resource difference in any run), -023333 (Civ ->
  Space -> finale with the fixes: RESULT OK, 22 min, the surrender talk answered by hand once, now
  automated). The tool problems those runs showed are fixed on the branch (see its commits).
* Expected duration of the whole game with the defaults: start ~1 min, 5 stages x 8 min of play,
  Cell ~1 min and Creature ~3 min changes, Tribe 20 min and the jump (~1 min), Civ ~8-10 min,
  the finale ~6 min, follows and rejoins a few minutes: about 2-2.5 h. The lab's timeout for it is 5 h
  (suite field `timeout`).

## Tribe: the live Creature -> Tribe change with two players (2026-10-29, fix/w5-snapshot)
<a id="testing-tribe-snapshot"></a>

* `coop_tribe_snapshot.py` (suite `tribe_snapshot`, BUG-0258): the `creature` fixture, the host's
  evolution bar full (`AddEvolutionPoints 3000`, the only shortcut), then the players' way: History
  and its check, the guest's real "I'm ready" (F9), "done" in the editors, the captions of the fire
  cinematic and the Tribe intro. Waits until the guest is together with the host in Tribe (without
  the fix this already fails when the game's own rename to `snapshot.spo` came after the host's
  last save, as in lab run 20261029-062544). Then it forces the rename the game does (`mem.write` of
  "snapshot.spo" into the name's UTF-16 buffer, same length as the fixture's "Scalinus.spo"; the
  next save sets it back) and checks for 40 s: the same place on both, `together 1 1` all the time,
  a puppet of the guest on the host, the guest does not hide the host.
  `SPORE_FIX_OFF=world.snapshot_name` (or `--nofix`) must FAIL. About 8 minutes.
* Pitfall: the campaign's noise "pause" can leave the host's pause menu open when the stage change
  starts; the History clicks then do nothing and the advance times out (run 20261029-060328 on
  lane 3). `--noise 0` avoids it.
* `coop.avatar` ends with `game_name '<CurrentGameName as is>'`; `world '...'` is the name the mod
  uses (the planet through `snapshot.spo`).

## Creature: leaving the stage for a shared world (2026-10-29, fix/w6-avatar)
<a id="testing-leave-avatar"></a>

* `coop_leave_avatar.py [--rounds N] [--cell]` (suite: `leave_avatar`, `leave_avatar_cell`): the host
  saves and shares N times while the guest plays; `--cell` starts from the Cell fixture, finishes the
  Cell stage, the host's first creature editor and the share after it (the campaign's way). Checks
  on the guest's game per frame of the leaving window (`coop.leaving`): the entity the mod used was
  still in the game's object list. `SPORE_FIX_OFF=world.leave_avatar` is the twin, but the bug did
  not show with 2 players (BUG-0264: no-fail-run), so both sides pass today.
* Timing: a share round takes ~15 s (leaving 0.7 s, menu settle 3 s, load, rejoin).

## Cell: the stage ends while the consoles keep asking (2026-10-29, fix/w6-cell)
<a id="testing-cell-evolve-poll"></a>

* `coop_cell_evolve_poll.py` (suite `cell_evolve_poll`, BUG-0271): the `cell` fixture, four poller
  threads (own console connections) ask both games `coop.status`, `coop.avatar` and `coop.sync` as
  fast as they answer (~3 600 calls per game) while the host ends the Cell stage the players' way
  (food 1000, captions, History, its check) and both get into the Creature stage. Fails when a game
  faults, dies or freezes. core.stale_local off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-114314:cell_evolve_poll) (3 of 4 runs did, the host or
  the guest at modes::cell_fill +0x54 or game::species_profile). About 2 minutes (4 when it fails).
* The window is the game's own loading step between two frames; the test catches it only because
  the console commands run from the game's message pump there. `coop.cellgone` shows whether a run
  reached it (`local_refused`, `puppet_refused`, `pool_gone`).
* Pitfall: two `lab.py run` started in the same second from one worktree get the same run id and
  write into the same `out/lab/<id>/` (logs mixed); start them a few seconds apart.
  CORRECTION (2026-11-04, fix/w42-infra): fixed by BUG-0353 / BUG-0362: `lab.new_run_dir` takes the
  directory with os.mkdir and gives a run of the same second the next suffix (`<id>-2`, `-3`; with a branch
  `<time>-2-<branch>`), flaky.json is written under a file lock; lab_selftest `same_second` checks it.

## Votes during a caption: coop_vote_caption.py (2026-10-29, fix/w7-vote)
<a id="testing-vote-caption"></a>

* `tools/lab.py run vote_caption --lane N` (2 players, cold, ~70 s after both games are up): the
  guest plays CRG_ClaimNest (PlayCinematic by hand, the caption holds the input lock: the test
  checks `input_lock` > 0 in `coop.uistate`), the host starts `coop.vote test` twice in a row and
  the guest really clicks "I'm ready": each vote must end "everybody is ready", not by its timer.
  Then EndCinematic frees the lock (Enter does not end a hand-started CRG_ClaimNest) and a third
  vote checks the ordinary path; `locked_native` must stay 0 (no click pressed twice).
* core.ui_locked_clicks off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-143459:vote_caption) the first two votes (BUG-0273, lab
  20261029-143459).
* The campaign bot answers a vote before captions (coop_campaign.py `service`): with a caption up
  its clicks hit the input lock; it also toggles the button on every pass (`set_ready(!ready)`).
## Creature: NPCs the host's game pools (2026-10-29, fix/w7-npc)
<a id="testing-npc-pooled"></a>

* `coop_npc_pooled.py` (suite `npc_pooled`, BUG-0274, ~2 min): creature fixture, the guest stays
  at the nest, the host walks 300 m away in 20 steps and waits 30 s. Every 0.6 s both censuses:
  each guest proxy must match a host NPC of the same net id that is in the world (not at the
  planet's centre); one without in two samples in a row is a ghost. `--without-fix` or
  npc.pooled off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-144839:npc_pooled): 12-13 ghosts (FAIL); with the fix none. It also prints the matched
  proxies (median distance to the host's NPC 0.1-0.2 m).
* The campaign census (`census.py`, `campaign_lib.census_problems`) needed no change: a pooled
  object of the host has no net id now (`own=local`), and `diff` only pairs ids.
## Sync per player with four players (2026-10-29, fix/w7-sync)
<a id="testing-sync-per-player"></a>

* `SPORE_LANE=N python3 tools/tests/coop_sync_multi.py --fixture cell|creature --rounds 40`
  (~4 s per check, ~10 min with the start): 4 players, the stage's play bot on every machine, each
  guest's cells / NPCs against the host's path in a rotating order; per guest the median and
  largest p90, the checks over the limit and the frame rate. `FPSLIM=Carol:66` forces 15 fps on a
  guest, `--jsonl` keeps every object's error. A measurement, no pass / fail (BUG-0275).
* coop_multi.measure compares a guest with the host's path over the 0.25 s before its sample and
  after it: the guest shows NPCs 0.15 s late on purpose, a host sample taken 10 ms before the
  guest's counted that lag as a desync. coop_multi.over_limit: out of sync when 10 % of a kind's
  objects and at least two are beyond the limit; a guest often has fewer than 10 NPCs within 90 m,
  and p90 of fewer than 10 is the largest error (one object off failed the kind).
* Measured on lane 6 (65 fps, 4 games): the 3rd and 4th player (instances 20+N / 30+N) are as close
  to the host as the 2nd (Creature p90 median 0.3-0.7 m, Cell 0.01 m). Cells trail with the frame
  rate (15 fps: 283 of 13165 cells over 1.2 m, BUG-0282). Extra instances share grid cells with
  other lanes' games ((instance - 1) mod 24: 36 with 12, 37 with 13, 27 with 3); in lane 6 the
  shared cell did not lower the frame rate.
* The campaign prints every guest's p90, object count, worst object and each game's frame rate
  next to a desync finding (`sync: ...`).


## Support diagnostics test (2026-10-29, feat/w7-diag)
<a id="testing-support-diag"></a>

* `coop_diag.py --fixture cell|creature` (suites `diag_cell`, `diag_creature`, warm, ~1 min each):
  the guest's session clock agrees with the host's (best of 5 reads, under 50 ms beyond the time
  between the two console reads; measured 0.2-12 ms), `coop.say /bug <text>` gives "marked for the
  report" and a `MARK by 'Bob'` line in both games' logs, `tools/merge_logs.py` over the logs of
  the test gives one timeline in order with both MARK lines less than 0.25 s apart, `coop.diag sync
  now` gives `sync-check: OK` in the stage on both games, `coop.diag sync force shift` on the guest
  a `sync-check: MISMATCH ... p1 100.0` on both after the 3 s recheck, the check under 1 ms on each
  game and the diagnostics under 0.05 ms per frame on average (printed as `COST` lines), `env` lists
  the game files. The test reads only the part of each log written after its start (warm runs keep
  the logs of earlier tests).
* The MARK lines of host and guest are not in a fixed order: the guest's clock is the host's within
  a few ms (half the best round trip; frames quantize it), the host logs the mark one frame after
  the guest. Do not test "guest first".
* Unit tests: net_tests `test_diag_*` (messages, the clock estimate, the compare and the recheck,
  MSG_DIAG through a host to a new and an older guest, the connection's loss / bytes / round trip
  statistics incl. a bulk transfer that outruns the ack window: 0 lost), fuzz_decoders `diag *`
  (mark, clock answer, result, digest), tools_selftest `mergelogs`.
## Creature: a new guest in its own editor of the first Creature vote (2026-10-29, fix/w7-legless)
<a id="testing-legless-guest"></a>

* `coop_legless_guest.py --guest done|cancel|new|replace|dontsave` (suites `legless_guest` = new,
  `legless_guest_replace`, `_done`, `_cancel`, `_dontsave`, BUG-0278): the `cell` fixture with a guest
  profile without creations; the host ends the Cell stage the players' way, the guest clicks "I'm
  ready", the host adds legs; the guest does one thing in its own editor (legs + the save dialog's
  button, or done, or cancel + Quit). Checks the guest's avatar species (`coop.avatar`) and the
  species the host's game shows for it (`coop.status` remote 1), after the editors, after a rejoin,
  after the next own editor (`coop.vote editor`, a part, done, Save New) and after "the world's own"
  in the co-op window's list (`coop.creations prev creature`, what the arrow runs). About 9 minutes.
  creations.pre_editor off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-154403:legless_guest) on `new` and `replace`.
* Pitfalls: the guest's own editor is the "edit a creation" editor: done after an edit and the red
  cross after an edit open dialogs (coordinates in the test, docs/re/creations.md#creations-own-editor-save);
  a click under a dialog does nothing. A guest may play the host's creation under the host's key
  (290D...) or a remapped one (7D... from `coop.creations` "host species X = Y here"): compare with
  both. Right after an editor the avatar hatches again and `coop.avatar` has no key for a while (up
  to a minute).
## Support logging test (2026-10-29, feat/w7-trace)
<a id="testing-trace-log"></a>

* `coop_trace_log.py` (suite `trace_log`, ~6 min, two cold starts): Cell fixture, the guest eats up
  to three plants / meat of the host's pool with the game's eat handler (`coop.pool eat`), the host
  one; then the creature fixture. It reads both games' `sporekit.<inst>.log` from the start offsets
  (lane.game_log) and checks: the same object `c<K>` in the guest's `eat: sent gone` and the host's
  `eat: from <id> gone ... applied`; periodic `trace:` lines with a partner line `puppet=shown`; a
  `cell:` line with `diet=` and `screen: plants=`, the guest's with `host d=`; `body: puppet of`
  lines; in Creature `creature:` and `body: creature: own=` lines on both, the host's puppet line
  naming the species the guest's own trace reports and built from the guest's creation; the
  partners' versions; the log growth under 30 KB a minute per game.
* `coop.log detail 0|1|2` switches the level at runtime, `coop.log trace` writes the trace lines on
  the next frame (tests).
* `make test`: `text_tests` checks the rate limit (`trace_rate.h`), `net_tests` the version
  extension with an old-shape peer (`test_peer_versions`) and the address masks (`test_ip_mask`).

## A load from the galaxy menu with the old world's player left there (2026-10-29, fix/w8-planet)
<a id="testing-menu-stale-player"></a>

* `SPORE_LANE=N python3 tools/tests/coop_menu_stale_player.py [--nofix] [--rounds 3]` (suite
  `menu_stale_player`, ~10 min): the host plays the tribe fixture and jumps to civ_npc and back to
  tribe (fresh slots 10/11) `--rounds` times, each time with the galaxy menu's player reset patched
  out (`mem.write` of 5 NOPs at 0xB32CF0, GOG 2024 bytes checked first, put back once the menu is
  up), the stand-in for the game fault that skipped it in the campaign (BUG-0284, BUG-0285).
  Checks: the host reaches each stage with an avatar, the guest follows, no fault or crash, and
  `coop.status` "stale menu player cleared N". `--nofix` (or world.menu_player off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-191412-fix-w8-planet:menu_stale_player)):
  the host crashes in the first load at 0x00BBABE2 `cStarRecord::GetPlanetRecord+0x12`.
* Pitfall: `mem.ptr <addr> <off>` prints only the first hop here; read SpacePlayerData with
  `mem.read` ([0x16DDA8C] then +0x18 / +0x1C).
## The live stage change with four players: campaign_tribe, campaign_space (2026-10-29, fix/w8-stuck)
<a id="testing-campaign-stage-change"></a>

* `tools/lab.py run campaign_tribe --lane N` (`coop_campaign.py --from creature --to tribe --minutes
  2 --no-finale`, 8-15 min) and `campaign_space` (`--from civ --to space`, 13-27 min): one stage
  change of the campaign with four players, in the `campaign` suite only. The bug they catch
  (BUG-0276, BUG-0287: the share save posted in the first frames of the new stage or place) is a
  race: with world.share_settle_reset off failed (retired in 0.7.15, BUG-1138: FAIL run 20261029-192222:campaign_tribe#1) campaign_tribe got stuck in 1 of 2 games
  (lab 20261029-192222); use `--repeat`. A stuck finding of `tribe/follow` or `space/follow` is the
  bug; other findings (a desync, a Civ -> Space change that runs out of time) fail the run too, so
  read the finding.
* The host's log says when each share save was posted: "world: saving for the share of player N
  (<stage>, X s in this place)"; below 2 s means the settle clock did not hold.
## Address lookup test (2026-10-29, fix/w8-adapters)
<a id="testing-adapters"></a>

* `coop_adapters.py` (suite `adapters`, ~2 min with the fix, `reports=True`): two games of one lane
  run `coop.adapters stress 300` at the same moment, three rounds, then the guest leaves, arms
  `coop.adapters fault` (the next lookup reads 0xD54CF6CC through ucrt's memcpy, like Wine's nsi
  did) and opens the co-op window, whose refresh asks for the addresses. Checks: both games alive,
  no crash report, the guest's frames go on, `faults=1`, `main_thread_lookups=0`, its address list
  kept. `core.adapters` off failed in the stress part (retired in 0.8.15; a natural crash, not the injected
  one). The fix-off run takes ~7 min (the crashed game's report times out).
* `coop.adapters` prints the counters (wine, socket lookups, lookups, failed, faults, main-thread
  lookups, mutex timeouts / waits, the age of the list) and the addresses with their broadcast
  addresses.
* Pitfall: two games of one bottle that call `GetAdaptersAddresses` together crash Wine 10.0
  (docs/04-netcode.md#netcode-wine-nsi). A test helper that looks up addresses must not run in
  every game of a lane at the same moment.

## Core wave 9: the host's world rule, DNA and money of a guest elsewhere, the share retry (2026-10-30, fix/w9-core)
<a id="testing-w9-core"></a>

BUG-0231 (GitHub #165), design in [07-modes](07-modes.md#modes-host-world). Each test FAILS with its
switch off (`SPORE_FIX_OFF=<switch>` or the test's own flag) and PASSES with it:

| Test | What | FAIL with |
| --- | --- | --- |
| `coop_share_retry.py` (suite `share_retry`, Creature) | the guest joins from its own copy of the planet (Otherworld); the host's share of that join fails once after the save; within 120 s the guest plays the host's world | core.share_retry off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-002615:share_retry) (the guest stays in Otherworld) |
| `coop_civ_other_world.py` step 4 (suite `civ_other_world`) | the guest's own Civ world has 777 more money than the host's (`coop.res add money 777` offline); for 40 s in the session its game's money never becomes the host's total and the host's does not move by it | `SPORE_FIX_OFF=res.elsewhere` |
| `coop_tribe_other_world.py` (suite `tribe_other_world`, Tribe) | the guest in its own copy of the Tribe planet (Otherworld) orders one of its own members to walk 20-80 m (`coop.tribe walk`): it moves more than 8 m in the guest's game | `--nofix` (`coop.fix core.world_gate off`: AI skipped, orders sent to the host) |
| `coop_join_other_world.py` step 5 (suite `join_other_world`) | `coop.dna add 20` on the guest in Otherworld: its game's DNA rises by 20, the host's does not; after `coop.share` it plays the host's world with the host's total | core.world_dna off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-003137:join_other_world) |

Hooks: `coop.worldfix failnext` (host): the next `share_now` fails once with an error that is not
"planet file missing". `coop.status` prints "host elsewhere=0|1, ..., own-world dna gains N, welcome
world XXXXXXXX, share retries N"; `coop.res` prints `held=0|1/N` (the hold, host totals ignored).
Unit: `validate_tests` test_host_world (the classifier, DNA rows 1-8 and 12, the ledger hold).
Pitfall: Civ money moves with the planet's own income during the 40 s: the money check compares
guest and host per sample (they stay ~777 apart), not a fixed value.
Pitfall: with the machine loaded (load average ~25, several lanes) the two-game Monitor reported
"guest: the console stopped answering (crash?)" at the end of civ_other_world / tribe_other_world
(4 of 7 lab runs) while every check passed, no crash report was written and the guest's console
answered right after; a 1 s poller beside a standalone run saw no gap. Same signature as BUG-0261.
## Space world identity, dead modal window, rivals landing (2026-10-30, fix/w9-space)
<a id="testing-space-world-identity"></a>

* `coop_space_trade_reload.py` (suite `space_trade_reload`, cold, ~1.5 min; BUG-0225): the host
  gives 5 bomb charges to a guest on `trade hold 1`, leaves for the menu (the quit saves), loads
  game B (a copy of the fixture slot as `Game7`+, made by the test after the start and removed at
  the end), the guest leaves: nothing may be paid into game B; back in game A the 5 come back
  once (12). `SPORE_FIX_OFF=space.owed_id` FAILS (game B gets a bomb with 5, game A keeps 7).
  `--same-game` (suite `space_trade_reload_same`): game A loaded again, paid once (both versions).
* `coop.space world`: the Space world epoch, `open`, the number of saves of the Space world the
  ledger noted and the game key (`<slot dir>\<planet>.spo`).
* Pitfall: `coop.menu` is the game's quit and SAVES first; a "reload of a game that still has the
  items" cannot be made with it (only the unit test `tests/space_tests.cpp` covers that row).
* `coop_dead_modal.py` (suite `dead_modal`, warm, ~1 min; BUG-0270): `coop.deadmodal` on the guest
  puts a destroyed object (vtable slots 0x65) as the window manager's modal window, then `move`
  sends mouse messages. game.dead_modal off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-002848:dead_modal) with the game's fault at 0x65; with
  the guard the "dead modal windows dropped" count of `coop.status` rises by one and `exc` stays 0. The state is
  simulated: the game's own way to leave a destroyed modal window is not known.
* `coop_space_rivalry.py` (BUG-0262): lands whoever is still in the system twice (two
  `land_retry` rounds), then waits until both ships are on the home planet and the host's game has
  the guest's puppet before the PvP checks; the failure message names both places.
## Tribe wave 9: bounce back, `coop.tribe act`, coverage detail (2026-10-30, fix/w9-tribe)
<a id="testing-tribe-w9"></a>

* `coop_tribe_bounce_mirrors.py` (suite `tribe_bounce_mirrors`, ~1.5 min warm, ~2.5 min cold,
  BUG-0288): knocks the host's player tribe out (`coop.tribe pincer <member> <enemy> 300`), waits up
  to 40 s for the game-over caption (`coop.ui find "Alas"`: on a cold lane it took longer than the
  15 s of coop_tribe_gameover.py once, and without the caption the test proves nothing: it is a
  check now), presses OK on the host, then compares the player tribe sizes of both games and the t
  keys of `coop.sync`. tribe.mirror_out off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-001746:tribe_bounce_mirrors).
* The guest's `tribe lifetime` line has `mirror_out_passed` (snapshots in which the guest spawned a
  mirror into a player tribe without health, the BUG-0288 case) next to `spawns_blocked`.
* `coop.uistate` prints `input_lock=N` (the game's input lock, > 0 under a caption or cinematic).
* `coop.tribe act <action> <member id>` refuses the object actions 3 (GrabTool), 12 (Party), 15
  (RaidHuts) and 24 (Repair) on a member: they take a tool or a hut and faulted the host (BUG-0260).
  Attack a member with 7, an animal with `act_npc 10`. `coop_tribe_act.py` (suite `tribe_act`).
* The campaign's coverage finding (coop_campaign.py) writes a `sync:` note with the coverage and the
  missing keys per kind of every short guest (`coop_multi.measure(..., missed={})`).
* **SporeKit's console serves all clients on one thread** (sporekit/console.cpp, select loop) and
  runs `SK_CMD_ANY_THREAD` commands right there, the waiting ones too (`wait.frames`, `shot`:
  `SK_CMD_NOT_ON_MAIN`). While one connection waits in `wait.frames 300 60000`, every other
  connection's command waits behind it: coop_phase.py's `wait.frames 300` on the guest held the
  Monitor's `frame` for more than its 10 s timeout on a busy lane (3 of 6 runs on lane 8; the guest
  drew on, no hitch in its log), the old Monitor called that "the console stopped answering
  (crash?)" (BUG-0261). The Monitor now asks a fresh connection for up to 30 s and goes on when it
  answers (a line "busy, not a crash"); the frame check still reports a freeze.
  `SPORE_MONITOR_STRICT=1` gives the old verdict. Keep `wait.frames` counts small in tests that
  run a Monitor, or wait with `time.sleep` + `frame`.
## Cell: the host away, a timed editor after a knockout (2026-10-30, fix/w9-cell-away)
<a id="testing-cell-away"></a>

* `coop_cell_away.py` (suite `cell_away`, ~1.5 min, cell fixture): the host goes to the main menu
  (`coop.menu`), the guest's creatures must swim by their own AI (positions of `coop.pool npcs 80`
  6 s apart, at least 2 moved > 1 m), the guest eats 10 points (`coop.pool food 10`), the host
  reloads its save (`coop.load`); then every creature around the guest is a mirror of a live host
  cell again and both food totals are the host's old total + 10. `--editor` (suite
  `cell_away_editor`): the host opens its own cell editor instead (mating call, `coop.pool mate tp`)
  and cancels. pool.away off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-001911-fix-w9-cell-away:cell_away) both.
* `coop.pool mate tp` (tests) puts the own cell onto its mate: a click-swim to a mate off the screen
  (host side, coordinates below the window) did not reach it. The editor opens ~10 s later.
* `coop_cell_editor_timed.py [--revive]` (suites `cell_editor_timed`, `cell_editor_timed_revive`,
  ~1.5 min each): a real respawn (25 m from the host) or revive (next to it), the cell onto its mate
  the moment the knockout ends, then the editor: prints when the stage was left (always ~10 s, after
  the 2-3 s invulnerability), checks +0x111 clear and a host bite after the return (BUG-0237 guard).
* `coop_cell_respawn.py` also checks the knocked-out partner's death count S+0x70 (`coop.pool
  deaths`), BUG-0221.
* Pitfall: the AI lock byte +0x16C is not a usable oracle of "frozen" (it reads 0 on mirrors between
  frames); check positions over time.
* Pitfall (2026-10-30): `coop_cell.py` (and others) read the first `food=` of `coop.pool`. A new line
  in that output must not repeat a key of the status line before it (`cell_away:` first had
  `food=0/0` there and cell_coop failed with "guest has the same total (0)"); new lines go last.
## Creature wave 9: far guests, rejoin herds, the guest's open editor (2026-10-30, fix/w9-creature)
<a id="testing-w9-creature"></a>

* `coop_npc_far.py` (suite `npc_far`, ~2.3 min cold, BUG-0280): the guest stays at the nest, the
  host is teleported 450 m away in 20 steps (`coop.npc gopos`), 8 s for the relevance pass, then
  40 s of censuses of both games: the guest's proxies within 120 m of its avatar (at least 85 % of
  the count before), the host's NPCs there, new net ids near the guest. Without the fix (lane 9):
  20 -> 8 or 12 NPCs left; with it 20 -> 20. `coop.views` (host) prints the partners' centres and
  the game's own sphere: in the headless lanes the host's camera does not follow a `gopos` all the
  way (its sphere stayed ~370 m behind an avatar sent 600 m away), so how many NPCs the fix-off run
  loses depends on where the camera stopped; the nest flicker of BUG-0274 (new ids every 3-6 s)
  was not seen in these runs (0 new ids either way).
* `coop_rejoin_saved_puppet.py` (suite `rejoin_saved_puppet`, ~2.5 min cold, BUG-0256): a passed
  vote, the guest leaves with its editor due (`core.own_editor_end off`: the editor opens offline,
  as on 0.7.3.0), the host leaves its editor, the guest joins again and loads the share; 20 s of
  play. Fix off: the guest removes the saved creature of its species twice and faults every frame
  at 0x00C0B8D2 (1229 faults in one run). `coop.npc herdnulls`: how many null members the
  Herd_Update hook took out.
* `coop_guest_editor_hold.py` (suite `guest_editor_hold`, extended, cell fixture, ~4 min cold,
  BUG-0283): the first Creature vote from the Cell stage as in `coop_legless_guest.py`; the guest
  leaves its own editor alone for 40 s after the host's new creation reached it (its game log),
  then one click on the red cross must leave the editor. Not reproduced in 3 runs on lane 9 (the
  click 3 s after the editor came up, 5 s and 40 s after the host's body): the editor kept the
  legless creature with 115 DNA and left on one click every time.
* `coop_tribe_far.py` (suite `tribe_far`, tribe fixture, ~2 min cold, BUG-0280 Tribe and BUG-0291):
  the guest's pointer is pinned (`coop.npc marker x y z`) at the home of a herd of the game 300-450 m
  from the host's camera sphere; 40 s of `coop.npc archless all` (herds within 100 m enabled, members
  near their homes) and `coop.npc list` on both games (the host's NPCs within 100 m of the point and
  the guest's proxies of them). npc.view_centres_tribe off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-013630-fix-w9-creature:tribe_far) both checks,
  npc.rts_views off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-013817-fix-w9-creature:tribe_far) only the BUG-0291 one. `coop.census` lists no creatures in Tribe
  (Creature and Civ only), so the test reads `coop.npc list`.
## Three and four players per stage: party.py, coop_party.py (2026-10-30, fix/w9-tests)
<a id="testing-party"></a>

* `tools/tests/party.py` (BUG-0152, GitHub #131) is the helper for every test with more than two
  players, and the base of the 0.8 Rivals tests (docs/11-rivals.md). `Party.start(fixture, players=3|4)`
  starts lane N's host (Alice) and guest (Bob) with `twoinst.start`, then one or two extra guests in
  the same bottle (Carol = instance 20+N, Dave = 30+N, empty profiles `mp1` / `mp2`,
  `coop_multi.start_extra`) that join at the same moment (`join_together=False`: one after the
  other). Each machine is a `Player` (`name`, `con`, `inst`, `pid`, `join`).
* Checks of every machine's own game: `check_together` (each guest plays the host's stage with an
  avatar and the host counts it as together; Space: in the session), `check_partners` (each guest's
  game shows every other player, guests too, near where that player's own game has it:
  `partner_view(viewer, subject)` compares the viewer's `coop.sync` key `p<id>` with the subject's
  own avatar; limits per stage in `party.NEAR`), `check_res` (shared food / money), `faults`.
* Actions: `leave`, `join` (waits until it is back in the host's world; never presses Enter on the
  host's "game saved" box: the mod closes it, a press could hide a stuck box), `vote_ready` (a
  real click on "I'm ready" in the player's co-op window), `vote_line` (the vote line of that
  machine's window, "... - ready k/N - s"), `host_away` (`coop.menu`, until every guest shows
  `host_away=1`), `host_back` (the host loads the lane's slot again), `stop` (ends the lane's
  games: the extras share the bottle, so these tests are cold and mark the lane state not reusable).
* `coop_party.py --fixture <stage> --players 3|4 [--one-by-one] [--skip vote,rejoin,away]`: join
  (two guests at once), see (every guest sees every other player, shared totals), vote (`coop.vote
  action`; all guests but the last ready: every window shows the same ready k/N, the vote waits;
  the last guest leaves: it passes once), rejoin of the last guest, the host in the menu and back.
  Suite `multi` (`tools/lab.py run multi --lane N`, also `extended` / `nightly`): `party_cell3`,
  `party_creature4`, `party_tribe4`, `party_civ3`, `party_space4`, `party_creature3_seq` and
  `multi3` (coop_multi chaos, ~4 min). About 2-2.5 min each (lab 20261030-003549: 6 tests in 6.4 min on
  two lanes).
* The gameplay between guests, one test per stage in the `multi` suite (BUG-0152), each 1-2 min:
  * `party_cell_ko` (`coop_party_cell.py`, 3 players): a guest's knockout drawn translucent by the
    host and the other guest, a revive by the other guest (`coop.pool tp <dx> <dy> <id>` puts a cell
    next to a given player), two guests knocked out side by side revive nobody (#110).
    pool.rescue off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-010849:party_cell_ko) (lab 20261030-010849; PASS 20261030-010719).
  * `party_creature_npc` (`coop_party_creature.py`, 4 players): two guests' hits kill one NPC
    (one kill on every table, the NPC dead in every guest's game), two guests impress one NPC in
    the same second (impressed once, the other refused), an NPC next to two partners gets the
    "noticed" stimulus from their puppets only (behaviour tree, `stimuli` of coop_creature_kills),
    a guest leaves while another one receives the world, and while a guest's own creation travels
    to the others. `SPORE_FIX_OFF=npc.play_death` FAILS (20261030-011708), `npc.partners` too
    (20261030-014139; PASS 20261030-010920,
    20261030-012915).
  * `party_tribe_split` (`coop_party_tribe.py`, 4 players): the split of the player tribe and the
    chiefs the same on every machine, a gift from guest to guest that the new owner can select, a
    new split when the fourth player leaves and comes back. No fix switch of these paths exists, so
    no FAIL run.
  * `party_civ_own` (`coop_party_civ.py`, 4 players, `civ`): the shared capital, a purchase per
    guest with the same owners everywhere, a vehicle gift from guest to guest that the new owner
    drives, superweapon requests from two guests in one vote (#96, the game's money), a leaver's
    vehicle. civ.sw_vote, civ.orphans off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-001330:civ_sw_vote) (20261030-011312; PASS 20261030-011125).
  * `party_civ_trade` (`coop_party_civ_trade.py`, 3 players, `civ_npc`): the host's civ captures
    two NPC cities (three cities, one per player, no shared capital, the same owners everywhere),
    Bob Military and Carol Economic on every machine, one trade payout of three pairs (+100, the
    Economic governor doubles hers), a leaver's city and role.
  * `party_space_names` (`coop_party_space.py`, 3 players, two of them join as "Bob", #120):
    unique names, a tool gift from guest to guest, a contract crew without the host (a 1-star
    survey the two guests fly; the reward once on every machine), allies mirrors of two partners
    (each guest colonizes a star; every other galaxy shows "<name>'s empire"), war and peace between
    two guests in rivals mode with the host neutral, two disabled guests and the host's lethal hit
    (#110). `SPORE_FIX_OFF=core.unique_names,space.helper` FAILS (20261030-011923; PASS
    20261030-011655).
  * The finale with several partners is in the campaign (4 players, every player enters the core:
    lab 20261029-203821 campaign#1).
  * `coop_party.py` (party_<stage><n>): a vote with 3-4 players, a leaver not ready lets it pass,
    a player joining during a vote (the window of the newcomer shows it, it waits for its ready).
* `Party.start(..., join_names={'Carol': 'Bob'})` joins an extra guest under another name;
  `Player.netname` is its name in the session, found by `ids()`. `SPORE_FIX_OFF` reaches the extra
  guests too (twoinst.start switches the host and Bob only).
* Pitfall: `Player.call` returns the text; the raw console is `Player.con`.
* Pitfall: a tribe member's size is no test criterion: GetDesiredScale (citizen vt 0x80) of the same
  member differs between the machines and from moment to moment (chief / own ratios 1.05-1.56 on
  one machine, only the fixture's grown chief stayed at 1.3; lab 20261030-012230, 20261030-012238).
  `coop.tribe scales` lists `id:scale/own` per member.

## civ_reload and civ_sw_vote read the game (2026-10-30, fix/w9-tests)
<a id="testing-civ-checks"></a>

* `coop_civ_sw_vote.py` (BUG-0117, BUG-0222, ~1 min): makes the weapons usable without the free
  cheat (`mem.write` of `unlocked[type]` at player civ +0x484, the civ from `coop.civ sw`; shared
  money 20000 by `coop.res add money`) and asserts the game's money (+0x98) on the host and on the
  guest: the vote fired the cheap type of its own request (2000), not the dear type 1 of the later
  one (16000). Cases `--case guest|host|both`. civ.sw_vote off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-001330:civ_sw_vote) (guest case: 16000
  spent; host case: 0, type 1 is then on cooldown). Pitfall: a fired type stays unusable for minutes,
  so each case uses its own cheap type; never fire type 4 at the zero vector (crashed the game,
  docs/re/civ.md#civ-superweapon-2024).
* `coop_civ_reload.py` (BUG-0040, BUG-0059, BUG-0222, ~1.5 min): the alarm boost as a precondition
  (the boosted vehicles' +0x218 at 1.5x), the speed back to the vehicle's own 2 s after `coop.leave`
  (civ.boost off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-002050:civ_reload): the game keeps 1.5x for 30 s and more), and a forced stale
  vehicle entry (`coop.civ stale_hv <id> 1`, host only, Civ only): the guest's order must not reach
  that NPC vehicle in the host's game (`opos` of `coop.civ`; civ.world off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-001854:civ_reload)).
* Pitfall: two `lab.py run` started in the same second on different lanes got the same run folder
  (out/lab/20261030-001854 holds both logs, the summary of one). Start them a few seconds apart.

## Cell with four players: cell_4p (2026-10-30, fix/w10-cell-4p)
<a id="testing-cell-4p"></a>

* `tools/tests/coop_cell_4p.py` (suite entry `cell_4p`, suites multi / extended, ~6 min, cold:
  party.py with four games in one lane): `coop.pool food 300` on the host (level 4 of the tile
  levels within ~8 s), the three guests 200 m apart from the host and from each other (`coop.pool tp`),
  60 s, then 50 m around the host, 60 s; the guests swim a little (`coop.pool goto`). Checked on every
  game: the cell pool's highest live count (`peak=` in `coop.pool`, the game's pool header) under
  1800 (the broadphase overflows at ~2048), each guest's coverage of the host cells within 60 m, cells of the host's world on each
  guest's screen; the lab fails it on any fault. BUG-0295 / BUG-0298, docs/re/cell.md#cell-broadphase-cap.
* cell.budget off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-052851:cell_4p) (lab 20261030-052851: host 4096 cells, 8203 faults at 0xBBB07B).
* Food (plant / meat) on a guest's screen is not asserted: at level 4 a screen with 300+ host cells
  often had none (also without the budget). Use `cell_far_guest` (two players) for food far away.
* The sync-check and `coop_multi.measure` count host cells within 60 m of the guest only (BUG-0298).
* `coop_cell_particles.py` (suite `cell_particles`, 2 players, ~2 min): food 300, the guest's
  soft-body particle pool filled to 1499 (`coop.pool particles 1499`), 10 x `coop.pool zap 5000`.
  Checked: the pool's count in 0..1500, the guest's own cell within 30 m of where it was, mirrors
  back, no fault. BUG-0338, docs/re/cell.md#cell-particle-pool. cell.particles off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-130019-fix-w23-cell:cell_sap#3)
  FAILS (faults at 0x00E4E384, the own cell 8385 m away).
* cell_sap (2026-10-31, fix/w23-cell): the column takes all the host's cells but 40 (at least 1100)
  and the swim check asks for most intervals and no jump over 60 m; its BUG-0338 faults are fixed.
* `coop_cell_pause.py` (suite `cell_pause`, 2 players, ~2 min): food 300, the guest opens its pause
  menu (Esc, "Resume Game" shown), 12 x `coop.pool zap 5000` 2.5 s apart while paused, Resume, then
  `coop.leave`. Checked: the broadphase's pending count (`coop.pool sap` pending=, the game's header)
  <= 8192 while paused; after Resume pending 0, no object left open, no duplicate entries; mirrors
  back; the guest's game answers after leaving Cell; no fault. BUG-0348,
  docs/re/cell.md#cell-sap-pending. cell.sap_pending off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-123042-fix-w22-cell:cell_pause) (pending ~20000).
* `coop_cell_sap.py` (suite `cell_sap`, multi / extended, ~2 min, four players): food 300 on the
  host (~1300 cells), the guests 200 m away, then `coop.pool column 1100` (1100 host cells on one
  40 m line next to the host's cell): the game's broadphase sweep holds them all open at once.
  Checked: the host's cell still swims (`coop.pool goto`), no hitch over 400 ms, `coop.pool sap`
  `sweep_peak` > 1024 (the case was reached), each guest's game shows the host's cell swimming
  (its puppet `p0` in `coop.sync`), no fault.
  BUG-0337, docs/re/cell.md#cell-sap-active-list. cell.sap_sweep off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-000232:cell_sap#1) (the host
  faults every frame at small addresses with esp=0012D394, its cell stops).
  Flaky (2026-10-31, fix/w22-cell): the pack sometimes reaches only ~1012 open objects (the cells
  spread before the next sweep) and sometimes trips BUG-0338's advect-grid fault on the host
  (lab 20261031-124047-fix-w22-cell, 20261031-124835-fix-w22-cell #1).
* `coop_cell_nan.py` (suite `cell_nan`, 2 players, ~1 min): the guest's own cell NaN
  (`coop.pool nanself`), back at a finite position within 3 s, then `coop.pool food 1000` on the
  host (level-ups). BUG-0299; cell.nan_guard off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-055502:cell_nan) (lab 20261030-055502: the
  position stays NaN, the guest hangs after the level-ups).

## The captain screen blocks the wheel (space_captain, 2026-10-30, fix/w11-finale)
<a id="testing-captain-screen"></a>

* The rank badge over the ship's picture (1390 890) opens the captain screen; while it is up the
  wheel does nothing and `coop.space finale` still says busy=0. Esc does not close it (it opens the
  pause menu over it): click its OK (`play_space.close_captain`). Detect it with
  `play_space.captain_open` (`coop.ui find Equipment` shown).
* Bots must not click objects projected under the badge (play_space.Player.targets skips
  x > W-120, y > H-225). The 4-player campaign lost the finale to it (BUG-0303).
* Each opening logs the game's own caught fault at 0x5971D4 (BUG-0304): `space_captain` is
  `reports=True` and accepts only that one. `OLD_FINALE_TOOL=1` keeps the old `to_galaxy` (fails).
* `coop_sync_multi.py --fixture tribe`: four players in the tribe fixture with play_tribe bots (the
  campaign's setup: `coop.tribe spawn 3 x players`, one thread steps every player).
## The start checks that the host hosts (2026-10-30, fix/w11-space-join)
<a id="testing-host-start-check"></a>

* `twoinst.start` checks the answer of `coop host` (`host_up`): a "host failed: ..." is printed and
  tried again (3 times, 3 s apart), and a guest that is not in the host's world after 240 s is
  printed with its `coop.status` line. Before (BUG-0302, lab 20261030-074023 space_coop) a host that
  never hosted left no line in any log, the guest's join timed out after 10 s and the test failed
  4 minutes later on something else ("the host has an NPC ship []"). The game log now has
  "net: host failed on UDP port N: <error>" too. The lab's co-op ports (47810-47828) lie inside
  Linux's ephemeral range (32768-60999): any UDP socket of the machine can hold one for a moment.
* `space_share_takeoff` (BUG-0301, ~1.5 min): the guest rejoins while the host is on a planet, the
  host takes off, the share save goes out with the retry every frame (`coop.worldfix retry 0`); the
  guest's own place after the load must be the host's solar system. FAIL with
  world.share_settle_context off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-100130:space_share_takeoff) (the guest's ship lands on the planet 2.5 s after the load).

## Animals that run side by side: tribe_npc_dash (2026-10-30, fix/w12-tribe-npc)
<a id="testing-tribe-npc-dash"></a>

* `coop_tribe_npc_dash.py` (`tribe_npc_dash`, ~2 min, tribe fixture, BUG-0305): the host makes two
  animals of the small herd species 06808ACA run 1.2 m apart along a 12 m zigzag at 6.5 m/s
  (`coop.npc dash <id> <m> <m/s> <s> [zigzag m] [mate id] [m beside]`, a test command that writes
  their position and velocity after the game's update), the guest at 15 fps (`frame.limit 66`);
  the guest's positions against the host's path (coop_multi.measure) must have p90 <= 1.2 m.
  Fix on: p90 0.7-1.1 m; npc.trail off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-113308:tribe_npc_dash): 1.5-2.8 m. The margin is small (one fix-off
  run had 1.47 m): a pass of a twin run is a reason to run it again, not proof.
* Do not force bigger species that close: a 16DE4FEA pair 1.2 m apart overlaps and the guest flings
  the proxies apart at 12 m/s (both sides fail). The species and the spacing are env knobs
  (`DASH_SPECIES`, `DASH_OFF`, `DASH_SPEED`, `DASH_FRAME_MS`, `DASH_VERBOSE=1` prints the proxy line).
* `coop.npc list` shows on the host `spd= vel= upd=N/64 velfr=N/64 moved64=` (updates, moving frames
  and metres moved over the last 64 frames) and on a guest `at= rx=N/s spd= vel= own= tp= stall= trail=`
  (states per sender second, the sample's velocity, the proxy's own speed and teleports). It used to
  be cut at 8 KB (SporeKit's out_printf buffer): a guest's list of 40 proxies lost its tail.
* `coop_sync_multi.py` prints `coop.npc list` of an NPC more than 1.5 m off on every machine, 5 times
  0.3 s apart (also into the jsonl as `probe`), and applies SPORE_FIX_OFF to Carol and Dave too.
* Two `lab.py run` started within the same second share one out/lab folder (and one log): start a
  twin run a few seconds after the other.
## Cell: a group member's dead chase target, cell_stale (2026-10-30, fix/w12-cell-fault)
<a id="testing-cell-stale"></a>

* `coop_cell_stale.py` (suite `cell_stale`, 2 players, ~2 min): `coop.pool staletarget 16` (host)
  makes up to 16 group leaders chase a dead cell and rest 60 s; within 10 s the host must log no new
  caught fault (`exc`) and keep drawing. cell.pick_guard off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-121112:cell_stale) with faults at
  0x00E52949 (IsDamageable, one per frame; BUG-0306). It needs groups in the host's pool at the
  cell fixture: the first check fails when none is found (then the fixture has no packs).
* A campaign's "N new caught fault(s)" counts every fault at one address; the game log shows only
  the first one (sporekit/exceptions.cpp keeps one record per address). Thousands per check at one
  address mean a fault at every frame (Wine aborts the frame each time), not many different bugs.

## Cell: the own cell's NaN fields and the mirror churn (2026-10-30, fix/w12-cell-fault)
<a id="testing-cell-nan-all"></a>

* `coop_cell_nan.py --all` (suite `cell_nan_all`, ~1.5 min): `coop.pool nanself all` (guest) makes
  the own cell's position, matrices and the particles' rest offsets NaN; the own cell must be
  finite at 15 samples over 15 s with at most one NaN episode (`own_nf=` of `coop.pool`), and it
  prints the free address space. cell.nan_heal_all off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-133256:cell_nan_drain) (BUG-0307).
* `coop_cell_churn.py` (suite `cell_churn`, ~3 min): the guest removes all its mirror cells 40 times
  (`coop.pool zap 5000`), the host's states create them again; the free address space
  (`vm_free_mb=` of `coop.pool`, GlobalMemoryStatusEx) must stay within 150 MB. A measurement more
  than a regression test (it passed on the first try: the churn does not leak).
* `coop.pool` (cell_contacts line, both roles): `own_nf=` (finite -> non-finite transitions of the
  own cell seen by the probes), `shared_parts=` (own particle indices another cell holds),
  `vm_free_mb=`, `created=` / `destroyed=` (mirrors), `stale_targets=` (BUG-0306).

## LAN list of a host with two addresses, the 15 fps sync run (2026-10-30, fix/w13-net)
<a id="testing-lan-dedup"></a>

* `coop_lan_dedup.py` (suite `lan_dedup`, ~1.2 min warm, creature fixture): the guest leaves,
  opens the co-op window and reads its LAN rows for 12 s (`coop.lanfake 0` prints them with the
  game id); the lane's own host must be one row. It needs a machine with two addresses on one
  network (the lab PC: wired 192.168.1.113 and Wi-Fi .138), else it passes with a note.
  `SPORE_FIX_OFF=net.lan_dedup` fails (20261030-134353: two rows, one per address). BUG-0210.
<a id="testing-sync-lowfps"></a>

* `coop_sync.py --fps N` (suite `sync_lowfps` = `--fps 15 civ tribe`, ~3 min): the guest runs at
  ~N fps (`frame.limit`); in Civ the vehicles are sent on every round (moving all the time). At
  15 fps the windowed errors stay inside the limits (vehicles p90 1.6-3.1 m against 3.0 m: one
  vehicle, 16 samples, the noisiest kind; citizens 0.8 m, animals 0.7 m). It does not separate
  BUG-0175's fix on and off: with the game time running mirrors walk and the 0.15 s lag window
  hides a one-frame lag; the fix's FAIL/PASS is `npc_tests` (`--nofix`).

## A cleaned-up citizen walked as Tribe is left: tribe_leave_walk (2026-10-30, fix/w13-tribe-civ)
<a id="testing-tribe-leave-walk"></a>

* `SPORE_LANE=N python3 tools/tests/coop_tribe_leave_walk.py [--nofix] [--rounds 2] [--play 90]`
  (suite `tribe_leave_walk`, ~7 min cold): the host plays the tribe fixture with the play_tribe
  bots for `--play` s, arms `coop.leavewalk` and loads the civ_npc fixture through the galaxy menu
  (the campaign's jump), then the tribe fixture again. The stand-in: in the first frame the Tribe
  stage is left (quit posted) one player member gets +0xB54 = 0 (what CreatureBase_Cleanup leaves)
  and goes through the guard, as the campaign's citizen did (the game's own path needs a citizen in
  one action as the mode changes, which 90 s of play never gave: docs/re/tribe.md#tribe-offstage-action).
  Checks: the stand-in fired, the host reaches Civ / Tribe with an avatar, the guest follows, no
  fault. `--nofix` (or tribe.leave_walk off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-132850-fix-w13-tribe-civ:tribe_leave_walk)): the campaign's fault 0xC0DB23
  `CreatureBase_SetMoveScale+0x13` under DoAction+0x496 and the host stops drawing (FROZE) in the load.
* `coop.status` "off-stage checks N (citizens while the stage is left M), cleaned-up citizen walks
  skipped K, test citizens T".
## Cell: jumps, background leftovers and low frame rates (2026-10-30, fix/w13-cell)
<a id="testing-cell-jumps"></a>

* `coop_cell_jumps.py [--who guest|host]` (suites cell_jumps, cell_jumps_host, ~5 min): the food goes
  to 300, the player jumps 40 times 150-250 m, then `coop.pool census` must show at most 600
  background cells (BUG-0314; cell.bg_cull off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-135947:cell_jumps) with ~1100).
* `coop_cell_4p.py --jumps S [--jump-ms 300]`: the BUG-0307 hunt with four players (Carol jumps at
  ~3 fps and her free address space and pool census are printed every 15 s).
* `coop_cell_nan.py --all --drain S` (suite cell_nan_drain): after the NaN and the level-ups the
  guest plays S s more, its free address space must not drop more than 150 MB (a guard; the drain of
  BUG-0307 did not reproduce this way).
* `coop_cell_lowfps.py` (suite cell_lowfps): a guest at 15 fps compares the host's moving cells
  (BUG-0282 guard; it passed on main without a fix). `coop_sync_multi.py --food N` levels the cell
  fixture up first.
* `coop.pool census`: every used slot of the cell pool by kind (a growing `background=` is BUG-0314).
* `coop_rejoin_loop.py --fixture cell --cell-leave` (suite cell_rejoin_leave, ~3 min): 12 rejoins inside
  Cell, each followed by the host's world and the stage leave; `leave_writes=` of the guest's
  `coop.pool` must stay 0 (BUG-0308 guard; cell.leave_guard off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-143913:cell_rejoin_leave) gives ~1000).
## Creature: the host away, running proxies, fix switches and warm games (2026-10-30, fix/w13-creature)
<a id="testing-w13-creature"></a>

* `coop_away_refill.py` (suite `away_refill`, ~2 min, cold): the host leaves through its pause menu;
  the guest's own NPCs (census `local`, AI on) within 70 m 10 s later must be at least 60 % of the
  host's it showed there (BUG-0180; npc.away_locals off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-140802:away_refill) with 0).
* `DASH_FIXTURE=creature coop_tribe_npc_dash.py`: the Tribe dash test on the creature fixture (nest
  species 065CBE70, 4 m/s, guest at 15 fps 1.5 m beside the path's end; `DASH_GUEST=0` without
  the guest there). A measurement for BUG-0281: it fails with and without `npc.trail` (not in a suite).
* Pitfall (BUG-0312): `coop.fix` switches live in the game process. Until 2026-10-30 a warm test
  reused games a `SPORE_FIX_OFF` run had left with the fix off and silently ran without it; now
  `twoinst` marks the lane (`fix_off` in lane_state.json) and the next test starts cold. A test that
  switches a fix off by its own command (`--without-fix`) still leaves it off for a warm successor.
* Pitfall (BUG-0317): `coop_legless_guest.py --guest cancel` used to add legs and press the save
  dialog's Cancel (the key `cancel` was in its dialog table); screenshots of those runs show the
  guest's own legs and DNA spend, not the host's.
* The guest's proxies have `+0xB67` = 0: a guest's camera far from them does not pool them (lane 4).
## Space: planet seeding and the first landing (2026-10-30, fix/w13-space)
<a id="testing-space-seed-profile"></a>

* `coop_space_seed_profile.py` (suite `space_seed_profile`, ~2 min after a cold start): the host
  loads the species profile of an unvisited NPC star (`coop.space profile <StarID>`, 0046101B in the
  `space` fixture), the guest does not; both jump there and must have the same planets.
  `--without-fix` (`coop.fix space.seed_profile off`) fails: 8 and 6 planets (BUG-0185).
* `coop_space_jump.py` prints "same" / "DIFFERENT planets" without failing; the game logs carry one
  `space: planets of star <id> generated (seeded <seed>): <n> (... hash=<h> ...)` line per
  generation: compare the hash of the same star in the host's and the guest's log.
* `coop_space_land_early.py` (suite `space_land_early`, ~1.5 min): both players land on the home
  planet with click + wheel right after `start('space')`, must be on it within 40 s; prints
  `coop.space landcheck` every second (the game's landing conditions, docs/re/space.md#space-seed-profile).
  A landing shows `paused 1 sg50 2` for about a second: a bot that clicks the planet again then
  waits up to 25 s for the ship to arrive, which looked like a landing delay (BUG-0182).
* A new test file is only known to the lab of its own tree: run `python3 tools/lab.py` of the
  worktree (`../SporeCoop-wt/<branch>/tools/lab.py run <test> --branch <branch>`), the main
  checkout's lab.py reads main's suite.py ("unknown test").
## A mirrored vehicle thrown off its place by the guest's game: civ_mirror_place (2026-10-30, fix/w14-tribe-civ)
<a id="testing-civ-mirror-place"></a>

* `SPORE_LANE=N python3 tools/tests/coop_civ_mirror_place.py [--nofix] [--seconds 40]` (suite
  `civ_mirror_place`, ~2 min, civ_npc): no command; the fixture's NPC vehicle #2 claims the spice
  node near (-336, 132, 354) by itself. Every 0.5 s every mirrored NPC vehicle's position on the
  guest's game is compared with the host's. PASS: all within 4 m and the vehicle at the node seen.
  `--nofix` (`coop.fix civ.mirror_place off` (retired in 0.7.15)): about 13 m (BUG-0186).
* `coop.civ pushprobe` (guest, tests): points the vehicles' spatial SetPosition / Teleport slots at a
  logger: every move of a mirror over 2 m by the game is logged with its return address.
* `coop.civ` on the guest: `mirror_place_skipped=N`, `founds_outside=N` (city foundings received
  outside the Civ mode, BUG-0319); per mirror `vel= top= jumps=`.
## tribe_npc_dash under load, civ_ruin_repair (2026-10-30, fix/w14-tribe-civ)
<a id="testing-dash-fresh-states"></a>

* `coop_tribe_npc_dash.py` (BUG-0321): the p90 is taken over the samples whose proxy state was fresh
  on the guest (`coop.npc list`: `age=` at most 0.25 s and `rx=` at least 7 states a second); the
  p90 of all samples and the median frame rates of both games are printed. With fewer than 40
  fresh samples the run prints `RESULT: SKIP` (inconclusive: the machine was too loaded to measure
  the driving). On a lane with the rest of the machine busy the fix-on p90 spread 0.33-1.33 m over
  30 runs (limit 1.2 m); the failing samples had states 0.3-0.5 s old or 4-6 a second.
* `coop_civ_ruin_repair.py [--nofix]` (suite `civ_ruin_repair`, ~2 min, civ_npc): the guest's game
  alone ruins one building of an NPC city (`coop.civ ruinlocal <city>`, tests); within 10 s the
  guest must have the host's ruins and buildings again. `--nofix` (`coop.fix civ.ruin_repair off` (retired in 0.7.15)):
  the ruin stays (BUG-0324).

## Creature proxies and editors at low frame rates (2026-10-30, fix/w14-creature)
<a id="testing-w14-creature"></a>

* `creature_npc_dash` (suite): `DASH_FIXTURE=creature coop_tribe_npc_dash.py`, 4 m/s, guest at 15 fps;
  npc.kinematic off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-161510:creature_npc_dash) (BUG-0281). `DASH_GUEST_CMDS="cmd;cmd"` runs console commands
  on the guest before the dash (experiments).
* `coop.npc pwalk <id> x y z <m/s> <s> [mode]` (guest): walks one proxy with the game's locomotion
  for <s> seconds without the sync; mode bits 1 = MoveTo again every 0.1 s, 2 = set_position to
  itself, 4 = set_orientation every frame.
* `editor_after_swap` (suite, ~2 min): guest at 6.7 fps (`frame.limit 150`), rejoin, editor 3 s later;
  the editor must draw (a screenshot's mean brightness over 25, PIL) and one red cross must leave it.
  creations.editor_after_swap off failed (retired in 0.7.15, BUG-1138: FAIL run 20261030-161437:editor_after_swap) (BUG-0318); `editor_after_load` (`--no-swap`) the
  same without an avatar swap. With the fix the editor opens ~45 s
  after the request at 6.7 fps.
* `coop.ui tree` counts the editor's windows even while it draws nothing (BUG-0318): a test that
  wants a working editor checks the picture (`coop_legless_guest.editor_shown`).
* Pitfall: `cd X && (cmd) & cmd2` backgrounds the `cd` too; cmd2 then runs in the old directory (a
  lab run of the main checkout instead of the worktree, 2026-10-30).

## Space: mirror models and the finale wait (2026-10-30, fix/w14-space)
<a id="testing-space-mirror-model"></a>

* `coop_space_mirror_model.py` (suite `space_mirror_model`, ~1 min warm): the host sends made-up
  model instances (`coop.fleet fakemodel 1`) and spawns NPC ships; the guest's game must not fault.
  `SPORE_FIX_OFF=fleet.model_check` fails with the fault 0x00E98DD0 (BUG-0323).
* A lane's profiles carry state between tests: the Sporepedia cache `Pollination.package` (not part
  of a fixture) grows with every game that meets NPC empires; host and guest profiles of a lane then
  differ in NPC ship models. To find which profile file triggers a lane-only failure, swap the
  profile (`drive_c/users/<user>/AppData/Roaming/SporeKit-<profile>`) with another lane's and bisect
  its persistent files (the fixtures restore only `Games/`). Lane 8's host profile from before the
  fix is kept at `<bottles>/SporeLab8/test-bak-bug0323`.
* `coop_space_finale_wait.py` (suite `space_finale_wait`, ~4 min): the host waits at the core, the
  guest only flies to the gate, the host enters first; its `entries_with` must count it as together.
  `SPORE_FIX_OFF=space.finale_waited` fails (BUG-0320).
## sync_lowfps: vehicles drive round their city (2026-10-30, fix/w15-civ)
<a id="testing-sync-lowfps-round"></a>

* `coop_sync.py --fps N civ` gives the vehicles a new order every sample; since BUG-0326 it is a drive
  round the city (35 deg further on a 45 m circle), not away / back: a reversal every sample flipped
  the host's vehicle 180 deg inside the 0.15 s window and the facing check cannot tell the direction
  of such a turn (p90 38-87 deg with one vehicle and 16 samples). `SYNC_VERBOSE=1` prints each
  vehicle sample's facing error and the host's turn over the window.
* `coop_civ_ai_spawn.py` checks `removed_local=` (the guest's own vehicles it killed), not
  `removed=` (also the mirrors of host vehicles that went away meanwhile, BUG-0327).
## Tribe rejoin coverage and the campaign's member probe (2026-10-30, fix/w16-tribe)
<a id="testing-tribe-rejoin-npcs"></a>

* `coop_tribe_rejoin_npcs.py [--rounds 2]` (suite `tribe_rejoin_npcs`, ~3 min): the guest leaves and
  joins again twice in Tribe (loads the host's world), then must have the host's NPCs near it
  (coop_multi coverage at least 85 %, none missing in the last sample). A scenario test for
  BUG-0328, which it did not reproduce.
* The campaign's sync note, when a kind is out of sync, now holds the worst object's line on the host
  and on that guest (`coop.tribe` for t, `coop.npc list` for n; the guest's has how its mirror is
  driven), for BUG-0329.
* `coop_sync_multi.py --fixture tribe --spawn N`: the campaign's member setup first; a tribe member
  over 2.5 m off on a guest is printed with its `coop.tribe` line on every machine.

## The team test in warm runs (2026-10-30, fix/w17-creature)
<a id="testing-team-warm"></a>

* `team` reuses games (warm). Until BUG-0330 every warm run failed the rescue (the previous run's 60 s
  rescue cooldown was still running in the guest's game). Fixed in the mod (`team.rescue_reset`).
* The regen check puts the guest 1.5 m from the host first and waits for "close (regen)" in the
  guest's `coop.team`: the guest was found ~14 m away in 2 of ~60 runs (BUG-0333, open). The test
  prints both positions before the hunt, after the guest's hit and before the regen check.
* Pitfall: a background `lab.py` that you think you killed keeps its lane: check with
  `pgrep -x python3` and `/proc/PID/cmdline` before starting another run on that lane (two runs on one
  lane gave "TimeoutError" and "instance stopped answering" on 2026-10-30).
## Ground height, a paused guest's city, creature_cadian (2026-10-30, fix/w17-tribe)
<a id="testing-tribe-own-height"></a>

* `coop_tribe_own_height.py [--nofix] [--lift 5]` (suite `tribe_own_height`, ~2 min): `coop.tribe lift 5`
  on the guest takes the host's members 5 m higher in its copy of the snapshots (as a guest's ground
  5 m off the host's, BUG-0329); members standing on the host must stand on the guest (own speed
  under 1 m/s in 90 % of the samples) and not be teleported again and again. `--nofix`
  (`coop.fix drive.own_height off`): 37 of 56 moving, 12-14 teleports each.
* `coop.ground x y z` (any machine): the game's ground radius in that direction, the point's radius
  and its height over the ground.
* `coop_civ_pause_city.py` (suite `civ_pause_city`, ~1 min): a city founded while the guest's pause
  menu is open appears there after Resume (BUG-0331); the campaign's census skips paused guests.
* Fixture `creature_cadian`: a full campaign's own Creature world (Cadian); `CAMPAIGN_FIXTURE_<stage>=<fixture>`
  starts a campaign stage from another fixture
  (`CAMPAIGN_FIXTURE_creature=creature_cadian coop_campaign.py --from creature --to tribe`).
* The campaign's sync check notes "ground height differs" instead of a desync when the worst t / n
  object is in place sideways and at the same height over each game's own ground (BUG-0332).

## Campaign finale: guests that start in the galaxy view (2026-10-31, fix/w18-space)
<a id="testing-campaign-finale-galaxy"></a>

* "Fly to Alice" from the galaxy view goes straight to the core's gate; when everybody else already
  waits there, the core opens at once and that guest is inside the core cinematic a few seconds
  later. The campaign's finale bot assumed every guest starts in a solar system (first "Fly to
  Alice" next to the core, zoom out, second "Fly to Alice" to the gate) and got stuck on the second
  step for the last guest (campaign 20261031-000341, Dave). It now reads `coop.space finale` before
  each step: in the core (or at the gate) it stops, in the galaxy view it does only the gate step
  (BUG-0335).
* Replay of the finale alone with 4 players: `SPORE_LANE=8 python3 tools/tests/coop_campaign.py
  --from space --to space --minutes 1 --players 4 --no-rejoins --finale-from-galaxy` (~10 min;
  `--finale-from-galaxy` puts every guest into the galaxy view first; `CAMPAIGN_FINALE_OLD=1`
  runs the old steps and fails with the [stuck] findings of the report).

## Space bots: windows that pause the game without a caption (2026-10-31, fix/w19-space)
<a id="testing-space-stray-window"></a>

* The small HUD buttons at the bottom left (1440x1080 window): (24, 1054) the pause menu, (84, 1054)
  the Sporepedia, (114, 1054) My Collections / Mission Log. The last two pause the game time
  (finale `busy=1`, `coop.space hp` cine=0 movie=0), take no mouse wheel and no Enter; Esc closes
  them. `uifind` does not report My Collections as shown (its visibility flags stay 0 while it is
  up): look at the paused game time instead.
* The finale tools and the Space play bot close such a window (`coop_space_finale.close_stray`);
  `OLD_FINALE_TOOL=1` turns that off. Test `coop_space_stray_window.py` (suite
  `space_stray_window`, ~2 min): the host opens each window with a real click, then must reach the
  galaxy view with the game running (BUG-0336). Without the close the host never leaves its system,
  which stalled a whole 4-player campaign finale for 25 minutes (20261031-024151).
## Tribe chiefs apart (2026-10-31, fix/w21-tribe)
<a id="testing-tribe-chiefs-apart"></a>

* `coop_tribe_chiefs_apart.py [--nofix]` (suite `tribe_chiefs_apart`, ~1 min): `coop.tribe stack` (host,
  tests) puts every chief onto the host's; 6 s later no two chiefs within 1.5 m on each machine, then
  each player walks its own chief 8 m (select + walk) and it must move 3 m on both machines. A
  scenario test for BUG-0340: it also passes with `tribe.spread_chiefs` off, the game's own
  avoidance parts two stacked chiefs within 1-2 s.
* `coop.tribe` member lines end with `radius=` (the spatial's bounding radius).
* (BUG-0340) The campaign checks the players' chiefs after the Tribe arrival and after a Tribe rejoin:
  on every machine no two chiefs closer than the sum of their bounding radii, twice 8 s apart
  (finding `stack`). With 4 players and both switches off it fails at the arrival (seed 777).

## Cell: guest after a reload, a guest's bite ring (2026-10-31, fix/w22-reports2)
<a id="testing-cell-reload-ring"></a>

* `coop_cell_reload_join.py` (suite `cell_reload_join`, cell fixture, ~1.5 min warm, BUG-0352): the
  host moves 80 m away (`coop.pool tp 80 0`), saves, `coop.share`; the guest's cell must be within
  15 m of the host in both games 20 s after the load. Wait ~8 s after the start first: the guest's own
  join after the fixture load moves it next to the host (it is a new avatar too). A loaded Cell
  world keeps the cell at the start while the game's input lock (the hatch) is on: a move made then is
  undone (seen: the join fired 2 s after the load and the cell was back at (100 100)).
* `coop_cell_bite_ring.py` (suite `cell_bite_ring`, ~1 min, BUG-0350): the ring is read from the
  game's cell UI rollover pool (`ring=` in `coop.pool kill` / `coop.pool cell`), the host's own bite
  is the control. A creature that fled has no GFX on the guest for a while after the guest was
  teleported to it: the test waits until `gfx=` is set (the game shows no ring without it). The
  `onscreen=` field (world_to_screen) is not reliable on the headless lanes.

## A guest without the Creepy & Cute pack (guest_missing_pack, 2026-10-31, fix/w24-parts)
<a id="testing-missing-pack"></a>

* `coop_guest_missing_pack.py` (suite `guest_missing_pack`, `uses_free_lane`: Carol runs on the lab's
  free lane with `bp1content/BoosterPack_01.package` of that lane moved aside and put back at the end).
  The host plays Tiger Horse with the pack part 0x17A60A7F. Checked: Carol (no pack) plays the host's
  Creature world, the model her game reads has no pack part and its species profile is built
  (`coop.creations parts 290229B9`: cc=0 species=1), Bob (with the pack) reads the original part
  (cc=1), no fault, no 0x441F3B. BUG-0354, docs/re/creations.md#creations-part-substitutes.
* The lab's free lane is the first of 2..8 outside the run's lanes and `--skip`: to keep a test on
  lanes 8 / 9 use `--lane 9 --skip 2,3,4,5,6,7`.
* FAIL: creations.part_substitute off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-135611-fix-w24-parts:guest_missing_pack) (BUG-0341's refusal: Carol stays in the galaxy menu);
  with `creations.missing_parts` off too: 0.7.3.1 (0x441F3B, the load hangs).

## Cell: a crowd on screen and the soft-body particle pool (cell_spare, 2026-10-31, fix/w26-cell-spare)
<a id="testing-cell-spare"></a>

* `coop_cell_spare.py` (suite `cell_spare`, 2 players, ~2 min): food 300, then the host puts 1000
  of its cells on a disc of 8 m around its own (`coop.pool crowd <n> <r>`): over 256 cells in both
  games' active areas (20 x 15 m at that level), the cell graphics pool's capacity. Checked in both
  games every 4 s for 12 s: `coop.pool orphans` (used slots of the particle pool no cell's list holds,
  the game's own pool and lists; with the fix off 600-1500 within 4 s, all allocated at 0xE5CC88) and
  `coop.pool parts` (cells holding the spare slot 1499, NaN cells; also `gfx=<live>/<capacity>`,
  `soft_refused=`), then the end of Cell (food 1000, the captions, History) with the guest's fps from
  its frame counter (> 10) and the guest in Creature. BUG-0355, docs/re/cell.md#cell-gfx-pool.
  FAIL: cell.gfx_full off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-180500:cell_spare).
* The crowd itself kills cells in both games, fix on or off: crammed cells are pushed out of the
  world and destroyed by the cell update 0xE7C080 (DestroyCell from 0xE7C3E6, 1000-1700 in 12 s),
  the host's live cells fall to 400-800 and the guest's mirrors with them. Not a fix effect (same
  callers and counts with the fixes off); do not assert on the number of mirrors after a crowd.
* Not reproduced in 2 players: the campaign guest's 3 fps. A 2-player crowd keeps 60+ fps with the
  fix off. Tried and dropped: filling the pool with particles nobody holds (`coop.pool particles`
  after `zap`: only 20-45 cells shared the spare), making the guest's mirrors bigger (cells without
  a graphics object never re-tier), `crowd` with a 25 m disc (bigger than the active area).
* `coop.sample [ms] [top]` (debug.cpp, runs on the console thread: SK_CMD_ANY_THREAD |
  SK_CMD_NOT_ON_MAIN): suspends the game's main thread every ~1 ms and prints its most frequent EIPs
  (`self:`, 16-byte buckets at 0x400000 addresses) and the image addresses found in the top 2 KB of
  its stack (`stack:`, once per sample). Registered with the default flags (main thread) it
  suspended itself and froze the game for good: the watchdog's hang report showed c_sample on the
  main thread. Nothing that takes a lock may run while the thread is suspended (no allocation, no
  ReadProcessMemory: the stack is copied with memcpy up to the TEB's StackBase).
* `coop.pool orphans` also counts DestroyCell calls by caller module+offset and whether they gave
  the cell's particles back; `coop_campaign.py` now passes SPORE_FIX_OFF to the extra players
  (Carol, Dave) too.
* cell_particles (BUG-0355 follow-up): the guest's own cell is invulnerable for the rounds (bites and
  a knock-out's respawn moved it 5-18 m in a round) and may move at most 20 m in a round (16 rounds;
  invulnerable, with the fixes, the crowd still shoved it up to 10.8 m in 1 of 12 runs;
  `--no-fill`: the same churn without a full pool, suite `cell_particles_nofill`, extended). Do not
  trust a handful of smooth runs here: all fixes off gave 4 smooth runs in one lab and 6 of 12 with
  steps in another.

## Creature: the ability bar after the own creature swap (ability_bar, 2026-10-31, fix/w27-creature-fault)
<a id="testing-ability-bar"></a>

* `coop_ability_bar.py` (suite `ability_bar`, 2 players, ~3 min): the guest plays each of its own
  creatures once (`coop.creations choose creature <key>`, waits for `coop.avatar key=`) and reads
  its ability count by calling the avatar's vt 0xB0 through `call`; the biggest one gets a bar built
  by the game (`coop.creations bar rebuild`, the game's own builder, as at a stage start), then the
  guest takes the smallest one. Checked in the guest's game memory (`mem.read` of
  `SporeCoop::AbilityBar_ptr`): no slot past the avatar's abilities, and the bar is the one the game
  builds for this avatar; then W / 1 / 2 / E are pressed and no game may have a caught fault.
  BUG-0358, docs/re/creature.md#creature-ability-bar. FAIL: creations.ability_bar off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-205235:ability_bar).
* The fault itself (0xD4A397) needs garbage past a species' ability array and is not deterministic:
  with the fix off the slots past the abilities are there every run, the key presses faulted in the
  campaign but not on the fixture (the read found zeros or valid pointers). The test fails on the
  slots, the fault check is extra.
## A share save written on a planet: space_share_landing (2026-10-31, fix/w27-space-fault)
<a id="testing-space-share-landing"></a>

* `coop_space_share_landing.py` (`space_share_landing`, ~1.5 min, space fixture, BUG-0357): the host
  is in its solar system, the guest leaves and joins again, `coop.worldfix landsave 300` lands the
  host's ship (LandOnActivePlanet) 0.3 s after the share save is posted, then the host takes off.
  On the guest's own game after the load: no caught fault (and none in the next 15 s), its ship not
  on a planet, in the host's system. world.share_planet_save off failed (retired in 0.7.15, BUG-1138: FAIL run 20261031-204700:space_share_landing) (~1000 faults in
  15 s at 0x00EBDD12, the guest on the planet; labs 20261031-204700, 20261031-204721 with
  `LANDSAVE_MS=700`). A landing in the frame of the post (`landsave 0`) does not reproduce: the
  game drops that save and nothing is written (lab 20261031-204503 passed with the fix off).
* Thousands of caught faults at one address in a campaign's findings with a guest's ship on a planet
  the host is not on: look at the host's log for a "saving for the share" line followed by a
  "stage: Space 80... -> Space 40..." line before its "save: N objects of ours" line.

## What the other player sees, frame by frame: coop.track and puppet_walk (2026-11-01, fix/w29-puppet-move)
<a id="testing-puppet-track"></a>

* `coop.track start|stop|count|dump [from] [n]` (main thread, BUG-0360): every frame in the
  Creature stage, one row for the own avatar (who 255) and one per partner puppet: time, state
  flags, the driver's teleports, the game position after the mod's driving, the position the game
  drew (the puppet's position before this frame's driving: the mod's frame runs at Present, after
  the drawing), the interpolated target, the game's speed of the creature, the partner's reported
  speed, the main animation id, the animation's walk gait state, +0x137, the speed state +0xF98, and
  whether / where it is on the screen (docs/re/creature.md#creature-puppet-walk). A ring of 30 000
  rows; `dump` in pages of 1500.
* Measure the drawn position, not the one after the mod's write: this branch's first numbers read
  after the write and showed SetPosition "exactly on the path" while the drawn puppet trailed 2 m.
* `coop_puppet_walk.py` (suite `puppet_walk`, ~1.6 min cold): one player walks ~25 s by WASD holds
  and clicks on the ground, turning back when more than 12 m from the other (seeded: `--seed N`
  repeats the walk), the other's camera keeps it on the screen (right-drags), the track is read
  back (saved to `out/lane<N>/track/*.json`), both directions. Checks: no frame step beyond 3x the
  walker's top speed (min 0.75 m), in 0.1 s windows at most 5 % standing (< 0.3x the
  speed of the walker's path, the interpolated target: an avatar turning on the spot reports a
  speed) and at least 85 % at 0.6-1.4x, the walk gait on in at least 80 % of the moving frames on
  the observer's screen (at least 150 of them). `PUPPET_WALK_CMDS="cmd;cmd"` runs console commands
  on both games first. creature.puppet_walk off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-010809-fix-w29-puppet-move:puppet_walk).
* Pitfalls: a creature behind the observer's camera is animated rarely (its gait value says
  nothing there); the main animation id is no walk measure for puppets; the walker's top speed in
  the fixture is 4.75 m/s; WASD turns (W+D) curve at top speed, where a puppet that only walks falls
  behind; screenshots of the puppet are hard to judge (Kooks of the same colour around, and
  `coop.targets all` gives the tag point).

## NPC proxies frame by frame: coop.npctrack, npc_walk (2026-11-01, fix/w30-npc-walk)
<a id="testing-npc-track"></a>

* `coop.npctrack start [radius m]|stop|count|dump [from] [n]` (main thread, BUG-0361): every frame,
  on a guest one row per NPC proxy within the radius (default 40 m) of its avatar (Tribe: its player
  tribe), on the host one row per own NPC (`how` 4, the reference). Columns: t id how (0 driven, 1
  placed by npc.kinematic, 2 killed, 3 walked by npc.walk / npc.walk_tribe, 4 host) flags tp, the
  drawn position (before the mod's driving), the position after it, the interpolated host target,
  the game's speed, the host's speed, the distance to the centre, the animation id, the walk gait
  (two ints), +0x137, +0xF98, on screen, screen x y. A ring of 200 000 rows; `count` prints the centre.
  `coop.npctrack walk <id> x y z <m/s>` (host): the game walks host NPC #id there (SetDesiredSpeed +
  MoveTo, as its AI does). `coop.npctrack variant N` (guest): how npc.walk moves (0 the fix, 1 place
  only, 2 MoveTo + teleport with the mark, 3 never teleport when the game loses the place).
* `coop_npc_walk.py [--seed N] [--wander s] [--walk s] [--flee s]` (suites `npc_walk`, ~1.8 min,
  creature; `npc_walk_tribe`, `TRACK_FIXTURE=tribe`, ~2 min): 15 s of the NPCs' own wandering, 30 s of
  up to 4 NPCs walked by the host's game to points around the guest (Tribe: around where they were)
  at 2-6 m/s, 15 s after the host hit two of them; the guest's camera keeps one walker on its screen.
  Checks over the 0.1 s windows where the target moves: no frame step on the guest's screen beyond 3x
  the top speed times the longer of this and the previous frame time (the game moves a creature by the
  previous frame's time: 0.74 m between samples 42 ms apart after an 86 ms frame; off the screen the
  game updates far creatures in bursts: counted only), <= 5 % standing, >= 85 % at 0.6-1.4x, walk gait
  >= 80 % of the moving frames on the guest's screen. Windows in which the host's path itself jumped
  (a late state, the extrapolation corrected: 1.3 m in one frame on a loaded guest) are left out and
  counted. Tribe (herd mates push each other, 36-60 fps, more late states): >= 75 % matched, up to 3
  steps under 2.5 m, and the drawn proxy's median distance from the host's path <= 0.1 m (fix on
  0.01-0.03 m, off 0.23-0.33 m). The per-frame rows go to
  `out/lane<N>/track/npc_walk_<fixture>_<time>.json` (with the host's rows and the phases).
  `NPC_WALK_GUEST_CMDS="cmd;cmd"` runs console commands on the guest first (`frame.limit 66`: 15 fps);
  `NPC_WALK_INTRO=1|2` plays the menu intro on the guest first (2: and makes its proxies again).
  npc.walk off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-080452-fix-w30-npc-walk:npc_walk#1) the creature test (gait 3-5 %), `npc.walk_tribe` the Tribe one
  (matched 72-77 %).
  BUG-1094: also a thrown proxy (placed in the air, coop.npctrack how 5, while its target moves over 0.05 m in the
  frame) stands in at most 15 % of those frames, on the screen or off it, judged from 20 such frames on: the flee
  hit throws a walker on the host in about a third to a half of the runs at 52-67 fps (none in 7 runs at 20-35 fps on
  a loaded lab). Failed on 0.7.14 before fix/w49-throw: 128-148 of 166-174 frames standing (lab 20261113-221929); the
  "no jump" check saw it only when the walker was on the screen near 60 fps. `SPORE_FIX_OFF=drive.agl_extrap` fails it
  again in a run with a throw (lab 20261113-234018 #3: 39 of 53). Unit twin: net_tests test_agl_extrap.
  A jump the host's own NPC made too (its game puts a thrown NPC onto its ground at the landing, 2.8 m in one frame:
  host rows within 0.5 s, at least half the guest's step) is listed as "the host's NPC jumped too", not judged.
* Pitfall: a creature far from the camera is updated in bursts (no movement for 0.5 s, then 1 m at
  once); judge what the player sees (on-screen frames), report the rest.
## Tribe members frame by frame: coop.track in Tribe and tribe_walk (2026-11-01, fix/w30-tribe-walk)
<a id="testing-tribe-walk"></a>

* `coop.track` in Tribe (BUG-0365): one row per member of the player tribe per frame, `who` = its
  owner and the member id in the last column. Column order of `coop.track dump` (stable; new columns go
  at the end, parsers take `len >= ` the columns they know): t who flags tp px py pz dx dy dz tx ty tz
  gv rv anim gait gait2 moving speed_state vis sx sy (23), hd ht (24-25, BUG-0366: heights over this
  game's ground), id (26, BUG-0365: the Tribe member id, 0 in Creature). On the host its own game's members (the target = its position, `rv` = its game
  speed); on a guest the mirrors: the drawn position (before the mod's driving), the target the
  driving aims at this frame and `rv` = the speed of that host state. The ring holds 60 000 rows
  (~2 min with 6 members at 70 fps).
* `coop_tribe_walk.py` (suite `tribe_walk`, ~2.5 min cold; `tribe_walk_mobile` nightly: SPORE_NET=mobile,
  both games at 30 fps): the host spawns 3 members (3 each), a player walks its members ~30 s by
  box-select (one or the group) and right-clicks on the ground 220-420 px off, sometimes a new order
  before they arrive; the other keeps them in view with the minimap. Both directions; the guest's own
  members are mirrors too (`guest sees its own members`). Checks per view of mirrors: no frame step over
  3x the top speed x max(this frame, the frame before) (min 0.75 m); 0.1 s windows standing <= 5 % and
  at 0.6-1.4x the speed of the target's path >= 85 %; in the frames whose target moves at 1-5 m/s
  (starts and ends of walks) the drawn step off the target's step of the frame before (what a frame
  draws was placed in the frame before) by more than half of it + 1 m/s x the frame time in <= 10 %
  (0.7.3.3: 14-29 %, the fix 1-5 %, the host's own game 0-5 %); walk gait >= 80 % of the frames on
  screen. Metrics tried and dropped: per-frame speed against the state's reported speed or a +-0.1 s
  path (the host's own members start and stop within one frame, and the frame pacing makes single
  frame speeds noisy: both flagged the host's own game in up to 24 %). The
  host's own game is printed as the reference. `--fps N` caps both games,
  `--dir host|guest`, `--seed`. tribe.mirror_walk, tribe.mirror_time off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-233335:campaign_ct#1).
* A loaded machine (lab load 31 on 12 cores, 2026-11-01): the observer's frames jitter 25-120 ms and
  5-19 % are over 0.1 s; the steps then say nothing about the driving. The test leaves out the steps
  within 0.2 s after a frame over 0.1 s and, when more than 3 % of the observer's frames are over 0.1 s,
  prints `NOT MEASURED` and skips the window and stop-and-go checks for that view (calm runs: 0-2.2 %,
  also the failing runs of the 0.7.3.3 driving: 0.1-1.6 %). Under 40 frames at 1-5 m/s (a few walks at
  30 fps) the stop-and-go check is skipped the same way (the 0.7.3.3 driving's failing runs: 98-1116).
  Steps within 0.2 s after a jump of the target itself (faster than 1.5x the top speed: over a mobile
  network a late or lost state corrects the extrapolated path by 0.3-0.8 m in a frame) are left out
  too: the driving smooths such a jump on purpose, and the "step against the target's step" check
  flagged that smoothing (10 % in a passing run; the 0.7.3.3 driving's runs still fail with it).
* Pitfalls: the lab's games ran at ~70 fps (14-15 ms frames), not 30; the minimap's camera jumps give
  100-230 ms frames, and the next frame draws the way made up (allow the frame before's time); a click
  on the ground near a tree or a member gives no walk (the test logs `nothing`).
## Log gates: what the games' own logs say fails a test (2026-11-01, feat/w30-lab-gates)
<a id="testing-log-gates"></a>

Up to 0.7.3.3 the lab read only the test's own output (`faults:` lines, `RESULT:`): a passed test
could hold `sync-check: MISMATCH` lines, hitches and address space trouble in its game logs, and
186 passed results did. `tools/lab.py run_one` now judges the lines the lane's games wrote during
the test (`tools/loggates.py`):

* **Which lines**: at the test's start the lab takes each game log's size and first line
  (`loggates.log_marks`, stored as `log_marks` in results.json); afterwards only what follows that
  offset counts, so a warm game's log with an earlier test's lines is no problem. A game that
  started again during the test (another first line) wrote a new log: all of it counts. Extra
  guests' logs (instances 20+N / 30+N) count when written since the start.
* **sync-check**: a `sync-check: MISMATCH` line (the mod's own digest compare found a difference
  that lasted 3 s; docs/REPORTING.md). Tests that force one on purpose print
  `LAB-MARK sync-force on|off <time>` around it (`twoinst.lab_mark`, used by coop_diag.py): the
  gate leaves out MISMATCH lines from 1 s before `on` to 15 s after `off`.
* **hitch**: `perf: hitch N ms (<activity>)` with N over 2000 while a stage is played: not when the
  activity says loading, saving, receiving, editor, cinematic, vote or nothing controlled, not in
  the galaxy menu, not within 20 s of a `stage:` / `world: loading` / boot / "game saved box" line,
  and not 2000-2039 ms (SporeKit's frame source switch: Present lost for kPresentLostSec = 2 s,
  frames come from the game loop; 54 of the 66 in-play hitches over 2 s in the recorded logs were
  exactly this step).
* **mem-low**: `mem: the game's address space runs low` (diag_stats.cpp: under 300 MB free or a
  largest block under 48 MB).
* **as-slope**: the free address space of the per-minute `perf: fps avg ...` lines, least squares
  per stay in one stage of one process (a new segment at every `stage:` line / load / boot; the
  first sample of a segment and samples within 90 s of its start are the load's own growth; at
  least 4 samples over 3 minutes): a loss over 25 MB/min fails. Recorded passed runs: 99 % under
  6 MB/min, at most 7 (campaign games); BUG-0307's leak was ~350 MB/min.
* **monitor**: `MONITOR-VIOLATION` lines of the invariant monitor (#testing-monitor).
* Per test in suite.py: `gates={'hitch_ms': 5000}` (a threshold of `loggates.DEFAULTS`),
  `gates={'off': ('hitch',)}`, `gates=NO_GAME` (unit, win_unit: the lane's idle games are not
  theirs); `allow=[allow('sync-check', 'BUG-NNNN', 'reason', stage='Tribe', kind='p apart')]`
  (also `who=`, `match=` a regex; gate `monitor` with `kind=<invariant>`); `ALLOW_ALL` for every
  test. An allowed finding is printed as `allowed ... [BUG-NNNN: reason]` in the lab's output and
  in summary.md's "Log gates" section, never silent; gates_selftest.py checks that every allow names
  an existing ticket and a reason.
* `SPORE_GATES=report lab.py run ...`: the gates only report (`report only` lines), `off`: none.
* `lab.py gates` (= `tools/loggates.py report`): the gates over every recorded result of the main
  checkout and the worktrees, report only. Recorded results have no offsets: their window is the
  test log's last write minus the test's seconds, and the game clock is matched to the lab's in
  half-hour steps (Wine's clock was an hour ahead of the lab's on 2026-10-29: last line 23:01,
  copy 22:01).

First report (2026-11-01, 3980 results with game logs, 3438 passed): 185 passed results would
have turned red, 182 of them on sync-check, 3 on hitches (3.4-4.0 s in Civilization,
campaign_space), none on mem-low or as-slope. Red in most of their runs: campaign_space 45/45,
campaign 21/24, npc_far 15/15 (Creature `p0 10.7` apart on the guest: the host's puppet ~10.7 m
from the host), npc_pooled 9/11 (the same), cell_pause 6/6 (Cell `c missing`), space_finale_wait
4/4 (Space `p0 20.7` apart), guest_editor_hold 3/3, cell_far_guest 8/14, campaign_tribe 20/50,
campaign_short 18/74; rarely: chaos_tribe 4/89, tribe_coop 1/90 (Tribe `p apart`), cell_particles
1/87. diag_cell / diag_creature were the forced mismatch (now cut out by LAB-MARK). The kinds per
stage: Civilization `v missing` (35 results), Cell `c missing` (31), Tribe `p apart` (31),
Civilization `p apart` (29), Creature `p apart` (27), Space `p apart` (25), Space `p missing` /
`p extra` (12), Tribe `t missing` (10), Creature `n missing` (9), Tribe `n apart` (8), Cell
`cell food total` (5), Space `s missing` (4). Each needs a fix or an allow entry with a ticket
before the suites that hold it are green with the gates on.

## The invariant monitor: checks while a test plays (2026-11-01, feat/w30-lab-gates)
<a id="testing-monitor"></a>

`tools/tests/monitor.py`: `twoinst.watch()` (every `twoinst.start`) starts a thread over the
test's games, `coop_multi.start_extra` adds the extra guests (party, campaign). Every 5 s it reads
the new lines of each game log (the mod's `trace:` lines, every 10 s per machine, with the shared
session clock `[s T]`) and evaluates:

| invariant | violation (each needs its state on several lines in a row) |
|---|---|
| together | two machines' own trace lines say the same stage and world (both playing: avatar, no vote, in world) for 20 s, but one's partner line says `same_place=0`; `world=-` (world 0, the Space galaxy view) is no place ([testing-monitor-nowhere](#testing-monitor-nowhere)) |
| puppet | a partner line with `same_place=1`, alive and in a world, `puppet=hidden: not spawned (yet)` or `state older than 5 s` on 2 lines |
| link | clean network only (no SPORE_NET): resends / sent between two lines over 0.5 (at least 50 sent), `pending` over 400 or a state 5 s old in the same place, 3 lines in a row |
| totals | the shared totals of the own lines (dna in Creature, the stage's `food=` / `money=` ...; `(unsynced)` values left out) of a guest outside every value the host had within 6 s, beyond 1 point or 2 %, on 3 comparisons spanning 20 s |
| hp | a partner line's `hp=a/b` (the state received) differs from that player's own line (max hp, or hp by more than 1 or 10 %) while the player's own hp is steady for 12 s, 2 lines |
| objects | `tiles: ... cell pool N/M` over 90 %; with `monitor={'census_period': 60}` also `coop.census` counts over `OBJECT_LIMITS` (c 4000, v 800) or over 3x the first count + 200 |
| stage_apart | a guest plays another stage / world than the host (both playing, the host not away; not two star systems in Space) for 90 s |

A violation is printed once per episode as `MONITOR-VIOLATION <invariant> <who>: <text>`;
`Checks.result()` reads the logs once more first. The lab fails the test on these lines (log gate
`monitor`, allowed per test by `allow('monitor', ticket, reason, kind='hp')`). `SPORE_MONITOR=off`
or a JSON dict of `monitor.DEFAULTS` overrides (suite.py `monitor=`); `SPORE_MONITOR_SKIP=hp,link`.

Calibration over the recorded passed results (`monitor.py report`, 2026-11-01): campaign_space
totals 42 (Civilization `money`: the host 10960, both guests 10590 for 20+ s, beyond the 2 % that
party.check_res allows), stage_apart 11 (a guest still in Civilization 90 s after the host entered
Space), link 3; campaign link 2, totals 2; cell_rejoin_leave link 4 (pending 600 after rejoins);
single ones in campaign_short, nest_species (puppet: state older than 5 s), chaos_tribe, ui_status,
chaos_creature_long. Every other test: none.

Hooks (inactive until the mod writes their field; `monitor.NEEDS` has the exact text). New fields
go at the END of a trace line (after `pending=` / `editor_pending=`) so today's parsers keep
working. Update 2026-11-01 (feat/w32-monitor-diag): the mod writes all of them now and the rules are
active, see [testing-monitor-fields](#testing-monitor-fields); the list below is the original plan:

* drawn (audit M1/M2): partner line `drawn=(x y z)`, the puppet's position read back from the game
  object (not the interpolation target); compared with the partner's own `pos=` at the same session
  time (3 m Creature / Tribe, 6 m Civ, 12 m Space). coop.track has drawn positions per frame for
  Creature puppets, but timed from the track start on the local clock: session-clock rows would
  also allow a per-frame jump check.
* ground (M3): own and partner lines `agl=<m>`, height above the terrain under the avatar /
  puppet; violation below -0.5 m or above 3 m while not jumping, flying, swimming or in Space.
* puppet_hp (M4): partner line `puppet_hp=<hp>/<max>` read from the puppet creature itself (what
  the health bar shows; modes.cpp pins puppet health to its max today).
* posse_damage (M8): a log line on the hit player's game `coop: damage: <player id> hit by <kind>
  owner=<host|guest id|npc> posse=<0|1> amount=<hp>`; violation: damage from a posse / pack / ally
  member (npc.cpp forwards any non-avatar, non-puppet hit on a guest puppet as MSG_DAMAGE).
* unlocks (M15): own line `parts=<count>:<hash>` of the unlocked creature parts; violation: a
  guest's count under the host's 60 s after an unlock in a shared world.

## Degraded conditions: frame caps, a network per guest, bursts (2026-11-01, feat/w30-lab-gates)
<a id="testing-degraded"></a>

* `SPORE_FPS=host:30,guest:15,extra:20` (or one number for every game; `extra1` / `extra2` one
  extra guest): `twoinst.start` and `coop_multi.start_extra` cap the frame time with `frame.limit
  <1000/N ms>`. Such games are not reused by the next warm test (lane_state `fps`).
* `SPORE_NET` (tools/tests/netem.py) now gives every guest its own UDP proxy and port (lane N:
  Bob 47900+N, Carol / extra1 47920+N, Dave / extra2 47930+N; `coop_multi.join_cmd`): a proxy
  knows one guest address, so 3-4 player parties over SPORE_NET sent every extra guest's packets
  to the host from Bob's proxy before. Each proxy has its own random stream.
* New keys: `burst_every=S,burst_s=S,burst_loss=F` (Gilbert-Elliott in time: good state S s on
  average, exponential, then a burst of burst_s s losing F of the packets), `spike_every=S,spike_s=S,
  spike_ms=MS` (latency spikes every ~S s +-30 %), `step=AT:MS[/AT:MS]` (the base delay from AT s
  after the start), `rate=KBIT,queue=MS` (a bandwidth cap per direction; a packet that would wait
  over MS ms, default 300, is dropped). A misspelt key is refused (it was silently ignored).
* Presets from the players' logs (rtt 70-150 ms, spikes to 400+ ms, bursts of 10-30 % loss):
  `players` (delay 50 +- 25 ms one way: median rtt ~100 ms, 99.5 % ~540 ms; bursts of 20 % for
  ~4 s every ~45 s; spikes +200 ms for 3 s every ~60 s), `players_bad` (rtt ~150 ms, 30 % bursts
  every ~25 s, spikes every ~30 s, 2 Mbit/s), `burst` (rtt 70 ms and 30 % bursts every ~20 s),
  `lowband` (512 kbit/s), `step` (rtt 70 ms, 400 ms from 30 s to 60 s). The old `dsl` / `mobile` /
  `awful` are unchanged.
* `netem.Model` decides each packet with its own clock: gates_selftest.py checks the loss,
  burst, spike, step, rate and duplicate statistics offline and two guests through two proxies.

## Coverage, fix switch claims and the players suite (2026-11-01, feat/w30-lab-gates)
<a id="testing-coverage"></a>

* `lab.py run players`: generated variants (suite.py `VARIANTS`, `VARIANT_TESTS`, `FOUR_P`) of
  creature, team, tribe_coop, cell_coop, civ_coop, space_coop, puppet_walk, npc_run_hp, sync,
  select, party_creature4, party_tribe4, party_space4 as `<test>_fps15` (guest at 15 fps),
  `_mobile`, `_burst`, `_fps15burst`, `_players` (the players preset), plus party_cell4,
  party_civ4, multi4, npc_multi4 (four players) and their `_players` runs. 73 tests, cold, not in
  full / nightly. The older hand-made `<test>_mobile` nightly tests joined the suite.
* `lab.py coverage [--days 7]`: every suite test with its last recorded run (main checkout and
  every worktree's out/lab), its result, how often it ran and passed; `NEVER RUN` first. On
  2026-11-01: 83 never ran, 11 outside the new players suite: chaos_cell_long, chaos_civ_long,
  chaos_space_long, chaos_tribe_long, chaos_tribe_awful, legless_guest_dontsave, play_civ,
  play_space, play_tribe, rejoin_awful, rejoin_race_long.
* `lab.py fixcheck`: every "SPORE_FIX_OFF=x fails" claim of suite.py (on an add() line or in the
  comment right above it) against the recorded runs of that test whose output switched x off
  (`SPORE_FIX_OFF: x off`): confirmed by a FAIL run, CONTRADICTED when it only passed, unverified
  without a run; exit 1 on a contradiction. 2026-11-01: 47 confirmed, 1 unverified (update_leak,
  core.update_unwind), and leave_avatar's world.leave_avatar claim was contradicted (5 PASS runs,
  lab 20261029-085208 / 085452 / 085805-fix-w6-avatar; BUG-0264 records no-fail-run): the comment
  now says so.

## Release rule: what must have run on the release commit (2026-11-01, feat/w30-lab-gates)
<a id="testing-release-rule"></a>

Before a tag `vX.Y.Z` (AGENTS.md 4):

1. On the release commit itself, with the log gates on (`SPORE_GATES` unset): `smoke`, `full` and
   `multi` passed (allowed findings are fine, each has its ticket). Check:
   `tools/lab.py coverage --commit <commit> --require smoke,full,multi` (exit 0).
2. Since the previous release, on a commit with the release's mod code (no change to mods/ or sdk/
   after it): `nightly`, `extended`, `players` and one whole `campaign` (or `campaign_short` three
   times). `lab.py coverage` shows no `NEVER RUN` and nothing "not run for" more than the cycle in
   these suites; a test that cannot run (a lane, a fixture) is named in the release notes.
3. `tools/lab.py fixcheck` has no CONTRADICTED claim.
4. `make test` passed (it runs lab_selftest.py and gates_selftest.py).
5. The key frame review of the final check's run passed: `tools/frames_review.py <run>`, the sheets looked at
   by an agent by the checklist of [key frames](#testing-key-frames), every finding a ticket.
## Creature health between players: coop.hp, partner_hp, party, brain_hp (2026-11-01, fix/w30-creature-hp)
<a id="testing-creature-hp"></a>

* `coop.hp` (main thread): `own: hp=<health>/<GetMaxHitPoints> level=<brain level> species=
  player_species= same|other base_game=<the game's BaseMaxHitPoints without the fix>`, then
  `puppet <id>: hp=<game health>/<game max> reported=<state>`: what each game shows, not mod counters.
  `coop.hp pack` lists the host's pack members with `from_partner=` (AI stimuli naming a partner's
  puppet), `coop.hp attack <player>` sends the host avatar's attack message on a puppet.
* `creature_partner_hp` (~45 s cold, warm-capable): `coop.team hit` is a real TakeDamage on the own
  avatar; the pack regen (2 %/s of max next to the partner) moves health between the two reads, the
  test allows 8 % of max.
* `creature_party` (~45 s warm): `coop.npc recruit` + `gonpc 3` + the guest's `gopos` puts all three
  together; the recruit walks to the host on its own only sometimes. While a brain-upgrade cinematic
  plays (`coop.status`: `cinematic F6A4B1E1 playing`) hits on the host's NPCs land with no health
  change: close the captions (Enter on both) first.
* `creature_brain_hp` (~65 s, cold): 250 DNA on the host (`AddEvolutionPoints f:250`) gives level 1 on
  both games through the DNA sync; Enter closes CRG_BrainUpgrade1 on each. The guest plays its own
  creature in the fixture (creations-guest: Kirgle, species health 6).
## Creature: the guest's own editor's locked parts and a guest's view of pack paints (2026-11-01, fix/w30-progress)
<a id="testing-own-editor-locks"></a>

* `coop_guest_editor_locks.py` (suite `guest_editor_locks`, ~70 s, BUG-0368): the host's
  `coop.vote editor`, the guest's ready, then on the guest `coop.editor`: the open editor (the editor
  game mode from the mode manager's list, id 0xDBDBA1) and its request: `items` (+0x94) must be the
  guest's collected parts and the palette's rule (no items = available) must leave parts locked
  (258 of 312 on the creature fixture; 0 with the fix off). Screenshots `guest_editor_locks.png`
  (locked silhouettes) and `host_editor_locks.png` (the test request of `coop.vote editor` has no
  items: the host's test editor offers every part, the real host's editor is the game's own).
  FAIL: creations.own_editor_items off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-075820:guest_editor_locks).
* `coop_guest_pack_paints.py` (suite `guest_pack_paints`, ~55 s, BUG-0369): one lane, the lane's
  `bp1content/BoosterPack_01.package` moved aside for the whole test (both games without the pack; the
  lane state is marked so the next warm test starts new games); the host plays Tiger Horse with the
  pack's Dottie base and coat effects (header bytes 26..33 of its model). Checked on the guest:
  `coop.creations paints 290229B9` cc=0 with the base substitute 8C077662, the species built, no
  fault; screenshot `guest_sees_host_paints.png` (fix off: the host's creature is black).
  FAIL: creations.paint_substitute off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-080710:guest_pack_paints) (cc=2).
* `tools/crash_triage.py` (BUG-0372): the coop version comes from the crash file's Environment
  (`mods: coop X`) or coop section, never from the Summary's "latest co-op summary" of an earlier
  run; `tools_selftest.py triage` case (g).
## The puppet's height, a weak guest PC and a home connection (2026-11-01, fix/w30-puppet-jump)
<a id="testing-puppet-ground"></a>

* `coop.track` rows end with `hd ht`: the drawn puppet's and the target's height over this game's
  ground (25 columns; `coop_puppet_walk.dump` reads 23 or 25). `coop.track lift <m>` (tests) takes the
  partners' Creature states <m> further from the planet's centre in this game (negative: under the
  ground). `coop.abilities [play <i> | lift <m> | goto <x> <y> <z>]` (tests): the avatar's abilities,
  use one, put it <m> higher (it falls back: half a jump), put it on the ground elsewhere.
* netem (`SPORE_NET`): preset `player` (the 2026-11-01 report: rtt 70-150 ms, spikes, 10-30 % loss
  bursts), written with the shared spike / burst keys of docs/06-testing.md#testing-degraded (the
  branch's own `spike=`/`burst=` keys were merged into those).
* `coop_puppet_walk.py` options: `--guest-fps N` (frame.limit on the guest), `--goto x,y,z` (both
  players to that ground first; `-195,-465,-45` is a slope 0.3-0.5 of the creature fixture, the hill
  at `-205,-447,-118` is rock), `--stand S` (the walker stands after its walk), `--jumps P` (hops by
  `coop.abilities lift 1.5`), `--ground` (checks: the puppet starts the fall animation 0x0692E6A9 at
  most once more than the walker's own creature, and is never drawn 0.3 m under the observer's ground).
* Suites `puppet_slope` (guest 30 fps, `SPORE_NET=player`, the slope) and `puppet_under`
  (`coop.track lift -1`): `SPORE_FIX_OFF=creature.puppet_ground` fails both.
* Pitfalls: the falls happen walking downhill only (flat fixture ground: 0-2 in 40 s even with the
  bug); a run on rock counts nothing (+0x137 is 0 on rock all the time, GetHeightAt is the terrain);
  the spawn moves after a `--goto`, so these tests are cold. Exploration with the fix off on the slope
  gave 4-7 falls per 40 s, so one FAIL run is not guaranteed every time (the check allows 1).

## Walks far from the start stay on land; shared DNA notices (2026-11-01, fix/w31-creature-gate)
<a id="testing-walk-on-land"></a>

* `coop_npc_pooled.land_path(con, a, metres)`: of 16 directions the one whose lowest ground along the
  walk is highest (`coop.abilities ground x y z`: the terrain radius there, no move) and its height over
  the water (`SEA` = 499.2 m on the creature fixture); `walk_to(con, a, b, t)` puts the avatar onto the
  ground (`coop.abilities goto`); `drawn_apart(host, guest)`: how far the guest's game draws the host's
  puppet from the host's own avatar (coop.track column d, after the game's update, not the mod's write).
* Pitfall (BUG-0377): `coop.npc gopos` at a fixed radius (510 m) puts a creature in the air or under the
  ground; over the sea the deep water caption cinematic 5E205931 freezes the host's avatar there and the
  guest's game draws the puppet on the water: sync-check `p0 10.7`. npc_far / npc_pooled walked into the
  sea until 2026-11-01.
* `old_species` (~60 s, cold, BUG-0370): the guest switches its creature (`coop.creations next
  creature`), the host spawns a creature of the old key (`coop.npc spawn`, with `coop.fix npc.strays off`:
  the stray pass removes it within a second otherwise); the guest's census must show a proxy of that
  species. Marks the lane state so the next test starts cold. FAIL: creations.old_species off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-094534:old_species).

<a id="testing-dna-causes"></a>

* `dna_notice` (~60 s, cold): the guest kills a host NPC (`coop.npc hit <id> 100000`), the host one
  (`coop.npc hosthit`); the notification panels read back from `coop.status` (`toast <kind> (...)
  '<text>'`; a text may hold an apostrophe), the `dna: a -> b cause=...` lines of both game logs (read
  from the byte size before the test). `dna_notice_cell` (`--cell`, ~90 s): `coop.pool food N` on each
  side; the meal notices are gathered 15 s, the test waits up to 22 s. A feature: no FAIL twin.
## Setup folder checks and the GitHub API limit (2026-11-01, fix/w31-installer)
<a id="testing-installer-w31"></a>

* `win_unit` (tests/win_tests.cpp) has four more tests:
  * `test_ga_folder` (BUG-0391): a Steam-like Spore folder with `SporeBin` and no `SporebinEP1`:
    `inst::game_root_of` steps up from `SporeBin`, `inst::folder_problem` / `do_install` say
    "Galactic Adventures is not installed", `inst::steam_libraries` reads both formats of
    `libraryfolders.vdf`, `inst::pick_game` returns that folder when no game is found.
  * `test_setup_ga_window` (BUG-0391): the real `SporeCoopSetup.exe` (hidden window) with
    `/dir:<spore>\SporeBin`; the test reads every child window's text with `WM_GETTEXT`
    (`SendMessageTimeoutW`, works across processes) and checks the folder field and the "Game:" line.
  * `test_web_fallback` (BUG-0392): an in-process HTTP server (Winsock, port from `bind(0)`) plays
    api.github.com and github.com: `/repos/<o>/<r>/releases/latest` answers 403 or 429,
    `/<o>/<r>/releases/latest` answers 302 to `.../releases/tag/v<x>` (absolute or relative
    Location), the assets are under `.../releases/download/v<x>/`. Checked: the release is found,
    a pack that does not match `SHA256SUMS.txt` or is of another version is refused, the page is not
    asked while the API works, `do_install` installs, and with both refusing the message names
    `install.bat`.
  * `test_setup_api403` (BUG-0392): the real setup in silent mode (`/S /api:<fake API>`) installs.
  * `test_retry` (BUG-0755): the same server fails the next N requests of one path (`gh_fail`):
    504 / 502 / 503, a closed connection without an answer, a body cut off halfway (Content-Length
    not reached), 429 with `Retry-After`. Checked: SHA256SUMS.txt answering 504 twice, the pack's
    connection closed twice, its body broken off once and the API answering 502 once all download;
    a 429 with `Retry-After: 1` is waited for, one with an hour is not (the release page answers
    at once); a 404 is asked once; a path that keeps answering 504 is asked 3 times and the error
    says `504 ... (after 3 attempts)`; a retried pack that does not match `SHA256SUMS.txt` is still
    refused. The waits are 50 / 150 ms (`upd::g_retry_unit_ms`).
  * `test_setup_retry` (BUG-0755): the real setup (`/S`) while SHA256SUMS.txt answers 504 twice
    installs, and its `/log:` has `attempt 2 of 3`.
* Switches: `win_unit.py --old-ga` (setup-only `inst::g_ga_fix`, the setup's `/oldga`),
  `--old-retry` (`update.retry`, the setup's `/oldretry`: one attempt; `test_retry` and
  `test_setup_retry` must FAIL) and
  `--old-web` (`update.web_fallback`, the setup's `/oldweb`); in the lab `SPORE_FIX_OFF=update.web_fallback`
  and `SPORE_WIN_UNIT_ARGS=--old-ga` do the same. `win_unit.py --setup <exe>` runs the setup tests
  against another `SporeCoopSetup.exe` (under the repository, e.g. `build/main-setup/`: one built
  from `git archive main` fails `test_setup_ga_window` and `test_setup_api403`).
* `update_check.py --api403` (suite `update`, in game, ~4 min): the local server's API path answers
  403; the game must offer and install the next version through the release page (`coop.update`
  shows `via=page`). `SPORE_FIX_OFF=update.web_fallback` switches the fix off after the start's check
  and runs `coop.update check` again: FAIL ("the game finds SporeCoop ..." not met).
* Wine's WinHTTP and the redirect: `request(..., follow=false)` sets `WINHTTP_DISABLE_REDIRECTS`
  and the `NEVER` redirect policy and reads `Location`; when a 200 comes back anyway it takes
  `WINHTTP_OPTION_URL` (where the request ended), so both behaviours give the tag. Wine (lane 4's
  bottle, 2026-11-01) honours the switch: `test_web_fallback` prints "the redirect was not followed"
  (the fake tag page is never asked).
* Seen 2026-11-01 on this machine: api.github.com answered 403 ("API rate limit exceeded", remaining
  0) to the setup; the setup built from main failed with the players' message, the fixed one
  installed 0.7.3.3 from github.com through the release page (`/S` into a fake game folder in lane 4's
  bottle).
## Space: what each game draws of the other's ships (2026-11-01, fix/w31-space-gate)
<a id="testing-space-drawn"></a>

* **Where the sync-check reads**: the digests are built in `g_sess.update()`, the first thing of the
  mod's frame, before any puppet or mirror is driven: they hold what the game's own update made of
  the last write, i.e. what the frame showed (docs/re/space.md#space-pinned-ship-drawn). `coop.sync`
  (console) reads after the write: our own target, not what is drawn.
* `coop.fleet track on|off|dump [from] [n]` (squadron.cpp): every ship each frame at the top of
  `on_frame` on the session clock, `t kind id x y z ox oy oz zoom` (m own ship, p puppet, s NPC
  ship / mirror; ox..oz the ship's mOffsetFromPosition, zoom its mZoomAltitude). The console answer
  is cut at ~32 KB: dump at most ~400 rows per call. Rows come at the game's frame rate (~15/s with
  two lab games on a lane).
* `coop_space_drawn.py [--planet]` (suite `space_drawn`, `space_drawn_planet`): the host, then the
  guest flies with real input (clicks into the view, WASD, on the planet the wheel); per kind the
  drawn rows against the owner's own rows: `now` (same session time, lag included) and `path` (the
  closest point of the owner's path over the 0.5 s before: lag taken out). Checks path p90 <= 3 m and
  `now` <= 0.5 s x speed + 3 m in 90 %. Measured 2026-11-01 (lab 20261101-093823, -094339): in the
  start system and on the planet puppets path p90 0.07-2.8 m with and without the pin fixes (the
  offset is 0 there), mirrors 0-2.5 m; the ships flew 3-11 m/s (clicks and keys move a ship slowly;
  NPC ships up to 123 m/s). It does not reproduce BUG-0378 (that needs the galactic core).
* `coop_space_finale_wait.py` now also tracks both games for 6 s in the core's system after the
  host entered: `core: the host ship on the guest` checked (BUG-0378: SPORE_FIX_OFF=space.puppet_pin
  draws it 21.0 m off, median, lab 20261101-095432; with the fix 0.0 m, lab 20261101-100032), the
  other direction printed only (the guest orbits at ~200 m/s there; BUG-0388).
* Lag at Space speeds (observed, lab 20261101-095432): the guest's ship orbiting at 207-235 m/s was
  drawn on the host 28.6 m (median) behind its own position at the same session time, 0.03 m from its
  path: lag of ~0.13 s, not a desync. The sync-check's fixed 10 m for players flagged such ships
  (`p1 29-31`, campaign planets 10-30 m at 60-100 m/s by the trace positions); `sync.speed_slack`
  allows speed x (0.2 s + the guest's round trip [+ half the owner's]), capped at 1 s / 300 m.
* `s missing` / `p0 missing, p<guest> extra` (the gate report's 12 + 4 Space results) were in world 0 in every recorded host log but two (`s1` missing in space_mirror_model, made on purpose: a host ship whose model the guest lacks gets no mirror, BUG-0323) (the galaxy view,
  where no puppet is shown and no ship mirrored): `sync.no_place` compares no players or ships there.
* CORRECTION (2026-11-01, fix/w31-installer): the first BUG-0391 fix took a Steam `common\Spore`
  without `SporebinEP1` for "Galactic Adventures is not installed". On Steam GA is its own app
  (24720) in its own folder `steamapps\common\spore 24720` (appmanifest_24720.acf "installdir";
  seen on this machine's Steam, `SporebinEP1\SporeApp.exe` 25 066 744 bytes), base Spore (17390) in
  `common\Spore` never has `SporebinEP1`. More win_unit tests: `test_steam_ga_folder`
  (`inst::resolve_root`: sibling `Spore 24720` / the appmanifest's installdir / another library),
  `test_setup_steam_ga` (the real setup's window and `/S` with `/dir:<lib>\steamapps\common\Spore\SporeBin`
  install into `spore 24720`), `test_real_steam` (read only: `win_unit.py` passes
  `--steam Z:\home\...\.local\share\Steam` when that Steam exists; Bottles' Wine sees it under Z:).
  Switch `inst::g_ga_dir_fix` (setup `/oldgadir`, `win_tests --old-gadir`, lab
  `SPORE_WIN_UNIT_ARGS=--old-gadir`). The setup built from c891445 (`--setup build/main-setup/...`)
  fails `test_setup_steam_ga` with "Galactic Adventures is not installed".
## Civ cities, the Civ pointer, money totals and the planet wait in the gates (2026-11-01, fix/w31-civ-gate)
<a id="testing-civ-gates"></a>

* `coop_civ_city_burst.py` (suite `civ_city_burst`, ~60 s warm, BUG-0380): the host founds 3 NPC
  cities with `SpawnNextCity(ex, 1, 0)` (instant: not broadcast, the campaign's shortcut); the
  guest's own game must have every host city (60 m) and every host vehicle id bound to a game
  object within 20 s, and no extra city 15 s later. civ.city_burst off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-094048:civ_city_burst) (the old
  catch-up needs 6 + 15 s per city).
* `coop_civ_cursor.py` (suite `civ_cursor`, ~65 s warm, BUG-0380): the host's mouse goes round a
  circle (`move x y` every ~0.1 s) while `coop.diag sync now` runs; the guest's copy of the host's
  pointer trails 45 m median (coop.sync p0 on both), a pointer at rest matches to 0.0 m. Holding W
  in Civ moved the pointer only for a moment (camera pan stops): use the mouse.
  diag.rts_cursor off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-094724:civ_cursor) (`MISMATCH ... p: 1 apart (p0 74.9)`).
* `coop_space_share_wait.py` (suite `space_share_wait`, cold, BUG-0382): the host lands, the guest
  rejoins; the guest's log must show the host's notice and the host's trace `share_wait=planet`
  within 25 s; after the takeoff the guest loads the host's system. `SPORE_FIX_OFF=
  world.share_wait_notice` fails.
* coop_campaign.py's Civ shortcut founds the remaining cities with `SpawnNextCity(ex, 0, 0)` now (the
  game's own call, broadcast to the guests); `(ex, 1, 0)` was not broadcast and left every guest to
  the catch-up (campaign_space: Civ v missing in 45 of 45 runs). Lab 20261101-110949: no Civ
  MISMATCH, no monitor violation; the run stays red on Space `p apart` (BUG-0378).
* `diag.rejoin_grace` (BUG-0380): the host's sync-check dropped no entry of a player who left, so
  a guest that left and joined again (civ_city_join) was checked on its old schedule, 6 s after
  its world load; now a returning player is first checked 10 s after the join, like a newcomer.
* Monitor (tools/tests/monitor.py): `totals` now always includes the host's trace lines right before
  and right after the guest's (a Civ treasury grows ~400 per 10 s: the +-6 s window often held one
  host line; the 42 campaign_space violations were all such samples, none in a replay now);
  `stage_apart` is no violation while the host's own line says `share_wait=planet|cinematic`.
  gates_selftest.py has both cases (they fail on the old monitor).
## Cell sync-check findings of the log gates: what was a desync (2026-11-01, fix/w31-cell-gate)
<a id="testing-cell-sync-check"></a>

BUG-0379: the first `lab.py gates` report had Cell `c missing` in 31 passed results and `cell food
total` in 5. Per test, with the evidence:

* **cell_pause** (6/6): the test removes the guest's mirrors 12 times (`coop.pool zap 5000`) while
  its pause menu is open; BUG-0348's fix then holds new cells (the broadphase's pending list is
  near full), so the guest really has none of the host's cells until it resumes (`c: 706 missing`,
  `2 objects compared` = the two players only). A difference the test makes, not one a player gets
  (without the churn a paused guest creates a few cells). The rounds are now marked `LAB-MARK
  sync-force on|off` and after the resume the host's own sync-check must count an OK (no MISMATCH):
  `ok 3. after the resume the host's sync-check finds the guest equal`. cell_particles (1/87, the same
  `2 objects compared`) and cell_churn remove the mirrors the same way and are marked too.
* **cell_far_guest** (8/14), **guest_editor_hold** (3/3), **cell_leave** (3/23): every red result
  is from 2026-10-30 runs of fix/w9-* branches, before the cell budget and partner fixes (BUG-0295,
  BUG-0298). guest_editor_hold's: the test's `coop.pool food 1000` jumps several levels; the guest
  had 7 mirrors at s 17.7 and 128 at s 27.7 (the new level's pool still coming). Not seen on 15539ad.
* **cell_sap** (3/31): all three in one run that failed with 1332 caught faults (the BUG-0337 work
  before its fix): a broken game, not the check.
* **campaign_short** (12 `c missing`): the recent one (20261031-181517 #3, Dave: `904 objects
  compared ... c: 14 missing`): four players, the guest held exactly the 900 cells it was sent, the
  check wanted the 900 nearest to the guest's own position, the host had picked them around its
  view centre of the guest (a state late): the cells near rank 900 differ. Fixed in the check
  (`diag.cell_margin`: only the nearest 80 % of the 900 must be there). The 2026-10-29/30 ones
  (`1098 objects compared`, 447 missing) were before the 900 cap. Not run again (four players, long).
* **cell food total** (5: campaign, campaign_short, cell_new_game): the host sends its total every
  0.5 s (MSG_CELL_FOOD) and builds its digest a round trip after the guest's; with food coming in
  steadily both checks 3 s apart caught the guest one meal behind, a different meal each time
  (campaign_short 20261031-103900 #3: host 240 at s 176.9 and 252 at s 179.95, Carol 240 at s
  177.3 and 252 at s 180.4, the MISMATCH at s 180.26). Fixed in the check (`diag.total_lag`: a guest
  value the host had within 3 s before asking counts as equal); both games' totals were equal.

Test `cell_sync_check` (`coop_cell_sync_check.py`, ~2.5 min): B: food 300 crowds the pool (the
host sends the guest 900 of more, `send_capped`), the guest swims to and fro, the host asks for a
check every 5 s; A: the host eats a point every 0.3 s for 20 s. Each phase: no new MISMATCH, at least
3 checks; afterwards the guest holds the host's cells and the same food total. How crowded the
pool gets varies (the send was capped in 0 to 9 rounds of 5 runs): printed, not checked. diag.total_lag off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-095302:cell_sync_check)
fails A (lab 20261101-095302, 20261101-100218: `cell food: host 340.0, guest 338.0`).
`diag.cell_margin` off did not fail in 2 players (lab 20261101-095952: the host capped the send in
only 3-9 rounds; the boundary needs a pool crowded for long, as with four players): its check is
the unit test in net_tests (test_diag_compare) and the campaign log above.

Test `cell_ko_food` (`coop_cell_ko_food.py`, ~1.5 min, BUG-0364): the guest (30 m from the host,
nobody revives it) and then the host are knocked out; while out, the game's eat event for the 2-4
nearest plants on its screen (`coop.pool eat <key>`, EatFood); the food totals of both games must
not grow by them. cell.ko_no_eat off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-093513:cell_ko_food) (+12 per plant on both games). Pitfalls: a
`coop.pool tp` right after the start is undone by the hatch (the test moves again until 15 m away);
the plants it touched drift off the screen or are eaten by the pool (printed only).
BUG-0746 (fix/w46-b1-tribe): while out it also swallows the two nearest meat cells whole (`coop.pool swallow <key>
[kind]`: the game's interaction executor 0xE7E7F0 with kind 10, or 9 on plants when no meat is on its screen; the meal
comes ~1 s later); `SPORE_FIX_OFF=cell.ko_no_swallow` fails (+12 on both games, docs/re/cell.md#cell-ko-swallow).

cell_coop pitfalls found on the way (fix/w31-cell-gate): the `revives=` / `respawns=` counters of
`coop.pool` belong to the game process and survive the warm reset, so the test compares them with
their values at its start (BUG-0396: every warm `--repeat` run failed before); the host's idle cell
can eat a plant in the 2 s of the shared food check, which now allows the host's own `own_points`
(BUG-0395, 1 in 130 runs).

## Creature: eggs at the nests of other species (2026-11-01, fix/w32-nest-eggs)
<a id="testing-nest-eggs"></a>

* `coop.nest` (main thread, BUG-0384): `objs [r]` lists the game's eggs, fruit and nests within r m of
  the avatar (`egg <ptr> pos= over_ground=<over the terrain> state= hatch= herd= family=<the avatar's
  herd> serial= mirror_of=<the host's egg serial for an egg of ours>`); `herds`, `herd <h>` (members,
  egg layer, eggs to lay, the herd's eggs); tests: `kill <h> <n>`, `respawn <h> <ms>` (+0x11C),
  `target <h> <n>` (+0xF4), `hatch <egg> <ms>`, `eat <egg>` (cEgg::SetState(4), what the eat node does),
  `look x y z [d]` (the avatar d m from a point, for screenshots). No args: the sync counters.
* `nest_eggs` (`coop_nest_eggs.py`, ~50 s warm, ~95 s cold): the nearest nest of another species misses
  2 members (`target` + 2, `respawn` 2 s); the game's own layer lays 2 eggs within ~20 s. Killing members
  does not work as a trigger: corpses stay members for minutes. An egg in the nest's bowl lies 0.74-1.2
  m over the terrain (the nest model), the check allows -0.5..1.3 m. Screenshots `eggs_host` / `eggs_guest`.
  `SPORE_FIX_OFF=nest.eggs` fails (the guest has 0 of the host's 2 eggs).
## Walk tests at 30 fps and over the player network (2026-11-01, fix/w30-npc-walk)
<a id="testing-walk-30fps"></a>

* Suites `puppet_walk_fps30`, `puppet_walk_player`, `npc_walk_fps30`, `npc_walk_player`, `tribe_walk_fps30`,
  `tribe_walk_player` (`SPORE_FPS=30`, `_player` also `SPORE_NET=player`; cold) and `puppet_walk_novel`
  (`coop.track novel 1` on both games: the partner's states without their speed;
  creature.puppet_path off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-122732-fix-w30-npc-walk:puppet_walk_novel#1)).
* The walk tests' speed windows span at least 4 frames (`WIN_FRAMES`; at 60 fps still 0.1 s); puppet_walk's
  "walked", window and on-screen counts scale with the observer's frame rate (200 / 50 / 150 at 60 fps).
* puppet_walk and npc_walk wait (`settle`) until both games ran three 1 s windows of at least 20 frames
  (up to 40 s) before they measure; puppet_walk puts the walker next to the observer before each walk.
* puppet_walk / npc_walk write their per-frame rows to `out/lane<N>/track/*_<time>.json` (one file per run).
* Pitfalls: four lanes at once pushed the 30 fps games to 21-26 fps and one test killed the other's games
  when a second `lab.py run` took a lane still in use (start a run only after the last one on its lanes
  ended); the known caught startup fault at 0x11ECE4F on both games fails a run by the fault gate.

## Session paths under players' conditions (2026-11-01, feat/w33-tests-session)
<a id="testing-session-paths"></a>

Tests of whole session paths (stage changes, rejoins, joins at a busy moment, votes, mixed versions) with
the network and frame rate of real players; every check reads the other machine's game:

* `coop_latency_step.py` (suite `latency_step_ingame`, ~6 min, cold, `SPORE_NET="delay=30,jitter=5"`): one
  player walks 62 s by real input (coop_puppet_walk.walk) while the guest's proxy changes its one-way delay
  30 -> 300 ms at 10 s and back to 30 ms at 42 s (`netem.proxy().p['delay']` is read per packet, so a test
  can step it at any moment); both directions. Two checks over the observer's coop.track:
  * steps: per 1 s, BAD when the drawn puppet moves in steps (< 60 % of its >= 4-frame windows at 0.6-1.4x
    the path's speed, or > 20 % standing) or jumps (puppet_walk's rule); the longest stretch of BAD seconds
    with no GOOD one between must be <= 5 s;
  * truth: both games run on one machine and both tracks start together, so the observer's drawn puppet can
    be compared with the walker's own position `lag` s earlier (the best lag of 0-1 s per second): in the
    high phase at most 25 % of the walking seconds may be over 0.15 m median.
  `SPORE_FIX_OFF=net.offset_window` (BUG-0133) passes the step check (the creature driver keeps the drawn
  puppet smooth) and fails the truth check: the puppet is rendered past the newest state (best lag 0.20-0.30 s
  at 300 ms one way instead of 0.40-0.42 s with the fix) and is 0.15-0.27 m off the real path at turns and
  stops in 29-31 % of the walking seconds; with the fix 0-11 % (0.01-0.17 m). A second fix-off run passed
  that (10 % / 22 %), so the truth check also wants the median best lag from 3 s after the rise to be at least
  the one-way delay (what arrived is that old; a smaller lag is a guess past the newest state): fix off
  0.18-0.26 s in the four directions of two runs, fix on 0.36-0.42 s.
* `coop_transition_net.py` (suite `transition_net`, ~20 min, `SPORE_NET=player SPORE_FPS=guest:30`): Cell ->
  Creature -> Tribe through coop_campaign.Campaign.advance (the host's History button, the guest's real
  "I'm ready", editors left with "done"), two players. After each change: the guest plays the new stage in
  the host's world, after 30 s draws the host where it is (3 reads), and neither log has a `sync-check:
  MISMATCH` line in the 60 s after. `TRANSITION_PLANT=mismatch` (`coop.diag sync force shift` on the guest
  in the last watch, no LAB-MARK) fails (lab 20261101-152859). On main a05d1f6 it found Tribe `t missing` 58 s
  after the arrival in both runs (BUG-0381, NPC tribes the host forms; fixed on main 6ac351e by tribe.npc_tribes,
  so the test allows it no more; `--allow "<kind>=BUG-NNNN"` stays for the next known bug) and Creature
  `n missing` under the brain-upgrade caption of the AddEvolutionPoints shortcut in one of two runs (BUG-0413,
  a suite allow).
* `coop_party_rejoin_net.py` (suite `party_rejoin_net`, ~10 min, `SPORE_NET=players`, 4 players): rounds
  `one` (the last guest rejoins), `swap` (Bob, who plays his own creature, and the last guest leave; the
  last joins first and takes Bob's id), `lost` (a goodbye lost by a 1 s proxy outage), `both` (the extra
  guests leave and join at the same moment). After each (and in `swap` once more while Bob is away): together,
  each guest draws every other player where it is, and every machine draws every other player as the species
  that player plays. Species keys are each game's own (a creation imported from another player gets a new
  instance key: Kirgle is 290225CD in Bob's game, 7C329711 in the others', 7CF261BB after a rejoin), so a player
  who plays its own creation must be drawn as the viewer's import of it (`coop.creations`: `player <id>
  creature: <key> '<name>'` with the subject's `mine creature` name and the census key of the drawn puppet), a
  player of the world's species as that key. BUG-0076's switches (`core.id_reuse`, `core.creations_leave`,
  both) did not fail it: the newcomer with Bob's old id was drawn as its own species (labs 20261101-144314 /
  144852 / 152157); `PARTY_PLANT=lift` (Carol's game draws its partners 5 m up after the swap, `coop.track
  lift 5`) fails it (lab 20261101-153001).
* `coop_join_during.py --case combat|editor` (suites `join_during_combat`, `join_during_host_editor`, ~4-5
  min): the guest leaves after the start and joins 4 s into the host's fight with an NPC (real bites), or
  while the host is in its editor (`coop.vote editor` alone; "done" 25 s after the join). A guest that joins
  again first plays its old copy ("together" at once) and loads the host's world a few seconds later: the
  clock starts when that load is done (`in_after_reload`). Then every second on the guest: the host drawn
  within 4 m as the species it plays, campaign_lib.census_problems empty (NPCs near the guest, alive / dead,
  10 m), the fought NPC there with the host's dead flag and health within 25 %; 3 such reads in a row, the
  first within 10 s. Combat: the host's kill is dead in the guest's game within 10 s
  (`SPORE_FIX_OFF=npc.play_death` fails: alive=1, lab 20261101-145305). Each read also wants exactly one player
  creature on the guest (no stray puppet after the host's editor; `core.strays` off did not leave one).
  Editor: while the host edits, the joined guest's own creatures should move in its game (census dumps 8 s
  apart): they do not exist at all (`0 of 0`, with every fix on too): BUG-0412, allowed by name
  (`--allow-empty BUG-0412`, printed). `JOIN_PLANT=leave` (the guest drops out right after the join) fails
  it; `JOIN_PLANT=lift` did not (a standing host's puppet stays on the ground).
* `coop_vote_net_4p.py` (suite `vote_net_4p`, ~10 min, `SPORE_NET=players`, 4 players): the evolution vote
  (three real ready clicks; it must end "everybody is ready" and every game opens an editor), an action
  vote while Dave stays in his editor (the windows show 3/4, the vote waits; Dave leaves from his editor:
  it passes within 10 s, once), Dave's return (together, drawn where and as what he is), a vote of all four.
  `VOTE_PLANT=noready` (Dave's last ready not clicked) fails (lab 20261101-153741); `world.share_drop_peer`
  off did not (lab 20261101-152552).
* `coop_mixed_version.py --old guest|host [--fixture tribe]` (suites `mixed_version_guest`,
  `mixed_version_host`, `mixed_version_tribe` in suite `mixed` only: they also take the neighbour lane as
  SPORE_LANE_B, so run them alone, `lab.py run mixed --lane 9` with lane 10 idle; `exclusive` would need lanes 1-5): the
  previous release (`--old-tag v0.7.3.3`, `git archive` built once into out/old/<tag>, its DLLs and symbol
  files copied into lane B) and this build in one session of three. Checks: every game logs every other
  player's version, Carol is in the host's world, all three draw each other where they are before and after
  two of them walk, the shared DNA total (with this build's cause tail) reaches the old game, nest eggs
  (MSG_NEST) are sent while the old game stands at a nest, Tribe chunks with the time trailer, no caught
  fault, no crash report. Both lanes get this build's files again at the end; Carol's log (the other lane's)
  is kept in out/lane<N>/mixed/. v0.7.3.3 against main a05d1f6+: all three pass (lab 20261101-155537:
  the old game gets the DNA total with the cause tail, 143 nest snapshots were sent while it stood at a nest,
  Tribe chunks with the time trailer; no fault anywhere). `MIXED_OLD_TAG=v0.7.2.4` fails (lab
  20261101-155327): no version lines before 0.7.3.x ("version unknown (pre-0.7.4)"), and the 0.7.2.4 game
  had 3256 caught faults (`exception 0xC0000005 at 0x00B0EC8C`; not analysed). Pitfalls: main still says
  `coop 0.7.3.3` (COOP_VERSION is bumped at the release), so the version lines cannot tell main from the
  release; every game of the test starts cold and SporeKit starts its log anew, so the version lines are
  read from each log's start (an offset taken before the start pointed past the new log's end).
* First runs of the never-run tests (lab 20261101-134020, lanes 9/10, main a05d1f6; reruns with the test fixes
  in lab 20261101-145528: chaos_civ_long and rejoin_race_long OK, play_tribe FAIL on BUG-0410 only): OK rejoin_awful,
  chaos_cell_long, chaos_space_long, chaos_tribe_long, chaos_tribe_awful, play_space, legless_guest_dontsave.
  FAIL and why: play_civ (one rejected guest order, open BUG-0325), play_tribe (a test bug: the chiefs compare
  took the host's own `spread= placed=` counters of tribe.place_chiefs as chiefs; also the guest's 9 click
  orders < 10, and citizens p90 1.89 m > 1.5 m), chaos_civ_long (a test bug: a random key opened a design
  editor on the guest, it rejoined inside it and waited there for the world by design; the bot now leaves an
  editor with "done" after a rejoin), rejoin_race_long (two test bugs: `twoinst.wait_guest_in` looked for
  `together 1 1` but a rejoin that reaches the host before its old entry is gone gets id 2; the monitor's
  `link` check fired during world transfers to a loading guest: pending 600 / 50-90 % resends, now left out
  while a share runs, the resends themselves are BUG-0405).
* Monitor pitfall: player ids are reused (a newcomer takes the lowest free id), so `Timeline.who_at(pid, t)`
  maps a partner line to the machine that had that id at that moment; the latest id per machine
  (`who_of`) gave false `hp` violations after the id swap of party_rejoin_net.
* The players suite on lanes 9/10 (lab 20261101-160125, 73 tests, 94 min): 63 OK. FAIL: creature_burst,
  creature_fps15burst, creature_mobile, creature_players (a test bug: with SPORE_NET set, the helper
  load_game.py that coop_two_instances.py runs imported lane.py, which binds the guest's proxy port the test
  already holds: EADDRINUSE, the host never loaded its world; netem.from_env now uses the test's proxy. In
  creature_fps15burst the test then hosted on a game still starting and it crashed: BUG-0433),
  party_creature4_mobile / _players (sync-check gate: a rejoined guest's empty old copy, BUG-0412),
  sync_burst / sync_fps15burst (Civ vehicle p90 4-7 m, BUG-0438), puppet_walk_burst (the guest walked 22
  windows only, 82 % matched) and puppet_walk_players (84 % matched, limit 85 %): the walk checks are at their
  edge under loss bursts and spikes.
## Tribe sync tests and the log gates (2026-11-01, fix/w32-tribe-sync)
<a id="testing-tribe-sync-gates"></a>

* `tribe_npc_form` (coop_tribe_npc_form.py, BUG-0381, cold: the tribes it makes stay in the host's
  world): `coop.tribe npc_tribe <members> <metres>` on the host calls Simulator::SpawnNpcTribe that far
  from the village. On the tribe fixture the host's own tribe controller then forms two more tribes
  within a few seconds (archetypes 8 and 12, 5 members each, ~150 m away): the guest gets all three from
  the fix (`npc_tribes_made=3` in `coop.tribe`), none without it. The test checks the guest's game's own
  tribe list (`tribe N at (...): M members species=XXXXXXXX archetype=A`, new columns) within 15 s, before
  the sync-check's first recheck: the FAIL run has no MISMATCH line, the check fails on the tribe list.
* `creature` (coop_two_instances.py, BUG-0390): the guest's test hit goes to a proxy outside the host's
  pack and family; the host's `coop.npc list` tags them ` pack` / ` family`. On the creature fixture 4 of
  the 20 spawned proxies are the avatar's herd, and the first listed was one of them in 2 of 5 runs.
* `play_tribe` (nightly, never run before 2026-11-01): 2 runs on lane 7, no sync-check MISMATCH, both
  failed on their own checks (BUG-0397: the chiefs compare, fixed; a host bot whose box selects all
  missed in one run; citizens' p90 1.9 m in the other).
* Log gates on lane 7 with diag.rts_cursor (BUG-0380) in: chaos_tribe 2/2, tribe_coop 2/2, tribe_play 2/2,
  play_tribe 2/2 without any sync-check MISMATCH (out/lab/20261101-115510).
## The monitor's fields from the mod: drawn, ground, puppet health, posse hits, unlocks, proxies (2026-11-01, feat/w32-monitor-diag)
<a id="testing-monitor-fields"></a>

The hooks of [testing-monitor](#testing-monitor) are active: the mod writes their fields and
`monitor.py` checks them in every test and campaign (`monitor.FIELDS` has the exact output, player
logs carry them too: [REPORTING.md#reporting-monitor-fields](REPORTING.md#reporting-monitor-fields)).

* **Timing**: the `trace:` lines are written at the session clock's 10 s marks (`[s 20.0xx]` on every
  machine, within the clock's error; local 10 s without a session clock; a stage change still writes
  at once). So a partner line of one machine and the partner's own line of the same mark describe the
  same moment (measured 2-40 ms apart), which the drawn / ground / puppet_hp rules need.
* **Read at the start of the frame**: on a frame that writes the trace, `monitor_frame_start`
  (coop.cpp, right after the stale-world check, before any message, module tick or puppet driving)
  reads each partner's puppet through its adapter (`fill`: Creature `game::position`, health, max
  health; Cell / Space the object's own fields; Tribe / Civ the pointer marker). That is what the
  game drew last (the BUG-0360 measuring pitfall: after the driving it is our own target).

| rule | field (end of the line) | violation |
|---|---|---|
| drawn | partner `drawn=(x y z) drawn_v=<m/s>` | the drawn position over `DRAWN_BASE[stage]` (Cell / Creature / Tribe 3 m, Civ 6 m, Space 12 m) + `drawn_v` x (0.3 s + rtt + the two lines' time apart) from the partner's own `pos=` of the same mark, on 2 lines in a row; Tribe / Civ only while the pointer rests (`drawn_v` <= 0.5: a moving pointer's copy trails, tests pin it in jumps) |
| ground | own / partner `agl=<m>`, Tribe `agl=<lowest> agl_hi=<highest>` of the player's members | under -0.5 m on 2 lines in a row (own avatar, puppet, members); a Creature puppet over 3 m while its player's own line says under 1 m (that covers jumps, rocks, water: the player's own height explains the puppet's); Tribe members over 3 m with `agl_held` (one member's air time without a break) of 5 s and more (BUG-0945, #testing-monitor-tribe-air). Not the own creature over 3 m (`GetHeightAt` is the terrain only: 1-16 m on a rock) |
| puppet_hp | partner `puppet_hp=<hp>/<max>` (read from the puppet creature) | differs from its player's own `hp=` of the same mark (max by 0.5, hp by 1 or 10 %) on 2 lines in a row |
| posse_damage | `damage: <victim> hit by <kind> owner=... posse=<0|1|?> amount=<hp> [how]` (npc.cpp, where a hit on a player is applied, forwarded or dropped) | `posse=1` with an amount over 0, at once |
| unlocks | own `parts=<count>:<hash>` (Creature) | a guest's count under the host's on its lines 70 s and 60 s before (same world), on 2 lines in a row |
| proxies | guest own `proxy_under=<n> proxy_stuck=<n>` (Creature / Tribe, proxies under the ground for 1 s / over 3 m off the host's NPC for 2 s since the last line; `npc: proxy <id> ...` names the first) | over 0 on 2 lines in a row |

Calibration (lane 6, `out/lab/20261101-120947-feat-w32-monitor-diag` smoke + puppet_walk and
`20261101-123454` tribe_coop / chaos_tribe; per field over every trace line with the field):
* drawn: Creature 40 lines, 0.30 m median, p90 0.84 m, max 1.28 m (at most 0.43 of the limit, walking
  in puppet_walk 0.68 m); Space 18 lines, p90 1.21 m, max 12.8 m at speed (0.22 of its limit); Cell 14,
  max 0.42 m; Civ 6, 0 m; Tribe 70, 0 m at rest, up to 65 m while chaos_tribe's pinned pointers jump
  (hence: at rest only).
* agl: Creature puppets -0.05 to 0.42 m (the kSink placing: -0.05), own creatures 0.00 to 0.48 m except
  one guest at -0.94 m after its species swap (BUG-0400); Tribe members -0.01 to 0.00 m (host and guest).
* puppet_hp: 40 lines, equal to the player's own hp and max hp every time.
* parts: 54:C81D84FB on host and guest (the fixture's collected parts, 312 unlockable).
* proxies: stuck 0; under 1-4 proxies on the guest's first two Tribe lines after joining (BUG-0399).
* damage: a forwarded NPC hit (`posse=0`) and the guest's `from the host` line (`posse=?`).
* Both new findings (BUG-0399, BUG-0400) are allowed in `suite.ALLOW_ALL` with their tickets.

Planted problems (each rule must fire; `monitor_plant`, tools/tests/coop_monitor_plant.py, full suite,
lab gates `monitor` and `sync-check` off for it: it judges the violations itself): `coop.parts unlock 3`
on the host only (unlocks), `coop.hp packhit 1 0.5` with `npc.party_peace` off (posse_damage; with it on
the dropped hit is no violation), `creature.partner_hp` off on the host while the guest's hp is held at half (puppet_hp),
`coop.puppet hold on` on the guest while the host walks away (drawn), `coop.npc pwalk` of one proxy on the
guest (proxies). ground: `SPORE_FIX_OFF=creature.puppet_ground lab.py run puppet_under` (the guest's states
1 m under the host's ground while it walks; in monitor_plant a standing puppet was put back on the ground
by the game and the driving: `coop.track lift -0.9` / `-3` never showed under). Offline: gates_selftest.py `field_cases` (each rule caught on planted lines, quiet on
the lag of a fast partner, Space's limit, a rock, a dropped party hit, a guest that gets the new parts in
time, one stuck line).

New test helpers: `coop.parts [unlock <n>]` (the field's count and hash; unlock n locked parts in this
game only, `cCollectableItems::UnlockPart`, docs/re/creations.md#creations-unlock-part), `coop.hp packhit
<player> <hp>` (host: the first pack member hits that player's puppet through the damage filter).
Pitfall: `tools/tests/monitor.py replay` over whole lane logs mixes sessions (the session clock starts
at 0 at every join): cut them where `[s ...]` goes back.

Evidence (lane 6): the rules failing on planted problems: `monitor_plant` PASS in
`out/lab/20261101-131215-feat-w32-monitor-diag` (drawn 15.7 m, puppet_hp 16/16 vs 8/16, proxies, unlocks
54 vs 57, posse_damage 0.5 hp forwarded; with the fix on the dropped pack hit is no violation); ground:
`SPORE_FIX_OFF=creature.puppet_ground` puppet_under `20261101-125249` (`partner 1's puppet 1.00 m under
the ground on 2 lines`); posse_damage in its own bug test: `SPORE_FIX_OFF=npc.party_peace` creature_party
`20261101-131058` (8 violations). `SPORE_FIX_OFF=creature.partner_hp` creature_partner_hp
(`20261101-130959`) fails on its own checks, not on the monitor: its hit lasts 3 s, the rule needs two
10 s marks. The clean run `20261101-131215` (smoke + puppet_walk + monitor_plant on lane 6): no monitor
violation in any passing test; creature failed on BUG-0390, puppet_walk on BUG-0394 (walk gait 0 %),
ui skipped (exclusive). Second calibration (that run): drawn Creature 69 lines p50 0.32 m (planted
lines aside under 1.3 m), Space 82 lines max 4.1 m (0.11 of the limit), Cell max 0.36 m, Civ 0 m, Tribe at
rest 0 m except one line right after a join (151 m: the pointer copy of an older state, one line);
agl Creature puppets -0.20 to 0.64 m, own -0.43 to 1.04 m; Tribe members -0.01 to 0.00 m.

## Walk tests on a loaded machine: what they judge, and the A/B (2026-11-01, fix/w34-walk-stable)
<a id="testing-walk-loaded"></a>

The walk smoothness tests (#testing-puppet-track, #testing-npc-track, #testing-tribe-walk, #testing-walk-30fps)
failed on main and every branch while 5+ agents ran 8+ lanes (lab load 26-34 on 12 cores, observers at 11-29 fps).
BUG-0407 classified every failure of the current driving (e20e9a3 and later) from the recorded track JSONs:

* **Measurement** (the drawn motion was right): puppet_walk 84 % / 81-91 % matched windows at 22-24 fps with 4-10 %
  of the observer's frames over 0.1 s: the off windows swung 0.25-2.4x around long frames with drawn errors of
  0.1-0.4 m (lab 20261101-135017, 20261101-141648, 20261101-143049 #7); npc_walk "1 jump": a 0.76 m catch-up in a
  62 ms frame behind a host NPC fleeing at 9.2 m/s (1.3x its speed) against a limit made of the run's top speed
  4 m/s (20261101-135017); tribe_walk "uneven 11 %": the host's own game, which no driving moves, measured 5-10 %
  uneven on the same frames (frame-time jitter 15-90 ms; 20261101-143049 #4).
* **Test input / harness**: the walker did not walk (a guest at 8-18 fps took no keys for 6 s: 99 frames, 11 windows;
  clicks that gave no walk: 26-30 windows; tribe_walk 294 frames, 135 on the screen); an observer at 11 fps with 41 %
  of its frames over 0.1 s (5 windows); npc_walk 10 of 10 on the posse_damage monitor gate: the test hit members of
  the host's own family (they follow the avatar, all 4 nearest NPCs were family) and they fought back; puppet_under:
  a console call of the camera thread timed out, its late reply was read as the next call's (the fault check parsed
  a track row).
* **Real** (tickets, still caught): puppet_slope "falls 3" (all at stops, BUG-0408: rare, 0-1 per run in 20 runs);
  the hit NPC's proxy held 4.8 m off for 1.1 s or knocked off and teleported back 2.4-4 m (BUG-0409); the puppet
  sliding in its standing animation for a whole walk (gait 0 %, BUG-0436, ~1 run in 20); tribe_coop's 3.7 m was not
  seen again in 30 runs (old test printed no per-member data); tribe_walk's `n apart` gate is BUG-0402, the Tribe
  `drawn` monitor gate on the RTS pointer (37.6 m after a minimap jump) the class of BUG-0393 / BUG-0416.

What the tests do now (BUG-0407):
* puppet_walk / npc_walk windows: the drawn way of frames i+1..j+1 against the path's way of frames i..j (what a
  frame draws was placed in the frame before); a window with a frame over 0.1 s in it or just before it is left out
  and counted; puppet_walk also leaves out windows in which the target itself jumped and counts a drawn way within
  0.1 m of the path's as matched (`WIN_SLACK`). The old numbers are printed beside the new (`unshifted`).
* puppet_walk: a walk that measured too little (frames or windows) is walked on up to 2 x `--secs`; more than 20 %
  of the observer's frames over 0.1 s: `NOT MEASURED` (the window check skipped, printed); stops are reported
  (BUG-0408: the drawn slide past the stop over the error at the stop, and a fall animation there).
* npc_walk: the jump limit is 3x the larger of the run's top speed and the NPC's own reported speed; the walkers and
  the two hit NPCs are taken outside the host's family / pack (`coop.npc list` tags), from up to 80 m.
* tribe_walk: a stop-and-go frame whose time differs from the frame before's by more than 1.5x is left out
  (`STEADY`, counted); a walk that measured too little on the guest is walked on up to 2 x.
* tribe_coop: each member's mirror against the host's path over the round (segments between host samples before
  and after the guest's), up to 8 rounds, the worst member printed.
* The camera threads share their console under a lock and survive a timed-out call; `sporectl.Console` drops a
  connection whose call timed out. `walk_selftest.py` (make test): the window measure passes a smooth puppet drawn
  one frame late at 22-24 fps with 10 % hitches and fails one that moves in steps.

A/B on main's driving (lanes 2-3 only were this branch's; the machine was not idle: load 14-41, mean 27, on 12
cores, 6-20 other games running; per-minute load in the branch's notes). Main's tests (A, fix on, lab
20261101-143049): puppet_walk 7/10, npc_walk 0/10 (the family hits), tribe_walk 8/10, tribe_coop 10/10, puppet_slope
10/10, puppet_under 9/10. The new tests, fix on (C, 20261101-154000; D, 20261101-173719) and with
creature.puppet_walk, creature.puppet_path, npc.walk, npc.path, tribe.mirror_walk off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-010809-fix-w29-puppet-move:puppet_walk) (B, 20261101-154246):

| test | fix on: passed | fix on: the measure | fixes off: failed | fixes off: the measure |
|---|---|---|---|---|
| puppet_walk | 15/15 | matched 90-100 %, standing 0-2 % per direction (A rescored: 88-100 %, the 88 % one of 26 windows now walks on) | 10/10 | worst direction per run matched 16-56 %, standing 17-58 %, 1-5 jumps |
| puppet_slope | 14/15 | matched 97-100 %, falls 0-1 | 10/10 | matched 18-71 %, standing 7-52 %, 2-5 jumps |
| puppet_under | 14/15 | matched 92-100 % | 10/10 | matched 33-66 %, standing 8-45 % |
| npc_walk | 15/15 | walk gait 93-100 %, matched 94-100 %, no jump (A rescored: matched 95-99 %) | 10/10 | walk gait 0-7 % (matched 97-100 %: the off driving teleports along the path) |
| tribe_walk | 13/15 | uneven 0-7 % (worst direction), matched 96-100 % (A rescored: 1-7 %, one run at 10 % NOT MEASURED) | 10/10 | uneven 19-57 % (worst direction), matched 80-97 % |
| tribe_coop | 10/10 | max error 0.17-0.75 m | 0/10 | max error 0.06-0.95 m: a position check, not a walk measure; no twin among the walk switches |

The failures of the fixed driving in C and D were real problems or another gate, none a walk measure's noise (0 of 75 fix-on runs failed on a walk measure):
BUG-0436 (the puppet slides in its standing animation for a whole walk: puppet_under#2, puppet_slope#6 of C) and the
Tribe `drawn` monitor gate on a jumped RTS pointer (37.6 m, tribe_walk#7 of C, tribe_walk#5 of D; BUG-0416's class).
Pitfall: `coop.npc list` tags the host's family and pack (` family` / ` pack`); hitting one of them makes the host's
own family fight its avatar, which the posse_damage monitor gate fails.
## Creature: the party's collected parts (2026-11-01, fix/w33-unlocks)
<a id="testing-parts-shared"></a>

* `coop_parts_shared.py` (suite `parts_shared`, ~70 s after the start, creature fixture, BUG-0401):
  the host finds a part the game's way (`coop.parts find <level>`: `cCreatureModeStrategy::ExecuteAction`
  with 0x5371F11 `{avatar, 0, level}`, a skeleton's reward with its goal card; level 1 gives one on the
  fixture; `unlock 2` is the fallback), the guest's `parts=<count>:<hash>` must become the host's within
  20 s; the guest finds one, the host's must become the guest's; the guest's own editor (the host's
  `coop.vote editor`) must offer exactly the party's parts (`coop.editor`: locked = unlockable - party,
  and still > 0: BUG-0368); the guest leaves and joins again: it still has every part. `coop.parts`
  prints `sync: ...` (parts.cpp's counters: sets / news / finds sent and received, applied).
  FAIL: `SPORE_FIX_OFF=parts.shared`.
* `monitor_plant`'s unlocks plant switches `parts.shared` off on the host for its `coop.parts unlock 3`
  (with the sync on the guest gets the parts within a second and the rule has nothing to catch).
* Measured (lane 6): a part reaches the other game within 1 s (the 1 Hz poll); the fixture has 54 of
  312 parts unlocked, a find at level 1 gives one.
## Creature tests of what the other player sees: fights, events, bodies, the pack, allies, editor soak (2026-11-01, feat/w33-tests-creature)
<a id="testing-creature-w33"></a>

Each test judges the other machine's game (the drawn creature, the game's own flags and health), not the mod's
counters. Every one has a `_player` twin (`SPORE_FPS=guest:30 SPORE_NET=player`) except the soak.

* `puppet_fight` (`coop_puppet_fight.py [--dir] [--seed] [--secs]`, ~4 min warm): both players go to the nearest
  nest of another species; one fights for 40 s (combat stance, clicks on NPCs on its screen, ability keys 1-5 and
  0, WASD holds with abilities, camera turns, walks back to the partner beyond 14 m), the other's camera keeps it
  on screen (`coop_puppet_walk.Watch`). Checks on the observer's `coop.track` rows: frame steps over 3x the
  fighter's own p99 speed x the frame time <= 1 per minute, driver teleports (`tp`) <= 1 per minute, over the
  frames in which the fighter moves (> 1 m/s) the drawn puppet against the fighter's own position at the same
  moment p95 <= 2.5 m and the constant delay that fits the drawn path best <= 0.3 s (fix on: 0.06-0.14 s, p95
  0.5-0.9 m; creature.puppet_path, creature.puppet_walk off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-122732-fix-w30-npc-walk:puppet_walk_novel#1): 0.50-0.54 s, p95 3.5-4.0 m, one 4.5 m
  step and one teleport per direction, lab 20261101-141158). The stance is read
  from the game (`call Simulator::cCreatureGameData::GetAbilityMode cdecl`: 0 social, 1 combat; the buttons are
  at 690 / 750, 998 in the 1440x1080 test window). The first version brought the fighter back with
  `coop.team come` (a teleport): the observer then saw an 8 m step; walks back by click now.
* `puppet_after_events` (`coop_puppet_after_events.py [--only ...]`, ~9 min cold): after a rejoin, the vote's
  editors (`coop.vote editor`, ready, "done" clicked until the editor is left), a death and respawn of each
  player (`coop.team die`, Enter on the caption), Alt+Enter twice on each game (the renderer's fullscreen flag
  must toggle and come back), CRG_ClaimNest on each game (Enter until it ends) and a world share
  (`coop.share`): each game has the partner's puppet object (`coop.status` `remote N ... puppet=`) and draws it
  within 2 m of the partner's own position (`coop.track`) within 20 s. `PUPPET_EVENTS_PLANT=hold` (the host's
  `coop.puppet hold on` after the first event) fails (lab 20261101-144621: 4.1 m after the deaths, Alt+Enter and
  the cinematic; the editor and the share made new puppets, which hold does not stop). An evolution reloads the
  guest with the host's world a few seconds after the editors (the share waits for the cinematic): the next step
  waits until both games are in the stage and together for 6 s (`settled`), `coop.team die` is retried while there
  is no avatar, and a respawn counts only after a death was seen (the `_player` run's first death found no avatar
  and its "respawn" passed on the living creature).
* `corpse_positions` (`coop_npc_corpse.py [--only] [--skip]`, ~5 min warm, BUG-0383): kinds stand, guest, run
  (`coop.npctrack walk` at 6 m/s, killed running), thrown (`coop.npc hosthit <id> <dmg> <push>`: TakeDamage with a
  push away from the avatar and up, new test argument), slope (an 065CB8BD walked onto the fixture slope; the
  walk is asked again every 0.5 s, its AI takes it back to the nest otherwise), npc (`coop.npc epic 0 6`: the
  epic killed an NPC within 1-2 s in every run), later (the guest 150 m away on land during the kill), eaten (the
  guest clicks the body's screen position from `coop.npctrack`; what eating does is printed). 3 s and 30 s after
  each death: the guest's proxy dead by the game's own flag (`coop.npc list` on a guest now ends with
  `game_dead=<0|1> impressed=<0|1>`, the proxy's mbDead and impressed flags; the old `DEAD` there is the mod's
  `killed`), its model within 1.5 m of the host's, both on their ground (model height over the terrain
  -0.6..1.2 m). All bodies were 0.00 m apart: a guest puts a killed proxy where the host's body is every frame.
  npc.dead_proxy off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-135546:corpse_positions) `npc` and `later` (lab 20261101-135546), `npc.play_death` every kind
  (20261101-145148); PASS 20261101-141938, `_player` 20261101-142305.
* `team_real_damage` (`coop_team_real_damage.py [--victim]`, ~3 min warm): the victim walks up to a host NPC of
  another species and hits it with 0.3 (`coop.npc hit` / `hosthit`) until one bites back (the 065CB8AB and
  065CB811 Kooks do within 1-3 s, their bites take 0.2-0.5); hurt with the partner 25 m away (no regen), regen 5 s
  next to it (+10 %), rescue: the victim's health set to 0.4 of one bite, the NPC's next bite would kill. Each
  judged on the other game's puppet (`coop.hp`). `SPORE_FIX_OFF=creature.partner_hp` fails the other game's
  hurt / regen / rescue checks (lab 20261101-143808). An NPC stops biting now and then: the rescue phase holds the
  victim at 0.4 of a bite (undoing the regen each second) and the victim hits the NPC with 0.1 every 3 s until a
  bite lands (up to 25 s); the first version waited 12 s and timed out in 2 of 4 runs.
* `creature_social_ally` (`coop_creature_social_ally.py`, ~4 min warm, BUG-0021): coop_creature_social's ally
  phase with the stance read from the game (clicked only when not social), the game's impressed flag per Kook on
  both games (host `coop.npc list` lines end with `impressed=<0|1>`), the ally record on both, the guest's card,
  then the host's `coop.npc recruit` of an allied Kook and a 20 m walk: the guest's proxy of it within 10 m of the
  host and 2.5 m of the host's own Kook. `SOCIAL_ALLY_PLANT=npcsync` fails the recruitment (lab 20261101-144024:
  27 m). Before `social.no_bite` the ally part failed in 3 of 5 runs on BUG-0021: the guest's own avatar killed an
  impressed Kook (host log: event 2 then event 0, `dna: ... cause=hunt:1`; the test prints `key 1 sent a HIT` /
  `the click sent a HIT` when the guest's `hits_sent` grows, with the stance social before and after). The fix drops
  a guest's hits on proxies in the social stance (`coop.npc hit` passes); its guest log says `social: a hit of the
  avatar on npc N in the social stance is not sent` (1-3 per run). Its first run reproduced BUG-0021: impressions 3 by the host's counter
  (3 Kooks with the game's flag), the species record (relation, impressed) went (0, 1) -> (4, 2) -> (3, 1), no Kook
  killed, one game refused in between. The host now logs every change of the species table
  (`social: relationship event <n> species <key> by <creature> (npc <id>): relation a -> b, impressed ...`).
* `creature_editor_soak` (`coop_editor_soak.py [--cycles]`, extended, ~30 min): 32 rounds (`SOAK_CYCLES`) of the
  vote's editors with a world share every 4, `coop.diag mem` on both after each round (free MB, largest block):
  loss <= 8 MB per round after round 3, largest block >= 128 MB. Calibration (lane 5, 12 rounds): free address
  space 3410-3470 MB, no trend, largest block 2037 MB throughout, ~45 s per round. `SOAK_PLANT_MB=40` (the host's
  `coop.diag reserve 40` after each round: VirtualAlloc MEM_RESERVE, never freed; new test command) fails (lab
  20261101-141320, `SOAK_CYCLES=8`: host 39.8 MB per round). PASS 20261101-152216 (32 rounds, 28 min). An earlier
  32-round run (20261101-143943) met every check of its own and failed only on the known cold-start caught fault at
  0x11ECE4F on both games. Both 32-round runs: the guest lost 1.8-2.2 MB of free address space per round (3504 ->
  3377, 3513 -> 3359 MB), the host 0.7-0.8; the largest block stayed 2037 MB (a large-address-aware game under
  Wine: 4 GB). Not a failure at this rate (~200 MB per 100 rounds); worth watching in longer soaks.
* Pitfall (BUG-0404): a vote started while the host's evolution cinematic (F4F96E43) still plays after an editor
  opened the next editor without its buttons and the host stayed in it with the cinematic "playing"; the editor
  helper now waits for the cinematics to end (Enter) like a player.
## Proxies on the ground: npc_walk_slope, the proxies rule after joins (2026-11-01, fix/w33-proxy-ground)
<a id="testing-proxy-ground"></a>

* `npc_walk_slope` (BUG-0406): `coop_npc_walk.py --goto=-195,-465,-45 --falls 3`: both avatars on the creature
  fixture's slope, the walkers are the host's NPCs within 60 m; the test also prints the fall starts (+0x137
  1 -> 0 while the host's NPC moves) per 100 s of walked proxy frames and of the host's own NPCs, and with
  `--falls N` fails when the proxies' rate is over the host's + N. Without npc.walk_ground: 51.1 and 22.7 vs
  0.8-0.9.
* The monitor's `proxies` rule caught BUG-0399 only after cold joins, in about 1 of 5 cold Tribe runs: a
  warm run (the guest already in the world) says nothing about it. FAIL / PASS evidence is a series of
  `--cold` runs (`lab.py run tribe_coop,chaos_tribe --cold --repeat 4`).
* `coop.npc sink <id> <m> [mark]` (guest): the proxy m under this game's ground once (without / with the
  teleport mark). In a warm game the game itself grounds it again within 0.6 s, so it does not reproduce
  BUG-0399 (docs/re/tribe.md#tribe-proxy-ground).
* `coop.npc list` lines end with the heights over the ground (`agl=`; guest: `want_agl= made_agl= grounded=`).

## puppet_fight judges what is on the observer's screen (2026-11-01, fix/w34-ability-pop)
<a id="testing-fight-in-view"></a>

BUG-0414. The game puts a creature outside the view on the plain terrain (`GetHeightAt`): standing on a nest
mound the partner's puppet is drawn up to 1 m lower while the observer looks away, and `Watch` (the camera drags of
the walk and fight tests) swings the view over it (docs/re/creature.md#creature-out-of-view-ground).
* `coop_puppet_fight.analyse(..., wh)` counts a step as a drawn jump only when the puppet is on the observer's
  screen in both frames (`coop.track` vis and sx / sy inside the window); `off_view` lists the others, `entry` a
  radial step from the first frame back in view (drawn low once, BUG-0434, not judged). It prints the share of
  frames on screen (84-100 % in fights) and, per step, the partner's animations played on the puppet in the
  0.6 s before it and the fighter's own ones (new `coop.track dump` columns `ranims ranim`: on a puppet's rows
  the MSG_ANIM played on it so far and the last id, on the own avatar's rows its own animations sent).
* Re-judged, the two failing w33 runs (20261101-142305: 3 jumps, 20261101-151044: 2) have 0 jumps on screen
  (3 out of view, 2 `entry`).
* The fighter's health is set to its maximum (`coop.hp` own max), not to 1000: the invariant monitor's
  `puppet_hp` rule failed every run on the puppet that cannot show 1000 of 10 (lab 20261101-160710, 2 of 2).
* Pitfall: a nest mound is not in `GetHeightAt`; heights over the ground (`hd`, `ht`, `agl`) of a creature on it
  read 0.4-1.03 m although it stands on its ground.
* `coop_tod_early.py` (suite `tod_early`, ~1 min, BUG-0433): the host game alone, `cheat coop host` on its
  console from the first moment (coop's commands exist from the first frame: `coop.fix` is asked until it
  answers, then the host line runs on frame 2, game mode 0). No fault, the galaxy menu, still hosting.
  core.tod_guard off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-175729:tod_early) faults at 0x01020F35 and hangs before the menu (lab 20261101-175729).
  `--ui` takes the player's way (F9 from the boot on, a real click on Host): the window first shows in the
  galaxy menu (9.2 s after the start), so players do not reach the crash through the window.

## The busy gate: votes, editors and shares during a cinematic or a pause (2026-11-01, fix/w34-vote-cinematic)
<a id="testing-busy-gate"></a>

* `coop_vote_cinematic.py` (suites `vote_during_cinematic`, ~5 min, and `busy_gate` with `--part gate`):
  starts each gated action while the host's (or the guest's) game is busy and checks the game state on the
  machine that was busy: the vote's editor (the game's mode, `cinematic`, `input_lock` in the editor, a real
  click on "done"), the guest's own editor after a vote, an action vote's result, a share due as after an
  evolution (the guest's mode leaves Creature / "receiving world"; held for a cinematic, not for a pause).
* Busy by hand: a cinematic with `PlayCinematic ... s:CRG_Fade_From_Black_Egg` (~7 s, ends by itself); the
  game time paused with a real click on the Sporepedia's HUD button (84 1054) or Esc (the pause menu);
  `coop.status` prints `busy: <reasons>` (`-` when free).
* Test hooks: `coop.share due` (a share due as after an evolution, the gate path of follow_phase);
  `coop.vote` prints `editor held for a cinematic N, cinematics ended N, editor held now N, actions waited N,
  action due N`.
* Pitfall: a vote ended by a guest right after the host's "done" lands inside the evolution's own
  cinematic (~7 s): that is the players' way to BUG-0404, and coop_editor_soak.py's helper now waits for the
  cinematics between rounds (it would test BUG-0404, not the address space).
* The campaign's sync and census checks skip a guest whose game stands (`busy:` paused, editor, loading)
  instead of only one with the "Resume Game" button shown (`OLD_PAUSE_CHECK=1`: the old check).
* Pitfall (BUG-0447): an action vote's result runs on the host at the gate, not at the vote's end: a test
  that reads `actions run` right after `coop.vote` stops saying `vote active` can read the count before the
  run (vote_net_4p 20261101-210646: 0.94 s under the "game saved" box of a world share that was just
  written). Read it with `coop_party.ran_once()` (waits for the count, then 2 s for a second run).

## Monitor gates that misjudged: rejoin transfers, a jumped pointer, the party hit (2026-11-01, fix/w35-monitor-gates)
<a id="testing-monitor-w35"></a>

Three monitor findings of the w33 runs were the rule or the test, not the mod (each with its ticket):

* **link across rejoins (BUG-0415)**: a world transfer to a guest on loopback sends up to 4x the world's bytes
  again (the LAN window of 600 reliable chunks outruns the 128-packet ack window, a loading guest acks late;
  BUG-0405 on feat/w33-tests-session): chaos_tribe 20261101-150122 #3 had two rejoins 16 s apart, the host's
  partner line said resends/sent 0.66, pending 401, 0.99 on the three lines from s 50 (`out 17181 KB` for a
  3442 KB world). The rule now leaves out a partner line while the host sends its world to that partner and
  15 s after "queued completely" (`Timeline.sharing`, the same code as feat/w33-tests-session's; config
  `share_after`, < 0 = the rule before). A storm outside a transfer (or one that goes on after it, or a transfer
  to another player) still fires: gates_selftest `resend_after`, `resend_other`.
* **drawn on a Tribe / Civ pointer (BUG-0416)**: `drawn_v` is the copy's speed over the newest states this game
  has (`r.buf.sample(now)` and `now - 0.5`), not the drawn copy's. A pointer that jumped a few frames before the
  mark has a copy still resting at the old point with `drawn_v` 0 only while no state with the new point has
  arrived: a late state, as after the host's 0.8 s save hitch at s 99.9 of chaos_tribe 20261101-140615 (164 m;
  its sync-check at s 99.1 had compared both pointers OK). Own trace lines in Tribe / Civ now end with
  `ptr_still=<s>` (seconds since the own pointer last moved, modes::rts_marker_still); the drawn rule judges a
  copy only when its player's pointer stood still for `drawn_still` (1 s) + rtt (< 0: the rule before). A
  pointer that has rested for a second is where the copy must be: the rule still fires on it.
* **posse_damage in npc_walk (BUG-0417)**: the walkers (the proxies nearest the guest) were often members of
  the host avatar's family; the flee phase's `coop.npc hosthit` (the host's avatar as attacker) made the family
  fight the host back: the game's own answer to the host attacking its own party, a hit only the test makes (a
  guest's hit on the host's family is dropped by npc.party_peace; no hit path of the mod is involved). npc_walk now walks and hits NPCs outside the host's pack and family (BUG-0390's rule);
  `NPC_WALK_PARTY=1` puts them first again (the gate fails).
* `monitor_tribe` (coop_monitor_tribe.py, ~3 min, tribe fixture, monitor and sync-check gates off: it judges
  the monitor itself): (1) the host runs 600 ms frames (`frame.limit 600`) and pins its pointer 176 m away in its
  first frame after three marks in a row (the command sent 0.03 s before the mark; the session clock from
  `coop.diag sync`): the guest's line at the mark has the copy 175.9 m off with drawn_v 0.0, the host's
  ptr_still=0.0, and no drawn violation; (2) `coop.puppet hold on` on the guest and the host's pointer pinned to
  a third point: drawn reported within ~20 s; (3) two rejoins in a row: no link violation. FAIL with
  `SPORE_MONITOR='{"drawn_still": -1}'`. Pitfalls: a point the copy already shows plants nothing (the first
  version pinned the jump phase's last point again); with 60 fps games a pin 0.06 s before the mark landed only
  when the rtt happened to be high (1 of 2), because the new state arrives within a frame.
* Seen on the way: a guest whose mouse never was over its planet (the lab's guest windows) sends its Tribe
  pointer as (0 0 0): the host draws it at the planet's centre (`drawn=(0.0 0.0 0.0)`, d=506). Harmless (not
  visible); the drawn rule compares it with the guest's own (0 0 0) and agrees.

## Report screenshots test (2026-11-01, feat/w35-report-shot)
<a id="testing-report-shots"></a>

* `coop_report_shot.py` (suite `report_shot`, warm Creature, ~1 min, `reports=True`: it writes
  archives): the guest's `/bug` gives `shots/mark-...jpg` in its archive (a JPEG <= 1280 wide with the
  back buffer's aspect, 5-500 KB, mean brightness within 30 of a `shot` of the same frame), listed
  next to its MARK in the report; the capture costs the frame under 100 ms, no `perf: hitch` after;
  the host's "Report a problem" click puts `shots/report-...jpg` into its archive and the window says
  "A screenshot of the game is included". `--off` / `SPORE_REPORT_SHOT=0` writes `[report]
  screenshot=0` into the lane's coop.ini for the run (restored after): the test must FAIL then.
* Pitfall: a warm guest's screen is black for some seconds after its join (only the overlay is
  drawn): the test waits until a `shot` of the guest shows the world before it marks, else the mark's
  screenshot is (rightly) black.
## Eggs hanging in the air (2026-11-01, fix/w35-egg-kick)
<a id="testing-nest-eggs-air"></a>

* `coop.nest objs` prints `over_surface=` for an egg: its height over the surface on its radial line as
  cEgg_SnapToGround finds it (the terrain, or the nest mound / a rock where their collision is loaded,
  near the camera); `over_ground` is over the bare terrain only (0.74-1.2 m in the nest bowl). A snapped
  egg lies at 0.00. `coop.nest lift <egg> <m>` puts an egg m higher (SetPosition): it stays there unless
  a creature wakes it (eggs have no gravity while asleep, docs/re/creature.md#creature-egg-gravity).
  `coop.nest` (no args) shows `ground_fix=` and `grounded=` (eggs the host put onto the surface).
* `nest_eggs_air` (`coop_nest_eggs_air.py`, ~80 s warm, ~110 s cold, BUG-0443): the herd lays 2 eggs, then
  one is lifted 2 m; the host 6 m and the guest 8 m from the nest so nobody wakes the eggs (the guest's
  creature put onto an egg woke the other one, which fell). nest.egg_ground off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-184259:nest_eggs_air): one in
  two laid eggs hangs 0.3-0.5 m over the surface and the lifted one stays 2 m up (screenshot `air_host`).
* Far from the host's camera the nest mound has no collision: the surface there is the bare terrain, so
  a check of eggs over the surface needs the host near the nest (the fix only acts within 60 m).
## The guest's paused game and its mirrors' ground: tribe_mirror_ground (2026-11-01, fix/w36-tribe-ground)
<a id="testing-tribe-mirror-ground"></a>

* `coop_tribe_mirror_ground.py` (suite `tribe_mirror_ground`, warm, ~1 min; ~1.3 min cold), BUG-0444: the
  guest's game time held paused (the state a cold join leaves for 10-40 s: `cGameTimeManager` +0x48 = 3,
  written with `mem.write` at `[0x167EB04]`+0x48, GOG 2024 only; resumed at the end), the guest's own member
  walked to the steepest rise within 60 m of it on the guest's ground (16 directions, `coop.ground`) and back,
  sampled every ~0.3 s (`coop.tribe` + `coop.ground`); then `coop.tribe lift -2` on the guest and
  `coop.tribe spawn 2` on the host (the new mirrors made at host positions 2 m under the guest's ground; lift
  now applies at the spawn too). PASS: the walked mirror between -0.5 and 1 m over the ground, under 3 m off the
  host's member at the end, the new mirrors not under -0.5 m. tribe.mirror_ground off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-233335:campaign_ct#1)
  (5-9 m under, up to 10 m over, the new mirrors at -2.0 m; the monitor's `ground` rule too).
* Pitfall: a cold join's own pause ends by itself during the test, so the test writes the flag on every sample;
  a manual run right after `lab.py reload` started its games cold here (seen 3 times on lane 10, cause not
  looked at), and then prints `after the cold join`.
## Creature: the party's parts after Cell -> Creature (2026-11-01, fix/w36-parts-transition)
<a id="testing-parts-transition"></a>

* `coop_parts_shared.py --from-cell` (suite `parts_transition`, ~5 min, `cell` fixture, BUG-0441): the host
  changes Cell -> Creature the players' way (coop_campaign.py `Campaign.advance('cell')`: food bar, History,
  the guest's real ready, the editors left with "done", about 90 s), then the guest's `parts=<count>:<hash>`
  must be the host's within 10 s; then the steps of `parts_shared` (host find, guest find, the guest's own
  editor, rejoin), where the guest's editor must also offer the host's very parts (`coop.editor`
  `available=<count>:<hash>`, the palette's IsUnlocked over every item, against the host's `parts=`).
  FAIL: parts.census_states off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-190047:parts_transition) (the guest counts 49 against the host's 55).
* `coop.parts keys` lists the unlocked keys, `coop.parts states` every item state (`key=state`, `u` =
  IsUnlocked): diff the two games' lists to see which parts differ.
* Measured (lane 9): after a live Cell -> Creature start the host's census has 324 items (the `creature`
  fixture 312); a loaded game counts 324 too with the switch on.
* Pitfall: after the players' Cell -> Creature the host's game shows the stage's intro caption ("It is the
  beginning of a new day...", cinematic 0A34E41F, `coop.status` `cinematic 0A34E41F playing`, trace
  `input_lock=1`) and waits for its green check (1410, 1048) for as long as nobody clicks it (minutes in
  transition_net, until the History click). A `coop.vote editor` during it left the host's editor black and
  stuck (BUG-0404, fixed on fix/w34-vote-cinematic); the test clicks the check like a player first.
* `coop_physics_orphan.py` (suite `physics_orphan`, warm, ~1.5 min cold), BUG-0449: `coop.physorphan` on the
  guest in Tribe makes the next physics update find a live body of kind 0 without an owner (the slot past the
  body pool's high water made live, as the body the guest's game faulted on in tribe_walk); the guest's `exc`
  must stay at 0 and `coop.status` must count one body left out. game.physics_owner off failed (retired in 0.7.15, BUG-1138: FAIL run 20261101-224546-fix-w37-tribe-fault:physics_orphan#1) faults at
  0xB4C5B4 in every frame and FAILS. The physics update runs only while the guest's game time runs (the test
  waits up to 60 s for the stand-in to be made).

## Divergence detector (2026-11-02, feat/w39-detector)
<a id="testing-detector"></a>

Step L0 of [sync-architecture-plan.md](sync-architecture-plan.md): the game's own world on the host and
on a guest, compared, so unsynced systems are found by the lab, not by players.

* `coop.census all [r]` (mods/coop/census.h): besides the v1 rows, every placed game object (every
  cGameData with a cSpatialObject in cGameNounManager's list) within r m of the own player (default 250,
  at most 6000), the Cell stage's foreground cells (host: its pool with the cell index; guest: mirrors
  with the host's index, its own cells as `local`), `scale=` / `noun=` on every row, the own position
  (`me pos=`) and the count of every noun type in the whole list with the Ghidra address of one object's
  vtable (`nouns <noun>=<count>@<vt>`: the exe has no RTTI, the class is found from the vtable).
* `tools/tests/worlddiff.py`: `diff(host, guest)` around the guest's own player (Cell 40 m, Creature
  70 m, Tribe 90 m, Civ 160 m, Space 120 m). Matching: by net id (creature npc / proxy, Cell index), else
  by noun type and the nearest position (3 m static, 15 m moving). Findings, one per signature and
  comparison, `<stage>:<what>:<kind>`: `host_only` / `guest_only` / `unmatched` (objects of a kind near
  the guest on one game only), `guest_local` / `host_local` (objects the mod does not track), `alive`,
  `scale`, `model`, `hp`, `pos` (matched objects that differ), `noun_only_host` / `noun_only_guest` (a noun
  type in one game's whole list only). `SPORE_LANE=N python3 tools/tests/worlddiff.py` diffs a running lane.
* Live in any test: `SPORE_DETECTOR=<s>` makes the monitor (monitor.Watch.detect) compare the host with
  every guest every s seconds and print `DETECTOR-SAMPLE {...}` / `DETECTOR {...}` lines into the test log.
  Not a gate: tests pass or fail as before.
* `tools/tests/coop_detect.py --fixture <f>`: a quiet session of one stage, a comparison every 20 s (fails
  only on a broken dump or a fault). Suite `detector`: `detect_<stage>` for every stage, the play bots
  (`play_*`) and the campaigns.
* The night run: `tools/nightly_detect.sh` (lanes 2-7, 9, 10 that are free, 3 rounds, `SPORE_DETECTOR=30`),
  then `tools/detector_report.py --since <YYYYMMDD-HHMM>` writes `out/detector/<date>.md`: per stage,
  each signature with how many comparisons had it, the tests, an example and the ticket that covers it
  (`KNOWN` in the script; `**new**` otherwise).
* First runs (2026-11-02, lanes 9-10): Cell quiet session: no finding in 8 of 9 comparisons. Creature quiet
  session: `scale:creature` in every comparison (NPC proxies 0.93 where the host has 0.80: BUG-0461,
  found without a player), `unmatched:fruit` (about half of the fruit lie elsewhere on each game: fruit is
  local), `guest_only:018C84A9` (a noun type only the guest's game has, near its avatar: class not known yet).
* Tribe / Civ / Space (2026-11-02, lanes 9-10, after the RTS centre fix: a background game's pointer is
  (0 0 0), so the dump takes every object and the compare centres on the host): Tribe `host_only:egg` /
  `noun_only_host:egg` (eggs in the host's game only), `unmatched:fruit`; Civ `unmatched:citizen` (about
  half the citizens elsewhere) and `scale:citizen`; Space `scale:018EBADC` (4.95 host, 3.30 guest) and
  two noun types never at the same place. Unknown noun types carry their vtable for Ghidra.
* Triage of the first full night (2026-11-03, out/detector/20261103-final.md): every signature has a ticket
  (BUG-0461, BUG-0472..0480, BUG-0483..0490; `KNOWN` in tools/detector_report.py) or is not compared by
  design (`worlddiff.IGNORE`: invisible hit spheres, the terrain cursor, missions, orders, inventories, and
  the Space level of detail: `visible_planet` and a planet's creatures / citizens in the whole lists, which
  only the game whose camera is on that planet loads). A new `**new**` row in a later report is a new
  finding: give it a ticket or an IGNORE entry with the reason, never leave it.

## Mirror sizes and the NPC resync (2026-11-03, fix/w40-scale)
<a id="testing-mirror-scale"></a>

* `coop_mirror_scale.py --kind npc|tribe_member|ufo` (suites `mirror_scale_npc`, `mirror_scale_tribe`,
  `mirror_scale_space`, warm, about 80 s each): the size the game gives each original and its mirror on the
  other game (GetScale: the census `scale=` for NPC proxies and the players' ships, `coop.fields list
  tribe_member` for tribe members), 4 rounds 5 s apart after 20 s; FAIL when more than 5 % of the pairs differ
  by more than 12 % (the detector's tolerance). It prints the detector's `<stage>:scale:<kind>` per round.
  Twins: npc.scale off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-125642:mirror_scale_npc), `tribe.scale`, `space.puppet_scale`.
* `coop_npc_resync.py` (suite `npc_resync`): the guest destroys three of its NPC proxies without telling the
  host (`coop.npc forget <id>`); 10 s later each must be a creature of the guest's game again, alive as on the
  host and within 6 m. With the fix the spawn is back within about a second. Twin: npc.resync off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-124409:npc_resync).
* Pitfall met on the way: a shell loop `until ! pgrep -f <script>` waits for itself (its own command line
  holds the pattern), the same trap as `pkill -f` (AGENTS.md 3): wait on the background task, not on pgrep.
## World objects owned by the host (2026-11-03, fix/w40-world-objects)
<a id="testing-world-objects"></a>

`tools/tests/coop_world_objects.py --kind <k>` (mods/coop/worldobj.cpp, nest.cpp;
docs/re/creature.md#creature-world-objects), warm, ~1-3 min each. Every kind asserts the game's own state in
the other player's game, both ways where the kind has two:

* `wobj_ornament` (BUG-0459 / BUG-0473): a bone with a part reward at the same place on both games; the guest
  uses it (`coop.wobj use`: what the game's interact node does at its end), the host's reward is used up, the
  host's avatar uses it too: one part more on each game (`coop.parts`), not two.
* `wobj_fruit` (BUG-0472): two fruit on the ground at the same places; the host eats one (`coop.wobj eat`:
  cFruit_SetState 5, the eat node's end), it is gone from the guest's game; the guest eats the other.
* `wobj_tree` (BUG-0472): a fruit falls from a tree (`coop.wobj drop <tree> <slot>`: the flora's DropFruit)
  in one game: the same tree's mask in the other game loses the slot and a fruit lies under it, both ways.
* `wobj_herd` (BUG-0460): the host's avatar kills the creatures of the nearest nest of another species until
  the species is extinct: the herd +0x190 / nest +0x120 in the guest's game too.
* `nest_eggs_tribe` (BUG-0474, tribe fixture): every egg at the animal nests in the host's game is in the
  guest's within 1.5 m (`coop.census all`).
* `coop.wobj` prints per kind the binds, applied / dropped / missing counts and the requests;
  `coop.wobj list <kind> [r] [x y z]` this game's objects of a kind with the host object each is bound to.
* Each fails with its switch off (wobj.ornament off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-123009:wobj_ornament)|wobj.fruit|wobj.tree|wobj.herd|nest.eggs_tribe`).
* The detector's `coop.census all` leaves fruit hanging in a tree (cFruit +0x16C state 0) out of its rows (the
  noun counts keep them): each game's flora makes them near its own camera, so a walking guest had 15 "unmatched"
  hanging fruit at trees whose masks were equal on both games. The trees are compared by `wobj.tree`. Rocks
  show the same pattern (BUG-0498, 29 at once on the walking guest only, gone again): not left out yet.
* Detector numbers of this branch (24 comparisons per stage each, SPORE_DETECTOR=20): switches off
  out/lab/20261103-130419: `Creature:unmatched:fruit` 96%, `Tribe:unmatched:fruit` 92%, `Tribe:host_only:egg`
  54%; on out/lab/20261103-131403: 46%, 8%, 0%.
## Editors, DNA and Cell parts between the players: editor_sync, dna_spend, cell_parts (2026-11-03, fix/w40-editor)
<a id="testing-editor-sync"></a>

* `coop_editor_sync.py --case guest` (suite `editor_sync_guest`, ~3 min, creature fixture): +40 DNA on
  the host, `coop.vote evolve`, the guest's "I'm ready", both editors open (real input); the host leaves
  with done, the guest drags an unlocked mouth (its own editor locks the species' uncollected parts:
  the first column's lower rows at y 780) and presses done. Checked: the guest's game's DNA drops by the
  price and stays there, the host's total too (BUG-0466; creations.own_editor_dna off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-143445:editor_sync_guest)).
* `--case spend` (suite `dna_spend`, ~1.5 min): `coop.dna add -25` on the guest (AddEvolutionPoints in its
  own game): the host's total and the guest's game both lose 25 (core.dna_spend off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-143105:dna_spend)).
* `--case host` (in no suite): the host edits and evolves, the guest's puppet should take the host's new
  species (BUG-0457). The host's evolution is not applied in the test yet (docs/re/creations.md#creations-own-editor-dna).
* Pitfalls: `coop.vote editor` opens the "edit a creation" editor also for the host: its done never
  evolves the species and costs no DNA. +150 DNA on the creature fixture grows the brain: a paused
  caption holds the vote's editor for 60 s (Enter on the caption: `cinematic ... playing` in coop.status).
  The DNA shown in an editor is the editor's own budget: `coop.dna` reads the game's value, which changes
  only when the editor closes.
* `coop_cell_parts.py` (suite `cell_parts`, ~1 min, cell fixture): `coop.parts cell collect <i>` on the
  guest (the game's own CollectPart), the host's part state and mating-call button within 15 s, then the
  other way (BUG-0467; `SPORE_FIX_OFF=parts.shared_cell` fails). `coop.parts cell` prints the 13 states.
## NPCs and mirrors of objects that go away (2026-11-03, fix/w40-crashes)
<a id="testing-lost-objects"></a>

* `coop_npc_lost_target.py` (suite `npc_lost_target`, ~2 min, BUG-0453 / BUG-0456): the guest hits a host
  NPC through the damage filter (`coop.npc hit <id> 0.3`) until the NPC is in its attack node 0x02D852E6
  with the puppet as its target (host: `[npc+0xE7C] == puppet+0x5A8`, `[[npc+0xB4C]+0x1D8]`), then
  `coop.puppet respawn 3` (host: every partner's puppet is destroyed now and shown again 3 s later, as
  on a death) and reads every NPC's 8 stimulus slots for the destroyed puppet; then `coop.attackcut`
  (the next NPC in its attack animation gets SetTarget(null)) twice. npc.attack_lost_target off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-143947:npc_lost_target),
  npc.stale_sender: ~135 faults at 0xD65D23 and ~30 stale senders. A removal alone hits the crash only
  when the attack animation plays in that frame (none in 3 runs of 6-8 removals): the armed cut is the
  deterministic half. The puppet's own 3 s hide makes a `puppet` monitor line (allowed in suite.py).
* `coop_cell_unknown_model.py` (suite `cell_unknown_model`, ~1 min, BUG-0455): `coop.cell spawn <slot> dx
  dy <level> <model instance hex>` on the host makes a copy of an NPC cell and sends it to the guests
  with that model instance (cellsync::set_fake_model; 0 clears it). cell.unknown_model off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-144746:cell_unknown_model):
  the guest faults at 0xE83EC8 (read 0x9C) and makes no further mirrors.

## Creature: sneak, relations, NPC animations (2026-11-03, fix/w40-creature-acts)
<a id="testing-creature-acts"></a>

* `creature_sneak` (coop_creature_sneak.py, ~1 min warm): each player sneaks (`coop.sneak on`, the game's setter;
  the guest's fixture creature has no sneak ability, so `coop.sneak force`); the other game's puppet is read with
  `coop.sneak` (+0xBB1, noise radius +0xB80, alpha +0xB7C, model alpha). The alpha eases over 2-5 s, the test
  compares it with the actor's own after 3 s. creature.sneak off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-151356:creature_sneak).
* `creature_relations` (coop_creature_relations.py, ~1 min warm): `coop.social rel` lists per NPC id the game's
  GetRelationship(avatar, npc), CreatureSocialMode(npc), the tuning and its key; the guest's proxies are made again
  after the switches (`coop.npc forget`, the host resends) and put into the state of a proxy made in a herd of ours
  (`coop.npc untune`). creature.relations off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-152525:creature_relations) and npc.tuning off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-152848:creature_relations).
* `coop_npc_anims.py` (not in a suite: BUG-0464 open): samples `coop.npc cur` (vt 0x58 GetCurrentAnimation per NPC
  id) on both games for 40 s; fails on this code (7-9 % of the samples match).

## The play_* bots: what their chronic failures were (2026-11-03, fix/w40-play)
<a id="testing-play-chronic"></a>

* play_tribe `sync t*: 90% within 1.5 m` (0 of 9 runs, BUG-0481) was the measurement: it compared a guest's
  member with where the host has it now, but the mirrors follow the host's states 0.2 s back on purpose
  (docs/re/tribe.md#tribe-mirror-lag); the members run at 8-9 m/s, so 0.22 s x 8.4 m/s = 1.85 m p90 while the
  mirrors were 0.09 m p90 off the host's path. play_tribe now reads the host's coop.sync back to back for
  0.45 s (0.6 s in the measuring runs) before each guest read (the probe: `probe standing / walking` lines, best lag, rows in
  `out/lane<N>/track/play_tribe_probe_*.json`) and compares a citizen with the host's path over 0.32 s
  (TRIBE_LAG: the 0.2 s delay + one 0.12 s send interval), as coop_sync.py does with its LAG_WINDOW; the raw
  p90 is printed. Planted desync: `PLAY_TRIBE_GUEST_CMDS="coop.tribe delay 0.6"` (mirrors 0.6 s late) fails
  it (p90 2.71 m, best lag 0.60 s, out/lab/20261103-152720). The guest's minimap calibration prints the three
  points and the busy state when it fails (seen once, 20261103-012624 #3, not analysed).
* play_creature: the brain upgrade caption ("Brain power!", cinematic F6A4B1E1, after 100 DNA) waits for OK;
  the bots did not answer it and stood in it for the rest of the run: no hunts, `joint hunts happened (+0)`
  (BUG-0500) and the chat lines typed under its input lock were lost (a real bug, BUG-0482, fixed by
  `core.ui_locked_edit`). The bots press Enter on it now (`caption_ok`).
* play_creature `sync p*: never more than 6 m apart` on one sample right after a death (BUG-0499): the
  puppet slid after its creature's respawn / egg jump; `creature.puppet_jump`. Test `coop_puppet_jump.py`
  (`puppet_jump`, ~1.6 min cold): each player dies, the other's coop.track: the puppet within 1 m of where a
  jumping target landed within 0.15 s (off: 0.29 s for the 6 m egg jump).
* `coop_chat_caption.py` (`chat_caption`, ~1.6 min cold): CRG_ClaimNest on one game (input_lock=1), F9, one
  click on the chat line, `text`, Send: the line in both chats; then without a caption, typed once.
## Cell mirrors that outlive the host's cell, plants and rocks per camera, the host's real evolution (2026-11-03, fix/w40-cell-evo)
<a id="testing-world-lod"></a>

* `coop_cell_gone.py` (BUG-0480, cell fixture, ~1 min warm): a guest's mirror is *stale* when the host's game
  had that cell index in neither of two dumps around the guest's dump (`coop.census all`, the first one 2.5 s
  before it). `--case lost` (suite `cell_gone`): the guest drops the host's MSG_CELL_STATE for 4 s
  (`coop.pool statehold <s>`) while the host destroys 8 cells near it (`coop.pool cull <r> <n>`, DestroyCell),
  then the state flows again: no stale mirror (0 in 6 rounds, out/lab/20261103-154618). `--case held` (suite
  `cell_gone_probe`): the state stays lost during the sample: the probe must see stale mirrors (its own FAIL
  case, out/lab/20261103-155103). `--case play` (suite `cell_gone_play`, extended): both swim, the host bites;
  0 stale in 4 of 6 runs, 49 meat mirrors at once in 2 cold runs (round 5 both times; the guest's mirror entry
  was refreshed 0.2 s before, the host's `coop.pool cell` and its census did not have the index:
  out/lab/20261103-155103, 20261103-155433; cause not found, BUG-0480).
  CORRECTION (2026-11-06, fix/w45-leftovers): those were host cells born after the first host dump and destroyed
  by the game's cull just before the second (docs/re/cell.md#cell-short-lived); a candidate now counts as stale
  only when the host's `coop.pool cell <key>` says it stopped sending it at least 1 s before the guest's dump
  (`last sent ... s ago`). `--case play` also fails on a host cell within 25 m of the guest (in both host dumps)
  that the guest has no mirror of.
* The detector's Cell compare (tools/tests/worlddiff.py `pair_dump`, `CELL_BRACKET`): the host is dumped before
  and after the guest, 1.5 s apart; a guest's proxy counts as `guest_only:cell` only when the host had its
  index in neither dump, a host cell as `host_only:cell` only when it had it in both. Cell cells live for
  seconds (food eaten, prey killed, a level change replacing the pool: 369 at once in out/lab/20261103-012624
  play_cell#2, host 397 rows / guest 1050), and one host dump next to one guest dump took a mirror on its way
  out (0.1 s, or 1 s after a lost chunk) for a stale one. `SPORE_DETECTOR_BRACKET=0`: one host dump (the old compare).
* `coop_world_lod.py` (suite `world_lod`, creature fixture, ~2 min, BUG-0473 / BUG-0498): the host stands, the
  guest walks away in 35 m steps to 200 m and back; both games' whole lists every step. Rocks: the 1 rock of the
  save is in both; 28 more appear in the guest's list only once it walks (30-75 m ahead of it, never in the
  host's, which stood 1 m from the guest at the start) and stay there. Plants (`game_plant`): 0-2 in a whole
  list, always 8-14 m from that game's own player, never in the other game (out/lab/20261103-161705). Both are
  made by each game around its own camera: `rock` and `game_plant` are in worlddiff.IGNORE. The test fails when
  an object one game has only lies near the other player (a real difference that player could walk to).
* `coop_editor_sync.py --case host` (suite `editor_sync_host`) and `--case host2` (`editor_sync_host2`, two
  evolutions in a row): the drag at y 170 never added a part in the host's evolution editor (the uncollected
  parts are locked there too); at y 780 it does, and the host's evolution is applied (DNA 40 -> 15 after the
  editor, the avatar's key 065CBE70 -> 29141F13, then 29141FE7 -> 29141FEC). The DNA shown during the editor is
  the editor's own budget (40 -> 40 in the log even after the part). The check: the guest's puppet species is
  the host's bundle key there (`player 0 creature:` of `coop.creations`, a content key, new per version) or
  its world key, with the host's creature's name. `coop.creations profile <hex>` prints the species profile the
  game has for a creature key (pointer, +0x504 key, +0x53C version).
* Pitfall met: a new test file named like an existing one (`coop_cell_stale.py` is BUG-0306's) replaces it
  silently with Write: check `ls tools/tests/<name>` first.
## NPC animations on the guest: npc_anims (2026-11-03, fix/w40-npc-anims)
<a id="testing-npc-anims"></a>

* `npc_anims` (coop_npc_anims.py, ~1.7 min cold, suite full): 40 s of the NPCs' own behaviour (no command), both
  games sampled twice a second with `coop.npc cur` (GetCurrentAnimation per NPC id); a sample matches when the
  proxy plays the host NPC's animation within 1.2 s; >= 60 %. Then a fight: the guest hits an NPC of another species
  (`coop.npc hit`) until it is in its attack node against the puppet; 15 s sampled, the proxy shows the attack
  animations (>= 60 %, at least one attack animation). Prints the miss pairs (host's, guest's) and `coop.npc anims`
  of both games (seen, idle, sent, played, snapshot counters). npc.anims off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-154027:npc_anims) (15-22 %, fight 0 %);
  on: 79-82 %, fight 83 %. `coop.npc animquiet <s>` (guest): how long the snapshot waits after a start (1.5).
## Puppets freed by the game, guest combat (2026-11-03, fix/w40-guest-combat)
<a id="testing-guest-combat"></a>

* `puppet_freed` (coop_puppet_freed.py, ~1 min warm, BUG-0507): the guest toggles fullscreen twice (two device
  Resets), then its game destroys the host's puppet itself 3 times (`coop.puppet gamekill`: DestroyInstance, none
  of the mod's bookkeeping); `coop.status` `puppet_listed <id> <0|1>` says whether the puppet pointer the mod holds
  is a live creature in the game's object list. creature.puppet_alive off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-171411:puppet_freed) (the dead pointer is
  kept, listed=0).
* `pack_target` (coop_creature_pack_target.py, ~1 min warm, BUG-0512): the host recruits a pack member, clicks the
  guest's creature (the avatar's +0xE7C; the pack did not follow in the lab), then `coop.hp packtarget 1 combatant`
  gives every pack member the puppet as target (SetTarget with the combatant); the host's game must hold no pack
  member aimed at the puppet 0.5 s later. npc.pack_spares_partners off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-172853:pack_target) (16 of 16 samples).
* `cell_ko_bite` (coop_cell_ko_bite.py, ~1.5 min, BUG-0509): the guest (then the host) is knocked out as in
  cell_ko_food and bites the nearest creature 5 times through the game's Bite (`coop.pool realbite`, the first
  bite names it: `bit c<host key>`); the creature's hp in the host's game (`coop.pool cell c<key>`) must hold.
  cell.ko_no_bite off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-173329:cell_ko_bite) (killed). The host's refusal of a knocked-out guest's MSG_CELL_HIT is not
  reached by it (the guest blocks first).
* `puppet_deep` (coop_puppet_walk.py with `coop.track lift -6`, BUG-0513): the walking guest's states 6 m under the
  host's ground; creature.puppet_deep off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-174020:partner_silent) (144 frames under). Standing, the game keeps a puppet on
  its ground by itself: only a walk shows it.
* `partner_silent` (coop_partner_silent.py, ~1 min, BUG-0513): `frame.limit 9000` stalls the guest for 16 s; the host's
  toasts (`coop.status` `toast ... '<text>'`) must say it is not responding, then responding again.
  core.partner_silent off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-174020:partner_silent). The test allows the hitch gate and the monitor's "hidden" rule (made on
  purpose).

## The host's editor without a reload (2026-11-03, fix/w40-no-reload)
<a id="testing-evolve-in-place"></a>

* `coop_evolve_in_place.py --case cell` (suite `evolve_in_place_cell`, cell fixture, ~2.5 min) and `--case creature`
  (`evolve_in_place_creature`, creature fixture, ~2.5 min), BUG-0508: the guest has no own creations. Cell: the
  host's mating call, the vote, an eye moved, done. Creature: +40 DNA, `coop.vote evolve`, the unlocked mouth at
  y 780 (#testing-world-lod's note), the guest's red cross. Then every guest mode 0.5 s apart for 60 s after the host
  is back: no GalaxyGameEntry / LoadGame, the host's `world saves ... for shares` unchanged, the guest's puppet =
  the host's newest bundle with its name, the guest's own cell model / avatar key = the host's new key, Creature:
  `world player species` (coop.creations, cSpeciesManager +0xA4) the same on both. world.evolve_in_place off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-173049:evolve_in_place_cell)
  fails (the reload: menu 3-4 s). `coop.status` "evolve in place: kept / sent after all / saves", `coop.creations`
  "follow" and "world player species" lines.
* Pitfall met: `on_mode_change` runs before `g_adapter` / `g_world` follow the new mode: code there that needs the
  stage's adapter takes `modes::for_mode(to)`.

## The party's DNA pace: dna_pace, dna_pace_cell (2026-11-03, fix/w40-dna-social)
<a id="testing-dna-pace"></a>

* `coop_dna_pace.py [--cell]` (BUG-0510, docs/re/creature.md#creature-dna-pace): both players earn 20
  through the game's reward function (`coop.dna gain 20`, `coop.pool meal 20`), checked on both games'
  own value: +20 with the pace, a guest's spend of 10 whole, `coop.dna pace 0` on the host +40.
  core.dna_pace off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-180306:dna_pace) (+40). ~70 s each, cold.
* Test setups keep exact amounts: `coop.dna add N` and `coop.pool food N` are NOT scaled by the pace
  (`dna_pace::g_bypass`); use `coop.dna gain N` / `coop.pool meal N [plant]` for a gain as the game
  makes it. Real kills / social wins / meals in other tests are scaled (N = 2 in a two-player test):
  a test that expects a kill's full DNA reward on the shared total must read the divisor
  (`coop.status` line `dna pace: div=...`).
* `coop_creature_social_bar.py` (suite `creature_social_bar`, BUG-0518): the guest engages a Kook by real
  input and clicks the social ability's button (550,1020 on the 1440x1080 window, the first green slot),
  never a key; the host's Kook impressed, the guest's proxy impressed, the species table +1 on both.
  social.bar_click off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-181651:creature_social_bar). ~65 s cold (warm in the suite).

## The settings window without My Spore Creations: save_areas (2026-11-03, fix/w40-misc)
<a id="testing-save-areas"></a>

`coop_save_areas.py` (suite `save_areas`, ~1 min, one game: the lane's guest instance) replaces the guest
profile's `Documents\My Spore Creations` with a plain file, starts the game, waits for the galaxy menu and its
intro cinematic (`(menu intro)` in coop.status, the buttons are hidden until it ends; 900 frames were not
enough), then clicks the Spore button (16,1062) and Settings (660,560) in the 1440x1080 window. It checks `exc`,
the three save areas (`call Resource::GetDatabaseByID cdecl 0x11AC197`) and the window manager's modal window;
the folder is put back at the end. BUG-0506: game.save_areas off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-180851:save_areas) (fault at 0x6025A9).

## Cell level changes on two games: cell_grow (2026-11-03, fix/w40-misc)
<a id="testing-cell-grow"></a>

`coop_cell_grow.py` (suite `cell_grow`, cell fixture, ~70 s cold): the host's food goes up (`coop.pool food 30`
until `level=` changes) twice; during each level change the test compares, every 0.3 s, the host's cells with their
mirrors on the guest (coop.census, matched by the host's cell index) in the guest's metres (each position times
its game's `world_scale=` from coop.pool, read before and after the dump). Fails when the p90 error of a sample is
2 m or more. BUG-0511: cell.world_scale off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-181829:cell_grow) gives 14-18 m (FAILS), the fix 0.1 m.

## Save areas at startup and in the editor: save_areas_editor, fixes_off.txt (2026-11-03, fix/w40-misc)
<a id="testing-save-areas-editor"></a>

* `coop_save_areas_editor.py` (suite `save_areas_editor`, cell fixture, ~70 s): the guest profile's
  `Documents\My Spore Creations` becomes a plain file before the games start; the guest's game must have the three
  save areas, its own mating call opens its Cell editor and it must not fault there (0x633765, GitHub #190).
* `game.save_areas` acts while the game starts, before a console can switch it: a profile file
  `<AppData>\Spore\SporeCoop\fixes_off.txt` (one fix name per line, `lane.GUEST_DIR + '/SporeCoop'`) switches fixes off
  when coop.dll loads (log: `fix <name> switched off at startup`). `save_areas` and `save_areas_editor` write it for
  game.save_areas off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-180851:save_areas) and remove it at the end. `save_areas` now also reads the game's log line
  `save areas after the game's startup` to show that the game's own startup left the areas out.
## A failed game start on purpose (2026-11-03, fix/w40-gh-issues)
<a id="testing-initfail"></a>

* `kit_initfail.py` (BUG-0521): a file `SporebinEP1\mods\test-initfail-<instance>` is read and removed by
  SporeKit's App::cSporeApp::Init hook, which then returns 0 without calling the game's Init: the game ends with
  ExitProcess(0) at frame 1, as on the player's PC. `off` in the file switches `kit.fix initfail` off from the
  start (the twin run; `SPORE_FIX_OFF=initfail` in the test writes it). ~25 s on one lane.
* Pitfall: returning 0 **after** the game's full Init does not work for this: the game's teardown then faults
  (0xC0000005 in MSVCR90 / steam_api frames), a crash report instead of the clean exit.

## Tribe actions of 0.7.5: tools (2026-11-03, fix/w41-tribe-actions)
<a id="testing-tribe-tools"></a>

* `coop_tribe_tools.py [--nofix] [--type 1] [--dist 9]` (suite `tribe_tools`, ~1.5 min cold): `coop.tribe build
  <type> [m]` (host, test setup: the 'tribe' fixture's palette is locked) makes a tool of the player tribe as
  the palette's placement does, `m` metres from the village centre; `coop.tribe tools` lists the player tribe's
  tools (`tool <i> <ptr> serial= type= pos=`) and what each member holds (`held <id> owner= tool=`, the game's
  +0x102C); `coop.tribe grab <member id> <tool index>` gives the member the GrabTool order a click on the tool
  gives (DoActionForObjects: a guest sends it to the host). `coop.wobj` prints `made=` for the kind
  `tribe_tool` (copies of host tools a guest made). `--nofix` = wobj.tribe_tool, tribe.tool_hold off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-234416:tribe_tools).
* The fixture's player tribe has one tool, the fire pit (type 10), on both games; the rack (type 1) comes
  out on the village's edge 9 m off the centre. The host's member took the weapon 3-37 s after the order.
* `coop_tribe_epic_damage.py [--nofix] [--min-blow 30]` (suite `tribe_epic_damage`, ~1.5 min cold): `coop.tribe epic`
  (host) spawns the co-op epic 60 m off, `coop.tribe epic near <member id>` puts it 6 m from a member (repeated: it
  walks off), `coop.tribe epic stats` lists every live epic (`ours=`, hp, size, its herd's archetype and
  multipliers, `blows= last= max=`: its blows on members, counted in the host's citizen TakeDamage hook). The
  fixture's own epic does not hit anybody in the test (it is far off). Two blows come within 10-40 s.
## Tribe: a guest's saves and own tribes (2026-11-03, fix/w41-tribe-world)
<a id="testing-tribe-guest-world"></a>

* `coop_tribe_save_strip.py` (suite `tribe_save_strip`, ~2 min, the free lane for Carol): Carol joins the
  host's tribe world, the host adds 4 adults (`coop.tribe spawn 4`) and forms an NPC tribe 70 m away
  (`coop.tribe npc_tribe 3 70`); Carol saves (`coop.save`), restarts alone and loads: her player tribe holds her
  own members only and no tribe stands where the made one did (`coop.tribe` marks `made=1` tribes and `ours=1`
  members on a guest). tribe.save_strip off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-234621:tribe_save_strip). The host's game forms more NPC tribes of its own
  while the test runs (2 more in 2 min on the tribe fixture): compare tribes by place, not by count.
* `coop_tribe_guest_tribes.py` (suite `tribe_guest_tribes`, cold, ~2 min): `coop.tribe form` on the guest runs
  its game's NPC tribe controller's forming (NpcTribeController_FormTribe, what the game does during play); then
  with the fix off for a moment a tribe the host has not is made and must lose its members once the fix is on.
  `SPORE_FIX_OFF=tribe.guest_tribes` fails.
## Civ roads and citizens (2026-11-04, fix/w41-civ-citizens)
<a id="testing-civ-roads-citizens"></a>

* `coop_civ_roads.py` (suite `civ_roads`, warm, about 50 s): the host's game adds a trade route (`coop.civ roads 0 1`,
  the game's AddTradeRoute); 8 s later the guest has as many road objects (`coop.civ nouns 2B8A4E7`) and both cities
  list the route. Twin: civ.roads off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-235005:civ_roads) (guest: no road).
* `coop_civ_citizens.py` (suite `civ_citizens`, warm, about 100 s): 8 rounds 6 s apart, the citizens of both games
  around the same centre (`coop.census all`): at most 10 % of the host's without a partner within 15 m and at most
  10 % of the unambiguous pairs (each the other's nearest within 3 m, the next 2 m farther) of another size.
  Twins: civ.citizens off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-235237:civ_citizens) (about half unpaired), `civ.citizen_scale` (sizes differ).
* Pitfall met: a lab run with `SPORE_FIX_OFF` leaves the switch off in the warm games; the next run without it on
  the same lane reused them (`fix=0` in `coop.wobj`). Run the PASS after a twin with `--cold`.

## Civ shots between the games (2026-11-04, fix/w41-civ-combat)
<a id="testing-civ-shots"></a>

* `coop_civ_shots.py` (suite `civ_shots`, warm, about 110 s): the host's military vehicles attack the nearest NPC
  city (`coop.civ attack <id> <city> 2`: the game's SetOrder); 60 samples 1 s apart of the projectile objects in
  each game's noun list (`coop.civ nouns 24270C5` and the other projectile nouns). PASS: the host fired, the
  guest had projectiles in at least half the host's samples, at most about twice as many, and the city's
  building hit points on the guest did not fall (its copies of the shots hurt nothing). Twins:
  civ.shots off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-015446:civ_shots) (no projectile on the guest), `civ.shot_damage` (the guest's city loses hit points).
  The status line `shots:` (`coop.civ`) counts the host's FireTool calls seen, the guest's calls, the targets
  found and the hits dropped.
* `sync_civ_loss` (coop_sync.py civ under SPORE_NET=burst, cold, about 1 min): the sync_burst variant for Civ
  alone, for BUG-0438. With one vehicle sampled 16 times its p90 is the second worst sample: one burst decides
  a run (see the ticket).
## Creature leftovers of 0.7.5 (2026-11-03, fix/w41-creature-left)
<a id="testing-k1-creature"></a>

* `creature_social_meter` (coop_creature_social_meter.py, ~1.2 min warm): the guest's social game with a Kook by
  real input; `coop.social meter` prints the game's meter object (`visible=` the layout's own byte,
  `visible_at_win=`, `rounds=`, `stage_win_msgs=` the 0x60B4123 the creature-stage handler got). The Kook needs one
  round: the win usually comes within the engagement's first second, so the test reads `visible_at_win`, not a
  live sample. The meter's bar fields stay 0.0 on the guest (not laid out in that time): no bar check.
* `chat_modal` (coop_chat_modal.py, ~1 min warm): the host's "game saved" box held up with `coop.save hold`
  (`coop.save box` says whether it is up, `coop.save confirm` lets the mod confirm it); `coop.uistate` has
  `modal=` (the window manager's modal window) next to `input_lock=`.
* `nest_heal` (coop_nest_heal.py, ~1.7 min): each player at the nest with `coop.team off` (the pack regeneration
  would heal too) and `coop.team hp 3`, 12 s; then 100 m away. Both heal at the fixture's nest (BUG-0496 not
  reproduced).
* `evolve_key` (coop_evolve_in_place.py --case creature --nosave, ~2.5 min): `coop.evokey nosave` turns the host's
  in-place save off (a host alone does not save either); `coop.evokey` prints `keys_set=`.

## Puppet look: jumps, nest mound, stops, the gait near the camera (2026-11-04, fix/w41-puppet-look)
<a id="testing-puppet-look"></a>

* `coop_puppet_walk.py --air` (suite `puppet_air`, warm, ~1.5 min: `--dir guest --jumps 0.9 --secs 30`, hops by
  `coop.abilities lift 1.5`): of the frames with the walker's target more than 0.4 m over the observer's ground, the
  next frame draws the puppet at least half as high in >= 80 % (at least 5 hops). With `--air` a drawn frame step that
  follows a step of the target itself (the hop is a teleport of the walker's own creature) is no jump of the driving.
  creature.puppet_air off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-025342:puppet_air) (5 %; with the fix 99 %).
  BUG-1092: the "no jump of the puppet while it walks" check fails with `drive.agl_lerp` off only at the lab's usual
  40-70 fps (a 1.5 m step at a hop's start in a 15 ms frame); in a slow cold run (28 fps, 50-70 ms frames) the hitch
  allowance covers it, so a FAIL claim needs `--repeat 2` or more (lab 20261113-191329: #1 28 fps no step, #2 67 fps 9).
  With `--air` the walk gait check holds the puppet to the walker's own gait share less 10 points (at most 80 %): a
  walker that hops often has no gait in the air either.
* `--mound x,y,z` (suite `puppet_mound`, cold: `--goto`): the walker stands 10 s 0.5 m over that point (it lands on
  the fixture's nest mound, lower part at -128.4,-487.5,-67.4), then walks; checks that of the frames with the target
  over 0.15 m above GetHeightAt and the puppet on the screen at most 10 % are drawn 0.15 m under the walker's height.
  creature.puppet_mound off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-025830:puppet_mound) (179 of 303 frames).
* `--stop-walk`: walks of 1-2.5 s by W, each followed by a 1.4 s stop, 60 % of them abrupt (`coop.abilities halt`:
  StopMovement, a teleport in place, velocity 0); prints per stop the drawn way after the stop less the target's
  (`slid on ...`) and checks at most 10 % over 0.15 m. Not in the suite: no stop slid with the 0.7.4 driving (BUG-0408).
* `--zoom N`: both cameras zoomed out by N wheel turns (`wheel x y -5`); the wheel stops at 25-60 px/m.
* `coop.track` column 29 `ppm`: pixels per metre of the creature on this game's screen (0 off screen). puppet_walk
  judges the walk gait only where it is >= 10 (BUG-0436: three gait-0 runs had ~1 px/m, the camera hundreds of m
  away) and prints `NOT MEASURED ... the observer's camera is far away` when most frames are farther.
* `coop.track air <v>` (tests): the puppet in the air 0 placed and marked not grounded (the fix), 1 placed only, 2
  teleported, 3 walked on (walk_place).
## Cell leftovers of 0.7.5: the camera, the partner in a level change, Cell twins (2026-11-04, fix/w41-cell-left)
<a id="testing-l1-cell"></a>

* `cell_camera` (coop_cell_camera.py, cell fixture, ~1 min warm): waits for the hatch to end (`coop.uistate`
  `input_lock=0` and `cine=0`: during the hatch the game puts the cell back at its start, a jump made then is
  undone); the guest `coop.pool tp 40 0`, then the host `coop.pool selfhit 250` with the guest 40 m away (it
  respawns next to the guest after 10 s). `coop.pool cam` prints the camera (`off=` the drawn point to the own
  cell). Fails when `off` is 1.5 m or more 3 s after each jump. BUG-0343: cell.camera_snap off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-020658:cell_camera) 7.0 m
  (FAILS, lab 20261104-020658), the fix 0.1-0.2 m (lab 20261104-020550).
* `cell_puppet_scale` (coop_cell_puppet_scale.py, ~70 s): both cells idle 7 m apart, the host's food up until two
  level changes; every 0.25 s `coop.pool scalepos` on both (scale, own cell, puppets in one frame); the error is
  the puppet against the partner's own cell, both times their game's scale, in the drawing game's metres.
  BUG-0519: SPORE_FIX_OFF=cell.puppet_scale p90 8.0 / 4.2 m (FAILS, lab 20261104-021951), the fix 0.5 / 0.3 m.
* `parts_cell_twin` (coop_parts_shared.py --from-cell --guest-cell-part, ~2.5 min cold): the guest collects a Cell
  part with a creature twin that neither game has (`coop.parts cell collect <i>`), then Cell -> Creature the
  players' way; the twin must be IsUnlocked (`coop.parts states`, the `u`) on both games, then the test stops.
  BUG-0446: SPORE_FIX_OFF=parts.shared_cell FAILS (lab 20261104-022323), on PASS (lab 20261104-022114).
## Tribe: orders and the grab spots (2026-11-04, fix/w41-tribe-orders)
<a id="testing-tribe-orders"></a>

* `coop.tribe ai <member id>` (any game; the host's is the one that counts): the member's order record (`rec=`
  action, `target=`, `has=`), behaviour node (`node=`, `depth=`), the leaf node's memory (`mem=` state, the tool,
  the tool's position at the enter, flags, claimed spot, wait counter for the grab node 0x0462854D), the walk
  (`mode=`, `flags=`, `goal=`, `r=`) and `sel=`. `coop.tribe layout <tool type>` (host): the tribe's grab spots of
  that type (place, `used=`, the member on it). `coop.tribe put <id> <x> <y> <z>` (host): test setup, a member onto
  the ground there. docs/re/tribe.md#tribe-orders.
* `coop_tribe_tools.py`: the guest's member walks to one of the rack's grab spots (a ring ~7 m round it) and,
  in some runs, stops 1.5 m short of it for good (3 of 8 runs before the fix). Twin: `SPORE_FIX_OFF=tribe.grab_spot`
  over `--repeat` (the failure is not deterministic: putting the member next to the fire pit spot, or another
  member onto the spot, with `coop.tribe put` did not make it stop: it reached the spot or took another one).
  `--own`: the host orders one of its own members (not the chief: tool 11 does not grab) the same way, a control.
* play_tribe logs `host ai #<id>: ...` for every member of an order nobody acted on.
* `creations` (coop_creations.py, ~1 min, BUG-0345 since 2026-11-04): the guest's own creature by the per-world
  rule: `coop.creations unchoose creature` + `worlds forget` (a world it never played its creature in) -> the
  world's species; `choose` -> own, the notice "plays its own creature" in both game logs, `worlds` records it;
  unchoose (same world) -> still own; forget -> the world's species; the window's next. The host knows the
  guest's creature under its shared remapped key (7C...), not the guest's id: compare the host's puppet with
  "not the world's species". SPORE_FIX_OFF=creations.guest_world_species
  FAILS (lab 20261104-033933).
## Watchdog, world transfer, world events (2026-11-04, fix/w41-infra)
<a id="testing-g1-infra"></a>

* `kit_watchdog.py` (BUG-0347, one game, ~2 min): `kit.test.window minimize` for 40 s, then `kit.test.hang 40000`.
  Minimized under Wine the frames stop (IsIconic 1, 66 -> 66) while App::Canvas::Tick goes on. `SPORE_FIX_OFF=hangloop`
  (or `--old`) fails the minimize case (the WATCHDOG dump). Pitfall: a hidden window (`kit.test.window hide`,
  SW_HIDE) is no pause under Wine: the game goes on presenting without the frame cap (~80 000 frames/s, 440 ->
  84 282 in 4 s), so that case is only run with `--case hide`.
* World transfer statistics: the host logs one line per transfer when the guest has acknowledged all of it,
  `world: transfer to N acknowledged (KB in s, KB/s; packets P, resends R = x %, rtt ms)`. The fix's switch
  `net.bulk_acks` (BUG-0405); measure with `rejoin_race_long` (clean loopback, the guest loads while the world
  comes) and `rejoin_mobile` (SPORE_NET=mobile), each twice (`SPORE_FIX_OFF=net.bulk_acks` and on). On the clean
  link: 27 transfers 63 % resends (160 228 of 255 858 packets), median 2.2 s / 1571 KB/s (off,
  out/lab/20261104-032411) against 33 transfers 0 resends of 117 813 packets, median 1.2 s / 2939 KB/s (on,
  out/lab/20261104-033012). net_tests `bulk_busy_receiver` simulates the same (a guest that reads once per 200-950
  ms frame, 256 packets per update) on clean, 40 ms / 3 % and 150 ms / 10 % links.
* `coop_drama_guest.py` (BUG-0486, suite drama_guest, ~1 min warm start): `coop.drama start 2` (the Drama Manager's
  own StartKind for the UFO visit) on the guest and then on the host; the UFOs are counted in each game's object
  list (`coop.census` nouns, worlddiff.NOUNS 'ufo'). creature.guest_events off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-033630:drama_guest) (the guest's UFO).
* CORRECTION (2026-11-04, fix/w41-cell-left): coop_creations.py no longer leaves the fixture world recorded (that made
  later tests depend on the order and on the lane). Tests that need the guest's own creature choose it and put the
  guest's choice and this world's record back (`tools/tests/creations_state.py`: save / choose_own / restore; used by
  creations, creations_rejoin, old_species), and wait until the host has the guest's own creature rather than the
  world's species it announces first. Verified in both orders, --cold: creations, creations_cell, creations_rejoin,
  old_species, npc_swap, creation_leave OK (lab 20261104-053801 .. 20261104-060316); legless_guest fails either way
  (BUG-0533, not the rule).
## Tribe tools of every tribe, a guest's purchase, orders during a gather (2026-11-04, fix/w42-tribe-left)
<a id="testing-tribe-tools-all"></a>

* `coop_tribe_tools_all.py` (suite `tribe_tools_all`, BUG-0523): the host forms an NPC tribe (`coop.tribe npc_tribe 3
  70`) and places a rack for it (`coop.tribe place <host tribe index> <type> <m> [deg]`, any role: the index is the
  host's MSG_TRIBE_STATE order, a guest maps it); the guest places an own tool of that tribe. The guest's tribes' own
  tool lists (`coop.tribe tools all`) must match the host's within 3 m near the village. The new tribe's index is
  looked up by its fire pit: an added tribe can shift the indexes of the object list. ~60 s warm.
* `coop_tribe_tool_buy.py` (suite `tribe_tool_buy`, BUG-0524): `coop.tribe buy <type> <m> [deg]` on the guest runs
  the palette's placement calls (the old tool of the type goes, CreateTool, dragged: spatial +0x72) until `coop.tribe
  buy_end`; the host's tool list must have it within 2 m after the drag only, and a guest's member takes the weapon.
  ~65-90 s.
* `coop_tribe_gather_stall.py` (suite `tribe_gather_stall`, BUG-0531 regression check): `coop.tribe order <id>
  <action> <x y z>` (host) sends a guest's member to gather a tree 90-130 m off; the guest's walk order (select +
  walk) is given while it carries the food home (gather state 19). Pitfall: the game's walk ends some metres short
  of goals near the hut: the test checks the member leaves the gather node and walks 5 m of 15 toward the goal.

## Life on a colony planet in Space: space_planet_citizens, space_planet_vehicles, space_colony_spice (2026-11-04, fix/w42-space-planets)
<a id="testing-space-planet"></a>

`tools/tests/coop_space_planet.py --case citizens|vehicles|spice` (space fixture, 3-5 min each;
docs/re/space.md#space-planet-life). Each asserts the game's own objects in the other player's game:

* `citizens` (BUG-0490): both ships land on the home planet, the host's ship is put over the guest's
  (`coop.space over x y z`: on a planet, the own ship over a point at its height), 12 s for the host's game to
  move its citizens there; 3 rounds of `coop.census all` within 400 m of the guest's ground point: every host
  citizen needs a guest citizen within 3 m and of the same size (12 %); FAIL over 5 %. Twin
  `SPORE_FIX_OFF=space.citizens`.
* `vehicles` (BUG-0490): the colony's 40 vehicles, 4 rounds: a host vehicle without a guest vehicle within 15 m
  counts; FAIL over 10 % (the two dumps are a fraction of a second apart at ~20 m/s). Twin `space.vehicles`.
* `spice` (BUG-0537): the host lands (9 pickups by its cities), the guest jumps to the next star and back (its
  game collects the home colony's stored spice into its hold on arrival, as every arrival does); 10 s later the
  host's colony cities keep no more than the guest's, the host's planet shows at most 1 pickup, the host's hold
  is unchanged, and after the guest lands both planets show the same pickups. Twin `space.colony_spice`.
* `coop.space colonyspice`: the feature's counters and this game's colonies with the stored spice of each city;
  `coop.wobj` lines `space_citizen` / `space_vehicle` and `space vehicles drives=`.
* The divergence detector in Space (worlddiff.py): citizens near the guest are compared only when the host's
  game has citizens there (each game puts its pool of 150 at the cities near its own camera); a ship's size is
  compared relative to the own ship of the game that draws it (each game sizes every ship by its camera zoom).

## Space lifecycle tests: saves and rejoins (2026-11-04, fix/w42-space-life)
<a id="testing-space-lifecycle"></a>

* `coop_space_save_strip.py` (~2 min, needs the free lane): Carol (lane B) saves in the host's star system
  with two puppets and a mirror, is restarted alone and loads the save; our ships are told apart in
  `coop.fleet list` by `puppet` / the mirror id, `inv=` and `model=`, and in the reloaded world by type, model
  and the spot they stood on (5 m). The game does not keep the invincible byte: a reloaded puppet is a plain
  Defender (`inv=0`), so "no invincible Defender" alone does not catch it.
* `coop_space_colony_rejoin.py` (~1 min): pitfall: right after `coop.leave` and a join the guest still answers
  `coop.avatar` in its own old world, so `twoinst.wait_guest_in` can return before the host's world is loaded;
  wait for `coop.space world` (`world=N open=1`) to move on first.
* Console answers were cut at 8 KB until 2026-11-04 (SporeKit `out_printf`, BUG-0388): a dump read in pages of
  300 rows got ~97 of each page, silently. Now up to 1 MB per printf (`kit.fix longout`); `coop_space_drawn.dump`
  prints `track dump: N of M rows read` when rows are missing. A test that reads a long answer should still count
  what it got against what the game says it has.
* `SPORE_FIX_OFF=kit.<name>` switches a SporeKit fix (`kit.fix <name> 0`) off on both games (twoinst.start).

## Creature leftovers of 0.7.6 (2026-11-04, fix/w42-creature-left)
<a id="testing-creature-leftovers-076"></a>

* `creature_social_prompts` (coop_creature_social_prompts.py, ~70 s warm, BUG-0525): a real engagement of a Kook, then
  the answers as the key / bar path sends them (`coop.social act <id> 0`, `coop.social answer <id> <hex type>` for an
  ability of another kind). The prompt's animation is checked on the guest's mirror with `coop.npc cur` (the game may
  play another of the animation's family: 042A1CAF as 042A1CB3). A failed social game leaves the guest not engaged; the
  test engages again with `coop.social act` (the click's camera sweep found the Kook again in 1 of 2 runs).
* `puppet_air` and BUG-0532: the 1-3 frame drops come in about 1 run of 3; a FAIL / PASS claim needs a series
  (`--repeat 3 --retry 0` on, `--repeat 4` off). `coop.track air` prints the air hold's counters.
* `PUPPET_JUMP_WORLD=1 coop_puppet_jump.py` (BUG-0536) runs it with the world's species; a lane whose guest profile
  recorded its own creature for the fixture world plays its own creature anyway: the first run clears the record and
  fails, the next `--cold` run plays the world's species. Put the record back afterwards (`coop.creations worlds set
  creature <key>`), other tests choose the own creature themselves.
## The effects relay's cost check: effects_party (2026-11-04, fix/w42-infra)
<a id="testing-effects-cost"></a>

BUG-0527. `coop_effects_party.py` checks that each of the three games spends under 1 % of its main thread in the
relay while all three create 2.5 effects a second (`coop.effects load 1 400 <id>`). The check before measured the
whole `effects::tick` in wall time (`effects cost: tick avg ... over N frames`) and failed on a loaded machine (lane 4,
load average 8-12: 1.0-5.4 %, also with the 0.7.4 build). `coop.effects` now prints the tick's parts
(`effects cost parts: load / rx / live / rest; relay ... in N frames: under 5 ms ..., slow N frames ...`), measured:

* the workload itself (`load`: the game's CreateEffect at the player, what a player's own game does anyway) is
  0.2-3.2 % of the main thread under load: it is no relay cost and is left out;
* ticks over 5 ms (29-35 frames in 20 s at load average 10-12, 0-10 at 8-11, 0 at 6) held 2.6-5.3 % of the wall
  time but 0-5 jiffies of the thread's CPU time (GetThreadTimes, a build of 20261104-122037): the OS preempted them;
* the relay's own cost over the frames under 5 ms is 0.42-0.58 % (lab 20261104-123812; most of it `live_tick`,
  0.25-0.56 %, the release bookkeeping of relayed effects; the hooks 0.0002 %).

The check is now: hooks + the relay part over frames under 5 ms < 1 %, and frames with a relay part of 5 ms or more
< 5 % of the frames (a relay that is slow every frame still fails). `--old-cost` runs the old check (FAIL on lane 4:
the worktree's out/effects_party_tribe_oldcost_20261104.log, 2.3-3.0 %; in the passing run 20261104-123812 the old
numbers were 1.27 % (Alice, Tribe), 1.21 % (Carol, Tribe) and 1.00 % (Alice, Civ)).
* Pitfalls: the thread's CPU time is no measure under Wine (GetThreadTimes moves in 10 ms steps and costs ~50 us
  a call: called every frame it was itself 0.4 % of the main thread). The old number (`tick avg` x frames) also
  restarts every 60 s with the `perf:` line, so a window over that moment was wrong.

## Space play tests: session ends, own systems, diplomacy away, the disable rule after a load (2026-11-04, fix/w42-space-play)
<a id="testing-space-play-w42"></a>

* `coop_space_trade_end.py` (~1 min warm): `coop.space trade hold 2` makes the receiver keep a gift or a sale without
  answering (its answer "lost"); `trade` shows `delivered=N` (gifts the partner's side acknowledged at the transport)
  and `kept_at_end=N`. `hold 1` (no add, no answer) is the old switch for the "still on its way" case.
* `coop_space_allies_own.py` (~1 min warm): the guest founds a record-level colony in the fixture's home system
  (`coop.space allies colonize <PlanetID>`); the host's `allies planet <PlanetID>` must show tech 5 and a cCivData of
  the host's pol. `allies star` lists `loaded(pol=...)`: the political id of the loaded cPlanet. A run of this kind
  must show 0 faults: a record-level colony the game's HUD does not expect faults at 0x107453A (handled, counted).
* `coop_space_diplo_away.py` (~2 min, fixture `space_empire`): `coop.space away 1` on the host stands for an editor
  entered from Space; the check waits 25 s after the host is back so the host's periodic table (every 20 s) has run.
* `coop_space_down_reload.py` (~1 min warm): calls `twoinst.warm_reset` itself inside one test, so a state the
  lab's warm reset carries over (BUG-0257) shows in a single run; it skips when the reset takes over 58 s.
* BUG-0257 pitfall: tests that leave a ship disabled change the next warm test on the same games for 60 s; since
  `space.down_epoch` a load ends that, but other per-world state may still carry over a warm reset.

## A Sporepedia cache without ship models: space_npc_model (2026-11-04, fix/w42-infra)
<a id="testing-space-npc-model"></a>

BUG-0546. `coop_space_npc_model.py --solo` (suite `space_npc_model`; `space_npc_model_coop` with a guest) copies
lane 5's Sporepedia cache of 2026-11-04 (no UFO with its model record) over the host profile's
Pollination.package, loads space_empire, flies to star 004A0014 and checks there is no fault; the lane's own file
comes back at the end. The cache copy is not in git: `out/fixtures/bug0546-Pollination.package` of the main
checkout (else `out/bug0546/lane5-Pollination.package` of the fix/w42-infra worktree); without it the test SKIPs.
It also SKIPs when the guard had no ship to fix (lane 4: its other caches have the models). About 1.5 minutes.
game.ufo_model off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-130233:space_npc_model) (lane 5: out/lab/20261104-130233).

## The guest as a player: stun, flight, flock, nest ally, Tribe ring (2026-11-04, fix/w43-guest-player)
<a id="testing-player-rules"></a>

P1 of 0.7.7 (docs/re/creature.md#creature-player-rules). Each test checks the guest's own game's state.

| Test (suite) | What | Twin switch |
|---|---|---|
| coop_creature_stun.py (creature_stun) | the host's NPC plays its charge on the guest's puppet (`coop.rules charge <npc> <player>`: SetTarget + PlayAbility, the hit and the stun are the game's); the guest's avatar holds stimulus 0x1000; the guest's stun of a proxy stuns the host's NPC (`coop.rules stun <s> <id>`, as its own hit) | creature.stun_relay |
| coop_creature_air.py (creature_air) | a wild NPC bites the guest on the ground, then the guest's creature is kept 1.5 m up for 20 s (`coop.abilities lift`): no host melee hit lands while the guest's own game has it off the ground (`coop.hp dmglog`: `air=1`) | creature.air_immune |
| coop_creature_flock.py (creature_flock) | the host's game starts its Summon Flock event (`coop.drama start 8`); on the guest every flock proxy answers vt 0xD4 friendly and wears the hearts (`coop.rules friendly <id>`) | creature.party_allies, npc.flock_hearts |
| coop_creature_nest_ally.py (creature_nest_ally) | the host's record of a species becomes allied; the guest's herds of it get +0x191 (`coop.rules nests <inst> <type> <group>`), and lose it again | social.nest_ally |
| coop_tribe_target_ring.py (tribe_target_ring) | the guest selects its members and orders an attack (`coop.tribe act 7`); its HUD's ring map holds a live ring under the enemy (`coop.tribe ring <id>`, the HUD's own lookup) | tribe.target_ring |

* `coop.hp dmglog [clear]`: the last 48 hits through the creature TakeDamage hook (victim, attacker, amount, type,
  caller, filtered / applied / direct = the mod's own apply_damage, air = the victim not grounded). A bite of an NPC
  is type 2 from 0xC20A78.
* `coop.social abil <id>` prints each ability's effect list (`fx kind:chance ... stun=<s>`): the NPCs with a charge
  (type 0x1F) of the creature fixture are of 065CB811, 065CBF12, 065CB8BD and the host's family.
* Pitfall: walking the HUD's ring map by hand from the console hung a guest twice (the owner pointer taken from
  [0x169B2C8] +0x240 was not the map's); the test asks the game's own lookup on the owner the HUD's update ran on.
* Pitfall: dropping CreatureAttackTarget on an airborne puppet left a charging NPC flying on towards it (82 m up, a
  sync-check `n apart` in lab 20261104-212957): the hit runs, only its damage / stun are not carried.
## Host-owned world state tests (2026-11-04, fix/w43-world-state)
<a id="testing-wsync"></a>

`coop.wsync dump [row]` prints the game's own values of the world state rows (docs/sync-architecture-plan.md#sync-wsync);
tools/tests/wsync_util.py parses them and `differences(host, guest)` lists every row a guest's game has other than
the host's. Tests: tribe_rel / tribe_goal / wsync_stages (coop_wsync_tribe.py rel|goal|stages, 1-5 min),
wsync_transitions (the class test on Tribe: the host's game over and reload, a rejoin, the guest's own changes;
8 min), cell_editor_budget (the host's Cell editor through the vote, 3 min). Pitfall: a rejoin loads the host's
current world, so relations, the goal, the stages and the food are the host's after a rejoin even without the rows.
## Whole-planet re-alignment tests (2026-11-04, fix/w43-realign)
<a id="testing-realign"></a>

* `coop.realign planet [kind]`: every village, hut, tool, food mat, nest and city of the game's noun list (the
  whole planet, not 250 m) with its position, `fl=1` for the player's own and a hut's / tool's health in 1/1000;
  `coop.realign`: the counters and the last compare per kind (here / host / lack / extra / state_off / removed /
  state_fixed); `coop.realign hp <kind> x y z <permille>`: the health of the nearest hut / tool (tests).
* `coop_realign_planet.py --fixture tribe|creature --case gameover|rejoin` (suite `realign_tribe`,
  `realign_tribe_rejoin`, `realign_creature_rejoin`): a transition, then the two games' planets compared whole
  (villages, huts with their health, food mats, nests, cities; tools are printed, not counted: BUG-0488).
  realign.villages + realign.buildings off failed (realign.buildings retired in 0.7.15, BUG-1138: FAIL run 20261104-205319:tribe_bounce_world) `realign_tribe` (the extra villages, huts, food mats
  stay; the host's damaged hut is not shown).
* `coop_tribe_epic_species.py` (`tribe_epic_species`, ~14 min): the live Creature -> Tribe change, then the co-op
  epic is no player's species (BUG-0563).
* Pitfall: the host's game-over caption in the tribe fixture comes ~20 s after the last member is out, later under
  load; while the host's own creature_attack event runs it may not come at all (BUG-0582). The bounce tests wait
  75 s for it and press its OK again when the game has not left the stage 10 s later.
## The detector's world state and whole-planet rows (2026-11-04, fix/w43-detector2)
<a id="testing-detector-state"></a>

The detector of [#testing-detector](#testing-detector) compared only objects within ~250 m of the guest. The 2026-11-04
player reports (BUG-0554..BUG-0579) were mostly world state it could not see. Now every sample also compares:

* `coop.wstate` (mods/coop/wstate.cpp, one command per game, read-only, all from the game; offsets in
  docs/re/tribe.md#tribe-detector-state and docs/re/creations.md#creations-cplayer-fields): the sky (time of day) and the
  day's length, cPlayer's consequence trait per stage (stages done) and the stage progress bar, the mode's shared resource
  (food / money), Cell food / spent DNA, Creature DNA and the species table (relation, impressed, killed per species), every
  tribe's food, members and relation to the player tribe, the tribe mission manager's current mission (the goal), every
  civilization's money, relation and cities, every NPC empire's relation and war / alliance flags, and the planet's whole
  lists of villages, huts, tools, totems, food mats, nests, cities, buildings and turrets with position and owner.
* `worlddiff.diff_state` / `diff_planet` (`pair_dump(..., state=True)`; the monitor's `SPORE_DETECTOR` samples use it,
  other callers of pair_dump do not), signatures and tolerances:

| signature | compared | tolerance | ticket |
|---|---|---|---|
| `All:state:time_of_day` | the planet context's orientation (what MSG_WORLD_TIME sends) | 20 deg | BUG-0579 |
| `All:state:day_length` | cTimeOfDay +0x24 | 2 % | BUG-0579 |
| `All:state:stage_done` | a stage done (trait != 0) on one game only | exact | BUG-0577 |
| `<stage>:state:goal_progress` | the stage progress bar (cPlayer +0x10F0 / +0x10F4) | 5 or 10 % | |
| `<stage>:state:money` / `food` | `coop.res`'s game value (Tribe: the player tribe row) | 20 or 5 % / 3 or 10 % | BUG-0572 (Tribe food) |
| `Cell:state:dna`, `dna_spent` | cCellSerializableData food, spent DNA | 3 or 10 %, 1 | BUG-0560 |
| `Creature:state:dna` | GetEvolutionPoints | 5 or 10 % | |
| `Creature:state:species_relation` / `_impressed` / `_killed` / `species_only` | the species table, common keys (a guest's 7C / 7D keys have no partner) | exact | BUG-0419 class |
| `Tribe:state:food`, `player_members` | the player tribe's bundles, members | 3 or 10 %, 1 | BUG-0572 |
| `Tribe:state:relation`, `members`, `tribe_food` | NPC tribes matched by centre (30 m): level by the manager's thresholds or 1.0 apart, members 1, food 5 or 20 % | | BUG-0565, BUG-0564 |
| `Tribe:state:goal` | the current mission's tribe (30 m) and state, or a goal on one game only | | BUG-0564 |
| `Civilization:state:relation`, `civ_money`, `cities`, `player_cities`, `civ_only` | civilizations by political id | 1.0, 50 or 20 %, exact | |
| `Space:state:relation`, `war_alliance`, `empire_only` | NPC empires by political id | 0.5, flags & 3 | |
| `<stage>:planet:<kind>` | the planet's whole list of a kind (village 25 m, city 25 m, others 8 m) | presence + position | BUG-0564 (village), BUG-0566 (tribe_hut), BUG-0574 (tools, totem) |
| `<stage>:planet_owner:<kind>` | matched objects: the player's on one game only, or one host owner that is two owners on the guest | | BUG-0565 (village) |

* No player position (an RTS game in the background): the state rows still count; the sample is no longer `nocentre`.
* `tools/detector_report.py` maps the new signatures in `KNOWN`; an `All` row's share is of all comparisons.
* `tools/tests/tools_selftest.py worldstate` (in `make test`) checks the rows on made-up dumps.
* First long runs on rel/0.7.7 = 0.7.6 code (labs 20261104-203017, 20261104-210208; out/detector of the report in the D0
  report): Tribe `state:tribe_food` 57 % (BUG-0580, new), `planet:tribe_tool` 41 % (BUG-0574), `state:relation` 34 %
  (-7 aggressive on the host, 0 neutral on the guest: BUG-0565), `state:goal` 28 % (BUG-0564), `planet:village` /
  `tribe_hut` 7 % (BUG-0564 / 0566), `All:state:time_of_day` 16 % (the host's sky stood still: BUG-0579); Creature
  `state:species_killed` / `species_relation` 1-2 %. The mission's +0x84 held pointer-like values: it is printed, not
  compared.
* First runtime check (lane 2, tribe fixture, quiet): both games equal (food 15 / 15, the NPC tribe 4 members, the same
  political ids, the sky 0.7 deg apart), 0 rows in 14 samples of `detect_tribe` (lab 20261104-201322). The tribe fixture
  has no stage done (it starts at Tribe) and no tribe-to-tribe mission (`goal tribe=-1`): those rows are not shown to fire
  on a real game yet.

## The long-session bot (2026-11-04, fix/w43-detector2)
<a id="testing-long-session"></a>

`tools/tests/coop_long_session.py --stage creature|tribe [--minutes 40] [--events death,editor,menu,restart,rejoin]`
(suite `detector`: `long_creature`, `long_tribe`, 40 min of play, about 55-65 min with the transitions, lab timeout
80 min; `long_<stage>_short`: 6 min of play, about 12 min). The play is the stage's play bot (play_creature.Player threads,
play_tribe.Game) in segments; between them one transition of the guest: `death` (Creature: `coop.team die`; Tribe: the
guest's chief leaves the tribe through `coop.tribe drop_chief 1`, an approximation: no real Tribe death of a player),
`editor` (the host's evolution vote, the guest's "I'm ready", the red X on the host and, in Creature, on the guest's own
editor too), `menu` (the guest's pause menu, Exit to Main Menu, Don't Save x2), `restart` (the guest leaves the session,
its game is SIGKILLed, started again and joins: a player closing the game; a crash without the leave made the host's
puppet rule fire, lab 20261104-210208), `rejoin` (`coop.leave` and join). 20 s after each one it prints a detector sample with
`"after": "<event>"` (DETECTOR-SAMPLE / DETECTOR lines like the monitor's); with `SPORE_DETECTOR=<s>` the monitor samples
during the play as well. It fails only on faults, crashes, freezes and a guest that is not back in the host's world
within 4 min of a transition (the session cannot go on); the divergences are rows for `tools/detector_report.py`.

* After every play segment an editor the play opened is left with the red X on both games (the creature bots' own
  evolution vote ends in the host's editor when its time is up: lab 20261104-210208, the rejoin then waited on it).
* Pitfalls met: in Creature the vote opens the guest's editor too (lab 20261104-203017: the guest stayed in its editor
  after the host's red X); a 40 min session exceeds the lab's default 30 min timeout (`timeout=4800` in suite.py).
* Timings (lab 20261104-203017, lane 2/3): death back in 5-8 s, editor 13-170 s (Tribe: the host's editor opened
  61 s after the vote once), menu 16-21 s, restart 17 s, rejoin 14 s.

## content_lookalike: a guest without two packs sees the host's creature (2026-11-04, fix/w43-content)
<a id="testing-content-lookalike"></a>

* `tools/lab.py run content_lookalike --lane 9 --skip 1,2,3,4,5,6,7,8` with `SPORE_FREE_LANE=10` (~2 min): host and
  Bob on the run's lane, Carol on the free lane with `bp1content/BoosterPack_01.package` and
  `Data/Spore_Pack_03.package` renamed `*.bug0559-off` for the test (put back in `finally`, and at the start of the
  next run if one died). The host's Tiger Horse gets Creepy & Cute parts, a Spore_Pack_03 foot, the base game's
  cell stripes paint and a pack detail paint. Checks on Carol's game: `coop.creations partlist` (roles of the
  model's parts, the species data's parts she lacks), `paints`, `parts`, 0 faults. FAIL with
  content.species_data off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-231837:content_lookalike) or `content.lookalike` (docs/re/creations.md#creations-lookalike).
* Looking at it: `CONTENT_HOLD=<s>` keeps the games after the checks (raise the suite's minutes for a long hold);
  `python3 tools/sporectl.py -i <inst> shot <path>` (a path inside the worktree: the game cannot write to /tmp),
  `coop.cam <x> <y>` gives the screen ray, `coop.abilities goto <x> <y> <z>` puts a game's creature there.
  `CONTENT_SWAPS=<old>=<new>,...` puts any parts into the host's model instead (the control run with base parts).
* Pitfall: the host's family members look like the host's creature: find a puppet by moving it (`goto`) between
  two screenshots. ? Seen once (not analysed): the partner names sat over a creature 10-15 m behind the creatures
  that moved with `goto`.
* Pitfall: `lab.py reload` of a guest that is in a session drops the packages co-op registered for it (the
  received creations: `partlist` answers `none` afterwards); inspect before a reload.
## Tests that waited for the wrong thing: the controller's bake, the cold join pause, meals, food on screen (2026-11-04, fix/w43-tests)
<a id="testing-harness-g1"></a>

G1 of 0.7.7 (BUG-0430 class: tests and harness that hide failures). Each change names the run where the old test was
wrong and the run where the new one is right; no threshold was loosened.

* **tribe_guest_tribes** (BUG-0587): (1) since W2 (realign.villages) its twin run `SPORE_FIX_OFF=tribe.guest_tribes`
  passed step 1 although the guest's controller formed three tribes: W2 removed them within 4 s (wrong run lab
  20261104-231126). realign.villages is now off until step 3 (right run 20261104-231338: step 1 and 3 FAIL as
  BUG-0483's FAIL). (2) Its step 2 ("tribes 2 -> 2", 12 of 13 runs of fix/w43-world-state, lab 20261104-212104 ..
  -214344, and fix/w43-realign 20261104-214542): the controller (0xCC6440) forms nothing while the next species'
  model is not baked (it asks for the bake and returns), without a spawn marker (noun 0x36BE27E, +0x108 ==
  0x57F09E5E; 4 on the fixture) or when the tribe nouns reach its property list. `coop.tribe form` now ends with
  `(next species <p> baked|not baked yet) (tribe nouns N, tribe spawn markers M)` and `(blocked: tribe.guest_tribes)`;
  the test calls it again while it only baked (at most 40 s). Which condition stopped it on lanes 4/5 is not
  confirmed (lane 2 always `baked`, 2 nouns, 4 markers). Disproved: the cold join's pause bit does not stop the
  forming (held by hand, lab 20261104-225835: `tribes 2 -> 3`).
* **play_tribe** (BUG-0586): "guest: the minimap takes the view where it points" failed when the calibration ran
  inside the guest's cold join pause (BUG-0444; `busy=1` at the failure in lab 20261104-220200 and fix/w43-realign
  20261104-213145): its minimap clicks did not move the view. The test waits for both games' clock to run
  (coop_sync.wait_running) first. Holding only the pause bit does not stop the view, so the bit is a marker of the
  loading game, not the cause.
* **cell_coop** (BUG-0356): its warm-rerun failures were the revive / respawn counters of the previous run (fixed by
  BUG-0396, ba7bb495, 40 of 40 runs ok since 2026-11-03); the cold one (lab fix/w31-civ-gate 20261101-100204,
  "revives 1, hp 6") was a meal right after the revive (own_eats 1 -> 2; AvatarEat adds the food's hpValue up to 6).
  The revive check allows hp 6 only when the guest ate since the knockout (`meals since the knockout` in the line).
* **cell_new_game** (BUG-0293): a probe try that found no meat on screen at once was spent after 60 frames ("none on
  screen" in 4 of 10 runs of 2026-10-30). A try now waits up to 20 s for food of its kind on the screen; a try with
  none in that time still counts as not eaten, and the 3-of-6 rule is unchanged. The first run after it still
  failed (lab 20261104-232622: the host found no meat in 20 s in 4 tries; the guest swam 6 times into one meat its
  game never ate, BUG-0589): the probe's failures are not only an empty screen.
* **The proxies gate** (BUG-0503, BUG-0440; play_tribe, long_tribe, chaos_tribe): the gate was right. A guest at 3-5
  fps under lab load placed a walking animal's proxy with walk_place's catch-up capped at 0.1 s frames and fell
  behind the host's animal (placed position 0.1 -> 7.3 m in 6 s, coop.npctrack on both games). Fixed in the mod
  (`npc.proxy_slow_frames`, max_dt 0.4 as the Tribe mirrors). `coop_npc_walk_slow.py` (suite `npc_walk_slow`, tribe
  fixture, ~1.5 min): the guest at 4 fps (`frame.limit 250`), the host's game walks 4 animals at 4-5 m/s for 40 s;
  per walker >= 40 walked rows, never 3 m off for 2 s (the monitor's rule), placed p90 <= 1 m. FAIL with the fix off
  (20261104-232034: placed p90 1.42-2.41 m), PASS (20261104-232210 x2: 0.00 m).
* Pitfall: at 4 fps the off rule alone (3 m for 2 s) passed the twin run (1.5 s at most): the placed-position check
  is what catches the fall-behind; look at the FAIL run's rows, not only its verdict.


## The live Tribe -> Civ change and pause reasons (2026-11-04, fix/w43-transitions)
<a id="testing-tribe-civ"></a>

* `tribe_civ` (coop_tribe_civ.py, tribe fixture, ~3.5 min): the first lab test of the live Tribe -> Civ change (the
  campaign jumps to the civ_npc fixture instead). `coop.tribe advance` fills the goal bar (cPlayer +0x10F0 = +0x10F4)
  and posts the stage's goal message 0x5CC2589: the HUD's advance button (window 0x6454B47, `coop.ui where
  6454B47`) appears; from there everything is the players' way: the button, the stage card's check (1415, 1055),
  the captions' check (1410, 1048) while `busy` shows cinematic + paused, the guest's "I'm ready", the City Hall
  and vehicle editors (3 parts dragged from the palette's first row, done, the name panel's dice (614, 826), done
  twice). BUG-0576 (SPORE_FIX_OFF=core.editor_own_pause: the editors 60 s after the votes) and BUG-0585
  (tribe.food_fx_mat off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-224915:tribe_civ): the host freezes when the guest adds food in the vehicle editor).
  Runs: FAIL 20261104-224338 / 20261104-224915, PASS 20261104-224318 / 20261104-224930.
* A frozen game shows as a console timeout: the test prints a FAIL line and RESULT: FAIL for it.
* `coop.pauses` lists the pause reasons the game counts now (docs/re/tribe.md#tribe-game-time-pauses): a guest that
  just loaded a Tribe world shows `04BF38A7=1` for 7-9 s on GOG 2024 (the stage entry waiting for its bakes,
  BUG-0313); the end-of-Tribe stage card `04BF38A4`, an editor coming `04BF38A6`.
* A hot reload (`lab.py reload`) of a lane whose games are in a session left the host `offline` (seen once on lane 4):
  start the games again for tests that need the session.

## The game's audio commands in tests (2026-11-05, fix/w44-tribe-guest)
<a id="testing-audio"></a>

The lab games run muted, but the game still submits every sound to its audio system. `coop.audio mark` empties the
list; `coop.audio list [n]` prints the commands since (play 0x3475365, stop 0x347536B, ...; the listener's moves are only
counted) with the sound id, the track, the first parameters and `from=` the first four return addresses on the stack,
then `playing track= sound= since=` (played and not stopped). tribe_theme_music counts the plays whose second return
address is TribeTheme_Play's (0xBC2414). docs/re/tribe.md#tribe-guest-a1 lists the sound ids seen in Tribe.

## Detector reads that were no desync (2026-11-05, fix/w44-world-state2)
<a id="testing-detector-reads"></a>

* `SPORE_DETECTOR_DIAG="<cmd>;<cmd>"`: with any `:state:` or `:planet_owner:` finding the monitor prints both
  games' answers to these console commands as `DETECTOR-DIAG <side> <cmd>: <line>` (e.g.
  `coop.wsync;coop.wsync dump tribe_rel;coop.wsync want tribe_rel`); not counted by detector_report.py.
* A total a guest has not synced yet prints `money=100000(unsynced)`: read as its number (BUG-0595).
* Skipped as `apart` (not counted as findings): a game that lists no object while the other lists its world (it
  loads: a rejoin, BUG-0596), and the host's game in the end of Tribe (`st phase stage_end=1`: from the City Hall
  editor on it takes its village and animals out of the world for Civ, BUG-0588 / BUG-0594;
  `SPORE_DETECTOR_STAGE_END=1` compares anyway).
* Creature: a guest's species table is read twice, 1.5 s apart (`SPORE_DETECTOR_BRACKET=0`: once); a record in one
  game only must be so in both reads (the host's table reaches a guest within ~1 s, BUG-0596).
* The Tribe state rows name both games' political ids (`pol <host> / <guest>`).
## Tests that failed for the bot, not the game: NPC picks, the order pace (2026-11-05, fix/w44-tests)
<a id="testing-harness-g2"></a>

G2 of 0.7.8 (BUG-0430 class). For each: which kind of fault it was and the evidence; no check was loosened.

* **A test that takes "the first NPC of `coop.npc list`" takes whatever the mod numbered first.** Cold games list the
  same animals (#17-#21), warm games go on numbering (#40-#63) and which NPC comes first depends on the test before.
  team (BUG-0437) hunted #40 of the host's own species after puppet_fight (lab 20261101-171437): the joint hunt made
  the host bite its own family and the family bit back (the posse_damage gate). A test that needs a wild animal
  filters the host's species and the `family` mark (coop_team.py, coop_creature_air.py). Not checked yet for this:
  other tests that take the first listed NPC (e.g. coop_npc_run_hp.py, coop_team_real_damage.py).
* **creature_air** (BUG-0601): an animal that bites the guest on the ground often does not stay in reach once the
  guest is in the air (the game allows no melee at an airborne target 1 m or more away): it stood 12-14 m off or
  walked 30-120 m away in every species of the creature fixture, and the precondition "the NPC struck at the airborne
  guest" failed (warm after nest_heal in every run kept: rel/0.7.8 20261105-121717, fix/w44-guest-player2
  20261105-113638, -114336, -121010, here 20261105-124455, -124913; also cold here with another NPC first,
  20261105-130042). The guest is put beside its NPC every 5 s of a round when it is 3-15 m off,
  and an NPC farther off or without a strike in 3 rounds gives way to the next (up to 8). The twin
  creature.air_immune off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-212457:creature_air) still fails (3 bites in the air, lab 20261105-131430). nest_heal leaves nothing
  behind that the warm reset keeps: it only changes the numbering.
* **play_tribe "gave orders through real clicks"** (BUG-0397): the bot's own rate, not the game (12 of 37 kept runs had
  8-9 orders for one player in 10 min; the host's bot too, 0-9 in 5 runs). The random mix of camera moves, partner
  clicks, waits and gifts, heals with no food mat on screen and gathers with no tree in the open (that one was not
  even counted) left too few orders. Each bot now keeps a pace of one order per 30 s of play (`ORDER_EVERY`): behind
  it, it plays an order kind (the plan's, else a gather; a hunt when the last try found nothing). The floor (10) and
  the checks on the orders (acted on, lost, rejected) are unchanged; the summary line says how many steps the pace
  chose (`kinds chosen by the order pace`).
* **play_tribe "the members act on the orders"** (BUG-0505 class): the one failure of 0.7.8 (fix/w44-tribe-guest
  20261105-115848, 13 ok / 11 idle) was the game: members standing in the gather node with their walk stopped short,
  new orders not taking them out (BUG-0531, still open). This check measures the game; it stays.
* **cell_new_game's meat probe** (BUG-0589): meat is kill loot. A run where neither player found meat on its screen in
  any of 12 tries of 20 s (lab 20261105-132739 #2) measured the pool, not eating: the probe now bites the nearest
  creature on its screen (the game's bite, `coop.pool kill <key>`) when no meat floated by in half of its wait, then
  waits for the meat. Near food (under 8 m) is swum to from where the cell is, mouth first: the teleport of
  `swimto <key> tp` puts the cell beside the food without turning it (a guest sat 0.33 m from a meat's centre and did
  not eat it, 20261105-132739 #1). A try that ate nothing logs what the cell is in the eater's game (`coop.pool cell`:
  layer, level, size) and the avatar's size, hp and place.
* **tribe_guest_tribes** (BUG-0587): closed. No failure since G1's controller retry (0.7.7): 8 runs, 3 of them here on
  a loaded lane (lab 20261105-134354).
* **long_session transitions** (BUG-0430, long_creature_short rel/0.7.8 20261105-123757): a console call into a guest
  that loads the shared world can time out (a 52 s load); restart, rejoin, menu and wait_together take a timeout as
  "not yet" (`busy_ok`) and wait on until their deadline. A guest that never comes back still fails.
* The lab orders the tests of one call by their suite minutes (longest first, `lab.py` parallel sort; equal minutes
  keep the given order): with 6 min creature_air ran before nest_heal in `nest_heal,creature_air`. Separate lab calls
  start the games cold, so a warm pair must be one call with the first test not shorter than the second.
* **The proxies gate** (BUG-0440 / BUG-0445; chaos_tribe, play_tribe): its trace line `proxy N ... m off the host's
  NPC` now ends with the error when it went off, how far the proxy moved since and the host NPC's largest step between
  two audits (0.25 s) in the last 3 s. A host snap shows as a large step (several m) just before; the lines of G2
  (lab 20261105-135000 play_tribe#2) had none (0.6-1.5 m per 0.25 s at 2.5-5.5 m/s): proxies falling behind a moving
  host NPC, a real desync. The gate and its window stay.

## The guest's copy against the host's body at the same moment (2026-11-06, fix/w45-remote-bodies)
<a id="testing-body-trail"></a>

* `coop.bodyrec start|stop|count|dump [from] [n]` (mods/coop/coop.cpp, tests only, reads the game): every frame,
  every synchronized body of `coop.sync` (p players, n NPCs, t Tribe members, v Civ vehicles, s ships, c cells) as
  drawn (read at the start of the mod's frame, before messages and driving) with the absolute time
  (`H->time_seconds()` = QueryPerformanceCounter: one clock for every game on one PC, so the host's and a guest's
  rows line up without a clock offset). Ring of 400 000 rows.
* `tools/tests/body_trail.py`: `analyse(host_rows, guest_rows)` interpolates the host's body at every guest row's time
  and compares at the guest's distance from the planet's centre (the height is V1's rule, not measured here). Per
  kind over the samples where the host's body moves (> 0.5 m/s): distance p50 / p90 / max, lag (distance over the
  host's speed, s), the longest stretch over 2 m.
* `tools/tests/coop_body_trail.py --stage creature|tribe|civ` (suite `body_trail_creature`, `_tribe`, `_civ`,
  `_player`, `_tribe_player`, `_civ_loss`): the host walks NPCs / orders members / drives vehicles for 60 s and the
  test checks the p90 distance and the longest stretch (BUG-0425; `SPORE_FIX_OFF=drive.lead` fails Creature and Tribe).
* Measuring against the host's state that the guest received (npctrack's `tgt`, coop_sync's lag window) hides any
  lag of the target itself: a copy that follows a late target passes those checks.

## The detector's trail rows and the body_trail additions (2026-11-06, fix/w45-remote-bodies-2)
<a id="testing-detector-trail"></a>

* BUG-0609: with `SPORE_DETECTOR=<s>` the monitor also starts `coop.bodyrec on` (records without clearing a test's own
  rows) on the host and every guest and, every period, reads the rows since the last one (`coop.bodyrec since <t> [n]
  [step]`: one frame per 50 ms) and runs `body_trail.detect_findings`: a `<stage>:trail:<kind>` row (npc, member,
  vehicle, player, ship) when the guest's copies of a kind are late (lag p50 > 0.14 s) and off (dist p90 > 0.5 m) at
  the same moment, or one copy stayed over 2 m off for 1.5 s. `SPORE_DETECTOR_TRAIL=0`: off. Measured per 10 s: without
  drive.lead lag p50 0.15-0.23 s in every window, with it 0.013-0.132 s (labs 20261106-041119 / -041542 / -042100); the p90 lag
  is spread by the detector's own census dumps (both games hitch), so the median is used.
* `body_trail.steps(rows)`: one-frame steps over 5 m of a member in one game's own rows; body_trail_tribe fails on any
  (BUG-0610: the arrival's chief placing teleported a walking chief; it was in 11 of M1's 13 tribe tracks).
* `coop_body_trail.py --hits` (suite `body_trail_hits`, BUG-0409): the host hits a walking NPC every 5 s (every other
  one with a push of 3), the 3 s after each hit are judged on both games' bodyrec rows (max 3 m, over 2 m at most
  0.5 s); the npctrack rows of both games (with the locomotion mode `lm` = +0x2B0 and grounded `gr` columns) go to
  out/laneN/track/body_trail_hits_npctrack_*.json.
* `coop.track` rows end with the creature's +0xF90 (drawn flag) and +0xEAC (LOD) (BUG-0434).
* `coop_net_nan.py` (suite `net_nan`, BUG-0614): a scripted guest (fakepeer protocol) sends NaN / Inf states; its
  puppet must stay finite in both games' bodyrec rows.
* `coop_mound_view.py` (suite `puppet_mound_view`, BUG-0434): the host on the fixture's nest mound, the guest 10 m away
  turning its camera with right-drags for 60 s (~200 entries of the puppet into its view); fails on any frame on the
  screen that draws the puppet on the plain terrain (hd < 0.1 m while ht > 0.5 m).
* `coop_puppet_walk.py` now records both games' `coop.bodyrec` too: the puppet against the walker's own creature at
  the same moment (`body_trail.analyse` on `p` keys) and `body_trail.stop_slides` (how far past the walker's stop the
  puppet went). Suite `puppet_stops` (BUG-0408): `--dir both --guest-fps 30 --goto=-195,-465,-45 --stop-walk` over
  SPORE_NET=player (its `stops` check: slid on over 0.15 m after at most 10 % of the stops).
* The partner's puppet has no lead (M1, on purpose): its copy is 0.16-0.17 s (lag p50) behind the walker on a clean
  lab, p90 0.8-0.9 m at walking speed (puppet_stops bodyrec lines, lab 20261106-053105).
## NPCs while the host's game stands still, a guest's leave and rejoin (2026-11-06, fix/w45-one-game-objects)
<a id="testing-npc-gaps"></a>

* `coop_npc_frozen.py --case death` (`npc_frozen_death`, creature fixture, ~1 min warm): the guest goes to a nest
  150-260 m from the host (`coop.census all 3000`, noun 0x52AA6122, then `coop.npc gopos`: a point in the sea brings
  the sea monster, which killed the guest and respawned it next to the host in a first try), the host dies and keeps
  its death caption open (`frozen_s` of `coop.npc` > 2 s, ~8 s after the hit), the guest comes back next to the host:
  within 8 s every living host NPC within 50 m of the guest must be a proxy in its game (census of both).
  npc.frozen_send off failed (retired in 0.7.15, BUG-1138: FAIL run 20261106-014526:join_during_host_editor) (out/lab/20261106-014526).
* `coop_npc_frozen.py --case caption` (`npc_frozen_caption`): `coop.dna add 3000`, the brain upgrade caption up for
  14 s, the guest keeps the host's NPCs near it. A regression check (it passes without the fix: the loss of BUG-0413's
  transition_net run did not happen on the fixture).
* `join_during_host_editor` now checks the guest's planet while the host edits: its own creatures (census `local`,
  alive, AI on) within 70 m, at least 60 % of the proxies it showed before its leave; npc.leave_locals off failed (retired in 0.7.15, BUG-1138: FAIL run 20261106-014526:join_during_host_editor)
  fails (1 of 11, out/lab/20261106-015905). Their movement is printed, not checked (they idle at their nests).

## World objects at the host's places: coop_world_host.py (2026-11-06, fix/w45-world-objects)
<a id="testing-host-places"></a>

`tools/tests/coop_world_host.py --case <c>` (suites `host_fruit`, `host_bundle`, `host_bundle_civ`, `host_cultural`,
`host_space_ornament`) asserts the game's own object lists on both machines (positions within 1-1.5 m, or the same
count in a heap) for the kinds of mods/coop/worldobj.cpp that move or make the host's objects in a guest's game
(docs/re/creature.md#creature-host-places).

* `fruit` (creature, ~65 s): a guest's copy eaten locally only (`coop.wobj eat <p> local`, as the flora's recycling)
  and a guest's fruit moved 8.5 m (`coop.wobj move`); then every tree near the players must have the same fruit mask
  on both games (the made fruit took none). wobj.fruit_place off failed (retired in 0.7.15, BUG-1138: FAIL run 20261106-041115:host_fruit).
* `bundle` (tribe, ~50 s): `coop.wobj bundle ground x y z amount`, `bundle carry <member> amount` (the farthest member
  within 60 m: a near one put the food on the mat within a second), `bundle take <bundle>`. The carried bundle is
  tracked by its pointer (it moves with the member at ~7 m/s; the guest's copy is up to 3.5 m behind).
* `bundle_civ` (civ_npc): the host captures an NPC city (`coop.civ capture`), then the ground bundles of the whole
  planet are compared.
* `cultural` (civ_npc, ~2 min): the targets matched after a fresh load; the guest leaves and joins again after 60 s
  (they were 3-8 m apart after the rejoin without the fix).
* `ornament` (space, ~2.5 min): both land on the home planet (`coop.space land`), compare, `coop.space takeoff`, three
  times: the set of decorated cities differs per load in most landings. Only the 56 nearest the guest's ship are
  compared when the host has more (one snapshot).
## Placement and scale tests of fix/w45-placement (2026-11-06)
<a id="testing-placement-w45"></a>

* `civ_city_layout` (coop_civ_city_layout.py, civ_npc, ~2 min): the host founds 3 cities, captures one, moves one
  building off the guest's slot (`coop.civ bmove`, the state campaign_space showed), builds more; compares the game's
  building lists (`coop.civ blist <i>`) and the guest's buildings_fixed. civ.city_layout off failed (retired in 0.7.15, BUG-1138: FAIL run 20261106-065338:civ_city_burst) (BUG-0602).
* `civ_vehicle_scale` / `node_scale` (~1 min each): one game's object gets the scale 10 the game gives it
  (`coop.civ vscale`, `coop.fields scale`), the other game's copy is read back. civ.vehicle_scale off failed (retired in 0.7.15, BUG-1138: FAIL run 20261106-061822:civ_vehicle_scale) /
  wobj.node_scale fail (BUG-0549, BUG-0485).
* `civ_city_ground` (~2 min) and `tribe_civ_ground` (coop_tribe_civ.py --ground, ~4 min): `coop.ground` on a 10 m grid
  round every city on both games (the BUG-0332 class in Civ; 0.00 m in every run so far).
* `tribe_member_place` (quiet tribe fixture) and `coop_tribe_member_place.py --attach` (SPORE_LANE=N, started ~75 s
  after a play_tribe of that lane): every 5 s the detector's compare of citizens, and for a lone host citizen the mod's
  nearest member, the guest's mirror, the object's pointer, vtable, age and dead flag (BUG-0620). The extra console
  load may matter: play_tribe failed once on the NPC proxies monitor rule (BUG-0503) with the watcher attached.
* `tribe_dead_member` / `tribe_dead_tribe` (coop_tribe_dead_member.py [--all]): an NPC member, or every member of an
  NPC tribe, killed on the host; the citizens at that place on both games (no host-only body: lab 20261106-072628,
  20261106-072755).
## The two games' ground: maps, stamps, a host reload (2026-11-06, fix/w45-village-ground)
<a id="testing-ground-maps"></a>

BUG-0332 (docs/re/tribe.md#tribe-terrain-stamps).
* `tribe_village_cadian` (coop_tribe_village_ground.py `--fixture=creature_cadian --map --terrain`, ~8 min): the
  players' way from the campaign planet's Creature to Tribe, then `coop.ground` on both games at 1499 points within
  45 degrees of the village (`--map`, also before the change) and on rings to 100 m round every village and tribe
  spawn marker (`coop.tribe markers`); `--terrain` compares the two games' stamp lists (`coop.terrain list`) and the
  ground at each stamp. PASS: everything within 0.3 m. Other flags (RE): `--watch` (the host's terrain 0-14 s into
  Tribe), `--host-reload` (the host loads its own save and is measured again), `--reapply`, `--dirty`, `--regen`,
  `--npc-at=x,y,z;...` (`coop.tribe npc_tribe_at`: SpawnNpcTribe at a point). The test waits for the host's
  tribe.host_reload load (`host_reloads=` in `coop.terrain`) before it measures.
* The `creature` fixture's planet shows the difference at most 0.2 m; the campaign's planet (creature_cadian) shows
  it in every run (0.6-14 m) but at other places: the tribe spawn markers are placed at random.
* `tribe_form_ground` (coop_tribe_form_ground.py, tribe fixture, ~1 min): the host's controller forms a village
  (`coop.res add food 250` first: tribe.form_pace holds it otherwise), the ground round it on both games.
* campaign_ct: `CAMPAIGN_GROUND=1` now probes every member, every village, the spawn markers, the six axis points and
  the Creature probe points again in Tribe (one line per stage, or when a guest differs by more than 0.5 m);
  `CAMPAIGN_FORM=1` makes the host form two villages right after the tribe setup.

## The last 0.7.9 tickets: attack reach, nest mound, bundle groups (2026-11-06, fix/w45-last)
<a id="testing-w45-last"></a>

* `coop.abilities reach` (debug.cpp): the avatar's combat target (+0xE7C) and its gap (`Ability_TargetGap`), every
  ability's type, row, reach and status (`AbilityBar_Status`), and the HUD bar's slots per row (the keys 1..5 use the
  stance's row). play_creature's bot (BUG-0618) clicks the target once and presses a key of the combat row: out of reach
  once (the game walks the creature there and uses it), in reach when the status is 0. `--old-attack`: the old loop (a
  key 0.2-0.5 s after every click). The log ends with each player's key presses by the game's reach
  (`press_in_reach`, `press_out_of_reach`, `retarget_*`, `wait_recharge`). The fixture creature has one combat key (1).
* `coop_npc_nest_backoff.py` (suites npc_nest_backoff, npc_nest_backoff_near; ~1.5 min warm): the host's player 120 m
  from the fixture's nest (-126 -488 -65), the guest at it, its camera turned (right-drags) onto the nest animal that is
  deepest in the host's surface; 10 s, the guest's roar, 14 s; `coop.ground x y z` gives each game's height over its
  surface (with the mound). Only samples on the guest's screen count (a game draws off-screen creatures on the plain
  terrain). BUG-0562.
* worlddiff (BUG-0617): food bundles are compared in three groups by the census's `own=` (ground, carried, held):
  `game_bundle` (on the ground, 3 m), `game_bundle_carried` (worlddiff.TOL_CARRIED 6 m: carried food moves with its
  member), `game_bundle_held` (another container, a food mat's). The census's `owner=` of a carried bundle is the
  carrier's player (tribe::owner_of; -1 for an NPC tribe's member). Selftest in tools_selftest.py.
* `coop.tribe who <citizen pointer>` (BUG-0620): its tribe (+0x1014), whether that tribe and any tribe list it, the
  mod's owner and id, age, dead flag, species, and the ai line; `coop_tribe_member_place.py --attach` prints it for
  every lone host citizen. `coop.tribe ai` ends with the order target's object (listed, noun, alive, place, distance);
  play_tribe prints every order nobody moved on with the host's ai lines (BUG-0531).
* New suites of fix/w45-last: `tribe_dead_player` (coop_tribe_dead_member.py --player, ~1.5 min warm: a host member
  killed with `coop.tribe pincer`, its body out of the member list needs a guest citizen within 3 m; BUG-0620),
  `host_bundle_carry` (coop_world_host.py --case bundle_carry, ~1.5 min: the carrier must walk (`coop.tribe order <id>
  4`), standing carriers bind both ways; BUG-0617), `tribe_gather_block` (a probe, BUG-0531: no stall seen),
  `npc_nest_backoff` / `npc_nest_backoff_near` (BUG-0562). play_creature's bot: the pack hunts together (no own hunt
  while the partner leads one).

## The shared headless Xwayland saturates under a full lab load (2026-11-06, fix/w46-tribe-fps)
<a id="testing-xwayland-saturation"></a>

Every lane's games draw through the one Xwayland of the headless shell (`:2`). With 10-14 games running (a 4-lane
final check with 4-game campaign tests, plus other lanes) that Xwayland used 97.7 % of a core (one thread) and the
games of the heaviest stage starved: in Tribe both games of a lane fell to 2-9 fps with 130-200 hitches of 300-600 ms
per minute while each game used only 5-7 % CPU (waiting, not computing). Cell and Creature games of the same run kept
25-66 fps. A 40-min test then fails with "the console stopped answering" or "FROZE" without a crash (BUG-0663).
Evidence: v0.7.8 and 0.7.9 run side by side (`long_tribe_short`, lab 20261106-235016 in rel/0.7.8 and
fix/w46-tribe-fps) collapsed identically at the same moment. Before reading such a failure as a regression: check
the Xwayland's CPU (`pgrep -x Xwayland`, its `/proc/<pid>/stat` ticks over 10 s; ~1000 ticks = one full core) and
run the A/B at equal load, or rerun on a quiet machine (1-2 lanes).
* The lab does this itself since 2026-11-08 (fix/w46-k8-open, BUG-0663): every test samples the headless Xwayland
  (the one whose auth file is under `sporecoop-headless`) every 10 s; `results.json` keeps `xwayland: {avg, peak}`
  (share of one core) per test, and a FAILED test whose busiest 10 s reached 90 % gets a `LOAD lab: ...` line and
  `(load)` in the summary. Still a failure: rerun it on a quiet machine before reading it as the mod's.
  `SPORE_LAB_XWAYLAND=0`: no sampling.

## A guest that joins while a member's body lies: tribe_dead_rejoin (2026-11-07, fix/w46-tribe-missing)
<a id="testing-tribe-dead-rejoin"></a>

`coop_tribe_dead_member.py --rejoin` (suite `tribe_dead_rejoin`, ~2 min cold, ~1.5 min warm): the guest leaves and
joins again; once it has left its world (the host saved for it) the host kills one of its own members
(`coop.tribe pincer ... 1000`), so the guest loads a world where that member is a body out of its tribe's list on the
host. For 24 s the host's `coop.tribe` bodies_sent tells whether the body is still sent, and the host's sync-check is
asked (`coop.diag sync now`) at each such sample. PASS: no MISMATCH. It is the short repro of long_tribe's "t: 1
missing on the guest" after its restart and rejoin events (45 min -> 2 min). With tribe.sync_bodies off failed (retired in 0.7.15, BUG-1138: FAIL run 20261107-013812:tribe_dead_rejoin#1)
it fails 5-6 checks of 6 (BUG-0664, docs/re/tribe.md#tribe-sync-bodies).

## A body's mirror torn down with an active eat node: tribe_body_teardown (2026-11-07, fix/w46-tribe-fault)
<a id="testing-tribe-body-teardown"></a>

`coop_tribe_dead_member.py --eat` (suite `tribe_body_teardown`, ~1.5 min cold): on the guest `coop.tribe localbt <id> 1`
lets one mirror's behaviour tree run (as while the host is away), `coop.tribe eat <id>` orders its Eat at its tribe's
food mat in the guest's game (node 0x0461300F within ~1 s, read by `coop.tribe ai`), then `localbt <id> 0`; the host
kills that member of its own tribe (`coop.tribe pincer`), and the test waits until the guest's mirror of the body is
gone (~33 s: the host's game keeps the body, tribe.member_body) and checks the guest still runs frames 5 s later and
caught no fault. It is the short repro of long_tribe's guest fault at 0xAC9C7D and its "FROZE" (BUG-0667,
docs/re/tribe.md#tribe-body-teardown). tribe.body_teardown off failed (retired in 0.7.15, BUG-1138: FAIL run 20261107-031255:tribe_body_teardown): the fault (FAIL); with
tribe.body_teardown + kit.frameunwind off failed (tribe.body_teardown retired in 0.7.15, BUG-1138: FAIL run 20261107-031255:tribe_body_teardown) (or a SporeKit before it) also "FROZE": SporeKit's frame flag stayed
set after the game's handler unwound the frame, so frames stopped while the game went on.
* Pitfall: after a caught fault in a frame, a game's `frame` count standing still is not proof the game hangs: look at
  the watchdog's main-thread stack (App::Canvas::Tick pumping messages = the game runs) and for SporeKit's "the frame
  N was cut off by a fault" line.
## The Cell reports of 2026-11-06: kills and meals once, the level-change wipe, tokens (2026-11-06, fix/w46-cell-p0)
<a id="testing-w46-cell"></a>

* `coop_cell_once.py --case kill` (suite cell_kill_once, ~1.5 min cold): the guest bites a creature to death next to
  the host with the game's Bite and bites on for 1.5 s; the host's game must break each one once (`npc_deaths`).
  `cell.kill_once` off failed (retired in 0.8.15; 3-4 breaks per kill). BUG-0632.
* `--case eat` (suite cell_eat_once, `SPORE_NET="delay=150"`): the guest eats a plant / meat cell (`coop.pool
  food_near`, `eat`) and repeats the eat every 40 ms for 1.5 s; it must find nothing to eat again.
  `SPORE_FIX_OFF=cell.eat_once` fails (1-3 eaten again per meal). BUG-0636. Without the delay the window is too
  short to show it.
* `coop_cell_levelup_view.py` (suite cell_levelup_view, ~2 min): the guest 30 m from the host, the food +-150 (one
  level is no wipe: RemoveCellsOfOldScale runs only when the world scale tier changes); each game's screen before
  and the cells of it still alive 5 s after (`coop.pool alive`). `cell.levelup_keep` off failed (retired in 0.8.15; the guest
  loses 100% of its screen). A level-up replaces ~90% of the screen in both games anyway (the game's own). BUG-0635.
* `coop_cell_push.py` (suite cell_push): each player swims into a creature of its size (`coop.pool gap near`,
  `gap <key>`): the guest is pushed as the host. BUG-0634.
* `coop_cell_own_level10.py` (suite cell_own_level10, ~3 min): the host's food to 924 (level 10), `coop.creations
  choose cell BAF1AD40` and back, `coop.pool species` (creature models with their levels). The game populates NPCs of
  the player's own cell (6-8 at level 10): the test checks no NPC of the previous own cell is left. BUG-0637.
* `coop_cell_once.py --case token` (suite cell_token_probe, extended) and `--case drop` (no suite: the fixture's
  kills drop no part token, so it always fails on its setup): BUG-0633.
## The address space census: what fills the game's 2 GB (2026-11-06, fix/w46-addr-space)
<a id="testing-mem-census"></a>

BUG-0631 / BUG-0621. The per-minute `perf:` line says how much address space is free; the census says **what** took it.
* `coop.memcensus [depth] [grain] [top]` (any thread, read-only): a VirtualQuery walk grouped by allocation
  (AllocationBase): `census free_mb= block_mb= regions= allocs= tracked=`, then `cat <kind> n= res_kb= com_kb=` per kind
  (`image:sporeapp.exe | image:coop | image:sporekit.dll | image:other`, `mapped:lt1M | ge1M | ge16M`,
  `priv:by:<module>` for private allocations whose maker is known, `priv:untracked:<size>` for the others) and
  `who <module+rva><<module+rva>... n= res_kb= com_kb=` (the callers, deepest first, of the tracked private allocations).
* `coop.memcensus track on|off`: a hook on ntdll's NtAllocateVirtualMemory / NtFreeVirtualMemory (test tool, never on
  by default) remembers every new reservation with up to 6 return addresses found on the stack outside ntdll,
  kernelbase, kernel32, the CRT, the game's allocator (GeneralAllocator: MallocInternal, MallocAlignedInternal,
  MMapMalloc and their helpers, its operator new) and the tracker itself. So `priv:by:sporeapp.exe` is the game's own
  heap (its allocator reserves 16 MB segments and MMapMalloc's big blocks with VirtualAlloc), `priv:by:d3d9.dll` the
  graphics, `priv:by:coop*.dll` / `sporekit.dll` ours (their CRT heap grows through the same call). Only reservations
  made while the tracker is on have a maker: compare two censuses of one game, not one census alone. The stack scan is
  a heuristic (a stale return address can show as a caller; the game's own frames are named only to the nearest
  `.sym` entry, which is often far away).
* `tools/tests/coop_mem_census.py` (suite `mem_census*`, extended): both games switch the tracker on, a scripted
  session runs, a census every `--sample` minutes, at the end the growth per kind and per caller between the first and
  the last census (`MEMCENSUS {json}` lines with the series). Sessions: the play_creature bots (default), `--solo`
  (the guest's game is closed first: `coop.leave` alone was not enough, the guest joined again), `--idle`, `--tour
  host|guest` (that avatar goes to a new place of the planet every `--hop` s with `coop.abilities goto`, the same
  sequence in every run), `--places N` (the tour cycles over N places: a cache fills in the first round, a leak grows
  every round), `--respawn` (`coop.puppet respawn` on both every `--hop` s), `--crowd N` (Cell: `coop.pool crowd N 8`
  every `--hop` s, over 256 cells in the active area: BUG-0355's case).
* Under Wine the lanes' games have 4 GB (`of 4095 MB` in the perf line) although the GOG 2024 exe has the
  large-address flag off (Windows: 2 GB): a lab game never runs out; judge the loss, not the free MB.
* Noise to expect in a census diff: `mapped:ge1M` -24 MB (mappings of the start released in the first minutes),
  `priv:untracked:ge16M` +-16 MB (one block of before the tracker freed or taken), the game heap growing in 16 MB
  segments (a step of 16 MB is one segment, not 16 MB of new objects).
* Gate findings of the census tests: the tours (`--tour`) put the partner 12-36 m off its own game's ground for 2
  monitor lines on some hops (`drawn` / `ground`, sync-check `p apart`): the teleports' own doing, BUG-0658; the tour
  entries run with the sync-check and monitor gates off. `mem_census_cell_crowd` with BUG-0355's fixes off had one
  sync-check `c: 11 missing on the guest` right after a `coop.pool crowd` moved ~300 cells at once (lab
  20261106-210201); none in the other off run or the two on runs. Its FAIL run (fix off) also loses 8.3 MB/min: that
  is the bug the test catches, and `mem_reserve`'s FAIL run (core.mem_reserve off) trips the mem-low gate on purpose
  (260 MB free, largest block 16 MB, planted with `coop.diag fill`).

## The Tribe and Civ reports of 2026-11-06: designs, level, portraits, colours, attacks (2026-11-07, fix/w46-tribe-civ)
<a id="testing-w46-tribe-civ"></a>

* `civ_host_design` (BUG-0647, ~1 min, cold): writes a vehicle model into each lane profile's My Creations under one test
  id before the start (another base game model for the guest: two players with a creation of that id), makes both civs
  name it (`coop.civ setdesign`), the host spawns a vehicle; the guest's mirror's model key (`coop.civ` veh lines
  `model=`, vehicle +0xC4) must answer the host's bem (`coop.creations modelhash`), also after the guest joins again (a
  bound vehicle of the loaded world). `SPORE_FIX_OFF=creations.host_designs` fails.
* `tribe_level` (BUG-0645): `coop.tribe level 2` on the host; the guest's `coop.tribe` player line `level= cap= hud_cap=`
  (cTribe_MaxPopulation and the HUD). `SPORE_FIX_OFF=wsync.tribe_level` fails.
* `tribe_portraits` (BUG-0643, ~1.5 min): the host's tribe becomes the host's own TigerHorse (`coop.tribe setspecies`),
  the guest's game is killed and started again (the game keeps the pictures it drew per process) and joins; the guest's
  game must answer the species' png (`coop.creations png`). The roster column's white pixels are printed only (the
  guest's sky is white for a moment after the load). `SPORE_FIX_OFF=creations.png` fails. `coop.creations fakepng <inst>`
  registers a broken picture (the failed-image square in the roster, when done before the first load).
* `tribe_colors` (BUG-0644): `coop.tribe npc_tribe`, then `coop.tribe color <i> <id>` on the guest; every village's
  `color=` must be the host's within 8 s. `SPORE_FIX_OFF=wsync.tribe_color` fails.
* `civ_guest_attack` (BUG-0648, ~2.5 min, regression only): the host gives two military vehicles to the guest, the guest
  attacks an NPC city with real clicks (city, crosshair, as play_civ); the host's city loses hit points and its capture
  meter rises. `coop.civ attack` now also works on a guest (the guest game's own SetOrder, sent to the host);
  `coop.civ tables` prints `last_order=` of the guest.
* `coop.audio` comparisons of an idle Tribe village (BUG-0646): footsteps (0x4A776923) are host-only (BUG-0669); a 30 s
  day (`call 0x00BC29A0 thiscall <cTimeOfDay::Get()> 0x41F00000`) did not bring the fire dance in 3 min.
## A guest's tribe mapping held over a reload (2026-11-07, fix/w46-tribe-load)
<a id="testing-tribe-world-map"></a>

BUG-0672, `coop_tribe_world_map.py` (suite tribe_world_map, ~70 s on a cold lane). A rare race (the first tool
snapshot of a new world before its first tribe state) is made certain with two guest test commands: `coop.tribe
statehold 1` (the host's tribe states are ignored: the mapping host tribe index -> local tribe stays as it was) and
`coop.tribe frametool <index> <type> [m]` (make_tool from the next frame's tick, as the wobj snapshot runs it, with a
task for outside the frame queued just before). Turn the hold off at the end (`statehold 0`): it is not reset by a
session or world change. Frames are checked with the `frame` command 5 s and 15 s later. With `kit.outpump` off a caught
fault inside a frame with an outside task pending freezes the mod (the game's message loop never returns): any test can
show that, this one does on purpose.
## coop.bodyrec diag: where a remote body's driving aimed (2026-11-07, fix/w46-k3-bodies)
<a id="testing-bodyrec-diag"></a>

`coop.bodyrec start diag` (coop_body_trail.py with SPORE_BODYREC_DIAG=1) also records on a guest, every frame, the
driving's own targets next to the drawn bodies: per Tribe member mirror `a<id>` (the aim), `r<id>` (M1's raw lead),
`l<id>` (lead lateness s + one frame, 1 = no lead, the walk error m); per Civ vehicle mirror `w<id>` (its target) and
`e<id>` (state age s, the estimate's speed, the error). body_trail.analyse skips these keys. With them a trail splits
into the target's error (aim vs the host's body at the same moment) and the walk's (drawn vs aim): BUG-0410, BUG-0438
were mostly the first. A Civ or Tribe trail test at a lab load over ~10 on 6 cores measures the games' frame rate
(16-20 fps: states every 0.14-0.39 s): judge such runs only A/B against the switch off at the same time.
`coop.tribe undo <id> <s>` (guest, tests): the mirror's walk and unmarked placings are undone for s seconds (BUG-0386).

## Lab log signals that are not bugs, and detector classes (2026-11-07, fix/w46-s1-sweep)
<a id="testing-log-signals"></a>

From the S1 lab log sweep (703 runs, 2026-11-05/06) and the runs since:
* `world: cinematic 8915F9BB still playing at the load: ended it` (about 1600 lines, every run that loads from the
  menu): the galaxy menu's own intro, ended in the menu before a load on purpose (world.cpp end_menu_intro, docs/re/space.md
  7.9). Now an INFO line "the galaxy menu intro (8915F9BB) ended at the load, in the menu" (BUG-0654). The same intro "in a
  stage" (about 1000 lines) stopped with world.intro_at_once (BUG-0626): 0 lines in the 0.7.10 runs. Any other
  cinematic ended by force stays a WARN (one: F6A4B1E1 before a held editor, BUG-0404's designed step).
* `net: the session with the host ended: connection to host lost (timeout)` / `no answer from host (timeout)` on a
  guest: in all 8 cases (2026-11-04..06) the host's game had crashed or stopped first (its log ends 29-30 s earlier:
  crash tests with a fix off, a dev branch's double hook, a host hang in rel/0.7.8): the guest's timeout is right
  (BUG-0655). Look at the host's log end before suspecting the guest.
* `game fixes: skipped the tribe camera set-up without a simulator camera`: 7 of 7 cases (2026-11-01..05) within 0.1 s
  of a Tribe load with the menu intro playing into the stage (BUG-0607 / BUG-0626 class); 0 in 1905 Tribe loads since
  BUG-0626's fix. The line now names the mode and the playing cinematic (BUG-0656).
* `frames: Present has not reached SporeKit for 2 s` right after a hitch over 2 s: fixed (kit.fix presentlost,
  docs/02-modkit.md#modkit-present-hitch, BUG-0653).
* Detector classes (BUG-0657; `persist` = the next sample of the run still has it): Civ projectiles and AoE areas
  (default_tool, resource, cultural, default_ao_e_area; persist 0-25 %, only in fights) are shots relayed in 0.2 s
  batches that live under 2 s (BUG-0477 / BUG-0530: by design); Civ `state:civ_only` (persist 0 of 11) and
  `state:player_cities` (0 of 4) come with a capture or a new city on the host and are gone in the next sample
  (transient); `Creature:state:species_killed` (0 of 7) is a kill the guest's game counts a moment later: now compared
  with the guest's second dump (worlddiff, as species_only); `Space:noun_only_host:city_walls / city_territory` (and
  the planet's cities, buildings, vehicles, herds) are a planet's surface loaded by a game whose camera is on it: not
  compared in the whole list in Space (worlddiff SPACE_PLANET_LOD); Space `default_beam_projectile` in the host's
  game only (persist 11 of 14) is real: Space shots are not relayed (BUG-0677, open; fixed unreleased, see
  [the Space shots test](#testing-space-ship-shots)).

## The guest's cargo hold across a rejoin (2026-11-07, fix/w46-space-items)
<a id="testing-space-kept-hold"></a>

* `coop_space_items_rejoin.py` (~1 min, `space` fixture, BUG-0678): makes the two holds differ (the guest: spice 0
  x7, an Antimatter Bomb `144DF50A` at 9 charges, the interstellar drive; the host: spice 1 x5, the bomb at 3), then
  the guest leaves and joins again; it reads the game's `cPlayerInventory` on both with `coop.space trade inv`
  (`item type=.. key=.. count=.. ammo=..`). `coop.space trade kept` shows the host's kept holds and the guest's
  restore. `SPORE_FIX_OFF=space.keep_items` fails: the rejoined guest has the host's spice and bomb charges and no drive.
* The `space` fixture's ship has 8 tools (none with charges) and 10 cargo slots: add a charge tool first
  (`coop.space tool add 0x144DF50A`).

## A console NPC is no saved stray (2026-11-07, fix/w46-misc)
<a id="testing-console-npc"></a>

BUG-0673. `coop.npc spawn <hex>` makes its creature in a herd of its own (game::create_herd, no archetype): no tuning
(+0xE84), the look of a saved partner's puppet. From 0.7.8 on `npc.stray_ids` (BUG-0385) gave such a creature no NPC
id, so nest_species, creature_desync and old_species never saw it in the host's `coop.npc list` (nest_species failed
4 of 4 on rel/0.7.10). The creatures of `coop.npc spawn` are exempt from both stray rules now (`tools.console_npc`;
off: nest_species FAILs, 20261107-113816; on: PASS 20261107-113618). Tests no longer need `coop.npc strays off` for them.
## The galaxy menu's rollover over a load, and fault storms (2026-11-07, fix/w46-rejoin-crash)
<a id="testing-menu-rollover"></a>

BUG-0676, `coop_menu_hover.py` (suite menu_hover, ~1 min on a cold lane; cold only). `twoinst.start(...,
before_join=fn)` calls fn(guest) right before the guest joins (cold start, so the guest's first galaxy menu can be set
up; the guest's menu makes its planets ~15 s after it came up: poll `coop.menuhover` for `rebuilds 0`). `coop.menuhover
[arm <i> | off]` prints the menu's planets (count, panels, room = capacity) and its rollover / picked planet; `arm i`
makes the next planet rebuild put the mouse on planet i first and log the rollover after it. The fault needs the
rebuild to reallocate (more planets than the menu ever had: a cold guest, Game0 6 -> the co-op slot 7) or to shrink
below the rollover's index; a warm rejoin (the same slot again) does not fault. `coop.menuslot <GameN>` (outside the
frame) shows another slot's planets in the menu. A caught fault in every frame is named by SporeKit as `fault storm:`
(an ERR line, one report per run): grep for it in any test that ends with a guest stuck in a menu.
## The detector compares Cell positions in one world scale (2026-11-07, fix/w46-detector-scale)
<a id="testing-detector-cell-scale"></a>

BUG-0662. A Cell level change rescales every position about the origin over ~3 s (WorldScaleStep, BUG-0511), on
each game at its own moment, so a comparison that fell into a change found 80-552 cells 7-14 m "apart"
(`Cell:pos:cell`) with nothing to see. `coop.census all` now ends the Cell `me` line with the game's world scale
(`me pos=(x y z) ok=1 wscale=<G+0x514C>`), and `worlddiff.diff` converts the guest's Cell positions (rows and `me`)
into the host's scale (times guest scale / host scale, as the sync-check's `diag.cell_scale`, BUG-0606) before it
compares, and the cells' sizes (`scale=` of the l rows) with them: the rescale 0xE6DB70 divides pos `+0x4C` and size
`+0x58` alike (docs/re/cell.md#cell-world-scale), so the same change also gave `Cell:scale:cell` rows (191 cells
0.91 on the host, 0.80 on the guest, lab 20261107-141059 with positions only converted). A real offset stays: a cell
10 m off, or of another size, in the host's scale is still a row. A dump without `wscale` (an older coop.dll) is
compared raw. `SPORE_DETECTOR_CELL_SCALE=0`: raw positions and sizes (the old behaviour, to see the test fail). Selftest: `tools_selftest.py worldstate` (BUG-0662 case;
`SELFTEST_WORLDDIFF=<old tools/tests>` fails it).

## A guest's own Tribe game over, and campaign_tc2 (2026-11-07, fix/w46-tribe-leader)
<a id="testing-guest-game-over"></a>

BUG-0685. `tribe_leader_ko` (3 min, tribe fixture, warm): the host knocks out every member but the chief, then the
guest's game hits its mirror of the chief (`coop.tribe hurt <id> <dmg>` on a guest: the citizen's TakeDamage in that
game, a test hook); the guest must show no "Alas" caption and keep its input lock at 0 for 20 s.
`SPORE_FIX_OFF=tribe.mirror_blow` fails it (the lock at once, the caption after 12-19 s). A blow of 1000 by
`coop.tribe pincer` on a chief that still has members with health stops at 0.3 health: knock the others out first.
`campaign_tc2` (about 40 min, lanes as a 4-player campaign): the campaign from the Tribe fixture to Civ, the 8 minutes
of play and the raids of the whole campaign's Tribe stage without the 60 minutes before it. The guests' mirror log
lines (`tribe: mirror #N goes: ... (BUG-0685)`) say when and why a member mirror went or was not made again. Not in
any group (run it by name). First run (lab 20261107-163249, lane 4, the log lines without tribe.mirror_blow): no
`t: missing`, its gate failed on known classes only (`t: 1 apart`, the BUG-0410/0674 class; an NPC proxy 3 m off).

## A Creature UFO visit without a ship model: creature_ufo_nomodel (2026-11-07, fix/w46-advance-reg)
<a id="testing-creature-ufo-nomodel"></a>

BUG-0686 (docs/re/space.md#space-ufo-gfx-null). `coop_creature_ufo_nomodel.py` (suite `creature_ufo_nomodel`, two
games, the creature fixture) copies the BUG-0546 cache over the host's Pollination.package as space_npc_model does
(`--cache lane` keeps the lane's own), starts the Drama Manager's UFO visit (`coop.drama start 2`) until one ship gfx
is made without a model (up to 6 visits; the first did on lane 5), then lets it go on 40 s: no host fault. SKIPs when
every visit's ship had a model. About 3 minutes. `SPORE_FIX_OFF=game.ufo_gfx` must FAIL (lane 5:
out/lab/20261107-185421: 0xE99524 on visit 1).

Lab note: lanes 2 and 3 have host caches of UFO summaries only (2026-11-07): a campaign whose Creature end brings a
UFO visit faulted there at 0xE99524 (campaign_tribe "stopped in creature"), lanes 4 and 5 do not. A campaign_tribe
A/B between builds must use the same lane.

## A host turret's shots on a guest (2026-11-07, fix/w46-issue198)
<a id="testing-civ-turret-shot"></a>

* `coop_civ_turret_shot.py` (suite `civ_turret_shot`, warm, fixture civ_npc, about 105 s on lane 2): the host adds
  two turrets to the NPC city nearest to its army (`coop.civ addturret`), waits until the guest has them (civ.turrets),
  probes where each turret holds its combatant (`mem.read` of the turret, the dword 0x1466C28 at +0x588), then its
  military vehicles attack that city (`coop.civ attack <id> <city> 2`) and the turrets fire at them for 60 s.
  PASS: the host's turrets fired (`turret_shots: seen`), the guest fired copies (`fired`, no `bad_combatant`), both
  games answer and have no fault. Twin: `SPORE_FIX_OFF=civ.turret_weapon` (an execute fault per copied shot on the
  guest, BUG-0688; FAIL lab 20261107-204522). The first civ_npc test with a turret that fires: the fixture's NPC
  cities have none near a fight, so add them with `addturret` when a test needs turret fire.

## Civ: a paid build the money does not cover (2026-11-07, fix/w46-v2-civ-space)
<a id="testing-civ-money-short"></a>

BUG-0613 (docs/re/civ.md#civ-spend-below-zero). `coop_civ_money_short.py` (suite `civ_money_short`, warm, the `civ`
fixture) sets the shared money to 500 (`coop.res add money`), then the host builds a factory (1200) and the guest a
house (1600) with `coop.civ build`: neither is built, each game's own money is the same and not below 0; with 10000
the host's factory is built on both and paid once. About 1 minute warm. `SPORE_FIX_OFF=civ.build_money` must FAIL
(host -660, guest 0). civ_coop gives the host 5000 before its factory: the fixture's 3000 is spent by then.

## Space: the sync-check and a fast ship that brakes and turns (2026-11-07, fix/w46-v2-civ-space)
<a id="testing-space-fast-sync"></a>

BUG-0547 (docs/re/space.md#space-copy-on-path). `coop_space_fast_sync.py` (suite `space_fast_sync`, cold, the `space`
fixture, ~5 minutes) sets `SPORE_NET` itself when the lab gives none (delay 40, jitter 20, a 300 ms spike every ~10 s
for 6 s): on a local lane no flight pattern made the sync-check's copy differ at all (W pulses, braking, zooms, a
disabled guest; ~600 checks), the copy only falls behind its speed allowance when its speed changes within the moment
(the rescue flight) or a state comes late. Checks: moments with the copy within 10 m of the host's path happened, the
sync-check took none of those for a difference, no MISMATCH, and `coop.diag sync force shift` is still one. A copy off
the path (lab 20261107-215251 #1: 11.4 m past a ship that had stopped, a latency spike's extrapolation, BUG-0674) stays
a first-look difference that its recheck clears. `SPORE_FIX_OFF=sync.own_path` must FAIL (every moment is a difference). The forced MISMATCH is inside
`LAB-MARK sync-force` lines (the lab's gate leaves it out).

## play_civ: the gift and claim checks look in time (2026-11-07, fix/w46-v2-civ-space)
<a id="testing-play-civ-checks"></a>

BUG-0325. play_civ's pending checks (`Game.expect`) are looked at only in the audits (every 8 s plus the audit's
time). The gift check therefore polls the giver right after its click (4 s, every 0.2 s) and compares what the giver
sees with the host's owner of that moment: the partner's bot often gave a vehicle back 1.4-7 s after the gift
(`give_returned`). The spice claim check gives the guest 4 s after it first sees the host's claim (the host sends
the node owners once a second, a guest in a city planner takes them on its return: `claim_seen_early`). A rejected
guest order now names its target in the host's log ("target kind K id I ... not in the host's game").
## A UI click waits for held frames: look again until the game ran (2026-11-07, fix/w46-p4-creature)
<a id="testing-chat-held-send"></a>

* A `click` (and `key`, `text`) goes into the game window's queue at once and returns; the game takes it on its next
  frame. While the main thread holds its frames (a hitch, a save, `kit.test.hang`) the click waits: a check of what
  it did, made a fixed time after it, can come before the game took it (BUG-0629: play_creature called a chat line
  lost that both games showed 0.4 s after the bot's single look, after a row of 0.4-1.1 s hitches).
* `frame` and `coop.status` are answered off the main thread, so they work during the hold: a check that fails
  looks again until both games have run a few frames since (`play_creature.chat_reached`: 5 frames, 8 s at most).
* `kit.test.hang <ms>` holds the main thread on its next frame (2.5 s passes the hitch gate in chat_pause and
  chat_held_send); `tools/lab.py run chat_held_send,chat_held_send_oldcheck` shows the late click (the _oldcheck twin
  with SPORE_CHAT_WAIT=0 must FAIL).

## README media (2026-11-07, docs/readme-2)
<a id="testing-readme-media"></a>

* `SPORE_LANE=3 python3 tools/tests/readme_shots.py [cell creature tribe civ space gif find menu]` makes every
  picture of the README (docs/media/, 1280x960 JPEG under 195 KB) and `coop_creature.gif` (~7 MB); ~6 min for all.
  Since 0.7.12 (docs/w47-readme-0712): `menu` makes `ui_lobby` (the lobby in the galaxy menu, no setting changed
  yet) and `ui_settings` (page 1 with
  Friendly fire switched on by a click); `find` (creature fixture) makes `ui_ingame` (the host's F9 window, one chat
  line of each player in its colour, taken 12 s after the chat so the notifications have faded), `partner_arrow`
  (the guest moved 38 m along the host camera's first matrix row with `coop.npc gopos`: off screen, the arrow at the
  edge) and `partner_minimap` (a 2x crop of the minimap, 0..235 x 895..1040 of the 1440x1080 capture, from the same
  shot). Every stage first runs `coop.uistate demo 100.64.12.7:47810 <lane port> 47810` on both games: the
  window's address lines show that documentation address instead of the PC's own, and the window's texts and the
  overlay's "CO-OP host :<port>" the default port instead of the lane's (`coop.uistate demo off` ends it). `grab`
  moves the pointer off the window first (`move 1380 1000`): a button under it is drawn highlighted.
* `shot <path>` takes ~45 ms at 1440x1080, so a frame sequence at 10 fps works (the GIF: 100 shots in 10 s).
* `coop.overlay off` hides the status block and the players' name tags too: the README pictures keep the overlay on.
* Two players walk side by side by real input: right after a load both cameras face the same way, so W held on
  both games at once moves them in parallel; the guest is first put 2-3 m to the side with `coop.npc gopos`
  along the host camera's first matrix row (`coop.cam` m[0]). Click-to-follow (the guest clicking the host's tag)
  left the follower behind the host's camera or turned it into a social target (green circle, no walk).
* `key esc` with nothing selected opens the game's pause menu; clicks meant for the ground then land in it.
* The guest plays its own creature with `coop.creations choose creature <instance>` (`coop.creations list creature`);
  since BUG-0638 a fresh load gives it the host's species until it chooses.
* In the galaxy menu, hosting with a guest joined, the lobby's hint line reads "Select your units to give them to a
  partner" (a hint for Tribe / Civilization shown in the menu).
## Tests of the not-reproduced crashes and freezes (2026-11-07, fix/w46-n1-crashes)
<a id="testing-n1-crashes"></a>

0.7.11 N1 (BUG-0026, 0118, 0167, 0170, 0171, 0172, 0184, 0578). Each a one-lane test unless named.
* `tribe_camera_null` (BUG-0167, cold, ~1 min a try): a guest joins 12.5 s after its galaxy menu came up
  (`twoinst.start(join_at=)`) with `world.intro_at_once` off before the join: the menu's own timer starts the intro in
  the first frames of its Tribe and the tribe setup meets the null simulator camera (4 of 4 on the first join).
  Since 2026-11-08 the guest is also armed with `coop.introstage` (the intro in the first tick of its next stage): the
  join time alone misses the race when the guest's console answers late (lanes 2 / 3, ~30 s).
  SPORE_FIX_OFF=tribe.camera_guard fails with the report's fault. Intros started by hand (PlayCinematic at the load
  request, in the Loading mode, on a host's reload) do not make the null camera: only the menu's own timer does.
* `creature_death_coop` / `_slow` (BUG-0026): `coop_creature_death.py --coop`: the four skip variants (Esc during the
  caption, clicks on the cutscene, Esc after OK, Enter spam) with the session kept, first the host dies, then the
  guest; `_slow` at 20 fps over the player network.
* `tribe_epic_dying` / `_slow` (BUG-0171): rounds of a new co-op epic, both members' blows until it is at 0, 20 more
  blows at once; both games must keep drawing. SPORE_FIX_OFF=tribe.hit_dead lets the blows at hp 0 through
  TakeDamage (the 2026-10-22 loop): no freeze either way on GOG 2024.
* `tribe_gameover_reload` / `_reload2` / `_slow` (BUG-0172): `coop_tribe_gameover.py --after-ok S --count N`: the
  member spawns come during the bounce back's reload, or 6 at once at 20 fps over the player network.
* `menu_escape` (BUG-0184, one game, ~6 min): six starts of the game, each with the menu's own intro (once per start,
  ~16 s after the menu came up), "Co-op" clicked 0-7 s into it or Escape at its start, then Escape with no intro; the
  frames must go on and the co-op window open. Not models of the player's intro: the intro started by hand
  (PlayCinematic) does not end on the mod's Escape, and a return to the menu (`coop.load`, `coop.menu`) does not start
  it again.
* `exit_editor_held` / `exit_editor_open` (BUG-0578, ~4 min): the game's own exit (`coop.close`: WM_CLOSE to the game
  window, cSporeApp::Shutdown, the editors disposed) with the City Hall editor held (core.editor_own_pause off, the
  0.7.3.6 state) or open; the test checks the process ends and writes no crash report. The lane's other game (same
  bottle) ends with it, so the test checks the guest before the exit.
* `multi4_tribe` / `multi4_tribe_slow` / `multi4_creature_seed` / `multi4_creature_slow` (BUG-0167, BUG-0170, ~7 min):
  `coop_multi.py` with 4 players in one lane (instances 20+N / 30+N), 6 min of chaos-bot churn; the creature ones
  replay seed 1035603402 of the BUG-0170 report; `_slow` at 20 fps over the players' networks.

## State classes: world filter, ids, effect height (2026-11-07, fix/w46-k2a-state)
<a id="testing-k2a-state"></a>

* `world_gate_vote` (coop_world_gate_vote.py, 6 min, cold): the guest loads a copy of the creature fixture planet
  under another name WHILE it stays in the session (`coop.worldfix autoload 0`, `coop.load Game9 Otherworld`), sets
  a species relation of its own (`coop.social record`), the host runs a vote (`coop.vote editor`, `coop.vote go`).
  Twins: `social.world_gate`, `core.vote_world` (BUG-0703, BUG-0702).
* `civ_siege_npc` (fixture civ_npc): the game's capture meter through `coop.civ siege <city> <player>`; player 254 is
  an NPC nation's vehicle (BUG-0704, `civ.siege_players`).
* `space_friendly` (fixture space): `coop.fleet spawn 2 own` is an escort of the host's empire; the games' hp show
  the game ignores damage within one empire with or without the filter (BUG-0705).
* `player_forget` (fixture space, cold): `coop.players held <id>` lists the per-player state the modules keep
  (player_life.h); nothing after a leave (BUG-0706, `core.player_forget`).
* `effect_ground` (fixture creature, warm): `coop.effects inject 0 0 0 5 <id> 0 x y z <agl>` feeds a world effect as
  the host would send it; the 11th argument is the height over the sender's ground (BUG-0608, `effects.ground`).
* `space_own_save` (fixture space, cold): the guest leaves, loads a copy of the fixture slot under another planet name
  (Otherspace) and joins again; `coop.res add money` on both sides (BUG-0709, `res.space_save`).
* `npc_max_hp` (fixture creature): four worlddiff comparisons, no `max_hp` row (BUG-0710, `npc.max_health`). The
  switch must be off from the start of a run's first states: drive_puppet's stored max stays until the entry is
  forgotten (the off side forgets it at the next state).
* Part B of K2a (fix/w46-k2a-state-b): `res_away` / `res_away_tribe` (`coop.res block <s>`: the host's resource reads
  as unavailable; `coop.res away <s> <res> <delta>`: the guest's tick sees an editor's mode, then buys), `civ_away_buy`
  (the host's real main menu and reload), `space_reward_away` / `space_contract_clock` (`coop.space away`,
  `coop.space contracts result`), `res_cause`, `space_partner_hp` (`coop.puppet hp`), `species_table`,
  `creature_stun_proxy`, `tribe_member_age` (BUG-0691..0700).
## A guest joins while a body lies: tribe_join_body (2026-11-08, fix/w46-k8-open)
<a id="testing-tribe-join-body"></a>

* `coop_tribe_dead_member.py --join-body` (suite `tribe_join_body`, warm, ~1.6 min, tribe fixture): the --rejoin flow
  (the guest leaves and joins again; the host's own member is killed once the host has saved the world for it), and
  every 4 s while the host's body lies out of its tribe's list: each host citizen within 6 m of the victim's place
  has a citizen within 3 m on the guest's game (`coop.census all`). BUG-0665; `SPORE_FIX_OFF=tribe.join_body` fails
  (lab 20261108-003733: 0 of 6 samples), on passes (20261108-003738, 20261108-003944).
## A raided village on the guest: civ_tribe_left_fast (2026-11-08, fix/w46-k8-open)
<a id="testing-civ-tribe-left-fast"></a>

* `coop_civ_tribe_left.py --fast` (suite `civ_tribe_left_fast`, warm, ~1 min, civ_npc): 3 raids by the host's game
  (`coop.civ razetribe 0`, 9 s apart), the tribe counts of both games every 0.25 s: PASS when the guest has no more
  tribes than the host within 2.5 s of each raid. BUG-0659; `SPORE_FIX_OFF=civ.tribe_ruins_fast` fails (5.1-5.3 s,
  lab 20261108-004412), on 0.6-0.9 s (20261108-004941-2).
## Goldie's demise in a session: cell_goldie (2026-11-08, fix/w46-k8-open)
<a id="testing-cell-goldie"></a>

* `coop_cell_goldie.py` (suite `cell_goldie`, warm, ~1.5 min, cell fixture): `coop.pool food 50` on the host until
  both games played the tutorial (`coop.pool mate` goldie_done=1), 14 s later both avatars hold +0x178
  (`coop.pool tokens` own_locks), then each player presses Esc in its own game (`key esc`), the guest first: its own
  avatar is free within 6 s, the other's still locked. BUG-0666 (not a mod bug: lab 20261108-010939 passes).
* Pitfall: a test that adds food across 120-150 (the tutorial's window) leaves the avatars locked until someone presses
  the cinematic's button or Esc (docs/re/cell.md#cell-goldie-button); press Esc or `coop.pool mate nogoldie` first.
## Food a dying member carried: host_bundle_drop (2026-11-08, fix/w46-k8-open)
<a id="testing-host-bundle-drop"></a>

* `coop_world_host.py --case bundle_drop` (suite `host_bundle_drop`, warm, ~1 min, tribe fixture): up to two members of
  the host's tribe get food in hand (`coop.wobj bundle carry <creature> 5`), wait until the guest's copy carries it,
  then die (`coop.tribe pincer <victim> <attacker> 1000`); 6 s later every host ground bundle within 30 m has a guest
  ground bundle within 3 m and no guest carried bundle is without a host one within 8 m. BUG-0661;
  `SPORE_FIX_OFF=wobj.bundle_reclass` fails (lab 20261108-010006), on passes (20261108-011630-2).
## The players' nest eggs: creature_family_eggs (2026-11-08, fix/w46-k8-open)
<a id="testing-creature-family-eggs"></a>

* `coop_creature_family_eggs.py` (suite `creature_family_eggs`, warm, ~2 min, creature fixture): the host's family herd
  (`coop.nest herds`, avatar=1) is made to miss a member (`coop.nest target <h> <n+2>`, `respawn <h> 2000`), a member
  lays an egg; 8 s later (it rolls), for 60 s every 6 s: the eggs within 70 m of the nest on both games pair one to
  one within 2 m. `--die` (suite `creature_family_eggs_die`): the host's avatar dies and respawns instead. BUG-0660;
  `SPORE_FIX_OFF=nest.eggs_family` fails (lab 20261108-013018), on passes (20261108-011630).
## Far jumps and the drawn puppet: puppet_far_jump (2026-11-08, fix/w46-k8-open)
<a id="testing-puppet-far-jump"></a>

* `coop_puppet_far_jump.py` (suite `puppet_far_jump`, warm, ~4 min, creature fixture): the guest's avatar goes to 8
  places 500-1000 m away (`coop.abilities goto`, the tours' seed), 16 s each, its captions closed (Enter while
  `coop.uistate` says input_lock=1 / modal=1); the host records its puppet (`coop.track`): within 1 m of its ground and
  3 m of the guest's own position in the last 6 s. `--keep-caption` (suite `puppet_far_jump_caption`, extended,
  monitor gate off) leaves the caption up as the tours do and fails at hop 2 by design (5.3 m, BUG-0658);
  `--approach` prints diagnostics (the guest walks, the host's avatar to the same place).


## Remote bodies under spikes: what the K4 tests read (2026-11-08, fix/w46-k4-bodies)
<a id="testing-lead-fall"></a>

BUG-0674, BUG-0675, BUG-0651, BUG-0680 (docs/re/tribe.md#tribe-lead-fall).
* `net_tests` test_lead_fall is the deterministic part: a member turning round / stopping / going straight on inside a
  0.35 s spike, a 28 m/s ship stopping in a 0.4 s spike, an NPC proxy's walk known late, a thrown NPC with two of three
  states lost, a member whose loaded sender stamps its states off its frames, the no-lead rule against a 140 ms mean
  with a 45 ms link, and a Creature puppet whose partner stops in a spike. Each CHECK of the "0.7.10" side fails with the
  fix on and the fix's side with it off.
* The guest's game log now has `net: round trip p10 .. p25 .. p50 .. p90 .. ms, mean .. ms (BUG-0651)` every 10 s:
  the samples the no-lead rule reads (p25 / 2 with drive.lead_low). The player network reads p25 80-152 ms at a lab
  load of 25-35, the mean 115-462 ms.
* The lab load decides much of body_trail_tribe_player: at a load of 30-35 on 6 cores both games run at 10-16 fps,
  the members' lag p50 rises to 0.10-0.21 s and the test fails with any switch set (lab 20261108-010745 #1 off,
  -010745-2 #1 on); compare fixes with an A/B on two lanes at the same time, never with runs of another hour.
* npc_walk_tribe at `SPORE_FPS=30 SPORE_NET=player` counts the proxies' jumps (> 2.5 m in a frame): a walk that starts
  in a spike is known 0.3-0.5 s late, the proxy's target jumped at the start (late_lead brings it in now).
## The monitor's drawn rule in Cell level changes (2026-11-08, fix/w46-k7-findings)
<a id="testing-monitor-cell-scale"></a>

BUG-0681. In Cell the own trace line ends with `wscale=<k>`, the game's world scale (cellsync::scale_now, G+0x514C)
its positions are in. During a level change each game rescales at its own moment (docs/re/cell.md#cell-world-scale),
so for a trace line or two the viewer draws the partner in one scale and the partner's own `pos=` is in another (raw
distances up to 20-32 m in cell_levelup_view). The drawn rule (tools/tests/monitor.py Drawn.in_scale) converts the
partner's position into the viewer's scale (pos x own scale / viewer scale) when both own lines of the moment carry a
scale; logs without it are compared raw. `SPORE_MONITOR='{"drawn_scale": 0}'`: raw (the rule before). Planted cases in
gates_selftest (`f_drawn_scale`, `_off`, `_real`, `_old`).

## Tests of the 0.7.10 final-check findings (2026-11-08, fix/w46-k7-findings)
<a id="testing-k7-findings"></a>

* `planner_leave` (BUG-0682, ~4 min, space fixture): the guest calls planner_city() every frame (`coop.civ planner_probe
  on`) and quits to the galaxy menu 4 times (`coop.menu`); `stale_reads` must stay 0 and no game may fault.
  SPORE_FIX_OFF=civ.planner_stale: 11-12 stale frames and 8 caught faults in game::cast per run.
* `civ_village_bundle` (BUG-0684, ~2 min, civ_npc): the guest's pointer is moved over an old village both games have
  (play_civ's Player.look_at + `move`); `coop.wobj bundle carry` on creatures of each game near it. Checks the game's
  object lists: the guest's own carried food stays 10 s, the host's carried food is in no hand of the guest's own
  creatures. Not every member is free: `carry` refuses a full hand; a member delivers its food to the mat by itself
  (the bundle is freed: `bundle take` only on listed bundles).
* `puppet_unground` (BUG-0683, ~2 min, creature fixture): `coop.puppet sink 0.69 0.7` puts the partner's puppet in the
  ground on the host; `coop.puppet agl` samples it. SPORE_FIX_OFF=creature.puppet_unground: stays under for 4 s (the
  game's own update put it back in 1 of 4 rounds).
* `keepalive_stall` (BUG-0687, ~1 min, creature fixture): `coop.stalltest 6` (an outside-frame command) makes the host's
  main thread run a message loop of its own for 6 s: no frames, the keepalive runs. The host's log must have one
  `keepalive: no frame for` line with return addresses into the game and one `keepalive: the main thread's windows`
  line; frames go on afterwards. As a normal (between-frames) command the loop runs inside the frame and the
  outside-frame tasks, the keepalive too, wait for its end: no line at all (the first try).
* BUG-0711: the monitor's `drawn` invariant leaves out partner lines whose `state_age` is over `drawn_age` (1.0 s) +
  the round trip: a copy without news can not be where the partner is now (multi4_creature_slow, lab 20261108-012301
  of fix/w46-k7-findings: the guest's link dead 5.5 s both ways, Carol drawn 16.5 m off at state_age 3.6 s); the dead
  link is the `link` / `puppet` invariants' (and "X is not responding"). `SPORE_MONITOR='{"drawn_age": -1}'` is the
  rule before it (gates_selftest f_drawn_stale / f_drawn_stale_off).

## The host's NPC ship shots on a guest (2026-11-08, fix/w46-k56-space)
<a id="testing-space-ship-shots"></a>

* `coop_space_shots.py` (~3 min, `space_empire` fixture, BUG-0677): both land on the colony planet 01460035 (in the
  star system the spawned pirates never fired in 45 s: NPC ships fight on planets), the host spawns 2 ambush pirates
  and 2 raiders and shoots each once (coop.fleet shoot: the game's TakeDamage, the pirates fight back on their own),
  then counts the projectile objects (default_beam_projectile 0x24630D7, default_tool_projectile 0x24270C5) in each
  game's noun list twice a second for 45 s (`coop.civ nouns <noun>` works in any stage). PASS 76 of 77 samples
  (lab 20261108-020511); SPORE_FIX_OFF=space.shots: 0 of 78 (FAIL, lab 20261108-021047).
* After the fix, play_space (lab 20261108-023555, 13 Space comparisons) had no `host_only:default_beam_projectile`;
  `guest_only` / `noun_only_guest:default_beam_projectile` in 2 of 13 (the copy starts and ends up to 0.2 s after the
  host's beam: relay lag, the class of the Civ shots in BUG-0657's notes). `All:state:time_of_day` on a Space planet in
  6 of 13 is BUG-0712 (open).
* Landing both takes 1-2 min on GOG 2024 lanes (play_space.Player.land_retry; the zoom does not land right after a
  load).

## The kept hold's limits (2026-11-08, fix/w46-k56-space)
<a id="testing-space-kept-hold-limits"></a>

* `coop_space_items_limits.py` (~5 min, `space` fixture, BUG-0679): the guest gets spice 0 x7 and an artifact
  (`coop.space trade cargo 5 10D5D4D3`: the game's artifact factory), the host spice 1 x5 and 3 more slots (`trade
  slots 3`); the guest leaves, gets 3 more spice while away, both games are started again (the host restart: one
  bottle per lane, so both), the restarted host gets its spice and slots again (start's `before_join`, which also
  switches SPORE_FIX_OFF off on the guest before it joins: a fix that acts during the join), the guest joins.
  PASS: the guest has spice x10, the artifact, no host spice, its own 10 slots.
* A guest's hold record (`<profile>/Spore/SporeCoop/holds/*.txt`) outlives the games: every test starts without one
  (twoinst forget_holds, also in the warm reset with `coop.space trade forget` on both games); a test that needs the
  record of its own earlier session passes `start(..., keep_holds=True)`.
## The sky on a Space planet: space_sky (2026-11-08, fix/w46-k8-open)
<a id="testing-space-sky"></a>

* `coop_space_sky.py` (suite `space_sky`, ~2.5 min, space_empire): both players land on the colony planet 01460035,
  then each game's own sky (`coop.wsync sky`) every 3 s for 30 s: within 0.1 rad in the last 15 s. BUG-0712;
  `SPORE_FIX_OFF=wsync.space_tod` fails (166.5 deg, lab 20261108-030244), on passes (20261108-030244-2).


## The switch vote and the host's editor at once (2026-11-08, fix/w46-e1-features)
<a id="testing-switch-vote-editor-now"></a>

* `switch_vote` (`coop_switch_vote.py`, cell fixture, ~3 min): the end of Cell the players' way; after the host's
  check both games stay in Cell and the guest's window shows I'm ready, the guest's own check keeps it there, its I'm
  ready click moves both to Creature, the first Creature editor opens on both without another click (BUG-0315).
  `SPORE_FIX_OFF=core.switch_vote` fails (the host enters Creature at once).
* `editor_now` (`coop_editor_now.py`, creature fixture, ~1.5 min): `coop.vote evolve`, the host's editor within 15 s,
  the guest's window offers "Evolve now" while its game stays in Creature, the host is done first, the guest's click
  opens its own editor later (BUG-0516). `SPORE_FIX_OFF=core.editor_now` fails (the host's editor waits for the vote).
* Tests that drive the Creature evolution vote with `coop.vote evolve` and the guest's `ready` click (editor_sync_*,
  evo_bar, evolve_in_place_creature) work with both sides: the same `ready` widget reads "Evolve now" with the switch
  on. The `coop.vote` output has `switch votes ...` and `evolve offers sent / got / taken / expired`.

## N2 of 0.7.11: re-checks of not-reproduced desyncs (2026-11-08, fix/w46-n2-desyncs)
<a id="testing-n2-recheck"></a>

* `coop_npc_resync.py --fixture tribe` (suite `npc_resync_tribe`, ~1 min): the Tribe twin of npc_resync (BUG-0328,
  BUG-0487). The census lists Tribe animals as plain `g` rows without net ids, so the ids come from the guest's
  `coop.npc list` (spawned, living proxies, nearest first) and the check is `coop.sync` coverage (each game's own
  objects): the three forgotten ids must be in the guest's game again within 8 m of the host's NPC.
  npc.resync off failed (retired in 0.7.15, BUG-1138: FAIL run 20261103-124409:npc_resync) (out/lab/20261108-032117), with the fix it passes (20261108-032237 x2).

* `coop_cell_editor_timed.py --vote [--revive]` (suites `cell_editor_vote`, `cell_editor_vote_revive`, ~1.5 min):
  BUG-0237 through the host's evolution vote: the host is knocked out while its vote is open and the guest clicks
  "I'm ready" the moment the knockout ends, so the host's cell editor opens 0.3 s later (inside the 2-3 s window the
  mate path never reaches). The bite check is `coop.pool selfhit 1` on the host: the host refuses a guest's
  `coop.pool hurt 0 1` on a player's cell (no PvP), which once looked like an invulnerable host (lab 20261108-034839).
* `CAMPAIGN_SHARE_SPAM=1` (coop_campaign.py; suite `campaign_tribe_share`, ~9 min, 4 players): from the Creature advance
  until 4 s into Tribe the host posts its world share to the last guest every ~1.5 s, so a share save is being written
  while the game enters Tribe (BUG-0359's path, "went from Creature to Tribe during the save"). Reached in 4 of 10 runs
  (lab 20261108-040233, -044415): the shares go out with an already written save in the others. Works with any campaign
  that advances from Creature (campaign_ct with the env set).
* `CAMPAIGN_HOST_CMDS_<STAGE>=<cmd>[;<cmd>]` and `CAMPAIGN_HOST_CMDS_PLAYED_<STAGE>` (coop_campaign.py, the second at the
  end of the stage's play, its answer printed): console commands for the host once every guest is in
  that stage (triage: `probe 0x00C911C0`). `SPORE_DETECTOR_DIAG_ON=<sub>[,<sub>]` (monitor.py): the
  SPORE_DETECTOR_DIAG commands also run for a finding whose sig contains one of them (e.g. `:ornament` with
  `coop.wobj raw 18C88E4 3000 576`, BUG-0528).

## The host's creature attack markers on the guests (2026-11-08, fix/w46-attack-marker)
<a id="testing-attack-marker"></a>

* `coop_tribe_attack_marker.py [--rejoin]` (suites `tribe_attack_marker`, `tribe_attack_marker_rejoin`, ~1-1.5 min,
  tribe fixture): BUG-0740. The host's game is asked for spot records round the player village (`coop.wsync spot x y
  z`: SpotRecord_CellId as the creature attack's start calls it) until it makes one (a shore cell with no record near:
  the 33rd place, 121 m away, on the fixture); the guest's game must then have that cell's record with a marker of model
  0x356EB8A at the same place (`coop.wsync spots`, the game's own table) and an ornament there (`coop.census`).
  `SPORE_FIX_OFF=wsync.tribe_marker` fails. The game's own attack (`coop.drama start 7`, also after `coop.tribe form`)
  makes no marker on the fixture: it hits a village whose record exists, and a newly formed village lies inland where
  no record can be made (docs/re/tribe.md#tribe-spot-markers).
* `--rejoin` passes with the switch off too (lab 20261108-063825): the host's share save carries its spot records, so
  a guest that loads the host's world after the record was made has it; it checks the row does no harm there.

## A key pressed in another program (2026-11-08, fix/w46-k2b-content)
<a id="testing-key-elsewhere"></a>

SporeKit `key <vk|name> elsewhere` holds the physical key state (GetAsyncKeyState / GetKeyState) down for 3 frames and
posts nothing to the game window: what the game sees while another program has the focus. Test `window_input`
(BUG-0713, docs/08-ui.md#ui-window-input). Background mode hooks GetForegroundWindow to the game window, so a test can
not take the focus away for real.
## One lane, a part the game "lacks": the content tests of K2b (2026-11-08, fix/w46-k2b-content-b)
<a id="testing-k2b-content"></a>

* Both games of one lane share one install, so a lane cannot have a guest without a pack (the pack-moving tests
  content_civ / content_lookalike / content_space / unknown_parts need a second, free lane). `coop.creations lack <id>`
  (and `lack clear`) makes the mod's checks, substitutes and lookalike search treat a part this game has as lacking:
  the mod's whole path (descriptions, lookalike, copies, refusals) runs on one lane; the game itself still has the
  part, so a bake fault of a really missing part cannot show (the pack-moving tests keep that). The verdicts of
  ensure_model are made again after `lack` (its cache is cleared).
* `coop.creations mparts <kind> <inst>` (the part ids of the model the game reads, `!` lacking, `+d` described),
  `looks` (the lookalike choices), `objmodels [scan]` (every placed object's model key and its package; `scan` also
  key-like triples of model types in an object's first 0x600 bytes).
* A guest playing its own creature: since BUG-0345 a guest plays the world's species unless it chose another
  creation in that world; tools/tests/own_creature.py `play_own(guest)` chooses one live (creature_brain_hp's own check
  "the guest plays its own creature" fails without it on the current build: lab 20261107-215918 of fix/w46-p4-creature).
* Tests: space_zero_key, space_host_ship_design, civ_design_content, content_own_cell / content_own_ufo,
  content_audit_tribe / civ / space, creature_grow, hostile_party, pack_defends_partner, flock_relay (each with a
  `_slow` twin at 20 fps over the player network where the timing matters); ~1 min each on a warm lane.
## K2b content-a: game rules, editor requests, fixed pools (2026-11-08, fix/w46-k2b-content-a)
<a id="testing-k2b-content-a"></a>

Classes BUG-0428, BUG-0431, BUG-0432 (their children BUG-0714 ... BUG-0722). All on one lane each.

* `cell_merge` (coop_cell_merge.py, 4 players, ~2 min): `coop.pool budget 2600 2800` raises the host's population caps
  over what the broadphase merge holds (the soft budget missed, as the game's loot does) and the guests go far apart;
  the host passes 2300 cells within seconds. Do not test the merge with `cell.budget off`: the host's pool then fills
  all 4096 slots and the full pool faults elsewhere (lab 20261108-031701), which hides the merge.
  `coop.pool budget` alone puts the caps back.
* `cell_guest_hit` (~1.5 min): reads the creature's animation (+0x1B0, `coop.pool cell c<key>` `anim=`) in the host's
  game every 50 ms for 1.2 s after a guest's bite: 0x10 is DamageCell's bite animation. `coop.pool sendact c<key>
  break|kill` (guest) sends a lethal bite whatever the guest's own state (an old guest's, one in flight). BUG-0632's
  kill_once holds a refused kill for 10 s: the test waits out the knockout before the last bite.
* `cell_electric` / `cell_poison` (coop_cell_parts_attack.py, ~1.5 min): the fixture's level-1 pool has no cell with an
  electric or poison part; `coop.pool borrow electric|poison graft` writes the part into the guest avatar's own model
  data (a type-6 part record and the timings; the poison values) so the game's own steps run, `borrow off` puts it
  back. The guest's `zaps=` counts the avatar's electric attacks with the fix on or off.
* `editor_request` (~1 min): `coop.editreq diff` on each game. The bytes the request's constructor never writes
  (+0x21..+0x23, +0x3E/+0x3F, +0x67, +0x7C..+0x83) hold allocator leftovers and are left out of the diff.
* `puppet_tuning` (4 players, ~8 min) and `npc_hit_feedback` (~3 min): evidence runs without a switch (BUG-0722,
  BUG-0717).
* `pool_stress_<stage>` (coop_pool_stress.py, 4 players, 3 in Civ, ~6 min): `coop.pools` prints the physics body and
  contact pools (count, high water, capacity) and the world's objects; the test fails at 75 % of a capacity or any
  caught fault. The class test of BUG-0432 per stage (docs/05-re-notes.md#re-notes-fixed-pools).

## The guest's own editor has no red cross since creations.editor_request (2026-11-08, fix/w46-e1-merge)
<a id="testing-own-editor-no-cross"></a>

* ~ superseded (2026-11-08): see the CORRECTION below.
  CORRECTION (2026-11-08, fix/w46-editor-cancel): the owner wants the 0.7.10 own editor; BUG-0756
  (`creations.own_editor_cancel`) gives it its red cross and save dialog back and the tests below click the cross
  again (docs/re/creations.md#creations-own-editor-cancel; test own_editor_cancel).
* ✔ (lab, lane 4) Since BUG-0720 (`creations.editor_request`) the guest's own editor is requested with the flags of the
  game's evolution request (+0x39 / +0x3B = 0, +0x3C / +0x3D = 1): it shows only the green check at the bottom right,
  no red cross; a click at the cross's place (1383, 1062) does nothing and the guest stays in the editor
  (`editor_now` failed 0/4 on rel/0.7.11 fa4f5df3; with `SPORE_FIX_OFF=creations.editor_request` it passed,
  out/lab/20261108-081407 vs 20261108-081404). Tests leave the own editor with done (1416, 1062), then Save New
  (926, 604) if the exit dialog asks, as editor_sync_guest does. Tests that still click the cross on an own editor:
  coop_evolve_in_place.py (`--case cell` and `creature`) and coop_legless_guest.py paths may need the same change.
* ✔ (lane 4, 2026-11-08) That editor has no game way to leave without its result either: Esc opens its Options menu
  (Resume Editing, Spore Guide, Settings; Exit to Main Menu and Quit Spore greyed out), no exit item; done after an
  edit closes it at once, without the save dialog (Save New / Replace / Don't Save) of the edit-a-creation editor, and
  the edit is kept (legless_guest `--guest new` passes: the guest plays its new creature). So legless_guest
  `--guest replace` and `--guest dontsave` no longer reach their dialogs. Changed (fix/w46-e1-merge): evolve_in_place
  `--case creature` and editor_now leave with done; legless_guest `--guest cancel` leaves the unchanged editor with one
  click on the check (BUG-0283's point: no "changes will be lost" for changes nobody made); coop_guest_editor_hold,
  coop_editor_after_swap and coop_leave_avatar leave with the check, coop_long_session tries the cross and then the
  check (lab 20261108-084617: the three PASS). The Cell editors keep their cross.
## Tests of G4: flaky tests made reliable, missing tests written (2026-11-08, fix/w46-g4-tests)
<a id="testing-g4-tests"></a>

* creature_brain_hp (BUG-0689): since BUG-0345 a guest plays the world's species in a world it never played its own in;
  a test that needs the guest's own creature chooses it first (`creations_state.choose_own`, restore at the end), as
  coop_creations.py does.
* creature_kills (BUG-0690): the hunted herbivore runs 20-210 m off before it stops; a bot hunts like a player (one
  click on the animal, then the combat key: the game's walk-and-use, docs/re/creature.md#creature-attack-reach) and
  until the animal is dead, not for a fixed number of keys. A click before every key cancels the game's walk.
  KILLS_OLD_HUNT=1 keeps the old loop. The test prints the NPC's hp@distance trail.
* creature_aggression (BUG-0168): a species is made hostile the way a player does it, by the game's own egg event
  (`coop.social event <species> 7`, ApplyEvent as the egg node calls it); its adult then bites the guest standing next
  to it by itself. AGGR_EVENT=none fails. +0xE7C names the creature an NPC watches, not one it attacks.
* creature_mating (BUG-0177): the mate is the one the drama manager marked (`coop.drama mate`, +0xB58 & 0x10), not any
  hearted family member; a left click on it starts the mating, the game's editor request goes to the vote about 60 s
  later (the CRG_LaidEgg cinematic). MATING_CLICK=other fails.
* The detector ignores gameplay markers (BUG-0489, docs/re/creature.md#creature-gameplay-markers); tools_selftest has
  the case.
* The census prints a puppet's player id (`owner=`) and species_view (party_rejoin_net, vote_net_4p) matches a player's
  puppet by it (BUG-0450), not by the nearest puppet.
* lab_selftest (BUG-0743): a process started in the background has SIGINT ignored, and so has everything it starts; a
  self-test that sends Ctrl+C to a child sets the default handler there first. (A lab started that way cannot be
  stopped with Ctrl+C: use SIGTERM, which the lab handles the same way.) The same holds for any scratch runner: `kill
  -INT` does nothing to a lab started by a queue script, `kill -TERM` stops it cleanly.
* puppet_stops (BUG-0742): a stop walk that gets no closer to the partner goes there by gopos, and the walk goes on
  until it made the stops the check needs (at most WALK_MORE more walks).
* play_creature (BUG-0618): the pack's bites overlap on purpose (the leader holds its first bite up to 8 s until the
  partner hunts the same animal and is near); the hunt log names each player's own bites. Keep the last but one word of
  a hunt_log entry the hit count (main() sums it).
* play_tribe (BUG-0397, BUG-0531): the host's reject count is read before an order's click; no raid or epic with fewer
  than 4 own members.
* campaign_space (BUG-0311, docs/re/civ.md#civ-stage-end): the shortcut takes the last city with Capture's instant
  flag, as a surrender does; by the cinematic path the end of Civ waits for that city's specialty box.

## Coverage tests of G4b (2026-11-08, fix/w46-g4b-coverage)
<a id="testing-g4b-coverage"></a>

* **Fixture `space_free`** (BUG-0181): `space_empire` + the release cheat `cheat spaceCreate` (the tutorial lock
  cMissionManager +0x18 mbMission201Finished = 1) + the interstellar drive again (`spaceCreate` removes it from the
  inventory) + drive upgrade 4, energy 5, the colony tool. The recipe is in BUG-0181; facts in fixtures.py
  (`coop.space tutorial` m201=1). Everything else is `space_empire`'s (6.15): the Story201 mission object stays in
  state 3. `coop.space tutorial [done]` prints the lock (`done`: the Story201 mission completed with SetState(5)).
* `coop_space_free.py` (suite `space_free`, ~55 s): both games zoom out to the galaxy view (the tutorial's galaxy
  caption is confirmed first, `coop_space_jump.settle`), the host clicks the nearest unowned star on its screen
  (`coop.space map project <star>`), its ship's galaxy position reaches the star (`coop.space map roster 0`), the
  guest's game draws the host's tag at the star's point; the guest does the same with another star. Each game checks
  its own mission manager: `FIXTURE=space_empire` fails both travels (the red "Distance", the ships stay home).
* `coop_civ_planner_build.py` (suite `civ_planner_build`, ~65 s, BUG-0189): the player civ of a new Civ game has no
  building designs (the planner tile says "Design a new house!" and does not drag): the test gives both games the
  house design the NPC cities use (`coop.civ bdesign <pol> house <key>`). The guest opens its planner by clicks
  (play_civ.Player), hovers, holds the house tile (123, 385), moves in 30 steps onto a free plot (`coop.civ slots`),
  lets go, closes with the green check. The building shows in the city's list only after the planner closes; the
  planner snaps it into a plot of its choice. Twin `SPORE_FIX_OFF=civ.planner_send`.
* `coop_tribe_healer.py` (suite `tribe_healer`, ~2 min, BUG-0199, found BUG-0745): the host buys the heal tool
  (`coop.tribe buy 9 9 200` + `buy_end`), a non-chief member takes it (`coop.tribe grab`), a guest's member is hurt
  in the host's game (`coop.tribe pincer <id> <id> 56`; `coop.tribe hurt` on the guest only hits the guest's mirror),
  the heal order (`coop.tribe select`, `coop.tribe act 5 <patient>`); ~55 s to full health, then +5 shared food on
  both games. Twin `SPORE_FIX_OFF=tribe.heal_max`.
* `coop_space_store.py` (suite `space_store`, ~2 min, BUG-0199): the guest, then the host, jumps into the system of
  the contacted empire 80001FCC (`space_empire`) and sells one spice by clicks (comm tab 288,914; first answer
  720,725; Trade 420,744; cargo slot 327,760; Sell Item 1063,884; docs/re/space.md#space-npc-store-runtime). The
  other game's shared money rises by the price. Each game has its own store (prices differ, BUG-0747). Twin
  `SPORE_FIX_OFF=res.guest_send` (a new switch: a guest's own money and food changes are not sent; only the guest's
  sale fails). The empire's ship model may be missing in the guest's game (no mirror, sync-check `s missing`):
  allowed for this test with BUG-0424.

## The dash tests judged at the same moment (2026-11-08, fix/w46-g4-dash)
<a id="testing-dash-same-moment"></a>

* `coop_tribe_npc_dash.py` (tribe_npc_dash, creature_npc_dash, BUG-0363): PASS is the p90 of the guest's drawn
  proxies against the host's NPCs at the same moment (`coop.bodyrec`, body_trail.same_moment) within 1.2 m. The old
  window measure (coop_multi.measure) is printed for comparison only: it forgives a copy that is late on the host's
  path (0.25 s late: p90 0.06 m against 1.62 m at the same moment, tools/tests/dash_selftest.py, in make test), so
  it only sees copies off the path.
* The guest records with `coop.bodyrec start diag`: rows `q<id>` are the NPC proxies' interpolation targets of the
  frame before (the frame's drawn proxy is that driving plus the game's update). Lines `split:` (target vs driving)
  and `window ... same moment ...` (each failing window sample at its real frame times) tell where an error comes from.
* cell_new_game (BUG-0293, docs/re/cell.md#cell-eat-gate): a cell eats by the scale difference, not by size: meat at
  0 / 1, plants at 1 (`coop.pool see`'s last column); a probe only swims to food its cell can eat.
* The sync-check's `late` issue (BUG-0379): `coop.diag` shows `sync_late=`; a total is late only when the guest misses
  a host value that stood for over 1 s, a band cell only when it was in the band at the previous check too;
  `coop.fix diag.late_streak off` gives the 0.7.10 compare back.
* creature_npc_dash / tribe_npc_dash (BUG-0363) are judged at the same moment on both games' own positions
  (docs/06-testing.md#testing-dash-same-moment); a window measure forgives a copy at any lag. Their red runs are
  BUG-0753 (one NPC id's states 3-12 m off) until it is fixed.

## The dash probe's order and checks during a world share (2026-11-08, fix/w46-k4-proxy)
<a id="testing-dash-order"></a>

* BUG-0753: `coop.npc dash` writes its animals' positions (set_position) in the host's npc tick. Before the states were
  built that write went to the guests as the NPCs' states, but the host's game keeps it only for the dashing animal, not
  for its mate: creature_npc_dash compared a mate the guest showed 1.2 m beside the dasher with the host's own mate 7-9 m
  away. With `tools.dash_after_send` the write comes after the send (states are the game's positions). A comparison of
  "what the guest shows" with "what the host has" is only fair when the states are the host game's own values.
* BUG-0754, suite `share_sync` (~1.5 min, creature fixture): `coop.diag sync now` also drops a pending recheck, so a test
  that polls it every second never sees a MISMATCH (it needs 2 checks 3 s apart); ask once and let the interval
  (`coop.diag sync 2`) run. `coop.share due` takes the evolution path (the save first), `coop.share <id>` sends at once.
* `coop_tribe_conquer_orders.py` (suite `tribe_conquer_orders`, BUG-0531, ~2 min, fixture tribe): the host forms an
  NPC tribe 45 m off (`coop.tribe npc_tribe 3 45`), a guest's member and one of the host's raid its hut
  (`coop.tribe order <id> 15 <x y z> 1E4DAAE`), the hut's health is cut to 40 once they hit it (`coop.tribe huthp`),
  the test presses nothing on the conquest caption, then each raider gets two walk orders: it must walk 3 m in 10 s
  on both games. SPORE_FIX_OFF=tribe.conquer_caption fails (the caption holds the host's game: `bt=` stands).
  Pitfall: play bots never press a caption's OK; a check on the members after a conquest measures the caption.

## tribe_npc_dash: the frame lag, the corners and the limit (2026-11-08, fix/w46-k4-frame)
<a id="testing-dash-frame"></a>

BUG-0757. What the guest's driving error of the dash is made of (the saved rows, `out/lane<N>/dash/*.json`, decomposed
along and across the host's velocity):
* A guest frame behind: a walked proxy placed on its target this frame is drawn there and read back next frame, so the
  copy's median time offset along the host's path was -0.045 .. -0.074 s at 15 fps (one frame ~0.065 s). `npc.place_now`
  aims it one frame ahead along its velocity: -0.035 .. +0.009 s. The test judges it (`ALONG_MIN` -0.043 s: a thin margin, on reached -0.041 and off -0.045 once each).
* Two proxies of a big species 1.2 m apart are pushed apart by the guest's own game (Tribe fixture 06808ACA: the
  guest's pair 2.6-3.8 m against the host's 1.3-2.8 m): a sideways error of the game's separation, so Tribe's mate runs
  3 m beside (`DASH_OFF`).
* What stays is the zigzag's corners and reversals known a latency and a frame late, an error of time: the limit is
  0.3 s of the dash speed (`P90_S`): Creature 4 m/s 1.2 m as before, Tribe 6.5 m/s 1.95 m. Tried and dropped (no
  effect in A/B runs): a new MoveTo at sharp corners after 0.1 s, the proxies' small lead jumps taken unsmoothed,
  `DASH_WALK_VARIANT=1/2` (place only / teleports).

## The CI runs Python 3.10 (2026-11-08, main)
<a id="testing-ci-python310"></a>
GitHub Actions builds on ubuntu-22.04 with Python 3.10, and `make test` there parses every test script
(test_lint). An f-string that reuses its own quote inside an expression or has a backslash inside `{...}`
is fine on the lab's Python 3.12+ but a SyntaxError on 3.10: the v0.7.11 tag build failed on six such
lines. Put the value in a variable first. Check locally: `uv run --no-project --python 3.10 python -c
"import ast,glob; [ast.parse(open(f).read()) for f in glob.glob('tools/**/*.py', recursive=True)]"`.

## The co-op window in steps by real clicks (2026-11-08, feat/w46-coop-window)
<a id="testing-ui-steps"></a>

* `coop_ui.py` (suite `ui`, smoke, exclusive, ~6 min cold) walks the 0.7.12 window (docs/08-ui.md#ui-window-steps)
  by clicks: it writes the lane's `mods/coop.ini` as at a first start (`name=Player`, no `[ui] name_chosen`) before
  the games start and puts the old file back at the end (also after a failure). Name step on both (Continue on the
  host, Enter on the guest), Host / Join, Host (port, Host), the settings page before the start (a session setting
  switched off by a click: `creature.joint_hunt`), Join (the LAN list, "More >" until the own host is listed; a game of
  another lane is never clicked), world transfer and load, F9 lobby (five columns, the address line, the host-only
  "Ask the players" button), ready, chat, the settings in play (the menu's session setting reached the guest and is
  `locked` and greyed out on both; a click on it changes nothing; the host's live `cell.regen` change shows on the
  guest's page and in its game; every button of the guest is greyed out and its click changes nothing), "Ask the
  players for their reports" (the F4 stub's line), the pause menu's "Report a problem" (the last button, over no other;
  its click writes `SporeCoop-report-*-i<host>.zip`), Leave (the guest is on the Join step), `nosuchhost.invalid`
  (the status names port 47810, the join ends), then a join by `localhost:<port>`. Shots `ui_step_name.png`,
  `ui_step_choose.png`, `ui_step_host.png`, `ui_host_lobby.png`, `ui_settings_menu.png`, `ui_step_join.png`,
  `ui_host_ingame.png`, `ui_guest_ingame.png`, `ui_settings_host_ingame.png`, `ui_settings_guest.png`,
  `ui_pause_report.png`, `ui_join_by_name.png` (out/laneN/shots).
* `coop_ui.Ui.goto(step)` walks the connect steps by clicks (name -> Continue, Back, Host a game / Join a game); tests
  that click `host` or `join` from a closed window use it (`coop_tod_early.py`). A guest that left a session is on the
  Join step already (`coop_ui_status.py`, `coop_lan_dedup.py` need nothing).
* Lanes 6-8 have `name=Player` in their coop.ini: a window opened there by a test that never joined starts on the
  name step (`goto` clicks Continue).
* `coop.uistate color <argb>` is a lane knob (twoinst KNOBS): the colour column's layout shot.
## Find each other: arrows, minimap, colours (2026-11-08, feat/w46-partner-arrows)
<a id="testing-find-partners"></a>

`tools/tests/coop_find_partners.py` (BUG-0764; suite entries `find_partners` ~1 min after the games are up,
`find_partners_tribe|cell|civ|space` ~20 s, `find_icons` (extended: the minimap icon looks)). The arrow is the mod's
own overlay drawing, so the test checks what the guest's screen shows: the arrow's direction against the host's real
position (the host game's own creature, projected by the guest's game, `coop.find project`) and the screenshot's
pixels in the arrow's body in the host's colour (0 pixels with the setting off or in Rivals). The minimap: the game's
own blip list read back (`coop.find map`, a unit direction: compare directions times the radius).
* Pitfalls: a `coop.abilities goto` into the sea leaves the creature camera looking at the water and the HUD hidden
  (the test skips a place where the guest is not ~80 m away and takes the on-screen case from the search); the Tribe
  camera sees 200 m and more (the chief is put 150 m away in four directions until it is off the view); in the Space
  fixture (a star system) the ships stay together (`coop.space shipaway` is reverted by the game: Space gets tag rows,
  no arrow shot). `coop.space away` is another test switch (act as outside Space), not a move.
* Twins: `SPORE_FIX_OFF=find.arrows` / `find.colors` / `find.map` fail (lab 20261108-160354 / -160500 / -160615).
* BUG-0939 (2026-11-11, `find.placed`): `find_partners_tribe` ends with the guest without a place: its pointer pinned
  at 0 0 0 (`coop.npc marker 0 0 0` is exactly the state of a pointer that was never put on the planet: a game whose
  mouse never moved over it, so every lab game unless a test pins or clicks) and its chief dropped
  (`coop.tribe drop_chief 1`; the fixture's guest has one adult, no new chief). The host must have no `coop.find`
  row, no label and no blip for it, and all of them again once the pointer is pinned on the planet. Twin
  `SPORE_FIX_OFF=find.placed` fails (lab 20261111-111249: an arrow to 0 0 0, 525 m); PASS lab 20261111-111141. A wait
  for "a row exists" after moving a pointer returns the stale row: wait for the row at the new place.
* Two lab runs started on overlapping lanes (`--lanes 10 --skip 1..8` while a `--lane 9` run played) took the busy
  lane 9 and killed its games: run the tests of one branch in one lab command.
## Space: a guest's ship against its path, the NPC store compared (2026-11-08, fix/w46-b1-space)
<a id="testing-space-guest-path-store"></a>

* `coop_space_fast_sync_guest.py` (suite `space_fast_sync_guest`, cold, `space`, ~6 min, BUG-0758): the mirror of
  space_fast_sync for a guest's own ship: SPORE_NET with spikes and SPORE_FPS host:12 unless set, the GUEST flies
  full-speed pulses that turn back at once while the host asks for a check (`coop.diag sync now`) in the turn, then
  its ship is disabled at full speed with checks right after. Checks: no p1 MISMATCH; any p1 difference that lies on
  the guest's received path is none (`sync.own_path_guests`); the forced shift on the guest's digest is a MISMATCH.
  In 4 runs no p1 difference came at all (docs/re/space.md#space-guest-ship-path): the test is a guard that the path
  check never hides a real offset, not a reproduction.
* Pitfall: a second disable within the 60 s cooldown destroys the ship (hp 0, the death cinematic) instead.
* `coop_space_store.py` (suite `space_store`) also compares the NPC stores (BUG-0747): `coop.space stores` lists this
  game's stores (`store planet <PlanetID> wants <key> <price> x3`); every store both games made must want the same
  spices at the same prices. The two "the store paid" prices alone are weak: an unwanted spice is 5% of the value in
  every store (both 281 with the fix off in lab 20261108-145056).
* `coop_space_terra_tool.py` (suite `space_terra_tool`, cold, `space_free`, ~2 min, BUG-0749): both on planet
  01460035, the host gets an Atmosphere Generator (`coop.space tool add 0x931426A0`), opens the atmosphere tab (W-266
  on the tab row, which is at H-151 or H-51 by `Player.palette_open()`), clicks the tool's slot (1014, 1011) and the
  ground; the host's planet record (`coop.space planet` b0/b8) and the guest's must both rise and stay close. The old
  check in coop_space_play.py (`terra_got >= 1`) passed while the guest's planet never changed.
* `coop_space_planner_build.py` (suite `space_planner_build`, cold, `space_empire`, ~3 min, BUG-0751): both land on
  00460035, the guest flies over the nearest city, both games destroy one house of it (`coop.civ unbuild`, test
  setup: every plot of the fixture's cities is taken), the guest clicks the city (planner), drags the house tile onto
  the free plot and closes; the host's city must get the house and the shared money fall by the price on both. The
  flight toward the city is printed, not checked (`coop.space allies cities` sometimes lists nothing while flying);
  the click that opens the planner is the check.
* `coop_space_npc_mission.py` (suite `space_npc_mission`, cold, `space_free`, ~4 min, BUG-0750): the guest jumps to
  80001FCC (0046102D), asks for missions by clicks, the Galactic Adventures intro it gets is completed by `coop.space
  allies missions done` (else every empire offers it again), then at 80001F53 (00460038) it gets a regular mission
  (478C8F3D, reward 30,000), accepts it by clicks and completes it by the same command; the host's shared money must
  rise by the reward. Pitfall: a declined offer puts that empire's planet on cooldown ("Check us later") for the
  session; the test never declines before the regular offer.
## Tribe tests of B1 (2026-11-08, fix/w46-b1-tribe)
<a id="testing-tribe-b1"></a>

* `tribe_copy_marker` (coop_tribe_copy_marker.py, BUG-0741, cold, ~1 min): both games' tribe spawn markers
  (`coop.tribe markers`, now with `markers_used=`), the host's controller forms its next tribes (`coop.tribe form` with
  `coop.fix tribe.form_pace off` on the host: the party's food holds it otherwise; one call can form two tribes in a
  second); the guest must have a copy of each and no marker where the host used one. `SPORE_FIX_OFF=tribe.copy_marker`
  fails.
* `tribe_fruit_order` (coop_tribe_fruit_order.py, BUG-0744, cold, ~1 min): the guest selects its member and orders a
  gather on its own fruit (`coop.tribe fruit <x y z>`, the DoActionForObjects of a right-click) right after the host's
  game lost every fruit there (`coop.tribe unfruit <x y z> <r>`); the host must take it (a tree instead) and the guest
  see its member walk there. `SPORE_FIX_OFF=tribe.fruit_order` fails.
* `tribe_mirror_jump` (coop_tribe_mirror_jump.py, BUG-0759, warm, ~1 min): a host member put 11.5 m away with its
  velocity field held at 120 m/s (`coop.tribe setvel <id> <vx vy vz> <s>`, host); the guest's mirror must stay within
  3 m. A regression test without a twin (BUG-0759 was not reproduced). `coop.tribe sethp <id> <hp>` (host) hurts a
  member (a member at full health leaves the sleep node at once).
* `tribe_conquer_orders` (BUG-0761): the hut has fallen at the game's state 2 (`coop.tribe huthp` prints `exact=`,
  `state=`, `last=`), not at a printed 0 (0.25-0.5 left stood); stalled raiders get the raid order again. Pitfall: do not
  add a wait between the fall and the cinematic wait, the cinematic (8 s, closed by tribe.conquer_caption) plays 0-4 s
  after the fall.
* `tribe_duet` (coop_tribe_duet.py, BUG-0748, cold, ~2 min): social mode, instrument holders, a right-click on a member of the NPC village (CitizenAction 26); `SPORE_FIX_OFF=tribe.duet` fails. Tools: `coop.tribe duet` (the performers in node 0xB46E8803), `coop.tribe act_obj <action>
  <noun> <x y z>`, `coop.fix tribe.duet off`; instruments for both players' members: `coop.tribe buy <type> 9 <deg>` +
  `buy_end` and `grab` on the host (docs/re/tribe.md#tribe-duet-test).
* Cell: `coop.pool swallow <key> [kind]` (BUG-0746, cell_ko_food).

## The session report test (2026-11-08, feat/w46-session-report)
<a id="testing-session-report"></a>

`tools/tests/coop_session_report.py` (suite `session_report`, multi / extended, ~8 min, one lane: four games through
party.py) checks 0.7.12 F4 (BUG-0767, docs/REPORTING.md#reporting-session) by real clicks: the host clicks
`askreports` or `report` in its window, each guest's game opens its own window with the question (`rask`, `rsend`,
`rnosend` in `coop.uistate`) and the test clicks Send or Don't send. Rounds: A every guest sends; B (the host's Report a
problem) Bob says no, Carol `coop.sreport test big`, Dave `test badname`; C Bob `test junk`, Carol `test overrun`, Dave
sends; D the guests leave and the host's report alone. It reads the host's `mods\logs\SporeCoop-session-report-*.zip`
from the lane's game folder with Python's zipfile: exactly the expected entries, no CRC error, every `Guest-*.zip` /
`Host-*.zip` byte for byte the zip that player's game wrote (`SporeCoop-report-*-i<instance>.zip`; the four games of a
lane share one `mods\logs`, the instance suffix tells them apart), SESSION.txt with each guest's state and no address,
no `*.part` left. The test makes `report-*.txt` files on purpose (`reports=True`): it checks itself that no `crash-*`
file appeared and every game still answers. `SPORE_FIX_OFF=core.session_report` fails (no guest is asked).
## Counting the game's destroys of one object (2026-11-10, fix/w47-proxy-destroy)
<a id="testing-destroy-count"></a>

`coop.npc gamekill <id>` (guest, BUG-0850) destroys proxy `<id>`'s creature with the game's own
`cGameNounManager::DestroyInstance` (no bookkeeping of ours, `game::destroy_untracked`), then drops the proxy in the
same call (as a despawn or the stale drop before the next npc tick) and prints `destroyed_by_game=<0|1>
destroy_calls=<n>`: gamefixes' DestroyInstance hook (the one hook of the function, BUG-0623) counts the calls for that
object (`gamefixes::count_destroys(obj)` / `destroys_counted()`). A double destroy within one frame did not fault the
lab's games (3 + 3 objects, creature and tribe fixtures): the test asserts the count, not a crash.
`coop_npc_destroy_once.py` (`npc_destroy_once`, `npc_destroy_once_tribe`): SPORE_FIX_OFF=npc.destroy_once fails with 2.
The bug was an `else` with two statements and no braces; llvm-mingw's `-Wall` does not include
`-Wmisleading-indentation`, so the build never warned. The Makefile's COMMON flags (coop.dll, sporekit.dll, the
loader) have `-Werror=misleading-indentation` now: on 2026-11-10 this line was its only hit in the tree.

## The session report across session ends, busy guests, slow disks (2026-11-10, fix/w47-b2)
<a id="testing-sreport-leave"></a>

`tools/tests/coop_sreport_leave.py` (suite `sreport_leave`, two games, Cell, ~4 min; BUG-0770, BUG-0783, BUG-0780;
docs/REPORTING.md#reporting-session). A: the guest's upload hangs (`coop.sreport test stall`), the host gives the
round up after 5 s (`coop.sreport stallwait 5`) and asks again: the guest's report arrives within 25 s. B: the guest
leaves while its upload hangs and joins again: no "sending", no old question. C: the host leaves while asking: no
round left, hosting again its Ask is not "Already asking". D: the guest leaves the host whose settings table it has
and joins a host that sends none (`coop.settingsin 0`): its own values again. E: a slow disk (`coop.sreport
writedelay 3000`): every console answer of the host under 1 s while the zip is written. Twins:
`SPORE_FIX_OFF=core.sreport_reask` fails A, `core.session_state_end` fails B and D, `core.sreport_write_worker` fails E.
Pitfall: a test that leaves the co-op window open (a guest's window opens by itself for the host's question) made
frames_loop's F9 check fail on warm games (BUG-0898): `warm_reset` now closes the window on both games
(`coop.uistate 0`), and frames_loop presses F9 on a window it closed itself.
## Space tool tests: sculpting, colouring, terraforming alone (2026-11-10, fix/w47-b2-space)
<a id="testing-space-sculpt"></a>

* `coop_space_sculpt_tool.py` (BUG-0763, ~3 min on one lane) and `coop_space_terra_elsewhere.py` (BUG-0883, ~2.5 min):
  palette coordinates in docs/re/space.md#space-sculpt-colour; `coop.space sculpt` shows the relay counters, the last
  sculpting spot (`last=`) and the active terrain's colours; `coop.space planet <PlanetID>` reads a planet record by id
  (also while the ship is elsewhere).
* Pitfall: `Player.land_retry(PLANET)` once ended on another planet of the system (place 0x40460035 instead of
  0x41460035, lab 20261110-185942); check the place, not only `ctx() == 'planet'`.
## Key frames and the review by eye (2026-11-10, feat/w47-visual)
<a id="testing-key-frames"></a>

Most checks read the game's state through the console; a bug that is only visible (a wrong model or paint, a body
left where an egg was, a frozen pose, a shifted window, an object in the air) passes them. Key frames make the lab
look at the screens too, at a few chosen moments.

* `twoinst.keyframe(tag, note, players=None, kind='key', extra=None)` shoots every game of the test at the same
  moment (one thread and one console connection each), stores a 960 px JPEG per game in
  `out/lab/<run>/frames/<test>/<nn>_<tag>_<role>.jpg` and one line in that folder's `manifest.jsonl` (test, number,
  tag, the note = what should be visible, kind, time, stage, each game's file, `game.mode` and `coop.avatar`
  position). `players` is `{role: Console}`, default the host and guest of the last `twoinst.start()`; the campaign
  passes `host-Alice`, `guest-Bob`, ... (`kind='phase'`). A key frame never fails a test (a game that does not
  answer gets `ok: false`). The lab passes `SPORE_LAB_RUN` (the run folder) and `SPORE_LAB_TEST` (the test name)
  to every test; a test started by hand writes into `out/[laneN/]frames/manual/<script>/`. Each frame costs ~0.3 s
  per game and ~60-120 KB.
* Where they are (2-3 per test, only at moments where looks matter): `play_cell|creature|tribe|civ|space` (start,
  half time, end), the campaign (every phase end, all four players, `phase_frame()`), `nest_species`,
  `tribe_portraits`, `creature_brain_hp`, `civ_host_design`, `space_shots`, `find_partners` (tag and arrow of each
  stage), `one_creature`, `tribe_conquer_orders`, `cell_levelup_view`, `same_view` (kind `sameview`, see
  [the same view](#testing-same-view)). A new key frame needs a note that says what a reviewer should see.
* `tools/frames_review.py <run> [--max 80] [--test a,b] [--kind sameview]` (a run id, a run folder, or a
  frames folder such as `out/lane6/frames/manual`) builds the contact sheets: per key frame
  one JPEG with the games side by side (host first; 720 px tiles, 480 px with more than two games) under a label
  (test, number, tag, kind, stage, the note, each game's mode and position, "NO SHOT" for a game without a frame),
  in `out/lab/<run>/frames/sheets/`, with `index.html` and `sheets.md` (one line per sheet: its path and note). At
  most `--max` sheets: every `sameview` frame, then the others spread over the tests (each test's first and last
  frame first). Needs Pillow (the lab has it, the CI installs it); without it the tool says so and exits 2.
  `tools/tests/visual_selftest.py` (make test) checks the names, the cap and the sheets on a fake run.

### The review checklist

The reviewer (an agent with an image reader, or a person) opens the sheets of `sheets.md` one by one and compares
the two screens with each other and with the note. Per stage:

* **Every stage**: no black screen, no loading screen or galaxy menu where the label says play; no white squares
  (missing textures or portraits); UI panels where they belong (HUD, the co-op status, the tribe or Civ panel, the
  Space palette), none cut off or doubled; name tags over the partner and, when the partner is off screen, its arrow
  at the edge in its colour; no error text, no stuck caption or modal box the test did not expect.
* **Cell**: the same cells with the same parts and colours on both screens around the same place; no cell drawn at
  a wrong scale after a level change; no frozen cell among moving ones.
* **Creature**: the same species, models and paints on both screens (the host's creation, not the guest's of the
  same key; the guest's own creature where it plays one); nobody under the ground or floating; no body or egg left
  where a live creature should be, no duplicate of a creature; no T-pose or frozen pose; nests and eggs on the
  ground.
* **Tribe**: the same huts, members and tools on both; members on the ground (none in the air or sunk), no body
  left standing; the roster with portraits (no white squares); the raided hut down on both.
* **Civilization**: vehicles and buildings with their real models (no default cube, no other player's design), land
  vehicles on the ground, the same cities on both.
* **Space**: the partner's ship drawn with its model where the host has it, beams on both screens in a fight, the
  planet or the system as the mode says.
* **sameview sheets**: the two tiles show the same scene from the same camera: the same creatures at the same
  places in the picture with the same looks (the counts of the automatic check are in the label).

How to report a finding: a ticket (`tools/tickets.py new`, kind `bug`) with what is wrong on which screen, the two
sheet paths (`out/lab/<run>/frames/sheets/<sheet>.jpg`) and the frame files, the test and the run id; a finding
that a test should catch by itself also names the check it lacks. A sheet that cannot be judged (both screens the
same loading screen, a camera in a wall) is no finding: say so in the review notes.

**The final check of every release runs this step** ([the release rule](#testing-release-rule), item 5): the run of
the final check (play_* of all stages, the campaign tests, the feature tests above, `ui_golden`, `same_view`) is
reviewed by its sheets, at most ~80, and the review's findings are tickets before the tag.

## The same view on both games (2026-11-10, feat/w47-visual)
<a id="testing-same-view"></a>

An experiment of the visual tests: both games' cameras at the same place, so their screenshots can be compared side
by side and the creatures in them counted.

* `coop.view set <ex ey ez> <tx ty tz> [fov] [ux uy uz]` (test command, mods/coop/test_view.cpp): the main viewer at
  the eye, looking at the target, `fov` the vertical angle in degrees (default: the game's own), up the planet's
  (away from the centre at the eye) unless given; `coop.view off` gives the camera back to the game (and its view
  window); `coop.view` prints the state and the viewer's real place. It hooks `cCameraManager::Update` at the first
  `set` (passes through while off) and sets the transform after the game's camera ran, every frame
  ([how](re/graphics.md#graphics-fixed-camera)). A lane knob (twoinst KNOBS): a test that set it starts the next one
  cold.
* `coop.census creatures`: the creature rows in any mode, the citizens (tribe members, noun 0x18EB4B7) too.
* `tools/tests/coop_same_view.py` (suites `same_view`, `same_view_tribe`; ~1.5 min after the games are up): waits
  until both games draw (a shot's mean brightness over 25), then from 25 m round the players' place (Creature: the
  middle of the two creatures; Tribe: the host's player tribe) and 8 m up, in 4 directions, fov 50: `coop.view set`
  on both, a key frame of kind `sameview` (the sheets of [key frames](#testing-key-frames) show both screens and the
  check's line), and the automatic check: each game's census rows projected with its own camera (`coop.cam`, the
  same formula as SporeKit's world_to_screen, tools/tests/sameview.py) within 70 m and on the screen, matched by
  species key (a dead one apart) within 120 px; at least 75 % of the bigger list must match. A player's own creation
  has another key in its own game ('mine creature' of `coop.creations`) than in the session: `sameview.aliases`
  reads it as the session's. At the end both cameras must be back (the viewer away from the last fixed eye).
* Twin: `SAMEVIEW_SHIFT=10` moves the guest's camera 10 m sideways: 0 of 7 matched, FAIL (lane 6, 2026-11-10).
* Pass on lane 6 (by hand): Creature 7/7, 8/8, 7/7, 7/7 matched; Tribe 3/3 in each view. The look itself (models,
  paints, poses) is left to the review by eye.
* First review (lab 20261110-201619, 14 sheets): Tribe: the guest's copy of the host's chief lacks its staff
  (BUG-0906), a partner tag over empty ground on the guest (BUG-0907); Creature: the host draws a tall green light
  over the guest's creature that the guest's game does not show (the pack's regen effect, seen once, no ticket yet).
* Review of the 0.7.12 final check (lab 20261111-044257, 54 sheets): the same-view pairs of Creature and Tribe agree
  (the same creatures, paints, tags, minimaps; the staff is in the hand on both, BUG-0906 / 0907 / 0912 hold); the
  guest's copy of the chief still holds the staff upright while the host's swings it (BUG-0914, views 2 to 4 of
  same_view_tribe). New: BUG-0920 (creature.mode host: the guest's screen black), BUG-0921 (white squares in the guests'
  roster in the campaigns), BUG-0922 (the host in the game-over caption at the end of play_tribe), BUG-0923 (the join
  notice twice), BUG-0924 (key frames shot in editors, cinematics, a pause menu). The green light column of the first
  review was not seen again (the regen crosses are on both screens).
* Review of the second 0.7.12 final check (lab 20261111-090547, 57 sheets, plan/w47-frames2): BUG-0920 holds (one_creature
  `evolved`: the guest has the world and the HUD), BUG-0921 holds (campaign, campaign_ct and campaign_tribe: portraits in
  every guest's roster), BUG-0923 holds (one "Bob appeared in the world"). BUG-0922 not seen (the host plays at the end
  of play_tribe), BUG-0929 and BUG-0914 still there. New: BUG-0935 (the guest's roster cards red with empty health
  bars), BUG-0936 (members at rest in other poses on the two games, 3 of 7 Tribe pairs), BUG-0937 (the guest's HUD
  portrait stale after a creature change), BUG-0938 (the galaxy menu's logo over Civ play on one guest), BUG-0939 (an
  arrow "Dave 504 m" to the planet's centre). To read a roster, crop x 915..960 of the frame and enlarge 4-5 times: the
  480 px tiles of the 4-player sheets do not show it.
* Review of the third 0.7.12 final check (lab 20261111-151535, 60 sheets, plan/w47-frames3): BUG-0920 holds (one_creature
  `evolved`: the guest has the world and the HUD), BUG-0921 holds (no white square in any roster of campaign, campaign_ct,
  campaign_tribe, roster_portraits, tribe_portraits, play_tribe), BUG-0923 holds (one "appeared" notice at every start),
  BUG-0939 holds (no arrow to the planet's centre after Creature -> Tribe; find_partners_tribe: no arrow, no name). Seen
  again: BUG-0935 (campaign play-tribe, play_tribe end), BUG-0937, BUG-0929, BUG-0914 / BUG-0936, BUG-0924 (advance-cell
  x3, find_partners creature_arrow, play_cell start, play_tribe start and mid, play_civ start's money). Not seen:
  BUG-0922, BUG-0938. New: BUG-0948 (the host's tag over empty grass on the guest, play_creature mid), BUG-0949 (arrow
  labels and tags over each other and over the HUD). creature_kills has no key frames.
* Review of the 0.7.16 final check (lab 20261122-194210 on 5376d388, 80 sheets plus 35 frame pairs of the own-species
  and editor tests the 80 left out: civ_role_row, dna_own*, own_editor_*, late_species*, civ_guest_editors,
  civ_own_designs, species_line, tribe_species_probe, space_own_ship_key, cell_kin_species, nest_species;
  fix/w66-frames): the own species hold on both games in every stage (guest members in Tribe, the Civ citizens of the
  guest's city painted, the guest's vehicle and houses, the ship); new: BUG-1456 (Civ city decorations differ per game),
  BUG-1457 (after a capture the guest's city citizens at other places on the guest), BUG-1458 (BUG-1072 again: the
  chief in the same animation stands another way), BUG-1459 (unjudgeable frames: baby views behind the hut, an NPC offer
  over line_stages_outfit, species_line next_session before the guest's swap). Seen again: BUG-1450 (tribe_held_item
  after the rejoin: the host's chief labelled "Bob's chief"), BUG-1231 (Civ citizens' poses differ, e.g. lying on the
  host and standing on the guest in line_stages_editors 09). space_captain failed without key frames.
* Not done: Cell (no planet: the camera is the cell camera, docs/re/cell.md#cell-camera), Civ and Space (other
  cameras, other census rows).

## Golden images of the co-op window (2026-11-10, feat/w47-visual)
<a id="testing-ui-golden"></a>

`tools/tests/coop_ui_golden.py` (suite `ui_golden`, full, ~2 min, cold, any lane; lane 3 in the batches) brings each
step of the co-op window up by real clicks in a fixed state and compares the window with a stored picture:

* State: a first start (coop_ui.first_start_ini, the old coop.ini put back), English (`coop.uistate lang en`), the
  names Alice / Bob, the host pink and the guest green (`coop.find color`), the default session settings, the `space`
  fixture (so the lobby has its Space page). The guest joins by the typed address (the LAN list holds other lanes'
  games), the host loads its game with `coop.load`.
* Steps (12): `name`, `choose`, `host_step`, `lobby_menu`, `settings_menu`, `join_step` (guest), `ingame_host`,
  `ingame_guest` (F9 in Space), `settings_host`, `settings_guest`, `space_host`, `pause_report` (the pause menu's
  buttons with "Report a problem").
* Each step: the pointer is moved off the window (no hover highlight), a full-size `shot`, the window's rect from
  `coop.uistate` (`window x1 y1 x2 y2 vis`, new) cropped and halved (380x330), compared with
  `tools/tests/golden/<step>.png` (RGB PNG, 15-55 KB, ~500 KB for all). Masked: a 3 px border (the game shows through
  the frame's edge) and the texts that vary between runs, by their rects in `coop.uistate`: `area <name> x1 y1 x2 y2
  vis` lines (new: session, hostaddr, version, lanhdr, statusline, world, creationline, setline, meline, hosthint,
  ping0-3, chatline0-4) and named controls (port, address, lan0-2, lanmore). The per-step list is `VARY` in the test.
* Tolerance (tools/tests/golden.py): both pictures blurred by one pixel; a pixel differs when a channel differs by
  more than 48; a step fails when more than 0.1 % of the unmasked pixels differ (`pause_report` 0.6 %: the game's menu
  is translucent) or one 12x12 block is more than 35 % different. Lab noise: up to 0.05 % (the close button's corner),
  the pause menu 0.19 %. A failure prints the differing region in screen pixels and writes `<step>_diff.png` (the
  crop, the reference, the differences in red with the masks in blue) next to the crops in
  `out/lab/<run>/frames/ui_golden/golden/`.
* **Updating the references on purpose** (a changed layout): `SPORE_LANE=3 python3 tools/tests/coop_ui_golden.py
  --update` (also `--only name,choose`), then look at every new `tools/tests/golden/*.png` before the commit and name
  the reason in the commit message. They are made on the lab's 1440x1080 games; another resolution or language does
  not compare.
* Twins (test switch `coop.uistate nudge <control> <dx> <dy>` / `hide <control>` / `nudge off`, applied after every
  refresh of the window; a lane knob): `UI_GOLDEN_TWIN="nudge gohost 4 0"` (Host a game 4 px to the right) fails
  `choose`; `UI_GOLDEN_TWIN="hide ready"` fails `lobby_menu`, `ingame_host`, `ingame_guest` (1.4 % each; lab 20261110-200801). Pass: 20261110-201216 (0 differing pixels in every step); nudge FAIL: 20261110-201357 (choose 0.17 %, the region the Host button).
* Pitfalls: a palette PNG (256 colours) turned the host's pink swatch grey and moved other pixels by up to 99 levels:
  references are RGB. A reference made before the colour picks arrived holds other swatches: the test waits for and
  checks the colours before the in-game steps.
* (2026-11-10, docs/w47-readme-0712) `--update` paints the masked regions of each reference flat (`golden.save_ref(...,
  blank=masks)`, colour `golden.BLANK`): the varying texts (the PC's LAN addresses, the lane's port, pings) never
  reach the files in git; compare() skips those regions anyway. The references were made anew on lane 2 with the
  layout of BUG-0904/0905/0908/0909 (glyph-width label fitting, Stage column at 362, "Settings (N)"): PASS lab
  20261110-210841, twin `UI_GOLDEN_TWIN="nudge gohost 4 0"` FAIL lab 20261110-211023 (choose: 0.17 %).

## Space colony buildings and sculpts while away (2026-11-10, fix/w47-colony)
<a id="testing-space-colony-keep"></a>

* `space_planner_miss` (coop_space_planner_build.py --miss, BUG-0902, cold, `space_empire`, ~3.5 min): the guest's
  planner opened by a click, the house tile dropped on a taken plot (`coop.civ slots` lists `busy` plots): the guest's
  planner adds the building and takes it away (no money); the test asserts it did run (`space_planner: sent=` or
  `dropped=` up) and the host's city stays at 5 houses. `SPORE_FIX_OFF=civ.space_planner_closed` fails.
* `space_city_keep` (coop_space_city_keep.py, BUG-0901, cold, `space_empire`, ~3 min): in both games one house
  destroyed and a factory built there by the mod (`coop.civ sbuild s<i> house|factory|fun`: build_in_city plus the
  city data write of space_build_here), both ships take off and land: each city must still have the factory. A
  factory, so the house the game puts back in that plot (the city is made from its data) cannot pass for it.
  `SPORE_FIX_OFF=civ.space_city_data` fails.
* `space_sculpt_away` (coop_space_sculpt_tool.py --away, BUG-0900, cold, `space_free`, ~4 min): the guest takes off
  before the host's two raises and a colour, lands again: terrain at 6 points around the spot and colours must be the
  host's. `SPORE_FIX_OFF=space.sculpt_hold` fails (14 m apart).
* Pitfall: the planner click on a colony city sometimes misses because the ship drifted off the city (349 m, lab
  20261110-200709): planner_buy now flies over the city again before each further click.

## Tribe looks: what the members hold, where the names stand (2026-11-10, fix/w47-tribe-looks)
<a id="testing-tribe-looks"></a>

Both tests are `tools/tests/coop_tribe_looks.py` (fixture `tribe`); their bugs were found by eye in the key frames
([key frames](#testing-key-frames)), the game state the older tests read (the tool type, the leader) was right.

* `tribe_held_item` (`--part item`, BUG-0906, cold, ~1.5 min): for every member both games have, the guest's
  handheld item and hand model are the host's (`coop.tribe` rows: `item=` the game's mCurrentHandheldItem +0xFFC,
  `model=` 1 when the hand's attachment record has a model, docs/re/tribe.md#tribe-held-item; the host is read before
  and after the guest and a member whose item changed in between is read again); the host's chief holds the staff
  (item 17) with a model on both, and the guest's copy has it in the resting grip for 8 s (`hold=0`: no started
  kind 5 modifier, docs/re/tribe.md#tribe-held-item; with `hold=1` the staff sticks out forward, which the item and
  the model cannot tell and the first sheets showed); a key frame of kind `sameview` 14 m from the chief; the guest leaves and joins
  again and the same is checked (there the host's chief may be away with the staff put away in the host's own game:
  then its hand is compared as every member's). `SPORE_FIX_OFF=tribe.held_item` fails (the chief's copy item 0 model
  0, lab 20261110-214355); pass lab 20261110-214352, 20261110-215928.
* `tribe_name_tags` (`--part tags`, BUG-0907, warm, ~1 min): each game's pointer pinned on the ground 9 m from the
  members (`coop.npc marker`), both cameras at the same place (`coop.view set`); every label of `coop.find labels`
  (new: the name labels of the last overlay pass with their screen points) that names the partner must be within 60
  px of one of the partner's members: the HOST's position of it raised by the tag's 2.6 m and projected by that
  game's own camera (`coop.find project`); the partner's chief has a label; a key frame of kind `sameview`.
  `SPORE_FIX_OFF=tribe.pointer_tag` fails (the name at the pointer 407-483 px from every member, lab
  20261110-210554). With the fix the labels are 1-3 px from the projected points.
* `tribe_tools` now also checks that the weapon a guest's member took is in its hand on both screens (item and model
  the same, a key frame `weapon`) (the frame is taken with the game's own camera, too far to judge the weapon by eye): its old check read only the tool type, which the game does not draw.
* `tribe_held_item` also compares the held models' scale (`iscale=` of `coop.tribe`, BUG-0912): every member's within
  5 %, the chief's staff within 3 %; `SPORE_FIX_OFF=tribe.item_scale` fails (guest 2.845, host 2.188, lab
  20261110-221944). `tribe_chief_removed` (BUG-0911) checks the 1.3x ratio on the host only and compares the guest's
  chief sizes with the host's game: a guest's `chief_scale=` ratio is its own bookkeeping.
* Test commands: `coop.tribe hand <id>` (item, model, hold, scale), `hand <id> <item>` (the hand emptied and the
  game's attach again: on a standing member the item is then badly held, also on the host), `hand <id> end` (ends
  the kind 5 modifier: the resting grip).
* Pitfalls: the host's members have nothing in the hand at times in the host's own game (the chief away from the
  village: item 0 for more than 30 s): compare the two games, do not expect a staff at every moment. `model=` is -1
  for a member without an animated body (+0xB54 null: cleaned up).
* The review by eye stays the judge of the look: the two tests print what the game attached, the sheets show it.
## The play bots' two chronic checks: the pack's joint hits, who the Cell hunters hunt (2026-11-10, fix/w47-play-bots)
<a id="testing-w47-play-bots"></a>

Both were faults of the tests, not of the mod (BUG-0618 third round, BUG-0910); neither limit was loosened.

* **play_creature "joint hunts happened (+0 joint hits)"** (BUG-0618). A joint hit needs both players' bites on one
  animal within 6 s (teamplay.cpp); the fixture's animals have 6 hp and a bite takes 1 every 1.7 s, so the second
  player must bite inside the 10 s the first one needs alone. Three things kept the second bot from biting
  (docs/re/creature.md#creature-combat-click-target, #creature-walk-and-use-blocked):
  1. A click picks the creature under the cursor: the partner's creature standing at the prey (ability status 12,
     the key does nothing) or a herd mate, and a click that hits nothing keeps the old target. The bot took any
     target for its animal (`wrong_target` 249-953 looks per player and run): it stood at the partner "recharging"
     or bit the neighbour. Now it compares the game's target (`coop.abilities reach`: `target <ptr>`) with the
     animal's creature in its own game (host: `coop.npc list` `#<id> <ptr>`, guest: `ptr=` of its proxy), clicks
     higher on the body after a miss (`CLICK_UP`), and turns the camera or steps aside after six misses.
  2. The game's walk-and-use stops about 2 m short where the partner's creature stands in the way, and further key
     presses do nothing (BUG-0913, open: a player has the same problem). The bot pressed the key again every 2.5 s
     until its hunt timed out; now it walks to one side (a click on the ground beside the animal) and presses again.
  3. The walk-and-use bites once on arrival; after it whoever is in reach first waits (14 s at most while the
     partner hunts the same animal, 5 s as a leader without a partner) until the partner is in reach too
     (`Shared.in_reach`), then both bite. Before only the leader waited, and only before its first key press.
  Also: a hunt ends as `died` when the "You were killed" caption is up (it waited out its 35 s before).
  `--old-target` (or `SPORE_PLAY_OLD_TARGET=1`): the bot of 0.7.11.
* Diagnostics kept: every hit the joint table counts is in the host's game log (`team: hit <npc ptr> by player <n>
  dmg .. hp ..[ joint]`), and play_creature prints a trace per hunt (`hunt trace`: seconds into the hunt and `c` a
  click that picked the animal, `cx` another creature, `c-` nothing, `X<gap>` the game's target is another creature,
  `W<gap>` a walk-and-use key, `S<gap>` a step to the side, `h` waiting for the partner, `B<gap>` a bite key in
  reach, `s<status>` not ready: 8 recharging, 12 the target may not be attacked).
* play_creature runs (10 min each, lanes 9 / 10, 2026-11-10). The bot of 0.7.11: +0 joint hits in 4 of 10 runs of the
  day (fix/w47-proxy-destroy 20261110-175415, rel/0.7.12 20261110-200504, feat/w47-visual 20261110-201619, this
  branch 20261110-210848 #2; the passes +2, +3, +4, +7, +8, +21), 4 of 17 since the 0.7.11 fix. The new bot: 7 of 7,
  +29, +66, +42 (20261110-220532 #1-#3) and +43, +19, +37, +24 (20261110-223754 #1-#4) joint hits; 8-13 kills by
  both a run. A first version without the step to the side failed with +0 (20261110-214123 #1).
* **play_cell "the host's NPCs hunt the guest too"** (BUG-0910) compared chase samples of the two players over
  the bots' random paths (guest >= a third of the host's unless it was in reach a third as often). Over 45 lab runs
  the host's NPCs chased the two players alike (host 24916 samples, guest 24165; in reach as prey 3225 / 3420), but
  single runs went from 25 / 416 to 1269 / 339: a pack that follows one player makes hundreds of samples, so 5 of
  45 runs failed (and one would have failed the mirrored check). The check is now a controlled trial after the play
  (`hunt_trial`, docs/re/cell.md#cell-hunt-trial): each player in turn is put 0.6 of the prey range from a hunter
  of the host's game that hunts no player (`coop.pool prey 80 hunters`, `coop.pool swimto c<key> tp <m>`), the
  other player outside the range, and that hunter's chase target in the host's game must become the player's cell
  (0.2-2 s; 8 s and 5 hunters at most). The host's turn shows that the trial works: the check fails when the host
  is chased and the guest is not. Without a hunter for a trial (a level without hunters) it falls back on the play:
  the guest was some hunter's chase target, or was hardly ever in reach as prey. The play's numbers are still
  printed, now with `hunted=` (in the prey range, prey, and the chase target at that moment).
  `SPORE_CELL_HUNT_RATIO=1` adds the old ratio check. The puppet's level follow got its twin switch
  `cell.puppet_level` (it had none): off, the trial fails.
* play_cell runs (10 min each, lane 10, 2026-11-10). The old ratio check: 5 of 45 runs failed. The trial: the check
  passed in 10 of 10 runs (20261110-214743 #1-#3, 20261110-222127 #1-#4, 20261110-231644 #1-#3; 1-3 hunters tried
  for the guest, the chase 0.2-0.4 s after the move) and fails with `SPORE_FIX_OFF=cell.puppet_level`
  (20261110-230511: the guest 0 of 5 hunters, the host 1 of 1), a run in which the old ratio check would have passed
  (chase samples host 380, guest 161: the guest is chased through other paths too, species alerts and reactions).
  Repeating found two more faults of the test, each failed one of those runs and is fixed: a warm run (`--repeat`
  reuses the games) read the games' counters of the runs before ("the guest reports only what it ate": 183 = 57 +
  70 + 56 in the third run, 20261110-214743 #3; now this run's share), and the end food check read a moving total
  once (210 / 204, 20261110-222127 #1; now it waits 3 x 1.2 s like the measures do). The 6 runs after that all pass.
* Pitfalls: `tools/lab.py run` started with `nohup ... &` ignores SIGINT (use SIGTERM to stop it). A test's script is
  read when the test starts and the lane's DLL is deployed then too: editing either while `--repeat` runs changes
  the later repeats.

## Memory: the test scripts, the games, how many campaigns at once (2026-11-11, fix/w47-lab-memory)
<a id="testing-lab-memory"></a>

The final check of 0.7.12 (lab 20261111-000117 in rel/0.7.12: four campaigns on four lanes, `SPORE_DETECTOR=20`) took
the machine to 60 of 62 GB with the swap full after 11 minutes (BUG-0916). The games were not the cause.

* **The cause: `body_trail.since`**, the detector's read of `coop.bodyrec since <t> <n> <step>` (monitor.py
  `detect_trail`, BUG-0609). It asked for the next page from the printed time of the last whole frame (4 decimals)
  until a page came back short. The game answers "rows after t" on the full double: a frame whose time was rounded
  down came back again. With several whole frames in a page that only repeats one frame; with exactly one whole frame
  in a page the reply is the same page again, until the game's ring (400000 rows) drops that frame, and then the
  next frame sticks the same way. A host in Cell with four players lists 1100 rows a frame (4 players, 1096 cells;
  a page is 2000 rows, the ring is 5 s long there), so the read never reached "now" and kept every copy for as long
  as the Cell stage lasted: +27 MB/s. Measured alone on lane 9 with a watchdog (lab 20261111-001707, the old code):
  44 MB at 0:24 of the Cell play, 405 MB at 0:39, 1.2 GB at 1:09, 2.0 GB at 1:40, 2.9 GB at 2:10, 4.1 GB at 2:56
  (stopped there by the watchdog at 4 GB);
  `SPORE_MEMPROBE=1` named the line (every stack dump: `monitor.detect_trail` -> `body_trail.since`). In the final
  check the script was at 16.9 GB when the Cell stage ended (9.5 min) and fell to 3.6 GB when the read returned.
  Two of the four campaigns start in Cell (`campaign`, `campaign_ct`): about 34 GB of scripts on a machine where other
  programs held 34 GB.
* It was not new in 0.7.12. The trace of the stuck read is in older logs: a campaign's Cell play of 8 minutes at
  `SPORE_DETECTOR=20` should print about 70 `DETECTOR-SAMPLE` lines with `"stage": "Cell"`; the final check of 0.7.11
  (rel/0.7.11 lab 20261108-114435) printed 4 for `campaign` and 4 for `campaign_ct`, as the 0.7.12 run did (4 and 5):
  the detector made its first samples and then sat in one read until Creature. Those runs had the memory to spare
  (nobody measured it). With the fix the same play prints 69 Cell samples (lab 20261111-002733).
* **The fix** (body_trail.py): the next page starts half a printed digit past the last whole frame (`T_EPS`), a page
  that brings nothing new ends the read, a page with fewer than three whole frames is asked for larger (up to 8000
  rows; a frame larger than the page: up to 16000), only the kinds the detector judges are kept (`detect_kinds`: no
  cells), and a read ends at 120000 kept rows, 120 pages or 10 s (`since.cut` says so; the detector then starts its
  next period from now and prints one `detector trail: a read ... ended early` line). `SPORE_BODYTRAIL_OLD_SINCE=1`
  is the old loop. Self-test: `tools_selftest.py trail` (a model of the game's command: 1100 rows a frame, a frame
  larger than the page, a game that records faster than it is read; the old loop does not end on it).
  The same campaign with the fix (lab 20261111-002733, lane 9, the whole game to Space, 81 minutes): the script's
  RSS 56 MB 7 minutes into the Cell play, 75 MB after 10 minutes, 84 MB at its peak; no read was cut.
* **The lab's guard** (tools/lab.py, lab_selftest.py `mem_script` / `mem_gate`):
  * every test's script is sampled every 2 s (the python processes of the test's session): `results.json` keeps
    `mem: {script_rss_mb, games_rss_mb, games, avail_min_gb}` per test (the script's peak RSS, the peak RSS of the
    lane's games together and their number, the lowest MemAvailable) and `summary.md` has a `## Memory` table;
  * a script over 2048 MB (`SPORE_LAB_SCRIPT_RSS_MB`, 0 = no limit) is killed at once and the test fails with
    `FAIL lab: the test script used N MB of memory (limit 2048 MB ...)`, never retried as harness trouble;
  * the memory gate: a test starts only when MemAvailable, less what the games of the run's tests started in the last
    15 minutes will still take, less its own games (`suite.games(t)`: 4 for a campaign, N of `--players N`, 2
    otherwise) at `SPORE_LAB_GAME_GB` (1.0 GB) each, stays over `SPORE_LAB_MEM_FLOOR_GB` (8 GB; 0 = no gate).
    Otherwise it waits (`(memory: <test> waits: ...)`) until tests of the run end or memory comes back; with no test
    of the run running it fails as not started after `SPORE_LAB_MEM_WAIT` (1800 s).
* **Tools.** `tools/memwatch.py --pid <lab pid> --out <file>`: a watchdog beside a run (every 5 s the RSS of the
  tree's python3 processes and of every game by lane, MemAvailable; SIGTERM to the lab when a python3 passes
  `--max-gb` 4 or MemAvailable falls under `--min-avail-gb` 12). `SPORE_MEMPROBE=1` (or `trace`: tracemalloc too):
  the test script writes its RSS every second to `<run>/memprobe.<test>.<pid>.log` and, past 300 MB, every thread's
  stack (and the largest allocation sites): the stack of a loop that keeps what it reads is in every dump.
* **What the tests need** (measured 2026-11-11 on lanes 9 and 10 with the fix, `SPORE_DETECTOR=20`; labs
  20261111-002733, -002757, -014656):

  | | script peak RSS | games' peak RSS together |
  |---|---|---|
  | play_cell / _creature / _tribe / _civ / _space (2 games, 11-13 min) | 46 / 58 / 53 / 42 / 53 MB | 1.04-1.20 GB |
  | long_creature_short / long_tribe_short (2 games) | 35 / 42 MB | 1.11 / 1.14 GB |
  | long_creature (2 games, 45 min) | 38 MB | 1.15 GB |
  | campaign_short / _tribe / _space / _ct (4 games, 8-13 min) | 56 / 54 / 50 / 71 MB | 2.25-2.34 GB |
  | campaign (4 games, 81 min, Cell to Space) | 84 MB | 3.08 GB |

  A game (SporeApp.exe under Wine) is 0.50-0.60 GB RSS in its first 40 minutes in any stage, 0.69 GB in Civ after an
  hour and 0.81 GB in Space after 80 minutes of one process. Beside it: `bottles-cli` 50 MB a game, the lane's Wine
  helpers (wineserver, services, winedevice, explorer, plugplay, rpcss) 0.1 GB a lane, the headless shell 0.3 GB once.
  Seen from the system: MemAvailable rose by 1.5 GB when two games of 0.55 GB ended and by 3.9 GB when the
  campaign's four games of 0.8 GB ended, so a game costs 0.75-1.0 GB (GPU buffers held in RAM: 1.6 GB of GTT with six
  games). The GPU: 6.6 of 16.4 GB VRAM in use with six games and the desktop.
* **The budget of a 4-lane final check** (16 games when four campaigns run at once; not measured with 16, this
  task ran one campaign at a time: 16 times the figures above): 10-12 GB in the first half hour (16 x 0.75 GB), up to
  16 GB if all four were long campaigns late in the game (only `campaign` is; the others end after 8-13 minutes), plus
  0.3 GB of scripts. On this machine (62 GB) with other programs holding 34 GB, MemAvailable is about 28 GB: **four
  campaigns at once fit** (12-16 GB, 12 GB or more stay free). The gate decides at each start: with 1.0 GB a game and
  8 GB to stay free the fourth campaign starts at once from 24 GB available, the third from 20 GB, the second from
  16 GB; below that it waits for an earlier one to end. What filled the machine was the two scripts (2 x 17 GB), not
  the games. Other limits of many lanes stay as they are: the one Xwayland of the headless shell
  ([saturation](#testing-xwayland-saturation), BUG-0663) and the GPU (6.19, `SPORE_MAX_LANES`).
* The same runs found BUG-0917: one caught fault in the game's `Ability_TargetGap` in the campaign (a guest, 18 min)
  and one in long_creature (the host, 27 min), each a second or two after a hunt's kill; both tests fail on it.

## Test commands and the game's pointers: the object list, not `readable` (2026-11-11, fix/w47-target-gap)
<a id="testing-commands-object-list"></a>

BUG-0917: two long tests (campaign, long_creature) failed on one caught fault each inside a game function that a
test command called (`coop.abilities reach`, polled by play_creature's bots) on a creature that had left the world.
* A console command runs between frames. A pointer it reads from the game (a target field, a herd) or from a table
  the mod filled in the last tick may name a freed object; `skg::readable` / `IsBadReadPtr` say nothing about a
  freed heap block. Before a call or a deep read: find the pointer in the game's object list in the same call
  (`game::for_each_object`, `game::creature_listed`: pointer compares only). `coop.abilities reach` prints
  `target none (...)` with what the field named, and one log line per such target
  (`abilities: the avatar's target ... is no live creature of the list`).
* Whose fault is it: the `calls:` list of a fault line holds return addresses inside the exe only. A function called
  by coop.dll shows no caller there. The fault report in the test log (`host faults:` / the findings) has the 12
  stack words from esp: with the function's frame size (its `sub esp` and pushes) the word of the return address is
  found, and `addr2line -f -e build/coop.dll 0x10000000+<address - load base>` names it; the load base is 64 KB
  aligned, the text section's size leaves a few dozen candidates and only the right one gives a function
  (docs/re/creature.md#creature-avatar-stale-target; llvm-symbolizer is not installed on the lab machine).
* Test `avatar_stale_target` (coop_avatar_stale_target.py, 1.5 min, creature fixture): the host's avatar targets the
  partner's puppet with a real click, the puppet is removed as on a death; the game's target field must be clear
  0.3 s later (BUG-0918, `SPORE_FIX_OFF=game.avatar_stale_target` fails: 8 of 8 rounds) and `coop.abilities reach`
  must never report the removed puppet (`SPORE_FIX_OFF=game.avatar_stale_target,test.reach_target` fails that too:
  80 of 80 asks). Without the fixes the stale reads do not fault in such a short test (the freed block keeps its
  content): the test asserts the state, not the fault.

## What a player sees: the screenshot check (2026-11-11, fix/w47-one-creature-black)
<a id="testing-screen-look"></a>

BUG-0920: `one_creature` passed while the guest's screen was black with no HUD, because `game.mode` said Creature and
`coop.avatar` was ok. The game's state does not tell that anything is drawn.

* `tools/tests/screen_look.py`: `look(con, 'name.png')` shoots the game and measures three regions of the picture as
  fractions of its size: `world` (the middle of the view), `bar` (the timeline bar along the bottom edge) and `map`
  (the minimap at the bottom left); `drawn(s)` = world over 12 of 255, `hud(s)` = bar and map over 15. Measured in
  the Creature stage: world 68-112, bar 44-56, map 54-101; the black screen with the mod's overlay on it: 0 / 0 / 0.
  Without Pillow or a shot `look` returns None (the caller skips the check, as the other image checks do).
* Use it after every step of a test that changes what a player's game shows (a body swap, an editor that is
  refused, a mode change), not only at the end: the step that breaks the picture is then named by the test.
  A fade or a caption can still run right after a step: `one_creature` looks again up to 3 times, 2 s apart.
* `one_creature` now has 6 steps (the guest's own request built by the mod, then the game's own request through
  `coop.vote mate`: the creature stage's handler of the mating call), checks that the guest's creature walks
  after the refusals and that its health fits the swapped body. Twin switches: `core.evo_flag_clear` (steps 5
  and 6 FAIL: black), `creations.swap_health` (the health check FAILS in step 1 on a cold lane, 10 of 16, or in
  step 2 on a warm one, 16 of 10), `settings.all` (step 2). `ONE_CREATURE_PROBE=1` after a black step: 45 s, a
  movement key, F9 twice, then the game's flag written to 0 by `mem.write`, a look after each.
* `coop.vote mate` (Creature stage, tests): runs the game's own evolution request (handler 0xD42E50, message
  0x4471C60 with +0xDA set); unlike `coop.vote evolve` the request, the post of 0x5D02A72 and the editor-pending
  flag are all the game's (docs/re/creature.md#creature-editor-pending-flag).
## The roster portraits on the screenshot; the appeared notice (2026-11-11, fix/w47-roster-portraits)
<a id="testing-roster-portraits"></a>

* `roster_portraits` (coop_roster_portraits.py, ~6 min, cell fixture, BUG-0921): the campaign's stage changes with two
  players (`coop_campaign.Campaign.advance('cell')`, `('creature')` on a Namespace of the campaign's arguments: 40 s
  and 2 min), then a picture check of the Tribe roster: `roster_slots(path)` finds the slots by their gold frame row
  and gives the share of pure white inside each (1.00 = a white square, 0.00 = a portrait or an icon).
  `SPORE_FIX_OFF=creations.bundle_png` fails. It needs full-size shots (`shot <path>` by the console, 1440x1080):
  `twoinst.shot` halves the png and the frame row blurs (one slot of three missed, lab 20261111-064706). The test
  halves its shots after the check.
* A stage change the players' way for any test: the Campaign class works with 2 players and without the campaign's
  main (Player('Alice', lane.HOST), Player('Bob', lane.GUEST, lane.JOIN); `ids()`, `health()`, `advance(stage)`).
* `appeared_once` (coop_appeared_once.py, ~1 min, creature fixture, BUG-0923): what the host's game shows is read
  from `coop.status` (`toast <kind> (rect) '<text>'` lines: the notification panels on the screen, 6 s each).
  `SPORE_FIX_OFF=notify.appeared_once` fails on the creature change part only: the lab applies SPORE_FIX_OFF after
  the join, so a switch that matters at the join cannot be tested off by the first join; a rejoin in the same host
  session does not repeat the case (the same bundle id: no puppet rebuild), and a guest that only leaves and joins
  is shown twice for a real reason (seen in its old copy of the world, then again after its load).
* A hot reload (`lab.py reload --lane N`) ends the session of the lane's games (both back to not connected, the
  module's state empty): host and join again by the lane's commands (`lane.HOST_CMD`, `lane.JOIN`).
## A dialog on the main thread: the runtime's error box in the log (2026-11-11, fix/w47-final12)
<a id="testing-dialog-note"></a>

BUG-0925 (found with BUG-0926: the 0.7.12 final check's long_creature host stopped in 'Wine C++ Runtime Library').
* A game that "FROZE" with `faults 0` may show a dialog: the C runtime's error box (the game's MSVCR90 and our UCRT
  DLLs both: R6025 pure virtual function call, abort(), an assertion) raises no exception. Look in its game log for
  `watchdog: no frames for 2.0 s, the main thread shows a dialog '<title>': [Static] '<text>' [Button] 'OK'` and the
  lines `WATCHDOG (a dialog on the main thread): its call chain, read by the thread itself` after it: return
  addresses of every module from the top of the stack down (candidates, as every stack scan: stale words are among
  them). The runtime's frames (msvcr90.dll / ucrtbase.dll) come first, the first SporeApp.exe / coop.dll address
  under them is the caller. A runtime library box also writes `report-*.txt` (the lab fails the test on it).
* Under Wine, do not suspend a thread that sits in a nested message loop (SuspendThread + GetThreadContext from the
  watchdog: lab 20261111-062921-2, the suspend did not return while the box was up and the thread stayed stopped
  afterwards). A thread that pumps messages reads its own stack (WM_SK_STACK, `stack.here`).
* Test `dialog_note` (coop_dialog_note.py, 1 min, creature fixture, `reports=True`): `kit.test.dialog 6000 report`
  shows a message box with a runtime error's text on the host's main thread and closes it; the log line, the chain
  (user32 and sporekit in it), the report and frames afterwards are checked. `DIALOG_NOTE_OFF=1` (`kit.fix
  dialognote 0`) fails.
* Test `cell_host_paused` (coop_cell_host_paused.py, 1.5 min, cell fixture, BUG-0927): the host in its pause menu,
  the guest jumps 130 m: its coverage of the host's cells around its new place (`SPORE_FIX_OFF=cell.send_centres`
  fails with 10 %). The campaign's coverage check also meets this state whenever the host stands in a caption.
* The campaign's `info` finding "the stage change tribe -> civ did not finish in 20 min (the raids did not conquer
  every tribe in time)" is the expected slow path (see the campaign section: the Tribe stage's end by raids is not
  sure to come in time, the host jumps): also in the final checks of 0.7.10 (20261107-141346) and 0.7.11
  (20261108-114435).
  CORRECTION (2026-11-13, fix/w49-tests): it was the bots: no village ever fell (the pincer raids hit members, never a
  hut). Since Q1 of 0.7.14 the campaign ends Tribe by real conquests (#testing-w49-tests).
* Test `herd_help_stale` (coop_herd_help_stale.py, 2 min, creature fixture, BUG-0926): the guest fights a host NPC,
  the host's creature kills it (`coop.npc hit <id> 1000` now also works on the host: its own creature hits its NPC),
  the puppet is removed (`coop.puppet respawn 7`); no NPC stimulus may name the removed puppet (sender +0x2C or the
  second creature +0x10, read from memory) and the host must go on drawing. `SPORE_FIX_OFF=npc.stale_attacker`: the
  host stops in the runtime's error box in round 0 (R6025, `BT_HerdHelpEval` in the chain).
  Why `npc_lost_target` never met it: its NPC lives on and keeps the destroyed puppet's block alive (its last
  attacker); a use of a freed creature needs the block freed, so a test of this class must make the last reference
  go (kill or re-hit the holder).
* `coop.staleref` / `tools/tests/coop_stale_refs.py` (not in a suite: an RE tool, 7 s per scan): who still names a
  destroyed creature (docs/re/creature.md#creature-stimulus-attacker, BUG-0930).
* Test `proxy_ghost` (coop_proxy_ghost.py, 1 min, creature fixture, BUG-0931): `coop.npc ghost <id>` on the guest makes
  a proxy name memory that is no creature (its own creature destroyed), as when the guest's game frees a proxy behind
  the mod's back (seen at the baby_game event after the evolution); the guest must have no fault, name the proxy in
  its log and make it again. `SPORE_FIX_OFF=npc.proxy_listed_now` fails (139 faults in game::teleport).
* Seen once in the same long_creature: a standing family animal 8.4 m apart on the guest in two sync-checks (BUG-0932,
  open, not analysed).

## avatar_stale_target: a click at the puppet's feet can pick another object; the setup now recovers (2026-11-11, fix/w47-final12b)
<a id="testing-stale-target-setup"></a>

* BUG-0934 (rel/0.7.12 lab 20261111-090547): six rounds in a row the click at the puppet's projected position
  (`coop.targets` gives the feet) made another object the avatar's target (+0xE7C = 108EF4B8, no creature's
  combatant; a carcass lay 2 m from the host's nest) and the test gave each round up: 2 of 8 rounds, FAIL on the
  precondition, although the fix under test held.
* The setup now: the body first (22 px above the feet), five more points; a wrong pick is printed with the game's
  words for the target (`coop.abilities reach`: object, noun), cleared through the game's SetTarget and clicked
  again; last resort `coop.abilities target <puppet address>` (the game's own SetTarget, creature vt 0x84 with the
  puppet's combatant: what `CreatureClickObject` does; `none` clears; only a live puppet of ours is taken). The
  test needs 6 of 8 rounds and 2 by a real click, and prints `target by click|set` per round.
* `STALE_TARGET_MISS=1`: every click goes to a top corner of the view (the fallback alone; the test then fails only
  on the real-click count). A click 400 px over the puppet's feet still took the puppet (lab 20261111-110935: next
  to the avatar the puppet fills the middle of the screen), so the picked object of BUG-0934 stood in front of it. `OLD_STALE_TARGET_SETUP=1`: the old setup.
* General: a bot that needs "X is the target" should read the target back, say what was picked instead, and click
  the body, not the ground point under it.
* space_save_change (BUG-0933): fixture creature plus `spore.sh fixture slot space <profile> 9` and `coop.load
  Game9 Madas` on the host: a guest in Creature follows the host into Space by itself in about 15 s.
* tribe_bounce_goal (BUG-0942): tribe_bounce_world's scenario with the goal card on the village the host's reload
  drops, then `coop.wsync goal dirty` on the guest (the manager's own refresh request, vt 0x28 with pol 0). Fix off:
  about 65 faults a second at 0x008E8230 from that command on. `coop.tribe form` forms nothing while tribe.form_pace
  holds it ("pace: ... held" in its answer): give the host food over 100 x players first (`coop.res add food 300`;
  BUG-0943: tribe_bounce_world had not formed its tribe since tribe.form_pace, its "scenario happened" check failed).
  With that food the controller forms every tribe it has markers for (2 -> 6 villages), not one.
* A fault at `0x008E8230 Resource::PFIndexModifiable::GetFileCount` is the shared getter `mov eax,[ecx+0x34]`, not
  resource code: read the fault's data address (0x154 = null + 0x120 + 0x34) and the first return address instead of
  the name (docs/re/tribe.md#tribe-gone-village-mission).
* `lab.py run =campaign`: a name with `=` is the test of that name, not the suite (the suite `campaign` is five
  tests; the single whole campaign had no way to be asked for alone). 2026-11-11, fix/w47-getfilecount.

## Real input right after start(): the guest's game can still stand on the stage entry's pause (2026-11-11, fix/w47-final12c)
<a id="testing-stage-entry-input"></a>

* BUG-0944: `start()` returns when the guest is in the stage. Its game time can still stand then (`coop.pauses`:
  `paused=1 reasons: 04BF38A7=1`, a black screen with only the mod's overlay): 0 s on lanes 3 and 5, 4.5-4.9 s on
  lane 4 (Creature fixture, measured 8 times on 2026-11-11), 7-40 s in Tribe. Clicks and keys sent into it are lost
  without any sign. creature_kills clicked the combat stance 1.5 s after start() and hunted for 90 s in the social
  stance: 0 of 6 on lane 4 while lanes 3 and 5 passed, with the same code that had passed on lane 4 six hours before.
* Use `twoinst.game_runs(con)` before the first real input of a test (it returns the seconds waited) and
  `twoinst.set_stance(con, 'combat' | 'social')` for the Creature stance: it waits, clicks and reads the stance back
  (`twoinst.ability_mode`: the game's GetAbilityMode, 0 social, 1 combat).
* A failure that is "5 of 5" on one lane is not yet a regression: run the test once on two other lanes and once with
  the last passing commit on the failing lane (a scratch worktree, `--no-build` after its own `make`) before a bisect.
  The trace line 10 s into the test tells it here: `busy=paused` with the avatar on its spawn point.
* A hunt in the wrong stance looks like "the prey runs away and is never hit": the herbivore walks off at the
  follower's speed (about 3 m/s, 5 m per sample) and the key sings. The last screenshot shows the bar's colour
  (green social, red combat) and the mission card ("Impress ..." or "Hunt ...").

## The monitor's ground rule in Tribe: a member that stays up, not one a blow threw (2026-11-11, fix/w47-final12c)
<a id="testing-monitor-tribe-air"></a>

* BUG-0945: "the tribe members 5.62 m over the ground (Tribe) on 2 lines" failed a campaign (rel/0.7.12 lab
  20261111-151535) and its logs could not say which member or why. Now: the game log names every member over 3 m
  when it goes up and when it is down again (`tribe: member #.. of player .. is .. m over the ground at ...: bt=...`,
  `... is down again (or gone) after .. s over 3 m, highest .. m`), the trace line has `agl_held=<s>` next to
  `agl_hi=` (how long one member of that player has been up without a break), and the rule counts a line only with
  `agl_held` of 5 s and more (`agl_hold`; 0 = the rule before). The finding's text names whose members and the air
  time.
* Reading such a finding: grep the named game log for `over the ground` round the finding's second. `bt=05218BB3`
  with `up 5..6` m/s is a throw by a blow (docs/re/tribe.md#tribe-member-toss: 5 m, 1.5 s, the host only); `over the
  game's surface` near 0 is a member standing on a rock or a mound (the terrain is lower than what it stands on);
  speed 0 with a large height and an idle node is a member on water (the sea bed is the terrain) or one that hangs.
* The guests' `agl_hi` says nothing about a member the host has in the air: a mirror keeps its own height
  (BUG-0329), so a host-only reading is the rule, not a hint.
* `tribe_member_air` (coop_tribe_member_air.py, tribe fixture, 2 min): a member put onto deep water for 30 s (the
  rule's finding, allowed for this test) and three blows on the leader (named, each down after under 2 s). A member
  that was hit swims home at once: the water part comes first.
* Probes that came back empty are worth their lines here: 30 min of play_tribe on three lanes and two Tribe plays of
  four-player campaigns gave no member over 3 m at all, so a reproduction of the campaign's finding by "playing
  more" costs hours; the log line is the way.

## Overlay labels in a shot taken while a bot turns the camera (2026-11-11, fix/w47-tag-empty)
<a id="testing-labels-camera-turn"></a>

BUG-0948. A key frame or shot taken while the game's camera turns shows the mod's overlay labels (name tags, arrows
and their distance, owner tags) away from their objects: over empty ground, or an arrow at the edge for a partner
that is in the picture.

* The labels are projected in the overlay pass with the viewer as it is at Present; the picture was drawn with the
  camera before that step. At rest both are the same.
* SporeKit's `drag ... right` (the bots' `look_for`, `play_creature.py`'s 300-450 px sweeps) turns the Creature
  camera by tens of degrees a frame for 8 frames and more: in `tag_camera` (coop_tag_camera.py) 4 of 12 shots inside
  such a turn had the tag 230-240 px off its creature or over empty ground and 6 had no tag (lab 20261111-194717),
  0 of 3 at rest.
  `play_creature`'s guest bot turns 200 times in 10 minutes, so a key frame of a play test meets a turn now and then.
* Reading such a frame: a label that is only moved sideways from its object, in a play test with camera sweeps, is
  this. A review finding needs the label wrong with the camera at rest (`same_view`, `find_partners`, the start
  frame of a play test), or a world-space measure: `coop.track` (p against d of the puppet's rows) says whether the
  tag's anchor left the drawn body (it did not: two single frames in 20 minutes of play_creature).
* A test that shoots for the labels waits a second or more after its last drag (the turn goes on after the 8 mouse
  steps: labels still moved 15 frames after the drag command).
* `mem.read` of the puppet (`coop.status` prints its address) gives the object's position (+0xC4) and the model's
  (`+0xB54` -> `+0x04`) without a new command; they were never more than 0.19 m apart in 611 s.

## Two Tribe tests that read too early or relied on a member's mood (2026-11-11, fix/w47-final12d)
<a id="testing-tribe-form-pace-and-water"></a>

BUG-0741 (tribe_copy_marker), BUG-0945 (tribe_member_air): both failed now and then in the 0.7.12 final check, both
were the test. No change of the mod.

* **The NPC tribe controller forms its tribes a second apart.** On the tribe fixture one `coop.tribe form` with
  tribe.form_pace off gives the third tribe, and the game's controller then forms the fourth and the fifth by itself,
  1.0 s and 2.0 s later (the guest's log has "the copy of the host's NPC tribe used up the tribe spawn marker" at
  +0.05, +1.05, +2.05 s in every run, passing or failing). A test that reads the host's markers and tribes "1 s
  later" reads in the middle: between its two commands a tribe formed (2 new tribes, 1 marker gone: rel/0.7.12 lab
  20261111-185533), or the host's count was taken before the last tribe and the guest's after (host 2, guest 1: lab
  20261111-204713 #1). 5 of 18 on the code before the day's Tribe logging too (df6b707d, lab
  20261111-210027-at-df6b707d of fix/w47-final12d, lane 5, two more lanes busy): the rate follows the machine's load, not
  the code. Rule: after anything that makes the controller form, wait until the host's tribes and markers have not
  changed for 4 s, then compare, and read the host once more after the guest.
* **A tribe member put somewhere stays only when it has nowhere to go.** `coop.tribe put` moves the body, not the
  member's plans. On deep water a member in the node 0x05524115 (after a delivery or a rest) swam back to the land
  after 6.8-14.8 s (4 runs of 4), one whose node had just become the idle 0x04601D70 left within 2 s (7 of 15), one
  idle for a while floated 27 s and more (every other run). The trace marks are 10 s apart and the first one after
  the put has an `agl_held` under 5 s, so "two lines with 5 s and more" needs the member up for 13-23 s: the old
  test slept 26 s and failed 3 of 5 on lane 3 (lab 20261111-204713-2) with `agl_held` 2.6-3.0 on its only line. The
  counter was right every time (the log's "down again after 6.8 s" agrees with it). Rule: a test that needs a member
  to stay put reads its node first (`coop.tribe`, `bt=`), polls that it is still there, and puts it again when it
  left; it does not sleep and hope.


## Civ speed: the alarm boost and the guest's fast copies (2026-11-12, fix/w48-civ-speed)
<a id="testing-civ-speed"></a>

* `coop_civ_boost_stack.py` (suite `civ_boost_stack`, civ_npc, ~2 min cold): the host's alarm on its capital, five
  alarms at the boost's end (`coop.civ alarm <city> expire`), a drive measured on the guest, then the boost forgotten
  while the vehicle lives (`coop.civ hvdrop <id>`, `coop.civ world_change`). Reads the game's `+0x218` with
  `mem.read`, and the guest copy's speed from its positions (1 s windows: 0.5 s windows of console samples jittered
  to 34 m/s against 28.7 m/s). FAIL twins: `SPORE_FIX_OFF=civ.boost_players` (step 1), `civ.boost_base` (step 2:
  11.4x, 225 m/s on the guest), `civ.boost_restore` (step 3). The test writes the own speed back when a step failed,
  so the later steps start clean.
* `coop.civ boosts` now prints `owner=` per entry and a `boosts= restored=` line.
* The civ_npc fixture has one player city, the shared capital (owner 0xFD): its alarm boosts every player's vehicle,
  the host's free vehicle (#1, top 19.12) included; NPC vehicle #2 (top 12.27) is the nearest to it and reaches 600 m
  with `coop.civ move` within seconds.
* `coop_civ_fast_mirror.py` (suite `civ_fast_mirror`, civ_npc, ~1 min): the host's vehicle at 55 m/s (mem.write
  `+0x218` before `coop.civ move`: the order takes the speed it has then), driven between two points 300 m apart for
  20 s; `coop.bodyrec` on both games, the copy against the host's vehicle at the same moment over the frames where it
  drives over 30 m/s. body_trail.analyse() skips speeds over 60 m/s: the test has its own interpolation.
  `SPORE_FIX_OFF=civ.vel_cap_host` fails (p50 4.9 m, p90 6.8 m; with the fix 0.7-0.9 / 1.8-2.3 m).
## Captures and conquests on both games (2026-11-12, fix/w48-captures)
<a id="testing-captures"></a>

BUG-0875, BUG-0775, BUG-0877, BUG-0878, BUG-0777, BUG-0879. Each test reads the game's own state on both games
(`coop.civ`: the city's political id, `(player)`, and the owner the city menu uses; `coop.realign planet village|hut`:
`fl` bit 1 = a village's conquered flag cTribe +0x556 / a hut's combatant state 2).
* `civ_capture_keeps` (civ_npc, ~1 min): the host's capture through the capture meter (`coop.civ siege <city> 0 150
  pc`: AddCaptureDamage for the player civilization; the city changes hands 8 s later, after the capture cinematic).
  The guest's game must refuse the guest a purchase there. Twin `civ.capture_keeps`.
* `civ_capture_credit` (civ_npc, ~2.5 min): a REAL siege by the guest: three military vehicles given to the guest,
  its real clicks on the city and the crosshair (as civ_guest_attack); the city's other buildings cut to 5 hp
  (`coop.civ bhp <city> <hp>`), the guest's vehicles kept at their health (`coop.civ vhp <id> <hp>`: the city's
  defence ends them before the capture otherwise), the host's own vehicle put 20 m from the hall (`coop.civ vput <id>
  x y z`: a move order stops ~100 m off an enemy city; the besiegers fire from 60-73 m). Twin `civ.capture_credit`.
* `civ_buy_city` (civ_npc, ~1 min): the guest's game buys a city through the game's purchase function (`coop.civ
  buycity <city> <price>`: cCity_Buy, as FinishBuyCity calls it after the talk's accept; the talk itself is not
  driven). Twin `civ.buy_city`.
* `civ_away_capture` (civ_npc, ~1.5 min): host `coop.menu`, the guest's own game fills the capture meter
  (`coop.civ siege` works on a guest while the host is away), then the host loads the same save. Twin
  `civ.away_capture`.
* `tribe_conquest_guest` (tribe, ~1 min): the host's raid (as tribe_conquer_orders) with the hut cut to 2 hp: one blow
  ends it. Twin `realign.hut_fall`.
* `tribe_away_conquest` (tribe, ~3 min): host `coop.menu`; the guest raids the fixture's NPC village in its own game
  (`coop.tribe order` and `huthp` work on a guest while the host is away), then the host loads the same save (an NPC
  tribe made by `coop.tribe npc_tribe` is not in the save: the fixture's own village is used). Twin
  `tribe.away_conquest`; `coop.tribe conquests` prints sent / done / refused.
## Freed objects for real: reuse hunts and the L1 tests (2026-11-12, fix/w48-freed)
<a id="testing-freed-block-reuse"></a>

A use of a freed object is caught by a test only when the game really frees the object and, for the identity
bugs, really gives its block to another object (docs/re/creature.md#creature-freed-block-reuse: a destroyed
creature is freed 10-40 frames later, the next creature of its species takes the block).

* `coop.npc reusehunt <hex address | p<proxy id> | puppet> [frames] [flags]` (any role) starts a hunt: `x` = the
  game destroys the object first (DestroyInstance, no bookkeeping of ours); then once a frame a creature of the
  target's species is made next to the avatar (`a`: of the avatar's species; `h`: in the target's herd; `b<N>`: N a
  frame; `n <k>`: k tries in this call; `r`: Create with its reuse flag; `H`: the target is a herd and the tries
  are herds of the avatar's species). A miss is destroyed again at once. `coop.npc reusehunt` alone: `hit=` (the
  address came back), `hit alive=` (it is still that new object: the list and its serial), its position, whether
  the mod treats it as a proxy. Cost: one creature a frame; a 150-frame hunt is ~5 s. About a third of the hunts on
  creatures hit within 150 frames: the tests loop over several targets and need one hit.
* `coop.tribe reusehunt any|npc|<mirror id> [frames]` (Tribe guest): the game removes a mirror's citizen
  (RemoveMember with destroy), then members are made in the guest's player tribe until one gets the block (1 hit in
  8 hunts in one run, so the test loops 16 rounds).
* `coop.npc settle <s>` (guest): the npc tick waits as after an avatar change; the window in which the mod does not
  look at its proxies (the fork's held death caption). `coop.npc handlerkill <id> damage|prompt`: the game destroys
  a proxy's creature and a host message about it is handled in the same call. `coop.puppet gamekillfx <pool> <id>
  <key> [n]`: the same for a partner's puppet and its effect messages. `coop.overlay animrx <player> <anim> [n]`: a
  partner's MSG_ANIM as the handler gets it, whatever the puppet is.
* `coop.live`: the object list of the frame (game::listed): walks, rewalks after a creation, destroys seen, hits.
  `coop.views unwind` / `coop.hp scaleunwind`: the next relevance pass / the own scale call leaves like a caught fault
  (BUG-0882); `coop.views` prints `on_our_buffer=`, `coop.hp species` what the game's PlayerSpecies answers.
* Tests: proxy_identity, proxy_identity_tribe (BUG-0842), npc_herd_identity (BUG-0843), tribe_mirror_lifetime
  (BUG-0844), npc_handler_live (BUG-0805), effect_puppet_gone (BUG-0795), anim_not_creature(_tribe) (BUG-0796),
  carry_holder (BUG-0814), defer_identity (BUG-0825), cell_puppet_cell (BUG-0823), space_allies_snap (BUG-0838),
  lend_ledger (BUG-0882).
* Pitfalls: the hunts make and destroy hundreds of creatures; the monitor's proxy rule and the sync-check see the
  held or removed copies (the suite entries allow them by kind). `coop.staleref` stops the game ~7 s (a hitch,
  allowed); after it the guest's proxies are made again (stale drop): read the proxy list again before the next
  step. With the old code, the faults in the mod's audits of freed proxies (game::cast) and a guest's heap
  corruption were what failed, not only the checks.

## World share and saves: the saved box, the share's files, adventures, the end of Tribe (2026-11-12, fix/w48-saves)
<a id="testing-saves-w48"></a>

* `coop_saved_box.py` (creature, warm, ~1 min each): `--case question` (suite `saved_box_question`, BUG-0846): the
  pause menu's "Do you want to save your game?" open (Esc, Exit to Main Menu), then `coop.save`; the question must
  still be open 12 s later and the real saved box must have come and gone; then a second `coop.save` under a held box
  (`coop.save hold`) must be refused. `--case cursor` (`saved_box_cursor`, BUG-0804): after the box closed, the new
  SporeKit console command `cursor` (GetCursorPos as the game gets it) every 0.2 s for 7 s; the OK's point may be read
  for at most 1 s. `--case video` (`saved_box_offscreen`, BUG-0806): `Renderer_SetVideoMode` 800x600, `coop.save`, the
  box must close within 10 s; the mode goes back to 1440x1080 at the end. Twins: `world.saved_box_only`,
  `world.saved_box_cursor`, `world.saved_box_offscreen`.
* Moving a box with `coop.ui area <win> x1 y1 x2 y2` past the window's edge is no reproduction of an off-screen OK:
  a click outside the client area still hits the UI under Wine. A real video mode change is
  (docs/re/creature.md#creature-saved-box-kinds).
* `win_unit` has `test_staged_move` (BUG-0848: `slotfs::g_test_before_move` holds a file in the staged folder and
  `g_test_move_denied_until` makes the move fail with ERROR_ACCESS_DENIED for 150 ms, as Windows does; Wine itself
  moves a folder with an open file) and `test_share_collect` (BUG-0847: a slot file held with share mode 0, error 32
  under Wine). `SPORE_FIX_OFF=world.staged_move` / `world.share_complete` (win_unit.py maps them to `--old-move` /
  `--old-collect`).
* `coop_ufo_mirror_save.py` (suite `ufo_mirror_save`, BUG-0817): the guest saves under the host's drama UFO mirror,
  leaves, loads its own slot alone (the slot is the one whose `<planet>.spo` was written: a received slot's
  `lastSave.pld` is the host's copy and is not rewritten by the guest's save). A guard: it passes with the filter off
  too.
* `coop_adventure_save.py` (suite `adventure_save`, BUG-0854, one game, cold, ~4 min): the tutorial adventure
  (adventure_start.py, which now hovers before each click and waits for the menu after its intro), then `coop.save`
  and `coop.menu` must be refused and the game stay in Scenario with no fault.
* `coop_tribe_civ.py --rejoin` (suite `tribe_civ_rejoin`, BUG-0849, ~12 min): the guest leaves and joins again right
  after the host's City Hall editor; the host's planet file in its slot (`<planet>.spo`) is sampled until the host is
  in Civ: no write after the City Hall editor's end.

## A guest in a world of its own: own_cell, own_creature, own_space (2026-11-12, fix/w48-own-world)
<a id="testing-own-world"></a>

* `tools/tests/own_world.py load_own(guest, planet, name, mode_word)`: the guest (still connected) copies the newest
  `<planet>` of its Games folder into Game9 under another name and loads it with `coop.worldfix autoload 0`; only the
  test profile's copy is touched. A Cell / Creature load is seen by the world id (`coop.status` line `own world:`),
  a Space one by `space_other=1` (in Space the world id is the star system and stays the same).
* `own_cell` (fixture cell, ~3 min): the host's bytes to the guest (`coop.status` `net to <id>: out_bytes=`) in its
  world and in the guest's own (BUG-0809, cell.send_here: 238 KB/s -> 2.6 KB/s); the guest's own creature cells
  (`coop.pool npcs 80`, mirror=0) in the last 25 s of 60 s (BUG-0797, cell.solo_elsewhere: 0 without the fix). The
  game fills the own pool 20-40 s after the solo start: never count earlier.
* `own_creature` (fixture creature, ~8 min, the guest restarts with colliding My Creations as nest_species): in its
  own world `coop.creations speciesof 290229B9` is the guest's own bem, not aliased (BUG-0819); the host's `coop.vote
  test` ends in under 10 s (BUG-0801; off: the 60 s timer); `coop.dna add 250` on the guest evolves its own nests
  (`coop.nest evolve` gen, BUG-0803).
* `own_space` (fixture space, ~2 min): spice A x7 in the co-op hold, then the guest's own save keeps its hold for
  25 s (`coop.space trade inv`, BUG-0816) and its stage traits while the host's change (`coop.wsync stage 0 <hex>`,
  `coop.wsync dump`, BUG-0818).
## Space S1 tests of 0.7.13 (2026-11-12, fix/w48-space)
<a id="testing-space-s1-0713"></a>

Each test has a FAIL twin with its switch off (`SPORE_FIX_OFF=<switch>`); the run ids are in the tickets. All are cold
two-game tests of ~1-2 min after the games are up unless said otherwise.

| Suite name | Script | Ticket | Switch | What it asserts (the other game's state) |
|---|---|---|---|---|
| space_colony_crash | coop_space_colony_rejoin.py --crash | BUG-0810 | space.kept_leave | after a SIGKILL and a rejoin within 30 s (same id) the guest's planet is a colony of its empire again |
| space_rival_away | coop_space_rival_away.py | BUG-0813 | space.rival_budget_world | rivals: the guest's game money keeps a reward paid on its return from `away` |
| space_finale_gone | coop_space_finale_gone.py (~6 min) | BUG-0820 | space.finale_entered | the core opens for the guest after the host entered and flew away |
| space_spice_away | coop_space_colony_spice.py --case away | BUG-0822 | space.colony_spice_away | the guest's collected colony cities stay empty after the host's return |
| space_spice_mirror | coop_space_colony_spice.py --case mirror | BUG-0840 | space.colony_spice_mirror | the guest's own colony keeps its 40 spice per city |
| space_spice_cap | coop_space_colony_spice.py --case cap (space_empire) | BUG-0834 | space.colony_spice_all | the guest's game has the host's spice in its third colony (`colonyspice cap 1` stands for 48) |
| space_items_missed | coop_space_items_missed.py | BUG-0826 | space.keep_items_missed | an item the restore could not make stays in the record and in the host's kept hold |
| space_gift_reload | coop_space_gift_reload.py | BUG-0828 | space.gift_match_newest | a refunded gift is back in game B's hold after an earlier gift in game A |
| party_space_survey | coop_party_space_survey.py (3 players) | BUG-0830 | space.survey_needed | the survey is done and paid in every game with a late crew member at home |
| space_sale_end | coop_space_sale_end.py | BUG-0832 | trade.sale_owed | the seller's game money has the sale after it was away at its session end |
| effects_party_space | coop_effects_party.py --fixture space (3 players) | BUG-0895 | effects.space | the receivers' games create the actor's world effect at its ship |
| space_load_follow | coop_space_load_follow.py | BUG-0941 | space.load_follow | the guest's game loads the world after the host loads another Space save |
| space_down_editor | coop_space_down_editor.py | BUG-0836 | space.down_ship_only | a probe: which trip gives the player a new UFO object (see the ticket) |

* New test commands: `coop.space colonyspice set <PlanetID> <spice>` (every city of that colony) and `colonyspice cap
  <n>` (the old cap used with space.colony_spice_all off; reset at the session end); `coop.space downstate` shows the
  own ship and the disabled ship (pointer, object serial, the invincible byte); `coop.space trade kept` has a `missed:`
  line; `coop.status` has `space save: <file>, load shares N`.
* A crash rejoin in a test: `coop_creature_desync.kill_game(lane.GUEST)`, `lane.run_guest()`, the join as soon as the
  galaxy menu is up (9-10 s on lanes 2/3): well inside the session's 30 s timeout, so the token path (same id) is the
  one tested, not a timeout and a new id.
* Pitfalls: a test listing that goes through the code under test hides what the FAIL twin should show (the colony
  listing used the 48 cap too: the FAIL run 20261112-034947 saw one colony; the listing is uncapped now). The captain
  screen's "Enter Outfitter" has a hidden parent (`uifind.find` gives `vis=False`).
* Party tests (3 games in one bottle) run fine on lanes 2/3 next to a two-game lane: ~1-3 min each.

## An egg the guest eats or hits (2026-11-12, fix/w48-reports)
<a id="testing-nest-egg-hunt"></a>

* `nest_egg_hunt` (coop_nest_egg_hunt.py, fixture creature, ~4 min, BUG-0896): the nest's herd lays three eggs
  (`coop.nest target` / `respawn`), then `coop.nest respawn <herd> 99999999` so no new egg is laid while the test runs
  (a new egg is not the hatchling it looks for). Step 2: the guest eats a mirror; the host's herd members
  (`coop.nest herd`: pointer, hp, dead, position) within 5 m of the egg, `coop.dna`, the host log's `dna: ...
  cause=hunt` lines and the "'s hunt" toasts must not change. Step 3: `coop.nest hatch <host egg> 1000`, the guest
  eats 0.5 s later: one outcome on both games. Step 4: `coop.nest hatch <host egg> 100` right after the host's `snaps_tx` (coop.nest) went up (the hatch just after a 1 Hz snapshot: 0.91 s window without nest.hatch_now, 0.12 s at a random phase), the guest polled every 0.1 s
  (`coop.npc list` spawned proxies within 1.5 m, `coop.nest objs` the mirror's state): the time it shows the hatchling
  inside an intact mirror (the window where a click at the egg hits the hatchling).
* A hunt notice on the host ("+N DNA from X's hunt") comes only from a lethal MSG_DAMAGE_REQ of that guest on a host
  NPC (npc.cpp, dna_ledger::g_credit, 2.5 s); an egg's eat never gives one. Read it as "the guest's hit killed a
  creature", not "an egg paid DNA".

## Frame cap, wrapper, notes for the player, names, badges (2026-11-12, fix/w48-reports)
<a id="testing-frame-cap"></a>

* `kit_frame_limit` (warm, creature, ~1 min, BUG-0779): `mem.ptr App::FrameLimit_ptr 0x3C 0xB0` is the game's
  kFrameLimitMS; `mem.write` 50 ms into it on the host ("another program"), then `frame.interval reset` /
  `frame.interval` (the Present interval statistic of SporeKit) over 10 s: 48.9 ms with the fix,
  `SPORE_FIX_OFF=kit.framelimit` written back to 16 ms (14.3 ms). The GOG 2024 lab games' own value is 16 ms (60
  fps), not 33 (docs/02-modkit.md#modkit-frame-limit).
* `kit_wrapper_cap` (cold, ~3 min, BUG-0779): copies the bottle's 32-bit DXVK d3d9.dll (syswow64) into the lane's
  SporebinEP1 with a dxvk.conf `d3d9.maxFrameRate = 30` and `[sporekit] frame_ms=0`; measures SporeKit alone (`[mods]
  load=none`), SporeKit + coop in the menu, both games hosting (33.3 ms each), a control without dxvk.conf (4.1 ms,
  245 fps) and `[sporekit] vsync=1` (the log line; 16.9 ms on the 60 Hz headless display). It puts the folder and
  sporekit.ini back in a `finally`; it refuses to run when the lane already has a d3d9.dll or dxvk.conf.
* `env_notes` (creature, ~1.5 min, BUG-0782 / BUG-0779): build/test/rtsshooks.dll (tests/dll/stand_in.c, built by
  `make`) copied into the game folder and loaded by `kit.test.loadlib rtsshooks.dll`: `other hooks` names RivaTuner,
  `env` has the `advice:` line, a toast within 15 s; kFrameLimitMS 0 on the host: the uncapped notice at the next
  minute line (the host ran 62-70 fps with two games on the machine). `SPORE_FIX_OFF=core.rtss_note` /
  `core.uncapped_note`: no toast.
* `name_nonlatin` (creature, ~5 min, BUG-0897): the guest's name typed into the name step (`coop.uistate first`,
  `text` = WM_CHAR, Cyrillic passes), then coop.ini written as UTF-8 and as cp1251 before a cold start of both games
  and `coop.name reload` (the lab's join names the guest Bob). The host's roster (`coop.status` `version <id>
  '<name>'`), lobby rows (the window must be opened and refreshed: a closed window keeps the rows of its last
  refresh) and the join toast. Wine's ANSI page is 1252: a cp1251 file reads as other letters (`Îëüãà`), on a
  Russian Windows as the name. A hand edit of coop.ini while the game runs is read wrongly after SporeKit converted
  the file in that run (it remembers the file as UTF-16): edit settings files with the game closed. Quitting the
  guest's game (`quit`) during a test once took the host's game of the same bottle with it.
* `space_badges_rejoin` (space, ~2 min, BUG-0786): `coop.space badges` (rank, every `badge <id> <state>`, `stage`,
  `event <k> <n>`), `badges event 2 60` (AddToBadgeProgress: the game's own Update then gives the badges whose
  counters are met), `badges give <id>` (GiveBadge), `badges kept` on the host. The guest's game is closed and
  started again between its leave and its join (BADGES_RESTART=1, default): a rejoin from the same game faults at the
  load after a badge was earned (BUG-0956). The game goes on with a badge chain by itself after the restore (B8E0B054
  4 -> 2, 055 2 -> 1, 056 1 -> 0): the test compares the earned set (state < 2), not every state.
* `coop.abilities reach` (the play bots poll it) called the game's Ability_RangeScale without its creature argument
  (cdecl float(int kind, creature*)): harmless while the stack slot held 0, a fault at 0xD38A56 and both play_creature
  bots hung once other code changed the stack (BUG-0957, fixed). A test command that calls the game is checked against
  the disassembly like mod code.
## Freed blocks, round 2: the scenario until it happened, hooks for Civ, the monitor's puppet health (2026-11-12, fix/w48-freed2)
<a id="testing-freed2-w48"></a>

* `defer_identity` (BUG-0825): the queued puppet's block came back in about 1 of 3 rounds (a run of 6 rounds of 150
  frames had none in half the runs: rel/0.7.13 20261112-031338, 20261112-041619 #2). Now a hunt is 300 frames and a
  round without a reuse is inconclusive: the test plays another, up to 16 rounds within 9 minutes (`--tries`,
  `--minutes`); the hits came in rounds 2-3 (lab 20261112-045530-2). The misses of a hunt made during the cinematic
  are queued by the deferred destroy anyway (the host's `deferred=` grows by ~250 a round), so they do not go back to
  the game before the cinematic ends either.
* `coop.npc reusehunt ... k`: the misses stay alive until the hunt ends (then destroyed); `e<N>`: a try every N frames;
  `coop.npc reusehunt` prints `kept=`.
* `coop.civ vehhold 1|0` (guest): the host's vehicle states are not taken (as during the host's editors).
  `coop.civ reusehunt npc|any|<mirror id> [frames]` (guest): the game removes a mirror's vehicle (kill_local), then
  once a frame a vehicle of its kind is made for the guest's own civilization 40 m away until one gets the block (it
  came back on try 2 in 3 of 4 rounds); `coop.civ reusehunt` alone prints the hit, its place and `bound_as=`. Test
  `civ_mirror_lifetime` (BUG-0951): a regression guard, it passes with the switch off too (prune_gone).
* `npc_herd_identity` takes no body (` DEAD` in the list) as a candidate: a body the guest's game removed is not made
  again by design (BUG-0383), which BUG-0952 was.
* Monitor `puppet_hp` (BUG-0953): the two lines in a row must be off the same way; lines at a revive and at the killing
  blow (the state lag of ~0.15 s, opposite directions) are no violation. `php_same_way=0`: the rule before.
## Cell C1 and the partner pass: tests of 0.7.13 (2026-11-12, fix/w48-cell)
<a id="testing-cell-c1"></a>

Tests of package C1 (docs/plan-0.7.13.md), each with its twin switch (`SPORE_FIX_OFF=<switch>` must FAIL), ~1 min each
on a warm-free lane (30 s of start):
* `cell_ko_scale` (`coop_cell_ko_scale.py`, BUG-0798, `cell.down_scale`): the guest knocked out 15 m from the host,
  the host's food crosses a level line; the guest's own position times its world scale (`coop.pool scalepos`) must
  stay put, then the host next to it revives it. A level change divides every distance by 3 (level 1 -> 2): two cells
  6 m apart are 2 m apart after it, inside the revive distance (~3 m): start farther apart or the revive comes by itself.
* `cell_ko_poison` / `_guest` (`coop_cell_ko_poison.py --who host|guest`, BUG-0799, `cell.ko_no_poison`): the poison
  part is grafted (`coop.pool borrow poison graft [p<id>]`); the host's avatar and the guest's puppet share the
  fixture's model data, so BOTH make clouds once one has the graft: count by maker (`coop.pool borrow status x p<id>`
  `clouds_made=` own avatar / `puppet_clouds=` partners', the game's cloud maker calls) and by distance (clouds within
  3 m of the knocked-out cell). Keep the other player invulnerable and far (`coop.pool invulnfor`): the clouds knocked
  the guest out in one run, then the host had no helper and died instead of a knockout.
* `cell_kill_refused` (BUG-0821, `cell.kill_refused`): a knocked-out guest's lethal bite in flight (`coop.pool sendact
  c<key> break`) is refused, the host revives the guest at once (`coop.pool tp 1 0 <id>`), then the guest's real
  lethal bite (`coop.pool kill c<key>`, hp 1 given by `npcflag` only then: a creature with hp 1 is eaten by NPCs)
  must kill it in the host's game. A guest's ACT_BREAK is replayed with the damage raised to the host's hp
  (guest_attack): a host creature with more hp than the mirror showed still dies, so "the game spares it" cannot be
  made with hp alone.
* `cell_swallow_gone` (BUG-0827, `cell.swallow_gone`): `coop.pool swallow c<key> 10` on a host creature next to the
  guest; the creature must be gone in the host's game within 6 s.
* `cell_poison_touch` (BUG-0835, `cell.poison_not_eaten`): the host's grafted clouds, the guest put onto each new one
  (`coop.pool swimto c<key> tp 0`); 0.8 s later the cloud must still be in the host's game (a quarter may end by
  themselves).
* `cell_spawn_slots` (BUG-0792, `cell.spawn_slots`, three players in one lane, ~1.5 min, `multi`): both guests
  knocked out 60 m away respawn next to the host; then a save and share reloads both guests. Each guest's own game
  compares its cell with the other guest's (`coop.pool scalepos p<id>`).
* `cell_meta_only` (BUG-0802, `creations.meta_only`): `coop.creations sendmeta cell [n]` sends our cell's bundle with
  its metadata record only (what a 0.7.12 guest sent after renaming a cell whose model is elsewhere). The fixture's
  cell (4DA56CA5) is the same key in both profiles: its bundle has 0 records (everybody has it).
* `cell_puppet_stops` (BUG-0887, `drive.cell_fall`, SPORE_NET=player): `coop.bodyrec start kinds p` records the
  players' cells only (a Cell pool's mirrors are hundreds of rows a frame: the 400 000-row buffer held 16 s). A cell's
  stop is soft (it slows down over ~1 s and drifts at 0.2-0.4 m/s), so the test turns it back and forth and measures
  how far the host's copy is AHEAD of the guest's own cell along the way it swam 0.25 s before.
* `partner_pass` (BUG-0913, `creature.partner_pass`, creature fixture, ~4 min): per animal (not of the players'
  family: the nest's own species, `fam=1` in the guest's `coop.npc list`, gives key 1 status 12) the host's creature is
  put 1 m from its centre (`coop.npc gonpc <id> 1.0`); the guest takes the animal as its target from the animal's
  other side (a real click: there the host's creature is behind it, so the target is set with the fix or without),
  then is put 6 m behind the host's creature on the line through it (`coop.npc gopos`) and presses the attack key
  (real input; pressed again when the walk did not start: a press now and then does nothing in both builds): the
  game's gap (`coop.abilities reach`) must come within the bite's reach. Then from behind again, the camera turned to
  the animal (right-drag), a real click on the animal: the game's target field (+0xE7C = creature + 0x5A8). Judged:
  walks with the host's creature under 1.8 m from the animal's centre and under 0.5 m off the way; clicks with it
  within 90 px of the click point and nearer. The geometry matters: with the host's creature 2.5 m from the animal
  the guest's walk goes round it in both builds; at 1.0-1.5 m it stops 1.4 m short behind it (fix off). Before
  the judged part: `coop.find rivals 1` and (`--ff`) friendly fire on must switch the skipping off.
  `coop_avatar_stale_target.py` switches `creature.partner_pass` off on the host: it needs a click on the partner.

## The badge rejoin crash, city owners across a host's load, world_queue part 4 (2026-11-12, fix/w48-new)
<a id="testing-modal-list-owners"></a>

* `coop_dead_modal_list.py` (suite `dead_modal_list`, warm, space): `coop.deadmodal list` on the guest puts a destroyed
  object (vtable slots 0x65) under a fake modal window in the window manager's list +0x81C and pops the modal window
  through the game's PopModal (WM vt 0x78). PASS: the window manager ends with no modal window and nothing listed, no
  fault. `SPORE_FIX_OFF=game.dead_modal_list`: PopModal calls 0x65, the guest faults (FAIL). BUG-0956.
* `space_badges_rejoin` with `BADGES_RESTART=0` is the real-game reproduction (crash rate 9 of 10 under a loaded machine
  in the morning, about 1 of 3 later at load 4); `BADGES_LISTENERS=1` prints `coop.msglisteners` at the start,
  before the leave and in the galaxy menu.
* Pitfall: a crash with esp outside the stack can end the game without a line in its log (Wine refuses the dispatch
  before the vectored handlers): look for "Exception frame is not in stack limits" in out/run.N.log of the worktree.
* `coop_civ_owners_reload.py` (suite `civ_owners_reload`, warm, civ_npc, ~1.5 min): the host buys the NPC city nearest
  its capital, the guest the next one, the host goes to the galaxy menu (`coop.menu` saves) and loads the same slot
  (read from `coop.civ tables` `kept: key=`); the owners by position on both games must be those of before.
  `SPORE_FIX_OFF=civ.owners_kept`: the host's purchase becomes the guest's (FAIL). BUG-0950.
* `world_queue` part 4 (BUG-0954): since BUG-0508 the host's evolution goes in place for a guest in its own editor;
  part 4 checks that no world is sent then, and shares the host's world with `coop.share` while the guest is still in
  its editor for the BUG-0074 check. world.world_reset off failed (retired in 0.7.15, BUG-1138: FAIL run 20261112-065338:world_queue) now works like `--without world_reset` (FAIL).

## Creature package C2 of 0.7.13: tests and their switches (2026-11-12, fix/w48-creature)
<a id="testing-c2-creature-0713"></a>

| Suite | Test | Ticket | Switch (its FAIL twin) | What it reads |
|---|---|---|---|---|
| `social_leave_meter` | `coop_creature_social_leave.py --meter` | BUG-0808 | `social.meter_end` | the game's social meter object on the guest (`coop.social meter` visible=) after `coop.leave` |
| `social_leave_host` | `coop_creature_social_leave.py` | BUG-0831 | `social.forget_leaver` | the host's Kook's animations after the guest left (`coop.npc cur`): a prompt started again or the fail reaction 53685D8F |
| `dna_away_bar` | `coop_dna_away_bar.py` (over `SPORE_NET="delay=250"`) | BUG-0829 | `core.solo_await` | both games' DNA and evolution bar (`coop.dna bar`) after the host's away time |
| `attacker_owner` | `coop_attacker_owner.py` | BUG-0790 | `creature.attacker_owner` | the attacker of a UFO's hit in `coop.hp dmglog` against the UFO object |
| `creature_flock_forget` | `coop_creature_flock_forget.py` (~8 min: two summon events of ~2 min each) | BUG-0800 | `creature.flock_forget` | the host's flock members (pack, positions) through and after the host's own summon event |
| `nest_mirror_epoch` | `coop_nest_mirror_epoch.py` | BUG-0833 | `nest.mirror_epoch` | the old egg mirrors' memory after `coop.share` (vtable 0x14719B0, refcount +8 not above the game's own 3, serial +0x24) |
| `creature_mating_far` (extended) | `coop_creature_mating_far.py` | BUG-0815 probe | none | the mate 11 m from the nest after the call, a real click, the egg cinematic |
| `nest_target_probe` (extended) | `coop_nest_target_probe.py` | BUG-0881 probe | none | the guest's NestHerdFor(1) and migration state at 10 places during the host's migration, the nests' brain ranges |
| `npc_nan_vel` | `coop_npc_nan_vel.py` | BUG-0894 | `game.finite_vel` | the guest's proxies' game positions (`coop.npc list` at=) during NaN velocities |

Test commands added: `coop.social games` (host: the social games and their prompts' animations), `coop.hp ufohit
<player> <dmg>` (host: the nearest UFO's combatant hits that player's puppet through the TakeDamage hook), `coop.npc
nanvel <s> [id|-1] [air]` (host: the NPC states sent carry a NaN velocity, optionally the in-the-air flag),
`coop.npc place <id> x y z` (host: the game's teleport of an NPC), `coop.puppet speed` / `coop.puppet speedset <v>`
(the game's desired / standard speed of each Creature puppet; set and read in the same frame).

* `coop_creature_social_leave.py`: a prompt the Kook is performing when the guest leaves plays to its end; only a new
  start counts (the first version counted it and failed with the fix on, lab 20261112-072244).
* `coop_dna_away_bar.py` needs the latency: on a clean link the stale host total arrives too rarely to fail; with
  250 ms one way and the host's DNA changing every 0.1 s it failed in the first run.
* `coop_nest_mirror_epoch.py`: a live mirror egg holds ~19 references, so "fell by two since before the load" passed
  with the switch off (lab 20261112-075547); the check is the absolute count against the 3 the game keeps on a
  destroyed egg.
* `coop_creature_mating_far.py`: the game walks the picked mate back to the nest within 2 s; the probe puts it out
  again after the Mating Call, right before the click.
* `creature_flock_forget` takes ~6 min (two summon events); a summoned flock leaves the pack at the event's end, so the
  test checks where the host's own flock goes during its event, not that it stays.
## Tribe and Civ of 0.7.13 T1: purchases, growth, party music, refunds, a modal box (2026-11-12, fix/w48-tribe-civ)
<a id="testing-t1-tribe-civ"></a>

* `tribe_baby_pair` (BUG-0824, `tribe.baby_pair`, ~1.5 min): which member is whose follows the turn split, so the
  test spawns members (`coop.tribe spawn 1`) until the last new one is the host's: the next unclaimed one is the
  guest's, and a wrongly paired purchase shows as owner 1. Real clicks on the hut (`coop.targets objs`, the `hut..p`
  row). `coop.tribe anims` prints `baby_pair fix= seen= own= other= none= waiting=` and how the last baby went.
  `coop.effects log on` shows the hut effect 0xDB6F2233 ("sent world id") and its relayed start ("played on other").
* `tribe_member_age_rejoin` (BUG-0857, `tribe.mirror_grow`, ~2 min): a rejoin 12 s after a baby's birth takes 9 s
  (`coop.leave`, the join command, the world from the menu); the baby grows up 57-59 s after its birth.
* `tribe_party_editor` (BUG-0890, `tribe.party_stop`, ~1.5 min): `coop.vote editor` on the guest opens the guest's
  own editor at once (the host plays on in Tribe); on the host it opens only the host's (no ready button, no offer on
  the guest). The host's party ends 15-20 s after it started; the party itself does not start in about 1 of 6 runs
  (the members do not reach the fire in 60 s): run it again.
* `civ_build_refund` (BUG-0807, `civ.build_refund`, SPORE_NET="delay=300", ~1.5 min): the delay makes the guest's
  build of the last plot reach the host after the host's own (without it the host's building reached the guest
  first and the guest's game had no plot left: "no free slot").
* `ui_modal_tribe` (BUG-0858, `core.ui_modal_edit`, ~1 min): `coop.save hold` keeps the "game saved" box up in
  Tribe (the window manager's modal window, input lock 0); the co-op window's Settings button must change the page.
* `tribe_member_moves` (BUG-0841, evidence) and `tribe_pens` (BUG-0856, evidence) print what they read: members that
  changed tribes (`coop.tribe` `member_moves=`), every tribe's +0x19C4 / +0x19C8 (NPC villages have none).
* The campaign (coop_campaign.py, every stage change) checks that the spacecraft (96B24187) and City Hall (99E92F05)
  editors come up within 15 s of their vote (BUG-0855): an `editor` finding otherwise. Creature's editors are not
  checked (they may wait for a cinematic, BUG-0404). campaign_space with `core.editor_own_pause` off: 61 s, FAIL.
## Tribe mirrors' looks: hunger, throws, poses, the hold; play_tribe's game-over rule (2026-11-12, fix/w48-tribe-mirrors)
<a id="testing-tribe-mirror-looks"></a>

docs/re/tribe.md#tribe-mirror-looks. All on the tribe fixture, 3-5 min each.

* `tribe_mirror_hunger` (BUG-0935): the guest sets its mirrors' hunger to 0 (`coop.tribe hunger <id> 0`: the game's
  setter, what minutes of its own update leave) and the host one member's to 40; the `hunger=` of the `coop.tribe`
  rows must agree within 3 after 5 s. Key frame `roster`. `SPORE_FIX_OFF=tribe.mirror_hunger` fails.
* `tribe_member_air` (BUG-0946 added): after blows of 60 / 100 / 140 on the host's leader the guest's mirror must be
  over 2.5 m over its own ground after 2 of the 3 (sampled ~4 times a second through the console: the top is often
  missed, 2.0-4.9 m seen with the fix, 0.04 m without); key frame `toss` of kind sameview 0.75 s after the second blow.
  `SPORE_FIX_OFF=tribe.mirror_air` fails. The water part keeps its allowed monitor finding (BUG-0945).
* `tribe_mirror_idle` / `tribe_mirror_hold` (coop_tribe_mirror_idle.py --part idle | hold; BUG-0936 / BUG-0914): 120 s
  of `coop.tribe anims` on both games twice a second with 4 more members. idle: samples where the host's member is in
  its own idle choice (the same animation two samples in a row) and the mirror plays it or a locomotion idle / walk.
  hold: the natural holds are only printed (the mirror's own game takes the item itself in the work and change
  animations: 60-70 % "held" with the fix off, 78-80 % on: no measure); the check is three rounds of the host's chief
  taking its staff (`coop.tribe hand <id> <item>`, its item or 17, the game's attach; or a gesture holding it already)
  and putting it back (`hand <id> end`): the guest's copy must hold it within 4 s of each take (0 of 3 with the fix off)
  and be back in the grip (or hold it as the host does) within 3.5 s of each end. Key frames `rest` (16 m from the village), `swing` (12 m from the chief
  in a natural hold) and `hold` (10 m, in the first round: the staff forward on both screens; upright on the guest
  with the fix off). The chief may have put its staff away (item 0) for minutes: the test gives it the staff.
* `tribe_gameover_partner` (BUG-0922): the host's own members knocked out (5000 hp blows) while the guest's live: no
  caption on the host (the game counts the guest's members, 20 s); then the guest's members too, with 100 hp blows;
  the caption must be closed by play_tribe's rule (`play_tribe.GameOver`, the caption `coop.ui find "Alas"` up 3 s)
  within 25 s. `PLAY_TRIBE_OLD_GAMEOVER=1` is the rule before (no member of the player tribe with hp > 0 for 15 s).
  play_tribe itself now presses OK on the caption, closes one left at the end before its `end` key frame and checks
  that the host never sat in the caption for 25 s.
* `tribe_form_ground_rejoin` (coop_tribe_form_ground.py --rejoin; BUG-0947): the host's game forms an NPC village, the
  guest makes its copy live, then leaves and joins again (it loads the host's world with the village) and the two
  grounds round the village are compared again (limit 0.5 m; 7.95 m on the 50 m ring with the fix off). On a
  difference it prints the stamps within 80 m on both (`coop.terrain list`), the guest's extra ones' prop keys
  (`coop.terrain raw`) and the grounds after the host applied that stamp live (`coop.terrain stamp <template id>
  <key instance> <key group>`, new). `SPORE_FIX_OFF=tribe.village_load_stamp` fails.
* `coop.terrain` callers (`from 0x...`) are GOG 2024 VAs now; before 2026-11-12 they were 0x400000 too high.

## Net and session of 0.7.13 N1: unit cases and two lab tests (2026-11-12, fix/w48-net)
<a id="testing-n1-net"></a>

* `net_tests`: `test_name_clean` (BUG-0774), `test_discovery_source` (BUG-0776, a `FakeNet` transport that keeps the
  address of every datagram sent), `test_halfopen` (BUG-0778: 16 header-only datagrams or 16 refused HELLOs, then a
  real guest), `test_restart_in_callback` (BUG-0861: leave + host, host, leave + join elsewhere inside the guest's
  cb.connected). Each fails with `net_tests --off name_clean|lan_only_disc|halfopen_cap|restart_gen`.
* `validate_tests`: `test_world_path` (BUG-0785, `world_path::safe_rel`), `test_planet_rx` (BUG-0886,
  `realign::PlanetRx`), `test_task_drop` (BUG-0860, `sk::drop_tasks` with a mutex that counts a lock taken while it is
  held: the deadlock without hanging the test). All fail with `validate_tests --nofix`.
* Lab `vote_leaver` (coop_vote_leaver.py, warm, ~3 min): two scripted guests (coop_net_robust.Peer, they never send a
  player state) on the host of a two-game session; the first presses ready and leaves, the second gets its id; the
  vote must wait for it. A regression test: it passes on 0.7.12 too (BUG-0772 not reproduced: the host's
  player_join makes the Remote, so player_leave erases the flag; lab 20261112-111316). Lab `net_names` (coop_net_names.py): a scripted
  guest with a newline, control and broken bytes in its HELLO name; the host's roster row and both games' logs
  (`SPORE_FIX_OFF=net.name_clean` fails). `coop_net_robust.Peer(name)` takes bytes for a raw name.
* Not on game instances, on purpose: LAN discovery from the internet, the half-open flood and a restart inside a
  callback need addresses or callbacks a lab lane cannot make; a late realign chunk needs a reordering the lab's
  netem does not give on demand. The unit cases drive the real Session / receiver code.

## Trust and install: uninstall, the setup close race, version resources, LAA (2026-11-12, fix/w48-trust)
<a id="testing-trust-install"></a>

* `win_unit` without a lane: `SPORE_WIN_UNIT_PREFIX=build/wineprefix python3 tools/tests/win_unit.py [--old-...]` runs
  `build/win_tests.exe` with a Bottles runner's wine (soda-11.0-10, or `SPORE_WINE=<binary>`) in a private prefix
  under the repository (~3 min the first time, the prefix is made on the fly; ~1.5 min later). No game, no lane,
  no Bottles: for installer and updater packages that need no lab.
* `test_uninstall` (BUG-0851, `--old-uninstall`, setup `/olduninstall`): (a) loader missing, `steam_api_orig.dll`
  there: the game's file comes back; (b) `mods\coop.dll` held open: failure naming it, the next try succeeds;
  (c) a player's `mine.sym` survives; (d) the update lock held by another thread: refused, nothing changed;
  (e) no `steam_api_orig.dll`: refused, nothing removed; (f) a half removed install still offers Uninstall.
* `test_uninstall_bat` (BUG-0851, `--ubat`; `--old-uninstall` runs the uninstall.bat of 572c8e68): a
  `steam_api.dll` Steam put back stays, `mods\coop.dll` goes, with and without `SporeCoopSetup.exe` next to it.
  Wine's `findstr` misses a string inside one long binary "line": the loader carries its tag as a line of its own
  (`\r\nsporekit-loader (SporeCoop)\r\n`, loader.c) for uninstall.bat. Wine's `fc` has no `/b` (exit 2 always).
* `test_setup_close` (BUG-0853, `--old-closewait`): `SPORECOOP_SETUP_TEST_DONE_DELAY=2000` holds the setup's
  WM_DONE 2 s after the last file; the test waits for the Close button to be enabled again before its final
  WM_CLOSE. The old wait (all files new, then one WM_CLOSE) now always fails (`CHECK(ended)`).
* `tools_selftest.py laa` (BUG-0862, `SELFTEST_LAA=<old copy>`): tools/laa.py on a fake PE32; checked by hand on a
  copy of the GOG 2024 exe: 2 bytes change (Characteristics 0x0102 -> 0x0122, checksum 0x017c5d61 -> 0x017c5d81),
  `code_sha256` stays 5a8267b2..., restore gives dc04aee5... again. The PE checksum code matches Wine's notepad.exe.
* `tools_selftest.py symlist` (BUG-0851): `upd::kSymbolFiles` and uninstall.bat name every `data/symbols/*.sym`.
* `tools/pe_version.py --expect X.Y.Z <files>` (BUG-0784, in tools/package.sh): every release binary has a
  VERSIONINFO of the version. `--repro-sha256`: two builds of one commit in different folders give equal values
  (the raw files differ in 10 bytes: two time stamps and the CodeView GUID).
## Labels and portraits: tag_camera, tag_height, find_layout, hud_portrait (2026-11-12, fix/w48-labels)
<a id="testing-labels-b1b"></a>

BUG-0948, BUG-0929, BUG-0949, BUG-0937 (0.7.13 B1b). All on the creature fixture, the guest's screen, ~1-1.5 min each.
* `tag_camera` (`coop_tag_camera.py --limit 0`, suite full now): see [the camera turn](#testing-labels-camera-turn).
  The tag's colour is picked first: shots with the name tags off at rest and after a turn each way, the host takes
  the palette colour (not red, blue or pink) the scene has fewest pixels of, purple and cyan first on a tie
  (`coop.find color`; put back at the end; orange matched the leaves of a tree the calibration did not see, lab
  20261112-124933).
  A guest creature with yellow stripes was read as the yellow tag, the mating call's pink hearts as a pink one. A
  turn shot counts as over the body when the tag's middle is within the columns of the red creature nearest to it
  (a close creature is wide: its middle is not where its head is; its columns may have shaded gaps up to 80 px). `kit.cam` (SporeKit) prints how often and how far
  the live viewer was off the drawn camera; with the fix 120 overlay passes of a run's turns differ, 0 at rest.
* `tag_height` (`coop_tag_camera.py --turns 0 --gap 0.7`): the gap between the tag's lowest row and the top of the
  partner's body in the shots at rest, in metres by the game's own projection (`coop.find project` of the partner's
  point and 1 m over it). The body's top is walked up from the partner's own projected point: a scan down from the
  tag took the red eyes of a background NPC for the body (an off run passed, lab 20261112-123541). 0.43 m with the
  fix, 1.04 m without.
* `find_layout` (`coop_find_layout.py`): made-up partners (`coop.find ghost <id> x y z [name]`) placed with the guest's
  camera axes and the game's screen ray of a pixel (`coop.cam <x> <y>`): two arrows in one direction, one tag under the
  minimap (window 0x0190722E), one under a message card (`coop.say` on the host), one just above the bottom bar.
  `coop.find boxes` lists the labels as drawn and the UI boxes; the shot is checked for the hidden tag's colour inside
  the minimap. Ghost ids 5 (purple, the colour of id 5 without a table entry), 201, 202, 206, 207.
* `hud_portrait` (`coop_hud_portrait.py`): `coop.portrait` (same=1: the portrait window's image is the game's image of
  the avatar's species png) and the portrait's rectangle (`coop.ui where 03D99151`) cut from shots before and after
  `coop.creations next creature`.
* FAIL / PASS runs: in the tickets. Pitfall: a lab run with several switches in `SPORE_FIX_OFF` turns them all off for
  every test of the run; the tickets name runs with only the ticket's switch off.
## Package P1 / G1 of 0.7.13: tool fixes, tests that judge the game, two captains in one adventure (2026-11-12, fix/w48-small)
<a id="testing-p1-g1"></a>

* `kit_stackvm` (`kit_freeze.py --case stackvm`, BUG-0880, one game at the menu, 20 s): `kit.test.stackvm 300 5000`
  takes 300 stack snapshots of the main thread while it allocates, protects and frees 64 KB blocks for 5 s (Wine's
  virtual memory lock); every snapshot must come back within 2 s, `vq_suspended=0` (VirtualQuery calls made while the
  main thread was suspended), frames go on. `SPORE_FIX_OFF=stackvq` fails on the count (600 calls); the hang itself did
  not happen in 300 snapshots under Wine (the count is the structural check the ticket allowed).
* `kit_wheel` (`--case wheel`, BUG-0859): Shift / Ctrl held by `key shift down` then `wheel`: the game window's procedure
  gets MK_SHIFT / MK_CONTROL in WM_MOUSEWHEEL (`kit.test.wheel`: the last wheel message the subclassed window procedure
  saw). `SPORE_FIX_OFF=wheelmk` fails.
* `ui_bad_arg` (`coop_ui_bad_arg.py`, BUG-0812, one game at the menu): window addresses still work, a control id is
  its window, numbers no window of the tree has (the menu has a window with control id 00000010: the test takes only
  numbers absent from `coop.ui tree 40 all`) answer "no window", no fault. `SPORE_FIX_OFF=core.ui_window_arg` crashes
  the game at the first control id (a crash report: the expected FAIL).
* `census_leave` (`coop_census_leave.py`, BUG-0885, creature, warm): the guest posts the quit to the galaxy menu
  (`coop.menu`) and asks `coop.census all` until its mode changes: every census in that window must list 0 objects
  (`st phase changing=1`; the header now has `gamemode=` and `leaving=`). The window is about one census long (a full
  census of 789 rows takes most of it). `SPORE_FIX_OFF=census.census_live` fails.
* `tribe_guest_eat` (`coop_tribe_guest_eat.py`, BUG-0889, tribe, ~1.2 min): the guest's member (owner = its id in the
  host's `coop.tribe` rows) made hungry in the host's game (`coop.tribe hunger <id> 15`) eats there by itself within
  ~16 s; the guest's mirror must be as hungry before the meal and as fed after it, and play the meal's animation (the
  host's member's `bhv=` while its hunger rose). tribe.mirror_anims + tribe.mirror_hunger off failed (tribe.mirror_anims retired in 0.7.15, BUG-1138: FAIL run 20261105-112215:tribe_mirror_anims).
* `social_console` (BUG-0891): the social abilities' animations come from the game (`coop.social abil -1` prints
  `anim=`, GetAnimationID(0)); the guest's avatar and the host's puppet of it (`coop.npc cur` prints `cur avatar` and
  `cur p<id>`) must play none of them while the cheat console is open and one after it closed (a social ability cools
  down: the press is repeated). social.text off failed (retired in 0.7.15, BUG-1138: FAIL run 20261112-122958:social_console) (the ability plays on both games).
* `cell_guest_bite` (BUG-0888): pool.guestbite_type off failed (retired in 0.7.15, BUG-1138: FAIL run 20261028-235236:cell_guest_bite) alone passes (the switch is read on the hand-made
  path only); cell.guest_hit_game + pool.guestbite_type off failed (pool.guestbite_type retired in 0.7.15, BUG-1138: FAIL run 20261028-235236:cell_guest_bite) at the rock and the meat; SPORE_CELL_FIX=0
  now also switches cell.guest_hit_game off.
* `adventure_duo` (`coop_adventure_duo.py`, BUG-0845 / BUG-0789, cold, ~4 min): host and guest join at the galaxy menu,
  the guest starts the tutorial adventure first, then the host. Each game plays its own copy of the adventure (the
  scenario resource key differs, so the place ids differ and no puppet is made): the test gives both one place id
  (`coop.adventure place <hex>`) for the fork's case, a partner's captain as a puppet in the scenario. The intro card
  holds the play state at 1 until Enter (then 3); `coop.adventure act 1` (JumpToAct) then changes the act on both. The
  sky: the host's captain put 200 m away moved its sky by about 14 degrees; the guest's must stay its own
  (wsync.tod + wsync.adventure_sky off failed (wsync.tod retired in 0.7.15, BUG-1138: FAIL run 20261104-205648:wsync_transitions): 0.0 degrees from the host's). `adventure_duo_host_first`: the
  host enters first.
* `perf_readable` (`perf_readable.py`, BUG-0791, extended, `_tribe`, `_civ_npc`): readable() calls a frame and their cost
  (`coop.perf readable`, `extra <n>` more VirtualQuery per call); fails when readable() takes 5 % of the frame.

## partner_pass judges what stopped a walk; cell_coop stops the host first; cell_partner_poison (2026-11-12, fix/w48-pass)
<a id="testing-partner-pass-judged"></a>

* `partner_pass` (BUG-0913) had passed on its branch by luck: the same build failed it 4 of 7 on lanes 6 / 7 (lab
  20261112-111650, -113440). Its walk check now says why a walk did not reach the animal: stopped within 2.5 m of the
  host's creature with nothing nearer is the BUG-0913 stop (fail); a press that never moves the avatar (the game's
  quirk, desired speed > 0 and moved 0 m) or a stop at another animal is tried again from 4.5 and 8 m behind the
  host and not judged if it happens there too; a bite that landed between two samples (the animal's health in the
  host's game went down) counts as reached. A click that took nothing or another animal is not judged (one on the
  partner fails). The target click from the animal's other side is aimed and sent up to 3 times, the stance set with
  `twoinst.set_stance`, and after a long jump of the host the test waits until the guest draws it there (the monitor's
  `drawn` gate caught a 90 m jump once). docs/re/creature.md#creature-partner-pass-rel.
* `cell_coop`: the host's cell is stopped (`coop.pool goto 0 0`) before the guest is put 9 m away for the knockout. Its
  last test swim (+18 +18 at ~2.4 m/s) went on, and once it passed 3.1 m from the guest and revived it 2.0 s after the
  knockout, before the check read `downed` (lab 20261112-094823: "a lethal bite knocks the guest out (downed 0, hp 4)").
  A flake of the test, not a C1 regression (the guest's game logged the knockout, then "Alice revived Bob").
* `cell_partner_poison` (BUG-0958, ~1 min): the host's cell gets the poison part, the guest is put onto 10 of the
  host's clouds; its hp must stay. Read the guest's hp BEFORE the part is given: its clouds start within 2 s and hit a
  guest 3 m away at once. `--who host` (extended) is a regression check only (the game never hurt the host's avatar
  with a guest's clouds), `--ff` prints the old behaviour. `coop.pool` line `cell_partner_poison:` names the last hit.
## Tests of B1c: leftovers of 0.7.12 (2026-11-12, fix/w48-rest)
<a id="testing-w48-rest"></a>

* Key frames wait for the games to settle (BUG-0924, [key frames](#testing-key-frames)): `twoinst.keyframe(...,
  settle=None)` first waits (at most `SPORE_KEYFRAME_SETTLE` s, default 20; `settle=0`: at once) until no game of the
  frame reports `busy:` cinematic, paused or loading in `coop.status`, nor an editor mode; a game still busy then is
  named in the manifest's `extra` (`busy host: editor`), and a wait of 1 s or more too (`waited 6.1 s ...`). Frames
  meant to show a busy moment pass `settle=0` (tribe_gameover_partner's and tribe_gameover_wait's `caption`,
  tribe_roster_cards). Each wait polls its own console connections (a bot thread may be using the test's). play_tribe
  turns each player's view to its own members before its `start` frame (it showed a bare slope 21 m away), play_civ
  shoots `start` after the session's money reached the guest. Test `keyframe_settle` (the guest's pause menu open
  6 s while a frame is asked for).
<a id="testing-civ-buy-race"></a>
* play_civ `buy` (BUG-0940): a purchase whose click came after another player took the last shared money is counted
  `buy_broke` (no vehicle, the city still the player's, nothing refused by the host, the money below the price-time
  value, no purchase sent by a guest: its own game refused the click), not a PROBLEM. `civ_buy_race` makes the race
  with play_civ's own Bot (a subclass spends the host's money between the bot's look at the button and its click).
* `stale_last_attacker` (BUG-0930): the NPC the puppet hit last (creature +0x5D0) after `coop.puppet respawn`, and the
  destroyed block's vtable (0x146A080) read every 0.1 s: freed within 6 s with the fix. `coop.staleref` now sizes the
  AI block 0x670 and lists the creature's cModifiers block (+0xB48) as its own kind `modifiers`.
* `menu_splash` (BUG-0938): cold, `twoinst.start(join_at=0.5, before_join=...)`: the guest's menu legal lines are put
  up (`coop.ui show <window> 1`) and it joins at once; the lab's guests reach their menu after the splash (polled 28 s:
  never drawn), so the natural moment is not reached by the lab's quick join.
* `tribe_gameover_wait` (BUG-0960): `coop.tribe pincer <id> <npc> 5000` on every player-tribe member; the host's
  caption came after 14 s in both runs; `busy: paused` on the guest is the game's own time manager.
* `tribe_roster_cards` (BUG-0961): the roster's card count is the size of the game UI's map ([0x169B2C8]+0x240 ->
  +0xA8), compared with `coop.tribe`'s member count on each game.
* `tribe_hold_only` (BUG-0962): both games' `coop.tribe anims` rows of the host's chief from two threads at ~20 Hz; a
  hold of the mirror's own = no host hold within 0.3 s of it. One came in the first 120 s window in the runs seen.
* `creature_far_family` (BUG-0932, a probe): the guest's `coop.npc gopos` 64-88 m from the nest and back, 4 rounds;
  the host's standing family NPCs (`coop.npc list`, `family`, spd 0) against the guest copies' `at=`; `--host-off 23`
  puts the host's creature 23 m from the nest first (the report's distance).
* `cell_own_load` (BUG-0915): since BUG-0345 / BUG-0638 a choice (choices.ini) holds only in a world recorded for it
  (worlds.ini); the test sets the guest's record (`coop.creations worlds set cell <inst>`), loads the world again
  (`coop.worldfix queue 1 0`) and restores the record at the end.
* `unit_parallel` (BUG-0969, ~1.5 min, NO_GAME): builds the net tests (build/host/net_tests_par) and runs 3 copies
  at once, 2 rounds. Native tests that use real sockets must not use a fixed port of the discovery range
  (kDefaultPort .. +19): the other lanes' games host there and answer a query to 127.0.0.1 within 10-14 ms, and the
  `unit` of another lane binds the same port. Host on port 0 and point `Discovery::ports` at `port()`.

## A creature put by a test inside a nest mound: walk_start (2026-11-12, fix/w48-walk)
<a id="testing-walk-start"></a>

* Pitfall (BUG-0964): a creature put at GetHeightAt near a nest (or on a rock's spot) is inside the mound's collision
  and Havok holds it in every direction: the attack key, a click on the ground, any WalkTo do nothing, for as long as
  it stays there (also after another teleport to the same place). It looked like "a press of the attack key that
  never starts the walk" in partner_pass (about 1 round in 5). `coop.npc gopos` puts the point onto the game's
  surface now (`tools.gopos_surface`; the median of five samples 1.2 m apart: the surface's ray cast hits creatures); a test that teleports with its own command (`coop.abilities put`,
  `goto`, game::teleport) near a nest must do the same (lift the creature, it falls onto the mound).
* `coop_creature_walk_start.py` (suite `walk_start`, ~3 min; `walk_start_solo`: the host's game alone, no session;
  `walk_start_walkin`: no teleport, the game walks the creature to each point, every fix off, extended): animals near
  the fixture's herds, the avatar put 6 m from each, the target set (`coop.abilities target <ptr> any`), the attack key:
  the avatar must move in its own game every time. A held press prints `coop.abilities walk raw`'s node, steering,
  nest and surface lines, a plain walk to the side / back / ahead (`coop.abilities walkto`) and a 2 m lift.
  `SPORE_FIX_OFF=tools.gopos_surface` fails (4 of 16, lab 20261112-143501).
* `coop.abilities walk` reads the game's view of a walk: behaviour node (ai +0x1D8), stimuli, the locomotion's request
  and speeds, the facing's cos to the goal; `raw` adds the steering (Locomotion_Steer called once), objects within
  5 m, the nearest nest with the terrain and surface radius, and the creature's dwords +0..+0x1700 (diff a held and a
  walking creature: only position and velocity differed).

## A handled fault of the game's audio init at boot (2026-11-12, fix/w48-walk)
<a id="testing-boot-audio-fault"></a>

* BUG-0967: `0xC0000005 at 0x011ECE4F (data 0x00000120)` right after `App::cSporeApp::Init -> 1`, before the galaxy
  menu, in the game's own audio init (FUN_011ECE30 with a null third argument; the rw::audio core, Snd9Service), in
  both games of a lane at once; the game goes on. Seen in 2 recorded runs (20261101-143943, 20261112-135150).
  `Checks.faults` (twoinst.py) lets a game pass whose only faults are this signature and prints it without the
  "total faults: N" the lab counts; `SPORE_BOOT_FAULT_STRICT=1` counts it again. tools_selftest `bootfault`.

## Civ: a guest's order on a wild creature (2026-11-12, fix/w48-civcmd)
<a id="testing-civ-wild-creature"></a>

* play_civ's "guest commands: sent N, the host executed N-k and rejected k": read the host's game log for
  `rejected command kind K`; since BUG-0325 the line names the target. `target kind 3 ... noun 018EB45E` is a wild
  creature (not synced in Civ): BUG-0970, fixed by `civ.creature_target` (the host's creature near there or a move).
  A purchase refused by the guest's own game (BUG-0940) is `buy_broke`, not a rejection.
* civ_guest_creature (fixture civ, ~1.5 min): the host's `coop.civ creatureshift <x y z> <r> <d>` sets its creatures
  around the guest's d m aside, the guest's `coop.civ attack <id> c<x>,<y>,<z>` orders the attack of its own creature
  there through its game's SetOrder. FAIL with SPORE_FIX_OFF=civ.creature_target (lab 20261112-165013), PASS
  20261112-164915.
* `coop.census creatures` prints the noun of each row (a citizen 0x18EB4B7 or a wild creature 0x18EB45E).
* `tribe_hold_guest` (BUG-0968 / BUG-0971, ~5 min): coop_tribe_hold_only.py `--who guest --windows 2`: the guest's
  chief (simulated by the host) sampled on both games; every host hold over 0.3 s must be the mirror's too. On a miss
  the test prints both games' rows around it and the guest's `coop.tribe holdtrace <id>` events (S / E start / end
  received, T / t bound / not (FFFFFFFF: no item), P / D tribe.hold_anim's play / the relay's skipped restart, O / C /
  M the mirror's own holds, R / r relayed starts, I the idle fix; docs/re/tribe.md#tribe-hold-missed). A host hold
  still open at a window's end counts for overlaps (a mirror's hold inside it is no hold "of its own"). The change
  animation 0x02C39200 comes 0.5-1 times in 2 min: `--changes N` (sample until N such holds) needed more than 12 min
  for 5, so no suite entry uses it. The BUG-0962 cut is checked at < 1.0 s (0.25 s tick: up to 0.85 s by design).

## Cell: a fall of several levels (2026-11-12, fix/w48-cellcull)
<a id="testing-cell-level-drop"></a>

* `coop_cell_level_drop.py` (suite `cell_level_drop`, Cell fixture, ~1.5 min): the guest leaves, goes to food 330
  alone and joins the host (food 0) again; its game must live and take the host's food. `--case solo` (suite
  `cell_level_drop_solo`, extended): the same fall in a game with no session. `cell.tile_cap` off failed (retired in 0.8.15)
  both (BUG-0975, docs/re/cell.md#cell-level-fall).
* The lab's warm reset after a Cell test that ended at a higher level (cell_particles at food 300+) is exactly
  this fall: before the fix it killed the guest and twoinst covered it with a cold start.

## Key frames: the calm wait, the framing helpers, header positions, flakes of the 0.7.13 final check (2026-11-12, fix/w48-fmisc)
<a id="testing-keyframe-framing"></a>

* `keyframe(..., calm=N)` (twoinst): after the busy wait, the games must also stay not busy for N s. The Cell intro
  of a guest that just joined (the meteor rock and the letterbox) stays on screen a few seconds after the game's
  cinematic and input lock end: the `play_cell` start frame was shot there in every run (6 of 6 sheets checked,
  BUG-0980); it now uses `calm=8`.
* `play_civ.frame_city({role: con}, pos)` answers a specialty question still up (`answer_specialty`, it pauses the
  game and covers the city) and pans each game's camera onto the city (W/A/S/D, `Player.look_at`);
  `play_tribe.frame_point({role: con}, pos)` centres each game's view through the minimap. The civ capture / buy and
  tribe conquest tests call them before their key frame (BUG-0981): before, the frames showed the capital or the home
  village and the colours or the fallen hut could not be checked by eye.
* `civ_capture_credit`: the unit tagged with the host's name inside the guest's captured city is the host's own
  vehicle, which the test puts by the city hall on purpose (`coop.civ vput`: "a host vehicle nearer"); the arrow
  "Alice NNN m" points at the host's view point, not at that vehicle. Not a bug.
* The guest's position in a Tribe / Civ frame header (0.0 0.0 0.0): in the RTS stages `coop.avatar`'s position is
  the player's pointer on the planet (modes.cpp rts_fill, `mouse_on_planet`); a test game whose mouse never moved
  over the window has none, so it stays at the origin. The picture is right; real players move the mouse.
* Flakes of the 0.7.13 final check (lab 20261112-175447, each passed 2 of 2 in 20261112-205503):
  * `adventure_duo_host_first` "3. the guest's game is in act 1 ((3, 0))": the guest's `coop.adventure act 1`
    came while its game had the input lock on (trace input_lock=1 18:55:55-18:56:06, an adventure cinematic); the
    queued JumpToAct likely did nothing then (inferred, not traced).
  * `env_notes` "the host's game tells the player it runs without its frame cap": the uncapped host ran at 22.8 fps
    (6 lanes busy); the note needs an average of 50 fps or more (diag_stats.cpp env_minute), so none came: right
    behaviour, the load starved the test.
  * `nest_target_probe` drawn gate 6.8 m (2 lines from s 130): the host game had hitches of 5.0 / 1.5 s at its
    start and 32-37 fps; not analysed further.
  * `tag_height` 1.19 m: the three stills measured the body top at y 461 / 558 / 532 for one tag at y 406-416; in
    still 2 the partner stands among look-alike creatures at a nest, the measured body is not the one under the
    tag (the median 106 px took two such stills). Not analysed further.
## Key frames and the fixture's notices (2026-11-12, fix/w48-fui)
<a id="testing-tag-cinematic"></a>

* Key frames after a wait (BUG-0984): the game says it plays again the moment its pause menu closes, but the menu
  (and a cinematic's end) still fades out for about a second; `twoinst.keyframe` now waits `SPORE_KEYFRAME_FADE`
  s (default 1.5, 0 = the old behaviour) more after any busy wait. The manifest entry carries `shot_t`.
* `tag_cinematic` (BUG-0985): the game's own PlayCinematic plays CRG_ClaimNest on the guest (busy
  cinematic,input_lock, its caption keeps it running until Enter); the overlay's last pass (`coop.find boxes`) is
  empty during it. `coop.fix find.cinematic off` draws the tags over the cutscene.
* The creature fixture's guest may swap to its own creation right after the join when the lane's worlds.ini has
  a record of it in this world (BUG-0928): its notice card "Bob plays its own creature '...'" is up for a few
  seconds and stacks above later cards. A test that places something under a notice card waits until no card is
  up first (find_layout, BUG-0978).
* `play_creature` can end in an evolution (the host's bot at the nest starts the vote, both games go into the
  editor together): the end key frame then says so (BUG-0986).
* `fixoff_clean` (BUG-0977): every fix off on the host alone right after the guest left, the commands the walk test
  sends and 30 address lookups (`coop.adapters stress`), 4 rounds; no fault. The fault log's `module calls:` line
  (return addresses into DLLs) named Wine's nsi.dll: core.adapters' off side, now unsafe (BUG-0977). `SPORE_PROBE_OFF=<prefix,...>` / `SPORE_PROBE_ON=<name,...>` bisect the switches.
## defer_identity and tribe_hold_guest after the 0.7.13 final check (2026-11-12, fix/w48-ftribe)
<a id="testing-ftribe-w48"></a>

* `defer_identity` (BUG-0825): its failures in the final check (0 reuses in 16 rounds) were the setup, not the fix.
  `coop.npc reusehunt` now prints the target's heap chunk (`chunk hdr=... freed_at=... foot_free=...`,
  docs/re/creature.md#creature-freed-in-cinematic): the puppet's block is freed when the game lets go of it, during
  the cinematic only in some rounds and mostly while creatures are destroyed (the hunt's misses). The hunt flags are
  now `xf20` (misses destroyed at once; `f<N>`: the round ends N tries after the chunk is free) and 900 frames; a
  round with a free but no reuse is inconclusive as before. Measured: the block freed in 10 of 17 rounds and reused in 5 on an idle lane
  (rounds take 20-60 s). Env for RE: `SPORE_DEFER_FLAGS`, `SPORE_DEFER_TRIES`, `SPORE_DEFER_STALEREF=1` (prints
  `coop.staleref <puppet>` 10 s into each hunt).
* `tribe_hold_guest` (BUG-0992): on a miss the test prints both games' animation runs from 4 s before to 2 s after
  (first sample of each animation / hold change), not every second sample; the guest's holdtrace has `Q` (held in the
  mirror's current animation) and `W` (pending tracks of the current id ended before the attach).
## Lab speed: quick runs, a parallel unit, warm tests, the schedule (2026-11-12, feat/lab-speed)
<a id="testing-lab-speed"></a>

Tests took about 90 % of a release's time (13 runs, 11.2 test-hours over two days): the long play scenarios
(long_creature 2768 s, play_* 646-761 s, campaign_* 550-810 s, partner_pass ~240-300 s), the cold start of both games
in every cold test (31-41 s, under load 45-60 s, against 18-20 s for a warm reset) and `unit` (355 s in every smoke).
Four changes, none of them changes what a test asserts at full length:

**1. `lab.py run ... --quick` (or `SPORE_LAB_QUICK=1`): the long play scenarios shortened, for intermediate runs.**
A test's `quick={flag: value}` entry in suite.py replaces that flag's value in its command (`suite.quick_cmd`); the
lab gives the test `SPORE_LAB_QUICK=1` (every other test `0`), marks the result `quick` in results.json (the run too)
and `(quick)` in summary.md. `labcov` does not count a quick result as a run of the test, so
[the release rule](#testing-release-rule) and `lab.py coverage` still want the full length, the default. **The final
check of a release never uses `--quick`.**

| test | full | quick | full s | quick s (lab 20261112-172350) |
|---|---|---|---|---|
| play_cell | `--minutes 10` | `--minutes 3 --start-food 150` | 648 | 231 (219-249 with a switch off) |
| play_creature | 10 | 5 | 646 | 353 |
| play_tribe | 10 | 5 | 670 | 376 |
| play_civ | 10 | 4 | 661 | 365 |
| play_space | 12 | 5 | 761 | 343 |
| long_creature, long_tribe | 40 | 6 (= `long_<stage>_short`) | 2768 | 699 / 738 (the `_short` runs) |
| campaign_short | `--minutes 3` | 2 | 552 | ~430 (estimated: two play phases 1 min shorter) |
| campaign_tc2 | 8 | 2 | (not recorded) | about 12 min less (estimated) |
| campaign | 8 | 3 | 4896 | about 25 min less (estimated) |

The other campaign_* entries (`--minutes 2`) have no quick entry: their stage changes and the four games' start
dominate, and 2 min is the shortest play in which the campaign's checks run at all (a rejoin at 30-70 % of the play
phase is followed by a 20 s quiet time in which `check()` returns early; at 1 min the play often had no check).
partner_pass has none either: its rounds are its evidence (BUG-0913 shows in some rounds only), fewer rounds would
catch the bug less often.

What each quick run still does once (the checks of the full run, from the scripts):
* **play_cell**: 3 min of play give about 18 measures (food on both, desync, the partner seen), the prey answers
  compared every 2 s, the eats budget (scales with the time), the hunt trial after the play. Two changes keep the
  full run as it was: the partner misses allowed are `max(2, looks / 10)` (6 at 10 min as before; at 3 min one miss
  would have been the whole budget), and `--start-food 150` gives the food a 10 min run reaches (126-264: level 2-3) at
  the start. **Without it the quick run missed BUG-0910**: 3 min stay at level 1, where no hunter of the host's game is
  within 80 m of a player, the trial found none to try and fell back on the play's samples (0), so
  `SPORE_FIX_OFF=cell.puppet_level` PASSED 3 of 3 (lab 20261112-174021). With the start food (level 2) the trial runs
  (a hunter chases the guest 0.4 s after the move) and the switch off FAILS 2 of 2 (20261112-175130: "the host's NPCs
  judge the guest's cell as they judge the host's (1140 of 5408 answers differ)").
* **play_creature**: 5 min (not 3): the guest's exit to the main menu comes at 30-60 % of the play and can take
  2 min; 5 min leave 2-3 min of joint play for the hits, kills and joint hunts (+32 joint hits, a chat line, the exit
  and the return in lab 20261112-172350).
* **play_tribe**: 5 min reach the plan's gather, hunt and first raid (phases of 70-120 s). The orders check wants
  `min(10, max(4, played / 40))` orders per player (10 at 10 min as before; the order pace gives one per 30 s).
* **play_civ**: 4 min give about 2 min with each snapshot chunk size and enough guest orders for the lost-order rate
  (it needs 8; 18 by 134 s in the quick run).
* **play_space**: 5 min give 2-3 battle damage cycles (90 s apart), so a death or a disable and the rescue path
  (1 host death and its respawn in the quick run).
* **long_<stage>**: every event of the session (death, editor, main menu, restart, rejoin) with 1 min segments.

Only the full length reaches (not covered by `--quick`):
* play_cell: the level-ups during play (the quick run starts at level 2 and stays there), high food levels;
* play_creature: several kills and rescues, chat in practice (a bot step types one ~1.6 % of the time);
* play_tribe: the social phase (from 280-480 s) and the second raid; an epic (random);
* play_civ: a siege and capture of the target city;
* play_space: several deaths and rescues, galaxy trips and jumps to the partner (the 120 s apart rule);
* long_<stage>: 6.7 min segments of continuous play, slow drift and growth (memory, detector rows over time), the
  bots' own evolution vote running out into the editor;
* campaign_tc2: a long Tribe play before the raids to Civ; campaign: 8 min per stage.

Found on the way: BUG-0974, play_tribe's planted desync (`PLAY_TRIBE_GUEST_CMDS="coop.tribe delay 0.6"`) no longer
fails it, at 5 min (20261112-174029) nor at 10 (20261112-174746): the guest prints the delay, the probe sees a best lag
of 0.00 s. play_tribe has no known FAIL case now.

**2. Unit: `make test` runs its parts at once (355-360 s -> 49 s on a loaded machine).**
`make test` runs `unit-parts` with `-j$(TEST_JOBS)` (8) and `-Otarget` (each part's output when it ends): `unit-net`
(net_tests + fakepeer_check), `unit-lab` (lab, gates, walk, dash self-tests), `unit-cpp` (validate, cell, npc, space,
text, jpeg, fixes tests), `unit-lint` (re, docs, glyph, tickets, ci, ratchet), `unit-tools` (tools, visual, state fields, test lint),
`test-asan` (with `--nofix`, `--old-dbbf`, `--old-refpack`), `test-tsan`, `unit-fuzz`. `make test TEST_JOBS=1` runs them
one after the other. Before (per part, serial, one run): lab_selftest 87 s, the three net_tests runs 34 + 37 + 39 s,
their compiles 20 + 28 + 21 s, tools_selftest 23 s, tickets check 21 s.
* net_tests: every test in a table; `--shard K/N` runs every N-th, `--only a,b` chosen ones, `NET_TESTS_TIMES=1`
  prints each test's time. `tools/tests/shards.py N <binary> [args]` runs the N shards at once (`NET_SHARDS`, 8) and
  wants "ALL OK" from each; with `--nofix --expect-fail` every shard must run to its end (no abort) and the FAILs of
  all shards are summed (98, as in the serial run). Most tests wait in real time over localhost UDP (the bulk link
  simulations already run on a simulated clock: `window 160, seed 1: 3300/3300 in 14.8 s` is simulated, 0.04 s
  real), so the shards take the longest shard: 34 s -> 10.5 s. test_rejoin_token (15.5 s of real time) is five tests
  now (busy, full, edge 0-2), the same asserts; the longest test is test_join_by_name (4.7 s: a name server that
  hangs 1.5 s on purpose).
* lab_selftest: its nine case groups run as processes at once (87 s -> 31 s, the longest group interrupt_cases;
  68 checks as before); `--case <name>` runs one, `--serial` all in one process.
* BUG-0969 (the discovery check failed when two net_tests ran at once): test_discovery hosts on the highest free
  port of the discovery range under a name of its own process and counts only that game; the parallel shards would
  have hit it every run.

**3. Warm instead of cold: a first batch of 15 tests.** A warm test reuses the lane's games when the test before was
warm and passed on the same fixture (`warm=True, fixture=...` in suite.py; twoinst's warm reset: `coop.leave`, the
fixture into a fresh slot, the guest joins again). Made warm: away_refill, cell_ko_food, cell_ko_bite,
tribe_mirror_anims, tribe_form_pace, tribe_theme_music, tribe_footsteps, tribe_guest_baby, tribe_guest_baby_noeffects,
tribe_fight_sounds, tribe_hit_impacts, npc_frozen_death, npc_frozen_caption, npc_frozen_thaw, npc_frozen_pooled.
None of them is about a fresh start, a join, a load or a crash after it. The same code on lanes 6 / 7: `--cold`
1420 s for the 15 (lab 20261112-180014), warm 1102 s (20261112-190142), all passed in both; 10 of the 15 ran warm
(warm reset 15-24 s against a cold start of 33-60 s on the loaded machine), about 26 s saved per warm test.
* **The warm reset found a crash** (BUG-0975): cell_particles ends at level 4 (food 303-327); the next warm reset (the
  fixture at food 0) killed the guest in `Simulator::Cell::ShouldCullCell+0x190`. twoinst then started cold and the
  next test passed. The recorded runs have 27 more such lines (`(warm reset failed: [Errno 104] Connection reset by
  peer )`, `console closed the connection`), 25 in Cell tests, mostly cell_coop. **The lab now fails a test whose
  warm reset lost a game** and copies the lane's `logs/previous` into the run folder (`<test>.previous.*`); `warm
  reset failed: timed out` (19 recorded) is a note. cell_particles stays cold until BUG-0975 is fixed. Expect
  cell_coop (smoke) to fail now and then on this until then: it is that crash, not the new rule.
* The warm tests still catch their bugs: each run by hand on a warm lane (`SPORE_WARM=1`, a passing test of the same
  fixture before it, then the bug test with its twin switch off; outputs in out/lab/20261112-190142/fixoff/): all
  four ran from a warm reset (19-22 s) and FAILED: tribe_form_pace with `tribe.form_pace` ("no new village at the
  party's food 135"), cell_ko_food with `cell.ko_no_eat` (food for the knocked-out cell on both games),
  npc_frozen_thaw with `npc.thaw_stale` ("2 reads with some missing; stale drops 20"), away_refill with
  `npc.away_locals` ("[0, 0, 0, 0, 0], need 7 of 11"); with the switches on they passed warm in 20261112-190142.
* More candidates (a static read of every cold test's script and helpers, not run): about 280 tests have no fresh
  start, join, load, profile change, editor or crash of their own, among them most single-fixture Cell, Creature,
  Tribe and Space feature tests, space_page (smoke) and the generated `players` variants of 1-on-1 bases (forced
  cold since a SPORE_FPS / SPORE_NET variant could not be reused; the lane state now refuses a warm reuse after a
  fix_off / fps change by itself). Before moving them: space_play and space_death compare per-process counters
  (`rescues == 1`, `gifts_got == 1`: take the start value, as cell_coop does), `coop.track lift` and
  `coop.npctrack novel` are not in twoinst's KNOBS (a warm successor would inherit them), and a test with
  `fixture=None` is never grouped by the lab. Move them in batches by fixture, each batch run twice in one call so
  each test follows another warm predecessor (the documented warm failures were order effects: absolute counters,
  the first NPC of a list, a disabled ship, an open window).

**4. The schedule: longest first by what the tests took.** `lab.measured_seconds()`: the median of a test's last 5
passed runs (main checkout and worktrees; quick and full apart), the suite's `minutes` only without a record. The
minutes were rough: unit said 1 min and took 355 s, so a smoke started it last and waited for it. Simulated on the
recorded durations (6 s per test for the lab's wait and kill, no warm reuse): smoke on 3 lanes 13.3 -> 10.0 min (8.3
with the parallel unit), full on 6 lanes 221.1 -> 217.2 min, nightly 331.6 -> 327.6 min.

Use and limits:
* Intermediate runs: `tools/lab.py run nightly --quick --lanes N` (or the play_* / campaign tests by name). The
  final check of a release and the release rule's runs: no `--quick` (labcov would not count them anyway).
* `make test` at its old pace: `make test TEST_JOBS=1`; one net test: `build/host/net_tests --only test_discovery`;
  where the time goes: `NET_TESTS_TIMES=1 build/host/net_tests`.
* Risks: a quick run is a weaker statistical sample (fewer hits, fewer orders, one level); a bug that needs time
  (drift, growth, a rare race) shows only in the full runs, so the release still runs them all. The parallel unit
  loads the machine harder for under a minute (8 jobs). The schedule's estimate comes from the out/lab folders of
  this machine; on a fresh checkout it falls back on the suite's minutes.

## Rivals money and shared causes: twin tests (2026-11-13, fix/w49-money)
<a id="testing-rivals-money"></a>

* `space_rival_merge` (BUG-1029, ~2 min): the window "the guest's game loads the host's save" is reached without a
  hook: after `coop.leave` + the join command, poll the guest's `game.mode` until it has no `Space` (the host's
  save modal is closed with Enter meanwhile, as in twoinst.wait_guest_in) and switch at that moment. A rejoin always
  reloaded the host's world in the lab. A newcomer is the same game joining under another name (`... Carol`).
  `coop.space rivalry holdset <s>` (host) holds the K_SET answers for a narrower window; not used by the test.
* `res_cause_floor` (BUG-1009): two purchases cross only when neither game hears the other in time: the suite entry
  sets `SPORE_NET="delay=300"`; the test prints `RESULT: SKIP` if the guest's change still came after the host's
  total (no floor reached). Toasts in `coop.status` move on screen: compare their text, not the whole line.
* `space_spice_rivals` (BUG-1039): colony values under the game's cap (3, 0.5, 4.5 per city of the home colony).
## Faults the game catches, on purpose (2026-11-13, fix/w49-kit)
<a id="testing-caught-faults"></a>

* `kit.test.presentfault present|overlay` makes one access violation (a read of 0x10 in sporekit.dll) inside the
  original Present or in the overlay pass; `kit.test.cmdfault` makes one in a console command's own task inside a
  frame. The game's handler catches these (the game goes on); tests that use them are `reports=True` and read the
  faults themselves (kit_present_fault, kit_overlay_fault, kit_cmd_fault; `exc` shows them as sporekit.dll+0x...
  data=0x00000010).
* Pitfall: a fault in a task the **window procedure** runs (WM_SK_PUMP / WM_SK_PUMP_OUT from App::Canvas::Tick's
  message loop) is not caught by the game: the game ends with a crash report. Only faults under the frame (Present)
  reach a handler of the game. SporeKit's own test commands that must fault in a frame carry SK_CMD_FRAME_ONLY
  (only a frame's pump runs them).
* `kit.test.vehedge` (kit_vehedge) faults on a thread of its own whose stack is a block of ours; `kit.test.tri` draws
  a magenta triangle at the top left of the overlay for N frames (kit_overlay_reset checks its pixels in `shot`, the
  shot is at half scale).
## Lifecycle reset tests (2026-11-13, fix/w49-life)
<a id="testing-lifecycle-reset"></a>

BUG-1055 and its tickets (docs/01-architecture.md#arch-lifecycle-registry).
* `coop.lifecycle held` (both games): `now: ...` (what the registered entries hold), `left session: none (resets N)`
  and `left world: none (resets N)` (what the last session end / world change left). Read the `left` lines after
  waiting for the reset count to grow: the next world fills the state again at once (a drama event, the own cell's
  pose), so `now` is no check.
* `coop_lifecycle_reset.py` (suite `lifecycle_reset`, ~16 min, one cold start): every stage fixture in turn on the
  same two games (the host loads the next fixture into slot 20+i with `coop.load`: no restart, a world change on
  both games), 20 s of play, then the session ends by Leave (even stages) or by the host's Leave first so that the
  guest is dropped (odd stages). `SPORE_STAGES=creature,cell,tribe` runs a part (suite `lifecycle_reset_cell`). It marks the
  lane state dirty, so the next warm test starts cold. `SPORE_FIX_OFF=core.lifecycle_reset` fails.
* `coop_tribe_cycle_restart.py` (BUG-1051): `coop.tribe cycle <n>` sets the host's Tribe snapshot counter (a long
  session, then a restarted game); the guest's mirror must follow a member the host put 15 m away (`coop.tribe put`).
* `coop_tribe_host_reload_reset.py` (BUG-1054): `coop.tribe reload arm` makes the host's reload due as the live
  Creature -> Tribe change does; `coop.tribe reload` prints `host_reloads=`.
* `coop_mirror_fx_keys.py` (BUG-1049): `coop.mirrorfx key start|relay|stop <member> <effect> [key] [pool]` (host: the game's pool
  start / stop on a member, relayed as the hook relays it), `coop.mirrorfx fill <n>` (fake keyed starts),
  `coop.mirrorfx has <member> <key>` (guest: the game's effect of that key on the mirror, active or not).
* `cell_parts_apart` (BUG-0998): coop_cell_parts.py with `SPORE_FIX_OFF=parts.shared`; with `parts.cell_apart` off too
  it fails.

## Space combat, finale and gift tests of 0.7.14 S1 (2026-11-13, fix/w49-space)
<a id="testing-finale-death"></a>

* `space_war_escort` (BUG-1032, fixture space, ~1 min): Rivals and War by commands (`coop.space rivalry mode rivals`,
  `rivalry war 0` on the guest), `coop.fleet spawn 2 own` for the host's escort; the hits go through the hook path
  (`coop.fleet hurt` / `shoot`). Asserts the games' hp (`coop.space hp`, `coop.fleet list`).
* `space_shot_count` (BUG-1046, fixture space_empire, ~2 min): NPC weapons fire only on a planet (FireTool refused
  every shot in a star system); one weapon reloads longer than 2.1 s, so `coop.fleet fire <id> <slot>` alternates
  slots (the count is per ship). Case B (a burst of 4) needs a ship with 3 weapon slots; the escort has 2, so the
  test runs case A only. `RESULT: SKIP` when no two weapons fired in time.
* `space_finale_fly` (BUG-1045, fixture space, ~1 min): `coop.space finale goto <star> delay <s>` runs the queued
  step later (to disable the ship in between: `coop.space disable 1`).
* `space_terra_far` (BUG-1042, fixture space, ~1 min): `coop.space nogen` (guest) names a star without generated
  planets (00121000 in the fixture), `coop.space terrarec <place> a t w` (host) sends a K_TERRA_REC. The FAIL twin
  shows caught faults at 0x00BBABE2 in the guest's `exc`.
* `space_give_pick` (BUG-1050, multi / extended, a party of 3 on one lane, space_free, ~1 min): real clicks on ">"
  and Give in Bob's co-op window; Carol's game has no spice before (count 0), 10 after.
* `space_finale_death` (BUG-0991, fixture space_free, ~2.5 min): the finale's to_galaxy after a lone death. On the
  `space` fixture (tutorial lock on) the respawned ship stayed in the system view; after a respawn the wheel did
  nothing for about 20 s. `OLD_FINALE_DEATH=1` is the 0.7.13 bot (FAIL). `coop.space heal` sets the ship's hp to
  its max (the campaign's repair before the finale).
## Same-pump orders on a removed object and lookups after a reuse (2026-11-13, fix/w49-live)
<a id="testing-same-pump-orders"></a>

The live pointer package (BUG-1053, BUG-0994, BUG-0995) of 0.7.14; method of docs/06-testing.md#testing-freed-block-reuse.

* `coop.tribe drop_member <id>` (host): RemoveMember(c, destroy) now. `coop.tribe guestcmd <from> <action> <target id>
  <member id>` (host): the guest's CMD_ACTION with a member as target, run through host_command as on_message does; the
  answer has `in_table=` / `listed=` of the target and the member's order record (`rec= target=`).
* `coop.civ guestcmd <from> <vehicle id> v<vehicle id>|<city> [type]` (host): the guest's CMD_ORDER the same way; the
  answer has the ordered vehicle's current order target (mOrders +0xB68). `coop.civ remove <id>` is the game's disband.
* Both are sent on two console connections 3 ms apart (the drop first): they run in one pump, before the next table
  cycle; a round counts only with `in_table=1 listed=0`. Every round counted in the lab (3 of 3, ~1 min a test).
* `coop.social post <hex creature>` (guest): the avatar's social stimulus to that creature through the hooked
  BT_PostStimulus; prints the engaged proxy before and after. `coop.track air` lists the air holds
  (`hold <ptr> serial= pos=`).
* Tests: tribe_cmd_listed, civ_cmd_listed (FAIL with SPORE_FIX_OFF=tribe.cmd_listed / civ.cmd_listed), npc_ai_lookup
  (npc.ai_lookup_live), npc_air_live (game.air_live). The creature ones need a reuse hit (about one in three hunts:
  one hit came in the first 1-4 proxies in every run).

## Space rejoin window and contracts tests (2026-11-13, fix/w49-space2)
<a id="testing-space-restore-window"></a>

* `space_trade_restore` (BUG-1034, fixture space, ~5 min): `coop.space trade restorehold 1` on the guest before its
  rejoin holds the restore (a slow host); the host's `trade kept` sent_back count shows the window is open; the host
  gives 5 bomb charges (`trade give <inst> 5 <guest id>`) and sells spice (`trade sell`); `restorehold 0`, then the
  host resends K_INV_KEPT within 10 s. Asserts the games' inventories (`trade all`, `trade spices`).
* `space_allies_end_pending` (BUG-1036, fixture space, ~5 min): the guest fakes a mirror (`allies fake Zed <planet>`),
  `jumpto` its star (a free planet that is the ship's active one after the jump; else `RESULT: SKIP`), lands (`coop.space land`), leaves the session there (`allies status`: end_pending=1), `coop.menu`, joins
  again. Asserts the guest game's star record owner (`allies star <id>`).
* `space_owed_contracts_off` (BUG-1037, fixture space, ~2 min): `coop.settings force space.contracts off` (settings_lib),
  then the reward_away steps.
* `space_give_pick` also checks the give row's layout (BUG-1062, layout_problems on Bob's window).

## Diagnostics, co-op window text and updater tests of 0.7.14 P2 (2026-11-13, fix/w49-ui)
<a id="testing-p2-ui"></a>

* `menu_diag` (coop_menu_diag.py, one game in the galaxy menu, ~2 min): notification panels freed (BUG-1025,
  `core.ui_release`), the session summary in `mods\logs\Тест` (BUG-1011, `diag.summary_wide`; seam
  `coop.diag summarysub <folder>|-` and `coop.diag summarywrite`), Update right after the check and Try again at 0
  (BUG-1015, `core.update_busy`; seams `coop.update url <u>`, `testdelay <ms>` (a thread waits after its final state),
  `applydelay <ms>` (the download waits before its first byte); a local server on port 47950 + lane offers the next
  version with a pack that is not a pack). `coop.update` prints `busy=` and the window's `line='...'` while downloading.
* `text_lines` (coop_text_lines.py, two games, creature, warm): 70 Cyrillic letters, DEL and an emoji typed under
  CRG_ClaimNest's input lock (BUG-1027, `core.ui_locked_edit_utf16`; `text` posts a surrogate pair as two WM_CHAR),
  a 14-character CJK host name in the report question (BUG-1013, `core.sreport_host_cut`; seam
  `coop.sreport askname <name>|-`), `round=writing` while the zip is written (BUG-1014, `core.sreport_writing`).
  `coop.sreport writedelay <ms>` now also waits once before the first byte (a small zip waits too).
* `space_other_world` (coop_space_other_world.py, two games, space, warm): no "other world" in either player list at
  the home star and with the guest in the galaxy view (BUG-1063, `core.ui_other_world`).
* win_unit `test_pending_long` (BUG-1019, `--old-pending` / `SPORE_FIX_OFF=update.pending_whole`): a deferred file
  is added to a 5000-byte sporecoop.pending whole, listed once.
* tests/text_tests.cpp `test_locked_typing` (BUG-1027; `--old` fails it).
* ui (coop_ui.py): layout_problems with 46 px of text borders on every co-op window step (BUG-1065); twin
  `UI_LAYOUT_TWIN="report -12"` (the lobby's "Report a problem" 12 px narrower: it wraps) FAILs, with
  `UI_BUTTON_PAD=30` too (the old rule) it would pass. `coop.uistate nudge <name> <dx> <dy> [dw]` (dw: a width change).
## Cell package C1 twin tests (2026-11-13, fix/w49-cell)
<a id="testing-cell-c1-0714"></a>

| Test (suite) | What it checks in the game | FAILS with |
|---|---|---|
| `coop_cell_mirror_nan.py` (`cell_mirror_nan`, Cell fixture, ~1 min) | `coop.pool nanmirror` (guest: the particles of its nearest soft mirror NaN); 1 s and 3 s later `coop.pool mirrornf c<key>` (the game's cell +0x4C, the particles' mean, `cell_nonfinite`) is finite and within 2 m of `coop.pool cell c<key>` on the host (BUG-1006) | `SPORE_FIX_OFF=cell.mirror_nan_heal` |
| `coop_cell_chunk_killer.py` (`cell_chunk_killer`, ~1 min) | the guest's type 6 hit (`coop.pool sendhit c<key> 6 6`) kills a host NPC with 4 cells of its kind round it (`herd`) and a death alert radius (`npcflag c<key> alert 60`: the fixture's kinds have none); `coop.pool targets` on the host: their flee (+0x220) / chase target is the guest's puppet, never the host's cell (BUG-1008). Without `npcflag alert` the alert never runs (SKIP) | `SPORE_FIX_OFF=cell.chunk_killer` |
| `coop_cell_views_empty.py` (`cell_views_empty`, ~1 min) | `coop.pool viewedge 30` (host: its view box at the 1e7 edge for 30 tile passes, put back after each); `coop.pool tilestat` views_empty_skips grows, no fault, the guest still has its mirrors (BUG-0999) | `SPORE_FIX_OFF=cell.views_empty` (unsafe: the host faults or hangs) |
| `coop_cell_loot_big.py` (`cell_loot_big`, ~1 min) | `coop.pool lootbig 300` (host: the next foreground drop makes 300 cells: the table's cell entry, or a repeat entry 300 times; `tables=` lists the entry types seen), the host bites creatures until it came; the game's own count `listed_last` is 300 and the pool grew (BUG-1004) | `cell.loot_list` off failed (retired in 0.8.15; unsafe: a stack overrun) |
| `coop_cell_flush_handover.py` (`cell_flush_handover`, multi, 3 players, ~4 min) | two guests on one spot 30 m from the host (one list holds the tiles, the other their shadows; 12 m apart gave no shadow hand-over at all), four level changes, two rebuilds (`coop.pool rebuild`: G+0x51D8); `coop.pool tilestat`: flushes > 0, `handed_flushed` 0 (made or waiting for room in a list the same pass deletes), no "frame between" warning with dead entries (BUG-1000). The check's 20 warnings are used up by BUG-1066 in two changes | `SPORE_FIX_OFF=cell.flush_handover` |
| `coop_cell_levelup_view.py` (`cell_levelup_view`, reworked) | BUG-0976: the guest's screen keys are also asked of the host's game: no cell gone only on the guest (at most 10 %); BUG-0635: the host's wipe destroyed no cell on the guest's screen (`wipe_near_lost`, the game's DestroyCell calls from RemoveCellsOfOldScale). The screen shares are printed only: an up change removes 43-91 % of any screen in a game alone too, the host's screen then held as few as 7 cells (the old per-change average failed about half the runs), and round a partner the host's game loses more anyway (BUG-1064) | `cell.levelup_keep` off failed (retired in 0.8.15; the down changes) |

## Net and validation of 0.7.14 N2: unit twins and one lab trio (2026-11-13, fix/w49-net)
<a id="testing-n2-net"></a>

* `net_tests` (fake transport, next to test_halfopen): `test_join_seen` (BUG-1001: two "Player" games with other
  tokens, a crash rejoin by token, the limit with a silent same-name entry, no-token names), `test_replace_checked`,
  `test_welcome_split` (BUG-1005: three guests with 24-emoji names and 255-byte versions over localhost),
  `test_recv_skip_big` (BUG-1007: `BigNet`, a FakeNet that returns `Session::kRecvSkipped` for a datagram over the
  buffer; and Discovery over a real socket with a 600-byte datagram first), `test_dbpf_flag4` (BUG-1012). Each fails
  with `net_tests --off join_seen|replace_checked|welcome_split|recv_skip_big` (BUG-1012: `--nofix`).
* `test_rejoin_same_endpoint` runs its rejoin for 2.6 s now: a rejoin through the same endpoint without a token
  replaces the old entry after 2 s of its silence.
* `validate_tests`: `test_space_dir` (the MSG_SPACE direction table; every `enum Kind` value of the ten space source
  files must have a direction; it reads mods/coop/*.cpp, so it runs from the repository root as make test does),
  `test_effect_xf` (BUG-1048). Both fail with `validate_tests --nofix`.
* Lab `join_late_names` (coop_join_late_names.py, creature, 3 games: twoinst + coop_multi.start_extra): late join
  off, an extra game joins with the guest's name Bob (refused), Bob leaves and comes back (admitted by its kept
  token), late join on (the extra joins as "Bob 2"). `SPORE_FIX_OFF=net.join_seen` fails.
## T1 small fixes of 0.7.14: test commands and tests (2026-11-13, fix/w49-small)
<a id="testing-t1-small"></a>

* `tribe_chief_rescue` (BUG-1052, tribe, ~2 min): `coop.tribe near 1.5` puts the guest's chief next to the host's,
  `coop.tribe pincer <chief> <enemy> <hp + 5>` deals the killing blow through TakeDamage; the chief's `hp=` must be
  30 % of its row's `maxhp=` on both games (`chief_rescues=` of `coop.status` counts the rescue).
* `tribe_zero_fields` (BUG-1043 / BUG-1044, tribe, ~2 min): `coop.tribe settool <id> 1` then `0`, `coop.tribe hunger
  <id> 0`; the guest's row `tool=` / `hunger=` follow within 5 s. Then the guest leaves: the host's `coop.fields`
  statistics of kind npc (id 1 = the guest's id) must stay (BUG-1044's wrong key erased them).
* `civ_away_ground` (BUG-1056, civ_npc, ~3 min): `coop.civ vput` works on a guest while the host is away (the mirror
  its own game drives then); the spice node near (-336, 132, 354) is ground the guest's game finds invalid for a land
  vehicle. `away_ground=` in the guest's `coop.civ` status counts the game's ground checks the fix lets through.
* `npc_snap` (BUG-0997, creature, 30 fps, ~3 min): `coop.npctrack shove <id> <m> x y z <m/s>` (host) puts a walking
  NPC m metres to the side and walks it on; the guest's `coop.npctrack dump` frames give the time until the drawn copy
  is within 1 m of the host's path after the path's jump.
* `evolve_in_place_late` (BUG-1057, creature, ~6 min): `coop.creations ps_null <n>` (guest) takes the host's evolved
  species as unknown for n tries; the `world player species` line of `coop.creations` shows `retries` / `lost`.
* `social_meter_retry` (BUG-1058, creature, ~3 min): `coop.social meter_null <n>` (guest) makes the next n meter
  tasks find no meter window; `coop.social meter` shows `missed=`.
* `creations_package_close` (BUG-0996, creature, ~2 min): the guest plays its own creatures A, B, A, B, A; the host's `packages:` line
  of `coop.creations` (open, closing, closed, kept, renamed): `renamed` counts packages written under `_N` names
  because the operating system refused the old name (the file still open).
* The monitor's `same_session` (BUG-1061, default 1): the hp, puppet_hp, drawn and ground rules match a partner line
  only with the subject's own lines of the stage and world it names (each session's clock starts at s 0, so a test
  with several sessions has several lines at the same s). gates_selftest has the twin (`same_session=0` fails).

## Civ wild creatures and the specialty question (2026-11-13, fix/w49-civ)
<a id="testing-civ-wild-sync"></a>

* `civ_wild_sync` (BUG-0973, civ_npc, ~80 s): both cameras on the herd (`frame_city`: the Civ game simulates herds only
  within ~200 m of a camera or a partner's pointer), the host's `coop.civ creatureshift` moves the herd 40 m, the
  census compares the host's simulated creatures (`own=npc`) with the guest's both ways (4 m), then the guest's two
  vehicles attack its creature and the host's creature of the same place must die (body on the guest). It prints the
  host's outgoing rate (`coop.status` `net to 1: out_bytes`) over 10 s. The census of the host also lists creatures
  its game no longer simulates (out of every relevance sphere: they stand, herd cleared); the guest shows none there.
  SPORE_FIX_OFF=npc.civ_wild fails.
* `civ_guest_creature` (BUG-0970) needs two games whose herds differ: it adds npc.civ_wild to SPORE_FIX_OFF itself.
* `civ_buy_city` asserts BUG-0982: `specialty question: host None | guest Economic` and `spec=2` (the `coop.civ` city
  lines' new field) on both games; `play_civ.answer_specialty(con, wait, prefer=)` presses a chosen caption.
  SPORE_FIX_OFF=civ.specialty_buyer fails. `coop.civ tables` prints `specialty: asked= shown= answered= applied=`.
* `civ_save_strip` also checks BUG-0973: after Carol's reload alone no wild creature within 20 m of where one of her
  proxies stood (her own were removed by the sync, so any is a saved proxy; they walk for the 10 s after the load).
  SPORE_FIX_OFF=savestrip.on: 6 of 10 came back (FAIL). Run outside the lab with `SPORE_LANE=4 SPORE_LANE_B=5` to
  keep Carol on a lane of your own (the lab takes the first free lane from 2).
## Tribe mirror poses and the Creature join spot (2026-11-13, fix/w49-mirror)
<a id="testing-t2-mirror"></a>

* `tribe_hold_cut` (BUG-0993, tribe, ~2 min): the guest at 25 fps (`frame.limit 40`) puts the staff into its mirror's
  hand of the host's chief (`coop.tribe hand <id> 17`) 10 times; `coop.tribe holdtrace <id>` gives the hand set (`H`)
  and the cut (`C`) on the game clock: every cut within 0.55 s of the start of the hold it ended (`B`: the frame the
  game began that hold modifier, looked for every frame for 3 s after `H` whatever the switches; BUG-1105). Rounds in
  which the game took no hold (the mirror in a walk) or the host held in between (`S` / `T`) are not counted; a round
  starts only when the host's chief and its mirror are in their idle / walk (two samples), and rounds go on until
  ROUNDS are counted (at most `--secs` 300 s): the host's own holds made it SKIP in 8 of 10 rounds before; a hold
  that its mirror's walk ends within 0.3 s is not counted either (one run: 72 such rounds, still 10 counted).
* `tribe_mirror_stale` (BUG-0972, tribe, ~3-5 min): when the host's chief stands or walks, the guest's mirror plays
  the gesture 0x04C6CB02 as a returned start (`coop.tribe mplay <id> <anim>`: the game's CreaturePlayAnim, the last
  relayed animation left as it is); the mirror must be in its idle / walk within 4.5 s. Rounds in which the host's
  chief leaves its idle / walk are not counted (the chief gestures often: 4 rounds can take 3 min). Key frame of the
  chief (sameview).
* `tribe_mirror_phase` (BUG-0988, tribe, ~3 min): both games' `coop.tribe anims` sampled together for 120 s; the rows'
  `t=` is the main track's time in the animation (+0xA8), `loop=` whether it loops; the difference of the two games'
  times for the same non-looping animation, taken back to one wall clock moment (each answer's arrival), median under
  0.08 s. The sampling noise is ~0.02 s.
* `creature_join_apart` (BUG-0989, creature, ~2 min): the fixture's join already ran the fix, so the test makes the
  guest join again (`lane.JOIN`, the switches a twin turns off act from this join on) and reads both games' own
  creature (`coop.avatar`) and their puppet of the other (`coop.status`). `coop.npc joinapart` tells where the guest
  started when the fix moved it before the first sample.
* Pitfall (BUG-0989): a fix that acts while the guest joins is still on during `twoinst.start` with SPORE_FIX_OFF;
  its twin needs a second join in the test.

## A lab run owns its lanes (2026-11-13, fix/w49-tribe3)
<a id="testing-lane-lock"></a>

* BUG-1070: a lab run kills the games of its lanes when it starts. A second run started on a lane another run still
  used ended that run's games in the middle of a test (lab 20261113-052132: the host's game "gone" 7 s into Tribe with
  no crash report, the console's BrokenPipe; both games' processes ended the second run 20261113-054031-2 began on the
  same lane, `journalctl --user` shows their Bottles scopes ending then). It looks like a game that died without a
  report: before analysing such a case, list the runs of every worktree that started on that lane around that time
  (`ls -d ../SporeCoop-wt/*/*/out/lab/<date>-<hhmm>*` and their results.json lanes).
* Now `lab.py run` takes an exclusive flock on `SPORE-lab/.lab-run-lane<N>.lock` (lane 1: next to the main checkout)
  for each of its lanes for its whole life; a run whose lane is held stops at once ("lane N is in use by another lab
  run (run <id> pid <pid> since <time>)") before its build and its kill. The kernel drops the lock with the process.
  Runs from trees without this change do not take it. Self-test: lab_selftest.py `lane_lock` (old behaviour:
  `SPORE_LAB_NO_LANE_LOCK=1`).

## The chief's staff on both games from the start; rounds without a behaviour start (2026-11-13, fix/w49-tribe3)
<a id="testing-tribe-chief-still"></a>

* `coop_tribe_chief_still.py` (suite `tribe_chief_still`, ~2.5 min, BUG-1069): from the moment the guest's game runs,
  both games' rows of the host's chief at ~20 Hz (animation, `hold=`, track time `t=`, `loop=`) and its hand item at
  ~3 Hz for 90 s. Fails on a stretch over 1 s with the item in the hand on one game only, over 2 s in the same gesture
  more than 0.5 s apart, or a hand item that differs over 3 s. Prints each stretch with both games' animations and the
  guest's hold trace. Key frame: both cameras 10 m from the chief (`sameview`).
  Twin: `SPORE_FIX_OFF=tribe.mirror_phase_any,tribe.hold_restart` (the gesture begun at the load 5-14 s apart).
* same_view_tribe prints the host's chief's animation / bhv / hold / t / item on both games at each still (`host's
  chief at the still:`): read it next to the sheet when a still shows the staff another way.
* tribe_mirror_stale (BUG-1071): every second round the host first forgets the chief's last behaviour start
  (`coop.tribe bhvzero <id>`, host, tests: bhv 0 as right after the save's load); checked that at least one such round
  counted. Twin: `SPORE_FIX_OFF=tribe.mirror_idle_loco`.

## A village only the guest raided and the host's goal bar (2026-11-13, fix/w49-raid)
<a id="testing-tribe-guest-raid-goal"></a>

* `coop_tribe_guest_raid_goal.py` (suite `tribe_guest_raid_goal`, tribe, ~3 min, BUG-1068): the guest's orders go
  through its own game's order path (`coop.tribe select <id> 1` on the guest's members, then `coop.tribe act_obj
  <action> <noun> <x y z>` on the guest: DoActionForObjects, which a guest sends to the host as MSG_TRIBE_CMD). First
  a gift (9) on the fixture's nearest NPC village: the host's goal card (`coop.wsync dump tribe_goal` target) moves
  there. Then a village the host forms (`coop.tribe npc_tribe 3 45`, no mission was ever made for it) is raided (15)
  by the guest's members only, its hut cut to 2 hp once they are at it; after the fall the host's `progress=` must
  rise within 30 s. Twin: `SPORE_FIX_OFF=tribe.guest_mission` (card and bar stay). `coop.status` host line
  `guest_missions=` counts the missions the fix made.
* Pitfall: the host's own `coop.tribe order` and `act_obj` do not make the mission either (the game's
  SetTargetTribe is in DoActionGeneric 0xCD0C20, before DoActionForAllSelected): a test of the goal bar driven by
  those commands on the host counts nothing, with or without the fix.

## Call guards of the modules (2026-11-13, fix/w49-guard)
<a id="testing-call-guards"></a>

* `mods/coop/call_guard.h` (BUG-1047): every module's re-entrancy guard around its own game calls (`g_applying`,
  `g_playing`, `g_in_relay`, the hooks' depth counters, ...) is registered (`CALL_GUARD` / `CALL_GUARD_DEPTH`) and
  held with `callguard::Hold` / `callguard::Depth`, never with a bare `flag = true; call; flag = false;`. The frame's
  swap guard tick (game.cpp `reset_call_guards`, BUG-0882) clears every registered guard still set. Do not register
  a guard that is meant to stay set across frames, a thread_local one or one of another thread.
* `coop.guard`: every registered guard with `set=` and `cleared=` (how often the frame reset found it set), `last=`
  the names of the last reset that cleared anything. `coop.guard unwind <name> [n]`: the next n holds of that guard
  end as a fault the game caught ends them (the guard stays set); `coop.guard stick <name>`: set it now.
* `coop_call_guard.py` (suite `call_guard`, space_empire fixture, ~4 min): the guest's replay of the host's gift is cut
  short (`unwind space_diplomacy.applying`), then the guest's own game makes first contact with an empire nobody has
  met (a jump to its home star); the host's game must have met it too (its relation flags). Twin:
  `SPORE_FIX_OFF=core.call_guard_reset` (the guard stays set, the contact is never sent).
* Unit test: `test_call_guard` in tests/npc_tests.cpp (holds, unwind, reset, the switch off).
* `coop_call_guard_game.py` (suite `call_guard_game`, creature fixture, warm, ~1.5 min; BUG-1134): game.cpp's own
  guards `game.puppet_anim` (a partner's animation played on its puppet, play_animation / play_behaviour_anim) and
  `game.fx_relay` (a partner's effect played here, create_world_effect / create_creature_effect / start_effect) are
  registered too. The host arms both (`unwind ... 10` / `5`: a guest's mating call makes about 5 animation plays and
  1 effect play on the host), the guest's mating call cuts them short; then the host's own mating call must play on
  the guest's puppet of the host (`coop.npc cur`, `cur p<id>`) and the host's part found (a world effect, pool 5)
  must be active in the guest's game (`coop.effects`). Twin: `SPORE_FIX_OFF=core.call_guard_reset` (both guards stay
  set; the creature pool effects are still sent, their hooks never read `g_in_relay`, only the world effect hooks
  and the animation event effect do). The two thread_local guards of game.cpp (`t_in_anim_fx`, `t_in_evt`) cannot be
  registered and are still cleared by `reset_call_guards` under `game.lend_ledger`.

## Console commands and mod unload (2026-11-13, fix/w49-kit2)
<a id="testing-kit-cmd-unload"></a>

* `kit_cmd_unload.py` (suite `kit_cmd_unload`, one game, cold, ~30 s; BUG-1018): `kit.test.hang 1500` holds the
  main thread, a second connection's `mod.unload coop` is queued behind it, then `coop.sample 4000` runs on the
  console's thread; the main thread runs the unload ~1.2 s into the sample. Then the same with `mod.reload coop`
  (what `tools/lab.py reload` sends). With `kit.fix cmdkeep` the unload waits ("unload of coop waited N ms for 1
  running command(s) (BUG-1018)" in the SporeKit log). Twin: `SPORE_FIX_OFF=kit.cmdkeep` (an execute fault at the
  old coop image on the console thread, the game crashes at once).
* The order matters: the console's server thread runs any-thread commands inline, so a `mod.unload` sent while
  `coop.sample` runs waits unread in its socket and never races. The unload has to be queued for the main thread
  first and the main thread held (`kit.test.hang`) until the sample is running.
* `mod.reload` / `mod.load` / `mod.unload` and `coop.loadworld` run outside the frame since 0.7.14 (BUG-1035, the
  window procedure's pump, as `window`); `frame.limit` runs on the main thread (BUG-1016). A reload now also waits
  up to 10 s for a running any-thread command of the mod; one that runs longer keeps the old image mapped.
* `kit_initfail.py` also checks that SK_EV_POST_INIT is not fired after the failed Init (BUG-1021; the log line
  "SK_EV_POST_INIT not fired"). Twin: `SPORE_FIX_OFF=kit.postinit` (written into the test marker file: the switch
  is off from the start).
## Warm resets for the cold-start candidates, in batches (2026-11-13, fix/w49-warm)
<a id="testing-w49-warm"></a>

Q3 of [the 0.7.14 plan](plan-0.7.14.md): the cold tests of [the lab-speed candidates](#testing-lab-speed) moved to
warm resets (`warm=True, fixture=...` in suite.py), batch by fixture, each batch run once warm on lanes 6 / 7
(`SPORE_DETECTOR=20 tools/lab.py run <batch> --lane 6 --lane 7 --retry 0 --no-build`). "Before" is each test's
cold time (the median of its last 5 passed runs, `lab.measured_seconds()`), "after" this run's time; the cold
starts of a batch run (each lane's first test, a test after a failure, a refused reuse) are in the totals.

**Candidates.** A static read of the 702 cold tests (`warm=False`, comments and docstrings left out): 117 are in
no smoke / full suite and 68 are generated `players` variants (both left alone); 269 have a reason of their own
to start cold, by the first one found: a load, the galaxy menu or a new game 50, an env prefix of the command
(`SPORE_NET`, `SPORE_FPS`, a test knob) 45, their own kill / restart / `wait_up` 43, 3-4 games 36, an editor or an
editor vote 32, a start of their own (`join_in_intro`, `join_at`, `before_join`, `guest_creations=False`, preset
choices, `keep_holds`) 24, a crash / initfail / `exc` 19, `reports=True` 16, profile files 3, no script 1. Of the 248
left, 17 more stay cold by their script (editor votes in coop_nest_follow, coop_evolve_world,
coop_rejoin_saved_puppet, coop_editor_*, coop_guest_editor, coop_join_during `--case editor`, tribe_party_editor,
space_rival_away, space_spice_away; cell_evolve_poll ends the Cell stage; the space_finale* tests end at the
galaxy core; unit_parallel runs no game), space_death joined: **232 candidates**.

| batch (lab run) | tests | started warm | passed | before (cold medians) | after | warm-started tests: before -> after | warm reset / cold start (median) |
|---|---|---|---|---|---|---|---|
| Cell (20261113-090414) | 43 | 30 | 39 | 68.6 min | 67.5 min | 2627 -> 1966 s (-22 s each) | 19 / 33 s |
| Creature (20261113-094538) | 69 | 46 | 63 | 97.2 min | 88.8 min | 3502 -> 2704 s (-17 s each) | 20 / 38 s |
| Tribe (20261113-103507) | 53 | 34 | 50 | 88.6 min | 81.2 min | 3012 -> 2456 s (-16 s each) | 20 / 34 s |
| Space, Civ (20261113-111705, + cell_swallow_gone) | 68 | 47 | 65 | 127.8 min | 129.0 min | space 2326 -> 2316 s, space_empire / space_free 2208 -> 2251 s, civ 217 -> 191 s | space 23, space_empire / space_free 49 / 31 s |

The machine was loaded (campaign runs on lanes 4 / 5, LOAD notes): the cold starts of these runs took 33-39 s and
their tests longer than their medians, so a batch's total says little; the warm-started tests' own times are the
measure. **Saved per full final check: about 30 test-minutes** (the kept warm tests that started warm in the
batches, 27 Cell x 22 s + 42 Creature x 17 s + 31 Tribe x 16 s + 2 Civ x 13 s; Space 0), about 5 min of wall time
on 6 lanes. The share that starts warm depends on the order: a lane's first test, every test after a failure and
every test after one that set a switch or knob (`coop.settings force`, `coop.team`, `frame.limit`, `coop.diag
detail`, ...: twoinst refuses such games, BUG-0430) start cold; 30-47 of 43-69 did in the batches.

**Back to cold (31), each with its reason:**
* cell_jumps, cell_jumps_host: warm, both failed the sync-check gate (`p: 1 apart`) after a long Cell test on the
  lane (cell_levelups, cell_puppet_cell_long); cold they pass (5 of the last 5 recorded).
* own_cell: warm, "the guest's own game populates its pool" failed (the guest's own Cell world after a warm reset).
* creature_mating: warm, no mate picked near the nest (the predecessor's game state at the nest).
* nest_evolve: warm, 0/10 samples with the host's nest generation (the nests evolved in the earlier test).
* herd_help_stale: warm, sync-check `p: 1 extra on the guest`.
* tag_camera: warm, 3 shots with the tag off its body (the camera's state from the test before).
* tribe_guest_eat: warm, the guest's mirror not as hungry as the host's member before the meal.
* tribe_hold_cut: warm, one of the mirror's own holds took 1.05 s to cut (limit 0.55 s).
* tribe_bounce_world: its end state makes the next warm reset fault the guest (BUG-1078, below).
* civ_wild_sync: warm, the guest's wild creatures 502 m from the host's (the herds the test before moved).
* space_empire (13: space_sky, space_store, space_shots, space_planner_*, space_city_keep, space_shot_count,
  space_spice_cap, space_diplomacy, call_guard, space_diplo_away) and space_free (7: space_free, space_terra_tool,
  space_sculpt_tool, space_sculpt_away, space_terra_elsewhere, space_npc_mission, space_finale_death): **their warm
  reset takes 49-51 s against a cold start of 30-31 s**: the guest rejoins in its old copy and then loads the host's
  world through the galaxy menu (`guest in game 46`). Warm only when the warm reset sends the guest to the menu
  before it joins (not done).
* The `space` fixture stays warm, with no measured gain: its warm reset is 19 s or 49-51 s depending on the test
  before (the guest's place), 2326 -> 2316 s over 26 tests.

Failures in the batches that were not the warm reset (the test started cold): cell_swallow_gone (instance 13 did not
start, the machine; passed in 20261113-111705), find_partners (a cold start after `coop.team off`; 7 of 7 passed
before), attacker_owner (posse_damage gate, cold, BUG-1077: 3 of 6 recent runs), civ_role_damage (LOAD),
civ_guest_creature (42.6 m against 45 m, cold). They stay warm.

**The warm reset found a fault** (BUG-1078, like BUG-0975): after tribe_bounce_world (the host's game over and
reload) the guest's Drama Manager held a creature_attack event back four times (`would start its own creature_attack
event: not on a guest`); in the next warm reset, alone after `coop.leave`, it started it and faulted once at
0x00D521BA (data 0x120, caught). The lab failed tribe_member_air for it.

**Twin checks: the warm reset hides no bug.** 10 bug tests, each right after a passing test of its fixture on the
same lane (`--in-order`), with only its own twin switch off (`SPORE_LAB_FIXOFF`, below): all 10 started from a warm
reset (19-22 s) and FAILED; with the switch on each PASSED from a warm reset in its batch run.

| test | switch | warm, switch off | warm, switch on |
|---|---|---|---|
| cell_ko_poison | cell.ko_no_poison | FAIL 20261113-122313 (clouds 36 -> 57 in 8 s) | PASS 20261113-090414 |
| cell_kill_refused | cell.kill_refused | FAIL 20261113-122313 | PASS 20261113-090414 |
| creature_brain_hp | creature.own_brain_hp | FAIL 20261113-122313 (16.0 -> 16.0) | PASS 20261113-094538 |
| puppet_unground | creature.puppet_unground | FAIL 20261113-122313 (min -0.69 m) | PASS 20261113-094538 |
| space_owed_contracts_off | space.owed_always | FAIL 20261113-122313 | PASS 20261113-111705 |
| wsync_stages | wsync.stages | FAIL 20261113-122316 | PASS 20261113-103507 |
| tribe_copy_marker | tribe.copy_marker | FAIL 20261113-122316 | PASS 20261113-103507 |
| tribe_healer | tribe.heal_max | FAIL 20261113-122316 (15.0 -> 15.0) | PASS 20261113-103507 |
| space_partner_hp | drive.space_hp | FAIL 20261113-122316 (1.00, the guest 0.60) | PASS 20261113-111705 |
| civ_village_bundle | wobj.bundle_civ_carried | FAIL 20261113-122316 (kept 0 of 2) | PASS 20261113-111705 |

Tools and test changes:
* `lab.py run ... --in-order`: the named tests in the given order (not longest first), so a passing warm test of
  the fixture runs before the twin. `SPORE_LAB_FIXOFF="<test>=<switch>[,<switch>];..."` switches fixes off for the
  named tests only (`SPORE_FIX_OFF` for the whole run would make every game of the run refuse a warm reuse). The runs
  are recorded as usual, so `lab.py fixcheck` counts them. Example:
  `SPORE_LAB_FIXOFF="cell_kill_refused=cell.kill_refused" tools/lab.py run cell_loot_big,cell_kill_refused --in-order --lane 6` (historical example; `cell.kill_refused` retired in 0.8.15).
* twoinst KNOBS: `coop.track lift <v>`, `coop.npctrack novel <v>` and `coop.space repairdist <v>` (space_death sets
  it to 0 and back) are knobs now: a warm successor refuses games a test left with them.
* space_play and space_death read the guest's `rescues`, `gifts_got`, `terra_got` and `lost` relative to their
  start (per-process counters a warm run inherits; `terra_got >= 1` would have passed on an earlier test's count).

## Test quality of 0.7.14: the campaign ends Tribe, play_tribe's plant, Civ herds (2026-11-13, fix/w49-tests)
<a id="testing-w49-tests"></a>

**Q1: the campaign's Tribe end the players' way.** CORRECTION (2026-11-13, fix/w49-tests): the Tribe end "by raids is
not sure to come in time" (#testing-campaign) was the bots, not the game: no village fell in any campaign since
0.7.10 (every summary.txt of the final checks: "1 other tribes left" for 20 min), because the raids helped by
`coop.tribe pincer` hit members, never a hut, and a village falls with its hut only. coop_campaign.py's kick_tribe now
raids every NPC village until its hut falls (docs/re/tribe.md#tribe-raid-end):
* the players' real attack right-clicks on the hut first (play_tribe's raid with the target set to that hut). **The
  host's own click is required**: only a village the host's player attacked counts for the goal bar (BUG-1068: a
  village only guests raided falls without a goal; campaign_tc2 lab 20261113-050826);
* then the shortcuts, printed as `shortcut:`: `coop.tribe order <id> 15 <hut>` for every member (the DoAction a
  right-click gives), the hut's health cut to 40 once a blow landed (`coop.tribe huthp`; huts have 400-750 hp),
  `coop.tribe spawn 6` when the raiders are down to 7 or the host has fewer than 4 own members (play_tribe raids only
  with 4), the players' own hut kept above 80 % of its health (a game over reloaded the save twice in lab
  20261113-051634), `coop.tribe form` when no village is left before the bar is full;
* the game's conquests fill the goal bar (`coop.wstate` progress / total, 5 in the tribe fixture: the game forms new
  villages after the first conquest), then the advance button (0x6454B47), the stage card, the caption, the votes
  and the City Hall and vehicle editors (three parts from TRIBE_EDITOR_PARTS, the dice's name) as the Services
  answer them. `CAMPAIGN_OLD_TRIBE=1`: 0.7.13's raids.
* New suite entry `campaign_tribe_end` (`--from creature --to civ --minutes 2`, ~35 min): the live Creature -> Tribe
  change and the Tribe end on the campaign's own planet. `CAMPAIGN_GUEST_CMDS="cmd;cmd"`: console commands on every
  guest at the start (a planted problem for the campaign's twin).
* More runs of the same rules (fix/w49-tests, lab ids in out/lab of that worktree): the host's raid click is made by
  the campaign itself (tribe_host_click: its members boxed, else one member, attack mode, the minimap's view on the hut,
  a right-click; play_tribe's step draws its kind at random and gave no host click on the campaign's planet for whole
  raids), a hut is cut to 40 again whenever its village repaired it (cut to 40, back at 306 of 750 four minutes later),
  the players' hut is repaired under 80 %, a village without a host click in 3 tries waits 4 min (another first),
  ADVANCE_MIN['tribe'] = 30.
* Results: **on the tribe fixture the Tribe end comes every time** (campaign_tc2: 1152 s, lab 20261113-054114; 727 s,
  20261113-085346). **On the campaign's own planet (the live Creature -> Tribe change) not yet reliably**: campaign_tribe_end
  reached Civ in 1475 s in 20261113-120528 and stopped at 3/5 in 20261113-120534 (a game over reloaded the save at 4/5:
  the population, not the hut, inferred), earlier versions of the rules 1/5-4/5 (20261113-073952, -081129, -092426,
  -100632; the full campaigns -060756, -082316, -101808 jumped). Hence the timeout stays `info` (and the jump);
  `CAMPAIGN_STRICT_TRIBE=1` makes it a failing `stuck`. Open for the next round: why the raiders die (a village of
  aggressive members kills 6-12 raiders a raid, `spawn` keeps up), the host's box that misses its members, the game
  over by population while every member raids.
* The campaign's twin (a planted real problem must still fail it): `CAMPAIGN_GUEST_CMDS="coop.tribe delay 1.0"` on
  campaign_tc2 (8 min of Tribe play): FAIL with three `desync` findings (Bob, Carol, Dave: kind t out of sync, p90
  4.0-6.7 m) in lab 20261113-085346, while the same run's Tribe end reached Civ the players' way. (With `--quick` and 3 min
  of Tribe play the plant was seen in one check only before a rejoin, lab 20261113-060758: too short for two checks in a
  row.)
* Found by the campaign on the way: BUG-1073 (after an in-game load of civ_npc from Tribe, a capture with its
  cinematic never gives the city: Civ -> Space stuck, in all four campaigns that jumped; campaign_space without a jump
  captures all, lab 20261113-072523), BUG-1079 (the finale stuck after the jump to the space fixture), BUG-1076 (a
  guest's caught faults at 0xCE69F9 in the Tribe end), BUG-1075 (a crash at boot under load), BUG-1068.
* Pitfall: `lab.py run campaign` runs the whole campaign SUITE (campaign, campaign_ct, _short, _tribe, _space, ...); one
  test of that name is `lab.py run =campaign`.

**Q2: play_tribe's planted desync (BUG-0974).** The check is `sync t*: 90% within 1.5 m of the host's path over
0.32 s`. The plant `coop.tribe delay` only set the mirror buffer's `delay`, which the lead (BUG-0425, `drive.lead`,
2026-11-06) never reads: since then the plant did nothing. `net::SnapshotBuffer::test_lag` holds the lead target back
by the planted delay (`tribe.test_delay_lead`). `PLAY_TRIBE_GUEST_CMDS="coop.tribe delay 0.6"`: FAIL `--quick`
20261113-050258, full 20261113-051512; without it PASS `--quick` 20261113-050904, full 20261113-052641; the plant with
`SPORE_FIX_OFF=tribe.test_delay_lead` PASS 20261113-053810 (the 0.7.13 state). The probe's best lag reads 0.45 s with
the plant: that is PROBE_S, the longest lag it tries.

**BUG-1067: `civ_save_herds`** (coop_civ_save_herds.py, civ fixture, 2 games, ~2 min): the host's Civ herds (by
species and home within 2 m, `coop.npc archless all`) before its own `coop.save` and after a load of that save alone;
none may be missing, the save strips no empty herd. `SPORE_FIX_OFF=savestrip.our_herds` FAIL 20261113-045930 (72
stripped, 52 missing), PASS 20261113-045626; BUG-0255's own case still PASSES (save_hygiene_leave 20261113-050134,
4 empty herds of ours stripped). The restart helper waits for the Civ mode, not for `coop.avatar` (no avatar in Civ).
## A creature attack on a removed village; the monitor's object hits (2026-11-13, fix/w49-drama)
<a id="testing-w49-drama"></a>

* **tribe_attack_stale** (`coop_tribe_attack_stale.py`, tribe fixture, cold, ~2.5 min; BUG-1078): the host forms an
  NPC tribe, the guest's game makes its own for it; `coop.drama start 7` on the guest (held back: it registers the
  creature attack event) and `coop.drama target <obj>` (the obj= of the guest's `coop.tribe` line) makes that tribe the
  event's attacked tribe with the game's own setter (the game picks the Nth tribe it makes at random: waiting for it
  does not reproduce reliably). Then the host's game over and reload (as tribe_bounce_world), the guest's
  re-alignment removes the tribe (`coop.drama target` reads `place=00000000 alive=0`), the guest `coop.leave`s and
  starts kind 7 alone. Twin: `SPORE_LAB_FIXOFF="tribe_attack_stale=tribe.attack_target"` faults the guest at
  0x00D521BA (data 0x120), as lab 20261113-103507 did.
* `coop.drama target [<tribe obj hex>]`: `attack_target event=... tribe=... place=... alive=... fix=... dropped=...`,
  the creature attack event's object property 0x5F11333 (docs/re/tribe.md#tribe-attack-event-target); the event must
  have been seen first (`coop.drama start 7`).
* **attacker_owner** also checks the monitor's `damage:` line of the UFO's 0.1 hp hit in the host's game log
  (BUG-1077): `1 hit by object owner=- posse=0`. The new kind `object` (npc.cpp log_hit) is any attacker that is not a
  creature or citizen noun (UFO, vehicle, turret, building); its creature fields are not read. Before, the line read the
  UFO's bytes at the creature flags' offset and said `pack ... posse=1` in 3 of 6 runs (the posse_damage gate failed;
  the gate was right, its input wrong). Twin: `SPORE_LAB_FIXOFF="attacker_owner=npc.hit_log_object"`.
* **tribe_bounce_world is warm again** (it went back to cold in [the warm batches](#testing-w49-warm) for BUG-1078):
  `tribe_bounce_world,tribe_member_air --in-order` on lane 7 with the fix, the successor from a warm reset: no fault in
  20261113-125057 and 20261113-125618 (tribe_member_air itself OK in the second; in the first its own "the guest sees
  the throws" check failed, which it does now and then cold too). Regression of the branch: tribe_gameover_reload,
  tribe_bounce_mirrors, tribe_gameover (one warm FAIL after tribe_gameover_reload, OK alone and in the same order on
  lane 7), play_tribe --quick: OK.
## The players' own hut falling on the host (2026-11-13, fix/w49-fault)
<a id="testing-own-hut-fall"></a>

BUG-1076. `tribe_own_hut_fall` (tribe fixture, warm, ~2 min): the host forms an NPC tribe 45 m away
(`coop.tribe npc_tribe 3 45`), then gives that village's hut and the players' own hut the game's killing blow
(`coop.tribe hutfall <x> <y> <z>`, host or local play: the hut's combatant TakeDamage, vt 0x18, with its health + 10
and no attacker, also while a cinematic plays). For 45 s the guest's game must keep the players' hut standing (its
combatant state never 2 in `coop.realign planet hut`, fl bit 2) and the same object (a reload of the guest's own save
makes another). Twin `SPORE_LAB_FIXOFF="tribe_own_hut_fall=realign.own_hut"`: the guest's hut falls 3 s after the
host's and its key frame shows the game's own "Oh, the humanity! Your tribal hut has been destroyed!" caption (lab
20261113-132309); with the fix the hut stands, smoking, with `own_hut_kept` counting (20261113-132309-2).
* The host's own game shows that caption too and waits for its OK; nothing pauses the guests meanwhile (BUG-0960's
  wait covers the tribe knocked out only).
* Since BUG-1081 (`tribe.hut_defeat_wait`) the guests wait during that caption too:
  docs/06-testing.md#testing-hut-defeat-wait.
## Two copies of one instance: refused (2026-11-13, fix/w49-fault)
<a id="testing-double-instance"></a>

BUG-1075. In lab 20261113-074535 (lane 4) every cold start of the campaign tests had a second copy of the same
instance booting next to the first (its log: `console: cannot listen on 127.0.0.1:478NN (err 10013)`; the two pids
in the crash report and in the lab's copy of sporekit.N.log differ). Both copies use one profile and read and write
its galaxy save at boot; one such boot crashed in the game's star read (docs/re/space.md#space-star-null-planet-record).
* `spore.sh run` now refuses (exit 3) a start of an instance that runs on the lane or was started under 20 s ago,
  until `spore.sh kill` (marker `SporebinEP1/mods/logs/.started.<inst>` in the lane's game folder: shared by every
  worktree that uses the lane). `SPORE_ALLOW_DOUBLE=1` starts anyway.
* `lane.run_host()` / `lane.run_guest()` print the refusal as a note and go on: the "did not answer in N s, start it
  again" paths (twoinst, rejoin tests) wait for the first copy instead of making a second one (BUG-0267 saw such a
  copy hang).
* A test that kills one game by pid (`kill_game`) and starts it again at once is not refused: its marker is older
  than 20 s.
* Boot loop measurements (fix/w49-fault): 12 cold boots of the tribe fixture's profile under load, 0 faults; 16 with
  a deliberate double start, 0 crashes, 3 never reached the galaxy menu in 120 s.
* Tests that start a game again without `spore.sh kill` (checked 2026-11-13, fix/w49-hutwait): `kill_game` (SIGKILL by
  pid) then `run_guest` 1-3 s later: space_colony_rejoin / space_colony_crash, tribe_portraits, nest_species,
  coop_long_session's restart, coop_mem_census `--solo` (no restart); an in-game `quit` then a start:
  space_badges_rejoin (waits until the console is gone, then 3 s), coop_mode without `--fixture` (waits until the
  console is gone, then 3 s). None can hit the 20 s refusal: each restarted game had booted to its world first
  (well over 20 s). The "already runs" refusal is what could hit: a game process still tearing down after its console
  closed. Not seen: space_badges_rejoin, space_colony_crash, space_colony_rejoin (lab 20261113-141352, lane 7),
  nest_species, tribe_portraits (20261113-141547, lane 6) passed with the guard, no refusal note in their logs. The
  `wait_up(inst, 90)` then `run_guest()` retry paths (twoinst, the rejoin tests) cover a refusal; space_badges_rejoin
  and coop_mode have no retry.
## The host's hut-destroyed caption holds the guests (2026-11-13, fix/w49-hutwait)
<a id="testing-hut-defeat-wait"></a>

BUG-1081. `tribe_hut_defeat_wait` (tribe fixture, warm, ~1.5 min): the host gives the players' own hut the game's
killing blow (`coop.tribe hutfall <x> <y> <z>`, docs/06-testing.md#testing-own-hut-fall; no NPC tribe needed). The
host's game shows "Oh, the humanity! Your tribal hut has been destroyed! ..." 7.4 s after the blow (the cinematic
first) with `busy: cinematic,input_lock,paused`. Checked on the guest's game: its time stands within 6 s and still
8 s later (`busy: paused`, the game's cGameTimeManager), no caption of its own ("humanity" or "Alas" in `coop.ui
find`); then the host presses Enter, its game reloads its save and is back in Tribe play, the guest's time runs
again within 20 s and the players' hut stands in both games (`coop.realign planet hut`, fl bit 2 clear).
* The wait is BUG-0960's (`tribe.gameover_wait`): one shared condition on the host (`gameover_why`: the tribe out,
  or its hut, cTribe +0x368, in combatant state 2); the news (MSG_NPC_ANIM kind 20) carries the reason byte, the
  guest's note names it. `coop.status`: `tribe game over wait: host_up why hut_ups ...`.
* Twin `SPORE_LAB_FIXOFF="tribe_hut_defeat_wait=tribe.hut_defeat_wait"`: the guest plays on (`busy -`), lab
  20261113-140058; with the fix 20261113-140055.
* The guest's co-op note ("The tribal hut is destroyed: waiting for Alice (host) ...") is in its log at the pause;
  the feed line has faded by the key frame 9 s later.
## tribe_gameover_partner's timing, and the chief's other animation tracks (2026-11-13, fix/w49-chief)
<a id="testing-gameover-partner-timing"></a>

* BUG-1083: `tribe_gameover_partner` failed about 1 in 5 with no caption at all. Cause: the test's own blows. The game
  posts the game over only at a member's fall that sees fewer than 2 members up (docs/re/tribe.md#tribe-gameover-list);
  the old test hit both guest members with two console calls back to back, and when both fell before the first one's
  behaviour tick no fall saw it (`busy -` under a knocked-out chief: lab 20261113-140322, 20261113-142822 #3). Now the
  test kills the guest's members one at a time and gives the last killing blow 84 s after the chief's fall (the chief
  stands up 91-97 s after it: still down at the last fall, up 6-12 s later, which BUG-0922's members-rule twin
  needs). It prints the game's up list (`list=N [#ids]`, cTribe +0x354 read with mem.read) and the host's `busy`.
  Knobs: `GO_PARTNER_KO_WAIT` (60), `GO_PARTNER_LAST_AT` (84); twin `GO_PARTNER_SAME_FRAME=1`: the last two killing
  blows in one `coop.tribe pincer a,b ...` call (one frame): no game over (FAIL). `coop.tribe pincer` takes a comma
  list of victims for that.
* BUG-1072: `tribe_chief_tracks` (tribe fixture, warm, ~2.5 min): both games' animation state of the host's chief read
  with `mem.read` every 0.4 s for 90 s (the playing tracks, docs/re/tribe.md#tribe-chief-tracks); of the samples where
  both play the same non-main track or the idle, 85 % must have their times within 0.3 s. Key frames `chief1` /
  `chief2`: the same camera at the chief. `PROBE_RAW=1` prints every track's fields and raw dwords (exploration). Twin
  `SPORE_LAB_FIXOFF="tribe_chief_tracks=tribe.mirror_phase_tracks"`: 34 % (lab 20261113-150319); with the fix 98 % and
  96 % (20261113-150637).

## The Creature stage end, a host's pause and foreign clicks in Tribe (2026-11-13, fix/w49-tctl2)
<a id="testing-stage-end-pause-foreign"></a>

* BUG-1085: `stage_end_vote` / `stage_end_guest` (coop_stage_end_vote.py, creature fixture, ~3-4 min each) end the
  Creature stage the players' way: `coop.dna add 3000`, the brain caption's check (CAPTION_OK, after 6 s of
  `movie=1`, every 10 s), then History and its check (HISTORY_BTN / HISTORY_OK of coop_campaign.py) every 25 s until
  the game builds the request. The test reads the request from the game's log (`editor request in Creature: editor
  465C50BA tag 064AA168`), so a run where the game never offered the stage end fails instead of passing on nothing.
  `stage_end_guest` with the fix off clicks "done" in the guest's stage-end editor and prints how far the guest goes
  (observation, the run fails anyway). `coop.vote stageend` builds the stage-end request (tag 0x64AA168);
  `coop.vote evolve` now builds the mating editor's (0x12191CA, an evolution inside the stage, as every test using it
  meant). `coop.vote` prints `stage-end votes`, `guest stage-end requests refused`.
* BUG-1085: `editor_now` and `creature_mating` share the mating recipe (`coop_creature_mating.mate_click`: the mate the
  game picked, Backspace, a left click on it); `editor_now` no longer starts with a mod-built request. The game's
  mating request comes ~25 s after the click (the egg cinematic).
* BUG-1086: `tribe_host_pause` (tribe fixture, warm, ~1 min): the host's Esc; the guest's `busy: paused` and its toast
  "Alice paused the game ..." within 8 s (the note comes 1.5 s after the guest's pause: ~3 s after the Esc); Resume
  Game (uifind) and both run within 15 s.
* BUG-1087: `tribe_foreign_click` (tribe fixture, warm, ~1 min): a real click 20 px above the screen point of the
  host's member farthest from the guest's own (`coop.targets objs` gives the root; the body stands above it; a click
  on the root point often hit the ground), a box when the click refused nothing; `coop.status` prints `foreign clicks
  N told M`. Toast texts may hold an apostrophe: read them with `'(.*?)'(?= \||$)`, not `'([^']*)'`.

## Cell level changes round a partner, 0.7.14 C2 (2026-11-13, fix/w49-cell2)
<a id="testing-cell-c2-0714"></a>

| Test (suite) | What it checks in the game | FAILS with |
|---|---|---|
| `coop_cell_levelup_area.py` (`cell_levelup_area`, Cell fixture, ~4 min) | the guest 60 m left of and 40 m below the host (the fixture's host is near the level's right edge: `tp 200 0` ended 5 m away, the areas one), six level changes (+-150, world scale 0.5 <-> 1.5); before each the host marks the cells in its visible box and in the same box round the guest's cell (`coop.pool areas mark`), 5 s later `coop.pool areas`: per area gone, and the DestroyCell caller (0xE7C03C the old tier shrinking away, 0xE7C3E6 the cull). Printed (asserted with `--strict`, BUG-1064 open): pooled over the up and over the down changes the share of the partner's area the level change removed against the host's own; `coop.pool tilestat` check_warns did not grow (every live tile of the pool in a list, BUG-1066); the partner's view centre within 5 m of its cell while the scale moved (`centre_err`; 17-37 m without the fix) | `SPORE_FIX_OFF=cell.view_centre_scale` (the centre), `cell.scale_food_flush` off failed (retired in 0.8.15; the tile pool) |

* Per change the two shares are noisy (5-100 cells an area; an up change removes 50-97 % of either): only the pooled
  shares are asserted. `coop.pool tilestat` also prints `unshared=` (our tiles taken out of the host's list after a
  rescale) and `scale_flushes=` (flushes before a moving-scale step). `coop.pool areas` also prints each view centre
  with its cell and tile count, and `centre_err settled / moving` (the farthest a partner's centre was from its cell
  since the mark).
* ~ superseded (2026-11-13, fix/w49-cell3): "the guest 60 m left of and 40 m below the host" never held (1-8 m at the
  marks) and the shares are asserted by default now: docs/06-testing.md#testing-cell-levelup-area-apart.

## Cell level changes round a partner, the areas apart (2026-11-13, fix/w49-cell3)
<a id="testing-cell-levelup-area-apart"></a>

`coop_cell_levelup_area.py` (`cell_levelup_area`, ~5 min) reworked for BUG-1064:
* Before each change the guest goes 70 m (world scale 0.5, before an up change) or 30 m (1.5, before a down change)
  left of and below the host (`coop.pool tp`), and the host's camera onto its cell (`coop.pool camsnap`, new: a still
  cell's camera stays where a rescale left it, 7-40 m off). The single `tp` right after the start never held: in all
  labs of fix/w49-cell2 the guest was 1-8 m from the host at the marks and the "partner's area" was the band round the
  host's box (the reason for the 26-66 point excess seen there).
* A change is pooled only when the two areas are apart at the mark (more than two box widths in x or y) and the
  host's view centre is within 10 m of its cell; the shares are asserted by default (`--print-only` prints them):
  pooled per run the partner's area may lose at most 25 points (up) / 15 points (down) more than the host's own.
  Data for the margins (20 runs): partner minus host -14 .. +17 (up, mean +2.4, sd 9.2), -38 .. +9 (down, mostly
  well below 0); one area alone loses 2-57 % of its cells in one down change (the cull reads whole tiles).
* `coop.pool areas` prints more: `rings <area>` culled / marked per sixth of the box half (ring 6: at the edge or
  beyond), per level against the food level, and of the cells with a live parent cell; `cull <area>` per cull 0xE7C3E6
  of a marked cell: the age of the boxes it read (`stale`, `maxage` in sim frames), the area's box centre off its
  cell (`maxoff`), how far out the culled cells were (`maxrel`, box halves), and whether IsTileActive would have
  kept the tile with the host's box moved onto the area's cell (`fresh_ok`), with the area's own box (`box_ok`), with
  the union (`union_ok`); `passes skipped by the tile cap`. The first four culls per mark go to the host's game log
  (`coop: areas: cull area ...`, positions, the tile, the scale).
* FAILS with `SPORE_FIX_OFF=cell.view_centre_scale` (the centre check: 15.7 / 21.7 m, lab 20261113-171219) and
  `cell.scale_food_flush` (the tile pool check).


## Q1 continued: the campaign's cinematics, the Tribe end and the finale (2026-11-13, fix/w49-camp)
<a id="testing-w49-camp"></a>

**BUG-1073: the cinematics left off by the host's Tribe reload.** The jump campaigns' stuck Civ end (captures that never
took a city) and much of the unreliable Tribe end on the campaign's own planet (#testing-w49-tests) had one cause in
the game: after the live Creature -> Tribe change the cinematic manager is off (+0x15F 0, CRG2TRG) until the Tribe
start turns it on, and the mod's reload of the host's Tribe 6-7 s after that change can come first; a load never turns
it on (docs/re/civ.md#civ-cinematics-enabled). Seen in 3 of 6 runs of this branch with a watcher on the flag. Fix:
gamefixes `game.cinematics_on_load` (a load into a stage turns them on, logged "the cinematics were off after the load
into mode ...: on again (BUG-1073)").
* `coop.cine [on|off]`: the flag (`enabled=`), the manager's state (+0x2C, a cinematic runs) and id (+0x148), the
  restores. Tests set the flag as the game's own stage changes do.
* `cine_load` (coop_cine_load.py, tribe fixture, 2 games, ~2 min): the host's cinematics off, its `coop.load` of
  civ_npc in game, a Capture with its cinematic: it must play and the city must change hands on both games.
  `SPORE_FIX_OFF=game.cinematics_on_load` FAIL 20261113-141811, PASS 20261113-142022.
* With the flag 0 in Tribe the host bot's box never selected its own members (`no member selected` 32 times in
  campaign_tribe_end 20261113-133534, 0/5 in 30 min); the full campaigns' minimap calibration read one view for three
  clicks (inferred: the view moves of the minimap / card clicks go through the cinematic manager). A watcher for the
  flag: read `[0x167EB50]` +0x15F with `mem.read` (or `coop.cine`) every few seconds.
* `campaign_civ_jump` (suite entry, ~45 min, no suite): the campaign's jump path on purpose (CAMPAIGN_OLD_TRIBE=1, the
  Tribe timeout 12 min, then the civ_npc jump, Civ by captures, Space, the finale). Lab 20261113-133150: the flag was 1
  in that run (no race), all 10 cities taken through their cinematics; its finale stuck on Bob (below).

**The Tribe end on the campaign's own planet** (campaign_tribe_end; `CAMPAIGN_STRICT_TRIBE` is now on by default: a
Tribe timeout is a failing `stuck`, `CAMPAIGN_STRICT_TRIBE=0` the old `info`):
* the raid orders keep a home guard (the players' chiefs and `HOME_GUARD` = 3 members next to the village;
  `CAMPAIGN_RAID_ALL=1`: all go): the game over by population (no player member with health) reloaded the save at 4/5
  in 20261113-120534.
* More shortcuts (printed `shortcut:`, `CAMPAIGN_OLD_RAID=1`: off): the nearest standing village first (a village at
  318 m: two raids of 300 s without a fall, the raiders killed on the way, full campaign 20261113-142203); every 60 s
  of a raid the raided village's members take the blows of the players' members (`coop.tribe pincer`; their defenders
  killed 6-12 raiders a raid and a village raided the players' home back, a game over reloaded at 2/5 in
  20261113-145317); a hut under 45 hp is cut to 1 (one stood at 4 of 750 for minutes once its raiders were dead).
* Runs of this branch (campaign_tribe_end, Tribe end the players' way):
  20261113-125218 (flag 1) Civ reached; 20261113-125221 (flag 1) Civ reached; 20261113-133534 (flag 0 the whole
  Tribe, before the fix) 0/5 in 30 min; with the fix: 20261113-142311 Civ in 17 min; 20261113-145317 a game over at
  2/5, then 1/5 at the timeout (before the pincer and the nearest pick); 20261113-153633 (pincer, no nearest pick yet)
  Civ in 15 min, 5 conquests of 1.5-3 min; 20261113-160426-2 (all of it) Civ in 12 min (the lab failed it on BUG-1082's
  sync gate); 20261113-163143 Civ in 15.5 min (BUG-0440's proxies gate). The full campaign 20261113-142203 (home guard only): 3/5 in 30 min (the far
  village), the jump.
* Monitor gate `ground`: Tribe members are not judged while the host's own line says `busy=cinematic` or `editor`
  (`agl_cine`, default 1; 0: as before): during the Tribe end change the game holds members where they stand while it
  removes the village's ground stamp under them, 16-18 m up for 76-100 s on every game (20261113-125218 member #129,
  -153633 member #67, both `bt=046A27F6`). A member up in the play phase still fails it (BUG-1088, 20261113-142203).
  Checked with `monitor.py replay` on the three runs.

**The full campaign** (`lab.py run =campaign`, 4 players, Cell to the core): 20261113-160426 (lane 4, all of the
above) went Cell -> Creature -> Tribe -> Civ -> Space and the finale the players' way, **no jump, campaign RESULT: OK**
(81 min; the Tribe end in 17 min, 9 captures with their cinematics, every player in the core with the Staff of Life).
The lab failed it on one sync-check gate in Civ (BUG-1089: 14 host NPCs at the planet's centre, 525 m from a guest's
proxies). Earlier full runs of this branch: 20261113-142203 (home guard only) the Tribe timeout at 3/5, the jump, then
Civ, Space and the finale complete; lab gates BUG-1088.
* What still fails a full campaign at the lab level (every run of this branch had one, each a ticket): BUG-1082
  (sync-check, a member apart during raids), BUG-1084 (guest faults at 0xC23469), BUG-1088 (ground gate, a member up in
  a fight), BUG-1089 (sync-check, Civ NPCs at the centre), BUG-0440 (proxies gate, campaign_tribe_end 20261113-163143,
  reopened).

**BUG-1079: the finale's zoom-out.** The host's ship was destroyed in the Space play without its death cinematic
(BUG-1073), spacecoop forced the respawn, and the new ship lacked the drive the bots add; to_galaxy now gives the ship
the drive before the first wheel turn (`OLD_FINALE_DRIVE=1`: the old bot). The full campaign 20261113-142203 (jump to
civ_npc, then all 9 captures with their cinematics and Civ -> Space by the game) ran the finale to the Staff of Life.
When the zoom-out fails the bot now prints the finale state, the ship and its drive (Bob in 20261113-133150, near the
core right after "Fly to Alice", not explained).

**Found on the way** (tickets, not fixed here): BUG-1082 (a guest's mirror of an NPC village member 114 m off, sync-check
MISMATCH, 20261113-125221), BUG-1084 (BUG-0684's null bundle fault at 0xC23469 on a guest in Tribe while the host edits,
20261113-142311), BUG-1088 (a player member in the fight node 3-8.75 m up for 36 s in the Tribe play, the ground gate,
full campaign 20261113-142203), BUG-1089 (a guest's proxies of Civ NPCs the host has at the planet's centre,
full campaign 20261113-160426); BUG-0440 seen again (campaign_tribe_end 20261113-163143).

## The guest's frozen trees at the host's next away (2026-11-13, fix/w49-bundle)
<a id="testing-w49-bundle"></a>

* `tribe_away_bundle` (coop_tribe_away_bundle.py, tribe fixture, 2 games, warm, ~3 min; BUG-1084): the guest counts the
  host as in an editor (`coop.awaytest 1`), its member is ordered to take up food the test puts on the ground
  (`coop.wobj bundle ground`, `coop.tribe order <id> 14 <spot> 18C431C`), its tree is held in the bundle node
  0x04623E0C state 3 (`coop.tribe freezeat <id> 04623E0C 3 5`), the host is back (`coop.awaytest 0`): 10 s later the
  member's tree must hold no bundle the guest's game no longer lists; then a second away of 25 s, no faults.
  `SPORE_LAB_FIXOFF="tribe_away_bundle=tribe.away_tree_end"` FAILS on the stale bundle (the fault itself was not forced).
* `coop.awaytest 1|0` (a guest): the host counts as in an editor (away after 4 s, back 1 s after 0) while the host's
  game plays on: the editor stand-in for tests. A `coop.menu` + `coop.load` instead renumbers the host's members (the
  guest's mirrors are made again, `coop.tribe ai <id>` says "no such member"), unlike an editor visit.
* `coop.tribe freezeat <id> <node hex> [state [ticks]]` (a guest): that mirror's tree is held in the node from the tick
  it is there in that state or a later one (after that many more ticks), until the host is back.
* Pitfalls: a member sent to gather by the guest's own game (`order <id> 2`) keeps gathering (the order record stays)
  and does its delivery inside the gather node (states 19, 0x12-0x14), never in 0x04623E0C; the gift (`order <id> 9`)
  runs node 0x0462855E. 0x04623E0C comes with an order to take up a ground bundle (14) or food in hand.
## civ_wild_pooled (2026-11-13, fix/w49-proxy)
<a id="testing-civ-wild-pooled"></a>

* `civ_wild_pooled` (BUG-1089, civ_npc, ~110 s): both cameras on the herd, the guest shows it (census by net id,
  `coop.census creatures`); the host opens its pause menu (Esc; `frozen_s` of `coop.npc` must grow), its camera pans
  to the other side of the planet (the relevance pass may park creatures by itself, printed), then `coop.npc pool <id>`
  on up to 3 herd members still in the world; for 6 s of the pause the guest must show no live proxy of a pooled id.
  Twin: `SPORE_LAB_FIXOFF="civ_wild_pooled=npc.frozen_pooled_rts"` FAILs (the guest keeps [1, 2, 3]) and also trips
  the sync-check gate with the campaign's own signature ("n: 14 apart", ~525 m: a second herd the game parked by
  itself during the pause), lab 20261113-174015.
* Pitfall: plain `coop.census` lists no Civ wild creatures with a net id for the test's purpose; use
  `coop.census creatures` (as civ_wild_sync does).

## Members in the air: tribe_member_hang, tribe_member_air part 1 (2026-11-13, fix/w49-raid2)
<a id="testing-w49-raid2"></a>

* `tribe_member_hang` (coop_tribe_member_hang.py, tribe fixture, host at 10 fps over the player network, ~2.5 min,
  BUG-1082): three player members held 12, 60 and 110 m up on the host (`coop.tribe hang <id> <m> <s>`, after every
  physics update, game::test_hang); the guest's mirror must be within 3 m of the host's member in 80 % of the reads
  and up in the air. Members whose node places them themselves (busy ones) drop out of the hold: the test takes the
  newest members first (`coop.tribe spawn 6`) and another one when the host's own reads go down. It prints the air
  counters (`coop.tribe anims`: sent / rx / placed / landed / culled_lifts). `SPORE_FIX_OFF=tribe.mirror_hang,game.air_culled`
  FAIL 20261113-183101; PASS 20261113-182858, 20261113-183101-2.
* `tribe_member_air` part 1 (BUG-1088) now expects a member floating on deep water to read as on the ground: at the
  water's surface (coop.ground's `water`), agl_hi under 3 m on two trace marks; the suite's monitor allowance for it is
  gone. `SPORE_FIX_OFF=monitor.tribe_water` FAIL 20261113-183402-2 (agl_hi 15.18); PASS 20261113-183656,
  20261113-183656-2.
* Reading a ground finding or a member "over the ground" line now: a swimmer reads 0 (its height over the water's
  surface); what is left is a member really over the terrain or the water. For a sync-check `t: 1 apart` compare the
  two positions' directions: the same direction and different radii is a member in the air on one game.
* Regression of the branch (lanes 2 and 3): play_tribe --quick, tribe_member_air, tribe_member_hang, tribe_mirror_ground,
  tribe_mirror_jump, npc_air PASS (20261113-184358, -184358-2); puppet_air FAILs "no jump of the puppet while it walks"
  on the base rel/0.7.14 too (20261113-185616) and with game.air_culled off (20261113-185217-2): BUG-1092.

## A held animal proxy: tribe_proxy_held (2026-11-13, fix/w49-proxy2)
<a id="testing-tribe-proxy-held"></a>

* `coop_tribe_proxy_held.py` (`tribe_proxy_held`, ~2 min, tribe fixture, BUG-0440): the host walks one of its animals
  at 2.5 m/s through the nearest nest and back (`coop.npc dashto <id> <x> <y> <z> <m/s> <s> [vel factor]`, written on
  the terrain after the states went out, as `coop.npc dash`), replaying the herbivore idle animation 731EA3EA
  (`coop.npc bhv <id> <anim>`, host: played and reported to the relay as the BT's own starts); on the guest
  `coop.npc pushback <id> <m/s> <s>` moves the proxy back in each of its game's creature updates (planted hold, the
  6.9 m/s measured in a natural case). Judged on the guest's own proxy error (`coop.npc list` err). Fix off
  (`SPORE_FIX_OFF=npc.proxy_hold`) fails, also on the monitor's proxies gate. `NEST_PUSH=0`: the walk alone.
* Probe commands added with it: `coop.npc raised <r> [x y z]` (nests within r m and the surface over the terrain at
  0-8 m from them), `coop.npc objnear <x> <y> <z> <r>` (the nouns within r m).
* Natural cases are rare: 1 in 5 chaos_tribe runs (lab 20261113-191751), ~10-19 % of play_tribe / chaos_tribe runs in
  the lab history, almost all near a herd's nest.
* puppet_stops (BUG-1093, fix/w49-stops): the bodyrec stop slide (`body_trail.stop_slides`) is judged only while the
  walker's own creature still stands within 0.15 m of its stop: the stop walk's next walk starts 1.0-1.2 s after a stop,
  inside the 1.5 s window, and its gopos teleports the walker 10-15 m (false FAILs of 0.35, 10.9, 12.7 m). The uncut
  measure is printed (`uncut (BUG-1093, not judged)`). `SPORE_FPS=21` makes the walker's game send every other frame
  without `net.send_phase` (states ~95 ms apart): the twin for that fix (FAIL 20261113-204729 #2, about 1 run in 6;
  `build/host/net_tests` with `SPORE_FIX_OFF=net.send_phase` fails deterministically).
* coop.track dump has new columns at the end: ex age knee hz ow (the puppet's extrapolation past its newest state, that
  state's age, drive.puppet_fall's knee, the median arrival horizon less the one-way latency, the one-way latency; the
  own avatar's row: age = time since its state was due). coop_puppet_walk's track json also holds both games' bodyrec
  rows (`body_walker`, `body_observer`), so a stop can be analysed after the run.

## The campaign's Tribe end: a village the bots' clicks never reach (2026-11-13, fix/w49-camp2)
<a id="testing-w49-camp2"></a>

BUG-1091. campaign_tribe_end 20261113-181333 (fix/w49-proxy, lane 5) stuck in the Tribe advance at 1/5: from the
second village on no bot's raid click came ("the view did not reach the hut", then "no member selected (4-7 own)"), so
the hut was never cut (the cut waits for the host's click: without it the conquest gives no goal) and 15 ordered members
left it at 750/750. Not a mod bug: the cinematics were on (village cinematics played on the host at 18:25:55), nothing
in the four games' logs differs from a passing run but the bots' missing orders (the guests sent 0-1 orders in the
whole Tribe, 4-11 in passing runs). The driver then raided the same village for 25 min: a raid of 300 s without the
host's click ended and the nearest-first pick took that village again; its "3 tries, another village first" rule
counted per raid and never reached 3 (a try of tribe_clicks takes 1.5-2.5 min).
* Now (coop_campaign.py): the tries count per village over its raids, and a raid that ends without the host's click
  puts its village aside for 4 min (when another stands), printed `tribe: no attack click of the host on village N in
  its raid: another village first`. When the host's box finds no own member (they are out raiding where the view does
  not reach) it looks at the players' village and boxes its members there. `CAMPAIGN_OLD_RAID_SKIP=1`: before.
* The host's click prints `BUG-1091 diag:` when it fails (own members on screen, the view's centre, the bots' step
  counts, a screenshot in out/lane<N>/shots/bug1091_*.png for the first three).
* Twin: suite `campaign_tribe_noclick` (`CAMPAIGN_PLANT_NOCLICK=18`: for 18 min the bots' clicks on the first village
  raided while another stands never come, each try takes 110 s as in the failing run). See the ticket for the runs.
* Not reproduced naturally in three runs with the diagnostics (20261113-190337, -193334, and -200131 with the failing
  run's seed 492354972: Tribe ended in 13-15 min). The minimap's reach: docs/re/tribe.md#tribe-minimap-map.
* Planting the first village raided does not work: the game forms the other villages only after the first conquest
  ("1 standing"), so no rule can go elsewhere (20261113-204040: 22 min on village 1, then 3/5 at the timeout).

## The campaign's editors at a few fps: a lost parts drag (2026-11-14, fix/w49-civedit)
<a id="testing-w49-civedit"></a>

BUG-1096. campaign_tribe_end 20261113-231423-2 (rel/0.7.14, lane 5): the goal bar 5/5, the vote 4/4, the host in the
City Hall editor at 23:35:50, then "Alice: editor done" every 8 s for 30 min. The host's screenshot at the timeout: the
City Hall editor empty, "You need at least 3 parts to Save". The driver drags the three parts once (the third "done"
try, 23:36:15); that drag was lost: the machine was loaded (load average 25-31, an unrelated process at ~780% CPU), the
host ran 11-14 fps with hitches up to 2.7 s, the three other games 3-7 fps. A passing run of fix/w49-camp2
(20261113-224609) had the same clicks at 65 fps and left both editors in about 35 s each. Not a mod bug: the vote, the
editor's own pause and input lock and the trace lines are the same in both runs; nothing waits or refuses in the mod.
* Now (coop_campaign.editor_parts_due): while the editor stays up the parts are dragged again every 4 tries (the 7th,
  11th, ...), each time slower (`drag_slow(..., pace)`: 2x, 3x, at most 4x the waits), printed `the editor still up
  after N "done": three parts dragged again`. `CAMPAIGN_OLD_EDITOR_DRAG=1`: one drag only (before).
* Test: suite `tribe_civ_editor_slow` (`SPORE_FPS=host:3`, `coop_tribe_civ.py --player-editor`: the editors are left
  the driver's way, at most 20 tries each; checks the host leaves each editor). FAIL with `CAMPAIGN_OLD_EDITOR_DRAG=1`
  20261114-000115 (the first drag lost at 3 fps: one part on the plot, "You need at least 3 parts to Save", 14 tries),
  PASS 20261114-000120 (the City Hall left after the drags of tries 2, 6, 10: 14 tries; the vehicle editor 8; Civ).
* Load only: the same rel/0.7.14 code with the old driver passed campaign_tribe_end 20261114-001918 once the load was
  gone (the host at 60-65 fps, one drag per editor, Civ after 936 s of the Tribe advance).
* `coop.ui find` does not see the red "You need at least 3 parts to Save" line (always False): the retry counts tries.
* fix/w49-edslow (the final check failed the test 2 of 2, 20261114-005006 / 20261114-022615): the parts were placed but
  the creation had no name ("You must give your creation a name before you can save"). The kit's `click` presses 3 and
  releases 6 frames after the call, and the next command's move takes the cursor at once: at 3 fps the dice click 1 s
  before "done" was released over "done". Now `coop_campaign.editor_click` and `drag_slow` also wait in the game's
  frames (`wait.frames`; at 60 fps the old seconds still dominate). Rule for drivers: after a `click` that another
  input follows, wait at least 6-8 frames, not a fixed second. PASS 20261114-030645, 20261114-031607 (4 tries per
  editor), FAIL with `CAMPAIGN_OLD_EDITOR_DRAG=1` 20261114-032537 (one part, "need 3 parts"). The end-of-Tribe check
  polls `stage_end` up to 60 s (7-8 s at 3 fps).
* campaign_tribe_noclick 20261113-231423 (lane 6) of the same batch is another case: the City Hall editor ended in 37 s;
  the planted 18 min of lost clicks plus the loaded machine (raids of 185-321 s) brought the goal bar to 5/5 only at
  23:50:53, and the 30 min of the Tribe advance ran out back in Tribe after the City Hall, before the vehicle editor's vote.
## A warm reset clears the fault count of the tests before (2026-11-14, fix/w49-warmfault)
<a id="testing-w49-warmfault"></a>

* BUG-1097: `Checks.faults()` reads SporeKit's exception logger (`exc`), which counts from the game's start. A
  warm reset kept the count, so a test started warm after `kit_cmd_fault`, `kit_present_fault` or
  `kit_overlay_fault` (`reports=True`: they fault the host on purpose and check that themselves) failed on their
  faults ("FAIL lab: faults in the log: host faults: total faults: 5", 0xC0000005 at sporekit.dll+0x33ABB; seen as
  same_view and npc_ai_lookup in the 0.7.14 final check 20261114-005006). `twoinst.warm_reset()` now calls
  `exc clear` on both games first (`clear_faults()`; the reset's own faults count for the new test) and prints
  "(warm reset: the faults of the tests before cleared: host N, guest M)" when there were any. The fault tests stay
  warm. A fault test's own `exc` line now shows only its own faults (kit_overlay_fault 3, it showed 5 after
  kit_cmd_fault).
* Twin: `SPORE_WARM_KEEP_FAULTS=1 tools/lab.py run kit_cmd_fault,same_view --lane 6 --retry 0 --no-build
  --in-order` FAILS (20261114-025716), without it PASSES (20261114-025857, 20261114-030034).
* Another warm-only failure of that check is not this one: npc_ai_lookup's "0 reuses" (BUG-1099,
  [known issue](archive/known-issues-2026.md#issue-npc-ai-lookup-reuse)) is the guest's heap, the faults are on the host.

## GPU memory of the lab: garbage on key frames above the card's VRAM (2026-11-14, fix/w49-spacegfx)
<a id="testing-gpu-overcommit"></a>

BUG-1098. VRAM in use (`/sys/class/drm/card1/device/mem_info_vram_used`, readable without root, sampled every 10 s
during two campaign_space runs on lane 4 with other agents' lanes running): 5.2 GB with 2 games, 9.0 GB with 8,
10.1 GB avg / 10.8 max with 10, 11.2 avg / 11.8 GB max with 12 games, GTT 2.0-2.8 GB. About 0.66 GB a game (1440x1080,
DXVK) over a base of ~3.9 GB (desktop, other programs). The card has 16.0 GB (16368 MB): about 18 games fit.
* The rel/0.7.14 final check 20261114-005006 ran 22 games at 01:18 (five 4-player tests and play_space on six lanes;
  the "6 lanes" rule of 6.19 counted 2-player lanes): ~18.4 GB wanted, MemAvailable down to 4.9 GB. Two guests of
  campaign_space drew garbage (docs/archive/known-issues-2026.md#issue-gpu-overcommit-garbage); the same test alone on lane 4 was
  clean twice (20261114-025653, 20261114-031143).
* Key frame review: garbage in the scene, the textures and the HUD at once on one game of a loaded run is this; repeat
  the test alone before opening a mod bug. A quick look at the count: `pgrep -x SporeApp.exe | wc -l`.

## The 0.7.14 final check's gate failures (2026-11-14, fix/w49-fcgates)
<a id="testing-fcgates-0714"></a>

Lab 20261114-005006 (rel/0.7.14 4dd8d2be, 6 lanes) and its rerun 20261114-022615. Verdicts:
* campaign (monitor `ground`, host: partner 1's members 1.26 m under, 2 lines from s 1790): not BUG-1088's water rule
  (member_agl_of never gives a value under 0 that the terrain reading did not), a rare class seen since 0.7.10 (lab
  20261107-141346, -1.16) and in three campaign_tribe_end lines of Nov 13; nothing named the member. BUG-1104: the
  tribe watch now logs `tribe: member #N of player P is X m under the ground at (...)` (node, speed, height over the
  game's surface and the water); open in known-issues.
* campaign_tribe_noclick (sync-check n204 9.1 on Carol, n204 8.1 on Dave): Carol's game time stood (`busy=paused`)
  from s 610 to the end of Tribe (30 min), Dave's from s 1440 (16 min): an epic's proxy made 7 m up could not come
  down. Each began when the driver's caption click and the mod's forced end of the village caption (BUG-0983) came in
  the same second; BUG-1101, open. tribe_conquest_guest now also checks that the guest's game time runs after the
  conquest (`paused` not in busy) and prints `coop.pauses`; `--click-at-close` clicks the caption's check 7.5-8.7 s
  after it comes up (not reproduced in 3 runs: lab 20261114-031126, two of them had no caption at all).
* campaign_civ_jump (hitch 2312 ms on extra1, Tribe): load. extra2 stalled 1065 ms at the same moment, nothing logged
  on either; the minute before extra1 ran 10 fps (min 2); the same run has Tribe hitches of 1954 / 1577 ms in campaign
  and 29 over 1 s in all; no 0.7.14 change adds work per frame in Tribe (game.air_culled walks at most 64 holds).
* civ_wild_pooled (n129 690.9): BUG-1100, fixed (`npc.frozen_reused`); test `civ_wild_reused`.
* tribe_attack_stale (4 checks from "the game-over caption is up on the host"): the scenario did not happen: no member
  of the host's tribe died in the 60 s of `coop.tribe pincer` (members 30 -> 36, no knock-out, no cinematic) where the
  rerun's tribe was out at s 40; the later checks follow from it. Test noise (precondition), not a mod finding.
* tribe_foreign_click ("the guest's screen says whose member it is ([])"): the note was logged (s 29.1, "That member
  is Alice's") but not seen on the screen in the 4 s window and not in the key frame; passed 3 of 3 on lane 7
  (20261114-030318). Not explained; watch it.
* tribe_away_bundle (t: 2 apart): BUG-1102, the test's forced host-away rounds; now sync-force windows.
* npc_walk_tribe (drawn error p50 0.11 > 0.1): load. Over the 13 recorded runs of Nov 10-14 the p50 follows the
  guest's frame rate: 0.02-0.03 m at 46-66 fps, 0.05-0.08 at 28-32, 0.11 at 22 (this run), 0.14 at 14.
* puppet_walk (traceback): BUG-1103, a test bug (a remote line without a state reads pos (0 0 0)).

## Game-time pause tests and tools (2026-11-14, fix/w49-pause)
<a id="testing-pause-leak"></a>

BUG-1101.
* `coop.pauses trace` (any instance): every cGameTimeManager Pause / Resume is logged as
  `pauses: Pause(<reason>) -> <count> from <return address>`; `coop.pauses add|sub <hex>`: one raw Pause / Resume of a
  reason (a planted leak). The reasons a player's own stand counts on a guest in Tribe: 0x4BF38A4 (Esc, F1, F2, Tab,
  modal), 0x4BF38A8 (P, no modal).
* `coop.tribe cine <name>` plays a cinematic on that game (TRG_TotemPole_Conquer, TRG_Upgrade: played while the first
  plays, it is queued, as the game's upgrade does); `coop.tribe caption_race <msg hex> <send|post> <before|after>` arms
  the guest's next forced end of a village caption (BUG-0983) to also send / post that message of the caption (the OK
  0x44EE075, the skip 0x44EE076, the script's pause step 0x46AC0AC) before or after its EndCinematic.
* tribe_pause_leak (~2.5 min): the planted leak (the pause step after the end) is released after the net's 20 s, a raw
  0x4BF38A7 too, the owner's late Resume is counted back to 0, P stays paused 30 s. FAIL with
  SPORE_FIX_OFF=tribe.guest_pause_net (lab 20261114-041620), PASS 20261114-041605, -042104.
* tribe_caption_race = tribe_conquest_guest `--click-at-close` (clicks 7-9.6 s into the caption, ~1.5 min): never
  reproduced the campaign's stand (lab 20261114-035207, -035953 x3, -040018 x3).
## Probing a tribe member under the host's ground (2026-11-14, fix/w49-under)
<a id="testing-tribe-under"></a>

BUG-1104 (not reproduced; docs/re/tribe.md#tribe-member-under). `tribe_under_probe` (extended, tribe fixture, the host
at 10 fps, about 4 min): coop_tribe_under.py with modes for each suspect (throws with `kit.test.hang` long frames,
`--sinks` members put under the ground with `coop.tribe sink`, `--raid` the fixture's NPC hut, `--stomp` the co-op
epic put on a member with `coop.tribe epic on`, `--bodies`, `--racks`, `--secs` an epic fight). Its one check: a member
put 0.8-2 m under the ground is on it again within 1 s (the game's physics does it in 0.1-0.3 s), the reason no single
placing can be what the campaigns' monitor saw. `coop.tribe airprobe -1000` lists every member (`surf=` over the
game's own surface point) and the bodies the host tracks (`B` rows). Only the 4-player campaigns hit the real case
(8 trace lines in November, in raids and epic fights): look for the tribe watch's `is .. m under the ground` line.
## Reuse hunts that wait for the free (2026-11-14, fix/w49-reuse)
<a id="testing-w49-reuse"></a>

* BUG-1099: `npc_ai_lookup` and `proxy_identity` needed a new creature in a freed proxy's block and got it by luck
  (0 of 21 rounds in the final check 20261114-005006). Their hunt is now `coop.npc reusehunt p<id> 300 xwkb4f40`:
  `w<N>` makes no creature until the block is free (the free check also sees a merged chunk now, the target's own
  header grown, [docs/re/creature.md#creature-reuse-merged](re/creature.md#creature-reuse-merged)) and ends the round
  when it is not free after N frames (60); `k` keeps the misses, `b4` 4 a frame, `f40` 40 tries after the free; a
  target whose chunk before is free (header bit 0 clear) ends the hunt at once. The tests take proxies whose heap
  neighbours are in use first (`coop.npc chunk p<id>`: `size= prev_used= used= next_used= refs=`), hunt a proxy made
  again once more, up to 60 rounds in 170 s. `SPORE_REUSE_FLAGS=x` (the hunt before), `SPORE_REUSE_SETTLE`,
  `SPORE_REUSE_FRAMES`, `SPORE_REUSE_ROUNDS`, `SPORE_REUSE_HUNT_S`; `SPORE_REUSE_DIAG=1` prints the chunk per round,
  `SPORE_REUSE_STALE=1` also `coop.staleref` (a 7 s scan: fails the hitch gate).
* Measured on lane 6, each after 5 warm tests (creations_package_close, creature_kills, creature_join_apart,
  social_meter_retry, kit_present_fault; `--in-order`): before (old hunt, 20261114-031112) npc_ai_lookup 1 reuse in 8
  rounds, proxy_identity 2 in 10 (passing by luck; the final check 0 in 21); after: 20261114-043831, -044423,
  -045018 all PASS, npc_ai_lookup reused in round 1 each time, proxy_identity 2 reuses in 2-3 rounds; one cold guest
  hunted to the end: 21 of 27 rounds. proxy_identity_tribe PASS (20261114-045609, 1 reuse in 3 rounds). Twins still
  FAIL: 20261114-045701 (`npc.ai_lookup_live` off: engaged #1; `npc.proxy_identity` off: driven [1, 2]).
* In that twin run creature_kills (cold, the first test) failed "killed host NPC #20 with real input (3 combat
  keys)"; it passed in the 6 runs before on this branch and its code is not touched (seen once).

## A Space world without a captain (space_captain_none, 2026-11-14, fix/w50-captain)
<a id="testing-captain-none"></a>

* `coop_space_captain_none.py` (suite `space_captain_none`, warm, `space` fixture, ~75 s cold): the host's captain
  key goes to 0 (`call Simulator::GetPlayerEmpire` + `mem.write` at +0xC4), `coop.save`, `coop.share`; the guest's
  game asks "Name Your Captain" ~5 s after the share (probe `SporeCoop::NameCaptainDialog_Show`). The dialog's dice is
  at (916, 555), its check at (937, 631) at 1440x1080; the check is greyed out while the name is empty.
  `coop.captain species 1BADBEEF` before the check makes the copy of the species fail (the game sets captain 0),
  `coop.captain species restore` after it. `coop.captain open` opens the screen as the Space update does (the
  adventure mission screen, Decline / Accept, with the captain's portrait): without the fix the guest crashes at
  0xA055B5 at once (the reporter's signature). Opened this way without an offer, Decline may not close it (Esc).
* The rank badge of a captain-less empire runs the captain screen's equipment panel first, which faults inside the
  game (0x5971D4 or 0xC02A14, handled) and stops before the portrait: the badge alone does not reproduce BUG-1111 in
  the lab (docs/re/space.md#space-captain-portrait-null). The test allows only these two faults.
  ~ superseded (2026-11-18): see [the captain screen without faults](#testing-captain-items); each fault is allowed
  only while its guard is off.
* Twin: `SPORE_LAB_FIXOFF="space_captain_none=game.captain_portrait"`.

## Start-up waits on a signal instead of fixed sleeps (2026-11-15, feat/w51-labstart)
<a id="testing-start-waits"></a>

Plan 0.7.15 A9, BUG-1112. The cold start and the warm reset of `twoinst.start` (and the extra guests of
`coop_multi.start_extra`, the lane starts of `lab.py run`, `spore.sh kill`) slept fixed times between their steps.
Each wait now polls a real signal (`tools/tests/startwait.py`), with the old sleep as its upper bound: a signal that
never comes costs the old time, never more.

| step | was | now (bound = the old value) |
|---|---|---|
| after `spore.sh kill` (cold start) | `sleep 2` | until `spore.sh procs` (new: every process of the lane kill would end) is empty |
| `spore.sh kill`: between TERM and KILL | `sleep 1` | until the lane's games are gone, checked every 0.1 s (no game: no wait) |
| between the guest's and the host's launch | `sleep 2` | until the guest's game process runs (`spore.sh pids <inst>`: its sandbox and wineserver are up) |
| console up, host menu, host in its world | polls of 1 s, 1 s, 2 s | 0.25 s polls |
| after the host is in its world | `sleep 4` | `startwait.settle`: its frame counter moves and its game time runs (`coop.pauses` paused=0) |
| before the guest's join | `wait.frames 200` from that moment | 200 frames of the guest's galaxy menu counted from the first poll that saw it (`MenuFrames`: the menu came up while the host loaded, usually nothing is left) |
| after the guest is in (cold) / the warm reset | `sleep 4` / `sleep 3` | `settle` on both games |
| extra guests (coop_multi) | `sleep 2` between launches, 1 s menu polls, `wait.frames 200` | the same three signals |
| `lab.py run`: between two lanes' starts | `sleep 5` | until the lane's first game process runs (a test without a game: the 5 s) |

The host's `wait.frames 240` in its menu (a frame count, not a sleep) is unchanged. The start lines now say how long
the settle took: `(both games ready in 26 s: ..., host settled 14, ...; settle 0.5 s)`, `settle at the 4 s bound`
when the signal did not come (a guest standing on its stage entry's pause: `twoinst.game_runs` waits for that where a
test needs it). `SPORE_START_FIXED=1` is the twin: every wait sleeps its old time. Unit test:
`tools/tests/labstart_selftest.py` (fake consoles and clock: a signal at once, later, never; a frozen counter; a game
that does not answer; the menu frames).

Measured 2026-11-15 (lanes 4 and 5, `team,select,frames_loop`, the old code from a detached checkout of rel/0.7.15
beside the new one at the same moment, then the lanes swapped; the machine at load 14-40 on 12 cores from other
agents' lanes): four run pairs, 56 start-ups a side.

| | old (labs 20261115-012709, -014126, -015204, -020417) | new (20261115-012729, -014106, -015224, -020357) |
|---|---|---|
| cold start, median (min-max) | 39.5 s (27-71), n 28 | 25.5 s (18-74), n 28 |
| of it: after the host is in, before the join, after the guest is in | 4 + 4 + 4 = 12 s | 2 + 0 + 2 = 4 s |
| warm reset, median (min-max) | 20 s (18-23), n 14 | 17 s (15-22), n 14 |
| of it: the settle after the guest is in | 3 s | 1 s |
| the four runs together | 2831 s | 2488 s (-12 %) |
| results | 41 OK, 1 FAIL | 41 OK, 1 FAIL |

The one FAIL on each side is frames_loop's frame count at a load of 34-40 (old and new alike, see
[the budget](#testing-lab-budget)); every other run of each test (14 on the new code: team, select, frames_loop) passed.
The cold figures include the second display (lane 4 of the new code drew on it, see below). The other stages on the
new code, 5 runs each of tribe_coop, cell_coop, civ_coop and space_coop (labs 20261115-022047 on lane 5,
20261115-022517 on lane 4, cold and warm): 20 of 20 passed, the settles 0.3-1.7 s, 2 at the 4 s bound. The twin
`SPORE_START_FIXED=1` (lab 20261115-022027, team x3 cold): 29-32 s, every settle at its bound, as before. Earlier on the same day
on a calmer machine (load 6-10, old code): cold 29-38 s (labs 20261115-010610, -011356), warm 18-21 s; the 0.7.14
record (docs/audit-0.7.15/tests.md): cold median 33 s (p90 45), warm 19 s (p90 23).

## A second headless display (2026-11-15, feat/w51-labstart)
<a id="testing-two-displays"></a>

Plan 0.7.15 A16 (owner decision 12), BUG-1113, after [BUG-0663](#testing-xwayland-saturation). `tools/headless.sh`
keeps `SPORE_HEADLESS_DISPLAYS` headless GNOME Shells (default 2). Each is its own `setsid` + `dbus-run-session` with
its own runtime folder `$XDG_RUNTIME_DIR/<name>` (config, state, cache, D-Bus, its Wayland socket and its Xwayland's
auth file), as the first one always had: a headless shell that shares the real runtime folder unmounts the Flatpak
document portal when it stops (the global rule; `/run/user/$UID/doc` stayed mounted through 3 up / down cycles of the
second shell on 2026-11-15). Lane N draws on shell `(N - 1) % displays`: `sporecoop-headless` (lanes 1, 3, 5, 7, 9,
the shell of before) and `sporecoop-headless-2` (lanes 2, 4, 6, 8, 10); a 4-lane final check on lanes 2-5 puts two
lanes on each. `spore.sh run` passes its lane; `headless.sh name` prints the lane's shell, `headless.sh list` every lab
shell that runs with its DISPLAY. `SPORE_HEADLESS_NAME` names one shell outright (trials); `SPORE_HEADLESS_DISPLAYS=1`
is the one shared shell of before. Both shells have the same two 5760x3240 virtual monitors (two D3D9 adapters,
6.20; the grid of 1440x1080 cells). `tools/labbudget.py display_name` has the same rule (the self-test compares both
for lanes 1-10 and 1-3 shells); `lab.py`'s Xwayland sampler (the `(load)` verdict) samples the lane's own Xwayland and
`results.json` names it (`xwayland.display`). Never the owner's session: nothing here talks to `/run/user/$UID`'s
own Wayland or D-Bus sockets.
* VRAM of the second shell (sampled around 3 down / up cycles with 8-12 games running): 0.5-1.4 GB, about one to two
  games' worth. With both shells up the card holds about 16 games, not 18: the budget below reads the VRAM, so it
  holds the line by itself.
* Games of other worktrees on code before this branch still draw on `sporecoop-headless`, whatever their lane.
* The load it takes off: in the A/B of [the start waits](#testing-start-waits) the shared Xwayland (old code on lane 5,
  with every other agent's games) peaked at 70-88 % of a core per test (lab 20261115-014126), the second one serving
  lane 4 alone at 4-5 % (20261115-014106, `xwayland.display` sporecoop-headless-2), at the same time.

## The machine budget and fps-scaled limits (2026-11-15, feat/w51-labstart)
<a id="testing-lab-budget"></a>

Plan 0.7.15 D1, BUG-1114 (TST-3 of docs/audit-0.7.15/tests.md). The lab capped lanes, not games: the 0.7.14 final check
ran 22 games where about 18 fit the card (BUG-1098), and one Xwayland served them all (BUG-0663). `tools/labbudget.py`
is a second gate after the memory gate: a test starts only when the machine has room for the games it adds.
* Its games: `suite.games(t)` (the metadata: `games=` of its entry, 4 for a campaign, N of `--players N`, 2 otherwise,
  0 for `make test`); the games its lane already runs count as its own (a warm test adds none).
* Machine-wide (other runs and worktrees too): every `SporeApp.exe` (`pgrep -x`; its lane from its working directory,
  its display from its environment's `DISPLAY`), the card's VRAM (`/sys/class/drm/card*/device/mem_info_vram_used`,
  no root), each lab Xwayland's share of a core over the last 10 s. Games of tests started in the last 90 s that are
  not up yet count as starting (their VRAM fading over the 90 s, as the memory gate does).
* Rules (env to change them): at most 18 games (`SPORE_LAB_GAMES`); used VRAM + 0.66 GB a game still to come
  (`SPORE_LAB_GAME_VRAM_GB`) under the card less 0.5 GB (`SPORE_LAB_VRAM_FREE_GB`); at most 10 games on one display
  (`SPORE_LAB_DISPLAY_GAMES`) and its Xwayland under 80 % of a core (`SPORE_LAB_XW_ADMIT`); while a load-sensitive test
  runs, or for one to start, at most 12 games (`SPORE_LAB_LS_GAMES`). A load-sensitive test held by that rule alone
  for 10 min (`SPORE_LAB_LS_WAIT`) starts anyway and says so; a test that cannot start while nothing of its run runs
  fails as `not started` after 30 min (`SPORE_LAB_BUDGET_WAIT`). `SPORE_LAB_BUDGET=0`: no budget.
* Load-sensitive (`suite.load_sensitive`, `LOAD_SENSITIVE` prefixes, or `load_sensitive=` on an entry): npc_walk*,
  puppet_walk*, puppet_stops, tribe_walk*, tribe_npc_dash, creature_npc_dash, body_trail* (32 entries): the top of
  the mixed-result list of TST-3.
* A lane whose worker has nothing left ends its warm games at once (they counted against the lanes still running).
* The lane cap of 6.19 (`SPORE_MAX_LANES`, 6) stays as an upper bound; the final check stays on 4 lanes.
* The 5 s between the lanes' starts waits for the lane's first game process instead ([start waits](#testing-start-waits)).
* Seen at work (lab 20261115-012729, lane 5, other agents' runs on the old code all on the first display):
  `(budget: team#3 on lane 5 waits: 10 games on its display sporecoop-headless, 0 starting there, 2 of its own: over
  10 on one Xwayland (BUG-0663))`, then `starts after 5 s: 8 games run`.

**fps-scaled limits** (`tools/tests/fpslimit.py scaled(fps, base, per_frame, cap)`: `per_frame / fps` kept between the
limit at full speed and a cap under every recorded FAIL of the twin). Evidence: the logs of every lab run under
`SporeCoop/out/lab` and `SporeCoop-wt/*/*/out/lab` (Oct 23 - Nov 14), per test the value of each check, the observer's
printed fps and the `SPORE_FIX_OFF` lines.
* **npc_walk_tribe, the drawn error p50 (changed)**: fix on (no switch off), by the guest's fps: 0.02-0.04 m at 46-69
  fps, 0.04-0.09 at 26-32, 0.11 at 22 (the 0.7.14 final check 20261114-005006, failed), 0.11-0.17 at 16-18 (rel/0.7.14
  20261114-050940 failed at 16 fps, 0.17), 0.12-0.14 at 12-14; twin npc.walk_tribe off (retired in 0.7.15) 0.27-0.29 at 35-56
  fps (20261101-085037-fix-w30-npc-walk). The fixed 0.10 sat at a quarter of the gap at full speed and under the fix's
  own values below 25 fps. Now `3.0 / fps` within 0.10 (30 fps and faster: unchanged) and 0.20 (every twin value is
  over it at any fps); the check line prints the limit and the fps. `SPORE_NPCWALK_FIXED_P50=1`: the fixed 0.10.
* **puppet_walk, the step check (unchanged)**: before Nov 3 it failed at low fps (fix on: matched p10 71 % under 25 fps,
  82 % at 25-34), since then 100 % matched at 25-65 fps in every recorded run (BUG-0407's windows): no case left.
* **body_trail_tribe_player (unchanged)**: it runs at a fixed 30 fps (`SPORE_FPS=30`), so its failures are not the
  fps; and its twin overlaps it (members' longest stretch over 2 m: fix on 0.37-2.91 s, `drive.lead` off 0.30-4.17 s;
  p90 1.05-3.35 m against 1.83-2.97 m): no limit between the ranges exists; moving it would let twins pass.
* **tribe_walk_mobile, tribe_npc_dash, puppet_stops, npc_walk (unchanged)**: since Nov 10 every recorded failure of
  their checks without a switch off came from branches fixing those bugs at the time (fix/w49-proxy2, -npcwalk,
  -throw, -puppet, -stops), at 25-66 fps; none on a rel branch. tribe_walk_mobile already leaves frames after a hitch
  out and stops judging on a loaded machine (`LOADED`).
* **frames_loop, "frames go on without Present" (unchanged, no twin)**: more than 30 guest frames in 3 s of
  `frames.source loop`; 303 recorded runs: median 193 frames, passes from 31; it failed with 17-29 only under a
  load of 34-40 on 12 cores (20261106-221554 and both sides of this branch's A/B, 20261115-012709 / -012729: base and
  new code alike). The bug it guards (frames stop) gives none, so a limit of a few frames would still catch it, but
  no switch brings that bug back to show the twin FAIL: left as it is (the budget keeps such loads away from the
  lab's own runs).
## Lab verdicts, failure reasons, the flaky ledger and the repeat rule (2026-11-15, feat/w51-labverdict)
<a id="testing-lab-verdicts"></a>

0.7.15 A7, A8, A15 (BUG-1116, BUG-1117, BUG-1118; audit docs/audit-0.7.15/tests.md TST-2, TST-8 and its open
question 2, owner decision 11). Code: tools/labverdict.py (pure), wired in tools/lab.py and tools/labcov.py; unit
tests: tools/tests/labverdict_selftest.py (`make test`, part `unit-verdict`).

**Verdicts.** Every result has `verdict` PASS, FAIL or INCONCLUSIVE in results.json.
* INCONCLUSIVE: the test says its own precondition did not happen: `RESULT: INCONCLUSIVE <why>`; the older
  `RESULT: SKIP <why>` (56 places in tools/tests today) means the same and needs no change. A RESULT: FAIL anywhere in
  the output wins. Use it only where the scenario did not happen by luck, load or the bot (no second free lane, the
  case did not come in the time, a slow host); never where the mod can be what prevents the scenario (then it is a
  FAIL).
* It is never a pass: the console shows `INC`, summary.md `INCONCLUSIVE`, the count line "N INCONCLUSIVE (not
  passed)"; results.json keeps `ok: true, skipped: true` for it (older tools read those), `why` holds the reason.
  One INCONCLUSIVE does not fail the run (as SKIP before).
* Several in a row fail: when the test was INCONCLUSIVE in its last runs and this one makes `INCONCLUSIVE_STREAK` (3)
  in a row (the ledger below: every worktree, any branch, twins and quick runs left out), the result becomes FAIL with
  `FAIL lab: INCONCLUSIVE 3 runs in a row (<why>): the precondition never happens; ticket candidate`. It stays a
  failure in every later run until the test passes or fails on its own; summary.md and `lab.py flaky` list it under
  "Ticket candidates". Open a ticket for it (kind test, or the mod's kind when the mod prevents the scenario).
  summary.md lists only the tests INCONCLUSIVE in that run too (BUG-1362, 2026-11-20: a test judged in the run ended
  its streak; before, the list came from the history before the run and named tests that had just passed).
  `lab.py flaky` lists the history as recorded.
  Measured 2026-11-15 over 17 456 recorded results: no test is 3 in a row on all branches today (content_civ is 3 in a
  row on rel/* alone), so the rule fails nothing that passed before.
* Neither half of a twin: `lab.py fixcheck` leaves INCONCLUSIVE results out (also those the streak rule made FAIL):
  before, a fix-off run that only printed RESULT: SKIP counted as the FAIL that confirms a "SPORE_FIX_OFF=x fails"
  claim (2026-11-15: two claims had such a half: cell_chunk_killer, lab 20261113-022622, and mirror_fx_keys, -014333 and
  -014513; both stay confirmed by a real FAIL). The release rule (`lab.py coverage --commit`) lists an INCONCLUSIVE result as `INCONCLUSIVE (not a pass ...)`
  and fails only on the streak FAIL.

**Failure reasons.** `fails` of a result: the lab's own FAIL lines and the test's FAIL lines as before (`make test`, the
lab's `unit`: its failed part first, `FAIL make[1]: *** [Makefile:177: unit-lint] Error 1`, before the self-tests'
planted FAIL lines that hid it in lab 20261115-014727); a failed test
without any gets one from its output: a campaign's findings (`FINDING [stuck] ...` -> `FAIL stuck: ...`, info findings
never), else the campaign report's `[kind] HH:MM:SS stage/phase: text` lines, else the exception of its last
traceback (`FAIL harness: TimeoutError: timed out`), `FAIL lab: the test ran past its timeout`, `FAIL harness: no
RESULT line` or "printed RESULT: FAIL without a FAIL line". Replay over the records (2026-11-15,
`labverdict_selftest.py --replay`): 144 campaign failures, 61 with an empty reason (`[stuck]` only: 47; a traceback
in the start: 14); every one of the 61 gets a reason now.

**Twins in results.json.** `fix_off`: the SPORE_FIX_OFF the test ran with (the lab's environment, or SPORE_LAB_FIXOFF
for that test); `twin`: knobs of the lab's environment that plant an old behaviour (`labverdict.TWIN_ENV`: `*_OLD*`,
`OLD_*`, `*PLANT*`, `*_TWIN`, `SPORE_*_FIX=0`, `*_GUEST_CMDS`; e.g. `CAMPAIGN_OLD_TRIBE=1`, `UI_GOLDEN_TWIN=...`).
Limits: a knob with another name is not seen; a knob in a suite entry's own command (campaign_tribe_noclick's
`CAMPAIGN_PLANT_NOCLICK=18`) is part of that test, not a twin. Results written before the field: the
`SPORE_FIX_OFF: <x> off` lines in the first 64 KB of the test log (1873 of 17 456 results).

**The flaky ledger: `lab.py flaky [--days N] [--branch 'rel/*'] [--test X] [--all] [--top N]`.** Every results.json
under the main checkout's and every worktree's out/lab (`loggates.lab_dirs`, ~1 s for 4850 runs; the log scan for
older fix-off lines ~3 s cold). Per test: fails / runs (INCONCLUSIVE apart), the same on rel/* and main, commits with
both a PASS and a FAIL ("mixed"), INCONCLUSIVE and its streak, twin runs left out, the last failure's reason; worst on
the release branches first. Twins (fix_off, twin, or a fix-off line in the log) and quick runs are never in a rate.
Checked against the audit's numbers: campaign 38 of 63 on rel/main, partner_pass 6 of 8, tribe_camera_null 5 of 7,
1873 twin results (the audit found 1901 by a looser match). Each run's summary.md lists, for every failed, flaky or
INCONCLUSIVE test, its history before the run (`known flake: 5 of 11 failed on rel/main, ... mixed on 3 commit(s)`;
"fails every run"; "no history") and the run's console prints the same lines at the end. This replaces the summary's
"Unstable tests (all runs)" from `out/lab/flaky.json` (one checkout's own history, twins counted as failures); the
file is still written.

**`--repeat N` and `--until`.** The copies of a repeated test (`X#1` .. `X#N`) stop as soon as the answer cannot
change any more; the copies not yet started are dropped (those running finish and count):
* `--until clear` (default): stop when PASS and FAIL were both seen (the test is mixed: flaky, or a one-in-N bug), or
  each of the first 3 decided runs FAILED (fails at least about half the time: the 90 % Wilson lower bound of 3 of 3
  is 0.53), or each of the first 3 runs was INCONCLUSIVE (the precondition does not happen). A test that only passes
  runs all N: a one-in-N bug needs them (to show a 1-in-3 bug with 90 % takes about 6 runs, a 1-in-10 bug 22).
* `--until fail`: fail fast, stop at the first FAIL (a reproduction is all that is wanted).
* `--until all`: every copy (the old behaviour; to measure a rate).
At the end (console, summary.md "Repeats", results.json `repeat`): `repeat X: FAIL k of n (r %, 90 % interval lo-hi
%), INCONCLUSIVE i; m of N runs, stopped early (why)`. The interval is Wilson's (z 1.645). For a fix proof run the
fix-on side with `--until clear` (any FAIL stops it: the fix does not hold) and the twin with `--until fail`.

## Test impact selection: lab.py run impact (2026-11-15, feat/w51-labverdict)
<a id="testing-impact"></a>

0.7.15 D5 (BUG-1119, audit TST-7). Code: tools/labimpact.py (its docstring is the map); `lab.py impact [--base <rev>]
[--why]` prints the selection and the reason for each test, `lab.py run impact [--base <rev>] ...` runs it. For fix
branches and the integration runs between merges only: **the final check and the release rule stay full.**

* The change: `git diff <merge base of base and HEAD>` plus uncommitted and untracked files. Default base: of `main`
  and the local `rel/*` branches the one with the nearest merge base (a branch made from rel/0.7.15 gets rel/0.7.15).
* How the map is built (in this order, labimpact.select): docs / *.md / .agents / .claude: nothing; a changed `add(...)` line of
  suite.py: that test; the lab's own tools (lab.py, labcov, labverdict, labimpact, loggates, tickets, the lints, the
  *_selftest.py): `unit`; a test script or helper under tools/: every suite entry whose script is it or imports it,
  transitively (the `import` lines of tools/*.py and tools/tests/*.py); tests/*: `unit`; a stage module
  (labimpact.STAGE_FILES: cellsync / cell_logic.h -> Cell; npc, nest, creature_hp, hunt_hits, drama, social, teamplay,
  parts, hud_portrait -> Creature; tribe -> Tribe; civ -> Civ; space*, squadron -> Space): every `full` test of that
  stage plus every `full` test without a known stage (cross-stage); a .sym change: the stages of the files that ask
  for the changed names (a core file among them: all); anything else (coop.cpp, debug.cpp, game.cpp, world.cpp, net/,
  sporekit/, sdk/, loader/, updater/, Makefile, an unknown path): core, all of `full`. Always: the `smoke` suite and
  `unit`. The changed lines of C++ files add the tests that name a fix switch (COOP_FIX) whose name or variable is on
  them (`SPORE_FIX_OFF=<switch>` in suite.py, as labcov's claims, or the name in the test's script), and the stages of
  the stage modules that handle a `MSG_*` named on them.
* The stage of a test: its fixture (tools/tests/fixtures.py `stage`), else `--fixture X` in its command, else a stage
  word in its name (`npc_walk_tribe` -> Tribe); none: cross-stage (93 of the 802 `full` tests).
* Replay over the 83 merges v0.7.10..v0.7.14 (the current suite, 802 `full` tests, 3942 suite-minutes): 67 merges
  touched a core file (coop.cpp alone 49 of them) and select all of full; 6 stage-only merges select a median of 274
  tests (1462 suite-minutes, 37 %); 10 tests / tools / docs merges a median of 32 tests (122 suite-minutes, 3 %). So
  today it pays for tests-only and stage-only changes; for the rest coop.cpp has to shrink first (B2 of the plan).
* Limits: the map knows files, not behaviour. A stage module can break another stage through shared state (such a
  regression shows only in the final check); a test that reaches code through a console command defined in a core
  file (debug.cpp) is found only by its stage; tests outside `full` (nightly-only, players, extended, campaign, multi)
  are selected only when their own script or entry changed; a new stage module must be added to STAGE_FILES, else it
  counts as core (safe, not narrow).

## Campaign reporting and segment reruns (2026-11-15, feat/w51-labverdict)
<a id="testing-campaign-segments"></a>

0.7.15 A6 (BUG-1115, audit TST-1, owner decision 10). Code: tools/tests/coop_campaign.py, campaign_lib.py (pure
helpers, unit tests in labverdict_selftest.py `campaign`), suite entry `campaign_segment`, `lab.py run --segment`.

* **FAIL lines.** Every finding that fails the run (any kind but `info`) prints `FAIL <kind> <stage/phase>: <text>`
  next to its `FINDING [kind]` line, at the moment it is found (so a campaign the lab kills at its timeout still has
  its reasons). Recorded runs without the line get their reason from the findings anyway (the lab, see
  #testing-lab-verdicts).
* **The jump is on by default** (it already was: `--no-jump` turns it off; `--jump` is accepted for clarity; no suite
  entry passes `--no-jump`). CORRECTION (2026-11-15, feat/w51-labverdict): the audit (TST-1) read the `campaign` entry
  as stopping at a stall without `--jump`; coop_campaign.py's `--jump` has defaulted to on since the jump was added. A
  stall therefore ends a run only when the jump itself fails (`stuck jump:<stage>`) or when the guests do not follow.
* **Segment saves.** At the start of every played stage the host saves (`coop.save`, up to 6 tries 5 s apart while an
  editor or the last save's box is up; then until the slot's files rest, up to 90 s) and the run keeps that slot as
  `<run>/segments/<stage>.tgz` (the fixture layout Games/Game0) and its planet in `segments.json`. Measured: Cell
  start 4 s. A save that is not made (Space on a planet) leaves the stage without one: its rerun starts from the
  stage's fixture (said in the timeline). After a jump the stage is saved at its start like any other (lab
  20261115-012138: Game10, Zorispe). CAMPAIGN_SEGMENTS=0:
  no saves (the old behaviour).
* **The failed segment.** At the end a failed run prints `CAMPAIGN-SEGMENT {json}` (and writes `<run>/segment.json`):
  the stage of its first failing finding (its `stage/phase`), the next stage (or the end), that stage's save, the
  seed, the minutes. The lab keeps it in the result (`segment`) and prints `rerun only the failed segment ...:
  lab.py run campaign_segment --segment <lab run>`.
* **The rerun.** `lab.py run campaign_segment --segment <lab run id | run dir | segment.json> --lane N` sets
  CAMPAIGN_SEGMENT for the `campaign_segment` entry (`coop_campaign.py --segment "$CAMPAIGN_SEGMENT"`; empty: FAIL with
  the usage). The campaign starts from the stage's fixture (cold, four players), the host loads the segment's save
  into slot 30 in game (`coop.load Game30 <planet>`) and the guests follow by the world share, as after a jump; then
  the segment's phases run as usual (play, advance, the next stage's play). By hand: `coop_campaign.py --from <stage>
  --to <next> --save <run>/segments/<stage>.tgz`. Owner decision 10: a final-check rerun may run only this segment;
  the full campaign still runs once in the final check.
* **Twin of the reporting:** `CAMPAIGN_PLANT_STUCK=<stage>[,<stage>]`: that stage change is not tried and counts as
  stuck (the lab records the knob as a twin, the ledger leaves the run out).
## Kept-state key, out-of-range budgets and coop.kick (2026-11-15, fix/w51-net)
<a id="testing-kept-key-kick"></a>

* `space_kept_key` (coop_space_kept_key.py, Space, cold, about 9 min, two rejoins): Rivals; the guest leaves, another
  game named Bob joins (`coop.space keptkey other on`: a fresh rejoin token for the next joins, never written to the
  token slot nor kept) and must start with 0, then Bob's own game again (`keptkey other off`) must get its kept
  budget back (BUG-1107, twin `SPORE_FIX_OFF=space.kept_token`). Then the guest reports a budget above the game's range
  for 40 s (`coop.space rivalry fakemoney <v> [s]`, tests only) and the host merges to Allies: both games' own money
  must be the sum of the real budgets (twin `SPORE_FIX_OFF=space.money_range`).
* `kick` (coop_kick.py, Creature, warm, about 3 min): `coop.kick` from a guest and for the host itself are refused;
  `coop.kick Bob` ends the guest's session, its co-op chat log (coop.status `chat:` lines) says "the host removed you
  from the session", the host is alone; the guest may join again.
* The per-guest limits of the host (`net.queue_cap`, `net.relay_budget`, docs/04-netcode.md#netcode-limits) are
  unit tested only (net_tests `test_queue_cap`, `test_relay_budget`, `test_kick`; `--off queue_cap` / `--off
  relay_budget` fail); a lab run shows the session's peaks in coop.status (`limits:`) and in sporekit.log
  (`net limits: new peak ...`, at each doubling from 64 KB).
## Crash triage with the debug symbols of the report's version (2026-11-15, feat/w51-build)
<a id="testing-crash-symbols"></a>

* From 0.7.15 the release job publishes `SporeCoop-<ver>-debug-symbols.tar.xz` (B5, BUG-1123): the
  unstripped coop.dll, sporekit.dll and steam_api.sporekit.dll (DWARF, ~14 MB as xz; the zip, the pack
  and the setup keep their stripped DLLs) and `SYMBOLS.txt` (commit, sha256 of each file and of the
  shipped stripped copy with its `pe_version.py --repro-sha256`). `tools/symbols_pack.sh` writes it
  (called by `tools/package.sh`); the asset is also in SHA256SUMS.txt and attested.
* `tools/crash_triage.py <report>` prints, after the signature lines, `symbols    coop <ver>: <source>`
  and one `symbol     coop.dll+0x...  function+0xN  file:line` per own frame (the fault first, then the
  chain; chain frames are return addresses, symbolised at -1; an inlined frame shows the inlined
  function, its line and `(inlined into <outer>+0xN)`). Where the symbols come from, in order:
  `--symbols <dir|tar.xz>` (its coop.dll must be the report's version: VERSIONINFO, or the
  `SporeCoop <ver>` string in builds before 0.7.12; another version is refused, since the offsets
  would name wrong code), the cache (`$SPORECOOP_SYMBOLS_CACHE`, default `~/.cache/sporecoop/symbols/<ver>`),
  then `gh release download v<ver>` checked against the release's SHA256SUMS.txt (a mismatch is refused
  and not cached). `--no-symbols` skips it. Versions before 0.7.15 have no asset: build the tag
  (`d=$(mktemp -d) && git archive v<ver> | tar -x -C $d && make -C $d -j8 coop sporekit loader`,
  ~30 s) and pass `--symbols $d/build`.
* llvm-symbolizer comes from the pinned llvm-mingw (`make toolchain-path`; `LLVM_SYMBOLIZER` or
  `LLVM_MINGW` override). CORRECTION (2026-11-15, feat/w51-build): the note in the frozen-game section
  above that llvm-symbolizer "is not installed on the lab machine" is outdated: it ships in llvm-mingw.
* Proof: BUG-0688's frame `coop.dll+0x4158E` of 0.7.9, with a build of tag v0.7.9 from `git archive`,
  is `civ::weapon_of(void*)  mods/coop/civ.cpp  (inlined into civ::tick(double)+0x5DE)`, the root cause
  in the ticket.
* Test `tools/tests/triage_symbols_check.py` (make test part `unit-symbols`, ~13 s, needs the build):
  packs the local build with symbols_pack.sh, symbolises a made-up report through `--symbols` (tarball
  and build folder), refuses another version, and runs the download path with a fake `gh` on PATH (no
  network): fetch + sha256 + cache, cache reuse with gh failing, a wrong sha256, gh failing without a
  cache, a pre-0.7.15 report that never calls gh. Against the old tool (`SELFTEST_TRIAGE=<copy>`) 12
  checks FAIL.

## Wire golden bytes, kept-store unit tests and the libFuzzer run (2026-11-15, feat/w51-space)
<a id="testing-wire-golden"></a>

* `tests/wire_tests.cpp` (`make test`, unit-cpp, ASan, under a second): the golden bytes of every Space and shared-pool
  payload (docs/04-netcode.md#netcode-wire-structs). A failing line names the kind and prints the bytes the struct
  wrote, the pinned hex and, where present, the old writer's bytes: a difference is a wire change (0.7.14 and 0.7.15
  must still play together), not a test to update.
* `tests/space_tests.cpp` `test_kept_store`, `test_kept_map`, `test_kept_rivals`, `test_restore_window`: the kept-state
  machine of docs/01-architecture.md#arch-space-kept-store (join, rejoin, crash rejoin with the same id and the code
  before BUG-0810, same-name players BUG-1107, another world, session end mid-restore, the 10 s resend, a restore's
  failed list, Rivals budgets, the BUG-1034 queue and its 64 cap).
* `fuzz_decoders` grew by the wire structs (`game module payloads, mods/coop/wire`, about 1 s of its run).
* `make fuzz [FUZZ_SECONDS=60]`: the libFuzzer build (clang, ASan + UBSan), outside `make test`; CI runs it on every
  push (2 min) and weekly (20 min, `.github/workflows/fuzz.yml`).
## Ratchet lints: object_alive, call guards, lifecycle functions (2026-11-15, feat/w51-guards)
<a id="testing-ratchet-lints"></a>

* `tools/ratchet_lint.py` (in `make test`, part `unit-lint`; B4 of docs/plan-0.7.15.md, BUG-1131) reads every
  `mods/coop/*.cpp` and `*.h` (a glob, no file list) and compares with `tools/ratchet_baseline.json`: what is there
  today passes, more fails. Entries are keyed by namespace (`game::g_in_relay`, `tribe::on_session_end`; a function
  outside a namespace by its file stem), so moving code to another file (the coop.cpp split) changes nothing.
  * `alive`: the number of `object_alive(` calls (comments, strings and the declaration not counted) may only go
    down. A new one fails with the replacement to use (`game::live_ref` / `game::alive`, `game::listed`). Baseline
    2026-11-15: 149 (tribe 39, npc 22, civ 14, game 12, worldobj 8, nest 7, ...; `-v` lists every call).
  * `guard`: a namespace-scope flag named like a re-entrancy guard (`g_in_*`, `*_applying`, `*_depth`, `g_inside*`,
    `*_relaying`, `*_guard`, `*_bypass`; thread_local ones are not checked) that a function sets (`= true`, `= 1`,
    `++`, `callguard::Hold` / `Depth`) while it calls an original-function trampoline `o_Xxx(...)` (between the set
    and the next assignment of the flag, or to the end of the Hold's block) must be registered with `CALL_GUARD` /
    `CALL_GUARD_DEPTH` in its file (docs/06-testing.md#testing-call-guards), or carry `// not a call guard: <reason>`
    on its definition (or the line above) or on the set line. Counters (`g_x++` of a statistic) are not guards: the
    name pattern keeps them out (about 130 counters are incremented before trampoline calls). Baseline 2026-11-15:
    `game::g_in_puppet_anim` (2 functions) and `game::g_in_relay` (the effect relay's, 2 functions): BUG-1134.
  * `lifecycle`: a function named `on_session_*`, `on_world_change` / `_end` / `_reset` / `_start`,
    `on_player_join`, `on_player_leave`, `on_disconnect(ed)` must be named in a `LIFECYCLE_STATE` / `SESSION_STATE`
    / `WORLD_STATE` / `LIFECYCLE_HOOK` of its file (lifecycle.h), or carry `// lifecycle-exempt: <reason>` on its
    definition line or the line above. Baseline 2026-11-15: 51 (every one of them; the registry has no observer
    slots yet: they come with C2, which then burns the list down).
* A count below its baseline passes and prints `lower it with python3 tools/ratchet_lint.py --lower`, which writes
  the lower numbers (refused while anything is above its baseline). An entry whose key changed with a move to
  another namespace is renamed by hand in the baseline file.
* `python3 tools/ratchet_lint.py --self-test` (also in `make test`): a clean temporary tree passes (a registered
  guard, a marked one, a thread_local one, a registered and an exempt lifecycle function, code inside strings and
  comments), and each planted violation fails: a second `object_alive(` call, a bare `g_applying = true; o_Apply();`,
  a `++g_hook_depth` around `o_Ev`, an unregistered `on_player_leave`; `--lower` refuses each and lowers a count that
  went down.

## The message manifest and version compatibility tests (2026-11-15, feat/w51-manifest)
<a id="testing-manifest-compat"></a>

B3 / B6 of 0.7.15 (BUG-1136, BUG-1137; docs/04-netcode.md#netcode-manifest, #netcode-compat).

* Unit (`make test`): `validate_tests` `test_manifest` (every type and Space kind once; the generated class, Space
  direction and dispatch tables equal 0.7.14's verbatim copies in `tests/manifest_golden.h` for 0..255 and both roles;
  the direction gate drops exactly the 31 host-only types; the space kinds against each feature's `enum Kind` and its
  registered range) and `test_compat` (conflicts by stage, older peers, the texts); `net_tests` `test_dir_gate`
  (FAILS with `--off dir_gate`), `test_families_wire` (0.7.14's `Hello::read`, verbatim, reads a 0.7.15 HELLO; cut and
  overlong family lists), `test_family_check` (FAILS with `--off family_check`); `fuzz_decoders` (HELLO / WELCOME with
  families); `tools/msg_manifest.py check` and `--self-test` (the docs tables and the family locks: a changed row or
  wire file without a bump fails).
* Lab `compat` (`coop_compat.py`, warm Creature, about 1 min): a guest's crafted host-only MSG_DNA through
  `coop.manifest send 23 <hex>` is dropped and counted by the host; a planted Creature revision on the Creature host
  (`coop.manifest plant creature 2`) refuses the rejoining guest with a text naming both versions (guest's co-op feed,
  host's "was not let in"); a planted Space revision does not. `SPORE_FIX_OFF=net.dir_gate` and
  `SPORE_FIX_OFF=net.family_check` fail. The test resets the revisions at its end (`coop.manifest reset`), also on a
  failure, so a warm lane's next test has the build's own.
* Lab `mixed` suite (`coop_mixed_version.py`, lane B = SPORE_LANE_B): the default old release is now the previous tag
  (v0.7.14; `--old-tag` / MIXED_OLD_TAG another). New checks: the warning on both sides (this build's co-op feed "<old
  player> plays SporeCoop ...: some things may not match", the old release's log "versions differ"). `--plant FAMILY`
  (tests `mixed_plant_guest`, `mixed_plant_host`): this build plants revision 2 of a family the stage uses before Carol
  joins; the join is refused and the refused game's log names both versions (an old guest shows this build's REJECT
  text; this build's guest refuses an old host by the host's first state). `--plant space --expect-join`
  (`mixed_plant_unused`): an unused family does not stop the join, and every check of the normal run follows.
* Pitfall: COOP_VERSION is bumped only at the release, so a branch of 0.7.15 still says `coop 0.7.14.1` and v0.7.14
  says `coop 0.7.14`: the texts name 0.7.14.1 and 0.7.14 (the coop parts differ, so the warning fires).
* Results (2026-11-15, feat/w51-manifest, lanes 10 + 9): `compat` PASS 20261115-031537 / -032912 / -034921,
  SPORE_FIX_OFF=net.dir_gate FAIL 20261115-031637, net.family_check FAIL 20261115-031742. Against v0.7.14:
  `mixed_version_guest`, `mixed_version_host`, `mixed_plant_guest`, `mixed_plant_host` PASS 20261115-032035 and
  -034921, `mixed_plant_unused` PASS -034921 and -040030; SPORE_FIX_OFF=net.family_check `mixed_plant_guest` FAIL
  20261115-035619 (the v0.7.14 guest got in). A v0.7.14 guest shows this build's refusal text as is ("rejected: ...").
## The warm reset closes the co-op window on its lobby page (2026-11-15, fix/w51-space2)
<a id="testing-warm-ui-page"></a>

BUG-1139: a closed co-op window keeps its page (Space, settings) for the next F9, so `coop.uistate 0` in the warm
reset (BUG-0898) left the Space page of `space_rivalry` behind and `space_trade` (warm after it) waited for the
lobby's "Space >" button that the Space page hides. `warm_reset` now sends `coop.uistate reset` (closed and on the
lobby page, as at a cold start; an older DLL reads it as `0`). Proof: `lab.py run space_rivalry,space_trade --in-order`
warm on one lane.

Also on this branch: `space_allies_near` (BUG-1144, `coop.space allies near` prints the game's list of owned stars
nearby, docs/re/space.md#space-near-stars) and `space_badges_rejoin` switches the twin's fixes off in the restarted
guest too (BUG-1135, `net.rejoin_disk`).

## The monitor reads world=- lines; warm tests read counters as deltas (2026-11-15, fix/w51-tests)
<a id="testing-monitor-nowhere"></a>

* The trace lines say `world=-` where the mod's world is 0: no planet or star system, in Space the galaxy view
  (`to_galaxy` of space_allies). The monitor's patterns took only hex worlds, so those own and partner lines were
  dropped, and `Together` paired the galaxy view's partner lines (`same_place=0`, right: the mod's `same_place()` is
  never 1 in world 0) with the own line from just before or after the zoom (up to 6 s off, still the system's world):
  "guest sees host elsewhere for 10 s" while every check passed (BUG-1145, 3 of 13 space_allies runs). Now the lines
  are read and world `-` is no place for `together`; a real separation (both own lines in the system, `same_place=0`)
  still fails (gates_selftest `together_space_apart`). `monitor.py report` over every recorded passed result: only
  one earlier `together` of campaign_space went away, no new violation.
* The same for a NaN position as Windows prints it (`pos=(-nan(ind) ...)`, a guest's ship right after a jump) and a
  state age of `-0.0`: 87 own and 4374 partner lines of 3000 recorded logs were dropped; now every own / partner
  line parses (BUG-1147, gates_selftest "parses ... line"). New trace fields: keep the number format of printf (the
  monitor's token `N`) or extend `N`, never a pattern that silently drops a line.
* Counters of the mod that are diagnostics only (no player sees them, e.g. `coop.space rivalry` hits_got / dmg_got /
  pvp_deaths) count since the game started: a warm game keeps the previous test's. A test reads them as deltas from
  its own start, as coop_space_rival_away does with `restored` (BUG-1146, space_rivalry warm after space_rivalry).
  State a player sees belongs in the lifecycle registry instead (docs/01-architecture.md#arch-lifecycle-registry).

## Tests across sessions: session_restart() (2026-11-15, feat/w51-store)
<a id="testing-session-restart"></a>

Nothing tested across sessions before 0.7.15 E1: every test started from its fixture and the host's game never ran
twice on the same save. `twoinst.session_restart(host, guest, save=True, ...)` plays "a new evening" in the middle of
a test and returns `(host, guest, info)` with the new consoles:

1. `save=True` (default): the host saves its game (`coop.save`: the game's own save into its own slot, as the pause
   menu's Save) and waits for the per-player store's write (`coop.store`: `writes=` grows; the save box is confirmed
   meanwhile). `info['saved']` says whether the game took the save;
2. the guest leaves (`coop.leave`: a clean leave keeps its rejoin token on its disk, BUG-1135), then the host;
3. `spore.sh kill`: both games end, nothing else of the lane is touched: the host's profile keeps its save slot and
   `Games-sporecoop-store`, the guest's profile its kept token file. With `save=False` this is a crash of the host
   after whatever it saved itself (the E2 autosave test);
4. both start cold, SPORE_FIX_OFF and SPORE_FPS are set again in both (`apply_fix_off`), the host loads the slot it
   played (`played_slot()`: the fixture's planet of a cold start or the slot of the last warm reset) and hosts, the
   guest joins (`before_join(guest)` right before) and loads the host's world. ~45 s on a quiet lane.

The restarted games are no warm games for the next test (the lane state gets a knob `(session_restart)`). Every
other test starts without a store: `forget_store()` (cold start and warm reset) removes
`<profile>/Spore/Games-sporecoop-store` of both profiles, as `forget_settings()` does for the session settings.
Tests on it: `space_session` (a guest's colony, badges, Rivals budget and war), `autosave_milestone` /
`autosave_timer` (the host's game killed after its autosave), `civ_owners_session`, `tribe_owners_session`.
A twin run sets the fix switch off in the restarted games too, so a switch that acts when the world opens (the
store's reading) is off when it matters. The store's own status: `coop.store` (world, players, records, writes);
`coop.store save` writes it now (as after a save of the game), `coop.store reload` reads the file again.
## The Tribe outfit and the Civ designs: tribe_outfit, civ_designs (2026-11-15, fix/w51-editors)
<a id="testing-stage-designs"></a>

E4 (BUG-1156..1158, docs/re/creations.md#creations-stage-designs).
* `coop_tribe_outfit.py` (suite `tribe_outfit`, `tribe` fixture, ~1.5 min warm / 2 min cold) drives the Tribal
  Outfitter by real input: the hut (`coop.targets objs` row `hut0p`, clicked 30 px above; the first click after a
  while may only take the focus, the test clicks again until `coop.status` shows the planner's `busy: input_lock`),
  the planner's second tab (204, 40), the card's edit badge (44, 630), the guest's real "I'm ready", the outfitter's
  third tab (260, 40), a slow drag (84, 216) -> (975, 440), Done (1416, 1060); the planner's own check (1416, 1060)
  closes it again. It reads `coop.designs members` (the tribe profile's keys and generation, each member's), the bem
  hash of the profile's creation (`coop.creations modelhash <inst> 2B978C46 40626200`), and the guest's newest save
  for our key.
* `coop_civ_designs.py` (suite `civ_designs`, `civ_npc`, ~1 min after the cold start) gives both profiles another
  creation under the test's ids (as civ_host_building) and sets the host's designs with the game's own setter:
  `coop.designs set <hex id> <hex inst> [<type> <group>]` (0xBF4C50 on this game's player civilization, what a planner
  pick calls; the test helpers `coop.civ bdesign` / `setdesign` only write the entry and re-model nothing).
  `coop.designs culture` prints the culture set without generating entries; `coop.designs editor <hex id>` submits an
  editor request of this game through the Submit hook (the refusal of BUG-1158; with `editors.guest_designs` off the
  editor opens and the test leaves it with the red X at (1380, 1062)).
* Twins: SPORE_FIX_OFF=tribe.outfit_sync / civ.design_sync / editors.guest_designs.
## Space ecosystems and late terraforming records (2026-11-15, fix/w51-eco)
<a id="testing-space-ecosystem"></a>

* `space_eco` (BUG-1148, `space_free`, ~4 min cold): the guest lands on 02460035 (T1, 2 plants, stabilized level 0)
  and places the missing plant size class, two herbivores and a carnivore of its home planet's species through the
  game's own placement function with the player flag (`coop.space eco place <plant|animal> <i> <source PlanetID>`);
  the host's record by PlanetID (`coop.space eco <PlanetID>`: T score, `eco=` the game's PlanetRecord_EcoLevel, the
  species with their size class `/<class>` or diet `/h` `/c`, on the active planet `#n` the live creatures of each
  animal species) must have the guest's lists and level 1 while away and after landing, and creatures of each animal
  species after landing. SPORE_FIX_OFF=space.eco_sync fails (2 plants, level 0 on the host).
* The cargo drop itself is not driven: 02460035 starts its story scene (a crashed spacecraft, "use the Scan Tool")
  when a ship lands, which hides the tool palette; `coop.space trade cargo <type> <inst>:<type>:<group>` puts a plant
  (type 0) or animal (type 1) cargo of a full species key into the hold for a manual try.
* `space_terra_late` (BUG-1155, `space_free`, ~5 min): K_TERRA_REC (`coop.space terrarec`) to a guest in the
  `coop.space away 1` state, then back; for a star the host never generated (`coop.space nogen` on the host), then
  the host jumps there (`coop.space jumpto 0x<star> force`); then the guest jumps there and gets the host's kept
  record. SPORE_FIX_OFF=space.terra_rec_late fails all three. Status lines: `terra_pending= terra_pended=
  terra_pend_applied= terra_kept= terra_resent=` in `coop.space`.
* Do not run `make` while a lane's games of this tree run: once the games of lane 6 stopped answering (no log line
  after it) when the tree was rebuilt under them (2026-11-15; the cause was not looked into).
* Seams of these tests: `coop.space allies colonycities <PlanetID>` (my civilization's cities in a planet record:
  spice, size, turrets, buildings and their class ids, names), `coop.space allies citytest <PlanetID>` (a colony's
  cities as a player's after a while: two cities, spice, turrets, three real building entries of the home planet),
  `coop.space allies npcstar [<StarID>] [force]` (an NPC empire's star near the guest, or of an empire it met, becomes
  its own through the game's TransferStarOwnership; `force` also takes a home star or an empire's last star: the
  space_empire fixture's two met empires have one star each, their home). Durations on a quiet lane: space_session
  ~2.5 min, space_session_npc ~2 min, civ_owners_session ~3 min, tribe_owners_session ~2-5 min, autosave_* ~2 min.
## Tribe on the wave-C mechanisms: unit tests, the planted twin's budget (2026-11-15, feat/w51-tribe)
<a id="testing-tribe-wave-c"></a>

* `tests/tribe_tests.cpp` (`make test`, unit-cpp; D3, BUG-1161): the rules of mods/coop/tribe_logic.h (owner dealing
  with E1's claims and BUG-0671's purchases, a newcomer's even share, BUG-0620's body hold, the snapshot apply
  decisions grow up / make a mirror / the bind candidate / the knock-out) and C7's per-peer message type
  (`wire::tribe_anim::type_for`: MSG_NPC_ANIM for a peer without tribe 1.1, the kinds of 0.7.14's whitelist). The
  member kinds' golden bytes are in tests/wire_tests.cpp `test_tribe_anim`.
* Status lines for the lab and by hand (coop.status): `tribe registry:` (the host's `tribe.hm` and the guest's
  `tribe.gm` registries: entries, binds, refused, stale, reused, removed, kept bodies, sweeps), `tribe snapshot rx:`
  (chunks, bad, older, cut, incomplete, abandoned, complete), `tribe anim msg:` (the two types sent, MSG_TRIBE_ANIM
  taken).
* `mixed_version_tribe` (and `--old host --fixture tribe`) has the `[tribe anims]` checks of C7 (BUG-1160): this build
  hosting sends both types (sent_new and sent_old over 0), this build's guest takes MSG_TRIBE_ANIM, every guest
  (the old one too) counts relayed member animations (`coop.tribe anims` rx); an old host: this build's guest takes no
  MSG_TRIBE_ANIM and still plays them.
* `campaign_tribe_noclick` (BUG-1165): the planted twin's Tribe advance has the planted minutes on top of 20 (38 min
  with CAMPAIGN_PLANT_NOCLICK=18; `CAMPAIGN_OLD_NOCLICK_BUDGET=1`: the 30 min of every advance), the suite entry 50 min
  and a 70 min timeout. With 30 min it was stuck in 4 of 7 runs, v0.7.14.1 included: village 2 falls only after the
  plant, and the passes needed 25.5-26 of the 30 min.

## Old failures checked against v0.7.14.1, the NPC registry's proof (2026-11-15, feat/w51-npc)
<a id="testing-w51-npc"></a>

Four tests the B1 impact run found failing on rel/0.7.15 were run on rel/0.7.15 5206247b+ (lane 2) and on a worktree of
the tag v0.7.14.1 (lane 3) at the same time (lab 20261115-154901 in both trees): none is a regression of 0.7.15.
* editor_desync (BUG-1166): FAIL on both since F1 of 0.7.12 moved the co-op window's rows: the check wanted the
  rectangle `380 728 580 768` of the I'm ready button; it now waits for the button by name and caption
  (`ready x0 y0 x1 y1 1 'I'm ready'`) and clicks its centre.
* puppet_far_jump_caption (BUG-1167): failed every run by design (BUG-0658: with a caption holding the guest's game its
  avatar stays inside the game's collision at hop 2 of the default seed, the host's copy 4.8-5.4 m up). It now checks
  exactly that artefact (3-7.5 m at hop 2, the ground everywhere else); a lift anywhere else still fails.
* sync_mobile (BUG-1168): civ/vehicles p90 4.1-4.2 m (one vehicle) on both, at a lab load of ~35 on 12 cores: BUG-0438's
  class (the host's state ages under load).
* campaign_tribe_noclick (BUG-1169): 0.7.14 failed it 2 of 3, v0.7.14.1 passed, rel/0.7.15 ran out of its 30 min Tribe
  advance at 4/5. One cause in the driver: a raid whose hut was cut late (the host's raid click came late) was dropped
  at 300 s with the hut at 39 of 750; a raid now gets 120 s after its hut's first cut (`CAMPAIGN_OLD_RAID_CUT=1`: 300 s).

The NPC registry (C1, docs/01-architecture.md#arch-npc-registry) was proven with the stage's tests (npc_*, puppet_*,
nest_*, creature, play_creature, civ_wild_*, creature_kills, creature_death_coop, creature_social_prompts,
creature_eat) with `npc.registry` on, and `tools/refactor_dump.py compare` against rel/0.7.15 (only the switch's line
differed). `coop.npc status` shows both registries (`npc registry: npc.host: ...`, `npc.proxies: ... rebound=`).

Two tests broke with the lab's condition start-up waits of A9 (BUG-1112), which start a test about 7 s sooner after
the load (`SPORE_START_FIXED=1` brings the old sleeps back and both pass): nest_follow (BUG-1178: the guest's game that
gets the brain upgrade's DNA before ~11 s in the session plans no migration; the test lets it play 8 s first,
`NEST_FOLLOW_NO_PLAY=1` not) and creature_mating / editor_now (BUG-1182: the host's game had picked no mate within
mate_click's 30 s; now 60 s, `MATING_WAIT_S=30` the old). A test that acts on the game's own timers right after
`start()` should wait for the game's state, not count on the start-up's length.
CORRECTION (2026-11-15, fix/w51-nest): BUG-1178's "the guest's game plans no migration when the DNA comes in its first
~11 s" is disproved: with the world's species the guest got the DNA at s 6.3 and followed (lab 20261115-214800). Every
failed run had the guest on its own creature (a worlds.ini record of the lane, BUG-1176) swapped in 0.3-1.4 s after
the DNA, inside the brain upgrade's cinematic: BUG-1173 (see #testing-w51-nest).

npc_editor_hold (BUG-1174, owner decision 2): the host opens its editor (the mating click, or the stage's own
evolution request `coop.vote evolve` when its game picked no mate in 20 s); the guest's copies must stay the same
creatures under the same ids during the editor and after it, with fresh states after it. ~1.5 min.
## Civ: unit tests of the rules, and running civ_save_strip on your own lanes (2026-11-15, feat/w51-civ)
<a id="testing-civ-rules"></a>

* `tests/civ_tests.cpp` (in `make test`, unit-cpp, ASan / UBSan) checks civ_logic.h: the shared money (the guest's own
  income dropped, `can_pay` BUG-0613, `refund_amount` BUG-0807), the owners of the host's vehicles (`new_vehicle_owner`,
  `orphan_owner` BUG-0031) and the holds (`unseen_mirror`, the deferred pump, `local_play`). A mutation of each rule
  fails it (BUG-1163).
* civ_save_strip needs a second lane for Carol (`uses_free_lane`): the lab takes the first lane 2..10 outside the run
  whose games do not answer, which may be another agent's. To keep it on your own lanes, run it alone on one of them and
  skip the others' lanes: `lab.py run civ_save_strip --lane 6 --skip 2,3,4,5,9,10` (Carol then plays on lane 7; its
  games must be stopped first). Run with another test on both of your lanes it reports INCONCLUSIVE ("no second lane
  free").
* civ_role_damage measures each phase from the first hit (BUG-1172); civ_owners_reload's sync-check gate is a known
  timing failure (BUG-1175, docs/known-issues.md#issue-civ-owners-reload-sync-gate).
## The host's pause in every stage (2026-11-15, feat/w51-core2)
<a id="testing-host-pause"></a>

C3 of 0.7.15 (BUG-1142): `coop_host_pause.py --stage cell|creature|tribe|civ|space` (suite `host_pause_<stage>`, warm,
the stage's fixture, ~1 min each on a quiet lane): the host's Esc (pause menu); within 6 s (Cell 8 s) the guest's game
stands and its toast says "Alice paused the game"; after Resume Game it runs. "Stands" is the game's own state: the
guest's `busy: paused` (cGameTimeManager), in Cell the guest's own cell sent to swim 40 m (`coop.pool goto 40 0`)
moving under 0.5 m in 3 s (the Cell stage has no game-time pause). `--rivals` (Space, `host_pause_rivals`): Rivals mode
on, the guest does not wait and shows no line. `--guest-pause` (`host_pause_guest`): the guest's Esc, the host's game
runs on. FAIL twins: SPORE_FIX_OFF=cell.busy_model / npc.busy_model / civ.busy_model / space.busy_model, Tribe
tribe.busy_model,tribe.host_pause_wait (its 0.7.14 kind-21 wait still answers alone). `coop.status` "host busy:"
shows the host's classified state, what the guest heard and its wait.

## The evolution tests and the guest's own creature (2026-11-15, fix/w51-evolve)
<a id="testing-evolve-own-creature"></a>

* Whether the guest plays its own creature in the creature fixture's world depends on the lane: its profile's
  `SporeCoop/worlds.ini` record survives the cold start (BUG-1176, docs/archive/known-issues-2026.md#issue-lab-worlds-ini).
  Tests must work with both. ~ superseded (2026-11-15): the cold start removes worlds.ini since BUG-1176
  (#testing-warm-fingerprint).
* editor_strays (BUG-1170): after an evolution the host shares its world only when it needs to (BUG-0508); a guest
  with its own creature is always kept in place. `wait_settled` takes either the share and the load or "kept in
  place, nothing sent after all, its 30 s check over" (`evolve in place: ... checking 0` in the host's coop.status).
* evolve_world (BUG-1173): the guest's own creature comes 3 s after a world load; DNA that crosses a brain level
  before it plays the brain upgrade under the swap. Since A9 the start's settle is shorter than 3 s, so the test meets
  that order by itself; when the start took longer it sends the host's world once more and adds the DNA as soon as the
  guest's avatar is in it. It prints `guest plays its own creature: True, applied before the DNA was added: False`
  when the race was set up. Twin: `SPORE_LAB_FIXOFF=evolve_world=creations.swap_after_cinematic` fails "the guest's
  brain upgrade caption closed, its input is free".
* Two `lab.py run` started in the same second got the same run id and wrote into one directory (20261115-193631):
  start parallel runs a few seconds apart.

## Civ: the guest's specialty question and the world behind it (2026-11-15, fix/w51-civveh)
<a id="testing-civ-specialty-runs"></a>

* `civ_specialty_runs` (civ_npc, ~1 min, BUG-1175): the guest buys the NPC city nearest the capital that is not
  Economic (so the game asks it), the host founds the next site (`call Simulator::cCivExpansion::SpawnNextCity`, the
  hooked call that broadcasts) while the box is still up; the guest's game must show the new city (by position) and
  as many mirrors of the new nation's vehicles as the host has, the box still up; then it answers Economic (spec 2 in
  both games, `coop.pauses` on the guest `paused=0`). Key frame `question`: the box on the guest's screen. Twin:
  `SPORE_FIX_OFF=civ.specialty_runs` fails "the guest's game shows the host's new city while its question is up".
* civ_owners_reload (and every test that buys or captures a city as a guest and leaves its box up) met this as a
  sync-check MISMATCH `v: 1-2 missing on the guest` about 45 s in; it was not the test's founding: the game founds
  the next site after a purchase by itself.
  start parallel runs a few seconds apart. ~ superseded (2026-11-15): CORRECTION (feat/w51-labstate): the two runs
  were in two trees (fix/w51-evolve and rel/0.7.15), each kept its results; run ids are unique in the repository since
  BUG-1177 (#testing-warm-fingerprint).

## The warm-reset fingerprint, the fixture state of worlds.ini, run ids (2026-11-15, feat/w51-labstate)
<a id="testing-warm-fingerprint"></a>

D2 of docs/plan-0.7.15.md (audit TST-4, BUG-1179). A warm reset used to be safe only as far as twoinst's own list of
resets (warm_reset, forget_*, KNOBS, clear_faults) reached; each leak added a line. Now the games are asked:
* `coop.testreset` (mods/coop/coop_cmds.cpp) resets every session and world state the modules registered
  (`lifecycle::reset_all`, mods/coop/lifecycle.h: the resets of a session end and of a world change; mod state only,
  no hooks, no game calls) and prints the fingerprint: `testreset: reset=1 fix=1 entries=N holding=M hash=H`, then
  one `  <entry> <digest>` line per entry that still holds something. Each entry's digest is its own (`digest` of
  `LIFECYCLE_STATE_D`) or what its `held()` counts. A fresh game prints no entry line. `coop.testreset fp`: the
  fingerprint only; `coop.testreset plant <n>`: tests, a planted leftover (`test.planted_leftover`, an entry whose
  reset forgets its state).
* The profile files the tests depend on are part of it (twoinst `PROFILE_FILES`): both profiles' `SporeCoop/choices.ini`
  and `SporeCoop/worlds.ini` (their entries with a value: an empty file, empty sections and no file are the same) and
  `EditorSaves.package` (sha1).
* The cold start records it in the lane state (`fingerprint`): the files right after its clean-up (before a test's
  PRESET_CHOICES), each game in its galaxy menu (`coop.testreset` before the host's load and the guest's join). A warm
  reset takes it after both games left (and after forget_holds / settings / store) and refuses the warm reuse on any
  difference: `(no warm reuse: the state after the reset differs from the cold start: guest test.planted_leftover cold
  - now 00000007; cold start)`. A refusal is no failure (lab_selftest `warm_refused`). The cost: 0.02-0.09 s per warm
  reset (`fingerprint 0.05 s, same as the cold start` in the warm reset's line). A DLL without the command is not
  compared. `SPORE_WARM_FINGERPRINT_FIX=0`: no comparison (the twin).
* Test `warm_fingerprint` (coop_warm_fingerprint.py): a clean warm start stays warm; a planted leftover and a
  worlds.ini record each refuse it, naming the entry, and the cold start clears them.

BUG-1176: the cold start now removes `SporeCoop/worlds.ini` of both profiles with `choices.ini` (the fixture state:
no record). The guest plays the creature fixture world's species unless a test chooses its own creature
(`creations_state.choose_own`, and `restore` at the end): evolve_world does now (BUG-1173 needs the own creature);
guest_editor and puppet_jump did already; editor_strays runs with the world's species (the "shared" branch of its
wait). Before, lanes 2-6, 9 and 10 had a record from earlier tests and lane 7 none. `SPORE_WORLDS_INI_RESET_FIX=0`:
the old start (the twin). A test that leaves a record (or a choice, or a new own creation in My Creations) makes the
next start of its lane cold.

BUG-1177: a run id is unique in the repository, not only in its tree: `lab.py run` takes it as an O_EXCL file in
`<git common dir>/lab-run-ids/` before the directory (`-2`, `-3` suffixes as before). The two runs of 20261115-193631
were in two trees (fix/w51-evolve and rel/0.7.15: one shell started the second `lab.py run` from the agent's start
directory), not one; each tree kept its own results. The start line and the last line now print the full path of the
run's directory. results.json is written to a temporary file and renamed. `SPORE_LAB_RUNID_TREE_ONLY=1`: the old ids
(lab_selftest `two_trees` FAIL case).

evolve_in_place_cine (BUG-1180, `coop_evolve_in_place.py --case creature --cine`): the host adds 250 DNA while still
in its evolution editor (the guest back in its stage), so the guest's own game plays a cinematic (F4F96E43) when the
host's new species arrives; the follow of BUG-0508 must wait for it and swap in place
(docs/re/creations.md#creations-follow-cinematic). The host's own brain upgrade sends its world after its cinematic
(BUG-0019), so "no load, no world" is not checked with `--cine`. Twin `creations.swap_after_cinematic` off fails on
the wait (the swap under the cinematic), not on the picture (F4F96E43 ended by itself).
* `tribe_save_strip` (and every test that plays a third game on SPORE_FREE_LANE / SPORE_LANE_B) takes a lane outside
  the run's `--lane` list: the lab picks the first idle lane at the run's start (not 1 or 8). In a long run another
  agent may take that lane meanwhile (feat/w51-tribe 20261115-182010: Carol on lane 9, "Carol plays the host's tribe"
  failed). To keep such a test on your own lanes: `lab.py run tribe_save_strip --lane 4 --skip 2,3,6,7,9,10` (the free
  lane is then 5, 20261115-215636).
* `tribe_attack_spot` (BUG-1184): gives the host 300 food before `coop.tribe form` (tribe.form_pace, as BUG-0943);
  `ATTACK_SPOT_OLD_FOOD=1` without.

## Shared test harness: tools/tests/harness.py (2026-11-15, feat/w51-harness)
<a id="testing-harness"></a>

D4 of 0.7.15 (BUG-1185, TST-5 of docs/audit-0.7.15/tests.md). The helpers every test carried a copy of are one module
now; a new test imports them instead of copying (test_lint.py's `copy` check flags a new copy).

* **Waiting.** `wait_until(cond, timeout, step=0.5, what=None, final=False)`: cond() every `step` s until it is truthy
  (returned), else None, or with `final=True` one more call after the timeout. With `what` (the thing waited for) it
  prints `  wait <what>: 3.2 s`, or on a timeout `  wait <what>: not within 30 s (last value ...)`: timings become
  measurable. `waiter(timeout, step, final, as_bool)` makes a `wait(cond, timeout, step)` with a copy's defaults (the
  codemod's form). `poll(fn, timeout, step, until)`: the values read on the way ("it never fell below").
* **Console.** `out`, `mode` (and `mode_strip`, `mode_word`, `mode_id`: the four spellings tests used), `sp`
  (`coop.space ...`), `pool`, `num(out, key)`, `pool_num`, `field(out, pat)`, `field_dotall`, `kv(out)` (every
  `key=value` as text), `faults` (-1 without the line), `busy_line` / `busy_word` / `busy_list`, `cinematic`, `eax`,
  `frame`, `world_of`, `puppet`.
* **Positions and states.** `avatar_pos` (coop.avatar), `cell_pos` (the own cell of coop.pool), `dist`,
  `dist_or_none`; `shared_money`, `shared_food` (coop.res), `dna`; `log_size(inst)`, `log_since(inst, off)`; `pct`,
  `fnv`.
* **A wild NPC.** `npc_list(con)` parses `coop.npc list` (host and guest lines, "not updated" ones left out);
  `pick_npc(host, guest=None, wild=True, min_hp=5, min_dist, max_dist, exclude, timeout)` takes the first NPC that is
  alive, not of the host's species, not of its family, mirrored by the guest when one is given: never "the first
  listed" (BUG-0437, #testing-harness-g2). The tests that pick by hand (coop_team.py, coop_creature_air.py, the "not
  checked yet" ones there) were left as they are: their picks differ in detail (thresholds, distances), and a test's
  checks do not change in a codemod.
* **Results.** `check_line(cond, msg)` (`  ok   ` / `  FAIL `, the lab's reasons), `result_line(ok)`, and
  `inconclusive(why)`: `RESULT: INCONCLUSIVE <why>` (A15, #testing-lab-verdicts; never a pass, three in a row a
  failure). `twoinst.Checks` prints through them and has `ck.inconclusive(why)` (RESULT: FAIL instead when a check
  failed before). The tests that print `RESULT: SKIP ...` themselves keep doing so (same verdict).

**The codemod** (`tools/harness_codemod.py plan | apply | verify <rev>`, run once over tools/tests/coop_*.py on rel/0.7.15
3a7f4b25, committed by area: Creature, Tribe, Civ, Space, cross-stage, Cell): a top-level `def` byte for byte one of its
COPIES table became `from harness import <name> [as <old name>]`; a `def wait` that is exactly the wait template (the
same loop, sleep and end; names and defaults free) became `wait = waiter(...)` with its defaults, in place. Odd
variants stay (a try around the call, a `while True` loop, a different regex). A def is left when its name is bound
twice, is `global`, or a caller (also in a test that imports it) passes a keyword the harness function lacks. Stdlib
imports only the copies used went with them. 214 files, 314 copies, 1539 lines fewer; 89 of the 94 `def wait`.

Proofs: `verify` compares each file's syntax tree with its text at the base (the old tree minus the replaced copies and
their imports plus the harness lines, nothing else) and its FAIL / RESULT / INCONCLUSIVE / SKIP texts;
harness_selftest.py (make test) runs every COPIES text and its harness function on the same fake console answers (the
same result and the same commands asked), and every wait form against its waiter on a fake clock (the same value,
cond calls and sleeps); pyflakes over the changed files finds no new name problem; each changed module imports.

tools/tests/run_all.sh (a 2026-10-23 copy of the suite list, unused since the lab) is gone; the lab is the only runner.
## nest_evolve, nest_follow after an early brain DNA, the campaign's late hut cut (2026-11-15, fix/w51-nest)
<a id="testing-w51-nest"></a>

* nest_evolve (BUG-1181) failed on v0.7.14.1 and rel/0.7.15 on lanes whose guest played its own creature (worlds.ini,
  BUG-1176): `coop.nest evolve` lists every herd, also the herds of our own (game::create_herd: no nest, no archetype),
  and the test compared the host's herd of the guest's puppet (the host's copy of the guest's creation, a key made in
  the run) with the guest's herd of the host's puppet (the world's species) at the same rounded place. It compares
  the game's herds only now and also asserts that the live creatures of the game's nests of other species are of the
  same species on both games (`coop.nest evolve` prints `nest= arch= mkey=`). `--own` (nest_evolve_own): the guest
  chooses its own creature first. `NEST_EVOLVE_OUR_HERDS=1`: every herd compared (the twin, FAILS with --own).
* nest_follow (BUG-1178, BUG-1173): `--own-at-join --early` (nest_follow_early): the guest plays its own creature in the
  world, joins it again (a warm reset: its record holds) and gets the brain upgrade's DNA 0.3 s after it is in; its own
  creature comes 3 s after its avatar, so the DNA comes first. `SPORE_LAB_FIXOFF=nest_follow_early=creations.swap_after_cinematic`
  FAILS (the swap inside CRG_BrainUpgrade1: level stays 0, input locked, no claim). `--swap-after-dna`
  (nest_follow_swap): the guest chooses its own creature right after the DNA; the cinematic already plays 0.1-0.2 s
  after the host's `coop.dna add`, so the swap waits (the moment before the cinematic is not reachable from the
  console). The test prints the guest's nest state (`nest_state`: brain level, the point NestHerdFor ranks by, the
  avatar's herd and NestHerdFor(1); docs/re/creature.md#creature-nest-early-dna). ~4-6 min each.
* campaign_tribe_latecut (BUG-1169): `CAMPAIGN_PLANT_LATE_CUT=270`: the first raid with the host's click takes no blow
  before 270 s of its raid (each one undone), its hut's first cut comes at 270 s and no blow lands for 45 s more (as
  in lab 20261115-154901: cut, dropped 28 s later at 39); that raid must fell its hut, a drop is a `driver` finding. `CAMPAIGN_OLD_RAID_CUT=1`: dropped at 300 s (FAILS). ~30-45 min, four games on one lane.
## Cell tests on rel/0.7.15: the hatch lock in the start, the mate's side, the status line (2026-11-15, fix/w51-cell)
<a id="testing-cell-rel0715"></a>

BUG-1186. cell_swallow_gone, cell_unknown_model, cell_editor_timed and cell_sap failed on rel/0.7.15; each one run on
v0.7.14.1 (a detached worktree of the tag, `make`) beside rel/0.7.15 on lanes 6 / 7 at the same time (labs
20261115-231325 and 20261115-231325-v07141, the tag's run copied to fix/w51-cell's out/lab):
* **cell_swallow_gone** (0.7.15 regression, A9 BUG-1112): v0.7.14.1 OK, rel FAIL (2 of 3). The start's settle
  ended 0.3 s after the guest was in Cell; the guest's own cell hatches for ~5 s with the game's input lock on
  (docs/re/cell.md#cell-mate-cull) and the test's first bite and swallow ran inside it (`swallows_marked=2`). The
  old fixed 4 s had covered it (`SPORE_START_FIXED=1`: OK, lab 20261115-232022). Now `startwait.settle` also waits
  until no game's input lock stands (`coop.uistate` input_lock=0), within the same bound (4 s cold, 3 s warm): no
  start is slower than before 0.7.15. Twin `SPORE_START_LOCKWAIT=0`: FAIL 20261115-232137; with the wait: OK
  20261115-232233 x2. Unit: labstart_selftest (a lock of 2 s waited for, a lock over the bound ends at the bound,
  the twin).
* **cell_unknown_model** (old, since 0.7.12): the test read `created=` with a pattern `food=N mirrors=N created=N`
  that the line `cell(guest): food=0 ko_deaths=0 mirrors=...` (BUG-0768 added ko_deaths) never matches: -1 -> -1,
  FAIL on v0.7.14.1 too (lab 20261115-231325-v07141). The test reads the counter by name on that line
  and checks first that the status shows its counters. OK 20261115-231325 (fix/w51-cell).
* **cell_editor_timed** (old, also on v0.7.14.1): the guest jumped `tp 25 0` after calling its mate; a mate that had
  come on the host's other side was then ~40 m away, outside the guest's active tiles, and the game's cell cull
  removed it within 0.5 s (`coop.pool mate`: `gone_by=0x00E7C3E6`): nothing to touch after the knockout. Whether it
  failed was the side the mate came from (labs 20261115-232616: 2 FAIL with the mate on -x, 1 OK on +x). The test
  now jumps 25 m from the host on the mate's side (`from_host=` of `coop.pool mate`), the mate stays ~10 m away
  (OK 20261115-233205 x3, the mate on -x in #2). `CELL_EDITOR_TIMED_FIXED_TP=1`: the old jump.
* **cell_sap** (old, since 0.7.13; also on v0.7.14.1, not load: the code of 2026-11-02, 470627e5, passed at the same
  load 26-30, lab 20261115-232114-470627e5, copied to fix/w51-cell): step 1 asked for 1130 host cells while all four players were still
  together. Since BUG-0792 (`cell.spawn_slots`, 0.7.13) every guest stands in its own slot next to the host, the
  host's game populates one area and holds 830-1080 cells after the level change, falling ~25 per 4 s (its own cull
  0xE7C3E6 and NPC swallows 0xE7DA2E, nothing refills a tile; `coop.pool orphans` DestroyCell callers). The ~1300 of
  before came from the two extra guests that had landed ~180 m away, in areas of their own: with
  `SPORE_FIX_OFF=cell.spawn_slots` on rel/0.7.15 the test passes (lab 20261115-235845; the probe shows Carol and Dave at
  (182, -67) and (168, -48)). A git bisect of 470627e5..v0.7.14.1 on that count was no use (it ended on a docs-only
  commit: the count before BUG-0792 depends on where the extras land, 1105-1402). The test now sends the guests to
  their own areas first (step 2 did that anyway) and then waits for over 1100 cells, the same count and the same
  column (sweep_peak 1176 / 1311): OK 20261116-000455 x2; the old order FAIL 20261115-231325 (591 cells).
* cell_kill_once (once in the ticket, at load 20-38): OK 3 of 3 with the settle fix (20261115-234347) and 3 of 3 with
  `SPORE_START_LOCKWAIT=0` (20261115-234748), load 5-15: not reproduced, not caused by the start.

## tribe_zero_fields: a mirror that is full in its own game (2026-11-16, fix/w51-tribefields)
<a id="testing-tribe-full-clock"></a>

* `tribe_zero_fields` (BUG-1187) has a step 5: `coop.tribe spawn 1` on the host makes a member the guest's game has
  no member for, so its mirror is spawned and full there (`coop.tribe hunger <id>` on the guest prints
  `full=1/<elapsed ms>/120000`: its full clock runs, docs/re/tribe.md#tribe-full-clock); the host's member starves
  (`coop.tribe hunger <id> 0 end`: `end` ends the host member's own full clock first, else the value is 100 again in the
  next frame) and the guest's mirror must read hunger 0 within 5 s and keep it. Twin: SPORE_FIX_OFF=tribe.mirror_hunger_full
  (the mirror stays at 100). A run where the new mirror was not full prints `RESULT: INCONCLUSIVE`.
* Step 4 (the member chosen at the start) checked BUG-1043 only while that member's mirror was bound to a member of
  the guest's loaded world: since the faster lab start-up (d1fe9727, A9) the guest joins ~2 s after the host is in
  Tribe, the host's members walk more than 6 m during the guest's load, the mirror is spawned and full, and step 4
  failed for the full clock (BUG-1187), not for the zero value (`SPORE_START_FIXED=1`: bound again). Both hunger steps
  now also check that the mirror keeps the value for 1 s: the fields engine re-applies every 0.25 s, so without the fix
  a poll could catch the value for the one frame before the game's update put 100 back.
* `coop.tribe hunger <id>` (no value) only reads; `hunger <id> <v> [end]` sets through the game's setter.

## tribe_duet and the host's creature attack (2026-11-16, fix/w51-duet)
<a id="testing-tribe-duet-attack"></a>

* `tribe_duet` (BUG-1188) failed 1 to 2 of 6 on rel/0.7.15 (one player's member performed, the other stayed idle with
  its CitizenAction 26): the host's Drama Manager starts its creature attack ~30.7 s after the session start since the
  lab start-up of A9 (BUG-1112; ~57 s before, and with SPORE_START_FIXED=1), its attacked village is the test's NPC
  village (docs/re/tribe.md#tribe-duet-attack), and the attack now falls into the performance. The test holds that
  event in the host's game: `coop.drama hold <hex kind mask>` (tests; any role; `80` = kind 7; reset when the world
  changes; `coop.drama` prints `test hold=80 held: creature_attack=<n>`). Twin: `SPORE_DUET_DRAMA=1` (no hold, and
  `coop.drama start 7` right before the players' orders).
* The test also checks what the guest sees: both performers' mirrors play the animation the host's performance tree
  started (`coop.tribe anims` on both games: host `cur`/`bhv` equal, the guest's `cur` the same id), at least once each.
* A test that makes an NPC tribe in Tribe and needs its members calm for a minute should hold kind 7 the same way.
* Under SPORE_START_FIXED=1 on rel/0.7.15 the test stops earlier (4 of 4, lab 20261116-023030): the guest's first
  member is its chief (#1, holding item 11), which never takes the instrument. Only that twin start shows it.

## Final-check triage 0.7.15, group Creature / NPC / Cell (2026-11-16, fix/w51-t5)
<a id="testing-final-0715-t5"></a>

* Since BUG-0989 (0.7.14) a guest that joins in Creature is put 5 m beside the host's creature (always the same spot on
  the creature fixture: (-171.6 -466.5 -88.9), outside the host's view). Tests calibrated with both creatures on one
  spot changed with it: `avatar_stale_target` could not click the puppet any more (BUG-1201), the tag tests stood
  8.4-8.7 m apart instead of ~5 m after the host's walk (BUG-1200). Both now put the guest's creature back on the host's
  spot right after the start (`coop.npc gopos`); `SPORE_STALE_AS_JOINED=1` / `SPORE_TAG_AS_JOINED=1` keep the join's
  place. A new test that needs the partner in view should place it, not rely on the join's spot.
* `coop_tag_camera.py`: an off-screen partner's arrow label reaches ~190 px in from the screen edge (find.cpp kMargin
  46, kSize 28, then the text), more than the 130 px the measure leaves out; such a label was read as a tag over empty
  ground. A label with the arrow's head (the tag colour within 90 px of the edge, 60 rows around it) counts as no tag
  (BUG-1200).
* The monitor (`same_clock`, BUG-1194): two sessions of one stage and world in one test (leave and join again, host
  again) have trace lines at the same session time; a partner line is now matched only with the subject's own lines of
  the same session start (wall clock minus session time). `SPORE_MONITOR='{"same_clock": 0}'`: the matching before.
* `cell_mirror_nan` (BUG-1207): a mirror outside the camera's active box has no soft body (parts=0, the LOD,
  docs/re/cell.md); the test then compares its centre, not the particle mean (0 0).
* `herd_help_stale` / `avatar_stale_target` (BUG-1197): the sync-check's `p: 1 extra on the guest (p1)` while the test's
  own `coop.puppet respawn` keeps the partner's puppet away is allowed (two checks 3 s apart inside the 7 s window).
* `proxy_ghost` (BUG-1195): BUG-0842's identity check (every frame, before BUG-0931's list check, 0.7.13) finds the
  ghost proxy first; the test accepts either log line, and its twin is both switches off
  (`SPORE_FIX_OFF=npc.proxy_identity,npc.proxy_listed_now`): either one alone still catches it.
## Final-check triage of 0.7.15: update tests, twins, start-up race (2026-11-16, fix/w51-t1)
<a id="testing-w51-t1-triage"></a>

* **A lane's coop.ini keeps a test's `[update]`** (BUG-1190): coop.ini is copied on the first deploy only, so what a test
  writes into it stays for every later test of that lane. update_check.py (`update`, `update_api403`, `update_flaky`,
  on the lab's free lane) appended `[update] url=http://127.0.0.1:<47999+lane>/...` and never removed it; update_leak
  and reload_update then appended their own section after it and the game read the first one (a dead port: "the local
  server offers 99.0.0" / "the new image logs only its own check"). Set an ini section with
  `lane.ini_section(path, section, {key: value})` (every block of that section replaced, encoding and line ends kept;
  it returns the old bytes to write back; `entries=None` removes it), never by appending. update_check.py removes its
  section when it ends. In November 2026 lanes 2-5 still held such sections from older runs: harmless for the fixed
  tests, but every game on those lanes checks a dead local url at its start until the section is removed.
* **Twins that must FAIL are not in full** (BUG-1193): a suite entry that exists to FAIL (the old behaviour of a fix)
  gets the `twin` tag (`lab.py run twin`, or by name); `full` needs every test to PASS. chat_held_send_oldcheck is one.
  `campaign_segment` has the `segment` tag (only by name with `--segment <run>`, BUG-1192); without a segment it prints
  `FAIL no segment given`, and `lab.py run impact` leaves it out unless `--segment` is given.
* **The sync-check asked right after a share is not compared** (BUG-1191): the host leaves a guest out for 20 s after
  it asked for a world share with it (BUG-0754, `diag.share_quiet`), and the next check comes 30 s later. A test that
  wants the OK of `coop.diag sync now` soon after a start asks again until it comes (coop_diag.py: every 5 s, 45 s).
* **report_shot's reference frame** (BUG-1206): a frame whose brightness held (two shots 1 s apart within 8), not the
  first frame over 30 (the world still fading in).
* **The second launch of a start waits for the first game's SporeKit** (BUG-1209): twoinst's `game_process_up` waits
  until the guest's console answers `ping` (at most the old 2 s) before the host is launched; the game process alone
  exists before the game runs, and both games then booted in the same millisecond on a loaded machine and the guest's
  console reset (once in 836 starts). Twin: `SPORE_GAME_UP_PROCESS=1`.
* **update_check.py's next-version build** passes `-DCOOP_VERSION=...` in CXX: every file that defines COOP_VERSION
  must guard it with `#ifndef COOP_VERSION` (session_glue.cpp did not after B2: a redefinition under `-Werror`,
  BUG-1189).
## Final-check triage of 0.7.15: Tribe and Civ group (2026-11-16, fix/w51-t4)
<a id="testing-final-triage-tribe-civ-0715"></a>

The final check 20261116-025154 (rel/0.7.15 11114769) failed nine Tribe / Civ tests; each was rerun on lanes 4 / 5 of
the same commit (fix/w51-t4) and, when it failed again, on v0.7.14.1 (a detached worktree of the tag with its own
build and the 0.7.15 `tools/`, so the same tests and lab drive the old mod).
* **Flakes** (PASS twice on the same commit, a mixed history, no code change; numbers in the tests' tickets):
  tribe_hold_only (BUG-0962), tribe_epic_damage (BUG-0515), tribe_walk_fps30 (BUG-0394), body_trail_tribe_player
  (BUG-0410).
* **Test fixes**: tribe_name_tags (BUG-1202: the chief label is checked at the chief the game names; a chief off the
  screen gets the cameras; `TAGS_CHIEF_AWAY=<m>` replays the final check's scene), tribe_caption_race (BUG-1205:
  INCONCLUSIVE when the host's game itself played no conquest caption).
* **Old failures**: civ_citizens (BUG-1221: fails only in warm runs, the reload of the world; v0.7.14.1 the same line,
  `40 of 152 without a partner`), campaign_tc2 (BUG-1216: Civ NPC proxies `n apart`, also on v0.7.14.1), campaign_tribe_noclick
  (BUG-0402's running-herd kind: one animal at 8.5 m/s 12.3 m off on one guest for one check pair; the same gate on
  rel/0.7.14 20261114-005006).
* **A campaign that failed only on a lab gate has no segment.json** (its own `RESULT: OK` prints no CAMPAIGN-SEGMENT):
  write one by hand for `lab.py run campaign_segment --segment <file>`: `{"stage": "civ", "to": "civ", "save":
  "<run>/segments/civ.tgz", "planet": "...", "seed": N, "minutes": 8}` (the seed and minutes from the run's log line
  `campaign: 4 players, ... seed N`, the save from its `segment save of <stage>` line, out/lane<N>/campaign/<id>/).
* **An old build with today's tests**: `git worktree add --detach ../SporeCoop-wt/<name> v0.7.14.1`, `make -j8`, then
  `git checkout rel/0.7.15 -- tools/` in that worktree; `coop.save` / `coop.load` (the segment's commands) exist in
  0.7.14.1. Lab runs there are tagged with the worktree's branch (detached).
## Creature tests after the worlds.ini reset (2026-11-16, fix/w51-t2)
<a id="testing-creature-after-worlds-reset"></a>

Final check 20261116-025154 (0.7.15); the group around the guest's own creature, editors and stage changes:
* Since BUG-1176 the cold start leaves the guest without a worlds.ini record: it plays the fixture world's species
  (the host's) unless the test chooses its own creation. A test that needs the own creature calls
  `creations_state.save` / `choose_own` at the start and `restore` at the end (world_reload, lend_ledger,
  editor_after_swap; BUG-1198); a test that needs the world's species checks it instead of stepping with
  `coop.creations prev` (that records the stepped-on creation for the world: editor_after_load).
* `coop.vote editor` builds the game's evolution request (BUG-0720): its editor has no red cross, leave it with the
  green check (BUG-1199). Only the own editor (`open_own_editor`, BUG-0756) has the cross. A guest playing its own
  creation gets that own editor from its mating call too since BUG-1222 (`coop.vote evolve` on the guest, the
  creature stage's own request); editor_after_swap leaves it with the red cross (twin
  `SPORE_FIX_OFF=creature.own_mating_editor`: the evolution editor, whose check the part-list error blocks).
* evolve_in_place_own: the in-place evolution with a guest that has creations of its own and plays the world's
  species (the other evolve_in_place cases run without creations); coverage, no twin (BUG-1196, not a bug). The guest
  fixture creations-guest has no cells of its own: no Cell variant.
* After the host's first creature editor (Cell -> Creature) the species key stays, so the host's 30 s check of
  BUG-0508 sends the world after all, and that share waits for the host's evolution caption. leave_avatar_cell
  confirms the captions like a player and then checks the leaving window of that share (or "kept in place, nothing
  sent"); parts_transition waits for that world (`after 30 s: sending the world` ... `transfer to N acknowledged` in
  the host's log) before its editor vote: a vote into the guest's load lost the guest's own editor (BUG-1215).
* find_partners: a test place in deep water starts the guest game's sea monster (drama kind 6), whose cinematic pauses
  that game for good; the test holds it (`coop.drama hold 40` on the guest, BUG-1204).
## Space tests and the host's autosave; the sculpting spot (2026-11-16, fix/w51-t3)
<a id="testing-space-autosave"></a>

From the 0.7.15 final check triage of the Space group (BUG-1203, BUG-1210, BUG-1211):
* The host's autosave (E2) saves a few seconds after a milestone, and in Space only off a planet: a colony founded
  while the host stands on a planet is saved the moment the host leaves it (zooms out to the galaxy, jumps). A test
  that sends real input right then (an Esc, a galaxy click) can land in the save (a 0.7-0.8 s hitch, the "game saved"
  box the mod confirms about 2 s after the write). `harness.autosave_settled(host)` waits until no milestone waits and
  every posted save is written, then 3 s; coop_space_map.py calls it before its pause-menu step. It checks nothing.
* `coop.space map status` ends with `planet_gaps=N`: reads of the own colonies that kept a star's colonies over its
  empty planet list right after a save ([space-save-planet-gap](re/space.md#space-save-planet-gap)).
* coop_space_sculpt_tool.py puts both ships over the planet point (-5, -176, 557) (`coop.space over`) before the hits:
  where a landing puts a ship depends on when it lands, and since the faster start (A9) the first hit fell on a plateau
  already at the height the first sculpting tool raises the ground to, so the hits changed it by 0.0-0.5 m.
* space_planet_citizens: citizens stand in groups 0.5-2 m apart; the test now counts with a maximum matching (each host
  citizen its own guest citizen within 3 m, at its size first), the greedy pairing took a neighbour's partner (misses at
  0.5-2 m, swapped sizes). A host citizen stacked on another with no guest citizen for it stayed unbound (`coop.wobj`
  binds=18 own=1): `space.citizen_relocate` binds it to the guest's nearest free citizen. Each miss is printed.
* space_npc_model and creature_ufo_nomodel start the host with an empty GraphicsCache (the lane's two
  GraphicsCache*.package files go aside and come back, `gfx_aside` / `gfx_back`): a lane whose cache baked the NPC
  ships' models never had the case and the tests were INCONCLUSIVE there ([space-gfx-cache-models](re/space.md#space-gfx-cache-models)).

## Visual fixes of the 0.7.15 key frame review (2026-11-16, fix/w51-visual)
<a id="testing-visual-0715"></a>

* `host_save_tribe` (BUG-1217, `coop_host_pause.py --stage tribe --host-save`): no pause at all, the host's own saves
  (`coop.autosave milestone`, then the share's save of the guest's leave and join in its copy of the world). The guest
  is sampled ~10 times a second: its game time never stands (busy without "paused"), coop.status `host busy: ... waits=`
  stays, no "game stands" / "goes on" card. The rejoin's watch ends when the guest gets the host's world (`receiving
  world`, the load stands its time on its own). SPORE_FIX_OFF=core.host_busy_save fails (both cards after each save).
* `status_edge` (BUG-1219): Creature, both games: `coop.status` "status block (x1 y1 x2 y2) drawn to x <right> of
  <screen width>": the widest drawn line ends inside the screen; a key frame. SPORE_FIX_OFF=core.status_wrap fails.
* `menu_movie` (BUG-1218, cold): right after the cold start (the host loads ~4 s after its menu) both games are sampled
  twice a second for 20 s: the start-up video ([[0x015FCC68] + 0x34], MovieIsPlaying) must not play in the stage for
  more than 2 s; INCONCLUSIVE when no game had it in the stage. SPORE_FIX_OFF=world.menu_movie fails.
* `tools/tests/keyviews.py`: a key frame must show what its note names. `look_at(con, pos, dist, height)` /
  `look_both(...)` put a game's camera there (`coop.view set`), `view_off()` gives the game's own back (always, in a
  `finally`), `nearest_row()` picks a census row near the camera, `burst(tag, note, n, gap, extra_fn)` takes n frames
  `gap` s apart with a state line each (a pose that differs in one frame and matches in the next is the relay's lag).
  Used by space_eco / space_eco_live (the same camera 30 m from and 18 m above the host's herd of a placed species), space_session
  (both games landed on the restored colony; --npc: the game's own view, the colony is at another star),
  tribe_outfit (`outfit_close`: a same-view frame 10 m from the chief), tribe_held_item / tribe_mirror_stale (three
  chief frames 1.5 s apart with `coop.tribe anims` of both games).
* Pitfalls seen: Space key frames on a planet wait for the planet's story caption ("Something is showing up on the
  ship's radar", the games are `cinematic,paused`) and a badge's reward box holds the clicks: `no_movie()` first. A
  guest's `coop.space eco place` (the test seam) adds a species to the record and often spawns no animal of it in its
  own game at once (its eco line showed `#0` in 2 of 3 runs); the host gets a herd from the mod (space_eco.cpp
  spawn_herd). The plant the guest placed stands by the guest's ship in its game only: the host has the species, not
  that plant at that spot (same-view frame 20261116-101029 space_eco: a big tree on the guest, open ground on the host).

## Badge reward boxes in space_session, ecosystem spots, partners on the edge (2026-11-17, fix/w51-space3)
<a id="testing-space-session-rewards"></a>

* A badge's "Reward" box stops the game's badge Update: a counter that meets two badges of a chain (`badges event 2
  60`: Explorer 1 and Explorer 2) gives the second only after the first box is closed. A test that leaves the box up
  leaves a badge pending, and the next load (or E1's restore) gives it with a box (BUG-1223). space_session closes
  every box like a player (`close_rewards`: the green check at 932 844 until none came for 8 s) and checks after the
  restore (`restored=1` in `coop.space badges`) that no box comes and no badge is earned anew; `SESSION_REWARDS_OPEN=1`
  leaves them open. `no_movie` does not close a Reward box (it only acts while a cinematic runs).
* `uifind.shown(con, 'Reward')` can miss a box for some seconds after it appears (four reads of None while the box was
  on the screenshot, lane 6): poll it for a while (space_session's `reward_seen`), never read it once.
* space_session's `land_colony` prints the targets and the place when it cannot pick the colony (BUG-1225).
* space_eco (BUG-1224): `coop.space eco cell <x> <y> <z>` prints the terrain grid cell of a point (its plant species
  per size class; the flora there is drawn from them). The tests compare the cell at each spot the guest planted on
  both games and take a key frame of both cameras over that spot (`*_spot`). `coop.space eco place animal ...` also
  makes the cargo drop's own creature at the point (PlanetEco_DropAnimal), as a real drop; `noherd` after the PlanetID:
  none. `coop.census creatures` gives a far creature's position as 0 0 0 (seen on the host 400 m from its ship): a
  position check needs the creature near the game's ship.
* find_partners (BUG-1226): `coop.find` says `drawn=1` for an arrow the label layout then hides; whether the player
  sees it is `coop.find boxes` (`hidden=0`). The test's `shows()` reads both.

## Civ citizens after a load: civ_citizens_reload (2026-11-17, fix/w51-citizens)
<a id="testing-civ-citizens-reload"></a>

BUG-1221. The lab starts a run with `SPORE_FIX_OFF` cold, so a fix that acts at a load cannot be shown off in a warm
run. `coop_civ_citizens.py --reload --reloads N` loads the fixture again in the running games itself (twoinst.warm_reset:
leave, load into a fresh slot, join), N times, the rounds after each; with SPORE_FIX_OFF the switch is off before the
loads. `--plant N` makes the state a bad load leaves on every load: the guest lets its N citizens nearest the centre
loose 60 m out (`coop.wobj loose citizen N 60`). Suite entry `civ_citizens_reload` = `--reload --reloads 2 --plant 4`
(about 4 min): FAIL with `SPORE_FIX_OFF=civ.citizen_rebind` (19 % without a partner, a load at 32 %), PASS with it.
A natural bad load (no plant) came 1 in about 4 loads (20261117-121708: 3 runs of 2 loads, one with 2 and 1 unbound).
* Each round prints its misses: `unbound host citizens [..]: the nearest free guest citizen N m` (the guest's binds),
  `unpaired host X: its copy Y d m away` and `size pair host X / guest Y: the guest's is bound to host Z d m away, size
  s` (a crossing of walking copies, BUG-1227), and `standing unambiguous pairs N, of another size M`.
* A check per load (`after every load: ...`) besides the total: one bad load among good ones is still a player's bad
  load.
* civ_citizens' size check (BUG-1221, BUG-1227): a size pair is a host and a guest citizen that are each the other's
  nearest (the check had taken a guest citizen 0.3 m from another host citizen as the pair of one 2.5 m away), and
  with fewer than 20 such pairs after the rounds up to 8 more rounds run (a walking crowd gave 7 in 8 rounds, and one
  crossing of two walking copies was then 8-14 %); the limits stay 10 %.
## Civ wild creatures' copies: civ_proxy_air (2026-11-17, fix/w51-civsync)
<a id="testing-civ-proxy-air"></a>

* `civ_proxy_air` (BUG-1216, civ_npc, ~4 min): samples every copy on the guest and its creature on the host every
  0.2 s (`coop.npc list`, the heights over each game's own terrain) from the join on, while both cameras pan to the far
  side of the planet and back twice (the Civ game pools herds behind the cameras and puts herds out where they look:
  120-160 copies made). FAIL when a copy is over 3 m above the guest's ground in two samples in a row while its
  creature is on the host's ground; INCONCLUSIVE with under 10 copies made. Twin `SPORE_FIX_OFF=npc.civ_jump`
  (FAIL 20261117-125242, PASS 20261117-125257).
* The guest logs `npc: proxy N (species ...) drawn X m over this game's ground, the host's Y m over its own: ...
  (BUG-1216)` (once per copy per 10 s) with how it was driven, its place before and after the frame's driving and its
  target: count them in any Civ run (`grep -c BUG-1216 *.guest.game.log`); 0 with npc.civ_jump, 27-132 a run without.
* A repro attempt that does not fail: a copy the host's game moved in one piece (`coop.civ creatureshift`,
  `coop.npctrack shove`) or a walking copy put 8 m up on the guest is grounded by the Civ game itself within 50 ms
  (docs/re/civ.md#civ-npc-ground).
* The campaign's Civ segment (`lab.py run campaign_segment --segment <segment.json> --lane 5 --lane 9 --skip
  2,3,4,6,7,10`: 4 games on 2 lanes, ~10 min) showed the herd 80-205 m off on one guest in 1 of 1 runs without
  npc.civ_jump (20261117-122701).
* `civ_wild_moved` (BUG-1216, civ_npc, ~2 min): the host opens its pause menu, its game sets the herd 60 m aside
  (`coop.civ creatureshift`, the pool's move during a stand); for 6 s no copy of the herd may stand more than 8 m from
  the host's creatures on the guest (the host retires them), then after the pause the guest shows every wild creature
  where the host has it. Twin `SPORE_FIX_OFF=npc.frozen_moved` (FAIL 20261117-131957, PASS 20261117-132012).

## Civ citizens at the same moment: civ_citizen_trail, identity size pairs (2026-11-17, fix/w51-trail)
<a id="testing-civ-citizen-trail"></a>

BUG-1227.
* `coop.bodyrec start kinds z` (tests): the Civ city citizens too, keyed `z<host id>` on both games (the host its
  citizens sent to a guest, a guest its bound copies), `y<id>` with `kinds ...y`: a guest's MoveTo goals. Only when a
  test names `z`: the detector's `bodyrec on` rows are unchanged. body_trail.analyse(kinds='z') then compares every
  copy with its own host citizen at the same moment.
* `coop_civ_citizen_trail.py` (suite `civ_citizen_trail`, civ_npc, about 2 min): 60 s of rows after 25 s; prints city
  citizens, NPC proxies and Civ vehicles of the same session side by side; checks the citizens' p90 (2.5 m), the share
  of moving samples where a copy stands over 2 m off with another copy nearer (10 %). FAIL with
  `SPORE_FIX_OFF=civ.citizen_lead` (p90 7.2-7.9 m, crossed 44-56 %), PASS with it (p90 1.4-1.8 m, crossed 2-4 %).
  Each game's (moving, animation) counts from rows a<id> (`kinds ...a`: a citizen's current animation as
  (low 16 bits, high 16 bits, 1)) and how often the copies of running host citizens play the run 0x02481DB0 (printed);
  BUG-1229 (fix/w51-citanim) judges them: the guest's moving copies (over 2 m/s, their own speed) play the host's run in
  at least 90 % of their samples and at most 8 points under the host's share, and its standing copies are in the run at
  most 10 points more often than the host's (a copy kept its bound animation: slid or ran in place). FAIL with
  `SPORE_FIX_OFF=civ.citizen_run` (every one of 10 recordings fails one of the two: moving 17-94 %, standing 18-59 %),
  PASS with it (97-98 % / 13-14 %, host 98-100 % / 7-10 %);
  two key frames (kind sameview: `coop.view set` on both games at a running host citizen) for the review by eye.
  `coop.wobj list` now ends its rows with `gait= anim=` (a creature kind's game::gait_state gait word and animation).
* civ_citizens' size check pairs by identity: each host citizen against the guest citizen bound to it (`coop.wobj list
  citizen`, its copy) within 15 m, no longer the nearest pairs, which crossed where two walking copies passed each
  other (BUG-1227). The limits (12 % size difference, at most 10 % of the pairs) are unchanged; about one pair per host
  citizen a round, so the extra rounds for 20 pairs no longer come.
## NPC copies on steep ground: civ_npc_slope (2026-11-17, fix/w51-slope)
<a id="testing-npc-slope"></a>

* `civ_npc_slope` (BUG-1228, civ_npc, ~2.5 min): up to 3 spots of bare terrain of 55-68 degrees (`coop.ground steep`
  around a known slippery spot of the fixture's planet, `ANCHOR`; `coop.ground`'s surface on the terrain); on each the host's game holds a creature the guest shows
  (`coop.npctrack put`), 3 s later 1.5 m further up the slope; 3 s later 12 s of samples of its copy on the guest
  (`coop.npc list` every 0.2 s). FAIL when on a spot the copy is teleported more than twice or moves 3 m or more;
  INCONCLUSIVE without steep ground, without a measured spot, or when the guest's game slid no standing copy
  (`slope_slides=` of `coop.npc status`). `SLOPE_TRACK=1`: the copy's frames too (`coop.npctrack`). Twin
  `SPORE_FIX_OFF=npc.slope_hold` (FAIL 20261117-150616, PASS 20261117-150636, 20261117-150855).
  docs/re/civ.md#civ-npc-slope.
* Test commands (host or guest): `coop.ground steep <x> <y> <z> <r> [base m] [n]` (the steepest ground within r m: a
  grid of 2 m, r / 60 m from r = 120 m on; the rise over `base` m to each side; `steep D deg at (x y z)` lines, the
  steepest first); `coop.npctrack put <id> x y z [secs]` (host: its NPC onto its ground there, held there every frame
  for secs, `0` ends a hold); `coop.npctrack start <r> x y z` (the per-frame track around a point: Civ has no avatar).
* Pitfalls: the host's AI walks a held creature (5.5 m/s readings) and slides it only at times, so the host's speed
  does not tell a slippery spot; the slide needs the copy below its target (the step up the slope), a copy put on its
  target mostly rests; a host creature put on 70 degrees left the game's list within seconds (the test takes another).
  Creature / Tribe variants were tried and dropped (docs/re/civ.md#civ-npc-slope): a held animal next to the avatars
  attacked them and was held thrown 10-13 m up on both games, one 30 m from them left the list; no such ground within
  100 m of the tribe fixture's village (animals held farther left the list).

## Standing city citizens: civ_citizen_trail's hold check (2026-11-17, fix/w51-overrun)
<a id="testing-civ-citizen-hold"></a>

BUG-1230. civ_citizen_trail also judges the samples where the host's citizen stands (under 0.5 m/s, body_trail.MOVING):
its own copy on the guest (by identity, at the guest's distance from the centre) within 1.5 m in 90 % of them, and at
least 1000 such samples (a recording has 38-51 thousand). Printed with p50, the share over 3 m and the maximum. FAIL with
`SPORE_FIX_OFF=civ.citizen_hold` (p90 3.41 / 4.50 m, over 3 m 11-14 %, max 11 m: labs 20261117-152003, -153909; the
recordings of fix/w51-trail p90 2.3-6.4 m), PASS with it (p90 0.54-0.55 m, max 2.4-2.8 m). The same FAIL runs also
fail BUG-1229's `a standing copy is not in the run` (32 % against the host's 10 %): the copies that ran off played the
run; rel/0.7.15 without the hold failed it in 2 of 2 runs (21 % / 20 %, lane 6, 20261117-152008, -152224 with an
early variant of the fix).

## Second final check of 0.7.15: triage (2026-11-18, rel/0.7.15)
<a id="testing-final-check-0715-b"></a>

Run 20261117-154911 (rel/0.7.15 34b52d3c, 841 tests, 4 lanes, 344 min): 819 PASS, 20 FAIL, 1 INCONCLUSIVE. All 21
ran again on rel on 8 lanes (20261117-213354): 14 PASS. The other 7:

* `diag`: the fault in the frame sometimes ends in neither a hang nor a crash report: the game's handler catches it and
  SporeKit lets the frames go on (BUG-0667). The test now takes that third outcome too (BUG-1232). civ, diag and
  npc_frozen_thaw passed at 11114769 and failed at 34b52d3c; bisect builds (b715/<sha>: 01217ee9, 34ab3598, 5e36ab76,
  dc89655d) showed civ and diag passing at every point and on rel itself later: no code change, random outcomes.
* `npc_frozen_thaw`: v0.7.14.1 3 of 6, rel 4 of 6 the same night: old (BUG-1234, known issue).
* `tribe_walk_player`: v0.7.14.1 4 of 4, rel 3 of 4: old (BUG-1235, known issue).
* `latency_step_ingame`: mixed on bisect points (dc89655d PASS, 5e36ab76 FAIL, 01217ee9 PASS): a flake (the guest
  walker lost its way back, 505 m, "not found"; Xwayland saturated).
* `campaign_tribe_noclick`: rel 0 of 2 and v0.7.14.1 1 of 2, each time another reason (sync-check t missing, proxy
  monitor, the campaign stopped in Tribe): the known flake. The first run's host crash in FormTribe after the test's
  `coop.tribe form` is BUG-1233.
* `space_npc_model`: INCONCLUSIVE as BUG-1213 says (random case); one PASS in 20261117-232700.
* `space_eco_live`: a key-frame camera on a creature at the origin (not placed yet) divided by zero: test fixed
  (61a50d39, BUG-1148 History).

Lesson: `lab.py run` of a v0.7.14.1 tree has no `--until` (C: error); its lab also counts memory, so the campaign
comparison (three 4-game runs) held the other runs until it ended ("not started, too little memory after 1800 s").
Verification after the fix/w52-formtribe merge (2026-11-18): every Tribe- and campaign-named test of `full` plus
`smoke`, 176 tests on 8 lanes, 20261118-013526: 172 PASS (the lab self-tests' expected failures not counted), FAIL
`body_trail_tribe_player`, `tribe_gameover`, `civ_tribe_left`, `tribe_mirror_jump` (all four known flakes). Rerun 3x
each on rel: 12 of 12 PASS (20261118-033459, lanes 2-5); on v0.7.14.1: 10 of 12, `body_trail_tribe_player` and
`tribe_gameover` fail there with the same checks (old flakes, no 0.7.15 regression).

## tribe_form_species: the NPC tribe controller's species list (2026-11-18, fix/w52-formtribe)
<a id="testing-tribe-form-species"></a>

* `tribe_form_species` (coop_tribe_form_species.py, BUG-1233, cold, ~1 min, tribe fixture): the host's controller
  list of species for new villages is made as short as the game built it on the final check's campaign planet (2
  species with `mem.write` of controller +0xD4, the dword after them 0xFFFFFFFF as in that planet's save), one
  `coop.tribe form` forms the third tribe, then the game's own update calls FormTribe every second for 12 s: no fault,
  still 3 tribes; `coop.tribe form` once more says `held: tribe.form_species`; the list is put back.
  `SPORE_FIX_OFF=tribe.form_species` fails (a fault a second at 0x406EFF, then the host crashes on the command): FAIL
  20261118-002824 (lane 3), PASS 20261118-002819 (lane 2).
* BUG-1238 (2026-11-18): the same test now also wants the villages after the list (`tribe.form_last_species`): the
  planted list has no room either (capacity = size: the game's own insert moves it), tribes 3 -> 6 within 30 s (the
  game's update at 3 / 4, `coop.tribe form` at 5), the new villages with the list's last species, the guest's copies
  with the same species, no fault on either game, nothing past 6. FAIL `SPORE_FIX_OFF=tribe.form_species`
  20261118-005109 (faults, crash), FAIL `SPORE_FIX_OFF=tribe.form_last_species` 20261118-005113 (3 tribes for 30 s),
  PASS 20261118-005017. The final check's own Tribe segment (Scalinus, its 4-species list, 4 players) as a twin:
  `lab.py run campaign_segment --segment out/bug1233/segment.json` (a copy of the run's segment.json pointing at a copy
  of its save): PASS 20261118-005339 (the fifth village, goal bar 5/5, Civ), FAIL with tribe.form_last_species off
  20261118-005344 (`the stage change tribe -> civ did not finish in 30 min (goal bar (4.0, 5.0))`).
* `coop.tribe form_species` (host): `tribes N, property list C (x2 needed 2N), species list S` and whether the next
  species would be read past the list (docs/re/tribe.md#tribe-form-species), the list's keys (species +0x504) and
  `saved_keys` (+0x7C). `coop.tribe form` prints the numbers and `(last species: tribe.form_last_species)`.
* The campaign's Tribe segment save (`<run>/segments/tribe.tgz`, loaded with `coop.load Game30 <planet>` after
  `campaign_lib.unpack_slot`) reproduces the state without planting: species list 4, property list 10 (lab
  20261118-002106, -002353).

## Black screens around the evolution editors, measured (2026-11-18, fix/w52-evoeditor)
<a id="testing-evo-screens"></a>

* `coop_evo_screens.py` (suites `evo_screens_cell`, `_cell_noready`, `_cell_one`, `_cell_both`, `evo_screens_switch`,
  `_switch_slow` (SPORE_NET=lowband), `_switch_noready`, `_switch_lowfps` (SPORE_FPS=guest:10); BUG-1239, BUG-1240):
  a background thread per game (its own console connection, so the test's drags do not stop it) shoots the screen every
  2 s with the game's mode; a run of black pictures longer than 20 s outside the player's own editor fails. The
  picture is measured beside the middle (the left and right thirds below the notices): the co-op window of a vote covers
  the middle and screen_look's `world` region read the window over a black game as "drawn". After the editors it
  compares the avatar keys and what each game draws for the partner (a creation of the partner is registered under a
  content key 0x7C......: compare with `coop.creations` "player N creature", not the raw key).
* `coop_social_sing.py` (`social_sing`, `social_sing_partner`), `coop_brain_rings.py` (`brain_rings`) and
  `coop_cell_attack_anim.py` (`cell_attack_anim`, `coop.pool anims`: the cell animation +0x1B0 of the own cell and the
  puppets): the other player's creature must play only its own animations and pool effects (BUG-1241, BUG-1243).
  Pitfalls: a social ability plays only inside a social game with an animal (the host clicks a Kook first and presses
  the key until its creature sings; about half of the runs get no song in 20 s); the guest put 4 m from the host by
  `coop.abilities goto` can stand against the nest rocks and not move on W; the cell fixture has no weapon part, so
  `coop.pool kill -` (the game's Bite from 9-14 m) plays no attack animation on the attacker (+0x1B0 stays 0).
* (second round) `coop.pool borrow jaw|spike graft` writes a carnivore mouth (part type 2) / a weapon (part type 7) into
  the own model data, as `electric|poison` did (with the world's species on both games the partner's puppet then has
  it too); `cell_attack_jaw|_spike|_mouth` arm both games and let each player in turn ram creatures (`coop.pool swimto`
  without `tp`). `social_sing --own|--walk|--flock|--reverse` and `SPORE_FPS=10`: the guest on its own creation (the
  players' default), walking next to the singer, the host's Summon Flock by, the guest singing; a song that never
  starts within 40 s is INCONCLUSIVE. An older release can run these tests from a scratch worktree of its tag
  (`git worktree add --detach ../SporeCoop-wt/tag/<name> vX`, `make`, the current `tools/` copied over it, test-only
  console commands patched in and never committed; its lab results land in that worktree's out/lab).
## Social games with every social kind: creature_social_kinds (2026-11-18, fix/w52-social)
<a id="testing-social-kinds"></a>

BUG-1242. The `creature` fixture's nests prompt only to sing (kind 1), so no social test could see a guest that answers
only with sing (docs/re/creature.md#creature-social-kinds).
* `coop_creature_social_kinds.py [--keys]` (suites `creature_social_kinds`, `creature_social_kinds_keys`, fixture
  `creature_cadian`, ~3-4 min cold): reads the guest's social abilities (`coop.social abil -1`: `key=` is the kind),
  picks the nearest nest whose prompt candidates (`coop.social herds`: `kinds=<kind>:<type>:<points>`) include
  another kind than sing and are all kinds the guest has with at least the prompt's points, takes both players there,
  then plays as a player on the guest: the social stance, a click on an animal of the nest, and for each prompt
  (`coop.social`: `prompt_kind=`) a click on the bar's button of that kind (`coop.social bar`: the bar's slots, their
  kinds and button windows, placed with `coop.ui where`; `--keys`: the key of the kind). An animal whose prompts were
  all sing is impressed and the next one is tried. Checked: each charm / dance / pose answer plays the ability's
  animation on the guest's avatar and on the host's puppet of it (`coop.npc cur`), the animal is impressed in both
  games (the NPC's and the mirror's own flag), the species table counts it in both. Key frames: the prompt, the result.
* The players' creature in `creature_cadian` is not the same in every cold start (the world's species the guest's log
  names, `own avatar species - -> ...`: seen 06538DD6, 065CB857, 06806931, 065CB8B4; with sing only, sing + dance,
  sing + charm + pose, all four): the test adapts the nest to it and starts the games again (at most 4 starts) while
  the creature has only sing or no nest it can answer has an animal to socialize now (the nests of some species answer
  social mode 0 for every animal: skipped after 10 s); it fails ("the guest mirrors animals of that nest") after that.
* `SPORE_FIX_OFF=social.kinds`: the other kind's click / key does nothing (no animation on either game, `kind_acts=`
  stays 0 for it), the game fails after its prompt list.

## The partner's puppet after a song, its hunger bubble, its eating, its hover (2026-11-18, fix/w53-puppet)
<a id="testing-puppet-after-social"></a>

BUG-1241, BUG-1250, BUG-1252, BUG-1253 (creature fixture, warm; docs/re/creature.md#creature-puppet-hunger).
* `puppet_after_social` (`coop_puppet_after_social.py [--games N] [--spam]`; variants `puppet_after_social_many`,
  `_lowfps` SPORE_FPS=10, `_net` delay 250 ms + 5 % loss): the guest befriends Kooks by singing as a player (the social
  stance, a click, the sing key at each prompt; `--spam` presses it again and again), then stands, runs (W) and stands
  for a minute. Read every ~0.4 s on both games: `coop.npc cur` (`ability=` the ability in use +0xE8C) and
  `coop.effects map` (`active=`). Checked: once the guest's own creature performs nothing, the host's puppet performs no
  ability, plays no social animation and keeps no active pool effect the guest's own creature lacks. Key frames: the
  song, the win, standing, running, a minute later. `coop.effects log on` is set on both games (the game logs list every
  effect the creatures make).
* `puppet_hunger` (`coop_puppet_hunger.py`): the host's puppet's meter set to 10 (`coop.puppet hunger 10`: no bubble, it
  has no hunger of its own), the guest's own meter to 10 (`coop.puppet ownhunger 10`: its bubble, key 062EDBA6, on both
  games), then the guest eats (`ownhunger 100`) during a burst of effects every frame (`coop.effects load 40 10 E1A4BD93`, the being-hit effect, as a
  fight makes): the bubble must be gone from the host's puppet 4 s after the burst. `SPORE_FIX_OFF=effects.stop_always`
  fails (the stop is dropped by the empty rate limit).
* `puppet_eat_anim` (`coop_puppet_eat_anim.py`): the host kills an NPC by both players, the guest clicks its body (the
  game's click action, `coop.rules click`) and eats; the animations its own creature plays then (not seen before while
  walking and standing) must be played by the host's puppet of it. `SPORE_FIX_OFF=creature.avatar_bhv_anims` fails
  (the guest's eat 04F65995 is never on the puppet; key frame: the puppet stands idle at the body).
* `partner_social_hover` (`coop_partner_social_hover.py`): the host's creature 5 m from the guest's, the guest's camera
  turned to it, the mouse moved onto its body (from `coop.targets all`) in the social stance; the game's own hover
  result (cGameViewManager::Get +0x88) must never be the puppet. `SPORE_FIX_OFF=creature.partner_social_hover` fails
  (12 of 12 samples hover it; key frame: its name plate with health and a green face).
## The Cell vote's mating round, a guest's cell editor DNA, a guest's mate (2026-11-18, fix/w53-cellvote)
<a id="testing-cell-vote-rounds"></a>

* `coop_evo_screens.py --part cell-eggs` (`evo_screens_cell_eggs`, `_cell_eggs_lowfps` with SPORE_FPS=host:10, BUG-1245):
  the host's mating call and a vote the guest answers after 45 s (or never): `coop.pool mate` prints `matings=` and
  `egg_lays=` (the own avatar's animation +0x1B0 entering 0x42 / 0x29, sampled every frame: the game's own state), the
  host's `coop.uistate` window line says whether the co-op window is drawn, and the host's screen thread counts the
  flashes of a drawn pool behind the vote (a round of the mating scene). `matings=` is 2 after one scene (the avatar's
  animation enters 0x42 twice per scene): compare differences only.
* `--part cell-dna` (`evo_screens_cell_dna`, BUG-1249): `coop.pool food 400` gives 28 DNA; `buy_part` drags the cilia
  (palette 105,195 at 1440x1080) onto the cell in the guest's own editor (15 DNA). `coop.pool spend` prints the game's
  spent S+0x2C, the DNA the HUD shows (DNAForFood(food) - spent) and the spend bookkeeping. At food 400 the cells are
  big and predators knock the guest out now and then: the checks read the DNA, not the cell.
* `--part cell-mate` (`evo_screens_cell_mate`, BUG-1246): `coop.pool mate` on a guest prints the mate's world position
  and model; `coop.pool near <x> <y> <r>` lists this game's cells there (model, gfx, puppet, avatar): the host must have
  a drawn cell of the guest's mate's model where the guest's game has the mate, the guest none but its own.
* `--part switch` also checks (BUG-1255) that the guest's done in its first own Creature editor brings no save dialog
  (the game's "Save as new or replace <the world's species>"), and (BUG-1258) that the guest's log has no notice
  "everybody gets the new body" while it makes its own creature. `--own-keep <mask>` (exploration) sets
  `coop.editreq keep` on the guest with `creations.own_editor_cancel` off.
* `evo_screens_cell_noready` (BUG-1263): with the mating rounds gone the host's black behind a vote nobody answers is one
  run of up to 60 s; the check accepts it up to the vote's end (the flashes of the rounds used to split it). Superseded (2026-11-18, fix/w53-cellnow): no vote, no long black allowed, #testing-cell-editor-now.
  `evo_screens_switch_noready` saw the guest's stage-entry black at 22 s once (limit 20 s) under load: rerun before
  blaming a change.
## The tutorial adventure after a Creature session; fossils with a model list (2026-11-18, fix/w53-advorn)
<a id="testing-adventure-after-creature"></a>

* `adventure_tutorial` (`coop_adventure_tutorial.py`, BUG-1254, cold, ~12 min, fixture creature): both games in the
  Creature fixture (each has the partner's creation), `coop.menu` on both, the menu panel shown (BUG-1260: since
  world.menu_intro_return it comes by itself, the test no longer sends `coop.menuintro`),
  one place id (`coop.adventure place`, the keys are equal anyway in most runs), both start the tutorial adventure at
  once (adventure_start.py), Enter on both. Checks: play state 3 on both (a fault in Initialize -> SetCurrentAct leaves
  it at 0), no fault, a puppet is a captain (not the partner's Creature-stage creature) at the captain's size x 1.15.
  Key frames: the intro card, then both captains. SPORE_FIX_OFF=adventure.puppet_captain fails (the fault at 0xC0714E
  on both games, play state 0, the Creature-stage creature at scale ~1.1).
* `wobj_ornament_model` (`coop_ornament_model.py`, BUG-1251, cold, ~4 min, fixture creature): no ornament of the
  fixtures has a model list, so `coop.wobj ornlist` gives two of the fixture's bones a list of two bone models on both
  games (a buffer of the mod: the test kills its games at the end); one dig each way (`coop.wobj use`, the game's way):
  the other game's copy shows the same model index and key (`coop.wobj orns`). SPORE_FIX_OFF=wobj.ornament_model fails.
* Tools: `coop.wobj orns [r]` (every interactive ornament: sort, model index / count, +0xA3, +0xA4, reward, model key),
  `coop.wobj ornmem <p>` (its 0x260 bytes and its reward), `coop.menuintro`, `coop.status` puppet line with
  `scale=` in an adventure, `coop.avatar` `scale=` of the captain.
* Pitfall: the lab's games load their fixture before the galaxy menu's start-up video ends; back in the galaxy menu
  they show no main menu panel until `coop.menuintro` (BUG-1260): adventure_start.py's clicks are lost otherwise.
## Cell: the guest's tutorial cutscene, a fight far from the host, the mirrors' drawn turn (2026-11-18, fix/w53-cellfx)
<a id="testing-cell-cellfx"></a>

* `coop_cell_goldie_view.py` (suite cell_goldie_view, ~1.5 min, BUG-1248): the guest 60 m from the host (`coop.pool tp`
  again until it holds: the join after a load puts a new own cell back next to the host for 30 s, BUG-0352), the host's
  food crosses the tutorial window in steps of 10 (`coop.pool food 50` steps can jump over it on the guest, which gets
  the host's totals); `coop.pool goldie` on the guest: the tutorial's Goldie, its hunter, the camera's cell.
  `SPORE_FIX_OFF=cell.goldie_keep` must FAIL.
* `coop_cell_far_fight.py [--parts ...] [--dist 70]` (suite cell_far_fight, BUG-1243): the guest fights far from an
  idle host (mouth, jaw, spike, electric, poison, bitten until knocked out); the host's own cell sampled at 10 Hz
  (`coop.pool anims`: +0x1B0, heading, the animation state +0x18C, DamageCell calls on it) and the world effects each
  game sent / played with their distance to the local player's cell (`coop.effects recent`).
* `coop_cell_mirror_turn.py [--swim] [--fps N] [--crowd N] [--far M]` (suites cell_mirror_turn, _net, _lowfps, _far,
  BUG-1247): what each player sees of an NPC cell is its soft body: `coop.pool cloud` gives the angle of the first
  particle about the particles' mean for every NPC cell on screen (host: its own, guest: its mirrors by host key);
  the turn rates of the same cell on both screens are compared.
* `coop_cell_partner_respawn.py` (suite cell_partner_respawn, ~1 min, BUG-1243): the guest 70 m away is knocked out
  (`coop.pool selfhit 20`) and respawns; the host's game must make no hatch effect (`coop.effects` own only `made=`) and
  its screen must not go black (`shot` every ~0.3 s, mean brightness under 35 % of before; the shots stay in
  out/lane<N>/shots/partner_respawn). A key frame taken in the same moment as such a shot came back black once while
  the shot was not: no key frames inside the loop. `--probe <hex ids>`: each id played in the host's game where the guest
  is, with the host's brightness after it (RE). `SPORE_FIX_OFF=effects.cell_own_only` must FAIL.
* `cell_attack_anim` (BUG-1243): the fixture's cell has no weapon and its bite plays no attack animation of its own
  (+0x1B0 stays 0 on the attacker); the control is now that the bites land (the creature's hp in the host's game), the
  check that the other, idle cell plays no new animation (it failed in every run before: its control asked for an
  attacker animation the fixture never plays).

## The host's Cell evolution without a vote: the tests of the Cell vote (2026-11-18, fix/w53-cellnow)
<a id="testing-cell-editor-now"></a>

* BUG-1263 (`cell.editor_now`): the host's Cell mating call opens its editor at once. `evo_screens_cell` and
  `evo_screens_cell_noready` measure the host's picture from the mating call to its editor (the fade comes with the egg
  laying, before the request: measuring from the vote's start saw nothing once there was no vote) and require no black
  of BLACK_LIMIT (20 s), plus the guest's notice "<host> evolves its cell" in the guest's log.
  `SPORE_FIX_OFF=cell.editor_now` with `--ready none` fails (54 s black).
* `coop_evo_screens.py --vote` (and `coop_cell_editor_timed.py --vote`) set the session setting `core.editor_now` off
  (settings_lib.force, reset afterwards): the Cell vote of 0.7.15. The tests of what the vote does meanwhile need it:
  `evo_screens_cell_eggs` / `_lowfps` (BUG-1245, cell.vote_mate), `evo_screens_cell_both` (BUG-1239,
  core.vote_guest_editor), `cell_editor_vote` / `_revive` (BUG-0237, the host knocked out during its vote).
* Tests that pressed the guest's I'm ready after the host's Cell mating call now do it only while `coop.vote` says
  `vote active` (editor_desync, cell_editor_budget, evolve_in_place_cell, evo_screens_cell_dna): a blind click at the
  ready button's place landed in the guest's pool.
  they showed no main menu panel until `coop.menuintro` (BUG-1260, fixed by world.menu_intro_return; with that switch
  off adventure_start.py's clicks are lost).

## The galaxy menu's panel after a quick load (2026-11-18, fix/w53-menuintro)
<a id="testing-menu-panel"></a>

* `menu_panel` (`coop_menu_panel.py`, BUG-1260, cold, ~1 min, fixture creature): the lab's quick load leaves the menu
  before its start-up video ends (the host in every run so far; the guest joins later and has its panel anyway); both
  games go back to the galaxy menu with `coop.menu` (the game's own quit); for up to 25 s each must show "Galactic
  Adventures" (`uifind.shown`, `coop.ui find`); the intro state [[0x16A1344] +0x1EC] is printed (5 = stuck, 6 = done).
  A key frame of both menus. INCONCLUSIVE when no game had its intro refused in the stage (`coop.status` "not
  started" 0). SPORE_FIX_OFF=world.menu_intro_return fails (the host's panel never comes).
* The lanes' galaxy menu shows the game's "Network play disabled" box (the DBCheck at intro state 6) over the galaxy:
  normal offline, not a bug of the test.

## The species line test (2026-11-18, feat/w54-line)
<a id="testing-species-line"></a>

WP-0 of docs/plan-0.7.16.md, BUG-1270 (docs/01-architecture.md#arch-species-line). `species_line`
(`tools/tests/coop_species_line.py`, creature fixture, cold, ~12 min with its rejoin and session restart; lane 9 for
WP-0's agent):
1. the guest plays its own creature (creations_state.choose_own); the host's `coop.species key <guest> creature` is its
   0x7C...... copy, known on the host;
2. the guest's `coop.species test tribe next` (another own creature of its My Creations, or its creature itself when it
   has one only) and `coop.species test design 99E92F05 next`: on both games `key <guest> tribe` is the same
   0x7B...... key, known there, and the model hash the host's game answers for it is the one the guest's game answers
   for its own creation (`coop.species own tribe`): the host's resource manager builds the guest's creation; the Civ
   line is the tribe outfit (no Civ outfit); the City Hall design is the same 0x7B key on both;
3. the guest leaves and joins again: the same key on both games (the host's store row, `kStored`, taken by the guest);
4. `coop.settings force creature.mode host` (creature.mode is a session setting: `set` is refused while a world is
   open, lab 20261119-095414): every key of the guest is 0 on both games; `own` again: back;
5. twoinst.session_restart (#testing-session-restart): the same key and model on the host, the design back.
Key frames `line` and `next_session`: no look changes in WP-0 (the frames only document the state). FAIL twin:
`SPORE_FIX_OFF=species.line` (the setter is refused, the host shows no line). The unit part: `tests/species_tests.cpp`
(rules, the host's resolved row, the format, the store record) in `make test` (unit-cpp).
## Tribe members of their owner's own species (2026-11-18, feat/w54-tribe)
<a id="testing-tribe-own-species"></a>

`tribe_own_species` (`coop_tribe_own_species.py`, tribe fixture, about 10 min, BUG-1271, docs/re/tribe.md#tribe-own-species):
* The guest plays a creature of its own (`coop.creations choose creature`); `coop.tribe species` lists every member of
  the player tribe on that game: `S #<id> <ptr> owner= key=` (the game's +0xB28) `model=` (its profile's +0x510)
  `line=` (its owner's line key here) `ours=` (the key the mod gave it), the slot's key and model, and the counters
  (`own species: ... applied reverted pending waits_cinematic waits_key saves stripped back`, also in `coop.status`).
* Checks on both games: the guest's members of the guest's key, the host's of the slot's, one model record for the
  guest's members on both (`coop.creations modelhash`); a baby the guest buys (its real hut click) of the guest's
  species within 2 s of its first appearance; the switch off at runtime (the revert path), a gather order, the switch
  on while the member carries food: changed within 4 s, then it moves on and plays animations (never 0); the host's
  `coop.save`: no file of its save slot holds the guest's key or its creation's instance; a new evening
  (`twoinst.session_restart`) and a guest-only rejoin bring the mix back. Key frames: the village, two same views (a
  guest's member, the carrying member), after the reload and after the rejoin.
* The guest's creature choice is put back at the end (`unchoose creature`, `worlds set creature <before>`): the next
  tribe-fixture test plays the world's species as before.
* FAIL twin: `SPORE_FIX_OFF=tribe.own_species` (every member the slot's species; the test stops after step 2).
* (2026-11-19, fix/w57-savestrip) `carry=` of `coop.tribe ai` read the wrong dwords before BUG-1317 (always 0.0): the
  carry check failed although the member gathered. The save check names the record types of a hit in a .spo and keeps
  that save in the test's frames folder (`host_save_<planet>.spo`; the next save overwrites the slot), and prints
  `coop.savestrip` (`keys= line_keys= rewritten= raw= events=`). Save twin: `SPORE_LAB_FIXOFF="tribe_own_species=
  savestrip.keys"` (the save check FAILs, BUG-1315).
* Kids (age != 1) keep their species while they grow up (BUG-1313, `tribe.kid_species`): the switch-off check and the
  mix after the reload accept a guest's kid of the species it had (the bought baby of step 3 loads as a kid of the
  tribe's species; with the switch off it stays the guest's).
## The Civ citizens of the owner's species (2026-11-18, feat/w54-citizens)
<a id="testing-civ-own-species"></a>

* `civ_own_species` (`coop_civ_own_species.py`, BUG-1273, warm, ~3 min, fixture civ_npc): the guest picks its newest
  creature (`coop.creations choose creature <inst>`: the civ_npc guest never played one, so by BUG-0345 it plays the
  world's species until it picks; `unchoose` at the end); both games must show its line (`coop.civ citizens`: `line 1
  key=...`). The cameras go to the capital, then to the nearest NPC city, which the host's game captures for the guest
  (`coop.civ siege <city> 1 150 pc`). The check is the game's own citizen objects per city and species key
  (`coop.civ citizens`: `citizens city=<host index> key=<+0xB28> n=<count>`, the city from the citizen's +0x1010):
  the capital all the civilization's species, the guest's city all the guest's within 30 s, on both games. Then the
  host saves (`coop.save`, the boxes closed) with the guest's citizens in its world and no record of its newest save
  may name the guest's key (`keys_in_save` of coop_tribe_outfit). Key frames: the guest's city, two close-ups of one
  citizen (the same camera on both games, `coop.view set`), the capital and its close-ups.
  Twins: `SPORE_FIX_OFF=civ.own_species` (step 3 fails), `SPORE_FIX_OFF=savestrip.keys` (the save check fails:
  BUG-1315; `civ.own_species_save` off alone no longer fails it, the citizens' strip never kept the key out, see
  docs/re/creations.md#creations-save-keys). After the save the test prints `coop.civ citizens`' first line
  (`save_stripped= save_starts= save_seen=`) and `coop.savestrip`.
* `civ_own_species_hostmode` (`--host-mode`): the host forces `creature.mode host` after the pick; no game keeps a line
  for the guest and the guest's city's citizens stay the civilization's species (today's behaviour); the setting goes
  back to own at the end.
* The NPC cities of civ_npc have the player civilization's species (067C7743): "before the capture" shows that key.

## The per-stage tests on the species line (2026-11-18, feat/w54-shims)
<a id="testing-species-line-packages"></a>

The WP-0 shims of the four packages went to the species line (docs/01-architecture.md#arch-species-line-packages); their
tests now set and read the guest's line:
* `tribe_own_species`: after the guest's creature pick, `coop.species test tribe next` (another own creature as the
  tribe outfit, WP-T2's stand-in); the guest's key is `coop.species key 1 tribe` (a 0x7B...... key, known on both
  games), not creations' 0x7C copy; the save check also looks for the outfit's own instance; after the new evening the
  same key must come back from the host's store before the mix is checked; `coop.species test tribe none` at the end.
* `civ_own_species` (and `_hostmode`): `coop.species test civ next` after the pick (before host mode is set: the
  setter is refused in host mode); `coop.civ citizens`' `line 1 key=` and `coop.species key 1 civ` must agree on a
  0x7B key; `coop.species test civ none` at the end (warm games).
* `civ_own_designs`: `coop.civ owndesign set <did> <creation>` is the lab's setter of a vehicle or building of My
  Creations through `species::set_design` (`coop.species test design` takes creatures only); the `pdesign` rows of
  `coop.civ owndesign` are the line's answers; the keys must be 0x7B and `coop.species` must name the house design on
  both games.
* `cell_kin_species`: the guest's cell (a premade one counts, species_line_core.h `creation_counts`) must be
  `coop.species key <guest> cell` on both games and the host must have none; `coop.pool kin` prints `line=` per player;
  after `--editor` the host's line names the new cell.
The FAIL twins stay as they were (`SPORE_FIX_OFF=tribe.own_species`, `civ.own_species`, `civ.own_species_save`,
`civ_own_designs_off`, `cell.kin_species`); `SPORE_FIX_OFF=species.line` now fails each of them early (no line).
## The guest's own Tribal Outfitter (2026-11-18, feat/w54-outfit)
<a id="testing-tribe-own-outfitter"></a>

`tribe_own_outfitter` (`coop_tribe_own_outfitter.py`, tribe fixture, about 8 min, BUG-1272, docs/re/tribe.md#tribe-own-outfitter):
* The guest plays its own creature (`coop.creations choose creature <inst>`, put back at the end); WP-T1's mix first
  (the guest's members of its creature, the host's of the slot). Then the players' route on the guest (the helpers of
  coop_tribe_outfit: `open_outfitter`, the third tab, `drag` of a body piece onto the chest, Done).
* `coop.designs` has a line `own outfitter: fix on hooked opened asked=<the request's key> card=<the card's key>
  pending returns skipped cancelled result set set_failed`; `coop.species key 1 tribe` gives player 1's Tribe line
  (key, model hash) on each game, `coop.species own tribe` the guest's own side.
* Checks: the editor opens, it was asked for the guest's own line, the card's key was the slot's; after Done a new
  creation in the guest's My Creations, the return skipped (`skipped=1`), the guest's slot key and model as before
  (the host's); on both games one Tribe line for player 1 that is not its creature and has the model hash of the new
  creation, every guest member of it and drawn from it, every host member of the slot and drawn from the slot's
  model; the host's `coop.save`: no file of its save slot names the outfit, the creation or the creature. Key frames:
  the game cameras, same views 12 m from a guest's member and from a host's member.
* FAIL twin: `SPORE_FIX_OFF=tribe.guest_outfitter` (the 0.7.15 refusal: the guest stays in Tribe; the test closes the
  planner and stops). Needs WP-T1 reading `species::key(pid, Stage::Tribe)` (feat/w54-shims) for step 4.
* `tribe_outfit` step 3 (the refusal, BUG-1158) now runs in creature.mode host (`settings_lib.force`, reset at the end).
## A guest's own Civ editors: civ_guest_editors (2026-11-18, feat/w54-civedit)
<a id="testing-civ-guest-editors"></a>

BUG-1275 (WP-C3). `coop_civ_guest_editors.py` (suite `civ_guest_editors`, cold, `civ_npc`, ~8 min; twin
`civ_guest_editors_off` = `SPORE_FIX_OFF=civ.guest_editors`, must FAIL at "the guest's own editor opened"). Needs the
species line's designs in civ_own_designs.cpp (species::design, feat/w54-shims).
* Route: the guest buys the NPC city nearest the capital, opens its planner with real clicks (play_civ `Player`), hovers
  the house tile (123, 385) and clicks the tile's "new design" button found by `coop.ui cmd 04A1CB6B 04A1CB71` (new:
  every visible window with that command id, its rect, enabled, control id); when none is shown near the tile it posts
  the button's own message (`coop.civedit new <hex design id> [edit]`: the planner's 0x4A314E6) and prints `ROUTE`.
  The vehicle editor (the purchase's land design of that city, `coop.civ owndesign did <city> 0`) is opened the second
  way (the planner's vehicle tab is not mapped yet). In the editor: three parts (coop_campaign TRIBE_EDITOR_PARTS),
  done, the dice, done, repeated slower; then the planner's green check.
* Checks: `coop.civedit` (took ... ok=1 and the game's fields: culture digest, the civilization's species +0x268, the
  world's player species cSpeciesManager +0xA4, cPlayer +0x1150), `coop.species` (the guest's design key 0x7B...... on
  both), the model hash of every house of the guest's city and of its bought land vehicle on both games against the
  new creation's (`coop.civ owndesign`, `coop.creations modelhash`), the host's objects not; the host's culture set
  unchanged and the guest's entries that had a design unchanged; the host's save (galaxy menu) parsed for the keys.
* `coop_civ_designs.py` (civ_designs) now sets creature.mode host before its BUG-1158 steps (the refusal and the
  "went back" line are host mode only since BUG-1275) and back to own at its end.

## A guest's own editors at the Tribe -> Civ arrival: civ_own_arrival (2026-11-18, feat/w54-x1)
<a id="testing-civ-own-arrival"></a>

BUG-1276 (WP-X1). `coop_civ_own_arrival.py` (suite `civ_own_arrival`, cold, `tribe`, ~20 min; twin
`civ_own_arrival_off` = `SPORE_FIX_OFF=core.own_civ_arrival`, must FAIL at "the guest's OWN City Hall editor opened
after its arrival in Civ"). Never run yet (written without a lab, the night run of 2026-11-18).
* Route: the guest plays a creature of its own My Creations; the live Tribe -> Civ change as tribe_civ (coop.tribe
  advance, the advance button, the stage card and captions, the guest's I'm ready in both votes by its co-op window,
  the host's two editors: three parts, the dice, done); both screens shot every 2 s (coop_evo_screens.Screens). The
  guest's own editors are driven by coop_civ_guest_editors.drive_editor (TRIBE_EDITOR_PARTS). Then the guest buys the
  NPC city nearest the capital (`coop.civ buycity`; the cities still to come are spawned first with
  cCivExpansion::SpawnNextCity when none stands), and a land vehicle (its city menu's land button, else `coop.civ
  buy`) in the city whose land design id (`coop.civ owndesign did <city> 0`) is the guest's vehicle editor's.
* Checks: `coop.civarrival` (phase, the editors 99E92F05 / the archetype's vehicle editor, each result: seen, key,
  cancelled, taken) and the game: the guest's mode Civ before Editor; the host's mode Civ and no vote while the guest
  designs, its longest black under 20 s; the guest's line names both designs with one 0x7B...... key on both games
  (`coop.species`); the host's culture set (`coop.designs culture`) and `coop.civedit`'s game fields as when the host
  reached Civ; the guest's city's City Hall drawn from the guest's creation on both games (`coop.civ owndesign` rows,
  `coop.creations modelhash`), the capital's not; its citizens of the guest's Civ line (`coop.civ citizens`); the
  bought vehicle's model; the host's `coop.save` parsed for the keys. Key frames: tribe_vote, guest_arrived,
  guest_cityhall_editor and guest_vehicle_editor (the guest's editor and the host's Civ world at the same moment),
  guest_city, capital.
* `coop.civarrival due` (tests): makes the own editors due as if the host's end-of-Tribe vote had ended (in the host's
  Civ world they open after the settle): a quick check of the editors without the Tribe -> Civ change.
* For WP-X2 (coop_line_stages.py --civ-editors): nothing to switch on; in own mode the editors open by themselves at
  the guest's arrival (`coop.civarrival` shows the phase).

## The species line through the stages: line_stages (2026-11-18, feat/w54-x2)
<a id="testing-line-stages"></a>

WP-X2 of docs/plan-0.7.16.md, BUG-1277 (docs/01-architecture.md#arch-species-line). `coop_line_stages.py` takes the
guest's own creature from the creature fixture through Creature -> Tribe -> Civ with the campaign's own stage changes
(coop_campaign.py `Campaign` with two players, as coop_transition_net.py: `advance` + `follow`, the votes by the guest's
real "I'm ready", the editors left with "done", `phase_frame` after each change, `segment_save` for the host's save of
every stage). Every check reads the game's fields on both games: Creature the avatar / puppet species key (+0xB28,
`coop.census creatures`) and its model hash; Tribe every member's +0xB28 (`coop.tribe species`, the helpers of
coop_tribe_own_species.py); Civ the citizens' +0xB28 per city (`coop.civ citizens`, coop_civ_own_species.py) and the
vehicle's model key +0xC4 (`coop.civ owndesign`, coop_civ_own_designs.py). The line's keys (`coop.species key`) must
agree. Same views per stage: the guest's creature, a guest's member, a citizen of the guest's city, its vehicle.
Each host save (the campaign's segment save, kept in `out/lane<N>/line_stages/<run>/segments/`) is parsed record by
record (coop_civ_own_designs.keys_in) for the guest's keys of that stage.

* Suites: `line_stages` (extended, ~30 min, timeout 1 h), `line_stages_outfit` (`--outfit`: the guest's own Tribal
  Outfitter in Tribe, coop_tribe_own_outfitter.outfitter_route; its Civ citizens are then of the outfit, ~34 min),
  twin `line_stages_off` (`SPORE_FIX_OFF=species.line`: the Creature line check and the Tribe members FAIL, the test
  stops after Tribe, ~12 min).
* (2026-11-19, fix/w57-savestrip) After the SpawnNextCity shortcut the test waits up to 60 s for an NPC city in the
  host's city table (it read the table 5 s after 9 cities were spawned and found none, lab 20261119-095414). The save
  checks pass since BUG-1315 (savestrip.keys).
* Shortcuts: Creature's end `coop.dna add 3000` (the campaign's), Tribe's members `coop.tribe spawn 6` and its goal bar
  `coop.tribe advance` (tribe_civ's; `--raids`: the campaign's raids instead, 15-20 min more), Civ's NPC cities the
  campaign's SpawnNextCity when none stands, the guest's city `coop.civ siege <city> 1 150 pc`, money `coop.res add`.
* The Civ designs: without a flag the guest names a vehicle of its My Creations as its land vehicles' design
  (`coop.civ owndesign set`, WP-C2's setter; the vehicle models of coop_civ_own_designs `restore_with_designs`: the
  host's own My Creations hold another model under the same id, so the host must draw the guest's). `--civ-editors`
  (once WP-C3 and WP-X1 are in rel/0.7.16): no stand-in; the guest's own City Hall and vehicle editors after its arrival
  are answered by the campaign's driver and must give its line the designs (its vehicle and its city's City Hall of
  them on both games). Suite entry `line_stages_editors` (added with WP-X1, feat/w54-x1).
* coop_campaign.py: the editor driver drags the City Hall palette's parts (TRIBE_EDITOR_PARTS) also in the Civ follow
  phase (a guest's own City Hall / vehicle editors at its arrival, WP-X1), not the spaceship palette's.
* (2026-11-19, fix/w58-linestages) The guest's own arrival editors come on every path of the merged tree (own mode,
  `core.own_civ_arrival`), not only with `--civ-editors`: the test drives them (the campaign's driver in the follow
  phase) until `coop.civarrival` says `phase=done`, the guest is back in Civ and, with `--civ-editors`, its line holds
  the City Hall and the vehicle editor's design id on both games. Waiting for "any design" stopped the driver in the
  few seconds between the two editors and left the guest in its vehicle editor for the rest of the test (lab
  20261119-151550 / 20261119-153243: "no such city" on the guest, no capital citizens there; a test problem, not a
  city sync one: the host's cities come to the guest when it is back in Civ, lab 20261119-164538). With
  `--civ-editors` the driver gives a guest's own arrival editors a fourth part (`CIV_ARRIVAL_PARTS`,
  `Campaign.arrival_parts`): with the host's three drags the guest's vehicle was the host's model byte for byte
  (3A5843B7 both, lab 20261119-164538 line_stages_editors), so "not the culture's model" could not hold. A guest's
  own arrival editor still up after 14 "done" is left with the red cross (`Campaign.arrival_cancel_after`, None with
  `--civ-editors`): on lab lane 5 that City Hall editor's name panel has no dice and the driver cannot name it
  (BUG-1328, 6 of 6 runs there; lane 6 names it every time). line_stages_editors on lane 5 FAILs for that reason.
* CORRECTION (2026-11-19, fix/w58-cityname): BUG-1328 was not the lane but its guest profile's Pollination.package: a
  creation property list under key 0 (named "Breer", the way "Name Your Captain" writes it when the species copy
  fails, as space_captain_none does) made the name of every editor without a creation key read-only (no field, no
  dice; docs/re/creations.md#creations-props-key0). Fixed in the mod (`game.creation_props_key0`, test
  `creation_props_key0` and its twin); `Campaign.arrival_cancel_after` (the red cross after 14 "done") is gone: a
  stuck own arrival editor fails line_stages / line_stages_outfit again. A lane profile can be checked for such a list
  by the .prop records of its Pollination.package (a clean profile has none).

## Tests of the Lineages fork's general bugs (2026-11-19, fix/w56-general)
<a id="testing-fork-general"></a>

WP-F1 of 0.7.16: the general bugs the Lineages fork (PR #196) found that are in ours. Unit (make test): net_tests
`test_fork_refused` (BUG-1281: the fork's HELLO and WELCOME built field by field from its protocol layout through the
seams `Session::test_hello` / `test_welcome`; `--off refuse_fork` fails), `test_bulk_bottleneck` (BUG-1296: a
world-sized transfer through a drop-tail bottleneck model finishes at the path's rate; a regression check); npc_tests
`test_max_hp_null_species` (BUG-1292: a model of the native base max health's species reads) and `test_share_fresh`
(BUG-1294); tribe_tests `end_editors` (BUG-1280); each FAILS with `--nofix` (npc_tests, tribe_tests) or its `--off`
switch (net_tests). Lab (creature fixture unless named): `max_hp_species` (`coop.hp nullspecies`), `npc_host_key`
(`coop.creations breakremap <host key>`), `share_fresh` (`coop.worldfix queue 1` twice, 1 s apart),
`join_host_dead` (`coop.team die`, the caption left up, the guest rejoins), `tribe_civ_aggressive` (tribe fixture,
`coop.vote tribeend 0CAC124D`: the tribe_aggressive archetype); each FAILS with SPORE_FIX_OFF= its switch (named in
suite.py).
## The guest's own editors made robust: coop_own_editors_robust.py (2026-11-19, feat/w56-editors)
<a id="testing-own-editors-robust"></a>

* One script, one mode per ticket of WP-S2 (docs/re/creations.md#creations-own-editors-robust), each with its FAIL twin
  entry (`('twin',)` suite): `own_editor_key` (BUG-1297, tribe), `own_editor_drop` (BUG-1298, tribe),
  `own_editor_civdrop` (BUG-1298, civ_npc), `tribe_birth_species` (BUG-1299, tribe), `space_own_ship_key` (BUG-1301,
  space); twins `<name>_off`.
* Cutting the link inside an editor: the `drop` modes set `SPORE_NET=delay=1` when it is unset (before `import lane`,
  which builds the JOIN command through the guest's own proxy) and call `netem.proxy().outage(45)`: no packet for
  45 s, so both games end the session (net::Session timeout 30 s). The guest's own `coop.species` then says
  `role=none`; the host's `coop.status` has no remote of its name. `outage(0)` ends the outage before the join.
* `key` and `ship` start the guest's game again with My Creations written by the test (a creation of the guest's own
  under a key of the host's world, coop_nest_species.colliding_creations; a UFO bem as space_host_ship_design writes)
  and add a lane-state knob, so the next test of the lane starts cold (twoinst.warm_refusal) and restores the fixture's
  My Creations.
* `key` needs a world package under the tribe's key on the guest: the host chooses the tribe's creature
  (`coop.creations choose creature <slot>`); the test checks the shadow (the guest's game answers the host's body for
  that key) before it checks the outfitter.
* `ship` is INCONCLUSIVE when the guest does not fly the host's ship key in the space fixture.
* Not run yet (2026-11-19: the lab waits for the orchestrator's word, the CPU was busy).
## Late joiners keep their own species: late_species, civ_late_arrival (2026-11-19, feat/w56-late)
<a id="testing-late-joiners"></a>

BUG-1289 (WP-S1a, docs/re/creations.md#creations-late-species) and BUG-1290 (WP-S1b, docs/re/civ.md#civ-late-arrival).
Written without a lab run (the CPU was busy; the night run).
* `coop_late_species.py` (suite `late_species`, cold, `tribe`, ~9 min; twin `late_species_off` =
  `SPORE_FIX_OFF=creations.late_species`, must FAIL at the row in Tribe and at the galaxy menu's choice): the cold start
  leaves the guest without choice and world record (BUG-1176), so it plays the host's species; the co-op window's
  creature row in Tribe (`coop.uistate`, its `cnext` clicked), then `coop.tribe species` on both games (every member's
  +0xB28) and the line's key (`coop.species key 1 tribe`, the creature's 0x7C copy); `coop.creations worlds forget` for
  BUG-0638's case; the guest's game killed and started again, `coop.creations choose creature` in its galaxy menu, then
  the join. Key frames: the guest's window with the row, the village, a member up close, the village after the join.
* `coop_late_species.py --civ` (suite `late_species_civ`, `civ_npc`, ~5 min; twin `late_species_civ_off`): the guest
  buys the nearest NPC city (`coop.civ buycity`), its citizens (`coop.civ citizens`) before and after the row's click;
  the guest's role (`coop.role`) must not change (in Civ the same arrows pick a role when the row shows no creature).
* `coop_civ_late_arrival.py` (suite `civ_late_arrival`, `civ_npc`, ~14 min; twin `civ_late_arrival_off` =
  `SPORE_FIX_OFF=core.own_civ_late`, must FAIL at "the guest's OWN City Hall editor opened"): the start's arrival
  offers nothing (the host's species), the guest chooses its creature, its game is killed and joins again: its own
  City Hall and vehicle editors (coop_civ_guest_editors.drive_editor), the designs in its line on both games, the
  City Hall of the city it buys (WP-C2's model hash) and its citizens; a third join offers nothing (`coop.civarrival`
  `late: ... why='offered in this world already'`). Both tests kill the guest's game on purpose: the monitor's "hidden:
  state older than 5 s" is allowed for them.
* Lab pitfall kept in mind: the late path of BUG-1290 opens editors only for a guest that plays an own creature at its
  first arrival of a session; the cold start removes worlds.ini, so no other Civ test sees an editor pop up. A test
  that chooses an own creature in Civ and then makes the guest join again (a new session) would get them.
## Own DNA per player: dna_own (2026-11-19, feat/w56-dna)
<a id="testing-dna-own"></a>

WP-D of 0.7.16, BUG-1291 (docs/03-gameplay.md#gameplay-own-dna). `coop_dna_own.py` (creature fixture) reads the game's
own DNA and bar on both games (`coop.dna bar`), never the wallets (`coop.dna own` prints them for the log). Pace off
(`coop.dna pace 0`) so `coop.dna add N` gives N; spends the game's way (`coop.dna spend N`, SetEvolutionPoints).
Cases and twins (suite `full` / `twin`): `dna_own` (spend; twin `dna_own_off`, creature.own_dna), `dna_own_shared`
(all.shared_dna forced on; twin `dna_own_shared_off`, DNA_SHARED_TWIN=1 leaves it off), `dna_own_reload` (coop.share;
twin creature.dna_bar_set), `dna_own_rejoin` (twin creature.own_dna), `dna_own_store` (twoinst.session_restart, ~9 min;
twin creature.own_dna_store), `dna_own_editors` (the vote, both editors with real clicks, key frames of the two DNA
readouts; twin creature.own_dna). Cell: `evo_screens_cell_dna` (coop_evo_screens.py --part cell-dna: the guest's own
cell editor with real input; own DNA by default, `--shared` the old checks as `evo_screens_cell_dna_shared`; twin
`evo_screens_cell_dna_off`).

* `tools/tests/dna_mode.py`: the tests that spend DNA (coop_evo_bar, coop_dna_pace, coop_editor_sync) check the DNA
  their session plays (`coop.settings get all.shared_dna`) and take `--shared` to force the old pool (a lane knob:
  the next test starts cold, so the suites run them in the default own mode).


## The partner's cocoon and the guest's mating (2026-11-19, feat/w56-cocoon)
<a id="testing-cocoon"></a>

* `coop.cocoon [<player id>]` (BUG-1303): the switch, the counters (wraps, new bodies, emerges, shells, glows), then one
  line per partner in a cocoon on this game: its phase (enter, hold, wait, emerge), the puppet's current animation as
  the game reports it, the held pose, whether the glow is an active effect, its scale against its size, the species it
  wears and went in with, the spot and where the screen draws it; `last <id>` lines keep the last finished cocoon
  (the animations read back right after the mod's plays, the body it came out with).
* `coop.cocoon matexy`: the mate the game's drama manager picked (mgr +0x38) and where the screen draws it (the guest's
  mating click in `coop_guest_mating.py`).
* Tests: `cocoon` (the host's mating editor, the guest observes; a new species), `cocoon_guest` (the guest's own
  editor, left with the red cross, the host observes), twin `cocoon_off`; `guest_mating` (BUG-1304, BUG-1305: the
  guest's own mating at the nest the players' way, no key during the egg scene). Key frames are shot on the observer
  only, with settle 0 (the partner sits in its editor, which the settle would wait out).

## The guest's own editors in the first 0.7.16 lab run: test pitfalls (2026-11-19, fix/w57-own-editors)
<a id="testing-own-editors-night1"></a>

What made the own-editor tests of 0.7.16 fail in their first run although the mod was right (BUG-1307, BUG-1318), and
what the mod got wrong (BUG-1306, BUG-1308, BUG-1316):
* `game.mode` answers "0x00DBDBA1 Editor" (the id and the name). Compare its first word (`harness.mode_word`), never
  the whole answer with a bare id: coop_civ_guest_editors.py's `mode()` did, so `in_editor` never saw the guest's open
  editor and `drive_editor` (civ_own_arrival, civ_late_arrival use it too) returned at once.
* A bought NPC city has no building of the house design id 4E3F7777 (its houses are of the NPC culture): a test that
  checks "every house of the guest's city" builds one first (`coop.civ build <city> house`, the game's own build), as
  civ_own_designs does; else the list is empty on both games.
* The brain-up caption (coop_dna_own.py `prepare`, any `coop.dna add` past a brain level) takes Enter only once it
  shows, about 16 s after the gain (the game pauses then). Press Enter until no game has a cinematic (`cinematic()` of
  coop_editor_sync), not for a fixed 12 s: the guest's caption stayed up and its own editor never opened.
* `keys_in` (coop_civ_own_designs.py) reads every save file as DBPF; a package with an empty index raised
  `struct.error` after the checks: it is searched whole then.
* The guest's own outfitters edit its own creation (Creature Creator parts): without the part-list waiver Done does
  nothing and the test waits in the editor (BUG-1308). `coop.vote` prints "part list waived N (own outfitters M)".
* A guest-side gate on the host's build reads `Session::host_families` (the host's WELCOME); `peer_families` answers
  only on the host (BUG-1306, BUG-1282).
## The Cell kin test after its first lab run (2026-11-19, fix/w57-cellkin)
<a id="testing-cell-kin-units"></a>

`cell_kin_species` (`coop_cell_kin_species.py --editor`, BUG-1257, docs/re/cell.md#cell-kin-test-units), about 5 min:
* Distances are in widths of the game's visible box (`coop.pool kin` prints `box=`; 20 x 15 cell units at every
  level): apart 6 widths (120 units), "near" 1.75 widths (35 units). The first version took `5 / world scale` (0.0003
  at level 10) and found no kin near anybody.
* The guest's cell is the wizard premade `E219E5D2`; with `BAF1AD40` the guest's own cell editor never closes on Done.
* `coop.pool invulnfor 900` again after the guest's rebuild for its chosen cell (a knocked-out guest respawned next to
  the host in the middle of the checks).
* The kin are few and the game makes them only as tiles enter the populated range: each check samples every 3 s for
  up to 45 s (the host swims half a view width now and then); `coop.pool kin` prints each cell's host pool index
  (`key=`), so the test tells the kin made since the players parted from the ones made while they were together (the
  owner's mix: those may swim near the host afterwards and are exempt there; the guest's fresh area is checked strictly).
* Key frames `apart_kin_close` and `after_editor_kin_close` put each player next to its nearest own kin (the kin swim
  mostly off screen); every note ends with the kin on each screen at the shot.
## The captain screen without faults (space_captain, space_captain_none, 2026-11-18, fix/w55-captain)
<a id="testing-captain-items"></a>

BUG-0304 (GitHub #203), BUG-1278. Written without a lab run (owner rule 2026-11-18); the night run gives the run ids.
* `coop_space_captain.py` (suite `space_captain`, `space` fixture): first the adventure mission screen (`coop.captain
  open`, a Space UI whose badge was never clicked) and a real click on its Accept (control 0x075DD108 -> the captain
  panel mode 2 -> the items palette; probe `SporeCoop::CaptainItems_Palette` hits > 0), then the rank badge with a real
  click, then the BUG-0303 zoom-out. Both games must log no caught fault at all (before: one fault 0x5971D4 per
  opening was expected). Twin: `SPORE_FIX_OFF=game.captain_items` (the guest faults at 0x5971D4 after each route).
* `coop_space_captain_none.py`: the handled faults 0x5971D4 / 0xC02A14 are allowed only while `game.captain_items` /
  `game.captain_stats` is off (read from `coop.captain`: `items: none N fix=0|1 stats: skipped N fix=0|1`). Twin for
  BUG-1278: `SPORE_FIX_OFF=game.captain_stats` (0xC02A14 at the rank badge of captain 0).
* Not known before the night run: whether Accept on a mission screen opened without an adventure offer shows the
  captain panel or something else after the palette; what the screens show is in captain_mission.png /
  captain_accepted.png.

* Lab 2026-11-19 (lane 3): PASS 20261119-111406 (both tests 2x); FAIL twins 20261119-112022
  (`space_captain=game.captain_items`: 0x5971D4) and 20261119-112459 (`space_captain=game.captain_stats`: 0xC02A14;
  `space_captain_none=game.captain_portrait`: the crash at 0xA055B5).
* CORRECTION (2026-11-19): the first run 20261119-094350 failed in the tests: `coop.ui find "Accept"` / `"Decline"`
  return the captain panel's hidden copies first (and an always shown "Decline" at 68 9), so the shown mission screen
  was missed and, left open, kept the badge from opening the captain screen. `uifind.where(con, ctl)` finds a shown
  window by control id (the mission screen: Decline 0x075DD100, Accept 0x075DD108). Decline on this screen of no offer
  hides the Space UI behind the drive's message and the badge does nothing after it: both tests leave it by Accept and
  the panel's OK.
* CORRECTION (2026-11-19): BUG-1278's twin is `space_captain=game.captain_stats` (the fixture captain has no species
  profile in the guest's game: `stats: skipped` +3 per opening). Captain 0 reaches neither guarded fault, and
  space_captain_none allows no handled fault at all now (the old allowance for a guard that is off let its twin pass).

## Cell over a slow link: cell_slow_link and `coop.pool near` (2026-11-19, fix/w57-cellslow)
<a id="testing-cell-slow-link"></a>

* `cell_slow_link` (coop_cell_slow_link.py, SPORE_NET=lowband, BUG-1309): every 2 s for 40 s the host's live cells
  within 20 units of the guest's cell (`coop.pool nearkeys 20 <x> <y>` on the host) against the guest's own game's cells
  near it that mirror a host cell (`coop.pool nearkeys 22` on the guest, keyed by the host's index). Only the host cells
  near the guest in the samples before and after too count (a cell the population pass made a moment ago may still be
  on its way, one the cull took may leave the guest a moment before the host's list is read). PASS: from 8 s on at least 80 % in every sample but one, median 90 %. Twin `cell_slow_link_off`
  (cell.slow_link off): the guest keeps ~100 of the host's ~400 cells (25-45 % near it), must FAIL.
* `coop.pool nearkeys <r> [x y]` (named `near` until BUG-1330, 2026-11-20: that name shadowed BUG-1246's
  `coop.pool near <x> <y> <r>`, which evo_screens_cell_mate reads): a game's own live cells (no players' cells, no
  dying / dead ones) within r of a point (default its own cell) as `nearkeys n=<count> ...` and a `keys` line; a guest lists only the cells that mirror a host
  cell, by the host's index. `coop.pool pace` (host): each guest's paced Cell state (rate, cuts, raises, last loss,
  the round on its way).
* Pitfall: at level 1 the Cell screen shows only 2-15 cells, so the key frame `slow_link_cells` shows the difference
  only weakly; the numbers are the proof. A round at 512 kbit/s carries the nearest ~320 cells: a radius of 40 units
  (270-490 host cells at level 1) is more than the link carries in one round and was the wrong measure.
## The lab gates and own DNA per player (2026-11-19, fix/w57-dna)
<a id="testing-gates-own-dna"></a>

With own DNA per player (WP-D, BUG-1291, docs/06-testing.md#testing-dna-own) a guest's DNA differs from the host's on
purpose; the gates compared one shared total and failed every own-DNA test (lab 20261119-104136, -110020, -102828).
BUG-1310 teaches them the model "party income, own wallet" (switch `diag.own_dna`, off: every guest against the host's
DNA as before):

* The host exposes its record of each guest's wallet: the own trace line's `dna_own=<id>:<v>,...` (Creature, host,
  only guests that play their own wallet: an older mod, `all.shared_dna` on or creature.mode host list none), the
  `st wallet id=<guest> dna=<f> spent=<n>` rows of `coop.wstate` (Creature: the budget; Cell: the spent count) and the
  sync-check's digest (the host compares that guest's `dna` total with the wallet, written `own dna: host <record>,
  guest <game>`). Every game's own line in Creature has `bar=` (cPlayer +0x10F0), the digest a `bar` total.
* What is compared: a listed guest's game DNA against the host's record (monitor `totals`, detector
  `Creature:state:dna_own`, Cell `Cell:state:dna_spent_own`, sync-check `own dna`) and its evolution bar against the
  host's (monitor `bar:`, sync-check `bar`, detector `goal_progress` as before): the bar stays the party's. A guest the
  host does not list is compared with the host's DNA, and its bar is not compared by the monitor / the sync-check
  (an older guest's bar is not the party's).
* The values are the game's on the guest's side; the host's side is the mod's record by necessity (the wallet lives
  only there): a guest that shows the host's DNA while its wallet differs fails, and so does a wallet that drifts from
  what the guest's game shows.
* Proofs: tools/tests/gates_selftest.py (monitor), tools/tests/tools_selftest.py (detector), test_diag_own_dna in
  tests/net_tests.cpp (sync-check); the twin `dna_own_gates_off` (`SPORE_FIX_OFF=diag.own_dna`) fails on the gates as
  the night of 20261119 did.
* BUG-1311 (`dna_own_host_editor`, twin `dna_own_host_editor_off` = `creature.own_dna_edge` off): the host leaves its
  editor alone while the guest plays on; the guest's game log must have no shared total (`dna: a -> b cause=`, own
  totals say `dna: own a -> b`) and its bar must stay the party's. `coop.dna own` prints `edge=` (the switch) and
  `strays=` (totals of the host's DNA sent to an own-wallet guest at a mode edge: counted with the switch off).
* BUG-1327 (fixed 2026-11-19: the games of a lane share the PID namespace of its wineserver, docs/06-testing.md#testing-lane-pid-namespace): in civ_late_arrival the guest's second exit (SIGKILL or its own WM_CLOSE exit alike) leaves the
  host's game without its wineserver: the host's log stops, its console refuses, a new wineserver of the lane's bottle
  starts with the guest's relaunch. The test dies in wait_guest_in at its last step (a third join); every check before
  it is valid.
* A guest may buy vehicles only in its own city: a test that buys the vehicle of the guest's arrival vehicle editor
  picks (or captures) an NPC city whose land design id is that editor's (`coop.civ owndesign did <city> 0`), not the
  shared capital (civ_own_arrival, line_stages --civ-editors).

## The Civ look checks: baked citizens, vehicles without a culture design, design keys in saves (2026-11-19, fix/w57-civlook)
<a id="testing-civ-look"></a>

* BUG-1321: `coop.civ citizens` rows end with `baked=` (the game's own bake state of that species' model,
  Editors::IBakeManager, docs/re/creations.md#creations-model-bake; 0 = the citizens are drawn white) and the line rows
  too. `coop_civ_own_species.check_paint` asserts it on both games right after the guest's city took the guest's
  species (civ_own_species and line_stages). civ_own_species (now cold) writes a fresh copy of one guest creature (id
  0x29F0xxxx, its metadata times moved) into the guest's My Creations before the games start and uses it as the Civ
  outfit: its line key is new in every run, so no lane's graphics cache has baked it (a cache keeps a bake: the twin
  passed on games that had baked 7B635F66 before, lab 20261119-140235). Twin `civ_own_species_bake_off`
  (`civ.own_species_bake` off: no bake asked, the city answers at once) must FAIL at the bake check.
* BUG-1274: line_stages buys the guest's vehicle in a captured city whose specialty the culture has no vehicle design
  for (+0xC4 {0,0,0}); twin `line_stages_nodesign_off` (`civ.own_designs_nodesign` off) must FAIL at "the guest's
  vehicle is of the guest's design". civ_own_designs prints the bytes around every key of ours its save parse finds
  (`key_context`): an event of the main stream 0x01897C18 held `{0x24682294, key, 0x40646200}` (lab 20261119-141949).
## The end of Tribe with another cinematic at the graduation (2026-11-19, fix/w57-crashes)
<a id="testing-tribe-city-hall-race"></a>

BUG-1325, `tribe_city_hall_race` (coop_tribe_city_hall_race.py, tribe fixture, ~14 min): `coop.tribe gradcine
TRG_TotemPole_Conquer` makes the host's game start that cinematic right before its next TribeStage_Graduate (the race of
lab 20261119-120449, where the first NPC tribe's TRG_PRE_FirstTribeAppears played then), then the end of Tribe the
players' way with tribe_civ's steps. A host that stands in Tribe 75 s after the City Hall editor with the advance button
up clicks it again, as a stuck player would. Checked: the game's request after the City Hall editor is a vehicle editor
(`coop.vote tribeend`: last editor), both games reach Civ, no fault. Twins: `tribe_city_hall_race_off`
(`coop.vote tribeend`: last editor; on the 0.7.15 line, which has no `coop.vote tribeend` (BUG-1280), the votes
after an advance in their order: the first is the City Hall's, a later one a vehicle editor's), both games reach Civ,
no fault. Twins: `tribe_city_hall_race_off`
(tribe.city_hall_cinematic off: no vehicle editor; the second graduation survives through game.destroy_null) and
`tribe_city_hall_race_crash` (both off: the fault of the run above). `coop.tribe graduation` prints the hook's counts.

## Shots whose shooter or target is no listed object (2026-11-19, fix/w57-crashes)
<a id="testing-civ-shot-objects"></a>

BUG-1322, `civ_shot_objects` (coop_civ_influence.py --case shotobjs, civ_npc fixture, warm, ~5 min): two religious
BUG-1322, `civ_shot_objects` (coop_civ_influence.py --case shotobjs; on the 0.7.15 line coop_civ_shot_objects.py,
fix/w58-hotfix; civ_npc fixture, warm, ~5 min): two religious
vehicles (spawned with `force`, put on the ground at the nearest NPC city) preach for 45 s; `coop.civ shotobjs` prints
the shooters and targets of the host's observed shots that were no listed object (evidence, not a check). Then
`coop.civ shotprobe` hands the shot observer one shot of a listed host vehicle at a fake target whose preceding dword is
the exe's base (its +0xC is 0x0000FFFF): checked that it is taken as a target the guests cannot find (kind 2) and the host
has no fault. Twin `civ_shot_objects_off` (civ.shot_target_listed off): the observer calls into it, the host faults.

## The games of a lane share the PID namespace of its wineserver (2026-11-19, fix/w58-wineserver)
<a id="testing-lane-pid-namespace"></a>

BUG-1327: in civ_late_arrival the guest's second exit (SIGKILL or its own WM_CLOSE exit alike) left the host's game
without its wineserver. Cause (✔ runtime, lane 3, 2026-11-19, without the mod's editors: two plain kill and restart
cycles of the guest's game reproduce it):

* Every `spore.sh run` is a flatpak launch: an outer bwrap in the host namespace and an inner bwrap that is PID 1 of a
  new PID namespace. The lane's wineserver (and services.exe, explorer.exe, rpcss.exe ...) lives in the namespace of
  the launch that started it: the guest's first game (twoinst.start starts the guest first). Its inner bwrap outlives
  the killed game (it reaps until its last child, the wineserver, is gone), so the first kill is harmless.
* The wineserver keeps each game's unix pid as the game sees it in ITS namespace: a fresh sandbox numbers its
  processes the same way (the host's game and the guest's game were both pid 49 of their own namespaces, the
  wineserver pid 47 of the first one). At the exit of the restarted guest (a sandbox of its own) the wineserver sent
  `kill(47, SIGKILL)`, a pid of the restarted sandbox, which in its own namespace is the wineserver itself (gdb with
  `catch syscall kill` on the wineserver: `kill(49, 0)`, `kill(47, 0)`, `kill(45, 0)`, then `kill(47, 9)`, "Program
  terminated with signal SIGKILL"). The host's game runs on without a server: log still, console refused; the next
  launch starts a new wineserver.
* Fix: `spore.sh run` starts a game of a lane whose wineserver runs inside that wineserver's PID namespace
  (`flatpak run --parent-pid=<wineserver> --parent-share-pids`; `spore.sh wineserver` prints the lane's wineserver,
  the one whose WINEPREFIX is the lane's bottle). The first game of a lane makes the namespace as before. Every game
  of a lane then has its real pid in the wineserver's eyes. `SPORE_SHARE_PIDS=0`: a sandbox of its own (the old way).
  `spore.sh kill` is unchanged (the joined launches are bwrap trees of the lane like before).
* Self-check: `lane_guest_restart` (tools/tests/lane_guest_restart.py, about 70 s): the guest, then the host; three
  times the guest's game SIGKILLed and started again: the host's console answers, the wineserver is the one it was,
  every game in its namespace. Twin `lane_guest_restart_off` (`SPORE_SHARE_PIDS=0`) FAILs at the namespace checks and
  from the second kill on at the host's console and the wineserver (lab 20261119-165314).
* Any test that restarts one game of a lane while the other plays on (restart_guest of coop_late_species and others,
  rejoin tests that end a game) had the same trap; it struck only when the numbers met (the second restart in a row).
## The save-slot key scan of the own-species tests (2026-11-19, fix/w58-savestrip2)
<a id="testing-save-key-scan"></a>

BUG-1326. `keys_in_slot(folder, instances, own_ids=None)` (coop_tribe_own_species.py; tribe_own_species,
tribe_own_outfitter, own_editor_drop) answers which files of a save slot name a key of the guest's:
* Every DBPF file is read record by record (index + unpacked data, `part_substitutes.entries / read`); other files
  are searched as raw bytes. The first version searched each file's raw bytes: it matched the instance ids of the
  host's own new planet scripts in the index of lastSave.pld / PlanetScripts.pld (and planet records in
  planetRecords.pkp / .pkt), which the game gives out from a clock-seeded counter, the same ids on two games started
  in the same second as a guest's new creation (docs/re/creations.md#creations-id-counter), and it could miss a key
  inside a compressed record.
* A shared key (0x7B line, 0x7C copy) counts wherever it is. A raw instance counts in a record's data, and in an index
  entry of a creation type (the creation itself as a resource of the slot), except where it is the id of one of the
  host's own resources of this slot (its index, a type that is no creation) and no creation type stands within 8 bytes
  of it (a key has its type beside the instance in every layout seen: {instance, type, group}, {type, instance,
  group}, the stream's big-endian group, type, instance). `own_ids` collects those instances; the tests print them.
* `savekeys_selftest.py` (make test, unit-lab) checks the rule on synthetic slots (the host's id is not counted; the
  line key in a compressed record, the raw key beside its type, a raw instance no host id explains and the creation as
  a resource are found). Twin `tribe_own_outfitter_keys_off` (SPORE_FIX_OFF=savestrip.keys) must FAIL at the save check
  (the members' line key in the .spo): the scan still catches a real key.

## The faults of a game a test kills (2026-11-19, fix/w58-assignnames)
<a id="testing-killed-faults"></a>

BUG-1329: civ_late_arrival restarts the guest's game twice; its fault check (`Checks.faults`) asked only the games alive
at the end and the lab kept only the last instance's log, so the access violation of the second instance (every run)
was never counted. Since then `twoinst.start()` sets `lane.on_kill`: before a kill through `lane.sh('kill')` or
`coop_creature_desync.kill_game` each instance's `exc` is read (`twoinst.KILLED`), after it its log is copied to the
run folder as `<test>.<who>.killed<N>.game.log`; `Checks.faults()` prints `<who> (killed instance N) faults: ...` and
judges it like a live game (the lab's "faults in the log" sees the line too). An instance that did not answer before
its kill is only noted. Kills before `start()` (a test's own cleanup of the lane) and direct `spore.sh kill` calls are
not covered. `SPORE_KILLED_FAULTS=0`: the old way. The log gates still read only the last instance's log.
## An editor without a creation key in a profile with a list under key 0 (0.7.15 line, 2026-11-19, fix/w59-hotfix)
<a id="testing-creation-props-key0-0715"></a>

BUG-1328 (docs/re/creations.md#creations-props-key0), the 0.7.15 line's form of rel/0.7.16's `creation_props_key0`.
* `coop_creation_props_key0.py` (suite `creation_props_key0`, `tribe` fixture, about 12 min): the host's game gets a
  creation property list under key 0 the way "Name Your Captain" writes it when the species copy fails
  (`coop.creationprops plant Breer`: it reaches the lane profile's Pollination.package at once), then the end of Tribe
  the players' way (coop_tribe_civ.py's advance button, card, caption, votes). In the game's own City Hall and vehicle
  editors: three parts, "done" without a name, and the name panel must show its name field 0xC7CEB1BD and the dice
  0x0552C901 (`uifind.where`: shown through visible parents); key frames `cityhall_name_panel` /
  `vehicle_name_panel`; then the dice and "done" must leave each editor, and the host's game must reach Civ. The test
  ends with `coop.creationprops remove` (deleted from Pollination.package, flushed): the lane profile as before.
* Twin `creation_props_key0_off` (`SPORE_FIX_OFF=game.creation_props_key0`): no field, no dice in the City Hall editor,
  which the end of Tribe cannot leave: FAIL there (the test stops; the lab kills the games).
* A lane whose profile already has such a list (space_captain_none names a captain whose species cannot be copied; see
  the RE section) passes the other end-of-Tribe tests only with the fix on; a profile can be checked by the .prop
  records of its Pollination.package (a clean profile has none).

## The memory gate's reservation and the creature test's own DNA (2026-11-20, fix/w59-tests)
<a id="testing-lab-mem-reserve"></a>

* **Reservation** (BUG-1332, tools/lab.py `MemGate`, [lab memory](#testing-lab-memory)): a test that has waited for
  memory `SPORE_LAB_MEM_RESERVE` seconds (300; 0 = off, the old gate) has the right of way: no other test of the run
  starts on any lane until it fits; several such tests start in the order they began to wait. The log says
  `(memory: <test> has waited N s: no other test starts until it fits, BUG-1332)` and, for each test held back that
  would fit, `(memory: <test> would fit but waits: <test> waits since N s and starts first)`. A test held back only by
  the reservation never fails as "not started"; the waiting test itself still fails after `SPORE_LAB_MEM_WAIT` with
  nothing of the run running. Why: in the 0.7.16 final check (lab 20261119-214823) lanes 5 and 7 began with a 4-game
  campaign (4 GB) and waited 5.4 h and 6.0 h while the four other lanes kept starting 2-game tests into the room the
  campaign needed (16-18 GB available, a new test every few minutes kept `pending` up). Worst case now: the other
  lanes stand still until the ramp of the tests started last runs out (`MEM_RAMP`, 15 min). Self-test:
  `lab_selftest.py --case mem_cases` (`mem_reserve`, twin with the reservation 0: the 2-game test passes the campaign).
* **creature (coop_two_instances.py), M3** (BUG-1331): own DNA per player is the default since 0.7.16 (BUG-1291), so
  the old check "the guest's DNA equals the host's after a gain" asserted the shared pool. Now: the host gains 4, the
  guest spends 4 of its own, the guest gains 5: each game's own DNA (`coop.dna bar`) rises by 5, the guest keeps its
  difference, the bars are equal; then `all.shared_dna` forced on: the guest's DNA becomes the host's and a gain
  raises both alike. The test now starts without the per-player store and settings of an earlier test of the lane
  (`twoinst.forget_store`, `forget_settings`): the guest's wallet of 250 in the failed run came from that store.
  Twin: `SPORE_FIX_OFF=creature.own_dna` (one pool: the guest's spend comes off the host's DNA too).
## Cell -> Creature arrival vote and the Cell kin tests after the 0.7.16 final check (2026-11-20, fix/w59-cell)
<a id="testing-arrival-vote-kin"></a>

* leave_avatar_cell, legless_guest, parts_transition expect the first Creature editor's vote to wait for the guest
  ("its first editor waits for the vote", then "the guest follows" in Creature with an avatar within 120 s). Since
  BUG-1245 (0.7.15.2) that vote ended at once in every switch (`1 player(s) on their way ... not waited for`) and the
  guest's own arrival editor (BUG-1240) took the guest out of Creature before the check came. BUG-1336
  (`core.arrival_wait`) waits again for a quick arrival; twin `leave_avatar_cell_wait_off` must FAIL. `coop.vote`
  prints "arrival votes that waited for a guest arriving quickly N"; the host's log `N player(s) arriving in the
  Creature stage: waited for (BUG-1336)`.
* choice_world: the guest is in its own Cell editor while the host switches, so the vote never waits for it
  (BUG-1239) and its own first Creature editor opens after its arrival (BUG-1240); the test now leaves that editor
  with the red cross (no edit: no confirmation) before its 45 s of samples.
* cell_own_level10 allows the cells the partners play now (`coop.pool kin 0`, `kin player <id> cell=`): BUG-1257 kin.
  The cell a following guest leaves is not allowed (BUG-1333); twin `cell_own_level10_follow_off` fails only when the
  host's rebuild populates near the guest's puppet (the first change of 20261119-214823 did, the second did not).
* cell_kin_species: the guest alone at level 10 is often knocked out in its fresh area despite `coop.pool invulnfor`
  (9 of 15 runs had a knockout) and respawns next to the host; a sampling of "apart" that finds the guest within half
  the apart distance of the host stops, the players are parted again (at most twice), the last try is checked
  (BUG-1334). Pitfall: `coop.pool invulnfor` is clamped to 120 s, and a respawn sets 3 s.
## A hand bone past the member's body: tribe_hand_bone (2026-11-20, fix/w59-tribe)
<a id="testing-tribe-hand-bone"></a>

BUG-1335 (docs/re/tribe.md#tribe-hand-bone). `tools/tests/coop_tribe_hand_bone.py`, tribe fixture, ~4 min cold.
* Step 2 (`coop.tribe hand_race` on the guest) is evidence, not a check: it prints the new member's hand bone and its
  body's bone count in the frame it is made and made chief. Step 3 (`coop.tribe hand_plant <chief>`) makes the fault's
  state on purpose: the hand bone set 0x4000 past the body's bones for one SetHandheldItem call, then put back (also
  by the next tick when the call faulted and unwound past the command).
* Twin `tribe_hand_bone_off` (`SPORE_FIX_OFF=creature.fx_bone`): the planted call faults the guest in CreateEffect
  (+0x143 reading the far bone, or +0x146 like the lab's when that memory is mapped): FAIL by the faults check.
* Unit: tests/tribe_tests.cpp `hand_bone` (bone_rules::check), FAILS with `--nofix` (the game's only check, bone != -1).

## away_stages and the sync-check during a faked host state (2026-11-20, fix/w59-tribe)
<a id="testing-away-stages-override"></a>

BUG-1338. `coop.hoststate mode <hex> <s>` makes a game's player states report another mode while the game stays where it
is. A partner hides that player as the reported mode says (the menu: hidden), so a sync-check in that window found the
player's own creature on its game and none on the partner's (`p: 1 missing on the guest (p0)`, a gate FAIL of a test
that passed). `diag.override_out`: the player's own row is left out of the compare while its override runs (the digest's
`out` list). away_stages asks for one check inside its "menu" window (`coop.diag sync now`) and needs no difference;
twin `away_stages_override_off`.

## The sync-check and a guest whose game stands (2026-11-20, fix/w59-tribe)
<a id="testing-sync-guest-stands"></a>

BUG-1339. A guest in its pause menu (or a planner, or waiting for the host) runs no world: a city the host founds
meanwhile and that city's vehicles come there only when it goes on (BUG-0335). The campaign's own compare and census
skipped such a guest since BUG-0289 / BUG-0404; the mod's in-game sync-check (the lab's sync-check gate) did not and
reported `v: N missing on the guest` (campaign_tc2, 20261119-214823: Carol paused 4.5 min). `diag.guest_stands`: the
guest's digest carries a `stands` byte, the host does not compare it then (`stands_skipped=` in `coop.diag sync`).
The campaign logs a guest that stood a minute (`<name> stands N s: busy ..., pause menu 0|1, pauses: ...`) and closes a
pause menu still up after 90 s.

## A killed game can keep its console port for seconds (2026-11-20, fix/w60-misc)
<a id="testing-ports-after-kill"></a>

BUG-1359. In the 0.7.16 final check (20261120-041304, lane 4) a cold start booted the host 5 s after the previous test's
host was killed; the new game logged `console: cannot listen on 127.0.0.1:47806 (err 10013)` and the start's `ping`
reached the old listener, which answered an empty line (JSONDecodeError in `wait_up`). `twoinst.lane_down()` now also
waits until neither console port of the lane (47800 + instance - 1) has a listener, at most 20 s (a note in the log when
it waited), and `wait_up()` takes a reply that is not JSON as "not up yet". A game log with `cannot listen` means the
test talked to another process on that port: its result says nothing.
## DNA tests: the gain, not the total, with own DNA (2026-11-20, fix/w60-dna)
<a id="testing-dna-gain"></a>

BUG-1340. With own DNA per player (the 0.7.16 default) a guest's DNA may differ from the host's: its own spends, or a
wallet kept over the lane's warm reset (docs/re/creature.md#creature-own-dna-frame). `dna_mode.party_gain(ck, shared,
read_guest, h0, h1, g0, what)` is the one check for "the party's gain reached the guest": shared pool, the host's
total; own DNA, the guest's own DNA grew by the host's gain (waited up to 4 s). Used by coop_dna_away.py, coop_team.py,
coop_dna_notice.py; coop_dna_resend.py compares with the guest's settled own total. Suite variants with `--shared`:
dna_away_shared, dna_resend_shared, dna_notice_shared. A guest's own log line is `dna: own a -> b, bar x -> party y
cause=c` (coop_dna_notice.py LEDGER reads both forms).

## Final check 0.7.16: waits instead of single reads (2026-11-20, fix/w60-dna)
<a id="testing-final-0716-waits"></a>

* creature_kills (BUG-1348): after a warm reset the guest's NPC mirrors come a moment after the settle: wait for them.
* creature_social_prompts (BUG-1350): a social game fails at the end of its prompt list, not at a wrong answer: answer
  every prompt until the host counts the fail.
* social_sing (BUG-1346): at 10 fps a camera drag is ~17 game frames: `wait.frames` after it and a still target
  before a click; a walk's start clip 04866D8E belongs to its loop 04866DAB; the host cannot start a social game with a
  puppet (BUG-1241, BUG-1250), so social_sing_partner judges the guest's side without a song.
* tag_camera (BUG-1352): a close creature's shaded back is not `red` (r > 140): `body()` bridges it.
* tag_cinematic (BUG-1353): a guest's CRG_ClaimNest often ignores Enter: EndCinematic ends it, else INCONCLUSIVE.

## Multi-player chaos: editors and the rejoin's world share (2026-11-20, fix/w61-multi)
<a id="testing-multi-settled"></a>

* coop_multi.py counts a guest as back only when it is `settled()`: the host sees it `together`, owes it no world
  (`world_due <id> 0` in the host's `coop.status`, a test line since BUG-1368: a share due, saved, sent or not yet
  acknowledged; `share for <id>` / `sending world to <id>` on older builds), the guest's own game receives no world and
  has its avatar, on 3 polls in a row. The host shares its world with every joiner, also with a guest that rejoined
  into the world it still had: that guest is `together` at once and reloads seconds later (multi4_tribe_slow, lab
  20261120-133703: measured inside the reload, 0%). `--round-churn` (Bob rejoins before every round and must then
  stay for 15 s) with `MULTI_WAIT=together` (the old wait) is the twin `multi3_round_rejoin_oldwait`.
* The chaos bot's clicks can start a mating, and the host's own evolution editor opens at once (core.editor_now):
  in it the host has no avatar and no guest is `together`. Bot.leave_editors() makes every player leave its editor
  with "done" (multi3, lab 20261120-133703, BUG-1367); coop_multi calls it on every poll of its waits.
* coop_session_report.py: SESSION.txt names every game's version (B6); a four-part version between releases
  (`coop 0.7.15.5`) is not a network address (BUG-1370).
## Random content preconditions and two never-true fixcheck claims (2026-11-20, fix/w61-creature-d)
<a id="testing-fixcheck-nan-claims"></a>

* `coop.ufoplant [n]` (BUG-1363, host): the next n ship models the game asks for (UfoGfx SetModel, the BUG-0546 guard's
  hook) get the key 0BAD0546/476A98C7/40656200 that no game has, before the guard decides: the guard and the game's
  SetModel then work as on a Sporepedia-cache ship whose model is missing (BUG-0546 / BUG-0686). `0` disarms;
  `coop.status` says `ship model keys planted N (armed M)`. creature_ufo_nomodel plants from its 4th UFO visit,
  space_npc_model on its 3rd arrival, each only after the game's own picks brought no such ship (the case was random:
  INCONCLUSIVE 3 runs in a row, final check 20261120-133703); the log says "natural" or "planted".
  CORRECTION (2026-11-21, fix/w62-flake-tcs): space_npc_model now plants its 2nd arrival and stays at the star until
  `ship model keys planted` > 0 (at most 180 s, BUG-1391): the empire's ships at its star ask for their models at the
  first arrival only (every natural case came ~2 s after it, no revisit ever had one); a revisit asks only for ships
  that come later (21 s / 56 s after it in lab 20261121-003202), so the old fixed wait left before them (solo: SKIP).
* `lab.py fixcheck` CONTRADICTED net_nan / game.finite_pose and npc_nan_vel / game.finite_vel (BUG-1364): their twins
  only ever passed (BUG-0614 and BUG-0894 are no-fail-run: the game's puppet and proxy driving tolerate the NaN states),
  so the claims were corrected as leave_avatar's (2026-11-01): the suite comments name the PASS runs with the switch off.
  The switch column of the C2 table above ([testing-c2-creature-0713](#testing-c2-creature-0713)) for npc_nan_vel is
  therefore no FAIL twin: CORRECTION (2026-11-20, fix/w61-creature-d).
## The game's own stage-entry black in the screen checks (2026-11-20, fix/w61-creature-b)
<a id="testing-stage-entry-black"></a>

BUG-1378. `coop_evo_screens.py` shoots both screens every 2 s and fails a black run of 20 s (`BLACK_LIMIT`, BUG-1239 /
BUG-1240). A guest that loads the host's world then stands black in the game's own stage-entry pause (BUG-0313: its time
paused until every creature model is baked): 4-14 s at 60 fps, 12-22 s at 10 fps (11 runs of evo_screens_switch_lowfps),
so the 10 fps variant failed on the game's load in some runs. The guest's `Screens(entry=True)` also reads coop.status
per shot (`busy:` paused, the mod's host-busy `wait=`): a black run that starts in a load mode (Loading, LoadGame,
GalaxyGameEntry) or right after one and goes on while the game's time stands by itself is shown as `entry` and checked
against `ENTRY_LIMIT` (45 s) on its own; every other black run (the vote's hold, the mod's wait, a black that is not
paused) still counts against the 20 s.
## Second final check 0.7.16: Cell test pitfalls (2026-11-20, fix/w61-cell)
<a id="testing-final2-0716-cell"></a>

* A cell's size across a level line: compare `target x world_scale` (both in one `coop.pool` read) once the world scale
  reached its target, not the raw target: at food 100 the world scale goes 0.5 -> 1.5 and every target is divided by
  the ratio (cell_sync, BUG-1381; docs/re/cell.md#cell-world-scale). A test that lands on the next level line by a few
  stray points of an idle cell meets that line.
* An idle cell eats plants of its pool (cell_away, cell_sync: +6 twice in the first seconds): count a meal from the
  total right before it (BUG-1382).
* A lethal bite: the host's cell stays (hp unchanged, its death animation) for more than 1 s before it is removed; wait
  for the host's answer, not a fixed second (cell_spin, BUG-1383).
* A new game's captions hold input AND the avatar's eat lock (+0x178, `coop.pool tokens` own_locks 0010) on every game
  at the same shared total: probes confirm them like the bots (cell_new_game, BUG-1384).
* new_stage_game.py waits for the galaxy menu intro (starts ~15.85 s after the menu, ~10 s long) before it clicks a
  planet slot, and tries the next slot after three misses (BUG-1385).
* monitor `hp` does not compare a partner line without the in-world flag (a guest reloading, hp 0/0): its own nearest
  line of the stage was the next session's (cell_rejoin_leave, BUG-1386). `tools/tests/monitor.py replay
  <test>.host.game.log <test>.guest.game.log` replays a run's two game logs (the violations, no console).
* A look made after a vote ran out is no look at the vote (evo_screens cell-eggs, BUG-1387).
* Twins of a race (cell_own_level10_follow_off, BUG-1333): list the state at the moment of the race too, and print the
  mod's counters so a passing twin shows whether the race window came at all.
## Second final check of 0.7.16: the Tribe and Civ triage (2026-11-20, fix/w61-civ)
<a id="testing-final2-tribe-civ-0716"></a>

Lab run 20261120-133703 (and the twins 20261120-130608); see [testing-lab-verdicts](#testing-lab-verdicts).
* Environment trouble (the lab's retry of a run whose game did not start) is read only from the harness's own lines
  (`labverdict.env_trouble`: a start wait's AssertionError, spore.sh / headless.sh, bwrap). Before, any "did not start"
  in the output counted, and the twin tribe_chief_still_retry_off printed it in its SPORE_FIX_OFF line (the switch's
  description): its two FAILs were retried until a PASS (BUG-1379). A switch's description may say anything now.
* civ_other_world --slow-join: `frame.limit 500` on the guest over its join puts WELCOME and the host's first money
  total into one guest frame (BUG-1371). A slow frame is the tool for "two messages in one frame" races.
* civ_preach_far: forced preachers die to the city's retaliation; the test puts their health back every second
  (`coop.civ vhp`), as civ_capture_credit does for its besiegers (BUG-1372).
* party_civ_trade: since BUG-0875 a host capture stays the host's; guests get their cities by `coop.civ buycity` on
  the guest (BUG-1373).
* The chaos bot's leave_editor drags three parts into an editor "done" does not leave (a 0.7.16 guest's new, empty
  design), as coop_civ_guest_editors does (BUG-1374).
* tribe_npc_form --species-late: `coop.tribe species_miss <n>` on the guest makes its next n copy tries of a host
  village read the species as missing (BUG-1375).
* tribe_caption_race: the conquest caption needs the village's mission; the guest's `coop.tribe act_obj 15` raid order
  makes it on the host (BUG-1068), `coop.tribe order` does not (BUG-1377).

## A test's save: ask until the game takes it, read only that save (2026-11-21, fix/w62-saves)
<a id="testing-save-taken"></a>

* The game drops a Save message for 1.5 s after the last save's box was confirmed (docs/re/creature.md#creature-save-dropped);
  since BUG-1365 the mod refuses such a save "for now" with its reason instead of answering "saved". A rejoin, a
  `creature.mode` change or any share saves the host's game, so a test's own save right after one of those is refused.
  Use `twoinst.save_taken(con, secs)` (asks again every 0.5 s, prints each new reason, returns the answer, the refusals
  and the time of the ask the game took), never one bare `coop.save` (BUG-1398).
* A check that reads "the newest save" of a profile reads an older save when the test's save was dropped or refused:
  first `twoinst.save_fresh(profile_dir, since)` (the newest planet file is newer than the request). civ_own_species
  read a save 14 s old and passed (lab 20261121-003202).
* `twoinst.session_restart` counts its save (`info['saved']`) only when the save was posted and the per-player store
  was written by it: species_line's quit save, 1.5 s after the rejoin's share save, had been lost in every run (store
  writes 2 -> 2) while the test passed on the share's save.
* `coop.save box` answers `saved_box=0` once the mod's own look (every 0.2 s outside the frame) saw the box closed: a save
  in the 0.2 s before that is refused with the older BUG-0846 reason, not the BUG-1365 one (BUG-1397).
* Knocking out the player tribe for a game over: `coop_tribe_gameover.knock_out(host)` (one blow a second, the leader
  last), never blows on every member back to back: two members falling in one behaviour tick give no game over at all
  (BUG-1337, BUG-1399).
## tribe_form_species: the update's call right after a form (2026-11-21, fix/w62-core)
<a id="testing-tribe-form-fresh"></a>

BUG-1392: the test writes the controller update's timer (0x157E940, float, counted down by game time) to 0 right after
its `coop.tribe form`, so the game's own FormTribe comes in the next frame, inside the second the mod keeps its
species-list answer. Without that the race (one fault at 0x406EFF) happened only when the game's second was shorter
than ours (lab 20261121-003202, 1 run of 10). Twin `tribe_form_species_fresh_off` must FAIL on the host's fault.

## diag_creature / diag_cell: the cost checks on a loaded machine (2026-11-21, fix/w62-core)
<a id="testing-diag-cost-load"></a>

BUG-1395: "one check costs under 1 ms" and "the diagnostics cost under 0.05 ms per frame" measure wall time of the
main thread. The same Creature check (22 objects) took 0.033-0.044 ms on an idle machine and 0.3-1.4 ms average (max up
to 5.7 ms) under the load of other lanes (load average 26-30 on 12 cores, BUG-1191; the third 0.7.16 final check,
20261121-003202). coop_diag.py prints the machine's load average and, at one per core or more, reports a cost over
its limit as INCONCLUSIVE instead of FAIL. A cost number for docs/REPORTING.md comes from an idle machine only.

## evo_screens_switch: the BUG-1376 twin needs a move over the gap (2026-11-21, fix/w62-core)
<a id="testing-lead-gap-twin"></a>

BUG-1396: the host's ~70 s caption stand alone does not show BUG-1376; the copies are off only when the host's game
moved its animals meanwhile, which happens in some runs only (lab 20261121-001418: nothing moved, the twin with
`drive.lead_gap` off passed). The test puts one host animal 12 m farther out with `coop.npctrack put` while the host's
game stands and checks its copy 8 s after the host goes on. A twin of a fix for "after a gap" must make the change
over the gap itself, not wait for the game to make one.
## Third final check of 0.7.16: Cell and Creature flakes (2026-11-21, fix/w62-flake-cc)
<a id="testing-flakes-0716-cc"></a>

* new_stage_game.py: the stage chooser can open later than 150 frames after the click; a second click on a slot near
  the ring's Space icon (slot 818 669, icon 798 646) then opens a Space wizard. `wait_chooser` polls up to 600 frames
  before the slot is clicked again (BUG-1389).
* cell_attack_anim: an idle herbivore cell eats a plant that drifts into its mouth (animation 0xB); `coop.pool anims`
  prints `own_eats`, the test keeps the samples around an own meal apart (BUG-1400, docs/re/cell.md#cell-eat-anim).
* cell_kin_species: a player can be knocked out at level 10 in spite of `coop.pool invulnfor` (BUG-1334); the host is
  sent to the guest's place only when it is up and must be there before the kin there are judged (BUG-1407).
* own_cell: the guest's own pool falls from ~170 to 0-25 cells and fills again 15-25 s later; the test prints the
  DestroyCell callers of each fall (`coop.pool orphans`), cause open (BUG-1408).
* nest_target_probe: the host drew the guest, hanging in its paused game 565 m away, 6.3 m lower (monitor `drawn`);
  the test prints both games' `coop.ground` under the guest, cause open (BUG-1410).
* puppet_jump: the death caption is answered until it is gone (one Enter could be lost: the game stayed dead and
  paused, BUG-1411).
* creature_sneak: the sneak look is compared only on a puppet the observer draws opaque before the sneak (BUG-1412).
## Space and defer_identity flakes of the third 0.7.16 final check (2026-11-21, fix/w62-flake-tcs)
<a id="testing-w62-flake-tcs"></a>

* Extra guests (`coop_multi.start_extra`: Party, campaigns, every 3-4 player test) now start without the records an
  earlier test left in their profiles (`forget_extra_records`: SporeCoop/holds, badges, settings, choices.ini,
  worlds.ini, Games-sporecoop-store / -backup), as the host and the first guest do. Before, the second Bob of
  party_space_names got its hold of the last run on that lane back (BUG-0679 record: 3 Anti-Matter Bombs) and the gift
  made 6 (BUG-1405). `SPORE_EXTRA_RESET_FIX=0`: only the saves go (the old start).
* `coop.npc reusehunt` flags `B<N>` (N creatures a tick once the target's chunk is free), `K` (misses kept from the free
  on), `M` (a target whose chunk merges backward ends at once). defer_identity hunts `xf40B4KM` over 1500 frames: one
  creature a frame destroyed at once until the free (what lets the game let go of the queued puppet), then BUG-1099's
  4 a frame kept (BUG-1406). Of the 16 rounds of the old hunt in 20261121-003202: 7 never freed in 900 frames, 4 freed
  1026-1295 frames after the destroy, 4 merged backward, 1 freed and missed.
* space_planet_citizens: its misses after BUG-1210 are bound copies of runners 2.7-4.3 m off; `space.citizen_lead`
  (BUG-1404) sends the kind every 0.25 s. The test's 3 m / 5 % limits are unchanged.

## Civ audit fixes of 0.7.16.1: save took, planner miss, solo deal (2026-11-22, fix/w63-civ)
<a id="testing-civ-audit-w63"></a>

* `civ_save_took` (coop_civ_save_took.py, civ_npc, warm, ~3 min, BUG-1416 / CIV-1): `coop.civ savekill on` (guest) makes
  the next save's end remove one taken mirror first, as a host snapshot of that frame would; `coop.civ civlists` now
  prints `unlisted=` (civ list entries the game's vehicle list no longer has, pointers only). Twin `civ_save_took_off`
  (SPORE_FIX_OFF=civ.save_took_listed, unsafe: the removed vehicle goes back): unlisted >= 1 or a fault.
* `civ_planner_miss` (coop_civ_planner_build.py --miss, civ_npc, warm, ~4 min, BUG-1417 / CIV-7): the house tile dropped
  on a taken plot; precondition `planner_out: adds=` of `coop.civ tables` went up (the planner's AddBuilding ran), else
  INCONCLUSIVE. Twin `civ_planner_miss_off` (SPORE_FIX_OFF=civ.planner_closed). A kept building now reaches the host at
  the planner's close, not at the drop (civ_planner_build waits 25 s for it).
* `civ_solo_deal` (coop_civ_solo_deal.py, civ_npc, ~6 min, BUG-1418 / CIV-6): the guest leaves, the host alone buys two
  NPC cities, `coop.civ claims forget <city>` (host, tests) drops one city's claim and capture / gift marks (a Civ save
  played without co-op), the guest joins again. Twin `civ_solo_deal_off` (SPORE_FIX_OFF=civ.solo_claims).
  `coop.civ tables` line `solo_claims: fix= unclaimed= adopt_fix= adopt_owned=`.
## Audit fixes of 0.7.16.1: test knobs for one-frame windows (2026-11-22, fix/w63-life)
<a id="testing-w63-life-knobs"></a>

Four audit items (BUG-1428, BUG-1431, BUG-1432, BUG-1433) are windows of a frame or two that a lab run does not hit
by chance. Their tests open the window with a host knob that stands for the real cause:

* `coop.npc gone <id> [secs]` (host, BUG-1428): the game removes NPC #id with its own DestroyInstance (no bookkeeping
  of the mod, `game::destroy_untracked`) and the host's NPC pass does not run for secs (at most 30), as in the host's
  editor or without an avatar: the host's tables still name the freed creature, the guest still has its proxy.
  `coop.npc` prints `msg_gone_refused=` (guests' hits / resyncs dropped for such an NPC). coop_creature_hit_gone.py.
* `coop.pool foodhold <secs>` (host, BUG-1431): the food queued for the next cell step (cell.food_in_step) waits up to
  2 s, as while the cell step stands (a pause); the 0.5 s totals go out as usual. coop_cell_food_ack.py reads the
  guest's food every ~0.1 s.
* `coop.pool cellhp c<idx> <hp>` (host, BUG-1432): a cell's hp, so the game's own Bite takes its lethal branch
  (BreakOrSwallow) at once; `coop.pool mate` prints `copy_refused=` and each copy's `hp=` / `dying=`.
  coop_cell_mate_copy.py.
* coop_cell_away.py `--guest-editor` (BUG-1433): the guest's own cell editor while the host is in the menu, by the
  real mating call and `coop.pool mate tp`; `--shared` in these tests runs them with all.shared_dna on.
* coop_tribe_owners_reload.py (BUG-1429, BUG-1430): the reload is the civ_owners_reload recipe (`coop.save`,
  `coop.menu`, `coop.load` of played_slot() with the guest in the session).

## World share: the guest's menu pass and co-op copies of 0.7.16.1 (2026-11-22, fix/w64-share)
<a id="testing-share-menu-pass"></a>

* `coop.worldfix menusettle <s>` (guest): the galaxy menu's settle before a queued load of a received world (default
  3 s). With 6 s the guest's pass from the stage to the load takes ~8 s, longer than the host's 5 s "left to the main
  menu" window: `share_menu_pass` (BUG-1435) rejoins the guest with it and counts the worlds the guest's game received
  and loaded (its log) and its galaxy menu passes (game.mode every second) over 150 s: one each. The twin
  `share_menu_pass_off` (`core.share_load_wait` off) sends the world again every round. The host's `coop.status` has
  `load_wait <id> <0|1> loads= timeouts= shares=` per guest.
* The guest's `coop.status` names the co-op copy its save database points to: `slot <path>: a copy of <host>'s world,
  made for <planet>[, your own save] (own marks N)`. `copy_slot_keep` (BUG-1434): the guest saves alone in its copy,
  rejoins, the host shares twice; the copy's planet file keeps its bytes (the second share used to replace it,
  `world.copy_own_save` off). `copy_slot_notice`: the host leaves, the guest hosts from the copy; its notification
  panel (`coop.notify` lists the visible toasts) says whose copy it is. win_tests `test_slot_own_progress` covers the
  slot rules (`win_unit.py --old-own` must FAIL it).
## Test fixes of the fourth 0.7.16 final check (2026-11-22, fix/w65-night)
<a id="testing-w65-night"></a>

* evo_screens_switch (all variants): the host's evolution caption does not end by itself, the test's Enter ends it
  (`confirm_captions()` in `good()`); it comes while the guest is still in its own editor or after it. `HostStand`
  (ticked by every wait after both editors) keeps the host's caption up until the BUG-1396 move is done and 10 s more,
  then confirms it and reads the copies 8 s after the host's game went on (BUG-1437). The move is a difference made on
  purpose: `LAB-MARK sync-force` from the move to those reads (BUG-1438). No host animal 3-25 m away in any caption
  stand is INCONCLUSIVE; no stand, or no guest copies of the host's near animals, stays a FAIL.
* monitor_plant: the guest spawns its proxies 1 s after its world changed (BUG-0842); after a warm reset the list can be
  empty; the test waits for a spawned proxy and checks that the proxies plant was issued (BUG-1439).
* tribe_village_cadian (`--map`): the host's game forms NPC tribe 1 about 60-65 s into Tribe and its stamps land on both
  games within 0.3 s; a map read (host's half, then guest's, ~75 s) across it compared the ground before the village
  with the ground after. The maps are read point by point on both games after `live stamp calls=` (`coop.terrain`)
  stood still 8 s on both, again when a count changed during the read; no still terrain in 240 s is a FAIL
  (BUG-1440).
* cell_kin_species: a knockout in the AI step respawns the host next to the guest; the host's place is taken before
  that step, the way back is measured from the guest's position, a place within 2 r of the guest is replaced by one
  `dist` away, and the kin there are sampled every 3 s for up to 45 s (BUG-1441).
* migration_probe and the other users of coop_migration.new_nest(): CreatureGame_NestHerdFor is called only while
  game.mode is Creature (the game function faults without a creature game: the probe crashed a guest reloading the
  host's world, BUG-1442).
* creature_air heals the guest with `coop.team hp` (there is no `coop.social hp`, BUG-1443); creature_aggression waits
  for the guest's mirrors before its pick (BUG-1444).
* civ_religion_state waits for the guest's meter too (it follows the follower map in the city's next update,
  BUG-1445); civ_mirror_lifetime does not count a new vehicle inside the 25 m bind-by-kind radius (BUG-1446);
  coop_mode clicks again while the host's Tribe / Civ marker is back at its start (BUG-1447); space_planner_miss prints
  what each unanswered click hit (BUG-1448).
* tribe_held_item: the grip check leaves out samples in which the host's member holds too (tribe.mirror_hold) and
  checks that the host's leader is still the host's member (BUG-1449, BUG-1450).
* defer_identity: CORRECTION (2026-11-23, BUG-1453) of the reuse hunt above: the frees 1026-1295 frames after the
  destroy were the cinematic's end (5-8 frames after the Enter that ends it), not a late free; a block the game lets go
  of during the cinematic is free 9-19 frames after the destroy. The hunt is 300 frames, up to 60 rounds in 9 minutes.
* space_planet_citizens cannot show space.citizen_lead (it reads mostly standing citizens); `--case runners` (suite
  space_planet_runners) compares only running host citizens at the guest's moment (host, guest, host dumps by serial);
  its limits are provisional until both arms are measured (BUG-1454).

## Test seams of the 0.7.17 audit items (2026-11-23, fix/w80-net)
<a id="testing-seams-w80"></a>

* `coop.store hold` (host): the per-player store is closed until the next save opens it (as before a world has its
  name): `tribe_owners_reload_fresh` (BUG-1499).
* `coop.space keptkey other on` before a join in `twoinst.session_restart(before_join=...)`: the guest comes as another
  game under the same name (a new install); `tribe_owners_adopt` then checks `coop.store adopt` in Tribe (BUG-1500).
* `coop.join 127.0.0.1:99999`: a join that fails at once (the port does not parse), for `dna_own_rejoin_failed`
  (BUG-1498).
* `coop.worldfix failpeer <id>`: the next share to that peer fails once (not as planet-missing, no retry for a
  `coop.worldfix queue` share): `tribe_reload_any`, three players (BUG-1505).
* `coop.uistate fullscreen 1|0|auto`: what "the game fills the screen" answers for Report a problem (the lab plays
  windowed): `report_fullscreen` (BUG-1528).
* `coop.diag pausemark 1|0`: the window-state poll takes the game window as unfocused; with `coop.stalltest 4` (a
  4 s stop; the keepalive's line comes after 3 s) it makes a `perf: pause`: `perf_pause` (BUG-1529, hitch gate off:
  the test makes hitches on purpose). In the lab's background mode the hooked GetForegroundWindow returns the game
  window, so real stops in the lab stay hitches.
* `crash.test zipfail2`: a thread crash whose second report archive takes the first one's second and fails while it is
  written: `kit_crash --case zipfail2` (BUG-1521; `--old` switches `kit.fix reportzip` off).
## World share of one planet, Continue, the quit and the Creature switch (2026-11-23, fix/w75-share)
<a id="testing-share-one-planet"></a>

* `copy_slot_planets` (BUG-1434, 0.7.17): two extra planet files (byte copies of the played planet's save named
  `Oldworld.spo` / `Ancient.spo`) go into the host's slot before `coop.share`; the guest's new copy must hold the played
  planet and the galaxy's files only. The extra files are removed at the end (a warm reuse sees the fixture). Then the
  role swap: both leave, the guest goes to its galaxy menu (`coop.menuhover list`: the menu's entries with name, has a
  save, shown, save state, tech level), hosts, and the co-op window's share button reads `Continue <planet>` (13
  characters of the name at most); a real click loads it; the old host joins and loads the same planet (`coop.avatar`
  names the planet file). Twins: `copy_slot_planets_off` (`world.share_planet`: the copy holds all three planets) and
  `copy_slot_continue_off` (`world.continue_coop`: no Continue button). Host `coop.status`: `shares of the played planet
  alone N, other planets left out M`; guest `coop.status`: `slot ...: a copy of ..., old planets K` and `continue: <planet>
  in GameN (<host>'s world), loads N`; `coop.continue [go]` is the button's console twin.
* `cell_quit_switch` (BUG-1436): Cell fixture, the host alone; `coop.cellswitch quit` posts the mod's quit to the galaxy
  menu and calls the game's Cell -> Creature switch (through the mod's hook) right after the game handled the quit;
  `coop.cellswitch` alone calls it at once. PASS: the galaxy menu, never Creature, no crash for 20 s. The twin
  `cell_quit_switch_off` (`world.quit_no_switch`) is the report's hypothesis: if it passes too, the trigger was another
  one.
## Motion tests of 0.7.17 WP-F1 (2026-11-23, fix/w76-motion)
<a id="testing-w76-motion"></a>

* `coop.npctrack walksp V` (tests, a twoinst KNOB): every NPC proxy as if its host NPC's last reported walk ran at V m/s
  (px.walk_sp). `npc_walk_novel_stale` seeds 0.35 m/s after `novel 1` (BUG-1360's lab case at will); its twin
  `npc_walk_novel_stale_gait_off` (npc.walk_gait off) fails the walk gait check every run, `npc_walk_novel_gait_off`
  (the plain case) only when the proxies' first seconds left a slow walk speed (run it with --repeat 4).
* `tribe_walk_player_lead_cap_off` (drive.lead_cap off, BUG-1235): the raw lead's catch-up frames of 0.86-0.93 m; the
  case needs a late walk start of the player network, so the twin fails in most runs, not all (--repeat 3).
* `npc_frozen_thaw_lead_gap_off` (drive.lead_gap off, BUG-1234 / BUG-1376) and `social_sing_bhv_off`
  (creature.avatar_bhv_anims off, BUG-1244): the FAIL halves of their tickets.
* npc_nest_backoff (BUG-1530): its preconditions (NPCs at a nest, the roar backs them off, one inside the host's mound,
  on the guest's screen) end the test INCONCLUSIVE, not FAIL; only the drawn-inside and the 4 m follow checks fail it.

## The revive tests (2026-11-23, feat/w71-revive)
<a id="testing-revive"></a>

BUG-1472 (WP-R1 of 0.7.17, [gameplay-revive](03-gameplay.md#gameplay-revive)). `tools/tests/coop_creature_revive.py`,
creature fixture, one case per suite entry (all written by day, first run at night):

| Entry | What | Twin (must FAIL) |
|---|---|---|
| `creature_revive` | a real NPC bite downs the guest (a host NPC provoked with `coop.npc hit`, the guest held one bite from death, the host 30 m away so the pack rescue does not take it): game health 1 and no dead flag on the guest, the host's puppet of it alive; 6 s of bites and `coop.team hit 50` not dealt; `coop.save` on the host refused; the host walks next to it: 40 % on both games | `creature_revive_setting_off` (`--setting off`: the bite kills), `creature_revive_hold_off` (`SPORE_FIX_OFF=creature.revive_hold`: the next bite kills) |
| `creature_revive_price_wallet` / `_progress` / `_shared` | nobody comes: after 60 s the game's dead flag, the caption, the respawn away from where it fell; the game's DNA on both games: own wallet the guest -10 %, the host the same; shared both -10 %; own progress the guest's DNA stays, `coop.progress` debt = 10 %, its next `coop.dna add 30` raises its DNA by 30 - debt | `creature_revive_debt_off` (`SPORE_FIX_OFF=creature.revive_debt --case price --dna wallet`: the host pays) |
| `creature_revive_first_line` | the host 4 m away: the first lethal hit is the pack rescue (40 %), the second within the minute downs (1 health), the host there revives it | - |
| `creature_revive_wipe` | both down 30 m apart: both dead flags within 12 s, both respawn | - |
| `creature_revive_paths` | the downed guest put 40 m up: held at 1 health where it fell; put into deep water (`deep_point` of coop_creature_sea_monster.py): held, or the game's own death closed the host's window | - |
| `creature_revive_old` | the guest as a 0.7.16.1 peer (`coop.manifest plant creature 1 2`): its lethal hit kills at once, no window on the host | - |

Seams: `coop.revive` (the own creature's game_hp / game_dead, the window, the last price; `down`: a lethal hit through
the damage filter; `giveup`: as holding G). `coop_creature_respawn.py` gives up after its second lethal hit (it downs
the creature now). Night run (4 lanes, about 1 h with the twins): `SPORE_DETECTOR=20 python3 tools/lab.py run
creature_revive,creature_revive_price_wallet,creature_revive_price_progress,creature_revive_price_shared,creature_revive_first_line,creature_revive_wipe,creature_revive_paths,creature_revive_old,creature_respawn,team_real_damage,creature_revive_setting_off,creature_revive_hold_off,creature_revive_debt_off --lane 2 --lane 3 --lane 4 --lane 5 --retry 0 --branch feat/w71-revive` (build first, never lanes 1 and 8).
## Tribe audit fixes of 0.7.17 WP-B1 (2026-11-23, fix/w79-tribe)
<a id="testing-tribe-audit-wp-b1"></a>

Each test has its twin (`<name>_off`, SPORE_FIX_OFF=<switch>, suite `twin`): the twin must FAIL, the test PASS.
`coop.tribe` prints `tribe audit 0.7.17: ...` and `save_took: ...` (the counters the tests print).
* `tribe_fruit_empty_tree` (coop_tribe_fruit_order.py --empty-trees, tribe, warm, ~3 min, BUG-1494 / TR-8): after the
  host loses its fruit near the guest's one, `coop.tribe untree <x y z> 12.5` (host, test hook) sets cTreeData +0x48
  (the fruit left) to 0 on every tree within 12.5 m; the guest's gather order must not go to one of them (the host's
  last order line and the member's order record, `coop.tribe ai`). No tree there: INCONCLUSIVE. Twin
  SPORE_FIX_OFF=tribe.tree_mask.
* `tribe_air_release` (coop_tribe_air_release.py, tribe, warm, ~3 min, BUG-1493 / TR-7): the host holds a member 12 m
  up for 30 s (`coop.tribe hang`), the guest takes no tribe state (`coop.tribe statehold 1`); 7 s later the guest's
  mirror is under 2 m over the guest's ground, and up again within 6 s of `statehold 0`. Twin
  SPORE_FIX_OFF=tribe.air_release (it hangs at 12 m). The host-away half (local_play) shares the release, unit test only.
* `tribe_gameover_elsewhere` (coop_tribe_gameover_elsewhere.py, ~6 min, not warm: the guest loads Game9/Otherworld as
  tribe_other_world does, BUG-1495 / TR-9): the host knocks out its tribe until its game-over caption; for 10 s the
  guest's `busy:` has no `paused`. Twin SPORE_FIX_OFF=tribe.elsewhere_anims. The music kinds: unit test only (a
  guest's own trees play the same theme sounds in its own world: the audio list cannot tell them apart).
* `tribe_theme_end` (coop_tribe_theme_end.py, tribe, warm, ~3 min, BUG-1496 / TR-11): the host's members fight, the
  guest's `coop.audio list` has a theme play (caller 0xBC2414) still playing; the guest leaves (`coop.leave`); within
  4 s each of those tracks got the game's stop command. Twin SPORE_FIX_OFF=tribe.theme_end. A twin that passes means
  the themes end by themselves: then the ticket's session-end half is closed as not reachable.
* `tribe_away_goal` (coop_tribe_away_conquest.py --goal, tribe, warm, ~9 min, BUG-1492 / TR-5): BUG-0879's away
  conquest, then the host's goal progress (`coop.wsync dump tribe_goal`) one village above the save's within 30 s.
  Twin SPORE_FIX_OFF=tribe.away_goal.
* `tribe_save_took` (coop_tribe_save_took.py, tribe, warm, ~3 min, BUG-1522): the host makes 3 members (the guest
  spawns mirrors: only spawned mirrors leave a save), the guest arms `coop.tribe savekill on` (its next save's end first
  removes one taken mirror as guest_state's sweep does, and the host's states skip that member on the guest from then
  on, else the next snapshot binds the orphan again) and saves; `coop.tribe tribelists` (members / unlisted per tribe,
  orphans: player tribe members no mirror is bound to) must show unlisted=0 and no new orphan. Twin
  SPORE_FIX_OFF=tribe.save_took_listed (unsafe: the removal refused, the mirror put back as an orphan).

## WP-C1 test hooks of 0.7.17 (2026-11-23, fix/w82-creature)
<a id="testing-wpc1-hooks"></a>

* `coop.mirrorfx drain <s>` (host, BUG-1516): the relay's rate limit is held empty for s seconds (a long fight);
  `ends_unlimited=` in `coop.mirrorfx` counts the ends sent past it. Test `mirror_fx_burst` (+ `_off`).
* `coop.effects nopuppet <player> [0|1]` (any game, BUG-1517): this game treats the player as having no puppet here
  (the host relays a one-shot it cannot play). Test `effects_party_oneshot` (+ `_off`, 3 players).
* `coop.social meter` prints `visible_after_win=` (BUG-1515): the meter window's own visible byte 0.5 s after the win.
  Test `creature_social_meter` (+ `creature_social_meter_hold_off`).
* `coop.social solo` (BUG-1527): the guest's kept own species events, `sent=`, the host's `applied=` / `refused=`.
  With `coop.awaytest 1` on the guest and `coop.social event <species> 0` (the game's ApplyEvent) a kill of the guest's
  own game is made on demand. Test `creature_solo_kills` (+ `_off`).
* `coop.wobj ornkill <ornament>` (BUG-1261): the game's DestroyInstance of a bone, as TierBoneCleanup's off-screen path;
  `coop.wobj use <ornament> fade` adds the interact node's FadeOut. `coop.wobj orns` prints `fade=<+0x238>/<delay
  ms>/<fade ms>`. Tests `ornament_fade_dig` / `_gone` / `_settle` (+ two twins).
* `coop.find labels` shows the partner's health in its tag text (BUG-1526). Test `creature_tag_hp` (+ `_off`).
## The party difficulty test (2026-11-23, feat/w72-difficulty)
<a id="testing-party-difficulty"></a>

BUG-1473. `coop_party_difficulty.py --value 150|125|200|auto --players 3`: three games (host and Bob from SPORE_LANE,
Carol from SPORE_LANE_B, coop_multi.start_extra), Creature fixture. It measures at 100 % and at the value: one animal
hit of 20 on each player (`coop.hp npchit <id> 20`, id 0 = the host's own creature since this branch) read as the drop
of the game health on the player's own game and on the host's puppet; and one NPC mirrored on both guests hunted by all
three in turn with a quarter of its health per hit, counted until the host's game has it dead. The joint hunt, the
pack's healing and its rescue are forced off for the run (they change hits). Ratios, not absolute numbers: the game's
energy absorbers in CreatureBase_TakeDamage take a share of a hit. Twin party_difficulty_off
(SPORE_FIX_OFF=core.party_tuning) must FAIL. Lab: `SPORE_DETECTOR=20 python3 tools/lab.py run party_difficulty
party_difficulty_auto party_difficulty_off --lanes 2 ... --retry 0 --no-build` (each test takes two lanes: A and B).
## The captain tests of WP-K1 (2026-11-23, feat/w74-captain)
<a id="testing-captain-0717"></a>

Written by day, not run yet (night run: `SPORE_DETECTOR=20 python3 tools/lab.py run space_captain_items
space_captain_items_off space_own_captain space_own_captain_off own_prebake own_prebake_off adventure_tutorial
adventure_tutorial_partner_off space_captain space_captain_none --lane N --retry 0 --no-build`, ~70 min on one lane, or
split over 4 lanes). Each test reads the game's own state on the other machine:
* `space_captain_items` (BUG-1279): `coop.captain plant` gives the host's captain a captain's property list (the game's
  CaptainProps_Copy of the galaxy menu's template 0x15A44C0, ~ not checked to hold the item config), the host saves; the
  guest's `coop.captain` props=1 (CaptainProps_Get) and its captain panel (Accept, rank badge) leaves BUG-0304's
  "items: none" unchanged. If the host's list does not reach the package file, the host's "captain lists: none=" grows:
  the test fails at the guest's props (an INCONCLUSIVE cause, read the host's line). Twin: creations.captain_props.
* `space_own_captain` (BUG-1475): the guest chooses its first own creature; cEmpire +0xC4 on the guest becomes it, the
  host's stays; the captain screen opens without a fault; a save of the guest's game names the host's captain only.
  Twin: space.own_captain. space_captain (BUG-1278's twin) and space_captain_items switch space.own_captain off on both
  games: they need the fixture's captain.
* `own_prebake` (BUG-1237): a fresh copy of a guest creature (as civ_own_species: never baked) is chosen in a running
  Creature world; "own prebake: swap_bake=1" (the game's IsBaked when SetSpecies ran). Cold start only (the copy is
  written into the guest's My Creations before the games start). Twin: creations.own_prebake.
* `adventure_tutorial` check 6 (BUG-1262): the puppet's body (modelhash of its species here) is the partner's captain's
  body on the partner's game, within 30 s after the play. Twin `adventure_tutorial_partner_off`; when both games play a
  captain of the same body the twin cannot fail (printed).

## Steadier lab tests of 0.7.17 WP-T1 (2026-11-23, fix/w84-tests)
<a id="testing-wp-t1-0717"></a>

Test-only changes (no mod code) for flakes of the 0.7.16 final checks; each names its ticket in the output.
* INCONCLUSIVE instead of FAIL when the precondition did not happen: `tribe_held_item` (the host's chief in its staff
  gesture for every sample, BUG-1467), `latency_step_ingame` (a player in its evolution editor, BUG-1358),
  `space_planner_miss` (no planner opened after 4 clicks, BUG-1448).
* Waits instead of one read: `nest_eggs_air` reads the laid eggs every 0.5 s up to 30 s (BUG-1466); the planner
  clicks after the first go 28 px beside the city after a fresh hover (BUG-1448); the walk's way back to the partner
  does not click the walker's own nest (BUG-1358, every user of coop_puppet_walk.walk).
* Boundaries: the npc_frozen census notes a proxy missing in the outer 5 m of its 50 m circle (BUG-1534); the
  nest_target_probe guest stands 0.3 m over its own ground at each spot, not in the air of its paused game (BUG-1410:
  its game kept the grounded byte, the state went without PF_JUMPING).
* Sequential check: `tribe_npc_dash` / `creature_npc_dash` record a second dash when the along-path median is within
  0.010 s of its limit and judge both dashes' frames (BUG-1452; a clear first dash costs nothing more).
* Split: `own_cell` judges the populate on any read of its 60 s; the open defect of the pool's trough has its own
  test `own_cell_steady` (extended; FAILS until BUG-1408 is fixed, docs/archive/known-issues-2026.md#issue-cell-own-pool-trough).
* `space_planet_runners` allows 5 % of the runner samples over 2.5 m (the fix-on arm 0-1.4 %, lab 20261123-111347) and
  prints the share over 1-3 m for the fix-off arm's measurement (BUG-1454).
## Test knobs of feat/w81-cell (2026-11-23, feat/w81-cell)
<a id="testing-w81-cell"></a>

* `coop.creations hideown <kind> on|off`: this game's My Creations of a kind read as empty (an empty test profile;
  BUG-1476's premades show for a guest's cell).
* `coop.pool spend fake <n>`: as if the own cell editor had just spent n DNA (measured at the next tick, BUG-1507).
* `coop.pool tilestat`: a second line `tilestat shadows= starved= shadow_counted= shadow_empty=` (BUG-1510).
* `coop.pool` line `cell_audit`: the switches and counters of BUG-1507..1514.
* `coop.lineage [share <0-100>] [consent on|off]`: the old cells' pool, offers and swaps (BUG-1477); `coop.pool kin 0`
  line `kin lineage swapped= kept= natives= live= models=` (the live wild old cells of this game, mirrors included).
* Tests: cell_diet_premade, cell_elsewhere_spend, cell_ko_partner_clouds, cell_flush_all_lists_off (the twin of
  cell_flush_handover), cell_shadow_empty (4 games), cell_breaking_kill, cell_partner_scale, cell_own_cloud,
  cell_plant_shrink, lineage_cells (+ _ui), each with its `_off` twin in suite.py.

## The own Cell pool's refill test (2026-11-23, fix/w85-cell-pool)
<a id="testing-own-pool-refill"></a>

* `own_cell_steady` (extended, 7 min, fixture cell, `coop_own_cell.py --steady`): BUG-1408's test now also asks for a
  filled pool (40 own live cells) in the FIRST read (~25 s after the guest's load; before the fix the first 3-4 reads
  were 0 in every run, the tiles of the screen empty for 40 s), then 10 or more in every later read; key frame
  `own_pool` at the end (the guest's screen: cells and food of its own game). Twin `own_cell_steady_refill_off` (twin
  suite, `SPORE_FIX_OFF=cell.solo_refill`): must FAIL on the first read. The `cell_away` line of the guest's `coop.pool`
  shows `solo_refill=<tiles>/<starts>`.

## The player events of the lifecycle registry (2026-11-23, fix/w85-cell-pool)
<a id="testing-lifecycle-player"></a>

* `lifecycle_player` (4 min, fixture creature, `coop_lifecycle_player.py`): BUG-1533: on the host, `coop.lifecycle
  hooks` shows a join and a leave fired for the guest and the hooks `own_progress.player` / `revive.player` ran; own
  progress forgets the leaver (`coop.progress`), and a second join fires again; key frame `rejoined`. Twin
  `lifecycle_player_off` (twin suite, `SPORE_FIX_OFF=core.player_events`): must FAIL (join=0, leave=0). Unit:
  core_tests lifecycle_hooks (`fire_player`, its queue for needs_game hooks).
## A lab game's Tribe / Civ pointer may be unplaced (2026-11-23, fix/w67-citizens)
<a id="testing-pointer-unplaced"></a>

* A Tribe / Civ player's position is the planet point under the last mouse move over its game window; the lab's
  games get no mouse move now and then, and the position stays (0 0 0) for a whole test (the frame manifests'
  `games.<role>.pos`, the key frame sheets' "Civ at (0.0 0.0 0.0)"). The host then centres what it sends that guest
  around the host's capital (worldobj `citizen`, BUG-1457, docs/re/civ.md#civ-citizens-pointer). Since
  `civ.pointer_view` a Civ game without a mouse move is at the point under its window's centre.
* `coop.npc marker unplace` (tests): the pointer at (0 0 0) and the last mouse move forgotten, as such a game has it.
  `civ_own_species` does it for the guest at the start and checks after the capture that at most 2 of the host's
  citizens of the guest's city have no guest citizen within 15 m and at most 2 have no own copy (the guest's citizen
  bound to it, `coop.wobj list citizen`) within 15 m, in one sample of 20 s (the position rule alone: a crowd in the
  plaza paired by chance, 3 of 19 unpaired in a twin run). Twin `civ_own_species_pointer_off`
  (`SPORE_FIX_OFF=civ.pointer_view`): FAILs (7-14 of 19 unpaired, 19 of 19 without their copy).

## A game the test stands on purpose (2026-11-23, fix/w68-triage)
<a id="testing-stand"></a>

A test that stands a game on purpose (`kit.test.hang`, a message loop, a box) declares it right before the command:
`twoinst.stand('host'|'guest', secs, why)`. The freeze monitor (twoinst.Monitor) then reports no FROZE, no "frames
resumed" and no "the console stopped answering" for that game during the stand and 15 s after it (STAND_GRACE); a game
still frozen or silent after that is reported as always. `harness_selftest.py` (make test) checks both ways on a fake
console and clock. The invariant monitor's `link` (state N s old on the other game, resends/sent on the host) is
allowed per test in suite.py (`allow('monitor', ..., kind='link', who=...)`), and the hitch gate as before.

* Pitfalls seen in lab 20261123-104630 (editor_stand_*):
  * `kit.test.dialog` runs its MessageBox through `run_on_main`, and the frame's pump (inside Present) usually takes
    it: the box is up inside the frame, where the outside-frame tasks wait for the frame's end, the keepalive
    (BUG-0687) too. The game sends nothing at all for the whole box (the host's `last heard 29752 ms`, its session
    timeout dropped the guest). A test that needs "no frames, but the keepalive answers" (a modal dialog of the game
    outside the frame) uses `coop.stalltest <s>` (max 60 s since 0.7.16.1, an outside-frame command).
  * Both hold the console thread for the whole stand (`kit.test.dialog` sleeps on it, an outside-frame command is
    waited for): every console call to that game, the monitors' and the detector's too, times out meanwhile.
* A host alone in Civ: its purchase / capture caption waits for the player's OK (civ.caption closes it only with
  guests in the session), and the game holds the next purchase's owner change behind it (civ_solo_deal, BUG-1418):
  a test that buys twice alone OKs the caption in between (Enter, else `SporeCoop::cCinematicManager_EndCinematic`).
