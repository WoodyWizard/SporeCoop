---
id: BUG-1971
title: Civ F9 reports a successful guest gift even when the host refuses payment
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Civ wallet audit following BUG-1818
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b6beca4c
tests: civ_transfer_ui, civ_transfer_ui_off
switch: civ.wallet_feedback
signature:
docs:
related: BUG-1468, BUG-1818, BUG-1970
---

## Report
When a guest clicked Send in F9 during Civilization own-money mode, the UI immediately displayed `"Sent $500"` and incremented the completed `transfers` counter even if the host rejected the transfer (for example, recipient has no wallet or is elsewhere), and the host silently dropped the refusal without notifying the requesting guest.

## Root cause
`civ_wallet::transfer()` on guests returned `true` immediately after queuing `K_TRANSFER` to the host and counted it as a completed transfer, `coop_ui.cpp` displayed `"Sent $500"` unconditionally, and `civ_wallet::on_message` on the host passed `nullptr` for the error string and never sent back a refusal notice.

## Fix
- `mods/coop/civ_wallet.h`, `mods/coop/civ_wallet.cpp`, `mods/coop/coop_ui.cpp`, `mods/coop/i18n.h`: added `COOP_FIX("civ.wallet_feedback", "BUG-1971")`, added `civ_wallet::sends_request()`, tracked guest requests in `g_n.requested` rather than `g_n.transfers`, displayed localized `"Transfer requested"` (all 5 languages) on submission, guarded `host_apply_transfer` on `game::mode_id() == modes::kCiv` and `!own_world::peer_elsewhere(to)`, and returned a private `MSG_NOTICE` refusal reason to the sender when the host rejects `K_TRANSFER` (including when own-money is inactive).
- `tools/tests/coop_civ_transfer_ui.py` & `tools/tests/suite.py`: added 3-player live test `civ_transfer_ui` and twin `civ_transfer_ui_off`.

## Verification
- FAIL twin `SPORE_FIX_OFF=civ.wallet_picker,civ.wallet_feedback` (`civ_transfer_ui_off`, `out/lab/20261219-145505`): guest immediately showed `"Sent $500"`, timed out waiting for refusal notice, and incremented completed `transfers` on submission.
- PASS `out/lab/20261219-145505` and `out/lab/20261219-182653` (`civ_transfer_ui`, 3 players, 0 faults on all 3 games).

## History
- 2026-12-19: opened, fixed in `b6beca4c`, and verified live on 3 instances in `SPORE-lab`.
- 2026-12-19: released in 0.8.9.
