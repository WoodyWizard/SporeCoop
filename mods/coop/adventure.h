// Co-op Galactic Adventures runtime module (WP-A of 0.7.99, BUG-1474 / BUG-0793):
//   - E-A (adventure.shared): host-authoritative run journal (goals, act changes, outcome, object deaths) + late-join replay
//   - E-B (adventure.host_actors, adventure.hit_forward, adventure.guest_extras, adventure.body_side):
//         host-simulated adventure creatures paired by (marker +0x18, class +0x1C) within 12 m on guest,
//         NPCTickAI suppressed only on paired guest creatures, kinetic driving + Die mirroring, hit forwarding,
//         5 s unpaired leftover removal, and partner captain puppet political ID +0x30 on host.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "net/buffer.h"
#include "net/session.h"
#include "sporekit.h"

namespace adventure {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void*(uint8_t)> puppet_of;        // live partner captain puppet on this game, or null
    std::function<void()> clear_puppets;            // despawn all partner puppets before native act rebuild (R6025 fix)
    std::function<void(const std::string&)> notice; // broadcast notice
    std::function<void(const std::string&)> feed;   // local feed line
    std::function<bool()> russian;                  // localized notices (BUG-1607)
};

void init(const SkHost* host, SkMod* mod, Ctx ctx);
void tick(double now);
void on_message(uint8_t from, net::Reader& r);
void send_invite_to(uint8_t id); // host: send active adventure invite to newly joined guest (BUG-1607)

// Guest F9 lobby invite info: returns true when host is actively playing an adventure.
// `title` is the host adventure's UTF-8 title (may be empty if unknown); `can_join` is true when guest is in
// Galaxy Menu and has the adventure locally for 1-click launch.
bool host_invite(std::string& title, bool& can_join);
struct InviteChoice {
    uint8_t source = 0xFF;
    std::string partner;
    std::string title;
    bool can_join = false;
    bool selected = false;
};
std::vector<InviteChoice> host_invites();
bool select_host_invite(uint8_t source);
bool cycle_host_invite();
bool own_invite_active();
// Host's own active adventure title (empty when not in Play-mode adventure).
std::string own_title();
// Guest 1-click launch of host's Quick Play adventure from Galaxy Menu via ScenarioRequest_Reset (BUG-1607).
bool join_host_adventure(std::string& err);

// Called by game.cpp h_NPCTickAI: true suppresses NPCTickAI on paired guest adventure creatures while host stream runs.
bool should_skip_ai(void* creature);

// Called by npc.cpp ai_target: true allows host NPC AI to target partner captain puppets in kScenario.
bool host_ai_targets_partners();

// Called by npc.cpp: true when `from` is the authoritative GA run leader for `target` in the same mission.
bool is_leader_of(uint8_t from, uint8_t target);

// Unified GA party difficulty scaling percent for active mission participants (100 when solo, Space Rivals,
// not in scenario, or core.party_tuning is off). Used by npc.cpp::ga_npc_hits_player() (SGA-21).
int current_ga_party_percent();

// Called by player_rules.cpp h_AbilityUse: true while local captain is in GA downed state (SGA-36).
bool local_downed();

// Called by npc.cpp damage_filter when in kScenario: returns false if damage was consumed/forwarded by adventure sync.
bool damage_filter(void* creature, float& damage, int type, void* attacker);

// Called by npc.cpp on_behaviour_anim: relays host scenario creature animations (e.g. attacks) to guests.
void on_behaviour_anim(void* c, uint32_t anim, int how, int a, int b);

// Read-only HUD queries for shared overlay, edge arrows, status box, and screen-clipping (BUG-2050, BUG-2051).
bool local_downed_hud(float& rem_secs, float& revive_pct, bool& can_revive);
bool partner_downed_tag(uint8_t peer_id, std::string& out);
bool party_lives_hud(int& rem, int& max_lives);
int play_state_now();

// Console command handler for `coop.adventure` / `coop.adv`
std::string command(const std::vector<std::string>& args);

} // namespace adventure
