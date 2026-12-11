---
id: BUG-1723
title: "Civ Wire Authority: free CMD_BUYCITY/CMD_CAPTURE, instant NPC annexation, Rivals comm Sporebucks printer/trade hijack, unsolicited specialty & Influence farm"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: host
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related: BUG-0877, BUG-0878, BUG-1640, BUG-1702
---

## Report
Five verified Host wire-authority exploits in Civilization Together and Civ Rivals:
1. **[CRITICAL - FREE CITY BUY & INSTANT CAPTURE] `mods/coop/civ_host.cpp:1616-1680` (`CIV-03`):**
   - `CMD_CAPTURE` (kind 7) performs zero check that Host was recently away, zero check on capture progress (`cCity +0x748`), and zero unit proximity check; any Guest can capture any NPC city (or non-capital War rival city) in 1 frame.
   - `CMD_BUYCITY` (kind 6) passes guest-supplied `price >= 0.0f` directly to `o_CityBuy` (`0x00BE99A0`). `objdump` confirms `0x00BE99D1` only calls `GetBuyPrice` if `price == -1.0f`; for `price = 0.0f` it skips `GetBuyPrice` and `CanBuyCity` and immediately captures the city for `$0`.
2. **[CRITICAL - INSTANT NPC NATION ANNEXATION] `mods/coop/civ.cpp:5041-5071`, `mods/coop/civ_rivals.cpp:2245-2265` (`CIV-04`, `C6-1`):** Neither Together `kCmdCommSurrender` nor Rivals `kSkCommAction` (`0x3EF09234`) verifies that the NPC nation actually offered surrender or meets surrender eligibility; a Guest can annex every NPC nation on minute 1.
3. **[CRITICAL - INFINITE SPOREBUCKS PRINTER, HIRE SPOOF & TRADE HIJACK] `mods/coop/civ_rivals.cpp:2190-2285` (`CIV-05`, `C6-1`):**
   - `0xE7977907` (+4000) and `0x9F0FF4CB` (+2000) never verify an active NPC offer or that `speaker_civ` actually had the funds (`host_spend_civ_money` clamps NPC at `0` while `host_credit_player` always credits full `+4000`/`+2000`), allowing unlimited Sporebucks printing, NPC draining, and arbitrary war/ally relation event injection.
   - `0x91386D6C` (Hire Attack) trusts wire `m.amount > 0.0f` (hire for `$0.01`) and allows `speaker_pid >= 0` (player civs).
   - `0xCADAC8A0`/`0x1125D6A9` (Accept/Decline Trade) never checks `pol_of(tcity) == actor_pol`, letting Guest 1 hijack Host's or Guest 2's NPC trade routes; `0x6BA64250` dismisses any NPC's active comm.
4. **[HIGH - UNSOLICITED SPECIALTY SWAPS & $0.0001 INFLUENCE FARM] `mods/coop/civ.cpp:2545-2568`, `mods/coop/civ_rivals.cpp:3534-3569`, `mods/coop/civ_rivals_logic.h:1281-1294` (`CIV-12`):** `host_specialty_answer` (`kCmdSpecialty`) never checks whether Host sent a Keep/Convert prompt for `(from, city)`, allowing mid-game specialty swaps on any owned city (including Rivals capitals). `can_send_gift` accepts any `amount > 0.0f` and `host_apply_gift` unconditionally grants `+5` Influence with no minimum gift size or cooldown (`$0.01` -> `+500` Influence).
5. **[MEDIUM - CROSS-MODE SURRENDER LEAK] `mods/coop/civ.cpp:5041-5058` (`CIV-22`):** `kCmdCommSurrender` resolves `pc = player_civ()` (Host's nation) even when `civ_rivals::active()`, letting a Guest force Host's nation to annex an NPC nation in Civ Rivals.

## Root cause
Host command handlers trusted client-initiated comm/diplomacy/capture/gift packets without authoritative Host-side state tracking or native price/eligibility queries.

## Fix
- For `CMD_BUYCITY`: ignore wire `price`; require `CanBuyCity(city, pol_of(pc))` (`0x00BD8110`) on Host, compute authoritative `GetBuyPrice` (`0x00BE93A0`), reject if `<= 0.0f`, and charge `real_price`.
- For `CMD_CAPTURE`: restrict to active Host-away handover window (or verify capture meter progress).
- Track Host-side pending NPC surrender/offer/trade-prompt records `(speaker_pol, target_pid, action_id, ...)` populated when Host observes NPC comm events; consume and verify NPC funds before crediting; reject `kCmdCommSurrender` unconditionally when `civ_rivals::active()`; compute Hire Attack cost authoritatively on Host and reject `speaker_pid >= 0`; require `pol_of(tcity) == actor_pol` on trade responses.
- Track `pending_spec_prompt[city_serial] = {from, expires_at}` for `kCmdSpecialty`.
- Require a minimum gift amount (e.g. `>= 100.0f` / `>= 500.0f` for Influence) and per-sender Influence cooldown in `host_apply_gift`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Unit tests in `tests/civ_tests.cpp` and `tests/fuzz_decoders.cpp` verifying rejection of `$0` buy, unsolicited surrender/offers/specialty, cross-player trade hijack, and micro-gift Influence spam.
- Live SPORE-lab `civ` and `rivals_civ` smoke runs.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
