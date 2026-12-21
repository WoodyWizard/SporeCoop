---
id: BUG-1983
title: Creature: simultaneous host and guest befriending crashes host at 0x00D9C2A1
status: fixed
kind: crash
stage: Creature
reported: 2026-12-20
source: Discord #general (2026-12-20)
role: host, guest
versions: 0.8.9
fixed_in: 0.8.9.1
branch: main
commits: aa0b934b
tests: guest_befriend_creature, puppet_after_social, make test
signature: 0x00D9C2A1
docs:
related: BUG-1843
---

## Report
In Creature Stage, when the host and a guest both try to initiate befriending on the same wild creature (or creatures in the same herd) at around the same time, the host crashes.

## Root cause
Disassembly of GOG 2024 `SporeApp.exe` (`SocialResponse_Tick`, `0x00D9C284..0x00D9C2A1`) shows that Spore calls `BT_PostStimulus(0x10000)`, ignores its return value, immediately calls `BT_FindStimulus(0x10000)`, and unconditionally dereferences the returned pointer with `mov byte ptr [eax+0xC], 1` at `0x00D9C2A1`.

The `BUG-1843` guard inside `h_Post` (`mods/coop/social.cpp`) called `BT_ClearStimulus(c, 0x10000)` synchronously while `SocialResponse_Tick` was executing, causing `BT_FindStimulus(0x10000)` to return `nullptr` and crash the host deterministically on simultaneous clicks in either click order. In addition, `host_is_socializing_with()` only checked `avatar + 0xB74` instead of native BT state (`0x941BD4BF` `SocialResponse`, `0x341BD4BE` `SocialPropose`, and `0x14FCF96E` creature social session across the target and its herd-mates), and `host_pre_engage` did not check rival guest `g_pre_holds`.

## Fix
- `mods/coop/social.cpp`: removed synchronous `BT_ClearStimulus` inside `h_Post`; instead queue deferred stimulus clears + host avatar `SetTarget(nullptr)` in `g_deferred_social_clears` and drain them safely in `host_prompt_tick` outside the native BT tick.
- `mods/coop/social.cpp`: upgraded `host_is_socializing_with()` to inspect native BT nodes (`0x941BD4BF`, `0x341BD4BE`, `0x14FCF96E`) on the leader and herd-mates, and added rival guest `g_pre_holds` conflict detection in `host_pre_engage`.
- No `coop.fix` toggle needed (crash guard in hook dispatch; `no-fail-run` below).

## Verification
- no-fail-run: crash mechanism verified directly in GOG 2024 `SporeApp.exe` disassembly (`0x00D9C284..0x00D9C2A1` dereferencing `BT_FindStimulus` after synchronous clear in `h_Post`), with no intentional crash switch.
- PASS `make test` (`unit-net`, `unit-lab`, `unit-cpp`, `unit-lint`, `unit-tools`, `unit-symbols`, `unit-verdict`, `test-asan`, `test-tsan`, `unit-fuzz`) and `tools/tests/binary_truth_check.py`.
- PASS live `SPORE-lab` Creature social tests `guest_befriend_creature` (250 s) and `puppet_after_social` (101 s) in `out/lab/20261220-181848` (0 host/guest faults).

## History
- 2026-12-20: opened from Discord #general report and GOG 2024 disassembly.
- 2026-12-20: fixed in `aa0b934b` and verified with `make test` and live `SPORE-lab` runs (`out/lab/20261220-181848`).
- 2026-12-20: released in 0.8.9.1.
