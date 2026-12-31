// Creature stage: social games of guests with NPCs (docs/re/creature.md 8, docs/09-coop-design.md).
//
// The host simulates the NPCs; a guest sees AI-less mirrors (npc.cpp). A social game is run by the
// NPC's own behaviour tree (node 0x341BD4BE "SocialPropose"), so a mirror never answered the
// guest. The guest's social actions on a mirror go to the host, the host counts them like the
// mini-game's rounds, applies the native result on the real NPC (impress event of the species
// relationship manager, DNA, the creature's "impressed" flag) and sends the outcome back. The
// species relationship table (impressed / killed per species, ally / extinct) is the host's and is
// mirrored to the guests, so the goal cards of both show the same.
#pragma once

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "net/protocol.h"
#include "net/session.h"
#include "sporekit.h"

namespace social {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void(const std::string&)> feed;      // own notification
    std::function<void(const std::string&)> prompt;    // only while playing the Creature stage
    std::function<void(const std::string&)> notice;    // everybody's notification
    std::function<void*(uint8_t id)> puppet_of;        // host: the creature of player `id`
    std::function<bool()> blocked;                     // a menu / the co-op window takes the keys
    std::function<float(float)> pace;                  // host: a gain's share of the party total (BUG-0510)
    std::function<bool()> elsewhere;                   // guest: plays another world of the host's stage (BUG-0420)
    std::function<bool()> host_away;                   // guest: the host is away (its editor, a load: BUG-1527)
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now);
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
// a DNA gain paid by a species goal card (allied / extinct): the host pays it once per species and
// outcome, whichever machine's card saw it; true = swallow it here
bool goal_dna(float delta);
std::string status();
// guest (BUG-0021): true when a hit of the own avatar on an NPC proxy must not be sent because the avatar is in the
// social stance (it plays a social game: a hit then killed the Kook it was impressing)
bool drop_social_hit(uint16_t proxy_id);
// guest (BUG-1624): true when MSG_NPC_ANIM should not overwrite the prompt animation on the engaged social proxy
bool suppress_proxy_anim(uint16_t proxy_id, double now);
// host (BUG-1842/1843): true when c is actively engaged in a guest social game (pause native AI)
bool is_guest_social_npc(void* c);
// guest (P1-14): true when c is the proxy currently engaged in this guest's active social game
bool is_guest_engaged_proxy(void* c);
// host (BUG-1843): true when host avatar is currently socializing with c (keep mpAvatar on host)
bool host_is_socializing_with(void* c, double now);
// host (BUG-2250): true when host avatar is currently socializing with any live member of `herd`
bool host_is_socializing_with_herd(void* herd, double now);
// guest (BUG-1842 / BUG-1990): send early pre-engage hold to host when clicking a wild proxy in social stance,
// or remember a > 24 m click so guest_tick fires send_pre_engage once the guest walks into 24 m.
void send_pre_engage(uint16_t proxy_id);
void remember_pre_engage_target(uint16_t proxy_id);
std::string species_dump(); // coop.social species (tests)
std::string solo_dump();    // coop.social solo (tests, BUG-1527): the guest's own species events kept while the host is away
extern unsigned g_stage_msg_win; // 0x60B4123 (a social win) seen by the creature-stage handler (tests)
std::string games_dump(); // coop.social games (tests, BUG-0831): the host's social games, their prompts' animations
std::string meter_dump(); // coop.social meter (tests, BUG-0179): the game's social meter object
bool debug_answer(uint16_t id, uint32_t type); // coop.social answer <npc id> <hex type> (tests, BUG-0525)
std::string bar_dump(); // coop.social bar (tests, BUG-1242): the HUD bar's slots, their abilities' kinds and buttons
std::string herds_dump(); // coop.social herds (tests, BUG-1242): nest herds and their prompt kinds
std::string abilities_dump(int id); // coop.social abil <npc id | -1> (tests, BUG-0525): abilities and prompt candidates
std::string relations_dump(); // coop.social rel (tests, BUG-0462): each NPC's relation to the own avatar as the game sees it
bool debug_send_goal(uint32_t crt_instance, int outcome, float dna); // guest, tests: a goal card's reward (K_GOAL)
extern bool g_goal_owe_fix; // BUG-0205: a K_GOAL without a host creature waits for it (false: dropped)
bool debug_set_record(uint32_t crt_instance, int relation, uint32_t impressed); // host, tests: a record of the table
int debug_set_default(uint16_t npc_id, int rel); // host, tests (BUG-1540): override [tuning+0x390] default relation
bool debug_event(uint32_t crt_instance, int event); // host, tests (BUG-0168): the game's ApplyEvent(event, species, null)
// guest: a social action (ability slot 0-3) on proxy #id as if done in game; slot -1 toggles the
// stimulus log
bool debug_social(uint16_t npc_id, int slot);
std::string debug_post(void* c); // tests (BUG-0994): the avatar's social stimulus to creature c (the hooked game call)
void debug_meter_null(unsigned n); // tests (BUG-1058): the next n meter tasks find no meter window
bool debug_goto(uint16_t npc_id); // tests: the guest's avatar steps next to proxy #id
std::string debug_objects(uint32_t vt_lo, uint32_t vt_hi); // game objects with a vtable in the range
// BUG-1256: Creature stage guest pack recruitment
extern bool g_guest_recruit_fix;
void send_dismiss(uint16_t npc_id);
std::string pack_dump();

// BUG-1561: Tribe stage hook bridge into SporeCoop::AbilityBar_Use (0xD49560, already hooked by social.cpp)
void set_tribe_bar_use(bool (*fn)(int));

// WP-R3 (BUG-1547): Creature Rivals per-player species table helpers
struct SpeciesRec {
    uint32_t key[3];
    int32_t relation;
    uint32_t x, impressed, killed;
    bool operator==(const SpeciesRec& o) const
    {
        return !std::memcmp(key, o.key, sizeof key) && relation == o.relation && x == o.x && impressed == o.impressed &&
               killed == o.killed;
    }
};
std::vector<SpeciesRec> read_native_table();
void apply_external_table(const std::vector<SpeciesRec>& t);
void write_native_record(const uint32_t key[3], int32_t relation, uint32_t x, uint32_t impressed, uint32_t killed);

} // namespace social
