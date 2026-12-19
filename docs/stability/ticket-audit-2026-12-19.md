# SporeCoop regression audit, 19 December 2026

The starting point was `41a9c0d7` on 0.8.8.7. Branch `fix/stability-dec19` contains
**71 gameplay, UI, state or stability fixes, seven test corrections and one diagnostic command fix**
across three passes.
The changes are unreleased. [Local tickets](../tickets/README.md) BUG-1887 through
BUG-1965 contain the reproductions and individual fix commits. The first pass ended at
`47644c2e` with 25 fixes and four test corrections. The [follow-up](#dec19-followup)
covers another 22 fixes and three test corrections. The [gameplay audit](#dec19-controls)
adds 24 fixes and one diagnostic correction after `8154ac1d`.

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

## First pass validation (2026-12-19, fix/stability-dec19)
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

The Windows build and all ten parts of `make test TEST_JOBS=4` passed on the first
pass. These included eight network test shards per build (normal, ASan with UBSan,
and TSan), randomized decoder tests and negative controls with fixes disabled.
Build logs and test results are in `out/dec19/build8.log` and
`out/dec19/make-test-complete.log` on the lab machine.

## Follow-up findings (2026-12-19, fix/stability-dec19)
<a id="dec19-followup"></a>

The second pass moved the failure point in the earlier tests. It delayed receipts past a
timeout, filled a queue and sent one more item, changed the owner of an address or player
slot, and changed the order of leaving, saving and loading.

| Area | New tickets | Observation and result |
|---|---|---|
| Cell Rivals | 1916 to 1919 | A stale report at 75 seconds could win a race with a denied meal. A late correction could also take food from a different world. Corrections now follow the guest world. A late save load restarts the comparison of diet and DNA. Identical reports can retry a pending restore without undoing new gameplay. |
| Creature | 1921 to 1924 | A downed guest disconnect charged the host 25 DNA. With the corrected accounting the host kept 500 and the guest paid 12 from 120. Revive debt and the rescue cooldown follow the guest. A brief gap in position updates preserves the original knockout deadline. |
| Tribe and Civilization | 1926 to 1929, 1933 | Reused objects no longer receive a former epic's cleanup or a former chief's size. A missing villager alone cannot establish a raid kill. Departed player slots release pending hits, raids, gifts, trade prompts and cooldowns. On the host a replacement citizen stayed at 2.54 instead of being resized to 2.00. |
| Tribe saves and leaders | 1935, 1940 | The menu saved both 30 percent bonuses if the host was still connected. A separate leader change left the old adult at leader size and removed the new leader's bonus. A solo reload now has the base sizes. A forced handoff gave 2.84 to the marked native leader and 1.59 to its predecessor. Only the native leader measured 2.19 after leaving. |
| Space trade | 1920, 1930 to 1932 | War cancels allied offers. A rank refusal returns all charges to the original owner. A late refusal no longer frees demand in the next ten-minute colony window. Trade queries respect suspended Space access. |
| Space cargo | 1937 to 1939 | A guest could spend the host's temporary inventory before personal cargo arrived. Outgoing transfers now wait. Two separate 65-gift tests returned the excess and delivered the first 64 after the restore. The final totals were 6 + 73 tool charges and 16 + 64 spice. |
| Test setup | 1925, 1934, 1936 | Distinguish a lost gift from a lost acknowledgment. Check local chief bonuses against local bases. Exercise both fresh Cell loading under collision pressure and the ordinary warm reconnect path. |

The native checks used simulated sessions or objects where noted in the tickets.
The Cell handler replay went from 18 failures to 121 passes with the added cases.
The native Cell Rivals suite passed 402 checks, plus 40 cross-version combinations.
The Creature handlers passed nine checks after six failures. Tribe and Civilization
passed 16 after 13 failures. The separate chief identity probe passed six. The Space
demand tracker went from three failures to a clean run. Local logs are in `out/dec19b/`.
The crash-risk probes checked object identity and suspended access. They did not
reproduce an actual process crash.

## Follow-up game runs (2026-12-19, fix/stability-dec19)
<a id="dec19-followup-runs"></a>

**40 distinct game scenarios passed in this second pass, 71 across both passes.**
Eight cases ran in both. The table records successful cases on successive builds.
The diagnostic runs also include failures followed up in the tickets. Each number completes the directory
name `out/lab/20261219-<time>/`.

| Run | Successful cases |
|---|---|
| 130225 | space_gift_reload, space_sale_end, space_trade_end |
| 130512 | space_sale_end, space_trade, space_trade_end, space_trade_refund, space_trade_reload, space_trade_reload_same, space_trade_war |
| 130834 | creature_revive_price_progress, creature_revive_price_wallet, lifecycle_player, rivals_civ, rivals_tribe, space_reward_away, space_trade_rank, tribe_epic_dying |
| 130842 | creature_revive, creature_revive_paths, rivals_cell |
| 131134 | civ_reload, tribe_rejoin_npcs |
| 131258 | creature_revive_price_shared, creature_revive_wipe, space_badge_editor, space_trade, space_trade_refund, space_trade_reload, space_trade_restore, space_trade_war |
| 131616 | tribe_chief_removed, tribe_chief_save, tribe_editor_world |
| 131722 | cell_pause_rejoin, cell_warm_reconnect |
| 131912 | space_gift_reload, space_grant_restore, space_trade, space_trade_rank, space_trade_refund, space_trade_restore, space_trade_restore_burst, space_trade_restore_outgoing, space_trade_restore_spice, space_trade_war |
| 132117 | tribe_chief_removed, tribe_chief_save, tribe_epic, tribe_hand_bone, tribe_leader_scale, tribe_leader_sync |
| 132309 | tribe_epic, tribe_owners_reload, tribe_save_took |

The last owner check kept both views at one citizen for the host and two for the guest.
The save test deliberately removed one guest mirror during serialization (BUG-1522).
The monitor detected that expected difference. Neither tribe vector retained a removed
citizen. In the repeat of tribe_epic, both games reported a maximum ratio of 1.00 on leave.

The Windows targets built and all ten parts of `make test TEST_JOBS=4` passed,
including the network tests under ASan, UBSan and TSan. Ticket validation reported zero
problems. The logs are `out/dec19b/build7.log` and `out/dec19b/make-test.log`.

## Gameplay and button audit (2026-12-19, fix/stability-dec19)
<a id="dec19-controls"></a>

This pass started at `8154ac1d`. It closed **24 gameplay or interface defects and one diagnostic command fault**
(BUG-1941 through BUG-1965). The starting points were the earlier wrong-recipient reports (BUG-0075,
BUG-1050 and BUG-1654), lost clicks during captions (BUG-0273), vote rules (BUG-1817 and BUG-1818)
and delayed social actions (BUG-1842). The tests changed the target, mode or available resources
between displaying an action and executing it. They checked the receiving game as well as the label.

| Tickets | Reproduction and corrected result |
|---|---|
| 1941, 1942 | A social reply queued while an animation was finishing could use a different ability or the next prompt. A target switch now releases the old NPC and ignores its late prompts. |
| 1943, 1944, 1945 | War stops direct spice gifts and returns cargo in transit. An isolated Declare war row now names its target. A nearby player no longer inherits a distant player's Jump button. |
| 1946, 1957 | Start now spent 2,000 before the guest could veto. Veto now leaves 20,000 intact. Both screens show the initiating guest as ready, and a fresh approval charges exactly once. |
| 1947, 1965 | A stack of 14 offers 10 and then 4 in all five UI languages. With a redraw delayed across a departure, a stale gift left both remaining holds at 20 instead of sending 10 to the fallback recipient. |
| 1948, 1949 | Tribe Social mode stops offering Attack against a partner with friendly fire enabled or an opponent at war. Attack mode still works on the same target. |
| 1950, 1958 | A move toward a missing animal clears the old friendly attack. Rivals gifts to a full treasury no longer debit the sender. A normal transfer still credits its recipient. |
| 1951, 1952, 1953 | An old Accept cannot join a new contract. An old Declare war cannot break a newly formed alliance. The displayed colony, buyer, spice, price, quantity and sale or offer mode must match at execution. |
| 1954, 1959 | Armada Land requires the contract's planet. Rescue disappears when the session switches to Rivals. |
| 1955, 1956 | Host and relayed friendly hits use the same Cell damage cap. Protected or already defeated cells do not create a new attack attribution or disqualify a rescuer. |
| 1960, 1962 | A next-stage rule change resets all three screens to one approval. A delayed click during a cinematic cannot approve a subsequent vote. |
| 1961, 1963 | A guest leaving before authorization or while the shot waits through a pause keeps the host's own 10,000 intact. A second request cannot replace the queued type 3 with type 9. |
| 1964 | The lab requested a weapon during a return to the galaxy menu. The game caught an access violation and kept running. The diagnostic command now refuses the request outside a live Civilization stage. |

### Verification and limits

The game runs used isolated GOG 2024 profiles under Wine with up to four players. Each run id completes
`out/lab/20261219-<time>/`. Some runs deliberately exercised old behavior or found a second failure.
Each [ticket](../tickets/README.md) records the specific failing and passing cases or the native comparison.
The first correction to the locked click still failed in 135830. The test now observes the queued
input before changing votes, and the fix covers the interval before the new question is displayed.

**38 distinct game scenarios passed during this pass, 101 across all three passes.**
The twelve-case run 140227 and the seven-case run 140517 passed in full.

| Run | Successful cases |
|---|---|
| 134721 | civ_guest_creature, creature_social_kinds, creature_social_kinds_keys, creature_social_prompts, ff_civ, ff_tribe, npc_handler_live, space_give_pick, space_trade_war |
| 135034 | ff_tribe, rivals_tribe_polish |
| 135243 | civ_own_money, civ_play, civ_sw_vote, ff_cell, party_civ_own, rivals_cell, rivals_civ_gift_limit, settings_civ, space_buttons, space_contracts, ui_cargo, vote_buttons |
| 135830 | civ_sw_leave, civ_sw_leave_paused, civ_sw_vote, space_give_pick, ui_explain, ui_give_long_name, vote, vote_mode_reset, vote_stale |
| 140048 | civ_sw_guest_replace, civ_sw_replace, vote_caption |
| 140227 | civ_sw_guest_replace, civ_sw_leave, civ_sw_leave_paused, civ_sw_replace, civ_sw_vote, give_changed, space_give_pick, ui_cargo, ui_give_long_name, vote_buttons, vote_caption, vote_mode_reset |
| 140517 | lifecycle_player, rivals_civ, space_buttons, space_trade_restore_spice, ui_cargo, ui_privacy_i18n, vote_leaver |

Windows compilation and the ten parts of `make test TEST_JOBS=4` passed. The final localization
edit also passed a new Windows build, the native C++ suite and the five-language cargo check.
See `out/dec19c/make-test.log`, `build8.log` and `unit-cpp-final.log` in the same directory.

- The exact timing of social retries and Cell damage attribution was reproduced with native
  handlers and simulated objects. The game runs also exercised keyboard and mouse responses,
  friendly fire and Rivals. Old untagged Cell hits still share a format with NPC bites.
- The Space tests replayed the actual row callbacks across state changes. The recipient test
  stretched the redraw interval deliberately. The ordinary gift, jump and vote cases clicked
  the visible controls. The late departure during a cash transfer was checked by code review.
- Both peers need the new reset flag to clear a guest's displayed approval immediately after
  a mode change. Older clients ignore it. This pass did not repeat the mixed-build matrix.
- The Tribe references disagree on whether the horn or didgeridoo occupies slot 4 or 6.
  The available evidence did not establish an incorrect action. Neither slot was remapped.

## Compatibility and remaining risks (2026-12-19, fix/stability-dec19)
<a id="dec19-boundaries"></a>

- Both peers need the updated Cell Rivals code to restore signed refunds, compare equal-total
  rejoin data and acknowledge a meal correction. The 20 mixed-build cases checked ordinary
  restores and rollbacks against `41a9c0d7`. Older readers skip the additional data.
- The first pass left two Cell cases open. BUG-1916 through BUG-1919 now cover delays
  beyond the timeout and a save loading after the initial report. Updated peers compare
  the guest's world serial. Earlier peers keep their timeout and cannot distinguish every
  late load. The two passes tested mixed versions against `41a9c0d7` and `47644c2e`.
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
EditorSaves.package and Pollination.package from that profile. The game commands
below select a short subset of the longer run list above.

```sh
make -j5 all test-win
make test TEST_JOBS=4
SPORE_HEADLESS=1 python3 tools/lab.py run vote_buttons,vote_caption,vote_mode_reset,civ_sw_leave_paused,civ_sw_replace --lane 2 --lane 3 --no-build
SPORE_HEADLESS=1 python3 tools/lab.py run give_changed,ui_cargo,space_give_pick,space_buttons,ff_tribe,rivals_tribe_polish --lane 2 --lane 3 --no-build
SPORE_HEADLESS=1 python3 tools/lab.py run rivals_cell,ui --lane 2 --no-build --in-order
SPORE_HEADLESS=1 python3 tools/lab.py run own_progress_rejoin,tribe_coop,civ_own_money,space_badge_editor,space_trade_restore,space_reward_away --lanes 3 --no-build
SPORE_HEADLESS=1 python3 tools/lab.py run cell_pause_rejoin,cell_warm_reconnect,tribe_chief_save,tribe_leader_scale,tribe_epic --lane 3 --lane 4 --no-build
SPORE_HEADLESS=1 python3 tools/lab.py run space_trade_restore_outgoing,space_trade_restore_burst,space_trade_restore_spice,space_trade_rank,space_trade_war --lane 2 --lane 5 --no-build
```

The Windows test target builds its executable only. Native Windows, Steam and a full
game lab sweep remain untested. No release was published. The lab used test profiles only.
