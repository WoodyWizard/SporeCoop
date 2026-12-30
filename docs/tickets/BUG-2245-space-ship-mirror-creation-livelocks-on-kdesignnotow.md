---
id: BUG-2245
title: Space ship mirror creation livelocks for 50+ seconds on kDesignNotOwn retry cooldown
status: fixed
kind: bug
stage: Civ, Space
reported: 2026-12-30
source: Full nightly live lab sweep (20261230-050716 space_shots, 20261230-121401 space_save_strip/content_space)
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: 2a564b6b
tests: tests/species_tests.cpp, space_shots, space_save_strip, content_space
switch: none (design lookup retry non-blocking invariant; creations.host_designs still governs custom design sync)
signature: "design_waits="
docs:
related: BUG-0647, BUG-1745
---

## Report
When a guest in Space asks the host for a ship design that the host answers with `kDesignNotOwn` (such as a base-game premade resolved in `slot_cache`/`EditorSaves` on the guest or an uninstalled pack ship), the guest stalls mirror creation and content-pack fallback checks for 50+ seconds (`created=0`, `content_checked=0`, `sync-check` missing ship mirrors).

## Root cause
Two guards interacted destructively in `mods/coop/creations.cpp`:
1. On the host, `serve_design()` stamped `g_design_sent[guest][dk] = now` (`kDesignResendCooldown = 25.0 s`) even when replying with a tiny 16-byte `kDesignNotOwn`.
2. On the guest, receiving `kDesignNotOwn` for any design where local `is_base_game_package(loc)` was false set `d.not_own_until = now + 15.0` and kept `*pending = true` in `host_design()` until `not_own_tries >= 3`. Because the host dropped the t+15 s and t+20 s retries under its 25 s cooldown, reaching 3 replies took 50+ seconds while callers waited on `*pending == true`.

## Fix
- Extracted `HostDesignRetryState`, `step_host_design_lookup()`, `note_design_not_own()`, and `host_design_reply_uses_resend_cooldown()` in `mods/coop/creations.h` and wired `mods/coop/creations.cpp` to use them.
- Reserved the host 25 s `kDesignResendCooldown` strictly for heavy `kOwnDesign` bundle sends, not `kDesignNotOwn` replies.
- Stopped setting `*pending = true` during `UseRawCooldown` (`now < d.not_own_until`), so mirrors and `ensure_model()` content-pack fallbacks spawn immediately while background retries after 15 s still upgrade to `d.ours` if the host later registers a custom design.
- Added unit tests in `tests/species_tests.cpp` (`test_bug2245_host_design_not_own_no_livelock`).

## Verification
- Pre-fix live FAIL: `out/lab/20261230-050716/space_shots.log` (`design_waits=1478, created=0`), `out/lab/20261230-121401/space_save_strip.log` (`s1 missing`), `out/lab/20261230-121401/content_space.log` (`mirrors=2 created=0 content_checked=0`).
- Post-fix unit PASS: `build/host/asan-ubsan/species_tests` (`species_tests: all passed`).
- Post-fix live Wine PASS: `out/lab/20261230-151838` (`space_shots` OK 179 s, `space_save_strip` OK 122 s, `content_space` OK 63 s; 0 faults, 0 unallowed gates).

## History
- 2026-12-30: Discovered during full 1,270-test nightly sweep (`space_shots`, `space_save_strip`, `content_space`).
- 2026-12-30: Fixed in `2a564b6b` and verified live in `out/lab/20261230-151838`.
- 2026-12-30: released in 0.8.16.
