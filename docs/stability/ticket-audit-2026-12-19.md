# SporeCoop regression audit, 19 December 2026

The starting point was `41a9c0d7` on 0.8.8.7. Branch `fix/stability-dec19` contains
**25 gameplay, UI, state or stability fixes and four test corrections**. The changes are
unreleased. [Local tickets](../tickets/README.md) BUG-1887 through BUG-1915 contain the
reproductions and individual fix commits.

## How cases were selected (2026-12-19, fix/stability-dec19)
<a id="dec19-selection"></a>

A metadata scan covered 1,866 tracked BUG files at the starting commit, including 182
crash, 20 freeze and 292 desync tickets. The baseline had 1,741 marked fixed, 81 without
a reproduction, 21 duplicates, 11 declined, nine open and three attributed to the game.
The targeted review used related reports, recent failed lab runs and the handlers involved.
The following groups overlap and count case-insensitive title matches.

| Title fragments | Matches | Test idea |
|---|---:|---|
| editor, load, stage change, switch | 313 | Pause between receipt and application, then resume or open another save. |
| progress, DNA, credit, food, badge, tally, tallies, counter, score | 140 | Keep totals equal while varying ownership, composition or payout order. |
| rejoin, reconnect, disconnect, leave | 107 | Give the same player another slot and a new player the old slot. |
| reward, budget, wallet, money, spice, payout | 84 | Apply a partial acknowledgment at a balance boundary. |
| freed, stale, dangling, lifetime, reuse, use after free | 79 | Check which native getters still run when the Space world is suspended. |

## Findings and evidence (2026-12-19, fix/stability-dec19)
<a id="dec19-results"></a>

| Area | New tickets | Cases and evidence |
|---|---|---|
| Cell Rivals | 1889, 1890, 1891, 1903, 1907, 1910, 1912, 1915 | A returning player's kills, diet, editor refunds and meat limit follow the player. A rejected six-point meal at 994 no longer wins a race on reports delayed by 15 or 29 seconds or after a 15-second editor visit. The native suite passed 387 checks. A handler replay passed 79 checks, including equal food with different plant totals or DNA spend. |
| Own Progress and Creature | 1892, 1893, 1894, 1895, 1896, 1901, 1906 | Re-enable progress promptly. Keep revive debt, pending rewards and stage-end clicks in their world. Retry unavailable restores and report after paying gains. The native harness went from 17 failures to 22 passes. Live checks included a hunt, revive, reconnect and host restart. |
| Tribe | 1897, 1898 | Conserve stock during a raid refund and reset the per-visit food allowance. Five failing native checks passed after the fix. |
| Civilization | 1899, 1900, 1904 | Replay wallet changes in engine precision and order. Reject transfers that cannot settle correctly on both sides. At 70 million the engine could debit 496 while crediting 500. The model checked 620,000 writes and 640,000 intermediate acknowledgments. |
| Space history | 1888 | Guest empire index followed 9, 16 and 13. The host stayed at 17. One native grant was recorded. Later tally changes update the index only, leaving inventory alone. A fresh world and a second philosophy attempt were checked. |
| Space lifetime | 1905 | Four queries reached the suspended world in the original build. The away hook now blocks them. The separate Armada departure and return test passed. This was a stale-access risk. No crash was reproduced in this case. |
| Space credit and trade | 1908, 1909 | With the editor simulated on either peer, all six badge points arrived once. During a held restore the guest received five charges, the colony bought ten units and the sale paid once. |
| Lobby | 1914 | After a refused colour and a reconnect, the first click now advances from the restored colour. The old cursor picked purple and skipped a newly free orange. |
| Test setup | 1887, 1902, 1911, 1913 | Respect selection, gift cooldowns and arrival before landing. Verify both a shared live colony and an independently seeded personal colony, including its marker and travel button. Check the header and size of small BEM records, including a real 876-byte model. Prepare the lobby palette independently of prior runs. |

The individual ticket files distinguish production-handler replays with simulated engine
state from two-instance game tests. The native harnesses and their logs are local to
`out/dec19/`. Permanent checks are in `tests/` and `tools/tests/`.

## Validation (2026-12-19, fix/stability-dec19)
<a id="dec19-validation"></a>

**39 distinct game scenarios passed** in isolated pairs of the GOG 2024 game under Wine on Linux. Runs used
successive builds on this branch. The table lists successful cases in each selected
run under `out/lab/20261219-<time>/`. A row can be part of a larger diagnostic run.
The ticket files record the failed steps and the reruns.

| Run | Successful cases |
|---|---|
| 122439 | rivals_history, rivals_midgame_history |
| 122748 | civ_own_money, creature_revive_price_progress, own_progress_creature, own_progress_deeds, own_progress_rejoin, rivals_tribe, rivals_tribe_polish, space_armada_return, space_reward_away, tribe_coop |
| 123055 | own_progress_cell, rivals_cell, space_badge_editor, space_badges_rejoin |
| 123344 | own_progress_store, rivals_creature, space_grant_restore, space_map, space_stale, space_trade, space_trade_restore |
| 123515 | chaos_tribe, creature_social_bar, creature_social_prompts, guest_pack_recruit |
| 123811 | cell_coop, civ_coop, creature, own_progress_cell_guest, rivals_cell, space_coop |
| 124108 | own_progress_cell_guest with the small BEM observed during the transition |
| 124120 | team, space_play, tribe_play, select, space_page, frames_loop. The runner stopped during ui. Each listed test has its own completed log. |
| 124845 | cell_coop and rivals_cell. The original colour check passed, then the extended ui reconnect check found BUG-1914. |
| 125311 | rivals_cell and ui on `8232e6c7`. Both cases passed, including the extra reconnect checks on the host and guest. |

The Windows build and all ten parts of `make test TEST_JOBS=4` passed on the final
code. These included eight network test shards per build (normal, ASan with UBSan,
and TSan), randomized decoder tests and negative controls with fixes disabled.
Build logs and test results are in `out/dec19/build8.log` and
`out/dec19/make-test-complete.log` on the lab machine.

## Compatibility and remaining risks (2026-12-19, fix/stability-dec19)
<a id="dec19-boundaries"></a>

- Both peers need the updated Cell Rivals code to restore signed refunds, compare equal-total
  rejoin data and acknowledge a meal correction. The 20 mixed-build cases checked ordinary
  restores and rollbacks against `41a9c0d7`. Older readers skip the additional data.
- An updated guest with a pending correction withholds its reports. Before that guest
  receives the correction, the host guards the disputed result for the session timeout
  at dispatch (normally 30 seconds, minimum ten). A delay beyond that window with
  unrelated traffic keeping the connection alive remains a risk.
- The equal-total check compares the first report. A future test should send a matching old
  world report first, then load a different diet with the same food count before the next report.
  Distinguishing that load from a legitimate edit would require a reliable load signal.
- The Space tests use `coop.space away` to suspend native access without tearing down the
  game. Repeat with a real editor exit, a save switch and three players making concurrent
  deliveries. Check both cargo and money and confirm that an old shipment cannot reach another save.
- Nine pre-existing tickets remain open. The Space feature investigations are BUG-0191,
  BUG-0192, BUG-0194 and BUG-0196 to BUG-0198. The broader object and world lifetime
  investigations are BUG-0421, BUG-0426 and BUG-0427.

## Repeating the checks (2026-12-19, fix/stability-dec19)
<a id="dec19-repeat"></a>

Use a configured Linux lab with isolated game copies. Leave the lab profile on lane 1
idle during native tests when possible. The optional DBPF checks read the current
EditorSaves.package and Pollination.package from that profile. The two game commands
below select a short subset of the longer run list above.

```sh
make -j5 all test-win
make test TEST_JOBS=4
SPORE_HEADLESS=1 python3 tools/lab.py run rivals_cell,ui --lane 2 --no-build --in-order
SPORE_HEADLESS=1 python3 tools/lab.py run own_progress_rejoin,tribe_coop,civ_own_money,space_badge_editor,space_trade_restore,space_reward_away --lanes 3 --no-build
```

The Windows test target builds its executable only. Native Windows, Steam and a full
game lab sweep remain untested. No release or player installation was changed.
