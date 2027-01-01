---
id: BUG-2250
title: Protect non-hostile herdmates from mpAvatar swap to Guest puppet during Host social
status: fixed
kind: bug
stage: Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: host
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-creature
commits: c99c086a
tests: tests/social_tests.cpp, make test
switch: social.herd_aggro_guard
signature: "host_is_socializing_with_herd"
docs:
related: BUG-2251
---

## Report
While Host is actively befriending an NPC in Creature stage, annoyed or territorial herdmates of that NPC immediately swap `mpAvatar` to Guest's nearby puppet and charge or attack Guest (W3-43).

## Root cause
`npc.cpp` (`ai_target`) only called `social::host_is_socializing_with(c, now)`, which protected the single NPC `c` that Host was directly socializing with, leaving all other members of `c`'s herd free to swap `mpAvatar` onto a non-attacking partner puppet.

## Fix
- Added pure helper `social_logic::should_skip_partner_ai_swap_for_host_social_herd(...)` in `mods/coop/social_logic.h`.
- Added `social::host_is_socializing_with_herd(void* herd, double now)` in `mods/coop/social.h` / `mods/coop/social.cpp` (checking `g_host_social_npc`'s herd, Host's active `SocialResponse` `0x941BD4BF` target herd, and live members of `herd` at `+0x40..+0x44`).
- Added `COOP_FIX("social.herd_aggro_guard", "BUG-2250")` (default on) in `mods/coop/npc.cpp` and skipped swapping `mpAvatar` onto a non-attacking partner puppet (verified via `has_attack_stim_from` bits `0x200|0x400|0x80000` and `find_last_player_hit`) when the NPC's herd is non-hostile (`rel != 2 && rel != 5`) and Host is actively socializing with a member of that herd.
- Added unit tests in `tests/social_tests.cpp`.

## Verification
- no-fail-run: live Wine reproduction and pass runs deferred to post-merge lab verification; pure-logic unit tests verified under ASan/UBSan (`tests/social_tests.cpp`).
- Post-fix unit PASS: `make test` (`social_tests`).

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W3-43).
- 2026-12-31: fixed in `c99c086a` on `fix-0817-creature`.
- 2026-12-31: released in 0.8.17.
