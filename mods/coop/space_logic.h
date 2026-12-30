// Small portable decisions of the Space co-op (spacecoop.cpp, space_map.cpp, space_allies.cpp),
// kept free of game calls for the unit tests (tests/space_tests.cpp, make test).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace spacelogic {

// A ship chosen at liftoff has no Space world yet. An editor round trip keeps the same binding.
inline constexpr bool keep_guest_ufo(uint32_t pending, uint32_t bound_world, uint32_t world)
{
    return pending != 0 && (!bound_world || !world || bound_world == world);
}

struct GuestUfoKey {
    uint32_t i = 0, t = 0, g = 0;
    bool operator==(const GuestUfoKey&) const = default;
};

struct GuestUfoWorld {
    uint32_t epoch, save;

    bool changed(GuestUfoWorld here) const
    {
        return epoch != here.epoch || (save && here.save && save != here.save);
    }

    bool matches(GuestUfoWorld here) const { return epoch && save && here.save && !changed(here); }

    bool swap_ship(GuestUfoWorld here, GuestUfoKey& ship, GuestUfoKey expected, GuestUfoKey replacement) const
    {
        if (!matches(here) || ship != expected)
            return false;
        ship = replacement;
        return true;
    }
};

// ---------------- the co-op jump's target (BUG-0072, BUG-1562) ----------------
struct JumpPartner {
    uint8_t id;
    uint32_t star;      // the partner's star, or the last one known; 0 = not known
    bool allied = true; // BUG-1562: true when Space Rivals is off, or partner's relation is Ally
};

// The partner a jump goes to: `to` = that partner, 0xFF = any partner. With `skip_mine`, partners
// in my own star system are passed over (the co-op window's button names the first partner with a
// known star that is not mine and must jump to that one). The old jump(0xFF) took the first
// partner with any known star (skip_mine = false): with 3 players and the first partner in my
// system, every press was refused.
// BUG-1562: when `allies_only` is true (Space Rivals with `rivals.space_jump_ally` on), non-allied
// rivals (Neutral or War) are skipped; if `blocked_rival` is non-null and any matching partner was
// skipped because `!p.allied`, `*blocked_rival` is set to true.
inline bool pick_jump_target(const std::vector<JumpPartner>& partners, uint32_t here, uint8_t to, bool skip_mine,
                             uint8_t& id, uint32_t& star, bool allies_only = false, bool* blocked_rival = nullptr)
{
    if (blocked_rival)
        *blocked_rival = false;
    for (auto& p : partners) {
        if (p.id != to && to != 0xFF)
            continue;
        if (allies_only && !p.allied) {
            if (blocked_rival)
                *blocked_rival = true;
            continue;
        }
        if (p.star && (!skip_mine || p.star != here)) {
            id = p.id;
            star = p.star;
            return true;
        }
    }
    return false;
}

// ---------------- raids I aborted on mirror colonies (BUG-0136) ----------------
// space_allies keeps the raids it aborted (pointers only compared) so that a watched raid that
// ends by its abort does not count as won. An aborted raid that was never watched (still accepted,
// state 2) used to stay in the set for good, also across sessions: a later raid at the recycled
// address that was won counted as aborted, and the owner's raid was never completed. After every
// look at the watched raids, only aborted raids that are watched stay.
template <typename Watched>
inline void prune_aborted(std::set<void*>& aborted, const Watched& watched)
{
    for (auto it = aborted.begin(); it != aborted.end();)
        it = watched.count(*it) ? std::next(it) : aborted.erase(it);
}

// BUG-1977: a delayed victory applies only to the raid the colony owner advertised.
// The mission pointer is an identity only and is never dereferenced after capture.
struct ColonyRaid {
    uint32_t epoch = 0;
    const void* mission = nullptr;
    uint32_t serial = 0;

    bool operator==(const ColonyRaid&) const = default;
    bool accepts_defense(const ColonyRaid& active, double age, bool permitted) const
    {
        return permitted && epoch && mission && age >= 0.0 && age <= 300.0 && *this == active;
    }
};

// ---------------- an armada wave on the host's return to the colony (BUG-0227) ----------------
enum class WaveReturn { Fail, Won, Resume, NewRaid };
// away_result: the end state of the wave's raid seen while the host was away (0 none, 5 defended,
// 6 lost/plundered); running: the wave's mission is still a raid on the colony. A raid lost while
// away fails the contract, one defended counts as the wave won; else a running raid is resumed and
// a gone one replaced by a new raid.
inline WaveReturn wave_on_return(int away_result, bool running)
{
    if (away_result == 6)
        return WaveReturn::Fail;
    if (away_result == 5)
        return WaveReturn::Won;
    return running ? WaveReturn::Resume : WaveReturn::NewRaid;
}

// The key of the "HP raised once" set: the ship's object serial (cGameData mID) with the fix, so a
// new ship at a freed ship's address is raised too; its pointer without (0.7.3.0). Tagged so that
// the two kinds never match.
inline uint64_t tough_key(uintptr_t ptr, uint32_t serial, bool by_serial)
{
    return by_serial ? (1ull << 40) | serial : (uint64_t)ptr;
}

// ---------------- which game an owed refund belongs to (BUG-0225, GitHub #159) ----------------
// A refund (a trade gift or sale, a spice gift) is taken from the Space game in memory and may come
// back after that game was left, saved, reloaded or replaced. Where it is paid is decided by the
// game's identity, never by an address or a global save counter:
//   * epoch: spaceext::world_epoch() (one value per Space world in memory: a load, the galaxy menu,
//     another stage or a new player cEmpire give a new one; editors and adventures keep it);
//   * game: the save file of that game, "<slot dir>\<planet>.spo" in lower case (world.cpp
//     current_game_key); "" = unknown (the menu, snapshot.spo).
// The ledger records, per (epoch, game), the sequence number of the last save of that game made
// while that very world was in memory, and per slot directory the last time a received co-op world
// replaced the slot. Memory only, never saved, never sent.
struct WorldTag {
    uint32_t epoch = 0;
    std::string game;
    uint64_t seq = 0; // the ledger's clock when the tag was taken
};
enum class OwedAction { Pay, Drop, Keep };

inline std::string game_dir(const std::string& game)
{
    size_t p = game.find_last_of('\\');
    return p == std::string::npos ? std::string() : game.substr(0, p);
}

struct WorldLedger {
    uint64_t clock = 1;
    std::map<std::pair<uint32_t, std::string>, uint64_t> saved; // (epoch, game) -> seq of the last save
    std::map<std::string, uint64_t> replaced;                    // slot dir -> seq of the last replacement

    WorldTag tag(uint32_t epoch, const std::string& game) { return {epoch, game, clock++}; }
    // a save that completed, of `game`, made while the Space world `epoch` was in memory
    void note_save(uint32_t epoch, const std::string& game)
    {
        if (!epoch || game.empty())
            return;
        saved[{epoch, game}] = clock++;
        if (saved.size() > 256) // old worlds: the oldest entry goes (a refund that old is long settled)
            saved.erase(std::min_element(saved.begin(), saved.end(),
                                         [](auto& a, auto& b) { return a.second < b.second; }));
    }
    // a received world was written into the slot `dir` (not a save of the game that was there)
    void note_replaced(const std::string& dir)
    {
        if (dir.empty())
            return;
        replaced[dir] = clock++;
        if (replaced.size() > 64)
            replaced.erase(std::min_element(replaced.begin(), replaced.end(),
                                            [](auto& a, auto& b) { return a.second < b.second; }));
    }
    bool saved_after(const WorldTag& t) const
    {
        auto it = saved.find({t.epoch, t.game});
        return it != saved.end() && it->second > t.seq;
    }
    bool replaced_after(const WorldTag& t) const
    {
        auto it = replaced.find(game_dir(t.game));
        return it != replaced.end() && it->second > t.seq;
    }
};

// What to do with a refund taken under `t`, now that the Space world `epoch_now` of the game
// `game_now` is in memory:
//   * the same world in memory: Pay;
//   * the tag's game is unknown: Drop (no game could ever be proven to lack it);
//   * that game's slot got a received world since: Drop (that game no longer exists);
//   * now another game, or an unknown one: Keep (paid when that game is loaded again);
//   * the same game file loaded again: Pay if that world was saved after the take (the file lacks
//     the items), else Drop (the reloaded game still has them).
inline OwedAction owed_action(const WorldLedger& l, const WorldTag& t, uint32_t epoch_now, const std::string& game_now)
{
    if (t.epoch && t.epoch == epoch_now)
        return OwedAction::Pay;
    if (t.game.empty())
        return OwedAction::Drop;
    if (l.replaced_after(t))
        return OwedAction::Drop;
    if (game_now.empty() || game_now != t.game)
        return OwedAction::Keep;
    return l.saved_after(t) ? OwedAction::Pay : OwedAction::Drop;
}
constexpr size_t kOwedKeepMax = 32; // owed items kept for another game: the oldest go beyond this

// ---------------- the audit items of 0.7.17 (WP-X1, fix/w77-space) ----------------
// BUG-1485 (audit SPC-6): a sale's or an offer's payment that arrives now goes into the game now only when the seller
// is in Space (`here`) in the world the spice was taken from; else it is owed (paid by the owed-sales path, which
// decides by the world tag). `by_world`: the world tags are used (spaceext::owed_id(), BUG-0225)
inline bool sale_pays_now(bool here, bool by_world, uint32_t taken_epoch, uint32_t epoch_now)
{
    return here && (!by_world || taken_epoch == epoch_now);
}

// BUG-1486 (audit SPC-11): a planet record is a colony of the host's own empire (an armada contract's target): tech
// level 5 (any empire's colony, docs/re/space.md 5.2) with a cCivData of the host's political id, and not a partner's
// own-star mirror colony that carries the host's id (space_allies.cpp add_planet_own, BUG-0543)
inline bool host_colony(int tech, const std::vector<uint32_t>& civ_pols, uint32_t my_pol, bool own_mirror)
{
    if (tech != 5 || my_pol == 0xFFFFFFFFu || own_mirror)
        return false;
    return std::find(civ_pols.begin(), civ_pols.end(), my_pol) != civ_pols.end();
}

// BUG-1489 (audit SPC-15): a partner's terraforming delta (K_TERRA). A game tool's delta per message is a small part of
// the 0..1 range of the planet record; a non-finite value (a modified peer) is refused, a finite one is clamped to
// +-kTerraDeltaMax (more than the whole range never comes from a tool). true: `out` is the delta to apply
constexpr float kTerraDeltaMax = 1.0f;
inline bool terra_delta(float d, float& out)
{
    if (!std::isfinite(d))
        return false;
    out = std::clamp(d, -kTerraDeltaMax, kTerraDeltaMax);
    return true;
}

// BUG-1482 (audit SPC-3): the host gave a stored Rivals budget to a present guest (`coop.store adopt`). It sends the
// budget with a forced K_SET (have = kSetAdopted) until the guest's own report is that budget; until then the guest's
// reports (its money before the K_SET reached it) do not replace the adopted budget.
constexpr uint8_t kSetAdopted = 3;       // K_SET have: the host's word, taken even when the budget is known
constexpr double kAdoptResend = 2.0;     // s between forced K_SETs
constexpr double kAdoptGiveUp = 600.0;   // s: a guest that never confirms (stuck in an editor) gets its reports back
struct AdoptHold {
    int v = 0;
    double since = 0, sent = -1e18;
    bool on = false;
    void start(int value, double now)
    {
        v = value;
        since = now;
        sent = -1e18;
        on = true;
    }
    // a report of the guest's budget: true = take it as its budget (a report of the adopted value ends the hold)
    bool report(int got)
    {
        if (!on)
            return true;
        if (got == v) {
            on = false;
            return true;
        }
        return false;
    }
    // send the forced K_SET now?
    bool due(double now)
    {
        if (!on)
            return false;
        if (now - since > kAdoptGiveUp) {
            on = false;
            return false;
        }
        if (now - sent < kAdoptResend)
            return false;
        sent = now;
        return true;
    }
};

// BUG-1491 (audit SPC-17): an offer of ours that no answer came for: the receiver declines an offer it holds after
// kOfferLife (its tick), so with no answer kOfferLife + kOfferAnswerSlack after it went the receiver never took it (a
// full list on a 0.7.16.1 receiver, which sends no answer then): it comes back
constexpr double kOfferAnswerSlack = 30.0;
inline bool offer_unanswered(double sent, double now, double offer_life) { return now - sent > offer_life + kOfferAnswerSlack; }

// BUG-1539: Space colonize tutorial mission (`cMissionColonize`, initial tutorial id 0x398ACA5E). When an allied
// partner colonizes the mission's target planet (or completes the initial colonize tutorial mission), space_allies
// mirrors the partner's colony onto that planet so the remaining players cannot place a colony there. Advance their
// active `cMissionColonize` (state 3, mColonizeMissionState < 2) through the game's own FinishObjective helper,
// except in Rivals mode where players compete as separate empires.
constexpr uint32_t kColonizeTutorialId = 0x398ACA5Eu;
inline bool colonize_mission_done_by_partner(bool fix, bool in_space, bool connected, bool rivals, int mission_state,
                                             uint32_t colonize_state, uint32_t mission_id, bool target_colonized_by_partner,
                                             bool partner_finished_tutorial)
{
    if (!fix || !in_space || !connected || rivals)
        return false;
    if (mission_state != 3 || colonize_state >= 2)
        return false;
    return target_colonized_by_partner || (mission_id == kColonizeTutorialId && partner_finished_tutorial);
}

// BUG-1559 (GitHub #221) & BUG-1570 (Discord Doctor): Space tutorial unlock, starter drives, and
// Flight School starter tools synchronization.
// When the host skips the Space tutorial (or completes Flight School / Story201 / scans the wreck),
// Spore sets cMissionManager +0x16/+0x17/+0x18, adds Flight School starter tools via
// cPlayerInventory::AddDefaultTools (0x00FF4590, prop 0xF0609EC3: scan, laserlevel1, abduct,
// dropcargo, healthupgrade1, energyupgrade1), and adds interplanetarydrive (0x4133FE05) /
// interstellardrive (0x2569FAE8) directly without a synced cMission::SetState reward broadcast.
// The host broadcasts its monotonic tutorial/drive/starter mask via K_MISSION with a synthetic
// mission_id sentinel (kTutorialSyncMagic | mask) so wire/space_core.h and the space wire lock stay
// unchanged while older peers still receive the drive tools from K_MISSION's tool list.
constexpr uint32_t kTutorialSyncMagic = 0x54555400u; // 'T','U','T',0
constexpr uint32_t kTutorialSyncMask = 0xFFFFFF00u;
constexpr uint32_t kToolInterstellarDrive = 0x2569FAE8u;
constexpr uint32_t kToolInterplanetaryDrive = 0x4133FE05u;
constexpr uint32_t kToolScan = 0x08EF6A62u;            // scan (prop 0xF0609EC3)
constexpr uint32_t kToolLaser1 = 0x6DB01899u;          // laserlevel1 (prop 0xF0609EC3)
constexpr uint32_t kToolLaser2 = 0x6DB0189Au;          // laserlevel2
constexpr uint32_t kToolLaser3 = 0x6DB0189Bu;          // laserlevel3
constexpr uint32_t kToolPulse1 = 0x7B76E38Fu;          // pulselevel1
constexpr uint32_t kToolPulse2 = 0x7B76E38Cu;          // pulselevel2
constexpr uint32_t kToolPulse3 = 0x7B76E38Du;          // pulselevel3
constexpr uint32_t kToolProton1 = 0xFC220278u;         // protonmissilelevel1
constexpr uint32_t kToolProton2 = 0xFC22027Bu;         // protonmissilelevel2
constexpr uint32_t kToolProton3 = 0xFC22027Au;         // protonmissilelevel3
constexpr uint32_t kToolAbduct = 0xF58C1654u;          // abduct (prop 0xF0609EC3)
constexpr uint32_t kToolDropCargo = 0xD001F5E2u;       // dropcargo (prop 0xF0609EC3)
constexpr uint32_t kToolHealth1 = 0x88914EF2u;         // healthupgrade1 (prop 0xF0609EC3)
constexpr uint32_t kToolHealth2 = 0x88914EF1u;         // healthupgrade2
constexpr uint32_t kToolHealth3 = 0x88914EF0u;         // healthupgrade3
constexpr uint32_t kToolHealth4 = 0x88914EF7u;         // healthupgrade4
constexpr uint32_t kToolHealth5 = 0x88914EF6u;         // healthupgrade5
constexpr uint32_t kToolEnergy1 = 0x33E11760u;         // energyupgrade1 (prop 0xF0609EC3)
constexpr uint32_t kToolEnergy2 = 0x33E11763u;         // energyupgrade2
constexpr uint32_t kToolEnergy3 = 0x33E11762u;         // energyupgrade3
constexpr uint32_t kToolEnergy4 = 0x33E11765u;         // energyupgrade4
constexpr uint32_t kToolEnergy5 = 0x33E11764u;         // energyupgrade5
constexpr uint32_t kToolInterstellarUp1 = 0x4F320866u; // interstellardrive_upgrade1
constexpr uint32_t kToolInterstellarUp2 = 0x4F320865u; // interstellardrive_upgrade2
constexpr uint32_t kToolInterstellarUp3 = 0x4F320864u; // interstellardrive_upgrade3
constexpr uint32_t kToolInterstellarUp4 = 0x4F320863u; // interstellardrive_upgrade4
constexpr uint32_t kToolInterstellarUp5 = 0x4F320862u; // interstellardrive_upgrade5

inline bool is_laser_tool(uint32_t h) { return h == kToolLaser1 || h == kToolLaser2 || h == kToolLaser3; }
inline bool is_health_tool(uint32_t h)
{
    return h == kToolHealth1 || h == kToolHealth2 || h == kToolHealth3 || h == kToolHealth4 || h == kToolHealth5;
}
inline bool is_energy_tool(uint32_t h)
{
    return h == kToolEnergy1 || h == kToolEnergy2 || h == kToolEnergy3 || h == kToolEnergy4 || h == kToolEnergy5;
}
inline bool is_interstellar_tool(uint32_t h)
{
    return h == kToolInterstellarDrive || h == kToolInterstellarUp1 || h == kToolInterstellarUp2 ||
           h == kToolInterstellarUp3 || h == kToolInterstellarUp4 || h == kToolInterstellarUp5;
}

// BUG-1570: When restoring a guest's kept cargo hold (`apply_inv` in space_trade.cpp), never strip
// permanent Flight School starter tools or starter drives that already exist in the loaded host save
// just because an older kept-hold record (saved pre-Flight-School) lacked them. For upgraded tool lines,
// protect the base tier only when the kept hold has no higher-tier replacement in that same line.
inline bool keep_starter_in_restore(bool starter_fix, uint32_t tool_hash, const std::vector<uint32_t>& want_tools)
{
    if (!starter_fix)
        return false;
    if (tool_hash == kToolScan || tool_hash == kToolAbduct || tool_hash == kToolDropCargo ||
        tool_hash == kToolInterplanetaryDrive)
        return true;
    if (tool_hash == kToolLaser1)
        return std::none_of(want_tools.begin(), want_tools.end(), is_laser_tool);
    if (tool_hash == kToolHealth1)
        return std::none_of(want_tools.begin(), want_tools.end(), is_health_tool);
    if (tool_hash == kToolEnergy1)
        return std::none_of(want_tools.begin(), want_tools.end(), is_energy_tool);
    if (tool_hash == kToolInterstellarDrive)
        return std::none_of(want_tools.begin(), want_tools.end(), is_interstellar_tool);
    return false;
}

constexpr uint8_t kTutFirstComm = 1u << 0;           // cMissionManager +0x16 mbFirstCommunication
constexpr uint8_t kTutFlightSchool = 1u << 1;        // cMissionManager +0x17 mbFlightSchoolFinished
constexpr uint8_t kTutMission201 = 1u << 2;          // cMissionManager +0x18 mbMission201Finished
constexpr uint8_t kTutInterstellarDrive = 1u << 3;   // tool 0x2569FAE8 (interstellardrive or upgrade1..5)
constexpr uint8_t kTutInterplanetaryDrive = 1u << 4; // tool 0x4133FE05 (interplanetarydrive)
constexpr uint8_t kTutStarterKit = 1u << 5;          // BUG-1570: Flight School starter tools (0xF0609EC3)
constexpr uint8_t kTutAllBits = kTutFirstComm | kTutFlightSchool | kTutMission201 | kTutInterstellarDrive |
                                kTutInterplanetaryDrive | kTutStarterKit;

struct TutorialState {
    bool first_comm = false;
    bool flight_school = false;
    bool mission201 = false;
    bool has_interstellar = false;
    bool has_interplanetary = false;
    bool has_starter_kit = false; // host mask bit 5
    bool has_scan = false;
    bool has_laser = false;       // laserlevel1..3
    bool has_abduct = false;
    bool has_drop_cargo = false;
    bool has_health = false;      // healthupgrade1..5
    bool has_energy = false;      // energyupgrade1..5
};

struct TutorialApply {
    bool set_first_comm = false;
    bool set_flight_school = false;
    bool set_mission201 = false;
    bool grant_interstellar = false;
    bool grant_interplanetary = false;
    bool grant_scan = false;
    bool grant_laser = false;
    bool grant_abduct = false;
    bool grant_drop_cargo = false;
    bool grant_health = false;
    bool grant_energy = false;
    bool any_flag() const { return set_first_comm || set_flight_school || set_mission201; }
    bool any_drive() const { return grant_interstellar || grant_interplanetary; }
    bool any_starter() const
    {
        return grant_scan || grant_laser || grant_abduct || grant_drop_cargo || grant_health || grant_energy;
    }
    bool any() const { return any_flag() || any_drive() || any_starter(); }
};

inline uint8_t tutorial_pack(const TutorialState& s)
{
    uint8_t m = 0;
    if (s.first_comm)
        m |= kTutFirstComm;
    if (s.flight_school)
        m |= kTutFlightSchool;
    if (s.mission201)
        m |= kTutMission201;
    if (s.has_interstellar)
        m |= kTutInterstellarDrive;
    if (s.has_interplanetary)
        m |= kTutInterplanetaryDrive;
    if (s.has_starter_kit)
        m |= kTutStarterKit;
    return m;
}

inline TutorialState tutorial_unpack(uint8_t mask)
{
    TutorialState s;
    s.first_comm = (mask & kTutFirstComm) != 0;
    s.flight_school = (mask & kTutFlightSchool) != 0;
    s.mission201 = (mask & kTutMission201) != 0;
    s.has_interstellar = (mask & kTutInterstellarDrive) != 0;
    s.has_interplanetary = (mask & kTutInterplanetaryDrive) != 0;
    s.has_starter_kit = (mask & kTutStarterKit) != 0;
    return s;
}

inline uint32_t tutorial_sync_mission_id(uint8_t mask) { return kTutorialSyncMagic | (mask & kTutAllBits); }

inline bool is_tutorial_sync_mission_id(uint32_t mission_id, uint8_t& out_mask)
{
    if ((mission_id & kTutorialSyncMask) != kTutorialSyncMagic)
        return false;
    out_mask = (uint8_t)(mission_id & kTutAllBits);
    return true;
}

// Decide which monotonic tutorial unlocks, starter drives, and Flight School starter tools
// to apply from a peer's mask (bidirectional in Space Together: BUG-1648 / BUG-1731).
// Never downgrades flags (1 -> 0) and never removes tools. Respects elsewhere / space_other
// and delays tool grants while space_trade is restoring a rejoined guest's kept cargo hold (hold_grants).
inline TutorialApply tutorial_sync_decide(bool fix, bool is_host, bool in_space, bool connected, bool elsewhere,
                                          bool space_other, bool hold_grants, bool has_mission_mgr, bool has_inventory,
                                          uint8_t host_mask, const TutorialState& guest, bool starter_fix = true)
{
    (void)is_host;
    TutorialApply out;
    if (!fix || !in_space || !connected || elsewhere || space_other)
        return out;
    TutorialState host = tutorial_unpack(host_mask);
    if (has_mission_mgr) {
        out.set_first_comm = host.first_comm && !guest.first_comm;
        out.set_flight_school = host.flight_school && !guest.flight_school;
        out.set_mission201 = host.mission201 && !guest.mission201;
    }
    if (has_inventory && !hold_grants) {
        out.grant_interstellar = host.has_interstellar && !guest.has_interstellar;
        out.grant_interplanetary = host.has_interplanetary && !guest.has_interplanetary;
        if (starter_fix && (host.flight_school || host.has_starter_kit)) {
            out.grant_scan = !guest.has_scan;
            out.grant_laser = !guest.has_laser;
            out.grant_abduct = !guest.has_abduct;
            out.grant_drop_cargo = !guest.has_drop_cargo;
            out.grant_health = !guest.has_health;
            out.grant_energy = !guest.has_energy;
        }
    }
    return out;
}

// Host side: decide whether to broadcast the current tutorial/drive mask now.
inline bool tutorial_sync_should_send(bool fix, bool is_host, bool in_space, bool connected, uint8_t cur_mask,
                                      uint8_t last_sent_mask, uint32_t cur_epoch, uint32_t last_sent_epoch,
                                      uint64_t cur_peers_mask, uint64_t last_sent_peers_mask)
{
    if (!fix || !is_host || !in_space || !connected || cur_mask == 0 || cur_peers_mask == 0)
        return false;
    if (cur_epoch != last_sent_epoch)
        return true;
    if (cur_mask != last_sent_mask)
        return true;
    if ((cur_peers_mask & ~last_sent_peers_mask) != 0)
        return true;
    return false;
}

// BUG-1582: Co-op Space contracts must never auto-offer in Space Rivals (regardless of space.contracts period),
// and an active/pending contract must reset cleanly when the Space world changes so timers never leak across saves.
inline bool contract_auto_offer_allowed(bool fix, bool in_space, bool has_partners, double period,
                                        bool space_rivals_active, bool legacy_rivals)
{
    if (!in_space || !has_partners || period <= 0.0)
        return false;
    if (fix && (space_rivals_active || legacy_rivals))
        return false;
    return true;
}

inline bool contract_should_reset_on_world_change(bool fix, uint32_t contract_epoch, uint32_t cur_epoch,
                                                  bool has_contract)
{
    return fix && has_contract && contract_epoch != 0 && cur_epoch != 0 && contract_epoch != cur_epoch;
}

// BUG-1582: In Space Rivals PvP, prefer the rival's mirror empire political ID for war puppets so Spore labels
// their ship with their empire name instead of "Pirates" (0xFFFFFFFF), falling back to enemy_fallback when no
// mirror empire exists yet.
inline uint32_t rival_puppet_pol(bool fix, bool rivals_on, bool at_war, uint32_t my_pol, uint32_t rival_mirror_pol,
                                 uint32_t enemy_fallback = 0xFFFFFFFFu)
{
    if (!rivals_on || !at_war)
        return my_pol;
    if (fix && rival_mirror_pol != 0 && rival_mirror_pol != 0xFFFFFFFFu && rival_mirror_pol != my_pol)
        return rival_mirror_pol;
    return enemy_fallback;
}

// BUG-1730: Resolve attacker political ID when replaying a remote player's damage/city destruction on
// NPCs or colonies. In Space Rivals, never attribute a rival's attack to our own empire (`my_pol`): use
// the sender's local rival mirror empire ID if known, else 0xFFFFFFFFu (except on pirate victims whose own
// political ID is 0xFFFFFFFFu, where Spore drops -1 vs -1 hits).
inline uint32_t remote_attack_pol(bool rivals_on, uint32_t my_pol, uint32_t rival_mirror_pol, uint32_t victim_pol,
                                  bool at_war = false)
{
    if (!rivals_on)
        return (at_war && victim_pol == my_pol) ? 0xFFFFFFFFu : my_pol;
    if (rival_mirror_pol != 0 && rival_mirror_pol != 0xFFFFFFFFu && rival_mirror_pol != my_pol &&
        rival_mirror_pol != victim_pol)
        return rival_mirror_pol;
    if (victim_pol == 0xFFFFFFFFu)
        return (my_pol != 0 && my_pol != 0xFFFFFFFFu) ? my_pol : 0xFFFFFFFEu;
    return 0xFFFFFFFFu;
}

// BUG-1730: Weapon strategies that can deal delayed null-attacker AoE/splash damage after FireTool returns.
inline bool is_aoe_player_fx_strategy(uint32_t strategy_id)
{
    switch (strategy_id) {
    case 0x6CB0B689u: // cDefaultAoETool
    case 0x8A8B6F35u: // cArtilleryWeaponStrategy
    case 0x0EB54070u: // cDragInputProjectileToolStrategy
    case 0x68ECCB0Au: // cDeepSpaceProjectileToolStrategy
        return true;
    default:
        return false;
    }
}

// BUG-1614: Space star generation inputs that a mission/tutorial caller of RequirePlanetsForStar
// (such as 0x00C5FBB1) can alter on one player's copy (a non-null p3 template and/or clearing
// star +0x5C bit 0x1000). Cached per Space world epoch so another player who later flies to the
// same unvisited star with p3 == nullptr applies the exact same template and 0x1000 flag.
struct StarGenParams {
    uint32_t star = 0;
    uint8_t flags = 0; // bit 0: has_tpl, bit 1: star +0x5C bit 0x1000
    uint32_t tpl[3] = {0, 0, 0};

    bool has_tpl() const { return (flags & 1u) != 0; }
    bool flag_1000() const { return (flags & 2u) != 0; }
    bool operator==(const StarGenParams& o) const
    {
        return star == o.star && flags == o.flags && tpl[0] == o.tpl[0] && tpl[1] == o.tpl[1] && tpl[2] == o.tpl[2];
    }
};

struct StarGenCache {
    static constexpr size_t kMax = 512;
    uint32_t epoch = 0;
    std::map<uint32_t, StarGenParams> entries;

    void clear()
    {
        epoch = 0;
        entries.clear();
    }

    void sync_epoch(uint32_t ep)
    {
        if (ep != epoch) {
            entries.clear();
            epoch = ep;
        }
    }

    // Record star generation parameters for `ep`. Returns true if new or changed.
    bool note(uint32_t ep, const StarGenParams& p)
    {
        if (!p.star || (!p.has_tpl() && p.flag_1000()))
            return false;
        sync_epoch(ep);
        auto it = entries.find(p.star);
        if (it != entries.end()) {
            if (it->second == p)
                return false;
            it->second = p;
            return true;
        }
        if (entries.size() >= kMax)
            entries.erase(entries.begin());
        entries[p.star] = p;
        return true;
    }

    bool lookup(uint32_t ep, uint32_t star, StarGenParams& out) const
    {
        if (!star || ep != epoch)
            return false;
        auto it = entries.find(star);
        if (it == entries.end())
            return false;
        out = it->second;
        return true;
    }

    // Apply cached peer generation inputs before a local RequirePlanetsForStar call whose caller
    // passed p3 == nullptr. Updates bit 0x1000 of star_flags and sets out_use_tpl / out_tpl.
    bool apply_to_call(uint32_t ep, uint32_t star, bool caller_has_tpl, uint32_t& star_flags, uint32_t out_tpl[3],
                       bool& out_use_tpl) const
    {
        out_use_tpl = false;
        if (caller_has_tpl)
            return false;
        StarGenParams rec;
        if (!lookup(ep, star, rec))
            return false;
        if (rec.flag_1000())
            star_flags |= 0x1000u;
        else
            star_flags &= ~0x1000u;
        if (rec.has_tpl()) {
            out_tpl[0] = rec.tpl[0];
            out_tpl[1] = rec.tpl[1];
            out_tpl[2] = rec.tpl[2];
            out_use_tpl = true;
        }
        return true;
    }
};

// ---------------- deterministic planet spice & name seeding (BUG-1615, GitHub #224) ----------------
// AssignPlanetSpice (0x103CA50) runs lazily on system entry (cPlanet::SetRecord 0xC718F0),
// outside RequirePlanetsForStar, drawing RandomFloat from the global RNG over trading->mSpices
// (+0x20), which FillNPCStore (0x103CD10) shuffles in place. Seeding from PlanetID and sorting
// mSpices before the roll gives every player the same spice color on the same planet.
struct SpiceKey {
    uint32_t i, t, g;
};

inline void sort_spice_keys(SpiceKey* b, SpiceKey* e)
{
    if (!b || !e || e <= b)
        return;
    std::sort(b, e, [](const SpiceKey& a, const SpiceKey& c) {
        return a.i != c.i ? a.i < c.i : a.t != c.t ? a.t < c.t : a.g < c.g;
    });
}

inline uint32_t spice_seed(uint32_t planet_id)
{
    return (planet_id * 0x9E3779B1u ^ 0x53504943u) | 1u;
}

// GenerateRandomName (0x5ED000) inside GeneratePlanetsForStar checks a per-session used-names
// set and retries on collisions, so its draw count varies. Routing its draws to a dedicated
// per-call generator seeded from (star_seed, name_seq, kind) keeps planet geometry/count
// untouched while giving players with the same locale identical planet names.
inline uint32_t planet_name_seed(uint32_t star_seed, uint32_t seq, uint32_t kind)
{
    uint32_t h = star_seed ^ (seq * 0x9E3779B1u) ^ (kind * 0x85EBCA6Bu);
    h = (h ^ (h >> 16)) * 0x27D4EB2Du;
    return (h ^ (h >> 15)) | 1u;
}

// ---------------- Space wire & tool validation (BUG-1695, BUG-1699, BUG-1702) ----------------
// Real Spore noun IDs and Object::Cast type IDs verified against GOG 2024 SporeApp.exe.
constexpr uint32_t kCityNoun = 0x018C43E8u;
constexpr uint32_t kUfoNoun = 0x018EBADCu;
constexpr uint32_t kCityHallNoun = 0x018EA1EBu;
constexpr uint32_t kHouseNoun = 0x018EB106u;
constexpr uint32_t kFactoryNoun = 0x018EA2CCu;
constexpr uint32_t kEntertainmentNoun = 0x01A56ABAu;
constexpr uint32_t kBuildingNoun = 0x070703B3u;
constexpr uint32_t kTurretNoun = 0x0436F342u;
constexpr uint32_t kCreatureNoun = 0x018EB45Eu;
constexpr uint32_t kCitizenNoun = 0x018EB4B7u;
constexpr uint32_t kVehicleNoun = 0x018C6DE8u;
constexpr uint32_t kTribeHutNoun = 0x01E4DAAEu;
constexpr uint32_t kTribeToolNoun = 0x018C8F0Cu;
constexpr uint32_t kPlanetaryArtifactNoun = 0x02DD8C42u;
constexpr uint32_t kBundleNoun = 0x018C431Cu;
constexpr uint32_t kFruitNoun = 0x02C9CC91u;
constexpr uint32_t kOrnamentNoun = 0x018C88E4u;
constexpr uint32_t kCivilizationNoun = 0x018C816Au;
constexpr uint32_t kCityWallsNoun = 0x018C7C97u;
constexpr uint32_t kCityTerritoryNoun = 0x0244FB08u;
constexpr uint32_t kCommodityNodeNoun = 0x0403DF5Cu;
constexpr uint32_t kPropNoun = 0x03A2511Eu;
constexpr uint32_t kToolObjectNoun = 0x04E3FAB5u;
constexpr uint32_t kCityType = 0xEE9B2232u;
constexpr uint32_t kCombatantType = 0x013F94D4u;

constexpr uint32_t kColonyOpSell = 0x035DA7E9u;
constexpr uint32_t kColonyOpDemolish = 0x035EEE4Du;
constexpr uint32_t kColonyOpRepairHall = 0x03E7DE8Fu;
constexpr uint32_t kColonyOpDestroyHall = 0x03E7DE95u;

// Whitelist of cSpaceToolData::mStrategyID (+0x178) values for combat weapon/beam/AoE visuals.
// Non-weapon strategies (Abduct, Scan, DropCargo, PlaceColony, Repair, PlaceObject, MindErase,
// CropCircles, Genesis, Toggle/default) and superweapon tools are excluded so they never falsely
// broadcast or replay as cosmetic weapon fire on partner ship puppets (BUG-1695).
inline bool is_broadcastable_player_fx_tool(uint32_t strategy_id, uint32_t tool_inst)
{
    if (!tool_inst)
        return false;
    // Never replay superweapons or colony placement through cosmetic FireTool FX.
    if (tool_inst == 0x05475298u || // Planet Buster
        tool_inst == 0x1CC65FA3u || // Fanatical Frenzy
        tool_inst == 0xA43B6F38u || // Gravitation Wave
        tool_inst == 0x733B280Cu)   // Colony Incredi-Pak
        return false;
    switch (strategy_id) {
    case 0x2FD3EB55u: // cDefaultProjectileWeapon
    case 0xFC20C32Du: // cDefaultBeamTool
    case 0x6CB0B689u: // cDefaultAoETool
    case 0x8A8B6F35u: // cArtilleryWeaponStrategy
    case 0x0EB54070u: // cDragInputProjectileToolStrategy
    case 0x68ECCB0Au: // cDeepSpaceProjectileToolStrategy
    case 0x00BE727Bu: // cTurretDefenseMissileWeapon
    case 0x47531ACDu: // cTurretFlakWeapon
        return true;
    default:
        return false;
    }
}

// Validate all 13 float fields (+0x04..+0x37: pos[3], scale, 3x3 rot) of a 56-byte Math::Transform (BUG-1702).
inline bool finite_transform(const uint8_t xf[0x38])
{
    if (!xf)
        return false;
    for (size_t off = 4; off < 0x38; off += 4) {
        float v = 0.f;
        std::memcpy(&v, xf + off, sizeof v);
        if (!std::isfinite(v))
            return false;
    }
    return true;
}

inline bool is_colony_building_noun(uint32_t noun)
{
    switch (noun) {
    case kCityHallNoun:
    case kHouseNoun:
    case kFactoryNoun:
    case kEntertainmentNoun:
    case kBuildingNoun:
        return true;
    default:
        return false;
    }
}

// Strict whitelist of non-UFO (noun, cCombatant subobject offset) pairs accepted by WC_DAMAGE (BUG-1702).
// Pass 2 (#302 #7): Include cToolObject (0x04E3FAB5) and cVehicle (0x018C6DE8) whose cCombatant lives at +0x508.
inline bool is_valid_world_combat_target(uint32_t noun, uint16_t off)
{
    if (noun == kUfoNoun)
        return false;
    if (off == 0x120u) {
        return is_colony_building_noun(noun) || noun == kCityNoun || noun == kTribeHutNoun || noun == kTribeToolNoun;
    }
    if (off == 0x508u)
        return noun == kToolObjectNoun || noun == kVehicleNoun;
    if (off == 0x588u)
        return noun == kTurretNoun;
    if (off == 0x5A8u)
        return noun == kCreatureNoun || noun == kCitizenNoun;
    return false;
}

inline bool is_valid_destroy_city_noun(uint32_t noun) { return noun == kCityNoun; }

inline bool is_valid_colony_op(uint32_t msg, uint32_t noun)
{
    if (msg == kColonyOpRepairHall || msg == kColonyOpDestroyHall)
        return is_colony_building_noun(noun);
    if (msg == kColonyOpSell)
        return is_colony_building_noun(noun) || noun == kTurretNoun;
    if (msg == kColonyOpDemolish)
        return noun == kCityNoun || is_colony_building_noun(noun);
    return false;
}

// Verify post-condition of native cSimulatorSpaceGame::HandleMessage colony ops (EP1 0x0100B730)
// before broadcasting WC_COLONY_OP so failed repairs (insufficient funds) or failed sells never sync.
inline constexpr bool colony_op_succeeded(uint32_t msg, bool pre_alive, int pre_dmg_state, bool post_alive,
                                          int post_dmg_state)
{
    if (!pre_alive)
        return false;
    if (msg == kColonyOpRepairHall)
        return pre_dmg_state == 2 && post_alive && post_dmg_state != 2;
    if (msg == kColonyOpSell || msg == kColonyOpDemolish || msg == kColonyOpDestroyHall)
        return !post_alive;
    return false;
}

// Resolution of the disabled ship after the outside-frame queue and any modal UI delay.
enum class DownAction { Cancel, Repair, Wait, Destroy };

inline constexpr DownAction resolve_down_end(bool rescued, bool death_pending, bool connected, bool blocked,
                                              bool same_ship, bool down_world_fix = true)
{
    if (!connected || (down_world_fix && !same_ship))
        return DownAction::Cancel;
    if (rescued)
        return DownAction::Repair;
    if (!death_pending)
        return DownAction::Cancel;
    return blocked ? DownAction::Wait : DownAction::Destroy;
}

// Space ship respawn softlock recovery (BUG-1618 / P0-16): cSPGameDataUFO::OnMessage (EP1 0x00C3B6C0)
// ignores 0x67B2A95 whenever ufo+0x7F0 (kCinematic) == 0. When cin == 0, invoke ExitToSpace directly.
enum class RespawnRecoveryAction : uint8_t {
    None = 0,
    PostRetryMsg = 1,
    DirectExitToSpace = 2,
};

inline constexpr RespawnRecoveryAction choose_respawn_recovery(bool fix_on, bool down, int state, uint32_t cin,
                                                               float hp, float max_hp)
{
    bool dead_with_cin = (state == 2 && cin != 0u);
    bool dead_no_cin = fix_on && !down && cin == 0u && (state == 2 || (max_hp > 0.0f && hp <= 0.0f));
    if (dead_with_cin)
        return RespawnRecoveryAction::PostRetryMsg;
    if (dead_no_cin)
        return RespawnRecoveryAction::DirectExitToSpace;
    return RespawnRecoveryAction::None;
}

// Kept-hold restore (P0-18): adjust cargo slots AFTER restoring tools so kCargoSlotsType (+5) tools
// added during restore never compound extra slots across rejoins.
inline constexpr int restore_target_cargo_slots(int want_slots, int slots_before_tools, bool keep_slots_fix)
{
    if (want_slots < 0)
        return -1;
    if (keep_slots_fix)
        return want_slots;
    return want_slots > slots_before_tools ? want_slots : slots_before_tools;
}

// Build base-to-target prerequisite chain for a tool using GetUpgradeID (EP1 0x0104BE90), stopping
// at the first owned prerequisite or standalone root tool. Bounded and cycle-safe.
template <class HasTool, class GetPrereq>
inline std::vector<uint32_t> build_tool_prereq_chain(uint32_t target, HasTool has_tool, GetPrereq get_prereq,
                                                     size_t max_depth = 16)
{
    std::vector<uint32_t> rev;
    if (!target || has_tool(target))
        return rev;
    uint32_t cur = target;
    for (size_t depth = 0; depth < max_depth && cur != 0u; depth++) {
        if (std::find(rev.begin(), rev.end(), cur) != rev.end())
            break;
        rev.push_back(cur);
        uint32_t prereq = get_prereq(cur);
        if (!prereq || has_tool(prereq))
            break;
        cur = prereq;
    }
    std::reverse(rev.begin(), rev.end());
    return rev;
}

// Deferred Space_BuyStar ownership transfer promotion (P0-20): TryPurchaseOffer (EP1 0x0102D1C0)
// records star->mID into cCommManager+0x74; actual TransferStarOwnership runs later inside
// cCommManager::OnShutdown0 (EP1 0x00AE9ED0), which hooks as mode=0 and must be promoted to mode=2.
struct PendingStarPurchase {
    uint32_t star_id = 0;
    uint32_t epoch = 0;

    void record(uint32_t sid, uint32_t ep)
    {
        star_id = sid;
        epoch = ep;
    }

    void clear()
    {
        star_id = 0;
        epoch = 0;
    }

    uint8_t promote_transfer_mode(uint8_t mode, uint32_t sid, uint32_t ep, uint32_t after_owner, uint32_t my_pol)
    {
        if (mode == 0 && star_id != 0u && star_id == sid && epoch == ep && after_owner == my_pol) {
            clear();
            return 2;
        }
        return mode;
    }
};

inline bool is_abductable_noun(uint32_t noun)
{
    switch (noun) {
    case kCreatureNoun:
    case kCitizenNoun:
    case kVehicleNoun:
    case kPlanetaryArtifactNoun:
    case kBundleNoun:
    case kFruitNoun:
    case kOrnamentNoun:
    case kPropNoun:
    case kTribeToolNoun:
        return true;
    default:
        return false;
    }
}

// Insert into a map<uint32_t, vector<Val>> without creating empty map entries past max_keys (BUG-1699).
template <typename Map, typename Val>
inline bool try_push_capped_map(Map& m, uint32_t key, const Val& val, size_t max_keys, size_t max_per_key)
{
    auto it = m.find(key);
    if (it != m.end()) {
        if (it->second.size() >= max_per_key)
            return false;
        it->second.push_back(val);
        return true;
    }
    if (m.size() >= max_keys || max_per_key == 0)
        return false;
    m[key].push_back(val);
    return true;
}

// Bounded, world-epoch-tagged deferred queue (BUG-1699): drops stale items on world change and caps growth.
template <typename T>
struct EpochQueue {
    uint32_t epoch = 0;
    std::vector<T> items;

    void clear()
    {
        items.clear();
        epoch = 0;
    }

    bool empty() const { return items.empty(); }
    size_t size() const { return items.size(); }

    void push(uint32_t cur_epoch, T val, size_t cap)
    {
        if (!cur_epoch || cap == 0)
            return;
        if (items.empty() || epoch != cur_epoch) {
            items.clear();
            epoch = cur_epoch;
        }
        if (items.size() >= cap)
            items.erase(items.begin());
        items.push_back(std::move(val));
    }

    std::vector<T> take_if_epoch(uint32_t cur_epoch)
    {
        std::vector<T> out;
        if (epoch != cur_epoch) {
            items.clear();
            epoch = 0;
            return out;
        }
        out = std::move(items);
        items.clear();
        return out;
    }
};

// Bounded, world-epoch-tagged unique uint32 set (BUG-1699).
struct EpochSet {
    uint32_t epoch = 0;
    std::set<uint32_t> items;

    void clear()
    {
        items.clear();
        epoch = 0;
    }

    bool empty() const { return items.empty(); }
    size_t size() const { return items.size(); }

    bool insert(uint32_t cur_epoch, uint32_t val, size_t cap)
    {
        if (!cur_epoch || cap == 0)
            return false;
        if (items.empty() || epoch != cur_epoch) {
            items.clear();
            epoch = cur_epoch;
        }
        if (items.count(val))
            return false;
        if (items.size() >= cap)
            return false;
        items.insert(val);
        return true;
    }

    bool drop_if_stale(uint32_t cur_epoch)
    {
        if (items.empty() || epoch == cur_epoch)
            return false;
        items.clear();
        epoch = 0;
        return true;
    }
};

// BUG-1734 / BUG-1869: Whitelist of valid, non-cheat, non-duplicated Space cBadgeManager event IDs safe to sync
// across Space Together co-op partners over K_BADGE_PROGRESS, verified against SporeApp.exe
// BadgeManager_GetEventCount (0x00FE5440..0x00FE58A8).
// Excludes 0x1D (Joker cheat lock), 0x0C (BadgePoints derived aggregate), out-of-range keys (> 0x27),
// and side-effect events already driven locally when synced colonies, diplomacy, terraforming, missions,
// trade routes, or star ownership transfers apply. Allows 0x07 (Gopher), 0x08 (Cleaner), 0x09 (Eco Hero),
// 0x0A (Zoologist), and combat/exploration/discovery events.
inline bool is_syncable_badge_event(uint32_t event_id)
{
    if (event_id > 0x27u)
        return false;
    switch (event_id) {
    case 0x00u: // Colonist - Planets Colonized (driven by colony sync)
    case 0x01u: // Diplomat - Alliances Formed (driven by diplomacy sync)
    case 0x03u: // Terra-Wrangler - Planets Terraformed (driven by terraforming sync)
    case 0x04u: // Traveler - Empires Met (driven by diplomacy sync)
    case 0x05u: // Warmonger - Wars Started (driven by diplomacy sync)
    case 0x0Cu: // BadgePoints (derived aggregate from GiveBadge)
    case 0x0Eu: // Missionista - Missions Completed (driven by K_MISSION)
    case 0x19u: // Trader - Trade Routes Established (driven by K_TRADE_ROUTE)
    case 0x1Au: // Economist - Systems Bought (driven by K_STAR_OWNER)
    case 0x1Bu: // Conqueror - Planets Conquered (driven by K_STAR_OWNER)
    case 0x1Du: // Joker cheat lock (NEVER sync!)
        return false;
    default:
        return true;
    }
}

// BUG-1731: Safe LRU eviction for space_eco g_kept / g_kept_t that never dereferences g_kept_t.end()
// even if g_kept and g_kept_t ever get out of sync.
template <typename MapVal>
inline void eco_lru_evict(std::map<uint32_t, MapVal>& kept, std::map<uint32_t, double>& kept_t, size_t max_entries)
{
    while (kept.size() > max_entries) {
        if (kept_t.empty()) {
            kept.erase(kept.begin());
            continue;
        }
        auto old = std::min_element(kept_t.begin(), kept_t.end(),
                                    [](const auto& a, const auto& b) { return a.second < b.second; });
        uint32_t k = old->first;
        kept_t.erase(old);
        kept.erase(k);
    }
}

// BUG-1733: On partner disconnect before K_ACK, never refund already-delivered K_TOOL / K_SELL offers
// (matches on_session_end BUG-0542 rule and prevents deterministic item/spice duplication).
inline bool should_refund_on_peer_leave(bool delivered_fix, bool delivered, bool is_offer)
{
    return !delivered_fix || !delivered || is_offer;
}

// BUG-1734: Bounded colony city-blob reassembler with 128-bit chunk deduplication and TTL eviction.
// Prevents unbounded 60 KB/packet OOM in g_city_asm and duplicate-offset half-zeroed assembly corruption.
struct CityAsmTable {
    static constexpr size_t kMaxEntries = 64;
    static constexpr size_t kPartBytes = 900;
    static constexpr size_t kBlobMax = 60000;
    static constexpr double kTtlSec = 30.0;

    struct Entry {
        uint32_t hash = 0;
        uint16_t total = 0;
        uint16_t chunks_needed = 0;
        uint16_t chunks_got = 0;
        uint64_t mask_lo = 0;
        uint64_t mask_hi = 0;
        double updated = 0.0;
        std::vector<uint8_t> d;
    };

    std::map<std::pair<uint32_t, uint32_t>, Entry> entries;

    void clear() { entries.clear(); }
    size_t size() const { return entries.size(); }

    static uint32_t fnv1a(const std::vector<uint8_t>& d)
    {
        uint32_t h = 0x811C9DC5u;
        for (uint8_t c : d)
            h = (h ^ c) * 0x01000193u;
        return h;
    }

    void evict_expired(double now)
    {
        for (auto it = entries.begin(); it != entries.end();) {
            if (now - it->second.updated > kTtlSec)
                it = entries.erase(it);
            else
                ++it;
        }
    }

    bool take(uint32_t asm_key, uint32_t planet, uint32_t hash, uint16_t total, uint16_t offset,
              const uint8_t* bytes, size_t n, double now, std::vector<uint8_t>& out)
    {
        if (!total || total > kBlobMax || !bytes || !n || (size_t)offset + n > total)
            return false;
        if ((offset % kPartBytes) != 0)
            return false;
        size_t expected_n = std::min<size_t>(kPartBytes, (size_t)total - offset);
        if (n != expected_n)
            return false;
        uint16_t idx = (uint16_t)(offset / kPartBytes);
        uint16_t needed = (uint16_t)((total + kPartBytes - 1) / kPartBytes);
        if (idx >= 128 || needed == 0 || needed > 128 || idx >= needed)
            return false;

        evict_expired(now);
        std::pair<uint32_t, uint32_t> k{asm_key, planet};
        auto it = entries.find(k);
        if (it == entries.end()) {
            while (entries.size() >= kMaxEntries) {
                auto old = std::min_element(entries.begin(), entries.end(),
                                            [](const auto& a, const auto& b) { return a.second.updated < b.second.updated; });
                entries.erase(old);
            }
            it = entries.emplace(k, Entry{}).first;
        }
        auto& a = it->second;
        if (a.hash != hash || a.total != total || a.d.size() != total) {
            a = Entry{};
            a.hash = hash;
            a.total = total;
            a.chunks_needed = needed;
            a.d.assign(total, 0);
        }
        a.updated = now;
        uint64_t& word = (idx < 64) ? a.mask_lo : a.mask_hi;
        uint64_t bit = 1ull << (idx & 63);
        if ((word & bit) == 0) {
            std::memcpy(a.d.data() + offset, bytes, n);
            word |= bit;
            a.chunks_got++;
        }
        if (a.chunks_got < a.chunks_needed)
            return false;
        bool ok = fnv1a(a.d) == a.hash;
        if (ok)
            out = std::move(a.d);
        entries.erase(it);
        return ok;
    }
};

// BUG-1734: Validate SetColors (K_COLOUR) arguments: ramp 0..64 or -1 (keep), colour indices 0..15 or -1 (keep).
inline bool is_valid_planet_colour(uint32_t ramp, uint32_t a, uint32_t b)
{
    return (ramp == 0xFFFFFFFFu || ramp <= 64u) && (a == 0xFFFFFFFFu || a < 16u) && (b == 0xFFFFFFFFu || b < 16u);
}

// BUG-1734: Validate diplomacy Event/Snap float values and record/event counts at receiver boundary.
inline bool is_valid_dip_event_scale(float scale) { return std::isfinite(scale); }

inline bool is_valid_dip_snap_counts(size_t rec_count, size_t max_recs = 512) { return rec_count <= max_recs; }

// ---------------- BUG-1814 / BUG-1815 Space Stage Gameplay Design Helpers ----------------

// GD-01 (BUG-1815): Allow "allies" (rival colony mirrors) and "finale" (Core Chronicle hook)
// whenever Space Rivals is active/wanted, even when the Rivals preset turns space.allies/finale off.
inline constexpr bool feature_allowed_for_space(bool setting_on, bool is_allies_or_finale, bool space_rivals_wanted)
{
    return setting_on || (is_allies_or_finale && space_rivals_wanted);
}

// GD-20 (BUG-1815): Co-op Space bonuses (disabled-ship rescue, +$2,000 raid bonus, +25% mission cash,
// free mission/starter tool cloning, synced AOE Repair/Rally Call, and Core fly_to) are Space Together only.
inline constexpr bool coop_space_bonus_allowed(bool space_rivals_active, bool space_rivals_wanted, bool legacy_rivals)
{
    return !space_rivals_active && !space_rivals_wanted && !legacy_rivals;
}

// GD-19 (BUG-1814): Global per-colony spice demand tracker (prevents per-seller cap bypass and money printing).
struct ColonyDemandTracker {
    static constexpr int kDefaultCap = 30;
    static constexpr double kDefaultWindow = 600.0;

    struct Window {
        double start = -1e9;
        int sold = 0;
    };

    struct ObservedSellKey {
        uint8_t seller = 0;
        uint8_t owner = 0;
        uint32_t id = 0;
        bool operator<(const ObservedSellKey& o) const
        {
            if (seller != o.seller)
                return seller < o.seller;
            if (owner != o.owner)
                return owner < o.owner;
            return id < o.id;
        }
    };

    struct ObservedSell {
        uint32_t planet = 0;
        int n = 0;
        double at = 0.0;
    };

    static constexpr size_t kMaxObservedSells = 64;

    std::map<uint32_t, Window> by_planet;
    std::map<ObservedSellKey, ObservedSell> observed_sells;

    void clear()
    {
        by_planet.clear();
        observed_sells.clear();
    }

    void clear_observed() { observed_sells.clear(); }

    int left(uint32_t planet, double now, int cap = kDefaultCap, double window = kDefaultWindow) const
    {
        if (!planet || cap <= 0)
            return 0;
        auto it = by_planet.find(planet);
        if (it == by_planet.end() || now - it->second.start > window)
            return cap;
        return std::max(0, cap - it->second.sold);
    }

    int take(uint32_t planet, int want, double now, int cap = kDefaultCap, double window = kDefaultWindow)
    {
        if (!planet || want <= 0 || cap <= 0)
            return 0;
        auto& d = by_planet[planet];
        if (now - d.start > window)
            d = {now, 0};
        int avail = std::max(0, cap - d.sold);
        int got = std::min(want, avail);
        d.sold += got;
        return got;
    }

    void note(uint32_t planet, int n, double now, double window = kDefaultWindow)
    {
        if (!planet || n <= 0)
            return;
        auto& d = by_planet[planet];
        if (now - d.start > window)
            d = {now, 0};
        d.sold += n;
    }

    // BUG-1931: an answer only releases demand reserved in its original window.
    void undo(uint32_t planet, int n, double reserved_at)
    {
        if (!planet || n <= 0)
            return;
        auto it = by_planet.find(planet);
        if (it != by_planet.end() && it->second.start <= reserved_at)
            it->second.sold = std::max(0, it->second.sold - n);
    }

    // BUG-1869: Track in-flight 3p/4p third-party K_SELL deals so a matching K_SELL_ACK undoes any
    // unfilled portion (n - got) in g_demand instead of leaking phantom demand on failed/partial sales.
    void note_observed_sell(uint8_t seller, uint8_t owner, uint32_t id, uint32_t planet, int n, double now,
                            double window = kDefaultWindow)
    {
        if (!planet || n <= 0)
            return;
        for (auto it = observed_sells.begin(); it != observed_sells.end();) {
            if (now - it->second.at > window)
                it = observed_sells.erase(it);
            else
                ++it;
        }
        ObservedSellKey k{seller, owner, id};
        auto prev = observed_sells.find(k);
        if (prev != observed_sells.end()) {
            undo(prev->second.planet, prev->second.n, prev->second.at);
            observed_sells.erase(prev);
        }
        while (observed_sells.size() >= kMaxObservedSells) {
            auto old = std::min_element(observed_sells.begin(), observed_sells.end(),
                                        [](const auto& a, const auto& b) { return a.second.at < b.second.at; });
            observed_sells.erase(old);
        }
        observed_sells[k] = {planet, n, now};
        note(planet, n, now, window);
    }

    int reconcile_observed_ack(uint8_t owner, uint8_t seller, uint32_t id, int got)
    {
        ObservedSellKey k{seller, owner, id};
        auto it = observed_sells.find(k);
        if (it == observed_sells.end())
            return 0;
        ObservedSell s = it->second;
        observed_sells.erase(it);
        int clamped = std::clamp(got, 0, s.n);
        int unfilled = s.n - clamped;
        if (unfilled > 0)
            undo(s.planet, unfilled, s.at);
        return unfilled;
    }
};

// GD-45 (BUG-1814): Empire Rank gates for Space co-op contract tool rewards (BadgeManager_GetRank is 0..10).
inline constexpr int contract_tool_min_rank(uint32_t hash)
{
    switch (hash) {
    case 0x6DB0189Au: // Laser 2
    case 0x7B76E38Cu: // Pulse 2
        return 2;
    case 0xFC22027Bu: // Proton missile 2
    case 0x4542380Au: // Shield
        return 3;
    case 0x6DB0189Bu: // Laser 3
    case 0x7B76E38Du: // Pulse 3
    case 0x44808DE7u: // Cloak
    case 0x931426A0u: // Atmosphere generator
        return 4;
    case 0xFC22027Au: // Proton missile 3
        return 5;
    default:
        return 0;
    }
}

inline constexpr bool contract_tool_allowed_for_rank(uint32_t hash, int empire_rank)
{
    if (!hash || empire_rank < 0)
        return false;
    return empire_rank >= contract_tool_min_rank(hash);
}

// BUG-1835: the local slot and host role can change before the main loop applies a result.
struct ContractRecipient {
    bool mine;
    bool pay;
    bool shared;
};

inline ContractRecipient contract_recipient(const std::vector<uint8_t>& crew, uint8_t me, bool host, bool rivals)
{
    const bool mine = std::find(crew.begin(), crew.end(), me) != crew.end();
    return {mine, rivals ? mine : host, !rivals};
}

// Immediate prerequisite required by cPlayerInventory::AddToInventory (EP1 0x00FF4780 -> 0x0104BE90 -> 0x00FF3BF0).
inline constexpr uint32_t contract_tool_prerequisite(uint32_t hash)
{
    switch (hash) {
    case kToolLaser2:
        return kToolLaser1;
    case kToolLaser3:
        return kToolLaser2;
    case kToolPulse2:
        return kToolPulse1;
    case kToolPulse3:
        return kToolPulse2;
    case kToolProton2:
        return kToolProton1;
    case kToolProton3:
        return kToolProton2;
    default:
        return 0u;
    }
}

inline constexpr uint32_t contract_tool_next_tier(uint32_t hash)
{
    switch (hash) {
    case kToolLaser1:
        return kToolLaser2;
    case kToolLaser2:
        return kToolLaser3;
    case kToolPulse1:
        return kToolPulse2;
    case kToolPulse2:
        return kToolPulse3;
    case kToolProton1:
        return kToolProton2;
    case kToolProton2:
        return kToolProton3;
    default:
        return 0u;
    }
}

template <class Owns>
inline bool contract_tool_has_higher_tier(uint32_t hash, Owns& owns)
{
    for (uint32_t next = contract_tool_next_tier(hash); next != 0u; next = contract_tool_next_tier(next))
        if (owns(next))
            return true;
    return false;
}

template <class Owns, class IsUpgraded>
inline bool contract_tool_eligible(uint32_t hash, int rank, Owns& owns, IsUpgraded& is_upgraded)
{
    if (!contract_tool_allowed_for_rank(hash, rank))
        return false;
    if (owns(hash) || is_upgraded(hash) || contract_tool_has_higher_tier(hash, owns))
        return false;
    uint32_t prereq = contract_tool_prerequisite(hash);
    if (prereq != 0u && !owns(prereq))
        return false;
    return true;
}

// BUG-1828 / P0-18: a deferred reward is an offer, not a grant. Resolve it against the player's
// restored rank, owned tools, immediate upgrade prerequisites, and upgraded-away tool history.
struct ContractToolPlan {
    uint32_t hash = 0;
    bool wait = false;
};

template <class Tool, size_t N, class Owns, class IsUpgraded>
inline ContractToolPlan contract_tool_plan(const Tool (&list)[N], uint32_t proposed, int rank, Owns owns,
                                           IsUpgraded is_upgraded)
{
    if (rank < 0)
        return {0, true};
    if (proposed && std::any_of(std::begin(list), std::end(list), [=](const auto& t) { return t.hash == proposed; }) &&
        contract_tool_eligible(proposed, rank, owns, is_upgraded))
        return {proposed};
    for (const auto& t : list)
        if (contract_tool_eligible(t.hash, rank, owns, is_upgraded))
            return {t.hash};
    return {};
}

template <class Tool, size_t N, class Owns>
inline ContractToolPlan contract_tool_plan(const Tool (&list)[N], uint32_t proposed, int rank, Owns owns)
{
    return contract_tool_plan(list, proposed, rank, owns, [](uint32_t) { return false; });
}

inline constexpr bool contract_accept_allowed(uint8_t state, uint8_t offered_state)
{
    return state == offered_state;
}

// Pass 3 (SGA-31): Allow 3rd and 4th players to join an S_ACTIVE Space contract while zero
// objective progress has occurred, preserving GD-45 anti-freeloading once progress begins.
inline constexpr bool contract_accept_allowed(uint8_t state, uint8_t offered_state, uint8_t active_state,
                                              bool zero_progress)
{
    return state == offered_state || (state == active_state && zero_progress);
}

// Pass 3 (SGA-29): Settle wait before sending fresh K_INV from a Guest. Always wait at least 2.0 s
// for the loaded world to settle, and up to 5.0 s in Space Rivals while campaign_home_star() is 0.
inline constexpr bool should_wait_trade_inv_settle(bool fresh, double elapsed_s, bool rivals_mode,
                                                   bool has_home_star)
{
    if (!fresh)
        return false;
    if (elapsed_s < 2.0)
        return true;
    return rivals_mode && !has_home_star && elapsed_s < 5.0;
}

// GD-46 (BUG-1814): AOE Repair sync throttle (~7% Max HP/s) and disabled-ship velocity damping.
constexpr double kAoeRepairCooldownSecs = 1.0;
constexpr float kAoeRepairHealFrac = 0.07f;

inline constexpr bool aoe_repair_ready(double last_at, double now)
{
    return (now - last_at) >= kAoeRepairCooldownSecs;
}

inline void damp_disabled_ship_pos(const float prev[3], const float cur[3], float out[3], float blend = 0.12f,
                                   float max_jump = 150.0f)
{
    float dx = cur[0] - prev[0];
    float dy = cur[1] - prev[1];
    float dz = cur[2] - prev[2];
    float d2 = dx * dx + dy * dy + dz * dz;
    if (!std::isfinite(d2) || d2 > max_jump * max_jump) {
        out[0] = cur[0];
        out[1] = cur[1];
        out[2] = cur[2];
        return;
    }
    float b = std::clamp(blend, 0.0f, 1.0f);
    out[0] = prev[0] + dx * b;
    out[1] = prev[1] + dy * b;
    out[2] = prev[2] + dz * b;
}

// GD-47 & GD-62 (BUG-1814): Galactic Code superweapons & tool gift rank/mode restrictions.
constexpr uint32_t kToolPlanetBuster = 0x05475298u;    // Planet Buster
constexpr uint32_t kToolFanaticalFrenzy = 0x1CC65FA3u; // Fanatical Frenzy
constexpr uint32_t kToolGravitationWave = 0xA43B6F38u; // Gravitation Wave
constexpr uint32_t kToolStaffOfLife = 0x72E076A7u;     // Staff of Life (genesisdevice)
constexpr uint32_t kToolMonolith = 0x14A7D231u;        // Monolith
constexpr uint32_t kToolUberTurret = 0xE4EC3F34u;      // Uber Turret
constexpr int kSuperweaponGiftMinRank = 5;

inline constexpr bool is_galactic_code_superweapon(uint32_t inst)
{
    return inst == kToolPlanetBuster || inst == kToolFanaticalFrenzy || inst == kToolGravitationWave;
}

inline constexpr bool guest_together_diplo_blocked(bool in_space, bool connected, bool is_host, bool rivals_mode,
                                                   bool space_other = false)
{
    return !space_other && in_space && connected && !is_host && !rivals_mode;
}

inline constexpr bool guest_together_superweapon_blocked(bool in_space, bool connected, bool is_host, bool rivals_mode,
                                                         uint32_t tool_inst, uint32_t star_owner_pol, uint32_t my_pol,
                                                         bool space_other = false)
{
    if (!guest_together_diplo_blocked(in_space, connected, is_host, rivals_mode, space_other))
        return false;
    if (!is_galactic_code_superweapon(tool_inst))
        return false;
    return star_owner_pol != 0u && star_owner_pol != 0xFFFFFFFFu && star_owner_pol != my_pol;
}

inline constexpr bool is_tier3_superweapon_gift(uint32_t inst)
{
    return inst == kToolPlanetBuster || inst == kToolMonolith || inst == kToolUberTurret ||
           inst == kToolFanaticalFrenzy || inst == kToolGravitationWave;
}

// BUG-1869: Normal buyable Space ammo consumables (Anti-Matter Missile, Energy/Repair Packs, AOE Repair,
// Embassy, Wildlife Sanctuary, Global Mind Erase, Planet Scan, Create Creature, Creature Tweaker, Supersizer,
// Species Eradicator) are all giftable in Space Together; only Staff of Life (in Rivals) and Tier-3 superweapons
// (in Rivals or below kSuperweaponGiftMinRank) are restricted.
inline bool is_gift_denied_tool(uint32_t inst, bool rivals_mode, int receiver_rank)
{
    if (inst == kToolStaffOfLife && rivals_mode)
        return true;
    if (is_tier3_superweapon_gift(inst) && (rivals_mode || receiver_rank < kSuperweaponGiftMinRank))
        return true;
    return false;
}

// BUG-1869: Keep a locally edited Space Together shared planet marked dirty until Guest leaves that planet
// and uploads the final post-departure cCityData blob (prevents dropping world-view Sell/Demolish/DestroyHall
// edits when Host is off-planet).
inline constexpr bool should_clear_edited_shared_planet(bool edited_shared, uint32_t planet, uint32_t landed_planet)
{
    return edited_shared && planet != 0u && planet != landed_planet;
}

// BUG-1825: Spore calls cEmpire::ClearTributeDemand every tick/frame on empires whose tribute timer is not running
// ([emp + 0x140] == 0). Only send K_TRIBUTE when this call actually cleared an active tribute demand (timer running
// or tracked active) or came from the explicit tribute payment handler (kPaid).
inline constexpr bool should_send_tribute_clear(bool is_paid, bool timer_was_running, bool tracked_active)
{
    return is_paid || timer_was_running || tracked_active;
}

// Solo-save Space isolation (Bugs #9, #10, #12, #15):
// While a guest is in their own Space save (own_world::space_other()), block world/save-mutating
// MSG_SPACE kinds outbound and inbound, while still allowing:
// - K_GIFT (5) inbound so on_gift() immediately returns K_GIFT_BACK (6)
// - K_GIFT_BACK (6) outbound/inbound so co-op refunds settle into g_gifts_owed
// - K_KEPT (12), K_KEPT_DONE (13), K_KEPT_COLONY (15) (governed by kept_tick / partner broadcast filter)
// - K_RESULT (22) inbound (on_result_now suppresses solo-save payout safely)
// - Space Rivals budget/relation state (50..57), governed by own_save()
// - Live trade inbound delivery (70, 72, 74) for immediate refusal, plus ACKs (71, 73, 75) and K_INV* (77..79)
// - Badges (85..87), governed by badges own-save isolation (K_BADGE_PROGRESS 88 is blocked)
inline constexpr bool space_msg_allowed_in_other_save(uint8_t kind, bool outbound)
{
    if ((kind >= 1 && kind <= 4) || (kind >= 7 && kind <= 9))
        return false;
    if (kind == 5)
        return !outbound;
    if (kind == 6)
        return true;
    if (kind == 10 || kind == 11 || kind == 14)
        return false;
    if (kind == 20 || kind == 21 || kind == 23)
        return false;
    if (kind == 22)
        return !outbound;
    if ((kind >= 30 && kind <= 49) || (kind >= 60 && kind <= 69))
        return false;
    if (kind == 70 || kind == 72 || kind == 74)
        return !outbound;
    if (kind == 76)
        return false;
    if ((kind >= 80 && kind <= 84) || kind == 88 || (kind >= 90 && kind <= 102))
        return false;
    return true;
}

inline constexpr bool spacemap_allows_roster_and_cities(bool is_host, bool space_other)
{
    return is_host || !space_other;
}

// BUG-2071 + BUG-1488: a solo-save Space guest never sends K_ROSTER, so when the host sees a
// connected Space guest with an unbound non-empty kept-colony entry, deliver K_KEPT proactively.
inline constexpr bool should_host_send_unbound_kept_in_space(bool keep_fix, bool in_space, bool host_has_roster,
                                                             bool peer_in_space, bool entry_unbound,
                                                             bool entry_non_empty)
{
    return keep_fix && in_space && host_has_roster && peer_in_space && entry_unbound && entry_non_empty;
}

// BUG-1488 (space.kept_own_save): gate applying kept colonies / late kept cities in a guest's own Space save.
inline constexpr bool should_hold_kept_restore_in_own_save(bool restore_own_fix, bool space_other)
{
    return restore_own_fix && space_other;
}

enum class SessionEndPendingAction : uint8_t { Drop = 0, SettleAck, ToolDeliver, SaleDemand };

inline constexpr SessionEndPendingAction session_end_pending_action(bool is_ack, uint8_t kind, bool same_epoch,
                                                                     bool space_other, bool allowed)
{
    if (is_ack)
        return SessionEndPendingAction::SettleAck;
    if (!same_epoch || space_other || !allowed)
        return SessionEndPendingAction::Drop;
    if (kind == 70)
        return SessionEndPendingAction::ToolDeliver;
    if (kind == 72)
        return SessionEndPendingAction::SaleDemand;
    return SessionEndPendingAction::Drop;
}

enum class EndToolDeliverAction : uint8_t { Drop = 0, ApplyNow, DeferOwed };

inline constexpr EndToolDeliverAction classify_end_tool_deliver(bool same_epoch, bool solo_guest, bool own_save,
                                                                  bool in_space, bool has_inventory, bool refund_fix,
                                                                  bool rank_denied_in_space)
{
    if (!same_epoch || solo_guest || own_save)
        return EndToolDeliverAction::Drop;
    if (in_space && has_inventory)
        return rank_denied_in_space ? EndToolDeliverAction::Drop : EndToolDeliverAction::ApplyNow;
    return refund_fix ? EndToolDeliverAction::DeferOwed : EndToolDeliverAction::Drop;
}

inline constexpr bool should_promote_pre_space_star_species(uint32_t cached_epoch, uint32_t cur_epoch,
                                                            bool space_other, bool has_entries)
{
    return cached_epoch == 0u && cur_epoch > 0u && !space_other && has_entries;
}

inline constexpr bool should_run_star_species_tick(bool is_host, bool space_other)
{
    return is_host || !space_other;
}

// P1-38: Preserve negative sentinel mWaterScore (cPlanetRecord +0xB8 < 0.0f, e.g. -1.0f) so
// cPlanet::GetWaterScore (EP1 0x00C71ED0) continues using the planet's natural procedural water level.
inline float sanitize_terra_water(float water)
{
    return water < 0.0f ? -1.0f : std::min(1.0f, water);
}

inline bool sanitize_terra_rec(const float in[3], float out[3])
{
    if (!in || !out || !std::isfinite(in[0]) || !std::isfinite(in[1]) || !std::isfinite(in[2]))
        return false;
    out[0] = std::clamp(in[0], 0.0f, 1.0f);
    out[1] = std::clamp(in[1], 0.0f, 1.0f);
    out[2] = sanitize_terra_water(in[2]);
    return true;
}

// P1-39: Track beamed abduction candidates across ticks because cAbductToolStrategy::OnHit only
// attaches cSpaceGameBehaviorAbducted (0x114242E6), which removes the target 1-3s later upon
// reaching the UFO. Preserves initial ground position so partners' find_object(noun, pos, 10m) hits.
struct AbductCandidate {
    uintptr_t ptr = 0;
    uint32_t serial = 0;
    uint32_t pid = 0;
    uint32_t epoch = 0;
    uint32_t noun = 0;
    float pos[3] = {};
    uint32_t art_key[3] = {};
    uint32_t art_flag638 = 0;
    double started_at = 0.0;
    double last_beam_at = 0.0;
};

struct AbductTracker {
    static constexpr size_t kMaxEntries = 32;
    static constexpr double kCompleteGraceSecs = 1.0;
    static constexpr double kReleaseGraceSecs = 0.75;
    static constexpr double kMaxTrackSecs = 15.0;

    std::vector<AbductCandidate> entries;

    void clear() { entries.clear(); }

    void note(uintptr_t ptr, uint32_t serial, uint32_t pid, uint32_t epoch, uint32_t noun, const float pos[3],
              double now, const uint32_t art_key[3] = nullptr, uint32_t art_flag638 = 0)
    {
        if (!ptr || !pid || !noun || !pos)
            return;
        for (auto& e : entries) {
            if (e.ptr == ptr && e.serial == serial && e.pid == pid && e.epoch == epoch) {
                e.last_beam_at = now; // keep original ground pos while target ascends in the beam
                return;
            }
        }
        if (entries.size() >= kMaxEntries)
            entries.erase(entries.begin());
        AbductCandidate c;
        c.ptr = ptr;
        c.serial = serial;
        c.pid = pid;
        c.epoch = epoch;
        c.noun = noun;
        c.pos[0] = pos[0];
        c.pos[1] = pos[1];
        c.pos[2] = pos[2];
        if (art_key) {
            c.art_key[0] = art_key[0];
            c.art_key[1] = art_key[1];
            c.art_key[2] = art_key[2];
        }
        c.art_flag638 = art_flag638;
        c.started_at = now;
        c.last_beam_at = now;
        entries.push_back(c);
    }

    template <class IsAliveFn, class IsBeamedFn, class EmitFn>
    void step(uint32_t cur_pid, uint32_t cur_epoch, double now, IsAliveFn&& is_alive, IsBeamedFn&& is_beamed,
              EmitFn&& emit)
    {
        if (!cur_pid || !cur_epoch) {
            entries.clear();
            return;
        }
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->pid != cur_pid || it->epoch != cur_epoch) {
                it = entries.erase(it);
                continue;
            }
            if (!is_alive(*it)) {
                if ((now - it->last_beam_at) <= kCompleteGraceSecs && (now - it->started_at) <= kMaxTrackSecs)
                    emit(*it);
                it = entries.erase(it);
                continue;
            }
            if (is_beamed(*it))
                it->last_beam_at = now;
            if ((now - it->last_beam_at) > kReleaseGraceSecs || (now - it->started_at) > kMaxTrackSecs) {
                it = entries.erase(it);
                continue;
            }
            ++it;
        }
    }
};

// P1-40: TryPeaceOffer calls ClearEvents, SetWarFlag20(emp, 0), MakeContact(1). When MakeContact(1)
// immediately follows a queued W_RESET state for the same empire, fold recontact into W_RESET_RECONTACT
// instead of emitting a spurious first-contact K_CONTACT.
inline constexpr bool should_merge_peace_recontact(uint8_t prev_kind, uint32_t prev_what, uint32_t prev_npc,
                                                   uint8_t state_kind, uint32_t reset_what, uint32_t npc,
                                                   int contact_arg)
{
    return contact_arg == 1 && prev_kind == state_kind && prev_what == reset_what && prev_npc == npc && npc != 0u;
}

// P1-41: Wait for {scenario_id, 0x366A930D, group} to be locally installed before calling
// cMission::Accept so InitAdventure -> PickRandomAsset never silently substitutes a random adventure.
enum class PendingAdvAction : uint8_t { Accept = 0, Wait, DropMissing };

inline constexpr PendingAdvAction classify_pending_adv_mission(bool local_installed, double age_secs,
                                                               double max_wait_secs = 20.0)
{
    if (local_installed)
        return PendingAdvAction::Accept;
    return age_secs < max_wait_secs ? PendingAdvAction::Wait : PendingAdvAction::DropMissing;
}

// P1-42: Validate Monolith placement coordinates and deduplicate cPlanetRecord::mPlanetObjects (+0x134)
// entries (stride 0x2C, flags byte at +0x28 has bit 7 = 0x80 for eToolObjectFlags(7) Monolith).
inline bool is_valid_monolith_pos(const float pos[3])
{
    if (!pos || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]))
        return false;
    float p2 = pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2];
    return std::isfinite(p2) && p2 >= 1.0f;
}

inline bool has_monolith_planet_obj(const uint8_t* begin, const uint8_t* end, const float pos[3],
                                    float radius = 2.0f)
{
    if (!begin || !end || end <= begin || ((size_t)(end - begin) % 0x2Cu) != 0 || !is_valid_monolith_pos(pos))
        return false;
    float r2 = radius * radius;
    for (const uint8_t* p = begin; p + 0x2C <= end; p += 0x2C) {
        if ((p[0x28] & 0x80u) == 0)
            continue;
        float ox = 0.0f, oy = 0.0f, oz = 0.0f;
        std::memcpy(&ox, p + 0x04, 4);
        std::memcpy(&oy, p + 0x08, 4);
        std::memcpy(&oz, p + 0x0C, 4);
        float dx = ox - pos[0], dy = oy - pos[1], dz = oz - pos[2];
        if (dx * dx + dy * dy + dz * dz <= r2)
            return true;
    }
    return false;
}

// P2-07: SpaceTeleportTo (EP1 0x010228C0) pre-credits +GetTravelCharge() before TravelToStarCharge
// (EP1 0x01002040), which aborts without deducting -cost if pauseBits & 1 or cur == target.
enum class TeleportPreflight : uint8_t { Ok = 0, Paused, SameStar };

inline constexpr TeleportPreflight check_teleport_preflight(bool paused, bool same_star)
{
    if (paused)
        return TeleportPreflight::Paused;
    if (same_star)
        return TeleportPreflight::SameStar;
    return TeleportPreflight::Ok;
}

// Pass 2 (#302 #1): All 6 Interstellar Drive tiers (base + upgrades 1..5). Upgrading removes Tier 1.
inline constexpr uint32_t kInterstellarDriveTools[6] = {
    kToolInterstellarDrive, kToolInterstellarUp1, kToolInterstellarUp2,
    kToolInterstellarUp3,   kToolInterstellarUp4, kToolInterstellarUp5,
};

template <class HasToolFn>
inline bool has_any_interstellar_drive(HasToolFn&& has_tool_fn)
{
    for (uint32_t id : kInterstellarDriveTools)
        if (has_tool_fn(id))
            return true;
    return false;
}

// Pass 2 (#303 #9): Under pause_guard, tm+0x48 bit 0 is 0 while Colony Planner, Space Comm screen,
// or a native modal is open. Gate scripted Space transits so planets are never unloaded under live UI.
inline constexpr bool space_transit_ui_blocked(bool planner_open, bool comm_active, bool modal_up)
{
    return planner_open || comm_active || modal_up;
}

// Pass 2 (#278 #21): Recompute cPlayer::mMaxPosseSize (+0x124C) from earned 0x05D25642 badges + mTempPosseCount (+0x1250).
inline constexpr int32_t compute_max_posse_size(int32_t earned_posse_badges, int32_t temp_posse_count)
{
    int32_t total = (earned_posse_badges > 0 ? earned_posse_badges : 0) +
                    (temp_posse_count > 0 ? temp_posse_count : 0);
    return total > 5 ? 5 : total;
}

// Pass 2 (#302 #12): Prevent Protector badge (0x12) 2x double-counting on mirror-colony defense.
// On a partner's mirror planet, Helper earns local +1 via IsAllied while Owner also earns +1 and
// broadcasts K_BADGE_PROGRESS(0x12). Suppress broadcast from mirror-planet completions and deduplicate
// local vs remote credits within a short window regardless of arrival order.
struct MirrorProtectorDedup {
    static constexpr double kWindowSecs = 30.0;
    int pending_local = 0;
    double local_at = -1000.0;
    int pending_remote = 0;
    double remote_at = -1000.0;

    void clear()
    {
        pending_local = 0;
        local_at = -1000.0;
        pending_remote = 0;
        remote_at = -1000.0;
    }

    void on_local(double now, bool on_mirror, int delta, bool& suppress_local, bool& suppress_broadcast)
    {
        suppress_local = false;
        suppress_broadcast = false;
        if (!on_mirror || delta <= 0)
            return;
        suppress_broadcast = true;
        if (pending_remote > 0 && (now - remote_at) <= kWindowSecs) {
            int used = delta < pending_remote ? delta : pending_remote;
            pending_remote -= used;
            if (used >= delta) {
                suppress_local = true;
                return;
            }
            delta -= used;
        }
        pending_local += delta;
        local_at = now;
    }

    int on_remote(double now, bool on_mirror, int delta)
    {
        if (delta <= 0)
            return 0;
        if (pending_local > 0 && (now - local_at) <= kWindowSecs) {
            int used = delta < pending_local ? delta : pending_local;
            pending_local -= used;
            delta -= used;
        }
        if (delta > 0 && on_mirror) {
            pending_remote += delta;
            remote_at = now;
        }
        return delta;
    }
};

// Pass 2 (#278 #26, #302 P2 #4): All 7 cSPRaidEvent mission IDs verified against SPMissionManager.cpp:2854-2859
// and SPEmpireGrowthSim.cpp:1109.
inline constexpr bool is_raid_mission_id(uint32_t id)
{
    switch (id) {
    case 0xA4B0A2DFu: // Pirate raid
    case 0xC4956AA7u: // Pirate raid (variant)
    case 0xD646C543u: // Allied colony pirate raid
    case 0x77184BAEu: // AI empire raid on player
    case 0x56AFE39Du: // Grox raid
    case 0x25089345u: // Empire war raid
    case 0xBBAE6B99u: // Hired / empire-vs-empire raid
        return true;
    default:
        return false;
    }
}

// Pass 2 (#278 P2 #5): Own-empire attackers in Space Rivals include both ships carrying my_pol
// and allied Posse UFOs (mUFOType == 3, which retain their ally empire's political ID).
inline constexpr bool is_own_empire_or_posse_attacker(bool from_me, uint32_t att_pol, uint32_t my_pol,
                                                      bool att_is_ufo, int att_ufo_type)
{
    if (from_me)
        return false;
    if (my_pol != 0xFFFFFFFFu && my_pol != 0u && att_pol == my_pol)
        return true;
    return att_is_ufo && att_ufo_type == 3;
}

// Pass 3 (SGA-10): Find matching 0x2C-byte Wildlife Sanctuary species entry in cPlanetRecord::mPlanetObjects (+0x134)
// where flags byte (+0x28) has bit 0x40 set and the 12-byte species ResourceKey at +0x1C/+0x20/+0x24
// (verified in EP1 RemoveSanctuarySpecies 0x01043C70..0x01043CC0) matches key[0..2].
// Returns byte offset from begin, or -1 if not found.
inline ptrdiff_t find_sanctuary_species_obj(const uint8_t* begin, const uint8_t* end, const uint32_t key[3])
{
    if (!begin || !end || end <= begin || !key || (key[0] == 0u && key[1] == 0u && key[2] == 0u) ||
        ((size_t)(end - begin) % 0x2Cu) != 0)
        return -1;
    for (const uint8_t* p = begin; p + 0x2C <= end; p += 0x2C) {
        if ((p[0x28] & 0x40u) == 0)
            continue;
        uint32_t k0 = 0u, k1 = 0u, k2 = 0u;
        std::memcpy(&k0, p + 0x1C, 4);
        std::memcpy(&k1, p + 0x20, 4);
        std::memcpy(&k2, p + 0x24, 4);
        if (k0 == key[0] && k1 == key[1] && k2 == key[2])
            return p - begin;
    }
    return -1;
}

// Pass 2 (#302 #3): Check whether cSpaceInventory has capacity to accept `add_n` stackable items of
// `(type, existing_count)` without hitting cSpaceInventory::AddItem's silent 99-stack clamp.
// Vanilla Spore caps each cargo stack at 99 and returns true even when excess units are discarded.
inline constexpr int kMaxCargoStack = 99;
inline constexpr bool cargo_can_fit_exact(int existing_count, int free_slots, int add_n)
{
    if (add_n <= 0)
        return false;
    if (existing_count > 0) {
        int room_in_existing = kMaxCargoStack - existing_count;
        if (room_in_existing < 0)
            room_in_existing = 0;
        if (add_n <= room_in_existing)
            return true;
        // cSpaceInventory::AddItem merges into the first matching stack and clamps to 99 without
        // spilling into a second slot, so any amount exceeding 99 - existing_count would be lost.
        return false;
    }
    return free_slots > 0 && add_n <= kMaxCargoStack;
}

// Pass 2 (#302 #1) + Pass 3 (SGA-06): Bounds and default health for PO_BUILDING tool objects
// (Spore's GetColonyObjectHealth is 10000.0f; persisting 0.0f spawns dead on Planet_Enter).
inline constexpr float kPoBuildingDefaultHealth = 10000.0f;
inline constexpr float kPoBuildingMaxHealth = 1000000.0f;
inline float sanitize_tool_object_health(float health)
{
    if (!std::isfinite(health) || health <= 0.0f)
        return kPoBuildingDefaultHealth;
    return health > kPoBuildingMaxHealth ? kPoBuildingMaxHealth : health;
}

// Pass 3 (SGA-26): Mind Erase broadcast and receiver amnesia-bubble caps.
inline constexpr size_t kMaxCityMindEraseBubbles = 16u;
inline constexpr bool should_broadcast_mind_erase(bool ok, size_t bubbles_before, size_t bubbles_after)
{
    return ok && bubbles_after > bubbles_before;
}
inline constexpr bool allow_mind_erase_bubble_push(size_t current_count)
{
    return current_count < kMaxCityMindEraseBubbles;
}

// Pass 3 (SGA-27): Off-planet K_TERRA_REC only clears species vectors when T-score reaches T0;
// partial T3->T2->T1 dips defer to authoritative space_eco K_ECO_MUTATE / K_ECO sync so
// Wildlife Sanctuaries (+0x2C & 0x800) and mCollapseTimer grace periods are preserved.
inline constexpr bool should_clear_offplanet_species_on_terra(int old_t, int new_t, bool same_planet)
{
    return old_t > new_t && !same_planet && new_t == 0;
}

// Pass 2 (#311 #1) + Pass 3 (SGA-04): Live noun types belonging to a partner's mirror empire that
// must be stripped during SaveGame so unapplied mirror m.pol nouns (and cCivilization owning
// stripped cities/vehicles) are never baked into .spo saves. Never includes cCommodityNode.
inline constexpr bool is_mirror_save_strip_noun(uint32_t noun)
{
    return noun == kCivilizationNoun || noun == kCityNoun || is_colony_building_noun(noun) ||
           noun == kTurretNoun || noun == kVehicleNoun || noun == kUfoNoun ||
           noun == kCityWallsNoun || noun == kCityTerritoryNoun ||
           noun == kOrnamentNoun || noun == kCitizenNoun;
}

// Pass 3 (SGA-04): Resolve the effective political ID for mirror save-strip ownership checks.
// Only falls back to 1-hop mpGameDataOwner (+0x2C) when the noun's own mPoliticalID (+0x30) is unset
// (0xFFFFFFFF), so unowned planet flora/decor cOrnaments are never stripped.
inline constexpr uint32_t resolve_mirror_strip_pol(uint32_t own_pol, uint32_t owner_pol)
{
    return (own_pol != 0xFFFFFFFFu) ? own_pol : owner_pol;
}

// Pass 2 (#278 #22): Spore cSpaceTradeRouteManager::mfProgress runs on [0.0f, 100.0f] (not [0.0f, 1.0f]).
inline constexpr float kTradeRouteProgressMax = 100.0f;
inline bool valid_trade_route_progress(float prog)
{
    return std::isfinite(prog) && prog >= 0.0f && prog <= kTradeRouteProgressMax;
}
inline float clamp_trade_route_progress(float prog)
{
    if (!std::isfinite(prog) || prog < 0.0f)
        return 0.0f;
    return prog > kTradeRouteProgressMax ? kTradeRouteProgressMax : prog;
}

// Pass 2 (#278 #23) + Pass 3 (SGA-17): Space comm action keys restricted for Guests in Space Together (GD-47).
// Blocking inside h_CommAction before o_CommAction prevents Sporebucks charges (Hire Attack),
// -50 Break Alliance, and unilateral war declarations via Insult / Refuse Tribute.
inline constexpr bool is_gd47_restricted_comm_action(uint32_t action_key)
{
    return action_key == 0x4C113574u || // Hire Attack
           action_key == 0xD95019BDu || // Break Alliance
           action_key == 0x8A43C6D9u || // Cancel Trade Route
           action_key == 0x2125A82Au || // Insult / Declare War
           action_key == 0x1A771205u;   // Refuse Tribute
}

// Pass 3 (SGA-17): Diplomacy relationship events emitted by Insult (0x2125A82A) and Refuse Tribute (0x1A771205).
inline constexpr bool is_gd47_restricted_diplo_event(uint32_t ev)
{
    return ev == 0x05F62736u || // Insult / Declare War
           ev == 0x0594AFFFu;   // Refuse Tribute
}

// Pass 2 (#302 #2, #302 #5): NPC terraforming diplomacy events fired locally by cSimPlanetLowLOD
// when mbFinishPending (+0x2030) or Genesis Device completes on-planet.
inline constexpr bool is_terra_diplo_event(uint32_t ev)
{
    return ev == 0x0526E531u || ev == 0x0526E535u;
}

// Pass 2 (#278 #19): Check whether cPlanetRecord::mPlanetObjects (+0x134, 0x2C-byte stride) already
// contains a tool-object entry (flags byte +0x28 & 1) matching `prop_id` (and optionally position).
inline bool has_tool_object_entry(const uint8_t* begin, const uint8_t* end, uint32_t prop_id,
                                  const float pos[3], bool check_pos, float radius = 2.0f)
{
    if (!begin || !end || end <= begin || prop_id == 0u || ((size_t)(end - begin) % 0x2Cu) != 0)
        return false;
    float r2 = radius * radius;
    for (const uint8_t* p = begin; p + 0x2C <= end; p += 0x2C) {
        if ((p[0x28] & 0x01u) == 0)
            continue;
        uint32_t id = 0u;
        std::memcpy(&id, p, 4);
        if (id != prop_id)
            continue;
        if (!check_pos || !pos)
            return true;
        float ox = 0.0f, oy = 0.0f, oz = 0.0f;
        std::memcpy(&ox, p + 0x04, 4);
        std::memcpy(&oy, p + 0x08, 4);
        std::memcpy(&oz, p + 0x0C, 4);
        float dx = ox - pos[0], dy = oy - pos[1], dz = oz - pos[2];
        if (dx * dx + dy * dy + dz * dz <= r2)
            return true;
    }
    return false;
}

// Pass 2 (#278 #15): Check whether cPlanetRecord::mPlanetObjects (+0x134, 0x2C-byte stride) already
// contains an artifact entry (flags byte +0x28 & 0x20) with matching key instance (+0x00) and flag638 (+0x10).
inline bool has_artifact_entry(const uint8_t* begin, const uint8_t* end, uint32_t key_inst, uint16_t flag638)
{
    if (!begin || !end || end <= begin || key_inst == 0u || ((size_t)(end - begin) % 0x2Cu) != 0)
        return false;
    for (const uint8_t* p = begin; p + 0x2C <= end; p += 0x2C) {
        if ((p[0x28] & 0x20u) == 0)
            continue;
        uint32_t id = 0u;
        uint16_t f = 0u;
        std::memcpy(&id, p, 4);
        std::memcpy(&f, p + 0x10, 2);
        if (id == key_inst && f == flag638)
            return true;
    }
    return false;
}

// Pass 2 (#302 #14): Check whether cMissionTerraform (0xD85005E9 Terraforming 101) Phase 3 should
// advance/finish on a partner-colonized planet in Space Together.
inline constexpr uint32_t kTerraform101MissionId = 0xD85005E9u;
inline constexpr bool terraform_mission_partner_eligible(bool fix_on, bool in_space, bool connected, bool rivals,
                                                       int state, uint32_t phase, uint32_t mission_id,
                                                       bool target_by_partner)
{
    return fix_on && in_space && connected && !rivals && state == 3 && phase == 3u &&
           mission_id == kTerraform101MissionId && target_by_partner;
}

// Pass 2 (#302 P2 #3): Exclude Flight101 (0x509CC23F) from eco-disaster tracking.
inline constexpr uint32_t kFlight101MissionId = 0x509CC23Fu;
inline constexpr bool is_eco_disaster_mission_allowed(uint32_t noun_id, uint32_t eco_type, uint32_t mission_id)
{
    if (mission_id == kFlight101MissionId)
        return false;
    if (noun_id == 0x0437444Bu) // cMissionBiosphere
        return true;
    if (noun_id == 0x02F99994u) // cMissionEradicate
        return eco_type == 0x389683F8u;
    return false;
}

// Pass 2 (#302 #11): Award Missionista badge (0x0E) to co-op partners on real completed shared missions
// (not starter-tool-on-accept messages and not tutorial-sync sentinels).
inline constexpr bool should_award_missionista_badge(bool accept_tools_only, uint32_t mission_id)
{
    uint8_t dummy_mask = 0;
    if (accept_tools_only || mission_id == 0u)
        return false;
    return !is_tutorial_sync_mission_id(mission_id, dummy_mask);
}

// Pass 2 (#278 #20) + Pass 3 (PRB-01): Bounded chunked .adventure DBPF reassembler for Space Stage
// K_ADV_MISSION transfers. Stores received chunks incrementally (zero upfront total-size allocation).
struct AdvDbpfAsm {
    static constexpr size_t kMaxEntries = 8;
    static constexpr size_t kMaxBytes = 1536u * 1024u;
    static constexpr size_t kChunkBytes = 900u;
    static constexpr double kTtlSecs = 30.0;

    struct Entry {
        uint32_t scenario_id = 0;
        uint32_t group_id = 0;
        uint32_t hash = 0;
        uint32_t total = 0;
        uint32_t chunks_needed = 0;
        double updated_at = 0.0;
        std::map<uint32_t, std::vector<uint8_t>> chunks;
    };

    std::map<uint32_t, Entry> entries;

    void clear() { entries.clear(); }

    size_t buffered_bytes() const
    {
        size_t sum = 0;
        for (const auto& kv : entries)
            for (const auto& ck : kv.second.chunks)
                sum += ck.second.size();
        return sum;
    }

    void prune(double now)
    {
        for (auto it = entries.begin(); it != entries.end();)
            it = (now - it->second.updated_at > kTtlSecs) ? entries.erase(it) : std::next(it);
    }

    static uint32_t fnv1a(const uint8_t* p, size_t n)
    {
        uint32_t h = 0x811C9DC5u;
        for (size_t i = 0; i < n; i++)
            h = (h ^ p[i]) * 0x01000193u;
        return h;
    }

    bool add_chunk(uint32_t scenario_id, uint32_t group_id, uint32_t hash, uint32_t total, uint32_t offset,
                   const uint8_t* bytes, size_t len, double now, std::vector<uint8_t>& out_complete)
    {
        out_complete.clear();
        if (!scenario_id || !total || total > kMaxBytes || !bytes || !len || len > kChunkBytes ||
            offset >= total || offset + len > total || (offset % kChunkBytes) != 0)
            return false;
        size_t expected_len = std::min<size_t>(kChunkBytes, total - offset);
        if (len != expected_len)
            return false;
        prune(now);
        auto it = entries.find(scenario_id);
        if (it == entries.end() || it->second.hash != hash || it->second.total != total ||
            it->second.group_id != group_id) {
            if (it == entries.end() && entries.size() >= kMaxEntries)
                entries.erase(entries.begin());
            Entry e;
            e.scenario_id = scenario_id;
            e.group_id = group_id;
            e.hash = hash;
            e.total = total;
            e.chunks_needed = (total + (uint32_t)kChunkBytes - 1u) / (uint32_t)kChunkBytes;
            e.updated_at = now;
            it = entries.insert_or_assign(scenario_id, std::move(e)).first;
        }
        Entry& e = it->second;
        e.updated_at = now;
        uint32_t idx = offset / (uint32_t)kChunkBytes;
        if (idx >= e.chunks_needed)
            return false;
        if (!e.chunks.count(idx))
            e.chunks.emplace(idx, std::vector<uint8_t>(bytes, bytes + len));
        if (e.chunks.size() < e.chunks_needed)
            return false;
        std::vector<uint8_t> assembled(e.total, 0u);
        for (const auto& ck : e.chunks) {
            size_t off = (size_t)ck.first * kChunkBytes;
            if (off + ck.second.size() > assembled.size()) {
                entries.erase(it);
                return false;
            }
            std::memcpy(assembled.data() + off, ck.second.data(), ck.second.size());
        }
        bool ok = (fnv1a(assembled.data(), assembled.size()) == e.hash);
        if (ok)
            out_complete = std::move(assembled);
        entries.erase(it);
        return ok;
    }
};

// Multi-part space.cities persistence helpers (BUG-2114 / BUG-2123): part 0 keeps exact name "space.cities"
// and binary format [u16 n][u32 planet, u32 len, bytes...] for backward compatibility, spilling
// overflow planets (>256 KiB, e.g. 161+ planets with 3 cities x 8 buildings) into "space.cities.1", ...
constexpr size_t kCityStoreMaxParts = 16;
constexpr size_t kKeptBatchMax = 200;
constexpr size_t kSupportedColonyRosterMax = 250;
constexpr size_t kActiveLayoutsPerPlayerMax = kSupportedColonyRosterMax;
constexpr size_t kStagedLayoutsPerPlayerMax = 256;
constexpr size_t kMaxLayoutBytesPerPlayer = 4u * 1024u * 1024u; // 4 MiB binary (~8 MiB hex store limit)

// BUG-2123: Per-player colony layout cache aligned with the full supported colony roster (250),
// with bounded staging for layouts arriving ahead of roster acceptance and pruning ONLY on
// complete authoritative roster reconciliation.
struct ColonyLayoutCache {
    struct PlayerLayouts {
        std::map<uint32_t, std::vector<uint8_t>> active;
        std::map<uint32_t, std::vector<uint8_t>> staged;
        size_t active_bytes = 0;
        size_t staged_bytes = 0;
    };

    std::map<std::string, PlayerLayouts> by_key;
    size_t max_active_per_player = kActiveLayoutsPerPlayerMax;
    size_t max_staged_per_player = kStagedLayoutsPerPlayerMax;
    size_t max_bytes_per_player = kMaxLayoutBytesPerPlayer;

    void clear() { by_key.clear(); }

    size_t total_active() const
    {
        size_t n = 0;
        for (const auto& [_, pl] : by_key)
            n += pl.active.size();
        return n;
    }
    size_t total_staged() const
    {
        size_t n = 0;
        for (const auto& [_, pl] : by_key)
            n += pl.staged.size();
        return n;
    }

    const std::map<uint32_t, std::vector<uint8_t>>* active_for(const std::string& key) const
    {
        auto it = by_key.find(key);
        return it == by_key.end() ? nullptr : &it->second.active;
    }
    const std::map<uint32_t, std::vector<uint8_t>>* staged_for(const std::string& key) const
    {
        auto it = by_key.find(key);
        return it == by_key.end() ? nullptr : &it->second.staged;
    }
    const std::vector<uint8_t>* find_active(const std::string& key, uint32_t planet) const
    {
        auto it = by_key.find(key);
        if (it == by_key.end())
            return nullptr;
        auto pit = it->second.active.find(planet);
        return pit == it->second.active.end() ? nullptr : &pit->second;
    }

    // Admit an incoming layout blob for `key` / `planet`. Layouts for planets already in `active` or
    // in the currently accepted roster go directly into `active`; early layouts (arriving before the
    // complete replacement roster) wait in bounded `staged` until reconcile_roster() promotes them.
    bool admit(const std::string& key, uint32_t planet, const std::vector<uint8_t>& blob, bool restoring,
               const std::vector<uint32_t>* accepted_roster, size_t max_blob_bytes)
    {
        if (key.empty() || restoring || !planet || blob.empty() || blob.size() > max_blob_bytes)
            return false;
        PlayerLayouts& pl = by_key[key];
        auto ait = pl.active.find(planet);
        if (ait != pl.active.end()) {
            size_t next_bytes = pl.active_bytes - ait->second.size() + blob.size();
            if (next_bytes > max_bytes_per_player)
                return false;
            pl.active_bytes = next_bytes;
            ait->second = blob;
            return true;
        }
        bool in_roster = accepted_roster &&
                         std::find(accepted_roster->begin(), accepted_roster->end(), planet) != accepted_roster->end();
        if (in_roster && pl.active.size() < max_active_per_player) {
            if (pl.active_bytes + blob.size() > max_bytes_per_player)
                return false;
            if (auto sit = pl.staged.find(planet); sit != pl.staged.end()) {
                pl.staged_bytes -= sit->second.size();
                pl.staged.erase(sit);
            }
            pl.active[planet] = blob;
            pl.active_bytes += blob.size();
            return true;
        }
        // Bounded staging for early arrivals (e.g. replacement layout arriving before complete roster).
        auto sit = pl.staged.find(planet);
        if (sit != pl.staged.end()) {
            size_t next_bytes = pl.staged_bytes - sit->second.size() + blob.size();
            if (next_bytes > max_bytes_per_player)
                return false;
            pl.staged_bytes = next_bytes;
            sit->second = blob;
            return true;
        }
        if (pl.staged.size() >= max_staged_per_player || pl.staged_bytes + blob.size() > max_bytes_per_player)
            return false;
        pl.staged[planet] = blob;
        pl.staged_bytes += blob.size();
        return true;
    }

    // Load persisted disk layouts into `active` without clobbering newer live in-memory entries.
    size_t load_from_disk(const std::string& key, const std::map<uint32_t, std::vector<uint8_t>>& disk_blobs,
                          size_t max_blob_bytes)
    {
        if (key.empty())
            return 0;
        PlayerLayouts& pl = by_key[key];
        size_t loaded = 0;
        for (const auto& [planet, blob] : disk_blobs) {
            if (!planet || blob.empty() || blob.size() > max_blob_bytes)
                continue;
            if (pl.active.count(planet))
                continue; // preserve live session layout on same-slot reopen
            if (pl.active.size() >= max_active_per_player || pl.active_bytes + blob.size() > max_bytes_per_player)
                break;
            if (auto sit = pl.staged.find(planet); sit != pl.staged.end()) {
                pl.staged_bytes -= sit->second.size();
                pl.staged.erase(sit);
            }
            pl.active[planet] = blob;
            pl.active_bytes += blob.size();
            loaded++;
        }
        return loaded;
    }

    // Reconcile active and staged layouts against a newly accepted complete authoritative roster:
    // prune planets absent from `roster`, then promote any matching staged layouts into `active`.
    void reconcile_roster(const std::string& key, const std::vector<uint32_t>& roster)
    {
        auto it = by_key.find(key);
        if (it == by_key.end())
            return;
        PlayerLayouts& pl = it->second;
        std::set<uint32_t> wanted(roster.begin(), roster.end());
        std::set<uint32_t> pruned;
        for (auto ait = pl.active.begin(); ait != pl.active.end();) {
            if (!wanted.count(ait->first)) {
                pruned.insert(ait->first);
                pl.active_bytes -= ait->second.size();
                ait = pl.active.erase(ait);
            } else {
                ++ait;
            }
        }
        for (uint32_t p : pruned) {
            if (auto sit = pl.staged.find(p); sit != pl.staged.end()) {
                pl.staged_bytes -= sit->second.size();
                pl.staged.erase(sit);
            }
        }
        for (uint32_t p : roster) {
            if (pl.active.count(p))
                continue;
            auto sit = pl.staged.find(p);
            if (sit == pl.staged.end())
                continue;
            if (pl.active.size() >= max_active_per_player || pl.active_bytes + sit->second.size() > max_bytes_per_player)
                continue;
            pl.staged_bytes -= sit->second.size();
            pl.active_bytes += sit->second.size();
            pl.active[p] = std::move(sit->second);
            pl.staged.erase(sit);
        }
    }

    void rekey(const std::string& from, const std::string& to)
    {
        if (from == to)
            return;
        auto it = by_key.find(from);
        if (it == by_key.end())
            return;
        by_key[to] = std::move(it->second);
        by_key.erase(it);
    }
};

inline std::string city_record_name(size_t part)
{
    return part == 0 ? std::string("space.cities") : ("space.cities." + std::to_string(part));
}

enum class CityPackStatus : uint8_t {
    Ok,
    RecordLimitExceeded, // single planet entry exceeds max_record_bytes (or invalid max_record_bytes)
    TooManyParts,        // packing all planets requires more than max_parts records
};

struct CityPackResult {
    CityPackStatus status = CityPackStatus::Ok;
    std::vector<std::vector<uint8_t>> parts;
    size_t packed_planets = 0;
    size_t skipped_planets = 0;
    uint32_t failed_planet = 0;
    bool ok() const { return status == CityPackStatus::Ok; }
};

inline CityPackResult pack_city_records_checked(
    const std::vector<uint32_t>& planets, const std::map<uint32_t, std::vector<uint8_t>>& cities,
    size_t max_record_bytes, size_t max_parts = kCityStoreMaxParts)
{
    CityPackResult res;
    std::vector<uint8_t> body;
    uint16_t count = 0;
    std::set<uint32_t> seen;

    auto flush = [&]() -> bool {
        if (!count)
            return true;
        if (res.parts.size() >= max_parts)
            return false;
        std::vector<uint8_t> rec;
        rec.reserve(2 + body.size());
        rec.push_back((uint8_t)(count & 0xFFu));
        rec.push_back((uint8_t)((count >> 8) & 0xFFu));
        rec.insert(rec.end(), body.begin(), body.end());
        res.parts.push_back(std::move(rec));
        body.clear();
        count = 0;
        return true;
    };
    auto push_u32 = [](std::vector<uint8_t>& d, uint32_t v) {
        d.push_back((uint8_t)(v & 0xFFu));
        d.push_back((uint8_t)((v >> 8) & 0xFFu));
        d.push_back((uint8_t)((v >> 16) & 0xFFu));
        d.push_back((uint8_t)((v >> 24) & 0xFFu));
    };

    std::vector<uint32_t> eligible;
    eligible.reserve(planets.size());
    for (uint32_t p : planets) {
        if (!seen.insert(p).second)
            continue;
        auto it = cities.find(p);
        if (it != cities.end() && !it->second.empty())
            eligible.push_back(p);
    }
    if (eligible.empty())
        return res;
    if (max_parts == 0) {
        res.status = CityPackStatus::TooManyParts;
        res.skipped_planets = eligible.size();
        res.failed_planet = eligible.front();
        return res;
    }
    if (max_record_bytes < 16) {
        res.status = CityPackStatus::RecordLimitExceeded;
        res.skipped_planets = eligible.size();
        res.failed_planet = eligible.front();
        return res;
    }

    for (size_t idx = 0; idx < eligible.size(); idx++) {
        uint32_t p = eligible[idx];
        const auto& blob = cities.at(p);
        size_t entry_bytes = 8u + blob.size();
        if (2u + entry_bytes > max_record_bytes) {
            res.status = CityPackStatus::RecordLimitExceeded;
            res.parts.clear();
            res.failed_planet = p;
            res.skipped_planets = eligible.size() - idx;
            return res;
        }
        if (count > 0 && (2u + body.size() + entry_bytes > max_record_bytes || count == 0xFFFFu)) {
            if (!flush() || res.parts.size() >= max_parts) {
                res.status = CityPackStatus::TooManyParts;
                res.parts.clear();
                res.failed_planet = p;
                res.skipped_planets = eligible.size() - idx;
                return res;
            }
        }
        push_u32(body, p);
        push_u32(body, (uint32_t)blob.size());
        body.insert(body.end(), blob.begin(), blob.end());
        count++;
        res.packed_planets++;
    }
    if (!flush()) {
        res.status = CityPackStatus::TooManyParts;
        res.parts.clear();
        res.failed_planet = eligible.back();
        res.skipped_planets = 1;
        return res;
    }
    return res;
}

inline std::vector<std::vector<uint8_t>> pack_city_records(
    const std::vector<uint32_t>& planets, const std::map<uint32_t, std::vector<uint8_t>>& cities,
    size_t max_record_bytes)
{
    auto res = pack_city_records_checked(planets, cities, max_record_bytes, kCityStoreMaxParts);
    return res.ok() ? std::move(res.parts) : std::vector<std::vector<uint8_t>>{};
}

enum class SnapshotCommitStatus : uint8_t {
    Ok,
    RecordLimitExceeded,
    TooManyParts,
    PutRejected,
    FileLimitExceeded,
};

struct SnapshotCommitResult {
    SnapshotCommitStatus status = SnapshotCommitStatus::Ok;
    std::string failed_key;
    std::string failed_record;
    uint32_t failed_planet = 0;
    size_t encoded_bytes = 0;
    uint32_t colonies_written = 0;
    uint32_t city_parts_written = 0;
    bool ok() const { return status == SnapshotCommitStatus::Ok; }
};

// BUG-2123: Atomically stage all linked space.colonies + space.cities* records for every kept player
// and verify both per-record (256 KiB) and whole-file (8 MiB, including hex/text encoding overhead)
// limits before committing anything into `live_store`. On failure `live_store` is completely untouched.
template <class StoreT, class KeptStoreT, class EncodeColoniesFn>
SnapshotCommitResult stage_commit_space_colonies(StoreT& live_store, const KeptStoreT& kept_store,
                                                 const ColonyLayoutCache& layouts, EncodeColoniesFn&& encode_colonies,
                                                 int64_t now, size_t max_record_bytes,
                                                 size_t max_parts = kCityStoreMaxParts)
{
    SnapshotCommitResult res;
    StoreT staged = live_store;
    static const std::map<uint32_t, std::vector<uint8_t>> kEmptyCities;

    for (const auto& [key, e] : kept_store.entries()) {
        if (!e.have)
            continue;
        auto col_st = staged.put_checked(key, e.name, "space.colonies", 1, encode_colonies(e.value), now, true);
        if (col_st == StoreT::PutStatus::Invalid)
            continue; // non-persisted key (e.g. fallback "n:..." when salt unavailable)
        if (col_st == StoreT::PutStatus::TooLarge) {
            res.status = SnapshotCommitStatus::PutRejected;
            res.failed_key = key;
            res.failed_record = "space.colonies";
            return res;
        }
        if (col_st == StoreT::PutStatus::Changed)
            res.colonies_written++;

        const auto* active = layouts.active_for(key);
        auto packed = pack_city_records_checked(e.value, active ? *active : kEmptyCities, max_record_bytes, max_parts);
        if (!packed.ok()) {
            res.status = (packed.status == CityPackStatus::TooManyParts) ? SnapshotCommitStatus::TooManyParts
                                                                         : SnapshotCommitStatus::RecordLimitExceeded;
            res.failed_key = key;
            res.failed_record = "space.cities";
            res.failed_planet = packed.failed_planet;
            return res;
        }
        for (size_t pi = 0; pi < packed.parts.size(); pi++) {
            std::string rec_name = city_record_name(pi);
            auto st = staged.put_checked(key, e.name, rec_name, 1, packed.parts[pi], now, true);
            if (st == StoreT::PutStatus::TooLarge || st == StoreT::PutStatus::Invalid) {
                res.status = SnapshotCommitStatus::PutRejected;
                res.failed_key = key;
                res.failed_record = std::move(rec_name);
                return res;
            }
            if (st == StoreT::PutStatus::Changed)
                res.city_parts_written++;
        }
        for (size_t pi = packed.parts.size(); pi < max_parts; pi++)
            staged.erase(key, city_record_name(pi));
    }

    std::string encoded;
    if (!staged.encode_checked(encoded)) {
        res.status = SnapshotCommitStatus::FileLimitExceeded;
        res.encoded_bytes = encoded.size();
        return res;
    }
    res.encoded_bytes = encoded.size();
    live_store = std::move(staged);
    return res;
}

inline void unpack_city_record(const std::vector<uint8_t>& data, size_t max_blob_bytes,
                               std::map<uint32_t, std::vector<uint8_t>>& out)
{
    if (data.size() < 2)
        return;
    uint16_t n = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
    size_t pos = 2;
    auto read_u32 = [&](uint32_t& v) -> bool {
        if (pos + 4 > data.size())
            return false;
        v = (uint32_t)data[pos] | ((uint32_t)data[pos + 1] << 8) | ((uint32_t)data[pos + 2] << 16) |
            ((uint32_t)data[pos + 3] << 24);
        pos += 4;
        return true;
    };
    for (uint16_t i = 0; i < n; i++) {
        uint32_t p = 0, len = 0;
        if (!read_u32(p) || !read_u32(len) || len > max_blob_bytes || pos + len > data.size())
            break;
        if (!out.count(p))
            out[p].assign(data.begin() + pos, data.begin() + pos + len);
        pos += len;
    }
}

// Sequential K_KEPT batch helpers (BUG-2116): preserves wire::space_map::Kept's 200-planet per-packet
// limit while allowing restore of >200 kept colonies (e.g. 201..250+) across multiple K_KEPT messages.
inline std::vector<uint32_t> kept_batch_slice(const std::vector<uint32_t>& all, size_t offset)
{
    if (offset >= all.size())
        return {};
    size_t end = std::min(all.size(), offset + kKeptBatchMax);
    return std::vector<uint32_t>(all.begin() + offset, all.begin() + end);
}

inline constexpr uint32_t kept_planet_star(uint32_t planet_id) { return planet_id & 0x00FFFFFFu; }

struct StarBatchPartition {
    bool ok = true;
    std::vector<std::vector<uint32_t>> batches;
    uint32_t oversize_star = 0;
    size_t oversize_count = 0;
};

// BUG-2132: Partition a kept colony roster into whole-star batches so sibling planets of the same
// star system are never split across two K_KEPT batches (which caused take_npc_star() to reject both
// halves as conflicts on NPC-owned stars). Preserves first-seen star order and planet order within
// each star, deduplicating exact planet IDs. Fails explicitly if any single star exceeds `max_batch`.
inline StarBatchPartition partition_kept_batches_by_star(const std::vector<uint32_t>& roster, size_t max_batch)
{
    StarBatchPartition out;
    if (roster.empty())
        return out;
    if (max_batch == 0) {
        out.ok = false;
        out.oversize_star = kept_planet_star(roster.front());
        out.oversize_count = 1;
        return out;
    }
    std::vector<uint32_t> star_order;
    std::map<uint32_t, std::vector<uint32_t>> by_star;
    std::set<uint32_t> seen;
    for (uint32_t p : roster) {
        if (!seen.insert(p).second)
            continue;
        uint32_t st = kept_planet_star(p);
        auto it = by_star.find(st);
        if (it == by_star.end()) {
            star_order.push_back(st);
            by_star[st].push_back(p);
        } else {
            it->second.push_back(p);
        }
    }
    for (uint32_t st : star_order) {
        const auto& grp = by_star[st];
        if (grp.size() > max_batch) {
            out.ok = false;
            out.batches.clear();
            out.oversize_star = st;
            out.oversize_count = grp.size();
            return out;
        }
    }
    std::vector<uint32_t> cur;
    cur.reserve(std::min(max_batch, seen.size()));
    for (uint32_t st : star_order) {
        const auto& grp = by_star[st];
        if (!cur.empty() && cur.size() + grp.size() > max_batch) {
            out.batches.push_back(std::move(cur));
            cur.clear();
        }
        cur.insert(cur.end(), grp.begin(), grp.end());
    }
    if (!cur.empty())
        out.batches.push_back(std::move(cur));
    if (out.batches.size() > 0xFFFFu) {
        out.ok = false;
        out.batches.clear();
    }
    return out;
}

inline bool kept_batch_has_unrestored(const std::vector<uint32_t>& planets, const std::set<uint32_t>& done_in_epoch)
{
    if (planets.empty())
        return done_in_epoch.empty();
    for (uint32_t p : planets)
        if (!done_in_epoch.count(p))
            return true;
    return false;
}

// BUG-2125 (B3): Portable resumable guest colony restore state machine.
// Keeps immutable input, waiting IDs, completed IDs, accumulated failures, and a bounded cache of
// completed batch replies for the active scope (epoch, session, owner, slot). Retry ticks execute
// ONLY waiting IDs; duplicate active batches are suppressed; duplicate completed batches return
// the cached final reply without replaying colony or city effects.
struct RestoreBatchKey {
    bool tagged = false;
    uint32_t transfer_id = 0;
    uint16_t batch_index = 0;
    uint16_t total_batches = 0;

    bool same_tag(const RestoreBatchKey& o) const
    {
        return tagged && o.tagged && transfer_id == o.transfer_id && batch_index == o.batch_index &&
               total_batches == o.total_batches;
    }
};

struct GuestRestoreState {
    static constexpr size_t kMaxReplyHistory = 16;

    enum class AcceptResult : uint8_t {
        Started,             // new batch accepted into active task
        SuppressActiveDup,   // duplicate of currently running batch: suppressed without replay
        ReturnCachedReply,   // duplicate of already-completed batch: send cached reply immediately
        RejectDifferentBusy, // different batch arrived while another batch is still running
    };

    struct Scope {
        uint32_t epoch = 0;       // Space host world_epoch (0 while queued pre-load)
        uint32_t session_gen = 0; // incremented on session_end / disconnect
        uint8_t owner_id = 0;     // guest session id (m.to)
        std::string slot_key;     // normalized slot key if known
    };

    struct CompletedReply {
        RestoreBatchKey key;
        std::vector<uint32_t> input_planets;
        std::vector<uint32_t> failed;
    };

    struct ActiveTask {
        bool active = false;
        RestoreBatchKey key;
        std::vector<uint32_t> input_planets;      // immutable batch input
        std::set<uint32_t> input_set;             // immutable set passed to colonize_own
        std::vector<uint32_t> waiting;            // ONLY IDs remaining to attempt on retry ticks
        std::set<uint32_t> colonized_wait_cities; // colonized already, only waiting on colony_cities_apply
        std::set<uint32_t> completed_ok;          // succeeded in this batch
        std::vector<uint32_t> failed;             // accumulated permanent failures across ALL ticks
        std::set<uint32_t> failed_set;            // dedup guard for `failed`
        double wait_until = 0.0;
    };

    Scope scope;
    ActiveTask task;
    std::set<uint32_t> handled_in_scope;   // all planets completed (ok or failed) in current scope
    std::set<uint32_t> succeeded_in_scope; // planets that succeeded in current scope
    std::set<uint32_t> failed_in_scope;    // planets that permanently failed in current scope
    std::deque<CompletedReply> reply_history;
    uint32_t completed_batches = 0;

    void clear_work()
    {
        task = {};
        handled_in_scope.clear();
        succeeded_in_scope.clear();
        failed_in_scope.clear();
        reply_history.clear();
        completed_batches = 0;
    }

    void reset_session()
    {
        clear_work();
        scope.epoch = 0;
        scope.owner_id = 0;
        scope.slot_key.clear();
        scope.session_gen++;
    }

    // Synchronize scope against current (epoch, owner_id, slot_key). Moving from pre-load epoch 0 to
    // the first host world epoch binds epoch without discarding a queued unstarted task; any change
    // of a bound epoch, owner, or slot invalidates active work and reply history. Returns true if invalidated.
    bool sync_scope(uint32_t host_epoch, uint8_t owner_id, const std::string& slot_key)
    {
        bool invalidate = false;
        if (scope.owner_id != 0 && owner_id != 0 && scope.owner_id != owner_id)
            invalidate = true;
        if (!scope.slot_key.empty() && !slot_key.empty() && scope.slot_key != slot_key)
            invalidate = true;
        if (scope.epoch != 0 && host_epoch != 0 && scope.epoch != host_epoch)
            invalidate = true;
        if (invalidate) {
            clear_work();
            scope.epoch = host_epoch;
            scope.owner_id = owner_id;
            scope.slot_key = slot_key;
            return true;
        }
        if (scope.epoch == 0 && host_epoch != 0)
            scope.epoch = host_epoch;
        if (scope.owner_id == 0 && owner_id != 0)
            scope.owner_id = owner_id;
        if (scope.slot_key.empty() && !slot_key.empty())
            scope.slot_key = slot_key;
        return false;
    }

    bool has_completed_in_epoch(uint32_t epoch) const
    {
        return epoch != 0 && scope.epoch == epoch && completed_batches > 0;
    }

    static bool same_batch(const RestoreBatchKey& a_key, const std::vector<uint32_t>& a_planets,
                           const RestoreBatchKey& b_key, const std::vector<uint32_t>& b_planets)
    {
        if (a_key.tagged || b_key.tagged)
            return a_key.same_tag(b_key) && a_planets == b_planets;
        return a_planets == b_planets;
    }

    AcceptResult on_kept_request(const RestoreBatchKey& key, const std::vector<uint32_t>& planets, double now,
                                 double wait_window_secs, CompletedReply& out_cached_reply)
    {
        // 1. Duplicate of a completed batch -> return cached final reply (preserving all earlier failures!)
        for (auto it = reply_history.rbegin(); it != reply_history.rend(); ++it) {
            if (same_batch(it->key, it->input_planets, key, planets)) {
                out_cached_reply = *it;
                out_cached_reply.key = key; // echo caller's tag if present
                return AcceptResult::ReturnCachedReply;
            }
        }
        // 2. Active task already running -> suppress exact duplicate, reject conflicting different batch
        if (task.active) {
            if (same_batch(task.key, task.input_planets, key, planets))
                return AcceptResult::SuppressActiveDup;
            return AcceptResult::RejectDifferentBusy;
        }
        // 3. Untagged fallback when reply_history rolled over: if every planet is already handled in this
        // scope, reconstruct the cached failure subset without replaying completed colonies.
        if (!key.tagged && !handled_in_scope.empty() && !planets.empty() &&
            !kept_batch_has_unrestored(planets, handled_in_scope)) {
            out_cached_reply = {};
            out_cached_reply.key = key;
            out_cached_reply.input_planets = planets;
            std::set<uint32_t> seen;
            for (uint32_t p : planets)
                if (failed_in_scope.count(p) && seen.insert(p).second)
                    out_cached_reply.failed.push_back(p);
            return AcceptResult::ReturnCachedReply;
        }
        // 4. Start new resumable task with immutable input and deduplicated waiting queue.
        task = {};
        task.active = true;
        task.key = key;
        task.input_planets = planets;
        task.input_set.insert(planets.begin(), planets.end());
        task.wait_until = now + wait_window_secs;
        std::set<uint32_t> seen;
        for (uint32_t p : planets) {
            if (!seen.insert(p).second)
                continue;
            // Never replay a colony that already succeeded in this exact world scope.
            if (succeeded_in_scope.count(p)) {
                task.completed_ok.insert(p);
                continue;
            }
            task.waiting.push_back(p);
        }
        return AcceptResult::Started;
    }

    // Run one resume pass over ONLY `task.waiting`. Returns true when the batch finishes and fills
    // `out_reply` with the complete accumulated failures across all ticks of this batch.
    // `colonize_fn(planet, immutable_input_set) -> std::string` ("" ok, "wait" retry later, else failure)
    // `cities_fn(planet) -> std::string` ("" done/none, "wait" retry later, else non-fatal already handled)
    template <class ColonizeFn, class CitiesFn, class OnOkFn, class OnFailFn>
    bool step(ColonizeFn&& colonize_fn, CitiesFn&& cities_fn, OnOkFn&& on_ok, OnFailFn&& on_fail,
              CompletedReply& out_reply)
    {
        if (!task.active)
            return false;
        std::vector<uint32_t> next_wait;
        for (uint32_t p : task.waiting) {
            std::string why;
            if (!task.colonized_wait_cities.count(p))
                why = colonize_fn(p, task.input_set);
            if (why.empty()) {
                std::string cwhy = cities_fn(p);
                if (cwhy == "wait") {
                    task.colonized_wait_cities.insert(p);
                    why = "wait";
                } else {
                    task.colonized_wait_cities.erase(p);
                }
            }
            if (why == "wait") {
                next_wait.push_back(p);
            } else if (!why.empty()) {
                if (task.failed_set.insert(p).second)
                    task.failed.push_back(p);
                handled_in_scope.insert(p);
                failed_in_scope.insert(p);
                on_fail(p, why);
            } else {
                task.completed_ok.insert(p);
                handled_in_scope.insert(p);
                succeeded_in_scope.insert(p);
                failed_in_scope.erase(p);
                on_ok(p);
            }
        }
        task.waiting = std::move(next_wait);
        if (!task.waiting.empty())
            return false;

        CompletedReply rep;
        rep.key = task.key;
        rep.input_planets = std::move(task.input_planets);
        rep.failed = std::move(task.failed);
        reply_history.push_back(rep);
        while (reply_history.size() > kMaxReplyHistory)
            reply_history.pop_front();
        completed_batches++;
        task = {};
        out_reply = std::move(rep);
        return true;
    }
};

// BUG-2124 / BUG-2126 (B4): Portable host-side Space kept-colony restore transfer coordinator.
// Scopes each transfer to (peer_id, session_gen, epoch, slot_key, immutable_roster), correlates replies
// strictly on (transfer_id, batch_index, total_batches) for space >= 1.14 peers, keeps retry changing
// send time ONLY, uses verified single-packet untagged requests (<= 250) for <= 1.13 peers, blocks unsafe
// > 250 multi-batch truncation for <= 1.13 peers while retaining the full protected roster, and unlocks
// roster replacement ONLY after the final matching batch reply is confirmed.
struct HostKeptTransfer {
    static constexpr double kRetryInterval = 10.0;
    static constexpr uint32_t kMaxRetries = 6;
    static constexpr double kResyncCooldown = 30.0; // BUG-2133: min interval between periodic protected resync probes
    static constexpr size_t kLegacySingleMax = 250; // verified <= Connection::kMaxSingle (1163 B) on 0.8.13 & 0.8.14

    enum class Mode : uint8_t {
        None,
        TaggedMultiBatch,     // space >= 1.14: whole-star <=200-ID batches with (transfer_id, batch_index, total_batches)
        LegacySingle200,      // <= 1.13, <= 200 IDs: original untagged legacy wire bytes
        LegacySingle250,      // <= 1.13, 201..250 IDs: single untagged packet (no batch 2 truncation)
        BlockedOldPeer,       // <= 1.13, > 250 IDs: unsafe to split; warn and keep full protected roster locked
        BlockedOversizeGroup, // space >= 1.14: one star has > 200 colonies; cannot split safely, keep roster protected
    };

    enum class BeginOutcome : uint8_t {
        NothingToSend,
        SentBatch,
        BlockedOldPeer,
        BlockedOversizeGroup,
    };

    enum class DoneOutcome : uint8_t {
        Ignored,       // stale, wrong peer/session/epoch/slot, mismatched tag, or invalid failed planet ID
        SentNextBatch, // current batch confirmed; next batch emitted with same transfer_id
        Completed,     // final batch confirmed; out_final_roster ready and roster protection unlocked
    };

    struct OutBatch {
        uint8_t to = 0;
        std::vector<uint32_t> planets;
        bool has_tag = false;
        uint32_t transfer_id = 0;
        uint16_t batch_index = 0;
        uint16_t total_batches = 0;
        bool allow_legacy_250 = false;
    };

    struct Active {
        bool active = false;
        bool timed_out = false;
        Mode mode = Mode::None;
        uint8_t peer_id = 0xFF;
        uint32_t session_gen = 0;
        uint32_t epoch = 0;
        std::string slot_key;
        uint32_t transfer_id = 0;
        uint16_t batch_index = 0;
        uint16_t total_batches = 0;
        std::vector<uint32_t> immutable_roster;
        std::vector<std::vector<uint32_t>> batches; // BUG-2132: frozen batch membership for retries & validation
        uint32_t oversize_star = 0;
        size_t oversize_count = 0;
        std::set<uint32_t> confirmed_failed;
        double sent_at = 0.0;
        double timed_out_at = 0.0;
        uint32_t retries = 0;
        uint32_t resyncs = 0;
    };

    uint32_t session_gen = 1;
    uint32_t next_transfer_id = 0;
    std::map<std::string, Active> by_key;

    void reset_world() { by_key.clear(); }

    void reset_session()
    {
        by_key.clear();
        session_gen++;
    }

    void cancel_key(const std::string& key) { by_key.erase(key); }

    void cancel_peer(uint8_t peer_id)
    {
        for (auto it = by_key.begin(); it != by_key.end();)
            it = (it->second.peer_id == peer_id) ? by_key.erase(it) : std::next(it);
    }

    void rekey_cancel(const std::string& from, const std::string& to)
    {
        by_key.erase(from);
        by_key.erase(to);
    }

    // True while the host's stored roster for `key` must NOT be overwritten by a guest roster
    // (active restore, blocked old peer / oversize star group, or timed-out restore retaining the full prior snapshot).
    bool is_protected(const std::string& key) const
    {
        auto it = by_key.find(key);
        return it != by_key.end() && (it->second.active || it->second.timed_out ||
                                      it->second.mode == Mode::BlockedOldPeer ||
                                      it->second.mode == Mode::BlockedOversizeGroup);
    }

    const Active* find(const std::string& key) const
    {
        auto it = by_key.find(key);
        return it == by_key.end() ? nullptr : &it->second;
    }

    static std::vector<uint32_t> batch_planets(const Active& a)
    {
        if (a.batch_index < a.batches.size())
            return a.batches[a.batch_index];
        return {};
    }

    static OutBatch build_packet(const Active& a)
    {
        OutBatch pkt;
        pkt.to = a.peer_id;
        pkt.planets = batch_planets(a);
        if (a.mode == Mode::TaggedMultiBatch) {
            pkt.has_tag = true;
            pkt.transfer_id = a.transfer_id;
            pkt.batch_index = a.batch_index;
            pkt.total_batches = a.total_batches;
        } else if (a.mode == Mode::LegacySingle250) {
            pkt.allow_legacy_250 = true;
        }
        return pkt;
    }

    BeginOutcome begin_transfer(const std::string& key, uint8_t peer_id, uint32_t epoch, const std::string& slot_key,
                                const std::vector<uint32_t>& roster, bool peer_supports_v14, double now,
                                OutBatch& out_pkt)
    {
        out_pkt = {};
        if (key.empty() || roster.empty()) {
            by_key.erase(key);
            return BeginOutcome::NothingToSend;
        }
        // Detach any prior transfer bound to this peer_id under another key.
        for (auto it = by_key.begin(); it != by_key.end();)
            it = (it->first != key && it->second.peer_id == peer_id) ? by_key.erase(it) : std::next(it);

        std::vector<uint32_t> unique_roster;
        unique_roster.reserve(roster.size());
        std::set<uint32_t> seen;
        for (uint32_t p : roster)
            if (seen.insert(p).second)
                unique_roster.push_back(p);

        Active a;
        a.active = true;
        a.peer_id = peer_id;
        a.session_gen = session_gen;
        a.epoch = epoch;
        a.slot_key = slot_key;
        a.immutable_roster = std::move(unique_roster);
        a.sent_at = now;
        a.transfer_id = ++next_transfer_id;
        if (a.transfer_id == 0)
            a.transfer_id = ++next_transfer_id;

        if (peer_supports_v14) {
            auto part = partition_kept_batches_by_star(a.immutable_roster, kKeptBatchMax);
            if (!part.ok || part.batches.empty()) {
                a.mode = Mode::BlockedOversizeGroup;
                a.active = false;
                a.oversize_star = part.oversize_star;
                a.oversize_count = part.oversize_count;
                by_key[key] = std::move(a);
                return BeginOutcome::BlockedOversizeGroup;
            }
            a.mode = Mode::TaggedMultiBatch;
            a.batches = std::move(part.batches);
            a.total_batches = (uint16_t)a.batches.size();
            a.batch_index = 0;
        } else if (a.immutable_roster.size() <= kKeptBatchMax) {
            a.mode = Mode::LegacySingle200;
            a.batches.push_back(a.immutable_roster);
            a.total_batches = 1;
            a.batch_index = 0;
        } else if (a.immutable_roster.size() <= kLegacySingleMax) {
            a.mode = Mode::LegacySingle250;
            a.batches.push_back(a.immutable_roster);
            a.total_batches = 1;
            a.batch_index = 0;
        } else {
            a.mode = Mode::BlockedOldPeer;
            a.active = false;
            by_key[key] = std::move(a);
            return BeginOutcome::BlockedOldPeer;
        }

        out_pkt = build_packet(a);
        by_key[key] = std::move(a);
        return BeginOutcome::SentBatch;
    }

    // Retry ONLY changes send time (and retry counter); transfer_id, batch_index, and frozen batch
    // membership stay untouched. On disconnect: cancels transfer (retaining stored roster). On max
    // retries (BUG-2133): stops automatic resending (`timed_out = true`) WITHOUT abandoning the
    // outstanding transfer (`active` stays true and stored roster stays protected) so an exact late
    // reply or explicit protected resync can still recover and unlock future progress.
    template <class HereFn, class ResendFn, class OnTimeoutFn>
    void tick_retries(double now, HereFn&& peer_here, ResendFn&& resend_fn, OnTimeoutFn&& on_timeout)
    {
        for (auto it = by_key.begin(); it != by_key.end();) {
            Active& a = it->second;
            if (!peer_here(a.peer_id)) {
                it = by_key.erase(it);
                continue;
            }
            if (a.active && !a.timed_out && a.mode != Mode::BlockedOldPeer && a.mode != Mode::BlockedOversizeGroup &&
                now - a.sent_at > kRetryInterval) {
                if (a.retries >= kMaxRetries) {
                    a.timed_out = true;
                    a.timed_out_at = now;
                    on_timeout(it->first, a);
                } else {
                    a.sent_at = now;
                    a.retries++;
                    resend_fn(it->first, build_packet(a));
                }
            }
            ++it;
        }
    }

    // BUG-2133: Explicitly resynchronize a retry-expired transfer without dropping host roster protection.
    // Keeps immutable_roster, frozen batches, transfer_id, batch_index, and confirmed_failed unchanged so
    // a still-waiting or already-completed guest responds cleanly (SuppressActiveDup / ReturnCachedReply)
    // while a guest that missed the earlier sends can start and confirm the outstanding batch. Works for
    // both tagged (space >= 1.14) and untagged (<= 1.13) links.
    bool resync_timed_out(const std::string& key, uint8_t peer_id, uint32_t epoch, const std::string& slot_key,
                          double now, bool force, OutBatch& out_pkt)
    {
        out_pkt = {};
        auto it = by_key.find(key);
        if (it == by_key.end())
            return false;
        Active& a = it->second;
        if (!a.active || !a.timed_out || a.mode == Mode::BlockedOldPeer || a.mode == Mode::BlockedOversizeGroup)
            return false;
        if (a.peer_id != peer_id || a.session_gen != session_gen || a.epoch != epoch)
            return false;
        if (a.slot_key.empty() && !slot_key.empty())
            a.slot_key = slot_key;
        else if (!a.slot_key.empty() && a.slot_key != slot_key)
            return false;
        if (!force && now - a.timed_out_at < kResyncCooldown)
            return false;
        a.timed_out = false;
        a.sent_at = now;
        a.retries = force ? 0u : kMaxRetries;
        a.resyncs++;
        out_pkt = build_packet(a);
        return true;
    }

    DoneOutcome on_kept_done(uint8_t origin, uint32_t epoch, const std::string& slot_key, bool has_tag,
                             uint32_t transfer_id, uint16_t batch_index, uint16_t total_batches,
                             const std::vector<uint32_t>& failed, double now, std::string& out_key,
                             OutBatch& out_next_pkt, std::vector<uint32_t>& out_final_roster)
    {
        out_key.clear();
        out_next_pkt = {};
        out_final_roster.clear();

        auto match = by_key.end();
        for (auto it = by_key.begin(); it != by_key.end(); ++it) {
            if (it->second.active && it->second.peer_id == origin) {
                match = it;
                break;
            }
        }
        if (match == by_key.end())
            return DoneOutcome::Ignored;

        Active& a = match->second;
        if (a.mode == Mode::BlockedOldPeer || a.mode == Mode::BlockedOversizeGroup || a.session_gen != session_gen ||
            a.epoch != epoch)
            return DoneOutcome::Ignored;
        if (a.slot_key.empty() && !slot_key.empty())
            a.slot_key = slot_key;
        else if (!a.slot_key.empty() && a.slot_key != slot_key)
            return DoneOutcome::Ignored;

        // Validate exact correlation tag for space >= 1.14, or strict untagged match for legacy <= 1.13.
        if (a.mode == Mode::TaggedMultiBatch) {
            if (!has_tag || transfer_id != a.transfer_id || batch_index != a.batch_index ||
                total_batches != a.total_batches)
                return DoneOutcome::Ignored;
        } else {
            if (has_tag)
                return DoneOutcome::Ignored;
        }

        // Validate failure list strictly against the current outstanding batch (reject out-of-batch/duplicate IDs).
        std::vector<uint32_t> cur = batch_planets(a);
        std::set<uint32_t> cur_set(cur.begin(), cur.end());
        std::set<uint32_t> seen_failed;
        for (uint32_t p : failed) {
            if (!cur_set.count(p) || !seen_failed.insert(p).second)
                return DoneOutcome::Ignored;
        }
        for (uint32_t p : seen_failed)
            a.confirmed_failed.insert(p);

        out_key = match->first;
        if ((uint32_t)a.batch_index + 1u < (uint32_t)a.total_batches) {
            a.batch_index++;
            a.sent_at = now;
            a.retries = 0;
            a.timed_out = false;
            a.timed_out_at = 0.0;
            out_next_pkt = build_packet(a);
            return DoneOutcome::SentNextBatch;
        }

        // Final matching batch confirmed: compute final roster and unlock protection.
        out_final_roster.reserve(a.immutable_roster.size());
        for (uint32_t p : a.immutable_roster)
            if (!a.confirmed_failed.count(p))
                out_final_roster.push_back(p);
        by_key.erase(match);
        return DoneOutcome::Completed;
    }
};

// ---------------- Stage E1: read-only galaxy-map overlay event input ----------------
// Short-lived value input populated from spacecoop::draw_overlay() and passed through
// spaceext::overlay_all() so space_map.cpp does not call back into spacecoop.cpp.
struct MapEventInfo {
    uint8_t origin = 0;
    uint8_t kind = 0; // 0 = raid, 1 = eco_disaster, 2 = partner_mission
    uint32_t star = 0;
    uint32_t planet = 0;
    uint16_t remaining = 0;
};

struct MapOverlayInput {
    bool events_and_eco_ui = false;
    std::vector<MapEventInfo> map_events;
};

inline bool map_event_beacon_visible(const MapEventInfo& ev, uint8_t me, bool rivals_fow, bool can_jump_partner)
{
    if (ev.origin == me || !ev.star)
        return false;
    if (rivals_fow && !can_jump_partner)
        return false;
    return true;
}

// ---------------- BUG-2141: K_SPICE_TAKEN message-level delta vs legacy absolute mode ----------------
// Decide delta vs legacy mode ONCE per K_SPICE_TAKEN message so a valid tagged delta vector with
// zero deductions (e.g. [3, 0]) leaves untouched cities' fresh local production intact instead of
// falling through to the legacy absolute-value branch.
inline constexpr uint8_t kSpiceDeltaTag = 0xD1;

inline bool spice_taken_delta_vector_valid(bool has_delta, const float* delta, size_t delta_count, size_t city_count)
{
    if (!has_delta || delta_count != city_count)
        return false;
    if (city_count == 0)
        return true;
    if (!delta)
        return false;
    for (size_t i = 0; i < city_count; i++) {
        if (!std::isfinite(delta[i]) || delta[i] < 0.f || delta[i] >= 1e6f)
            return false;
    }
    return true;
}

template <class ReaderT>
inline bool read_spice_taken_delta_tail(ReaderT& r, size_t city_count, bool& out_has_delta,
                                        std::vector<float>& out_delta)
{
    out_has_delta = false;
    out_delta.clear();
    if (r.left() == 0)
        return true;
    uint8_t tag = r.u8();
    if (!r.ok())
        return false;
    if (tag != kSpiceDeltaTag)
        return true; // unknown future extension tag: keep legacy prefix without delta
    if (r.left() < city_count * 4u)
        return false; // truncated 0xD1 delta extension: reject instead of falling back to stale absolute values
    out_delta.reserve(city_count);
    for (size_t i = 0; i < city_count; i++)
        out_delta.push_back(r.f32());
    if (!r.ok() || !spice_taken_delta_vector_valid(true, out_delta.empty() ? nullptr : out_delta.data(),
                                                   out_delta.size(), city_count)) {
        out_delta.clear();
        return false;
    }
    out_has_delta = true;
    return true;
}

inline float apply_spice_taken_cities(float* const* cities, size_t city_count, const float* left, size_t left_count,
                                      bool has_delta, const float* delta, size_t delta_count, bool delta_fix,
                                      float eps)
{
    if (!cities || !left || city_count == 0 || city_count != left_count)
        return 0.f;
    const bool use_delta = delta_fix && spice_taken_delta_vector_valid(has_delta, delta, delta_count, city_count);
    float took = 0.f;
    if (use_delta) {
        for (size_t i = 0; i < city_count; i++) {
            float cur = std::isfinite(*cities[i]) ? *cities[i] : 0.f;
            if (delta[i] > eps) {
                float nxt = std::max(0.f, cur - delta[i]);
                took += cur - nxt;
                *cities[i] = nxt;
            }
        }
        return took;
    }
    for (size_t i = 0; i < city_count; i++) {
        float cur = std::isfinite(*cities[i]) ? *cities[i] : 0.f;
        if (std::isfinite(left[i]) && left[i] >= 0.f && left[i] < cur - eps) {
            took += cur - left[i];
            *cities[i] = left[i]; // genuine legacy untagged peer fallback
        }
    }
    return took;
}

// ---------------- BUG-2143: Reference-based paced city layout replay queue ----------------
// Queues planet references (peer, owner, planet, world_epoch, session_gen, shared) instead of
// freezing city blobs at enqueue time. At send time, validates session/epoch/peer presence, skips
// backpressured peers (> kBackpressureLimit) without stalling other peers, and resolves one current
// authoritative layout per planet.
struct PacedCityReplayQueue {
    static constexpr size_t kMaxEntries = 128;
    static constexpr size_t kMaxPerTick = 2;
    static constexpr uint32_t kBackpressureLimit = 256u;

    struct Ref {
        uint8_t peer = 0;         // recipient peer ID
        uint8_t owner = 0;        // 0 = host/shared, >0 = partner owner for non-shared colony
        uint32_t planet = 0;      // PlanetID
        uint32_t world_epoch = 0; // Space world epoch when enqueued
        uint32_t session_gen = 0; // host session generation when enqueued
        bool shared = false;      // true if Space Together shared colony
    };

    uint32_t session_gen = 1;
    std::deque<Ref> q;

    bool empty() const { return q.empty(); }
    size_t size() const { return q.size(); }

    void clear() { q.clear(); }

    void reset_session()
    {
        q.clear();
        session_gen++;
    }

    void on_peer_leave(uint8_t id)
    {
        for (auto it = q.begin(); it != q.end();) {
            if (it->peer == id || (!it->shared && it->owner == id))
                it = q.erase(it);
            else
                ++it;
        }
    }

    size_t count_for_peer(uint8_t id) const
    {
        size_t n = 0;
        for (const auto& r : q)
            if (r.peer == id || (!r.shared && r.owner == id))
                n++;
        return n;
    }

    bool enqueue(uint8_t peer, uint8_t owner, uint32_t planet, uint32_t world_epoch, bool shared)
    {
        if (peer == 0 || planet == 0)
            return false;
        const uint8_t key_owner = shared ? 0u : owner;
        for (auto& existing : q) {
            if (existing.peer == peer && existing.planet == planet && existing.shared == shared &&
                existing.owner == key_owner) {
                existing.world_epoch = world_epoch;
                existing.session_gen = session_gen;
                return true;
            }
        }
        if (q.size() >= kMaxEntries)
            return false;
        q.push_back({peer, key_owner, planet, world_epoch, session_gen, shared});
        return true;
    }

    template <class PeerHereFn, class PendingToFn, class ResolveFn, class EmitFn>
    size_t drain(uint32_t cur_epoch, PeerHereFn&& peer_here, PendingToFn&& pending_to, ResolveFn&& resolve_fn,
                 EmitFn&& emit_fn, size_t max_sends = kMaxPerTick)
    {
        size_t sent = 0;
        for (auto it = q.begin(); it != q.end() && sent < max_sends;) {
            if (it->session_gen != session_gen || it->world_epoch != cur_epoch || !peer_here(it->peer) ||
                (!it->shared && it->owner != 0 && !peer_here(it->owner))) {
                it = q.erase(it);
                continue;
            }
            if (pending_to(it->peer) > kBackpressureLimit) {
                ++it;
                continue;
            }
            Ref ref = *it;
            it = q.erase(it);
            uint8_t send_owner = ref.owner;
            std::vector<uint8_t> blob;
            if (!resolve_fn(ref, send_owner, blob) || blob.empty())
                continue;
            emit_fn(ref.peer, send_owner, ref.planet, blob);
            sent++;
        }
        return sent;
    }
};

// BUG-2143: Resolve the single current layout source for a queued PacedCityReplayQueue::Ref at send time.
// - Shared Space Together planet: pending unapplied guest edit for `cur_epoch` if present, else live host
//   colony layout when host is in Space and still owns it (never an older owner-specific partner copy).
// - Non-shared partner colony (owner != 0): dropped if the planet has since become a shared host colony;
//   otherwise resolves the current partner cache entry for (owner, planet).
// - Non-shared host colony (owner == 0, e.g. Space Rivals): resolves live host colony layout.
template <class HasHostColonyFn, class ReadHostLiveFn, class FindPendingFn, class FindPartnerFn>
inline bool resolve_paced_city_ref(const PacedCityReplayQueue::Ref& ref, bool shared_mode, bool host_in_space,
                                   uint32_t cur_epoch, uint32_t pending_epoch, HasHostColonyFn&& has_host_colony,
                                   ReadHostLiveFn&& read_host_live, FindPendingFn&& find_pending,
                                   FindPartnerFn&& find_partner, uint8_t& out_owner, std::vector<uint8_t>& out_blob)
{
    out_blob.clear();
    if (ref.shared) {
        if (!shared_mode)
            return false;
        const bool is_host_col = has_host_colony(ref.planet);
        if (pending_epoch == cur_epoch && cur_epoch != 0) {
            uint8_t pending_sender = 0;
            if (find_pending(ref.planet, pending_sender, out_blob) && !out_blob.empty()) {
                out_owner = 0;
                return true;
            }
        }
        if (!is_host_col || !host_in_space)
            return false;
        out_blob = read_host_live(ref.planet);
        out_owner = 0;
        return !out_blob.empty();
    }
    if (ref.owner == 0) {
        if (!host_in_space || !has_host_colony(ref.planet))
            return false;
        out_blob = read_host_live(ref.planet);
        out_owner = 0;
        return !out_blob.empty();
    }
    if (shared_mode && has_host_colony(ref.planet))
        return false;
    if (!find_partner(ref.owner, ref.planet, out_blob) || out_blob.empty())
        return false;
    out_owner = ref.owner;
    return true;
}

// Single-owner bounded partner map-event table (raid / eco-disaster / mission beacons).
// Preserves exact 64-key cap semantics: updates to existing keys always succeed at capacity,
// while a 65th distinct key is rejected until an existing entry is erased or expires.
template <typename EventT>
struct PartnerEventsTable {
    static constexpr size_t kMaxEntries = 64;
    static constexpr double kDefaultTtlSecs = 600.0;

    std::unordered_map<uint64_t, EventT> entries;

    bool upsert(uint64_t key, const EventT& val)
    {
        auto it = entries.find(key);
        if (it != entries.end()) {
            it->second = val;
            return true;
        }
        if (entries.size() >= kMaxEntries)
            return false;
        entries.emplace(key, val);
        return true;
    }

    size_t erase(uint64_t key) { return entries.erase(key); }

    template <class Pred>
    size_t erase_if(Pred&& pred)
    {
        size_t removed = 0;
        for (auto it = entries.begin(); it != entries.end();) {
            if (pred(it->first, it->second)) {
                it = entries.erase(it);
                removed++;
            } else {
                ++it;
            }
        }
        return removed;
    }

    size_t expire(double now, double ttl_secs = kDefaultTtlSecs)
    {
        return erase_if([now, ttl_secs](uint64_t, const EventT& ev) { return now - ev.updated_at > ttl_secs; });
    }

    void clear() { entries.clear(); }
    size_t size() const { return entries.size(); }
    bool empty() const { return entries.empty(); }
};

// BUG-2241: Classify incoming K_TERRA_REC at network intake (Present-safe, zero Spore calls).
// Away receivers (!in_space) must keep host records and queue g_terra_pending synchronously
// instead of passing through defer_world_op (which drops tasks while !in_space).
enum class TerraRecIntake : uint8_t {
    RejectInvalid = 0,
    DeferApplyInSpace = 1,
    QueueAwayPending = 2,
    DropAwaySkipped = 3,
};

inline TerraRecIntake classify_terra_rec_intake(bool values_valid, bool in_space, bool checked_fix, bool late_fix)
{
    if (!values_valid)
        return TerraRecIntake::RejectInvalid;
    if (in_space)
        return TerraRecIntake::DeferApplyInSpace;
    if (checked_fix && late_fix)
        return TerraRecIntake::QueueAwayPending;
    return TerraRecIntake::DropAwaySkipped;
}

} // namespace spacelogic
