---
id: BUG-1997
title: Core: group coop_state.h lobby, world, vote, transfer, and diagnostics globals into cohesive state structs
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 9)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 61f6dd63
tests: tests/core_tests.cpp, make test
signature:
docs:
related: BUG-0064, BUG-1989
---

## Report
`mods/coop/coop_state.h` declared 217 flat `extern g_*` globals (`g_ready`, `g_roles`, `g_lobby_rtt`, `g_lobby_dirty`, `g_last_lobby`, plus dozens of world/away, transfer/evolution, vote counter, puppet counter, and UI diagnostic globals), and three stage files (`drama.cpp`, `parts.cpp`, `player_rules.cpp`) directly redeclared `extern bool g_host_away;` / `extern uint32_t g_stage_world;`.

## Root cause
Historical splits of `coop.cpp` exported every shared variable as an independent `extern g_*` symbol without grouping related state or encapsulating player-keyed lobby data behind owner methods.

## Fix
- `mods/coop/lobby_state.h`: added portable `coop_core::LobbyPlayer` and `coop_core::LobbyState` (`is_ready`, `set_ready`, `rtt_of`, `set_rtt`, `role_of`, `set_role`, `erase_role`, `erase_ready_and_rtt`, `remove_player`, `clear_roles`, `clear_ready_and_rtt`, `reset`) replacing `g_ready`, `g_roles`, `g_lobby_rtt`, `g_lobby_dirty`, and `g_last_lobby`.
- `mods/coop/coop_state.h`: introduced 5 additional cohesive domain structs (`WorldState g_wstate`, `DiagnosticsState g_diag_ui`, `TransferState g_transfer`, `VoteStats g_vote_stats`, `PuppetStats g_puppet_stats`), collapsing 96 scattered `extern g_*` declarations (217 -> 142 `extern` lines in `coop_state.h`).
- `mods/coop/coop.cpp`, `coop_cmds.cpp`, `dna.cpp`, `host_busy.cpp`, `puppets.cpp`, `session_glue.cpp`, `vote.cpp`: migrated all call sites to the 6 domain structs and removed duplicate `g_ready.erase(id)` in `cb.player_leave`.
- `mods/coop/drama.cpp`, `parts.cpp`, `player_rules.cpp`: replaced direct `extern g_host_away` / `extern g_stage_world` peeks with read-only accessors `coop_core::is_host_away()` and `coop_core::current_stage_world()`.
- `tools/labimpact.py`: classified `mods/coop/lobby_state.h` under core.
- `tests/core_tests.cpp`: added unit tests for `LobbyState` player removal, role clearing, and reset semantics.

## Verification
- no-fail-run: pure state centralization refactoring verified with Windows cross-build, ASan/UBSan unit tests, `fixes_tests`, `labimpact.py --check`, and `state_fields_check.py`.
- PASS `make -j$(nproc) all`, `./build/host/asan-ubsan/core_tests`, `fixes_tests`, `python3 tools/labimpact.py --check`, `python3 tools/tests/state_fields_check.py`.

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 9), implemented in `61f6dd63`, verified cleanly.
- 2026-12-22: released in 0.8.10.
