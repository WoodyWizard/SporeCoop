# Ticket regression audit, SporeCoop 0.8.8.3

Baseline `15503125`. The audit found **12 gameplay or state-management defects and two obsolete tests**.
The fixes are on `fix/ticket-regressions`. Each finding has a ticket with a reproduction, scope,
fix commit and verification. Open the [ticket index](../tickets/README.md) for BUG-1826 through BUG-1839.

## How the cases were chosen (2026-12-13, fix/ticket-regressions)
<a id="audit-method"></a>

The baseline contained 1,805 public ticket files. Their status fields gave 1,680 fixed, 81
unreproduced, 21 duplicates, 11 declined, nine open and three attributed to the game. They included
180 crash, 19 freeze and 278 desync reports. The scan covered metadata and titles across the archive.
Detailed review focused on related reports, affected code and gaps in existing tests.

| Overlapping title matches | Count | Question tested |
|---|---:|---|
| Editor, load, stage change or switch | 303 | What changes between scheduling work and applying it? |
| Rejoin, reconnect, disconnect or leave | 113 | Can the same slot refer to a different player before the next frame? |
| Reward, budget, wallet, money, spice or payout | 77 | Does the late path enforce the same rules as the immediate path? |
| Freed, stale, dangling, lifetime, reuse or use after free | 75 | Can a live object of the same type have the wrong identity? |

The open local groups were BUG-0421, BUG-0426 and BUG-0427 plus six Space feature tickets
(BUG-0191, 0192, 0194, 0196, 0197 and 0198). The open GitHub reports provided additional leads
on [startup and subsequent crashes](https://github.com/WoodyWizard/SporeCoop/issues/228),
[Proton startup](https://github.com/WoodyWizard/SporeCoop/issues/226),
[Space](https://github.com/WoodyWizard/SporeCoop/issues/221),
[main-thread stack space](https://github.com/WoodyWizard/SporeCoop/issues/180) and the
[original review backlog](https://github.com/WoodyWizard/SporeCoop/issues/82).
This audit leaves those reports and the umbrella tickets open.

## Findings and evidence (2026-12-13, fix/ticket-regressions)
<a id="audit-findings"></a>

| Prior evidence | New ticket | Decisive observation |
|---|---|---|
| BUG-0951, 1416 | [BUG-1826](../tickets/BUG-1826-civ-reused-vehicle-addresses-strip-unrelated-veh.md) | A native save-filter test stripped replacement vehicles occupying old addresses. It now preserves them. Live saves retained all six vehicles. |
| BUG-0842, 1709, 1823 | [BUG-1827](../tickets/BUG-1827-creature-a-reused-pack-proxy-address-removes-a-d.md) | Simulated address reuse triggered two pack removal calls against an unrelated creature. Both disappeared while normal dismissal still performed both calls. |
| BUG-0694, 1415, 1785, 1814 | [BUG-1828](../tickets/BUG-1828-space-deferred-contract-tools-bypass-rank-and-pe.md) | A deferred grant skipped the player's rank and cargo. Native probes reproduced the error. Live tests verified rank zero, rank three, a missing proposal and disabled contracts. |
| BUG-1552, 1771 | [BUG-1829](../tickets/BUG-1829-cell-rivals-creature-dna-credit-can-differ-from.md) | A 75 DNA award accepted receipts for 74 or 76. Native tests now require the exact delivery, slot and key and consume it once. |
| BUG-1568, 1807 | [BUG-1830](../tickets/BUG-1830-cell-rivals-pvp-scale-checks-disagree-near-the-g.md) | Reversing two cells at a 2.21 scale ratio changed collision and PvP decisions. Native tests also caught an extra growth tier at 1,000 food. |
| BUG-0091, 0426, 0507, 1714 | [BUG-1831](../tickets/BUG-1831-creature-and-adventure-puppets-can-adopt-a-repla.md) | A controlled substitution in a live Creature session passed two identity checks. Both now reject it. Three game-side destructions recovered. |
| BUG-1514, 1705 | [BUG-1832](../tickets/BUG-1832-cell-plant-mirrors-keep-their-old-bite-level-whe.md) | After the host's bite, the guest still read level two. The same plant now goes from two to one to zero on both machines. |
| BUG-0422, 0810, 1787 | [BUG-1833](../tickets/BUG-1833-space-a-delayed-hold-or-badge-restore-can-follow.md) | Both cargo and badge stores retried a restore for a recycled slot in a simulated update. Leave and join now cancel that delivery and retain the owner's data. |
| BUG-0519, 1750, 1796 | [BUG-1834](../tickets/BUG-1834-cell-scale-conversion-skips-the-final-growth-tie.md) | At scales 15,000 and 5,000 the guest saw a position error of 7.96 to 12.60 metres. All 16 samples after the fix were under 0.12 metres. |
| BUG-0427, 0694, 1785 | [BUG-1835](../tickets/BUG-1835-space-a-deferred-contract-result-uses-the-next-s.md) | Changing the role before the payout callback lost or shifted money and tools. Five failed assertions became eight passes across four simulated transitions. |
| BUG-0678, 1034, 1415 | [BUG-1836](../tickets/BUG-1836-space-retries-during-a-slow-cargo-restore-let-re.md) | A live restore removed two tools and spice 42 to 45 ms after grant. After two retries the restore now finishes before all three grants. |
| BUG-1559, 1648, 1731 | [BUG-1837](../tickets/BUG-1837-space-cargo-rejoin-test-mistakes-the-shared-tuto.md) | The cargo test used a shared tutorial unlock. A personal Shield now distinguishes the two inventories. |
| BUG-0678, 0768, 1037 | [BUG-1838](../tickets/BUG-1838-space-disabling-trade-also-disables-guest-cargo.md) | Disabling trade left the guest with the host's five spice and three charges. With local recovery disabled, the guest now gets its own seven spice and nine charges back. |
| BUG-0786, 1672, 1734 | [BUG-1839](../tickets/BUG-1839-space-badge-rejoin-test-treats-shared-discovery.md) | Both players correctly earned a shared exploration badge. The revised test distinguishes a guest's own counter and verifies it survives a restart. |

The identity probes demonstrate incorrect selection or cleanup. They do not establish an actual
crash, corrupted save or address reuse during serialization. The lab uses isolated host and guest
profiles on one machine. It did not reproduce a crash on a player's Windows installation.

## Repeating the checks (2026-12-13, fix/ticket-regressions)
<a id="audit-repeat"></a>

Build with `make -j4 all`. Run `make test TEST_JOBS=3` for the native, sanitizer, network, fuzz,
tooling and documentation tests. The first pass caught an obsolete scale expression in
`state_fields_check.py`. The check now locates the shared conversion call. All ten parts passed
on the second run, including 223 simulated network checks. Use `python3 tools/tickets.py check`
to verify the updated evidence.

On a configured SPORE-lab machine, select a free isolated lane and run one case at a time.
For example, `SPORE_HEADLESS=1 python3 tools/lab.py run space_grant_restore --lane 2 --no-build`.
Each local run has a summary under `out/lab/<run>/`. These directories and the one-off native
probe logs under `out/ticket-audit/` are local artifacts. The permanent regression tests are in
`tests/` and `tools/tests/`. The 19 distinct scenarios below passed during development on this branch.

| Area | Passing scenarios | Local run IDs on 2026-12-13, in the same order |
|---|---|---|
| Cell | `cell_plant_shrink`, `rivals_cell`, `cell_puppet_last_tier`, `cell_rivals_wscale_fault`, `cell_puppet_scale` | 214302, 214302, 215048, 215510, 215553 |
| Creature | `puppet_freed`, `guest_pack_recruit`, `anim_teardown` | 214641, 215425, 220227 |
| Adventure | `adventure_duo` | 220534 |
| Civilization | `civ_save_took` | 214302 |
| Space rewards | `space_reward_away`, `space_owed_contracts_off`, `space_grant_restore` | 215715, 215132, 215602 |
| Space rejoin | `player_forget`, `space_badges_rejoin`, `space_items_rejoin_trade_off`, `space_items_rejoin` | 214302, 220001, 220102, 220144 |
| Previous crash and lifetime reports | `v0883_guards`, `proxy_identity_tribe` | 220157, 220435 |

The previous release's guard test found capacity for 1,024 spatial events on each machine, a valid
fallback for missing flora, and separate migration nests. In the Tribe test the game reused one
NPC address. The replacement was gone by the final position check and the proxy pointed elsewhere.
That run verifies the address changed hands and no fault was reported. It cannot establish how
the replacement moved while alive. During six Creature world changes the mod refused 73 stale
animations and made zero animation or despawn calls on unlisted creatures. In the separate
Adventure test both games showed the other captain before and after advancing from act 0 to
act 1. The controlled identity substitution in BUG-1831 ran in Creature only.

## Remaining hypotheses (2026-12-13, fix/ticket-regressions)
<a id="audit-next"></a>

These are candidates for reproduction. They remain outside the verified fixes.

| Priority | Prior evidence | Next experiment and failure signal |
|---|---|---|
| High | BUG-1819, GitHub #228 | Observe the peak number of simultaneous spatial events in a crowded Tribe Rivals session. The reserve of 1,024 is finite. Check whether growth moves the backing storage while active entries retain old addresses. |
| High | BUG-0426, 1714, 1823, 1831 | With three peers, open the Creature editor during recruitment. Have another guest leave while the cocoon is active, then change worlds. Repeat with Adventure captains. Check for a missing pack card, stale animation target, newly created NPC losing AI or removal of another player's puppet. |
| High | BUG-0427, 1833, 1835, 1836 | Delay all restore replies beyond the 20 s silence timeout, grant items, then accept the late copy. Also change saves while the result waits. Check inventory deltas and the world serial. A positive retry inside the timeout was tested. A completely silent interval is a different case. |
| High | GitHub #180 and #226, BUG-0371 | Measure usable main-thread stack on a native Windows build during repeated Creature editor visits. Separately compare Steam under Proton with automatic and loop frame modes at the first menu. Preserve the first stalled frame or fault location before attributing either symptom to the mod. |
| Medium | BUG-1514, 1705, 1832 | Have two guests bite the last piece of one plant within a round trip. Delay and reorder updates in a test session. Compare total food against the host's consumed levels and check for a rejected local prediction that never recovers. |
| Medium | BUG-1829, 1830 | Disconnect between DNA delivery and receipt, then rejoin in a different slot after the Cell to Creature transition. Inspect the actual wallet for one credit. Repeat with three players crossing 899, 900 and 1,000 food at different rates. |

The full game suite, release smoke run, native Windows and Steam/Proton comparison remain unverified.
