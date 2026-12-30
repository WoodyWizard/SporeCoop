# SporeCoop 0.8.15 repair and architecture plan

**Start with [LAB](plan-coop-0.8.15-tickets.md#coop815-lab).** Confirm that a worker dying on the second of three cases fails the entire run.
Then protect existing saves before changing the feature collectors. Use the
[107-ticket implementation matrix](plan-coop-0.8.15-tickets.md#coop815-work) as the work queue.
It lists the first file, intended outcome, counterexample, nearby controls, prerequisites and test
targets for each change. This document explains how to combine those changes, verify them and recover
from a failed integration.

The scope is `main` at `c4c41e0d4f55cee52033461554f051a0e8eb1793`, version 0.8.15, plus the
107 review reports BUG-2132 through BUG-2238 at `review/main-c4c41e0d` revision `7bc47341`.
The 29 packages and priorities are proposals. All 107 were open at planning time. Game frequency
and severity are uncertain for simulated edge cases. Treat each as a hypothesis to confirm on the
implementation base. Keep the original evidence and any contrary observation.

## First session and resumption (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-start"></a>

1. Read [repository rules](../AGENTS.md), [architecture](01-architecture.md), [networking](04-netcode.md),
   [testing](06-testing.md), [pipeline](10-dev-pipeline.md) and relevant `docs/re/` material. Inspect
   `git status -sb`, `git worktree list`, `git branch -v`, sibling fixes and `out/findings.md` if present.
   Keep unrelated edits, existing worktrees and running lanes intact. Check the current version at
   `mods/coop/coop.cpp`. Never apply the older [0.8.14 plan](plan-coop-quality.md) wholesale.
2. From the main SporeCoop checkout check for drift. If `main` still equals the reviewed revision
   and the implementation branch is new, the following creates a separate starting point that
   includes the tickets and both documents. Run creation only once.

```bash
git rev-parse main
git diff --stat main...plan/coop-quality-c4c41e0d
git diff --exit-code c4c41e0d..plan/coop-quality-c4c41e0d -- ':!docs'
git worktree add -b fix/coop-815-integration ../SporeCoop-wt/fix/coop-815-integration plan/coop-quality-c4c41e0d
cd ../SporeCoop-wt/fix/coop-815-integration
git status -sb
python3 tools/tickets.py show BUG-2176
python3 tools/tickets.py find 'lane'
```

3. If `main` moved, branch from the new `main` instead. Compare each ticket against current code,
   existing fixes and other branches. Import only missing review documentation. Match by title,
   cause and reproduction when IDs collide. Repair links and archive entries before regenerating
   the index. Record an old-to-current ID mapping and avoid reopening resolved issues. Verify
   a claimed upstream fix with the same failing input. If the integration tree already exists,
   resume from its last accepted commit and inspect its diff first.
4. Capture build SHA, source diff, compiler versions, test selection, current failures and timing
   baseline in an ignored directory such as `out/repair-815/`. The original checkout may also contain
   `out/review-main-c4c41e0d/` with `review.md`, `followup/`, `systems/`, `modules/`, `architecture/`
   and `metrics/`. Those local probes often extract just a function. Their `MATCH` reproduces the
   original observation, including defects. Port the inputs into tests of current production code.
   The matrix and tickets suffice when the local material is absent.
5. For a new item, run `python3 tools/tickets.py show BUG-NNNN` and run `python3 tools/tickets.py find`
   with a relevant symptom or function. Track progress in the ticket and an optional local ledger.
   Record package, ID, owner, pre-fix SHA, failing run, control, fix SHA, passing run, integration
   SHA, outstanding risk and rollback point. On resume check Git and the ticket before trusting a row.

**First checkpoint.** Use synthetic lanes, fake processes and temporary result directories.
Reproduce the selection of reserved lane 8, nonpositive or empty selection, and the incomplete
one-of-three success separately. Repair in order 2176, 2175, 2174. Run `make unit-lab unit-verdict`.
Complete [CHECK](plan-coop-0.8.15-tickets.md#coop815-check) with `make unit-lint`. Confirm the new case arguments reach their intended functions.
Run a fresh negative control with the corrected runner against the old gameplay code. An old runner
that skipped a case cannot establish a baseline for that case.

## Sequence and ownership (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-order"></a>

The matrix order is a serial execution path. For concurrent work use its prerequisite column and
the shared files below. Design tests early. Land a dependent fix after the prerequisite behavior
is verified in the integration tree. A low-priority independent cleanup must not delay urgent work.
If a package is partially blocked, record which contracts are already proven, run unaffected tasks
and repeat joint tests when the missing prerequisite lands.

| Track | Integration sequence and handoff |
|---|---|
| Evidence | [LAB](plan-coop-0.8.15-tickets.md#coop815-lab) then [CHECK](plan-coop-0.8.15-tickets.md#coop815-check). The first live test is allowed only with working selection and complete result accounting. |
| Existing data | [READ](plan-coop-0.8.15-tickets.md#coop815-read) → [BIND](plan-coop-0.8.15-tickets.md#coop815-bind) → [LIMIT](plan-coop-0.8.15-tickets.md#coop815-limit) → [ADOPT](plan-coop-0.8.15-tickets.md#coop815-adopt). Establish binding before [SAVE](plan-coop-0.8.15-tickets.md#coop815-save), [WORLD](plan-coop-0.8.15-tickets.md#coop815-world) or [MAP](plan-coop-0.8.15-tickets.md#coop815-map). Within ADOPT, the village picker must respect reservations before transfer is tested. |
| Lifetime | [LIFE](plan-coop-0.8.15-tickets.md#coop815-life) and [PUMP](plan-coop-0.8.15-tickets.md#coop815-pump) can be prepared separately. Integrate them together before [EXIT](plan-coop-0.8.15-tickets.md#coop815-exit). Confirm the new object validation before pack teardown. [INPUT](plan-coop-0.8.15-tickets.md#coop815-input) shares the queue changes. |
| Protocol | [WIRE](plan-coop-0.8.15-tickets.md#coop815-wire) precedes changed layouts. Verify [POSE](plan-coop-0.8.15-tickets.md#coop815-pose) against LIFE. [STATE](plan-coop-0.8.15-tickets.md#coop815-state) handles row identity and completeness. SAVE uses only a local reliable boundary unless new evidence requires a protocol change. |
| Economy | [BAL](plan-coop-0.8.15-tickets.md#coop815-bal) before [BUY](plan-coop-0.8.15-tickets.md#coop815-buy). Host owes, guest reconciles, then buyer pays. BIND and EXIT also precede BUY. [CLAIM](plan-coop-0.8.15-tickets.md#coop815-claim) requires ADOPT and EXIT. |
| Cross-stage | [WORLD](plan-coop-0.8.15-tickets.md#coop815-world) and LIMIT precede [RACE](plan-coop-0.8.15-tickets.md#coop815-race). [SOCIAL](plan-coop-0.8.15-tickets.md#coop815-social) needs EXIT, WIRE and BIND. [ACTOR](plan-coop-0.8.15-tickets.md#coop815-actor) needs EXIT and POSE. Re-run reward and stage transitions together. |
| UI and missions | [INPUT](plan-coop-0.8.15-tickets.md#coop815-input) and WIRE precede [LOBBY](plan-coop-0.8.15-tickets.md#coop815-lobby). [RUN](plan-coop-0.8.15-tickets.md#coop815-run) depends on LIFE, PUMP and WIRE. [EDIT](plan-coop-0.8.15-tickets.md#coop815-edit) follows RUN. Recheck invites and leader changes after both tracks merge. |
| Space | [MAP](plan-coop-0.8.15-tickets.md#coop815-map) before [REPLAY](plan-coop-0.8.15-tickets.md#coop815-replay). [RAID](plan-coop-0.8.15-tickets.md#coop815-raid) can follow LIFE and PUMP independently. Combine contract endings, replay and ship replacement in one integration run. |
| Independent work | [SETUP](plan-coop-0.8.15-tickets.md#coop815-setup) can start immediately after CHECK and should run early if capacity permits. [BOUND](plan-coop-0.8.15-tickets.md#coop815-bound) follows LIFE and PUMP. Avoid coupling installation to a gameplay patch. |

**Concurrency.** Use one branch and worktree per independent slice. Give one integrator write ownership
of each changing contract. In particular serialize edits to `store.cpp` and `player_store.h`, the
`session_glue.cpp` join/leave path, `coop_ui.cpp` callbacks, `rivals.cpp`, `adventure.cpp`, the
Space replay state and the manifest and generated tables. Shared test files also need coordination.
Combine two proven changes on a disposable integration branch, rerun their controls together and
compare with both parents. Merge failures should be reproducible by adding one change to the last
green point. Avoid a single merge of all 107 fixes.

**Per item.** Write a failing behavior test and an adjacent passing control first. Commit the test on
the topic branch. Capture the pre-fix run and assert the intended failure, including the right instance
and world. Make one minimal fix, run the identical selection, then test an alternative order or fault.
Keep moves and cleanups separate. Keep intermediate failing commits off `main`. After two or three
failed explanations recheck the build, role, store key, clock, order and test filter with a planted
positive example. Record blockers and continue on independent work.

## Contracts to establish while fixing defects (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-contracts"></a>

### Save ownership and recovery

- At `store.cpp` and `player_store.h` classify lookup outcomes before publishing an open store.
  An unresolved profile, failed read or incomplete parse keeps old bytes protected. Only a verified
  missing file may create a new store. Apply the same outcome tests independently in `settings.cpp`
  and `rejoin.cpp`. Preserve each format's existing recovery and explicit forgetting rules.
- In [BIND](plan-coop-0.8.15-tickets.md#coop815-bind), resolve the full key once at tick, save or command entry. Pass the reason, verified key
  and store serial to affected modules. Distinguish first bind with pending data, same-slot reopen,
  unresolved interval, known replacement, same-campaign stage transition and role change. Use
  `history.cpp` first-binding logic as a comparison. A planet name, numeric stage or open serial alone
  cannot establish sameness. Preserve verified in-campaign progress across a normal stage transition.
- Inventory all 15 `store::add` registrations. Capture existing save, opened, adopt and clear behavior
  before migrating one consumer at a time. Prove the seam first with `own_progress`, `civ_wallet`,
  `dna` and `civ_rivals`. Keep the others behaviorally stable through the transition. Cover saves that
  open a store before the next tick, solo saves and Save & Quit after the mode already changed.
- Extend the existing `PutStatus` distinction to world records. Give collection an explicit way to
  retain old data, publish a valid snapshot (including intentional empty), or abort. Select retained
  players before writing owner markers and specialty bit masks. `mark_owners` can advance `seen` even
  when progress did not change. Use actual activity, preserve live entries and keep unrelated feature
  rows. Exercise 64 players separately from the 32-row codecs, 256 KiB per record and 8 MiB per
  store. Test just below, at and above each limit with parse-after-write checks.
- [ADOPT](plan-coop-0.8.15-tickets.md#coop815-adopt) must make candidate lookup side-effect free. Currently discovery can call opened and save
  before detecting ambiguity. Some features compare `&s` with `store::world()`. Passing a copied
  store blindly can disable those collectors. Use a narrowly scoped candidate writer or explicit
  staging context. Suppress irreversible callbacks, notifications and live key changes until the
  ordinary deferred or legacy synchronous write succeeds. Fail just before publication and after
  queueing, then retry once. Rebind the original village before collecting it.
- For [SAVE](plan-coop-0.8.15-tickets.md#coop815-save) record request identity, slot, world and pre-save version. Distinguish accepted enqueue,
  game completion, a verified fresh campaign file and the separate mod-store commit. Exclude unrelated
  manual completions and `snapshot.spo`. Preserve manual timer reset. A failed share never marks a
  peer synced. Count reliable delivery only through the per-link final world message, including
  unacknowledged holes. Test the 16-bit reliable ID wrap even on links with wider packet sequence IDs.

### Lifecycle, queues and user actions

| Identity | Owner and lifetime | Critical check |
|---|---|---|
| Stable player key | Persistent progress, penalties, valid rejoin and adoption | No inheritance by a new guest with the same name or slot |
| Local slot incarnation | Current join in this session | Old purchases, nest work, queued sends and Give actions cannot target the successor |
| Per-link pose generation | Host roster and each receiving connection | No old pose applied after replacement, including before the first fresh pose |
| World epoch and campaign key | Runtime operation versus persistent campaign | Editor return, same-campaign stage advance and A → B switch have different semantics |
| Live object identity | Engine reference with serial and noun identity | A reused address is a different object. Check again immediately before game work |
| Action, run or contract identity | One payment, mission, wave or user intent | A retry is idempotent, a new action must still run |

In [LIFE](plan-coop-0.8.15-tickets.md#coop815-life) capture the old owner's obligations before `player_life::forget_all` or state reset. Establish
the new incarnation before join observers. At this base `Remote::join_serial` is assigned after the
join fan-out in `session_glue.cpp`. Reuse existing identity infrastructure where possible. Keep the
legacy player-events-off path covered. Separate immediate mod bookkeeping from game work and from
final release of owned data. A superseded callback may lose permission to touch the game but still
has to release its own resources. Preserve both stale-hook directions tested in `tests/core_tests.cpp`.
Validate a leave and join in one receive pass, with and without an intervening pump, a nested event,
world replacement and disconnect during receive.

In [PUMP](plan-coop-0.8.15-tickets.md#coop815-pump) keep `g_tasks` and `g_out_tasks` separate. Never relax the meaning of Present just to unblock
a queue. Preserve SDK ABI and borrowed-pointer calls. If a new owned-task entry is necessary append it
with a size check, `sk_host_has` and a tested fallback. Release exactly once outside the mutex before
the DLL is unmapped. Cover task removal before and after `on_unload`, including `keep_image` and a
callback posting another task. The 8 ms fixture uses simulated time. Measure real latency separately.

In [INPUT](plan-coop-0.8.15-tickets.md#coop815-input) test three distinct windows. The row can change before the fallback resolves, an action can
be overwritten after it resolves, or a recipient can leave between capture and actual debit. Capture a
value at click time and revalidate the same logical target at execution. Preserve native delivery,
cancellation and text focus. Check cleanup after menu close and unload. A matching caption alone
cannot establish the target. Test both outcomes of each permission check before charging.


### Protocol decisions before changing the first byte

1. Preserve baseline bytes and expected outcomes for each affected direction. Use
   `tests/wire_golden_tests.cpp`, `tests/wire_tests.cpp`, `tests/validate_tests.cpp` and the
   in-memory sessions in `tests/net_tests.cpp`. Record the receiver's remaining bytes, version,
   ACK and side effects. Prove that a deliberate field-width change fails. Add a stage-use test
   independent of the source hash. `test_compat` currently expects a Creature mismatch to be
   ignored in Cell. Revise only the assertions disproved by active messages and keep irrelevant
   families as passing controls.
2. Try a local ownership, timing or lookup fix first. If data is actually missing, document the
   added fields, units, maximum size, ordering, reset, capability check, readers, writers and
   fallback before implementing. Install readers before writers. Select a layout per recipient.
   Keep supported old layouts byte-for-byte. If an old peer cannot represent a required operation,
   use the project's explicit unsupported-operation or incompatibility path instead of silent loss.
3. Keep a single owner for each family revision. Use a compatible minor change only where
   older or negotiated readers can safely skip it. For incompatible changes use the existing family
   version policy. Do not raise the global version to hide a family mismatch. Update
   `net/messages.def`, `net/messages.lock`, generated `docs/04-netcode.md` and intentional
   golden deltas together. Use `python3 tools/msg_manifest.py lock` after the proper version decision.
   Reserve `lock --rebase FAMILY "reason"` for proven byte-identical movement. Follow with
   `python3 tools/msg_manifest.py docs`, `python3 tools/msg_manifest.py check` and
   `python3 tools/msg_manifest.py --self-test`.
4. Exercise new host with old guest, reverse roles, a mixed trio and the absence of `CAP_FAMILIES`.
   Check both acceptance and rejection. Keep old-save compatibility independent from wire format.

| Decision | Proposed boundary and checks |
|---|---|
| [POSE](plan-coop-0.8.15-tickets.md#coop815-pose) | A single broadcast join may lack the receiver's expected pose generation. Use receiver-specific roster data for capable observers. Drop unconfirmed stale samples before downstream side effects. Keep resets consistent across the connection and interpolation buffer. |
| [STATE](plan-coop-0.8.15-tickets.md#coop815-state) | `WSTATE` and `RIVALS_FACTION` belong to `npc`. Define generation, row identity and page completeness together before changing either row. A packet-wide newest-only filter loses disjoint batches. Test stale, duplicate, partial, missing and later refresh separately. `VOTE` belongs to `creature` and `READY` to `session`. A stable destination can follow the existing round only when the receiver supports it. |
| [RACE](plan-coop-0.8.15-tickets.md#coop815-race) | `MSG_RIVALS` belongs to `session`. Preserve strict v1 for legacy links. Share one negotiated snapshot extension across tie-break inputs and payout source, with separate tests, recipient masking and explicit zero clears. The disk record already contains those values. Handle the new remaining-time requirement separately and audit version checks in both `rivals.cpp` and adoption discovery. |
| [SOCIAL](plan-coop-0.8.15-tickets.md#coop815-social) | Confirm the correct guest's accepted away interval. Keep a replayable batch and deduplicate acknowledgements. Check the extra home species row against the actual older decoder limit. No general transport enlargement is justified by the 513-row case. |
| [BUY](plan-coop-0.8.15-tickets.md#coop815-buy) | `ResAdd` has a sequence and aggregate change. `CMD_BABY` does not identify its payment. Civ balance reports can hide a clamped debit. If no reliable existing correlation exists, introduce a negotiated operation reference, acceptance and retry policy. Prove rejection and compensation for old peers as well as duplicate delivery. |
| [RUN](plan-coop-0.8.15-tickets.md#coop815-run) and [LOBBY](plan-coop-0.8.15-tickets.md#coop815-lobby) | Keep Adventure relay permissions mission-specific. Preserve the host-only paths for other stages. `K_COMMIT` already carries object identity. Keep host-local invite selection local where possible. If clients must identify multiple sources, verify the invite format first. |
| [MAP](plan-coop-0.8.15-tickets.md#coop815-map) and [REPLAY](plan-coop-0.8.15-tickets.md#coop815-replay) | Use existing tagged transfer IDs and indices. Keep the existing legacy single-batch limit of 250 and protection above that limit. Preserve accepted application order for diplomacy. Local scheduling changes should require no new fields. |

### Interactions to test across packages

- **Economy.** Reconcile the authoritative total, accepted but unapplied obligations and each
  participant's visible stock. Compute the expected result independently from starting balances,
  actual income, verified spend and explicit refunds. Test a duplicated report, a lost ACK, removal
  between acceptance and apply, a save between those points and a second guest acting in the same
  frame. Agreement between clients can still mean all of them accepted an inflated total.
- **Progression.** Feed the same save through first bind, editor return, stage advance, offline
  owner, adoption, guest Continue, save again and a fresh process. Verify actual DNA, buildings,
  owner keys, awards and Chronicle winners. Retain readers for the existing Tribe Rivals v1/v2
  data and test older unknown ruins. A new game with an identical planet name starts independently.
- **Space.** Freeze roster, layouts and batch plan together. Preserve the late-reply rejection at
  `tests/space_tests.cpp` around line 4235 if recovery uses a fresh transfer. If accepting an exact
  late reply, replace only that expectation and keep foreign, superseded and reconnect controls.
  Run the 200/201 boundary while a layout changes. Check separate queues for state that can be
  replaced by key, ordered diplomacy decisions and launches that must execute once. Exercise an
  aborted wave, new contract and queued ship flags in one world, then force a world switch.
- **Adventure.** Preserve absolute Collect count and a set of credited landmark IDs separately.
  `HostJournal::append_entry` can compact different objects into the latest entry for one goal.
  Repeat leader election after that limit, with a paused leader and a late visitor. Keep mission,
  act and goal identity. Verify a restart permits fresh credit. Exercise editor undo and snapshot
  publication without reusing the run state.
- **Installation.** Resolve a single immutable requested job before applying it. Use in-memory
  feeds, isolated pack fixtures and a disposable destination with no personal installation. Test
  offline exact choice, refresh during confirmation and withdrawal. Compare installed version and
  root independently of the status text. Verify that a simulated failure leaves the old installation
  usable. Keep release documentation work separate from version bumps or publication.


## Architecture changes with independent acceptance (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-refactor"></a>

The behavior fixes above create the necessary ownership boundaries. The changes below remove
duplicate implementations and protect those boundaries. For each one use a separate commit on a
green parent. Compare the same workload before and after. Document the owner, state lifetime, writer,
immutable inputs, reset, cancellation, thread and visible outputs in [architecture](01-architecture.md).
Prefer small operations and existing registries. Introduce an interface only for a demonstrated
second implementation or a test seam that cannot be expressed by passing values.

| Slice | Earliest safe point | Change | Evidence to accept the refactor |
|---|---|---|---|
| Graph baseline | Before the first source change | Capture object graph, include fan-in, registries and phase trace. After a clean build integrate the three forbidden directions and the `net/` boundary into the build checks. | Synthetic cycle fails, one-way pair passes, an unknown unit fails, all expected objects counted. Compare identical toolchains. |
| Feature storage | After [ADOPT](plan-coop-0.8.15-tickets.md#coop815-adopt) and [WORLD](plan-coop-0.8.15-tickets.md#coop815-world) | Make store binding and publication single-owner operations. Move per-feature staging and serialization beside their data. Remove duplicated slot inference after the last caller migrates. | All 15 registrations have tested bind and retain semantics. Old and new readers agree on unchanged records. Verify failed write, delayed completion, adoption and reload across modules. |
| Lifecycle and tasks | After [EXIT](plan-coop-0.8.15-tickets.md#coop815-exit), [INPUT](plan-coop-0.8.15-tickets.md#coop815-input) and [ACTOR](plan-coop-0.8.15-tickets.md#coop815-actor) | Move reusable lifetime checks and owned task completion into small helpers. Replace only confirmed duplicate protocols. Keep local and stable identity distinct. | Table every native callback with its permitted phase. No stale actions, double releases, leaked captures or registrations lost. Re-run both legacy paths and reset controls. |
| Frame coordination | After [POSE](plan-coop-0.8.15-tickets.md#coop815-pose), [BAL](plan-coop-0.8.15-tickets.md#coop815-bal) and [SAVE](plan-coop-0.8.15-tickets.md#coop815-save) | Keep composition and phase scheduling in `coop.cpp`. Move mutable feature decisions out of shared headers, supply explicit accepted values. Incrementally narrow `coop_state.h` and `session_glue.cpp` consumers. | Trace observe → receive → votes/UI → world ticks → totals → local update → stage ticks → send state → drive. Preserve previous-frame visibility, urgent ACK, normal flush count and teardown. |
| Space data ownership | After [MAP](plan-coop-0.8.15-tickets.md#coop815-map), [REPLAY](plan-coop-0.8.15-tickets.md#coop815-replay) and [RAID](plan-coop-0.8.15-tickets.md#coop815-raid) | Start with `g_partner_events`. Move insertion, owner removal, expiry and read-only projection together. Then isolate `g_pending_destroy_cities` admission, apply and cancellation separately. | Remove writable container access from dispatch headers. Test 63/64/65 event keys, expiry, owner leave, deferred city destruction and world replacement. Preserve one dispatch, replies and packet bytes. |
| Single-symbol cycles | After affected behavior and phase tests pass | Inspect the four directions below one at a time. Prefer moving a guard to its owner or supplying a scoped value. Keep a justified edge if order or lifetime cannot be preserved. | The intended symbol disappears from the edge and no forwarding global or callback recreates the coupling. Show the old and new trace and document any deferred edge. |
| Header and runtime costs | After the owners are stable | Narrow header inclusion where incomplete types are sufficient. Separate debug-only formatting from hot code. Revisit field and cooldown pruning only with measured churn. | Compile standalone changed headers and actual consumers. Compare clean and incremental builds, emitted bytes, queue depth, allocations, CPU and p95/p99 on repeated matched inputs. |

The previous build of `c4c41e0d` measured 144 objects, 1,559 directed edges, 189 reciprocal pairs,
a largest strongly connected group of 117 (101 excluding the three central files), and no outgoing
game references from `net/`. The three split Space handlers still reference 102 distinct symbols
defined in `spacecoop.cpp`, including 68 data symbols. The dispatcher is already split. Use the
container owners above as the next unit of change. Treat graph size as diagnostic. A new file or a
missing object can skew the count. Callback ownership must also be verified at runtime.

Inspect `game.cpp → puppets.cpp` (destroy notification and exactly-once detach), `modes.cpp →
cellsync.cpp` (nested destroy guard and early returns), `civ_rivals.cpp → world.cpp` (campaign
key through draft replay), and `space_allies.cpp → space_contracts.cpp` (raid retention at contract
end). Recheck the full symbol list before each edit. Compile clean objects at baseline and candidate
with matching flags. Retain unique output paths for both runs.

```bash
mkdir -p out/repair-815
python3 tools/dep_cycles.py --self-test
python3 tools/dep_cycles.py --includes --tsv "out/repair-815/deps-$(git rev-parse --short HEAD).tsv" \
  --forbid store.cpp:world.cpp --forbid creations.cpp:species_line.cpp --forbid space_map.cpp:spacecoop.cpp \
  --edge space_msg_events.cpp:spacecoop.cpp --edge space_msg_combat.cpp:spacecoop.cpp \
  --edge space_msg_world.cpp:spacecoop.cpp
python3 tools/refactor_oracle.py --verify
python3 tools/refactor_oracle.py --self-test
```

Inspect `net_out_edges` explicitly and fail integration on any new edge into gameplay. Validate the
checker on a failing fixture before trusting empty output. Distinguish symbols from header dependencies.
Never regenerate an oracle or golden file solely to silence a failure. For an intended contract change
show the exact approved semantic delta and verify the remaining entries are unchanged.

## Validation and rollback (2026-12-29, plan/coop-quality-c4c41e0d)
<a id="coop815-verify"></a>

### Required evidence for each change

| Checkpoint | Action and stop condition |
|---|---|
| Before changing behavior | Capture the first bad event and final result on the exact old SHA. Confirm the nearby control passes. If both fail or both pass, diagnose the fixture before accepting the hypothesis. |
| After a fix | Run the same inputs under the same fixture, roles and timing. Keep a switch-off or pre-fix control. Add inverse event order, delayed delivery, duplicate and rejoin cases where relevant. A later refresh that masks an earlier wrong payment or wrong target is a failure. |
| After each coherent integration | Run fast checks for both sides and affected registered cases, plus new named regressions. Compare the merged tree with each parent. Keep candidate SHA, run IDs, saved output and any changed performance data. |
| Before any merge to main | Run the complete build, host test suite including sanitizers, Windows build, actual Windows unit run, relevant multi-instance cases and smoke. For this broad project also require full and the special scenarios below. Reverify after changes to the candidate. |
| On a failed gate | Hold that integration. Keep the old evidence, reproduce against the previous green parent, remove the suspect change from a throwaway candidate or revert its isolated commit, then replay independent slices. Never downgrade a failure to a pass by excluding the failing case. |

Use these repository-root commands on an implementation candidate. A runtime test must observe the
guest or host game, including visible counters, animation, actual membership, displayed options or a
freshly reloaded disposable save. A standalone probe is useful for diagnosis. It cannot prove live
behavior by itself.

```bash
git status -sb
git diff --check
make -j"$(nproc)"
make test
make test-win
python3 tools/docs_lint.py
python3 tools/tickets.py check
python3 tools/labimpact.py --check
```

Confirm all ten `make test` parts ran. Keep sanitizers enabled. `make test-win` builds the executables.
Use the registered `win_unit` case in an isolated Wine lane to execute them. Keep a clean baseline
for the comparison even if unrelated tests were already failing. Record those failures separately
and resolve the required gates before integration.

### Live test safety and completeness

- Use supported GOG 2024 / Steam EP1 (`dc04aee5`) in disposable muted headless copies only. Do not
  use the personal installation, lane 1, owner-reserved lane 8 or a lane used by another job. Check
  current ownership, locks, capacity and running games before every run. Keep the existing cap.
  Include a free lane from 2 through 5 for tests needing LAN discovery and an independent free copy
  for `uses_free_lane`. A skipped exclusive case can have `ok=true`. Treat it as missing evidence.
- Run the runner inside the very tree being tested. `--branch` can change the game tree while the
  suite registry comes from the runner's tree. Ensure the pre-fix control contains the corrected
  runner and the identical test. Check actual build and deployment IDs. Never overwrite a loaded
  slot with received or generated files. Keep read-only copies of synthetic inputs and use a different slot per trial.
- Follow the existing lifecycle and hook rules. `pump_game` permitting a game query does not permit
  spawning, UI rebuilding, resource changes, destruction or saving inside Present. Use outside-frame
  execution where required. Preserve `savestrip`, verify liveness on use, use deferred destruction
  and close every swap even when the mark is zero. Keep a single hook per target and the existing
  state and recursion guard registries. Do not broaden native access for a refactor.
- The following is a template for a **verified** primary lane and skip list. Set `LANE` to a free
  copy from 2 through 5 and `SKIP` to a comma-separated list including 1, 8 and every unavailable
  lane. Validate the auxiliary lanes separately. If capacity is unavailable continue isolated
  verification, leave live items pending and retry when capacity is available.

```bash
python3 tools/lab.py run win_unit --lane "${LANE:?}" --skip "${SKIP:?}" --cold --retry 0
python3 tools/lab.py run smoke --lane "${LANE:?}" --skip "${SKIP:?}" --cold --retry 0
python3 tools/lab.py run full --lane "${LANE:?}" --skip "${SKIP:?}" --cold --retry 0
```

For each matrix group run its registered controls and the specific new cases on the correct roles.
Use `--repeat 3 --until all` for timing-sensitive acceptance, plus a warm restart comparison. No
quick mode or retry masking in final evidence. Check `SPORE_LAB_QUICK` in the environment. Compare
the exact selected multiset from `tools/tests/suite.py`, including `#N` repeat suffixes, with
`out/lab/<run>/results.json`. Reject unexpected omissions, duplicate results, skips, inconclusive,
flaky, crash, hang, nonzero faults, hook setup errors, swap guards or lifecycle residuals. Consider
host and guest logs independently. Isolate expected failing twins from passing suites.

**Beyond full.** Resolve current names with `suite.select` first. Exercise `multi`, `players` under
degraded conditions, `refactor`, standalone `campaign` and the relevant extended cases. Run mixed
versions separately. Set `SPORE_LANE_B` explicitly to a verified second disposable copy reserved
for that run. `--skip` does not choose that neighbor. Check both sides in advance and ensure unrelated
jobs cannot use the second lane. Keep the existing `mixed` baseline, whose default old tag is
`v0.7.14` at this revision. Add separate 0.8.15 versus candidate coverage for equal displayed
versions, asserting actual family capabilities. The current mixed script expects a version warning.
Also exercise Space restore against supported 0.8.13, 0.8.14 and 0.8.15 fixtures. Standard mixed
Creature and Tribe tests alone cannot validate those changes.

### Evidence, rollback and completion

1. Keep production changes, behavior-neutral moves and evidence commits distinct. Use English commit
   subjects with the affected BUG ID for fixes. Update the real ticket with branch, reachable
   implementation commits, tests, cause, fix, FAIL and PASS run IDs, history and switch or justified
   exception under `tools/tickets.py`. Use `fixed_in: unreleased` only after validation. For an
   applicable static-only case record `no-fail-run: <reason>` with the alternative evidence. A missing
   game run is not grounds to close a runtime ticket. Correct the diagnosis with evidence when the
   initial report was wrong.
2. For rollback retain the pre-change build, matching manifest and pristine fixture. Revert code and
   generated tables as one compatible set. Disable new writers before removing readers. Restore
   disposable pre-migration data for downgrade tests. Never point an old build at the only copy of
   newer data. A toggle does not reverse a committed debit or disk migration. Revert dependents
   before their prerequisite and repeat the original failure, control and smoke tests.
3. After parallel integrations inspect union-merged docs for duplication, interleaving and stale IDs.
   Move resolved entries to `docs/archive/known-issues-2026.md` only after all tickets in the entry
   are closed. Run `python3 tools/tickets.py index`, inspect the diff, run
   `python3 tools/tickets.py check` and `python3 tools/docs_lint.py`. Verify all listed SHAs still
   exist after integration. Preserve unrelated work and commit the final evidence.
4. Report covered IDs against the original 107, open or blocked IDs and reasons, each architectural
   slice, before/after graph and runtime comparisons, compatibility outcomes, remaining risks and the
   exact tested candidate. Distinguish verified fixes, upstream resolutions and disproved reports.
   Never count an unverified row as fixed. Keep changes local. Release, version stamping, publication
   and push require a separate request.
