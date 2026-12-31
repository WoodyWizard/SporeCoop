// Creature visual effects, shown on the partner's screen (BUG-0451,
// docs/re/creature.md#creature-effects-relay).
//
// A player's own creature makes effects the game creates for the local avatar only: mating-call
// hearts, the social abilities (sing, dance, charm, pose), attack and ability effects, eating,
// level-up, ... Every one of them is created by the game's two effect pools of cCreatureBase
// (game.cpp hooks the creators and the stop). effects.cpp sends the ones made for the local
// avatar to the partners and plays the received ones on that partner's puppet with the same game
// functions, so nothing here is a per-effect list.
//
// `coop.fix creature.effects_relay off`: the old behaviour (nothing sent or played).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#ifndef EFFECTS_PORTABLE_ONLY
#include "net/session.h"
#include "sporekit.h"
#endif

namespace effects {

// Portable callback queue types shared by effects.cpp and native unit tests (BUG-2207).
struct LocalFxEvent {
    uint32_t id = 0;
    uint32_t key = 0;
    uint8_t pool = 0;
    bool stop = false;
    uint32_t extra = 0;
};

struct CreatureRef {
    void* p = nullptr;
    uint32_t serial = 0;
    uint32_t noun = 0;
};

struct Pending {
    CreatureRef creature_ref{};
    LocalFxEvent ev{};
    bool world = false;
    bool fx_ref = false; // true when on_world_effect AddRef'd `fx` across OnIdle()
    uint32_t id = 0;
    void* fx = nullptr;
    bool hit = false;          // BUG-0603: an attack's per-target hit impact at `pos`
    bool in_cinematic = false; // BUG-2026: pool-5 effect created while world::cinematic_playing()
    float pos[3] = {0.f, 0.f, 0.f};
};

inline uint8_t stop_pool_ns(uint8_t pool) { return pool == 3u ? 3u : 0u; }

// BUG-2257 (W3-05): Parameterized Swarm text effects that receive runtime text via
// IVisualEffect::vt[0x4C](8, cEffectText*). When relayed without parameter 8, Swarm
// renders its default placeholder string ("1234") over partner puppets.
// Full SporeApp.exe .text scan of cEffectText (0x0057A6D0 / vtable 0x013F5864).
inline bool text_param_effect(uint32_t id)
{
    switch (id) {
    case 0xD7BE955Cu: // Creature DNA gain ("+N")
    case 0xDBF1AE1Fu: // Tribe food "+N" / Civ Sporebucks "+N"
    case 0xD2BF5747u: // Tribe food "-N"
    case 0xB2B0AE6Au: // Space planet floating text
    case 0x92D2D44Fu: // Space system floating text
    case 0x3E43E2D6u: // Space galaxy floating text
    case 0x5D707C59u: // Cell DNA "+N"
    case 0x1BA66B3Du: // Cell DNA "-N"
    case 0xA0B518B8u: // Editor currency "+N"
        return true;
    default:
        return false;
    }
}

struct SentKey {
    uint32_t key = 0;
    uint8_t pool = 0; // 0 = pools 1/2, 3 = pool 3 attached effect (BUG-1846)
    uint64_t seq = 0;
};

// BUG-2205: Bounded avatar sent-key table that guarantees stop capacity before any keyed start
// is relayed: evicts the oldest tracked key with an explicit STOP when full, keeps pool 0 and
// pool 3 namespaces independent, and retires old keys on avatar replacement.
struct SentKeyTable {
    static constexpr size_t kCap = 64;

    SentKey entries[kCap]{};
    size_t n = 0;
    uint64_t seq = 0;
    CreatureRef avatar{};

    void clear()
    {
        n = 0;
        avatar = {};
    }

    bool contains(uint32_t key, uint8_t pool) const
    {
        const uint8_t sp = stop_pool_ns(pool);
        for (size_t i = 0; i < n; ++i)
            if (entries[i].key == key && entries[i].pool == sp)
                return true;
        return false;
    }

    bool take(uint32_t key, uint8_t pool)
    {
        const uint8_t sp = stop_pool_ns(pool);
        for (size_t i = 0; i < n; ++i) {
            if (entries[i].key == key && entries[i].pool == sp) {
                entries[i] = entries[--n];
                return true;
            }
        }
        return false;
    }

    template <class EmitStopFn>
    size_t sync_avatar(void* cur_av, uint32_t cur_serial, bool prev_alive, EmitStopFn&& emit_stop)
    {
        if (avatar.p == cur_av && avatar.serial == cur_serial)
            return 0;
        if (!cur_av && avatar.p && prev_alive)
            return 0;
        size_t retired = 0;
        if (avatar.p && n > 0) {
            while (n > 0) {
                size_t old = 0;
                for (size_t i = 1; i < n; ++i)
                    if (entries[i].seq < entries[old].seq)
                        old = i;
                const SentKey gone = entries[old];
                entries[old] = entries[--n];
                emit_stop(gone.key, gone.pool);
                retired++;
            }
        }
        avatar = {cur_av, cur_serial, 0u};
        return retired;
    }

    template <class EmitStopFn>
    bool track_start(uint32_t key, uint8_t pool, EmitStopFn&& emit_stop)
    {
        const uint8_t sp = stop_pool_ns(pool);
        for (size_t i = 0; i < n; ++i) {
            if (entries[i].key == key && entries[i].pool == sp) {
                entries[i].seq = ++seq;
                return false;
            }
        }
        bool evicted = false;
        if (n >= kCap) {
            size_t old = 0;
            for (size_t i = 1; i < n; ++i)
                if (entries[i].seq < entries[old].seq)
                    old = i;
            const SentKey gone = entries[old];
            entries[old] = entries[--n];
            emit_stop(gone.key, gone.pool);
            evicted = true;
        }
        entries[n++] = {key, sp, ++seq};
        return evicted;
    }
};

// BUG-2207: Fixed-capacity callback queue with zero dynamic allocation.
// Keyed stops admit into a dedicated bounded table coalesced by (creature_ref.p, creature_ref.serial, pool_ns, key)
// so hit/world bursts cannot discard stops; non-local hits/world refs are capped at kNonLocalCap out of kRingSlots
// so local starts keep reserved headroom; monotonic seq preserves exact causal order across stop and restart.
struct PendingQueue {
    static constexpr size_t kRingSlots = 512; // power of two; usable = 511
    static constexpr size_t kNonLocalCap = 255;
    static constexpr size_t kStopCap = 256;

    struct Slot {
        uint64_t seq = 0;
        Pending p{};
    };

    Slot ring_[kRingSlots]{};
    uint32_t ring_h_ = 0;
    uint32_t ring_t_ = 0;
    uint32_t ring_n_ = 0;
    uint32_t non_local_n_ = 0;
    Slot stops_[kStopCap]{};
    uint32_t stop_n_ = 0;
    uint64_t seq_ = 0;
    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    std::atomic<uint32_t> qdropped{0};
    std::atomic<uint32_t> stop_coalesced{0};

    static bool is_keyed_stop(const Pending& p) { return !p.hit && !p.world && p.ev.stop && p.ev.key != 0; }

    bool push(const Pending& p)
    {
        if (!p.hit && !p.world && p.ev.stop && p.ev.key == 0)
            return true;

        while (lock_.test_and_set(std::memory_order_acquire)) {
        }
        bool ok = false;
        if (is_keyed_stop(p)) {
            const uint8_t ns = stop_pool_ns(p.ev.pool);
            uint32_t found = stop_n_;
            for (uint32_t i = 0; i < stop_n_; ++i) {
                const Pending& cur = stops_[i].p;
                if (cur.creature_ref.p == p.creature_ref.p && cur.creature_ref.serial == p.creature_ref.serial &&
                    stop_pool_ns(cur.ev.pool) == ns && cur.ev.key == p.ev.key) {
                    found = i;
                    break;
                }
            }
            const uint64_t s = ++seq_;
            if (found < stop_n_) {
                for (uint32_t i = found; i + 1 < stop_n_; ++i)
                    stops_[i] = stops_[i + 1];
                stops_[stop_n_ - 1] = {s, p};
                ok = true;
                stop_coalesced.fetch_add(1, std::memory_order_relaxed);
            } else if (stop_n_ < kStopCap) {
                stops_[stop_n_++] = {s, p};
                ok = true;
            }
        } else {
            const bool non_local = p.hit || p.world;
            if (ring_n_ < kRingSlots - 1 && (!non_local || non_local_n_ < kNonLocalCap)) {
                const uint64_t s = ++seq_;
                ring_[ring_h_] = {s, p};
                ring_h_ = (ring_h_ + 1) & (kRingSlots - 1);
                ring_n_++;
                if (non_local)
                    non_local_n_++;
                ok = true;
            }
        }
        lock_.clear(std::memory_order_release);
        if (!ok)
            qdropped.fetch_add(1, std::memory_order_relaxed);
        return ok;
    }

    bool pop(Pending& out)
    {
        while (lock_.test_and_set(std::memory_order_acquire)) {
        }
        bool ok = false;
        const bool has_ring = ring_n_ > 0;
        const bool has_stop = stop_n_ > 0;
        if (has_ring && (!has_stop || ring_[ring_t_].seq < stops_[0].seq)) {
            out = ring_[ring_t_].p;
            ring_t_ = (ring_t_ + 1) & (kRingSlots - 1);
            ring_n_--;
            if (out.hit || out.world)
                non_local_n_--;
            ok = true;
        } else if (has_stop) {
            out = stops_[0].p;
            for (uint32_t i = 0; i + 1 < stop_n_; ++i)
                stops_[i] = stops_[i + 1];
            stop_n_--;
            ok = true;
        }
        lock_.clear(std::memory_order_release);
        return ok;
    }

    template <class ReleaseFn>
    void clear(bool release_fx, ReleaseFn&& release_fn)
    {
        void* to_release[kNonLocalCap];
        size_t rel_n = 0;
        while (lock_.test_and_set(std::memory_order_acquire)) {
        }
        if (release_fx) {
            while (ring_n_ > 0) {
                const Pending& p = ring_[ring_t_].p;
                if (p.world && p.fx_ref && p.fx && rel_n < kNonLocalCap)
                    to_release[rel_n++] = p.fx;
                ring_t_ = (ring_t_ + 1) & (kRingSlots - 1);
                ring_n_--;
            }
        }
        ring_h_ = ring_t_ = ring_n_ = non_local_n_ = 0;
        stop_n_ = 0;
        lock_.clear(std::memory_order_release);
        for (size_t i = 0; i < rel_n; ++i)
            release_fn(to_release[i]);
    }
};

#ifndef EFFECTS_PORTABLE_ONLY

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void*(uint8_t id)> puppet_of; // the creature of player `id` on this game
    // BUG-0426 class (L1): player id's Creature puppet only while it is the live object made for it (listed, its serial,
    // this frame's world); a Cell cell, a Tribe marker, a freed or reused one: null
    std::function<void*(uint8_t id)> puppet_live;
    std::function<std::vector<std::pair<uint8_t, void*>>()> all_puppets; // every partner's puppet
    // true when a world position is on the local player's own controlled object (the avatar in
    // Creature / Cell, the tribe members in Tribe, the vehicles in Civ, the UFO in Space)
    std::function<bool(const net::Vec3&)> near_local;
    // where that object is now (the perf workload `coop.effects load` creates effects there)
    std::function<net::Vec3()> local_pos;
    // the world being played (0 = none): a change means the game freed the relayed effects
    std::function<uint32_t()> world;
    // BUG-0471: player `id` plays in this game's place right now (its state: same stage and world,
    // in the world); `anyone_here`: some partner does (an effect nobody can see is not sent)
    std::function<bool(uint8_t id)> here;
    std::function<bool()> anyone_here;
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now); // main thread: send the effects the hooks queued
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
// BUG-0824: called on the main thread for every world effect that starts here: this game's own (`from` = this player's
// id, while connected) and the relayed ones (`from` = the player who made it), with the effect id, the effect and its
// place. The game's creators can report one effect twice (seen: the same effect object in two hooks in one frame).
using WorldStartFn = void (*)(uint8_t from, uint32_t id, void* fx, const net::Vec3& pos);
void set_world_start_observer(WorldStartFn fn);
std::string watch(uint32_t id); // tests (BUG-0465): watch an effect id; its last own / received object and transform
bool cell_own_only_fix(); // BUG-1243: effects.cell_own_only (the own cell's hatch is never a partner's picture)
std::string recent(); // tests (BUG-1243): the last world effects sent / played here and their distance to the local player
std::string status(); // counters and the last sent / received effect (coop.effects, coop.status)
bool set_log(bool on);
// the frame-time workload (`coop.effects load`): `n` effects every `period_ms` at the local player,
// created through the game's effect manager like an effect of the game's own code. 0 stops it.
void set_load(uint32_t n, uint32_t period_ms, uint32_t id);
void drain_tokens(double n); // tests (BUG-1252): the rate limit's bucket n tokens in debt
void test_no_puppet(uint8_t player, bool on); // tests (BUG-1517): this game treats `player` as having no puppet here
// tests: the game's own effect pools of `key` on the local avatar and every partner's puppet:
// `game=<pointer> active=<0|1>` for each (empty when the game symbols are missing)
std::string probe(uint32_t key);
std::string map_dump(); // tests: the effect pool maps of the avatar and the puppets (their keys and effect objects)
// tests: feed a crafted MSG_EFFECT through on_message as if it came from peer `from` (spoofing and
// validation checks: the transport cannot make a guest claim another player)
void inject(uint8_t from, uint8_t player, uint8_t stop, uint8_t pool, uint32_t id, uint32_t key,
            const net::Vec3& pos, float agl = net::kNoAgl);
#endif // EFFECTS_PORTABLE_ONLY

} // namespace effects
