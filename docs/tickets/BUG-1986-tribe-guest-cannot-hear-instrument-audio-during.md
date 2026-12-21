---
id: BUG-1986
title: Tribe: guest cannot hear instrument audio during tribe befriending and joint Together socializing hits chieftain/split blockers
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-20
source: Discord #general (2026-12-20)
role: host, guest
versions: 0.8.9
fixed_in: 0.8.9.1
branch: main
commits: aa0b934b
tests: tests/tribe_tests.cpp, guest_befriend_tribe, tribe_duet, make test
signature:
docs:
related: BUG-1969, BUG-1974
---

## Report
In Tribe Stage, the guest cannot hear instrument hits or performance music while befriending an NPC tribe. Additionally, when host and guest try to befriend a tribe jointly in Tribe Together (for example, one player brings maracas and the other brings flutes/horns), the host is blocked by the "Select your Chieftain to socialize!" check when not holding the chieftain, late-joining musicians do not cleanly merge into the active social session, and new instrument stems are not reflected in guest audio.

## Root cause
Disassembly of GOG 2024 `SporeApp.exe` (`SocialSession` BT at `0x00DA2F30`, `0x00DA0100`, `0x00D9FE60`) shows that Tribal social performance audio (position, maracas/didgeridoo/horns stem counts, per-instrument hits, matched-hit chime, victory stinger, and stop signal) is driven by 12 EA Snd procedural audio properties submitted via `AudioSystem` command `0x03CDD1A9` (`0x034753A7` prop hash, `0x034753AA` float value). Because `SocialSession` only runs on the host, the guest never receives any of these 12 property updates.

For joint Together socializing, `choose_social_override` rejected host clicks when `owns_leader == true` even if the host had selected musicians to join an active performance, `Action 26` did not merge into an existing Together `SocialSession` on the target village, and late-joining musicians reaching state >= 4 did not re-emit the updated instrument stem count properties to guests.

## Fix
- `mods/coop/audio.h`, `mods/coop/audio.cpp`: added lock-free `thread_local` fast-path `PropObserver` (`audio::set_prop_observer`) for `0x03CDD1A9` commands and `audio::set_property(prop_hash, val)` replay with re-entrancy guard.
- `mods/coop/tribe_logic.h`, `mods/coop/tribe_internal.h`, `mods/coop/tribe_anims.cpp`: added backward-compatible `MSG_TRIBE_ANIM` sub-kind `kAnimTribeSocialAudio = 30` and `is_tribe_social_audio_prop()` covering all 12 verified hashes (`0x3F9F7E1A`, `0x3F9F7E1B`, `0x3F9F7E18`, `0x40F3A3B0`, `0x71D8757F`, `0xE491E7A0`, `0x3415C241`, `0xE3F56950`, `0x29E31A31`, `0x52FB8F90`, `0x203E9874`, `0x1C0EA007`); registered `on_tribe_audio_prop` with Tribe Rivals routing via `g_bt_current_tribe`, guest replay via `audio::set_property`, and clean stop on `theme_session_end`/`theme_forget`.
- `mods/coop/tribe_logic.h`, `mods/coop/tribe.cpp`, `mods/coop/tribe_host.cpp`: relaxed `choose_social_override` via `host_joint_musicians` so host musicians can join Together performances without selecting the Chieftain; added `find_together_social_merge_target()` for `Action 26` on both host (`h_DoActionForObjects`) and guest (`tribe_host.cpp`) to merge into an active Together `SocialSession`; re-emitted updated instrument stem counts in `tribe_social_host_tick` when late-joining musicians enter state >= 4.
- `tests/tribe_tests.cpp`: added `bug1986_and_1987_tribe_audio_and_selection()` verifying all 12 audio property hashes and `choose_social_override` host joint-musician rules.

## Verification
- no-fail-run: all 12 `0x03CDD1A9` audio properties verified directly in GOG 2024 `SporeApp.exe` `SocialSession` disassembly (`0x00DA2F30`, `0x00DA0100`, `0x00D9FE60`) and covered by unit tests plus live `SPORE-lab` Tribe social/duet runs.
- PASS `make test` (`tests/tribe_tests.cpp` `bug1986_and_1987_tribe_audio_and_selection` + all suites) and `tools/tests/binary_truth_check.py`.
- PASS live `SPORE-lab` `guest_befriend_tribe` (78 s) and `tribe_duet` (103 s) in `out/lab/20261220-181848` (0 host/guest faults).

## History
- 2026-12-20: opened from Discord #general report and GOG 2024 disassembly.
- 2026-12-20: fixed in `aa0b934b` and verified with unit tests and live `SPORE-lab` runs (`out/lab/20261220-181848`).
- 2026-12-20: released in 0.8.9.1.
