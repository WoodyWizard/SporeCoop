# Changelog

## [Unreleased]

## [0.8.99.1] - 2027-01-02

Real-world **117-Mod Live Matrix, Multi-Mod Cross-Testing & 111-Mod Mega-Stack Hardening** patch release. Tested **117 real community Spore mods** (98/103 catalog mods plus 19 bonus popular mods) with real **Rosalie241/SporeModLoader + Spore-ModAPI v2.5.588**, **Ribosome v0.1.3**, and **SporeEat 0.19.429** live in parallel Host+Guest Wine co-op sessions (isolated, 6 curated cross-mod stacks, real asymmetric Host-vs-Vanilla Guest, and a **111-mod simultaneous Mega-Stack across all 5 stages**), fixing every SporeCoop/SporeKit/CompatHub interoperability bug uncovered. Fully wire-compatible with `0.8.6` through `0.8.99` peers.

### Fixed
- **SporeModAPI Deferred Hook Coexistence (`sporekit/hooks.cpp`, `sporekit/gamehooks.cpp`, `sporekit/d3d9hook.cpp`)**:
  - When an external SporeModAPI / SporeModLoader runtime is detected, SporeKit now defers non-boot mod hooks on `SporeApp.exe` until the first main-loop tick / `Present` after `App::cSporeApp::Init` returns, then installs all deferred hooks in a single batched `0xCC` gate window (~60 ms total instead of ~27 s).
  - Resolves startup prologue-verification refusals in strict ModAPI DLLs such as **Beatuy!SpaceStage** and **Civ Challenge** while cleanly chaining MinHook over Microsoft Detours across all 546 gameplay hooks (`0 failed`, `0` hook collisions).
- **SporeEat 0.19.429 Creature Despawn Crash (`mods/coop/game.cpp`)**:
  - Zeroed `cCombatant::mHealthPoints` (`+0x5E0`) on creature puppets (`noun == 0x18EB45E`) right before `cGameNounManager::DestroyInstance` when `SporeEat.dll` is loaded, preventing a guest crash (`0xC0000005` at `SporeEat.dll+0x11E96A`) after `coop.leave` / puppet despawn when `SporeEat`'s aqua tracker polls liveness via `mHealthPoints` before invoking `cSpatialObject` virtuals.
- **SporeBorderless.dll Coexistence (`sporekit/focus.cpp`)**:
  - Detected `SporeBorderless.dll` dynamically without clobbering the user's `borderless` preference, deferring SporeKit window-style overrides while `SporeBorderless.dll` is loaded and resuming automatically if unloaded.
- **CompatHub Real-World Detection, Specificity & Loader Scanning (`mods/compathub/`, `mods/coop/modsdk.cpp`)**:
  - Added real shipped filename patterns across 20 popular community mods (`Flexible Camera`, `Multiple Save Files`, `3D Cell Editor`, `Creature Stage Extender`, `CreaturePartUnlockAPI`, `Tribal Village Freedom`, `Space Enhancement Mod`, `Hidden Cell Parts`, `Branching Evolution`, `Better Editor Camera Alignment`, `Building Base Rotation`, `SporeModAPI.combined.dll`, `Spore NEXT / High-Res Planets`, `Auto Skip Intro`, `No Joker Badge`, `Planet Buster No Grudge`, `Faster Space Travel`, `Infinite Colony Incredi-Pak`, `Infinite Adventure Complexity`, `Adventure Slot Page Expander`), bringing real shipped-file matching to **98/98** available catalog mods.
  - Added explicit pattern specificity scoring (path-scoped > exact `.dll`/`.package` basename > literal substring > wildcard) so narrow mods such as `BetterSpore_NoOpeningMovie.package` (`#82`) and `Adventure_InfiniteComplexity.package` (`#96`) never false-trigger broader profiles (`#4 betterspore` / `#17 infinite-complexity`), and unrelated texture packs (`2xCreatureTextures.package`) never false-trigger `#35`.
  - Extended CompatHub and ModSDK directory scanners to recognize `<game_root>/SporeModLoader/{CoreLibs,ModLibs}` (gated strictly on active SporeModLoader/SporeModAPI load so leftover uninstalled packages never pollute Strict manifests) and `<game_root>/bp1content/` (detecting GOG 2024's bundled Creepy & Cute DLC `#55`).
- **Ribosome + 4GB LAA Guidance Consistency (`mods/coop/coop_ui.cpp`, `mods/coop/i18n.cpp`, `mods/compathub/compathub_shim_d3d_sys.cpp`)**:
  - Unified the F9 Mods memory bar tooltip (across all 5 UI languages) and CompatHub's 4GB LAA memory monitor when `ribosome.dll` is loaded, warning that Ribosome may require an unpatched `SporeApp.exe` (applying the 4GB/LAA patch can break its executable hash check).

## [0.8.99] - 2027-01-02

Major **Modding SDK v1.0 + v1.1**, **Cosmic Glass F9 Mod Manager**, **Bundled 103-Mod `SporeCoop CompatHub`**, **AI Agent Modding Documentation Suite**, and **Full UI Redesign Polish** pre-0.9 milestone release. Introduces a full cross-compiler multiplayer modding platform, in-game mod inventory and peer mismatch management, out-of-the-box compatibility for 103 verified Spore community mods, and comprehensive code & visual audit hardening across the entire UI. Fully wire-compatible with `0.8.6` through `0.8.18` vanilla peers (Family 11 `CAP_MODS` packets are gated cleanly behind capability negotiation).

### Added
- **SporeCoop Modding SDK v1.0 + v1.1 (`sdk/include/sporecoop_mod_sdk.h`, `sdk/include/sporecoop_mod.hpp`)**:
  - Cross-compiler C99 ABI (`sporecoop_mod_sdk.h`, `__cdecl`, explicit struct sizing & `SC_SDK_HAS` feature checks) plus an optional C++17 RAII wrapper (`sporecoop_mod.hpp`) supporting both native `mods/coop_mods/<id>/` SDK DLLs and single-player-safe 32-bit MSVC Spore ModAPI bridges (`sporecoop_try_connect(1)`).
  - **100 API methods** across 12 domains (Manifest/Claims, Session/Peers, Networking/Blobs, Typed Hooks, Limit Guards, World Store & Files, UI/Options/i18n/HUD, Game/Puppet/WorldObj/Creations, D3D9 Overlay Coexistence, DBPF/PropManager, Console/Diagnostics, Memory/LAA).
  - **65 typed hooks** across every stage, editor, networking, save, creation, and render lifecycle, plus **9 cooperative limit guards** (cities, colonies, nests, pack, tribe, GA props/text, planet scale, spices) with automatic multi-mod max-value arbitration and clean session reset.
  - **Family 11 Wire Protocol (`CAP_MODS`)**: `MSG_MOD_MANIFEST`, `MSG_MOD_NET`, `MSG_MOD_SYNC`, and `MSG_MOD_BLOB` with trailing-byte handshake compatibility so vanilla `0.8.6`-`0.8.18` peers connect cleanly without protocol breaks.
  - **All 6 SDK v1.1 Total-Conversion Extensions**:
    1. Content-addressed P2P binary blobs up to **8 MiB** (`MSG_MOD_BLOB`) with SHA-256 verification and rate/quota guards.
    2. Per-world persistent binary files up to **4 MiB/file** scoped cleanly to the active co-op planet save.
    3. **20 Hz puppet pose extensions** plus diving, swimming, and flight pose hooks for custom locomotion mods.
    4. Replicated custom world objects (**up to 4,096** per world) with host authority and spatial/owner updates.
    5. Creation transfer sidecars so mods can attach extra metadata/assets alongside synced `.png` creations.
    6. D3D9 overlay coexistence (`d3d_inside_overlay()` + `SC_HOOK_D3D_RESET`) plus `mLibs` external ModAPI discovery and paginated **4,096-mod manifests**.
- **Cosmic Glass F9 Mod Manager (`F9 -> Mods`)**:
  - Accessible both before a session on the **Connect** screen and inside the active **Lobby**, displaying a unified inventory of native SDK DLLs, managed `.package` packs, and external ModAPI / Ribosome loaders with category filter pills (`All`, `Co-op SDK`, `Packages`, `External`, `Issues`) and live search.
  - Live **32-bit VA / 4GB Large Address Aware (LAA)** memory health bar with severity indicators when heavy texture/overhaul packs approach 32-bit address limits.
  - Inline declarative **Mod Options** panel supporting toggles, `< >` numeric steppers, paginated option lists, and dropdown choices (local and host-synced), alongside **Peer Sync Status** mismatch diff matrices, host mismatch policy selector (`Warn` / `Strict` / `Allow`), **Copy Mod List**, **Open Folder**, and full 5-language localization (`EN` / `RU` / `HU` / `ES` / `ZH`).
- **Bundled Default `SporeCoop CompatHub` (`mods/compathub/`)**:
  - Ships enabled by default in the release zip, `.pack`, and `SporeCoopSetup.exe` (with zero overhead on vanilla installs and clean preservation of user mods during updates/uninstalls).
  - Catalogs and automatically detects **103 verified Spore mods**: the top 100 popular community mods (Dark Injection, SRNS, Solar Spore, BetterSpore, PlatinumSpore, RattlerSPORE, CamBen Color Pack, Bot Parts, Creepy & Cute, Unlimited Colonies, Expanded Vanilla Party, and more) plus Discord community flagships **`SporeEat 0.19.429` / `Spainter` / No Man's Spore**, **`Ribosome`**, and **`Spore Molecular Stage`**, verified **103/103 isolated live in Wine** (`tools/tests/coop_mods_103.py`).
  - Automatically requests cooperative limit guards and activates zero-edit runtime shims without modifying third-party mod files, including `SporeEat` Spainter DDS terrain-paint P2P sync, diving/flight puppet pose sync, Build-mode world objects sync, and per-world save-file sync (`saves/game_*.txt`, `foods_*.txt`, `creatures_*.txt`).
  - **4-Layer Native-First Auto-Yield Priority**: official SDK or ModAPI-bridge implementations automatically supersede CompatHub shims via automatic ID/name matching, explicit `@claim:compathub.yield.<slug>` claims, `+500` fallback hook priority, and dynamic hot-yield.
- **AI Agent Modding Documentation Suite & Tooling**:
  - Added reusable AI coding agent skill [`.agents/skills/sporecoop-modding/SKILL.md`](.agents/skills/sporecoop-modding/SKILL.md), SDK landing page [`sdk/README.md`](sdk/README.md), complete agent playbook [`sdk/AGENTS.md`](sdk/AGENTS.md), copy-paste porting prompts & top-10 pitfalls [`sdk/AI_PROMPT.md`](sdk/AI_PROMPT.md), full Modding SDK manual [`docs/17-modding-sdk.md`](docs/17-modding-sdk.md), CompatHub 103-mod matrix [`docs/18-compathub.md`](docs/18-compathub.md), example mods (`sdk/examples/hello_coop_mod/`, `sdk/examples/modapi_bridge_example/`), and manifest validator `tools/mod_validate.py`.

### Changed & Improved
- **Full Cosmic Glass UI Redesign Polish**:
  - Polished responsive layouts across **Lobby** (1280x720 2-column players/chat + creation spotlight & actions), **Creations Gallery** (clean 2x4 3D thumbnail grid with tier indicators and search), **Settings**, **Mods Manager**, **800x600 compact mode**, and the top-right **HUD Dock & Notifications**.
  - Updated installer (`SporeCoopSetup.exe`, `install.bat`, `uninstall.bat`), in-game updater allowlists, and `package.sh` / `repack_signed.sh` / `symbols_pack.sh` to bundle, version-stamp, and cleanly maintain `mods/coop_mods/sporecoop.compathub/compathub.dll`.

### Fixed
- **Astra 6.3 Pre-Release Code & Visual Audit Hardening**:
  - Resolved all **9 P0** and **27 P1** code audit findings across SDK core (`modsdk.cpp`, `modsdk_types.cpp`, `modsdk_hooks.cpp`), SporeKit export lookup, manifest validator (`mod_validate.py`), gameplay/D3D9 hook bridges, CompatHub shims/quotas/packaging, and per-world hydration/DoS defenses.
  - Resolved all **visual P0/P1** findings across Waves 6C-6E: exact HWND-to-UTFWin coordinate click scaling, 1280x720 line pitch and left alignment, Policy/Rescan/Copy/Folder button spacing, 800x600 description wrapping, gold active-tab contrast, RU and 5-language mod option translations, Galaxy offline notice dismissal after F9 close, and refreshed pixel-checked `ui_golden` references.

## [0.8.18] - 2026-12-31

**Unified Cosmic Glass HUD + Slim Coalesced Notifications** polish release. Replaces the legacy top-right debug status block and bulky notification banners with one cohesive, unobtrusive right-side Cosmic Glass dock, drastically reducing on-screen clutter while keeping every important multiplayer cue crisp and legible. Fully wire-compatible with `0.8.6` through `0.8.17`.

### Changed & Improved
- **Unified Cosmic Glass Top-Right HUD & Notification Dock**:
  - Replaced the raw black D3D9 top-right status block with a native translucent 9-slice **Cosmic Glass** card (`hud_dock_host.png` / `hud_dock_guest.png`, `hud_dot.png`) matching the F9 UI and respecting the user's **Menu glass opacity** (`Light` / `Medium` / `Deep`) setting.
  - Removed noisy gameplay clutter from the HUD: dropped raw port numbers, dropped `joint hits / rescues / hits` debug counters from normal play (still available in `coop.team`), and hid `Pack: alone | rescue no partner` when playing solo (`1/4` collapses to a compact `400x56 px` pill with a subtle `F9` hint).
  - Added glowing per-player co-op color dots, warm champagne-gold local-player highlighting, dynamic name/stage width allocation (so `, other world` and localized editor names stay untruncated across all 5 languages), and compact 5-language HUD headers (`EN` / `RU` / `HU` / `ES` / `ZH`).
- **Slimmer, Calmer, Coalesced Notifications**:
  - Redesigned all 7 notification kinds as 9-slice Cosmic Glass strips with crisp non-stretching `20x20` frosted micro-icons (`toast_icon_*.png`), slimmer `400 px` width (down from `560 px`), tighter `36/52/68 px` adaptive heights (down from `58/78 px`), and aligned typography docked directly `4 px` beneath the HUD card (or anchored cleanly at `y = 58` when HUD is off).
  - Added 5-language in-place category coalescing (`dna`, `resource`, `host_busy`, `autosave`, `parts`, `combat_tip`, `own_progress`) so rapid routine events update one card in place instead of piling 4-5 banners on screen, lowered `kMaxVisible` from `5` to `4`, shortened routine lifetimes (`3.8-5.0 s`), added smooth fade/slide animations, and prioritized keeping active `danger` / `vote` / `social_prompt` alerts visible under bursts.

### Fixed
- **Viewport Downscale Re-Centering & HUD Overlay Lifecycle**:
  - Reconciled UTFWin root `real_area()` against backbuffer `screen_size()` in both `coop_ui` (`place_window`) and `notify`, keeping F9, the HUD card, and notifications cleanly inside the viewport after `Renderer_SetVideoMode` resolution changes (`BUG-0113`).
  - Hid the HUD immediately on `coop.overlay off`, pause menus, Spore Guide, and History even when `g_local == nullptr`, propagated F9 open state immediately to toast cover (eliminating the 200 ms pop-over window), and snapped toasts downward cleanly whenever the HUD expands.

## [0.8.17] - 2026-12-31

Major **Cosmic Glass F9 UI Redesign**, **Visual Creations & Models Gallery**, and **Real-Playthrough Polish** release featuring a responsive translucent fullscreen co-op overlay, visual thumbnail picker for creatures/cells/ships/buildings/vehicles/outfits, expanded Display/Performance/Network settings, and **16 verified bug fixes (`BUG-2247` through `BUG-2262`)** from a full audio+video co-op playthrough audit. Fully wire-compatible with `0.8.6` through `0.8.16`.

### Added
- **Cosmic Glass F9 Fullscreen Overlay**:
  - Redesigned the F9 co-op window into a responsive ~90% viewport translucent **Cosmic Glass** overlay with 9-slice procedural assets (`data/ui/*.png`), dark translucent backdrop scrim, glass cards, pill navigation tabs (`Lobby`, `Creations`, `Settings`, plus `Rivals` / `Space` when active), animated fade-in, rounded player color swatches, and clean English/Russian/Hungarian/Spanish/Chinese layout.
  - Added mouse-wheel scrolling via SporeKit (`SK_EV_WHEEL`) and live spotlight thumbnail preview of your active creation inside the Lobby.
- **Visual Creations & Models Gallery**:
  - Replaced text-only arrow cycling with a dedicated **Creations** tab featuring a 3D thumbnail grid (`Creatures`, `Cells`, `Spaceships`, `Civ & Buildings`, `Outfits`), live search box, sub-category filter (`Land / Sea / Air / Hall / House / Factory / Entertainment`), pagination, gold active-selection frame, and tier-lock indicators with tooltips.
  - Added one-click selection across all 5 categories, keeping quick `<` / `>` arrows and full backward compatibility.
- **Expanded Display, Performance & Network Settings**:
  - Reorganized Settings into 5 category tabs (`All`, `Gameplay`, `Stages`, `Display & UI`, `Network & Library`).
  - Added new local client controls: **VSync** (`Auto` / `On` / `Off`, live D3D9 presentation control via SporeKit), **Background mode (Alt-Tab)** (`On` / `Off`), **Menu glass opacity** (`Low` / `Medium` / `High`), **Menu animations** (`On` / `Off`), **Toast notifications** (`On` / `Off`), **HUD status overlay** (`On` / `Off`), alongside **Frame rate cap**, **Borderless window**, **Third-person FOV**, **Hide IP (streamer mode)**, and **Language**.

### Fixed
- **Silent Co-op Saves & Exit Modal Safety (`BUG-2259`)**:
  - Routed co-op world-share and autosave writes through Spore's native silent save path (`0x0689C9B9` via `IMessageManager::MessageSend` outside `Present()`) so automatic saves no longer pause gameplay or pop up the `"The game on planet X is saved."` modal dialog (`world.silent_save`), and hardened `via_menu_tick` against stuck exit modals.
- **Creature Stage, Nest Migration, Social & Puppets (`BUG-2247`, `BUG-2248`, `BUG-2249`, `BUG-2250`, `BUG-2251`, `BUG-2252`, `BUG-2258`)**:
  - Prevented Guests from getting permanently stuck unhatched inside an egg when the Host migrates nests while the Guest is in the Creature Editor: gated `o_JoinNestHerd` during egg/cinematic states, paused `g_pending_migrate` TTL in editors/eggs/cinematics, and added an orphaned-egg recovery watchdog (`BUG-2247`).
  - Extended Creature Together mate-nest eligibility (`h_NestHerdFor`) to own-species Guests during pending migrations and suppressed misleading cross-species mate-call hearts on the Host (`BUG-2248`).
  - Deferred `nest::on_eat` egg state and diplomacy mutations out of D3D9 `Present()` onto `sk_post_outside_frame` (`BUG-2249`).
  - Protected all non-hostile herdmates in a socializing herd from switching `mpAvatar` aggro onto a non-attacking partner puppet during Host social performances (`BUG-2250`).
  - Verified that `social::apply_success` actually advanced species relation/progress after `ApplyEvent(3)` and guarded hostile relations (`rel == 2 || rel == 5`) (`BUG-2251`).
  - Gated premature `"plays its own species"` and `"appeared in the world"` notices while a Guest is still loading, in a cinematic, or unhatched, and visually hid partner Creature puppets during local Creature cinematics without despawning them (`BUG-2252`).
  - Fixed downed Creature KO collapse loops (play collapse animation `0xF14FAA46` once and hold native lying pose `0x05807346`), added explicit `"no partner"` rescue readiness when alone, aligned rescue range (`15 m`) with `teamplay`, and counted Guest KO revives in `teamplay` counters (`BUG-2258`).
- **Cell Stage Combat, Respawn, Editor Food & Motion (`BUG-2253`, `BUG-2254`, `BUG-2255`, `BUG-2256`)**:
  - Blocked Galaxy Menu (`Stage::None`) War diplomacy from leaking into Cell Together mode and protected Cell mating cutscenes from networked PvP and combat hooks (`BUG-2253`).
  - Added 3.0-second Cell spawn invulnerability on vanilla respawn and `join_after_load` teleport, enforced `kInvuln` across Cell combat hooks (`chunk`, `h_Break`, `h_Swallow`, `h_Zap`, `h_ExecInter`), and added predator-safe 8-angle spawn selection (`BUG-2254`).
  - Buffered Guest Cell food during the 1-2 second Host Cell Editor entry window so meals are no longer dropped as `"refused away"`, and displayed actual DNA deltas (`+N DNA`) instead of raw food counts in meal toasts (`BUG-2255`).
  - Preserved `vel`, `prev_pos`, and motion state on Cell puppets for smooth flagella/cilia animation and exported `cellsync::screen_faded_or_transitioning()` to hide HUD overlays during Cell fade transitions (`BUG-2256`).
- **Effects, Votes, HUD & F9 UI Polish (`BUG-2257`, `BUG-2260`, `BUG-2261`, `BUG-2262`)**:
  - Filtered all 9 binary-verified parameterized Swarm `cEffectText` effects on both TX and RX (`effects.cpp`, `mirror_fx.cpp`), eliminating floating green `"1234"` placeholder text over partner puppets (`BUG-2257`).
  - Quieted `Cell -> Creature` landfall arrival waits (no redundant second vote prompt or forced F9 popup), localized stage names in vote headers, split initiator vs non-initiator notices, and dismissed stale vote toasts immediately when a vote ends or drops (`BUG-2260`).
  - Enforced strict 1:1 mutual exclusion between world-space player nametags and off-screen edge arrows so a player never shows both labels simultaneously (`BUG-2261`).
  - Yielded auto-opened F9 behind native Spore confirm/save modals (`0x06318E78`), closed F9 on fullscreen History open, renamed the Rivals header to `"Stage Modes"`, displayed stage-specific editor labels (`Cell Editor`, `Creature Editor`, etc.), immediately uncovered queued DNA toasts upon exiting an editor, and polished Russian and 5-language UI phrasing (`BUG-2262`).

## [0.8.16] - 2026-12-30

Comprehensive reliability, persistence, lifecycle, UI, and architecture hardening release resolving **115 verified tickets (`BUG-2132` through `BUG-2246`)**, verified by a full **1,270 / 1,270 live Wine `nightly` sweep** (0 crashes, 0 caught faults), full ASan/UBSan/TSan host tests, and libFuzzer protocol runs. Fully wire-compatible with `0.8.6` through `0.8.15`.

### Fixed
- **Core Persistence, Saves, Lifecycle & SporeKit Task Pump (`BUG-2134`, `BUG-2135`, `BUG-2144`, `BUG-2145`, `BUG-2150`, `BUG-2153`, `BUG-2161`, `BUG-2169`, `BUG-2170`, `BUG-2192`, `BUG-2214`, `BUG-2215`, `BUG-2216`, `BUG-2219`, `BUG-2221`, `BUG-2225`, `BUG-2226`, `BUG-2227`, `BUG-2230`, `BUG-2231`, `BUG-2232`)**:
  - Distinguished transient read/profile-folder lookup errors from empty files so temporary Windows I/O hiccups never reset settings, progress links, or rejoin identity (`BUG-2135`, `BUG-2153`, `BUG-2215`); kept pending world shares/autosaves atomic and accurate (`BUG-2144`, `BUG-2145`, `BUG-2161`, `BUG-2169`), preserved first-named store progress and prevented offline-record eviction of live players (`BUG-2170`, `BUG-2227`), and bound guest DNA/Civ wallets and out-of-session saves strictly to their verified save slots and sessions (`BUG-2134`, `BUG-2150`, `BUG-2226`, `BUG-2232`).
  - Made lifecycle state resets exception-safe and strictly ordered for nested deferred observers (`BUG-2214`, `BUG-2216`), ordered `wsync` world-state snapshots by generation and deduplicated marker rows (`BUG-2230`, `BUG-2231`), and introduced owned outside-frame task payloads, per-frame pump wakeup coalescing/budgets, and ordinary task execution past a frame-only head (`BUG-2219`, `BUG-2221`, `BUG-2225`).
  - Deferred Win32 borderless style mutation when initial placement capture fails and added fallback rect recovery when turning borderless mode off (`BUG-2192`).
- **Space Stage, Colonies, Armada, Finale & Creations (`BUG-2132`, `BUG-2133`, `BUG-2136`, `BUG-2141`, `BUG-2143`, `BUG-2165`, `BUG-2177`, `BUG-2182`, `BUG-2191`, `BUG-2199`, `BUG-2206`, `BUG-2212`, `BUG-2241`, `BUG-2245`)**:
  - Eliminated the 50+ second `kDesignNotOwn` Space ship mirror livelock so guest ship mirrors and missing-pack fallbacks spawn immediately without waiting on host resend cooldowns (`BUG-2245`).
  - Fixed multi-star Space colony restore batching, late restore replies, multi-city spice collection overwrites, and joining-guest replay ordering (`BUG-2132`, `BUG-2133`, `BUG-2141`, `BUG-2143`), preserved queued Space terraforming replays across off-planet/outside-Space visits (`BUG-2199`, `BUG-2241`), gated Space diplomacy snapshots against stale replay (`BUG-2191`), fenced partner ship flags and deferred tool-charge gifts (`BUG-2136`, `BUG-2212`), kept pending Together Staff of Life gifts per world across Core visitor departure (`BUG-2206`), cleanly reset Armada waves/delegations/timers on terminal transitions and validated delegated launches separately (`BUG-2177`, `BUG-2182`), and pruned paced creation relays across all destinations on owner departure (`BUG-2165`).
- **Civilization, Tribe, Creature & Cell Gameplay (`BUG-2137`, `BUG-2140`, `BUG-2142`, `BUG-2146`, `BUG-2147`, `BUG-2148`, `BUG-2151`, `BUG-2152`, `BUG-2155`, `BUG-2160`, `BUG-2163`, `BUG-2164`, `BUG-2166`, `BUG-2168`, `BUG-2171`, `BUG-2173`, `BUG-2181`, `BUG-2185`, `BUG-2186`, `BUG-2187`, `BUG-2188`, `BUG-2189`, `BUG-2190`, `BUG-2193`, `BUG-2196`, `BUG-2197`, `BUG-2198`, `BUG-2200`, `BUG-2201`, `BUG-2202`, `BUG-2203`, `BUG-2204`, `BUG-2205`, `BUG-2207`, `BUG-2208`, `BUG-2209`, `BUG-2210`, `BUG-2211`, `BUG-2213`, `BUG-2220`, `BUG-2222`, `BUG-2223`, `BUG-2229`, `BUG-2233`, `BUG-2237`, `BUG-2238`, `BUG-2239`, `BUG-2242`, `BUG-2243`, `BUG-2244`, `BUG-2246`)**:
  - **Civilization:** kept Together-mode failed-build refund backing non-negative across shared income while capping sell credits (`BUG-2243`), settled newcomer funding on actual clamped contributions (`BUG-2146`), kept deferred City Planner updates ordered across closing frames (`BUG-2148`), preserved governor role timers and F9 economic-governor reclaim (`BUG-2163`, `BUG-2164`), cleared stale `civ.guest_editors` return guards on leave (`BUG-2239`), fenced same-pass Civ slot reuse (`BUG-2222`), and kept Civ Rivals majority decisions, nation owner records at the limit, and alliance/influence/draft isolation intact across reloads and campaigns (`BUG-2186`, `BUG-2190`, `BUG-2211`, `BUG-2238`).
  - **Tribe:** bound Together baby buys, payments, and newborns to buyer slot incarnation without double-charging (`BUG-2160`, `BUG-2166`), preserved deferred host Tribe food across editor visits and separated unrealized guest food (`BUG-2208`, `BUG-2209`), fixed Tribe Rivals village adoption, conquest credit, offline double-assignment, and totem-segment preservation (`BUG-2140`, `BUG-2152`, `BUG-2155`, `BUG-2168`, `BUG-2173`), bypassed party difficulty scaling during synthetic hut fells (`BUG-2242`), and fixed `test_hang_apply` for Tribe citizens (`BUG-2246`).
  - **Creature, Social & Species Line:** bound `species_line` store authority to the active campaign while preserving host-authoritative `kStored` across guest `kMenu`/world reloads and Space design publication (`BUG-2203`, `BUG-2204`), unified full species snapshot limits and scoped delayed solo handoffs/events and DNA goal exemptions to participant identity (`BUG-2185`, `BUG-2188`, `BUG-2196`, `BUG-2202`), fenced deferred nest migrations, guest pack rebinds/detachment, cocoon effects, avatar FX bursts, and same-pass slot reuse (`BUG-2142`, `BUG-2189`, `BUG-2205`, `BUG-2207`, `BUG-2210`, `BUG-2220`, `BUG-2223`, `BUG-2237`), and prevented out-of-order poses and recycled slots from inheriting prior stances, cooldowns, or spending notices (`BUG-2137`, `BUG-2151`, `BUG-2171`, `BUG-2201`, `BUG-2213`, `BUG-2229`).
  - **Cell & Rivals:** prevented `cell.refused_tiles` world-open reset from wiping freshly refused `RebuildLevel` tiles before `solo_refill_start` (`BUG-2244`), kept per-connection Cell meal IDs and host food/spend ACKs aligned across reloads (`BUG-2147`), fixed Cell Together partner poison-cloud damage scaling (`BUG-2200`), prevented stale Cell cards from blocking subsequent planets (`BUG-2181`), and fixed Rivals NPC protection, finish-order tiebreaks, chronicle tie reporting, and stage-origin preservation on `Continue` (`BUG-2187`, `BUG-2193`, `BUG-2197`, `BUG-2198`, `BUG-2233`).
- **Galactic Adventures & Shared Adventure Editor (`BUG-2149`, `BUG-2154`, `BUG-2158`, `BUG-2159`, `BUG-2162`, `BUG-2167`, `BUG-2172`, `BUG-2178`)**:
  - Preserved confirmed Collect goal progress across leader handoffs and late joins (`BUG-2158`, `BUG-2159`), enabled newly elected Guest Run Leaders to broadcast scenario updates (`BUG-2178`), prevented departed captains from reviving the leader or double-counting goals across leadership changes (`BUG-2154`, `BUG-2162`), kept Adventure vehicle streaming from permanently skipping vehicles (`BUG-2167`), rebased new guest markers after Act 1 deletions (`BUG-2149`), and stabilized F9 Adventure invitation tracking across refreshes (`BUG-2172`).
- **F9 UI, Notifications, Installer/Updater & Testing Infrastructure (`BUG-2138`, `BUG-2139`, `BUG-2156`, `BUG-2157`, `BUG-2174`, `BUG-2175`, `BUG-2176`, `BUG-2179`, `BUG-2180`, `BUG-2183`, `BUG-2184`, `BUG-2194`, `BUG-2195`, `BUG-2217`, `BUG-2218`, `BUG-2224`, `BUG-2228`, `BUG-2234`, `BUG-2235`, `BUG-2236`, `BUG-2240`)**:
  - Fixed F9 fallback clicks across row reassignments and queued click bursts (`BUG-2234`, `BUG-2235`), bound queued locked typing to target edit/dialog generation (`BUG-2236`), respected `kFlagIgnoreMouse` click-through caption wrappers in modal occlusion checks (`BUG-2240`), fixed party difficulty tooltips and next-stage vote banners (`BUG-2156`, `BUG-2157`), prevented covered/repeated co-op notifications from starving or expiring prematurely (`BUG-2194`, `BUG-2195`), and cleared hover tooltips on Settings page switches.
  - Hardened `SporeCoopSetup.exe` offline `/version` matching, explicit version preservation across async list loads, downgrade confirmation revalidation, and Atom fallback preview gating (`BUG-2179`, `BUG-2180`, `BUG-2183`, `BUG-2184`).
  - Hardened `tools/lab.py` worker exit/lane-reservation validation (`BUG-2174` - `BUG-2176`), `tools/tests/win_unit.py` headless Xwayland isolation, `tools/tests/coop_campaign.py` `rivals` attribute defaults, `tools/msg_manifest.py` field-layout and cross-stage coverage (`BUG-2224`, `BUG-2228`), `tools/ratchet_lint.py` lifecycle checks (`BUG-2217`), per-owner `lifecycle-residual` log gates (`BUG-2218`), `docs_lint.py` release version checks (`BUG-2138`), and Civ/Space suite coverage (`BUG-2139`).

### Changed & Architecture
- Extracted dedicated portable headers and wire codecs (`wire/cell.h`, `wire/civ.h`, `space_contracts.h`, `space_diplomacy.h`, `space_finale.h`, `space_trade.h`, `sporekit/task_queue_logic.h`, `installer/setup_logic.h`), consolidated Space partner-event and city-destroy ownership in `space_dispatch_internal.h`, migrated all remaining raw-owned `run_outside_frame` callbacks to `sk_post_outside_frame` / `sk_run_outside_frame_owned`, and broke 4 single-symbol reciprocal module dependency cycles (`game -> puppets`, `modes -> cellsync`, `civ_rivals -> world`, `space_allies -> space_contracts`; enforced in `tools/dep_cycles.py`).

## [0.8.15] - 2026-12-28

Major stability, multiplayer polish, and real-playthrough bug-fix release combining our post-0.8.14 reliability & architecture wave (`BUG-2120` through `BUG-2131`), an exhaustive multi-round dual-model full-codebase audit (verified against retail `SporeApp.exe` EP1 `dc04aee5`), and 23 player-visible fixes derived from a full 4-hour real player co-op playthrough audit. Fully wire-compatible with `0.8.6` through `0.8.14` (bumping `space` family to `1.14` with automatic legacy fallbacks).

### Fixed
- **Civ Stage, City Planner & Civ Rivals (`BUG-2120`)**:
  - Serialized Civ guest wallet updates across editor visits (`BUG-2120`), deferred queued City Planner vehicle purchases (`host_buy`) outside `Present()` with full `LiveRef`/owner/funds/4-city Air (`civ_air_unlocked()`) revalidation, and enforced outside-frame FIFO ordering across vehicle purchases, city gifts, building sales, `kCmdPlannerSync`, and specialty picks.
  - Fixed retail-verified City Planner live owner offset checks (5 building vtables at `+0x1F0`, turrets at `+0x688`), let free guest vehicles move while the host runs a live Planner, prevented held vehicle orders from replaying over newer accepted commands, and blocked mid-gift Planner edits/shared refunds (while keeping freshly captured unassigned `0xFF` cities editable).
  - Preserved paid Civ Rivals designs across menu reconnects and re-entries with per-entry application ACKs, preserved the 120-second specialty deadline/locks and pending guest specialty picks across host editor loads (with guaranteed rejection ACKs), required a live Civ debit before granting Influence, unified remapped offline capital resolution across victory counting and draft reclaim, reserved returning players' capitals before assigning newcomers, dropped held vehicle/city gifts when the recipient disconnects, fixed the Civ Editor `04BF38A7` pause leak under `core.no_mp_pause`, fixed the clipped specialty deadline toast, and explained blocked orders against offline rivals.
- **Tribal Stage, Tribe Rivals & Creature Stage**:
  - Preserved Tribe Rivals 5-minute respawn PvP shields on automatic counterattacks while still breaking shields on explicit player attacks, preserved the tier-0 starter planner pair (Spears/Didgeridoos) across later host tier rewards and reloads, preferred populated villages within the starting population cap (fixing 8/6 overpopulated starts), localized Tribe Rivals gift and respawn notices, fixed Tribe Planner shack snap-back, and blocked reload/unload during Tribe cinematics to prevent orphaned epic teardown.
  - Added a 2-second sender retry window (including after pending nest stream-in) for Together nest migration, fixed `WorldToken` avatar survival across `baby_game` cinematics, expired stale Creature social prompts on world load, fixed raw-puppet UAFs in `npc::ai_target` and `h_NPCTickAI`, prevented stale pre-knockout HP caches from lifting lethal-KO helper holds in `revive`, and deferred `Present()` mutations across Creature, NPC, Social, Puppets, and WorldObj (matching world object scales by full serial via backward-compatible optional `MSG_FIELDS` columns).
- **Cell Stage & Cell Rivals (`BUG-2129`)**:
  - Deferred non-lethal guest Cell hits (`o_CreateLeakAttachment`), native bites, `ACT_KILL` loot, and mirror Cell deaths outside `Present()` with pool/generation validation, unconditionally blocked replay loot before proximity heuristics, reserved deferred lethal hit targets against same-frame guest swallows (`ACT_GONE`), clamped Cell wire levels to `[0, 19]`, deduplicated `MSG_CELL_EAT` meals, and guaranteed reliable traffic progress during continuous Cell snapshot bursts (`BUG-2129`).
- **Space Stage, Squadron & Space Rivals (`BUG-2121`, `BUG-2123`, `BUG-2124`, `BUG-2125`, `BUG-2126`, `BUG-2127`, `BUG-2128`)**:
  - Correlated Space colony restore batches (`space 1.14`, `BUG-2124`, `BUG-2126`), resumed multi-tick colony restores without replaying completed planets (`BUG-2125`), aligned the Space layout cache past 200 distinct planets with atomic multipart packing (`BUG-2123`), bound per-player stores to verified slots before import (`BUG-2127`), preserved Space world mismatch across `kLoad` (`BUG-2121`), reconciled the first Space spice pickup after reload (`BUG-2128`), and prevented Space Rivals treasury/emigration wipes across Galactic Adventures and editors.
  - Gated extended `MSG_UFO_STATE`/fleet suffixes per peer to preserve legacy snapshot interpolation, bound relayed Squadron `K_DAMAGE` to victim pose clocks and slot generations across return visits and recycled slots, elected generation-aware fleet leaders for systems with recycled guest slots, preserved saved guest ships across editor cancel/campaign loads, and hardened Space `.adventure` DBPF transfer pacing and mount lifecycles.
- **Galactic Adventures & Shared Adventure Editor**:
  - Allowed the host to accept a partner's F9 Quick Play invite while keeping the incumbent mission leader (preventing guest Act 2 restarts via `RestartPlayMode`), gated GA follower host `npc.cpp` damage forwarding and `mirror_fx` (`S_ADV`) so a follower host never overrides the Guest Run Leader's simulation, revalidated session/invite state in deferred Quick Join callbacks, withdrew invitations on mission success/failure screens, prioritized the current lobby captain over stale cache, kept gathered captains level on raised platforms, bounded `GuestJournal::apply_death` retries (unblocking Outcome 5/6), and preserved confirmed Bring counts and large `>16` uncredits across paused leader handoffs.
  - Rebased all authors' Undo/Redo marker history across permanent guest `OP_ADD_ACT` insertions and rechecked deleted-act resource fingerprints on undo.
- **Networking, World Transfer, Creations, History, Rejoin & Security (`BUG-2122`, `BUG-2130`, `BUG-2131`)**:
  - Delivered initial player pose only after `WELCOME` completes (`BUG-2130`), preserved rejoin identity across transient read failures (`BUG-2122`), allowed normal legacy 16-bit sequence wrap while guarding active full-turn world transfers, evaluated legacy world packet spans in reliable delivery order, and declined oversized `>65 MB` worlds against legacy non-`CAP_SEQ32` peers before `MSG_WORLD_OFFER` with a 5-language update notice (keeping the session alive).
  - Previewed actual merged Space Philosophy outcomes (accounting for locked earlier stage cards and saved 5th Space cards, while allowing explicit `Wanderer` clears) before irreversible confirmation; added explicit host-confirmed adoption of legacy `name:<Name>` Rivals victories via `coop.store adopt` while keeping ambiguous auto-claims blocked.
  - Hardened `MSG_CREATION` bundle limits, bounded PNG decoding (`1024x1024`), reserved PNG pass-through relay slots per recipient, released unissued wants on holder disconnect, refreshed relay liveness on active sender PNG streams, and numbered duplicate-name creations (`[1/N]..[N/N]`) in the lobby picker.
  - Hardened SporeKit console security, `sreport::check_zip` validation, INI report redaction (including CR-only lines), updater Atom/JSON boundary & quoted-attribute parsing, and `Makefile` header dependencies for `SporeCoopSetup.exe` (`BUG-2131`).
- **UI & 5-Language Localization (`en, ru, hu, es, zh`)**:
  - Completed 5-language localization for Space HUD banners, crash failure reasons (7 reasons in both toast and chat), readable crash-report actions with long archive names, Quick Play invitations, guest loading statuses in F9 (and last loading state before freeze warnings), and suppressed false "other world" HUD labels in the galaxy menu and loading screens.

### Changed & Architecture
- Extracted Space combat, world/terraforming, events/missions, and Adventure DBPF handlers into dedicated translation units (`space_msg_combat.cpp`, `space_msg_world.cpp`, `space_msg_events.cpp`, `space_adv_dbpf.cpp`), extracted `civ_draft_logic.h` and `wire/dna.h`, removed 3 object-level dependency cycles (`creations -> species_line`, `store -> world`, `space_map -> spacecoop`; `reciprocal_pairs` down to 189, `net_out_edges = 0`), reduced `coop_state.h` externs, retired 11 obsolete v0.7.x `COOP_FIX` switches, and added `tools/dep_cycles.py` plus hardened CI/ratchet/manifest/fuzzer checks.

## [0.8.14] - 2026-12-26

Stability, persistence, netcode latency, and binary-size release fixing 13 verified state-loss, networking, storage, sorting, and incremental-build defects, cutting the stripped `coop.dll` size by **58.3%** (`29.98 MB -> 12.49 MB`), and hardening protocol/tooling checks.

### Fixed
- **Space Rivals & Personal Save Isolation**:
  - Kept `host_world::space_other()` active while the host visits an Editor (`kEditor` / `kEdit`) or Galactic Adventure (`kScenario`), preventing a guest playing their own Space save from having their money overwritten by the host's Rivals budget.
  - Preserved accepted Rivals-to-Allies `K_MERGE_FIX` budget adjustments when the host is temporarily in an Editor, applying them once upon returning to the same Space world and discarding them on world change, Rivals re-enable, or disconnect.
  - Replaced `sscanf` parsing of `rivals::status_summary()` in the Space Rivals F9 menu with direct structured access via `rivals::proposals()`.
- **Civ Together Wallet Adoption**:
  - Updated active guest ledgers synchronously inside `coop.store adopt` before `store::collect()` / `disk_save()`, bumped the wallet sequence number so late in-flight starter-balance `K_REPORT` packets are rejected, pushed the adopted `K_SET` immediately to the guest, and deferred `K_SET` cleanly if the guest is in an Editor.
- **Space Colony Persistence, Large Worlds & Restore Limits**:
  - Reset both `g_disk.serial` and `g_cities_serial` when `world_epoch` changes with an open store, and blocked unhydrated `space.cities` writes so saved colony city layouts are never wiped on reload.
  - Split large `space.cities` snapshots (> 256 KiB, 161+ multi-city planets) backward-compatibly across `space.cities` and `space.cities.1..15`, added `Store::put_checked()` / `Store::encode_checked()`, and rejected > 8 MiB snapshots before disk write so existing readable store files are never replaced with unreadable `.bad` files.
  - Batched `K_KEPT` colony restoration in sequential 200-planet chunks without breaking wire compatibility so guests with 201-250+ colonies restore every planet across rejoin/reload.
- **Rejoin Tokens, Late Join Ordering & Deterministic Rivals Base Selection**:
  - Distinguished missing files from transient Win32 sharing/read errors (`DiskRead::Unreadable`) in `rejoin.cpp` so a transient read failure never overwrites previously saved hosts with a single entry (corrupt files are backed up to `.bad`).
  - Moved `player_life::forget_all(p.id)` ahead of `host_busy_join`, `creations::on_player_join`, `adventure::send_invite_to`, and `species::on_player_join` in `session_glue.cpp` so reused player IDs do not wipe queued 5th+ creations or species-line descriptors.
  - Replaced intransitive `fabs(da - db) > 1e-3f` comparators in Tribe Rivals (`pick_rival_tribe`) and Civ Rivals (`select_base_nation`) with strict weak ordering on integer millimeter distance (`dist_key_mm`), ensuring identical base picks across all candidate permutations.
- **Long-Session Netcode & Build System**:
  - Tracked monotonic 64-bit send sequences (`SentPkt::seq64`) and expired unacknowledged `SentPkt` records after `16,384` packets so 16-bit sequence wrap under sparse reliable traffic can never match an ancient lost packet and spike SRTT/RTO.
  - Fixed incremental dependency tracking in `Makefile` by compiling multi-source host unit tests and `win_tests.exe` via per-TU `.o`/`.d` files (`-MMD -MP`), and added the missing `#include <cstdint>` to `mods/coop/npc_logic.h`.

### Changed & Optimized
- **58.3% Smaller `coop.dll` (`29.98 MB -> 12.49 MB`, `.rdata` -93.3%)**: Moved the 5-language `kStrings[]` and `kSettingsTr[]` localization tables out of `i18n.h` into a single translation unit (`mods/coop/i18n.cpp`) exposed via `std::span`, and stripped 1,155 redundant 2-argument Russian fallback literals already covered by `kStrings[]` (verified across all 5 languages).
- **1-Frame Lower Send Latency**: Split `Session::update_receive()` from `Session::flush_now()` in the main frame loop so freshly sampled player state and stage messages flush in the same frame instead of waiting for the next frame's receive pass.
- **Space Colony Spice & Cell Packing**: Eliminated `O(N)` `std::distance` per chunk in `space_planets.cpp`, throttled idle host spice scans to 10 Hz with immediate dirty wakeups, cut guest `K_SPICE` colony scans in half using `std::unordered_map`, and pre-reserved Cell chunk buffers in `cellsync_host.cpp`.
- **Shared SDK & Tooling Hardening**: Unified SHA-256, CRC32, ZIP, and UTF-8/UTF-16 helpers into `sdk/include/{sc_crypto,sc_zip,sc_winutf}.hpp`; updated `tools/msg_manifest.py` to hash transitive shared wire headers (`wire/common.h`, `net/buffer.h`); added `tests/test_kit.h` (`CHECK_EQ`, indexed `run_cases`) and `twoinst.override_restore_creations()`.

## [0.8.13] - 2026-12-26

Major Pass 3 security, crash-elimination, and cross-version compatibility release resolving **153 verified bugs across 7 domain tickets (`BUG-2094` through `BUG-2100`)** from an exhaustive full-codebase audit of all 407 C/C++ source files against decompiled retail Spore (`spore-decomp`) and `SporebinEP1/SporeApp.exe` (`dc04aee5`), plus 30/30 live multi-instance lab verification. Closes a critical localhost console security issue, fixes all 13 P0 crashes/heap-corruptions/softlocks (including v0.8.12 regressions across Space, Creature, Tribe, Civ, WSync, and Galactic Adventures), and restores full wire compatibility with `0.8.6` through `0.8.12` (including `0.8.11` Space colony blobs via `space 1.13`).

### Security
- **SporeKit Devkit Console Disabled by Default (`BUG-2094`)**: Disabled the unauthenticated TCP devkit console (`127.0.0.1:47800`) for normal players (`console_port=0` now truly disables listening; auto-enabled only in lab/dev mode or explicit `console_enable=1`), switched to `SO_EXCLUSIVEADDRUSE`, immediately rejected HTTP smuggling lines, and gated `mem.write`/`call`/`kit.test.loadlib` outside dev/lab mode.
- **Adventure DBPF Transfer Validation (`BUG-2099`)**: Hardened `K_ADV_MISSION` `.adventure` package transfers with fix/Rivals/Ally/`g_adv_dbpf_asked` gates, full `dbpf::Package::load` validation, `RmListLock` synchronization around `cResourceManager::RegisterDatabase` (`0x008E1000`), and handle/DB leak cleanup.

### Fixed
- **Infrastructure, SporeKit, Updater, Installer & Tooling (`BUG-2094`)**:
  - Fixed D3D9 device-recreation recovery and 1:1 `SK_EV_DEVICE_LOST`/`RESET` + `OnLostDevice`/`OnResetDevice` pairing, routed all unhandled crashes through the pre-allocated standby `so_report_thread` (fixing 32-bit OOM / VA-exhaustion crash dumps), enabled `WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY` with fallback in the auto-updater, cleared `FILE_ATTRIBUTE_READONLY` across install/update/uninstall/`uninstall.bat`, and fixed unfocused outside-frame task stalls, foreign D3D9 device guards, minimized borderless window save + `WS_MAXIMIZE` stripping, double-launch `sporekit.log` truncation, per-HWND `WndProc` chains, `ReleaseBox::merge` + `mods\.shadow\*` uninstall cleanup, ASCII-safe report INI sanitization, `ratchet_lint.py` unregistered guard detection, `Makefile` C dependency generation (`-MMD -MP`), and 21-target decoder fuzzing.
- **Networking, WSync, Session, World, Vote & Lifecycle (`BUG-2095`)**:
  - Fixed the P0 v0.8.12 `wsync.cpp` `cHerd::ApplyProfile` (`0x00C6E3A0`) crash on synced wild herd evolution by resolving `cSpeciesArchetype*` via `cSpeciesManager_GetTuning` (`0x004E00C0`, 15-byte prologue check, `R(arch, 0x3E4)`).
  - Expanded reliable `Connection::sent_` tracking beyond `kRelWindow`, fixed `g_dna_pending`/Own-Progress/deferred `host_away_tick` DNA handling, gated join world shares on `busy::kShareGate`, guarded Civ `unwind_civ_ship_launch`, kept `settings::g_open` open across Space Galactic Adventures (`modes::kScenario`), fixed GD-67 handoff slot ordering, `slotfs::collect_dir` sidecar filtering, menu Rivals-import guard, Civ Rivals mid-match editor barrier resets, `rejoin::clear()` on server switches, `realign.cpp` `Present()` deferrals, `vote_action_tick` stale/double-fire, 3-4p Civ superweapon vote deadlocks, `Fanout::game_queue` purge & `needs_game` lifecycle separation, `sreport` low-VA & zip-bomb guards, bounded UTF-8-safe chat/wire codecs, `ClientRoleSync` double-click/clamping, multi-scope `diag_perf` aggregation, `i18n` IP redaction + 29 missing 5-language strings, and `net/messages.def` codec tracking (`space 1.13`).
- **Core, PauseGuard, SaveStrip, Creations, History, Designs, Parts, WorldObj & UI (`BUG-2096`)**:
  - Fixed P0 `worldobj.cpp` Tribe tool shack relocations bypassing `cTribe::mToolLayout` (`wobj::set_tool_layout_sync_fn` -> `tribe::sync_tool_layout_for`), hooked EP1 `cGameTimeManager::SetSpeedMultiplier` (`0x00B323D0`) against inlined pause leaks, guarded `game::set_brain_level()` inside `Present()` with `cCreatureBase::UpdateScale` (`0x00C0BD40`) outside frame, fixed `editor_depth` `h_OnMouseUp` drag commits (`CommitEditHistory`) & `SM_SWAPBUTTON`, fixed `coop_ui::native_modal_holds_focus()` keyboard focus context `0` + `ITextEdit` check, fixed shadowed `own_captain` disk-first `.prop` persistence and `0x7B`/`0x7C` save-key delegation, posted `kMsgInventoryChanged` (`0x057F3749`) after rebuilding Space passives, deferred `SpaceGame_SetArchetype`/`AbilityBar_Rebuild`/DBPF writes out of `Present()`, gated `parts::guest_tick()` in Own Progress, added `POSSE_ATTR::Read` (`0x00ACDE50`) null-compaction backstop, and prevented `creations::restore_world_creature()` from overriding an explicit in-run "world's own" (`none`) pick or active starter-tier reset.
- **Cell, Creature, NPC/Posse, DNA, Social, Nest, Revive, Drama, Rules & Rivals (`BUG-2097`)**:
  - Fixed 3 P0 v0.8.12 regressions: kept alive Guest packmates visible to Host `cPosseSimulator::Update` (`0x00D537E0`) so recruits/Summon Flock promote to Posse BT `0x01590888`; stripped `g_away_pack_locals` during saves to eliminate Frame-1 reload crashes (`0x00D53773`); removed bare camera-fade `+0xB58 & 0x800` from `sea_monster_respawned()` so zooming in while downed no longer triggers Sea Monster death.
  - Fixed Guest Cell `h_SoftLod` unlock masking & non-eat `DestroyCell` culling, Cell Rivals signed Own-Wallet DNA carryover, `cPosseSimulator::Shutdown` (`0x00D536E0`) COM leaks, `h_AllyInNeedDecide` attacker isolation, DNA refund/kill-credit/knockback/Own-Wallet pacing bugs, `ShutdownKind`/`ShutdownAllActiveEvents` Guest Summon Flock preservation, migration Drama/goal DNA payout, Rivals Epic social & extinction/goal-card/cone-splash/`0x0A` cursor/rock-throw/unloaded-herd/3-4p catch-up/Chronicle/draft-retry bugs, home-nest egg protection, stuck carried items, and deferred `Present()` mutations across `nest`, `drama`, `player_rules`, `revive`, `social`, and `cell_rivals`.
- **Tribe, Tribe Rivals, Civilization & Civ Rivals (`BUG-2098`)**:
  - Fixed P0 `tribe_buildings.cpp` `mpSwapObject` (`editor+0xC8`) and non-evicting `plan_tool_layout_sync` preventing `mSlots[-1]` Village Planner heap underflow (`0x00D0FE52`), fixed `civ_guest.cpp` `exists(node)` using `game::listed(node, kNodeNoun)` so Guest spice geyser claiming VFX (`0x00BFE590`) and takeover bars work, added `"TMV1"` turret-move encoding eliminating false City Planner move taxes, fixed Civ Rivals `h_CivRequestTrade` prompt sweeps and raw `cCity*` cleanup, added `ScopedUnflooredRel` so temporary DiploDervish floors no longer poison `g_npc_rels`/Influence, hardened `ScopedTribeLeader` with `prev_still_valid` + Win32 SEH `swap_open`, fixed winning-performance gift-decay clear (`0.0f` sentinel), fixed Guest own-planet Pie Menu & capture gating, added wild-animal food raid alert `0xE2DEF8B4`, deferred `Present()` mutations across Tribe/Civ, fixed fallback chieftain surface teleport, Beastmaster leave cleanup, and LIFO `GuestParitySpoof` order.
- **Space Stage, Squadron & Space Rivals (`BUG-2099`)**:
  - Fixed 5 P0 bugs: `mount_adventure_dbpf` validation & `RmListLock`, `place_uber_and_restamp` `__thiscall GetAllUFOs` + `+0/+4` vector crash, `h_TerraformUpdate` `GetAllCities` `+0/+4` slack-pointer crash, Space Rivals War colony capture self-wipe & `ClearCivData` cleanup, and full mirror-owned noun stripping (`cCivilization`/`cCityWalls`/`cCityTerritory`/`cOrnament`/`cCreatureCitizen`) eliminating deterministic `0x00B22566` reload liftoff crashes.
  - Bumped `FAMILY(space)` to `1.13` gating v2 colony blobs on peer minor version (restoring `v0.8.11` <-> `v0.8.13` compatibility and clearing emptied ornaments), fixed `PO_BUILDING` health/rebroadcast/duplicate spawns, allied Posse UFO (`mUFOType == 3`) friendly/War handling, Space/Squadron `Present()` deferrals & unload teardown, Wildlife Sanctuary `+0x1C` & T-dip preservation, eradication pruning, `space_finale` world reset, 17 unified Space Rivals gates, contract Wave 1 -> Wave 2 abort & 3-4p accept, 3-4p spice poll, `K_STAR_OWNER` downgrade ordering, GD-47 `DeclareWar`/Insult/Tribute guards, Space Rivals NPC UI ranking & persistence (`g_finale`/`g_chronicle_tracker`), `space_allies` slot reuse, Mind Erase spam cap, and `OP_COLONY_CAPTURED` `loser_id` validation.
- **Galactic Adventures Play & Shared Editor (`BUG-2100`)**:
  - Fixed P0 Esc (`[pm+0x90] == 4`) mission softlock under `core.no_mp_pause` by freezing `PoisonDotTracker` and holding FIFO `g_adv_jobs` (`K_HIT`, poison DoT, mirrored actor deaths, `K_ACTOR_ANIMS`, `K_VEHICLES`, `KillBuilding`, `PROP_EXPLODE`, `PROP_COLLECT_DESTROY`, `VehicleKill`, `AbilityFx`) with `TimeSync` coalescing and `death_queued` reset.
  - Eliminated 4x-9x GA NPC->avatar double damage scaling via unified `adventure::current_ga_party_percent()`, fixed native `Ctrl+Z`/`Ctrl+Y` after `h_RemoveClass` via `rebind_markers_after_reload()`, added `OpExtra::cancel_create` preventing phantom undo resurrection, fixed spawner-created `Kind 1`/`Kind 9` goal credit collisions, synced `mbLockCaptain` / `0x07A12A49`, fixed parentless theme `PropertyList::HasProperty(0x00B2CCCB)` restoration, and blocked ability use for downed GA captains (`adventure::local_downed()`).

## [0.8.12] - 2026-12-24

Major Pass 2 engine-level stability, save-integrity, and gameplay-parity release resolving **206 EP1-verified bugs across 8 domain tickets (`BUG-2086` through `BUG-2093`)** from a second deep cross-audit of SporeCoop against decompiled retail Spore (`spore-decomp`) and `SporebinEP1/SporeApp.exe` (`dc04aee5`), plus full **Tribe Rivals rare drama event parity**. Fixes 23 P0 crashes, UAFs, heap/save corruptions, and permanent softlocks, 143 P1 gameplay/Rivals/sync/HUD/editor bugs, and 40 P2 polish bugs across every stage. Fully wire-compatible with `0.8.6` through `0.8.11`.

### Fixed
- **Core, SaveStrip, PauseGuard, Effects, FOV, Audio & UI (`BUG-2086`)**:
  - Compacted stripped co-op members out of kept `cHerd::mHerd` vectors and added a `cHerd::Read` null-compaction backstop (eliminating frame-1 `cHerd::Update` crashes); guarded `coop_ui::game_modal()` with `gamefixes::modal_alive()` against destroyed `wm+0x82C` modal stack pivots (`0x00420065`); fixed `pause_guard::safe_close_comm` (`ReleaseSelected` + `cSPUISpaceTrading` teardown), full `cCommunityEditor` raw-pointer/vector and Tribal Village Planner tracking, `Deactivate(1,1)` reconciliation, `ScopedSuppressedResume` for Civ specialty resumes, and GA outro `0x00F18F66` / step-hint tail-call `0x00EF8AD9`.
  - Hooked `VirtualFree` to invalidate frame-wide `ReadRegionScope`, guarded `cCityMusicEditor::SetVisibility` (`0x00EA0010`) against null layouts locking global audio ducking, guarded Creature combat-music `--mField24` underflows & residual world-state checks, fixed `fov.cpp` cutscene `cViewer::Copy` / `SetAspectRatio` compounding, hardened `effects.cpp` deferred pointers & recursion guards, fixed `coop_ui` modal click/edit occlusion and 60 FPS chat wrap resets, suppressed Space Rivals in GA `party_difficulty`, refreshed full Creature HUD via `UpdateAfterEditor`, and hardened `editor_depth` input/drag-loss checks.
- **Creations, DBPF, History, Vote, WSync, WorldObj & Parts (`BUG-2087`)**:
  - Eliminated cross-thread `DatabasePackedFile` UAF crashes (`PFRecordRead` deferred retirement + `RmListLock`), fixed `ensure_model` package leaks and `package_held()` / `g_closing` double-close UAFs, prevented ephemeral `0x7B`/`0x7C`/`0x7D` session creation keys from baking into `.spo` saves or unmounting under `cEmpire::mCaptainKey`, fixed Captain/Outfitter part group `0x40686000`, and fixed `h_props_save` so shadowed `own_captain` XP/ranks/gear persist cleanly.
  - Fixed `history.cpp` Space `.pollen_metadata` disk mutation inside `Present()`, rebuilt Space `[sg+0xC4]` passive abilities via `0x00555E80` without wiping superweapons, added `Civilization_RefreshUnlocks` (`0x00BF2510`) in Civ Together and Guest `cSPUITimeline` bias hooks; fixed `vote.cpp` `cTribeUI+0x29` & `0x01686AF0` clears, Guest Cell->Creature carryover, and `OnModeChange` DNA baselines; deferred `wsync::s_nest` and `worldobj.cpp` Havok/noun mutations out of `Present()`, fixed `mDecorationsLayout` (`0x450`), Rivals ornament isolation, 60m city-ornament bounds, and `parts.cpp` Cell Editor retry pausing.
- **Cell Stage & Cell Rivals (`BUG-2088`)**:
  - Gated `food_drain` and deferred `food_in_step` paths on `avatar() != nullptr` to eliminate `AddFoodPoints` (`0x00E7CE10`) +60.4 MB OOB crashes; added EP1 hooks for `h_Spike`, `h_CreateLeakAttachment`, and world-space `h_UpdateCallWave`; extended `mGoldenCell` protection to Guests; added proboscis/`0x15` puppet downgrades; gated Guest mirror combat clouds & `ACT_KILL`; synced `S+0x24`/`S+0x28` diet overflow and `S+0x69` Call Mate unlock; allowed signed Cell Editor DNA refunds; fixed exact Cell Rivals rejoin restore latch and Cell Timeline killer attribution.
- **Creature Stage, Pack, Social, Nest, Revive, Drama & Creature Rivals (`BUG-2089`)**:
  - Added `savestrip` filtering for suspended posse creatures (`mpHerd == nullptr` crash `0x00000085`) and filtered avatar eggs (`mpToHatch`/`mState == 5`) so `CRG_SpeciesMigrate` never prematurely hatches Guest's avatar egg into an invisible softlock.
  - Fixed Rivals PvP cursor (`7` vs `0x11`), `cHerd::mDamageMultiplier` normalization, `PreGameModeTransition` packmate leaks, `set_brain_level` posse cap & evolution button, per-owner `cRingPlacer` slots, isolated `ALLY_IN_NEED_FIGHT_Decide` / `FIGHT_PickNearestTarget` / `0x00D4B810`, Guest `MSG_DAMAGE_REQ` `0x200` reactions, `ReleaseSlot` (`0x00C15D30`) forced drops, `guest_mating` BT exit, Rivals Siren/Roar/Stun/Cone-Splash/Nest/Egg/Extinction parity, `active_migration_goal_dna` `int32_t` read, egg crack states `0/1/2`, Revive normal-death cooldowns & `cSeaMonsterEvent` hatchling loop & stale-peer `K_DOWN` livelock, Summon Flock Posse BT isolation, and Host UFO `pick_epic` Rivals family immunity.
- **Tribal Stage, Tribe Rivals & Rare Drama Parity (`BUG-2090`)**:
  - Reserved `cTribe::mToolLayout` slots on synced/moved shacks (fixing `mSlots[-1].Clear()` heap corruption at `0x00D0FE4E`), refcount-balanced `cTribe::mpLeader` (`+0x11C`) swaps in `h_BTTick`, and guarded `playerTribe+0x11C` null derefs in Host Beastmaster (`0x00CDEF00`) and Tribe->Civ graduation (`0x6454B47`).
  - Fixed `ScopedSocialUi` `+0x28` flags, Tribal Outfitter/Rivals audio isolation, `cSPCreatureBase::Write` `+0xB20` save swaps & `save_start()` perspective restore, Guest fishing/gathering parity, `0x0628304E` Flying Fish & `0x060B5320` Fire Bombs routing, per-player `cTribe+0x2CC` gift/Fireworks decay timers, Together Beastmaster `h_SocialBandActivate` merge + VFX, Guest `mpTotemPole` & `NotifyToolSelection` null guard, Together `mbMatingAllowed (+0x3A3)` softlock, `ChooseNewHutModel`/`UpgradeFirepit`, Guest Chieftain 90s KO respawn & portrait rings, 75% damaged shack refunds, 3-wave traps, Guest pet `.spo` save leaks, `ff_deal_hit` melee `damageType = 2`, symmetric `mInitialRelationship (+0x2C4)`, and full **Tribe Rivals rare drama event parity** (`cTribeFoodRaidEvent`, `cUFOAbductionEvent`/`UFO_FOLLOW_AVATAR_Tick`, and Tribal vignettes).
- **Civilization Stage & Civ Rivals (`BUG-2091`)**:
  - Hooked `AssignFreeCommRelPanel` (`0x00E06630`) to prevent `nIndex == 4` OOB writes over `mpProgressBarC0`/`mpFieldC4`, hooked `0x00CF82C0` & unwound pause/input locks to fix Advance-to-Space refusal softlocks, and hid the pie menu + cleared raw `ui+0x10C` in `h_CivPieCmd` (fixing demolition UAF crashes).
  - Fixed all 6 inverted Sea & Air vehicle design IDs against EP1 `0x0147496C`, fixed Civ Rivals `CalculateRelationshipAbsolute` (`0x00D05A60`, including 0-indexed `swap_open` closure) & DiploDervish (`+0x4B8`) parity, hooked `EstablishTradeRouteOrder_Tick` (`0x00DCA090`) for Guest trade prompts & War cancellation, gated spice geyser takeover & Economic bribes, blocked pre-denial `MilitaryCapture`/`ReligiousCapture` wipes, hooked `GetSuperweaponKind` (`0x00E053A0`), fixed `guest_sw_fx` / ICBM / Global Merger / `damageType` / `CMD_BUYCITY` 5-tier bids, synced right-rail vehicle roster ownership changes, blocked non-owning `Civ_SetSpeciesKey` during Outfitter return, cancelled mid-claim Guest geysers on save/disconnect, and hooked `StealEnemySpiceGeyser` (`0x00BF9FB0`).
- **Space Stage, Missions, Diplomacy, Allies, Eco, Badges, Squadron & Space Rivals (`BUG-2092`)**:
  - Raised `PO_BUILDING` health bound (`<= 1000000.f`, fixing 100% dropped Space Colony Buildings) and added a `savestrip::add_filter` in `space_allies.cpp` so landed unapplied mirror planets never bake deleted-`m.pol` nouns into `.spo` saves.
  - Fixed `squadron` `RemovePoliticalID`, dynamic `cSpatialObject` resolution (`kLoco`), `run_outside_frame` deferrals, and `g_fx_tools` lifecycle/ammo; fixed off-planet `TFX_ABDUCT` / `TFX_DROP_CARGO`, `SW_MONOLITH` uplift + star flag `0x08`, `K_PLACE_OBJECT` `rec+0x134`, `TFX_MIND_ERASE`, and `SW_BUSTER_FIN` moons; added Space `.adventure` DBPF transfer; fixed `space_badges` `ShowBadgeCard`, `mMaxPosseSize`, `CalcMaxTravelDistance`, and palettes 4 & 6; fixed `K_TRADE_ROUTE` `[0..100]` progress, early `h_CommAction` GD-47 blocks, `K_STAR_OWNER` spice/colony sync, unconditional mirror skip in `h_Attitude`/`h_Break`, all 7 `cRaidEvent` IDs, `cCityData` `mSummary`/`mOrnaments` & leak cleanup, `space_eco` `planet` + plant eradication + off-planet Wildlife Sanctuary erase, `space_finale::has_drive()` Drives 1-5, `SW_GENESIS`/`apply_terra`, 99-stack spice overflow, `cToolObject`/`cVehicle` damage sync, Space Rivals Uber Turret (`Planet_Enter` restamp) & Embassy isolation, `OnAccept` starter tools, `replay_raider_rally`, Missionista/Protector badges, `mTutorialMissionStates`, `cMissionTerraform` Phase 3, and overlay/modal jump guards.
- **Galactic Adventures Play & Shared Editor (`BUG-2093`)**:
  - Fixed all 6 GA P0s: Mind Meld (`0x49`) `mnUncountedMembers` posse-cap underflow, `AB_SOCIAL_SUCCESS` herdless creature null crash (`0x00000085`), `follower_apply_vehicles` 4 Hz `PROP_DAMAGE` self-destruction loop, Goal Kind 6 credit/uncredit ping-pong, unhooked `cScenarioData::RemoveClass` (`0x00F45480`) blank class resurrection, and GA Esc menu (`state == 4`) `ApplyOutcome` softlock.
  - Fixed Goal Kinds 1/4/5/6/9 double-credit, `h_MatchesBehaviorTarget` `0x00C7D9B7`, `AB_POISON_DOT` deduplication & 0.25s `damageType = 7` tick, Charge `10.f` & counter-charge stun, `PROP_EXPLODE` & armed-fuse `0x00F20810`, Shared Editor `CancelHistoryEntry` (`0x00F3BF50`), `UndoRouter` `CancelOnly` on denials, Follower paste transform & invalid-drop ghost cleanup, Planet Theme/Music/Clear Adventure hooks & parent `0x00B2CCCB` preservation, `h_SetCaptainAsset`, marker `mElevation (+0x220)`, `ScenarioMode_SwitchToEditMode` (`0x00EF1280`) Test Play exit sync, Adventure Title/Description/Tags sync, Guest party-difficulty scaling, and `guest_drive_actors` melee `damageType = 2`.

## [0.8.11] - 2026-12-23

Major engine-level stability and fidelity release resolving **89 verified bugs across 9 tickets (`BUG-2077` through `BUG-2085`)** from a full cross-audit of SporeCoop against the decompiled retail Spore source (`spore-decomp`) and `SporebinEP1/SporeApp.exe` (`dc04aee5`), plus community Discord reports. Fixes the Guest Tribe Stage baby-growth crash, Lobby starter-tier warning, 24 P0 UAF/crash/softlock bugs, 51 P1 engine/sync/Rivals bugs, and 12 P2 polish/ABI/memory-leak bugs across Core, Editors, Cell, Creature, Tribe, Civilization, Space, and Galactic Adventures. Fully wire-compatible with `0.8.6` through `0.8.10.2`.

### Fixed
- **Tribe Stage Guest Crash on Baby Growth (`BUG-2077`)**: fixed wrong `SK_STDCALL` calling conventions on `TribeBaby_GrowthProgress` (`0x00CC5280`) and `TribeRoster_ActivityStatus` (`0x00CCA550`) in `tribe_selection.cpp` to `SK_THISCALL` with explicit `a_NpcCtrl()` `this`, eliminating the `0xC0000005` crash in `map_int_whatever_find+0x14` when a Tribe baby grows into an adult on Guest.
- **Lobby Starter-Tier Warning UX (`BUG-2078`)**: fixed false starter-save warnings displayed in the Lobby UI for already-progressed saves.
- **Core, Pause Guard, SaveStrip, UI & ABI (`BUG-2079`)**:
  - Fixed `savestrip.cpp` `cGameBehaviorManager` traversal (`+0x20`) and excluded internal `L"snapshot.spo"` (`flag == 0`) writes from triggering campaign-save hooks; fixed `ObjPin` refcounting and `hover_guard` modal queue promotion (`+0x81C`) in `gamefixes.cpp`.
  - Hooked `cGameTimeManager::GetPauseCount` (`0x00B321E0`) and `cCityInputStrategy::HandleMessage` (`0x00CF56A0`) in `pause_guard.cpp`, eliminating `P`/`~` hotkey lockouts after Tribe tutorials, Tribe modal hotkey leaks, 37 missed non-critical `0x04BF38A7` UI pause callers, and conditional `DecPauseGate` leaks.
  - Fixed `AL`-only `bool` ABI returns in `StopEffectFromPools`, `PreInit`, `cAppSystem::Init`, `cSporeApp::Init`/`Shutdown`, `Canvas::Tick`, and `cTerrainSphere::RemoveStamp`; fixed 9-slice `mScalingType = 2` (`BltEdgeStretch`) in `sui.cpp` and death-alpha reset (`+0xB7C` / `mpAnimCreature+0x80 = 1.0f`) for stealthed dying NPC proxies in `game.cpp`.
- **Editors, Creations & `.bem` Binary Formats (`BUG-2080`)**:
  - Replaced raw `mSpecies` pointer aliasing in `creations.cpp` with a safe `FindProfile` (`0x004DF740`) lookup redirect; implemented exact 2048-byte chunk-framed `ReadRLE`/`WriteRLE` matching retail `SPEditorResourceFactory` across `.bem` and `CreatureData` (`model_paint.h`, `creations.cpp`), preventing missed unknown-part bake crashes (`0x0046C82A`) and cross-chunk RLE corruption.
  - Fixed `editor_depth.cpp` to check `modelIsVertebra` (`0xAFFF3A14`, bit 7), corrected Ball/Socket connector labels, gated symmetry mirroring on `UsingSymmetry()` / `+0x3E0`, and invoked `cSPEditorBlock::SetPosition` (`0x00449360`) for proper handles, effects, and Havok physics updates.
- **Cell Stage Physics, VFX, Combat & Loot (`BUG-2081`)**:
  - Hardened Cell update hook (`0x00E59E80` + ASLR-safe custom-CC wrapper on `0x00E7A190`), preserved electric/mating-call/poison VFX post-update, wired `FreeAttachment` (`0x00E59200`) + `h_ExecInter` downgrade, exempted off-screen Guest poison clouds and part drops from Host `ActiveBox`/`mGoldenCell` culling, fixed chunk PvP hurt animation (`dmg_type 6 -> 4`) and recoil direction, and initialized `owner[1499]` for `kSpare` fluid particles.
- **Creature Stage Social, Combat, Pack Isolation & Rivals (`BUG-2082`)**:
  - Fixed herd matching in `social.cpp`, `IsAlliedWith` (`0x00C0EA30`), and `0x05120262` `StandardMessage` payloads; preserved Guest's active `mpAvatarHerd` across `save_start()`, synced `cHerd::mOwnerSpeciesKey` (`+0x98`), and hooked `cNest::IsFriendlyNest` (`0x00C6ABF0`) in Creature Rivals.
  - Fixed `cSpeciesArchetype+0x400` extinction count lookup, preserved Siren Song timer and `2.0x` social multiplier during Guest socializing, hooked `CanHunt` (`0x00C03010`) so packmates do not attack Guest social targets, isolated `SOCIAL_RESPOND` and `MATE_LEAD_Activate` posse iteration, switched bleedout/proxy kills from `kExplosive` (`0`) to `kMelee` (`2`), recovered `hit_attacker()` for cone-splash damage, exempted poison DoT (`type == 7`) from melee range/sneak drops, and fixed Roar/Siren avatar-only and Rivals filters.
- **Tribal Stage SocialBand, Tools, Audio, Rivals & Refcounting (`BUG-2083`)**:
  - Reserved `gSocialBandPool` (`0x00DA55C0`) with stable indices, guarded `cTribe+0x11C` null-leader social dereferences, and isolated Beastmaster enchanted animals (`TribeUI+0x94` and `SOCIAL_BAND_Activate`).
  - Removed `val != 0` badge filtering in `read_unlocked_tool_mask()`, fixed Guest Rival social instrument prompts (`IsObjectAllowed`), gated NPC mission completion and unlocked conquered/allied NPC tools for Guest Rivals, hooked `SocialBand_OrderNodeDestroy` (`0x00DA0550`) to fix stuck Guest social music, hidden Host `SocialMeterUI`, and dropped Host alliance celebrations, fixed `mIsHighlighting` (`+0x629`) hover clobbering, hooked `NormalizePair` (`0x00D00B60`) for symmetric Guest/NPC hostility, fixed `EA::AutoRefCount` leaks (`+0x11C`, `+0x340`, `+0x354`, `+0x1014`), and guarded `conquer_now` (`+0x556`) and `tribe_debug` age reads.
- **Civilization Stage Economy, Diplomacy, Outfitter & AI (`BUG-2084`)**:
  - Hardened `cCulturalTarget::mAttackers` (`+0x1F4`), `h_CreateCivCommEvent` + greeting dialogs (`0x942BFB93`), and `cCity::ForceChange` / `UpdateHolomessiah`.
  - Replaced hardcoded `0.5f` building sell refund with difficulty-scaled `GameCiv_GetBuildingSellRefundRatio` (`1.0f`/`0.75f`/`0.5f`), protected non-owning nations' `+0x268` species keys across Civ Outfitter returns, blocked Economic NPC AI (`CivAI_BuyCities`) from auto-buying Guest cities, prevented SW 1 Gadget Bomb from auto-declaring War on Neutral human rivals, fixed `mConvertPercent` thresholds (`95.0f`/`100.0f`), fixed Guest Gift/Tribute diplomacy math (`is_allied_with_other`), looped `City_RemoveTradeRouteByPol` to clear all routes, restored Guest `mCityMusic`, and hooked `RecordFoughtEnemyEvent` + Easy city-count shield parity.
- **Space Stage & Galactic Adventures Play / Shared Editor (`BUG-2085`)**:
  - **Space**: fixed `ExitToSpace`, `cSPSimulatorPlayerUFO::mHandler` UAF via `CalcMaxTravelDistance` (`0x00FFC580`), prerequisite-ordered upgraded tool restore + post-tool cargo slot reconciliation + Armada prereq filtering, `WC_COLONY_OP` `RemoveBuilding`/`RemoveTurret`/`Update` + post-condition checks, deferred star purchase (`TryPurchaseOffer` -> `OnShutdown0` mode=2), negative `mWaterScore` (`-1.0f`) preservation, cross-tick `TFX_ABDUCT` tracking, `ResetRelationship` peace sync + war flag `0x20`, local `.adventure` caching before `Accept`, full `SW_MONOLITH` persistence (`mPlanetObjects`, ornament, T1 species), `MarkNPCStores(true)` after badge restore, teleport pause/same-star guards, and `cCityData*` leak cleanup.
  - **Galactic Adventures**: invoked `CancelHistoryEntry` (`0x00F3BF50`) + dirty bump on `UndoRoute::Synced` (fixing jammed Undo/Save and silent reverts), called `DropItem` + `cScenarioPlayMode::Unlink` (`0x00F1B140`) on `PROP_GATE_OPEN` (fixing Kind 6/8 key-gate softlocks), enabled all non-lethal captain abilities + Mind Meld + Cone Stun in `h_CreatureAbilityHit`, isolated partner teleporters (`0x00F231D0`) from local posse members, accepted `kind == 8` ("The Captain") + Retaliate/Follow/Flee/Socialize targets in `h_MatchesBehaviorTarget`, synced Follower defeat banners for reasons 2/3 (`SetFailMode`), registered/cleaned up `SpawnMissingActor`, allowed non-creature talk bubbles, and gated Shared Editor marker limits at `CanPlaceClass`/`CanCloneObject` instead of null-dereferencing `0x228`.

## [0.8.10.2] - 2026-12-23

Civilization stage usability & softlock fixes plus a major co-op party difficulty overhaul across all 6 stages (`BUG-2073` through `BUG-2076`). Fully wire-compatible with `0.8.6` through `0.8.10.1`.

### Fixed
- **Civ City Planner F9 Ownership Priority (`BUG-2073`)**: pressing F9 inside the City Planner now targets the currently edited city (if owned by you) instead of off-screen map vehicles that Spore keeps marked selected, and hides off-screen vehicles while editing the shared capital (`kShared`).
- **Civ Together & Space Mirror Diplomacy Comm Screen Softlock (`BUG-2074`)**:
  - Closed the Comm Screen UI cleanly via `cCommManager_CloseCommScreen` + `IMessageManager::MessagePost(0x0490D429)` (matching `SporeApp.exe` `0x00AEA190`) whenever a blocked Together-mode Civ diplomacy action or Space mirror-empire action is intercepted, preventing `cCommManager`'s click handler (`0x00AEBD21 -> 0x00AEA7D0`) from clearing `[cm+0x20]` while leaving an unclickable modal stuck on screen.
  - Suppressed phantom incoming NPC diplomatic option-picker requests (`declare war`, diplomatic favors, trade-route proposals, tribute demands) generated by local Guest NPC AI in Civ Together mode, while preserving NPC Surrender offers, City-Buy negotiations, and player-opened Diplomacy screens.
- **Civ Shared-Capital Building Palette & Ownership Feedback (`BUG-2075`)**: matched Guest City Planner building palette tiles to the Host's capital designs while editing the shared capital (`kShared`) so tiles match what actually builds there (while keeping Guest vehicle tiles and Guest-owned city building tiles showing personal designs), and clarified bilingual (EN/RU) save toasts explaining that personal building plans apply to Guest-owned cities (captured or received via F9).

### Changed
- **All-Stage Co-op Party Difficulty Overhaul (`BUG-2076`)**:
  - Enabled **`auto` by default** for `all.party_difficulty`, scaling from **2 players upward** (`1p = 100%`, `2p = 135%`, `3p = 170%`, `4p = 200%`), added **`250%`** and **`300%`** tiers, and made `all.party_difficulty` **live-adjustable mid-game** (`Scope::Live`) in F9 -> Settings with updated 5-language tooltips.
  - Extended symmetric difficulty scaling across all remaining stage gaps: **Cell** (Host scales newly spawned NPC combat cell HP `>= 2`; Host and Guests scale NPC bites/chunks on their avatar via fractional accumulation), **Tribe Together** (Main Huts & Tool Shacks in both directions, preserving the 1.25x Epic incoming cap), **Civ Together** (NPC siege damage on player buildings, City Halls & turrets, plus symmetric religious conversion scaling via fractional accumulation), **Space Together** (planetary colony buildings, City Halls & turrets without double-scaling UFOs or creatures), and **Galactic Adventures** (`auto` raised to `+25%` per extra captain: `2p = 125%`, `3p = 150%`, `4p = 175%`, plus `250%`/`300%` support).

## [0.8.10.1] - 2026-12-23

Targeted post-`0.8.10` stability hotfix resolving **15 verified bugs across 5 tickets (`BUG-2068` through `BUG-2072`)**: fixes cross-session `0x7B` outfit/Civ design registration, GD-67 Rivals handoff on Galaxy Menu / direct-host / offline-to-host flows, deferred Tribe food `r.owed` broadcast race, double Space archetype tools, Civ guest `save_end()` mirror preservation, Shared Adventure Editor native Leader `rev` bumping & Follower undo state, `editor_depth` hit-radius preservation, complete solo Space save isolation (`own_world::space_other()`) across Space/Squadron subsystems, and Space trade session-end & rivalry host budget edge cases. Fully wire-compatible with `0.8.6` through `0.8.10`.

### Fixed
- **Cross-Session Outfit & Design Registration (`BUG-2068`)**: cleared the stale `species::g_reg` registration cache on `session_reset()` via `RegCache` and `should_register_shared_bundle()` so `0x7B......` outfits and Civilization designs continue registering cleanly in subsequent co-op sessions.
- **Rivals GD-67 Handoff, Tribe Food Race, Space Archetype Tools & Civ Save Mirrors (`BUG-2069`)**:
  - Applied persisted `sporecoop_rivals.txt` handoffs cleanly across delayed Galaxy Menu loads, direct hosting from an already-open slot, and offline-load followed by `do_host()`.
  - Deferred `MSG_RES` broadcast until after `r.owed` Tribe food payments complete and accumulated concurrent `MSG_RES_ADD` packets without overwriting `g_food_pending_target`.
  - Prevented delayed mid-game consequence card picks from running `a_SetArchetype` a second time and double-granting Space archetype tools.
  - Added `civ::exists_for_save()` and removed the `kCiv` mode gate in `civ_guest::save_end()` so live guest vehicle mirrors survive saves outside `kCiv`.
- **Shared Adventure Editor & 3D Depth Handle (`BUG-2070`)**:
  - Bumped `g_host.state.rev` and emitted `K_SNAPSHOT` when the Leader broadcasts `BLOB_RESOURCE` from native `CommitHistory`/`Undo`/`Redo`, and included local `native_ok` availability in Follower `h_CanUndo`/`h_CanRedo` while `g_pending_undo_ops` is non-empty.
  - Updated `editor_depth::refresh_handle()` cube metrics before `compute_drag_axis()`, hover detection, and `h_OnMouseDown` instead of resetting `hit_radius` to `14.0f`.
- **Complete Solo Space Save Isolation (`BUG-2071`)**:
  - Enforced `own_world::space_other()` (including atomic `g_cached_space_other` for worker-thread hooks) across core Space star/planet/terraforming sync, `space_map` rosters and kept colonies, `space_diplomacy` and Together-mode guest diplomacy/superweapon/tribute restrictions, `space_contracts`, `space_trade` (clean item-preserving refusals), `space_allies`, and `squadron` / `coop.cpp` / `puppets.cpp` fleet sync (`K_ESCORT_STATE`).
- **Space Trade Session-End Delivery & Rivalry Host Budget (`BUG-2072`)**:
  - Reconciled pending `K_TOOL`/`K_SELL` payloads before clearing `g_pending_trade` in `space_trade::on_session_end()`, snapshotted pre-teardown session/rivalry/settings metadata, and deferred out-of-Space Tier-3 superweapon rank validation into `pay_owed()`.
  - Retained same-epoch Host budget split/merge deltas in `space_rivalry::apply_pending_money_task()` when the Host is transiently outside Space instead of discarding them.

## [0.8.10] - 2026-12-22

Major multiplayer stability, gameplay polish, UI parity, security, and architecture release resolving **85 verified bug, UI, audit, and architecture tickets (`BUG-1983` through `BUG-2067`)** since `0.8.9`: eliminates unwanted global multiplayer pauses (`core.no_mp_pause`), closes 35 cross-stage UI rendering gaps across all 6 stages, fixes 69 pre-release deep-audit bugs (crashes, UAF/SEH leaks, Rivals/economy exploits, save stripping, solo-save isolation, and `Present()` deferrals), incorporates full community and livestream bugfixes, and completes the 15-stage core refactoring (`LiveRef` lifetime safety, grouped global state, unified module lifecycle, flat module splits, lossless frame diagnostics, unified chat, and sanitizer build isolation). Wire-compatible with `0.8.6` through `0.8.9` (only optional trailing fields added).

### Fixed
- **Global Multiplayer Pause Elimination & Live Overlay Safety (`BUG-2034`, `BUG-2052`)**:
  - Added `core.no_mp_pause` (`pause_guard`) so opening the Planner, Sporepedia, Esc/Options menu, Civ/Space Diplomacy screen, Cell Pause, or Help/Timeline overlay no longer freezes the simulation for everyone in multiplayer, while preserving real engine pauses (`SaveGame`, stage exits, editors, and loading screens) via an interleaving-safe `PauseTracker`.
  - Fixed Civ diplomacy target liveness (`[ev+0x28]`/`[ev+0x20]` and `kCityPol = 0x30` instead of uninitialized `[ev+0x18] == 0xFFFFFFFF`), deferred overlay exits out of `Present()`, registered all pause-guard depths in `CALL_GUARD_DEPTH`, and scoped Civ `h_CityListener` specialty-dialog `Resume()` strictly to the captured city (`[playerCiv+0x44C]`).
- **Full-Game UI Rendering Parity Across All 6 Stages (`BUG-2035`, `BUG-2036`, `BUG-2037`, `BUG-2038`, `BUG-2039`, `BUG-2040`, `BUG-2041`, `BUG-2042`, `BUG-2043`, `BUG-2044`, `BUG-2045`, `BUG-2046`, `BUG-2047`, `BUG-2048`, `BUG-2049`, `BUG-2050`, `BUG-2051`)**:
  - **Cell & Creature (`BUG-2035`, `BUG-2036`, `BUG-2037`)**: added binary-verified Cell `Cell_QueueEvent(2)` non-lethal hurt VFX/audio feedback with singleton null guards, Creature `SocialMeter_FailDrain` and prompt polish, floating gold `+N` DNA popups (`cCreatureUI_AddDnaGain`), and localized part-unlock notices (`App::Property::GetText`).
  - **Tribe (`BUG-2038`, `BUG-2039`, `BUG-2040`, `BUG-2041`, `BUG-2042`)**: synced guest weapon/instrument ability cooldown sweeps (`TribeAbility_SelectedCD`), building/hut HP rollovers, planner totem visuals, right-rail roster activity badges (`TribeRoster_ActivityStatus` with null `+0xB4C` guard) and baby growth bars, social meter polish, and penned wild animals (isolated from Tribe Rivals).
  - **Civilization (`BUG-2043`, `BUG-2044`, `BUG-2045`, `BUG-2046`)**: synced unclaimed spice geyser capture bars/beams (`cCommodityNode_StartClaiming`/`CancelClaiming`) with anti-premature-capture guest clamp and reliable cancel packets, filtered right-rail vehicle roster tiles while keeping minimap radar blips, synced Together superweapon cooldowns and trade cash VFX (releasing `IVisualEffect*` cleanly on teardown), forwarded Civ Rivals incoming NPC diplomacy comm alerts via `CreateCivCommEvent` + `ShowCommEvent` with proper `nullptr` `cCity*` arg2, and synced guest planet-won UI.
  - **Space, Galactic Adventures & Shared HUD (`BUG-2047`, `BUG-2048`, `BUG-2049`, `BUG-2050`, `BUG-2051`)**: added Space floating ship combat HP rollovers, galaxy-map raid/eco-disaster event beacons and accurate `cMissionEradicate`/`cMissionBiosphere` + `mbIsDiseased` HUD counters, GA follower combat HP rollovers, act countdown clock sync, `ScenarioPlay_SetFailReason` defeat text, crash-safe `Scenario_ShowTalkBubble` guards (`[0x016C7D88]` + `Scenario_CanShowTalkBubble`), downed-captain countdown HUD, Shared Adventure Editor UI refresh, Civ/GA partner minimap blips, overlay clipping, and F9 z-order fixes.
- **Creature Stage Befriending, Packmates, Migration, Own Progress & Revive (`BUG-1983`, `BUG-1984`, `BUG-1985`, `BUG-1990`, `BUG-2016`, `BUG-2022`, `BUG-2023`, `BUG-2024`, `BUG-2025`, `BUG-2026`, `BUG-2054`, `BUG-2055`)**:
  - Fixed the simultaneous host+guest befriending `SocialResponse_Tick` crash (`BUG-1983`), propagated `g_engage_seq` across all social messages (`BUG-1984`, `BUG-1990`), fixed stuck Creature/Tribe combat music (`BUG-1985`), synced wild cocoons, repaired nest migration, pack restoration, social/revive edge cases, and own-species quests (`BUG-2022`..`BUG-2026`).
  - Rewrote `with_guest_posse_stripped` using COM-safe `AddPosseMember`/`RemovePosseMember` + `LiveRef` + SEH swap recovery (`BUG-2054`), cleared `g_px` on `npc::on_world_change`, hardened `MSG_NPC_MEAT`, and fixed shift-by-99 UB in `drama.cpp`.
  - Prevented double migration DNA in `own_progress` and remote `+500` DNA migration spoofing, added monotonic `DebtGuard` with wire-compatible optional `gen` and `WORLD_STATE` debt clearing in `own_progress.cpp`, cleared `g_kill_body` on Creature exit and guarded `PvpDamageScope`/`h_GoalUpdate`/`h_Scale` against SEH unwinds, stopped guests from overriding host-verified social ability levels in `host_act`, and fixed Host `+10` Influence loss in Creature Rivals (`BUG-2055`).
- **Tribe Stage Audio, Selection, Epics, Saves, Buildings & Rivals (`BUG-1986`, `BUG-1987`, `BUG-1988`, `BUG-1991`, `BUG-1992`, `BUG-2004`, `BUG-2005`, `BUG-2027`, `BUG-2028`, `BUG-2029`, `BUG-2030`, `BUG-2057`)**:
  - Relayed all 12 Tribal `SocialSession` instrument audio stems with unified post-stage shutdown (`BUG-1986`, `BUG-1991`), fixed "Select Entire Tribe" roster highlighting (`BUG-1987`), preserved nearby live co-op epics across Ctrl+S/normal/autosaves and verified via `.spo` reload (`BUG-1988`, `BUG-1992`), fixed thrown-spear Civ-notes VFX, red tool huts, taming softlock, armed abilities, move arrows, death lag, and defeat audio (`BUG-2027`..`BUG-2030`).
  - Removed asymmetric `mode_id() == kTribe` gates in `save_end()`, `epic_save_strip_end()`, and `epic_session_end()` so Outfitter saves preserve guest mirrors/epics without solo-save leaks, gated `CMD_CONQUER` and `CMD_BABY` against unauthenticated village captures and free babies/food, enforced `GD-56` tool move/rotation ownership and pickup proximity in `worldobj.cpp`, and validated tool unlock masks and Together food costs in `tribe_buildings.cpp` (`BUG-2057`).
- **Civilization Stage, Rivals Core & Superweapon Votes (`BUG-1989`, `BUG-2013`, `BUG-2014`, `BUG-2015`, `BUG-2031`, `BUG-2032`, `BUG-2033`, `BUG-2056`, `BUG-2058`, `BUG-2064`)**:
  - Isolated Civilization role cooldowns by persistent `player_key` with host confirmation (`BUG-1989`), fixed `BaseDistance Far` pre-spawn, dead vehicle ghosts, air unlock leak, War trade teardown, capital buyout blocks, and turret ruins (`BUG-2031`..`BUG-2033`).
  - Eliminated the `2^N` Draft payout reconnect dupe and Cell->Creature double payout, promoted live finishers when `#1` disconnects during catch-up, and closed fail-open `GD-41` (`SmoothOver`) and `Protect` bypasses across all 4 Rivals stages (`BUG-2056`).
  - Backed Civilization Together planner refunds by host-verified spend pools, restored `ruined`/`hp`/`rot` on move rollback, guarded Space Colony Planner against Space Rivals/separate Space saves/foreign cities, wrapped `civ_wallet::PayAs` in SEH swap recovery, prevented `unpause_tick` from breaking the Civ Rivals host barrier or `SaveGame`, isolated separate Space saves in `civ_arrival`/`own_captain`/`civ_own_designs`, and stripped vehicles unconditionally in `own_designs_save()` (`BUG-2058`).
  - Closed all 3 superweapon vote `BUG-1946` bypasses and multi-stuck guest kick spam in `vote.cpp`, completed `GD-67` host handoff (`sporecoop_rivals.txt` + `sporecoop_own_progress.txt`), enforced tier-guard on `kCell` and `Brain >= 1` `kCreature`, fixed `on_player_leave` `kOwnDesign` cancellation, and defaulted empty `Session::kick()` reasons (`BUG-2064`).
- **Cell Stage & Cell Rivals (`BUG-2011`, `BUG-2053`)**:
  - Fixed `MSG_CELL_MATE` direction and `SpecialGrab` `part_a >= 64` host OOB crash + contact range validation, wrapped `h_Pair`/`h_Zap` mutations in SEH swaps, and hardened Cell Rivals `SK_PROGRESS`, `SK_PVP_HIT`, and `kSubPvpKill` server-side validation (`BUG-2011`, `BUG-2053`).
- **Space Stage Trade, Finale, Diplomacy, Squadron & Rivals (`BUG-2059`, `BUG-2060`, `BUG-2061`)**:
  - Fixed the `space_trade` `g_pending_trade` vs `tick_pending()`/`on_session_end()` race causing spice dupes and false `K_SELL` payouts, preserved ACK delivery under queue load, and restored `g_demand.undo()` on `K_SELL` refunds (`BUG-2059`).
  - Gated `space_finale` and `space_ext` on `own_world::space_other()` / `peer_in_session_space()` so joining from an endgame save cannot trigger instant Space Rivals wins or free Staff of Life, restored remote-sector emigrated guest Influence and `+20` Chronicle alliances in `space_rivals.cpp`, cleared `g_chronicle_tracker` in `PLAYER_STATE`, and prevented premature home star reports / R7 spoofing (`BUG-2060`).
  - Hardened `K_STAR_OWNER` and enforced `GD-47` host-side in `space_diplomacy.cpp`, rate-limited and capped `K_BADGE_PROGRESS`, fixed legacy F9 Space Rivals war sync and water clamping in `spacecoop_terra.cpp`, blocked `space_rivalry` `K_REQ` during unified Space Rivals, fixed `squadron` `g_escort_mirror_of` ABA erasure and dying-mirror save stripping, corrected the 1000x `Session::pending_to()` backpressure unit mismatch across Space modules, fixed UTF-8 city names and `cCityData` leaks in `space_allies.cpp`, added `space_other()` in `space_planets.cpp`, and made RAID/ECO/MISSION beacon jumps free (`BUG-2061`).
- **Galactic Adventures & Shared Adventure Editor (`BUG-2017`, `BUG-2062`, `BUG-2063`)**:
  - Preserved shared lives across leader handoff (`BUG-2017`), fixed 0-life follower immortality / `LIFE_DOWNED` spam and premature leader mission fail with accurate `has_fail_reason` (`BUG-2062`).
  - Prevented stale follower `BLOB_RESOURCE` from wiping leader markers (optional `base_rev`), shifted marker `act` bindings on `OP_ADD_ACT`/`OP_DELETE_ACT`, fixed 3 concurrent blob ordering/echo/playtest-flush races, and closed 3 Undo/Redo `GD-50` & deadlock bugs (`BUG-2063`).
- **Core Stability, `Present()` Deferrals, SEH Safety, Networking, UI/i18n, SporeKit & Installer (`BUG-2006`, `BUG-2007`, `BUG-2008`, `BUG-2009`, `BUG-2010`, `BUG-2012`, `BUG-2018`, `BUG-2019`, `BUG-2020`, `BUG-2021`, `BUG-2065`, `BUG-2066`, `BUG-2067`)**:
  - Hardened raw pointer caches with `LiveRef`, capped DBPF RefPack decompression and wire floats, improved NAT/port UX, 5-language localization, Russian plurals, and Wine VPN adapter detection, and hardened loader/SporeKit ABI, D3D9 locking, watchdog, console buffers, cheats readability, INI BOM `read_int`, `symbols_reverse` PE `SizeOfImage` bounds, UTF-16 surrogate decoding, and installer download/dialog/root-drive paths (`BUG-2006`..`BUG-2010`, `BUG-2012`, `BUG-2018`..`BUG-2021`, `BUG-2066`, `BUG-2067`).
  - Deferred direct UI/3D/DBPF/economy/disk-flush operations out of `Present()` (`SK_EV_FRAME`) across 16 core and stage modules (`BUG-2065`) and hardened `savestrip`/`gamefixes` SEH recovery (`BUG-2066`).
- **Architecture, Diagnostics, Testing & Hygiene Overhaul (`BUG-1993`, `BUG-1994`, `BUG-1995`, `BUG-1996`, `BUG-1997`, `BUG-1998`, `BUG-1999`, `BUG-2000`, `BUG-2001`, `BUG-2002`, `BUG-2003`)**:
  - Isolated host unit build directories by sanitizer mode with CI `win_tests.exe` execution (`BUG-1993`), upgraded network simulator pacing and 4p reorder assertions (`BUG-1994`), migrated cross-frame pointer maps to `LiveRef` (`BUG-1995`), added lossless full-minute frame histogram and per-phase `on_frame` timing (`BUG-1996`), grouped 96 `coop_state.h` globals into cohesive state structs (`BUG-1997`), unified all 21 remaining module lifecycle hooks (`BUG-1998`), decomposed `session_glue.cpp` callbacks and standardized wire codecs (`BUG-1999`), split monolithic `tribe.cpp`, `npc.cpp`, and `spacecoop.cpp` into focused flat modules (`BUG-2000`), retired 35 obsolete `COOP_FIX` switches (`BUG-2001`), unified `ChatMessage` history and cached UI wrap (`BUG-2002`), and enforced ticket documentation hygiene (`BUG-2003`).

## [0.8.9] - 2026-12-19

Major stability, object-lifetime, and multiplayer polish release resolving **107 verified bug & test tickets (`BUG-1876` through `BUG-1982`)** across every stage, Rivals mode, Galactic Adventures, votes, wallets, and F9 UI: fixes a Tribe `member_in_combat` heap out-of-bounds crash, Galaxy Menu null-`cPlayer` crash, campaign loads interrupting Galactic Adventures, Galactic Adventures enemy AI ignoring guest captains, recycled-address object identity across Tribe/Creature/Space, Cell Rivals & Own Progress reconnect/rollback/debt edge cases, Civ wallet precision & superweapon consent/queueing, Space cargo-restore/raid-ID/trade/war enforcement, vote round scoping, live third-person `Ctrl+Scroll` FOV, and 5-language UI polish. Wire-compatible with `0.8.6` through `0.8.8.7` (`session 1.6`, `creature 1.8`, and `space 1.12` only append optional trailing fields).

### Fixed
- **Crash Guards, Object Lifetime & World-Load Safety (`BUG-1876`, `BUG-1877`, `BUG-1878`, `BUG-1879`, `BUG-1905`, `BUG-1926`, `BUG-1932`, `BUG-1933`, `BUG-1968`, `BUG-1973`, `BUG-1978`, `BUG-1980`, `BUG-1982`)**:
  - Fixed a Tribe Stage heap out-of-bounds crash in `member_in_combat()` (`BUG-1982`) by checking native `cCombatant::GetState` (`+0x34 != 2` with `skg::readable`) instead of reading creature-only `is_dead` (`+0xB5E`) past the end of huts and tool racks.
  - Fixed the Galaxy Menu null-`this` crash in `cPlayer::GetConsequenceTrait` when hovering Sporepedia species cards (`BUG-1876`), restored `GalaxyMenu_SimReset` on editor quit with an adaptive WAN transfer window (`BUG-1877`), added a pre-editor `MSG_HOST_BUSY` long-wait hint so slow guest editor loads (`>30 s`) do not trip disconnect timeouts (`BUG-1879`), and hardened netcode handshake family validation, `stage_compat` UAF, and SporeKit input/PE/console guards (`BUG-1878`).
  - Deferred queued campaign world loads until an active Galactic Adventure mission exits (`BUG-1968`) and cancelled stale pending host loads on Leave or newer campaign supersession (`BUG-1980`).
  - Added `LiveRef` / serial identity verification against recycled addresses in Tribe animal/herd teardown (`BUG-1926`), Tribe chief cleanup (`BUG-1933`), Space NPC ship fleet targeting (`BUG-1973`), and Creature global puppet AI suppression (`BUG-1978`), and blocked Armada, planet, and trade queries from reading suspended Space worlds (`BUG-1905`, `BUG-1932`).
- **Tribe Stage HUD, Chief Scale, War Targeting & Rivals Food (`BUG-1882`, `BUG-1887`, `BUG-1897`, `BUG-1898`, `BUG-1927`, `BUG-1928`, `BUG-1934`, `BUG-1935`, `BUG-1940`, `BUG-1948`, `BUG-1949`, `BUG-1969`, `BUG-1974`, `BUG-1979`)**:
  - Prevented `Totem_AddSegment` 6th-piece overflow, added animal/egg pen and null spatial arithmetic guards, and added Civ/Squadron stage-init guards (`BUG-1882`).
  - Verified Tribe social instrument and combat weapon HUD slots against the binary (`BUG-1969`), stopped stale guest orders (`BUG-1974`) and cooling-down selected tools (`BUG-1979`) from firing abilities on unselected villagers, and prevented Tribe Social mode and Rivals War from turning social clicks into hostile attack orders against partners (`BUG-1948`, `BUG-1949`, `BUG-1887`).
  - Cleaned up the 1.3x co-op chief scale bonus across solo saves, shared Tribe worlds, and native leader switches (`BUG-1935`, `BUG-1940`, `BUG-1934`).
  - Enforced Tribe Rivals raid food conservation (`BUG-1897`), grace-period away-editor food preservation (`BUG-1898`), live-villager raid credit validation (`BUG-1927`), and slot-reuse purging of pending gifts, raids, and hit records (`BUG-1928`).
- **Space Stage Trade, Cargo Restore, Raids, Armada & Rivals (`BUG-1881`, `BUG-1888`, `BUG-1902`, `BUG-1908`, `BUG-1909`, `BUG-1920`, `BUG-1925`, `BUG-1930`, `BUG-1931`, `BUG-1937`, `BUG-1938`, `BUG-1939`, `BUG-1943`, `BUG-1944`, `BUG-1945`, `BUG-1947`, `BUG-1951`, `BUG-1952`, `BUG-1953`, `BUG-1954`, `BUG-1959`, `BUG-1966`, `BUG-1967`, `BUG-1972`, `BUG-1976`, `BUG-1977`, `BUG-1981`)**:
  - Guarded uninitialized `Space_GetCurrentContext`/land/colonize crashes and hooked partner mirror attitude (`BUG-1881`), updated Space empire archetypes on live Rivals tally changes (`BUG-1888`), cancelled queued Galactic Core flights when switching to Rivals (`BUG-1967`), prevented double shared-budget subtraction when re-entering Rivals while a guest is away (`BUG-1981`), and hardened Space map/finale/allies landing readiness (`BUG-1902`, `BUG-1966`, `BUG-1976`).
  - Preserved Together badge events and pending trades across editor visits (`BUG-1908`, `BUG-1909`), refunded charges on declined rank-gated tool gifts (`BUG-1930`), protected later demand windows from late spice refusals (`BUG-1931`), blocked rejoining guests from trading out of temporary host cargo (`BUG-1937`), protected full cargo-restore queues against silent gift loss (`BUG-1938`, `BUG-1939`), capped Give button labels to actual cargo counts (`BUG-1947`), and cancelled stranded spice offers with proper refunds when trade is disabled (`BUG-1972`, `BUG-1925`).
  - Blocked allied and direct spice transfers across Space Rivals borders after war (`BUG-1920`, `BUG-1943`), bound Space page `Declare war`, `Jump to`, contract `Accept`, spice sale, `Armada Land`, and rescue controls to exact targets, alliances, and planets (`BUG-1944`, `BUG-1945`, `BUG-1951`, `BUG-1952`, `BUG-1953`, `BUG-1954`, `BUG-1959`), and matched delayed Space raid defense reports by active raid ID (`space 1.12`) with per-planet helper announcements (`BUG-1977`).
- **Cell Stage, Cell Rivals & Friendly Fire (`BUG-1883`, `BUG-1889`, `BUG-1890`, `BUG-1891`, `BUG-1903`, `BUG-1907`, `BUG-1910`, `BUG-1912`, `BUG-1915`, `BUG-1916`, `BUG-1917`, `BUG-1918`, `BUG-1919`, `BUG-1936`, `BUG-1955`, `BUG-1956`)**:
  - Isolated Cell editor world-sharing in Own Progress/Rivals, guarded cross-species outfit overwrites, and fixed KO respawn toast names (`BUG-1883`).
  - Hardened Cell Rivals & Own Progress reconnects, diet/DNA refunds, save loads, and rollback tracking: preserved prior kills on equal progress (`BUG-1889`), prevented late restores/reports from clobbering newer diets, spends, or refunds (`BUG-1890`, `BUG-1903`, `BUG-1910`, `BUG-1918`, `BUG-1919`), bound PvP meat penalties to player identity instead of recycled slots (`BUG-1891`), stopped rejected/denied meals from causing false finishes or deducting food in the next world (`BUG-1907`, `BUG-1912`, `BUG-1917`), enforced disputed-finish and rollback-ACK deadlines with bounded expiry (`BUG-1915`, `BUG-1916`), and cleaned up pool teardown in pause-rejoin tests (`BUG-1936`).
  - Enforced the guest damage cap and live toggle check on host Cell friendly fire (`BUG-1955`) and stopped ignored hits from blocking revival or crediting kills on already-defeated avatars (`BUG-1956`).
- **Creature Stage, Own Progress & Downed Disconnects (`BUG-1892`, `BUG-1893`, `BUG-1894`, `BUG-1895`, `BUG-1896`, `BUG-1901`, `BUG-1906`, `BUG-1921`, `BUG-1922`, `BUG-1923`, `BUG-1924`, `BUG-1941`, `BUG-1942`)**:
  - Hardened Own Progress mode transitions, world isolation, and restore handshakes: cleared stale Own Wallet holds on re-enable (`BUG-1892`), prevented revives from copying another world's progress (`BUG-1893`), delayed restore ACKs until the avatar/Cell is live (`BUG-1894`), preserved queued Creature rewards and post-reward reports (`BUG-1895`, `BUG-1896`), isolated queued rewards and stage-end evolution clicks per world (`BUG-1901`, `BUG-1906`), and added a safety timeout to `awaiting_debt`.
  - Fixed downed-disconnect accounting so guests (not the host or recycled slot placeholders) receive the revive DNA charge, Own Progress revive debt, and revive cooldown (`BUG-1921`, `BUG-1922`, `BUG-1923`), and allowed Creature knockout retries across brief player-state gaps (`BUG-1924`).
  - Bound Creature social retries to the current prompt/ability (`BUG-1941`) and unfroze the previous NPC cleanly when switching targets after a refused click (`BUG-1942`).
- **Civilization Stage, Superweapons, Votes & F9 UI (`BUG-1899`, `BUG-1900`, `BUG-1904`, `BUG-1914`, `BUG-1929`, `BUG-1946`, `BUG-1950`, `BUG-1957`, `BUG-1958`, `BUG-1960`, `BUG-1961`, `BUG-1962`, `BUG-1963`, `BUG-1964`, `BUG-1965`, `BUG-1970`, `BUG-1971`, `BUG-1975`)**:
  - Fixed Civ wallet partial-ACK mismatches, float precision, and balance-limit rounding (`BUG-1899`, `BUG-1900`, `BUG-1904`), stopped Civ Rivals gifts from debiting senders when an ally cannot receive funds (`BUG-1958`), purged departed recipients' pending gifts, trade prompts, and Influence cooldowns (`BUG-1929`), kept the 3-player F9 recipient picker visible on walletless peers (`BUG-1970`), displayed private refusal notices when the host rejects a Civ gift (`BUG-1971`), and stopped military vehicles from shooting teammates after a vanished-creature order (`BUG-1950`).
  - Required full vote approval before host `Start now` superweapon fire (`BUG-1946`), fixed guest superweapon Ready UI and vote counts (`BUG-1957`), cancelled host charges if the requesting guest leaves (`BUG-1961`), preserved pause-queued superweapon shots when a second approval arrives (`BUG-1963`), and blocked superweapon test commands while exiting Civilization (`BUG-1964`).
  - Scoped vote approvals to exact round IDs and stage modes (`session 1.6` / `creature 1.8`, `BUG-1975`, `BUG-1960`), prevented delayed caption-covered Ready clicks (`BUG-1962`) and stale Give buttons (`BUG-1965`) from affecting newer votes or recipients, fixed lobby colour cursor advancement after reconnect refusals (`BUG-1914`), and added 5-language UI strings for new trade and adventure notices.
- **Galactic Adventures, Camera, Teamplay, Overlays & Tooling (`BUG-1880`, `BUG-1884`, `BUG-1885`, `BUG-1886`, `BUG-1911`, `BUG-1913`)**:
  - Fixed Galactic Adventures enemy AI targeting of guest captains (`MatchesBehaviorTarget`), guarded teardown explosions against firing on session exit, fixed GA social relations, and added cinematic, pool, and Shared Adventure Editor 1024-marker caps (`BUG-1880`).
  - Applied live `Ctrl+Scroll` third-person FOV after `cCameraManager::Update` and added vertical fallback when editor depth drag faces the camera (`BUG-1884`); added `pack_heal` hysteresis, Guide/History overlay cover, 10 s shared toast batching, `diag frameLimitMS`, and Creature social failure toasts (`BUG-1885`).
  - Hardened developer symbols and test tooling (`BUG-1886`, `BUG-1911`, `BUG-1913`): DWARF line-0 `triage_symbols_check`, `lab_selftest` script timing, duplicate suite-name linting, small-creature DBPF test acceptance, and palette-independent lobby colour tests.

## [0.8.8.7] - 2026-12-18

Targeted co-op stability patch fixing two community-reported multiplayer issues (`BUG-1874`, `BUG-1875`): guests missing or seeing misplaced wild creatures in nearby Tribe Stage nests (Together and Rivals), and guests still inheriting the host's consequence trait or cached consequence abilities in Creature and Tribe Stages. Fully wire-compatible with `0.8.6` through `0.8.8.6`.

### Fixed
- **Tribe Stage Wild Nest Visibility & Placement on Guests (`BUG-1874`)**:
  - Updated `views::h_Relevance` (`view_centres.cpp`) to use Spore's full camera relevance radii (`100 m / 150 m`) instead of the smaller `75 m / 112 m` village sphere for partner view spheres, and added `75 m / 112 m` village spheres for rival guests' villages in Tribe Rivals so nearby nests stay active on the host even when a guest pans away.
  - Replaced single-cached-herd lookup in `npc.cpp` (`proxy_herd` and `away_locals`) with nearest-nest selection (`pick_best_nest_herd_index` / `find_best_nest_herd`, preferring enabled `+0x218` nests on near ties) so multi-nest wild species are never dumped into distant or disabled nests `127-150 m` away.
  - Widened RTS view sync relevance to `150 m` (`kRtsViewRelevance`), added viewport-center planet raycast fallback when the RTS cursor is off-planet or over HUD/minimap (`modes.cpp`), retried `creations::local_species()` in `guest_tick` for late-arriving custom wild species, and extended `check_listed()`, live proxy visibility restore, and `h_CreatureViewUpdate` LOD keep-alive to Tribe Stage (`BUG-1874`).
- **Guest Consequence Traits & Cached Consequence Abilities (`BUG-1875`)**:
  - Cleared all four cached `cPlayer+0x698` consequence ability bitmask keys (`0x05FF7927` / `0x05FF7928` Creature and `0x05FF7BAF` / `0x05FF7BB6` Tribe, verified against `SporeApp.exe` `0x00D1F400` in `binary_truth_check.py`) and called `AbilityBar_Rebuild()` on card changes and once per `(world_epoch, mode)` once the HUD bar and avatar are ready, so guests receive their own Raging Roar / Siren Song / Summon Flock and Tribal consequence abilities instead of stale host caches.
  - Computed guests' Creature consequence cards using `creature_card_from_progress()` with live `Creature_TraitDenom` (`0x01582E38`) and `Timeline_DispositionClamp` (`0x016ACE30`) whenever a guest's Cell card differs from the host's, eliminating host `UITimeline+0x250` Cell bias leakage.
  - Stopped seeding host `social`/`combat` progress into newly seen guests in Rivals mode (`seed_for_mode`), credited `history::combat_win(actor, 25.0f)` on guest wild species extinctions in Creature Rivals, guarded `wsync` `"stages"` before the first `K_RECORD` arrives (`guest_awaits_own()`), preserved in-memory Cell records on first world bind (`book_load()`), and accepted late Cell->Creature `K_CELL` updates (`BUG-1875`).

## [0.8.8.6] - 2026-12-17

Deep binary-truth and multiplayer UX hardening patch resolving **15 P0/P1 defects and game-data table mismatches (`BUG-1859` through `BUG-1873`)** across every stage: urgent Tribal guest thrown-spear crash fix, full resolution of missing/greyed-out guest Creature social bars, guest mating, Siren Song, Summon Flock, packmate social echoes, and corpse snapping, Tribe Rivals stuck-at-0% musical socializing, guest Beastmaster, alert/Shared Chieftain/Outfitter fixes, all 13 Cell Rivals part slots and partner electric VFX, Creature starter-tier & live `shared_dna` wallet fixes, Space badge sync & giftable consumables, Civ Rivals Static Bomb protection, Galactic Adventures Scan/Stone Axes/shared-lives/guest-led fixes, safe fullscreen RTSS crash dialogs, and automated binary-truth verification against `SporeApp.exe` / `.package` data. Fully wire-compatible with `0.8.6` through `0.8.8.5`.

### Fixed
- **Urgent Tribal Crash, Tribe Rivals Socializing & Tribal Parity (`BUG-1862`, `BUG-1863`, `BUG-1864`)**:
  - Populated live `ownerCombatant` (`[proj+0x524]`) and `[proj+0x5A8]` via `resolve_proj_owner_citizen()` when spawning cosmetic `cThrownSpear` projectiles on guests, fixing the deterministic `0x00001014` crash on the first thrown spear hit (`BUG-1862`).
  - Isolated `SocialMeterUI`'s pending delta queue (`[ui+0x10..0x18]`) inside `ScopedSocialUi` so Tribe Rivals guest musical socializing progresses and wins normally instead of sticking at 0% forever, and simultaneous Tribe Together village performances no longer collide (`BUG-1863`).
  - Fixed Guest `Beastmaster` (type `57`) via temporary staff slot `0xB` invocation, hardened `h_ShowEvent` (de-duplicating local relationship alerts, filtering Rivals host alerts before `o_ShowEvent`, removing dead Timeline IDs, and restoring `[hud+0x1C]`), generalized `Shared Chieftain` to any living survivor with full HUD weapon/instrument/consequence access, and deferred Outfitter Epic restore out of `Present()` via `run_outside_frame` with a 10 s timeout (`BUG-1864`).
- **Creature Social Bar, Mating, Siren Song, Summon Flock & Packmates (`BUG-1859`, `BUG-1860`, `BUG-1861`)**:
  - Eliminated all six root causes of missing or greyed-out guest `SocialMeter` bars: hooked `SporeCoop::Creature_SocialAbilityStatus` (`0x00D1E720`) to clear stale `0x941BD4BF` status-5 lockouts, emitted `K_RESULT(false)` on all five silent `host_engage` rejection paths, checked `meter_visible(m)` to reopen hidden meters, forced `SocialMeter_Reset` during `kWinHold` re-engages, cancelled stale meters cleanly on death/KO/distance/combat/target switch, stopped `h_BarUse` target re-clicks from forcing Sing on non-Sing prompts, and respected baby `IsAdult` round counts (`BUG-1859`).
  - Fixed `h_IsMateCand` rejecting synchronized NPC proxies (`!npc::is_proxy(c)`) so guest mating works again against live nestmates, and relayed `Siren Song` (`0x32`) both Host->Guest and Guest->Host with timed expiry clearing the guest proxy BT-goal slot `(2,1)` (`BUG-1860`).
  - Tracked transient `Summon Flock` (`0x33`) spawns separately from permanent pack slots, echoed guest social abilities to guest packmates via orientation + `PlayAbility` without triggering combat aggro, stopped retiring guest packmates after 2 s when far host AI pauses, and snapped dead edible creature corpses onto terrain (`BUG-1861`).
- **Cell Rivals Part Slots, Partner Electric VFX & Fragment Preservation (`BUG-1865`)**:
  - Fixed all 13 Cell Rivals part slot definitions (`cell_rivals_logic.h`) to match `SporeApp.exe` table `0x01483DD8` (`2=Jaw`..`11=Eyes`), restored partner Cell Electric charge glow and 21-point lightning bolts in `effects.cpp` while keeping `BUG-1266` safety, and extended Cell Rivals shared part-fragment preservation to guests (`BUG-1865`).
- **Creature Starter-Tier Guard, Hot-Join, Live DNA Wallet & Transition Votes (`BUG-1866`, `BUG-1867`, `BUG-1868`)**:
  - Fixed starter-tier social ability IDs (`0x22..0x25` instead of `0x31..0x34`), added binary-verified `species_ability_level_from_mag()` to convert per-type `+0x3C` damage magnitudes to true levels `1..5`, and gated Brain-0 checks on `own_progress::guest_synced()` and manual picks so evolved guest creatures are never wiped on reload (`BUG-1866`).
  - Guarded `species_line::kStored` on `in_host_planet_stage()` and cleared stale stored creatures, anchored Tribe Rivals' 2.0 s post-cinematic settle timer to actual cinematic completion with `save_busy` checks, and extended finished-Rivals stage-end vote bypass to Tribe/Civ Rivals while fixing `g_req_own_stage_end` clobber and `kCinematic` `end_cine` ordering (`BUG-1867`).
  - Prevented live `shared_dna` `1->0` toggles outside active Creature play from zeroing guest wallets, loaded persisted DNA books before `observe()`, paced guest away DNA through `dna_apply_own_wallet_gain`, fixed fresh Rivals vs Together `has==0` resets and revive-debt evolution bar updates (`dna_set_and_bar`), and synced 5-language tooltip text (`BUG-1868`).
- **Space Badges, Giftable Consumables, Off-Planet Ops, Civ Static Bomb & Adventures (`BUG-1869`, `BUG-1870`, `BUG-1871`)**:
  - Fixed Space `is_syncable_badge_event()` against `SporeApp.exe` `0x00FE5440`, removed 14 normal buyable Space consumables from `kAlwaysDeny[]`, synced guest off-planet `WC_COLONY_OP` edits via `sync_colony_cities_now()`, enabled guest-led Space `party_difficulty` scaling, and processed 3p/4p `K_SELL_ACK` demand undo (`BUG-1869`).
  - Protected Civ Rivals capitals from hostile `Static Bomb` (`sw_type == 9`, `0x01469290`) and fixed Tribe Rivals empty-mask draft fallback from Flaming Torches (`1`) to Stone Axes (`2`) (`BUG-1870`).
  - Removed false Galactic Adventures `0x1D` Scan heal and `0x3B` Stone Axes fear (adding `0x4B` Freeze and `0x55` StunningDance), fixed GA shared lives off-by-one (`4->3->2->1->0` all respawn before fail), enabled guest-led GA `ai_target` and NPC->puppet damage forwarding plus pre-scaled `party_difficulty` lethal checks, and flushed `g_deferred_blobs` before `EnterTestPlay` (`BUG-1871`).
- **Fullscreen RTSS Crash Dialog & Automated Binary-Truth Guard (`BUG-1872`, `BUG-1873`)**:
  - Moved RTSS module inspection off the faulting thread until after the lock-free short crash report, hid/minimized `game_window()` before showing the RTSS `MessageBoxW` so exclusive D3D9 fullscreen cannot cover it, and capped dialog wait to 45 s (`BUG-1872`).
  - Added `tools/tests/binary_truth_check.py` (wired into `make test`) to verify Cell part slots, Creature/Adventure ability IDs and magnitudes, Tribe indices, Civ superweapons, and Space badge event IDs directly against `SporeApp.exe` / pinned binary ground truth, and fixed stale RE comments (`BUG-1873`).

## [0.8.8.5] - 2026-12-16

Major Creature, Tribal, Rivals, UI/i18n, and diagnostics patch resolving **19 real-world multiplayer bug clusters (`BUG-1840` through `BUG-1858`)** discovered from live 3-player `v0.8.8.4` co-op playtesting and GitHub reports (`#230`): Creature socializing Dance/Charm prompt swap, stuck Round-1 social meter arc, dropped Sing replies and walking-away wilds/Rogues, away-editor Rogue shrinking and guest packmate invisibility/despawns past 130-250 m, infinite mating-call VFX, nest migration reloads and DNA cuts, Tribal defeat-reload 0-member softlock and mid-crisis autosaves, missing Tribal combat animations, spear throws, raid alerts, baby HP/scale/hit-sphere bugs, broken guest consequence abilities, Tribal Outfitter pet/Epic wipes, saved Rivals species reverts and false `#2` finishes, Present()-time Tribe Rivals transition crashes and 60-300 s black-screen vote stalls, 214 new 5-language UI translations, F9 vote-banner overlap, VPN-first host IP ranking, and an explanatory RivaTuner (`RTSSHooks.dll`) crash dialog. Fully wire-compatible with `0.8.6` through `0.8.8.4`.

### Fixed
- **Creature Socializing, Prompts, Meter Arc & Rogues (`BUG-1840`, `BUG-1841`, `BUG-1842`, `BUG-1843`)**:
  - Fixed the swapped Creature social prompt names (`Dance` = kind `2`, `Charm` = kind `3`, verified against `PatchData.package` `0xD2FCB262` and `AbilityBar_Column` `0x00D48FA0`) so guest prompt toasts match the exact hotkeys (`BUG-1840`).
  - Released and cleared the cached `SocialMeter` bar render targets (`[m+0x144]` and `[m+0x1E8]`) before redrawing arcs so guest progress bars update visibly across Rounds 2, 3, and 4 instead of freezing on Round 1's texture, and resolved queued meter open/close races (`BUG-1841`).
  - Paced host next-prompt delays to the guest puppet's active ability completion (`[pup+0xE8C] == -1`, bounded `1.2-2.6 s`), topped up guest social cooldowns on `K_PROMPT`, aligned guest social range to `16 m` with retry/feedback toast, preferred `AbilityBar_ptr` row 0 slots, added a `K_PRE_ENGAGE` soft hold, paused `o_NPCTickAI` during guest social games, and preserved `kAvatarBit` (`0x200`) across `h_NPCTickAI` puppet swaps (`BUG-1842`).
  - Eliminated host/guest simultaneous social collisions and stopped newly befriended Aggressive Rogues from immediately attacking by refusing `ApplyEvent(3)` on hostile `rel == 5`, clearing residual combat stimuli (`0x00080610`) and `mpTarget`, and holding the NPC until deferred `apply_success` finishes (`BUG-1843`).
- **Creature Packmates, Away Editor, Mating VFX & Nest Migration (`BUG-1844`, `BUG-1845`, `BUG-1846`, `BUG-1847`)**:
  - Preserved `max_health`, `scale`, `tuning`, `alpha`, `age`, and `host_id` in `AwaySnap` so host editor visits no longer shrink 250 HP Rogues to 16-18 HP or wipe nearby wilds, and synced away-play guest packmate deaths back to the host so dead packmates never resurrect (`BUG-1844`).
  - Exempted guests' own packmates from the 130 m relevance despawn with 90 m tether catch-up, skipped AI instead of falling back to the host avatar when a guest puppet is transiently absent, isolated host/guest packs across `CreatureGame_AfterEditor`, `PosseSimulator_GrowMembers`, and `CreatureGame_ReturnStateMachine`, maintained full LOD/visibility past 250 m via `CreatureView_Update`, prevented recruiting host-species clones when playing a different species, and stopped friendly wilds from auto-attaching to AFK guests (`BUG-1845`).
  - Hooked `SporeCoop::cCreatureBase_StopAttachedEffect` (`0x00C152B0`), preserved `extra` stop keys, relayed keyed `pool == 3` stops with an 8 s safety TTL, and switched mating-reply hearts (`0x4EC6CD85`) to keyed pool-3 attached VFX so mating hearts/rings no longer loop forever (`BUG-1846`).
  - Removed the forced Creature migration world-share reload black screen (`session_glue.cpp`), registered migration goals via `GoalManager_AddGoal` in `wsync.cpp`, and preserved full `+25/+50` migration DNA milestones without `1/N` pace cuts (`BUG-1847`).
- **Tribal Stage Gameplay, Autosave, Combat Anims, Raid Alerts & Outfitter (`BUG-1854`, `BUG-1855`, `BUG-1856`, `BUG-1857`, `BUG-1858`)**:
  - Deferred autosave by 45 s during Tribal raids, combat, low hut HP, low population with `< 10` food, or defeat and broadcast localized save notices to guests; switched new member assignment to lowest living count with zero-member rebalancing and temporary Shared Chieftain control when fewer members remain than players (`BUG-1854`).
  - Added a `PlayAnimTo` re-entrancy guard, flushed Tribal combat animations at 50 ms ahead of `K_HOLD_ITEM` with reliable combat starts and faster `K_NOW` fallback, and hooked/relayed cosmetic spear/torch projectiles (`cArtilleryProjectile::LaunchProjectile` `0x00CB71C0`) plus Tribal raid, food-steal, under-attack, and death alerts (`cUIEventLog::ShowEvent` `0x00DD85E0`) (`BUG-1855`).
  - Filtered Tribal mirror binding by `age`, blocked autonomous guest `cCreatureCitizen::GrowUp` (`0x00C248C0`), ratio-scaled member HP, stopped `fields::kScale` from overwriting adult citizen scale, and unwrapped `cHitSphere` (`0x02E72CAE` -> `+0x24C`) so guest spearmen can attack enemy babies (`BUG-1856`).
  - Invalidated stale cached Tribal consequence bitmask keys (`0x05FF7BAF` / `0x05FF7BB6` via `Player_RemoveProperty` `0x00C774C0`) on card sync, rebuilt the Tribal bar on card changes, and resized non-chieftain cooldown vectors cleanly in `host_consequence_ability` so guest consequence abilities fire reliably in Tribe Together (`BUG-1857`).
  - Cleaned KO'd leaders from conquered enemy tribes (fixing stuck `1/9` population), allowed `0 HP` + broken state `2` on synced Tribal tool racks instead of clamping to `1 HP`, removed leaked Creature cocoons/eggs/nests on Tribe transition, kept domesticated pet and Epic proxies alive when the host opens Tribal Outfitter, and stashed/restored the host's Epic across Outfitter saves (`BUG-1858`).
- **Rivals Saves, Together Custom Species, DNA Wallet, Difficulty & Transition Stability (`BUG-1848`, `BUG-1849`, `BUG-1850`, `BUG-1851`)**:
  - Prioritized per-world `worlds.ini` over global `choices.ini` `00000000`, restored `row.creature` in `species_line`, guarded `guest_guard_starter_species` on `own_progress::guest_synced()` without overwriting global `choices.ini`, wired `own_progress` `Feature::opened`, and reset fresh Rivals/own-progress guests from Host's Brain 4 save to Brain 0 (`BUG-1848`).
  - Exempted guest nest mates from `g_kill` in Creature Together, guarded `creations::late_tick()` against transient `"SaveGame"`/`"snapshot.spo"` names so Galaxy Menu picks survive into Tribe, and enforced Brain 0 tier limits with live `cSpeciesProfile` fallback (`BUG-1849`).
  - Promoted `all.dna_pace` and `all.shared_dna` (`own wallet <-> shared`) to live host settings, stopped dividing personal spendable wallet DNA by `1/N`, added 5 s DOT/Editor kill-credit tracking, shared Together `SpeciesGoal_Update` traits and guest Cell cards in `history.cpp`, and fixed 200% party difficulty scaling for guest puppets, NPC DOT hits, Creature Epic 1.25x cap, and guest away-local play (`BUG-1850`).
  - Moved Tribe Rivals initial tribe assignment, pet spawning, and guest perspective mutations out of `Present()` into `run_outside_frame` after intro cinematics settle, hardened `creature_rivals::native_transition_task`, fixed `vote.cpp` stage-end busy bits (`kCinematic` + cine/modal pause reasons) to eliminate the 60-300 s black-screen stall after Ready, and skipped redundant stage-end votes in finished Creature Rivals (`BUG-1851`).
- **5-Language i18n, F9 UI Overlap, VPN Adapter Ranking & RTSS Crash Dialog (`BUG-1852`, `BUG-1853`)**:
  - Added 214 new 5-language (`EN / RU / HU / ES / ZH`) translations covering Creature/Tribe/Civ/Space toasts, the top-right Pack HUD bar, lobby stages, vote banners, and save blockers; clamped `D.world` and `D.address` to `<= 680 px` so long vote banners never wrap onto the Host address row; clarified `all.party_difficulty` tooltips (`200% = 4x` overall combat swing) and removed mixed English `"GA"` (`BUG-1852`).
  - Ranked host IPv4 adapters with gaming VPNs (Radmin, Tailscale, Hamachi, ZeroTier, WireGuard) first, physical LAN second, and virtual Docker/WSL/Hyper-V/VirtualBox/VMware bridges demoted/skipped, adding a localized LAN-only VPN hint; added a once-per-process `MessageBoxW` (RU/EN) in `sporekit/diag.cpp` whenever a fatal crash faults inside RivaTuner (`RTSSHooks.dll`, GitHub `#230`) explaining how to exclude `SporeApp.exe` (`BUG-1853`).

## [0.8.8.4] - 2026-12-14

Regression-audit hardening release resolving **12 gameplay and state-management defects plus 2 test-fixture regressions (`BUG-1826` through `BUG-1839`)** across Cell, Creature, Adventure, Civilization, and Space: object-lifetime identity checks against recycled addresses, full-scale Cell puppet projection and plant bite sync, Cell Rivals DNA payout receipts and PvP tier parity, and Space deferred contract payout / rejoin cargo & badge restore ordering. Fully wire-compatible with `0.8.6` through `0.8.8.3`.

### Fixed
- **Object Identity & Recycled-Address Safety (`BUG-1826`, `BUG-1827`, `BUG-1831`)**:
  - Validated mirror and pack-proxy object identities (serial + liveness) during Civilization guest save stripping (`BUG-1826`) and Creature pack cleanup / save stripping (`BUG-1827`) so recycled addresses can no longer strip or remove an unrelated live vehicle or creature.
  - Retained puppet identity across repeated lookups and teardown in Creature and Galactic Adventures (`BUG-1831`) so puppets cannot adopt a replacement creature occupying a recycled address.
- **Cell Stage Scale, Plant Mirrors & Rivals Fairness (`BUG-1829`, `BUG-1830`, `BUG-1832`, `BUG-1834`)**:
  - Bound Cell Rivals Creature DNA payout receipts to the exact delivered amount, player slot, and key with single consumption (`BUG-1829`), and aligned Cell Rivals PvP growth-tier checks near scale thresholds and at full food (`BUG-1830`).
  - Applied other players' bites to live Cell plant mirrors on guests so plant bite levels decrement consistently (`2 -> 1 -> 0`) on both host and guest (`BUG-1832`).
  - Fixed Cell world-scale conversion on the final growth tier so remote puppets project accurately across the full scale range (`BUG-1834`, error reduced from 8-13 m to `< 0.12 m`).
- **Space Deferred Rewards, Role Binding & Rejoin Cargo/Badge Restore (`BUG-1828`, `BUG-1833`, `BUG-1835`, `BUG-1836`, `BUG-1837`, `BUG-1838`, `BUG-1839`)**:
  - Enforced player rank and personal cargo checks on deferred Space contract tool grants and moved owed reward inventory mutations out of `Present` (`BUG-1828`), bound deferred contract payouts to the session role captured at completion (`BUG-1835`), and kept pending rewards queued while slow cargo or badge restores are still retrying (`BUG-1836`).
  - Retired stale delayed cargo and badge restore retries when a player slot changes on leave/rejoin (`BUG-1833`), and preserved personal guest cargo restoration on rejoin even when Space trading (`space.trade`) is disabled (`BUG-1838`).
  - Updated Space cargo and badge rejoin regression tests to distinguish private guest items and counters from shared tutorial unlocks and shared exploration progress (`BUG-1837`, `BUG-1839`).

## [0.8.8.3] - 2026-12-13

Targeted stability, native-Windows performance, and Rivals gameplay hotfix resolving two real-world crash dumps (Tribe Rivals host `SpatialEventPool` UAF and client `LoadGame` missing-flora crash), a 15x reduction in native Windows `VirtualQuery` syscalls per frame in Creature/Tribe Rivals, Cell Rivals part-fragment starvation, Creature Rivals guest pack disappearance and nest migration, and Space diplomacy tribute-clear packet floods (`BUG-1819` through `BUG-1825`). Fully wire-compatible with `0.8.6` through `0.8.8.2`.

### Fixed
- **Tribe Rivals Host `SpatialEventPool` Crash (`BUG-1819`)**:
  - Hooked `SporeCoop::SpatialEventPool_Reserve` (`0x00BC7CF0`) under `game.spatial_event_pool_reserve` to pre-reserve 1,024 slots instead of the stock 50 slots. In large Tribe Rivals sessions (`39+` active tribe members), exceeding 50 concurrent `0xB9D14C31` events previously reallocated the backing vector while raw pointers remained inside the spatial tree `[pool+0x1C]`, crashing the host at `SporeApp.exe+0x98B7A9`.
- **Client `LoadGame` Missing-Flora Crash (`BUG-1820`)**:
  - Hooked `SporeCoop::PlantCargo_Template` (`0x00B90560`) and `SporeCoop::PlantCargo_SizeClass` (`0x00B8F9B0`) under `game.missing_plant_guard`. When a joined host planet save references a flora `ResourceKey` absent from the guest's local DBPF, non-probe callers now receive a valid base-game flora template instead of `nullptr` (preventing the deterministic `0x000000A0` read crash at `SporeApp.exe+0x78F9B0` during `GalaxyGameEntry`), while explicit mod existence probes continue observing true `nullptr` via `gamefixes::PlantProbeGuard`.
- **Native Windows Host FPS in Creature & Tribe Rivals (`BUG-1821`)**:
  - Hooked `App::cAppSystem::Update` (`0x007E9E80`) under `core.sim_readable_cache` to hold a single frame-wide `skg::ReadRegionScope` across all simulation hooks (`h_SpecRelGet`, `h_BTTick`, `h_NPCTickAI`) and render callbacks, cutting live host Creature Rivals `VirtualQuery` syscalls/frame by **15x** (`396.6 -> 26.5` calls/frame, **93.3% eliminated**).
  - Made `creature_rivals::herd_owner()` skip `herd_nest_pos()` completely for wild herds once assigned and preserved nests are cached for the frame, and stopped `pack_spares_partners` (`BUG-0512`) from clearing `mpTarget` 60 times/sec on guest packmates and family members targeting their own owner.
- **Cell Rivals Guest Part Fragments (`BUG-1822`)**:
  - Wrapped Host's `SpawnLoot` (`0x00E771D0`) and a new `Simulator::Cell::SoftBodyLod` (`0x00E78C00`) hook under `cell.rivals_peer_parts` with a temporary unlock-mask scope covering parts Host has already unlocked that at least one connected Guest still lacks, and prevented Host from vacuuming Guest-needed type-6 fragments in `ExecuteInteraction` (`0x12`).
- **Creature Rivals Guest Pack Survival During Host Editor Visits (`BUG-1823`)**:
  - Scheduled `away_locals()` via `run_outside_frame` (strict FIFO queue) after deferred `destroy_proxy()` posse removals under `npc.away_pack_order` (with generation cancellation on fast host return and `creations::local_species` fallback), and deferred `clear_away_pack_locals()` ahead of returning `guest_pack_sync()` so allied pack creatures no longer vanish when the host enters the Creature Editor.
- **Creature Rivals Guest Nest Migration (`BUG-1824`)**:
  - Added deterministic `creature_rivals_logic::select_migration_nest()` and `prepare_guest_migration_target()` under `rivals.creature_guest_migrate` inside `h_NestHerdFor`: when brain evolution sets `0x514A219` on a Guest playing a distinct species, SporeCoop now prepares an unoccupied, reachable same-landmass destination nest (preserving its original wild metadata for saves and cancellations) so migration activates, awards +50 DNA on arrival, and syncs back to the Host.
- **Space Diplomacy Tribute-Clear Packet Flood (`BUG-1825`)**:
  - Checked the empire tribute timer running byte `[emp + 0x140]` before `o_ClearTribute(emp)` plus active-tribute tracking under `space.tribute_clear_gate`, suppressing 60,000+ idle per-frame `K_TRIBUTE CLEARED` packets and ~8 MB of log spam while still relaying genuine payments and active tribute clears.

## [0.8.8.2] - 2026-12-11

Comprehensive **Gameplay & Game-Design Balance Overhaul** resolving **69 independently verified gameplay, exploit, economy, and fairness flaws (`GD-01` through `GD-69`, tracked in `BUG-1807` through `BUG-1818`)** across every stage, Rivals mode, Galactic Adventures Play & Shared Editor, voting, presets, and UI/localization. Fully wire-compatible with `0.8.6` through `0.8.8.1`.

### Fixed
- **Cell Stage Gameplay & Rivals Balance (`BUG-1807`)**:
  - Added a 45 s Cell knockout timeout respawn cooldown, 3 HP post-respawn health, and an 80 m partner rescue range cap (`GD-04`).
  - Added a symmetric 1-tier growth-scale guard for Cell Rivals PvP with HUD hint feedback (`GD-05`), diminishing PvP meat drops (`3 -> 1 -> 0` chunks per 60 s window) plus shared-pool pickup deduplication (`GD-24`), a 5 s out-of-combat gate and 8 m radius for proximity regeneration (`GD-25`), and DNA preservation on losing-Host food parity updates (`GD-53`).
- **Creature Combat, Economy & Rivals Fairness (`BUG-1808`, `BUG-1809`)**:
  - Enforced War-only PvP and hostility in Creature Rivals (`GD-02`); excluded downed creatures from NPC aggro, paused the 90 s revive cooldown while downed, cross-triggered `pack_rescue`, persisted revive cooldown across disconnects, and deferred death fees while Host is in an editor (`GD-07`).
  - Applied `party_difficulty` scaling to packmates, guarded `teamplay` to Creature stage, added a 5 s out-of-combat gate to `pack_heal` (`GD-25`), added a 60 m rescue partner cap, 25 DNA shared-pool death fee cap, and prevented DNA debt from stalling `own_progress` bars (`GD-26`); added Summon Flock overlap feedback (`GD-52`).
  - Made wild species Ally/Extinct Influence and Chronicle grants one-time per species and reset `impressed=0` on attack (`GD-08`); added `AwayDnaCap` (75 DNA/min, 300 max, `GD-09`), Own Progress migration & Goal Card sharing (`GD-27`), 30 m War nest-camping protection & symmetric Host anti-extinction (`GD-29`), readable Creature Draft part labels, symmetric Host nest eviction blocks, and brain-level late-join DNA floors (`GD-53`, `GD-54`, `GD-55`).
- **Tribe Together & Rivals Balance (`BUG-1810`, `BUG-1811`)**:
  - Added `HealerFoodLimiter` (`>=25%` missing HP, no friendly-fire, 35 s per-patient cooldown, `+20 food/min` cap, `GD-11`), persistent player-keyed consequence ability cooldowns with scaled shared Together cooldowns and no Host chief hijack (`GD-13`), active `+35%` duet bonus strictly on real note progress instead of passive auto-fill (`GD-30`), owner-keyed Chief rescue (30% HP floor, 1.5 s i-frames, combat gift guard, `GD-31`), Co-op Epic participation gates (`>=20%/10%` damage), `1.25x` party damage cap, and 300 s post-load delay (`GD-34`), plus Together population quotas and tool shack ownership (`GD-56`).
  - Made Tribe Rivals wipe protection PvP-only with diminishing duration (`300 -> 120 -> 60 -> 0` s) broken on NPC conquest (`GD-10`), added min-NPC win floor, fair tie-breaking, and `+15` Tribe NPC Chronicle points (`GD-12`, `GD-43`), `NpcInfluenceLimiter` (30/60 s, 0 on allied NPCs, `GD-32`), 20 s food raid cooldown requiring `>=2` attackers or a kill (`GD-33`), and 50% damage reduction + ally alert for `Protect` (`GD-57`).
- **Civilization Together & Rivals Fairness (`BUG-1812`, `BUG-1813`)**:
  - Weighted `civ.own_money` city income by factories + spice derricks, shared windfalls equally, funded mid-stage newcomers proportionally across all wallet holders, and added `Send $500` (`K_TRANSFER`) Sporebucks transfers in F9 and `coop.wallet send` (`GD-39`).
  - Enforced fail-closed superweapon votes (`GD-15`), deterministic fair `trade_tick`, 120 s role change cooldown, and Military `+25%` PvE vehicle damage (`GD-58`), vehicle slot floors & gifted capital persistence (`GD-59`), and a 60 s combat-only City Alarm cooldown with `+25%` owner defense boost (`GD-60`).
  - Included unspawned `cCivExpansion` sites in Civ Rivals win evaluation (`GD-14`), made Tier-3 global superweapons usable while protecting capitals & non-War cities inside hooks and narrowed the 120 m guard to hostile targeted superweapons (`GD-36`), locked starting Civ specialty picks to one-time with symmetric Host access (`GD-37`), added Influence cooldowns/high-water marks (`GD-38`), and enforced a 2-building minimum capital guard in PvP (`GD-61`).
- **Space Together & Space Rivals Overhaul (`BUG-1814`, `BUG-1815`)**:
  - Consumed sold spice on `K_SELL` export sales (eliminating infinite money loops) with global per-planet colony demand (`GD-19`), Rank-gated Survey contracts without free `"Jump there"` teleports and locked `accept()` after `S_ACTIVE` (`GD-45`), balanced AOE Repair (`7%/s`), disabled-ship rescue cooldown/damping, and posse caps (`3/2/2`, `GD-46`), restricted Together War/break/Galactic Code actions to Host (`GD-47`), and restricted Staff of Life / high-tier superweapon gifting (`GD-62`).
  - Enabled `space.allies` and `space.finale` in Space Rivals (`GD-01`), hid and blocked legacy Space `[Switch to allies]`/`[Switch to rivals]` toggles mid-session and under unified Rivals (`GD-16`), blocked Together bonuses and Drive-1 Core `fly_to` sniping in Space Rivals (`GD-20`), gated hostile Space world packets by War & homeworld protection without breaking PvE Grox/pirates (`GD-21`), added War colony capture loss (`OP_COLONY_CAPTURED = 7`) and queued off-planet city destruction (`GD-22`), added Guest Influence debt tracking, 60 s trade/gift cooldown, `$50k` base price, met-only `TurnAgainst` (`GD-23`), Space Chronicle scoring (`GD-43`), and persisted `colony_pack_granted` with Red spice and Core-distance emigration parity (`GD-48`).
- **Galactic Adventures Play & Shared Editor (`BUG-1816`)**:
  - Added 4 shared lives, immobile downed state, 45 s revive cooldown, 50% revive HP, and symmetric Run Leader rescue (`GD-18`); unified `party_difficulty` scaling across Host/Guest Leaders and Followers (`GD-44`); added per-captain MedKit/EnergyKit pickups, 35 m Ally Heal cap, Leader-only speed/pause, Quick Join own captain key, and act-jump gathering (`GD-63`).
  - Added conflict-safe `BLOB_RESOURCE`/`BLOB_TERRAFORM` with drag-defer queues (`GD-49`), stale native Undo guard, lossless `OP_DELETE_ACT` Undo, Leader-only act deletion/captain changes/Test Play, Guest local-backup Save notice, and 16-lease cap with soft selection leases (`GD-50`, `GD-64`).
- **Rivals Meta, Presets, History, Voting, Continue Handoff & 5-Language UI (`BUG-1817`, `BUG-1818`)**:
  - Stopped `All rivals` preset from overwriting global `Session` settings or enabling FF (`GD-01`, `GD-02`, `GD-65`), added Civ Rivals planner pause budget (`60 s / 30 s`) with `State::shift_timers(dt)` (`GD-03`), live F9 creation swap lock + 20 s spawn grace (`GD-06`), downed editor block & positive Guest editor refunds (`GD-07`, `GD-28`, `GD-51`).
  - Persisted Rivals break notices, Influence, protections, ranks, and payouts across disconnects and `Continue` host handoffs (`sporecoop_rivals.txt` / `sporecoop_own_progress.txt`, `GD-17`, `GD-67`); added 60 s post-peace truce, 30 s decline cooldown, Cancel break / War now, 50 Influence carryover cap, 60 s NPC action cooldown, hostile-only `SmoothOver`, Draft payout caps (`150 Food / $4k / $40k`) + finisher pick fairness, `kPtsGalaxyCore = 150`, and fair `Chronicle::leader()` tie-breaks (`GD-35`, `GD-41`, `GD-42`, `GD-43`).
  - Locked mid-game starting path / Space philosophy picks to one-time per campaign with single `SpaceGame_SetArchetype` application, local lock feedback, and clean rejoin state sync (`GD-40`).
  - Added Vote `"Not yet"`/`"Veto"` button, next-stage mode toggle ready-reset (`+15 s`), and 120 s load/editor kick grace (`GD-66`); clarified Tribe/Civ away-play notices (`GD-68`), added `(off in Rivals)` Settings badges, clearer `all.dna_pace` / `all.party_difficulty` labels, Draft payout labels, amber Revive/Repair cooldown HUD indicators, and expanded `i18n::kStrings` to **1,145 keys across all 5 languages (0 missing)** (`GD-69`).

## [0.8.8.1] - 2026-12-11

Follow-up stabilization hotfix resolving every real issue uncovered during the 6 h 47 min overnight 10-session all-stage playtest marathon on `v0.8.8` (`BUG-1802` through `BUG-1806`). Fully wire-compatible with `0.8.6` through `0.8.8`.

### Fixed
- **Civ Guest Freeze During Host Building/Vehicle Editor (`BUG-1802`)**:
  - Tracked host `mode` in `busy_model::Announcer` and tagged in-stage City/Colony Planner with `kWhyPlanner` (`mods/coop/busy_model.h`, `mods/coop/host_busy.cpp`), plus cross-checked Host's live `PlayerState` mode and `!g_host_away` on guests. Entering the Building or Vehicle Editor directly from City Planner now immediately emits a fresh `MSG_HOST_BUSY` and unfreezes guests instead of holding them paused (`0x4BF38A7`) for the entire editor visit.
- **Civ Permanent Black Screen on `Editor -> Civ` Return (`BUG-1803`)**:
  - Generalized `unpause_tick()` in `mods/coop/civ_arrival.cpp` to watch all `Civ -> Editor -> Civ` transitions on both Host and Guest: if `CivGame_EditorReturn` reaches state 10 without reopening City Planner, a modal, or a cinematic while `0x4BF38A7` leaked above its pre-editor baseline, SporeCoop resumes the leaked modal pause once instead of leaving a permanent black screen with no HUD.
- **Tribe/Civ Rivals `sync-check` & Held Civ Commands (`BUG-1804`)**:
  - Excluded fog-of-war hidden non-allied rival RTS cursors from `p.players_out` in `mods/coop/coop.cpp`, eliminating persistent `p0`/`pN` `sync-check` mismatches in Tribe Rivals and Civ Rivals while keeping allied cursor checks intact.
  - Extended `net::HeldCommands::kMaxAge` from 120 s to 600 s so guest Civ commands survive long Building/Vehicle Editor visits, added expiry logging and a throttled 5-language `MSG_NOTICE` if a queued command ever expires, and showed immediate guest toast feedback (`say_host_away`) while Host has City Planner open (`mods/coop/net/held_cmds.h`, `mods/coop/civ.cpp`, `mods/coop/i18n.h`).
- **Core UI, Creations Startup, Cell `sync-check` & Log Clarity (`BUG-1805`)**:
  - Read live `A.world_line()` in `coop_ui::debug_state()` while F9 is closed so stale vote banner text is never reported; deferred `creations_library` `import_one_task` until `game::mode_id() != 0` to eliminate frame-1 `ImportPNG failed` startup warnings; aligned `cellsync::sync_entries()` with `cellsync_host` `kRes`/finite guards and tightened `g_eaten` tombstone TTL to 2.5 s; filtered live recycled unherded `(0,0,0)` NPCs in `npc.cpp`, downgraded far/fruit `carry_rx` misses to `SK_INFO` in `player_rules.cpp`, and clarified Tribe NPC spawn distance logs (`(%.1f m from host)`).
- **Paired-Log Auditor Tooling (`BUG-1806`)**:
  - Fixed `tools/log_audit.py` to parse Space galaxy-view traces (`world=-`), skip early boot/planet-load warmup samples when evaluating steady-state memory deltas, and exclude successful Tribe NPC spawn logs (`: made it`) from `skipped_models`.

## [0.8.8] - 2026-12-11

Massive stabilization, visual polish, privacy, and design-alignment release resolving **33 audited issue clusters (`BUG-1769` through `BUG-1801`, 151 independently verified bugs)** across every game stage, graphics/VFX/D3D9 overlay, Rivals Fog-of-War & diplomacy, 5-language localization, core ABI/gamefixes, netcode, SporeKit, loader, updater, and installer. Fully wire-compatible with `0.8.6` through `0.8.7.4`.

### Fixed
- **Critical Crashes & Live Regressions (`BUG-1769`, `BUG-1770`, `BUG-1775`, `BUG-1780`, `BUG-1785`, `BUG-1791`, `BUG-1794`, `BUG-1800`)**:
  - **Space Guest Combat Regression (`BUG-1769`)**: Fixed `is_cosmetic_player_fx_hit` dropping Host's authoritative `MSG_SPACE_HIT` replay (causing Guest weapon shots to deal 0 damage), guarded deferred `WC_DAMAGE` puppets with `space_puppet_ok`, fixed asymmetric War PvP escort/turret hit relay, Guest-leader mirror release, and scaling.
  - **Creature NPC Hit Regression (`BUG-1770`)**: Widened Creature `MSG_NPC_HIT` plausible hit range and wire clamp so ranged/pack Guest hits, joint-hunt bonuses, DNA kill payouts, and rescues always register; fixed `pack_spares_partners` `cCombatant` offset mismatch, 3-4p Host-in-Editor PvP relay, allied pack defense, and Guest pack sneak/sprint stance cleanup.
  - **Tribe Crashes (`BUG-1775`)**: Fixed `host_has_live_citizen_near_hut` reading `+0x268` float instead of `+0x368` `mpHut` (instant Host crash on Guest `RaidFood`), prevented Together consequence abilities from pointing `tribe+0x11C` at tool-holding/incompatible non-leaders, and replaced raw `orig_slot` pointers with value `creations::Key` refs.
  - **Civilization Criticals (`BUG-1780`)**: Fixed empty `g_pending_npc_offers` so all 4 Civ Rivals NPC comm offers and surrenders work for Guests, eliminated double-sent free `$0` Guest City-Buy captures, and blocked `(0,0,0)` targeted superweapons that crashed `cPlanetModel::GetNearestCity+0x1B7`.
  - **Space Off-Planet Planet Buster & Stability (`BUG-1785`)**: Fixed off-planet Planet Buster setting `cPlanetRecord +0x2C |= 0x4` (`IsMoon`) instead of real `SetDestroyed` + `SetTechLevel(0)` + star flag + join replay; deferred Present-thread mutations in Space trade/contracts/rivalry, fixed AoE repair altitude & Rally Call expiry, fixed Eradicator off-Space queue, and persisted partner UFO flags safely.
  - **VFX, Core ABI & SporeKit (`BUG-1791`, `BUG-1794`, `BUG-1800`)**: Fixed `effects.cpp` `kWorldChange` UAF and orphaned looping VFX, VEH `guard()` x86 `DF=1` ABI violation (`EFlags &= ~0x400u` + `cld`), atomic multi-hook rollback in `gamefixes.cpp` (preventing `CALL 0x0`), `.text`-bounded `executable()` with `PAGE_GUARD` rejection, `game.cpp` / `diag_stats.cpp` / `worldobj.cpp` null guards, unified `core.readable_cache` handling, `p.describe` bounds, SporeKit `teardown_module()` unload order, XOM stack scan, hook gate grace, INI password/address redaction, and `world_to_screen_drawn` thread lock.
- **Cell & Creature Stages (`BUG-1771`, `BUG-1772`, `BUG-1773`, `BUG-1774`)**:
  - Fixed Cell Draft DNA payout wipe in mixed-mode saves, Cell rejoin 100% spent-DNA duplication and diet overwrite, `ACT_GONE` swallow validation against Guest's actual Cell level (`remote_level_for`), KO symbiosis & FF respawn anchor exclusions, and false `sync-check` pool mismatches during intentional Cell Rivals `wscale` divergence.
  - Fixed Creature Social `K_ACT` 3-4p mutex & prompt bypass, Together migration 4x DNA multiplication, Creature Rivals `kSkAssign` nest revert, Host-away parts loss, Guest egg species-relation events, FF-killer `pack_rescue` / downed helper exclusions, Host spit/pack stun & `K_STUN_NPC` peace bypass, airborne stun bypass, Rivals Roar/Siren on neutral/allied packs, Cocoon VFX `Transform.flags`, and `parts::dump` guards.
- **Tribe & Civilization Stages (`BUG-1776`, `BUG-1777`, `BUG-1778`, `BUG-1779`, `BUG-1781`, `BUG-1782`, `BUG-1783`, `BUG-1784`)**:
  - Fixed Tribe Rivals trap/bomb/pet PvP filtering, double-counted conquered NPCs, negative NPC relation sync, War/Tame hover cursors, hostile animal domestication, stock tool buy/sell costs & names, `FindExisting` foreign shack hijack, Beastmaster overwriting Guest pet political IDs, 3-4p concurrent social sessions, Rivals social UI bleed, away planner sells, final Drop throttle, bar rebuild scan, consequence cards/KO checks, trap proxy save leaks, `own_species` bake/tool attach order, and concurrent fire-pit party music.
  - Fixed Civ capture/unlock timing before `ChangeOwner`, free `+40` Influence allied-trade loop, Together Guest comm screen money burn, Rivals FF move hijack, Host-away Influence freebies, building rotations & free 100% repair, Draft design lookup, ornament/turret placement sync, city renames, Space colony building type relay, captured building design updates, Present-thread away drains, raw city pointer wallets, `guest_build` guards, Rivals design save restore, leaked Guest AoE beams, Civ -> Space ship editor handoff while editing, turret FF/Governor/Party scaling, and Rivals `K_ASK` spam.
- **Space Stage, Galactic Adventures & Shared Editor (`BUG-1786`, `BUG-1787`, `BUG-1788`, `BUG-1789`, `BUG-1790`)**:
  - Closed Space Rivals Fog-of-War leaks on Galaxy Map & F9 Space page, gated War rival tool gifts / spice trades / raid defense / diplomacy / finale Chronicle credit / legacy captain save-strip, fixed 3-4p off-planet colony placement, `K_KEPT_COLONY` hash poisoning, Armada leader handover race, FIFO backpressure starvation, `g_store.session_end`, custom planet/star rename replay, Rivals emigration store persistence, `StarType 4..16` filter, and rejoin grant/badge holds.
  - Fixed GA Play death-echo cascade, mid-act leader handoff goal softlock, cross-adventure pause freeze & underflow, Host Quick Play invite banner, posse dismiss cleanup, Shared Adventure Editor Test Play >15 KB blob chunking & follower entry, Guest Leader Save split-brain, multi-act reconcile, `op_log` rev holes, terraform snapshot reset, and post-snap transform / native undo.
- **Visuals, Creations, World, Design, UI, 5-Language i18n, Netcode & Infra (`BUG-1792`, `BUG-1793`, `BUG-1795`, `BUG-1796`, `BUG-1797`, `BUG-1798`, `BUG-1799`, `BUG-1801`)**:
  - Fixed D3D9 lost-device overlay latch (`g_tri_failed`) and state/0x0 backbuffer leaks, borderless 3D RTS cursor picking, GA partner arrows/blips/HP, Rivals sneak/cloak nametag hiding, Space `PF_DEAD` & fallback puppet retry, solar-system `+Z` nametags, Cell spawn flash & `on_remote_anim` guards, permanent `g_model_use` refusal cache poisoning, Save & Replace UFO/creature baking, GA captain bake retry & in-place Space edits, GA Sporepedia tab retries, and background off-Present library scanning.
  - Fixed world load deferral during open Shared Adventure Editor, `adventure_content_key` Edit -> Test Play cache, guest `slot_tick` false own-mark, `wsync` cross-world leaks, `history` & `species_line` store isolation, and Cell Rivals invisible respawn (`opacity = 1.f`).
  - Locked mid-stage F9 UI Rivals presets/past stages without wiping cross-stage diplomacy, made lobby setting overrides per-key so previewing Rivals never corrupts Together saves, kept `adventure.shared = 1` in Rivals, disabled masked `off_in_rivals` controls in UI, fixed Custom Rivals `Settings (N)` badge, blocked lone Cell Guest stage advance, fixed localized Civ superweapon editor-skip, preserved #1 race rank on disconnect, closed Rivals Influence & Civ `$wealth` privacy leaks, fixed 800x600 compact dialog overlap & dropdown/tooltip clamping, localized `notify_text::kind_of` across all 5 languages, and added **382 missing 5-language (EN/RU/HU/ES/ZH) `i18n.h` keys (1,126/1,126, 0 missing across the codebase)**.
  - Hardened Client pre-`MSG_WELCOME` packet rejection in `net/session.cpp`, `NaN`/`Inf` rejection in `ClockSync` & `sync-check` `Digest`, and Loader/Updater/Installer drive-root lock, rollback, and SHA-256 caching.

## [0.8.7.4] - 2026-12-10

Urgent Space Stage hotfix resolving an instant crash when deploying creatures, plants, or spice from the ship's cargo hold in Space Together (`BUG-1768`, GitHub #228) and persisting the guest's chosen spaceship across crash/restart rejoins. Fully wire-compatible with `0.8.6` through `0.8.7.3`.

### Fixed
- **Space Together Drop Cargo Crash (`BUG-1768`, GitHub #228)**:
  - Fixed instant `0xC0000005` crash in `spacerivals::count_spice_items` <- `spacerivals::h_OnUseTool` (`mods/coop/space_rivals.cpp`) whenever using the Drop Cargo tool (`kToolDropCargo`) in Space Together: `a_SpaceGame` resolves `Simulator::cSimulatorSpaceGame::Get` (a function pointer), so calling `cdecl_call<void*>(a_SpaceGame)` replaces the invalid `*(void**)a_SpaceGame` dereference; also added a vtable readability check in `count_spice_items`.
- **Space Together Guest Spaceship Persistence on Rejoin (`BUG-1768`, GitHub #228)**:
  - Persisted the guest's chosen Space Together spaceship per world in `worlds.ini [guest_ufo]` (`mods/coop/civ_arrival.cpp`, `mods/coop/ship_editor_logic.h`) when designed in the Civ -> Space ship editor or changed in a Space editor, automatically restoring it on crash/restart rejoin instead of reverting to the host's spaceship.

## [0.8.7.3] - 2026-12-10

Massive stabilization and security hardening release resolving **63 independently verified audit tickets (`BUG-1705` through `BUG-1767`, 257 unique bugs)** across every game stage, SporeKit, loader, netcode, world/creation transfers, game-crash guards, UI/i18n, FX, diagnostics, updater, and installer. Fully wire-compatible with `0.8.6`, `0.8.7`, `0.8.7.1`, and `0.8.7.2`.

### Fixed
- **Cell Stage (`BUG-1705`, `BUG-1706`, `BUG-1707`)**:
  - Guarded `MSG_CELL_MATE` kind 3 (`a_EpicWeakPart`, `a_SpikeBud`, `a_SpecialGrab`) against remote NULL-deref crashes via `Cell_GetSpecialRes` (`0x00E4CC90`), part-index/resource validation, and finite hit-position clamping.
  - Closed `MSG_CELL_EAT`/`MSG_CELL_FOOD` food duplication and negative-amount drain exploits, enforced Host-authoritative `kPvpCooldown` and Rivals PvP routing, hardened `MSG_CELL_KO` validation, and replaced raw puppet reads in `draw_overlay` with safe resolution.
  - Fixed Cell Rivals privacy/zap-scale/diet-shift/rejoin/editor-relay edge cases, bounded `g_meals` unacked tracking, and hardened `refused_tiles` against slot ABA reuse.
- **Creature Stage (`BUG-1708`, `BUG-1709`, `BUG-1710`, `BUG-1711`, `BUG-1712`)**:
  - Fixed revive lockouts when dying or leaving in Editor, slot lockout on disconnect, and false wipe triggers (`creature_hp.cpp`, `revive.cpp`, `coop.cpp`).
  - Hardened pack `can_defend` / posse cleanup, Together friendly-fire filtering, Rivals peace aggro isolation, creature species/editor sync, and Creature Rivals diplomacy/social/migration/nest edge cases.
- **Tribe Stage (`BUG-1713` through `BUG-1719`)**:
  - Fixed `tribe_host.cpp` and `tribe_rivals.cpp` wire validation, bounds/NaN checks, Host-authoritative cooldowns, tool/hut/pen/egg/food/gift sync, domesticated pet PvP gating, and `IsPlayerOwned` spoof safety.
  - Hardened `tribe_mirrors.cpp`, `tribe_anims.cpp`, `tribe_species.cpp`, `tribe_graduation.cpp`, and `tribe.cpp` against dangling pointers, world-epoch races, and 3-4 player leave/rejoin edge cases.
- **Civilization Stage (`BUG-1720` through `BUG-1727`)**:
  - Fixed Civ Rivals and Together wire validation, city/vehicle/building/turret/superweapon/trade/diplomacy/religion sync, `civ_wallet.cpp` overflow/negative-amount checks, and `civ_editors.cpp` / `civ_own_designs.cpp` / `civ_arrival.cpp` / `civ_influence.cpp` races.
  - Hardened `civ_host.cpp`, `civ_guest.cpp`, `civ_shots.cpp`, `civ_tables.cpp`, and `civ_species.cpp` against stale raw pointers, ABA keys, and cross-mode leaks.
- **Space Stage & Squadron (`BUG-1728` through `BUG-1737`)**:
  - Fixed Space Rivals emigration crash (`space_rivals.cpp`: assign `new_star+0x54 = mp` before `FillPlanetDataForTechLevel(5)` so `cEmpire_RequireHomePlanet` never receives `nullptr`, then call `AddStarOwnership` with a tech-5 planet and set `kStarFlagColonized`).
  - Hardened `spacecoop.cpp`, `space_ext.cpp`, `space_planets.cpp`, `space_eco.cpp`, `space_diplomacy.cpp`, `space_trade.cpp`, `space_allies.cpp`, `space_badges.cpp`, `space_contracts.cpp`, `space_finale.cpp`, `space_map.cpp`, `space_rivalry.cpp`, and `squadron.cpp` against null empire/star/planet derefs, ABI mismatches, unbounded queues, wire spoofing, and epoch-crossing stale pointers.
- **Galactic Adventures Play & Shared Editor (`BUG-1738` through `BUG-1741`)**:
  - Added `SporeCoop::ScenarioLoader_State` (`0x015ACC34`) bake-ready guard in `adv_editor.cpp` so incoming `BLOB_RESOURCE`/`BLOB_TERRAFORM`/op jobs wait until Spore's async `ScenarioLoader` (`0x015ACC30`) finishes initial baking (`state == 4`), preventing `0xC0000005` at `0x00EF01DC` (`CreateObjectInstance+0x249C`) and stuck-paused editor sessions; gated snapshot `BLOB_TERRAFORM` sends on dirty terraform state.
  - Added paced `PacedBlobQueue` chunk draining, `UndoRouter::on_native_commit` for Terraform history, bounded `pending_ops`, safe Save/Save-As election group migration, `callguard` SEH protection, and Play-mode leader/delta/ability/prop/captain sync hardening (`adventure.cpp`, `creations_captain.cpp`, `own_captain.cpp`).
- **Netcode, World, Creations, Save-Strip & Transitions (`BUG-1742` through `BUG-1751`)**:
  - Hardened `net/connection.cpp`, `net/session.cpp`, `net/udp.cpp`, `net/dbpf.cpp`, `net/discovery.cpp`, and `net/partprops.cpp` against malformed packets, integer overflows, unbounded reassembly/pending queues, and peer disconnect races.
  - Hardened `world.cpp`, `wsync.cpp`, `wstate.cpp`, `rejoin.cpp`, `creations.cpp`, `creations_library.cpp`, `designs.cpp`, `species_line.cpp`, `savestrip.cpp`, `slotfs.cpp`, `autosave.cpp`, `modes.cpp`, `history.cpp`, `vote.cpp`, `host_busy.cpp`, `rivals.cpp`, `teamplay.cpp`, `own_progress.cpp`, and `puppets.cpp`.
- **Native Engine Crash Guards & Game Bridge (`BUG-1752`, `BUG-1753`, `BUG-1754`)**:
  - Added `SpaceGameUI_HandleUIMessage` (`0x01072D70`) and `SpaceGameUI_ToggleComm` (`0x01067B70`) null-empire / active-planet guards in `mods/coop/gamefixes.cpp` (verified live via `coop.speciesguard probe1752`).
  - Hardened `game.cpp`, `worldobj.cpp`, `find.cpp`, `fields.cpp`, `npc.cpp`, `social.cpp`, `drama.cpp`, and `dna.cpp` against null/unreadable dereferences and stale object handles.
- **SporeKit Runtime & Loader (`BUG-1755` through `BUG-1758`)**:
  - Hardened `sdk/sporekit` hooks, D3D9 Present/Reset lifecycle, SEH crash/fault handling, command queue/IPC, symbol loading, and `loader/` DLL injection/startup error handling.
- **UI, i18n, FX, Diagnostics, Updater & Installer (`BUG-1759` through `BUG-1767`)**:
  - Fixed UI/HUD/overlay layout, UTF-8 truncation, streamer IP privacy masking, tooltips, and 5-language localization (`coop_ui.cpp`, `sui.cpp`, `notify.cpp`, `hud_portrait.cpp`).
  - Hardened `effects.cpp`, `mirror_fx.cpp`, `audio.cpp`, `sreport.cpp`, `diag_stats.cpp`, `diag_sync.cpp`, `parts.cpp`, `trace.cpp`, `syncdbg.cpp`, and `debug.cpp` against UAFs, lifecycle leaks, and malformed debug/report wire inputs.
  - Hardened `updater/` (file locking, atomic swap & rollback, SemVer/JSON/Atom parsing, HTTPS/URL validation), `autoupdate.cpp` (worker thread lifetime & shutdown safety, root path validation), and `installer/` (registry/version picker, pack & PE validation, uninstall/elevation batch safety, GUI threading).

## [0.8.7.2] - 2026-12-10

Hotfix addressing two Space Stage issues reported on `0.8.7.1` (`BUG-1703`, `BUG-1704`) plus a replaced-species bundle regression caught during live `SPORE-lab` verification. Fully wire-compatible with `0.8.6`, `0.8.7`, and `0.8.7.1`.

### Fixed
- **Space Orphaned Tech-5 Planet Landing Crash (`BUG-1703`)**:
  - Fixed `0xC0000005` crash in `Simulator::cSpeciesProfile::GetSpeciesName+0x1F` (`0x004DA3AF`, reading `[this + 0x520]`) and follow-on crash in `Civ_SetSpeciesKey` (`0x00BEBF20`, reading `[0x00000504]`) when landing on an orphaned tech-5 planet whose star record has no empire/species (`cPlanet::GetSpeciesProfile` returning `nullptr` in `cSimPlanetHighLOD_Load` / `PlanetCiv_FromRecord`).
  - Added 3-layer defense-in-depth in `mods/coop/gamefixes.cpp` (switch `space.null_species_land`, default on) with player-species fallback at the verified planet-load call sites plus universal null/unreadable guards on `GetSpeciesName` and `Civ_SetSpeciesKey`, null-`star` guard in `spacecoop.cpp` (`cStarRecord_GetSpeciesProfile`), and immediate mirror star species-key copy in `space_allies.cpp` (`add_star`).
- **Space Reconnect Reliable Queue Flood & Session-Report Timeout (`BUG-1704`)**:
  - Replaced the synchronous 120+ creature bundle burst (~11 MB, >10,000 reliable packets in 60 ms) in `creations::world_species_out` with a deduplicated, backpressure-paced per-peer queue (switch `creations.pace_world_species`, default on) matching `world::tick`'s congestion window (`600` on LAN `< 40 ms` RTT, `160` on WAN, capped at 8 bundles per tick).
  - Coordinated `world::tick()` to send `MSG_WORLD_OFFER` right away while yielding world file chunks and `MSG_WORLD_DONE` until the paced species queue drains, preventing WAN router buffer overflow (31.6% loss / ~1 s RTT), world transfer stalls, `net.queue_cap` danger, and session-report timeouts on Space reconnects.
  - Fixed `collect_species_bundle` in `mods/coop/creations.cpp` so replaced player creations whose package was unregistered still merge kept `g_old_recs` whenever a stray cached `creaturedata` record lacks its `crt`/`bem` model (`old_species`).

## [0.8.7.1] - 2026-12-09

Post-0.8.7 hotfix resolving 30 findings across 8 tickets (`BUG-1695` through `BUG-1702`) uncovered by a full Ghidra ABI audit of all new v0.8.7 native hooks/calls, static cluster audits (32-bit memory leaks, wire security & fuzzing, `Present`/SEH thread safety, 3-4 player & transition races), and live multi-instance `SPORE-lab` / `ga_lab` testing. Fully wire-compatible with `0.8.6` and `0.8.7`.

- **Space & Squadron ABI, Stability & Wire Safety (`BUG-1695`, `BUG-1699`, `BUG-1700`, `BUG-1702`)**:
  - Fixed critical instant Access Violation in `Simulator::SpawnUFO` (`0x0102ACC0`) on partner escort / Mini-U sync (3-argument `(6, &epol, key)` signature + `set_object_position` / `Teleport`), and fixed `clear_fx_tools` calling `AddRef` instead of `Release` (`vcall(ptr, 2)`).
  - Replaced dead noun IDs in `h_AbductHit` / `TFX_MIND_ERASE` with real `cCity` (`0x018C43E8`) and `cGameDataUFO` (`0x018EBADC`), eliminated `cCity + 0x2BC` `eastl::vector` corruption in `TFX_MIND_ERASE`, fixed the `kMsgSupersizer` (`0x06565534`) listener contract, removed the dead `kMsgBeamDown` SpaceToolListener send, tightened `h_FireTool` weapon filtering, fixed `WC_COLONY_OP` Demolish Colony city lookup, added `active_planet()` null guards in `space_eco.cpp`, and switched `space_diplomacy.cpp` to bounds-checked `spacecoop::star_record()`.
  - Deferred heavy world/terrain/cutscene/combat/badge/eco ops out of `Present` via `run_outside_frame` with `world_epoch`-tagged bounded `EpochQueue`/`EpochSet` containers, cleared `g_pending_place_objs` and `g_pending_monoliths` on world/session changes, whitelisted `(noun, off)` in `WC_DAMAGE` and valid nouns in `WC_DESTROY_CITY`/`WC_COLONY_OP`/`TFX_ABDUCT`, and validated `std::isfinite` on all 56-byte wire Transforms and 3D positions.
- **Galactic Adventures Play & Shared Editor (`BUG-1696`, `BUG-1697`)**:
  - Fixed 3 critical GA native ABI crashes: cast `AB_KNOCKBACK` target to `cLocomotiveObject*` (`0x0116DD1B`) with `bool false` in `cCreatureBase_ApplyImpulse`, fixed `ScenarioPowerup_ReactToPowerup` (`0x00F23BF0`) to its real 3-argument `(obj1, obj2, contact*)` signature, and converted `creature_held_item()` `cSpatialObject*` to `cGameData*` before `set_object_position` in `PROP_ITEM_DROP`.
  - Replaced creature-only `game::position()` with `game::object_position()` across all 6 non-creature GA prop/gate/item hooks, fixed `cPosseSimulator_AddMember` `bool` return width, switched `kGaPauseToken` to Spore's registered `"gameplay"` token (`0x04BF38A7`), and preserved `tf->mPropList->mpParent` via `App::PropertyList::SetParent` (`0x006A1710`) during remote terraform blob sync (plus `cScenarioResource` header validation, `act` clamping, and Undo/Redo terraform sync).
  - Replaced single global `BlobAssembler` with bounded `(sender_slot, blob_kind)` `MultiBlobAssembler` for concurrent 3-4 player Shared Editor sessions, fixed 3-4 player elected Guest-leader self-echo, gated `K_PROPOSE_DELTA`/`K_DEATH_DELTA` on peer `v0.8.7` support for clean `0.8.6 <-> 0.8.7.1` GA compatibility, and cleared stale Quick Play "Join Adventure" banners on guest disconnect.
- **Civilization, Tribe, Creature & Core Hardening (`BUG-1698`, `BUG-1699`, `BUG-1700`, `BUG-1701`, `BUG-1702`)**:
  - Fixed critical MSVC ICF type-confusion hazard in `h_GetPlayerTribe` (`0x00BFC730`) by gating spoof strictly on `nm == game::noun_manager()`, fixed `remove_ornament_near` to clear `city + 0x450` (ornaments) and release before `DestroyInstance`, added `civ + 0x470` bounds/null checks before `Civ_GetSwTool` on NPC superweapons, fixed 28-byte stack OOB read in `BT_GoalSlotStart` (`data32[8]`), released popped refs in `h_BTBeastmaster`, and guarded `coop.loadhook` against duplicate hook registration.
  - Fixed two `SPORE-lab` regressions: `rivals_editor_drama` (always detach rival Summon Flock from Host's native `mPosseMembers`, enlarged `drama::debug` buffer and moved `flock_owners` to end of line) and `rivals_tribe_wipe` (clear post-assignment `grace_until` once `live_members > 0` so live-combat wipes immediately grant the 5-minute PvP shield).
  - Replaced raw `void* city` ABA maps with stable `object_serial` keys cleared across Space transitions, deferred Civ wall/ornament rebuilds out of `Present`, hardened `tribe.cpp` and `savestrip.cpp` global guards against SEH unwinds, preserved `g_in_civ_session` across `modes::kLoad` so Host-in-Editor away queues work end-to-end, restored designs and purged `g_away_*` on `kPlayerLeave`, added holder-disconnect fallback + 15 s TTL to `creations_library.cpp`, captured `LiveRef` in `npc.cpp` deferred lambdas, capped `g_social_snaps` / `g_tool_last_pos`, and added comprehensive v0.8.7 wire decoder coverage to `tests/fuzz_decoders.cpp`.

## [0.8.7] - 2026-12-09

Massive milestone patch resolving 56 clustered issue reports (`BUG-1639` through `BUG-1694`) across every stage of the game (Cell, Creature, Tribe, Civilization, Space, and Galactic Adventures), Rivals & Together parity, Host-to-Guest and Guest-to-Guest symmetry, previously unhooked native actions, save-strip & crash hardening, fog-of-war privacy, HUD overlays, and 5-language localization (`space` wire minor `1.10 -> 1.11`).

### Fixed
- **Cell Stage Together & Rivals (`BUG-1649`, `BUG-1655`, `BUG-1656`, `BUG-1685`, `BUG-1686`)**:
  - Synced Cell HUD Pause (`P` / button) and Cellpedia/Help/Timeline pause states (`cCellGame+0x515C`) via `MSG_HOST_BUSY` (`BUG-1655`).
  - Added Guest mate protection, Rivals solo-pool PvP poison/meat chunk drops (including Guest-local `kSubPvpMeat` relay when Host is in Editor or scale-diverged), and physical meat chunk drop reliability (`BUG-1649`).
  - Synced Cell spike/bud/epic weak-spot interactions, part grabs, and mating wave effects across partners (`BUG-1656`).
  - Blocked mating and stage-advance votes while knocked out, prevented evolved Guest cell models from reverting on respawn/editor exit, captured Guest Cell history cards immediately on stage exit, and fixed Cell Rivals carnivore meat purge, diet shift, and ghost corpse artifacts (`BUG-1685`, `BUG-1686`).
- **Creature Stage Together & Rivals (`BUG-1650`, `BUG-1651`, `BUG-1652`, `BUG-1657`, `BUG-1658`, `BUG-1659`, `BUG-1678`, `BUG-1685`, `BUG-1687`)**:
  - Fixed Guest stun/spit/air/siren combat sync, pack sneak/sprint state leaks, puppet sprint VFX, and thrown rock/stick damage, stun, and fruit-carry sync (`BUG-1650`, `BUG-1657`, `BUG-1658`).
  - Fixed Host-in-Editor breaking Guest revives, Rivals drafts, and `own_progress` DNA/food reports (`BUG-1651`).
  - Synced Guest fetch/hug/pack commands, Together nest migration/mating, and Rivals migration, eggs, pack cursors, and independent social arcs (`BUG-1652`, `BUG-1659`, `BUG-1678`).
  - Prevented pack kill-steal credit leaks, enforced PvP peace and species relation isolation in Creature Rivals, fixed blank Creature history cards, spawn/nest/hunt/evolve transitions, and safe Creature -> Tribe transition when a Guest is inside the Editor (`BUG-1678`, `BUG-1687`).
- **Tribe Stage Together & Rivals (`BUG-1642`, `BUG-1643`, `BUG-1644`, `BUG-1660`, `BUG-1661`, `BUG-1662`, `BUG-1677`, `BUG-1683`, `BUG-1684`)**:
  - Fixed Guest fishing (`Vector3` target), friendly animal taming (`DomesticateAnimal`), pen/egg basket creation, Together building sell, and Tribe Planner tool move/rotate (`BUG-1642`, `BUG-1660`, `BUG-1662`).
  - Synced Tribe consequence abilities (Traps, Fireworks, Beastmaster, Refreshing Storm fruit regrowth via `Tree_RegrowFruit`, Flying Fish drops) with authoritative Host ownership spoofing for Guest tribes (`BUG-1643`, `BUG-1661`).
  - Fixed Tribe Rivals gift food hash, ceasefire/concurrent social sessions, domesticated pet PvP gating, and Guest-centered RTS relevance (`BUG-1644`, `BUG-1660`).
  - Fixed `IsPlayerOwned` spoofs (`Tribe`, `cTribeTool`, `cFoodMat`, `BT_NpcAutoGrabTool`), Guest weapon abilities and fake cooldowns, Tribal Outfitter state preservation, mid-stage locks, ghost wipe grace, and tool sync radius (`BUG-1677`, `BUG-1683`, `BUG-1684`).
- **Civilization Stage Together & Rivals (`BUG-1639`, `BUG-1640`, `BUG-1641`, `BUG-1663`, `BUG-1664`, `BUG-1676`, `BUG-1688`, `BUG-1689`, `BUG-1690`)**:
  - Fixed 0.8.6 regression where clicking **Compliment** (`0x0526E4E5`) on a Neutral rival declared War, and fixed native comm-screen money gifts (`Give Gift` / `Pay Tribute`) for Guest -> Host and Guest 1 -> Guest 2 without crediting spice-derrick bribes (`BUG-1639`).
  - Relayed native Civ comm-screen diplomacy, trade route prompts, world pie commands, hired attacks, Guest-to-Guest species designs, and Host-in-Editor away queues (`BUG-1640`, `BUG-1641`, `BUG-1681`).
  - Synced vehicle stances, City Planner buy/sell/ornaments/walls/anthem, live City/Civ renames, superweapon FX (`SW5`..`SW8`), turret HP/ruins, ignored orders, and religious capture/preach beams (`BUG-1663`, `BUG-1664`, `BUG-1672`, `BUG-1689`).
  - Fixed Civ Rivals `IsPlayerOwned` parity, specialty overwrite, 16x AI relation penalty, airplane unlock leak, dead-guest superweapons, Planner pause/hold synchronization, slot scramble, and capital selection (`BUG-1676`, `BUG-1688`, `BUG-1690`).
- **Space Stage Together & Rivals (`BUG-1645`, `BUG-1646`, `BUG-1647`, `BUG-1648`, `BUG-1665`, `BUG-1666`, `BUG-1667`, `BUG-1668`, `BUG-1669`, `BUG-1672`)**:
  - Fixed Host raid wipe and Guest escort fleet 0-damage bug, blocked partner mirror comm-screen exploits and mission political ID leaks, and added Guest-to-Guest Space Colony Planner sync with custom building design resolution (`BUG-1645`, `BUG-1646`, `BUG-1647`).
  - Fixed Host-only species/eco-disaster/mirror/trade-ACK asymmetry and bidirectional Space tutorial unlock sync without echoing stale pre-join saves (`BUG-1648`).
  - Synced Staff of Life, Genesis Device, Monolith, all 8 planetary buildings and persistent terrain props, NPC star capture/purchase/trade routes/Cash Infusion/Raider Rally/Hire Attack (`BUG-1665`, `BUG-1666`, `BUG-1667`).
  - Synced player weapon damage to Space cities/buildings/turrets/creatures, Gravitation Wave `DestroyCity`, world-view colony ops, player weapon FX, previously unhooked Space tools (Cloak, Eradicator, Mind Erase, Abduct, Drop Cargo, AOE Repair, Rally Call, Supersizer, Hologram, Crop Circles, Tweaker, Beam Down), co-op badges, live Planet/Star/Empire renames, `K_SPICE_TAKEN` deltas, and Space Together Guest Captain/design edits (`BUG-1668`, `BUG-1669`, `BUG-1672`).
- **Galactic Adventures Play & Shared Editor (`BUG-1653`, `BUG-1670`, `BUG-1671`)**:
  - Added Guest-to-Guest leader election in both Play Mode and Adventure Editor so adventures continue smoothly when the Host is not inside the adventure (`BUG-1653`).
  - Synced delta goals/deaths, `UncreditGoal`, destructible crates/barrels/mines/powerups/gates/vehicles (with verified `IScenarioPowerup` and `cSpatialObject` casts), non-damage/social/posse/poison abilities, GA Pause & Speed, Guest respawn, and `mirror_fx` in `kScenario` (`BUG-1653`, `BUG-1670`).
  - Expanded Shared Adventure Editor to full 14-subsystem blob sync and `Test Play` synchronization (`BUG-1671`).
- **Core Stability, Save-Strip, Mode Gates & Global Actions (`BUG-1654`, `BUG-1672`, `BUG-1673`, `BUG-1674`, `BUG-1675`, `BUG-1679`, `BUG-1680`, `BUG-1681`, `BUG-1682`)**:
  - Enabled Guest 1 -> Guest 2 foreign creation library relay even when Host has `foreign=off`, and added a 3-4 player F9 Space Jump target picker (`BUG-1654`).
  - Hooked release-mode `cGamePersistenceManager::LoadGame` for clean world-epoch bumps on same-save reloads and guarded `App::cCheatManager::ProcessLine` against unauthorized Guest economy/world cheats (`BUG-1672`).
  - Hardened `skg::ReadRegionScope` with TLS-backed storage so Win32 SEH frame unwinds can never leave dangling stack pointers, moved `coop.designs` to `SK_CMD_OUTSIDE_FRAME`, locked `ui_winproc_disable`, fixed stale vote-switch resets, fixed double `savestrip` cycles mid-`COMSerializer::Write`, moved the global `SaveGame` hook into `savestrip.cpp`, and stripped fallback puppets cleanly around save (`BUG-1673`, `BUG-1674`, `BUG-1675`).
  - Fixed Rivals mode-gates under `creature.mode host` (species lines, history cards, philosophy, Cell restore), stopped Together/Rivals cross-leaks (sticky `spaceext::rivals`, `party_difficulty` scaling, Civ Governor role selector), fixed 3-4 player Cell disconnect softlock (`g_left_food` 90 s timeout), fixed 300 s Rivals leave softlock (`on_player_leave`), and aligned `shared.cpp` / `wsync.cpp` world-epoch resets (`BUG-1679`, `BUG-1680`, `BUG-1681`, `BUG-1682`).
- **UI, Rivals UX, Privacy, Overlays & 5-Language Localization (`BUG-1691`, `BUG-1692`, `BUG-1693`, `BUG-1694`)**:
  - Localized per-recipient Rivals Chronicle/diplomacy/draft toasts, unicast personal influence gains, suppressed bogus join toasts during initial `MSG_WELCOME` hydration, rejected duplicate pending alliance/peace proposals, and added 2.5 s chat/toast deduplication (`BUG-1691`).
  - Enforced Rivals fog-of-war privacy across all 5 stages (hiding non-allied enemy locator arrows, RTS 3D cursors, and exact enemy economy/HP) and unified automatic streamer IP masking across every UI/status/log surface (`BUG-1692`).
  - Added a unified overlay suppression gate (menus, F9 UI, modals, City Planner, loading screens, cutscenes), 110 px screen-space nametag clustering for Tribe/Civ crowds, 88 px Civ right-edge HUD/toast inset, and local player `[stage]` tag (`BUG-1693`).
  - Fixed duplicate `#1` race ranks, reordered active-stage F9 Rivals UI so Draft/Diplomacy/Race Progress appear on Page 1, widened Rivals buttons to 320 px, clamped pagination, added whole-row hover tooltips for Host and Guest, fixed word-boundary tooltip truncation and 3-line adaptive toast snapping, clarified the Russian `all.dna_pace` setting label, and localized remaining English UI strings across EN/RU/HU/ES/ZH (`BUG-1694`).

## [0.8.6] - 2026-12-09

Co-op gameplay, diplomacy, colony sync, and Galactic Adventures update across Cell, Creature, Civilization, Space, and Lobby (`space` wire minor `1.9 -> 1.10`).

### Fixed
- **Cell & Creature Co-op Combat and Revive Cooldowns (`mods/coop/cellsync*.cpp`, `mods/coop/coop.cpp`, `mods/coop/i18n.h`)**:
  - Fixed Cell Stage swallow-whole deaths bypassing co-op knockout state so swallowed co-op players enter the normal knockout/revive flow.
  - Added anti-abuse revive/knockout cooldowns in Together mode: 30 s Cell KO cooldown and 60 s Creature revive cooldown, with localized rate-limited notifications in all 5 supported languages (EN, RU, HU, ES, ZH).
  - Added a clear localized notice when a Creature Stage guest attempts to socialize while the Host is inside an editor.
- **Lobby Privacy & UI Polish (`mods/coop/coop_ui.cpp`)**:
  - Enabled automatic IP masking in the Lobby via `coop_ui::mask_ip_now()` to prevent accidental IP exposure on streams.
  - Widened the Lobby Rivals and Space mode buttons (`140px -> 200px`) so localized labels fit without clipping.
- **Civilization Together City Ownership (`mods/coop/civ.cpp`, `mods/coop/civ_rivals.cpp`)**:
  - Fixed a Civ Together lockout where players could get blocked from managing shared cities and added a localized, 3 s deduplicated `"This city belongs to ..."` toast.
- **Civilization Rivals Diplomacy & Turret Combat (`mods/coop/civ_rivals.cpp`, `mods/coop/civ_rivals_logic.h`, `mods/coop/civ.cpp`, `mods/coop/civ_shots.cpp`)**:
  - Bridged native Civ comm-screen war and hostility events (`0x0526E4FE`, `0x0526E50E`, `0x0526E4E5`) directly into `rivals::request_relation(DeclareWar)` so declaring war through the in-game diplomacy screen works immediately alongside **F9 -> Rivals**.
  - Refreshed cached `CalculateRelationshipAbsolute` values after writing native diplomacy, cleared leftover truce timers (`civ+0x4B8`) on War, updated the non-player -> player direction first, and triggered diplomacy sync immediately on both Host and Guest whenever player relations change so city turrets immediately recognize enemy vehicles.
  - Hooked `Simulator::cTurret::TakeDamage` (`0x00BD0660`), extended `player_of_combatant()` to resolve `cTurret` owners via `turret->mCity` (`+0x688`), and guarded guest cosmetic turret hits so PvP turret damage is authoritative on Host with no flickering fake damage on Guest.
- **Space Together Colony Placement, Reload Mirrors & Allies (`mods/coop/space_allies.cpp`, `mods/coop/space_allies.h`, `mods/coop/space_map.cpp`, `mods/coop/wire/space_allies.h`, `K_PLACE_COLONY = 62`)**:
  - Added live same-planet Colony Incredi-Pak placement relay (`K_PLACE_COLONY`): when a player drops a colony pod on a planet where a partner is already landed in Space Together, the partner's game replays the native colony drop pod immediately instead of leaving the planet empty until reload.
  - Kept stored and restoring guest colonies mirrored on Host across reloads and rejoins (`host_kept_colonies()`, `partner_city_blob_by_name()`), preserving colony visibility and blocking NPC expansion into guest star systems during reload windows.
  - Guarded `take_npc_star()` during kept-colony restore so an NPC-owned star is not transferred when the NPC has other colonized planets in the same system, preventing phantom guest ownership over unrelated NPC colonies.
  - Maintained positive allied relationship scores on partner mirror empires directly via `RelEventMap_Index` and blocked third-party AI combat/capture quests and false eco-disaster alerts targeting allied partner mirrors.
  - Prevented Space Colony Planner and UI modals from freezing multiplayer simulation, synchronized Space mission-accept starter tools, and added a Space Together dropped-spice F5 gift hint.
- **Galactic Adventures NPC Held-Item Sync (`mods/coop/adventure.cpp`, `mods/coop/adventure_logic.h`)**:
  - Changed guest NPC `cCreatureBase_DropItem` to an edge-triggered check (`should_drop_npc_held_item`) and preserved `kActorFlagHoldingItem` in `UnpairedHostTracker`, stopping guests from prematurely dropping items held by scenario NPCs before the Host releases them.

## [0.8.5.6] - 2026-12-09

Space Stage and Galactic Adventures multiplayer update fixing guest colony visibility and rejoin placement, host Space colony building models, Space GA mission and NPC empire quest sync, Solar System orbital sync, Guest Captain Outfitter persistence, and Galactic Adventures NPC items, animations, and partner puppet movement (`creature` wire minor `1.6 -> 1.7`, `space` wire minor `1.8 -> 1.9`).

### Fixed
- **Space Guest Colony Visibility & Rejoin Placement (`mods/coop/space_map.cpp`, `mods/coop/space_allies.cpp`, `mods/coop/space_rivals.cpp`)**:
  - Seeded `g_partner_cities` from host-saved guest colony blobs on rejoin/rehost, set native star ownership flags (`+0x4C = 5`, `+0x5C |= 0x100`) on claim, and applied late `K_KEPT_COLONY` blobs onto T0 planets where `FillPlanetDataForTechLevel` leaves 0 cities.
  - Eliminated the `K_KEPT` vs `K_KEPT_COLONY` chunk race with wait/late-drain handling, flushed live city data via `City_WriteCityData` when reading freshly founded colonies, and stopped `sanitize_planet_cities` from overwriting valid non-zero `(pos, rot)` poses with `(150.3, 0, 54.8)`.
- **Space Host Colony Building Models (`mods/coop/civ_guest.cpp`, `mods/coop/space_allies.cpp`)**:
  - Rekeyed substituted buildings in Host-owned Space colonies against `designs::host_culture()` (`creations::host_design` + `ensure_model`) on guest landing so existing host buildings display their real designs instead of random Sporepedia creations, and replaced the `host_culture().size()` dirty check with a content hash.
- **Space GA Mission Sync (`mods/coop/spacecoop.cpp`, `K_ADV_MISSION = 95`)**:
  - Synchronized `cAdventureMission` acceptance across allied players in Space Together so both Host and Guest receive the exact same adventure mission, target planet, and scenario ID.
- **Space NPC Empire Quest Completion & Anti-Duplicate Sync (`mods/coop/spacecoop.cpp`, `K_MISSION` ext, `K_MISSION_CLAIM = 96`)**:
  - Extended `K_MISSION` with backwards-compatible `{owner_pol, source_planet, mission_flags}` and added `K_MISSION_CLAIM` + `HasMissionsAvailable` gating during ally claims and cooldowns.
  - Closed matching active local `cMission` instances cleanly on ally completion (`RemoveCommEventPtr` + `Cleanup` + `SetState(1)`) without duplicate rewards or penalties, and updated `MarkMissionCompleted` / `AdvanceEmpireMissionIndex`.
- **Space Solar System Orbital Sync (`mods/coop/space_planets.cpp`, `K_SOLAR_ORBITS = 84`)**:
  - Added 2 Hz orbital planet position sync from the lowest player ID in the same solar system (Space Together and Rivals), shifting moons (`mParentLastPos`) and docked local UFOs by the planet delta so ships stay aligned with planets in Solar System view.
- **Guest Captain Outfitter Persistence (`mods/coop/own_captain.cpp`, `mods/coop/creations_captain.cpp`)**:
  - Preserved `own_captain` state across editors and adventures, refreshed `g_world` when zero, prioritized saved `[captain]` world notes (resolving host-shadowed keys), adopted local Outfitter edits cleanly (ignoring Host edits via `is_host_captain_key`), and enabled Captain persistence in Space Rivals.
- **Galactic Adventures Held-Item Sync, NPC Animations, Movement & Act Transitions (`mods/coop/adventure.cpp`, `mods/coop/npc.cpp`, `mods/coop/driver.h`, `mods/coop/modes.cpp`, `mods/coop/puppets.cpp`, `mods/coop/game.cpp`, `mods/coop/coop.cpp`, `K_ACTOR_ANIMS = 10`)**:
  - Synced NPC held-item state via `kActorFlagHoldingItem` and dropped released items on guests via `cCreatureBase_DropItem` (`0x00C15EB0`), prevented mid-act `UncreditGoal` and `JumpToAct` intermediate steps (`skip_setup` / `play+0xEC`) from resetting `run_id`, clamped goal counts, and isolated outcome hold bypass.
  - Relayed scenario NPC behaviour animations in `K_ACTOR_ANIMS` batches and enabled world effect relay in `modes::kScenario`.
  - Enabled Creature `walk_place`, jump/fall, and immediate stop paths in Galactic Adventures, added `cCreatureBase::WalkTo` strafe/backpedal driving when walking off-facing, and kept `scenario_local` active on the GA intro card while deferring partner puppet visibility and `sync-check` until play state 3.

## [0.8.5.5] - 2026-12-08

Civilization Rivals hotfix resolving premature Civ -> Space victory while NPC cities are still spawning, stage-end cinematic collision during the winner draft, mismatched host/guest player diplomacy faces, and silent neutral attack rejections.

### Fixed
- **Civilization Rivals Premature Victory & Stage-End Cinematic Lock (`mods/coop/civ_rivals.cpp`, `mods/coop/civ_rivals_logic.h`)**:
  - Read `cCivExpansion::mSitesLeft` (`+0xB0`) in `host_eval_stage_progress` and hold back `evaluate_stage_win` while unspawned NPC city sites remain and fewer than 2 contestable cities exist, preventing the 45 s zero-contestable fallback from crowning a phantom winner at 2 capitals and prematurely advancing the session to Space Stage mid-game.
  - Deferred `GameCiv_ShowPlanetWon` until any active winner draft finishes (`should_show_planet_won`), preventing the stage-end cinematic from firing twice and locking input (`input_lock=2`) while `vote.cpp` holds the Space Ship editor during the 60 s draft.
- **Civilization Rivals Guest Diplomacy & Neutral Attack Feedback (`mods/coop/civ_rivals.cpp`, `mods/coop/civ.cpp`, `mods/coop/civ_host.cpp`)**:
  - Added periodic and `SK_ASSIGN`-triggered player-vs-player native `cRelationshipManager` synchronization on guests (`guest_sync_player_diplomacy`) matching the host's `rivals::relation` scores (`Ally=+8`, `Neutral=0`, `War=-8`), fixing asymmetric host/guest faces (e.g. Neutral on host vs Angry on guest).
  - Blocked non-war player attack orders (`type 1/2/3`) locally on guests before sending `CMD_ORDER` (eliminating silent `rejected command kind 0` floods) and added localized cooldown notices telling players to declare war (or break an alliance) in **F9 -> Rivals** before attacking.

## [0.8.5.4] - 2026-12-07

Major Space Stage and Galactic Adventures bugfix release fixing two Space null-empire crashes (#228), Galactic Adventures invisible creatures and Play Again desync, Space colony placement/turret/sell/model sync, NPC empire species mismatches, shared tribute ransom penalties, and terraforming fauna sync.

### Fixed
- **Space Stage Null-Empire Crash Fixes (#228)**:
  - Added native guards in `mods/coop/gamefixes.cpp` for `UI::SpaceGameUI::UpdatePlanetRollover` (`0x0106BF0B`, returning tech level 4 when a tech-5 planet has a null empire) and `Simulator::cAppModeSpace::LeavePlanet` (`0x00AF0CE5`, guarding null `cEmpire*` passed to `cEmpire_GetCultureSetCopy` and `cEmpire_SpawnVisitorUFO`).
  - Fixed the underlying Rivals -> Allies root cause in `mods/coop/space_rivals.cpp` and `mods/coop/space_allies.cpp`: stopped calling `SetPoliticalID(0xFFFFFFFFu)` on loaded planets (which corrupted sibling stars and `civ[0]+0x14`), fixed `is_relinquished_host_home` across mid-session mode switches, tracked `PlanetSnap::kept_host_home`, and added `tick_off` mirror cleanup.
- **Galactic Adventures Invisible Creatures & Play Again Sync (`mods/coop/adventure.cpp`, `mods/coop/adventure_logic.h`)**:
  - Replaced developer-cheat `JumpToAct` with native `Simulator::cScenarioPlayMode::CompleteAct` (`0x00F1F290`) in `queue_jump_to_act`, preventing full creature wipes and avatar teleports into geometry during act transitions.
  - Added two-pass actor pairing (`<= 12 m` nearest, then exact `(marker_hash, class_id)` up to `250 m`), cleared `unpaired_since` on act changes, and added `UnpairedHostTracker` to natively spawn missing live host creatures (`CreateObjectInstance` + `ScenarioObject_ActSetup`) on the guest instead of dropping them permanently.
  - Hooked `SporeCoop::ScenarioMode_RestartPlayMode` (`0x00EF1320`), fixed all three fallback host restart detectors, guarded `GuestJournal::next_action` on `host_state == 3`, and wired guest `K_WELCOME` to trigger a clean Play Again reset when the host restarts after death or loss.
- **Space Colony Placement, Turrets, Sell/Build Sync & Sporepedia Building Models (`mods/coop/civ.cpp`, `mods/coop/space_map.cpp`, `mods/coop/space_allies.cpp`, `mods/coop/designs.cpp`)**:
  - Added bidirectional atomic Space city planner diff (`kCmdSpacePlannerSync = 12` on `MSG_CIV_CMD`) syncing building adds with `model_key[3]`, moves, sells/removals, and turret additions/removals in both directions with landing/planner-open/city-found hold guards.
  - Broadcast layout-deduped partner colony city blobs via `K_KEPT_COLONY` (`m.to = 0x80 | owner`, zero wire break) so mirrored colonies spawn at the exact real `(pos, rot)` with real buildings and turrets instead of `(150.3, 0, 54.8)`, and persisted off-planet guest edits into Host's `cPlanetRecord` so saving and reloading keeps guest builds.
  - Fixed Space building designs (`designs::civ_read` reading `cEmpire::mCultureSet` at `player_empire() + 0x108`, caching `designs::host_culture()`, and applying remapped `0x7D......` host designs to both shared empires and Space Allies mirrors).
- **Space Empire Species, Diplomacy Tribute & Terraforming Fauna Sync (`space` wire minor `1.7 -> 1.8`)**:
  - Added bidirectional peer world-species transfer (`kKindPeerSpeciesAsk = 15`, `kKindPeerSpecies = 16` in `mods/coop/creations.cpp`) covering `kCreatureData` (`0x0F43029A`), `EditorSaves`, and `Pollination.package`.
  - Added `K_STAR_SPECIES` (83) in `mods/coop/spacecoop.cpp` / `space_planets.cpp` so guests permanently receive and apply the host's exact empire and planet species via `Simulator::cEmpire::SetSpeciesProfile` instead of rolling random local Sporepedia creatures on every join.
  - Added `K_TRIBUTE` (35) in `mods/coop/space_diplomacy.cpp` hooking `StartTributeTimer`, `ClearTributeDemand`, and `OnTributeExpired` so Space Together tribute demands and guest payments sync cleanly across both games without causing false `-25` "refused tribute" penalties.
  - Fixed terraforming fauna sync in `mods/coop/space_eco.cpp`: proactively shares animal species on drop, retries `g_pending` until missing peer species resolve (with a 15 s local diet-matched fallback), scans `rec+0xD0` on planet entry, and marks synced fauna discovered via `cPlanet_SetSpeciesDiscovered` (`0x00C74830`).

## [0.8.5.3] - 2026-12-07

Startup diagnostics update for SporeKit (`0.3.20`) to capture full `App::cAppSystem::PreInit` path and registry state when the game reports `[1004]` (`Could not find the Data directory`).

### Added
- **SporeKit `PreInit` Failure Diagnostics (`sporekit/gamehooks.cpp`, SporeKit `0.3.20`, #228)**:
  - When `App::cAppSystem::PreInit` returns `0`, SporeKit now logs the current working directory (`GetCurrentDirectoryW`), command line, `HKLM\SOFTWARE\Electronic Arts\SPORE\DataDir` registry value (or exact Win32 error code), the game's resolved `AppDir` (`SporeCoop::Paths_GetAppDir`) and `DataDir` (`SporeCoop::Paths_GetDataDir`), and `GetFileAttributesW` + `GetLastError()` for both `DataDir` and `<game>\Data` (with standard path masking applied).

## [0.8.5.2] - 2026-12-06

Galactic Adventures stability and large-adventure streaming update, Cell Rivals War PvP damage fix, UDP snapshot reorder and TSan fixes, native guard hardening, and Streamer Mode / Hungarian UI polish.

### Fixed
- **Galactic Adventures Act Transitions, Large-Adventure Streaming & Beam-Down Stability**:
  - Fixed the `R6025` crash on Act 0 -> Act 1 transitions by cleanly removing partner captain puppets before act teardown.
  - Added automatic chunking to Galactic Adventures `K_ACTORS` state sync (`wire/adventure.h`, `mods/coop/adventure.cpp`) so large multi-act adventures (such as *Mothership Down* with 49+ actors) stream with zero UDP MTU drops.
  - Deferred partner captain spawning (`scenario_local()` / `scenario_spawn()`) until beam-down and intro cinematics finish (`play_state == 3`), ended any active Galaxy Menu intro before launching an adventure, rate-limited `"failed to show"` retries to once per 5 s (`mods/coop/puppets.cpp`), and hardened Adventure Editor cross-act marker isolation.
- **Cell Rivals War PvP, Networking & Native Safety**:
  - Clamped outbound Cell Rivals War PvP damage (`cell_rivals_logic::clamp_pvp_hit_dmg`) to the wire-accepted `1..10` range so lethal War hits are never silently dropped on the receiver.
  - Fixed `SnapshotReceiver` out-of-order UDP chunk reassembly (`mods/coop/net/snapshot_rx.h`) and eliminated a `net::g_lookup` data race under ThreadSanitizer (`mods/coop/net/udp.cpp`).
  - Fixed three native pointer/guard edge cases in `creature_rivals.cpp`, `space_map.cpp`, and `terrain_diag.cpp`, and guarded `creations.cpp` against reverting `coop.pool borrow` Cell models.
- **UI, Streamer Mode & Localization**:
  - Fixed Streamer Mode `Hide IP` retaining stale address text on live toggle and stopped vote popups from resetting the active F9 subpage (`mods/coop/coop_ui.cpp`).
  - Shortened the Hungarian `"Close session"` button label so it fits cleanly inside the F9 lobby bar without clipping (`mods/coop/i18n.h`).

## [0.8.5.1] - 2026-12-06

Co-op save recovery and persistence hotfix resolving missing `Game1`/`Game2` co-op saves after game or PC restarts and missing host creatures (`?` / random Sporepedia replacements) when reopening a co-op save.

### Fixed
- **Saved Co-op Worlds Picker (`Game1`..`GameN`) & One-Click Return to `Game0`**:
  - Extended `world::list_coop_worlds()` to discover every real `.spo` planet save across all `Games\Game1..GameN` folders (strictly `Game<digits>`, excluding `.old` backups), including planets created in a co-op slot outside `sporecoop.txt`'s original marker.
  - Added a **Saved co-op worlds** button directly on the main **Co-op** screen (when `Game1..GameN` saves exist or the save database is off `Game0`) and a `v` picker beside **Continue** in the Host lobby, opening a Spore-styled dropdown listing every saved co-op planet plus **My own galaxy (`Game0`)** to switch the galaxy menu back to `Game0` in one click (localized in EN/RU/HU/ES/ZH).
  - Added `coop.continue list` and `coop.continue go <slot> <planet>` console commands.
- **Persistent Host Creation Cache (`creations.slot_cache`)**:
  - Persisted received host world, wild-species, and design DBPF packages per `(host, planet)` key under `SporeCoop\slot_cache\<hash>\` and automatically mounted them at priority `500` (strictly below `EditorSaves = 1000` so local creations are never shadowed) when loading or opening a co-op slot after a restart, including slots manually renamed to `Game0` that retain `sporecoop.txt`. Eliminates `?` question-mark placeholders and random Sporepedia creature replacements on reopened co-op saves.

## [0.8.5] - 2026-12-05

Major native Windows Host performance overhaul, Settings dropdown menus (#227), and a 16-area deep bugfix pass across all five stages covering captain/pack save safety, Rivals victory/slot-reuse/reconnect integrity, Space ecology & emigration, away-play, security, and 5-language UI polish.

### Added
- **Settings Dropdown Menus for Multi-Option Rows (#227)**: replaced cyclic button clicks on Settings rows with more than two options (`Shared DNA`, `Max players`, `Party difficulty`, `Autosave`, `Frame rate cap`, `Third-person FOV`, `Language`) with a Spore-styled dropdown menu listing every option with an active `*` marker, outside-click and `Escape` dismissal, and locked-input fallback support. Binary On/Off rows remain one-click toggles.

### Fixed
- **Native Windows Host 20-FPS Bottlenecks & 32-Bit Memory Leaks**:
  - Wrapped `modes::h_SimUpdate` in `CellScope` + `ReadRegionScope` (eliminating 2,500-7,500+ raw `VirtualQuery` syscalls per frame on Cell Stage Hosts), added `ReadRegionScope` + `LiveScope` to `coop::on_overlay()`, and scoped `destroy_guard()` with selective cache invalidation.
  - Replaced hot per-frame `for_each_object` / `object_alive` scans with O(1) cached pointers in `creature_rivals::herd_owner()`, `npc::ai_target()`, and `civ_rivals::h_CityIsPlayer`, throttled Civ Rivals structural ticks, replaced 14 raw `IsBadReadPtr` calls in `space_eco.cpp` with `skg::readable`, increased `ReadRegionCache::kCap` to 256, and bounded long-session caches across `space_eco`, `creations`, `squadron`, and `creature_rivals`.
- **Captain, Pack & Save Safety**:
  - Prevented Host Space `0x7D` captain key remapping from racing `own_captain` or leaking into Guest saves (unmapped original keys, added savestrip key filtering, dropped the `kSpace`-only save/end gate, ran `own_captain::session` before `creations::session`, and registered stripped `.prop` files under remapped `0x7D` keys so Galactic Adventures captain gear renders reliably).
  - Temporarily detached Guest proxy packmates from `mPosseMembers` on save so proxies do not corrupt Guest saves, released Host-tracked guest packmates on session end, and detached away-play packmates via `o_PosseRemove` before destruction.
- **Space Ecology, Emigration & Space Rivals**:
  - Guarded `space_eco` against overwriting personal-save planets (`own_world::space_other()`) or Space Rivals homeworld flora, required verified `PlantCargo` symbols before injecting fallback flora, and reset `g_emig_by_id.applied` on peer menu/share transitions so `left_to_menu` guests re-emigrate cleanly.
  - Preserved offline homeworld R7 protection across 3-4 player slot reuse, added ACKed Civ -> Space draft payout delivery (including Space Together), sanitized `SK_PROGRESS`, and rate-limited `NPCREL_EARN_INF`.
- **Tribe & Civilization Rivals Softlocks, Away-Play & Wire Hardening**:
  - Fixed permanent victory softlocks when disconnected rivals hold conquered NPC ruins (Tribe Rivals) or non-capital cities / 2p -> 1p drops (Civ Rivals).
  - Guarded `CMD_BUYCITY` and `CMD_CAPTURE` against Host City Planner (`planner_holds`), fixed the dead `local_play()` branch in `civ::h_CityBuy` and away vehicle selling, tracked pending Tribe away baby-buy food across the 5-8 s incubation window, and stashed/restored Tribe `g_npc_rels` and `g_pack_pets` by player key across slot reuse.
  - Cleared `g_stored_assign` on session/world end, wired the `store::add` opened callback, bounded Tribe `SK_PVP_HIT` damage/cooldown, and gated positive `FoodDelta` to the Host editor window.
- **Rivals Core, Votes, Cell Warm Reconnect, Party Difficulty, Revive & Squadron**:
  - Reset `catchup_active` when `Race::clear_player` drops `finished_count` to 0, persisted/cleared `draft.pending_payout` cleanly when a draft winner leaves, deduplicated Chronicle stage rewards on reconnect, enforced the Rivals catch-up/draft gate in `vote.cpp`, and gated Cell -> Creature draft payouts on `own_progress::guest_synced()`.
  - Stopped shared `MSG_CELL_FOOD` in Own-Progress/Rivals, sent `kTable` immediately on join, rejected Cell warm resume on tier divergence (`RejectReason::TierDiverged`), and added a Role Swap warning on Rivals/Own-Progress copies.
  - Excluded rival pack/nestmates and Space War friendly escorts from `party_difficulty` scaling, fixed `revive.cpp` orphan watch leaks on avatar replacement / Host editor entry / live disable, and guarded mission-retired and reentrant/disconnect puppets in `squadron::h_TakeDamage`.
- **UI & 5-Language Localization**:
  - Fixed the non-English Space + Rivals lobby title expanding back into the `Rivals >` button, shortened overflowing Russian buttons, cleared active tooltips on language change, added Space menu status guidance, and filled 55 missing EN/RU/HU/ES/ZH translations.

## [0.8.4] - 2026-12-04

Major quality, appearance-integrity, Rivals, and UI/UX update covering all five stages: creation/model sync across editors and lifecycle events, seamless guest play while the host is in an editor, owned-unit integrity across stages, and a full three-wave bugfix sweep across Creature Rivals, Cell Rivals, Civilization, Space, overlays, notifications, and Russian localization.

### Fixed
- **All-Stage Creation & Model Sync, Lifecycle Persistence & Owned-Unit Integrity**:
  - Fixed creation and model desyncs where players, partners, vehicles, buildings, UFOs, or captains reverted to the host's model or a wrong creation after editing, dying, respawning, migrating, or reconnecting across Cell, Creature, Tribe, Civilization, and Space stages.
  - Preserved guest away-buys during `local_play` in Civilization (queued via `request_buy` so vehicles are not destroyed without refund on host return) and Tribe (queued via `CMD_BABY` / `BuyMember` with away food flushed first).
  - Preserved guest recruited pack members (with HP and tuning) across `editor_away_play` transitions and updated live adult local nestmates on species sync.
  - Applied guest species and building/vehicle design slots cleanly in Civ Rivals, Space colonies/citizens, and Space mirror empires (using `Simulator::cCultureSet::PickCreation`), adopted newly edited UFOs on Space Ship Editor return, resolved guest-led squadron leader UFO models on the host, and guarded host Space captain remapping against ID collisions.
- **Guest Gameplay While Host Is in an Editor**:
  - Fixed guests being unable to interact, deal damage, or trigger AI reactions while the host is editing/evolving across stages; guests now continue playing smoothly with local simulation/fallback and clean resync when the host returns.
- **Creature Rivals, Pack, Aggro, Scale, Stealth, Race & Effects**:
  - Fixed `100%`/`200%` Creature race progress calculation, guest `own_progress` restoration on reconnect before reporting `SK_PROGRESS`, `Race::clear_player` finish counting, and removed forced auto-advance to Tribal Stage on draft end (replaced with an explicit Advance button).
  - Enabled guest Summon Flock via `DramaAction::IsolateFlock`, cleared `mbTempPosseMember` (`+0xE68`) after `AddMember` (eliminating the stuck Space hypnotize VFX on recruited packmates), protected recruited pack members from pool retirement, filtered guest pack members out of host posse relay, and kept guest puppets in `g_party_species` for `GetRelationship` so neutral wild creatures stop fleeing in terror.
  - Fixed giant starter avatar/herd scale (`herd+0x150` and `CalculateAvatarNormalizingScale`), disabled wild evolution on rival herds, scaled rival nestmate HP by brain level, fixed War nest targeting and guest migration in `h_NestHerdFor`, improved dry-land nest selection, pulled real wild species names from `cSpeciesProfile +0x51C`, honored stealth and combat range in AI/pack defend/`MSG_DAMAGE`, disabled stale `revive`/`pack_rescue`/`teamplay` HUD in Creature Rivals, filtered distant Creature effects/animations (`>120 m`), blocked looping Space shield/cloak VFX, and debounced `appeared in the world` toasts.
- **Civilization, Space & Cell Rivals**:
  - **Civilization**: guarded `g_kept_cities` and claims against leaking into Civ Rivals, added a 5 s birth grace in `g_hvr.sweep` so newly bought guest planes keep guest ownership, added 12 s capture grace and 15 s per-city toast deduplication (stops 5x `captured a city` spam), and clustered dense Civ vehicle nameplates (22 u radius, max 6 per player) while keeping all cities labeled.
  - **Space**: removed `mbInvincible=1` from partner UFO puppets (eliminates the endless `SG_ufo_shield` audio loop) while dropping local puppet damage in `squadron::h_TakeDamage`; synced and sanitized planet flora on entry/emigration with verified fallback plants; stopped `left_to_menu` from auto-yanking guests back after 5 s; fixed `evolve_own_text` and suppressed the contradictory `gets your new body` toast.
  - **Cell Rivals**: allowed guest local Goldie loot and exempted part tokens from stray purge, tightened `wscale` divergence thresholds (`3.5x`/`0.28x`), refilled sparse tiles while the host is in the editor, smoothly slerped mirror cell rotations, intercepted the Cell Rivals catch-up advance before the `anim 0x2E` movement lock, and added a localized declare-war PvP hint.
- **UI, Overlays, Notifications & Russian Localization**:
  - Gated world-space nameplates, partner arrows, and top-right HUD off during loading screens, menus, editors, and on dead/cocooned/missing avatars; clamped nameplate HP to `max_hp` and added a dark semi-transparent HUD backdrop.
  - Kept Partner arrows enabled by default and live-toggleable in Rivals mode.
  - Fixed right-edge toast clipping on Cyrillic text using live `sui::area` width and exact font glyph metrics (`tooltip_wrap.h`), added 2.5 s duplicate toast suppression, and shortened/localized the 32-bit OOM warning as a danger toast.
  - Dynamically widened Settings value buttons and the Space lobby `Rivals >` / `Space >` top-bar buttons so English and Russian captions stay on one line; added an opaque dark backing and strict modal clamping for tooltips; improved hovered/pressed button caption contrast without affecting disabled state; shortened the `Steam (GOG 2024)` footer tag; counted Settings `*` diffs relative to the active Rivals/Together preset; and localized remaining HUD, distance (`m`/`km`), FPS, and Civ governor role strings.

## [0.8.3.2] - 2026-12-03

Cross-module Rivals reliability fixes across Creature, Tribe, Civilization, and Space stages, Tribe native tool-unlock notification order fix, and Space diplomacy/log polish.

### Fixed
- **Civ Rivals City Planner Refund Loss on Close**: added `civ::planner_snap_pending()` to `civ_rivals.cpp`'s `hold_wealth` check so guest `mWealth` is not overwritten back to pre-edit wealth before `planner_out_tick()` computes `net_spend` on the City Planner close frame, restoring 100% of building and turret sale/downgrade refunds. (BUG-1625)
- **Space Rivals Draft Payout & Multi-Colony Ownership Sync**: gated guest Civ -> Space draft cash payouts (`OP_GRANT_MONEY`) on `rivalry::budget_known()` so `space_rivalry` `K_SET` initial budget sync never overwrites the draft bonus; tracked all relinquished tech-5 host colony planet IDs in `g_relinquished_host_planets` (`mods/coop/space_rivals.cpp`) so `space_allies` re-stamps `civ[0]` with the host mirror's political ID on extra host colonies after late-join or reconnect. (BUG-1625)
- **Tribe Rivals Local Save Strip & Native Tool Unlock Toast**: updated `tribe::save_start()` (`mods/coop/tribe.cpp`) to check `tribe_rivals::orig_player_tribe()` when guest perspective is swapped so mod-created rival tribes do not leak half-stripped into local saves; reordered `unlock_tool_local()` (`mods/coop/tribe_rivals.cpp`) to call `Tribe_UnlockToolNotify` (`0x00CD7280`) before inserting into `cTribeUI+0xA8` via `TribeToolSet_At`, matching native Spore (`0x00CD989B`) so players see the native tool-unlock notification. (BUG-1625)
- **Creature Rivals Rival-Species Table Stability & Space Diplomacy / Log Polish**: skipped Creature Rivals player home species (including guest local remaps) in `social::enforce_table()` (`mods/coop/social.cpp`, `mods/coop/creature_rivals.cpp`) so rival home-species hostility is no longer cleared every 0.5 s; suppressed bogus Space diplomacy notifications for negative-scale automatic timer decays (such as `"complimented unknown"`) with clean unknown-empire fallback (`mods/coop/space_diplomacy.cpp`), rate-limited `BUG-1619` interstellar null-planet guard logs (`mods/coop/gamefixes.cpp`), and suppressed false planet-center warnings for recycled dead NPC corpses (`mods/coop/npc.cpp`). (BUG-1625)

## [0.8.3.1] - 2026-12-03

Creature stage guest befriending hotfix resolving the double-filling social progress arc and interrupted/desynced prompt animations.

### Fixed
- **Creature Stage Guest Befriending Progress Arc & Prompt Animation Sync** (`social.guest_sync_polish`): halved the per-bar segment delta (`delta * 0.5f`) passed to `SocialMeter_AddSegment` (`0x00E33A70`) in `mods/coop/social.cpp` so both converging arc halves accurately reach 100% together instead of filling the entire arc at 50%; suppressed host `MSG_NPC_ANIM` events and snapshots in `mods/coop/npc.cpp` for the guest's currently engaged social target so host BT idle/wander animations and duplicate `BUG-0464` relays do not overwrite or restart `K_PROMPT` animations; played `K_PROMPT` via `cCreatureBase::PlayAbility` (with `CreaturePlayAnim` fallback) for full social VFX/sound cues, named the requested move (`Sing` / `Charm` / `Dance` / `Pose`) in the `"Answer it:"` toast, tightened prompt pacing (`1.4 s` greet / `0.9 s` between rounds), and avoided calling `game::stop()` on stationary engaged NPCs. (BUG-1624)

## [0.8.3] - 2026-12-02

Native Windows FPS & hitch fix for Creature/All stages, Civilization City Planner guest crash fix, Together-mode war/relations guard, and F9 UI polish.

### Fixed
- **Native Windows 1-Second Hitch Storm & Frame-Rate Drop from `VirtualQuery` (`skg::readable` & `parts::census`)** (`core.readable_cache`, `parts.census_fast`): added a stack-scoped 64-region `MEM_COMMIT` cache (`skg::ReadRegionScope` in `sdk/include/readable_cache.hpp` and `sdk/include/sporekit_game.hpp`) around `on_frame` (invalidated on mode changes, `DestroyInstance`, and `GalaxyMenu_SimReset`), eliminated the ~2,300 per-bucket `VirtualQuery` syscalls inside `parts::census()` (`mods/coop/parts.cpp`) via whole-array bucket checks, and collapsed `parts::guest_tick()`'s back-to-back double census into a single pass. Eliminates the ~420 ms/sec guest stutters and ~215 ms/sec host stutters reported on native Windows while cutting per-frame `VirtualQuery` syscalls by 61-73%. (BUG-0791)
- **Guest Crash in `Palettes::AdvancedItemViewer::RotateModel+0x3FD` (`0x005F5A6D`) in Civilization City Planner** (`game.item_viewer_null_model`): hooked `SporeCoop::ItemViewer_CreateModel` (`0x005F5A40`) in `mods/coop/gamefixes.cpp` to remap raw host/species-line design keys to local registered copies via `creations::local_preview_instance()` and return `nullptr` cleanly if `IModelWorld::CreateModel` fails; also remapped host building keys in `mods/coop/civ_editors.cpp`, `mods/coop/civ.cpp`, and `mods/coop/civ_host.cpp` so host custom buildings render and build properly for guests. (BUG-1622)
- **Together-Mode `Declare war` / Rivals Controls Leak & F9 UI Fixes** (`rivals.together_guard`):
  - Blocked `Declare war` and player relation changes in `All together` sessions and active `Together` stages, cleared stale War/proposals when switching back to `Together`, distinguished `"Influence is only available in Rivals stages"` from inactive stages, and hid Rivals-only Race progress, Relations, Buy Influence, and NPC Diplomacy rows during `Together` stages (with full 5-language localization in `mods/coop/i18n.h`).
  - Fixed F9 UI issues found by blind UX testing (`mods/coop/coop_ui.cpp`): registered the `X` close button (`0xFFFFFFF2u`) for locked-input fallback so it always closes the window; prevented orphaned empty group headers (such as `"Tribe"`) at the bottom of Settings pages and disabled `<` / `>` at page boundaries; switched F9 chat wrapping to pixel-measured glyph widths so long lines no longer clip mid-word; placed creation-row hover tooltips below the button so they never cover the chat log; and kept the lobby button labelled `"Rivals >"` instead of `"Race >"` in `Together` stages. (BUG-1623)

## [0.8.2.10] - 2026-11-30

Comprehensive stability, crash, Rivals integrity, 3-4 player, Shared Adventure Editor, and wire-safety release resolving 67 verified bugs uncovered by our static, fuzzing, and live Wine lab QA audit.

### Fixed
- **Core, Creations, World-Share, UI & Wire Safety (9 fixes):**
  - Restricted the `BUG-1616` `ensure_content()` RLE-part bypass in `mods/coop/creations.cpp` strictly to `kMkCreature`, preventing a `0xC0000005` crash at `0x0046C82A` (`SporeCoop::ModelBake_PartProp_Null`) when receiving UFOs, vehicles, or buildings with unpatchable unknown RLE part IDs.
  - Fixed `rivals.editor_no_reload` (`mods/coop/world.cpp`, `mods/coop/session_glue.cpp`) permanently stranding Cell/Tribe/Civ Rivals guests in Galaxy Menu after a host editor visit and suppressing retries after a failed world share.
  - Cleared departing players' slot state in `mods/coop/rivals.cpp` (`on_player_leave`) after persisting under their stable key so a new player joining a reused slot never hijacks another player's War/Alliance, Chronicle, Influence, or save-store record; also reset per-world race state on genuine save switches and gated `buy_influence` on `stage_is_rivals`.
  - Guarded `game::air_culled_apply()` and `air_reassert()` (`mods/coop/game.cpp`) with `creature_listed` + `skg::readable` + dead-entry pruning and immediate cleanup in `note_destroyed()`.
  - Fixed 3-4 player Shared Library forwarding (`mods/coop/creations_library.cpp`), masked raw IP addresses in Streamer Mode (`ui.hide_ip`) across the Address field, Recent clicks, and `"Connecting to ..."` status (`mods/coop/coop_ui.cpp`), fixed 32-bit `pos_ + n` wrap-around in `mods/coop/net/buffer.h`, and hardened `store adopt` (`mods/coop/store.cpp`) and `editor_depth` (`mods/coop/editor_depth.cpp`). (BUG-1621)
- **Cell, Creature, Adventures & Shared Adventure Editor (20 fixes):**
  - Fixed Shared Adventure Editor `UndoRouter` native fallback wiping remote players' markers (`mods/coop/adv_editor.cpp`, `mods/coop/adv_editor_logic.h`) and preserved `last_synced_draft_key` across Play-Test -> Save As.
  - Added per-world `kWorldChange` resets in `cell_rivals.cpp` and `creature_rivals.cpp` so progress and wins never leak onto a new planet, persisted Cell->Creature draft DNA payouts across disconnect/rejoin via `DraftPayoutLedger` + ACK, and guarded Cell mate copies and poison clouds against `wscale` divergence and non-finite rotations.
  - Fixed Creature Rivals recruited wild pack ownership and PvP/defend rules (`mods/coop/npc.cpp`, `mods/coop/creature_hp.cpp`), fixed the `BUG-1606` regression in `h_SocialMode` (returning `4` so players can recruit own-family members from their nest), preserved disconnected players' nests by `player_key` for R7 protection, routed `K_SOLO` with `actor::Scope(from)`, gated `nest::on_eat` by proximity and Rivals diplomacy, tracked in-flight DNA charges for `on_buy_influence`, fixed `g_auto_transition_sent` early-exit latches, and hardened Adventures `MSG_DAMAGE`, `K_HIT`, `MSG_NPC_MEAT`, and `K_GOAL`. (BUG-1621)
- **Tribe & Civilization Together/Rivals, 3-4 Player Balance & NaN Fuzzing (20 fixes):**
  - Routed `tribe_rivals::host_try_auto_form_npc()` through `tribe::form_npc_tribe()` (`form_species_recheck()` + `form_last_species()` + `form_species_formed()`), eliminating a `0x406EFF` OOB crash risk and a 4-player Tribe Rivals softlock on 4-species planets.
  - Blocked guest `kHutBuyFx` relay/double-baby spawns in Tribe Rivals, added `kPlayerLeave` tribe reservation to prevent slot-reuse tribe theft, fixed save/reload overwriting guest food with host food (`!reclaimed`), fixed unreachable Creature->Tribe pack-pet transfer (`tick_any_stage`), fixed `guest_matching_performers()` instrument buttons, and gated `CMD_CONQUER` / `CMD_GIVE` in Rivals.
  - Extended Civ Rivals R7 protection, diplomacy, and stage progress checks to `g_saved_nations` so disconnected guests' capitals remain protected and excluded from NPC diplomacy; blocked `refund_build()` in Civ Rivals, preferred authoritative `cBuilding::GetCost()` in planner sync, fixed `civ_rivals::hook_buy_influence` returning `true` when inactive, fixed Civ Outfitter species updates (`g_species_applied`), synced guest superweapon cooldowns (`kSkSwAck`), and localized `block_superweapon` notices.
  - Fixed 3-player Tribe Rivals guest local `pol` mismatch / own-tribe NPC leak, normalized initial guest hut tier (`tier=0`, cap 6) and Civ Rivals starting wealth on fresh takeovers, and added `std::isfinite` checks in `wire/tribe_anim.h` and `tribe_rivals_logic.h`. (BUG-1621)
- **Space Stage Together/Rivals, Trade, Allies, Finale & Squadron (18 fixes):**
  - Fixed Space Rivals activation wiping guests to `$0` by saving `g_split_share` for all roster guests in `g_store` / `g_budget` (`mods/coop/space_rivalry.cpp`) and showing pending `rivals::` Ally/Peace proposals in F9 Space.
  - Gated all four non-ally rival jump/fly paths (`space_map.cpp`, `space_allies.cpp`, `space_finale.cpp`) and `partners_here` / `K_DOWN` / `K_RAID` (`spacecoop.cpp`) through `spacerivals::can_jump_to_partner()`.
  - Fixed `sanitize_planet_city_poses()` / `ensure_city_count()` skipping Solar System view (`ctx == 1`), `h_Save` unapplying a landed mirror planet, guest NPC influence and host-in-editor influence buys, relinquishing all inherited host colonies on emigration, delaying emigration jump while `hold_grants()` or missing Interstellar Drive, preserving guest home defenders in `squadron.cpp`, sanitizing `squadron::apply_damage()`, and replaying `K_STAR_GEN` on join.
  - Registered `space_trade::tick_off`, fixed `make_cargo()` checking `skg::readable` before dereferencing (and guarded all three `inventory()` helpers), keyed kept cargo holds by campaign home star, shrank `civ+0x3C` in `cities_apply()`, rejected `K_SELL` in Space Rivals, cleared host campaign home state on genuine save switches, and guarded `score_emigration_planet()` against non-finite `HomeRef`. (BUG-1621)

## [0.8.2.9] - 2026-11-29

Tribe Rivals hotfix resolving guest tribes being stuck at the NPC archetype population cap (4 members) and never upgrading their hut tier (6 -> 9 -> 12) as NPC tribes are allied or conquered.

### Fixed
- **Tribe Rivals Guest Population Cap Stuck at 4 & Missing Hut Tier Progression** (`rivals.tribe_guest_pop_cap`): hooked `SporeCoop::cTribe_MaxPopulation` (`0x00C8EC70`) in `mods/coop/tribe_rivals.cpp` to return the player tribe hut-tier cap (`6 / 9 / 12`) for all player-owned tribes in Tribe Rivals instead of letting Spore read the taken-over NPC tribe's smaller archetype cap (`cTribe +0x550`, table `0x1695460`, typically 4); added monotonic hut tier (`cTribe +0x38`) and Tribe HUD cap (`[TribeHud_ptr] +0x10`) upgrades (`0 -> 1 -> 2` for `0 / 1 / 2+` subjugated NPC tribes) synchronously on both Host (before sending `SK_NPC_RELS`) and Guest; fixed `can_local_buy_baby()` on guests so `h_BabyBorn` (which fires 5-8 s after `0x00CDC871` already deducted 10 food locally) no longer double-checks `food >= 10` and drops babies bought with 10-19 food; and excluded dead non-chieftain corpses from member cap counting. (BUG-1620)

## [0.8.2.8] - 2026-11-29

Crash and stability hotfix resolving a Creature Editor exit crash on missing parts (Discord report), Space Rivals rival-planet landing/respawn crashes and guest starting-star teleport bug (GitHub #225), and two Space Rivals engine null-dereference faults uncovered by a 6-hour 4-player AI playtest.

### Fixed
- **Crash in `EditorRigblock::Load` (`0x00441F3B`) on Missing Parts When Exiting Creature Editor** (`content.rigblock_part_guard`): hooked `SporeCoop::EditorRigblock_Load` (`0x00441910`) in `mods/coop/gamefixes.cpp` to check `IBakeManager::vt+0x58(partInstance, partGroup)` and transparently substitute missing parts via `creations::runtime_part_substitute()` (session lookalike -> Creepy & Cute table -> base-game fallback) instead of dereferencing a null `mpPropList` (`+0xC`) at `0x00441F3B`; also fixed `model_part_refs()` in `mods/coop/creations.cpp` to decode `.bem` RLE byte runs inside 4-byte part IDs (such as Creepy & Cute parts `0x3E3A3A37` and `0x78BBEE40`) so senders include their lookalike metadata. (BUG-1616)
- **Space Rivals Crash at `0x00BBD808` (`Planet_MarkPlacementMask`) on Rival Planets & Respawn** (`space.planet_mask_guard`): exported `spacerivals::sanitize_planet_cities()` and called it after all three `FillPlanetDataForTechLevel(rec, 5)` calls and `cities_apply()` in `mods/coop/space_allies.cpp` so mirrored rival/ally planets never retain `cCityData::pos = (0, 0, 0)`; also hooked `SporeCoop::Planet_MarkPlacementMask` (`0x00BBD410`) in `mods/coop/gamefixes.cpp` to return `false` on zero or non-finite positions instead of dividing by zero into `buffer + 0x80000000`. (BUG-1617, GitHub #225)
- **Space Rivals Guest Stranded at Host Star & Dead Ship Without Cinematic** (`rivals.space_emig_teleport_verify`, `space.dead_no_cinematic_respawn`): reordered `apply_guest_emigration_task()` in `mods/coop/space_rivals.cpp` to unlock the guest's starter interstellar drive (`apply_emig_unlocks()`) before `teleport_to_new_home_now()`, verified `travel_to_star()`/`teleport_in_galaxy()` return error and actual `active_star_id()` arrival before setting `teleported = true` (retrying every 0.5 s on refusal), and widened `respawn_tick()` in `mods/coop/spacecoop.cpp` to force native respawn (`0x67B2A95`) even if `kCinematic` was already cleared to `0` while `hp <= 0` or `state == 2`. (BUG-1618, GitHub #225)
- **Space Rivals Null Active-Planet Fault Storm (`0x00FEF1A2`) & Null Star Crash (`0x00FEB3C1`)** (`space.mission_and_growth_guards`): hooked `SporeCoop::MissionCtrl_CheckHomeworldMission` (`0x00FEEFD0`) in `mods/coop/gamefixes.cpp` to return cleanly when `Simulator::GetActivePlanet()` (`0x01021110`) is null (preventing 772k caught-fault storms and aborted landings reading `[0x13C]`), and hooked `SporeCoop::EmpireGrowth_ExpandStar` (`0x00FEB3A0`) to return cleanly on null `cStarRecord*` instead of reading `[0x8C]`. (BUG-1619)

## [0.8.2.7] - 2026-11-28

Space stage hotfix fixing planet spice color and planet name desynchronization between Host and Guest (GitHub #224).

### Fixed
- **Space Stage Planet Spice Type & Planet Name Desynchronization** (`space.spice_seed`, `space.name_seed`): hooked `Simulator::cSpaceTrading::AssignPlanetSpice` (`0x0103CA50`) in `mods/coop/spacecoop.cpp` to populate (`0x0103C950`) and sort `trading->mSpices` (`+0x20`) by key and seed its lazy `RandomFloat` roll from `PlanetID` (`+0x184`) during co-op sessions, so Host and Guest assign the exact same spice color to every planet even after visiting different NPC stores; also routed `Simulator::cSpaceNames::GenerateRandomName` (`0x005ED000`) inside `RequirePlanetsForStar` to an isolated per-planet `name_rng` seeded from `(star_seed, ++name_seq, kind)` so players using the same locale generate identical planet names without letting used-name retries shift planet geometry or counts. (BUG-1615, GitHub #224)

## [0.8.2.6] - 2026-11-28

Stability and gameplay hotfix addressing two engine crashes and diplomacy/economy bugs found during a 6.5-hour 4-player Civilization Rivals AI playtest, plus four community Discord reports (Creature Rivals starter-zone spawns, visible guest social meter arc fill, Civilization city spawn sync, and Space stage planet generation desynchronization).

### Fixed
- **Worker-Thread Crash in `BVH_PackNodes` on Imported Buildings** (`game.bvh_pack_guard`): hooked `SporeCoop::BVH_PackNodes` (`0x007299D0`) in `mods/coop/gamefixes.cpp` with a thread-safe iterative tree validator that checks `rootNode` and all internal node children (`+0x2C`/`+0x30`, axis `+0x28 <= 2`) before packing, zeroing `outTable->count` instead of crashing the worker thread with `0xC0000005` at `0x00729A5A` when an imported partner building produces a degenerate/leaf BVH root. (BUG-1609)
- **Civilization Reconnect Faults (`117x`) & Black-Screen `04BF38A7` Softlock in `cSpatialObject::SetBoundingBox`** (`game.spatial_bbox_null_model`): hooked `cSpatialObject::SetBoundingBox` (`0x00C892F0`) in `mods/coop/gamefixes.cpp` to temporarily clear flag `0x40` (`+0x50`) when `mpModel` (`+0x9C`) is null or unreadable so execution takes the safe bbox-radius fallback at `0x00C894AC`, eliminating the `0xC0000005` (`0x00C8949C`, data `0x0000006C`) faults that aborted Civilization stage-entry frames and left guests stranded on a black screen with leaked pause `04BF38A7=1`. (BUG-1610)
- **Creature Stage Guest Social Meter Arc Stayed Visually Empty** (`social.guest_meter_arc`): updated `mods/coop/social.cpp` to push real segments onto both social meter bars via `SocialMeter_AddSegment` (`0x00E33A70`) + `SocialMeter_SetBar(1.0f)` + `SocialMeter_EndStep` (`0x00E324B0`) and trigger the bar window redraw (`0x0562BD40->vt+0x90`), and opened the guest meter automatically on incoming `K_PROMPT`/`K_PROGRESS` even if local `social_mode` lags in Creature Rivals, so guests see the green social arc visibly fill to completion during befriending. (BUG-1611)
- **Civ Rivals Guest Free Diplomacy Spends & Missing City Spawn Broadcasts** (`rivals.civ_diplo_spend`): relayed unmatched guest `cCivilization::SpendMoney` calls (such as `$4,800` mercenary hires at `0x00CFF0F2`, tribute demands, peace treaties, and NPC diplomatic gifts) to the host via `kSkDiploSpend` (`19`) so the host deducts wealth and broadcasts updated balances cleanly; routed Civ Rivals guest-nation city spawns through `civ::host_spawn_next_city_instant()` (`h_SpawnNextCity`) so `kNextCitySite | kFoundInstant` replicates immediately to all guests; added a 15-second stall recovery (`city_catchup_stalled`) in `mods/coop/civ_guest.cpp`; and added per-city income (`inc=`) and `diplo_spends=` telemetry to `coop.civ rivals`. (BUG-1612)
- **Creature Rivals Default Spawn Placed Guests Among High-Tier Inland Creatures** (`rivals.creature_starter_nest`): updated `select_nest_for_guest` in `mods/coop/creature_rivals_logic.h` and `mods/coop/creature_rivals.cpp` to sample each wild herd's live average max HP and prefer neighboring starter-zone low-tier nests (`<= 220 m` from host, `avg_max_hp <= host_max_hp * 2 + 15`) for `Near` and default `Middle` base distances while still honoring explicit `Far`. (BUG-1613)
- **Space Stage Planet Generation Desynchronization Between Players** (`space.seed_eco`, `space.star_gen_sync`): routed local Sporepedia plant/animal picks (`Simulator::cStarManager::PickPlantSpecies` `0x00BAC9C0`, `PickAnimalSpecies` `0x00BACE60`) and direct `Editors::cSpeciesManager::GetSpeciesProfile` (`0x004DF5C0`) calls inside `GeneratePlanetsForStar` onto the global RNG so different local Sporepedia libraries or uncached species profiles no longer shift the private star-seeded RNG for subsequent planets of the same star; also added `K_STAR_GEN` (`82`, `space 1.7`) to synchronize mission/tutorial `RequirePlanetsForStar` planet templates (`p3`) and `star +0x5C` bit `0x1000` across players. (BUG-1614)

## [0.8.2.5] - 2026-11-27

Galactic Adventures Quick Play auto-matching and 1-click Join Adventure invite for guests (community Discord report), plus Tribe Rivals personal notice isolation and chieftain knockout banner deduplication from a 4.5-hour 4-player Tribe Rivals AI playtest.

### Added
- **Galactic Adventures Quick Play Invite & 1-Click Join Adventure Button** (`adventure.quick_join`): when the host launches a Galactic Adventures Quick Play mission, the host reads the live adventure title directly from `cScenarioData` (`+0x4C`, with creation-metadata fallback) and broadcasts `K_HOST_ADV` (`creature 1.6`); guests in the Galaxy Menu now see localized guidance naming the host's adventure across all 5 languages (`EN`, `RU`, `HU`, `ES`, `ZH`) alongside a 1-click **Join Adventure** button in F9 (and `coop.adventure join`) that launches the matching Play Mode mission directly, while the misleading `"a player is waiting for the world: finish or quit the adventure..."` host notice is suppressed during Quick Play. (BUG-1607)

### Fixed
- **Galactic Adventures Quick Play Captains Never Match Across Separate Local Copies** (`adventure.content_identity`): replaced raw local DBPF instance-ID hashing in Play Mode (`sub_mode != 1`) with an order-independent blueprint content hash of `cScenarioResource` (`num_acts`, `num_classes`, avatar spawn position, and live marker definitions), so host and guests playing separate local copies of the same Quick Play adventure automatically derive identical `adventure_place()` and `adventure_mission_key()` values and see each other's captains without `coop.adventure place`, while Edit Mode (`sub_mode == 1`) continues to isolate drafts by raw key. (BUG-0963)
- **Tribe Rivals Personal Notices Broadcast Globally & Stacking Chieftain Knockout Banners** (`rivals.tribe_local_notices`): routed per-player Tribe Rivals notices (`CustomOp::ChiefRespawn` chieftain KO/recovery, `CustomOp::Immunity` PvP shield, `DraftApplyKind::Payout` food payouts, and host-local hints) through local `tribe::C.feed` instead of session-wide `tribe::C.notice`, eliminating false `"Your Chieftain was knocked out!"` banners on host/other guests and 3x duplicate `"PvP shield for 5:00"` echoes; also preserved host chieftain KO tracking across wipe ticks and added a 15-second KO notice cooldown debounce on guests so banners never stack. (BUG-1608)

## [0.8.2.4] - 2026-11-27

Creature Rivals guest mating and own-family fix (community Discord report), Civ City Planner Anthem crash guard, Cell Rivals rejoin progress persistence, pause counter underflow fix, and Rivals/F9 UI quality-of-life improvements discovered during extended 4-player AI playtests.

### Fixed
- **Creature Rivals Guest Cannot Summon Mate at Own Rival Nest** (`rivals.creature_guest_mate`): hooked `CreatureGame_NestHerdFor` (`0x00D40AF0`) in `mods/coop/creature_rivals.cpp` so `cDramaManager::Update` (`0x00D52776`) picks and spawns the guest's Mate at the guest's own assigned rival nest instead of the host's species nest; exempted the guest's active Mate (`drama::mate()` / `+0xB58 & 0x10`) from guest NPC filtering in `mods/coop/npc.cpp`; and unconditionally preserved the native Mate (Heart) cursor (`9`) in `h_CursorKind`. (BUG-1604)
- **Creature Rivals Guest Own-Species Nestmates Treated as Wild NPCs**: updated `creature_rivals.cpp` `h_SocialMode` (return `0` for own family `owner == me`) and `override_relationship` (return Allied `6` when `pa == pb` even on 1-arg substituted rollover/quest queries), eliminating `"Hunt / Impress <own species>"` quests and wild-species social sessions against a guest's own family. (BUG-1606)
- **Civilization City Planner Anthem Null `UILayout` Crash** (`game.uilayout_find_null`): hooked `UTFWin::UILayout::FindWindowByID` (`0x00810650`) in `mods/coop/gamefixes.cpp` to return `nullptr` when `layout` is null or unreadable, fixing the `0xC0000005` read at `0x00000018` (`0x00810658`) when clicking the Anthem button in the Civilization City Planner. (BUG-1602)
- **Cell Rivals Guest Rejoin Progress Persistence & Load-Race Fix** (`rivals.cell_rejoin_progress`): persisted per-guest Cell Rivals food and unlocked parts mask across disconnects/rejoins via `CellProgressMemory` and `kSubRestoreProgress` (`18`), adjusted the saved floor on legitimate host rival-eat rollbacks (`apply_rollback`), and kept a 45-second post-join restore window so guests reporting pre-reload food before the host save finishes loading still have their progress restored cleanly. (BUG-1603)
- **Pause Counter Underflow Across Stage Transitions** (`core.host_busy_resume_guard`): guarded `Simulator::cGameTimeManager::Resume(tm, kWaitReason)` in `mods/coop/host_busy.cpp` with `GetPauseCount(tm, kWaitReason) > 0`, preventing `04BF38A7=-1` pause-counter underflows when a stage transition resets `cGameTimeManager`. (BUG-1605)
- **Rivals Camera Focus, F9 UI & Diplomacy Feedback Polish** (`core.ui_esc_close`, `rivals.tribe_guest_camera`, `rivals.civ_guest_camera`): pressing `Escape` while F9 is open now closes F9 cleanly instead of opening the Pause Menu behind it (BUG-1591); guests entering Tribe Rivals or Civ Rivals now auto-center their camera on their own assigned village/capital (BUG-1592); widened dynamic Rivals and Space row action buttons (`+58 px` native border padding, up to `280 px`) to stop caption clipping (BUG-1593, BUG-1596); disabled Space `<` / `>` pager buttons at first/last page (BUG-1597); populated Civ Rivals `PlayerProgress` wealth and city win target (BUG-1594) and made the guest arrival specialty hint local-only (BUG-1595); added sender pending confirmation on outgoing Rivals Alliance/Peace proposals (BUG-1598) and transient notice/error flashes on the F9 status line (BUG-1599); prioritized allied/hostile/interacted species and capped Creature Rivals NPC UI rows (BUG-1600); and replaced literal `"unknown"` Space empire placeholders with `"Empire #N"` (BUG-1601).

## [0.8.2.3] - 2026-11-26

Comprehensive static disassembly audit and Tribe Rivals social befriending release fixing 3 P0 crash bugs, 7 P1 broken features, 7 P2 logic/guard bugs, and guest musical instruments & alliance progress in Tribe Rivals, plus adding a build-time static guard linter.

### Added
- **Build-Time Static Guard Linter (`tools/static_guard_lint.py`)**: wired into `make unit-lint` (`make test`) to statically catch off-by-N/undersized `skg::readable` guards before `F<T>`/`field<T>` accesses and invalid `vcall` byte-offset or `cSpatialObject` `+0x0C` casts across all `mods/` files. (BUG-1588)

### Fixed
- **Civ Rivals Guest Starting Specialty Choice (Military / Religious / Economic)** (`rivals.civ_spec_pick`): added a 1-click Starting Specialty picker at the top of `F9 -> Rivals` (plus an on-arrival notice, `K_PICK` Tribe-card sync, and `coop.civ rivals spec <mil|rel|eco>`) so Civ Rivals guests are no longer locked into an automatically assigned Economic/inherited specialty and can freely choose Military, Religious, or Economic while owning only their starting capital; host converts the capital (`cCity_SetSpecialty` + `Civilization_RefreshUnlocks`), populates matching vehicle designs, updates `history` & rejoin memory, and replicates immediately via `SK_ASSIGN`. (BUG-1590)
- **Civilization World-Reset Crash in `cCity::GetBoundingRadius`** (`game.city_walls_null`): hooked `cCity::GetBoundingRadius` (`0x00BD95C0`, cCity spatial vtable `+0x70`) to guard against null/unreadable `mpCityWalls` (`city + 0x324`, spatial `+0x204`) when UTFWin rollover/modal teardown (`0x00B7CC70`) queries a torn-down city immediately after `GalaxyMenu_SimReset` while leaving Civilization to load the host's world, fixing the `0xC0000005` read of `0x0000025C` crash reported on Steam/GOG builds. (BUG-1589)
- **Tribe Rivals Guest Musical Instruments, Social Meter UI & Alliance Progress Bar** (`tribe.rivals_social`, `rivals.tribe_alliance_sync`): enabled `BUG-1561` guest social performance handling in Tribe Rivals with per-player `SocialSession` tracking on the host (`tribe_social_host_tick` / `host_social_play`), fixed `AbilityBar_Rebuild` on guests when buying a 2nd or 3rd instrument rack (both Together and Rivals), extended `host_eval_tick` to track native NPC Alliances for all guest players (not only the host), broadcast `SK_NPC_RELS` immediately on social/gift relation changes, updated the guest's native Tribe progress bar (`cPlayer+0x10F0` / `+0x10F4`) from the guest's own allied/conquered NPC count, clarified the `X/Y (>50% NPC)` win goal in the Tribe Rivals HUD rows and stage-win notice, and added a Diplomacy panel notice when socializing with another player's tribe. (BUG-1587)
- **P0 Crashes Across Civ, Space & Cell Rivals**: hooked `cCivilization::~cCivilization` (`0x00BF3830`) to un-alias borrowed `+0x470` superweapon tools before teardown and isolated per-civ `+0x490` superweapon cooldown timers (preventing double-free crashes and host/guest cooldown cross-contamination); guarded `host_cleanup_homeworld_civ_leftovers_task` against null `oldCiv` (`+0x590`) and null `GetCivilizationByPoliticalID(mp)` before calling `cCity::ChangeOwner`; and fixed `cell_rivals::drop_rival_meat` passing interior address `res + 0xD4` instead of dereferenced `*(void**)(res + 0xD4)` (`cCellResourceRef*`) to `Cell::SpawnLoot` (plus widened `buf[64]` to `buf[256]`). (BUG-1588)
- **P1 Broken Features Across Tribe, Civ, Space, Creature & Shared Library**: fixed `tribe_rivals::override_choose_action` reading OOB `+0x109C` instead of `0x12C` (`kSelectedOff`) for guest selection and returning `0x0A` instead of `0x0B` (`Hunt`) / `0x29` (`Tame`) for wild animals; fixed `cCivilization::FireSuperweapon` (`0x00BF8BB0`) `void` ABI in `h_FireSW` with deterministic fire detection via wealth/timer/global-flag delta; fixed Together-mode Civ planner building/turret sales refunding `$0` and bypassing held/refund accounting; fixed Space Rivals homeworld cleanup leaving rival turrets on hostile political ID (`city+0x2E2 = 1`) and duplicating `cCivData` records; fixed `creature_rivals::override_relationship` forcing `kRelAllied (6)` on `(nullptr, nullptr)` / `(avatar, nullptr)` species queries; and fixed `creations_library::decode_png_info` reading `authorName` (`+0x28`) instead of `creationName` (`+0x40`, cap raised 128 -> 256). (BUG-1588)
- **P2 Logic & Memory Guards**: blocked Tribe Rivals food-bundle (`0x018C431C`) stealing on Neutral/Allied/shielded rivals; fixed off-by-4 `skg::readable` guards in `tribe.cpp`, `tribe_rivals.cpp`, and `creature_rivals.cpp`, added `comb` vtable readability check and `g_cons_active[8]` lifecycle reset, and guarded `herd+0x40` `mb[i]` loops; pre-validated Rivals wealth before building in `kCmdPlannerSync`; restricted Civ diplomatic gift spend tracking to `civ_rivals::my_civ()` with strict `polB == me`; cleared any non-zero `cCombatant::GetState` (`hall+0x154`) in `restore_protected_city_hp`; and published `S_NONE` on host `kWorldChange` plus rejected manual `offer()` in Rivals in `space_contracts.cpp`. (BUG-1588)

## [0.8.2.2] - 2026-11-26

Critical Tribe Rivals crash hotfix fixing Guest crashes when selling a tribe tool hut.

### Fixed
- **Tribe Rivals Guest Crash When Selling a Tribe Building / Tool Hut** (`rivals.tribe_sell_cast`): fixed `h_CommunityEditorSell` in `mods/coop/tribe_rivals.cpp` to cast its `cSpatialObject*` argument using vtable offset `+0xB8` (`cTribeTool` `0x0116D858`, matching native `CommunityEditor_Sell` `0x00D09D70`) instead of `+0x0C`, eliminating the Guest crash in `CommunityEditor_Drop` / `Simulator::cTribe::GetToolByType` when selling a tool hut. (BUG-1586)

## [0.8.2.1] - 2026-11-26

Critical Tribe Rivals hotfix fixing NPC village hut conquest and stage progression blocked by the Game Over message guard.

### Fixed
- **Tribe Rivals NPC Hut Destruction Did Not Conquer Village or Advance Stage** (`rivals.tribe_npc_hut_conquest`): scoped the `TribeGame_GoalListener` (`0x00CD81F0`) `0x058BADDD` (`HutDestroyed`) Game Over guard in `mods/coop/tribe_rivals.cpp` to check `data + 0x08` (`victim cTribe*`) and only block player-owned tribes; free NPC tribe hut destructions now pass through to native `cTribe_SetConquered`, complete missions/totem progress, spawn subsequent waves, attribute conquest to the exact attacker tribe (`data + 0x18`), and allow Tribe Rivals to advance cleanly to Civilization. (BUG-1585)

## [0.8.2] - 2026-11-26

Major Rivals mode stability, gameplay, and UI polish release fixing every issue surfaced during a full 4-hour Rivals stream and host log audit across Creature, Tribe, Civilization, Space, and Shared Library.

### Added
- **Detailed Multi-Line Hover Tooltips for Every Setting** (`ui.settings_tooltips`): hovering anywhere on a Settings row (name, value button, or scope tag) now opens a native multi-line wrapped Spore tooltip card after `0.35 s` with a gold `<Name> (<Scope>)` header and detailed ON/OFF, numeric, and Together vs Rivals explanations for all 38 session settings and all 5 local Display settings across all 5 languages (`EN`, `RU`, `HU`, `ES`, `ZH`), powered by a pure UTF-8/CJK line wrapper (`mods/coop/tooltip_wrap.h`). (BUG-1584)

### Fixed
- **Rivals Core, Sticky Settings Preset, Together-Save Isolation & UI Polish** (`rivals.sticky_preset`, `rivals.protect_together_save`, `rivals.no_outfitter_vote`): kept the lobby's Rivals preset and tweaks sticky across multiple new worlds instead of reverting to Together defaults after the first world; prevented loading an existing Together save from being hijacked or permanently stamped with `All rivals`; closed the free infinite `Buy +25` Influence exploit in the Galaxy Menu and displayed stage-scaled prices and currencies on the button; bypassed shared Outfitter/Evolution votes during Rivals stages; added a 2.5 s debounce before breaking a newly formed Alliance and localized all 33 Rivals error strings across EN/RU/HU/ES/ZH; hid F9 `Give` in Civ Rivals too; replaced raw hex IDs in notices; widened the Russian `Report a problem` button; kept the host lobby header single-line; shortened the Russian Space Rivals toasts so they never overlap; and clarified `.zip` crash-report prompts. (BUG-1579)
- **Tribe Rivals Pop Cap, Outfitter Dupe, NPC Spawning, Species/Diet Sync & Abilities** (`tribe.outfitter_baby`): enforced the 6/9/12 hut-tier population cap in `handle_guest_baby()`, blocked `TribeStage_Enter` from spawning extra babies when exiting the Tribal Outfitter, and chunked `MSG_TRIBE_ANIM` / `MSG_NPC_ANIM` packets under 1100 bytes to prevent UDP drops; fixed `tribe::o_Form` `bool` return handling so NPC rival tribes spawn reliably; fixed Tribe Rivals species and diet synchronization on both host and guest (retrying adult/chieftain swaps after intro cinematics and automatically re-swapping on species changes); persisted `player_key -> tribe_pol` across reloads while rejecting conquered/ruined tribes; excluded rival-player Alliances from NPC totem pieces, missions, and premature Tribe Stage victory; suppressed NPC night-sleep-in-hut AI and Peace auto-attacks on rival tribes; relayed guest tool-hut selling (`CommunityEditor_Sell`); fixed guest `Flying Fish` / `Fire Bombs` `IsPlayerOwned` gating and false `OnCooldown` denials; and fixed guest chieftain KO softlocks with a revival countdown indicator. (BUG-1580)
- **Civilization Rivals Superweapon Crash, Rejoin Ownership, Turrets, City Planner & Diplomatic Gifts** (`rivals.civ_guest_sw`, `rivals.civ_rejoin_nation`, `civ.planner_sync`, `civ.rivals_slots`, `civ.sell_vehicle`, `rivals.civ_large_start`, `rivals.civ_diplo_gift`, `rivals.civ_capital_softlock`): borrowed both `+0x470` (`mSuperweaponTools`) and `+0x490` (`mSuperweaponTimers`) on NPC-origin guest civs and cleanly relayed guest superweapons to eliminate Civ Rivals superweapon crashes; persisted `player_key -> pol_id` across disconnects while pausing NPC AI on reserved nations so reconnecting reclaims the player's own nation; added atomic city-planner diffing (`kCmdPlannerSync`) for buildings, turrets, and net wealth delta while protecting in-flight guest turrets and granting guest rival nations full player vehicle caps (`h_SlotsLeft`); added guest vehicle selling (`kCmdSellVehicle`), ensured default vehicle designs so build buttons never grey out, and synced custom guest vehicle/building designs; preferred large starting cities for guests and enabled captured-city specialty prompts; credited vanilla diplomatic Sporebucks gifts (`0x0526E4FB`) to the recipient rival; stopped NPCs from softlocking inviolable capitals; throttled capture autosaves; reduced stale `cmd_gone` counts; and replaced raw hex nation takeover notices. (BUG-1581)
- **Space Rivals R7 Spam, Leftover Civ Cleanup, Contracts, City Orientation & Emigration** (`rivals.space_r7_guard`, `rivals.space_home_cleanup`, `rivals.space_city_orient`, `rivals.space_emig_unlock`, `space.contracts_rivals_world`, `space.rivalry_puppet_pol`, `space.rivalry_sync_preserve`): restored protected homeworld city HP floor in `h_DestroyCity` and suppressed intro-cinematic false positives to stop infinite 2 s R7 spam; swept leftover Civ-stage rival vehicles and unified rival cities on host's homeworld upon Civ -> Space transition; computed upright outward surface quaternions (`city_surface_quat`) so emigrated/relinquished cities no longer lie sideways; unlocked guest interstellar travel, starter Flight School tools, and a one-time Colony Pack upon Space Rivals emigration; suppressed co-op contracts in Space Rivals and reset contract state on world changes; labeled war puppets with the rival's mirror empire ID instead of Pirates; made `sync_from_rivals()` broadcast atomically without transiently breaking alliances; and cleared stale galaxy-map click tags outside uncovered galaxy view. (BUG-1582)
- **Creature Rivals Habitable Nest Selection, Starter Filter, Symmetric PvP & Shared Library Names** (`rivals.creature_habitable_nest`, `species.creature_starter_filter`, `rivals.creature_starter_guard`, `rivals.creature_pvp_symmetry`, `creations.library_names`): sampled great-circle terrain water crossings and wild-nest landmass clusters so guests spawn at populated nests with wild neighbors instead of empty 0-member continents across water; filtered Tribe/Civ outfitted and high-tier creatures out of brain-0 Creature Rivals starts; made Creature Rivals War/Friendly-Fire PvP damage and cursor targeting symmetric on both host and guest (`CreatureCursorKind` / `CreatureSocialMode` + native relationship sync); replaced raw `sp=HEX` / `nest (x,y,z)` / `Wild 0xHEX` labels in Creature Rivals UI with readable names, distances, and brain tiers; and parsed online/Maxis `0x030BDEE3` + `ThumbnailMetadata` names with non-empty fallbacks and Pollination/feed-list retry in Shared Library. (BUG-1583)

## [0.8.1.3] - 2026-11-26

Community-reported crash and Space Rivals stability hotfix addressing Civilization bone-transform crashes, save-slot corruption during Save & Exit, and Space Rivals colony/homeworld loss when the host uses a Space editor (GitHub #223).

### Fixed
- **Civ / Creature Null Animated-Creature Crash in `GetBoneTransform` & `AttachToBone`** (`game.creature_bone_null`): hooked `cCreatureBase::GetBoneTransform` (`0x00C11CB0`) and `cCreatureBase::AttachToBone` (`0x00C120B0`) to validate `mpAnimatedCreature` (`+0xB54`), `mpModel` (`+0x17C`), and bone slot readability before dereferencing, fixing the 3x Civilization stage crash at GOG `0x00C11CEF` (Steam `0x00B81CEF`, reading `0x17C` on null) when `cCombatant::GetHitPosition` (`0x00C199D0`) is called with a non-`-1` bone index on an unbaked or cleaned-up creature. (BUG-1576)
- **Save-Slot Corruption When Auto-Share Fires During Pause Menu / Save & Exit** (`world.share_not_paused`): held automatic world-share queuing (`session_glue.cpp`) and pending share saves (`world.cpp`) while the host's Pause Menu, Sporepedia, or an explicit modal dialog (such as "Do you want to save your game?") is open, preventing a concurrent `kSaveMsg` from running mid-teardown during Save & Exit to Main Menu and corrupting the save slot (subsequent `0x00BA7FA7` `LoadGame` crash). (BUG-1577)
- **Space / Space Rivals Guest Colony Loss & Homeworld Reset After Host Editor** (`space.editor_no_reload`, `space.keep_colonies_reload`, GitHub #223): stopped host Space design/creation editors (and Tribe/Civ Rivals editors via extended `rivals.editor_no_reload`) from queuing full-galaxy `MSG_WORLD` reloads to guests when returning to Space and lifting off a planet; fixed `space_map.cpp` kept-colony restore across in-session world reloads without disconnect (unbinding on non-Space modes plus `share_serial` fallback so a fresh empty roster no longer wipes the host's kept colony list); included Space Rivals emigrated homeworlds in kept colony city persistence while waiting for emigration to finish; and scoped `space_allies.cpp` `colonize()`/`cities_apply()` active-planet waits to landed context (`ctx == 0`) so homeworld cities restore cleanly in solar system view. (BUG-1578)

## [0.8.1.2] - 2026-11-26

Community-reported Space & Tribe Rivals fixes, streamer IP privacy, Cell knockout visibility, Tribe Rivals polish, and 5-language localization (English, Russian, Hungarian, Spanish, and Simplified Chinese).

### Added
- **5-Language Localization & Live Language Switcher** (`mods/coop/i18n.h`): added full interface localization for **English**, **Russian**, **Hungarian**, **Spanish**, and **Simplified Chinese** covering all 38 session settings (labels, groups, values, and hover tooltips), lobby/connect/Rivals/Space screens, and gameplay notices, with Windows locale auto-detection, a live **Language** selector in Settings -> Display (this PC) (`coop.ini [ui] lang`), a lazy CJK fallback font (`Microsoft YaHei` / `SimSun`) in SporeKit's D3D9 overlay, human-readable per-stage Rivals Race Progress, and dynamic non-English button sizing on `Report a problem` and Rivals action buttons. (BUG-1575)
- **IP Privacy / Streamer Mode & Automatic Vote Masking** (`ui.hide_ip`): added a persistent **Hide IP (streamer mode)** toggle (`coop.ini [ui] hide_ip`) that masks IP addresses in the lobby, host hint, LAN list, and recent servers (`***.***.***.***:<port>`), and automatically masks host/peer IP addresses on both host and guest screens whenever F9 pops open for an evolution/action vote or editor offer. (BUG-1572)

### Fixed
- **Space Guest Missing Flight School Starter Tools** (`space.starter_tools_sync`): monotonically synced the 6 Flight School starter tools (`scan`, `laserlevel1`, `abduct`, `dropcargo`, `healthupgrade1`, `energyupgrade1`) alongside tutorial flags from host to guests and prevented kept-hold restore on rejoin from stripping starter tools. (BUG-1570)
- **Tribe Rivals Full-Tribe Wipe Game Over, Recovery & 5-Minute PvP Shield** (`rivals.tribe_wipe_recovery`): blocked native `TRG_PRE_PopDestroyed` / `TRG_PRE_HutDestroyed` Game Over in Tribe Rivals, automatically respawned wiped player tribes (clearing stale `cTribe +0x2C8` chieftain knockout timers and placing 2 adults on the village surface with >= 15 food), kept Add Baby usable after wipes (and enforced a 10-food war-raid floor), and granted a 5-minute PvP immunity shield synced to guests with early anti-exploit drop if the shielded player attacks a rival. (BUG-1571)
- **Tribe Rivals & Together Polish** (`rivals.tribe_polish`): blocked Neutral/Allied/shielded rival food-mat stealing (`kFoodMatNoun 0x0629BAFE` / `CitizenAction 8` `RaidFood`) while keeping War raids working, clamped a guest's newly taken-over NPC tribe starting food to match the host instead of inheriting 100-154 NPC food, rebuilt held chieftain staff/tool bone attachments after `swap_tribe_species()`, hid F9 `Give` in Tribe/Civ Rivals, unlocked guest Add Baby (`TribeUI +0x3A3`) in Tribe Together as well, and added a throttled notice explaining the rival main hut's 10% inviolability floor. (BUG-1573)
- **Cell Knockout Visibility** (`cell.ko_visibility`): raised knocked-out cell opacity from `0.35` to `0.65` so knocked-out cells remain clearly visible against the tidepool background, and localized Cell KO/revive/respawn notices. (BUG-1574)

## [0.8.1.1] - 2026-11-25

Hotfix for premature stage transitions after a refused or cancelled stage-end attempt across Creature, Tribe, and Civilization stages.

### Fixed
- **Premature Stage Transition After Refused Stage-End Click** (`core.stage_end_flag_clear`): fixed a bug (reported in Creature `own progress` mode) where clicking "Advance to Tribal Stage" while waiting for a partner left Spore's native `cCreatureModeStrategy + 0xDE` transition flag stuck at `1`, causing the game to skip ahead into Tribe right after exiting any subsequent normal Creature Editor without waiting for partners or holding a vote; applied the same cleanup across Creature (`+0xDE`), Tribe (`cTribeUI + 0x28`), and Civilization (`GameCiv + 0x28`) whenever a stage-end request is refused, a stage-end vote is dropped, or an ordinary in-stage editor is opened. (BUG-1569)

## [0.8.1] - 2026-11-25

Independent evolution and full Rivals isolation update closing remaining shared/host-coupled progression, design, ability, drama, and editor behaviors across all stages.

### Added
- **Mid-Game Starting Evolutionary Path & Space Philosophy Picker** (`history.midgame_pick`, `session 1.5` `MSG_PLAYER_HISTORY` `K_PICK`): when joining a world started past Cell (Creature, Tribe, Civilization, or Space), guests can choose their own prior-stage consequence cards or pick any of the 10 native Spore Space philosophies (Warrior, Trader, Scientist, Shaman, Bard, Zealot, Diplomat, Ecologist, Knight, Wanderer) via `coop.history pick` or the compact "Starting Path (Mid-Game)" controls on the F9 Rivals tab, updating their own `cPlayer` cards and native `cEmpire +0x58` archetype without altering the host and persisting across rejoins. (BUG-1565)
- **Tribe Guest Consequence Abilities & Creature-to-Tribe Pack Pet Transfer** (`tribe.guest_consequence`, `rivals.tribe_pack_pets`): routed all 6 Tribe consequence abilities (Traps, Refreshing Storm, Flying Fish, Fire Bombs, Fireworks, Beastmaster) from guests to the host validated against each player's own Cell/Creature consequence cards and per-player cooldowns; in Tribe Rivals, each player's Creature-stage recruited pack species now transfer into real domesticated pets at their own village on `Creature -> Tribe`. (BUG-1564)
- **Civ Rivals Guaranteed Capital Specialty Conversion** (`rivals.civ_spec_convert`): when no free NPC nation matches a guest's Tribe consequence card specialty on Civ Rivals entry, the taken-over NPC nation and its capital city (`cCity::SetSpecialty`, `+0x29C`, `Civilization_RefreshUnlocks`) are automatically converted on both host and guest to match the player's Military, Economic, or Religious path, opening the matching vehicle editor in `civ_arrival`. (BUG-1563)

### Fixed
- **Rivals Designs Isolation & Space Jump Guard** (`rivals.designs_isolate`, `rivals.space_jump_ally`): stopped `designs.cpp` from overwriting rival guests' Tribe outfits or Civ/Space designs when the host edits their own creations, allowed guests to use their own Tribal Outfitter/editors cleanly in Rivals, and restricted Space `Jump to` (and squadron jump buttons) in Space Rivals to `Ally` players only so players cannot teleport straight into Neutral or War rival star systems. (BUG-1562)
- **Civ Rivals Guest Superweapon Crash & Budget Spend** (`rivals.civ_sw_spend`): fixed a host crash (`0xC0000005` at `0x00BF18CA` in `GetSuperweaponTool`) caused by uninitialized `mSuperweaponTools` (`+0x470`) on NPC `cCivilization` objects via RAII `SwToolsBorrow`, and validated/deducted guest superweapon costs directly from `mWealth` without NPC budget refills. (BUG-1563)
- **Rivals Drama Isolation & No Guest Reload on Host Creature Editor** (`rivals.drama_isolate`, `rivals.editor_no_reload`): isolated guest `Summon Flock` from the host's pack in Creature Rivals, stopped relaying host meteors and rain storms onto rivals, blocked unfair `creature_attack` raids on converted Tribe Rivals villages, stopped pausing rivals on host pauses/captions, and skipped redundant post-Creature-Editor `MSG_WORLD` reload shares in Creature Rivals so rival guests keep playing uninterrupted at their own nest with their own DNA while seeing the host's evolved species live. (BUG-1566)
- **Space Rivals Rejoin Fault Storm & Allied Jump Crash** (`rivals.space_relinquish_clean`, `space.null_empire_galaxy`, `space.empire_color_homestar`): `relinquish_host_home_now()` now cleanly drops the relinquished host home star/planet tech level from `5` to `1` (preserving `cCivData` for `space_allies`) and rebuilds `SpaceNearStars`, and added defensive null-empire guards for Galaxy-view `SpaceGameUI` (`0x0106CA9F`/`0x00FDC5FD`) and `cEmpire::UpdateAndGetColor` (`0x00BB0F22`) on unhomed empires. (BUG-1567)
- **Cell Rivals Extreme `wscale` Collision & Fluid Viewbox Overflow** (`cell.rivals_wscale_solo_safe`): clamped over-scaled rival puppets and skipped giant-puppet collision impulses during Cell Rivals `wscale` catch-up divergence, and sanitized Cell `ViewBoxes` before `0x00E59EE0` to prevent Spore's native float32 stack buffer overflow at `0x00E4E384`. (BUG-1568)

## [0.8.0.2] - 2026-11-25

Rivals mode quality-of-life improvements and community-reported co-op fixes from Discord and GitHub.

### Added
- **Rivals Per-Player Evolutionary Paths & Space Philosophies** (`rivals.own_history`): guests in Rivals mode now earn their own Tribe consequence cards (from allied vs conquered NPC tribes) and Civilization consequence cards (from their own city captures, conversions, buyouts, and starting nation specialty), prefer matching NPC nations on Civ takeover, and receive their own resulting Space philosophy/archetype (`cEmpire +0x58` and archetype tool) cleanly after Space Rivals homeworld emigration. (BUG-1557)
- **Automatic Rivals vs Together Default Settings Presets & Live Friendly Fire** (`rivals.settings_preset`): switching between `All rivals` and `All together` on the host now automatically applies mode-appropriate default settings (enabling `all.friendly_fire`, `civ.own_money`, full solo `all.dna_pace=off`, own creatures, and disabling co-op teamplay bonuses in Rivals; restoring Together defaults on switch-back while keeping lobby settings intact), and `all.friendly_fire` is now `Scope::Live` so the host can toggle it mid-game without returning to the main menu. (BUG-1558)

### Fixed
- **Space Tutorial Skip & Interstellar Drive Sync** (`space.tutorial_drive_sync`, GitHub #221): skipping or completing the Space tutorial on the host now monotonically syncs `cMissionManager` tutorial unlock flags (`+0x16/+0x17/+0x18`) and grants missing starter drives (`interstellardrive` / `interplanetarydrive`) to guests so they are no longer stuck inside the home star system. (BUG-1559)
- **Creature Pack Cap & Editor Leak** (`npc.pack_editor_cap`): prevented guest-recruited pack companions from leaking into the host's pack and UI after entering the Creature Editor or saving/reloading, preserved guest pack ownership across host species evolution, stripped transient guest members cleanly during saves, and added `posse_reconcile()` to keep `cPosseSimulator::mNumTransientPosseMembers` in sync (automatically repairing existing saves and strictly enforcing the 3-member host pack limit). (BUG-1560)
- **Creature & Tribe Guest Befriending** (`tribe.guest_social`, `social.guest_befriend`): fixed Tribal stage befriending for guests (including when the host gives all tribe members to Player 2) by allowing non-leader social orders (`0x27`), rebuilding the guest HUD instrument bar for synced racks, displaying the native `[TribeGameUI + 0x50]` social meter, and forwarding instrument keys `1`/`2`/`3` to the host's social session; in Creature stage, held engaged NPCs facing the guest during social games, always kept the host's own species allied (`relation = 6`) for own-species guests across evolutions, scored with the guest's own ability points plus pack bonus, and fixed repeat/target-switch clicks. (BUG-1561)

## [0.8.0.1] - 2026-11-25

Stability and real-gameplay patch release for Rivals mode and Shared Adventure Editor based on an independent v0.8.0 code audit and full 4-player Cell-to-Galactic-Core bot campaigns.

### Added
- **Rivals F9 Influence & Relations UI**: added clickable `Protect (20)`, `Smooth (25)`, and per-rival `Turn (30)` buttons with live NPC faction lists across Creature, Tribe, Civilization, and Space stages, clickable `Decline` buttons for incoming Ally/Peace offers, visible error feedback on rejected actions, and hid `Buy +25` in Cell stage where influence is not used. (BUG-1551, BUG-1553, BUG-1554, BUG-1555)
- **Diagnostic Tripwire**: added a one-shot per-object diagnostic log in `game::for_each_object` when a corrupted non-exe vtable is encountered (`BUG-0359` class). (BUG-1552)

### Fixed
- **Rivals Core**: host editor round-trips no longer wipe stage Race progress, catch-up timers, or Influence state; fixed `rivals.state` persistence across session restarts, early saves, and switching back to `All together` (and migrated Chronicle history to stable player keys); removed duplicate Rivals chat notices and guest bounce-back; made `report_stage_complete` idempotent so Chronicle stage-win points and notices never repeat; enforced alliance checks and stage callback rejection on `Protect`; fixed 3-4 player disconnect race completion; guarded out-of-bounds player indices in `coop.rivals chronicle add` and `ui_rows`; fixed lobby `vote_mode_btn` overlap, `Tribe -> Civilization` mode-toggle vote detection, and Cell Rivals early-exit hold during catch-up/draft. (BUG-1551)
- **Tribe Crash Guard & Cell Rivals**: gated `modes::rts_anchor` strictly by `kTribe` vs `kCiv` so a null `mPlayerTribe` on Tribe entry never falls through into `GetPlayerCivilization` (`0xC0000005` in `Sim_GameData_Filter`); prevented Cell Rivals from stealing Creature draft payouts via stage-tagged `take_pending_draft_payout_for`; unlocked host Cell->Creature advance after guest-won catch-up and draft finish; applied `BUG-1538` spent-DNA clamp to Cell Rivals food rollback; improved 3-4 player Cell draft filtering and poison cloud owner attribution/meat drops; switched lagging Cell Rivals guests to local pool food during extreme `wscale` catch-up divergence. (BUG-1552)
- **Creature Rivals**: fixed `GetRelationship` enum inversion (`1` = scared, `2`/`5` = hostile; stopped falsely marking aggressive predators with relation `5` as extinct); fixed War PvP hover/collision (`puppets.cpp`), disabled co-op pack bonuses in Rivals (`settings_core.h`), enabled War family combat in both directions (`npc.cpp`), isolated guest pack recruitment and `impressed` tracking per player (`social.cpp`), re-enabled partner edge arrows (`find.cpp`), wired automatic Tribe transition after catch-up and draft end, and throttled `host_assign_nests` scans. (BUG-1553)
- **Tribe Rivals**: bypassed `ff_try_order` in Rivals so guests can attack host tribe members at War; routed guest tool/hut purchases to the sender's own tribe and food budget; stopped `wsync` from overwriting guest hut level, pop cap, and goal bar (and guarded `s_nest` in Creature Rivals); synced player-vs-player War/Ally relations into `cRelationshipManager`, showed rival member/chief tags and arrows, disabled co-op epics in Rivals, delivered Creature draft payouts as Tribe food, and automatically formed additional NPC tribes on fresh planets so 3-4 players each receive a village with at least 2 free NPC tribes remaining. (BUG-1554)
- **Civilization & Space Rivals**: fixed the 1 s Civ NPC diplomacy tick to read back native diplomacy changes instead of overwriting them; fixed guest Civ purchases deducting `mWealth` directly instead of calling `SpendMoney` on an `mIsPlayer == 0` civ; delivered Tribe->Civ and Civ->Space draft payouts; fixed Space Rivals natural `Civ -> Space` post-liftoff stranding and automatic Civ city-count handoff for players 1-3; sanitized unvisited `FillPlanetDataForTechLevel` `(0, 0, 0)` `cCityData` positions on emigrated homeworlds to prevent `0x00BBD808` (`PlanetRecord_EcoLevel+0x858`) `NaN` fault storms on landing; scaled Space influence buy costs and synced the Space page Rivals toggle with `rivals::config()`. (BUG-1555)
- **Shared Adventure Editor**: broadcast host session resets on Save and Play-test so guests cleanly re-sync instead of permanently dropping ops; released drag leases promptly on commit/settle; snapped back rejected guest transforms on `K_OP_REJECT` and `LEASE_DENY`; restricted Undo/Redo interception to synced ops so native `Ctrl+Z` still works for terrain, goals, and properties. (BUG-1556)
- **Security & Tooling**: rejected wrong-password `HELLO` packets before existing-peer eviction (`net/session.cpp`), validated `std::isfinite` on incoming `K_UFO` poses (`player_rules.cpp`), and fixed `tools/lab.py lanes` and `coop_ui_golden.py` store cleanup. (BUG-1551)

## [0.8.0] - 2026-11-25

Major feature release introducing **Rivals mode** across all five Spore stages (Cell, Creature, Tribe, Civilization, and Space), **Shared Adventure Editor** for co-op Galactic Adventures creation, optional session passwords, recent servers, Spore-style tooltips, Cell warm reconnect, and Tribe bug fixes. Thanks to the `SporeCoopNVST`, `SporeCoop-Lineages`, and `SporeCoopGA` community forks for design ideas and reverse-engineering notes referenced in this release.

### Added
- **Rivals Shared Systems** (`rivals.core`, `MSG_RIVALS 80`, `MSG_RIVALS_FACTION 81`): per-stage Together / Rivals mode table with `All together`, `All rivals`, and `Custom` presets, configurable catch-up timer, draft picks, and `Near / Middle / Far` base distance; unified 4x4 player diplomacy (Neutral, Ally, War) with alliance/peace proposals and a 60 s war countdown when breaking an alliance; influence economy (earned from deeds, bought at a rising price, spent on Turn Against, 10-minute Protect, and Smooth Over); dedicated F9 **Rivals / Race** page with live per-player progress, stage-end winner draft with escalating next-stage payouts, Chronicle campaign scoring, per-world persistence, and transition-vote mode preview. (BUG-0794)
- **Cell Rivals** (`rivals.cell`): per-player evolution bars and DNA in one shared tide pool (physical food remains first-come-first-served), war-gated Cell PvP bites dropping physical meat chunks on kill (Symbiosis knockout/revive disabled in Rivals), first-to-full-bar stage win with catch-up timer, and Cell part draft unlocking copied parts natively for runners-up. (BUG-1546)
- **Creature Rivals** (`rivals.creature`): own nest and family herd takeover per player by configured base distance, guest perspective swap to its own nest/herd, isolated DNA/brain level/parts, per-player wild species relationship tables (extinction remains shared) with Creature influence actions, war-gated creature/family PvP with inviolable home nest protection, and brain-level stage win with Creature part draft. (BUG-1547)
- **Tribe Rivals** (`rivals.tribe`): NPC `cTribe` takeover per player with planner AI disabled and species swapped, guest perspective swap to its own tribe (`SetPlayerTribe`) with independent food/huts/tools, per-player NPC tribe relations and Tribe influence, war member PvP and extra-hut raids with inviolable main village protection, alliance food/tool gifts, and >50% subjugated NPC tribes stage win with Tribe tool draft. (BUG-1548)
- **Civilization Rivals** (`rivals.civ`): NPC `cCivilization` takeover per player by base distance with AI disabled and guest species applied, guest perspective swap to its own nation with independent money/cities/vehicles, per-player NPC nation relations and Civ influence, war vehicle PvP and ordinary city capture with inviolable capital protection (blocking capture, conversion, buyout, and targeted/global superweapons), alliance money/spice gifts and trade income, and >50% NPC cities stage win with Civ design draft. (BUG-1549)
- **Space Rivals** (`rivals.space`): guest homeworld emigration to a nearby similar planet with matching cities and an EN/RU emigration notice while the host keeps the original home planet, mutual rival empire mirrors that persist across rejoin, unified 4x4 diplomacy and per-player NPC empire relations with Space influence, inviolable player homeworlds blocking Planet Buster and system capture, live Space Race stats including distance to the galaxy core, and Chronicle galaxy core finale bonus with overall winner summary. (BUG-1550)
- **Shared Adventure Editor** (`adventure.shared_editor`, `MSG_ADV_EDITOR 82`): host plus up to 3 guests collaboratively edit a Galactic Adventures draft with chunked snapshot sync, live marker create/clone/move/rotate/scale/delete, acts and captain asset sync, renewable per-marker editing leases, 10 Hz live drag preview, and per-player Undo/Redo stacks. (BUG-0863)
- **Lobby QoL**: optional session password authentication (`session.password`, `CAP_JOIN_PROOF` SHA-256 connection-bound proof, LAN `[Locked]` indicator, native password masking, redacted from logs/reports), persistent recent servers list in `coop.ini` (`ui.recent_servers`), and native Spore-style hover tooltips on co-op window buttons after 0.8 s rest in English and Russian (`ui.tooltips`). (BUG-0867, BUG-0874)
- **Cell Warm Reconnect** (`cell.warm_reconnect`, `CAP_RESUME_WORLD`): reconnecting to an unchanged Cell tide pool reuses the guest's existing Cell save slot without resending the full world transfer, automatically falling back to a full transfer after any host save or world change. (BUG-0869)

### Fixed
- Tribe: co-op epics now skip domesticated pets and friendly species near the village and enforce hostility toward the player tribe (`tribe.epic_hostile`). (BUG-1542)
- Tribe: guests in the Tribe stage now see the host's visiting drama UFO spaceship (`tribe.ufo_mirror`). (BUG-1543)

## [0.7.99.1] - 2026-11-24

### Added
- Installer: added a **Version to install** dropdown to `SporeCoopSetup.exe` (and `/version:<ver>` in silent mode) so players can install or roll back to any recent release (fetching from GitHub's release list with an automatic `releases.atom` fallback on API rate limits). (BUG-1545)

### Fixed
- Space: entering a star system containing a tech-5 planet whose star has no empire no longer crashes in `cEmpire::IsContactedByPlayer` (`0x00C30A70`) or triggers a fault storm in `SpaceGameUI::Update` (`0x0107453A`) (`space.null_empire_contact`, GitHub #222). (BUG-1544)

## [0.7.99] - 2026-11-24

Final pre-0.8 release bringing co-op Galactic Adventures, display and camera quality-of-life improvements, Creature editor depth handle, persistent shared creations library, extended friendly fire, guest pack recruitment, and stage sync fixes. Thanks to the `SporeCoop-Lineages` and `SporeCoopGA` community forks for design ideas and reverse-engineering notes referenced in this release.

### Added
- Galactic Adventures: co-op shared run journal (`adventure.shared`, on by default) syncing goals, acts, and mission completion/failure across players, host-authoritative scenario creatures and enemies (`adventure.host_actors`, `adventure.hit_forward`, `adventure.guest_extras`, `adventure.body_side`) with guest hit forwarding and host death mirroring, plus per-captain puppet scale (`adventure.captain_scale`). (BUG-0793, BUG-1474)
- Display & Camera QoL: local 1-360 FPS waitable-timer cap (`kit.frametarget`), borderless windowed mode (`kit.borderless`), and local Display settings in the Co-op Settings UI (`ui.display_settings`); wider third-person field of view via `Ctrl+Scroll` in Creature and Adventure stages (`camera.fov`) with wide-lens picking ray alignment (`camera.fov_pick`). (BUG-0865, BUG-0866)
- Creature Editor: depth handle (`editor.depth`, `editor.depth_cube`) for pushing non-spine details and weapons along their outward skin normal with X-mirrored twin support and full Undo/Save history integration. (BUG-0871)
- Creations: persistent shared creations library (`creations.shared_library`) synced automatically over `creations 1.3`, imported into Sporepedia under its own Shared Creations tab while staying out of My Creations (`creations.library_my_filter`), persisted offline across sessions, with failed-import retry (`creations.library_retry`). (BUG-0873)
- Friendly Fire: extended `all.friendly_fire` to Cell (`cell.friendly_fire`), Tribe (`tribe.friendly_fire`), and Civilization (`civ.friendly_fire`) stages alongside Creature. (BUG-0899)
- Creature: guests can now recruit allied or kin creatures into their pack (`social.guest_recruit`) with brain-level capacity enforcement, dismiss sync, and leave cleanup. (BUG-1256)
- Civilization: standing city citizens on guests now play the host citizens' gestures instead of staying in plain idle (`civ.citizen_gesture`). (BUG-1231)
- UI: "Report a problem" and `/bug` screenshots now temporarily hide the co-op lobby window for one clean rendered frame so the dialog does not obscure the captured game scene (`ui.report_shot_hide`). (BUG-1541)

### Fixed
- Cell: kept `WorldScaleStep` recentering anchored at the origin past 1000 m in co-op so host and guest coordinate frames stay aligned across level-up rescales (`cell.rescale_origin`). (BUG-1394)
- Creature: guests wiping a hostile nest undiscovered by the host now materialize the host species relation and award the full extinction goal DNA (`social.undiscovered_rel`). (BUG-1540)
- Creature: remade nest proxies on guests now snap cleanly when the host re-places a standing NPC over 3 m in one step (`npc.creature_replace_snap`). (BUG-1388)
- Tribe: rebound the chief's staff hold modifier onto the live main animation track (`tribe.hold_track`) and synced member hand side (`tribe.hand_side`). (BUG-1347, BUG-1458)
- Civilization: synced city decorations (trees, fountains, braziers) between host and guests (`civ.city_ornament`), upgraded moving vehicle kinematics to 20 Hz with a burst-loss lead window (`civ.veh_burst`), and opened the guest's own spaceship editor after the Civ-to-Space vote (`civ.guest_ship_editor`). (BUG-1456, BUG-0438, BUG-1531)
- Space: refined running colony citizen lead extrapolation with latency compensation and a bounded horizon (`space.citizen_lead`). (BUG-1404)
- Testing: recovered stuck host camera view in `campaign_tribe_noclick` driver. (BUG-1535)

## [0.7.17.1] - 2026-11-24

### Fixed
- Cell, Creature: lingering Cell Swarm particle effects no longer sample the freed Cell fluid/particle pool after leaving Cell (fixes host crash at `0x00E4E454` right after evolving from Cell to Creature). (BUG-1536)
- Creature: queued world loads now wait while the game window is minimized or the D3D9 graphics device is lost/resetting so terrain heightmaps do not generate mid-reset, and `sync-check` now logs a warning when host and guest Creature terrain heights diverge by 1 m or more. (BUG-1537)
- Cell: concurrent editor spends (in shared or own-wallet DNA mode) and food rollbacks no longer drive Cell DNA negative, while still preserving extra DNA from selling starting parts. (BUG-1538)
- Space: when an allied partner colonizes the target planet or finishes the initial colonize-planet tutorial mission, the remaining players' colonize mission now advances automatically without having to destroy the partner's colony. (BUG-1539)

## [0.7.17] - 2026-11-24

Thanks to IltonBJSilva, whose fork PRs #205, #207, #209, #210, #211, #214 and #217 contributed ideas and
reverse-engineering notes for this release.

### Added
- Cell, Creature: own progress mode (`all.shared_dna`: `own progress`, alongside `own wallet` and `shared`): each
  player earns its own DNA and fills its own evolution bar, and the stage moves on once every player's bar is full
  and the vote agrees (idea from PR #209). (BUG-1469)
- Own stage history per player: consequence cards, trait progress (kills and social wins credited to the player who
  earned them rather than only the host), and Space archetype are each player's own (ideas from PRs #207 and #217).
  (BUG-1470, BUG-1471)
- Creature: partner revive (`creature.revive`): a lethal hit not caught by pack rescue downs a creature for 60 s so a
  partner can revive it nearby; on timeout the downed player pays its own DNA cost (idea from PR #214). (BUG-1472)
- Civ: optional separate money per player (`civ.own_money`), splitting starting funds and city income across players
  (idea and RE from PR #205). (BUG-1468)
- Difficulty scaling for 3-4 players (`all.party_difficulty`): scales NPC challenge (`100 %`, `125 %`, `150 %`,
  `200 %`, or `auto`) for larger parties. (BUG-1473)
- Cell: players' saved My Creations cells can appear as wild Cell NPC species (`cell.lineage_cells`, off by default,
  with per-guest consent in the co-op window; idea and RE from PR #211). (BUG-1477)
- Cell: a guest without saved cells gets the three diet premades in the "My cell" picker (idea from PR #210). (BUG-1476)
- Space, Adventure: guests play their own captain species in Space (idea from PR #217), and partner puppets in
  Adventures now show each partner's own captain instead of a copy of the local captain. (BUG-1475, BUG-1262)
- Space: when guests fly together in a star system without the host, a guest fleet leader drives that system's NPC
  ships so every player there sees the same fleet. (BUG-1288)
- Creature: a partner's name tag now shows its current health. (BUG-1526)

### Fixed
- Cell: a guest's own Cell world pool now populates tiles that were created while mirroring the host instead of
  dropping near zero (BUG-1408); a guest's bite on a multi-bite plant shrinks the plant on the host too (BUG-1514);
  a guest's own poison clouds no longer hurt it with friendly fire or Rivals on (BUG-1513); breaking NPCs no longer
  drop loot twice (BUG-1511); partner distance uses the drawn scale during level-up rescales (BUG-1512); starved
  shadow tiles no longer stay empty with 3-4 players (BUG-1510); world-scale tile flush no longer hands partner tiles
  over mid-rescale (BUG-1509); partners' poison clouds are no longer suppressed while the host is knocked out
  (BUG-1508); a guest playing another Cell world no longer sends its editor spend or mate to the host (BUG-1507);
  leaving Cell to load the host's Creature world no longer crashes in the galaxy menu sim reset (BUG-1436).
- Creature: a guest's kills and impressions while the host is away now stay counted and replay on the host when it
  returns (BUG-1527); dug or removed bones now fade out on the other game too instead of staying as unclickable ghost
  bones (BUG-1261); a guest's own creature is pre-baked before swapping so it no longer appears plain green for 2 s
  (BUG-1237); walked NPC proxies no longer fall into standing idle at 30 fps (BUG-1360) or drift after a caption thaw
  (BUG-1234); the host's social sing animation plays on its puppet on the guest (BUG-1244); a guest's social meter
  stays up briefly on win before hiding (BUG-1515); `creature.mode host` keeps stage-end and vote checks before
  opening the host's editor (BUG-1503); a guest's owed DNA spend stays bound to its Creature world (BUG-1506); pool-3
  one-shot effects still relay to other guests when the host has no puppet of the sender (BUG-1517); mirror FX stop
  messages are no longer dropped by the rate limit (BUG-1516).
- Tribe: bounded catch-up for member mirrors on laggy connections (BUG-1235); a village a guest conquers while the
  host is away counts toward the stage goal (BUG-1492); a guest's member mirror no longer hangs in the air when host
  snapshots stop (BUG-1493); a guest's gather order no longer goes to an empty tree (BUG-1494); a guest in another
  Tribe world is no longer paused by the host's game-over caption or music (BUG-1495); host music themes stop cleanly
  when the session ends (BUG-1496); post-save restoration checks that taken entries are still alive (BUG-1522); host
  Tribe ground reload resets cleanly after a mid-transfer leave or failed share (BUG-1505).
- Civ: passive city income ticks no longer spam "earned money (shared)" notifications every 6 s (BUG-1236); guest NPC
  nations keep the host's synced money while the host's world stands on a capture caption (BUG-1461); guest income and
  purchase hooks now respect local play in another world (BUG-1478); city specialty answers are no longer lost on the
  guest (BUG-1479); held `CMD_SPACE_BUILD` orders apply after a host editor or load (BUG-1480); local building
  candidates waiting for a design answer are no longer swept as orphans (BUG-1481).
- Space: a guest in the host's world receives the host's captain item list so the captain screen shows proper item
  limits (BUG-1279); Space Rivals `coop.store adopt` delivers the adopted budget to the player (BUG-1482); a guest
  playing its own Space save keeps its own money untouched by Rivals traffic (BUG-1483) and kept colony restores
  (BUG-1488); restoring an ally star rebuilds the near list cleanly (BUG-1484); Space trade payments wait for their
  world (BUG-1485) and over-limit offers return promptly (BUG-1491); co-op contracts target only host empire colonies
  (BUG-1486); no false raid notices for own-star mirrors (BUG-1487); non-finite terraforming values from peers are
  rejected (BUG-1489); disabled ships can no longer jump away (BUG-1490).
- UI, Net, Saves & Diagnostics: widened settings value buttons so multi-word values (`own wallet`, `own progress`) fit
  on one line; give and jump buttons no longer overlap creation labels with long partner names (BUG-1518); "Report a
  problem" in exclusive full screen no longer opens Explorer and minimizes Spore (BUG-1528); stops while minimized or
  unfocused are no longer logged as hitches or counted in min fps (BUG-1529); peer names from an earlier session no
  longer persist into the next hosted session (BUG-1519); crash report zips no longer collide within one second
  (BUG-1521); SporeKit off-stack checks run for repeated fault sites too (BUG-1520); fixed peer version pointer
  lifetime (BUG-1497), puppet liveness checks in roar/carry/flock relays (BUG-1501), paint byte-run substitution
  (BUG-1504), rejoin slot token scoping by host and name (BUG-1498), store saves opening the world before feature
  collection (BUG-1499), `coop.store adopt` for Tribe/Civ world-record-only owners (BUG-1500), settings staying locked
  during host editor or load (BUG-1502), and firing `kPlayerJoin`/`kPlayerLeave` lifecycle hooks (BUG-1533).

### Development
- Lab tests and key frames stabilized for 0.7.17 (`BUG-1358`, `BUG-1410`, `BUG-1448`, `BUG-1452`, `BUG-1454`,
  `BUG-1459`, `BUG-1466`, `BUG-1467`, `BUG-1530`, `BUG-1534`); full release check on `rel/0.7.17` passed `smoke`
  (14/14), `nightly` (1167/1167 after targeted reruns), `campaign_short --repeat 3` (3/3), and `fixcheck` (376
  confirmed, 0 contradicted).

## [0.7.16.1] - 2026-11-23

Thanks to IltonBJSilva, whose fork PRs #208, #212 and #216 found three of these bugs and whose notes gave twelve
game addresses.

### Fixed
- Civ: selling back a building a guest placed in its city planner before closing it now refunds the guest's money
  correctly. (BUG-1532)
- A guest no longer drops out of the session when the host's editor takes more than 30 s to load on a slow PC; the
  guest now waits up to 2 minutes for a host in an editor or a load (ported from PR #216). (BUG-1419)
- A guest whose game hangs for 30 s, for example while its own editor loads, no longer holds up the host's vote: the
  host removes it from the session and tells it why, and it can join again. A guest dropped by the 30 s timeout is
  told as soon as its game runs again. (BUG-1420)
- A guest that has not landed in the Creature stage yet when the first Creature editor's vote ends still gets its own
  Creature editor once its creature is there. (BUG-1421)
- DNA a guest earns while the host is in its editor is no longer lost when the guest opens its own editor before the
  host is back. (BUG-1422)
- Leaving a world for the galaxy menu no longer stalls for seconds while the world is torn down (a guest could time out
  at a rejoin). Found and first fixed by IltonBJSilva in their fork (PR #212). (BUG-1427)
- A save made from the pause menu right after one of the mod's saves (a guest joining, an autosave) is no longer lost:
  it is made a moment later. (BUG-1413)
- The host's saved player data is no longer lost when another program (a sync or backup tool, an antivirus) briefly
  holds its store files. (BUG-1424)
- A My Creations file larger than 256 MB no longer crashes the game; own creations are switched off with a log line
  instead. (BUG-1423)
- install.bat no longer puts SporeCoop's loader in place of a missing steam_api_orig.dll (the game would not start),
  and it says so when a copy fails. (BUG-1425)
- The Creature HUD portrait now follows the creature you play on Windows too (PR #208). (BUG-1426)
- Cell: a guest's food bar no longer dips for a moment after a meal. (BUG-1431)
- Cell: the copy of a partner's mate can no longer be bitten, eaten or killed in the host's game (it gave free meat
  again and again). (BUG-1432)
- Cell: food a guest ate while the host was away still reaches the party when the guest opens its own cell editor
  first. (BUG-1433)
- Creature: a guest's hit on an animal the host's game had just removed no longer reaches the removed creature (a rare
  host crash). (BUG-1428)
- Tribe: who owns which tribe member is kept when the host loads its world again, when a player joins and after an
  adopt. (BUG-1429)
- Tribe: after the host loads its world again, a player whose members were all claimed by others still gets its share.
  (BUG-1430)
- Civ: until a guest moved the mouse over its game, the citizens of the city it looked at walked elsewhere than on the
  host's screen (the host took the guest to be at the host's capital); now the guest is where its camera looks.
  (BUG-1457)
- Civ: a guest's game no longer puts back a vehicle the host removed while the guest was saving (a rare crash after a
  save). (BUG-1416)
- Civ: a building a guest drops on a taken plot in its city planner no longer appears for free in the host's game.
  (BUG-1417)
- Civ: a player who joins a host that played alone gets a city of its own again; the host keeps the cities it bought,
  captured or was given. (BUG-1418)
- Space Rivals: switching back to Allies while a guest is in an editor or an adventure no longer gives the host its own
  money a second time. (BUG-1414)
- Space: gift spice, mission and contract reward tools and Steve's gift that reach a player who just rejoined are no
  longer lost while its own cargo hold comes back; a partner reaching the galactic core no longer gives the Staff of
  Life in a guest's own Space save. (BUG-1415)
- Joining: the host no longer sends its world to a guest again and again (about every 50 s): a guest that passes
  through the galaxy menu to load the world it was just sent is no longer taken for one that left to the main menu.
  (BUG-1435)
- Co-op copies of another player's world: a copy in which you saved your own progress (for example after the host
  left and you played on alone, or after a role swap) is now yours: the next share no longer replaces or moves it, and
  a write into it moves the old copy to Games-sporecoop-backup instead of deleting it. A host that starts from a co-op
  copy of another player's world is told whose copy it is and which planet it was made for. (BUG-1434)
- Tribe: a guest's copy of a tribe member that died no longer walks on after its death, and a member left without its
  tribe no longer makes the guest's game fault when its way is blocked. (BUG-1460)
- Tribe: on a laggy connection a guest's copy of a tribe member that started to walk late catches up with the host's
  member again instead of trailing it by a few metres for a second. (BUG-1451)
- Tribe: the host's chief (the tribe's leader with the staff) no longer becomes a guest's member when a guest rejoins
  or joins with no members of its own. (BUG-1450)

## [0.7.16] - 2026-11-23

Thanks to @PandizeLive, whose SporeCoop Lineages fork (PR #196) gave ideas and reverse-engineering notes for this version.
[SporeCoop Lineages](https://github.com/PandizeLive/SporeCoop-Lineages) is their own co-op campaign in which every player
evolves a separate species in one shared world, from the tide pool to the galaxy. Its author says it is still pretty
unstable for now. A Lineages game and a SporeCoop game cannot join each other: every player needs the same mod.

### Development
- The release check: on the release commit every test of the smoke, full and multi suites passed except two:
  tribe_walk_player (a guest's copy of a tribe member can still slide about a metre in one frame after a lag; open in
  BUG-1235, see the known issues) and the new space_planet_runners, which has not measured running citizens yet
  (BUG-1454).
- Lab tests: a test's save is asked again while the mod refuses it for now and only a save the game wrote counts; the
  tribe game-over tests knock the tribe out one member at a time (BUG-1397, BUG-1398, BUG-1399).
- Lab: a test is run again as "the game did not start" only when the harness says so; a fix switch whose description
  said "did not start" made a twin's failures run again until one passed (BUG-1379). Lab tests of the Tribe and Civ
  stages corrected (BUG-1372, BUG-1373, BUG-1374, BUG-1377).
- The guest's own editors of this version, fixed after their first lab run before any release: the Tribal Outfitter
  for a guest's own creature now closes with Done and its outfit reaches the guest's members (BUG-1308, BUG-1316), and
  a guest's own City Hall and vehicle editors at its Civilization arrival open (the guest did not know the host's
  build) and leave its game running (BUG-1306, BUG-1323); their end no longer faults in the game's leftover Tribe
  code when the guest came into the host's Civilization world later (BUG-1329).
- Lab: the faults of a game a test kills and starts again now count for the test, and its log is kept (BUG-1329).
- Lab: a 4-game test that waits for memory for 5 minutes now goes first: no other test starts until it fits, so the
  campaigns no longer wait hours behind the 2-game tests of the other lanes (BUG-1332).
- The species line (BUG-1270): every player's own species per stage (tribe and Civ outfits, Civ designs) is kept by
  the mod, sent to every game and kept by the host between sessions; the base for every player's own look in Tribe and
  Civilization (no visible change by itself).
- A lab test takes a guest's own creature through Creature -> Tribe -> Civilization with the real stage changes and
  checks its look in every stage on both games (BUG-1277).
- Saves: no key of a guest's own species reaches the host's saved game through any object the game writes (tribe
  members, citizens, herds and wild animals of that species, the game's event log): the save names the world's species
  there instead (BUG-1315). `coop.tribe ai` shows the food a member carries again (BUG-1317).
- Lab: a test that starts a game again now waits until the switches of its FAIL twin are really off in that game
  (BUG-1314).
- Lab: the save checks of the own-species tests read the saved game's records instead of its raw bytes: a guest's
  new creation can share its number with one of the host's own saved resources when both games start in the same
  second, which looked like a guest key in the host's save (BUG-1326).
- The lab's sync checks know own DNA per player: each guest's DNA is compared with the host's record of its own DNA
  and the evolution bar with the party's (BUG-1310); a guest no longer gets the host's DNA for a moment when the host
  leaves its editor (BUG-1311).
- Lab: a test that restarts the guest's game more than once no longer takes the host's game of the same lane along:
  every game of a lane now runs in the process namespace of the lane's Wine server (BUG-1327).
- Lab: the campaigns wait for and finish a guest's own City Hall and vehicle editors after its arrival in
  Civilization in any phase (they had been driven as the spaceship editor and counted as a stage desync, BUG-1351);
  civ_own_arrival, civ_guest_creature and tribe_mirror_hold no longer fail on their own setup (BUG-1343, BUG-1344,
  BUG-1349).
- Lab: `coop.pool near <x> <y> <r>` (the cells drawn at a place) answers again; the slow-link test's cell list is now
  `coop.pool nearkeys` (BUG-1330). The Cell kin test parts the players again when the guest was knocked out alone in
  its new area and came back next to the host (BUG-1334).
- Lab: fixes of tests from the 0.7.16 final check: cell_ko_food, the cell attack tests, space_puppet's landing, and a
  cold start that waits for the lane's console ports (BUG-1354, BUG-1355, BUG-1356, BUG-1359).
- Lab: the extra guests of 3- and 4-player tests start without the hold records, settings and per-player store an
  earlier test left in their profiles (BUG-1405); defer_identity hunts for the reused block as BUG-1099 found it
  works (BUG-1406).
- Lab: fixes of the Cell tests from the second 0.7.16 final check (cell_sync, cell_away_editor, cell_spin,
  cell_new_game, cell_far_guest's new game, evo_screens_cell_eggs_lowfps) and of the monitor's hp gate after a guest's
  reload (BUG-1381, BUG-1382, BUG-1383, BUG-1384, BUG-1385, BUG-1386, BUG-1387).

### Added
- Creature: when a partner goes into an editor of its own (its mating evolution, Evolve now, or later at the nest),
  you no longer see its creature vanish: it is wrapped in the game's own cocoon where it stood and waits there while
  the partner edits, then bursts out of the cocoon wearing its new look. The cocoon comes from the Lineages fork by
  PandizeLive (BUG-1303).
- Cell and Creature: every player now has its own DNA. Everything the party earns (anybody's kill, friend, meal or
  goal card) still raises everybody's DNA by the same amount and the evolution bar stays the party's, but what you
  spend in your editor comes off your own DNA only, so partners no longer spend each other's DNA. A guest's DNA is kept
  by the host and comes back after a reload, a reconnect and the next session; the host's saved game holds only the
  host's own DNA. The host can switch back to one shared pool with the new session setting "Shared DNA" (All stages).
  A partner on SporeCoop 0.7.15 keeps playing the shared pool with the host (BUG-1291). The model and the "set the
  budget, then move the bar" order come from the Lineages fork by PandizeLive.
- Cell: the wild cells of the players' own kind now swim near each player in that player's own design: near the
  second player you meet its cell's kin, near the host the host's, and a mix where you swim together; before, all of
  them were copies of the host's cell (BUG-1257).
- Civilization: in the normal co-op mode (own creatures) a guest's vehicles and the buildings of its cities are drawn
  from the guest's own vehicle and building designs on every player's screen, with the stats of those designs; a
  vehicle given to another player takes that player's design, also a kind of vehicle the host has not designed yet.
  The host's saved game keeps the host's designs only (BUG-1274).
- Tribe: the members of your tribe that are yours now look like your own creature (the one you play in the Creature
  stage), on your screen and on your partners'; the host's members keep the tribe's species. A member given to
  another player takes that player's creature, and a member whose player left goes back to the tribe's species. The
  host's saved game keeps the tribe's species for every member; your look comes back when you play together again
  (BUG-1271).
- Civilization: the citizens walking in a city a guest owns (captured, given or dealt to it) are that guest's own
  species, in its own colours (not plain white), on every player's screen; the shared capital keeps the species of the
  player who founded it. With "everybody plays the host's creature" (F5) every city stays the host's species, as before
  (BUG-1273, BUG-1321).
- Tribe: a guest can now dress its own tribe members: the edit badge on the tribe's card in the hut's planner opens
  the Tribal Outfitter for the guest's own creature, and after Done the guest's members wear the new outfit on every
  player's screen while the host's members keep the host's look. Before, a guest's outfitter was refused. With
  "everybody plays the host's creature" (F5) only the host changes the tribe's outfit, as before (BUG-1272).
- Civilization: a guest's own building and vehicle editors, its Civ outfitter and its Sporepedia picks in the city
  planner work again in the normal co-op mode (own creatures): what the guest makes becomes its own design, shown on
  its cities, its vehicles and its citizens on every player's screen, while the shared civilization and the host's
  designs stay as they were; before, the guest's editors were refused. With "everybody plays the host's creature" (F5)
  they are refused as before (BUG-1275).
- Tribe -> Civilization: in the normal co-op mode (own creatures) a guest now makes its own City Hall and its own first
  vehicle too: when it has arrived in the Civilization stage its own City Hall editor opens, then its vehicle editor
  (the red cross keeps the civilization's). Its cities' City Halls and the vehicles it buys show them on every
  player's screen; the host plays on meanwhile and the civilization's designs stay the host's (BUG-1276).
- Tribe and Civilization: a guest that has no creature of its own in this world (it joined in Tribe or Civilization,
  or the host loaded a planet it never played) now sees "My creature: < >" in the co-op window and can pick one of its
  own creatures there; its tribe members or the citizens of its cities then wear it on every player's screen. Before,
  it played the host's species with no way to change it. A creature picked in the galaxy menu before joining now holds
  in the host's world too (BUG-1289).
- Civilization: a guest that joins after the end of Tribe (or comes back after it) now also gets its own City Hall and
  first vehicle editors once it has arrived, once per world; before, only a guest that was there at the end of Tribe
  got them (BUG-1290).

### Fixed
- Civilization: a guest that plays the host's species and has creatures of its own sees "My creature: ... < >" and
  under it "My role: ... < >" in the co-op window again, so it can pick a civilization role and keep the host's
  species; each row's arrows change only its own choice. Before, the creature row took the role row's place
  (BUG-1403).
- Creature: when the host's creature dies, every player's evolution bar loses the same part of a point as the host's;
  a guest's bar stayed up to almost a point ahead of the party's until the next DNA gain (BUG-1393).
- Tribe: the host's game could fault (and crash) right after a new village appeared on a planet whose list of
  species for new villages was used up (BUG-1392).
- Creature: after the host confirms its evolution caption, the guest sees the host's family where the host's game put
  it at once, instead of watching it creep there for about a minute (BUG-1376).
- Saves: a save asked for right after another one (a player joining right after an autosave or a Save) is no longer
  lost: the game ignored it while its last save was finishing and the mod took it as made; it now waits a moment and
  saves (BUG-1365).
- Cell -> Creature: the party evolves together again in the first Creature editor. The host's editor waits again (up
  to the vote's time) for a guest that is on its way to the Creature stage over a normal connection, as in 0.7.15:
  both editors open together. Before, the host's editor opened at once and the guest got its own editor later, alone,
  after its arrival. A guest on a slow connection is still not waited for (the host's screen stayed black meanwhile),
  nor one in its own editor (BUG-1336).
- Cell: after the host changes its own cell, no wild cells of the cell it played before swim around any more. A guest
  without a cell of its own takes the host's new one, but the host's rebuilt level had already made wild copies of the
  old one next to that guest (BUG-1333).
- Cell: a guest on a slow connection (or a host with a slow upload) now sees the host's cells all around its own cell.
  Before, on a link of about 512 kbit/s the guest kept only about a quarter of them, spread over the pool, and the
  others vanished a second after they came: mostly empty water around it. The host now sends each guest the cells
  nearest to it first and no faster than that guest's link carries (BUG-1309).
- Creature: a guest's own mating at the nest now leads to its evolution editor. Before, after the mating call and the
  click on the mate the guest's creature walked up to it and then waited there for good, because its mate is one of the
  host's creatures and never answered on the guest's game. Found by the Lineages fork by PandizeLive (BUG-1305).
- Cell: when your partner's cell zaps with its electric part, your screen no longer fills with a trail of giant white
  rings around its cell (BUG-1266).
- Cell -> Creature: while the players vote to move on to the Creature stage, the host now sees its Cell world behind
  the co-op window instead of a plain white screen; the move starts when the vote passes (BUG-1269).
- Joining: a player running the SporeCoop Lineages fork can no longer join a SporeCoop game, and a SporeCoop player
  no longer joins a Lineages host: the two use different messages, so a mixed game showed wrong states and could break.
  Both sides now see a text that says why (BUG-1281).
- Creature: the game no longer crashes when it asks for the maximum health of a creature that has no species for a
  moment (found by the PandizeLive Lineages fork after a guest joined while the host was dead) (BUG-1292).
- Tribe -> Civilization: with the aggressive Tribe stage result the game's third vehicle editor now counts as part of
  the end of Tribe too, so no world is saved or sent while it is open (also found by the PandizeLive Lineages fork)
  (BUG-1280).
- Joining: a player who gets the host's world while the host's game is still writing a save for another player now
  gets a save of its own, with everything that changed since; before, it could get the older world (for example
  without a nest made a moment before) (found by the PandizeLive Lineages fork) (BUG-1294).
- Joining: a player who joins while the host's creature is dead now waits until the host lives again and arrives
  alive; before, it arrived dead under "You were killed in battle" (found by the PandizeLive Lineages fork) (BUG-1295).
- Creature: a creature of one of the host's own creations now shows up for a guest that knows that creation under
  another id; before, it could stay invisible on the guest's screen for good (found by the PandizeLive Lineages fork)
  (BUG-1293).
- Creature: meteor showers and rain storms are the host's: when they start for the host they start for every player
  at the same time, and a guest's game no longer has its own meteors, rain or night predator that the host never had
  (BUG-1282).
- Creature: a guest sees the host's nest alphas as alphas ("Alpha" on the card, the extra social round); before, a
  guest's copy of a nest member could be an alpha only on one screen (BUG-1283).
- Civilization: the religious governor's faster conversion now comes from its own religious vehicles near the city;
  before, a nearby trade vehicle gave it and the preachers did not (BUG-1284).
- Civilization: a guest now sees the religious conversion meter and followers of every city as the host's game has
  them; before, it stayed at zero on the guest's screen (BUG-1285).
- Civilization: religious vehicles now convert a city that the host has never looked at; before, they preached there
  without converting anybody while the city fought them (BUG-1286).
- Civilization: a guest gets the host's progress for buying a city and its trade prices, so Buy City can come up on the
  guest's screen; a trade route the host's game removes disappears for the guest too (BUG-1287).
- Tribe and Civilization: a guest whose own creature has the same id as one of the host's (it often has when its first
  creature was made from the host's in the landfall editor) now gets its own creature in its own Tribal Outfitter and
  Civ outfitter; before, the outfitter opened on the host's creature (BUG-1297).
- Tribe and Civilization: when the connection is lost while a guest is in its own outfitter or design editor, its game
  no longer dresses every tribe member in the new outfit or puts the new design into the shared civilization; what it
  made is kept and reaches every player when it joins again (BUG-1298).
- Tribe: a baby or a new member that belongs to a guest now looks like the guest's own creature from the moment it
  appears; before, it was the tribe's species for a moment first (BUG-1299).
- Space: a guest whose own ship has the same id as the host's ship now flies its own ship on its screen; before, its
  game could show the host's ship instead (BUG-1301).
- Tribe: a guest's game no longer faults when it joins a Tribe world and a tribe member it has just made becomes the
  chief: the chief's staff now waits until the member's body is built (BUG-1335).
- Creature: a guest no longer sees some of the host's animals far away half sunk into the ground (BUG-1357).
- Tribe: a member a guest buys at its hut that the host's game makes from the guest's request (when the host did not
  see the guest's hut) is now the guest's own creature on the host's screen too; before, it stayed the tribe's species
  there until it grew up (BUG-1345).
- Tribe: on a guest's screen the host's chief now takes its staff again when its first grip did not start, so it
  shows the staff in the resting grip for about a second while it swings it on the host's screen less often; a
  rarer case of it is still open (BUG-1347).
- Votes: a vote for an action (moving on to the Creature stage, firing a superweapon) waits again for a player who is
  in its own editor, as before 0.7.15.1: it passes when that player is ready, leaves, or after the vote's time. Only
  the evolution vote goes on without such a player (BUG-1369).
- Civilization: a player who joins while playing a Civilization world of their own keeps that world's money also when
  their game is slow at the moment of joining; before, the host's money could replace it (BUG-1371).
- Tribe: a new village the host's game forms during play now appears on a guest's screen with its people at once,
  also when its species was new to the guest's game; before, it came about 5 seconds late (BUG-1375).

## [0.7.15.5] - 2026-11-19

A fix for players who could not leave the Tribe stage: the City Hall editor at its end could not be named after a
Space captain had once been named without a species (the problem behind GitHub #202). Only the player with that game
profile needs to update, but every player should keep the same version.

### Fixed
- Tribe -> Civilization: the City Hall and vehicle editors at the end of the Tribe stage could not be named in a game
  profile where a Space captain had once been named while the game could not copy the species: the name panel had no
  name field and no dice, the editor said "You must give your creation a name" for ever and the player could not leave
  the Tribe stage. Now the name and the dice are always there (BUG-1328).

## [0.7.15.4] - 2026-11-19

Two crash fixes found while testing the next version: the host's game could crash in Civilization while its
vehicles fought or preached at a city, and at the end of Tribe when another cinematic played as the City Hall was
built. The fixes are in the host's game; both players should update.

### Fixed
- Tribe -> Civilization: when another cinematic played just as the City Hall was built at the end of Tribe, the game
  skipped the City Hall cinematic and never opened the vehicle editor, and the next click on the evolve button crashed
  the host's game. The City Hall cinematic now always plays and the vehicle editor follows; a second City Hall no longer
  crashes the game (BUG-1325).
- Civilization: the host's game could crash while its vehicles fought or preached at a city in a co-op game: the mod's
  relay of the host's shots read a target that was not a game object as one (BUG-1322).

## [0.7.15.3] - 2026-11-19

A fix for a crash in the Space stage reported on GitHub (#203): a player who joined the host's Space game crashed
when opening the captain screen or accepting an adventure mission. Both players should update.

### Fixed
- Space: a player who joined the host's Space world no longer crashes on Windows when opening the captain screen
  (the captain button over the ship's picture) or when accepting an adventure mission (BUG-0304, BUG-1278).
  game could show the host's ship instead (BUG-1301).
- Tribe: a guest that goes back to playing the tribe's species is drawn so on its own screen too; before, its own game
  kept showing its members as its old creature (BUG-1312).
- Tribe: a tribe baby of a guest no longer makes both games fault when the guest's creature changes while the baby
  grows up; the baby keeps its look until it is grown up (BUG-1313).
- Tribe: a host's tribe member that showed the guest's creature on the guest's screen after a rejoin gets the tribe's
  look back (BUG-1319).

## [0.7.15.2] - 2026-11-18

More fixes for problems seen in a video of two players, mostly in the Cell stage and the move to the Creature stage:
no more minute of black screen for the host after its mating call, mating that repeated behind a black screen, a
guest's cell parts that cost no DNA, a guest's mate only the guest could see, and the second player's creature
standing idle while eating. Galactic Adventures no longer break when two players start one after the Creature
stage. Both players should update: the fixes are in the host's and the guest's game.

### Fixed
- Cell: the second player's tutorial cutscene of the first part now shows the little golden cell and the cell that
  hunts it; before, it showed only empty water between the black bars (BUG-1248).
- Cell: when your partner is knocked out and comes back (revived or respawned), your screen no longer goes black and
  shows the hatching egg over your own cell; it looked as if your cell was caught in a fight with nothing around (BUG-1243).
- Galaxy menu: a player who joined (or loaded a game) while Spore's start-up video was still playing no longer comes
  back to the galaxy menu without its main menu (no Play, Galactic Adventures, Sporepedia or Co-op entries); the menu
  is complete again at once (BUG-1260).
- Galactic Adventures: two players who start the same adventure (the tutorial too) after playing the Creature stage
  together no longer crash: the partner's creature in the adventure broke the adventure's start (the guest's game
  stopped, or the adventure never began). The partner is now shown as its captain, at the captain's size, instead of
  its old Creature-stage creature at rabbit size (BUG-1254).
- Creature: a fossil or bone with a "dug up" look that one player digs now looks dug up in the other player's game too
  (BUG-1251).
- Cell -> Creature: a guest making its own creature in its first Creature editor no longer reads that the host
  evolved the species and everybody gets the new body; the notice now says every player makes its own (BUG-1258).
- Cell: while the host waits for the others' "I'm ready" after its mating call, its cell no longer mates and lays an
  egg again and again every few seconds behind the black screen; the mating plays once (BUG-1245).
- Cell: after the host's mating call its cell editor now opens right away, as in a solo game; before, the host looked at
  a black screen for up to a minute until everybody pressed "I'm ready". The others get a message that the host evolves
  its cell and play on. The session setting "Host's editor opens at once" turned off brings the vote back (BUG-1263).
- Cell, with the session setting "one creature for everyone": a partner's own mating call (which only the host may
  evolve) no longer makes its cell mate and lay an egg again and again behind a black screen; it plays once (BUG-1265).
- Cell -> Creature: the host's first Creature editor no longer keeps the host on a black screen for up to a minute
  while a guest with a slow connection is still loading the Creature world; that guest gets its own editor when it
  arrives (BUG-1245).
- Cell: the parts a guest buys in its own cell editor now cost DNA: back in the pool its DNA shows the price taken off
  (and the party's DNA too); before, the guest's DNA jumped back to the old value at once and changed only when the
  host left its own editor (BUG-1249).
- Cell: the mate a guest calls with the mating call now swims in the host's game too, so the host sees it next to the
  guest; before, only the guest could see its mate (BUG-1246).
- Cell -> Creature: a guest's first own creature is saved as a new creature when it leaves the editor; before, the
  game asked whether to replace the host's creature with it (BUG-1255).
- Creature: when a player eats a body, the partner now sees its creature eat; before, it stood idle next to the body on
  the partner's screen (BUG-1253).
- Creature: in the social stance the partner's creature no longer gets the green ring and its name under the cursor,
  as if it could be befriended or taken into the pack; a click goes to the animal behind it (BUG-1250).
- Creature: an effect over a player's creature, such as the thought bubble of a hungry creature, no longer stays on
  the partner's screen after it ended for that player when many effects came at once, for example in a fight
  (BUG-1252).

## [0.7.15.1] - 2026-11-18

Fixes for problems seen in a video of two players: a black screen for one player while the other was in the
evolution editor, both players ending up with the same creature after leaving the water, and the second player not
being able to befriend some animals. Both players should update: the fixes are in the host's and the guest's game.

### Fixed
- Cell -> Creature: a guest whose game was slow to get the host's new Creature world (a slow connection or PC) now gets
  its own Creature editor when it arrives and makes its own creature; before, the host's editor vote ran out while
  that guest was still loading, it never got an editor and ended up playing the host's creature (BUG-1240).
- Cell: when the host calls a mate while the guest is in its own cell editor, the host's evolution starts at once;
  before, the host's screen stayed black for a minute waiting for the guest's "I'm ready", which a player in an editor
  cannot press (BUG-1239).
- Creature: the second player can befriend animals that ask for a charm, a dance or a pose: before, only singing
  counted for that player, the other social buttons and the keys 2-4 did nothing, and such an animal could not be
  impressed (BUG-1242).

## [0.7.15] - 2026-11-18

A quality update: many parts of the mod were reworked to be sturdier, and problems found by the tests were fixed in
every stage. New: play one world over several evenings (the host's game remembers what belongs to each player and
saves itself every 10 minutes while it hosts), a pause by the host pauses everybody, the host can remove a player
with `coop.kick`, and players with different 0.7.x versions can play together. Among the fixes: plants and animals
placed on a planet in Space are now there in every player's game, a host crash late in the Tribe stage and a Tribe
stage whose last village never appeared, city citizens that walked behind or slid on a guest's screen in
Civilization, and many smaller ones.
Both players should update: the versions can play together, but several fixes need both sides.

### Changed
- The old GOG 2016 build of Spore is no longer supported at all: on it the game now starts without co-op and shows
  "this game version (GOG 2016) is not supported, please update to the current GOG or Steam version"; the setup says
  the same and does not install. Update the game through GOG Galaxy, or play on Steam (BUG-1125).
- Players with different SporeCoop versions (0.7.x) can play together, each game shows "<player> plays SporeCoop
  0.7.13; you have SporeCoop 0.7.15: some things may not match". Only when the two versions really send a part of the
  game differently (from 0.7.15 on each part has its own revision) is the join refused, with a message naming both
  versions; update both games to the same version then (BUG-1137).

### Added
- Play over several evenings: the host's game now remembers what belongs to each player of its world, in a file next
  to its save, and gives it back the next time you play together: a guest's Space colonies (with their cities,
  buildings and spice, also colonies on stars it took from an alien empire), its badges and captain rank, the Rivals
  mode with every player's own budget and their alliances and wars, whose cities and vehicles are whose in
  Civilization, and whose tribe members are whose in Tribe. The guest gets them as long as it plays from the same game
  (its game remembers for 30 days that it was you). A guest who comes back from another PC or a new install starts
  fresh; the host is told and can hand that player its things with `coop.store adopt <name>` (BUG-1149, BUG-1151,
  BUG-1152, BUG-1153, BUG-1154).
- The host's game saves itself while it hosts: every 10 minutes (Settings, "Host autosave": off, 5, 10, 15, 30 or 60
  minutes) and a few seconds after a new stage, a colony founded, a city captured or an epic killed. A crash or a
  lost connection no longer takes the whole evening; the co-op window shows "saved N min ago" (BUG-0864).
- When the host pauses the game (the pause menu, P, the Sporepedia, a tutorial box), everybody waits: every guest's
  game stands too, in every stage, with the line "<host> paused the game", and goes on when the host does. A guest's
  own pause stops nobody, and in the Rivals mode of Space nobody waits for the host. Before, only Tribe did this
  (BUG-1142).
- `coop.kick <id | name>` in the console: the host removes a player from the session; that player's co-op window says
  why. It may join again.

### Fixed
- Tribe: the host's game no longer crashes late in the stage on a planet that has fewer kinds of creatures for new
  villages than villages it allows (BUG-1233).
- Tribe: on such a planet the last village never appeared once the others were conquered or allied, so the goal bar
  stayed at 4 of 5 and the stage could not be finished; the last villages now come as on any other planet, with a kind
  of creature the planet already has (BUG-1238).
- Animals that stand on a steep slope no longer slide down and jump back up again and again on a guest's screen: the
  guest's copy now stands where the host's animal stands (BUG-1228).
- Creature: a guest who plays its own creature (made in the Creature Creator) and calls a mate now gets its own editor,
  with the red cross and its own parts allowed; before, the evolution editor opened, "done" only showed a parts error
  and there was no way out of it (BUG-1222).
- Tribe: a guest's game no longer stops for a moment with "<host>'s game stands" and "<host> (host) goes on" each time
  somebody joins or the host's game saves itself; only the host's real pause makes guests wait (BUG-1217).
- A game that loads a world from the main menu right after starting (a guest that joins at once) no longer shows the
  start-up video's big SPORE logo over the first seconds of play (BUG-1218).
- Creature: the "Pack: ..." line of the co-op status at the top right is no longer cut off by the right screen edge;
  it is shown in two lines (BUG-1219).
- Civilization: after the host loads a save, every city citizen near a guest walks where the host's walks again;
  before, two to five of them on the guest's screen walked their own way for the rest of the game (BUG-1221).
- Civilization: when the game moves wild animals elsewhere (it does so all the time as the cameras move over the
  planet), a guest sees them at their new place at once; before, they flew there through the air for a moment, or a
  herd stood 80-200 m from where the host has it for seconds, or for the whole of the host's pause (BUG-1216).
- Civilization: the city citizens running about near a guest are where the host's are; before, each ran 4-8 m behind
  its partner on the guest's screen, and where two ran past each other one was shown at the other's place (BUG-1227).
- Civilization: the city citizens running about near a guest run on the guest's screen too; before, many slid over the
  ground in their standing pose, and others kept running on the spot where they stood (BUG-1229).
- Civilization: a city citizen standing near a guest stands where the host's stands on the guest's screen too; before,
  every few seconds it ran up to 10 m off and back while the host's stood still (BUG-1230).
- Tribe: a host's tribe member that gets hungry or starves shows it on a guest's screen right away; before, a member
  the guest's game had just made for it (when the guest joined, or a new member of the tribe) showed a full hunger
  bar there for up to two minutes (BUG-1187).
- Creature: while the host is in its evolution editor the animals on a guest's screen stay where they are and come
  back to life with the host's game, instead of vanishing, being replaced by the guest's own and swapped again after the
  editor (BUG-1174).
- Civilization: while a guest's "choose the city's specialty" question is open (after buying or capturing a city),
  its world no longer stands still: cities the host's world founds meanwhile and their vehicles appear behind the
  question instead of only after the answer (BUG-1175).
- Creature: a guest playing its own creature could be stuck for good right after joining (no clicks, the evolution's
  editor never opened) when a brain upgrade came in the first seconds; its own creature now comes after the brain
  upgrade's message (BUG-1173).
- Tribe: tribe members no longer change hands every time a player joins or leaves, or after a game over: a child you
  bought or members you were given stay yours; a new player gets a fair share (BUG-1154).
- Civilization: a city or vehicle of a player who left is kept for that player (the host looks after it) instead of
  going to another player for good (BUG-1153).
- Logs and problem reports: a Windows user name with letters outside English (Cyrillic, accented, Greek) is now hidden
  in the paths of the log and of report archives, like any other user name (BUG-1124).
- Space: two players with the same name no longer swap their kept colonies, cargo hold, badges or Rivals budget when
  they leave and come back in the other order; the host gives them back to the same game (after a crash or a leave),
  not to whoever joins under that name (BUG-1107). After a restart of the game you get your things back from the
  same host too: your game remembers for 30 days that it was you, for that host and your name only (BUG-1135,
  BUG-1150).
- Space: a rare crash when an NPC ship would visit your star system right after you saved, or after the host left,
  while a partner's colony was shown as an allied empire nearby (BUG-1144).
- Space: plants and animals a player places on a planet are now on that planet in every player's game, and the
  planet counts as stabilized there too (more colony cities); a player who flies there later finds the animals. Before,
  a planet a guest terraformed and populated was empty and not stabilized for the host (BUG-1148).
- Space: a plant another player places on a planet grows at the same spot in your game (the same trees there), also
  when you land on that planet later, and the animals it drops show up as animals of their normal size, not as one
  giant; where a herd roams is each game's own, as in a single-player game (BUG-1224).
- All stages: the arrow to a partner behind you or below you no longer disappears under the bottom bar (it sits just
  above it), and a partner at the left or right edge of the screen keeps its name tag (BUG-1226).
- Space: terraforming done by a partner is no longer lost for a player who was in an editor or an adventure at the
  time, or whose game had never been near that star; the host also hands it to a player who arrives in that star
  system later, so it reaches the host's save as well (BUG-1155).
- Network: more robustness checks on the data between the players' games: the host's game stays stable when another
  game sends far more than normal play.
- Tribe: when the host dresses the tribe in the Tribal Outfitter, every player's tribe now wears the new outfit at
  once (before, the other players kept the old look until the next world from the host) (BUG-1156).
- Civilization: the host's new building and vehicle designs (a pick in the city planner or a new design from the
  editor) now reach every player at once: their cities and the host's vehicles look the same on every game (before,
  the others kept the old designs until the next world from the host) (BUG-1157).
- Tribe and Civilization: the tribe's outfit and the civilization's designs belong to the whole shared tribe or
  civilization, so only the host changes them. A guest's own outfitter or design editor no longer opens just to have
  its work lost; the guest sees "only <host> changes it" instead, and a guest's own design pick goes back to the
  host's with a message (BUG-1158).
- Space: on a colony planet every citizen of the host near a guest now stands at the same place in the guest's game;
  one of them could stand somewhere else (BUG-1210).
- Space: right after the host's game saves, a colony of the host in another star system no longer drops out of the
  co-op roster for a moment (the guests' galaxy map and the allied empire of the Allies mode lost that star until the
  next update) (BUG-1203).

### Development
- Lab: civ_citizen_trail measures the city citizens on both games at the same moment, next to the NPC proxies and Civ
  vehicles; civ_citizens compares each citizen's size with its own copy's (BUG-1227).
- Lab: space_session closes each badge's reward box in the first evening like a player and checks that the badges come
  back silently in the next one (the box seen there was a badge left pending, not a restored one) (BUG-1223, BUG-1225);
  space_eco compares the terrain cell where the guest planted and shows both games over that spot.
- The sync-check compares the animals by their height over each game's own ground: where the host's live world and a
  guest's copy of its save differ in height, a copy on the guest's ground was "apart" (BUG-1216).
- Lab: tribe_name_tags checks the chief's label at the chief the game names (BUG-1202); tribe_caption_race is
  INCONCLUSIVE when the host's game itself plays no conquest caption (BUG-1205).
- Key frames for the new visible features: space_eco / space_eco_live (each game's camera at an animal the guest
  placed), space_session / space_session_npc (both games landed on the restored colony, a badge's reward box closed first),
  tribe_outfit (a same-view close-up of the outfit); `tools/tests/keyviews.py` puts a game's camera where a frame needs
  it (BUG-1220).
- One answer to "did the world change?" (`world_id.h`: another stage, save or root object, the stage entered again; an
  editor visit is none) fires every module's world change, and a session end runs every module's end, through one
  ordered list of hooks (`LIFECYCLE_HOOK`, `coop.lifecycle hooks`); Tribe's and Civilization's own world checks and
  the hand-written lists are gone (BUG-1141).
- Tests across sessions: `twoinst.session_restart()` plays "a new evening" in a test (save, both quit, the host loads
  its save, the guest joins again); tests space_session, space_session_npc, civ_owners_session, tribe_owners_session,
  autosave_milestone, autosave_timer (docs/06-testing.md#testing-session-restart).
- Network: one message manifest (`net/messages.def`, `net/space_kinds.def`) generates the message ids, classes,
  directions, the dispatch and the docs tables; the host drops a host-only message a guest sends; every message
  family has a wire revision with a lock in `make test` (`tools/msg_manifest.py`) (BUG-1136, BUG-1137).
- Lab: a warm reset is taken only when both games, after `coop.testreset` (every registered session and world state
  reset), hold what a cold start holds and the profile files the tests read are the fixture's; otherwise the lane
  starts cold and the log names what differed. The cold start resets the guest's per-world own creature records
  (worlds.ini), and lab run ids are unique across worktrees (BUG-1179, BUG-1176, BUG-1177).
- Lab: the warm reset puts the co-op window back on the lobby page (`coop.uistate reset`), as at a cold start
  (BUG-1139).
- NPC sync: the id tables of the host's NPCs and the guests' copies are the shared mirror registry (identity by the
  game's object list and the object's serial; C1), the guest's proxy rules a portable header with unit tests
  (`npc_proxy_rules.h`, D3) (BUG-1140, BUG-1159).
- Tests: editor_desync's vote check, puppet_far_jump_caption's by-design failure and the Tribe raid timeout of the
  campaign driver fixed; nest_follow, creature_mating and editor_now no longer depend on the lab's start-up length
  (BUG-1166, BUG-1167, BUG-1169, BUG-1178, BUG-1182).
- Tests: nest_evolve compares only the game's nests (a guest on its own creature failed it on its puppet's herd) and
  the nests' live creatures; nest_follow_early and nest_follow_swap keep the brain upgrade right after the join and
  right before the own creature; campaign_tribe_latecut plants a late hut cut (BUG-1181, BUG-1178, BUG-1169).
- Lab: the invariant monitor reads every trace line (the Space galaxy view's, a NaN position: no false "not together"
  in space_allies), and space_rivalry passes warm after itself (BUG-1145, BUG-1146, BUG-1147).
- Threads: one main-thread check for every module and `coop.threads`, which counts game calls made off the game's
  main thread (none in the smoke tests); `make test` has ratchet lints for `object_alive` calls, call guards around
  the game's original functions and lifecycle registration (BUG-1130, BUG-1131).
- Tickets: the `stage` field is one of a fixed list (`tools/tickets.py stages`); known-issues.md lists only what is
  open, closed entries are in docs/archive/known-issues-2026.md (BUG-1126). `tools/wt_gc.py` lists merged worktrees
  and branches that can go (BUG-1127).
- Lab: a test whose scenario did not happen is INCONCLUSIVE (never a pass, three in a row fail), every failure has a
  reason, one flake history over all worktrees (`lab.py flaky`), `--repeat` stops once the answer is clear, test
  selection by the change (`lab.py run impact`), and a failed campaign segment can be played again from its own save
  (BUG-1115, BUG-1116, BUG-1117, BUG-1118, BUG-1119).
- Release path: `make release-dry` builds and checks a release the way GitHub does before every tag, and a tag is
  pushed only on a green main; CI actions and the compiler download are pinned by hash; every release gets a
  debug-symbols download so crash reports name the function that crashed; the DLLs build with stricter compiler
  settings and warnings as errors.
- The core of the mod (coop.cpp) is split into smaller files by pure moves, its start and its frame into named
  phases; `tools/refactor_dump.py` proves such a change left every registry as it was (BUG-1128).
- Old fix switches retire by a rule (released 3+ releases ago, a failing run with the switch off on record, not on a
  keep list): 221 switches of fixes from 0.7.9 and older lost their old code path, the old `coop.corefix` /
  `coop.sessionfix` commands are gone; `lab.py fixcheck --retire` lists the next candidates (BUG-1138).
- Test lab: the games start without fixed pauses (each step waits for the game to be ready), the lab draws on two
  hidden test displays and starts a test only when the machine has room for its games (BUG-1112, BUG-1113, BUG-1114).
- Shared building blocks for the stages, unit-tested before any stage uses them: one table of the mirrored objects,
  one receiver of the host's snapshots, one world identity with ordered session / world observers, and one model of
  the host's busy state (away, editor, pause) with the pause reasons of every stage measured (BUG-1140..1143).
- Civ: the vehicle tables of the host and the guest's mirrors are one shared mirror table, the host's snapshots and
  the Space squadron's ship snapshots arrive through the shared snapshot receiver, the Civ rules (shared money, vehicle
  owners, removals that wait) have unit tests, and civ.cpp is split into smaller files by pure moves (BUG-1140,
  BUG-1143, BUG-1163, BUG-1164). No change on the wire.
- Space: the kept state of a rejoining guest (colonies, cargo hold, badges, Rivals budget) goes through one shared store
  instead of four hand-built copies, and every Space and shared-money message is decoded by a portable struct with
  golden-byte tests and fuzzing; the libFuzzer run is in CI (BUG-1132, BUG-1133). No change on the wire.
- Tribe runs on those building blocks: its member tables and the host's snapshots use the shared mirror table and
  snapshot receiver, its rules are unit-tested (tribe_logic.h), the members' animations have their own message type
  (a 0.7.14 player still gets them as before), tribe.cpp is split into five files by pure moves, the planted
  Tribe-end campaign test has a budget it can keep and tribe_attack_spot forms its village again (BUG-1140, BUG-1143,
  BUG-1160, BUG-1161, BUG-1162, BUG-1165, BUG-1184).
- Tests: one shared helper module for the game tests (`tools/tests/harness.py`: waiting with a reason, console
  parsing, positions, a wild NPC, the RESULT / INCONCLUSIVE lines); 314 copied helpers in 214 tests became imports
  of it by a codemod (`tools/harness_codemod.py`), `test_lint` flags a new copy; `run_all.sh` is gone (BUG-1185).
- Cell: cellsync.cpp (7.3k lines) is split into smaller files by pure moves (combat, physics, tiles, host, guest and the
  `coop.pool` command), and the `coop.creations` command has a file of its own (BUG-1183). No change on the wire.
- Tests: the start of a test waits for the game's input lock too (a guest's cell hatching after its load), within the
  old wait; cell_unknown_model, cell_editor_timed and cell_sap no longer fail on what their own steps did (a status
  line read by position, a jump that left the mate behind, a cell count taken before the guests spread) (BUG-1186).
- Tests: tribe_duet holds the game's creature attack on the test's village (`coop.drama hold`), which the faster lab
  start had moved into the performance, and checks that the guest sees both members perform (BUG-1188).
- Tests of the final check's Creature / NPC / Cell group: the invariant monitor tells two sessions of the same world
  apart by their start (BUG-1194); avatar_stale_target and the name tag tests put the guest back where they were made
  for since joining guests stand 5 m aside, the tag tests no longer read an off-screen arrow's label as a tag; proxy_ghost,
  cell_mirror_nan and herd_help_stale no longer fail on what their own steps or the game's LOD did (BUG-1195, BUG-1197,
  BUG-1200, BUG-1201, BUG-1207).
- Tests: the update tests replace a lane's `[update]` setting instead of adding a second one, the next-version build
  of the updater test compiles again, twins that must fail and the campaign segment rerun are no longer in the full
  suite, the second game of a start waits for the first one's SporeKit, and diag / report_shot wait for what they
  check (BUG-1189, BUG-1190, BUG-1191, BUG-1192, BUG-1193, BUG-1206, BUG-1209).
- Tests: space_sculpt_tool hits a fixed spot of the planet (the faster start had moved the landing onto a plateau the
  tool cannot raise), space_npc_model and creature_ufo_nomodel start the host with an empty GraphicsCache (a lane that
  had baked the NPC ships' models never brought one without its model), space_map waits for the host's autosave before its
  pause-menu step (`harness.autosave_settled`); the host's autosave after a colony comes once per colony
  (BUG-1203, BUG-1211, BUG-1213).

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
vehicles on a guest's game (BUG-0188) and keeping our creatures out of saves (BUG-0020); the list was
`data/symbols/frozen_off_922af7c7.txt` (removed with GOG 2016 support in BUG-1125).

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
