// Space stage co-op, "Squadron" (docs/09-coop-design.md, RE notes docs/re/space.md):
//  - in the host's star system / planet the host simulates the NPC ships; guests that are
//    in the same place see mirrors of them (their own NPC ships there are removed)
//  - guest shots on mirrors are applied by the host; NPC shots that hit a guest's ship on
//    the host are applied to the guest's own ship; mirrors never fire on their own
//  - BUG-1288 (switch fleet.leader): a place without the host where two or more guests are has a
//    guest leader the host names (squadron_logic.h); it plays the host's part there, every message
//    through the host (MSG_UFO_LEAD, wire/space_ufo.h)
#pragma once

#include "squadron_logic.h"
#include "syncdbg.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "net/session.h"
#include "sporekit.h"

namespace squadron {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<bool()> with_host;            // guest: the host is in our place
    std::function<int(void* ufo)> puppet_owner; // player id of a puppet ship, -1 if none
    std::function<void*(uint8_t id)> puppet_of; // the puppet ship of a player
    // BUG-1288: this game's place (mode, world) and every other player's latest one (echo remotes left out)
    std::function<squadron_logic::Place()> my_place;
    std::function<std::vector<squadron_logic::PeerPlace>()> peer_places;
};

bool init(const SkHost* host, SkMod* mod, Ctx ctx);
void tick(double now);
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end(bool defer = true);
std::string status();
std::vector<syncdbg::Entry> sync_entries(); // coop.sync (tests)
std::string debug(const std::vector<std::string>& args);
// BUG-0378 (tests, coop.fleet track): every ship as this game drew it, sampled at the start of the
// mod's frame (after the game's update, before any write of ours), on the session clock
void frame_start(double session_t, bool clock_ok);
// BUG-0677: a guest's hit whose attacker (a combatant) is a mirror of a host ship: a copied shot, it hurts nothing
bool shot_is_cosmetic(void* attacker_combatant);
// BUG-1645 / BUG-1647: true when this client is actively mirroring fleet leader `pid` in the current place.
bool is_mirroring_leader(uint8_t pid);
// BUG-1645: receive a partner's type==3 allied escort fleet (posse + Mini-U) snapshot (MSG_SPACE K_ESCORT_STATE).
void on_escort_state(uint8_t origin, net::Reader& r);

// BUG-1668 / BUG-1730: partner player weapon/shield FireTool visual replay on puppets.
void replay_player_fx(uint8_t origin, uint32_t place, uint32_t tool_inst, const float aim[3], int dp, int a5);
bool replaying_player_fx();
bool is_cosmetic_player_fx_hit(void* attacker_combatant);
void* puppet_of(uint8_t id);

} // namespace squadron
