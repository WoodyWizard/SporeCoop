---
id: BUG-2260
title: Confusing second vote prompt on Cell-to-Creature landfall, untranslated stage name, and stale vote toasts
status: fixed
kind: bug
stage: Cell, Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: host,guest
versions: 0.8.16 (7119e63c)
fixed_in: 0.8.17
branch: fix-0817-ui-vote
commits: b546b1dc
tests: make test, tests/ui_input_tests.cpp
signature: "kEditorLandfall opens F9 for arrival wait with untranslated (Creature) and stale vote toast"
docs:
related: BUG-1336, BUG-2020
switch: vote.arrival_quiet
---

## Report
During the YouTube co-op playthrough audit (`yZVymRQZivs`, items W1B1-15 and W1B1-13), four vote UX issues occurred during the `Cell -> Creature` transition:
1. After Vote #1 (`Cell -> Creature`) passed and the host entered Creature, Spore opened the landfall editor (`kEditorLandfall`, `0xFD4902BD`) and `start_vote()` treated the arrival wait (`BUG-1336`, `core.arrival_wait`) as a second full vote: it forced F9 open via `coop_ui::open_for_vote()` and broadcast `"<host> wants to evolve (Creature): press I'm ready (F9)"`, confusing both players into thinking they had to vote a second time.
2. The stage name suffix `"(Creature)"` in `mods/coop/vote.cpp` used raw `modes::mode_name(mode)` without `i18n::tr(...)`, leaving English `(Creature)` inside Russian vote prompts.
3. Initiators received the same `": press I'm ready (F9)"` prompt as peers even though the initiator was already marked ready.
4. Stale `"vote"` toasts could remain queued or visible after a vote finished or dropped, and clicking History's checkmark while a switch vote for that same stage was already running repeated the wait prompt instead of reporting that the vote was already active.

## Root cause
- `mods/coop/vote.cpp` concatenated raw `modes::mode_name(mode)` in `stage_vote_text()` instead of `i18n::tr(modes::mode_name(mode))`.
- `start_vote()` unconditionally called `coop_ui::open_for_vote()` and broadcast the `": press I'm ready (F9)"` prompt even when `g_vote.arrival` was true (`kEditorLandfall` arrival hold where arriving guests are auto-marked ready).
- `MSG_VOTE` did not carry the `arrival` flag to guests, so guests also popped F9 open on `kEditorLandfall` arrival holds.
- `start_vote()` and guest-requested superweapon votes sent identical text to the initiator and to peers, unlike `BUG-2020`.
- `notify` had no `dismiss_kind(const char* kind)` API to clear stale pending or active `"vote"` toasts before posting completion or cancellation notices.

## Fix
- Added `COOP_FIX("vote.arrival_quiet", "BUG-2260", g_arrival_quiet_fix, ...)` in `mods/coop/vote.cpp` plus wire flag `kVoteArrival = 16` on `MSG_VOTE`: when `g_vote.arrival` is active, neither host nor guest forces F9 open, and the notice uses `i18n::tr("Waiting for teammates to arrive in Creature...")` while keeping `arrival_rule` and the host's `Start now` override intact.
- Wrapped `modes::mode_name(mode)` in `i18n::tr(...)` in `vote.cpp` while keeping explicit `VoteMsg::next_stage` intact for `resolve_vote_next_stage()`.
- Added portable `make_vote_start_notices()` and `broadcast_vote_start_notice()` so initiators see `" (waiting for other players...)"` while non-initiator peers see `": press I'm ready (F9)"`.
- Handled re-clicking the same stage in `switch_hold()` with `i18n::tr("Vote for this stage is already running")` instead of re-prompting the History checkmark.
- Added monotonic sequence-guarded `notify::QueueState::dismiss_kind(const char* kind)` in `mods/coop/notify.h` and `notify::dismiss_kind(const char* kind)` in `mods/coop/notify.cpp`, called in `finish_vote()`, `drop_vote()`, and guest `handle_vote_message()` before posting completion or cancel notices.
- Added 5-language translations in `mods/coop/i18n.cpp`, updated `notify_text::kind_of` keywords in `mods/coop/notify_text.h`, and added unit test `test_bug2260_vote_arrival_and_dismiss` in `tests/ui_input_tests.cpp`.
- switch: `vote.arrival_quiet` (`coop.fix vote.arrival_quiet off` restores legacy F9 auto-popup and vote wording for arrival holds).

## Verification
- PASS unit check: `tests/ui_input_tests.cpp` (`test_bug2260_vote_arrival_and_dismiss`), `tests/text_tests.cpp`, `tests/i18n_golden_tests.cpp`, `tests/fixes_tests.cpp`, and `make test` / `make test-win` (ASan+UBSan, TSan, fuzz, lint, and Windows unit binaries all pass with 0 failures).
- no-fail-run: live Wine lab tests are deferred to post-merge integration by the lead agent; unit tests verify both `vote.arrival_quiet` enabled and disabled behavior plus monotonic `notify::dismiss_kind` semantics.

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W1B1-15 and W1B1-13).
- 2026-12-31: fixed in `b546b1dc` on branch `fix-0817-ui-vote`.
- 2026-12-31: released in 0.8.17.
