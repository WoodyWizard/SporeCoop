---
id: BUG-1705
title: "Cell wire safety: MSG_CELL_MATE Epic NULL-deref crash, MSG_CELL_EAT food dupe/drain, PvP cap/cooldown bypass, and KO validation"
status: fixed
kind: crash
stage: Cell
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b, 74d67ba3
tests: make test, rivals_cell
switch:
signature:
docs:
related: BUG-1649, BUG-1656, BUG-1674, BUG-1685, BUG-1686, BUG-1702
---

## Report
1. **[CRITICAL - REMOTE CRASH] `CELL-01` (`mods/coop/cellsync_mate.cpp:182-223`, `mate_in` kind 3):** Host dispatches untrusted Guest `sub_kind`, `hidx`, `part_a`, `part_b`, `hit_pos[3]`, `normal[3]` directly to `a_SpikeBud` (`0x00E777A0`), `a_EpicWeakPart` (`0x00E732D0`), or `a_SpecialGrab` (`0x00E73140`) checking only that `vic` is a live non-player non-mate cell. Verified via `objdump` on `SporeApp.exe`: `0x00E732D0` calls `0x00E730D0` -> `0x00E72FB0` / `0x00E72E70` -> `0x00E69F90(vic, part_b)` and unconditionally executes `cmp BYTE PTR [eax], 0x1` (`0x00E72E85`, `0x00E72FC5`). Disassembly of `0x00E69F90..0x00E6A044` proves it returns `NULL` unless `vic+0x108 == GetSpecialRes(0x14)` with `part_b in {6,7}` or `vic+0x108 == GetSpecialRes(0x18)` with `part_b in {8..13}`. One packet with any other cell or `part_b` causes an immediate Host `0xC0000005` reading `[0x00000000]`. Likewise, `Cell_SpikeBud` (`0x00E777A0`) calls `0x00E4CBF0(vic+0x108, &holder)` at `0x00E777CD` and immediately reads `mov ebx, [eax+0xcc]` (`0x00E777D2`) with no NULL check while `mate_in` never verifies `F<void*>(vic, kRes) != nullptr` or clamps `hit_pos * k`.
2. **[HIGH - FOOD DUPE / DRAIN / EXPLOIT] `CELL-02` (`mods/coop/cellsync.cpp:1909-1980, 2005-2021`, `MSG_CELL_EAT` / `MSG_CELL_FOOD`):**
   - `ACT_SHRINK` (`:1931-1936`) ignores the `bool` return value of `shrink_plant(c, arg)`. Concurrent bites on a multi-level plant (or spammed `ACT_SHRINK` packets) award duplicate `o_AddFood(food, plant)` in Together and skip `rivals_on_late_food()` in Rivals even when `shrink_plant` refused the shrink.
   - `ACT_GONE` (`:1958, 1966-1972`) bypasses `guest_knocked_out(from)` (`kind != ACT_GONE`) and calls `o_Destroy(idx, arg & 1, 0.f, 0)` checking only `if (c)` without `alive` or edible/non-epic checks.
   - Both `MSG_CELL_EAT` (`:1919`: `food <= -1000 || food >= 1000`) and `MSG_CELL_FOOD` (`:2009`: `f.amount > -1000 && f.amount < 1000`) accept negative values down to `-999`, allowing a Guest to drain the party's food bar to 0.
3. **[HIGH - PVP BYPASS] `CELL-03` (`mods/coop/cellsync.cpp:1771-1808`, `mods/coop/cell_rivals.cpp:685-712`):** `kPvpCooldown` (`0.45 s`) is only enforced on senders (`cellsync_combat.cpp:295`, `cell_rivals.cpp:522`), never on Host in `SK_PVP_HIT` or `MSG_CELL_HIT`, allowing single-frame multi-packet one-shots. Additionally, `MSG_CELL_HIT` (`cellsync.cpp:1778-1807`) accepts `decode_pvp_target` while `rivals_active()` is true, bypassing `cell_rivals_logic::kMaxPvpHitDmg` (`10`) and routing through `hurt_avatar()` instead of `apply_rivals_pvp_damage()` (skipping meat drops and kill credit).
4. **[MEDIUM - RAW POINTER / WIRE VALIDATION] `CELL-07` (`mods/coop/cellsync.cpp:1756-1770, 2169-2187`):** `draw_overlay()` passes raw `(uint8_t*)p.cell` directly to `draw_ko()` (`:2185`) without verifying `modes::cell_is_puppet(p.cell)` / `puppet_cell(p.id)`, risking a dangling read during level rebuilds. `MSG_CELL_KO` (`:1756-1770`) lacks `state <= KO_RESPAWNED`, `id < net::kMaxPlayers` (on Guest), and `!rivals_active()` checks.

## Root cause
Post-v0.8.7 Cell wire handlers (`MSG_CELL_MATE` kind 3, `ACT_SHRINK`, Cell Rivals PvP, `MSG_CELL_KO`) trusted peer-supplied indices/enums/magnitudes without validating native engine preconditions or Host-authoritative rate/mode invariants.

## Fix
- In `cellsync_mate.cpp` `mate_in` kind 3: before `a_EpicWeakPart`, validate `vic+kRes` matches `GetSpecialRes(0x14)` with `part_b in {6,7}` or `GetSpecialRes(0x18)` with `part_b in {8..13}` (or call `0x00E69F90(vic, part_b)` and abort if NULL); before `a_SpikeBud`, verify `F<void*>(vic, kRes) != nullptr` and `GetData` returns non-null with `[res+0xCC] != 0`; clamp `|hit_pos[i]| < 1e5f` and normalize `normal`.
- In `cellsync.cpp` `MSG_CELL_EAT`/`MSG_CELL_FOOD`: gate `ACT_GONE` and `ACT_SHRINK` on `!guest_knocked_out(from)`; require `bool shrunk = is_plant && shrink_plant(c, arg)` before awarding `ACT_SHRINK` food (running late-food rollback if `!shrunk`); require `alive` and edible/non-epic target on `ACT_GONE`; reject `food <= 0 || food >= 1000` on Guest-to-Host food packets.
- In `cellsync.cpp:1775-1807` and `cell_rivals.cpp:685-712`: reject `decode_pvp_target` on `MSG_CELL_HIT` when `rivals_active()` is true, cap `MSG_CELL_HIT` FF damage (`<= 10`), and enforce per-`(from, target)` `kPvpCooldown` on Host.
- In `cellsync.cpp`: resolve `puppet_cell(p.id)` in `draw_overlay()` (skipping when `rivals_active()`), and validate `!rivals_active()`, `state <= KO_RESPAWNED`, and `id < net::kMaxPlayers` in `MSG_CELL_KO`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_cell (20261210-200837), 0 faults).
- Unit tests in `tests/cell_tests.cpp`, `tests/cell_rivals_tests.cpp`, and `tests/fuzz_decoders.cpp` covering invalid `part_b`/`vic`, duplicate `ACT_SHRINK`, negative `MSG_CELL_EAT`/`MSG_CELL_FOOD`, Host PvP cooldown/Rivals bypass, and invalid `MSG_CELL_KO`.
- SPORE-lab: `cell`, `rivals_cell`, `cell_ko`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
