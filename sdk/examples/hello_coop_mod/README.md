# Hello Co-op Mod (Native SporeCoop SDK Example)

A self-contained 32-bit C++17 native SporeCoop SDK mod using `sdk/include/sporecoop_mod.hpp`.

## What It Demonstrates

- Declarative `mod.json` manifest validated by `tools/mod_validate.py`.
- Three F9 Mods tab options (`ping_toast` toggle, `banner_style` choice, and host-synced `bonus_dna` int range).
- Custom reliable network channel `"hello"` with ping (`opcode 1`) and pong (`opcode 2`) RPC between Host and Guests.
- Typed `SC_HOOK_STAGE_CHANGE` and `SC_HOOK_CREATURE_DNA_GAIN` hooks.
- HUD status line (`ui_hud_set_line`), toast notifications (`ui_notify`), and world-scoped persistence (`store_put_world` / `store_get_world`).

## Build & Install

From the SporeCoop repository root:

```bash
make examples
python3 tools/mod_validate.py sdk/examples/hello_coop_mod/mod.json
```

Copy `sdk/examples/hello_coop_mod/mod.json` and `build/examples/hello_coop_mod.dll` into:

```text
<Spore Install>/SporebinEP1/mods/coop_mods/example.hello_coop/
```

Launch Spore with SporeCoop, press `F9` -> `Mods` to inspect options and peer compatibility, or run `coop.mods test_rpc hello` in the console.
