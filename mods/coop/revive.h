// Revive a downed player in the Creature stage (WP-R1 of 0.7.17, BUG-1472; idea, rules and message flow from PR #214
// by IltonBJSilva). Rules and wire: revive_logic.h; design: docs/03-gameplay.md#gameplay-revive.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "call_guard.h"
#include "net/buffer.h"
#include "net/protocol.h"
#include "net/session.h"
#include "sporekit.h"

namespace revive {

struct Ctx {
    net::Session* sess = nullptr;
    // every partner's latest state in this world (its creature in it, fresh): who may revive, who is down
    std::function<std::vector<net::PlayerState>()> peers;
    std::function<void*(uint8_t)> puppet_of;        // a partner's creature in this game (null: none)
    std::function<void(const std::string&)> notice; // shown to everybody
    std::function<void(const std::string&)> feed;   // shown here only
    // host: the price (revive_logic.h price_for)
    std::function<int()> dna_mode;                        // own_progress::dna_mode(): 0 own wallet, 1 shared, 2 own progress
    std::function<bool(uint8_t)> has_wallet;              // guest `id` has its own wallet now (dna.cpp dna_own_wallet)
    std::function<float(uint8_t)> wallet;                 // its budget (dna_own_budget)
    std::function<void(uint8_t, float)> charge_wallet;    // its spend (dna_own_spend, d < 0)
};
void init(const SkHost* host, SkMod* mod, Ctx ctx);

// creature.revive on (the session setting) and the switch: a lethal hit may down the own creature
bool on();
// teamplay::on_own_damage, before the pack rescue: the own creature is down or was just revived: true = the hit is
// dropped (damage set to 0) (creature.revive_hold)
bool guard(void* avatar, float& damage);
// teamplay::on_own_damage, after the pack rescue did not take it: true = this lethal hit downed the creature (damage 0)
bool down_now(void* avatar, float& damage);
void tick(double now);                      // every frame
void on_message(uint8_t from, net::Reader& r); // MSG_RESCUE
void note_player_state(uint8_t id, double received_at); // host: snapshot buffer accepted a new state
void on_player_leave(uint8_t id);           // a downed leaver retains the price and cooldown
void note_pvp_damage(uint8_t attacker, uint8_t victim); // BUG-1685: recent PvP attacker cannot proximity-revive victim
bool is_down(uint8_t player);                          // BUG-1773 (EARLY-10/11): true if player is currently downed
bool recent_pvp_attacker(uint8_t attacker, uint8_t victim); // BUG-1773 (EARLY-10): true if attacker recently PvP-damaged victim
bool partner_can_help_name(const std::string& name);   // BUG-1773 (EARLY-10): excludes downed / recent-FF / war partners
bool pvp_damage_now();                                 // BUG-1773 (EARLY-10): true while applying a PvP hit on local avatar
void set_pvp_damage_now(bool on);
int& pvp_damage_depth();
struct PvpDamageScope {
    int* d = nullptr;
    explicit PvpDamageScope(bool active = true)
    {
        if (active) {
            d = &pvp_damage_depth();
            (*d)++;
        }
    }
    ~PvpDamageScope()
    {
        if (d && !callguard::unwound(d) && *d > 0)
            (*d)--;
    }
    PvpDamageScope(const PvpDamageScope&) = delete;
    PvpDamageScope& operator=(const PvpDamageScope&) = delete;
};
bool down();                                // this game's own creature is down
int local_cooldown_seconds();               // GD-69: remaining seconds on local revive cooldown (0 if ready)
bool pending();                             // a window is open (no world save then)
// a partner's creature is down here: the seconds it has left (0: not down)
float seconds_left_of(uint8_t player);
// every downed creature this game shows (its own and the partners' puppets): its player, the seconds left, the revive
void for_each_downed(void (*fn)(void* body, uint8_t player, float seconds, float revive, void* user), void* user);
std::string command(const std::vector<std::string>& args); // coop.revive [down | giveup]

} // namespace revive
