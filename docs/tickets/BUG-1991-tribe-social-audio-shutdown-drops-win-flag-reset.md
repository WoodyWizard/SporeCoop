---
id: BUG-1991
title: Tribe: social audio shutdown drops win-flag reset after leaving Tribe stage
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 3)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 702d6181
tests: tests/tribe_tests.cpp, make test
signature:
docs:
related: BUG-1986
---

## Report
When a Tribal social performance ends after leaving Tribe stage (e.g. entering Tribal Outfitter or advancing to Civilization), `social_audio_session_end()` and `social_audio_forget()` sent the stop property (`0x1C0EA007 = 1.0f`) and then dropped the subsequent win-flag reset (`0x203E9874 = 0.0f`), delivering only 1 of 2 shutdown messages. On the guest side, `on_tribe_social_audio_msg()` had the same drop if the guest had already left Tribe.

## Root cause
In `mods/coop/tribe_anims.cpp`, `send_social_audio_prop(0x1C0EA007, 1.0f)` cleared `g_host_social_audio_relayed = false` immediately on the first call, causing the second call `send_social_audio_prop(0x203E9874, 0.0f)` to fail `!(is_end && g_host_social_audio_relayed)` when `mode_id() != modes::kTribe`. Similarly, `on_tribe_social_audio_msg` cleared `g_guest_social_audio_active = false` on `0x1C0EA007`, causing the following `0x203E9874` reset to be dropped outside Tribe. `social_audio_session_end()` and `social_audio_forget()` also duplicated the same shutdown logic.

## Fix
- `mods/coop/tribe_logic.h`: added `kTribeSocialAudioStop`, `kTribeSocialAudioWin`, `is_tribe_social_audio_end_prop()`, and `SocialAudioRelayState` to track both active audio and pending win-flag reset cleanly on host and guest.
- `mods/coop/tribe_anims.cpp`: unified `social_audio_session_end()` and `social_audio_forget()` into a single `social_audio_end()` helper that decides once for the whole two-step shutdown sequence, sends both `0x1C0EA007` and `0x203E9874` with `force_end = true`, and resets internal state strictly after both steps complete; updated `on_tribe_social_audio_msg()` so guests accept the win-flag reset even outside Tribe while `guest_win_reset_pending` is set.
- `tests/tribe_tests.cpp`: extended `bug1986_and_1987_tribe_audio_and_selection()` with 4 shutdown cases (inside Tribe, after leaving Tribe, repeated idempotent calls, and natural stop followed by win reset outside Tribe).

## Verification
- no-fail-run: reproduced in isolated state-machine test (1 of 2 sent/applied outside Tribe before fix) and verified 2/2 delivery plus idempotency in ASan/UBSan `tests/tribe_tests.cpp`.
- PASS `make -j$(nproc) all` and `make unit-cpp` (`tribe_tests`, `tribe_rivals_tests`, `core_tests`, `sim_chaos_tests`).

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 3), fixed in `702d6181`, and verified with unit tests.
- 2026-12-22: released in 0.8.10.
