---
id: BUG-2172
title: Two unchanged Adventure invitations repeatedly replace each other in the F9 lobby
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-lobby
commits: e424155e
tests: tests/adventure_tests.cpp (test_bug2172_multi_source_adventure_invites), tests/ui_input_tests.cpp
signature:
docs:
related: BUG-1697, BUG-1741, BUG-1789
---

## Report
Leave the host at the Galaxy Menu while two connected guests run separate Adventures. Their unchanging
invitations alternate on F9 and repeatedly append notices to the host feed. A queued Join action can be
cancelled when the other invitation refreshes even though the chosen mission remains available.

## Root cause
In adventure.cpp:6798-6812 guests resend presence every five seconds. host_relay_guest_invite (5508-5532)
unconditionally replaces each stored offer and forwards it. host_set_local_invite (1486-1512) compares only
against the single currently displayed offer, clears the queued click on each target change and requests a new
notice. host_invite (6586-6596) exposes that single offer. The feed in coop.cpp:174-183 retains eight messages,
so repeated invitations can displace unrelated history.

## Fix
Replaced single-slot invitation overwrite with a per-source invitation book (`adventure::InviteBook`) and
source-validated deferred launch in `mods/coop/adventure_logic.h`, `mods/coop/adventure.h`,
`mods/coop/adventure.cpp`, and `mods/coop/coop_ui.cpp`:

- Added `adventure::InviteOffer`, `InviteUpdate`, and `InviteBook` in `mods/coop/adventure_logic.h` keyed by
  source peer (`std::map<uint8_t, InviteOffer>`). Unchanged repeats return `offer_changed=false`,
  `should_announce=false`, `selection_changed=false`; new or changed offers announce once (deduplicating
  identical active missions across sources) without replacing the current stable selection.
- Added `InviteBook::select()`, `cycle()`, and `offer_for_peer()`, plus `DeferredAdventureJoin::queue_offer()` /
  `take_offer()` validating queued launches against source peer, raw key, mission key, session generation,
  connection state, and active selection/withdrawal.
- Updated `mods/coop/adventure.cpp` (`host_relay_guest_invite`, `handle_host_adv`, `send_invite_to`,
  `on_player_leave`, `join_host_adventure`, `SESSION_STATE("adventure.invite")`) to track per-peer relayed
  `K_HOST_ADV` state so 3rd guests are not spammed on unchanged 5 s Presence heartbeats, and added
  `host_invites()`, `select_host_invite()`, `cycle_host_invite()`, and `coop.adventure invite` console support.
- Wired `D.share_more` ("v" dropdown next to "Join Adventure") in `mods/coop/coop_ui.cpp` when multiple offers
  are active, binding `D.share_btn` and dropdown items in `LockedClickController` to the selected offer identity.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/adventure_tests.cpp` (`test_bug2172_multi_source_adventure_invites`) using wire-encoded/decoded `ext::Presence`, production `InviteBook`, and `DeferredAdventureJoin`; live Wine lab (`adventure_duo`) deferred to integration pass.
switch: adventure.quick_join (existing BUG-1607 / BUG-1789 switch gates Quick Play adventure invitation tracking and F9 join flow)
- Pre-fix FAIL (ASan+UBSan `adventure_tests` before production fix): 3 failures in `test_bug2172_multi_source_adventure_invites` (`shown == "AAAAAAAAAA"`, `s.notices == 2`, `s.join.take(tok, 3, true, s.displayed)`).
- Post-fix PASS (ASan+UBSan): `adventure_tests` ALL OK, `ui_input_tests` PASS (0 failures); Windows cross-compile `make -j$(nproc)` clean with `-Werror`.
- Adjacent controls verified: two unchanged offers repeated 5 times stay pinned to `"AAAAAAAAAA"` with 2 notices and retain prior feed messages; two guests announcing the same mission emit 1 notice; mission change B -> C announces once and cancels stale queued B; deliberate `select()` / `cycle()` switches selection cleanly; withdrawing the queued source cancels the queued launch even when another source offers the same mission, while advancing to the remaining valid mission so it can launch; session generation change and disconnect reject stale queued tokens.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
- 2026-12-30: Fixed in `e424155e` on `fix/l5b-lobby`; verified with ASan+UBSan unit tests and clean Windows cross-build.
- 2026-12-30: released in 0.8.16.
