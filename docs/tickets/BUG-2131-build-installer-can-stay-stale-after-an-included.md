---
id: BUG-2131
title: Build: installer can stay stale after an included updater header changes
status: open
kind: tooling
stage: Tools
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch: cq/w1-build-infra-sec
commits: 5f4789c6
tests: make test-win
signature:
docs:
related: BUG-1993
---

## Report
After a header edit both test binaries rebuild correctly but the installer can stay up to date with older code. The clean build is unaffected.

## Root cause
The installer rule in Makefile:100 depends on a manual subset of headers. installer/install.h includes updater/winupdate.h, which is missing from the installer prerequisites. The new per-source win_tests objects correctly track it.

## Fix
Compile every `SporeCoopSetup.exe` source (`installer/setup.cpp`, `installer/install.cpp`, `updater/winupdate.cpp`, `updater/pack.cpp`, `updater/sha256.cpp`) into its own object file under `build/obj/setup/` with `-MMD -MP` and `-include $(SETUP_OBJ:.o=.d)`. Track `SETUP_VERSION` via a version stamp (`build/obj/setup/.version`) so version overrides and `COOP_VERSION` updates recompile setup objects, while preserving `setup_rc.o`, `setup.manifest` (written atomically), `setup.ico`, `-municode -mwindows -static`, and the Windows link libraries.

## Verification
no-fail-run: build-system incremental dependency check (no live game run required).
- FAIL on baseline (`dd614365`): in a disposable archive, clean build `build/SporeCoopSetup.exe`, append `#error BaselineWinUpdate` to `updater/winupdate.h`, and run `make build/SporeCoopSetup.exe` -> printed `make: 'build/SporeCoopSetup.exe' is up to date.` (stale installer).
- PASS on candidate (`5f4789c6`): in a disposable archive:
  1. Clean build of `build/host/asan-ubsan/infra_crypto_equivalence_tests`, `build/win_tests.exe`, and `build/SporeCoopSetup.exe` (`pe_version.py --expect 0.8.14` passed) followed by a no-op rebuild (`is up to date.`).
  2. Planted `#error ReviewHostHeader` in `mods/coop/host_world.h` and `#error ReviewWindowsHeader` in `updater/winupdate.h`: all three targets failed on the planted errors, including `make build/SporeCoopSetup.exe` failing with `updater/winupdate.h: error: ReviewWindowsHeader`.
  3. Restored headers and planted `#error ReviewTransitiveCrypto` in `sdk/include/sc_crypto.hpp`: `make build/SporeCoopSetup.exe` failed on the transitive header error.
  4. Restored and built with `SETUP_VERSION=0.9.99`: recompiled setup objects and embedded UTF-16LE `SporeCoop 0.9.99`; restored back to `0.8.14`.
  5. Touched `installer/setup.rc`: rebuilt `setup_rc.o` and relinked `SporeCoopSetup.exe`.
  6. Edited unrelated `mods/coop/host_world.h`: `make build/SporeCoopSetup.exe` stayed `is up to date.` (no relink).

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Fixed in `5f4789c6` on `cq/w1-build-infra-sec` with disposable archive FAIL->PASS incremental verification (status left open until wave merge regenerates `docs/tickets/README.md`).
