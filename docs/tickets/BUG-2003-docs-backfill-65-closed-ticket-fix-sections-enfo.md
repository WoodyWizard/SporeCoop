---
id: BUG-2003
title: Docs: backfill 65 closed ticket Fix sections, enforce check, and organize docs index
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 15)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 41b8d025
tests: tools/tests/tools_selftest.py, make test
signature:
docs: docs/README.md
related: BUG-0215
---

## Report
71 closed (`status: fixed`) tickets in `docs/tickets/` had empty, comment-only, stub (`Pending.`, `None.`, `Not fixed yet.`), or missing `## Fix` sections (56 v0.8.7 cluster tickets `BUG-1639..BUG-1694`, `BUG-0793`, 6 comment-only tickets `BUG-0580`/`BUG-0582`/`BUG-0899`/`BUG-1231`/`BUG-1456`/`BUG-1458`, and 8 older feature/test tickets `BUG-0022`, `BUG-0193`, `BUG-0865..0867`, `BUG-0871`, `BUG-0873..0874`). `tools/tickets.py check` did not enforce non-empty `## Fix` sections, and `docs/README.md` did not clearly separate live architecture guides from historical release plans and audits.

## Root cause
`tools/tickets.py` checked frontmatter fields, commits, test names, twin switches, and `## Verification`, but had no rule verifying that a `status: fixed` ticket actually documented its fix in `## Fix`.

## Fix
- Added `rule_fix()` to `tools/tickets.py` (`CHECKS`): every `status: fixed` ticket in scope must contain a non-empty `## Fix` section (or legacy `## Fix (...)` / `## Fixes` / `## Root causes & Fixes`) whose first non-empty line is not a placeholder (`Pending`, `TBD`, `TODO`, `None`, `Not fixed`). Identifiers such as `PendingShare` are preserved via word-boundary matching.
- Added negative and positive self-tests for `rule_fix()` in `tools/tests/tools_selftest.py` (`test_tickets_check`).
- Backfilled commit-verified `## Fix` sections (including explicit unit-test vs live-lab verification scope notes) across all 71 closed tickets (`BUG-0022`, `BUG-0193`, `BUG-0580`, `BUG-0582`, `BUG-0793`, `BUG-0865..0867`, `BUG-0871`, `BUG-0873..0874`, `BUG-0899`, `BUG-1231`, `BUG-1456`, `BUG-1458`, and `BUG-1639..BUG-1694`).
- Updated `docs/README.md` to clearly separate Current Architecture & Reference docs (`01`..`12`, `re/`, `INSTALL.md`, `REPORTING.md`, `known-issues.md`, `tickets/`) from Historical Plans, Audits & Archive (`plan-*.md`, `audit-0.7.15/`, `stability/`, `archive/`).

## Verification
no-fail-run: documentation hygiene and ticket linter rule verified via `tools_selftest.py`, `docs_lint.py`, and full-corpus `tickets.py check --all`.
- `python3 tools/tickets.py check`: `1989 ticket(s), 0 problem(s)`.
- `python3 tools/tickets.py check --all | grep ': fix:'`: 0 problems across the entire ticket corpus.
- `python3 tools/tests/tools_selftest.py tickets_check docslint`: `2 check(s), 0 failure(s)`.
- `python3 tools/docs_lint.py`: `3565 files, 0 problem(s)`.

## History
- 2026-12-20: opened.
- 2026-12-20: implemented `rule_fix()`, backfilled 71 closed tickets, and updated `docs/README.md` in `41b8d025`.
- 2026-12-22: released in 0.8.10.
