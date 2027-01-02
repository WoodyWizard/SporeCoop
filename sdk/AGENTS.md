# SporeCoop Modding SDK v1.1 - AI Coding Agent Playbook

Operational guide for AI coding agents, subagents, and engineers adapting external Spore mods
(native SDK DLLs, 32-bit MSVC Spore ModAPI bridges, Ribosome plugins, managed `.package` packs,
and zero-edit CompatHub shims) to work cleanly in SporeCoop multiplayer.

**Authoritative reference files (always read before writing code):**
* Public C99/C11 ABI header: [`sdk/include/sporecoop_mod_sdk.h`](include/sporecoop_mod_sdk.h)
  (`SC_MOD_ABI_VERSION = 1`, `SC_MOD_ABI_MINOR = 1`).
* Optional header-only C++17 wrapper: [`sdk/include/sporecoop_mod.hpp`](include/sporecoop_mod.hpp).
* Reference native SDK mod:
  [`sdk/examples/hello_coop_mod/hello_coop_mod.cpp`](examples/hello_coop_mod/hello_coop_mod.cpp) and
  [`sdk/examples/hello_coop_mod/mod.json`](examples/hello_coop_mod/mod.json).
* Full SDK developer manual and 50-mod porting matrix:
  [`docs/17-modding-sdk.md`](../docs/17-modding-sdk.md).
* Bundled CompatHub architecture and profile catalog:
  [`docs/18-compathub.md`](../docs/18-compathub.md).
* Repository safety and style rules (including zero `U+2014` em dashes): [`AGENTS.md`](../AGENTS.md).

**Target binary:** GOG 2024 / Steam EP1 (`dc04aee5`, `SporeApp.exe` 24,895,536 bytes) and its
4GB Large Address Aware (LAA) patched variant. Never target GOG 2016 (`922af7c7`).

## Contents

1. [Mod Classification Decision Tree](#1-mod-classification-decision-tree)
2. [Static Conflict Audit Checklist](#2-static-conflict-audit-checklist)
3. [Mod Source Pattern to SporeCoop SDK v1.1 Primitive Lookup Table](#3-mod-source-pattern-to-sporecoop-sdk-v11-primitive-lookup-table)
4. [Exact SDK v1.1 Reference: All 65 Hooks, 9 Limits, and 20 v1.1 Methods](#4-exact-sdk-v11-reference-all-65-hooks-9-limits-and-20-v11-methods)
5. [Two Integration Recipes](#5-two-integration-recipes)
   - [Official / Native SDK Mod Priority and Auto-Yield](#official--native-sdk-mod-priority-and-auto-yield)
6. [Hard Safety Invariants](#6-hard-safety-invariants)
7. [Step-by-Step Verification Checklist](#7-step-by-step-verification-checklist)

---

## 1. Mod Classification Decision Tree

Before writing a single line of C/C++, classify the external mod using the decision tree below.
Always choose the **lowest-complexity tier** that preserves co-op correctness: never write custom
DLL code for a pure `.package` mod that works zero-code.

```text
START: Inspect the external mod's shipped files (.package, .dll, .sporemod, mLibs/, config)
  |
  +--> Does it ONLY change local visuals, textures, LOD, shaders, UTFWin skins (.spui),
  |    audio, camera bounds, Discord RPC, Steam Input, or single-client crash/UI fixes?
  |      YES --> TIER 1: Client-Only (`SC_MOD_TIER_CLIENT_ONLY` / "client_only")
  |              - Zero peer mismatch; never blocks matchmaking.
  |              - If it hooks D3D9 Reset/SetDepthStencilSurface or autosaves, add a tiny
  |                guard via Recipe 1 (`d3d_inside_overlay()`, `SC_HOOK_D3D_RESET`,
  |                `autosave_inhibit`) or a CompatHub profile (Recipe 2).
  |
  +--> Does it ONLY ship DBPF `.package` files adding custom rigblock parts, paints, or
  |    cosmetic editor assets (no `.dll`, no gameplay `.prop` rule changes)?
  |      YES --> TIER 2A: Parts / Assets (`SC_MOD_TIER_ASSET_COMPAT` / "asset_compat",
  |              `kind: "package"`)
  |              - Zero C++ required: wrap with `mod.json` in `mods/coop_mods/<id>/`.
  |              - 1:1 fidelity when all peers share the pack; automatic `partprops`
  |                lookalike fallback when asymmetric.
  |              - Register `ScPartFallbackHint` (in CompatHub or companion DLL) ONLY if
  |                parts are invisible connectors, floating effects, or custom shaders.
  |
  +--> Does it ONLY ship DBPF `.package` files modifying gameplay `.prop` tuning (DNA,
  |    damage, nests, pack size, tribe pop, civ cities, spices, space tools, GA props)?
  |      YES --> TIER 2B: `.package` Tuning (`SC_MOD_TIER_GAMEPLAY_SYNC` / "gameplay_sync",
  |              `kind: "package"`)
  |              - Zero C++ required: `mod.json` hashes `.package` records into `CAP_MODS`
  |                (`dbpf_gameplay_hash`) so Host/Guest mismatch policy catches drift.
  |              - If the `.prop` tuning exceeds vanilla caps (cities > 10, colonies > 3,
  |                nests > 16, pack > 3, tribe > 12, GA props > 512, spices > 6, etc.),
  |                pair with a CompatHub profile calling `limit_guard_request` (Recipe 2).
  |
  +--> Does it ship a 32-bit C/C++ DLL (MSVC ModAPI `.sporemod`, Ribosome plugin, or new
  |    native SporeCoop DLL) modifying simulation, commands, saves, or custom UI?
  |      |
  |      +--> Do you control / can you patch the mod's source code?
  |      |      YES --> TIER 3A: Direct Integration (Recipe 1)
  |      |              - New co-op-first mod: Native SDK DLL (`SC_MOD_KIND_SDK_DLL`,
  |      |                exports `sporecoop_mod_main` + `sporecoop_mod_can_unload`).
  |      |              - Existing MSVC ModAPI / Ribosome DLL: Drop-in Bridge
  |      |                (`SC_MOD_KIND_MODAPI_BRIDGE` or `SC_MOD_KIND_HYBRID`, calls
  |      |                `sporecoop_try_connect(SC_MOD_ABI_VERSION)` with `NULL` solo
  |      |                fallback).
  |      |
  |      +--> Must the original third-party binary remain UNMODIFIED (or is it a known
  |           ecosystem mod / total conversion like SporeEat, Dark Injection, SRNS,
  |           Solar Spore, Ribosome, Molecular Stage)?
  |             YES --> TIER 3B: Zero-Edit CompatHub Profile / Shim (Recipe 2)
  |                     - Add a profile + runtime shim inside `mods/compathub/`
  |                       (`sporecoop.compathub`), using SDK v1.1 primitives (`blob_*`,
  |                       `world_file_*`, `puppet_set_local_ext`, `SC_HOOK_PUPPET_POSE`,
  |                       `world_obj_*`, `creation_sidecar_*`, `d3d_inside_overlay`,
  |                       `SC_HOOK_D3D_RESET`, `limit_guard_request`).
```

### Manifest ID and Tier Quick Rules

* Third-party `id` format: `^[a-z0-9][a-z0-9._-]{1,35}$` (2..36 chars, no `..`).
* **Reserved namespace:** `sporecoop` and `sporecoop.*` are reserved for bundled/internal
  SporeCoop components (such as `sporecoop.compathub`). Third-party mods MUST use their own
  prefix (e.g., `author.mod-name`), enforced by `tools/mod_validate.py`.
* `kind` values: `"sdk_dll"` (`SC_MOD_KIND_SDK_DLL`), `"modapi_bridge"`
  (`SC_MOD_KIND_MODAPI_BRIDGE`), `"package"` (`SC_MOD_KIND_PACKAGE`), `"hybrid"`
  (`SC_MOD_KIND_HYBRID`), `"external_loader"` (`SC_MOD_KIND_EXTERNAL_LOADER`).
* `tier` values: `"client_only"` (`SC_MOD_TIER_CLIENT_ONLY = 0`), `"asset_compat"`
  (`SC_MOD_TIER_ASSET_COMPAT = 1`), `"gameplay_sync"` (`SC_MOD_TIER_GAMEPLAY_SYNC = 2`).

---

## 2. Static Conflict Audit Checklist

Before adapting any external mod, scan its source tree (or disassembly/symbols) against every
item below. Every unchecked conflict will cause crashes, silent desyncs, or corrupted saves.

### 2.1 Hook & Detour Collisions (MinHook vs. Microsoft Detours)

`sporekit/hooks.cpp` allows **only one MinHook per target VA** (a second `hook_create` fails with
`MH_ERROR_ALREADY_CREATED`), and `coop.dll` already owns 500+ gameplay hooks. Microsoft Detours
(`DetourAttach` in ModAPI DLLs) chaining onto the same prologue can double-fire, skip SporeCoop's
trampoline, or corrupt registers.

Audit the mod for raw detours on these high-contention targets and **replace them with SDK hooks**:

| Contested Engine Target | Why It Conflicts | Required SporeCoop Replacement |
|---|---|---|
| `TakeDamage` (Cell / Creature / Building / Vehicle / UFO) | `coop.dll` gates guest damage and forwards host-authoritative deltas | `SC_HOOK_CELL_DAMAGE`, `SC_HOOK_CREATURE_DAMAGE`, `SC_HOOK_DAMAGE_GENERIC` |
| `App::cCreatureModeStrategy::ExecuteAction` | `coop.dll` intercepts player/AI creature actions | `SC_HOOK_CREATURE_ACTION` (`ScEvCreatureAction`, supports `SC_HOOK_BLOCK`) |
| `Anim::AnimatedCreature::PlayAnimation` / `PlayAnim*` | `coop.dll` broadcasts local anims and drives remote puppets | `SC_HOOK_PLAY_ANIMATION` (`ScEvPlayAnimation`, mutable `anim_id`/`loop`, `SC_HOOK_BLOCK`) |
| `IDirect3DDevice9::Present` (vtable 17) | `sporekit.dll` + Ribosome wrap `Present` for F9 overlay & AA | `SC_HOOK_OVERLAY` + `ui_overlay_text` / `ui_overlay_tris` / `ui_world_to_screen` |
| `IDirect3DDevice9::Reset` (vtable 16) | `sporekit.dll` manages device lost/reset sequencing | `SC_HOOK_D3D_RESET` (`ScEvD3dReset`, `phase = 0` before, `1` after) |
| `IDirect3DDevice9::SetDepthStencilSurface` | SporeCoop unbinds/restores depth during Cosmic Glass overlay | Check `api->d3d_inside_overlay() != 0` and pass through unmodified |
| `SaveGame` / `COMSerializer::Write` / `IBakeManager::Get` | `coop.dll` strips puppets/ephemeral keys and syncs creations | `SC_HOOK_SAVE_BEFORE`, `SC_HOOK_SAVE_AFTER`, `SC_HOOK_SAVE_STRIP_OBJ`, `SC_HOOK_SAVE_STRIP_KEY`, `SC_HOOK_CREATION_BAKE`, `SC_HOOK_CREATION_SERIALIZE` |
| `AbilityBar_Use` / Space tool use / `SimUpdate` | `coop.dll` mediates combat, tools, and Cell ticks | `SC_HOOK_CREATURE_ABILITY_USE`, `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_CELL_STEP` |
| `SHGetFolderPathW` (profile / save redirection) | SporeKit `-sporekit-profile` redirects profile dirs in test/multi-instance runs | Never override `SHGetFolderPathW`; use `store_put_world`, `world_file_put`, `config_set_*` |

At runtime, verify `api->get_hook_collision_count() == 0` and zero `MH_ERROR` lines in
`mods/logs/sporekit.log`.

### 2.2 Local Saves, Sidecar Files, and Disk I/O

* **NEVER write sidecar files into `<AppData>\Spore\Games\GameN\`:** SporeCoop copies entire
  save-slot folders over the network on world share, and the engine holds live handles to the
  loaded slot.
* **Small per-world / per-player state (<= 32 KiB per mod):** migrate to `store_put_world` /
  `store_get_world` and `store_put_player` / `store_get_player` (backed by
  `Games-sporecoop-store\<slot>\<planet>.txt` under feature `"mod.<id>"`, preserved verbatim when
  the mod is temporarily disabled).
* **Large binary per-world data (<= 4 MiB per file, <= 32 MiB per mod per world):** migrate from
  `%LOCALAPPDATA%\<Mod>\` or loose save files to `world_file_put` / `world_file_get` /
  `world_file_delete` (strict traversal-safe keys `^[a-zA-Z0-9._-]{1,64}$`).
* **Local client preferences:** migrate to `config_get_int` / `config_set_int` /
  `config_get_str` / `config_set_str` (`mods/coop_mods/<id>/config.ini`) or F9 declarative options
  (`ui_register_option`).
* **External autosave timers** (e.g., `SporeAutoSave`): pause on guests (`!is_solo() && !is_host()`)
  or coordinate via `autosave_inhibit` and `SC_HOOK_SAVE_BEFORE` / `SC_HOOK_SAVE_AFTER`.

### 2.3 Hardcoded Vanilla Limits vs. `limit_guard_request`

Audit whether the mod raises any vanilla count or size bound. If it does, call
`api->limit_guard_request(self, kind, requested_cap, &effective_cap)` during init so SporeCoop's
sanitizers and caps adapt cooperatively (effective cap = max across all loaded mods, clamped to
the hard safety ceiling, automatically released on unload). See all 9 `ScLimitKind` values in
[Section 4.2](#sdk-limit-kinds).

### 2.4 Guest Local Mutations vs. Host Authority

Audit every code path where the mod mutates world state (spawns NPCs/props, awards DNA/food/money,
changes diplomacy/terraforming, alters adventure acts/checkpoints, runs console cheats):
* **Gate simulation authority:** run authoritative mutations only when `is_solo() || is_host()`
  (`sc::Bridge::is_authoritative()`).
* **Guest requests -> Host validation -> Host broadcast:** on a guest, send an intent packet to
  the host via `net_send_to_host`; let the host validate, apply, and replicate via `net_broadcast`,
  `sync_kv_set`, `entity_set_ext_state`, or `world_obj_upsert`.
* **Never trust guest wire payloads blindly:** validate peer ID, range, finite floats, and
  ownership on the host. Use `SC_NET_CH_HOST_ONLY_SEND` on host-only broadcast channels.
* **Cheat commands:** gate via `SC_HOOK_CHEAT_COMMAND` (`SC_HOOK_BLOCK` on unauthorized guests).

### 2.5 Ephemeral Entities, Raw Pointers, Hotkeys, and 32-Bit Memory

* **Ephemeral spawned objects / temp keys:** strip before save via `SC_HOOK_SAVE_STRIP_OBJ` and
  `SC_HOOK_SAVE_STRIP_KEY`.
* **Raw `void*` game pointers:** never cache across frames; convert with `entity_from_raw` and
  re-resolve each frame with `entity_resolve` / `entity_is_live` (`ScEntityHandle`).
* **Keyboard shortcuts:** register via `input_register_hotkey` (`ScKeyModMask`) instead of raw
  `GetAsyncKeyState` polling to avoid collisions with F9 / Chat chords.
* **High-res textures / large part packs:** query `get_memory_status` (`ScMemoryStatus`); warn
  when `laa_enabled == 0` or `severity != SC_MEM_OK` (`SC_MEM_WARN` / `SC_MEM_CRITICAL`).

---

## 3. Mod Source Pattern to SporeCoop SDK v1.1 Primitive Lookup Table

Use this table to map any pattern found in an external Spore mod directly to the exact SDK v1.1
primitive (all 12 API domains + all 6 v1.1 total-conversion extensions).

| Mod Source Pattern | Domain / Extension | SporeCoop SDK v1.1 Primitive(s) |
|---|---|---|
| Detect SporeCoop at runtime without linking a `.lib` | Entry / Bridge | `sporecoop_try_connect(SC_MOD_ABI_VERSION)` / `sporecoop_try_connect_ex` / `sc::Bridge::try_connect()` |
| Register external ModAPI / Ribosome mod + claims + deps | Domain 1 | `register_mod`, `unregister_mod`, `ScModInfo`, `ScModDescriptor` |
| Inspect other installed mods or peer compatibility state | Domain 1 | `get_mod_count`, `get_mod_at`, `find_mod`, `peer_mod_status`, `ScModQueryInfo`, `ScPeerModInfo` |
| Check solo vs. host vs. guest, stage, world, Rivals mode | Domain 2 | `get_session_info`, `is_host`, `is_solo`, `current_stage`, `is_rivals_mode`, `get_peer_count`, `get_peer_info`, `get_local_player_key` |
| Send custom mod RPCs / events between players | Domain 3 | `net_register_channel`, `net_unregister_channel`, `net_set_handler`, `net_send_to_peer`, `net_send_to_host`, `net_broadcast` (<= `SC_NET_MAX_RELIABLE_BYTES = 65535`, unreliable <= `SC_NET_MAX_UNRELIABLE_BYTES = 1140`) |
| Replicate host-authoritative mod config or global state | Domain 3 | `sync_kv_set`, `sync_kv_get`, `sync_kv_subscribe`, `sync_kv_unsubscribe` |
| Safely track a live Spore `cGameData*` across frames | Domain 4 | `entity_from_raw`, `entity_resolve`, `entity_is_live`, `ScEntityHandle` |
| Map a Spore object to/from SporeCoop's replicated `net_id` | Domain 4 | `entity_get_net_id`, `entity_by_net_id` |
| Attach synced custom data (e.g. Epic scale, mineral node) to a replicated entity | Domain 4 | `entity_set_ext_state`, `entity_get_ext_state`, `entity_subscribe_ext_state`, `entity_unsubscribe_ext_state` |
| Raise vanilla caps (cities, colonies, nests, pack, tribe, GA props/text, planet radius, spices) | Domain 4 | `limit_guard_request` (`ScLimitKind`: all 9 kinds in Section 4.2) |
| Intercept gameplay, combat, stage, editor, save, or chat events | Domain 5 | `hook_add`, `hook_remove`, `ScHookId` (all 65 hooks in Section 4.1), `ScHookResult` |
| Persist small per-world or per-player mod campaign data (<= 32 KiB) | Domain 6 | `store_put_world`, `store_get_world`, `store_put_player`, `store_get_player` (`SC_STORE_MAX_MOD_BYTES = 32768`) |
| Read/write local per-mod INI preferences | Domain 6 | `config_get_int`, `config_set_int`, `config_get_str`, `config_set_str` |
| Suppress SporeCoop autosave during multi-step work or coexist with external autosaver | Domain 6 | `autosave_inhibit` + `SC_HOOK_SAVE_BEFORE` / `SC_HOOK_SAVE_AFTER` |
| Inspect DBPF hashes, mounted packages (`BP1`/`BP2`), or `mLibs/*.package` | Domain 7 + v1.1 | `dbpf_gameplay_hash`, `dbpf_package_count`, `dbpf_package_info` (`ScPackageInfo`, `ScPackageSource`) |
| Teach fallback engine how to substitute/omit custom rigblocks | Domain 7 | `part_register_fallback_hint` (`ScPartFallbackHint`, `ScPartHintFlags`) + `SC_HOOK_PART_SUBSTITUTE` |
| Record UPE / runtime `PropertyList` patches into gameplay digest, or read/write props | Domain 7 | `prop_override_audit_add`, `prop_get_u32`, `prop_set_u32`, `prop_get_f32`, `prop_set_f32` |
| Show toasts, post chat, add HUD line, expose settings in F9 Mods tab | Domain 8 | `ui_notify`, `ui_chat_post`, `ui_hud_set_line`, `ui_register_option`, `ui_get_option_int`, `ui_set_option_int` (`sc::OptionBuilder`) |
| Draw 2D text/shapes or project 3D markers in the D3D9 overlay | Domain 8 | `SC_HOOK_OVERLAY` + `ui_overlay_text`, `ui_overlay_tris`, `ui_world_to_screen` |
| Bind mod hotkeys and localize UI strings (`en`/`ru`/`hu`/`es`/`zh`) | Domain 8 | `input_register_hotkey`, `input_unregister_hotkey`, `i18n_get_lang`, `i18n_register_string`, `i18n_tr` |
| Marshal engine/UTFWin/DBPF calls off `Present()` or worker threads | Domain 9 | `inside_frame`, `run_outside_frame`, `run_on_main` |
| Resolve verified EP1 symbols or rebase `0x00400000` VAs | Domain 10 | `sym_lookup`, `rebase` |
| Log to `sporekit.log`, attach crash-report state, monitor 32-bit VA / hook collisions | Domains 11-12 | `log`, `diag_set_context`, `get_memory_status`, `get_hook_collision_count`, `time_seconds`, `frame_index`, `get_coop_version` |
| Sync large binary assets (<= 8 MiB, e.g. Spainter DDS paint sheets `dibujos/sheet_*.dds`) | **v1.1 Ext 1** | `blob_publish`, `blob_request`, `blob_has`, `blob_read` (`SC_BLOB_MAX_BYTES = 8 MiB`, `ScBlobStatus`) |
| Persist large binary per-world files (<= 4 MiB/file, 32 MiB/mod/world, replacing `%LOCALAPPDATA%` saves) | **v1.1 Ext 2** | `world_file_put`, `world_file_get`, `world_file_delete` (`SC_WORLD_FILE_MAX_BYTES`, `SC_WORLD_FILE_MAX_MOD_BYTES`) |
| Sync custom creature locomotion/emotes (diving, flight, sleep, grab) at 20 Hz without terrain snap | **v1.1 Ext 3** | `puppet_set_local_ext`, `puppet_get_peer_ext` (`ScPuppetExtState`) + `SC_HOOK_PUPPET_POSE` (`override_pos`/`quat`/`anim`, `skip_ground_clamp`) + `SC_HOOK_CREATURE_ACTION` + `SC_HOOK_PLAY_ANIMATION` |
| Replicate non-vanilla Build-mode props, dropped food, or Space planet fauna (<= 4096/mod) | **v1.1 Ext 4** | `world_obj_upsert`, `world_obj_remove`, `world_obj_get`, `world_obj_list`, `world_obj_subscribe`, `world_obj_unsubscribe` (`ScWorldObjectState`, `ScWorldObjEvent`, `SC_WOBJ_MAX_CUSTOM_BYTES = 512`) |
| Attach per-creation Traits (+) metadata (<= 8 KiB) + linked DDS blob hash to creation sync | **v1.1 Ext 5** | `creation_sidecar_set`, `creation_sidecar_get`, `creation_sidecar_subscribe`, `creation_sidecar_unsubscribe` (`ScCreationSidecarInfo`, `SC_SIDECAR_MAX_META_BYTES = 8192`) |
| Coexist with D3D9 depth-buffer / post-FX shaders (EatDepth, ReShade) and device resets | **v1.1 Ext 6** | `d3d_inside_overlay()` + `SC_HOOK_D3D_RESET` (`ScEvD3dReset`) |
| Support mega-overhauls shipping hundreds of `mLibs/*.package` archives | **v1.1 Ext 6** | Automatic `mLibs/*.package` discovery + paginated `MSG_MOD_MANIFEST` (up to 16 pages / 4,096 entries) |

---

## 4. Exact SDK v1.1 Reference: All 65 Hooks, 9 Limits, and 20 v1.1 Methods

All identifiers below are verified 1:1 against [`sdk/include/sporecoop_mod_sdk.h`](include/sporecoop_mod_sdk.h)
and [`sdk/include/sporecoop_mod.hpp`](include/sporecoop_mod.hpp).

### 4.1 All 65 `ScHookId` Values (`1..65`, `SC_HOOK_COUNT = 66`)

Listeners run in ascending `priority` order (`-100` pre, `0` normal, `+100` post; FIFO on ties)
and return `SC_HOOK_CONTINUE (0)`, `SC_HOOK_MODIFIED (1)`, or `SC_HOOK_BLOCK (2)`.

| ID | `ScHookId` | Event Struct | Group | Key Behavior / Mutable Fields |
|---:|---|---|---|---|
| 1 | `SC_HOOK_SESSION_START` | `ScEvSessionStart` | Lifecycle | `role`, `local_peer_id`, `peer_count`, `is_rivals` |
| 2 | `SC_HOOK_SESSION_END` | `ScEvSessionEnd` | Lifecycle | `reason` (`0=leave`, `1=disconnect`, `2=kicked`, `3=unload`, `4=shutdown`) |
| 3 | `SC_HOOK_WORLD_ENTER` | `ScEvWorldEnter` | Lifecycle | `world_id`, `stage`, `is_host`, `is_resumed`, `world_name` |
| 4 | `SC_HOOK_WORLD_CHANGE` | `ScEvWorldChange` | Lifecycle | `prev_world_id`, `new_world_id`, `new_world_name` |
| 5 | `SC_HOOK_STAGE_CHANGE` | `ScEvStageChange` | Lifecycle | `prev_stage`, `new_stage`, `prev_raw_mode`, `new_raw_mode` |
| 6 | `SC_HOOK_PLAYER_JOIN` | `ScEvPlayerJoin` | Lifecycle | `peer_id`, `is_host`, `has_mod_cap`, `player_name`, `player_key` |
| 7 | `SC_HOOK_PLAYER_LEAVE` | `ScEvPlayerLeave` | Lifecycle | `peer_id`, `reason`, `player_key` |
| 8 | `SC_HOOK_TICK` | `ScEvTick` | Lifecycle | End of phase 7; `stage`, `now_seconds`, `dt_seconds`, `frame_index` |
| 9 | `SC_HOOK_WORLD_TICK` | `ScEvWorldTick` | Lifecycle | Pre-stage phase 4; `stage`, `world_id`, `now_seconds`, `dt_seconds` |
| 10 | `SC_HOOK_OVERLAY` | `ScEvOverlay` | Lifecycle | Valid window for `ui_overlay_text` / `ui_overlay_tris`; `screen_w`, `screen_h` |
| 11 | `SC_HOOK_SAVE_BEFORE` | `ScEvSaveBefore` | Lifecycle | Bracket before `SaveGame` (`world_id`, `is_autosave`, `is_host`) |
| 12 | `SC_HOOK_SAVE_AFTER` | `ScEvSaveAfter` | Lifecycle | Bracket after `SaveGame` (`wrote_ok`, `is_autosave`) |
| 13 | `SC_HOOK_CELL_STEP` | `ScEvCellStep` | Cell | Post-`SimUpdate` (`cell_count`, `dt_seconds`, `held`) |
| 14 | `SC_HOOK_CELL_MODEL_KEY` | `ScEvCellModelKey` | Cell | Mutable `model_key` override (`SC_HOOK_MODIFIED`) |
| 15 | `SC_HOOK_CELL_DAMAGE` | `ScEvCellDamage` | Cell | Mutable `damage`, blockable (`SC_HOOK_BLOCK`) |
| 16 | `SC_HOOK_CELL_PART_UNLOCK` | `ScEvCellPartUnlock` | Cell | `peer_id`, `part_key` |
| 17 | `SC_HOOK_CREATURE_DAMAGE` | `ScEvCreatureDamage` | Creature | Mutable `damage`, blockable; `attacker`/`victim` handles & net IDs |
| 18 | `SC_HOOK_CREATURE_DNA_GAIN` | `ScEvCreatureDnaGain` | Creature | Positive DNA gains; mutable `amount`, blockable |
| 19 | `SC_HOOK_CREATURE_ABILITY_USE` | `ScEvCreatureAbilityUse` | Creature | Blockable (`cooldown_sec`/`energy_cost` advisory) |
| 20 | `SC_HOOK_CREATURE_SOCIAL_RESULT` | `ScEvCreatureSocialResult` | Creature | Mutable `dna_reward`, `outcome`, `species_key` |
| 21 | `SC_HOOK_CREATURE_PART_UNLOCK` | `ScEvCreaturePartUnlock` | Creature | `part_lo`, `part_hi`, `source` (`0=bone_pile`, `1=alpha`, `2=sync`, `3=mod`) |
| 22 | `SC_HOOK_CREATURE_KO_REVIVE` | `ScEvCreatureKoRevive` | Creature | Mutable `downed_timer_sec` when `state == 1`, blockable |
| 23 | `SC_HOOK_NPC_LIFECYCLE` | `ScEvNpcLifecycle` | Creature | `action` (`0=spawn`, `1=death`, `2=despawn`, `3=pickup`, `4=drop`) |
| 24 | `SC_HOOK_TRIBE_COMMAND` | `ScEvTribeCommand` | Tribe | Command interception, blockable |
| 25 | `SC_HOOK_TRIBE_BUILDING` | `ScEvTribeBuilding` | Tribe | Place/destroy/upgrade (`action`), blockable |
| 26 | `SC_HOOK_TRIBE_STANCE` | `ScEvTribeStance` | Tribe | Mutable `new_stance`, blockable |
| 27 | `SC_HOOK_TRIBE_FOOD_DELTA` | `ScEvTribeFoodDelta` | Tribe | Mutable `delta`, blockable |
| 28 | `SC_HOOK_TRIBE_GRADUATE` | `ScEvTribeGraduate` | Tribe | `outcome_card`, blockable before graduation finish |
| 29 | `SC_HOOK_CIV_CITY_EVENT` | `ScEvCivCityEvent` | Civ | `action` (`0=capture`, `1=buy`, `2=convert`, `3=founded`, `4=building`) |
| 30 | `SC_HOOK_CIV_SUPERWEAPON` | `ScEvCivSuperweapon` | Civ | Superweapon launch, blockable |
| 31 | `SC_HOOK_CIV_WALLET_DELTA` | `ScEvCivWalletDelta` | Civ | Mutable `delta`, blockable |
| 32 | `SC_HOOK_CIV_DESIGN` | `ScEvCivDesign` | Civ | `slot_kind` (`0..7`), `design_key` |
| 33 | `SC_HOOK_CIV_VEHICLE_SPAWN` | `ScEvCivVehicleSpawn` | Civ | Mutable `allow_out_of_bounds`, blockable |
| 34 | `SC_HOOK_SPACE_STAR_ENTER` | `ScEvSpaceStarEnter` | Space | `star_id`, `planet_id`, `planet_count` |
| 35 | `SC_HOOK_SPACE_TOOL_USE` | `ScEvSpaceToolUse` | Space | Blockable (`energy_cost`/`cooldown_sec`/`ammo_consumed` advisory) |
| 36 | `SC_HOOK_SPACE_TERRAFORM` | `ScEvSpaceTerraform` | Space | Mutable `temp_delta` / `atmo_delta`, water blockable |
| 37 | `SC_HOOK_SPACE_COLONY` | `ScEvSpaceColony` | Space | Blockable; `allow_t0_colony` advisory |
| 38 | `SC_HOOK_SPACE_DIPLOMACY` | `ScEvSpaceDiplomacy` | Space | Mutable `relation_delta`, blockable |
| 39 | `SC_HOOK_SPACE_TRADE` | `ScEvSpaceTrade` | Space | 32-bit `resource_id`, mutable `unit_price`, blockable |
| 40 | `SC_HOOK_SPACE_BADGE` | `ScEvSpaceBadge` | Space | Mutable `is_joker_lock` (set `0` to suppress), blockable |
| 41 | `SC_HOOK_ADV_ACT_CHANGE` | `ScEvAdvActChange` | GA | `prev_act`, `new_act`, `adventure_key` |
| 42 | `SC_HOOK_ADV_STATE` | `ScEvAdvState` | GA | `old_state`, `new_state` (`0..4`), blockable |
| 43 | `SC_HOOK_ADV_GOAL` | `ScEvAdvGoal` | GA | Mutable `progress`, `completed`, blockable |
| 44 | `SC_HOOK_ADV_CHECKPOINT` | `ScEvAdvCheckpoint` | GA | `action` (`0=save`, `1=restore`), mutable `act_index`, blockable |
| 45 | `SC_HOOK_ADV_REWARD` | `ScEvAdvReward` | GA | `captain_points` (advisory), `adventure_key` |
| 46 | `SC_HOOK_ADV_EDITOR_OP` | `ScEvAdvEditorOp` | GA | `op_kind` (`0..5`), mutable `scale`, `prop_count`, `text_bytes`, blockable |
| 47 | `SC_HOOK_EDITOR_ENTER` | `ScEvEditorEnter` | Editor | `editor_id`, `stage`, `is_host` |
| 48 | `SC_HOOK_EDITOR_EXIT` | `ScEvEditorExit` | Editor | `editor_id`, `saved`, `creation_key` |
| 49 | `SC_HOOK_CREATION_BAKE` | `ScEvCreationBake` | Editor | `creation_key`, `part_count`, `payload_bytes`, `is_remote_puppet` |
| 50 | `SC_HOOK_CREATION_SERIALIZE` | `ScEvCreationSerialize` | Editor | `direction` (`0=outbound_pack`, `1=inbound_unpack`), `flags`, `data`/`data_len` |
| 51 | `SC_HOOK_PART_SUBSTITUTE` | `ScEvPartSubstitute` | Editor | Mutable `replacement_part` / `omit_part` (`SC_HOOK_MODIFIED`) |
| 52 | `SC_HOOK_VALIDATION_POLICY` | `ScEvValidationPolicy` | Editor | `check_kind` (`0=force_save`, `1=complexity`, `2=scale_bounds`, `3=bone_graph`), mutable `allow` |
| 53 | `SC_HOOK_DAMAGE_GENERIC` | `ScEvDamageGeneric` | System | Cross-stage damage filter; mutable `damage`, blockable |
| 54 | `SC_HOOK_RESOURCE_REGISTER` | `ScEvResourceRegister` | System | 32-bit `resource_id`, `category`, mutable `base_value` |
| 55 | `SC_HOOK_TRANSACTION` | `ScEvTransaction` | System | Cross-stage ledger; `currency_id`, mutable `int64_t delta`, blockable |
| 56 | `SC_HOOK_DIPLOMACY_DELTA` | `ScEvDiplomacyDelta` | System | Cross-stage faction delta; mutable `delta`, blockable |
| 57 | `SC_HOOK_STAGE_VOTE` | `ScEvStageVote` | System | `vote_round`, `vote_flags`, `target_editor`, `active`, `seconds_left` |
| 58 | `SC_HOOK_CHEAT_COMMAND` | `ScEvCheatCommand` | System | `command`, `args`, `is_remote`, blockable (`SC_HOOK_BLOCK`) |
| 59 | `SC_HOOK_CHAT_MESSAGE` | `ScEvChatMessage` | System | `sender_peer_id`, `is_system`, `is_local`, `sender_name`, `text` |
| 60 | `SC_HOOK_SAVE_STRIP_OBJ` | `ScEvSaveStripObj` | System | Mutable `strip = 1` (or `SC_HOOK_BLOCK`) to strip ephemeral object from `.spo` |
| 61 | `SC_HOOK_SAVE_STRIP_KEY` | `ScEvSaveStripKey` | System | Mutable `key` + `rewritten` (`SC_HOOK_MODIFIED`) during save |
| 62 | `SC_HOOK_CREATURE_ACTION` | `ScEvCreatureAction` | **v1.1** | Wraps `cCreatureModeStrategy::ExecuteAction`; `action_id`, `game_mode`, `actor`, `data_ptr`, blockable |
| 63 | `SC_HOOK_PLAY_ANIMATION` | `ScEvPlayAnimation` | **v1.1** | Wraps `AnimatedCreature::PlayAnimation`; mutable `anim_id`/`loop`, `is_local`/`is_puppet`, blockable |
| 64 | `SC_HOOK_PUPPET_POSE` | `ScEvPuppetPose` | **v1.1** | Remote puppet pre-drive; mutable `pos`/`quat`/`scale`/`anim_id`, `override_*`, `skip_ground_clamp`, read-only `custom_flags`/`ext_f[3]` |
| 65 | `SC_HOOK_D3D_RESET` | `ScEvD3dReset` | **v1.1** | D3D9 device lost/reset (`phase = 0` before reset, `1` after reset; `width`, `height`, `device`) |

### 4.2 All 9 `ScLimitKind` Values (`0..8`, `SC_LIMIT_COUNT = 9`)
<a id="sdk-limit-kinds"></a>

| Enum | ID | Vanilla Default | Hard Ceiling | Notes |
|---|---:|---:|---:|---|
| `SC_LIMIT_CITIES` | 0 | 10 | 256 | Civ planet city cap (Civ trade routes use `uint8_t` index, max 256) |
| `SC_LIMIT_COLONIES` | 1 | 3 | 512 | Space colonies per planet |
| `SC_LIMIT_NESTS` | 2 | 16 | 128 | Creature active wild nests |
| `SC_LIMIT_PACK_SIZE` | 3 | 3 | 32 | Creature pack members |
| `SC_LIMIT_TRIBE_POP` | 4 | 12 | 64 | Tribe member population cap |
| `SC_LIMIT_GA_PROPS` | 5 | 512 | 8192 | Built-in `MSG_ADV_EDITOR` snapshot stays capped at 1024; carry overflow on `MSG_MOD_NET` |
| `SC_LIMIT_GA_TEXT_BYTES` | 6 | 192 | 4096 | Built-in `AdventureMeta` desc stays capped at 256 UTF-16 units; carry overflow on `MSG_MOD_NET` |
| `SC_LIMIT_PLANET_RADIUS_SCALE` | 7 | 100 (1.0x) | 1600 (16.0x) | Fixed-point percent (`800` = 8.0x planet radius) |
| `SC_LIMIT_CUSTOM_SPICES` | 8 | 6 | 256 | Distinct Space spice/trade resource count |

### 4.3 All 20 SDK v1.1 `ScModApi` Methods

Always guard direct C calls with `SC_SDK_HAS(api, <field>)` (`sc::Bridge` wrappers check this
automatically):

1. `blob_publish(self, bytes, len, flags, out_hash64)`
2. `blob_request(self, peer_id, blob_hash64, cb, user, destroy)`
3. `blob_has(self, blob_hash64)`
4. `blob_read(self, blob_hash64, out_buf, cap, out_len)`
5. `world_file_put(self, key, bytes, len)`
6. `world_file_get(self, key, out_buf, cap, out_len)`
7. `world_file_delete(self, key)`
8. `puppet_set_local_ext(self, custom_flags, f0, f1, f2)`
9. `puppet_get_peer_ext(self, peer_id, out_ext)`
10. `world_obj_upsert(self, state, custom_data, custom_len)`
11. `world_obj_remove(self, obj_id)`
12. `world_obj_get(self, obj_id, out_state, out_custom, custom_cap, out_custom_len)`
13. `world_obj_list(self, planet_id, out_ids, cap, out_count)`
14. `world_obj_subscribe(self, cb, user, destroy)`
15. `world_obj_unsubscribe(self, sub_handle)`
16. `creation_sidecar_set(self, creation_key, blob_hash64, meta_bytes, meta_len)`
17. `creation_sidecar_get(self, creation_key, out_info, out_meta, meta_cap, out_meta_len)`
18. `creation_sidecar_subscribe(self, cb, user, destroy)`
19. `creation_sidecar_unsubscribe(self, sub_handle)`
20. `d3d_inside_overlay(void)`

---

## 5. Two Integration Recipes

### Recipe 1: Native SDK DLL or Direct MSVC ModAPI Bridge

Choose **(1A)** for a brand-new native SporeCoop mod in `SporebinEP1/mods/coop_mods/<id>/`, or
**(1B)** to adapt an existing 32-bit MSVC Spore ModAPI / Ribosome DLL with **zero link-time
dependency** on SporeCoop.

#### 1A. Native SporeCoop SDK DLL (`sc::ModBase` + `SC_DEFINE_MOD_ENTRY`)

1. Create `SporebinEP1/mods/coop_mods/<id>/mod.json` (see
   [`sdk/examples/hello_coop_mod/mod.json`](examples/hello_coop_mod/mod.json)).
2. Subclass `sc::ModBase`, define `static ScModInfo info()`, register options (`sc::OptionBuilder`),
   channels (`track_channel`), hooks (`track_hook<ScEv...>`), and v1.1 subscriptions
   (`track_world_obj_sub`, `track_sidecar_sub`) in `on_init()`, clear HUD lines in `on_unload()`,
   and export the C entry points with `SC_DEFINE_MOD_ENTRY(MyMod)`.
3. For pure C99 (no C++ runtime), export `sporecoop_mod_main` and `sporecoop_mod_can_unload`
   directly and store `const ScModApi*` + `ScModHandle`.

#### 1B. Drop-In MSVC ModAPI / Ribosome Bridge (`sporecoop_try_connect(1)`)

Copy only `sdk/include/sporecoop_mod_sdk.h` (and optionally `sdk/include/sporecoop_mod.hpp`) into
the ModAPI project. Never link against `coop.dll` or `sporekit.dll`.

```cpp
#include "sporecoop_mod.hpp"

static sc::Bridge           g_coop;
static sc::ScopedChannel    g_ch;
static sc::ScopedHook       g_pose_hook;
static sc::ScopedSidecarSub g_sidecar_sub;
static bool                 g_retry_done = false;

static void try_attach_sporecoop()
{
    if (g_coop.registered())
        return;

    // Returns invalid Bridge (NULL api) in single-player when coop.dll is not loaded.
    g_coop = sc::Bridge::try_connect(SC_MOD_ABI_VERSION);
    if (!g_coop)
        return;

    ScModInfo info{};
    info.abi_version = SC_MOD_ABI_VERSION;
    info.struct_size = static_cast<uint32_t>(sizeof(info));
    info.id          = "author.my-modapi-bridge";
    info.name        = "My ModAPI Bridge";
    info.version     = "1.0.0";
    info.kind        = SC_MOD_KIND_MODAPI_BRIDGE;
    info.tier        = SC_MOD_TIER_GAMEPLAY_SYNC;
    info.flags       = SC_MOD_FLAG_USES_NET | SC_MOD_FLAG_USES_STORE;

    const char* claims[] = {"gameplay.my_feature"};
    ScModDescriptor desc{};
    desc.struct_size      = static_cast<uint32_t>(sizeof(desc));
    desc.claim_count      = 1u;
    desc.claims           = claims;
    desc.min_coop_version = "0.8.99";

    if (g_coop.register_mod(info, &desc) != SC_OK)
        return;

    g_ch = g_coop.open_channel("events", SC_NET_CH_RELIABLE | SC_NET_CH_HOST_ONLY_SEND);
    g_ch.set_handler([](uint32_t from_peer, ScChannelId, uint16_t opcode,
                        const uint8_t* data, uint32_t len, uint32_t) {
        (void)from_peer; (void)opcode; (void)data; (void)len;
        // Apply host-authoritative state on guest.
    });
}

// Call in ModAPI Initialize() AND retry once on the first App::IUpdatable::Update() frame
// (handles SteamStub boot order where coop.dll initializes after ModAPI's Initialize()).
void OnModInitialize() { try_attach_sporecoop(); }

void OnFirstUpdateFrame()
{
    if (!g_retry_done) {
        g_retry_done = true;
        try_attach_sporecoop();
    }
}

void OnModDispose()
{
    // Tear down RAII handles BEFORE unregistering the mod.
    g_sidecar_sub.reset();
    g_pose_hook.reset();
    g_ch.reset();
    g_coop.unregister();
}
```

---

### Recipe 2: Adding a Profile or Zero-Edit Shim to `mods/compathub/`

Use CompatHub (`sporecoop.compathub`, shipped in `SporebinEP1/mods/coop_mods/sporecoop.compathub/`)
whenever a popular third-party mod is closed-source, unmaintained, `.package`-only, or needs
centralized compatibility handling without modifying the original mod's files. Consult
[`docs/18-compathub.md`](../docs/18-compathub.md) for the exact internal file layout of
`mods/compathub/`.

1. **Confirm zero duplication:** search the CompatHub catalog first so the mod's canonical `slug`
   (`^[a-z0-9-]+$`) and filename patterns do not already exist.
2. **Choose tight, collision-free detection patterns:**
   * Match 2..6 specific lowercase filename stems/substrings (for `.package` and/or `.dll` files
     seen via `dbpf_package_info` / `get_mod_at`).
   * **NEVER** match generic tokens (`"mod"`, `"data"`, `"patch"`, `"fix"`, `"spore"`) or stock
     archives (`Spore_Game.package`, `Spore_Graphics.package`, `Spore_Audio1.package`,
     `Spore_Audio2.package`, `Spore_Content.package`, `Spore_EP1_Data.package`,
     `Spore_EP1_Content_01.package`, `Spore_EP1_Content_02.package`, `Spore_EP1_Locale_*.package`,
     `Spore_Locale_*.package`, `SporeCoop.package`, `PatchData.package`).
3. **Declare exact tier, stage mask, limits, and shim flags:**
   * `tier`: `SC_MOD_TIER_CLIENT_ONLY`, `SC_MOD_TIER_ASSET_COMPAT`, or `SC_MOD_TIER_GAMEPLAY_SYNC`.
   * `stages_mask`: only the stages the mod actually touches (`GLOBAL`, `EDITOR`, `CELL`,
     `CREATURE`, `TRIBE`, `CIV`, `SPACE`, `GA`).
   * `limits`: only the `ScLimitKind` elevations genuinely required by the mod.
   * `shim_flags`: activate only the minimal runtime shim(s) required (editor validation/serialize,
     part fallback hints, stage hooks, D3D9 depth/reset guard, autosave guard, cheat guard,
     LAA memory warning, save stripping, or dedicated overhaul shim).
4. **Preserve zero-overhead idle fast-paths:**
   * A CompatHub shim MUST NOT register hot-path hooks (`SC_HOOK_TICK`, `SC_HOOK_PLAY_ANIMATION`,
     `SC_HOOK_PUPPET_POSE`, `SC_HOOK_CREATURE_ACTION`) unless at least one matching profile is
     actually detected on startup/rescan.
   * Release all hooks, channels, and subscriptions cleanly in `on_unload()` and on
     `SC_HOOK_SESSION_END`.
5. **Add unit tests for the new profile:** verify pattern detection matches the target mod,
   produces zero false positives against stock Spore packages, activates only the intended limits
   and shim flags, and cleans up cleanly on unload.

### Official / Native SDK Mod Priority and Auto-Yield

Whenever a mod author builds official native SporeCoop SDK support into their mod (either as a
Native SDK DLL `SC_MOD_KIND_SDK_DLL`, a Hybrid mod `SC_MOD_KIND_HYBRID`, or an external MSVC
ModAPI bridge calling `sporecoop_try_connect(1)` + `register_mod(...)` with
`SC_MOD_KIND_MODAPI_BRIDGE`), that official native mod **always takes strict priority** over
bundled `SporeCoop CompatHub`:

1. **Zero-Config Automatic Yield (by ID or Display Name):**
   CompatHub inspects all loaded, enabled native SDK / ModAPI bridge mods before activating its
   catalog profiles. If an active native mod's `id` or `name` matches a catalog profile's slug,
   display name, or distinctive pattern stem (for example `luci.sporeeat` / `"SporeEat 0.20"`
   matching `#101 sporeeat-spainter`, `davo.dark-injection` / `"Dark Injection Native"` matching
   `#1 dark-injection`, or `nedether.rattlerspore` matching `#41 rattlerspore`), CompatHub
   automatically moves that profile to `yielded` and **never** activates its shims, limit
   elevations, or gameplay-slug digest entry. Unrelated mods (`example.hello_coop`, custom HUDs)
   never trigger false yields.
2. **Explicit Claim Yields (`@claim:` zero-ABI-break lookup):**
   Mods whose ID/name differ from a catalog entry (or total conversions replacing all shims) can
   declare explicit claims in `mod.json` `claims[]` or `ScModDescriptor::claims`:
   * `compathub.yield.<slug>` or `compathub.native.<slug>`: yield one specific CompatHub profile.
   * `compathub.yield.all` or `compathub.yield.*`: yield every CompatHub profile.
   * **Subsystem claims** (work even for brand-new mods not in the 103 catalog):
     `sporeeat.runtime`, `editor.validation`, `editor.serialize`, `editor.part_fallback`,
     `space.colonies`, `space.overhaul`, `space.economy`, `space.badges`, `ga.checkpoints`,
     `ga.overhaul`, `creature.overhaul`, `tribe.overhaul`, `civ.overhaul`, `d3d9.depth`,
     `d3d9.overlay`, `autosave.coordinator`, `cheat.guard`, `save.strip`, `ribosome.bridge`,
     `molecular.stage`.
   * Hosts and mods can query active claim ownership without any ABI change via
     `api->find_mod("@claim:<claim_name>", &query_info)` (case-insensitive ASCII match over
     loaded, enabled non-package mods; `@` is never a valid `mod_id` first character).
3. **Fallback Hook Priority Law (`+500`):**
   `modsdk_hooks` executes lower numeric priorities first (`-100` pre, `0` normal, `+500`
   fallback). Every CompatHub interception hook registers at `+500` (and its admin diagnostic
   command `compathub ...` at `-100`), so native mods registered at default priority `0` always
   execute first. CompatHub's `+500` fallback handlers also refuse to clobber mutations already
   applied by an earlier native mod (`SC_HOOK_PUPPET_POSE`, `SC_HOOK_PART_SUBSTITUTE`,
   `SC_HOOK_SPACE_BADGE`, `SC_HOOK_CIV_VEHICLE_SPAWN`, `SC_HOOK_VALIDATION_POLICY`).
4. **Dynamic Hot-Yield for Late-Loading ModAPI DLLs:**
   When any CompatHub profile is active or yielded, CompatHub watches a lightweight fingerprint of
   registered non-package SDK mods on session/world/stage transitions and every `0.5s` on tick
   (keeping `SC_HOOK_TICK` completely unregistered with zero overhead on pure vanilla). If a
   ModAPI DLL calls `register_mod()` after CompatHub booted, CompatHub hot-yields within `0.5s`
   and releases its limits and hooks immediately; if that native mod unloads via
   `unregister_mod()`, CompatHub cleanly resumes fallback.

---

## 6. Hard Safety Invariants

Every SDK mod, bridge, and CompatHub shim MUST satisfy all 8 invariants:

1. **Strict C99/C11 Cross-Compiler ABI:**
   * Every export and callback uses `extern "C"` + `SC_CDECL` (`__cdecl` on Win32).
   * POD structs only with fixed-width integer types and `uint8_t` booleans (`0` or `1`, never
     C++ `bool`).
   * **NEVER** pass `std::string`, `std::vector`, EASTL containers, C++ classes, or exceptions
     across the DLL boundary.
   * **NEVER** `free()` / `delete` memory allocated by another DLL (MinGW-Clang static CRT vs.
     MSVC CRT have separate heaps). Always use caller-owned buffers or pair `void* user` with
     `ScDestroyFn destroy`.
2. **Append-Only Feature Guards (`SC_SDK_HAS` / `SC_STRUCT_HAS`):**
   * Always set `out.struct_size = (uint32_t)sizeof(out)` before passing output structs to
     `ScModApi` functions (`ScSessionInfo`, `ScPeerInfo`, `ScModQueryInfo`, `ScPeerModInfo`,
     `ScPackageInfo`, `ScMemoryStatus`, `ScPuppetExtState`, `ScWorldObjectState`,
     `ScCreationSidecarInfo`).
   * Always guard v1.1 (or optional) calls with `SC_SDK_HAS(api, field)` so mods fail softly on
     older `coop.dll` versions.
3. **Exact-Once `destroy(user)` Outside Locks:**
   * Every callback registration (`hook_add`, `net_set_handler`, `sync_kv_subscribe`,
     `entity_subscribe_ext_state`, `ui_register_option`, `input_register_hotkey`,
     `run_outside_frame`, `run_on_main`, `diag_set_context`, `blob_request`,
     `world_obj_subscribe`, `creation_sidecar_subscribe`) invokes `destroy(user)` exactly once
     outside SporeCoop's internal mutexes, even if dropped during mod unload (`BUG-2221`).
   * Never hold your own mutex across `ScModApi` unregister/remove calls if `destroy(user)` takes
     that same mutex.
4. **Main Thread & `Present()` Purity:**
   * Never touch game objects, UTFWin widgets, DBPF resources, or saves from a worker thread or
     while `api->inside_frame() != 0`.
   * Marshal work with `api->run_outside_frame(self, fn, destroy, user)` (from inside `Present()`)
     or `api->run_on_main(self, fn, destroy, user)` (from background threads).
5. **Host Authority, Guest Anti-Spoof, and Rate Ceilings:**
   * Host-authoritative simulation MUST check `is_host() || is_solo()`.
   * `MSG_MOD_SYNC` subkinds 0..3 (`SYNC_KV`, `SYNC_EXT_STATE`, `SYNC_OPTION`, `SYNC_LIMITS`) are
     strictly Host-only; guest-originated packets on those subkinds are dropped.
   * `world_obj_remove` and updates to another peer's objects are host/owner-checked; never assume
     a guest can delete host-owned world objects (`SC_ERR_PERMISSION`).
   * Respect rate limits: per-peer aggregate `256 KiB/s` (burst `512 KiB`, `300 pkt/s`),
     per-(peer, mod) `64 KiB/s` (burst `128 KiB`, `120 pkt/s`). Stream large payloads (> 64 KiB)
     via `blob_publish` / `blob_request` (`MSG_MOD_BLOB`), never by spamming `MSG_MOD_NET`.
6. **Zero-Overhead Idle Fast-Paths:**
   * `coop.dll` uses fast atomic listener checks on hot hooks (`SC_HOOK_PUPPET_POSE`,
     `SC_HOOK_CREATURE_ACTION`, `SC_HOOK_PLAY_ANIMATION`, `SC_HOOK_TICK`).
   * Keep hot hooks unregistered whenever your feature is disabled or outside its active stage;
     unregister temporary probes immediately (as in `hello_coop_mod.cpp`).
7. **32-Bit Virtual Address Space & 4GB LAA Awareness:**
   * Spore is a 32-bit x86 process (~2 GB VA without LAA, ~4 GB with 4GB patch).
   * Check `api->get_memory_status(&mem)`; avoid holding duplicate multi-MiB texture copies in RAM
     when `blob_read` / `world_file_get` can load on demand.
8. **Clean Unload, Session Reset, and Reconnect Hygiene:**
   * Implement `on_unload()` (and `sporecoop_mod_can_unload()`) to unregister all hooks, channels,
     subscriptions, hotkeys, HUD lines (`ui_hud_set_line(self, slot, NULL, 0)`), and
     `autosave_inhibit(self, 0, NULL)`.
   * Reset all per-session state on `SC_HOOK_SESSION_END` and per-world caches on
     `SC_HOOK_WORLD_CHANGE` so leaving, rejoining, or hot-reloading leaves zero stale state.

---

## 7. Step-by-Step Verification Checklist

Run every step in order before declaring a mod adaptation complete. Always keep temp artifacts
inside the workspace (`mkdir -p build/tmp && TMPDIR="$PWD/build/tmp"`, never host `/tmp`).

### Step 1: Offline Manifest & Hygiene Validation

```bash
python3 tools/mod_validate.py path/to/mods/coop_mods/<id>/mod.json
python3 tools/mod_validate.py path/to/mods/coop_mods --show-order
```
* Confirm `mod_validate: OK`, zero cycle/claim conflicts, valid semver, and **zero `U+2014` em
  dashes** in all manifests, source files, and docs.

### Step 2: 32-Bit x86 Windows DLL Build

Build with 32-bit MinGW-Clang (`i686-w64-mingw32`) or 32-bit MSVC (`x86 Native Tools`):

```bash
# MinGW-Clang (Linux or Windows)
i686-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Werror -shared -static -Wl,--kill-at \
    -Isdk/include my_mod.cpp -o my_mod.dll
```
```bat
:: 32-bit MSVC (x86 Native Tools Command Prompt)
cl /std:c++17 /O2 /W4 /LD /MT /Isdk\include my_mod.cpp /Fe:my_mod.dll
```
* Confirm the output DLL is 32-bit x86 (`PE32`), exports `sporecoop_mod_main` (for native SDK
  DLLs), and has **zero static import** on `coop.dll` or `sporekit.dll` (for ModAPI bridges).
* If modifying SporeCoop or CompatHub itself, run:
  ```bash
  mkdir -p build/tmp && TMPDIR="$PWD/build/tmp" make -j$(nproc) all test-win
  TMPDIR="$PWD/build/tmp" make unit-cpp unit-lint
  ```

### Step 3: In-Game `coop.mods` Console Verification

Open the console (`Ctrl+Shift+C` or `sporectl`) and verify:
1. `coop.mods list` - mod appears with exact `id`, `version`, badge, tier, hash, and options;
   `issues=0`.
2. `coop.mods diag` - zero load errors, zero hook collisions, expected memory health status.
3. `coop.mods policy <warn|strict|allow>` and `coop.mods diff` (in a Host+Guest session) -
   verify peer diff matches expectations (exact match when both have the mod; expected warning or
   block when asymmetric).
4. `coop.mods test_rpc <msg>` and `coop.mods selftest` - verify `selftest: OK`.
5. For v1.1 features, exercise `coop.mods v11 <blob_pub|blob_req|blob_status|wobj_upsert|wobj_get|wobj_remove|sidecar_set|sidecar_get|pext_set|pext_get>`.

### Step 4: Five Mandatory Runtime Scenarios

| Scenario | What to Verify |
|---|---|
| **1. Solo (no `coop.dll` for bridges; with `coop.dll` for native)** | ModAPI bridge gets `NULL` from `sporecoop_try_connect(1)` and runs vanilla SP cleanly; native SDK mod initializes and plays with zero crashes or warnings. |
| **2. Host** | Authoritative hooks/limits/options/persistence work; F9 Mods tab shows correct options and state; world save (`SaveGame`) contains zero mod-spawned ephemeral entities. |
| **3. Guest** | Receives replicated state (`MSG_MOD_NET`, `MSG_MOD_SYNC`, `MSG_MOD_BLOB`, sidecars, puppet ext, world objects); guest-only local mutations are blocked or routed through Host; host-synced F9 options lock to Host values. |
| **4. Reconnect / Late-Join** | Disconnect Guest and rejoin mid-session (or change worlds): late-join snapshots (`sync_kv`, `entity_ext_state`, `world_obj_*` ending with `SC_WOBJ_SNAPSHOT_END`, `creation_sidecar_*`) restore 100% consistent state without duplicate objects or leaked callbacks. |
| **5. Disable / Unload / Hot-Reload** | `coop.mods disable <id>` (or hot reload / exit): `on_unload()` removes HUD lines, releases limits and hooks, invokes every `destroy(user)` once, leaves zero stale `.spo` pollution, and preserves `store_put_world` data for re-enable. |

### Step 5: Mandatory Log Gates

Inspect `mods/logs/sporekit.log` on **both** Host and Guest after all five scenarios:
* Zero `MH_ERROR` or `hook_create` failures (`api->get_hook_collision_count() == 0`).
* Zero VEH faults / crash reports (`report-*.txt`, `crash-*.txt`).
* Zero `swap guard`, `lifecycle: residual`, or `[ERR]` entries.
* Zero untracked sidecar files written inside `<AppData>\Spore\Games\GameN\`.
