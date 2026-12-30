---
id: BUG-2226
title: Guest DNA wallets cross save slots when the next campaign has no wallet for that player
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bind
commits: 8b5a6651
tests: tests/dna_tests.cpp
switch: creature.own_dna_store
signature:
docs:
related: BUG-1291, BUG-1850, BUG-2127, BUG-2134
---

## Report
Two different slots with the same planet name can reuse a guest's Creature wallet and Cell spent count. If
the second slot has no entry for this guest it can receive the first slot's data on the next save, even
before another purchase.

## Root cause
mods/coop/dna.cpp:634-675 keeps every wallet missing on the newly opened store and writes all stable entries
back. It compares the open serial but never checks whether the previous slot matches. The wallet checks at
dna_own.h:172-187,198-208 use only the place ID. For these stages modes.cpp:2165-2166,2257-2268 derives that
ID from the planet name, whereas world.cpp:3454-3466 includes the slot. The save path reaches book_load
through store.cpp:383-408 and dna.cpp:678-680.

## Fix
Updated `mods/coop/dna.cpp` to bind the DNA wallet book (`g_book`) to the full verified slot (`g_book_world`),
store serial (`g_book_serial`), world generation (`g_book_world_gen` / `g_book_bound_gen`), and session
lifecycle:
- `book_load()` preserves unsaved entries missing on disk only for same-slot live reopening or proven
  current-world provisional entries on first binding, and clears both Creature and Cell purses on any genuine
  slot switch (including same planet name across `game1/` vs `game2/` with or without an intervening
  unresolved tick).
- `book_save()` refuses writes unless `book_is_bound_to(s)` confirms `&s == store::world()`, matching
  `g_book_serial`, and matching `g_book_world`.
- Synchronized `book_load()` before wallet mutations (`dna_own_budget`, `dna_own_spend`, `dna_own_cell_spent`,
  `dna_own_cell_spend`, `dna_adjust_guest_own_wallet`, `dna_credit_guest_bonus`, `dna_apply_own_wallet_gain_now`),
  cleared `g_book` and slot binding on `kSessionEnd`, bumped world generation on `kWorldChange`, and migrated
  provisional keys in `book_adopt`.

## Verification
- Pre-fix FAIL (`56084d4c`, `tests/dna_tests.cpp` `wallet_book_slot_binding_bug2226` under ASan+UBSan):
  7 failures: after A (`game1/planet.spo`, 345 DNA / 55 Cell spent) closed through an unresolved tick (and on
  direct A -> B switch), saving B (`game2/planet.spo`, same place ID 27) copied 345 and 55 into B instead of
  leaving B empty and initializing to 80 and 2; unbound `book_save` also flushed into a foreign store; clean
  B control passed.
- Post-fix PASS (`8b5a6651`, `tests/dna_tests.cpp` under ASan+UBSan): `dna_tests: all passed`, verifying A ->
  unresolved tick -> B and direct A -> B clear both purses so B starts at 80 and 2 while A reloads unchanged
  with 345 and 55, unbound `book_save` writes nothing, proven first binding (first save and first tick)
  preserves 345/55, quitting an unsaved world discards 345/55 before B opens, same-slot hold/reopen preserves
  live spends, `kSessionEnd` clears the book, and `book_adopt` migrates provisional keys.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems).
- no-fail-run: live Wine lab control (`dna_own_store`) pending; pre-fix FAIL and post-fix PASS proved via
  native ASan+UBSan unit test exercising production `dna.cpp` callbacks and `pstore::StoreHost`.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
- 2026-12-30: Fixed in 8b5a6651 on fix/l4-bind; verified pre-fix FAIL -> post-fix PASS in `tests/dna_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
