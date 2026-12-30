---
id: BUG-2178
title: An elected guest Run Leader cannot send scenario NPC effects, sneak or sprint changes
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-run
commits: ebea177d
tests: tests/adventure_tests.cpp, tests/npc_tests.cpp
signature:
docs:
related: BUG-1670, BUG-1740
---

## Report
Have guests 1 and 2 enter a shared Galactic Adventure while host 0 remains outside.
Guest 1 wins the election. Its scenario NPC starts a keyed effect, sneaks or sprints.
No mirror update for any of the three events leaves the elected leader, so follower 2
can miss the effect or the stealth and sprint transition. This concerns NPC mirror
events only, independent of the separate ability event protocol.

## Root cause
mods/coop/mirror_fx.cpp:9-10,61-69 uses Run Leader ownership for scenario actors.
The three actual sender callbacks at 285-311 and 331-365 also require the session host.
When guest 1 leads, nobody satisfies both conditions. The receiver at 369 only accepts
slot 0 on clients and net/messages.def:188 declares a host-only route. The checks in
tests/npc_tests.cpp:70-80 exercise can_send and can_apply in isolation. They miss
the extra gates above. See mods/coop/adventure.cpp:669-688,6275-6307 for the election
and actor lookup.

## Fix
Added `ext::K_MIRROR_FX` (22) and `ext::ScenarioMirrorFx` in `mods/coop/adventure_logic.h` along with one-way
cross-module bridge helpers (`adventure::fx_set_recv`, `fx_broadcast`, `fx_accept_from`, `fx_run_id`,
`fx_mission`) implemented in `mods/coop/adventure.cpp` (registered from `mirror_fx::init()` to preserve acyclic
dependencies). Updated `mods/coop/mirror_fx.cpp` (`can_send_in_mode`, `can_receive_scenario_relay`,
`can_receive_legacy_mirror_fx`, `send`, `on_creature_effect`, `h_Voice`, `h_Sprint`, `on_scenario_message`,
`tick_live`) so `S_ADV` scenario NPC effects, sneak, and sprint are sent by the elected Run Leader (Host or
Guest) over mission-scoped `MSG_ADVENTURE` `ext::K_MIRROR_FX` / `ext::K_RELAY` and delivered to mission
followers including Host on entry, while rejecting non-leaders, departed peers, stale runs, and self-echo.
Tracked received active `S_ADV` keyed effects on followers (`g_adv_rx_keys`) and migrated them on same-mission
promotion in `sync_adv_run()` so active effects stop cleanly once after handoff without duplicates. Ordinary
Creature (`S_NPC`) and Tribe (`S_MEMBER`) `MSG_MIRROR_FX` host-only ownership and `net/messages.def` remain
unchanged (with legacy host-leader `S_ADV` reception kept compatible).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adventure_tests.cpp`, `tests/npc_tests.cpp`) and a 3-peer production `mirror_fx.cpp` probe covering host-outside, host-entry, active-effect handoff, departure, self-echo, and Creature host-only control; live Wine lab (`adventure_duo`, `adventure_enemies`) queued for integration pass.
switch: mirror.fx (existing COOP_FIX switch gates both legacy MSG_MIRROR_FX and scenario K_MIRROR_FX relay)
- Pre-fix FAIL (production `mods/coop/mirror_fx.cpp` probe `leader_fx.py`): `leader=0 sends effect=1 sneak=1 sprint=1`, `leader=1 sends effect=0 sneak=0 sprint=0` (elected guest leader sent zero updates of all three kinds).
- Post-fix PASS (`ebea177d`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` `test_bug2178_guest_leader_scenario_mirror_fx`, `build/host/asan-ubsan/npc_tests`, and 3-peer production `mirror_fx.cpp` probe): with Host 0 outside and Guests 1 and 2 inside, elected Guest 1 starts and stops keyed effect, sneak, and sprint -> Follower 2 observes all 6 transitions with zero self-echo and zero outside-Host delivery; when Host 0 enters as follower, both Follower 2 and Host 0 observe all starts and stops; on Guest 1 departure and handoff with an active keyed effect, departed Guest 1 sends nothing and promoted leader relays the inherited stop exactly once with zero duplicate on subsequent frames; Creature/Tribe `MSG_MIRROR_FX` stays strictly Host-only (`probe_2178: ALL OK`, `adventure_tests: ALL OK`, `npc tests: all passed`).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `wire_tests`, `wire_golden_tests`, `validate_tests`, `msg_manifest.py check/--self-test`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py --forbid adventure.cpp:mirror_fx.cpp` (`PASS forbid adventure.cpp -> mirror_fx.cpp: absent`, `net_out_edges=0`).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in ebea177d on fix/l4b-run; verified with ASan+UBSan unit tests, 3-peer production mirror_fx.cpp probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
