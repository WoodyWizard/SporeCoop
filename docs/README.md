# SporeCoop Documentation

## Current Architecture & Reference

Core numbered guides describing the live architecture, protocol, reverse-engineered symbols, UI, testing lab, and development workflow:

1. [Architecture and loading into the game](01-architecture.md) - how code gets into the Spore process, lifecycle, symbol database.
2. [SporeKit and the mod toolkit](02-modkit.md) - mod API, console, `sporectl`, hot reload, screenshots, input.
3. [Co-op gameplay](03-gameplay.md) - what it looks like for players, shared-world rules, stages.
4. [Netcode](04-netcode.md) - protocol, synchronization, interpolation, host authority.
5. [Reverse engineering](05-re-notes.md) - methodology (REA + porting ModAPI addresses), discovered functions and structures.
6. [Testing](06-testing.md) - Bottles, two game instances, fake peer, automated tests.
7. [Co-op in all modes](07-modes.md) - mode adapters, places, shared resources, phase transitions.
8. [Interface](08-ui.md) - "Co-op" entry in the main menu, connection window, lobby, LAN game discovery (native Spore windows).
9. [Playing together in all phases](09-coop-design.md) - the "one world, one team" concept, what's done, engine breakdowns in [re/](re/).
10. [Development pipeline](10-dev-pipeline.md) - test lanes, the lab, warm resets, invariants, chaos bot, bad network, fixtures, git and knowledge rules.
11. [Rivals: own bases in one world](11-rivals.md) - the second session mode (design): every player with its own nest, tribe, nation and empire, a race through every stage, war, peace and alliances between players, influence over NPC factions, the draft and the Chronicle.
12. [AI playtest runner](12-ai-playtest.md) - automated long-run multi-instance AI playtesting across stages.
17. [Modding SDK](17-modding-sdk.md) - C99/C++17 cross-compiler SDK (v1.1), 12 API domains, 65 typed hooks, 50-mod porting matrix, and total-conversion extensions.
18. [CompatHub](18-compathub.md) - bundled default compatibility hub (`sporecoop.compathub`) covering 103 verified Spore mods with limit guards, zero-edit runtime shims, and official native mod auto-yield priority.

### Operational & Player Guides

* [Installation and troubleshooting](INSTALL.md) (for players), [Reporting a problem](REPORTING.md), [known issues](known-issues.md), [tickets index](tickets/README.md).
* [Contributing](../CONTRIBUTING.md), [Release trust](release-trust.md) (antivirus false positives, provenance, signing; owner steps), [security](../SECURITY.md).
* [Modding SDK Landing Page](../sdk/README.md) - `sdk/` directory map, 3 integration paths (native SDK / ModAPI bridge, `.package`, CompatHub), and AI coding agent setup.
* [Modding & Compatibility Agent Playbook](../sdk/AGENTS.md) - mod classification tree, static conflict audit checklist, SDK v1.1 pattern lookup, integration recipes, and verification steps for AI coding agents.
* [Copy-Paste AI Modding Prompts](../sdk/AI_PROMPT.md) - ready-to-use prompts for ModAPI bridges, new native SDK v1.1 mods, and CompatHub profiles `#104+`, plus Top 10 32-bit Spore modding pitfalls.
* [SporeCoop Modding Agent Skill](../.agents/skills/sporecoop-modding/SKILL.md) - concise step-by-step skill for AI coding agents adapting any Spore mod to SporeCoop.
* Stage-by-stage reverse engineering notes: [re/](re/).

## Historical Plans, Audits & Archive

Snapshots kept for traceability and historical links (do not treat these as current architecture; use the numbered guides above):

* Release work plans: `plan-0.7.5.md` through `plan-0.8.1.md`, `generalisation-plan.md`, `sync-architecture-plan.md`.
* Codebase audits and stability baselines: `audit-0.7.15/`, `stability/`, `stability-report.md`.
* Retired design notes and superseded plans: `archive/`.

## Target Game Build

Target game version: GOG "SPORE Collection", `SporebinEP1/SporeApp.exe`, the 2024 build, SHA-256
`dc04aee5...`, 24,895,536 bytes, which has ModAPI's March2017 layout (see section 5), and Steam (the same
code). The old GOG 2016 build (`922af7c7...`, 24,888,320 bytes) is not supported; its addresses were
removed in 0.7.15 and the mod tells such a game that it is not supported. Where each was tested: [INSTALL.md section 2](INSTALL.md#where-sporecoop-has-been-tested).
