---
id: BUG-1999
title: Net: split session_glue setup_callbacks and standardize Creature social & Tribe wire codecs
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 11)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: a0b4ba9d
tests: tests/wire_tests.cpp, tests/fuzz_decoders.cpp
signature:
docs:
related: BUG-1136, BUG-1160, BUG-1990
---

## Report
The 0.8.9.1 architecture audit flagged two netcode maintainability gaps:
1. `mods/coop/session_glue.cpp` `setup_callbacks()` had grown into a ~720-line monolithic function mixing connection lifecycle, lobby/role/vote handling, DNA sync, world transfer, and message dispatch inside nested lambdas.
2. Creature social (`MSG_SOCIAL`) and Tribe guest-to-host command (`MSG_TRIBE_CMD`) payloads were still hand-parsed inline inside `social.cpp` and `tribe_host.cpp` instead of using portable `mods/coop/wire/*.h` structs covered by golden-byte tests and the mutation fuzzer.

## Root cause
Incremental feature work added callbacks directly inside `setup_callbacks()` and extended inline `net::Writer`/`net::Reader` code in `social.cpp`, `tribe.cpp`, and `tribe_host.cpp` without extracting focused handlers or standalone portable wire codecs.

## Fix
- `mods/coop/session_glue.cpp`: decomposed `setup_callbacks()` (~720 lines -> 22 lines) into 18 single-responsibility static handlers (`handle_connected`, `handle_disconnected`, `handle_world_transfer_on_join`, `handle_player_join`, `handle_dna_message`, `handle_dna_add_message`, `handle_world_time_message`, `handle_vote_message`, `handle_notice_message`, `handle_role_change`, `handle_ready_message`, `handle_lobby_message`, `handle_ping_mark_message`, `handle_world_transfer`, `handle_custom_message`, `handle_player_leave`, `handle_player_state`, `handle_chat_message`) following the uniform decode -> validate -> authorize -> world/stage gate -> apply pipeline.
- `mods/coop/wire/creature_social.h`: added portable wire structs (`Engage`, `Cancel`, `Act`, `Prompt`, `Progress`, `Result`) preserving 100% backward-compatible optional trailing fields (`pack_limit`, ability details, BUG-1984/BUG-1990 `seq`) and strict finite/range validation, and routed `mods/coop/social.cpp` through them.
- `mods/coop/wire/tribe_cmd.h`: added portable `Target` and `Command` structs (including the optional `kCmdMoveTool` quaternion + `is_final` extension, finite coordinate/quaternion guards, and `kMaxIds = 64` cap), and routed `mods/coop/tribe.cpp` and `mods/coop/tribe_host.cpp` through them.
- `tools/labimpact.py`: classified `mods/coop/wire/creature_social.h` under `Creature`.
- `tests/wire_tests.cpp` & `tests/fuzz_decoders.cpp`: added 11 golden-byte & malformed-payload tests (81 -> 92 message kinds) and 6,000-mutation ASan+UBSan fuzzer targets for all 7 new wire structs.

## Verification
no-fail-run: refactoring and wire-codec standardization verified via golden-byte parity tests, mutation fuzzing, and manifest/ratchet lints
- `make -j$(nproc) all` compiled cleanly (`coop.dll`, `sporekit.dll`, `steam_api.dll`, `SporeCoopSetup.exe`).
- `build/host/asan-ubsan/wire_tests`: `92 message kinds, ALL OK` (exact byte-for-byte parity with legacy writers + malformed rejections).
- `make unit-fuzz`: all 7 new codecs (`social Engage/Cancel/Act/Prompt/Progress/Result`, `tribe_cmd Cmd`) passed 64 round-trips, full prefix checks, and 6,000 mutations each under ASan+UBSan (`fuzz_decoders: ALL OK`).
- `tools/labimpact.py --check`, `tools/msg_manifest.py check`, and `tools/ratchet_lint.py` all reported 0 problems.

## History
- 2026-12-20: opened.
- 2026-12-21: fixed in a0b4ba9d (Stage 11 of 0.8.9.1 audit).
