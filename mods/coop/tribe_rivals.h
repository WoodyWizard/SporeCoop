// Tribe Rivals runtime module (WP-R4 of 0.8.0, BUG-1548, docs/11-rivals.md 11.3.3, 11.4-11.9).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "net/session.h"
#include "sporekit.h"

namespace tribe_rivals {

void init(const SkHost* host, SkMod* mod, net::Session* sess);
void tick_any_stage(double now);
void tick(double now);

// True when COOP_FIX("rivals.tribe") and rivals.core are enabled, session is connected,
// we are in Tribe stage, and Tribe stage mode is Rivals.
bool enabled();
bool active();
// BUG-1681 / BUG-1684: True while Tribe Rivals is active OR temporarily suspended during Tribal Outfitter/load.
bool active_in_mode();
// BUG-1571: True when Tribe Rivals wipe recovery + PopDestroyed guard + PvP immunity is active.
bool wipe_recovery_active();
bool is_immune(uint8_t pid);
// Host: called when player `sender_pid` issues an explicit hostile PvP order against non-immune rival `target_pid`.
// Drops `sender_pid`'s own PvP immunity early so immunity cannot be exploited for free attacks.
void note_pvp_aggression(uint8_t sender_pid, uint8_t target_pid);

// R2: Host ownership of cTribe objects (0 = host, 1..3 = guest, 0xFE = NPC tribe).
uint8_t owner_of_tribe(void* tribe);
void* tribe_of_player(uint8_t pid);
bool is_player_owned_tribe(void* tribe);
// P1-26: Host-side check whether Host (pid 0) is Allied with an NPC tribe in g_npc_rels.
bool is_host_allied_with_npc(void* target_tribe);

// R1: Guest perspective swap state (used by tribe_mirrors.cpp to map host tribes cleanly).
bool perspective_swapped();
void* orig_player_tribe();

// War PvP & neutral/ally damage gate for cCreatureCitizen::TakeDamage (host).
// Returns false to block damage completely; returns true to allow (possibly untouched).
// BUG-1776 (TRIBE-03): attacker_pol resolves Traps/Fire Bombs/projectiles/Beastmaster damage when attacker_citizen is null or non-citizen.
bool filter_citizen_damage(void* victim_citizen, void* attacker_citizen, uint32_t attacker_pol = 0);

// War right-click action override for cTribeInputStrategy::ChooseInputActionID.
// Returns >0 action override (0x0A attack citizen, 0x0C raid hut/tool), -1 to force block (0),
// or 0 to leave vanilla result unchanged.
int override_choose_action(void* target_obj, int vanilla_action);

// Guest baby purchase in Tribe Rivals (spawns in guest's own tribe and charges guest's own food).
// Returns true if handled by Tribe Rivals.
bool handle_guest_baby(uint8_t from, float x, float y, float z);
// BUG-1580: True if local player's tribe in Tribe Rivals is below its 6/9/12 pop cap and can buy a baby.
bool can_local_buy_baby();

// Host planner pair offered to tier-zero guests before they have purchased a tool.
uint16_t starter_tool_mask();

// Guest tool purchase food helpers in Tribe Rivals (BUG-1554).
int32_t player_food(uint8_t pid);
bool spend_player_food(uint8_t pid, int32_t cost);
void sync_player_food(uint8_t pid);

// Host: called when a Guest (pid 1..7) triggers an NPC gift/Fireworks/SocialBand decay timer on npc_tribe.
// Isolated from Host's native npc_tribe+0x2CC timer so Guest actions never penalize Host.
void note_guest_gift_decay(uint8_t pid, void* npc_tribe, float duration_sec);
// Pass 3 TC-07: Host cancels a Guest's isolated gift/Fireworks decay timer on a SocialBand win (EP1 0x00DA356B).
void clear_guest_gift_decay(uint8_t pid, void* npc_tribe);

// Pass 2 #320 P1 #4: Shared with civ_rivals's single hook on cRelationshipManager::CalculateRelationshipAbsolute
// (EP1 0x00D05A60). Runs orig_fn with GetPlayerTribe() spoofed to a Rival Guest tribe when active in Tribe mode.
bool try_rel_calc_abs(uintptr_t orig_fn, void* mgr, uint32_t polA, uint32_t polB, int flag, float& out);

// Diagnostics and console subcommands (`coop.tribe rivals ...`).
std::string status_summary();
std::string debug_cmd(const std::vector<std::string>& args);

} // namespace tribe_rivals
