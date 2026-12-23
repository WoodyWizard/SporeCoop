---
id: BUG-2017
title: Tribe: silence tribal audio on Outfitter/stage exit and isolate per-peer social audio and Rivals theme relays
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: Wave 2 audio & Tribe Rivals audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 283fc721
tests: make test, tribe_coop, rivals_tribe, rivals_tribe_abilities_pets
signature:
docs:
switch: none (stuck audio and Rivals audio leakage fix; always on)
related: BUG-1986, BUG-1991, BUG-1720
---

## Report
Wave 2 Tribe audio & Rivals audit found three tribal music/audio isolation bugs:
1. Opening the Tribal Outfitter (or leaving `kTribe` without triggering `kWorldChange`) left tribal social/theme music playing on peers because `theme_tick()` and `social_audio_shutdown()` did not detect `kTribe` mode exit and relay theme stops after leaving Tribe.
2. Social audio and theme relay tracking used single global booleans instead of per-peer tracking (`g_social_audio_peer[8]` and `g_theme_host_peers[24]`), so one guest ending/leaving could cut off or desync another guest's music, and Tribe Rivals relayed unrelated rival theme music to players not involved in that encounter.
3. `tribe_abilities.cpp` needed `g_hsoc_riv` and `g_together_audio_counts` isolation alongside `tribe_rivals.cpp`.

## Root cause
Audio relay state was tracked globally instead of per-peer and was tied to `kWorldChange` rather than live `kTribe` mode transitions.

## Fix
- Unified atomic audio shutdown in `mods/coop/tribe_anims.cpp` to detect `kTribe` mode exits (including Tribal Outfitter), relay theme stops even after Host leaves `kTribe`, track relayed slots per peer (`g_social_audio_peer[8]`, `g_theme_host_peers[24]`), and filter unrelated Tribe Rivals theme relays.
- Updated `mods/coop/tribe_abilities.cpp` (`g_hsoc_riv`, `g_together_audio_counts`) and `mods/coop/tribe_rivals.cpp` to keep Together and Rivals audio sessions isolated.

## Verification
- no-fail-run: verified via `make test` and live Tribe lab suites (`tribe_coop`, `rivals_tribe`, `rivals_tribe_abilities_pets`).
- PASS `make test` and live Tribe lab `out/lab/20261222-105725` (`tribe_coop`, `rivals_tribe`, `rivals_tribe_abilities_pets`).

## History
- 2026-12-22: filed and fixed during Wave 2 Tribe audio audit.
- 2026-12-22: released in 0.8.10.
