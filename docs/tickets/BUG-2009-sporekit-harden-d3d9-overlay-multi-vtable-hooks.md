---
id: BUG-2009
title: SporeKit: harden D3D9 overlay multi-vtable hooks, Ex devices, unconditional probe-device rejection, COM teardown, and Depth-Stencil isolation
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 2 D3D9 & overlay black-screen audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 0ef6844e
tests: make test, display_settings
signature:
docs:
switch: none (D3D9 stability and overlay compatibility fix; always on)
related:
---

## Report
Audit of `sporekit/d3d9hook.cpp` exposed five real-world black-screen / crash / input-loss failure modes with overlays (Steam, Discord, RTSS, DXVK/Proton):
1. Single global original-pointer slots could be overwritten when an overlay/wrapper created a second D3D9 vtable.
2. `Direct3DCreate9Ex` / `CreateDeviceEx` were not hooked, missing D3D9Ex paths.
3. Dummy 1x1 overlay probe devices were only rejected when `g_dev != nullptr`, allowing an early probe device created before Spore's real device to hijack `g_dev`.
4. SporeKit COM resources held on an old device were released after (instead of before) `o_CreateDevice`, risking device-recreation leaks/failures.
5. Overlay drawing did not save/clear/restore the active Depth-Stencil surface, allowing depth-test rejection or corruption, and `GetForegroundWindow() == NULL` under Proton/Wayland/Steam Overlay blocked overlay input.

## Root cause
`d3d9hook.cpp` assumed a single un-wrapped `IDirect3D9` vtable, no early dummy probe devices, and Windows-only non-null `GetForegroundWindow()`.

## Fix
- Introduced `VtableHookList<Fn>` (tracking up to 8 distinct vtable function pointers) and hooked `Direct3DCreate9Ex` / `CreateDeviceEx` in `sporekit/d3d9hook.cpp`.
- Made dummy overlay probe-device rejection unconditional (even when `g_dev == nullptr`).
- Released SporeKit COM resources on the old device before invoking `o_CreateDevice`.
- Saved, cleared, and restored the active Depth-Stencil surface around overlay rendering, and added a Proton/Wayland `GetForegroundWindow() == NULL` fallback.

## Verification
- no-fail-run: verified via clean `make all`, `make test`, and live D3D9 rendering/device-reset tests (`display_settings` + Wave 3 live lab batch).
- PASS `make test` and live D3D9 lab `out/lab/20261222-105725` (`display_settings`, 28/28 non-stale PASS).

## History
- 2026-12-22: filed and fixed during Wave 2 D3D9 audit.
- 2026-12-22: released in 0.8.10.
