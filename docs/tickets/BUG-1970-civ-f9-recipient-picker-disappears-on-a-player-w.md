---
id: BUG-1970
title: Civ F9 recipient picker disappears on a player without a wallet
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: F9 multi-player audit following BUG-1945 and BUG-1965
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b6beca4c
tests: civ_transfer_ui, civ_transfer_ui_off
switch: civ.wallet_picker
signature:
docs:
related: BUG-1468, BUG-1945, BUG-1965
---

## Report
In a 3-player Civilization session with own money enabled, if the currently selected F9 transfer recipient has no wallet (for example, a legacy guest playing on shared money or a guest elsewhere), the entire F9 send/recipient row disappeared, leaving the host unable to cycle past that player to reach another guest who does have a wallet.

## Root cause
`civ_send_money_to` in `mods/coop/coop.cpp` returned `false` without populating the target name when `!civ_wallet::host_has_wallet(tgt)`, causing `coop_ui.cpp` to hide both `D.civ_send_btn` and the recipient cycle button `D.civ_send_next`.

## Fix
- `mods/coop/coop.cpp` & `mods/coop/coop_ui.cpp`: added `COOP_FIX("civ.wallet_picker", "BUG-1970")`; `civ_send_money_to` keeps the candidate's name populated while returning `false` when the target lacks an active local wallet (`!civ_wallet::host_has_wallet(tgt) || own_world::peer_elsewhere(tgt)`), and `coop_ui.cpp` keeps `D.civ_send_btn` visible-but-disabled alongside the visible `D.civ_send_next` cycle button.
- `tools/tests/coop_civ_transfer_ui.py` & `tools/tests/suite.py`: added 3-player `civ_transfer_ui` and twin `civ_transfer_ui_off`.

## Verification
- FAIL twin `SPORE_FIX_OFF=civ.wallet_picker,civ.wallet_feedback` (`civ_transfer_ui_off`, `out/lab/20261219-145505`): picker disappeared on the walletless player and disabled state failed.
- PASS `out/lab/20261219-145505` and `out/lab/20261219-182653` (`civ_transfer_ui`, 3 players, 0 faults on all 3 games).

## History
- 2026-12-19: opened, fixed in `b6beca4c`, and verified live on 3 instances in `SPORE-lab`.
- 2026-12-19: released in 0.8.9.
