---
id: BUG-2036
title: "Creature: cSocialMeter missing live NPC bar 0, post-win smiley face, and fail drain animation"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: UI audit + binary census
role: Guest
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 349ed351
tests: coop_social_sing.py, coop_social_console.py, social_tests.cpp
signature:
docs:
related: BUG-1840, BUG-1859, BUG-1990
---

## Report
In Creature Stage Guest social interactions, three native `cSocialMeter` visual details were still missing compared to single-player:
1. When the NPC performed its prompt (`K_PROMPT`), the NPC target arc (`bar 0`) did not advance live; both arcs only jumped together later on `K_PROGRESS`.
2. On social win (`K_RESULT` success), the meter face icon stayed at the pre-win relationship level instead of switching immediately to the newly achieved smiley/ally face.
3. On social failure (`K_RESULT` fail), the meter hid instantaneously instead of playing the native drain animation (`SocialMeter_FailDrain 0x00E32420`) before closing.

## Root cause
`K_PROMPT` did not carry the NPC's cumulative target arc percentage, `K_RESULT` did not transmit the host's updated post-win relationship level, and `social.cpp` queued immediate close (`op == 3`) on failure without invoking `SocialMeter_FailDrain(m, 1/0, 0.5f, 0.0f)` with a short hold window.

## Fix
Added `social.meter_polish` (`BUG-2036`, default `true`) in `mods/coop/social_logic.h` and `mods/coop/social.cpp` with binary-verified `SporeCoop::SocialMeter_FailDrain` (`0x00E32420`):
- Appended a backward-compatible optional 1-byte cumulative `bar0_pct` tail on `K_PROMPT` and animated `bar 0` (`bar_mask = 0x1`) immediately on prompt arrival while advancing `bar 1` (`bar_mask = 0x2`) on `K_PROGRESS`.
- Appended a backward-compatible optional 1-byte post-win `new_rel` (`1..6`) tail on `K_RESULT` win (`6` on recruit, post-`ApplyEvent(3)` `host_npc_relation` on impress) and applied it via `SocialMeter_SetRelation` on win.
- Added `MeterTask` `op == 5` fail drain calling `SocialMeter_FailDrain(m, 1, 0.5f, 0.0f)` then `SocialMeter_FailDrain(m, 0, 0.5f, 0.0f)`, redrawing `0x562BD40`, and holding ~0.85 s (`kFailHoldS`) before hiding (`op == 3`), cancelling cleanly on any new engagement.
- Disable switch: `coop.fix social.meter_polish off`.

## Verification
- Unit tests (`tests/social_tests.cpp` under ASan/UBSan): verifies `encode_prompt_bar0_byte` / `decode_prompt_bar0_frac`, backward-compatible `K_PROMPT` and `K_RESULT` wire tails for both `seq == 0` and `seq != 0`, `effective_win_relation`, `meter_fail_close_due`, and `op == 5` queue interaction.
- Live `SPORE-lab` verification (lane 3, 0 faults on Host & Guest): `coop_social_sing.py --reverse` and `coop_social_console.py` both `RESULT: OK`.
- no-fail-run: visual `cSocialMeter` fidelity polish identified by binary audit of `0x00E32420` and Creature social meter render paths; legacy behavior preserved behind `coop.fix social.meter_polish off`.

## History
- 2026-12-22: opened and fixed (`social.meter_polish`).
