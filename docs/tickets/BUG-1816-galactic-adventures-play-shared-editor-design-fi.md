---
id: BUG-1816
title: "Galactic Adventures Play & Shared Editor design: finite lives & symmetric Leader rescue, party_difficulty parity, per-captain pickups, conflict-safe Editor blobs, Undo, permissions & leases"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-18, GD-44, GD-49, GD-50, GD-63, GD-64)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53
tests: make test, adventure_shared, adventure_enemies, adv_editor
signature:
docs:
related:
---

## Report
Six Galactic Adventures Play and Shared Editor design flaws audited on v0.8.8.1:
1. GD-18: GA Play had infinite instant revives, no immobile downed state or revive cooldown, and asymmetric Run Leader rescue.
2. GD-44: party_difficulty scaled asymmetrically across Host/Guest Leaders and Followers.
3. GD-63: MedKit/EnergyKit pickups lacked per-captain tracking, Ally Heal lacked range cap, guests could alter speed/pause, Quick Join shared keys, and act-jumps scattered players.
4. GD-49: Shared Editor BLOB_RESOURCE/BLOB_TERRAFORM updates overwrote concurrent edits and disrupted active drags.
5. GD-50: Stale native Undo corrupted shared edits, OP_DELETE_ACT Undo lost data, non-leaders could delete acts or change captain, and selection leases were uncapped.
6. GD-64: Test Play was ungated, guests got no local-backup Save notice, and selection leases hard-locked peers.

## Root cause
Verified across mods/coop/adventure*.{h,cpp}, mods/coop/adv_editor*.{h,cpp}, and mods/coop/party_difficulty.cpp.

## Fix
Implemented all six Galactic Adventures Play & Shared Editor fixes:
- GD-18: 4 shared lives, immobile downed state, 45 s revive CD, 50% revive HP, and symmetric Run Leader rescue.
- GD-44: Symmetric party_difficulty scaling across Host/Guest Leaders and Followers.
- GD-63: Per-captain MedKit/EnergyKit pickups, 35 m Ally Heal cap, Leader-only speed/pause, Quick Join own captain key, and act-jump gather.
- GD-49: Conflict-safe BLOB_RESOURCE/BLOB_TERRAFORM application with drag-defer queue.
- GD-50: Stale native Undo guard, lossless OP_DELETE_ACT Undo, Leader-only OP_DELETE_ACT/OP_SET_CAPTAIN, and 16-lease cap with Leader preempt.
- GD-64: Leader-gated Test Play, Guest local-backup Save notice, and soft selection leases.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-18, GD-44, GD-49, GD-50, GD-63, GD-64) verified via tests/adventure_tests.cpp and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab adventure_shared, adventure_enemies, adv_editor (out/lab/20261211-193500), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
