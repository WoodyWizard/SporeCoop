# SporeCoop CompatHub

Bundled compatibility hub (`sporecoop.compathub`) that ships **enabled out of the box** with
SporeCoop to detect **103 verified Spore mods** (including the top 100 community mods plus Discord
flagship projects **SporeEat 0.19.429 / Spainter / No Man's Spore**, **Ribosome**, and **Spore
Molecular Stage**), raise cooperative limit guards automatically, and activate zero-edit SDK v1.1
runtime shims without modifying a single byte of any third-party mod.

**Related documentation:**
* Public SDK developer manual and v1.1 total-conversion reference:
  [`docs/17-modding-sdk.md`](17-modding-sdk.md)
* AI coding agent playbook and Recipe 2 shim guidelines:
  [`sdk/AGENTS.md`](../sdk/AGENTS.md)
* Public C99/C11 cross-compiler ABI header:
  [`sdk/include/sporecoop_mod_sdk.h`](../sdk/include/sporecoop_mod_sdk.h)

## Contents

1. [Purpose and Out-of-the-Box Architecture](#1-purpose-and-out-of-the-box-architecture)
2. [Five Runtime Interception Layers](#2-five-runtime-interception-layers)
3. [F9 Mods Menu Options Reference](#3-f9-mods-menu-options-reference)
4. [Full 103-Mod Compatibility Matrix](#4-full-103-mod-compatibility-matrix)
5. [Adding Profile #104+ or Writing a Custom Shim](#5-adding-profile-104-or-writing-a-custom-shim)
6. [Official / Native SDK Mod Priority and Auto-Yield](#6-official--native-sdk-mod-priority-and-auto-yield)

---

## 1. Purpose and Out-of-the-Box Architecture

Most popular Spore mods predate SporeCoop, ship as closed-source 32-bit MSVC ModAPI DLLs or raw
DBPF `.package` overrides, or assume single-player ownership of limits, saves, and D3D9 device
hooks. Asking every mod author to maintain a custom co-op fork is impractical.

**SporeCoop CompatHub** solves this centrally:

* **Bundled and default-enabled:** installed in `SporebinEP1/mods/coop_mods/sporecoop.compathub/`
  (`mod.json` + `compathub.dll`) as a native SporeCoop SDK v1.1 DLL (`tier: "asset_compat"`). It
  does not modify third-party `.package` archives, `mLibs/*.dll` binaries, or vanilla Spore files.
* **Zero-overhead standby fast-path:** on a pure vanilla Spore + Galactic Adventures install,
  CompatHub scans installed packages and DLLs once, matches `0` third-party profiles
  (`0 mods intercepted (standby)`), registers **zero** hot-path hooks, and incurs zero per-frame
  overhead.
* **Strict vanilla stock exclusion:** stock archives (`Spore_Game.package`,
  `Spore_Graphics.package`, `Spore_Audio1.package`, `Spore_Audio2.package`,
  `Spore_Content.package`, `Spore_Pack_03.package`, `Spore_EP1_Data.package`,
  `Spore_EP1_Content_01.package`, `Spore_EP1_Content_02.package`, `Spore_EP1_Locale_*.package`,
  `Spore_Locale_*.package`, `PatchData.package`, `SporeCoop.package`, `EditorSaves.package`,
  `GraphicsCache*.package`, `Planets.package`, `Pollination.package`, `RigblockInfo.package`) and
  SporeCoop core binaries (`coop.dll`, `sporekit.dll`, `steam_api.dll`, `compathub.dll`) never
  trigger false positives. Official DLC packs (**Creepy & Cute** `BoosterPack_01.package` /
  `BP1_Data.package` and **Dr. Pepper Bot Parts** `BP2_Data.package`) are intentionally **not**
  excluded so CompatHub tracks them explicitly as content packs (`#55` and `#10`).
* **Deterministic peer parity and diffing:** detected gameplay-tier profiles (`SC_MOD_TIER_GAMEPLAY_SYNC`)
  are sorted by canonical slug, hashed with 64-bit FNV-1a (`gameplay_digest64`), and exchanged over
  the `"compathub"` SDK network channel (`OP_ACTIVE_SLUGS = 1`) as compact comma-separated slugs so
  Host and Guest compute exact `missing_local` and `missing_remote` diffs immediately.
* **Modular source layout (`mods/compathub/`):**
  * `compathub_catalog.h` / `compathub_catalog.cpp`: pure C++20 portable matcher, stock exclusion,
    limit/shim aggregator, FNV-1a gameplay digest, CSV serialization, and peer diff engine.
  * `compathub_entries_a.cpp` (`#1..#35`), `compathub_entries_b.cpp` (`#36..#70`),
    `compathub_entries_c.cpp` (`#71..#103`): static `constexpr` POD profile tables (zero dynamic
    static-init hazards).
  * `compathub_shims.h` / `compathub_main.cpp`: SDK entrypoint, F9 option wiring, inventory scan,
    and lifecycle dispatch across the 4 modular shim translation units.
  * `compathub_shim_editor.cpp`, `compathub_shim_stages.cpp`, `compathub_shim_sporeeat.cpp`,
    `compathub_shim_d3d_sys.cpp`: on-demand runtime shim modules that activate only when matching
    `ShimFlags` bits are set and release every hook/subscription cleanly on disable or unload.

### Catalog Tier Distribution (103 Verified Mods)

| SDK Tier | Count | Share | Multiplayer Handling |
|---|---:|---:|---|
| `SC_MOD_TIER_CLIENT_ONLY` (`client_only`) | 29 | 28.2% | Excluded from gameplay digest and peer mismatch checks; D3D9, autosave, and LAA guards still apply locally. |
| `SC_MOD_TIER_ASSET_COMPAT` (`asset_compat`) | 25 | 24.3% | 1:1 fidelity when all peers own the pack; asymmetric peers use safe lookalike substitution or serialization guards. |
| `SC_MOD_TIER_GAMEPLAY_SYNC` (`gameplay_sync`) | 49 | 47.6% | Included in `gameplay_digest64` and `OP_ACTIVE_SLUGS` peer diff; host-authoritative limits and stage shims activate. |

---

## 2. Five Runtime Interception Layers

CompatHub translates detected profiles into **five composable runtime interception layers** built
strictly on top of the public SporeCoop Modding SDK v1.1 ABI (65 typed hooks, 9 cooperative limit
guards, and v1.1 blob/world-file/world-object/sidecar/puppet-ext/D3D9 primitives).

### Layer 1: Cooperative Limit Guards (`auto_limits`)

Vanilla Spore enforces tight sanity caps in SporeCoop's wire validators and object pools. Whenever
matched profiles declare `LimitSpec` elevations, CompatHub computes the elementwise maximum across
all active mods and submits requests through `api->limit_guard_request(self, kind, cap, &eff)`
(automatically released on unload):

| `ScLimitKind` | Vanilla Cap | CompatHub Elevated Ceiling | Example Triggering Mods |
|---|---:|---:|---|
| `SC_LIMIT_CITIES` | 10 | up to 16 | Civ-Insanity (`#40`), PlatinumSpore (`#5`), Expanded Vanilla Party (`#51`) |
| `SC_LIMIT_COLONIES` | 3 | up to 64 | UnlimitedColoniesOnPlanet (`#44`), Infinite Colony Incredi-Pak (`#92`), Solar Spore (`#3`) |
| `SC_LIMIT_NESTS` | 16 | up to 32 | Davo's Creature Overhaul (`#34`), Solar Spore (`#3`), TitanSpore (`#53`), SporeEat (`#101`) |
| `SC_LIMIT_PACK_SIZE` | 3 | up to 20 | Davo's Creature Overhaul (`#34`), Play as Epic (`#37`), Dark Injection (`#1`) |
| `SC_LIMIT_TRIBE_POP` | 12 | up to 32 | Challenging Tribal Stage (`#39`), Tribal Village Freedom (`#38`), BetterSpore (`#4`) |
| `SC_LIMIT_GA_PROPS` | 512 | up to 4096 | Project Worldcrafter (`#47`), Infinite Adventure Complexity (`#96`), SporeEat (`#101`) |
| `SC_LIMIT_GA_TEXT_BYTES` | 192 | up to 4096 | Spore-AdventureTextLimitBreak (`#50`), Spore-DescriptionLimitBreak (`#72`) |
| `SC_LIMIT_PLANET_RADIUS_SCALE` | 100 (1.0x) | up to 800 (8.0x) | SporeEat (`#101`, 800%), TitanSpore (`#53`, 200%), OrbitSpore (`#85`, 200%) |
| `SC_LIMIT_CUSTOM_SPICES` | 6 | up to 64 | RattlerSPORE (`#41`), Simply Spice (`#86`), Interstellar Industries (`#43`) |

### Layer 2: Editor, Creation Serialization & Part Fallback (`compathub_shim_editor.cpp`)

Activated by `SHIM_EDITOR_VALIDATION`, `SHIM_EDITOR_SERIALIZE`, and `SHIM_PART_FALLBACK`:

* **Validation relaxation (`SC_HOOK_VALIDATION_POLICY`):** coordinates host-synced
  `allow_force_save` for Force Save (`#16`), Dark Injection (`#1`), Infinite Complexity (`#17`),
  Infinite Part Scaling (`#15`), SporeStacker (`#14`), Building Base Rotation (`#69`), Building
  Symmetry/Asymmetry (`#70`), and Flora Editors (`#64`, `#65`, `#102`) while keeping defensive
  bone/anatomy guards active so mouthless or zero-bone puppets never crash receiving peers.
* **Creation wire preservation (`SC_HOOK_CREATION_SERIALIZE`):** preserves
  Advanced Creature Paint (`#12`) per-part paint metadata, Enhanced Color Picker (`#13`) 32-bit RGB
  values, Advanced CE (`#11`) un-snapped transforms, and Spore-CreatureOutfitter (`#18`) cross-stage
  outfit attachments during outbound packing and inbound unpacking.
* **Asymmetric part fallback (`SC_HOOK_PART_SUBSTITUTE`):** evaluates known invisible
  connectors, particle effects, and custom fur/metallic shader rigblocks directly inside the
  removable `+500` substitution callback (Pandora's Toolbox `#7`, Integrated Integument `#9`,
  Drone Parts `#59`, SRNS `#2`, Dark Injection `#1`), omitting them cleanly on vanilla peers
  without leaving persistent `part_register_fallback_hint` state behind when CompatHub or the
  editor shim is disabled or yielded.

### Layer 3: Stage, Gameplay, GA & Cheat Shims (`compathub_shim_stages.cpp`)

Activated by `SHIM_CREATURE_STAGE`, `SHIM_TRIBE_STAGE`, `SHIM_CIV_STAGE`, `SHIM_SPACE_STAGE`,
`SHIM_SPACE_ECONOMY`, `SHIM_SPACE_BADGE`, `SHIM_NO_JOKER`, `SHIM_GA_STAGE`, `SHIM_CHEAT_GUARD`,
and `SHIM_SAVE_STRIP`:

* **Creature, Tribe & Civ mediation:** bridges Epic player scaling (`#37`), 20-member packs (`#34`),
  expanded Tribal village radius (`#38`), Civ-Insanity out-of-bounds vehicle spawns
  (`SC_HOOK_CIV_VEHICLE_SPAWN::allow_out_of_bounds`, `#40`), and CivDrive WASD piloting (`#83`).
* **Space Stage & Economy mediation:** relaxes T0 colony placement (`#46`), custom spice/mineral
  registries (`#41`, `#43`, `#86`, `#95`), Galactic Code diplomacy overrides (`#90`), and host
  No Joker Badge suppression (`SC_HOOK_SPACE_BADGE::is_joker_lock`), gated strictly on the active
  non-yielded `#89 no-joker-badge` profile (`SHIM_NO_JOKER` + `allow_no_joker`) so unrelated Space
  badge profiles (`#41`, `#46`, `#49`) never suppress Joker lock.
* **Galactic Adventures sync:** broadcasts host-authoritative Act checkpoint restarts over
  `OP_GA_CHECKPOINT = 2` (`#48`), aligns Captain XP completion rewards (`#49`), and tracks custom
  `.tlsa` animation/effect overrides (`#73`, `#99`).
* **Console cheat authority (`SC_HOOK_CHEAT_COMMAND`):** enforces the host-synced `cheat_policy`
  (`Host Only`, `Allow All`, or `Block All`) on stage-mutating commands such as `enterEditor`
  (`#31`) and `changeSpice` (`#93`).
* **Save hygiene (`SC_HOOK_SAVE_STRIP_OBJ`, `SC_HOOK_SAVE_STRIP_KEY`):** strips custom runtime
  objects and ephemeral keys before `SaveGame` writes `.spo` files (RattlerSPORE `#41`, Solar Spore
  `#3`, SporeEat `#101`, Molecular Stage `#103`).

### Layer 4: Deep SporeEat 0.19.429 / Spainter Adapter (`compathub_shim_sporeeat.cpp`)

Activated specifically when `SHIM_SPOREEAT` matches any of the 11 shipped `SporeEat 0.19.429` files
(`SporeEat.dll`, `SporeEat_Water.package`, `!!!!!!!!!!!!!!!!SporeEat_English.package`,
`!!!!!!!!!!!!!!!SporeEat_FruitChunks.package`, `!!!!!!!!!!!!!!!SporeEat_Tuning.package`,
`SporeEat_Eyes.package`, `SporeEat_Food.package`, `SporeEat_Night.package`,
`SporeEat_Orchard.package`, `SporeEat_Parts.package`, `SporeEat_SeaFlat.package`):

* **Terrain paint DDS streaming (`sporeeat_spainter_dds`):** watches `%LOCALAPPDATA%\SporeEat\dibujos\sheet_*.dds`,
  publishes changed sheets via SDK v1.1 `blob_publish` (up to 8 MiB), attaches sidecars via
  `creation_sidecar_set`, announces `blob_hash64` via `OP_SPOREEAT_DDS_ANNOUNCE = 4`, and streams
  missing sheets on demand via `blob_request` without stalling gameplay RPCs. Per-sheet
  `local_authored` provenance is tracked independently of `published_session_gen`, so reconnecting
  Guests automatically republish unchanged locally authored sheets once per new session while
  never re-claiming previously downloaded remote sheets.
* **20 Hz diving, swimming & flight poses (`sporeeat_puppet_pose`):** exchanges custom locomotion
  state over `puppet_set_local_ext` / `puppet_get_peer_ext` and applies remote pose overrides inside
  `SC_HOOK_PUPPET_POSE` (`skip_ground_clamp = 1` during underwater diving and aerial flight).
* **Build-mode props, dropped food & fauna (`sporeeat_world_objs`):** because SDK v1.1
  `world_obj_subscribe` / `world_obj_upsert` / `world_obj_remove` are scoped per subscribing mod's
  `mod_id_hash`, CompatHub tracks its own replicated `sporecoop.compathub` world-object namespace
  (`SC_WOBJ_MAX_PER_MOD = 4096`) and accepts compact `"SEWO"` world-object upsert/remove payloads
  over `OP_SPOREEAT_STATE = 3`. When an external native SporeEat SDK/ModAPI bridge registers and
  takes over via Native-First Auto-Yield (`#101` / `sporeeat.runtime`), CompatHub yields cleanly
  and the native bridge manages its own `world_obj_*` namespace directly.
* **Per-world save & trait transport (`sporeeat_world_files`):** on Host, mirrors allowlisted
  `%LOCALAPPDATA%\SporeEat\` and `%LOCALAPPDATA%\SporeEat\saves\` files (`game_*.txt`, `foods_*.txt`,
  `creatures_*.txt`, etc.; `<= 16` files, `<= 4 MiB` each, `<= 32 MiB` total) into per-world SDK
  storage (`world_file_put`), publishes each file via `blob_publish`, and broadcasts a compact
  `sync_kv_set("se_wfiles", "key:<hex16>:size;...")` manifest. On Guest, subscribes to
  `sync_kv_subscribe("se_wfiles", ...)` (guarded by active state, session membership, generation
  token, and per-session `<= 16` files / `<= 32 MiB` quota), fetches missing or updated blobs from
  Host via `blob_request(0, hash, ...)`, persists via `world_file_put`, and materializes files
  atomically (`.tmp` + `MoveFileExW`) under strictly allowlisted filenames. Host also accepts
  `OP_SPOREEAT_STATE = 3` refresh pings to re-check the KV manifest.
* **Scale & depth guards:** elevates `SC_LIMIT_PLANET_RADIUS_SCALE = 800` (8.0x planets),
  `SC_LIMIT_NESTS = 32`, and `SC_LIMIT_GA_PROPS = 4096`, and brackets EatDepth shader calls with
  `d3d_inside_overlay()` + `SC_HOOK_D3D_RESET`.

### Layer 5: D3D9, Autosave, Ribosome, Molecular & 4GB LAA Guard (`compathub_shim_d3d_sys.cpp`)

Activated by `SHIM_D3D9_GUARD`, `SHIM_AUTOSAVE_GUARD`, `SHIM_RIBOSOME`, `SHIM_MOLECULAR`, and
`SHIM_MEM_LAA_WARN`:

* **D3D9 & external loader coexistence (`SHIM_D3D9_GUARD`, `SHIM_RIBOSOME`):** coordinates
  `SC_HOOK_D3D_RESET` (`phase = 0/1`) and `d3d_inside_overlay()` when ReShade/DXVK/dgVoodoo2
  (`#81`), Ribosome (`version.dll` / `ribosome.dll` / `graphics.dll`, `#102`), SporeModLoader
  (`dinput8.dll`, `#75`), or Spore-SeamlessWater (`#79`) are loaded alongside SporeCoop's Cosmic
  Glass overlay.
* **External autosave protection (`SHIM_AUTOSAVE_GUARD`, `autosave_guard`):** calls
  `api->autosave_inhibit` on guests and during host world transfers or stage transitions to keep
  SporeAutoSave (`#21`) and Spore-MultipleSaveFiles (`#29`) from racing co-op save-slot sync.
* **Molecular / Early Cell Stage hookup (`SHIM_MOLECULAR`):** synchronizes pre-Cell Molecular and
  Early Cell stage transitions (`#103`) and guards custom early-evolution creations and save export.
* **32-bit 4GB LAA memory health monitor (`SHIM_MEM_LAA_WARN`, `laa_warn`):** polls
  `api->get_memory_status` when heavy texture, part, or overhaul stacks (`#1`, `#8`, `#9`, `#17`,
  `#23`, `#24`, `#51`, `#52`, `#53`, `#78`, `#80`, `#101`) are active and surfaces actionable
  warnings if `SporeApp.exe` lacks the 4GB LAA flag or virtual address space enters `SC_MEM_WARN` /
  `SC_MEM_CRITICAL`. When `ribosome.dll` (`#102`) is loaded, both CompatHub and the F9 Mods memory
  tooltip avoid recommending the 4GB/LAA patch because Ribosome builds may verify the unpatched
  `SporeApp.exe` hash.
* **Loader and DLC path discovery (`SporeModLoader` + `bp1content`):** CompatHub scans active
  `<game_root>/SporeModLoader/{CoreLibs,ModLibs}` directories only while SporeModLoader /
  SporeModAPI is actually loaded in the process (preventing stale uninstalled payloads from
  triggering profiles or Strict mismatches), and scans `<game_root>/bp1content/` so GOG 2024's
  bundled Creepy & Cute DLC (`BoosterPack_01.package`, `#55`) is recognized out of the box.

---

## 3. F9 Mods Menu Options Reference

Open **F9 -> Mods -> SporeCoop CompatHub** to view detected mods and configure all 11 declarative
options defined in [`mods/compathub/mod.json`](../mods/compathub/mod.json). Host-synced options
lock automatically to the Host's chosen value while inside a co-op session.

| Option Key | F9 Label | Kind | Default | Scope | Description |
|---|---|---|---|---|---|
| `enabled` | Enable CompatHub | `toggle` | On (`1`) | Local only | Master toggle for CompatHub mod detection, cooperative limit guards, and runtime shims. |
| `auto_limits` | Auto Limit Guards | `toggle` | On (`1`) | Host-synced | Automatically request raised SporeCoop limits (cities, colonies, nests, pack, tribe, GA props/text, planet scale, spices) for detected mods. |
| `allow_force_save` | Allow Force-Saved Creations | `toggle` | On (`1`) | Host-synced | Allow Force-Saved, over-complexity, and unbounded-scale creations across peers with defensive bone and part fallback guards. |
| `allow_no_joker` | Suppress Joker Lock | `toggle` | On (`1`) | Host-synced | Synchronize host No Joker Badge policy so approved console commands do not lock co-op achievements. |
| `cheat_policy` | Mod Cheat Policy | `choice` | `0` (Host Only); choices: `0` = Host Only, `1` = Allow All, `2` = Block All | Host-synced | Control who may execute stage-mutating console cheats (such as enterEditor or changeSpice) during a co-op session. |
| `sporeeat_spainter_dds` | SporeEat Spainter DDS Sync | `toggle` | On (`1`) | Host-synced | Synchronize SporeEat terrain paint sheets (dibujos/sheet_*.dds) via SDK v1.1 content-addressed blobs. |
| `sporeeat_puppet_pose` | SporeEat Pose Sync | `toggle` | On (`1`) | Host-synced | Synchronize SporeEat diving, swimming, and flight puppet poses via 20 Hz puppet-ext and pose hooks. |
| `sporeeat_world_objs` | SporeEat World Objects Sync | `toggle` | On (`1`) | Host-synced | Replicate SporeEat Build-mode props, dropped food, and custom fauna via SDK v1.1 world objects. |
| `sporeeat_world_files` | SporeEat World Files Sync | `toggle` | On (`1`) | Host-synced | Synchronize SporeEat per-world save files (saves/game_*.txt, foods_*.txt, creatures_*.txt) across peers via SDK v1.1 blobs and world files. |
| `autosave_guard` | External Autosave Guard | `toggle` | On (`1`) | Local only | Pause external autosavers (such as SporeAutoSave) on guests and during host world-sync or stage transitions. |
| `laa_warn` | 4GB LAA Memory Warnings | `toggle` | On (`1`) | Local only | Warn when heavy texture/part/overhaul mods run without the 4GB Large Address Aware patch or when 32-bit VA runs low. |

---

## 4. Full 103-Mod Compatibility Matrix

All **103 verified Spore mods** (`#1..#100` popular community ecosystem mods plus `#101..#103`
SporeCoop Discord community flagships) compiled into `mods/compathub/compathub_entries_{a,b,c}.cpp`:

| # | Slug | Mod Name | Author | Tier | Limits / Shims | Interception Summary |
|---:|---|---|---|---|---|---|
| 1 | `dark-injection` | Dark Injection (DI) | Davo, rob55rod, Splitwirez | `gameplay_sync` | Limits: `PACK_SIZE=8`<br>Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_MEM_LAA_WARN` | Intercepts Force Save and over-complexity creation rules, manages Darkspore part fallback vs shared-pack fidelity, and warns on 32-bit LAA memory pressure. |
| 2 | `spore-resurrection-next-steps` | Spore Resurrection: Next Steps (SRNS) | rob55rod, emd4600, Mx3Brainpower, Kokodrilo | `gameplay_sync` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_GA_STAGE` | Preserves restored Maxis parts and custom shader metadata across creation sync while guarding peer part fallback and DLL editor hook chaining. |
| 3 | `solar-spore` | Solar Spore | VanillaCold | `gameplay_sync` | Limits: `NESTS=32, PACK_SIZE=12, COLONIES=16`<br>Shims: `SHIM_CREATURE_STAGE, SHIM_CIV_STAGE, SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY, SHIM_SAVE_STRIP` | Elevates Creature and Space caps for nestless wandering packs and 3-75 planet systems while gating custom Lv4 ammo space tools and cStrategy saves on host authority. |
| 4 | `betterspore` | BetterSpore | BallLightning | `gameplay_sync` | Limits: `NESTS=24, PACK_SIZE=8, TRIBE_POP=24`<br>Shims: `SHIM_EDITOR_VALIDATION, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_TRIBE_STAGE, SHIM_CIV_STAGE, SHIM_SPACE_STAGE` | Locks multi-stage DBPF tuning hashes across peers, lifts legacy complexity and pack caps, and provides zero-code fallback for unlocked hidden parts. |
| 5 | `platinumspore` | PlatinumSpore | vexx32 | `gameplay_sync` | Limits: `CITIES=16, COLONIES=16, NESTS=24, PACK_SIZE=8, TRIBE_POP=24`<br>Shims: `SHIM_EDITOR_VALIDATION, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_TRIBE_STAGE, SHIM_CIV_STAGE, SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Verifies monolithic DBPF load-order digests and raises city, colony, tribe, and complexity sanity limits for zero-code multiplayer parity. |
| 6 | `camben-color-pack` | CamBen's Color Pack (CBCP) | CamBen, MADPSI | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Disables vanilla part substitution when all peers share CBCP and falls back cleanly to detail rigblocks on asymmetric peers. |
| 7 | `pandoras-toolbox` | Pandora's Toolbox | IHaveNoIdea (MADPSI) | `asset_compat` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Preserves floating, invisible, and particle-effect rigblocks in creation transfer and prevents clunky horn substitutions on vanilla peers. |
| 8 | `strange-and-beautiful` | Strange & Beautiful | Peridot | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_MEM_LAA_WARN` | Keeps custom anatomical meshes and ability-bearing part stats intact across matching peers while tracking high-poly puppet RAM usage. |
| 9 | `integrated-integument` | Integrated Integument (The Fur Mod) | Disgustedorite | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_MEM_LAA_WARN` | Protects remote puppet skin-baking from missing custom fur alpha-shell shaders by applying shader-safe detail substitution on vanilla peers. |
| 10 | `bot-parts-patch` | Bot Parts Patch (Dr. Pepper Bot Parts + Vocal/Share Fix) | Maxis, Davo, Spore Community | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Recognizes official Patch 1.06 BP2_Data cybernetic parts as a first-class content pack, bypassing fallback when both peers own it and substituting safely otherwise. |
| 11 | `advanced-ce` | Advanced CE (Advanced Creature Editor) | VanillaCold | `client_only` | Shims: `SHIM_EDITOR_SERIALIZE` | Keeps editor free-axis transform tools strictly client-only while preserving un-snapped rigblock transforms verbatim during peer creation transfer. |
| 12 | `advanced-creature-paint` | Advanced Creature Paint (ACP) | emd4600 | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Preserves per-part custom paint metadata in creation sync blobs and warns when a receiving peer lacks ACP to render per-part styles. |
| 13 | `enhanced-color-picker` | Enhanced Color Picker (ECP) | emd4600 | `client_only` | Shims: `SHIM_EDITOR_SERIALIZE` | Exempts the local HSV/RGB color wheel UI from lobby mismatch checks while preserving exact 32-bit RGB values in synced creations. |
| 14 | `sporestacker` | SporeStacker | Mx3Brainpower | `client_only` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION` | Permits co-located stacked rigblocks to pass creation validation and sync cleanly without requiring peers to install the stacking editor mod. |
| 15 | `infinite-part-scaling` | Infinite Part Scaling (IPS) | Zarklord | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION` | Relaxes rigblock scale float bounds during creation serialization and puppet validation so ultra-small or giant scaled parts transfer without rejection. |
| 16 | `force-save` | Force Save | Davo, rob55rod | `gameplay_sync` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Applies host-controlled validation policy and defensive bone/anatomy guards so mouthless or limbless Force-Saved puppets never crash receiving peers. |
| 17 | `infinite-complexity` | Infinite / Unlimited Complexity (All Editors) | Davo, Spore Community | `asset_compat` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_MEM_LAA_WARN` | Lifts creation complexity transfer ceilings for high-part-count puppets and surfaces 32-bit VA memory warnings when baking complex multiplayer creations. |
| 18 | `spore-creature-outfitter` | Spore-CreatureOutfitter | Liskomato | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE` | Retains Tribal, Civ, Space, and Captain outfit parts attached in the Creature Editor during creation serialization and syncs non-creature ability tags. |
| 19 | `universal-property-enhancer` | Universal Property Enhancer (UPE) | Zarklord | `gameplay_sync` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_CREATURE_STAGE, SHIM_SPACE_STAGE` | Audits effective post-init App::PropertyList state rather than disk-only DBPF hashes so runtime UPE property mutations stay synchronized across peers. |
| 20 | `spore-crash-fix` | SporeCrashFix | Rosalie241 | `client_only` | Shims: `SHIM_D3D9_GUARD` | Classifies stability detours as strictly client-only and coordinates MinHook and Microsoft Detours prologue chaining to prevent hook collisions. |
| 21 | `spore-autosave` | SporeAutoSave | Rosalie241 | `client_only` | Shims: `SHIM_AUTOSAVE_GUARD` | Suppresses external wall-clock autosave triggers on guests and pauses host autosave timers during co-op world sync and stage transition windows. |
| 22 | `spore-ui-fixer-framework` | Spore UI Fixer Framework (SPUIFF) | Valla-Chan | `client_only` | Shims: `SHIM_D3D9_GUARD` | Exempts UTFWin layout and 60 FPS UI animation fixes from lobby mismatch checks while preserving D3D9 Cosmic Glass overlay ordering. |
| 23 | `sneky-graphics` | Sneky Graphics | Snek | `client_only` | Shims: `SHIM_MEM_LAA_WARN` | Whitelists LOD and mipmap graphics packages as client-only while monitoring 32-bit virtual memory headroom for LAA crash warnings. |
| 24 | `hd-creature-textures-60fps` | HD Creature Textures (2048/4096px) & 60 FPS Unlock | Spore Community | `client_only` | Shims: `SHIM_D3D9_GUARD, SHIM_MEM_LAA_WARN` | Allows mixed 30/60 FPS and high-res skinbake peers via client-only exemption, preserves custom kFrameLimitMS, and flags 4GB LAA requirements. |
| 25 | `flexible-camera` | Flexible Camera | Davo | `client_only` | Shims: `SHIM_D3D9_GUARD` | Marks camera zoom, pitch, and floor-clipping overrides as client-only and keeps 3D player nametag projection safe at extreme zoom/FOV. |
| 26 | `zerbies-interface-mod` | Zerbie's Interface Mod | ZerbieSlug | `client_only` | Shims: `SHIM_D3D9_GUARD` | Exempts UTFWin .spui color themes and icon atlas replacements from gameplay hash checks while preventing D3D9 overlay clashes. |
| 27 | `spore-rich-presence` | Spore-Rich-Presence (Discord RPC) | plencka, Spore-Community | `client_only` | Shims: `SHIM_D3D9_GUARD` | Marks local Discord IPC presence polling as client-only and avoids conflicting hooks on cGameModeManager mode observers. |
| 28 | `spore-steam-input` | SporeSteamInput | Zarklord | `client_only` | Shims: `SHIM_D3D9_GUARD` | Classifies controller input remapping as client-only and ensures steam_api.dll proxy exports forward ISteamInput cleanly alongside F9 UI input. |
| 29 | `spore-multiple-save-files` | Spore-MultipleSaveFiles | VanillaCold | `client_only` | Shims: `SHIM_AUTOSAVE_GUARD, SHIM_SAVE_STRIP` | Guards Game0 directory redirection against SporeKit profile path hooks and keeps co-op world saves cleanly isolated from switched save slots. |
| 30 | `spore-lua-api` | Spore-LuaAPI | Zarklord | `gameplay_sync` | Shims: `SHIM_CREATURE_STAGE, SHIM_SPACE_STAGE, SHIM_GA_STAGE, SHIM_CHEAT_GUARD` | Requires script manifest hash agreement across peers and exposes C-ABI session authority checks to prevent divergent client-side Lua ticks. |
| 31 | `spore-enter-editor` | SporeEnterEditor | VanillaCold | `gameplay_sync` | Shims: `SHIM_CHEAT_GUARD, SHIM_EDITOR_SERIALIZE` | Gates the enterEditor console cheat on host authority so guests cannot desync the stage state machine by jumping into arbitrary editors mid-session. |
| 32 | `cell-stage-plus` | Cell Stage+ [UPE] (CellStagePartsAPI) | Zarklord | `gameplay_sync` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Audits UPE-patched cell part ability properties across peers and preserves all 40 unlocked Cell Stage parts during cell sync and creation transfer. |
| 33 | `3d-cell-editor` | 3D Cell Editor | Davo, Sid | `asset_compat` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Preserves Z-axis cell rigblock offsets and lifted cell complexity across creation serialization without breaking 2D-plane cell physics sync. |
| 34 | `davos-creature-overhaul` | Davo's Creature Overhaul | Davo | `gameplay_sync` | Limits: `NESTS=32, PACK_SIZE=20`<br>Shims: `SHIM_CREATURE_STAGE` | Raises active nest and pack limits for 20-creature packs and 5-Epic herds while keeping creature pickup, flight speed, and damage host-authoritative. |
| 35 | `creature-stage-extender` | Creature Stage Extender: Extended Edition | Fefluffle | `gameplay_sync` | Shims: `SHIM_CREATURE_STAGE` | Enforces identical 1.5x/2x/4x DNA progression hashes across peers and keeps brain-bar thresholds and meteor/UFO event timers host-authoritative. |
| 36 | `creature-part-unlock-api` | Valla's CreaturePartUnlockAPI | Valla-Chan | `gameplay_sync` | Shims: `SHIM_CREATURE_STAGE, SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE` | Synchronizes bone-pile and Alpha custom part unlocks across co-op packmates and disables fallback when all peers share Valla's custom parts. |
| 37 | `play-as-epic` | Play as Epic (Epic Creature Stage) | Davo, BowTiesAreCool2 | `gameplay_sync` | Limits: `PACK_SIZE=16`<br>Shims: `SHIM_CREATURE_STAGE` | Propagates Epic player scale, 1000+ HP pools, stomp/fireball AOE combat, and raised companion limits cleanly across co-op Creature puppets. |
| 38 | `tribal-village-freedom` | Tribal Village Freedom | Darhagonable | `gameplay_sync` | Limits: `TRIBE_POP=24`<br>Shims: `SHIM_TRIBE_STAGE` | Relaxes Tribal tool-shack placement spacing, village radius bounds, and hut limits in co-op Tribal validation so extra shacks replicate without rejection. |
| 39 | `challenging-tribal-stage` | Challenging Tribal Stage | ReaverOfTheNight | `gameplay_sync` | Limits: `TRIBE_POP=32`<br>Shims: `SHIM_TRIBE_STAGE` | Raises Tribal unit array caps past vanilla 12 villagers and locks food-yield, weapon power, and rival raid aggression tuning to host authority. |
| 40 | `civ-insanity` | Civ-Insanity | NeDether | `gameplay_sync` | Limits: `CITIES=16`<br>Shims: `SHIM_CIV_STAGE` | Raises Civ city caps to 16 and relaxes out-of-bounds vehicle and harvester spawn validation so large modded planet wars sync cleanly. |
| 41 | `rattlerspore` | RattlerSPORE (Mining and Industry) | Supes, NeDether | `gameplay_sync` | Limits: `CUSTOM_SPICES=64`<br>Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY, SHIM_SPACE_BADGE, SHIM_SAVE_STRIP` | Expands Space resource registries for custom drillable minerals and Fabricator crafting while guarding cStrategy save persistence and mining drill RPCs. |
| 42 | `space-enhancement-mod` | Space Enhancement Mod | cherrytree370 | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY, SHIM_EDITOR_VALIDATION` | Relaxed warp-distance guards accommodate 1000 pc drives while hash-locking Lv12 empire combat tiers, Staff of Death tools, and diplomacy curves. |
| 43 | `interstellar-industries` | Interstellar Industries | Rav, Jaycemonde | `gameplay_sync` | Limits: `CUSTOM_SPICES=48`<br>Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Replaces hardcoded 6-spice tables with 32-bit resource IDs so all 40 custom science and trade commodities replicate accurately in co-op trade and colonies. |
| 44 | `unlimited-colonies-on-planet` | Spore-UnlimitedColoniesOnPlanet | materusPL | `gameplay_sync` | Limits: `COLONIES=64`<br>Shims: `SHIM_SPACE_STAGE` | Elevates per-planet colony replication buffers from vanilla 3 to 64 so dense multi-colony T3 worlds replicate without packet truncation. |
| 45 | `infinite-staff-of-life-kisutweaks` | Infinite Staff of Life & KisuTweaks | Kisutora | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Replicates energy-based infinite Staff of Life terraforming and rebalanced Space tool activations reliably while locking event tweaks to host authority. |
| 46 | `grox-archetype-mod` | Grox Archetype Mod (with Grox Parts) | Zarklord, Spore Community | `gameplay_sync` | Shims: `SHIM_PART_FALLBACK, SHIM_SPACE_STAGE, SHIM_SPACE_BADGE, SHIM_EDITOR_SERIALIZE` | Permits T0 planet habitation validation, syncs Grox diplomatic hostility matrices and star-destroying tools, and protects Grox cybernetic parts from fallback. |
| 47 | `project-worldcrafter` | Project Worldcrafter | MADPSI | `gameplay_sync` | Limits: `GA_PROPS=4096`<br>Shims: `SHIM_GA_STAGE, SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE` | Raises Galactic Adventures placed-prop limits to 4096 and relaxes 0.001%-to-giant prop scale validation across co-op Adventure Editor and play sessions. |
| 48 | `spore-adventure-checkpoints` | Spore-AdventureCheckpoints | Liskomato | `gameplay_sync` | Shims: `SHIM_GA_STAGE, SHIM_SAVE_STRIP` | Coordinates host-authoritative Act checkpoint restarts and synchronized adventure timers so guests never diverge onto a different Act after failure. |
| 49 | `spore-always-100-adventure-points` | Spore-Always100AdventurePoints | Liskomato | `gameplay_sync` | Shims: `SHIM_GA_STAGE, SHIM_SPACE_BADGE` | Aligns Captain XP adventure completion payouts under host progression policy so all party members earn consistent 100-point rewards. |
| 50 | `spore-adventure-text-limit-break` | Spore-AdventureTextLimitBreak | Liskomato | `gameplay_sync` | Limits: `GA_TEXT_BYTES=4096`<br>Shims: `SHIM_GA_STAGE, SHIM_EDITOR_SERIALIZE` | Raises GA dialogue, act description, and win/loss UTF-8 wire string ceilings from 192 bytes to 4096 bytes to prevent truncation during co-op sync. |
| 51 | `expanded-vanilla-party` | Expanded Vanilla Party (EVP v10.1) | artguk | `gameplay_sync` | Limits: `CITIES=16, COLONIES=16, NESTS=24, PACK_SIZE=8, TRIBE_POP=24`<br>Shims: `SHIM_EDITOR_VALIDATION, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_TRIBE_STAGE, SHIM_CIV_STAGE, SHIM_SPACE_STAGE, SHIM_MEM_LAA_WARN` | Enforces identical EVP package hashes across peers, relaxes multi-stage vanilla-plus caps, and handles paired fog-fix and high-res texture addons safely. |
| 52 | `forgottenspore` | ForgottenSpore | ForgottenSpore Team (DavoOnline) | `gameplay_sync` | Limits: `NESTS=24, PACK_SIZE=12, COLONIES=16`<br>Shims: `SHIM_EDITOR_VALIDATION, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_SPACE_STAGE, SHIM_MEM_LAA_WARN` | Hash-locks ForgottenSpore DBPF stage and economy overrides across peers while elevating nest/colony bounds and protecting custom unlocked parts. |
| 53 | `titanspore` | TitanSpore | TitanSpore Team (DavoOnline Archive) | `gameplay_sync` | Limits: `NESTS=32, PACK_SIZE=16, PLANET_RADIUS_SCALE=200`<br>Shims: `SHIM_CREATURE_STAGE, SHIM_SPACE_STAGE, SHIM_MEM_LAA_WARN, SHIM_SAVE_STRIP` | Elevates Creature herd, nest, and world-scale guards for TitanSpore's enlarged survival environments while enforcing strict peer DBPF parity. |
| 54 | `spore-beatuy-space-stage` | Spore-BeatuySpaceStage | codestlover | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE, SHIM_D3D9_GUARD` | Synchronizes Space Stage escort orders, defensive fighting Civ planets, red war skies, and Glow Generator hooks while chaining 2024 build detours safely. |
| 55 | `creepy-and-cute` | Creepy & Cute Parts Pack (BP1) | Maxis | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE` | Detects official BoosterPack_01 / BP1_Data presence per peer, disabling SporeCoop's 119-part and 48-paint lookalike tables only when every peer owns the DLC. |
| 56 | `himeric-engine` | Himeric Engine | Clicker95, Pluton Helleformer | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE, SHIM_MEM_LAA_WARN` | Preserves Himeric Engine's custom part tabs and gameplay-stat rigblocks on matching peers while applying ability-aware fallback on vanilla peers. |
| 57 | `project-replicant` | Project Replicant (RigidParts) | IHaveNoIdea (MADPSI) | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION` | Preserves replicated stackable creature, cell, and Grox morph variants across creation transfer and maps missing replicas cleanly to base vanilla parts. |
| 58 | `dinosaur-parts` | Dinosaur Parts Mod | tklarenb | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE` | Bypasses part substitution for prehistoric dinosaur and mammal meshes when all peers share the pack and falls back safely to nearest vanilla roles otherwise. |
| 59 | `drone-parts` | Drone Parts (New Drone Parts) | Deoxys_0 | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE, SHIM_MEM_LAA_WARN` | Preserves robotic specular-mapped rigblock parts on matching peers and prevents shader-missing bake faults on vanilla peers via safe fallback. |
| 60 | `dark-genetics` | Dark Genetics | CamBen | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE, SHIM_CREATURE_STAGE` | Keeps Dark Genetics extra spines, abilities, and test-drive animations intact across matching peers while guarding creature stat parity. |
| 61 | `deltas-paints` | Delta's Paints | DeltaShip | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE` | Preserves custom skinpaint effect IDs on matching peers and routes missing paint layers to SporeCoop's 0xFE-matched base skinpaint fallback table. |
| 62 | `the-smoother-smooth-parts` | The Smoother (Smooth Parts v2) | rob55rod | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE` | Transfers smooth muscle-blending rigblocks and spine scaling attachments verbatim between matching peers while falling back cleanly on vanilla clients. |
| 63 | `hidden-cell-parts` | Hidden Cell Parts (Revamped Cell Editor) | fungus3, Davo | `asset_compat` | Shims: `SHIM_PART_FALLBACK, SHIM_EDITOR_SERIALIZE` | Unlocks hidden and beta Maxis cell parts for symmetric peers while protecting asymmetric Cell Stage peers from unknown cell part bake faults. |
| 64 | `branching-evolution` | Branching Evolution (Flora Editor Reconstruction) | Splitwirez, Spore Community | `asset_compat` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Guards reconstructed Flora Editor creation validation and plant-asset serialization so custom flora creations transfer cleanly in Space and GA. |
| 65 | `davo-flora-editor` | Davo's Flora Editor | Davo | `asset_compat` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Permits legacy Flora Editor plant blueprints to pass creation serialization and prevents crashes when custom flora appear in co-op adventures or planets. |
| 66 | `togglestacker` | ToggleStacker | DogeisCut | `client_only` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION, SHIM_CHEAT_GUARD` | Marks the toggleable console-driven part stacker as client-only while keeping stacked creation output valid and share-safe across co-op peers. |
| 67 | `more-background-buttons` | More Background Buttons | emd4600 | `client_only` | Shims: `SHIM_D3D9_GUARD` | Exempts the expanded editor test-drive background grid layout from multiplayer mismatch checks and keeps UTFWin UI hooks conflict-free. |
| 68 | `better-editor-camera-alignment` | Better Editor Camera Alignment | Nonhuman, Valla-Chan | `client_only` | Shims: `SHIM_D3D9_GUARD` | Treats editor pedestal camera centering overrides as strictly client-only so builders can use centered framing in any co-op lobby. |
| 69 | `building-base-rotation` | Building Base Rotation (UPE Rotate Anything) | DVD, Spore Community | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION` | Preserves arbitrary 3-axis building base and roof rotation quaternions during Civ/Space city and GA building serialization without re-clamping. |
| 70 | `building-symmetry-asymmetry` | Building Symmetry & Free Asymmetry Mod | pacca, Spore Community | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION` | Preserves asymmetric and free-rotated building/vehicle part placements in creation transfer without triggering vanilla mirror-symmetry rejection. |
| 71 | `building-and-vehicle-fusion` | Building and Vehicle Fusion | DavoOnline Community | `asset_compat` | Shims: `SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Permits cross-group building, vehicle, and UFO part references to survive creation validation and sync cleanly across Civ, Space, and GA. |
| 72 | `spore-description-limit-break` | Spore-DescriptionLimitBreak | Liskomato | `client_only` | Limits: `GA_TEXT_BYTES=4096`<br>Shims: `SHIM_EDITOR_SERIALIZE` | Widens creation description metadata buffers up to 4096 bytes so long Sporepedia and adventure descriptions transfer without truncation. |
| 73 | `spore-effect-overrider` | Spore-EffectOverrider | VanillaCold | `asset_compat` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_GA_STAGE` | Preserves custom .effdir visual effect override mappings across GA adventure sharing and flags visual divergence when peers lack the effect pack. |
| 74 | `spore-modapi-launcher-kit` | Spore ModAPI Launcher Kit (Core Runtime) | emd4600, rob55rod, Spore-Community | `client_only` | Shims: `SHIM_D3D9_GUARD, SHIM_MEM_LAA_WARN` | Recognizes the core MSVC Detours ModAPI runtime as neutral host infrastructure, coordinates boot-order hook chaining, and scans mLibs for real mod payloads. |
| 75 | `spore-mod-loader` | SporeModLoader | Rosalie241 | `client_only` | Shims: `SHIM_D3D9_GUARD, SHIM_MEM_LAA_WARN` | Detects Rosalie241's dinput8.dll allocator-safe proxy loader as client-only infrastructure and inventories DLLs loaded from CoreLibs and ModLibs. |
| 76 | `spore-custom-asset-types` | Spore-CustomAssetTypes | VanillaCold | `gameplay_sync` | Shims: `SHIM_EDITOR_SERIALIZE, SHIM_EDITOR_VALIDATION, SHIM_SAVE_STRIP` | Requires symmetric framework presence across peers so custom non-vanilla asset type IDs serialize safely instead of failing SporeCoop's creation whitelist. |
| 77 | `spore-fix-online` | SporeFixOnline | Rosalie241 | `client_only` | Shims: `SHIM_D3D9_GUARD` | Exempts modern TLS/SSL Sporepedia login certificate patches as strictly client-only with zero impact on co-op LAN or P2P sessions. |
| 78 | `spore-truely-no-lod` | Spore-TruelyNoLOD | codestlover | `client_only` | Shims: `SHIM_D3D9_GUARD, SHIM_MEM_LAA_WARN` | Classifies full-distance mesh, foliage, shadow, and terrain rendering patches as client-only while warning on increased 32-bit VRAM/RAM load. |
| 79 | `spore-seamless-water` | Spore-SeamlessWater | codestlover | `client_only` | Shims: `SHIM_D3D9_GUARD` | Exempts client-side seamless ocean shader and water reflection hooks from gameplay mismatch checks while chaining D3D9 render hooks safely. |
| 80 | `spore-next-hd-planets` | Spore NEXT / High-Res Planets | franz, Spore Community | `client_only` | Shims: `SHIM_MEM_LAA_WARN` | Exempts high-resolution planet terrain, cloud, and atmosphere texture packs from lobby mismatch checks while monitoring 32-bit address space pressure. |
| 81 | `reshade-d3d9-wrapper` | ReShade / DXVK / dgVoodoo2 (d3d9 Graphics Wrapper) | crosire, doitsujin, Dege | `client_only` | Shims: `SHIM_D3D9_GUARD` | Guards SporeCoop's D3D9 Present/Reset vtable hooks and overlay bracket callbacks when third-party d3d9.dll post-processing or Vulkan wrappers are loaded. |
| 82 | `spore-auto-skip-intro` | Spore-AutoSkipIntro / No Intro Movies | Spore Community | `client_only` | Shims: `SHIM_D3D9_GUARD` | Marks opening movie skip packages and startup bypass DLLs as client-only so fast-booting players join standard lobbies with zero friction. |
| 83 | `spore-civ-drive` | Spore-CivDrive | codestlover | `gameplay_sync` | Shims: `SHIM_CIV_STAGE, SHIM_D3D9_GUARD` | Bridges direct WASD third-person land, sea, and air vehicle piloting inputs into host-authoritative Civilization vehicle position and shot sync. |
| 84 | `spore-civ-challenge` | Spore-CivChallenge | codestlover | `gameplay_sync` | Shims: `SHIM_CIV_STAGE` | Enforces symmetric hardcore Civ rules (3 turrets per city, 4 spice sources, no superweapons, gift caps) across all players via host authority. |
| 85 | `orbitspore` | OrbitSpore | DavoOnline Community | `gameplay_sync` | Limits: `PLANET_RADIUS_SCALE=200`<br>Shims: `SHIM_SPACE_STAGE` | Hash-locks orbital spacing, planet counts, and Space navigation tuning across peers while relaxing Space planetary scale bounds. |
| 86 | `simply-spice` | Simply Spice | Davo, AlastorGrey | `gameplay_sync` | Limits: `CUSTOM_SPICES=64`<br>Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Expands Space Stage spice registries to 64 distinct resource IDs so 50+ custom planet spice types replicate cleanly in trade and colony production. |
| 87 | `no-eco-disasters` | No Eco-Disasters | ThomasMHxDeaf, DavoOnline Community | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE` | Locks ecological collapse suppression to host Space Stage event authority so guests never spawn local ghost eco-disasters. |
| 88 | `less-pirate-raids` | Less Pirate Raids | ThomasMHxDeaf, DavoOnline Community | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE` | Keeps reduced Space Stage pirate raid timers host-authoritative so raid spawns remain identical across all players in the galaxy. |
| 89 | `no-joker-badge` | No Joker Badge | Davo, Spore Community | `gameplay_sync` | Shims: `SHIM_SPACE_BADGE, SHIM_NO_JOKER, SHIM_CHEAT_GUARD` | Synchronizes host cheat-badge policy so console commands do not asymmetrically stamp the achievement-locking Joker badge on co-op saves. |
| 90 | `planet-buster-no-grudge` | Planet Buster No Grudge (No Galactic Code) | AmyGold, Halogram | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Applies host-authoritative Galactic Code diplomacy overrides so Planet Buster strikes and Grox alliances produce identical empire standings across peers. |
| 91 | `faster-space-travel` | Faster Space Travel (Road Runner / Galactic Freedom) | Piri, BallLightning | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE` | Relaxes Space UFO velocity and Interstellar Drive parsec jump sanity bounds so high-speed ships and long-range warps sync without snap-back. |
| 92 | `infinite-colony-incredi-pak` | Infinite Colony Incredi-Pak | ThomasMHxDeaf, Nexus Community | `gameplay_sync` | Limits: `COLONIES=32`<br>Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Replicates energy-powered Colony Incredi-Pak deployments reliably across peers and raises per-planet colony sanity caps. |
| 93 | `spore-change-spice` | Spore-ChangeSpice | VanillaCold | `gameplay_sync` | Shims: `SHIM_CHEAT_GUARD, SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Host-gates the changeSpice console command and replicates mutated planet spice colors across all connected Space peers. |
| 94 | `sensible-ai-colonization` | Sad's Sensible AI Colonization | Sadicto | `gameplay_sync` | Shims: `SHIM_SPACE_STAGE, SHIM_SPACE_ECONOMY` | Keeps AI empire colonization expansion cadence and star-claiming rules host-authoritative with matching DBPF hashes across Space co-op sessions. |
| 95 | `999-spice-storage` | 999 Spice Storage (Expanded Cargo Capacity) | cce, Ixosis | `gameplay_sync` | Shims: `SHIM_SPACE_ECONOMY, SHIM_SPACE_STAGE` | Widens Space Stage ship cargo and colony spice storage stack validation beyond vanilla 99 units so large trade hauls replicate accurately. |
| 96 | `infinite-adventure-complexity` | Infinite Adventure Complexity | emd4600, DavoOnline Community | `gameplay_sync` | Limits: `GA_PROPS=4096`<br>Shims: `SHIM_GA_STAGE, SHIM_EDITOR_VALIDATION, SHIM_EDITOR_SERIALIZE` | Elevates GA Adventure Editor prop complexity limits to 4096 and enables chunked large-adventure transfer between co-op hosts and guests. |
| 97 | `adventure-slot-page-expander` | Spore-AdventureSlotPageExpander | Liskomato | `client_only` | Shims: `SHIM_GA_STAGE, SHIM_D3D9_GUARD` | Marks the expanded Adventure Editor palette grid as client-only while keeping shared Adventure Editor prop selection indices compatible with vanilla peers. |
| 98 | `captain-voice-diversity` | Spore-CaptainVoiceDiversity | Liskomato | `client_only` | Shims: `SHIM_GA_STAGE, SHIM_EDITOR_SERIALIZE` | Exempts restored sentient Captain voice selection as client-safe while preserving voice metadata keys in synced Captain and GA creations. |
| 99 | `animation-overrider` | Spore-AnimationOverrider | Liskomato | `gameplay_sync` | Shims: `SHIM_GA_STAGE, SHIM_CREATURE_STAGE` | Hooks GA custom .tlsa creature animation overrides so remote player captains and NPC actors play matching custom animation IDs in co-op. |
| 100 | `spore-new-captain-idle-animations` | Spore-NewCaptainIdleAnimations | Liskomato | `client_only` | Shims: `SHIM_GA_STAGE` | Classifies additional Captain idle animation loops as client-safe visual polish while keeping remote GA captain pose replication smooth. |
| 101 | `sporeeat-spainter` | SporeEat / Spainter / No Man's Spore (0.19.429) | luci the mad (xtrememoddingluciota27) | `gameplay_sync` | Limits: `NESTS=32, PLANET_RADIUS_SCALE=800, GA_PROPS=4096`<br>Shims: `SHIM_SPOREEAT, SHIM_D3D9_GUARD, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_CREATURE_STAGE, SHIM_SPACE_STAGE, SHIM_GA_STAGE, SHIM_CHEAT_GUARD, SHIM_MEM_LAA_WARN, SHIM_SAVE_STRIP` | Bridges SporeEat's 8x planets, terrain paint sheets, underwater/diving poses, food/build objects, and %LOCALAPPDATA%\SporeEat saves via SDK v1.1 blobs, world files, and puppet-ext hooks. |
| 102 | `ribosome` | Ribosome (Luau & C Script Extender + Graphics / Flora / glTF) | zillithegreat (NoahBPeterson) | `client_only` | Shims: `SHIM_RIBOSOME, SHIM_D3D9_GUARD, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK` | Chains D3D9 Present/Reset, FPS, borderless, and VEH handlers cleanly alongside version.dll/ribosome.dll/graphics.dll while bridging Flora Editor creations and Luau mods. |
| 103 | `spore-molecular-stage` | Spore Molecular Stage + Early Cell Stage Expansion | supercid87 | `gameplay_sync` | Shims: `SHIM_MOLECULAR, SHIM_EDITOR_SERIALIZE, SHIM_PART_FALLBACK, SHIM_SAVE_STRIP` | Intercepts pre-Cell Molecular and Early Cell stage transitions, custom microscopic entity spawns, and early-stage creation serialization across co-op peers. |

---

## 5. Adding Profile #104+ or Writing a Custom Shim

Before adding a new CompatHub profile or custom runtime shim, review the decision tree and hard
safety invariants in [`sdk/AGENTS.md`](../sdk/AGENTS.md#1-mod-classification-decision-tree) and
the complete SDK v1.1 API reference in [`docs/17-modding-sdk.md`](17-modding-sdk.md#12-domain-api-reference).

### Adding Profile #104+ to the Static Catalog

1. **Confirm uniqueness:** verify no existing slug (`#1..#103`) or filename pattern overlaps your
   target mod.
2. **Choose tight, collision-free patterns:** pick 2..6 lowercase stems/substrings (or exact
   `*.dll` basenames). Never match generic words (`mod`, `data`, `patch`, `fix`, `spore`) or
   vanilla stock packages.
3. **Append the `ModProfile` entry:** add the static `constexpr` `kPat_104[]` (and optional
   `kLim_104[]`) arrays and `ModProfile` record to `mods/compathub/compathub_entries_c.cpp` (or a
   new split table `compathub_entries_d.cpp` once `entries_c` grows), update `kCatalogCountC` in
   `mods/compathub/compathub_catalog.h`, and select only the minimal `stages_mask`, `limits`, and
   `shim_flags` genuinely required.
4. **Update host tests and docs:** add a canonical filename test case in `tests/compathub_tests.cpp`
   and append row `#104` to the matrix table above.

### Writing a New Runtime Shim (or Standalone SDK Mod)

* **Zero-edit centralized shim (CompatHub):** follow
  [Recipe 2 in `sdk/AGENTS.md`](../sdk/AGENTS.md#recipe-2-adding-a-profile-or-zero-edit-shim-to-modscompathub).
  Add a new `SHIM_*` bit in `compathub_catalog.h` only if none of the 19 existing flags fit, wire
  its hook registration behind `rt.shim_enabled(...)` inside the appropriate
  `compathub_shim_*.cpp` module (keeping zero idle overhead when unmatched), reset per-session state
  in `on_session_change(..., in_session=false)`, and release every hook/subscription in `shutdown()`.
* **Standalone SDK DLL or drop-in MSVC ModAPI bridge:** if you maintain the mod's source code
  directly, follow [Recipe 1 in `sdk/AGENTS.md`](../sdk/AGENTS.md#recipe-1-native-sdk-dll-or-direct-msvc-modapi-bridge)
  and the quickstart and SDK v1.1 guides in [`docs/17-modding-sdk.md`](17-modding-sdk.md#quickstart-guides)
  and [`docs/17-modding-sdk.md`](17-modding-sdk.md#sdk-v11-total-conversion-overhaul-extensions-sporeeat--spainter-blueprint).

### Verification Commands

Always keep build and temporary files inside the repository (`mkdir -p build/tmp && TMPDIR="$PWD/build/tmp"`):

```bash
mkdir -p build/tmp && export TMPDIR="$PWD/build/tmp"

# 1. Host ASan + UBSan + LSan catalog, matcher & shim unit tests
clang++ -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -Isdk/include -Imods/compathub \
    tests/compathub_tests.cpp mods/compathub/compathub_catalog.cpp \
    mods/compathub/compathub_entries_a.cpp mods/compathub/compathub_entries_b.cpp \
    mods/compathub/compathub_entries_c.cpp mods/compathub/compathub_shim_editor.cpp \
    mods/compathub/compathub_shim_stages.cpp -o build/tmp/compathub_tests
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./build/tmp/compathub_tests

# 2. 32-bit MinGW-Clang cross-compile check
MINGW_CXX="$(make -s toolchain-path)/bin/i686-w64-mingw32-clang++"
for f in compathub_catalog compathub_entries_a compathub_entries_b compathub_entries_c; do
    "$MINGW_CXX" -std=c++20 -O2 -Wall -Wextra -Werror -Isdk/include -Imods/compathub \
        -c "mods/compathub/${f}.cpp" -o "build/tmp/${f}.o"
done

# 3. Docs & em-dash lint
python3 tools/docs_lint.py
```

---

## 6. Official / Native SDK Mod Priority and Auto-Yield

Bundled `SporeCoop CompatHub` is strictly a **fallback compatibility layer** for third-party mods
that do not ship native SporeCoop integration. Whenever a mod developer builds official SporeCoop
SDK support into their mod (`SC_MOD_KIND_SDK_DLL`, `SC_MOD_KIND_HYBRID`, or an external MSVC
ModAPI DLL calling `sporecoop_try_connect(1)` + `register_mod(...)` with
`SC_MOD_KIND_MODAPI_BRIDGE`), CompatHub automatically yields so the official native mod always
takes strict priority and is never intercepted, overridden, or fought.

### Four-Layer Native-First Priority Architecture

1. **Zero-Config Auto-Yield by Mod ID or Display Name:**
   Before applying catalog profiles, CompatHub enumerates active loaded and enabled native SDK /
   ModAPI bridge mods via `get_mod_count()` / `get_mod_at()`. If a native mod's normalized `id` or
   `name` matches a catalog profile's slug, display name, or non-generic pattern stem (for example
   `luci.sporeeat` / `"SporeEat 0.20"` -> `#101 sporeeat-spainter`, `davo.dark-injection` /
   `"Dark Injection Native"` -> `#1 dark-injection`, `nedether.rattlerspore` -> `#41 rattlerspore`),
   that profile is automatically moved to `summary.yielded` and excluded from `summary.matched`,
   `summary.active_shims`, `summary.effective_limits`, tier counts, and `gameplay_digest64`.
   Disabled mods, unloaded mods, pure `.package` entries, external loaders, and unrelated native
   mods (such as `example.hello_coop`) never trigger yields.
2. **Explicit Profile and Subsystem Claims (`@claim:` Zero-ABI-Break Query):**
   `ScModApi::find_mod("@claim:<name>", &out_info)` resolves active claim owners across loaded,
   enabled non-package mods (case-insensitive ASCII match, skipping `sporecoop.compathub`; `@` is
   never a valid `mod_id` first character, preserving 100% `ScModApi` v1.1 ABI stability):
   * `compathub.yield.<slug>` or `compathub.native.<slug>`: yields the named catalog profile even
     when the native mod uses an unrelated `id` and `name`.
   * `compathub.yield.all` or `compathub.yield.*`: yields all CompatHub profiles globally.
   * **Subsystem claims** clear specific `ShimFlags` bits even for brand-new native mods not listed
     in the 103-mod catalog:

| Subsystem Claim(s) | Yielded `ShimFlags` Bit |
|---|---|
| `sporeeat.runtime` | `SHIM_SPOREEAT` |
| `editor.validation` | `SHIM_EDITOR_VALIDATION` |
| `editor.serialize` | `SHIM_EDITOR_SERIALIZE` |
| `editor.part_fallback` | `SHIM_PART_FALLBACK` |
| `space.colonies`, `space.overhaul` | `SHIM_SPACE_STAGE` |
| `space.economy` | `SHIM_SPACE_ECONOMY` |
| `space.badges` | `SHIM_SPACE_BADGE` |
| `space.no_joker` | `SHIM_NO_JOKER` |
| `ga.checkpoints`, `ga.overhaul` | `SHIM_GA_STAGE` |
| `creature.overhaul` | `SHIM_CREATURE_STAGE` |
| `tribe.overhaul` | `SHIM_TRIBE_STAGE` |
| `civ.overhaul` | `SHIM_CIV_STAGE` |
| `d3d9.depth`, `d3d9.overlay` | `SHIM_D3D9_GUARD` |
| `autosave.coordinator` | `SHIM_AUTOSAVE_GUARD` |
| `cheat.guard` | `SHIM_CHEAT_GUARD` |
| `save.strip` | `SHIM_SAVE_STRIP` |
| `ribosome.bridge` | `SHIM_RIBOSOME` |
| `molecular.stage` | `SHIM_MOLECULAR` |

3. **Fallback Hook Priority Law (`+500`) and Non-Clobbering Guards:**
   Because `modsdk_hooks` executes lower numeric priorities first, CompatHub registers all
   interception hooks across `compathub_shim_*.cpp` and lifecycle hooks at priority `+500`
   (`kCompatHubFallbackPriority`), while registering its admin diagnostic command (`compathub ...`)
   at `-100` (`kCompatHubAdminCmdPriority`) ahead of the `+500` cheat guard. Native mods at
   default priority `0` always run first, and CompatHub's `+500` handlers never overwrite prior
   native mutations in `SC_HOOK_PUPPET_POSE`, `SC_HOOK_PART_SUBSTITUTE`, `SC_HOOK_SPACE_BADGE`,
   `SC_HOOK_CIV_VEHICLE_SPAWN`, or `SC_HOOK_VALIDATION_POLICY`.
4. **Dynamic Hot-Yield Watch for Late-Loading ModAPI DLLs:**
   CompatHub maintains a fast fingerprint of registered non-package SDK mods and global yield
   claims, checking it on session/world/stage transitions and every `0.5s` inside `SC_HOOK_TICK`
   whenever `matched > 0 || yielded > 0` (keeping `SC_HOOK_TICK` unregistered for zero overhead on
   pure vanilla). When an external ModAPI DLL calls `register_mod()` after CompatHub has already
   booted, CompatHub hot-yields automatically, logs
   `[compathub] yielding profile '<slug>' to native SDK mod '<native_id>' (<reason>)`, releases
   elevated `SC_LIMIT_*` caps, unregisters superseded hooks, and reports `yielded=<N>` and
   `yield_map=...` in `compathub status` and `coop.mods diag`. When that native mod later calls
   `unregister_mod()`, CompatHub seamlessly resumes fallback.
