# SporeCoop 0.8.15 implementation matrix

The scope is the 107 open review tickets added by `review/main-c4c41e0d` at `7bc47341` over `main` at `c4c41e0d`. Each ticket has one primary row. Read its report and evidence before editing. This is a proposed work order. No result below is a claim of a completed fix.

## How to choose work (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-work"></a>

Read the companion execution plan in `docs/plan-coop-0.8.15.md` before starting. Follow the table from top to bottom for a single-agent pass. For parallel preparation, use the prerequisites. They describe the recommended integration boundaries. A package may start test design earlier. Within a package take rows in order unless the execution plan explicitly allows an independent change. A row is one observable contract, often a test commit, a fix and an evidence commit. Never close adjacent rows on the strength of a shared test name.

| Priority | Rows | Decision |
|---|---:|---|
| P0 | 44 | Restore trust in tests, protect persistence, ownership, money or safe execution. Unblock these paths first. |
| P1 | 55 | Resolve state, progress, ordering, interface and runtime failures. Take a prerequisite ahead of a higher-priority dependent. |
| P2 | 8 | Bounded maintenance, display and documentation. Still required to finish the review. |

| Package | Scope | Integrate after | P0 | P1 | P2 | Total |
|---|---|---|---:|---:|---:|---:|
| [LAB](#coop815-lab) | Reliable lab results | Start here | 3 | 0 | 0 | 3 |
| [CHECK](#coop815-check) | Coverage and diagnostics | [LAB](#coop815-lab) | 2 | 1 | 0 | 3 |
| [READ](#coop815-read) | Recoverable reads | [CHECK](#coop815-check) | 3 | 0 | 0 | 3 |
| [BIND](#coop815-bind) | Campaign binding and save authority | [READ](#coop815-read) | 5 | 0 | 0 | 5 |
| [LIMIT](#coop815-limit) | Bounded saves and ownership markers | [BIND](#coop815-bind) | 3 | 0 | 0 | 3 |
| [ADOPT](#coop815-adopt) | Commit and village transfer | [LIMIT](#coop815-limit) | 3 | 0 | 0 | 3 |
| [LIFE](#coop815-life) | Lifecycle order and local ownership | [CHECK](#coop815-check) | 1 | 1 | 0 | 2 |
| [PUMP](#coop815-pump) | Task ownership and frame budgets | [CHECK](#coop815-check) | 0 | 3 | 0 | 3 |
| [EXIT](#coop815-exit) | Player departure and game work | [LIFE](#coop815-life), [PUMP](#coop815-pump) | 4 | 1 | 0 | 5 |
| [WIRE](#coop815-wire) | Compatibility baseline | [CHECK](#coop815-check) | 2 | 0 | 0 | 2 |
| [SAVE](#coop815-save) | Confirmed saves and world delivery | [BIND](#coop815-bind), [PUMP](#coop815-pump), [WIRE](#coop815-wire) | 1 | 3 | 0 | 4 |
| [MAP](#coop815-map) | Colony recovery and economy | [BIND](#coop815-bind), [WIRE](#coop815-wire) | 4 | 0 | 0 | 4 |
| [WORLD](#coop815-world) | Campaign-scoped caches | [BIND](#coop815-bind), [LIFE](#coop815-life) | 3 | 2 | 0 | 5 |
| [INPUT](#coop815-input) | F9 event identity and transfer | [LIFE](#coop815-life), [PUMP](#coop815-pump) | 1 | 3 | 0 | 4 |
| [BAL](#coop815-bal) | Pending resources and acknowledgements | [LIFE](#coop815-life), [PUMP](#coop815-pump), [WIRE](#coop815-wire) | 3 | 1 | 0 | 4 |
| [BUY](#coop815-buy) | Births, wallets and planner operations | [BAL](#coop815-bal), [BIND](#coop815-bind), [EXIT](#coop815-exit) | 3 | 1 | 0 | 4 |
| [CLAIM](#coop815-claim) | Tribe ownership and delayed awards | [ADOPT](#coop815-adopt), [EXIT](#coop815-exit) | 1 | 1 | 0 | 2 |
| [POSE](#coop815-pose) | Connection and snapshot acceptance | [LIFE](#coop815-life), [WIRE](#coop815-wire) | 0 | 3 | 0 | 3 |
| [RACE](#coop815-race) | Rivals authority across save and Continue | [WORLD](#coop815-world), [LIMIT](#coop815-limit), [WIRE](#coop815-wire) | 1 | 4 | 0 | 5 |
| [SETUP](#coop815-setup) | Installer choice and release documentation | [CHECK](#coop815-check) | 1 | 3 | 1 | 5 |
| [STATE](#coop815-state) | World rows and transition policy | [WIRE](#coop815-wire), [LIFE](#coop815-life) | 0 | 2 | 1 | 3 |
| [SOCIAL](#coop815-social) | Delayed Creature progress | [EXIT](#coop815-exit), [WIRE](#coop815-wire), [BIND](#coop815-bind) | 0 | 5 | 0 | 5 |
| [ACTOR](#coop815-actor) | Pack, damage and effect ownership | [EXIT](#coop815-exit), [POSE](#coop815-pose) | 0 | 4 | 0 | 4 |
| [REPLAY](#coop815-replay) | Space and creation replay | [MAP](#coop815-map), [LIFE](#coop815-life), [PUMP](#coop815-pump) | 0 | 4 | 0 | 4 |
| [RAID](#coop815-raid) | Contracts and finale | [LIFE](#coop815-life), [PUMP](#coop815-pump) | 0 | 3 | 0 | 3 |
| [RUN](#coop815-run) | Adventure leadership and replay | [LIFE](#coop815-life), [PUMP](#coop815-pump), [WIRE](#coop815-wire) | 0 | 5 | 0 | 5 |
| [EDIT](#coop815-edit) | Adventure authoring and vehicle streaming | [RUN](#coop815-run) | 0 | 2 | 0 | 2 |
| [LOBBY](#coop815-lobby) | Roles, invitations and party settings | [INPUT](#coop815-input), [WIRE](#coop815-wire) | 0 | 2 | 2 | 4 |
| [BOUND](#coop815-bound) | Bounded state and presentation | [PUMP](#coop815-pump), [LIFE](#coop815-life) | 0 | 1 | 4 | 5 |

The linked C++ tests, Make targets and existing lab names are starting points and controls. Add the missing failure and recovery cases. Paths in the first-edit column are entry points. The linked tickets give the rest of the call path. Keep production logic exercised by the tests.

## LAB. Reliable lab results (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-lab"></a>

**Integration prerequisites** Start here. **Coordinate edits in** lab.py, labverdict.py. [Queue](#coop815-work)

**Fast checks** `make unit-lab`, `make unit-verdict`.
**Local controls** Use fake lanes and processes in `tools/tests/lab_selftest.py` and `labverdict_selftest.py`. Run these before any live scheduling.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2176](tickets/BUG-2176-automatic-lab-lane-selection-can-include-the-own.md) | P0 | [tools/lab.py](../tools/lab.py) | Use the reservation policy for both automatic worker and spare selection. Keep deliberate owner overrides distinct. | With skips, sparse lanes and a high cap, no auto-assignment uses 8. Simulate insufficient capacity and one valid spare. No processes started. |
| [BUG-2175](tickets/BUG-2175-lab-accepts-an-empty-lane-set-and-negative-count.md) | P0 | [tools/lab.py](../tools/lab.py) | Validate effective count, cap and filtered explicit IDs before taking locks or building. Respect explicit overrides and report the actual size. | Reject zero, negative or empty selections without side effects. Duplicated IDs run once. Positive caps, explicit overrides and skips agree with the printed set. |
| [BUG-2174](tickets/BUG-2174-lab-reports-success-when-a-worker-exits-with-tes.md) | P0 | [tools/lab.py](../tools/lab.py) | Account for every selected instance, including repeat suffixes. Propagate worker exceptions after cleanup and fail on missing results. | Fail log open on case 2 of 3. Exit nonzero, identify failed and unrun cases and free locks. All three green pass. Intentional early repeat stops remain distinguishable. |

## CHECK. Coverage and diagnostics (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-check"></a>

**Integration prerequisites** [LAB](#coop815-lab). **Coordinate edits in** suite.py, ratchet_lint.py, loggates.py. [Queue](#coop815-work)

**Fast checks** `make unit-lab`, `make unit-lint`.
**Lab controls** `lifecycle_reset,civ_own_money_old,space_spice_away`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2139](tickets/BUG-2139-lab-suite-omits-the-wallet-adoption-and-first-sp.md) | P0 | [tools/tests/suite.py](../tools/tests/suite.py) | Register coop_civ_own_money.py --case adopt_editor and coop_space_colony_spice.py --case reload_pickup. Include in impact selection and measure durations. | Resolve each name and inspect actual argv, fixture and final assertions. Exercise editor adoption and first pickup after reload. Retain old and away controls. |
| [BUG-2217](tickets/BUG-2217-lifecycle-lint-accepts-an-unregistered-handler-w.md) | P1 | [tools/ratchet_lint.py](../tools/ratchet_lint.py) | Match registrations to the owning namespace and function. Add positive and negative self-tests. | Two namespaces define on_player_leave in one file. Registering only one must flag the other. Register both, then split across files and repeat. |
| [BUG-2218](tickets/BUG-2218-the-session-lifecycle-log-gate-loses-residual-ow.md) | P0 | [session_glue.cpp](../mods/coop/session_glue.cpp) | Give each residual owner a parseable log entry or preserve multiline records through tools/loggates.py. Keep the test-only exemption narrow. | Plant a test owner before a real owner. The real owner must fail the gate. Report both ordinary owners, exempt a sole planted owner and accept clean teardown. |

## READ. Recoverable reads (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-read"></a>

**Integration prerequisites** [CHECK](#coop815-check). **Coordinate edits in** store, settings, rejoin. [Queue](#coop815-work)

**Fast checks** [store_tests.cpp](../tests/store_tests.cpp), [core_tests.cpp](../tests/core_tests.cpp).
**Lab controls** `settings,settings_editor_lock,rejoin_loop`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2215](tickets/BUG-2215-a-temporary-profile-folder-lookup-failure-can-re.md) | P0 | [store.cpp](../mods/coop/store.cpp) | Differentiate unavailable profile root from a confirmed missing file. Do not cache an empty successful bind after lookup failure. | Fail lookup once, restore, tick, save and parse. The offline row survives. Repeat with a read error and a genuinely new slot that should initialize. |
| [BUG-2153](tickets/BUG-2153-a-temporary-settings-read-failure-can-replace-a.md) | P0 | [settings.cpp](../mods/coop/settings.cpp) | Keep the previous preset and pending edits through read errors or truncated input. Publish only a completed read or known first creation. | Fail one read with an existing nondefault preset. No replacement or fallback broadcast. On recovery apply pending edits once. Missing-file default still works. |
| [BUG-2135](tickets/BUG-2135-rejoin-a-first-session-can-lose-its-progress-lin.md) | P0 | [rejoin.cpp](../mods/coop/rejoin.cpp) | Keep the host and profile link retryable until durable confirmation. Bound retries. Separate unavailable recovery data from absence. | Fail the first recovery access, then the exit read independently. Rejoin recovers the original progress and unrelated host entry. Explicit forget and retention still work. |

## BIND. Campaign binding and save authority (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-bind"></a>

**Integration prerequisites** [READ](#coop815-read). **Coordinate edits in** store, player_store. [Queue](#coop815-work)

**Fast checks** [store_tests.cpp](../tests/store_tests.cpp), [dna_tests.cpp](../tests/dna_tests.cpp), [own_progress_tests.cpp](../tests/own_progress_tests.cpp), [civ_rivals_tests.cpp](../tests/civ_rivals_tests.cpp).
**Lab controls** `own_progress_store,dna_own_store,civ_own_money,rivals_civ`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2150](tickets/BUG-2150-console-adoption-can-write-the-previous-slot-bef.md) | P0 | [store.cpp](../mods/coop/store.cpp) | Resolve the full slot at command time and refuse adoption before discovery or callbacks unless it matches the verified open store. | Same planet in A and B. Command before tick must not write either slot. After binding B only B changes. Unresolved keys and test saves are rejected. |
| [BUG-2227](tickets/BUG-2227-the-first-named-store-can-discard-progress-colle.md) | P0 | [own_progress.cpp](../mods/coop/own_progress.cpp) | Merge verified pending current-world reports on first binding. Discard unrelated reports on a real switch. | Report 234 DNA before the first named save and after opening in the control. Both restore in memory and after reload. Switching campaigns cannot import it. |
| [BUG-2134](tickets/BUG-2134-civ-wallet-records-can-cross-slots-when-a-save-o.md) | P0 | [civ_wallet.cpp](../mods/coop/civ_wallet.cpp) | Key wallet authority by full slot and store generation. Refresh or hold collection on a save-driven open. | Use identical planet names and one guest key, A=11100, B=22200. Save B before its tick, reopen both and verify separation with the guest present and absent. |
| [BUG-2226](tickets/BUG-2226-guest-dna-wallets-cross-save-slots-when-the-next.md) | P0 | [dna.cpp](../mods/coop/dna.cpp) | Rebind the DNA book by full slot. Preserve pending rows only when their origin is proven. | A has 345 DNA and 55 spent. B lacks that guest. Save B through an unresolved tick. It starts with its own 80 and 2 fixture, A reloads unchanged. |
| [BUG-2232](tickets/BUG-2232-saving-a-civ-campaign-outside-a-host-session-era.md) | P0 | [civ_rivals.cpp](../mods/coop/civ_rivals.cpp) | Skip nation replacement for a cold, unauthorized cache. Distinguish an authorized empty claim set from missing data. | Save co-op Civ, reopen solo and save again. Nation and marker survive. Repeat as host and client, with explicit deletion and Save & Quit after mode change. |

## LIMIT. Bounded saves and ownership markers (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-limit"></a>

**Integration prerequisites** [BIND](#coop815-bind). **Coordinate edits in** player_store, store, feature writers. [Queue](#coop815-work)

**Fast checks** [store_tests.cpp](../tests/store_tests.cpp), [creature_rivals_tests.cpp](../tests/creature_rivals_tests.cpp), [civ_rivals_tests.cpp](../tests/civ_rivals_tests.cpp).
**Lab controls** `own_progress_rejoin,rivals_civ`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2170](tickets/BUG-2170-saving-offline-progress-can-evict-the-current-pl.md) | P0 | [player_store.h](../mods/coop/player_store.h) | Separate activity from collection in own_progress and marker writes. Select final roster once, retain connected players and prune inactive keys consistently. | At 63, 64 and 65 candidates both key orders retain the active 345-food row and unrelated features. Repeat save and reload. Oldest eligible offline entry loses priority. |
| [BUG-2233](tickets/BUG-2233-creature-rivals-can-silently-omit-a-live-guest-at.md) | P0 | [creature_rivals.cpp](../mods/coop/creature_rivals.cpp) | Reserve active rows first. Distinguish unchanged from rejected world writes and derive markers only from accepted data. | 31 and 32 prior rows plus a guest, then 16 and 17 prior rows with 512 relations each. Retain active data or fail explicitly with prior snapshot intact. No orphan marker. |
| [BUG-2238](tickets/BUG-2238-at-the-nation-record-limit-civ-persists-an-owner.md) | P0 | [civ_rivals_logic.h](../mods/coop/civ_rivals_logic.h) | Supply the same bounded ordered selection to nation encoding, specialty masks and civ_rivals marker generation. | With 31 and 32 historical keys and a guest at either sort extreme, verify both flags per row, membership, reconnect and intentional deletion after parse. |

## ADOPT. Commit and village transfer (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-adopt"></a>

**Integration prerequisites** [LIMIT](#coop815-limit). **Coordinate edits in** store, tribe_rivals. [Queue](#coop815-work)

**Fast checks** [store_tests.cpp](../tests/store_tests.cpp), [tribe_rivals_tests.cpp](../tests/tribe_rivals_tests.cpp).
**Lab controls** `tribe_owners_adopt,rivals_tribe`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2140](tickets/BUG-2140-store-adoption-reports-success-or-consumes-the-s.md) | P0 | [store.cpp](../mods/coop/store.cpp) | Separate candidate discovery, staged adoption, persistence and publication. Make ordinary and legacy paths commit or retain a retryable source. | Inject ambiguous keys, write refusal, late failure and repeated commands. No success, role change or consumed source on failure. One successful retry persists across restart. |
| [BUG-2173](tickets/BUG-2173-tribe-rivals-can-assign-an-offline-village-twice.md) | P0 | [tribe_rivals.cpp](../mods/coop/tribe_rivals.cpp) | Respect offline reservations after the six-formation budget. Wait when no free village exists. Cover the full picker and takeover path. | Exercise budgets 5 and 6 with a free and an occupied site. No duplicate assignment. Returning owner reclaims village 101 with food and tier intact. |
| [BUG-2168](tickets/BUG-2168-tribe-rivals-adoption-overwrites-the-old-village.md) | P0 | [tribe_rivals.cpp](../mods/coop/tribe_rivals.cpp) | Resolve the source village before adoption collection. Rebind or withhold the temporary target until the original can be safely assigned. | In both key orders preserve the source village over temporary 222. Repeat save, disconnect before rebind, reload and check buildings, original owner and exactly one claim. |

## LIFE. Lifecycle order and local ownership (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-life"></a>

**Integration prerequisites** [CHECK](#coop815-check). **Coordinate edits in** lifecycle.h, session_glue. [Queue](#coop815-work)

**Fast checks** [core_tests.cpp](../tests/core_tests.cpp), [npc_tests.cpp](../tests/npc_tests.cpp).
**Lab controls** `lifecycle_player,lifecycle_reset_cell,player_forget`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2216](tickets/BUG-2216-a-throwing-lifecycle-state-reset-can-leave-every.md) | P0 | [lifecycle.h](../mods/coop/lifecycle.h) | Guard dispatch state on every exit. Define observable failure handling for reset and held alongside hook failures. Preserve pending work safely. | Throw separately in hook, reset and held. Record failure and release running. A later session teardown still executes once with no stranded queue. |
| [BUG-2214](tickets/BUG-2214-deferred-lifecycle-observers-reorder-nested-even.md) | P1 | [lifecycle.h](../mods/coop/lifecycle.h) | Use the same FIFO drain rule for nested immediate and deferred events. Carry game permission per event and keep stale-hook filtering. | Both paths produce 1,2,3. Repeat leave then join and join then leave for one slot. Retain the two cancellation tests in core_tests.cpp. |

## PUMP. Task ownership and frame budgets (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-pump"></a>

**Integration prerequisites** [CHECK](#coop815-check). **Coordinate edits in** SporeKit, SDK, F9 adapters. [Queue](#coop815-work)

**Fast checks** [core_tests.cpp](../tests/core_tests.cpp), [validate_tests.cpp](../tests/validate_tests.cpp).
**Lab controls** `kit_cmd_unload,frames_loop,window_input_lowfps`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2221](tickets/BUG-2221-dropping-queued-mod-callbacks-at-unload-leaves-o.md) | P1 | [sporekit/console.cpp](../sporekit/console.cpp) | Provide an explicit owned-task cleanup path. Release captures on success or cancellation outside the lock while the module is loaded. | Drop the F9 Space task before and during unload. Zero retained owners, no action on drop, exactly one normal action. Borrowed data, old SDK and keep_image stay valid. |
| [BUG-2225](tickets/BUG-2225-a-frame-only-test-task-blocks-unrelated-main-thr.md) | P1 | [sporekit/console.cpp](../sporekit/console.cpp) | Let eligible main tasks advance past a Present-only head in loop mode while preserving each eligible order. | Block the first task for 60 loop frames. Regular work runs, restricted work waits and runs once when Present returns. Do not grant frame privileges in the message handler. |
| [BUG-2219](tickets/BUG-2219-repeated-outside-frame-wakeups-bypass-the-frame.md) | P1 | [sporekit/focus.cpp](../sporekit/focus.cpp) | Coalesce outside-frame wakeups and share the intended budget across a frame interval. Handle enqueue during drain without lost wakeups. | Post 24 jobs of 2 simulated ms. At most four in the first 8 ms window, then drain all. Test one long job, reentry, minimized and resumed windows. |

## EXIT. Player departure and game work (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-exit"></a>

**Integration prerequisites** [LIFE](#coop815-life), [PUMP](#coop815-pump). **Coordinate edits in** npc, cocoon, civ_rivals. [Queue](#coop815-work)

**Fast checks** [npc_tests.cpp](../tests/npc_tests.cpp), [core_tests.cpp](../tests/core_tests.cpp), [civ_rivals_tests.cpp](../tests/civ_rivals_tests.cpp).
**Lab controls** `guest_pack_recruit,pack_editor_cap,cocoon_guest,rivals_civ_gift_limit`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2210](tickets/BUG-2210-pending-pack-rebinds-can-apply-guest-stance-chan.md) | P0 | [npc.cpp](../mods/coop/npc.cpp) | Resolve pending rebind and flock references against original live serial and owner just before stance changes, commands and lookups. | Recycle the address with a changed serial. No stance or command reaches the replacement. Same-serial rebind still succeeds. |
| [BUG-2237](tickets/BUG-2237-guest-pack-cleanup-calls-the-game-during-player.md) | P0 | [npc.cpp](../mods/coop/npc.cpp) | Detach pack ownership at leave and defer native removal using validated old references. Cover direct and registered dispatch. | Owner and non-owner leave, then same-slot reuse. Ownership gone before pump, no early game call, at most one valid removal afterwards. New owner unaffected. |
| [BUG-2220](tickets/BUG-2220-a-disconnect-clears-creature-cocoon-effects-befo.md) | P0 | [cocoon.cpp](../mods/coop/cocoon.cpp) | Extract outstanding effects before session reset. Finish native release once in a valid phase even after a disconnect. | In the same scene voluntary leave and disconnect each give two stops and two releases. Repeat teardown and check visual disappearance, not just an empty registry. |
| [BUG-2223](tickets/BUG-2223-same-pass-slot-reuse-can-preserve-a-departed-cre.md) | P1 | [cocoon.cpp](../mods/coop/cocoon.cpp) | Limit preserved relook state to the same incarnation. Clear on departure before any replaceable hook. | Leave and reuse before pump with relook enabled creates no wrap on the replacement. Real same-player rebuild retains the effect. Compare with an intermediate pump. |
| [BUG-2222](tickets/BUG-2222-same-pass-civ-slot-reuse-cancels-the-leave-clean.md) | P0 | [civ_rivals.cpp](../mods/coop/civ_rivals.cpp) | Cancel and settle reservations, prompts and timers on departure before deferred native work. Avoid a second refund. | Leave and rejoin slot 2 before pump. Restore 2500 to 3000 once, clear prompt and timer. Compare slot 3 and interleaved pump. Verify actual wealth and a later gift. |

## WIRE. Compatibility baseline (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-wire"></a>

**Integration prerequisites** [CHECK](#coop815-check). **Coordinate edits in** net/messages.def, msg_manifest.py. [Queue](#coop815-work)

**Fast checks** `make unit-net`, `make unit-cpp`, `make unit-lint`.
**Lab controls** `vote_mode_reset,cell_food_ack`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2228](tickets/BUG-2228-the-protocol-check-cannot-detect-field-layout-ch.md) | P0 | [net/messages.def](../mods/coop/net/messages.def) | Isolate paired Cell and Civ payload codecs. Register their sources and enforce coverage in tools/msg_manifest.py. Keep extraction byte-identical. | Account for 7 Cell and 6 Civ messages. A u32 to u16 food ACK and f64 to f32 wallet change each fail independently. Shared control fails. Gameplay-only edit passes. |
| [BUG-2224](tickets/BUG-2224-the-stage-compatibility-table-omits-active-world.md) | P0 | [net/compat.h](../mods/coop/net/compat.h) | Map all active uses of WSTATE, RIVALS_FACTION and VOTE to version checks. Evaluate overblocking before broadening a whole family. | Mismatch npc in Cell and Space, creature in Cell and positive Civ and Creature controls. Reject incompatible active layouts. Keep unrelated stages, READY and supported old peers working. |

## SAVE. Confirmed saves and world delivery (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-save"></a>

**Integration prerequisites** [BIND](#coop815-bind), [PUMP](#coop815-pump), [WIRE](#coop815-wire). **Coordinate edits in** world, autosave, store, net. [Queue](#coop815-work)

**Fast checks** [store_tests.cpp](../tests/store_tests.cpp), [net_tests.cpp](../tests/net_tests.cpp), [core_tests.cpp](../tests/core_tests.cpp).
**Lab controls** `autosave_timer,autosave_milestone,share_fresh,share_retry,share_sync`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2145](tickets/BUG-2145-f9-shows-the-previous-save-time-after-the-host-s.md) | P1 | [autosave.cpp](../mods/coop/autosave.cpp) | Bind displayed save age to the full resolved slot. Hide unverified times and associate a first named save correctly. | Save A at 2 s, open B at 6 s with the same planet name. F9 shows no A timestamp in B. Same-slot reopen and the first named save retain legitimate time. |
| [BUG-2144](tickets/BUG-2144-autosave-announces-completion-before-the-queued.md) | P1 | [autosave.cpp](../mods/coop/autosave.cpp) | Correlate the outstanding request, world and confirmed campaign save. Separate scheduling, retry and success. Keep manual-save timer semantics. | A refused or expired post produces no success. A matching completion produces one per side. Manual save, snapshot and another slot cannot complete the request. |
| [BUG-2169](tickets/BUG-2169-repeated-unconfirmed-share-saves-can-send-an-unc.md) | P0 | [world.cpp](../mods/coop/world.cpp) | Require proof of a fresh share save on the last retry too. Preserve valid no-box completion. Fail without marking synced or forcing host reload. | With unchanged v1 through four posts, no old bytes are shared. Confirm v2 only at the final attempt and check the guest actually loads v2 once. |
| [BUG-2161](tickets/BUG-2161-unrelated-reliable-traffic-can-keep-a-completed.md) | P1 | [world.cpp](../mods/coop/world.cpp) | Track the per-connection reliable prefix through WORLD_DONE, including earlier gaps and fragments. Release it on disconnect. | Vary RTT 200/1200 ms with continuous later lobby traffic. Gap before DONE blocks. Later traffic cannot extend the wait. Repeat across reliable ID wrap and reconnect. |

## MAP. Colony recovery and economy (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-map"></a>

**Integration prerequisites** [BIND](#coop815-bind), [WIRE](#coop815-wire). **Coordinate edits in** space_map, space_planets. [Queue](#coop815-work)

**Fast checks** [space_tests.cpp](../tests/space_tests.cpp), [space_rivals_tests.cpp](../tests/space_rivals_tests.cpp).
**Lab controls** `space_kept_key,space_kept_own_save,space_spice_mirror,space_colony_rejoin,space_city_keep`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2132](tickets/BUG-2132-space-splitting-one-star-between-restore-batches.md) | P0 | [space_logic.h](../mods/coop/space_logic.h) | Partition restore transfers by whole star and freeze batch membership, tags and retries. Protect unresolved claims and handle oversize groups explicitly. | 201 owned layouts with sibling planets at 199/200 then 200/201 survive reload. An unrelated third colony still prevents takeover. Exercise both transfer formats. |
| [BUG-2133](tickets/BUG-2133-space-a-late-restore-reply-leaves-subsequent-col.md) | P0 | [space_map.cpp](../mods/coop/space_map.cpp) | Separate retry expiry from abandonment. Match an exact late tagged reply or start an explicit protected resync. Define recovery for untagged links. | Move readiness just across retry expiry including 70.7 s. New progress persists after recovery. Wrong tag, old connection and stale batch cannot finish it. |
| [BUG-2141](tickets/BUG-2141-space-collecting-spice-in-one-city-can-erase-fre.md) | P0 | [space_planets.cpp](../mods/coop/space_planets.cpp) | Decide tagged delta versus absolute legacy mode once per message. Keep zero deductions from overwriting fresh production. | Start at 4 and 1. Take 3 in city one and add 0.125 in city two in flight. Host and observer see 1 and 1.125. Legacy absolute behavior remains. |
| [BUG-2143](tickets/BUG-2143-space-a-joining-guest-can-replay-an-older-shared.md) | P0 | [space_map.cpp](../mods/coop/space_map.cpp) | Resolve the current layout by owner, shared planet and session when paced replay sends. Preserve unapplied guest edits and non-shared planets. | Apply a guest edit then a newer host edit. Late join receives the latest layout even with delayed sending. Compare private planet, pending edit and owner departure. |

## WORLD. Campaign-scoped caches (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-world"></a>

**Integration prerequisites** [BIND](#coop815-bind), [LIFE](#coop815-life). **Coordinate edits in** history, species_line, rivals. [Queue](#coop815-work)

**Fast checks** [history_rivals_tests.cpp](../tests/history_rivals_tests.cpp), [species_tests.cpp](../tests/species_tests.cpp), [rivals_tests.cpp](../tests/rivals_tests.cpp).
**Lab controls** `own_cards_store,species_line,space_save_change,rivals_history`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2181](tickets/BUG-2181-a-guest-cell-card-from-a-previous-planet-blocks.md) | P1 | [history.cpp](../mods/coop/history.cpp) | Associate last Cell diet report with the campaign. Preserve it over a legitimate Cell to Creature transition. | Identical diets in A and B still allow B to report and pick. Same-campaign transition retains the card. Duplicate report inside A stays suppressed. |
| [BUG-2203](tickets/BUG-2203-a-species-line-from-the-previous-campaign-can-ov.md) | P0 | [species_line.cpp](../mods/coop/species_line.cpp) | Bind offers and stored rows to the active campaign before accepting or writing them. Preserve destination rows until a valid current offer. | Receive kStored from A, switch to B and save before fresh publication. Reload B with its own references. Repeat the first save and a same-campaign stage change. |
| [BUG-2204](tickets/BUG-2204-a-stored-creature-can-block-all-guest-design-upd.md) | P1 | [species_line.cpp](../mods/coop/species_line.cpp) | Keep creature application planet-specific while allowing independent Space design publication to advance. | Compare Space joins with and without a stored creature. New designs reach the host in both. Return to a matching planet to restore the creature only there. |
| [BUG-2186](tickets/BUG-2186-rivals-carries-influence-and-pending-draft-rewar.md) | P0 | [rivals.cpp](../mods/coop/rivals.cpp) | Retire prior Influence and draft state on confirmed campaign replacement before applying the destination. Preserve stage continuity. | Carry a pending 100 award in A. Open empty B, then B with its own pending amount. Save and reparse. A cannot contaminate either. Same-campaign payout still works. |
| [BUG-2190](tickets/BUG-2190-rivals-loads-an-old-alliance-breakup-into-a-diff.md) | P0 | [rivals.cpp](../mods/coop/rivals.cpp) | Reset relationship pairs and breakup notifications at the same campaign boundary. Restore only the destination countdown. | Open empty B and B with a different countdown after A. No A breakup or duplicate toast in B. Continuing A keeps the proper timer. |

## INPUT. F9 event identity and transfer (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-input"></a>

**Integration prerequisites** [LIFE](#coop815-life), [PUMP](#coop815-pump). **Coordinate edits in** coop_ui, space_trade. [Queue](#coop815-work)

**Fast checks** [core_tests.cpp](../tests/core_tests.cpp), [space_tests.cpp](../tests/space_tests.cpp).
**Lab controls** `window_input_lowfps,give_changed,space_give_pick`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2235](tickets/BUG-2235-two-queued-f9-fallback-clicks-can-execute-the-la.md) | P1 | [coop_ui.cpp](../mods/coop/coop_ui.cpp) | Make each delayed fallback own a distinct action value. Avoid a shared mutable callback slot. | Click A at 1.00 s and B at 1.60 s. Drain both after the waits. Observe AB once each, identical to immediate delivery. Native delivery suppresses a duplicate. |
| [BUG-2236](tickets/BUG-2236-queued-f9-typing-moves-to-the-newly-focused-line.md) | P1 | [coop_ui.cpp](../mods/coop/coop_ui.cpp) | Capture edit target and text per queued operation. Validate the widget lifetime and cancel on destruction. | Type A then focus a second line and type B before draining. Keep A and B separate. Compare immediate drain, closure and focus return. |
| [BUG-2234](tickets/BUG-2234-an-f9-fallback-click-follows-a-reassigned-row-du.md) | P1 | [coop_ui.cpp](../mods/coop/coop_ui.cpp) | Bind a logical row and action when clicked. Invalidate a stale target even if its caption and widget match. | Refresh at 0.25 s, dispatch after 0.51 s. The action on A must never invoke B. Unchanged A executes once, removed A cancels. |
| [BUG-2212](tickets/BUG-2212-a-deferred-space-give-action-can-send-tool-charg.md) | P0 | [space_trade.cpp](../mods/coop/space_trade.cpp) | Validate displayed recipient, session, world and current trade eligibility at commit, before deducting charges. Signal a stale target. | Swap recipients with identical names in one slot after capture. No transfer or debit. Check world change, depleted charges, alliance, restore, trade off and a valid transfer. |

## BAL. Pending resources and acknowledgements (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-bal"></a>

**Integration prerequisites** [LIFE](#coop815-life), [PUMP](#coop815-pump), [WIRE](#coop815-wire). **Coordinate edits in** shared, cellsync. [Queue](#coop815-work)

**Fast checks** [tribe_tests.cpp](../tests/tribe_tests.cpp), [cell_tests.cpp](../tests/cell_tests.cpp), [wire_tests.cpp](../tests/wire_tests.cpp).
**Lab controls** `res_away_tribe,res_cause_floor,tribe_food_zero,cell_reload_join,cell_food_ack_shared,dna_notice_shared`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2209](tickets/BUG-2209-host-can-acknowledge-a-food-contribution-then-di.md) | P0 | [shared.cpp](../mods/coop/shared.cpp) | Account for accepted food once as applied or owed before acknowledging it. Suspend through an editor and cancel deliberately on world change. | Contribute 20 with no bundles and enter editor before deferred creation. Return to the same epoch and verify 20 once. Include another contribution, retry and true world change. |
| [BUG-2208](tickets/BUG-2208-two-food-totals-before-guest-bundle-creation-can.md) | P0 | [shared.cpp](../mods/coop/shared.cpp) | Compare incoming totals to effective pending food. Replace or cancel pending creation even for zero. Exclude unrealized food from local spending. | Batch and split 20 then 25, 20 then 0 and repeated 20. End at 25, 0 and 20 without a phantom spend. Retain real outstanding purchases. |
| [BUG-2201](tickets/BUG-2201-shared-spending-notices-charge-the-previous-occu.md) | P1 | [shared.cpp](../mods/coop/shared.cpp) | Separate display causes from the ledger. Retire the old slot's pending attribution and throttle before reuse. | A spends then leaves before a notice. B in the same slot is never named for A. A genuine B notice still appears. Shared balances and ledger stay unchanged. |
| [BUG-2147](tickets/BUG-2147-cell-a-world-reload-reuses-guest-meal-ids-and-si.md) | P0 | [cellsync.cpp](../mods/coop/cellsync.cpp) | Keep meal numbering and food and spend high-water marks on compatible lifetimes. Drop stale pending actions at world reset and reset numbering per connection. | Start at 200 food, eat twice for 2 and spend 5. Reload guest only, then both. Eat 2, spend 3 and eat 2. Both see 208 and 8. Duplicates do nothing. |

## BUY. Births, wallets and planner operations (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-buy"></a>

**Integration prerequisites** [BAL](#coop815-bal), [BIND](#coop815-bind), [EXIT](#coop815-exit). **Coordinate edits in** tribe, civ, civ_wallet. [Queue](#coop815-work)

**Fast checks** [tribe_tests.cpp](../tests/tribe_tests.cpp), [civ_tests.cpp](../tests/civ_tests.cpp).
**Lab controls** `tribe_guest_baby,tribe_baby_pair,civ_own_money,civ_planner`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2160](tickets/BUG-2160-tribe-together-can-give-a-pending-birth-to-the-n.md) | P0 | [tribe.cpp](../mods/coop/tribe.cpp) | Tie buys and unmatched newborn tags to the buyer incarnation. Reconcile paid requests before clearing them on departure. | Replace the buyer before the hut effect and before the four-second fallback. No child or charge transfers to B. Unrelated purchases proceed and the original payment settles once. |
| [BUG-2166](tickets/BUG-2166-tribe-together-can-charge-twice-for-a-birth-when.md) | P0 | [tribe.cpp](../mods/coop/tribe.cpp) | Correlate each birth with buyer and payment. Separate a real purchase from simultaneous gains. Add compatible receipts if the existing inputs cannot prove payment. | From 60 apply A minus 10 and B plus 1 in both orders. One child, 51 food. From 15 expect 6 and one child. Replay, absent hut and unrelated spend cannot grant twice. |
| [BUG-2146](tickets/BUG-2146-civ-newcomer-funding-creates-money-after-unrepor.md) | P0 | [civ_wallet.cpp](../mods/coop/civ_wallet.cpp) | Fund a newcomer from actual contributions. Settle each donor once after clamping. Do not infer a debit from an unrelated balance report. | From 1200, A spends 500 in the planner. B joins before and after reporting. Total must be 700 either way, 1200 without spending. Delay, duplicate and disconnect a donor. |
| [BUG-2148](tickets/BUG-2148-civ-planner-updates-can-replay-in-reverse-order.md) | P1 | [civ.cpp](../mods/coop/civ.cpp) | Order planner operations for the same city and world behind older deferred operations. Revalidate entity and epoch on replay. | Edit on either side of planner close, then drain. Apply each setter once in input order. Final rotation matches the last edit. Ignore a replaced city and a changed world. |

## CLAIM. Tribe ownership and delayed awards (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-claim"></a>

**Integration prerequisites** [ADOPT](#coop815-adopt), [EXIT](#coop815-exit). **Coordinate edits in** tribe_rivals. [Queue](#coop815-work)

**Fast checks** [tribe_rivals_tests.cpp](../tests/tribe_rivals_tests.cpp), [store_tests.cpp](../tests/store_tests.cpp).
**Lab controls** `tribe_conquest_guest,tribe_away_conquest,rivals_tribe`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2152](tickets/BUG-2152-tribe-rivals-credits-the-host-for-guest-conquest.md) | P0 | [tribe_rivals.cpp](../mods/coop/tribe_rivals.cpp) | Persist stable conqueror and claimed NPC award identity. Restore before progress scanning, migrate on adoption and handle old unowned ruins conservatively. | Use one host and two guest conquests at threshold three. Restart with the guest offline, then rejoin. No false host victory or second Chronicle award. Read legacy saves. |
| [BUG-2155](tickets/BUG-2155-tribe-rivals-drops-earned-guest-totem-segments-d.md) | P1 | [tribe_rivals.cpp](../mods/coop/tribe_rivals.cpp) | Keep a pending segment through temporary save activity. Retry from a later safe frame after validating owner, world, NPC and cap. | Compare the same alliance during and outside saving. Exactly one totem segment after resume. Drop stale work on leave, replaced NPC or world switch, never exceed cap. |

## POSE. Connection and snapshot acceptance (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-pose"></a>

**Integration prerequisites** [LIFE](#coop815-life), [WIRE](#coop815-wire). **Coordinate edits in** net/session, session_glue. [Queue](#coop815-work)

**Fast checks** [net_tests.cpp](../tests/net_tests.cpp), [validate_tests.cpp](../tests/validate_tests.cpp).
**Lab controls** `party_rejoin_net,latency_step_ingame`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2229](tickets/BUG-2229-a-replacement-player-can-inherit-a-previous-slot.md) | P1 | [net/session.cpp](../mods/coop/net/session.cpp) | Scope compatibility notice suppression to a connection and family. Forget the departed occupant at drop. | Warn A once, replace with B in slot 1 and retry in slot 2. Both B cases receive one host warning and one notice. No repeat for the unchanged peer. |
| [BUG-2213](tickets/BUG-2213-out-of-order-guest-poses-change-pack-stance-and.md) | P1 | [session_glue.cpp](../mods/coop/session_glue.cpp) | Route pose-derived stance and emigration effects through the same accepted-sample result as interpolation. | Deliver an older or duplicate pose after a fresh one. Neither stance nor emigration changes. Fresh transitions and sender timestamp wrap still work. |
| [BUG-2151](tickets/BUG-2151-a-delayed-player-pose-can-attach-to-the-replacem.md) | P1 | [net/session.cpp](../mods/coop/net/session.cpp) | Bind capable observers to the roster generation on the reliable link. Reset the downstream buffer and clocks once per confirmed replacement. | Place A at 111 with a 120 s clock lead. Deliver A during vacancy, after B joins and after B moves. B reaches 205. Also test B before roster, old hosts and two observers. |

## RACE. Rivals authority across save and Continue (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-race"></a>

**Integration prerequisites** [WORLD](#coop815-world), [LIMIT](#coop815-limit), [WIRE](#coop815-wire). **Coordinate edits in** rivals, wire/rivals.h. [Queue](#coop815-work)

**Fast checks** [rivals_tests.cpp](../tests/rivals_tests.cpp), [rivals_equivalence_tests.cpp](../tests/rivals_equivalence_tests.cpp), [wire_golden_tests.cpp](../tests/wire_golden_tests.cpp).
**Lab controls** `rivals_core,rivals_civ,rivals_history,rivals_midgame_history`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2187](tickets/BUG-2187-rivals-extends-active-npc-protection-whenever-an.md) | P1 | [rivals.cpp](../mods/coop/rivals.cpp) | Restore protection only where missing for the relevant owner. Preserve live deadlines and offline time accounting. | Repeated unrelated joins between snapshots never extend the original deadline. Rejoin restores remaining time. Deliberate renewal still extends. |
| [BUG-2193](tickets/BUG-2193-a-fourth-finisher-can-win-a-rivals-race-when-sec.md) | P1 | [rivals_logic.h](../mods/coop/rivals_logic.h) | Recompute the best remaining rank from finish order on departure even after an earlier gap. Maintain coherent rank-one ownership. | With four players, drop second then first and reverse. Original third leads. New finisher gets second and 60, not 100. Enumerate departure orders and empty finish list. |
| [BUG-2211](tickets/BUG-2211-reloading-a-decided-civ-rivals-majority-restores.md) | P1 | [rivals.cpp](../mods/coop/rivals.cpp) | Persist effective remaining catch-up time. On old data reapply the majority cap when city totals are known. Avoid duplicate rewards. | Save 19 seconds into the 20-second wrap-up. Resume with the remaining time, never 300. Check old saves, no-majority race, absent players and no second draft or points. |
| [BUG-2197](tickets/BUG-2197-guests-can-report-a-chronicle-tie-after-a-decisi.md) | P1 | [wire/rivals.h](../mods/coop/wire/rivals.h) | Replicate authoritative tie-break inputs independently of the bounded history. Clear zeros and preserve per-recipient visibility. | At 260 each with an earlier decisive win evicted, host, guest and promoted guest still pick the same winner. Test 31, 32, 33 rows, slot reuse and v1. |
| [BUG-2198](tickets/BUG-2198-guest-continue-loses-the-originating-stage-of-a.md) | P0 | [wire/rivals.h](../mods/coop/wire/rivals.h) | Preserve source stage on each pending payout across snapshots and Continue. Clear obsolete source on zero. Share the version decision with 2197. | After a Tribe choice and guest Continue, wrong Creature claim pays 0, correct Tribe claim pays 100 once. Save and rejoin. Verify old readers and no repeated payout. |

## SETUP. Installer choice and release documentation (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-setup"></a>

**Integration prerequisites** [CHECK](#coop815-check). **Coordinate edits in** updater, installer, README. [Queue](#coop815-work)

**Fast checks** [win_tests.cpp](../tests/win_tests.cpp).
**Lab controls** `win_unit`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2184](tickets/BUG-2184-an-unavailable-latest-redirect-lets-setup-promot.md) | P1 | [updater/winupdate.cpp](../updater/winupdate.cpp) | Separate feed listing from stable default resolution. Treat uncertain latest information explicitly while preserving deliberate preview selection. | With 0.9.0-rc1 and 0.8.15 in a fake feed, vary API and redirect availability. Never silently promote the preview. Test explicit preview and no known stable. |
| [BUG-2179](tickets/BUG-2179-setup-ignores-the-requested-offline-version-when.md) | P1 | [installer/install.cpp](../installer/install.cpp) | Resolve exact offline /version candidates and verify the pack header. Retain explicit /pack priority and downgrade prompts. | Two local packs in both enumeration orders. Requested 0.8.13 wins offline, omitted version uses the default. Missing or mismatched header cannot silently substitute another target. |
| [BUG-2180](tickets/BUG-2180-setup-loses-an-explicit-version-choice-while-wai.md) | P1 | [installer/setup.cpp](../installer/setup.cpp) | Retain explicit intent across asynchronous release list changes. Require an explicit alternative when unavailable. | Submit before and after list completion. Both select the requested version. Missing choice stays unavailable. No provisional selection is installed automatically. |
| [BUG-2183](tickets/BUG-2183-the-downgrade-confirmation-can-retry-a-different.md) | P0 | [installer/setup.cpp](../installer/setup.cpp) | Bind confirmation to the original job, root, installed version and exact release. Revalidate before retry. | Inject a list refresh to 0.8.14 during consent for 0.8.13. Apply only the confirmed job or request a new choice. Vary root, installed version and cancellation. |
| [BUG-2138](tickets/BUG-2138-release-documentation-still-identifies-0-8-14-as.md) | P2 | [README.md](../README.md) | Correct active release and update text. Compare the current marker with COOP_VERSION and the latest release section in the release checks. | Use 0.8.15 on this baseline. Mutate only the active marker and require failure. Historical 0.8.14 references and the existing support link remain. |

## STATE. World rows and transition policy (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-state"></a>

**Integration prerequisites** [WIRE](#coop815-wire), [LIFE](#coop815-life). **Coordinate edits in** wsync, vote. [Queue](#coop815-work)

**Fast checks** [net_tests.cpp](../tests/net_tests.cpp), [wire_tests.cpp](../tests/wire_tests.cpp), [wire_golden_tests.cpp](../tests/wire_golden_tests.cpp), [validate_tests.cpp](../tests/validate_tests.cpp).
**Lab controls** `cell_food_ack,tribe_attack_marker_rejoin,vote_caption,vote_mode_reset`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2230](tickets/BUG-2230-an-earlier-world-state-row-can-replace-a-newer-g.md) | P1 | [wsync.cpp](../mods/coop/wsync.cpp) | Define per-world, per-row freshness for replacement snapshots. Handle merged rows explicitly. Retain disjoint rows from other packets. | Send 10 then 20, deliver in both orders and duplicate. Next application is 20 before refresh. Check separate batches, rollover, rebind and an older peer. |
| [BUG-2231](tickets/BUG-2231-the-world-state-marker-row-repeats-the-same-twel.md) | P1 | [wsync.cpp](../mods/coop/wsync.cpp) | Page all eligible marker keys within payload limits. Merge by generation and infer removal only on complete data or explicit deletion. | For 11, 12, 13 and multiple pages, every tracked key converges. Reverse order, lose one page, delete and change worlds. Partial sets cannot erase other markers. |
| [BUG-2157](tickets/BUG-2157-guests-can-lose-the-next-mode-from-the-vote-bann.md) | P2 | [vote.cpp](../mods/coop/vote.cpp) | Carry a negotiated stable destination for VOTE. Render locally and retain the legacy text fallback. Recompute on ready reset. | Cross all five languages in both roles. Cell transition names the right next stage after reset. Non-transition votes and legacy senders keep their meaning. |

## SOCIAL. Delayed Creature progress (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-social"></a>

**Integration prerequisites** [EXIT](#coop815-exit), [WIRE](#coop815-wire), [BIND](#coop815-bind). **Coordinate edits in** nest, social, creature_rivals. [Queue](#coop815-work)

**Fast checks** [social_tests.cpp](../tests/social_tests.cpp), [npc_tests.cpp](../tests/npc_tests.cpp), [creature_rivals_tests.cpp](../tests/creature_rivals_tests.cpp).
**Lab controls** `creature_solo_kills,species_table,dna_own_away_editor`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2142](tickets/BUG-2142-creature-a-deferred-together-nest-migration-can.md) | P1 | [nest.cpp](../mods/coop/nest.cpp) | Cancel both waiting migrations and detached callbacks on requester departure. Check participant generation at execution. | Replace a guest before streaming and again after scheduling. No migration for B. Another player's request survives and the original timeout still expires. |
| [BUG-2185](tickets/BUG-2185-a-queued-solo-species-event-can-outlive-its-gues.md) | P1 | [social.cpp](../mods/coop/social.cpp) | Retire pending solo entries on player reset, report them in held and validate detached work against the old participant. | Reuse the slot before drain and after detachment. Neither case credits B. Keep another player's events. Verify world and session teardown. |
| [BUG-2188](tickets/BUG-2188-a-replacement-guest-can-inherit-the-departed-rep.md) | P1 | [social.cpp](../mods/coop/social.cpp) | Bind a delayed goal reporter exception to the actual participant through payout. Preserve ordinary team credit and deduplication. | Replace the reporter with an unreported guest. No exemption for B, valid teammate gets 25 once. Exercise genuine rejoin and repeated goal. |
| [BUG-2196](tickets/BUG-2196-a-guest-still-editing-25-seconds-after-host-retu.md) | P1 | [social.cpp](../mods/coop/social.cpp) | Scope delayed solo handoff to a guest and away period. Retain until acceptance with a bounded wait that covers editing and negotiated acknowledgement. | Return at 25, 25.01 and 60 seconds. Hunt and social credits appear once on both cards. Replay a batch, change world and exercise a legacy peer. |
| [BUG-2202](tickets/BUG-2202-a-full-species-snapshot-silently-loses-a-record.md) | P1 | [social.cpp](../mods/coop/social.cpp) | Define one limit including a synthetic home row. Accept complete snapshots on capable readers and handle old limits explicitly. | Use 511 and 512 native rows plus a missing home sorted first and last. All permitted records round-trip, reader consumes the payload, alliance remains. No silent partial legacy table. |

## ACTOR. Pack, damage and effect ownership (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-actor"></a>

**Integration prerequisites** [EXIT](#coop815-exit), [POSE](#coop815-pose). **Coordinate edits in** npc, cellsync_combat, effects. [Queue](#coop815-work)

**Fast checks** [npc_tests.cpp](../tests/npc_tests.cpp), [cell_tests.cpp](../tests/cell_tests.cpp).
**Lab controls** `guest_pack_recruit,pack_editor_cap,cell_partner_poison_ff,effects_release,effect_puppet_gone`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2189](tickets/BUG-2189-guest-pack-sync-treats-an-unperformed-posse-or-u.md) | P1 | [npc.cpp](../mods/coop/npc.cpp) | Track posse and card completion separately. Retry only missing effects against the same live owner and object. | Remove UI and noun manager independently on first drain. After recovery there is one card and one membership. Dismissal and rebind invalidate old retries. |
| [BUG-2200](tickets/BUG-2200-together-scales-a-partners-poison-cloud-as-npc-d.md) | P1 | [cellsync_combat.cpp](../mods/coop/cellsync_combat.cpp) | Separate player-owned poison classification from Rivals kill attribution before applying difficulty. | At 200 percent Together with friendly fire, a two-HP player hit remains two. NPC hit is four. FF off blocks the player hit. Keep Rivals credit and revive behavior. |
| [BUG-2207](tickets/BUG-2207-a-burst-of-queued-one-shot-effects-can-discard-a.md) | P1 | [effects.cpp](../mods/coop/effects.cpp) | Reserve bounded stop admission in the callback ring. Reconcile by identity, pool and key while preserving stop then restart order. | Enqueue 254, 255 and 256 competing hits around one stop. Relayed key stops once, new start survives, unrelated pool unaffected. No new callback allocation. |
| [BUG-2205](tickets/BUG-2205-avatar-fx-sends-a-keyed-start-without-its-matchi.md) | P1 | [effects.cpp](../mods/coop/effects.cpp) | Guarantee capacity to stop a keyed effect before relaying its start. Explicitly retire or suppress untrackable keys. | Test 63, 64 and 65 active keys with an otherwise empty ring. Every relayed start can stop. Then combine the limit with a burst and an avatar replacement. |

## REPLAY. Space and creation replay (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-replay"></a>

**Integration prerequisites** [MAP](#coop815-map), [LIFE](#coop815-life), [PUMP](#coop815-pump). **Coordinate edits in** spacecoop, space_diplomacy, creations. [Queue](#coop815-work)

**Fast checks** [space_tests.cpp](../tests/space_tests.cpp), [species_tests.cpp](../tests/species_tests.cpp).
**Lab controls** `space_diplomacy,space_diplo_away,space_terra_late,space_host_ship_design,space_spice_names`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2136](tickets/BUG-2136-space-partner-ship-flags-may-apply-twice-or-stay.md) | P1 | [space_msg_combat.cpp](../mods/coop/space_msg_combat.cpp) | Give ship flags one application path with pending and confirmed state. Revalidate player and live ship identity before committing. | One bit change gives one setter. Replace the ship at the same address. The new ship receives mask 2 once. Test cancellation, retry and an intervening empty frame. |
| [BUG-2191](tickets/BUG-2191-space-diplomacy-replays-an-older-host-snapshot-a.md) | P1 | [space_diplomacy.cpp](../mods/coop/space_diplomacy.cpp) | Enqueue completed snapshots and deltas in causal order with their own epoch and reply target. Keep partial chunks outside the stream. | Deliver snapshot then war, war then correcting snapshot and both peace variants before drain. The latest decision wins. Preserve local-action guard, limits and partial chunks. |
| [BUG-2199](tickets/BUG-2199-queued-space-terraforming-replays-can-overwrite.md) | P1 | [spacecoop.cpp](../mods/coop/spacecoop.cpp) | Pace by peer and key, including entity kind. Resolve current retained name or terraforming value before send and handle eviction. | Supersede first and last queued entries. A live update cannot be rolled back. Exercise equal numeric star and planet IDs, over 256 entries, evictions and world reset. |
| [BUG-2165](tickets/BUG-2165-paced-creation-relays-survive-the-departure-of-t.md) | P1 | [creations.cpp](../mods/coop/creations.cpp) | Filter all destinations' pending player-owned creation relays on source departure. Preserve host design kinds and destination cleanup. | Use three players, replace the owner before paced send and remove a destination separately. No stale creation. Other owners, model kinds and coalescing survive. |

## RAID. Contracts and finale (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-raid"></a>

**Integration prerequisites** [LIFE](#coop815-life), [PUMP](#coop815-pump). **Coordinate edits in** space_contracts, space_finale. [Queue](#coop815-work)

**Fast checks** [space_tests.cpp](../tests/space_tests.cpp), [space_rivals_tests.cpp](../tests/space_rivals_tests.cpp).
**Lab controls** `space_armada_return,space_contracts,space_finale_gone`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2182](tickets/BUG-2182-space-armada-carries-ship-progress-and-delegated.md) | P1 | [space_contracts.cpp](../mods/coop/space_contracts.cpp) | Reset wave state, delegation, timers and launches on terminal contract transitions. Preserve valid in-flight aborts and temporary absence semantics. | Terminate A and start B with the same target. No A progress or authority appears in B. Existing raid aborts once. Temporary host absence does not restart a live wave. |
| [BUG-2177](tickets/BUG-2177-space-armada-drops-a-delegated-wave-when-start-a.md) | P1 | [space_contracts.cpp](../mods/coop/space_contracts.cpp) | Validate pending launch separately from the running wave by world, contract, target and leader. Recheck at execution. | Batch START with matching state in both orders and repeat state. One valid launch, no duplicate. Test two on-site guests, takeover, failure and world replacement. |
| [BUG-2206](tickets/BUG-2206-space-finale-loses-the-pending-staff-of-life-if.md) | P1 | [space_finale.cpp](../mods/coop/space_finale.cpp) | Record the Together gift as an obligation of the recipient's world. Consume on confirmed tool flag. Keep cinematic, cargo and mode conditions. | The only Core visitor leaves before reward processing. Eligible recipient gets Staff of Life once on readiness. No transfer on slot reuse or world replacement. Check solo and Rivals. |

## RUN. Adventure leadership and replay (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-run"></a>

**Integration prerequisites** [LIFE](#coop815-life), [PUMP](#coop815-pump), [WIRE](#coop815-wire). **Coordinate edits in** adventure, mirror_fx. [Queue](#coop815-work)

**Fast checks** [adventure_tests.cpp](../tests/adventure_tests.cpp), [npc_tests.cpp](../tests/npc_tests.cpp), [wire_tests.cpp](../tests/wire_tests.cpp).
**Lab controls** `adventure_duo,adventure_shared,adventure_enemies`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2154](tickets/BUG-2154-adventure-a-departed-captain-can-revive-the-lead.md) | P1 | [adventure.cpp](../mods/coop/adventure.cpp) | Filter departed and inactive participants before rescue distance and respawn target selection. | A departed captain's lingering puppet cannot revive or relocate the leader. A present teammate can. Re-entry requires a valid welcome. |
| [BUG-2158](tickets/BUG-2158-adventure-leader-handoff-drops-confirmed-collect.md) | P1 | [adventure.cpp](../mods/coop/adventure.cpp) | Reconcile the latest absolute Collect state including deferred native commits before transferring authority. Restore once on resume. | Pause the future leader after a committed 1 of 2. Promote, resume and collect the second object. Finish at 2 with no duplicate. Restart clears state. |
| [BUG-2159](tickets/BUG-2159-adventure-late-joins-cannot-replay-collect-progr.md) | P1 | [adventure_logic.h](../mods/coop/adventure_logic.h) | Seed replayable absolute counts and goal metadata in the new leader journal during promotion. | After handoff, admit a visitor without further goal updates. Both old follower and newcomer see the same count. Repeat promotion and replay without double credit. |
| [BUG-2162](tickets/BUG-2162-adventure-leadership-changes-let-captains-count.md) | P1 | [adventure_logic.h](../mods/coop/adventure_logic.h) | Preserve credited object IDs by run, act and goal through compaction and handoff. Reconstruct for visitors. | Visit landmark A, change leader twice, revisit A then B. Count stays one until B. Repeat beyond journal capacity and start a new run where A counts again. |
| [BUG-2178](tickets/BUG-2178-an-elected-guest-run-leader-cannot-send-scenario.md) | P1 | [mirror_fx.cpp](../mods/coop/mirror_fx.cpp) | Relay scenario NPC effects, sneak and sprint from the elected mission leader. Keep ordinary Creature and Tribe ownership unchanged. | Host outside, two visitors inside. Guest leader starts and stops all three changes. Observe follower and host on entry. Handoff, departure and self-echo produce no duplicate. |

## EDIT. Adventure authoring and vehicle streaming (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-edit"></a>

**Integration prerequisites** [RUN](#coop815-run). **Coordinate edits in** adv_editor, adventure. [Queue](#coop815-work)

**Fast checks** [adv_editor_tests.cpp](../tests/adv_editor_tests.cpp), [adventure_tests.cpp](../tests/adventure_tests.cpp).
**Lab controls** `adv_editor,adventure_save,adventure_shared`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2149](tickets/BUG-2149-undoing-the-first-act-deletion-puts-new-guest-ma.md) | P1 | [adv_editor_logic.h](../mods/coop/adv_editor_logic.h) | Map newly created marker UIDs back through the deleted act index once. Restore existing UIDs from the recorded mapping. | Delete first, middle and last acts, add markers on a survivor, undo and compare authoritative draft, published chunks and guest reconstruction. |
| [BUG-2167](tickets/BUG-2167-adventure-vehicle-streaming-can-permanently-skip.md) | P1 | [adventure.cpp](../mods/coop/adventure.cpp) | Rotate bounded vehicle batches and preserve distinct targets through recipient coalescing. Handle removals and dead vehicles. | At 15, 16, 17 and multiple batches, all eligible vehicles eventually appear within the planned sweep bound. Churn and delayed apply cannot revive a deleted object. |

## LOBBY. Roles, invitations and party settings (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-lobby"></a>

**Integration prerequisites** [INPUT](#coop815-input), [WIRE](#coop815-wire). **Coordinate edits in** session_glue, coop_ui, adventure. [Queue](#coop815-work)

**Fast checks** [party_tests.cpp](../tests/party_tests.cpp), [i18n_golden_tests.cpp](../tests/i18n_golden_tests.cpp), [adventure_tests.cpp](../tests/adventure_tests.cpp).
**Lab controls** `civ_role_row,adventure_duo,ui_tooltips`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2163](tickets/BUG-2163-reclaiming-a-governor-role-on-reconnect-restarts.md) | P1 | [role_logic.h](../mods/coop/role_logic.h) | Use host authority for uncertain cooldown state or transmit remaining time. Preserve the original timestamp on a legitimate reclaim. | Reconnect during a cooldown. Host and guest agree on reclaim and first valid switch despite clock skew. A real switch still starts a new cooldown. |
| [BUG-2164](tickets/BUG-2164-a-returning-economic-governor-cannot-reclaim-the.md) | P1 | [coop_ui.cpp](../mods/coop/coop_ui.cpp) | Make each role directly reachable on reconnect or restore the verified previous role. Preserve host validation. | Pick economic, reconnect and recover it with an ordinary UI action and response. Military and religious remain selectable. New owner of the slot inherits nothing. |
| [BUG-2172](tickets/BUG-2172-two-unchanged-adventure-invitations-repeatedly-r.md) | P2 | [adventure.cpp](../mods/coop/adventure.cpp) | Keep offers by source. Hold a stable selection, allow deliberate switching and revalidate mission, session and withdrawal at launch. | Two unchanged offers repeated five times do not alternate or spam. A change announces once. Withdrawal cancels a queued selection and a valid other mission can start. |
| [BUG-2156](tickets/BUG-2156-party-difficulty-tooltips-advertise-the-wrong-au.md) | P2 | [i18n.cpp](../mods/coop/i18n.cpp) | Use the production Adventure difficulty rule and active captain count in the help text in all five locales. Preserve existing game balance. | Compare HUD help with 125, 150 and 175 percent for two to four captains. Check solo, Rivals, fixed 200 and ordinary stages in each locale. |

## BOUND. Bounded state and presentation (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-bound"></a>

**Integration prerequisites** [PUMP](#coop815-pump), [LIFE](#coop815-life). **Coordinate edits in** fields, revive, notify, SporeKit. [Queue](#coop815-work)

**Fast checks** [revive_tests.cpp](../tests/revive_tests.cpp), [core_tests.cpp](../tests/core_tests.cpp), [display_fov_tests.cpp](../tests/display_fov_tests.cpp).
**Lab controls** `notify,display_settings,window_layout`.

| Ticket | Priority | First edit | Change to isolate | Required regression and adjacent control |
|---|---|---|---|---|
| [BUG-2137](tickets/BUG-2137-fields-the-host-retains-expired-values-for-depar.md) | P2 | [fields.cpp](../mods/coop/fields.cpp) | Prune expired serial-keyed values at a bounded cadence after all field kinds. Preserve full serial and refresh semantics. | Trace 56 stable objects versus changing high serial bits. Compare transmitted bytes including the four-second refresh. Retained entries plateau under churn. Measure cleanup cost. |
| [BUG-2171](tickets/BUG-2171-expired-revive-cooldowns-accumulate-for-departed.md) | P2 | [revive.cpp](../mods/coop/revive.cpp) | Prune expired deadlines on a bounded host operation without shortening active return penalties. | Churn guest keys through expiry. Rejoin just before and after a deadline with the same key. Different key in the same slot inherits nothing. World reset clears all. |
| [BUG-2194](tickets/BUG-2194-repeated-co-op-warnings-can-stay-invisible-indef.md) | P2 | [notify.cpp](../mods/coop/notify.cpp) | Refresh a matching live card or re-enqueue a still-valid warning after eviction. Preserve visible and waiting limits. | Retry every two seconds after four then five newer notices. Warning returns once after eviction. A live duplicate refreshes. An invalid prompt cannot return. |
| [BUG-2195](tickets/BUG-2195-a-covered-notification-expires-during-a-long-gap.md) | P2 | [notify.cpp](../mods/coop/notify.cpp) | Pause expiration by actual covered duration independently of capped animation steps. Do not pause unrelated prompt validity. | Compare one eight-second covered gap and eighty 100 ms steps. Equal remaining lifetime after uncover. Cards created during coverage and invalid prompts behave correctly. |
| [BUG-2192](tickets/BUG-2192-turning-borderless-off-cannot-restore-the-window.md) | P1 | [sporekit/focus.cpp](../sporekit/focus.cpp) | Capture original placement before changing window style or retain a verified fallback. Preserve the original across retries. | Fail the first placement read, retry and turn borderless off. Style, rectangle and monitor restore correctly. Repeat normal toggle and failed recovery on a disposable window. |
