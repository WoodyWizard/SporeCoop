# Player creations: storage, runtime loading, avatar swap (GOG 2016 build, sha256 922af7c7…)

Goal: every player keeps their own cell / creature / spaceship, everybody sees it, and it plays
with its own parts. Today puppets are built from the *local* player's model (modes.cpp:
`creature_spawn` uses the local avatar species, `cell_spawn` the local `+0xFC` key, `space_spawn`
the local `cEmpire::mUFOKey`), and the guest's own avatar is whatever the host's save contains.

Static analysis only (llvm-objdump of `SporebinEP1/SporeApp.exe`, Ghidra via REA for a few
functions, a DBPF reader over the test profiles and the game packages). MSVC x86 conventions:
`thiscall` = `this` in ECX, callee pops `ret N`. Legend: **✔** verified in this build's
disassembly (prologue/`ret N`/call sites), **~** likely (behaviour inferred from code, not traced
end to end or not run), **?** unknown / hypothesis, **[ModAPI]** = from memory of Spore-ModAPI,
addresses differ.

ResourceKey in memory = `{u32 instance, u32 type, u32 group}` (✔, as in cell.md / FindRecord
0x8DFC70 reads `key+4` as the type). In save files (serialized nouns) a key is written
**big-endian as group, type, instance** (✔, seen in every .spo / stars.db record).

Scratch tools used (not part of the repo): `$CLAUDE_JOB_DIR/tmp/creations/dbpf.py` (DBPF 3.0 +
DBBF reader with RefPack), `keys.py` (finds serialized creation keys), `meta.py` (pollen metadata).

## 1. How creations are stored

### 1.1 Types and groups (✔ from the game packages; type ids are FNV-1 hashes of the extension)

| creation | resource type | group | example (Spore_Game / Spore_Content) |
|---|---|---|---|
| creature | `crt` 0x2B978C46 | 0x40626200 | 47 XML `.crt` in Spore_Game, ~760 `bem` in Spore_Content |
| cell | `cll` 0x3D97A8E4 | 0x40616200 (`*(u32*)0x15A8D0C`, used by GetModelKeyForCellResource) | premade player cell 0xE219E5D3 |
| building | `bld` 0x2399BE55 | 0x40636200 | |
| vehicle | `vcl` 0x24682294 | 0x40646200 | |
| UFO | `ufo` 0x476A98C7 | 0x40656200 | premade 0x3A948398, 0x0665F6CE |
| flora | `flr` 0x438F6347 | 0x40666200 | |
| (adventure assets?) | - | 0x406B6200 | bem only, not researched |

Record types that hold a creation:
- `bem` 0x1A99B06B - binary editor model (magic `D3 7E 65 48`), the normal storage form. 2.6–10 KB
  for the test creatures. **No self-reference to its own key inside** (✔ searched LE/BE) ⇒ a
  receiver may store it under a different instance id.
- `crt`/`cll`/`ufo`… as XML `<sporemodel>` (formatversion 18) - Maxis data in Spore_Game and
  creations *imported from PNG* (Pollination, tagged `tag:spore.com,2006:ImportedContent`).
- `creaturedata` 0x0F43029A - derived species data (abilities/stats cache). Read/written by
  `cCreatureDataResource` (Read 0x4BF920, Write 0x4BFC60, ported). `cEditor::LoadCreatureData`
  0x4BB4B0 (~) looks it up by `{instance, 0x0F43029A, group}` and **computes a new one when it is
  missing** (alloc 0x128 + 0x46AB00) ⇒ optional for a transfer.
- `png` 0x2F7D0004 in the model group (Sporepedia card 128×128, model data steganographic in the
  pixels, no extra chunks) and in group+1 (0x40626201, plain thumbnail ~). Not needed to play.
- `pollen_metadata` 0x030BDEE3 (big-endian: version 13, own key {type, group, instance} at +0x0C,
  parent key, timestamps, UTF-16BE author (the profile user name) and creation name). Useful for the UI.
- prop 0x00B1B104 in group 0x4062E500 (per-creation prop, not decoded).
- Baked meshes/textures of Maxis creations: 0x00E6BCE5 in groups +2/+3, 0x41626202/03,
  0x40627100/01 and 0x2F4E681C in 0x40622900/01. Baked data of player creations lives in
  `GraphicsCache.package` (607 MB in the test profile) ⇒ the game bakes on demand (~).

The resource factory for creations (✔ 0x4BC700 = GetSupportedTypes, 0x4BC780 = IsValid,
factory id 0x4FFF05D3 at 0x4BC6F0): supports crt, bld, vcl, ufo, flr, cll, creaturedata, bem, and
**a `bem` record may produce a crt/bld/vcl/ufo/flr/cll resource**. The resource manager maps a
requested type to record types through its type map (`cResourceManager+0x54`, used by FindRecord
0x8DFC70; SetTypeMapping 0x8E1BF0, GetTypeMapping 0x8DFC30, ported) ⇒ a key `{crt, 0x40626200, X}`
resolves to a `{bem, 0x40626200, X}` record in any registered database (~ - this is exactly how
EditorSaves.package, which contains only bem, serves crt keys).

### 1.2 Profile files (test profile `SporeKit-test/Spore`, ✔ listed with the reader)

| file | format | content |
|---|---|---|
| `EditorSaves.package` | DBPF 3.0 | **My Creations**: per creation `bem` + `png` (0x40626200 and 0x40626201) + `pollen_metadata` + prop (0x4062E500). Test profile: 7 creatures 0x29020CC4…0x290229B9 (Chitis, Ms Spoffit, Ciminerdo, Kirgle, Gorkbuddy, Judge, Tiger Horse); no cells/UFOs saved. |
| `Pollination.package` | **DBBF** (64-bit DBPF, index offset u64 @0x38, 32-byte entries with u64 offset) | Sporepedia cache: 2600 summaries `0x02D5C9AF` (groups 0x4061…0x4066 6200, 0x408A0000), `creaturedata` for the player's creatures, imported PNG creations as XML crt (+png, metadata). |
| `GraphicsCache.package` | DBBF | baked meshes/textures of creations |
| `Planets.package`, `RigblockInfo.package` | DBPF | planets / rigblock cache (not researched) |
| `Games/GameN/*.spo` | DBPF | one per planet; records keyed by **noun id** (type), group 0, instance 0x0179D304 (+ 0x01897C18 self-keyed record). Contains only *keys* of creations, never their bodies. |
| `Games/GameN/stars.db`, `planetRecords.pkp/.pkt`, `PlanetScripts.pld`, `GGEUserData.dat` | DBPF | galaxy (star records 0x03E4353C carry empire species keys; empire records 0x018EB9D2 carry bld/vcl designs), planet records, scripts, galaxy-game-entry user data (planet name) |

Records inside a .spo that reference the player's creations (✔ by scanning, names ~):
- **`cPlayer`** noun **0x02C21781** (GetNounID 0xC755D0 returns it ✔; instance kept at
  `cGameNounManager+0x74`, created lazily by 0xB20ED0 ✔). Holds the player's current designs:
  creature fixture → `crt 065CBE70` (the avatar species); space fixture → `bld 067C701A…`,
  `vcl 110771ED/A7278589/B40E95C5`, `ufo BDFB7DC5` + lists of encountered creations. Field
  offsets not decoded (?).
- `cCreatureAnimal` 0x018EB45E (species key per creature, mSpeciesKey +0xB28 in memory),
  herds 0x01BE418E (species per herd), citizens 0x018EB4B7, UFO 0x018EBADC (`mDesiredModelKey`
  +0x780 → `ufo BDFB7DC5` = the player ship).
- Cell stage record **0xABCDEF00** (+ 0x01897C18): `cll 40616200 E219E5D3` = the player cell
  (= cCellSerializableData+0x10, §2.2).

The fixtures were started from Maxis premades (0x065CBE70 creature, 0xE219E5D3 cell,
0x3A948398 UFO, all in Spore_Content) - those keys resolve on every machine. A real player's own
creations are 0x29xxxxxx keys from **their** EditorSaves.package and are unknown elsewhere.

**Instance collisions:** creation instance ids are allocated per profile and sequentially
(both test profiles contain the same 0x2902xxxx set with *different* history possible). Two
players can own different creations with the same key ⇒ a receiver must remap the instance
(e.g. `0x7C000000 | hash(peer, instance) & 0x00FFFFFF`; bem has no self reference ✔).
The same holds for the host's creations that populate its planet: the guest's game, its
`creaturedata` in Pollination.package and its baked models answer for the key with the guest's own
creation, also when the host's records are registered above My Creations (docs/re/creature.md 15).

### 1.3 Where the game opens My Creations (✔ 0x6B3930…0x6B39DE)

`0x6B33C0(dirId 0xA02151, L"EditorSaves", Database** out, saveArea 0x11AC199, bool)` → builds
`<AppData>/EditorSaves.package` and calls the package opener **0x6B2FE0** (§3), registered with
**priority 1000**; then `RegisterSaveArea` 0x6B36F0 maps save-area ids 0x11AC199, 0x11AC19A,
0x11AC19B, 0x90368EA3, 0x90368EA2, 0x90368EA0, 0x86CA01C9 to that database. If global
`0x16056E0 == 0` a directory database "EditorSaves" (folder) is used instead (~).
⇒ `Resource::GetDatabaseByID(0x11AC199)` (0x6B1F20, cdecl, already in overrides) should return the
EditorSaves database (~). `Database::GetKeyList` (vt+0x30, DBPF 0x8D8A20, `ret 8`:
`(vector<ResourceKey>& dst, IResourceFilter* filter)` ✔ ret) lists its keys.
The editor saves a creation with `cResourceManager::WriteResource` (vt+0x20, 0x8DED90) for the
`bem` key, then the `creaturedata` key, each followed by vt+0x6C (CacheResource) (✔ 0x577722…
0x5777E9 inside Editor_Save 0x577650).

## 2. Runtime: key → species profile / cell model

### 2.1 Species profile (creature, tribe, civ citizens)

| addr | what | conv |
|---|---|---|
| 0x401090 | `cSpeciesManager::Get()` | ✔ cdecl, returns `*(void**)0x15D1C24` |
| **0x4DF580** | `cSpeciesProfile* GetSpeciesProfile(const ResourceKey*)` | ✔ thiscall(mgr) `ret 4` |
| 0x4DF700 | map lookup (mgr+4 = key→profile map) | ✔ thiscall |
| 0x4DA3D0 | `bool KeyExists(const ResourceKey*)` = `RM->GetResource(key,0,0,0,0,0)` (vt+0xC) | ✔ cdecl |
| 0x4D3E00 | `cSpeciesProfile::ctor(this, const ResourceKey*, 0)` (object 0xA18 bytes, alloc 0xF47240) | ✔ call site |
| 0x4DF450 | `GetDefaultSpeciesProfile()` = `GetSpeciesProfile(mgr+0xA4)` | ✔ thiscall(mgr), plain `ret` |
| 0x4DF410 | thiscall(mgr, profile) - called after SetSpeciesProfile for avatar-flagged creatures | ? |

GetSpeciesProfile ✔: key.instance==0 → default key `mgr+0xA4`; cached? → return; else
**`KeyExists(key)` through the resource manager; false → return null *without caching*** ;
true → `new cSpeciesProfile(key)`, insert, return. ⇒ A profile for a remote creation appears as
soon as its record is reachable through any registered database; earlier failed lookups do not
poison it. (Abilities come from the profile; `creaturedata` is computed if absent, §1.1.)

On a creature: `cCreatureBase+0xB20 mpSpeciesProfile`, `+0xB24` profile version (`profile+0x53C`),
`+0xB28..+0xB30 mSpeciesKey` (= `profile+0x504`) (✔ SetSpeciesProfile below).

### 2.2 Cell model key (✔ 0xE65650)

`ResourceKey* __cdecl GetModelKeyForCellResource(ResourceKey* out, cellRef)` (hidden out first,
plain `ret`): walks the .cell resource's model entries (`res+0x14`, count `+0x18`, 0x28 bytes
each, kind at +4):
- ~ CORRECTION (2026-11-10, plan/w47-lineages, from a fork, not verified by us): PandizeLive/SporeCoop-Lineages
  feat/lineages-43 (docs/re/cell.md there) read `+0x18` as 0 or garbage on GetData's result for creature species and
  tells the player's own species by its model key (native key = S+0x10) instead. Check before relying on the entry
  list; see docs/re/cell.md#cell-fork-lineages-43.
- kind 3 → `{entry+0x10, cll 0x3D97A8E4, *(u32*)0x15A8D0C = 0x40616200}` (fixed cell model);
- kind 4 → random creature model (0xE655D0);
- **kind 5 → the player's cell: `S+0x10..+0x18`** where `S = *(u8**)(*(u8**)0x16B4BE4 + 0x5190)`
  (= cCellSerializableData) - `{instance, type, group}`;
- none → `{0,0,0}` (globals 0x16B4DB4..BC).
The cell's current model is then `cCellObjectData+0xFC` (cell.md). For the avatar and for
puppets built from the avatar's resource, kind 5 applies ⇒ `S+0x10` is "the player's cell".

## 3. Registering an extra package at runtime (✔)

The game's own opener for save-area packages, **0x6B2FE0** (✔ 0x6B307C…0x6B311F), does:

```
db = operator_new(0x388, "name", 0,0,0,0)          // 0x9262B0 cdecl (6 args, add esp,0x18)
DatabasePackedFile::ctor(db, const char16_t* path, ICoreAllocator* 0)   // 0x8DA290 thiscall ret 8
(db+4)->vt[0]()                                     // AddRef (0x8DD4B0, refcount at db+8)
0x8D8840(db, 0x12, float)                           // thiscall ret 8: hole/compaction params (+0x334/+0x338), optional
0x8D8870(db, 0)                                     // thiscall ret 4: byte +0x2E0, optional
db->vt[1]()                                         // Initialize 0x6BBDC0 (sets byte +0xC; Open fails without it)
db->vt[6](AccessFlags 3, CD 6, false)               // Open 0x8D8C90 thiscall ret 0xC
RM = *(void**)0x15FE88C  (getter 0x67DC90)
RM->vt[0x50/4](true, db, 1000)                      // RegisterDatabase 0x8E0FF0 thiscall ret 0xC
```

Details:
- **DatabasePackedFile** object 0x388 bytes; vtable 0x1437290 at +0, secondary (refcount) vtable
  0x143727C at +4 (AddRef 0x8DD4B0, Release 0x69D3C0 → on 0 calls vt[0](1) = scalar deleting dtor
  0x8D9CA0 which frees with 0x9262F0). Ctor: non-null path → SetLocation(path) ✔.
- Primary vtable (✔ addresses = ported names): +0x00 dtor 0x8D9CA0, +0x04 Initialize 0x6BBDC0,
  +0x08 Shutdown 0x8D8960, +0x0C GetDatabaseType, +0x10 GetRefCount, +0x14 Lock, **+0x18 Open**,
  +0x1C Close 0x8D9CC0, +0x20 GetAccessFlags, +0x24 Flush, +0x28 GetLocation 0xA426C0,
  **+0x2C SetLocation 0x8D9CD0** (`(const char16_t*) ret 4`, fails if already open),
  +0x30 GetKeyList 0x8D8A20, +0x34 OpenRecord 0x8DA6E0 (`ret 0x18`), +0x38 GetOpenCount,
  +0x3C CloseRecord, +0x40 DeleteRecord, +0x44 Attach 0x8D88B0, …
- **Open** ✔ `(AccessFlags acc, CD cd, bool lazy)`: acc 1 = read, 2 = write, 3 = RW; cd 6 =
  default → 3 OpenExisting for read-only, 4 OpenAlways when writing; `lazy=true` only stores the
  flags. Read-only `Open(1, 6, 0)` for a received package. The file stream (0x931900…) opens with
  share mode READ for read access and READ|WRITE when writing (✔) - so the mod can read the
  live EditorSaves.package from disk with `FILE_SHARE_READ|FILE_SHARE_WRITE`.
- **cResourceManager** (vtable 0x14375F8, ✔): +0x00 dtor 0x8E2560, +0x04 Initialize, +0x08 Dispose,
  **+0x0C GetResource 0x8DF6F0** (`(const ResourceKey*, ResourceObject** out, int, Database*,
  IResourceFactory*, const ResourceKey* cacheName)` ret 0x18), +0x10 GetResourceAsync,
  +0x14 GetLoadedResource, +0x18 ReloadResource, +0x1C GetPrivateResource, +0x20 WriteResource,
  +0x24 SetTypeMapping, +0x28 GetRecordTypesFromResourceType, +0x2C GetTypeMapping,
  **+0x30 FindRecord 0x8DFC70** (`Database* (const ResourceKey*, ResourceKey* outRealKey,
  Database* in)` ret 0xC), +0x34 GetResourceKeyList, +0x38/+0x3C GetRecordKeyList,
  +0x40 RegisterChangeNotification, +0x44 RegisterFactory, +0x48 FindFactory, +0x4C GetFactoryList,
  **+0x50 RegisterDatabase 0x8E0FF0** (`bool (bool add, Database*, int priority)` ret 0xC),
  +0x54 IsDatabaseRegistered 0x8DE5D0, **+0x58 FindDatabase 0x8DE610**, +0x5C GetDatabaseList,
  +0x60 DoDatabaseChanged, +0x64 RegisterCache, +0x68 FindCache, +0x6C CacheResource, +0x70
  FlushCache, …, +0x78 GetKeyFromName, +0x7C GetNameFromKey.
- RegisterDatabase(add) ✔: refuses an already registered db, inserts into the priority-sorted list
  `RM+0x2C` (0x8DEC00), AddRef, `db->vt[0x44/4](1, RM, 1)` (Attach). Remove = `(false, db, x)`:
  unlink, Attach(0, RM, 1), Release.
- **Lookup has no global key index** ✔: FindDatabase walks the list and probes
  `db->OpenRecord(key, 0, 1, 6, true, 0)` ⇒ a newly registered package is visible at once.
- The App global `0x15FE88C` (getter 0x67DC90, setter 0x67DE80) is what the game uses for
  RegisterDatabase; `Resource::IResourceManager::Get` 0x8DE4A0 returns `0x1668A80` (~ same object).
- Other DBPF creators (ctor callers, for reference): 0x41C1C0, 0x580DF0 (GGEUserData: wrapper
  0x69FA60 + SetLocation + `Open(1,0,0)`), 0x685730, 0x686D50, 0x6872B0, 0x688F90, 0xB276F3,
  0xB27990 (persistence manager), 0xBB8C60 (ReadStarsFromSaveDB), 0xF25E00, 0xF93BE0.

[ModAPI] does the same: `new Resource::DatabasePackedFile(u"path")`,
`dbpf->Open(IO::AccessFlags::Read, IO::CD::OpenExisting)`, `ResourceManager.RegisterDatabase(true,
dbpf, priority)`; newer ModAPI wraps it in a DatabaseManager - not present in this build.

Alternatives (not recommended): writing records into the guest's EditorSaves db (pollutes My
Creations, RW db is flushed by the game); building `cEditorResource` objects and injecting them
with CacheResource (needs the factory's parse path); importing a Sporepedia PNG (writes an XML
crt into Pollination as "ImportedContent" - import function not located, ?).

**Package to write on the receiver** (DBPF 3.0, uncompressed is fine): header `"DBPF"`, u32 3,
u32 0, …, `+0x24` entry count, `+0x2C` index size, `+0x3C` index minor 3, `+0x40` index offset
(u32). Index: `u32 flags = 4`, `u32 0` (constant instance-high), then per entry `type, group,
instance, offset, size | 0x80000000, usize, u16 compression (0 = none, 0xFFFF = RefPack),
u16 1`. Content per creation: `bem` (required), optional `creaturedata`, `pollen_metadata`, png.

## 4. Swapping a body at runtime

### 4.1 Creature stage (and tribe/civ citizens)

| addr | what | conv |
|---|---|---|
| **0xC22410** | `cCreatureBase::SetSpeciesProfile(cSpeciesProfile*)` | ✔ thiscall `ret 4` |
| **0xC038E0** | `cCreatureAnimal::SetSpecies(cSpeciesProfile*, int age, bool keepState)` → bool | ✔ thiscall `ret 0xC` |
| 0xC09B00 | `cCreatureAnimal::Create(pos*, profile, age, herd, isAvatar, bool)` | ✔ (overrides) |
| 0xC05E60 | cCreatureAnimal Read: `GetSpeciesProfile(+0xB28)` → `SetSpecies(p, 0, 1)` | ✔ |
| 0xC22590 | cCreatureBase Read part: re-resolves `+0xB28`, SetSpeciesProfile if changed | ✔ |
| 0xD5BFA0 | tribe: after the editor every member gets `SetSpeciesProfile(tribeSpecies)` when it differs | ~ superseded (2026-11-18): the city citizens' sync, see [creations-species-setters](#creations-species-setters) |

SetSpeciesProfile ✔: writes `+0xB20`, `+0xB24 = p+0x53C`, `+0xB28..+0xB30 = p+0x504` (key);
null → default profile 0x4DF450; then (unless global byte 0x168E8E4) 0xC21D10(changed, same)
(model rebuild ~), `vt+0xAC(changed)`, and re-picks ability indices via
`GetAbilityIndexByType` 0xC0C1A0 into `+0xE74`/`+0xE70` ⇒ **abilities follow the new species**.
SetSpecies 0xC038E0 adds the cCreatureAnimal part: health/limits from the profile
(`+0x590/+0x594`), 0xC13FD0/0xC211B0, locomotion setup 0xCEE410, scale (`+0xC0` vt+0x40), flags
`+0xB58`, `+0xB5E` (cleared when keepState=0).

Avatar creation on entering the stage (✔ 0xD44040…0xD44187): a herd is built from the start
species (0xB99020/0xB90A20), `herd+0x84 = 1` (owned by avatar), `Create(nestPos 0xC6AE30(herd),
herd+0xA4 species, age 1, herd, isAvatar 1, 0)`; fallback 0xD444DE uses the default profile.
After the creature editor the planet is re-saved/reloaded and the avatar re-reads its species key
(0xC05E60) (~). The new design keys are stored in cPlayer (§1.2).

To give the local avatar another body (~, mirrors what Read does):
`p = GetSpeciesProfile(&key); if (p) SetSpecies(avatar, p, *(int*)(avatar+0xB34) /*age*/, 1);`
optionally also `herd+0xA4 = p` for the avatar herd (nest respawn / babies use the herd
species ~). Heavier alternative: destroy the avatar and `Create(..., isAvatar=1)` (+SetAvatar
0xB1FC70).

### 4.2 Cell stage

Leaving the cell editor ✔ (handler **0xE809A0**, registered for message 0x30C11C7 at 0xE81B6A):
reads the editor result (0xE82C80), result code 0x1100000, then
`S+0x10..+0x18 = new cell model key`, **0xE624C0(key by value)** (cdecl, 3 dwords: adds the key to
the preload set at `G+0x70`, ~), unlocked parts `S+0x34` refresh 0xE4FBA0, then **RebuildLevel
0xE7FD00** (destroys and recreates every cell, avatar gets the kind-5 model `S+0x10`) and posts
message 0x6579712.

To give the local avatar another cell (~): `S+0x10 = key; 0xE624C0(key)`; then either
RebuildLevel (wipes all mirrors/puppets on this machine - acceptable right after joining, before
mirrors exist) or an in-place swap: write avatar `+0xFC`, free its GFX (0xE66020, `+0x248 = 0`)
so 0xE78C00 recreates it lazily (?, soft-body particles `+0x250` come from the GFX - needs a
runtime test). Remote puppets: already spawned with the forced-model hook on
GetModelKeyForCellResource; just use the remote key (and call 0xE624C0 first).
How cell abilities (mouth/weapons/movement) derive from the model parts was not traced (?).

## 5. Space stage

- Player ship model: `cEmpire::mUFOKey` +0xB8 (known), the live ship `cGameDataUFO+0x780
  mDesiredModelKey` (space.md), cPlayer record holds the same key (§1.2). Type ufo, group
  0x40656200.
- Spawn with a model: `SpawnUFO(type, &politicalId, &modelKey)` 0x102ACC0 cdecl (space.md ✔);
  `CreateUFO` 0x102AC60. Puppets: register the remote package first, then pass the remote key
  instead of the local `mUFOKey`. Changing the local player's ship = the editor flow (not traced, ?);
  setting `mUFOKey` alone does not rebuild the live ship (~).

## 6. Recommended implementation path

1. **Identify own creations** (each machine, before/independent of the host world):
   creature = local avatar `+0xB28` in the player's own game, cell = `S+0x10`, UFO =
   `cEmpire+0xB8`; or let the player pick from My Creations (`GetDatabaseByID(0x11AC199)` →
   GetKeyList, group 0x40626200 / 0x40616200 / 0x40656200, names from pollen_metadata). Keys
   whose record is in Spore_Content/Spore_Game (Maxis) need no transfer - test with
   `RM->FindRecord(&key, &real, 0)` and the database's location (EditorSaves/Pollination ⇒ send).
2. **Extract** the records: `bem` (+`creaturedata`, metadata, png optional) - either parse
   `EditorSaves.package` from disk (share R|W) or `FindRecord` → `db->OpenRecord` (vt+0x34) and
   read the stream. A creature is ~3–10 KB (+ up to 13 KB creaturedata): send in chunks over the
   existing reliable channel together with `{owner, full ResourceKey, content hash}`.
3. **Receive**: remap the instance to a collision-free id, write
   `<profile>/Temp/coop_<peer>.package` (DBPF 3.0, uncompressed), create a DatabasePackedFile with
   that path, Initialize, `Open(1, 6, 0)`, `RegisterDatabase(true, db, 1000)` (one package per peer;
   unregister/re-register when a peer re-sends after an editor).
4. **Use**: creature puppets `GetSpeciesProfile(&remoteKey)` → CreateHerd → `Create(...,
   isAvatar 0)` (npc.cpp path); local avatar `SetSpecies(avatar, ownProfile, age, 1)` after the
   host world is loaded. Cell puppets: forced model key = remote key; local avatar: `S+0x10` +
   RebuildLevel right after the world arrives. Space: `SpawnUFO(6, &pol, &remoteUfoKey)`.
   Tribe/civ citizens: SetSpeciesProfile per owned citizen (as 0xD5BFA0 does). ~ superseded (2026-11-18): see
   [creations-species-setters](#creations-species-setters) (members yes, city citizens through City_Species).
5. `net::PlayerState.species` (u32 instance) must become a full key per stage.

Runtime checks still needed: baking of a never-seen creation on first spawn (IBakeManager::Get
0x401010, `*(void**)0x15D1C04`, is used by spawn paths; expect a delay/placeholder ?), GetDatabaseByID(0x11AC199) =
EditorSaves, SetSpecies on the live avatar (animations, hit points, UI ability bar refresh),
cell in-place model swap.

## 7. Editor "done" and the part list (✔ disassembly + runtime 2026-10-22)

Why the guest's "done" did nothing for its own creature (cancel worked): the creature comes from
the Creature Creator (My Creations) and holds parts that are not in the creature-stage editor's
part list. The stage editor refuses to finish such a creation.

The chain, from the button to leaving the editor:

| addr | what | conv |
|---|---|---|
| 0x5DF4B0 | `EditorUI::OnExitButton(int command, int)`: command 0x102 = done (0x101/0x103/0x107 other exits) | ✔ thiscall `ret 8` |
| **0x57AAA0** | `cEditor::GetFinishState()`: 3 = unchanged, may leave; 4 = unchanged but an error of `editor+0x48` is still there; 0/1/2 the same after edits (2 = a load-time error is still there) | ✔ thiscall plain `ret` |
| 0x5DEC50 | `EditorUI::RunExitCommand(command)`: switch on command-0x100, 0x102 → `cEditor::Exit(1, 2, 1)` (or a confirmation dialog when `ui+0xEC`) | ✔ thiscall `ret 4` |
| 0x5DCA40 | state 4 (and 2): `0x4F3B80(+0x48, current)` = first error bit in both, `0x4F3C80(bit)` = its message id (table 0x150D920, 8 bytes per bit), shown through 0x67CA80; the editor stays | ✔ |
| 0x58A350 | `cEditor::Exit(int how, int, int)`: 0 = commit (0x5802F0), 1 = accept and leave (0x57E8A0), 2 = cancel (0x57C1E0) | ✔ thiscall `ret 0xC` |
| 0x585D40 | save state machine (`editor+0x38C`: 1 → 2 → 4 thumbnail 256 → 5 thumbnail 128 → `Editor_Save` 0x577650), runs per frame from 0x58BE50 after an edited creature is accepted | ✔ runtime (136 calls, then one Editor_Save) |

Errors are 128-bit sets (`u32[4]`); `0x4F3DA0(a, b)` (cdecl, two sets by value) returns 1 when
they share no bit. `editor+0x1CC` is the live validation object (flags at +0x24..+0x30, masked by
the globals 0x15DB7EC..F8, read by 0x57A960); **`editor+0x48`** = the blocking set computed when
the creation is loaded: `cEditor::GetBlockingErrors` **0x57AC00** (thiscall `(u32 out[4],
cEditorResource*, model, bool) ret 0x10`, returns `out`; called from the load 0x57F6C0 for +0x48
and +0x58 and from 5 other places). It returns an empty set when app property 0x55D7CA1 is true
(a debug switch, ~), else the live errors plus:
- bit 10 (0x400): creature/cell without a part with property 0xB00F0FEC or 0x11B79301 (?);
- bit 18 (0x40000): check 0x4EFB60 against editor config prop 0x7A926123 (?);
- **bit 5 (0x20): a rigblock of the creation is not in the editor's part list**: editor config
  (`editor+0x24`) prop **0xF5CBE065** = list id, list from the global map 0x15DB960 (filled by
  0x4EB2B0 from the editor's palette resources; empty list = everything allowed), check
  **0x4EF8C0** (cdecl `(cEditorResource*, u32 listId, u32* flags)`: walks the rigblocks at
  `res+0x98`, 0x1D8 bytes each); message id 0x74E889BF;
- bit 11 (0x800): `editor+0x4B1 && !+0x4B2`;
- then filtered by 0x4EDF80.

Runtime (lane 3, guest Kirgle 0x290225CD in CreatureEditorExtraLarge 0x465C50BA): `editor+0x48`
= `{0x20, 0, 0, 0}`, GetFinishState = 4, the message for bit 5 is posted and the editor stays.
The host's species (Maxis 0x065CBE70, made in the stage) has an empty blocking set: state 3,
`Exit(1, 2, 1)`. Clearing bit 5 at `editor+0x48` by hand made the guest's done work; an edited
creature is then saved to My Creations under a new key (0x2904B8xx) and the editor returns to
the creature stage.

The mod (coop.cpp `h_BlockingErrors`) drops bit 5 from GetBlockingErrors while the player's own
editor (`open_own_editor`) is open: in the own editor the player's own parts are allowed. Other
blocking errors still stop "done". Not done: native evolution data of the request (`+0x90 =
0x64AA168`, `+0x94` = object from `0xF67D40()+0x10E8`, `+0x70` vector of 4 values from
`+0x10FC..+0x1108`, flags +0x34..+0x3D, see 0xD42F2C) is not filled by the mod's request; done and
cancel work without it.

## 8. After an editor: the new creation reaches the others (✔ runtime 2026-10-24, GOG 2024, lane 5)

What an editor leaves behind, seen with two games (`tools/tests/coop_editor_desync.py`):

* Every editor that saves makes a **new key** in My Creations (cell 0x4DA56CA5 premade → 0x29073D26,
  creature 0x2907406F → 0x29074073). The record is in the game's EditorSaves database at once, but
  **our copy of `EditorSaves.package` (read from disk every 10 s) lagged**: the first bundle of the
  new creation went out with **0 records** ("creations: player 0 cell = 29073D26 (0 records)"), the
  one with records 4 s later. A guest that got the key alone:
  * Cell: forced the unknown model key into `CreateCellObject` for the host's puppet and **faulted at
    0xE83EC8** (data 0x9C, from CreateCellObject+0x4B9 → ... → 0xE67A41), then the main thread hung
    (watchdog after 30 s). Twice of twice on lane 5 with the old code.
  * Creature: no species for the key, so the host's puppet took the guest's own avatar body until the
    next bundle.
  Since then a creation the game finds in the EditorSaves database (`FindRecord` returns that
  database) is sent only with its records: the mod reads the file again at once and otherwise waits
  for the next round (`coop.creations` prints `waits_on_disk`). A receiver does not use a bundle
  without records whose key it does not know (`unusable`).
* At the **start of the Creature stage** the game is in Creature mode (0x1654C01) with the creature
  made from the cell (a creation saved already, legless) **before** the first creature editor: the
  host's world goes to the guests with that creature, the editor request comes from inside the stage
  (the vote), and the world goes again when the host is back ("evolved the species").
* A guest **without own creations** plays the host world's species (its own creature = its avatar's
  key, sent without records: everybody knows the host's creations). The vote opens its own editor on
  the host's pre-editor creature; cancel keeps the world's species, which after the reload is the
  host's evolved one.
* The host's creations are registered under their original key on guests at priority 2000. A newer
  version under the same key replaces the older package now (two packages at the same priority could
  keep answering with the old one; not seen, editors make new keys); `world_swaps` counts it.
* A bundle applied again (the same version after a rejoin) reuses the package registered for it:
  writing the file again fails while the game has it open, and the creation was then not applied at
  all.
* After the player's **own cell editor** the new cell becomes the own one (as creatures since 7):
  a guest with other cells in My Creations otherwise got its newest older cell back with a level
  rebuild.
* **The guest's own editor right after a world load came up without its interface**: at the start
  of the Creature stage the host's world reaches the guest a few seconds before the vote ends; with
  a quick "I'm ready" the guest's own editor opened 0.5-5 s after the load: the creature and the
  background showed, but no palette and no buttons (`coop.ui tree 4`: 2-15 windows instead of 34),
  cancel did nothing and the guest stayed in it (2 of 2 test runs). After that load the planet showed
  6-15 s after the avatar appeared (black screen before). The mod now opens the own editor once the
  avatar has played for 15 s and no cinematic or caption is up (`world::cinematic_playing`,
  cCinematicManager +0x2C), at most 90 s after the vote. An editor opened by `coop.vote editor` while
  the host's stage-intro caption ("It is the beginning of a new day...") waited for its check stayed
  black after cancel too.

## The guest's own editor saves, the avatar keeps the world's species (2026-10-29, fix/w7-legless)
<a id="creations-own-editor-save"></a>

Seen on lane 8 (GOG 2024, `tools/tests/coop_legless_guest.py`, a fresh guest profile without
creations, the first creature editor after the Cell stage). BUG-0278.

* ✔ The own editor the vote opens (`open_own_editor`: an `EditorRequest` with the editor id and the
  avatar's species key only, none of the native evolution data of section 7) is the "edit a
  creation" editor, not the evolution one: it has a red cross (the host's first creature editor has
  only the check), "done" after an edit asks "Save 'X' as a new creation or replace 'X' before
  exiting?" (Don't Save / Cancel / Replace / Save New, at 510/612/830/926, 604 in a 1440x1080
  window), and the red cross after an edit asks "Exiting will cause your changes to be lost" (Cancel /
  Quit at 944, 604). "done" without a change leaves at once (GetFinishState 3).
* ✔ Whatever it saves goes into the guest's My Creations, but **the avatar keeps the species it had**
  (the world's: the host's legless pre-editor creature); the game does not put the saved creation on
  the avatar as the evolution editor does.
* ~ Key of the saved creation: "Save New" kept the key of the creation it edited, the host's
  (290D780E in My Creations of the guest, the host's pre-editor creature was 290D780E); "Replace"
  made a new one (290D79C9 for the host's 290D79C6). One run each. The next own editor's "Save New"
  gave 290D7813 (the host's evolved creature was 290D7812). ? how the game picks the instance.
* ✔ On a guest a key of the host's world answers with the host's package (priority 2000 above My
  Creations at 1000): an own creation under such a key is the host's creature in the guest's game.
* Before the fix (0.7.3.0): the return from the editor took the avatar's key as the own creature
  (`adopt_after_editor`, choices.ini) when it was not the newest own one: after Replace the host's
  legless key 290D79C6 was pinned ("back from the editor, own creature 290D79C6"); after Save New the
  newest own creation was that very key. From then on `apply_own_avatar` put the legless creature on
  every avatar the host's worlds brought (also after a rejoin and a restart: choices.ini), the host
  showed the guest with its own old creature, and the co-op window's arrows offered only the guest's
  My Creations (no way back to the world's species). The guest's own screen and the host's both
  showed the legless creature after Replace; after Save New only the guest's own screen did (the host
  got the guest's records under a remapped key).
* The fix (`creations.pre_editor`): a guest takes over after an editor only the newest own creation
  that was not in My Creations when the editor opened (read again every 2 s for 30 s; the host keeps
  the old way: right after its evolution editor its avatar still had the pre-editor key, which is
  one of its own creations, and a first version of the fix pinned it); a pinned key of the host's world that is not ours is
  ignored; an own creation under a host key is used under its remapped key (`player_key`, the same
  records the host shows); the co-op window's arrows include "the world's own" (the host's current
  creature, sent by key).
* ? Cancel run (one of one): while the guest's own editor was open the creature it showed got the
  host's new legs and the DNA dropped by their price (115 -> 65) without any input of the guest, so
  the red cross asked to confirm (BUG-0283).

## An editor during the avatar's body swap stays black (2026-10-30, fix/w14-creature)
<a id="creations-editor-after-swap"></a>

BUG-0318. GOG 2024, lane 4, guest at 6.7 fps (`frame.limit 150`).

* ✔ An editor request (`Editors::EditorRequest::Submit`) 0.3 s after `cCreatureAnimal::SetSpecies`
  on the avatar (creations.cpp `apply_own_avatar`, after a rejoin): the editor's windows exist (as
  many as in a working editor) but nothing is drawn, for minutes and also after the frame rate goes
  back up; the red cross, Quit and Esc do nothing. 60 s after the swap, or the swap done at normal
  frame rate first, or the editor entered at normal frame rate: the editor draws. At 15 fps 3 s
  after the swap it drew.
* ~ Inferred: the new body of SetSpecies is built over the following frames and an editor that takes
  the avatar's creature before that never finishes its setup.
* ✔ The same right after a load without a swap (the new avatar of the loaded world), 1.2-1.7 s
  after the load.
* Fix `creations.editor_after_swap`: editor requests wait until the last swap and the current avatar
  are 5 s and 300 frames old (`creations::avatar_swap_settling`; coop.cpp `h_Submit` holds the request, `submit_tick`
  sends it, `own_editor_tick` waits too).
* CORRECTION (2026-10-30, fix/w13-creature, recorded on fix/w14-creature): the "? Cancel run" bullet
  of [the own editor save section](#creations-own-editor-save) (the host's legs and a DNA drop in a
  guest's open editor, BUG-0283) was the test's own edit: `coop_legless_guest.py --guest cancel`
  added legs and pressed the save dialog's Cancel (BUG-0317).

## Content packs: Creepy & Cute parts and the part ids in a creature model (2026-10-31, fix/w22-reports)
<a id="creations-content-packs"></a>

* ✔ Creepy & Cute (GOG: `bp1content/BoosterPack_01.package`, Steam: a DLC of its own) holds 119
  creature parts (rigblock props, type 0x00B1B104, group 0x40626000) that no package of `Data\` or
  `DataEP1\` has. List: `mods/coop/content_packs.h` (from the game files' index). It holds no premade
  creatures.
* ✔ A creature model (`.bem`, type 0x1A99B06B, group 0x40626200 in My Creations) names each part as
  its group 0x40626000 (bytes `00 60 62 40`) followed by the instance. Byte runs are packed: `FE n`
  = the byte before, n more times; a 0xFE byte is written `FE 00` (Tiger Horse's part 0x4BF3FE6A is
  stored `6A FE 00 F3 4B`). `creations::model_parts` reads them (ids with a run inside are skipped).
  ~ Not every id after the group is a part prop: Kirgle (fixture) names 0x05D58995, which no game
  package holds, and builds fine: only ids of the pack list count.
* ✔ runtime (GOG lanes 5/6, `coop_guest_missing_pack.py`): a game without the pack loading a world
  whose creature has one C&C part faults at **0x441F3B** (FUN_00441910+0x62B, the model bake reads a
  null property list `this+0xC`, BUG-0341), 0.5 s into the load, from the save reader. Under Wine the
  fault is caught and the load hangs; on Windows the game crashes. The same creature on a game with
  the pack: no fault. A creature from My Creations chosen by the host (choices.ini) alone does not
  crash a guest that has all its parts.
* The guest decides with one key: `have_creepy_cute()` = the resource manager finds the first part of
  the list (logged once: `creations: content: Creepy & Cute parts pack present / NOT present`).
* The world shared by the host does not hold creation records: the guest's game builds the host's
  creatures from what co-op registers (`world_*`, `own_species_*`, `species_*` packages), so checking
  the bundles before the world covers the world's creatures.
* ~ superseded in part (2026-10-31): a creature with pack parts is no longer refused but shown with
  base parts, see #creations-part-substitutes (the refusal stays for a part without a substitute).

## The own cell's rebuild right after a Cell load (2026-10-31, fix/w22-reports)
<a id="creations-own-cell-rebuild-timing"></a>

* ✔ runtime (lanes 5/6, `coop_cell_own_load.py`): RebuildLevel asked for (`G+0x51D8 = 1`) by
  `apply_own_cell` on the first frames after a reload of the host's Cell world leaves the guest's new
  avatar unable to eat plants it swims into (AvatarEat never runs: 0 of 3 in 2 of 2 runs); the same
  rebuild 5 s / 150 frames later: 3 of 3 (BUG-0342, `cell.own_rebuild`).
* ~ After the first load of a join the delay is not enough: 2 of 4 runs did not eat. Unknown why.
* ✔ `g_cell_set` must be forgotten when `game::stage_epoch(Cell)` changes, or a reload keeps the
  world's cell (BUG-0349, `creations.cell_reapply`).

## Pack parts shown as base parts on a game without the pack (2026-10-31, fix/w24-parts)
<a id="creations-part-substitutes"></a>

BUG-0354 (the owner's choice for BUG-0341: substitute instead of refusing). Files read with
`tools/part_substitutes.py` (the game install, read only); runtime on GOG lanes 8 / 9
(`coop_guest_missing_pack.py`).

* ✔ A part prop (type 0x00B1B104, group 0x40626000) is a property list (big endian count; each:
  id u32, type u16, flags u16; keys 16 bytes little endian instance/type/group + pad; arrays: count u32,
  item size u32). Ids that mark a part's role are a family `0xB00F0FXX` (one per role):
  **0x0FE9 eye**, **0x0FEC mouth**, **0x0FE2 grasper / arm**, **0x0FEF foot**, 0x0FDF bone / leg,
  0x0FE5 ear, 0x0FF4 horn, 0x0FF7 mace, 0x0FF2 spike; details have none (names checked against the
  en-us locale of the base parts, e.g. 0x0FE9: Grumpeye, Optic Orb; 0x0FEC: Whalephant, Leeyotch).
  The ability levels are int properties `0x??C3E5XX` (1..5; e.g. a mouth's diet is one of them:
  0xB1C3E5B5 with the herbivore mouths, 0xB1C3E5B6 with the carnivore ones); 0x02166464 is the cost
  (10 / 25 / 75 / 150 / 250), 0x3C652302 / 0x51FA9DFA / 0x03A289AC small editor ranks. The part's name
  is a text property 0x8F6FC401 (table 0x325440A2 in Data/Locale/en-us/Text.package for the base
  parts; the pack's table 0xB90C8C60 is not in that package).
* ✔ The pack's 119 parts: 12 eyes, 12 mouths, 12 graspers, 12 feet, 71 details. The table
  `kCreepyCuteSubstitutes` (content_packs.h) gives each a base part of `Spore_Graphics` / `PatchData`
  (not a cell part) with the same role set, the nearest abilities (each level apart 1, a missing or
  extra ability 3), the same ranks and cost, and the most properties in common; its id has as many
  0xFE bytes (a model writes 0xFE as `FE 00`, so the substitute fits in place).
* The guest rewrites the ids in its copy of the creature's model records (`substitute_parts`, before
  the records are registered: a player's creature, a species of the host's world, the host's own
  creation of its world); nothing of the pack is sent and no save file is touched. A part without a
  substitute, or whose substitute this game lacks (`key_exists`), keeps BUG-0341's refusal.
* ✔ Runtime (lanes 8 / 9): Carol without the pack loads the host's Creature world whose creature
  (Tiger Horse with the pack part 0x17A60A7F, substituted by 0x0330D834) she plays with: the model her
  game reads has 33 parts, none of the pack, the species profile is built, 0 faults; Bob with the pack
  reads the original part (`coop.creations parts 290229B9`). Log: `creations: player 0's creature
  'Tiger Horse': 1 Creepy & Cute part(s) shown as similar base game parts`, and once per session the
  notice "Some Creepy & Cute parts are shown as similar base game parts".
* Gameplay: the guest's own avatar has its own parts (unchanged); the host's creatures and NPC species
  are run by the host (its abilities count), the guest only shows them, so a substitute changes their
  look on that guest, not what they do. ? Not checked: an animation that only the pack part has (the
  base part's own is played on that guest).

## The guest's own editor and the parts the species has collected (2026-11-01, fix/w30-progress)
<a id="creations-own-editor-items"></a>

BUG-0368. GOG 2024, Ghidra and lane 10 (`tools/tests/coop_guest_editor_locks.py`).

* ✔ (Ghidra) The creature stage's own evolution request is built in the creature game's message
  handler 0xD42E50 (message 0x4471C60, only with `this+0xDA` set): `new EditorRequest`, `+0xC`
  0x465C50BA, `+0x10..+0x18` the avatar's species (0xC0BD60), `+0x90 = 0x64AA168` (the tag the
  return message 0x30C11C7 carries back at its +0xC: then 0x572620 applies the evolution), **`+0x94` =
  `cPlayer+0x10E8`** set with the intrusive pointer assignment 0xB5FAB0
  (`SporeCoop::IntrusivePtr_Assign`), flags +0x34/+0x36/+0x37/+0x38/+0x39/+0x3B = 0 and +0x3C/+0x3D = 1,
  `+0x70` a vector of the four dwords `cPlayer+0x10FC..+0x1108`; after Submit it posts 0x5D02A72 and
  sets byte 0x1686AF0. `cPlayer` = `cGameNounManager +0x74` (0xF67D40).
* ✔ `cPlayer+0x10E8` is the species' collected creature parts, a `Simulator::cCollectableItems`
  (UnlockPart 0x596DA0 / LockPart 0x596E10 work on it). `IsUnlocked` 0x595110 (fastcall, ECX = items,
  8-byte key on the stack, ret 8): the item's state (hash map +0x4D04) bit 0; an unlockable item
  (hash map +0x1490: buckets +0x1490, count +0x1494, node: key +0/+4, next +0x28) without a state is
  locked; anything else answers `this+0xC`.
* ✔ (Ghidra) The palette asks 0x5C6820(item, items) "available" = `items == null` or
  `IsUnlocked(item+0xC, item+0x14)` (0x5C6720 the opposite, "locked"); `cEditor::OnEnter` takes the
  items from its request (`cEditor+0x1CC`) +0x94. **A request without +0x94 offers every part.**
* ✔ runtime: the editor game mode is in the mode manager's list (`IGameModeManager::Get()` +0x14 ..
  +0x18, entries of 0x18 bytes `{mode, id, name string}`) under id 0xDBDBA1 (0x57F3E0 registers it);
  its vtable 0x13F5800 (+0x18 OnEnter). `IGameModeManager` vt 0x50 is not the active mode (another
  object on every call).
* ✔ runtime (lane 10, creature fixture): the guest's own editor (`open_own_editor`) had `+0x94 = 0`:
  0 of the 312 unlockable parts locked, every part in the palette (the player report). With the
  fix (`creations.own_editor_items`: the request gets the guest's `cPlayer+0x10E8`, Creature only)
  258 of 312 are locked, the palette shows the locked silhouettes, "done" without an edit still
  leaves at once. The guest plays the host's world, so these are the pack's collected parts (the
  host's save).
* Not done: the other native fields (+0x90 evolution tag, +0x70, the flags): +0x90 would make the
  guest's editor apply an evolution to the world's species. The test command `coop.vote editor` on
  the host builds a bare request too (its palette is unlocked in tests; the real host's editor is the
  game's own).
* Updates section 7's "Not done" line: +0x94 is now filled for the own editor (Creature).

## Content packs: Creepy & Cute paints (2026-11-01, fix/w30-progress)
<a id="creations-paint-substitutes"></a>

BUG-0369. GOG 2024 game files and lane 10 (`tools/tests/coop_guest_pack_paints.py`).

* ✔ A creature model (bem) names its three paint layers (base, coat, detail) by **skin effect ids**:
  three dwords at byte 26 of the (unpacked) model header, right before the three layer seeds (1234
  each) and the colours (`EditorModel::Save` 0x4AF780 writes `model+0x8C..+0x94` effects, `+0x98..`
  seeds, `+0xA4..` colours into the resource's +0x18 block). In the fixtures the ids are written byte
  by byte (no 0xFE run in the header).
* ✔ A paint prop (type 0x00B1B104, group 0x406A0200; name 0x00B2CCCA) lists its layers' effects in
  0xB0E066A7 (an array of three keys, 0 for a layer it does not paint) and default colours in
  0xB0E066A8. The base game's effect sources are type 0x497767B9, group 0xEA5118B1
  (Spore_Graphics.package; some, e.g. 0x103691CE, elsewhere).
* ✔ Creepy & Cute holds 48 paint props (themes, base, coat, detail) whose 36 effects are compiled
  into the pack's own effect directories (type 0xEA5118B0, groups 0x40604300..02): no base package
  has them.
* ✔ runtime (lane 10, both games without the pack, the host's Tiger Horse with the pack's "BP1
  Dottie" base and coat): the guest showed the host's creature **black** (the layers it cannot find are
  not painted). The player's "different colour".
* Fix `creations.paint_substitute` (creations.cpp `substitute_paints`, on a game without the pack
  only, where the part substitutes run): each pack effect in this game's copy of a creature's model
  is rewritten in place to the base game effect of the same layer whose paint has the nearest
  default colour of that layer (content_packs.h `kCreepyCutePaintSubstitutes`, 36 entries from
  `tools/paint_substitutes.py`; the same number of 0xFE bytes, so it fits). The model's own colours
  stay: the creature keeps the host's colours on a base game pattern. `coop.creations paints <key>`
  prints the three effects of the model the game reads and how many are the pack's.
* ? Not reproduced: "cubes". The black creature above is the only effect seen of a missing paint; the
  pack parts are substituted since BUG-0354 (10 on the player's guest, logged). Not checked: a pack
  part whose substitute has another parent block (eye children map to children of other eyes).

## A player's replaced creature in the host's world (2026-11-01, fix/w31-creature-gate)
<a id="creations-old-species"></a>

* ✔ A player's creature is registered on every machine as `0x7C000000 | fnv(owner, bundle id)`. A new
  bundle (an editor, `coop.creations next creature`) registers the new key and unregisters the old
  package at once, on the host and on the owner's own game (BUG-0370).
* ✔ The host's game keeps the species profile of the old key: `coop.npc spawn <old key>` still makes a
  creature of it after the drop, and the NPC sync sends such a creature with the old key. Its census
  row shows no species (the key reads 0).
* ✔ A creature of it in a herd like a puppet's (no archetype, no nest) is removed by the host's stray
  pass (npc.strays) within a second; the players' NPC (BUG-0370) stayed, so its herd was not one.
* Since creations.old_species the host keeps the records of the last 24 player creatures applied and
  answers a guest's `kAskSpecies` from them (`old_sent=` in `coop.creations`).

## Collected parts: UnlockPart, LockPart, a count for the trace (2026-11-01, feat/w32-monitor-diag)
<a id="creations-unlock-part"></a>

GOG 2024, objdump of `SporeApp.exe` (dc04aee5) and lane 6.
* ✔ `cCollectableItems::UnlockPart` 0x596DA0: thiscall(items, key_lo, key_hi, int cost) ret 0xC. False
  when `IsUnlocked` 0x595110 says so already; a cost != 0 is taken from `this+0x6D70` (false when that
  goes negative); then the state map entry (`+0x4D00`, find-or-insert 0x595EB0) gets bits 0-1 set and
  the key is added to the set at `+0x6D80` (0x594B10); returns true.
* ✔ `LockPart` 0x596E10: thiscall(items, key_lo, key_hi) ret 8: the same entry's bits 0-1 cleared, the
  key added to the set at `+0x6D80` (0x5945B0); returns true.
* The trace's `parts=<count>:<hash>` (own line, Creature) counts the unlockable items (the map at
  `+0x1490`) that `IsUnlocked` answers true for, with an order-free hash of their keys
  ([06-testing.md#testing-monitor](../06-testing.md#testing-monitor)). Lane 6, creature fixture: 54
  of 312 on host and guest (the same hash). `coop.parts unlock <n>` unlocks n locked ones with cost 0
  in that game only (the plant of the monitor's `unlocks` rule).

## How a player gets a creature part, and the party's shared set (2026-11-01, fix/w33-unlocks)
<a id="creations-part-pickup"></a>

BUG-0401. GOG 2024, Ghidra (out/ghidra-2024) and lane 6 (`tools/tests/coop_parts_shared.py`).

* ✔ (Ghidra) Every unlock in play goes into the cPlayer's collected parts (`cPlayer+0x10E8`), but **not
  always through UnlockPart 0x596DA0**. The creature stage's finds and rewards:
  `CreatureStageEventHandler` 0xD47FC0 (a listener of `cCreatureModeStrategy`, its messages) for
  0xD335362C (a creature's drop after a hit / kill, any attacker; once per creature: `+0xB58 |= 2`),
  0x49B56D7 (several rewards at once, posted by 0xD3FCA0) and **0x5371F11 (a part found: msg
  `{creature, 0, level}`, the creature must be the avatar)** call 0xD47E50 (pick a locked part of the
  level) -> cCollectableItems 0x5976D0 -> **0x597410**, which sets the state (`|= 3`) and appends the key
  to the list at `+0x6D80` itself; then 0xD3D4A0 shows the UI (goal card `CRG_FirstPartUnlock`, the
  part pop-up). 0x61B1320 (0xD3B640) marks a category's items state 4 (seen), not unlocked.
* ✔ (Ghidra) 0x5371F11 is posted by 0xD46BE0, the reward of an interactable (kind +4: 0 health,
  2 DNA, 3 / 5 messages, 4 death, 6 a part of level `round(+0x14)`), to every listener of the
  strategy (`+0xBC..+0xC0`, vt 0x18), as `cCreatureModeStrategy::ExecuteAction` does.
* ✔ (Ghidra) UnlockPart's callers are loads and set-ups: the start from Cell (0xC7A390 over the
  creature's blocks, 0xDEB720 / 0xE83910), the editor's own items (0x5BF2E0, a new
  "Editor/cCollectableItems" for some editors), the Cell game (0xE4FAA0), Space scans (0x1058430),
  `cStarManager::ReadStarsFromSaveDB`, the outfitter UI (0x5EF4F0).
* ✔ runtime (lane 6, creature fixture): `cCreatureModeStrategy::ExecuteAction(Get(), 0x5371F11,
  {avatar, 0, 1})` (`coop.parts find 1`) unlocks one part (54 -> 55), on host and guest alike. The
  trace's `parts=` hash moves with it.
* So a part sync cannot hook UnlockPart: parts.cpp polls the unlocked unlockable items (the
  `parts=` census, 1 Hz in Creature) and sends the difference.
* The co-op rule (docs/07-modes.md 7.1: shared progress like DNA): the party has one set, the union,
  held by the host's game. `parts.shared` (BUG-0401): a guest sends the parts the host's set lacks
  (MSG_PARTS kind 2, resent every 3 s, at most 5 times a key), the host unlocks them (UnlockPart,
  cost 0) and sends its whole set to every guest (kind 0, at once on a change, else every 10 s;
  kind 1 the news with the finder, a notice "Bob found a new creature part"), a guest that plays the
  host's world (same world id) unlocks what it lacks, also after a reload. Nothing is locked. The
  host's world saved at a join holds the union, so a rejoin keeps the guests' finds.

## The Cell twins: creature parts a live Cell -> Creature start adds (2026-11-01, fix/w36-parts-transition)
<a id="creations-cell-twins"></a>

BUG-0441. GOG 2024, Ghidra (out/ghidra-2024) and lane 9 (`coop_transition_net.py --to creature`,
`coop.parts keys|states`).

* ✔ (Ghidra) The live start of Creature from Cell, 0xE83910, after 0xC7A390 (the creature's blocks) calls
  0x598540(0x465C50BA) and then, over the table **0x1485FE8** (12 pairs `{cell instance, creature
  instance}`, ends at 0x148604C), for each pair: the cell key (type 0x40616000 = DAT 0x150D6D8) and the
  creature key (type 0x40626000 = DAT 0x150D6DC) through 0x593980; `AddUnlockableItem` 0x598DB0
  (creature key, all other arguments 0: level -1) into the unlockable map `+0x1490`; 0x596D70 (state
  = 4, seen); `UnlockPart` (cost 0) when the cell key is unlocked (the cell had that part). Then
  `sub_594010` 0x5942E0 clears bit 1 (new) of every state.
* Creature twins (instance, type 0x40626000): 02B3EDDB 7E262CF0 BE830BDE 4908E576 B70894B6 C5744537
  1610AD94 30E66572 DEF1C7FF 32AC9620 FE534766 3A3C49A5 (cell keys 3824091B 026D3C30 5683C01E
  2FC35736 BAAFF976 2A889977 12599FD4 7DD30832 35916FD9 64028FE0 2494A726 A1C47665).
* ✔ runtime (lane 9, `cell` fixture, Cell -> Creature the players' way): the host's map has 324 items
  (55 unlocked: 49 + the 6 twins of its cell's parts, state 5), the guest that loaded the host's world
  has 312 in the map (the fixture's 312 too) but **the same 324 item states** (`coop.parts states`
  identical on both games, the 6 twins state 5 and IsUnlocked). So a load rebuilds the map from the
  game's data without the twins and keeps their states from the save.
* ✔ (Ghidra) `IsUnlocked` 0x595110 reads the state map `+0x4D04` first (bit 0), then 0 for an item of
  the map `+0x1490`, else `+0xC` (1 on both games: an item the game knows nothing about is offered).
  The palette's check 0x5C6820 is IsUnlocked: a loaded game offers the unlocked twins too, so the
  guest's editor was right; only a census over `+0x1490` (BUG-0401's first version) counted 6 fewer.
* The state map: buckets `+0x4D04`, count `+0x4D08`, node `{u32 lo, u32 hi, u8 state, ..., next
  +0x10}` (as `sub_594010` walks it). In Creature it held only creature parts (type 0x40626000).
* So parts.cpp's census (`parts.census_states`) goes over the map and the states together (each key
  once): every game counts what its palette offers, and the locked twins are in the locked list that
  parts.shared unlocks from.
* Not a reward of the host only: the guest's game has the host's twins. Not checked: whether a guest's
  own Cell parts (collected in its game during co-op Cell) should count for the twins; the guest
  loads the host's world, so the host's cell decides (BUG-0446).

## Unknown parts check (2026-11-02, fix/w38-content)
<a id="creations-unknown-parts"></a>

BUG-0452. GOG 2024, lanes 4/5 (`tools/tests/coop_unknown_parts.py`), the game files' index.

* ✔ A part key in a model is the group's last three bytes (`60 62 40` for the creature parts group
  0x40626000, `60 61 40` for the cell group 0x40616000, `60 64 40` for the UFO group 0x40646000) and the
  instance right after them. The group's least significant byte (`0x00`) is usually written as a byte run
  (the byte before, repeated), so a scan for the literal four bytes finds only the keys whose `0x00` is
  literal: the 33-part Tiger Horse model yielded 1 reference, not 33. `model_part_refs` matches the three
  bytes and reads the instance after them; the slot and parent that follow must be plausible (a small
  index or -1), which keeps the group bytes that occur in other data out.
* ✔ The 0.7.3.4 checks only know the Creepy & Cute part and paint lists. A guest without
  `Data/Spore_Pack_03.package` and a host creation with one part of that pack (`0x75A5D2D4`) faults at
  `0x00441F3B` (data 0) in the bake, exactly as BUG-0341 (`coop_unknown_parts.py`, FAIL run
  `out/lab/20261102-122525`).
* ✔ Every part id of every received creature, cell and UFO model is now checked with `key_exists` (cached
  per session). An unknown part is shown as a base game detail of the same group and the same number of
  `0xFE` bytes (`content_packs.h` `kBasePartFallbacks`); the Creepy & Cute table is the first choice. An
  unknown paint is shown as a base game paint of the same layer and length (`kBasePaintFallbacks`); the
  base game's 111 skin paint effects are `kBasePaintEffects` (14 of them have no effect record in any
  package, the game defines them itself).
* ✔ An id that cannot be replaced refuses the creation: a puppet falls back, an NPC species is not
  registered, the host's own world creation keeps the world from loading (the message in `world.cpp`).
  Each unknown id is logged (`creations: ... part <id> unknown here: this game does not have it ...`).
* ✔ Runtime (lanes 4/5, PASS run `out/lab/20261102-122224`): Carol without Spore_Pack_03 plays the host's
  Creature world, no fault, logs the unknown part id; the model her game reads has 33 parts, none unknown,
  the species profile built (`parts 290229B9 n=33 cc=0 unknown=0 species=1 ... substituted=2`).
* Covered kinds: creature, cell, UFO (the only `Kind` values; the mod has no vehicle or building creation
  path). Paints are checked for creature models only.
* ? Not verified: a part of another pack whose kind is not a detail (the kind is in the prop record the
  guest lacks, so it is shown as a detail, not the same kind); the three paint effect dwords of cell and
  UFO models; a paint effect that has no base game substitute (the creation is refused, never baked).

## Content check for every model kind (2026-11-02, fix/w39-content-all)
<a id="creations-content-all-kinds"></a>

BUG-0469, GOG 2024, lanes 4/5-6 (`tools/tests/coop_content_civ.py`, `tools/tests/coop_content_space.py`),
the game files' index and Ghidra. The rest of BUG-0424 after BUG-0452.

* ✔ `creations::ensure_model(model, kind)` (`mods/coop/creations.cpp`) answers for any model key the mod
  makes this game build: this game has the key AND every part / paint id the model names (the
  `model_part_refs` / `part_known` / `paint_known` of BUG-0452). An id this game lacks is shown as a
  substitute in a copy of the model's records (`content_packs.h` tables, as for a received creation),
  registered at once **under the model's own key** (see the next bullet); a model with an id that has no
  substitute, or whose key cannot be shadowed, is refused (the caller uses the game's own default or
  leaves the object out). Each unknown id is logged once per session:
  `creations: content: <kind> model <id> part <id> unknown here: this game does not have it`.
  Switch `content.all_kinds` off: 0.7.3.5, the new call sites pass the key as they get it.
* ✔ The copy goes under the model's own key, never under a key of the mod's (BUG-0469 review,
  2026-11-02): the first version registered it under an instance of our own (0x7D......, as a received
  creation is), and a civ mirror vehicle is created from that key: mirror vehicles are not kept out of
  saves (BUG-0470), so the guest's save named a model key that no package answers after a restart (or
  without the mod). The package is written into `SporeCoop\` as before but registered at priority
  **3000**, above the game's own packages, the host's world packages (2000) and My Creations (1000):
  `RegisterDatabase` 0x8E1000 keeps the databases in a priority-sorted list (+0x2C) and
  `FindDatabase` 0x8DE620 walks it highest first, probing `OpenRecord` (no global key index), so the
  key now answers from our package. `ensure_model` checks that after registering (`FindRecord` 0x8DFC80
  then the database's `GetLocation` 0xA426C0 = our file) and **refuses** when another package still
  answers, so the caller never builds a model that would fault and never sees a key of ours.
  Nothing of the game was found that resolves a model key once and keeps it: the model bake re-reads the
  parts on every build and the earlier FAIL run faults on every attempt (456 faults in one civ run), and
  the runtime runs below show the copy in use at once. `coop.fix content.model_key off` (retired in 0.7.15) keeps the first
  version (a key of our own) for the lab. Runtime (civ, lane 4 + guest lane 5): the guest's save names
  the design's own key 0x29030001 and no 0x7D instance, and the save loads in a game restarted without a
  session with the mirror vehicles (`out/lab/20261102-213135`); with `content.model_key` off the save
  names 0x7D72C793 instead (`out/lab/20261102-213354`, FAIL).
* ✔ Model kinds and their keys: creature `crt` 0x2B978C46 / 0x40626200 (parts 0x40626000), cell `cll`
  0x3D97A8E4 / 0x40616200 (parts 0x40616000), UFO `ufo` 0x476A98C7 / 0x40656200, **vehicle** `vcl`
  0x24682294 / 0x40646200 and **building** `bld` 0x2399BE55 / 0x40636200.
* ✔ Vehicles and UFOs name their parts in the *same* group 0x40646000 (`Data/Spore_Content.package`: the
  4 sampled models of each kind name 13 to 31 part references with `model_part_refs`; the count of literal
  `60 64 40` bytes is lower, the group's 0x00 is usually a byte run); a vehicle design key
  {vcl, 0x40646200, X} resolves to a {bem, 0x40646200, X} record (the game's type mapping, as for `crt`).
  Building models name their parts in 0x40636000 (the base game has 224 parts of that group, none with a
  0xFE byte: a building part with one would be refused).
* ✔ The bem header of a vehicle, UFO and building model carries the three paint effect ids at byte 26 as
  a creature model does: 42 of the 285 vehicle, 32 of the 91 UFO and 17 of the 310 building models of
  `Data/Spore_Content.package` name a nonzero id there (the others are all 0: no layer painted); those
  ids are base game skin paints of `kBasePaintEffects` or have an effect record (0x00628C255 of a
  building model), except the 3 of the next point, so `ensure_model` checks and substitutes paints for
  these kinds too.
* ~ 3 paint ids that shipped vehicle, UFO and building models (and 14 shipped creature models) name in
  their base layer are in no paint prop and in no effect record: 0x791C8201, 0x7A2E9EB3, 0xDCAD3E09.
  `paint_known` takes them for unknown and shows a base game base paint instead (as 0.7.3.5 does for the
  creature models): a colour difference, never a refusal (all are base layers without a 0xFE byte, so
  `kBasePaintFallbacks` has an entry).
* ✔ A *cell* model's header is not the creature one: of the 44 cell models of `Data/Spore_Content.package`
  43 name an id at byte 26 that is neither a base game skin paint nor an effect record (19 distinct ids;
  the ids look like cell paints, which the game defines elsewhere), and the second and third dwords are 0.
  `paint_known` would take almost every cell model for one with an unknown paint, so cell paints are not
  checked.
* ✔ A model that names a part this game does not have faults in the *model bake*, at a different place per
  kind: the creature bake at 0x00441F3B (BUG-0452) and the vehicle/UFO bake at 0x0046C82A
  (`SporeCoop::ModelBake_PartProp_Null`, `mov eax,[edx]` where edx is the part's property object, prop
  0xAFFF3A14). Runtime: the guest of the two tests with `SPORE_FIX_OFF=content.all_kinds` faults 456 and
  467 times (civ, every frame the mirror is tried) and twice (space, once per mirror) in one run
  (`out/lab/20261102-202807`).
* ✔ Call sites (`content.all_kinds`): a civ mirror vehicle (`civ.cpp` `guest_state`: the civ's
  `GetDesignKey(VehicleDesignId(purpose, loco))`, then `CreateVehicle` with the checked copy's key; a
  design whose model cannot be built at all is created from a zero key, which the game fills with its own
  design of that purpose and locomotion: docs/re/civ.md#civ-content-all-kinds), a building of a city on a
  guest (`civ.cpp` `build_in_city`: `SetBuildingModel` reads the civ's design key itself, so a design
  whose model names ids this game lacks is left out and logged, nothing can be substituted for it), a
  host ship's mirror (`squadron.cpp`: the model key AND its parts, a substituted copy, else the local
  model of a ship of that empire as BUG-0323: docs/re/space.md#space-mirror-content).
* ✔ Not built by the mod: tribe huts, tools and outfits (a tribe's members are creatures and their
  outfits are creature parts of the species model, covered by the creature check of BUG-0452), a player's
  own puppet in Space (its key is the local key of an applied creation, already checked), the host's own
  vehicles and buildings (the host's game bakes its own designs itself).
* ? Not verified: the refusal path of a model whose id has no substitute (a part with 2 or more 0xFE
  bytes cannot be written into a fixture model in place); a paint of a pack in a ship or vehicle model
  (no pack in this install has ship or vehicle paints: the Creepy & Cute pack has creature parts and
  paints only); a key whose records are not in a package the mod can read (a baked resource): the model is
  built as it is and a warning is logged once.

## The own editor's price, the evolution request, the result message (2026-11-03, fix/w40-editor)
<a id="creations-own-editor-dna"></a>

BUG-0466, BUG-0457. GOG 2024, objdump of `SporeApp.exe` (dc04aee5) and lanes 6 / 7
(`tools/tests/coop_editor_sync.py`).

* ✔ (runtime) The guest's own editor (`open_own_editor`, no evolution tag) shows the DNA budget and the
  price of new parts (a mouth 25: 40 -> 15), but **the game never takes the price**: back in the stage
  GetEvolutionPoints was 40 again, no mod code wrote it (lab 20261103-141812).
* ✔ (disassembly) `SporeCoop::CreatureGame_HandleMessage` 0xD42E50, thiscall bool(this, u32 msg, void* data)
  ret 8: message 0x30C11C7 is an editor's result; data +0xC carries the request's +0x90, +0x18 the
  species key, **+0x34 the remaining DNA (int)**, +0x44 cancelled. Only the tags 0x12191CA (the Cell ->
  Creature editor) and 0x64AA168 (an evolution, not cancelled) go to 0x572620(this+0x5C, data), which
  keeps the result for the stage's return (state machine 0xD43DE0): 0xD44545 the species from +0x18,
  0xD445AA `SetEvolutionPoints` 0xD2E480 = (float) +0x34. ✔ runtime: the own editor's result had tag 0,
  remaining 15, cancelled 0 (lab 20261103-143345).
* ✔ The DNA value is the float 0x169E398: GetEvolutionPoints 0xD2E350 reads it, AddEvolutionPoints 0xD2E8A0
  adds, **SetEvolutionPoints 0xD2E480** (cdecl(float), plain ret) writes it (callers 0xD402CB, 0xD44222
  from cPlayer +0x10EC, 0xD445AA). After Submit the creature stage posts **0x90A03FDF** with +8 = (int)
  GetEvolutionPoints (0xD455FD: the editor's budget, the same message as the Cell editor's).
* Fix `creations.own_editor_dna` (coop.cpp h_CreatureGameMsg): the own editor's result (no evolution tag,
  not cancelled) sets the DNA to its +0x34 through the game; `core.dna_spend` sends the spend to the host.
* ✔ (disassembly) 0xD42E50 message 0x4471C60 (Creature mode, `this+0xDA` set) builds the evolution request
  (docs above, #creations-own-editor-items) and after Submit posts 0x5D02A72 {+8 the collected parts' count
  object} and sets **0x1686AF0 = 1** (`SporeCoop::CreatureEvolutionPending_flag`; read by 0xB5EB94 and
  0xCD00C0, cleared at 0xB5F19D). Push into the request's +0x70 vector: `SporeCoop::VectorU32_PushBack`
  0x454D30, thiscall(vector*, const u32*) ret 4.
* ? (runtime, lab 20261103-142443) A request built like that by the mod (`coop.vote evolve`) opened the
  host's editor through the vote; after an edit and done the host's DNA stayed 40 and its avatar key
  065CBE70 for 60+ s, with hearts over the nest: the evolution was not applied. `coop.vote editor` (all
  older editor tests) is the "edit a creation" editor for the host too: its result never changes the
  host's species (BUG-0457 not reproduced through it).

## The host's editor without a world reload: what the guest's game needs (2026-11-03, fix/w40-no-reload)
<a id="creations-evolve-in-place"></a>

BUG-0508. GOG 2024, lane 6, `tools/tests/coop_evolve_in_place.py --case cell|creature` (a guest without own
creations: it plays the host world's species, the case where the reload gave the guest's own avatar its body).

Until 0.7.3.6 every host editor inside a stage (`on_mode_change` "evolved") marked every guest `needs_world`:
`follow_phase` saved the host's game (MessagePost 0x1CD20F0) and sent it, the guest went stage -> galaxy menu
(GalaxyGameEntry 0x02CCD1D2) -> LoadGame -> stage (lab 20261103-173049 Cell: 3 s in the menu;
20261103-173315 Creature: menu + LoadGame, 4 s). What that reload carried, checked one by one:

* ✔ (runtime) **The host's puppet**: not the reload. The host's creation bundle (share_own, every 2 s) reaches the
  guest before the world, is registered under a content key (0x7C......) and under the host's key at priority 2000,
  and rebuilds the puppet (Cell 7C76F89F 'Inplacecell', Creature 7C530FCB 'Burpee') with or without the reload.
* ✔ (runtime) **The guest's own avatar** (a guest that plays the world's species): the reload gave it the host's
  new species (the save's avatar). Without it the guest kept the pre-editor body (Cell 4DA56CA5, Creature 065CBE70).
  Now `creations.follow_evolution`: when the host's bundle changes from the key the guest plays (or played before
  the vote's editor) to a new one, the guest's `mine()` follows it in this stage world (Cell: player model and
  the level rebuild of apply_own_cell, 4DA56CA5 -> 291431B5; Creature: SetSpecies, 065CBE70 -> 29143508, the
  ability bar rebuilt by bar_tick). A guest with own creations plays its own and is not touched.
* ✔ (runtime) **The world's player species** (cSpeciesManager +0xA4, a 12-byte ResourceKey read by
  `cSpeciesManager_PlayerSpecies` 0x4DF490 -> GetSpeciesProfile 0x4DF5C0 on every call, the key used when the
  asked key's instance is 0): the host's game has the new species there right after the editor (291433C0 while its
  avatar was still 065CBE70); a reloaded guest had it from the save; in place it stayed 065CBE70. It is read by
  BaseMaxHitPoints (the brain level's HP), IsPlayerSpecies (relations) and the ability bar's slots past the
  avatar's own (docs/re/creature.md). The guest now writes the host's new key there when it still holds the
  host's previous one (in a Creature frame, the key resolvable): 29143508 on both (lab 20261103-174221).
* ✔ (runtime) **The host's own avatar** takes the evolved species only with a save of the game: without the
  share's save the host played 065CBE70 for 2+ minutes after its editor although +0xA4 was 291433C0 and the
  new creation was in its My Creations (lab 20261103-173652); with the share's save (0.7.3.6) or the save the host
  now makes in place (`world::save_game`, not sent) the avatar became the new species 0.6-1.7 s after it
  (20261103-173315, 20261103-174221). ? Why the save applies it (the stage's return 0xD43DE0 applying the stored
  result, a mode round trip inside the save, the game's own autosave after the editor) was not looked up.
  ~ Inferred: a host whose share save failed or was skipped would play its old creature (BUG-0457's report?).
* ✔ (runtime) **A cinematic after every Creature evolution**: ~10 s (`busy=cinematic,input_lock,paused`, share
  wait `cinematic`), the evolved avatar is a hatchling (age 0, half HP: 5/5) for a few seconds after it, then
  age 1 (10/10). So neither "a cinematic played" nor "the age changed" marks a migration.
* ✔ (BUG-0019) **The migration** (player property 0x514A219 = 1 set by CreatureGame_AfterEditor 0xD40FA0 when the
  stage's DNA crossed a brain threshold, CRG_SpeciesMigrate, age 0 until its caption): the guest's game only gets
  it from the host's save made after the caption. Kept: the host reads the property after the BUG-0019 wait; a
  value above 0 that was not there before the editor sends the world as before ("evolved: X gets the world (a
  migration started)"). Not run in place.
* ✔ (BUG-0232) The per-guest cinematic wait is unchanged: the in-place decision is taken where the share would go
  out (after `share_wait::hold`), so it waits as long as the share did.
* ✔ (runtime, detector) NPC proxies, nests, eggs: the host's NPCs do not change species with its evolution;
  the detector (SPORE_DETECTOR=20, 4 comparisons in 20261103-174221) found only the known `gameplay_marker`,
  `game_plant`, `fruit` signatures, no `model:creature`; Cell (5 comparisons, 20261103-172813): one known
  `guest_only:cell` (BUG-0480).
* Cell: the host's own cell follows its editor without a save (its player model 4DA56CA5 -> 291431B5 in place).
* Kept as before (world sent): a guest in another world or stage (its latest state), a guest of an older
  SporeCoop (no CAP_VERSION), a Creature guest whose reported avatar species is still the host's pre-editor one
  30 s after the decision (the apply failed or `creations.follow_evolution` is off there), a migration.
  The decision is taken with the stage's adapter: `on_mode_change` runs before `g_adapter` / `g_world` follow the
  new mode (the first version read the editor's null adapter and kept every guest on the reload).

### Why the guest must be ready for the host's editor (the vote)

`h_Submit` holds the host's editor request until every player pressed "I'm ready", 60 s, or "Start now"
(docs/09-coop-design.md). It does three things: (1) every guest's own editor opens with the host's ("evolving
together": the guest's only editor turn in the stage, its DNA spent there, BUG-0466); (2) the host's game, which
simulates every NPC, stops while it is in its editor: guests in the stage then play on alone (BUG-0205 away
state) and a guest in combat would lose its NPCs' state; (3) before this change the reload after the editor
would have thrown a guest out of whatever it did, so it had to be at a safe point. With the reload gone only (1)
and (2) remain. Not changed here: dropping the wait would open the host's editor while a guest fights, and the
guest's own editor would open alone later (BUG-0318 timing, BUG-0205 away, the same vote); "Start now" and the
60 s limit already let the host go without a slow guest. A possible relaxation (the host's editor at once, the
guest's own editor offered as a button while the host is away) is a design change, not clearly safe: BUG-0516.
## The host's evolution in the Creature stage reaches the guest (2026-11-03, fix/w40-cell-evo)
<a id="creations-host-evolution"></a>

BUG-0457. GOG 2024, lane 4 (`tools/tests/coop_editor_sync.py --case host|host2`).

* CORRECTION (2026-11-03, fix/w40-cell-evo): the `?` of #creations-own-editor-dna ("a request built like
  that by the mod: the evolution was not applied") was the test's drag: the part at the palette's first
  column, row y 170, is locked in the host's evolution editor (uncollected parts are locked there too), so the
  host pressed done on an unchanged creature. Dragging the unlocked mouth (y 780) the evolution is applied:
  GetEvolutionPoints 40 -> 15 after the editor, the avatar's species 065CBE70 -> 29141F13 'Burpee' (lab
  20261103-160241, 20261103-160839), the stage's return applying the result as 0xD44545 / 0xD445AA describe.
  `coop.vote evolve` is a working evolution request.
* ✔ (runtime) Every evolution gives the host's species a **new key** (065CBE70 -> 29141FE7 -> 29141FEC in two
  evolutions in a row, lab 20261103-161211), saved in its My Creations: share_own sends a bundle with its
  records, the guest registers it under a content key (0x7C...... from owner + bundle id, new per version) and
  the host's world key 29141FEC as 0x7D...... (world package), rebuilds the puppet (appearance_changed ->
  despawn -> spawn with the new profile). The guest's puppet species = the bundle key with the host's creature
  name, in every run. ~ The screenshots (out/lane4/shots/editor_sync_host_on_guest.png, _self.png) show a red biped
  for the host on both games (by eye only).
* ✔ (disassembly) 0xD42E50 message 0x4471C60 (posted by 0xE45E0F at the end of the mating scene) builds the
  request only when `this+0xDA` (creature game base +0xDE) is set; it is set at 0xD2C709 on message
  0x287259F6 with data+0xC == 0x6455B55 (the mating-call command), cleared in the constructor 0xD3BA3F.
  ~ superseded (2026-11-08): see the CORRECTION below and docs/re/creature.md#creature-mating-call.
  CORRECTION (2026-11-08, fix/w46-g4-tests, Ghidra static): 0xE45760 (where 0xE45E0F lies) is the Timeline UI's handler
  (shown by 0x6256B62; its button 0x446E560 or Esc posts 0x4471C60 after 500 ms), not the end of the mating scene;
  0x6455B55 (handler 0xD2C570) is enabled only when avatar vt 0xD8 == 4 or after CRG_BrainUpgrade4 and posts 0x5120262
  (the timeline): ~ the stage-end evolve button. So the +0xDE / 0x64AA168 request is the end-of-stage editor; the
  mating editor is 0xD3C650 with tag 0x12191CA (also the Cell -> Creature editor's tag).
  The stage's return 0xD43DE0 applies a stored result (this+0x60) only when it comes back from the editor
  modes 0x1654C06 / 0xDBDBA1 (0xD44442).
* ? Not reproduced: the report's "previous version". The same-key path (a key-only bundle of a stage species
  edited in place, the guest's species manager keeping its cached profile of that key, §2.1) did not happen
  here: the evolution never kept the key.

## Save areas of My Spore Creations and the settings window (2026-11-03, fix/w40-misc)
<a id="creations-save-areas"></a>

* ✔ The app's init (`App::cAppSystem::Init` -> 0x6B3760, GOG 2024) makes the save areas with
  `Resource::Paths::CreateSaveAreaDirectoryDatabase(dirID, name, &db, areaID)` + `RegisterSaveArea(areaID, db, 0)`:
  dir id 0xA0214B = Documents\My Spore Creations: Pictures 0x11AC196, Movies 0x11AC197, Animations 0x11AC198
  (names localized, LocalizedString 0x19F76D11 / 0x5CA8D99, 0x5CA8D98, 0x5CA8D9A); dir id 0xA02151 = AppData\Spore:
  Games\Game0 0x4729A47, Preferences 0x11AC192, EditorSaves (packed) 0x11AC199..0x11AC19B, 0x90368EA0/A2/A3,
  0x86CA01C9, CityMusic 0x500EFC6, Cache / Server (Pollination.package) 0x11AC19C / 0x11AC19D, Planets 0x31389B5,
  RigblockInfo 0x49A3D83, GraphicsCache 0x11AC1AC. A failed create leaves the area unregistered:
  `Resource::GetDatabaseByID(id)` (= Paths::GetSaveArea) returns 0.
* ✔ The game settings window's builder (`SporeCoop::GameSettings_Build` 0x602070) calls
  `GetDatabaseByID(0x11AC197)->vt 0x28` (the folder path shown in the window) without a null check unless App
  property 0x61B67B6 is true; other users of 0x11AC197 (0x63B940, 0x61B730 the video upload) check for null.
* ✔ Runtime (lab, 2026-11-03): with the profile's `Documents\My Spore Creations` replaced by a plain file, the
  three areas are 0 and Options -> Settings in the galaxy menu faults at 0x6025A9 reading 0, the players' BUG-0506
  signature. Vanilla behaviour: without a `-sporekit-profile` SporeKit does not touch the Documents path (the players
  ran with "profile own"), so the cause is the players' Documents folder (missing, redirected or blocked by
  Windows' controlled folder access: inferred, not seen on their PCs).
* Fix (gamefixes.cpp, `game.save_areas`): before the builder runs, a missing area of the three gets a fallback
  directory database in AppData\Spore\<name> (dir id 0xA02151), made and registered as the init does.

## Save areas of a ru-ru install, the editor's backgrounds (2026-11-03, fix/w40-misc)
<a id="creations-save-areas-locale"></a>

GitHub issue #190 (BUG-0506), a follow-up of #creations-save-areas.

* ✔ Static: `App::cSporeApp::Init` reads `HKLM\Software\Electronic Arts\SPORE\PlayerDir` (default
  "My Spore Creations") and `AppDir` (default "Spore") and gives them to cAppSystem vt 0xC; dir id 0xA0214B (the
  Pictures / Movies / Animations save areas) is Documents\<PlayerDir>. The ru-ru Steam install writes PlayerDir
  "??? ????????" (the issue's InstallScript.vdf: the Russian name lost in a code page).
* ✔ Runtime (lane 9, 2026-11-03): with the bottle's `playerdir` set to "??? ????????" the game made none of the three
  areas (GetDatabaseByID 0x11AC196 / 0x11AC197 / 0x11AC198 all 0 in the galaxy menu) and no folder of that name.
  So the localized subfolder names are not the cause; the PlayerDir that cannot be a folder name is. Inferred: the
  ru-ru folders under My Spore Creations (localized names) that the reporter saw were made by other code (creation
  PNGs), not by these areas; switching the game to English fixed it because the installer then writes a valid
  PlayerDir. Not checked: which code makes those localized folders.
* ✔ The editor's play-mode backgrounds (`SporeCoop::PlayModeBackgrounds_LoadPictures` 0x633750, caller 0x633890)
  call GetDatabaseByID(0x11AC196 Pictures)->vt 0x5C without a null check: a read of 0 at 0x633765 when a Cell editor
  opens (the issue's 0x513765 is the same instruction in an image loaded 0x120000 lower; GOG 2024 0x633765 here).
  Reproduced in the lab with the save areas missing (coop_save_areas_editor.py, fix off).
* Fix: the fallback (`game.save_areas`) now runs right after the app's init made the areas (hook on
  `SporeCoop::SaveAreas_Init` 0x6B3760, called once by cAppSystem::Init, after coop.dll is loaded), with a log line of
  the three areas (`save areas after the game's startup: Pictures=... Movies=... Animations=...`); the first frame
  checks once more when the hook did not run (hot reload), and the settings builder keeps its check. Pictures,
  Movies and Animations are the only areas of dir 0xA0214B (the folder AnimatedAvatars on disk is made elsewhere,
  not looked at).

## The own creature's species key after an evolution editor (2026-11-03, fix/w41-creature-left)
<a id="creations-evolve-key"></a>

BUG-0517. GOG 2024, Ghidra and lane 9 (`coop_evolve_in_place.py --case creature --nosave`, suite `evolve_key`).

* ✔ (Ghidra) The stage's return 0xD43DE0, back from the editor modes 0x1654C06 / 0xDBDBA1 with a stored result
  (this+0x60, set by the result message 0x30C11C7 for the tag 0x64AA168), calls `0x4DFBC0(cSpeciesManager, avatar
  +0xB20 profile, result +0x18 new key)`: the avatar's species profile object is reloaded IN PLACE with the new
  species (0x4D4F70), both keys map to it, and the world's player species +0xA4 becomes the new key when it was the
  old one (0x4DF380). Then avatar vt 0xAC, the normalizing scale, SetEvolutionPoints(result +0x34), and vt 0xAC on
  every creature of the avatar's profile (its family). Nothing writes the creatures' own key +0xB28.
* ✔ (runtime, lab 20261104-000929, switch off, no save) After the editor the host's avatar had the new profile
  but +0xB28 = 065CBE70 (the pre-editor species) and kept it: every reader of +0xB28 (the mod's state, trace,
  evolve_inplace's check: the guest got the world after 30 s after all) saw the old species. A save writes the
  key (0.6-1.7 s, #creations-evolve-in-place); a host alone never saves then.
* `creature.evolve_key` (coop.cpp evo_key_tick): within 60 s after an evolution editor, when the avatar's profile
  key (+0xB20 -> +0x504) differs from its +0xB28 and +0xB28 is the pre-editor species, every creature with the
  avatar's profile and that key gets the profile's key (6 creatures in the lab: the avatar and its family); the
  host's in-place save of BUG-0508 is then skipped. Any role, also without a session (~ not run alone in the lab).
  `coop.evokey [nosave|save]` prints `keys_set=` and turns the host's in-place save off for a test.

## A guest's own creation in a new world; a guest's Cell parts and their twins (2026-11-04, fix/w41-cell-left)
<a id="creations-guest-other-world"></a>

BUG-0345 ("the guest spawns in the Cell stage with its previous cell creature"), BUG-0446.

* ✔ (code) Where it is chosen: `creations::mine(kind)` (creations.cpp). An explicit choice (choices.ini, the co-op
  window) wins; without one **a guest plays `g_opts[kind].front()`, the newest own creation of its My Creations
  (EditorSaves.package)**, in any world, also one it never played; only a guest without own creations plays the
  world's species (and follows the host's evolution, BUG-0508). `apply_own_cell` then swaps the guest's avatar
  5 s after each Cell load (RebuildLevel, "own cell is now ... (level rebuilt)"), `apply_own_avatar` the
  creature. The host has had the opposite rule since BUG-0344 (`creations.host_world_species`: the world's
  species unless chosen in this stage world). So "the old one comes back" is the design (every player keeps its
  own creature, coop_creations.py), not a lost choice: the previous game's cell is the newest Cell creation in
  the player's My Creations.
* ✔ (code, logs) The DNA: the Cell parts states are the world's (`S+0x34`, docs/re/cell.md#cell-parts-shared),
  not the creation's: a guest's own cell does not bring its parts, and CollectPart adds no food. The guest's
  jump on joining (`dna: food 24 -> 170 cause=meal:255+146`) is the host's shared total applied to the guest;
  the host's "+68 / 100 DNA" were the guest's meals (BUG-0510, fixed in 0.7.4 by the 1/N pace). Not seen: any
  DNA from the parts of an own creation.
* ~ superseded (2026-11-04): see the decision below. Not changed (a design decision for the owner, BUG-0345 stays open): (a) a notice on both sides that a guest
  plays its own creation from My Creations; (b) a guest's default is the world's species and its own creation
  only by choice (as the host since BUG-0344): this flips `coop_creations.py`'s feature; (c) a host setting.
* ✔ (runtime, BUG-0446, `coop_parts_shared.py --from-cell --guest-cell-part`, lane 4) A Cell part the guest
  collects reaches the host's game (`parts.shared_cell`, BUG-0467) and so the host's live Cell -> Creature start
  unlocks its creature twin; the guest that loads the host's world has it too (part 4, twin 32AC9620, both
  IsUnlocked: lab 20261104-022114). With `parts.shared_cell` off neither game has the twin (lab
  20261104-022323). Part index -> twin: table 0x1483DD8 `{part, cell item}` then 0x1485FE8 (#creations-cell-twins):
  2 FE534766, 3 3A3C49A5, 4 32AC9620, 5 B70894B6, 6 4908E576, 7 C5744537, 8 1610AD94, 9 DEF1C7FF, 10 30E66572,
  11 02B3EDDB 7E262CF0 BE830BDE; parts 0, 1 and 12 have none.
* Decision (orchestrator for the owner, 2026-11-04) and fix `creations.guest_world_species` (BUG-0345): a guest plays
  its own creation by default only when it chose it (the co-op window, choices.ini: holds in every world) or
  already played it in THIS world; else the world's species, as the host. "Played in this world": our folder's
  `SporeCoop\worlds.ini`, `[creature]` / `[cell]` `<world crc> = <creation>` (the world crc is modes::current_world,
  the crc32 of the planet file name), written when the guest's avatar has its own creation in that world, and by
  the guest's own editor (its result is recorded for the world instead of becoming a choice for every world).
  The first time per session and world a guest plays its own creation, every game gets the notice "<name> plays
  its own creature" (or cell). Off: the newest own creation in any world (0.7.4). Test commands: `coop.creations
  unchoose <kind>` (no choice), `coop.creations worlds [forget]` (the record of this world).
  Lab pitfall: worlds.ini lives in each lane's guest profile; a test that needs the guest's own creature
  chooses it and restores the profile (tools/tests/creations_state.py), so no test depends on another's order.

## cPlayer fields by name, the stages done, the time of day (2026-11-04, fix/w43-detector2)
<a id="creations-cplayer-fields"></a>

* ✔ (Ghidra, GOG 2024) the cPlayer serializer table (0x1350CA0; cPlayer = cGameNounManager +0x74) names its fields:
  +0x38 mOneTimeEventFlags, +0x698 mFlags, +0x10E8 mpCRGItems, **+0x10F0 mCurrentGoalProgress, +0x10F4
  mGoalProgressTotal** (the stage's progress bar), +0x10F8 mUniqueGameID, **+0x10FC mCellConsequenceTrait, +0x1100
  mCreatureConsequenceTrait, +0x1104 mTribeConsequenceTrait, +0x1108 mCivConsequenceTrait, +0x110C
  mSpaceConsequenceTrait** (the card each finished stage gave: 0 = the stage not done), +0x111C mGameEventRecord,
  +0x113C mSelectionGroups, +0x1150 mSelectedCityHallKey, +0x115C mSelectedVehicleKey, +0x1168 mSelectedUFOKey, +0x1178
  mCapitalCityPos, +0x1184 mStarsVisited, +0x1198 mStarsKnown, +0x11AC mWormholesUsed, +0x11C0 mPlanetData, +0x11D8
  mPlayerSpecificEmpireData, +0x11F0 mHasCheated, +0x11F8 mSpacePlayerWarData, +0x1214 mPlayerCaptureProgressStars,
  +0x1228 mEmbassies, +0x1244 mThemeID, +0x1248 mDifficultyLevel, +0x124C mMaxPosseSize, +0x1250 mTempPosseCount, +0x1258
  mSoothingSongTimer, +0x1278 mSocialTraitProgress, +0x127C mCombatTraitProgress, +0x1280 mPirateUFOModelKey, +0x128C
  mTotalTimeInCVG, +0x1290 mInitCaptainKey, +0x129C mAdventuresCompleted. (The four dwords +0x10FC..+0x1108 the editor
  request copies, #creations section 1.2 area, are these traits.)
* ~ (runtime, lane 2, tribe fixture, both games) traits 0,0,0,0,0, progress 0 of 5: the fixture was started at the Tribe
  stage (no earlier stage played); ? the trait ids of played stages are not read yet. The detector's `All:state:stage_done`
  (BUG-0577) compares done / not done per stage.
* ✔ (Ghidra) `Simulator::cTimeOfDay::Get` 0xBC3220: the singleton [0x168AA6C]; +0x24 the day's length (s,
  SetDayDuration 0xBC29A0; 960 s on the tribe fixture at runtime). The sky the mod shares (MSG_WORLD_TIME) is the planet
  context's orientation (`TimeOfDay_GetObject` +0x10, docs/re/space.md): the detector compares both (`All:state:time_of_day`,
  `All:state:day_length`, BUG-0579).
## A part or paint the other game lacks: the blocks, the shade, the lookalike part (2026-11-04, fix/w43-content)
<a id="creations-lookalike"></a>

BUG-0559 (class BUG-0424). GOG 2024, lanes 9 / 10 (`tools/tests/coop_content_lookalike.py`: Carol's lane without
`bp1content/BoosterPack_01.package` and `Data/Spore_Pack_03.package`), Ghidra, the game files' index.

* ✔ **The blocks are the species data, not the model.** A species' `creaturedata` record (0x0F43029A, the game's
  cache of what it derived from the model, §1.1) is a second copy of the model: its header names the three paint
  effects (the same 12 bytes as the bem header's byte 26, here at byte 36) and its body names each part as
  `00 60 62 40` + the part id **without byte-run packing** (33 entries for the 33 parts of Tiger Horse) followed by
  the part's data with float boxes. The host sends its own creaturedata with each species of its world that is one
  of its own creations (`kOwnSpecies`, BUG-0017: the 0xD2C361 desync). The 0.7.6 guest rewrote the part ids of the
  bem only: its game built the host's species from a creaturedata naming parts it lacks and **drew each such part as
  a box** (runtime, lane 10: the host's family and pack members made of orange boxes of each part's size, the
  model the game reads (`coop.creations partlist`) had no unknown part; the same substitute parts put into the
  host's model directly (no pack part anywhere) are drawn normally: run `CONTENT_SWAPS=08504962=CE3E4186,...`).
  No fault: the bake survives a part id it cannot find in creaturedata (the bem's unknown id faults at 0x41F3B).
* ✔ **The shade is a paint check that did not know the base game's cell paints.** The host's creature kept its
  Cell stage paint `skinpaint_cell_stripes` (0xE4C02CCE, paint prop 0xD0654338 group 0x406A0200 of
  `Spore_Game` / `PatchData`). That effect is compiled into the base game's effect directory (type 0xEA5118B0
  0xBAFC5CA1, groups 0x40450200..02) and has no 0x497767B9 record, and `kBasePaintEffects` (111 creature skin
  paints) did not list it: every game, also one WITH all packs (Bob and the host itself, `paints_fb=1`), took it
  for unknown and painted the base layer `skinpaint_base_blankShiny` (shiny plain orange in the test). Observed
  in the player's guest log too (paint E4C02CCE "unknown here", "a base game paint" fallback).
* ✔ `Swarm::cEffectsManager::GetDirectoryAndEffectIndex` 0xA6D750 (thiscall(manager, id, group) ret 8) is the
  lookup the game's effect creator makes (EffectWorld::CreateEffect 0xA71300 gives up below 0): the effect
  directories at manager+0x2C..+0x30, each with a hash map at +0x68 keyed (id, group), the answer
  `(directory << 24) | index` or -1. With (id, 0) it finds 0xE4C02CCE on every game and the pack's 0xC78AAED4 only on
  a game with the pack (runtime lane 10). `paint_known` asks it first (`content.lookalike`).
* ✔ **The resource manager's database list**: `RM+0x2C` points to the head pointer of a singly linked list of
  nodes `{next, Database*}`, highest priority first (GetDatabaseList 0x8E0380 and FindDatabase 0x8DE620 walk it,
  probing `OpenRecord` vt 0x34(key, 0, 1, 6, 1, 0)). A `DatabasePackedFile`'s GetLocation (vt 0x28) is its file.
  The mod reads the indexes of these files itself to list every part prop this game has (`catalogue`; the first
  package with an id answers, as FindRecord does), once per session at the first part it lacks: runtime (lane 10,
  without Creepy & Cute) `this game has 503 parts of group 40626000 (33 packages, 0 unreadable, 16 ms)`.
* ✔ **A part prop's property list** (type 0x00B1B104): an array iff `flags & 0x10` (count, item size, items);
  strings (type 0x12 / 0x13, flags 0x0D) are a length in characters and the characters; fixed types 0x01 1,
  0x09/0x0A/0x0D 4, 0x20 16, 0x22 0x208, 0x30 8, 0x31..0x34 16, 0x38 56, 0x39 24 bytes. All 2839 part props of
  the four part groups of the GOG 2024 install parse with this rule. CORRECTION (2026-11-04, fix/w43-content):
  `tools/part_substitutes.py` treats `flags & 0x1C` as an array, so a string with flags 0x0D was read as an
  array and the record dropped (6 of the 622 creature part props of the three packages it reads; the Creepy &
  Cute table was generated without them). The bounding box is 0x1CBB2F62 (type 0x39, six little endian floats).
* ✔ **The lookalike part** (`content.lookalike`, `mods/coop/net/partprops.*`): a sending game adds the property
  list of each part its creation's models name to the bundle (records {id, 0x00B1B104, 0x7C0DE5C1}: a group no
  game resource has, taken out before anything is registered; a 0.7.6 receiver would register them under that
  group, which nothing asks for). The receiving game, for a part it lacks, picks among the parts it has the one
  with the same role set (0xB00F0FXX) and as many 0xFE bytes (it is written in place), the nearest ability levels,
  ranks and cost (the weights of the Creepy & Cute table) and the nearest size (3 per doubling of the box
  diagonal); none of that role: the 0.7.6 chain (the Creepy & Cute table, then a base detail). Runtime: the
  host's foot of Spore_Pack_03 (0xF54F0B90, on no table) became the base foot 0x7F815C91 on Carol; with the switch
  off it became the fixed detail 0x0330D834 (the creature lost its feet on that game). The parts of Creepy & Cute
  mostly get the table's choice; one detail differs (0xC61D94A9: 0xE788026D instead of 0x0330D834).
* Fix `content.species_data`: the ids substituted in the bem (parts and the three paints) are substituted in the
  creaturedata of the same bundle; a creaturedata that still names a part this game lacks is left out (the game
  computes one). `coop.creations partlist <key>` prints each part of the model the game reads with its role here
  and `species_data=<parts> species_data_unknown=<lacking>` of the creaturedata the game finds for that key.
* ? Not verified: the lookalike choice for cell and UFO parts (the same code, no test); vehicles and buildings
  (`ensure_model`, no bundle and so no description: the 0.7.6 tables); an animation only the missing part has.
## The Creature evolution editor's DNA budget after a held request (2026-11-05, fix/w43-crashes)
<a id="creations-creature-editor-budget"></a>

BUG-0581 (not a bug). The `?` of docs/re/cell.md#cell-editor-budget (a held Creature request may lose its budget
message 0x90A03FDF the way BUG-0560 lost the Cell one): ✔ checked with recorded runs of `coop_editor_sync.py --case
host|host2`, where the host's evolution request waits for the vote (`vote active: ... wants to evolve`) before its
editor opens: a mouth (25 DNA) took the host's DNA from 40 to 15 and, in the second evolution, from 55 to 30 (lab
fix/w40-cell-evo 20261103-161211, rel/0.7.4 20261103-204638), so the editor started from the stage's DNA, not from
a config start budget, whatever the held post did. GetEvolutionPoints reads the same value inside the editor (40 -> 40
while the part is bought: the editor keeps its own count until done, the result's +0x34 then sets it).
? Not looked at: where the Creature editor takes its start budget (OnEnter or the stage's DNA); no re-post needed.

## A guest's choice holds only in its world (2026-11-06, fix/w46-creature-p0)
<a id="creations-choice-world"></a>

BUG-0638. ✔ (the report) A guest with an explicit creature in choices.ini (chosen in another world two days before)
was in its own Cell editor when the host entered Creature; it never got the host's Cell -> Creature editor (the one
that would have replaced the choice), and after the load `mine()` returned the old choice: "a species from another
world". The world crc (`modes::current_world`, the save's name) is the same for the Cell and the Creature stage of a
world. Fix `creations.choice_world`: a guest's choice of a creation holds only in a world whose worlds.ini record is
that creation; a choice is recorded for the world it is made in (as playing it records it, BUG-0345). In another
world the guest's default applies (this world's record, the host's evolved species, the world's species). "The
world's own" still holds everywhere. Lab: the guest's swap to the old choice came 25 s after the load
(20261106-230447), 3 s in the report.

## The species manager's profile map, and the host's keys on a guest (2026-11-07, fix/w46-p4-creature)
<a id="creations-species-map"></a>

BUG-0200. GOG 2024, Ghidra (out/ghidra-2024).

* ✔ (decompiled) `cSpeciesManager` +4 is a hash map ResourceKey -> `cSpeciesProfile*`: buckets at mgr +8,
  bucket count at mgr +0xC, bucket index `(instance ^ group) % count`, node `{instance, type, group, value,
  next}` (0x14 bytes; value at +0xC, next at +0x10). Find: 0x4E0FF0 thiscall(map, iterator* out, key*) ret 8;
  operator[] (insert an empty node): 0x4E05D0 thiscall(map, key*) ret 4 -> &node->value; lookup with reload:
  0x4DF740 (returns null for a node whose value is null; reloads a profile whose +0x53C version is 0 from its
  +0x504 key through 0x4D4F70 / `cEditor::LoadCreatureData`).
* ✔ `GetSpeciesProfile` 0x4DF5C0: key instance 0 and mgr +0xA4 zero -> null; else the map's value; none ->
  (instance 0: the key at mgr +0xA4, the player species) a profile is made when 0x4DA400(key) says the key
  exists: `new cSpeciesProfile` (0xA18 bytes, ctor 0x4D3E30(key, 0): +0x504 / +0x510 the key, +0x51C and
  +0x52C two empty string16 {begin, end, capacity}) stored by operator[].
* So the profile a key gets is whatever its node holds: nothing in the game checks that the profile's own key
  (+0x504) is the key it is stored under. The co-op guest (`creations.host_key_alias`, creations.cpp
  alias_tick) stores, for each host creation it registered under a content key of its own (0x7D......), that
  key's profile in the node of the host's key: the save's herds and nests of the host's creature, and the cards
  the game makes from them, are the host's creation. The node's earlier value (the guest's own creation of
  the same id, or null) goes back at the session end. `coop.creations speciesof <hex>`: the profile the game
  gives for a key, its own key and the model (bem) the game finds for that.

## The held Creature evolution request keeps the stage's budget (2026-11-07, fix/w46-p4-creature)
<a id="creations-creature-held-budget"></a>

BUG-0581, BUG-0457. GOG 2024, lanes 4 / 5 (`coop_editor_sync.py --case host|host_late`).

* ✔ (runtime) While the host's evolution editor is open the game's DNA (GetEvolutionPoints) stays at the stage's
  value (40 -> 40 with a mouth bought); back in the stage it is the result's remaining budget (0xD445AA): 40 - 25 =
  15 with the request held by the vote, 6 of 6 runs. So the creature editor's budget does not depend on the
  0x90A03FDF post the vote delays (unlike the Cell editor, docs/re/cell.md#cell-editor-budget).
* ✔ (runtime) A guest that stays in its own editor while the host evolves gets the host's new bundle there; back in
  the stage its game builds the host's puppet from the host's new creature (the model record the game finds for the
  puppet's species = the host's, `coop.creations bem` / `speciesof`). BUG-0457 not reproduced that way either.

## Content of the host's designs: descriptions, buildings, the model audit (2026-11-08, fix/w46-k2b-content-b)
<a id="creations-k2b-design-content"></a>

BUG-0725 / BUG-0726 / BUG-0727 / BUG-0728 / BUG-0730 / BUG-0731, children of the content class BUG-0424. The class's one
method stays `creations::ensure_model` (every model the mod makes the game build).

* ✔ (code) Before: `add_part_descs` added descriptions for creature, cell and UFO bundles only (the key's type), the
  host's design answers (BUG-0647 vehicles, BUG-0670 buildings, BUG-0724 ships) went without them, `apply_own_design`
  dropped what came and `ensure_model` substituted without descriptions: a lacking part became the fixed fallback of its
  kind (kBasePartFallbacks; vehicle 00046BAE in lab 20261108-032319). Now every bundle carries the descriptions of the
  part group of its model kind (vehicle and UFO parts share 0x40646000, buildings 0x40636000), every received description
  is kept for the session by part id (`g_rx_descs`, at most 4096) and ensure_model's substitution uses them
  (`content.design_lookalike`). Order in Civ: a building is first built from the guest's copy of the design (no
  description yet: the fixed fallback for a second), then the BUG-0670 sweep re-keys it to the host's design with the
  lookalike.
* ✔ (code, runtime lab 20261108-032432) `allow_copy = false` (buildings: SetBuildingModel reads the design key itself)
  refused any model with a lacking part, a rule of the first BUG-0469 version (a copy under a key of ours). With
  `content.model_key` the copy answers the model's own key, so such a caller builds it too (`content.building_copy`).
* Test hooks: `coop.creations lack <id> | clear` (the mod's checks, substitutes and lookalike search treat a part this
  game has as lacking: one lab lane has one install for both games; the game itself still has it, so no bake fault can
  show), `mparts <kind> <inst>` (the part ids of the model the game reads; `!` lacking, `+d` described), `looks` (the
  lookalike choices), `objmodels` (every placed object's model key at object +0xC4 and a city's three decoration keys
  at +0x528, the package that answers each and its lacking part ids: the audit test content_audit_<stage>).
## One builder for the mod's editor requests, checked against the game's (2026-11-08, fix/w46-k2b-content-a)
<a id="creations-editor-request-builder"></a>

BUG-0720, BUG-0721 (class BUG-0431). GOG 2024, Ghidra; test `tools/tests/coop_editor_request.py` (suite
`editor_request`).

* ✔ (decompile) `EditorRequest_ctor` 0x5A9140 leaves +0xC = -1, +0x10..+0x18 = 0, +0x1C = the game mode
  (IGameModeManager vt 0x38), bytes +0x34..+0x38 = 0, **+0x39 = 1**, +0x3A = 0, **+0x3B = 1**, **+0x3C = 0**, +0x3D = 1,
  the four string slots +0x40..+0x5C on the static empty strings, +0x64..+0x6F flags (+0x6D / +0x6E = 1), the vector
  +0x70..+0x78 empty, +0x84..+0x98 = 0. The creature stage's evolution request (CreatureGame_HandleMessage 0xD42E50,
  message 0x4471C60, Creature mode, `this+0xDA` set) then sets +0xC 0x465C50BA, the species (0xC0BD60), +0x90
  0x64AA168, +0x94 the collected parts (0xB5FAB0), bytes +0x34/+0x36/+0x37/+0x38/+0x39/+0x3B = 0 and +0x3C/+0x3D =
  1, and pushes cPlayer +0x10FC, +0x1100, +0x1104, +0x1108 (the consequence traits, #creations-cplayer-fields) into
  +0x70 (0x454D30). So against the constructor it changes **+0x39 1 -> 0, +0x3B 1 -> 0, +0x3C 0 -> 1** and fills the
  vector. Before it builds the request it lifts the time pause 0x4BF38A8 when its count is above 0
  (`cGameTimeManager::GetPauseCount` 0xB321E0 via 0xAD70D0, then Toggle 0xB32390).
* ✔ After Submit it posts **0x5D02A72** (a 0x40-byte message, +8 = 0x596E60(the collected parts)): handled by
  `cEditor::HandleMessage` (0x592BB2: data +8 against the list of `editor+0x3AC`) and also posted by 0xD3C650
  (+0x27C) outside the evolution; ? what the editor shows with it is not seen. Then byte **0x1686AF0 = 1**: read by
  0xB5EB94 (FUN_00b5eae0: with it, or with the mode manager's switch pending `+0x28`, the per-frame stage update
  skips its mode-specific part) and by `cTribeInputStrategy::SetHoverObjectCursorAndRollover` 0xCD00C0; written also
  by 0xCD2266 / 0xCF5ABA (Tribe) and cleared at 0xB5F19D. A transition flag: between Submit and the editor the mode
  manager's pending switch has the same effect on 0xB5EB94.
* The mod's requests (`open_own_editor`, `coop.vote editor`, `coop.vote evolve`) come from one builder now,
  `build_editor_request(kind, editor, species)` in coop.cpp: the constructor, +0xC, the species, +0x94 (Creature),
  the flags and the traits as the game's (`creations.editor_request`; off: the old requests with only +0xC, the
  species and +0x94), +0x90 only for the evolution kind. Left out on purpose (the test's allow-list): +0x90 for the
  own editor (its price is charged by BUG-0466), the message 0x5D02A72 and the byte 0x1686AF0.
* `coop.editreq diff` (tests, Creature): runs the game's own builder once (the creature game's handler with message
  0x4471C60 and +0xDA set, its Submit captured, nothing opened, the byte 0x1686AF0 put back) and compares it byte by
  byte with the mod's own and evolution requests (vtables, refcount, the strings' and the vector's pointers left out;
  the vector by its contents).
* ✔ (code, BUG-0721) Outside the Creature stage the mod builds no editor request: `open_own_editor` is reached only
  from the vote's own-editor step, which opens it only in Creature (coop.cpp, the caller at the vote end); the Cell,
  Tribe, Civ and Space editors of a vote are the game's own requests (h_Submit holds and releases them, it never
  builds one), and `coop.vote editor` builds one only for tests (in Tribe for a member's species, BUG-0217).

## The own editor's red cross and save dialog: request +0x39 / +0x3B / +0x3C (2026-11-08, fix/w46-editor-cancel)
<a id="creations-own-editor-cancel"></a>

BUG-0756 (after BUG-0720). GOG 2024, Ghidra and lane 4 (`tools/tests/coop_own_editor_cancel.py`).

* ✔ (disassembly) `cEditor::OnEnter` hands three request bytes to its UI object (`cEditor+0x78`): 0x58FB8D `+0x39` ->
  0x5DCDC0 (UI +0x103; windows 0x682102A / 0x682102B shown only when it is 0; then 0x5DC9B0 enables 0x55FDCA8 and
  0x47BC958 with it), 0x58FBD0 `+0x3A` AND a property -> 0x5DCE60, 0x58FBE7 `+0x3B` -> 0x5DCC80 (UI +0x106; window
  **0x90439D7C visible = +0x3B**). `+0x3C` is read at 0x58F9BD and passed with the species key (+0x10) to 0x5BF1E0.
* ✔ (runtime, lane 4, an exploration knob `coop.editreq keep <mask>`) the guest's own Creature editor with the game's
  evolution values (+0x39 0, +0x3B 0, +0x3C 1) has no red cross (the pixel at 1383,1062 the panel's colour); with the
  constructor's +0x39 1 / +0x3B 1 (mask 3) or all three (mask 7) the cross is drawn; +0x3C alone (mask 4) gives none.
  The evolution editor's Esc menu has no exit item (Resume Editing, Spore Guide, Settings; Exit to Main Menu / Quit
  Spore greyed), and done after an edit leaves without the save dialog.
* `creations.own_editor_cancel` (coop.cpp build_editor_request): the own editor keeps the constructor's 1 / 1 / 0 in
  these three bytes (the 0.7.10 own editor: the cross and the Save New / Replace / Don't Save dialog); every other
  field of BUG-0720 stays the game's. `coop.editreq diff` allows the three bytes for the own kind.
* ? Not separated: which of +0x39 / +0x3C brings the save dialog back (both are restored); the cross is +0x3B's.

## Fork findings: editor depth handle, offline author, PNG importer (2026-11-10, plan/w47-lineages)
<a id="creations-fork-editor-depth"></a>

From a fork, not verified by us: PandizeLive/SporeCoop-Lineages feat/lineages-42/43 (GOG 2024 / Steam code,
their docs/re/creations.md). Tickets: BUG-0871, BUG-0873.
* Editor depth ("nudge") handle: kind fnv("nudge") 0x503283AA, switched in the deform-style handle's GetTuningFile
  0x480780 on handle+0x8C (0xE20E2032 = power). Only the Adventure outfitter setup A56567F7 names a nudge tuning
  file 0x10CB4B28!0x3C3BA77F, and it is in no package: the native handle is unused. Deform-style handles are built
  per rigblock in 0x441910 from up to 32 definitions (0x5C bytes) of IModelWorld vt 0xE8 0x745000; appending a
  definition crashed the build (per-handle arrays at rigblock +0x704 / +0x73C sized from the model).
* Editors::cTuningSpine::Get 0x401070 (runtime global 0x1C10C1C): +0x60 spine, +0x6C deform, +0x78 nudge, +0x84 power,
  +0x90 ball connector, +0x9C rotation ball, +0xA8 rotation ring; loaded by 0x5DBD60 from cEditor::OnEnter.
* Moving a part works: EditorRigblock +0x48 and model +0x0C, EditorModel +0x51 = 1, then
  cEditor::CommitEditHistory 0x586410 thiscall(bool, EditStateEditHistory* = 0) ret 8; Save keeps it in the bem,
  Undo restores it. Writing +0x48 alone does not move the part. cEditor* at 0x15E4EF0 (ModAPI cEditor::ptr; runtime
  0x1C24EF0), editor+0xD4 selected rigblock, rigblock +0x1C/+0x20 part instance / group.
* Handle colours (prop 10CB4FA8!DB33584A): default (0.67, 0.75, 1.2), rollover (0.54, 0.81, 0.54), active
  (1.0, 1.2, 0.42); power 10CB4FA8!900A4DB5 orange (0.93, 0.48, 0.16).
* Editor setups: group 0x40600100, key list editorEnabledManipulators 0x10119203; enabling the outfitter tools on the
  creature setup in memory added no handle (negative result).
* My Creations: a creation counts as the player's own when cAssetMetadata::GetAuthorID 0x5508A0 (+0x68/+0x6C) is the
  user's id or -2 (offline author; Sporepedia 0x66DE73..0x66DE90). Offline partners' creations therefore look like
  ours. Answering another author id did not move an asset out of My Creations (negative result). My Creations is
  feed item 4E5892EB!146C1D8C, query C84E51B6 on root filter userCreated (fnv 37216F9C).
* PNG import: App::Thumbnail_cImportExport::Get 0x5F79C0 (cdecl), ImportPNG 0x5FC3C0 thiscall(importer, const
  wchar_t*, ResourceKey*) ret 8 (false with the existing key for a known creation), DecodePNG 0x5FBB90 (stream,
  metadata 0x90 bytes, IStream**) ret 0xC; IO::FileStream PathCtor 0x931DE0, Open 0x9318C0 (1,3,1,0 = read,
  existing, share read), AddRef 0x931780: native ImportPNG pins its stack stream before DecodePNG, a caller that does
  not crashes when the decoder releases it. FeedItem_GetAssetKeys 0x668D60 thiscall(feed, vector<AssetKey16>*) ret 4.
* A Sporepedia PNG import keeps a cll record (~13 KB) where the editor keeps a bem record (~1.9 KB): the bytes of one
  cell do not match across the two paths.


## A player's creation bundle carries its pictures (2026-11-11, fix/w47-roster-portraits)
<a id="creations-bundle-png"></a>

BUG-0921, BUG-0923.
* ✔ A creation reaches the other games by two ways that both end under the host's key on a guest: the player's
  bundle (share_own / make_bundle from the mod's copy of EditorSaves: registered under a content key 0x7C......
  and, for the host's, under the host's own key at priority 2000) and the host's own species of its world
  (host_species_out / records_from_game: content key 0x7D......, the host's key only when nothing answers for it).
  The bundle is first, so what it lacks is missing under the host's key: before `creations.bundle_png` the pngs
  (the Tribe roster's white squares, docs/re/tribe.md#tribe-portraits-session-species). Whatever else the game
  reads by a species key must be in the bundle, not only in the own-species records.
* ✔ (runtime) A bundle with the png: 3 records for the species of a Cell -> Creature change (bem, metadata, one
  png).
* ✔ (runtime, BUG-0923) A partner's bundle arrives after its first state at a first join (0.3-0.4 s on the host:
  the puppet is made from the state, then `appearance_changed` takes it away and the next frame makes it again
  with the creation's look) and again whenever the partner's creature changes. Each making wrote "<name> appeared
  in the world"; `notify.appeared_once` keeps the puppet's rebuild quiet (coop.cpp Remote::relook, cleared when the
  partner leaves our place). A guest that joins again in the same host session sends the same bundle id: no
  rebuild, one notice. A guest that only leaves and joins (its game still in its copy of the world) is shown at
  once and again after its load: two notices 8 s apart, a real hide and show, kept.

## The species alias is the host's world's only (2026-11-12, fix/w48-own-world)
<a id="creations-alias-own-world"></a>

* BUG-0819: alias_tick (BUG-0200) made the guest's species manager answer the host's keys with the host's creation
  whenever the guest was connected, also in a world of its own. With creations.alias_own_world every alias is undone
  (the slot gets the profile it had before; null: the game builds the guest's own on the next lookup) while
  own_world::elsewhere() or space_other(), and set again when the guest plays the host's world. `coop.creations
  speciesof <key>` shows `own_world <n>` (aliases undone so far). ✔ Lab: in its own world the guest's game gives its
  own creation (key 290229B9, bem 9B6134E2) for the host's TigerHorse id; with the switch off the host's (key
  7D851520, bem 6E1A058F, aliased 1) (20261112-030351 / 20261112-031303).

## A creation bundle without its model (2026-11-12, fix/w48-cell)
<a id="creations-meta-only"></a>

BUG-0802 (from the fork PandizeLive/SporeCoop-Lineages: the host faulted at 0xE83EC8 after a guest renamed an imported
cell). Lab lanes 2 / 3, `coop_cell_meta_only.py`.
* From the fork, not seen by us: a free rename in the editor of a creation whose model (bem 0x1A99B06B) is not in the
  player's EditorSaves (a partner's or an imported cell played as its own) saves only a new metadata record
  (0x030BDEE3) there; the model stays in the package it came from.
* ✔ (runtime, lab 20261112-065557, `creations.meta_only` off) A bundle with records but no model (`coop.creations
  sendmeta cell`: our cell's metadata record only) is registered by the receiver as the player's creation under a key
  of its own (here 7C8C6430): a key without a model, which CreateCellObject resolves when it builds that player's cell
  (the fork's fault). In the 10 s of the test the host's game did not rebuild the guest's puppet from it (no fault).
* ✔ The fixture's cell (4DA56CA5) is the same key in the host's and the guest's profile: its bundle has 0 records
  ("everybody has it"), so a lab rename test needs a cell that is in one profile only.
* Fix `creations.meta_only`: make_bundle takes the model of a metadata-only bundle from the game's resources
  (records_from_game {instance, bem, group}), else from the kept records (BUG-0370), else the bundle has no records
  and is not sent; apply() refuses a bundle with records but without its own model (`coop.creations`: `meta_only:
  fix= filled= waits= refused=`; log "came without its model ... (BUG-0802)").

## Paint ids inside byte runs (2026-11-12, fix/w48-small)
<a id="creations-paint-runs"></a>

BUG-0852 (BUG-0727's untried case). Code fact, no runtime model of ours has it.
* ✔ (code) A creature model record (bem) is byte-run packed: `FE n` = the byte before, n more times; `FE 00` = the
  byte 0xFE. The three skin effect ids (base, coat, detail) are the dwords at byte 26 of the unpacked header. A model
  whose coat and detail are 0 is written `<base id> 00 FE 07` (one zero, then seven more): the paint reader of 0.7.12
  gave up on any run inside the 12 bytes and the model's base paint was never checked or substituted.
* ✔ `mods/coop/model_paint.h`: `effects_read` decodes the runs and tells per layer whether its four bytes are written
  byte by byte (only such a layer can be rewritten in place: the substitute has the same encoded length); a layer
  inside a run is read, not patched (`creations.paint_runs`). A run with no byte before it, or a header shorter than
  38 unpacked bytes, is no model.
* ~ A layer whose id has a byte equal to its neighbour across the boundary (`19 75 75 FE 05`) is also run-packed by
  the game's writer (inferred from the format, not seen in a real model).

## Closing and releasing a creation package (2026-11-13, fix/w49-small)
<a id="creations-package-close"></a>

BUG-0996. GOG 2024 (dc04aee5), from the decompiler (tools/ghidra/q.sh --build 2024) ✔:

- DatabasePackedFile primary vtable **0x01436938** (the ctor 0x8DA2A0 stores it at +0; the slots match
  ModAPI's Database.h): +0x00 scalar deleting dtor 0x8D9CB0 (dtor body 0x8D9700, then `delete_` when bit 0 of the
  argument), +0x04 Initialize 0x6BBDC0, +0x08 Shutdown 0x8D8970 (if initialized: Close when open, frees the index,
  releases the stream), +0x0C GetDatabaseType, **+0x10 GetRefCount 0x69D3F0** (reads +0x08), +0x14 Lock,
  +0x18 Open 0x8D8CA0, **+0x1C Close 0x8D9CD0** (= 0x8D97C0(1): flushes a writable file, closes the stream at
  +0x260, clears the access flags +0x14; true when it was not open), +0x24 Flush, +0x28 GetLocation,
  +0x2C SetLocation 0x8D9CE0, +0x30 GetKeyList, +0x34 OpenRecord, +0x38 GetOpenCount, +0x3C CloseRecord, +0x44 Attach.
- Secondary (refcount) vtable **0x01436924** at +4: +0x00 AddRef 0x8DD4C0, **+0x04 Release 0x69D3C0** (this = db+4:
  decrements +0x08; at 0 it calls the primary vt[0](1), the deleting dtor, whose Shutdown closes the file).
- The ctor sets the count to 0: after our AddRef and RegisterDatabase(true) it is 2; RegisterDatabase(false) releases
  the manager's reference (docs above), leaving ours (1). Our Release then frees the object and closes its file.
- The mod: dropped packages wait 2 s, then outside the frame Close + Release only when GetRefCount is 1 and no table
  of creations.cpp still names the package (`coop.fix creations.package_close`). Before, the open file made the next
  write of the same name fail (`_2.package` ... `_49`, then "cannot write the package").
- The GOG 2016 addresses in the section above (Close 0x8D9CC0, SetLocation 0x8D9CD0) are 0x10 lower than GOG 2024's
  (the march2017 port names Close=0x8D9CD0, SetLocation=0x8D9CE0 for dc04aee5): not a contradiction, two builds.

## The Tribe outfit and the Civ designs between the games (2026-11-15, fix/w51-editors)
<a id="creations-stage-designs"></a>

E4 of docs/plan-0.7.15.md, BUG-1156, BUG-1157, BUG-1158. GOG 2024, Ghidra (out/ghidra-2024) and lab lane 4 (`tribe` and
`civ_npc` fixtures). The cases first observed with the 0.7.15 code before the fix (the base build of rel/0.7.15 at
c90f2ed9, by hand), then as the FAIL halves of the twins (the fix switched off).

**Tribe: the Tribal Outfitter.**
* ✔ (runtime) The players' route: a click on the own hut opens the tribe planner (the first click after a while may
  only take the focus: a second one opens it; the planner sets the input lock and the pause), its second tab (204, 40
  of 1440x1080) shows the tribe's creature card, the card's blue edit badge (44, 630) asks for editor **0x156276D1**
  (the outfitter: EditorRequest::Submit 0x5A947C gives it editor kind 7). On the host this is an editor request of the
  stage: the vote of BUG-0151 ("Alice wants to evolve (Tribe)" before the fix). In the outfitter the third tab
  (260, 40) holds body pieces; a drag of the second (84, 216) onto the chest (975, 440) costs 5 of the 100 budget;
  Done (1416, 1060).
* ✔ (runtime) Done saves the outfitted creature as a **new creation in the player's My Creations** (EditorSaves:
  bem, metadata naming the tribe's species as its parent, creaturedata; e.g. 2923BFD6 with parent 067B3E4A) and the
  tribe's members wear it at once. Nothing else changes: the members' own species key (+0xB28) stays the old species
  (067B3E4A), the tribe's card shows the outfit; the outfit of an earlier visit is there again in the next one.
* ✔ (Ghidra) The return: cTribeUI 0xCDCC90 (else branch, the result at +0x2F8, its new key at +0x18) calls
  `cSpeciesManager 0x4DFBC0(mgr, tribe +0x18CC profile, &key)`: the tribe's species profile **reloaded in place**
  (`SpeciesProfile_Load` 0x4D4F70: LoadCreatureData, +0x504 and +0x510 = the key, the profile built from the data,
  generation +0x53C); 0x4DFBC0 also maps the old and the new key to the profile and deletes another profile object of
  the new key. Then `cTribe_SpeciesSize` 0xC996E0(tribe, |place|), cPlayer map[0x55D6335] = result +0x34, and for
  every member of the tribe (vt 0x90): +0xB24 = profile +0x53C, SetScale(vt 0x80(1)), `Creature_RebuildModel`
  0xC21D50(1, 1), `Creature_AfterModel` 0xC0BD40, `TribeToolUI_AttachTool` 0xCCAA00(*(cTribeUI +0x240), member, tool
  +0x102C), `cModifiers_Find` / `CreatureModifiers_Remove` (+0xB48, kind 5), `Creature_RestartAnimSlot`
  0xC141D0(`Creature_FindAnimSlot`(+0xFC4)).
* ✔ (runtime, before the fix) Host's outfit: host profile +0x504 = 2923BFD6, the guest's 067B3E4A for good (the guest
  stayed in place, "evolved in place: Bob keeps its world", and the notice said "Alice evolved the species: everybody
  gets the new body"). Guest's own outfitter: its request opened its own editor at once ("Bob evolves its own
  creature"), after Done the guest's profile was its new creation 2923BFD1 and the host's stayed 2923BFD6: the guest's
  outfit was its own game's only, and the next world from the host replaces it.
* ✔ (runtime) A save names the tribe's species by the profile's +0x504 **in the save's main stream** (record
  0x01897C18, after `011989B7 2905CC1D`, big-endian {group, type, instance}), which is written before the save hook of
  savestrip fires: a key of ours at +0x504 reached the guest's save there. +0x510 (the model key, group 0x41626200) is
  not in the save.
* Fix (`tribe.outfit_sync`, BUG-1156, designs.cpp): wsync row `tribe_outfit` (id 16): the host's player tribe profile
  +0x504 and +0x510; the host also sends the creation itself (creations::host_species_out, the BUG-0200 own-species
  bundle: the guest registers it under 0x7D...... and aliases the host's key to it). A guest whose tribe profile is
  not built from it loads it outside the frame (`SpeciesProfile_Load` with our key, not 0x4DFBC0: no map change, no
  profile deleted), writes the host's species key back into +0x504 (the save's key) and keeps our key in +0x510 (the
  model the members are built from), then rebuilds the members as 0xCDCC90 does. +0x510 holds the host's model key
  while a save is written and from the session end on. A key of the host's that is no creation of its own (a premade,
  a download) is used as it is after 10 s (want_species when unknown).
* Lab: `tribe_outfit` PASS (the guest's profile key = the host's, its model key ours with the host's bem hash 1092B5E8,
  every member at the new generation, the guest's save without our key); FAIL with SPORE_FIX_OFF=tribe.outfit_sync,
  editors.guest_designs: out/lab/20261115-131200 (the guest's tribe stayed 067B3E4A; the guest's own outfitter opened).

**Civilization: the culture set.**
* ✔ (Ghidra, runtime) cCivilization +0x6C cCultureSet is an EASTL map<int design id, ResourceKey>: anchor at +0x70,
  root at +0x78, node +0 right, +4 left, +0x10 the id, +0x14 the key (lookup 0xBF3DF0; PickCreation 0xBF9840 generates
  a missing entry, so the mod walks the tree itself: `coop.designs culture`). The civ_npc player civilization has 18
  entries: City Hall 99E92F05, house 4E3F7777, factory 47C10953, entertainment 72C49181, BDD15F3D and 13 vehicle ids
  (7D433FAD military land = VehicleDesignId(0, 0), ...); most hold key 0 (no design yet).
* ✔ (Ghidra) `Civ_SetDesign` 0xBF4C50 (thiscall(civ, id, const ResourceKey*) ret 8) is the one setter: the planner's
  Sporepedia pick (message 0x5132389 in 0xD130D0: each picked cEditorResource's +0x18 design id), the editors' return
  (0xD095A0; City Hall also into cPlayer +0x1150), the Civ start's first vehicle (0xBF5100 from cPlayer +0x115C) and
  0xBD5FF0, 0xCACE00. For a building id it re-models every city building of that design (0xBE3870); for a vehicle id
  it calls SetModelKey (vt 0x94 of +0x34) on every vehicle of the civilization (+0xB0) of that locomotion and purpose.
* ✔ (runtime) The setter on the host re-models at once: `coop.designs set 99E92F05 067CEDE1` turned the host's City
  Hall model 07EDB5B0 into 067CEDE1, `set 7D433FAD FFE48DC4` its military land vehicle (and its hit points 362 -> 314,
  from the design). Before the fix the guest's culture set, City Hall and mirror kept the old design (the FAIL half).
* Fix (`civ.design_sync`, BUG-1157): wsync row `civ_design` (id 17): the host's entries with a key; a guest whose entry
  differs calls the same setter on its player civilization (its buildings and the mirrors of the civilization's
  vehicles re-modelled by the game), then the host's own My Creations come by the BUG-0647 / BUG-0670 paths
  (civ.host_buildings re-keys the buildings within a second, civ::redesign_vehicles the vehicles). The culture set
  holds the host's keys, as after a world load. Not covered: an entry the host has none of yet (key 0) is not sent, so
  a guest's own pick for such a design stays its own until the host makes one.
* Lab: `civ_designs` PASS (with the guest's own other creations under the same ids: its City Hall and its mirror of
  the host's vehicle have the host's bem hashes 0B25F69B / DD673F46); FAIL with SPORE_FIX_OFF=civ.design_sync,
  editors.guest_designs: out/lab/20261115-131006.

**A guest's own design (BUG-1158).** One tribe and one civilization are shared: the game has one species profile per
tribe and one culture set per civilization, so there is no outfit or design of one player only. The host's world is
the truth; a guest's own outfitter (Tribe, 0x156276D1) or design editor (Civ, any editor but the spaceship editor
0x96B24187 of the stage's end) in the host's world is refused in the Submit hook with the line "the tribe's outfit is
shared: only <host> changes it" / "the civilization's designs are shared: only <host> makes new ones"; the planner
stays open, no input lock is left. A guest's own Sporepedia pick in its planner goes back to the host's design within
a second with "the civilization's designs are shared: yours went back to <host>'s". `editors.guest_designs` off: the
editor opens (0.7.14). Lab: the refusals in tribe_outfit / civ_designs; FAIL runs above.
* Update (2026-11-18, feat/w54-outfit, BUG-1272): since 0.7.16 the outfitter's refusal is creature.mode host's only; in
  own mode a guest's outfitter is its own (docs/re/tribe.md#tribe-own-outfitter).
* (2026-11-18, feat/w54-civedit, BUG-1275) Since 0.7.16 the Civ part holds in creature.mode host only (or with
  `civ.guest_editors` off): in own mode a guest's design editors, Civ outfitter and picks open and go to its species
  line, never into the culture set (docs/re/civ.md#civ-own-editors); civ_designs checks the refusal in host mode.
* Notices: the host's outfitter vote reads "<host> wants to change the tribe's outfit", its return "<host> made a new
  outfit for the tribe: everybody's tribe wears it" (with `tribe.outfit_sync`; off: the old evolution texts). The
  Civ return's "changed a design: everybody gets the new designs" is true with `civ.design_sync`.
* ? Not checked: a Civ outfitter (AccessoryEditorActivate 0x4D2B5FD in the Civ input actions, planner kind 4); the
  host's real Civ editor route (vote, building editor, save) end to end (the tests set the design with the game's
  setter); the anthem.

## The own creature swap under a cinematic (2026-11-15, fix/w51-evolve)
<a id="creations-swap-cinematic"></a>

BUG-1173. Lane 10 probe (creature fixture, the guest plays its own creature from worlds.ini):
* ✔ `cCreatureAnimal::SetSpecies` on the avatar (creations.cpp apply_own_avatar, 3 s after a new avatar) while the
  brain upgrade CRG_BrainUpgrade1 (F6A4B1E1) plays leaves that cinematic playing for good: its caption never comes,
  the game time is never paused (a normal brain upgrade pauses with reason 0600C4AE when the caption shows, ~14 s
  in), Enter does nothing, and the game's input lock (cGameInputManager +0x110) holds until the next world load.
  The brain upgrade had started 0.6 s after the DNA arrived (each game runs its own, the DNA total is synced).
* ✔ The same DNA after the swap: the caption at ~14 s, gone on the first Enter.
* ? Inferred: the cinematic waits for something of the avatar that SetSpecies rebuilds over the next frames (BUG-0318:
  the body is built over several frames); which field was not looked for. Other cinematics (CRG_ClaimNest,
  CRG_SpeciesMigrate) under a swap were not tried.
* Fix `creations.swap_after_cinematic`: the swap waits while `world::cinematic_playing()`; "own avatar X waits:
  cinematic Y plays (BUG-1173)" in the log, `swap waits for a cinematic: N ticks` in coop.status. Not covered: the
  in-place follow of the host's new species (BUG-0508 `follow`) still calls SetSpecies without that wait.

## The in-place follow waits for a cinematic too (2026-11-15, feat/w51-labstate)
<a id="creations-follow-cinematic"></a>

BUG-1180. CORRECTION (2026-11-15, feat/w51-labstate) of #creations-swap-cinematic ("Not covered: the in-place follow
... still calls SetSpecies without that wait"): ~ superseded. The follow of BUG-0508 makes no SetSpecies call of its
own: `on_bundle` records the host's new key (`g_follow`), `mine()` returns it, and the avatar's species is set by
`apply_own_avatar`, after BUG-1173's wait.
* ✔ Runtime (evolve_in_place_cine, lanes 9 and 10): "follows it in place (BUG-0508)", "own avatar 29243096 waits:
  cinematic F4F96E43 plays (BUG-1173)", "own avatar is now 29243096" 4 s later, before any world load.
* ✔ 250 DNA added on the host while it is still in its evolution editor (the guest back in its stage) start a
  cinematic F4F96E43 in the guest's game within 1 s, and the host's own brain upgrade makes it send its world after
  its cinematic (BUG-0019), so the guest loads the host's world ~40 s later.
* ~ With `creations.swap_after_cinematic` off, SetSpecies under F4F96E43 did not leave that cinematic stuck (it ended,
  the input was free): BUG-1173's stuck caption was CRG_BrainUpgrade1 (F6A4B1E1); F4F96E43 under a swap is harmless
  in this one run. Not tried: F6A4B1E1 under the follow.

## The in-place follow for a guest with creations of its own (2026-11-16, fix/w51-t2)
<a id="creations-follow-with-creations"></a>

BUG-1196 (not reproduced). `on_bundle`'s follow of #creations-evolve-in-place (BUG-0508) still asks for a guest without
creations of its own (`g_opts[k].empty()`, older than BUG-0345). That does not keep a guest with creations that plays
the world's species from following:
* ✔ Lab (evolve_in_place_own, creature fixture, the guest with the 5 creations of creations-guest, none chosen, no
  record): after the host's real evolution the guest's avatar takes the host's new species in place, the guest stays in
  the stage and the host sends nothing (`evolve in place: kept 1, sent after all 0`), also with that condition
  dropped and switched off again (20261116-090728 / 20261116-092810). Inferred: `mine()`'s BUG-0345 branch answers the
  host's applied creation (`g_applied` orig, which the new bundle replaced) for such a guest, so `apply_own_avatar`
  swaps to it without `g_follow`.
* ✔ The world after all that looked like this bug: the host's first creature editor after Cell (the Landfall editor
  FD4902BD) leaves the host's species key as it was (`evolved in place: Bob keeps its world (host species 2924E0EB ->
  2924E0EB ...)`, no new bundle of the host after it), so the 30 s check finds the guest "still" on that key and
  sends the world after all (lab 20261116-090728 parts_transition; v0.7.14.1 20261116-084702 the same). That share
  waits for the host's evolution cinematic (BUG-0019), i.e. until its caption is confirmed. ? Whether the Landfall
  editor changes the species' content under the same key (so the world carries the new body) was not looked at.

## A guest's own mating call while it plays its own creation (2026-11-16, fix/w51-t2)
<a id="creations-own-mating-editor"></a>

BUG-1222. Lab lane 10 (editor_after_swap: the guest chose its own creation 'Kirgle' 0x290225CD, left and joined
again, then the creature stage's evolution request as its mating call builds it, `coop.vote evolve`, tag 0x12191CA):
* ✔ The guest's `h_Submit` sends a guest's own in-stage request on as the game's (BUG-0516, "evolves its own
  creature"): the evolution editor opens with the evolution flags (+0x39 / +0x3B = 0, +0x3C = 1), whose screen has
  only the green check (no red cross, #creations-editor-request-builder). Its palette locks the parts the species has
  not collected (BUG-0368).
* ✔ The green check does nothing (three clicks, 20 s apart, at 6.7 fps and at normal fps; the screen unchanged):
  the part-list error (bit 5 of `editor+0x48`, section 7 of this file) blocks "done" for a creation with Creature
  Creator parts, and `h_BlockingErrors` waives it only in the own editor (`g_own_editor`). The guest cannot leave.
  The world's species (editor_after_load) has no such error: its check works.
* Fix `creature.own_mating_editor`: in the host's world (`host_world_now() == Same`) a guest playing one of its own
  creations (`mine(kCreature)` is in `options(kCreature)`) has the game's request refused (`g_evo_flag_refused`,
  BUG-0920) and its own editor scheduled as after a vote (`g_own_editor_due`, `own_editor_tick`: the stage settled,
  the avatar's body built, BUG-0318): the red cross, the part-list waiver, no evolution tag (the world's species is
  not evolved by it, BUG-0466 charges its price). Log: "evolution: this guest plays its own creation: its mating call
  opens its own editor <id> (BUG-1222)". Off: the game's editor (0.7.14).
* ? Not tried: the game's own mating call with real input (the test builds the same request), a guest in its own
  world (left unchanged: the request goes on as before).

## The first Creature editor's vote and a guest still on its way (2026-11-18, fix/w52-evoeditor)
<a id="creations-own-editor-arrival"></a>

BUG-1240 (players' video: at Cell -> Creature one player had the editor, the other a black screen, then both played
the same creature). GOG 2024, lanes 2-5, `tools/tests/coop_evo_screens.py --part switch` (real clicks: History's
check, I'm ready, the parts dragged in both editors, Save New; both screens shot every 2 s).
* ✔ (runtime) After BUG-0315's switch vote the host's game enters Creature and asks for the landfall editor
  FD4902BD within a second; its vote is the arrival vote (a guest that plays the host's Creature world counts as
  ready, else 60 s). The host shares its Creature world 2 s after entering (3.1-3.3 MB for the cell fixture's
  planet). On a clean link the guest receives and loads it in about 10 s (Cell -> galaxy menu -> Loading ->
  Creature, the galaxy menu drawn, the Creature stage black for 4-12 s: the game's stage-entry pause, BUG-0313),
  the vote counts it and its own editor opens 15 s after its avatar appeared.
* ✔ (runtime) Over 512 kbit/s (`SPORE_NET=lowband`) the transfer takes about a minute: the vote ends "time is up"
  while the guest is still in Cell receiving. Before the fix the guest took no own editor (the vote handler only
  takes one in Creature, `own_editor_tick` drops it in another stage), arrived playing the world's species (the host's
  creature) and followed the host's evolved one in place (BUG-0508): both games then play the same species
  (lab 20261118-094043, 20261118-095457).
* Fix `core.own_editor_arrival`: the landfall editor's end keeps the guest's own editor due while it is on its way
  (Cell, galaxy menu, load); it opens after the arrival and the 15 s settle, the guest saves its own creature and
  each game draws the other's (lab 20261118-095454: the guest's editor 25 s after the host's, two species, the host's
  puppet of the guest its own creation).
* What the waiting guest sees while the host is in its editor: its Cell world while the world is received, the galaxy
  menu, the loading screen and then the stage-entry pause (black, 4-12 s in the lab); the black part grows with a slow
  PC or link, and that is the "black screen" of the report as far as the lab shows it (BUG-1239).

## The own editor from the world's species: no replace dialog (2026-11-18, fix/w53-cellvote)
<a id="creations-own-editor-world-species"></a>

BUG-1255, BUG-1258. GOG 2024, lanes 2 / 3 (`coop_evo_screens.py --part switch`, a guest without creations).
* ✔ (runtime, lab 20261118-124934, frame 04_guest_save_dialog_guest) The guest's own first Creature editor (the
  landfall editor after Cell, BUG-1240) starts from the avatar's species, the world's (the host's creation): with
  BUG-0756's request bytes (+0x39 = 1, +0x3B = 1, +0x3C = 0) done after an edit shows the game's dialog "Save
  '<the host's species>' as a new creation or replace '<it>' before exiting?" (Don't Save, Cancel, Replace, Save New).
* ✔ (runtime, lab 20261118-124955, -125715) With +0x39 = 0, +0x3B = 1, +0x3C = 1 (`coop.editreq keep 2`, now
  `creations.own_editor_no_replace` for a guest that does not play its own creation) the editor keeps its red cross
  and done leaves without the dialog; the result comes with tag 0 and the price (remaining DNA 65 of 115), the guest
  plays its own new creature (a new key, registered on the host as its creation) and each game draws the other's.
  So +0x39 / +0x3C bring the dialog (the "not separated" of #creations-own-editor-cancel); +0x3B alone is the cross.
* ✔ The game's mode stays Editor for ~3 s after done during the editor's exit, also without a dialog: a test reads the
  dialog by its golden buttons (`save_dialog_up`), not by the mode.
* The host's phase notice after its editor said "everybody gets the new body" in Creature, also while the guest made
  its own creature (BUG-1258): now "made its creature: every player makes its own" / "evolved its creature" unless
  creature.mode host.
## Who sets a creature's species: 0xD5BFA0 is the city citizens, not the tribe (2026-11-18, plan/0.7.16)
<a id="creations-species-setters"></a>

CORRECTION (2026-11-18, plan/0.7.16) of 4.1's row "0xD5BFA0 | tribe: after the editor every member gets
`SetSpeciesProfile(tribeSpecies)` when it differs | ✔ (decompiled)" and of 6.4 "Tribe/civ citizens: SetSpeciesProfile per
owned citizen (as 0xD5BFA0 does)": ~ superseded. That function (GOG 2016 0xD5BFA0, GOG 2024 0xD5BF50,
`SporeCoop::CityCitizens_Sync`) belongs to the city citizen manager: its +0xAF0 is a cCity, the species is
`City_Species` (the civilization's key +0x268), and it re-sets every citizen of that city whose species differs, each
time it runs (docs/re/civ.md#civ-own-species). The tribe's members are not touched by it; the Tribe outfitter's return
is 0xCDCC90 (#creations-stage-designs), which reloads the tribe's slot profile in place and calls no SetSpeciesProfile.
Evidence: Ghidra GOG 2024 (callers of SetSpeciesProfile 0xC22450: SetSpecies 0xC03920, the herd spawn 0xC0A100, the
serializer's post-read 0xC225D0, Citizen_Init 0xC27330, CityCitizens_Sync 0xD5BF50, a BT node 0xD7EA30 (+0x1004, the
herd evolution key), 0xF41A50 (adventures), cDropCargoToolStrategy::WhileFiring 0x105AA10).
* Consequence: a city citizen's own species can not be kept by a SetSpeciesProfile (the next sync puts the city's back);
  the per-city lever is `City_Species`. A tribe member's can (docs/re/tribe.md#tribe-two-species, runtime 40 s and a
  save).

## Fork notes: the Cell-to-Creature model conversion, step by step (2026-11-19, docs/lineages-re)
<a id="creations-lineages-landfall-conversion"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Steam 3010a413 code (the GOG 2024 code, 05-re-notes 5.1.2) and two Windows processes; fork tickets BUG-9006,
BUG-9041, BUG-9042, BUG-9095. Extends #creations-fork-editor-depth and the live start 0xE83910 above.

* ✔ (fork, decoded code and a byte-identical result) The native stage start 0xE83910 makes the creature model of the
  player's cell through a narrower method, **0x4BA690** (called at 0xE83A80): thiscall(source editor model, out ref),
  returns bool in AL, ret 4. It expects the source editor id DFAD9F51 at source +0x18, copies the model and sets the
  copy's editor to 9EA3031A. Calling it alone, giving the copy a fresh key from the ID generator and writing the BEM
  gave the same bytes (1541) as Spore's full transition; rekeying the cell's own BEM is wrong (1565 bytes, other part
  ids and dimensions).
* ✔ (fork, call sites in 0xE83910) The rest of the native landfall: RegisterConvertedModel 0x6AD030 cdecl(model) at
  0xE83AA5 (the model and its own key +8 into the model registry, before CacheResource and the database write);
  WriteCreationResource 0x6B4AF0 cdecl(resource, destination database, null, out key) returns bool in AL, at 0xE83AFB
  (the new BEM shows in the disk index only after the destination is flushed: publishing must wait for the queued
  write); WriteRawCreationRecord 0x8DDEA0 cdecl(db, key, byte buffer, size, 1) bool, at 0xE83C00 (copies the cell's
  thumbnail unchanged under the new Creature instance); the new metadata: AssetMetadataCtor 0x550450 thiscall on a
  0xD8-byte block (at 0xE83D61; the result kept by vt +0, released by vt +4), the source's name 0x414E00 (0xE83DAA) and
  description 0x5508C0 (0xE83DA2), then Pollinator::cAssetMetadata::Set 0x551240 (at 0xE83DB7) thiscall(created, new
  key, UTF-16 name, description, tags, parent resource key, false) with the cell as parent.
* ✔ (fork, runtime) The metadata block must come from GeneralAllocator::new_ 0xF47240; a build that used
  operator_new_named 0x9262B0 faulted in the metadata destructor.
* ✔ (fork, runtime) The early editor needs the creation catalog too: a BEM alone selected the right key and built the
  avatar but opened a mouthless blank body in the editor; with the copied thumbnail, the new metadata and the model
  registry it opened the evolved creature with its mouth, name and ancestry.
* ✔ (fork, package scan) The native conversion keeps the cell's base paint: an evolved model's paint ids were
  2F363540 / 0 / 0, and 2F363540 is in no Creature paint property or effect-source record; the 44 Cell BEMs of
  Spore_Content.package use 19 non-zero base ids (2F363540 among them). A paint check that only knows Creature paints
  refuses such a model.
* ✔ (fork, BUG-9095) Cell-to-Creature provisional catalog records reuse the Cell PNG with its old embedded model:
  the PNG's metadata does not match the record's group.

## Fork notes: Sporepedia feeds, the importer's objects, My Creations (2026-11-19, docs/lineages-re)
<a id="creations-lineages-sporepedia-feeds"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Steam 3010a413 code and isolated Windows profiles; fork tickets BUG-9093, BUG-9094, BUG-9104. Numbers the fork wrote
without 0x are kept as written (most are hex). Extends #creations-fork-editor-depth (ImportPNG, DecodePNG,
FeedItem_GetAssetKeys, GetAuthorID).

* ✔ (fork, the game's resources) Feed resources: AssetBrowserFeedLists 6EDC12D4, FeedCategories 06B38241, FeedItems
  4E5892EB; GlobalTemplate points to `default` (2EA8FB98); the GA editor roots are ScenarioDefault (1B327962) and
  ScenarioGameplaySkinning (FDECEF02). Fields: feedListCategories, feedListItems, feedListCategoryName,
  feedListItemName, feedListItemKeyList. Text array payloads hold a locale reference and a UTF-16 fallback.
* ✔ (fork, runtime, a negative and a positive test) The browser ignores the text fallback: a category without an
  installed locale resource (group 02FABF01, type 02FAC0B6, UTF-8 with BOM, real text ids) shows `***`. FeedItemKeyList
  enumerates a resource group and ignores an explicit key array: FeedItem_GetAssetKeys 0x668D60 (ret 4 at 0x669325)
  reads the feed type at +0x178 and the properties at +0x180, and its key-list path queries the resource manager by the
  group at +0x148. App::Property::GetArrayKey 0x6A0AE0 cdecl(PropertyList*, uint32, size_t*, ResourceKey**), plain
  ret, checks type 20 and flags 10. A category can be appended to the resolved default / scenario roots with
  App::Property::Set (type 20, flags 14, 12-byte keys copied by the property), keeping the other categories.
* ✔ (fork, runtime) ImportPNG 0x5FC3C0 (ret 8 at 0x5FCA70) puts the asset into Pollination; the Pollination database
  (011AC19D) must be flushed (vt +0x24) for the import to survive an abrupt exit. The developer console's quit calls
  TerminateProcess: no normal save.
* ✔ (fork, the native ImportPNG caller 0x5FC4B9) DecodePNG's metadata block is 90 bytes; ThumbnailMetadata_Dtor 0x5F8ED0
  thiscall(metadata), plain ret, releases the vector +70 and the strings +28 / +40 / +50 / +60; the metadata's group
  at +8; the FileStream object 230 bytes. Order after decoding: release the decoded stream, destroy the metadata, then
  the pinned FileStream (fork BUG-9094: an unpinned stack stream is deleted by the decoder's temporary reference).
* ✔ (fork, the native SavePNG callers) Thumbnail_EncodeCreation 0x5F99B0 thiscall(importer, metadata interface, model
  ResourceObject*, bool disableSteganography) ret 0xC (at 0x5FA12B; called at 0x5FAA97) fills the importer's image
  encoder from the current model and metadata; PngEncoder_WriteImage 0x68E190 thiscall(importer +0x88, FileStream*,
  int mode = 0) ret 8 (at 0x68E39A; called at 0x5FAB99) writes the PNG. Neither writes My Spore Creations (SavePNG
  does).
* ✔ (fork) cAssetMetadata::Set 0x551240: metadata +0x20 is the asset key (instance, type, group; written at
  0x551258). In the EditorSaves metadata record (030BDEE3, big-endian, version 0x0D) the author id follows the two
  timestamps: FFFFFFFF FFFFFFFE (-2) for every creation made without an EA account. cSPAssetDataOTDB::GetAuthorID
  0x641827 jumps to GetAuthorID 0x5508A0.
* ✔ (fork) The Sporepedia index stores a hash of the author id (parameter 0518AF1D, fnv-1a of the 8 bytes; 0x56C5D9 and
  0x56C6F0 through 0x571790) at import and keeps it on disk: a game start calls GetAuthorID only a couple of times.
* ✔ (fork) Feeds: Recent Downloads 742F7490 (queryType BAD9C836, rootFilter 89CA8A12); Maxis 8F71F965 (queryType
  E04C2D57); the filter properties (00B1B104 / CC489C6F) only list sub-filters; ? where the query ids resolve (not
  immediates in the code or resources found). My Creations is filled through FeedItem_GetAssetKeys like the key-list
  feeds: removing keys from its output after the original call removes the cards and, on the next Sporepedia open,
  the sidebar count; Everything keeps them (fork BUG-9104).
* ? (fork, open) Whether Spore picks world NPCs from Pollination (downloaded) creations as well as from My
  Creations, and whether a creation a save uses can be hidden from every browser tab and still load.

## Fork notes: editor tools per setup, the part's pin frame (2026-11-19, docs/lineages-re)
<a id="creations-lineages-editor-tools"></a>

Source: the Lineages fork by PandizeLive (PR #196); not yet verified on our lab.
Creature editor, Steam 3010a413 code; fork tickets BUG-9103, BUG-9116. Extends #creations-fork-editor-depth.

* ✔ (fork, resources) editorEnabledManipulators 0x10119203 per setup (group 0x40600100; `parent` inherits at run
  time, CreatureEditorExtraLarge 0x465C50BA resolves to the Creature setup's list):
  Creature CF2DC8D0: 8665F54D E931544D A9910288 5FDE642E BB46D99A 889CDBFF 9ED74A02 9F48C094 855DE44D 7AD67439;
  Vehicle Template 99F87089: F48AB41C A9910288 9F48C094 855DE44D; Building D817CD63 and Cake E0B69B49: 6125EE88
  A9910288 67B68E4D 9F48C094 855DE44D; Tribal / Civ / Space / Adventure Accessories (156276D1 and children):
  A9910288 9F48C094 855DE44D F818C5BA; Cell 3615A30B: 1B73114C 2D35AF62 9F48C094 855DE44D 7AD67439; Flora 1C7ECA95
  also has 6125EE88. Only A56567F7 sets editorNudgeHandleTuningFile (0xB8E88BEC), beside
  editorPowerHandleTuningFile 0x3042E156.
* ✔ (fork) 0x5DBEA5..0x5DBF23 load the handle tuning keys through 0x6A1250 (read a key property). cEditor's
  mouse-down path checks the tool ids through 0x5740E0 thiscall(id) bool ("the editor has the tool"): F48AB41C at
  0x58905A (makes a 0x48-byte object, ctor 0x5B4C40), 6125EE88 at 0x588FD6, 67B68E4D at 0x5895C3: mouse
  behaviours, not handle models.
* ✔ (fork, runtime) Handle vtables: ball connector 0x1A2F1A0, deform-style 0x1A2F250, rotation ball 0x1A2F308,
  rotation ring 0x1A2F3A8, spine 0x1A36EA0. Deform-style handles: ctor 0x47FF30 (0x1D8 bytes, built around
  0x446B9D), init 0x480530 copies the definition to handle +0x50 (the kind = definition +0x3C); the crash of an
  appended definition was in the vector fill 0x42F0A0 / definition copy 0x4802A0. The nudge handle is a model-defined
  deformation of outfitter accessory models, not a part move. ModAPI EditorRigblock has mAxisHandles[3] at +0x154.
  cEditor +0x98 the EditorModel.
* ✔ (fork, runtime on the 9 depth parts of one creature) EditorRigblock +0x60: the part's rotation, 3x3 by rows
  (with the player's own turning of it); +0xA8: the attach (pin) frame, 3x3 by rows. Its second row, negated, points
  out of the skin at the part (a side detail out sideways and up, a front detail forward, tail details backward). Two
  details pinned at one spot share +0xA8 while their +0x60 differ. Mirrored twins: column 0 flips, columns 1 and 2
  mirror. Writing +0x48 and the model's +0x0C along that normal moves the part straight out (0.0200 along, 0
  sideways).
* Pitfall (fork): the creature editor opened from inside a running stage by a console command, or in a background
  window, did not render its 3D view (world-to-screen returned one point): no screen checks of handles there.

## The guest's own editors made robust: key shadows, a session's end, births, ships, paints (2026-11-19, feat/w56-editors)
<a id="creations-own-editors-robust"></a>

WP-S2 of 0.7.16, from the Lineages comparison (out/research/lineages-species.md items 2, 3, 6-9). Code read on
rel/0.7.16; not run on the lab yet (owner's rule: night runs), tests ready in `tools/tests/coop_own_editors_robust.py`.

* ✔ (code) **Key shadow of an own editor (BUG-1297, `species.own_key_here`).** `species::own_key(Stage::Creature)` gave
  the raw My Creations key; creations itself remaps an own key that is also a key of the host's world
  (`own_key_here`: the host's applied creature's original key, a world package `g_world_pkgs`, a remapped host
  species), because the host's world package answers that key on the guest at priority 2000 above My Creations
  (BUG-0278: "Save New" of an edited host creation keeps the host's key). The guest's own Tribal Outfitter (designs.cpp
  own_outfitter) and Civ outfitter (civ_editors.cpp h_Submit) started from that key, so with a collision they opened on
  the host's body. Fix: `creations::own_here` (own_key_here while connected) for the creature, the line's registered
  copy (0x7B......) for an outfit whose own key `creations::host_shadows`. `Row.creature` stays the owner-side
  instance (made_for compares owner-side instances). Packing was already safe: `line_pack` reads the own My
  Creations file first. The collision needs a world package under the key: in a session started in Tribe the host
  sends no creature bundle (mine(kCreature) of the host is the avatar's species, none in Tribe) unless it chose one;
  a session that went through Creature keeps the Creature stage's world packages (dropped only at the session end,
  BUG-0055). The test makes the host choose the tribe's creature to register it.
* ✔ (code) **A session's end inside an own editor (BUG-1298, `designs.own_editor_offline`).** Before: the pending
  request was a SESSION_STATE (designs.cpp oo_reset, civ_editors.cpp reset, civ_arrival.cpp reset) and every return
  hook asked for a connected guest (`is_guest()`, `guest_own()`): after a drop the game's own returns ran: 0xCDCC90
  reloaded the shared tribe slot with the guest's outfit on the guest's game (every member there in it), the planner's
  apply 0xD095A0 wrote the guest's design into the guest's copy of the civilization (Civ_SetDesign re-models every
  object of the design), the Civ outfitter's result became the player species / civilization key / tribe slots
  (0xCFBD70), and the result never reached the line. Now: our request stays ours until the editor returns (Tribe: the
  return to Tribe; Civ: 10 s back in Civ after the editor, `civedit::own_opened` also for civ_arrival's editors); the
  returns are ours without a session; the result waits until the game is a guest again whose host sent its stored row
  (`species::own_ready`: a set before kStored makes the line ignore the stored row, species_line.cpp take_row), then
  goes to the line and is kept until the host's broadcast row names it (`species::host_took`, the owner-side instance
  in the row; another drop before that: again at the next session). Kept in memory only: a restart of the guest's game
  loses the result (the creation stays in My Creations). A journal on disk like the fork's BUG-9044 is not needed for
  the slot: nothing native is applied that would have to be undone.
* ✔ (code) **Births in the slot's species (BUG-1299, `tribe.birth_species`).** Citizen_Init 0xC27330 takes
  `cTribe_SpeciesSlot(tribe, 0)` 0xC8E9B0 for a tribe member (docs/re/tribe.md#tribe-two-species); the species pass of
  tribe_species.cpp changed a new member only after 0.5 s of seeing it (one per 0.15 s, 3 s after a world). Now the
  host's baby of a known buyer (TribeStage_BabyBorn's purchase pairing, BUG-0824 / BUG-0671) and a guest's mirror
  spawned for a host member of a known owner run with the slot accessor (hooked) answering the owner's line profile
  for the player tribe, slot 0, only during that spawn: the member is born in its owner's species (no write into the
  tribe; the pass finds it right and keeps it as changed by the mod, so it goes back like the others).
* ~ (Ghidra-free byte scan, GOG 2024) **The effects manager is never null in a session (BUG-1302, not a bug).**
  `Swarm::IEffectsManager::Get` 0x67DD90 is `mov eax,[0x15FD8E8]; ret`; the only writer of 0x15FD8E8 is the setter
  0x67DFB0 (`mov eax,[esp+4]; mov [0x15FD8E8],eax; ret`), called twice: 0x7EADDB in 0x7EAAE0 (`push [esi+0x60]`: the
  manager, at the graphics start) and 0x7E9585 in 0x7E9520 (`push 0`: at the shutdown). paint_known asks the effect
  directories first (BUG-0559) and only answers from the fallback lists when Get is null, which is before the app's
  start or after its end: never while bundles arrive. The 19 stock Cell base paints a native landfall creature keeps
  (the fork's kBaseCellPaints) are not in kBasePaintEffects (checked: only A3163E4A is), but that list is never asked
  for them in a session. No change.
* ✔ (code) **The host's ship shadowed a guest's own ship (BUG-1301, `creations.own_ship_key`).** apply() registers
  every kind of the host's creation under its original key on a guest at priority 2000 (the world's species), kUfo
  too; a guest's own empire flies its own key (cEmpire +0xB8), so a guest ship of the same id (two profiles' sequential
  ids, an edited ship saved under its key) was drawn from the host's records on the guest. Now a guest whose My
  Creations hold a ship of that key does not register the host's ship under it (an existing one is dropped at the next
  2 s check after My Creations are read again); the host's ship is drawn from the shared 0x7C...... copy everywhere.
* Item 7 of the report (preloading a partner's cell model for its kin, the fork's PreloadModel +
  cCellGFX::PreloadCreature 0xE64980) is not needed by our code: see docs/re/cell.md#cell-kin-preload (BUG-1300).
## A guest without an own creature in this world: the late pick (2026-11-19, feat/w56-late)
<a id="creations-late-species"></a>

BUG-1289 (WP-S1a, `creations.late_species`). Code reading (no new game RE), the mod's own rules:
* ✔ (code) A guest's creature is its explicit choice (choices.ini) only in a world it is recorded for (worlds.ini
  [creature] <world crc>, BUG-0638), else this world's record (BUG-0345), else the world's species. A guest that joins
  at Tribe or Civ, or whose host loads a planet it never played, has neither: it plays the host's species and its
  species line has `creature = 0` (species_line.cpp own_creature), so its members and citizens are the host's.
* ✔ (code) Before 0.7.16 the co-op window's creation row (coop.cpp `a.creation`) showed only in Cell, Creature and
  Space: no way to pick in Tribe or Civ. In Civ the row's arrows cycle the Civ role while nothing is selected
  (coop_ui.cpp): the creature row needs its own flag there (`g_row_creation`).
* ✔ (code) A choice made outside a world (world crc 0, or the galaxy menu: its CurrentGameName may still be the planet
  played before) was recorded for no world (or for that old one) and BUG-0638 dropped it in the host's world (the
  fork saw the same: `mine creature: 00000000` after the join).
* The rule now: in Tribe and Civ (and the galaxy menu, a connected guest) the row shows for a guest that has own
  creatures and plays none of them here (not after it chose "the world's own" itself), and for 30 s after a click on
  it; selected units take the row back for the give button. Its choice is recorded for this world as every in-world
  choice. A choice made outside a world holds for the first Cell .. Civ world of the session and is recorded for it
  (`coop.creations`: `late: ... unbound=1/0 bound=N`); a choices.ini entry of an earlier run is still dropped.
* The guest is told once per world (15 s after it arrived in Tribe or Civ): "you play the host's species here: pick
  your own creature with < > in the co-op window".
## The part-list error in a guest's own outfitter (2026-11-19, fix/w57-own-editors)
<a id="creations-own-outfit-parts"></a>

BUG-1308. Lab 20261119-095414 / 20261119-104136 / 20261119-111652, lane 2, the guest's own creature 0x290225CD
('Kirgle', made in the Creature Creator):
* ✔ (runtime) The guest's own Tribal Outfitter (BUG-1272: request editor 0x156276D1, tag 0x116DD1B, key = the guest's
  own creature) opens on the creature, but its Done does nothing (no mode change for 90 s and more): the same
  part-list error (bit 5 of the blocking set, section 7 of this file) as the Creature editor on that creation
  (#creations-own-mating-editor). Dropping bit 5 in `h_BlockingErrors` while our own outfitter is pending made Done
  work: back in Tribe, a new creation 0x2928F397 in the guest's My Creations (lab 20261119-111652).
* So the outfitter's part list (editor config prop 0xF5CBE065) does not hold the Creature Creator's parts either; the
  world's species (made in the stage) has no such error (0.7.15's host outfitter test passes Done).
* ~ The Civ outfitter (request tag 0x66787BB, started from the guest's creature by civ_editors.cpp) gets the same
  waiver (the same editor family, same creature); not run in the lab yet (no test opens a guest's Civ outfitter).

## Keys of a species line in a save: where the game writes species keys (2026-11-19, fix/w57-savestrip)
<a id="creations-save-keys"></a>

BUG-1315 (owner decision 2026-11-18: the host's save holds the host's species and designs only). GOG 2024, Ghidra
(`tools/ghidra/q.sh`) and lab lane 4 (tribe_own_species, civ_own_species, line_stages saves parsed record by record).
* ✔ (lab 20261119-095414, the segment saves of line_stages) A guest's line key reached the host's planet save in Tribe
  through: the citizen records 0x018EB4B7 (4 guest members, the key right after the member's name), a herd 0x01BE418E,
  a creature 0x018EB45E, and the main stream 0x01897C18 (big-endian in two object records, little-endian in event
  records); in Civ (line_stages_outfit) also 11 herds, 7 wild creatures and 11 records 0x03572E72 of the guest's species
  and the planet record (planetRecords.pkp 0x05220CB8). The per-object strips (tribe_species.cpp, civ_species.cpp:
  +0xB28 set to the world's key while saving) did not keep any of it out.
* ✔ (Ghidra) Every class's ResourceKey attribute goes through one writer: the attribute table entry of
  `mSpeciesKey` (cCreatureBase +0xB28, filled by the static initializer 0x13352F8) has the read slot 0xAE33B0
  (-> 0xAE2E50) and the write slot 0xAE33D0 -> `Stream_WriteResourceKey` 0xAE2DC0 (group, type, instance with
  IO::WriteInt32, big-endian). 0xAE2DC0 has 11 direct callers besides (0xB70106, 0xBA2E62, 0xB74BB0, ...).
* ✔ (Ghidra) `0xC0BD60` (fastcall(creature) -> const ResourceKey*) answers the species profile's +0x504 when +0xB20 is
  set, else +0xB28: the readers of a creature's species (events, relations) use the profile, not +0xB28.
* ✔ (runtime, lab 20261119-113320, Civ) The citizen strip ran ("19 citizens carry the civilization's species", twice:
  at SaveGame and at the first object reference) and 30 ms later the key writer still got the guest's key from the
  same citizens' +0xB28 (caller 0xAE33DF = the attribute writer). ~ So something between the save's start and the
  record's write sets +0xB28 from the profile again (not found; inferred from the timing). A strip of +0xB28 cannot
  keep a creature's species out of a save.
* ✔ (Ghidra) The game's event lists (`GameEventLog_Write` 0x7EB210, a vtable slot, magic 0x045A9B42, kinds 7..12)
  write each event's dwords raw (stream vt+0x34, little-endian). The events of 0xE39890 hold keys as {type, instance,
  group} (from 0xC0BD60): TribeStage_BabyBorn 0xCD74A0 logs 0x782E0768 with the parent's species twice, so a baby the
  guest bought wrote the guest's line key into the host's main stream (lab 20261119-112418, run of the restart save).
* What SporeCoop does (savestrip.cpp, switch `savestrip.keys`): while a save is written (from `SaveGame` 0xB29000, the
  hook in space_allies.cpp, or from the save's first object reference, to the end of that frame) the key filters
  (species_line.cpp: a creature key that is or was a line's key on this game) rewrite: every key 0xAE2DC0 writes, every
  {instance, type, group} or {type, instance, group} triple in a block of IO::WriteInt32 0x93A9E0, and the event lists'
  triples (memory changed for the call of 0x7EB210 and put back). The replacement is the world's species of the mode:
  the player tribe's slot (Tribe), the player civilization's species (Civ), else the avatar's species or the host's
  creature. Design keys (buildings, vehicles) are not rewritten here: civ_own_designs.cpp strips the objects that show
  one (the culture set's key per design id).
* ? Not covered: keys a class writes with its own WriteInt32 calls one dword at a time, and the planet record
  (planetRecords.pkp 0x05220CB8, a list of species instances, Civ). Seen only in line_stages_outfit's Civ save.

## The model bake of a line creation: citizens drawn white (2026-11-19, fix/w57-civlook)
<a id="creations-model-bake"></a>

BUG-1321. GOG 2024, Ghidra + runtime (lab lane 5, civ_own_species).
* ✔ (Ghidra) `Editors::IBakeManager::Get` 0x401010 answers [0x15D0C04], set once by 0x4010C0 from the editor setup
  0x5D75B0 (an object of 0x1248 bytes made by 0x403240, vtable **0x13EB308**). Slots used:
  vt 0x1C `IsBaked(const ResourceKey*, bool)` 0x406EF0 ret 8: for a group whose byte 2 is 0x62 (creations,
  0x40626200) the bool property 0x3704E55 of the key's property lists in group & 0xE0FFFFFF **and** group | 0x1000000
  (both must be true), else the bool 0x3704E55 (and 0x3704E56 with the 2nd argument) of the key's own list.
  vt 0x3C `IsQueued(const ResourceKey*)` 0x4163E0 ret 4: the key is being baked (+0x228..+0x230 while +0x259 or +0x2C4)
  or waits in the queue (the type 0x2B978C46 / 0x438F6347 / 0x3D97A8E4 compared with the group & 0xE0FFFFFF).
  vt 0x4C `RequestBake(const ResourceKey*, const {uint32 id, uint32 flags}*)` 0x40A590 ret 8: creature-like types go to
  the queue 0x4157C0, others post message 0x695E243. NpcTribeController_FormTribe 0xCC6440 asks with
  {0x609B763, 0x40000} after vt 0x3C said no.
* ✔ (runtime, lab 20261119-141341 civ_own_species_bake_off) A species line creation (0x7B...... keys,
  species_line.cpp) is a key no game has baked; nothing in the citizen path (City_Species -> CityCitizens_Sync ->
  SetSpeciesProfile) asks for a bake at once: both games had IsBaked 0 when the guest's city took the fresh outfit's
  key, and the game's own (lazy) bake ended 30.5 s after the line was known. Citizens drawn meanwhile are plain white
  (no paint; key frames 02 / 03 of civ_own_species in the night runs, the guest's game in 3 of 5 runs, the host's in
  one). ~ The twin's frame taken at the bake's end showed them painted: inferred that a white citizen gets its paint
  when the bake ends (not checked frame by frame).
* ✔ A lane's graphics cache keeps a bake: a line key baked once is baked at once in the next run on those games (lab
  20261119-140235: 0.0 s), so a test of this needs a key no game has seen (civ_own_species writes a fresh copy of a
  creature with its metadata times moved). The Creature / Tribe line keys were baked by the creature's own use before.
* What SporeCoop does: `game::model_baked(key, request)` (game.cpp) reads vt 0x1C and asks the bake as FormTribe does;
  civ_species.cpp asks it as soon as a player's Civ line is known on that game and answers a city's species with the
  line only once it is baked (switch `civ.own_species_bake`): measured 2-4 s after the line is known. `coop.civ citizens` prints `baked=` per line and per
  (city, species) of the citizen objects: the game's own bake state, read live.
* ? Not checked: other places that make creatures of a line key the game never used (a Tribe outfit's
  members) may need the same request.

## New resource ids: one counter per game, seeded by the clock (2026-11-19, fix/w58-savestrip2)
<a id="creations-id-counter"></a>

BUG-1326. GOG 2024, lab lane 4 (tribe_own_outfitter, lab 20261119-164409) and the host's save slot parsed record by
record (`tools/part_substitutes.py` entries / read).
* ✔ (runtime) The instance of a new resource of a game (a creation the editor saves, the planet scripts 00B1B104 /
  4084A100, 4084AF00, 4084B100 the planet save writes) comes from one counter per game process that gives out
  consecutive ids: the host wrote its planet scripts 29293F5F, 29293F60, 29293F61 at the load (lastSave.pld, 16:44:25),
  the guest's Tribal Outfitter saved its outfit as 29293F61 forty seconds later. The fixture's own scripts are the
  consecutive runs 2900C777..2900C785 and 29053D62..29053D66 (older sessions).
* ~ (inferred from the values) The counter starts at the seconds since 2005-01-01 (local time) at the game's start:
  0x29293F5F = 2026-11-19 16:44:15, the host's SporeKit booted at 16:44:14; 0x2900C777 = 2026-10-20 00:01:59 (the
  fixture's session). Not found in the code (not needed).
* So two games started in the same second give out the SAME ids: a guest's new creation can have the instance of one
  of the host's own new resources. A search of a save for a raw creation instance (0x29......) finds the host's own
  resource (the index of lastSave.pld / PlanetScripts.pld / planetRecords.pkp .pkt) and proves nothing; only the
  line's shared keys (0x7B......, 0x7C......) are free of it. CORRECTION (2026-11-19, fix/w58-savestrip2) of BUG-1326's
  guess "the creation's metadata names its raw key and the planet records store it": the host's line package of the
  outfit (line_<shared>.package) holds no 29293F61 at all (its metadata names the shared key at +0x14 and the parent
  creature 290225CD at +0x20), and the unpacked records of the host's save name neither key; the only 29293F61 is the
  index entry 00B1B104 / 4084AF00 / 29293F61 of the host's own planet script.
* What SporeCoop does: nothing in the mod (the host's save had no guest key). The save checks of the own-species tests
  (`keys_in_slot`, coop_tribe_own_species.py) unpack each record and do not count an instance that is an id of the
  host's own resources of the slot unless a creation type stands beside it (docs/06-testing.md#testing-save-key-scan).

## A creation property list under key 0: editors that cannot be named (2026-11-19, fix/w58-cityname)
<a id="creations-props-key0"></a>

BUG-1328. Ghidra (GOG 2024) and runtime on lab lanes 5 and 6.

* ✔ A creation's properties are a .prop `{instance, 0x00B1B104, group & ~0x1A00 | 0xE500}` (a creature of group
  0x40626200: 0x4062E500; a key of group 0: 0x0000E500). Read by `SporeCoop::CaptainProps_Get` 0x5BF1E0 (20 callers),
  written by `SporeCoop::CaptainProps_Save` 0x5BF220 into the creation's own database, else into the profile's
  Pollination.package (database 0x11AC19C), where it stays across sessions. Pollination.package of a clean profile
  holds no .prop at all.
* ✔ "Name Your Captain" (`NameCaptainDialog_OnButton` 0xE1DC60) copies the template list 0x15A51D8
  `{0x1C06DDE1, 0x00B1B104, 0x408A0100}` for the new captain (`SporeCoop::CaptainProps_Copy` 0x5BF4A0) and sets the
  dialog's name in it (`SporeCoop::CaptainProps_SetName` 0xEEBE90, property 0x75ED3A1C). When the world's species
  cannot be copied the captain key is 0/0/0 (BUG-1111) and the list is written all the same: under key 0, with the
  captain's name. The list found on lab lane 5 (guest profile inst10, Pollination.package, 119 bytes): 0x2E0FCC74 = 1,
  0x5888EF41 = 0, 0x75ED3A1C = "Breer", 0x99524FAF = 1, 0xAE773A29 = 1, 0xC339D5C7 (the captain items config), 0xC54C543B
  = 1, 0xCF837237 = 0, 0xEC2942CD = 1: the template plus a dice name. ? Its source (inferred, not seen written): the
  lane's guest ran space_captain_none (which points the species manager at 1BADBEEF and names the captain with the
  dice) on 2026-11-16 and 2026-11-17. No other lane's profile (all bottles scanned) had a .prop in Pollination.package,
  although lanes 2 and 3 ran that test too (? their games were killed before the database was written back).
* ✔ The editors' name panel (`UI::EditorNamePanel`): `Editors::cEditor::OnEnter` reads the properties of the request's
  creation (EditorRequest +0x10, `CaptainProps_Get` at 0x58F9CD): the bools 0x99524FAF / 0xAE773A29 / 0x2E0FCC74 into
  cEditor +0x4B7 / +0x4B8 / +0x4B9 and the name (0x75ED3A1C, else 0x1CB70998) into cEditor +0x1DC. The name is
  editable (`EditorNamePanel::Initialize` 0x5BFE40, +0x11) only when the editor's property 0x55ACE95 is not true,
  EditorRequest +0x35 is 0 and that name is EMPTY; the dice (window 0x0552C901, random name of the generator in the
  editor's property 0x552AB54) needs the editable name (+0x20 = editable ? generator : 0). `SetExtended` 0x5C0470 (the
  panel opened by "done" without a name, or a click on it) shows the name field 0xC7CEB1BD only with +0x11 and the dice
  only with +0x20. Runtime on lane 5 (the guest's own City Hall editor at its Civ arrival): panel +0x10 = 1, +0x11 = 0,
  +0x20 = 0; `coop.ui` shows the field with flags 0xA and the dice 0x0 (hidden), only the caption "Name your City Hall"
  and Description / Tags; typed keys go to the editor's hotkeys.
* ✔ So every editor opened WITHOUT a creation key (+0x10 = 0/0/0: the end of Tribe's City Hall and vehicle editors
  0xCD1D60, a guest's own arrival editors of WP-X1, the test's `coop.designs editor` of a design the culture lacks)
  reads the list under key 0 of a polluted profile, has a read-only name and no dice, and never saves ("You must give
  your creation a name before you can save"). The end of Tribe's City Hall editor has no red cross: such a profile
  cannot leave Tribe. An editor of an existing creation (+0x10 set) is not affected.
* ✔ Fix `game.creation_props_key0` (mods/coop/creation_props.cpp): a hook on `CaptainProps_Get` answers "none" for a key
  whose instance is 0 (what a clean profile answers); the file is left as it is. `coop.creationprops [plant <name> |
  remove]`: the guard's count, whether the game has a list under key 0; tests write one the captain dialog's way
  (CaptainProps_Copy of the template, CaptainProps_SetName) and remove it (`App::cPropManager::RemovePropertyList`
  0x6A5A20, vtable 0x1409210 slot 0x38).
* ~ The editor's exit `0x5802F0` saves the new creation's list for the key from cIDGenerator (never 0 seen); with
  `param_2` (saved) it first reads the edited creation's list (EditorRequest +0x10's key: 0 for a new one; on a polluted
  profile the new creation inherited the list under key 0, now none).

## Own stage history per player: the consequence cards, the trait progress, the Space archetype (2026-11-23, feat/w70-history)
<a id="creations-own-history"></a>

BUG-1470, BUG-1471 (WP-H1 of docs/plan-0.7.17.md). Ported from PR #207 (own cards, BUG-9263 / BUG-9264 of the Lineages
fork) and PR #217 b (the own archetype tools) by IltonBJSilva: their RE was done on the in-memory Steam .text
(docs/05-re-notes.md#re-notes-steam-text-dump); every address below was checked again by us with objdump of the GOG 2024
exe (dc04aee5), the symbols are in data/symbols/overrides_dc04aee5.sym. Builds on #creations-cplayer-fields.

* ✔ **Stage ids** of `cPlayer_GetConsequenceTrait` 0xC75880 / `cPlayer_SetConsequenceTrait` 0xC75E60 (fnv1 of the stage
  names): CellGame A426730B (+0x10FC), CreatureGame AD56080C (+0x1100), TribeGame F71FA311 (+0x1104), CivGame BEB528CB
  (+0x1108), SpaceGame 2DB6DAD3 (+0x110C). The setter, in Space (mode 0x1654C05), then calls 0xC75B40 (gives the player
  empire the cards).
* ✔ **Trait ids** (the setConsequenceTrait cheat's table, .data 0x156ACD0; PR #207): Cell carnivore CFB01B93, herbivore
  A8EC6F99, omnivore 5ECE4770; Creature aggressive 17E5EF84, social FD159D91, mixed B9DE15F2; Tribe aggressive 0CAC124D,
  social 60A78928, mixed C2CA9495; Civ military 0A35D0F5, economic 3360727F, religious 6AEB96A1; Space bard 50FEE6BF,
  ecologist B40D2187, zealot 2B35F523, diplomat B436C0BC, scientist 9CE4639C, trader B7CB9F7A, shaman CF6C2AB4, warrior
  D9C806E4, wanderer A5656E84, knight F966D429 (history_logic.h valid_card).
* ✔ **Trait progress**: `cPlayer_AddTraitProgress` 0xC75840 (thiscall(float amount, bool social) ret 8; social ? +0x1278
  : +0x127C; its first instruction `cmp byte [esp+8],0` is 5 bytes: hookable). Callers take the cPlayer from
  cGameNounManager::Get 0xB3D400 -> 0xF67D40: the kill in TakeDamage 0xC07C0C (push 0: combat), SpeciesGoal_Update
  0xC2EFE9 (push 1: social) and 0xC2F0F1 (push ebx), the social win 0xD9BD36. `cPlayer_GetTraitProgress` 0xC75820 reads
  them (x87). (runtime, PR #207's probe) a guest's lethal hit landed as the host avatar's (npc.cpp) called it with
  (7.0, combat) on the host only; social.cpp's replica of the social win (apply_success) called it for nobody: BUG-1471.
* ✔ **The Creature card**: `Creature_GetConsequenceTrait` 0xD38780 = `Creature_TraitScore` 0xD386A0 >= 1/3 [0x13F26CC] ->
  aggressive, >= -1/3 [0x140D10C] -> mixed, else social. The score = (combat - social) / (the sum of the floats
  0x1582E38..0x1582E44; 0 when the sum is not > 0) + the History timeline's Cell value (0xB3D510 non-null:
  0xE3F7A0(timeline, CellGame)), clamped to [[0x13EB1BC], [0x1453740]]. The Creature end (CreatureGame message handler)
  writes it at 0xD2C7D3 (`mov [eax+0x1100], ebp`).
* ✔ **The Cell card**: `Cell_GetConsequenceTrait` 0xE5C9D0 reads [cCellGame::_ptr 0x16B3C04] +0x5190 with no null check
  (cCellSerializableData): r = 0xE511C0(d+0x24 + d+0x20, d+0x28 - d+0x20 + d+0x1C) against the Cell tuning (0xE4CE20)
  +0xCC / +0xC8: herbivore / carnivore / omnivore. ~ In co-op the food counters +0x1C / +0x20 are the party's (cellsync's
  MSG_CELL_FOOD writes the host's totals into every guest's game): with the shared Cell food a guest's own Cell card is
  mostly the host's; with WP-P1's own progress (own food) it is the guest's own diet.
* ✔ **Tribe / Civ**: `Tribe_GetConsequenceTrait` 0xCDBBD0 (the Tribe end 0xCDC739 writes +0x1104); `Civ_DecideConsequenceTrait`
  0xCF82C0 (three 0xBF19C0 shares, the largest to +0x1108: 0xCF833B). Not called by the mod: one shared tribe and nation.
* ✔ **The Space archetype**: `SpaceArchetype_FromTraits` 0x556440 (cdecl, 4 cards, unoptimised ebp frame; the caller
  0x1005C6B cleans 0x10). `SpaceGame_SetArchetype` 0x1005C20 (thiscall(game, bool from_cards, bool announce) ret 8):
  from_cards true takes FromTraits of the four cards, false the cPlayer's +0x110C as it is; SetConsequenceTrait(SpaceGame,
  it); the archetype index into cEmpire +0x58 (0x1005DB7): warrior 9, trader 10, scientist 11, shaman 12, bard 13, zealot
  14, diplomat 15, ecologist 16, wanderer 17 (also the default for any other card), knight 18; then 0x10056A0 (the tools,
  both branches); announce adds the achievement calls. No null check of GetPlayerEmpire 0x10211B0 (0xC30DE0 reads
  [empire+0xB0], +0x58 is written): call it only with a player empire. ~ Whether switching the archetype removes the
  previous archetype's tools was not traced (PR #217: "running it twice duplicates or removes tools").
* **Per-player history (history.cpp, history_logic.h)**: the host keeps each guest's cards and progress (store record
  `history` v1, docs/01-architecture.md#arch-player-store); the hook on AddTraitProgress sends the amount of a call inside
  an actor::Scope naming a guest (npc.cpp around a guest's hit, social.cpp around its social win's relationship event
  and the replica's credit of the creature's DNA worth) to that guest's record instead of the host's cPlayer. When the
  host's world has a stage done that a guest's record has not, the guest gets: Cell = its own game's Cell card (reported
  over MSG_PLAYER_HISTORY K_CELL while it plays Cell), Creature = Creature_GetConsequenceTrait with the guest's progress
  lent into the host's cPlayer for the call (the swap ledger, BUG-0110; the timeline's Cell value stays the host
  world's: ~ a limit), Tribe / Civ = the host's, Space = FromTraits of its four cards; a stage the host's world has not
  done is cleared (an earlier save; a game started after Cell has no cards at all, #218's note: the guest's history is
  empty too). First sight of a guest in a world: a copy of the host's cards and progress (the history so far was the
  party's). The guest's game writes its record with the game's setter while it plays the host's world (not in a world
  of its own, own_world::elsewhere / space_other), the wsync row "stages" leaves it alone; in Space, 5 s after the
  world opened, when its empire's index is not its own archetype's, SpaceGame_SetArchetype(game, false, false) once
  per world and card. Switches: core.own_history, core.trait_credit, space.own_archetype; test
  tools/tests/coop_own_cards.py. Editor requests (vote.cpp) copy the cards from the local cPlayer, so a guest's
  editors get its own consequence abilities.

## The per-player captain: the captains' records, lists and bakes (2026-11-23, feat/w74-captain)
<a id="creations-captain-0717"></a>

WP-K1 of docs/plan-0.7.17.md (BUG-1279, BUG-1262, BUG-1237, BUG-1475). GOG 2024, Ghidra (static only: no game run for
this branch); the outside agent's commit 4e7490e6 (fix/agy-open-bugs) and its review out/research/agy-review-creations.md
were the starting point. Code: creations_captain.cpp, own_captain.cpp, creations.cpp (the own prebake), captain_logic.h.
* ✔ (Ghidra) `SporeCoop::CaptainProps_Save` 0x5BF220: cdecl bool(creation, props, bool async, db) plain ret; db null ->
  the resource manager's database of the creation, not writable -> Pollination.package (0x11AC19C); then 0x6B1CE0
  (AddPropertyList vt 0x34, async -> 0x6B4AF0 App/AsyncSave, else RM vt 0x20). Six call sites; all but CaptainProps_Copy
  drop the result, so a refused save (false) is safe. The mod refuses it for a list of ours (the host captain's on a
  connected guest, a 0x7A copy, a creation of a SporeCoop package) unless this game has its own EditorSaves creation
  under the key now (captain::refuse_props_save).
* ✔ (Ghidra) The binary .prop format as App::PropertyList::Read 0x6A2F60 / the property reader 0x694410 read it:
  count (bit 31: a 12-byte parent key follows), per property {id, u16 type, u16 flags}; a scalar of type 1/2/5/6 is 1 byte,
  3/7/8 two, 9/10/13 four, 11/12/14 eight, 0x12 / 0x13 a length and 1 / 2 byte characters, any other type 16 bytes
  (the variant's inline size); flags & 0x30 an array {count, item size, items} (primitives by their own size, strings
  length-prefixed, others by the item size); type 0x11 and flags 0x40 fail. `captain::strip_prop` walks it.
* ✔ (Ghidra) App::cPropManager's vtable 0x1409210 (App::IPropManager::Get's object): vt 0x28 HasPropertyList, 0x2C
  GetPropertyList (CaptainProps_Get), 0x34 AddPropertyList, 0x38 RemovePropertyList, **0x3C RemovePropertyLists
  0x6A5BB0 thiscall(int count, const ResourceKey* keys) ret 8** (stride 12, in memory only): the mod drops the cached
  list of a key it registers or drops.
* ✔ (Ghidra) An adventure from the galaxy menu copies its captain into a new creation of this profile: SporeCoop::GAMenu_Play
  0xDFBD40 -> `SporeCoop::cAssetViewManager_CopyCreation` 0x6462E0 (a key from cIDGenerator: per profile and sequential,
  which is why the lab saw 2927BAE4 / 2927BAE2 and one key for two captains; written into EditorSaves.package 0x11AC199,
  metadata tag 0x4178B8E8 "a captain copy"); a captain without a list gets the template 0x15A44C0's (CaptainProps_Copy).
  From Space the request's captain is cEmpire +0xC4 as it is. So an adventure captain's records are in a file package
  (EditorSaves) and records_from_game can read them (the review's #9); the file's index can lag the game for a moment,
  so the sender reads again after 2, 4, 8, 16, 30 s (`captain::captain_retry`).
* BUG-1279: the host sends its Space captain's list only when it is a captain's (it has 0xC339D5C7) and without
  0x0D8A4BC9 (cEmpire_UpdateCaptainKey 0xC32AE0 follows that link at every Space enter; on a guest it could name an
  unrelated creation); re-read on a captain change, on the way back into Space and every 30 s. `coop.creations status`:
  "captain lists: ... here=N", one "host captain list" line per registered list; `coop.captain` "props=1" (the game's
  CaptainProps_Get finds a list for the empire's captain), `coop.captain plant` (tests).
* BUG-1262: the copy's records are the sender's model records, creaturedata and list under 0x7A...... (its metadata's own
  key at +0x14 rewritten), at priority 1000; the bake is asked outside the frame every 0.5 s in an adventure; only a bake
  state 1 lets the puppet use it (a creature made from an unbaked key stays white, BUG-1321), and the puppet is made again
  in the frame (C.appearance_changed from tick, never from an outside-frame task: BUG-1254's teardown). `coop.creations
  status`: "captains: ... baked=N shown=N", "player N captain: <copy> (orig <key>) bake=B look=L".
* BUG-1237: the own creature's bake is asked (game::model_baked with the request) once its key resolves here
  (key_known + species_by_key) and 1 s after the avatar came, every 0.5 s; the swap waits for bake 1 at most 5 s after the
  key was wanted; with the switch off the state is only read. "own prebake: fix asks waits swap_bake baked unbaked".
  A change of the own creature in a running world (the co-op window) has no settle wait of its own: that is where the
  report's 2 s of plain green came from (inferred, the night run measures it).

## Small Cell graduates (2026-12-19, fix/stability-dec19)
<a id="creations-small-cell-graduates"></a>

BUG-1911. The seven original creatures in the lab profile had 2,639 to 10,486 bytes
per BEM. After the Cell to Creature transition in `out/lab/20261219-124108` there
were eight. The new record in EditorSaves.package had 876 bytes on disk, in the
uncompressed size field and after reading. Its first bytes were `D3 7E 65 48 05 00 00 00`.
The original size range describes a particular fixture. Use the magic and the declared
size to check DBPF reads. A 1,000-byte minimum rejects this new creation.
