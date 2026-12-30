// The session settings (F3 of docs/plan-0.7.12.md, docs/07-modes.md#modes-session-settings): one table of the
// co-op mechanics the host can switch, declared once here (name, group, label, default, scope, help), read by
// every module through settings.h. This part is portable (no game calls) so that `make test` checks the rules,
// the wire format and the file format (tests/validate_tests.cpp).
//
// Scope: Session = the host sets it before the start (in the lobby, the galaxy menu: no world played), it is kept
// with the host's world; Live = the host can change it during play too. A guest never sets one: it plays with
// the host's table (MSG_SETTINGS) and with its own values only while no host sent one (an older host).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "net/buffer.h"
#include "party_difficulty_logic.h"

namespace settings {

enum class Scope : uint8_t { Session, Live };

// one row per setting; the order is the UI's order (F1 lists them by group)
enum Id : int {
    kCellRegen,      // Cell: regeneration near a partner ("shared healing", cellsync.cpp symbiosis_tick)
    kPartnerArrows,  // all stages: an arrow to every partner off screen (F2 draws it)
    kPartnerMap,     // Creature, Tribe: the partners on the game's minimap as triangles in their colour (F2)
    kDnaPace,        // all stages: DNA / food at the single-player pace (BUG-0510, dna_pace.h)
    kSharedDna,      // Cell, Creature: 0 own wallet (WP-D, dna_own.h), 1 one pool, 2 own progress (BUG-1469, own_progress.h)
    kNpcTargets,     // Creature: the host's NPC animals treat partners like the host's creature (npc.cpp)
    kPackRescue,     // Creature: a deadly hit near a partner leaves 40 % health (teamplay.cpp)
    kRevive,         // Creature: a lethal hit the pack rescue does not take downs the creature, a partner revives it (revive.cpp, BUG-1472)
    kPackHeal,       // Creature: partners heal each other nearby (teamplay.cpp tick)
    kJointHunt,      // Creature: a target another player hit deals +25 % (teamplay.cpp on_player_hit)
    // step 3 of F3 (feat/w46-settings-all): every other co-op mechanic of the plan's table, defaults = 0.7.11
    kNameTags,       // all stages: the name tag over every partner (coop.cpp on_overlay)
    kFriendlyFire,   // Cell, Creature, Tribe, Civ: players can hurt each other (Space keeps its rivals mode)
    kPlayerLimit,     // the players a session takes (2..4, the host counted; net/session.cpp admit)
    kPartyDifficulty, // all stages: the hits between players and NPCs scaled on the host (party_difficulty.h, BUG-1473)
    kLateJoin,       // a player may join a session whose host plays its world already
    kCellKnockout,   // Cell: a lethal hit next to a partner knocks out (revive within 10 s) instead of killing
    kCellRespawn,    // Cell: nobody revived the knocked-out cell in 10 s: it respawns next to the partner, small
    kLineageCells,   // Cell: the players' old cells as wild species (lineage_cells.h, BUG-1477, PR #211); off by default
    kSwitchVote,     // Cell -> Creature: the host's switch waits for a vote of everybody (BUG-0315)
    kCreatureMode,   // Cell, Creature: 0 every player's own creature, 1 everybody plays the host's (F5)
    kEditorNow,      // Cell, Creature: the host's evolution editor opens at once, guests get an offer in Creature (BUG-0516, BUG-1263)
    kTribePincer,    // Tribe: members of two players hitting one tribe within 10 s deal +50 %
    kTribeAura,      // Tribe: members near their own chief hit +20 %, a chief next to a partner's member keeps 30 %
    kTribeDuet,      // Tribe: performances of two players for one village fill its mini-game faster
    kTribeEpic,      // Tribe: now and then an epic creature comes to the village (80 food killed together)
    kCivRoles,       // Civ: the governors' roles (military, economic, religious) and their bonuses
    kCivSiege,       // Civ: two players attacking one city capture it 50 % faster
    kCivSwVote,      // Civ: a superweapon fires after a vote of everybody
    kCivOwnMoney,    // Civ: every player has its own money (civ_wallet.cpp, BUG-1468; PR #205); off by default (provisional)
    kSpaceDisable,   // Space: a destroyed ship next to a partner is only disabled for 20 s
    kSpaceTrade,     // Space: tool gifts and trade between players (space_trade.cpp)
    kSpaceContracts, // Space: co-op contracts (space_contracts.cpp)
    kSpaceDiplomacy, // Space: shared relations with the NPC empires (space_diplomacy.cpp)
    kSpaceAllies,    // Space: the partners' colonies as an allied empire (space_allies.cpp)
    kSpaceFinale,    // Space: the galaxy's core together (space_finale.cpp)
    kSpaceRivals,    // Space: the host may switch to the rivals mode (space_rivalry.cpp)
    kAutosave,       // all stages: the host's game saves itself every N minutes and after milestones (E2, autosave.h)
    kAdventureShared, // Adventure: shared Galactic Adventures run journal and host-authoritative creatures (WP-A, BUG-1474 / BUG-0793)
    kCount
};

// all.shared_dna (WP-D of 0.7.16, WP-P1 / P2 of 0.7.17, BUG-1469): 0 own wallet, 1 shared, 2 own progress
// (own_progress_logic.h Mode; read with get(), never on()). The default of a new world: owner question 2 of
// docs/plan-0.7.17.md is open (own wallet, as 0.7.16, proposed): this one constant
constexpr int kSharedDnaDefault = 0;

// creature.revive's default (WP-R1, BUG-1472; PR #214): provisional until the owner answers question 4 of
// docs/plan-0.7.17.md (pack rescue stays the first line, revive after it); the one place to flip it
constexpr int kReviveDefault = 1;

struct Def {
    const char* key;     // the console / wire / file name ("cell.regen"); never renamed (stored worlds keep it)
    const char* group;   // "All stages", "Cell", "Creature", ...
    const char* label;   // what the lobby shows
    const char* help;    // one sentence: what on and off do
    int def;             // the built-in default (a new world: coop.ini's `ini` key overrides it)
    int min, max;        // 0..1 for a switch
    Scope scope;
    const char* ini;     // coop.ini [coop] key whose value is the default of a new world, or nullptr
    bool off_in_rivals;  // read as off while the Rivals mode is on (the value itself is kept)
    const char* names = nullptr; // a choice of named values: "name0|name1|..." (value_text, the lobby), else on / off
};

// all.party_difficulty's default (WP-D1, BUG-1473): party::kDefaultChoice (party_difficulty_logic.h), 100 % until the
// owner answers question 5 of docs/plan-0.7.17.md (100 % or auto); the one place to flip it is there
constexpr int kPartyDifficultyDefault = party::kDefaultChoice;

// civ.own_money's default (BUG-1468): provisional until the owner answers question 1 of docs/plan-0.7.17.md; the one
// place to flip it (tests/validate_tests.cpp reads it from here)
constexpr int kCivOwnMoneyDefault = 0;
// cell.lineage_cells's default (BUG-1477): off (docs/plan-0.7.17.md item 9, the owner's decision of 2026-11-20); the one
// place to flip it
constexpr int kLineageCellsDefault = 0;

inline const Def kDefs[kCount] = {
    {"cell.regen", "Cell", "Regeneration near a partner",
     "on: a player's cell regains health while a partner swims close by; off: health comes back as in a solo game",
     1, 0, 1, Scope::Live, nullptr, true},
    {"all.partner_arrows", "All stages", "Partner arrows",
     "on: an arrow at the screen edge points to every partner off screen (in Rivals mode, shown for allied partners only); off: no arrows",
     1, 0, 1, Scope::Live, nullptr, false},
    {"all.partner_map", "All stages", "Partners on the minimap",
     "on: every partner shows on the minimap (Creature, Tribe) as a triangle in its colour (in Rivals mode, allied partners only); off: not shown",
     1, 0, 1, Scope::Live, nullptr, false},
    {"all.dna_pace", "All stages", "Split DNA and food between players",
     "on: DNA and food gains are split evenly across all players to keep a solo-game pace in Together mode; off: each player gets 100% of every gain",
     1, 0, 1, Scope::Live, "dna_pace", true},
    {"all.shared_dna", "All stages", "DNA and progress",
     "own wallet: every gain counts for everybody, a player's editor spends only its own DNA; shared: one DNA pool for the party, every player's editor spends from it; own progress: in Cell and Creature every player earns its own DNA and fills its own evolution bar, the stage moves on when every bar is full and the vote agrees (always own wallet in Rivals mode)",
     kSharedDnaDefault, 0, 2, Scope::Live, nullptr, true, "own wallet|shared|own progress"},
    {"creature.npcs_target_partners", "Creature", "NPC animals treat partners like the host",
     "on: the host's animals notice, chase and attack every player's creature; off: only the host's own",
     1, 0, 1, Scope::Session, "npcs_target_partners", false},
    {"creature.pack_rescue", "Creature", "Pack rescue",
     "on: a deadly hit next to a partner leaves 40 % health (once a minute); off: the hit kills",
     1, 0, 1, Scope::Session, "teamplay", true},
    {"creature.revive", "Creature", "Revive a downed partner",
     "on: a lethal hit the pack rescue does not take downs the creature for 60 s; a partner standing next to it for 1.5 s revives it, else it dies and pays its own price (10 % of its own DNA, or a debt on its next gains under own progress); off: the hit kills",
     kReviveDefault, 0, 1, Scope::Session, nullptr, true},
    {"creature.pack_heal", "Creature", "Partners heal each other nearby",
     "on: health regenerates while a partner is close; off: as in a solo game",
     1, 0, 1, Scope::Live, "teamplay", true},
    {"creature.joint_hunt", "Creature", "Joint hunt bonus",
     "on: a hit on a target another player hit in the last seconds deals +25 % damage; off: no bonus",
     1, 0, 1, Scope::Session, "teamplay", true},
    {"all.name_tags", "All stages", "Name tags over players",
     "on: every partner's name shows over its creature, tribe chief, vehicle or ship; off: no name tags",
     1, 0, 1, Scope::Live, nullptr, false},
    {"all.friendly_fire", "All stages", "Friendly fire",
     "on: players can hurt each other in Together stages (Cell, Creature, Tribe, Civilization); in Rivals stages PvP is governed by War status (F9 -> Rivals -> Declare war); off: no friendly fire in Together stages",
     0, 0, 1, Scope::Live, nullptr, false},
    {"all.max_players", "All stages", "Players who can join",
     "how many players the session takes, the host counted (2 to 4); a player over it is told the session is full",
     4, 2, 4, Scope::Live, nullptr, false},
    {"all.party_difficulty", "All stages", "Party difficulty (Together)",
     "Live-adjustable NPC scaling in Together Cell, Creature, Tribe, Civ, Space & Adventures (off in Rivals): Auto scales from 2 players (2p = 135%, 3p = 170%, 4p = 200%); fixed 125%/150%/200%/250%/300% (200% = 2x NPC dmg & 0.5x dmg taken, 4x harder; 300% = 9x harder); 100% = solo.",
     kPartyDifficultyDefault, 0, party::kChoiceMax, Scope::Live, nullptr, true, party::kChoiceNames},
    {"all.late_join", "All stages", "Joining after the start",
     "on: a player can join while the host plays its world; off: only in the galaxy menu (a player who lost the connection may come back)",
     1, 0, 1, Scope::Live, nullptr, false},
    {"cell.knockout", "Cell", "Knock-out instead of death",
     "on: a lethal hit next to a partner knocks the cell out, a partner revives it within 10 s; off: the cell dies as in a solo game",
     1, 0, 1, Scope::Session, nullptr, true},
    {"cell.respawn_small", "Cell", "Respawn next to the partner",
     "on: a knocked-out cell nobody revived respawns next to the partner as a small cell; off: it dies as in a solo game",
     1, 0, 1, Scope::Session, nullptr, true},
    {"cell.lineage_cells", "Cell", "Old cells as wild species",
     "on: about one in six wild creatures of a fitting diet takes the look of a player's old cell (the host's own, and a guest's only when it ticks its box in the co-op window); off: only the game's own species",
     kLineageCellsDefault, 0, 1, Scope::Session, nullptr, false},
    {"core.switch_vote", "Cell", "Vote before the Creature stage",
     "on: the host's switch from Cell to Creature waits for a vote of everybody; off: the stage starts at once",
     1, 0, 1, Scope::Session, nullptr, true},
    {"creature.mode", "Creature", "Creature",
     "own: every player plays its own creature and evolves it; host: everybody plays the host's creature, only the host evolves it (the partners get no editor)",
     0, 0, 1, Scope::Session, nullptr, false, "own|host"},
    {"core.editor_now", "Creature", "Host's editor opens at once",
     "on: the host's evolution editor opens at once (Cell: the others get a notice; Creature: each partner gets an Evolve now offer); off: everybody votes first",
     1, 0, 1, Scope::Session, nullptr, false},
    {"tribe.pincer", "Tribe", "Pincer bonus",
     "on: members of two players hitting the same tribe within 10 s deal +50 % damage; off: no bonus",
     1, 0, 1, Scope::Session, nullptr, true},
    {"tribe.chief_aura", "Tribe", "Chief aura",
     "on: members near their own chief hit +20 %, a chief about to fall next to a partner's member keeps 30 % health; off: no aura",
     1, 0, 1, Scope::Session, nullptr, true},
    {"tribe.duet", "Tribe", "Duet",
     "on: performances of two players' members for the same village fill its mini-game faster; off: as in a solo game",
     1, 0, 1, Scope::Session, nullptr, true},
    {"tribe.epic", "Tribe", "Epic creature event",
     "on: now and then an epic creature comes to the village (80 food when killed together); off: no co-op epic",
     1, 0, 1, Scope::Session, nullptr, true},
    {"civ.roles", "Civilization", "Roles",
     "on: every player governs with a role (military, economic, religious) and its bonus; off: no roles, no bonuses",
     1, 0, 1, Scope::Session, nullptr, true},
    {"civ.joint_siege", "Civilization", "Joint siege bonus",
     "on: a city attacked by two players' vehicles is captured 50 % faster; off: no bonus",
     1, 0, 1, Scope::Session, nullptr, true},
    {"civ.superweapon_vote", "Civilization", "Superweapons need a vote",
     "on: in Together mode firing a superweapon requires a vote of everybody; off: it fires at once (never requires a vote in Rivals mode)",
     1, 0, 1, Scope::Session, nullptr, true},
    {"civ.own_money", "Civilization", "Own money",
     "on: every player has its own money: each pays its own purchases, the cities' income goes to their owners, and a player new to the world gets an equal part of the host's money; off: one shared treasury",
     kCivOwnMoneyDefault, 0, 1, Scope::Session, nullptr, false},
    {"space.disable", "Space", "Disabled, not destroyed",
     "on: a destroyed ship next to a partner is only disabled for 20 s and the partner repairs it; off: it is destroyed as in a solo game",
     1, 0, 1, Scope::Session, nullptr, true},
    {"space.trade", "Space", "Trade and gifts",
     "on: players can give each other ship tools and trade spice via F9 -> Space; off: no trade between players",
     1, 0, 1, Scope::Session, nullptr, false},
    {"space.contracts", "Space", "Co-op contracts",
     "on: periodic co-op contracts appear in Space (pirate armadas, joint star exploration; disabled in Rivals mode); off: no co-op contracts",
     1, 0, 1, Scope::Session, nullptr, true},
    {"space.diplomacy", "Space", "Shared diplomacy",
     "on: wars, alliances, and relations with NPC empires are shared across all players; off: every player has its own independent diplomacy",
     1, 0, 1, Scope::Session, nullptr, true},
    {"space.allies", "Space", "Partners as allies",
     "on: partners' colonies appear in your galaxy as an allied empire you can visit and trade with; off: partner colonies are not mirrored as an empire",
     1, 0, 1, Scope::Session, nullptr, false},
    {"space.finale", "Space", "Finale together",
     "on: flying into the galactic core enters the finale synchronously together with your partners; off: each player enters the core alone as in a solo game",
     1, 0, 1, Scope::Session, nullptr, false},
    {"space.rivals", "Space", "Rivals mode allowed",
     "on: the host can switch Space to the rivals mode (own empires, budgets, fights); off: the players stay allies",
     1, 0, 1, Scope::Session, nullptr, false},
    {"all.autosave", "All stages", "Host autosave",
     "every N minutes and after a milestone (a new stage, a colony founded, a city captured, an epic killed) the host's game saves itself into its own save, as the pause menu's Save; off: only the players' own saves",
     2, 0, 5, Scope::Live, "autosave", false, "off|5 min|10 min|15 min|30 min|60 min"},
    {"adventure.shared", "Adventure", "Shared adventure run",
     "on: Galactic Adventures share goals, act changes, outcome, and host-simulated enemies across players; off: each game plays its own copy with captain puppets only",
     1, 0, 1, Scope::Session, nullptr, false},
};

// all.autosave (E2): the minutes of a choice (0 = off)
inline int autosave_minutes(int choice)
{
    static const int m[] = {0, 5, 10, 15, 30, 60};
    return choice >= 0 && choice < 6 ? m[choice] : 10;
}

inline const Def& def(int id) { return kDefs[id]; }

inline int find(const std::string& key)
{
    for (int i = 0; i < kCount; i++)
        if (key == kDefs[i].key)
            return i;
    return -1;
}

inline int clamp_value(int id, int v) { return v < kDefs[id].min ? kDefs[id].min : v > kDefs[id].max ? kDefs[id].max : v; }

// the name of value v of a named setting ("" when it has no names or no such value)
inline std::string value_name(int id, int v)
{
    const char* n = kDefs[id].names;
    for (int i = 0; n && *n; i++) {
        const char* e = strchr(n, '|');
        size_t len = e ? (size_t)(e - n) : strlen(n);
        if (i == v)
            return std::string(n, len);
        n = e ? e + 1 : nullptr;
    }
    return "";
}

// "on", "off", "yes", "no", "default", a value's name (creature.mode: own, host) or a number; false when it is none of them
inline bool parse_value(int id, const std::string& s, int& out)
{
    if (s == "on" || s == "yes" || s == "true") {
        out = 1;
    } else if (s == "off" || s == "no" || s == "false") {
        out = 0;
    } else if (s == "default") {
        out = kDefs[id].def;
    } else if (kDefs[id].names && [&] {
                   for (int i = kDefs[id].min; i <= kDefs[id].max; i++) {
                       std::string n = value_name(id, i), u = n;
                       std::replace(u.begin(), u.end(), ' ', '_'); // a console word: "own_progress"
                       if (n == s || u == s)
                           return out = i, true;
                   }
                   return false;
               }()) {
    } else {
        char* end = nullptr;
        long v = strtol(s.c_str(), &end, 10);
        if (s.empty() || !end || *end)
            return false;
        out = (int)v;
    }
    if (out < kDefs[id].min || out > kDefs[id].max)
        return false;
    return true;
}

inline std::string value_text(int id, int v)
{
    std::string nm = value_name(id, v);
    if (!nm.empty())
        return nm;
    if (kDefs[id].min == 0 && kDefs[id].max == 1)
        return v ? "on" : "off";
    return std::to_string(v);
}

struct Values {
    int v[kCount];
    Values()
    {
        for (int i = 0; i < kCount; i++)
            v[i] = kDefs[i].def;
    }
    bool operator==(const Values& o) const { return !memcmp(v, o.v, sizeof v); }
    bool operator!=(const Values& o) const { return !(*this == o); }
};

// who may change a setting now. host_or_alone: this game hosts or plays without a session (a guest never sets
// one); started: this game plays a world (the host's world is open: the session is under way).
// BUG-1850: all.dna_pace is Scope::Live; all.shared_dna allows live Host toggles between 0 (own wallet) and 1
// (shared pool), while transitions into or out of 2 (own progress) remain session-scoped.
enum class Refusal { None, Guest, SessionStarted };
inline Refusal can_set(int id, bool host_or_alone, bool started, int cur_val = -1, int new_val = -1)
{
    if (!host_or_alone)
        return Refusal::Guest;
    if (started) {
        if (kDefs[id].scope == Scope::Session)
            return Refusal::SessionStarted;
        if (id == kSharedDna && (cur_val == 2 || new_val == 2) && cur_val != new_val)
            return Refusal::SessionStarted;
    }
    return Refusal::None;
}

inline const char* refusal_text(Refusal r)
{
    switch (r) {
    case Refusal::Guest: return "the host decides the session settings";
    case Refusal::SessionStarted: return "a session setting: the host changes it before the start (in the galaxy menu, no world loaded)";
    case Refusal::None: break;
    }
    return "";
}

// ---- MSG_SETTINGS (host -> guests, reliable): u8 kind 0, u8 flags (1: the host plays its world, the session
// settings are fixed), u8 n, n x {str8 key, i32 value}. By name, so that a newer or older peer skips what it does
// not know; a setting the host did not send keeps the guest's own value.
constexpr uint8_t kFlagStarted = 1;

inline void write_msg(net::Writer& w, const Values& v, bool started)
{
    w.u8(0);
    w.u8(started ? kFlagStarted : 0);
    w.u8((uint8_t)kCount);
    for (int i = 0; i < kCount; i++) {
        w.str8(kDefs[i].key);
        w.u32((uint32_t)v.v[i]);
    }
}

// fills `got` (the values the host sent; others untouched) and `sent` (which ids it named); false when the
// message is cut short or not a kind this build knows (nothing is applied then)
inline bool read_msg(net::Reader& r, Values& got, bool (&sent)[kCount], bool& started)
{
    for (auto& s : sent)
        s = false;
    uint8_t kind = r.u8();
    uint8_t flags = r.u8();
    unsigned n = r.u8();
    if (!r.ok() || kind != 0)
        return false;
    Values tmp = got;
    bool seen[kCount] = {};
    for (unsigned i = 0; i < n; i++) {
        std::string key = r.str8();
        int32_t val = (int32_t)r.u32();
        if (!r.ok())
            return false;
        int id = find(key);
        if (id < 0)
            continue; // a newer host's setting
        tmp.v[id] = clamp_value(id, val);
        seen[id] = true;
    }
    got = tmp;
    for (int i = 0; i < kCount; i++)
        sent[i] = seen[i];
    started = (flags & kFlagStarted) != 0;
    return true;
}

// ---- the stored file of a world (<profile>/Spore/SporeCoop/settings/<crc>.txt): "world <name>",
// "count <n>" (since BUG-2153; older builds skip unknown keys), "<key> <value>" per setting, and "end".
// A key this build does not know is skipped; a missing one takes the default.
constexpr size_t kMaxFileBytes = 16384;

enum class FileRead : uint8_t { Ok, Missing, Foreign, Unreadable };
enum class ParseFileStatus : uint8_t { Ok, Foreign, Incomplete };

inline std::string format_file(const std::string& world, const Values& v)
{
    std::string s = "world " + world + "\n";
    s += "count " + std::to_string((int)kCount) + "\n";
    for (int i = 0; i < kCount; i++)
        s += std::string(kDefs[i].key) + " " + std::to_string(v.v[i]) + "\n";
    s += "end\n";
    return s;
}

// Classify a settings file buffer into Ok, Foreign (complete file for another world / CRC collision),
// or Incomplete (empty, truncated mid-line, header-only, missing "end" trailer, or wrong line count).
// Backward-compatible with legacy files lacking "count"/"end" as long as they end with '\n', match
// "world <name>", contain no malformed lines, and parse at least one known setting.
inline ParseFileStatus parse_file_status(const std::string& text, const std::string& world,
                                         const Values& defaults, Values& out)
{
    out = defaults;
    if (text.empty() || text.back() != '\n')
        return ParseFileStatus::Incomplete;
    bool has_world = false;
    bool same = false;
    int expected_count = -1;
    bool saw_end = false;
    int setting_lines = 0;
    int valid_settings = 0;
    size_t at = 0;
    while (at < text.size()) {
        size_t e = text.find('\n', at);
        if (e == std::string::npos) {
            out = defaults;
            return ParseFileStatus::Incomplete;
        }
        std::string l = text.substr(at, e - at);
        at = e + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
            l.pop_back();
        if (l.empty())
            continue;
        if (saw_end) {
            out = defaults;
            return ParseFileStatus::Incomplete;
        }
        if (l.rfind("world ", 0) == 0) {
            has_world = true;
            same = l.substr(6) == world;
            continue;
        }
        if (l == "end") {
            saw_end = true;
            continue;
        }
        size_t sp = l.find(' ');
        if (sp == std::string::npos) {
            out = defaults;
            return ParseFileStatus::Incomplete;
        }
        std::string key = l.substr(0, sp);
        std::string val_str = l.substr(sp + 1);
        if (key == "count") {
            char* endp = nullptr;
            long c = strtol(val_str.c_str(), &endp, 10);
            if (val_str.empty() || !endp || *endp || c <= 0 || c > 4096) {
                out = defaults;
                return ParseFileStatus::Incomplete;
            }
            expected_count = (int)c;
            continue;
        }
        setting_lines++;
        int id = find(key), v = 0;
        if (id >= 0 && parse_value(id, val_str, v)) {
            out.v[id] = v;
            valid_settings++;
        }
    }
    if (!has_world) {
        out = defaults;
        return ParseFileStatus::Incomplete;
    }
    if (expected_count >= 0) {
        if (!saw_end || setting_lines != expected_count) {
            out = defaults;
            return ParseFileStatus::Incomplete;
        }
    } else if (valid_settings == 0) {
        out = defaults;
        return ParseFileStatus::Incomplete;
    }
    if (!same) {
        out = defaults;
        return ParseFileStatus::Foreign;
    }
    return ParseFileStatus::Ok;
}

// false when the file names another world (a crc collision), has no world line, or is truncated/incomplete;
// `out` starts from `defaults`
inline bool parse_file(const std::string& text, const std::string& world, const Values& defaults, Values& out)
{
    return parse_file_status(text, world, defaults, out) == ParseFileStatus::Ok;
}

// Read an opened settings stream to true EOF with a hard size limit, distinguishing I/O errors and size
// overflow from EOF, then validate and parse the complete text.
// `read_chunk(char* buf, size_t cap, size_t& got) -> bool`: returns false on I/O error, true with got==0 on EOF.
template <class ReadChunkFn>
inline FileRead read_stream(const std::string& world, const Values& defaults, Values& out,
                            ReadChunkFn&& read_chunk)
{
    out = defaults;
    std::string text;
    char b[512];
    for (;;) {
        size_t n = 0;
        if (!read_chunk(b, sizeof b, n))
            return FileRead::Unreadable;
        if (n == 0)
            break;
        if (n > sizeof b || text.size() + n > kMaxFileBytes)
            return FileRead::Unreadable;
        text.append(b, n);
    }
    ParseFileStatus ps = parse_file_status(text, world, defaults, out);
    if (ps == ParseFileStatus::Ok)
        return FileRead::Ok;
    if (ps == ParseFileStatus::Foreign)
        return FileRead::Foreign;
    return FileRead::Unreadable;
}

// What a world opened by the host (or a player alone) plays with. pending: the host changed settings while no world
// was open (the lobby): they are this world's from now on; else the world's stored values; a new world takes the
// defaults (coop.ini).
enum class Opened { Pending, Stored, Defaults };
inline Opened on_world_open(bool pending, bool has_stored, const Values& stored, const Values& defaults, Values& cur)
{
    if (pending)
        return Opened::Pending; // (cur stays: the lobby's choice)
    cur = has_stored ? stored : defaults;
    return has_stored ? Opened::Stored : Opened::Defaults;
}

// BUG-1579: Sticky lobby defaults / mode preset across multiple new worlds in the same lobby.
// - Explicit lobby setting change (`pending`): applies to the next opened world (Opened::Pending).
// - Existing world with stored settings (`has_stored`): loads its stored values cleanly (Opened::Stored) so a lobby
//   Rivals preset never contaminates an existing Together save.
// - New world (`!has_stored`) with active sticky lobby preset/defaults (`sticky_lobby`): applies `lobby_defaults`
//   across 1st, 2nd, 3rd... new worlds instead of reverting to Together coop.ini defaults after the 1st world.
inline Opened on_world_open_sticky(bool pending, bool has_stored, const Values& stored, const Values& defaults,
                                   bool sticky_lobby, const Values& lobby_defaults, Values& cur)
{
    if (pending)
        return Opened::Pending;
    if (has_stored) {
        cur = stored;
        return Opened::Stored;
    }
    if (sticky_lobby) {
        cur = lobby_defaults;
        return Opened::Pending;
    }
    cur = defaults;
    return Opened::Defaults;
}

// BUG-1797 (DESIGN-03): Selective pending overlay so editing 1 lobby setting after previewing a Rivals preset
// never stamps all 25 Rivals preset defaults onto an existing Together save.
// - Existing world with stored settings (`has_stored`): starts from `stored` and overlays ONLY keys explicitly
//   edited by the user in the lobby (`pending_keys[i] == true`).
// - New world (`!has_stored`): starts from `sticky_lobby ? lobby_defaults : defaults` and overlays `pending_keys`.
inline Opened on_world_open_selective(const bool (&pending_keys)[kCount], const Values& pending_vals,
                                      bool has_stored, const Values& stored, const Values& defaults,
                                      bool sticky_lobby, const Values& lobby_defaults, Values& cur)
{
    bool any_pending = false;
    for (int i = 0; i < kCount; i++)
        any_pending |= pending_keys[i];
    if (has_stored) {
        cur = stored;
        if (any_pending) {
            for (int i = 0; i < kCount; i++)
                if (pending_keys[i])
                    cur.v[i] = pending_vals.v[i];
            return Opened::Pending;
        }
        return Opened::Stored;
    }
    if (sticky_lobby) {
        cur = lobby_defaults;
        for (int i = 0; i < kCount; i++)
            if (pending_keys[i])
                cur.v[i] = pending_vals.v[i];
        return Opened::Pending;
    }
    cur = defaults;
    if (any_pending) {
        for (int i = 0; i < kCount; i++)
            if (pending_keys[i])
                cur.v[i] = pending_vals.v[i];
        return Opened::Pending;
    }
    return Opened::Defaults;
}

// the settings that differ from the defaults, "key=value ..." ("" when none): the support report and the lobby
inline std::string diff_text(const Values& v, const Values& defaults)
{
    std::string s;
    for (int i = 0; i < kCount; i++)
        if (v.v[i] != defaults.v[i])
            s += (s.empty() ? "" : " ") + std::string(kDefs[i].key) + "=" + std::to_string(v.v[i]);
    return s;
}

// BUG-1558 / BUG-1817 (GD-01, GD-02, GD-65): Mode preset value for Rivals mode. Returns >= 0 for settings managed
// by the Rivals vs Together preset, or -1 for settings preserved across mode switches.
// - kSpaceAllies and kSpaceFinale stay enabled in Rivals (rival colony mirrors + Galactic Core victory, GD-01).
// - kFriendlyFire stays 0: Rivals PvP obeys War status, never forcing FF=ON in mixed Together stages (GD-02).
// - Together-only co-op bonus keys marked off_in_rivals are suppressed dynamically per stage by settings::get(),
//   so switching to All rivals and customizing 1-2 stages to Together preserves all Together co-op features (GD-65).
inline int rivals_preset_value(Id id)
{
    switch (id) {
    case kCivOwnMoney:
    case kSpaceRivals:
        return 1;
    case kFriendlyFire:
    case kCreatureMode:
        return 0;
    default:
        return -1;
    }
}

// GD-65 (BUG-1817): query whether a setting is dynamically suppressed while a Rivals stage is active
// (so F9 Settings can display "(off in Rivals)" badges without permanently zeroing Together stages).
inline bool is_off_in_rivals(Id id)
{
    return id >= 0 && id < kCount && kDefs[id].off_in_rivals;
}

inline bool suppressed_in_rivals(Id id, bool rivals_active)
{
    return rivals_active && is_off_in_rivals(id);
}

bool suppressed_in_rivals(Id id);

// BUG-1558: Apply the Rivals (rivals_mode == true) or Together (rivals_mode == false) default preset to `cur`.
// Together restores preset-managed keys to `together_defaults` (built-in + coop.ini overrides).
// Non-preset user/lobby settings (rivals_preset_value(id) < 0) are preserved untouched.
// Returns the number of settings whose value changed.
inline int apply_mode_preset_values(Values& cur, const Values& together_defaults, bool rivals_mode)
{
    int changed = 0;
    for (int i = 0; i < kCount; i++) {
        int rv = rivals_preset_value((Id)i);
        if (rv < 0)
            continue;
        int want = rivals_mode ? clamp_value(i, rv) : clamp_value(i, together_defaults.v[i]);
        if (cur.v[i] != want) {
            cur.v[i] = want;
            changed++;
        }
    }
    return changed;
}

// BUG-2153: Portable host/alone settings lifecycle state machine (used by settings.cpp and tests/store_tests.cpp).
// Preserves the previous preset and pending lobby edits through temporary open, read, and truncation failures,
// avoids overwriting disk or broadcasting fallback defaults while unreadable, retries on recovery, applies pending
// edits once, and keeps genuine missing-file default creation working.
struct HostState {
    static constexpr double kRetryDelay = 0.25;

    enum class TickAction : uint8_t {
        Client,
        FastUnchanged,
        Held,
        Closed,
        WaitingUnreadable,
        Opened,
    };

    Values defaults;
    Values cur;
    Values lobby_defaults;
    Values pending_vals;
    bool pending_key[kCount] = {};
    bool lobby_rivals = false;
    bool lobby_edited = false;
    bool lobby_sticky = false;
    bool pending = false;
    std::string open_world;
    std::string unreadable_world;
    double unreadable_retry_at = -1.0;
    bool was_client = false;
    bool sent_started = false;
    uint32_t loaded = 0;
    uint32_t saved = 0;
    uint32_t kept_frames = 0;
    uint32_t unreadable_reads = 0;

    bool is_unreadable() const { return !unreadable_world.empty(); }

    void reset_defaults(const Values& defs)
    {
        defaults = defs;
        cur = defs;
        lobby_defaults = defs;
        pending_vals = defs;
        memset(pending_key, 0, sizeof pending_key);
        pending = false;
        lobby_rivals = false;
        lobby_edited = false;
        lobby_sticky = false;
        open_world.clear();
        unreadable_world.clear();
        unreadable_retry_at = -1.0;
        was_client = false;
        sent_started = false;
    }

    void reset_lobby()
    {
        lobby_defaults = defaults;
        pending_vals = defaults;
        memset(pending_key, 0, sizeof pending_key);
        pending = false;
        lobby_rivals = false;
        lobby_edited = false;
        lobby_sticky = false;
    }

    bool started_for(bool client, bool host_started, const std::string& world_key_now, bool world_kept_fix,
                     bool holds_world) const
    {
        if (client)
            return host_started;
        if (world_kept_fix && (!open_world.empty() || !unreadable_world.empty()) && holds_world)
            return true;
        return !world_key_now.empty();
    }

    void record_edit(Id id, int value, bool sticky_preset_fix, bool& should_save, bool& should_broadcast)
    {
        cur.v[id] = value;
        if (open_world.empty()) {
            pending = true;
            pending_key[id] = true;
            pending_vals.v[id] = value;
            if (unreadable_world.empty() && sticky_preset_fix) {
                lobby_defaults.v[id] = value;
                lobby_edited = true;
                lobby_sticky = true;
            }
            should_save = false;
            should_broadcast = unreadable_world.empty();
        } else {
            should_save = true;
            should_broadcast = true;
        }
    }

    int apply_preset(bool rivals_mode, bool sticky_preset_fix, bool& should_save, bool& should_broadcast)
    {
        should_save = false;
        should_broadcast = false;
        if (sticky_preset_fix && unreadable_world.empty()) {
            lobby_rivals = rivals_mode;
            apply_mode_preset_values(lobby_defaults, defaults, rivals_mode);
            bool any_key = false;
            bool any_non_preset_edit = false;
            for (int i = 0; i < kCount; i++) {
                if (rivals_preset_value((Id)i) >= 0)
                    pending_key[i] = false;
                else if (lobby_defaults.v[i] != defaults.v[i])
                    any_non_preset_edit = true;
                any_key |= pending_key[i];
            }
            pending = any_key;
            lobby_edited = any_non_preset_edit;
            lobby_sticky = lobby_rivals || lobby_edited;
        }
        int changed = apply_mode_preset_values(cur, defaults, rivals_mode);
        if (changed > 0) {
            if (open_world.empty()) {
                if (!sticky_preset_fix)
                    pending = true;
                else if (!unreadable_world.empty()) {
                    for (int i = 0; i < kCount; i++) {
                        if (rivals_preset_value((Id)i) >= 0) {
                            pending = true;
                            pending_key[i] = true;
                            pending_vals.v[i] = cur.v[i];
                        }
                    }
                }
            } else {
                should_save = true;
            }
            should_broadcast = unreadable_world.empty();
        }
        return changed;
    }

    template <class LoadFn, class SaveFn, class BroadcastFn, class OnUnreadableFn, class OnRecoveredFn, class OnOpenedFn>
    TickAction tick(const std::string& k, bool client, bool host, bool holds_world, bool world_kept_fix,
                    bool sticky_preset_fix, bool rivals_lobby, bool rivals_all_preset, double now, LoadFn&& load_fn,
                    SaveFn&& save_fn, BroadcastFn&& broadcast_fn, OnUnreadableFn&& on_unreadable,
                    OnRecoveredFn&& on_recovered, OnOpenedFn&& on_opened)
    {
        if (client) {
            was_client = true;
            open_world.clear();
            unreadable_world.clear();
            unreadable_retry_at = -1.0;
            return TickAction::Client;
        }
        if (was_client) {
            was_client = false;
            open_world.clear();
            unreadable_world.clear();
            unreadable_retry_at = -1.0;
        }
        if (k == open_world && unreadable_world.empty()) {
            bool st = started_for(false, false, k, world_kept_fix, holds_world);
            if (host && st != sent_started)
                broadcast_fn();
            return TickAction::FastUnchanged;
        }
        if (k.empty() && world_kept_fix && (!open_world.empty() || !unreadable_world.empty()) && holds_world) {
            kept_frames++;
            bool st = started_for(false, false, k, world_kept_fix, holds_world);
            if (host && !open_world.empty() && st != sent_started)
                broadcast_fn();
            return TickAction::Held;
        }
        if (k.empty()) {
            bool had_open = !open_world.empty();
            Values before = cur;
            open_world.clear();
            unreadable_world.clear();
            unreadable_retry_at = -1.0;
            if (sticky_preset_fix && lobby_sticky && cur != lobby_defaults)
                cur = lobby_defaults;
            if (host && (had_open || sent_started || before != cur))
                broadcast_fn();
            return TickAction::Closed;
        }
        if (unreadable_world == k && unreadable_retry_at >= 0.0 && now < unreadable_retry_at)
            return TickAction::WaitingUnreadable;

        Values stored;
        FileRead fr = load_fn(k, stored);
        if (fr == FileRead::Unreadable) {
            bool first = unreadable_world != k;
            open_world.clear();
            unreadable_world = k;
            unreadable_retry_at = now + kRetryDelay;
            unreadable_reads++;
            if (first)
                on_unreadable(k);
            return TickAction::WaitingUnreadable;
        }

        if (unreadable_world == k)
            on_recovered(k);
        unreadable_world.clear();
        unreadable_retry_at = -1.0;

        Values before = cur;
        bool has = (fr == FileRead::Ok);
        Opened o;
        if (sticky_preset_fix) {
            bool sticky = lobby_sticky || rivals_lobby;
            Values lobby_vals = lobby_defaults;
            if (!lobby_rivals && rivals_all_preset)
                apply_mode_preset_values(lobby_vals, defaults, true);
            o = on_world_open_selective(pending_key, pending_vals, has, stored, defaults, sticky, lobby_vals, cur);
        } else {
            o = on_world_open(pending, has, stored, defaults, cur);
        }
        pending = false;
        memset(pending_key, 0, sizeof pending_key);
        open_world = k;
        if (o == Opened::Stored)
            loaded++;
        on_opened(k, o);
        save_fn();
        if (host || before != cur)
            broadcast_fn();
        return TickAction::Opened;
    }
};

} // namespace settings
