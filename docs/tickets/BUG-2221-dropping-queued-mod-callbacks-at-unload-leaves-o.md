---
id: BUG-2221
title: Dropping queued mod callbacks at unload leaves owned co-op actions unreleased
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: frame_queue.py (local model)
signature:
docs:
related: BUG-0060, BUG-0860, BUG-1023
---

## Report
A queued F9 Space or Rivals action can retain its copied callback and all captured state after a hot
reload drops the queue entry. Each cancellation can leak another allocation. This concerns developer
reloads and test sessions where the game process survives unloading.

## Root cause
mods/coop/coop_ui.cpp:1943-1952 and 1982-1991 allocate a std::function and delete it only inside the
queued callback. Similar adapters appear in mods/coop/civ.cpp:950-952 and npc.cpp:2417-2418.
sdk/include/sporekit.h:138-139 transports a void pointer. sporekit/main.cpp:119-122 captures the pointer
by value. When sporekit/mods.cpp:92-100 removes mod tasks, sporekit/console.cpp:149-154 and task_drop.h
destroy only the host wrapper. It has no owner for the allocation. The old callback correctly never runs.

## Fix
Open. Use one owning co-op adapter with a module-local registry drained on unload, or add an optional
owned task API with an explicit destroy function called before module unmapping. Test both execution and
cancellation for exactly one disposal outside the queue mutex. Leave borrowed arguments and generation
tokens untouched.

## Verification
Compiled the actual F9 Space action adapter, host wrapper, production pump and drop_tasks_in. The fixture
held a weak reference to captured state, cleared the original row and released its own owner before
draining. Normal dispatch ran once and released the capture. Removing the matching callback left an empty
queue, zero action calls and one retained owner. A test-only reference to the allocation was then used to
free it. No module was actually unloaded.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
