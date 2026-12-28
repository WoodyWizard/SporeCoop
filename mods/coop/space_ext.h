// Space feature registry (0.7 "living galaxy" features). Every Space feature lives in a file of
// its own (space_<name>.cpp) and registers itself here with a static initializer:
//
//   static bool reg = spaceext::add({.name = "map", .kind_lo = 10, .kind_hi = 19, ...});
//
// The registry wires each feature into the mod: MSG_SPACE kinds (spacecoop.cpp relays them), the
// frame tick, the session end, the overlay, the "Space" page of the co-op window (F9), status
// lines and `coop.space <name> ...` debug commands. Features never edit coop.cpp / coop_ui.cpp
// for these. docs/re/space.md has the game knowledge, docs/09-coop-design.md the design.
//
// MSG_SPACE kinds (u8, after the kind byte: u8 origin player id, then the feature's payload):
//   1..9    spacecoop.cpp (rescue, raids, missions, terraforming, spice gifts)
//   10..19  space_map      partner on the galaxy map, colonies roster
//   20..29  space_contracts co-op contracts
//   30..39  space_diplomacy shared relations with NPC empires
//   40..49  space_finale   the galaxy core together
//   50..59  space_rivalry  rivals mode (own budgets, PvP)
//   60..69  space_allies   partner colonies as an allied empire
//   70..79  space_trade    tool gifts and trade between players
//   80..84  space_planets  a shared colony's stored spice (BUG-0537)
//   85..89  space_badges   badges kept across a rejoin
//   90..94  space_eco      a planet's ecosystem (plant and animal species, BUG-1148)
//   95..    free
// The table of every kind (owner feature, who may send it) is net/space_kinds.def (B3 of 0.7.15): a new kind is a row
// there, with its direction; tests/validate_tests.cpp checks the rows against each feature's enum Kind and kind range.
#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "i18n.h"
#include "net/buffer.h"
#include "net/protocol.h"
#include "net/session.h"
#include "space_logic.h"
#include "spacecoop.h"

namespace spaceext {

using MapEventInfo = spacelogic::MapEventInfo;
using OverlayInput = spacelogic::MapOverlayInput;

// one line of the "Space" page in the co-op window: a text and an optional button
struct Row {
    std::string text;
    std::string button;               // "" = no button
    std::function<void()> on_click;   // runs outside the frame (UI and game calls are safe there)
    uint32_t color = 0;               // 0 = the default white
};

struct Feature {
    std::string name;                 // also the `coop.space <name> ...` sub-command
    uint8_t kind_lo = 0, kind_hi = 0; // MSG_SPACE kinds it owns (inclusive), 0 = none
    // after spacecoop::init (symbols, hooks); false = the feature stays off (logged)
    std::function<bool(const SkHost*, SkMod*)> init;
    std::function<void(double now)> tick;                                  // every frame, inside Present
    // every frame while the host's session settings switch the feature off (F3): what it still owes the player (BUG-1037)
    std::function<void(double now)> tick_off;
    std::function<void(uint8_t kind, uint8_t origin, net::Reader&)> on_message; // origin != me
    // BUG-1838: a disabled feature can still own personal save data (trade and cargo).
    std::function<void(uint8_t kind, uint8_t origin, net::Reader&)> on_message_off;
    std::function<void()> on_session_end;
    std::function<void(const OverlayInput&)> draw_overlay;                 // inside Present: draw only
    std::function<std::vector<Row>()> rows;                                // the F9 "Space" page
    std::function<std::string()> status;                                   // one line for coop.space
    std::function<std::string(const std::vector<std::string>& args)> debug; // coop.space <name> args...
};

// registration (static initializers of the feature files)
bool add(Feature f);
std::vector<Feature>& all();

// ---- for features ----
const SkHost* host();
SkMod* mod();
const spacecoop::Ctx& ctx();
bool connected();
bool is_host();
uint8_t my_id();
std::string name_of(uint8_t id);
// BUG-1107, host: the key of the state kept for a player across its rejoin (colonies, cargo hold, badges, budget):
// net::Session::player_key (its rejoin token, else its name). "" = no such player. `coop.fix space.kept_token off`:
// the session name (0.7.14: two players of the same name who rejoin in the other order swap their kept state)
std::string kept_key(uint8_t id);
// the host: the families guest `id`'s HELLO listed (net::Session::peer_families; false on a guest and for an unknown id),
// for the old-peer gate of a new message meaning (BUG-1282, docs/04-netcode.md#netcode-host-families)
bool peer_families(uint8_t id, bool& has, std::vector<net::FamilyRev>& out);
// (map, trade, badges and rivalry keep a rejoiner's state through space_kept.h under this key: C5, BUG-1132)
bool in_space();          // the Space stage is running (false while the `away` test hook is on)
// tests (BUG-0226, BUG-0228, BUG-0229): `coop.space away 1|0` makes the Space modules act as
// outside Space while the Space world stays (as an editor or an adventure entered from Space does):
// in_space() false, no inventory. Cleared at session end and on unload; never saved.
bool away();
void set_away(bool on);
// The Space world in memory (BUG-0228, BUG-0229; a Space-only stand-in for #151's stage epoch).
// +1 on the first kSpace frame after the Space world was torn down (a frame in any mode other
// than kSpace, kEdit, kEditor or kScenario: a load, the galaxy menu, another stage) and when, in
// kSpace, the player's cEmpire changes from one non-null pointer to another. Editors and
// adventures entered from Space keep it. Two equal values: the same Space world. 0 = Space not
// seen yet since the mod loaded (a hot reload starts again at 0). Updated in tick_all, before
// every feature's tick of that frame. Not seen: a reload that shows no non-Space frame and reuses
// the old cEmpire's address.
uint32_t world_epoch();
bool space_open(); // includes an editor or adventure over Space, unlike the last-seen epoch
// C2 (BUG-1141): what world_id.h (coop.cpp) reads in Space: the save file as the epoch counts it (0: not known, or
// `space.world_file` off) and the player's cEmpire (null outside Space)
uint32_t world_save();
const void* world_anchor();
// BUG-0694 (space_contracts.cpp): a reward tool (its key) this game cannot take now (outside Space) is owed and given in
// the first Space frame of the same Space world; false: the switch space.reward_owed is off (the tool is lost)
bool owe_tool_key(const uint32_t key[3], const std::string& what);
// BUG-1415 (audit SPC-8, space_trade.cpp): a rejoined guest's cargo hold is still the host's copy that its own kept hold
// is about to replace (BUG-0678 / BUG-1034, up to 20 s): whatever goes into the hold now is taken out by the restore.
// Grants (gift spice, reward tools, Steve's gift) wait (owed or queued) while it is true. False with
// `coop.fix space.grant_wait_restore off`, on the host and outside that window.
bool hold_grants();
// BUG-1937: outgoing transfers must wait for the guest's own inventory.
bool hold_outgoing_cargo();
// BUG-1828: badges and cargo are restored independently. A guest may still have the host's rank.
bool badge_restore_pending();
// BUG-1570 (spacecoop.cpp / space_trade.cpp): `space.starter_tools_sync` switch: sync Flight School starter tools
// (scan, laserlevel1, abduct, dropcargo, healthupgrade1, energyupgrade1) and never strip starter tools during kept-hold restore.
bool starter_tools_sync();
// the game's saves made while the mod runs (space_allies' save hook counts them; 0 without it).
// Only the 0.7.3.0 refund rule (`coop.fix space.owed_id off`) still reads it (BUG-0225).
void note_save();
uint32_t saves();
// ---- the galaxy identity of owed refunds (BUG-0225, GitHub #159; space_logic.h WorldLedger) ----
// owed_id(): `space.owed_id` is on. world_tag(): the Space world in memory and its save file now
// (take one when something leaves the inventory). owed_action(tag): pay it now, drop it or keep it
// owed (call it in Space). note_saved(): the save hook, after the game wrote a save; recorded only
// while the Space world is open. The ledger is memory only (a hot reload starts it again).
bool owed_id();
spacelogic::WorldTag world_tag();
spacelogic::OwedAction owed_action(const spacelogic::WorldTag& t);
void note_saved();
std::string game_key(); // the save file of the game played now (cached per Space world; "" unknown)
// another module's work before every game save of any stage (called by the same hook before the
// game writes; BUG-0121: the Tribe co-op epic leaves first)
void on_save(void (*fn)());
bool russian();           // the co-op window speaks Russian
inline const char* tr(const char* en, const char* ru = nullptr) { return i18n::tr(en, ru); }
void notice(const std::string& text); // a local toast + chat log line
// to everybody (the host relays a guest's message to the other guests); a message for one
// player carries its id in the payload and the others ignore it
void send(uint8_t kind, const net::Writer& body);
// Unreliable MSG_SPACE broadcast/relay (BUG-1730 / BUG-1736: ephemeral weapon FX and escort poses).
void send_unreliable(uint8_t kind, const net::Writer& body);
// Unicast reliable MSG_SPACE to a specific guest (Host -> peer) or Host (Guest -> 0) for paced join replays (BUG-1736).
void send_to(uint8_t peer, uint8_t kind, const net::Writer& body);
// Depth counter for applying remote Space actions (missions, trade, stars, terraforming, colonies, combat):
// SEH-safe via CALL_GUARD_DEPTH; suppresses redundant badge re-broadcasts and lets cosmetic-hit filters distinguish
// real relayed damage from cosmetic partner FX (BUG-1730 / BUG-1734).
int& remote_action_depth();
inline bool applying_remote_action() { return remote_action_depth() > 0; }

// ---- allies mirrors (owned by space_allies.cpp) ----
// a political id of a mirror empire of this copy (a partner's colonies): local to each copy, never
// shared by pol (BUG-0071)
bool allies_mirror_pol(uint32_t pol);
// a partner's colony this copy shows as a colony of my own empire (allies.own_star, BUG-0197): not mine
bool allies_own_mirror(uint32_t planet);
// BUG-1539: an allied partner (non-Rivals, non-War) has colonized `planet` in its roster
bool allies_partner_colonized(uint32_t planet);
// BUG-0195: make `planet` a colony of my own empire at record level (a guest's colony the host kept for
// it). "" = done (or mine already), "wait" = not now (the ship is at that planet), else why it can not be mine.
// `batch` (optional) is the full set of PlanetIDs being restored so NPC star takeover never steals unrelated NPC colonies.
std::string colonize_own(uint32_t planet, const std::set<uint32_t>* batch = nullptr);
// BUG-1151 (space_allies.cpp): my colony's cities as the planet record keeps them (wire/space_map.h put_cities; empty:
// none), and writing them back into a restored colony ("" done, "wait": the planet is loaded, else why not)
std::vector<uint8_t> colony_cities(uint32_t planet);
std::string colony_cities_apply(uint32_t planet, const std::vector<uint8_t>& blob);
bool colony_cities_on(); // space.colony_cities
// the game's missions (cMission*, every state; space_allies.cpp reads the noun list)
std::vector<void*> game_missions();

// ---- rivals mode (owned by space_rivalry.cpp; other features only read it) ----
// rivals(): the host's session option "players are rival empires" (own budgets, diplomacy per
// player). relation(a, b) between two players: allies (the default, also when rivals() is off),
// neutral or at war. The setters are for space_rivalry.cpp only.
enum class Relation : uint8_t { Ally = 0, Neutral = 1, War = 2 };
bool rivals();
// F3 (BUG-0768): the host's session settings allow this feature (space.trade, ..., space.rivals for "rivalry")
bool feature_allowed(const std::string& name);
Relation relation(uint8_t a, uint8_t b);
void set_rivals(bool on);
void set_relation(uint8_t a, uint8_t b, Relation r);
void clear_relations();

// ---- wiring (spacecoop.cpp, coop.cpp, coop_ui.cpp) ----
void init_all(const SkHost* h, SkMod* m, const spacecoop::Ctx* c);
void tick_all(double now);
bool dispatch(uint8_t kind, uint8_t origin, net::Reader& r); // false: no feature owns the kind
void session_end_all();
void overlay_all(const OverlayInput& input = {});
std::vector<Row> rows_all(); // the page's rows, grouped by feature
std::string status_all();
bool debug(const std::vector<std::string>& args, std::string& out); // false: not a feature's command

// BUG-1665 / BUG-1669 (space_eco.cpp): allow player_flag==0 PlanetEco_AddPlant/AddAnimal during Genesis Device,
// and force an immediate K_ECO broadcast after Eco Mutation (0x06116922) or Species Eradicator (0x00BBCC80).
void set_genesis_eco_active(bool on);
void sync_eco_active_planet_now();

// BUG-1646 / BUG-1667 (space_diplomacy.cpp / space_rivals.cpp / space_allies.cpp / spacecoop.cpp):
// Hook integration for star ownership transfers (CaptureSystem / TransferStarOwnership / Fanatical Frenzy / BuyStar)
// and Raider Rally (0xD0E48980 -> mission 0xBE436935).
bool star_transfer_pre(void* star, uint32_t new_pol);
void star_transfer_post(void* star, uint32_t old_owner, uint32_t new_pol, uint8_t mode);
void star_transfer_internal_push(bool on);
void notify_raider_rally(uint32_t planet_id, const float pos[3]);
void replay_raider_rally(uint32_t planet_id, const float pos[3]);

// BUG-1668 (spacecoop.cpp / space_rivals.cpp / squadron.cpp):
// Space player weapon damage to cities/buildings/turrets/creatures, Gravitation Wave DestroyCity, and player FX visuals.
void notify_city_destroyed(void* city, uint32_t attacker_pol);
void notify_player_fire_fx(uint32_t place, uint32_t tool_inst, const float aim[3], int dp, int a5);

} // namespace spaceext
