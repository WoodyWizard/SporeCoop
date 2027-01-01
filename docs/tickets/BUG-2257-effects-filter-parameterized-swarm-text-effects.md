---
id: BUG-2257
title: Filter all 9 parameterized Swarm text effects that render "1234" over partner puppets
status: fixed
kind: bug
stage: All
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16 (c292c598)
fixed_in: 0.8.17
branch: fix-0817-effects-world
commits: 37f67fee
tests: tests/core_tests.cpp
switch: effects.no_text_param
signature:
docs:
related: BUG-0451, BUG-0600, BUG-1241, BUG-1243
---

## Report
In Creature Stage co-op playthroughs (W3-05), partner puppets repeatedly displayed green floating `"1234"` text effects (12+ occurrences over a partner avatar during DNA gains) instead of real DNA numbers or nothing.

## Root cause
Binary verification in retail `SporebinEP1/SporeApp.exe` shows `DnaGainEffect_Tick` (`0x00D2D0B0`) creates Swarm effect `0xD7BE955C` (key `0x02C4C076`) via `CreateEffectForPool2Renamed` and attaches its runtime string via `IVisualEffect::vt[0x4C](8, cEffectText*)`. `mods/coop/effects.cpp` and `mods/coop/mirror_fx.cpp` relayed `(id, key, pool)` without parameter 8, causing Swarm to render its default template `"1234"`. A full `.text` scan of `cEffectText` (`0x0057A6D0`, vtable `0x013F5864`) identified all 9 parameterized Swarm text effect IDs across all stages: `0xD7BE955C` (Creature DNA gain), `0xDBF1AE1F` (Tribe food `+N` / Civ Sporebucks `+N`), `0xD2BF5747` (Tribe food `-N`), `0xB2B0AE6A` (Space planet floating text), `0x92D2D44F` (Space system floating text), `0x3E43E2D6` (Space galaxy floating text), `0x5D707C59` (Cell DNA `+N`), `0x1BA66B3D` (Cell DNA `-N`), and `0xA0B518B8` (Editor currency `+N`).

## Fix
- Added portable `effects::text_param_effect(uint32_t id)` in `mods/coop/effects.h` matching all 9 binary-verified `cEffectText` Swarm effect IDs.
- Added `COOP_FIX("effects.no_text_param", "BUG-2257", g_no_text_param_fix, ...)` in `mods/coop/effects.cpp` and dropped matching starts on TX (`process_local`, `process_world`, `process_hit`) and on RX in `on_message` across all pools before host relay (so older peers' `0xD7BE955C` packets are neither played nor forwarded).
- Applied the same TX (`on_creature_effect`) and RX (`apply_payload`) filter in `mods/coop/mirror_fx.cpp`, reading `effects.no_text_param` via `fix::find` so `mirror_fx.o` adds zero link dependencies on `effects.o`.
- Added unit tests in `tests/core_tests.cpp` covering all 9 IDs, nearby non-matching IDs, ordinary creature/world effects, and stop pass-through.

## Verification
no-fail-run: observed live in YouTube playthrough audit yZVymRQZivs (W3-05); unit tests verified under ASan+UBSan and TSan (`tests/core_tests.cpp`), live Wine lab pass (`brain_rings`, `effects_party`) deferred to post-merge integration.
- `tests/core_tests.cpp` (ASan+UBSan + TSan): PASS for all 9 `effects::text_param_effect` IDs, non-text controls, fix on/off gating, and stop pass-through.
- `tools/dep_cycles.py`: confirmed `mirror_fx.cpp -> effects.cpp: 0 symbols`.
- `make -j$(nproc) && make test && make test-win`: PASS with 0 errors.

## History
- 2026-12-31: Opened from YouTube playthrough audit (`yZVymRQZivs`, W3-05).
- 2026-12-31: Fixed in `37f67fee` on `fix-0817-effects-world`.
- 2026-12-31: released in 0.8.17.
