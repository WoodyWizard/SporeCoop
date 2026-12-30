---
id: BUG-2163
title: Reclaiming a governor role on reconnect restarts the cooldown only on the guest
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Local systems review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1989, BUG-1817
---

## Report
On a Civ Together host a guest first chooses military at t=100, then rejoins and reclaims military at t=200. At
t=221 the host is ready to accept a change. The guest still shows 99 seconds remaining and refuses to send the
new request.

## Root cause
mods/coop/role_logic.h:45-58,146-177 lets the host restore the previous window for a returning identity. The
client resets its tracker on a new session in session_glue.cpp:2185-2191. Reclaiming the previous role starts a
fresh local window. The lobby reply (net/lobby.h:25-42, session_glue.cpp:1960-1969) confirms the role but
carries no elapsed time. The local check in set_role at 2345-2357 prevents even a direct request, and
coop_ui.cpp:2586-2590 disables both arrows.

## Fix
Open. Synchronize the remaining interval or make the host authoritative when a returning client has no valid
timer. Preserve cooldown enforcement for actual switches and stable player IDs. Avoid comparing absolute clocks
across machines.

## Verification
An isolated C++ fixture used independent host and guest trackers, extracted set_role, send_lobby,
handle_role_change, handle_lobby_message, the production codec and F9 cycling expression. A copy of the host
tracker accepted economic at 221, but the guest sent nothing and stayed military. Without reconnect both
remaining times were zero and the request succeeded. No live network or rendered UI was involved.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
