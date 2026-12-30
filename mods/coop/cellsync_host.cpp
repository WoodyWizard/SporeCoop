// Cell: the host's side (host_tick and the state it sends, MSG_CELL_STATE); moved out of cellsync.cpp (C8 of
// 0.7.15, BUG-1183).
#include "cellsync_internal.h"
#include "cell_rivals_logic.h"
#include "own_progress.h"
#include "party_difficulty.h"
#include "wire/cell.h"

namespace cellsync {

// ---------------- host ----------------
// BUG-0927: which cells a guest gets (the ones within 120 m of its own cell, its nearest 900) was decided with the
// view centres of the last tile pass (g_views, filled in the PopulateTiles hook). The game runs no tile pass while
// its simulation stands (a caption that waits for its check mark, a cinematic, the pause menu): in the 0.7.12 final
// check's campaign the host stood in a caption for 110 s, a guest swam 100 m on and still got the cells around the
// place it had been at (850 mirrors, none on its screen: 12 % of the host's 159 cells around it). The states are
// sent in every tick, so the centres are taken in every tick (the same registry, views::partners).
// Old (`coop.fix cell.send_centres off`): the tile pass's centres.
bool g_fix_send_centres = true;
COOP_FIX("cell.send_centres", "BUG-0927", g_fix_send_centres, "cell: a guest gets the host's cells around where it is now, also while the host's game stands in a caption, a cinematic or the pause menu (it got the cells around where it was when the host stopped)");
float g_send_centre_lag, g_send_centre_lag_max;
struct SendCell {
    uint8_t* c;
    uint32_t idx;
};
static void send_state(int dest, const std::vector<SendCell>& cells);

// BUG-1309: each guest's round nearest first and paced to what its link carries (cell_logic::LinkPace). Off
// (`coop.fix cell.slow_link off`): every round whole, in pool order, every tick (0.7.16).
bool g_fix_slow_link = true;
COOP_FIX("cell.slow_link", "BUG-1309", g_fix_slow_link, "cell: the host sends each guest its Cell state nearest first and no faster than the guest's link carries (on a slow link the guest kept a quarter of the cells around it, the rest vanished a second after they came)");
struct GuestPace {
    cell_logic::LinkPace pace;
    std::vector<uint32_t> round; // the host indices of the round on its way, nearest first
    size_t next = 0, chunks = 0; // its next chunk, its chunks
    uint16_t cycle = 0;
    double round_at = -1, tick_at = -1;
    uint64_t cell_bytes = 0;     // cell state bytes sent to this guest so far
    double told_at = -1e9;
    uint32_t rounds = 0, ticks_spread = 0;
    std::deque<std::pair<double, size_t>> caps; // the cap of each round of the last 3 s (0: not capped)
};
static std::map<int, GuestPace> g_pace;
static void send_paced(int dest, GuestPace& gp, const std::vector<SendCell>& list, float cx, float cy, double now);

static std::unordered_map<uint32_t, uint32_t> g_cell_hp_scaled; // BUG-2076: host NPC cell idx -> model_key scaled once
LIFECYCLE_STATE(
    "cell.party_hp_scaled", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_cell_hp_scaled.clear(); },
    []() -> size_t { return g_cell_hp_scaled.size(); });

void heal_own(uint8_t* a, const net::Vec3& me, bool bad);
void host_tick(double now)
{
    own_probe("host tick");
    if (uint8_t* a = avatar()) // BUG-0299 on the host too
        heal_own(a, pos_of(a), !views::finite_pos(pos_of(a)));
    uint8_t* s = S();
    if (s && !own_progress::active() && !rivals_active() && now - g_last_food > 0.5) {
        g_last_food = now;
        int32_t food = F<int32_t>(s, 0x1C), plant = F<int32_t>(s, 0x20);
        int32_t extra_plant = cell_logic::clamp_extra_food_counter(F<int32_t>(s, 0x24));
        int32_t extra_meat = cell_logic::clamp_extra_food_counter(F<int32_t>(s, 0x28));
        bool changed = food != g_food_sent || plant != g_plant_sent;
        // Each guest gets the total with the last of its meals in it (BUG-0051), when it changed, and
        // again every 2 s: a guest drops it while it loads or is in an editor, and a newcomer had none
        // until the total changed (BUG-0128). Old (`fix resend 0`): on a change of the total only.
        for (auto& pl : C.sess->players()) {
            if (pl.id == 0)
                continue;
            FoodTx& tx = g_food_tx[pl.id];
            uint32_t ack = g_food_ack.count(pl.id) ? g_food_ack[pl.id] : 0;
            bool extra_changed = extra_plant != tx.extra_plant || extra_meat != tx.extra_meat;
            bool due = g_fix_resend
                           ? food != tx.food || plant != tx.plant || extra_changed || ack != tx.ack || now - tx.at > 2.0
                           : changed || extra_changed || ack != tx.ack;
            if (!due)
                continue;
            tx = {food, plant, extra_plant, extra_meat, ack, now};
            wire::cell::FoodHost msg;
            msg.food = food;
            msg.plant = plant;
            msg.has_ack = true;
            msg.ack = ack; // older guests read the two totals only
            msg.has_pace = true;
            msg.pace = (uint8_t)(C.pace_announce ? C.pace_announce() : 1); // BUG-0510: the party's pace divisor
            // Pass 2C #6: optional trailing post-1000 diet overflow counters (S+0x24/S+0x28); older guests stop before them.
            msg.has_extra = true;
            msg.extra_plant = extra_plant;
            msg.extra_meat = extra_meat;
            net::Writer w;
            msg.write(w);
            C.sess->send_reliable_to(pl.id, net::MSG_CELL_FOOD, w);
        }
        g_food_sent = food;
        g_plant_sent = plant;
    }
    if (now - g_last_send < 0.1)
        return;
    g_last_send = now;
    uint8_t* av = avatar();
    if (!av)
        return;
    net::Vec3 me = pos_of(av);
    using E = SendCell;
    // BUG-0174: each guest gets the cells within 120 m of its own cell (the host populates around it
    // too, h_PopTiles); a guest without a centre yet: around the host.
    std::vector<E> all;
    // BUG-0927: the centres of this tick, not the tile pass's (see g_fix_send_centres)
    views::Set fresh;
    if (g_fix_send_centres) {
        fresh.set_host({me.x, me.y, 0.f});
        views::Centre pc[views::kMaxCentres];
        size_t n = views::partners(modes::kCell, H->time_seconds(), pc, views::kMaxCentres - 1);
        for (size_t i = 0; i < n; i++)
            fresh.add(pc[i].player, {pc[i].pos.x, pc[i].pos.y, 0.f});
        if (g_views.size() > 1 && fresh.size() > 1) { // diagnostics: how far the tile pass's centres are behind
            float worst = 0;
            for (auto& c : fresh.list())
                if (const views::Centre* o = c.player ? g_views.find(c.player) : nullptr)
                    worst = std::fmax(worst, std::hypot(o->pos.x - c.pos.x, o->pos.y - c.pos.y));
            g_send_centre_lag = worst;
            g_send_centre_lag_max = std::fmax(g_send_centre_lag_max, worst);
        }
    }
    const views::Set& vs = g_fix_send_centres ? fresh : g_views;
    bool per_guest = vs.size() > 1;
    const int party_pct = (!rivals_active() && C.sess && C.sess->connected()) ? party::percent_now() : 100;
    for_each_cell([&](uint8_t* c, uint32_t idx) {
        if (modes::cell_destroy_pending(idx) || modes::cell_is_puppet(c) || !F<void*>(c, kRes))
            return;
        // BUG-2076 / CC-29: Scale newly spawned NPC combat cells' HP (hp >= 2; skips 1-HP plants/food specks, mate,
        // mate copies, and Goldie tutorial cells) once on Host; prune dead cells instead of clearing live entries.
        const bool skip_hp_scale = is_mate_copy(idx) || (idx != 0 && idx == mate_idx()) || tutorial_cell(c, idx);
        if (party_pct > 100 && c != av && !skip_hp_scale && !F<uint8_t>(c, kDead) && !F<uint8_t>(c, kDying) &&
            !F<uint8_t>(c, 0x110)) {
            uint32_t mk = F<uint32_t>(c, kModelKey);
            int hp = F<int>(c, kHp);
            if (mk != 0 && hp >= 2) {
                auto it = g_cell_hp_scaled.find(idx);
                if (it == g_cell_hp_scaled.end() || it->second != mk) {
                    if (g_cell_hp_scaled.size() >= 2048) {
                        for (auto pit = g_cell_hp_scaled.begin(); pit != g_cell_hp_scaled.end();) {
                            if (!modes::cell_at(pit->first))
                                pit = g_cell_hp_scaled.erase(pit);
                            else
                                ++pit;
                        }
                    }
                    g_cell_hp_scaled[idx] = mk;
                    int scaled = party::scale_cell_npc_hp(hp, party_pct);
                    if (scaled > hp)
                        F<int>(c, kHp) = scaled;
                }
            }
        }
        net::Vec3 p = pos_of(c);
        if (g_fix_finite && !pose_finite(p, F<float>(c, kVel), F<float>(c, kVel + 4), F<float>(c, kSize))) {
            if (!g_n.nonfinite_sent_skipped++)
                H->log(M, SK_WARN, "coop: cell: host cell %08X has a pose that is not finite: not sent (BUG-0292)", idx);
            return;
        }
        if (per_guest ? !vs.near_any(p.x, p.y, 120.f) && net::dist(p, me) > 120.f : net::dist(p, me) > 120.f)
            return;
        all.push_back({c, idx});
    });
    g_cycle++;
    for (auto& pl : C.sess->players()) {
        if (pl.id == 0)
            continue;
        if (g_fix_send_here && !own_world::peer_here((uint8_t)pl.id)) {
            g_n.send_held++; // BUG-0809
            g_pace.erase(pl.id); // BUG-1309: a round of before is stale when it comes back
            continue;
        }
        const views::Centre* vc = per_guest ? vs.find((uint8_t)pl.id) : nullptr;
        std::vector<E> mine;
        const std::vector<E>* list = &all;
        std::vector<E> not_own; // BUG-1246: the copy of this guest's own mate never goes back to it
        if (uint32_t own = mate_copy_of(pl.id)) {
            for (auto& e : all)
                if (e.idx != own)
                    not_own.push_back(e);
            list = &not_own;
        }
        if (vc) {
            for (auto& e : *list) {
                net::Vec3 p = pos_of(e.c);
                if (std::hypot(p.x - vc->pos.x, p.y - vc->pos.y) <= 120.f)
                    mine.push_back(e);
            }
            list = &mine;
        }
        if (g_fix_slow_link) { // BUG-1309: nearest first (kSendCap of them at most), paced to the guest's link
            send_paced(pl.id, g_pace[pl.id], *list, vc ? vc->pos.x : me.x, vc ? vc->pos.y : me.y, now);
            continue;
        }
        // BUG-0295: at most kSendCap cells per guest, the nearest to it (its pool and the game's
        // broadphase behind it hold ~2048 cells; 4 players together had ~2300 within 120 m)
        if (list->size() > kSendCap) {
            float cx = vc ? vc->pos.x : me.x, cy = vc ? vc->pos.y : me.y;
            std::vector<std::pair<float, size_t>> d;
            d.reserve(list->size());
            for (size_t i = 0; i < list->size(); i++) {
                net::Vec3 p = pos_of((*list)[i].c);
                d.push_back({(p.x - cx) * (p.x - cx) + (p.y - cy) * (p.y - cy), i});
            }
            std::nth_element(d.begin(), d.begin() + kSendCap, d.end());
            std::vector<E> closest;
            closest.reserve(kSendCap);
            for (size_t i = 0; i < kSendCap; i++)
                closest.push_back((*list)[d[i].second]);
            g_n.send_capped++;
            send_state(pl.id, closest);
            continue;
        }
        send_state(pl.id, *list);
    }
}

static uint32_t g_fake_idx, g_fake_inst; // tests (BUG-0455, coop.cell spawn ... <model>)
void set_fake_model(uint32_t idx, uint32_t inst)
{
    g_fake_idx = idx;
    g_fake_inst = inst;
}


// one cell of a MSG_CELL_STATE chunk (63 bytes)
static wire::cell::StateCell make_state_cell(uint8_t* c, uint32_t idx, int dest)
{
    void* ref = F<void*>(c, kRes);
    uint32_t inst = ref ? *(uint32_t*)ref : 0;
    auto* key = (uint32_t*)(c + kModelKey);
    net::Vec3 p = pos_of(c);
    auto* v = (float*)(c + kVel);
    net::Quat q;
    modes::mat_to_quat((float*)(c + kRot), q);
    wire::cell::StateCell sc;
    sc.idx = idx;
    sc.inst = inst;
    sc.model_key = {{g_fake_inst && idx == g_fake_idx ? g_fake_inst : key[0], key[1], key[2]}};
    sc.level = F<int>(c, kLevel);
    sc.size = F<float>(c, kSize);
    sc.pos = p;
    sc.vel[0] = v[0];
    sc.vel[1] = v[1];
    sc.rot = q;
    sc.hp = cell_logic::hp_byte(F<int>(c, kHp)); // a negative hp is 0, not 255 (BUG-0160)
    // flag 4 (BUG-0958): a player's product (+0x110, the clouds of a player's poison part; older guests ignore it)
    // flag 8 (BUG-1513): and the product is the receiver's own (a cloud the host made for its puppet)
    // flags 4..6 (BUG-1552): owner player ID (0..3) of a player's poison cloud for 3-4p Rivals PvP attribution
    bool own = false;
    bool is_prod = F<uint8_t>(c, 0x110) != 0;
    uint8_t cloud_owner = 0;
    if (is_prod) {
        if (auto pc = g_partner_clouds.find(idx); pc != g_partner_clouds.end()) {
            cloud_owner = pc->second;
            if (g_fix_own_cloud && dest > 0)
                own = (cloud_owner == (uint8_t)dest);
        }
    }
    bool is_mate = is_mate_copy(idx) || (idx != 0 && idx == mate_idx()); // BUG-1649: protect host's mate & guest mate copies on all guests
    uint8_t fl = cell_logic::state_flags(F<uint8_t>(c, kDying), F<uint8_t>(c, kDead), is_prod, own, is_mate);
    if (is_prod)
        fl = cell_rivals_logic::encode_cloud_owner_flags(fl, cloud_owner);
    sc.flags = fl;
    return sc;
}

static void send_state(int dest, const std::vector<SendCell>& cells)
{
    double now_s = H->time_seconds();
    if (now_s - g_sent_pruned > 5.0) {
        g_sent_pruned = now_s;
        for (auto it = g_sent_at.begin(); it != g_sent_at.end();)
            it = now_s - it->second.at > 20.0 ? g_sent_at.erase(it) : std::next(it);
    }
    for (auto& e : cells) {
        auto f = g_sent_at.find(e.idx);
        if (f == g_sent_at.end())
            g_sent_at[e.idx] = {now_s, now_s, pos_of(e.c), F<int>(e.c, kLevel), 1};
        else {
            f->second.at = now_s;
            f->second.pos = pos_of(e.c);
            f->second.sends++;
        }
    }
    size_t per = wire::cell::kMaxStateCellsPerChunk, chunks = std::max<size_t>(1, (cells.size() + per - 1) / per);
    for (size_t k = 0; k < chunks; k++) {
        wire::cell::StateChunk msg;
        msg.cycle = g_cycle;
        msg.chunk = (uint8_t)k;
        msg.chunks = (uint8_t)chunks;
        size_t from = k * per, to = std::min(cells.size(), from + per);
        msg.cells.reserve(to - from);
        for (size_t i = from; i < to; i++)
            msg.cells.push_back(make_state_cell(cells[i].c, cells[i].idx, dest));
        msg.has_scale = true;
        msg.world_scale = world_scale(); // BUG-0511: the scale these poses are in (a guest without the field stops before it)
        net::Writer w;
        msg.write(w);
        C.sess->send_unreliable_to(dest, net::MSG_CELL_STATE, w);
    }
}

// BUG-1309: a guest's round, nearest first, sent within its link's rate. A new round starts when the last one is
// out (at most one a tick, 10 per second as before): the nearest cells of `list` (kSendCap, and what the rate sends
// in a round span); its chunks go out as the tokens allow, each cell read again when its chunk goes (a cell freed
// meanwhile is not listed, its mirror goes with the round's purge). Unlimited (a link without loss): the whole
// round in this tick, as before but nearest first.
static void send_paced(int dest, GuestPace& gp, const std::vector<SendCell>& list, float cx, float cy, double now)
{
    if (net::Connection* conn = C.sess->conn_to((uint8_t)dest)) {
        if (gp.pace.observe(now, conn->stats.packets_sent, conn->stats.lost, gp.cell_bytes) && now - gp.told_at > 30) {
            gp.told_at = now;
            H->log(M, SK_INFO, "cell: the link to player %d carries less than the Cell state (%.0f %% lost): "
                               "state paced to %.0f KB/s, nearest cells first (BUG-1309)",
                   dest, gp.pace.last_loss * 100.0, gp.pace.rate / 1000.0);
        }
    }
    if (now - g_sent_pruned > 5.0) { // as send_state does
        g_sent_pruned = now;
        for (auto it = g_sent_at.begin(); it != g_sent_at.end();)
            it = now - it->second.at > 20.0 ? g_sent_at.erase(it) : std::next(it);
    }
    gp.pace.refill(gp.tick_at < 0 ? 0.1 : std::min(0.5, now - gp.tick_at));
    gp.tick_at = now;
    constexpr size_t per = 14;
    if (gp.next >= gp.chunks) {
        std::vector<std::pair<float, uint32_t>> d;
        d.reserve(list.size());
        for (auto& e : list) {
            net::Vec3 p = pos_of(e.c);
            d.push_back({(p.x - cx) * (p.x - cx) + (p.y - cy) * (p.y - cy), e.idx});
        }
        size_t n = gp.pace.round_cells(std::min<size_t>(d.size(), kSendCap));
        if (n < d.size())
            std::nth_element(d.begin(), d.begin() + n, d.end());
        d.resize(n);
        std::sort(d.begin(), d.end());
        if (n < list.size())
            g_n.send_capped++;
        gp.round.clear();
        for (auto& [dd, idx] : d)
            gp.round.push_back(idx);
        gp.next = 0;
        gp.chunks = std::max<size_t>(1, (gp.round.size() + per - 1) / per); // an empty round: one empty chunk (all go)
        gp.cycle = g_cycle;
        gp.round_at = now;
        gp.rounds++;
        gp.caps.push_back({now, gp.pace.limited() ? gp.pace.round_cells(kSendCap) : 0});
        while (gp.caps.size() > 1 && gp.caps.front().first < now - 3.0)
            gp.caps.pop_front();
    } else
        gp.ticks_spread++; // a round over more than one tick
    while (gp.next < gp.chunks && gp.pace.may_send()) {
        size_t k = gp.next++;
        wire::cell::StateChunk msg;
        msg.cycle = gp.cycle;
        msg.chunk = (uint8_t)k;
        msg.chunks = (uint8_t)gp.chunks;
        msg.cells.reserve(per);
        for (size_t i = k * per; i < std::min(gp.round.size(), k * per + per); i++) {
            uint32_t idx = gp.round[i];
            uint8_t* c = modes::cell_at(idx);
            if (!c || modes::cell_destroy_pending(idx) || modes::cell_is_puppet(c) || !F<void*>(c, kRes) ||
                (g_fix_finite && !pose_finite(pos_of(c), F<float>(c, kVel), F<float>(c, kVel + 4), F<float>(c, kSize))))
                continue; // gone (or no longer sendable) since the round began
            auto f = g_sent_at.find(idx);
            if (f == g_sent_at.end())
                g_sent_at[idx] = {now, now, pos_of(c), F<int>(c, kLevel), 1};
            else {
                f->second.at = now;
                f->second.pos = pos_of(c);
                f->second.sends++;
            }
            msg.cells.push_back(make_state_cell(c, idx, dest));
        }
        msg.has_scale = true;
        msg.world_scale = world_scale(); // BUG-0511
        net::Writer w;
        w.data.reserve(9 + per * wire::cell::kStateCellBytes);
        msg.write(w);
        C.sess->send_unreliable_to(dest, net::MSG_CELL_STATE, w);
        gp.cell_bytes += w.size() + 4; // + the message header
        gp.pace.spent(w.size() + 4);
    }
}

void pace_forget(int id) { g_pace.erase(id); }
size_t sent_cap(int id)
{
    auto it = g_fix_slow_link ? g_pace.find(id) : g_pace.end();
    if (it == g_pace.end())
        return 0;
    size_t cap = 0;
    for (auto& [t, c] : it->second.caps)
        if (c && (!cap || c < cap))
            cap = c;
    return cap;
}
void pace_reset() { g_pace.clear(); }
std::string pace_status()
{
    std::string out;
    char b[200];
    for (auto& [id, gp] : g_pace) {
        snprintf(b, sizeof b, "pace %d rate=%s%.0f cuts=%u raises=%u loss=%.2f round=%u next=%u rounds=%u spread=%u kb=%.0f\n", id,
                 gp.pace.limited() ? "" : "unlimited:", gp.pace.limited() ? gp.pace.rate : 0.0, gp.pace.cuts, gp.pace.raises,
                 gp.pace.last_loss, (unsigned)gp.round.size(), (unsigned)gp.next, gp.rounds, gp.ticks_spread,
                 gp.cell_bytes / 1000.0);
        out += b;
    }
    return out.empty() ? "pace none\n" : out;
}

} // namespace cellsync
