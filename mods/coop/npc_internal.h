// Internal shared declarations between npc.cpp, npc_track.cpp, and npc_debug.cpp (BUG-2000).
#pragma once

#include "npc.h"
#include "driver.h"
#include "game.h"
#include "mirror_registry.h"
#include "npc_logic.h"
#include "net/interp.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace npc {

extern const SkHost* H;
extern SkMod* M;
extern Ctx C;
extern bool g_enabled;

constexpr uint32_t kCreatureNoun = 0x18EB45Eu; // cCreatureAnimal
inline bool ref_alive(const mirror::Ref& r) { return game::alive(game::LiveRef{r.p, r.serial, r.noun}); }

struct HostNpc {
    uint16_t id;
    double last_seen;
    uint32_t species = 0; // what the object was when it got the id (BUG-0044)
    bool dead = false;
    uint64_t seen_bits = 0; // diagnostics: bit i = updated by the game i frames ago (coop.npc list)
    uint64_t vel_bits = 0;  // diagnostics: bit i = the game's velocity over 0.3 m/s i frames ago
    net::Vec3 pos_hist[64] = {}; // diagnostics: the position of the last 64 frames (ring)
    uint8_t hist_at = 0;
    bool centre_said = false; // BUG-0339 diagnostics: logged once per stay at the planet's centre
    uint32_t bhv_anim = 0;    // BUG-0464: the last behaviour animation its BT started
};

using HostReg = mirror::Registry<uint16_t, HostNpc>;
extern HostReg g_hreg;

inline HostNpc* hn_of(const void* c)
{
    uint16_t id;
    HostReg::Entry* e = g_hreg.id_of(c, id) ? g_hreg.find(id) : nullptr;
    return e ? &e->data : nullptr;
}
inline void* hn_obj(uint16_t id)
{
    HostReg::Entry* e = g_hreg.find(id);
    return e ? e->ref.p : nullptr;
}
inline bool hn_used(uint16_t id) { return g_hreg.has(id); }
inline size_t hn_count() { return g_hreg.size(); }

struct HnRow {
    void* c;
    HostNpc& hn;
};
inline std::vector<HnRow> hn_walk()
{
    std::vector<HnRow> v;
    v.reserve(g_hreg.size());
    g_hreg.for_each([&](HostReg::Entry& e) { v.push_back({e.ref.p, e.data}); });
    return v;
}
inline void hn_forget(uint16_t id) { g_hreg.erase(id); }
inline void hn_clear() { g_hreg.clear(); }

struct Proxy {
    game::Key key{};
    uint8_t flags = 0;
    uint8_t family_owner = 255; // BUG-1553: Creature Rivals family owner (0..3 or 255 = wild)
    float health = 0, max_health = 0;
    bool killed = false;
    bool host_pack = false; // BUG-0556: the host's NPC is in the host's pack (NF_PACK of its latest state)
    bool flock_fx = false;  // BUG-0556: the summoned flock's hearts effect started on the proxy
    int fail = 0; // 1 species, 2 herd, 3 create
    bool nospecies_said = false; // BUG-0300 diagnostics: logged once
    bool fallback_logged = false; // BUG-1293: built from the host's key (logged once)
    bool kinematic = false;      // BUG-0281: placed on the host's path this frame
    double manual_until = 0;     // tests (BUG-0281): `coop.npc pwalk` drives it, the sync does not
    int manual_mode = 0;         // bits: 1 MoveTo again every 0.1 s, 2 set_position to itself, 4 set_orientation
    net::Vec3 manual_to{};
    float manual_speed = 0;
    double manual_last = 0;
    double last_rx = 0; // local time of its last spawn / state from the host
    net::SnapshotBuffer buf;
    drive::State drv;
    npc_logic::ReplaceTrack rep_track; // BUG-1388: standing re-placement detector (Creature)
    float walk_sp = 0;      // BUG-0361: the host NPC's speed while it last moved
    net::Vec3 diag_want{};  // BUG-0363 (coop.bodyrec diag): the target of the last driving
    bool diag_have = false;
    bool ever = false;      // BUG-0383: an object was made for it once (a body the guest's game removed stays gone)
    double made_at = 0;     // BUG-0399 (diagnostics): when its creature was made and the host's
    float made_agl = 0;     // position's height over this game's ground then (m)
    double high_logged = -1e9; // BUG-1216 diagnostics: the last "drawn high over the ground" line of this proxy
    net::Vec3 rest_at{};       // BUG-1228: where the last frame left the standing copy (after its driving)
    bool rest_have = false;
    bool slope_held = false;   // BUG-1228: its game slid it while its remote stood: held until the remote moves
    uint32_t tuning = 0;    // BUG-0462: the host NPC's archetype tuning key (spawn trailer), 0 unknown
    uint32_t tuning_set = 0; // the key last given to its creature
    double anim_fix_at = 0;  // BUG-0464: when the snapshot last played the host's animation on it
    double anim_rx_at = 0;   // BUG-0464: when the host's last start of an animation of it came
    double push_until = 0;   // tests (BUG-0440, `coop.npc pushback`): its game's update moves it back until then
    float push_mps = 0;
    bool air = false;        // BUG-0550: placed in the air (the host's NPC off its ground) last frame
    uint32_t airs = 0;       // BUG-0550 (coop.npc list): frames placed in the air
    float meat_seen = -1e9f; // BUG-0557: the body's meat (+0xB84) as last read or set here (-1e9: not a body yet)
};

using ProxyReg = mirror::Registry<uint16_t, Proxy>;
using PxE = ProxyReg::Entry;
extern ProxyReg g_px;

inline PxE* px_find(uint16_t id) { return g_px.find(id); }
inline PxE& px_make(uint16_t id) { return g_px.at(id); }
inline bool px_has(uint16_t id) { return g_px.has(id); }
inline size_t px_count() { return g_px.size(); }
inline bool px_empty() { return px_count() == 0; }
inline std::vector<PxE*> px_list()
{
    std::vector<PxE*> v;
    v.reserve(g_px.size());
    g_px.for_each([&](PxE& e) { v.push_back(&e); });
    std::sort(v.begin(), v.end(), [](const PxE* a, const PxE* b) { return a->id < b->id; });
    return v;
}
struct PxRow {
    uint16_t id;
    PxE& pe;
    Proxy& px;
};
inline std::vector<PxRow> px_walk()
{
    std::vector<PxRow> v;
    for (PxE* e : px_list())
        v.push_back({e->id, *e, e->data});
    return v;
}
inline bool px_id_of(const void* c, uint16_t& id) { return c && g_px.id_of(c, id); }

// npc_track.cpp
extern bool g_ntrack_on;
void ntrack_push(uint16_t id, void* c, uint8_t how, uint8_t flags, uint16_t tp, const net::Vec3& drawn,
                 const net::Vec3& tgt, float rv, double now, float sa = 99.f);
void ntrack_row(uint16_t id, const PxE& pe, const net::PlayerState& s, const net::Vec3& drawn, uint8_t how,
                double now, float rv);
int c_npctrack(void*, int argc, const char* const* argv, SkOut* out);

// npc_debug.cpp
void reuse_tick();
void log_hit(uint8_t victim, void* a, float amount, const char* how, bool from_host = false);
void clear_proxy_audit();
bool test_hit_now();

// Shared from npc.cpp
bool is_host();
bool is_guest();
bool rts_stage();
bool npc_stage();
bool px_alive(const PxE& pe);
bool px_live(const PxE& e);
void* handler_c(const PxE& e);
void px_bind(PxE& e, void* c, uint32_t serial);
extern std::unordered_set<void*> g_seen_now;
extern std::map<uint64_t, void*> g_herds;
extern std::map<uint64_t, void*> g_local_herds;
extern std::unordered_map<void*, void*> g_ai_target;
extern std::unordered_set<void*> g_console_npcs;
extern bool g_console_npc_fix;
extern uint32_t g_handler_dropped;
extern bool g_walk_gait_fix;
extern int g_walk_variant;
extern bool g_npc_novel;
extern uint16_t g_pin_id;
extern net::Vec3 g_pin_at;
extern double g_pin_until;
extern bool g_host_away;

} // namespace npc
