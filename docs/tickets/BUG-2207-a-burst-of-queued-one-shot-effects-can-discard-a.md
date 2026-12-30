---
id: BUG-2207
title: A burst of queued one-shot effects can discard an avatar stop before relay
status: open
kind: desync
stage: Creature, Adventure
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1252, BUG-1516, BUG-2205
---

## Report
A single keyed avatar effect is active on a partner. A burst of hit effects
fills the shared ring before the next frame. The only stop for the active
effect is discarded, so the partner can keep showing a loop after the sender
stopped it. This can occur with just one outstanding key.

## Root cause
mods/coop/effects.cpp:472-515 uses a 256-slot ring with one reserved slot.
The on_hit_effect callback at 968-978 and on_local_effect at 539-548 share it.
The latter ignores a failed q_push for stops. The rate limiter's stop exemption
at 1047-1059 runs only after successful insertion and dequeue at 1661-1673.
Draining the other entries cannot recover the lost event.

## Fix
Open. Protect stop events at admission, for example with bounded stop storage
coalesced by creature identity, pool and key. Preserve order across stop and
restart, handle queued world references correctly, and avoid allocation in
the callbacks. Test this separately from the sent-key limit.

## Verification
Ran the production local and hit callbacks, ring operations, process_local
and limiter with a fixed avatar and a wire counter. After a single relayed
pool-1 start, 254 queued hit callbacks allowed its stop through. With 255 hits,
the result was one queue drop and zero stop packets. No rate drops occurred.
The fixture discarded unrelated hit payloads only after dequeue. This checks
sender behavior under synthetic pressure. Live burst size and visible effect
duration are unverified.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
