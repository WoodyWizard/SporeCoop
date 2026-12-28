// Cell: the mate a guest's mating call brings, in the host's game (BUG-1246).
//
// The players' video: the guest called a mate ("do you see the male? on the left"), the host swam right next to it and
// saw nobody. The mating call (0xE760F0, docs/re/cell.md section 12) makes the mate in the caller's own pool
// (G+0x51D4); the Cell pool goes only host -> guests (MSG_CELL_STATE), so a guest's mate existed in the guest's game
// alone. On (`cell.partner_mate`): a guest sends its mate's pose 5 times a second (MSG_CELL_MATE kind 0, and kind 1 when
// it is gone); the host keeps a passive copy of it in its pool (no behaviour, invulnerable, its lifetime ours, never the
// host's own mate) at that pose, and sends it to the other guests as one of its cells, never back to its owner. The
// meeting and the editor stay the owner's (its own game). Off: the mate is the caller's game's only (0.7.15).
#include "cellsync_internal.h"
#include "cell_rivals_logic.h"

namespace cellsync {

bool cell_singletons_ready();

// BUG-1246 (cell.partner_mate retired in 0.8.15): mirror a guest's mating-call mate in the host's game too.

namespace {
constexpr double kMateSend = 0.2;  // guest: pose sends per second: 5
constexpr double kMateStale = 2.0; // host: a copy without a pose for this long goes

double g_mate_sent_at = -100;
bool g_mate_was = false;           // guest: the last send had a live mate
unsigned g_mate_sent, g_mate_gone_sent;

struct MateCopy {
    uint32_t local = 0; // the copy's pool index here (0: none yet)
    net::Vec3 pos{}, vel{};
    net::Quat rot{};
    float size = 0, scale = 0;
    uint32_t inst = 0, key[3] = {};
    int level = 0;
    double seen = 0;
};
std::unordered_map<int, MateCopy> g_copies; // host: player -> the copy of its mate
std::unordered_map<int, cell_logic::MatingCallWave> g_call_waves; // P0-06: active partner call waves (+0x18B/+0x18C)
unsigned g_copies_made, g_copies_gone, g_poses_in;

void* ref_for_inst(uint32_t inst)
{
    return inst && a_RefCreate ? skg::cdecl_call<void*>(a_RefCreate, inst, (void*)a_Serializer) : nullptr;
}

void drop_copy(MateCopy& m, const char* why, int id)
{
    if (m.local && in_cell() && modes::cell_at(m.local))
        destroy_local(m.local);
    if (m.local) {
        g_copies_gone++;
        H->log(M, SK_INFO, "cell: player %d's mate copy %08X removed: %s (BUG-1246)", id, m.local, why);
    }
    m.local = 0;
}
} // namespace

unsigned g_mate_elsewhere_refused; // host (BUG-1507): poses of a guest that plays another world
unsigned g_mate_elsewhere_held;    // guest (BUG-1507): poses not sent while we play another world

// host: the pool index of the copy of player `id`'s mate (0: none); is `idx` a copy of anyone's mate
uint32_t mate_copy_of(int id)
{
    auto it = g_copies.find(id);
    return it != g_copies.end() ? it->second.local : 0;
}
bool is_mate_copy(uint32_t idx)
{
    for (auto& [id, m] : g_copies)
        if (m.local && m.local == idx)
            return true;
    return false;
}

// CELL-3 (BUG-1432): the copy was protected by +0x111 alone, which the game's lethal bite (Bite -> BreakOrSwallow),
// a mouth's chunks (EatChunk, KillIfDead) and a swallow do not ask (docs/re/cell.md#cell-guest-hit-game): the host's
// own cell, its NPCs and the other guests (MSG_CELL_HIT / MSG_CELL_EAT) killed it, every kill dropped the game's meat and
// mate_in made it again 0.2 s later (free meat again and again), and the guest's mate died on the host only. On: the
// copy is a picture like a partner's puppet: no collision pair, no damage, no death, no swallow, a guest's hit or kill
// on it refused. Off: 0.7.16.
static bool g_fix_mate_copy_safe = true;
COOP_FIX("cell.mate_copy_safe", "BUG-1432", g_fix_mate_copy_safe,
         "cell: the copy of a partner's mate cannot be bitten, eaten or killed in the host's game (it gave free meat again and again)");
unsigned g_mate_copy_refused; // tests: attacks on a copy refused
bool mate_copy_cell(const uint8_t* c)
{
    if (!g_fix_mate_copy_safe || !c || !in_cell())
        return false;
    uint32_t idx = F<uint32_t>((uint8_t*)c, 0);
    if (is_host())
        return !g_copies.empty() && is_mate_copy(idx);
    if (is_guest()) {
        auto it = g_host_of.find(idx);
        if (it == g_host_of.end())
            return false;
        auto m = g_mirrors.find(it->second);
        return m != g_mirrors.end() && m->second.mate;
    }
    return false;
}
bool mate_copy_refuse(const uint8_t* c)
{
    // The native damage, chunk and swallow hooks all pass here before touching the target.
    if (c && in_cell() && modes::cell_destroy_pending(F<uint32_t>((uint8_t*)c, 0)))
        return true;
    if (!mate_copy_cell(c))
        return false;
    g_mate_copy_refused++;
    return true;
}

static bool is_mirror_mate_cell(uint8_t* c)
{
    if (!c || !is_guest() || g_solo || g_mirrors.empty() || !skg::readable(c, 4))
        return false;
    auto it = g_host_of.find(F<uint32_t>(c, 0));
    if (it == g_host_of.end())
        return false;
    auto mit = g_mirrors.find(it->second);
    return mit != g_mirrors.end() && mit->second.mate;
}

static uint8_t* guest_mate_mirror_of(int pid)
{
    if (!is_guest() || g_solo || g_mirrors.empty())
        return nullptr;
    uint8_t* pc = puppet_cell(pid);
    const uint32_t want_key = (pc && skg::readable(pc, kModelKey + 4)) ? F<uint32_t>(pc, kModelKey) : 0u;
    const net::Vec3 ppos = pc ? pos_of(pc) : net::Vec3{};
    uint8_t* best_match = nullptr;
    float best_dist = 1e30f;
    uint8_t* sole_mate = nullptr;
    int mate_count = 0;
    for (const auto& [hidx, m] : g_mirrors) {
        if (!m.mate || !m.local)
            continue;
        uint8_t* mc = modes::cell_at(m.local);
        if (!mc || !skg::readable(mc, 0x24C) || F<uint8_t>(mc, kDead) || F<uint8_t>(mc, kDying))
            continue;
        mate_count++;
        sole_mate = mc;
        if (want_key != 0 && F<uint32_t>(mc, kModelKey) == want_key) {
            float d = pc ? net::dist(pos_of(mc), ppos) : 0.f;
            if (!best_match || (std::isfinite(d) && d < best_dist)) {
                best_match = mc;
                best_dist = std::isfinite(d) ? d : best_dist;
            }
        }
    }
    if (best_match)
        return best_match;
    return (mate_count == 1 && want_key == 0) ? sole_mate : nullptr;
}

// VA-P1-12: UpdateCallWave (verified EP1 0x00E63BF0) chooses "cell_call_mate" and clamps the wave onto
// the screen-edge ellipse (0x00E5BD30) whenever *pCell != G->mAvatarCellIndex. Temporarily alias
// G->mAvatarCellIndex for partner puppets, Host mate copies, and Guest mate mirrors so partner call waves
// render at world position without hijacking the local player's screen edge (local own mate stays clamped).
UpdateCallWave_t o_UpdateCallWave;
void SK_CDECL h_UpdateCallWave(uint8_t* pCell, int effKind, int* pEffect, uint16_t* xform, uint8_t create)
{
    if (!o_UpdateCallWave)
        return;
    uint8_t* g = in_cell() ? G() : nullptr;
    const bool is_pup = pCell && modes::cell_is_puppet(pCell);
    const bool is_mcopy = pCell && mate_copy_cell(pCell);
    const bool is_mmir = pCell && is_mirror_mate_cell(pCell);
    if (g && pCell && skg::readable(g + 0x411C, 4) && skg::readable(pCell, 4) &&
        cell_logic::should_alias_call_wave_as_avatar(true, create != 0, is_pup, is_mcopy, is_mmir)) {
        const uint32_t saved_av = F<uint32_t>(g, 0x411C);
        const uint32_t cid = F<uint32_t>(pCell, 0);
        const bool use_ledger = game::lend_ledger_on();
        size_t mark = 0;
        if (use_ledger)
            mark = game::swap_open(game::swap_undo_u32, g + 0x411C, (uintptr_t)saved_av, "cell call wave avatar");
        F<uint32_t>(g, 0x411C) = cid;
        o_UpdateCallWave(pCell, effKind, pEffect, xform, create);
        F<uint32_t>(g, 0x411C) = saved_av;
        if (use_ledger)
            game::swap_close(mark, 1);
        return;
    }
    o_UpdateCallWave(pCell, effKind, pEffect, xform, create);
}

static void play_partner_call_wave(int pid)
{
    if (!in_cell())
        return;
    float anim_dur = 0.f;
    if (uint8_t* pc = puppet_cell(pid)) {
        if (F<uint32_t>(pc, 0x248)) {
            if (cell_singletons_ready() && a_CellPlayAnim)
                anim_dur = skg::cdecl_call<float>(a_CellPlayAnim, pc, 0, 0x43, F<int>(pc, 0x1B0));
            F<uint8_t>(pc, 0x18B) = 1;
            if (F<int>(pc, 0x18C) == 0)
                F<int>(pc, 0x18C) = 0x43;
        }
    }
    if (is_host()) {
        if (uint32_t midx = mate_copy_of(pid))
            if (uint8_t* mc = modes::cell_at(midx))
                F<uint8_t>(mc, 0x18B) = 1;
    } else if (uint8_t* mc = guest_mate_mirror_of(pid)) {
        if (F<uint32_t>(mc, 0x248) != 0)
            F<uint8_t>(mc, 0x18B) = 1;
    }
    if (H)
        g_call_waves[pid] = cell_logic::MatingCallWave::start(H->time_seconds(), anim_dur);
}

// P0-05, P0-06 & VA-P1-12: re-assert Host mate copy kAiLock (+0x16C) and active mating call heart wave flags
// (+0x18B for 4 s caller / 8 s mate on both Host mate copies and Guest mate mirrors, +0x18C = 0x43 during call
// anim) right after FUN_00e59e80 zeroes [cell+0x16C..+0x1AF], before CellUpdateAnimation and SP::sUpdateGfx read them.
void mate_reassert_frame_flags(double now)
{
    if (!in_cell())
        return;
    if (is_host() && !g_copies.empty()) {
        for (const auto& [id, m] : g_copies) {
            uint8_t* mc = m.local ? modes::cell_at(m.local) : nullptr;
            if (mc && skg::readable(mc, kAiLock + 1))
                F<uint8_t>(mc, kAiLock) = 1;
        }
    }
    if (g_call_waves.empty())
        return;
    for (auto it = g_call_waves.begin(); it != g_call_waves.end();) {
        if (it->second.expired(now)) {
            it = g_call_waves.erase(it);
            continue;
        }
        const int pid = it->first;
        const auto& w = it->second;
        if (w.caller_wave_active(now)) {
            if (uint8_t* pc = puppet_cell(pid);
                pc && skg::readable(pc, 0x24C) && F<uint32_t>(pc, 0x248) != 0 &&
                !F<uint8_t>(pc, kDead) && !F<uint8_t>(pc, kDying)) {
                F<uint8_t>(pc, 0x18B) = 1;
                if (w.caller_anim_active(now) && F<int>(pc, 0x18C) == 0)
                    F<int>(pc, 0x18C) = 0x43;
            }
        }
        if (w.mate_wave_active(now)) {
            uint8_t* mc = nullptr;
            if (is_host()) {
                if (uint32_t midx = mate_copy_of(pid))
                    mc = modes::cell_at(midx);
            } else {
                mc = guest_mate_mirror_of(pid);
            }
            if (mc && skg::readable(mc, 0x24C) && F<uint32_t>(mc, 0x248) != 0 &&
                !F<uint8_t>(mc, kDead) && !F<uint8_t>(mc, kDying))
                F<uint8_t>(mc, 0x18B) = 1;
        }
        ++it;
    }
}

void mate_send_call_wave()
{
    if (!C.sess || !C.sess->connected() || !in_cell())
        return;
    if (is_guest() && not_host_world())
        return;
    net::Writer w;
    w.u8(2);
    w.u8(C.sess->my_id());
    if (is_host())
        C.sess->broadcast_reliable(net::MSG_CELL_MATE, w);
    else
        C.sess->send_reliable_to(0, net::MSG_CELL_MATE, w);
}

void send_cell_interact(uint8_t sub_kind, uint32_t hidx, uint32_t part_a, uint32_t part_b,
                        const float hit_pos[3], const float normal[3])
{
    if (!is_guest() || !C.sess || !C.sess->connected() || !in_cell() || not_host_world())
        return;
    net::Writer w;
    w.u8(3);
    w.u8(sub_kind);
    w.u32(hidx);
    w.u32(part_a);
    w.u32(part_b);
    for (int i = 0; i < 3; i++)
        w.f32(hit_pos && std::isfinite(hit_pos[i]) ? hit_pos[i] : 0.f);
    for (int i = 0; i < 3; i++)
        w.f32(normal && std::isfinite(normal[i]) ? normal[i] : 0.f);
    w.f32(world_scale());
    C.sess->send_reliable_to(0, net::MSG_CELL_MATE, w);
}

static void create_mate(int from)
{
    if (!is_host() || !in_cell() || !avatar() || !net::is_player(*C.sess, (uint8_t)from) ||
        (g_fix_elsewhere_spend && own_world::peer_elsewhere((uint8_t)from)))
        return;
    auto it = g_copies.find(from);
    if (it == g_copies.end())
        return; // a gone message or a disconnect overtook the pose
    auto& m = it->second;
    float own = world_scale();
    if (m.local || H->time_seconds() - m.seen > kMateStale || cell_rivals_logic::scale_diverged(m.scale, own))
        return;
    float k = m.scale > 0 && own > 0 ? m.scale / own : 1.f;
    uint32_t idx = modes::cell_create({m.pos.x * k, m.pos.y * k, m.pos.z * k}, ref_for_inst(m.inst), m.level, m.key, &m.rot);
    if (uint8_t* c = modes::cell_at(idx)) {
        m.local = idx;
        F<uint8_t>(c, kAiLock) = 1;    // passive: the owner's game moves it
        F<uint8_t>(c, kKeepAlive) = 1; // its lifetime is ours, not the tile streaming's
        F<uint8_t>(c, kInvuln) = 1;    // nobody here eats a partner's mate
        F<float>(c, kSize) = F<float>(c, kTargetSize) = m.size * k;
        g_copies_made++;
        H->log(M, SK_INFO, "cell: player %d's mate is in our pool now as %08X (model %08X, BUG-1246)", from, idx, m.key[0]);
    }
}

// host/guest: MSG_CELL_MATE (kind 0/1: guest mate copy; kind 2: mating call heart wave; kind 3: ExecuteInteraction relay)
void mate_in(int from, net::Reader& r)
{
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    if (kind == 2) { // BUG-1656: mating call acoustic heart wave
        uint8_t pid = r.u8();
        if (!r.ok())
            return;
        if (is_host()) {
            if (from == 0 || pid != (uint8_t)from)
                return;
            net::Writer w;
            w.u8(2);
            w.u8(pid);
            C.sess->broadcast_reliable(net::MSG_CELL_MATE, w, from);
            play_partner_call_wave(pid);
        } else if (is_guest() && from == 0 && C.sess && pid != C.sess->my_id()) {
            play_partner_call_wave(pid);
        }
        return;
    }
    if (kind == 3) { // BUG-1656: guest ExecuteInteraction relay (0x06 spike bud, 0x14 epic weak part, 0x15 special grab)
        if (!is_host() || from <= 0 || !in_cell() || guest_knocked_out((uint32_t)from))
            return;
        uint8_t sub_kind = r.u8();
        uint32_t hidx = r.u32();
        uint32_t part_a = r.u32();
        uint32_t part_b = r.u32();
        float hit_pos[3], normal[3];
        for (int i = 0; i < 3; i++)
            hit_pos[i] = r.f32();
        for (int i = 0; i < 3; i++)
            normal[i] = r.f32();
        float g_scale = r.f32();
        if (!r.ok())
            return;
        if (g_fix_elsewhere_spend && own_world::peer_elsewhere((uint8_t)from))
            return;
        uint8_t* pc = puppet_cell(from);
        uint8_t* vic = modes::cell_at(hidx);
        if (!pc || !vic || vic == avatar() || modes::cell_is_puppet(vic) || mate_copy_refuse(vic) ||
            (hidx && hidx == mate_idx()) || F<uint8_t>(pc, kDead) || F<uint8_t>(pc, kDying) ||
            F<uint8_t>(vic, kDead) || F<uint8_t>(vic, kDying))
            return;
        if (sub_kind != 0x06 && sub_kind != 0x14 && sub_kind != 0x15)
            return;
        // 0x00E68000 indexes [eax + part_a*72 + 0x40] into a 64-slot part table (0xFFFFFFFF = sentinel).
        if (part_a != 0xFFFFFFFFu && part_a >= 64u)
            return;
        float own_sc = world_scale();
        if (cell_rivals_logic::scale_diverged(g_scale, own_sc))
            return;
        net::Vec3 pc_pos = pos_of(pc);
        net::Vec3 vc_pos = pos_of(vic);
        if (!std::isfinite(pc_pos.x) || !std::isfinite(pc_pos.y) || !std::isfinite(pc_pos.z) ||
            !std::isfinite(vc_pos.x) || !std::isfinite(vc_pos.y) || !std::isfinite(vc_pos.z))
            return;
        float r_pc = F<float>(pc, kSize);
        float r_vic = F<float>(vic, kSize);
        r_pc = (std::isfinite(r_pc) && r_pc > 0.f) ? std::min(r_pc, 50.f) : 1.f;
        r_vic = (std::isfinite(r_vic) && r_vic > 0.f) ? std::min(r_vic, 50.f) : 1.f;
        float max_dist = std::max(25.f, (r_pc + r_vic) * 4.0f + 12.f);
        float d = net::dist(pc_pos, vc_pos);
        if (!std::isfinite(d) || d > max_dist)
            return;
        float k = (g_scale > 0.f && own_sc > 0.f && std::isfinite(g_scale)) ? (g_scale / own_sc) : 1.f;
        float vic_pos[3] = {vc_pos.x, vc_pos.y, vc_pos.z};
        cell_logic::sanitize_interact_vectors(hit_pos, normal, vic_pos, k);
        void* vres = F<void*>(vic, kRes);
        if (!vres)
            return;
        if (sub_kind == 0x06 && a_SpikeBud) {
            // BUG-1705 (CELL-01): Cell_SpikeBud reads [GetData(vic+kRes)+0xCC] without NULL check.
            if (!a_GetData)
                return;
            void* holder = nullptr;
            uint8_t* res = skg::cdecl_call<uint8_t*>(a_GetData, vres, &holder);
            if (holder)
                --F<int>(holder, 0xC);
            if (!res || F<uint32_t>(res, 0xCC) == 0)
                return;
            skg::cdecl_call<void>(a_SpikeBud, pc, vic, part_a, hit_pos, normal, 1.f / 30.f);
        } else if (sub_kind == 0x14 && a_EpicWeakPart) {
            // BUG-1705 (CELL-01): Cell_EpicWeakPart -> 0x00E69F90 dereferences NULL unless vic+kRes matches
            // GetSpecialRes(0x14) with part_b in {6,7} or GetSpecialRes(0x18) with part_b in {8..13}.
            if (!a_GetSpecialRes)
                return;
            void* res14 = skg::cdecl_call<void*>(a_GetSpecialRes, 0x14);
            void* res18 = skg::cdecl_call<void*>(a_GetSpecialRes, 0x18);
            if (!cell_logic::epic_weak_part_valid(vres, res14, res18, part_b))
                return;
            skg::cdecl_call<void>(a_EpicWeakPart, pc, vic, part_a, part_b, normal);
        } else if (sub_kind == 0x15 && a_SpecialGrab) {
            // VA-P2-05: match EP1 0x00E59E50 validation before invoking a_SpecialGrab.
            if (!a_GetSpecialRes)
                return;
            void* res15 = skg::cdecl_call<void*>(a_GetSpecialRes, 0x15);
            if (!cell_logic::special_grab_valid(vres, res15))
                return;
            skg::cdecl_call<bool>(a_SpecialGrab, pc, vic, part_a);
        }
        return;
    }
    if (!is_host() || from <= 0)
        return;
    if (kind == 1) {
        if (auto it = g_copies.find(from); it != g_copies.end()) {
            drop_copy(it->second, "gone in its game", from);
            g_copies.erase(it);
        }
        return;
    }
    if (kind != 0 || !in_cell())
        return;
    if (g_fix_elsewhere_spend && own_world::peer_elsewhere((uint8_t)from)) { // BUG-1507: its mate is in its own world
        g_mate_elsewhere_refused++;
        if (auto it = g_copies.find(from); it != g_copies.end()) {
            drop_copy(it->second, "its player plays another world", from);
            g_copies.erase(it);
        }
        return;
    }
    MateCopy n;
    n.inst = r.u32();
    n.key[0] = r.u32(); n.key[1] = r.u32(); n.key[2] = r.u32();
    const uint8_t raw_level = r.u8();
    n.level = (raw_level == 0xFFu) ? -1 : std::clamp<int>(raw_level, 0, 19); // ERL-08: clamp to [0, 19] / -1 sentinel
    n.size = r.f32();
    n.pos.x = r.f32(); n.pos.y = r.f32(); n.pos.z = r.f32();
    n.vel.x = r.f32(); n.vel.y = r.f32();
    n.rot.x = r.f32(); n.rot.y = r.f32(); n.rot.z = r.f32(); n.rot.w = r.f32();
    n.scale = r.f32();
    if (!r.ok() || !pose_finite(n.pos, n.vel.x, n.vel.y, n.size) || !std::isfinite(n.rot.x) || !std::isfinite(n.rot.y) ||
        !std::isfinite(n.rot.z) || !std::isfinite(n.rot.w) || !std::isfinite(n.scale) || n.scale < 0.f)
        return;
    // EARLY-02: skip spawning/relaying mate copies when the guest's Cell world_scale has diverged
    // wildly from the host's (prevents 15000m soft-body mate copies in 3-4p Cell Rivals).
    float own_sc = world_scale();
    if (cell_rivals_logic::scale_diverged(n.scale, own_sc)) {
        if (auto it = g_copies.find(from); it != g_copies.end()) {
            drop_copy(it->second, "world scale diverged", from);
            g_copies.erase(it);
        }
        return;
    }
    g_poses_in++;
    MateCopy& m = g_copies[from];
    uint32_t keep = m.local;
    m = n;
    m.local = keep;
    m.seen = H->time_seconds();
    if (m.local && !modes::cell_at(m.local))
        m.local = 0; // a level rebuild freed it: made again
    if (!m.local)
        modes::cell_create_later(from, [from] { create_mate(from); });
}

// both, every frame in Cell with an avatar and a session
void mate_tick(double now)
{
    if (is_guest()) {
        uint8_t* m = modes::cell_at(mate_idx());
        bool live = m && !F<uint8_t>(m, kDying) && !F<uint8_t>(m, kDead);
        if (live && not_host_world()) { // BUG-1507: our mate is in our own world, not in the host's
            live = false;
            g_mate_elsewhere_held++;
        }
        if (live && now - g_mate_sent_at >= kMateSend) {
            g_mate_sent_at = now;
            void* ref = F<void*>(m, kRes);
            auto* key = (uint32_t*)(m + kModelKey);
            net::Vec3 p = pos_of(m);
            auto* v = (float*)(m + kVel);
            net::Quat q;
            modes::mat_to_quat((float*)(m + kRot), q);
            net::Writer w;
            w.u8(0);
            w.u32(ref ? *(uint32_t*)ref : 0);
            w.u32(key[0]); w.u32(key[1]); w.u32(key[2]);
            const int lvl = F<int>(m, kLevel);
            w.u8(lvl < 0 ? (uint8_t)0xFFu : (uint8_t)std::clamp(lvl, 0, 19)); // ERL-08: encode -1 as 0xFF, clamp [0, 19]
            w.f32(F<float>(m, kSize));
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            w.f32(v[0]); w.f32(v[1]);
            w.f32(q.x); w.f32(q.y); w.f32(q.z); w.f32(q.w);
            w.f32(world_scale());
            C.sess->send_unreliable_to(0, net::MSG_CELL_MATE, w);
            g_mate_sent++;
            g_mate_was = true;
        } else if (!live && g_mate_was) {
            g_mate_was = false;
            net::Writer w;
            w.u8(1);
            C.sess->send_reliable_to(0, net::MSG_CELL_MATE, w);
            g_mate_gone_sent++;
        }
        return;
    }
    if (!is_host())
        return;
    for (auto it = g_copies.begin(); it != g_copies.end();) {
        MateCopy& m = it->second;
        if (now - m.seen > kMateStale) {
            drop_copy(m, "no pose for 2 s", it->first);
            it = g_copies.erase(it);
            continue;
        }
        uint8_t* c = m.local ? modes::cell_at(m.local) : nullptr;
        if (!c) {
            m.local = 0;
            ++it;
            continue;
        }
        double age = std::min(now - m.seen, 0.5);
        float own = m.scale > 0 ? world_scale() : 0.f;
        if (cell_rivals_logic::scale_diverged(m.scale, own)) {
            drop_copy(m, "world scale diverged", it->first);
            it = g_copies.erase(it);
            continue;
        }
        float k = own > 0 ? m.scale / own : 1.f;
        net::Vec3 want{(m.pos.x + m.vel.x * (float)age) * k, (m.pos.y + m.vel.y * (float)age) * k, m.pos.z * k};
        net::Vec3 cur = pos_of(c);
        if (F<uint32_t>(c, 0x248) && F<int>(c, 0x250) > 1) { // a soft body: moved with its particles (as a mirror)
            modes::cell_move(c, want, true);
            auto* acc = (float*)(c + 0x1C4);
            acc[0] = acc[1] = acc[2] = 0;
        } else {
            if (net::dist(cur, want) > 3.f)
                set_pos(c, want);
            auto* v = (float*)(c + kVel);
            v[0] = m.vel.x * k + (want.x - cur.x) * 2.f;
            v[1] = m.vel.y * k + (want.y - cur.y) * 2.f;
        }
        F<float>(c, kSize) = m.size * k;
        F<float>(c, kTargetSize) = m.size * k;
        modes::quat_to_mat(m.rot, (float*)(c + kRot));
        F<uint16_t>(c, kFlags) |= 2;
        F<uint8_t>(c, kAiLock) = 1;
        F<uint8_t>(c, kKeepAlive) = 1;
        F<uint8_t>(c, kInvuln) = 1;
        ++it;
    }
}

// the Cell pool is gone (the stage left, a load): the copies' indices with it
void mate_forget()
{
    g_copies.clear();
    g_call_waves.clear();
    g_mate_was = false;
}
// a player left / the session ended: its copy goes
void mate_player_left(int id)
{
    g_call_waves.erase(id);
    if (auto it = g_copies.find(id); it != g_copies.end()) {
        drop_copy(it->second, "the player left", id);
        g_copies.erase(it);
    }
}
void mate_session_end()
{
    for (auto& [id, m] : g_copies)
        drop_copy(m, "the session ended", id);
    g_copies.clear();
    g_call_waves.clear();
    g_mate_was = false;
}

std::string mate_status()
{
    std::string o;
    char b[200];
    snprintf(b, sizeof b, " mate_sent=%u mate_gone_sent=%u copies=%u made=%u gone=%u poses_in=%u copy_refused=%u", g_mate_sent,
             g_mate_gone_sent, (unsigned)g_copies.size(), g_copies_made, g_copies_gone, g_poses_in, g_mate_copy_refused);
    o = b;
    for (auto& [id, m] : g_copies) {
        uint8_t* c = m.local ? modes::cell_at(m.local) : nullptr;
        net::Vec3 p = c ? pos_of(c) : net::Vec3{};
        snprintf(b, sizeof b, " copy(player=%d idx=%08X alive=%d gfx=%d at=(%.1f %.1f) model=%08X hp=%d dying=%d)", id, m.local,
                 c ? 1 : 0, c && F<uint32_t>(c, 0x248) ? 1 : 0, p.x, p.y, c ? F<uint32_t>(c, kModelKey) : 0u,
                 c ? F<int>(c, kHp) : 0, c && (F<uint8_t>(c, kDying) || F<uint8_t>(c, kDead)) ? 1 : 0);
        o += b;
    }
    return o;
}

} // namespace cellsync
