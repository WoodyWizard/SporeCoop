// Cell: the guest's side (the host's state as mirrors, the heals of the own cell and of a mirror, the join after a
// load, guest_tick; the guest's own pool while the host is away, BUG-0205); moved out of cellsync.cpp (C8 of
// 0.7.15, BUG-1183).
#include "cellsync_internal.h"
#include "cell_rivals_logic.h"
#include "own_progress.h"
#include "rivals.h"
#include "wire/cell.h"

namespace cellsync {

// ---------------- guest ----------------
// BUG-1552: per-mirror poison cloud owner ID (host index -> player id 0..3) and Cell Rivals wscale divergence state.
static std::unordered_map<uint32_t, uint8_t> g_mirror_cloud_owner;
static float g_last_host_scale = 0.f;
static bool g_scale_solo = false;
// B10.6: per-mirror smoothed draw rotation (host index -> current slerped quaternion) and frame delta clock.
static std::unordered_map<uint32_t, net::Quat> g_mirror_smooth_rot;
static double g_guest_rot_last = 0.0;
// B10.5: brief post-solo stray-purge grace window after host returns from Cell Editor.
static double g_post_solo_grace_until = 0.0;
// B10.4: guest's local Goldie tutorial / Rivals local-tier loot tracking and part-token protection.
int g_local_loot_depth = 0;
CALL_GUARD_DEPTH("cellsync.local_loot_depth", g_local_loot_depth);
static uint32_t g_last_tut_goldie = 0;
static double g_last_tut_goldie_at = 0.0;
static void* g_last_tut_goldie_res = nullptr;
static net::Vec3 g_last_tut_goldie_pos{};
static std::unordered_set<uint32_t> g_tut_loot;
// BUG-1686: TTL-protected local loot spawned on a guest in Cell Rivals (local kills / solo PvP meat drops)
// so stray purge on the next MSG_CELL_STATE does not immediately delete the guest's meat chunks.
static std::unordered_map<uint32_t, double> g_rivals_local_loot;
struct LocalBreakNote {
    void* res = nullptr;
    net::Vec3 pos{};
    double at = 0.0;
};
static LocalBreakNote g_local_break{};
static void solo_start();
extern void solo_refill_start_ex(uint32_t released, uint32_t released_food, bool elsewhere);
void grant_spawn_invuln(uint8_t* a, double now, double secs);

bool scale_solo_active() { return g_scale_solo; }
float last_host_scale() { return g_last_host_scale; }

net::Quat mirror_smooth_rot(uint32_t hidx, const net::Quat& fallback)
{
    auto it = g_mirror_smooth_rot.find(hidx);
    return it != g_mirror_smooth_rot.end() ? it->second : fallback;
}

SESSION_STATE(
    "cell.guest_rivals", nullptr,
    [] {
        g_mirror_cloud_owner.clear();
        g_last_host_scale = 0.f;
        g_scale_solo = false;
        g_mirror_smooth_rot.clear();
        g_guest_rot_last = 0.0;
        g_post_solo_grace_until = 0.0;
        g_last_tut_goldie = 0;
        g_last_tut_goldie_at = 0.0;
        g_last_tut_goldie_res = nullptr;
        g_tut_loot.clear();
        g_rivals_local_loot.clear();
        g_local_break = LocalBreakNote{};
    },
    []() -> size_t {
        return g_mirror_cloud_owner.size() + (g_scale_solo ? 1u : 0u) + g_mirror_smooth_rot.size() +
               g_tut_loot.size() + g_rivals_local_loot.size();
    });

bool mirror_cloud_owner(uint32_t hidx, uint8_t* out_owner)
{
    auto it = g_mirror_cloud_owner.find(hidx);
    if (it == g_mirror_cloud_owner.end())
        return false;
    if (out_owner)
        *out_owner = it->second;
    return true;
}

static void drop_mirrors_for_scale_solo()
{
    for (auto& [h, m] : g_mirrors) {
        if (m.local) {
            g_host_of.erase(m.local);
            destroy_local(m.local);
        }
    }
    g_mirrors.clear();
    g_host_of.clear();
    g_mirror_cloud_owner.clear();
    g_mirror_smooth_rot.clear();
    g_touched.clear();
    g_swallowed.clear();
    g_chunk_cd.reset();
    g_chunk_killed.reset();
    g_cycle_seen.clear();
    g_rounds.reset();
}
static void* ref_for(uint32_t inst)
{
    return inst ? skg::cdecl_call<void*>(a_RefCreate, inst, (void*)a_Serializer) : nullptr;
}

void destroy_local(uint32_t idx)
{
    modes::cell_destroy(idx);
}

// BUG-1248: the game's "Goldie's demise" tutorial (0xE79720, the first part; docs/re/cell.md#cell-goldie-cutscene) runs
// in each game on its own: it makes two cells next to the own avatar (Goldie and the cell that hunts it, both +0x354),
// aims the cell camera at Goldie (cCellUI +0xE0), sets G+0x518C = 1 and an event of type 0x24 (G+0x5194, +0x28 Goldie,
// +0x2C the hunter; 0xE5F160 keeps the camera on G+0x516C, the visible part-token cell, every frame) and plays the
// cinematic goldies_demise. On a guest both cells are local cells the host does not have: the stray purge below
// removed them with the next state of the host (0.1 s), so the guest's cutscene showed its letterbox over empty water
// (the camera on a cell that was gone; near the host it jumped to the mirror of the host's own token ~2 s later).
// Now they are kept while that tutorial runs (G+0x518C set), as the guest's own mate is: the guest sees its tutorial
// as a single player does. After it (0xE794F0 clears G+0x518C) they go as before.
// Old (`coop.fix cell.goldie_keep off`): purged.
bool g_fix_goldie_keep = true;
COOP_FIX("cell.goldie_keep", "BUG-1248", g_fix_goldie_keep, "cell: a guest's own first-part tutorial keeps its two cells (its cutscene showed empty water: they were removed as cells the host does not have)");
// the event of the running tutorial (type 0x24, the one G+0x5198 waits on; G+0x5194 names it too until another event
// takes that slot) in the event pool G+0x54; null: none
static uint8_t* tutorial_event(char* why = nullptr, size_t n = 0)
{
    uint8_t* g = G();
    if (!g || !F<uint8_t>(g, 0x518C)) {
        if (why)
            snprintf(why, n, "off");
        return nullptr;
    }
    uint8_t* pool = g + 0x54;
    uint8_t* data = F<uint8_t*>(pool, 0);
    uint32_t high = F<uint32_t>(pool, 0x10), size = F<uint32_t>(pool, 0x14);
    for (uint32_t at : {0x5198u, 0x5194u}) {
        uint32_t ei = F<uint32_t>(g, at);
        if (!ei || !data || size < 0x30 || (ei & 0xFFFF) >= high)
            continue;
        uint8_t* e = data + (size_t)(ei & 0xFFFF) * size;
        if (skg::readable(e, 0x30) && F<uint32_t>(e, 0) == ei && F<uint32_t>(e, 0x24) == 0x24)
            return e;
        if (why)
            snprintf(why, n, "G+%X=%08X size=%X high=%u e0=%08X type=%X", at, ei, size, high,
                     skg::readable(e, 0x30) ? F<uint32_t>(e, 0) : 0u, skg::readable(e, 0x30) ? F<uint32_t>(e, 0x24) : 0u);
    }
    return nullptr;
}
// the tutorial's two cells while it runs: its event's (+0x28 Goldie, +0x2C the hunter), else the ones seen at its
// start (the camera's cell and the cell hunting it, remembered); false: no tutorial
static uint32_t g_tut_goldie, g_tut_hunter;
bool tutorial_cells(uint32_t* goldie, uint32_t* hunter, char* why, size_t n)
{
    uint8_t* g = G();
    if (!g || !F<uint8_t>(g, 0x518C)) {
        g_tut_goldie = g_tut_hunter = 0;
        if (why)
            snprintf(why, n, "off");
        return false;
    }
    if (uint8_t* e = tutorial_event(why, n)) {
        g_tut_goldie = F<uint32_t>(e, 0x28);
        g_tut_hunter = F<uint32_t>(e, 0x2C);
    } else if (!g_tut_goldie) { // 0xE79720 aims the camera at Goldie and makes the hunter chase it (+0x22C, +0x230 = 1000)
        uint8_t* ui = a_CellUI ? *(uint8_t**)a_CellUI : nullptr;
        uint32_t f = ui && skg::readable(ui + 0xE0, 4) ? F<uint32_t>(ui, 0xE0) : 0;
        if (f && modes::cell_at(f) && !g_host_of.count(f)) {
            g_tut_goldie = f;
            for_each_cell([&](uint8_t* c, uint32_t idx) {
                if (idx != f && F<uint32_t>(c, kChase) == f && F<uint8_t>(c, kKeepAlive) && !g_host_of.count(idx))
                    g_tut_hunter = idx;
            });
        }
    }
    *goldie = g_tut_goldie;
    *hunter = g_tut_hunter;
    if (g_tut_goldie) {
        g_last_tut_goldie = g_tut_goldie;
        if (H)
            g_last_tut_goldie_at = H->time_seconds();
        if (uint8_t* gc = modes::cell_at(g_tut_goldie)) {
            g_last_tut_goldie_res = F<void*>(gc, kRes);
            g_last_tut_goldie_pos = pos_of(gc);
        }
    }
    return g_tut_goldie != 0;
}
bool tutorial_cell(uint8_t* c, uint32_t idx)
{
    uint32_t goldie = 0, hunter = 0;
    return c && idx && tutorial_cells(&goldie, &hunter, nullptr, 0) && (idx == goldie || idx == hunter);
}

// B10.4: recognize Goldie even during the exact frame 0xE794F0 clears G+0x518C before/after DestroyCell(Goldie, 1).
bool is_recent_goldie(uint8_t* c, uint32_t idx)
{
    if (!g_fix_goldie_keep || !idx)
        return false;
    if (tutorial_cell(c, idx))
        return true;
    return g_last_tut_goldie && idx == g_last_tut_goldie && H && (H->time_seconds() - g_last_tut_goldie_at) < 5.0;
}

// B10.4: note a local non-mirror BreakOrSwallow on guest (Goldie or Cell Rivals local-tier cell) so event 5
// (0xE7ADD0 -> SpawnLoot) is recognized a fraction of a second later.
void note_guest_local_break(uint8_t* c)
{
    if (!c || !H)
        return;
    g_local_break.res = F<void*>(c, kRes);
    g_local_break.pos = pos_of(c);
    g_local_break.at = H->time_seconds();
}

// B10.4: allow h_SpawnLoot on a guest when !g_solo for Goldie's tutorial death (Spikes part drop) or a local
// non-mirror cell killed in Cell Rivals.
bool allow_guest_local_loot(void* res, const void* pos)
{
    if (g_local_loot_depth > 0)
        return true;
    double now = H ? H->time_seconds() : 0.0;
    auto near_pos = [&](const net::Vec3& ref) {
        if (!pos)
            return false;
        const auto* p = (const float*)pos;
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
            return false;
        return std::hypot(p[0] - ref.x, p[1] - ref.y) < 5.0f;
    };
    if (g_fix_goldie_keep) {
        uint32_t goldie = 0, hunter = 0;
        bool active = tutorial_cells(&goldie, &hunter, nullptr, 0);
        if (active || (g_last_tut_goldie && now - g_last_tut_goldie_at < 5.0)) {
            if (res && g_last_tut_goldie_res && res == g_last_tut_goldie_res)
                return true;
            if (near_pos(g_last_tut_goldie_pos))
                return true;
        }
    }
    if (g_local_break.at > 0.0 && now - g_local_break.at < 2.0) {
        if ((res && g_local_break.res && res == g_local_break.res) || near_pos(g_local_break.pos))
            return true;
    }
    return false;
}

void note_guest_local_loot(const uint32_t* cells, int n)
{
    if (!cells || n <= 0)
        return;
    for (int i = 0; i < n; i++)
        if (cells[i])
            g_tut_loot.insert(cells[i]);
    if (g_tut_loot.size() > 64) {
        for (auto it = g_tut_loot.begin(); it != g_tut_loot.end();)
            it = modes::cell_at(*it) ? std::next(it) : g_tut_loot.erase(it);
    }
}

void note_rivals_local_loot(const uint32_t* cells, int n, double ttl)
{
    if (!cells || n <= 0 || !H)
        return;
    double now = H->time_seconds();
    double exp = now + std::clamp(ttl, 1.0, 120.0);
    for (int i = 0; i < n; i++)
        if (cells[i])
            g_rivals_local_loot[cells[i]] = exp;
    if (g_rivals_local_loot.size() > 128) {
        for (auto it = g_rivals_local_loot.begin(); it != g_rivals_local_loot.end();)
            it = (now < it->second && modes::cell_at(it->first)) ? std::next(it) : g_rivals_local_loot.erase(it);
    }
}

static void apply_mirror(uint32_t hidx, uint8_t* c, const Mirror& m, float size, int level)
{
    F<uint8_t>(c, kAiLock) = 1;    // passive: no behaviour, the host decides
    F<uint8_t>(c, kKeepAlive) = 1; // we own the lifetime, not the tile streaming
    if (m.mate)
        F<uint8_t>(c, kInvuln) = 1; // BUG-1649: never hurt or eat another player's mate
    // BUG-1832: EatFood chooses the next bite by level, even when the size is already correct.
    if (g_fix_plant_shrink && !m.died && !F<uint8_t>(c, kDying) && !F<uint8_t>(c, kDead) &&
        cell_logic::plant_level_decreased(F<int>(c, kLevel), level)) {
        int type, ai;
        if (res_types(c, &type, &ai) && type == 3)
            F<int>(c, kLevel) = level;
    }
    F<float>(c, kSize) = size;
    F<float>(c, kTargetSize) = size;
    if (!m.died || F<uint8_t>(c, kDying) || F<uint8_t>(c, kDead)) {
        F<int>(c, kHp) = m.hp;
        return;
    }
    // Delay the lethal HP write together with KillCell. Only the host spawns loot.
    defer_mirror_death(hidx, m.local, g_mirrors, g_host_of, modes::cell_kill_later,
        [](uint8_t* victim, int hp) {
            if (!is_guest() || !in_cell() || !avatar() || g_solo || not_host_world() ||
                victim == avatar() || modes::cell_is_puppet(victim) || modes::cell_destroy_pending(F<uint32_t>(victim, 0)) ||
                F<uint8_t>(victim, kDying) || F<uint8_t>(victim, kDead))
                return;
            F<int>(victim, kHp) = hp;
            callguard::Hold replay(g_replay);
            o_KillCell(victim, 0, nullptr, false, 6, 0.f);
            g_n.death_replays++;
        });
}

static void create_mirror(uint32_t hidx, uint32_t inst, int level, const uint32_t key[3])
{
    if (!is_guest() || !in_cell() || !avatar() || g_solo || not_host_world())
        return;
    auto it = g_mirrors.find(hidx);
    if (it == g_mirrors.end() || (g_fix_eat_once && g_eaten.has(hidx, H->time_seconds())))
        return; // purged or eaten before the task ran
    auto& m = it->second;
    float own = world_scale();
    if ((m.local && modes::cell_at(m.local)) ||
        (rivals_active() && cell_rivals_logic::scale_diverged(m.scale, own)))
        return;
    if (cells_live() >= kMirrorCap) {
        g_n.mirror_capped++;
        return;
    }
    float k = m.scale > 0 && own > 0 ? m.scale / own : 1.f;
    const auto p = m.pos;
    uint32_t idx = modes::cell_create({p.x * k, p.y * k, p.z * k}, ref_for(inst), level, key, &m.rot);
    if (uint8_t* c = modes::cell_at(idx)) {
        if (m.local && g_fix_hostof) // the old local cell is gone (BUG-0088)
            g_host_of.erase(m.local);
        m.local = idx;
        g_host_of[idx] = hidx;
        g_mirror_smooth_rot[hidx] = m.rot; // B10.6: snap on mirror spawn
        g_n.created++;
        g_n.cells_peak = std::max(g_n.cells_peak, cells_live());
        apply_mirror(hidx, c, m, m.size * k, level);
    }
}

void guest_state(net::Reader& r)
{
    wire::cell::StateChunk msg;
    if (!msg.read(r))
        return;
    const uint16_t cycle = msg.cycle;
    const uint8_t chunk = msg.chunk, chunks = msg.chunks;
    switch (g_rounds.on_chunk(cycle, chunk, g_fix_purge)) {
    case cell_logic::Rounds::OLD_CHUNK: // overtaken by a newer round: it would start that one again
        g_n.late_chunks++;
        return;
    case cell_logic::Rounds::NEW_ROUND:
        g_cycle_seen.clear();
        break;
    default:
        break;
    }
    double now = H->time_seconds();
    // BUG-0511: the host's world scale after the n cells (63 bytes each), when this host sends it
    float host_scale = 0.f, own_scale = world_scale();
    if (msg.has_scale && std::isfinite(msg.world_scale) && msg.world_scale > 1e-6f && msg.world_scale <= 1e9f)
        host_scale = msg.world_scale;
    if (host_scale > 0.f)
        g_last_host_scale = host_scale;
    // BUG-1552: during Cell Rivals catch-up, extreme host_scale / own_scale divergence (> 3.5x or < 0.28x)
    // over-scales mirrors and purges the guest's pool empty. Switch to the guest's local pool in Cell Rivals
    // (Together own_progress intentionally keeps sharing the host's pool; Cell Rivals warm resume rejects
    // diverged tiers via HostLedger::RejectReason::TierDiverged).
    if (rivals_active() && cell_rivals_logic::should_use_local_pool(true, host_scale, own_scale, g_scale_solo)) {
        if (!g_scale_solo) {
            g_scale_solo = true;
            H->log(M, SK_INFO,
                   "cell_rivals: wscale diverged (host=%.4g own=%.4g ratio=%.4g rivals=%d) -> guest plays local pool to catch up (BUG-1552)",
                   host_scale, own_scale, own_scale > 0.f ? host_scale / own_scale : 0.f, (int)rivals_active());
        }
        if (!g_solo) {
            drop_mirrors_for_scale_solo();
            solo_start();
        }
        return;
    }
    float k = host_scale > 0 && own_scale > 0 ? host_scale / own_scale : 1.f;
    if (k != 1.f)
        g_n.scale_conv++;
    for (const auto& sc : msg.cells) {
        const uint32_t hidx = sc.idx, inst = sc.inst;
        const uint32_t key[3] = {sc.model_key.v[0], sc.model_key.v[1], sc.model_key.v[2]};
        const int level = sc.level;
        const float size = sc.size;
        const net::Vec3 p = sc.pos;
        const net::Vec3 v{sc.vel[0], sc.vel[1], 0.f};
        const net::Quat q = sc.rot;
        const int hp = sc.hp;
        const uint8_t flags = sc.flags;
        if (g_fix_finite && (!pose_finite(p, v.x, v.y, size) || !std::isfinite(q.x) || !std::isfinite(q.y) ||
                             !std::isfinite(q.z) || !std::isfinite(q.w))) {
            if (!g_n.nonfinite_dropped++)
                H->log(M, SK_WARN, "coop: cell: host cell %08X arrived with a pose that is not finite: not mirrored (BUG-0292)", hidx);
            continue; // not in this round: its mirror goes with the round's purge
        }
        if (g_fix_eat_once && g_eaten.has(hidx, now)) {
            g_n.eaten_skipped++; // BUG-0636: we ate it, the host's state has not dropped it yet
            continue;
        }
        g_cycle_seen.insert(hidx);
        auto& m = g_mirrors[hidx];
        m.pos = p; m.vel = v; m.rot = q; m.size = size; m.hp = hp; m.seen = now;
        m.died = (flags & 3) != 0;
        m.product = (flags & 4) != 0; // BUG-0958
        m.own_product = (flags & 8) != 0; // BUG-1513
        m.mate = (flags & cell_logic::kStateFlagMate) != 0; // BUG-1649: partner's mate copy or host's mate
        uint8_t cowner = 0;
        if (m.product && cell_rivals_logic::decode_cloud_owner_flags(flags, &cowner))
            g_mirror_cloud_owner[hidx] = cowner;
        else
            g_mirror_cloud_owner.erase(hidx);
        m.scale = host_scale; // the pose stays in the host's scale; drawn in ours
        if (uint8_t* c = m.local ? modes::cell_at(m.local) : nullptr) {
            apply_mirror(hidx, c, m, size * k, level);
        } else {
            modes::cell_create_later(hidx, [hidx, inst, level, key] {
                create_mirror(hidx, inst, level, key);
            });
        }
    }
    g_n.cells_peak = std::max(g_n.cells_peak, cells_live());
    if (chunk + 1 < chunks)
        return;
    // The host no longer has these: remove the mirrors. Only after a round of which every chunk
    // arrived (the state is unreliable): a lost or late chunk deleted its 14 cells here, and they
    // came back 0.1 s later as new cells (BUG-0032). Mirrors not listed for a second go anyway.
    bool complete = g_rounds.complete(chunks, g_fix_purge);
    if (!complete)
        g_n.rounds_partial++;
    for (auto it = g_mirrors.begin(); it != g_mirrors.end();) {
        if (complete ? !g_cycle_seen.count(it->first) : now - it->second.seen > 1.0) {
            if (it->second.local) {
                g_host_of.erase(it->second.local);
                destroy_local(it->second.local);
                g_n.destroyed++;
            }
            g_mirror_cloud_owner.erase(it->first);
            g_mirror_smooth_rot.erase(it->first);
            it = g_mirrors.erase(it);
        } else
            ++it;
    }
    // B10.5: after returning from solo mode (host exited Cell Editor), hold the stray purge briefly until the host
    // has sent a healthy set of nearby mirrors or the grace window expires, so local food does not vanish immediately.
    if (g_post_solo_grace_until > 0.0) {
        uint32_t near_mirrors = 0;
        uint8_t* av = avatar();
        net::Vec3 av_pos = av ? pos_of(av) : net::Vec3{};
        for (const auto& [h, m] : g_mirrors) {
            uint8_t* mc = m.local ? modes::cell_at(m.local) : nullptr;
            if (!mc || F<uint8_t>(mc, kDead) || F<uint8_t>(mc, kDying))
                continue;
            if (!av || net::dist(pos_of(mc), av_pos) <= 45.f)
                near_mirrors++;
        }
        if (!cell_logic::post_solo_purge_ready(now, g_post_solo_grace_until, near_mirrors))
            return;
        g_post_solo_grace_until = 0.0;
    }
    // stray local gameplay cells (spawned before the sync started, loot, ...) do not exist on the host.
    // Not the guest's own mate (G+0x51D4, spawned by its mating call 0xE760F0): it was removed here
    // within a second, so a guest could never reach it and open its own editor.
    std::vector<uint32_t> stray;
    uint32_t mate = mate_idx();
    uint32_t tok = (g_fix_goldie_keep && G() && skg::readable(G() + 0x516C, 4)) ? F<uint32_t>(G(), 0x516C) : 0;
    if (!g_tut_loot.empty()) {
        for (auto it = g_tut_loot.begin(); it != g_tut_loot.end();)
            it = modes::cell_at(*it) ? std::next(it) : g_tut_loot.erase(it);
    }
    if (!g_rivals_local_loot.empty()) {
        for (auto it = g_rivals_local_loot.begin(); it != g_rivals_local_loot.end();)
            it = (now < it->second && modes::cell_at(it->first)) ? std::next(it) : g_rivals_local_loot.erase(it);
    }
    g_n.products_live = 0;
    for_each_cell([&](uint8_t* c, uint32_t idx) {
        if (!g_host_of.count(idx) && !modes::cell_is_puppet(c) && F<uint8_t>(c, 0x110))
            g_n.products_live++; // tests (BUG-0716): our poison clouds and the like
        // BUG-1686: clean up dead/orphaned puppet corpses no longer owned by any active peer
        if (modes::cell_is_puppet(c) && C.puppet_owner && C.puppet_owner(c) < 0) {
            modes::cell_forget_one(c);
            stray.push_back(idx);
            return;
        }
        if (g_fix_goldie_keep && !g_host_of.count(idx)) {
            int ct = 0, ai = 0;
            bool is_tut_token = (tok && idx == tok) || g_tut_loot.count(idx) || (res_types(c, &ct, &ai) && ct == 6);
            if (tutorial_cell(c, idx) || is_tut_token) {
                g_n.goldie_kept++; // BUG-1248 / B10.4: tutorial cells and spawned part token (G+0x516C / type 6)
                return;
            }
        }
        // BUG-1686: protect guest's Rivals local loot (meat drops from local kills / solo PvP) until TTL expires
        if (!g_host_of.count(idx) && g_rivals_local_loot.count(idx))
            return;
        if (!g_host_of.count(idx) && !modes::cell_is_puppet(c) && idx != mate)
            stray.push_back(idx);
    });
    for (uint32_t idx : stray) {
        destroy_local(idx);
        g_n.purged++;
    }
}

// BUG-0299: our own cell back at its last finite position, its soft-body particles on a small ring
// around it and at rest (their old positions are NaN too)
static net::Vec3 g_own_good;
bool g_own_good_set;
// BUG-0307: the heal of BUG-0299 fixed the position and the particles' positions and velocities only.
// A NaN left in the rotation / shape matrices, the size or the particles' goal offsets (the rest shape
// of the shape matching) made the next soft-body step NaN again: the own cell went NaN 26 times in
// 6 minutes in lab 20261030-104149. Now every non-finite field is repaired, and any non-finite field (not only
// the position) starts the heal.
static float g_own_good_size = 0.5f, g_own_good_tsize = 0.5f, g_own_good_mass = 1.f, g_own_good_imass = 1.f;
// A soft body's particles on a ring of 0.4 x its size about `p` (at rest), its centre there; the goal offsets of the
// shape matching too when they are not finite. The own cell's heal (BUG-0299 / BUG-0307) and a mirror's (BUG-1006).
static void soft_ring(uint8_t* a, const net::Vec3& p)
{
    float r = std::isfinite(F<float>(a, kSize)) ? std::clamp(F<float>(a, kSize) * 0.4f, 0.05f, 5.f) : 0.3f;
    int n = F<int>(a, 0x250);
    uint8_t* parts = G() ? F<uint8_t*>(G(), 0x4108) : nullptr;
    if (F<uint32_t>(a, 0x248) && parts && n > 1 && n <= 64)
        for (int i = 0; i < n; i++) {
            uint32_t k = F<uint32_t>(a, 0x254 + 4 * i);
            if (k >= 1500)
                continue;
            auto* q = (float*)(parts + 4 + 12 * (size_t)k);
            auto* v = (float*)(parts + 0x4654 + 12 * (size_t)k);
            float ang = 6.2831853f * (float)i / (float)n;
            q[0] = p.x + r * std::cos(ang);
            q[1] = p.y + r * std::sin(ang);
            q[2] = p.z;
            v[0] = v[1] = v[2] = 0;
            auto* goal = (float*)(parts + 0x11944 + 12 * (size_t)k); // the rest offset of the shape matching
            if (!fin(goal, 3)) {
                goal[0] = r * std::cos(ang);
                goal[1] = r * std::sin(ang);
                goal[2] = 0;
            }
        }
    auto* pos = (float*)(a + 0x4C);
    auto* prev = (float*)(a + 0x84);
    pos[0] = prev[0] = p.x;
    pos[1] = prev[1] = p.y;
    pos[2] = prev[2] = p.z;
    F<uint16_t>(a, 0x48) |= 4;
    F<uint16_t>(a, 0x4A)++;
}

// BUG-1006: a mirror whose own soft body went NaN in our cell step (its particles, its centre, its fit) is rebuilt at
// the host's pose: guest_tick moved it by `want - pos` (NaN for every particle) and h_Soft turned it by an angle from
// its NaN matrix, so it stayed NaN for good (and a NaN mirror makes the own cell NaN through their contacts, BUG-0292).
// Off: no repair (the old path). The switch is defined at h_Soft.
static bool heal_mirror(uint8_t* c, const net::Vec3& want, float size)
{
    unsigned mask = cell_nonfinite(c);
    if (!g_fix_mirror_nan_heal || !mask || !views::finite_pos(want))
        return false;
    if (mask & NF_SIZE) {
        float sz = std::isfinite(size) && size > 0 ? size : 0.5f;
        F<float>(c, kSize) = sz;
        F<float>(c, kTargetSize) = sz;
    }
    if (mask & NF_MASS) {
        F<float>(c, 0xB8) = 1.f;
        F<float>(c, 0xBC) = 1.f;
    }
    static const float id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    if (mask & NF_ROT)
        memcpy(c + kRot, id, sizeof id); // the host's matrix is written right after
    if (mask & NF_SHAPE)
        memcpy(c + 0x24, id, sizeof id);
    if (mask & NF_ACC) {
        auto* acc = (float*)(c + 0x1C4);
        acc[0] = acc[1] = acc[2] = 0;
    }
    soft_ring(c, want);
    stop_at(c, want);
    if (g_n.mirror_nan_heals++ < 20)
        H->log(M, SK_WARN, "coop: cell: mirror c%u had non-finite fields 0x%X: rebuilt at the host's pose (%.1f %.1f) (BUG-1006)",
               F<uint32_t>(c, 0), mask, want.x, want.y);
    return true;
}

void heal_own(uint8_t* a, const net::Vec3& me, bool bad)
{
    unsigned mask = cell_nonfinite(a);
    if (!bad && !mask) {
        g_own_good = me;
        g_own_good_set = true;
        g_own_good_size = F<float>(a, kSize);
        g_own_good_tsize = F<float>(a, kTargetSize);
        g_own_good_mass = F<float>(a, 0xB8);
        g_own_good_imass = F<float>(a, 0xBC);
        return;
    }
    if (!g_own_good_set)
        return;
    const net::Vec3 p = !bad ? me : g_own_good;
    if (mask & NF_SIZE) {
        F<float>(a, kSize) = g_own_good_size;
        F<float>(a, kTargetSize) = g_own_good_tsize;
    }
    if (mask & NF_MASS) {
        F<float>(a, 0xB8) = g_own_good_mass;
        F<float>(a, 0xBC) = g_own_good_imass;
    }
    if (mask & NF_ROT) {
        static const float id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        memcpy(a + kRot, id, sizeof id);
        F<uint16_t>(a, 0x48) |= 2;
    }
    if (mask & NF_SHAPE) {
        static const float id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        memcpy(a + 0x24, id, sizeof id);
    }
    soft_ring(a, p);
    stop_at(a, p);
    if (!g_n.nan_heals++ || (mask && g_n.nan_heals <= 20))
        H->log(M, SK_WARN, "coop: cell: our own cell went back to its last finite position (%.1f %.1f), non-finite fields 0x%X (BUG-0299, BUG-0307)",
               p.x, p.y, mask);
}

// BUG-0352: after a world load the guest's cell starts at the pool's start, and only an own-cell
// rebuild (creations.cpp apply_own_cell -> join_partner) moved it to the host: a load without one
// (every load after the first of a session, BUG-0349) left it up to 130 m away, outside the host's
// tiles. Every new own avatar (a load, an editor, a rebuild) now goes next to the host once the host's
// cell is known here (its state says the same place), at most 30 s after the avatar appeared.
uint32_t g_join_avatar;    // the avatar index this was decided for
double g_join_since = -1;  // when that avatar appeared (-1: decided)
double g_join_check = -1;  // when to check that the move held
static net::Vec3 g_join_to;       // where it was put
int g_join_tries;
static void join_after_load(double now)
{
    uint32_t idx = avatar_idx();
    if (idx != g_join_avatar) {
        g_join_avatar = idx;
        g_join_since = now;
        g_join_check = -1;
        g_join_tries = 0;
        if (uint8_t* a0 = avatar(); a0 && !F<uint8_t>(a0, kDead) && !F<uint8_t>(a0, kDying) && F<int>(a0, kHp) > 0)
            grant_spawn_invuln(a0, now, cell_logic::kSpawnInvulnSec); // BUG-2254: fresh avatar after RebuildLevel / load
    }
    uint8_t* a = avatar();
    if (!a)
        return;
    if (g_join_check >= 0 && now >= g_join_check) { // the game's hatch can put the cell back at the start
        g_join_check = -1;
        if (net::dist(pos_of(a), g_join_to) > 15.f && g_join_tries < 3)
            g_join_since = now - 2.0; // again
    }
    if (g_join_since < 0 || now - g_join_since < 2.0)
        return;
    if (now - g_join_since > 30.0) {
        g_join_since = -1; // the host never showed up here: leave it
        return;
    }
    net::Vec3 at;
    float d = -1;
    // not during the hatch (the game's input lock after a load or a rebuild), not knocked out, and
    // only once the host's state is here
    if (F<uint8_t>(a, kDying) || g_downed || coop_ui::input_lock_now() > 0 || nearest_partner(1e9f, &at, &d).empty())
        return;
    if (!spawn_spot(&at, &d, false, 2.5f, 1.f)) // BUG-0792: d is the host's distance with the fix
        return;
    g_join_since = -1;
    if (d < 15.f && !(g_fix_spawn_slots && crowded(a, 2.f)))
        return;
    g_join_to = at;
    stop_at(a, g_join_to);
    grant_spawn_invuln(a, now, cell_logic::kSpawnInvulnSec); // BUG-2254: 3 s spawn invuln after teleport to Host
    g_join_tries++;
    g_join_check = now + 3.0;
    g_n.joins_load++;
    H->log(M, SK_INFO, "cell: our new cell joined the host (%.0f m away after the load, try %d)", d, g_join_tries);
}

void guest_tick(double now)
{
    join_after_load(now);
    flush_food();
    own_probe("guest tick");
    shared_parts_scan(now);
    // BUG-0292 diagnostics: the moment our own cell's position stops being finite, and what was near
    static bool own_bad;
    if (uint8_t* a = avatar()) {
        net::Vec3 me = pos_of(a);
        bool bad = !views::finite_pos(me);
        if (bad && !own_bad) {
            size_t odd = 0;
            for (auto& [hidx, m] : g_mirrors)
                odd += !pose_finite(m.pos, m.vel.x, m.vel.y, m.size);
            H->log(M, SK_WARN, "coop: cell: our own cell's position is not finite (BUG-0292): %u mirrors, %u of them with a pose that is not finite, %u dropped so far",
                   (unsigned)g_mirrors.size(), (unsigned)odd, g_n.nonfinite_dropped);
        }
        own_bad = bad;
        heal_own(a, me, bad);
    }
    float rot_dt = (g_guest_rot_last > 0.0) ? (float)std::clamp(now - g_guest_rot_last, 0.0, 0.1) : (1.f / 60.f);
    g_guest_rot_last = now;
    for (auto& [hidx, m] : g_mirrors) {
        uint8_t* c = m.local ? modes::cell_at(m.local) : nullptr;
        if (!c)
            continue;
        double age = std::min(now - m.seen, 0.5);
        net::Vec3 want{m.pos.x + m.vel.x * (float)age, m.pos.y + m.vel.y * (float)age, m.pos.z};
        // BUG-0511: in our world scale now (it moves for ~3 s after a level change, at another moment
        // than the host's)
        float own = m.scale > 0 ? world_scale() : 0.f;
        if (rivals_active() && cell_rivals_logic::scale_diverged(m.scale, own))
            continue; // BUG-1552: never over-scale mirrors during extreme Cell Rivals scale divergence
        float k = own > 0 ? m.scale / own : 1.f;
        want.x *= k;
        want.y *= k;
        want.z *= k;
        net::Vec3 cur = pos_of(c);
        bool snap_rot = false;
        int n = F<int>(c, 0x250);
        if (F<uint32_t>(c, 0x248) && n > 1) {
            // a soft body (docs/re/cell.md 6): +0x4C and +0x90 are the mean of its particles, writes
            // to them alone are undone, and a centre written away from its particles blew the body
            // up (mirrors flew off to 1e10 m on the guest). Move the particles with it and keep them
            // still: the pose is the host's, extrapolated along its velocity.
            if (heal_mirror(c, want, m.size * k) || net::dist(cur, want) > 3.f)
                snap_rot = true;
            modes::cell_move(c, want, true);
            auto* acc = (float*)(c + 0x1C4);
            acc[0] = acc[1] = acc[2] = 0;
            g_n.soft_moves++;
        } else if (F<uint32_t>(c, 0x248) && n == 1 && F<int>(c, 0x24C) >= 1) {
            // a mirror whose soft body we freed (BUG-0355): placed as a soft one is (the
            // host's pose, at rest), not steered by velocity into the cells around it
            if (net::dist(cur, want) > 3.f)
                snap_rot = true;
            set_pos(c, want);
            auto* v = (float*)(c + kVel);
            v[0] = v[1] = 0.f;
            g_n.bare_moves++;
        } else {
            if (net::dist(cur, want) > 3.f) {
                set_pos(c, want);
                snap_rot = true;
            }
            auto* v = (float*)(c + kVel);
            v[0] = m.vel.x * k + (want.x - cur.x) * 2.f;
            v[1] = m.vel.y * k + (want.y - cur.y) * 2.f;
        }
        // B10.6: smoothly slerp mirror rotation across frames toward the 10 Hz host quaternion (snap only on
        // spawn, teleport, NaN rebuild, or > 170 deg flip inside blend_mirror_rot).
        net::Quat draw_rot = m.rot;
        auto sit = g_mirror_smooth_rot.find(hidx);
        if (!snap_rot && sit != g_mirror_smooth_rot.end()) {
            cell_logic::Quat cq{sit->second.x, sit->second.y, sit->second.z, sit->second.w};
            cell_logic::Quat tq{m.rot.x, m.rot.y, m.rot.z, m.rot.w};
            cell_logic::Quat bq = cell_logic::blend_mirror_rot(cq, tq, rot_dt);
            draw_rot = {bq.x, bq.y, bq.z, bq.w};
        }
        g_mirror_smooth_rot[hidx] = draw_rot;
        modes::quat_to_mat(draw_rot, (float*)(c + kRot));
        F<uint16_t>(c, kFlags) |= 2;
        F<uint8_t>(c, kAiLock) = 1;
    }
    if (g_mirror_smooth_rot.size() > g_mirrors.size() + 64) {
        for (auto it = g_mirror_smooth_rot.begin(); it != g_mirror_smooth_rot.end();)
            it = g_mirrors.count(it->first) ? std::next(it) : g_mirror_smooth_rot.erase(it);
    }
    own_probe("mirror moves");
}
// BUG-0205: the guest's own pool while the host is away (see g_fix_away)
void solo_reset()
{
    if (g_solo_food[0] || g_solo_food[1]) {
        g_n.solo_dropped++;
        trace::ev("eat", "solo dropped", "food kept while the host was away dropped (meat %d plant %d): the stage or "
                  "the session ended first", g_solo_food[0], g_solo_food[1]);
    }
    g_solo = g_solo_owed = false;
    g_solo_food[0] = g_solo_food[1] = 0;
    g_mirror_cloud_owner.clear();
    g_mirror_smooth_rot.clear();
    g_guest_rot_last = 0.0;
    g_post_solo_grace_until = 0.0;
    g_tut_loot.clear();
    g_rivals_local_loot.clear();
    g_local_break = LocalBreakNote{};
    g_last_host_scale = 0.f;
    g_scale_solo = false;
    solo_refill_stop(); // BUG-1408
}

static void solo_start()
{
    if (g_fix_session_reset)
        g_food_q.clear(); // BUG-1002: the host's totals queued before it went away
    // the host's pool is not simulated now: its mirrors become cells of our game, with their AI.
    // Dying and dead ones keep the locks of their death.
    const uint32_t released0 = g_n.solo_released;
    uint32_t released_food = 0;
    for (auto& [h, m] : g_mirrors) {
        uint8_t* c = m.local ? modes::cell_at(m.local) : nullptr;
        if (!c || F<uint8_t>(c, kDying) || F<uint8_t>(c, kDead))
            continue;
        F<uint8_t>(c, kAiLock) = 0;
        F<uint8_t>(c, kKeepAlive) = 0; // the tile streaming owns them again
        g_n.solo_released++;
        int ct = 0, ai = 0;
        if (res_types(c, &ct, &ai) && (ct == 3 || (ct == 2 && ai == 0)))
            released_food++;
    }
    g_mirrors.clear();
    g_host_of.clear();
    g_mirror_cloud_owner.clear();
    g_mirror_smooth_rot.clear();
    g_post_solo_grace_until = 0.0;
    g_touched.clear();
    g_swallowed.clear();
    g_chunk_cd.reset();
    g_chunk_killed.reset();
    g_cycle_seen.clear();
    g_rounds.reset();
    if (g_pend_food) { // not sent yet: kept with the rest
        g_solo_food[g_pend_plant ? 1 : 0] += g_pend_food;
        g_pend_food = 0;
    }
    g_solo = true;
    g_solo_owed = false;
    g_n.solo_times++;
    // BUG-1408 / B10.5: refill refused tiles when released mirrors or edible food cells are sparse
    solo_refill_start_ex(g_n.solo_released - released0, released_food, own_world::elsewhere());
    trace::line("cell", "host away: the guest plays its own pool (%u cells released, %u food)",
                g_n.solo_released - released0, released_food);
}

// the host is back and its pool runs again (its first state or total arrived): what we ate meanwhile
// goes to it as meals; the totals it sends back count them (BUG-0051)
void solo_send()
{
    g_solo_owed = false;
    if (rivals_active() || own_progress::active()) {
        // Cell Rivals and Own Progress track each player's food independently; never flush solo meals into host food.
        g_solo_food[0] = g_solo_food[1] = 0;
        return;
    }
    for (int k = 0; k < 2; k++)
        while (g_solo_food[k] > 0) {
            int n = std::min(g_solo_food[k], 999); // the host refuses one meal of 1000 or more
            g_solo_food[k] -= n;
            wire::cell::FoodGuest fg;
            fg.amount = n;
            fg.plant = k != 0;
            fg.has_meal = true;
            fg.meal = g_meals.sent(n);
            net::Writer w;
            fg.write(w);
            C.sess->send_reliable_to(0, net::MSG_CELL_FOOD, w);
            g_n.solo_sent += n;
            trace::ev("eat", "solo sent", "host back: food +%d %s eaten while it was away sent", n, k ? "plant" : "meat");
        }
    g_solo_food[0] = g_solo_food[1] = 0;
}

void solo_tick()
{
    float own_sc = world_scale();
    if (is_guest() && in_cell() && rivals_active() && g_last_host_scale > 0.f) {
        bool want_scale = cell_rivals_logic::should_use_local_pool(true, g_last_host_scale, own_sc, g_scale_solo);
        // If host was behind guest (host_scale < own_scale), MSG_CELL_STATE is paused while g_solo is true;
        // detect host catching up via synced Rivals host food level so guest can seamlessly rejoin host's pool.
        if (rivals_active() && g_scale_solo && want_scale && own_sc > 0.f && g_last_host_scale < own_sc) {
            int own_food = 0;
            const auto& hp = rivals::race_state().players[0];
            if (hp.present && food_total(own_food)) {
                int host_lvl = cell_logic::level_of_food((int)hp.extra);
                int own_lvl = cell_logic::level_of_food(own_food);
                if (host_lvl == own_lvl) {
                    want_scale = false;
                    g_last_host_scale = 0.f;
                }
            }
        }
        if (g_scale_solo && !want_scale) {
            H->log(M, SK_INFO,
                   "cell_rivals: wscale converged (host=%.4g own=%.4g) -> returning to host pool (BUG-1552)",
                   g_last_host_scale, own_sc);
        }
        g_scale_solo = want_scale;
    } else if (g_scale_solo) {
        g_scale_solo = false;
    }
    bool want = is_guest() && in_cell() &&
                ((C.host_away && C.host_away()) || (g_fix_solo_elsewhere && (own_world::elsewhere() || own_world::host_left())) ||
                 g_scale_solo);
    if (want == g_solo)
        return;
    if (want) {
        if (g_scale_solo)
            drop_mirrors_for_scale_solo();
        solo_start();
        return;
    }
    if (is_guest() && in_cell()) { // the host is back: its pool replaces ours at its first state
        g_solo = false;
        solo_refill_stop(); // BUG-1408
        // B10.5: brief grace window before stray purge wipes local food on an empty/partial first post-editor packet
        g_post_solo_grace_until = H ? (H->time_seconds() + cell_logic::kPostSoloGraceSec) : 0.0;
        g_solo_owed = !rivals_active() && (g_solo_food[0] || g_solo_food[1]);
        if (rivals_active())
            g_solo_food[0] = g_solo_food[1] = 0;
        trace::line("cell", "host back: the host's pool replaces the guest's at its first state");
    } else if (is_guest() && solo_keep_in_editor())
        return; // BUG-1433: our own editor: the food eaten alone is kept, decided again back in Cell
    else
        solo_reset();
}

} // namespace cellsync
