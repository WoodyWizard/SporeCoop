<p align="center">
  <img src="docs/media/banner.svg" alt="SporeCoop - play every stage of Spore together or as rivals" width="100%">
</p>

<p align="center">
  <b>Two to four players, one shared world: evolve together as a team or race head-to-head as rivals, from the tide pool to the galactic core.</b>
</p>

<p align="center">
  <!-- support:top:start -->
  <a href="https://buymeacoffee.com/chamomilewoods"><img src="https://img.shields.io/badge/Support%20the%20author-Coffee-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=FFDD00&labelColor=1a1240" alt="Support the author - Buy me a coffee" height="35"></a>
  &nbsp;
  <a href="https://nowpayments.io/donation/chamomilewoods"><img src="https://img.shields.io/badge/Donate-Crypto-F7931A?style=for-the-badge&logo=bitcoin&logoColor=white&labelColor=1a1240" alt="Support the author - Donate with Crypto" height="35"></a>
  <!-- support:top:end -->
  &nbsp;
  <a href="https://github.com/WoodyWizard/SporeCoop/releases/latest"><img src="https://img.shields.io/github/v/release/WoodyWizard/SporeCoop?style=for-the-badge&label=Download&color=2fd6b5&labelColor=1a1240&logo=github&logoColor=white" alt="Download SporeCoop (latest release)" height="35"></a>
  &nbsp;
  <a href="https://discord.gg/7Yre7u4b8x"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white&labelColor=1a1240" alt="Join SporeCoop Discord" height="35"></a>
</p>

<p align="center">
  <a href="https://github.com/WoodyWizard/SporeCoop/actions/workflows/build.yml"><img src="https://github.com/WoodyWizard/SporeCoop/actions/workflows/build.yml/badge.svg" alt="Build"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2fd6b5?labelColor=1a1240" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/game-Spore%20GA%20(GOG%20%7C%20Steam)-ff9a3c?labelColor=1a1240" alt="Spore Galactic Adventures (GOG | Steam)">
  <img src="https://img.shields.io/badge/OS-Windows%20%7C%20Linux-8f7bff?labelColor=1a1240" alt="Windows | Linux">
  <img src="https://img.shields.io/badge/players-2--4-ff9a3c?labelColor=1a1240" alt="2-4 players">
  <img src="https://img.shields.io/badge/modes-Together%20%7C%20Rivals%20%7C%20GA-2fd6b5?labelColor=1a1240" alt="Together, Rivals, and Galactic Adventures">
  <img src="https://img.shields.io/badge/UI-EN%20%7C%20RU%20%7C%20HU%20%7C%20ES%20%7C%20ZH-8f7bff?labelColor=1a1240" alt="5 UI languages: English, Russian, Hungarian, Spanish, Chinese">
</p>

<p align="center">
  <a href="#quick-start">Quick start</a> ·
  <a href="#whats-new-in-08991">What's new</a> ·
  <a href="#two-ways-to-play-together-vs-rivals">Together vs Rivals</a> ·
  <a href="#every-stage-together-and-as-rivals">Every stage</a> ·
  <a href="#features-and-quality-of-life">Features</a> ·
  <a href="#session-and-display-settings">Settings</a> ·
  <a href="#modding-mod-manager-and-ai-assisted-mod-support">Mods &amp; SDK</a> ·
  <a href="#install">Install</a> ·
  <a href="#how-to-play">How to play</a> ·
  <a href="#faq">FAQ</a>
</p>

<p align="center">
  <img src="docs/media/coop_creature.gif" alt="Creature stage: Alice and Bob walk side by side across the meadow, each with their own creature" width="100%">
  <br><sub>Two players in the Creature stage: Alice (the host) and Bob playing his own creature from <i>My Creations</i> in one shared world.</sub>
</p>

---

## Quick start

1. **Download** `SporeCoopSetup.exe` from [Releases](https://github.com/WoodyWizard/SporeCoop/releases/latest) and run it
   (on Linux: inside the game's Wine prefix, e.g. Bottles *Run Executable...*).
2. **Install:** the setup automatically finds Spore + Galactic Adventures (GOG or Steam), lets you install the latest
   release (or roll back to an earlier one), downloads it from GitHub, and verifies every file. Every player installs
   the same version.
3. **Play:** launch Spore, open **Co-op** from the galaxy menu, and enter your name.
   - **Host:** pick **Host a game**, optionally set a password, choose **All together**, **All rivals**, or a custom
     per-stage mix, and load or start a planet.
   - **Guest:** pick **Join a game**, click the host under *Games on your network* (or pick from *Recent servers* / type
     the host's address), and the host's world loads automatically.
   - **Over the internet:** use a virtual LAN such as Tailscale or ZeroTier, or forward UDP port `47810`
     ([how](docs/INSTALL.md#7-playing-over-the-internet)).

> [!TIP]
> Need step-by-step screenshots, Linux instructions, or help finding Steam's `Spore 24720` folder?
> See **[docs/INSTALL.md](docs/INSTALL.md)**.

> [!IMPORTANT]
> **Windows Defender / Antivirus / VirusTotal warnings are false positives.**
> SporeCoop is an unsigned, 100% open-source game mod that uses a `steam_api.dll` proxy loader, runtime function hooks (MinHook), and UDP networking - the exact patterns generic antivirus heuristics flag.
> Every release is compiled automatically from this repository by [GitHub Actions](https://github.com/WoodyWizard/SporeCoop/actions) (never uploaded by hand) with `SHA256SUMS.txt` and signed build provenance (`gh attestation verify <file> --repo WoodyWizard/SporeCoop`). You can inspect the code, build from source yourself, or install via the `.zip` + plain-text `install.bat`.
> Full explanation & verification guide: **[docs/INSTALL.md#install-antivirus](docs/INSTALL.md#install-antivirus)** · **[SECURITY.md](SECURITY.md)** · **[Code signing policy](#code-signing-policy)**.

---

## What's new in 0.8.99.1

The **0.8 line** brings the **Modding SDK v1.1**, **Cosmic Glass F9 Mod Manager**, bundled **103-Mod `SporeCoop
CompatHub`**, **Cosmic Glass F9 UI & Unified HUD**, **Visual Creations & Models Gallery**, full **Rivals mode** across
all five stages, **co-op Galactic Adventures** with a **Shared Adventure Editor**, independent per-player evolution,
native Windows performance optimizations, and 5-language UI. **`v0.8.99.1`** hardens real-world multi-mod coexistence
across **117 real community Spore mods** (tested isolated, in cross-mod stacks, asymmetric Host-vs-Vanilla, and a
**111-mod simultaneous Mega-Stack across all 5 stages**), while staying wire-compatible with `0.8.6` through `0.8.99`
peers.

### Latest highlights (`0.8.10` - `0.8.99.1`)
- **🧪 Real-World 117-Mod Coexistence & 111-Mod Mega-Stack Hardening (`0.8.99.1`):** live-verified 117 real community
  Spore mods alongside real **SporeModLoader + Spore-ModAPI v2.5.588**, **Ribosome v0.1.3**, and **SporeEat 0.19.429**;
  added batched post-init deferred hooking in SporeKit (~60 ms) so strict ModAPI DLLs (**Beatuy!SpaceStage**, **Civ
  Challenge**) pass prologue checks cleanly while all 546 gameplay hooks chain over MS Detours; fixed the **SporeEat
  0.19.429** guest creature-despawn crash on `coop.leave`; added dynamic **SporeBorderless.dll** deferral, **Ribosome**
  4GB/LAA unpatched-exe guidance (5 languages), active **SporeModLoader** + GOG `bp1content/` scanning, and specificity-
  ranked CompatHub detection matching 20 more real shipped filenames.
- **🧩 Modding SDK v1.0 + v1.1, Cosmic Glass F9 Mod Manager & Bundled 103-Mod CompatHub (`0.8.99`):** introduces a
  cross-compiler C99/C++17 **Modding SDK** (100 API methods across 12 domains, **65 typed hooks**, **9 cooperative
  limit guards**, Family 11 `CAP_MODS` protocol with `MSG_MOD_MANIFEST`/`MSG_MOD_NET`/`MSG_MOD_SYNC`/`MSG_MOD_BLOB`,
  and all 6 v1.1 total-conversion extensions: 8 MiB blobs, 4 MiB per-world files, 20 Hz puppet dive/flight poses, 4,096
  custom world objects, creation sidecars, D3D9 overlay coexistence, and `mLibs`/4,096-mod manifest discovery); a
  built-in **F9 -> Mods Manager** (accessible from Connect & Lobby with 32-bit VA/LAA memory bar, inline mod options,
  per-peer mismatch diff matrix, `Warn`/`Strict`/`Allow` policy, Copy Mod List, Open Folder, and 5 languages); the
  bundled **`SporeCoop CompatHub`** detecting **103 verified Spore mods** (top 100 community mods + `SporeEat 0.19.429`/
  `Spainter` + `Ribosome` + `Spore Molecular Stage`, verified 103/103 isolated live in Wine) with **Native-First
  Auto-Yield Priority**; a full **AI Agent Modding Documentation Suite**; and complete **Cosmic Glass UI polish** +
  Astra 6.3 pre-release audit hardening (all 9 P0 + 27 P1 code fixes and all visual P0/P1 fixes across Lobby, Gallery,
  Settings, Mods, 800x600 compact mode, and HUD).
- **💎 Unified Cosmic Glass HUD & Slim Coalesced Notifications (`0.8.18`):** replaced the old top-right black debug box
  and oversized `560x58` notification banners with one sleek, translucent `400 px` **Cosmic Glass** dock synced to
  **Menu glass opacity** (`Light` / `Medium` / `Deep`). Removed debug counters, ports, and solo `Pack: alone` noise
  from normal play (`400x56 px` solo pill), added glowing player color dots + local-player gold highlight + untruncated
  5-language stage tags, slimmed notifications to `36/52/68 px` with non-stretching micro-icons and smooth fades, and
  added in-place category coalescing (`DNA`, shared resources, host pause/editor status, autosaves, part unlocks, tips)
  plus priority-preserving 4-card stacking so routine events never flood the screen.
- **✨ Cosmic Glass F9 UI, Visual Creations Gallery, Display Settings & 16 Playthrough Fixes (`0.8.17`):** redesigned the
  F9 overlay into a responsive ~90% viewport translucent **Cosmic Glass** interface with a 3D thumbnail **Creations**
  gallery (`Cells`, `Creatures`, `Spaceships`, `Civ Models`, `Outfits & Captains` with search and sub-filters), 5-tab
  Settings adding live **VSync**, **Background mode (Alt-Tab)**, **Menu glass opacity**, **Menu animations**, **Toast
  notifications**, and **HUD status overlay**, plus **16 verified fixes (`BUG-2247` - `BUG-2262`)** from a full
  audio+video co-op playthrough: native silent co-op saves (`0x0689C9B9`, eliminating `"game saved"` popups), Creature
  egg-hatch migration softlock & mate-nest fixes, zero `"1234"` Swarm text effects over partner puppets, Cell spawn
  invulnerability & mating PvP protection, single-play Creature KO collapse pose, quiet `Cell -> Creature` landfall
  transitions, strict 1:1 nametag vs edge-arrow exclusion, and F9 modal/History yield + RU/5-language polish.
- **🧱 Full-Codebase Hardening, 115 Verified Fixes & Architecture Cleanup (`0.8.16`):** resolved **115 verified
  tickets (`BUG-2132` - `BUG-2246`)** across every stage, persistence, lifecycle, UI, installer/updater, and SporeKit
  task scheduling, verified by a **1,270 / 1,270 live Wine `nightly` sweep** (0 crashes, 0 caught faults) plus full
  ASan/UBSan/TSan and libFuzzer checks: fixed Space ship mirror `kDesignNotOwn` 50-second livelocks (`BUG-2245`),
  Civ Together failed-build refunds after shared income (`BUG-2243`), Cell `RebuildLevel` `solo_refill` wipe
  (`BUG-2244`), campaign-bound `species_line` persistence and hot-join/Tribe->Civ reloads (`BUG-2203`, `BUG-2204`),
  Space colony/terraforming/Armada/Finale/diplomacy durability (`BUG-2132`, `BUG-2133`, `BUG-2141`, `BUG-2143`,
  `BUG-2177`, `BUG-2182`, `BUG-2191`, `BUG-2199`, `BUG-2206`, `BUG-2241`), Galactic Adventures & Shared Editor
  leader handoffs/invites/vehicles/act-deletion rebasing (`BUG-2149`, `BUG-2154`, `BUG-2158`, `BUG-2159`, `BUG-2162`,
  `BUG-2167`, `BUG-2172`, `BUG-2178`), Tribe/Civ/Creature/Cell slot-incarnation isolation and Rivals race/adoption
  fairness (`BUG-2140`, `BUG-2146` - `BUG-2152`, `BUG-2155`, `BUG-2160`, `BUG-2163`, `BUG-2164`, `BUG-2166`,
  `BUG-2168`, `BUG-2173`, `BUG-2187`, `BUG-2193`, `BUG-2197`, `BUG-2198`, `BUG-2200`, `BUG-2208`, `BUG-2209`,
  `BUG-2211`, `BUG-2233`, `BUG-2238`), F9 modal/click/typing/tooltip/borderless fixes (`BUG-2192`, `BUG-2234` -
  `BUG-2236`, `BUG-2240`), owned outside-frame task budgets (`BUG-2219`, `BUG-2221`, `BUG-2225`), installer/updater
  version & downgrade hardening (`BUG-2179`, `BUG-2180`, `BUG-2183`, `BUG-2184`), and broke 4 more module dependency
  cycles while migrating all remaining raw `run_outside_frame` tasks. Wire-compatible with `0.8.6` - `0.8.15`.
- **🛠️ Playthrough Hardening, Space & Civ Reliability & Full 5-Language Polish (`0.8.15`):** resolved the post-0.8.14
  reliability & architecture wave (`BUG-2120` - `BUG-2131`) plus 23 player-visible fixes from a 4-hour real co-op
  playthrough across every stage: correlated Space colony restore batches (`space 1.14`, backward-compatible with
  `0.8.6` - `0.8.14`), atomic multipart Space layout caches past 200 planets, serialized Civ guest wallets &
  outside-frame City Planner FIFO queues, deferred `Present()` mutations across Cell/Creature/Tribe/Civ/Space,
  incumbent-leader GA Quick Play invites & Undo act-rebasing, post-`WELCOME` pose delivery, oversized-world guards for
  legacy peers, and complete 5-language HUD/crash/invitation localization.
- **⚡ 58.3% Smaller Binary, 1-Frame Lower Latency & Persistence Hardening (`0.8.14`):** moved the 5-language
  localization tables into a single TU (`mods/coop/i18n.cpp`, cutting `.rdata` by 93.3% and stripped `coop.dll` from
  `29.98 MB` to `12.49 MB`); split `Session::update_receive()` from `Session::flush_now()` so fresh poses and stage
  updates flush on the same frame; hardened Space colony persistence for 201-250+ colonies (batched `K_KEPT` restore
  and backward-compatible multipart `space.cities` snapshots with `put_checked`/`encode_checked` size guards), kept
  personal Space saves isolated while the host visits editors or adventures, fixed Civ Together wallet adoption, made
  Tribe/Civ Rivals base selection deterministic via integer millimeter keys, protected long sessions against 16-bit
  sequence wrap (`SentPkt::seq64`), and unified shared SDK crypto/zip/UTF helpers.
- **🔒 Default-Off Devkit Console & Pass-3 Full-Codebase Audit (`0.8.13`):** resolved **153 verified bugs
  (`BUG-2094` - `BUG-2100`)** across all 407 C/C++ source files against retail `SporeApp.exe`: disabled the TCP devkit
  console by default for normal players (`console_enable=0`, `SO_EXCLUSIVEADDRUSE`, HTTP smuggling rejection, gated
  unsafe commands), hardened `.adventure` DBPF package validation & `RmListLock` mounting, restored full wire
  compatibility with `0.8.6` - `0.8.12` (`space 1.13`), and fixed every remaining P0 crash and softlock across Cell,
  Creature, Tribe, Civ, Space, and Galactic Adventures.
- **🔬 Deep Engine Audits & Tribe Rivals Drama Parity (`0.8.11` - `0.8.12`):** resolved **295 retail-binary verified
  bugs (`BUG-2077` - `BUG-2093`)** across every stage, including the Tribal guest baby-growth crash, exact chunk-framed
  `.bem` RLE encoding, `cHerd`/`POSSE_ATTR` save-strip compaction, full **Tribe Rivals rare drama event parity**
  (`cTribeFoodRaidEvent`, `cUFOAbductionEvent`, vignettes), Space Colony Building health & mirror save-strip cleanup,
  and Galactic Adventures play/Shared Editor softlock & Undo fixes.
- **🎮 Zero-Pause Multiplayer, All-Stage UI Parity & Live Party Difficulty (`0.8.10` - `0.8.10.2`):** resolved **104
  tickets (`BUG-1983` - `BUG-2076`)**: eliminated unwanted global pauses when opening Planners, Sporepedia, Esc, or
  Diplomacy screens (`core.no_mp_pause`); closed 35 cross-stage UI rendering gaps (hurt VFX, floating DNA popups,
  Tribe ability cooldowns & roster badges, Civ spice-geyser capture bars & comm-screen softlock fixes, Space/GA combat
  HP rollovers & event beacons); enabled live all-stage co-op **Party Difficulty** (`auto` default, scaling 2p-4p up
  to `300%`); and enforced complete solo Space save isolation (`own_world::space_other()`).

<details>
<summary><b>Earlier 0.8 highlights (`0.8.3` - `0.8.9.1`)</b></summary>

- **🎵 Creature & Tribe Social, Audio, Selection & Quicksave Polish (`0.8.9.1`):** resolved **6 community-reported
  issues (`BUG-1983` - `BUG-1988`)**: fixed the Creature Stage host crash when host and guest befriend the same herd
  simultaneously (`0x00D9C2A1`), hardened guest Creature befriending & pack recruitment under WAN latency, fixed stuck
  Creature and Tribe combat music (`BT_Attack_AcquireCombatSlot` / `infight` underflow / `BT_Fight` teardown), added
  full 12-property guest instrument audio and joint Together socializing in Tribe Stage, fixed "Select Entire Tribe"
  highlighting partner roster cards and spamming ownership toasts, and kept the live co-op Tribe epic alive across
  Ctrl+S quicksaves and saves via in-place `savestrip`.
- **🛡️ Major 107-Ticket Stability, Lifetime & Multiplayer Overhaul (`0.8.9`):** resolved **107 verified tickets
  (`BUG-1876` - `BUG-1982`)** across every stage, Rivals mode, Galactic Adventures, votes, wallets, and F9 UI.
- **⚖️ Gameplay & Game-Design Balance Overhaul (`0.8.8.2` - `0.8.8.7`):** resolved 69 gameplay/economy/fairness flaws
  (`GD-01` - `GD-69`), cut native Windows `VirtualQuery` syscalls by 15x (`ReadRegionCache`), and fixed Tribe wild
  nest visibility, guest consequence traits, social bars, and `binary_truth_check.py`.
- **🌍 Full Stage Action Parity, Rivals Fog-of-War & 100% 5-Language UI (`0.8.3` - `0.8.8.1`):** bridged Civ
  comm-screen diplomacy & gifts, live Space Colony Incredi-Pak & Planner sync, all major Space tools, 14-subsystem
  Shared Adventure Editor `Test Play`, Rivals Fog-of-War privacy, streamer Hide-IP mode, Settings dropdowns, and
  **100% 5-language localization** (**EN / RU / HU / ES / ZH**, 1,500+ strings, 0 missing keys).

</details>

### Core `0.8` pillars
- **⚔️ Rivals mode across all 5 stages:** own nest & herd, tribe village, civilization nation, and emigrated Space
  homeworld in one shared world, with live 4x4 diplomacy, NPC **Influence** (*Turn*, *Protect*, *Smooth*), inviolable
  home bases, winner-draft rewards, and **Chronicle** campaign scoring.
- **🧬 Independent evolution & mid-game starting path picker:** earn your own DNA, consequence cards, outfits, designs,
  Tribe consequence abilities, Creature-to-Tribe pack pets, and Space philosophy - or pick prior-stage cards / any of
  the **10 Space philosophies** from **F9 -> Rivals** when joining mid-campaign.
- **🌟 Co-op Galactic Adventures & Shared Adventure Editor:** play adventures together with synced goals, acts,
  held items, NPC animations, host-simulated enemies, Guest-to-Guest leader election, and your own captains - or build
  and `Test Play` adventures collaboratively with 2-4 players in real time.

Full history: [CHANGELOG.md](CHANGELOG.md) · Downloads & release notes: [Releases](https://github.com/WoodyWizard/SporeCoop/releases).

---

## Two ways to play: Together vs Rivals

Pick **All together**, **All rivals**, or a **Custom** per-stage mix right in the lobby (and adjust the next stage's
mode during the stage-transition vote). For example, cooperate through Cell and Creature, then split into rival tribes,
nations, and space empires.

| | 🤝 Together (Co-op) | ⚔️ Rivals (Competitive) |
|---|---|---|
| **Goal** | One team advancing through every stage together | A race in every stage with **Chronicle** campaign scoring |
| **Bases & factions** | Shared nest, shared tribe (split members), shared nation (governed cities), allied Space territories | Own nest & herd, own tribe village, own nation (auto-matched specialty), own emigrated Space homeworld |
| **Progression** | Shared evolution bar & own DNA wallet (or shared pool / own progress), shared stage votes | Independent DNA, evolution bars, consequence cards, outfits, designs, budgets, and Space philosophies |
| **Diplomacy** | Allies by default; shared diplomacy with NPC empires in Space | Live **4x4 diplomacy** (*Neutral / Ally / War*, 60 s alliance break warning) + per-player NPC relations |
| **NPC Influence** | Co-op teamplay bonuses (pack rescue, pincer, duet, joint siege, contracts) | Spend **Influence** to *Turn* NPCs against a rival, *Protect* your bond (10 min), or *Smooth* relations |
| **Combat & safety** | Optional live **Friendly Fire** (off by default) | War-gated PvP with **inviolable home bases** (nest, main village, capital, homeworld cannot be eliminated) |
| **Stage end** | Everyone votes and evolves together | First to finish starts a **catch-up timer**; runners-up copy items in a **winner draft** (paying the winner) |
| **Settings preset** | Co-op teamplay bonuses on, Friendly Fire off, single-player DNA pace | Friendly Fire on, full solo DNA pace, own Civ money, own creatures, co-op team bonuses off |

Full Rivals specification: **[docs/11-rivals.md](docs/11-rivals.md)**.

---

## Every stage: together and as rivals

| Stage | 🤝 Together (Co-op) | ⚔️ Rivals (Own Bases) |
|---|---|---|
| 🦠 **Cell** | **Symbiosis:** shared tide pool, nearby regeneration, lethal bites & swallows knock you out for 10 s (30 s KO cooldown) so a partner can revive you, synced spike/bud/epic weak spots, and optional wild cells from players' *My Creations*. | **Race to land:** shared tide pool and physical food, independent DNA and evolution bars, war-gated PvP bites & poison dropping meat chunks, first-to-full-bar win + part draft. |
| 🦎 **Creature** | **Pack:** hunt together for +25 % damage, pack rescue & 60 s partner revive (60 s cooldown), nearby healing, guest pack recruitment, cocoon animation while editing, rock/stick/fruit carry sync, and guest befriending. | **Rival species:** own nest and family herd, isolated DNA/brain/parts, per-player wild species relations & Influence, war family PvP, Fog-of-War stealth/nametag privacy, and uninterrupted play while rivals edit. |
| 🔥 **Tribe** | **Chiefs:** members split across players (wearing each player's own species & tribal outfit), chief +20 % aura, +50 % *pincer* bonus, duet befriending, 80-food co-op epic creature, fishing, animal taming, and synced consequence abilities (Traps, Fireworks, Beastmaster, Refreshing Storm, Flying Fish). | **Rival villages:** each player takes over an NPC tribe with Creature-stage pack pets transferred as domesticated animals, own food/huts/tools, Fog-of-War hidden cursors, war raids, alliance gifts, and >50 % subjugation win. |
| 🏙️ **Civilization** | **Governors:** own cities, vehicles, buildings, turrets, ornaments, walls, and live renames in your own designs; Military / Economic / Religious roles; +50 % joint siege; city attack beacons; superweapon votes; native comm-screen money gifts; optional separate money; 10-minute queued commands while host edits. | **Rival nations:** own nation with guaranteed capital specialty conversion matching your Tribe path, native comm-screen war/diplomacy & gifts, own treasury & superweapons, Fog-of-War privacy, inviolable capitals, alliance trade, and >50 % city win. |
| 🚀 **Space** | **A galaxy together:** partners on the galaxy map with 3-4p jump picker, live Colony Incredi-Pak placement & bidirectional Space Colony Planner, Solar System orbital sync, synced Space tools & terraforming fauna, shared NPC diplomacy/tribute/GA missions/quests, 20 s disabled-ship rescue, persistent own UFO & captain on rejoin, and the Galactic Core together. | **Rival empires:** guests emigrate to a nearby matching homeworld with their own Space philosophy & archetype tool, Ally-only jumps, Galaxy Map Fog-of-War, mutual empire mirrors, inviolable homeworlds, and a Chronicle race to the Core. |
| 🌟 **Galactic Adventures** | **Shared adventures:** automatic Quick Play matching, Guest-to-Guest leader election, synced goals, acts, Play Again resets, props/crates/powerups/held items, NPC animations, host-simulated enemies, and each player's own captain with synced GA gear. | **Shared Adventure Editor:** 2-4 players build and `Test Play` an adventure together in real time with 14-subsystem blob sync, synced markers, acts, terraform, captain assets, live drag preview, per-marker leases, and per-player Undo/Redo. |

<table>
  <tr>
    <td width="50%"><img src="docs/media/cell_host.jpg" alt="Cell stage: Bob's cell is knocked out, with a notification telling Alice to swim next to him within 10 s"></td>
    <td width="50%"><img src="docs/media/creature_host.jpg" alt="Creature stage: Bob's own creature next to Alice's species at the nest"></td>
  </tr>
  <tr>
    <td><b>Cell.</b> Bob is knocked out: Alice has 10 s to swim next to him and revive him.</td>
    <td><b>Creature.</b> Bob plays his own creature from <i>My Creations</i> in Alice's world, side by side.</td>
  </tr>
  <tr>
    <td><img src="docs/media/tribe_host.jpg" alt="Tribe stage: Alice's and Bob's chiefs at the village, a pincer attack notification"></td>
    <td><img src="docs/media/civ_host.jpg" alt="Civilization stage: the capital is under attack, everybody is told"></td>
  </tr>
  <tr>
    <td><b>Tribe.</b> Two chiefs, one village: attack from two sides for a <i>pincer</i> bonus.</td>
    <td><b>Civilization.</b> A city is under attack: every player gets the alarm and a beacon.</td>
  </tr>
  <tr>
    <td colspan="2" align="center"><img src="docs/media/space_host.jpg" alt="Space stage: Bob's ship is disabled, a REPAIR beacon shows where it is" width="52%"><br>
    <b>Space.</b> Bob's ship is disabled: a <i>REPAIR</i> beacon and a 20 s rescue countdown.</td>
  </tr>
</table>

---

## Features and quality of life

- **Native Spore UI in 5 languages:** a *Co-op* entry right in Spore's galaxy menu, step-by-step Host/Join flow, **F9**
  in-game window (`Escape` to close) with tabs (*Players*, *Settings*, *Rivals / Race*, *Space*), dropdown menus for
  multi-option settings, wrapped 9-slice hover tooltips, and localized **EN / RU / HU / ES / ZH** interface.
- **Find each other at a glance:** every player has a colour shown in chat, name tags (with Creature health and
  clustered Civ vehicle labels), off-screen edge arrows with distance, Creature/Tribe minimap markers, and a clean dark
  HUD backdrop that hides automatically in menus, editors, and loading screens.
- **Your own creations & Shared Creations library:** play your own cell, creature, tribal outfit, buildings, vehicles,
  spaceship, and captain from *My Creations* - everyone sees your designs with their real stats, missing/DLC parts fall
  back safely without crashing, and the host's save stays clean. Friends' creations also sync into a persistent **Shared
  Creations** tab in Sporepedia.
- **Display, camera, privacy & editor extras:** local **1-360 FPS cap** (high-resolution waitable timer that bypasses
  Spore's stock 16 ms limiter), **borderless windowed** mode, **Hide IP (streamer mode)**, `Ctrl+Scroll` **wider
  third-person FOV** in Creature & Adventures (with aligned mouse picking), and a **Creature Editor depth handle** to
  push details and weapons along the outward skin normal.
- **Protected lobby & smooth reconnects:** optional SHA-256 **session password** with `[Locked]` LAN badge, persistent
  **recent servers** list, **Cell warm reconnect** (with tier-divergence verification) without resending unchanged
  worlds, seamless guest play while the host visits an editor, and automatic **host autosave**.
- **Safe for your saves:** guests receive the host's planet in a dedicated save slot (backing up any existing copy of
  that planet first), with proxy packmates and remapped captains stripped cleanly on save. Keep playing it solo or click
  **Continue** later to host from it yourself.
- **One-click session reports:** hit **Report a problem** in **F9** or the pause menu (`Esc`) - or type `/bug <note>` in
  chat - to bundle every player's logs and a clean screenshot (with the co-op dialog hidden) into one archive
  ([how to report](docs/REPORTING.md)).

<table>
  <tr>
    <td width="50%"><img src="docs/media/ui_0899_lobby.jpg" alt="Cosmic Glass F9 Lobby: 2-column players, colours, creation spotlight, chat, and navigation tabs"></td>
    <td width="50%"><img src="docs/media/ui_0899_gallery.jpg" alt="Visual Creations & Models Gallery: 2x4 3D thumbnail grid with categories, search, and one-click selection"></td>
  </tr>
  <tr>
    <td><b>Cosmic Glass Lobby:</b> responsive 2-column translucent overlay with players, colours, creation spotlight, chat, and tabs.</td>
    <td><b>Visual Creations Gallery:</b> browse and pick Creatures, Cells, Spaceships, Civ vehicles/buildings, and Outfits in a crisp 2x4 3D thumbnail grid.</td>
  </tr>
  <tr>
    <td><img src="docs/media/ui_ingame.jpg" alt="In-game Cosmic Glass F9 overlay over live gameplay: players, chat, Space/Rivals tabs, and quick actions"></td>
    <td><img src="docs/media/ui_settings.jpg" alt="Categorized Settings page: Display & UI, Glass opacity, Frame rate cap, VSync, Background CPU, Streamer mode"></td>
  </tr>
  <tr>
    <td><b>In-game F9 overlay:</b> translucent glass over live 3D gameplay with players, chat, and stage controls.</td>
    <td><b>Session &amp; Display settings:</b> categorized tabs for gameplay rules, glass opacity, frame rate cap, VSync, and Streamer mode.</td>
  </tr>
  <tr>
    <td><img src="docs/media/partner_arrow.jpg" alt="Creature stage: a blue arrow at the left edge of the screen points to Bob, 38 m away"></td>
    <td><img src="docs/media/partner_minimap.jpg" alt="The Creature stage minimap: Bob's blue mark next to Alice" width="70%"></td>
  </tr>
  <tr>
    <td><b>Off-screen indicator:</b> colour-coded edge arrow with distance when partners are outside your view.</td>
    <td><b>Live minimap marker:</b> partner blips tracked in real time in their lobby colour.</td>
  </tr>
</table>

---

## Session and display settings

The host configures session rules in the lobby (**Settings**); every player receives them on join, and they are saved
per world. Settings marked *live* can also be changed mid-game in **F9 -> Settings**. Binary On/Off rows toggle on a
single click, while multi-option rows open a dropdown menu showing all choices. Switching between **All rivals** and
**All together** automatically applies a matching default preset (which you can still customize freely).

**Highlights:**
- **Live toggles:** partner arrows, minimap markers, name tags, **friendly fire** (Cell, Creature, Tribe, Civilization),
  player cap (2-4), late join, host autosave interval, Cell nearby regen, and Creature nearby healing.
- **Progression & difficulty:** **DNA and progress** (`own wallet` / `shared` / `own progress`), single-player DNA pace,
  **Difficulty for 2-4 players** (`100 %` / `125 %` / `150 %` / `200 %` / `250 %` / `300 %` / `auto`, *live*), own vs
  host creature mode, and optional separate Civilization money (`civ.own_money`).
- **Local Display & UI settings (stored per PC, editable by both host and guest):** **Frame rate cap** (`Auto` / `30` /
  `60` / `90` / `120` / `144` / `165` / `240` / `360` fps), **Borderless window**, **Third-person FOV** (`Default` to
  `+18°`), **Hide IP (streamer mode)**, and **Language** (`Auto` / `English` / `Русский` / `Magyar` / `Español` / `中文`).

<details>
<summary><b>View all 43 settings (38 session + 5 local)</b></summary>

- **All stages (10):** Partner arrows (*live*), Partners on the minimap (*live*), Name tags over players (*live*),
  Friendly fire (*live*, Cell/Creature/Tribe/Civ), Players who can join (`2-4`, *live*, dropdown), Joining after the
  start (*live*), Host autosave (`off / 5 / 10 / 15 / 30 / 60 min`, *live*, dropdown), Progress at single-player pace,
  DNA and progress (`own wallet | shared | own progress`, dropdown), Difficulty for 2-4 players
  (`100 % | 125 % | 150 % | 200 % | 250 % | 300 % | auto`, *live*, dropdown).
- **Cell (5):** Regeneration near a partner (*live*), Knock-out instead of death, Respawn next to the partner, Old cells
  as wild species (`cell.lineage_cells`, off by default, opt-in per guest), Vote before the Creature stage.
- **Creature (7):** Creature (`own | host`), Host's editor opens at once, NPC animals treat partners like the host,
  Pack rescue, Revive a downed partner (60 s), Partners heal each other nearby (*live*), Joint hunt bonus (+25 %).
- **Tribe (4):** Pincer bonus (+50 %), Chief aura (+20 % / 30 % save), Duet befriending, Epic creature event (80 food).
- **Civilization (4):** Roles (military / economic / religious), Joint siege bonus (+50 %), Superweapons need a vote,
  Own money (`civ.own_money`).
- **Space (7):** Disabled, not destroyed (20 s), Trade and gifts, Co-op contracts, Shared diplomacy, Partners as allies,
  Finale together, Rivals mode allowed.
- **Adventure (1):** Shared adventure run (synced journal, goals, acts, and host-simulated enemies).
- **Display & UI - local to this PC (5):** Frame rate cap (dropdown), Borderless window, Third-person FOV (dropdown),
  Hide IP / streamer mode, Language (dropdown).
- **Rivals table (per stage):** `All together` / `All rivals` / `Custom` per-stage selector, catch-up timer, winner
  draft picks, and `Near / Middle / Far` base distance.

</details>

---

## Modding, Mod Manager, and AI-Assisted Mod Support

SporeCoop ships with a built-in **Mods Manager**, a bundled **103-mod compatibility hub**, and a
cross-compiler **Modding SDK v1.1** designed for both human developers and AI coding agents:

- **F9 Cosmic Glass Mods Manager:** open **F9 -> Mods** to inspect installed native SDK DLLs,
  managed `.package` packs, and external ModAPI / Ribosome bridges, configure per-mod local and
  host-synced options, view live per-peer compatibility diffs (`warn` / `strict` / `allow` lobby
  policy), and monitor 32-bit / 4GB Large Address Aware (LAA) memory health.
- **Bundled `SporeCoop CompatHub` (enabled by default):** automatically detects **103 verified
  Spore mods** (the top 100 community mods including Dark Injection, SRNS, Solar Spore,
  BetterSpore, PlatinumSpore, RattlerSPORE, CamBen Color Pack, Bot Parts, and Creepy &amp; Cute,
  plus Discord community flagships **SporeEat / Spainter / No Man's Spore**, **Ribosome**, and
  **Spore Molecular Stage**), raises cooperative game limits automatically, and activates zero-edit
  runtime shims without touching third-party mod files (with zero overhead on vanilla installs).
- **Official Native Mod Priority (Auto-Yield):** when a mod author adds official SporeCoop SDK
  support (as a native SDK DLL or a single-player-safe 32-bit MSVC ModAPI bridge via
  `sporecoop_try_connect(1)`), their official implementation automatically takes strict priority
  over bundled CompatHub via zero-config ID/name auto-yield, explicit `@claim:` overrides, priority
  `0` vs `+500` hook ordering, and dynamic hot-yield.
- **SDK v1.1 &amp; AI-Assisted Mod Porting:** strict C99/C11 cross-compiler ABI (+ optional C++17
  RAII wrapper) with 12 API domains, **65 typed hooks**, **9 cooperative limit guards**, and **20
  v1.1 total-conversion methods** (8 MiB content-addressed blobs, 4 MiB/file per-world binary
  files, 20 Hz puppet pose extensions, replicated world objects, creation sidecars, and D3D9
  depth/reset coexistence). Copy-paste prompts and a reusable agent skill let Antigravity, Claude
  Code, Codex, Cursor, or OpenCode adapt existing Spore mods safely.

**Modding &amp; AI Agent Documentation:**
- **SDK Landing Page &amp; Quickstart:** [`sdk/README.md`](sdk/README.md)
- **AI Coding Agent Playbook (all 65 hooks, 9 limits, 20 v1.1 methods, recipes):** [`sdk/AGENTS.md`](sdk/AGENTS.md)
- **Copy-Paste AI Prompts &amp; Top 10 Pitfalls:** [`sdk/AI_PROMPT.md`](sdk/AI_PROMPT.md)
- **Reusable AI Agent Skill:** [`.agents/skills/sporecoop-modding/SKILL.md`](.agents/skills/sporecoop-modding/SKILL.md)
- **Full Modding SDK Manual &amp; 50-Mod Porting Matrix:** [`docs/17-modding-sdk.md`](docs/17-modding-sdk.md)
- **CompatHub 103-Mod Matrix &amp; Auto-Yield Architecture:** [`docs/18-compathub.md`](docs/18-compathub.md)

<table>
  <tr>
    <td width="50%"><img src="docs/media/ui_0899_mods_compathub.jpg" alt="Cosmic Glass F9 Mod Manager showing SporeCoop CompatHub active with 103-mod detection, inline options, and 32-bit VA/LAA health bar"></td>
    <td width="50%"><img src="docs/media/ui_0899_mods_mismatch.jpg" alt="Cosmic Glass F9 Mod Manager highlighting a peer mod mismatch with Warn policy, Issues badge, and inline host-synced options"></td>
  </tr>
  <tr>
    <td><b>F9 Mod Manager &amp; CompatHub:</b> unified SDK/package/ModAPI inventory, inline options, peer status, and live 32-bit VA / 4GB LAA meter.</td>
    <td><b>Peer Mismatch Diff &amp; Policy:</b> instant missing-mod alerts across peers with `Warn` / `Strict` / `Allow` lobby policies and inline host-synced settings.</td>
  </tr>
</table>

---

## Install

You need **Spore with Galactic Adventures** from **GOG** or **Steam**, on **Windows** or **Linux** (Wine, Bottles,
Lutris, Proton). Every player installs the same SporeCoop version.

1. Download **`SporeCoopSetup.exe`** from [Releases](https://github.com/WoodyWizard/SporeCoop/releases/latest) and run
   it (on Linux: inside the game's Wine prefix, e.g. Bottles *Run Executable...*).
2. The setup detects your Spore + Galactic Adventures installation, lets you pick the latest release (or choose another
   version from the **Version to install** dropdown), downloads it from GitHub, and verifies its checksum.
   - **Steam note:** Galactic Adventures lives in its own folder, `steamapps\common\Spore 24720` (containing
     `SporebinEP1`). Base Spore's `steamapps\common\Spore` does not have it. If there is no `Spore 24720` folder,
     install the *Spore Galactic Adventures* DLC first.
   - Can't reach GitHub from the setup? Use `install.bat` from the release `.zip`, or see
     [Troubleshooting](docs/INSTALL.md#9-troubleshooting).
3. Start Spore: **Co-op** now appears in the galaxy menu.

**Updates:** SporeCoop checks GitHub Releases on startup and offers an in-game **Update** button (`[update] check=0` in
`mods\coop.ini` disables the check). `SporeCoopSetup.exe` and `install.bat` / `uninstall.bat` can also update or cleanly
remove the mod.

> [!NOTE]
> **Antivirus false positives:** some scanners flag `SporeCoopSetup.exe` or the `steam_api.dll` loader via heuristics.
> Every release is built transparently by GitHub Actions with `SHA256SUMS.txt` and signed build provenance
> (`gh attestation verify <file> --repo WoodyWizard/SporeCoop`). See
> [Antivirus warnings and verifying a release](docs/INSTALL.md#antivirus-warnings-and-verifying-a-release) and
> [SECURITY.md](SECURITY.md).

Full guide (Linux, manual install, port forwarding/Tailscale, RivaTuner note, Large Address Aware, uninstall):
**[docs/INSTALL.md](docs/INSTALL.md)**.

### Compatibility

SporeCoop runs Galactic Adventures (`SporebinEP1\SporeApp.exe`).

| Game version | Windows | Linux (Wine / Proton) |
|---|:---:|:---:|
| **GOG** (2024 update, current download) | ✅ | ✅ |
| **Steam** (Spore + Galactic Adventures) | ✅ | ✅ |
| **EA app / Origin / Disc / GOG 2016** | ❌ | ❌ |

GOG and Steam players play together seamlessly; every player should install the same SporeCoop release (`0.8.6` through
`0.8.99.1` are wire-compatible). Older GOG 2016 and EA app/disc builds are detected safely (the game still launches
normally, co-op stays off). Build hashes and full test matrix:
[INSTALL.md, compatibility details](docs/INSTALL.md#compatibility-details).

---

## How to play

### First time, hosting, and joining

1. **First launch:** Galaxy menu -> **Co-op** -> type your player name -> **Continue** (changeable later via *Change
   name*).
2. **Host:** click **Host a game** -> optionally enter a **Password** -> click **Host** (default UDP port `47810`).
   Share the displayed *Friends connect to:* address (hidden automatically when **Hide IP** streamer mode is on), pick
   **All together / All rivals / Custom** and tweak **Settings**, then load a save or start a new planet. Friends can
   join anytime.
3. **Guest:** click **Join a game**, select a game under *Games on your network* (password-protected lobbies show
   `[Locked]`), pick from *Recent servers*, or type an address (`100.64.12.7` or `alice-pc:47811`) -> **Join**. The
   host's world downloads and loads automatically.
4. **In the lobby:** click `>` next to your colour swatch to cycle colours, chat, mark **I'm ready**, or click **Close
   session** (host) / **Leave** (guest).

### In-game controls and commands

| Key / control | What it does |
|---|---|
| **F9** | Open or close the co-op window: *Players* & chat, *Settings* (with dropdowns), *Rivals / Race* (diplomacy, Influence, Starting Path picker, Chronicle), *Space*, *Send my world*, *Leave / Close session* |
| **Esc** | Close an open Settings dropdown, or close the **F9** co-op window cleanly without opening Spore's pause menu behind it |
| *My creature / cell: ... `< >`* | Pick your own creation from *My Creations* (Cell guests without saved cells get the 3 diet premades) |
| *I'm ready* | Vote to enter an editor or advance to the next stage |
| **Ctrl + Scroll** | Adjust third-person camera FOV in Creature and Galactic Adventures |
| *Report a problem* / `/bug <text>` | Mark a moment in every player's log and bundle a session report + clean screenshot (also in Esc pause menu) |
| `Ctrl+Shift+C` -> `coop status` | Print session diagnostics in the cheat console |
| `coop say <text>` | Send a chat message |
| `coop ping` | Ping the location under your cursor for teammates (Tribe, Civilization) |
| `coop give` | Transfer selected tribe members, vehicles, or the open city to a partner |
| `coop role 1`..`3` | Pick Civilization governor role: military, economic, religious |

**Example: two friends over the internet**

```text
Alice (GOG) and Bob (Steam) install Tailscale and the same SporeCoop 0.8.99.1 version.
Alice: Co-op -> "Alice" -> Host a game -> picks "All rivals" (or "All together") -> Host -> loads her planet.
       The lobby shows: Friends connect to: 100.64.12.7:47810
Bob:   Co-op -> "Bob" -> Join a game -> enters 100.64.12.7 -> Join.
       Alice's world loads automatically; Bob gets his own creature, tribe, nation, or emigrated Space homeworld.
Both:  Press F9 anytime for chat, Rivals diplomacy & Influence, Settings, or "I'm ready" to evolve.
```

---

## FAQ

<details>
<summary><b>Which game versions does it work with?</b></summary>

The current GOG (2024 update) and Steam builds of **Spore + Galactic Adventures**, on both Windows and Linux (Wine /
Proton). Steam and GOG players can play together because SporeCoop waits for SteamStub to unpack the game in memory and
verifies the code hash. EA app / Origin, disc, and older GOG 2016 builds are not supported yet (the game starts
normally with co-op disabled). See [INSTALL.md, section 2](docs/INSTALL.md#where-sporecoop-has-been-tested).

</details>

<details>
<summary><b>Do all players need their own copy of Spore?</b></summary>

Yes. Every player needs their own copy of Spore + Galactic Adventures (GOG or Steam) and the same SporeCoop version.

</details>

<details>
<summary><b>Why is my FPS low or capped at 30/60?</b></summary>

Make sure every player is updated to the latest **`v0.8.99.1`** release (press **F9 -> Update**), which includes the
native Windows Host & Guest CPU/FPS optimizations (`ReadRegionCache` + O(1) simulation caches) and 1-frame lower send
latency. Then open **F9 -> Settings -> Display -> Frame rate cap** and pick a fixed limit such as **`60`**, **`120`**,
or **`144 fps`** instead of **`Auto`** so SporeKit replaces Spore's coarse stock 16 ms frame limiter with a
high-resolution timer.

</details>

<details>
<summary><b>What if one player owns Creepy &amp; Cute Parts Pack and another does not?</b></summary>

SporeCoop detects missing parts on load and transparently substitutes lookalike parts from the base game instead of
crashing in the editor or in play.

</details>

<details>
<summary><b>What happens to my saves?</b></summary>

Your own saves are never overwritten. The host saves before sharing; guests store the host's planet in a dedicated save
slot (moving any existing guest save of that planet to `Games-sporecoop-backup` first). Proxy packmates and remapped
captains are stripped cleanly on save. If you later play on alone or host from that copy, it becomes your own save and
future worlds from that host go into a separate slot. After a host leaves, another player can click **Continue** in the
galaxy menu's Co-op window to resume hosting the shared world.

</details>

<details>
<summary><b>Can we play in different stages?</b></summary>

The host's planet decides the stage; a guest who joins from another stage or the galaxy menu is brought into the host's
world automatically. If you join a world that started past Cell, you can pick your own prior-stage consequence cards or
Space philosophy in **F9 -> Rivals**.

</details>

<details>
<summary><b>Does it modify original game files?</b></summary>

It replaces `steam_api.dll` with a small proxy loader (preserving the original as `steam_api_orig.dll`) and adds
`sporekit.dll`, a `mods/` folder, and `Data\SporeCoop.package`. Running `uninstall.bat` or `SporeCoopSetup.exe`
Uninstall restores everything cleanly.

</details>

<details>
<summary><b>Is it safe?</b></summary>

The entire source code is open in this repository, and every release is built by
[GitHub Actions](https://github.com/WoodyWizard/SporeCoop/actions) with signed attestations and `SHA256SUMS.txt`. The
mod opens UDP `47810` only while hosting, keeps its devkit TCP console **disabled by default** in normal play
(`console_enable=0`; when explicitly enabled for development, it binds exclusively to `127.0.0.1`, rejects HTTP
smuggling, and gates unsafe commands behind `allow_unsafe_commands=1`), validates every incoming world, adventure, and
creation file (strict path, size, and format checks) before writing to disk, hashes session passwords with a
per-connection SHA-256 challenge, and downloads updates exclusively from this repository's HTTPS GitHub Releases.

</details>

---

## Status and roadmap

**Current release: `v0.8.99.1`** ([latest release](https://github.com/WoodyWizard/SporeCoop/releases/latest)) - full
2-4 player co-op **and** Rivals mode across Cell, Creature, Tribe, Civilization, Space, and Galactic Adventures (plus
the Shared Adventure Editor), with the **Modding SDK v1.1**, **Cosmic Glass F9 Mod Manager**, bundled **103-Mod
`SporeCoop CompatHub`**, 100% 5-language UI coverage, zero-pause multiplayer, Rivals Fog-of-War privacy, and native
Windows performance optimizations.

Verified automatically on real game instances in a parallel Linux/Wine test lab:
- **1,600+ scenario test scripts** (+ regression twins, pixel-checked `ui_golden` snapshots, bad-network proxies, and
  ASan/UBSan/TSan + wire-fuzzer unit tests) covering real UI clicks, editors, bad networks, and rejoins
- **4-player full Cell-to-Galactic-Core bot campaigns** and **multi-hour AI-driven all-stage playtest marathons** for
  both **Together** and **Rivals** modes
- **2,200+ resolved bug & feature tickets**, each tracked with repros and regression checks
  ([docs/tickets](docs/tickets/README.md))

Known issues: [docs/known-issues.md](docs/known-issues.md) · Early stability methodology:
[docs/stability-report.md](docs/stability-report.md).
Found a bug? Type `/bug <what happened>` in co-op chat and follow [docs/REPORTING.md](docs/REPORTING.md).

**Roadmap:**
- [x] **Co-op Galactic Adventures & Shared Adventure Editor** (shipped in `0.7.99` / `0.8.0`, expanded to 14 subsystems & `Test Play` in `0.8.7`)
- [x] **Rivals mode across all 5 stages** with diplomacy, Influence, drafts, Chronicle & independent evolution (shipped
  in `0.8.0` - `0.8.1`)
- [x] **5-language UI (EN / RU / HU / ES / ZH), Streamer Mode & Settings dropdowns** (shipped in `0.8.1.2` - `0.8.5`, 100% string coverage in `0.8.8`)
- [x] **Native Windows Host & Guest FPS overhaul & seamless guest away-play** (shipped in `0.8.3` - `0.8.5`)
- [x] **Full stage action parity, Rivals Fog-of-War privacy & deep ABI/gameplay hardening** (shipped in `0.8.6` - `0.8.9.1`)
- [x] **Zero-pause multiplayer, all-stage UI parity, retail binary cross-audits, default-off console & 58.3% smaller binary** (shipped in `0.8.10` - `0.8.14`)
- [x] **Cosmic Glass F9 UI, Unified HUD, Visual Creations Gallery, Modding SDK v1.1, F9 Mod Manager & bundled 103-Mod CompatHub** (shipped in `0.8.17` - `0.8.99.1`)
- [ ] Easier internet play (built-in NAT traversal / relay without VPN or manual port forwarding)
- [ ] Testing and support for the EA app build, plus Steam online overlay verification
- [ ] Expanded 4-player stress tests for co-op Galactic Adventures and cross-stage mixed Together/Rivals campaigns

---

## Community

<img src="docs/media/icon.svg" alt="SporeCoop icon" width="76" align="right">

Join the **[SporeCoop Discord](https://discord.gg/7Yre7u4b8x)** to find friends to evolve (or rival!) with, get setup
help, share worlds and creations, and suggest new features.

For bug reports with logs or crash zips, please open a
[GitHub issue](https://github.com/WoodyWizard/SporeCoop/issues/new/choose) ([how to report](docs/REPORTING.md)).

---

## Building from source

SporeCoop is cross-compiled on Linux with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (32-bit Windows targets)
and tested under Wine/Bottles.

```bash
git clone https://github.com/WoodyWizard/SporeCoop.git
cd SporeCoop
make LLVM_MINGW=/path/to/llvm-mingw   # steam_api.dll, sporekit.dll, coop.dll, SporeCoop.package, SporeCoopSetup.exe
make test                             # unit tests (netcode, save format, settings, Rivals) + symbol check
tools/package.sh                      # out/dist/SporeCoop-<version>.zip
```

| Part | What it is | Where |
|---|---|---|
| `loader` | `steam_api.dll` proxy that bootstraps SporeKit inside the game | [`loader/`](loader/) |
| `SporeKit` | In-game runtime: symbols, hooks, console, input, hot reload, frame limiter, crash & hang logs | [`sporekit/`](sporekit/), [`sdk/`](sdk/include/) |
| `coop` | Multiplayer mod: sessions, world sharing, Together & Rivals modules per stage, Shared Adventure Editor, 5-language native UI | [`mods/coop/`](mods/coop/) |
| `installer` / `updater` | `SporeCoopSetup.exe` GUI installer (with version selector) and in-game HTTPS updater | [`installer/`](installer/), [`updater/`](updater/) |
| `symbols` | Game function addresses for GOG 2024 / Steam (2,413 ModAPI ported + 1,543 verified overrides) | [`data/symbols/`](data/symbols/) |
| `tests` | Scenario tests, 4-player campaign bots, AI playtest runner, chaos bot, bad-network proxy, and parallel test lab | [`tools/tests/`](tools/tests/), [`tools/lab.py`](tools/lab.py), [`tools/ai_playtest.py`](tools/ai_playtest.py) |

Developer docs: [architecture](docs/01-architecture.md) · [netcode](docs/04-netcode.md) ·
[reverse engineering](docs/05-re-notes.md) & [per-stage notes](docs/re/) · [Rivals design](docs/11-rivals.md) ·
[testing](docs/06-testing.md) · [dev pipeline](docs/10-dev-pipeline.md) · all in [docs/](docs/README.md).
Contributions are welcome: please open an issue first for larger changes.

---

## Code signing policy

Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

- **Committers and reviewers:** [WoodyWizard](https://github.com/WoodyWizard) (repository owner and maintainer)
- **Approvers:** [WoodyWizard](https://github.com/WoodyWizard) (repository owner and maintainer)
- **Privacy policy:** This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it. See the full [Code signing policy & Privacy policy](SECURITY.md#code-signing-policy) for details on peer-to-peer UDP play, optional read-only GitHub release checks (`[update] check=0` to disable), and release verification.

---

## Credits

- Created and maintained by [WoodyWizard](https://github.com/WoodyWizard).
- Function names and base addresses ported from [Spore ModAPI](https://github.com/Spore-Community/Spore-ModAPI) by the
  Spore modding community; function hooking powered by [MinHook](https://github.com/TsudaKageyu/minhook). Full details
  and licenses: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- Special thanks to the community forks and contributors whose ideas and reverse-engineering notes helped inspire
  features in `0.7.16`-`0.8.0`: `SporeCoop-Lineages` (@PandizeLive), IltonBJSilva, `SporeCoopGA`, and `SporeCoopNVST`.
- Spore is a trademark of Electronic Arts Inc. SporeCoop is an unofficial fan mod, not affiliated with or endorsed by
  Electronic Arts or Maxis. It contains no game files.

Licensed under the [MIT license](LICENSE).

<!-- support:bottom:start -->
## ☕ Support the author

If SporeCoop brings back great memories with friends, you can support ongoing development here - it really helps keep
the project going:
- Buy Me a Coffee: **https://buymeacoffee.com/chamomilewoods**
- Crypto (NOWPayments): **https://nowpayments.io/donation/chamomilewoods**

<a href="https://buymeacoffee.com/chamomilewoods"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy Me a Coffee" height="50"></a>
&nbsp;
<a href="https://nowpayments.io/donation/chamomilewoods"><img src="https://nowpayments.io/images/embeds/donation-button-black.svg" alt="Donate with Crypto via NOWPayments" height="50"></a>
<!-- support:bottom:end -->
