---
id: BUG-2212
title: A deferred Space Give action can send tool charges to a different player in the same slot
status: open
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: give_slot.py (local source harness)
signature:
docs:
related: BUG-0196, BUG-1953, BUG-1972
---

## Report
In Together, queue Give on the Space page for a partner. Before the click runs, replace that
partner with another player assigned the same slot. The sender can lose the displayed number of
tool charges and the outgoing gift is addressed to the replacement. If the slot stays vacant,
the gift correctly fails without deducting charges.

## Root cause
* `mods/coop/coop_ui.cpp:3413,1943-1952` stores and copies the F9 action for execution outside
  the frame. The Give row in `space_trade.cpp:2843-2854` shows a name but keeps only the item
  key, quantity and numeric slot in the callback. The slot can be reassigned
  (`net/session.cpp:307-317`).
* `partner_here` (665-673) checks current occupancy by ID. `give_tool` (802-840) checks
  permissions and availability, takes charges and writes `K_TOOL` using that slot. No step checks
  whether the displayed recipient still occupies it. The sale guard for BUG-1953 already
  compares the current partner key and world with those shown (846-860, 2884-2890).

## Fix
Open. Bind the Give action to the displayed recipient and world before deferral. Compare the
current session identity, partner key or slot generation, and world before removing charges.
Reject a changed recipient with feedback. Preserve checks for available charges, alliance,
restoration and trade settings. A display name alone is insufficient if two players share it.

## Verification
Local `out/review-main-c4c41e0d/modules/space/give_slot.py` and `give_slot.log`. The C++ harness
uses the actual gift row, captured action, recipient lookup, `give_tool` and wire codec. It stubs
the roster, inventory and transport. Each run starts with 12 charges and a button offering 5.
* Same player in slot 1 left 7 charges and addressed the original player.
* An empty slot or replacement in slot 2 left 12 charges and sent nothing.
* Replacing the player in slot 1 left 7 charges and addressed the replacement.

No game run. The harness forces the interval between selection and callback. Exercise the same
case using the Space deferred-button test hook and include a replacement with the same name.

## History
- 2026-12-29: Opened after reproducing a stale Give callback against main c4c41e0d.
