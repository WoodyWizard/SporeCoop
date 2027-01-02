# SporeCoop Modding SDK v1.1

Public C99/C11 cross-compiler SDK and optional C++17 RAII wrapper for building SporeCoop-native
mods, adding zero-dependency multiplayer support to existing 32-bit MSVC Spore ModAPI / Ribosome
DLLs, packaging `.package` content mods, and extending `SporeCoop CompatHub`.

**ABI & Scope (`SC_MOD_ABI_VERSION = 1`, `SC_MOD_ABI_MINOR = 1`):**
* **100% binary compatible** between 32-bit MSVC (`Spore-Community/Spore-ModAPI`) and 32-bit
  MinGW-Clang (`i686-w64-mingw32`, SporeCoop / Ribosome), plus portable Linux host unit testing.
* **12 API domains**, **65 typed hooks** (`ScHookId`), **9 cooperative limit guards**
  (`ScLimitKind`), and **20 SDK v1.1 total-conversion methods** (8 MiB content-addressed blobs,
  4 MiB/file per-world binary storage, 20 Hz puppet ext state + pose overrides, replicated custom
  world objects, creation sidecars, and D3D9 overlay/reset coexistence).
* **Target binary:** GOG 2024 / Steam EP1 (`dc04aee5`, `SporeApp.exe` 24,895,536 bytes) and its
  4GB Large Address Aware (LAA) patched variant.

---

## Directory Map (`sdk/`)

You can work directly inside the SporeCoop repository or copy `sdk/` into your own Spore mod
repository as a self-contained drop-in kit:

| Path | Purpose |
|---|---|
| [`sdk/README.md`](README.md) | This landing page: directory map, 3 integration paths, and AI agent setup. |
| [`sdk/AGENTS.md`](AGENTS.md) | Authoritative AI coding agent playbook: tier decision tree, conflict audit, source-pattern lookup table, exact tables of all 65 hooks / 9 limits / 20 v1.1 methods, integration recipes, and hard invariants. |
| [`sdk/AI_PROMPT.md`](AI_PROMPT.md) | Copy-paste prompts for mod authors and non-coders using AI agents, plus the Top 10 AI Agent Pitfalls in 32-bit Spore Modding. |
| [`sdk/include/sporecoop_mod_sdk.h`](include/sporecoop_mod_sdk.h) | Master C99/C11 cross-compiler ABI header (single header required for C/C++ integration; includes inline `sporecoop_try_connect(1)`). |
| [`sdk/include/sporecoop_mod.hpp`](include/sporecoop_mod.hpp) | Optional header-only C++17 RAII wrapper (`sc::Bridge`, `sc::ModBase`, `sc::OptionBuilder`, `sc::ScopedHook`, `sc::ScopedChannel`, `sc::ScopedWorldObjSub`, `sc::ScopedSidecarSub`). |
| [`sdk/examples/hello_coop_mod/`](examples/hello_coop_mod/) | Complete native SporeCoop SDK DLL example (`hello_coop_mod.cpp`, `mod.json`, `README.md`) with F9 options, custom RPC, typed hooks, HUD line, and world persistence. |
| [`sdk/examples/modapi_bridge_example/`](examples/modapi_bridge_example/) | Drop-in 32-bit MSVC Spore ModAPI bridge template (`modapi_coop_bridge_example.cpp`, `README.md`) with zero `.lib` link dependency and clean single-player fallback. |
| [`sdk/include/sporekit.h`](include/sporekit.h) & `sporekit_game.hpp` | Low-level SporeKit runtime headers (for internal SporeCoop/SporeKit development; third-party mods should target `sporecoop_mod_sdk.h`). |

For full developer documentation, see [`docs/17-modding-sdk.md`](../docs/17-modding-sdk.md)
(including the 50-mod porting matrix and v1.1 SporeEat/Spainter blueprint) and
[`docs/18-compathub.md`](../docs/18-compathub.md) (bundled 103-mod CompatHub catalog and native
auto-yield architecture).

---

## Three Integration Paths

Pick the simplest path that fits your mod:

### 1. Official Native SDK DLL or External 32-bit MSVC ModAPI Bridge

* **Native SporeCoop SDK DLL (`SporebinEP1/mods/coop_mods/<id>/`):** ship `mod.json` + a 32-bit
  DLL exporting `sporecoop_mod_main` (and optional `sporecoop_mod_can_unload`), or use `sc::ModBase`
  + `SC_DEFINE_MOD_ENTRY`. Best for new co-op-first mods with F9 options, hooks, and custom RPCs.
* **External 32-bit MSVC ModAPI / Ribosome Bridge:** copy `sdk/include/sporecoop_mod_sdk.h` (and
  optionally `sporecoop_mod.hpp`) into your existing Visual Studio / ModAPI project and call
  `sporecoop_try_connect(SC_MOD_ABI_VERSION)` + `register_mod(...)`.
  * **Zero single-player dependency:** no `.lib` file required; when `coop.dll` is not loaded,
    `sporecoop_try_connect(1)` returns `NULL` cleanly and your mod runs unchanged in single-player.
  * **Automatic priority over bundled `SporeCoop CompatHub`:** any active official native SDK or
    ModAPI bridge mod automatically supersedes CompatHub's fallback shims via zero-config ID/name
    auto-yield, explicit `@claim:compathub.yield.<slug>` / subsystem claims, priority `0` vs `+500`
    hook ordering, and dynamic `0.5s` hot-yield for late-loading DLLs.

### 2. Managed `.package` Content Pack (Zero C++ Required)

Pure DBPF part packs, paint packs, graphics packs, or `.prop` tuning overhauls need **no C++ code
at all**. Place your `.package` files alongside a declarative `mod.json` (`"kind": "package"`) in
`SporebinEP1/mods/coop_mods/<id>/`:
* `"client_only"`: textures, LOD, shaders, `.spui` skins, audio, camera presets (never triggers
  lobby mismatch).
* `"asset_compat"`: custom rigblocks and paints (1:1 fidelity when all peers share the pack;
  automatic `partprops` lookalike fallback when asymmetric).
* `"gameplay_sync"`: gameplay `.prop` tuning (hashed into `CAP_MODS` so Host and Guests stay in
  lockstep under the lobby's `warn` / `strict` / `allow` mismatch policy).

### 3. Zero-Edit CompatHub Profile / Shim (`mods/compathub/`)

`SporeCoop CompatHub` (`sporecoop.compathub`) ships bundled and **enabled by default** with
SporeCoop to detect **103 verified Spore mods** (including the top 100 community mods plus
**SporeEat / Spainter / No Man's Spore**, **Ribosome**, and **Spore Molecular Stage**), raise
cooperative limits automatically, and activate zero-edit SDK v1.1 runtime shims without touching
a single byte of the original mod.

If a closed-source or third-party mod is not yet covered, add profile `#104+` to `mods/compathub/`
following [`docs/18-compathub.md`](../docs/18-compathub.md#5-adding-profile-104-or-writing-a-custom-shim)
and [Recipe 2 in `sdk/AGENTS.md`](AGENTS.md#recipe-2-adding-a-profile-or-zero-edit-shim-to-modscompathub).

---

## Using AI Coding Agents

SporeCoop ships first-class instructions and reusable prompts so you can use **Antigravity /
Gemini**, **Claude Code**, **Codex**, **Cursor**, or **OpenCode** to build or adapt Spore mods
safely without hitting 32-bit ABI, hook, or planet-math pitfalls:

1. **Inside this repository:** point your agent to the reusable skill
   [`.agents/skills/sporecoop-modding/SKILL.md`](../.agents/skills/sporecoop-modding/SKILL.md)
   (discovered automatically by Agentskills-compatible tools) alongside [`sdk/AGENTS.md`](AGENTS.md)
   and pick a ready-made prompt from [`sdk/AI_PROMPT.md`](AI_PROMPT.md).
2. **Inside your own external Spore mod repository:**
   * Copy `sdk/include/sporecoop_mod_sdk.h`, `sdk/include/sporecoop_mod.hpp`, `sdk/AGENTS.md`, and
     `sdk/AI_PROMPT.md` (or the entire `sdk/` directory) into your mod repo.
   * Optionally copy `.agents/skills/sporecoop-modding/SKILL.md` into your repo's
     `.agents/skills/sporecoop-modding/SKILL.md` (or reference `sdk/AGENTS.md` from your project's
     `AGENTS.md` / `CLAUDE.md` / `.cursor/rules`).
   * Copy **Prompt 1** (existing ModAPI/C++ mod), **Prompt 2** (new native SDK v1.1 mod), or
     **Prompt 3** (CompatHub profile `#104+`) from [`sdk/AI_PROMPT.md`](AI_PROMPT.md), fill in the
     bracketed details for your mod, and let the agent audit, implement, and verify step by step.

---

## Quick Build and Validation

Validate `mod.json` offline before testing in-game:
```bash
python3 tools/mod_validate.py path/to/mods/coop_mods/<id>/mod.json
python3 tools/mod_validate.py path/to/mods/coop_mods --show-order
```

Build a 32-bit x86 Windows DLL:
```bash
# MinGW-Clang (Linux or Windows)
i686-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Werror -shared -static -Wl,--kill-at \
    -Isdk/include my_mod.cpp -o my_mod.dll
```
```bat
:: 32-bit MSVC (x86 Native Tools Command Prompt)
cl /std:c++17 /O2 /W4 /LD /MT /Isdk\include my_mod.cpp /Fe:my_mod.dll
```

Build the bundled SDK examples from the SporeCoop repo root:
```bash
make examples
```
