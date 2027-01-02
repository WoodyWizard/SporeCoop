---
name: sporecoop-modding
description: Adapt any Spore mod (native C/C++ SDK DLL, 32-bit MSVC ModAPI or Ribosome bridge, managed .package pack, or zero-edit CompatHub shim) to work cleanly in SporeCoop multiplayer using SDK v1.1.
---

# Make Any Spore Mod Work in SporeCoop

Follow this workflow in order whenever adapting an existing Spore mod, creating a new native
SporeCoop SDK v1.1 mod, or adding a zero-edit compatibility profile to `SporeCoop CompatHub`.

Target binary: GOG 2024 / Steam EP1 (`dc04aee5`, `SporeApp.exe` 24,895,536 bytes) and its 4GB
Large Address Aware (LAA) patched variant. Never target GOG 2016 (`922af7c7`).

## Step 0: Read Authoritative Headers and Docs

Before writing code or manifests, read the live source of truth:
1. [`sdk/include/sporecoop_mod_sdk.h`](../../../sdk/include/sporecoop_mod_sdk.h): strict C99/C11
   ABI (`SC_MOD_ABI_VERSION = 1`, `SC_MOD_ABI_MINOR = 1`), 12 API domains, **65** `ScHookId` hooks
   (`1..65`), **9** `ScLimitKind` cooperative limits (`0..8`), and **20** SDK v1.1 methods.
2. [`sdk/include/sporecoop_mod.hpp`](../../../sdk/include/sporecoop_mod.hpp): optional header-only
   C++17 RAII wrapper (`sc::Bridge`, `sc::ModBase`, `sc::OptionBuilder`, `sc::ScopedHook`,
   `sc::ScopedChannel`, `sc::ScopedWorldObjSub`, `sc::ScopedSidecarSub`).
3. [`sdk/AGENTS.md`](../../../sdk/AGENTS.md): full tier tree, pattern-to-primitive lookup table,
   exact reference tables, and verification commands.
4. Reference templates in [`sdk/examples/hello_coop_mod/`](../../../sdk/examples/hello_coop_mod/)
   (native SDK DLL) and
   [`sdk/examples/modapi_bridge_example/`](../../../sdk/examples/modapi_bridge_example/) (drop-in
   32-bit MSVC ModAPI bridge).

## Step 1: Classify the Mod (Lowest-Complexity Tier First)

Inspect the mod's shipped files (`.package`, `.dll`, `.sporemod`, `mLibs/`, config) and assign the
lowest tier that preserves multiplayer correctness:

* **Tier 1 - Client-Only (`SC_MOD_TIER_CLIENT_ONLY` / `"client_only"`):** local textures, LOD,
  shaders, UTFWin `.spui` themes, audio, camera bounds, Discord RPC, Steam Input, or single-client
  UI/crash fixes. Never blocks lobby matchmaking; add D3D9/autosave/LAA guards only if needed.
* **Tier 2A - Parts / Assets (`SC_MOD_TIER_ASSET_COMPAT` / `"asset_compat"`, `kind: "package"`):**
  pure DBPF `.package` rigblocks, paints, or cosmetic editor assets. Zero C++ required: wrap with
  `mod.json` in `SporebinEP1/mods/coop_mods/<id>/`. Renders 1:1 when all peers share the pack and
  uses `partprops` lookalike fallback when asymmetric. Add `part_register_fallback_hint` only for
  invisible connectors, floating effects, or custom shaders.
* **Tier 2B - `.package` Tuning (`SC_MOD_TIER_GAMEPLAY_SYNC` / `"gameplay_sync"`, `kind: "package"`):**
  pure DBPF `.prop` rule/tuning edits (DNA, damage, nests, packs, tribe pop, civ cities, spices,
  space tools, GA props). Zero C++ required: `mod.json` hashes records into `CAP_MODS`. Pair with
  `limit_guard_request` (or a CompatHub profile) if tuning exceeds vanilla caps.
* **Tier 3A - Official Native / ModAPI DLL (`SC_MOD_KIND_SDK_DLL`, `SC_MOD_KIND_MODAPI_BRIDGE`, or `SC_MOD_KIND_HYBRID`):**
  source-controlled C/C++ mod (new co-op-first native SDK DLL or existing 32-bit MSVC Spore ModAPI
  / Ribosome DLL adding direct SporeCoop integration).
* **Tier 3B - CompatHub Zero-Edit Shim (`mods/compathub/`):** closed-source, unmaintained, or
  unmodified third-party mod that should work out of the box without editing its files.

Note: third-party `id` format is `^[a-z0-9][a-z0-9._-]{1,35}$`; `sporecoop` and `sporecoop.*` are
reserved for bundled SporeCoop components.

## Step 2: Run the Static Conflict Audit

Scan the mod's source (or symbols/disassembly) for every conflict class before editing:

1. **MinHook vs. Microsoft Detours collisions:** `sporekit.dll` allows one MinHook per target VA
   (a duplicate fails with `MH_ERROR_ALREADY_CREATED`), and `coop.dll` already owns 500+ gameplay
   hooks. Replace raw detours on contested engine targets with SDK hooks:
   * `TakeDamage` -> `SC_HOOK_CELL_DAMAGE`, `SC_HOOK_CREATURE_DAMAGE`, `SC_HOOK_DAMAGE_GENERIC`
   * `App::cCreatureModeStrategy::ExecuteAction` -> `SC_HOOK_CREATURE_ACTION`
   * `Anim::AnimatedCreature::PlayAnimation` -> `SC_HOOK_PLAY_ANIMATION`
   * `IDirect3DDevice9::Present` -> `SC_HOOK_OVERLAY` + `ui_overlay_text` / `ui_overlay_tris` / `ui_world_to_screen`
   * `IDirect3DDevice9::Reset` -> `SC_HOOK_D3D_RESET` (`phase = 0` before, `1` after)
   * `IDirect3DDevice9::SetDepthStencilSurface` -> early passthrough when `api->d3d_inside_overlay() != 0`
   * `SaveGame` / `COMSerializer::Write` / `IBakeManager::Get` -> `SC_HOOK_SAVE_BEFORE`,
     `SC_HOOK_SAVE_AFTER`, `SC_HOOK_SAVE_STRIP_OBJ`, `SC_HOOK_SAVE_STRIP_KEY`,
     `SC_HOOK_CREATION_BAKE`, `SC_HOOK_CREATION_SERIALIZE`
   * `SHGetFolderPathW` -> never hook (conflicts with `-sporekit-profile`); use SDK storage APIs.
2. **Local saves and disk I/O:** never write sidecar files inside `<AppData>\Spore\Games\GameN\`.
   Migrate small per-world/per-player state (<= 32 KiB/mod) to `store_put_world` /
   `store_put_player`, large binary per-world files (<= 4 MiB/file, 32 MiB/mod/world) to
   `world_file_put` / `world_file_get`, local prefs to `config_set_*` or `ui_register_option`, and
   external autosavers to `autosave_inhibit` + `SC_HOOK_SAVE_BEFORE`/`AFTER`.
3. **Hardcoded vanilla limits:** request every raised bound via `api->limit_guard_request` across
   the 9 `ScLimitKind` values (`SC_LIMIT_CITIES`, `SC_LIMIT_COLONIES`, `SC_LIMIT_NESTS`,
   `SC_LIMIT_PACK_SIZE`, `SC_LIMIT_TRIBE_POP`, `SC_LIMIT_GA_PROPS`, `SC_LIMIT_GA_TEXT_BYTES`,
   `SC_LIMIT_PLANET_RADIUS_SCALE`, `SC_LIMIT_CUSTOM_SPICES`).
4. **Guest local mutations:** gate authoritative simulation on `is_solo() || is_host()`, forward
   guest intents via `net_send_to_host`, validate on Host, replicate via `net_broadcast` /
   `sync_kv_set` / `entity_set_ext_state` / `world_obj_upsert`, gate cheats via
   `SC_HOOK_CHEAT_COMMAND`, and strip ephemeral entities via `SC_HOOK_SAVE_STRIP_OBJ` /
   `SC_HOOK_SAVE_STRIP_KEY`.

## Step 3: Choose Official Native Integration vs. CompatHub Profile #104+

### Path A: Official Native SDK DLL or Drop-In ModAPI Bridge (Recommended when you own the source)

* **Native SDK DLL (`mods/coop_mods/<id>/`):** add `mod.json`, subclass `sc::ModBase` +
  `SC_DEFINE_MOD_ENTRY` (or export C99 `sporecoop_mod_main` + `sporecoop_mod_can_unload`), register
  F9 options, channels, hooks, and v1.1 subscriptions.
* **External 32-bit MSVC ModAPI / Ribosome Bridge:** include `sporecoop_mod_sdk.h` (and optionally
  `sporecoop_mod.hpp`), never link a `.lib`, call `sporecoop_try_connect(SC_MOD_ABI_VERSION)` (and
  retry once on the first `Update()` frame for SteamStub boot order), then call `register_mod(info,
  &desc)`. Returns `NULL` cleanly in single-player when `coop.dll` is absent.
* **Automatic Priority over Bundled `SporeCoop CompatHub`:** official native mods always supersede
  CompatHub automatically:
  1. Zero-config auto-yield whenever the native mod's `id` or `name` matches a catalog profile.
  2. Explicit claim overrides in `mod.json` `claims[]` or `ScModDescriptor::claims`:
     `compathub.yield.<slug>`, `compathub.native.<slug>`, `compathub.yield.all`, or subsystem
     claims (e.g. `sporeeat.runtime`, `space.colonies`, `ga.checkpoints`, `d3d9.depth`), queried
     with zero ABI break via `api->find_mod("@claim:<claim_name>", &query_info)`.
  3. Hook priority law: native mods run at default priority `0` (or `-100` pre) ahead of
     CompatHub's `+500` fallback handlers, which refuse to clobber native mutations.
  4. Dynamic hot-yield: late-loading ModAPI DLLs that call `register_mod()` after boot cause
     CompatHub to yield and release limits/hooks within `0.5s` (and resume cleanly on unload).

### Path B: Add Profile #104+ or Shim to `mods/compathub/` (Zero Edits to Third-Party Mod)

1. Check [`docs/18-compathub.md`](../../../docs/18-compathub.md#4-full-103-mod-compatibility-matrix)
   and `mods/compathub/compathub_entries_{a,b,c}.cpp` to confirm the mod is not already in the 103
   profiles.
2. Add tight, collision-free lowercase filename patterns (never generic words like `"mod"`,
   `"data"`, `"patch"`, `"fix"`, `"spore"`, and never vanilla stock packages) to
   `mods/compathub/compathub_entries_c.cpp`, update `kCatalogCountC` in
   `mods/compathub/compathub_catalog.h`, and pick only the minimal `stages_mask`, `limits`, and
   `ShimFlags`.
3. Reuse existing modules (`compathub_shim_editor.cpp`, `compathub_shim_stages.cpp`,
   `compathub_shim_sporeeat.cpp`, `compathub_shim_d3d_sys.cpp`). Register CompatHub interception
   hooks at priority `+500` with non-clobbering checks and zero idle overhead when unmatched.
4. Add matcher tests in `tests/compathub_tests.cpp` and document the new row in `docs/18-compathub.md`.

## Step 4: Enforce Hard Safety Invariants

Never skip any of these invariants:

* **Strict C99/C11 cross-compiler ABI:** `extern "C"` + `SC_CDECL`, fixed-width POD structs,
  `uint8_t` booleans (never C++ `bool`), zero STL/EASTL/classes/exceptions across DLL boundaries,
  and never `free()`/`delete` memory allocated by another DLL.
* **Append-only ABI guards:** initialize `out.struct_size = (uint32_t)sizeof(out)` on every output
  struct and guard v1.1 / newer fields with `SC_SDK_HAS(api, field)`.
* **Exact-once `destroy(user)` outside locks:** never hold your own mutex across unregister/remove
  calls if `destroy(user)` takes that mutex.
* **Single-player `NULL` fallback & main-thread purity:** external bridges must handle `NULL` from
  `sporecoop_try_connect(1)` silently. Never mutate game objects, UTFWin, or DBPF while
  `api->inside_frame() != 0` or from worker threads; use `run_outside_frame` / `run_on_main`.
  Never cache raw `void*` game pointers across frames: use `ScEntityHandle` (`entity_from_raw` /
  `entity_resolve`).
* **Radial sphere math on Spore planets:** Spore planets are spheres centered at `(0, 0, 0)`. Any
  vertical altitude, flight, or underwater diving offset MUST move radially along
  `normalize(pos)` (`pos += normalize(pos) * dr` with `std::isfinite` checks), **NEVER** along
  flat world `+Z`.
* **Host authority & guest anti-spoof:** validate peer IDs, ownership, finite floats, bounds, and
  payload headers (e.g. DDS magic `"DDS "`, `len >= 129`, `dwSize == 124`, `ddspf.dwSize == 32`,
  bounded dimensions, per-peer quotas) before applying or writing remote data. Respect network
  rate caps (`64 KiB/s` per-(peer, mod), `256 KiB/s` per-peer) and stream large assets via
  `blob_publish` / `blob_request` (<= 8 MiB).
* **Zero-overhead idle fast-paths:** keep hot hooks (`SC_HOOK_TICK`, `SC_HOOK_PUPPET_POSE`,
  `SC_HOOK_PLAY_ANIMATION`, `SC_HOOK_CREATURE_ACTION`) unregistered when inactive.
* **32-bit VA space & 4GB LAA awareness:** check `get_memory_status(&mem)` for heavy texture/part
  mods; avoid holding duplicate multi-MiB copies in RAM.

## Step 5: Verify Before Finishing

1. **Manifest & doc hygiene:**
   ```bash
   python3 tools/mod_validate.py path/to/mod.json
   python3 tools/mod_validate.py path/to/mods/coop_mods --show-order
   ```
   When editing inside the SporeCoop repo, also run `python3 tools/docs_lint.py` (0 problems, zero
   `U+2014` em dashes) and `TMPDIR="$PWD/build/tmp" make unit-lint`.
2. **32-bit x86 Windows DLL build:** compile with 32-bit MinGW-Clang (`i686-w64-mingw32-clang++`)
   or 32-bit MSVC (`cl /LD /MT`). Verify PE32 output and zero static imports on `coop.dll` /
   `sporekit.dll` for bridges.
3. **Six runtime checks:**
   * **Solo:** bridge works cleanly with `coop.dll` absent; native DLL works solo with `coop.dll`.
   * **Host:** authoritative hooks, limits, F9 options, and out-of-slot persistence work; clean `.spo`.
   * **Guest:** receives synced state; local-only guest mutations are blocked or host-routed.
   * **Reconnect / Late-Join:** state restores cleanly without duplicate entities or leaked callbacks.
   * **Hot-Yield (when superseding CompatHub):** `compathub status` and `coop.mods diag` show
     profile moved to `yielded` when native mod loads and cleanly restored on unload.
   * **Clean Unload:** `on_unload()` / `Dispose()` frees HUD lines, hooks, channels, and limits;
     `sporekit.log` shows zero `MH_ERROR`, zero VEH faults, and zero `swap guard` / `lifecycle: residual`.

## Related References

* Playbook & full lookup tables: [`sdk/AGENTS.md`](../../../sdk/AGENTS.md)
* Copy-paste AI prompts & Top 10 pitfalls: [`sdk/AI_PROMPT.md`](../../../sdk/AI_PROMPT.md)
* Full SDK v1.1 developer manual & 50-mod matrix: [`docs/17-modding-sdk.md`](../../../docs/17-modding-sdk.md)
* Bundled CompatHub 103-mod matrix & native auto-yield: [`docs/18-compathub.md`](../../../docs/18-compathub.md)
