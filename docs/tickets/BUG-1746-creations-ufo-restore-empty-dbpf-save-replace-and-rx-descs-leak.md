---
id: BUG-1746
title: "Creations: Dead Space Together UFO Restore on Session End, Empty 0-Record DBPF Registration, Save & Replace Stale Caches, and Leaked/Uncapped g_rx_descs"
status: open
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related: BUG-0055, BUG-0344, BUG-0725, BUG-0996
---

## Report
Independent source verification confirmed 2 multi-part bugs in `mods/coop/creations.cpp`:
1. **[MEDIUM] `mods/coop/creations.cpp:4695-4705` (`CN-17`):** In `creations::on_session_end()`, restoring a Space Together guest's original `cEmpire::mUFOKey` (for non-`0x7C` alias UFOs) is gated on `bool guest_together = C.sess && C.sess->role() == net::Role::Client && !spaceext::rivals() && !spacerivals::active();`. Every single path that invokes `kSessionEnd` hooks (`session_glue.cpp:1604`, `session_glue.cpp:1649`, `coop.cpp:2770`, and `Session::handle_packet`/`Session::update` before `cb.disconnected`) calls `g_sess.leave()` FIRST, resetting `role_` to `net::Role::None` (`session.cpp:283`). Consequently, `guest_together` is ALWAYS `false`, leaving the session's alternate UFO permanently baked into the guest's `cEmpire::mUFOKey` after leaving.
2. **[MEDIUM] `mods/coop/creations.cpp:735, 958-960, 1966-1993, 3151-3175, 3316-3329, 4292-4297, 4631-4717, 5045-5055` (`CN-18`):**
   - **Empty 0-record DBPF written and registered (L3316-3329, L5045-5055):** Both `apply_own_design()` and `line_register()` filter `b.recs` into `recs` and call `package_for(path, recs, ...)` without checking `if (recs.empty())`. Verified in `package_for()` (L1966-1993): it does NOT reject empty `recs`, instead writing a 0-record DBPF to disk, registering it with Spore's resource manager, and returning a non-null `db` handle as if the creation succeeded.
   - **Save & Replace stale caches (L4292-4297, L3151-3175):** When Host replaces an existing creation instance in the editor (`hash_changed` at L4292), `g_own_sent` is never invalidated for `a.instance`, blocking re-sync through `host_species_out()` / `world_species_out()` / `serve_species()`. On the guest side in `apply_own_species()` (L3151-3175), when a new content hash `ours2 != it->second` (`ours1`) arrives for the same `b.key.instance`, L3168 skips updating `g_species_db[b.key.instance]` because `g_species_db.count(b.key.instance)` is already true, and L3174-3175 leaves the stale `g_unmap[ours1]` mapping orphaned.
   - **`g_rx_descs` cross-session leak and uncapped per-entry size (L735, L958-960, L4631-4717):** `g_rx_descs` is never cleared in `creations::on_session_end()`, leaking peer-supplied part descriptions for the entire process lifetime. At L958-959, `take_part_descs()` bounds entry count (`< 4096`) but never caps `it->data.size()` (sender caps at `16384` bytes at L934, whereas receiver accepts multi-megabyte part prop blobs).

## Root cause
Session-end UFO cleanup queried post-teardown `C.sess->role()` instead of a flag captured at apply time; `package_for()` and its filtering callers lacked an empty-record guard; Save & Replace did not invalidate host/guest remap caches; and `g_rx_descs` missed both teardown cleanup and per-record size validation.

## Fix
- Record a `static bool g_ufo_guest_together = false;` flag when a Space Together guest applies a UFO override (resetting it in `on_session_end()` after restoring `cEmpire::mUFOKey`), and check `if (remapped || g_ufo_guest_together)` instead of `C.sess->role()`.
- Reject `recs.empty()` in `package_for()` (returning `nullptr`) as well as before calling `package_for()` in `apply_own_design()` and `line_register()`.
- On Host Save & Replace (`creations.cpp:4292`), erase `a.instance` from every peer's `g_own_sent` set; in Guest `apply_own_species()`, erase old `g_unmap[it->second]` when `ours` changes and replace/drop the old `g_species_db[b.key.instance]` package if present.
- Clear `g_rx_descs` in `creations::on_session_end()` and enforce `it->data.size() <= 16384` (plus a total byte cap, e.g. `4 MiB`) in `take_part_descs()` at L958.

## Verification
- Unit tests in `tests/core_tests.cpp` covering empty-record DBPF rejection, `g_rx_descs` size cap and session-end clear, and Save & Replace remap/unmap update.
- Live SPORE-lab check of Space Together guest F9 UFO swap + clean leave verifying original `cEmpire::mUFOKey` is restored.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
