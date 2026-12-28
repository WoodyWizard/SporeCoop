// World objects owned by the host: one generic L1 / L2 path for every kind (worldobj.h,
// docs/sync-architecture-plan.md, docs/re/creature.md#creature-world-objects).
#include "lifecycle.h"
#include "worldobj.h"
#include "worldobj_corn.h"
#include "worldobj_orn.h"
#include "worldobj_space.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <vector>

#include "civ_logic.h"
#include "creature_rivals.h"
#include "fields.h"
#include "fixes.h"
#include "game.h"
#include "modes.h"
#include "own_world.h"
#include "pause_guard_rt.h"
#include "realign.h"
#include "rivals.h"
#include "net/compat.h"
#include "net/interp.h"
#include "net/protocol.h"
#include "sporekit_game.hpp"
#include "tribe.h"
#include "tribe_rivals.h"

namespace tribe {
bool can_modify_together_tool(uint8_t from, void* tool, bool notify_denied); // defined in tribe_buildings.cpp
bool has_living_member_near(uint8_t pid, const net::Vec3& pos, float max_dist); // defined in tribe.cpp
}

namespace wobj {

using namespace skg;

static const SkHost* H;
static SkMod* M;
static Ctx C;

static uintptr_t a_FruitSetState, a_FloraGet, a_DropFruit, a_TreeRegrow, a_TreeVt, a_StrategyGet, a_ExecuteAction, a_OrnUsed, a_OrnFadeOut, a_RewardFind, a_RewardHandlerVt, a_HerdSetExtinct, a_HerdSetExtinctFlag;

// ---------------------------------------------------------------- the kinds' common shape
// One object of a kind in this game: its pointer (valid in this frame only), the id the host's game
// gives it (the host's handle in snapshots and requests), its position and its replicated state.
struct Item {
    void* p;
    uint32_t id;
    net::Vec3 pos;
    uint32_t st;
    uint32_t cls = 0; // BUG-0490: a kind with `classes`: a copy is bound only to a host object of its class
    net::Vec3 aux{};  // BUG-0548: a kind with `aux`: one more place on the wire (a bundle's holder)
};
using Items = std::vector<Item>;

enum : uint8_t { kStCreature = 1, kStTribe = 2, kStCiv = 4, kStSpace = 8 }; // kStSpace: on a planet (BUG-0490)

// BUG-0476: a moving kind's guest copy follows the host's object: where the host's was (the last snapshot),
// its velocity (from the last two snapshots), and the follower's own memory (the last walk goal given)
struct Follow {
    net::Vec3 goal{};
    double at = -100;
};
struct Kind {
    const char* name;  // as the divergence detector names the noun (tools/tests/worlddiff.py)
    bool* fix;         // its coop.fix switch (off: each game keeps its own, the old behaviour; nullptr: always on)
    uint8_t stages;    // kStCreature | kStTribe
    float tol;         // m: a guest's copy is the host's object within this distance
    float range;       // m around a guest: the objects the host sends
    int max;           // objects per snapshot (one packet)
    void (*collect)(Items& out);                          // every object of the kind in this game
    // guest: its copy lags the host's state (the host's object was taken / changed): make it so with the
    // game's own function, no reward for anybody
    bool (*behind)(uint32_t local, uint32_t host);
    void (*apply)(const Item& local, uint32_t host);
    // guest: its copy went from `was` to `now` while the host's has `host`: a player of this game took or
    // used it, the host must do the same (a request)
    bool (*acted)(uint32_t was, uint32_t now, uint32_t host);
    // host: a guest's request on its object (the game's own function, no reward: the guest had it)
    void (*act)(const Item& obj, uint32_t guest_now);
    bool gone_acted;  // a bound copy that vanished from the guest's game was taken there (eaten fruit)
    bool drop_own;    // guest: its own copies the host does not have are removed (apply(local, kGone))
    // BUG-0476: a kind that moves (city citizens): guest, on each snapshot, every bound copy is brought to the
    // host's object (nullptr: the kind does not move); a bind is kept while both exist, however far apart
    void (*follow)(const Item& local, const net::Vec3& host_pos, const net::Vec3& host_vel, double age, Follow& st,
                   double now) = nullptr;
    double every = 0; // s between snapshots (0: kSnapInterval)
    // guest: the host has an object this game has no copy of: make one (nullptr: the kind only binds)
    int (*make)(const net::Vec3& pos, uint32_t host) = nullptr; // 1 made, 0 failed, -1 not now (no try counted)
    // guest: an own copy the host has no partner of (each snapshot); true: keep it (not dropped)
    bool (*own)(const Item& local, double now) = nullptr;
    // host: a guest's request for an object this game has not (id 0): make it
    void (*buy)(uint8_t from, const net::Vec3& pos, uint32_t st) = nullptr;
    // BUG-0490: the objects carry a class (Item::cls, one more u32 on the wire): a copy binds only to its class
    bool classes = false;
    float vmax = 15.f; // m/s: a faster step between two snapshots is a jump (no velocity)
    // BUG-0490: guest, every frame, every bound copy is drawn where the host's is (nullptr: only `follow`)
    void (*drive)(const Item& local, const net::Vec3& host_pos, const net::Vec3& host_vel, double age, uint32_t host_st) = nullptr;
    // 0.7.9 L2 (BUG-0497, BUG-0540): the host's places. Guest: a host object this game has no copy of within `tol`
    // takes this game's nearest own copy without a partner within `relocate` m (of its class): `place` puts it at
    // the host's place and it is bound, instead of the copy being removed and another made; a bound copy farther
    // than `place_eps` m from the host's object is put there too (0: only when bound). `place_fix`: its switch
    // (nullptr: always). Then `make` for the host objects still without a copy.
    bool (*place)(const Item& local, const net::Vec3& host_pos, uint32_t host_st) = nullptr;
    float relocate = 0;
    float place_eps = 0;
    bool* place_fix = nullptr;
    // BUG-0548: the objects carry one more position (Item::aux, 12 more bytes on the wire); `make_aux` is `make` with
    // the host object's class and that position (used instead of `make` when set)
    bool aux = false;
    int (*make_aux)(const net::Vec3& pos, uint32_t host, uint32_t cls, const net::Vec3& aux) = nullptr;
    // BUG-0617: the bind distance of a class (nullptr: tol for all)
    float (*tol_for)(uint32_t cls) = nullptr;
    // BUG-0661: a kind with `classes` whose host object can change its class (a carried bundle put on the ground):
    // a bound copy of another class than the host's object is removed (apply kGone) and the bind dropped, so the next
    // snapshot makes or binds one of the right class. The switch (nullptr: never)
    bool* reclass = nullptr;
    uint8_t reclass_stages = 0; // the stages it acts in
    // BUG-1221: guest, a snapshot's new binds go by nearest pairs over all its host objects without a copy (not first
    // come in the host's id order, which left a host object whose free copy stood beyond `tol` unbound). Acts while
    // `place_fix` is on (nullptr: always)
    bool pair_nearest = false;
    // BUG-1227: while *fast_fix is on, the host sends the kind every `fast_every` s to guests of 0.7.15 or later (their
    // HELLO carried the families; an older guest gets every `every` s: it takes a velocity only from snapshots over 0.3 s
    // apart), and such a guest takes the velocity from snapshots over `fast_vel_dt` s apart (closer ones: kept)
    bool* fast_fix = nullptr;
    double fast_every = 0, fast_vel_dt = 0.3;
    // BUG-1456: optional stage bits enabled only when *extra_stages_fix is on (city_ornament in Civ)
    uint8_t extra_stages = 0;
    bool* extra_stages_fix = nullptr;
};
// Audit #319 #5: defer ALL synchronous noun/Havok/model/layout mutations out of D3D9 Present() onto
// H->run_outside_frame with LiveRef / serial / world_epoch / mode validation.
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
static std::deque<DeferredOp> g_ops;
static uint32_t g_op_gen = 0;
static bool g_ops_queued = false;
static constexpr size_t kMaxDeferredOps = 256;
static void drain_ops_task(void*);

static void enqueue_op(DeferredOp op)
{
    if (!H)
        return;
    op.gen = g_op_gen;
    op.epoch = game::world_epoch();
    op.mode = game::mode_id();
    for (auto& existing : g_ops) {
        if (existing.type == op.type && existing.gen == op.gen && existing.epoch == op.epoch &&
            existing.mode == op.mode) {
            if (op.ref && existing.ref.p == op.ref.p && existing.ref.serial == op.ref.serial) {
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
    if (g_ops.size() >= kMaxDeferredOps)
        g_ops.pop_front();
    g_ops.push_back(op);
    if (!g_ops_queued) {
        g_ops_queued = true;
        H->run_outside_frame(drain_ops_task, nullptr);
    }
}

static bool orn_take(void* o);
static void orn_collect(Items& out);

static bool kind_on(const Kind& K) { return !K.fix || *K.fix; }
static bool kind_in_stage(const Kind& K, uint8_t sb)
{
    // Audit #316 #20: isolate interactive_ornament in Creature Rivals so TierBoneCleanup & digs
    // never globally wipe other rivals' part skeletons.
    if (K.collect == orn_collect && creature_rivals::active())
        return false;
    return wobj_corn::stage_active(K.stages, K.extra_stages, K.extra_stages_fix && *K.extra_stages_fix, sb);
}
constexpr uint32_t kGone = 0xFFFFFFFFu; // the state of an object the host's game no longer has

static void collect_noun(uint32_t noun, Items& out, uint32_t (*read)(void*), bool (*take)(void*) = nullptr,
                         uint32_t (*cls)(void*) = nullptr)
{
    struct U {
        uint32_t noun;
        Items* out;
        uint32_t (*read)(void*);
        bool (*take)(void*);
        uint32_t (*cls)(void*);
    } u{noun, &out, read, take, cls};
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* p) {
            auto* u = (U*)p;
            if (noun != u->noun || (u->take && !u->take(o)))
                return true;
            Item it{o, game::object_serial(o), {}, 0};
            if (!game::object_position(o, it.pos))
                return true;
            it.st = u->read(o);
            if (u->cls)
                it.cls = u->cls(o);
            u->out->push_back(it);
            return true;
        },
        &u);
}

// ---------------------------------------------------------------- kind: fruit (BUG-0472)
// cFruit (noun 0x2C9CC91, size 0x170) of the flora: +0x16C state (cFruit_SetState 0xAFFFE0): 0 hanging in a
// tree, 1 falling, 2 on the ground (+0x168 its time there), 3 held by a creature that eats it, 5 / 6 eaten
// (the game takes it out of the list within a frame or two). Hanging fruit are drawn from the tree's mask
// (kind "tree" below) and are made and freed by the flora as it likes: only fruit that left the tree are
// objects of this kind. +0x158 the plant species, +0x160 the tree's index, +0x164 the slot (-1: fallen).
constexpr uint32_t kFruitNoun = 0x02C9CC91;

static uint32_t fruit_state(void* o) { return IsBadReadPtr(o, 0x170) ? 6 : field<uint32_t>(o, 0x16C); }
static bool fruit_loose(void* o) { uint32_t s = fruit_state(o); return s >= 1 && s <= 4; }
static bool fruit_done(uint32_t s) { return s == kGone || s >= 5; }
static void fruit_collect(Items& out) { collect_noun(kFruitNoun, out, fruit_state, fruit_loose); }
// BUG-0584: a fruit of the save (+0x148 bit 0, cFruit vt 0xB066A0) eaten with SetState(5) alone went to the
// plants' free fruit with one reference left (lab 20261105-100942: 19 -> 1), and the next fruit that fell took
// it from the free fruit and freed it (Flora_TakeFruitForDrop's pop releases the pool's reference and its own):
// the host faulted at 0xB097C2 with a call through null. The eat node 0xD87590 destroys such a fruit
// (cGameNounManager::DestroyInstance) before its SetState(5); so does this now.
static void fruit_eat(void* o)
{
    if (fruit_done(fruit_state(o)))
        return;
    if (game::noun_id(o) == kFruitNoun && (field<uint32_t>(o, 0x148) & 1))
        game::destroy_instance(o); // as the eat node 0xD87590 at the meal's end (state 3)
    thiscall<void>(a_FruitSetState, o, 5, 0); // what the eat node 0xD87590 does when the meal ends
}
static bool fruit_behind(uint32_t local, uint32_t host) { return fruit_done(host) && !fruit_done(local); }
static void fruit_apply(const Item& l, uint32_t)
{
    if (game::LiveRef r = game::live_ref(l.p, kFruitNoun))
        enqueue_op({DeferredOp::Type::FruitEat, 0, 0, 0, r});
}
static bool fruit_acted(uint32_t was, uint32_t now, uint32_t host) { return !fruit_done(was) && fruit_done(now) && !fruit_done(host); }
static void fruit_act(const Item& o, uint32_t)
{
    if (game::LiveRef r = game::live_ref(o.p, kFruitNoun))
        enqueue_op({DeferredOp::Type::FruitEat, 0, 0, 0, r});
}

// ---------------------------------------------------------------- kind: tree (the fruit on the trees, BUG-0472)
// cTreeData (not in the noun list, the flora's patches: docs/re/tribe.md trees) +0x10 position (the planet's:
// the same on every game), +0x48 / +0x4C the fruit left (a bit per slot). A fruit falls with the flora's
// DropFruit 0xB09AE0 thiscall(flora, tree, slot, 1): the bit is cleared and a falling cFruit made.

static bool is_tree(void* t) { return t && !IsBadReadPtr(t, 0x80) && *(uintptr_t*)t == a_TreeVt; }
static void tree_collect(Items& out)
{
    uint8_t* fl = a_FloraGet ? cdecl_call<uint8_t*>(a_FloraGet) : nullptr;
    if (!fl || !a_TreeVt || IsBadReadPtr(fl + 0x1E5F0, 8))
        return;
    uint8_t* b = field<uint8_t*>(fl, 0x1E5F0);
    uint8_t* e = field<uint8_t*>(fl, 0x1E5F4);
    constexpr size_t kPatch = 0x19A8;
    if (!b || e < b || (size_t)(e - b) % kPatch || (size_t)(e - b) / kPatch > 20000)
        return;
    for (uint8_t* el = b; el < e; el += kPatch) {
        uint8_t* rec = el + 8;
        for (uintptr_t vo : {0x44u, 0x9Cu, 0xF4u}) {
            void** tb = field<void**>(rec, vo);
            void** te = field<void**>(rec, vo + 4);
            if (!tb || te < tb || te - tb > 64 || IsBadReadPtr(tb, (te - tb) * 4))
                continue;
            for (void** it = tb; it < te; ++it)
                if (is_tree(*it)) { // every tree: one that runs out of fruit stays (mask 0)
                    void* t = *it;
                    net::Vec3 q{field<float>(t, 0x10), field<float>(t, 0x14), field<float>(t, 0x18)};
                    // no serial: the host's handle is its place (+0x50 patch key / +0x54 index are not unique)
                    uint32_t id = (uint32_t)(int)std::lround(q.x * 10) * 73856093u ^ (uint32_t)(int)std::lround(q.y * 10) * 19349663u ^
                                  (uint32_t)(int)std::lround(q.z * 10) * 83492791u;
                    out.push_back(Item{t, id, q, field<uint32_t>(t, 0x48)});
                }
        }
    }
}
static void tree_drop(void* t, uint32_t bits)
{
    void* fl = a_FloraGet ? cdecl_call<void*>(a_FloraGet) : nullptr;
    for (int s = 0; fl && s < 32 && is_tree(t); s++)
        if ((bits >> s & 1) && (field<uint32_t>(t, 0x48) >> s & 1))
            thiscall<int>(a_DropFruit, fl, t, s, 1);
}
// a tree that runs out of fruit leaves the list: kGone = no fruit left
// BUG-1661: sync both fruit removal (1 -> 0) and Refreshing Storm fruit regrowth (0 -> 1, restoring visual scale 1.0f).
static uint32_t tree_mask(uint32_t s) { return s == kGone ? 0 : s; }
static bool tree_behind(uint32_t local, uint32_t host) { return tree_mask(local) != tree_mask(host); }
static void tree_apply_now(void* t, uint32_t host)
{
    if (!is_tree(t))
        return;
    uint32_t lm = tree_mask(field<uint32_t>(t, 0x48)), hm = tree_mask(host);
    if (uint32_t drop = lm & ~hm)
        tree_drop(t, drop);
    if (uint32_t grow = hm & ~lm; grow && is_tree(t)) {
        void* fl = a_FloraGet ? cdecl_call<void*>(a_FloraGet) : nullptr;
        if (fl && a_TreeRegrow) {
            // Temporarily set non-Host bits so native Tree_RegrowFruit (0x00B03310, thiscall on Flora*)
            // only regrows and restores scale=1.0f for bits in (hm & ~lm), then write exact Host mask.
            uint32_t prev_lo = field<uint32_t>(t, 0x48);
            field<uint32_t>(t, 0x48) = prev_lo | ~hm;
            thiscall<void>(a_TreeRegrow, fl, t);
            if (is_tree(t))
                field<uint32_t>(t, 0x48) = (prev_lo | grow) & hm;
        } else {
            field<uint32_t>(t, 0x48) |= grow;
        }
    }
}
static void tree_apply(const Item& l, uint32_t host)
{
    DeferredOp op{};
    op.type = DeferredOp::Type::TreeApply;
    op.pos = l.pos;
    op.a = host;
    enqueue_op(op);
}
static bool tree_acted(uint32_t was, uint32_t now, uint32_t host) { return (tree_mask(was) & ~tree_mask(now) & tree_mask(host)) != 0; }
static void tree_act(const Item& o, uint32_t now)
{
    uint32_t drop_bits = tree_mask(o.st) & ~tree_mask(now);
    if (!drop_bits)
        return;
    DeferredOp op{};
    op.type = DeferredOp::Type::TreeAct;
    op.pos = o.pos;
    op.a = drop_bits;
    enqueue_op(op);
}

// BUG-0497 (0.7.9 L2): a fruit on the ground in the host's game lies at the same place in a guest's. Each game's
// fruit roll their own way when they fall (the same drop from the same tree came to rest 13 m apart, lab lane 7,
// play_tribe), each game's creatures knock their own down, and the flora recycles the loose fruit farthest from
// its own camera when its free fruit run out (Flora_TakeFruitForDrop 0xB08DF0), so the host's fruit had no copy
// in the guest's game (coop.wobj `missing`) and the guest's own were removed (`dropped`). On: an own fruit within
// 25 m is put at the host's place and kept (engine `place`), a bound one that rolled off is put back, and a host
// fruit still without a copy is made the game's way: a free slot of the nearest tree gets its bit for the drop
// (Flora_DropFruit 0xB09AE0 checks it and 0xB09790 makes the falling cFruit from the free fruit) and the tree's
// mask is put back as it was (no fruit lost from the tree), then the fruit is put at the host's place.
static bool fruit_rest(uint32_t s) { return s == 1 || s == 2; } // falling or on the ground (not held, not hidden)
static bool fruit_place_now(void* o, const net::Vec3& hp, uint32_t host_st)
{
    if (!fruit_rest(host_st) || !fruit_rest(fruit_state(o)))
        return false;
    return game::set_object_position(o, hp);
}
static bool fruit_place(const Item& l, const net::Vec3& hp, uint32_t host_st)
{
    if (!fruit_rest(host_st) || !fruit_rest(fruit_state(l.p)))
        return false;
    game::LiveRef r = game::live_ref(l.p, kFruitNoun);
    if (!r)
        return false;
    DeferredOp op{};
    op.type = DeferredOp::Type::FruitPlace;
    op.ref = r;
    op.pos = hp;
    op.a = host_st;
    enqueue_op(op);
    return true;
}
static void tree_collect(Items& out);
static bool is_tree(void* t);
static uint32_t g_fruit_made_drops, g_fruit_made_fail;
static int fruit_make_now(const net::Vec3& pos, uint32_t host)
{
    if (!fruit_rest(host) || !a_FloraGet || !a_DropFruit)
        return 0;
    void* fl = cdecl_call<void*>(a_FloraGet);
    if (!fl)
        return -1;
    Items trees;
    tree_collect(trees);
    std::sort(trees.begin(), trees.end(), [&](const Item& a, const Item& b) { return net::dist(a.pos, pos) < net::dist(b.pos, pos); });
    int tried = 0;
    float nearest = trees.empty() ? -1.f : net::dist(trees[0].pos, pos);
    for (auto& t : trees) {
        if (net::dist(t.pos, pos) > 60.f || tried++ >= 4)
            break;
        // Audit #316 P2 #6: prefer an empty slot (already scale 0, no visual damage to hanging fruit);
        // only if all slots are full, drop slot 0 and restore its hanging fruit scale via Tree_RegrowFruit.
        uint32_t lo = field<uint32_t>(t.p, 0x48), hi = field<uint32_t>(t.p, 0x4C);
        bool need_regrow = false;
        const int s = pick_fruit_drop_slot(lo, hi, need_regrow);
        const uint32_t bit = 1u << s;
        field<uint32_t>(t.p, 0x48) = lo | bit;
        void* f = thiscall<void*>(a_DropFruit, fl, t.p, s, 1);
        if (is_tree(t.p)) {
            if (need_regrow && a_TreeRegrow) {
                field<uint32_t>(t.p, 0x48) = ~bit;
                thiscall<void>(a_TreeRegrow, fl, t.p);
            }
            if (is_tree(t.p)) {
                field<uint32_t>(t.p, 0x48) = lo;
                field<uint32_t>(t.p, 0x4C) = hi;
            }
        }
        if (!f)
            continue; // no slots, or no fruit to take (TakeFruitForDrop): the next tree
        {
            g_fruit_made_drops++;
            if (IsBadReadPtr(f, 0x170) || game::noun_id(f) != kFruitNoun || !game::set_object_position(f, pos)) {
                g_fruit_made_fail++;
                return 0;
            }
            H->log(M, SK_INFO, "wobj: made the host's fruit at (%.1f %.1f %.1f) from tree slot %d (regrow=%d)",
                   pos.x, pos.y, pos.z, s, (int)need_regrow);
            return 1;
        }
    }
    H->log(M, SK_INFO, "wobj: could not make the host's fruit at (%.1f %.1f %.1f): %zu trees, nearest %.1f m, %d tried", pos.x, pos.y,
           pos.z, trees.size(), nearest, tried);
    return 0;
}
static int fruit_make(const net::Vec3& pos, uint32_t host)
{
    if (!fruit_rest(host) || !a_FloraGet || !a_DropFruit)
        return 0;
    // CORE-13: keep read-only precondition check so unavailable flora returns -1 without burning G.made tries.
    if (!cdecl_call<void*>(a_FloraGet))
        return -1;
    DeferredOp op{};
    op.type = DeferredOp::Type::FruitMake;
    op.pos = pos;
    op.a = host;
    enqueue_op(op);
    return 1;
}

// ---------------------------------------------------------------- kind: interactive ornament (BUG-0459 / BUG-0473)
// cInteractiveOrnament (noun 0x3A2511E, size 0x260): bones, skeletons, carcasses, rocks the avatar can use. They
// come from the save: the same objects at the same places (and with the same serials) on every game. The interact
// node 0xD869B0 walks the avatar there, plays the animation, calls 0xC40360 (the ornament's next model, none for
// the fixture's bones), clears +0xA3 and posts 0xD3353638 {creature, ornament, 0} to cCreatureModeStrategy;
// its listener CreatureStageRewardHandler (vt 0x147AD48, slot 0x18 = 0xD47860) looks the ornament's reward up
// (0xD475E0, made from the model's property 0x3D03B03 at the first lookup) and pays it (0xD46BE0). The reward
// {+0x04 kind (6 a part), +0x08 avatar only, +0x0C trigger message (0xA07DDE8F any), +0x10 uses left, +0x14 level,
// +0x24 used up}: the ornament itself does not change (runtime, lane 9: a bone of kind +0x110 = 2 gave a part,
// +0x10 1 -> 0, +0x24 0 -> 1; a second use paid nothing). So the state of an ornament is its reward's +0x24.
// Only ornaments with a reward are of this kind (+0x110 = 2 on the fixture: bones and skeletons).
constexpr uint32_t kOrnNoun = 0x03A2511E;
constexpr uint32_t kOrnMsg = 0xD3353638;

static void* reward_handler() // the listener of cCreatureModeStrategy that pays rewards
{
    void* st = a_StrategyGet ? cdecl_call<void*>(a_StrategyGet) : nullptr;
    if (!st || IsBadReadPtr(st, 0xC4) || !a_RewardHandlerVt)
        return nullptr;
    void** b = field<void**>(st, 0xBC);
    void** e = field<void**>(st, 0xC0);
    if (!b || e < b || e - b > 64 || IsBadReadPtr(b, (e - b) * 4))
        return nullptr;
    for (void** it = b; it < e; ++it)
        if (*it && !IsBadReadPtr(*it, 0x20) && *(uintptr_t*)*it == a_RewardHandlerVt)
            return *it;
    return nullptr;
}
// Audit #280 VA-P2-09: read-only lookup into CreatureStageRewardHandler::mMap (handler+0x08, EP1 0x00D46B20 /
// 0x00D475E0) so orn_collect/orn_take never pin every planet ornament via AddRef or append duplicate mSlots.
static std::set<std::pair<void*, uint32_t>> g_orn_no_reward;
static uint32_t g_orn_cache_epoch = 0;

static uint8_t* orn_reward_readonly(void* h, void* o, bool* in_map)
{
    if (in_map)
        *in_map = false;
    if (!h || !o || !skg::readable(h, 0x18) || !skg::readable(o, 0x260))
        return nullptr;
    uint8_t** buckets = field<uint8_t**>(h, 0x0C); // mMap + 0x04
    uint32_t nbuckets = field<uint32_t>(h, 0x10);  // mMap + 0x08
    if (!buckets || nbuckets == 0 || nbuckets > 65536 || !skg::readable(buckets, (size_t)nbuckets * sizeof(void*)))
        return nullptr;
    const uint32_t oid = field<uint32_t>(o, 0x24);
    uint8_t* node = buckets[oid % nbuckets];
    int steps = 0;
    while (node && steps++ < 64 && skg::readable(node, 0x188)) {
        if (field<uint32_t>(node, 0x00) == oid) {
            if (in_map)
                *in_map = true;
            uint8_t* beg = field<uint8_t*>(node, 0x08);
            uint8_t* end = field<uint8_t*>(node, 0x0C);
            if (!beg || end < beg || (size_t)(end - beg) > 0x2C * 64 || !skg::readable(beg, (size_t)(end - beg)))
                return nullptr;
            for (uint8_t* r = beg; r + 0x2C <= end; r += 0x2C) {
                uint32_t trig = field<uint32_t>(r, 0x0C);
                if (trig == kOrnMsg || trig == 0xA07DDE8Fu)
                    return r;
            }
            return nullptr;
        }
        node = field<uint8_t*>(node, 0x184);
    }
    return nullptr;
}

static uint8_t* orn_reward(void* o)
{
    void* h = reward_handler();
    if (!h || !a_RewardFind || IsBadReadPtr(o, 0x260))
        return nullptr;
    if (uint32_t ep = game::world_epoch(); ep != g_orn_cache_epoch) {
        g_orn_cache_epoch = ep;
        g_orn_no_reward.clear();
    }
    bool in_map = false;
    uint8_t* r = orn_reward_readonly(h, o, &in_map);
    if (in_map)
        return r; // Already indexed in mMap: never re-enter GetTrigger (prevents duplicate mSlots & AddRef)
    std::pair<void*, uint32_t> key{o, game::object_serial(o)};
    if (g_orn_no_reward.count(key))
        return nullptr;
    if (field<uint8_t>(o, 0xA3) == 0) {
        // Non-interactable ornament not in mMap: avoid pinning scenic rocks/decorations in RewardHandler.
        if (g_orn_no_reward.size() < 4096)
            g_orn_no_reward.insert(key);
        return nullptr;
    }
    r = thiscall<uint8_t*>(a_RewardFind, h, kOrnMsg, o);
    if (!r || IsBadReadPtr(r, 0x2C)) {
        if (g_orn_no_reward.size() < 4096)
            g_orn_no_reward.insert(key);
        return nullptr;
    }
    return r;
}
static_assert(kGone == wobj_orn::kGone, "wobj_orn::kGone mismatch");
static bool is_guest();
// BUG-1261 (ported from fix/agy-open-bugs 576df657, an outside agent; docs/re/creature.md#creature-ornament-fadeout):
// after a real dig (the interact node's Exit 0xD868C0 -> cInteractiveOrnament_FadeOut(orn, 0.5f, true)) or a part
// tier's TierBoneCleanup (0xD408E0) the game fades the bone out and destroys it 3.5 s later. The copy of a use only
// ran NextModel, the reward's +0x24 and +0xA3 (no fade), and a bone the host's game no longer had (kGone) was left:
// the guest kept bones the host did not have (unclickable after a dig nearby, clickable after a far dig or a tier
// cleanup: "the guest digs a fossil where the host sees empty grass"). Now the state carries bit 1 (kFading, +0x238 & 7
// == 2): a fade is copied once (never restarted), and a copy the host's list lacks inside its snapshot's inner radius
// fades too (bound at once, unbound after kOwnGrace snapshots) when the host's list can be trusted
// (wobj_orn::gone_trusted: a host of creature 1.3, kGoneSettleS after the host was away or the world changed). A guest
// reports a fade only to such a host. `coop.wobj use <orn>` without `fade` stays a use without a fade (the older tests).
// `coop.fix wobj.ornament_fade off`: the reward, +0xA3 and the next model only, kGone ignored (0.7.16.1)
static bool g_orn_fade_fix = true;
COOP_FIX("wobj.ornament_fade", "BUG-1261", g_orn_fade_fix,
         "creature: dug-up or removed bones and fossils fade out and disappear on the other player's game too");
static uint32_t g_orn_fades = 0, g_orn_destroys = 0, g_orn_gone_held = 0;
static bool g_orn_host_new = false;          // guest: the host sends and reads fades (creature 1.3)
static double g_orn_unsettled_at = -1000;    // guest: the host away, the world changed, not in the stage (last seen)
static double g_orn_now = 0;                 // guest: this tick's time (the kind's callbacks have none)
static bool orn_gone_ok() { return wobj_orn::gone_trusted(g_orn_fade_fix, g_orn_host_new, g_orn_now, g_orn_unsettled_at); }

static bool orn_take(void* o) { return orn_reward(o) != nullptr; }
static uint32_t orn_state(void* o)
{
    uint8_t* r = orn_reward(o);
    uint32_t flags = IsBadReadPtr(o, 0x260) ? 0u : field<uint32_t>(o, 0x238);
    return wobj_orn::encode_state(r && field<uint8_t>(r, 0x24) != 0, flags, g_orn_fade_fix);
}
static void orn_collect(Items& out) { collect_noun(kOrnNoun, out, orn_state, orn_take); }
// BUG-1251: the game's own dig (the interact node 0xD869B0) shows the ornament's next model first
// (cInteractiveOrnament_NextModel 0xC40360: +0x248 + 1 of the 12-byte model list +0x24C..+0x250, set on the model,
// +0xA4 = 0; nothing without a next model, as the Creature fixture's bones). The copy of a use in the other player's
// game only marked the reward used and cleared +0xA3: a fossil with a model list (dug up: another model, no glow)
// stayed as it was there. Now the copy of a use shows the next model the same way.
// `coop.fix wobj.ornament_model off`: the reward and +0xA3 only (0.7.15).
static bool g_orn_model_fix = true;
COOP_FIX("wobj.ornament_model", "BUG-1251", g_orn_model_fix,
         "creature: a fossil or bone one player digs shows its dug model (the game's next model) in the other player's game too");
static void orn_use(void* o) // used up without the reward, as 0xD46BE0 leaves the last use (and the interact node the ornament)
{
    uint8_t* r = orn_reward(o);
    if (!r || field<uint8_t>(r, 0x24))
        return;
    if (g_orn_model_fix && a_OrnUsed)
        thiscall<int>(a_OrnUsed, o); // (the interact node's own call, before it clears +0xA3)
    field<int>(r, 0x10) = 0;
    field<uint8_t>(r, 0x24) = 1;
    field<uint8_t>(o, 0xA3) = 0;
}
static void orn_fade(void* o) // BUG-1261: fade out and destroy (0.5 s delay + 3.0 s fade -> DestroyInstance)
{
    if (!g_orn_fade_fix || !game::listed(o, kOrnNoun) || IsBadReadPtr(o, 0x260))
        return;
    uint32_t flags = field<uint32_t>(o, 0x238);
    if (wobj_orn::flags_fading_to_destroy(flags))
        return; // fading already: never restart the 500 ms timer or the alpha
    // cInteractiveOrnament::Update 0xC40A50 skips the fade when +0xA9 == 0 (hidden) or +0x238 & 1: destroyed at once
    if (!a_OrnFadeOut || !field<uint8_t>(o, 0xA9) || (flags & 1u)) {
        game::destroy_instance(o);
        g_orn_destroys++;
        return;
    }
    thiscall<void>(a_OrnFadeOut, o, 0.5f, true);
    g_orn_fades++;
}
static void orn_apply_state_now(void* o, uint32_t local_st, uint32_t remote)
{
    wobj_orn::Plan p = wobj_orn::apply_plan(local_st, remote, g_orn_fade_fix);
    if (p.use)
        orn_use(o);
    if (p.fade)
        orn_fade(o);
}
static void orn_apply_state(const Item& l, uint32_t remote)
{
    if (game::LiveRef r = game::live_ref(l.p, kOrnNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::OrnApply;
        op.ref = r;
        op.a = l.st;
        op.b = remote;
        enqueue_op(op);
    }
}
// guest: kGone only when the host's list is trusted (review finding 6); a host gets kGone from a guest's act only for a
// copy that faded on the guest (acted)
static bool orn_gone_held(uint32_t host)
{
    if (host != kGone || !is_guest() || orn_gone_ok())
        return false;
    g_orn_gone_held++;
    return true;
}
static bool orn_behind(uint32_t local, uint32_t host)
{
    return !orn_gone_held(host) && wobj_orn::behind(local, host, g_orn_fade_fix);
}
static void orn_apply(const Item& l, uint32_t host)
{
    if (!orn_gone_held(host))
        orn_apply_state(l, host);
}
static bool orn_acted(uint32_t was, uint32_t now, uint32_t host) // guest: fades only to a host that reads them
{
    return wobj_orn::acted(was, now, host, g_orn_fade_fix && (g_orn_host_new || !is_guest()));
}
static void orn_act(const Item& o, uint32_t guest_now) { orn_apply_state(o, guest_now); }

// ---------------------------------------------------------------- kind: herd (a nest's species extinct, BUG-0460)
// cHerd (noun 0x1BE418E, game::kHerdNoun): +0x34 its home (the save's: the same on every game), +0x84 the avatar's
// own, +0xA4 its species, +0x160 its nest, +0x190 mbExtinction. When a species dies out the host's game runs
// 0xBA4750 from cSpeciesRelationshipManager::ApplyEvent: the relation 6, the "extinct" card, and cHerd_SetExtinct
// 0xC6AED0 on every herd of the species (+0x190 = 1, nest +0x120 = 1: the extinct nest of the minimap). A guest
// gets the host's relationship table (social.cpp, MSG_SPECIES) but writes it, it never runs 0xBA4750: its herds
// and nests stayed alive. Extinction is the host's: a guest only applies it (no request).

static void herd_collect(Items& out)
{
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* p) {
            if (noun != game::kHerdNoun || IsBadReadPtr(o, 0x220) || field<uint8_t>(o, 0x84))
                return true;
            // BUG-1682 (#5): never overwrite a rival player's home nest extinction flags in Creature Rivals.
            if (creature_rivals::active() && creature_rivals::herd_owner(o) != 255)
                return true;
            void* nest = field<void*>(o, 0x160);
            if (!nest || IsBadReadPtr(nest, 0x130))
                return true; // only nests are on the map
            const float* hp = &field<float>(o, 0x34);
            uint32_t st = (field<uint8_t>(o, 0x190) ? 1u : 0u) | (field<uint8_t>(nest, 0x120) ? 2u : 0u);
            ((Items*)p)->push_back(Item{o, game::object_serial(o), {hp[0], hp[1], hp[2]}, st});
            return true;
        },
        &out);
}
// host state: bit 0 herd +0x190, bit 1 nest +0x120 (BUG-1682 #5: bidirectional 0->1 and 1->0 revert).
static bool herd_behind(uint32_t local, uint32_t host) { return host != kGone && ((local & 3u) != (host & 3u)); }
static void herd_apply_now(void* h, uint32_t local_st, uint32_t host)
{
    if (!h || !game::listed(h, game::kHerdNoun) || IsBadReadPtr(h, 0x220))
        return;
    if ((host & 1) && !(local_st & 1)) {
        if (host & 2)
            thiscall<void>(a_HerdSetExtinct, h); // both, as the species' extinction does
        else
            thiscall<void>(a_HerdSetExtinctFlag, h, true);
    } else if (!(host & 1) && (local_st & 1)) {
        thiscall<void>(a_HerdSetExtinctFlag, h, false);
    }
    void* nest = field<void*>(h, 0x160);
    if (nest && !IsBadReadPtr(nest, 0x130))
        field<uint8_t>(nest, 0x120) = (host & 2) ? 1 : 0;
}
static void herd_apply(const Item& l, uint32_t host)
{
    if (game::LiveRef r = game::live_ref(l.p, game::kHerdNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::HerdApply;
        op.ref = r;
        op.a = l.st;
        op.b = host;
        enqueue_op(op);
    }
}
static bool herd_acted(uint32_t, uint32_t, uint32_t) { return false; }
static void herd_act(const Item&, uint32_t) {}

// ---------------------------------------------------------------- kind: tribe tool (BUG-0514, BUG-0523, BUG-0524)
// cTribeTool (noun 0x18C8F0C) of the tribes (tribe +0x36C): the weapon racks, instrument stands, the healer's
// hut, the fire pit. The palette's placement makes one in the game of the player who bought it, an NPC tribe's
// in each game on its own (docs/re/tribe.md 5, #tribe-tools-all): a rack the host bought was in the host's game
// only, so a guest could not click it and its members never got the weapon (the guest's orders run on the
// host, on the host's rack, found by position). The tools are the host's: a guest gets a copy of every host tool
// it has none of (the same type at the host's place, upright), so its click on the rack becomes the host's
// GrabTool there.
// State: the tool type (vt 0x58) | the host's index of its tribe << 8 | 1 << 16 for the player tribe.
// BUG-0523: every tribe's tools, not the player tribe's only; a tool the palette drags
// is not sent (it is not placed yet); a guest's own tool the host has not (another spot, a tribe the host has
// not) goes with the game's RemoveTool, the host's is made in the mapped tribe.
// BUG-0524: a tool a guest bought for the player tribe (its own copy without a host
// partner) is a request to the host, which places the same there (the old one of the type goes, as the
// palette does); the guest's copy is bound to it at the next snapshot. The food was paid in the guest's game
// (the shared food ledger takes its change to the host).
constexpr uint32_t kToolPlayer = 1u << 16;
constexpr uint32_t kToolHasYaw = 1u << 19; // BUG-1662 (#1): bits 20..31 carry quantized upright yaw (0..4095)
static constexpr float kPiF = 3.14159265358979323846f;

static void tool_tangent_frame(const net::Vec3& pos, net::Vec3& up, net::Vec3& east, net::Vec3& north)
{
    float len = std::sqrt(pos.x * pos.x + pos.y * pos.y + pos.z * pos.z);
    up = len > 1e-3f ? net::Vec3{pos.x / len, pos.y / len, pos.z / len} : net::Vec3{0.f, 0.f, 1.f};
    net::Vec3 ref = std::fabs(up.y) < 0.9f ? net::Vec3{0.f, 1.f, 0.f} : net::Vec3{1.f, 0.f, 0.f};
    east = {ref.y * up.z - ref.z * up.y, ref.z * up.x - ref.x * up.z, ref.x * up.y - ref.y * up.x};
    float el = std::sqrt(east.x * east.x + east.y * east.y + east.z * east.z);
    if (el > 1e-4f)
        east = {east.x / el, east.y / el, east.z / el};
    north = {up.y * east.z - up.z * east.y, up.z * east.x - up.x * east.z, up.x * east.y - up.y * east.x};
}
static bool tool_read_yaw(void* tool, const net::Vec3& pos, uint32_t& y12)
{
    void* sp = game::cast(tool, 0x1186577);
    if (!sp)
        return false;
    const float* q = vcall<const float*>(sp, 0x30 / 4);
    if (!q || IsBadReadPtr(q, 16))
        return false;
    float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    if (!std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || !std::isfinite(qw))
        return false;
    net::Vec3 up, east, north;
    tool_tangent_frame(pos, up, east, north);
    net::Vec3 fwd{1.f - 2.f * (qy * qy + qz * qz), 2.f * (qx * qy + qw * qz), 2.f * (qx * qz - qw * qy)};
    float fx = fwd.x * east.x + fwd.y * east.y + fwd.z * east.z;
    float fy = fwd.x * north.x + fwd.y * north.y + fwd.z * north.z;
    if (fx * fx + fy * fy < 1e-6f)
        return false;
    float yaw = std::atan2(fy, fx);
    int bin = (int)std::lround((yaw + kPiF) / (2.f * kPiF) * 4096.f) & 0xFFF;
    y12 = (uint32_t)bin;
    return true;
}
static bool tool_apply_yaw(void* tool, const net::Vec3& pos, uint32_t st)
{
    if (!(st & kToolHasYaw))
        return false;
    void* sp = game::cast(tool, 0x1186577);
    if (!sp)
        return false;
    const float* cur = vcall<const float*>(sp, 0x30 / 4);
    if (!cur || IsBadReadPtr(cur, 16))
        return false;
    uint32_t cur_y12 = 0;
    if (!tool_read_yaw(tool, pos, cur_y12))
        return false;
    uint32_t want_y12 = (st >> 20) & 0xFFFu;
    int diff = (int)want_y12 - (int)cur_y12;
    if (diff > 2048)
        diff -= 4096;
    if (diff < -2048)
        diff += 4096;
    if (std::abs(diff) <= 4)
        return false;
    float dyaw = (float)diff * (2.f * kPiF / 4096.f);
    net::Vec3 up, east, north;
    tool_tangent_frame(pos, up, east, north);
    float s = std::sin(dyaw * 0.5f), c = std::cos(dyaw * 0.5f);
    float rx = up.x * s, ry = up.y * s, rz = up.z * s, rw = c;
    float bx = cur[0], by = cur[1], bz = cur[2], bw = cur[3];
    float nq[4] = {
        rw * bx + rx * bw + ry * bz - rz * by,
        rw * by - rx * bz + ry * bw + rz * bx,
        rw * bz + rx * by - ry * bx + rz * bw,
        rw * bw - rx * bx - ry * by - rz * bz,
    };
    float nl = std::sqrt(nq[0] * nq[0] + nq[1] * nq[1] + nq[2] * nq[2] + nq[3] * nq[3]);
    if (!(nl > 1e-4f))
        return false;
    for (float& v : nq)
        v /= nl;
    vcall<void>(sp, 0x3C / 4, (void*)nq);
    return true;
}
static int tool_yaw_delta(uint32_t a, uint32_t b)
{
    if (!(a & kToolHasYaw) || !(b & kToolHasYaw))
        return 0;
    int d = (int)((a >> 20) & 0xFFFu) - (int)((b >> 20) & 0xFFFu);
    if (d > 2048)
        d -= 4096;
    if (d < -2048)
        d += 4096;
    return std::abs(d);
}
static uint32_t tool_state(int type, int tribe, bool player, void* tool = nullptr, const net::Vec3* pos = nullptr)
{
    uint32_t st = (uint32_t)(type & 0xFF) | (uint32_t)(tribe & 0xFF) << 8 | (player ? kToolPlayer : 0);
    uint32_t y12 = 0;
    if (tool && pos && tool_read_yaw(tool, *pos, y12))
        st |= kToolHasYaw | (y12 << 20);
    return st;
}
static bool is_guest();
// guest: the player tribe's tools this game had when the host's first snapshot came, and the copies it made: never a
// purchase (a copy left from an earlier session or world is not bought again on the host)
static std::set<std::pair<void*, uint32_t>> g_tool_base;
static std::map<std::pair<void*, uint32_t>, net::Vec3> g_tool_last_pos; // BUG-1662: detect moved existing shacks
constexpr size_t kMaxToolLastPos = 256; // BUG-1699: cap tool position cache across long Tribe sessions
static void record_tool_last_pos(void* t, uint32_t ser, const net::Vec3& pos)
{
    if (!t)
        return;
    if (!g_tool_last_pos.count({t, ser}) && g_tool_last_pos.size() >= kMaxToolLastPos)
        g_tool_last_pos.erase(g_tool_last_pos.begin());
    g_tool_last_pos[{t, ser}] = pos;
}
static bool g_tool_base_done;
static bool g_tool_prev_swapped; // BUG-1684 (#3): reset g_tool_base on Tribe Rivals perspective swap
static double g_tool_planner_closed_at = -100.0; // ERL-11: post-Planner RTT grace against shack snap-back
static bool tool_planner_busy(double now)
{
    if (pause_guard::any_planner_open()) {
        g_tool_planner_closed_at = now;
        return true;
    }
    return now >= g_tool_planner_closed_at && now - g_tool_planner_closed_at < 1.5;
}
static void tool_collect(Items& out)
{
    bool swapped = tribe_rivals::perspective_swapped();
    if (swapped != g_tool_prev_swapped) {
        g_tool_prev_swapped = swapped;
        g_tool_base.clear();
        g_tool_last_pos.clear();
        g_tool_base_done = false;
    }
    const bool riv = tribe_rivals::active();
    if (!g_tool_base_done && is_guest()) { // the first look after a reset (the first snapshot's reconcile)
        g_tool_base_done = true;
        tribe::for_each_tool(
            false,
            [](void* t, int, int, bool, const net::Vec3& pos, void*) {
                uint32_t ser = game::object_serial(t);
                g_tool_base.insert({t, ser});
                record_tool_last_pos(t, ser, pos);
            },
            nullptr);
    }
    struct CollectCtx {
        Items* out;
        bool guest_riv;
        bool swapped;
    } ctx{&out, is_guest() && riv, swapped};
    tribe::for_each_tool(
        true,
        [](void* t, int type, int ix, bool player, const net::Vec3& pos, void* u) {
            auto* c = (CollectCtx*)u;
            // BUG-1684 (#3): in Tribe Rivals on Guest, only treat Guest's swapped own tribe as kToolPlayer
            // (never Host's orig_player_tribe() during pre-swap startup).
            bool own_player = c->guest_riv ? (c->swapped && player) : player;
            c->out->push_back(Item{t, game::object_serial(t), pos, tool_state(type, ix, own_player, t, &pos)});
        },
        &ctx);
    // BUG-1699: prune stale entries from g_tool_last_pos and g_tool_base that are no longer live tools.
    if (g_tool_last_pos.size() > out.size() + 32 || g_tool_last_pos.size() > kMaxToolLastPos) {
        std::set<std::pair<void*, uint32_t>> live;
        for (const auto& it : out)
            live.insert({it.p, it.id});
        for (auto it = g_tool_last_pos.begin(); it != g_tool_last_pos.end();)
            it = live.count(it->first) ? std::next(it) : g_tool_last_pos.erase(it);
        for (auto it = g_tool_base.begin(); it != g_tool_base.end();)
            it = live.count(*it) ? std::next(it) : g_tool_base.erase(it);
    }
}
static uint32_t g_tools_removed, g_tool_buys_tx, g_tool_buys_rx, g_tool_buys_done;
static bool tool_behind(uint32_t local, uint32_t host)
{
    if (host == kGone && local != kGone)
        return true;
    return host != kGone && local != kGone && tool_yaw_delta(local, host) > 8;
}
constexpr uint32_t kTribeToolNoun = 0x018C8F0Cu;
static void tool_apply_now(void* t, const net::Vec3& pos, uint32_t local_st, uint32_t host)
{
    if (!t || !game::listed(t, kTribeToolNoun))
        return;
    if ((local_st & kToolPlayer) && pause_guard::any_planner_open())
        return; // ERL-11: never mutate/remove player-tribe shacks underneath live Village Planner
    if (host == kGone) {
        if (!tribe::remove_tool(t))
            return;
        g_tools_removed++;
        H->log(M, SK_INFO, "wobj: removed a tribe tool type %u the host has not at (%.1f %.1f %.1f)", local_st & 0xFF, pos.x, pos.y, pos.z);
        return;
    }
    tool_apply_yaw(t, pos, host);
}
static void tool_apply(const Item& l, uint32_t host)
{
    if ((l.st & kToolPlayer) && tool_planner_busy(H ? H->time_seconds() : 0.0))
        return; // ERL-11: suppress player-tribe shack overrides while Village Planner is open or settling
    if (game::LiveRef r = game::live_ref(l.p, kTribeToolNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::ToolApply;
        op.ref = r;
        op.pos = l.pos;
        op.a = l.st;
        op.b = host;
        enqueue_op(op);
    }
}
static ToolLayoutSyncFn g_sync_tool_layout = nullptr;
void set_tool_layout_sync_fn(ToolLayoutSyncFn fn) { g_sync_tool_layout = fn; }

static bool move_tool_shack(void* tool, const net::Vec3& pos)
{
    if (pause_guard::any_planner_open())
        return false; // ERL-11: never relocate shacks or mutate cTribe::mToolLayout during live Village Planner
    if (!game::set_object_position(tool, pos))
        return false;
    // CORE-01: sync cTribe::mToolLayout after moving an existing tool shack so Village Planner
    // StartObjectPlacement never indexes mSlots[-1].
    if (g_sync_tool_layout)
        g_sync_tool_layout(tool, pos);
    return true;
}

static bool tool_place_now(void* o, uint32_t id, const net::Vec3& hp, uint32_t local_st, uint32_t host_st)
{
    if ((local_st & 0xFFFFu) != (host_st & 0xFFFFu))
        return false;
    if (!move_tool_shack(o, hp))
        return false;
    record_tool_last_pos(o, id, hp);
    tool_apply_yaw(o, hp, host_st);
    return true;
}
static bool tool_place(const Item& l, const net::Vec3& hp, uint32_t host_st)
{
    // BUG-1662 (#1): relocate only matching tool type & tribe index, and apply Host yaw orientation outside frame.
    if ((l.st & 0xFFFFu) != (host_st & 0xFFFFu))
        return false;
    if ((l.st & kToolPlayer) && tool_planner_busy(H ? H->time_seconds() : 0.0))
        return false; // ERL-11: do not snap dragged/dropped shacks back while Village Planner is active
    game::LiveRef r = game::live_ref(l.p, kTribeToolNoun);
    if (!r)
        return false;
    DeferredOp op{};
    op.type = DeferredOp::Type::ToolPlace;
    op.ref = r;
    op.pos = hp;
    op.a = l.st;
    op.b = host_st;
    op.c = l.id;
    enqueue_op(op);
    return true;
}
static bool tool_acted(uint32_t was, uint32_t now, uint32_t host)
{
    if (!(was & kToolPlayer) || host == kGone)
        return false;
    return tool_yaw_delta(was, now) > 8 && tool_yaw_delta(now, host) > 8;
}
static void tool_act(const Item& o, uint32_t now)
{
    if (now == kGone)
        return;
    if (game::LiveRef r = game::live_ref(o.p, kTribeToolNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::ToolAct;
        op.ref = r;
        op.pos = o.pos;
        op.a = now;
        enqueue_op(op);
    }
}
// 1 made, 0 failed (a try), -1 not now (no try counted)
static int tool_make_now(const net::Vec3& pos, uint32_t host)
{
    int type = (int)(host & 0xFF), ix = (int)(host >> 8 & 0xFF);
    if (host == kGone || type < 1 || type > 10)
        return 0;
    int has = tribe::has_tool_type(ix, type);
    if (has != 0)
        return -1; // (-1: no such tribe here yet)
    void* t = tribe::make_tool(ix, type, pos);
    if (t) {
        uint32_t ser = game::object_serial(t);
        g_tool_base.insert({t, ser});
        record_tool_last_pos(t, ser, pos);
        tool_apply_yaw(t, pos, host);
    }
    if (t)
        H->log(M, SK_INFO, "wobj: made the host's tribe tool type %d (tribe %d) at (%.1f %.1f %.1f)", type, ix, pos.x, pos.y, pos.z);
    return t ? 1 : 0;
}
static int tool_make(const net::Vec3& pos, uint32_t host)
{
    int type = (int)(host & 0xFF), ix = (int)(host >> 8 & 0xFF);
    if (host == kGone || type < 1 || type > 10)
        return 0;
    if (tribe::has_tool_type(ix, type) != 0)
        return -1;
    DeferredOp op{};
    op.type = DeferredOp::Type::ToolMake;
    op.pos = pos;
    op.a = host;
    enqueue_op(op);
    return 1;
}
static void send_act(int k, uint32_t id, const net::Vec3& pos, uint32_t now);
static int tool_kind();
// guest: its own tool without a host partner; true: keep it (a purchase or planner move on its way to the host)
struct ToolBuy {
    double first = 0, sent = -100;
};
static std::map<std::pair<void*, uint32_t>, ToolBuy> g_tool_buys;
static bool tool_own(const Item& l, double now)
{
    if (!(l.st & kToolPlayer))
        return false;
    // BUG-1662 (#1): allow moved known shacks (when Guest repositioned an existing shack in Tribe Planner)
    // instead of rejecting g_tool_base and reverting the shack to Host's old spot.
    if (g_tool_base.count({l.p, l.id})) {
        auto lp = g_tool_last_pos.find({l.p, l.id});
        if (lp == g_tool_last_pos.end() || net::dist(l.pos, lp->second) <= 0.25f)
            return false; // unmoved base tool: not a purchase or move
    }
    ToolBuy& b = g_tool_buys[{l.p, l.id}];
    if (b.first == 0)
        b.first = now;
    if (pause_guard::any_planner_open()) {
        g_tool_planner_closed_at = now;
        b.first = now; // ERL-11: hold off forwarding until the player finishes placing in Village Planner
        return true;
    }
    if (C.host_away && C.host_away()) {
        b.first = now; // pause 20 s timeout while host is away (e.g. in an editor)
        return true;
    }
    if (now - b.first > 20.0)
        return false; // the host never placed it (refused): this game drops it as any own copy
    if (now - b.sent >= 2.0) {
        b.sent = now;
        send_act(tool_kind(), 0, l.pos, l.st);
        g_tool_buys_tx++;
        H->log(M, SK_INFO, "wobj: bought/moved a tribe tool type %u at (%.1f %.1f %.1f): asking the host", l.st & 0xFF, l.pos.x, l.pos.y, l.pos.z);
    }
    return true;
}
// host: a guest's purchase or planner move/rotate (deferred outside frame via DeferredOp::ToolBuy)
static void tool_buy_now(uint8_t from, const net::Vec3& pos, uint32_t st)
{
    if (!(st & kToolPlayer))
        return;
    int type = (int)(st & 0xFF);
    if (type < 1 || type > 10 || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    // BUG-1662 (#1): if the player's tribe already owns this tool type within village range, move & rotate
    // it in place (works for moves <= 2 m too and charges 0 food) instead of failing or destroying/rebuilding.
    struct FindExisting {
        int type;
        bool riv;
        void* want_tribe;
        net::Vec3 pos;
        void* hit = nullptr;
        float best = 60.f;
    } q{type, tribe_rivals::active(), tribe_rivals::active() ? tribe_rivals::tribe_of_player(from) : nullptr, pos};
    // BUG-1750: in Tribe Rivals, never match/relocate another tribe's tool if sender has no assigned tribe yet
    if (q.riv) {
        if (!q.want_tribe)
            return;
        net::Vec3 trp{};
        if (!game::object_position(q.want_tribe, trp) || net::dist(pos, trp) > 80.f)
            return; // destination must also be within <= 80 m of sender's tribe
    } else if (C.stage_center) {
        net::Vec3 pt_pos{};
        if (C.stage_center(pt_pos) && net::dist(pos, pt_pos) > 150.f)
            return;
    }
    tribe::for_each_tool(
        q.riv,
        [](void* t, int tt, int, bool player, const net::Vec3& tp, void* u) {
            auto* f = (FindExisting*)u;
            if (tt != f->type)
                return;
            if (!f->riv && !player)
                return;
            if (f->riv && f->want_tribe) {
                // BUG-1777 (TRIBE-10): Require tool shack to belong to sender's own tribe (+0x1F8 == want_tribe)
                // so neighboring NPC/rival shacks within 80 m are never hijacked/teleported for 0 food.
                if (!skg::readable(t, 0x1FC) || field<void*>(t, 0x1F8) != f->want_tribe)
                    return;
                net::Vec3 trp{};
                if (!game::object_position(f->want_tribe, trp) || net::dist(tp, trp) > 80.f ||
                    net::dist(f->pos, trp) > 80.f)
                    return;
            }
            float d = net::dist(tp, f->pos);
            if (d < f->best) {
                f->best = d;
                f->hit = t;
            }
        },
        &q);
    if (q.hit) {
        if (!q.riv && !tribe::can_modify_together_tool(from, q.hit, true))
            return; // GD-56: non-owner Guest cannot move/rotate another player's shack in Together mode
        if (!move_tool_shack(q.hit, pos))
            return;
        tool_apply_yaw(q.hit, pos, st);
        g_tool_buys_done++;
        H->log(M, SK_INFO, "wobj: player %u moved/rotated tribe tool type %d to (%.1f %.1f %.1f)", from, type, pos.x, pos.y, pos.z);
        return;
    }
    if (tribe::buy_player_tool_for(from, type, pos)) {
        // Apply placement yaw orientation to the newly created shack as well (BUG-1662 #1).
        struct FindNew {
            int type;
            net::Vec3 pos;
            void* hit = nullptr;
            float best = 3.f;
        } fn{type, pos};
        tribe::for_each_tool(
            true,
            [](void* t, int tt, int, bool, const net::Vec3& tp, void* u) {
                auto* f = (FindNew*)u;
                if (tt != f->type)
                    return;
                float d = net::dist(tp, f->pos);
                if (d < f->best) {
                    f->best = d;
                    f->hit = t;
                }
            },
            &fn);
        if (fn.hit)
            tool_apply_yaw(fn.hit, pos, st);
        g_tool_buys_done++;
        H->log(M, SK_INFO, "wobj: player %u bought a tribe tool type %u at (%.1f %.1f %.1f): placed here too", from, st & 0xFF, pos.x, pos.y, pos.z);
    }
}
static void tool_buy(uint8_t from, const net::Vec3& pos, uint32_t st)
{
    g_tool_buys_rx++;
    if (!(st & kToolPlayer))
        return;
    int type = (int)(st & 0xFF);
    if (type < 1 || type > 10 || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    DeferredOp op{};
    op.type = DeferredOp::Type::ToolBuy;
    op.from = from;
    op.pos = pos;
    op.a = st;
    enqueue_op(op);
}

// ---------------------------------------------------------------- kind: game bundle (BUG-0548, 0.7.9 L2)
// cGameBundle (noun 0x18C431C): an amount of food (+0x134 float, +0x12C its type) in a container (+0x128: the
// container interface, vector of bundles at +4..+8, max count at +0x1C). The food mats' bundles are the tribes'
// food (tribe +0x20C; shared.cpp, the NPC tribes' own); the others lie on the ground in the bundle manager's one
// ground container (cBundleManager +0x1C, a cGameBundleGroundContainer, noun 0x1906183, its interface at +0x34) or
// are carried by a creature (a tribe member: the creature's own container interface at +0x34, max 1). Runtime (lab
// lanes 6 / 7, play_tribe and play_civ): the host's game had 2-6 such bundles near the guest that the guest's had not
// (the host's members carry food from the mat and from kills, its hunts drop food on the ground; a guest's copies of
// those creatures run no behaviour). On: the host's ground bundles lie in every guest's game (made in its ground
// container, CreateBundles, at the host's place), the bundles its creatures carry are carried by the guest's copy of
// the creature (the nearest one within 4 m of the host's carrier), a guest's own ground bundle the host has not is
// removed (RemoveBundles of the bundle) and one a guest's member took is taken on the host too.
constexpr uint32_t kBundleNoun = 0x018C431C;
constexpr uint32_t kBundleCarried = 0x100; // class bit: carried by a creature (else on the ground)
static uintptr_t a_BundleMgrGet, a_CreateBundles, a_RemoveBundles;
static uint8_t* bundle_mgr() { return a_BundleMgrGet ? cdecl_call<uint8_t*>(a_BundleMgrGet) : nullptr; }
static void* ground_container()
{
    uint8_t* m = bundle_mgr();
    uint8_t* g = m && !IsBadReadPtr(m, 0x20) ? field<uint8_t*>(m, 0x1C) : nullptr;
    return g && !IsBadReadPtr(g, 0x60) ? g + 0x34 : nullptr;
}
static bool container_ok(void* c, int* count = nullptr)
{
    if (!c || IsBadReadPtr(c, 0x20))
        return false;
    void** b = field<void**>(c, 4);
    void** e = field<void**>(c, 8);
    void** cap = field<void**>(c, 0xC);
    int mx = field<int>(c, 0x1C);
    if ((b || e) && (!b || e < b || cap < e || e - b > 4096))
        return false;
    if (count)
        *count = (int)(e - b);
    return mx >= 0 && mx < 100000;
}
static bool is_creature_noun(uint32_t n) { return n == 0x018EB45E || n == 0x018EB4B7; } // creature, citizen
// the creature that carries a bundle (nullptr: none): only a creature of the game's object list (a holder that is
// another container, a food mat's, has no object 0x34 before it: noun_id of it faulted on a null vtable, lab
// 20261106-042445, the host at its first snapshot)
static void* bundle_carrier(void* holder, const std::set<void*>& creatures)
{
    if (!holder)
        return nullptr;
    void* c = (uint8_t*)holder - 0x34;
    return creatures.count(c) ? c : nullptr;
}
static void bundle_collect(Items& out)
{
    void* ground = ground_container();
    Items all;
    collect_noun(kBundleNoun, all, [](void* o) { return IsBadReadPtr(o, 0x138) ? 0u : field<uint32_t>(o, 0x134); });
    if (all.empty())
        return;
    std::set<void*> creatures;
    game::for_each_live_object(
        [](void* o, uint32_t n, void* u) {
            if (is_creature_noun(n))
                ((std::set<void*>*)u)->insert(o);
            return true;
        },
        &creatures);
    for (auto& it : all) {
        void* holder = field<void*>(it.p, 0x128);
        uint32_t type = field<uint32_t>(it.p, 0x12C) & 0xFF;
        if (ground && holder == ground) {
            it.cls = type;
            it.aux = it.pos;
        } else if (void* c = bundle_carrier(holder, creatures)) {
            it.cls = type | kBundleCarried;
            if (!game::object_position(c, it.aux))
                continue;
        } else
            continue; // a tribe's food (its mat): the tribe's food amount, not this kind
        out.push_back(it);
    }
}
const char* bundle_holder(void* b, void** carrier)
{
    *carrier = nullptr;
    if (!b || IsBadReadPtr(b, 0x138))
        return "held";
    void* holder = field<void*>(b, 0x128);
    if (holder && holder == ground_container())
        return "ground";
    if (holder && !IsBadReadPtr((uint8_t*)holder - 0x34, 0x40)) {
        void* c = (uint8_t*)holder - 0x34;
        bool is_c = false;
        struct Q {
            void* c;
            bool* found;
        } q{c, &is_c};
        game::for_each_object(
            [](void* o, uint32_t n, void* u) {
                auto* q = (Q*)u;
                if (o == q->c && is_creature_noun(n)) {
                    *q->found = true;
                    return false;
                }
                return true;
            },
            &q);
        if (is_c) {
            *carrier = c;
            return "carried";
        }
    }
    return "held";
}
static uint32_t g_bundles_made, g_bundles_carried, g_bundles_removed;
static void bundle_remove(void* b)
{
    if (!a_RemoveBundles || !game::listed(b, kBundleNoun) || IsBadReadPtr(b, 0x138))
        return;
    void* mgr = bundle_mgr();
    if (!mgr)
        return; // CORE-11: guard null cBundleManager before RemoveBundles thiscall
    float amt = field<float>(b, 0x134);
    thiscall<float>(a_RemoveBundles, mgr, amt > 0 ? amt : 1.f, (void*)nullptr, b); // the bundle alone: destroyed
    g_bundles_removed++;
}
// BUG-0684 (docs/re/tribe.md#tribe-carried-bundles): the carried-bundle rules below assume that the guest's tribe members are
// copies that run no behaviour of their own: true in Tribe. In Civ the old tribe villages run their own behaviour in each
// game: a guest's member was handed the host's carried food (the nearest empty hand within 8 m) or carried its own, the
// mod removed that bundle from its container while its gather node held it, and the node's next step read the empty
// container (132 caught faults at 0xC23469 per frame, play_civ). Outside Tribe a carried bundle is left to the game
// that carries it: none is made from the host's, none is removed. `coop.fix wobj.bundle_civ_carried off`: 0.7.10.
static bool g_bundle_civ_fix = true;
COOP_FIX("wobj.bundle_civ_carried", "BUG-0684", g_bundle_civ_fix,
         "civ: food a creature of the guest's game carries is never taken from it or handed to it by the mod outside Tribe");
static uint32_t g_bundles_left_alone;
static bool carried_left_alone(uint32_t cls)
{
    return g_bundle_civ_fix && (cls & kBundleCarried) && game::mode_id() != modes::kTribe;
}
static float bundle_amt(uint32_t st)
{
    if (st == kGone)
        return 0.f;
    float a = 0.f;
    memcpy(&a, &st, 4);
    return (std::isfinite(a) && a >= 0.f && a <= 1000.f) ? a : 0.f;
}
// BUG-1682 (#5): sync partial food-bundle amount changes bidirectionally, not only full kGone removal.
static bool bundle_behind(uint32_t local, uint32_t host)
{
    return host == kGone || std::fabs(bundle_amt(local) - bundle_amt(host)) > 0.25f;
}
static void bundle_apply_now(void* b, uint32_t cls, uint32_t host)
{
    if (carried_left_alone(cls)) {
        if (host == kGone)
            g_bundles_left_alone++;
        return;
    }
    if (host == kGone) {
        bundle_remove(b);
        return;
    }
    float ha = bundle_amt(host);
    if (ha > 0.f && game::listed(b, kBundleNoun) && !IsBadReadPtr(b, 0x138) &&
        !IsBadWritePtr((uint8_t*)b + 0x134, 4))
        field<float>(b, 0x134) = ha;
}
static void bundle_apply(const Item& l, uint32_t host)
{
    if (carried_left_alone(l.cls)) {
        if (host == kGone)
            g_bundles_left_alone++;
        return;
    }
    if (game::LiveRef r = game::live_ref(l.p, kBundleNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::BundleApply;
        op.ref = r;
        op.a = l.cls;
        op.b = host;
        enqueue_op(op);
    }
}
static bool bundle_acted(uint32_t was, uint32_t now, uint32_t host)
{
    if (now == kGone && host != kGone)
        return true;
    float na = bundle_amt(now), wa = bundle_amt(was), ha = bundle_amt(host);
    return now != kGone && host != kGone && na + 0.25f < wa && na + 0.25f < ha;
}
static void bundle_act_now(void* b, uint32_t cls, uint32_t now)
{
    if (cls & kBundleCarried)
        return;
    if (now == kGone) {
        bundle_remove(b); // a player of the guest's game took it from the ground
        return;
    }
    float na = bundle_amt(now);
    if (na > 0.f && game::listed(b, kBundleNoun) && !IsBadReadPtr(b, 0x138) &&
        na < field<float>(b, 0x134) && !IsBadWritePtr((uint8_t*)b + 0x134, 4))
        field<float>(b, 0x134) = na;
}
static void bundle_act(const Item& o, uint32_t now)
{
    if (o.cls & kBundleCarried)
        return;
    if (game::LiveRef r = game::live_ref(o.p, kBundleNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::BundleAct;
        op.ref = r;
        op.a = o.cls;
        op.b = now;
        enqueue_op(op);
    }
}
// guest: a bundle its own creature carries stays (its member's own load: the host gets the food through the shared food)
// BUG-0617 (docs/re/tribe.md#tribe-carried-bundles): a guest's copy of a carried bundle is carried by the guest's copy of
// the member, drawn 1-3.5 m behind the host's member: at the next snapshot it was often more than `tol` (3 m) from the
// host's bundle, stayed unbound, and as an own carried bundle it stayed for good: the mirror kept carrying food the
// host's member had delivered (`Tribe:guest_only:game_bundle_carried`), and with its hand full the next copy could not be
// made (`host_only`). Now a carried bundle binds (and its copy finds the carrier) within kCarriedTol and a guest's unbound carried
// bundle is not kept (dropped as any own copy: the guest's members run no behaviour of their own while the host plays).
constexpr float kCarriedTol = 8.f;
// BUG-0661 (docs/re/tribe.md#tribe-bundle-reclass): the host's game moves a carried bundle into its ground container (the
// carrier died, or put it down) as the same object: the guest's copy stayed bound and carried by the copy of the member
// (or lay on, carried on, by another), so the host's ground food was missing on the guest (the detector's
// `Tribe:host_only:game_bundle` with a `guest_only:game_bundle_carried` next to it). With wobj.bundle_reclass a bound copy
// whose host bundle changed between ground and carried is removed and made again in the right container. Tribe only:
// in Civ the old villages' members run their own behaviour and a bundle taken from a member's hand faults its gather
// node (BUG-0684, K7's). Off: 0.7.10.
static bool g_bundle_reclass_fix = true;
COOP_FIX("wobj.bundle_reclass", "BUG-0661", g_bundle_reclass_fix,
         "tribe / civ: food a host member drops lies on the ground in every game, not carried on by the member's copy");
static bool bundle_own(const Item& l, double)
{
    return carried_left_alone(l.cls);
}
static float bundle_tol(uint32_t cls) { return (cls & kBundleCarried) ? kCarriedTol : 3.f; }
static void* find_bundle_container(uint32_t cls, const net::Vec3& aux)
{
    if (cls & kBundleCarried) { // the guest's copy of the carrier: the nearest creature with an empty hand
        struct Q {
            net::Vec3 at;
            float best;
            void* c;
        } q{aux, kCarriedTol, nullptr}; // BUG-0617: the copy of the carrier lags
        game::for_each_live_object(
            [](void* o, uint32_t n, void* u) {
                auto* q = (Q*)u;
                net::Vec3 p;
                int cnt = 0;
                if (is_creature_noun(n) && game::object_position(o, p) && net::dist(p, q->at) < q->best &&
                    container_ok((uint8_t*)o + 0x34, &cnt) && cnt == 0 && field<int>((uint8_t*)o + 0x34, 0x1C) >= 1) {
                    q->best = net::dist(p, q->at);
                    q->c = o;
                }
                return true;
            },
            &q);
        return q.c ? (uint8_t*)q.c + 0x34 : nullptr;
    }
    void* cont = ground_container();
    return container_ok(cont) ? cont : nullptr;
}
static int bundle_make_now(const net::Vec3& pos, uint32_t host, uint32_t cls, const net::Vec3& aux)
{
    if (host == kGone || !a_CreateBundles || !bundle_mgr())
        return 0;
    if (carried_left_alone(cls)) { // BUG-0684: no hand of the guest's own creatures gets the host's carried food
        g_bundles_left_alone++;
        return 0;
    }
    float amt;
    memcpy(&amt, &host, 4);
    if (!std::isfinite(amt) || amt <= 0.f || amt > 1000.f)
        return 0;
    void* cont = find_bundle_container(cls, aux);
    if (!cont)
        return -1;
    void* b = thiscall<void*>(a_CreateBundles, bundle_mgr(), amt, cont, (int)(cls & 0xFF));
    if (!b || IsBadReadPtr(b, 0x138) || game::noun_id(b) != kBundleNoun)
        return 0;
    game::set_object_position(b, pos);
    (cls & kBundleCarried ? g_bundles_carried : g_bundles_made)++;
    H->log(M, SK_INFO, "wobj: made the host's %s bundle (%.1f food, type %u) at (%.1f %.1f %.1f)", cls & kBundleCarried ? "carried" : "ground",
           amt, cls & 0xFF, pos.x, pos.y, pos.z);
    return 1;
}
static int bundle_make(const net::Vec3& pos, uint32_t host, uint32_t cls, const net::Vec3& aux)
{
    if (host == kGone || !a_CreateBundles || !bundle_mgr())
        return 0;
    if (carried_left_alone(cls)) {
        g_bundles_left_alone++;
        return 0;
    }
    float amt;
    memcpy(&amt, &host, 4);
    if (!std::isfinite(amt) || amt <= 0.f || amt > 1000.f)
        return 0;
    // CORE-13: keep strictly read-only carrier/ground container precondition check before enqueueing so
    // lagging carriers return -1 instead of burning the 3-try G.made cap.
    if (!find_bundle_container(cls, aux))
        return -1;
    DeferredOp op{};
    op.type = DeferredOp::Type::BundleMake;
    op.pos = pos;
    op.aux = aux;
    op.a = host;
    op.b = cls;
    enqueue_op(op);
    return 1;
}

// ---------------------------------------------------------------- kind: cultural target (BUG-0540, 0.7.9 L2b)
// cCulturalTarget (noun 0x3D5C325): the points of a city its religious attackers aim at. The city setup 0xBE7D40
// makes 4 per city (stored in the city record +0x618, +0x78 + 0x80 * i, docs/re/civ.md#civ-host-cultural-targets);
// each game puts them by its own city layout, so in the same city they stood metres apart (detector rows
// `unmatched:cultural_target` in campaign_space, 2 of 3 without a partner within 3 m). On: a guest's target binds to
// the host's within 3 m, else the nearest unbound one of its own within 120 m is put at the host's place (the
// spatial object's SetPosition), and a bound one that drifts more than 0.5 m is put back. No make, no removal (both
// games have 4 per city).
constexpr uint32_t kCultTargetNoun = 0x03D5C325;
static uint32_t cult_state(void*) { return 0; }
static void cult_collect(Items& out) { collect_noun(kCultTargetNoun, out, cult_state); }
static bool cult_place_now(void* o, const net::Vec3& hp) { return game::set_object_position(o, hp); }
static bool cult_place(const Item& l, const net::Vec3& hp, uint32_t)
{
    game::LiveRef r = game::live_ref(l.p, kCultTargetNoun);
    if (!r)
        return false;
    DeferredOp op{};
    op.type = DeferredOp::Type::CultPlace;
    op.ref = r;
    op.pos = hp;
    enqueue_op(op);
    return true;
}

// ---------------------------------------------------------------- kind: city ornament (BUG-0541, 0.7.9 L2b)
// A city's decorations (noun 0x18C88E4, the model instance 0x2AE5BA7 at obj +0x228, its group at +0x22C): the city
// setup 0xBE7D40 (and 0xB90DA0) calls 0xBE6A50 thiscall(city, bool effect), which makes 3 groups (the 3 keys at city
// +0x528, 0xC bytes each) x the count of property 0x6414D84 (3) = 9 per city: CreateInstance(0x18C88E4), its model
// 0xC6F910 thiscall(obj, 0x2AE5BA7, city vt 0x4C(group), group), then 0xBD97B0 thiscall(city, obj) puts it in a free
// slot of the city's layout (cLayoutSlot::SetObject, the slot +0xC, the planet's up there 0xB7F2E0) or at the city
// hall when no slot is free (docs/re/space.md#space-city-ornaments). Each game takes its own free slots and its own
// group variants: on the `space` fixture the 9 of one colony city stood elsewhere in each game in 2 of 3 runs (lab
// 20261106-044822: 9 on the guest only, by another city; 20261106-045215: 9 on the host only at city 0 and 9 on the
// guest only by another city). On: a guest's decoration binds to the host's within 1.5 m, else the nearest unbound
// one of its own anywhere on the planet is put at the host's place (position and the planet's up there), a bound one
// that drifts more than 0.5 m is put back. Which cities have their decorations at all differs too (5 to 86 per game
// and load, the same cities' sets, stable for a minute, not by the camera: a ship over a bare city for 25 s made
// none): a host city whose set the guest has not gets its set the game's way (0xBE6A50 on the guest's nearest city
// without decorations, then moved to the host's places), and a guest's decoration left without a host partner is
// removed the way City_RemoveTurret removes a turret: its layout slot cleared (0xAFADD0 on city +0x4B4),
// DestroyInstance, erased from the city's decoration vector (+0x308..+0x30C, 0xD5AA90). The model variant (the
constexpr uint32_t kOrnamentNoun = wobj_corn::kOrnamentNoun, kCityOrnModel = wobj_corn::kCityOrnModel;
static uintptr_t a_PlanetModelGet, a_PlanetUpAt, a_CityDecorate, a_LayoutClear, a_VecErase;
constexpr uint32_t kCityNounW = 0x018C43E8;
// Audit #316 #19: cCity::mDecorationsLayout is at +0x450 (0x4B4 was mTurretsLayout!).
constexpr uintptr_t kCityDecor = 0x308, kCityLayout = 0x450;
static uint32_t g_corn_sets, g_corn_removed, g_corn_models;
// BUG-1456: city_ornament was Space-only and left the decoration model variant (+0x22C: lamp post, tree planter,
// fountain, brazier) per game. On: city_ornament runs in Civ as well and updates a bound decoration's model variant
// (+0x22C + cSpatialObject::SetModelKey {variant, 0, 0x9430ADD7}). Off: Space-only, positions only (0.7.17).
static bool g_civ_corn_fix = true;
COOP_FIX("civ.city_ornament", "BUG-1456", g_civ_corn_fix,
         "civ: a city's decorations (lamp posts, planters, fountains) match the host's in position and model variant");
static uint32_t corn_state(void* o) { return wobj_corn::encode_state(field<uint32_t>(o, 0x22C), g_civ_corn_fix); }
static bool corn_take(void* o) { return !IsBadReadPtr(o, 0x230) && field<uint32_t>(o, 0x228) == kCityOrnModel; }
static uint32_t corn_class(void* o) { return field<uint32_t>(o, 0x22C); }
static void corn_collect(Items& out) { collect_noun(kOrnamentNoun, out, corn_state, corn_take, corn_class); }
static void* decor_city(void* o);
static bool corn_place_now(void* o, const net::Vec3& hp)
{
    if (!corn_take(o) || game::noun_id(o) != kOrnamentNoun)
        return false;
    // Audit #316 #22: never relocate a decoration more than kCityOrnMaxRelocate (60 m) away from its owning city.
    void* c = decor_city(o);
    net::Vec3 cp{};
    if (!c || !game::object_position(c, cp) || !city_ornament_relocate_ok(net::dist(cp, hp)))
        return false;
    void* sp = (uint8_t*)o + 0x70; // the spatial interface (0xBD97B0 / 0xFF96B0)
    float p[3] = {hp.x, hp.y, hp.z};
    vcall<void>(sp, 0x38 / 4, (void*)p);
    void* pm = a_PlanetModelGet && a_PlanetUpAt ? cdecl_call<void*>(a_PlanetModelGet) : nullptr;
    if (pm) {
        float q[4] = {0, 0, 0, 1};
        void* qr = thiscall<void*>(a_PlanetUpAt, pm, (void*)q, (void*)p);
        vcall<void>(sp, 0x3C / 4, qr ? qr : (void*)q);
    }
    return true;
}
static bool corn_place(const Item& l, const net::Vec3& hp, uint32_t)
{
    if (!corn_take(l.p) || game::noun_id(l.p) != kOrnamentNoun)
        return false;
    // Validate 60 m city ownership synchronously so guest_tick does not bind out-of-range ornaments,
    // then run the spatial SetPosition/SetOrientation mutation outside Present().
    void* c = decor_city(l.p);
    net::Vec3 cp{};
    if (!c || !game::object_position(c, cp) || !city_ornament_relocate_ok(net::dist(cp, hp)))
        return false;
    game::LiveRef r = game::live_ref(l.p, kOrnamentNoun);
    if (!r)
        return false;
    DeferredOp op{};
    op.type = DeferredOp::Type::CornPlace;
    op.ref = r;
    op.pos = hp;
    enqueue_op(op);
    return true;
}
static std::vector<void*> cities()
{
    std::vector<void*> v;
    game::for_each_live_object(
        [](void* o, uint32_t n, void* u) {
            if (n == kCityNounW && !IsBadReadPtr(o, 0x530))
                ((std::vector<void*>*)u)->push_back(o);
            return true;
        },
        &v);
    return v;
}
static bool decor_ok(void* c, void*** b, void*** e)
{
    *b = field<void**>(c, kCityDecor);
    *e = field<void**>(c, kCityDecor + 4);
    return !(*b || *e) || (*b && *e >= *b && *e - *b < 256 && !IsBadReadPtr(*b, (*e - *b) * 4 + 1));
}
static void* decor_city(void* o)
{
    for (void* c : cities()) {
        void **b, **e;
        if (decor_ok(c, &b, &e))
            for (void** it = b; it && it < e; ++it)
                if (*it == o)
                    return c;
    }
    return nullptr;
}
static bool corn_behind(uint32_t local, uint32_t host) { return wobj_corn::behind(local, host, g_civ_corn_fix); }
static void corn_apply_now(void* o, uint32_t local_st, uint32_t host)
{
    if (!o || !game::listed(o, kOrnamentNoun) || !corn_take(o))
        return;
    if (wobj_corn::should_set_model(local_st, host, g_civ_corn_fix)) {
        field<uint32_t>(o, 0x22C) = host;
        uint32_t key[3];
        wobj_corn::model_key(host, key);
        vcall<void>((uint8_t*)o + 0x70, 0x94 / 4, (const uint32_t*)key); // cSpatialObject::SetModelKey (0xC889A0)
        g_corn_models++;
        return;
    }
    if (host != kGone || !a_LayoutClear || !a_VecErase)
        return;
    void* c = decor_city(o);
    if (!c)
        return; // not a city's (left alone)
    thiscall<void>(a_LayoutClear, (uint8_t*)c + kCityLayout, o);
    game::destroy_instance(o); // (the vector's reference keeps it until the erase)
    cdecl_call<int>(a_VecErase, (uint8_t*)c + kCityDecor, (void*)&o);
    g_corn_removed++;
}
static void corn_apply(const Item& l, uint32_t host)
{
    if (game::LiveRef r = game::live_ref(l.p, kOrnamentNoun)) {
        DeferredOp op{};
        op.type = DeferredOp::Type::CornApply;
        op.ref = r;
        op.a = l.st;
        op.b = host;
        enqueue_op(op);
    }
}
static int corn_make_now(const net::Vec3& pos, uint32_t)
{
    if (!a_CityDecorate)
        return 0;
    void* best = nullptr;
    float bd = 120.f;
    for (void* c : cities()) {
        net::Vec3 cp;
        if (game::object_position(c, cp) && net::dist(cp, pos) < bd) {
            bd = net::dist(cp, pos);
            best = c;
        }
    }
    if (!best)
        return 0;
    void **b, **e;
    if (!decor_ok(best, &b, &e))
        return 0;
    if (b != e)
        return -1; // it has its set: moved to the host's places by the relocation
    thiscall<void>(a_CityDecorate, best, 0);
    g_corn_sets++;
    H->log(M, SK_INFO, "wobj: the city at %.0f m from the host's decoration at (%.1f %.1f %.1f) got its decorations", bd, pos.x, pos.y, pos.z);
    return 1;
}
static int corn_make(const net::Vec3& pos, uint32_t host)
{
    if (!a_CityDecorate)
        return 0;
    void* best = nullptr;
    float bd = 120.f;
    for (void* c : cities()) {
        net::Vec3 cp;
        if (game::object_position(c, cp) && net::dist(cp, pos) < bd) {
            bd = net::dist(cp, pos);
            best = c;
        }
    }
    if (!best)
        return 0;
    void **b, **e;
    if (!decor_ok(best, &b, &e))
        return 0;
    if (b != e)
        return -1;
    DeferredOp op{};
    op.type = DeferredOp::Type::CornMake;
    op.pos = pos;
    op.a = host;
    enqueue_op(op);
    return 1;
}

static void citizen_place_now(void* o, const net::Vec3& hp);
static void space_citizen_place_now(void* o, const net::Vec3& hp);

static void drain_ops_task(void*)
{
    g_ops_queued = false;
    std::deque<DeferredOp> todo;
    todo.swap(g_ops);
    const uint32_t cur_epoch = game::world_epoch();
    const uint32_t cur_mode = game::mode_id();
    for (const auto& op : todo) {
        if (op.gen != g_op_gen || op.epoch != cur_epoch || op.mode != cur_mode)
            continue;
        switch (op.type) {
        case DeferredOp::Type::FruitEat:
            if (void* o = game::live(op.ref))
                fruit_eat(o);
            break;
        case DeferredOp::Type::FruitPlace:
            if (void* o = game::live(op.ref))
                fruit_place_now(o, op.pos, op.a);
            break;
        case DeferredOp::Type::TreeApply:
        case DeferredOp::Type::TreeAct: {
            Items trees;
            tree_collect(trees);
            for (const auto& t : trees) {
                if (net::dist(t.pos, op.pos) < 0.5f && is_tree(t.p)) {
                    if (op.type == DeferredOp::Type::TreeApply)
                        tree_apply_now(t.p, op.a);
                    else
                        tree_drop(t.p, op.a);
                    break;
                }
            }
            break;
        }
        case DeferredOp::Type::FruitMake:
            fruit_make_now(op.pos, op.a);
            break;
        case DeferredOp::Type::OrnApply:
            if (void* o = game::live(op.ref))
                orn_apply_state_now(o, op.a, op.b);
            break;
        case DeferredOp::Type::HerdApply:
            if (void* o = game::live(op.ref))
                herd_apply_now(o, op.a, op.b);
            break;
        case DeferredOp::Type::ToolApply:
            if (void* o = game::live(op.ref))
                tool_apply_now(o, op.pos, op.a, op.b);
            break;
        case DeferredOp::Type::ToolPlace:
            if (void* o = game::live(op.ref))
                tool_place_now(o, op.c, op.pos, op.a, op.b);
            break;
        case DeferredOp::Type::ToolAct:
            if (void* o = game::live(op.ref))
                tool_apply_yaw(o, op.pos, op.a);
            break;
        case DeferredOp::Type::ToolMake:
            tool_make_now(op.pos, op.a);
            break;
        case DeferredOp::Type::ToolBuy:
            tool_buy_now(op.from, op.pos, op.a);
            break;
        case DeferredOp::Type::BundleApply:
            if (void* o = game::live(op.ref))
                bundle_apply_now(o, op.a, op.b);
            break;
        case DeferredOp::Type::BundleAct:
            if (void* o = game::live(op.ref))
                bundle_act_now(o, op.a, op.b);
            break;
        case DeferredOp::Type::BundleMake:
            bundle_make_now(op.pos, op.a, op.b, op.aux);
            break;
        case DeferredOp::Type::CultPlace:
            if (void* o = game::live(op.ref))
                cult_place_now(o, op.pos);
            break;
        case DeferredOp::Type::CornPlace:
            if (void* o = game::live(op.ref))
                corn_place_now(o, op.pos);
            break;
        case DeferredOp::Type::CornApply:
            if (void* o = game::live(op.ref))
                corn_apply_now(o, op.a, op.b);
            break;
        case DeferredOp::Type::CornMake:
            corn_make_now(op.pos, op.a);
            break;
        case DeferredOp::Type::CitizenPlace:
            if (void* o = game::live(op.ref))
                citizen_place_now(o, op.pos);
            break;
        case DeferredOp::Type::SpaceCitizenPlace:
            if (void* o = game::live(op.ref))
                space_citizen_place_now(o, op.pos);
            break;
        }
    }
}

// ---------------------------------------------------------------- the table
// ---------------------------------------------------------------- kind: citizen (Civ city citizens, BUG-0476)
// cCreatureCitizen (noun 0x18EB4B7) of the cities: each game spawns and walks its own (an idle walk 0xD57680
// picked by Citizen_OffStageCheck outside Tribe, docs/re/civ.md#civ-roads-citizens), so a fifth to a half of
// them were elsewhere on the guest. The host's citizens near a guest (its pointer, else the host's capital)
// are sent like the other kinds; a guest binds its own citizens to them by position (both games spawn the
// same number per city) and walks each bound one to the host's (the game's own MoveTo, so it animates), or
// puts it there when it is far. Their size is the fields kind `civ_citizen` (below, BUG-0475's Civ half).
constexpr uint32_t kCitizenNoun = 0x018EB4B7;
// BUG-1231: standing city citizens on the host play gestures (0x04A1DD75, 0x04A3442D, 0x050B5AB8, ...) in 20-45 % of
// standing samples, while a guest's bound copies only stood in plain idle 0x02481DE5. Carry the host citizen's drawn
// animation id in the snapshot's existing u32 state word (older guests ignore it; older hosts send 0) and play standing
// gestures on the guest's bound copies. `coop.fix civ.citizen_gesture off`: state stays 0 and copies stay in plain idle.
static bool g_cit_gesture_fix = true;
COOP_FIX("civ.citizen_gesture", "BUG-1231", g_cit_gesture_fix,
         "civ: a guest's copies of standing city citizens play the host's citizens' gestures instead of only plain idle");
static uint32_t citizen_state(void* o)
{
    if (!g_cit_gesture_fix)
        return 0;
    uint32_t anim = 0;
    return game::drawn_state(o, nullptr, &anim) ? anim : 0;
}
static void citizen_collect(Items& out) { collect_noun(kCitizenNoun, out, citizen_state); }
static bool citizen_behind(uint32_t, uint32_t) { return false; }
static void citizen_apply(const Item&, uint32_t) {}
static bool citizen_acted(uint32_t, uint32_t, uint32_t) { return false; }
static void citizen_act(const Item&, uint32_t) {}
// m: walked when farther than kCitizenWalk from where the host's is now (its last place moved on with its
// velocity), put there over kCitizenPut (the detector's 15 m). A walk goes kCitizenLead s ahead of the host's
// and is given again only when that goal moved 2 m or after 1.5 s (a MoveTo every tick hardly walks: BUG-0281)
constexpr float kCitizenWalk = 1.5f, kCitizenPut = 12.f, kCitizenLead = 1.5f;
static uint32_t g_cit_walks, g_cit_puts, g_cit_far;
// BUG-0553: each game keeps a pool of citizens per planet and moves it to the city near its own camera
// (BUG-0526). A bound copy far from the host's (kCitizenFar, no walk lags that much) was moved by the guest's
// game to the city the guest looks at: left there (it was put back at the host's city, the guest's city empty).
// `coop.fix civ.citizen_far off`: put back however far (0.7.5).
constexpr float kCitizenFar = 60.f;
static bool g_cit_far_fix = true;
COOP_FIX("civ.citizen_far", "BUG-0553", g_cit_far_fix, "civ: a guest's citizens the game moved to the city its camera is at stay there");

static void citizen_follow(const Item& l, const net::Vec3& hp, const net::Vec3& v, double age, Follow& st, double now)
{
    float t = (float)std::min(age, 1.5);
    net::Vec3 at{hp.x + v.x * t, hp.y + v.y * t, hp.z + v.z * t};
    float d = net::dist(l.pos, at);
    if (g_cit_far_fix && d > kCitizenFar) {
        g_cit_far++;
        return;
    }
    if (d > kCitizenPut) {
        game::stop(l.p);
        game::place(l.p, at, game::orientation(l.p));
        st.at = -100;
        g_cit_puts++;
        return;
    }
    float sp = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (d <= kCitizenWalk && sp < 0.3f)
        return; // there, and the host's stands: the game's own idle
    net::Vec3 goal = sp >= 0.3f ? net::Vec3{at.x + v.x * kCitizenLead, at.y + v.y * kCitizenLead, at.z + v.z * kCitizenLead} : at;
    if (net::dist(goal, st.goal) < 2.f && now - st.at < 1.5)
        return;
    game::move_to(l.p, goal, 0.5f);
    st.goal = goal;
    st.at = now;
    g_cit_walks++;
}
// BUG-1227: a walking copy ran at its host citizen's own speed (the game's walk, ~8 m/s for a running citizen) and so
// kept the distance it lost at the walk's start (the velocity is known after two snapshots, 0.5-1 s): p50 4.7 / p90 7.4 m
// behind the host's citizen at the same moment, the neighbours' copies crossed it (its own copy the nearest in 41 % of the
// moving samples; NPC proxies p90 0.47 m, Civ vehicles 0.12 m in the same session, lab 20261117-133529). Now, every frame
// while the host's citizen walks, the copy (still walked by the game's MoveTo, so it animates) is placed (no teleport
// mark: the walk gait goes on, BUG-0360) a part of the way to where the host's is now: its last place moved on with its
// velocity for the snapshot's age; the error closes in ~kCitizenGlide s, at most kCitizenGlideMax m/s over its own walk.
// `coop.fix civ.citizen_lead off`: only the MoveTo (0.7.14).
constexpr float kCitizenGlide = 0.12f, kCitizenGlideMax = 4.f, kCitizenAhead = 1.0f;
static bool g_cit_lead_fix = true;
COOP_FIX("civ.citizen_lead", "BUG-1227", g_cit_lead_fix, "civ: a guest's walking city citizens are where the host's are now, not metres behind");
static uint32_t g_cit_glides;
static double g_drive_dt = 0; // the frame's time (drive_frame)
// BUG-1229: a city citizen's run animation 0x02481DB0 is played by its behaviour tree's nodes (their enters and exits,
// e.g. the node rows 0x1591648 / 0x1591608 / 0x1591400 of the citizens' table, docs/re/civ.md#civ-citizen-run), not by
// the locomotion: a MoveTo walks a citizen without it, and the idle refresh (Creature_IdleRefresh, only when no main
// animation is left) would give a citizen the standing 0x02481DE5 however fast it moves (its walk gait word is always 0).
// Measured (civ_citizen_trail, the a<id> rows of 4 sessions): a guest's copy keeps the animation it had when it was bound
// for the whole minute while the mod walks it, the run or the idle: bound in the idle it slid in its standing pose
// whenever it ran (the copies of running host citizens played the run in 8-98 % of the samples, by session: how many were
// bound in the run), bound in the run it ran in place while it stood (guest 37-59 % of the standing samples, host 5-13 %).
// Now, while the host's citizen or the copy itself moves (from kCitizenRunOn m/s until both are under kCitizenRunOff),
// the copy plays the run when another animation is on it, and a standing copy in the run gets the game's idle refresh (at
// most every kCitizenRunGap s each). `coop.fix civ.citizen_run off`: the copy's animation is left alone (0.7.14).
constexpr uint32_t kCitizenRunAnim = 0x02481DB0;
constexpr float kCitizenRunOn = 1.5f, kCitizenRunOff = 0.3f; // m/s
constexpr double kCitizenRunGap = 0.2, kCitizenRunSmooth = 0.15; // s
static bool g_cit_run_fix = true;
COOP_FIX("civ.citizen_run", "BUG-1229", g_cit_run_fix, "civ: a guest's copies of city citizens run while they move and stand still while they stand");
struct CitizenRun {
    bool on = false;      // moving (with the hysteresis above)
    double at = -100;     // the last play or idle refresh
    double seen = 0;      // when pos was read
    net::Vec3 pos{};      // the copy's place then
    float own = 0;        // the copy's own speed, smoothed (m/s)
    uint32_t last_gesture = 0; // BUG-1231: last standing gesture played from the host
    double gesture_at = -100;  // when last_gesture was played
};
static std::map<uint32_t, CitizenRun> g_cit_run; // the copy's id in this game -> its state (cleared with the binds)
static uint32_t g_cit_run_plays, g_cit_run_ends, g_cit_gesture_plays, g_cit_gesture_ends;
static std::map<uint32_t, uint32_t> g_cit_run_over; // (diagnostics) the animation a moving copy had instead of the run
static void citizen_run(const Item& l, float host_sp, double now, bool still = false, uint32_t host_st = 0)
{
    if (!g_cit_run_fix && !g_cit_gesture_fix)
        return;
    CitizenRun& r = g_cit_run[l.id];
    if (still) // BUG-1230: held at its standing host citizen (citizen_hold): stands, whatever its own walk does
        r.seen = 0;
    double dt = now - r.seen;
    if (r.seen > 0 && dt > 0 && dt < 0.5) {
        float inst = net::dist(l.pos, r.pos) / (float)dt;
        r.own += (inst - r.own) * (float)std::min(1.0, dt / kCitizenRunSmooth);
    } else
        r.own = 0;
    r.seen = now;
    r.pos = l.pos;
    float sp = still ? 0.f : std::max(host_sp, r.own);
    r.on = sp >= kCitizenRunOn || (r.on && sp >= kCitizenRunOff);
    uint32_t anim = 0;
    if (now - r.at < kCitizenRunGap || !game::drawn_state(l.p, nullptr, &anim))
        return;
    if (!r.on) { // stands: play host standing gesture (BUG-1231), or end a run left on it in idle (BUG-1229)
        auto act = civlogic::citizen_gesture_step(g_cit_gesture_fix, false, anim, host_st, r.last_gesture, r.gesture_at, now);
        if (act == civlogic::CitizenAnimAction::PlayGesture) {
            game::play_animation(l.p, host_st, -1, false);
            r.at = now;
            g_cit_gesture_plays++;
            return;
        }
        if (act == civlogic::CitizenAnimAction::EndToIdle) {
            game::idle_refresh(l.p, true);
            r.at = now;
            g_cit_gesture_ends++;
            return;
        }
        if (g_cit_run_fix && anim == kCitizenRunAnim) {
            game::idle_refresh(l.p, true);
            r.at = now;
            g_cit_run_ends++;
        }
        return;
    }
    r.last_gesture = 0;
    if (!g_cit_run_fix || anim == kCitizenRunAnim)
        return;
    if (g_cit_run_over.size() < 64 || g_cit_run_over.count(anim))
        g_cit_run_over[anim]++;
    game::play_animation(l.p, kCitizenRunAnim, -1, false); // as the citizens' nodes play it (PlayAnimation(run, -1, 0))
    r.at = now;
    g_cit_run_plays++;
}
// BUG-1230: while the host's citizen stands, the guest's own behaviour still walks the copy now and then (every few
// seconds, at the citizens' 8 m/s, as each game walks its own citizens): citizen_follow walked it back only when it was
// over kCitizenWalk off and its last MoveTo to the same point was 1.5 s old, so the copy ran 8-12 m away and back
// (standing host citizens: their copies over 3 m off in 7-22 % of the samples, civ_citizen_trail's json of 6 sessions;
// the walk goal y<id> was the host citizen's place all along, so not a goal left ahead at its stop). A StopMovement or
// a MoveTo back as soon as it walks off is not enough: the behaviour walks it again within a second (2-3 m out and back
// every 1-2 s, lab 20261117-152554). Now, every frame while the host's citizen stands, the copy is placed (no teleport
// mark, at its own distance from the planet's centre) a part of the way to the host's citizen (time constant
// kCitizenHoldGlide, at most kCitizenHoldMax m/s), and a walk of its own (over kCitizenHoldAway m/s away from it between
// two frames) over kCitizenHoldFree m off is walked back with a MoveTo at once (at most every kCitizenHoldGap s: a
// MoveTo every frame hardly walks, BUG-0281). Within kCitizenHoldFree m it is held, and citizen_run takes it as standing
// (its own walk against the hold would keep it in the run). A StopMovement there made its behaviour walk again at once
// and play the run again (2-5 stops a second per copy, lab 20261117-153309). `coop.fix civ.citizen_hold off`: only
// citizen_follow's walk (0.7.14).
constexpr float kCitizenHoldFree = kCitizenWalk, kCitizenHoldAway = 1.0f, kCitizenHoldNear = 0.15f; // m, m/s, m
constexpr float kCitizenHoldGlide = 0.06f, kCitizenHoldMax = 10.f;                                  // s, m/s
constexpr double kCitizenHoldGap = 0.3;                                                             // s
static bool g_cit_hold_fix = true;
COOP_FIX("civ.citizen_hold", "BUG-1230", g_cit_hold_fix, "civ: a guest's copy of a standing city citizen stays where the host's stands, not running 10 m off and back");
struct CitizenHold {
    double seen = 0;  // when it was read
    float d = 0;      // its distance from the host's citizen then, after this mod's place
    double at = -100; // the last MoveTo back
};
static std::map<uint32_t, CitizenHold> g_cit_hold; // the copy's id in this game -> its state (cleared with the binds)
static uint32_t g_cit_holds, g_cit_hold_places;
// true: the copy is held at its standing host citizen (within kCitizenHoldFree m)
static bool citizen_hold(const Item& l, const net::Vec3& hp, float host_sp, double now)
{
    if (!g_cit_hold_fix)
        return false;
    CitizenHold& h = g_cit_hold[l.id];
    float rl = std::sqrt(l.pos.x * l.pos.x + l.pos.y * l.pos.y + l.pos.z * l.pos.z);
    float rh = std::sqrt(hp.x * hp.x + hp.y * hp.y + hp.z * hp.z);
    net::Vec3 to = rh > 1.f ? net::Vec3{hp.x * rl / rh, hp.y * rl / rh, hp.z * rl / rh} : hp; // at its own height
    float d = net::dist(l.pos, to);
    double dt = now - h.seen;
    bool away = h.seen > 0 && dt > 0 && dt < 0.5 && (d - h.d) / (float)dt > kCitizenHoldAway;
    h.seen = now;
    h.d = d;
    if (host_sp >= 0.3f || d > kCitizenPut || g_drive_dt <= 0) {
        h.seen = 0;
        return false; // the host's walks (citizen_drive) or citizen_follow puts it
    }
    if (d > kCitizenHoldFree && away && now - h.at >= kCitizenHoldGap) { // ran off: walked back at once
        game::move_to(l.p, hp, 0.5f);
        g_cit_holds++;
        h.at = now;
    }
    if (d <= kCitizenHoldNear)
        return true;
    float fdt = (float)std::min(g_drive_dt, 0.1);
    float step = std::min(d * (1.f - std::exp(-fdt / kCitizenHoldGlide)), kCitizenHoldMax * fdt);
    float k = step / d;
    game::place(l.p, {l.pos.x + (to.x - l.pos.x) * k, l.pos.y + (to.y - l.pos.y) * k, l.pos.z + (to.z - l.pos.z) * k},
                game::orientation(l.p));
    h.d = d - step;
    g_cit_hold_places++;
    return d <= kCitizenHoldFree;
}
static void citizen_drive(const Item& l, const net::Vec3& hp, const net::Vec3& v, double age, uint32_t host_st)
{
    float sp = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    double now = H->time_seconds();
    bool still = citizen_hold(l, hp, sp, now); // BUG-1230
    citizen_run(l, sp, now, still, host_st);
    if (!g_cit_lead_fix || sp < 0.3f || g_drive_dt <= 0)
        return; // the host's stands: citizen_follow's walk and the game's idle
    float t = (float)std::min(age, (double)kCitizenAhead);
    net::Vec3 at{hp.x + v.x * t, hp.y + v.y * t, hp.z + v.z * t};
    float d = net::dist(l.pos, at);
    if (d <= 0.2f || d > kCitizenPut)
        return; // there, or citizen_follow puts it
    float dt = (float)std::min(g_drive_dt, 0.1);
    float step = std::min(d * (1.f - std::exp(-dt / kCitizenGlide)), (sp + kCitizenGlideMax) * dt);
    float k = step / d;
    game::place(l.p, {l.pos.x + (at.x - l.pos.x) * k, l.pos.y + (at.y - l.pos.y) * k, l.pos.z + (at.z - l.pos.z) * k},
                game::orientation(l.p));
    g_cit_glides++;
}
// BUG-1221: after a load (the host loads a save, the guests follow) each game's pool of citizens starts at its own spots
// and the first snapshot bound them first come (in the host's id order) within the 30 m bind radius: a host citizen
// whose free guest partner stood farther stayed unbound and that guest citizen walked on its own for good (2-4 of 19,
// civ_citizens warm runs, also 0.7.14.1). Now the new binds of a snapshot go by nearest pairs over all of its unbound
// citizens (`pair_nearest`), and a host citizen still without a copy takes the guest's nearest free citizen within
// kCitizenRelocate, which is put at the host's place and bound (lab 20261117-121708 with the switch off: the free
// guest citizen of an unbound host one stood 35-76 m away, for up to 40 s and longer). A city's citizens stand within
// ~80 m of each other and the cities are hundreds of metres apart (civ_npc: the far city 855 m from the capital), so
// no citizen of the guest's other city (the one its camera is at, BUG-0553) is taken.
// `coop.fix civ.citizen_rebind off`: first come within 30 m, no relocation (0.7.14).
constexpr float kCitizenRelocate = 120.f;
static bool g_cit_rebind_fix = true;
COOP_FIX("civ.citizen_rebind", "BUG-1221", g_cit_rebind_fix,
         "civ: after a load every city citizen near a guest finds its partner (nearest pairs, the guest's free citizen within 120 m moved there)");
static uint32_t g_cit_relocs;
static void citizen_place_now(void* o, const net::Vec3& hp)
{
    game::stop(o);
    game::place(o, hp, game::orientation(o));
    g_cit_relocs++;
}
static bool citizen_place(const Item& l, const net::Vec3& hp, uint32_t)
{
    game::LiveRef r = game::live_ref(l.p, kCitizenNoun);
    if (!r)
        return false;
    DeferredOp op{};
    op.type = DeferredOp::Type::CitizenPlace;
    op.ref = r;
    op.pos = hp;
    enqueue_op(op);
    return true;
}

// ---------------------------------------------------------------- kinds on a planet in Space (BUG-0490)
// docs/re/space.md#space-planet-life. A colony planet's citizens (the same cCreatureCitizen noun) are a pool
// of 150 that each game puts at the cities near its own camera (measured: city 4's citizens moved to city 0
// when only the guest's ship went there); most stand, some run about (~5 m/s); 123 of 150 were within 3 m of
// a partner, the rest elsewhere, each of its own size. Citizens near a guest the host's
// game also has: bound and put where the host's are every frame (space_citizen_drive), their size by the
// fields kind `space_citizen`. Citizens at a city the host's camera never came near exist in the guest's
// game only: the host has none to bind (level of detail, not compared by the detector).
// The colony's vehicles (cVehicle, noun 0x18C6DE8, 40 on the fixture's planet on both games, ~20 m/s)
// are driven by each game's own planner: 25 of 40 were more than 15 m from any partner. The host's are
// sent (the whole planet, every 0.4 s) with their orientation; a guest binds its own of the same class
// (political id, locomotion, purpose) and draws each where the host's is every frame (StopMovement +
// Teleport, as civ.cpp moves its vehicle mirrors). `coop.fix space.citizens off` / `space.vehicles off`:
// each game keeps its own (0.7.5).
// Space citizens: most stand, some run about (~5 m/s): a MoveTo hardly moved them (500 walks in 25 s, 4-10 of 19
// still 3+ m off), a put every 0.25 s lagged 4 m behind the runners. So, like the vehicles, every frame a bound one
// is put where the host's is now (its last place moved on with its velocity)
static uint32_t g_space_cit_puts;
static bool g_space_cit_fix = true;
COOP_FIX("space.citizens", "BUG-0490", g_space_cit_fix, "space: a colony's citizens stand where the host's stand (the host's citizens near a guest on its planet)");
// BUG-1404: with snapshots every 0.5 s a runner's start, stop or turn reached the guest 0.5-1 s late (the velocity of two
// snapshots 0.5 s apart, carried on up to 1 s): a runner's copy stood 2.7-4.3 m off now and then (space_planet_citizens 4
// of 57 and 6 of 57 elsewhere, every miss a bound copy, `binds=19 own=0`), as Civ's citizens did before BUG-1227. Now
// the host sends the kind every 0.25 s to guests of 0.7.15 on (BUG-1227's fast tick; older guests every 0.5 s), the
// guest takes the velocity from snapshots over 0.15 s apart, and space_citizen_drive leads by one-way latency with a
// damped 0.50 s cap (wobj_space::citizen_target). `coop.fix space.citizen_lead off`: every 0.5 s, linear 1.0 s cap (0.7.15).
static bool g_space_cit_lead_fix = true;
COOP_FIX("space.citizen_lead", "BUG-1404", g_space_cit_lead_fix,
         "space: a guest's running colony citizens are where the host's are now (snapshots every 0.25 s, not 0.5 s)");
static void space_citizen_drive(const Item& l, const net::Vec3& hp, const net::Vec3& v, double age, uint32_t)
{
    double one_way = net::g_lead_fix ? net::g_one_way : 0.0;
    net::Vec3 want = wobj_space::citizen_target(hp, v, age, one_way, g_space_cit_lead_fix);
    if (net::dist(l.pos, want) <= 0.3f)
        return;
    game::stop(l.p);
    game::place(l.p, want, game::orientation(l.p));
    g_space_cit_puts++;
}
// BUG-1210: a host citizen with no guest citizen within the bind radius (30 m) stayed unbound, and the guest's own
// citizen of that place stood elsewhere for good (binds=18 own=1 of 19 on the fixture's planet, the same in 0.7.14.1:
// space_planet_citizens 3 of 57 elsewhere). Now such a host citizen takes the guest's nearest citizen without a
// partner within the snapshot's range: it is put at the host's place and bound (then driven every frame as the others).
// `coop.fix space.citizen_relocate off`: it stays unbound (0.7.14).
static bool g_space_cit_relocate_fix = true;
COOP_FIX("space.citizen_relocate", "BUG-1210", g_space_cit_relocate_fix,
         "space: a host's colony citizen with no guest citizen near takes the guest's nearest free one (no citizen stands elsewhere)");
static void space_citizen_place_now(void* o, const net::Vec3& hp)
{
    game::stop(o);
    game::place(o, hp, game::orientation(o));
}
static bool space_citizen_place(const Item& l, const net::Vec3& hp, uint32_t)
{
    game::LiveRef r = game::live_ref(l.p, kCitizenNoun);
    if (!r)
        return false;
    DeferredOp op{};
    op.type = DeferredOp::Type::SpaceCitizenPlace;
    op.ref = r;
    op.pos = hp;
    enqueue_op(op);
    return true;
}
static bool g_space_veh_fix = true;
COOP_FIX("space.vehicles", "BUG-0490", g_space_veh_fix, "space: a colony's vehicles drive where the host's drive (on the planet both players are on)");
constexpr uint32_t kVehicleNoun = 0x018C6DE8;
constexpr uintptr_t kVehSpatial = 0x34, kVehRot = 0x44, kVehLoco = 0xB1C, kVehPurpose = 0xB20, kVehPol = 0x30; // civ.cpp
static uint32_t g_veh_drives;

// a unit quaternion in 32 bits: the index of the largest component (2 bits), the other three (10 bits each)
static uint32_t quat_pack(const float q[4])
{
    int big = 0;
    for (int i = 1; i < 4; i++)
        if (std::fabs(q[i]) > std::fabs(q[big]))
            big = i;
    float sg = q[big] < 0 ? -1.f : 1.f;
    uint32_t v = (uint32_t)big;
    for (int i = 0, k = 0; i < 4; i++) {
        if (i == big)
            continue;
        float c = std::clamp(q[i] * sg * 1.41421356f, -1.f, 1.f); // |c| <= 1/sqrt(2) before the scale
        v |= (uint32_t)std::lround((c + 1.f) * 511.5f) << (2 + 10 * k++);
    }
    return v;
}
static void quat_unpack(uint32_t v, float q[4])
{
    int big = (int)(v & 3);
    float sum = 0;
    for (int i = 0, k = 0; i < 4; i++) {
        if (i == big)
            continue;
        float c = (float)((v >> (2 + 10 * k++)) & 1023) / 511.5f - 1.f;
        q[i] = c / 1.41421356f;
        sum += q[i] * q[i];
    }
    q[big] = std::sqrt(std::max(0.f, 1.f - sum));
}
static bool veh_take(void* v) { return !IsBadReadPtr(v, kVehPurpose + 4); }
static uint32_t veh_state(void* v) { return quat_pack(&field<float>(v, kVehRot)); }
static uint32_t veh_class(void* v)
{
    return field<uint32_t>(v, kVehPol) * 2654435761u ^ (uint32_t)field<int>(v, kVehLoco) * 40503u ^ (uint32_t)field<int>(v, kVehPurpose);
}
static void space_vehicle_collect(Items& out) { collect_noun(kVehicleNoun, out, veh_state, veh_take, veh_class); }
static bool none_behind(uint32_t, uint32_t) { return false; }
static void none_apply(const Item&, uint32_t) {}
static bool none_acted(uint32_t, uint32_t, uint32_t) { return false; }
static void none_act(const Item&, uint32_t) {}
static void space_vehicle_drive(const Item& l, const net::Vec3& hp, const net::Vec3& v, double age, uint32_t host_st)
{
    if (host_st == kGone)
        return;
    float t = (float)std::min(age, 0.5);
    net::Vec3 want{hp.x + v.x * t, hp.y + v.y * t, hp.z + v.z * t};
    float d = net::dist(l.pos, want);
    net::Vec3 p = want;
    if (d < 30.f && d > 0.01f) // glide small corrections out (civ.cpp's mirrors)
        p = {l.pos.x + (want.x - l.pos.x) * 0.5f, l.pos.y + (want.y - l.pos.y) * 0.5f, l.pos.z + (want.z - l.pos.z) * 0.5f};
    float pp[3] = {p.x, p.y, p.z}, q[4];
    quat_unpack(host_st, q);
    void* sp = (uint8_t*)l.p + kVehSpatial;
    vcall<void>(sp, 0xEC / 4);                                   // StopMovement: its planner does not pull it back
    vcall<void>(sp, 0x44 / 4, (const float*)pp, (const float*)q); // Teleport
    g_veh_drives++;
}

// ---------------------------------------------------------------- kind: node (BUG-0485)
// A commodity (spice) node (noun 0x0403DF5C) made live by the game (0xBC05F3: CreateInstance of the noun,
// then loco vt 0x40 SetScale with the placement's scale, 10 seen; return address 0xBC0641, loco vtable
// 0x14699E8) has that scale; the same node read from a planet save (a guest's shared world, any loaded
// game) has 1.0: the scale is not saved. Each player saw the node at another size. The state is the
// host's scale (float bits); a guest's node at another scale takes it (cSpatialObject::SetScale).
constexpr uint32_t kNodeNoun = 0x0403DF5C;
static uint32_t node_state(void* o)
{
    float s = game::object_scale(o);
    uint32_t u;
    memcpy(&u, &s, 4);
    return u;
}
static float node_scale(uint32_t st)
{
    float s;
    memcpy(&s, &st, 4);
    return s;
}
static bool node_ok(uint32_t st) { return st != kGone && std::isfinite(node_scale(st)) && node_scale(st) > 0.01f && node_scale(st) < 1000.f; }
static void node_collect(Items& out) { collect_noun(kNodeNoun, out, node_state); }
static bool node_behind(uint32_t local, uint32_t host)
{
    return node_ok(local) && node_ok(host) && std::fabs(node_scale(local) - node_scale(host)) > 0.01f * node_scale(host);
}
static void node_apply(const Item& l, uint32_t host)
{
    game::set_object_scale(l.p, node_scale(host));
}

static Kind g_kinds[] = {
    {.name = "fruit", .stages = kStCreature | kStTribe, .tol = 3.0f, .range = 70.f, .max = 48,
     .collect = fruit_collect, .behind = fruit_behind, .apply = fruit_apply, .acted = fruit_acted, .act = fruit_act,
     .gone_acted = true, .drop_own = true, .make = fruit_make, .place = fruit_place, .relocate = 25.f, .place_eps = 1.0f},
    {"tree", nullptr, kStCreature | kStTribe, 0.5f, 70.f, 48, tree_collect, tree_behind, tree_apply, tree_acted, tree_act, false, false},
    {"herd", nullptr, kStCreature, 1.0f, 3000.f, 48, herd_collect, herd_behind, herd_apply, herd_acted, herd_act, false, false},
    {"interactive_ornament", nullptr, kStCreature, 1.5f, 90.f, 40, orn_collect, orn_behind, orn_apply, orn_acted, orn_act, true, true},
    // the bind radius 30 m: 15 of 19 citizens were within 15 m of a partner without the fix (out/detector/20261103-final.md)
    {.name = "citizen", .stages = kStCiv, .tol = 30.f, .range = 200.f, .max = 56, .collect = citizen_collect,
     .behind = citizen_behind, .apply = citizen_apply, .acted = citizen_acted, .act = citizen_act, .gone_acted = false,
     .drop_own = false, .follow = citizen_follow, .every = 0.5, .drive = citizen_drive, .place = citizen_place, .relocate = kCitizenRelocate,
     .place_fix = &g_cit_rebind_fix, .pair_nearest = true,
     .fast_fix = &g_cit_lead_fix, .fast_every = 0.25, .fast_vel_dt = 0.15},
    {.name = "tribe_tool", .stages = kStTribe, .tol = 0.5f, .range = 3000.f, .max = 48,
     .collect = tool_collect, .behind = tool_behind, .apply = tool_apply, .acted = tool_acted, .act = tool_act,
     .gone_acted = false, .drop_own = true, .make = tool_make, .own = tool_own, .buy = tool_buy,
     .place = tool_place, .relocate = 60.f, .place_eps = 0.25f},
    // BUG-0490 (new kinds at the end: an older guest drops a kind index it does not know)
    {.name = "space_citizen", .fix = &g_space_cit_fix, .stages = kStSpace, .tol = 30.f, .range = 400.f, .max = 56,
     .collect = citizen_collect, .behind = none_behind, .apply = none_apply, .acted = none_acted, .act = none_act,
     .gone_acted = false, .drop_own = false, .every = wobj_space::kSlowEvery, .drive = space_citizen_drive,
     .place = space_citizen_place, .relocate = 400.f, .place_fix = &g_space_cit_relocate_fix, .pair_nearest = true,
     .fast_fix = &g_space_cit_lead_fix, .fast_every = wobj_space::kFastEvery, .fast_vel_dt = wobj_space::kFastVelDt}, // BUG-1404
    // the whole planet (the fixture's is ~510 m in radius): every vehicle binds to the nearest host vehicle of its class
    // (sea vehicles were 400+ m from their partner: the bind radius is the planet's size)
    {.name = "space_vehicle", .fix = &g_space_veh_fix, .stages = kStSpace, .tol = 1500.f, .range = 2500.f, .max = 44,
     .collect = space_vehicle_collect, .behind = none_behind, .apply = none_apply, .acted = none_acted, .act = none_act,
     .gone_acted = false, .drop_own = false, .every = 0.4, .classes = true, .vmax = 60.f, .drive = space_vehicle_drive},
    // BUG-0548 (0.7.9 L2): every food bundle that is no tribe's food, on the ground or carried
    {.name = "game_bundle", .stages = kStTribe | kStCiv, .tol = 3.f, .range = 160.f, .max = 30,
     .collect = bundle_collect, .behind = bundle_behind, .apply = bundle_apply, .acted = bundle_acted, .act = bundle_act,
     .gone_acted = true, .drop_own = true, .own = bundle_own, .classes = true, .aux = true, .make_aux = bundle_make, .tol_for = bundle_tol, .reclass = &g_bundle_reclass_fix,
     .reclass_stages = kStTribe},
    // BUG-0540 (0.7.9 L2b): the cities' cultural targets at the host's places
    {.name = "cultural_target", .stages = kStCiv | kStSpace, .tol = 3.f, .range = 400.f, .max = 48,
     .collect = cult_collect, .behind = none_behind, .apply = none_apply, .acted = none_acted, .act = none_act,
     .gone_acted = false, .drop_own = false, .place = cult_place, .relocate = 120.f, .place_eps = 0.5f},
    // BUG-0541 (0.7.9 L2b) / BUG-1456 (0.7.99): the cities' decorations at the host's places and model variants
    // (Space always; Civ while civ.city_ornament is on; one packet holds 56, 6 cities' sets)
    {.name = "city_ornament", .stages = kStSpace, .tol = 1.5f, .range = 2500.f, .max = 56,
     .collect = corn_collect, .behind = corn_behind, .apply = corn_apply, .acted = none_acted, .act = none_act,
     .gone_acted = false, .drop_own = true, .make = corn_make, .place = corn_place, .relocate = kCityOrnMaxRelocate, .place_eps = 0.5f,
     .extra_stages = kStCiv, .extra_stages_fix = &g_civ_corn_fix},
    // BUG-0485: the planet's spice nodes (static, the whole planet), the host's scale
    {.name = "node", .stages = kStCreature | kStTribe | kStCiv, .tol = 3.f, .range = 3000.f, .max = 48,
     .collect = node_collect, .behind = node_behind, .apply = node_apply, .acted = none_acted, .act = none_act,
     .gone_acted = false, .drop_own = false, .every = 2.0},
};
constexpr int kKinds = (int)(sizeof g_kinds / sizeof g_kinds[0]);
// a snapshot is one unreliable message: 19 bytes + 20 per object within net::Connection::kMaxSingle (1163)
constexpr int kMaxPerSnap = 56;

// ---------------------------------------------------------------- engine
constexpr uint8_t kMsgSnap = 0, kMsgAct = 1;
constexpr double kSnapInterval = 1.0, kGuestInterval = 0.25, kStale = 3.5, kReqRetry = 2.0;
constexpr int kOwnGrace = 3; // snapshots a guest's own copy is seen without a host partner before it goes

static int kind_of_name(const char* n)
{
    for (int k = 0; k < kKinds; k++)
        if (!strcmp(g_kinds[k].name, n))
            return k;
    return -1;
}
static int tool_kind() { return kind_of_name("tribe_tool"); }

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }

static uint8_t stage_bit()
{
    uint32_t m = game::mode_id();
    if (m == modes::kSpace)
        return C.space_on_planet && C.space_on_planet() ? kStSpace : 0;
    return m == modes::kCreature ? kStCreature : m == modes::kTribe ? kStTribe : m == modes::kCiv ? kStCiv : 0;
}

struct Bind {               // guest: a host object and this game's copy of it
    void* p = nullptr;      // the copy (compared with this frame's collect only, never dereferenced)
    uint32_t serial = 0;    // the copy's id in this game
    uint32_t host_st = 0;   // the host's state in the last snapshot
    uint32_t local_st = 0;  // the copy's state when last looked at
    net::Vec3 host_pos{};
    double req_at = -100;   // the last request sent for it
    double host_at = -100;  // BUG-0476: when host_pos came, the host object's velocity, the follower's state
    net::Vec3 host_vel{};
    Follow fol;
};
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
struct GuestKind {
    std::map<uint32_t, Bind> binds;                   // host id -> copy
    std::map<uint32_t, std::pair<double, int>> made;  // host id -> (last make, tries): K.make at most every 3 s, 3 times
    std::map<std::pair<void*, uint32_t>, int> own;    // copies without a host partner -> snapshots seen so
    Snap snap;
};
static GuestKind g_g[kKinds];
static uint32_t g_epoch = 0;
static double g_last_tx[16], g_last_guest = 0;
static uint32_t g_slow_tick[16]; // BUG-1227: a kind's fast ticks (Kind::fast_every)
struct Stat {
    uint32_t tx = 0, rx = 0, bound = 0, applied = 0, dropped = 0, req_tx = 0, req_rx = 0, acted = 0, missing = 0, made = 0, placed = 0, relocated = 0, reclassed = 0;
};
static Stat g_st[kKinds];

static void guest_reset()
{
    ++g_op_gen;
    g_ops.clear();
    g_orn_no_reward.clear();
    g_tool_buys.clear();
    g_tool_base.clear();
    g_tool_last_pos.clear();
    g_tool_base_done = false;
    g_tool_prev_swapped = false;
    g_tool_planner_closed_at = -100.0;
    g_cit_run.clear();
    g_cit_hold.clear();
    for (auto& g : g_g) {
        g.binds.clear();
        g.own.clear();
        g.made.clear();
        g.snap = Snap{};
    }
}

// W2 (BUG-0488): a tool of a far village was never the host's (the snapshot covered 150 m around a guest): after a
// rejoin the guest's planet lacked 8 of the host's tools (coop_realign_planet.py, lab 20261104-212408) and each
// game's far tribes kept the tools they bought themselves. The tools' snapshot covers the whole planet (the 48
// nearest a guest; the tribe fixture's planet has 10-20).
static float kind_range(int k) { return k == tool_kind() ? 3000.f : g_kinds[k].range; }

static std::set<uint32_t>* g_rec_sent = nullptr; // BUG-1227 (coop.bodyrec kinds z): the host's citizens sent to a guest
static void host_tick(double now)
{
    uint8_t sb = stage_bit();
    for (int k = 0; k < kKinds && k < 16; k++) {
        Kind& K = g_kinds[k];
        bool fast = K.fast_fix && *K.fast_fix && K.fast_every > 0;
        double every = fast ? K.fast_every : K.every > 0 ? K.every : kSnapInterval;
        if (!kind_on(K) || !kind_in_stage(K, sb) || K.max > kMaxPerSnap || now - g_last_tx[k] < every)
            continue;
        g_last_tx[k] = now;
        // BUG-1227: a guest before 0.7.15 gets every `every` s (one fast tick of n)
        bool slow_due = !fast || g_slow_tick[k]++ % std::max(1, (int)std::lround((K.every > 0 ? K.every : kSnapInterval) / K.fast_every)) == 0;
        if (g_orn_fade_fix && K.collect == orn_collect && !reward_handler())
            continue; // BUG-1261: no ornament list without the reward handler (it would be empty: every copy kGone)
        Items all;
        K.collect(all);
        for (auto& p : C.sess->players()) {
            if (p.id == 0 || (C.in_place && !C.in_place(p.id)))
                continue;
            if (!slow_due) {
                bool has = false;
                std::vector<net::FamilyRev> fam;
                if (!C.sess->peer_families(p.id, has, fam) || !has)
                    continue;
            }
            net::Vec3 c;
            if (sb == kStSpace) { // BUG-0490: a guest's ship on our planet, over the ground the objects stand on
                // (BUG-0541: an empty list is sent too, from the ship: a planet whose cities have no decorations in the
                // host's game has none in a guest's)
                if (!C.space_partner || !C.space_partner(p.id, c))
                    continue;
                float rc = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
                const net::Vec3& o = all.empty() ? c : all[0].pos;
                float ro = std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
                if (rc > 1.f && ro > 1.f && ro < rc)
                    c = {c.x * ro / rc, c.y * ro / rc, c.z * ro / rc};
            } else if (!C.player_pos || !C.player_pos(p.id, c) || (c.x == 0 && c.y == 0 && c.z == 0)) {
                // BUG-1644 (#5): in Tribe Rivals, fall back to the Guest's own rival tribe center rather than Host's village.
                bool got = false;
                if (sb == kStTribe && tribe_rivals::active()) {
                    if (void* gt = tribe_rivals::tribe_of_player(p.id))
                        got = game::object_position(gt, c) && (c.x != 0 || c.y != 0 || c.z != 0);
                }
                if (!got && !(sb == kStTribe && C.stage_center && C.stage_center(c)) && !(sb == kStCiv && C.civ_center && C.civ_center(c)))
                    continue;
            }
            std::vector<std::pair<float, const Item*>> close;
            float range = kind_range(k);
            for (auto& it : all) {
                float d = net::dist(it.pos, c);
                if (d < range)
                    close.push_back({d, &it});
            }
            std::sort(close.begin(), close.end(), [](auto& a, auto& b) { return a.first < b.first; });
            float r = range;
            if (close.size() > (size_t)K.max) { // the guest knows which area the snapshot covers
                r = close[K.max].first;
                close.resize(K.max);
            }
            net::Writer w;
            w.u8(kMsgSnap);
            w.u8((uint8_t)k);
            w.f32(c.x);
            w.f32(c.y);
            w.f32(c.z);
            w.f32(r);
            w.u8((uint8_t)close.size());
            for (auto& [d, it] : close) {
                if (g_rec_sent && !strcmp(K.name, "citizen"))
                    g_rec_sent->insert(it->id);
                w.u32(it->id);
                w.f32(it->pos.x);
                w.f32(it->pos.y);
                w.f32(it->pos.z);
                w.u32(it->st);
                if (K.classes)
                    w.u32(it->cls);
                if (K.aux) {
                    w.f32(it->aux.x);
                    w.f32(it->aux.y);
                    w.f32(it->aux.z);
                }
            }
            C.sess->send_unreliable_to(p.id, net::MSG_WOBJ, w);
            g_st[k].tx++;
        }
    }
}

static void send_act(int k, uint32_t id, const net::Vec3& pos, uint32_t now)
{
    net::Writer w;
    w.u8(kMsgAct);
    w.u8((uint8_t)k);
    w.u32(id);
    w.f32(pos.x);
    w.f32(pos.y);
    w.f32(pos.z);
    w.u32(now);
    C.sess->send_reliable_to(0, net::MSG_WOBJ, w);
    g_st[k].req_tx++;
}

// guest: bind the host's objects to this game's copies, apply the host's state, remove own copies,
// and ask the host for what a player of this game did (every kGuestInterval and on each snapshot)
static void reconcile(int k, double now, bool fresh)
{
    Kind& K = g_kinds[k];
    GuestKind& G = g_g[k];
    Items local;
    K.collect(local);
    const Snap& S = G.snap;
    float inner = S.r - K.tol; // copies here must have a host partner
    std::map<std::pair<void*, uint32_t>, Item*> by_key;
    for (auto& it : local)
        by_key[{it.p, it.id}] = &it;
    std::set<std::pair<void*, uint32_t>> used;
    // bound copies: still here? what did this game do with them?
    for (auto bi = G.binds.begin(); bi != G.binds.end();) {
        Bind& b = bi->second;
        auto f = by_key.find({b.p, b.serial});
        if (f == by_key.end()) { // gone from this game
            if (K.gone_acted && K.acted(b.local_st, kGone, b.host_st) && now - b.req_at > kReqRetry) {
                send_act(k, bi->first, b.host_pos, kGone);
                b.req_at = now;
            }
            bi = G.binds.erase(bi);
            continue;
        }
        Item& l = *f->second;
        used.insert(f->first);
        if (K.follow && b.host_at > 0)
            K.follow(l, b.host_pos, b.host_vel, now - b.host_at, b.fol, now);
        if (K.acted(b.local_st, l.st, b.host_st) && now - b.req_at > kReqRetry) {
            send_act(k, bi->first, b.host_pos, l.st);
            b.req_at = now;
        }
        b.local_st = l.st;
        ++bi;
    }
    if (!fresh)
        return;
    // the snapshot: new binds, the host's state, the host's gone objects
    bool placing = K.place && (!K.place_fix || *K.place_fix);
    std::vector<uint32_t> unbound; // host objects without a copy within tol (bound in the second pass)
    auto update = [&](uint32_t id, const Snap::Obj& ps, Bind& b) {
        b.host_st = ps.second;
        double dt = now - b.host_at;
        bool fast = K.fast_fix && *K.fast_fix;
        if (fast && b.host_at > 0 && dt <= K.fast_vel_dt) {
            // BUG-1227: two snapshots in one frame or close (a hitch): the velocity of the step before is kept
        } else if (b.host_at > 0 && dt > (fast ? K.fast_vel_dt : 0.3) && dt < 3.0) {
            net::Vec3 v{(ps.first.x - b.host_pos.x) / (float)dt, (ps.first.y - b.host_pos.y) / (float)dt,
                        (ps.first.z - b.host_pos.z) / (float)dt};
            float sp = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            b.host_vel = sp < K.vmax ? v : net::Vec3{}; // (a jump: no velocity)
        } else
            b.host_vel = {};
        b.host_pos = ps.first;
        b.host_at = now;
        auto f = by_key.find({b.p, b.serial});
        if (f == by_key.end())
            return;
        // ERL-11: while Village Planner is open or settling, do not snap player-tribe shacks back;
        // once closed, let bound shacks moved locally forward via tool_own() before update() overrides them.
        if (k == tool_kind() && (f->second->st & kToolPlayer)) {
            if (tool_planner_busy(now))
                return;
            const std::pair<void*, uint32_t> tkey{f->second->p, f->second->id};
            auto lp = g_tool_last_pos.find(tkey);
            const bool moved_locally =
                lp != g_tool_last_pos.end() && net::dist(f->second->pos, lp->second) > K.place_eps;
            if (moved_locally) {
                if (net::dist(f->second->pos, ps.first) <= K.place_eps) {
                    record_tool_last_pos(f->second->p, f->second->id, f->second->pos);
                    g_tool_buys.erase(tkey);
                } else if (K.own && K.own(*f->second, now)) {
                    return; // locally moved shack forwarding to Host: hold off snap-back
                } else {
                    g_tool_buys.erase(tkey);
                }
            } else {
                g_tool_buys.erase(tkey);
            }
        }
        if (K.behind(f->second->st, ps.second)) {
            K.apply(*f->second, ps.second);
            g_st[k].applied++;
        }
        if (placing && K.place_eps > 0 && net::dist(f->second->pos, ps.first) > K.place_eps && K.place(*f->second, ps.first, ps.second))
            g_st[k].placed++;
    };
    auto bind = [&](uint32_t id, const Item& l) -> Bind& {
        used.insert({l.p, l.id});
        if (k == tool_kind()) {
            g_tool_base.insert({l.p, l.id});
            record_tool_last_pos(l.p, l.id, l.pos);
        }
        Bind b;
        b.p = l.p;
        b.serial = l.id;
        b.local_st = l.st;
        g_st[k].bound++;
        return G.binds.emplace(id, b).first->second;
    };
    bool nearest = K.pair_nearest && (!K.place_fix || *K.place_fix);
    std::vector<uint32_t> newids; // (nearest) host objects without a bind, bound after the loop
    for (auto& [id, ps] : S.objs) {
        auto bi = G.binds.find(id);
        if (bi == G.binds.end() && nearest) {
            newids.push_back(id);
            continue;
        }
        if (bi == G.binds.end()) {
            Item* best = nullptr;
            float bd = K.tol_for ? K.tol_for(ps.cls) : K.tol;
            for (auto& l : local) {
                float d = net::dist(l.pos, ps.first);
                if (d < bd && !used.count({l.p, l.id}) && (!K.classes || l.cls == ps.cls)) {
                    bd = d;
                    best = &l;
                }
            }
            if (!best) {
                unbound.push_back(id);
                continue;
            }
            update(id, ps, bind(id, *best));
            continue;
        }
        if (K.classes && K.reclass && *K.reclass && (K.reclass_stages & stage_bit())) { // BUG-0661: the host's object changed its class
            auto f = by_key.find({bi->second.p, bi->second.serial});
            if (f != by_key.end() && f->second->cls != ps.cls) {
                used.insert({f->second->p, f->second->id}); // (not dropped again as an own copy below)
                if (K.behind(f->second->st, kGone))
                    K.apply(*f->second, kGone);
                g_st[k].reclassed++;
                G.binds.erase(bi);
                unbound.push_back(id);
                continue;
            }
        }
        update(id, ps, bi->second);
    }
    if (!newids.empty()) { // BUG-1221: nearest pairs first over every new bind of this snapshot
        struct Cand {
            float d;
            uint32_t id;
            Item* l;
        };
        std::vector<Cand> cand;
        for (uint32_t id : newids) {
            const Snap::Obj& ps = S.objs.at(id);
            float tol = K.tol_for ? K.tol_for(ps.cls) : K.tol;
            for (auto& l : local) {
                float d = net::dist(l.pos, ps.first);
                if (d < tol && !used.count({l.p, l.id}) && (!K.classes || l.cls == ps.cls))
                    cand.push_back({d, id, &l});
            }
        }
        std::stable_sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
        std::set<uint32_t> done;
        for (auto& c : cand) {
            if (done.count(c.id) || used.count({c.l->p, c.l->id}))
                continue;
            done.insert(c.id);
            update(c.id, S.objs.at(c.id), bind(c.id, *c.l));
        }
        for (uint32_t id : newids)
            if (!done.count(id))
                unbound.push_back(id);
        // and the relocation by nearest pairs too: a host object still without a copy takes the nearest free one
        // within `relocate` (the loop below then has none left to take for it)
        cand.clear();
        if (placing && K.relocate > 0)
            for (uint32_t id : unbound) {
                const Snap::Obj& ps = S.objs.at(id);
                for (auto& l : local) {
                    float d = net::dist(l.pos, ps.first);
                    if (d < K.relocate && !used.count({l.p, l.id}) && (!K.classes || l.cls == ps.cls))
                        cand.push_back({d, id, &l});
                }
            }
        std::stable_sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
        std::set<uint32_t> moved;
        for (auto& c : cand) {
            if (moved.count(c.id) || used.count({c.l->p, c.l->id}))
                continue;
            const Snap::Obj& ps = S.objs.at(c.id);
            if (!K.place(*c.l, ps.first, ps.second))
                continue;
            moved.insert(c.id);
            g_st[k].relocated++;
            update(c.id, ps, bind(c.id, *c.l));
        }
        if (!moved.empty())
            unbound.erase(std::remove_if(unbound.begin(), unbound.end(), [&](uint32_t id) { return moved.count(id) > 0; }),
                          unbound.end());
    }
    for (uint32_t id : unbound) {
        const Snap::Obj& ps = S.objs.at(id);
        if (placing && K.relocate > 0) { // this game's own copy elsewhere: put at the host's place
            Item* best = nullptr;
            float bd = K.relocate;
            for (auto& l : local) {
                float d = net::dist(l.pos, ps.first);
                if (d < bd && !used.count({l.p, l.id}) && (!K.classes || l.cls == ps.cls)) {
                    bd = d;
                    best = &l;
                }
            }
            if (best && K.place(*best, ps.first, ps.second)) {
                g_st[k].relocated++;
                update(id, ps, bind(id, *best));
                continue;
            }
        }
        g_st[k].missing++;
        auto& m = G.made[id];
        if ((K.make || K.make_aux) && m.second < 3 && now - m.first > 3.0) {
            int r = K.make_aux ? K.make_aux(ps.first, ps.second, ps.cls, ps.aux) : K.make(ps.first, ps.second);
            if (r >= 0) {
                m.first = now;
                m.second++;
            }
            if (r > 0)
                g_st[k].made++; // bound at the next snapshot (this frame's list is older)
        }
    }
    for (auto bi = G.binds.begin(); bi != G.binds.end();) {
        auto f = by_key.find({bi->second.p, bi->second.serial});
        if (S.objs.count(bi->first) || f == by_key.end()) {
            ++bi;
            continue;
        }
        if (net::dist(f->second->pos, S.c) < inner) { // the host's game no longer has it
            if (K.behind(f->second->st, kGone)) {
                K.apply(*f->second, kGone);
                g_st[k].applied++;
            }
        }
        bi = G.binds.erase(bi); // (or out of the area)
    }
    std::map<std::pair<void*, uint32_t>, int> own;
    for (auto& l : local) {
        std::pair<void*, uint32_t> key{l.p, l.id};
        if (used.count(key) || net::dist(l.pos, S.c) >= inner)
            continue;
        int n = 1;
        auto o = G.own.find(key);
        if (o != G.own.end())
            n = o->second + 1;
        if (K.own && K.own(l, now)) {
            own[key] = n;
            continue;
        }
        if (K.drop_own && n >= kOwnGrace && K.behind(l.st, kGone)) {
            K.apply(l, kGone);
            g_st[k].dropped++;
            continue;
        }
        own[key] = n;
    }
    G.own.swap(own);
}

// BUG-0490: guest, every frame: the bound copies of a kind with `drive` are drawn where the host's objects are
// (this frame's list only: a copy the game freed is not in it)
static void drive_frame(double now, uint8_t sb, bool away)
{
    static double last = 0;
    g_drive_dt = last > 0 ? now - last : 0;
    last = now;
    for (int k = 0; k < kKinds; k++) {
        Kind& K = g_kinds[k];
        GuestKind& G = g_g[k];
        if (!K.drive || !kind_on(K) || !kind_in_stage(K, sb) || away || G.binds.empty() || now - G.snap.at > kStale)
            continue;
        Items local;
        K.collect(local);
        std::map<std::pair<void*, uint32_t>, const Item*> by_key;
        for (auto& it : local)
            by_key[{it.p, it.id}] = &it;
        for (auto& [id, b] : G.binds) {
            auto f = by_key.find({b.p, b.serial});
            if (f != by_key.end() && b.host_at > 0)
                K.drive(*f->second, b.host_pos, b.host_vel, now - b.host_at, b.host_st);
        }
    }
}

static uint32_t g_orn_epoch = 0; // BUG-1261: the world epoch the trust was last reset for
static void guest_tick(double now)
{
    if (g_epoch != game::world_epoch()) {
        guest_reset();
        g_epoch = game::world_epoch();
    }
    drive_frame(now, stage_bit(), C.host_away && C.host_away());
    { // BUG-1261: when the host's ornament list can be trusted
        g_orn_now = now;
        if ((C.host_away && C.host_away()) || !(stage_bit() & kStCreature) || g_orn_epoch != g_epoch) {
            g_orn_unsettled_at = now;
            g_orn_epoch = g_epoch;
        }
        bool has = false;
        std::vector<net::FamilyRev> f;
        g_orn_host_new = C.sess && C.sess->host_families(has, f) &&
                         net::compat::has_minor(f, has, (uint8_t)net::Family::creature, 1, wobj_orn::kFadeMinor);
    }
    if (now - g_last_guest < kGuestInterval)
        return;
    g_last_guest = now;
    uint8_t sb = stage_bit();
    bool away = C.host_away && C.host_away();
    if (away) {
        // Keep pending guest tool-buy timers paused while host is away (e.g. editing >20 s) so tool racks are not deleted on return.
        for (auto& [k, b] : g_tool_buys)
            b.first = now;
    }
    for (int k = 0; k < kKinds; k++) {
        GuestKind& G = g_g[k];
        if (!kind_on(g_kinds[k]) || !kind_in_stage(g_kinds[k], sb) || away || now - G.snap.at > kStale) {
            G.binds.clear();
            G.own.clear();
            continue;
        }
        reconcile(k, now, false);
    }
}

static void on_snap(net::Reader& r, double now)
{
    uint8_t k = r.u8();
    net::Vec3 c{r.f32(), r.f32(), r.f32()};
    float rad = r.f32();
    uint8_t n = r.u8();
    if (!r.ok() || k >= kKinds || n > g_kinds[k].max ||
        !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) ||
        !std::isfinite(rad) || rad < 0 || rad > 5000.f) // (Space vehicles: the whole planet, 2500 m)
        return;
    Snap s;
    s.c = c;
    s.r = rad;
    s.at = now;
    for (int i = 0; i < n; i++) {
        uint32_t id = r.u32();
        net::Vec3 p{r.f32(), r.f32(), r.f32()};
        uint32_t st = r.u32();
        uint32_t cls = k < kKinds && g_kinds[k].classes ? r.u32() : 0;
        net::Vec3 aux{};
        if (k < kKinds && g_kinds[k].aux)
            aux = {r.f32(), r.f32(), r.f32()};
        if (!r.ok())
            return;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || p.x * p.x + p.y * p.y + p.z * p.z > 1e8f)
            continue;
        if (k < kKinds && g_kinds[k].aux && (!std::isfinite(aux.x) || !std::isfinite(aux.y) || !std::isfinite(aux.z)))
            continue;
        s.objs[id] = {p, st, cls, aux};
    }
    Kind& K = g_kinds[k];
    if (!kind_on(K) || !kind_in_stage(K, stage_bit()) || (C.host_away && C.host_away()) || g_epoch != game::world_epoch())
        return;
    g_st[k].rx++;
    g_g[k].snap = std::move(s);
    reconcile(k, now, true);
}

static void on_act(uint8_t from, net::Reader& r)
{
    uint8_t k = r.u8();
    uint32_t id = r.u32();
    net::Vec3 p{r.f32(), r.f32(), r.f32()};
    uint32_t now = r.u32();
    if (!r.ok() || k >= kKinds || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
        return;
    Kind& K = g_kinds[k];
    const uint8_t sb = stage_bit();
    // BUG-1750: require sender to be in the host's world for BOTH existing-object actions and K.buy
    if (!kind_on(K) || !kind_in_stage(K, sb) || own_world::peer_elsewhere(from) ||
        (C.in_place && !C.in_place(from)))
        return;
    g_st[k].req_rx++;
    Items all;
    K.collect(all);
    const Item* hit = nullptr;
    for (auto& it : all)
        if (it.id == id && net::dist(it.pos, p) < K.tol * 4 + 5.f)
            hit = &it;
    if (!hit) {
        if (id == 0 && K.buy)
            K.buy(from, p, now); // a guest made one this game has not (BUG-0524)
        return; // gone already (eaten here too, or out of the game)
    }
    if (k == tool_kind()) {
        // Verify tool ownership before allowing rotation via MSG_WOBJ act (never trust packet kToolPlayer bit).
        if (now == kGone || tool_yaw_delta(hit->st, now) <= 8)
            return;
        if (tribe_rivals::active()) {
            void* own_t = tribe_rivals::tribe_of_player(from);
            if (!own_t || !skg::readable(hit->p, 0x1FC) || field<void*>(hit->p, 0x1F8) != own_t)
                return;
        } else {
            if (!(hit->st & kToolPlayer) || !tribe::can_modify_together_tool(from, hit->p, true))
                return;
        }
        K.act(*hit, now);
        g_st[k].acted++;
        H->log(M, SK_INFO, "wobj: player %u rotated %s %u: done here too", from, K.name, id);
        return;
    }
    const bool is_bundle = (K.collect == bundle_collect);
    const bool is_pickup = is_bundle || (K.collect == fruit_collect) || (K.collect == tree_collect) ||
                           (K.collect == orn_collect);
    if (is_pickup) {
        if (sb == kStCreature) {
            net::Vec3 ppos{};
            const float max_d = creature_rivals::active() ? 45.f : (K.range + 5.f);
            if (!C.player_pos || !C.player_pos(from, ppos) || net::dist(ppos, hit->pos) > max_d)
                return;
        } else if (sb == kStTribe) {
            if (!tribe::has_living_member_near(from, hit->pos, 60.f))
                return;
            if (is_bundle && tribe_rivals::active()) {
                if (hit->cls & kBundleCarried)
                    return;
                // Prevent rivals from taking/destroying ground food bundles inside another player's village
                // radius (< 35 m) unless actively raiding at war with a living villager right there.
                for (uint8_t other = 0; other < rivals::kMaxPlayers; other++) {
                    if (other == from)
                        continue;
                    void* rt = tribe_rivals::tribe_of_player(other);
                    net::Vec3 rtp{};
                    if (rt && game::object_position(rt, rtp) && net::dist(hit->pos, rtp) < 35.f) {
                        if (!rivals::at_war(from, other) || !tribe::has_living_member_near(from, hit->pos, 18.f))
                            return;
                    }
                }
            }
        }
    }
    if (K.acted(hit->st, now, hit->st) || K.behind(hit->st, now)) {
        K.act(*hit, now);
        g_st[k].acted++;
        H->log(M, SK_INFO, "wobj: player %u took %s %u: done here too", from, K.name, id);
    }
}

void tick(double now)
{
    if (!C.sess)
        return;
    if (is_host()) {
        if (stage_bit())
            host_tick(now);
    } else if (is_guest())
        guest_tick(now);
}

// BUG-1227 (tests, `coop.bodyrec start kinds z`): the Civ city citizens as this game has them now, keyed by the host's
// id so tools/tests/body_trail.py lines a guest's copy up with the host's citizen at the same moment: the host its own
// (z<serial>), a guest its bound copies (z<the host citizen's serial>); y<id>: a guest's walk goal (diag)
void for_each_body(void (*row)(const char* key, const net::Vec3& p, void* u), void* u, bool goals, bool anims)
{
    // a<id> (anims): the citizen's current animation id as (low 16 bits, high 16 bits, 1)
    auto anim_row = [&](const char* key, void* c) {
        uint32_t anim = 0;
        if (!game::drawn_state(c, nullptr, &anim))
            return;
        char k2[16];
        snprintf(k2, sizeof k2, "a%s", key + 1);
        row(k2, net::Vec3{(float)(anim & 0xFFFF), (float)(anim >> 16), 1.f}, u);
    };
    int k = kind_of_name("citizen");
    if (k < 0 || !(stage_bit() & kStCiv))
        return;
    Items local;
    citizen_collect(local);
    char key[16];
    if (is_host()) {
        static std::set<uint32_t> sent; // only the citizens a guest has copies of (a planet has ~150)
        g_rec_sent = &sent;
        for (auto& it : local) {
            if (!sent.count(it.id))
                continue;
            snprintf(key, sizeof key, "z%x", it.id & 0xFFFFFF);
            row(key, it.pos, u);
            if (anims)
                anim_row(key, it.p);
        }
        return;
    }
    if (!is_guest())
        return;
    std::map<std::pair<void*, uint32_t>, const Item*> by_key;
    for (auto& it : local)
        by_key[{it.p, it.id}] = &it;
    for (auto& [id, b] : g_g[k].binds) {
        auto f = by_key.find({b.p, b.serial});
        if (f == by_key.end())
            continue;
        snprintf(key, sizeof key, "z%x", id & 0xFFFFFF);
        row(key, f->second->pos, u);
        if (anims)
            anim_row(key, f->second->p);
        if (goals && b.fol.at > 0) {
            key[0] = 'y';
            row(key, b.fol.goal, u);
        }
    }
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_WOBJ)
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    if (kind == kMsgSnap && !is_host() && from == 0)
        on_snap(r, H->time_seconds());
    else if (kind == kMsgAct && is_host())
        on_act(from, r);
    else if (kind == 2) // the whole planet's list after transitions (realign.cpp, W2: BUG-0564)
        realign::on_planet(from, r);
}

void on_session_end() { guest_reset(); }
LIFECYCLE_HOOK("wobj.session", lifecycle::kSessionEnd, -84, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session
void on_world_change() { guest_reset(); }
// C2 (BUG-1141): a world that was open changed or closed (world_id.h; not an editor visit, decision 2)
LIFECYCLE_HOOK("wobj.world", lifecycle::kWorldChange, -84, [](const lifecycle::Ctx& c) { if (c.from_stage >= 0) on_world_change(); }, true);

std::string status()
{
    std::string s = "wobj role=";
    s += is_host() ? "host" : is_guest() ? "guest" : "none";
    s += "\n";
    char b[420];
    for (int k = 0; k < kKinds; k++) {
        const Stat& t = g_st[k];
        snprintf(b, sizeof b, "kind %s fix=%d binds=%zu own=%zu snap_n=%zu snap_r=%.0f tx=%u rx=%u bound=%u applied=%u dropped=%u missing=%u made=%u req_tx=%u req_rx=%u acted=%u placed=%u relocated=%u reclassed=%u\n",
                 g_kinds[k].name, (int)kind_on(g_kinds[k]), g_g[k].binds.size(), g_g[k].own.size(), g_g[k].snap.objs.size(), g_g[k].snap.r,
                 t.tx, t.rx, t.bound, t.applied, t.dropped, t.missing, t.made, t.req_tx, t.req_rx, t.acted, t.placed, t.relocated, t.reclassed);
        s += b;
    }
    snprintf(b, sizeof b, "fruit made drops=%u fail=%u; bundles made=%u carried=%u removed=%u left_alone=%u; city decorations sets=%u removed=%u models=%u; "
             "ornaments faded=%u destroyed=%u gone_held=%u host_new=%d\n",
             g_fruit_made_drops, g_fruit_made_fail, g_bundles_made, g_bundles_carried, g_bundles_removed, g_bundles_left_alone, g_corn_sets, g_corn_removed, g_corn_models,
             g_orn_fades, g_orn_destroys, g_orn_gone_held, (int)g_orn_host_new);
    s += b;
    snprintf(b, sizeof b, "citizens walks=%u puts=%u far=%u relocs=%u glides=%u runs=%u run_ends=%u gestures=%u gesture_ends=%u holds=%u hold_places=%u; space citizens puts=%u; space vehicles drives=%u\n", g_cit_walks,
             g_cit_puts, g_cit_far, g_cit_relocs, g_cit_glides, g_cit_run_plays, g_cit_run_ends, g_cit_gesture_plays, g_cit_gesture_ends, g_cit_holds, g_cit_hold_places, g_space_cit_puts, g_veh_drives);
    s += b;
    if (!g_cit_run_over.empty()) { // BUG-1229 (diagnostics): what a running copy had on instead of the run, most first
        std::vector<std::pair<uint32_t, uint32_t>> v;
        for (auto& [a, n] : g_cit_run_over)
            v.push_back({n, a});
        std::sort(v.rbegin(), v.rend());
        s += "citizens run replaced:";
        for (size_t i = 0; i < v.size() && i < 8; i++) {
            snprintf(b, sizeof b, " %08X=%u", v[i].second, v[i].first);
            s += b;
        }
        s += "\n";
    }
    snprintf(b, sizeof b, "tools removed=%u buys_tx=%u buys_rx=%u buys_done=%u\n", g_tools_removed, g_tool_buys_tx,
             g_tool_buys_rx, g_tool_buys_done);
    s += b;
    return s;
}

// ---------------------------------------------------------------- tests
static int kind_of(const char* n)
{
    for (int k = 0; k < kKinds; k++)
        if (!strcmp(g_kinds[k].name, n) || !strncmp(g_kinds[k].name, n, strlen(n)))
            return k;
    return -1;
}

static int c_wobj(void*, int argc, const char* const* argv, SkOut* out)
{
    const char* a = argc > 1 ? argv[1] : "";
    void* av = game::avatar();
    net::Vec3 me{};
    if (av)
        me = game::position(av);
    else if (C.stage_center)
        C.stage_center(me);
    if (!strcmp(a, "ornmem") && argc > 2) { // ornmem <ornament>: its 0x260 bytes and its reward's 0x2C as dwords (BUG-1251)
        uint8_t* o = (uint8_t*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(o, 0x260) || game::noun_id(o) != kOrnNoun) {
            H->out_printf(out, "no such ornament\n");
            return 1;
        }
        H->out_printf(out, "obj");
        for (int i = 0; i < 0x260; i += 4)
            H->out_printf(out, " %X", field<uint32_t>(o, i));
        uint8_t* rw = orn_reward(o);
        H->out_printf(out, "\nreward");
        for (int i = 0; rw && i < 0x2C; i += 4)
            H->out_printf(out, " %X", field<uint32_t>(rw, i));
        H->out_printf(out, "\n");
        return 0;
    }
    if (!strcmp(a, "ornlist") && argc > 3) { // ornlist <ornament> <model>...: tests (BUG-1251): a model list for an ornament
        // that has none (no ornament of the fixtures has one). The list lives in a buffer of the mod that the game would
        // free with the ornament: only in a test that ends its games (kill) without leaving the stage. Index 0 = shown.
        uint8_t* o = (uint8_t*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(o, 0x260) || game::noun_id(o) != kOrnNoun || argc - 3 > 8) {
            H->out_printf(out, "no such ornament (or more than 8 models)\n");
            return 1;
        }
        static uint32_t lists[16][8 * 3]; // never freed: see above
        static int next_list = 0;
        uint32_t* l = lists[next_list++ % 16];
        int n = argc - 3;
        for (int i = 0; i < n; i++)
            l[i * 3] = strtoul(argv[3 + i], nullptr, 16), l[i * 3 + 1] = 0, l[i * 3 + 2] = 0;
        field<uint32_t*>(o, 0x24C) = l;
        field<uint32_t*>(o, 0x250) = l + n * 3;
        field<int>(o, 0x248) = 0;
        H->out_printf(out, "model list of %d, shown %d (model %08X)\n", n, field<int>(o, 0x248), field<uint32_t>(o, 0xC4));
        return 0;
    }
    if (!strcmp(a, "orns")) { // orns [r]: every interactive ornament near (BUG-1251): sort, model list, flags, reward
        float r = argc > 2 ? (float)atof(argv[2]) : 90.f;
        Items all;
        collect_noun(kOrnNoun, all, orn_state);
        std::sort(all.begin(), all.end(), [&](const Item& x, const Item& y) { return net::dist(x.pos, me) < net::dist(y.pos, me); });
        for (auto& it : all) {
            float d = net::dist(it.pos, me);
            if (d > r)
                break;
            uint8_t* o = (uint8_t*)it.p;
            int idx = field<int>(o, 0x248), n = (int)((field<uintptr_t>(o, 0x250) - field<uintptr_t>(o, 0x24C)) / 12);
            uint8_t* rw = orn_reward(o);
            H->out_printf(out, "orn %p id=%u pos=(%.2f %.2f %.2f) dist=%.1f sort=%d model=%d/%d a3=%d a4=%d reward=%p used=%d key=%08X fade=%X/%d/%d\n",
                          it.p, it.id, it.pos.x, it.pos.y, it.pos.z, d, field<int>(o, 0x110), idx, n, field<uint8_t>(o, 0xA3),
                          field<uint8_t>(o, 0xA4), (void*)rw, rw ? (int)field<uint8_t>(rw, 0x24) : -1, field<uint32_t>(o, 0xC4),
                          field<uint32_t>(o, 0x238), field<int>(o, 0x240), field<int>(o, 0x244)); // (BUG-1261: +0x238 flags, delay, fade ms)
        }
        return 0;
    }
    if (!strcmp(a, "list") && argc > 2) { // list <kind> [r] [x y z]: this game's objects of a kind
        int k = kind_of(argv[2]);
        if (k < 0) {
            H->out_printf(out, "no such kind\n");
            return 1;
        }
        float r = argc > 3 ? (float)atof(argv[3]) : 40.f;
        if (argc > 6)
            me = {(float)atof(argv[4]), (float)atof(argv[5]), (float)atof(argv[6])};
        Items all;
        g_kinds[k].collect(all);
        std::sort(all.begin(), all.end(), [&](const Item& x, const Item& y) { return net::dist(x.pos, me) < net::dist(y.pos, me); });
        int n = 0;
        for (auto& it : all) {
            float d = net::dist(it.pos, me);
            if (d > r || n >= 200)
                break;
            uint32_t host = 0;
            for (auto& [id, b] : g_g[k].binds)
                if (b.p == it.p && b.serial == it.id)
                    host = id;
            // BUG-1227 (tests): a creature's walk gait and animation (game::gait_state, drawn_state; -1 / 0: none)
            int gait = -1, gait2 = 0, mv = 0, ss = 0;
            uint32_t anim = 0;
            bool creature = k == kind_of_name("citizen") || k == kind_of_name("space_citizen");
            if (creature) {
                game::gait_state(it.p, &gait, &gait2, &mv, &ss);
                game::drawn_state(it.p, nullptr, &anim);
            }
            H->out_printf(out, "%s %p id=%u pos=(%.2f %.2f %.2f) st=%X dist=%.1f bound_to=%u cls=%X gait=%d anim=%08X\n", g_kinds[k].name, it.p,
                          it.id, it.pos.x, it.pos.y, it.pos.z, it.st, d, host, it.cls, gait, anim);
            n++;
        }
        H->out_printf(out, "end n=%d\n", n);
        return 0;
    }
    if (!strcmp(a, "loose") && argc > 4) { // loose <kind> <n> <m>: tests (BUG-1221): this guest drops the binds of its n
        // bound copies nearest the snapshot's centre and puts each m metres farther out (along the ground, away from the
        // centre): what a load leaves (the guest's free citizen 35-76 m from the host's unbound one)
        int k = kind_of(argv[2]);
        if (k < 0 || !g_kinds[k].follow) {
            H->out_printf(out, "no such moving kind\n");
            return 1;
        }
        GuestKind& G = g_g[k];
        int n = atoi(argv[3]);
        float m = (float)atof(argv[4]);
        Items all;
        g_kinds[k].collect(all);
        std::vector<std::pair<float, uint32_t>> byc; // (distance to the centre, host id)
        for (auto& [id, b] : G.binds)
            for (auto& it : all)
                if (it.p == b.p && it.id == b.serial)
                    byc.push_back({net::dist(it.pos, G.snap.c), id});
        std::sort(byc.begin(), byc.end());
        int done = 0;
        for (auto& [d, id] : byc) {
            if (done >= n)
                break;
            Bind b = G.binds[id];
            const Item* it = nullptr;
            for (auto& x : all)
                if (x.p == b.p && x.id == b.serial)
                    it = &x;
            if (!it)
                continue;
            net::Vec3 p = it->pos, c = G.snap.c;
            float rp = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
            net::Vec3 up{p.x / rp, p.y / rp, p.z / rp}, v{p.x - c.x, p.y - c.y, p.z - c.z};
            float dot = v.x * up.x + v.y * up.y + v.z * up.z;
            v = {v.x - dot * up.x, v.y - dot * up.y, v.z - dot * up.z};
            float lv = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            if (lv < 1.f) { // at the centre: any direction along the ground
                v = {up.y, -up.x, 0};
                lv = std::sqrt(v.x * v.x + v.y * v.y) + 1e-6f;
            }
            net::Vec3 q{p.x + v.x / lv * m, p.y + v.y / lv * m, p.z + v.z / lv * m};
            float rq = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
            q = {q.x * rp / rq, q.y * rp / rq, q.z * rp / rq}; // the same height over the planet's centre
            game::stop(b.p);
            game::place(b.p, q, game::orientation(b.p));
            G.binds.erase(id);
            H->out_printf(out, "loose %p (bound to %u) from (%.1f %.1f %.1f) to (%.1f %.1f %.1f)\n", b.p, id, p.x, p.y, p.z, q.x, q.y, q.z);
            done++;
        }
        H->out_printf(out, "loose n=%d\n", done);
        return 0;
    }
    if (!strcmp(a, "raw") && argc > 2) { // raw <noun hex> [r] [n bytes]: every object of a noun near the player with its first bytes
        uint32_t noun = strtoul(argv[2], nullptr, 16);
        float r = argc > 3 ? (float)atof(argv[3]) : 100.f;
        int nb = argc > 4 ? atoi(argv[4]) : 0x140;
        Items all;
        collect_noun(noun, all, [](void*) { return 0u; });
        for (auto& it : all) {
            float d = net::dist(it.pos, me);
            if (d > r)
                continue;
            H->out_printf(out, "obj %p ser=%u pos=(%.2f %.2f %.2f) dist=%.1f\n", it.p, it.id, it.pos.x, it.pos.y, it.pos.z, d);
            for (int o = 0; o + 16 <= nb && !IsBadReadPtr((uint8_t*)it.p + o, 16); o += 16) {
                const uint32_t* w = (const uint32_t*)((uint8_t*)it.p + o);
                H->out_printf(out, "  +%03X %08X %08X %08X %08X\n", o, w[0], w[1], w[2], w[3]);
            }
        }
        H->out_printf(out, "end\n");
        return 0;
    }
    if (!strcmp(a, "move") && argc > 5) { // move <obj> x y z: this game's object put elsewhere (tests: a fruit that rolled its own way)
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        net::Vec3 p{(float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5])};
        bool ok = game::listed(o) && game::set_object_position(o, p);
        net::Vec3 now{};
        game::object_position(o, now);
        H->out_printf(out, "%s pos=(%.2f %.2f %.2f)\n", ok ? "moved" : "not moved", now.x, now.y, now.z);
        return ok ? 0 : 1;
    }
    if (!strcmp(a, "mask") && argc > 3) { // mask <tree> <hex>: this game's fruit left on a tree (tests: a slot that fell here before)
        void* t = (void*)strtoul(argv[2], nullptr, 16);
        if (!is_tree(t)) {
            H->out_printf(out, "no such tree\n");
            return 1;
        }
        uint32_t before = field<uint32_t>(t, 0x48);
        field<uint32_t>(t, 0x48) = strtoul(argv[3], nullptr, 16);
        H->out_printf(out, "mask %X -> %X\n", before, field<uint32_t>(t, 0x48));
        return 0;
    }
    if (!strcmp(a, "bundle") && argc > 2) { // tests (BUG-0548): ground x y z amt | carry <creature> amt | take <bundle>
        void* b = nullptr;
        if (!strcmp(argv[2], "ground") && argc > 6 && container_ok(ground_container()) && a_CreateBundles) {
            b = thiscall<void*>(a_CreateBundles, bundle_mgr(), (float)atof(argv[6]), ground_container(), 1);
            if (b)
                game::set_object_position(b, {(float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5])});
        } else if (!strcmp(argv[2], "carry") && argc > 4 && a_CreateBundles) {
            void* c = (void*)strtoul(argv[3], nullptr, 16);
            int cnt = 0;
            if (!IsBadReadPtr(c, 0x60) && is_creature_noun(game::noun_id(c)) && container_ok((uint8_t*)c + 0x34, &cnt) && cnt == 0)
                b = thiscall<void*>(a_CreateBundles, bundle_mgr(), (float)atof(argv[4]), (uint8_t*)c + 0x34, 1);
        } else if (!strcmp(argv[2], "take") && argc > 3) {
            b = (void*)strtoul(argv[3], nullptr, 16);
            Items all; // (only a bundle the game still lists: a delivered one is freed, BUG-0684 test)
            bundle_collect(all);
            if (std::none_of(all.begin(), all.end(), [&](const Item& it) { return it.p == b; })) {
                H->out_printf(out, "taken alive=0 (not listed)\n");
                return 0;
            }
            bundle_remove(b);
            H->out_printf(out, "taken alive=%d\n", (int)game::listed(b, kBundleNoun));
            return 0;
        }
        net::Vec3 p{};
        if (b)
            game::object_position(b, p);
        H->out_printf(out, "bundle %p pos=(%.2f %.2f %.2f) holder=%p\n", b, p.x, p.y, p.z,
                      b && !IsBadReadPtr(b, 0x138) ? field<void*>(b, 0x128) : nullptr);
        return b ? 0 : 1;
    }
    if (!strcmp(a, "ornkill") && argc > 2) { // tests (BUG-1261): ornkill <ornament>: DestroyInstance, as TierBoneCleanup's off-screen path 0xD409E3
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(o, 0x260) || !game::listed(o, kOrnNoun)) {
            H->out_printf(out, "no such ornament\n");
            return 1;
        }
        game::destroy_instance(o);
        H->out_printf(out, "destroyed\n");
        return 0;
    }
    if (!strcmp(a, "use") && argc > 2) { // use <ornament> [fade]: the avatar uses it the game's way (OrnamentUsed + 0xD3353638; BUG-1261: `fade` also the interact node Exit's FadeOut)
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        if (!av || IsBadReadPtr(o, 0x260) || game::noun_id(o) != kOrnNoun || !a_StrategyGet || !a_ExecuteAction || !a_OrnUsed) {
            H->out_printf(out, "no avatar or no such ornament\n");
            return 1;
        }
        void* st = cdecl_call<void*>(a_StrategyGet);
        int r = thiscall<int>(a_OrnUsed, o);
        field<uint8_t>(o, 0xA3) = 0;
        uint32_t msg[3] = {(uint32_t)(uintptr_t)av, (uint32_t)(uintptr_t)o, 0};
        if (st)
            thiscall<void>(a_ExecuteAction, st, kOrnMsg, (void*)msg);
        if (argc > 3 && !strcmp(argv[3], "fade") && a_OrnFadeOut)
            thiscall<void>(a_OrnFadeOut, o, 0.5f, true); // BUG-1261: as the interact node's Exit 0xD86921
        H->out_printf(out, "used (next model %d) state=%X reward=%p\n", r & 0xFF, orn_state(o), (void*)orn_reward(o)); // (a bool in al)
        return 0;
    }
    if (!strcmp(a, "eat") && argc > 2) { // eat <fruit>: eaten here (cFruit_SetState 5, as the eat node ends)
        void* o = (void*)strtoul(argv[2], nullptr, 16);
        if (IsBadReadPtr(o, 0x170) || game::noun_id(o) != kFruitNoun || !a_FruitSetState) {
            H->out_printf(out, "no such fruit\n");
            return 1;
        }
        int k = kind_of_name("fruit");
        if (argc > 3 && !strcmp(argv[3], "local") && k >= 0) // tests (BUG-0497): gone from this game only, as the flora's recycling does
            for (auto bi = g_g[k].binds.begin(); bi != g_g[k].binds.end();)
                bi = bi->second.p == o ? g_g[k].binds.erase(bi) : std::next(bi);
        fruit_eat(o);
        H->out_printf(out, "eaten state=%u\n", fruit_state(o));
        return 0;
    }
    if (!strcmp(a, "drop") && argc > 3) { // drop <tree> <slot>: a fruit falls (the flora's DropFruit)
        void* t = (void*)strtoul(argv[2], nullptr, 16);
        if (!is_tree(t) || !a_DropFruit || !a_FloraGet) {
            H->out_printf(out, "no such tree\n");
            return 1;
        }
        uint32_t before = field<uint32_t>(t, 0x48);
        tree_drop(t, 1u << atoi(argv[3]));
        H->out_printf(out, "mask %X -> %X\n", before, field<uint32_t>(t, 0x48));
        return 0;
    }
    H->out_printf(out, "%s", status().c_str());
    return 0;
}

// ---------------------------------------------------------------- fields kind civ_citizen (BUG-0475's Civ half)
// The fields engine's ids are u16: a citizen's id is the low half of the host's object serial (a second
// citizen with the same low half is left out on the host: rare, 1 in ~65000 per pair)
static int citizen_kind() { return kind_of_name("citizen"); }
static const fields::Field kCitizenFields[] = {fields::kScale};
static void citizen_each(void (*cb)(uint16_t, void*, void*), void* u)
{
    Items all;
    citizen_collect(all);
    std::set<uint16_t> seen;
    for (auto& it : all)
        if (seen.insert((uint16_t)(it.id & 0xFFFF)).second)
            cb((uint16_t)(it.id & 0xFFFF), it.p, u);
}
// guest: the bound copy of the host's citizen `id`, only when it is still a live citizen of this frame's list
static uint64_t g_cit_live_frame = ~0ull;
static std::set<void*> g_cit_live;
static void* citizen_mirror(uint16_t id)
{
    int k = citizen_kind();
    if (k < 0 || !kind_on(g_kinds[k]))
        return nullptr;
    for (auto& [hid, b] : g_g[k].binds) {
        if ((uint16_t)(hid & 0xFFFF) != id)
            continue;
        if (H->frame_index() != g_cit_live_frame) {
            g_cit_live_frame = H->frame_index();
            g_cit_live.clear();
            Items all;
            citizen_collect(all);
            for (auto& it : all)
                g_cit_live.insert(it.p);
        }
        return g_cit_live.count(b.p) && game::object_serial(b.p) == b.serial ? b.p : nullptr;
    }
    return nullptr;
}

// ---------------------------------------------------------------- fields kinds space_citizen / space_vehicle (BUG-0490)
// The same shape as civ_citizen: ids are the low half of the host's serial, the guest's mirror is its bound copy.
static bool g_space_scale_fix = true;
COOP_FIX("space.planet_scale", "BUG-0490", g_space_scale_fix, "space: a guest's bound colony citizen or vehicle gets the host's size");
struct LiveSet {
    uint64_t frame = ~0ull;
    std::set<void*> live;
};
static void* bound_mirror(const char* kind, uint16_t id, LiveSet& ls)
{
    int k = kind_of_name(kind);
    if (k < 0 || !kind_on(g_kinds[k]))
        return nullptr;
    for (auto& [hid, b] : g_g[k].binds) {
        if ((uint16_t)(hid & 0xFFFF) != id)
            continue;
        if (H->frame_index() != ls.frame) {
            ls.frame = H->frame_index();
            ls.live.clear();
            Items all;
            g_kinds[k].collect(all);
            for (auto& it : all)
                ls.live.insert(it.p);
        }
        return ls.live.count(b.p) && game::object_serial(b.p) == b.serial ? b.p : nullptr;
    }
    return nullptr;
}
static void each_of(void (*collect)(Items&), void (*cb)(uint16_t, void*, void*), void* u)
{
    Items all;
    collect(all);
    std::set<uint16_t> seen;
    for (auto& it : all)
        if (seen.insert((uint16_t)(it.id & 0xFFFF)).second)
            cb((uint16_t)(it.id & 0xFFFF), it.p, u);
}
static LiveSet g_sc_live, g_sv_live;
static void space_citizen_each(void (*cb)(uint16_t, void*, void*), void* u) { each_of(citizen_collect, cb, u); }
static void space_vehicle_each(void (*cb)(uint16_t, void*, void*), void* u) { each_of(space_vehicle_collect, cb, u); }
static void* space_citizen_mirror(uint16_t id) { return bound_mirror("space_citizen", id, g_sc_live); }
static void* space_vehicle_mirror(uint16_t id) { return bound_mirror("space_vehicle", id, g_sv_live); }
static bool space_planet_active() { return stage_bit() == kStSpace; }

void init(const SkHost* host, SkMod* mod, const Ctx& ctx)
{
    H = host;
    M = mod;
    C = ctx;
    a_FruitSetState = H->sym("SporeCoop::cFruit_SetState");
    a_FloraGet = H->sym("SporeCoop::Flora_Get");
    a_DropFruit = H->sym("SporeCoop::Flora_DropFruit");
    a_TreeRegrow = H->sym("SporeCoop::Tree_RegrowFruit");
    a_TreeVt = H->sym("Simulator::cTreeData::vftable");
    a_StrategyGet = H->sym("App::cCreatureModeStrategy::Get");
    a_ExecuteAction = H->sym("App::cCreatureModeStrategy::ExecuteAction");
    a_OrnUsed = H->sym("SporeCoop::cInteractiveOrnament_NextModel");
    a_OrnFadeOut = H->sym("SporeCoop::cInteractiveOrnament_FadeOut"); // BUG-1261
    a_RewardFind = H->sym("SporeCoop::CreatureReward_Find");
    a_RewardHandlerVt = H->sym("SporeCoop::CreatureStageRewardHandler_vftable");
    a_HerdSetExtinct = H->sym("SporeCoop::cHerd_SetExtinct");
    a_HerdSetExtinctFlag = H->sym("SporeCoop::cHerd_SetExtinction");
    a_BundleMgrGet = H->sym("Simulator::cBundleManager::Get");
    a_CreateBundles = H->sym("Simulator::cBundleManager::CreateBundles");
    a_RemoveBundles = H->sym("Simulator::cBundleManager::RemoveBundles");
    a_PlanetModelGet = H->sym("Simulator::cPlanetModel::Get");
    a_PlanetUpAt = H->sym("SporeCoop::cPlanetModel_SurfaceOrientation");
    a_CityDecorate = H->sym("SporeCoop::City_MakeDecorations");
    a_LayoutClear = H->sym("SporeCoop::Layout_ClearObject");
    a_VecErase = H->sym("SporeCoop::VectorPtr_EraseValue");
    if (!a_FruitSetState || !a_FloraGet || !a_DropFruit || !a_TreeVt || !a_OrnUsed || !a_RewardFind || !a_RewardHandlerVt || !a_HerdSetExtinct || !a_HerdSetExtinctFlag)
        for (auto& k : g_kinds) {
            k.stages = 0; // a symbol missing on this build: every game keeps its own (logged below)
            k.extra_stages = 0;
        }
    fields::add_kind({fields::K_CIV_CITIZEN, "civ_citizen", nullptr, kCitizenFields, 1, citizen_each, citizen_mirror,
                      [] { return game::mode_id() == modes::kCiv; }});
    fields::add_kind({fields::K_SPACE_CITIZEN, "space_citizen", &g_space_scale_fix, kCitizenFields, 1, space_citizen_each,
                      space_citizen_mirror, space_planet_active});
    fields::add_kind({fields::K_SPACE_VEHICLE, "space_vehicle", &g_space_scale_fix, kCitizenFields, 1, space_vehicle_each,
                      space_vehicle_mirror, space_planet_active});
    if (!a_FruitSetState || !a_DropFruit || !a_OrnUsed)
        H->log(M, SK_WARN, "wobj: symbols missing, world objects stay per game");
    H->command_add(M, "coop.wobj",
                   "coop.wobj [list <kind> [r] [x y z] | loose <kind> <n> <m> | use <ornament> [fade] | ornkill <ornament> | eat <fruit> | drop <tree> <slot>] - the host's world objects (fruit, trees, ornaments) on every game (BUG-0472, BUG-0459)",
                   c_wobj, nullptr, SK_CMD_OUTSIDE_FRAME);
}

} // namespace wobj
