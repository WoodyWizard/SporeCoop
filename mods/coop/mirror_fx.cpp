// The sounds and effects a mirror's own game never makes (BUG-0600): see mirror_fx.h.
#include "adventure_logic.h"

namespace mirror_fx {

enum Space : uint8_t { S_NPC = 0, S_MEMBER = 1, S_ADV = 2 };

// A GA serial identifies the same creature on both sides. Only its Run Leader owns the effects.
static bool can_send(uint8_t space) { return space != S_ADV || adventure::fx_is_leader(); }
static bool can_apply(uint8_t space) { return space != S_ADV || !adventure::fx_is_leader(); }

// BUG-2178: Scenario NPC mirror events are owned by the elected Run Leader (Host or Guest) and relayed
// over MSG_ADVENTURE ext::K_MIRROR_FX; ordinary Creature/Tribe mirror events remain Host-only MSG_MIRROR_FX.
inline bool can_send_in_mode(bool scenario_mode, bool is_host_role)
{
    return scenario_mode ? adventure::fx_is_leader() : is_host_role;
}
inline bool can_receive_legacy_mirror_fx(uint8_t from, bool is_guest_role, uint8_t space, bool scenario_sender_ok)
{
    if (from != 0 || !is_guest_role)
        return false;
    return space != S_ADV || (can_apply(S_ADV) && scenario_sender_ok);
}
inline bool can_receive_scenario_relay(uint8_t space, bool connected_ok, bool scenario_sender_ok)
{
    return space == S_ADV && connected_ok && can_apply(S_ADV) && scenario_sender_ok;
}

} // namespace mirror_fx

#ifndef MIRROR_FX_RULES_ONLY
#include "mirror_fx.h"
#include "call_guard.h"
#define EFFECTS_PORTABLE_ONLY
#include "effects.h"
#undef EFFECTS_PORTABLE_ONLY

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "fixes.h"
#include "lifecycle.h"
#include "modes.h"
#include "npc.h"
#include "sporekit_game.hpp"
#include "tribe.h"

namespace mirror_fx {

static const SkHost* H;
static SkMod* M;
static Ctx C;

// BUG-0600: a guest heard none of the fight's hit, weapon and sprint sounds and none of the creature voices of
// the host's tribe members (lab: the host's game 51 such plays in a 40 s fight, the guest's 4, out/lab/20261105-115203).
// On: the host relays the members' and the NPCs' pool effects, sprints and combat voices; a guest plays them on
// its mirrors. Off: nothing sent, nothing played (0.7.7).
static bool g_fix = true;
COOP_FIX("mirror.fx", "BUG-0600", g_fix,
         "tribe / creature: a guest hears and sees the fight's effects, sprints and voices of the host's members and animals");

enum Kind : uint8_t {
    K_EFFECT = 0, // {u8 space, u16 id, u8 stop, u8 pool (1, 2: keyed start; 3: one-shot at a bone; 0: stop), u32 effect, u32 key}
    K_VOICE = 1,  // {u8 space, u16 id, u8 enter}: SporeCoop::CreatureSetSneaking (the start sound 0xC881120E / the end sound 0x529FEC69; BUG-0837)
    K_SPRINT = 2, // {u8 space, u16 id, u8 on}: SporeCoop::Creature_SetSprint (its Update makes the sprint effect E55DC391)
};

static bool connected() { return C.sess && C.sess->connected(); }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
static bool stage_ok()
{
    uint32_t m = game::mode_id();
    return m == modes::kCreature || m == modes::kTribe || m == modes::kScenario;
}

// host: the creature's net id among the mirrored ones (a scenario actor, a tribe member, or an npc.cpp NPC)
static bool ident(void* c, uint8_t& space, uint16_t& id)
{
    if (!c)
        return false;
    if (game::mode_id() == modes::kScenario) {
        if (can_send(S_ADV) && adventure::fx_ident(c, id)) {
            space = S_ADV;
            return true;
        }
        return false;
    }
    if (uint16_t m = tribe::id_of(c)) {
        space = S_MEMBER;
        id = m;
        return true;
    }
    uint16_t n = npc::id_of(c);
    if (n != 0xFFFF) {
        space = S_NPC;
        id = n;
        return true;
    }
    return false;
}
// guest: the mirror of the host's creature (VIS-21: allow_dead lets stops, sneak-off, sprint-off, and death VFX run on a dead non-destroyed mirror)
static void* mirror(uint8_t space, uint16_t id, bool allow_dead = false)
{
    // Attached effects can expire after a leadership change.
    if (!can_apply(space))
        return nullptr;
    void* c = space == S_MEMBER ? tribe::mirror_of(id)
                                : (space == S_NPC ? npc::proxy(id) : (space == S_ADV ? adventure::fx_mirror(id) : nullptr));
    if (!c || !game::object_alive(c) || game::is_destroyed(c) || (!allow_dead && game::is_dead(c)))
        return nullptr;
    return c;
}

// a creature can make bursts of one-shot effects; 60 a second is far above a fight of a whole village
static constexpr double kRate = 60.0;
static double g_tokens = 30.0, g_tokens_at;
static double g_drain_until; // tests (BUG-1516): the bucket held empty until then, as in a long fight
static bool take_token()
{
    double t = H->time_seconds();
    if (t < g_drain_until) {
        g_tokens = 0;
        g_tokens_at = t;
        return false;
    }
    if (g_tokens_at <= 0)
        g_tokens_at = t;
    g_tokens += (t - g_tokens_at) * kRate;
    if (g_tokens > kRate)
        g_tokens = kRate;
    g_tokens_at = t;
    if (g_tokens < 1)
        return false;
    g_tokens -= 1;
    return true;
}

static uint32_t g_sent[3], g_rx[3], g_played[3], g_nomirror, g_dropped, g_bad;
static uint32_t g_text_param_tx, g_text_param_rx;
static bool no_text_param_fix_on()
{
    static const fix::Info* info = nullptr;
    if (!info)
        info = fix::find("effects.no_text_param");
    return !info || !info->on || *info->on;
}
static std::map<uint64_t, uint32_t> g_rx_stops; // guest (tests, BUG-1049): stops received per (space, id, key)

// BUG-1516 (UIFX-4): the limit dropped every kind, stops too, and the key of a stop is taken from the table before the
// send, so a dropped stop was never sent again and the looped effect (or the sneak alpha, the sprint dust) stayed on
// the guest's mirror; BUG-1252 fixed the same for a player's own effects (effects.stop_always). On: an end (a keyed
// stop, an evicted key's stop, the off edge of a sneak or a sprint) costs a token when there is one and goes anyway
// (at most one per start that went out). `coop.fix mirror.fx_stops off`: dropped like a start (0.7.16.1)
static bool g_stops_fix = true;
COOP_FIX("mirror.fx_stops", "BUG-1516", g_stops_fix, "tribe / creature: the end of an effect, sneak or sprint of a host's animal or member always reaches the guest's mirror (a burst of effects dropped it)");
static uint32_t g_ends_unlimited; // ends sent past the empty limit

// end: a stop / an off edge (BUG-1516); token_paid: caller already took a token before mutating g_keys (BUG-1761)
static void send(Kind k, uint8_t space, const net::Writer& w, bool reliable, bool end = false, bool token_paid = false)
{
    if (!token_paid && !take_token()) {
        if (!end || !g_stops_fix) {
            g_dropped++;
            return;
        }
        g_ends_unlimited++;
    }
    if (space == S_ADV) {
        if (!adventure::fx_broadcast(w.data, reliable))
            return;
    } else {
        if (!is_host())
            return;
        for (auto& p : C.sess->players())
            if (p.id != 0) {
                if (reliable)
                    C.sess->send_reliable_to(p.id, net::MSG_MIRROR_FX, w);
                else
                    C.sess->send_unreliable_to(p.id, net::MSG_MIRROR_FX, w);
            }
    }
    g_sent[k]++;
}

// keyed effects a guest got a start for, per creature: a stop goes out once (the game stops some keys every frame)
// BUG-1049: the table never forgot entries of creatures that died or of a world that was gone; once full every new
// start overwrote slot 0, whose stop was then never sent (a looped effect stayed on the guest's mirror). On: cleared
// with the session and the world (lifecycle.h), and when full the oldest entry goes with its stop sent.
// Off (`coop.fix mirror.fx_keys off`): 0.7.13.
struct KeyOn { uint8_t space; uint16_t id; uint32_t key; uint32_t seq; uint8_t pool; };
static constexpr size_t kKeys = 256;
static KeyOn g_keys[kKeys];
static size_t g_keys_n;
static uint32_t g_keys_seq, g_keys_evicted, g_keys_lost;
// BUG-1846: guest-side safety TTL for keyed pool-3 attached effects on mirrors so a missed stop never loops forever.
struct LiveAttached {
    uint8_t space = 0;
    uint16_t id = 0;
    uint32_t key = 0;
    double at = 0.0;
};
static constexpr size_t kLiveAttachedMax = 64;
static constexpr double kLiveAttachedSec = 8.0;
static LiveAttached g_live_attached[kLiveAttachedMax];
static size_t g_live_attached_n = 0;
// BUG-2178: active keyed S_ADV effects received while following so a promoted Run Leader can relay
// their matching STOP once under its own local creature serial without duplicates or cross-run leakage.
struct AdvRxKey {
    uint16_t local_id = 0;
    uint32_t key = 0;
    uint8_t pool = 0;
};
static AdvRxKey g_adv_rx_keys[kKeys];
static size_t g_adv_rx_keys_n = 0;
static uint32_t g_adv_run_id = 0;
static wire::Key3 g_adv_mission{};
static bool g_adv_was_leader = false;
static bool g_keys_fix = true;
COOP_FIX("mirror.fx_keys", "BUG-1049", g_keys_fix, "tribe / creature: the host's keyed effect table ends with the session and the world, and a full table stops its oldest effect on the guest instead of losing it");
LIFECYCLE_STATE("mirror_fx.keys", lifecycle::kSession | lifecycle::kWorld, &g_keys_fix,
                [] {
                    g_keys_n = 0;
                    g_live_attached_n = 0;
                    g_adv_rx_keys_n = 0;
                    g_adv_run_id = 0;
                    g_adv_mission = {};
                    g_adv_was_leader = false;
                    g_rx_stops.clear();
                },
                []() -> size_t { return g_keys_n + g_live_attached_n + g_adv_rx_keys_n + g_rx_stops.size(); });
static void adv_rx_key_add(uint16_t local_id, uint32_t key, uint8_t pool)
{
    if (!local_id || !key)
        return;
    for (size_t i = 0; i < g_adv_rx_keys_n; i++) {
        if (g_adv_rx_keys[i].local_id == local_id && g_adv_rx_keys[i].key == key && g_adv_rx_keys[i].pool == pool)
            return;
    }
    if (g_adv_rx_keys_n >= kKeys) {
        memmove(g_adv_rx_keys, g_adv_rx_keys + 1, (g_adv_rx_keys_n - 1) * sizeof g_adv_rx_keys[0]);
        g_adv_rx_keys_n--;
    }
    g_adv_rx_keys[g_adv_rx_keys_n++] = {local_id, key, pool};
}
static void adv_rx_key_erase(uint16_t local_id, uint32_t key, uint8_t pool)
{
    size_t w = 0;
    for (size_t i = 0; i < g_adv_rx_keys_n; i++) {
        if (g_adv_rx_keys[i].local_id == local_id && g_adv_rx_keys[i].key == key && g_adv_rx_keys[i].pool == pool)
            continue;
        g_adv_rx_keys[w++] = g_adv_rx_keys[i];
    }
    g_adv_rx_keys_n = w;
}
static bool key_put(uint8_t s, uint16_t id, uint32_t key, uint8_t pool, KeyOn* out);
static void sync_adv_run()
{
    const uint32_t run = adventure::fx_run_id();
    const wire::Key3 mission = adventure::fx_mission();
    const bool leader = adventure::fx_is_leader();
    if (run == g_adv_run_id && mission == g_adv_mission && leader == g_adv_was_leader)
        return;
    const bool same_mission_promotion = leader && !g_adv_was_leader && run != 0 &&
                                        !adventure::PeerElection::is_empty_key(mission) &&
                                        mission == g_adv_mission && g_adv_run_id != 0;
    size_t wk = 0;
    for (size_t i = 0; i < g_keys_n; i++) {
        if (g_keys[i].space == S_ADV)
            continue;
        g_keys[wk++] = g_keys[i];
    }
    g_keys_n = wk;
    size_t wl = 0;
    for (size_t i = 0; i < g_live_attached_n; i++) {
        if (g_live_attached[i].space == S_ADV)
            continue;
        g_live_attached[wl++] = g_live_attached[i];
    }
    g_live_attached_n = wl;
    if (same_mission_promotion) {
        for (size_t i = 0; i < g_adv_rx_keys_n && g_keys_n < kKeys; i++) {
            KeyOn ignored{};
            key_put(S_ADV, g_adv_rx_keys[i].local_id, g_adv_rx_keys[i].key, g_adv_rx_keys[i].pool, &ignored);
        }
    }
    g_adv_rx_keys_n = 0;
    g_adv_run_id = run;
    g_adv_mission = mission;
    g_adv_was_leader = leader;
}
static void live_attached_add(uint8_t s, uint16_t id, uint32_t key, double now)
{
    if (!key)
        return;
    for (size_t i = 0; i < g_live_attached_n; i++) {
        if (g_live_attached[i].space == s && g_live_attached[i].id == id && g_live_attached[i].key == key) {
            g_live_attached[i].at = now;
            return;
        }
    }
    if (g_live_attached_n >= kLiveAttachedMax) {
        if (void* c = mirror(g_live_attached[0].space, g_live_attached[0].id, true))
            game::stop_creature_effect(c, g_live_attached[0].key, false);
        memmove(g_live_attached, g_live_attached + 1, (g_live_attached_n - 1) * sizeof g_live_attached[0]);
        g_live_attached_n--;
    }
    g_live_attached[g_live_attached_n++] = {s, id, key, now};
}
static void live_attached_erase(uint8_t s, uint16_t id, uint32_t key)
{
    size_t w = 0;
    for (size_t i = 0; i < g_live_attached_n; i++) {
        if (g_live_attached[i].space == s && g_live_attached[i].id == id && g_live_attached[i].key == key)
            continue;
        g_live_attached[w++] = g_live_attached[i];
    }
    g_live_attached_n = w;
}
void tick_live(double now)
{
    if (game::mode_id() == modes::kScenario)
        sync_adv_run();
    if (!g_live_attached_n)
        return;
    if (!connected() || !stage_ok()) {
        g_live_attached_n = 0;
        return;
    }
    size_t w = 0;
    for (size_t i = 0; i < g_live_attached_n; i++) {
        LiveAttached e = g_live_attached[i];
        if (e.space != S_ADV && !is_guest())
            continue;
        void* c = mirror(e.space, e.id, true);
        if (!c)
            continue;
        if (now - e.at >= kLiveAttachedSec) {
            game::stop_creature_effect(c, e.key, false);
            continue;
        }
        g_live_attached[w++] = e;
    }
    g_live_attached_n = w;
}
static bool key_take(uint8_t s, uint16_t id, uint32_t key, uint8_t pool = 0)
{
    for (size_t i = 0; i < g_keys_n; i++)
        if (g_keys[i].space == s && g_keys[i].id == id && g_keys[i].key == key && g_keys[i].pool == pool) {
            g_keys[i] = g_keys[--g_keys_n];
            return true;
        }
    return false;
}
// true with *out the entry that had to go (its stop must be sent)
static bool key_put(uint8_t s, uint16_t id, uint32_t key, uint8_t pool, KeyOn* out)
{
    for (size_t i = 0; i < g_keys_n; i++)
        if (g_keys[i].space == s && g_keys[i].id == id && g_keys[i].key == key && g_keys[i].pool == pool)
            return false;
    bool evicted = false;
    if (g_keys_n == kKeys) {
        size_t old = 0;
        if (g_keys_fix)
            for (size_t i = 1; i < g_keys_n; i++)
                if ((int32_t)(g_keys[i].seq - g_keys[old].seq) < 0)
                    old = i;
        *out = g_keys[old];
        evicted = g_keys_fix;
        if (!g_keys_fix)
            g_keys_lost++;
        g_keys[old] = g_keys[--g_keys_n]; // (off: slot 0 goes, its stop is not sent)
    }
    g_keys[g_keys_n++] = {s, id, key, ++g_keys_seq, pool};
    return evicted;
}
static void send_effect(uint8_t s, uint16_t id, bool stop, uint8_t pool, uint32_t eid, uint32_t key,
                        uint32_t extra = 0, bool token_paid = false);
// a keyed start the host relays: remembered, and the oldest one's stop sent when the table is full
static void key_start(uint8_t s, uint16_t id, uint32_t key, uint8_t pool = 0)
{
    KeyOn gone{};
    if (key_put(s, id, key, pool, &gone)) {
        g_keys_evicted++;
        if (can_send(gone.space)) // A retained key can outlive our turn as Run Leader.
            send_effect(gone.space, gone.id, true, gone.pool, 0, gone.key);
    }
}

static void send_effect(uint8_t s, uint16_t id, bool stop, uint8_t pool, uint32_t eid, uint32_t key, uint32_t extra,
                        bool token_paid)
{
    net::Writer w;
    w.u8(K_EFFECT); w.u8(s); w.u16(id); w.u8(stop ? 1 : 0); w.u8(pool); w.u32(eid); w.u32(key);
    if (!stop && pool == 3 && extra != 0)
        w.u32(extra); // BUG-1846: optional attached-effect stop key
    send(K_EFFECT, s, w, pool != 3 || stop || extra != 0, stop, token_paid);
}

void on_creature_effect(void* c, const game::EffectEvent& ev)
{
    const uint32_t mode = game::mode_id();
    const bool scenario_mode = (mode == modes::kScenario);
    if (scenario_mode)
        sync_adv_run();
    if (!g_fix || !can_send_in_mode(scenario_mode, is_host()) || !stage_ok() || game::is_puppet(c))
        return;
    uint8_t s;
    uint16_t id;
    if (!ident(c, s, id))
        return;
    if (ev.stop) {
        const uint8_t kpool = (ev.pool == 3) ? 3u : 0u;
        if (!ev.key || !key_take(s, id, ev.key, kpool))
            return;
        send_effect(s, id, true, kpool, ev.id, ev.key, 0, false);
        return;
    }
    if (!ev.id || (ev.pool != 1 && ev.pool != 2 && ev.pool != 3))
        return;
    if (no_text_param_fix_on() && effects::text_param_effect(ev.id)) { // BUG-2257: skip parameterized text effects
        g_text_param_tx++;
        return;
    }
    // BUG-1761: check rate limit BEFORE mutating g_keys / evicting an active key for a start that will be dropped
    if (!take_token()) {
        g_dropped++;
        return;
    }
    if (ev.pool != 3)
        key_start(s, id, ev.key, 0);
    else if (ev.extra != 0)
        key_start(s, id, ev.extra, 3); // BUG-1846: track keyed pool-3 attached effects (e.g. Mating Reply 0x4EC6CD85)
    send_effect(s, id, false, ev.pool, ev.id, ev.key, ev.extra, true);
}

// SporeCoop::CreatureSetSneaking 0xC1B030: thiscall(creature, bool on, bool force) ret 8; its byte +0xBB1 says whether
// the start sound played (it plays once per change). BUG-0837: the same function as the sneak setter (once named
// Creature_CombatVoice here): the replay on a guest's proxy passes force = 1, which skips the sneak ability check, so
// a replayed "voice" is a forced sneak (alpha eased to 0.2 by 0xC1CF30). The host sends only a change of +0xBB1 its own
// game made, so the proxy shows what the host's NPC shows.
using Voice_t = void(SK_THISCALL*)(void*, bool, bool);
static Voice_t o_Voice;
// SporeCoop::Creature_SetSprint 0xC1AE70: thiscall(creature, bool on) ret 4; the sprint bit is +0xFA4 & 0x20
using Sprint_t = void(SK_THISCALL*)(void*, bool);
static Sprint_t o_Sprint;
static bool g_playing; // a guest's own call of the game's function
CALL_GUARD("mirror_fx.playing", g_playing); // BUG-1047

static uint8_t byte_at(void* c, uint32_t off) { return skg::readable((uint8_t*)c + off, 1) ? *((uint8_t*)c + off) : 0; }

static void SK_THISCALL h_Voice(void* c, bool enter, bool force)
{
    const uint32_t mode = game::mode_id();
    const bool scenario_mode = (mode == modes::kScenario);
    if (g_playing || !g_fix || !can_send_in_mode(scenario_mode, is_host()) || !c) {
        o_Voice(c, enter, force);
        return;
    }
    if (scenario_mode)
        sync_adv_run();
    uint8_t before = byte_at(c, 0xBB1);
    o_Voice(c, enter, force);
    uint8_t after = byte_at(c, 0xBB1);
    uint8_t s;
    uint16_t id;
    if (before != after && stage_ok() && !game::is_puppet(c) && ident(c, s, id)) {
        net::Writer w;
        w.u8(K_VOICE); w.u8(s); w.u16(id); w.u8(after ? 1 : 0);
        send(K_VOICE, s, w, true, !after);
    }
}
static void SK_THISCALL h_Sprint(void* c, bool on)
{
    const uint32_t mode = game::mode_id();
    const bool scenario_mode = (mode == modes::kScenario);
    if (g_playing || !g_fix || !can_send_in_mode(scenario_mode, is_host()) || !c) {
        o_Sprint(c, on);
        return;
    }
    if (scenario_mode)
        sync_adv_run();
    uint8_t before = byte_at(c, 0xFA4) & 0x20;
    o_Sprint(c, on);
    uint8_t after = byte_at(c, 0xFA4) & 0x20;
    uint8_t s;
    uint16_t id;
    if (before != after && stage_ok() && !game::is_puppet(c) && ident(c, s, id)) {
        net::Writer w;
        w.u8(K_SPRINT); w.u8(s); w.u16(id); w.u8(after ? 1 : 0);
        send(K_SPRINT, s, w, true, !after);
    }
}

static void apply_payload(uint8_t k, uint8_t s, uint16_t id, net::Reader& r)
{
    if (!can_apply(s))
        return;
    g_rx[k]++;
    if (!g_fix || !stage_ok())
        return;
    if (k == K_EFFECT) {
        uint8_t stop = r.u8(), pool = r.u8();
        uint32_t eid = r.u32(), key = r.u32();
        uint32_t extra = (r.ok() && !stop && pool == 3 && r.left() >= 4) ? r.u32() : 0u;
        if (!r.ok() || (!stop && (!eid || pool < 1 || pool > 3)) || (stop && (!key || (pool != 0 && pool != 3)))) {
            g_bad++;
            return;
        }
        if (!stop && no_text_param_fix_on() && effects::text_param_effect(eid)) { // BUG-2257: drop older peer text effects
            g_text_param_rx++;
            return;
        }
        if (stop && g_rx_stops.size() < 512)
            g_rx_stops[((uint64_t)s << 48) | ((uint64_t)id << 32) | key]++; // tests (BUG-1049)
        void* c = mirror(s, id, stop != 0 || pool == 3); // VIS-21: allow stops and one-shot death/hit VFX on dead mirrors
        if (!c) {
            g_nomirror++;
            return;
        }
        const uint16_t local_adv_id = (s == S_ADV) ? (uint16_t)(game::object_serial(c) & 0xFFFFu) : 0u;
        bool ok;
        if (stop) {
            ok = (pool == 3) ? game::stop_creature_effect(c, key, false) : game::stop_effect(c, key);
            if (pool == 3)
                live_attached_erase(s, id, key);
            if (s == S_ADV)
                adv_rx_key_erase(local_adv_id, key, pool == 3 ? 3u : 0u);
        } else if (pool == 3) { // bone index: checked against model's bone array; preserve attached stop key (BUG-1846)
            const uint32_t akey = extra ? extra : eid;
            ok = game::creature_bone_ok(c, (int32_t)key) && game::create_creature_effect(c, (int)key, eid, akey);
            if (ok && (extra != 0 || eid == 0xE1B24DDBu || eid == 0x4EC6CD85u))
                live_attached_add(s, id, akey, H ? H->time_seconds() : 0.0);
            if (ok && s == S_ADV && extra != 0)
                adv_rx_key_add(local_adv_id, extra, 3u);
        } else {
            ok = game::start_effect(c, {eid, key, pool, false}) != nullptr;
            if (ok && s == S_ADV && key != 0)
                adv_rx_key_add(local_adv_id, key, 0u);
        }
        if (ok)
            g_played[k]++;
        return;
    }
    uint8_t on = r.u8();
    if (!r.ok()) {
        g_bad++;
        return;
    }
    void* c = mirror(s, id, on == 0); // VIS-21: allow sneak-off / sprint-off on dead or dying mirrors
    if (!c) {
        g_nomirror++;
        return;
    }
    callguard::Hold playing(g_playing);
    if (k == K_VOICE && o_Voice) {
        o_Voice(c, on != 0, true);
        g_played[k]++;
    } else if (k == K_SPRINT && o_Sprint) {
        o_Sprint(c, on != 0);
        g_played[k]++;
    }
}

static void on_scenario_message(uint8_t from, net::Reader& r)
{
    sync_adv_run();
    uint8_t k = r.u8(), s = r.u8();
    uint16_t id = r.u16();
    if (!r.ok() || k > K_SPRINT || s != S_ADV) {
        g_bad++;
        return;
    }
    if (!can_receive_scenario_relay(s, connected(), adventure::fx_accept_from(from)))
        return;
    apply_payload(k, s, id, r);
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_MIRROR_FX || from != 0 || !is_guest())
        return;
    uint8_t k = r.u8(), s = r.u8();
    uint16_t id = r.u16();
    if (!r.ok() || k > K_SPRINT) {
        g_bad++;
        return;
    }
    if (s == S_ADV)
        sync_adv_run();
    if (!can_receive_legacy_mirror_fx(from, is_guest(), s, s == S_ADV && adventure::fx_accept_from(from)))
        return;
    apply_payload(k, s, id, r);
}

std::string status()
{
    char b[400];
    snprintf(b, sizeof b,
             "mirror_fx: fix=%d hooks voice=%d sprint=%d sent effect=%u voice=%u sprint=%u rx %u/%u/%u played %u/%u/%u "
             "no_mirror=%u dropped=%u ends_unlimited=%u bad=%u keys=%zu evicted=%u lost=%u text_param=%u/%u\n",
             (int)g_fix, o_Voice ? 1 : 0, o_Sprint ? 1 : 0, g_sent[0], g_sent[1], g_sent[2], g_rx[0], g_rx[1], g_rx[2],
             g_played[0], g_played[1], g_played[2], g_nomirror, g_dropped, g_ends_unlimited, g_bad, g_keys_n, g_keys_evicted,
             g_keys_lost, g_text_param_tx, g_text_param_rx);
    return b;
}

// tests (BUG-1049): coop.mirrorfx fill <n> (host: n keyed starts of no creature into the table, as a long session
// leaves them); drain <s> (host, BUG-1516: the rate limit held empty for s seconds, as a long fight empties it); key start|relay|stop <member> <effect> [key] [pool] (host: the game's pool start / stop of an effect on the
// tribe member, relayed as the effect hook relays one; relay: only the relay, so the host's own update cannot stop it); has <member> <key> (guest: the game's effect of that key on
// the member's mirror is active: 1 / 0)
static int c_status(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc > 2 && !strcmp(argv[1], "fill") && is_host()) {
        int n = atoi(argv[2]);
        for (int i = 0; i < n && i < (int)kKeys; i++)
            key_start(S_NPC, 0xFFF0, 0x10000u + (uint32_t)i);
        H->out_printf(out, "keys=%zu evicted=%u lost=%u\n", g_keys_n, g_keys_evicted, g_keys_lost);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "drain") && is_host()) { // BUG-1516: the limit empty for <s> s
        g_drain_until = H->time_seconds() + atof(argv[2]);
        H->out_printf(out, "drained for %.1f s dropped=%u ends_unlimited=%u\n", atof(argv[2]), g_dropped, g_ends_unlimited);
        return 0;
    }
    if (argc > 4 && !strcmp(argv[1], "key") && is_host()) {
        bool stop = !strcmp(argv[2], "stop"), relay_only = !strcmp(argv[2], "relay"); // relay: no start in the host's game
        uint16_t id = (uint16_t)atoi(argv[3]);
        uint32_t eid = (uint32_t)strtoul(argv[4], nullptr, 0);
        uint32_t key = argc > 5 ? (uint32_t)strtoul(argv[5], nullptr, 0) : eid;
        uint8_t pool = argc > 6 && atoi(argv[6]) == 2 ? 2 : 1;
        void* c = tribe::member_of(id);
        if (!c) {
            H->out_printf(out, "no member %u\n", id);
            return 1;
        }
        game::EffectEvent ev;
        ev.id = eid;
        ev.key = key;
        ev.pool = stop ? 0 : pool;
        ev.stop = stop;
        bool ok = stop ? game::stop_effect(c, key) : relay_only || game::start_effect(c, {eid, key, pool, false}) != nullptr;
        on_creature_effect(c, ev);
        H->out_printf(out, "%s %s keys=%zu\n", argv[2], ok ? "ok" : "failed", g_keys_n);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "has")) {
        void* c = mirror(S_MEMBER, (uint16_t)atoi(argv[2]), true);
        uint32_t key = (uint32_t)strtoul(argv[3], nullptr, 0);
        void* fx = c ? game::effect_from_pools(c, key) : nullptr;
        auto it = g_rx_stops.find(((uint64_t)S_MEMBER << 48) | ((uint64_t)(uint16_t)atoi(argv[2]) << 32) | key);
        H->out_printf(out, "mirror=%d effect=%d active=%d stops=%u\n", c ? 1 : 0, fx ? 1 : 0, fx && game::effect_active(fx) ? 1 : 0,
                      it == g_rx_stops.end() ? 0u : it->second);
        return 0;
    }
    H->out_printf(out, "%s", status().c_str());
    return 0;
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = ctx;
    adventure::fx_set_recv(on_scenario_message);
    if (uintptr_t a = H->sym("SporeCoop::CreatureSetSneaking"))
        H->hook_create(M, (void*)a, (void*)h_Voice, (void**)&o_Voice);
    if (uintptr_t a = H->sym("SporeCoop::Creature_SetSprint"))
        H->hook_create(M, (void*)a, (void*)h_Sprint, (void**)&o_Sprint);
    H->command_add(M, "coop.mirrorfx", "coop.mirrorfx [fill <n> | drain <s> | key start|relay|stop <member> <effect> [key] [pool] | has <member> <key>] - the host's creature effects, sprints and voices played on a guest's mirrors (BUG-0600; tests BUG-1049)",
                   c_status, nullptr, 0);
}

} // namespace mirror_fx
#endif // MIRROR_FX_RULES_ONLY
