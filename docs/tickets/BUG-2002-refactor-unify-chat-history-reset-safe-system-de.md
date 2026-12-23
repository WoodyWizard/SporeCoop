---
id: BUG-2002
title: Refactor: unify chat history, reset-safe system dedup, and cached UI wrap
status: fixed
kind: bug
stage: UI
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 14)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: b8044253
tests: tests/core_tests.cpp, make test
signature:
docs: docs/08-ui.md
related: BUG-1691, BUG-1997
switch: none (chat state refactor and dedup-on-reset fix covered by unit tests)
---

## Report
Lobby chat history stored text and color in two parallel global deques (`g_chat` and `g_chat_col`), kept a function-static `s_recent` deduplication vector inside `chat_log()` that survived `reset_lobby()`, applied system-event deduplication to regular player chat messages too, and copied + re-wrapped up to 50 chat strings on every UI refresh even when the chat history had not changed. Reproducing a lobby reset followed 1 s later by the same message silently dropped the message in the new lobby.

## Root cause
`mods/coop/coop.cpp:chat_log()` kept `static std::vector<std::pair<std::string, double>> s_recent` locally while `session_glue.cpp:reset_lobby()` only cleared `g_chat` and `g_chat_col`. `coop_ui.cpp:refresh()` called `A.chat()` and `A.chat_colors()` (allocating two vectors on each refresh) and ran `tooltip_wrap::wrap()` over every line unconditionally.

## Fix
- Added portable header `mods/coop/chat_state.h` (classified under `ui` in `tools/labimpact.py`) defining `MessageType` (`System`, `Player`), `ChatMessage` (`text`, `color`, `sender`, `timestamp`, `type`), `ChatState` (unified 50-line `std::deque<ChatMessage>`, per-instance `recent_system` 2.5 s dedup table, monotonic `revision`, `push()`, and `reset()`), and `ChatWrapCache` (revision- and layout-mode-keyed wrapped UI line cache).
- Replaced `g_chat` + `g_chat_col` in `mods/coop/coop_state.h`, `coop.cpp`, `coop_cmds.cpp`, and `session_glue.cpp` with a single `ChatState g_chat;`:
  - `reset_lobby()` calls `g_chat.reset()`, clearing both message history and system deduplication state.
  - `handle_chat_message()` logs player messages with `sender = id` and `MessageType::Player` so player chat is never suppressed by system-event deduplication.
  - System notices, joins, leaves, and diagnostics log as `MessageType::System` and retain 2.5 s duplicate suppression within a lobby.
- Replaced `coop_ui::Actions::chat` + `chat_colors` with `chat_state` (`const ChatState*()`) in `mods/coop/coop_ui.h`, `coop.cpp`, and `coop_ui.cpp`, caching wrapped lines in `g_chat_wrap` until `ChatState::revision` or `g_layout_fix` changes (reset in `coop_ui::shutdown()`).
- Added unit tests in `tests/core_tests.cpp` covering the post-reset dedup reproducer, 2.5 s system dedup window, player/system separation, 50-message cap, and `ChatWrapCache` rebuild suppression.

## Verification
no-fail-run: refactor + chat-reset dedup fix verified via native ASan/UBSan unit tests (`tests/core_tests.cpp`).
- `make -j$(nproc) all`: clean build (`-Werror`).
- `build/host/asan-ubsan/core_tests`: `core_tests: all passed`.
- `tools/labimpact.py --check`, `tools/static_guard_lint.py`, `tools/ratchet_lint.py`: `0 problem(s)`.

## History
- 2026-12-20: opened.
- 2026-12-20: implemented unified `ChatState` and `ChatWrapCache` in `b8044253` and verified under ASan/UBSan.
- 2026-12-22: released in 0.8.10.
