// Cell stage co-op, "Symbiosis" (docs/09-coop-design.md, RE notes docs/re/cell.md):
//  - one tide pool: the host simulates NPC cells and food, guests show passive mirrors
//    (no local spawning, no local AI) and send their bites / eaten food to the host
//  - food progress is shared (the host keeps the total)
//  - a lethal hit knocks a player out for 10 s (translucent, "KO" countdown seen by everybody);
//    a partner right next to it revives it, otherwise it respawns small next to the partner;
//    health regenerates while a partner is close
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace cellsync {

// BUG-2035: exact DamageCell jump table at 0x00E7AA0C (1=electric->0x0E, 3=poison->0x0F, 5->0x11, else->0x10).
inline int hurt_anim_for_dmg_type(int dmg_type)
{
    switch (dmg_type) {
    case 1: return 0x0E;
    case 3: return 0x0F;
    case 5: return 0x11;
    default: return 0x10;
    }
}

// BUG-2035: format partner KO countdown label ("DOWN Ns" / localized RU) for pfind's single partner arrow.
inline std::string format_downed_partner_tag(float left_s, const char* prefix = "DOWN ", const char* suffix = "s")
{
    if (!std::isfinite(left_s) || left_s <= 0.f)
        return {};
    const int secs = std::max(1, static_cast<int>(std::ceil(left_s)));
    return std::string(prefix ? prefix : "DOWN ") + std::to_string(secs) + (suffix ? suffix : "s");
}

} // namespace cellsync

#ifndef CELLSYNC_PURE_HELPERS_ONLY

#include "view_centres.h"

#include "syncdbg.h"

#include <functional>
#include <optional>
#include <vector>

#include "net/session.h"
#include "sporekit.h"

namespace cellsync {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<std::vector<std::pair<std::string, net::Vec3>>()> partners; // same place
    std::function<void(const std::string&)> notice;
    // a partner's meals added to the shared food here (the DNA cause ledger, dna_ledger.h): `from` the
    // guest whose meal the host applied, 0xFF on a guest (the host's total: some partner's)
    std::function<void(int from, int before, int amount)> food_cause;
    std::function<std::string()> my_name;
    std::function<int(void* cell)> puppet_owner; // host: player id of a puppet cell, -1 if none
    struct Puppet {
        int id;
        std::string name;
        void* cell;
    };
    std::function<std::vector<Puppet>()> puppets; // remote players' cells in our pool
    std::function<bool()> host_away; // guest: the host is away (coop.cpp g_host_away): we play our own pool (BUG-0205)
    // BUG-0510 (dna_pace.h): an own meal's share of the shared food; the host's divisor to send; a
    // guest heard the host's divisor
    std::function<int(int)> pace_meal;
    std::function<int()> pace_announce;
    std::function<void(int)> pace_heard;
};

bool init(const SkHost* host, SkMod* mod, Ctx ctx);
void tick(double now);
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
bool voluntary_leave_cleanup_enabled(); // test switch; other session endings always clean up
bool totals_resend_enabled(); // BUG-0128 switch (coop.pool fix resend): DNA total resent every 2 s too
void on_player_leave(int id); // a remote player left: its knockout and food bookkeeping go
void on_warm_resume_host(uint8_t peer); // BUG-0869: immediately re-sync Cell state and food to a warm-resumed guest
void on_warm_resume_guest();            // BUG-0869: reset round/food queues on guest after warm reconnect ack
void draw_overlay();
void dna_note(const char* when); // BUG-0351: food, spent DNA and the editor budget in the log
int dna_delta_for_food(int before, int after); // BUG-2255: real DNA delta for a Cell food change (0..1000 -> -1 if unavailable)
int editor_budget();
bool spent_dna(int& v);           // W1: cCellSerializableData +0x2C, the DNA the editors spent (false: not in Cell)
void set_spent_dna(int v);              // BUG-0560: DNAForFood(food) - spent, what the game's request gives the editor (-1: none)
void join_partner(); // our cell next to the nearest partner (after a level rebuild) // knockout countdown / revive progress / off-screen arrows (SK_EV_OVERLAY)
std::string status();
const views::Set& view_centres(); // host: itself + every partner in the Cell stage (BUG-0174)
uint32_t own_model();
int* part_states(); // BUG-0467: the collected Cell parts (S+0x34, 13 ints), null outside a live Cell game // the own cell's model instance (0: none)
std::string trace_line(); // support trace (trace.h): the own cell, food around it, what it did since the last line
std::vector<syncdbg::Entry> sync_entries(); // coop.sync (tests)
std::string debug(const std::vector<std::string>& args);
// tests (BUG-0455): the host sends its cell `idx` with the model instance `inst` (a creation the guests lack)
void set_fake_model(uint32_t idx, uint32_t inst);

bool food_total(int& food); // the own game's food total S+0x1C (support sync-check); false outside Cell
bool set_food_total(int food, int plant = -1); // BUG-1469 / BUG-1706: the own food to `food` (and optional exact `plant`)
bool set_food_and_spent(int food, std::optional<int> spent, int plant = -1); // BUG-1771 (EARLY-02): restore food and apply spent inside food_in_step right after o_AddFood
int remote_level_for(uint8_t id); // BUG-1771 (EARLY-03): actual Cell level (+0x358) of remote player `id` in Rivals/OwnProgress (-1 = use Host's level)
uint32_t forget_mate();           // BUG-1245: the mate G+0x51D4 is no longer the mate (its index, 0: none); the cell stays
bool restore_mate(uint32_t idx);  // BUG-1245: ... the mate again (still alive, no new mate called meanwhile)
// BUG-1249: a guest's own cell editor's spend (cell.guest_spend)
void spend_measure();
int spent_guest_want(int host_spent);                        // guest: the host's count plus our spends not in it yet
void spend_acked(uint32_t meal);                             // guest: the host's row cell_spend_ack for us
bool spend_acks(std::vector<std::pair<int, uint32_t>>& out); // host: that row (false: not in Cell)
bool spend_owed();                                           // host: a guest's spend waits for our Cell game
std::string spend_status();
void own_spent_heard(int v);                                   // guest: WP-D, the host's row cell_spent_own for us
bool own_spent_rows(std::vector<std::pair<int, int>>& out);   // host: that row (false: not in Cell / no own counts)
// BUG-1309 (host): the most cells the host's paced Cell state lists for guest `id` in the last 3 s (its nearest);
// 0: not paced (whole rounds, kSendCap) or cell.slow_link off (the sync-check then assumes 900)
size_t sent_cap(int id);
float scale_now(); // BUG-0606: the own game's world scale G+0x514C in Cell (sync-check), 0 outside Cell or when not sane
extern unsigned g_partner_scaled; // tests (BUG-1512, coop.cpp partners()): partner poses converted to our world scale
bool rivals_active(); // WP-R2 (BUG-1546): Cell stage Rivals mode is active on this connected session
bool downed();        // BUG-1685: local player is currently Knocked Out in Cell stage
int ko_cooldown_seconds(); // GD-69: remaining seconds on local Cell KO rescue cooldown (0 if ready)
bool screen_faded_or_transitioning(); // BUG-2256: true during Cell screen fade, death/mating/egg/evolve cutscene, or hatch fade
// BUG-2035: non-lethal hurt feedback (anim/VFX/audio) and partner KO label for pfind arrow
void play_hurt_feedback(uint8_t* victim, uint32_t attacker_idx, uint32_t attacker_res, bool is_player_att,
                        int dmg_type);
bool downed_partner_tag(uint8_t id, std::string& out);
bool borrow_active(); // true while `coop.pool borrow <part>` has temporarily swapped/grafted the avatar cell model
void set_special_res_sym(uintptr_t addr); // BUG-1705 (CELL-01): wire SporeCoop::Cell_GetSpecialRes (0x00E4CC90)

} // namespace cellsync

#endif // CELLSYNC_PURE_HELPERS_ONLY
