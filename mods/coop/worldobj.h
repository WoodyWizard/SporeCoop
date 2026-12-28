// World objects owned by the host (docs/sync-architecture-plan.md L1 + L2, class G4 / BUG-0421;
// docs/re/creature.md#creature-world-objects).
//
// One mechanism for every kind of world object the players can take or use in Creature and Tribe
// (fruit, the fruit on the trees, bones / skeletons that give parts, ...): the host's game owns them.
// A guest never keeps a copy of its own: the host sends, per kind, the objects near each guest with
// their replicated state (L2), the guest binds them to its own copies by position, applies the host's
// state with the game's own function and removes the copies the host does not have. When a player
// takes or uses an object in a guest's game, the guest asks the host (L1: one request path for every
// kind), the host runs the game's own function on its object and the result reaches every guest with
// the next snapshot. A kind is one row of the table in worldobj.cpp (enumerate, read, done, finish,
// act), not a message of its own.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <utility>

#include "fields_wire.h"
#include "game.h"
#include "net/interp.h"

#ifndef WOBJ_PORTABLE_ONLY
#include <functional>
#include <string>

#include "net/session.h"
#include "sporekit.h"
#endif

namespace fields {
struct Kind;
using ResolveSlot = int (*)(uint16_t low, int high);
bool add_world_kind(const Kind& kind, ResolveSlot resolve);
}

namespace wobj {

// Audit #316 #22: cap city_ornament relocation radius so decorations never teleport across planets/cities.
constexpr float kCityOrnMaxRelocate = 60.f;

inline bool city_ornament_relocate_ok(float dist_to_city)
{
    return std::isfinite(dist_to_city) && dist_to_city >= 0.f && dist_to_city <= kCityOrnMaxRelocate;
}

// Audit #316 P2 #6: pick a tree fruit slot for fruit_make(). Prefer an empty slot (already scale 0,
// zero visual impact on hanging fruit); only if all valid slots are occupied, use slot 0 and flag
// need_regrow so Tree_RegrowFruit restores its hanging fruit scale to 1.0f.
inline int pick_fruit_drop_slot(uint32_t lo, uint32_t hi, bool& need_regrow)
{
    int nslots = 0;
    uint32_t tmp = hi;
    while (tmp) {
        nslots += (int)(tmp & 1u);
        tmp >>= 1;
    }
    nslots = std::clamp(nslots, 1, 32);
    for (int s = 0; s < nslots; ++s) {
        if ((lo & (1u << s)) == 0) {
            need_regrow = false;
            return s;
        }
    }
    need_regrow = true;
    return 0;
}

#ifndef WOBJ_PORTABLE_ONLY
struct Ctx {
    net::Session* sess = nullptr;
    std::function<bool(uint8_t id, net::Vec3& pos)> player_pos; // host: where guest `id` is (false: not in the world)
    std::function<bool(uint8_t id)> in_place;                   // host: guest `id` plays our world
    std::function<bool()> host_away;                            // guest: its own game runs its world
    std::function<bool(net::Vec3& pos)> stage_center;           // Tribe: the player tribe's place
    std::function<bool(net::Vec3& pos)> civ_center;             // Civ: where a guest without a pointer looks (the capital)
    // Space (BUG-0490): this game's ship is on a planet; host: guest `id`'s ship is on our planet (its position)
    std::function<bool()> space_on_planet;
    std::function<bool(uint8_t id, net::Vec3& pos)> space_partner;
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now); // every frame
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
void on_world_change();
std::string status();
// BUG-1227 (tests, coop.bodyrec kinds z): the Civ citizens as drawn, keyed z<host id>; goals: a guest's walk goals y<id>;
// anims: each one's current animation a<id> = (low 16 bits, high 16 bits, 1)
void for_each_body(void (*row)(const char* key, const net::Vec3& p, void* u), void* u, bool goals, bool anims);
// BUG-0617 (census): where a food bundle (noun 0x18C431C) is: "ground" (the bundle manager's ground container),
// "carried" (a creature's or citizen's own container: *carrier set), "held" (another container: a food mat's ...)
const char* bundle_holder(void* bundle, void** carrier);
// CORE-01: callback hook so relocating an existing Tribe tool shack also syncs cTribe::mToolLayout
// (+0x3B4/+0x404) without duplicating MinHooks or evicting occupied layout slots.
using ToolLayoutSyncFn = bool (*)(void* tool, const net::Vec3& pos);
void set_tool_layout_sync_fn(ToolLayoutSyncFn fn);
#endif

inline bool is_creature_noun(uint32_t n) { return n == 0x018EB45E || n == 0x018EB4B7; } // creature, citizen

inline bool bundle_carrier(void* c)
{
    struct Query {
        void* candidate;
        bool found;
    } query{c, false};
    game::for_each_live_object(
        [](void* o, uint32_t n, void* u) {
            auto& q = *static_cast<Query*>(u);
            if (o == q.candidate && is_creature_noun(n)) {
                q.found = true;
                return false;
            }
            return true;
        },
        &query);
    return query.found;
}

// An optional integer-valued field carries the upper half of each host serial.
// 0.8.14 ignores unknown fields. For colliding IDs it must ignore the scale too:
// only one of the two objects may be inside the guest's snapshot radius.
constexpr uint8_t kSerialHigh = 0xfe, kExactScale = 0xfd;

struct ScaleCensus {
    std::map<uint16_t, size_t> counts;
    void observe(uint16_t low) { ++counts[low]; }
    bool collision(uint32_t id) const { return counts.at(uint16_t(id)) > 1; }
};

struct ScaleRows {
    fields_wire::Batch normal, collisions;
    ScaleRows(uint8_t kind, uint8_t scale)
        : normal{kind, {scale, kSerialHigh}, {}, {}}, collisions{kind, {kExactScale, kSerialHigh}, {}, {}} {}

    void append(uint32_t id, float value, const ScaleCensus& all)
    {
        auto& b = all.collision(id) ? collisions : normal;
        b.ids.push_back(uint16_t(id));
        b.vals.push_back(value);
        b.vals.push_back(float(id >> 16));
    }
};

// Missing high halves belong to legacy hosts. A malformed extension must
// never be interpreted as a legacy packet.
inline int scale_slot(const fields_wire::Batch& batch, size_t row, auto resolve, uint32_t* host_id = nullptr)
{
    int high = -1;
    const size_t nf = batch.fids.size();
    for (size_t i = 0; i < nf; ++i) {
        if (batch.fids[i] != kSerialHigh)
            continue;
        float v = batch.vals[row * nf + i];
        if (high >= 0 || !std::isfinite(v) || v < 0 || v > 65535 || std::floor(v) != v)
            return -1;
        high = int(v);
    }
    if (high < 0 && std::find(batch.fids.begin(), batch.fids.end(), kExactScale) != batch.fids.end())
        return -1;
    if (host_id && high >= 0)
        *host_id = (uint32_t(high) << 16) | batch.ids[row];
    return resolve(batch.ids[row], high);
}

// Field keys and deferred writes use a local 16-bit slot. Keep it unique for
// the lifetime of a binding, including when two serials share their low half.
template <typename Bindings>
int field_slot(const Bindings& binds, uint16_t low, int high)
{
    if (high >= 0) {
        auto it = binds.find((uint32_t(high) << 16) | low);
        return it == binds.end() ? -1 : int(it->second.field_slot);
    }
    int slot = -1;
    for (const auto& [id, b] : binds) {
        if (uint16_t(id) != low)
            continue;
        if (slot >= 0)
            return -1;
        slot = b.field_slot;
    }
    return slot;
}

template <typename Bindings>
auto& bind_copy(Bindings& binds, uint32_t id, const typename Bindings::mapped_type& copy,
                uint8_t field_kind, auto forget)
{
    auto [it, inserted] = binds.emplace(id, copy);
    if (inserted && field_kind) {
        // Binds are bounded by the one-byte WOBJ census count.
        uint16_t slot = uint16_t(id);
        while (std::any_of(binds.begin(), binds.end(), [&](const auto& entry) {
            return entry.first != id && entry.second.field_slot == slot;
        }))
            ++slot;
        it->second.field_slot = slot;
        forget(field_kind, slot);
    }
    return it->second;
}

template <typename Bindings>
auto unbind(Bindings& binds, typename Bindings::iterator it, uint8_t field_kind, auto forget)
{
    if (field_kind)
        forget(field_kind, it->second.field_slot);
    return binds.erase(it);
}

template <typename Binding>
void* bound_field(const std::map<uint32_t, Binding>& binds, uint16_t slot, uint32_t noun)
{
    for (const auto& [id, b] : binds)
        if (b.field_slot == slot)
            return game::live({b.p, b.serial, noun});
    return nullptr;
}

// MSG_WOBJ snapshot payload after the kind byte. The kind specifies the optional fields.
struct Snap {
    net::Vec3 c{};
    float r = 0;
    double at = -100;
    struct Obj {
        net::Vec3 first; // position
        uint32_t second; // state
        uint32_t cls;    // class (kinds with `classes`)
        net::Vec3 aux;   // (kinds with `aux`)
    };
    std::map<uint32_t, Obj> objs; // host id -> object
};

inline bool read_snapshot(net::Reader& r, double now, int max_count, bool classes, bool has_aux, Snap& out)
{
    net::Vec3 c{r.f32(), r.f32(), r.f32()};
    float rad = r.f32();
    uint8_t n = r.u8();
    if (!r.ok() || n > max_count ||
        !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) ||
        !std::isfinite(rad) || rad < 0 || rad > 5000.f) // (Space vehicles: the whole planet, 2500 m)
        return false;
    Snap s;
    s.c = c;
    s.r = rad;
    s.at = now;
    for (int i = 0; i < n; i++) {
        uint32_t id = r.u32();
        net::Vec3 p{r.f32(), r.f32(), r.f32()};
        uint32_t st = r.u32();
        uint32_t cls = classes ? r.u32() : 0;
        net::Vec3 aux{};
        if (has_aux)
            aux = {r.f32(), r.f32(), r.f32()};
        if (!r.ok())
            return false;
        // Reconciliation treats missing ids as removals. Never publish a partial census.
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || p.x * p.x + p.y * p.y + p.z * p.z > 1e8f)
            return false;
        if (has_aux && (!std::isfinite(aux.x) || !std::isfinite(aux.y) || !std::isfinite(aux.z)))
            return false;
        if (!s.objs.emplace(id, Snap::Obj{p, st, cls, aux}).second)
            return false;
    }
    out = std::move(s);
    return true;
}

// Pending world changes. Only the outside-frame drain may resolve targets and apply them.
constexpr uint32_t kGone = 0xFFFFFFFFu; // the state of an object the host's game no longer has

constexpr uint32_t kBundleCarried = 0x100; // class bit: carried by a creature (else on the ground)
inline float bundle_amt(uint32_t st)
{
    if (st == kGone)
        return 0.f;
    float a = 0.f;
    memcpy(&a, &st, 4);
    return (std::isfinite(a) && a >= 0.f && a <= 1000.f) ? a : 0.f;
}

struct DeferredOp {
    enum class Type : uint8_t {
        FruitEat,
        FruitPlace,
        TreeApply,
        TreeAct,
        FruitMake,
        OrnApply,
        HerdApply,
        ToolApply,
        ToolPlace,
        ToolAct,
        ToolMake,
        ToolBuy,
        BundleApply,
        BundleAct,
        BundleMake,
        CultPlace,
        CornPlace,
        CornApply,
        CornMake,
        CitizenPlace,
        SpaceCitizenPlace,
    } type{};
    uint32_t gen = 0;
    uint32_t epoch = 0;
    uint32_t mode = 0;
    game::LiveRef ref{};
    net::Vec3 pos{};
    net::Vec3 aux{};
    uint32_t a = 0;
    uint32_t b = 0;
    uint32_t c = 0;
    uint8_t from = 0;
};
static constexpr size_t kMaxDeferredOps = 256;

template<class ClassOf>
inline void* bundle_target(const DeferredOp& op, ClassOf current_class)
{
    // The same live bundle can move between ground, hand and food mat while queued.
    void* obj = game::live(op.ref);
    return obj && current_class(obj) == op.a ? obj : nullptr;
}

inline void queue_op(std::deque<DeferredOp>& ops, const DeferredOp& op)
{
    for (auto& existing : ops) {
        if (existing.type == op.type && existing.gen == op.gen && existing.epoch == op.epoch &&
            existing.mode == op.mode) {
            if (op.ref && existing.ref.p == op.ref.p && existing.ref.serial == op.ref.serial) {
                // Guest actions are decreases, unlike authoritative BundleApply snapshots.
                // Keep the lowest valid remainder, including a completed pickup.
                if (op.type == DeferredOp::Type::BundleAct && existing.a == op.a && op.b != kGone) {
                    float before = bundle_amt(existing.b), after = bundle_amt(op.b);
                    if (existing.b == kGone || after <= 0.f || (before > 0.f && before <= after))
                        return;
                }
                existing = op;
                return;
            }
            if (!op.ref && net::dist(existing.pos, op.pos) < 0.25f && existing.a == op.a && existing.b == op.b &&
                existing.from == op.from) {
                existing = op;
                return;
            }
        }
    }
    if (ops.size() >= kMaxDeferredOps)
        ops.pop_front();
    ops.push_back(op);
}

} // namespace wobj
