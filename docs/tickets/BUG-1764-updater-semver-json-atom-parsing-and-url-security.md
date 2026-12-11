---
id: BUG-1764
title: "Updater Parsing & Versioning: Support SemVer Prerelease Ordering, Harden JSON/Atom Parsing, and Pin Asset Download URLs to Expected Repo"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0094, BUG-0392, BUG-1545
---

## Report
Source verification of `updater/pack.cpp`, `updater/winupdate.cpp`, and `installer/setup.cpp` confirmed 3 versioning, parsing, and download-origin security bugs:
1. **[HIGH - `UPD-05`] `compare_versions()` ignores prerelease suffixes (`-rc1`, `-beta1`), breaking prerelease-to-final updates, local-vs-remote selection, and downgrade checks (`updater/pack.cpp:296-327`; callers: `autoupdate.cpp:129, 162`, `install.cpp:282, 299`, `setup.cpp:281, 307`):**
   - `compare_versions()` breaks out of its loop at the first non-digit/non-dot (`313-316`), returning `0` for `compare_versions("0.9.0", "0.9.0-rc1")`.
   - Players on `0.9.0-rc1` (installed via `BUG-1545` version picker) see `UpToDate` when final `0.9.0` ships (`autoupdate.cpp:129`), forced apply rejects final `0.9.0` as `"not newer"` (`162`), `install.cpp:282` prefers local `-rc1` over remote final, and `install.cpp:299` skips `Result::Older` downgrade protection.
2. **[HIGH - `UPD-09`] `json_str()` ignores JSON nesting/types/escapes and `github_download()` accepts arbitrary GitHub repos and plaintext `http://127.0.0.1:` (`updater/pack.cpp:333-356, 440-467`):**
   - `json_str()` (`333-351`) uses raw `std::string::find` without tracking object depth, string literals, or `\"` escapes: a `null` value (e.g. `"tag_name": null, "name": "x"`) skips `null,` and returns `"name"`.
   - `parse_release()` (`450-465`) scans the full JSON text for `"browser_download_url"`, so any matching text inside `"body"` (serialized after `"assets"`) overwrites `pack_url`, `sums_url`, or `setup_url`.
   - `github_download()` (`353-356`) allows any `https://github.com/<any-owner>/<any-repo>/...` and unconditionally permits plaintext `http://127.0.0.1:` even when `api_url` is `https://api.github.com/...`.
3. **[MEDIUM - `UPD-12`] `releases.atom` fallback extracts arbitrary `/releases/tag/` links from `<content>` and promotes prereleases to default `(latest)` on API rate limit (`updater/pack.cpp:547-578, 635-669`; `updater/winupdate.cpp:325-337`; `installer/setup.cpp:385-388`):**
   - `parse_releases_atom()` scrapes every `"/releases/tag/"` substring anywhere in the Atom XML, and `release_from_redirect()` (`635-669`) never checks that the URL matches `base`, so release notes mentioning another repo's `/releases/tag/vX` inject bogus entries into the version picker.
   - All Atom entries have `prerelease = false`, so on GitHub API 403/429 rate limits `default_release()` (`setup.cpp:387`) promotes a prerelease as `(latest)`.

## Root cause
Version comparison stopped at numeric prefixes, JSON/Atom parsing relied on naive substring scanning, and URL allowlisting was decoupled from `api_url`.

## Fix
1. Extend `compare_versions()` to parse optional `'-'` prerelease suffixes after comparing the 4 numeric parts: empty (final) > non-empty (prerelease), comparing dot-separated prerelease identifiers numerically (when all digits) or case-insensitively.
2. Replace `json_str()` / `parse_release()` asset scanning with a proper state-machine JSON scanner (matching `json_top_bool()`) that respects nesting depth, string escapes, and reads `browser_download_url` strictly inside the top-level `"assets"` array.
3. Derive the expected download URL prefix from `api_url` (allowing `http://127.0.0.1:<port>/` only when `api_url` itself uses loopback HTTP) and validate every asset URL against it.
4. Restrict `parse_releases_atom()` to `<entry>` `<link ... href="..."/>` matching the expected repo prefix, and query `/releases/latest` redirect (`http_location()`) to identify the true stable default release (marking newer tags as prerelease).

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/updater_tests.cpp` covering SemVer prerelease ordering (`0.9.0-alpha.1 < 0.9.0-beta.1 < 0.9.0-rc1 < 0.9.0`), JSON `"body"` injection / `null` values / escaped quotes, cross-repo URL rejection, loopback-HTTP rejection on HTTPS `api_url`, and Atom `<content>` link filtering.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
