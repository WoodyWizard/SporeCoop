---
id: BUG-1853
title: Boot, UI: host IP list shows virtual Docker/WSL adapters first and RTSS crashes lack an explanatory dialog (#230)
status: open
kind: bug
stage: Boot, UI
reported: 2026-12-16
source: GitHub issue #230 (RTSSHooks.dll+0x367EE on v0.8.8.4) and YouTube review s3vYgL7E6yE
role: both
versions: 0.8.8.4
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Host address list surfaced unusable Docker/WSL/Hyper-V virtual IPs alongside LAN IPs without clarifying that private LAN IPs need a VPN/port-forward over the internet; crashes inside RivaTuner (RTSSHooks.dll) closed silently leaving players confused why Spore crashed.

## Root cause
(1) adapters.cpp:56-76 listed GetAdaptersAddresses in raw OS order without prioritizing gaming VPNs (Radmin/Tailscale/Hamachi/ZeroTier/WireGuard) or demoting virtual bridges (Docker/WSL/Hyper-V/VirtualBox/VMware), and coop_ui.cpp:917-925 lacked a LAN-only VPN hint; (2) sporekit/diag.cpp only logged RTSSHooks.dll advice to the text crash report without showing a user-facing MessageBoxW when a fatal crash faults in RTSSHooks.dll.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
