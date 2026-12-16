---
id: BUG-1853
title: Boot, UI: host IP list shows virtual Docker/WSL adapters first and RTSS crashes lack an explanatory dialog (#230)
status: fixed
kind: bug
stage: Boot, UI
reported: 2026-12-16
source: GitHub issue #230 (RTSSHooks.dll+0x367EE on v0.8.8.4) and YouTube review s3vYgL7E6yE
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3, 5a1c217e
tests: make test, ui_dropdowns_i18n
signature:
docs:
related:
---

## Report
Host address list surfaced unusable Docker/WSL/Hyper-V virtual IPs alongside LAN IPs without clarifying that private LAN IPs need a VPN/port-forward over the internet; crashes inside RivaTuner (RTSSHooks.dll) closed silently leaving players confused why Spore crashed.

## Root cause
(1) adapters.cpp:56-76 listed GetAdaptersAddresses in raw OS order without prioritizing gaming VPNs (Radmin/Tailscale/Hamachi/ZeroTier/WireGuard) or demoting virtual bridges (Docker/WSL/Hyper-V/VirtualBox/VMware), and coop_ui.cpp:917-925 lacked a LAN-only VPN hint; (2) sporekit/diag.cpp only logged RTSSHooks.dll advice to the text crash report without showing a user-facing MessageBoxW when a fatal crash faults in RTSSHooks.dll.

## Fix
Ranked IPv4 adapters in adapters.cpp (gaming VPNs first, public second, physical LAN third, virtual Docker/WSL/Hyper-V/VirtualBox/VMware bridges demoted/skipped) and appended localized LAN-only VPN/port-forward hint in coop_ui.cpp; added once-per-process RTSS crash MessageBoxW in sporekit/diag.cpp (RU/EN, gated on instance_id <= 1 and !SPOREKIT_NO_DIALOGS) when fatal crash faults in RTSSHooks.dll.

## Verification
- no-fail-run: reported in GitHub #230 (RTSSHooks.dll+0x367EE on v0.8.8.4) and review s3vYgL7E6yE.
- PASS make test and PASS ui_dropdowns_i18n in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3, 5a1c217e and verified for 0.8.8.5.
