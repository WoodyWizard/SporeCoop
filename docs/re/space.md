# Space stage RE: squadron co-op (GOG 2016 build, sha256 922af7c7…)

Static analysis only (llvm-objdump of `SporebinEP1/SporeApp.exe`, image base 0x400000, no runtime
checks). All conventions are MSVC x86: `thiscall` = `this` in ECX, callee pops `ret N` bytes.
Confidence: **V** = verified in this build's disassembly (prologue/ret/field use seen),
**P** = ported from ModAPI and consistent with code but not traced end to end,
**U** = unverified/hypothesis. Space code at 0x0102xxxx–0x0107xxxx has the *same* addresses as
ModAPI March2017 (port delta 0), 0x00Bxxxxx–0x00Cxxxxx is shifted by −0x10…−0x30.

Note: `overrides_922af7c7.sym` names `0x01020F30` "TimeOfDay_Unavailable" and `0x01021110`
"TimeOfDay_GetObject"; they are really `Simulator::GetCurrentContext()` (`mov eax,[0x16DEA6C];
mov eax,[eax+0x10]`) and `Simulator::GetActivePlanet()` (ModAPI names, same addresses).

## 0. Object layout recap (`cGameDataUFO`, size 0x818)

Vtables written by the ctor 0xC3C9B0 and the dtor 0xC3BAE0 (V):

| subobject | offset | vtable |
|---|---|---|
| cGameData (main) | +0x000 | 0x0146C7E0 (Cast +0x0C = 0xC36FC0, GetNounID +0x20 = 0xC37160 → 0x18EBADC, GetCastID +0x38 → 0xB033B403, SetPoliticalID +0x48 = 0x804880, GetPoliticalID +0x4C = 0x5AADB0 `mov eax,[ecx+0x30]`) |
| DefaultRefCounted | +0x004 | 0x0146C7CC |
| cLocomotiveObject | +0x034 | 0x0146C6D0 (SetPosition +0x38 = 0xC37B70, SetOrientation +0x3C = 0xC88850, Teleport +0x44 = 0xC888C0, GetModelKey +0x98) |
| ? (+0x108) | +0x108 | 0x0146C6C8 |
| cCombatant | +0x508 | 0x0146C660 (GetPoliticalID +0x10 = 0xC69020, GetWeapon +0x14 = 0xC37870 → [ufo+0x790], TakeDamage +0x18 = 0xC3CEA0, GetMaxHitPoints +0x58) |
| cBehaviorList | +0x5D0 | 0x0146C640 |
| IUnmanagedMessageListener | +0x5E8 | 0x0146C638 (HandleMessage = 0xC3B6A0, ret 8) |

Fields (V unless noted): cGameData `mbIsDestroyed` +0x21 (IsDestroyed 0xB182E0 (~ superseded 2026-12-28, see [correction](#space-isdestroyed-getter))), `mID` +0x24
(= `++[0x167CE08]` in `cGameNounManager::CreateInstance` 0xB20B80 - per-process counter, unique
while the session lives), `mPoliticalID` +0x30; loco pos +0x38, rot +0x44, vel +0x1FC,
movement controller `loco+0x4CC` = ufo+0x500; combatant max HP +0x534, HP +0x540,
`mbInvincible` +0x588, `mpTarget` +0x550 (P); `mUFOType` +0x714 (0 = player, see UfoType below),
`mNextPosition` +0x718, `mNextVelocity` +0x724, `mNextOrientation` +0x730, `mOffsetFromPosition`
+0x740, `mbAtDestination` +0x74C, `mDestination` +0x750, `mZoomAltitude` +0x768 (planet: radius
of the flight sphere), `mDesiredModelKey` +0x780 (ResourceKey, printed by the debug dump 0xC3E150),
NPC weapons +0x790 (`mpNPCWeapon`), +0x794 ground, +0x798 near-air, +0x79C medium-air, +0x7A0
far-air, +0x7A4 abduct, current target refs +0x7A8 / +0x7AC (getters 0xC38C40 / 0xC38CC0),
`mEnergy` +0x7F4, `mMaxEnergy` +0x7F8.

UfoType (ModAPI SimulatorEnums): 0 Player, 1 UberTurret, 2 Raider, 3 ?, 4 Bomber, 5 Abductor,
6 Defender, 7 ?, 8 AmbushPirate, 9/10 ?, 11 SecurityDrone.

## 1. Enumerating UFOs in the current scene

| what | address | signature | conf |
|---|---|---|---|
| `GetData<cGameDataUFO>` helper | **0x00AD48B0** | `eastl::vector<cGameDataUFO*>* __thiscall(cGameNounManager*)`: pushes the 5 args below, calls GetData, returns `container+4` (the vector `{begin,end,cap}`), plain `ret` | V |
| `cGameNounManager::GetData` | 0x00B21260 | `tGameDataVectorT* __thiscall(mgr, create, clear, add, filter, nounID)`, `ret 0x14`; rebuilds the cached vector from the noun list (+0x78) only when the container's dirty byte is set | V |
| callbacks for UFOs | create 0xCD7E80, clear 0xD3D3D0, add 0xAD47B0 (casts to 0xB033B403, AddRef, push_back), filter 0xB1E410 (`obj->GetNounID()==noun`), noun 0x18EBADC | | V |
| `cGameNounManager::Get` | 0x00B3D3D0 | cdecl () | V (existing) |
| `cSimulatorSpaceGame::Get` | 0x01002A70 | cdecl (); `mNPC_UFOs` vector at +0x78 (offset from the attribute table 0x139D420) | P |
| `cStarManager::Get` / `GetEmpire(pol)` | 0x00B3D370 / 0x00BA94A0 | `cEmpire* __thiscall(starMgr, uint32 politicalID)` (used exactly so by SpawnUFO) | V |

Evidence: ~40 call sites use the exact sequence
`push 0x18EBADC; push 0xB1E410; push 0xAD47B0; push 0xD3D3D0; push 0xCD7E80; mov ecx,nounMgr;
call 0xB21260` and iterate `[ret+4]..[ret+8]` (e.g. 0x1000C60 kills all type-3 UFOs of the
player empire: `cmp [esi+0x714],3`, `GetPoliticalID`, then `TakeDamage`).

The list contains **every** live UFO noun: the player UFO (type 0, also
`cSimulatorPlayerUFO::Get()+0x40`; the singleton pointer is `[0x016DC9F4]`), our puppets, NPC
UFOs on the planet or in the system. Skip `mbIsDestroyed` (+0x21) and HP ≤ 0.

Per-UFO data to replicate:

| field | read |
|---|---|
| net identity | host keeps `map<cGameDataUFO*, net_id>`; `mID` +0x24 is a convenient stable key on the host only (counter differs per process) |
| owner | `mPoliticalID` +0x30 (or vtable +0x4C). Empire = `cStarManager::GetEmpire(pol)`; player = `GetPlayerEmpireID()` 0x1020F40 |
| type | `mUFOType` +0x714 |
| model | `mDesiredModelKey` +0x780 (12-byte ResourceKey) - pass to SpawnUFO on the mirror |
| pose | loco +0x38 / +0x44 / +0x1FC, plus `mDestination` +0x750, `mZoomAltitude` +0x768 |
| HP | +0x540 / +0x534; invincible +0x588 |
| place | same as players: `SpacePlayerData` context (planet id / star id) |

Recipe (host → guests, 10 Hz like NPC_STATE in the creature stage):
1. Each frame (or 10 Hz) in space: `vec = thiscall(0xAD48B0, cGameNounManager::Get())`; for each
   `u` with `u->mUFOType != 0` and not one of our puppets: assign/lookup net id, send
   `{net_id, type, pol, modelKey, pos, rot, vel, hp, maxhp, place}`; UFOs missing from the list
   → `UFO_DESPAWN`.
2. Guest: on first sight `SpawnUFO(type, &pol, &modelKey)` (0x102ACC0, cdecl, `ret`; model ptr may
   be null → default model; on a planet it calls `0xC3AB80` to put the UFO on the flight sphere),
   then drive it like a puppet (§4). Despawn with `cGameNounManager::DestroyInstance` 0xB224F0.
3. Guest must not have its own NPC UFOs: hook `SpawnUFO` 0x102ACC0 and `CreateUFO` 0x102AC60
   (cdecl `(UfoType, cEmpire*)`, calls `Initialize`) and return null for non-mod calls while a
   co-op guest is in space (keep a thread-local "mod is spawning" flag), and destroy any
   non-mirror UFO with type ≠ 0 found in the GetData list (callers of SpawnUFO such as raid
   code must tolerate null - **U**, check each caller before enabling; alternative is
   spawn-then-destroy next frame). SpawnUFO callers (functions): 0xC5D2C0, 0xD4C150, 0xFF8980,
   0xFF96B0, 0xFFA630, 0x1025200, 0x102B500, 0x102B790; CreateUFO callers at 0xFDAEDA,
   0x1008B3A, 0x1008FF2, 0x100923F, 0x10095C4, 0x100B004, 0x102B204, 0x10387F8, 0x1038B01.

## 2. Player weapons → damage

Every space weapon ends in the target combatant's virtual `TakeDamage` (combatant vtable +0x18).
For UFOs that is **0x00C3CEA0** - the single hook point for both directions.

### 2.1 `cGameDataUFO::TakeDamage` 0x00C3CEA0 (V)
`int __thiscall(cCombatant* this /*ufo+0x508*/, float dmg, uint32 attackerPol, int type,
const Vector3* dir, cCombatant* attacker)`, `ret 0x14`. **`dir` is a unit knock-back direction
(explosion → target), not a world position** (stored at combatant+0x74). Order:
1. `type==10` (heal) → base directly.
2. Return if invincible (combatant+0x80 = ufo+0x588, via 0xBFC5A0) or `0x1041D20()` (global flag
   0x23BA1FC, probably god-mode cheat - U); if dead (combatant+0x34 = ufo+0x53C == 2); if
   `ufo+0x76C==3 && type!=5`.
3. Player only (type 0): return if on a planet and `cSimulatorPlayerUFO::Get()+0x24 > 0`
   (invulnerability lock counter, incremented by 0xFFBF50).
4. Destroyed attacker → null. Attacker UFO of type 3 (posse/ally) → `attackerPol = player
   empire`. `attackerPol == own political id` → return (no friendly fire; turrets too).
5. `AddHostileUnit(attacker)` (vt+0x1C = 0xC37AE0, sets ufo+0x710, null-safe).
6. NPC-vs-NPC multiplier (target type ∉ {0,3} and attacker is a turret or a UFO of type ∉ {0,3}):
   `dmg *= 0x102A5F0(0x15B8510)` (tuning prop 0x679F157, default 1.0).
7. Knock-back on planets (not type 8): ufo+0x60C / +0x618, clears `mbAtDestination`.
8. Base **`cCombatant::TakeDamage` 0x00BFCEF0** (same args, `ret 0x14`): sets mpLastAttacker
   (+0x28), space damage-boost tool multiplier, stores mLastAttacker (+0x3C) and dir (+0x74);
   type 10 heals (clamped to vt+0x58), type 11 no-op, else `HP -= dmg`; if HP < 1.53e-5:
   HP = 0, state +0x34 = 2, posts **kMsgCombatantKilled 0x1622184** (combatant, attacker) via
   MessageManager 0x67DC80 vt+0x14, then `0xF249B0(gameData, type)`.
9. Target is the player: interrupts the active tool (+0x13C) and sets ufo+0x76C = 1;
   auto-retaliation through 0x102AF90 / 0xFFD5B0.
10. HP ≤ 0: player → death (§3); NPC → loot 0x102BA40, relationship hit 0x591F833 (both pols
    ≠ −1), event log, explosion effect, then **DestroyUFO 0x0102C350** (cdecl `(ufo, bool)`:
    removes from lists, stops its tool, `DestroyInstance`). Message 0x2A7C313D if the player
    was the killer.

### 2.2 Fire path (V unless noted)
* `cToolManager` player fire entry 0x01050BC0 (`thiscall(toolMgr, tool, ?, bool)`, `ret 0xC`,
  arg 2 U) → **FireTool 0x01050080**: `thiscall(cToolManager*, cSpaceToolData* tool,
  cSpatialObject* owner, const Vector3* aim, int targetDamagePointId, int arg5, Object* target,
  bool showErrors)`, `ret 0x1C`. Writes owner → tool+0x114, damage point → +0x11C, target →
  +0x118, calls strategy `WhileAiming` (vt+0x24) then `WhileFiring` (vt+0x34). Costs/UI only
  when owner is the player UFO (+0x34). Autofire variant 0x010504B0 (`ret 0x10`).
* `cDefaultProjectileWeapon` vtable 0x149C128: **WhileFiring 0x01056F10** (`thiscall(strategy,
  tool, const Vector3* aim, int)`, `ret 0xC`) creates noun 0x24270C5 (cDefaultToolProjectile) and
  calls `LaunchDefaultToolProjectile` 0x01054390 (cdecl `(tool, proj, &ownerPos, aim)`), which
  configures (vt+0x54 = 0xCB4EB0) min = `(int)(tool+0x1B4 * tool+0x144)`, max =
  `(int)(tool+0x1B8 * tool+0x144)`, radius tool+0x1AC → proj+0x52C/0x530/0x534/0x538.
* Projectile Update 0xCC2920 (cProjectile sub-object at +0x504), phase byte +0x544:
  phase 0 `0xCBB970`: on collision sets strike type/target (+0x5D0/+0x5D4) and calls strategy
  **OnHit** (vt+0x30; `cDefaultProjectileWeapon::OnHit` 0x0105B310 → `cToolStrategy::OnHit`
  0x010593B0, `ret 0x10`, only special tools/terraform/relationship effects, posts
  kMsgToolOnHit 0x56690BB - **no combatant damage here**); phase 1 **0x00CBBEF0** (`thiscall(proj)`,
  `ret`) = explosion: radius grows, damage tick every 250 ms, spatial query, each combatant hit
  once (+0x570); same political id skipped unless `kFlagDamagesFriendlies` (tool+0x174 bit 9);
  call `target->TakeDamage(min + rand(max-min), attackerPol, proj+0x538, &dir, attacker)` with
  attacker = owner (tool+0x114) cast to cCombatant, attackerPol = attacker vt+0x10 (or −1).
* Beams: AoE helper 0xCBA690 (usercall eax = centre) → 0xCB5B20 (usercall esi = target) →
  TakeDamage. Artillery-like 0xCB9940 calls TakeDamage with attacker = 0.
* Symbol fix: ported `cSpaceToolData::GetStrategy = 0x1050030` is wrong (it returns
  `strategy->ProcessCost(mUseCost)`); real GetStrategy = **0x0104F940** (`thiscall(tool)`,
  reads tool+0x178, default 0xB0DA49D9).

## 3. Enemy damage to the player, NPC fire, death/respawn

* NPC fire: **`cCombatSimulator::Update` 0x00AE7330** (vtable 0x145C838) iterates all
  cCombatants (GetData, cast 0x13F94D4); weapon = vt+0x14 (UFO: ufo+0x790), target =
  combatant+0x44 (pending +0x48); if `IsInWeaponRange` (vt+0x40) → FireTool 0x1050080
  `(weapon, self vt+8, &targetPos, aimIdx, delta, target vt+8, 1)` (autofire → 0x10504B0), then
  `target->AddHostileUnit(self)`. Hits reach the player through the same projectile →
  0xCBBEF0 → 0xC3CEA0 path with mUFOType 0.
* Player death (inside 0xC3CEA0, HP ≤ 0, type 0; P): `cSimulatorSpaceGame::Get()->0x1005020(10)`,
  sound, **0xC3C660(ufo)** (`thiscall`, `ret`): cinematic `SPG_PlayerDestroyed_PrePosse_Galaxy /
  _PrePosse_NotGalaxy / _PostPosse`, handle → ufo+0x7F0, hides ship (+0x77C=0, +0x77D=1),
  deactivates tool, event log 0x949ACE8, `(*0x16DD778)->0x100E580(attacker)`.
* Respawn (✔ runtime): UFO message handler 0xC3B6A0 (msg 0x44F1189 = a cinematic ended, or its own
  retry 0x67B2A95) with ufo+0x7F0 set → **0xC38420** (`thiscall(ufo)`, `ret`): travel to nearest owned
  star, clear +0x7F0, state +0x53C = 0, HP = max, energy = max (+0x7F4 = +0x7F8), message 0x6174B67.
  The death cinematic ends only when the player presses OK on its caption (§7.2.1).
* Sync state: `ufo+0x53C == 2` dead, `ufo+0x7F0 != 0` death explosion effect / caption running.

### Recipe for §2/§3 (hook 0xC3CEA0, thiscall 5 args, `ret 0x14`; flag `g_netApply` for replays)
Guest:
1. `this-0x508` is a mirror: if the shot is ours (`attacker == localUFO+0x508`, or
   `attackerPol == GetPlayerEmpireID()` and `type != 10`) send `HIT{npc_id, dmg, type, dir}`;
   in every case return without calling the original (host is authoritative).
2. `this` is the local UFO and the attacker is a mirror / NPC empire and `!g_netApply` → drop.
3. On `DAMAGE{dmg, type, dir, npc_id}`: `g_netApply=1; orig(localUFO+0x508, dmg, npcPol, type,
   &dir, mirror ? mirror+0x508 : nullptr); g_netApply=0` - local death/respawn then run natively.
4. On `NPC_DEATH`: clear mirror+0x588 and call orig with `(mirror+0x508, 1e6, 0xFFFFFFFF, 0,
   &dir, nullptr)` (explosion + 0x102C350; pol −1 skips relationship/event log) or call
   `0x102C350(mirror, 0)` directly.
5. Mirrors never fire: FireTool hook (§4).
Host:
1. `this-0x508` is a guest puppet (mod Defender UFO): send `DAMAGE` to that guest, then call the
   original (puppet stays invincible via +0x588; NPC aggression/AddHostileUnit keep working).
2. On `HIT` from a guest: if `npc+0x53C != 2`: `g_netApply=1; orig(npc+0x508, dmg,
   GetPlayerEmpireID(), type, &dir, puppet+0x508)`. With the puppet as attacker the NPC
   retaliates against the puppet, but the NPC-vs-NPC multiplier applies (default 1.0);
   `nullptr` avoids it but loses retaliation.
3. NPC deaths: kMsgCombatantKilled 0x1622184 or `+0x53C == 2` after the call → `NPC_DEATH`.
Open (U): whether host NPC AI targets Defender puppets at all (runtime check); meaning of
`0x1041D20`; arg 2 of 0x1050BC0.

## 4. NPC UFO per-frame update and direct pose control

Movement is done by a per-UFO *locomotion controller* object stored at `loco+0x4CC`
(= ufo+0x500), set by `cLocomotiveObject::SetController` **0x00C422F0** (`thiscall(loco, ctrl)`,
`ret 4`, AddRef new / Release old). Two UFO controllers exist:

| controller | vtable | ctor | Update (vtbl +0x0C) | installed by |
|---|---|---|---|---|
| default UFO controller | 0x0149CB20 | 0x105D1B0 | **0x01062CF0** `thiscall(ctrl, ctx*)`, `ret 4` | `cGameDataUFO` ctor **0x00C3C9B0** (every UFO) and Read 0xC37BD0 |
| "follow next pose" controller | 0x0149CB10 | 0x105D150 | 0x0105EBA0 `thiscall(ctrl, ctx*)`, `ret 4`: steers straight to mNextPosition/mNextOrientation | 0xC373B0 `thiscall(ufo)` (callers 0x1001807, 0x102C16B, 0x102C2D9, 0xDBEFE2) |

`ctx`: +0x00 Vector3 output velocity, +0x10 float dt (s; ×1000 → ms), +0x14 `cLocomotiveObject*`
(UFO = ptr − 0x34). 0x1062CF0 calls **0x1060E00** (`thiscall(ctrl, ctx, int dtMs)`, `ret 8`) when
`GetCurrentContext()==0` (planet) and **0x105F2E0** (same signature, `ret 8`) otherwise
(solar system), then integrates toward `mNextPosition + mOffsetFromPosition`.
0x1060E00 returns immediately if `byte [ufo+0x691] != 0` (flag set/cleared by AI behaviours,
meaning unknown - **U**, do not rely on it).

Decision AI ("attack", "patrol", "flee"…) is data-driven utility AI: a registry of 16-byte
entries `{hash, fnA, fnB, fnC}` at 0x0159E640… (e.g. hash 0x5872576 → 0xDC32C0/0xDC0AF0/0xDBFFD0;
functions get `cGameDataUFO*` and return float scores or fill a goal). They drive the UFO only
through `cGameDataUFO` commands: **MoveTo(dir)** 0x00C3BFB0 (`thiscall(ufo, const Vector3*)`,
`ret 4`: `mDestination = normalize(v)*mZoomAltitude`, `mbAtDestination = 0`, loco+0xDC request),
**SetZoomAltitude(f)** 0x00C3DBE0 (`ret 4`, then MoveTo(mDestination)), **MoveToPosition(pos)**
0x00C3DC20 (`ret 4`; planet → MoveTo + altitude = |pos|, system → 0xC3C120) and weapon use
(see §2). The dispatcher that iterates this registry was not found (**U**).

Direct pose control (V):
* `cGameDataUFO::SnapToDestination()` **0x00C37FA0** (`thiscall(ufo)`, plain `ret`):
  `mNextVelocity = 0; mNextPosition = mDestination; mZoomAltitude = |mNextPosition|;
  loco->SetPosition(mNextPosition + mOffsetFromPosition); loco->SetOrientation(mNextOrientation);
  mbAtDestination = 1`. So: write `mDestination` (+0x750) and `mNextOrientation` (+0x730), call
  0xC37FA0 - the controller then has nothing to do.
* Or the current puppet path: loco vtable SetPosition +0x38 (0xC37B70, also moves the abduct
  beam) / SetOrientation +0x3C / Teleport +0x44, and pin +0x718/+0x724/+0x730/+0x750/+0x74C.

Recipe for mirrors (guest):
1. Spawn with SpawnUFO (§1). Mark the pointer in a `mirrors` set.
2. Movement: hook **0x01062CF0** (controller Update; it also runs for the player UFO and for
   puppets, so filter strictly on the mirror set). If `ctx->loco − 0x34` is a mirror:
   write the received pose (`mDestination`, `mNextOrientation`, `mNextVelocity`) and call
   0xC37FA0, zero `ctx+0..8`, return without calling the original. Otherwise call original.
   (Cheaper alternative without a hook: keep doing what `space_drive` does for puppets.)
3. Firing / damage: mirrors must not shoot - hook FireTool **0x01050080** and return `al=0`
   when `owner == mirror+0x34` (NPC fire comes from `cCombatSimulator::Update` 0xAE7330, §3).
   Drop all local damage to mirrors in the TakeDamage hook (§2); real HP comes from the host
   and is written to +0x540.
4. Host side: nothing is suppressed; guest hits arrive as damage requests (§2).

## 5. Colonies

### 5.1 Placing a colony (V)
1. **`cPlaceColonyToolStrategy::OnHit` 0x0105B930** (`thiscall(strategy, tool, Vector3* pos,
   hitType, int)`, `ret 0x10`): calls `cDefaultProjectileWeapon::OnHit` 0x105B310, clears ground
   objects `0xFDC330(pos, radius)` (cdecl), then queues a delayed drop on a sequencer singleton
   (`*0x167B5EC`, lazy getter 0xB268A0 cdecl): `seq->0xAE4920(cb = 0x1058C60,
   GetPlayerEmpireID(), &pos, 0, 0xFD701F6F, 0, quat* or null, 0)` (`thiscall`, `ret 0x20`;
   null quat → `cPlanetModel::GetOrientation(pos)` 0xB7F320; node+0x04 pos, node+0x20 quat).
2. **Colony callback 0x01058C60** (cdecl `(node*)`): `activeStar->SetOwner(playerEmpire->mPoliticalID)`
   (`cStar` 0xC8B740, `ret 4` → starRec SetTechLevel(5) 0xBB9C10 + SetEmpireID 0xA16980 (+0x54));
   active planet's cGameData (planet+0xD4) vt+0x48 SetPoliticalID; then
   `cSimulatorSpaceGame::Get()+0x54` (mpHighLODPlanetSim) → **CreateColony**; city+0x2E8 =
   node+0x38 (U meaning); UI/badges.
3. **`cSimPlanetHighLOD::CreateColony` 0x00FF8FB0** (`thiscall(sim, Vector3* pos, Quaternion* rot)`
   → `cCity*`, `ret 8`, not in ModAPI): city via 0xBD9EA0(pos, 0); player cCivilization (0xB25F20,
   or new noun 0x18C816A); setup 0xBE87B0; city SetPoliticalID; star citizen species 0xBB9CD0
   (+0x74); `cPlanet::SetTechLevel(5)` 0xC70F60 → cdecl 0xC70850(record, level) (+0x194); finds
   the `cCivData` with `+0x14 == playerPol` → new cCityData (0xC4, ctor 0xFF2260) +
   `cCivData::AddCityData` 0xFF2B20, else new cCivData (0x50, ctor 0xFF3210) +
   `cPlanet::AddCivData` 0xC71230; `playerEmpire->AddPlanet(record)` 0xC34FB0; messages 0x4446533
   (first city) and 0x43F2583 (colony placed); 0xC70120(planet). Uses `GetActivePlanet()`
   internally → only for the planet the player is on.

### 5.2 Ownership / spice storage
There is no owner field in `cPlanetRecord`. Ownership = record tech level **+0x194 == 5**
(empire colony) + `mCivData` vector **+0x15C** of `cCivData` (`mPoliticalID` +0x14, `mCities`
+0x3C); star record `mEmpireID` **+0x54**, flags +0x5C (0x10 owned), tech level; `cPlanet`
cGameData base at +0xD4 (political id at planet+0x104), record ptr +0x13C; `cEmpire::mStars`
+0x88; player only: `SpacePlayerData` +0x20 `mPlayerColonies` (vector<cPlanet*>).

| function | address | conv | notes |
|---|---|---|---|
| `cEmpire::AddPlanet(cPlanetRecord*)` | 0xC34FB0 | thiscall `ret 4` | player → `SpacePlayerData::AddColony` 0x1022040 (thiscall on `*0x16DEA6C`, `ret 4`, via RecordToPlanet 0xBB5B20); then AddStarOwnership; ally → msg 0x43F2585 |
| `cEmpire::AddStarOwnership(cStarRecord*)` | 0xC342E0 | thiscall `ret 4` | mStars +0x88, mFlags +0x50 \|= 0x10, species key; each tech-5 planet → 0xC73920; msg 0x55BD8F7 |
| ConvertPlanetOwner(rec, pol) | 0xC73920 | cdecl | star SetEmpireID, rewrites every cCivData pol (0x97D0D0), recolour, live civ nouns if active |
| SetTechLevel(rec, level) | 0xC70850 | cdecl | +0x194 (getter 0xB8DB90), then star tech 0xC8B760(starRec) |
| FillPlanetDataForTechLevel(rec, level) | **0xB97040** | cdecl | (ported 0xB970A0 is wrong) level 5 → 0xB96E40(rec): cCivData with pol = star mEmpireID + a cCityData; then `rec->0xB8DA00(1)` (flag 0x40 in +0x2C) |
| cStarRecord SetEmpireID / SetTechLevel / SetFlag(mask,bool) | 0xA16980 / 0xBB9C10 / 0xBB9C40 | thiscall | +0x54 `ret 4`; tech level; +0x5C `ret 8` |
| `cPlanet::GetEmpire` | 0xC71FB0 | thiscall | empire only if record tech == 5; pol from planet cGameData |
| `cEmpire::IsAllyOf(pol)` | 0xC31D30 | thiscall `ret 4` | mAllies +0x70 vs ally +0x84 |

Spice: per city `cCityData` +0x1C `mSpiceProduction` (stored spice; Get 0xFD9420, Add (≥0)
0xFF0200, Set 0xFF0220, thiscall); `CalculateSpiceProduction(rec, remove)` 0xC70740 (cdecl) sums
cities and removes; spice type = record +0x198 `mSpiceGen` (getter 0xB8DBB0, setter 0xB8DBC0,
`cSpaceTrading::AssignPlanetSpice` 0x103CA50 `ret 8`).

Record-level colony sequence used by the game (0xFE9AF3–0xFE9B43 inside 0xFE9410, purpose U):
`empire->AddStarOwnership(star); star->SetEmpireID(id); star->SetTechLevel(5);
star->SetFlag(0x100,1); SetTechLevel(rec,5); FillPlanetDataForTechLevel(rec,5); rec->0xB8DA00(1)`.

### 5.3 Recipe: shared colonies
* Capture (any player): hook `CreateColony` 0xFF8FB0 (or callback 0x1058C60), send
  `{PlanetID (record+0x184), pos, quat}`; re-entrancy flag so replays are not re-sent.
* Apply, receiver on the same planet: `0xB268A0()->0xAE4920(0x1058C60, GetPlayerEmpireID(),
  &pos, 0, 0xFD701F6F, 0, &quat, 0)` - drop animation + full original path. Direct alternative:
  `cStar 0xC8B740(activeStar, pol)` then `GetPlanetHighLOD()->CreateColony(&pos, &quat)`.
* Apply, receiver elsewhere: `rec = cStarManager::GetPlanetRecord(planetID)` (0xBA6EF0), run the
  record-level sequence above, then `playerEmpire->AddPlanet(rec)` 0xC34FB0. Layout is then
  procedurally generated, not the host's. U: regeneration on later visit; idempotence of
  AddPlanet (it skips already-owned stars).
* Shared spice/money: one empire → treat host as authority for `cEmpire::mEmpireMoney` (+0xD0)
  and per-city `mSpiceProduction`, push periodic snapshots per PlanetID.

## 6. Raids

**ModAPI ids are swapped for this build**: `cRaidEvent` Cast compares **0x3960C0A**
(0xC5B340), GetNounID returns **0x3960C0E**. Plunder event: Cast 0x397BFF2, noun 0x397BFF3.

`cRaidEvent` (V): main vtable 0x1470350 (+4: 0x1470340, +0x34: 0x1470330), ctor 0xC5BEB0
(fields 0x1F0–0x238 match ModAPI), Cast 0xC5B340; vt +0x78 Initialize 0xC5B7B0, **+0x7C Update
0xC5E3E0** (`thiscall(raid, int dtMs)` → new state, `ret 4`), +0x80 Load 0xC5B430, +0x88
OnMissionAccept 0xC5C5E0, +0x94 OnMissionCompleted 0xC5BB70, +0x98 OnMissionFailed 0xC5BC60.
cMission fields confirmed: mMissionID +0x78, mElapsedTimeMS +0x7C, mState +0x84, owner empire
id/ptr +0x8C/+0x90, target empire id +0x94, source planet +0x9C, prop list +0x180,
mpTargetPlanet +0x1E8 (getter 0x970A90); base Update 0xC479F0.
`cMission::SetState(int)` 0xC47E00 (`ret 4`, writes +0x84, posts message); wrappers Accept(2)
0xC486F0, Complete(5) 0xC48720, Fail(6) 0xC48730, Abort(7) 0xC48710, Reject(8) 0xC48700.

Start: `cSimulatorUniverse` (singleton `*0x16DD778`, ctor 0x1015390) has an event-routine table
(0x14961A8; raid descriptor at +0x50). **Raid start 0x010125D0** (`ret 8`, `(cPlanetRecord*
colony, vector<cMission*>* out)`): `cMissionManager::Get()` 0xFEB880 →
**`CreateMission` 0xFEC420** (`thiscall(mgr, missionID, cPlanetRecord* src, cEmpire* owner,
cMission* parent)`, `ret 0x10`; class from prop 0x874B25B6, 0xA4B0A2DF → raid factory 0xFEBF70)
`(0xA4B0A2DF, colonyRec, empireOwningStar, 0)` → `SetAttackerEmpire(0)` 0xC5B520 (+0x230; 0
keeps −1 = pirates? U) → `SetTargetPlanet(rec)` 0xC472C0 → `SetNumBombers(rand)` 0xC5B540
(+0x1F8) → Accept. Variants: 0x100E620 (`ret 0xC`, `(0, rec, numBombers)`, used by the `raid`
cheat parser 0x1025200: `raid -start N | -stop | -plunder | -repair`: handy for tests);
plunder starter 0x10143E0 (class 0xC4956AA7, factory 0xFEBF90).
* CONFLICT (2026-11-19, docs/lineages-re): ours above: `SetNumBombers` 0xC5B540 writes +0x1F8 vs the Lineages fork:
  the bomber count +0x1F8 is set by 0xC5B530 on this build (+0x1FC the raider count). objdump of the GOG 2024 exe
  (2026-11-19) agrees with the fork: 0xC5B530 `mov eax,[esp+4]; mov [ecx+0x1F8],eax; ret 4`, while 0xC5B540 writes
  +0x224 / +0x228 / +0x22C (the spawn location, `ret 0xC`); not settled at runtime. See #space-lineages-raids.

Update 0xC5E3E0 ("player present" = target planet is active and context 0):
* while `mWaitingForRaid` (+0x215): when arrival time passed or player present, ship list via
  0xC5C480; if present → **spawn 0xC5D2C0** (cdecl, 9 dwords: `(raid, &bgList +0x238,
  attackerPol, &pendingUFOKey +0x200, Vector3 spawnLoc +0x224 by value, bool summoned +0x234,
  bool leaveOnArrival +0x21C)`; per 0x20-byte entry (UFO type at +4) `SpawnUFO(type, &pol,
  &key)` + `ufo->SetOwnerMission(raid)` 0xC37810 (`ret 4`, ufo+0x800; getter 0xC37850)), clear +0x215.
* "still active" 0xC5DB90 (cdecl `(raid, &list)`): present → any UFO with +0x800 == raid, not
  dying (0xC373F0)/destroyed, HP +0x540 above threshold; else bgList non-empty.
* active: colony still tech 5, not owned by attacker (0xC8BAA0), owned by +0x94 → before timeout
  (prop 0x2B9E524) off-screen sim **0xC5C9E0** (cdecl 10 args `(list, planet, attackerID,
  &numBombers, &numFighters, propList, &dmgRem +0x20C, &dmgRemUFO +0x210, &destroy +0x214, dt)`)
  → return 3; else `0x102C0D0(planet)` → 6 (Failed).
* no ships left → 5 (Completed); event log 0x25594EA8.
* Completed/Failed handlers both call `0x102C0D0(planet)` (cdecl: raid UFOs leave) and
  `ApplyRelationship` 0xD06280.

### Recipe: shared raid defence
* Guests: no own universe events - hook 0x10125D0, 0x10143E0, 0x100E620 → return 0
  (alternative: the cSimulatorUniverse update, slot U: vtable 0x1496280 [4] = 0x1014CD0?).
* Host start: hook CreateMission (or end of 0x10125D0); if `Cast(0x3960C0A)` succeeds send
  `{missionID, PlanetID, attacker +0x230, bombers +0x1F8, fighters +0x1FC}`.
* Raid ships: UFOs with `+0x800 == raid` (or hook 0xC5D2C0) are ordinary hostile NPC UFOs →
  mirrored by §1/§4, guest hits go to the host by §2.
* Host end: hook Update 0xC5E3E0 post-call; return 5/6 → send result (+ city destruction /
  capture; `cSimPlanetHighLOD::DestroyCity` 0xFFA7B0 is ported, not checked).
* Optional guest UI: create a mirror raid with the 0x10125D0 steps, hook 0xC5D2C0 and 0xC5C9E0 to
  no-op, make Update return 3 until the host result, then 5/6 so the native handlers run.
* U: whether the manager applies Update's return through SetState; meaning of node+0x38.

## Open questions (all items)
* Dispatcher of the UFO utility-AI registry (0x159E640) - not needed if mirrors are pinned and
  FireTool is blocked.
* Runtime checks needed: SpawnUFO/CreateUFO null-tolerance of callers on guests; host NPC AI
  targeting Defender puppets; `+0x691` semantics; record-level colony replay on later visits.

## Co-op features (rescue, jump, raids, missions, terraform, cargo)

Static analysis only (llvm-objdump + Ghidra headless decompile, no runtime). Marks: ✔ verified in
this build's code (prologue / `ret N` / call sites / field use), ~ likely (behaviour inferred from
code, names are ours), ? unknown. [ModAPI] = name/meaning recalled from ModAPI, addresses differ.

### 7.1 Globals and getters used below (✔)

| what | address | notes |
|---|---|---|
| `SpacePlayerData*` | `[0x16DEA6C]` | +0x04 active `cPlanet*`, +0x08 active `cStar*`, +0x0C ?, +0x10 context (0 planet, 1 system, 2 galaxy, −1 transition), +0x18 player pol, +0x1C cached player `cEmpire*`, +0x20 colonies |
| GetCurrentContext | 0x01020F30 | cdecl () → int |
| GetActiveStar / GetActiveStarRecord | 0x010210E0 / 0x010210F0 | cdecl; record = `star+0x48` (null-safe) |
| GetActivePlanet / GetActivePlanetRecord | 0x01021110 / 0x01021150 | cdecl; record = `planet+0x13C` |
| GetPlayerEmpire | 0x010211B0 | cdecl → `cEmpire*` (re-cached from pol) |
| GetPlayerHomePlanetRecord | 0x01021220 | cdecl; `cEmpire::RequireHomePlanet` 0xC31870 or active planet |
| SetCurrentContext(int) | 0x01021850 | cdecl; only writer of +0x10 (called by the transitions below) |
| SetActiveStarAndPlanet(cStarRecord*, cPlanetRecord*) | 0x010218A0 | cdecl; RecordToStar 0xBB38C0 → +0x08, RecordToPlanet 0xBB5B20 → +0x04 (planet null if not in star). Low-level setter, no loading |
| `cAppModeSpace*` (space game mode, vtable 0x1494AF8, name u"cAppModeSpace") | `[0x16DA918]`, getter 0x00FD9C50 | set by ctor 0xFDC9F0; `+0x15C` = `cSimulatorSpaceGame*` |
| `cSimulatorSpaceGame*` | `[0x16DD0DC]`, getter 0x01002A70 | +0x40 = **`cPlayerInventory*`** (generic getter 0xA1AC50 = `mov eax,[ecx+0x40]`), +0x78 NPC UFO vector |
| `cSimulatorPlayerUFO*` | `[0x16DC9F4]`, getter 0x00FFBD00 | +0x24 planet-invulnerability counter (inc 0xFFBF50 / dec 0xFFBF60 / >0 test 0xFFBF40), +0x40 player `cGameDataUFO*` |
| `cStarManager::GetStarRecord(StarID)` | 0x00BA6EB0 | thiscall(starMgr 0xB3D370(), id) `ret 4`; 0 → `[+0x14C]`, −1 → null, else table `+0xC8`[(id>>12)*5][id&0xFFF] |
| `cStarManager::GetPlanetRecord(PlanetID)` | 0x00BA6EF0 | thiscall `ret 4`; star = id&0xFFFFFF, planet index = id>>24 |
| star id / planet id | starRecord+0x70 / planetRecord+0x184 | as used by `modes.cpp` (`space_place`) |
| `cEmpire::GetStars` / `GetHomeStarRecord` | 0x00C30A10 / 0x00C30DA0 | thiscall; `lea eax,[ecx+0x88]` (vector<cStarRecord*>) / home star id +0xB0 → GetStarRecord |

### 7.2 Player ship destruction → "disabled 20 s" (rescue)

Death path (✔, all inside `cGameDataUFO::TakeDamage` 0xC3CEA0, `ebp` = combatant = ufo+0x508):
1. base `cCombatant::TakeDamage` 0xBFCEF0: `HP(+0x540) -= dmg`; if `HP < 1.5259e-5` (const
   0x146A3B8): HP = 0, state +0x53C = 2, message 0x1622184. Damage boost multiplier only for the
   *attacker* side (player damage-boost tool 0x168E044), so a hit on the player loses exactly `dmg`.
   Early returns: `ufo+0x588` invincible, state already 2, planet + `cSimulatorPlayerUFO+0x24 > 0`.
2. back in 0xC3CEA0 at 0xC3D545: `if (HP <= 0 && mUFOType == 0)` → `cSimulatorSpaceGame->0x1005020(10)`,
   sound 0xD456D958, unless adventure/scenario checks (0x1015C90 → 0xA97F80 / 0xFF02D0) call
   **`cGameDataUFO::PlayerDestroyed` 0x00C3C660** (thiscall(ufo) plain `ret`: cinematic
   `SPG_PlayerDestroyed_*`, handle → +0x7F0, hides ship +0x77C=0/+0x77D=1), then event log
   0x949ACE8 and `cSimulatorUniverse(*0x16DD778)->0x100E580(attacker)`.
   Second caller of 0xC3C660: 0x1016948 (inside 0x10167F0, when the player UFO has HP ≤ 0 after an
   adventure/sequence ends) ~.
3. Cinematic end (✔ runtime: the player's OK on the death caption, §7.2.1) → UFO message handler
   0xC3B6A0 (msg 0x44F1189 / 0x67B2A95, `ufo+0x7F0` set) → **Respawn 0x00C38420** (thiscall(ufo), `ret`): picks the owned star (cEmpire::GetStars) nearest to
   the active star (fallback home star), travels there with the §7.3 sequence (+ landing 0xFE0E00),
   message 0x6174B67, clears +0x7F0, `state = 0`, **`cCombatant::SetHealth` 0x00F92480**
   (`thiscall(combatant, float)`, `ret 4`, writes combatant+0x38 = ufo+0x540) with
   GetMaxHitPoints (combatant vt+0x58, ST0), energy +0x7F4 = max +0x7F8.

Healing (✔):
* **`cCombatant::AddHealth(float)` 0x00BFD2C0** (thiscall(combatant), `ret 4`): if amount > 0:
  HP += amount clamped to max, **state +0x34 (ufo+0x53C) := 0** (posts 0x1622184 if it changed).
  Not blocked by the invincible flag → the right call to revive a disabled ship.
* `TakeDamage(..., type 10)` heals too but is blocked by invincible +0x588 (checked in the base).
* Repair tools: `cRepairToolStrategy::OnHit` 0x0105B140 (thiscall(strategy, tool, pos, hitType, int),
  `ret 0x10`) heals the **owner** (tool+0x114) by `maxHP * tool->0xCE6AB0() * [0x13EB950]` through
  AddHealth; `cEnergyRepairToolStrategy::OnHit` 0x0105B0B0 refills energy via 0xC38B30;
  **`cRepairAOEToolStrategy::WhileFiring` 0x01057FF0** heals the owner and every UFO in range that
  belongs to the player empire or an ally (0xD01FE0) with `combatant->TakeDamage(amount, playerPol, 10,
  &zero 0x16E2AF4, nullptr)` (vt+0x18) + effect 0xC38B00(2,1). So a partner's Repair-AoE already
  "hits" our puppet on the host with type 10 → a natural rescue trigger.

Recommended hook (extend the existing TakeDamage hook in `squadron.cpp`):
* `this == localUFO+0x508`, `type != 10`, partner in the same system, not disabled:
  if `HP - dmg < 1.5259e-5` → call the original with `dmg = HP - 1` (or skip it) so HP stays ≥ 1;
  set disabled (20 s timer), `ufo+0x588 = 1` (no further damage), block FireTool (owner = local)
  and the controller Update 0x01062CF0 for the local UFO (zero `ctx+0..8`, return) so it drifts dead.
* Rescue: on partner Repair-AoE (puppet hit with type 10 on the host → message to the owner) or
  proximity: `ufo+0x588 = 0; AddHealth(ufo+0x508, max*0.5)`.
* Timeout: `ufo+0x588 = 0`, `SetHealth(ufo+0x508, 0)`, `ufo+0x53C = 2`, then call
  `0xC3C660(ufo)` → native cinematic and respawn at the nearest colony (also call
  `cSimulatorSpaceGame->0x1005020(10)` / event log only if you want the full native side effects ~).
* Alternative single hook: `0xC3C660` itself (skip while rescue is possible). Simpler, but by then
  state = 2, the death sound/event log already ran ~.

### 7.2.1 Death and respawn captions (✔ runtime, lane 4, 2026-10-22; test `coop_space_death.py`)

Found while fixing "after a lone death the respawn did not come within 60 s" (branch
fix/space-lone-death). Not a hook problem: the debug hit (attacker null) and the rescue timeout
(`end_down(false)` → PlayerDestroyed) behave exactly like a native death.
* `PlayerDestroyed` 0xC3C660 starts the cinematic `SPG_PlayerDestroyed_PrePosse_NotGalaxy` (in a
  system; `_Galaxy` in the galaxy view, `_PostPosse` with a posse) through
  `cCinematicManager::PlayCinematic` 0xAE0880 (manager `[0x167FB30]`, getter 0xB3D5A0), after
  `0xAE0900(mgr, 0x14A4C5F5, &params, 0)`. ufo+0x7F0 is the handle of the explosion effect
  (`0x67DD90()` vt+0x2C, effect 0x4D42643), not the cinematic itself.
* The cinematic shows the caption "Your <ship> has taken so much damage that it has been destroyed.
  Thanks to advances in cloning technology you have not died. Instead, you return to your
  homeworld, a new spaceship at the ready." with a green check button and **waits for the player**:
  nothing ends it on its own (60 s+ in tests). The check button or Enter posts 0x44EE075 to the
  cinematic manager → EndCinematic 0xADFF20 → message 0x44F1189 (data+8 = the ended cinematic id)
  → 0xC3B6A0 → Respawn. The old test that never pressed OK waited forever (test artefact); a player
  presses OK. Tests press it with `key enter` (works in background mode).
* 0xC3B6A0 re-posts 0x67B2A95 to itself instead of respawning while `cSimulatorSpaceGame+0x50`
  has any bit set (0xB18D50). Posting 0x67B2A95 (MessagePost, IMessageManager vt 0x18, 4 args) is
  the native way to ask for the respawn again.
* Respawn lands on the colony planet (0xFE0E00) and at once plays the respawn caption
  **CVG2SPG_short** ("We've built you a new ship, try not to break it this time!", from 0xFF5F66;
  `CVG2SPG` in the other branch). Its text appears after ~15-30 s and waits for OK too. Cinematic
  manager +0x2C = 2 while any cinematic plays, 0 otherwise.
* **The game fault behind a ship stuck dead:** the end of CVG2SPG(_short) is also handled by
  `cSimulatorSpaceGame` 0x100B730 (at 0x100C513): it sets player UFO +0x6B4/+0x6B8 = 1.0 and calls
  `[cSimulatorSpaceGame+0x54]->0xFF59D0` (`+0x1E4` → 0x7CFCC0). +0x54 is set on a planet and null in
  a system (~, runtime reads). If the ship leaves the planet while the respawn caption still plays,
  the end of that caption faults there (AV at 0x7CFCC0, data 0x1E4, stack holds 0x100C57F and
  044F1189), the dispatch of 0x44F1189 stops, and a ship that died in the meantime never gets its end
  message: dead (state 2, +0x7F0 set), no cinematic running, stuck forever. A death started while
  another cinematic plays does not replace the running id (+0x148), so the OK on the death caption
  ends the respawn caption. The mod's jump (`travel_to`) did exactly that: it only checked +0x7F0.
* Fix in `spacecoop.cpp`: no jump while `cCinematicManager+0x2C != 0`, and a watchdog: own ship in
  state 2 with +0x7F0 set but no cinematic running for 5 s → MessagePost 0x67B2A95 → native
  Respawn (`respawns_forced` in `coop.status`; the old path is reproduced by
  `coop.space jumpto <star> force`).
* **The fault itself, fixed natively (✔ runtime, lane 7, 2026-10-23, branch fix/space-death-fault):**
  0x7CFCC0 is a generic `thiscall(holder)` "clear a set" (`mov ecx,[ecx]; jmp 0x7CFC10`, the impl
  has vectors at +4/+8, +0x1C, +0x34, +0x4C, +0x64). The caller is
  `cSimPlanetHighLOD_EndRespawnCaption` **0xFF59D0** (`add ecx,0x1E4; jmp 0x7CFCC0`), the only two
  callers of which are 0x100C57A (end of CVG2SPG_short) and 0x100C5E7 (end of CVG2SPG), both with
  `ecx = [cSimulatorSpaceGame+0x54]` (mpHighLODPlanetSim) and no check. The set at sim+0x1E4 is filled
  by 0xFF5D90 (only caller 0xFDBBF8, after the respawn landing): it adds 0x9C377C26 there (0xFF5EE2)
  and plays the caption. Off the planet the sim (and the set) is gone: nothing to clear.
  `gamefixes.cpp` hooks 0xFF59D0 and skips it when `this` is null ("respawn caption without a planet
  N" in `coop.status`). The handler then returns normally, the dispatch of 0x44F1189 goes on, and the
  UFO handler 0xC3B6A0 respawns the dead ship natively 2 s after the OK (the watchdog does not fire:
  `respawns_forced=0`). Crash stack of the old fault: `0100C57F 007E30B6 00C60660 00922514 0088564C
  ...` (message dispatch). Before the fix the forced-jump step of `coop_space_death.py` faulted in 4
  of 4 runs (it cleared the fault and passed); now the test fails on any fault of either game.
* Calling Respawn 0xC38420 directly on a stuck ship also works (console `call`), but the message
  keeps the game's own "busy" check.
* Not tested: a lethal hit by a real NPC while alone (the debug hit has no attacker; the attacker
  only reaches the event log and 0x100E580).

### 7.3 Travel / "jump to partner"

Rewritten 2026-10-23 (branch fix/space-jump, ✔ runtime on lane 7, GOG 2016, test
`coop_space_jump.py`). The 0.6 jump (respawn's sequence below) was wrong for any star whose planets
were never generated: see "Why TravelToStarSystem is not enough".

| function | address (both builds) | signature | notes |
|---|---|---|---|
| **`SpaceTeleportTo(cStarRecord*)`** | 0x010228C0 | cdecl, `ret` ✔ | the `space -flyto …` debug cheat target. **No-op unless context == 2 (galaxy)**. Adds the flight cost to the money first (`cEmpire::SetMoney(GetMoney() + cost)`, cost 0xFFC390), then `cSimulatorPlayerUFO::TravelToStar` and `SnapToDestination` 0xC37FA0: a free, instant galaxy flight |
| `cSimulatorPlayerUFO::TravelToStar(cStarRecord*)` | 0x01002040 | thiscall(playerUFOsingleton) ✔ | the player's galaxy flight. No-op when the game time is paused (`cGameTimeManager+0x48 & 1`) or dst is the active star. Cost 0xFFC390(cur, dst), "not enough money" 0x3E7E341, `AddMoney(-cost)`; relationship event 0x5B942D0 for an uncontacted empire star; old star +0x44 = 1 (visited); `SetActiveStarAndPlanet(dst, 0)`; energy: `ChangeEnergy(-x)`, **with no energy left it damages the ship** (combatant vt+0x18); **0xBB5920(starMgr, dst, 0) = RequirePlanetsForStar + per-planet setup**; relationship events 0x1014920(pol, 4/2) for empires nearby; posts 0x55BD8F7, 0x6174B67 |
| `cAppModeSpace::SystemToGalaxy()` (`SporeCoop::cAppModeSpace_SystemToGalaxy`) | 0x00FDA5D0 | thiscall(mode), `ret` ✔ | system → galaxy view: sim+0x50 \|= 4, DestroyNPCUFOs(1,1,0), Space_LeaveSolarSystem(active star), context 2 (0x1003330), 0x1007FA0, places the galaxy UFO, posts **0x5E37A3B** (handler 0xFDABE0: the tutorial's "entered the galaxy" caption SPG_EnteredGalaxy_201 once, hints). Callers: the zoom-out in the per-frame camera handler 0x1009C90 (0x1009EBC), message 0x6527EAF (0xC77EB0) |
| `cAppModeSpace::EnterSolarSystem()` | 0x00FDD590 | thiscall(mode), `ret` ✔ | galaxy → system of the active star: 0x10034C0 (leave the galaxy gfx), context 1 (0x10038F0), DestroyNPCUFOs(1,1,0), 0x1007680; for a star of tech level 5: `GetEmpireForStar`, empire+0x50 \|= 0x10 (0xC31D70), relationship event 0x1014920(pol, 3), preloads the empire's creations; **0xBB5CE0(starMgr, star, &vec): creates the `cPlanet` objects** (0xBAF2A0, into cStarManager +0x50) after 0xBB5920; picks the active planet (0xFDD1F0) when none; places the UFO at the system entry point; rare-star badge; posts **0x5E37A44** (cAppModeSpace handler 0xFE2EB0: no active planet → 0xFDADD0, else +0x188 = 1). Callers: Respawn (galaxy case), zoom-in handler 0x100CF70 |
| 0x00FDADD0 | | thiscall(mode) | after 0x5E37A44: for an NPC empire's star, once per game (flag 0xDAB99813): creates the empire's envoy UFO (type 8) next to the player and plays **SPG_FirstContact_Intercept** ("Drake's equation was right..."); SETI ambush; "first alliance possible" hint |
| **`cAppModeSpace::TravelToStarSystem(cStarRecord*, bool keepPosse)`** | 0x00FDD380 | thiscall(mode), `ret 8` ✔ | system → other system without the galaxy view: DestroyNPCUFOs(0, keepPosse, 0), Space_LeaveSolarSystem, `SetActiveStarAndPlanet(star, 0)`, picks a planet (0xFDD1F0 over the star's cSolarSystem +0x10..+0x14) and places the UFO there (0xC3C2D0 + 0xC38320), context 1. **No planet generation, no cPlanet creation, no 0x5E37A44.** Callers: Respawn (keepPosse 0, to an own star), Return-home tool 0x1051D98 (1), wormhole 0xFDD4E0 (1) |
| `cAppModeSpace::LeavePlanet(bool)` | 0x00FDE3D0 | thiscall, `ret 4` ✔ | planet → system (context 1 via 0x10038F0); respawn and Return-home pass 0 |
| `cStarManager::RequirePlanetsForStar(cStarRecord*, ?)` | 0x00BB4C60 / 2024 0x00BB4C90 | thiscall `ret 8` ✔ | generates the planet records when star+0xAC (count) is 0: the only caller of `GeneratePlanetsForStar` 0xBB4270, which draws from the global RNG **0x1602760** (2024 0x1601760; one dword LCG, `Math::RandomNumberGenerator::global_ptr`) |
| respawn landing | 0x00FE0E00 | thiscall, `ret` ~ | only caller is respawn: lands on the active planet |
| cSimulatorSpaceGame context switches | 0x01003330 → 2, 0x01003530 → 0, 0x010038F0 → 1 | thiscall ✔ | low level, called by the mode functions above |
| `cSimulatorSpaceGame::DestroyNPCUFOs(keepAmbush, keepPosse, bool)` | 0x01009310 | thiscall `ret 0xC` ✔ | iterates +0x78, DestroyUFO 0x102C350 |

**Why TravelToStarSystem is not enough (the root cause of the 0.6 bug, ✔ runtime).** A player's flight
is galaxy view → `TravelToStar` (generates the planet records of the target, 0xBB5920) → zoom in →
`EnterSolarSystem` (creates the cPlanet objects, 0xBB5CE0, and posts 0x5E37A44 for first contact).
`TravelToStarSystem` does neither: it only works for stars that are already prepared, which is all its
native callers need (respawn and Return-home go to own stars, whose planets are loaded with the save;
wormhole targets are prepared at load by 0xBB7770, which runs 0xBB5CE0 for the stars in cStarManager
+0xDC and +0xF0). The 0.6 jump into a star nobody visited arrived with star+0xAC = 0 (no records), active
planet 0, only the sun drawn and the old cPlanets in +0x50; the empire never saw the player. Zooming out
and back in afterwards generated the records (3) but the system stayed empty (active planet 0, no
targets) for the rest of the session ? (likely the cStar's cSolarSystem, created empty by 0x10038F0's
`cStar::GetSolarSystem` 0xC8B8F0, is never rebuilt). Reproduce with `coop.space jumpto <StarID> force old`.

**The co-op jump (`spacecoop.cpp travel_to`, ✔ runtime both from a system, a planet and the galaxy view,
into unvisited NPC and empty systems):**
```
guard: no cinematic (ufo+0x7F0 == 0 and cCinematicManager+0x2C == 0) unless "force"; context >= 0
mode = *(void**)0x16DA918;  dst = cStarManager::GetStarRecord(StarID) (checked against the table)
if dst == GetActiveStarRecord(): context 2 -> EnterSolarSystem(mode); else "already there"
case 0: PlanetModelCleanup(*0x167FADC, GetActivePlanet()); LeavePlanet(mode, 0)     // planet -> system
case 1: skip the next 0xFDABE0 (5 s); SystemToGalaxy(mode) 0xFDA5D0                // system -> galaxy
case 2: e = ufo+0x7F4; ufo+0x7F4 = max(e, ufo+0x7F8)   // TravelToStar spends energy / damages at 0
        SpaceTeleportTo(dst)                     0x10228C0  // free (cost refunded), instant, generates
        ufo+0x7F4 = e
        ok = GetActiveStarRecord() == dst       // TravelToStar refuses while the game time is paused
        EnterSolarSystem(mode)                   0xFDD590   // into dst (or back into the old star)
```
All of it runs in one call outside the frame (`coop.space` is SK_CMD_OUTSIDE_FRAME, the Space page
buttons use run_outside_frame); the posted messages are handled in the next frames, in the target system.
Effects seen: the target's planets in cStarManager +0x50 and drawn, an active planet of that star, the
empire's ships (envoy type 8, defenders type 6), the empire's contact entry gets flag 0x20 at once and
the comm card shows at the bottom left; the first NPC system of a game plays SPG_FirstContact_Intercept
(caption, OK). **The galaxy pass is hidden:** the 0x5E37A3B posted by SystemToGalaxy is handled one frame
later by 0xFDABE0 (`SporeCoop::cAppModeSpace_OnGalaxyEntered`, the player's first look at the galaxy): in
a tutorial save it played SPG_EnteredGalaxy_201 ("The interstellar drive from the wreck is responding to
a beacon...", waits for OK), also in the `space` fixture without the drive, and that caption then
blocked the next jump (coop_space_play.py and coop_space_page.py failed). `spacecoop.cpp` skips that
handler once within 5 s after its own SystemToGalaxy (`galaxy_msgs_skipped` in `coop.space`); a real
zoom-out later shows it as usual. The contact itself (cPlayer +0x11D8 flags 0x26, bit 1) comes when the player talks to the empire:
the comm tab above the empire's card (288, 914 in a 1440x1080 window), an answer, Goodbye. Money and
energy are unchanged. The planets of the player's colonies in other systems stay in +0x50 (the game keeps
them); `coop.targets all` lists only the active star's planets.

**Same planets in both games (✔ runtime):** `GeneratePlanetsForStar` 0xBB4270 (only caller
`RequirePlanetsForStar`) and its callees (planet kinds, orbits, scores, names) draw from the global RNG
`0x1602760` (2024 `0x1601760`), so the host and the guest generated different planets for the same
unvisited star (0046101B: 4 and 6, then 1 and 8 planets in two sessions). What did not work: seeding the
global RNG for the generation (mostly the same, once 6 and 10: other threads draw from the same object,
and the planet names `cSpaceNames::GenerateRandomName` 0x5ED000 draw a number of times that depends on
the names the game made before); only the generator's own five draws on a private generator (5, 6, 8,
10 planets: the callees decide the structure too). What mostly works (8 of 8 probe sessions the same 6 planets, both
games): `spacecoop.cpp` hooks `RequirePlanetsForStar` (generation when star+0xAC == 0), `RandomInt`
0xA68F30 / `RandomFloat` 0x936040 and `GenerateRandomName`: while the generation runs, every draw on the
global RNG **from the generating thread and outside the names** goes to a private generator seeded with
`StarID * 0x9E3779B1 ^ bits(x) ^ rot16(bits(z)) | 1` (star+0x3C/+0x44, the same in both games); the
global generator is untouched (`planets_seeded` in `coop.space`). Not complete: in one
`coop_space_jump.py` run the host still made 10 planets of 0046101B and the guest 6 (docs/known-issues.md).
The names and spice kinds used to differ (GitHub #224, `BUG-1615`): `h_RandomName` routed name draws to the unseeded global RNG, and `cSpaceTrading::AssignPlanetSpice` (`0x103CA50`) runs lazily on system entry (`cPlanet::SetRecord` `0xC718F0 -> 0xC719A2`), outside `RequirePlanetsForStar`, drawing `RandomFloat` from the global RNG over `trading->mSpices` (`+0x20`, which `FillNPCStore` shuffles in place). Both are now deterministically seeded: `space.name_seed` routes `GenerateRandomName` inside `RequirePlanetsForStar` to an isolated `name_rng` seeded from `(star_seed, ++name_seq, kind)`, and `space.spice_seed` hooks `AssignPlanetSpice` to populate/sort `trading->mSpices` and seed `RandomFloat` from `PlanetID` (`+0x184`). Stars near home already have their planets in the save.
? NPC colonies' data (`FillPlanetDataForTechLevel` 0xB97040) were not compared.
* `coop.targets all` only prints objects on the screen; `coop.space planets` prints every loaded planet
  of the active star (PlanetIDs, cStarManager +0x50).

Partner's star: send `starRecord+0x70` (StarID), resolve with `cStarManager::GetStarRecord` 0xBA6EB0
(same galaxy layout → same ids).

### 7.4 Raids and plunder (builds on §6)

* All missions/events are nouns 0x2AA5ADA. Enumerate (✔): `vec = thiscall(0xB21260, nounMgr,
  0xCD7E80, 0xD3D3D0, 0xFECEA0, 0xB1E430, 0x2AA5ADA)`, iterate `[ret+4]..[ret+8]`.
* Mission ids (+0x78) handled by cRaidEvent::Update 0xC5E3E0: 0xA4B0A2DF (pirate raid),
  0xC4956AA7 (raid plunder), 0xD646C543, 0x77184BAE (? other raid-type events).
* **Raid plunder** = separate class `cRaidPlunderEvent` (✔): noun 0x397BFF3, Cast 0x397BFF2
  (0xC5B0C0, chains to cMission Cast, *not* to cRaidEvent), vtable 0x1470168: Update **0xC5DC60**,
  Accept 0xC5B260, Completed 0xC5B2E0, Failed 0xC5B300. Starter 0x010143E0 (`ret 8`,
  `(cPlanetRecord* colony, vector<cMission*>* out)`, event-table routine, no direct callers):
  CreateMission(0xC4956AA7, colony, owner of star, 0), Cast, fills +0x200/+0x204, **event log
  0x31DF9AC0 (table 0x131A9F54) = "Raid Plundering occurred"** via ShowEvent 0xDD8640,
  SetTargetPlanet 0xC472C0, Accept. Cheat variant 0x01012940 (`ret 8`, `raid -plunder`).
  Update: waits for the player (spawns ships via 0xC5D2C0 like the raid), while ships alive and
  before timeout (prop 0x2B9E524) steals spice from the target planet (0xC71150 with a negative
  amount ~) → 3; no ships left → event 0x25594EA8 + 5 (Completed = defended); timeout →
  0x102C0D0 (ships leave), event 0xB681FBA2, → 6 (Failed = plundered).
* State machine `cMissionManager::Update` 0x00FEF240 (thiscall, `ret 8`, ✔): per mission by
  `GetState` (vt+0x60 = `[+0x84]`): 2 → OnAccept (vt+0x88), SetState(3); **3 → `r = Update(dt)`
  (vt+0x7C); if r ≠ 3 → SetState(r)**; 5 → OnCompleted (vt+0x94) → SetState(9 if +0x17C else 1);
  6 → OnFailed (vt+0x98) → 1; 7 → Abort (vt+0x90) → 1; 8 → Reject (vt+0x8C) → 1; 1 → removed (0xFEDB30).
* Detect a raid on planet P (✔): mission with Cast(0x3960C0A) (raid) or Cast(0x397BFF2) (plunder),
  `[+0x84] == 3`, target `cPlanet*` `[+0x1E8]` (getter 0x970A90; record = `planet+0x13C`,
  PlanetID = `record+0x184`). Generic: `cMissionManager::ThereIsEventInPlanet` 0x00FEE020
  (thiscall(mgr 0xFEB880()), `cPlanetRecord*`) `ret 4` → any active mission with flag `+0x130 & 1`
  (event) whose vt+0xF4 (0xC45EC0: `target->+0x13C == rec`) matches.
* Start/end hooks: start = `cMissionManager::CreateMission` 0xFEC420 post-call (`ret 0x10`) with id
  0xA4B0A2DF / 0xC4956AA7; end = **`cMission::SetState` 0xC47E00** (thiscall(int) `ret 4`) with 5
  (defended) / 6 (lost/plundered) on a raid/plunder mission; or the class handlers 0xC5BB70 /
  0xC5BC60 (raid) and 0xC5B2E0 / 0xC5B300 (plunder).
* Co-op: the guest at the raided colony sees host-mirrored raid UFOs (they are normal NPC UFOs with
  `ufo+0x800 == mission`); a guest's colony raid can't be mirrored from the host's save (different
  colonies) - to let the partner help, the owner of the raided planet stays authoritative and the
  helper "jumps" there (§7.3); helper hits on raid UFOs go through the §2 host path only if the owner
  is the host ?.

### 7.5 Missions

cMission fields (✔ unless noted): `mMissionID` +0x78 (template prop instance), elapsed ms +0x7C,
state +0x84, giver empire id +0x8C / cached `cEmpire*` +0x90 (`GetOwnerEmpire` 0xC45320), target
empire id +0x94, source planet +0x9C, **reward money (float) +0xA0**, reward tool ResourceKey +0xA4,
extra reward tool keys vector<ResourceKey> +0x11C..+0x120, flags +0x130 (bit0 = event ~),
+0x17C next step (non-zero → state 9), props +0x180, `mpTargetPlanet` +0x1E8.
`IsActive` 0xC44DC0 (state == 3). States: 0 ?, 1 finished/removed, 2 accepted, 3 active, 4 ?,
5 completed, 6 failed, 7 aborted, 8 rejected, 9 completed-with-follow-up ~.
Wrappers (thiscall, `ret`): Accept 0xC486F0 (2), Reject 0xC48700 (8), Abort 0xC48710 (7),
**Complete 0xC48720 (5)**, **Fail 0xC48730 (6)**. Base vtable `cMission` 0x146DCC8 (Update +0x7C
0xC479F0, OnCompleted +0x94 **0xC46CC0**, OnFailed +0x98 0xC46B30).
Base OnCompleted pays: reward tools via `cPlayerInventory::AddItemByKey` 0xFF4490 (§7.7),
`cEmpire::AddMoney((int)+0xA0)` on the player empire, relationship +/− with the giver (0xD06280,
pol 0x526E519), stats/sounds.
Player's missions: enumerate mission nouns (§7.4), `state == 3 && !(flags & 1)`; ? which one the UI
tracks as "current".
Feasibility of "a mission taken by one counts for both": missions exist only in the taker's save
(own galaxy save per player), so the partner cannot complete *the same object*. Feasible variant:
hook `SetState` 0xC47E00 (value 5/6) or OnCompleted, send `{missionID, money +0xA0, tool keys,
giver pol}` and pay the partner with AddMoney / AddItemByKey (relationship only if political ids
match across saves - ? same galaxy seed should give the same ids). Objective sharing (e.g. partner
kills/scans counting) would need per-mission-class hooks - not recommended.

### 7.6 Terraforming

Tool effect = `cToolStrategy::OnHit` 0x010593B0 (✔ `ret 0x10`, 4 stack args
`(cSpaceToolData* tool, const Vector3* pos, int hitType, int)`, ecx unused). Per hitType 0..3 it reads
three float deltas from the tool (hitType 1: +0x26C/+0x270/+0x274, 2: +0x278.., 0: +0x284.., 3: +0x290..;
getters 0x104C050..0x104C100), then only in planet context posts kMsgToolOnHit 0x56690BB and, with
`tm = cTerraformingManager::Get()` 0xB3D500 (`[0x167FB10]`) and `p = GetActivePlanet()`:

| function | address | effect |
|---|---|---|
| `tm->AddAtmosphereDelta(cPlanet*, float)` ~name | **0x00BBC480** thiscall `ret 8` ✔ | `p+0x154` (terrain, null if not loaded) `+0x1FD4 += d`; the terrain update 0xC7FC40 integrates it into **record+0xB0** over time |
| `tm->AddWaterDelta(cPlanet*, float)` ~name | **0x00BBC4B0** thiscall `ret 8` ✔ | only if p is active and context 0: `cPlanet::SetScoreB8` 0xC71F20(Get 0xC71EB0 + d) → record+0xB8 clamped to the range from 0xFC20A0(B0,B4); `tm+0x64 = 0` |
| `tm->AddTemperatureDelta(cPlanet*, float)` ~name | **0x00BBC500** thiscall `ret 8` ✔ | terrain `+0x1FD8 += d` → record+0xB4 |
| `CalculateTScore(float b0, float b4)` | 0x00FC2040 cdecl → int 0..3 ✔ | distance from the centre; so +0xB0/+0xB4 are the two T-score axes (atmosphere/temperature [ModAPI]) |
| `tm->GetTScore(cPlanetRecord* or null=active)` | 0x00BBC7B0 thiscall `ret 4` ✔ | |

Recommended: hook the three appliers (one place for all terraform tools). When the local player
calls them on the active planet, send `{PlanetID, which, d}`; a partner on the same planet replays
with the same function (its own copy of the planet) → both planets move at the sum of both
players' rates. Optional bonus multiplier `d *= 1.5` while a partner is on the planet. Partner
elsewhere: apply to `GetPlanetRecord(id)+0xB0/+0xB4` directly (not loaded → no terrain object).

### 7.7 Inventory: tools, charges, spice cargo, money

`inv = *(cPlayerInventory**)(*(uint8_t**)0x16DD0DC + 0x40)` ✔. `cPlayerInventory` vtable 0x14958A0
(ctor 0xFF5040) derives from `cSpaceInventory` (vtable 0x14740B8, ctor 0xC87CA0): items
`vector<cSpaceInventoryItem*>` +0x34..+0x3C, max stack +0x48 (−1 = unlimited, setter vt+0x58).

| vt | address (player / base) | signature | conf |
|---|---|---|---|
| +0x5C | 0xC873C0 | `int GetItemCount()` | ✔ |
| +0x60 | 0xC873D0 | `cSpaceInventoryItem* GetItem(int index)` `ret 4` | ✔ |
| +0x64 | 0xC873F0 | `int FindItem(int itemType, const ResourceKey* key)` `ret 8`, −1 if none | ✔ |
| +0x68 | 0xC87170 | `GetItemByKey(key)` = type 2 (tool) lookup `ret 4` | ✔ |
| +0x70 / +0x74 | 0xC874A0 / 0xC871A0 | `bool HasItem(type, key)` / `HasTool(key)` | ✔ |
| +0x78 | 0xFF3FD0 / 0xC87F00 | `bool RemoveItem(cSpaceInventoryItem*)` `ret 4` | ✔ |
| +0x7C | 0xFF40B0 / 0xC87F70 | `bool TakeItem(int index, cSpaceInventoryItemPtr* out, int count)` `ret 0xC`: count −1 or ≥ stack → removes the whole item into *out; less → splits (`item+0x10 -= count`); tools with ammo move charges (ConsumeAmmo/AddAmmo) | ✔ (split branch ~) |
| +0x80 | 0xFF4780 / 0xC881E0 | **`bool AddItem(cSpaceInventoryItem* item, cSpaceInventoryItem* cargoSlot /*null = find free*/, bool apply)`** `ret 0xC`: same key+type stacks (`count += item.count`, capped by +0x48), cargo types 0/1/4/5/6 need a free cargo slot (type 3) else returns 0; tools: ammo merge | ✔ |
| +0x88 / +0x8C / +0x90 / +0x94 | 0xC875A0 / 0xC87550 / 0xC875D0 / 0xFF39E0 | cargo slots: count / free count / `GetFreeSlot(out*)` / `AddCargoSlots(n)` | ✔ |

`cSpaceInventoryItem` (size 0x7C, ctor 0xC877E0): +0x0C tool sub-object, an embedded base, not a pointer (`(item+0xC)->vt[3]` = Cast(0x707459F0) →
`cSpaceToolData*`, no AddRef; 10.4), **+0x10 count**, **+0x14 item type** (2 tool, 3 empty cargo slot, 4 trading
object / spice; 0/1/5/6 other cargo - plant/animal/rare ~), +0x18 price, +0x1C non-stackable,
key via vt+0x18 (returns `ResourceKey*`), vt+0x14 SetKey.

Tools (✔): `cPlayerInventory::GetTool(const ResourceKey*)` **0xFF3BF0** (thiscall `ret 4` →
`cSpaceToolData*` or null); `cSpaceToolData` charges **+0x7C** current (getter 0xA02C10), +0x1A0
max, +0x19C use cost, uses-ammo flag `+0x174 bit 5` (0x104CBD0); **AddAmmo(int)** 0x0104CBE0
(`ret 4`, clamps to max), **ConsumeAmmo(int)** 0x0104CC10 (`ret 4`, −1 = use cost, no clamp).
New tool: **`cPlayerInventory::AddItemByKey(const ResourceKey*)` 0xFF4490** (`ret 4`, loads via
`cToolManager::LoadTool` 0x104E350, AddItem(item,0,1), event log 0x15E1A624) - used by mission rewards.

Spice (✔ from `space -addCargo` and the colony-collect code 0x103E6F0): spice is a trading object
(type 4) keyed by the planet's spice key `record+0x198` (getter 0xB8DBB0). Add N:
```
cSpaceInventoryItem* it = nullptr;
thiscall(0x103A490, cSpaceTrading::Get() /*0xB3D4A0*/, &it, &spiceKey, N, 0.0f /*price*/); // CreateTradingObject, ret 0x10
vcall(inv, 0x80/4, it, nullptr, true);   // stacks onto existing spice of that key, else needs a free slot
it->Release();                            // vt+0x08
```
Remove N: `i = vcall(inv, 0x64/4, 4, &spiceKey); vcall(inv, 0x7C/4, i, &out, N); out->Release()`.
Read amount: `GetItem(i)->+0x10`.

Money (✔): `cEmpire` +0xD0 (int, 0..99 999 999): GetMoney 0xC30DF0, **AddMoney(int)** 0xC31B40
(`ret 4`, clamps), **SetMoney(int)** 0xC31BA0 (`ret 4`). Player empire = GetPlayerEmpire 0x10211B0.
Sending money/spice/tools between players = subtract locally with the functions above, send, add
on the receiver; all safe in any context (no planet needed).

### 7.8 Open (?)
* Exact meaning of OnHit hitType 0..3 and of record+0xB8 (water [ModAPI] ?).
* Whether `TravelToStarSystem` is safe during comm screens / cinematics; FE0E00 details.
* Mission state 0/4 meaning; how the UI picks the tracked mission.
* ~~Political ids identical across two saves of the same galaxy~~: yes for the copies of one save (§12.3).

### 7.9 The galaxy menu intro left playing after a load: the guest "movie" (✔ runtime lanes 10 + 4, Ghidra both builds, 2026-10-23, branch fix/space-guest-movie)

Symptom (seen on GOG 2024 lanes 1, 9, 10): a guest that joined a host in Space sat in a HUD-less
state (only the starfield), `coop.space hp` showed `movie=1`, Enter did nothing, the co-op window
opened with F9 but real clicks on it did nothing, and its jumps answered "a cinematic is playing".
* **What plays:** `cCinematicManager` (`[0x167FB30]` 2016 / `[0x167EB50]` 2024, same layout) +0x2C = 2,
  +0x148 = **0x8915F9BB = FNV hash of "GGE_Intro"**: the galaxy menu's own intro cinematic (the camera
  flight over the galaxy behind the main menu), not anything of Space. `cGameInputManager`
  (0xB3D320 / 0xB3D350) +0x110 = 1: the input lock every cinematic holds while it plays, so the
  game drops the clicks (the co-op window opens on the F9 key, which goes through the mod's own hook).
* **How the intro runs (both builds, identical):** `Movie::MovieSystem::StopMovie` posts 0x49731AD
  when the start-up video ends (~16 s after the galaxy menu appears in the test lanes, muted and
  unwatched); the menu's handler `GalaxyGameEntry_IntroMessages` (0xDEA870 / 0xDEA820, state at
  `[0x16A2324]+0x1EC` / `[0x16A1344]+0x1EC`) then plays "GGE_intro" (state 5) unless the video was
  skipped with Escape (`CheckEscape` posts 0x61D72DE: state 3, no intro). The intro lasts ~10 s;
  its end message 0x44F1189 (data+8 = the GGE_Intro id, from EndCinematic) or 0x66F6B6F (skip)
  make the handler stop it (state 6, posts 0x66F8F25). Measured (a guest alone, sampling +0x2C/+0x148):
  menu at 12 s, intro 28.4-38.1 s (2024) / 28.0-37.6 s (2016).
* **The race:** world.cpp loads the received world from the menu (`LoadGameByName`) as soon as it
  arrived. When that happens while GGE_intro plays, the intro is never ended: in Space it stays
  "playing" forever (nothing advances it any more, the caption OK / Enter path 0x44EE075 only ends
  captions), with the HUD hidden and the input lock held. A host that loads its game before the video
  ends gets the intro *in Space* a few seconds later (seen in every run: ~17 s after its menu); that
  one ends on its own after ~10 s, but blocks the HUD and the clicks meanwhile (the first landing of
  coop_space_rescue.py and the "tutorial caption" the jump of coop_space_page.py had to force through).
* **Why GOG 2024 only (in the tests):** timing, not a symbol. The 2024 lanes run at ~66-69 fps, the
  2016 lanes at ~31 fps (the same `wait.frames 200` before the join takes 3 s instead of 6.5 s), and the
  host's load is faster: the 2024 guest joined ~16.7 s after its menu and loaded at ~20 s (inside the
  intro), the 2016 guest joined at ~22.8 s and loaded at ~26.3 s (just after it). The race is the
  same on GOG 2016: in one of three ordinary starts on lane 4 the 2016 guest's world also arrived
  during the intro (the fix ended it at the load). Real players on either build hit it when they
  join within ~16-26 s of the menu coming up (the video not skipped).
  Every Space symbol on that path was checked for 2024 (cinematic manager getter, EndCinematic);
  none was wrong.
* **Fix (world.cpp):** `load_now` ends a cinematic still playing in the menu with
  **EndCinematic** (0xADFF20 / 0xADFF50, `thiscall(mgr)`, `ret`: stop, input lock -1, +0x148 = 0,
  MessageSend 0x44F1189), so the menu handler stops its intro the native way before the load; and in
  any stage a running GGE_Intro (+0x148 == 0x8915F9BB) is ended outside the frame after 1 s (the
  host's late intro, or any load path that slipped past). Log: "world: cinematic 8915F9BB still
  playing at the load / in a stage: ended it"; `coop.status` prints "cinematic <id> playing (menu
  intro)" while one runs and "menu intro ended N". Calling EndCinematic on the stuck guest by hand
  (`call 0xADFF50 thiscall <mgr>`) brought the HUD and the clicks back at once, no faults.

* **Clicks on the menu itself (✔ runtime, lane 9 GOG 2024, 2026-10-24, branch fix/gog2024-tests):**
  while the intro plays the game drops every click on the galaxy menu (its own items and the mod's
  "Co-op" item: the UI never sees them), and also for **~2-3 s after it ended** (a click 1 s or 2 s
  after the end did nothing, 3 s after it worked; measured with `coop.status` + `coop.uistate`).
  A click does not skip the intro; **Escape does** (✔ runtime: gone at the next sample, 0.5 s; the
  key goes through the menu's key handler 0xDEA5B0, which passes it on to 0xE00620 ~). `coop_ui.py` clicked "Co-op" ~21 s after the menu on GOG
  2024 (~66 fps: `wait.frames 700` is ~10 s there, ~22 s on GOG 2016), inside the intro, so the
  host's window never opened (lab 20261023-225702, lane 1, twice). Real players clicking Co-op in
  the first ~30 s met the same dead button.
* **Fix (coop_ui.cpp tick):** the left button going down over the Co-op item while the intro plays
  (`world::menu_intro_playing()`: menu mode, cinematic manager +0x2C != 0, +0x148 = GGE_Intro) is
  seen through GetAsyncKeyState + GetCursorPos; the mod posts Escape (WM_KEYDOWN/UP VK_ESCAPE) to the
  game window, i.e. the game's own skip, and opens the co-op window 3 s after the intro is over (when
  the menu takes clicks again). Log: "ui: Co-op clicked during the menu intro: Escape skips it".
* **Negative result:** ending the intro with **EndCinematic in the menu** (the call `load_now` makes
  right before a load) and staying in the menu broke it: once an access violation at 0x9617A3
  (`UTFWin::Window::SetFlag+0xF3`, from `App::Canvas::Tick` 0x8483F6, data 0x0C0A0000) ~10 s later,
  once a game whose co-op window stopped reacting (no hosting) and whose console died. EndCinematic
  is only safe right before a load (the menu is torn down). The menu handler's end path (0x44F1189
  with the GGE_Intro id) also stops the cinematic again (0xAD7DC0) and releases its +0x1AC object.

### 7.10 Ship height on a planet and the repair distance (✔ runtime, lane 1 GOG 2024, 2026-10-24, branch fix/gog2024-tests)

* On a planet the scene's origin is the planet's centre and a UFO flies on a sphere whose radius is
  its **zoom** (`mZoomAltitude` +0x768, §0; `MoveTo` = normalize(dir) * altitude). On the home
  planet of the `space` fixture (✔ `coop.fleet list` positions while turning the mouse wheel at the
  ship): ~719 m from the centre right after a landing, ~15 m per single wheel notch on GOG 2024
  (6 notches at once: 120-180 m; GOG 2016: 6 notches ~270 m, 8 ~360 m), **~520 m fully zoomed
  in** (clamped), still on the planet at ~990 m (further out the ship leaves for the system). The
  two players' heights are their own zooms: nothing keeps them equal.
* **The bug (GOG 2024 lanes, lab 20261023-225702 lane 1):** the rescue measured the 3D distance
  (`net::dist`, < 60 m held for 2 s). With the retried landings of `coop_space_rescue.py` (zoom-ins
  that do not land in the first minute on GOG 2024, known-issues) the host flew at r 775 and the
  guest at r 978 (or 638 in round 2): the host circled 200-260 m from the disabled guest, right
  "over" it, and the guest was destroyed. Seen with `coop.fleet list` (me) positions on both games.
* **A player far above or below is not on the screen at all:** host zoomed in (r 536), guest at
  r 771-991: no `player` (or `far`) line in the host's `coop.targets all`, i.e. the partner is above
  the camera; with smaller differences it is seen with parallax.
* **Fix:** `spacecoop.cpp repair_distance`: on a planet the distance along the lower sphere (angle
  between the two directions times the smaller radius), elsewhere 3D. `coop.space dist` prints
  `<name> <3D> m; repair <that> m; alt <partner radius - own radius> m;` (alt on a planet only).
  The bot (`Player.match_height`, play_space.py) zooms toward the partner's height (alt/30 notches,
  at most 4, per step) while flying to a disabled partner, as a player zooms to find it, and stops
  once the ground distance (`repair`) is under 40 m (screen distance alone kept it flying past).

## 8. Loading a save while a stage runs (leaving space)

Found while fixing "loading a Cell save from the Space stage crashes" (branch fix/stage-switch-load,
2026-10-22; test `tools/tests/coop_stage_switch.py`).

### 8.1 The crash (✔ runtime + decompile)
* `cGamePersistenceManager::LoadGameByName` 0xB27FF0 → `SimulatorModeMgr_SetMode` 0xB1E320
  (`thiscall([0x167FACC], modeId)`, +0x20 current mode, +0x28 "switch pending") with kLoadGameMode
  0x1654C08 → the space app mode reacts in `cAppModeSpace_OnModeChange` 0xFDCED0
  (`thiscall(mode, oldMode, newMode) ret 8`; only does work when oldMode is Space 0x1654C05):
  * new = LoadGame → `cAppModeSpace_LeaveContext` 0xFDA9E0 then `cAppModeSpace_Teardown` 0xFDC140;
  * new = galaxy menu 0x2CCD1D2 → `cAppModeSpace_ExitToMenu` 0xFDC970 (LeaveContext, 0xB3D420,
    0xB8C1D0, Teardown), then the mode reset 0xB3D300(0xEBB801);
  * new = editor 0xDBDBA1 / 0x1654C06 / adventure 0x1654C10: own branches.
* LeaveContext switches on `GetCurrentContext` (SpacePlayerData+0x10): 0 planet → 0x100A800,
  1 system → 0x1009310(0,0,1) + `Space_LeaveSolarSystem` 0x1003860(`GetActiveStar()` 0x10210E0),
  2 galaxy → 0x1009310 + 0x10034C0, −1 → nothing; then `SetCurrentContext(-1)` + 0x10218A0(0,0).
  `Space_LeaveSolarSystem` (`thiscall(?, cStar*) ret 4`) calls `cStar::GetSolarSystem` 0xC8B8F0 on
  the star without a null check.
* On the way to kLoadGameMode SpacePlayerData+0x04 (planet) and +0x08 (star) are already 0 while
  +0x10 is still 1 → `GetSolarSystem(null)` AV at 0xC8B8F3 (data 0x40), then
  `cStar::IsStarOrBinaryStar` 0xC8B980 faults every frame (data 0x48) and the game hangs in
  LoadGame. The game's own `ReloadCurrentGame` 0xB27120 from Space crashes the same way (✔ runtime,
  no mod code involved). `ReadStarsFromSaveDB` while in space does **not** clear the active star
  (✔ runtime, negative result). Who clears +0x04/+0x08 before the handler: not found (?).
* Stack signature: `GetSolarSystem+0x3` ← 0x10038A6 ← 0xFDAA2F ← 0xFDD0CF, with 01654C08 01654C05
  (new, old mode) on the stack.
* It does not depend on the stage of the save: Space → Space crashes the same way (nightly chaos
  run, lane 1: a guest in Space left, joined again and loaded the re-sent world in game; reproduced
  on lane 5 with the pre-fix build by `coop_stage_switch.py --steps space,rejoin`). Both runs were in
  a solar system (context 1). Host `coop.load` space → space in warm resets did not crash in the lab;
  why is open (?) - perhaps another context (planet/galaxy) at that moment; `ReloadCurrentGame` in a
  system crashed (✔).

### 8.2 The native way out: quit message 0x4715068 (✔)
* `Simulator_HandleMessage` 0xB63610 (`thiscall(this, msgId, data) ret 8`), message 0x4715068:
  if a mode switch is pending ([0x167FACC]+0x28) it re-posts itself; otherwise, in Space on a planet
  (context 0) it first leaves the planet (`LeavePlanet` 0xFDE3D0), posts 0x689C9B9, calls
  `IStateManager::Get()`→vt 0x40 and sets +0x28/+0x29. Result: the game **saves** (a `GameN.old`
  backup appears) and goes to the galaxy menu (GalaxyGameEntry) in ~1 s from any stage. Posted with
  `MessagePost` (IMessageManager vt 0x18, 4 arguments) like `kMsgSaveGame`.
* From the menu, `world::load_now` (Close/SetLocation/Open of DB 0x4729A47, `ReadStarsFromSaveDB`,
  `LoadGameByName`) works for every stage. SporeCoop loads every save requested while a stage runs
  this way (`world.cpp load_slot`): host `coop.load`, guest received world (also Space → Space).
  A host reload of the same stage sends no world (coop.cpp `on_mode_change`: not a new stage); the
  guest keeps its own copy until it rejoins. Timing: menu after
  ~1 s, 3 s settle, host in the target stage ~5–6 s after the request, guest together ~16–18 s.
* Other in-game loads seen to go wrong (all avoided by the menu route): a guest in Cell loading a
  world in game crashed in `modes::cell_fill` (cell pool freed under the cached local cell, coop.dll);
  a Space save loaded in game from Cell kept `CurrentGameName` = "Karke.spo", so the next save wrote
  `Karke.spo` into the space slot and the guest got the wrong planet; tribe → civ in game worked.
* A save of ours made while the game switches modes does not load at all: the host's share save
  written while its editor opened (end of an evolution vote) kept every game that loaded it in
  LoadGame 0x1654C08 forever, frames running, no fault (docs/re/creature.md 9). `save_game` now
  waits while an editor opens or is open, a load runs or [0x167FACC]+0x28 (switch pending) is set,
  and outside a stage. Two saves at once break the slot too: our share save and the quit message's
  own save (a guest joined as the host left) gave a slot whose load faulted at 0xBA7F87 (data
  0x1188, from 0xB27DA6) and stayed in LoadGame; the quit message now waits for our save (a hook on
  0xB63610 posts it again, docs/re/creature.md 9).
* Loading 3 s after the menu came up from on_frame (inside Present): the guest twice got a
  first-chance AV in `cTerrainStateMgr_GetTemperatureScore` 0xFB89D0 (ecx 0; caller 0xF9E5EC
  `[esi+0xC]->vt 0x10()` returns a null terrain state, a planet render), once at the very load call
  with 1 s settle, once 1 s into the load; the game survived it. Not seen in 14 switches since the
  load runs outside the frame (`run_outside_frame`). Why: 8.3.

### 8.3 Planet texture jobs and loads from inside Present (✔ runtime + disassembly, 2026-10-23)

Found on branch fix/menu-load-crash (test `tools/tests/coop_rejoin_loop.py`).

* A terrain sphere (`Terrain::cTerrainSphere`, the planet of a stage and every planet the galaxy menu
  shows) draws its textures in **render jobs**, one cube face per frame: the job object
  `cTerrainSphereTextureJob` (vtable 0x14911FC, size 0x28, kept at sphere+0x8A0; +0xC the sphere,
  AddRef'd; +0x10 pass 0..3; +0x14 face 0..5; +0x20 a render helper, null = nothing to draw; +0x24
  set up) is queued by `QueueTextureJob` 0xFA0520 (`thiscall(sphere, face, pass) ret 8`) through the
  render manager ([0x15FE8B8], vtable 0x140DCB0) `AddRenderJob` vt 0x78 = 0x75F6E0 (list +0x330 under
  the lock +0x28, returns an id from the counter 0x1630C5C, kept at sphere+0x8A4). After the draw its
  completion calls `OnTextureJobDone` 0xFA8800, which resets the job (0xF99F90) and queues the next
  face / pass: 6 faces x 3 passes, then pass 3, about 19 frames per planet.
* `DrawLayer` 0xF9E490 (job vt slot 3, `thiscall(job, flags, layerIndex, viewers, engine) ret 0x10`)
  sets sphere+0x8A4 = -1 and reads the sphere without checks: the terrain state sphere+0x20C (sphere
  vt 0x10 = 0xFA0D20) and the face render targets sphere+0x148/+0x160 [face]. The sphere's dispose
  0xFA4880 (vtable 0x14916D8 slot +0x110) releases the job (+0x8A0 = 0), calls `RemoveRenderJob`
  vt 0x7C = 0x75F9A0 (by id, no lock) when +0x8A4 != -1, then frees the targets and the state.
* The render manager's frame 0x7604F0 first **takes** the queued jobs into a local list (0x76062D),
  then calls Present of the previous frame (0x760727 -> 0x11F8150: swap chain vt 0xC / device vt 0x44),
  then draws the taken jobs (0x7607A4 -> 0x75E490 -> DrawLayer) and the layers, and puts undrawn
  jobs back. Present is where SporeKit's frame event runs (coop `on_frame`). Anything that disposes a
  terrain sphere from there (a load: `LoadGameByName` leaves the galaxy menu and disposes its planets)
  cannot remove a job that the frame already took; the job is drawn right after Present with the
  state and targets gone: AV at 0xFB89D0 (temperature, pass 0..2), 0xF9E660 / 0xF9E67E / 0xF9E6FE (the
  face targets), all on the main thread, call chain 0x75E547 <- 0x7607A9. Seen in co-op as "a planet
  render faults while a received world loads" (guests with 3-4 players, 2026-10-22/23).
* Repro (old build): the guest leaves its stage for the galaxy menu (`coop.menu`) and loads a save
  with `coop.load` (a main-thread command: runs inside Present) 0-1.5 s after the menu came up, in a
  freshly started game: 2 of 10 fresh games faulted (0xF9E67E, 0xF9E6FE), 4 of 17 first trips to
  the menu in all; later trips in the same game hardly ever fault (1 hard crash without a logged
  fault in about 150 later trips, cause not known). The first trip after the join textures the
  menu's planets, later ones seem to reuse them (~). With the guard of `gamefixes.cpp` and the old load path, 5 of 12
  fresh games had a skipped draw (`job .. sphere .. state 00000000 targets 00000000/00000000 sphere
  job 00000000 id -1 tid <main>`: the sphere was disposed, the job had already been taken).
* What SporeCoop does: every load goes through `world.cpp` `via_menu_tick`: from the galaxy menu
  only after it has been up `kMenuSettle` (3 s) and always outside the frame (`run_outside_frame`:
  a posted window message, pumped outside the render manager's frame). Before, a world that arrived
  while the guest was in the menu (join from the menu, a rejoin during a load) and the host's
  `coop.load` (a main-thread command) loaded at once from inside Present. As a safety net
  `gamefixes.cpp` puts a guard into the job's vtable slot 3 that skips the draw while the state or a
  target is null (`coop.status`: "planet texture job guard on, skipped N"); the guard replaced the
  first fix (only the temperature call at 0xF9E5EC redirected), after which the same draw faulted at
  0xF9E660.
* Leaving a stage: the stage mode begins at once when a load starts (LoadGame 0x1654C08 lasts about
  0.1 s), its loading screen and setup run in the stage mode. The tribe game's state machine
  0xCDE7D0 (state at +0x22C, previous mode +0x230, timer +0x238) runs its setup 0xCD78E0 one step
  after the load (state 3 -> 4); the setup points a camera-like object of the simulator
  ([0x167FAAC], getter 0xB3D350, vtable 0x14672A8, made by 0xBC3830; null in the galaxy menu) at the
  tribe through 0xB12CE0 (`thiscall(obj, Vector3*, ?, bool) ret 0xC`, reads obj+0x2B4). A guest got
  an AV there with the object null (0xB12D32, data 0x2B4; stack: Vector3 on the stack, ebx = the
  tribe+0x120, saved esi 0: the caller is 0xCD7D0D) during a 4-player churn. Not reproduced on 2
  players (? which order of events); likely a quit or load while the stage was still setting up.
  `via_menu_tick` now leaves a stage only when the co-op adapter has had something to control for
  3 s (`kStageSettle`; a stage without anything to control is left after 20 s).
* Also found with the same test: two world transfers to the same player (a rejoin while the first
  one was still being sent) sent their chunks in turn; the guest wrote the old chunks into the new
  world and dropped it ("world transfer failed: checksum mismatch", 3 of 60 rounds of
  `--reshare 0:2.5`). A newer transfer now replaces the running one (`share_now`).
* Seen as a desync: the same fault hit guests that join **from the galaxy menu** (an empty profile: the world
  arrives in `on_frame`, and `load_slot` called `load_now` right there, inside Present): 3 of 3 cold
  4-player sessions (2026-10-23, `coop_npc_multi.py`) had one lane-B guest with a first-chance AV in
  the terrain render pass of the menu's planet view 3 ms after `LoadGameByName`: 0xF9E67E or
  0xF9E6FE (`mov reg,[ecx]` with ecx = `terrainSphere+0x160+i*4`, a null RTT; same function as the
  0xF9E5EC call). The game survived, but that guest's planet came up **without its height map**: its
  ground lay ~6 m under the host's (its own avatar stood 6 m low), NPC proxies placed at the host's
  heights fell through to it (radial error only) and its screen kept showing the menu picture.
  Since `load_slot` sends this case through `run_outside_frame` too: 0 faults in 7 sessions.
  Check for a guest with a broken planet: compare `|pos|` of its own avatar with the host's copy
  (`coop.sync`), or `exc`.

## 9. Navigation, tools and what the game frees (✔ runtime, play_space.py, lane 7, 2026-10-23)

Found while writing the game bot `tools/tests/play_space.py` (players fly with real input).

### 9.1 Where things are on the screen
* **Planets of the current system**: `cStarManager` (`cStarManager::Get` 0xB3D370) **+0x50..+0x54** is
  the vector of the loaded `cPlanet*` (the list `RecordToPlanet` 0xBB5B20 searches, comparing
  `planet+0x13C` with the record). `cPlanet` **+0x04** = position (system coordinates; planets orbit,
  so it changes), +0x10 orientation, +0x13C record (+0x184 PlanetID, +0x194 tech level, 5 = colony),
  +0xD4 the cGameData base (vtable 0x1473038, GetNounID 0xC70100 returns **0x3275728**; the planets are
  not in the GetData noun list). In a system the list held 6 planets, one of them of another star
  (`P01B16013`).
* **Stars in the galaxy view**: `cStarManager` **+0xC8** = vector of 20-byte sectors whose first dword
  is an array of `cStarRecord*` (`GetStarRecord` 0xBA6EB0: StarID = sector << 12 | index).
  `cStarRecord` **+0x3C** position (galaxy coordinates, the player UFO's position in the galaxy view
  is in the same space; neighbouring stars are ~1 unit apart), +0x54 empire id (the player's political id for own stars), +0x70 StarID.
* `coop.targets all` prints them (`obj P/C<PlanetID>` in a system, `obj S/H<StarID>` in the galaxy
  view) and `far player <id> x y` for a partner off the screen (its projected point).

### 9.2 Input (1440x1080 test window)
* Planet view: W/A/S/D (or the arrows) fly the ship relative to the screen (W = up); a left click on
  the ground with no tool selected flies there; a click on the minimap flies to that place (a city on
  the minimap: the ship goes there).
* Solar system view: the keys barely move the ship; a **click on a planet** flies there and makes it
  the active planet (`coop.space star` prints `active <PlanetID>`; a moon next to a planet often
  takes the click). Zooming in (wheel) at the ship lands on the active planet (a short cinematic);
  zooming out of a planet goes back to the system. Clicks on empty space do nothing.
* Galaxy view: zooming out of a system (wheel, or the zoom buttons at the bottom left, "Zoom Out"
  at (18, H-60)) only works with the **interstellar drive**: without it the camera stops at the
  edge of the system. The space fixture's ship does not have it yet (a new player gets it in the
  first missions: fly to Dunoselka, scan the wreck).
* Galaxy view: a click on a star in the drive's range (the circle) flies there at once (no money
  spent in this save); zooming in enters its system. Neighbouring stars are ~1 galaxy unit apart.
* Tool palettes (bottom right, anchored to the right edge): category tabs at x = W-426 main, W-387
  combat, W-347 gear (scan, abduct), W-306 colony, then three terraforming tabs and cargo; y = H-51 while the palette is
  closed, H-151 while open (a click on a closed tab opens it). Keys 1..9 select the slot of the open
  palette. Esc deselects the tool; a second Esc opens the pause menu ("Resume Game").
* Clicking an own city (planet view) opens the city planner (buildings for money, done at the
  bottom right check button).
* Captions that wait for OK (6.9 in docs/06-testing.md): also the tutorial captions ("Something is
  showing up on the ship's radar...") and badges ("title of Commander"); Enter confirms them.

### 9.3 Tools and cheats
* Tool keys in the inventory are `{FNV-1 hash of the tool file name, 0, 0}`: scan 0x08EF6A62, abduct
  0xF58C1654, interplanetarydrive 0x4133FE05, **interstellardrive 0x2569FAE8** (not in the fixture).
  `cPlayerInventory::AddItemByKey` with such a key adds the tool (`coop.space tool add <name>`); the
  interstellar drive at once unlocks the galaxy view (a badge cinematic and a tutorial caption
  follow).
* The release build registers only some cheats: `moreMoney` (+1 000 000) works, the developer
  cheats `space`, `raid`, `tool` (with their help texts in the exe) do not exist (ProcessLine false).

### 9.4 The game frees NPC UFOs, puppets included
* Leaving a planet (zoom out to the system) frees the UFOs of the planet, also the mod's Defender
  puppets of the partners there and the guest's mirrors; it happened ~10 times in 8 minutes of play.
  Any later use of the pointer is a use after free (the host crashed in `modes::space_drive`, vtable
  overwritten). Only a pointer still in the UFO noun list (`GetAllUFOs` 0xAD48B0) may be touched
  (`game::ufo_listed`); a listed pointer can be a new UFO at a reused address (check the type).
* The partners' ships are Defender UFOs (type 6): their own AI fires at every hostile ship in range
  (`cCombatSimulator::Update` -> FireTool with the puppet as owner, ~10 calls per second with
  pirates around). Pirates near a guest's puppet died on the host while the guest never fired; the
  mod drops FireTool for puppets (`puppet_shots_blocked` in `coop.fleet list`). (~) The player's own
  ship may also shoot back at an attacker on its own (TakeDamage step 9, auto-retaliation).
* Pirates spawned with `SpawnUFO`: type 2 (raider) attack the player only around its colonies; on
  other planets they fly off and vanish after ~30 s without a shot. Type 8 (ambush pirate) attack
  the player anywhere (✔ runtime, `coop.fleet spawn <type>`; but not on the homeworld of the
  2026-10-23 fixture, where they flew off too: §10.2).
* Right after landing the player's ship takes no damage for a few seconds (the planet
  invulnerability counter `cSimulatorPlayerUFO` +0x24, §7.2) ~.

### 9.5 Rescue in real fights (✔, `coop_space_rescue.py`)
* NPC hits on a guest arrive as MSG_UFO_DAMAGE (the host's TakeDamage on the guest's puppet). The
  guest applied them with the original TakeDamage, past the rescue filter: a guest next to its
  partner was never disabled by pirates, it died. Now the hook applies them (`g_applying`: only the
  own-ship filter, then the game).
* The filter let a ship with HP <= 1 die at the next hit (small hits can leave 0.5 HP); now any
  lethal hit next to a partner disables the ship (60 s cooldown after a rescue as before).

### 9.6 Empires, contacts, colonies by record (✔ runtime, lane 8, 2026-10-23, making the `space_empire` fixture)

* **Tool names** (instance = FNV-1 of the lower-case name, group 0x30608F0B, type 0xB1B104 in
  Spore_Game.package / PatchData.package, 363 tools; names found by hashing guesses against that
  index): `interstellardrive_upgrade1`..`4`, `energyupgrade1`..`5`, `healthupgrade1`..`5`,
  `cargoupgrade1`..`3`, `laserlevel1`..`3`, `pulselevel1`..`3`, `placecolony` (the colony tool),
  `monolith`, `atmospheregenerator`, `cloak`, `shield`, `wormhole`, plus scan / abduct /
  interplanetarydrive / interstellardrive (9.3). `coop.space tool add <name>` adds any of them.
* **Placing a colony with the tool** needs a spice node near the spot: on the T1 tutorial planet
  Vulpica every spot was refused with "Colonies must be placed near spice." (red rings), the planet
  has no spice node object although its record has a spice kind. On the T2 planet Gabar (the tutorial's
  ruins) the colony tool was greyed out (? why).
* **Planet records of a star** are made on demand: star +0x84..+0x88 vector of `cPlanetRecord*`
  (`cStarRecord::GetPlanetRecords` 0xBBA8D0 generates them first, 0xBBA780); unvisited stars far
  from home have an empty vector. Record +0x198 spice kind is 0 on most planets of stars the
  player never got close to; the home system's and the beacon star's planets have one.
* **cStarRecord**: +0x3C position (galaxy units), **+0x4C tech level** (setter 0xBB9C10 is a
  plain store, getter 0xBB9C20), +0x54 empire id, **+0x5C flags** (SetFlag 0xBB9C40: or / and-not;
  0x4 on stars with an NPC empire, 0x8 on Grox stars, 0x10 / 0x20 set after the player visited,
  0x1000 ?, the player's home 0x1037), +0x70 StarID.
* **Empires**: `cStarManager` +0x150 is an eastl map pol -> `cEmpire*` (rbtree, anchor +0x154,
  root +0x15C, size +0x164; node +0x10 key, +0x14 value). In the `space` fixture's galaxy it held
  2121 empires: 2119 NPC empires with **one** star each (their home star, tech level 5,
  $100 000), the player's, and the Grox (800021C9, 2401 stars, ~320 units away at the centre). The
  nearest NPC empires were 5.4 and 5.9 units from home (neighbouring stars are ~0.5-1 apart).
  `cEmpire` +0x84 political id, +0x88 stars, +0xB0 home StarID, +0xD0 money.
  **`cStarManager::GetEmpireForStar` 0xBB14B0 creates an empire** for a star without one
  (new pol 0x80000000 | counter +0x1D4, SetEmpireID): only call it for stars with an empire id.
* **Contacts**: `cPlayer` = `cGameNounManager::Get()` +0x74 (getter 0xF67D40); +0x11D8..+0x11DC
  is a vector of `{u32 pol, u32 flags}` sorted by pol (lookup 0xD013B0). Getters 0xC7A840 (bit 0),
  **0xC7A890 `PlayerContactedEmpire(pol)` (bit 1)**, 0xC7A8F0 (bit 2, "EmpireIsAwareOfPlayer"),
  0xC7A950 (bit 3), ...; setters 0xC7BCE0 (bit 0), 0xC7BD00 (bit 1), 0xC7BD20 (bit 2),
  0xC7BD40 / 0xC7BD70 / 0xC7BDA0 (bits 3 / 4 / 5 with a bool). The player's own entry has 0x26.
  `cEmpire` 0xC30A50 = contacted by the player?, **0xC30A70 = SetContactedByPlayer** (bits 1 and
  2). The game's first contact (message 0x3AC86B5, handler at 0xFE3233) calls 0xC30A70, then
  0xC30AF0(0), counts a statistic and applies relationship event 0x5B6CF09 (scale 1.0) between
  the empire and the player. `coop.space empire contact <StarID>` does the same without the
  comm screen; the flags survive save and load.
* **A colony by record** (5.3 "receiver elsewhere") works: `SetTechLevel(rec, 5)` 0xC70850,
  `FillPlanetDataForTechLevel(rec, 5)` 0xB97040 (a cCivData with pol = star empire id and one or
  two cCityData), `cEmpire::AddPlanet(rec)` 0xC34FB0 (SpacePlayerData +0x20 colonies grows by
  one); for a star of no empire first `AddStarOwnership`, star +0x54 = player pol, +0x4C = 5,
  +0x5C |= 0x100. The colony shows in the system view (`C<PlanetID>` in `coop.targets all`), on a
  visit the planet has a generated colony (several cities and a spice geyser), and it survives a
  save and a load. `coop.space empire colony <PlanetID> [spice]`. Stored spice (`cCityData` +0x1C,
  float) set higher is clamped at the next load (one city: 5, two cities: 10).

## 10. Co-op contracts (feature 7) (✔ runtime, lane 3, GOG 2016, 2026-10-23; `space_contracts.cpp`)

### 10.1 Star records: name, type, planets
* `cStarRecord` **+0x60 `mName`** (eastl::string16: +0x60 begin, +0x64 end, UTF-16) ✔ runtime: the
  fixture's home star 0x460035 reads "Fibucius", its neighbours "Argis-2", "Gerbus", "Aspytory" (the
  names the galaxy view shows). `cPlanetRecord` +0x18 `mName` (string16, ✔ "Madas", the fixture's
  homeworld), +0x184 PlanetID, +0x194 tech level (5 on the homeworld). +0x48 `StarType` (ModAPI: 1 galactic core, 2 black hole, 3
  proto-planetary disk, 4.. real stars), +0xAC planet count (byte), +0x84 `vector<cPlanetRecord*>`
  (ModAPI layout, not needed so far). Ids from the network: `spacecoop::star_record` (the table
  lookup; `GetStarRecord` faults on an id that is not a star).
* `cEmpire` **+0x88** = `vector<cStarRecord*>` of the empire's stars: `GetStars` is `lea eax,[ecx+0x88];
  ret` at 0x00C30A10 (GOG 2016) and 0x00C30A30 (GOG 2024) ✔ objdump of both exes. The mod reads the
  field directly (no symbol).
* Neighbour stars: the sector table of §9.1 (`cStarManager` +0xC8), sorted by the distance of +0x3C.
  Neighbours were 0.3 to 1 galaxy units away; `TravelToStarSystem` (§7.3, `coop.space jumpto`)
  reaches any of them without the interstellar drive and without money.

### 10.2 The armada: the game's own raids (✔ runtime, GOG 2016, lane 3)
* **Raid on demand**: `SporeCoop::Space_StartRaid` = **0x0100E620** (the `raid -start N` cheat routine,
  caller 0x102527E; the same address and body in GOG 2024 ✔ objdump): thiscall, `this` not used,
  `(int unused, cPlanetRecord* colony, int numBombers)`, `ret 0xC`, returns bool. Body: mission
  manager 0xFEB880, `CreateMission(0xA4B0A2DF, colony, owner of the star, 0)` 0xFEC420, Cast
  0x3960C0A, SetAttackerEmpire(0) 0xC5B520, SetTargetPlanet 0xC472C0, SetNumBombers 0xC5B540, Accept
  0xC486F0. On the homeworld with the player there: `numBombers` bombers (type 4, 250 HP) and 4
  raiders (type 2, 50 HP) per bomber spawn at once, far from the ship, and attack the colony; the
  colony's turrets alone shot down 4 + 16 of them in ~25 s; the mission ends with state 5 (defended,
  spacecoop pays its +2000 with a partner there). Each ship's `+0x800` is the raid mission (id +0x78
  = 0xA4B0A2DF, state +0x84, target cPlanet +0x1E8 -> record +0x13C -> PlanetID +0x184).
* A raid needs a planet of the raided empire: the armada targets a colony of the host (record
  +0x194 == 5, the homeworld counts). The guests' colonies are not in the host's save.
* What did not work (✔ runtime, so nobody tries again):
  * `SpawnUFO(8 /*AmbushPirate*/, &pol 0xFFFFFFFF, key)` pirates do not fight: in the system view
    they stand still, on a planet they fly straight up and away and vanish after ~30 s (also with
    `coop.fleet spawn 8`, on the homeworld of the new fixture; docs 9.4's "type 8 attacks anywhere"
    did not hold there). Not changed by `cSimulatorSpaceGame::AddNPCUFO` **0x010098E0** (thiscall(sg,
    ufo) `ret 4`: push_back into the NPC UFO vector +0x78 with AddRef; the ambush spawner 0xFF8BC8
    calls it), by `ufo+0x7B0` = a star record (the ambush spawner writes one there), by the
    combatant's "attacked by" vt +0x1C **0xC37AE0** (thiscall(combatant, attacker combatant) `ret 4`,
    stores the attacker UFO at combatant +0x208 = ufo +0x710 with AddRef), nor by writing the pending
    target (combatant +0x48 = ufo +0x550) and mDestination every 0.3 s.
  * SpawnUFO's ships are not freed by a context switch: they came along from the system view to a
    planet (not in the NPC list), so the mod would have to remove them itself.
  * **Null model key**: SpawnUFO then takes the default key {0xCB89C3D6, 0x476A98C7, [0x15B8504]}
    (0x102AD33..0x102AD56) and every such ship, and every guest mirror of it, costs one caught access
    violation at 0x00E98DD0 (`cPlanetGfx_Create+0x8F0` by the nearest symbol, data 0x4). The game's
    pirate model: a raid without an attacker empire copies its UFO key from **`(*(cGameNounManager +
    0x74)) + 0x1280`** (0xC5C8B3: 0xF67D40 = `mov eax,[ecx+0x74]; ret`, 0xC758F0 = `lea eax,[ecx+0x1280];
    ret`; GOG 2024 0xC5C8F3 / 0xF67D40 / 0xC75910, the same fields); an empire's ships take
    `cEmpire` 0xC327F0 (the cached key at empire +0xB8), as the ambush spawner 0xFF8B89 does.
  * With the pirate key a Teleport (loco vt +0x44) right after SpawnUFO did not hold in the system
    view (the ship stayed at the spawn spot (0, 0, 700)); writing mNextPosition +0x718 and
    mDestination +0x750 too made it hold.
* The waves (space_contracts.cpp): `crew + wave - 1` bombers (two players: 2 bombers + 8 raiders,
  then 3 + 12), started when the host and another member of the crew are on the colony for 3 s,
  10 s between the waves. Each raid ship gets double max HP / HP on first sight (the guests' mirrors
  show the host's HP). The wave's outcome is the raid's own end state, seen by spacecoop's
  `cMission::SetState` hook (`spacecoop::set_raid_listener`): 5 = won, 6 = the pirates won (the
  contract fails). Ships killed by one big hit leave the UFO list before a state 2 is seen, so ship
  counting cannot tell destroyed from flown off. If the host leaves the planet during a wave, the
  game runs the raid on off-screen; the mod starts the wave again when the crew is back.
* Captions in the test: landing on the planet shows tutorial captions that wait for OK ("Something
  is showing up on the ship's radar...", "You have discovered a wild planet..."), and the defended
  raid gives badge points: the panel "2 badge points" + OK takes the mouse, the co-op window's
  buttons get no clicks until it is closed (Enter).

### 10.3 Rewards
* Money: `cEmpire::AddMoney` on the host only (shared budget, shared.cpp gives the total to every
  guest within a second ✔ runtime: 100 000 -> 115 000 -> 140 000 on both games); in rivals mode
  every member of the crew adds it locally.
* Tools: `cPlayerInventory::AddItemByKey` with {FNV-1 of the file name, type, group of a tool in the
  inventory} (§9.3), on every member of the crew; `HasTool` (vt +0x74) after it is true ✔ runtime.
  File names in `spacetools~` (0x30608F0B), hashes checked against the index of the game's packages
  (Spore_Game / EP1 .package): laserlevel1..3 0x6DB01899.., pulselevel1..3 0x7B76E38F / 0x7B76E38C /
  0x7B76E38D, protonmissilelevel1..3 0xFC220278 / 0xFC22027B / 0xFC22027A, antimattermissile
  0xF06A8152, shield 0x4542380A, cloak 0x44808DE7, atmospheregenerator 0x931426A0, gravitationwave
  0xA43B6F38, monolith 0x14A7D231, allylaser1..3 0x47E65D39.., allymissile1..3 0x0068DF06 /
  0x0068DF05 / 0x0068DF04 (378 resources in the group; the other names are not known).

## 11. Rivals mode: players as rival empires, PvP (✔ runtime, lane 6, GOG 2016, 2026-10-23; `space_rivalry.cpp`, `coop_space_rivalry.py`)

### 11.1 Why a partner's ship cannot be hurt, and how war changes that (✔)
* A partner's ship is a Defender puppet (UfoType 6) spawned with **our own** political id
  (`modes.cpp` space_spawn: `SpawnUFO(6, &GetPlayerEmpireID(), model)`). The game's weapons never hurt
  their own empire: the projectile explosion 0x00CBBEF0 compares the attacker's political id (its
  local at esp+0x10, from the owner's combatant vt+0x10) with `target->GetPoliticalID()` (combatant
  vt+0x10 = 0xC69020: `mov eax,[ecx-0x508]; jmp [eax+0x4C]` = cGameData vt+0x4C 0x5AADB0 `mov eax,
  [ecx+0x30]`) at 0xCBC198..0xCBC1AC and skips equal ids (unless the tool has kFlagDamagesFriendlies
  or the attacker's id is -1); TakeDamage itself returns on `attackerPol == own pol` (§2.1 step 4).
* **The political id is just `cGameData+0x30`**: `SetPoliticalID` (vt+0x48) 0x00804880 is `mov eax,
  [esp+4]; mov [ecx+0x30],eax; ret 4`. Writing it on a live UFO works at once.
* GOG 2024 (dc04aee5, static check by byte pattern): the same friendly-fire test sits at 0x00CBC1EC
  (`cmp ebx,-1; je; mov edx,[edi]; mov eax,[edx+0x10]; call eax; cmp ebx,eax`) and SetPoliticalID is
  the same store at 0x00804910, so +0x30 is the political id there too (not run on that build).
* The puppet of a player we are at war with gets political id **-1** (0xFFFFFFFF, "no empire", like
  the pirates of `coop.fleet spawn`): the laser (palette "combat", key 1, a click on the ship) then
  hits it, TakeDamage 0xC3CEA0 is called on it with `type 1`, attacker = our UFO's combatant, about
  1 damage per hit and 3 hits per 0.7 s with the starting laser (guest ship 1500 HP). The puppet stays
  invincible (+0x588), so the game itself does nothing; squadron's TakeDamage hook sends the hit to the
  puppet's owner.
* Political ids of the player empire are the same in both games of the session (the same galaxy:
  0x800021CA on host and guest in the `space` fixture), which partly answers §7.8.

### 11.2 Applying a PvP hit on the victim's game (✔)
* The owner calls the hooked TakeDamage on its own ship: `thiscall(ufo+0x508, dmg, 0xFFFFFFFF, type,
  dir, puppetOfShooter+0x508)`. The hook runs the rescue filter first (spacecoop.cpp: a partner at
  war never counts as a helper, so an enemy's lethal hit is a real death), then the game: HP goes
  down; a lethal hit plays the native death caption ("...cloning technology..."), OK respawns the
  ship at the home colony (§7.2.1). `cSimulatorUniverse 0x100E580(attacker)` only stores the attacker
  pointer (+0x110) and a constant (+0x114).
* Not applied: the attacker side's damage-boost tool multiplier (inside the base TakeDamage of the
  shooter's game, which is not called for the puppet).

### 11.3 Money (✔)
* `cEmpire::mEmpireMoney` +0xD0 of `GetPlayerEmpire()`, changed with `cEmpire::AddMoney` (clamps to
  0..99 999 999). shared.cpp pauses the Space money (resource id 3) while `spaceext::rivals()`:
  no totals, no guest changes, the guest's unsent change is dropped from the queue (it stays in the
  guest's own money).
* A guest that rejoins reloads the host's save, so its money becomes the save's value: the guest asks
  the host (K_ASK) for its last reported budget (kept by player name) after every world load in rivals
  mode and reports nothing until the answer (K_SET).

## 12. Diplomacy: relations with NPC empires (✔ disassembly of both builds + runtime, lane 4, 2026-10-23; `space_diplomacy.cpp`, test `coop_space_diplomacy.py`)

### 12.1 Where the state lives
* `cRelationshipManager::Get` (0xB3D390 / GOG 2024 0xB3D3C0) is a mode switch; in the Space mode
  (0x1654C05) it is the star manager's manager, in tribe/civ it is `SpacePlayerData+0x0C`.
* **+0x24 `map<pair<pol, pol>, cRelationshipData>`** (EASTL rbtree: root +0x30, size +0x38; node:
  right +0, left +4, parent +8, key +0x10/+0x14, data **+0x18**). The pair is normalized by
  0xD00B50: in Space a pair with the player is stored as **(other, player)**. `0xD01AE0(a, b)`
  returns this map for two empire ids (high bit set, `IsEmpirePol` 0xBA6780 = `pol >> 31`) and a
  per-planet map (mgr +0x9C) on a planet when one side is not an empire.
* `cRelationshipData`: +0x00 cached value, **+0x04 flags (bit 0 war, bit 1 alliance)** (IsAtWar
  0xD01F50/0xD01F80 `flags & 1`, IsAllied 0xD01FE0/0xD02020 `flags >> 1 & 1`), **+0x08
  `map<eventId, float>`** (root +0x14 of the record, node key +0x10, value +0x14). The relation
  (CalculateRelationship 0xD00940, clamped) is the sum of the event values.
* **Every NPC empire has a record with the player from the start** (2120 empires and 2120 records
  in the new-game fixture), with no events. A record with no events is not a contact.
* War / alliance also live in `cEmpire` enemies +0x5C / allies +0x70 (AddEnemy 0xC34730, AddAlly
  0xC347C0, remove ally 0xC32970), kept by the four state functions below.
* **Contact** has two levels in the `cPlayer` flags of §9.6 (`cGameNounManager::Get()+0x74`
  **+0x11D8..+0x11DC**, sorted `{u32 pol, u32 flags}`): **0x20 = met** (0xC7AA10 / 0xC7AA30, set
  0xC7BDA0 / 0xC7BDC0 `(pol, bool)` by MakeContact below, on arriving at the empire's star) and
  **0x02 = contacted** (PlayerContactedEmpire 0xC7A890, set with 0x04 by
  `cEmpire_SetContactedByPlayer` 0xC30A70 / 0xC30A90 from the first-contact talk, §9.6). In the
  `space_empire` fixture the two contacted empires have 0x02 (and 0x20).

### 12.2 Functions (both builds, overrides files)
| function | GOG 2016 / GOG 2024 | notes |
|---|---|---|
| `ApplyRelationship(polA, polB_cause, eventId, scale)` | 0xD06280 / 0xD06280 | thiscall `ret 0x10`, float ST0; = 0xD01AE0 + ApplyEvent |
| **ApplyEvent** `(map, polA, polB, eventId, scale)` | 0xD05DD0 / 0xD05DD0 | `ret 0x14`; the core of every event (also DeclareWar's and the FoughtEnemy cascade 0xD062B0's); creates the record (0xD05770), adds the tuning value (0xD01720, `space_npc_relationship_effects` 0x568DE14 per archetype) into the event map, erases it when ~0 |
| DeclareWar / DeclareAlliance / DeclarePeace / BreakAlliance `(cEmpire* e1, cEmpire* e2 = 0: player)` | 0xD065E0, 0xD06960, 0xD03920, 0xD01E60 / 0xD065E0, 0xD06960, 0xD03920, 0xD01E70 | `ret 8`; flags in both orders of the pair (only if the record exists), cEmpire vectors; DeclareWar with e2 != player adds StartedWar 0x5F8A1AD, DeclareAlliance calls DeclarePeace first |
| ResetRelationship(a, b) | 0xD05870 / 0xD05870 | `ret 8`: creates the record if missing, clears its events (flags kept) |
| map<u32,float>::operator[] | 0xC8C6D0 / 0xC8C6E0 | `ret 4` → float* (used by ApplyEvent on the record's event map) |
| **cEmpire_MakeContact(int)** | 0xC32430 / 0xC32450 | thiscall(empire) `ret 4`: first contact: returns if met, else sets flag 0x20 and applies the personality events 0x5B6FCC9 / 0x5B6FCD4 (+ archetype, super power, Grox ones); called on arriving at the empire's star (0xC7A234), landing on its planet (0xC75660), by the universe sim (0x1014A59) |
| cEmpire_SetContactedByPlayer() | 0xC30A70 / 0xC30A90 | thiscall plain ret; flags 0x02 and 0x04; one caller, the first-contact message handler 0xFE3233 (which then applies 0x5B6CF09 by ApplyRelationship) |
| cStarManager::GetEmpire(pol) | 0xBA94A0 / 0xBA94C0 | `ret 4`; `map<pol, cEmpire*>` at star manager +0x150 (node value +0x14); cEmpire pol +0x84, name string16 +0x3C, home StarID +0xB0 |

Event ids (ModAPI `RelationshipEvents`) found at the call sites of ApplyRelationship: gift (comm
screen) 0x526E51F at 0x102CBC9 (after `AddMoney(-amount)`), break alliance 0x526E521, mission
complete / failed / rejected / aborted 0x526E519 / 51C / 51D / 51E (cMission 0xC46xxx, raids
0xC5BC08), destroy UFO 0x591F833 (0xC3D92D), destroy ally UFO 0x526E542, destroy building 0x526E53C,
trade 0x667AF08 (spice sale 0x1038CF2), cheat good / bad 0x526E5DC / 0x526E5F3. Computed by every
copy on its own: personality 0x5B6FCC9 / 0x5B6FCD4 and archetype 0x5FF85B2..B4 (MakeContact),
super power 0x601DF2A, allied with Grox 0x68B2938, embassy 0x580E23B, the empire AI's be nice /
be nasty 0x577909A / B (0xFE9xxx), avoided contact 0x5B942D0. CommunicatedMean 0x5F62736 applied
by hand changed the relation once but left no event in the map (✔ runtime).

### 12.3 Findings at runtime (lane 4, GOG 2016, new-game fixture `space`)
* **Political ids are identical in both copies**: the player 0x800021CA and the 2120 NPC empires
  (same ids and home stars) on host and guest, because the guest loads the host's save. The empires
  exist from the start of the Space game, so empires contacted after the join have the same ids
  too (checked for two contacts made after the join). ? Empires born later (an uplifted civilization, a colony split)
  would take `NextPoliticalID` 0xBA6760 on each copy and could differ: not seen.
* **Empire names and species are chosen per copy**: until contact every NPC empire is named
  "unknown"; after the contact each copy picks its own (the same empire was "Chitis Empire" on the
  guest, "Mustachio Empire" on the host): the species comes from each player's own creations.
  Notices therefore show both names: "Alice formed an alliance with Kirgle Empire (Alice: Judge
  Empire)".
* Arriving at an NPC empire's home star (`coop.space jumpto <home StarID>`) is enough for the first
  contact (MakeContact from the star visit); a badge cinematic may block the jump first (Enter).
* The game's debug cheats (`space -addAllies`, `ari -war`, `raid ...`) are not registered in the
  retail build (`cheat` returns false); `moreMoney` is.

### 12.4 Recipe: shared diplomacy (implemented)
Hook ApplyEvent, the four state functions, MakeContact and SetContactedByPlayer. A call that is not a replay
(`g_applying`) and not nested in another hooked call (`g_depth`) and pairs the player with an NPC
empire is sent: an event as `{npc, player first, id, scale}` (not the computed ones above), a state
change only when the flags really changed, a contact (level met or talk) when its flag went on. The partner replays
through ApplyRelationship / the state function / MakeContact with its own player. The host sends
its table (records with events or a state, plus the met flag) every 20 s and in answer to a guest's
request (on entering Space and the "Resync" button); a guest sets war/alliance through the state
functions, then, if the events differ, `ResetRelationship` + operator[] for each of the host's
events, and clears its own records the host does not have. A periodic table does not touch an
empire the guest itself changed in the last 8 s; an answer to a request does (the host handles the
request after the guest's earlier messages).

### 12.5 The game ends an alliance below a relation of 3 (✔ Ghidra both builds + runtime lane 2, 2026-10-24, branch fix/gog2024-tests)
* `FUN_01013370(cEmpire*)` (same address in both builds; called per empire from 0x1013650, the
  periodic pass over the empires with a relation to the player) reads
  `CalculateRelationship(npc, player)`; if allied (IsAllied) and the relation is **below the tuning
  value at +0x54 = 3.0**, it shows event 0x4CA76FBD and calls **BreakAlliance** (posts 0x43F2585);
  below +0x50 = 7.0 (and falling) it only warns (event 0x2194609D). The tuning object is the
  address `FUN_010407d0` returns: 0x15B9450 (GOG 2016, read at runtime: +0x40 1.0, +0x44 100, +0x48
  150, +0x50 7.0, +0x54 3.0, +0x58 3.0) / 0x15B8450 (GOG 2024, the same values at runtime, lane 9). Then war and peace are decided the
  same way (DeclareWar below FUN_00cbcc70's value, DeclarePeace above FUN_00b7e1f0's).
* So an alliance with a relation under 3 is not stable in any copy: `coop_space_diplomacy.py` made
  one gift (rel -0.69) and an alliance (event 0x526E524 +1, rel 2.44); a minute later one copy's pass
  broke it and the shared hooks broke it in the other (the "after the rejoin the guest is still
  allied" failure on lane 9, GOG 2024, and on lane 2, GOG 2016). The mod was right to share it. The
  test now gives a gift worth 3. Each DeclareAlliance adds 0x526E524 (+1.0 in the event map).

## 13. Galaxy map, roster, colonies of partners (✔ runtime, `space_map.cpp`, lane 2 GOG 2016, 2026-10-23)

Found while writing feature #1/#2 of 0.7 (partners and their colonies on the galaxy map) and the
roster every Space feature reads (`mods/coop/space_map.h`, test `coop_space_map.py`).

### 13.1 The own empire, read from memory (✔ runtime, ModAPI layout confirmed)
* `cEmpire` (GetPlayerEmpire 0x10211B0): cIdentityColorable at +0x0C (mIDColorID +0x10, cached
  colour ColorRGB floats **+0x30** (the space fixture: 0.69 0.35 0.48 = FFB1587B)), **mEmpireName**
  string16 **+0x3C** ("Fishtistic Empire"), mPoliticalID +0x84, mStars vector<cStarRecord*> +0x88,
  mHomeStar +0xB0 (StarID), mHomePlanet +0xB4 (PlanetID), money +0xD0.
* `cStarRecord`: position +0x3C, mEmpireID +0x54, **mName string16 +0x60**, StarID +0x70,
  **mPlanets vector<cPlanetRecord*> +0x84** (empty for a star whose system was never generated).
* `cPlanetRecord`: **mName string16 +0x18**, type +0x28 (1 rock/T0, 2-4 terrestrial, 5 the home
  planet in the fixture ~), scores +0xB0/+0xB4/+0xB8, **mCommodityNodes +0xE4** (spice geysers; 0 on
  every planet of the fixture but the home planet, 13 there), mCivData +0x15C (cCivData pol +0x14,
  mCities vector +0x3C), PlanetID +0x184, tech level +0x194 (5 = empire colony), spice key +0x198.
* The colonies of the own empire: every planet of `mStars` with tech level 5 and a cCivData of the
  player's political id (`SpacePlayerData+0x20` holds the same as cPlanet*, the records need no
  loaded planet).
* **Spice keys** `{FNV-1("spiceN"), 0x00B1B104 prop, 0x034D97FA SpaceTrading}`: 0x1CA01562 spice1 Red,
  0x1CA01561 spice2 Blue, 0x1CA01560 spice3 Yellow, 0x1CA01567 spice4 Green, 0x1CA01566 spice5 Pink,
  0x1CA01565 spice6 Purple (the prop files' texts "Red Spice" ..., Spore_Game.package and
  PatchData.package; no spice7+).
* **Star names are not stable:** the names of stars nobody named are made up when the galaxy loads:
  star 4587540 was "Indentia", "Tatiar", "Ipheb" in three loads of the same save; two players see
  different names for the same star. The roster carries the owner's names (Colony::star_name).
* **One empire:** a guest plays the host's save, so at the start both players have the same empire
  (same political id, home, colonies, colour). A colony founded later exists only in the founder's
  copy; a rejoining guest loads the host's world again and its own colonies are gone
  (`own_colony()` in space_map.h: the partner's colonies that are not mine).

### 13.2 The galaxy view on the screen (✔ runtime)
* `SkHost::world_to_screen` with the star record's position +0x3C gives the star's pixel in the
  galaxy view exactly (the test compares the drawn tag with the star: equal). It returns 0 also for
  points in front of the camera but outside the view (a star 8 units away at the default zoom), so
  off-screen directions are found by walking the segment from the own ship (on screen) to the target.
* In the galaxy view a partner's `PlayerState.pos` is its ship in galaxy coordinates (the same space
  as the stars; parked at a star it is within 0.15 of the star's position).
* `SpaceTeleportTo(cStarRecord*)` 0x10228C0 (galaxy view only) puts the own ship at the star at once,
  the view stays the galaxy view (✔ runtime: the tag click next to a partner in flight).
* Galaxy flight price `cSimulatorPlayerUFO_TravelCost` **0xFFC390** (thiscall(playerUFO, from, to)
  ret 8 → int; own stars and allies' stars cheaper): **0 for every star** in this game (the fixture,
  6 stars tried), so TravelToStar and SpaceTeleportTo cost nothing; a mod that sets a price would be
  charged by space_map's colony trips too.
* Hiding: `cCommManager::IsCommScreenActive` 0xAE92E0 (thiscall(`cCommManager::Get` 0xB3D570), bool)
  for comm screens; `cCinematicManager+0x2C` for cinematics; coop.cpp already skips the world labels
  under the pause menu (`menu_up`) and the co-op window. (A native mark, the star's own ownership
  ring, would need a fake owner in `cStarRecord+0x54`: that is feature #4's allied empire, not this
  one's; the map draws overlay text: a dotted ring of 10 `•` at 14 px around a colony star and a
  `▼ Name` tag 36 px above the partner's star.)

### 13.3 The colony tool (✔ runtime)
* Tool key `{0x733B280C (FNV-1 "placecolony"), 0, 0}` (`coop.space tool add placecolony`), the
  "Colony Incredi-Pak" in the colony palette (tab W-306, row 2 slot 1).
* Aiming refuses: "Can't use in this system" (star 4587540 of the fixture, empire FFFFFFFF, reason ?)
  and "Colonies must be placed near spice" (Vulpica: no commodity nodes) with red placement rings.
* `cPlaceColonyToolStrategy::OnHit` **0x105B930** (thiscall, `this` unused, (cSpaceToolData* tool,
  Vector3* pos, int hitType, int) ret 0x10) is the tool's effect without the aiming check: charge,
  ground clear, the delayed drop (callback 0x1058C60 → CreateColony). The drop's caption waits for
  OK; after it the planet has tech level 5 and 1 city (~14 s in the test). `coop.space map colonize`
  fires it at the ground under the ship: `cPlanetModel::GetHeightAt` 0xB7F040 (thiscall(model
  `cPlanetModel::Get` 0xB3D420, Vector3* dir) ret 4 → float: the terrain's distance from the planet
  centre; planet coordinates are centred on the planet).
* **A colony at the planet's centre faults in a loop** (0xC0000005 x4559 at 0xB7ED00 =
  GetGravity+0x7A0, calls 0xFF90A2 CreateColony / 0x1058CE6 the drop callback; the guest froze).
  The terrain cursor object (noun 0x18C40BC) sits at 0,0,0 while the mouse is not over the ground,
  and the planet's animals (0x18EB45E) read 0,0,0 through cSpatialObject in Space: neither gives a
  ground point.
* SpaceToolHit (ModAPI SimulatorEnums): 0 combatant, 1 ground, 2 water, 3 air (the hitType of the
  OnHit functions of §7.6 and 7.8).

### 13.4 The roster on the wire (`space_map.cpp`)
* MSG_SPACE kind 10 `K_ROSTER`: u32 version, u8 part, u8 parts; part 0 starts with the head (home
  star, home planet, place, galaxy position, empire name, star name, colour, political id, money),
  every part then has u8 n colonies (PlanetID, planet name, star name, spice key, spice name, cities,
  flags). Parts are cut at 1000 bytes (an empire of 250 colonies fits in ~20 parts). A roster is
  taken when all parts of one version arrived.
* Kind 11 `K_ROSTER_REQ`: a player who (re)joined or entered Space asks everybody for theirs.
* Sent on a change (read every second; the ship's galaxy position and the money do not count as a
  change), every 5 s anyway, and when a new player is in the session. Rosters of players who left
  are dropped (the session's player list).

## 14. Tool gifts and spice trade (`space_trade.cpp`, Ghidra both builds + offline props, 2026-10-23)

### 14.1 Tools in the inventory (✔ decompile; ~ runtime marked)
* `cSpaceToolData` **is** a `cSpaceInventoryItem` (first base, size 0x2A0, ModAPI layout holds):
  the item pointer of `GetItem` / `GetTool` (vt+0x68) is the tool; the safe cast is the
  ISimulatorSerializable sub-object at +0x0C, vt+0x0C `Cast(0x707459F0)`. Item vt+0x18 key
  (`&item+0x5C`, tools `{instance, 0, 0}`, spice too), **vt+0x28 = the localized name**
  (`LocalizedString(+0x34)::GetText`, char16_t*, 0xC870F0), vt+0x2C the detail text (+0x48).
* `cToolManager::LoadTool` 0x104E350 (both builds): new tool, `+0x18` price = prop 0xF0609ECE,
  `+0x7C` charges = prop **0xF0609ED9 (initial charges)**; max charges +0x1A0 come from prop
  0x02B24D49 (99 for every consumable), "uses ammo" (flag 0x20 of +0x174) from prop 0xF0609ED3.
* Base TakeItem 0xC87F70 (vt+0x7C under the player's 0xFF40B0): a tool with "uses ammo" and a
  count other than -1 is **split**: `ConsumeAmmo(count)` on the tool (only if it has that many,
  else nothing happens but it still returns true), `AddAmmo(count)` on `*out` if any; the player
  wrapper then posts 0x635AE7E (item changed) / 0x5E793AD (removed) and **0x57F3749** (the
  palettes refresh). AddItem 0xFF4780 merges a tool into the same tool with AddAmmo (clamped) and
  refuses (returns 0) a tool whose prerequisite tool key (0x104BE90) the inventory lacks: an
  upgrade replaces its older version (item position copied, old one removed).
* AddAmmo 0x104CBE0 clamps at +0x1A0 and does nothing at or above the max; ConsumeAmmo 0x104CC10
  does not clamp. Same addresses and bytes in the GOG 2024 build.
* The 363 tool props (`spacetools~` 0x30608F0B in PatchData.package / Spore_Game.package, binary
  props: big-endian header, string16 values little-endian, keys 16 bytes) have the internal name in
  prop 0x00B2CCCA. The 37 with charges ("uses ammo"): Antimatter Bomb 144DF50A, Planet Buster Bomb
  05475298, Genesis Device 72E076A7, terraforming Asteroid BBE8451A, Ice Comet A1C9D86E, Atmosphere
  Freezer 07ADE670, Atmosphere Generator 931426A0, Drought Generator 04A8669D, Ice Storm 138722CD,
  Meteor Shower A86778EC, Volcano 4FC5AB9D, colony and city tools Place Colony 733B280C, Monolith
  14A7D231, Bio Protector F55D419A, Bio Stabilizer B7D22F27, Happiness Booster 4A1E2E7B, Loyalty
  Booster 44B420E4, Spice Storage B4150FEB, Uber Turret E4EC3F34, Fireworks F4ED3F95; and
  Galactic Adventures / NPC / archetype ones (Create/Edit Creature, Energy/Repair Potion, Epicize,
  Eradicate, AOE Repair, Defense Missile, Place Embassy, Zoo Planet, Global Happiness, Planet Scan).
* **Giftable** (space_trade.cpp `gift_denied`): every ammo tool except the second group (adventure
  captain tools, NPC ship weapons, archetype abilities that recharge by themselves and belong to
  one play style). Tools without charges (weapons, drives, scan, abduct, sensors) are permanent
  unlocks and rank rewards: giving one would strip the giver and skip the partner's progression.
* Gift recipe: giver `i = IndexOf(2, key)` (vt+0x64), `TakeItem(i, &null, n)`; receiver with the
  tool: `AddAmmo(n)` (kept = after - before), else `AddItemByKey(key)` (the "new tool" event, the
  tool comes with its initial charges) then set exactly n with ConsumeAmmo/AddAmmo; post
  0x57F3749 through `IMessageManager` vt+0x18. What is not kept goes back to the giver.

### 14.2 Spice prices (✔ decompile both builds)
* `cSpaceTrading` (`Get` 0xB3D4A0 / 2024 0xB3D4D0): +0x20 `mSpices` (vector<ResourceKey>, 6
  spices, keys `{1CA01560..1CA01567, 0, 0}`), +0x34 every `spacetrading~` key, +0x48 NPC stores.
  A commodity's `spaceTradingType` (prop 0x34F1A4F) is 0x082AF541 for spice.
* Value of one unit = spacetrading~ prop **0x34F1A4A** (float: red 1CA01560 4500, 1CA01561 5230,
  1CA01562 3375, 1CA01565 14625, 1CA01566 11242, 1CA01567 10125) x the difficulty multiplier
  `tuning->GetFloat(0x1C2E590D)` with `tuning = [cGameNounManager+0x74]` (0xC75DB0, 2024 0xC75DD0:
  array prop [+0x11F4] indexed by the difficulty [+0x1248]).
* NPC store (GenerateNPCStore 0x103E8F0): a new store (0x103CD10) picks the 3 spices it wants
  (not the planet's own) at value x one of {0.6, 0.75, 0.85, 1.0, 1.2, 1.4, 1.65, 2.0, 2.5, 3.0}
  (cNPCStore +0x60 keys, +0x9C prices); what it pays for the player's spice (0x103D9C0, list
  +0x88): a wanted spice at that price, any other spice at **5% of the value** (0x1487954); it sells
  its planet's own spice (0x103E6F0) at the value (0 on the player's own planets). Limit: the store
  stops buying after `spiceBought` (+0x30) reaches a tuning value (0x102FDF0).
* So "twice the market value" (space_trade.cpp default sale) beats 8 of the 10 random store
  factors and every unwanted-spice price; in rivals mode the offer is 1.5x.

### 14.3 Trade between players (design, ✔ two-game test `coop_space_trade.py`)
* Spice cannot go into a colony's own storage (`cCityData` +0x1C holds the planet's own spice
  type only), so a partner colony's spice lands in the partner's **cargo hold** (a trading object,
  stacks or takes a free slot). A colony does not buy the spice its planet makes.
* Default mode (one shared budget): the seller's game adds n x price (shared.cpp carries the
  change to everybody): an export bonus paid by the galaxy, zero-sum otherwise. A colony buys at
  most 30 units per 10 minutes (against selling the same spice back and forth).
* Rivals mode (`spaceext::rivals()`): the seller's spice is held back, the partner's page shows the
  offer (Accept / Decline, declined by itself after 2 minutes), the partner pays from its own
  budget and gets the spice, then the seller is paid; a decline, no money or no room returns it.
* The receiver of a gift / sale / offer always decides and answers; the sender gives back what it
  held when the answer is "no", when the partner leaves before answering, or when its own session
  ends (then the partner may have got it too: a known edge).

## 15. A partner's colonies as an allied empire (`space_allies.cpp`, ✔ runtime, lane 9 GOG 2024, 2026-10-23)

How a planet of my galaxy is made to belong to another (made up) empire, and how to undo it so that
no save keeps it. GOG 2016 addresses (decompile with tools/ghidra/q.sh); the GOG 2024 ones are in
`overrides_dc04aee5.sym`.

### 15.1 Empires and political ids (✔)
* `cStarManager` +0x150 = `eastl::map<uint32 pol, intrusive_ptr<cEmpire>>` (find 0xE5C7A0, header
  +0x154; `GetEmpire(pol)` 0xBA94A0), +0x12C = map pol -> home `cStarRecord` (same map type),
  +0x1D4 = the political id counter (`NextPoliticalID(bool high)` 0xBA6760: `[+0x1D4]++`, | 0x80000000
  with high; empires and the player use high = 1), +0x1D8 = the player's pol.
* **The game makes an empire lazily** in `GetEmpireForStar(star)` 0xBB14B0: a star with `+0x54 == -1`
  gets `NextPoliticalID | 0x80000000`; when the map has no empire for that pol: home star map
  (0xBAF7A0), `CreateEmpire(pol)` 0xBAF220 (new cEmpire 0x158, ctor 0xC34970, +0x84 = pol, into the
  map), `cEmpire_Init(pol, isPlayer)` 0xC35AE0 (isPlayer = home star flags & 3: player-owned home),
  `AddStarOwnership(star)`, `SetHomeStar(star)` 0xC30D50, money from props. A civilization planet
  that grows to space (0x100A000, case tech 4 -> 5) uses exactly this plus `SetContacted` 0xC30AF0,
  `SetSpeciesProfile`, `AddPlanet` 0xC34FB0, `SetHomePlanet` 0xC31800 and a relationship event.
* cEmpire fields: +0x10 colour id (0x53DBCF3 + 0..11 = the 12 palette colours, returned at once by
  `UpdateAndGetColor` 0xC32E10; 0x53DBCF1 = the player's species colour, 0x53DBCF2 unset), +0x30 RGB
  floats, +0x3C name (eastl::string16, ctor sets u"unknown"; `SetSpeciesProfile` 0xC337D0 rewrites it
  from the species name via `cIdentityColorable::AssignNames`), +0x50 flags (0x10 owns stars, 0x40|0x04
  player), +0x54/+0x58 archetype, +0x5C enemies vector (add 0xC34730, remove 0xC328E0), +0x70 allies
  vector (add 0xC347C0, remove 0xC32970; `IsAllyOf` 0xC31D30), +0x84 pol, +0x88 stars, +0xB0 home
  StarID, +0xB4 home PlanetID, +0xD0 money, +0x104 controller (NPC: 0x28-byte object 0xEAB3E0(3),
  grox 4).
* `cEmpire::Destroy` 0xC34460 is loud (event log 0x88426556 "empire destroyed", message 0x4B33711,
  every star released): not for undoing. Quiet removal: erase the pol from the map +0x150
  (`MapUintPtr_Erase` 0xBAA280 = map<uint32, intrusive_ptr>::erase(&key)) and the home star map
  (0xBAF7A0(pol, null)); the mod keeps its own reference and puts the same object back on the next
  apply (`MapUintPtr_At` 0xDD85C0 = operator[]), so nothing that still holds it sees it freed.
* NPC empires grow by themselves: 0xFEA3A0 (periodic, for empires near the active star whose
  stars lack flag 0x100 and whose +0x50 bit 0x40 is clear) -> `cEmpireGrowth_Expand(pol)` 0xFE9410
  (colonises or upgrades a star). The mirror is skipped there (hook), or it would leave stars of its
  own behind.

### 15.2 Stars and planets (✔)
* cStarRecord: +0x4C tech level (`SetTechLevel` 0xBB9C10; the max of its planets, 0xC8B760), +0x54
  empire id (0xA16980), +0x5C flags (0xBB9C40: 0x1/0x2 player home / owned, 0x4 home star of an
  empire, 0x8 ?, 0x40 the filtered planet copy at +0x98, 0x100 small colony: 1 city), +0x60 name
  (the names of unnamed stars are made up anew in every game), +0x70 StarID, +0x74 species key
  (12 bytes), +0x84 vector<cPlanetRecord*>, +0xAC planet count.
* **Planet records are resources** {PlanetID, 0x5220CB8, 1} in the save's planet DB
  (`planetRecords.pkp`). The game empties a star's vector +0x84 for systems far away;
  `cStarRecord::GetPlanetRecords` 0xBBA8D0 (-> 0xBBA780) loads them again (from the resource cache:
  the same object while somebody holds a reference). A star never visited has count 0:
  `RequirePlanetsForStar(star, 0)` 0xBB4C60 generates them (same PlanetIDs in every copy).
* **The save writes every cached planet record**: `SaveGame` 0xB28FD0 ends in 0xBB4D10 -> 0xBAC510,
  which takes every cached resource of type 0x5220CB8 and writes it to the planet DB, also those of
  systems the player left long ago. Undoing a change through the star's vector therefore misses
  records the game dropped from it (seen: a mirrored planet stayed a colony in the save while its star
  was restored). The mod holds a reference to each record it changes and restores it by pointer.
* Record-level colony (what a mirror colony is): star `+0x54 = pol` (+ `AddStarOwnership`), then
  `cPlanetRecord_SetTechLevel(rec, 5)` 0xC70850 (cdecl), `FillPlanetDataForTechLevel(rec, 5)`
  0xB97040 (cdecl; -> 0xB96E40: a new cCivData 0x50 with pol = the star's empire and
  `num_cities_in_colony` cCityData 0xC4 of type 0xFD701F6F, pushed with `AddCivData` 0xB8EFA0 to the
  raw-pointer vector +0x15C; flag 0x40 of +0x2C), `cEmpire_AddPlanet(rec)` 0xC34FB0. The cCivData ctor
  0xFF32F0 takes a political id of its own from the counter too.
* Landing there (✔ screenshot `allies_planet.png`): the planet panel shows the empire's name and
  species portrait, the planet has one colony city of that empire (cCity +0x30 = its pol; the 10
  cCityData make one city on a fresh colony), its turrets shoot animals, not an ally's ship. The first
  star I tried (the nearest free one of the fixture) is the tutorial's ruined colony: there the city is
  a scripted ruin.
* A loaded cPlanet (cStarManager +0x50 list) carries the pol in its cGameData (planet+0xD4 vt+0x48
  SetPoliticalID; read at planet+0x104): set with the record, restored with it.

### 15.3 Contact and relationship (✔)
* cPlayer = `cGameNounManager +0x74` (0xF67D40); +0x11D8 = sorted vector map pol -> contact flags
  (operator[] 0xF41940; setters 0xC7BCE0 |1, 0xC7BD00 |2 contacted (`PlayerContactedEmpire`
  0xC7A890 reads it), 0xC7BD20 |4 aware (`EmpireIsAwareOfPlayer` 0xC7A8F0), 0xC7BD40 8, 0xC7BD70 0x10,
  0xC7BDA0 0x20).
* An empire the player has not contacted greets him when he enters its territory: cEmpire 0xC31690
  sets "aware" and, not contacted, starts a first contact comm event (0xAEB330): an envoy ship and
  (the first time in a game) the tutorial caption "Drake's equation was right... a living alien race!".
  That first contact **reset the alliance** ("Your alliance with the Alice's empire has been
  severed."). The mirror is marked contacted + aware (0x6) up front: no envoy, no reset.
* Relationship data: `GetRelationshipMap(polA, polB)` 0xD01AE0 (thiscall on the manager, ret 8: the
  galaxy map relMgr+0x24 or the active planet's), `GetRelationshipData(map, a, b)` 0xD01560 (ret 0xC,
  null when there is none), flags at data+4: bit 0 war, bit 1 ally (`DeclareWar` 0xD065E0 /
  `DeclareAlliance` 0xD06960 set them plus the empires' vectors, and post UI messages: 0x4445D43
  when the player is one side). `ResetRelationship(a, b)` 0xD05870 makes a missing entry (0xD05770).
  The mod writes the flags and the vectors directly. With the alliance the panel shows the happy face
  and "We like new acquaintances +30".
* There is no erase for relationship entries; `cEmpire::Destroy` does not remove them either (the
  game keeps the entries of destroyed empires). The mirror's entry (flags cleared) stays in a save.

### 15.4 The save: never with the mirror (✔)
* kMsgSaveGame 0x1CD20F0 -> handler 0xB29930 posts 0x685DBFA -> after a delay
  `cGamePersistenceManager_SaveGame(name, bool)` 0xB28FD0 (thiscall, ret 8); the quit save 0xB295D0
  calls the same function. Everything (stars 0xBAEE30, planet records 0xBB4D10, the serializer) is
  written inside the call.
* The mod hooks 0xB28FD0: before the original every mirror is undone (planets by pointer, stars, the
  empire out of the maps, contact flags and relationship flags back); 3 s after it the mirror is
  applied again (the same empire object and pol, the same cCivData: the cities keep their state).
* Space saves only off-planet (the handler refuses on a planet with event 0x6251278C), so a mirror
  planet is never the high-LOD planet when it is undone for a save.

### 15.5 Raids on a mirror colony (✔)
* The game's raid code works on any planet: `StartRaidCheat` 0x100E620 (`raid -start`; stdcall-like
  `(unused, cPlanetRecord*, bombers)` ret 0xC, ecx unused) -> CreateMission(0xA4B0A2DF, rec, empire
  owning the star). On a mirror colony in my galaxy with me on the planet: pirate raiders (type 4,
  pol -1) and the colony's own defenders (type 6, pol of the mirror empire) spawn and fight.
* The manager takes a finished raid through 5 or 6 to 1 within one update; won vs lost is told by its
  ships (`ufo+0x800 == mission`): none left alive = won (a failed raid sends them away alive).
* Mission list: `cGameNounManager::GetData(cb1, cb2, cb3, cb4, 0x2AA5ADA)` (the callbacks as pushed by
  `ThereIsEventInPlanet` 0xFEE020), vector at result+4.

## 16. The galactic core (✔ static analysis + runtime, lane 5, GOG 2016, 2026-10-23; feature `space_finale.cpp`)

How the game finds, opens and rewards the core, and what the co-op finale builds on.

### 16.1 The core star
* The core is an ordinary `cStarRecord` of **type 1** (`+0x48`, StarType::GalacticCore) at the
  galaxy centre (0, 0) (✔ runtime: StarID 8519680 = 0x820000, sector 2080 of 4096, index 0; the
  galaxy centre global `0x16DC9F8` (GOG 2024 `0x16DBA18`) is (0, 0, 0)). There is one; find it by a
  scan of the star table `cStarManager +0xC8` (vector of 20-byte sectors = vector<cStarRecord*> +
  8 bytes; all sectors are filled after the load, ~2000 of them non-empty).
* The "approaching the core" zone: `cStarManager +0x1D0` = 100 (radius, 2D distance from the
  centre), `+0x1CC` = 70, `+0x1C8` = 3 (✔ runtime). Inside it the travel range shrinks
  (`0xFFC6A0`: range lerps down to +0x1C8 near the centre) **unless the player has flag
  0x61F1454** (Steve's gift), and the first jump inside plays `SPG_TravelNearCore` with the event
  0x5F776D6 "As you approach the galactic core, it gets harder to plot a course..." (TravelToStar
  0x10022BF). The Grox live around it (squadron.cpp mirrors their ships like any NPC UFO).
* Travel: `cSimulatorPlayerUFO::TravelToStar` has no range check (the range is a UI limit), so
  `SpaceTeleportTo(coreRecord)` 0x10228C0 (galaxy view only) puts the ship at the core star:
  active star = the core, `ufo+0x74C` (arrived) set. That is "at the gate".

### 16.2 Entering the core
* Two steps, like a black hole: (1) in the galaxy view at the core star, zooming in enters the
  core's **"solar system"** like any star (galaxy update 0x100CF70: zoom <= threshold 2 at
  `0x16DE364`, ship arrived `ufo+0x74C` -> `EnterSolarSystem` 0xFDD590; for a star of type 1 that
  adds the progress of achievement "42", 16.3; the view shows the bright core, the system name
  "Galactic Core", no planets). (2) In that system the system update **0x01009C90** (every frame)
  opens the core when the camera is zoomed in (threshold 1 at `0x16DE3B0`, controller +0xD5) with
  the ship in the centre and `0x10422F0` allows it: ship arrived and the active star is a black hole
  with the wormhole tool, or **the core and `cPlayer::HasFlag(0x681C28E)` is false**, no comm
  screen, no pause. Black hole -> wormhole 0xFDD4E0; **core -> `0x01002DD0`**
  (`SporeCoop::Space_EnterGalacticCore`, cdecl, no args): `SetFlag(0x681C28E)`, full health and
  energy, chronicle event 0x57BAFFD3, then `PlayCinematic("SPG_CenterOfGalaxy")`. While the
  conditions hold 0x1009C90 calls it **every frame** (332 calls in ~10 s with the hook blocking it),
  after the flag it does nothing: the core opens once per save. The same update zooms out to the
  galaxy (0xFDA5D0) and lands on planets (0xFDF5A0).
  Runtime (lane 5): galaxy view at the core -> mouse wheel in (ctx 1, "Galactic Core") -> a click
  at the screen centre flies the ship into the centre -> wheel in -> 0x1002DD0.
* The flag is also the comm condition "EnteredGalacticCore" (0x8B, table at 0x1402C88): aliens
  talk about the trip afterwards.
* `cPlayer` = `cGameNounManager::Get()+0x74` (0xF67D40 is `mov eax,[ecx+0x74]`). Its flags:
  hash set at +0x1120 (buckets) / +0x1124 (count): **`HasFlag` 0xC77440 / `SetFlag` 0xC77D70**
  (GOG 2024 0xC77460 / 0xC77D90), thiscall(player, id) `ret 4`. The flags live in the save: a guest
  joins with a copy of the host's save and so has the host's flags.

### 16.3 The cinematic SPG_CenterOfGalaxy and Steve's gift
* The script is the cinematics ArgScript file (Spore_Game.package group 0x40890200 instance
  0xF83E63C9, type 0x24A0E52, text): states SPG_CenterOfGalaxy .. _TransitionToGalaxy. It sends
  messages handled by **`cPlayer` 0xC77EB0** (GOG 2024 0xC77ED0, listener = player+0x34):
  0x6667038 / 0x6666683 place the UFO, 0x6524498 journey effect, **0x6526395 "player gets tools"**,
  0x6527231 reverse travel effect, **0x6527EAF** -> `cAppModeSpace::LeaveSolarSystemToGalaxy`
  0xFDA5D0 (back to the galaxy view, the session goes on there).
* The texts (table 0x974299BE "cinematics_spg"): 0x067B778C "Greetings my friend! You have
  traveled very far...", 0x067B7833 "I'm Steve. You are now to be given the power...", 0x06526580
  "You have been awarded the Staff of Life." (this build calls him Steve, not Steko). The player
  has to confirm three times: `wait -forContinue` after each scrolling text and `wait -forNext`
  after the award text (Enter works). The whole cinematic takes ~2 minutes (runtime: 1 min 50 s with an
  Enter every 8 s); it ends in the galaxy view at the core (context 2).
* **0x6526395**: if `!HasFlag(0x61F1454)`: `cPlayerInventory` 0xFF3CA0 adds every tool of the
  list at **inventory +0x60..+0x64** (5 tool objects in the tested save, prepared at load) with its
  charges, `SetRareAsFound(0xA9E151E4)`, event 0xDE5EDDE2, `SetFlag(0x61F1454)`. The Staff of Life
  is the tool **genesisdevice** (key {0x72E076A7, 0, 0}; text 0x0BA5C1BF!0x0C7C683C "Staff of
  Life"; runtime: after the cinematic the Staff of Life sits in the cargo palette with **42 charges**, the
  "42 more"). Sending this message with `IMessageManager` MessageSend (vt 0x14, (id, nullptr, nullptr))
  gives a partner the gift natively, once (the game's own flag).
* Achievement "42" ("Find the center of the galaxy", spg-42.prop, id 0xF88C1342):
  `cAchievementsManager::Get()->AddProgress(0xF88C1342, 1)` 0x676E50 (`ret 8`); the game calls it
  in EnterSolarSystem (0xFDD8CB) for a star of type 1.
* While the cinematic plays: `cCinematicManager +0x2C` != 0 and `+0x148` = 0x2F7C7BDA (the id of
  SPG_CenterOfGalaxy; the UFO controller 0x105F2E0 checks it).

### 16.4 What the co-op finale does with it (`space_finale.cpp`)
* Zones per player (0.5 s): far / near (inside +0x1D0) / gate (active star = the core: in the
  galaxy view at it or in its system), flags entered (0x681C28E), staff (0x61F1454), waiting; sent
  as MSG_SPACE 40 every 3 s and on a change, with the active star and the last star before the core.
* Hook 0x01002DD0: while partners in space are not at the gate the call is dropped (the core
  stays closed, the player is told once, the partners get MSG_SPACE 41 "waits for you"); the Space
  page has "Enter now". When everybody is at the gate (or after "Enter now") the mod calls the
  original outside the frame (only in the core's system, ctx 1). After the original set the flag:
  MSG_SPACE 42 "entered".
* On 42: a partner at the gate enters too (from the galaxy view first `EnterSolarSystem`, then the
  original: its own cinematic). Everybody else gets Steve's gift: message 0x6526395 by MessageSend
  + `AddProgress(0xF88C1342, 1)`, checked every 3 s while the gift is missing (a world load on a
  rejoin replaces the game state, the gift of the old world is gone), and can still visit the core
  (the flag 0x681C28E stays unset).
* "Fly to <name>" (only to a partner in the near zone or at the gate; needs the interstellar
  drive): in the galaxy view `SpaceTeleportTo(partner's star)` (+ `EnterSolarSystem` when the
  partner is in that system or at the gate); in a system or on a planet the jump of the Space page
  (`spacecoop::travel_to_star`, the respawn's native sequence) into the partner's system, for a
  partner at the gate into the system it came from; from there the player zooms out and flies on
  (a second "Fly to" in the galaxy view goes to the gate).
* Not done by the mod: a system -> galaxy switch. Calling 0xFDA5D0 outside the game's zoom update
  worked, but a later Enter crashed the game in UI code (AV at 0xCCCCCCCC from App::Canvas::Tick);
  (it turned out that the crashes came from the next bullet, so 0xFDA5D0 itself may be fine ?).
* Pitfall found here: the tool part of an inventory item is an **embedded base at item+0x0C**
  (`Cast` = `(item+0xC)->vt[3](0x707459F0)`, no AddRef). Reading `*(item+0xC)` as a pointer and
  calling Release on the "tool" corrupted the inventory: AV at 0xCCCCCCCC from App::Canvas::Tick
  (stack 0x847EFA, 0x84930F, 0x84935E) seconds later. `cPlayerInventory::GetTool` 0xFF3BF0 is the
  safe way; it also finds tools that are not owned yet (a second list at +0x4C..+0x50): check
  `HasTool` (vt 0x74) first.

## Freed attackers and star ids past the table (2026-10-27, fix/w1-space)
<a id="space-stale-lookups"></a>

* ✔ A mirror freed through `DestroyInstance` (`game::destroy_creature`) leaves the UFO noun list at
  once: `game::ufo_listed` is false in the same frame. A puppet freed the same way on the host is
  gone from the list too; `drive_puppet` spawns a new one on the next tick. Hit messages are handled
  before `squadron::tick`, so the handlers check the attacker themselves (BUG-0054).
* ✔ The memory of such a freed ship stays mapped: the game's TakeDamage read it without a fault
  in the test (`coop.fleet hitfix 0`). The bug is silent until the block is reused.
* ✔ cStarManager +0xC8 sectors: `{begin, end, ...}` (20 bytes). The word right after a sector's
  last record (sector 0x046 of the `space` fixture, 61 stars) was 0x00000131, not a pointer;
  `IsBadReadPtr(0x131, 0x74)` raised a caught access violation in kernel32 under Wine. Always
  check the index against `end` before reading (BUG-0092).
* ✔ The rescue's repair timer: the first `down_tick` after a disable must start from a zero step;
  the old function-local `last` kept the previous disable's time (repair=0.6 after 0.15 s on the
  second disable, BUG-0147).

## Ship state chunks, the posse, trade refunds, mirror empires (2026-10-28, fix/w2-space)
<a id="space-ship-state-chunks"></a>

* ✔ `cSimulatorSpaceGame::DestroyNPCUFOs(keepAmbush, keepPosse, bool)` 0x1009310 (GOG 2024: the
  same address as GOG 2016) walks +0x78 and keeps exactly `mUFOType` 3 when keepPosse is set and
  type 8 when keepAmbush is set (disassembly: `cmp eax,3 / je` to the keepPosse test, `cmp eax,8`).
  So type 3 is the posse (escort) and the mod never removes it as a host NPC (BUG-0084).
* ✔ A type 3 UFO made with `SpawnUFO(3, &ownPol, key)` (the player's own political id) is freed by
  the game at once (not in the UFO list in the next call, its address reused); with pol -1 it stays.
  The real posse is made another way (comm screen recruitment, not traced).
* ✔ The host's ship state (MSG_UFO_STATE, 10 Hz) is 18 ships per unreliable chunk; with 20 host
  ships and one chunk lost the old guest code exploded 18 mirrors and spawned them again. The guest
  now needs every chunk of a cycle before it removes anything (BUG-0037, `coop.fleet list`:
  `partial_cycles`, `stale_chunks`).
* ✔ In the galaxy menu (GalaxyGameEntry) `cSimulatorSpaceGame +0x40` (the player's inventory) is
  null: `coop.space trade spices` prints "free cargo slots -1". A refund there cannot be added
  (BUG-0058: now owed until back in Space).
* ✔ Each allies mirror made with `ensure_empire` (NextPoliticalID + CreateEmpire) advanced the
  political id counter by 2 in the tests (mirrors 800021CD, 800021CF, ...).
* ✔ Going to the menu with an applied mirror: the game saves on the way, the allies save hook
  unmirrors (applied = 0), and after the load the mirror's cEmpire is no longer in the map; the old
  code put the old object back at the old id (BUG-0038). After the load the counter
  `cStarManager +0x1D4` was above the mirror's id (21CF before, 21D0 after), so the collision with
  an NPC empire of the loaded galaxy was not seen on this path.
* ✔ After a save (the allies save hook unmirrors first) the mirror's cEmpire is no longer in the
  star manager's map (`GetEmpire(pol)` != the object) although the galaxy is the same; the player's
  cEmpire pointer (`GetPlayerEmpire`) does change with a load, so the mod uses it to tell a reload.
* ✔ `cStarManager::GetEmpire` does not return an unapplied mirror's cEmpire after `allies drop`
  (the "no empire" answer); `allies detach` (tests) keeps the empire with its star instead.

## Trips, clicks, Defenders, seeding threads, armada waves (2026-10-28, fix/w3-space)
<a id="space-w3-trips-clicks-defenders"></a>

Runtime findings of the wave 3 Space fixes (lane 6, GOG 2024):

* ✔ `cRelationshipManager::ApplyRelationship` called as `void` leaves its ST0 result on the x87
  stack: three `coop.space empire contact` calls moved TOP from 0 to 5 while the tag word still
  read FFFF ("empty"). A check of the x87 state has to look at TOP (`coop.space fpu`), not only the
  tag word (BUG-0126).
* ~ `SpaceTeleportTo` in the galaxy view to the star next to a partner did not spend energy or
  damage the ship with energy 0 (energy 0 -> 0, HP unchanged): the cost of section 7.3's
  TravelToStar was not seen on this short path. The co-op teleport (`spacecoop::teleport_in_galaxy`)
  still refunds as `travel_to` does, and refuses a disabled ship (BUG-0063).
* ✔ Clicks: SporeKit's background mode (on for test runs) hooks GetForegroundWindow / GetActiveWindow
  / GetFocus to return the game window, so a focus check in the mod proves nothing in the lab. The
  mod takes primary clicks from the game window's WM_LBUTTONDOWN through a thread message hook
  (WH_GETMESSAGE on the main thread, `mods/coop/mouse.cpp`): the logical primary button (swapped
  mice), only for clicks on the game window; the tests' `click` posts the same message
  (BUG-0090, BUG-0145).
* ✔ A Defender the guest's own game makes (SpawnUFO type 6 with the player's political id, as a
  colony's defence) in the host's place is now removed like the other local NPC ships. Our puppets
  are told apart by what space_spawn gave them: model key +0x780, mbInvincible (combatant +0x80 =
  ufo +0x588) = 1, no owner mission +0x800 (`modes::space_puppet_ok`, BUG-0111).
* ✔ The planet generation's RNG redirection is per thread (`thread_local`, native TLS in the
  llvm-mingw DLL works under Wine). With the old shared state, another thread "inside
  GenerateRandomName" made the guest generate 5 planets of 00460024 where the host made 6, and 4 of
  0046002F against 1 (BUG-0123). No off-main-thread call of GenerateRandomName or
  RequirePlanetsForStar was logged in these runs; the mod warns once if it sees one.
* ✔ Armada: the game keeps a raid active (state 3) while nobody is on the planet; a host who left
  for the system view and landed again got a second raid on the same colony (the old wave start),
  30 ships counted for the wave. The wave now keeps its mission and resumes it (`contracts raids`,
  `resumed=`). During a wave the mouse wheel at the ship did not take the host off the planet
  (`coop.space takeoff` in the test) (BUG-0046).

## Object serial, the Space world epoch, disabled ships, gifts, puppets, armada returns (2026-10-28, fix/w5-space)
<a id="space-object-serial"></a>

* ✔ `cGameData::mID` (+0x24) is written in `cGameNounManager::CreateInstance` (GOG 2024 0xB20BF0):
  `mov eax,[0x167BE28]; inc eax; mov [0x167BE28],eax; mov [esi+0x24],eax` (0xB20C83..0xB20C8E).
  CreateInstance is the only writer of the counter 0x167BE28 in the code. `game::object_serial(u)`
  reads +0x24 (only after `ufo_listed` / `object_alive` in the same frame). Seen at runtime: a
  puppet's serial stays the same over a whole test; the identity tests below rely on it.
* ? The counter's address is also stored as data in two static tables (0x131AD5A and 0x131B076:
  `mov [esp+0x18],0x167BE28` next to other function pointers, then `rep movs` into a global): most
  likely a serializer's field list, so a load may set the counter back and objects read from a save
  may keep saved ids. Not measured. Until it is, an identity kept across frames also compares the
  Space world epoch (below); serials are never compared across a load or between machines.
* ✔ The Space world epoch (`spaceext::world_epoch`, a Space-only stand-in for the stage epoch of
  BUG-0217 / #151): +1 on the first kSpace frame after a frame in any mode other than kSpace, kEdit,
  kEditor or kScenario, and when the player's cEmpire changes between two non-null values in
  kSpace. A load of the same game from the galaxy menu (`coop.menu`, `coop.load`) went 1 -> 2
  (coop_space_down_away.py part b). Not verified: that the captain outfitter, the ship editor and an
  adventure from Space show only kEdit / kEditor / kScenario frames (the log line "space: world
  epoch N (Space entered)" shows a false change).
* ✔ `coop.space away 1|0` (test hook, cleared at session end): spaceext::in_space() and spacecoop's
  in_space() / inventory() act as outside Space while the Space world stays; trade's
  `coop.space trade away` stays its own hook.
* ✔ Disabled ship (BUG-0228, BUG-0229): the state records the ship (pointer, serial, world epoch).
  Outside Space in the same world its 20 s stand still (25 s away: 19.0 -> 16.9 s left); another
  world ends it without a death; its invincible byte is cleared at once in Space, or on the first
  Space frame back on the same ship (`coop.space downstate`: `owed`, `owed_cleared`).
* ✔ Spice gift (BUG-0226): K_GIFT has no id and only a failure is answered (K_GIFT_BACK). The
  sender keeps its unanswered gifts (16 at most, cleared at session end); a K_GIFT_BACK matches
  the oldest with the same receiver, key and count once. Outside Space it is owed until the first
  Space frame of the same world (`coop.space gift`). `add_spice` refuses outside Space.
* ✔ Puppet identity (BUG-0218): our puppet is the object with the serial recorded at its spawn
  (and the model key). The invincible byte is not part of it any more: when it is found cleared it
  is set back (`coop.fleet ident`: `flag_restored`). A puppet whose owner mission (+0x800) is set
  is retired: held still, not sent to the guests, its shots dropped, destroyed through the deferred
  path once +0x800 is null again, left to the game at session end. Whether the game ever sets
  +0x800 or clears +0x588 on a Defender with our political id is still not known.
* ✔ Armada returns (BUG-0227): the "HP raised once" set is keyed by serial; a resumed wave waits for
  its ships again and, if none come in 30 s, its raid is aborted with `cMission::SetState(7)`
  (spacecoop's raid hook sends no K_RAID and pays no bonus for 7) before a new one starts; a raid
  that ended with 5 / 6 while the host was away counts.

## The galaxy-menu reset and the player record (2026-10-29, fix/w8-planet)
<a id="space-menu-player-reset"></a>

* ✔ `0xB32C30` (GOG 2024) is the simulator's reset when the galaxy menu comes up: it resets many
  managers, then calls `SpacePlayerData_Reset` 0x01022350 (at 0xB32CF0), SetCurrentContext(-1),
  SetActiveStarAndPlanet(0, 0), and only then `cStarManager::ReadStarsFromSaveDB` (at 0xB32D3F).
  At runtime (probe, lane 5) the menu's ReadStarsFromSaveDB is called from 0xB32D44.
* ✔ `SpacePlayerData_Reset` 0x01022350 (same bytes and address in GOG 2016): cdecl void(), plain
  `ret`: clears bytes 0x16DDA88/89, +0x04 planet, +0x08 star, releases the cached `cEmpire*` +0x1C,
  empties +0x20 colonies, +0x18 player empire id = -1, +0x0C. Callers 0xB32CF0, 0xB32E90,
  0xB33554, 0x102244C. ✔ In the galaxy menu the player empire id is -1 and +0x1C is 0 (sampled
  every 0.5 s, lane 5); the load sets them again (0x10220E0 writes +0x18).
* ✔ `ReadStarsFromSaveDB` 0xBB8C90 calls `0xBB61C0` (at 0xBB95D5), which tops up a star list from
  the global RNG (tuning 0x156C518 / 0x156C508) and, when it added something and star manager
  +0x64 is 0, writes the stars back: `0xBB4D40` = **cStarManager write of stars.db** (5 KB frame,
  `stars.db.tmp` via SaveDb_OpenTmp; also called by SaveGame 0xB29543 and 0xBB5931, tail 0xBB6874
  after setting +0x64). The symbolizer labels it `RequirePlanetsForStar+0xB0` (the GOG 2024
  RequirePlanetsForStar ends at 0xBB4D39). At its end (0xBB4E85) it calls
  `GetPlayerHomePlanetRecord` 0x1021220 -> `cEmpire::RequireHomePlanet` 0xC31890 ->
  `cStarManager::GetPlanetRecord(empire +0xB4)` -> `cStarRecord::GetPlanetRecord`.
* ✔ A planet id is `planet index << 24 | star index`; `cStarManager::GetPlanetRecord` 0xBA6F10
  indexes the star table +0xC8 (pages of 0x1000) with no bounds or "has planets" check;
  `cStarRecord::GetPlanetRecord` 0xBBABD0 reloads the records (0xBBA7B0, only up to the count
  +0xAC) and reads `records[i]` with no check: a star without planets (count 0, +0x84 null) is a
  null read at 0xBBABE2. That is BUG-0284's crash: the empire of the old world (home 0x00C9C01E in
  the tribe fixture) met the stars of the civ_npc slot, whose star 0xC9C01E has count 0.
* ~ A handled game fault while a stage is left (BUG-0285: CreatureHearsTarget in a citizen's
  WalkTo, in the frame the mode changed) unwound past the player reset: the menu kept the old
  empire. Inferred from the one campaign crash (the only logged leave with a fault before the
  load, of ~100); the effect is reproduced by patching out the call at 0xB32CF0
  (`coop_menu_stale_player.py`), identical crash and stack.
## A share save in the first frame of the solar system (2026-10-29, fix/w8-stuck)
<a id="space-share-save-at-context-change"></a>

* ~ (logs, lab 20261029-174717 campaign#2, BUG-0287): the host's shares waited on the home planet
  ("leave the planet to save") and posted the save 9 ms after the place changed to the solar system
  (`SpacePlayerData +0x10` context 0 -> 1). The guests loaded it into the solar system and 2.2-2.4 s
  later their ships were on the home planet (place 0x40...), nobody steering; the host stayed in the
  system. Saves made 1.7 s or minutes into the system loaded in the system and stayed there.
  Inferred: a save of the first frame after leaving a planet still holds the way down; not
  reproduced (2 games with the fix off saved 1.8 s in).
* The share's settle clock now restarts at a Space context change too
  ([tribe.md](tribe.md#tribe-share-settle-reset), `world.share_settle_reset`).

## Owed refunds by game identity, the save hook, a destroyed modal window (2026-10-30, fix/w9-space)
<a id="space-owed-refund-identity"></a>

* ✔ The galaxy's identity for owed refunds (BUG-0225, GitHub #159) is the Space world in memory
  (`spaceext::world_epoch()`) plus the game's save file, `<slot dir>\<planet>.spo` in lower case
  (`world::current_game_key()`: the save database location of resource DB 0x4729A47 and
  CurrentGameName). Seen at runtime: `c:\users\<user>\appdata\roaming\sporekit-test\spore\games\game0\madas.spo`;
  a copy of the slot as Game7 gives another key with the same planet name. The planet name alone
  is not unique (co-op worlds alternate between two slots of one planet, BUG-0035).
* ✔ The world epoch also rises when, in kSpace, the planet file changes (crc of CurrentGameName,
  "SaveGame" and snapshot.spo ignored; `coop.fix space.world_file`), so a load of another game that
  shows no other mode to a frame and reuses the old cEmpire's address is still seen.
* ✔ `cGamePersistenceManager::SaveGame` (GOG 2024 0xB29000, thiscall(name, bool) ret 8) writes the
  save synchronously (`<name>.tmp`, then its own commit 0x6891E0, the save messages 0x1A0219E before
  and after) and returns nothing: success is not reported. The mod counts a save of the Space world
  after the call returned with a non-empty name; a write error is not seen (? no case known).
* ✔ The galaxy-menu quit (message 0x4715068, `coop.menu`) saves the game first: after a gift, a
  trip to the menu and a load of the same game, its file already lacks the gift. A reload that
  still has the items needs a game file not saved since (a crash, another slot's copy, a received
  world).
* ✔ Rule (space_logic.h `owed_action`, unit tested): the same world in memory: pay; the slot got a
  received world since: drop; another game now (or unknown): keep owed (32 at most), paid when
  that game is loaded again; the same file again: pay if that world was saved after the take,
  else drop. Trade gifts and sales (space_trade.cpp) and spice gifts (spacecoop.cpp) use it with
  `coop.fix space.owed_id`; off = the 0.7.3.0 trade rule (cEmpire pointer and a save counter of
  every stage) and the 0.7.3.1 spice rule (the same world only).
* ✔ The window manager's modal window (BUG-0270): `cWindowManager` +0x82C is the modal window,
  +0x830 its handler, +0x81C the list of modal windows under it (PushModal 0x95AE80 vt 0x74,
  PopModal 0x959410 vt 0x78, GetModal 0x957E80 vt 0x84). `UpdateHover` 0x958FB0 (mouse messages
  6..9 through ProcessMessage 0x9596E0 and Update 0x95A9E0) calls the modal window's vt 0xC4 and
  vt 0xF8 without checks. A guest had a destroyed window there (vtable 0x13EB92C, the refcounted
  base its destructor 0x410D00 leaves; slot 0xF8 lies past that table's end and reads 0x65) and
  faulted at 0x65 from 0x959049. Which window and why the game destroyed it without PopModal is
  open (?): the guest had been taken from Space to the galaxy menu by the mod and loaded the world
  from there. gamefixes.cpp drops such a window (both slots must lead into executable code) before
  UpdateHover (`coop.fix game.dead_modal` (retired in 0.7.15)).

## The captain screen and its game fault (2026-10-30, fix/w11-finale)
<a id="space-captain-screen-fault"></a>

* ✔ The rank badge over the ship's picture (bottom right, about 1390 890 at 1440x1080) opens the
  captain screen (panels "Equipment" and "Crew", buttons "Enter Outfitter" and "OK"). In the lab's
  Space saves its left panel is pink with the missing string `*UNKNOWN<ep1_captain_primary_title>*`.
* ✔ While it is up the game ignores the mouse wheel: no zoom-out to the galaxy view (10 x 5 notches,
  context stays 1). It is not a caption (`coop.space finale` busy=0). Esc does not close it (Esc
  opens the pause menu over it); its OK button does. `coop.ui find Equipment` shows it (the "Enter
  Outfitter" window has a hidden parent and does not count as shown). The co-op window's "Fly to"
  still works under it (BUG-0303's guest jumped with it open).
* ✔ Each opening logs one caught fault `0xC0000005 at 0x005971D4` (named LockPart+0x3C4 by the
  symboliser; really the out-of-line block of the cCollectableItems method 0x5970D0, called with a
  null `this` from the captain screen's update 0xF179E0), also with coop unloaded: the game's own,
  handled (BUG-0304, `SporeCoop::CollectableItems_5970D0` in overrides_dc04aee5.sym).
  ~ superseded (2026-11-18): "handled" holds on Wine only; see [the captain's item list](#space-captain-items-null).
  CORRECTION (2026-11-18, fix/w55-captain): on Windows the same fault is unhandled and ends the game (GitHub #203,
  0.7.15.1, 5 crash reports of a guest, the rank badge and the Accept of an adventure mission). The list is null when
  this game has no property list of the captain (not "every Space game without a GA captain"): always for a guest in
  the host's world. Guarded since 0.7.15.3 (`game.captain_items`).
* Test bots: play_space.Player.targets skips points under the badge, `play_space.captain_open` /
  `close_captain` detect and close the screen, `coop_space_finale.to_galaxy` closes it before the
  wheel (BUG-0303). Test: `space_captain`.
## A share save in the frame the ship leaves a planet (2026-10-30, fix/w11-space-join)
<a id="space-share-save-stale-place"></a>

* ✔ (lab 20261030-100130, BUG-0301) A Space save made in the frame the ship leaves a planet
  (`takeoff`, as a zoom out does) loads on that planet: the guest that loaded it was in the solar
  system for 2.5 s, then its ship was on the planet (Space 80xxxxxx -> 40xxxxxx), nobody steering.
  Saves made 2 s into the system load in the system. Why the game goes back down is not known (?).
  This confirms the inference of [the section above](#space-share-save-at-context-change).
* ✔ The mod's place (`coop.cpp g_world`, `modes::current_place`, `SpacePlayerData +0x10`) is
  updated after `world::tick` in the frame, so in that frame it is one frame old while
  `Simulator::GetCurrentContext` already says "solar system": the settle clock of BUG-0287 did not
  restart, the save went out "80 s in this place". `world.share_settle_context` restarts the clock
  on a change of `GetCurrentContext` read in the same frame as the save.
* Test knob: `coop.worldfix retry <ms>` (the retry of a share save the game refused; 0 = every
  frame) makes the lab's one-frame race certain (`coop_space_share_takeoff.py`).

## The species profile inside the planet generation, the wheel's landing conditions (2026-10-30, fix/w13-space)
<a id="space-seed-profile"></a>

* ✔ **What still made the planets differ (BUG-0185, runtime lanes 8 + 9, GOG 2024):**
  `RequirePlanetsForStar` (0xBB4C90) calls `cStarRecord_GetSpeciesProfile` (0xBBA670) right before
  `GeneratePlanetsForStar`. The profile is cached at star +0x80 (valid while its +0x504 equals the
  species key at star +0x74); a first load goes through `cSpeciesManager::GetSpeciesProfile`
  0x4DF5C0 and draws RandomInt from the **global** generator in 0x4D4B30 (return addresses 0x4D4E2F
  and 0x4D4F34, results 0). Inside the hook of section 7.3 those draws went to the private, star-seeded
  generator and shifted every later draw. Whether a game had loaded the profile before depended on
  what it did earlier (the galaxy view, an empire's colour `UpdateAndGetColor`, GetEmpireForStar,
  cEmpire::GetSpeciesProfile all call it). Seen with the same seed D34F3953 for 0046101B: one profile
  draw -> 6 planets (170 seeded draws, hash EC90DBC9), two -> 10 planets (629 draws, hash
  5499C009), the profile already cached (no draw) -> 8 planets (321 draws, hash 5FA0B667). 3 of 6
  `coop_space_jump.py` runs on lanes 8/9 ended DIFFERENT (lab 20261030-135159).
* ✔ Not the cause (logged in the same runs): the star's empire object (made in every run, also
  the 10-planet ones), tech level +0x4C, flags +0x5C (0x1004), the "pending tech level" list
  cStarManager +0xDC, the template argument (always null from TravelToStar's 0xBB5920, return
  address 0xBB596B), another thread.
* **Fix:** `spacecoop.cpp` hooks `cStarRecord_GetSpeciesProfile`; draws inside it stay on the global
  generator (like the names'). With it every game makes the "cached" layout: 8 planets of 0046101B.
  `coop.fix space.seed_profile off` restores the old routing. Each seeded generation logs one line
  (`space: planets of star ... generated (seeded <seed>): <n> (... draws=<n> hash=<h> ...)`): two
  games' logs with the same seed and a different hash generated differently; SK_DEBUG adds every
  record (kind +0x28, flags +0x2C, scores +0xB0/+0xB4, tech +0x194) and the first 48 seeded draws
  with their return addresses. `coop.space profile <StarID>` loads one star's profile (tests).
* ✔ **The wheel's landing (system update 0x1009C90, GOG 2024, Ghidra + runtime, BUG-0182):** each
  frame, unless the game time is paused (cGameTimeManager +0x48 bit 0) or cSimulatorSpaceGame +0x50
  has bit 2 or 4, and no cSpaceGfx +0x8C job is busy: with the space camera (IGameModeManager vt 0x50
  -> vt 0x38 -> vt 0xC(0x303154CC)) zoomed in (+0xD5 set) to its minimum (`SporeCoop::SpaceCam_MinZoom`,
  5.0) and `SporeCoop::Space_ZoomLandReady` 0x10422F0 true (ship +0x74C at destination +
  `cSimulatorPlayerUFO_CanLandOnActivePlanet` 0xC383D0: not a gas giant, HP +0x540 > 0 (or an own
  colony), no comm screen, time running, space UI window 0x755F180 hidden) it lands (0xFDF5A0).
  Otherwise, at a planet: the hint 0x9A16D07E for a gas giant, the event 0x9D507CCB when HP <= 0.
  The zoom-out to the galaxy is the other branch (+0xD5 set, zoom at the maximum 0x1016F10(1)).
* ✔ A landing pauses the game time and sets cSimulatorSpaceGame +0x50 bit 2 for about a second
  while the planet loads (`coop.space landcheck`: `paused 1 sg50 2`), then context 0.
* ~ The 50-80 s delay of known-issues BUG-0182 (lane 10, 2026-10-23) was not seen again: 3 direct
  runs on lane 9 and 2 lab runs on lane 8 of `coop_space_land_early.py` landed 7-16 s after
  `start('space')` returned (the camera's zoom animation takes ~4-7 s of wheel turns). The old
  runs (lane 10, code of 2026-10-23, the intro of section 7.9 already ruled out) were not kept; what
  changed since is not known. If it comes back, `landcheck` shows which condition holds it.

## Host NPC ship models the guest lacks (2026-10-30, fix/w14-space)
<a id="space-mirror-model"></a>

* ✔ **The fault 0x00E98DD0 (BUG-0323, runtime lanes 8 + 9, GOG 2024).** The label
  "cPlanetGfx_Create+0x8F0" is only the nearest symbol: the code is 0xE98D90 (thiscall(gfx, bool
  visible), `ret 4`), the ship gfx's SetVisible. It calls the gfx's vt+0x2C (its model), writes
  `[model+4]` bit 0 without a null check, tells the model world (vt+0xC4) and, when shown, starts the
  engine sound of the owner (gfx +0xC, cast with vt+0xB8(0xB033B403) to the UFO; +0x714 the UFO
  kind). A ship whose model resource does not exist has a null model there.
* ✔ **How a guest gets such a ship:** the host sends every NPC ship with its model key
  (cGameDataUFO +0x780, `squadron.cpp`), the guest spawns its mirror with `SpawnUFO(type, &pol, key)`.
  An NPC empire's ships are creations of the host's Sporepedia cache `Pollination.package`
  (per profile). On lane 8 the host profile's Pollination.package (grown by earlier tests, among
  them a Civilization -> Space campaign) held creations the guest's did not: the guest logged the
  key as unknown 24 ms before the fault. Swapping only that file between the lane 8 and lane 9 host
  profiles moved the fault with it (bisection of the profile, labs 20261030-1536..1629).
  `SpawnUFO` with a null key faulted the same way (its default model was missing too).
* **Fix:** before spawning a mirror the guest checks the key with the resource manager
  (`creations::key_known`, RM FindRecord vt+0x30); an unknown key is replaced with the model of a
  live ship of the same empire that this game made itself (remembered per political id, since the
  local ships are removed once the host's are mirrored), else the mirror is not made. Switch
  `coop.fix fleet.model_check`; `coop.fleet list` prints `unknown_models=` (spawn attempts with
  an unknown key); `coop.fleet fakemodel 1` (host, tests) sends made-up model instances.
* Not done: sending the creation itself to the guest (creations.cpp does that for the players' own
  ships, not for NPC empires' ones).

## A share save written on a planet (2026-10-31, fix/w27-space-fault)
<a id="space-share-save-on-planet"></a>

* ✔ **A save is written frames after it is posted.** `world::save_game` posts the game's save
  message (0x1CD20F0, MessagePost) after checking `Simulator::GetCurrentContext` (0 planet, 1 solar
  system, 2 galaxy). The game writes the world later in its own message processing: in lab
  20261031-185843 campaign_space#3 the host posted the share save in its solar system (place
  0x80AE3044, settled 14.5 s), its ship was on a planet (0x40AE3044) 0.3 s later, and the world was
  serialized 1.1 s after the post (`save: N objects of ours are kept out of it`). The check at the
  post does not cover the write. `cAppModeSpace::LandOnActivePlanet` (0xFE0E00) switches the
  context to 0 at once (it calls 0x1003530). ✔ Runtime (labs 20261031-204503/204700/204721): a
  landing in the frame of the post makes the game drop the save (no box, nothing written; BUG-0276's
  check saves again); a landing 0.3 s or 0.7 s after the post (0.9 s in the log under load) comes
  before the write (the world was serialized 0.17 s after the landing) and the save is made on the
  planet.
* ✔ **What a planet-made Space save does to the game that loads it** (GOG 2024, both builds have the
  same code here): the guest's ship starts on the planet with the host's ship values, and the
  game faults at every frame at 0x00EBDD12 (thousands of caught faults, its console busy for
  seconds). 0xEBDD12 is inside FUN_00EBDBB0 (thiscall, `ret 8`, 1984 bytes; the labels
  "SporeApp.exe+0xABDD12" / "Herd_Update" are only nearest names): `mov eax,[esp+0x18]` (the saved
  `this`) then `mov edi,[eax+8]`: `this` is null. It walks a list of area effects at this+8..+0xC,
  tests each one's distance to the object it gets (vt+0x5C casts 0x1186577, 0xB033B403 (UFO, +0x714
  its kind), 0xCE9F6639) and applies damage through vt+0x18 (type 8). Callers: 0xEF1850 (plain
  forward) and 0xFF63D0 (passes object+0x508), called from 0x1060E00+0xDDC. Inferred: a planet
  hazard manager that does not exist after such a load.
  The second address, 0x00FD9420 (label "Movie::MovieSystem::Init+0x350" is a nearest name), is
  `cCityData::GetSpiceProduction` (`fld [ecx+0x1C]; ret`, see 5.2 above) called with a null city
  data from 0xC82B70+0x10C (only caller 0xC82EE0): a planet record of that save with tech level 5
  and no cCityData. A few per minute.
* This is the documented "forcing a save on a planet" failure (docs/07-modes.md, Space) reached
  through a race instead of a forced save. BUG-0301 (a save in the frame the ship left a planet) is
  the mirror case at the post; this one is after the post.
* **Fix (BUG-0357):** savestrip's COMSerializer::Write hook calls a watch when a save starts
  writing (once per serializer and frame, main thread, whether or not the strip is on); world.cpp
  notes the time when the Space context is 0 then. A share whose save was written on a planet saves
  again (`save_game` refuses until the ship is off the planet, the guest waits with "leave the
  planet to save"). Switch `coop.fix world.share_planet_save` (retired in 0.7.15); test knob `coop.worldfix landsave <ms>`
  (LandOnActivePlanet <ms> after the next Space share save is posted; -1 off); `coop.status`
  world line "shares saved again (written on a planet) N".
* Frequency: 1 of 182 Space share saves in the lab history up to 2026-10-31 (a test bot clicked a
  planet in that second); the race is as old as the Space share saves (v0.5.0, commit 3989b34).

## Where the game draws a pinned ship: the UFO controller after the mod's write (2026-11-01, fix/w31-space-gate)
<a id="space-pinned-ship-drawn"></a>

* ✔ **Frame order** (coop.cpp `on_frame`): the mod runs at Present: `support::tick`, then
  `g_sess.update()` (every received message, the sync-check's digests among them), then the stage
  ticks, then `drive_puppet` / `squadron::guest_tick` write the poses. The game's own update runs
  between two Presents, so anything read in `g_sess.update()` (the sync-check digests) or at the top
  of `on_frame` (`coop.fleet track`) is the pose the game's update made of our last write: what the
  frame showed. `coop.sync` (a console command) reads after our write: our own target.
* ✔ **The controller update** `UFOController_Update` 0x1062CF0 (GOG 2016 = GOG 2024 address, every
  UFO, puppets and mirrors too): planet context -> `UFOController_Planet` 0x1060E00, else
  `UFOController_System` 0x105F2E0; then it sets the loco velocity so the ship reaches
  **`mNextPosition` +0x718 + `mOffsetFromPosition` +0x740** in this frame. So a ship pinned to
  next = p is drawn at p + its own offset.
* ✔ `UFOController_System`: in a star (or binary) system at its destination it calls
  SnapToDestination (0xC37FC0 GOG 2024 / 0xC37FA0 GOG 2016): next = mDestination, mZoomAltitude =
  |next|, SetPosition(next + offset). The offset is 0 there in the lab (`coop.fleet track`, puppets and
  mirrors drawn within 0-3 m of the owner's path with or without the pin fix, lab 20261101-094339).
* ✔ **The galactic core** (the active star is not a star): `UFOController_Core` 0x105E270 (returns
  while the SPG_CenterOfGalaxy cinematic plays): pulls next to the orbit radius, turns it round z,
  and lerps the offset to **(0, 0, 30 * min(1, r / 400))** (constants 0x15B9E04 = 30, 0x15B9E0C =
  400, up axis 0x15B9DB4 = (0, 0, 1)) through `UFO_SetOffsetFromPosition` 0xC38340. A player at
  r = 275.5 flies at z = 20.7 (trace `pos=(49.6 -271.0 20.7)`, `(-223.2 -161.5 20.7)`). A puppet pinned
  to that position got the offset once more: drawn 20.7 m (r < 400) to 30 m (r >= 400) above the
  partner's ship, the `p0 20.7` / `p1 29-31` of the sync-check (84 MISMATCH lines in Space 80820000 in
  the recorded runs, every space_finale_wait run). BUG-0378.
* ~ `UFOController_Planet` 0x1060E00: a ship at its destination whose mZoomAltitude differs from
  |mDestination| by more than a tolerance leaves its destination and flies (0x1060160) at its own
  zoom altitude. The pin now sets mZoomAltitude = |next| as SnapToDestination does. In the lab the
  puppets' zoom followed |pos| already (`coop.fleet track` zoom column) and no offset was seen on
  the planet: the zoom part is a precaution (inferred, not seen to matter).
* **Fix** (`modes::space_pin`): mNextPosition = mDestination = p - the ship's own offset, mZoomAltitude
  = their length; switches `space.puppet_pin` (partner puppets, BUG-0378) and `fleet.mirror_pin`
  (host NPC ships' mirrors, BUG-0190).
* **Measuring it**: `coop.fleet track on|off|dump [from] [n]` (rows `t kind id x y z ox oy oz zoom` on
  the session clock: m = own ship, p = puppet, s = NPC ship / mirror; at most ~400 rows per console
  call, the console answer is cut at ~32 KB); tools/tests/coop_space_drawn.py compares each game's
  drawn rows with the owner's own rows at the same session time (`now`, lag included) and with its
  path over the 0.5 s before (`path`, lag taken out).

## A host ship's model: the parts inside it (2026-11-02, fix/w39-content-all)
<a id="space-mirror-content"></a>

BUG-0469, GOG 2024, lanes 4/5 (`tools/tests/coop_content_space.py`).

* ✔ The ship snapshot carries the host ship's model key (cGameDataUFO +0x780); the guest's mirror is
  spawned with `SpawnUFO(type, &pol, &key)`. BUG-0323 checked the key alone (`creations::key_known`).
  Now the model's parts and paints are checked too (`creations::ensure_model`, kind UFO: the UFO model
  names its parts in group 0x40646000, its three paint effect dwords at byte 26 of the bem header):
  a model with ids this game lacks is built from our copy of the model records with base game substitutes
  (under the model's own key, above the game's packages: no key of ours, BUG-0469 review), and a model
  that cannot be built here is handled as an unknown model (the local model of a ship of that empire, else
  no mirror yet).
* ✔ A model key the guest's game *has* whose model names a part it does not have is the case BUG-0323 did
  not cover: the guest faulted in the model bake at 0x0046C82A (`SporeCoop::ModelBake_PartProp_Null`),
  not at 0xE98DD0. Runtime: `coop.fleet fakemodel 2 <instance>` makes the host send the test's ship model
  (a base game UFO model with a part of `Spore_Pack_03`): with `SPORE_FIX_OFF=content.all_kinds` the guest
  faults (`out/lab/20261102-202807`), with the fix on it builds a substitute copy and shows the mirror
  (`substituted=1`, `content_checked=2`, `out/lab/20261102-202217`).

## The size of a UFO (2026-11-03, fix/w40-scale)
<a id="space-ufo-scale"></a>

* ✔ Every ship is sized by the game every frame: `SporeCoop::UFO_UpdateScale` 0xC3B550 (callers 0xE9D2E0,
  the UFO gfx update, and 0xFFC960) sets loco (+0x34) vt 0x40 `cModelObject_SetScale` 0xC88630 (scale at
  loco +0x64 = ship +0x98, a copy at +0x7C) to the model's bounding box size clamped by the UFO tuning
  (`[0x168DF68]` +0x28 / +0x2C) times `UFO_ViewScale` 0xC3AFD0 times 0xC3AEA0. A size the mod sets lasts
  one frame (lane 6: 4.946 set on the partner's puppet, 3.297 again 2 s later), so a size can not be
  replicated as a field; the setter itself is hooked (`squadron.cpp h_SetScale`).
* ~ `UFO_ViewScale` takes the view (0x1020F30 result 1: a star system, 2: a planet, inferred), a cinematic,
  the ship's +0x7DC bit 9, the camera distance (interpolated between two tuning values) and the type
  (+0x714 == 0, the player's own ship, gets its own tuning entry).
* ✔ Measured in the `space` fixture's star system: the own ship 4.946 on both games, each partner's puppet
  (a Defender NPC UFO, modes.cpp space_spawn, type 6) 3.297: each player saw the other's ship at an NPC
  ship's size, two thirds of its own (the detector's `Space:scale:ufo`, 97 % of the Space comparisons;
  the 4.82 / 0.84 pair of the night report is the same on a planet, inferred).
* Fix (BUG-0479, `space.puppet_scale`): when the game sizes a partner's puppet, the puppet gets the size
  the game gave the own ship in this view (the own ship's loco +0x64). `coop.status` line `space puppet
  scale:` (sized, replaced, the game's and the own value, the caller: 0xC3B61F inside UFO_UpdateScale).
* The same hook logs once per caller who sets the scale 10 on any object (`scale 10 set on an object
  with vtable ... from ...`): diagnostics for BUG-0485 (the commodity nodes, noun 0x0403DF5C, whose loco
  vtable 0x1469A28 uses the same setter).

## Life on a colony planet: citizens, vehicles, the cities' spice pickups (2026-11-04, fix/w42-space-planets)
<a id="space-planet-life"></a>

Measured on the `space` fixture's home planet (00460035, 9 cities, radius ~507 m at the cities; a landed ship
flies ~270 m higher), lane 3, GOG 2024, both games on the planet (`coop.census all 3000 0 0 0`).

* ✔ **Citizens** (cCreatureCitizen, noun 0x18EB4B7): a pool of **150** per planet on every game, put at the
  cities **near the own camera** (two cities held 116 / 34; when only the guest's ship was put over city 0 with
  `coop.space over`, the guest's game moved 42 of them there, the host's kept its own two cities). Most stand (0.0 m in
  1 s for all 150 right after the landing); a few minutes later some run about at ~5 m/s (15 m in 3 s). Where both games populate the same city, 123-145 of 150 are within 3 m of a
  partner, the rest elsewhere, each of its own random size (2.06 / 2.12 ...). So a city only the guest's camera
  went to has citizens in the guest's game only: level of detail, not a desync (the detector skips citizens
  there: worlddiff.py).
* ✔ **Vehicles** (cVehicle, noun 0x18C6DE8, the same class as Civ's): 40 on both games (land 15 / sea 10 / air
  15, all of the player's pol 0x800021CA, purpose 2), ~20 m/s, driven by each game's planner: 25 of 40 were more
  than 15 m from any partner. Moving them as civ.cpp moves its mirrors (spatial +0x34 StopMovement vt 0xEC,
  Teleport vt 0x44 (pos, quat)) every frame keeps 37-40 of 40 within 3 m; sea vehicles were 400+ m from the
  nearest partner of their class.
* ✔ **planetary_artifact** (cPlanetaryArtifact, noun 0x2DD8C42, vtable 0x1472B70, size > 0x660): an item of the
  planet record's list (record **+0x134 / +0x138**, 0x2C bytes each: +0x00 key (u32 instance), +0x04 position,
  +0x10 u16 count, +0x12 u8 item type, +0x14 u32 time (s), +0x18..+0x24, +0x28 u8 flags) made into an object
  when the planet loads (cSimPlanetHighLOD load 0xFF96B0: every item without flag 1/4/0x40/0x80 goes through
  `SporeCoop::Planet_SpawnArtifact` 0xFF5BD0, which calls `cPlanetaryArtifact::LoadFromItem` 0xC74ED0; items of
  type 7 with flag 8, the loot of a destroyed ship or city 0x102BA40, expire after 300 s). On a colony the items
  are of **type 4: the spice each city stores** (key = the planet's spice, e.g. 0x1CA01562 Red; one per city,
  ~30 m from it). `SporeCoop::Colony_UpdateSpicePickups` 0xC82B70 (thiscall-compatible, `ret 4`, the planet
  record on the stack; from 0xC82EE0, which the Space mode's update runs for the active planet when more than
  6 s passed, also in the star system view): for every live city a type-4 pickup when the city's stored spice
  (cCityData +0x1C, FUN_00fd9420) rounds above 0 (made by 0x103AD60), the pickup destroyed when it is 0, the
  count (+0x638) set otherwise; then the record's type-4 items are rebuilt from the live pickups.
* ✔ **Entering a star system collects the stored spice of the player's colonies there** into the hold (the
  guest that jumped away and back had 10 Red spice in its hold and 0.0 in 8 of the 9 cities; the host that never
  left kept 1.2 per city). The next pickup update in that game destroyed the pickups, so its planet showed none
  while the host's showed 9: the detector's `Space:noun_only_host:planetary_artifact`. With the shared empire of
  co-op every game could collect the same spice once (BUG-0537).
* Citizens and vehicles fix (BUG-0490, worldobj.cpp kinds `space_citizen` / `space_vehicle`): a bound copy is put
  where the host's is every frame (its last snapshot moved on with its velocity); a MoveTo hardly moved a Space
  citizen (500 walks in 25 s, 4-10 of 19 still 3+ m off) and a put every 0.25 s lagged 4 m behind the runners.
* Fix (`space_planets.cpp`, MSG_SPACE kinds 80..84): the host's colony cities' stored spice on every game (on a
  change, else every 10 s); a guest's game that takes spice out of a city tells the host, which takes it out of
  its city too; the game's own pickup update does the rest (the host's 9 pickups were gone 10 s after the
  guest's arrival). Not in rivals mode (own empires).
* Earlier guesses superseded: BUG-0479's ticket and the detector's KNOWN table had `planetary_artifact` as a
  ship-scale finding; it is the colony spice.
* The ship size remainder (`Space:scale:ufo` 4.95 host / 3.74 guest after BUG-0479's fix): each game sizes
  every ship by its own camera (both ships 0.922 at zoom 200, 0.664 when the guest's zoom went to 135.8 with
  one wheel notch, the host still 0.922); the partner's ship is always the own ship's size on that screen. Not a
  desync: the detector compares a ship's size relative to the own ship of the game drawing it.
## The mod's ships in a Space save (2026-11-04, fix/w42-space-life)
<a id="space-save-strip"></a>

* ✔ A Space save writes every UFO of the noun list, the mod's too: a guest (Carol, lane 5, GOG 2024) saved
  in the `space` fixture's star system with the host's and Bob's puppets (Defenders of its empire,
  `modes.cpp space_spawn`) and one mirror of a host Defender (`squadron.cpp guest_state`) next to it;
  restarted alone, it loaded the save and had 3 type 6 ships of its own empire, two exactly where the
  puppets stood (lab 20261104-094503). The invincible byte (+0x588) is not kept: they came back as
  ordinary, vulnerable Defenders, each with the AI of a colony defender.
* ✔ Null rule (BUG-0470): with the strip filter writing null references for the 3 ships (6 references:
  base and the ISPSerializable cast), the reload ran 10 s without a fault and with no ship of ours
  (lab 20261104-094827). ModAPI's `cSimulatorSpaceGame::mNPC_UFOs` (+0x78) read as an empty vector
  {begin == end} in that system (3 NPC ships listed): not a list of the system's NPC ships here, so nothing
  is taken out of a list while the save is written (~: not checked on a planet).
* The host's share save (written for a joining guest) holds the other guests' puppets the same way:
  the strip runs on both roles (`space: N ships of ours leave this save`, `save_stripped=` in
  `coop.fleet list`).

## A guest's colonies across a rejoin (2026-11-04, fix/w42-space-life)
<a id="space-kept-colonies"></a>

* ✔ A guest's record-level colony (tech 5, a cCivData of its empire) is gone after it leaves and joins again:
  the rejoin loads the host's share save, which never has it (the allies mirror is undone before every save,
  15.4). Seen: P01460035 tech 5 -> tech 1, no civilization (lab 20261104-095758).
* ✔ The guest's first roster after a join is read in its own world, before the host's world arrives and loads
  (lab 20261104-100007): anything applied from the host's answer to it is lost with the load. BUG-0195's
  restore waits until the guest's Space world epoch moved on since the join.
* ✔ The record-level colony path (`spaceext::colonize_own`, the `allies colonize` test command) applied in
  the freshly loaded host world shows the planet as the guest's colony at once (tech 5, its pol); the host's
  roster of the guest has it as the guest's own within one roster period.

## The fast partner ship in the core: a measuring gap, not a drawing error (2026-11-04, fix/w42-space-life)
<a id="space-fast-ship-track"></a>

* ✔ BUG-0388's "guest ship drawn 20-30 m off its path for 0.2 s" (space_finale_wait, the guest orbiting the
  core's gate at ~200 m/s) is not what the host drew. With the puppet rows carrying the pose the mod set (the
  partner's interpolated state, `extrap`, `pin`): every off row was pinned, interpolated (extrap 0.000 s) and
  drawn exactly where it was set (lab 20261104-100758 #1 and #2, 20261104-101851).
* ✔ The track dumps had gaps: SporeKit cut every command answer at 8 KB (`out_printf`, an 8192-byte buffer):
  of 300 rows asked per call the test got 97, so the guest's own path had a 1.5 s hole every ~0.7 s, and the
  check measured the drawn ship against the straight chord across a hole of an orbit of radius 276 m. Where the
  guest's path was recorded without a gap (98 rows of the same run, up to ~300 m/s by the rows) the drawn ship
  was within 0.17 m of it (out/lane4/tracks of 20261104-101851, offline check).
* Fixed in SporeKit (`kit.fix longout`): one printf may give up to 1 MB. Every other dump read in pages
  (`coop.track`, `coop.npctrack`) lost rows the same way before.

## Lane 5's Sporepedia cache and the host fault at 0xE98DD0 in space_diplomacy (2026-11-04, fix/w42-infra)
<a id="space-lane5-pollination"></a>

BUG-0546 (host fault `UfoGfx_SetVisible+0x40`, data 0x4, about 2 s after the jump to star 004A0014 of the NPC
empire 8000216E "Plushio The 3rd Empire"; lane 5 only).

* ✔ The lanes' game copies are the same: every file of `SPORE-lab/lane4` and `lane5` outside `mods/` and the
  crash / exception reports has the same size (only the deployed sporekit.dll / coop.dll differ). What differs is
  the host's test profile (`SporeKit-test/Spore`): `Pollination.package` (the Sporepedia cache: 2.1 MB on lane 5,
  6.5 MB on lane 4), GraphicsCache, Planets.
* ✔ A/B/A/B on lane 5, the same build (fix/w42-infra): lane 5's own Pollination.package FAILs (host fault 1,
  out/lab/20261104-121214 and -121818, as the three runs of the ticket), lane 4's copy PASSes (-121357,
  -122038). Nothing else changed. The two files are kept in the fix/w42-infra worktree's `out/bug0546/` (not in
  git); lane 5 now has lane 4's copy.
* ✔ Contents (DBBF index, group 0x40656200 = UFOs): both caches hold ~90 UFO records that are only a summary
  (type 0x02D5C9AF); lane 4's also holds 32 complete UFOs 0x29132043-0x29132062 (types 0x02D5C9AF, 0x2F7D0004,
  0x030BDEE3 and the model 0x476A98C7), lane 5's has no UFO with a model (no 0x476A98C7 entry at all).
  (Index layout of the cache: `DBBF`, entry count at +0x24, index size u64 +0x28, index offset u64 +0x38;
  index flags 4 = the third key word constant; an entry is type, group, instance, offset u64, sizes, flags:
  32 bytes.)
* ~ Inferred, not checked in the game: the NPC empire's ships take a UFO from the host's own Sporepedia cache;
  with no complete UFO there the ship gets a null model and UfoGfx_SetVisible reads it (the same fault as
  BUG-0323, there a guest mirror). Whether the game without the mod does the same with such a cache is not
  checked; a player whose cache holds no complete UFO might hit it. A guard (BUG-0323's model check for the
  host's own NPC ships) belongs to the Space packages.

## The ship gfx's model and the game's own null model at 0xE98DD0 (2026-11-04, fix/w42-infra)
<a id="space-ufo-null-model"></a>

BUG-0546, follow-up of [lane 5's cache](#space-lane5-pollination).

* ✔ The game's own bug, not the mod's: one game, no co-op session (`coop.status`: offline), the space_empire
  fixture and lane 5's Sporepedia cache, `coop.space jumpto 4849684` (star 004A0014): fault at 0xE98DD0 (lab
  test space_npc_model with game.ufo_model off failed (retired in 0.7.15, BUG-1138: FAIL run 20261104-130233:space_npc_model)).
* ✔ The path (Ghidra, GOG 2024): `UfoGfx_InitFromUfo` 0xE9B180 (thiscall(gfx, ufo) ret 4) reads the ship's model
  key (0xC37390 on the cGameDataUFO cast 0xB033B403). Only a key of all zeros gets the default
  {0x9D5DB21A, 0x476A98C7, [0x015A8B3C] = 0x40656200}. Then `UfoGfx_SetModel` 0xE9A920 (thiscall(gfx, const
  ResourceKey*, bool bake) ret 8, the bake request via IBakeManager vt 0x4C) asks the model world (vt 0xC) for the
  model and stores it (gfx vt 0x30) only when one is made, and calls `UfoGfx_SetVisible` 0xE98D90, which writes
  [gfx vt 0x2C (GetModel)]+4 without a null check. The gfx object: `Simulator/cUFOGfx`, 0xD8 bytes, made by
  0xE994D0.
* ✔ The keys seen: NPC ships of the empire 8000216E with 29133E22 / 2913505D (type 0x476A98C7, group 0x40656200):
  in lane 5's cache only their summary record (type 0x02D5C9AF), no model record. The NPC empire picks its ships
  from the cache's UFO list; which one varies between runs.
* ✔ The game's default UFO 0x9D5DB21A/0x476A98C7/0x40656200 is not known to the resource manager on the lab's GOG
  2024 install (giving it to SetModel made no model either; the game then crashed at 0xE99524, a later use of the
  null model, and at 0xE9A908).
* Fix (gamefixes, `game.ufo_model`): SetModel with a key the resource manager does not have (`creations::key_known`
  with the model type) gets the default UFO when this game has it, else the last ship model key SetModel had that
  was known (the player's own ship, set up first: 0675F7B2 in the test); SetVisible on a gfx whose GetModel is null
  returns (backstop). Not covered: a ship set up before any known ship in a session (the key is kept, as before).
## Space play: gifts at the session end, partner colonies in own systems, diplomacy while away (2026-11-04, fix/w42-space-play)
<a id="space-play-w42"></a>

* ✔ **A trade gift without its answer when the own session ends** (space_trade.cpp, BUG-0542 of BUG-0196): the receiver adds a
  tool gift or a spice sale in the frame it arrives and answers at once; only a rival offer waits for a click. The
  sender's net::Connection knows whether the partner's side acknowledged the reliable message that carried it
  (`Connection::next_rel_id` before and after the send, `rel_acked(lo, hi)`: no message of that range is left in
  `rel_out_`); checked every frame while connected (the session end frees the peers first). A guest's message goes
  to the host (id 0), which relays it in order, so "acknowledged" there means "on its way to the target".
  Seen (lab 20261104-112227): `hold 2` on the host (added, no answer), the guest leaves: the host has the 5 charges,
  the guest keeps 7 of 12; with `trade.delivered` off the guest had 12 again (20261104-112321): doubled.
* ✔ **Our empire's star systems hold the partner's new colonies too** (space_allies.cpp, BUG-0543 of BUG-0197): in the usual
  session both players start as one empire, so the home system (the `space` fixture's star 4587573 'Fibucius',
  planets 00460035 Madas tech 5 and four free ones) is "mine" in both games; a colony the guest founds on
  01460035 after the join was skipped by the host ("your own star system"). Every loaded cPlanet of that star
  carries the star's pol in its cGameData (vt+0x4C GetPoliticalID: 800021CA on all five, also on the free ones).
* ✔ A record-level colony there without `cEmpire_AddPlanet` (tech 5 + FillPlanetDataForTechLevel only) made the HUD
  update 0x10743D0 (GOG 2024) fault 4 times at 0x107453A (`cPlanet_GetEmpire(active planet)` returned null and
  +0x84 was read; lab 20261104-112528, -112743); with AddPlanet (as the game's own colony and the `allies
  colonize` test command do) no fault (20261104-113000). ~ inferred: the empire lookup for the active planet goes
  through the player's colony list. `cEmpire_AddPlanet` 0xC34FD0 (GOG 2024) is `if player: 0x1022040(rec)` (the
  SpacePlayerData colony list: `+0x20..+0x28` vector<cPlanet*>, found through `RecordToPlanet`, a reference each by
  vt+0xBC / released by vt+0xC0; then `FUN_00fd9c50()+0x188 +0x48 = 0`), `AddStarOwnership(star)`, and message
  0x43F2585 when the player is an ally. The undo before a save takes the planet out of that list again.
* ✔ Restoring such a planet's pol to -1 (as the mirror's undo does for a free star) left the star itself
  ownerless: after `allies remove` the host's home star read emp=FFFFFFFF ("a home star") and the next apply
  skipped every planet (lab 20261104-112743). ~ inferred: SetPoliticalID on a planet of a star sets the star's
  owner. The own-star undo gives the planet the star's pol back.
* ✔ **Diplomacy while a game is out of Space** (space_diplomacy.cpp, BUG-0544 of BUG-0194): partners' events and state changes
  arriving while `in_space()` is false (an editor or an adventure entered from Space: the Space world lives on)
  were dropped by the inbox task. A guest asks for the host's table on its way back, so only the host lost them,
  and the host's next periodic table then removed the change from the guest that made it too (its 8 s guard had
  run out). They now wait in the Space world they arrived in (`spaceext::world_epoch`) and are replayed when the
  game is back in Space; the host sends no periodic table while such changes wait.
* ~ Inferred (2026-11-04): the trigger needs the profile's caches together. Lane 4 with lane 5's
  Pollination.package copied over did not hit the case (no ship needed the guard, out/lab/20261104-130333);
  probably its GraphicsCache.package holds those ships' baked models. Lane 5 hits it every run.

## The guest's Space money in the detector (2026-11-05, fix/w44-world-state2)
<a id="space-money-unsynced"></a>

BUG-0595. ✔ (observed, rel/0.7.7 lab 20261105-015350 campaign_space) The detector's "money 100000 on the host, nan on
the guest" was a parse: a guest's `coop.wstate` prints `st res money=100000(unsynced)` until the host's first total
after its arrival in Space (shared::brief); the guest's game had 100000, the host's too (the guests' trace lines of
the same second). worlddiff.State reads the number before the suffix (and keeps the unsynced names in
`res_unsynced`). Not a desync of the game.

## The cities' decorations differ per game (2026-11-06, fix/w45-world-objects)
<a id="space-city-ornaments"></a>

GOG 2024 addresses (dc04aee5). Kind `city_ornament` of mods/coop/worldobj.cpp (BUG-0541), switch `wobj.city_ornament`.

* ✔ The "9 ornaments by one colony city" are a city's decorations: noun 0x18C88E4 with the model instance 0x2AE5BA7 at
  obj +0x228 (its group at +0x22C). City_MakeDecorations 0xBE6A50 thiscall(city, bool effect) ret 4 makes 3 groups (the
  keys at city +0x528, 0xC each) x property 0x6414D84 (3) = 9: CreateInstance(0x18C88E4), the model 0xC6F910
  thiscall(obj, instance, type (city vt 0x4C(group)), group) ret 0xC (+0x228 / +0x22C, then obj vt 0x48(type)), pushed
  to the city's vector +0x308..+0x310, placed by 0xBD97B0 thiscall(city, obj): a free layout slot (0xAFACF0,
  cLayoutSlot::SetObject, slot +0xC, the planet's up there 0xB7F2E0) else the city hall. Callers: the city setup
  0xBE7D40 and 0xB90DA0 (a callback whose address 0xB9D970 stores; it skips a city whose combatant vt 0x58 says so).
* ✔ Which cities have their sets differs per game and per load: on the `space` home planet (9 cities) 5 to 86
  ornaments of this noun per game (5 of model 0x65658D2 are other objects and always matched); stable for a minute;
  the host's ship over a bare city for 25 s made none (not the camera's level of detail); the groups of one city
  differ too (0x6F8212CA on the host, 0x6F8212C8 on the guest). Lab 20261106-044822 (9 on the guest only),
  -045215 (9 at city 0 on the host only, 9 by another city on the guest only), -045654 / -050420 (3 landings, every one
  different).
* ✗ Not the planet record: the planet load 0xFF96B0 makes an ornament for record items with flag 0x80 (model
  0x345BD5D, group 0x1A4F418E, CreateInstance then 0xC6F910, spatial +0x70 vt 0x38 / vt 0x3C with 0xB7F2E0), but no
  ornament of that model was on the home planet in either game (lab 2026-11-06, `coop.wobj raw 18C88E4 3000 576`).
* ✔ Remove like City_RemoveTurret 0xBE21C0: Layout_ClearObject 0xAFADD0 thiscall(city +0x4B4, obj), DestroyInstance,
  VectorPtr_EraseValue 0xD5AA90 cdecl(&vector, &obj) (Release of the vector's reference).
* ✔ Fix: the host sends its decorations (the 56 nearest the guest's ship, one packet); a guest's binds within 1.5 m,
  else its nearest unbound one anywhere is moved there (position and the planet's up); a host city set the guest
  lacks is made on the guest's nearest bare city (City_MakeDecorations, then moved); a guest's decoration left
  without a partner is removed. PASS lab 20261106-050848 (3 landings: sets=2 removed=45 relocated=39, no fault), FAIL
  with the switch off lab 20261106-050420. ~ The model variant (group) stays the guest's own.
* ~ Civ cities run 0xBE6A50 too; the kind is Space only (no Civ detector row, not tested there).

## A guest's own cargo hold across a rejoin (2026-11-07, fix/w46-space-items)
<a id="space-kept-hold"></a>

BUG-0678 (player report: "when players log back in, their items disappear and the host's items appear").
GOG 2024 addresses (dc04aee5).
* ✔ (code) The hold is the game's `cPlayerInventory` (`cSimulatorSpaceGame +0x40`, 7.7), saved with the world.
  A joining guest always loads the host's share save (world.cpp `share_with`, one peer), so after a
  rejoin (or any load of the host's world in a session) its hold is the host's: its own tools,
  charges, spice and cargo are gone. Nothing in the mod synchronised or kept a hold before 0.7.10;
  money is not affected (one shared budget, shared.cpp).
* ✔ (objdump) GOG 2024 `cPlayerInventory` vtable is **0x1494D70** (ctor 0xFF5040; 7.7's 0x14958A0 is
  GOG 2016). Slots: +0x5C 0xC873D0 count, +0x60 0xC873E0 GetItem, +0x64 0xC87400 FindItem, +0x7C
  0xFF40B0 TakeItem, +0x80 0xFF4780 AddItem, **+0x88 0xC875B0 = number of type-3 items (all cargo
  slots)**, +0x8C 0xC87560 free ones, **+0x94 0xFF39E0 AddCargoSlots(n)** `ret 4` (appends n new
  type-3 items, posts 0x5E793B4), +0x98 0xC87630 IsSlotFree(slot) `ret 4`.
* ✔ (objdump) Cargo slots are items of their own (type 3, +0x10 = 1); a cargo item's **+0x2C** points
  at the slot item it fills (IsSlotFree compares it).
* The fix (`space.keep_items`, space_trade.cpp K_INV 77 / K_INV_KEPT 78 / K_INV_DONE 79): the guest
  sends its hold (type, key, count, charges; slot count) when it changes; the host keeps the last one
  per player name for its Space world (memory only, like the kept colonies of
  [space-kept-colonies](#space-kept-colonies)); the first hold of a world the guest loaded from the
  host is the host's copy, so the host answers it with the kept one and the guest makes its hold that:
  items it does not have leave (TakeItem whole or the surplus), slots it bought come back
  (AddCargoSlots; never fewer), tools by AddItemByKey (a few passes: upgrades need their base tool)
  with their charges (AddAmmo / ConsumeAmmo), spice by CreateTradingObject + AddItem, other cargo
  stacks by their count +0x10. A first join keeps the save's hold, as before.

## The ship gfx factory and a ship without a model outside Space (2026-11-07, fix/w46-advance-reg)
<a id="space-ufo-gfx-null"></a>

BUG-0686, a follow-up of [the null model](#space-ufo-null-model) (BUG-0546). The campaign's Creature -> Tribe
advance faulted the host at 0xE99524 (data 0x4) on lab lanes 2 and 3 (lab 20261107-171750, -175737-2).

* ✔ 0xE99524 is in `SporeCoop::UfoGfx_Create` 0xE994D0 (93 bytes; slot 2 of the ship gfx vtable 0x1486F6C, entry
  at .rdata 0x1486F74; thiscall(any, cUFO*) ret 4, ecx not used): `GeneralAllocator::new_(0xD8, "Simulator/cUFOGfx")`,
  `UfoGfx_ctor` 0xE993A0 (thiscall(mem) -> this; vtables at +0 0x1486F6C, +0x34 0x1486F5C, +0x3C the message
  listener 0x1486F4C), vt 0x24 (`UfoGfx_InitFromUfo` 0xE9B180) with the ship, then `if (GetCurrentGameMode() !=
  0x1654C10) GetModel()->+4 |= 0x20`: no null check. Crash reports label it `UfoGfx_SetVisible+0x794`.
* ✔ `UfoGfx_HandleMessage` 0xE9A7A0 (thiscall(listener = gfx + 0x3C, id, data) ret 8): message 0x604C6F4 writes
  the ship's scale into GetModel()+0x18 without a check (the later fault 0xE9A908 data 0x18 of 20261107-175737-2,
  86 s after the first, during the evolution cinematic); 0x6834927 plays an effect at the ship.
* ✔ When a model is made: the model world (vt 0xC) makes one for a ship whose Pollination record is only a summary
  (type 0x02D5C9AF) when GraphicsCache.package holds its bake (group 0x40656200, types 0xE6BCE5 / 0xB1B104 /
  0x2F4E681C): no model and the fault when it has none. Lane 2's host profile on 2026-11-07: 123 UFO summaries,
  no complete UFO, 20 baked; the two crash keys 290FD328 and 290F9F22 not baked, 290F6D76 (no fault in two other
  runs) baked. Lanes 4 and 5 hold 32 / 34 complete UFOs (no "not in this game" line there: inferred, the visit
  picks a complete one when the cache has any). Lane 3: 92 summaries, 0 complete, 2 baked.
* ✔ game.ufo_model (BUG-0546) does not help here: it substitutes the default UFO (not in the GOG 2024 lab install)
  or the last known ship key, and a Creature game has none ("none known, kept").
* ✔ Reproduced: `coop.drama start 2` (the Creature Drama Manager's UFO visit) on a host with lane 5's BUG-0546
  cache faults at 0xE99524 on the first visit with the campaign's call stack (lab 20261107-185421,
  `SPORE_FIX_OFF=game.ufo_gfx`).
* ~ The campaign's visits start a second after the evolution vote opens (4 of 4 campaign_tribe runs with a visit):
  inferred, the stage's end (the brain bar full) is what starts it. The vote itself is not needed: the test starts
  the visit with no vote.
* Fix (gamefixes, `game.ufo_gfx`): the factory is done the game's way by the mod (new, ctor, InitFromUfo, the flag
  only on a model); the listener skips 0x604C6F4 on a gfx without a model. Such a ship is not drawn. Counters in
  `coop.status` ("ship gfx made without a model N (their messages skipped N)").

## A ship's copy lies on its path, not where its speed at the read puts it (2026-11-07, fix/w46-v2-civ-space)
<a id="space-copy-on-path"></a>

BUG-0547 (the sync-check's `p0 46.2` / `p0 50.0` MISMATCHes). Lab lane 9, `tools/tests/coop_space_fast_sync.py`.
* ✔ (runtime) The ship's velocity the state carries is the locomotive's +0x1C8 (modes.cpp space_fill). On the home
  planet of the `space` fixture W pulses with turns reach 300-340 m/s (`drawn_v` of the guest's trace).
* ✔ (runtime, lab 20261107-205734, -210209, -211254, -212524) On a local lane (rtt ~25 ms) long full-thrust pulses,
  S braking, zooms (the ship's height, 7.10 above) and a disabled guest gave no difference at all in ~600 checks at
  1 s: at a steady speed the copy is where `speed x (0.2 s + rtt)` puts it (BUG-0378's slack holds).
* ✔ (runtime) The copy was off that place only while the ship's speed changed within the moment, or the state came
  late: during play_space's rescue flight (`Player.rescue`, lab 20261107-211833: 35.5 m from the ship, 0.0 m from
  its path 0.29 s back, slack 15.5 m) and over a player's network with latency spikes (lab 20261107-213732,
  -214244: 49-270 m from the ship, 0.0-9.9 m from its path 0.41-0.81 s back, slack 24-191 m). In every case the
  copy lay on the path the ship flew: what the guest saw was the host's flight a moment late, not a desync.
* The sync-check now keeps the host's own path (every frame, 2.5 s) and takes a p0 difference back when the guest's
  copy is within the player limit (10 m) of the path's last 1 s plus the guest's round trip (`sync.own_path`). The
  guests' own keys keep the speed slack: the host's copy of a guest is older than the guest's own position, the
  host has no path of where the guest is now.
## The partner's ship health on the other game (2026-11-07, fix/w46-k2a-state-b)
<a id="space-partner-ship-health"></a>

* ✔ BUG-0697 (class BUG-0419): space_fill sends the ship's cCombatant health (+0x540 = combatant +0x38) and max
  (+0x534 = combatant +0x2C); space_drive wrote the puppet's own max into its health every frame, so the partner's ship
  was always drawn at full health. Now the partner's share of its max on the puppet's max (another design: another
  max), at least 2 %: this game never kills the puppet, the partner's game decides its ship's fate (disabled, rescued,
  destroyed). `coop.fix drive.space_hp off`: full health. Lab: a 40 % hit on either ship shows 0.60 on the other game's
  puppet (`coop.puppet hp`), 1.00 with the switch off.
* Contracts: see docs/re/host-centric.md#host-centric-away-credits (rewards owed outside Space, the contract clock).

## The host's NPC ship shots on a guest (2026-11-08, fix/w46-k56-space)
<a id="space-ship-shots"></a>

BUG-0677 (detector: `Space:host_only:default_beam_projectile`). GOG 2024 addresses (dc04aee5).
* ✔ (runtime, lab 20261108-020128) In a star system the host's ambush pirates (type 8) spawned next to the ships and
  shot once by the host (coop.fleet shoot) made no FireTool call in 45 s: no fight there. On a planet (space_empire's
  colony 01460035) the same pirates and raiders fought at once: the host's FireTool hook saw 770 shots that left in
  45 s, from the ships the host lists (none untracked).
* ✔ (code) A guest's mirrors never fired: h_FireTool returned 0 for every mirror owner (by design since 0.6: the host
  decides the fights). Only the hits came over (MSG_UFO_DAMAGE).
* ✔ (runtime) A mirror spawned with SpawnUFO has the NPC weapons of its type: the weapon the host's ship fired is found
  by its slot (ufo +0x790 mpNPCWeapon .. +0x7A4 abduct, six pointers) in the mirror, and the game's FireTool (owner =
  mirror +0x34, the target's +0x34) made the projectile in the guest's game: 761 of 770 shots fired, none refused.
* ✔ (runtime) The copies' projectiles hit things in the guest's game (760 hits seen in 45 s, mostly the host's ship's
  puppet, the pirates' target): the attacker the projectile passes to TakeDamage is the mirror's combatant (+0x508).
* Fix (`space.shots`, squadron.cpp): the host counts its listed NPC ships' shots that left (FireTool true: weapon
  slot, aim, target kind: a listed ship, a player's ship, a noun near a place, or one the guest cannot find) and sends
  the last second's list every 0.2 s (at once after a new shot, at most every 0.05 s) in MSG_UFO_STATE with chunk 0xFE,
  chunks 0 (an older guest drops it: chunks 0 fails the cycle check). The guest fires the mirror's own weapon of that
  slot that many times, at the same target (aim moved by the target's offset in its game), never at a target it does
  not have (BUG-0534: the weapon update reads a shot's target without a check), and stops the weapon (OnMouseUp) when
  the list no longer has the ship. A mirror's hit on anything (the own ship, puppets, posse, mirrors; civ.cpp
  cosmetic_hit: buildings) is dropped; a hit without an attacker on the own ship within 1.5 s of a copied shot at it is
  dropped too (an area's tick). Counters: `coop.fleet list`, line `space shots:`.

## The limits of the kept hold: local record, slots, plant / animal / artifact cargo (2026-11-08, fix/w46-k56-space)
<a id="space-kept-hold-limits"></a>

BUG-0679, after [the kept hold](#space-kept-hold). GOG 2024 addresses (dc04aee5), objdump.
* ✔ `cSpaceInventoryItem` (0x7C bytes, ctor 0xC877F0, vtable 0x14734D8, "Simulator/cSpaceInventoryItem"): +0x10
  count, +0x14 type (the ctor sets 2), +0x18 price, +0x2C the slot it fills, +0x30 its property list, +0x5C..+0x64 the
  item key (vt+0x14 0xAC0A80 SetItemID copies 12 bytes there, vt+0x18 0xB1F900 returns &+0x5C), vt+0x24 Clone.
  0xC87980 thiscall(item, props) ret 4 sets the property list and reads it.
* ✔ CreateTradingObject 0x103A490: new item, the property list (instance, group 0x34D97FA) through the resource
  manager 0x67DDF0 vt+0x2C, SetItemID, type 4, count, price, 0xC87980.
* ✔ The mission reward code (0xC534E0..0xC53680, kinds 0x23DA98FF animals, 0x19EC2C8B artifacts, 0x69412983 /
  0x3E994B2B animals of the other kind) shows the game's own factory per cargo type, each followed by
  `cSimulatorSpaceGame::Get()` 0x1002A70 -> 0xA1ACE0 (the inventory) vt+0x80 AddItem(item, 0, 1) and Release:
  * animals (type 1, or 6 with the flag): `AnimalCargo_Create` 0xAC0C00 thiscall(ecx unused, out, &species key,
    count, flag) ret 0x10: cSpeciesManager (0x401090) GetSpeciesProfile 0x4DF5C0 (none: out untouched), a
    cAnimalCargoInfo (0x80 bytes, vtable 0x1459C20, the profile at +0x7C), key = profile +0x504;
  * plants (type 0): `PlantCargo_Template` 0xB90560 thiscall(cache 0xB3D520(), &species key) ret 4 returns a cached
    cPlantCargoInfo (0xA4 bytes, vtable 0x1465728; built by 0xB901F0 from the species profile), then its Clone
    (vt+0x24) ~ (the template's vt+0x24 not disassembled);
  * artifacts (type 5): `ArtifactCargo_Create` 0xC87A60 cdecl(out, key by value): type 5, property list (instance,
    group 0x37D494E; the game's packages hold 11 of them, e.g. 0x10D5D4D3).
* ✔ `RemoveItem` 0xFF3FD0 (vt+0x78, thiscall(item) ret 4 -> bool): 0xC87F10 erases the item pointer from +0x34,
  releases its +0x2C slot reference, clears the selection, posts 0x5E793AD / 0x57F3749. A free cargo slot (type 3, no
  item points at it: IsSlotFree vt+0x98) goes with it as a plain erase.
* Fixes: `space.keep_items_slots` (the free slots beyond the own count go), `space.keep_items_cargo` (the factories
  above), `space.keep_items_local` (the guest's own record per host world: `<AppData>\Spore\SporeCoop\holds\<crc32 of
  "host name|planet file">.txt`, written at most once a second when the hold of a world that is its own changes, also
  after the session ended while that world is open; read 2 s after a world loaded from the host appears and applied
  at once; the host's kept copy is then not used). Tests start without a record (twoinst forget_holds, `coop.space
  trade forget`).
* Not covered: a guest that joins under another name, or plays the same host world from another PC (the record is
  per profile; the host's kept copy still helps while the host runs).
## The sky of a planet between the players (2026-11-08, fix/w46-k8-open)
<a id="space-planet-sky"></a>

BUG-0712. GOG 2024, lanes 4 / 5.

* ✔ (runtime) on a Space planet each game has its own time of day object (TimeOfDay_GetObject, the orientation at
  +0x10, as in the other stages); on space_empire's colony planet the two games' skies stood 166.5 deg apart and did
  not move in 30 s. wsync's sky row (SetOrientation + TimeOfDay_Apply) applied on a guest in Space brings it to the
  host's within a second (`wsync.space_tod`, only while both are on that planet).


## Mirror models: a key of zeros, the host's own ship designs (2026-11-08, fix/w46-k2b-content-b)
<a id="space-k2b-mirror-models"></a>

BUG-0723 / BUG-0724, children of the content class BUG-0424 (`squadron.cpp`, guest side of the ship mirrors).

* ✔ (runtime, lab 20261108-031320) A mirror spawned with `SpawnUFO(type, &pol, {0, 0, 0})` gets the gfx default UFO
  9D5DB21A/476A98C7/40656200 (UfoGfx_InitFromUfo 0xE9B180), which the GOG 2024 install does not have: the BUG-0546 guard
  (`game.ufo_model`) then draws it with the last ship model it had, the guest's own ship 0675F7B2 (two pirates as the
  guest's ship); without the guard the fault at 0xE98DD0.
* ✔ (runtime) The model the game itself gives a raid without an attacker empire, cPlayer +0x1280 (cGameNounManager +0x74,
  see #space-npc-model above, 0xC5C8F3): 067256EA/476A98C7/40656200 on the space fixture, a model this game has. A key of
  zeros now takes a local ship model of that empire, else this one, else no mirror (`fleet.zero_key`).
* ✔ (runtime, lab 20261108-032213) The host's empire's ships name the host's own ship creations by My Creations ids; with
  a creation of the same id the guest's game drew the guest's (BUG-0647's class). Every non-zero key now goes through
  `creations::host_design(key, kMkUfo)` first (`fleet.host_designs`): the host's records under a key of ours (the mirror
  waits for the answer, `design_waits=`), "not mine" for a premade or Sporepedia key. Mirrors never reach a save
  (#space-save-strip, BUG-0522).
* Test hooks: `coop.fleet fakemodel zero` (the host sends keys of zeros), `fakemodel 2 <inst>` (one instance for all).
* CORRECTION? (2026-11-08, fix/w46-k2b-content-b, to check): #space-city-ornaments reads "the 3 keys at city +0x528,
  0xC bytes each"; `coop.creations objmodels` read city +0x528 + 0xC * i on the Civ fixture civ_npc (lab
  20261108-033541) and found pointer-like values (102F9F24/102F9F26/0, 41524103/C3815C41/0), no resource keys. Not
  checked on a Space colony city; not used by any code of this branch.
* ✔ (runtime, lab 20261108-043549 / 044742 / 044523) A host ship whose model key the guest lacks and whose empire has no
  ship on the guest (a pirate) had no mirror at all (BUG-0323's "no mirror yet"): the lab's sync-check gate found the
  host's ship missing on the guest. It takes the raid model as its last fallback too (`fleet.zero_key`).
## The tutorial lock and how it ends (2026-11-08, fix/w46-g4-tests)
<a id="space-tutorial-lock"></a>

BUG-0181. GOG 2024, Ghidra:
* ✔ cMissionManager (Get 0xFEB880 = [0x16DAC64]) serializer table 0x1396A80: +0x16 mbFirstCommunication,
  +0x17 mbFlightSchoolFinished (get 0xFEB900, set 0xFEB8F0), **+0x18 mbMission201Finished** (get 0xFEB920, set
  0xFEB910; the getter is code-folded, ~90 callers of other classes), +0x5C mTutorialMissionStates,
  +0x80 mTutorialTargetPlanetKeys, +0x94 mTutorialSpeciesIDs, +0xA8 mTrackedMissions, +0xC8 mRecentNPCMissions,
  +0xD4 mRecentColonyMissions.
* ~ The galaxy travel check 0xFFC780 (thiscall(player UFO, star) ret 4 -> bool): while +0x18 is 0 only the home
  star and the target star of mission 0x7BDBB97D (Story201, Cast 0x422227E) pass, so the red "Distance" refusal
  of space_empire (docs/06-testing.md 6.15) is this lock, not the drive range; afterwards the range (0xFFC6A0).
* ~ The Story201 mission class (vtable 0x146FDE0, ctor 0xC5F340): OnCompleted (vt +0x94) 0xC5F780 clears star
  flag 0x40000, calls 0xBB9DA0 and sets +0x18 = 1. The galaxy-entry handler 0xFDABE0 plays SPG_EnteredGalaxy_201
  while +0x18 is 0.
* ~ The release cheat `spaceCreate` ("unlocks and recharges creation tools while playing in space",
  App/cToolChargeCommand, ParseLine 0xB5FF40, registered at 0xB63115 next to moreMoney): needs the
  interplanetary drive 0x4133FE05 ("Advance further in the game..." otherwise), clears
  [cAppModeSpace+0x188]+0x48/+0x49 (?), sets +0x17 and +0x18 to 1, adds or recharges (AddAmmo 5) the tools
  of prop 0x68C20E1 (prop file 0x30608F0B / 0x59252EE9). The `tool` developer cheat (0x10234D0) also sets +0x18.

## The tutorial lock at runtime: spaceCreate and galaxy clicks (2026-11-08, fix/w46-g4b-coverage)
<a id="space-tutorial-lock-runtime"></a>

BUG-0181, lane 3 (GOG 2024), runtime of docs/re/space.md#space-tutorial-lock:
* ✔ `coop.space tutorial` on `space_empire`: `first_comm=0 flight_school=1 m201=0`, the Story201 mission object
  (GetMissionByID 0x7BDBB97D) found, state 3 (active). The guest's game (it loads the host's save) has the same.
* ✔ The release cheat `cheat spaceCreate` sets m201=1 at once (flight_school stays 1); the Story201 mission object
  keeps state 3 (the game never completes it). m201=1 survives a save and a load (fixture `space_free`).
* ✔ `spaceCreate` **removes the interstellar drive** (tool 2569FAE8) from the inventory while it adds or recharges
  the other tools (37 tools afterwards, the drive upgrade 4, energy upgrade 5 and the colony tool stay):
  `coop.space empire` says `drive=0`. The galaxy view and galaxy flights to nearby stars still work without it.
  `space_free` adds the drive back (`coop.space tool add interstellardrive`).
* ✔ With m201=1 a real galaxy click on an unowned star 0.7-1.2 units away flies the ship there (galaxy position
  at the star within ~10 s, both host and guest); with m201=0 (`space_empire`) the same click leaves the ship at
  home (the red "Distance" refusal), on the host and on the guest: each game checks its own mission manager.
  So the refusal of docs/06-testing.md 6.15 is the tutorial lock, not the drive range (`space_free`, lab
  20261108-060412 locked, 20261108-060655 free).

## Selling spice to an NPC store at runtime (2026-11-08, fix/w46-g4b-coverage)
<a id="space-npc-store-runtime"></a>

BUG-0199, lane 3 (GOG 2024), `space_empire` (contact with 80001FCC, home star 0046102D):
* ✔ Recipe by clicks (1440x1080) in the empire's system (`coop.space jumpto 0x0046102D`): the comm tab above the
  empire's card (288, 914) opens its greeting; the first answer (720, 725, "Salutations! There is something I'd like
  to discuss...") opens the menu Trade (420, 744) / Repair / Recharge / Missions (838, 754) / Diplomacy (838, 814);
  Trade shows the store's items on top and the cargo below (first cargo slot 327, 760 with count and the store's
  price); a click on the cargo slot selects it (amount 1/20, price), Sell Item (1063, 884) sells one unit; Goodbye
  (424, 882).
* ✔ The sale is the game's own: the seller's cargo count falls by one and its money rises by the price at once; the
  other game's shared money follows within a second (shared.cpp; a guest's earning through MSG_RES_ADD).
* ✔ Each game has its own store for the same empire: the guest's paid 281 and the host's 4,779 for one Red Spice in
  the same session (another session: 6,747 on the host). BUG-0747.
* ✔ Missions by clicks: in the same menu, Missions (838, 754) answers "You want to work for us?" with one answer
  ("I yearn to feel the solar wind at my back. Any missions?", 720, 725); the empire then offers one mission (a
  mission noun of state 0 appears at once: `coop.space allies missions`, e.g. id 2AB57FAC giver 80001FCC reward 0
  flags 88) with "Tell me more..." (720, 725) / "I'm not interested right now" (720, 756). In the run of
  2026-11-08 the offer was a Galactic Adventures mission ("Beam Down?" after "Tell me more"); declining it removed
  the mission noun, and asking again gave "Check us later" (no new offer for a while).

## The NPC store's random wants and prices, seeded per planet (2026-11-08, fix/w46-b1-space)
<a id="space-npc-store-seed"></a>

BUG-0747, Ghidra on GOG 2024 (both functions at the same addresses as GOG 2016):
* ✔ `cSpaceTrading::GenerateNPCStore` 0x103E8F0 (thiscall, ret 8) keeps the stores in a vector at trading +0x48 (at most
  5: the oldest is dropped), one per planet (store +0xC = the PlanetID); a store older than 1,800,000 ms of game time
  (0xBC3300) is dropped and made again. A new cNPCStore (0xC0 bytes, ctor 0x103CF30) gets +0x9C of the trading object =
  its index, then `SporeCoop::cSpaceTrading_FillNPCStore` 0x103CD10 (thiscall(trading, own spice key) ret 4).
* ✔ The fill: `BuildSpiceCommodities` 0x103C950 (fills the spice list +0x20 only when it is empty), a Fisher-Yates
  shuffle 0x103B3F0 of that list **in place** with RandomInt on the global generator 0x1601760 (so the order depends
  on every store made before), then the first 3 spices that are not the planet's own go to store +0x60 (keys) with
  price store +0x9C = value x difficulty x {0.6 .. 3.0}[RandomInt(10)]. Only caller: GenerateNPCStore at 0x103EB08.
* ✔ So two games made different stores for the same empire. The mod (`space.store_seed`, spacecoop.cpp h_StoreFill)
  sorts the spice list by key and runs the fill on the private generator of the planet seeding (BUG-0123) seeded from
  the PlanetID, in a session only; log line `space: the NPC store of planet <id> seeded (<seed>, <n> draws): wants
  <key> <price>, ...`, counter `stores_seeded=` in `coop.space`.
* ~ Limit: a store made again after 30 min of game time is the same store (the seed is only the planet); a store the
  host's game made before the session (a load does not keep the stores: not checked) is not the guests'.

## A guest's own ship on the host: no lag on its path in two-player runs (2026-11-08, fix/w46-b1-space)
<a id="space-guest-ship-path"></a>

BUG-0758, lane 6 (GOG 2024), `coop_space_fast_sync_guest.py` on `space` (the guest flies, the host checks):
* ✔ The host's copy of a guest's own ship (key p<guest>) and the guest's digest travel the same link: the host
  compares its copy when the guest's digest arrives, and the states that put the copy there came over the same
  connection at the same time. So the copy is only the interpolation delay (0.1 s) and a send interval behind, unlike
  the guest's copy of the host's ship (a round trip more: BUG-0547, docs/re/space.md#space-copy-on-path).
* ✔ Measured: 0 differences of p1 in 79 + 104 + 93 + 246 checks (lab 20261108-142942, -143539, -144036, -144435):
  pulses at 350-840 m/s drawn speed, full reversals with a check asked for at 0.05-0.6 s into the turn, a 300 ms
  latency spike pattern on the guest's link, the host at 12 fps (SPORE_FPS host:12), the guest's ship disabled at
  full speed with checks right after. The forced 100 m shift on the guest's digest is still a MISMATCH every time.
* ~ So the campaign's `p1 79.8` / `p3 30.2` (4 players, 0.7.11 final check) are not this lag: both persisted over the
  recheck 3 s later, the second with the guest's ship at 1.5 m/s; both came while the host waited to share its world
  with a player who had just joined (`share_wait=planet`). Not explained.
* `sync.own_path_guests` (diag_sync.cpp guest_path_check): the host keeps each partner's path from the states it
  received (every new state by sender time, the last 2.5 s) and takes a p<guest> difference back only when its copy
  lies within the player limit of that path's last 1 s + rtt and the guest's own position within the limit plus its
  speed slack. It logs a detail line for every p<guest> difference: `sync-check: p<id> <d> m from the guest's ship,
  the host's copy <d> m from its path of the last <s> s (nearest <s> s ago), the ship <d> m from it, slack <d> m:
  on its path, no difference (BUG-0758) | off its path`; counter `guest_path_saved=` in `coop.diag sync`.

## Terraforming deltas need the planet's terraforming flag (2026-11-08, fix/w46-b1-space)
<a id="space-terraform-flag"></a>

BUG-0749, Ghidra GOG 2024 + runtime lane 6 (`space_free`, planet 01460035):
* ✔ `cTerraformingManager::AddAtmosphereDelta` 0xBBC4B0 (thiscall, ecx unused, args planet, float; ret 8) adds to
  `[planet +0x154] +0x1FD4` (the planet's terrain data; temperature pending +0x1FD8). Its only caller is
  `cToolStrategy::OnHit` 0x10593B0 (0x1059586, then AddWaterDelta and AddTemperatureDelta).
* ✔ The terrain tick 0xC83280 integrates the pending deltas into the planet record (0xC7FC50: record +0xB0 atmosphere,
  +0xB4, and +0xB8 follows) only while the data's flag **+0x2030** is on, in Space; when the change is done
  (0xC7EFF0) it clears the flag and the pending deltas. `SporeCoop::PlanetTerrain_SetTerraforming` 0xC7E490(data, on)
  sets it; the tool path 0x1050BC0 (at 0x1051035) switches it on for the active planet.
* ✔ So a partner's relayed deltas (spacecoop.cpp apply_terra) waited in +0x1FD4 and the partner's planet never
  changed: with `space.terra_apply` off, the host's Atmosphere Generator moved its record b0 0 -> 0.103 while the
  guest stayed at 0.000 with terra_got=1 (lab 20261108-151748). The mod now switches the flag on with the received
  deltas (`terra_enabled=` in `coop.space`); the guest then follows the host within a few hundredths (0.040 / 0.042
  after 8 s, lab 20261108-152042). The same for `coop.space terra` on the guest itself: a delta without the flag
  does nothing.
* ✔ Tools: `space_free`'s inventory (`spaceCreate`) has no atmosphere tool (the atmosphere tab W-266 is empty);
  `coop.space tool add 0x931426A0` (Atmosphere Generator) / `0xA1C9D86E` (Ice Comet) add one charge each, shown after
  another tab is opened. Palette open: tabs at y = H-151 (main W-426 ... atmosphere W-266, sculpting W-226, colouring
  W-186, cargo W-146); the added tools sit in the second row (first slot 1014, 1011). Sculpting (9 tools) and
  colouring (8 + reset) are not relayed at all: BUG-0763.

## A colony's city planner in Space, by a guest (2026-11-08, fix/w46-b1-space)
<a id="space-colony-planner"></a>

BUG-0751, lane 6 (GOG 2024), `space_empire`, home planet 00460035 (9 cities of the player's empire, 12 plots each, all
taken):
* ✔ The planner opens by a click on a city once the ship is over it (`coop.space allies cities` dist under ~300 m,
  the city's screen point): the same cCommunityEditor as in Civ (`coop.civ planner`: editor and city set). The palette
  is the Civ one: the house tile at (123, 385), the green check at (1412, 1054); the camera is at ground level.
* ✔ A house dragged onto a free plot (screen point from `coop.civ slots s<i>`) is built and paid at once: the shared
  money fell by $1,600 on both games (shared.cpp). AddBuilding is called from the planner's return address
  `SporeCoop::CityPlanner_AddBuilding_Ret` as in Civ, but **the new building's position reads (0 0 0) at that call**
  (the slot places it afterwards).
* ✔ Before BUG-0751 nothing reached the host: civ.cpp is off outside Civ (`active()`) and a Space city has no host
  index. Now (`civ.space_planner_send`) the guest sends `CMD_SPACE_BUILD {place, noun, city position, position}` in
  MSG_CIV_CMD; the host, on the same planet, finds its city within 60 m of that position and builds the same noun into
  a free slot (`build_in_city`, not paid again). Another planet on the host: logged and counted (`space_planner:
  away=` in `coop.civ`), not built (the planet's cities exist only while it is the active planet).
* Test commands: `coop.civ scities` (every city of this game as s<i> with its position and building count; the order
  matched between host and guest on 00460035), `coop.civ buildings s<i>`, `coop.civ slots s<i>`, `coop.civ unbuild
  s<i> <k>` (cCity::DestroyBuilding 0xBE3530: a free plot for tests).

## NPC missions by the comm screen: the Galactic Adventures intro first (2026-11-08, fix/w46-b1-space)
<a id="space-npc-mission-offer"></a>

BUG-0750, Ghidra GOG 2024 + runtime lane 6 (`space_empire`, `space_free`):
* ✔ `cMissionManager::ChooseMission` 0xFEEBC0 (thiscall(mgr, cEmpire* giver, cPlanetRecord*) ret 8): for an NPC
  empire it first offers the Galactic Adventures intro mission **0x2AB57FAC** ("Tell me more..." -> "Beam Down?",
  reward 0, flags 0x88) while that mission's entry in the manager's map is not in state 2/3, then a weighted pick of
  the NPC mission table (mgr +0x34, 0x38-byte rows, first dword the mission id); mgr +0x1C overrides the pick.
  `HasMissionsAvailable` 0xFEE260 gates it: fewer missions than mgr +0xE0, the planet not in the cooldown list
  mgr +0xC8 (0xFEC730: "Check us later"), the relationship over a threshold. Declining an offer puts that planet on
  cooldown and does not end the intro: every empire offers 2AB57FAC again.
* ✔ The intro completed by its own SetState(5) (`coop.space allies missions done <ptr>`) ends it: the next empire
  asked (80001F53 at 00460038 on `space_free`) offered a regular mission (id 478C8F3D, reward 30,000, flags 0x80).
  Its answers by clicks: "Tell me more..." (720, 725), then the accept answer (720, 725): state 3. Completed by
  SetState(5): the guest's money +30,000 and the host's shared money +30,000 (shared.cpp).

## Fork notes: adventures (2026-11-10, plan/w47-pr196)
<a id="space-fork-adventure-notes"></a>

From the fork PandizeLive/SporeCoop-Lineages PR #196 (docs/re/space.md#space-duo-adventure there, BUG-9003 / 9004),
not verified by us:

* ~ Two captains that joined at the galaxy menu and both started the tutorial (mission 6666E0D1): the host, which had
  added the guest's Creature-stage puppet, faulted at SporeApp+0x80714E (Steam 2024) in
  cScenarioPlayMode::SetCurrentAct from Initialize. The fork infers the scenario rebuilds its cast on act changes and
  draws the partner as a name marker only. Our Adventure adapter spawns creature puppets: BUG-0845.
* ~ The save path and the quit message 0x4715068 inside a standalone adventure (from the galaxy menu, no home planet)
  fault at cStarManager::GetPlanetRecord+0x2D: BUG-0854.
* ~ Play controller: cScenarioMode +0x78; play state +0x90 (3 playing, 5 / 6 summary), current act +0xB8, completed
  goals +0x0C+0x1C, active goal vector +0x64 / +0x68 with entries of 0x1AC bytes (type +0x24, required count +0x30,
  target +0x28). Agrees with ModAPI cScenarioPlayMode.h. The goal credit at 0xF1ACF0 is thiscall(play, goal, spatial,
  spatial) ret 0xC (a null first spatial = the captain): it increments the count and runs the normal completion.
* ~ The Steam 3010a413 executable on disk is packed: its static bytes do not decode to the runtime code (the fork's
  static dump gave invalid instruction boundaries); read code from a running game.

## Colony buildings for a planet a game is not on (2026-11-10, fix/w47-b2)
<a id="space-colony-build-hold"></a>

BUG-0766 / BUG-0884, lane 4 (GOG 2024), `space_empire`, home planet 00460035:
* ✔ A planet's cities are made again when it becomes the active planet, from what the game keeps for it (the planet
  record's city data, presumably cCityData; not traced): a house the test destroyed with `coop.civ unbuild`
  (cCity::DestroyBuilding) while the host's ship was there was back after the ship left (zoom out to the system) and
  landed again 1-2 min later (lab 20261110-185810: the host's city 11 buildings after the destroy, 12 with 6 houses
  after the return, with civ.space_build_hold off, so not the kept building). So a building destroyed at run time is
  not written into that data; whether one made by the mod's build_in_city (BUG-0751 and the relays here) is kept when
  the ship leaves and comes back is open: BUG-0901.
* ✔ So the kept building of BUG-0766 found the city full on the host's return ("no free slot", lab 20261110-184846)
  until a plot was free again: civ.cpp space_tick tries a kept building again every 2 s for 60 s.
* ✔ 5 s after a game's place became the planet its cities are listed (`all_cities()`; local_city_near finds the city
  by the buyer's city position within 60 m).
* ✔ In Space the host's own planner AddBuilding (return address a_PlannerAddBuildingRet) reads the building's position
  (0 0 0), as the guest's does (BUG-0751); a frame or two later the planner has placed it: space_tick sends it then
  (or after 3 s) with the placed position, so the receiver's SnapToSlot takes the slot nearest the host's.
* Limit: a building kept for a planet the game never visits in that session is lost at the session end (the hold is
  session state).
## Terrain sculpting and planet colouring tools, and terraforming records between players (2026-11-10, fix/w47-b2-space)
<a id="space-sculpt-colour"></a>

BUG-0763 / BUG-0883, Ghidra GOG 2024 + runtime lane 5 (`space_free`, planet 01460035):
* ✔ Palette (open, 1440x1080): sculpting tab W-226, its tools in two rows at y 966 / 1009, first slot x 1108 then
  +37 per slot (5 + 4 tools); colouring tab W-186, three sub-categories on the left (x 1006: y 960 cloud, 985
  mountains, 1011 water), 8 colours at x 1121 / 1158 / 1195 / 1232 in the same two rows, the reset at (1308, 987).
* ✔ A sculpting tool's hit posts message **0x4A32D09** to the Space tool listener
  (`SporeCoop::SpaceToolListener_HandleMessage` 0x1051860, thiscall(listener, msg, data) ret 8): data[0] the terrain
  effect's id (the first raise tool: 0x05AC7EE3), data[10] -> a Transform (0x38 bytes: flags, +4 position, +0x10
  scale, +0x14 3x3 rotation). The listener calls the active terrain's vt 0x64
  (`Terrain::cTerrainSphere::StartTerrainEffect` 0xFA71D0: the Swarm terrain effect at that transform, kept in the
  sphere's list +0x798, 50 at most). It is the listener's only message for a raise tool (a probe on all its messages
  and on ApplyStamp saw nothing else); `this` is not read in that branch, so a partner can repeat it with the same data.
  The raise at the same screen spot twice: the ground there rose ~10 m, then +3.5 to +5.2 m (coop.ground =
  GetHeightAt; visible within 3 s).
* ✔ Message 0x5E667A2 (the listener's other terrain branch) is ApplyStamp with prop list data[0] in group 0x40828100
  and the same Transform; not posted by the sculpting tools (not seen in the run).
* ✔ Colouring: `cToolStrategy::OnHit` 0x10593B0 (after the terraforming deltas) reads the active terrain
  (`SporeCoop::Terrain_GetActive` 0xF48A60, [0x16C8EBC]) colours (GetColors vt 0x78) and calls SetColors (vt 0x74,
  0xF9B3A0) with the tool's +0x248 (terrain ramp 1..64, 0 = reset), +0x250, +0x24C (indices < 16) where they differ,
  -1 = keep. The first colour of the cloud sub-category moved GetColors from (0, 0, 0) to (0, 11, 0).
* ✔ The tool's owner (cSpaceToolData +0x114) is the firing ship's cGameDataUFO **+0x34**, not the cGameDataUFO itself.
* ✔ Relay (spacecoop.cpp K_SCULPT / K_COLOUR, `space.terra_sculpt`): only after a hit of the player's own tool
  (OnHit with that owner, the message within 5 s), to partners on the same planet, repeated with g_applying set: lab
  20261110-184527 (heights equal to 0.00 m, colours equal); off: the guest's terrain and colours stay (lab
  20261110-184850, 14 m apart).
* ✔ Terraforming records (BUG-0883): the terrain tick does not add a delta to the record as it is (0xC7FC50: the
  pending deltas decay and are integrated over seconds, records +0xB0 / +0xB4 clamped to 0..1, +0xB8 clamped to the
  range 0xFC20A0 gives and only when >= 0), so a partner elsewhere cannot add the sent sums. The mod sends the record
  values after the own terraforming instead (K_TERRA_REC, `space.terra_elsewhere`); a partner off the planet sets
  `cStarManager::GetPlanetRecord(id)` +0xB0 / +0xB4 / +0xB8. A planet the host never visited had +0xB8 = -1.0 in its
  record (0.0 in the terraformer's): -1 looks like "water not computed yet".
* ? Not checked: whether the sculpted terrain effects and the colours stay after leaving and landing again (in either
  game), and sculpting / colouring done while no partner is on the planet (not sent: BUG-0900).

## A colony city's kept data, planner sends after the close, partner sculpts while away (2026-11-10, fix/w47-colony)
<a id="space-city-data"></a>

BUG-0901 / BUG-0902 / BUG-0900, Ghidra GOG 2024 + runtime lanes 4 / 5:
* ✔ What the game keeps of a colony city (answers "presumably cCityData; not traced" in
  docs/re/space.md#space-colony-build-hold): `cCity` +0x2F0 is its `cCityData` (the planet record's cCivData city
  data). The planet's city maker 0xFF6900 (from 0xFF96B0, the planet becoming active) builds each city from it: an
  empty building list (+0x7C..+0x80) makes a generated layout (FUN_00be87d0) and writes it back (0xFF26C0); otherwise
  one building per 0x38-byte entry (+0 position, +0xC rotation (4 floats), +0x1C health, +0x20 state (2 = ruined
  path 0xBC32A0), +0x24 / +0x25 flags, +0x28 -> building +0x28C, +0x2C, +0x34 noun; the City Hall noun 0x18EA1EB
  updates the existing hall) through CreateInstance + cCity::AddBuilding + a layout slot; turrets from +0x90 (0x34
  bytes, noun +0x30).
* ✔ The game writes a live city into its data only through `SporeCoop::City_WriteCityData` 0xBD9FA0 (fastcall city:
  `data->0xFF26C0(city, active planet's record)`, buildings from layout slots 0..13). Callers: the planner's exit
  0xD100B0 (every city of the civilization, also stage paths), cBuilding::TakeDamage, City_RemoveTurret, 0xFF55D0,
  0xBE74C0 (cCity::CreateBuilding + write). cCity::AddBuilding and cCity::DestroyBuilding do not write: that is why a
  house destroyed by `coop.civ unbuild` came back, and why a building the mod made with build_in_city was gone after
  the game's ship left the planet and landed again (lab 20261110-201410: both games' cities back at 4 factories / 6
  houses after the mod's factory). Fix `civ.space_city_data`: space_build_here (every Space relay path) calls
  City_WriteCityData after build_in_city; lab 20261110-202314: both cities keep the factory (5) after leaving and
  landing.
* ✔ A planner drop on a taken plot (Space colony, real drag) runs the planner's AddBuilding (return address
  CityPlanner_AddBuilding_Ret) and takes the building away again, no money taken (lab 20261110-201036, the guest's
  city stays at 5 houses). So a building seen at AddBuilding must not be sent before the planner closed with it
  (BUG-0884 host side, BUG-0902 guest side: `civ.space_planner_closed`).
* ✔ Partner sculpts / colours (K_SCULPT / K_COLOUR) received while this game is not on that planet are kept and
  repeated 5 s after landing there (`space.sculpt_hold`): lab 20261110-201800, the guest away during two raises and a
  colour: after its landing its terrain at the spot equal to the host's (0.00 m), colours (0, 11, 0) on both.
* ? Not checked: whether a game keeps its own sculpts and colours when its ship leaves and lands again (the sphere's
  effect list +0x798 is runtime state; the planet's stored terrain is not traced), and whether the effects reach the
  save. A partner who joins (or rejoins) after the hits does not get them (the hold is per running game).

## The allies mirror's planet records over a reload of the world (2026-11-12, fix/w48-freed)
<a id="space-allies-record-reload"></a>

BUG-0838. GOG 2024, runtime on lanes 6/7 (`coop.space allies civ <PlanetID>`, coop_space_allies_snap.py).

* ✔ A cPlanetRecord the mirror holds a reference to comes back as the **same object** after the host goes to the
  galaxy menu and loads the same world again (rec 104F47C0 before and after, lab 20261112-011341): our reference keeps
  it in the game's resource cache and the load takes it from there. Its cCivData vector (+0x15C) is what the unapply
  left (the mirror's cities taken out).
* ✔ The mirror unmirrored before the reload (a save on the way to the menu; `allies remove`) kept the cCivData it had
  added, and the first apply in the new world put that old object back into the record (lab 20261112-011823:
  15EE6CE8 again); with the snapshots dropped on the galaxy's change it builds new ones (FillPlanet). No crash was
  seen in either run (no landing on that planet was tried).
## A guest's own Space save: no co-op hold, no host rows (2026-11-12, fix/w48-own-world)
<a id="space-own-save-hold"></a>

* ✔ BUG-0816: inv_tick (space_trade.cpp) took every Space world after the join one as "loaded from the host": a
  connected guest that loaded a save of its own sent that hold as fresh, the host answered with the kept co-op hold
  (K_INV_KEPT) and apply_inv put it into the own save; the host also stored the own save's hold as the guest's. With
  space.hold_own_save the guest sends no hold and applies none while own_world::space_other() (and waits while its
  save is not known yet); a K_INV_KEPT that arrives there is acknowledged (K_INV_DONE) so the host stops resending.
* ✔ BUG-0818: MSG_WSTATE is not dropped in Space (not a gated stage), so the wsync "stages" row (cPlayer
  +0x10FC..+0x110C) wrote the host's stage history into a guest's own Space save. wsync's guest tick applies no row in
  Space while own_world::space_other() (wsync.space_own). Lab: the host's stage 0 trait set to A5656E84, the guest's
  own save kept 00000000 for 10 s (20261112-025609).

## Space S1 of 0.7.13: rejoins, away trips, the colony spice, gifts and loads (2026-11-12, fix/w48-space)
<a id="space-s1-0713"></a>

GOG 2024, lanes 2 and 3. Each finding has its FAIL / PASS runs in its ticket.

* ✔ A crash rejoin by the token (BUG-0235) keeps the player id: the guest's game killed with SIGKILL, started again and
  joined 9-10 s later got id 1 again; the host's session drops the old entry (PLAYER_LEAVE) and accepts the new HELLO
  in the same message. State kept per id that only a per-frame "is the id still in players()" check clears is never
  cleared then: use the leave event (player_life, PLAYER_STATE). BUG-0810: the host's kept colonies of that guest.
* ✔ `spaceext::world_epoch` does not change over `coop.space away 1|0`, and the money pointer of the player's empire
  is null while away: "back in Space" is not "another world". BUG-0813 (rivals budget asked for again on every return).
* ✔ A partner who entered the galactic core keeps F_ENTERED in its state (kFlagEnteredCore is saved with its game)
  after it flies away (zone 2 at a star in the Grox zone). BUG-0820.
* ✔ The space fixture's home colony 00460035 has 9 cities with 1.2 spice each; a guest's arrival in the home system
  collects them into its hold (0.7 left). With the host `away`, the guest's K_SPICE_TAKEN reached the host but was
  dropped; the host's next K_SPICE (on its return) wrote 10.8 back into the guest's cities. BUG-0822.
* ✔ The host's mirror of a guest's own colony in the home system (`allies colonize` -> 01460035, add_planet_own:
  FillPlanet) has 2 cities with 0.0 spice, the same city count as the guest's real colony, which is why the colony
  spice sync wrote 0.0 into it. BUG-0840.
* ✔ The space_empire fixture's colony list order is 00460035 (9 cities), 01460035 (2), 00460014 (1) on both games:
  SpacePlayerData +0x20 keeps the order of the save. BUG-0834 (the old 48-colony cap, shown with a test cap of 1).
* ✔ A plant cargo item of an unknown key (type 0, 0DEC0826) in a guest's hold record: the plant factory finds no
  template, apply_inv counts it as failed (no fault). BUG-0826.
* ✔ A co-op spice gift that arrives is never answered; its entry stays in the sender's list across a load of another
  game (game B, a copy of the slot), and a later "no room" answer of the same amount took that old entry. BUG-0828.
* ✔ A delivered sale (`trade hold 2`: the receiver adds, no answer) is `delivered=1` on the seller within a second; a
  sale of 10 Yellow Spice to the host's home colony in the space fixture is 149 940 (price 14 994). BUG-0832.
* ✔ A survey contract's crew can grow while it is active (Carol accepted late: crew 0,1,2, needed 2). BUG-0830.
* ✔ Space effects relay (`effects.space`): the game's last created effect in Space in the lab's fixture is DC08F952
  (pool 5, made at the ship); relayed host -> guest and guest -> guest it is created active 0.05-0.06 m from the actor's
  ship, no fault. BUG-0895.
* ✔ A host's load of another Space save from the galaxy menu: the mode goes Space -> galaxy menu (0x02CCD1D2) ->
  loading -> Space, the stage and the place (star) are the same, so nothing in the state tells the guests; the save
  file does (`world::current_game_key`, e.g. `...\games\game0\madas.spo` -> `...\games\game9\madas.spo`). The guest
  that gets the world goes to its galaxy menu and loads it into another of its slots (game1 -> game2). BUG-0941.
* ✔ The player's UFO is the same object (pointer and object serial) over every trip inside one Space world: landing
  and taking off, a jump and back, the galaxy view and back, and a death with the respawn at the colony ("We've built
  you a new ship" keeps the old object, 0ECE8FB8 / serial 212, lab 20261112-035944). The captain screen's "Enter
  Outfitter" did not open in the lab saves (hidden parent). ? An adventure from Space and a working outfitter not
  tried. BUG-0836 (not reproduced).
## Badges and the rank (2026-11-12, fix/w48-reports)
<a id="space-badges"></a>

BUG-0786 (a guest's badges and captain rank are the host's after every (re)join). GOG 2024 (dc04aee5), Ghidra
(static only, not yet seen at runtime); the symbols are in overrides_dc04aee5.sym (`SporeCoop::BadgeManager_*`).
Layout from the ModAPI SDK (cBadgeManager.h, cSimulatorSpaceGame.h), checked against the code below.

* ✔ The badge manager (`cBadgeManager`, TYPE 0x2CB0EDE, size 0xC0) is `cSimulatorSpaceGame +0x70` (next to the
  cargo hold `+0x40`): `cSimulatorSpaceGame::Get` 0x1002A70, then the shared getter 0xBFC730 `mov eax,[ecx+0x70]`
  (the .sym calls it GetPlayerTribe: identical-code folding). Primary vtable 0x14942A4 (+0x10 Update 0xFE6320, +0x14
  the name "Badge Manager"), the serializable interface at +8 with vtable 0x1494280 (+0x10 Write 0xFE3C30, +0x14 Read
  0xFE4090). Constructor 0xFE4E30.
* ✔ Fields (eastl::map = 0x1C bytes: +0 compare, +4 anchor {right, left = begin, parent = root, colour}, +0x14
  size; a node: +0 right / +4 left / +8 parent, +0x10 key, +0x14 value; in-order next 0x921810):
  * +0x10 `mBadges` map<badge id, PropertyList> (the `space_badges~` files, group 0x2CB089D), built by the ctor;
    static data, never saved.
  * +0x2C `mBadgeMap` map<badge id, state>: absent = locked (a badge whose prerequisite, property 0x36C4148, is not
    earned), **1 = earned** (GiveBadge), 2 = available (the ctor for badges without a prerequisite, GiveBadge for
    the ones this badge unlocks), 3 = available with the property 0x4A310D1 set (? hidden). States < 2 count as
    earned (GetRank, GetBadgeProgress); ? a state 0 was not seen written.
  * +0x48 `mStageMap` map<badge id, int>: the rank + 1 at which a non-rank badge was earned (GiveBadge).
  * +0x64 `mEventCounts` map<BadgeManagerEvent, int>: the counters the requirements read (ModAPI enum: 0 planets
    colonized, 2 stars explored, 0xB rares, 0xC badge points, 0x1D Joker, ...); AddToBadgeProgress adds to them.
  * +0x80 a hash_map (? 0xFE45E0 reads its buckets +0x84 / +0x88), +0xA0 byte: Update gives no badge while set
    (? who sets it), +0xA4 `mCurrentBadgeCard` (the tracked badge, SetCurrentCard 0xFE3CB0), +0xA8 time summed by
    Update (not saved), +0xAC a LocalizedString ("badge points").
* ✔ The **captain rank** is not stored: GetRank 0xFE4290 = 1 + the index of the highest rank badge (table
  0x149421C: 0x58B78701..0x58B78709, 0xA9E986A3 = ranks 1..10) whose mBadgeMap state is < 2; 0 without one. Its
  rewards come with the rank badge itself in GiveBadge: the tools of the badge's property 0x2CB2281 go into the cargo
  hold (LoadTool + inventory AddItem), the SPG_MasterBadge cinematic, the badge points (0x43333DD) into event 0xC.
  So keeping mBadgeMap keeps the rank; the reward tools are hold items (space.keep_items keeps those).
* ✔ Badges are earned by Update 0xFE6320 (the manager's vt +0x10, every frame of Space; nothing while a comm
  screen, a cinematic or the pause is up): an available badge (2 / 3) whose requirements (property 0x2CC641B, each
  a key read by GetEventCount 0xFE5440: mEventCounts, or the empire's colony count 0x6F7F0ED) are all met is given.
* ✔ **Saved with the Space world**: Write 0xFE3C30 / Read 0xFE4090 with the attribute table 0x15B42F8 (filled by
  0x1394F40): `mBadgeMap` 0x361B61B, `mEventCounts` 0x361B697, `mStageMap` 0x5EE5002, `mCurrentBadgeCard` 0x63A6AB5.
  Read frees mBadgeMap and mEventCounts first (RbTree_FreeNodes 0x10212D0 + the anchor reset, below) and then reads
  them; mStageMap is read on top of what is there. A guest loading the host's share save therefore gets the host's
  badges, counters and rank, exactly like the hold (#space-kept-hold).
* ✔ Writing a map as the game does: `RbTree_FreeNodes(map, root)` (thiscall, ret 4) then `map+4 = map+8 = map+4`
  (anchor), `map+0xC = 0`, byte `map+0x10 = 0`, `map+0x14 = 0` (the Read's own steps, 0xFE40C6..0xFE40E9), then
  operator[] per key: 0xBAE030 on +0x2C, 0x643A00 on +0x48, 0xDE75E0 on +0x64 (thiscall(map, const key*) ret 4 ->
  int* value, inserts 0 when absent, GeneralAllocator nodes). `AddToBadgeProgress(mgr, any event, 0)` afterwards
  posts 0x38CF2FB (badge progress changed) and refreshes the badge card: a refresh by the game's own path.
* ~ The cheat note 0xC77E30 (cPlayer block, once per game: byte +0x11F0) adds 1 to event 0x1D (Joker) and calls the
  manager's Update(1, 0) with the text "Hey, you just cheated! ... no longer earn any badges". ? Whether anything else
  blocks badges after a cheat was not found (Update checks only +0xA0). Tests that need a badge call GiveBadge.
* ? A developer badge cheat (ArgScript 0x1024A10 with the help text "Debug cheats for Badge ... colonize <num> ...")
  calls GiveBadge and 0xFE45E0; like `space` and `raid` (9.3) it is probably not registered in the release build.

Fix design (BUG-0786, as space.keep_items, BUG-0678 / 0679): the guest sends its three maps and the card (a new
module, kinds 85..87: BADGES / BADGES_KEPT / BADGES_DONE, the hold's protocol) when they change; the host keeps them per
player name for its Space world; a fresh table of a player it kept one for is the host's copy and the kept one goes
back; the guest writes it with the steps above (outside the frame, before the 2 s the hold waits, so Update does not
give badges from the host's counters meanwhile) and keeps its own record next to the hold record. Switch
`space.keep_badges`.

Runtime (2026-11-12, fix/w48-reports, lane 4/5, GOG 2024):
* ✔ The `space` fixture has 144 entries in mBadgeMap and 29 counters; states 0, 1, 2 and 4 seen (4 on badges of a
  chain not reached yet, for example B8E0B054 while B8E0B056 is earned). `event 2 += 60` made Update give B8E0B056
  (state 1) within 2 s; after a restore of the tables the game went on with the chain by itself (B8E0B055 earned,
  B8E0B056 state 0, B8E0B054 state 2): state 0 = earned and followed by the next badge of its chain (GetRank counts
  states < 2 as earned).
* ✔ Writing the three maps the Read's way (free, reset the anchor, operator[] per key, then AddToBadgeProgress(0xC, 0))
  works: the rejoined guest's earned badges and counters are its own again (space.keep_badges); the host's copy is
  untouched.
* ✔ A host that earned a badge and loads its own save again: no fault. A guest that earned one and loads the host's
  world from the same game at a rejoin: a fault in 9 of 10 runs (BUG-0956, docs/archive/known-issues-2026.md#issue-space-badge-rejoin-fault).

## The modal window list and the badge rejoin crash (2026-11-12, fix/w48-new)
<a id="space-modal-list-crash"></a>

BUG-0956. GOG 2024 (dc04aee5), runtime (lane 4, space_badges_rejoin with `BADGES_RESTART=0`) and Ghidra.
* ✔ (runtime) The crash: after the guest's load of the host's world (`world: loading Madas.spo`), the mode switch from
  the galaxy menu (cGameModeManager::SetActiveModeAt 0x7D8D40 -> 0x7D8670: old mode vt 0x1C, MessageSend 0x212D3E7,
  new mode vt 0x18) runs from the message queue 4 ms later. The thread's real stack (logged by SporeKit's off-stack
  report, docs/02-modkit.md#modkit-offstack-report) holds MessageSend+0x1EC (0x88568C, a listener's call) under
  0x7D8741; deeper ones are cWindowManager code (PopModal+0x51, ProcessMessage, UpdateHover).
* ✔ (Ghidra + registers) PopModal 0x959410 (WM vt 0x78) of the top modal window makes the first window of the list
  `+0x81C` (eastl list, node {next, prev, IWindow*, handler}) the modal one and calls its vt 0x10 at once (0x95945A).
  At every fault `edi = esi + 0x81C` (esi = the window manager), `edx = 0x00420065`: the slot 0x10 of the vtable
  0x13EB92C (the refcounted base a destroyed object is left with, as in the BUG-0270 notes above; slot 0x10 holds
  0x00420065, UTF-16 text past the table's end). 0x420065 is the tail of 0x420050: `mov eax,[ebp-4]; mov esp,ebp;
  pop ebp; ret 4`, with ebp = the popped window (+4, its secondary vtable 0x1414BA0), so esp moves into the heap,
  eax = 0x1440D0C (the UI::Window base vtable of the window being disposed) and the game runs heap bytes until an
  illegal / privileged instruction or an access violation at a changing address. Wine then cannot dispatch the fault
  ("err:seh:NtRaiseException Exception frame is not in stack limits") and ends the process.
* ~ (inferred) The destroyed window in the list is one the badge's earning put up as a modal window (the caption /
  card of the badge) and the Space UI destroyed at the stage exit without PopModal; a restarted game has no such
  entry. Which window it is was not identified (the listener list of 0x212D3E7 was intact before and after the load,
  `coop.msglisteners`).
* Fix `game.dead_modal_list` (gamefixes.cpp): before every PopModal and UpdateHover the list's entries whose window
  is not alive (its vtable slots 0xC4 / 0xF8 not code, the BUG-0270 check) are unlinked.
* `coop.msglisteners [hex id]` lists the game's listeners of a message (App::MessageManager_ptr 0x16514CC: hash map
  +0x74 buckets, +0x78 count, node {id, list*, next}, list node {next, prev, object, priority, flag, fn, user});
  0x212D3E7 had 9 listeners in the galaxy menu (audio 0xEA9DA0, simulator 0xB63650, achievements 0x677100, ...).

## Stored colony spice over the cap is clamped at runtime too (2026-11-12, fix/w48-fmisc)
<a id="space-spice-runtime-clamp"></a>

* ✔ (runtime, lab, GOG 2024) CORRECTION (2026-11-12, fix/w48-fmisc) to "set higher is clamped at the next load" in
  section 9 above: the game clamps a city's stored spice (`cCityData` +0x1C) back to the colony's cap while it runs,
  within seconds and with no load. `coop.space colonyspice set 00460014 30` on the host (colony of one city, cap 5):
  in rel/0.7.13 lab 20261112-175447 the host's value went 30 -> 5 and its sync sent 5 (guest `written=2`); in
  20261112-205503 (#1) the guest's game clamped its copy 30 -> 5 first, which colonyspice read as a collection of 25
  (`this game collected spice of colony 00460014`) and took from the host too. In 1 of 3 runs the guest read 30
  before either clamp. Which function clamps is not known (`?`); the production / pickup update (0xC82B70, every
  ~6 s on the active planet) is the likely place. Tests set values under the cap (BUG-0979).

## Rivals merge with an unknown budget, colony spice per world (2026-11-13, fix/w49-money)
<a id="space-rival-merge-known"></a>

Mod-side mechanics (space_rivalry.cpp, space_planets.cpp), no new game addresses:
* ✔ (code) A guest's Rivals budget is "known" only after the split (`g_split_pending` applied) or the host's K_SET
  answer to its K_ASK; a rejoin or any load of the host's save (`coop.share`) makes it unknown again (a new
  `spaceext::world_epoch`; an editor or an adventure does not, BUG-0813). Until then the guest's game money is the
  save's money (the host's budget at the save), not its own.
* ✔ (code) The host keeps a player's last K_MONEY by id (`g_budget`, erased when the player leaves) and by name
  (`g_budget_name`, a rejoiner's kept budget). BUG-1029: the Allies merge credited only `g_budget`, so a rejoiner
  inside its load had no credit and sent its whole game money as K_MERGE_FIX. Now every roster guest is credited (id
  report, else the name's kept budget, else 0) and a guest whose budget is not known in the current world sends no
  correction. `coop.space rivalry` shows `newcomers=` and `merge_fix_skipped=`; `rivalry holdset <s>` (tests) makes
  the host answer no K_ASK for s seconds.
* ✔ (decision 2026-11-13) A newcomer to a Rivals session (its name has no kept budget) gets K_SET `have=2, v=0`: its
  own empire starts with 0, not with the host's save money.
* ✔ (code) BUG-1039: the guest's last-known colony spice (`g_gc`) is of one Space world and one Allies period (a
  Rivals period clears it): the first host K_SPICE after either only writes, no K_SPICE_TAKEN of older values.

## War hits, NPC shot counts, the finale's galaxy jump, far terraform records (2026-11-13, fix/w49-space)
<a id="space-war-npc-hits"></a>

0.7.14 package S1 (BUG-1032, 1046, 1045, 1042, 1050, 0991). GOG 2024 (dc04aee5), lab runs on lanes 2 and 3.
* ✔ (runtime, lab 20261113-012657) In a co-op session the guest's game has the host's empire id as its own
  (PlayerEmpireID 800021CA on both games: the guest plays the host's save). A mirror of the host's escort therefore
  carried the guest's own empire id in the guest's game.
* ✔ (runtime, labs 20261113-012657 / 013833) cGameDataUFO TakeDamage drops a hit whose attacker political id (the
  argument, not the attacker object's +0x30) equals the victim's: -1 against a pirate (-1) did nothing, the host's
  empire id against the same pirate took 2 hp; -1 against the host's escort (800021CA) took 10.
* ✔ (runtime) A War guest's hits now count both ways (`space.war_npc_hits`): the host's escort's hit on the War
  puppet goes to the guest (MSG_UFO_DAMAGE, applied with -1), the guest's MSG_UFO_HIT on the host's empire's ships is
  applied with -1, and the guest's mirrors of the host's empire's ships get -1 while at War (like the War puppets
  on the host, space_rivalry.cpp puppets_tick).
* ✔ (runtime, lab 20261113-012916-2) FireTool of an NPC escort's weapon (`coop.fleet fire`) in a star system was
  refused every time (al = 0); on a planet (space_empire's colony 01460035) it fires. A host escort (type 2, own
  empire) has weapons in slots 1 and 2 (+0x794, +0x798), none in slot 0 (+0x790 mpNPCWeapon); one weapon took no
  second shot within 2.1 s (its reload), so `coop.fleet fire <id> <slot>` alternates slots.
* ✔ (code) BUG-1046: the host's per-ship shot count (`g_shot_counts`) outlives the 1 s list of shooters (erased with
  the ship); before, a shot 1.0-2.3 s after the last restarted the count and the guest fired 0 (or 4 after a burst).
* ✔ (runtime, lab 20261113-013833-2) The finale's direct SpaceTeleportTo in the galaxy view with energy 0 took 200
  of 1500 hp for a jump next to the core; with full energy (100) none was spent for that jump. teleport_in_galaxy
  (BUG-0063) keeps both (`space.finale_fly_free`).
* ✔ (runtime, lab 20261113-014106-2) A guest's star table has stars with planet count +0xAC = 0 within the first 60
  records (00121000); a K_TERRA_REC for such a star or for 0x40FFFFFF is now skipped (`space.terra_rec_checked`:
  star_record bounded, the index under +0xAC, in Space only). The FAIL run is in BUG-1042.
* ✔ (code) BUG-1050: in Space "Give 10 to <player>" sends to coop's give target (`space.give_pick`); the ">" picker sits
  right of the Give button (724..756 x 430..460: the jump button holds its Tribe / Civ place 520..560).
* Tests: `coop.space nogen` (a star without generated planets), `coop.space terrarec <place> a t w` (send a
  K_TERRA_REC), `coop.space heal` (the ship's hp to its max), `coop.space finale goto <star> delay <s>`.

## Restore window trades, allies pending end, owed tools, empty armada raids (2026-11-13, fix/w49-space2)
<a id="space-restore-window"></a>

* ✔ (code) BUG-1034: a rejoined guest's hold is the host's copy until its own comes back (K_INV_KEPT or its own
  record, BUG-0678 / BUG-0679; `inv_restore_pending()`: at most 20 s after its fresh hold went). A K_TOOL or K_SELL
  in that window now waits in space_trade's `g_waiting` (the message body after `to` / `id`) and is handled, added
  and answered, in the first trade tick after the restore (or after the session ended: the sender counts a delivered
  gift as received, BUG-0542). Accepting an offer in the window keeps the offer and says "accept in a moment".
  Switch `space.trade_wait_restore`. Test hook `coop.space trade restorehold 1`: the guest's own record is not used,
  K_INV_KEPT is not taken (the host resends after 10 s) and the window stays open until `restorehold 0`. The `trade`
  status line has `waiting= waited= offer_waits= restore_pending=`.
* ✔ (code) BUG-1036: space_allies' tick outside Space forgets applied mirrors whose galaxy went; with a pending end
  (the session ended on a mirror planet) and nothing applied left, the old mirrors are forgotten there too
  (`end_pending_done` in `allies status`). Back in Space connected with a pending end, end_all runs (it waits again
  while the ship is on a mirror planet) instead of dropping the pending end. Switch `space.allies_end_pending`.
* ✔ (code) BUG-1037: spaceext::Feature has `tick_off` (every frame while the host's session settings switch the
  feature off). space_contracts pays its owed rewards (BUG-0694, also K_MISSION tools) there; `coop.space contracts
  owed` prints the counts (`paid_while_off`). Switch `space.owed_always`.
* ✔ (code) BUG-1038: correction of the audit (SPC-12): with `contracts.wave_resume` on, a fresh wave's empty raid was
  resumed once (30 s more), then aborted by the resumed-wave branch; not forever. The 30 s branch now aborts the empty
  raid (SetState 7) for a fresh wave too (hardening, switch `space.armada_empty_wave`). ✔ (runtime, lab
  20261113-022716 / 023145) the case was not reached: a raid whose ships the mod does not count (`contracts hideships
  1`) leaves the game's running list (state 2/3) before 30 s, and a raid started with 0 bombers (StartRaid's last
  argument) is completed by the game at once (state 5): the game keeps no empty raid running on the colony.
* ✔ (code) BUG-1040: the roster scan's 250-colony cap now ends the scan over all stars (space_map.cpp).

## A star's planet check at boot reads a null planet record (2026-11-13, fix/w49-fault)
<a id="space-star-null-planet-record"></a>

BUG-1075. GOG 2024, Ghidra (tools/ghidra/q.sh --build 2024) and the crash report of lab 20261113-074535 (fix/w49-tests).
* ✔ (Ghidra) 0xFEFC03 is not in cMissionManager::ChooseMission (0xFEEBC0 ends before 0xFEFB80; the crash report's
  nearest name is wrong): it is `SporeCoop::StarRecord_HasGoldilocksPlanet` 0xFEFB80 (cdecl(cStarRecord*,
  cPlanetRecord** io, bool*, bool*), plain ret). For a single star it loops over GetPlanetRecords (0xBBA900) and
  reads `[record]+0x28` (the planet's type) without a null check: `mov edx,[eax]; cmp [edx+0x28],2`. The crash had
  edx = 0: a null pointer inside the star's planet record vector (eax = the vector's data).
* ✔ The chain (stack scan): ReadStarsFromSaveDB 0xBB8C90 (u"stars.db") -> StarGenerationMessageHandler -> 0xBB2580
  -> 0xBB2350 -> 0xFEFD20 -> 0xFEFB80, on the main thread at frame 2 of the boot, game mode none: the galaxy save of the
  profile is read before the galaxy menu.
* ✔ (Ghidra) GetPlanetRecords 0xBBA900 returns the star's record vector +0x84 as read from the save (or a filtered
  copy +0x98 when flag 0x40 of +0x5C is set); it does not generate planets. A null entry is a planet record the read
  did not resolve.
* ✔ (runtime) The mod's hooks near it did not run: space's RequirePlanetsForStar / RandomInt / RandomFloat /
  GenerateRandomName / cStarRecord_GetSpeciesProfile hooks (BUG-0185, BUG-1074) log every generation ("space: planets
  of star ... generated") and the crashed game's log has none; no hook of ours is in the star manager's save read
  or the resource reads; the mod had no session (offline, game mode none). The crashed game
  was one of two copies of the same instance started 0.13 s apart with the same profile (pids 448 and 456 of instance
  7, the second "console: cannot listen on 127.0.0.1:47806 (err 10013)"), both reading the profile's galaxy save
  (docs/06-testing.md#testing-double-instance).
* ? Whether a torn read of the shared save files gives the null record: inferred, not reproduced (lab boot loops
  under load and with a deliberate double start, docs/06-testing.md#testing-double-instance).

## The captain screen of an empire without a captain, "Name Your Captain" (2026-11-14, fix/w50-captain)
<a id="space-captain-portrait-null"></a>

BUG-1111 (GitHub #202). GOG 2024 (dc04aee5; Steam 3010a413 the same code), objdump, runtime probes on lane 2, the
reporter's minidump.
* ✔ The player empire's captain is a creature key at `cEmpire +0xC4` (`SporeCoop::cEmpire_GetCaptainKey` 0xC310F0,
  setter `SporeCoop::cEmpire_SetCaptainKey` 0xC31100, which also applies the cPlayer stage traits +0x10FC..+0x110C
  to it through 0xC75B40). It is set by: `cPlayer mInitCaptainKey` (+0x1290, from the game start info +0x58 in
  0xB271D0) at a Space enter (0xC75BF0, from 0x1007225 / 0x1007606), the captain editors' result (0xFE2C7B), and the
  "Name Your Captain" dialog (below). 0 = no captain. The lab's `space` fixture has captain 2905CC0C (the world's
  species is the premade 065CBAB0).
* ✔ "Name Your Captain": `cAppModeSpace` (`[0x16D9938]`, vtable 0x1493FC8) checks once per Space load in its update
  0xFE0F30 (one-shot flag mode +0x131, not while `[0xB3D5D0()]+0x2C` is 1 or 2): a captain key with instance 0 opens
  the dialog (`SporeCoop::NameCaptainDialog_Show` 0xE1DC50, a text field, a dice for a random name, a check button
  that is greyed out while the name is empty). Its check (`SporeCoop::NameCaptainDialog_OnButton` 0xE1DC60, button 1)
  copies the world's player species (`cSpeciesManager +0xA4`, 0x4DF470) into a new creature with that name
  (0x6462E0, 0x5BF4A0) and sets it as the captain (0xE1DD8C). Runtime: a fresh name gives a new key (29224791 on the
  guest, 29224792 on the host, ids from each profile's own sequence). **When the species cannot be copied the game
  sets an all-zero captain** and does not ask again in that load: with the species manager pointed at 1BADBEEF the
  setter got 0/0/0. A host creation the mod registered (29224792, 'the host's own creation ... is 7DF959ED here')
  copies fine. A guest that loads a world without a captain is asked like the host.
* ✔ The captain screen (`SporeCoop::SpaceGameUI_ShowCaptainScreen` 0x1072810, thiscall(SpaceGameUI, bool, editorId)
  ret 8; `SporeCoop::SpaceGameUI_Get` 0x10666B0) copies the captain key first, then either builds the screen and calls
  the equipment panel 0xFE7560(1) (a UI whose `[ui+0x694]+0x28` is 0: the Space update's opener 0xFDF5A0; runtime: this
  path shows the Galactic Adventures mission screen, "Mission Name", Decline / Accept, with the captain's portrait on
  the left; 0xFDF5A0 opens it when `GetActivePlanetRecord` has a planet, ~ the adventure offer of a planet) or, from the
  rank badge (window 0x7BB7790, handler 0x1073678, which sets +0x28 = 1 first), the full panel 0xFE7560(0): 0xF179E0
  (the captain's items, property list (instance, group | 0xE500), the BUG-0304 fault at 0x5971D4 when there is none)
  and 0xFE7140 (`cSpeciesManager::GetSpeciesProfile(captain)` passed to 0xC02A10 without a check: a handled fault at
  0xC02A14 for captain 0). A fault there ends the call (the game's handler): the rest is skipped. Then the tail shows
  the portrait: `SporeCoop::CreatureDisplay_Show` 0xAE8C80 (thiscall(display, &key, 0x4D594C50, &scale, name, slot,
  window) ret 0x18) -> Anim::IAnimWorld::LoadCreature 0xA0B1C0 (by key, by name "%s.blocks" when the instance is 0;
  null when nothing loads) -> the anim world's vt 0x40 (`SporeCoop::AnimWorld_vt40` 0xA055A0) writes
  `[creature+0x54]`: **the crash at 0xA055B5 (write of 0x54) for a captain that cannot be loaded**.
* ✔ With a real named captain (the host's 29224792) the badge path has no fault and reaches the portrait (probes:
  0xF179E0, 0xAE8C80 from 0x1072C75). This corrects the inference of
  [the captain screen section](#space-captain-screen-fault) (BUG-0304): the 0x5971D4 fault comes from a captain
  without captain items (the fixture's 2905CC0C, or none), not from every Space game.
* ✔ The reporter's dump (0.7.13, a guest 6.5 min into the host's Space world, 0.6 s after landing): the portrait's key
  (the screen's local copy of the captain) was 0/0/0, the call chain 0xAE8D88 <- 0x1072C75 <- the badge handler
  0x107367D, no other fault in the session. ? Why the reporter's badge path did not stop at 0xF179E0 / 0xFE7140 first
  (they fault for captain 0 in the lab) is not known; the Space update's opener reaches the portrait without them.
* ? Why the reporter's captain was 0: inferred, "Name Your Captain" could not copy the world's species (the host's
  creation) on the guest's PC; the log has no line on it (docs/archive/known-issues-2026.md#issue-captain-uncopyable-species).
* Fix `game.captain_portrait` (gamefixes.cpp): a portrait whose creature cannot load (no key and no name, or a key no
  database has) gets the world's species when this game has it, else is skipped (0xAE7D90 checks the slot).
  `coop.captain [open | species <hex> | species restore]` prints the captain and the species; tests open the screen as
  the Space update does and emulate an uncopyable species. Test `space_captain_none`.

## Whose kept state: the rejoin token, not the session name (2026-11-15, fix/w51-net)
<a id="space-kept-key"></a>

BUG-1107 (plan 0.7.15 A10, audit NET-2). The host keeps four kinds of a guest's own Space state across its rejoin:
its colonies ([space-kept-colonies](#space-kept-colonies), space_map.cpp `g_kept`), its cargo hold
([space-kept-hold](#space-kept-hold), space_trade.cpp `g_kept_inv`), its badges (space_badges.cpp `g_kept`) and its
Rivals budget (space_rivalry.cpp `g_budget_name`, K_ASK / K_SET). Up to 0.7.14 all four were keyed by the session
name. That name is the HELLO name made unique in join order ("Player", "Player 2", BUG-0141), so two players of the
same name who left and came back in the other order got each other's state.

* Now every store is keyed by `spaceext::kept_key(id)` = `net::Session::player_key(id)`: `t:` + a 64-bit mix of the
  player's HELLO rejoin token (rejoin.h, BUG-0235 / BUG-1001) when it had one, else `n:` + the session name (an
  older SporeCoop without a token). The key is never printed or sent; status lines show the name kept beside it
  (`kept '<name>'`, as before). `coop.space keptkey` lists how each player is keyed (token / name).
* Who gets the state back: the same game after a crash (the token file) or after a leave or a lost connection (the
  token kept in memory for the same host address and name, BUG-1001). Not: another game under the same name, the same
  game under another name, and a game that was closed and started again (a new token): for the kept state these
  are new players, the same rule as the join rule of BUG-1001 while late join is off.
  CORRECTION (2026-11-15, fix/w51-space2): a game that was closed and started again gets its state back since
  BUG-1135: the token of its clean leave is kept on disk for that host address and name
  ([netcode-rejoin-restart](../04-netcode.md#netcode-rejoin-restart)); another game under the same name still does not.
* Not changed: the allies mirror (space_allies.cpp `g_m`) is still by name; it is each machine's picture of the other
  players' empires, rebuilt from their rosters, not state handed back to a player.
* Switch `space.kept_token` (space_ext.cpp): off = the name, the 0.7.14 behaviour. Test seam `coop.space keptkey other
  on|off` (rejoin::test_other): the next joins of this game send a fresh token that is neither written to the slot nor
  kept, as a second game of the same name would. Test `space_kept_key` (Rivals budget), unit `test_player_key`.

## The game's list of owned stars nearby and the allies mirror (2026-11-15, fix/w51-space2)
<a id="space-near-stars"></a>

BUG-1144 (space_allies, lab 20261115-030136 of feat/w51-space: a caught fault at 0x00C32817, reported as
"cEmpire_MakeContact+0x3C7"; the real function is 0xC32810, MakeContact ends at 0xC32745).

* ✔ `[cSimulatorSpaceGame+0x30]` points at an object embedded at sim+0xF8 (vtable 0x1494398, ctor 0xFE6730). Its
  +0x68 vector holds the stars in range of the active star and **+0x7C the ones with star flag 0x10 or 0x20** (owned
  by an empire; AddRef'd star records). Both are rebuilt only by **0xFE6A50** (`SpaceNearStars_Rebuild`), which its
  message handler 0xFE6E40 calls (with 0xFE6CD0) on messages 0x43F2583 and 0x55BD8F7 (seen after a jump into a system).
  Runtime (lane 6): at home only the home star; after a visit to the mirror's star system and back, both.
* ✔ **The NPC visitor spawn 0x1009070** (thiscall(sim, float dt) ret 4, from the system update 0x1009C90): when no NPC
  UFO is in state 6, with a chance of 1 - 2^(-0.0869 dt) per call (about 6 % a second), picks a random star of +0x7C
  (needs 2 or more), skips the player's own (+0x54 == GetPlayerEmpireID), then calls 0xC32810 on
  `cStarManager::GetEmpire(star +0x54)` **without a null check**: the game never lists a star nobody owns.
* ✔ Cause: `space_allies.cpp unapply()` (before every save for 3 s, `allies remove`, the session's end) gives the
  mirror's star back to nobody (+0x54 = -1, flags without 0x10 / 0x20) while the list still holds it: GetEmpire(-1)
  is null and 0xC32810 faults at its first instruction (`cmp [edi+0xB8],0`, data 0xB8). Reproduced on purpose: visit
  the mirror's star, go home, `coop.space allies remove`: a fault after 10 s (the stack holds the star record).
* Fix (`allies.near_rebuild`): after unapply() restored stars, call 0xFE6A50 on the near object (vtable checked) the
  way the game's handler does; the list then holds no star of nobody. `coop.space allies near` prints the list
  (owner, flags, `NO EMPIRE` for a stale entry, `stale=<n>`). Test `space_allies_near`.

## A guest colony's cities and an NPC's star at the colony's restore (2026-11-15, feat/w51-store)
<a id="space-colony-cities"></a>

BUG-1151 (E1 of 0.7.15). GOG 2024, objdump of SporeApp.exe and lab lanes 9 / 10.

* ✔ The cCityData field table (0xC4 bytes, no vtable; the save's serializer: field table built by 0x1397890 into
  0x15B5510, Read 0xFF0380, Write 0xFF0300): +0x00 position (vec3), +0x0C orientation (quat), +0x1C mSpiceProduction
  (the stored spice), +0x20 mMaxSize, +0x24 mSize, +0x28 mTurretLocations (a byte of bits), +0x2C mFinalIncome,
  +0x30 mHappiness, +0x34 mVehicleSpecialty, +0x38 mCaptureID, +0x3C mCapturePercent, +0x40 mName / +0x50
  mDescription (string16), +0x60..+0x7A 14 u16 (meaning not traced), +0x7C mBuilding (vector of 0x38-byte plain
  entries), +0x90 mOrnament, +0xA4 mWall, +0xB8 mWallStyle, +0xBC / +0xC0 handles.
  CORRECTION (2026-11-15, feat/w51-store): docs/re/space.md#space-city-data says "turrets from +0x90": the serializer
  names +0x90 mOrnament; the turrets are the bits of +0x28. Section 15.2's "cCityData of type 0xFD701F6F" is the
  mWallStyle value (+0xB8, written by 0xFF0230) FillPlanet gives a city of another empire (0x280852F1: the player's).
* ✔ cCivData (0x50): +0x14 pol, +0x18 colour, +0x1C wealth, +0x20 turrets, +0x24 buildings, +0x3C the cities.
  `AddCityData` 0xFF2B20 adds popcount(city +0x28) to +0x20 and (city +0x24 minus that) to +0x24, then the push_back.
* ✔ FillPlanetDataForTechLevel level 5 (0xB96E90) = GameAlloc(0x50, ...) + cCivData ctor 0xFF32F0 + pol, the species,
  then per city GameAlloc(0xC4, 0x1465A70, 0, 0, 0, 0) + cCityData ctor 0xFF1B60 (reserves 10 building entries),
  size 2 or 4 (+ income 150), the wall style, AddCityData; then cPlanetRecord_AddCivData.
* ✔ 0xFF1500 (the building vector's insert, thiscall(vector, pos, const entry*) ret 8) is an insert before a position:
  with pos == end it copies downwards from end - 0x38 and runs past the vector's start (lab crash 20261115-132419 at
  0xFF1550 on an empty list). An append is the game's reserve 0xFF13E0 (thiscall(vector, n) ret 4) and a copy of the
  plain entry at the end.
* ✔ The mod writes a guest's own colony cities back into a restored record (space_allies.cpp cities_apply): into the
  civilization FillPlanet made, a missing city made as FillPlanet makes one; not into the active planet's record (its
  live cCity objects point at the cCityData, +0x2F0). A planet of the system the ship is in has a cPlanet in the star
  manager's list (+0x50) but no cities: its record is written.
* ✔ `TransferStarOwnership` 0xC353A0 (cdecl(star, newPol), plain ret) is the game's change of a star's owner: the old
  empire's RemoveStarOwnership 0xC35040, the new one's AddStarOwnership 0xC34300 (every tech-5 planet of the star
  converted, ConvertPlanetOwner 0xC73940), then per planet record 0xCE6AD0 / 0xAEAAC0 / 0xAEA6A0 (not traced). Its
  callers: 0xAEA092 (a comm event), 0xC8D1E3, 0x1059D2D. The old owner must be an empire (a star of nobody: `this`
  null). Lab (space_empire fixture, lane 9): the guest's game took an NPC's only star (its home star): the empire was
  gone from that game (GetEmpire of its pol null), no fault, the planet's 10 cities became the guest's empire's.
* Restore rule (space.npc_star_colonies): a guest's own colony whose star belongs to an NPC empire in the host's world
  (bought or conquered in the guest's game) gets the star taken in the guest's copy with TransferStarOwnership; never
  on the host, never a partner's mirror empire. The host's world keeps the NPC's star: the allies mirror does not show
  that colony (BUG-0197) and the NPC's AI goes on there in the host's game.
* ✔ FillPlanetDataForTechLevel's number of cities for a record-level colony is not fixed: 2 in the space fixture's
  home system before the merge of E3 (BUG-1148, the ecosystem sync), 0 after it (lab 20261115-140828: the colony a
  civilization of the guest without a city); 0xBBE5E0, the colony city count of a planet, reads the ecosystem level
  (docs/re/space.md#space-ecosystem, PlanetRecord_EcoLevel). The restore makes every city the guest had, any count.
* ? Not done: the ornaments (+0x90), walls (+0xA4), the 14 u16 and the two handles are not carried (the city maker
  makes walls and ornaments of its own); a generated city beyond the guest's count stays; a guest colony made from
  a planet only partly the guest's (some cities captured, the star still the NPC's) is taken whole.
## A planet's ecosystem: placed plants and animals, the food web, the stabilized level (2026-11-15, fix/w51-eco)
<a id="space-ecosystem"></a>

BUG-1148 (a guest's populated, stabilized T1 planet was empty and not stabilized on the host). Ghidra GOG 2024
(`tools/ghidra/q.sh`) and runtime lane 6 (`space_free`). ✔ = runtime or decompile checked, ~ = inferred.

**Where the game keeps it.**
* ✔ `cPlanetRecord` **+0xBC** plant species, **+0xD0** animal species: eastl `vector<ResourceKey>` (begin, end,
  capacity; 12-byte keys: plants `{inst, 0x438F6347 flr, 0x40666200}`, animals `{inst, 0x2B978C46 crt, 0x40626200}`).
  Runtime `space_free`: the home planet 00460035 (type 5, b0 = b4 = 0.5, T score 3) holds 9 plants and 9 animals;
  02460035 (type 3, b0 0.63, b4 0.27, T score 1) 2 plants, 0 animals; 01460035 (type 2, T score 0) none. The planet
  generation 0xBAD5D0 (from 0xBADEA0 <- GeneratePlanetsForStar) fills both lists with `cStarManager::PickPlantSpecies`
  0xBAC9C0 / `PickAnimalSpecies` 0xBACE60 from the terrain's default flora 0xBAD210.
* ✔ The record's **type +0x28** (PlanetType: 2 T0 .. 5 T3) follows the T score, not the ecosystem: the terrain tick
  0xC83280 calls 0xC716F0 (`record +0x28 = 2 + CalculateTScore(+0xB0, +0xB4)`) when the score changes.
* ✔ The **food web** is read from the lists' order (0xBBC9E0 / 0xBBCAC0 / 0xBBCBA0): row n (T level n) = the n-th
  plant of each of the three size classes (`SporeCoop::PlantCargo_SizeClass` 0xB8F9B0 on the plant's cargo template:
  0x6D60A1CC, 0x029C388A, 0x3A8BE428; the home planet has 3 of each), the (2n-1)-th and 2n-th herbivore and the n-th
  carnivore (species profile +0x608 != 0; the home planet: 6 herbivores, 3 carnivores). A sanctuary (record +0x2C &
  0x800) counts its plants instead.
* ✔ **The stabilized level** is `SporeCoop::PlanetRecord_EcoLevel` 0xBBCFB0 (record, ret 4): the highest n up to the T
  score with at least 3n animal species; it decides the planet's colony city count (0xBBE5E0, the colony tool's
  Update 0x1058B30) and the tooltips. Runtime: 02460035 is 0 with its 2 plants; after one plant of the missing class,
  two herbivores and a carnivore it is 1 (both games, lab lane 6).
* ✔ The game removes species by its rules (0xBBF420, 0xBBCD00 -> 0xBBC6B0 / 0xBBCC80 -> 0xC74770
  `PlanetRecord_RemoveSpecies` erases from the list): every row above the T score dies out, and a row with fewer than 3
  plants loses its animals. So a T0 planet holds no species, and a T1 planet's animals need their plant row.
* ✔ A per-planet entry of a map in the noun manager's window object (+0x11C0, 0xBA4FB0(&PlanetID)) keeps +0xA0 the
  highest T score reached (the "planets terraformed" badge, AddToBadgeProgress 3 in 0xC83280) and +0xA1 the food webs
  completed (animals / 3; the "food webs" badge 10 in the landing 0x1032BD0). Local progress, not synced.

**How a placement adds a species.**
* ✔ `cDropCargoToolStrategy::WhileFiring` 0x105AA10: cargo type 1 (animal) makes the creature at the beam point
  (0xAD0450: `CreateHerd` 0xB23920 + `cCreatureAnimal::Create`), type 0 (plant) a plant through `cGamePlantManager`
  (0xB2B570), type 6 an animal of the abduct kind, 4/5 artifacts (planet objects through 0xC73340). No T-score check
  (Update 0x1056B80 / WhileAiming 0x1054030 only test the tool and the selected item).
* ✔ The drop's landing (the cDropToGroundLocomotion handler 0x1032BD0) calls **`SporeCoop::PlanetEco_AddAnimal`
  0xC82590** (at 0x1033300) / **`SporeCoop::PlanetEco_AddPlant` 0xC81C50** (0x1032FE7, 0x103349D): thiscall on the
  planet's terrain data (planet +0x154; data +0x4C is the planet), `(const ResourceKey* species, const Vector3* pos,
  bool player)`, ret 0xC. They put the species into the terrain's grid cell of `pos` (6 faces x 4 x 4 cells of 0x54 at
  data +0x50; a position of 0,0,0 divides by zero there) and append it to the record list when it is new and the list
  holds fewer than 9 (0xC82340 -> 0xC73460 push_back, 0xC81A30 -> 0xC80B70); the plant one also regrows that size
  class (0xB2BD20 / 0xB2A890). With `player` set: the third, sixth, ninth new animal shows the food web event
  0x739DC1E3, a plant row sets data +0x2031 and shows 0x398341C. The planet fill 0xFF73E0 calls them with player 0.
  This is the hook point: both are hooked by space_eco.cpp (the player flag = the own placement).
* ✔ `SporeCoop::KeyVector_InsertValue` 0x4E3E80 is eastl DoInsertValue: with room it copies end[-1] up first, so it
  is only for a full vector (the game's push_back 0xC73460 writes in place while there is room). Called with
  position == end on an empty vector with room it read before the buffer and faulted at 0x4E3F4D (lane 6, the first
  version of the sync).

**How the planet's creatures come back when a player arrives.**
* ~ superseded (2026-11-17): see [space-eco-spots](#space-eco-spots) (a species new to the record gets a herd of
  its own at every landing). The planet entry 0xFF96B0 (from 0xFDF9E0 <- `cAppModeSpace_LandOnActivePlanet` 0xFE0E00) walks the record's
  planet objects +0x134 (`cPlanetObjectData`, 0x2C bytes: +0x28 flags): flag 4 with a key that is in +0xD0 gets a
  herd through `SporeCoop::PlanetEco_SpawnHerd` 0xACF320 (thiscall on `PlanetEco_HerdSpawner()` = [0x167EB3C],
  `(const ResourceKey*, const Vector3*)`, ret 8: CreateHerd, enabled, the members put on the ground by 0xACEB10);
  then, with 2 % chance, one herd of a random species of +0xD0. Flag 0x40 objects go to the sanctuary 0x1043FE0.
* ✔ Runtime: 02460035 has no planet objects; after the host's record got the guest's 3 animal species while away, the
  host landed and saw no creature of them in 15 s (`coop.space eco`, `#0`). A dropped animal is no planet object
  (only the sanctuary path 0x1043FE0 writes flag-0x40 ones); ~ where the game keeps a player's dropped herds between
  visits was not found (not in the record; ~ the profile's planet cache `Planets.package`, local to each game).
* Plants: ~ the plant manager grows the planet's flora from +0xBC when the planet loads (the regrow calls above); not
  checked on the screen.

**What the sync does** (space_eco.cpp, `space.eco_sync`): after the own placement (the two hooks, player flag) the
lists of that planet go to everyone while they change (K_ECO 90, with each species' drop position, at most once a
second, 30 s after the last placement). A game on that planet adds the missing species through the same two
functions (player 0) and a herd of each new animal species (PlanetEco_SpawnHerd at the sender's position); a game
elsewhere writes its record's lists (push_back as the game does, the grow through KeyVector_InsertValue) and owes a
herd of each new animal species for its next landing there (3 s after it); a planet not generated here (or outside
Space) waits until it is. The host keeps the latest lists per planet and sends a star system's to a partner entering
it, all of them to one who joins. Test `space_eco` (`coop.space eco place`, the game's own function with the player
flag; the real cargo drop is not driven: 02460035 runs its story scene "a crashed spacecraft" on landing, which
hides the palette).

## Terraforming records for a game outside Space or without that star, and for later players (2026-11-15, fix/w51-eco)
<a id="space-terraform-late"></a>

BUG-1155 (audit of 0.7.15 wave E, Space item 4), after [the far records](#space-terraform-flag) of BUG-0883 / BUG-1042.
* ✔ (code) K_TERRA_REC was applied only when the receiver was in Space and its game had generated that star's planets
  (`planet_record_checked`: star +0xAC count, BUG-1042); otherwise it was dropped, and the sender sends only while the
  record changes (30 s after the last change). So an editor visit, an adventure, or a star the receiver never came
  near lost the terraforming for good; when the host was that receiver, it never reached the host's record nor its
  save. A player who joined later got only what the host's share save held.
* Now (`space.terra_rec_late`, spacecoop.cpp): a skipped record waits per PlanetID (at most 128) and is applied in the
  first Space second its planet exists here (a jump into the system generates it: RequirePlanetsForStar); the host keeps
  the latest values of every planet it sent or received (at most 64) and sends a star system's to a partner whose
  place enters that star, all of them to a partner it sees for the first time (a join). Both reset with the Space world
  (world epoch) and the session. The same holds for the ecosystem lists ([space-ecosystem](#space-ecosystem)). Test
  `space_terra_late` (`coop.space away`, `coop.space nogen`, `coop.space terrarec`, `coop.space jumpto`).

## A star's planet list is empty for a moment after a save (2026-11-16, fix/w51-t3)
<a id="space-save-planet-gap"></a>

BUG-1203 (0.7.15 final check: the host's game saved itself every 8 s).
* ✔ (runtime, diagnostic build, lab 20261116-085747 lane 6, space_allies_near): right after each save of the game
  (`space: saved world`, the save hook of space_allies), the first read of the player empire's stars (cEmpire +0x88)
  found the star of a colony in another star system (0046000C) with its planet list +0x84 empty while its planet count
  +0xAC still said 3 (flags 00021038); one second later the list was back with the colony. Seen after every save of
  the session (4 of 4), the same with the colonies 01460035 / 00460014 of the `space_free` fixture (lab 20261116-084330).
* ? Who empties and refills the list (the save writing the planet records, or the star manager releasing the planets
  of a star system other than the current one and the next RequirePlanetsForStar making them) is not checked.
* Consequence for the mod: space_map.cpp's read of the own colonies (read_local) lost that colony for one read, so the
  roster went 2 -> 1 -> 2 after every save: the guests' allies mirror of it went and came back, and the E2 autosave
  took the count increase for "a colony founded" (a save, another gap, another save). Now a star whose planet list is
  empty while its count is not keeps the colonies the last read found there (`space.roster_planet_gap`), and the
  autosave's milestone is a colony id never seen in the world (`world.autosave_colony_ids`, autosave::NewIds).

## Why only lane 5 had NPC ships without a model (2026-11-16, fix/w51-t3)
<a id="space-gfx-cache-models"></a>

Follow-up of [lane 5's cache](#space-lane5-pollination) (its last point was inferred), BUG-1213.
* ✔ With BUG-0546's Sporepedia cache, lane 6's host had no ship without its model in 4 arrivals at star 004A0014 (lab
  20261116-090823); with its GraphicsCache.package and GraphicsCache.001.package moved aside (the game makes empty ones)
  the first arrival had two (`ship models defaulted 2`, manual run 2026-11-16). The baked models in a profile's
  GraphicsCache make those UFO keys known to the resource manager (vt 0x30 lookup, creations::key_known), so the game
  builds the ship. A player whose GraphicsCache never baked those ships is in lane 5's case (the guard of BUG-0546).

## Where placed plants and animals stand: the terrain grid, the herd homes (2026-11-17, fix/w51-space3)
<a id="space-eco-spots"></a>

BUG-1224 (key frames of [the ecosystem sync](#space-ecosystem): a tree the guest planted stood only in the guest's
game; the host's herd and the guest's were at other places). GOG 2024, Ghidra and runtime lane 7 (`space_free`, planet
02460035), 2026-11-17.

**Plants.**
* ✔ (Ghidra) `PlanetEco_AddPlant` 0xC81C50 puts the species into the terrain's **grid cell** of the point: the face of
  the largest coordinate (+z 0, -z 1, +x 2, -x 3, +y 4, -y 5), i = (int)((a / b + 1) * 2), j = (int)((c / |b| + 1) * 2)
  clamped to 3 (a, c the other two coordinates in the order of the code), cell n = i + (j + face * 4) * 4, at terrain
  data **+0x50 + n * 0x54**. A cell: +0 a count, **+4 + class * 0x10 one plant species per size class** (class 0
  3A8BE428, 1 029C388A, 2 6D60A1CC: key, amount; 0xC81A30 replaces the slot), +0x34 the animal slot(s) (key, amount).
  The plant manager's 9 models (0xB2BD20, `cGamePlantManager`) come from the record's +0xBC; which of them grow where
  is the cells'. `coop.space eco cell <x> <y> <z>` prints a point's cell.
* ✔ (runtime) The flora of a cell is the same in every game whose cell holds the same species: the host's game,
  given the guest's plant through AddPlant at the guest's point (player 0), showed the same trees at the same place
  (same camera, lane 7 manual and lab 20261117-124504 frames space_eco/02_eco_landed_spot_*). The record's list alone
  (what a game away from the planet got from K_ECO) left the host's cell without it: the trees stood only in the guest's
  game (manual lane 7: the host landed, the same camera showed bare ground).
* ✔ (runtime) The placing game keeps its cells while the session runs: the guest took off and landed again and its
  trees stood where it planted them. ? Across a save and a load of the world: not checked.

**Animals.**
* ✔ (Ghidra) `SporeCoop::PlanetEco_DropAnimal` 0xAD0450 is the cargo drop's creature (thiscall on the herd spawner,
  `(cSpeciesProfile*, const Vector3* pos)`): a herd of one, `cCreatureAnimal::Create(pos, profile, 1, herd, 0, 1)`.
* ✔ (runtime) `PlanetEco_SpawnHerd` 0xACF320, which the ecosystem sync used for a partner's animal, makes **one
  epic-size creature** (hp 3500, census scale 13..17, a giant on the screen, frame out/lane7/shots/w51space3/epic_g.png
  of the manual run), not a herd of normal animals: it is the planet entry's spawn of its epic planet objects. The
  drop's function makes one normal adult (hp 14, scale ~2.1) at the point, on the ground.
* ✔ (runtime) **A herd's place is each game's own choice, on every landing**: after its record had the species, each
  game's planet entry made a herd of 7 of it (hp 14, one young hp 7) and a planet object `[t0 f24 <species>]` in the
  record's +0x134, at a spot of its own: the host (-37 159 453), after landing again (-125 107 480); the guest, after
  landing again (-112 -117 479). So not even the placing game shows a dropped animal where it was dropped on its next
  visit; another game cannot either. What every game agrees on is the species list, the stabilized level and (while
  both are there) the drop's own creature at the drop point.
* CORRECTION (2026-11-17, fix/w51-space3): "the planet entry 0xFF96B0 makes herds only of the record's planet objects of
  flag 4 ... plus, with 2 % chance, one random species" ([space-ecosystem](#space-ecosystem)) does not hold for a
  species new to the record: the entry made a herd of 7 of the one new animal species (0654E276) at every landing of
  both games in the manual run above (and a flag 0x24 planet object for it). The BUG-1148 observation "the host landed
  with the guest's 3 species and saw no creature of them in 15 s" was not reproduced here (lab 20261117-124504: the
  spot herds were made 3 s after the landing because none of the 3 species had a creature yet).

**What the sync does now** (space_eco.cpp, `space.eco_spots`): each species keeps the spot the sender placed it at
(already in K_ECO; a known species placed at a new spot is sent too). A game on that planet puts each spot's species
into the cell of the spot through the game's own AddPlant / AddAnimal (player 0), also a game that arrives later (3 s
after its landing; once per spot and terrain: a planet loaded again is put again), and makes the drop's own creature
(PlanetEco_DropAnimal, on the ground under the point) where it has none of that species. Off: the record's lists only,
the old herd spawn (an epic).

## The galaxy menu's intro state and its main menu panel (2026-11-18, fix/w53-menuintro)
<a id="space-menu-intro-state"></a>

* ✔ (Ghidra, GOG 2024) `GalaxyGameEntry_IntroMessages` 0xDEA820 (thiscall(handler, msg, data), ret 8) keeps the intro
  state at [GalaxyGameEntry_ptr 0x16A1344] +0x1EC: 0x61D72DE (the player's Escape on the video, `CheckEscape`) -> 3;
  0x49731AD (the video's end, `StopMovie`) -> 4 when the state is 3 (no intro), else 5 and PlayCinematic "GGE_intro"
  (its result ignored); 0x44F1189 whose data +8 is the GGE_Intro id (`EndCinematic`) -> 0xAD7DC0(0) (hides the cinematic
  manager's letterbox windows, +0x44), 6, posts 0x66F8F25 and releases [gge +0x1AC]; 0x66F6B6F (the skip, also posted by
  `GalaxyGameEntry_SplashEnd` when gge +0x1F3 is set) -> the same without the id check. The key handler 0xDEA5B0: Escape
  while the video plays (and IAppSystem vt 0x54) -> SplashEnd, 6, posts 0x66F8F25.
* ✔ (Ghidra) The menu's update 0xDEAF70 (thiscall(this, float dt)): the splash tick, then, only when no movie plays and
  the state is 6, the "UI/DBCheck" once (the lanes' "Network play disabled" box) and then 0xDE9550. 0x66F8F25 is also
  taken by the music state handler 0xEA9DA0 (menu music 0xF9FE9926). ? Which call shows the main menu panel 0x0615A5FF
  at state 6 was not traced (0xDF9740, vt +0x18 of the menu UI state vtable 0x147EF70, shows it when gge +0x108 == 2).
* ✔ (runtime, lab 20261118-135136, `world.menu_intro_return` off) the lab's quick load: the host's video ended in the
  Creature stage, the handler set 5 and BUG-0626 refused the intro there ("would start outside the menu"). The state
  stayed 5 for good; back in the galaxy menu (`coop.menu`) the panel 0x0615A5FF stayed hidden (fl=0x2): only the galaxy,
  the Spore button and Register (key frame 01_menu_host.jpg). The guest of the same run (joined after its video) had 6
  and its panel. Before BUG-0626 (0.7.8) the intro played in the stage and `menu_intro_tick` ended it with EndCinematic:
  0x44F1189 set 6, so this is a side effect of the 0.7.9 refusal.
* Who meets it (inferred): a load that leaves the menu before its video ended (~16 s): the lab's fixture loads, a
  player who opens the co-op window with F9 during the video and joins (the panel and its Co-op entry are not up yet).
* ✔ (runtime) `coop.menuintro` (MessageSend 0x49731AD in the menu) plays the intro there and the panel comes ~10 s
  later; the skip 0x66F6B6F (MessagePost, as the game posts it) gives 6 and the panel within a second.
* Fix BUG-1260 (`world.menu_intro_return`, world.cpp): in the galaxy menu, state 5 with no cinematic playing and no video
  for 1 s gets the skip 0x66F6B6F outside the frame (log "back in the galaxy menu with its intro never ended";
  `coop.status` "menu intro ended at the return N"). Lab 20261118-135316: the host's panel shown at once (16 s into the
  session), 01_menu_host.jpg shows Play / Create / Share / Galactic Adventures / Co-op.

## Lineages fork: adventure goals, objects, play states, sides (2026-11-19, docs/lineages-re)
<a id="space-lineages-adventure-goals"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Steam 3010a413 / GOG 2024 code, two games on one PC (fork BUG-9003, 9089, 9113, 9114, 9200, 9201). Adds to
docs/re/adventure.md#adventure-two-captains, #adventure-puppet-herd and #space-fork-adventure-notes.

* ~ Goal kinds (goal entry type): 1 move-to (Adventure Town's first goal, class 1210, required count 1), 2 talk
  (class 1147), 3 defeat (counts up to its required), 11 defend (done at the mission's end).
* ~ Writing a goal's count alone does not advance the act; the credit call does:
  `SporeCoop::ScenarioCreditGoal` 0xF1ACF0 (CountGoal, thiscall(play, goal, spatial, spatial2) ret 0xC). A talk goal
  is credited by the game with the speaker NPC's spatial (object +0xC0) and a null second spatial; the null-spatial
  fallback (the captain) also credits a talk goal and enters the next act without faults. For a defeat goal the
  spatial is the defeated object's cSpatialObject (building +0x34, the cast 0x1186577).
* ✔ The game checks a defeat goal against the targets still alive: a credit held back until after its target died
  failed the mission at once ("You can no longer complete this goal: Destroy Big Evil Keep (0 of 5 destroyed)"). So
  defeat credits must stay native in every game; what is shared is the death.
* ~ `cScenarioPlayMode::SetState` 0xF1A9C0 thiscall(play, int state): play +0x90 = state; 3 playing, 5 success,
  6 failure; a new state 4 after 5 / 6 is ignored. objdump (2026-11-19, docs/lineages-re): the function starts
  `mov eax,[esp+4]; ... mov edi,[esi+0x90]; cmp edi,eax`, then `cmp eax,4`.
* ~ An adventure object's marker (object +0x18) holds the spawn type +0x00, position +0x04..+0x0C, orientation
  +0x10..+0x1C, byte-identical in every game of the same adventure; FNV(marker[0..0x24) + class (+0x1C)) works as a
  shared object id. Markers are separate allocations (no array to index). Soldiers spawned from one marker share that
  id, so an id names a group; the object serial +0x24 is the per-creature key.
* ~ Adventure buildings (noun 0x70703B3) are cBuilding: combatant at +0x120 (vtable 0x1AA7A70 in a relocated
  runtime image, slot 6 = cBuilding::TakeDamage), hit points at combatant +0x38. Creatures (noun 0x18EB45E): combatant
  +0x5A8.
* ~ An object that leaves the object list unhurt was removed by the adventure (a load, an act), not killed: a run
  where one game loaded while the other played counted 134 false deaths before that rule.
* ~ A creature puppet needs scenario data: GetScenarioClass 0xB18470 returns null for class index -1 (the crash of
  #adventure-puppet-herd); the captain has class index -2 and a non-null scenario marker. The fork's prototype binds
  each remote body to the avatar's herd, class -2 and a resource-owned captain marker; two native
  SetCurrentAct(currentAct, false) calls per game kept each body, 0 faults. A backward SetCurrentAct(0, false) is
  invalid: the earlier move target is gone, both missions fail with an unavailable-goal message; the game's own
  Replay restores the mission.
* ✔ The scenario scales each captain: GetScale 2.093 in "Bahaha 500 Desert Time Trials", 2.000 in "City Assault"
  (bounding radius 3.16 / 2.88); a body made from the partner's species keeps the species' scale (1.585 / 1.576 for
  the 2.093 captain), about 75 %. (Ours: 3.0 in the tutorial adventure, #adventure-puppet-herd: the scale is per
  adventure.)
* ~ City Assault has about 85 scenario creatures (noun 0x18EB45E with a marker): classes 1026 / 1027 (two armies,
  94 / 102 hp), 1083 / 1141 / 1152 (city defenders, 22-208 hp), 1069 / 1096 / 1145 (50000 hp, characters near the
  start). The allied army wins it by itself in about 3 minutes (about 8 minutes after the intro at 10 FPS).
* ✔ A scenario creature's side is its cGameData political id (object +0x30): 1 for the captain, its army (class
  1027) and characters (1069), 2 for the enemy defenders (1083); class 1152 had 0x580 (not analysed). The host's
  creatures attack bodies of the other side: a partner body with -1 was picked as the AI target but never struck,
  with 1 it was struck at once. Marker +0x18 and class +0x1C do not decide it.
* ~ Object +0xE88 is a small per-creature value (0x201 for the captain, 0x10D..0x2103 for others, 0 for a spawned
  body), not a side. (Ours, docs/re/tribe.md: CreaturePlayAnim 0xC122F0 writes +0xE88 = the new animation track;
  the fork's values may be that.)
* ✔ Skipping `NPCTickAI` for a guest's scenario creatures and driving them from the host's states keeps them within
  1.3 m (p90) of the host's, health equal, at 10 FPS on both games.
* ✔ A guest's scenario spawns its own waves from markers (about one creature every 2 s): with the host driving, the
  guest had 80 living creatures with no host partner after about 3 minutes, 56 of them at 0 hp.
* ✔ A guest's creature given 0 hp by TakeDamage stays alive (`is_dead` 0) when its AI is skipped: the death runs in
  the behaviour tree (docs/re/creature.md 14.1); Die plus the death animation makes it a corpse within a tick.

## Lineages fork: Civ to Space launch, captain and ship keys, flight training (2026-11-19, docs/lineages-re)
<a id="space-lineages-launch-captain"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Steam 3010a413 (fork BUG-9071, 9087, 9187). Adds to #space-fork-adventure-notes and our captain notes (cEmpire +0xC4,
`SporeCoop::cEmpire_GetCaptainKey` 0xC310F0 / `cEmpire_SetCaptainKey` 0xC31100, NameCaptainDialog 0xE1DC60).

* ~ The player empire's spacecraft setter `SporeCoop::Empire_SetSpacecraftKey` 0xC358A0 thiscall(cEmpire*, const
  ResourceKey*) ret 4: compares and writes the 12-byte key at cEmpire +0xB8 / +0xBC / +0xC0, then iterates the
  empire's ships. objdump (2026-11-19): `push ebx; mov ebx,ecx; mov eax,[ebx+0xB8]`. The captain key is at +0xC4..+0xCC
  (setter 0xC31100, one key pointer, ret 4). 0xE1DD8C sets the generated first captain, 0xFE2C7B the editor's saved one.
* ~ A guest at Mission Control had an empty captain resource at cEmpire +0xC4. Two games can generate identical
  instance ids for different designs, so the host's world package could shadow a guest's own UFO in EditorSaves.
* ~ The accepted ship result: 0xCFD7AB compares the editor context with 0x0116D51D (objdump: `cmp eax,0x116D51D`),
  writes the ship key to the player's +0x1168 (mSelectedUFOKey) via 0xCF6F20, and asks for the Space transition at
  0xCFD809 (`call 0xE3E350`). Replaying only those calls on a cold Civ checkpoint showed the Space loading screen while
  the simulator stayed in Civ: the normal History request keeps the editor and its result processing together. The
  EditorRequest takes an existing named creation by its model key +0x10 and a first-time flag +0x20.
* ~ On the first flight the game checks the empire's captain: 0xFE11FE calls 0xC310F0 (returns empire +0xC4),
  0xFE1203 tests the instance, 0xFE1208 calls 0xE1DC50 (the naming prompt) when it is 0 (objdump 2026-11-19 shows
  exactly this sequence). A founder's saved captain can be supplied at that check.
* ~ The start-up layout 0x06776FE1 can overlap Mission Control and block clicks in an early load; the fork waited 600
  start-up frames and checked that layout was gone.
* ~ Civ History's root window 0x8C509D6C stays enabled after the real editor opened: a root's existence is not its
  visibility (check the caption's ancestors and the current mode). A city's readiness can come before the arrival
  cinematic and its History confirmation.
* ~ The homeworld flight training: seven orbs, the last one needs a descent from the cruising height; the tooltip
  changes from "more cities" to "more city" at one remaining; Mission Control then awards Captain and offers the
  interplanetary drive. cMission +0x16C the target animal's profile, +0x170 its resource key (ModAPI cMission.h);
  read through the mission noun vector (GetData) in the scan and weapon lessons it named the species shown in the HUD.
  Killing ordinary members did not advance the diseased-animal counter, killing the designated ones did. A completed
  objective can keep mission state 3 until its dialogue turn-in.
* ~ Scanning the crashed ship's wreck (the gear scanner) adds the interstellar drive 0x2569FAE8 to the tool inventory
  by itself (no grant). The wreck's GetNounID returns 0x18C88E4, the noun of the city ornaments (#space-city-ornaments);
  the fork's vtable 0x01192100 / getter 0x0098F980 are relocated runtime addresses: in the GOG 2024 exe the getter's
  bytes `B8 E4 88 8C 01 C3` occur only at 0x86ED80 (search 2026-11-19, docs/lineages-re). The mission's +0x1E8 target
  planet pointed at another planet than the HUD's current objective: do not take it as the HUD destination.

## Lineages fork: pirate raid fleets and enemy ships (2026-11-19, docs/lineages-re)
<a id="space-lineages-raids"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Steam 3010a413. Adds to section 6 (Raids) above; see the CONFLICT line there about 0xC5B530 / 0xC5B540.

* ~ The fleet builder `SporeCoop::RaidBuildFleet` 0xC5C4C0 (plain ret per objdump 2026-11-19) returns to 0xC5E5B5 in
  the raid's first waiting-for-raid branch; it appends 32-byte ship records to the mission's +0x238 vector. The bomber
  count is +0x1F8 (set by 0xC5B530), the raider count +0x1FC; adding a bomber also rolls escorts.
* ~ `SporeCoop::RaidAppendEntry` 0xC5C3F0 (thiscall on the vector, plain ret) appends an empty ship record with
  parent index -1; the spawn loop accepts -1 as an independent ship at 0xC5D3F6 (objdump: `mov eax,[edi+0x1C];
  cmp eax,-1`). Appending type-2 raiders this way gave 4 native enemies plus 3 added ships on a four-seat planet,
  6 plus 1 on a two-seat one; the native bomber stayed one.
* ~ Enemy empires are the cEmpire enemies vector +0x5C; 0xC34750 (`cEmpire_AddEnemy`) compares and AddRefs the empire
  pointers. Pirates have political id 0xFFFFFFFF.
* ~ A 250-HP native bomber had a maximum of 362.5 HP on both games after the fork's scaling (fork design, not the
  game's); a 20-point native hit took 23 HP.

## Lineages fork: the galaxy menu's planet entries, the homeworld card, ornament models (2026-11-19, docs/lineages-re)
<a id="space-lineages-menu-card"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Steam 3010a413 read from a running game's memory, then Ghidra on that dump (fork BUG-9188). Adds to the
`SporeCoop::GGE_PlanetSet_ptr` / `GGE_RebuildPlanets` / `GGE_PlayStep` entries of overrides_dc04aee5.sym.

* ✔ (runtime) The planet entries (0xBC bytes) of a slot with two saved planets: 8 entries, +0xAC 1 for the two with a
  save, 0 for six empty stars; +0xAD 1 for all; +0x30 a different id per entry with +0x34 0x2F7D0004 and +0x38
  0x02E9A2CA on all (? a key of the entry).
* ~ (Ghidra) `SporeCoop::GGE_FillSaved` 0xDF7F30 fills one entry per star id in the star manager's list +0xF0..+0xF4
  (the slot's saved games), `GGE_FillEmpty` 0xDF7CB0 the empty stars, `GGE_MakePanels` 0xDF9200 their panels. Entry:
  +0x00 the planet's name (eastl::wstring; the save is "<name>.spo" in the slot), +0x10 an empty star's name, +0x3C the
  planet's species key, +0x48 its cSpeciesProfile (the creature on the panel), +0x80 the position, +0x8C the save's
  state (0 ok, 3 missing), +0xA8 the tech level (0 none / Cell, 1 Creature, 2 Tribe, 4 Civ, 5 Space; 5 also for empty
  stars), +0xAC has a save, +0xAD shown.
* ✔ (runtime) The slot's GGEUserData.dat is a DBPF (version 3) with one compressed record (418 bytes on disk) naming
  the saved games. A .spo of another galaxy copied into the slot is not listed (the same 8 entries).
* ~ Play on a saved planet: the menu's Play step 0xDEC130 checks "<name>.spo" in the slot (0xB27580) and shows "Bad or
  Missing Saved Game" when it is missing, else calls `GGE_PlayByName` 0xDEBE70 (thiscall, the name, ret 4; objdump
  2026-11-19: `ret 4` at 0xDEBFBF), the only caller of LoadGameByName. A mod that plays a planet without a local file
  hooks the step, not PlayByName.
* ~ The homeworld card left of the palette is window 0x05D646C8; its picture is window 0x036C0957 with an
  ImageDrawable (vtable 0x01B63248 in that relocated run, which is our 0x01443248 + 0x720000): drawable +0x28 the
  image, image +0x04 its texture, image +0x1C / +0x20 its size (128 x 128 loaded, 1 x 1 and no texture when not). It
  shows the species' png 0x2F7D0004 in the creature group 0x40626200 (the Sporepedia card); group + 1 (the plain
  thumbnail) alone did not fill it. A guest lacks that png for the host's own creature. Not checked: NPC empires'
  cards on a guest.
  Note: our docs/re/creature.md#creature-posed-top-portrait has the ImageDrawable's Image at +0x24 and the size at
  that object's +0x20 / +0x24 for the Creature HUD portrait: another window, or a disagreement (not settled).
* ✔ (runtime, Creature stage) An ornament of noun 0x18C88E4 made by a mod carries any creation's model: 0xC6F910 alone
  drew nothing for a vehicle or building key, SetModelKey (spatial vt 0x94) after it drew the model; vt 0x38 / vt 0x3C
  move it every frame, vt 0x44 only once.
* ~ A memory dump of a running game holds SporeKit's hooks: a hooked function starts with a jump out of the image and
  does not decompile; read it past the first instruction, or dump the game before the mod hooks it.

Not imported (the fork's own mod design or test runs, not game facts): the launch vote and retained Civ victory, the
reserved seats, the fleet leader per place, the per-player Space lists keyed by identity, the Space difficulty per
party, the adventure objective journal, the four-founder launch and the training, wreck and core-ending
qualification runs.
## The captain's item list and why it is null (2026-11-18, fix/w55-captain)
<a id="space-captain-items-null"></a>

GitHub #203 (0.7.15.1, GOG 2024, Windows, a guest in the host's Space world, `-locale:ru-ru`): five crashes, all
`0xC0000005 at 0x5971D4` (read of 0x4D04, ecx 0), unhandled, the main thread, return 0xF17A1E; one through
SpaceGameUI_ShowCaptainScreen (the rank badge), one through the window manager (Accept of an adventure mission). Static
analysis (Ghidra, GOG 2024), no lab run yet:

* ✔ The captain panel `SporeCoop::CaptainPanel_Show` 0xFE7560 (thiscall(handler, mode) ret 4): mode 1 is the Galactic
  Adventures mission screen (returns early), modes 0 (the rank badge) and 2 (Accept: `SporeCoop::CaptainPanel_OnMessage`
  0xFE7CF0, control 0x075DD108, call 0xFE7F6F) build the full panel: `SporeCoop::CaptainItems_Palette` 0xF179E0 with
  the player empire's captain key (cEmpire +0xC4) at 0xFE796E, then the stats `SporeCoop::CaptainPanel_Stats1..3`.
  Both routes of the report end in the same call; the crash stacks show 0xFE7973 (the badge) and 0xFE7F74 (Accept).
* ✔ 0xF179E0: `SporeCoop::CaptainProps_Get` 0x5BF1E0 (PropManager vt 0x2C: the property list of the creation, key
  {instance, 0x00B1B104, group & 0xFFFFE5FF | 0xE500}, for a creature of group 0x40626200 the group 0x4062E500), then
  `SporeCoop::CaptainItems_Load` 0x5BF2E0 (property 0xC339D5C7 names the items config; a new cCollectableItems,
  LoadConfig, the unlocked keys of the arrays 0xBEAC70B6 / 0xC285E3DB), then `SporeCoop::CollectableItems_5970D0`
  (list, 0) without a null check. The reporter's stack at the fault still holds the looked-up key: 292845D0 /
  00B1B104 / 4062E500, and 0xC339D5C7.
* ✔ The list is null when either is missing (the property list or the 0xC339D5C7 property; App::Property::GetKey is
  null-safe, 0x6A1250). The game's other users take a null list as "no items": the palette filter's checks 0x5C6820 /
  0x5C66E0 (null: available), 0x5BF710 and 0xFDBF80 (checked); only 0x5970D0 (callers 0xF17A19, 0xF16CED, 0xF125BB)
  dereferences it. The rest of 0xF179E0 stores the list (null allowed) into the palette filter +0x10.
* ✔ Whose list: the captain's property list is a resource next to the creation (written by `SporeCoop::CaptainProps_Save`
  0x5BF220 into the creation's database; cEmpire 0xC32AE0 follows its property 0x0D8A4BC9 to a newer captain version).
  The reporter's captain 292845D0 is one of the host's own creations ("the host's own creation 292845D0 ... is
  7DB7E46D here" in the guest's log, then the species alias of BUG-0200). coop sends a host's own creation with the
  model, metadata, pictures and creaturedata of its group (creations.cpp `records_from_game` keeps the creation's own
  group and type only), not the 0x00B1B104 resource of group | 0xE500: **a guest in the host's world never has the
  captain's property list**, so its list is always null. A game without that list for its own captain (the lab
  fixture's 2905CC0C, a captain from "Name Your Captain" of a save without one) is null as well (BUG-0304, also with
  coop unloaded).
* ✔ The locale does not matter: nothing in 0x5BF1E0 / 0x5BF2E0 / 0x5970D0 reads a string; the lookup is by key.
* ? Why the fault is handled on Wine (the game played on, the lab saw one caught fault per opening) and unhandled on
  Windows is not known.
* ✔ Next in the panel (reached once the items fault is gone): 0xFE7140 / 0xFE7250 / 0xFE7330 read
  `cSpeciesManager::GetSpeciesProfile(captain)` without a null check (0xC02A14 via 0xC02A10, +0x644, +0x648): a captain
  this game has no species of (captain 0, BUG-1111) faults there (BUG-1278). The reporter's captain has a profile
  (the host's records are registered on the guest).
* Fix (gamefixes.cpp): `game.captain_items` (BUG-0304) hooks 0x5970D0: a null list returns at once (the method is void;
  an empty list does nothing either), the palette shows no item limits; `game.captain_stats` (BUG-1278) skips a stats
  helper whose captain has no profile. `coop.captain` prints both counts (`items: none N fix=1 stats: skipped N fix=1`).
  Tests: `space_captain` (the Accept route and the badge, no caught fault; `SPORE_FIX_OFF=game.captain_items` fails),
  `space_captain_none` (captain 0; `SPORE_FIX_OFF=game.captain_stats` fails).
  ~ superseded (2026-11-19): captain 0 reaches neither guarded fault in the lab (its item list and species profile are
  found); BUG-1278's twin is `space_captain` (lab FAIL 20261119-112459, PASS 20261119-111406).
* ✔ Runtime (lane 3, 2026-11-19, the `space` fixture's guest, captain 2905CC0C): every opening of the full panel
  (the badge, Accept) reached the guard with a null list (`items: none` +1) and, with `game.captain_items` on, the
  three stats helpers with a null species profile (`stats: skipped` +3): the fixture's captain has no species profile
  in the guest's game either. With `game.captain_stats` off the badge logs the handled fault 0xC02A14 (call list
  00FE718F ... 00F17D45 00FE7973). The probe on `SporeCoop::CaptainItems_Palette` after a click on Accept returns to
  0xFE7973 (CaptainPanel_Show+0x413).
* ✔ The mission screen of `coop.captain open` ("Mission Name", the placeholder description) has Decline 0x075DD100 and
  Accept 0x075DD108 (`coop.ui where`); the captain panel holds hidden copies captioned "Decline" / "Accept", which
  `coop.ui find` returns first (and an always shown "Decline" at the top left, 68 9). Accept opens the full panel
  (Equipment, OK). Decline on this screen of no offer leaves the Space UI hidden behind the drive's message (a caption
  with a check button), and after it neither the badge nor `coop.captain open` shows anything.
* ✔ Handled or not on Wine depends on the route (lane 3, 2026-11-19): the badge click (the window manager's message
  path) survived the 0xC02A14 fault; the next `coop.captain open` (SpaceGameUI_ShowCaptainScreen called from the
  console, outside the message path) faulted at 0xC02A14 again inside CaptainPanel_Show and the guest ended with an
  unhandled exception (crash report written). Inferred: a fault on the route through SpaceGameUI_ShowCaptainScreen
  (one of the reporter's chains) is fatal on Wine as well. Why the first fault is caught on Wine: still not known (?).
* Not done (BUG-1279): sending the host's captain property list with the host's own creation, so the guest's captain
  screen shows the host captain's real item state; it changes the creations bundle and registers a resource under the
  host's key, not a hotfix.


## Colony citizens that run: the snapshot rate (2026-11-21, fix/w62-flake-tcs)
<a id="space-citizen-lead"></a>

BUG-1404. Follows #space-planet-life. GOG 2024, the space fixture's home planet, logs only (no new runtime run).

* ✔ (logs) After BUG-1210 every miss of space_planet_citizens is a bound copy (`kind space_citizen binds=19 own=0
  missing=0`), 2.7-4.3 m from its host citizen (lab 20261121-003202: 4 of 57; 20261117-154911 rel/0.7.15: 6 of 57,
  misses 3.1-4.2 m): runners (~5 m/s), not unbound citizens.
* ~ (inferred) The kind was sent every 0.5 s and the guest put each copy at the last place moved on with the velocity of
  two snapshots 0.5 s apart (at most 1 s ahead): a runner's start, stop or turn reached the copy 0.5-1 s late, up to
  2.5-5 m off. The same as Civ's city citizens before BUG-1227 (docs/tickets/BUG-1227: the glide at 0.5 s snapshots p90
  3.4 m, at 0.25 s 1.4-1.7 m).
* Change: `space.citizen_lead` sends the kind every 0.25 s to guests of 0.7.15 on (the fast tick of BUG-1227; older
  guests every 0.5 s) and the guest takes the velocity from snapshots over 0.15 s apart. No wire change.

## The archetype setter, the archetype mission's end and the ship key setter (2026-11-22, fix/w63-space)
<a id="space-archetype-ship-key"></a>

From the review of PR #217 by IltonBJSilva (out/research/prs-213-220.md), each checked by objdump on GOG 2024 dc04aee5; not
used by our code yet (ideas for the own archetype tools of #207 and the own ship of a partner). Symbols in
data/symbols/overrides_dc04aee5.sym.
* ✔ (objdump) `SpaceGame_SetArchetype` 0x1005C20: thiscall(cSimulatorSpaceGame*, bool from_cards, bool announce) `ret 8`;
  writes the archetype index to cEmpire +0x58 (GetPlayerEmpire, 0x1005DB7) and gives the archetype's tools: twice per
  world duplicates or removes tools.
* ✔ (objdump) `MissionChangeArchetype_Complete` 0xC4DB40: thiscall(mission) no stack args, tail jmp at 0xC4DC20; the
  new archetype id is mission +0x1F4; it calls SetArchetype(cSimulatorSpaceGame::Get(), false, true) at 0xC4DC14.
* ✔ (objdump) `Empire_SetSpacecraftKey` 0xC358A0: thiscall(cEmpire*, const ResourceKey*) `ret 4`; writes +0xB8/+0xBC/+0xC0
  only when the key differs, then refreshes the empire's ships (0xC372E0). Upgraded from the fork's "not checked by us".

## A share of one planet: what the slot's files say about the other planets (2026-11-23, fix/w75-share)
<a id="space-share-one-planet"></a>

BUG-1434 (0.7.17 WP-W1). Static reading of lab slots and of the menu code noted in #space-lineages-menu-card; no game run.
* ✔ (files) A slot `Games\GameN` holds `<planet>.spo` per game started in that galaxy plus the galaxy's own files:
  `stars.db`, `planetRecords.pkp` / `.pkt`, `PlanetScripts.pld`, `GGEUserData.dat`, `lastSave.pld`, `snapshot.spo` (the
  game's temporary file of an unsaved game), the `dbreadinitiated` / `dbreadcompleted` markers. A guest's co-op copy adds
  `sporecoop.txt`.
* ✔ (files) `GGEUserData.dat` is a DBPF (version 3, index at 0x24) with one RefPack record (type = group = instance
  0x01897C18, 690 bytes unpacked in a one-planet lab slot): the planet's name in UTF-16 ("Zorispe"), a star id and per-star
  lists of keys (0x066B980A, 0x07CA2686.., 0x07DB67DB.. tags; 7 entries of 0x408A0000 / 0x4084A100 keys). It names the
  saved games; it is not rewritten by the mod (a format of its own, not needed: see the next point).
* ~ (menu code, #space-lineages-menu-card) The galaxy menu lists the saved games from the galaxy's files, not from the
  `.spo` files present (a `.spo` copied in is not listed); an entry whose save file is missing gets state +0x8C 3, and the
  menu's Play step 0xDEC130 checks `<name>.spo` and shows "Bad or Missing Saved Game" instead of loading. So a copy without
  the host's older planets still lists them, and they cannot be started from it; the played planet loads as before
  (the mod loads with LoadGameByName, not through the Play step). To check in the lab: copy_slot_planets prints the
  guest's menu entries (`coop.menuhover list`: name, has a save, state) of a copy of one planet.
* Since 0.7.17 a share to a guest with world 1.1 sends the played planet's `.spo` and every other file but the other
  planets' `.spo` (share_logic.h); `snapshot.spo` and the galaxy's files go as before.

## The galaxy menu enters Creature without a game: the App state's mode command after a quit (2026-11-23, fix/w75-share)
<a id="space-menu-creature-switch"></a>

BUG-1436: a player's minidump (Steam 3010a413, exe loaded at 0x860000: file VA = runtime - 0x460000), objdump of the GOG
2024 exe (the same code). Crash 0xC0000005 at 0xC7A1ED, read of 0x1188, ebx = 0.
* ✔ (asm) 0xC7A1ED is in **0xC7A140** thiscall(cPlayer*, planet record) ret 4 (a cPlayer list update of a planet: +0x1198
  / +0x1184 vectors, the record's +0x70 id); `this` was null. Its caller **0x10220E0** (cdecl(planet record), the player's
  home planet setup into SpacePlayerData [0x16DDA8C]: +0x0C, +0x18 the empire id, +0x1C) skips that call only in the
  modes 0x1654C00 (Cell) and 0x1654C10 (an adventure); it takes the cPlayer as `[0x167EAE0]+0x74` (getter 0xB3D400,
  then 0xF67D40 `mov eax,[ecx+0x74]`: the same cPlayer as Player_SetProperty's). **0x1022470** cdecl void() runs it once
  (byte 0x16DDA89) when SpacePlayerData has no star (+0x08 0) with the star manager's home planet record (0xBB9AC0).
* ✔ (asm + stack) The chain: 0x1022470 < **0xB32EE0** cdecl(mode) (the simulator's set-up for a game stage started from
  the galaxy menu; tail jump to 0xAF0FA0) < **0xB33A80** cdecl(previous mode, new mode) (the simulator's mode change:
  flags per pair; 0xB32EE0 runs for previous = 0x2CCD1D2 or -1 and a game mode in its table) < **0xB5F180**
  thiscall(sim, previous, new) ret 8 (stores them at the sim mode manager +0x24 / +0x20, clears +0x28 "switch pending")
  < Simulator_HandleMessage 0xB637A4 on **OnModeEnter 0x212D3E7** (data +0x08 / +0x10 the modes; here previous
  0x2CCD1D2 GalaxyGameEntry, new 0x1654C01 Creature: the arguments on the stack, their low bytes reused as flags) < our
  h_SimMsg (a pass-through, nothing of ours on the path) < MessageSend < cGameModeManager::SetActiveModeAt 0x7D8D6A <
  SetActiveModeByName 0x7D8486 < cGameModeManager::HandleMessage 0x7D8276 on **0xE11333** (posted: processed from the
  queue, ProcessQueue2 deeper on the stack; the message object's vtable 0x13EB844).
* ✔ (asm) cGameModeManager::HandleMessage 0x7D8240: 0xD3C602 -> vt 0x40 (set mode by index), 0xE11332 -> vt 0x28,
  0xE11333 -> vt 0x4C SetActiveModeByName (the name at [data+8]+0xC). The only code that makes a 0xE11333 message is
  **0x7E4690**, the ParseLine of the App state script command `mode` (class name "ArgScript/Mode" 0x14134B4; the command
  set made at 0x7E1D80 also has gotoState, message, effect, killEffect, effectFlag, description, cheat: keywords at
  0x153F600..0x153F61C); it queues the message in the state's lists (+0x2C or +0x40).
* ✔ (asm) The simulator's SetMode **0xB1E350** thiscall(sim mode manager [0x167EAEC], mode) ret 4 does not switch by
  itself: it picks the App state named "<New>Game" + "From<Old>Game" (0xB1E000(old, new), e.g. CreatureGameFromCellGame;
  "LoadGame" for 0x1654C08; editors and the level editor have their own names), calls IStateManager (0x67DCE0, [0x15FD8B4])
  vt 0x28 with it and sets +0x28 (switch pending). The state's script then posts `mode <name>`. CellStage_ToCreature
  0xE62440 (and the debug key path through 0xE61140) calls it with 0x1654C01; the quit message's handler (0xB637F9..0xB638F7)
  calls IStateManager vt 0x40 and sets +0x28 / +0x29.
* ~ (inferred, not reproduced) A Creature switch of the guest's own game (its History's check or its Cell end sequence,
  which a guest's hook lets through when the host is no longer in its world: the host had just entered Creature) came while
  the mod's quit was under way; its state's `mode CreatureGame` ran after the quit had taken the game to the menu, 67 ms
  after the menu came up, with no game loaded (cPlayer null). Nothing in the minidump names the state (the state manager
  and the message's name string are heap memory the minidump does not hold). Lab check: cell_quit_switch (the switch right
  after the quit; its twin with world.quit_no_switch off should end in Creature from the menu or crash).
## Guest leaders of a place without the host: what the fleet relay relies on (2026-11-23, fix/w73-fleet)
<a id="space-guest-leaders"></a>

BUG-1288 (WP-S1 of 0.7.17): a guest the host names plays the host's part of squadron.cpp in a star system or planet
the host is not in (squadron_logic.h, MSG_UFO_LEAD, docs/04-netcode.md#netcode-ufo-lead). No game was run for this
(no lab by day); the marks say what the design takes from earlier findings and what is open.
* ✔ (earlier, §1 and BUG-0054) the game frees every NPC UFO, mirrors included, on a context switch (DestroyNPCUFOs):
  a zoom to the galaxy view or a jump leaves a leader with fresh natives and its followers without their mirrors. So
  the followers drop the mirrors (no explosion) as soon as the leader is no longer in their place, as they do for the
  host, and a returning leader's ships come as new mirrors (new ids; the 6 s grace keeps only who leads).
* ? A mirror "promoted" to a ship of the follower's own (the agy branch: kAtDest 0, its political id back) was never seen
  to fly, aim or die normally: a mirror is pinned every frame (modes::space_pin, kAtDest 1, kNextVel 0, kHp forced, the
  controller update skipped while pinned) and what the game's AI does with such a ship after the pin stops is unknown.
  Not used: a follower that becomes the leader drops its mirrors. A runtime look would be the first step to keep a
  place's ships across a handover.
* ~ The leader's ship list holds its escort (type 3, the posse: DestroyNPCUFOs keeps exactly type 3): the followers
  mirror the leader's escort like the host's, and keep their own (BUG-0084). On a handover the leader's escort mirrors go
  with the rest; nothing of an escort is ever made another game's ship.
* ? The key of a guest leader's ships goes through creations::host_design on the followers like the host's (BUG-0724):
  right for the NPC empires (the shared galaxy's keys) and the players' empire (the host's save); a guest leader's own
  escort design, if its game gives it one of its own creations, would show the host's creation of that id or the
  BUG-0323 fallback model. The key frame of the lab test shows it.
* Negative: the 2-player case never reaches this path (a place with one guest has no announced row), Rivals neither.

## The Space audit items of 0.7.17 (2026-11-23, fix/w77-space)
<a id="space-audit-0717"></a>

WP-X1 of docs/plan-0.7.17.md: the REAL Space rows of the external audit of 0.7.15.5 (out/research/ext-audit-verify-civ-spc.md)
not taken by 0.7.16.1. Static reading of rel/0.7.17 (4daf12d1); no new game address. Mod-side mechanics:

* ✔ (code) `coop.store adopt` calls each feature's `adopt(from, to)` after the store's own move; Rivals used to move only
  the budget's key. A present guest's budget is "known" (`g_win.known`), so a plain K_SET is dropped: the adopted budget
  goes as K_SET have 3 (space 1.3) and the host holds it until the guest reports it (BUG-1482).
* ✔ (code) Nothing of the Rivals budget (K_ASK, K_SET, K_MONEY, a pending split or merge) runs on a guest whose
  `own_world::space_other()` is true (BUG-1483). The same gate holds the host's kept colony list in space_map (BUG-1488);
  space_badges, the hold (BUG-0816) and the finale's gift (BUG-1415) had it already.
* ✔ (code) A sale's or an offer's payment follows the same world rule as a refund (the Out's world tag, BUG-0225): paid now
  only in Space in that world, else owed to the owed-sales path of BUG-0832 (BUG-1485).
* ✔ (docs 5.2, applied) "A colony of the host" for an armada target is a planet record with tech +0x194 == 5 **and** a
  cCivData (+0x15C, pol +0x14) of the host's political id (cEmpire +0x84), not a partner's own-star mirror colony
  (which carries the host's pol, BUG-0543). Tech 5 alone is every empire's colony (BUG-1486).
* ✔ (code) spacecoop's "raids on my own colonies" filter (star owner == my pol) passes an own-star mirror colony; such
  raids are now left to their owner (BUG-1487). The helper's win still completes the owner's raid by K_DEFENDED.
* ✔ (code) Both ways out of the near-stars list problem of BUG-1144 now rebuild the list: unapply() (the whole mirror)
  and apply() when it gives one star back (a lost colony, BUG-1484).
* ✔ (code) K_TERRA deltas: an honest game's tool adds a small part of the record's 0..1 range per message; a non-finite
  value is refused and a finite one clamped to +-1 (BUG-1489).
* ✔ (code) Every jump of the mod goes through travel_to; the disabled check sits in its callers: jump(), travel(),
  teleport_in_galaxy(), and now travel_to_star and `jumpto` (without `force`) too (BUG-1490).
* ✔ (code) A Rivals offer is always answered: a receiver declines an offer it can not hold and a Withdraw of one it does
  not hold; the seller takes back an offer with no answer after the offer life plus 30 s (a 0.7.16.1 receiver, BUG-1491).
* Negative: SPC-14 parts a and b (a waiting tick's failed list, the 10 s resend) are harmless and unchanged; SPC-3's
  rel_keys part is never read (a self pair).

## The Space difficulty keys (2026-11-23, feat/w72-difficulty)
<a id="space-difficulty-keys"></a>

BUG-1473 (WP-D1, docs/re/creature.md#creature-difficulty-tunings). DifficultyTuning_GetFloat 0xC75DD0 reads one float of
a 3-float array of the list 0x02CA2581 (group 0x02AE0C7E) at the player's level (cPlayer +0x1248: 0 easy, 1 normal,
2 hard). The 11 keys of the list (PatchData values, Spore_Game where it differs) and their readers (Ghidra, static):

| Key | Easy / normal / hard | Read in | Role |
|---|---|---|---|
| 0xC045ED0D | 1.5 / 1.0 / 0.3 | 0xFFD780 (SpaceUFO_PlayerMaxHealth, from cGameDataUFO::Initialize) | ✔ the player's ship's max health factor (1000 x hull tools x it) |
| 0xC42EDF05 | 20 / 6 / 2 (Spore_Game 4 / 1.5 / 0.75) | 0x100DE50, 0x100E2D0, 0x100F080, 0x100F280, 0x100F4A0, 0x100F7D0, 0x100FA60 | ~ a time scale of the colony events (0x100E2D0: 1 - 2^(-t / (prop 0x319266B x key)) x the share of colonies) |
| 0x1C2E590D | 1.666 / 1.333 / 1.333 | 0x103CE9B (FillNPCStore), 0x103D9C0 (GenerateNPCStore) | ✔ the NPC stores' spice prices (space_trade.cpp kTuneSpicePrice) |
| 0x24446C70 | 0.7 / 1.0 / 1.5 | 0x1013910 | ~ a per-star value's step (clamped between two star fields): a relation or alert rate ? |
| 0x17E57DEC, 0xBD68B7C6 | 1.5 / 1 / 0.5, 1 / 1 / 1 | 0x102A640 (from 0xC31A80, 0xC3DD00, 0xC5C2A0, 0xC5CA10) | ? a factor of a value from a 13-row array table (prop 0x33B0A8D ...) by kind |
| 0x77174715 | 2.0 / 1.0 / 0.75 | 0xC45B70 | ~ an object's +0x80 = prop 0xD71A8119 x 1000 x key (a planet / city defence value; an NPC empire's weaponry level beside it) |
| 0x95250982 | 1 / 1 / 1 | 0xC45510 | ? (no effect at any level) |
| 0x35EDC257, 0xA5345685 | 1 / 1 / 1 | 0x103DEF0 (GenerateNPCStore) | ? store values (no effect) |
| 0xCDE375C9 | 1 / 1 / 0.8 | 0xC7215C (cPlanetRecord::CalculateDeltaSpiceProduction) | ✔ the colonies' spice production factor (hard: 80 %) |

Negative: no key scales the NPC ships' health or damage; the party difficulty scales the UFO hits instead (squadron.cpp).
## A guest's own captain in Space (2026-11-23, feat/w74-captain)
<a id="space-own-captain"></a>

BUG-1475 (#217 a, the idea of PR #217 by IltonBJSilva). GOG 2024, Ghidra (static), no game run for this branch.
* ✔ (Ghidra) cEmpire's serializer table 0x1572B60 (static init 0x1336DF0) has `mCaptainKey` at entry 0x1572D04: id
  0x07F55DBF, offset 0xC4, write 0xAE33D0 -> Stream_WriteResourceKey 0xAE2DC0 (a key attribute, so the savestrip key
  filters see it too); cPlayer's mInitCaptainKey (+0x1290) is in table 0x1350CA0.
* ✔ (Ghidra) 0xC75B40 fastcall(cPlayer*) (its cPlayer comes from 0xF67D40, named Canvas::GetWindow by the March2017 base
  but the cPlayer getter here) runs `SporeCoop::Captain_TagTraits` 0x555F70(&empire captain, card) for each nonzero card
  +0x10FC..+0x110C: it rewrites the captain creation's Pollinator metadata {inst, 0x030BDEE3, group} (the card's
  category replaced) and writes it back into the creation's own database. cEmpire_SetCaptainKey 0xC31100,
  cEmpire_UpdateCaptainKey 0xC32AE0 (one caller, the Space mode's enter 0x1007612, only with GA installed) and
  cPlayer_SetConsequenceTrait in Space call it. So setting a player's own creature as captain with the game's setter
  would retag that creature in its My Creations for good: own_captain.cpp writes +0xC4 as the setter does, without it.
  (history.cpp's own cards in Space still run it on whatever the captain is then: ~ a guest's own captain gets its own
  cards in its metadata when a card changes later; not seen at runtime.)
* ✔ (Ghidra) Readers of +0xC4 in Space (GetCaptainKey 0xC310F0 callers): the comm screen 0xAEC221 (and 0xAE9510 in GA),
  0xC6E690, 0xFDA740, 0xFDB990 (the captain's model bake into the model world), 0xFDBF80 (the captain's items to the
  achievements and inventory: skipped without a list), 0xFDF5E0 (the adventure request), 0xFE0F30 ("Name Your
  Captain"), the captain panel 0xFE7140 / 0xFE7250 / 0xFE7330 / 0xFE7560 / 0xFE7CF0, the outfitter 0xFE7A10 (? its
  result on a creation that never was a captain is not known), 0x1015F10 (the beam-down creature in GA), the captain
  screen 0x1072810. No crew reader found.
* The rule (captain::own_step, own_captain.cpp, `space.own_captain`): a guest of creature.mode own that plays an own
  creation (not one under a key of the host's world, BUG-0278) gets it as its captain 5 s after the Space world came,
  when the key is known here and has a species profile (BUG-1111 / BUG-1278 read both); a world without a captain is
  left to "Name Your Captain"; a captain the game sets later (named, outfitted) is the player's own, kept and noted per
  world (worlds.ini [captain]). Saves: savestrip's save hooks write the world's captain into +0xC4 for the save and ours
  after it; the session's end puts the world's back. `coop.owncaptain [save]`.

## Colonize tutorial mission (`cMissionColonize`) blocked by a partner's colony (2026-11-24, rel/0.7.17.1)
<a id="space-colonize-tutorial"></a>

BUG-1539. GOG 2024, objdump of `cMissionColonize` (vtable `0x0146DF58`, Cast `0x02BA2A01`).

* ✔ (objdump) `cMissionColonize::Update` (`0x00C4EAD0`, `vt+0x7C`): when `cMission::Update` returns `3` (active), switches on `mColonizeMissionState` (`+0x1F0`):
  * State `0` (place colony): for the initial tutorial mission `0x398ACA5E` (`+0x78`), calls `cEmpire::GetColonyPlanets` (`0x00C34650`) on `GetPlayerEmpire()` (`0x010211B0`) and checks `count > 1`; for all other colonize missions, calls `cPlanet::IsColonizedBy(targetPlanet, playerEmpire, 0)` (`0x00C70CC0` -> `0x00C702F0`). When true, sets state `1` (`0x00C4E190`) if `mNeedOneFullRow` (`+0x1F5`) is set, else calls `cMissionColonize_FinishObjective` (`0x00C55650`).
  * State `1` (buildings): calls `cPlanet::IsColonizedBy(targetPlanet, playerEmpire, 1)` (checks `cCityData` buildings `size - popcount(turrets) > 1` via `0x00FF0720`), then calls `0x00C55650`.
* ✔ (objdump) `cMissionColonize_FinishObjective` (`0x00C55650`, identical to `vt+0x15C` `0x00C4E360`): idempotent when `+0x1F0 == 2`; calls `vt+0x6C`, sets `+0x1F0 = 2`, refreshes mission UI (`0x00C47EE0`), updates beacon (`0x00C47440`), and calls `0x00C47320` (triggers turn-in comm or immediate completion).
* ✔ (code) When Player A colonizes the tutorial target planet `P`, `space_allies.cpp` mirrors `P` into Player B's galaxy under `<Partner>'s empire` (`m.pol != my_pol()`), preventing Player B from placing a Colony Incredi-Pak on `P` while `cMissionColonize::Update` checks only `playerEmpire`.
* Fix `space.colonize_mission` (`spacecoop.cpp`, `space_allies.cpp`, `space_logic.h`): hooks `cMissionColonize::Update`; when an allied partner (non-Rivals, non-War) has colonized the mission's target planet `P` (or completed `0x398ACA5E` in this galaxy epoch, sent via optional trailing `mission_id` on `K_MISSION`), calls `cMissionColonize_FinishObjective` (`0x00C55650`). `coop.space colonize_mission [create [planet_hex]]` inspects or spawns `0x398ACA5E` for lab tests.

## Null empire in `cEmpire::IsContactedByPlayer` (2026-11-24, rel/0.7.99.1)
<a id="space-null-empire-contact"></a>

BUG-1544 (GitHub #222). GOG 2024 / Steam (`3010a413`, rebased to `0x400000`).

* ✔ (objdump) `SporeCoop::cEmpire_IsContactedByPlayer` (`0x00C30A70`, `__thiscall bool(cEmpire*)`, `ret 0`): reads `uint32_t pol = *(uint32_t*)(this + 0x84)`, then calls `cGameNounManager::Get()` (`0x00B3D400`) -> `GetPlayer()` (`0x00F67D40`) -> `cPlayer::PlayerContactedEmpire(pol)` (`0x00C7A8B0`). Clean 6-byte prologue (`8b 89 84 00 00 00`).
* ✔ (objdump) `Simulator::GetMainSpeciesImageKey` (`0x01065F10`, `__cdecl ResourceKey*(ResourceKey* out, cPlanetRecord* planet)`, `ret 0`): for `planet->GetTechLevel() == 5` (Space), resolves `star = planet->GetStarRecord()` (`0x00B8DF80`), `eid = star->GetEmpireID()` (`0x00B1FD00`, `[star+0x54]`), `emp = StarManager::GetEmpire(eid)` (`0x00BA94C0`), and immediately calls `cEmpire::IsContactedByPlayer(emp)` (`0x00C30A70`) with **no null check on `emp`**. If `emp == nullptr` (a planet record with `mTechLevel == 5` whose star has `mEmpireID == 0xFFFFFFFF` or a removed empire ID), it faults at `0x00C30A70` reading `0x00000084` (`ecx = 0`).
* ✔ (objdump) Eight instructions later in the caller `UI::SpaceGameUI::Load` -> `0x0106CCA0` (at `0x0106D157..0x0106D185`), the game itself checks BOTH `eid != 0xFFFFFFFF` and `GetEmpire(eid) != nullptr` for `techLevel == 5` planets. A second caller of `0x00C30A70` at `0x00AE98E1` also omits the null check on `GetEmpire(...)`, while the other three callers (`0x00FE326C`, `0x0100215A`, `0x0106A8A6`) guard it.
* ✔ (objdump) When `cEmpire::IsContactedByPlayer(nullptr)` returns `false`, `GetMainSpeciesImageKey` checks `emp == GetPlayerEmpire()` (false) and returns the game's standard unknown-species key (`ds:0x015B9420..0x015B9428`), and `0x00AE98E1` selects the uncontacted localized string ID without dereferencing `emp`.
* ✔ (objdump + runtime) Entering the star system hits a second null-empire dereference every frame in `SporeCoop::SpaceGameUI_Update` (`0x010743D0`, nearest March2017 label `UI::SpaceGameUI::Load+0xE0A`): at `0x01074518..0x0107453A`, when `activePlanetRec->GetTechLevel() == 5` and `!activePlanet->IsPlayerOwned()` (`cPlanet` vtable `0x01472558` slot `+0x58` = `0x00C72510`), it calls `cPlanet::GetEmpire()` (`0x00C71FD0`) and reads `[eax+0x84]` at `0x0107453A` with no null check, causing a 40+ fault/s storm when `GetEmpire()` returns `nullptr`.
* Fix `space.null_empire_contact` (`mods/coop/gamefixes.cpp`): hooks `SporeCoop::cEmpire_IsContactedByPlayer` (`0x00C30A70`) to return `false` when `this == nullptr`, and hooks `SporeCoop::cPlanet_IsPlayerOwned` (`0x00C72510`) so when called from `SporeCoop::SpaceGameUI_Update` (`+0x15F`) on a planet whose `cPlanet::GetEmpire()` is `nullptr`, it returns `true` so `SpaceGameUI_Update` jumps to `0x0107454E` and hides the NPC empire HUD badge (`0x3FEA475`) instead of dereferencing `nullptr+0x84`. `coop.empirecontact [orphan <planet_hex> | probe <planet_hex>]` sets up or exercises the condition for lab tests.

## Space Rivals: R5 Emigration and R7 Homeworld Inviolability (2026-11-25, w08/rivals-space)
<a id="space-rivals-r5-r7"></a>

BUG-1550 (WP-R6, `docs/11-rivals.md` 11.3.5, 11.4, 11.7, 11.9). GOG 2024 (`dc04aee5`), verified by objdump of `SporeApp.exe` and two-game lab runs.

### R5: Guest homeworld emigration
* ✔ (objdump) `SporeCoop::cEmpire_SetHomePlanet` (`0x00C31820`, `__thiscall void(cEmpire*, cPlanetRecord*)`, `ret 4` at `0xC3188C`): reads `PlanetID` via `0xCE6AD0(rec)` (or `-1` if null), writes `emp + 0xB4`, resolves `cStarRecord*` via `0xB8DF80(rec)`, writes `emp + 0xB0 = star->mKey (+0x70)`, calls `cStarManager::SetHomeStar` (`0xBAF7C0`), and posts message `0x043F2586`.
* ✔ (objdump) `cPlanetRecord` similarity fields verified from `cStarManager::CalculatePlanetScores` (`0x00BA65F0`), `cPlanetRecord` ctor (`0x00B8E2D0`, size `0x1B0`), and `cPlanetRecord` getters (`0x00B8DB80..0x00B8DC20`):
  * `+0x28` (`int32_t`): planet type (`0` = AsteroidBelt, `1` = GasGiant, `2` = T0, `3` = T1, `4` = T2, `5` = T3, `6` = unassigned T3). `CalculatePlanetScores` zeroes `+0xB0/+0xB4/+0xB8` for types `0..1` and computes `tscore + 2` via `SporeCoop::Space_CalculateTerrascore` (`0x00FC2040`, thresholds `0.1 / 0.2 / 0.3` from `(0.5, 0.5)` at `0x15B1668/4/0`).
  * `+0x2C` (`uint32_t`): flags (bit 2 `0x04` = `IsMoon`, read by `0xB8DC10`; bit 6 `0x40` = colonized).
  * `+0xB0 / +0xB4 / +0xB8` (`float`): atmosphere / temperature / water scores (`0..1`, default `-1.0f`).
  * `+0x194` (`int32_t`): tech level (`0..3` non-empire, `4` civ, `5` space empire).
* ✔ (design + runtime) Host keeps the original home planet (`H_star` / `H_planet`) and selects a nearby unowned terrestrial planet (`star_type 2..6`, `planet_type >= 2`, `tech < 4`, unowned star) matching size class (`is_moon`), T-score, climate, and `rivals::base_distance()` for each guest, persisting assignments in `store.cpp` (`space.rivals.emig`) and syncing via `MSG_RIVALS_FACTION` (`Stage::Space`, `SK_EMIGRATE`). Guest colonizes the assigned planet at tech 5 with `target_cities` `cCityData` entries (reusing `GameAlloc`/`cCityData_ctor`/`cCivData_AddCityData`), calls `cEmpire_SetHomePlanet(emp, new_rec)`, relinquishes the host's original home star so `space_allies.cpp` mirrors it as `<Host>'s empire` with its existing cities intact, and displays `"Your people left <old planet> for <new planet>"`.

### R7: Homeworld inviolability
* ✔ (objdump + package props) Superweapon tool instance IDs in `Spore_Game.package` (`group 0x30608F0B`, `.prop`):
  * Planet Buster: `0x05475298` (text `0x0BA5C1BF!0xDCF0CDB9`, static key global `0x016E1440` and `0x016DB5C4`).
  * Fanatical Frenzy: `0x1CC65FA3` (text `0x0BA5C1BF!0x06089937`, static key global `0x016E1FD0`; transfers star via `TransferStarOwnership` at `0x1059D2D`).
  * Gravitation Wave: `0xA43B6F38` (text `0x0BA5C1BF!0x06036020`).
* ✔ (objdump) Tool activation gate: `SporeCoop::cToolManager_OnUseTool` (`0x01050BC0`, `__thiscall bool(cToolManager*, cSpaceToolData*, const float* aimPos, int flags)`, `ret 0xC` at `0x1051043`). Blocking Planet Buster / Fanatical Frenzy / Gravitation Wave here when `GetActivePlanetRecord()` is a protected player homeworld returns `false` without firing or consuming ammo.
* ✔ (objdump) Planet Buster detonation: `SporeCoop::cSimPlanetHighLOD_DestroyPlanet` (`0x00FFAEE0`, `__thiscall void(cSimPlanetHighLOD*)`, plain `ret` at `0xFFB020`). Sole caller `SpaceToolListener_HandleMessage` (`0x1052798`, msg `0x0668AF00`; finish `0xFFB030` at `0x10527BE`, msg `0x066605A6`). Sets `[+0x1E0] = 1`, destroys all cities via `0xFFA940` -> `Simulator::cSimPlanetHighLOD::DestroyCity` (`0x00FFA7B0`, `__thiscall void(cSimPlanetHighLOD*, cCity*, uint32_t attackerPol)`, `ret 8`), marks Planet Buster projectiles `[+0x10] = 1`, clears fauna/terrain, and triggers explosion effect `0x556ED9BC`.
* ✔ (objdump) System & city capture paths:
  * `Simulator::cEmpire::CaptureSystem` (`0x00C8D190`, `__cdecl void(cStarRecord*, uint32_t newPol)`, plain `ret`): calls `0xC8CB60`, awards player conquest progress (`0xC8CFD0`), then calls `SporeCoop::TransferStarOwnership` (`0x00C353A0`).
  * `SporeCoop::TransferStarOwnership` (`0x00C353A0`, `__cdecl void(cStarRecord*, uint32_t newPol)`, plain `ret`): sole 3 callers in the binary cover every star capture path (`0xAEA092` system buyout, `0xC8D1E3` military surrender `CaptureSystem`, `0x1059D2D` Fanatical Frenzy).
  * `Simulator::cCity::SetCaptureProgress` (`0x00BD7E60`, `__thiscall void(cCity*, uint32_t pol, float pct)`, `ret 8`): writes city surrender meter (`+0x748` / `+0x74C`), clamped to 0 on protected homeworlds.
* Fix `rivals.space` (`mods/coop/space_rivals.{h,cpp}`, `mods/coop/space_rivals_logic.h`): hooks all six R7 entry points (`cToolManager_OnUseTool`, `cSimPlanetHighLOD_DestroyPlanet`, `cEmpire::CaptureSystem`, `TransferStarOwnership`, `cCity::SetCaptureProgress`, `cSimPlanetHighLOD::DestroyCity`) while leaving ship-vs-ship PvP (`cGameDataUFO::TakeDamage`) and ordinary colony capture/destruction unrestricted.

## Space Rivals: Orphaned Tech-5 Relinquish Fault Storm (`0x0106CA9F`/`0x00FDC5FD`) and `UpdateAndGetColor` Jump Crash (`0x00BB0F22`) (2026-11-26, w081/fix-space-rivals-crashes)
<a id="space-rivals-relinquish-homestar"></a>

BUG-1567. GOG 2024 (`dc04aee5`, rebased to `0x400000`), verified by objdump of `SporeApp.exe` and two-game Wine lab runs.

* ✔ (objdump) `SporeCoop::SpaceGameUI_Update` (`0x010743D0`) calls cursor updater `0x0106C960` at `+0xA9` (`0x01074479`). When `GetCurrentContext() == 2` (Galaxy view), `0x0106CA71` calls `0x00FFF780(cSimulatorSpaceGame::Get())` (hovered star under mouse cursor). If `star->GetTechLevel() == 5` (`[star+0x4C] == 5`), `0x0106CA97` calls `cStarManager::GetEmpire(star->GetEmpireID())` (`0x00BA94C0`) and at **`0x0106CA9F`** immediately reads `mov eax, [eax+0x84]` with **no null check** before calling `MissionManager::HasMissionFor` (`0x00AE9B90`). On an unowned tech-5 star (`mEmpireID == 0xFFFFFFFF`), `GetEmpire` returns `nullptr`, triggering a 65 Hz SEH-caught fault storm (`0xC0000005`, data `0x84`).
* ✔ (objdump) `SporeCoop::cAppModeSpace_OnGalaxyEntered+0x1A13` (`0x00FDC5F3`, Galaxy mouse click handler) has the exact same unguarded sequence: `0x00FFF780` -> `GetTechLevel() == 5` -> `GetEmpire` (`0x00BA94C0`) -> **`0x00FDC5FD`** `mov ecx, [edi+0x84]` (data `0x84`) -> `0x00AE9B90`. Inside `0x00AE9480` (called by `0x00AE9B90`), `pol == 0xFFFFFFFF` is treated as a wildcard (`cmp ecx, -1; je match`), whereas `0xFFFFFFFE` matches no empire and makes `0x00AE9B90` return `false`.
* ✔ (objdump) `cAppModeSpace::EnterSolarSystem` (`0x00FDD590`): at `0x00FDD61D` checks `activeStar->GetTechLevel() == 5` and calls `cStarManager::GetEmpireForStar(star)` (`0x00BB14D0`). When `star->mEmpireID == 0xFFFFFFFF`, `GetEmpireForStar` allocates a new political ID, creates and initializes a new `cEmpire` (`0x00C35B00`, leaving `mColorID (+0x10) = 0` and `mHomeStarID (+0xB0) = 0xFFFFFFFF`), and calls `cEmpire::AddStarOwnership(emp, star)` (`0x00C34300` at `0x00BB15B2`) **before** `cEmpire::SetHomeStar(emp, star)` (`0x00C30D70` at `0x00BB15BA`). If the star already contains a tech-5 planet with `cCivData`, `AddStarOwnership` (`0x00C3441F`) calls `0x00C73940(planet, newPol)` -> `cEmpire::UpdateAndGetColor` (`0x00C32E30` at `0x00C739DE`). Because `mColorID` is unset and `mHomeStarID == 0xFFFFFFFF`, `UpdateAndGetColor` (`0x00C33202..0x00C33231`) skips `GetStarRecord`, passes `nullptr` to `cStarRecord::GetPosition()` (`0x005C66D0`, `lea eax, [ecx+0x3C]`) -> `0x0000003C`, and calls `cStarManager::FindStars` (`0x00BB1210`) -> `0x00BB0F10` -> **`0x00BB0F22`** (`movss xmm0, [esi]`, unhandled crash reading `0x0000003C`).
* ✔ (code) Root cause in Space Rivals (`mods/coop/space_rivals.cpp` `relinquish_host_home_now()`): previously only cleared `orig_star + 0x54 = 0xFFFFFFFF` and `orig_star + 0x5C &= ~7`, leaving `orig_star + 0x4C == 5` and `orig_rec + 0x194 == 5` while `All rivals` preset disables `space.allies = 0` (so no mirror empire ever re-owns `orig_star`, and even with `space.allies = 1` there is a gap before apply and during save holds).
* Fixes (BUG-1567):
  * `rivals.space_relinquish_clean` (`mods/coop/space_rivals.cpp`): `relinquish_host_home_now()` lowers `orig_star + 0x4C` and tech-5 planets' `+0x194` from `5` to `1` (`TechLevel::Creature`, preserving `cCivData` at `+0x15C` for `space_allies::add_planet(keep_host_home)` when `space.allies = 1`), clears loaded `cPlanet` political IDs, and rebuilds `SpaceNearStars` (`0x00FE6A50`).
  * `space.null_empire_galaxy` (`mods/coop/gamefixes.cpp`): hooks `cStarManager::GetEmpire` (`0x00BA94C0`); when it returns `nullptr` to verified return addresses `0x0106CA9C` or `0x00FDC5F8`, returns a static sentinel with `+0x84 = 0xFFFFFFFE`.
  * `space.empire_color_homestar` (`mods/coop/gamefixes.cpp`): hooks `cEmpire::UpdateAndGetColor` (`0x00C32E30`); on the slow color-picking path when `mHomeStarID` is unset or dangling, temporarily supplies a valid owned star from `emp->mStars (+0x88)` (restoring `mHomeStarID` after return so `SetHomeStar` runs unchanged) or assigns a valid palette ID (`0x53DBCF3 + pol % 12`) if `mStars` is empty.

## IsDestroyed getter (2026-12-28, astra/r2-early-tc)
<a id="space-isdestroyed-getter"></a>

CORRECTION (2026-12-28, astra/r2-early-tc): In retail EP1 `dc04aee5`, `0xB182E0` falls inside
the five-byte call at `0xB182DE`. The `cGameData::IsDestroyed` getter starts at `0xB18310`
(`8A 41 21 C3`, `mov al, byte ptr [ecx+0x21]` followed by `ret`). This verifies the flag at `+0x21`.
