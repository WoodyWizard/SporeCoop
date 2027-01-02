# SporeCoop Modding SDK v1.1 - Copy-Paste AI Prompts

Ready-to-use prompts for mod authors (including non-coders working with AI assistants such as
**Antigravity / Gemini**, **Claude Code**, **Codex**, **Cursor**, or **OpenCode**) to make any
Spore mod work cleanly and safely in SporeCoop multiplayer.

**How to use:**
1. Make sure your AI agent has access to `sdk/include/sporecoop_mod_sdk.h`,
   `sdk/include/sporecoop_mod.hpp`, and `sdk/AGENTS.md` (plus
   `.agents/skills/sporecoop-modding/SKILL.md` when working inside the SporeCoop repository).
2. Copy the prompt below that matches your goal, replace the `<PLACEHOLDERS>`, and paste it into
   your AI coding agent.
3. Review the [Top 10 AI Agent Pitfalls](#top-10-ai-agent-pitfalls-in-32-bit-spore-modding) at the
   bottom before accepting the agent's final diff.

---

## Prompt 1: Add Official SporeCoop Support to an Existing ModAPI / C++ DLL Mod

Use this prompt when you have the source code of an existing 32-bit MSVC Spore ModAPI or Ribosome
C++ DLL mod and want official, single-player-safe SporeCoop co-op support that automatically takes
priority over bundled `SporeCoop CompatHub`.

```text
Add official SporeCoop Modding SDK v1.1 multiplayer support to this Spore mod.

Target mod details:
- Mod name: <MOD_NAME>
- Canonical mod ID (author.slug, lowercase, 2..36 chars, never "sporecoop.*"): <AUTHOR.MOD_SLUG>
- CompatHub slug to yield (if listed in docs/18-compathub.md, else "none"): <COMPATHUB_SLUG_OR_NONE>
- Subsystem claims (optional, e.g. "space.colonies", "ga.checkpoints", "sporeeat.runtime", "d3d9.depth"): <CLAIMS_OR_NONE>
- What the mod changes in gameplay/UI/saves/rendering: <SHORT_DESCRIPTION>

Required references (read these completely before editing any code):
1. sdk/include/sporecoop_mod_sdk.h (C99/C11 ABI v1.1: 65 ScHookId hooks, 9 ScLimitKind limits, 20 v1.1 methods)
2. sdk/include/sporecoop_mod.hpp (optional header-only C++17 RAII wrapper)
3. sdk/AGENTS.md (classification tree, conflict audit, lookup table, auto-yield rules, invariants)
4. sdk/examples/modapi_bridge_example/modapi_coop_bridge_example.cpp (drop-in bridge template)

Mandatory architecture and safety rules:
1. ZERO single-player dependency: never link against coop.dll or sporekit.dll. Connect dynamically
   via sporecoop_try_connect(SC_MOD_ABI_VERSION) (or sc::Bridge::try_connect(1)). If it returns
   NULL, run 100% normal single-player behavior with zero errors. Retry connection once on the
   first App::IUpdatable::Update() frame in case coop.dll loads after ModAPI Initialize() (SteamStub).
2. Official Native Priority (auto-yield bundled CompatHub): register via register_mod(info, &desc)
   with kind = SC_MOD_KIND_MODAPI_BRIDGE and appropriate tier (CLIENT_ONLY / ASSET_COMPAT /
   GAMEPLAY_SYNC). Populate ScModDescriptor::claims with "compathub.yield.<slug>" (if applicable)
   and any matching subsystem claims so bundled SporeCoop CompatHub yields automatically while our
   hooks run at default priority 0 (ahead of CompatHub's +500 fallback handlers).
3. Static conflict audit first: inspect this mod's hooks and detours. Never raw-detour functions
   owned by SporeCoop (TakeDamage, ExecuteAction, PlayAnimation, Present, Reset, SaveGame,
   COMSerializer::Write, IBakeManager::Get, SHGetFolderPathW) when connected; bridge them through
   SC_HOOK_* and guard any SetDepthStencilSurface detour with api->d3d_inside_overlay().
4. Host authority and anti-spoof: gate authoritative world mutations on (is_solo() || is_host()).
   On guests, send intent packets via net_send_to_host; validate peer ID, ownership, bounds, and
   finite floats on the host before applying and broadcasting via net_broadcast / sync_kv_set /
   world_obj_upsert / entity_set_ext_state. Use blob_publish / blob_request (<= 8 MiB) for large
   binary assets (validating DDS headers and quotas) and world_file_put/get (<= 4 MiB/file) or
   store_put_world (<= 32 KiB) instead of writing files into <AppData>\Spore\Games\GameN\.
5. Hard 32-bit C ABI invariants: extern "C" + SC_CDECL on all callbacks, POD structs only, uint8_t
   booleans, NO STL/EASTL/exceptions across the DLL boundary, initialize out.struct_size = sizeof(out),
   guard all v1.1 calls with SC_SDK_HAS(api, field), never mutate game/UTFWin/DBPF objects inside
   Present() (use run_outside_frame / run_on_main), use ScEntityHandle instead of cached raw void*,
   use radial planet normal normalize(pos) instead of world +Z for any altitude/dive math, keep hot
   hooks unregistered when idle, and tear down all RAII handles in Dispose() BEFORE unregister_mod()
   without holding locks across destroy(user).
6. Never use the em dash character (U+2014) in any file or commit.

Deliverables:
- First output a short Conflict Audit & Integration Plan naming the exact SDK hooks, limits,
  channels, and v1.1 methods you will use.
- Implement the bridge cleanly with minimal, surgical edits to the mod.
- Verify a 32-bit x86 Windows build (zero static import on coop.dll) and list the exact runtime
  checks for Solo (no coop.dll), Host, Guest, Reconnect, Hot-Yield, and clean Dispose/Unload.
```

---

## Prompt 2: Create a New Native SporeCoop SDK v1.1 Mod from Scratch

Use this prompt to build a brand-new co-op-first Spore mod (`mod.json` + 32-bit C/C++ DLL) that
installs into `SporebinEP1/mods/coop_mods/<id>/` and integrates natively with F9 Cosmic Glass UI,
hooks, networking, and persistence.

```text
Create a brand-new native SporeCoop Modding SDK v1.1 mod from scratch.

Mod specification:
- Mod ID (author.slug, lowercase, 2..36 chars, never "sporecoop.*"): <AUTHOR.MOD_SLUG>
- Display name: <MOD_NAME>
- Tier ("client_only", "asset_compat", or "gameplay_sync"): <TIER>
- Target Spore stages (Cell / Creature / Tribe / Civ / Space / GA / Editor): <STAGES>
- Desired gameplay features & F9 Mods menu options: <FEATURES_AND_OPTIONS>
- Sync/persistence requirements (RPCs, host options, world store, blobs, world objects, poses): <SYNC_NEEDS>

Required references (read these before writing code):
1. sdk/include/sporecoop_mod_sdk.h (C99/C11 ABI v1.1: 12 domains, 65 hooks, 9 limits, 20 v1.1 methods)
2. sdk/include/sporecoop_mod.hpp (C++17 RAII wrapper: sc::ModBase, sc::OptionBuilder, SC_DEFINE_MOD_ENTRY)
3. sdk/AGENTS.md (hard invariants, manifest rules, verification checklist)
4. sdk/examples/hello_coop_mod/hello_coop_mod.cpp and sdk/examples/hello_coop_mod/mod.json
5. docs/17-modding-sdk.md (manifest schema and 12-domain API guide)

Requirements:
1. Create a clean directory layout for SporebinEP1/mods/coop_mods/<AUTHOR.MOD_SLUG>/:
   - mod.json (valid semver, kind: "sdk_dll", accurate tier, entry DLL filename, min_coop_version,
     explicit claims[] if replacing any subsystem, and declarative F9 options[]).
   - C++17 source using sc::ModBase + SC_DEFINE_MOD_ENTRY (or pure C99 exporting sporecoop_mod_main
     and sporecoop_mod_can_unload if requested).
   - README.md with build and install steps.
2. Register all F9 options via sc::OptionBuilder (marking campaign-rule options host_synced(true)),
   use namespaced channels via track_channel(...) and typed hooks via track_hook<ScEv...>(...),
   request any raised vanilla caps via limit_guard_request(...), and guard all v1.1 methods with
   SC_SDK_HAS(api, field).
3. Enforce Host authority (is_solo() || is_host()), validate every incoming guest packet (peer ID,
   size, ranges, finite floats), keep Present() pure (run_outside_frame), use ScEntityHandle instead
   of cached raw pointers, use radial normalize(pos) on spherical planets (never flat +Z), keep hot
   hooks unregistered when disabled, reset session state on SC_HOOK_SESSION_END and world caches on
   SC_HOOK_WORLD_CHANGE, and clean up HUD lines / hooks / limits / autosave_inhibit in on_unload().
4. Never write files inside <AppData>\Spore\Games\GameN\; use store_put_world / store_put_player
   (<= 32 KiB) or world_file_put / world_file_get (<= 4 MiB/file).
5. Never use the em dash character (U+2014) anywhere.

Verification:
- Validate mod.json with: python3 tools/mod_validate.py <path/to/mod.json>
- Build a 32-bit x86 Windows DLL with i686-w64-mingw32-clang++ (or 32-bit MSVC cl) with -Wall -Werror.
- Confirm PE32 output exporting sporecoop_mod_main and provide a Solo / Host / Guest / Reconnect /
  Disable-Unload verification checklist using coop.mods list, diag, diff, and selftest.
```

---

## Prompt 3: Add Third-Party Mod Compatibility to `SporeCoop CompatHub` (Zero-Edit)

Use this prompt inside the SporeCoop repository when you want a popular or closed-source third-party
Spore mod (`.package` or ModAPI `.dll`) to work out of the box through bundled `SporeCoop CompatHub`
without modifying a single byte of the third-party mod.

```text
Add zero-edit multiplayer compatibility for a third-party Spore mod to bundled SporeCoop CompatHub
(mods/compathub/, currently 103 verified profiles).

Target third-party mod details:
- Mod name and author: <MOD_NAME> by <AUTHOR>
- Shipped filenames (.package and/or .dll files, including mLibs/ if any): <FILENAMES>
- What it changes (visuals, parts, .prop tuning, vanilla caps, D3D9/autosave, stage rules, saves): <BEHAVIOR>

Required references (read these before editing):
1. .agents/skills/sporecoop-modding/SKILL.md
2. docs/18-compathub.md (catalog architecture, 5 interception layers, 103-mod matrix, auto-yield)
3. sdk/AGENTS.md (Recipe 2 and official native mod priority rules)
4. mods/compathub/compathub_catalog.h, mods/compathub/compathub_entries_c.cpp, mods/compathub/compathub_shims.h
5. tests/compathub_tests.cpp

Requirements:
1. Verify zero duplication across all existing 103 profiles in compathub_entries_{a,b,c}.cpp.
2. Add profile #104+ to mods/compathub/compathub_entries_c.cpp and update kCatalogCountC in
   mods/compathub/compathub_catalog.h:
   - Choose 2..6 tight, lowercase, collision-free filename patterns. NEVER match generic tokens
     ("mod", "data", "patch", "fix", "spore") or vanilla stock packages (Spore_Game.package, etc.).
   - Choose exact tier (SC_MOD_TIER_CLIENT_ONLY / ASSET_COMPAT / GAMEPLAY_SYNC), minimal stages_mask,
     minimal ScLimitKind LimitSpec elevations (from the 9 valid kinds), and minimal ShimFlags.
3. Reuse the existing 18 ShimFlags and 4 modular shim translation units (compathub_shim_editor.cpp,
   compathub_shim_stages.cpp, compathub_shim_sporeeat.cpp, compathub_shim_d3d_sys.cpp) whenever
   possible. If a new shim behavior is genuinely needed:
   - Register all CompatHub interception hooks at fallback priority +500 (kCompatHubFallbackPriority)
     so official native SDK mods at priority 0 always run first and are never clobbered.
   - Preserve Official Native Mod Priority (auto-yield by id/name, @claim: overrides, hot-yield).
   - Preserve zero-overhead standby mode (register zero hot hooks when no matching mod is detected).
   - Use strictly public sdk/include/sporecoop_mod_sdk.h APIs (ZERO mods/coop/* includes) with
     SC_SDK_HAS guards, radial planet math (normalize(pos)), and clean shutdown/session-reset cleanup.
4. Add unit tests in tests/compathub_tests.cpp verifying positive match, zero false positives on
   stock Spore archives, expected tier/limits/shims, and auto-yield to a native SDK mod.
5. Update docs/18-compathub.md (catalog count and matrix table row). Never use U+2014 em dashes.

Verification commands (always use workspace TMPDIR="$PWD/build/tmp", never host /tmp):
- Build and run ASan+UBSan+LSan tests/compathub_tests.cpp.
- Cross-compile modified mods/compathub/*.cpp with 32-bit MinGW-Clang (-Wall -Wextra -Werror).
- Run python3 tools/docs_lint.py (0 problems) and TMPDIR="$PWD/build/tmp" make unit-lint (all PASS).
```

---

## Top 10 AI Agent Pitfalls in 32-bit Spore Modding

Check every AI-generated SporeCoop mod or shim against these 10 failure modes before shipping:

1. **Cross-Compiler ABI Split (32-bit MSVC vs. 32-bit MinGW-Clang):**
   SporeCoop builds with MinGW-Clang static CRT (Itanium ABI); ModAPI builds with MSVC CRT
   (Microsoft ABI). Never pass `std::string`, `std::vector`, EASTL containers, C++ `bool`, or
   exceptions across the DLL boundary, and never `free()`/`delete` another DLL's heap memory. Use
   `extern "C"`, `SC_CDECL`, fixed-width POD structs, `uint8_t` booleans, caller buffers, and
   `ScDestroyFn`.
2. **Missing `SC_SDK_HAS(api, field)` and Uninitialized `struct_size`:**
   Calling v1.1 methods without `SC_SDK_HAS(api, field)` crashes on older `coop.dll` builds, and
   passing an output struct (`ScSessionInfo`, `ScPeerInfo`, `ScModQueryInfo`, `ScMemoryStatus`,
   `ScPuppetExtState`, `ScWorldObjectState`, `ScCreationSidecarInfo`) without setting
   `out.struct_size = (uint32_t)sizeof(out)` causes `SC_ERR_INVALID_ARG` or truncation.
3. **Flat World `+Z` Instead of Spherical Planet Normal:**
   Spore planets are 3D spheres centered at `(0, 0, 0)`, not flat planes. Adding altitude or dive
   depth to `ev->pos[2]` pushes creatures sideways near the equator or underground on the southern
   hemisphere. Always offset radially along `normalize(ev->pos)` (`pos += normalize(pos) * dr`)
   after checking `std::isfinite` and `len > 1e-3f`.
4. **Guest Local Mutation Without Host Authority or Payload Validation:**
   Mutating gameplay state directly on a guest desyncs the world immediately; blindly trusting
   guest packets lets malformed floats (`NaN`/`Inf`), out-of-range IDs, or forged peer IDs crash
   the host. Always gate authoritative simulation on `is_solo() || is_host()`, mark host-only
   broadcast channels `SC_NET_CH_HOST_ONLY_SEND`, and validate every wire payload on the Host.
5. **D3D9 Depth / Overlay Collisions and Mutating Engine State Inside `Present()`:**
   Hooking `IDirect3DDevice9::SetDepthStencilSurface` without checking `api->d3d_inside_overlay() != 0`
   corrupts scene depth buffers when SporeCoop renders its Cosmic Glass overlay, and installing a
   raw `Reset` detour fights `SC_HOOK_D3D_RESET`. Never touch Spore game objects, UTFWin widgets,
   or DBPF archives when `api->inside_frame() != 0` or on worker threads: marshal via
   `run_outside_frame` / `run_on_main`.
6. **Deadlocking `destroy(user)` Under a Lock or Leaking State on Unload:**
   SporeCoop invokes every callback's `destroy(user)` exactly once outside its internal locks (even
   on forced unload). Never hold your own mutex across `hook_remove`, `net_unregister_channel`, or
   `unregister_mod` if `destroy(user)` acquires that same mutex. Always clear HUD lines,
   `autosave_inhibit`, hooks, and session/world caches in `on_unload()`, `SC_HOOK_SESSION_END`, and
   `SC_HOOK_WORLD_CHANGE`.
7. **Ignoring 32-Bit Virtual Address Space & 4GB LAA Limits:**
   `SporeApp.exe` is a 32-bit x86 process (~2 GB VA without LAA, ~4 GB with the 4GB patch). Never
   hold duplicate multi-MiB DDS textures or creation buffers in RAM when `blob_read` /
   `world_file_get` can load on demand, and check `api->get_memory_status(&mem)` for heavy packs.
8. **Skipping DDS Header Validation, File Allowlists, and Per-Peer Quotas:**
   Before caching or writing any peer-supplied DDS blob to disk, verify `"DDS "` magic,
   `129 <= len <= SC_BLOB_MAX_BYTES`, `DDS_HEADER.dwSize == 124`, `ddspf.dwSize == 32`,
   `1 <= width, height <= 8192`, strict traversal-safe filenames (no `..`, slashes, or Windows
   reserved stems like `CON`/`NUL`), per-peer/session byte quotas, and local-authored protection.
   Never write sidecar files into `<AppData>\Spore\Games\GameN\`.
9. **Overly Broad CompatHub Catalog Patterns or Caching Raw `void*` Pointers:**
   In `mods/compathub/`, matching generic words (`"mod"`, `"data"`, `"patch"`, `"fix"`, `"spore"`)
   or stock Spore packages breaks vanilla zero-overhead standby mode. In gameplay code, never cache
   bare `cGameData*` pointers across frames (Spore recycles pool addresses): convert with
   `entity_from_raw` and re-resolve with `entity_resolve` (`ScEntityHandle`).
10. **Using `U+2014` Em Dashes or Forgetting Offline Validation:**
    SporeCoop's repository linter (`tools/docs_lint.py`) fails on any `U+2014` em dash in tracked
    code, manifests, commits, or docs: always use `:`, `,`, `( )`, or plain `-`. Always run
    `python3 tools/mod_validate.py` on `mod.json` before testing in-game.
