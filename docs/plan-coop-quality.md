# SporeCoop reliability and architecture work plan

Implementation handoff for the co-op mod on `main` at `99cfca9bbf867ac06555d834dbc153f9df73d4d8`
(0.8.14). The review at `a32a13af` adds twelve open tickets on the same code. This document
proposes implementation and acceptance tests. No fix or gameplay result is claimed here.
Paths to mod sources below are relative to `mods/coop/`. Other paths start at the repository root.

## Start and evidence (2026-12-27, plan/coop-quality-99cfca9b)
<a id="quality-start"></a>

1. Read `AGENTS.md`, `docs/01-architecture.md`, `docs/04-netcode.md`, `docs/06-testing.md` and
   the relevant area of `docs/re/`. Inspect `git status -sb`, `git worktree list`, sibling branches,
   `out/findings.md` if present and `git diff --stat main...plan/coop-quality-99cfca9b`.
   Check for fixes already applied since the review. Preserve local changes and existing worktrees.
2. If main still points to the reviewed commit, create an isolated implementation branch **once**.
   Run from the primary checkout. On resume, enter the existing worktree and inspect its log first.

```bash
git worktree add -b fix/coop-quality ../SporeCoop-wt/fix/coop-quality plan/coop-quality-99cfca9b
cd ../SporeCoop-wt/fix/coop-quality
git log --oneline 99cfca9b..HEAD
python3 tools/tickets.py show BUG-2120
```

   If main has moved, branch from that main and inspect `git log --reverse --oneline
   99cfca9b..plan/coop-quality-99cfca9b`. Carry over missing documentation only, resolving ticket
   IDs by subject before regenerating the index. Keep fixes already upstream. Compare with
   `refactor/slim-architecture` by specific idea or test. Its history diverges from this base.
3. Record the baseline SHA, toolchain, supported build, build flags, initial gate failures and the
   output of the verification commands at the end. Keep raw logs in an ignored local directory.
   Local review material, if present, lives in the **primary** checkout under
   `out/review-main-99cfca9b/{review.md,checks,results,metrics}`. It is optional.
   `MATCH` there means the old observation repeated, including failures. Some probes copy handlers
   or pin a SHA. Port the failing input to a test that calls production code on the current tree.
4. For each row below, run `python3 tools/tickets.py find <symptom>` and read the linked ticket.
   Start with the smallest failing example and a nearby passing control. Change one factor at a time.
   Record the earliest divergent event and the final user-visible result. If reproduction fails,
   verify that the test can detect a planted fault, check build/role/order/clock and document uncertainty.
   Keep working on independent items. After two or three failed attempts revisit the initial assumptions.

**Suggested sequence.** Start with A1 and the interrupted 201-colony test from B4. Complete A, then B
in dependency order. C and D can be done independently in separate commits. E follows stable behavior.
F compares the integrated result. Use separate changes for new behavior and subsequent code movement.

| Work | Ticket | First acceptance signal |
|---|---|---|
| A1 | [BUG-2120](tickets/BUG-2120-civ-a-credit-can-supersede-an-adopted-wallet-wai.md) | 23,600 after adoption, credit and reload |
| A2 | [BUG-2121](tickets/BUG-2121-space-rivals-a-loading-status-can-let-a-budget-r.md) | 100,000 survives a different host world loading |
| A3 | [BUG-2122](tickets/BUG-2122-rejoin-a-temporary-read-failure-at-first-join-re.md) | Recovered read uses the same remembered identity |
| B1 | [BUG-2127](tickets/BUG-2127-space-a-quick-slot-change-can-carry-the-old-rost.md) | Slot B retains 222 when slot A contains 111 |
| B2 | [BUG-2123](tickets/BUG-2123-space-the-layout-cache-stops-tracking-new-coloni.md) | Every accepted colony keeps its layout across reload |
| B3 | [BUG-2125](tickets/BUG-2125-space-multi-tick-restore-forgets-earlier-success.md) | Earlier successes and failures survive a wait |
| B4 | [BUG-2124](tickets/BUG-2124-space-a-repeated-restore-reply-can-complete-the.md) | A duplicate acknowledgement cannot finish the next batch |
| B4 | [BUG-2126](tickets/BUG-2126-space-an-older-guest-acknowledges-a-second-colon.md) | An old peer cannot silently shorten a protected roster |
| C1 | [BUG-2128](tickets/BUG-2128-space-the-first-spice-pickup-after-a-reload-can.md) | Both sides converge to 2 after picking up 10 of 12 |
| C2 | [BUG-2129](tickets/BUG-2129-cell-continuous-snapshots-can-stall-chat-and-rel.md) | Chat and food arrive during continuous snapshots |
| C3 | [BUG-2130](tickets/BUG-2130-net-first-player-pose-can-be-sent-ahead-of-the-w.md) | The first pose is observable after WELCOME |
| D | [BUG-2131](tickets/BUG-2131-build-installer-can-stay-stale-after-an-included.md) | A header change alone rebuilds Setup |

### Invariants for every change

- Use isolated, muted, headless lab copies for GOG 2024 / Steam EP1 (`dc04aee5`).
  Avoid the personal installation, lane 8, busy lanes and all real player profiles. Never edit the
  loaded save slot. Use distinct test slots, test identities and synthetic failure injection.
- Keep UI creation, resource writes, spawns, destruction and saves outside Present via the existing
  outside-frame mechanisms. Revalidate `game::live_ref` with `game::alive` and use deferred destruction.
  Store values and stable IDs across frames. Verify ABI, symbols and ownership before touching hooks.
  Keep a single hook per target, preserve `savestrip` and close every swap, including mark zero.
- Assign each new state to its session, world, player or explicit lifecycle boundary and register it
  with the existing lifecycle macros. Use `CALL_GUARD` for recursion. Test disconnect, slot switch,
  rejoin with a reused player ID and cancellation of work scheduled in an old epoch.
- Keep one owner of each mutable value. Capture input, compute a decision, then execute its effect
  only after checking the destination is still current. Keep diagnostics free of personal paths,
  names and identity tokens. Use existing translations for player messages and add missing keys.


## A. Balance and identity (2026-12-27, plan/coop-quality-99cfca9b)
<a id="quality-identity"></a>

### A1. BUG-2120. Serialize the guest wallet

- Start in `civ_wallet.cpp` (adoption, report, receive and tick, especially 683, 722 and 831)
  and `civ_wallet_logic.h`. Reproduce in Together with own money. Begin at 2,500. During the editor,
  adopt 23,500 through the host store, then deliver `K_SET(2,23500)` and `K_ADD(3,100)`.
  Today the newer sequence can be reported with 2,600. The host records a fictitious 21,000 expense.
- Use one small, portable state machine for immediate and deferred input. Track the newest accepted
  sequence separately from the last balance actually committed. A newer SET replaces the pending
  base and older operations. Fold later credits in order with `civwallet::stored_money` at each step.
  Preserve local spending when there is only a delta. Bound buffered work and obtain an authoritative
  resync on overflow. Global sequence gaps from other players are legal. Preserve first synchronization.
- Only apply to a live Civ player in Civ mode, even if an editor leaves a non-null pointer. Apply once
  before emitting `K_REPORT`. Reject duplicates, stale reports and input for an old world.
  Check missing player, credit just before the return tick, two credits, a later SET, cap/rounding,
  no credit (23,500), an old sequence 1 report, two saves and a reconnect. Assert 23,600 on the
  guest, in the host ledger and after reload. Extend `civ_own_money`. Run `civ_own_money_merge`,
  `civ_own_money_old`, `civ_guest_editors` and `civ_transfer_ui` as controls.

### A2. BUG-2121. Decide if a Space wallet belongs to this world

- Trace `host_world.h`, `coop.cpp` (`guest_space_other` and `own_world::space_other`),
  `space_ext.cpp` and `space_rivalry.cpp` around 739, 1008, 1043 and 1353.
  With distinct saves and an unknown guest budget, deliver host Load, resume the host and process
  `K_ASK`. Deliver `K_SET` before the next host `PlayerState`, then reverse this order.
- Make one decision from known world identity and transition state. Distinguish same, different and
  unresolved. Retain evidence of a different world during Load. Require current positive evidence
  before applying money. Check request, response and deferred execution. Discard stale work and
  request a fresh budget once the host world is known. Use the save identity from WELCOME or
  the host-world announcement. Space positions identify star systems, so they cannot identify saves.
  Scope the new policy to the affected writes before changing shared helpers. Preserve initial joins, same-world editors and legitimate slot changes.
- Extend `space_own_rivals`. In different worlds 100,000 must remain at 16, 32 and 60 ms.
  In the shared-world control 58,234 must eventually apply. Include repeated Load, adventure, host
  return, old peer and reconnect. Run `space_save_change`, `space_rival_away` and `space_own_save`.

### A3. BUG-2122. Preserve remembered progress across read failures

- In `rejoin.cpp` follow `disk_load`, `disk_find`, `token_for_join`, `join_token` and `clear(true)`
  back to the join caller in `session_glue.cpp` around 2225. Restart with two remembered hosts, an empty in-memory slot and one
  simulated read error. Recover the file before leaving. Verify the original host-side progress on
  this join and on the next process start, and the unaffected second host.
- Read one consistent file image per attempt. Search canonical, trimmed and raw forms in order.
  Distinguish missing entry, missing file, corruption and unreadable file. Respect a valid session
  or crash-recovery identity. For a transient failure schedule a bounded retry without blocking a
  frame or sending a new identity. On exhaustion keep the file intact and offer a retry.
  Cancel on a different host, name, profile or explicit leave. Preserve the existing exit write guard.
- Test recovery, persistent failure, cold first join, legacy spelling, damaged file and exit-only
  failure with a fake reader and the real lookup path. Add a two-process restart case. Use
  `rejoin_loop`, `rejoin_saved_puppet` and `own_progress_rejoin` for surrounding coverage.

## B. Space persistence and restoration (2026-12-27, plan/coop-quality-99cfca9b)
<a id="quality-restore"></a>

Keep one last complete snapshot per owner. Separate it from incoming data and restoration progress.
The host may replace it only with a complete report for the verified slot and player after the matching
restore completes. Handle a legitimate empty roster explicitly. A timeout, partial report, unknown
slot, oversized encoding or unsupported peer must leave a recoverable prior snapshot. Test a save and
process restart at every interruption point, including after the first acknowledgement.

### B1. BUG-2127. Bind a store to the right slot before import

- Reproduce with A/planet containing 111 and B/planet containing 222, same player and display name,
  no observed menu, 0.2 s after the previous lookup. Compare 1.2 s. This timing is synthetic.
  Instrument actual anchor, slot readiness and store transitions in the lab before claiming reachability.
- Inspect `store.cpp` (`tick` and `after_save`), `kept_disk.h`, `space_kept.h` and
  `space_map.cpp::host_disk_sync`. Pass the normalized value of
  `pstore::world_of_game_key(world::current_game_key())` from the world owner. Resolve it at the
  transition and before import/save even inside the one-second poll interval. Keep the normal fast path.
- Distinguish first binding of an unresolved snapshot, same-slot reopen, actual slot change and
  unreadable store. Keep imports and writes on hold until identity is known. Associate imported data
  and queued writes with full slot, epoch and open generation. Preserve valid session data on a simple
  reopen. Keep the synchronous Save & Quit write (BUG-2005). On a real switch prevent old values
  from reaching the new slot, including deferred writes.
- Assert both original IDs and their layouts after two saves and independent reloads. Include the
  BUG-2111 case with an unchanged open serial, menu return, no path yet and recovery from read failure.
  Extend `space_kept_key` and `space_save_change`. Run `space_load_follow` and `space_kept_own_save`.

### B2. BUG-2123. Reconcile layouts and publish a complete snapshot

- Reproduce through admission at `space_map.cpp` around 535 and 2282, then the real save callbacks.
  Check 199, 200, 201, 249 and 250 distinct colonies. Replace a full 200-entry roster with one new
  planet in the same epoch. Expect one matching layout. Check layout content as well as ID counts.
- Give active layouts their own bound matching the supported roster. Preserve separate partner and
  shared queue limits. Admit early layout parts in bounded staging. Reconcile removed IDs only when
  the complete roster has been accepted. Exercise reordered parts, duplicates, real removal, a missing
  last part and multiple players. Wait for B4 completion before accepting a shorter replacement.
- Inspect `space_logic.h` around 2299. Make a partial pack explicit instead of silently stopping at
  16 parts. Stage all linked records before committing any. Exercise record and total size boundaries
  (256 KiB and 8 MiB, including encoding overhead) through `put_checked` and `encode_checked`.
  Test just below, at and above the limits. Preserve the previous readable file and coherent in-memory
  snapshot on failure. Surface a translated, rate-limited failure and verify a later valid save.
  Extend `space_editor_colonies` and `space_colony_rejoin`. Preserve BUG-2114 and BUG-2115 controls.

### B3. BUG-2125. Resume the guest task without replaying effects

- In `space_map.cpp` around 1106 and 1317, keep the immutable input, waiting IDs, completed IDs,
  accumulated failures and final reply for the current transfer. Only waiting items run on the next
  pass. Duplicate completed work returns the cached result. Suppress duplicates while work is active.
  Bound reply history and invalidate the task on slot, session, owner or epoch change.
- In a 200-ID batch let 20 fail and 10 wait, then complete 10. The final reply must still report 20.
  Test a wait alone, a complete duplicate and a replay during the next batch of a 201-ID transfer.
  Count attempts separately from successful effects. Expect 201 distinct successful effects in the
  all-success case. Exercise fallback handling for true failures and inspect the restored cities.
  Use `space_colony_rejoin`, `space_colony_crash`, `space_session` and `space_session_npc`.

### B4. BUG-2124 and BUG-2126. Correlate replies and support older peers

1. In `space_map.cpp` trace `send_kept`, `kept_roster` and `on_kept` with `space_kept.h::begin/done`.
   Test a first completion at 9.95 s, retry at 10.01 s, first reply, duplicate reply, then a waiting
   planet 201. Save and restart **before** 201 becomes available. Require 201 protected IDs throughout.
   Include a dropped reply, wrong batch, unrelated player, old connection and late reply after cancel.
2. First verify whether one bounded request covers the entire supported roster. Even then guard against stale replies. For multiple batches prefer a stable transfer ID plus batch index echoed in the reply. A retry changes send time only.
   Scope progress to the current peer, session, slot, epoch and immutable roster. Validate the exact
   outstanding batch and its failure list before advancing. Separate retries from starting a new
   operation. Check other users of `KeptStore` before changing shared semantics. Accept a fresh
   complete report only after the last matching reply. Retain data on timeout or final failure.
3. Ship sender, receiver and compatibility rules together. Both 0.8.13 and 0.8.14 advertise Space
   1.13. If correlation needs new bytes, prefer an optional tagged suffix in `wire/space_map.h`, negotiated per peer through
   `net::compat::has_minor` and `net/messages.def` (next available compatible minor, currently 1.14).
   Keep legacy encoding intact for unnegotiated traffic. If adding kinds, update `net/space_kinds.def`
   and the direction checks. Test exact old and new bytes, truncation, malformed tails and dispatch
   in `tests/wire_tests.cpp` and `tests/validate_tests.cpp`. Use directed sends.
4. For an old guest, first test a simpler single legacy request with both actual historical readers.
   A count of 250 fits a byte and the estimated 1,004 bytes fit `Connection::kMaxSingle` (1,163).
   Verify every limit including the failure reply, admission and subsequent roster. Enable this only
   where compatibility and safe completion are demonstrated. Keep the original 200-ID encoder and
   its golden bytes for the ordinary legacy path. Without proof, keep legacy behavior
   for safe sizes and block unsafe restoration with a clear warning while retaining the entire roster.
   An untagged reply cannot identify a later batch. Protect against delayed replies across retries.
5. A new guest must handle old untagged requests, exact replays and a different second batch from
   0.8.14. An old host that already dropped the tail cannot be repaired by a guest. Record this limit.
   Add a dedicated mixed **Space** lab case in both directions with 0.8.13, 0.8.14 and the candidate,
   plus a new host with simultaneous old and new guests. Test 200, 201, 249 and 250 IDs. Inspect
   guest ownership, layouts, the host save and the next rejoin. General mixed-version cases alone
   miss this path. Correct documentation claiming unconditional full restoration.
6. After a real format change run `python3 tools/msg_manifest.py lock`, `python3 tools/msg_manifest.py docs`,
   `python3 tools/msg_manifest.py check` and `python3 tools/msg_manifest.py --self-test`. Inspect generated
   diffs. Reserve `lock --rebase FAMILY "reason"` for demonstrated byte-preserving changes.


## C and D. Synchronization, scheduling and builds (2026-12-27, plan/coop-quality-99cfca9b)
<a id="quality-delivery"></a>

### C1. BUG-2128. Reconcile the first spice pickup

- In `space_planets.cpp` around 165, 191, 338 and 410, reload after one second with three cities
  and 12 units in the first. Collect 10 before the first update. Compare an unchanged world with
  a changed neighboring city. The first case currently returns to 12 in the model.
- Invalidate the host's change suppression on a new epoch. Send a complete first baseline to a
  joining player even when amounts match the last transmission. Observe a guest's starting value
  in the current epoch and retain only locally observed deductions until the matching city is
  reconciled. Never subtract a cached prior-world amount (BUG-1039). Handle an already reflected
  pickup, repeated parts, out-of-order parts, a missing baseline and reconnect without double charging.
- Extend `space_colony_spice`. Check that both cities show 2, the guest receives exactly 10 once,
  and a later update and reload preserve the result. Include no pickup, a second pickup, cap,
  late join, remote city and a multipart snapshot. Run `space_spice_rivals`, `space_spice_away`,
  `space_spice_cap` and `space_spice_mirror`. Optimize scans only after these checks.

### C2. BUG-2129. Guarantee progress for eligible reliable work

- In `tests/sim_chaos_tests.cpp` exercise the actual frame order
  `update_receive -> stage enqueue -> send_state -> flush_now`. The old simulation that enqueues
  after `maybe_tick` misses the failure. At 125 ms per frame for ten seconds without loss, run
  588 and 900 cells with two and four players. Enqueue a 300-byte UTF-8 host chat followed by a short chat
  and five `MSG_CELL_FOOD`. The old path leaves all seven queued until streaming stops.
- Keep scheduling policy in `net/session.cpp::flush` and packet capacity, window and due checks in
  `net/connection.cpp::build_packet`. First try reserving a packet **inside** the normal burst for
  eligible reliable work after the first pose packet. Fall back to ordinary packing if none is due.
  Preserve the 42/128 burst selection, up to 64 additional unreliable packets, 1,200-byte MTU,
  `kRelWindow`, prompt ACKs and retry timers. Avoid a second flush and premature snapshot drops.
- Require delivery of all seven during streaming, once each. In the 900-cell baseline keep 5,200
  chunks and 80 poses per guest. Check 240 bytes, 250 cells and 66 ms separately, then sustained
  traffic, loss and the existing 1.5 Mbit/s bottleneck. Record maximum queue age and delivery latency.
  Extend `chat_long` for host-to-guest traffic with `frame.limit 125` and restore `frame.limit auto`
  in cleanup. Verify visible chat, food and actual snapshot density. Run `cell_coop` and `cell_slow_link`.

### C3. BUG-2130. Deliver the initial pose after WELCOME

- Reuse C2's packing choice for one joining peer. Inspect `net/session.cpp` around 988, 1095 and
  1386. Track the reliable range occupied by WELCOME including fragments. Queue it first and keep
  only the freshest pending initial pose. Exercise loss and reordering. If ordering alone fails,
  use `next_rel_id` and `rel_acked` to release the held pose safely. Measure the join-only latency.
  Keep the pre-WELCOME receive filter (BUG-1801) and the connected-player same-frame path intact.
- Process HELLO and exactly one pose in one frame. On a zero-latency link require one connection
  and one usable pose within three 16 ms frames, without another pose. Repeat with fragmentation,
  first packet loss, reordering, peer removal and immediate rejoin. Check two peers in different
  handshake phases. Verify the first visible partner location in a dedicated lab case.
- Run `make unit-net` and `make unit-cpp`. Exercise sequence wrap past 65,536 with the 10 ms RTT
  and 100 ms retry control. Preserve zero extra frame age at 16/33/66 ms for established peers.
  Run `cell_reload_join`, `civ_other_world_slowjoin` and `party_rejoin_net`.

### D. BUG-2131. Make incremental installer builds trustworthy

- Inspect `Makefile` around 100. Compile every setup source to a dedicated object using `-MMD -MP`
  and load the resulting dependency files. Preserve `SETUP_VERSION`, rebuild on version changes,
  retain resource/manifest dependencies, Windows entry point, static linking and libraries.
  Keep separate flags and object paths for installer, updater and tests.
- In a disposable archive of the **candidate**, build clean, then rebuild unchanged. Introduce
  `#error` in `updater/winupdate.h` there. `make build/SporeCoopSetup.exe` must now fail. Restore
  the file, repeat with a transitive dependency, a version change and a resource change. Confirm
  an unrelated header does not cause a relink. Check both test targets and a final no-op build.
  Automate this regression on the checked-out revision. `make test-win` builds the binaries.
  Execute `win_unit` in the isolated lab for Windows runtime coverage.

## E. Refactor with observable boundaries (2026-12-27, plan/coop-quality-99cfca9b)
<a id="quality-architecture"></a>

Establish the post-fix reference before moving code. Work in the following small slices, preserving
the corrected observable behavior after each. Prefer ordinary functions, value types and existing
registries. Add an interface only for a demonstrated second implementation or a necessary test seam.

### E1. Measure and remove concrete cycles

Build with identical tools and flags before and after. From fresh mod objects, use `llvm-nm` to map
each external definition to its defining translation unit and each undefined reference to its user.
Exclude self-edges, external libraries and ambiguous definitions. Deduplicate directed edges, report
reciprocal pairs and largest strongly connected component, then repeat without `coop.cpp`,
`game.cpp` and `session_glue.cpp`. Preserve a TSV of caller, callee and symbols. Validate the script
on a tiny known cycle and a one-way pair. Use compiler dependency files separately for include costs.

The original Linux-hosted cross-build measured 140 objects, 1,532 directed edges, 191 reciprocal
pairs and a largest component of 114 (98 after exclusions). Counts depend on flags and extraction.
Recompute on both revisions with the same script. Check these directions one pair per commit.

| Dependency to remove | Change | Protect |
|---|---|---|
| `store.cpp -> world.cpp` | Finish B1 by passing a resolved slot value at the existing orchestration boundary. Keep filesystem operations and codecs unaware of world discovery. | Load, save, failed read, adoption and reopen |
| `creations.cpp -> species_line.cpp` | Compute the applicable immutable lineage keys once for the save operation and supply them to the save-key decision. Keep `creations::mine` queries on the lineage side. | Guest species, five transferred sets plus description, editor return, temporary-key stripping |
| `space_map.cpp -> spacecoop.cpp` | Supply the results of `events_and_eco_ui_enabled` and `active_map_events` as a short-lived read-only input to the map operation. Keep the city synchronization request flowing toward the map. | Map events, sell/demolish, immediate city upload and rejoin |

Inspect **all** symbols on each edge first. Resolve remaining calls before marking the pair removed.
Check for an equivalent cycle through a new helper or callback. Document an unresolved edge and its
owner if removing it would change behavior. Preserve the existing independence of `net/` from game
objects, UI and stage implementations. Add focused dependency checks with a failing fixture.
Avoid using raw line counts or a smaller graph as the sole acceptance criterion.

### E2. Contain global state and preserve frame order

- Start with `coop_state.h` and its consumers. List each affected variable, writer, readers,
  lifetime, reset event and thread. Move wallet, restoration and join state to their actual owners
  first. Keep private implementation details in the owning translation unit. Pass narrow values
  or immutable views to readers. Move groups by lifetime. Avoid a replacement global context.
- Keep `coop.cpp` responsible for composition and phase order. Add a sequence test around
  `frame_observe -> frame_receive -> frame_votes_and_ui -> frame_world_ticks -> frame_send_totals
  -> frame_local_update -> frame_stage_ticks -> frame_send_state -> frame_drive`. Include urgent ACK,
  fresh state and the single normal flush. Preserve phase timing, exception guards and teardown.
- Make one pass over headers. Check redundant `space_ext.h` imports in `cellsync_internal.h`,
  `tribe_internal.h` and Tribe sources. Use forward declarations for pointer-only `net::Session`
  uses in `rivals.h` and `spacecoop.h` where valid. Compile changed public headers alone and their
  real consumers. Compare touched-header rebuild sets and clean builds. Keep required complete types.

### E3. Split the Space message handler along existing protocol boundaries

1. Inventory the roughly 1,075-line `spacecoop::on_message` at the reviewed revision. For every kind
   record sender, direction, validation, relay, target, reliability, ordering, side effects and reply.
   Include the extension path through `space_ext.cpp`. Capture representative packet bytes and effect
   traces for host, guest, wrong sender, wrong world, duplicate and truncated input before extraction.
2. Keep common origin, direction, world and relay checks at the existing entry point. Move one cohesive
   family per change, starting with the simplest read-only decision. Decode to values, decide, then
   perform game actions in the right phase. Reuse the feature registry and manifest. Do not register
   a second handler for the same range. Assert exactly one dispatch and the original relay behavior.
3. Keep wire bytes, hooks, settings, commands and lifecycle registration stable. Compare the before
   and after traces, including rejected packets. Finish each slice with unit checks and the affected
   lab scenarios. Update `docs/01-architecture.md` with ownership, dependencies and frame ordering.

### E4. Optimize measured costs and remove obsolete paths

- Use the same input, compiler, allocator, warmup and seeds. Record counts, bytes, mean and p95/p99
  time over repeated runs and compare real frame phases separately. Historical model counts are
  1,569 allocations for Cell 900/three guests, 11,331 on Space host over 60 unchanged frames with
  250 colonies and 8,850 on the guest across six full scans. These are reference measurements.
- First build one index of stable city IDs per processing frame or batch in `space_planets.cpp`.
  Coalesce lookups while preserving wire ordering and pickup semantics. Invalidate on world change.
  Avoid caching engine pointers across frames. Test 0, 1, 200, 250 and synthetic 1,000 colonies,
  unchanged, one changed and all changed. Compare scans, allocations, bytes and resulting balances.
  Prefer a measured reduction without increasing latency, traffic or peak memory. Separate any
  protocol optimization into its own compatibility review.
- Check the F9 proposals path against the typed accessors, including stale local data and translations.
  Replace obsolete parser tests with these cases before deleting an unused parser. Check callers,
  debug commands and generated registrations. Review fix switches individually using
  `python3 tools/fix_retire.py list` and `python3 tools/fix_retire.py check`. Respect keep lists,
  release age and recorded switch-off failures. Keep retirement separate from bug fixes.


## F. Gates, handoff and recovery (2026-12-27, plan/coop-quality-99cfca9b)
<a id="quality-gates"></a>

**Per ticket.** Add the regression to the existing unit target and a gameplay case under
`tools/tests/coop_*.py` using `twoinst.start`, registered in `tools/tests/suite.py` where applicable.
The named lab cases in A through D exist at the baseline. Their new variants are work to implement.
Capture a real FAIL on the baseline with the new test, or with the specific fix disabled, and a PASS
on the same input after the change. Use the existing fix registry for a safe, independent switch where applicable.
Keep destructive failure injection confined to test fixtures. Use `no-fail-run` with an explicit
reason only for eligible static or engine-internal cases. Counters supplement observations of player
state, disk contents and remote outcomes. Check that a run used the intended DLL and both roles.

**Per slice.** Save the previous verified SHA. Run impact analysis against it and cumulatively
against the reviewed base (substitute the actual starting main if it advanced). Run the named cases
and the affected tests. For timing-sensitive cases also use `--repeat 3 --until all`. Retain the first
failure including its logs. Resolve every crash, hang, unexpected exit, fault, hook error, swap guard
or lifecycle residual before reporting PASS. Inspect both instances.

```bash
git diff --check
python3 tools/lab.py impact --base 99cfca9b --why
python3 tools/refactor_oracle.py --verify
python3 tools/msg_manifest.py check
python3 tools/ratchet_lint.py
python3 tools/static_guard_lint.py
make -j"$(nproc)"
make test
make test-win
python3 tools/lab.py run win_unit --skip 1,8 --lanes 1 --retry 0 --cold
python3 tools/lab.py run civ_own_money,civ_guest_editors,civ_transfer_ui --skip 1,8 --lanes 2 --retry 0 --cold
```

`--lanes` is a count. Keep lane 1 (real install) and lane 8 excluded. Add busy lanes to `--skip` and check lab isolation before starting.
Choose the named set for the current slice. Keep sanitizers enabled. The static oracle checks exact
wire tables. For B4 inspect the intentional delta against `tests/refactor_baseline.json` separately.
Update only the reviewed expectations justified by the new format and tests. Preserve all unrelated
entries. Document any lifecycle migration explicitly. Never recapture a changed tree just to pass.

**Commit and resume.** Commit completed pieces locally in English. Mention the affected ticket IDs
in fix commits. Record the real branch, commit hashes, test names, cause, fix, FAIL/PASS run IDs,
residual limitations and `fixed_in: unreleased` when verified. Keep incomplete tickets open. Move
resolved entries from `docs/known-issues.md` to `docs/archive/known-issues-2026.md` once all linked
tickets close. Regenerate the index and inspect union merges. A short local checkpoint should include
the last verified SHA, changed files, test IDs, remaining risk and exact next action. If a slice
regresses, isolate it against that SHA in another worktree. Revert only the offending implementation
commit on the topic branch as needed. Keep protocol changes together and preserve test data for diagnosis.
Check that old snapshots still load before any rollback affecting persisted state.

**Final integrated verification.** Repeat a clean build, unit/sanitizer and Windows gates on the
candidate. Run both lab suites for this broad change. Check earlier regressions including species
transfer, distance ordering, own-world editors, refunds, double saves, store size refusal, sequence
wrap, same-frame state, translations and incremental compilation. Include two and four players,
Together and Rivals, host/guest role changes, editors, disconnect and reload. Run the impacted
stage cases explicitly when the suite does not cover an edge.

```bash
python3 tools/tickets.py index
python3 tools/tickets.py check
python3 tools/docs_lint.py
python3 tools/lab.py run smoke --skip 1,8 --lanes 3 --retry 0
python3 tools/lab.py run full --skip 1,8 --lanes 3 --retry 0
git diff --check 99cfca9b..HEAD
git status -sb
```

Deliver a table with one row per ticket (state, failing input, expected/actual, evidence, SHA),
a before/after table for dependencies, allocation counts, time, traffic, DLL size and rebuilds,
plus outstanding uncertainties and unrun cases. Identify the last verified commit. Stop at the
local implementation branch for review. Merging, publishing, tagging, version changes and releases
are separate tasks.
