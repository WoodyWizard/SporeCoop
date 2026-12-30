// Replicated state fields of mirrored objects (docs/sync-architecture-plan.md L2, class G2 BUG-0419,
// docs/sync-architecture-plan.md#sync-fields).
//
// Before: every module sent the state it thought of and the receiver applied some of it (NpcSpawn.scale
// was sent and never read: BUG-0461). Now a module that mirrors a kind of object registers ONE row: how
// the owner (the host) lists its objects with their net ids, how a receiver finds its mirror of an id,
// and the kind's fields, each with a `read` from the game and an `apply` into the game. The engine is
// stage-free: the host sends every field of every object (deltas, a full refresh every few seconds),
// a guest keeps the newest value per (kind, id, field) and applies it to its mirror whenever the
// mirror's own value differs (a mirror made later, a game that resets it). A field without an apply
// cannot be registered, so "sent but never applied" cannot happen for a registered kind.
//
// Wire (MSG_FIELDS, unreliable, host -> guest): u8 kind, u8 nf, nf x u8 field id, u16 n,
// n x {u16 id, nf x f32}. Older SporeCoop ignores the type.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <string>

#include "fields_wire.h"
#include "game.h"

namespace fields {

constexpr double kSendEvery = 0.5;      // host: deltas
constexpr double kRefresh = 4.0;        // host: every value again (an unreliable packet lost, a new mirror)
constexpr double kSentPruneEvery = 4.0; // host: bounded cadence for sweeping expired serial-keyed snapshots
constexpr double kApplyEvery = 0.25;    // guest: mirrors checked against the wanted values
constexpr double kForget = 12.0;        // guest: a value the host stopped sending (its object is gone)

struct Original {
    game::LiveRef ref;
    float value = 0;
    bool matches(void* obj) const { return obj && ref.p == obj && game::alive(ref); }
    void remember(game::LiveRef target, float v)
    {
        if (target && (target.p != ref.p || target.serial != ref.serial)) {
            ref = target;
            value = v;
        }
    }
};

enum FieldId : uint8_t {
    F_SCALE = 1, // cSpatialObject GetScale (vt 0x34) / SetScale (vt 0x40)
    F_TOOL = 2,  // cCreatureCitizen +0x102C mSpecializedTool / SetSpecializedTool (tribe.cpp, BUG-0514)
    F_LEADER = 3, // 2 = the member leads its tribe (cCommunity +0x11C), 1 = not; cTribe::SetChieftain (tribe.cpp, BUG-0652)
    F_MAX_HP = 4, // cCombatant vt 0x58 the maximum health; on a proxy through creature_hp's GetMaxHp hook (npc.cpp, BUG-0710)
    F_ITEM_SCALE = 6, // the scale of the model in a tribe member's hand (the model's transform; tribe.cpp, BUG-0912)
    F_HELD_ITEM = 5, // cCreatureCitizen +0xFFC mCurrentHandheldItem + 1 / the game's attach 0xC250A0 (tribe.cpp, BUG-0906)
    F_HUNGER = 7,    // cCreatureBase +0xBBC mHunger (0..100) / its clamped setter 0xC0BB30 (tribe.cpp, BUG-0935)
    F_HAND_SLOT = 8, // cCreatureCitizen hand limb slot (1..n) matching +0xFC4 (tribe.cpp, BUG-1458)
};

enum KindId : uint8_t {
    K_NPC = 1,          // creature NPCs (npc.cpp: Creature and Tribe animals)
    K_TRIBE_MEMBER = 2, // tribe members of every tribe (tribe.cpp)
    K_UFO = 3,          // NPC ships of the host's place (spacecoop.cpp)
    K_CIV_CITIZEN = 4,  // Civ city citizens bound by the world-object kind `citizen` (worldobj.cpp, BUG-0475 / BUG-0476)
    K_TRIBE_TOOL = 5,   // tribe members' held tools (tribe.cpp, BUG-0514)
    K_SPACE_CITIZEN = 6, // Space: colony citizens bound by the world-object kind `space_citizen` (worldobj.cpp, BUG-0490)
    K_SPACE_VEHICLE = 7, // Space: colony vehicles bound by the world-object kind `space_vehicle` (worldobj.cpp, BUG-0490)
    K_CIV_VEHICLE = 8,   // Civ vehicles: the host's by net id, a guest's mirrors (civ.cpp, BUG-0549)
    K_TRIBE_ITEM_SCALE = 10, // the size of what a tribe member holds (tribe.cpp, BUG-0912: its own switch tribe.item_scale)
    K_TRIBE_ITEM = 9,    // what a tribe member holds in its hand (tribe.cpp, BUG-0906: its own switch tribe.held_item)
    K_TRIBE_HUNGER = 11, // a tribe member's hunger (tribe.cpp, BUG-0935: its own switch tribe.mirror_hunger)
    K_TRIBE_HAND = 12,   // which hand slot a tribe member holds items in (tribe.cpp, BUG-1458: its own switch tribe.hand_side)
};

constexpr uint32_t key(uint8_t kind, uint8_t field, uint16_t id)
{
    return (uint32_t)kind << 24 | (uint32_t)field << 16 | id;
}

constexpr uint64_t sent_key(uint32_t obj_id, uint8_t kind, uint8_t field)
{
    return (uint64_t(obj_id) << 32) | key(kind, field, 0);
}

// Per-guest host delta cache keyed by full 32-bit object serial, kind, and field.
struct HostSentCache {
    struct Entry {
        float v = 0.f;
        double t = 0.0;
    };
    using PlayerMap = std::map<uint64_t, Entry>;

    std::map<uint8_t, PlayerMap> by_player;
    bool has_pruned = false;
    double pruned_at = 0.0;
    size_t prune_sweeps = 0;
    size_t pruned_entries = 0;

    void clear()
    {
        by_player.clear();
        has_pruned = false;
        pruned_at = 0.0;
    }

    void erase_player(uint8_t id) { by_player.erase(id); }

    size_t player_entries(uint8_t id) const
    {
        auto it = by_player.find(id);
        return it == by_player.end() ? 0 : it->second.size();
    }

    static bool field_needs_send(const PlayerMap& sent, uint32_t obj_id, uint8_t kind, uint8_t fid, float val,
                                 float tol, double now)
    {
        auto it = sent.find(sent_key(obj_id, kind, fid));
        return it == sent.end() || now - it->second.t >= kRefresh ||
               fields_wire::differs(it->second.v, val, tol * 0.5f);
    }

    static void record_field(PlayerMap& sent, uint32_t obj_id, uint8_t kind, uint8_t fid, float val, double now)
    {
        sent[sent_key(obj_id, kind, fid)] = {val, now};
    }

    template <typename PresentFn>
    size_t finish_tick(double now, PresentFn&& is_present)
    {
        const bool do_prune = has_pruned && (now < pruned_at || now - pruned_at >= kSentPruneEvery);
        if (!has_pruned) {
            has_pruned = true;
            pruned_at = now;
        } else if (do_prune) {
            pruned_at = now;
            prune_sweeps++;
        }
        size_t erased = 0;
        for (auto it = by_player.begin(); it != by_player.end();) {
            if (!is_present(it->first)) {
                it = by_player.erase(it);
                continue;
            }
            if (do_prune) {
                erased += std::erase_if(it->second, [now](const auto& kv) {
                    return now - kv.second.t >= kRefresh;
                });
                if (it->second.empty()) {
                    it = by_player.erase(it);
                    continue;
                }
            }
            ++it;
        }
        pruned_entries += erased;
        return erased;
    }
};

inline void forget_values(auto& wanted, uint8_t kind, uint16_t id)
{
    std::erase_if(wanted, [=](const auto& v) {
        return (v.first >> 24) == kind && uint16_t(v.first) == id;
    });
}

class PendingWrites {
    using Task = void (*)(void*);
    std::map<uint32_t, game::LiveRef> writes;
    uintptr_t generation = 0;
    uint32_t mode = 0, cursor = 0;
    void (*schedule)(Task, void*) = nullptr;
    Task run = nullptr;

public:
    size_t size() const { return writes.size(); }

    void clear()
    {
        writes.clear();
        ++generation;
    }

    void request(uint32_t key, game::LiveRef ref, uint32_t stage, void (*post)(Task, void*), Task drain)
    {
        if (!ref)
            return;
        if (mode != stage) {
            clear();
            mode = stage;
        }
        const bool first = writes.empty();
        writes[key] = ref;
        if (first) {
            cursor = 0;
            schedule = post;
            run = drain;
            post(drain, reinterpret_cast<void*>(++generation));
        }
    }

    template <typename Apply>
    void drain(void* ticket, uint32_t stage, Apply apply, double (*now)() = nullptr)
    {
        const auto gen = reinterpret_cast<uintptr_t>(ticket);
        if (gen != generation)
            return;
        if (stage != mode) {
            clear();
            return;
        }
        // The SporeKit pump checks its 8 ms budget only between callbacks.
        // Yield after 2 ms or 16 keys. Do not starve high ids on a refresh.
        const double until = now ? now() + 0.002 : 0;
        for (int n = 0; n < 16 && !writes.empty() && gen == generation; ++n) {
            if (n && now && now() >= until)
                break;
            auto it = writes.lower_bound(cursor);
            if (it == writes.end())
                it = writes.begin();
            const auto [k, ref] = *it;
            writes.erase(it);
            cursor = k + 1;
            if (!game::alive(ref))
                continue;
            apply(k, ref);
            // SetHandheldItem rebuilds the attachment even if the previous
            // model already had the wanted scale. Re-resolve it immediately.
            const uint16_t id = (uint16_t)k;
            if (gen == generation && k == key(K_TRIBE_ITEM, F_HELD_ITEM, id) && game::alive(ref))
                apply(key(K_TRIBE_ITEM_SCALE, F_ITEM_SCALE, id), ref);
        }
        if (gen == generation && !writes.empty())
            schedule(run, reinterpret_cast<void*>(++generation));
    }
};

} // namespace fields

#ifndef FIELDS_PORTABLE_ONLY
#include "net/session.h"
#include "sporekit.h"

namespace fields {

struct Field {
    uint8_t id;
    const char* name;
    float (*read)(void* obj);
    void (*apply)(void* obj, float v);
    float tol; // relative: |mirror - wanted| > tol * |wanted| is a difference
    // BUG-1043: the values a receiver accepts (a hostile or broken packet must not make a creature 1e30 m tall).
    // The default suits a scale; a field whose 0 means something (no tool, hunger 0) gives its own range
    float lo = 0.001f, hi = 1000.f;
};

using EachFn = void (*)(void (*cb)(uint16_t id, void* obj, void* u), void* u);

struct Kind {
    uint8_t id;              // on the wire, unique
    const char* name;
    const bool* on;          // the kind's fix switch (COOP_FIX in the module that owns the kind)
    const Field* fields;     // every field of the kind
    int nfields;
    EachFn each;             // host: every object of the kind it owns, with its net id
    void* (*mirror)(uint16_t id); // guest: its mirror object of the host's id (nullptr: none yet)
    bool (*active)();        // this kind is in play now (its stage); nullptr: always
};

struct Ctx {
    net::Session* sess = nullptr;
    std::function<bool(uint8_t id)> in_place; // host: guest `id` plays our world
};

// generic reads / applies
float read_scale(void* obj);
void apply_scale(void* obj, float v);
extern const Field kScale;

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
bool add_kind(const Kind& k); // false: refused (no apply, duplicate id)
void tick(double now);         // every frame
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void forget_id(uint8_t kind, uint16_t id);
void apply_field(uint32_t key, const game::LiveRef& target);
void on_world_change();
void on_session_end();
std::string status();
// tests: `obj <kind> <id> <field>=<value> ...` per object (host: its own; guest: mirror and host value)
std::string list(const char* kind_name);

// tests: how many applies a kind had on this machine, and differences left after the last check
struct Stats {
    uint32_t sent = 0, received = 0, applied = 0, reapplied = 0, pending = 0, checked = 0, differ = 0;
};
Stats stats(uint8_t kind);

} // namespace fields
#endif
