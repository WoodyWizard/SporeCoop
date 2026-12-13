---
id: BUG-1820
title: LoadGame: client crashes in PlantCargo_SizeClass (dc04aee5:SporeApp.exe+0x78F9B0) when loading a planet with flora missing from local DBPF
status: fixed
kind: crash
stage: All
reported: 2026-12-13
source: Discord #bug-reports (2026-12-13, 0.8.8.2)
role: guest
versions: 0.8.8.2
fixed_in: 0.8.8.3
branch: main
commits: e7cb327b
tests: v0883_guards, space_diplomacy
signature: dc04aee5:SporeApp.exe+0x78F9B0
docs:
related:
---

## Report
Joining a host's game caused a guest client to crash four times in a row during `GalaxyGameEntry` / `LoadGame` with a null-pointer read at `0x000000A0` inside `SporeCoop::PlantCargo_SizeClass` (`SporeApp.exe+0x78F9B0`).

## Root cause
Observed in all four client crash reports and GOG 2024 (`dc04aee5`) disassembly:
- `0x00B2BDCA..0x00B2BE63` iterates `planet->mPlantSpecies` (`+0xBC`, 9 slots), calls `PlantCargo_Template(mgr, key)` (`0x00B90560`), and immediately passes the returned pointer to `PlantCargo_SizeClass(tpl)` (`0x00B8F9B0`, reading `[ecx+0xA0]`) and reads `[tpl+0x7C..+0x88]` without checking for `nullptr`.
- When a joined host save references a custom, modded, or uncached flora `ResourceKey` absent from the guest's local DBPF, `PlantCargo_Template` returns `nullptr`, crashing immediately at `0x00B8F9B0`.

## Fix
- Hooked `SporeCoop::PlantCargo_Template` (`0x00B90560`) and `SporeCoop::PlantCargo_SizeClass` (`0x00B8F9B0`) in `mods/coop/gamefixes.cpp` under `COOP_FIX("game.missing_plant_guard", "BUG-1820")`.
- For non-probe callers, when `PlantCargo_Template` returns `nullptr`, substitute a verified base-game `Spore_Content.package` flora template (`kBuiltinFallbackFlora`, caching the first known-good instance ID) so `0x00B2BDCA..0x00B2BE63` receives a genuine `cPlantCargoInfo*`. Also guard `PlantCargo_SizeClass(nullptr)` to return `0x6D60A1CC`.
- Added `gamefixes::PlantProbeGuard` RAII and wrapped explicit existence probes in `mods/coop/space_eco.cpp`, `mods/coop/space_rivals.cpp`, and `mods/coop/space_trade.cpp` so mod probes continue observing true `nullptr` for missing flora.
- Added `coop.plantguard [probe]` for live verification.

## Verification
no-fail-run: crash requires a host save containing a flora ResourceKey missing from the guest's local DBPF; verified directly with live missing-key and null-template probes via coop.plantguard probe.
- PASS `v0883_guards` (`out/lab/20261213-175310`): `coop.plantguard probe` confirmed `hooked=1/1 fix=1`, missing flora `0xDEADBEEF` substituted valid template (`sub_cls=6D60A1CC`), `PlantProbeGuard` observed `probe_tpl=00000000`, and `PlantCargo_SizeClass(nullptr)` returned `6D60A1CC` on both host and guest with 0 faults.

## History
- 2026-12-13: opened from Discord 3-player report (4 identical client crashes).
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified live on SPORE-lab (`out/lab/20261213-175310`).
