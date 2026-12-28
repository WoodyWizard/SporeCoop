#include "savestrip.h"

#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

#include "call_guard.h"
#include "game.h"
#include "npc.h"
#include "pause_guard_rt.h"
#include "savestrip_rule.h"
#include "sporekit_game.hpp"
#include "store.h"
#include "world.h"
#include "fixes.h"

namespace savestrip {

static const SkHost* H;
static SkMod* M;
static bool g_on = true;
COOP_FIX("savestrip.on", "BUG-0020", g_on, "saves: our puppets, proxies and their herds are kept out of saves (coop.savestrip 0|1)");
static std::vector<Filter> g_filters;
static void* g_last_ser;      // the COMSerializer of the save being written
static double g_last_write;   // when Write ran last
// BUG-0255: one list per save: a new serializer or a new frame starts it (savestrip_rule.h), not a
// 0.5 s pause. `coop.fix savestrip.per_save off`: the 0.5 s rule of 0.7.3.0 (unsafe: a second
// save soon after can write a game object at a freed puppet's address as null).
static bool g_per_save_fix = true;
COOP_FIX_UNSAFE("savestrip.per_save", "BUG-0255", g_per_save_fix, "saves: every save builds its own list of our objects");
static uint32_t g_frame, g_save_first_frame, g_save_last_frame, g_max_span;
static SaveState g_save_state;
static std::unordered_set<void*> g_ours; // this save's objects of ours (bases and their Cast pointers)
static uint32_t g_saves, g_nulled, g_offthread, g_last_count;

constexpr uint32_t kCreatureNoun = 0x018EB45Eu;
constexpr uint32_t kSerializableIID = 0x0179C807u; // what WriteObjectPointer 0x69D950 casts to
constexpr uint32_t kBehaviorAgentIID = 0x011C0BA3u; // what cGameBehaviorManager::Read 0xB0E570 reads into +0x20
// Verified against retail SporebinEP1/SporeApp.exe:
// - 0x00B3D360 (cGameBehaviorManager::Get): A1 D8 EA 67 01 C3 -> returns base cGameBehaviorManager*
// - 0x00B61C9B instantiates via ctor 0x00B0D830 and stores base at 0x0167EAD8
// - 0x00B0D830 writes primary vtable 0x0145CBB8 at base+0x00, ISimulatorStrategy vtable 0x0145CB68 at base+0x04,
//   and initializes the job vector at base+0x24/+0x28/+0x2C (i.e. subobject (base+4)+0x20/+0x24/+0x28)
// - Write 0x00B0D1B0, Read 0x00B0E570, and Update 0x00B0EA40 take subobject base+4 and read sub+0x20/+0x24
// - 0x00C69FF0 (cHerd::Read): primary vtable 0x01471B80 +0x24 (thiscall bool(cHerd*, ISerializerStream*) ret 4);
//   deserializes mHerd (+0x40..+0x44) via Read_00acde50 (cHerd_sAttributes at 0x01577BC8)
// - 0x00ACDE50 (POSSE_ATTR::Read): cdecl bool(ISerializerStream*, eastl::vector<intrusive_ptr<cCreatureAnimal>>*)
//   plain ret; deserializes cPosseSimulator::mPosseMembers (+0x1C) and cHerd::mHerd (+0x40), pushing nullptr for
//   stripped references. Note: clobbers its own arg2 stack slot as a scratch local inside the loop.
constexpr uintptr_t kBehaviorMgrGetVA = 0x00B3D360u;
constexpr uintptr_t kBehaviorMgrSubVtableVA = 0x0145CB68u;
constexpr uintptr_t kHerdReadVA = 0x00C69FF0u;
constexpr uintptr_t kPosseAttrReadVA = 0x00ACDE50u;
static uintptr_t a_BhvMgrGet;
static bool g_rebuilt_in_start = false;
static uint32_t g_bhv_stripped = 0;
static uint32_t g_kept_herds_compacted = 0;
static uint32_t g_herd_read_nulls = 0;
static uint32_t g_posse_read_nulls = 0;

void add_filter(Filter fn) { g_filters.push_back(fn); }
static void (*g_write_watch)();
static void* g_watch_ser;
static uint32_t g_watch_frame;
void set_write_watch(void (*f)()) { g_write_watch = f; }
static std::vector<std::pair<void (*)(), void (*)()>> g_save_hooks;
static std::vector<std::pair<void (*)(), void (*)(bool)>> g_save_game_hooks;
static bool g_save_game_hooked = false;
static bool g_hooks_ended = true;
static bool g_save_game_hooks_ended = true; // not a lab switch: SEH-unwind recovery latch for g_save_game_hooks (BUG-1747)
static bool g_world_save_hooks_ran = false; // BUG-1675: prevent mid-COMSerializer double start_hooks()
static int g_world_save_depth = 0;
CALL_GUARD("savestrip.world_save_hooks_ran", g_world_save_hooks_ran);
CALL_GUARD_DEPTH("savestrip.world_save_depth", g_world_save_depth);
void add_save_hooks(void (*start)(), void (*end)()) { g_save_hooks.push_back({start, end}); }
void add_save_game_hooks(void (*before)(), void (*after)(bool wrote)) { g_save_game_hooks.push_back({before, after}); }
bool save_game_hooked() { return g_save_game_hooked; }
void set_enabled(bool on) { g_on = on; }

// ---- BUG-1315: keys of ours in the save streams (savestrip.h add_key_filter) ----
// `coop.fix savestrip.keys off`: every key goes into the save as the object holds it (0.7.16 before the fix: the guest's
// species reached the host's save through its members' and citizens' records, the herds and wild creatures of its
// species, and the main stream; lab 20261119-095414)
static bool g_key_fix = true;
COOP_FIX("savestrip.keys", "BUG-1315", g_key_fix,
         "saves: no key of a guest's species line goes into a save, whatever object holds it (the world's species instead)");
static std::vector<KeyFilter> g_key_filters;
static bool g_world_saving;     // inside SaveGame (main thread)
CALL_GUARD("savestrip.world_saving", g_world_saving);
static bool g_save_any_write;   // the save of this frame has written its first object reference
static uint32_t g_key_raw, g_key_events;
static uint32_t g_key_seen, g_key_rewritten, g_key_early, g_key_off, g_key_save_n, g_key_save_early, g_key_save_off;
void add_key_filter(KeyFilter fn) { g_key_filters.push_back(fn); }
static bool saving_now() { return g_world_saving || !g_hooks_ended; }

struct Holder {
    const void* p;
    void* obj;
    uint32_t noun;
    uintptr_t off;
};
// (the log's first lines of a save) the game object whose memory holds the key, by the noun list
static Holder holder_of(const void* p)
{
    Holder h{p, nullptr, 0, 0};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            Holder* x = (Holder*)u;
            uintptr_t a = (uintptr_t)x->p, b = (uintptr_t)o;
            if (a >= b && a - b < 0x2000 && (!x->obj || a - b < x->off)) {
                x->obj = o;
                x->noun = noun;
                x->off = a - b;
            }
            return true;
        },
        &h);
    return h;
}

// Stream_WriteResourceKey 0xAE2DC0: cdecl(ISerializerStream*, const ResourceKey*) -> the stream; writes group, type,
// instance (big-endian in the file). Callers: the key attribute writer 0xAE33D0 (every class's key fields) and 11
// direct writers (Ghidra 2026-11-19).
using WriteKey_t = void*(SK_CDECL*)(void*, const uint32_t*);
static WriteKey_t o_WriteKey;
static void* SK_CDECL h_WriteKey(void* stream, const uint32_t* key)
{
    if (!key || g_key_filters.empty() || !game::on_main() || !saving_now() || IsBadReadPtr(key, 12))
        return o_WriteKey(stream, key);
    uint32_t k[3] = {key[0], key[1], key[2]};
    bool hit = false;
    for (KeyFilter f : g_key_filters)
        if (f(k)) {
            hit = true;
            break;
        }
    if (!hit)
        return o_WriteKey(stream, key);
    g_key_seen++;
    bool early = !g_save_any_write;
    if (!g_key_fix || !g_on) {
        g_key_off++;
        g_key_save_off++;
    } else {
        g_key_rewritten++;
        g_key_save_n++;
        if (early) {
            g_key_early++;
            g_key_save_early++;
        }
    }
    if (g_key_save_n + g_key_save_off <= 8) {
        Holder h = holder_of(key);
        H->log(M, SK_INFO,
               "save: key %08X.%08X of a species line %s (by %08X, in noun %08X +0x%X%s) (BUG-1315)", key[0], key[1],
               g_key_fix && g_on ? "written as the world's" : "written as it is (savestrip.keys off)",
               (uint32_t)((uintptr_t)__builtin_return_address(0) - H->rebase(0)), h.noun, (unsigned)h.off,
               early ? ", before the save's first object" : "");
    }
    return o_WriteKey(stream, g_key_fix && g_on ? k : key);
}
// IO::WriteInt32 0x93A9E0: cdecl bool(IStream*, const uint32_t* p, int count, int endian). A save's arrays of dwords
// (endian 1: as they are in memory) can hold keys as a block: {instance, type, group} (a ResourceKey) or {type,
// instance, group} (the event records of 0xE39890: a baby's 0x782E0768 named the guest's species twice in the host's
// Tribe save, lab 20261119-112418). Only blocks of 3 dwords or more while a save is written are looked at.
using WriteInt32_t = bool(SK_CDECL*)(void*, const uint32_t*, int, int);
static WriteInt32_t o_WriteInt32;
// BUG-1274 (lab 20261119-141949 civ_own_designs): an event of the host's main stream named the guest's vehicle design
// {0x24682294, 7BE222FB, 0x40646200}: the dword blocks and the event lists are looked at for the design kinds of a line
// too (creature, cell 0x3D97A8E4, vehicle, and building models), the filters decide
static bool line_key_type(uint32_t t) { return is_line_key_type(t); }
static bool SK_CDECL h_WriteInt32(void* s, const uint32_t* p, int count, int endian)
{
    if (count < 3 || count > 0x10000 || !p || g_key_filters.empty() || !saving_now() || !game::on_main() ||
        IsBadReadPtr(p, (size_t)count * 4))
        return o_WriteInt32(s, p, count, endian);
    std::vector<uint32_t> copy;
    for (int i = 0; i < count; i++) {
        if (!line_key_type(p[i]))
            continue;
        // the type at i: {instance, type, group} = i-1, i, i+1; {type, instance, group} = i, i+1, i+2
        int at[2][3] = {{i - 1, i, i + 1}, {i + 1, i, i + 2}}; // instance, type, group
        for (auto& a : at) {
            if (a[0] < 0 || a[2] >= count || !p[a[0]])
                continue;
            uint32_t k[3] = {p[a[0]], p[a[1]], p[a[2]]};
            bool hit = false;
            for (KeyFilter f : g_key_filters)
                if (f(k)) {
                    hit = true;
                    break;
                }
            if (!hit)
                continue;
            g_key_seen++;
            if (!g_key_fix || !g_on) {
                g_key_off++;
                g_key_save_off++;
                break;
            }
            if (copy.empty())
                copy.assign(p, p + count);
            copy[a[0]] = k[0], copy[a[1]] = k[1], copy[a[2]] = k[2];
            g_key_rewritten++;
            g_key_save_n++;
            g_key_raw++;
            if (g_key_save_n <= 8)
                H->log(M, SK_INFO, "save: key %08X of a species line in a block of %d dwords written as the world's %08X "
                                   "(by %08X) (BUG-1315)",
                       p[a[0]], count, k[0], (uint32_t)((uintptr_t)__builtin_return_address(0) - H->rebase(0)));
            break;
        }
    }
    return o_WriteInt32(s, copy.empty() ? p : copy.data(), count, endian);
}

// GameEventLog_Write 0x7EB210 (thiscall(log, stream) ret 4): the game's event lists (kinds 7..12, each event a vector of
// dwords written raw, little-endian); events of 0xE39890 name species {type, instance, group} (a tribe baby's 0x782E0768
// the guest's line key twice: the main stream of the host's Tribe save, lab 20261119-113320). While a save is written
// every line key in them is the world's for the call (memory put back after it, and restored on Win32 SEH unwind).
struct EventLogKept {
    uint32_t* p;
    uint32_t v[3];
};
static std::vector<EventLogKept> g_eventlog_kept;

static void eventlog_restore_from(size_t base)
{
    if (base > g_eventlog_kept.size())
        base = 0;
    for (size_t i = g_eventlog_kept.size(); i > base; --i) {
        const EventLogKept& it = g_eventlog_kept[i - 1];
        if (it.p && !IsBadWritePtr(it.p, 12))
            memcpy(it.p, it.v, 12);
    }
    g_eventlog_kept.resize(base);
}

static void eventlog_seh_undo(void*, uintptr_t base)
{
    eventlog_restore_from((size_t)base);
}

using EventLogWrite_t = bool(SK_THISCALL*)(void*, void*);
static EventLogWrite_t o_EventLogWrite;
static bool SK_THISCALL h_EventLogWrite(void* log, void* stream)
{
    const size_t base = g_eventlog_kept.size();
    if (!g_key_filters.empty() && saving_now() && game::on_main() && !IsBadReadPtr(log, 0x30)) {
        uint32_t** buckets = *(uint32_t***)((uint8_t*)log + 8);
        uint32_t n = *(uint32_t*)((uint8_t*)log + 0xC);
        for (uint32_t kind = 7; kind <= 12 && buckets && n && n < 0x10000 && !IsBadReadPtr(buckets, n * 4); kind++) {
            uint32_t* node = buckets[kind % n];
            for (int guard = 0; node && guard < 64 && !IsBadReadPtr(node, 0x14) && node[0] != kind; guard++)
                node = (uint32_t*)node[4];
            if (!node || IsBadReadPtr(node, 0x14) || node[0] != kind)
                continue;
            uint32_t* sent = node + 1;
            int guard = 0;
            for (uint32_t* e = (uint32_t*)*sent; e && e != sent && guard < 0x4000 && !IsBadReadPtr(e, 0x1C);
                 e = (uint32_t*)*e, guard++) {
                uint32_t* b = (uint32_t*)e[5];
                uint32_t* end = (uint32_t*)e[6];
                if (!b || end < b + 3 || end - b > 0x400 || IsBadWritePtr(b, (end - b) * 4))
                    continue;
                int cnt = (int)(end - b);
                for (int i = 0; i + 2 < cnt; i++) {
                    if (!line_key_type(b[i]) || !b[i + 1])
                        continue;
                    uint32_t k[3] = {b[i + 1], b[i], b[i + 2]}; // {instance, type, group}
                    bool hit = false;
                    for (KeyFilter f : g_key_filters)
                        if (f(k)) {
                            hit = true;
                            break;
                        }
                    if (!hit)
                        continue;
                    g_key_seen++;
                    if (!g_key_fix || !g_on) {
                        g_key_off++;
                        g_key_save_off++;
                        continue;
                    }
                    g_eventlog_kept.push_back({b + i, {b[i], b[i + 1], b[i + 2]}});
                    if (g_key_save_n < 8)
                        H->log(M, SK_INFO, "save: key %08X of a species line in the event log (kind %u, event %08X) "
                                           "written as the world's %08X (BUG-1315)",
                               b[i + 1], kind, b[0], k[0]);
                    b[i] = k[1], b[i + 1] = k[0], b[i + 2] = k[2];
                    g_key_rewritten++;
                    g_key_save_n++;
                    g_key_events++;
                    i += 2;
                }
            }
        }
    }
    size_t swap_mark = 0;
    const bool opened = g_eventlog_kept.size() > base;
    if (opened)
        swap_mark = game::swap_open(eventlog_seh_undo, nullptr, (uintptr_t)base, "savestrip.eventlog");
    bool r = o_EventLogWrite(log, stream);
    if (opened)
        game::swap_close(swap_mark);
    eventlog_restore_from(base);
    return r;
}

static void key_save_done()
{
    if (g_key_save_n || g_key_save_off)
        H->log(M, SK_INFO, "save: %u keys of a species line written as the world's (%u before the first object), %u as "
                           "they are (BUG-1315)",
               g_key_save_n, g_key_save_early, g_key_save_off);
    g_key_save_n = g_key_save_early = g_key_save_off = 0;
    g_save_any_write = false;
}

static void avatar_herd_save_end();
static void kept_herds_save_start();
static void kept_herds_save_end();
static void behavior_mgr_save_start();
static void behavior_mgr_save_end();
static void rebuild();

static void end_hooks()
{
    if (!g_eventlog_kept.empty())
        eventlog_restore_from(0);
    g_rebuilt_in_start = false;
    kept_herds_save_end();
    behavior_mgr_save_end();
    if (!g_hooks_ended) {
        g_hooks_ended = true;
        for (auto& h : g_save_hooks)
            h.second();
        key_save_done();
    }
    avatar_herd_save_end();
}

static void start_hooks()
{
    if (!g_hooks_ended) // a second save in the same frame: the first one's objects back first
        end_hooks();
    for (auto& h : g_save_hooks)
        h.first();
    g_hooks_ended = false;
    if (g_on) {
        rebuild();
        g_rebuilt_in_start = true;
        behavior_mgr_save_start();
        kept_herds_save_start();
    }
}

void world_save(bool begin)
{
    if (!game::on_main())
        return;
    if (begin) {
        if (g_world_save_depth++ == 0) {
            g_world_saving = true;
            // BUG-1315 / BUG-1675: run save hooks once at SaveGame entry before the main stream's first
            // keys; h_Write checks g_world_save_hooks_ran so it never re-runs save_end -> save_start
            // mid-COMSerializer::Write.
            if (g_on && g_key_fix) {
                start_hooks();
                g_world_save_hooks_ran = true;
            }
        }
    } else {
        if (g_world_save_depth > 0 && --g_world_save_depth == 0) {
            g_world_saving = false;
            g_world_save_hooks_ran = false;
            // BUG-1747: synchronously restore save hooks and avatar_herd before g_save_game_hooks.second(),
            // store::after_save(), world::on_host_save(), UI, and Herd_Update run on the save frame
            end_hooks();
        }
    }
}
bool enabled() { return g_on; }

// BUG-1675: host the global cGamePersistenceManager::SaveGame hook in savestrip.cpp so non-Space
// stages (Cell/Creature/Tribe/Civ) do not depend on Space symbols to run save hooks and store::after_save.
// P1-04: EP1 0x00B29000 reads flag as a 1-byte bool (cmp BYTE PTR [esp+0x120], bl at 0x00B2909E);
// internal stage-transition snapshot saves (0x00B2A240 -> L"snapshot.spo", flag == 0) must still run
// WorldSaveScope + savestrip, but must NOT trigger campaign-save side effects (store::after_save,
// world::on_host_save, or g_save_game_hooks after(true)).
using SaveGame_t = void(SK_THISCALL*)(void*, const char16_t*, uint8_t);
static SaveGame_t o_SaveGame;
static void SK_THISCALL h_SaveGame(void* mgr, const char16_t* name, uint8_t flag)
{
    if (!g_save_game_hooks_ended) {
        g_save_game_hooks_ended = true;
        for (auto& h : g_save_game_hooks)
            if (h.second)
                h.second(false);
    }
    g_save_game_hooks_ended = false;
    for (auto& h : g_save_game_hooks)
        if (h.first)
            h.first();
    // BUG-1700: RAII scope ensures world_save(false) runs on C++ unwind; CALL_GUARD + savestrip::tick()
    // recover g_world_save_depth/g_world_saving/g_world_save_hooks_ran and avatar_herd_save_end() if a
    // Win32 SEH fault unwinds past this frame.
    struct WorldSaveScope {
        WorldSaveScope() { world_save(true); }
        ~WorldSaveScope() { world_save(false); }
        WorldSaveScope(const WorldSaveScope&) = delete;
        WorldSaveScope& operator=(const WorldSaveScope&) = delete;
    };
    {
        pause_guard::ScopedSaveGame save_pause_allow; // BUG-2034: NEVER suppress disk-write SaveGame pauses
        WorldSaveScope save_scope;
        o_SaveGame(mgr, name, flag);
    }
    bool wrote = name && *name && flag != 0 && _wcsicmp((const wchar_t*)name, L"snapshot.spo") != 0;
    g_save_game_hooks_ended = true;
    for (auto& h : g_save_game_hooks)
        if (h.second)
            h.second(wrote);
    if (wrote) {
        store::after_save(pstore::world_of_game_key(world::current_game_key())); // E1 (BUG-1149, BUG-2127): per-player store follows every save of the game (any stage)
        world::on_host_save(); // BUG-0869: invalidate older Cell warm reconnect receipts after any host save
    }
}

// a herd made by CreateHerd(pos, species, 0, 0, 0, 0) for a puppet or a proxy: no archetype (+0x88),
// no nest (+0x160), not the avatar's (+0x84). Every herd of the game has an archetype
// (docs/re/creature.md 12).
static bool own_kind_herd(void* h)
{
    return h && !IsBadReadPtr(h, 0x21C) && game::object_alive(h) && game::noun_id(h) == game::kHerdNoun &&
           *(uint32_t*)((uint8_t*)h + 0x88) == 0 && !game::herd_nest(h) && !*(uint8_t*)((uint8_t*)h + 0x84);
}

// the creature stage: a puppet or a proxy of ours (never a member of the player's pack) whose herd
// is a herd made for it, and that herd when every creature in it is stripped. A creature of the
// game in such a herd (a console-spawned companion recruited into the pack, a test's NPC) keeps
// itself and its herd: a null member of the pack faults every frame after the load. Not stripped
// (not checked what a null member does on load): a puppet in the avatar's herd (the fallback for a
// partner whose creation is unknown), a guest's proxies in the nest herds of the game.
static bool g_owner_fix = true; // tests: `coop.savestrip owner 0` strips by herd kind alone (the first version)
COOP_FIX("savestrip.owner", "BUG-0020", g_owner_fix, "saves: only herds made for our objects are stripped, never a pack member");
static std::unordered_set<void*> g_strip_herds, g_keep_herds;
static bool g_pending_fix = true;
COOP_FIX("savestrip.pending", "BUG-0256", g_pending_fix, "saves: creatures waiting for a deferred destroy are kept out of saves like puppets");
// BUG-0255: a herd made for a puppet stayed in the world empty after its partner left (herds are
// reused per species and never destroyed) and went into every save: the owner rule only stripped
// herds that still held a creature of ours. Now an own-kind herd with no members is stripped too,
// when it is surely empty (savestrip_rule.h).
// BUG-1067: the empty-herd rule asks whether the herd is one the mod made (game::our_herd), not only whether it
// looks like one: in Civ the game's own herds have no archetype and no nest either, and every empty one of them was
// left out of every Civ save (77 in a guest's save, the host's too). `coop.fix savestrip.our_herds off`: by the
// look alone (0.7.13).
static bool g_our_herds_fix = true;
COOP_FIX("savestrip.our_herds", "BUG-1067", g_our_herds_fix, "saves: only empty herds the mod made are kept out of saves, never the game's own (Civ's look like ours)");
static uint32_t g_empty_kept_game; // empty own-kind herds kept because they are the game's (BUG-1067)
static std::unordered_set<void*> g_herd_seen; // herds some creature of this save points at
static bool g_unreadable;                     // a creature of this save could not be read
static uint32_t g_empty_stripped;
static uint32_t g_fallback_stripped;          // BUG-1675: fallback puppets stripped from avatar_herd

// BUG-1675 (#6): fallback puppets spawned inside avatar_herd cannot be nulled in place (Herd_Update
// faults on null members in +0x40..+0x44); temporarily compact them out of avatar_herd's member vector
// around save (preserving refcounts and vector capacity) and mark them in g_ah_removed so creature_filter
// strips any other reference to them during COMSerializer::Write. Store LiveRef (pointer + serial + noun)
// so deferred SEH recovery never writes back into a freed/reused herd or dead creature pointer.
static game::LiveRef g_ah_herd{};
static std::unordered_set<void*> g_ah_removed;
static std::vector<game::LiveRef> g_ah_removed_vec;

static void avatar_herd_save_start()
{
    g_ah_herd = {};
    g_ah_removed.clear();
    g_ah_removed_vec.clear();
    if (!g_on)
        return;
    void* av = game::avatar_field();
    void* ah = game::avatar_herd();
    if (!ah && av && !IsBadReadPtr(av, 0x1680))
        ah = game::herd_of(av);
    if (!ah || IsBadReadPtr((uint8_t*)ah + 0x40, 12))
        return;
    game::LiveRef ah_ref = game::live_ref(ah, game::kHerdNoun);
    if (!ah_ref)
        return;
    void** b = *(void***)((uint8_t*)ah + 0x40);
    void**& e = *(void***)((uint8_t*)ah + 0x44);
    if (!b || e <= b || IsBadWritePtr(b, (size_t)((uint8_t*)e - (uint8_t*)b)))
        return;
    void** w = b;
    for (void** p = b; p != e; ++p) {
        void* c = *p;
        bool fallback_ours = c && c != av && !game::pack_member(c) &&
                             (game::is_puppet(c) || (g_pending_fix && game::proxy_destroy_pending(c)));
        if (fallback_ours) {
            game::LiveRef cr = game::live_ref(c, kCreatureNoun);
            if (cr) {
                g_ah_removed.insert(c);
                g_ah_removed_vec.push_back(cr);
            } else {
                *w++ = c;
            }
        } else {
            *w++ = c;
        }
    }
    if (!g_ah_removed_vec.empty()) {
        for (void** p = w; p != e; ++p)
            *p = nullptr;
        e = w;
        g_ah_herd = ah_ref;
        g_fallback_stripped += (uint32_t)g_ah_removed_vec.size();
    }
}

static void avatar_herd_save_end()
{
    if (g_ah_herd && !g_ah_removed_vec.empty()) {
        if (void* ah = game::live(g_ah_herd)) {
            if (!IsBadReadPtr((uint8_t*)ah + 0x40, 12)) {
                void** b = *(void***)((uint8_t*)ah + 0x40);
                void**& e = *(void***)((uint8_t*)ah + 0x44);
                void** cap = *(void***)((uint8_t*)ah + 0x48);
                std::vector<void*> restore;
                restore.reserve(g_ah_removed_vec.size());
                for (const game::LiveRef& r : g_ah_removed_vec) {
                    if (game::alive(r))
                        restore.push_back(r.p);
                }
                if (!restore.empty() && b && e >= b && cap >= e && (size_t)(cap - e) >= restore.size() &&
                    !IsBadWritePtr(e, restore.size() * sizeof(void*))) {
                    for (void* p : restore)
                        *e++ = p;
                }
            }
        }
    }
    g_ah_herd = {};
    g_ah_removed.clear();
    g_ah_removed_vec.clear();
}

static bool herd_members(void* h, bool& empty)
{
    if (IsBadReadPtr((uint8_t*)h + 0x40, 8))
        return false;
    void** b = *(void***)((uint8_t*)h + 0x40);
    void** e = *(void***)((uint8_t*)h + 0x44);
    if (e < b || (b && e > b && IsBadReadPtr(b, (size_t)((uint8_t*)e - (uint8_t*)b))))
        return false;
    empty = e == b;
    return true;
}

static bool creature_filter(void* o, uint32_t noun)
{
    if (noun == game::kHerdNoun) {
        if (!own_kind_herd(o))
            return false;
        if (!g_owner_fix)
            return true;
        if (g_strip_herds.count(o) && !g_keep_herds.count(o))
            return true;
        if (g_strip_herds.count(o) || g_keep_herds.count(o))
            return false;
        bool empty = false, readable = herd_members(o, empty);
        if (!strip_empty_herd(readable, empty, g_herd_seen.count(o) != 0, g_unreadable))
            return false;
        if (g_our_herds_fix && !game::our_herd(o)) { // BUG-1067: an empty herd of the game's
            g_empty_kept_game++;
            return false;
        }
        g_empty_stripped++;
        return true;
    }
    if (noun != kCreatureNoun)
        return false;
    if (IsBadReadPtr(o, 0x1680)) {
        g_unreadable = true;
        return false;
    }
    g_herd_seen.insert(game::herd_of(o)); // every creature, the avatar and the pack included
    if (o == game::avatar_field()) // (avatar() is null during the quit message's save, BUG-0264)
        return false;
    // A detached guest proxy may still be in a vanilla nest or posse until DestroyInstance.
    // Vote before the herd test so rebuild also strips it from behavior and kept herd vectors.
    if (g_pending_fix && game::proxy_destroy_pending(o))
        return true;
    if (g_ah_removed.count(o)) // BUG-1675 (#6): fallback puppet removed from avatar_herd for this save
        return true;
    void* h = game::herd_of(o);
    if (!own_kind_herd(h))
        return false;
    if (!g_owner_fix)
        return true;
    // BUG-0256: a creature waiting for its deferred destroy (a stray removed during the evolution
    // cinematic) is ours too: herds are reused per species, and the herd it shared with the
    // partner's new puppet was kept for it with a null where the puppet was stripped; the guest that
    // loaded that save faulted every frame in Herd_Update.
    // CORE-12: g_strip_herds / g_keep_herds are populated in rebuild() AFTER all registered creature
    // filters have voted on o, so creatures stripped by later filters (e.g. npc.cpp) do not pin an
    // empty mod-created own_kind_herd into g_keep_herds.
    return !game::pack_member(o) &&
           (game::is_puppet(o) || npc::is_proxy(o));
}

// P0-01: temporarily compact stripped objects out of cGameBehaviorManager's update vector
// (subobject (base+4)+0x20..+0x24 = base+0x24..+0x28) around save so Write (0x00B0D1B0) never writes
// null entries into .spo saves. Uses LiveRef for SEH-safe restoration (matching avatar_herd_save_start/end).
struct BhvRemoved {
    void* slot_ptr;
    game::LiveRef owner;
};
static std::unordered_map<void*, game::LiveRef> g_bhv_ours;
static std::vector<BhvRemoved> g_bhv_removed;
static uint8_t* g_bhv_sub = nullptr;

static uint8_t* behavior_mgr_sub()
{
    if (!a_BhvMgrGet || !H)
        return nullptr;
    void* bm = skg::cdecl_call<void*>(a_BhvMgrGet);
    if (!bm || IsBadReadPtr(bm, 0x30))
        return nullptr;
    uint8_t* sub = (uint8_t*)bm + 4;
    if (*(uintptr_t*)sub != H->rebase(kBehaviorMgrSubVtableVA))
        return nullptr;
    return sub;
}

static void behavior_mgr_save_start()
{
    if (!g_on || g_bhv_ours.empty() || !g_bhv_removed.empty())
        return;
    uint8_t* sub = behavior_mgr_sub();
    if (!sub || IsBadReadPtr(sub + 0x20, 12))
        return;
    void** b = *(void***)(sub + 0x20);
    void**& e = *(void***)(sub + 0x24);
    if (!b || e <= b || IsBadWritePtr(b, (size_t)((uint8_t*)e - (uint8_t*)b)))
        return;
    void** w = b;
    for (void** p = b; p != e; ++p) {
        void* el = *p;
        auto it = el ? g_bhv_ours.find(el) : g_bhv_ours.end();
        if (it != g_bhv_ours.end() && it->second) {
            g_bhv_removed.push_back({el, it->second});
        } else {
            *w++ = el;
        }
    }
    if (!g_bhv_removed.empty()) {
        for (void** p = w; p != e; ++p)
            *p = nullptr;
        e = w;
        g_bhv_sub = sub;
        g_bhv_stripped += (uint32_t)g_bhv_removed.size();
    }
}

static void behavior_mgr_save_end()
{
    if (g_bhv_sub && !g_bhv_removed.empty()) {
        uint8_t* sub = behavior_mgr_sub();
        if (sub && sub == g_bhv_sub && !IsBadReadPtr(sub + 0x20, 12)) {
            void** b = *(void***)(sub + 0x20);
            void**& e = *(void***)(sub + 0x24);
            void** cap = *(void***)(sub + 0x28);
            std::vector<void*> restore;
            restore.reserve(g_bhv_removed.size());
            for (const BhvRemoved& r : g_bhv_removed) {
                if (game::alive(r.owner))
                    restore.push_back(r.slot_ptr);
            }
            if (!restore.empty() && b && e >= b && cap >= e && (size_t)(cap - e) >= restore.size() &&
                !IsBadWritePtr(e, restore.size() * sizeof(void*))) {
                for (void* p : restore)
                    *e++ = p;
            }
        }
    }
    g_bhv_sub = nullptr;
    g_bhv_removed.clear();
}

// VA-P0-01: temporarily compact every creature in g_ours (plus any pre-existing null) out of every kept
// cHerd::mHerd (+0x40..+0x44) around save so cHerd::Write never bakes nullptr entries into mixed
// own_kind_herd / nest / domesticated herds (which otherwise crash frame-1 cHerd::Update on reload).
// Tracks removed members by LiveRef so SEH unwind recovery never restores into freed herds or dead creatures.
struct KeptHerdRemoved {
    game::LiveRef herd{};
    std::vector<game::LiveRef> removed;
};
static std::vector<KeptHerdRemoved> g_kept_herds_removed;

static void kept_herds_save_start()
{
    if (!g_on || g_ours.empty() || !g_kept_herds_removed.empty())
        return;
    game::for_each_object(
        [](void* h, uint32_t noun, void*) {
            if (noun != game::kHerdNoun || !h || g_ours.count(h))
                return true;
            if (IsBadReadPtr((uint8_t*)h + 0x40, 12))
                return true;
            void** b = *(void***)((uint8_t*)h + 0x40);
            void**& e = *(void***)((uint8_t*)h + 0x44);
            if (!b || e <= b || (size_t)(e - b) > 4096u ||
                IsBadWritePtr(b, (size_t)((uint8_t*)e - (uint8_t*)b)))
                return true;
            game::LiveRef href = game::live_ref(h, game::kHerdNoun);
            if (!href)
                return true;
            KeptHerdRemoved entry;
            entry.herd = href;
            size_t dropped = compact_ptr_span(b, e, [&](void* c) {
                if (!c)
                    return true;
                if (!g_ours.count(c))
                    return false;
                if (game::LiveRef cr = game::live_ref(c, kCreatureNoun))
                    entry.removed.push_back(cr);
                return true;
            });
            if (dropped > 0) {
                g_kept_herds_compacted += (uint32_t)dropped;
                if (!entry.removed.empty())
                    g_kept_herds_removed.push_back(std::move(entry));
            }
            return true;
        },
        nullptr);
}

static void kept_herds_save_end()
{
    for (const KeptHerdRemoved& entry : g_kept_herds_removed) {
        void* h = game::live(entry.herd);
        if (!h || entry.removed.empty() || IsBadReadPtr((uint8_t*)h + 0x40, 12))
            continue;
        void** b = *(void***)((uint8_t*)h + 0x40);
        void**& e = *(void***)((uint8_t*)h + 0x44);
        void** cap = *(void***)((uint8_t*)h + 0x48);
        std::vector<void*> restore;
        restore.reserve(entry.removed.size());
        for (const game::LiveRef& r : entry.removed) {
            if (game::alive(r))
                restore.push_back(r.p);
        }
        if (!restore.empty() && b && e >= b && cap >= e && (size_t)(cap - e) >= restore.size() &&
            !IsBadWritePtr(e, restore.size() * sizeof(void*))) {
            for (void* p : restore)
                *e++ = p;
        }
    }
    g_kept_herds_removed.clear();
}

static void rebuild()
{
    g_ours.clear();
    g_bhv_ours.clear();
    g_strip_herds.clear();
    g_keep_herds.clear();
    g_herd_seen.clear();
    g_unreadable = false;
    // creatures first (they decide their herds), then the herds
    for (int pass = 0; pass < 2; pass++)
        game::for_each_object(
        [](void* o, uint32_t noun, void* ctx) {
            if ((noun == game::kHerdNoun) != (*(int*)ctx == 1))
                return true;
            bool stripped = false;
            for (Filter f : g_filters)
                if (f(o, noun)) {
                    stripped = true;
                    g_ours.insert(o);
                    void* ser = game::cast(o, kSerializableIID);
                    if (ser)
                        g_ours.insert(ser);
                    if (game::LiveRef ref = game::live_ref(o, noun)) {
                        g_bhv_ours[o] = ref;
                        if (ser)
                            g_bhv_ours[ser] = ref;
                        if (void* bhv = game::cast(o, kBehaviorAgentIID))
                            g_bhv_ours[bhv] = ref;
                    }
                    break;
                }
            // CORE-12: record herd keep/strip votes AFTER every registered filter has voted on this creature,
            // preserving g_herd_seen for all creatures and BUG-1067 game::our_herd() for empty herds.
            if (*(int*)ctx == 0 && noun == kCreatureNoun && !IsBadReadPtr(o, 0x1680)) {
                void* h = game::herd_of(o);
                g_herd_seen.insert(h);
                if (g_owner_fix && own_kind_herd(h))
                    (stripped ? g_strip_herds : g_keep_herds).insert(h);
            }
            return true;
        },
        &pass);
}

// COMSerializer::Write 0x6A05F0: thiscall(COMSerializer*, ISerializerStream*, ISPSerializable* obj)
// ret 8 -> bool. Writes the pointer as the reference id (0 for null), the noun id, and queues obj for
// SaveClassObjects 0x69FB90 (which writes its record).
using Write_t = bool(SK_THISCALL*)(void*, void*, void*);
static Write_t o_Write;
static bool SK_THISCALL h_Write(void* self, void* stream, void* obj)
{
    if (g_write_watch && (self != g_watch_ser || g_frame != g_watch_frame) && game::on_main()) {
        g_watch_ser = self;
        g_watch_frame = g_frame;
        g_write_watch();
    }
    if (!g_on || !obj)
        return o_Write(self, stream, obj);
    if (!game::on_main()) { // not a save of the world (those run on the main thread)
        g_offthread++;
        return o_Write(self, stream, obj);
    }
    double now = H->time_seconds();
    // a new serializer (each save opens its own) or a new frame (BUG-0255; before: a 0.5 s pause):
    // a new save. The set is made once per save, from the live noun list (never a pointer of an
    // older frame).
    bool fresh = new_save(g_save_state, self, g_frame);
    if (!g_per_save_fix)
        fresh = self != g_last_ser || now - g_last_write > 0.5;
    if (self != g_last_ser || now - g_last_write > 0.5) { // the measure: frames one save spans
        g_save_first_frame = g_frame;
    }
    g_save_last_frame = g_frame;
    if (g_save_last_frame - g_save_first_frame > g_max_span)
        g_max_span = g_save_last_frame - g_save_first_frame;
    if (fresh) {
        if (!g_world_save_hooks_ran) {
            start_hooks();
            if (g_world_saving)
                g_world_save_hooks_ran = true;
        }
        if (g_rebuilt_in_start) {
            g_rebuilt_in_start = false;
        } else {
            rebuild();
            behavior_mgr_save_start();
            kept_herds_save_start();
        }
        g_saves++;
        g_last_count = (uint32_t)g_ours.size();
        g_last_ser = self;
        if (!g_ours.empty())
            H->log(M, SK_INFO, "save: %u objects of ours are kept out of it", g_last_count);
    }
    g_last_write = now;
    g_save_any_write = true;
    if (g_ours.count(obj)) {
        g_nulled++;
        return o_Write(self, stream, nullptr);
    }
    return o_Write(self, stream, obj);
}

// cGameBehaviorManager (simulator subsystem, vtable 0x0145CB68) keeps a vector of the objects it
// updates every frame at +0x20 / +0x24 (4-byte intrusive pointers); our creatures are in it. Its
// Read 0xB0E570 (slot +0x2C, thiscall(mgr, stream) ret 4) reads our null references back as null
// entries, and its update 0xB0EA40 calls vt+0x1C on each entry without a null check: a fault every
// frame (seen: 0xB0EC8C). After the read the null entries are taken out.
using BhvRead_t = int(SK_THISCALL*)(void*, void*);
static BhvRead_t o_BhvRead;
static uint32_t g_bhv_nulls;
static int SK_THISCALL h_BhvRead(void* mgr, void* stream)
{
    int r = o_BhvRead(mgr, stream);
    if (!g_on || IsBadReadPtr(mgr, 0x2C))
        return r;
    void**& b = *(void***)((uint8_t*)mgr + 0x20);
    void**& e = *(void***)((uint8_t*)mgr + 0x24);
    if (!b || e < b)
        return r;
    void** w = b;
    for (void** p = b; p != e; ++p)
        if (*p)
            *w++ = *p;
    g_bhv_nulls += (uint32_t)(e - w);
    for (void** p = w; p != e; ++p)
        *p = nullptr;
    e = w;
    return r;
}

// VA-P0-01 backstop: cHerd::Read (verified retail EP1 0x00C69FF0, thiscall bool(cHerd*, stream) ret 4)
// pushes nullptr entries into mHerd (+0x40..+0x44) if an older save baked a stripped creature reference.
// Compact any nulls out immediately after Read so frame-1 cHerd::Update never dereferences nullptr.
using HerdRead_t = bool(SK_THISCALL*)(void*, void*);
static HerdRead_t o_HerdRead;
static bool SK_THISCALL h_HerdRead(void* herd, void* stream)
{
    bool r = o_HerdRead(herd, stream);
    if (!g_on || !herd || IsBadReadPtr((uint8_t*)herd + 0x40, 8))
        return r;
    void** b = *(void***)((uint8_t*)herd + 0x40);
    void**& e = *(void***)((uint8_t*)herd + 0x44);
    if (!b || e <= b || (size_t)(e - b) > 4096u || IsBadWritePtr(b, (size_t)((uint8_t*)e - (uint8_t*)b)))
        return r;
    size_t dropped = compact_ptr_span(b, e, [](void* c) { return c == nullptr; });
    if (dropped > 0)
        g_herd_read_nulls += (uint32_t)dropped;
    return r;
}

// CC-02 defense-in-depth: POSSE_ATTR::Read (verified retail EP1 0x00ACDE50, cdecl bool(stream, vec) plain ret)
// deserializes eastl::vector<intrusive_ptr<cCreatureAnimal>> (including cPosseSimulator::mPosseMembers) and pushes
// nullptr entries for stripped references, causing a Frame-1 AV crash at 0x00D53773. Compact any null entries out
// immediately after Read so already-corrupted .spo saves auto-repair on load.
using PosseAttrRead_t = bool(__cdecl*)(void*, void*);
static PosseAttrRead_t o_PosseAttrRead;
static bool __cdecl h_PosseAttrRead(void* stream, void* vec)
{
    void* target_vec = vec; // 0x00ACDE50 reuses its arg2 stack slot as a scratch local pointer
    bool r = o_PosseAttrRead(stream, target_vec);
    if (!g_on || !target_vec || IsBadReadPtr(target_vec, 12))
        return r;
    void** b = *(void***)((uint8_t*)target_vec + 0x00);
    void**& e = *(void***)((uint8_t*)target_vec + 0x04);
    if (!b || e <= b || (size_t)(e - b) > 4096u || IsBadWritePtr(b, (size_t)((uint8_t*)e - (uint8_t*)b)))
        return r;
    size_t dropped = compact_ptr_span(b, e, [](void* c) { return c == nullptr; });
    if (dropped > 0)
        g_posse_read_nulls += (uint32_t)dropped;
    return r;
}

void tick()
{
    g_frame++;
    // BUG-1700: Top-of-frame recovery outside native SaveGame calls. If a Win32 SEH unwind skipped
    // world_save(false), clear stuck depth/flag state so save-end hooks (including avatar_herd_save_end)
    // always restore compacted vectors on the very next frame.
    if (g_world_save_depth > 0 || g_world_saving || g_world_save_hooks_ran) {
        g_world_save_depth = 0;
        g_world_saving = false;
        g_world_save_hooks_ran = false;
    }
    if (!g_eventlog_kept.empty())
        eventlog_restore_from(0);
    if (!g_hooks_ended && !g_world_saving)
        end_hooks();
    else {
        if (!g_kept_herds_removed.empty())
            kept_herds_save_end();
        if (g_bhv_sub || !g_bhv_removed.empty())
            behavior_mgr_save_end();
        if (g_ah_herd)
            avatar_herd_save_end();
    }
    g_rebuilt_in_start = false;
    // BUG-1747: recover g_save_game_hooks (e.g. space_allies::save_game_after) if SEH unwound past h_SaveGame
    if (!g_save_game_hooks_ended && !g_world_saving) {
        g_save_game_hooks_ended = true;
        for (auto& h : g_save_game_hooks)
            if (h.second)
                h.second(false);
    }
}

std::string status()
{
    char b[600];
    snprintf(b, sizeof b,
             "savestrip=%d saves=%u last_ours=%u nulled=%u offthread=%u behavior_stripped=%u behavior_nulls_dropped=%u "
             "kept_herds_compacted=%u herd_read_nulls=%u posse_read_nulls=%u empty_herds_stripped=%u "
             "empty_game_herds_kept=%u fallback_stripped=%u max_save_frames=%u keys=%d line_keys=%u rewritten=%u early=%u raw=%u events=%u kept_off=%u\n",
             (int)g_on, g_saves, g_last_count, g_nulled, g_offthread, g_bhv_stripped, g_bhv_nulls,
             g_kept_herds_compacted, g_herd_read_nulls, g_posse_read_nulls, g_empty_stripped, g_empty_kept_game,
             g_fallback_stripped, g_max_span, (int)g_key_fix, g_key_seen, g_key_rewritten, g_key_early, g_key_raw,
             g_key_events, g_key_off);
    return b;
}

static int c_savestrip(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc >= 2 && (!strcmp(argv[1], "0") || !strcmp(argv[1], "1")))
        g_on = argv[1][0] == '1';
    if (argc >= 3 && !strcmp(argv[1], "owner"))
        g_owner_fix = argv[2][0] == '1';
    H->out_printf(out, "%s", status().c_str());
    return 0;
}

bool init(const SkHost* host, SkMod* mod)
{
    H = host;
    M = mod;
    a_BhvMgrGet = H->rebase(kBehaviorMgrGetVA);
    add_filter(creature_filter);
    add_save_hooks(avatar_herd_save_start, avatar_herd_save_end); // BUG-1675 (#6): strip fallback puppets from avatar_herd
    H->command_add(M, "coop.savestrip", "coop.savestrip [0|1] - keep our objects out of saves (tests: 0 = the old behaviour, BUG-0020)",
                   c_savestrip, nullptr, SK_CMD_MAIN_THREAD);
    if (uintptr_t sg = H->sym("SporeCoop::cGamePersistenceManager_SaveGame")) { // BUG-1675 (#2)
        if (H->hook_create(M, (void*)sg, (void*)&h_SaveGame, (void**)&o_SaveGame) == 0)
            g_save_game_hooked = true;
        else
            H->log(M, SK_WARN, "savestrip: no hook on SaveGame");
    }
    uintptr_t br = H->sym("SporeCoop::cGameBehaviorManager_Read");
    if (!br || H->hook_create(M, (void*)br, (void*)&h_BhvRead, (void**)&o_BhvRead) != 0) {
        H->log(M, SK_WARN, "savestrip: no hook on the behavior manager's Read: saves keep our objects");
        return false; // a null in its vector faults every frame: without the cleanup, no nulls
    }
    if (uintptr_t wk = H->sym("SporeCoop::Stream_WriteResourceKey")) // BUG-1315
        if (H->hook_create(M, (void*)wk, (void*)&h_WriteKey, (void**)&o_WriteKey) != 0)
            H->log(M, SK_WARN, "savestrip: no hook on the save stream's key writer: keys of a species line may reach saves");
    if (uintptr_t ev = H->sym("SporeCoop::GameEventLog_Write")) // BUG-1315: keys in the game's event lists
        if (H->hook_create(M, (void*)ev, (void*)&h_EventLogWrite, (void**)&o_EventLogWrite) != 0)
            H->log(M, SK_WARN, "savestrip: no hook on the event log's Write: keys of a species line in events may reach saves");
    if (uintptr_t wi = H->sym("IO::WriteInt32")) // BUG-1315: keys in raw arrays
        if (H->hook_create(M, (void*)wi, (void*)&h_WriteInt32, (void**)&o_WriteInt32) != 0)
            H->log(M, SK_WARN, "savestrip: no hook on IO::WriteInt32: keys of a species line in raw arrays may reach saves");
    if (uintptr_t hr = H->rebase(kHerdReadVA)) {
        if (H->hook_create(M, (void*)hr, (void*)&h_HerdRead, (void**)&o_HerdRead) != 0)
            H->log(M, SK_WARN, "savestrip: no hook on cHerd::Read (0x00C69FF0): null-compaction backstop inactive");
    }
    if (uintptr_t pr = H->rebase(kPosseAttrReadVA); pr && skg::readable((const void*)pr, 13)) {
        // Verified retail EP1 0x00ACDE50 prologue: push ecx; push ebp; push esi; mov esi,[esp+0x14]; mov eax,[esi+4]; mov ecx,[esi]; push edi
        static const uint8_t kSig[] = {0x51, 0x55, 0x56, 0x8B, 0x74, 0x24, 0x14, 0x8B, 0x46, 0x04, 0x8B, 0x0E, 0x57};
        if (memcmp((const void*)pr, kSig, sizeof kSig) == 0) {
            if (H->hook_create(M, (void*)pr, (void*)&h_PosseAttrRead, (void**)&o_PosseAttrRead) != 0)
                H->log(M, SK_WARN, "savestrip: no hook on POSSE_ATTR::Read (0x00ACDE50): null-compaction backstop inactive");
        }
    }
    uintptr_t a = H->sym("Simulator::COMSerializer::Write");
    if (!a || H->hook_create(M, (void*)a, (void*)&h_Write, (void**)&o_Write) != 0) {
        H->log(M, SK_WARN, "savestrip: no hook on COMSerializer::Write: our objects go into saves");
        return false;
    }
    return true;
}

} // namespace savestrip
