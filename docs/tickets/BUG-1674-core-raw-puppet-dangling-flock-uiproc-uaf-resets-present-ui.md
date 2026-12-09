---
id: BUG-1674
title: "Core & Lifetime: unvalidated raw puppet_of(), dangling drama mpAvatar, uiproc UAF, missing kWorldChange resets, and Present-thread UI calls"
status: open
kind: crash
stage: All
reported: 2026-12-09
source: Cluster A & D expansion audit of object-lifetime tickets (BUG-0426, BUG-0427, BUG-1059, BUG-1501, BUG-1567)
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-0426, BUG-0427, BUG-1059, BUG-1501, BUG-1567
---

## Report
Cluster A and D expansion of object-lifetime and Present-thread rules found 7 unfixed sibling defects:
1. **Unvalidated raw `puppet_of()` dereferenced across frames (`BUG-1501` siblings):** `mods/coop/coop.cpp:2906, 3114` bind raw `it->second.puppet` for `creature_hp` and `social`. `social.cpp:1191, 1422, 1463, 1496`, `creature_hp.cpp:348, 511-525, 576, 624, 882` (writes `nullptr` to `p + 0xE84`!), and `npc.cpp:4074, 5747` dereference raw pointers without `creature_puppet_live(id)` / `creature_listed(p)`.
2. **Dangling `g_flock_event` / `g_flock_puppet` written to `mpAvatar` + 3-4p single-slot overwrite (`mods/coop/drama.cpp:168-174, 301-318, 428-440`):** Never cleared on `WORLD_STATE` / `SESSION_STATE` / `PLAYER_STATE`, validates with raw `object_alive(pup)` before writing `av = pup`, and a second Guest casting Summon Flock overwrites the single scalar slot.
3. **Unlocked UAF write in `sporekit/uiproc.cpp:65-69`:** `ui_winproc_disable(void* proc)` writes `((UiProc*)proc)->fn = nullptr` without locking `g_mu` or checking whether `proc` is still in `g_procs`.
4. **Cross-frame `object_alive(t)` before noun-list check (`mods/coop/wsync.cpp:393-399`):** `goal_task` dereferences `t` in `object_alive(t)` before verifying `t` is in `npc_tribes()`.
5. **Missing lifecycle resets (`kWorldChange` / `kPlayerLeave`):** `squadron.cpp:1713` (no `kWorldChange`), `creature_hp.cpp:67, 283` (no `WORLD_STATE`/`SESSION_STATE`), `social.cpp:2042` (no `kWorldChange`), `player_rules.cpp:257, 784` (zero lifecycle hooks; slot-reuse calls `o_Release` on prior player's object), `vote.cpp:86` (`g_switch_passed_at`/`g_switch_go`/`g_end_go` unreset in `vote_end()`), `tribe.cpp:4346, 4481` (`g_cons_cd`/`g_cons_active[8]` lack `PLAYER_STATE` cleanup).
6. **UI functions called directly inside D3D9 `Present` (`SK_EV_FRAME`):** `npc.cpp:814-815, 1158-1172` (`AddPosseMember`/`RemovePosseMember`), `tribe_rivals.cpp:287-288, 1392-1400, 1411, 1449` (`UnlockToolNotify` & `MinimapRebuild`), and `tribe_species.cpp:152` (`TribeToolUI_AttachTool`).

## Root cause
- Raw `void*` pointers stored across frames without `LiveRef`/list validation, missing `kWorldChange`/`kPlayerLeave` hooks, and missing `H->run_outside_frame` deferral for UTFWin UI mutations.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Cluster A and D object-lifetime expansion audits.
