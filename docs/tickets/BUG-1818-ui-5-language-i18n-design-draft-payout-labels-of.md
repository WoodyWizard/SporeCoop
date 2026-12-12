---
id: BUG-1818
title: "UI & 5-language i18n design: Draft payout labels, off-in-Rivals badges, rescue CD HUD feedback, Vote Reject button, Together Send Sporebucks, and 100% 5-language strings"
status: fixed
kind: bug
stage: UI
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-39, GD-65, GD-66, GD-69)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, ui, ui_golden, civ_own_money
signature:
docs:
related:
---

## Report
UI transparency and localization gaps audited on v0.8.8.1:
1. GD-39: Together civ.own_money lacked an F9 UI button to transfer Sporebucks between partners.
2. GD-65/69: F9 Settings lacked '(off in Rivals)' badges and accurate all.dna_pace / all.party_difficulty labels; Draft lacked clear payout labels; Revive/Repair cooldowns lacked amber HUD feedback.
3. GD-66: Active votes lacked a 'Not yet' / 'Veto' reject button.
4. All new strings required 100% 5-language (EN/RU/ES/DE/PT-BR) i18n.h coverage and golden UI screenshot verification.

## Root cause
Verified across mods/coop/coop_ui.cpp, mods/coop/settings_core.h, mods/coop/i18n.h, mods/coop/notify.cpp, and tools/tests/golden/*.png.

## Fix
Implemented all UI and localization updates:
- Added Draft payout labels, '(off in Rivals)' F9 Settings badges, clarified all.dna_pace and all.party_difficulty labels/tooltips, Revive/Repair cooldown amber HUD feedback, Vote 'Not yet'/'Veto' button, creation/history/role lock indicators, and Together civ.own_money 'Send $500' transfer action.
- Expanded i18n::kStrings to 1,145 entries (0 missing literals across all 5 languages, 38/38 kSettingsTr).
- Updated and visually verified the 4 intentionally changed golden reference images (settings_menu.png, settings_host.png, settings_guest.png, space_host.png).

## Verification
- no-fail-run: UI/i18n audit cluster (GD-39, GD-65, GD-66, GD-69) verified via unit-lint (i18n completeness, glyph_lint) and live Wine UI golden suite.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab ui (out/lab/20261211-193500), civ_own_money (out/lab/20261211-195738), ui_golden (out/lab/20261211-195834, 12/12 steps), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
