# SporeCoop Modding SDK

Developer manual and compatibility matrix for extending SporeCoop with native C/C++ SDK mods,
existing 32-bit MSVC Spore ModAPI mods, managed `.package` content packs, and Ribosome /
SporeModLoader integrations.

**Target build:** GOG 2024 / Steam EP1 (`dc04aee5`, `SporeApp.exe` 24,895,536 bytes) and its
4GB / Large Address Aware (LAA) patched variant. The legacy GOG 2016 build (`922af7c7`) is not
supported.

## Contents

1. [Overview and Dual Entry-Point Model](#overview-and-dual-entry-point-model)
2. [Quickstart Guides](#quickstart-guides)
3. [Manifest Schema (`mod.json`) and Offline Validator](#manifest-schema-modjson-and-offline-validator)
4. [12-Domain API Reference](#12-domain-api-reference)
5. [Typed Stage and Subsystem Hooks (All 65 Hooks)](#typed-stage-and-subsystem-hooks-all-65-hooks)
6. [ABI Stability, Threading, Networking, Persistence, and F9 UI Rules](#abi-stability-threading-networking-persistence-and-f9-ui-rules)
7. [50 Popular Spore Mods Compatibility and Porting Matrix](#50-popular-spore-mods-compatibility-and-porting-matrix)
8. [SDK v1.1: Total-Conversion Overhaul Extensions (SporeEat / Spainter Blueprint)](#sdk-v11-total-conversion-overhaul-extensions-sporeeat--spainter-blueprint)

---

## Overview and Dual Entry-Point Model

SporeCoop itself is compiled with 32-bit MinGW-Clang (`i686-w64-mingw32-clang++`, static CRT,
Itanium C++ ABI), while most legacy and modern Spore ModAPI DLLs are compiled with 32-bit MSVC
(Microsoft C++ ABI, MSVC CRT, EASTL). To support both ecosystems without crashes, memory
corruption, or link-time dependencies, the SporeCoop Modding SDK exposes two public headers:

* [`sdk/include/sporecoop_mod_sdk.h`](../sdk/include/sporecoop_mod_sdk.h): strict C99/C11
  cross-compiler ABI (`extern "C"`, explicit `__cdecl` via `SC_CDECL`, fixed-width POD structs,
  `uint8_t` booleans, `SC_MOD_ABI_VERSION = 1`, `SC_MOD_ABI_MINOR = 1`, `SC_SDK_HAS(api, field)`).
* [`sdk/include/sporecoop_mod.hpp`](../sdk/include/sporecoop_mod.hpp): optional zero-dependency,
  header-only C++17 wrapper (`sc::Bridge`, `sc::ScopedHook`, `sc::ScopedChannel`,
  `sc::OptionBuilder`, `sc::ModBase`, and compile-time `on<EventStruct>(...)` subscriptions).

Mods integrate through one of two entry-point paths (plus zero-code managed `.package` mods):

| Model | Location / Loader | Entry Point | Single-Player Behavior |
|---|---|---|---|
| **Native SporeCoop SDK DLL** | `SporebinEP1/mods/coop_mods/<id>/` (`mod.json` + `.dll`) | Exports `sporecoop_mod_main` (+ optional `sporecoop_mod_can_unload`) | Loaded by `coop.dll` in both solo and co-op sessions |
| **External MSVC ModAPI / Ribosome Bridge** | `mLibs/*.dll`, `ModLibs/*.dll`, or `ribosome/plugins/*.dll` | Calls inline `sporecoop_try_connect(SC_MOD_ABI_VERSION)` | Returns `NULL` cleanly when `coop.dll` is absent (zero dependency!) |
| **Managed `.package` Content Mod** | `SporebinEP1/mods/coop_mods/<id>/` (`mod.json` + `.package`) | None (declarative `mod.json` only) | Mounted and hashed automatically with zero C++ |

---

## Quickstart Guides

### (a) Native SporeCoop SDK C/C++ Mod

Create a directory `SporebinEP1/mods/coop_mods/demo.damage-scaler/` containing `mod.json` and your
32-bit DLL (`damage_scaler.dll`).

#### 1. Create `mod.json`

```json
{
  "id": "demo.damage-scaler",
  "name": "Creature Damage Scaler",
  "version": "1.0.0",
  "author": "YourName",
  "description": "Scales Creature stage combat damage on the host.",
  "kind": "sdk_dll",
  "tier": "gameplay_sync",
  "entry": "damage_scaler.dll",
  "min_coop_version": "0.8.99",
  "claims": ["combat.creature_damage"],
  "options": [
    {
      "key": "damage_pct",
      "label": "Damage Scale %",
      "kind": "int_range",
      "min_val": 25,
      "max_val": 400,
      "default_val": 150,
      "host_synced": true,
      "tooltip": "Host-authoritative multiplier applied to Creature damage."
    }
  ]
}
```

#### 2. Implement the Mod (C++17 Header-Only Wrapper)

```cpp
#include "sporecoop_mod.hpp"

class DamageScalerMod final : public sc::ModBase {
public:
    static ScModInfo info()
    {
        ScModInfo m{};
        m.id = "demo.damage-scaler";
        m.name = "Creature Damage Scaler";
        m.version = "1.0.0";
        m.author = "YourName";
        m.description = "Scales Creature stage combat damage on the host.";
        m.kind = SC_MOD_KIND_SDK_DLL;
        m.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
        m.flags = SC_MOD_FLAG_HOT_RELOADABLE | SC_MOD_FLAG_HAS_OPTIONS;
        return m;
    }

    bool on_init() override
    {
        sc::OptionBuilder::int_range("damage_pct", "Damage Scale %", 25, 400, 150)
            .host_synced(true)
            .tooltip("Host-authoritative multiplier applied to Creature damage.")
            .register_with(bridge(), [this](std::string_view, int32_t v) {
                scale_pct_ = v;
            });

        return track_hook<ScEvCreatureDamage>([this](ScEvCreatureDamage& ev) -> ScHookResult {
            if (!ev.is_host)
                return SC_HOOK_CONTINUE;
            ev.damage *= static_cast<float>(scale_pct_) / 100.0f;
            return SC_HOOK_MODIFIED;
        }, /*priority=*/0);
    }

private:
    int32_t scale_pct_ = 150;
};

SC_DEFINE_MOD_ENTRY(DamageScalerMod)
```

#### 3. Pure C99 Alternative (Zero C++ Runtime)

```c
#include "sporecoop_mod_sdk.h"

static const ScModApi* g_api = NULL;
static ScHookHandle    g_hook = SC_HOOK_HANDLE_INVALID;

static ScHookResult SC_CDECL on_creature_damage(void* user, ScHookId id, void* raw_ev)
{
    ScEvCreatureDamage* ev = (ScEvCreatureDamage*)raw_ev;
    (void)user;
    (void)id;
    if (!ev || !ev->is_host)
        return SC_HOOK_CONTINUE;
    ev->damage *= 1.5f;
    return SC_HOOK_MODIFIED;
}

static void SC_CDECL on_unload(void)
{
    if (g_hook != SC_HOOK_HANDLE_INVALID && SC_SDK_HAS(g_api, hook_remove))
        g_api->hook_remove(g_hook);
    g_hook = SC_HOOK_HANDLE_INVALID;
    g_api = NULL;
}

static const ScModInfo g_info = {
    SC_MOD_ABI_VERSION,
    (uint32_t)sizeof(ScModInfo),
    "demo.damage-scaler",
    "Creature Damage Scaler",
    "1.0.0",
    "YourName",
    "Pure C99 creature damage multiplier.",
    SC_MOD_KIND_SDK_DLL,
    SC_MOD_TIER_GAMEPLAY_SYNC,
    SC_MOD_FLAG_HOT_RELOADABLE,
    0u,
    on_unload
};

SC_MOD_EXPORT const ScModInfo* SC_CDECL sporecoop_mod_main(const ScModApi* api, ScModHandle self)
{
    if (!api || api->abi_version < SC_MOD_ABI_VERSION)
        return NULL;
    g_api = api;
    if (SC_SDK_HAS(api, hook_add))
        g_hook = api->hook_add(self, SC_HOOK_CREATURE_DAMAGE, 0, on_creature_damage, NULL, NULL);
    return &g_info;
}

SC_MOD_EXPORT int32_t SC_CDECL sporecoop_mod_can_unload(void)
{
    return 1;
}
```

#### 4. Build Commands (32-bit x86 Windows DLL)

With MinGW-Clang (`llvm-mingw`, Linux or Windows):
```bash
i686-w64-mingw32-clang++ -std=c++17 -O2 -shared -static -Wl,--kill-at \
    -Isdk/include damage_scaler.cpp -o damage_scaler.dll
```

With 32-bit MSVC (`x86 Native Tools Command Prompt`):
```bat
cl /std:c++17 /O2 /LD /MT /Isdk\include damage_scaler.cpp /Fe:damage_scaler.dll
```

Validate your manifest before launching:
```bash
python3 tools/mod_validate.py mods/coop_mods/demo.damage-scaler/mod.json
```

---

### (b) Drop-In MSVC Spore ModAPI Bridge (Zero Single-Player Dependency)

Existing 32-bit MSVC Spore ModAPI projects (`Spore-Community/Spore-ModAPI`) do **not** need a
`.lib` file or any link-time dependency on SporeCoop. Drop `sdk/include/sporecoop_mod_sdk.h` (and
optionally `sporecoop_mod.hpp`) into your project and connect dynamically with
`sporecoop_try_connect(SC_MOD_ABI_VERSION)` (or `sc::Bridge::try_connect()`).

When a player runs single-player without SporeCoop, `GetModuleHandleA("coop.dll")` returns `NULL`
and your mod continues running vanilla single-player logic with zero overhead.

```cpp
// In any 32-bit MSVC Spore ModAPI mod (e.g. dllmain.cpp):
#include "sporecoop_mod.hpp"

static sc::Bridge        g_coop;
static sc::ScopedChannel g_chan;

static constexpr uint16_t kOpActCheckpoint = 1;

struct ActCheckpointPacket {
    uint32_t act_index;
    uint32_t flags;
};

void Initialize()
{
    g_coop = sc::Bridge::try_connect(SC_MOD_ABI_VERSION);
    if (!g_coop)
        return; // Single-player: nothing to register!

    ScModInfo info{};
    info.abi_version = SC_MOD_ABI_VERSION;
    info.struct_size = static_cast<uint32_t>(sizeof(info));
    info.id = "liskomato.adv-checkpoints";
    info.name = "Adventure Checkpoints";
    info.version = "1.3.0";
    info.kind = SC_MOD_KIND_MODAPI_BRIDGE;
    info.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
    info.flags = SC_MOD_FLAG_USES_NET;

    if (g_coop.register_mod(info) == SC_OK) {
        g_chan = g_coop.open_channel("checkpoints", SC_NET_CH_RELIABLE | SC_NET_CH_HOST_ONLY_SEND);
        g_chan.set_handler([](uint32_t /*from*/, ScChannelId, uint16_t opcode,
                              const uint8_t* data, uint32_t len, uint32_t) {
            if (opcode == kOpActCheckpoint && len == sizeof(ActCheckpointPacket)) {
                ActCheckpointPacket pkt{};
                std::memcpy(&pkt, data, sizeof(pkt));
                // Apply host's authoritative checkpoint act on guest.
                (void)pkt;
            }
        });
    }
}

void OnAdventureFailed()
{
    // Solo or Host runs authoritative restart; Guest waits for host's RPC.
    if (!g_coop || g_coop.is_authoritative()) {
        uint32_t cur_act = 2; // query native cScenarioPlayMode
        if (g_coop && g_coop.is_host())
            g_chan.broadcast_pod(kOpActCheckpoint, ActCheckpointPacket{cur_act, 0u});
    }
}

void Dispose()
{
    g_chan.reset();
    g_coop.unregister();
}
```

**Important boot-order note:** If your ModAPI DLL's `Initialize()` runs before SporeCoop finishes
loading `coop.dll` (for example on SteamStub-packed builds), retry `sporecoop_try_connect()` once
on your first `App::IUpdatable::Update()` frame if the initial call returned `NULL`.

---

### (c) Managed `.package` Content Mod (Zero C++)

Pure DBPF `.package` packs (part packs, paint packs, tuning overhauls, graphics packs) require
**zero C++ code**. Place your `.package` file(s) and a `mod.json` inside
`SporebinEP1/mods/coop_mods/<id>/`:

Enabled managed `.package` archives are mounted live into Spore's `Resource::IResourceManager`
via `Resource::DatabasePackedFile` at priority `> 1000` (above stock `Data/` and `DataEP1/`
archives, deduplicated per canonical path, and automatically deferred outside `Present()` if
`IResourceManager` is not initialized during early startup). Unmounted or failed archives surface
as explicit load warnings in the F9 Mods inspector.

```json
{
  "id": "community.bot-parts",
  "name": "Dr. Pepper Bot Parts + Vocal Fix",
  "version": "1.0.6",
  "author": "Maxis / Community",
  "description": "Adds 14 cybernetic Bot Parts with vocal and share fixes.",
  "kind": "package",
  "tier": "asset_compat",
  "packages": [
    "BP2_Data.package",
    "BP2_VocalFix.package"
  ]
}
```

Choose `tier` accurately:
* `"client_only"`: textures, LOD, shaders, UI themes (`.spui`), audio, camera presets. Never blocks
  matchmaking even when peers do not have it.
* `"asset_compat"`: custom rigblock parts and paints. When all peers share the pack, SporeCoop
  disables fallback substitution so custom parts render 1:1. When a peer lacks the pack, SporeCoop's
  `partprops` lookalike engine substitutes the closest vanilla part (honoring any registered
  `ScPartFallbackHint` rules).
* `"gameplay_sync"`: `.prop` tuning overhauls affecting DNA, nests, packs, tribes, cities, spices,
  or space tools. Hashed into `CAP_MODS` `required_set_hash` so peers match before loading a world.

---

### (d) Ribosome (`version.dll`) and `SporeModLoader` (`dinput8.dll`) Coexistence Guide

SporeCoop, Ribosome, and SporeModLoader / Spore ModAPI use **three distinct proxy DLLs** targeting
the exact same October 2024 `3.1.0.29` Spore EP1 executable:

| Loader | Proxy DLL | Primary Role | Compiler / ABI |
|---|---|---|---|
| **SporeCoop** | `steam_api.dll` -> `sporekit.dll` -> `mods/coop.dll` | Co-op multiplayer, F9 Cosmic Glass UI, Mod SDK | MinGW-Clang 32-bit (`i686-w64-mingw32`) |
| **Ribosome** | `version.dll` -> `ribosome/ribosome.dll` | Luau scripts, native render layers, AA/supersampling, Flora Editor | MinGW-Clang 32-bit (`i686-w64-mingw32`) |
| **SporeModLoader / ModAPI** | `dinput8.dll` or Launcher injection -> `SporeModAPI*.dll` | Legacy & modern MSVC ModAPI `.sporemod` DLLs | MSVC / clang-cl 32-bit |

#### Practical Coexistence Rules

1. **D3D9 `Present` / `Reset` Chaining:** Ribosome wraps `IDirect3DDevice9::Present` (slot 17) and
   `Reset` (slot 16) for supersampling and AA. SporeCoop preserves existing vtable chains; modders
   should draw co-op overlays through `api->ui_overlay_text` / `api->ui_overlay_tris` (inside
   `SC_HOOK_OVERLAY`) rather than installing a third raw `Present` hook.
2. **FPS Cap and Borderless Windowing:** Do not enable both SporeKit's borderless/FPS cap and
   Ribosome's `graphics.dll` borderless/FPS cap simultaneously. SporeKit preserves external
   `kFrameLimitMS` overrides (`BUG-0779`), and F9 Mods flags detected external loaders.
3. **MinHook vs. Microsoft Detours:** `sporekit.dll` enforces a single MinHook owner per target VA,
   and `coop.dll` already installs 532 gameplay hooks. Never raw-detour functions already bridged by
   `SC_HOOK_*` (such as `TakeDamage`, `AbilityBar_Use`, `SaveGame`, `COMSerializer::Write`,
   `SimUpdate`, or `IBakeManager::Get`). Check `api->get_hook_collision_count()` during testing.
4. **32-Bit Virtual Address Space (4GB / LAA Patch):** Running heavy `.package` mods (Dark
   Injection, 4096px textures, Sneky Graphics) alongside SporeCoop + Ribosome easily exceeds 2 GB
   without the 4GB Large Address Aware patch. Monitor `api->get_memory_status(&mem)` and keep
   `mem.laa_enabled == 1` for heavily modded sessions.
5. **Optional Ribosome Native Plugin Bridge:** A tiny Ribosome native plugin (`ribosome/plugins/`)
   can call `sporecoop_try_connect(SC_MOD_ABI_VERSION)` and register C-to-Luau bindings via
   Ribosome's `add_script_function`, exposing `plugins.coop.isHost()`, `plugins.coop.send(...)`, and
   `plugins.coop.stage()` directly to sandboxed Luau mods!

---

## Manifest Schema (`mod.json`) and Offline Validator

Every managed mod under `SporebinEP1/mods/coop_mods/<id>/` ships a UTF-8 `mod.json` with **zero
`U+2014` em dashes**. Validate individual manifests or an entire mods directory offline using:

```bash
python3 tools/mod_validate.py mods/coop_mods --show-order
python3 tools/mod_validate.py --self-test
```

| Field | Required | Type / Format | Semantics |
|---|---|---|---|
| `id` | Yes | `^[a-z0-9][a-z0-9._-]{1,35}$` | Canonical mod ID (2..36 chars so persistence key `mod.<id>` stays <= 40 chars). |
| `name` | Yes | UTF-8 string (<= 95 B) | Human-readable display name in F9 Mods tab and mismatch diffs. |
| `version` | Yes | Semver (`X.Y.Z[-pre][+build]`) | Used for dependency `min_version` checks and peer diff reporting. |
| `author` | No | UTF-8 string (<= 63 B) | Displayed in the F9 Mods inspector card. |
| `description` | No | UTF-8 string | Displayed in tooltips and inspector card. |
| `kind` | Yes | `sdk_dll` \| `modapi_bridge` \| `package` \| `hybrid` \| `external_loader` | Packaging and load mechanism. |
| `tier` | Yes | `client_only` \| `asset_compat` \| `gameplay_sync` | Multiplayer handshake classification. |
| `entry` | `sdk_dll`, `hybrid` | Safe relative `.dll` path | No `..`, no drive letters, no leading slash; disallowed for `package`. |
| `packages` | `package`, `hybrid` | Array of safe relative `.package` paths | Mounted in listed order; hashed into `gameplay_hash` / `asset_hash`. |
| `min_coop_version` | No | `X.Y.Z` or `X.Y.Z.W` | Minimum SporeCoop version required (e.g. `"0.8.99"`). |
| `dependencies` | No | Array of `{ "id", "min_version"? }` | Hard dependencies; missing or too-old deps block load. |
| `load_after` | No | Array of mod IDs | Soft ordering hint (applied if target mod is installed). |
| `load_before` | No | Array of mod IDs | Soft ordering hint (applied if target mod is installed). |
| `claims` | No | Array of `^[a-z][a-z0-9_]*(\.[a-z0-9_-]+)*$` | Exclusive subsystem ownership (e.g. `"combat.damage"`). Two mods claiming the same key are flagged as a conflict in F9 Mods. |
| `options` | No | Array of option objects | Declarative settings rendered in F9 Mods (`key`, `label`, `kind`: `toggle`/`choice`/`int`/`int_range`, `default_val`, `min_val`, `max_val`, `choices`, `host_synced`, `tooltip`). |

---

## 12-Domain API Reference

All functions live in `ScModApi` (`sdk/include/sporecoop_mod_sdk.h`). Always guard optional or
future fields with `SC_SDK_HAS(api, field)`.

### Domain 1: Manifest, Registration, Claims and Query
* `register_mod(info, desc, out_handle)` / `unregister_mod(self)`: dynamic registration for external
  MSVC ModAPI / Ribosome bridge DLLs (native `mods/coop_mods/` DLLs already receive `self` in
  `sporecoop_mod_main`).
* `get_mod_count()`, `get_mod_at(index, out_info)`, `find_mod(mod_id, out_info)`: inspect loaded
  SDK DLLs, `.package` packs, ModAPI bridges, and external loaders.
* `peer_mod_status(peer_id, mod_id, out_info)`: query whether a connected peer has a mod matched,
  missing, extra, version-mismatched, or hash-mismatched (`ScPeerModState`).

### Domain 2: Session, Roster, Authority and Stage
* `get_session_info(out_info)`: fills `ScSessionInfo` (role, local peer ID, peer count, stage,
  raw Spore mode ID, world ID/name, mismatch policy, `is_rivals`, `paused`, `session_tick`).
* `get_peer_count()`, `get_peer_info(index, out_info)`: iterate connected peers (`peer_id`, stage,
  RTT, place ID, `has_mod_cap`, name, persistent `player_key`).
* `get_local_player_key(buf, cap)`: persistent out-of-slot store key (`"host"` or `"s:<16 hex>"`).
* `is_host()`, `is_solo()`, `current_stage()`, `is_rivals_mode()`: fast authority and mode checks.

### Domain 3: Namespaced Custom Net and Sync Config
* `net_register_channel(self, name, flags, out_channel)` / `net_unregister_channel(self, ch)`:
  allocate a logical channel scoped to your mod ID (zero wire ID collisions!).
* `net_set_handler(self, ch, fn, user, destroy)`: main-thread receive handler with exact-once
  `destroy(user)`.
* `net_send_to_peer`, `net_send_to_host`, `net_broadcast`: send reliable (up to 65,535 bytes) or
  unreliable (up to 1,140 bytes) packets over Family 11 `MSG_MOD_NET`.
* `sync_kv_set`, `sync_kv_get`, `sync_kv_subscribe`, `sync_kv_unsubscribe`: host-authoritative
  replicated mod key-value pairs synchronized over `MSG_MOD_SYNC`.

### Domain 4: Entity, LiveRef, Ext-State and Limit Guards
* `entity_from_raw(raw_obj, noun_hint, out_handle)`, `entity_resolve(handle)`,
  `entity_is_live(handle)`: safe opaque `ScEntityHandle { serial, noun, raw_hint }` backed by
  SporeCoop's `game::LiveRef`. Never hold raw `void*` game pointers across frames!
* `entity_get_net_id(handle, out_net_id)`, `entity_by_net_id(net_id, out_handle)`: bidirectional
  bridge between native Spore objects and SporeCoop replicated `net_id`s.
* `entity_set_ext_state`, `entity_get_ext_state`, `entity_subscribe_ext_state`,
  `entity_unsubscribe_ext_state`: attach versioned key-value blobs to any replicated entity
  (automatically included in late-join snapshots via `MSG_MOD_SYNC`).
* `limit_guard_request(self, kind, requested_cap, out_effective_cap)`: cooperatively raise vanilla
  sanity caps (effective cap = max across all loaded mods, clamped to hard safety ceiling;
  automatically restored when your mod unloads!):

| `ScLimitKind` | Vanilla Default | Hard Safety Ceiling | Primary Mod Use Case |
|---|---:|---:|---|
| `SC_LIMIT_CITIES` | 10 | 256 | Civ-Insanity (#40) |
| `SC_LIMIT_COLONIES` | 3 | 512 | UnlimitedColoniesOnPlanet (#44) |
| `SC_LIMIT_NESTS` | 16 | 128 | Davo's Creature Overhaul (#34) |
| `SC_LIMIT_PACK_SIZE` | 3 | 32 | Creature Overhaul (#34), Play as Epic (#37) |
| `SC_LIMIT_TRIBE_POP` | 12 | 64 | Challenging Tribal Stage (#39) |
| `SC_LIMIT_GA_PROPS` | 512 | 8192 | Project Worldcrafter (#47) |
| `SC_LIMIT_GA_TEXT_BYTES` | 192 | 4096 | AdventureTextLimitBreak (#50) |
| `SC_LIMIT_PLANET_RADIUS_SCALE` | 100 (1.0x) | 1600 (16.0x) | 8x Planets / Spainter / 2x Civ |
| `SC_LIMIT_CUSTOM_SPICES` | 6 | 256 | Interstellar Industries (#43), Simply Spice |

> **Wire-format compatibility ceilings (GA & Civ):** To keep wire packets 100% compatible with
> 0.8.x peers and golden wire snapshots, built-in `MSG_ADV_EDITOR` `K_SNAPSHOT` stays capped at
> `wire::adv_editor::kMaxMarkers = 1024` (`kMaxChunks = 64` x `kMaxMarkersPerChunk = 16`),
> `adv_editor_ext::AdventureMeta` stays capped at `kMaxDescUnits = 256` UTF-16 code units
> (512 bytes; name/tags `128` units), and `civ.cpp` trade-route indices use `uint8_t` (max 256
> cities). Raising `SC_LIMIT_GA_PROPS` or `SC_LIMIT_GA_TEXT_BYTES` lifts SporeCoop's local
> editor scan/hook limits immediately; mods replicating >1024 markers or >256 UTF-16 description
> code units across peers should carry the overflow payload on a mod `MSG_MOD_NET` reliable
> channel or `MSG_MOD_SYNC`.

### Domain 5: Typed Stage and Subsystem Hooks
* `hook_add(self, hook_id, priority, fn, user, destroy)` / `hook_remove(handle)`.
* See the full 65-hook reference table in [Typed Stage and Subsystem Hooks](#typed-stage-and-subsystem-hooks-all-65-hooks).

### Domain 6: Persistence and Autosave
* `store_put_world`, `store_get_world`, `store_put_player`, `store_get_player`: out-of-slot
  persistence backed by `store::add("mod.<id>")` (up to 32 KiB per mod; never pollutes `.spo` save
  slots transferred over the wire; preserved verbatim if the mod is temporarily disabled).
* `config_get_int`, `config_set_int`, `config_get_str`, `config_set_str`: per-mod local INI file
  (`mods/coop_mods/<id>/config.ini`).
* `autosave_inhibit(self, inhibit, reason)`: coordinate with SporeCoop's autosave manager during
  multi-step mod transactions or external autosave coexistence (`SporeAutoSave` #21).

### Domain 7: DBPF, PropertyList and Asset Helpers
* `dbpf_gameplay_hash(out_gameplay_hash, out_asset_hash)`: query active gameplay and asset digests.
* `dbpf_package_count()`, `dbpf_package_info(index, out_info)`: inspect mounted stock and custom
  `.package` archives (including `BP1` Creepy & Cute and `BP2_Data` Bot Parts).
* `part_register_fallback_hint(self, hint)`: register custom rigblock fallback hints
  (`SC_PART_HINT_INVISIBLE`, `SC_PART_HINT_EFFECT`, `SC_PART_HINT_CUSTOM_SHADER`,
  `SC_PART_HINT_ABILITY_BEARING`, `SC_PART_HINT_OMIT_ON_FALLBACK`) consumed by `creations.cpp`.
* `prop_override_audit_add(self, prop_key, prop_id, value_hash, affects_gameplay)`: report runtime
  post-init `App::PropertyList` mutations (such as UPE #19 patches) into the lobby gameplay digest.
* `prop_get_u32`, `prop_set_u32`, `prop_get_f32`, `prop_set_f32`: safe in-memory
  `App::IPropManager` / `App::PropertyList` reads and reverted-on-unload writes (returning
  `SC_ERR_NOT_FOUND` / `SC_ERR_UNSUPPORTED` honestly when `IPropManager` or the requested
  property list is unavailable; successful writes automatically record a gameplay UPE audit entry).

### Domain 8: UI, HUD, Options, Overlay, Hotkeys and i18n
* `ui_notify(self, kind, utf8_text)`, `ui_chat_post(self, utf8_text, broadcast)`,
  `ui_hud_set_line(self, slot_key, utf8_text, argb)`: integrate cleanly with SporeCoop's native
  toasts, chat, and HUD dock.
* `ui_register_option(self, def, on_change, user, destroy)`, `ui_get_option_int`,
  `ui_set_option_int`: declarative `toggle`, `choice`, and `int_range` controls rendered natively
  inside the F9 Cosmic Glass **Mods** tab with optional `host_synced` replication.
* `ui_overlay_text`, `ui_overlay_tris`, `ui_world_to_screen`: bounded D3D9 overlay drawing valid
  inside `SC_HOOK_OVERLAY`.
* `input_register_hotkey`, `input_unregister_hotkey`: conflict-checked hotkeys separated from
  SporeCoop's F9 / Chat chords.
* `i18n_get_lang()` (`"en"`, `"ru"`, `"hu"`, `"es"`, `"zh"`), `i18n_register_string`, `i18n_tr`.

### Domains 9-12: Threading, Engine Interop, Shim and Diagnostics
* `run_outside_frame(self, fn, destroy, user)` and `run_on_main(self, fn, destroy, user)`:
  marshaled main-thread execution with guaranteed exact-once `destroy(user)` even if dropped on
  mod unload (`BUG-2221`).
* `inside_frame()`: returns `1` while inside `IDirect3DDevice9::Present()`.
* `sym_lookup(name)` and `rebase(va_from_400000)`: resolve verified GOG 2024 / Steam EP1 addresses
  from `data/symbols/overrides_dc04aee5.sym`.
* `log(self, level, fmt, ...)`: formatted logging into `mods/logs/sporekit.log` with mod ID prefix.
* `diag_set_context(self, fn, user, destroy)`: append mod state to `SporeCoop-report-*.zip`.
* `get_memory_status(out_status)`: live 32-bit VA health (`laa_enabled`, `total_va_mb`, `used_va_mb`,
  `free_va_mb`, `largest_free_block_mb`, `severity`).
* `get_hook_collision_count()`, `time_seconds()`, `frame_index()`, `get_coop_version()`.

---

## Typed Stage and Subsystem Hooks (All 65 Hooks)

Listeners execute in **ascending `priority` order** (`-100` pre-filter, `0` normal, `+100` post),
tie-broken by registration order (FIFO). Return values:

* `SC_HOOK_CONTINUE (0)`: pass event unchanged to next listener and original handler.
* `SC_HOOK_MODIFIED (1)`: event fields were mutated; continue chain and apply changes.
* `SC_HOOK_BLOCK (2)`: stop chain immediately and cancel original action where permitted.

All hook dispatchers are snapshot-based (safe to call `hook_add` / `hook_remove` inside a callback)
and record `modsdk_hooks::active_callback_mod_id()` in thread-local storage for instant VEH crash
attribution.

| Group | `ScHookId` | Event Struct | Blockable / Mutable Notes |
|---|---|---|---|
| **Lifecycle** | `SC_HOOK_SESSION_START` | `ScEvSessionStart` | Role, peer count, `is_rivals` |
| | `SC_HOOK_SESSION_END` | `ScEvSessionEnd` | Leave / disconnect / kick / unload |
| | `SC_HOOK_WORLD_ENTER` | `ScEvWorldEnter` | World ID/name, stage, host/resumed |
| | `SC_HOOK_WORLD_CHANGE` | `ScEvWorldChange` | Previous and new world IDs |
| | `SC_HOOK_STAGE_CHANGE` | `ScEvStageChange` | Semantic `ScStageId` + raw Spore mode IDs |
| | `SC_HOOK_PLAYER_JOIN` | `ScEvPlayerJoin` | Peer ID, name, `player_key`, `has_mod_cap` |
| | `SC_HOOK_PLAYER_LEAVE` | `ScEvPlayerLeave` | Peer ID, reason, `player_key` |
| | `SC_HOOK_TICK` | `ScEvTick` | End of phase 7 (queues net before phase 8 flush) |
| | `SC_HOOK_WORLD_TICK` | `ScEvWorldTick` | Pre-stage world tick (phase 4) |
| | `SC_HOOK_OVERLAY` | `ScEvOverlay` | Valid window for `ui_overlay_text` / `tris` |
| | `SC_HOOK_SAVE_BEFORE` | `ScEvSaveBefore` | Bracket before `SaveGame` |
| | `SC_HOOK_SAVE_AFTER` | `ScEvSaveAfter` | Bracket after `SaveGame` (`wrote_ok`) |
| **Cell** | `SC_HOOK_CELL_STEP` | `ScEvCellStep` | Right after `SimUpdate` |
| | `SC_HOOK_CELL_MODEL_KEY` | `ScEvCellModelKey` | Mutable `model_key` override |
| | `SC_HOOK_CELL_DAMAGE` | `ScEvCellDamage` | Mutable `damage`, blockable |
| | `SC_HOOK_CELL_PART_UNLOCK` | `ScEvCellPartUnlock` | Custom Cell part unlocks |
| **Creature** | `SC_HOOK_CREATURE_DAMAGE` | `ScEvCreatureDamage` | Mutable `damage`, blockable |
| | `SC_HOOK_CREATURE_DNA_GAIN` | `ScEvCreatureDnaGain` | Positive DNA gains (`delta > 0`), mutable `amount`, blockable |
| | `SC_HOOK_CREATURE_ABILITY_USE` | `ScEvCreatureAbilityUse` | Blockable (cooldown/energy read-only/advisory) |
| | `SC_HOOK_CREATURE_SOCIAL_RESULT` | `ScEvCreatureSocialResult` | Mutable `dna_reward` |
| | `SC_HOOK_CREATURE_PART_UNLOCK` | `ScEvCreaturePartUnlock` | Bone pile / Alpha / mod unlocks |
| | `SC_HOOK_CREATURE_KO_REVIVE` | `ScEvCreatureKoRevive` | Mutable `downed_timer_sec` (`[1, 300]` s), blockable |
| | `SC_HOOK_NPC_LIFECYCLE` | `ScEvNpcLifecycle` | Spawn, death, despawn, pickup, drop |
| **Tribe** | `SC_HOOK_TRIBE_COMMAND` | `ScEvTribeCommand` | Order interception, blockable |
| | `SC_HOOK_TRIBE_BUILDING` | `ScEvTribeBuilding` | Place/destroy/upgrade, blockable |
| | `SC_HOOK_TRIBE_STANCE` | `ScEvTribeStance` | Mutable `new_stance`, blockable |
| | `SC_HOOK_TRIBE_FOOD_DELTA` | `ScEvTribeFoodDelta` | Mutable `delta`, blockable |
| | `SC_HOOK_TRIBE_GRADUATE` | `ScEvTribeGraduate` | Outcome card observation, blockable before cinematic end |
| **Civ** | `SC_HOOK_CIV_CITY_EVENT` | `ScEvCivCityEvent` | Capture, buy, convert, found, building |
| | `SC_HOOK_CIV_SUPERWEAPON` | `ScEvCivSuperweapon` | Superweapon launch, blockable |
| | `SC_HOOK_CIV_WALLET_DELTA` | `ScEvCivWalletDelta` | Mutable `delta`, blockable |
| | `SC_HOOK_CIV_DESIGN` | `ScEvCivDesign` | City/vehicle design assignment |
| | `SC_HOOK_CIV_VEHICLE_SPAWN` | `ScEvCivVehicleSpawn` | Mutable `allow_out_of_bounds`, blockable before spend suppression |
| **Space** | `SC_HOOK_SPACE_STAR_ENTER` | `ScEvSpaceStarEnter` | Star/planet entry and planet count |
| | `SC_HOOK_SPACE_TOOL_USE` | `ScEvSpaceToolUse` | Blockable (energy/cooldown/ammo read-only/advisory) |
| | `SC_HOOK_SPACE_TERRAFORM` | `ScEvSpaceTerraform` | Mutable temp/atmo deltas, T-score read, water blockable |
| | `SC_HOOK_SPACE_COLONY` | `ScEvSpaceColony` | Blockable (`allow_t0_colony` advisory) |
| | `SC_HOOK_SPACE_DIPLOMACY` | `ScEvSpaceDiplomacy` | Mutable `relation_delta`, blockable |
| | `SC_HOOK_SPACE_TRADE` | `ScEvSpaceTrade` | 32-bit `resource_id`, mutable `unit_price`, blockable |
| | `SC_HOOK_SPACE_BADGE` | `ScEvSpaceBadge` | Mutable `is_joker_lock` suppression, blockable |
| **GA** | `SC_HOOK_ADV_ACT_CHANGE` | `ScEvAdvActChange` | Act transitions |
| | `SC_HOOK_ADV_STATE` | `ScEvAdvState` | Intro / playing / won / lost / editing, blockable |
| | `SC_HOOK_ADV_GOAL` | `ScEvAdvGoal` | Mutable `progress` / `completed`, blockable |
| | `SC_HOOK_ADV_CHECKPOINT` | `ScEvAdvCheckpoint` | Mutable `act_index` on restore, blockable |
| | `SC_HOOK_ADV_REWARD` | `ScEvAdvReward` | Read-only/advisory observation on win |
| | `SC_HOOK_ADV_EDITOR_OP` | `ScEvAdvEditorOp` | Mutable `scale`, prop count, text length, blockable |
| **Editors & Parts** | `SC_HOOK_EDITOR_ENTER` | `ScEvEditorEnter` | Editor session entry |
| | `SC_HOOK_EDITOR_EXIT` | `ScEvEditorExit` | Editor exit + `saved` flag & `creation_key` |
| | `SC_HOOK_CREATION_BAKE` | `ScEvCreationBake` | Skin/mesh bake metadata |
| | `SC_HOOK_CREATION_SERIALIZE` | `ScEvCreationSerialize` | Extended paint/scale/force-save transfer |
| | `SC_HOOK_PART_SUBSTITUTE` | `ScEvPartSubstitute` | Mutable `replacement_part` (validated) / `omit_part` (strips leaf blocks) |
| | `SC_HOOK_VALIDATION_POLICY` | `ScEvValidationPolicy` | Mutable `allow` (Force Save / complexity) |
| **System** | `SC_HOOK_DAMAGE_GENERIC` | `ScEvDamageGeneric` | Cross-stage damage filter, mutable `damage`, blockable |
| | `SC_HOOK_RESOURCE_REGISTER` | `ScEvResourceRegister` | Custom 32-bit spices / minerals / goods, mutable `base_value` |
| | `SC_HOOK_TRANSACTION` | `ScEvTransaction` | Cross-stage ledger (`int64_t delta`), mutable, blockable |
| | `SC_HOOK_DIPLOMACY_DELTA` | `ScEvDiplomacyDelta` | Cross-stage faction relationship delta, mutable, blockable |
| | `SC_HOOK_STAGE_VOTE` | `ScEvStageVote` | Stage vote / evolve offer observation |
| | `SC_HOOK_CHEAT_COMMAND` | `ScEvCheatCommand` | Inspect or block console cheat commands (`SC_HOOK_BLOCK`) |
| | `SC_HOOK_CHAT_MESSAGE` | `ScEvChatMessage` | Observe, mutate `text`, or block outbound/inbound chat |
| | `SC_HOOK_SAVE_STRIP_OBJ` | `ScEvSaveStripObj` | Strip mod-spawned ephemeral entities from `.spo` |
| | `SC_HOOK_SAVE_STRIP_KEY` | `ScEvSaveStripKey` | Rewrite ephemeral resource keys during save |
| **Total-Conversion (v1.1)** | `SC_HOOK_CREATURE_ACTION` | `ScEvCreatureAction` | Wraps `cCreatureModeStrategy::ExecuteAction`; blockable via `SC_HOOK_BLOCK` |
| | `SC_HOOK_PLAY_ANIMATION` | `ScEvPlayAnimation` | Wraps `AnimatedCreature::PlayAnimation`; mutable `anim_id` & `loop`, blockable |
| | `SC_HOOK_PUPPET_POSE` | `ScEvPuppetPose` | Remote puppet pre-drive hook in `puppets.cpp`; mutable pos/quat/scale/anim + `skip_ground_clamp` |
| | `SC_HOOK_D3D_RESET` | `ScEvD3dReset` | D3D9 device lost/reset notification (`phase = 0` before reset, `1` after reset) |

---

## ABI Stability, Threading, Networking, Persistence, and F9 UI Rules

### 1. Cross-Compiler ABI Stability (32-bit MSVC <-> 32-bit MinGW-Clang)
* **Calling convention:** Every exported function and callback pointer uses `extern "C"` +
  `SC_CDECL` (`__cdecl`). Never use `__stdcall`, `__thiscall`, or C++ member pointers across the
  DLL boundary.
* **Append-only versioning:** `ScModApi` begins with `abi_version` and `struct_size`. Always check
  `SC_SDK_HAS(api, field)` before calling fields added after your minimum supported baseline.
* **Isolated DLL heaps:** SporeCoop links its runtime statically (`-static`), and MSVC ModAPI DLLs
  use their own CRT heap. Never call `free()` / `delete` on pointers owned by another DLL. Pass
  caller-allocated buffers or pair opaque `void* user` pointers with an explicit `ScDestroyFn`.
* **No C++ `bool` or STL types across ABI:** All ABI booleans are `uint8_t` (`0` or `1`). All
  structs are standard-layout trivially-copyable PODs with explicit `_pad` fields and 8-byte aligned
  `uint64_t` / `int64_t` / `double` fields.

### 2. Threading, `Present()` Purity, and `LiveRef` Safety
* **Never mutate engine state inside `Present()`:** UI widget creation/resizing, DBPF mounting,
  entity spawning/destruction, and saves MUST run outside `Present()`. Check `api->inside_frame()`
  and marshal work via `api->run_outside_frame(self, fn, destroy, user)` (or
  `bridge.post_outside_frame(...)`).
* **Never cache raw game pointers across frames:** Spore recycles pool and heap addresses across
  cinematics, editors, and stage transitions. Convert raw engine pointers to `ScEntityHandle` via
  `api->entity_from_raw` and validate each frame via `api->entity_resolve(handle)` (backed by
  `game::LiveRef` serial + noun checks).

### 3. Networking, Handshake (`CAP_MODS`), and Rate Limits
* **Zero protocol break:** SporeCoop preserves `kProtoVersion = 7` and negotiates mods via
  `CAP_MODS = 256` (`1u << 8`; bit `0x20` remains reserved). A compact 16-byte digest travels in
  `HELLO`/`WELCOME` (fitting under UDP `kMaxSingle = 1163` bytes), followed by full reliable
  inventories over Family 11 (`mods`): `MSG_MOD_MANIFEST (83)`, `MSG_MOD_NET (84)`, and
  `MSG_MOD_SYNC (85)`.
* **Payload and rate ceilings:** `MSG_MOD_NET` caps reliable payloads at **65,535 bytes** and
  unreliable datagrams at **1,140 bytes**. The host enforces both a per-peer aggregate token bucket
  (**256 KiB/s sustained**, **512 KiB burst**, **300 packets/s**, max **256** active mod buckets
  per peer) and a per-(peer, mod) token bucket (**64 KiB/s sustained**, **128 KiB burst**, **120
  packets/s**), drops relays for unknown `mod_id_hash`, and rate-limits `MSG_MOD_MANIFEST` (2/5 s,
  burst 4) so a misbehaving mod or peer can never starve core SporeCoop gameplay packets
  (`SC_ERR_RATE_LIMITED`).

### 4. Persistence (`mod.<id>`) and `savestrip`
* **Out-of-slot persistence:** `store_put_world` and `store_put_player` write to
  `<AppData>\Spore\Games-sporecoop-store\<slot>\<planet>.txt` under feature name `"mod.<id>"`
  (32 KiB per-mod budget). Never write sidecar files inside `Games/<slot>/` (world transfers copy
  slot folders over the wire).
* **Safe uninstall preservation:** SporeCoop's `player_store` preserves unknown features verbatim, so
  temporarily disabling a mod never wipes its campaign save data.
* **Save stripping:** If your mod spawns ephemeral runtime entities or temporary resource keys,
  subscribe to `SC_HOOK_SAVE_STRIP_OBJ` and `SC_HOOK_SAVE_STRIP_KEY` so they never corrupt vanilla
  `.spo` saves.

### 5. F9 Cosmic Glass Mods Tab and 3-Tier Compatibility Rules
* **3-Tier Classification:**
  1. `SC_MOD_TIER_CLIENT_ONLY (0)`: graphics, textures, shaders, UI skins, camera, audio, Discord
     RPC, crash fixes. Never causes a lobby mismatch.
  2. `SC_MOD_TIER_ASSET_COMPAT (1)`: custom parts and paints. Exact 1:1 fidelity when shared;
     lookalike substitution via `partprops` + `ScPartFallbackHint` when asymmetric.
  3. `SC_MOD_TIER_GAMEPLAY_SYNC (2)`: gameplay rules, tuning `.prop` overhauls, custom net/RPC
     mods. Governed by the host's `ScMismatchPolicy`: `WARN (0)`, `STRICT (1)`, or `ALLOW (2)`.
* **Declarative Options:** Options registered in `mod.json` or via `ui_register_option` (`toggle`,
  `choice`, `int_range`) render automatically in F9 -> **Mods** using Cosmic Glass toggles and
  dropdowns. Set `host_synced = 1` for host-authoritative campaign rules.
* **32-Bit Memory Health:** The F9 Mods footer monitors 32-bit VA space (`ok`, `warn` at < 350 MB
  free or > 80% used, `critical` at < 180 MB free or < 64 MB largest contiguous block) and warns
  explicitly when heavy packs run without the 4GB LAA patch.

---

## 50 Popular Spore Mods Compatibility and Porting Matrix

Synthesized from the Spore modding ecosystem audit (DavoOnline, Spore Mod Browser, and
`Spore-Community` GitHub). All 50 mods are accounted for across the three compatibility tiers:

* **Tier 1 (Client-Only, Zero Porting Required):** 11 pure client-only mods (#13, #20-#29) plus
  local editor UX of #11, #14, #15.
* **Tier 2A / 2B (Managed `.package`, Zero C++ Porting Required):** 20 pure DBPF asset & gameplay
  overhaul mods (#4-#10, #17, #33-#35, #37-#40, #42-#43, #45, #47, plus creation output of #11,
  #14, #15, #18).
* **Tier 3 (C++ ModAPI / Hybrid, Drop-In `sporecoop_try_connect` Bridge):** 16 active code mods
  (#1-#3, #12, #16, #18-#19, #30-#32, #36, #41, #44, #46, #48-#50).

### Category A: Major Multi-Stage Overhauls (#1-#5)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 1 | **Dark Injection** (Davo, rob55rod, Splitwirez) | Hybrid `.sporemod` | Gameplay-Sync (SDK Bridge) + Asset-Compat + Client-Only UI | `dbpf_gameplay_hash`, `part_register_fallback_hint`, `SC_HOOK_CREATION_SERIALIZE`, `SC_HOOK_VALIDATION_POLICY`, `SC_HOOK_CREATURE_ABILITY_USE`, `get_memory_status`, `get_hook_collision_count` | Separate client-only Dark UI / Flexible Camera components from gameplay ability components in per-component hashing; enforce 4GB LAA warning; chain editor detours cleanly. |
| 2 | **Spore Resurrection: Next Steps (SRNS)** (rob55rod, emd4600 et al.) | Hybrid `.sporemod` | Gameplay-Sync (SDK Bridge) + Asset-Compat | `peer_mod_status`, `part_register_fallback_hint`, `SC_HOOK_CREATION_SERIALIZE`, `SC_HOOK_EDITOR_ENTER`/`EXIT`, `SC_HOOK_CREATURE_ABILITY_USE`, `get_hook_collision_count` | Register `SC_PART_HINT_CUSTOM_SHADER` hints for custom `.smt`/`.rw4` parts; match part ability hashes across peers. |
| 3 | **Solar Spore** (VanillaCold) | Hybrid `.sporemod` | Gameplay-Sync (SDK Bridge) | `sporecoop_try_connect`, `net_register_channel`, `entity_get_net_id`, `limit_guard_request` (`SC_LIMIT_CITIES`, `SC_LIMIT_PACK_SIZE`), `SC_HOOK_NPC_LIFECYCLE`, `SC_HOOK_SPACE_STAR_ENTER`, `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_TRANSACTION`, `store_put_world` | Gate nestless pack AI & 3-75 planet star rules on `is_authoritative()`; replicate Lv4/ammo tools via `SC_HOOK_SPACE_TOOL_USE` and persist custom `cStrategy` state in `store_put_world`. |
| 4 | **BetterSpore** (BallLightning) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `part_register_fallback_hint`, `SC_HOOK_VALIDATION_POLICY`, `limit_guard_request` | Zero-code support via managed `mod.json` (`tier: "gameplay_sync"`) enforcing identical `.package` load order & gameplay TGI digest across peers. |
| 5 | **PlatinumSpore** (vexx32) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `part_register_fallback_hint`, `limit_guard_request`, `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_VALIDATION_POLICY` | Zero-code support via `mod.json` gameplay digest lock; declare raised city/vehicle/complexity caps so SporeCoop sanity checks accept modded states. |

### Category B: Parts Packs and Asset Expansions (#6-#10)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 6 | **CamBen Color Pack (CBCP)** (CamBen) | DBPF `.package` | Asset-Compat (Zero-Code) | `dbpf_package_info`, `peer_mod_status`, `SC_HOOK_PART_SUBSTITUTE`, `SC_HOOK_CREATION_SERIALIZE` | Works out-of-the-box as `asset_compat`: exact 1:1 parts when all peers install it; `partprops` lookalike fallback + F9 visual badge when asymmetric. |
| 7 | **Pandora's Toolbox** (IHaveNoIdea / MADPSI) | DBPF `.package` | Asset-Compat (Zero-Code) | `part_register_fallback_hint` (`SC_PART_HINT_INVISIBLE`, `SC_PART_HINT_EFFECT`, `SC_PART_HINT_OMIT_ON_FALLBACK`), `SC_HOOK_PART_SUBSTITUTE`, `SC_HOOK_VALIDATION_POLICY` | Mark invisible structural connectors and floating `.effdir` parts with `OMIT_ON_FALLBACK` so vanilla peers never replace a hidden connector with a giant horn. |
| 8 | **Strange & Beautiful** (Peridot) | DBPF `.package` | Asset-Compat (Zero-Code) | `dbpf_gameplay_hash`, `part_register_fallback_hint` (`SC_PART_HINT_ABILITY_BEARING`), `SC_HOOK_CREATION_SERIALIZE`, `get_memory_status` | Stat-bearing anatomical parts preserve ability tiers via `partprops`; monitor 32-bit VA usage with `get_memory_status` for high-poly `.rw4` herds. |
| 9 | **Integrated Integument (Fur Mod)** (Disgustedorite) | DBPF `.package` | Asset-Compat (Zero-Code) | `part_register_fallback_hint` (`SC_PART_HINT_CUSTOM_SHADER`, `SC_PART_HINT_OMIT_ON_FALLBACK`), `SC_HOOK_CREATION_BAKE` | Flag shell/fur shader parts with `SC_PART_HINT_CUSTOM_SHADER` so remote skinbaking never crashes on peers missing the custom shader. |
| 10 | **Bot Parts Patch (`BP2_Data`)** (Maxis + Community Fix) | DBPF `.package` | Asset-Compat (Zero-Code) | `dbpf_package_info`, `peer_mod_status`, `SC_HOOK_PART_SUBSTITUTE` | First-class DLC detection for `BP1` (Creepy & Cute) and `BP2_Data` (Bot Parts); disables fallback when all peers own `BP2_Data`, falls back cleanly otherwise. |

### Category C: Editor Mechanics, Painting, Scaling, Complexity and Validation (#11-#18)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 11 | **Advanced CE** (VanillaCold) | ModAPI DLL (UPE) | Client-Only (Editor) / Asset-Compat (Output) | `prop_override_audit_add` (`affects_gameplay=0`), `SC_HOOK_CREATION_SERIALIZE`, `input_register_hotkey` | Editor free-axis manipulators need no peer mod; preserve exact rigblock local transforms across creation transfer and avoid `Shift`/`Ctrl` chord conflicts. |
| 12 | **Advanced Creature Paint (ACP)** (emd4600) | Hybrid `.sporemod` | Gameplay-Sync / Asset-Compat (SDK Bridge) | `sporecoop_try_connect`, `SC_HOOK_CREATION_SERIALIZE`, `SC_HOOK_EDITOR_EXIT`, `peer_mod_status` | Preserve extra ACP per-part paint records during DBPF creation repacking; flag visual degradation in F9 Mods if a peer lacks ACP. |
| 13 | **Enhanced Color Picker (ECP)** (emd4600) | Hybrid `.sporemod` | Client-Only (Zero-Code) | `SC_HOOK_CREATION_SERIALIZE` (passthrough) | Writes standard 32-bit RGB natively understood by vanilla Spore; classify `client_only` so it never triggers lobby mismatch. |
| 14 | **SporeStacker / ToggleStacker** (Mx3Brainpower / Community) | Hybrid / DBPF | Client-Only (Editor) / Asset-Compat (Output) | `prop_override_audit_add`, `SC_HOOK_CREATION_SERIALIZE`, `input_register_hotkey` | Stacked rigblocks load natively on peers; register ToggleStacker hotkey via `input_register_hotkey` to prevent chord overlap. |
| 15 | **Infinite Part Scaling (IPS)** (Zarklord) | ModAPI DLL (UPE) | Client-Only (Editor) / Asset-Compat (Output) | `prop_override_audit_add`, `SC_HOOK_CREATION_SERIALIZE`, `SC_HOOK_VALIDATION_POLICY` | Coordinate scale-bounds checks through `SC_HOOK_VALIDATION_POLICY` (`check_kind=2`) so extreme part scales do not trip puppet sanitizers. |
| 16 | **Force Save** (Davo / rob55rod) | ModAPI DLL / DBPF | Gameplay-Sync (SDK Bridge) | `SC_HOOK_VALIDATION_POLICY` (`check_kind=0`), `SC_HOOK_CREATION_SERIALIZE`, `ui_register_option` (`host_synced=1`) | High crash hazard on missing-mouth/broken-bone puppets; gate behind a host-synced F9 option ("Allow Force-Saved Creations") and defensive receiver validation. |
| 17 | **Infinite / Unlimited Complexity** (Davo / Community) | DBPF `.package` / DLL | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_VALIDATION_POLICY` (`check_kind=1`), `SC_HOOK_CREATION_SERIALIZE`, `get_memory_status` | Allow elevated complexity limits and chunked large-creation transfers; warn when 500-part puppets threaten 32-bit VA space. |
| 18 | **Spore-CreatureOutfitter** (Liskomato) | Hybrid `.sporemod` | Asset-Compat / Gameplay-Sync (SDK Bridge) | `part_register_fallback_hint`, `SC_HOOK_CREATION_SERIALIZE`, `SC_HOOK_CREATURE_ABILITY_USE`, `peer_mod_status` | Keep outfitter rigblock attachments intact in Creature Stage creation sync; optionally hash-lock Captain combat part abilities in Creature Stage. |

### Category D: Core Frameworks, Fixes, Graphics, Camera, UI and Utilities (#19-#31)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 19 | **Universal Property Enhancer (UPE)** (Zarklord) | ModAPI DLL | Gameplay-Sync (Infrastructure Bridge) | `sporecoop_try_connect`, `prop_override_audit_add`, `get_hook_collision_count` | Call `prop_override_audit_add` for each post-init `PropertyList` patch so runtime RAM mutations enter `dbpf_gameplay_hash` (closing the disk-only hash blind spot). |
| 20 | **SporeCrashFix** (Rosalie241) | ModAPI DLL | Client-Only (Zero-Code) | `get_hook_collision_count`, `diag_set_context` | Works out-of-the-box with zero peer requirement; verify zero hook conflicts with SporeKit/SporeCoop fixes via `get_hook_collision_count()`. |
| 21 | **SporeAutoSave** (Rosalie241) | ModAPI DLL | Client-Only (Bridge Recommended) | `sporecoop_try_connect`, `is_solo`, `autosave_inhibit`, `SC_HOOK_SAVE_BEFORE`/`AFTER` | Pause external wall-clock autosaves on guests (or yield to SporeCoop's `autosave.cpp` during active co-op sessions) to prevent mid-sync hitches. |
| 22 | **Spore UI Fixer Framework (SPUIFF)** (Valla-Chan) | Hybrid `.sporemod` | Client-Only (Zero-Code) | `dbpf_gameplay_hash` (excludes `.spui` TGIs) | Client-only UTFWin 60 FPS & HiDPI fixer; excluded from gameplay TGI hashing and coexists with SporeCoop's D3D9 Cosmic Glass F9 panel. |
| 23 | **Sneky Graphics** (Snek) | DBPF `.package` | Client-Only (Zero-Code) | `dbpf_gameplay_hash` (excludes LOD/graphics TGIs), `get_memory_status` | Pure client-side graphics/LOD pack; automatically excluded from gameplay mismatch checks; monitor 32-bit VA with LAA. |
| 24 | **HD Creature Textures (2048/4096px) & 60 FPS** (Community) | DBPF `.package` + Config | Client-Only (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_TICK` (dt-normalized), `get_memory_status` | Mixed 30/60 FPS peers stay synchronized via wall-time interpolation; strongly recommend 4GB LAA patch when baking 4096px puppets. |
| 25 | **Flexible Camera / Better Editor Camera** (Davo / Valla-Chan) | ModAPI DLL / DBPF | Client-Only (Zero-Code) | `input_register_hotkey`, `ui_world_to_screen` | Strictly client-side camera bounds; exclude camera `.prop` TGIs from gameplay hashes and avoid hotkey overlap with F9/Chat. |
| 26 | **Zerbie's Interface Mod** (ZerbieSlug) | DBPF `.package` | Client-Only (Zero-Code) | `dbpf_gameplay_hash` (excludes `.spui`/sprite TGIs) | Cosmetic UTFWin theme; never flags lobby mismatch and preserves SporeCoop's Cosmic Glass overlay separation. |
| 27 | **Spore-Rich-Presence (Discord RPC)** (plencka / Spore-Community) | ModAPI DLL | Client-Only (Optional Bridge) | `sporecoop_try_connect`, `get_session_info`, `get_peer_count`, `SC_HOOK_SESSION_START`/`END`, `SC_HOOK_STAGE_CHANGE` | Works out-of-the-box; connecting to `ScModApi` lets Discord RPC display live co-op status (`"SporeCoop - Space Stage (3/4 Players)"`). |
| 28 | **SporeSteamInput** (Zarklord) | ModAPI DLL | Client-Only (Zero-Code) | `input_register_hotkey` | Works client-side via `steam_api.dll` export forwarding; register controller-bound overlay shortcuts cleanly. |
| 29 | **Spore-MultipleSaveFiles** (VanillaCold) | ModAPI DLL | Client-Only (Bridge Recommended) | `get_local_player_key`, `SC_HOOK_WORLD_CHANGE`, `get_hook_collision_count` | Avoid fighting SporeKit's `-sporekit-profile` `SHGetFolderPathW` redirection; use SporeCoop's `store_put_world` for co-op metadata. |
| 30 | **Spore-LuaAPI** (Zarklord) | ModAPI DLL | Gameplay-Sync (Scripting Bridge) | `sporecoop_try_connect`, `register_mod`, `net_register_channel`, `net_broadcast`, `get_session_info`, `hook_add` | Bind `ScModApi` (`is_host`, `stage`, `send`, `on_rpc`, `hook_add`) into the Lua VM and pass loaded `.lua` script digest via `ScModDescriptor::content_hash64`. |
| 31 | **SporeEnterEditor / Spore-ChangeSpice** (VanillaCold) | ModAPI DLL | Gameplay-Sync (SDK Bridge) | `SC_HOOK_CHEAT_COMMAND`, `SC_HOOK_STAGE_CHANGE`, `SC_HOOK_SPACE_BADGE`, `is_host` | Route guest cheat commands through `SC_HOOK_CHEAT_COMMAND` for host-policy gating (Disabled / Host-Only / Mirror-to-Host) so guests cannot force-jump stages or mutate spice locally. |

### Category E: Cell Stage Mods (#32-#33)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 32 | **Cell Stage+ [UPE] / CellStagePartsAPI** (Zarklord) | Hybrid `.sporemod` (UPE) | Gameplay-Sync (SDK Bridge) | `prop_override_audit_add`, `part_register_fallback_hint`, `SC_HOOK_CELL_PART_UNLOCK`, `SC_HOOK_CELL_DAMAGE`, `SC_HOOK_CREATION_SERIALIZE` | Audit UPE cell part stats into gameplay hash; broadcast custom cell part unlocks via `SC_HOOK_CELL_PART_UNLOCK` + `net_broadcast`. |
| 33 | **3D Cell Editor** (Davo / Sid) | DBPF `.package` | Asset-Compat / Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_CELL_MODEL_KEY`, `SC_HOOK_CREATION_SERIALIZE`, `SC_HOOK_VALIDATION_POLICY` | Preserve Z-axis cell rigblocks across creation sync without corrupting 2D Cell physics projections; allow lifted cell complexity. |

### Category F: Creature Stage Mods (#34-#37)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 34 | **Davo's Creature Overhaul** (Davo) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `limit_guard_request` (`SC_LIMIT_NESTS`, `SC_LIMIT_PACK_SIZE`), `entity_set_ext_state`, `SC_HOOK_NPC_LIFECYCLE`, `SC_HOOK_CREATURE_DAMAGE` | Zero-code hash lock + raised nest/pack limits (20-creature nests, 20-Rogue packs); creature pickup/drop uses `SC_HOOK_NPC_LIFECYCLE` (`action=3/4`) + ext-state. |
| 35 | **Creature Stage Extender: Extended Edition** (Fefluffle) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_CREATURE_DNA_GAIN`, `peer_mod_status` | Strict `.prop` hash negotiation prevents 4x-vs-1x brain-bar stage desyncs with zero C++ changes. |
| 36 | **Valla's CreaturePartUnlockAPI** (Valla-Chan) | Hybrid `.sporemod` | Gameplay-Sync (SDK Bridge) + Asset-Compat | `sporecoop_try_connect`, `net_register_channel`, `SC_HOOK_CREATURE_PART_UNLOCK`, `part_register_fallback_hint`, `store_put_world` | Broadcast bone-pile & Alpha custom part unlocks to all packmates on `SC_HOOK_CREATURE_PART_UNLOCK` and persist unlocked sets in `store_put_world`. |
| 37 | **Play as Epic (Epic Creature Stage)** (Davo / Community) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `limit_guard_request` (`SC_LIMIT_PACK_SIZE`), `entity_set_ext_state`, `SC_HOOK_CREATURE_DAMAGE` | Propagate Epic scale/HP overrides via `entity_set_ext_state` and run Epic stomp/fireball AOE through host-authoritative `SC_HOOK_CREATURE_DAMAGE`. |

### Category G: Tribal and Civilization Stage Mods (#38-#40)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 38 | **Tribal Village Freedom** (Darhagonable) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_TRIBE_BUILDING`, `limit_guard_request` | Zero-code hash lock across peers; `SC_HOOK_TRIBE_BUILDING` lets expanded hut counts & village radii bypass vanilla placement bounds cleanly. |
| 39 | **Challenging Tribal Stage** (ReaverOfTheNight) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `limit_guard_request` (`SC_LIMIT_TRIBE_POP`), `SC_HOOK_TRIBE_FOOD_DELTA`, `SC_HOOK_TRIBE_STANCE`, `SC_HOOK_DAMAGE_GENERIC` | Request raised `SC_LIMIT_TRIBE_POP` (>12 villagers) and lock Tribal `.prop` tuning hash so food yields and raids stay host-authoritative. |
| 40 | **Civ-Insanity** (NeDether) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `limit_guard_request` (`SC_LIMIT_CITIES` -> 16), `SC_HOOK_CIV_VEHICLE_SPAWN` (`allow_out_of_bounds=1`), `SC_HOOK_CIV_CITY_EVENT`, `SC_HOOK_CIV_WALLET_DELTA` | Request `SC_LIMIT_CITIES = 16` and allow out-of-bounds vehicle/harvester spawns via `SC_HOOK_CIV_VEHICLE_SPAWN` with strict Civ `.prop` hash match. |

### Category H: Space Stage Mods (#41-#46)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 41 | **RattlerSPORE (Mining & Industry)** (Supes / NeDether) | Hybrid `.sporemod` | Gameplay-Sync (SDK Bridge) | `sporecoop_try_connect`, `net_register_channel`, `entity_set_ext_state`, `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_RESOURCE_REGISTER`, `SC_HOOK_TRANSACTION`, `SC_HOOK_SPACE_BADGE`, `store_put_world`, `ui_notify` | Replicate planet mineral nodes via `entity_set_ext_state` / `store_put_world`, drill tool activations via `SC_HOOK_SPACE_TOOL_USE`, custom minerals via `SC_HOOK_RESOURCE_REGISTER`, and Fabricator crafting RPCs via `net_register_channel`. |
| 42 | **Space Enhancement Mod** (cherrytree370) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_SPACE_STAR_ENTER`, `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_SPACE_DIPLOMACY`, `SC_HOOK_DAMAGE_GENERIC`, `SC_HOOK_VALIDATION_POLICY` | Zero-code hash lock aligns Lv12 empire HP/weapons (`Staff of Death`) and 1000 pc drive range; hooks preserve host authority over diplomacy & superweapons. |
| 43 | **Interstellar Industries / Simply Spice** (Rav & Jaycemonde / Davo) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `limit_guard_request` (`SC_LIMIT_CUSTOM_SPICES` -> 64), `SC_HOOK_RESOURCE_REGISTER`, `SC_HOOK_SPACE_TRADE`, `SC_HOOK_TRANSACTION` | Uses 32-bit `resource_id` in `ScEvSpaceTrade` / `ScEvResourceRegister` (replacing hardcoded 6-spice enums) so 40-50+ spices trade cleanly across peers. |
| 44 | **Spore-UnlimitedColoniesOnPlanet** (materusPL) | ModAPI DLL | Gameplay-Sync (SDK Bridge) | `sporecoop_try_connect`, `limit_guard_request` (`SC_LIMIT_COLONIES` -> 64), `SC_HOOK_SPACE_COLONY`, `SC_HOOK_SPACE_TOOL_USE` | Request raised `SC_LIMIT_COLONIES` so SporeCoop accepts >3 colonies per planet and replicates every Colony Incredi-Pak placement. |
| 45 | **Infinite Staff of Life & KisuTweaks** (Kisutora / Community) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_SPACE_TERRAFORM`, `SC_HOOK_SPACE_DIPLOMACY`, `SC_HOOK_SPACE_STAR_ENTER` | Zero-code hash lock aligns infinite-tool energy costs, instant T0->T3 terraforming, grudge overrides, and host-authoritative eco-disaster / pirate suppression. |
| 46 | **Grox Archetype Mod** (Community / Zarklord) | Hybrid `.sporemod` | Gameplay-Sync (SDK Bridge) + Asset-Compat | `sporecoop_try_connect`, `part_register_fallback_hint`, `SC_HOOK_SPACE_COLONY` (`allow_t0_colony=1`), `SC_HOOK_SPACE_TOOL_USE`, `SC_HOOK_SPACE_DIPLOMACY`, `SC_HOOK_SPACE_BADGE` | Set `allow_t0_colony = 1` on `SC_HOOK_SPACE_COLONY`, route stellar-destroyer tools through `SC_HOOK_SPACE_TOOL_USE`, and sync asymmetric Grox diplomacy rules on host. |

### Category I: Galactic Adventures (GA) Mods (#47-#50)

| # | Mod (Author) | Packaging | Tier | SporeCoop SDK Interfaces | Porting & Coexistence Notes |
|---:|---|---|---|---|---|
| 47 | **Project Worldcrafter** (MADPSI) | DBPF `.package` | Gameplay-Sync (Zero-Code) | `dbpf_gameplay_hash`, `limit_guard_request` (`SC_LIMIT_GA_PROPS` -> 8192), `SC_HOOK_ADV_EDITOR_OP`, `SC_HOOK_VALIDATION_POLICY` | Request raised `SC_LIMIT_GA_PROPS` and allow 0.001%-10000% prop scales in `SC_HOOK_ADV_EDITOR_OP` + `SC_HOOK_VALIDATION_POLICY` with matching `.prop` hash. |
| 48 | **Spore-AdventureCheckpoints** (Liskomato) | ModAPI DLL | Gameplay-Sync (SDK Bridge) | `sporecoop_try_connect`, `net_register_channel`, `SC_HOOK_ADV_ACT_CHANGE`, `SC_HOOK_ADV_STATE`, `SC_HOOK_ADV_CHECKPOINT`, `store_put_world`, `ui_register_option` | Gate Act-checkpoint restart on `is_authoritative()` and broadcast synchronized party restart + speedrun timer over a reliable `ScopedChannel`. |
| 49 | **Spore-Always100AdventurePoints / No Joker Badge** (Liskomato / Davo) | ModAPI DLL | Gameplay-Sync (SDK Bridge) | `sporecoop_try_connect`, `SC_HOOK_ADV_REWARD` (`captain_points=100`), `SC_HOOK_SPACE_BADGE` (`is_joker_lock=0`), `ui_register_option` (`host_synced=1`) | Host-synced F9 policy guarantees identical Captain XP awards and cheat-badge lock behavior across all co-op captains. |
| 50 | **Spore-AdventureTextLimitBreak** (+ Slot/Voice/Anim siblings) (Liskomato) | ModAPI DLL | Gameplay-Sync (SDK Bridge) | `sporecoop_try_connect`, `limit_guard_request` (`SC_LIMIT_GA_TEXT_BYTES` -> 4096), `SC_HOOK_ADV_EDITOR_OP`, `SC_HOOK_CREATION_SERIALIZE` | Request `SC_LIMIT_GA_TEXT_BYTES = 4096` so extended GA dialogue, act descriptions, and voice/animation metadata transfer intact without 192-byte truncation. |

---

## SDK v1.1: Total-Conversion Overhaul Extensions (SporeEat / Spainter Blueprint)

SDK v1.1 (`SC_MOD_ABI_VERSION = 1`, `SC_MOD_ABI_MINOR = 1`) is **100% append-only and binary
compatible** with v1.0: all 20 new `ScModApi` function pointers are appended strictly after
`get_coop_version`, and the 4 new `ScHookId` values (`62..65`, `SC_HOOK_COUNT = 66`) are appended
strictly after `SC_HOOK_SAVE_STRIP_KEY (61)`. Always guard v1.1 calls with `SC_SDK_HAS(api, field)`
(done automatically by `sc::Bridge`) so mods built against v1.1 degrade gracefully on older hosts.

These extensions close the 6 infrastructure gaps uncovered while porting mega-overhauls such as
**SporeEat 0.19.429** and **Spainter** (custom DDS paint sheets, underwater diving, custom flight
styles, sleeping/grabbing poses, Build-mode world props, Space-planet fauna, Trait sidecars,
large `mLibs/*.package` modpacks, and custom D3D9 depth-buffer shaders).

### (a) Content-Addressed Blobs (8 MiB DDS Textures) and Per-World Binary Files (4 MiB/File)

Standard `MSG_MOD_NET` packets cap at 64 KiB and `store_put_world` caps at 32 KiB per mod. Total
conversions that generate runtime DDS paint atlases (such as Spainter's `dibujos/sheet.dds`),
heightmaps, or large binary world state use two dedicated v1.1 primitives:

* **Content-Addressed Blobs (`SC_BLOB_MAX_BYTES = 8 MiB`):**
  * `blob_publish(self, bytes, len, flags, out_hash64)`: stores a binary blob locally under its
    deterministic 64-bit content hash and announces availability.
  * `blob_has(self, blob_hash64)` / `blob_read(self, blob_hash64, out_buf, cap, out_len)`:
    O(1) local cache lookup and read without re-transferring identical textures.
  * `blob_request(self, peer_id, blob_hash64, cb, user, destroy)`: streams chunks over
    `MSG_MOD_BLOB (86)` on a dedicated fair token bucket (separate from gameplay `MSG_MOD_NET`
    so a 2 MiB DDS transfer never starves combat RPCs). The callback reports `SC_BLOB_PROGRESS (1)`
    and terminates with `SC_BLOB_OK (0)`, `SC_BLOB_NOT_FOUND (2)`, `SC_BLOB_ERROR (3)`, or
    `SC_BLOB_TOO_LARGE (4)`.
* **Per-World Binary Files (`SC_WORLD_FILE_MAX_BYTES = 4 MiB` per file, `32 MiB` per mod per world):**
  * `world_file_put(self, key, bytes, len)`, `world_file_get(self, key, out_buf, cap, out_len)`,
    and `world_file_delete(self, key)` persist large binary payloads outside `.spo` save slots
    using strict traversal-safe keys (`^[a-zA-Z0-9._-]{1,64}$`, rejecting `..`, slashes, and drive
    prefixes).

### (b) `ExecuteAction`, `PlayAnimation`, `PuppetPose` and 20 Hz Puppet Ext State

Custom locomotion and emote systems (`EatDive`, `EatFlight`, `EatSleep`, `EatGrab`) need both
engine-level interception and lightweight pose-stream synchronization without burning reliable RPCs:

* **`SC_HOOK_CREATURE_ACTION (62)` (`ScEvCreatureAction`):** wraps
  `App::cCreatureModeStrategy::ExecuteAction` with `actor`, `action_id`, `game_mode`, `is_host`,
  and raw `data_ptr`. Return `SC_HOOK_BLOCK` to suppress or replace vanilla creature actions.
* **`SC_HOOK_PLAY_ANIMATION (63)` (`ScEvPlayAnimation`):** wraps
  `Anim::AnimatedCreature::PlayAnimation` with `creature`, `net_id`, mutable `anim_id` and `loop`,
  plus `is_local`, `is_puppet`, and `is_host`. Return `SC_HOOK_MODIFIED` to remap animations or
  `SC_HOOK_BLOCK` to cancel playback cleanly.
* **20 Hz Puppet Extended State (`puppet_set_local_ext`, `puppet_get_peer_ext`):**
  * `puppet_set_local_ext(self, custom_flags, f0, f1, f2)` piggybacks 32 custom state flags (e.g.
    diving, gliding, sleeping, grabbing) and 3 float parameters (e.g. dive depth, wing pitch, grab
    offset) onto SporeCoop's 20 Hz pose updates (`SYNC_PUPPET_EXT`).
  * `puppet_get_peer_ext(self, peer_id, out_ext)` reads the latest `ScPuppetExtState` (`custom_flags`,
    `seq`, `ext_f[3]`, `valid`) for any connected peer.
* **`SC_HOOK_PUPPET_POSE (64)` (`ScEvPuppetPose`):** fires in `puppets.cpp` immediately before
  driving a remote partner's puppet, pre-populated with that peer's latest `custom_flags` and
  `ext_f[3]`. Mutate `pos`, `quat`, `scale`, or `anim_id`, set the corresponding `override_pos` /
  `override_quat` / `override_anim` / `skip_ground_clamp` flags, and return `SC_HOOK_MODIFIED` so
  underwater diving and aerial flight stay aligned instead of snapping back to terrain height.

### (c) Replicated Custom World Objects (Build Mode Props, Space Fauna and Food)

Mods that spawn non-vanilla props, Build-mode structures, dropped food items, or custom Space
planet fauna use the bounded replicated object registry (`SC_WOBJ_MAX_PER_MOD = 4096`,
`SC_WOBJ_MAX_CUSTOM_BYTES = 512`):

* `world_obj_upsert(self, state, custom_data, custom_len)` and `world_obj_remove(self, obj_id)`
  publish spawns, transform/flag updates, and removals across peers via `SYNC_OBJECT_OP` (with
  automatic late-join snapshots terminating in `SC_WOBJ_SNAPSHOT_END`).
* `world_obj_get(self, obj_id, out_state, out_custom, custom_cap, out_custom_len)` and
  `world_obj_list(self, planet_id, out_ids, cap, out_count)` query current planet or session state
  (`planet_id == 0` lists all planets).
* `world_obj_subscribe(self, cb, user, destroy)` / `world_obj_unsubscribe(self, sub_handle)`
  (wrapped by RAII `sc::ScopedWorldObjSub`) deliver `SC_WOBJ_SPAWN (1)`, `SC_WOBJ_UPDATE (2)`,
  `SC_WOBJ_REMOVE (3)`, and `SC_WOBJ_SNAPSHOT_END (4)` callbacks on the main thread.

### (d) Creation Sidecars (Traits + DDS Paint Sheets Linked to Creation Sync)

Overhauls like SporeEat (`Traits (+)`) and Spainter (`dibujos/sheet.dds`) attach custom gameplay
traits and high-resolution painted texture sheets to individual creations without breaking Spore's
vanilla `.bem` DBPF record format:

* `creation_sidecar_set(self, creation_key, blob_hash64, meta_bytes, meta_len)` binds up to
  `SC_SIDECAR_MAX_META_BYTES (8192)` bytes of opaque trait/mod metadata and an optional
  content-addressed `blob_hash64` (published via `blob_publish`) to a `ScResourceKey`.
* Whenever `creations.cpp` sends or receives that creation, SporeCoop automatically replicates the
  associated sidecar record via `SYNC_CREATION_SIDECAR`, notifying peers registered with
  `creation_sidecar_subscribe` (`sc::ScopedSidecarSub`). Receiving peers inspect
  `ScCreationSidecarInfo::blob_hash64`, check `blob_has()`, and fetch any missing DDS paint sheet
  on demand with `blob_request()`.
* `creation_sidecar_get(self, creation_key, out_info, out_meta, meta_cap, out_meta_len)` queries
  previously synced sidecars on demand (for example when spawning or baking a remote puppet).

### (e) `mLibs/*.package` Scanning and Paginated 4,096-Mod Manifests

Mega-overhaul packs frequently ship dozens or hundreds of modular `.package` files inside
SporeModAPI's `mLibs/` directory in addition to `Data/`, `DataEP1/`, and `mods/coop_mods/`:

* SporeCoop's DBPF scanner discovers `mLibs/*.package` archives alongside managed mods so their
  gameplay and asset hashes participate accurately in `dbpf_gameplay_hash()` and peer diff checks.
* `MSG_MOD_MANIFEST (83)` supports backward-compatible trailing pagination (`page_index`,
  `page_count <= 16`, `total_entries <= 4096`, `manifest_seq`), expanding peer manifest capacity
  from 256 to **4,096 entries** while decoding legacy v1.0 single-page manifests unchanged.

### (f) D3D9 Depth-Buffer Coexistence (`d3d_inside_overlay()` and `SC_HOOK_D3D_RESET`)

Graphics and post-processing mods such as **EatDepth** wrap `IDirect3DDevice9::SetDepthStencilSurface`
and hold device-dependent D3D9 resources (render targets, depth textures, shaders):

* **`d3d_inside_overlay()`:** O(1) lock-free atomic check returning `1` while SporeCoop's Cosmic
  Glass overlay is actively bracketing its own `SetDepthStencilSurface` calls inside `Present()`.
  Depth-capture detours simply early-pass when `api->d3d_inside_overlay() != 0` so the F9 UI
  overlay never corrupts captured scene depth buffers.
* **`SC_HOOK_D3D_RESET (65)` (`ScEvD3dReset`):** fires before (`phase = 0`) and after (`phase = 1`)
  `IDirect3DDevice9::Reset` with the `device` pointer and backbuffer `width` x `height`, allowing
  shader mods to release and recreate `D3DPOOL_DEFAULT` resources without installing competing
  raw `Reset` vtable hooks.

### C++17 v1.1 Quick Example (Spainter Paint Sheet + Diving Puppet + EatDepth Guard)

```cpp
#include "sporecoop_mod.hpp"

void setup_total_conversion_bridge(sc::Bridge& coop, const ScResourceKey& my_creature,
                                   const std::vector<uint8_t>& sheet_dds,
                                   const std::vector<uint8_t>& traits_blob,
                                   sc::ScopedSidecarSub& out_sidecar_sub,
                                   sc::ScopedHook& out_pose_hook)
{
    // 1. Publish 2 MiB DDS paint sheet once and attach it + Traits (+) as a creation sidecar.
    uint64_t sheet_hash = 0ull;
    if (coop.blob_publish(sheet_dds, sheet_hash) == SC_OK) {
        coop.creation_sidecar_set(my_creature, sheet_hash,
                                  traits_blob.data(), static_cast<uint32_t>(traits_blob.size()));
    }

    // 2. Receive remote creation sidecars and stream any missing DDS paint sheets on demand.
    out_sidecar_sub = coop.creation_sidecar_subscribe(
        [&coop](const ScCreationSidecarInfo* info, const uint8_t* meta, uint32_t meta_len) {
            if (!info)
                return;
            (void)meta;
            (void)meta_len;
            if (info->blob_hash64 != 0ull && !coop.blob_has(info->blob_hash64)) {
                coop.blob_request(info->owner_peer, info->blob_hash64,
                    [](uint64_t hash, int32_t status, uint32_t rx, uint32_t total, const uint8_t* data) {
                        if (status == SC_BLOB_OK && data && rx == total) {
                            // Bind received DDS texture sheet to the remote puppet material.
                            (void)hash;
                        }
                    });
            }
        });

    // 3. Drive remote diving/flying puppets smoothly without terrain snap-back.
    constexpr uint32_t kFlagDiving = 1u << 0;
    coop.puppet_set_local_ext(kFlagDiving, /*depth=*/-4.5f, 0.0f, 0.0f);
    out_pose_hook = coop.on<ScEvPuppetPose>([](ScEvPuppetPose& ev) -> ScHookResult {
        if ((ev.custom_flags & kFlagDiving) != 0u) {
            ev.pos[2] += ev.ext_f[0];
            ev.override_pos = 1u;
            ev.skip_ground_clamp = 1u;
            return SC_HOOK_MODIFIED;
        }
        return SC_HOOK_CONTINUE;
    });
}
```
