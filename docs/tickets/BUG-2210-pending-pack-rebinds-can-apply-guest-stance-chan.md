---
id: BUG-2210
title: Pending pack rebinds can apply guest stance changes to a recycled creature
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-exit
commits: f94ac165
tests: tests/npc_tests.cpp
switch: none (unconditional live-serial identity check on pending pack rebind and flock lookups)
signature:
docs:
related: BUG-1560, BUG-1657, BUG-1770, BUG-1827
---

## Report
During an editor-related species change a guest pack member can be waiting
for a replacement network id. If another living creature occupies the saved
address before reconciliation, a guest sneak or sprint change can be applied
to the unrelated creature.

## Root cause
mods/coop/npc.cpp:3380-3400 stores the serial with the pending rebind.
The stance loop at 1782-1812 only checks the pending owner, address listing
and death flag. The adjacent flock loop and guest_pack_creatures at 1718-1721
also compare serials. The pack command loop at 1914-1917 repeats the omission.
posse_reconcile at 2293-2316,5714 eventually prunes stale records, but
coop_state.h:33-42 receives player states before world ticks, and
session_glue.cpp:2127 calls on_player_state at receive time.

## Fix
Added shared live-serial helpers (`npc_logic::OwnedPackRef`, `owned_pack_ref_live`, `resolve_owned_pack_owner`,
`for_each_guest_pack_target`, and `try_rebind_pack_member`) in `mods/coop/npc_logic.h` and unified
`g_pack_rebind` and `g_flock_members` under `OwnedPackRef` in `mods/coop/npc.cpp`. Every guest pack stance
update (`set_guest_pack_stance`), pack command relay (`relay_guest_pack_cmd`), owner lookup
(`rebind_owner_of`, `flock_owner_of`, `pack_owner_of_creature`, `is_guest_pack_creature`,
`rivals_creature_owner_host`, `ai_target`, `h_UiAddPosse`, `h_CreatureReturnSM`, `retire_pooled`,
`posse_reconcile`, `guest_pack_creatures`, `pack_count_of`, `pack_species_of`), and rebind completion
(`host_pack_try_rebind`) now validates non-zero saved serial, listing, and liveness immediately before acting.
Recycled creature addresses with a changed serial receive no stances, commands, or guest pack ownership,
while genuine same-serial rebinds continue to succeed.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/npc_tests.cpp`); live Wine lab (`guest_pack_recruit`, `pack_editor_cap`) queued for integration pass.
switch: none (unconditional live-serial identity check on pending pack rebind and flock lookups)
- Pre-fix probe (`out/review-main-c4c41e0d/modules/actors/rebind_stance.py` on `12881d1b`): `rebind saved=11 current=12 sneak_calls=1` vs `flock saved=11 current=12 sneak_calls=0`.
- Pre-fix FAIL (`build/host/asan-ubsan/npc_tests` under ASan+UBSan): 5 FAILED in `pending pack rebind live serial (BUG-2210)` when recycling the address from serial 11 to serial 12 (target dispatch, owner queries, dead/zero-serial exclusion), while same-serial rebind and flock controls passed.
- Post-fix PASS (`f94ac165`, `build/host/asan-ubsan/npc_tests` under ASan+UBSan): `npc tests: all passed`, verifying zero stance/command targets and `kNoOwner` on changed serial 12, `StaleMismatch` without removing the replacement on rebind, and normal same-serial (11) stance/command/owner lookup and rebind success.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-29: Fixed in `f94ac165` on `fix/l4b-exit` and verified with ASan+UBSan unit tests (`tests/npc_tests.cpp`).
- 2026-12-30: released in 0.8.16.
