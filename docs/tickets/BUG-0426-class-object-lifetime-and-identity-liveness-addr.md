---
id: BUG-0426
title: class: object lifetime and identity (liveness, address reuse, our objects in saves) (umbrella)
status: open
kind: bug
stage: All
reported: 2026-11-01
source: generalisation audits 2026-11-01 (docs/generalisation-plan.md)
role: 
versions: 
fixed_in:
branch: fix/stability-dec19
commits: e0f359c9, 423016ca, 40ce8d97, 4d9bb5c9, 732fe970, f3d6c121
tests: tribe_mirror_lifetime, civ_mirror_lifetime, nest_mirror_epoch, puppet_freed, space_coop, space_stale, save_hygiene
signature:
docs: docs/generalisation-plan.md G9, docs/01-architecture.md#arch-mirror-registry, docs/re/creature.md#creature-save-strip
related: BUG-0020, BUG-0470, BUG-0522, BUG-0842, BUG-0951, BUG-1140, BUG-1675, BUG-1827, BUG-1831, BUG-1973, BUG-1978
---

## Report
Fixed one site at a time: BUG-0040, 0044, 0054, 0066, 0081, 0099, 0171, 0223, 0300 (Creature proxies), 0342 (Cell puppets).
Siblings not covered: Tribe and Civ held pointers checked with object_alive which reads freed memory (tribe.cpp:658/890/933/1034/1884, civ.cpp:1118/1884/1939/1970) (obs); identity by raw pointer in game::is_puppet, creature_hp g_puppets, npc g_proxy_of/g_host_npcs/g_ai_target, tribe g_hm/g_gid_of/chiefs, civ g_city_owner/g_hv/g_gv_of, squadron g_hid (obs); raw puppet_of passed to TakeDamage as attacker (npc.cpp:1502, social.cpp:503) (inf); savestrip rules Creature only (only add_filter user nest.cpp:626): tribe mirrors, SpawnNpcTribe tribes, civ vehicle mirrors, UFO mirrors/puppets, fallback puppet in the host's pack herd (modes.cpp:59-60) (inf); SaveGame hook lives in space_allies and is skipped when ~36 Space symbols are missing (tribe.cpp:1665) (obs); host forgets partner puppet UFOs without destroying them (coop.cpp:366-379) (obs); deferred destroy creatures only (game.cpp:767); WorldToken stage epoch Creature-only.
General fix: identity = pointer + serial everywhere; liveness from the game's noun list, lint against object_alive on stored pointers; one registry of mod-made objects for savestrip (all stages) and destroy; independent SaveGame hook. Outcome check: chaos lane frees/recreates objects per stage; save/load per stage with no mod objects.
Source: docs/generalisation-plan.md G9.
<!-- what the player (or the test) saw, in our words; no player names, no paths from their PC -->

## Root cause
A name in an object list only proves an object exists at that address. It can be a
different actor. BUG-0951 and BUG-1140 resolved the Tribe, Civ and Creature proxy tables.
Two independent lookups still used an address alone in this audit, the fleet maps and
the global list used by native creature AI.

## Fix
- BUG-1973 adds ship serial checks to the fleet leader and mirror bindings, including
  combat and retirement. BUG-1978 adds the original serial to the global puppet
  registration. The per-player Remote check from BUG-1831 did not cover these lookups.
- BUG-1675 moved the global SaveGame hook to `savestrip.cpp` and handles fallback
  puppets sharing the avatar herd. Civ and Space register their own save hooks and
  filters (BUG-0470, BUG-0522). BUG-1827 checks the guest pack's saved identity.
- An ordinary guest nest herd remains a distinct case. `npc::proxy_herd` can choose
  the game's own nest herd. `savestrip::creature_filter` returns early for such
  a herd unless the creature was removed from the avatar herd. Simply writing null
  would risk leaving a null member in the game's vector (BUG-0256).

## Verification
- PASS in out/lab/20261219-144430, GOG 2024. In both `tribe_mirror_lifetime` and
  `civ_mirror_lifetime` the game reused the address once and the replacement kept
  its local ownership. `nest_mirror_epoch` retained zero of two old references.
- `space_coop` caught a 2.50 HP loss on a replacement ship in out/lab/20261219-145039.
  Both `space_coop` and `space_stale` passed in out/lab/20261219-145540 (BUG-1973).
  In out/lab/20261219-145505, `puppet_identity_off` accepted a controlled substitution
  and `puppet_freed` rejected it, then recovered from all three actual destructions
  (BUG-1978).
- Open check for a guest save made while still connected. Record a non-pack proxy
  in a native nest herd, inspect its serialization and reload the guest's copy alone.
  Compare herd membership, NPC behavior and missing tuning. The host-only
  `save_hygiene` reload cannot establish this case. The historical guest observation
  found a normal NPC after reload, with no demonstrated gameplay harm.

## History
- 2026-11-01: opened.
- 2026-11-03: fix/w40-crashes: one class piece in the game itself: every NPC stimulus naming a creature is cleared before the creature is destroyed (npc.stale_sender, BUG-0456), and the attack node ends when the destroy clears its target (BUG-0453).
- 2026-11-10 (plan/w47-closed-fixed): fixed-ticket review of BUG-0020: also a guest's NPC proxies in the game's nest herds go into the guest's own save (savestrip.cpp:59-63, creature_filter needs own_kind_herd at 111-112); no harm seen (a loaded proxy acts as a normal NPC), noted here and not ticketed.
- 2026-11-12 (fix/w48-freed, 0.7.13 L1): the shared check of the class: game::listed / game::LiveRef (game.h: the object list once a frame, exact inside it through the DestroyInstance hook and the serial counter 0x167BE28; identity = pointer + serial), used for NPC proxies (BUG-0842, BUG-0805), nest herds (BUG-0843), Tribe mirrors (BUG-0844), deferred destroys (BUG-0825), the partner's puppet in effects (BUG-0795); a freed block comes back to the next object of its type within 0.3-1.3 s (docs/re/creature.md#creature-freed-block-reuse). Left: BUG-0951 (Tribe and Civ tables).
- 2026-12-19: Reviewed the registry and save paths. Added BUG-1973 and BUG-1978. Kept native nest-herd serialization separate from host save verification.
