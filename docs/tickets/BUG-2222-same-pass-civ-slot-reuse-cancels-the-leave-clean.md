---
id: BUG-2222
title: Same-pass Civ slot reuse cancels the leave cleanup that returns reserved gifts and clears prompts
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-exit
commits: 98c304f8
tests: tests/civ_rivals_tests.cpp
switch: none (unconditional synchronous departure settlement and deferred native validation)
signature:
docs:
related: BUG-1929, BUG-2095, BUG-1533
---

## Report
In Civ Rivals, an editor-queued gift reserves 500 from the sender. If the recipient leaves and its slot is
filled again in the same receive pass, the abandoned reservation, a prompt and the old Influence cooldown
survive immediately after the lifecycle pump. With a pump between the events all three clear.

## Root cause
mods/coop/civ_rivals.cpp:2160-2185 places cancellation and pure slot bookkeeping inside a needs_game observer
at 2290-2291. The game-facing work is later in the same observer. mods/coop/session_glue.cpp:2092,1482 posts
both player events with game operations deferred. At mods/coop/lifecycle.h:289-295 a join removes the entire
pending leave for that slot. mods/coop/coop.cpp:1117-1118 pumps after the receive pass, so the refund helper
in civ_rivals_logic.h:2394-2409 never runs. The later trade sweep cannot restore the lost cancellation.

## Fix
Added portable `civ_rivals_logic::TradePromptClear`, `settle_player_departure_state`, and
`should_apply_deferred_leave_nation_cleanup` in `mods/coop/civ_rivals_logic.h` and split `kPlayerLeave`
handling in `mods/coop/civ_rivals.cpp` out of `civ_rivals.lifecycle` (`needs_game=true`) into synchronous
`LIFECYCLE_HOOK("civ_rivals.player_leave_sync", kPlayerLeave, -30, on_player_leave_sync, false)` and
deferred `LIFECYCLE_HOOK("civ_rivals.player_leave_game", kPlayerLeave | kPlayerJoin, -20, ..., true)` (plus a
`civ_rivals::tick` safety flush and `WORLD_STATE("civ_rivals.pending_leave_native", ...)`). On departure,
mod-only away-gift cancellation and cached refund, trade-prompt and NPC-offer removal, Influence cooldown
resets, draft cleanup, and nation detachment run synchronously once without calling the game, while captured
native work (`clear_sender_trade_state_if_matching`, `kCivIsPlayer` clear, `live_cities > 1` lock check, and
species/design restore) runs in the game phase after revalidating world serial, Civ stage epoch, and original
nation ownership (`player_of_pol(pol) < 0`).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/civ_rivals_tests.cpp`); live Wine lab (`rivals_civ_gift_limit`) queued for integration pass.
switch: none (unconditional synchronous departure settlement and deferred native validation)
- Pre-fix FAIL (`build/host/asan-ubsan/civ_rivals_tests` under ASan+UBSan): 13 FAILED in `test_same_pass_civ_slot_reuse_bug2222` on same-pass `Leave(2) + Join(2)` before `pump_game()` (retaining 2500 wealth, 1 away gift, 1 trade prompt, 1 NPC offer, cooldown 75, assigned slot 2, outbound gift, reclaimed nation, and world-change checks), while `Join(3)` before pump and interleaved `Leave(2) -> pump -> Join(2)` controls passed.
- Post-fix PASS (`98c304f8`, `build/host/asan-ubsan/civ_rivals_tests` under ASan+UBSan): `civ_rivals_tests: all passed`, verifying same-pass `Leave(2) + Join(2)` restores 2500 to 3000 once with zero early game calls, clears pending trade/NPC prompts and Influence cooldowns to -100, matches `Join(3)` and interleaved-pump controls, avoids any second refund on repeat pump/leave, preserves actual native wealth (3000) across away-queue drain, allows a later 2600 gift using restored balance plus fresh Influence eligibility for slot 2, and skips stale native nation cleanup when reclaimed or after a world change.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-29: Fixed in `98c304f8` on `fix/l4b-exit` and verified with ASan+UBSan unit tests (`tests/civ_rivals_tests.cpp`).
- 2026-12-30: released in 0.8.16.
