---
id: BUG-2172
title: Two unchanged Adventure invitations repeatedly replace each other in the F9 lobby
status: open
kind: bug
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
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
Open. Keep active offers per source. Preserve the displayed target while its source is unchanged and offer a
deliberate way to switch when multiple missions are available. Announce actual changes once. Keep validating a
queued selection against its source, mission and current session on launch and still cancel withdrawn offers.

## Verification
An isolated check encoded and decoded five Presence updates at five-second intervals per guest. Two guests
announced different stable missions two seconds apart. Production host_relay_guest_invite,
host_set_local_invite, host_invite and feed_kind gave alternating titles ABABABABAB, ten notification requests
and eviction of a previous feed entry. A queued click for B just before A refreshed failed
DeferredAdventureJoin::take while B remained in the offer map. A single guest or two guests announcing the same
mission generated one notice, kept the earlier message and allowed the click. The session and local availability
were simulated. No actual UI drawing, notification throttling or callback timing was measured.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
