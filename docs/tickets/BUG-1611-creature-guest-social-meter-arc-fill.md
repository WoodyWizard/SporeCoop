---
id: BUG-1611
title: Creature stage guest social meter arc never visibly fills during befriending
status: fixed
kind: bug
stage: Creature
reported: 2026-11-28
source: Community Discord report (Хлебушек) + docs/re/creature.md#creature-lineages-social-meter
role: guest
versions: 0.8.2.5
fixed_in: 0.8.2.6
branch: main
commits: 04e6e3f7
tests: creature_social_meter, make test
signature: Guest social meter arc stays visually empty while answering social prompts
switch: social.guest_meter_arc
docs: docs/re/creature.md#creature-lineages-social-meter
related: BUG-0179 BUG-1242 BUG-1515 BUG-1561
---

## Report
Community player report (Discord, Хлебушек): on the Creature stage, when progressing via friendship/socializing, the socializing meter bar does not fill up visually on the guest.

## Root cause
`mods/coop/social.cpp` only called `SporeCoop::SocialMeter_SetBar(m, 0, frac)` (`0x00E31990`) when `K_PROGRESS` arrived. However, `SocialMeter_SetBar` only lerps `bar.pos` between `bar.lo` and `bar.hi` (both 0 on a guest without a native social session), never appends segment entries to the bar vectors (`+0xA4/+0xA8`, stride `0x14`) that the renderer (`0x00E332FF`) actually draws, and never invokes the bar window redraw (`FindWindowByID(0x0562BD40)->vt+0x90`, normally called by the native meter tick at `0x00E337CB`). Additionally, if `social_mode(px)` returned 0 locally in Creature Rivals before relation sync, `meter_tick()` did not open the meter when `K_PROMPT`/`K_PROGRESS` arrived.

## Fix
- Verified and added symbols `SporeCoop::SocialMeter_AddSegment=0x00E33A70` and `SporeCoop::SocialMeter_EndStep=0x00E324B0` in `data/symbols/overrides_dc04aee5.sym`.
- Added `COOP_FIX("social.guest_meter_arc", "BUG-1611", ...)` in `mods/coop/social.cpp`: pushes real arc segments onto both bar 0 and bar 1 (`AddSegment(..., delta, 0xFF7BCC76, 1)` -> `SetBar(bar, 1.0f)` -> `EndStep(bar)`) and triggers `FindWindowByID(0x0562BD40)->vt+0x90` redraw on every progress increment and on win.
- Ensured `K_PROMPT` and `K_PROGRESS` open the guest meter if `meter_tick()` had not opened it yet, and added `segs` / `seg_cnt` / `drawn` telemetry to `coop.social meter`.

## Verification
- PASS run: `out/lab/20261128-125336` (`creature_social_meter` PASS, 0 faults; guest meter reported `raw=0.000/1.890/1.890 full=1 rounds=1 bar0=1.00 segs=1 seg_cnt=1/1 visible_after_win=1`; visual inspection of `out/lab/20261128-125336/frames/creature_social_meter/01_meter_finish_guest.jpg` confirmed a completely filled social arc on the guest's screen).
- Unit tests: `make test` PASS.
- no-fail-run: confirmed from community report and `docs/re/creature.md#creature-lineages-social-meter` runtime observation (guest meter had `lo=hi=0` and empty segment lists).
