// Portable shared Rivals mode logic (WP-R1 of 0.8.0, BUG-0794, docs/11-rivals.md sections 11.2, 11.4-11.8).
// No Windows or SporeKit dependencies so native Linux unit tests and fuzzers cover every state transition.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "net/utf8.h"

namespace rivals {

constexpr int kStages = 5;
constexpr int kMaxPlayers = 4;
constexpr int kRelPairs = 6; // upper triangle of 4x4: (0,1),(0,2),(0,3),(1,2),(1,3),(2,3)
constexpr int kMaxProposals = 16;
constexpr int kMaxBreakNotices = 6;
constexpr int kMaxProtections = 64;
constexpr int kMaxDraftItems = 16;
constexpr int kMaxChronicleHistory = 32;
constexpr size_t kMaxDraftLabelLen = 48;
constexpr size_t kMaxReasonLen = 64;

constexpr uint16_t kMinCatchupSecs = 60;
constexpr uint16_t kMaxCatchupSecs = 600;
constexpr uint16_t kDefaultCatchupSecs = 300;

constexpr uint8_t kMaxDraftPicks = 5;
constexpr uint8_t kDefaultDraftPicks = 3;

constexpr double kDefaultBreakNoticeSecs = 60.0;
constexpr double kDefaultAllyBreakGraceSecs = 2.5; // BUG-1579: prevent double-click on Accept Ally from immediately firing BreakAlly
constexpr double kDefaultPeaceTruceSecs = 60.0;    // GD-35 (BUG-1817): post-peace truce blocking immediate DeclareWar
constexpr double kDefaultDeclineCooldownSecs = 30.0; // GD-35 (BUG-1817): per-target cooldown after declined proposal
constexpr double kDefaultProtectSecs = 600.0;
constexpr double kDefaultNpcActionCooldownSecs = 60.0; // GD-41 (BUG-1817): per-(actor, action, npc) Influence cooldown
constexpr double kDefaultDraftTimeoutSecs = 60.0;

constexpr int32_t kDraftBasePayout = 100;
constexpr int32_t kDraftPayoutStep = 50;

constexpr int32_t kDefaultInfluenceBuyBase = 50;
constexpr int32_t kInfluenceBuyGain = 25;
constexpr int32_t kMaxInfluenceCarryover = 50; // GD-41 (BUG-1817): cap Influence carried across stages
constexpr int32_t kCostTurnAgainst = 30;
constexpr int32_t kCostProtect = 20;
constexpr int32_t kCostSmoothOver = 25;

// Chronicle point defaults (11.7 / GD-43 BUG-1817)
constexpr int32_t kPtsStageWin = 100;
constexpr int32_t kPtsSecond = 60;
constexpr int32_t kPtsThird = 35;
constexpr int32_t kPtsNpcFaction = 15;
constexpr int32_t kPtsWarWon = 40;
constexpr int32_t kPtsSpaceColony = 10;
constexpr int32_t kPtsSpaceAlly = 20;
constexpr int32_t kPtsGalaxyCore = 150;

// Game mode IDs (matching modes.h)
constexpr uint32_t kModeCell = 0x1654C00;
constexpr uint32_t kModeCreature = 0x1654C01;
constexpr uint32_t kModeTribe = 0x1654C02;
constexpr uint32_t kModeCiv = 0x1654C04;
constexpr uint32_t kModeSpace = 0x1654C05;

enum class Stage : uint8_t {
    Cell = 0,
    Creature = 1,
    Tribe = 2,
    Civ = 3,
    Space = 4,
    None = 255,
};

enum class StageMode : uint8_t {
    Together = 0,
    Rivals = 1,
};

enum class Preset : uint8_t {
    AllTogether = 0,
    AllRivals = 1,
    Custom = 2,
};

enum class BaseDistance : uint8_t {
    Near = 0,
    Middle = 1,
    Far = 2,
};

enum class Relation : uint8_t {
    Neutral = 0,
    Ally = 1,
    War = 2,
};

enum class ProposalKind : uint8_t {
    Ally = 1,
    Peace = 2,
};

enum class RelAction : uint8_t {
    ProposeAlly = 1,
    AcceptAlly = 2,
    DeclineAlly = 3,
    ProposePeace = 4,
    AcceptPeace = 5,
    DeclinePeace = 6,
    DeclareWar = 7,
    BreakAlly = 8,
};

enum class InfluenceAction : uint8_t {
    Buy = 1,
    TurnAgainst = 2,
    Protect = 3,
    SmoothOver = 4,
};

inline bool valid_stage(Stage s) { return (uint8_t)s < kStages; }
inline bool valid_player(uint8_t id) { return id < kMaxPlayers; }

// BUG-1579 / RTS-11 / GD-41 (BUG-1817): Influence purchase gate and per-stage display price scaling
// (Creature DNA 1x, Tribe food 1x, Civ Sporebucks 10x, Space Sporebucks 1000x = $50,000 base).
inline bool can_buy_influence_in_stage(Stage st, bool has_hook, bool is_rivals = true)
{
    return valid_stage(st) && st != Stage::Cell && has_hook && is_rivals;
}

// BUG-1623 / BUG-2253: Player relations (Declare war, Propose ally/peace) can only be changed when
// Rivals mode is enabled and the session is actively in a Rivals stage (never in Galaxy Menu Stage::None
// or Together stages, preventing Menu War declarations from leaking into Together stages where F9 hides diplomacy).
inline bool can_change_relations(bool any_rivals, Stage cur_stage, bool cur_stage_is_rivals)
{
    return any_rivals && valid_stage(cur_stage) && cur_stage_is_rivals;
}

inline int32_t stage_influence_buy_price(Stage st, int32_t base_price)
{
    if (base_price <= 0)
        return 0;
    int64_t mult = 1;
    if (st == Stage::Civ)
        mult = 10;
    else if (st == Stage::Space)
        mult = 1000;
    int64_t res = (int64_t)base_price * mult;
    if (res > 99999999LL)
        res = 99999999LL;
    return (int32_t)res;
}

// GD-42 (BUG-1817): Winner Draft payout scale (delivered in the NEXT stage) and per-stage total raw caps:
// - Cell draft -> Creature DNA (1x, <= 300 DNA)
// - Creature draft -> Tribe Food (1x, <= 150 Food)
// - Tribe draft -> Civ Sporebucks (10x, <= $4,000 -> raw <= 400)
// - Civ draft -> Space Sporebucks (100x, <= $40,000 -> raw <= 400)
inline int32_t draft_payout_scale(Stage draft_stage)
{
    if (draft_stage == Stage::Tribe)
        return 10;
    if (draft_stage == Stage::Civ)
        return 100;
    return 1;
}

inline int32_t draft_raw_payout_cap(Stage draft_stage)
{
    switch (draft_stage) {
    case Stage::Cell: return 300;
    case Stage::Creature: return 150;
    case Stage::Tribe: return 400;
    case Stage::Civ: return 400;
    default: return 400;
    }
}

inline int32_t draft_display_payout(Stage draft_stage, int32_t raw_payout)
{
    if (raw_payout <= 0)
        return 0;
    int64_t v = (int64_t)raw_payout * (int64_t)draft_payout_scale(draft_stage);
    if (v > 99999999LL)
        v = 99999999LL;
    return (int32_t)v;
}

// BUG-1579: Decide how opening a world store affects the active Rivals config so a lobby Rivals preset
// never contaminates an existing Together save while remaining sticky for new worlds.
enum class WorldOpenAction : uint8_t {
    LoadStored = 0,
    SuppressTogetherSave = 1,
    ApplyLobbyConfig = 2,
};

inline WorldOpenAction classify_world_open(bool has_rivals_record, size_t existing_records,
                                           size_t existing_players, int64_t saved_ts)
{
    if (has_rivals_record)
        return WorldOpenAction::LoadStored;
    if (existing_records > 0 || existing_players > 0 || saved_ts != 0)
        return WorldOpenAction::SuppressTogetherSave;
    return WorldOpenAction::ApplyLobbyConfig;
}

// Determine whether Space is explicitly configured as Together (via an explicit Host preset/stage
// toggle or a persisted rivals.state record for the open world), rather than the untouched default
// AllTogether config, so legacy space.rivals saves resume cleanly on reload without being wiped.
inline bool is_space_explicitly_together(bool rivals_core_enabled, bool space_is_rivals,
                                         bool explicit_together, bool has_persisted_rivals_record)
{
    return rivals_core_enabled && !space_is_rivals && (explicit_together || has_persisted_rivals_record);
}

// Whether rivals::sync_space_rivalry() should push Space mode/relations into legacy space_rivalry.cpp:
// push when unified Space Rivals is active or Space was explicitly set to Together, but skip untouched
// default AllTogether so legacy space.rivals sessions are not wiped on player join or stage return.
inline bool should_sync_space_rivalry(bool rivals_core_enabled, bool space_is_rivals,
                                      bool explicit_together, bool has_persisted_rivals_record)
{
    return rivals_core_enabled &&
           (space_is_rivals ||
            is_space_explicitly_together(rivals_core_enabled, space_is_rivals, explicit_together,
                                         has_persisted_rivals_record));
}

// GD-67 (BUG-1817): Decide how import_handoff_blob() and disk_load_if_opened() handle a Guest
// handoff sidecar (sporecoop_rivals.txt) across Continue, Galaxy Menu load, and direct-host.
enum class HandoffImportAction : uint8_t {
    None = 0,
    DeferUntilStoreOpen = 1,
    ApplyNow = 2,
    DiscardExistingRecord = 3,
};

inline HandoffImportAction classify_handoff_import(bool store_open, bool has_valid_rec, bool has_pending_handoff)
{
    if (!has_pending_handoff)
        return HandoffImportAction::None;
    if (!store_open)
        return HandoffImportAction::DeferUntilStoreOpen;
    if (has_valid_rec)
        return HandoffImportAction::DiscardExistingRecord;
    return HandoffImportAction::ApplyNow;
}

// GD-67 / BUG-1817: Apply persisted/handoff state to Host's live slots when transitioning
// from offline/non-host on an already-open store (where disk_load_if_opened already latched g_store_serial).
inline bool should_apply_persisted_on_host_start(bool now_host, bool was_host, uint32_t store_serial,
                                                 uint32_t tracked_store_serial, bool together_suppressed,
                                                 bool host_persisted_applied = false)
{
    return now_host && !was_host && !host_persisted_applied && store_serial != 0 &&
           store_serial == tracked_store_serial && !together_suppressed;
}

inline Stage stage_from_mode(uint32_t mode)
{
    switch (mode) {
    case kModeCell: return Stage::Cell;
    case kModeCreature: return Stage::Creature;
    case kModeTribe: return Stage::Tribe;
    case kModeCiv: return Stage::Civ;
    case kModeSpace: return Stage::Space;
    default: return Stage::None;
    }
}

inline Stage next_stage(Stage s)
{
    switch (s) {
    case Stage::Cell: return Stage::Creature;
    case Stage::Creature: return Stage::Tribe;
    case Stage::Tribe: return Stage::Civ;
    case Stage::Civ: return Stage::Space;
    default: return Stage::None;
    }
}

// BUG-1692: Rivals fog-of-war helpers (arrows/minimap/RTS cursor/HP/economy visible only for self or allies).
inline bool should_show_partner_locator(bool rivals_active, Relation rel)
{
    return !rivals_active || rel == Relation::Ally;
}

inline bool should_show_rival_stats(bool rivals_active, uint8_t viewer, uint8_t target, Relation rel)
{
    return !rivals_active || viewer == target || rel == Relation::Ally;
}

// BUG-1797 (DESIGN-02): once a session/world has started, lock active and past stages in Rivals config
// while allowing future stages to remain configurable for upcoming transitions.
inline bool stage_locked_mid_session(Stage target, Stage cur_stage, bool session_started)
{
    if (!valid_stage(target))
        return true;
    if (!session_started)
        return false;
    if (!valid_stage(cur_stage))
        return true;
    return (uint8_t)target <= (uint8_t)cur_stage;
}

// BUG-1798 (DESIGN-07): Privacy filter for Influence event notices.
// Buy, Protect, and SmoothOver are private to the actor; TurnAgainst notifies only the actor and targeted rival.
inline bool should_receive_influence_event(InfluenceAction action, uint8_t actor, uint8_t rival_id, uint8_t recipient)
{
    if (!valid_player(recipient) || !valid_player(actor))
        return false;
    if (recipient == actor)
        return true;
    if (action == InfluenceAction::TurnAgainst && valid_player(rival_id) && recipient == rival_id)
        return true;
    return false;
}

// BUG-1798 (DESIGN-07): Only the owner or an allied peer may see exact NPC protection countdown seconds.
inline bool should_show_protection_timer(uint8_t viewer, uint8_t owner, Relation rel)
{
    return viewer == owner || rel == Relation::Ally;
}

// BUG-1798 / CIV-12: Mask rival secondary resource (Civ/Space $wealth, Tribe food, Cell/Creature DNA)
// for non-allied peers on the wire and in the Rivals scoreboard.
inline float mask_rival_progress_secondary(bool rivals_active, uint8_t viewer, uint8_t target, Relation rel,
                                           float secondary)
{
    return should_show_rival_stats(rivals_active, viewer, target, rel) ? secondary : 0.0f;
}

inline const char* stage_name(Stage s, bool ru = false)
{
    switch (s) {
    case Stage::Cell: return ru ? "Клетка" : "Cell";
    case Stage::Creature: return ru ? "Существо" : "Creature";
    case Stage::Tribe: return ru ? "Племя" : "Tribe";
    case Stage::Civ: return ru ? "Цивилизация" : "Civilization";
    case Stage::Space: return ru ? "Космос" : "Space";
    default: return ru ? "Нет" : "None";
    }
}

inline Stage parse_stage(const std::string& s)
{
    std::string lo;
    lo.reserve(s.size());
    for (char c : s)
        lo.push_back((char)(c >= 'A' && c <= 'Z' ? c + 32 : c));
    if (lo == "cell" || lo == "0")
        return Stage::Cell;
    if (lo == "creature" || lo == "1")
        return Stage::Creature;
    if (lo == "tribe" || lo == "2")
        return Stage::Tribe;
    if (lo == "civ" || lo == "civilization" || lo == "3")
        return Stage::Civ;
    if (lo == "space" || lo == "4")
        return Stage::Space;
    return Stage::None;
}

inline const char* mode_name(StageMode m, bool ru = false)
{
    if (m == StageMode::Rivals)
        return ru ? "Соперники" : "Rivals";
    return ru ? "Вместе" : "Together";
}

inline const char* preset_name(Preset p, bool ru = false)
{
    switch (p) {
    case Preset::AllTogether: return ru ? "Все вместе" : "All together";
    case Preset::AllRivals: return ru ? "Все соперники" : "All rivals";
    default: return ru ? "Свой" : "Custom";
    }
}

inline const char* distance_name(BaseDistance d, bool ru = false)
{
    switch (d) {
    case BaseDistance::Near: return ru ? "Близко" : "Near";
    case BaseDistance::Far: return ru ? "Далеко" : "Far";
    default: return ru ? "Средне" : "Middle";
    }
}

inline const char* relation_name(Relation r, bool ru = false)
{
    switch (r) {
    case Relation::Ally: return ru ? "Союз" : "Ally";
    case Relation::War: return ru ? "Война" : "War";
    default: return ru ? "Нейтралитет" : "Neutral";
    }
}

inline int pair_index(uint8_t a, uint8_t b)
{
    if (a >= kMaxPlayers || b >= kMaxPlayers || a == b)
        return -1;
    if (a > b)
        std::swap(a, b);
    // (0,1)->0, (0,2)->1, (0,3)->2, (1,2)->3, (1,3)->4, (2,3)->5
    static constexpr int kIdx[4][4] = {
        {-1, 0, 1, 2},
        {0, -1, 3, 4},
        {1, 3, -1, 5},
        {2, 4, 5, -1},
    };
    return kIdx[a][b];
}

inline std::pair<uint8_t, uint8_t> pair_from_index(int idx)
{
    static constexpr std::pair<uint8_t, uint8_t> kPairs[kRelPairs] = {
        {0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3},
    };
    return (idx >= 0 && idx < kRelPairs) ? kPairs[idx] : std::pair<uint8_t, uint8_t>{0, 0};
}

// ---------------- 11.2 Stage Modes & Lobby Config ----------------
struct Config {
    StageMode stages[kStages] = {
        StageMode::Together, StageMode::Together, StageMode::Together, StageMode::Together, StageMode::Together,
    };
    uint16_t catchup_secs = kDefaultCatchupSecs;
    uint8_t draft_picks = kDefaultDraftPicks;
    BaseDistance base_distance = BaseDistance::Middle;

    void clamp()
    {
        for (int i = 0; i < kStages; i++)
            if ((uint8_t)stages[i] > 1)
                stages[i] = StageMode::Together;
        if (catchup_secs < kMinCatchupSecs)
            catchup_secs = kMinCatchupSecs;
        if (catchup_secs > kMaxCatchupSecs)
            catchup_secs = kMaxCatchupSecs;
        if (draft_picks > kMaxDraftPicks)
            draft_picks = kMaxDraftPicks;
        if ((uint8_t)base_distance > 2)
            base_distance = BaseDistance::Middle;
    }

    Preset preset() const
    {
        int r = 0;
        for (int i = 0; i < kStages; i++)
            r += (stages[i] == StageMode::Rivals);
        if (r == 0)
            return Preset::AllTogether;
        if (r == kStages)
            return Preset::AllRivals;
        return Preset::Custom;
    }

    void apply_preset(Preset p)
    {
        if (p == Preset::AllTogether) {
            for (int i = 0; i < kStages; i++)
                stages[i] = StageMode::Together;
        } else if (p == Preset::AllRivals) {
            for (int i = 0; i < kStages; i++)
                stages[i] = StageMode::Rivals;
        }
    }

    bool set_stage_mode(Stage s, StageMode m)
    {
        if (!valid_stage(s))
            return false;
        stages[(uint8_t)s] = m;
        return true;
    }

    StageMode stage_mode(Stage s) const { return valid_stage(s) ? stages[(uint8_t)s] : StageMode::Together; }
    bool stage_is_rivals(Stage s) const { return stage_mode(s) == StageMode::Rivals; }
    bool any_rivals() const { return preset() != Preset::AllTogether; }

    bool operator==(const Config& o) const
    {
        for (int i = 0; i < kStages; i++)
            if (stages[i] != o.stages[i])
                return false;
        return catchup_secs == o.catchup_secs && draft_picks == o.draft_picks && base_distance == o.base_distance;
    }
    bool operator!=(const Config& o) const { return !(*this == o); }
};

// ---------------- 11.4 Symmetric 4x4 Player Relations ----------------
struct Proposal {
    uint8_t from = 0;
    uint8_t to = 0;
    ProposalKind kind = ProposalKind::Ally;
    bool operator==(const Proposal& o) const { return from == o.from && to == o.to && kind == o.kind; }
};

struct BreakNotice {
    uint8_t a = 0; // a < b
    uint8_t b = 0;
    uint8_t initiator = 0;
    double expires_at = 0;
    double remaining_secs = 0;
};

struct Relations {
    Relation matrix[kMaxPlayers][kMaxPlayers] = {};
    std::vector<Proposal> proposals;
    std::vector<BreakNotice> break_notices;
    double break_delay_secs = kDefaultBreakNoticeSecs;
    double ally_break_grace_secs = kDefaultAllyBreakGraceSecs; // BUG-1579: 2.5 s debounce after forming alliance
    double peace_truce_secs = kDefaultPeaceTruceSecs;          // GD-35: 60 s post-peace truce
    double decline_cooldown_secs = kDefaultDeclineCooldownSecs; // GD-35: 30 s per-target decline cooldown
    double allied_since[kMaxPlayers][kMaxPlayers] = {};
    bool has_allied_since[kMaxPlayers][kMaxPlayers] = {};
    double peace_truce_until[kMaxPlayers][kMaxPlayers] = {};
    double decline_cd_until[kMaxPlayers][kMaxPlayers] = {}; // [proposer][target]

    void reset()
    {
        for (int i = 0; i < kMaxPlayers; i++)
            for (int j = 0; j < kMaxPlayers; j++) {
                matrix[i][j] = Relation::Neutral;
                allied_since[i][j] = 0.0;
                has_allied_since[i][j] = false;
                peace_truce_until[i][j] = 0.0;
                decline_cd_until[i][j] = 0.0;
            }
        proposals.clear();
        break_notices.clear();
    }

    // CORE-03: clear all pair relations, proposals, and break notices referencing a departed slot.
    void clear_player(uint8_t id)
    {
        if (!valid_player(id))
            return;
        for (int j = 0; j < kMaxPlayers; j++) {
            matrix[id][j] = Relation::Neutral;
            matrix[j][id] = Relation::Neutral;
            allied_since[id][j] = 0.0;
            allied_since[j][id] = 0.0;
            has_allied_since[id][j] = false;
            has_allied_since[j][id] = false;
            peace_truce_until[id][j] = 0.0;
            peace_truce_until[j][id] = 0.0;
            decline_cd_until[id][j] = 0.0;
            decline_cd_until[j][id] = 0.0;
        }
        proposals.erase(std::remove_if(proposals.begin(), proposals.end(),
                                       [id](const Proposal& p) { return p.from == id || p.to == id; }),
                        proposals.end());
        break_notices.erase(
            std::remove_if(break_notices.begin(), break_notices.end(),
                           [id](const BreakNotice& n) { return n.a == id || n.b == id || n.initiator == id; }),
            break_notices.end());
    }

    Relation get(uint8_t a, uint8_t b) const
    {
        if (!valid_player(a) || !valid_player(b) || a == b)
            return Relation::Neutral;
        return matrix[a][b];
    }

    // GD-35 (BUG-1817): Allied intel (locator arrows, minimap, economy/HP visibility) ends immediately
    // once a BreakAlly notice is pending so a betrayer cannot track an ally during the 60 s countdown.
    bool effective_allied_intel(uint8_t a, uint8_t b) const
    {
        return get(a, b) == Relation::Ally && find_break_notice(a, b) == nullptr;
    }

    void drop_proposals(uint8_t a, uint8_t b)
    {
        proposals.erase(std::remove_if(proposals.begin(), proposals.end(),
                                       [a, b](const Proposal& p) {
                                           return (p.from == a && p.to == b) || (p.from == b && p.to == a);
                                       }),
                        proposals.end());
    }

    void drop_break_notice(uint8_t a, uint8_t b)
    {
        if (a > b)
            std::swap(a, b);
        break_notices.erase(
            std::remove_if(break_notices.begin(), break_notices.end(),
                           [a, b](const BreakNotice& n) { return n.a == a && n.b == b; }),
            break_notices.end());
    }

    bool set(uint8_t a, uint8_t b, Relation r)
    {
        if (!valid_player(a) || !valid_player(b) || a == b)
            return false;
        if ((uint8_t)r > 2)
            r = Relation::Neutral;
        matrix[a][b] = r;
        matrix[b][a] = r;
        if (r != Relation::Ally) {
            has_allied_since[a][b] = false;
            has_allied_since[b][a] = false;
        }
        drop_proposals(a, b);
        drop_break_notice(a, b);
        return true;
    }

    bool has_proposal(uint8_t from, uint8_t to, ProposalKind kind) const
    {
        for (const auto& p : proposals)
            if (p.from == from && p.to == to && p.kind == kind)
                return true;
        return false;
    }

    const BreakNotice* find_break_notice(uint8_t a, uint8_t b) const
    {
        if (a > b)
            std::swap(a, b);
        for (const auto& n : break_notices)
            if (n.a == a && n.b == b)
                return &n;
        return nullptr;
    }

    // Returns "" on success, or an error string describing why the action was rejected.
    std::string apply_action(uint8_t actor, uint8_t target, RelAction action, double now, std::string* event_out = nullptr)
    {
        if (!valid_player(actor) || !valid_player(target) || actor == target)
            return "invalid player";
        Relation cur = get(actor, target);
        auto set_ev = [&](const std::string& e) {
            if (event_out)
                *event_out = e;
        };
        switch (action) {
        case RelAction::ProposeAlly:
            // GD-35 (BUG-1817): initiator may cancel their own pending alliance break before it expires.
            if (cur == Relation::Ally) {
                if (const BreakNotice* bn = find_break_notice(actor, target); bn && bn->initiator == actor) {
                    drop_break_notice(actor, target);
                    set_ev("break_cancelled");
                    return "";
                }
                return "can only propose alliance when neutral";
            }
            if (cur != Relation::Neutral)
                return "can only propose alliance when neutral";
            if (has_proposal(target, actor, ProposalKind::Ally)) {
                set(actor, target, Relation::Ally);
                allied_since[actor][target] = allied_since[target][actor] = now;
                has_allied_since[actor][target] = has_allied_since[target][actor] = true;
                set_ev("allied");
                return "";
            }
            if (has_proposal(actor, target, ProposalKind::Ally))
                return "alliance proposal already pending";
            if (decline_cooldown_secs > 0.0 && now < decline_cd_until[actor][target])
                return "proposal recently declined; wait before asking again";
            if ((int)proposals.size() < kMaxProposals)
                proposals.push_back({actor, target, ProposalKind::Ally});
            set_ev("proposed_ally");
            return "";
        case RelAction::AcceptAlly:
            if (cur != Relation::Neutral)
                return "not neutral";
            if (!has_proposal(target, actor, ProposalKind::Ally))
                return "no alliance proposal";
            set(actor, target, Relation::Ally);
            allied_since[actor][target] = allied_since[target][actor] = now;
            has_allied_since[actor][target] = has_allied_since[target][actor] = true;
            set_ev("allied");
            return "";
        case RelAction::DeclineAlly:
            if (!has_proposal(target, actor, ProposalKind::Ally))
                return "no alliance proposal";
            proposals.erase(std::remove_if(proposals.begin(), proposals.end(),
                                           [actor, target](const Proposal& p) {
                                               return p.from == target && p.to == actor && p.kind == ProposalKind::Ally;
                                           }),
                            proposals.end());
            if (decline_cooldown_secs > 0.0)
                decline_cd_until[target][actor] = now + decline_cooldown_secs;
            set_ev("declined_ally");
            return "";
        case RelAction::DeclareWar:
            if (cur == Relation::War)
                return "already at war";
            if (cur == Relation::Ally) {
                // GD-35 (BUG-1817): betrayed victim may waive the 60 s break notice and escalate to War in self-defense.
                if (const BreakNotice* bn = find_break_notice(actor, target); bn && bn->initiator != actor) {
                    set(actor, target, Relation::War);
                    set_ev("war");
                    return "";
                }
                return "allied: must break alliance first (60 s notice)";
            }
            if (peace_truce_secs > 0.0 && now < peace_truce_until[actor][target])
                return "peace truce active (60 s); cannot declare war yet";
            set(actor, target, Relation::War);
            set_ev("war");
            return "";
        case RelAction::BreakAlly: {
            if (cur != Relation::Ally)
                return "not allied";
            // BUG-1579: 2.5 s grace window after forming an alliance so double-clicking Accept Ally
            // (which flips into the Break Ally button in place) cannot accidentally break the alliance.
            if (ally_break_grace_secs > 0.0 && has_allied_since[actor][target]) {
                double elapsed = now - allied_since[actor][target];
                if (elapsed >= 0.0 && elapsed < ally_break_grace_secs)
                    return "Alliance just formed, wait a moment";
            }
            uint8_t lo = actor < target ? actor : target;
            uint8_t hi = actor < target ? target : actor;
            if (find_break_notice(lo, hi))
                return "alliance break already pending";
            double delay = break_delay_secs > 0.0 ? break_delay_secs : 0.0;
            if (delay <= 0.0) {
                set(actor, target, Relation::War);
                set_ev("war");
                return "";
            }
            if ((int)break_notices.size() < kMaxBreakNotices)
                break_notices.push_back({lo, hi, actor, now + delay, delay});
            set_ev("break_pending");
            return "";
        }
        case RelAction::ProposePeace:
            if (cur != Relation::War)
                return "not at war";
            if (has_proposal(target, actor, ProposalKind::Peace)) {
                set(actor, target, Relation::Neutral);
                if (peace_truce_secs > 0.0)
                    peace_truce_until[actor][target] = peace_truce_until[target][actor] = now + peace_truce_secs;
                set_ev("peace");
                return "";
            }
            if (has_proposal(actor, target, ProposalKind::Peace))
                return "peace proposal already pending";
            if (decline_cooldown_secs > 0.0 && now < decline_cd_until[actor][target])
                return "proposal recently declined; wait before asking again";
            if ((int)proposals.size() < kMaxProposals)
                proposals.push_back({actor, target, ProposalKind::Peace});
            set_ev("proposed_peace");
            return "";
        case RelAction::AcceptPeace:
            if (cur != Relation::War)
                return "not at war";
            if (!has_proposal(target, actor, ProposalKind::Peace))
                return "no peace proposal";
            set(actor, target, Relation::Neutral);
            if (peace_truce_secs > 0.0)
                peace_truce_until[actor][target] = peace_truce_until[target][actor] = now + peace_truce_secs;
            set_ev("peace");
            return "";
        case RelAction::DeclinePeace:
            if (!has_proposal(target, actor, ProposalKind::Peace))
                return "no peace proposal";
            proposals.erase(std::remove_if(proposals.begin(), proposals.end(),
                                           [actor, target](const Proposal& p) {
                                               return p.from == target && p.to == actor && p.kind == ProposalKind::Peace;
                                           }),
                            proposals.end());
            if (decline_cooldown_secs > 0.0)
                decline_cd_until[target][actor] = now + decline_cooldown_secs;
            set_ev("declined_peace");
            return "";
        }
        return "unknown relation action";
    }

    // Updates remaining countdowns and transitions expired alliance breaks to War.
    std::vector<BreakNotice> tick(double now)
    {
        std::vector<BreakNotice> expired;
        std::vector<BreakNotice> kept;
        for (auto n : break_notices) {
            if (get(n.a, n.b) != Relation::Ally)
                continue;
            double rem = n.expires_at - now;
            if (rem <= 0.0) {
                n.remaining_secs = 0.0;
                expired.push_back(n);
            } else {
                n.remaining_secs = rem;
                kept.push_back(n);
            }
        }
        break_notices = std::move(kept);
        for (const auto& n : expired) {
            matrix[n.a][n.b] = Relation::War;
            matrix[n.b][n.a] = Relation::War;
            drop_proposals(n.a, n.b);
        }
        return expired;
    }
};

// ---------------- 11.4 Influence Ledger & NPC Protection ----------------
struct Protection {
    uint8_t owner = 0;
    uint32_t npc_id = 0;
    double expires_at = 0;
    double remaining_secs = 0;
};

struct Influence {
    int32_t balance[kMaxPlayers] = {};
    uint16_t buys[kMaxPlayers] = {};
    std::vector<Protection> protections;
    double protect_duration_secs = kDefaultProtectSecs;
    double npc_action_cooldown_secs = kDefaultNpcActionCooldownSecs; // GD-41: 60 s per-(actor, action, npc) cooldown
    std::map<std::tuple<uint8_t, uint8_t, uint32_t>, double> npc_action_cd_until;

    void reset_all()
    {
        for (int i = 0; i < kMaxPlayers; i++) {
            balance[i] = 0;
            buys[i] = 0;
        }
        protections.clear();
        npc_action_cd_until.clear();
    }

    void reset_stage()
    {
        for (int i = 0; i < kMaxPlayers; i++) {
            // GD-41 (BUG-1817): cap carried-over Influence across stage transitions to prevent snowballing.
            if (balance[i] > kMaxInfluenceCarryover)
                balance[i] = kMaxInfluenceCarryover;
            buys[i] = 0;
        }
        protections.clear();
        npc_action_cd_until.clear();
    }

    // CORE-03: clear balance, buy counter, and NPC protections for a departed slot.
    void clear_player(uint8_t id)
    {
        if (!valid_player(id))
            return;
        balance[id] = 0;
        buys[id] = 0;
        protections.erase(std::remove_if(protections.begin(), protections.end(),
                                         [id](const Protection& p) { return p.owner == id; }),
                          protections.end());
        for (auto it = npc_action_cd_until.begin(); it != npc_action_cd_until.end();) {
            if (std::get<0>(it->first) == id)
                it = npc_action_cd_until.erase(it);
            else
                ++it;
        }
    }

    bool npc_action_on_cooldown(uint8_t actor, InfluenceAction action, uint32_t npc_id, double now,
                                double* rem_out = nullptr) const
    {
        if (rem_out)
            *rem_out = 0.0;
        if (npc_action_cooldown_secs <= 0.0)
            return false;
        auto it = npc_action_cd_until.find({actor, (uint8_t)action, npc_id});
        if (it == npc_action_cd_until.end() || now >= it->second)
            return false;
        if (rem_out)
            *rem_out = it->second - now;
        return true;
    }

    void mark_npc_action_cooldown(uint8_t actor, InfluenceAction action, uint32_t npc_id, double now)
    {
        if (npc_action_cooldown_secs > 0.0)
            npc_action_cd_until[{actor, (uint8_t)action, npc_id}] = now + npc_action_cooldown_secs;
    }

    void clear_npc_action_cooldown(uint8_t actor, InfluenceAction action, uint32_t npc_id)
    {
        npc_action_cd_until.erase({actor, (uint8_t)action, npc_id});
    }

    int32_t buy_cost(uint8_t player, int32_t base = kDefaultInfluenceBuyBase) const
    {
        if (!valid_player(player) || base <= 0)
            return 0;
        int64_t cost = (int64_t)base * (1 + (int64_t)buys[player]);
        if (cost > 1000000000LL)
            cost = 1000000000LL;
        return (int32_t)cost;
    }

    bool earn(uint8_t player, int32_t amount)
    {
        if (!valid_player(player) || amount <= 0)
            return false;
        int64_t sum = (int64_t)balance[player] + amount;
        balance[player] = sum > 1000000000LL ? 1000000000 : (int32_t)sum;
        return true;
    }

    bool buy(uint8_t player, int32_t& resource_cost_out, int32_t base = kDefaultInfluenceBuyBase,
             int32_t gain = kInfluenceBuyGain)
    {
        if (!valid_player(player) || base <= 0 || gain <= 0)
            return false;
        resource_cost_out = buy_cost(player, base);
        if (buys[player] < 65000)
            buys[player]++;
        earn(player, gain);
        return true;
    }

    bool is_protected(uint8_t owner, uint32_t npc_id, double now) const
    {
        if (!valid_player(owner))
            return false;
        for (const auto& p : protections)
            if (p.owner == owner && p.npc_id == npc_id && p.expires_at > now)
                return true;
        return false;
    }

    std::string spend_turn_against(uint8_t actor, uint32_t npc_id, uint8_t rival_id, double now,
                                   int32_t cost = kCostTurnAgainst)
    {
        if (!valid_player(actor) || !valid_player(rival_id) || actor == rival_id)
            return "invalid player";
        if (is_protected(rival_id, npc_id, now))
            return "rival bond is protected";
        if (npc_action_on_cooldown(actor, InfluenceAction::TurnAgainst, npc_id, now))
            return "npc action on cooldown (60 s)";
        if (balance[actor] < cost)
            return "not enough influence";
        balance[actor] -= cost;
        mark_npc_action_cooldown(actor, InfluenceAction::TurnAgainst, npc_id, now);
        return "";
    }

    std::string can_spend_protect(uint8_t actor, int32_t cost = kCostProtect) const
    {
        if (!valid_player(actor))
            return "invalid player";
        if (balance[actor] < cost)
            return "not enough influence";
        return "";
    }

    std::string spend_protect(uint8_t actor, uint32_t npc_id, double now, int32_t cost = kCostProtect)
    {
        std::string err = can_spend_protect(actor, cost);
        if (!err.empty())
            return err;
        balance[actor] -= cost;
        double dur = protect_duration_secs > 0.0 ? protect_duration_secs : kDefaultProtectSecs;
        for (auto& p : protections) {
            if (p.owner == actor && p.npc_id == npc_id) {
                p.expires_at = now + dur;
                p.remaining_secs = dur;
                return "";
            }
        }
        if ((int)protections.size() >= kMaxProtections)
            protections.erase(protections.begin());
        protections.push_back({actor, npc_id, now + dur, dur});
        return "";
    }

    template <typename ValidateFn>
    std::string try_spend_protect(uint8_t actor, uint32_t npc_id, double now, ValidateFn&& validate,
                                  int32_t cost = kCostProtect)
    {
        std::string err = can_spend_protect(actor, cost);
        if (!err.empty())
            return err;
        if (!validate())
            return "npc rejected protect";
        return spend_protect(actor, npc_id, now, cost);
    }

    std::string spend_smooth_over(uint8_t actor, uint32_t npc_id, double now, int32_t cost = kCostSmoothOver)
    {
        if (!valid_player(actor))
            return "invalid player";
        if (npc_action_on_cooldown(actor, InfluenceAction::SmoothOver, npc_id, now))
            return "npc action on cooldown (60 s)";
        if (balance[actor] < cost)
            return "not enough influence";
        balance[actor] -= cost;
        mark_npc_action_cooldown(actor, InfluenceAction::SmoothOver, npc_id, now);
        return "";
    }

    bool tick(double now)
    {
        bool pruned = false;
        std::vector<Protection> kept;
        for (auto p : protections) {
            double rem = p.expires_at - now;
            if (rem <= 0.0) {
                pruned = true;
            } else {
                p.remaining_secs = rem;
                kept.push_back(p);
            }
        }
        protections = std::move(kept);
        return pruned;
    }
};

// ---------------- 11.5 Stage Race & Catch-up Timer ----------------
struct PlayerProgress {
    uint8_t player_id = 0;
    bool present = false;
    uint8_t finish_rank = 0; // 0 = unfinished, 1..4 = finish placement
    float primary = 0.0f;    // Cell: bar 0..1; Creature: brain 0..5; Tribe: subjugated; Civ: cities; Space: colonies
    float secondary = 0.0f;  // Cell/Creature: DNA; Tribe: food; Civ/Space: money
    uint16_t stat_a = 0;     // Creature: allies; Tribe: members; Civ: vehicles; Space: stars
    uint16_t stat_b = 0;     // Creature: extinct; Tribe: tribes; Civ: allies; Space: allies
    float extra = 0.0f;      // Space: dist to core; or target count
};

struct Race {
    Stage stage = Stage::None;
    PlayerProgress players[kMaxPlayers] = {};
    uint8_t winner = 255;
    uint8_t finished_count = 0;
    bool rank1_claimed = false; // BUG-1694: once #1 is claimed in a race, never recycle #1 even if #1 leaves
    bool catchup_active = false;
    bool stage_finished = false;
    double catchup_ends_at = 0;
    double catchup_remaining_secs = 0;

    void reset(Stage s = Stage::None)
    {
        stage = s;
        for (int i = 0; i < kMaxPlayers; i++) {
            players[i] = PlayerProgress{};
            players[i].player_id = (uint8_t)i;
        }
        winner = 255;
        finished_count = 0;
        rank1_claimed = false;
        catchup_active = false;
        stage_finished = false;
        catchup_ends_at = 0;
        catchup_remaining_secs = 0;
    }

    void set_progress(uint8_t id, const PlayerProgress& p)
    {
        if (!valid_player(id))
            return;
        uint8_t keep_rank = players[id].finish_rank;
        players[id] = p;
        players[id].player_id = id;
        players[id].present = true;
        players[id].finish_rank = keep_rank;
    }

    int present_count() const
    {
        int n = 0;
        for (int i = 0; i < kMaxPlayers; i++)
            if (players[i].present)
                n++;
        return n;
    }

    int present_finished_count() const
    {
        int n = 0;
        for (int i = 0; i < kMaxPlayers; i++)
            if (players[i].present && players[i].finish_rank > 0)
                n++;
        return n;
    }

    // Best currently present finished player (lowest finish_rank > 0), or 255 if none.
    uint8_t best_present_finisher() const
    {
        uint8_t best_id = 255;
        uint8_t best_rank = 255;
        for (int i = 0; i < kMaxPlayers; i++) {
            if (players[i].present && players[i].finish_rank > 0 && players[i].finish_rank < best_rank) {
                best_rank = players[i].finish_rank;
                best_id = (uint8_t)i;
            }
        }
        return best_id;
    }

    // Re-evaluates whether all remaining active players have finished.
    // Returns true if this call ended an active catch-up timer.
    bool check_all_finished(int active_players)
    {
        int target = std::max(active_players, present_count());
        if (target <= 0)
            return false;
        if (present_finished_count() >= target) {
            bool was_catchup = catchup_active;
            catchup_active = false;
            catchup_remaining_secs = 0.0;
            stage_finished = true;
            if (!valid_player(winner) || !players[winner].present || players[winner].finish_rank == 0)
                winner = best_present_finisher();
            return was_catchup;
        }
        return false;
    }

    // Updates presence when a player disconnects; returns true if catch-up ended immediately.
    bool on_player_leave(uint8_t id, int remaining_active_players)
    {
        if (valid_player(id))
            players[id].present = false;
        if (!catchup_active)
            return false;
        return check_all_finished(remaining_active_players);
    }

    // CORE-03 / BUG-1798 (DESIGN-11) / BUG-2193: clear a departed slot's progress/rank so a newcomer reusing that
    // slot never inherits them; when any finisher departs, compact remaining finishers into dense 1..N ranks in
    // finish order so rank 1 ownership stays coherent even after earlier gaps, or reset rank1_claimed = false when
    // no finished players remain so the next winner is never demoted to #2.
    void clear_player(uint8_t id)
    {
        if (!valid_player(id))
            return;
        const uint8_t cleared_rank = players[id].finish_rank;
        players[id] = PlayerProgress{};
        players[id].player_id = id;
        uint8_t order[kMaxPlayers] = {};
        uint8_t count = 0;
        for (int i = 0; i < kMaxPlayers; i++) {
            if (players[i].finish_rank > 0)
                order[count++] = (uint8_t)i;
        }
        std::sort(order, order + count, [&](uint8_t a, uint8_t b) {
            if (players[a].finish_rank != players[b].finish_rank)
                return players[a].finish_rank < players[b].finish_rank;
            return a < b;
        });
        if (cleared_rank > 0) {
            for (uint8_t i = 0; i < count; i++)
                players[order[i]].finish_rank = (uint8_t)(i + 1);
        }
        finished_count = count;
        bool has_rank1 = false;
        for (uint8_t i = 0; i < count; i++) {
            if (players[order[i]].finish_rank == 1)
                has_rank1 = true;
        }
        rank1_claimed = has_rank1;
        if (count == 0) {
            winner = 255;
            rank1_claimed = false;
            catchup_active = false;
            catchup_ends_at = 0.0;
            catchup_remaining_secs = 0.0;
            stage_finished = false;
        } else if (cleared_rank > 0 || winner == id || !valid_player(winner) ||
                   players[winner].finish_rank == 0) {
            winner = order[0];
        }
    }

    // Returns assigned rank (1..4), or 0 if invalid. Never assigns a duplicate rank or recycles #1 (BUG-1694).
    uint8_t report_complete(uint8_t id, int active_players, double catchup_secs, double now)
    {
        if (!valid_player(id))
            return 0;
        players[id].player_id = id;
        players[id].present = true;
        if (players[id].finish_rank > 0)
            return players[id].finish_rank;
        uint8_t start_rank = rank1_claimed ? 2 : 1;
        uint8_t rank = 0;
        for (uint8_t cand = start_rank; cand <= kMaxPlayers; cand++) {
            bool used = false;
            for (int i = 0; i < kMaxPlayers; i++) {
                if (players[i].finish_rank == cand) {
                    used = true;
                    break;
                }
            }
            if (!used) {
                rank = cand;
                break;
            }
        }
        if (rank == 0)
            return 0;
        players[id].finish_rank = rank;
        uint8_t count = 0;
        for (int i = 0; i < kMaxPlayers; i++)
            if (players[i].finish_rank > 0)
                count++;
        finished_count = count;
        if (rank == 1)
            rank1_claimed = true;
        if (rank == 1 || winner == 255) {
            winner = id;
            double dur = catchup_secs > 0.0 ? catchup_secs : 0.0;
            int target = std::max(active_players, present_count());
            if (target <= 1 || dur <= 0.0) {
                catchup_active = false;
                catchup_remaining_secs = 0;
                stage_finished = true;
            } else {
                catchup_active = true;
                catchup_ends_at = now + dur;
                catchup_remaining_secs = dur;
                stage_finished = false;
            }
        }
        check_all_finished(active_players);
        return rank;
    }

    // Returns true on the tick the catch-up timer expires.
    bool tick(double now)
    {
        if (!catchup_active)
            return false;
        double rem = catchup_ends_at - now;
        if (rem <= 0.0) {
            catchup_active = false;
            catchup_remaining_secs = 0.0;
            stage_finished = true;
            if (!valid_player(winner) || !players[winner].present || players[winner].finish_rank == 0)
                winner = best_present_finisher();
            return true;
        }
        catchup_remaining_secs = rem;
        return false;
    }
};

// ---------------- 11.6 Stage-End Winner Draft ----------------
struct Draft {
    struct Item {
        uint32_t id = 0;
        uint8_t kind = 0; // stage-specific item kind (part, tool, vehicle, building)
        std::string label;
    };
    struct PlayerDraft {
        uint8_t picks_left = 0;
        bool done = false;
        std::vector<uint32_t> picked;
    };

    bool active = false;
    Stage stage = Stage::None;
    uint8_t winner = 255;
    std::vector<Item> items;
    PlayerDraft players[kMaxPlayers] = {};
    uint16_t total_picks = 0;
    int32_t winner_payout = 0;
    double ends_at = 0;
    double remaining_secs = 0;
    double timeout_secs = kDefaultDraftTimeoutSecs;
    int32_t pending_payout[kMaxPlayers] = {};
    Stage pending_payout_stage[kMaxPlayers] = {Stage::None, Stage::None, Stage::None, Stage::None};

    void reset_active()
    {
        active = false;
        stage = Stage::None;
        winner = 255;
        items.clear();
        for (int i = 0; i < kMaxPlayers; i++)
            players[i] = PlayerDraft{};
        total_picks = 0;
        winner_payout = 0;
        ends_at = 0;
        remaining_secs = 0;
    }

    void reset_all()
    {
        reset_active();
        for (int i = 0; i < kMaxPlayers; i++) {
            pending_payout[i] = 0;
            pending_payout_stage[i] = Stage::None;
        }
    }

    // GD-42 (BUG-1817): finishers (2nd/3rd/4th) receive >= picks vs non-finishers (eliminating AFK catch-up incentive).
    static uint8_t compute_picks(uint8_t base_picks, uint8_t finish_rank)
    {
        if (base_picks == 0 || finish_rank == 1)
            return 0;
        if (finish_rank >= 2)
            return base_picks;
        return base_picks > 1 ? (uint8_t)(base_picks - 1) : (uint8_t)1;
    }

    bool start(Stage s, uint8_t winner_id, const std::vector<Item>& offered, uint8_t base_picks,
               const uint8_t finish_ranks[kMaxPlayers], const bool present[kMaxPlayers], double now)
    {
        reset_active();
        if (!valid_player(winner_id) || offered.empty() || base_picks == 0)
            return false;
        stage = s;
        winner = winner_id;
        for (size_t i = 0; i < offered.size() && items.size() < kMaxDraftItems; i++) {
            Item it = offered[i];
            if (it.label.size() > kMaxDraftLabelLen)
                it.label.resize(kMaxDraftLabelLen);
            items.push_back(std::move(it));
        }
        bool any_picker = false;
        for (int i = 0; i < kMaxPlayers; i++) {
            if (!present[i] || i == winner_id) {
                players[i].picks_left = 0;
                players[i].done = true;
            } else {
                uint8_t p = compute_picks(base_picks, finish_ranks[i]);
                players[i].picks_left = p;
                players[i].done = (p == 0);
                if (p > 0)
                    any_picker = true;
            }
        }
        if (!any_picker)
            return false;
        active = true;
        double dur = timeout_secs > 0.0 ? timeout_secs : kDefaultDraftTimeoutSecs;
        ends_at = now + dur;
        remaining_secs = dur;
        return true;
    }

    // GD-42 (BUG-1817): cap cumulative winner draft payout per stage so 4p drafts cannot flood the next stage.
    int32_t next_pick_payout() const
    {
        int32_t raw = kDraftBasePayout + kDraftPayoutStep * (int32_t)total_picks;
        int32_t cap = draft_raw_payout_cap(stage);
        int32_t room = cap > winner_payout ? (cap - winner_payout) : 0;
        return std::min(raw, room);
    }

    bool all_done() const
    {
        for (int i = 0; i < kMaxPlayers; i++)
            if (!players[i].done)
                return false;
        return true;
    }

    std::string pick(uint8_t player_id, uint32_t item_id, int32_t* payout_out = nullptr)
    {
        if (!active)
            return "no active draft";
        if (!valid_player(player_id) || player_id == winner)
            return "cannot pick";
        auto& pd = players[player_id];
        if (pd.done || pd.picks_left == 0)
            return "no picks left";
        bool found = false;
        for (const auto& it : items)
            if (it.id == item_id)
                found = true;
        if (!found)
            return "unknown draft item";
        for (uint32_t prev : pd.picked)
            if (prev == item_id)
                return "already picked";
        pd.picked.push_back(item_id);
        pd.picks_left--;
        if (pd.picks_left == 0)
            pd.done = true;
        int32_t pay = next_pick_payout();
        total_picks++;
        winner_payout += pay;
        if (valid_player(winner)) {
            if (pending_payout_stage[winner] != stage)
                pending_payout[winner] = 0;
            pending_payout[winner] += pay;
            pending_payout_stage[winner] = pending_payout[winner] > 0 ? stage : Stage::None;
        }
        if (payout_out)
            *payout_out = pay;
        if (all_done()) {
            active = false;
            remaining_secs = 0.0;
        }
        return "";
    }

    std::string skip(uint8_t player_id)
    {
        if (!active)
            return "no active draft";
        if (!valid_player(player_id) || player_id == winner)
            return "cannot skip";
        players[player_id].picks_left = 0;
        players[player_id].done = true;
        if (all_done()) {
            active = false;
            remaining_secs = 0.0;
        }
        return "";
    }

    bool tick(double now)
    {
        if (!active)
            return false;
        double rem = ends_at - now;
        if (rem <= 0.0) {
            active = false;
            remaining_secs = 0.0;
            for (int i = 0; i < kMaxPlayers; i++)
                players[i].done = true;
            return true;
        }
        remaining_secs = rem;
        return false;
    }

    int32_t take_pending_payout(uint8_t player_id)
    {
        if (!valid_player(player_id))
            return 0;
        int32_t v = pending_payout[player_id];
        pending_payout[player_id] = 0;
        pending_payout_stage[player_id] = Stage::None;
        return v;
    }

    int32_t take_pending_payout_for(Stage expected_stage, uint8_t player_id)
    {
        if (!valid_player(player_id) || expected_stage == Stage::None)
            return 0;
        if (pending_payout[player_id] == 0)
            return 0;
        if (pending_payout_stage[player_id] != Stage::None &&
            pending_payout_stage[player_id] != expected_stage)
            return 0;
        int32_t v = pending_payout[player_id];
        pending_payout[player_id] = 0;
        pending_payout_stage[player_id] = Stage::None;
        return v;
    }
};

// ---------------- 11.7 Chronicle (Cumulative Score) ----------------
struct Chronicle {
    struct Entry {
        Stage stage = Stage::None;
        uint8_t player_id = 0;
        int32_t points = 0;
        std::string reason;
        std::string player_key; // optional stable player key for disk persistence & adopt_key
    };

    int32_t totals[kMaxPlayers] = {};
    int32_t stage_wins[kMaxPlayers] = {};  // CC-27: explicit tie-break counter immune to 32-entry history eviction
    bool core_finisher[kMaxPlayers] = {};  // CC-27: explicit Galaxy Core finisher flag immune to history eviction
    std::vector<Entry> history;

    static bool is_core_reason(Stage stage, const std::string& reason)
    {
        return stage == Stage::Space &&
               (reason.find("core") != std::string::npos || reason.find("Core") != std::string::npos);
    }

    void reset()
    {
        for (int i = 0; i < kMaxPlayers; i++) {
            totals[i] = 0;
            stage_wins[i] = 0;
            core_finisher[i] = false;
        }
        history.clear();
    }

    bool add_points(uint8_t player_id, Stage stage, int32_t points, const std::string& reason)
    {
        if (!valid_player(player_id) || points == 0)
            return false;
        int64_t sum = (int64_t)totals[player_id] + points;
        if (sum > 1000000000LL)
            sum = 1000000000LL;
        if (sum < -1000000000LL)
            sum = -1000000000LL;
        totals[player_id] = (int32_t)sum;
        Entry e;
        e.stage = stage;
        e.player_id = player_id;
        e.points = points;
        e.reason = reason.size() > kMaxReasonLen ? reason.substr(0, kMaxReasonLen) : reason;
        if (e.reason == "stage win")
            stage_wins[player_id]++;
        if (is_core_reason(stage, e.reason))
            core_finisher[player_id] = true;
        if ((int)history.size() >= kMaxChronicleHistory)
            history.erase(history.begin());
        history.push_back(std::move(e));
        return true;
    }

    void award_stage_placements(Stage stage, const uint8_t finish_ranks[kMaxPlayers])
    {
        for (int i = 0; i < kMaxPlayers; i++) {
            if (finish_ranks[i] == 1)
                add_points((uint8_t)i, stage, kPtsStageWin, "stage win");
            else if (finish_ranks[i] == 2)
                add_points((uint8_t)i, stage, kPtsSecond, "2nd place");
            else if (finish_ranks[i] == 3)
                add_points((uint8_t)i, stage, kPtsThird, "3rd place");
        }
    }

    bool effective_core_finisher(uint8_t pid) const
    {
        if (!valid_player(pid))
            return false;
        if (core_finisher[pid])
            return true;
        for (const auto& e : history) {
            if (e.player_id == pid && is_core_reason(e.stage, e.reason))
                return true;
        }
        return false;
    }

    int32_t effective_stage_wins(uint8_t pid) const
    {
        if (!valid_player(pid))
            return 0;
        int32_t n = 0;
        for (const auto& e : history)
            if (e.player_id == pid && e.reason == "stage win")
                n++;
        return std::max(stage_wins[pid], n);
    }

    // GD-43 (BUG-1817) / CC-27 / BUG-2197: fair Chronicle tie-break: total points -> Galaxy Core finisher -> stage
    // wins -> -1 (shared tie). Scoreboard, wire replication, and handoff all read effective_core_finisher /
    // effective_stage_wins so explicit counters stay authoritative past kMaxChronicleHistory (32) FIFO eviction.
    int leader_id() const
    {
        int32_t best_pts = 0;
        for (int i = 0; i < kMaxPlayers; i++)
            if (totals[i] > best_pts)
                best_pts = totals[i];
        if (best_pts <= 0)
            return -1;
        int best = -1;
        int best_core = -1;
        int best_wins = -1;
        int tied_count = 0;
        for (int i = 0; i < kMaxPlayers; i++) {
            if (totals[i] != best_pts)
                continue;
            int c = effective_core_finisher((uint8_t)i) ? 1 : 0;
            int w = (int)effective_stage_wins((uint8_t)i);
            if (best < 0 || c > best_core || (c == best_core && w > best_wins)) {
                best = i;
                best_core = c;
                best_wins = w;
                tied_count = 1;
            } else if (c == best_core && w == best_wins) {
                tied_count++;
            }
        }
        return tied_count == 1 ? best : -1;
    }

    uint8_t leader() const
    {
        int id = leader_id();
        return id >= 0 ? (uint8_t)id : 255;
    }
};

// ---------------- Combined Session State ----------------
struct State {
    Config config;
    Relations rel;
    Influence inf;
    Race race;
    Draft draft;
    Chronicle chronicle;
    uint32_t rev = 0;

    void reset_all()
    {
        config = Config{};
        rel.reset();
        inf.reset_all();
        race.reset();
        draft.reset_all();
        chronicle.reset();
        rev = 0;
    }

    // CORE-03 / BUG-2014 / CC-27: wipe all slot-scoped state for a departed player so slot reuse never leaks state.
    void clear_player_slot(uint8_t id)
    {
        if (!valid_player(id))
            return;
        rel.clear_player(id);
        chronicle.totals[id] = 0;
        chronicle.stage_wins[id] = 0;
        chronicle.core_finisher[id] = false;
        for (auto& e : chronicle.history) {
            if (e.player_id == id)
                e.player_id = 255; // preserve e.player_key so returning original player remaps cleanly
        }
        inf.clear_player(id);
        race.clear_player(id);
        draft.pending_payout[id] = 0;
        draft.pending_payout_stage[id] = Stage::None;
        if (draft.active) {
            draft.players[id].picks_left = 0;
            draft.players[id].done = true;
            draft.players[id].picked.clear();
            if (draft.winner == id)
                draft.winner = 255;
            if (draft.all_done()) {
                draft.active = false;
                draft.remaining_secs = 0.0;
            }
        }
    }

    // Resets stage-scoped Race and Influence when entering a different real gameplay stage,
    // or when force_reset is set (EARLY-04: switching to a genuinely different world/save in the same stage).
    // Editor round-trips (Stage -> Editor(None) -> same Stage, same world) never reset Race or Influence (BUG-1551).
    bool on_stage_enter(Stage to_s, const bool present[kMaxPlayers] = nullptr, bool force_reset = false)
    {
        if (!valid_stage(to_s) || (!force_reset && to_s == race.stage))
            return false;
        race.reset(to_s);
        if (force_reset) {
            // BUG-2186 / BUG-2190: confirmed world/campaign replacement clears all Influence, draft rewards, and relations.
            inf.reset_all();
            draft.reset_all();
            rel.reset();
        } else {
            // Same-campaign stage graduation preserves carryover Influence (capped at 50) and pending draft payouts.
            inf.reset_stage();
        }
        if (present) {
            for (int i = 0; i < kMaxPlayers; i++)
                race.players[i].present = present[i];
        }
        return true;
    }

    // GD-03 (BUG-1817): shift/pause active competitive Rivals timers forward by dt (clamped to 0..1.0 s)
    // while Host's Civ City Planner pause is actively holding Civ Rivals gameplay.
    void shift_timers(double dt)
    {
        if (!(dt > 0.0))
            return;
        if (dt > 1.0)
            dt = 1.0;
        if (race.catchup_active)
            race.catchup_ends_at += dt;
        for (auto& bn : rel.break_notices)
            bn.expires_at += dt;
        for (auto& pr : inf.protections)
            pr.expires_at += dt;
        if (draft.active)
            draft.ends_at += dt;
    }
};

// ---------------- Persistent Store Format (for store.cpp) ----------------
// Simple line-oriented text stored in pstore::Store world record "rivals.state" v1.
struct PersistedWorld {
    struct SavedInfluence {
        int32_t balance = 0;
        uint16_t buys = 0;
        Stage stage = Stage::None;
    };
    struct SavedProtection {
        std::string owner_key;
        uint32_t npc_id = 0;
        double remaining_secs = 0.0;
    };
    struct SavedBreakNotice {
        std::string key_a;
        std::string key_b;
        std::string initiator_key;
        double remaining_secs = 0.0;
    };
    struct SavedFinishRank {
        Stage stage = Stage::None;
        uint8_t rank = 0;
    };
    struct SavedPayout {
        Stage stage = Stage::None;
        int32_t amount = 0;
    };
    struct SavedCatchup {
        Stage stage = Stage::None;
        double remaining_secs = 0.0;
        bool stage_finished = false;
        bool valid = false;
    };

    Config config;
    std::map<std::pair<std::string, std::string>, Relation> rel_by_key; // sorted stable key pair -> relation
    std::map<std::string, int32_t> chronicle_by_key;                    // stable key -> cumulative points
    std::vector<Chronicle::Entry> history;
    // GD-17 (BUG-1817): keyed runtime state persisted across DC/rejoin and save/load (optional tail lines)
    std::map<std::string, SavedInfluence> inf_by_key;
    std::vector<SavedProtection> protections_by_key;
    std::vector<SavedBreakNotice> break_notices_by_key;
    std::map<std::string, SavedFinishRank> finish_rank_by_key;
    std::map<std::string, SavedPayout> payout_by_key;
    SavedCatchup race_catchup; // BUG-2211: effective remaining catch-up timer / stage_finished state
    // CC-27: explicit persisted tie-break counters immune to 32-entry Chronicle history FIFO eviction.
    std::map<std::string, int32_t> stage_wins_by_key;
    std::map<std::string, bool> core_finisher_by_key;

    static std::pair<std::string, std::string> norm_pair(const std::string& a, const std::string& b)
    {
        return a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    }

    static std::string sanitize_token(const std::string& s, size_t max_len = 64)
    {
        std::string out;
        out.reserve(std::min(s.size(), max_len));
        for (char c : s) {
            if (out.size() >= max_len)
                break;
            if (c == '\n' || c == '\r' || c == '\t')
                out.push_back(' ');
            else
                out.push_back(c);
        }
        return out;
    }

    static std::string sanitize_key(const std::string& s, size_t max_len = 255)
    {
        std::string out;
        out.reserve(std::min(s.size(), max_len));
        for (char c : s) {
            if (out.size() >= max_len)
                break;
            if (c <= ' ' || c > '~')
                continue;
            out.push_back(c);
        }
        return out;
    }

    static std::string handoff_name_key(const std::string& name)
    {
        // Keep the complete UTF-8 byte sequence in one whitespace-free field.
        // Even 24 four-byte code points fit the 255-byte key limit when hex encoded.
        if (name.empty())
            return {};
        constexpr char digits[] = "0123456789abcdef";
        std::string key = "name2:";
        for (unsigned char c : name) {
            key.push_back(digits[c >> 4]);
            key.push_back(digits[c & 15]);
        }
        return key;
    }

    void adopt_handoff_names(const std::vector<std::pair<std::string, std::string>>& players, Chronicle& live)
    {
        for (const auto& entry : players) {
            const auto& name = entry.first;
            const auto& key = entry.second;
            if (name.empty() || key.empty())
                continue;
            // A shorter legacy name may have lost whitespace or non-ASCII characters
            // from an offline owner. Only a full roster name of printable ASCII
            // rules out any lost code points. Leave other keys for explicit adoption.
            if (name.size() == utf8::kNameMax && sanitize_key(name, 32) == name &&
                std::count_if(players.begin(), players.end(), [&](const auto& p) {
                    return sanitize_key(p.first, 32) == name;
                }) == 1)
                adopt_key("name:" + name, key, &live);
            adopt_key(handoff_name_key(name), key, &live);
        }
    }

    bool has_non_default_data() const
    {
        return config.any_rivals() || config.catchup_secs != kDefaultCatchupSecs ||
               config.draft_picks != kDefaultDraftPicks || config.base_distance != BaseDistance::Middle ||
               !rel_by_key.empty() || !chronicle_by_key.empty() || !history.empty() ||
               !inf_by_key.empty() || !protections_by_key.empty() || !break_notices_by_key.empty() ||
               !finish_rank_by_key.empty() || !payout_by_key.empty() ||
               (race_catchup.valid && valid_stage(race_catchup.stage) &&
                (race_catchup.stage_finished || race_catchup.remaining_secs > 0.0)) ||
               !stage_wins_by_key.empty() || !core_finisher_by_key.empty();
    }

    // Write whenever non-default data exists OR a record was previously stored on disk
    // (so switching back to AllTogether overwrites the stale record instead of resurrecting AllRivals).
    bool should_write(bool had_existing_record) const
    {
        return has_non_default_data() || had_existing_record;
    }

    // GD-17 (BUG-1817): keep offline break notices and NPC protections ticking while a participant is disconnected.
    // Entries whose participants are currently online in g_state are skipped here (they tick live in g_state).
    // Returns true if any offline timer expired.
    bool tick_offline_timers(double dt, const std::map<std::string, uint8_t>& online_keys)
    {
        if (!(dt > 0.0))
            return false;
        bool expired_any = false;
        std::vector<SavedBreakNotice> kept_bn;
        for (auto bn : break_notices_by_key) {
            bool both_online = online_keys.count(bn.key_a) && online_keys.count(bn.key_b);
            if (!both_online) {
                bn.remaining_secs -= dt;
                if (bn.remaining_secs <= 0.0) {
                    rel_by_key[norm_pair(bn.key_a, bn.key_b)] = Relation::War;
                    expired_any = true;
                    continue;
                }
            }
            kept_bn.push_back(std::move(bn));
        }
        break_notices_by_key = std::move(kept_bn);

        std::vector<SavedProtection> kept_pr;
        for (auto pr : protections_by_key) {
            bool owner_online = online_keys.count(pr.owner_key) != 0;
            if (!owner_online) {
                pr.remaining_secs -= dt;
                if (pr.remaining_secs <= 0.0) {
                    expired_any = true;
                    continue;
                }
            }
            kept_pr.push_back(std::move(pr));
        }
        protections_by_key = std::move(kept_pr);
        return expired_any;
    }

    std::vector<uint8_t> encode() const
    {
        std::string out;
        char buf[3 * 256 + 32]; // brk contains three keys plus a timer
        snprintf(buf, sizeof buf, "cfg %u %u %u %u %u %u %u %u\n",
                 (unsigned)config.stages[0], (unsigned)config.stages[1], (unsigned)config.stages[2],
                 (unsigned)config.stages[3], (unsigned)config.stages[4],
                 (unsigned)config.catchup_secs, (unsigned)config.draft_picks, (unsigned)config.base_distance);
        out += buf;
        for (const auto& [kp, r] : rel_by_key) {
            std::string ka = sanitize_key(kp.first);
            std::string kb = sanitize_key(kp.second);
            if (ka.empty() || kb.empty() || ka == kb || r == Relation::Neutral)
                continue;
            snprintf(buf, sizeof buf, "rel %s %s %u\n", ka.c_str(), kb.c_str(), (unsigned)r);
            out += buf;
        }
        for (const auto& [k, pts] : chronicle_by_key) {
            std::string sk = sanitize_key(k);
            if (sk.empty() || pts == 0)
                continue;
            snprintf(buf, sizeof buf, "chr %s %d\n", sk.c_str(), (int)pts);
            out += buf;
        }
        for (const auto& e : history) {
            uint8_t pid = valid_player(e.player_id) ? e.player_id : 255;
            std::string sk = sanitize_key(e.player_key);
            if (!sk.empty()) {
                snprintf(buf, sizeof buf, "hisk %u %u %s %d %s\n", (unsigned)e.stage, (unsigned)pid, sk.c_str(),
                         (int)e.points, sanitize_token(e.reason, kMaxReasonLen).c_str());
            } else {
                snprintf(buf, sizeof buf, "his %u 255 %d %s\n", (unsigned)e.stage,
                         (int)e.points, sanitize_token(e.reason, kMaxReasonLen).c_str());
            }
            out += buf;
        }
        // GD-17 (BUG-1817): optional backwards-compatible tail lines (older decoders skip unknown prefixes).
        for (const auto& [k, si] : inf_by_key) {
            std::string sk = sanitize_key(k);
            if (sk.empty() || (si.balance == 0 && si.buys == 0))
                continue;
            snprintf(buf, sizeof buf, "inf %s %d %u %u\n", sk.c_str(), (int)si.balance, (unsigned)si.buys,
                     (unsigned)si.stage);
            out += buf;
        }
        for (const auto& pr : protections_by_key) {
            std::string sk = sanitize_key(pr.owner_key);
            int rem10 = (int)std::lround(std::max(0.0, pr.remaining_secs) * 10.0);
            if (sk.empty() || rem10 <= 0)
                continue;
            snprintf(buf, sizeof buf, "prot %s %X %d\n", sk.c_str(), (unsigned)pr.npc_id, rem10);
            out += buf;
        }
        for (const auto& bn : break_notices_by_key) {
            std::string ka = sanitize_key(bn.key_a);
            std::string kb = sanitize_key(bn.key_b);
            std::string ki = sanitize_key(bn.initiator_key);
            int rem10 = (int)std::lround(std::max(0.0, bn.remaining_secs) * 10.0);
            if (ka.empty() || kb.empty() || ki.empty() || ka == kb || rem10 <= 0)
                continue;
            snprintf(buf, sizeof buf, "brk %s %s %s %d\n", ka.c_str(), kb.c_str(), ki.c_str(), rem10);
            out += buf;
        }
        for (const auto& [k, fr] : finish_rank_by_key) {
            std::string sk = sanitize_key(k);
            if (sk.empty() || !valid_stage(fr.stage) || fr.rank == 0 || fr.rank > kMaxPlayers)
                continue;
            snprintf(buf, sizeof buf, "rnk %s %u %u\n", sk.c_str(), (unsigned)fr.stage, (unsigned)fr.rank);
            out += buf;
        }
        for (const auto& [k, sp] : payout_by_key) {
            std::string sk = sanitize_key(k);
            if (sk.empty() || sp.amount <= 0)
                continue;
            snprintf(buf, sizeof buf, "pay %s %u %d\n", sk.c_str(), (unsigned)sp.stage, (int)sp.amount);
            out += buf;
        }
        // CC-27: optional backward-compatible tie-break counter tail lines (ignored by older decoders).
        for (const auto& [k, sw] : stage_wins_by_key) {
            std::string sk = sanitize_key(k);
            if (sk.empty() || sw <= 0)
                continue;
            snprintf(buf, sizeof buf, "swin %s %d\n", sk.c_str(), (int)sw);
            out += buf;
        }
        for (const auto& [k, cf] : core_finisher_by_key) {
            std::string sk = sanitize_key(k);
            if (sk.empty() || !cf)
                continue;
            snprintf(buf, sizeof buf, "core %s 1\n", sk.c_str());
            out += buf;
        }
        // BUG-2211: optional backward-compatible effective catch-up state tail line (ignored by older decoders).
        if (race_catchup.valid && valid_stage(race_catchup.stage)) {
            int rem10 = race_catchup.stage_finished
                            ? 0
                            : (int)std::lround(std::max(0.0, race_catchup.remaining_secs) * 10.0);
            if (race_catchup.stage_finished || rem10 > 0) {
                snprintf(buf, sizeof buf, "cu %u %u %d\n", (unsigned)race_catchup.stage,
                         race_catchup.stage_finished ? 1u : 0u, rem10);
                out += buf;
            }
        }
        return std::vector<uint8_t>(out.begin(), out.end());
    }

    bool decode(const std::vector<uint8_t>& blob)
    {
        *this = PersistedWorld{};
        std::string text(blob.begin(), blob.end());
        size_t pos = 0;
        bool saw_cfg = false;
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            std::string line = nl == std::string::npos ? text.substr(pos) : text.substr(pos, nl - pos);
            pos = nl == std::string::npos ? text.size() : nl + 1;
            if (line.empty())
                continue;
            if (line.rfind("cfg ", 0) == 0) {
                unsigned s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, cu = kDefaultCatchupSecs, dp = kDefaultDraftPicks, bd = 1;
                if (sscanf(line.c_str(), "cfg %u %u %u %u %u %u %u %u", &s0, &s1, &s2, &s3, &s4, &cu, &dp, &bd) == 8) {
                    config.stages[0] = s0 ? StageMode::Rivals : StageMode::Together;
                    config.stages[1] = s1 ? StageMode::Rivals : StageMode::Together;
                    config.stages[2] = s2 ? StageMode::Rivals : StageMode::Together;
                    config.stages[3] = s3 ? StageMode::Rivals : StageMode::Together;
                    config.stages[4] = s4 ? StageMode::Rivals : StageMode::Together;
                    config.catchup_secs = (uint16_t)cu;
                    config.draft_picks = (uint8_t)dp;
                    config.base_distance = bd <= 2 ? (BaseDistance)bd : BaseDistance::Middle;
                    config.clamp();
                    saw_cfg = true;
                }
            } else if (line.rfind("rel ", 0) == 0) {
                char a[256] = {}, b[256] = {};
                unsigned r = 0;
                if (sscanf(line.c_str(), "rel %255s %255s %u", a, b, &r) == 3 && r <= 2 && strcmp(a, b) != 0)
                    rel_by_key[norm_pair(a, b)] = (Relation)r;
            } else if (line.rfind("chr ", 0) == 0) {
                char k[256] = {};
                int pts = 0;
                if (sscanf(line.c_str(), "chr %255s %d", k, &pts) == 2)
                    chronicle_by_key[k] = pts;
            } else if (line.rfind("hisk ", 0) == 0) {
                unsigned st = 255, pid = 0;
                char pk[256] = {};
                int pts = 0;
                int consumed = 0;
                if (sscanf(line.c_str(), "hisk %u %u %255s %d %n", &st, &pid, pk, &pts, &consumed) >= 4 &&
                    (pid < kMaxPlayers || pid == 255) && (st < kStages || st == 255)) {
                    Chronicle::Entry e;
                    e.stage = (Stage)st;
                    e.player_id = (uint8_t)pid;
                    e.points = pts;
                    e.player_key = sanitize_key(pk);
                    if (consumed > 0 && (size_t)consumed < line.size())
                        e.reason = sanitize_token(line.substr((size_t)consumed), kMaxReasonLen);
                    if ((int)history.size() < kMaxChronicleHistory)
                        history.push_back(std::move(e));
                }
            } else if (line.rfind("his ", 0) == 0) {
                unsigned st = 255, pid = 0;
                int pts = 0;
                int consumed = 0;
                if (sscanf(line.c_str(), "his %u %u %d %n", &st, &pid, &pts, &consumed) >= 3 &&
                    (pid < kMaxPlayers || pid == 255) &&
                    (st < kStages || st == 255)) {
                    Chronicle::Entry e;
                    e.stage = (Stage)st;
                    e.player_id = 255; // A legacy slot number is not proof of ownership.
                    e.points = pts;
                    if (consumed > 0 && (size_t)consumed < line.size())
                        e.reason = sanitize_token(line.substr((size_t)consumed), kMaxReasonLen);
                    if ((int)history.size() < kMaxChronicleHistory)
                        history.push_back(std::move(e));
                }
            } else if (line.rfind("inf ", 0) == 0) {
                char k[256] = {};
                int bal = 0;
                unsigned buys = 0, st = 255;
                if (sscanf(line.c_str(), "inf %255s %d %u %u", k, &bal, &buys, &st) == 4 &&
                    (st < kStages || st == 255)) {
                    SavedInfluence si;
                    si.balance = std::clamp(bal, 0, 1000000000);
                    si.buys = (uint16_t)std::min(buys, 65000u);
                    si.stage = (Stage)st;
                    inf_by_key[sanitize_key(k)] = si;
                }
            } else if (line.rfind("prot ", 0) == 0) {
                char k[256] = {};
                unsigned npc = 0;
                int rem10 = 0;
                if (sscanf(line.c_str(), "prot %255s %X %d", k, &npc, &rem10) == 3 && rem10 > 0 &&
                    (int)protections_by_key.size() < kMaxProtections) {
                    protections_by_key.push_back({sanitize_key(k), (uint32_t)npc, rem10 / 10.0});
                }
            } else if (line.rfind("brk ", 0) == 0) {
                char ka[256] = {}, kb[256] = {}, ki[256] = {};
                int rem10 = 0;
                if (sscanf(line.c_str(), "brk %255s %255s %255s %d", ka, kb, ki, &rem10) == 4 && rem10 > 0 &&
                    strcmp(ka, kb) != 0 && (int)break_notices_by_key.size() < kMaxBreakNotices) {
                    auto np = norm_pair(sanitize_key(ka), sanitize_key(kb));
                    break_notices_by_key.push_back({np.first, np.second, sanitize_key(ki), rem10 / 10.0});
                }
            } else if (line.rfind("rnk ", 0) == 0) {
                char k[256] = {};
                unsigned st = 255, rnk = 0;
                if (sscanf(line.c_str(), "rnk %255s %u %u", k, &st, &rnk) == 3 && st < kStages && rnk >= 1 &&
                    rnk <= kMaxPlayers) {
                    finish_rank_by_key[sanitize_key(k)] = {(Stage)st, (uint8_t)rnk};
                }
            } else if (line.rfind("pay ", 0) == 0) {
                char k[256] = {};
                unsigned st = 255;
                int amt = 0;
                if (sscanf(line.c_str(), "pay %255s %u %d", k, &st, &amt) == 3 && amt > 0 &&
                    (st < kStages || st == 255)) {
                    payout_by_key[sanitize_key(k)] = {(Stage)st, amt};
                }
            } else if (line.rfind("swin ", 0) == 0) {
                char k[256] = {};
                int sw = 0;
                if (sscanf(line.c_str(), "swin %255s %d", k, &sw) == 2 && sw > 0)
                    stage_wins_by_key[sanitize_key(k)] = std::min(sw, 10000);
            } else if (line.rfind("core ", 0) == 0) {
                char k[256] = {};
                int cf = 0;
                if (sscanf(line.c_str(), "core %255s %d", k, &cf) == 2 && cf != 0)
                    core_finisher_by_key[sanitize_key(k)] = true;
            } else if (line.rfind("cu ", 0) == 0) {
                unsigned st = 255, fl = 0;
                int rem10 = 0;
                if (sscanf(line.c_str(), "cu %u %u %d", &st, &fl, &rem10) == 3 && st < kStages && fl <= 1 &&
                    rem10 >= 0) {
                    race_catchup.stage = (Stage)st;
                    race_catchup.stage_finished = (fl & 1u) != 0;
                    race_catchup.remaining_secs = race_catchup.stage_finished ? 0.0 : (rem10 / 10.0);
                    race_catchup.valid = race_catchup.stage_finished || rem10 > 0;
                }
            }
        }
        return saw_cfg;
    }

    // A handoff owner can survive only in history or a tie-break counter.
    bool has_owner(const std::string& key) const
    {
        if (chronicle_by_key.count(key) || stage_wins_by_key.count(key) || core_finisher_by_key.count(key) ||
            inf_by_key.count(key) || finish_rank_by_key.count(key) || payout_by_key.count(key))
            return true;
        for (const auto& [pair, _] : rel_by_key)
            if (pair.first == key || pair.second == key)
                return true;
        for (const auto& e : history)
            if (e.player_key == key)
                return true;
        for (const auto& p : protections_by_key)
            if (p.owner_key == key)
                return true;
        for (const auto& b : break_notices_by_key)
            if (b.key_a == key || b.key_b == key || b.initiator_key == key)
                return true;
        return false;
    }

    void adopt_key(const std::string& from, const std::string& to, Chronicle* live = nullptr)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        if (auto it = chronicle_by_key.find(from); it != chronicle_by_key.end()) {
            chronicle_by_key[to] = it->second;
            chronicle_by_key.erase(it);
        }
        std::map<std::pair<std::string, std::string>, Relation> moved;
        for (const auto& [kp, r] : rel_by_key) {
            std::string a = kp.first == from ? to : kp.first;
            std::string b = kp.second == from ? to : kp.second;
            if (a != b)
                moved[norm_pair(a, b)] = r;
        }
        rel_by_key = std::move(moved);
        // Handoff copies the Chronicle before fallback names are adopted. Keep both copies in sync.
        auto adopt_history = [&](std::vector<Chronicle::Entry>& entries) {
            for (auto& e : entries)
                if (e.player_key == from)
                    e.player_key = to;
        };
        adopt_history(history);
        if (live)
            adopt_history(live->history);
        if (auto it = inf_by_key.find(from); it != inf_by_key.end()) {
            inf_by_key[to] = it->second;
            inf_by_key.erase(it);
        }
        for (auto& pr : protections_by_key) {
            if (pr.owner_key == from)
                pr.owner_key = to;
        }
        for (auto& bn : break_notices_by_key) {
            if (bn.key_a == from)
                bn.key_a = to;
            if (bn.key_b == from)
                bn.key_b = to;
            if (bn.initiator_key == from)
                bn.initiator_key = to;
            auto np = norm_pair(bn.key_a, bn.key_b);
            bn.key_a = np.first;
            bn.key_b = np.second;
        }
        if (auto it = finish_rank_by_key.find(from); it != finish_rank_by_key.end()) {
            finish_rank_by_key[to] = it->second;
            finish_rank_by_key.erase(it);
        }
        if (auto it = payout_by_key.find(from); it != payout_by_key.end()) {
            auto& dst = payout_by_key[to];
            if (dst.stage != it->second.stage)
                dst.amount = 0;
            dst.amount += it->second.amount;
            dst.stage = it->second.stage;
            payout_by_key.erase(it);
        }
        if (auto it = stage_wins_by_key.find(from); it != stage_wins_by_key.end()) {
            stage_wins_by_key[to] = std::max(stage_wins_by_key[to], it->second);
            stage_wins_by_key.erase(it);
        }
        if (auto it = core_finisher_by_key.find(from); it != core_finisher_by_key.end()) {
            core_finisher_by_key[to] = core_finisher_by_key[to] || it->second;
            core_finisher_by_key.erase(it);
        }
    }

    static void remap_history_ids(std::vector<Chronicle::Entry>& entries,
                                  const std::map<std::string, uint8_t>& key_to_id)
    {
        for (auto& e : entries) {
            if (auto it = key_to_id.find(e.player_key);
                !e.player_key.empty() && it != key_to_id.end() && valid_player(it->second))
                e.player_id = it->second;
            else
                e.player_id = 255; // The saved slot may already belong to another player.
        }
    }
};

// CC-25: Return true when catch-up should end early because every remaining present unfinished player has skipped.
inline bool all_remaining_catchup_skipped(const Race& race, const bool skipped[kMaxPlayers])
{
    if (!race.catchup_active || race.stage_finished || race.present_finished_count() <= 0)
        return false;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (race.players[i].present && race.players[i].finish_rank == 0 && !skipped[i])
            return false;
    }
    return true;
}

// BUG-2021 / BUG-2211: true when a Civ player holds >= need (>50% of all contestable cities),
// making it mathematically impossible for any rival to reach majority.
inline bool civ_player_has_majority(const PlayerProgress& p)
{
    const int need = (int)std::lround(p.extra);
    const int wcap = (int)std::lround(p.primary);
    return need >= 1 && wcap >= need;
}

// BUG-2211: cap an active Civ catch-up timer to the shortened wrap-up duration when the #1 winner holds majority
// (handles legacy saves once live city counts become known, without duplicating Chronicle points or drafts).
inline bool cap_civ_majority_catchup(Race& race, double now, double cap_secs = 20.0)
{
    if (race.stage != Stage::Civ || !race.catchup_active || race.stage_finished || !(cap_secs > 0.0))
        return false;
    if (!valid_player(race.winner) || race.players[race.winner].finish_rank != 1)
        return false;
    if (!civ_player_has_majority(race.players[race.winner]))
        return false;
    double rem = race.catchup_ends_at > now ? (race.catchup_ends_at - now) : race.catchup_remaining_secs;
    if (!(rem > cap_secs))
        return false;
    race.catchup_ends_at = now + cap_secs;
    race.catchup_remaining_secs = cap_secs;
    return true;
}

// CC-26 / BUG-2211: Reconcile restored persisted finish ranks against present active players on save reload / rejoin.
// When all active present players already finished the stage (or persisted state recorded stage_finished),
// sets stage_finished = true and clears catchup_active with a valid present winner (never starting a fresh catch-up
// or re-running stage-end rewards/drafts). Otherwise, if a present #1 finisher exists and unfinished players remain,
// resumes catch-up with the effective remaining duration.
inline void reconcile_persisted_race_state(Race& race, int active_players, double catchup_secs, double now,
                                           bool persisted_stage_finished = false)
{
    if (!valid_stage(race.stage) || race.stage_finished || active_players <= 0)
        return;
    const int finished = race.present_finished_count();
    if (finished <= 0)
        return;
    if (finished >= active_players || (persisted_stage_finished && race.rank1_claimed)) {
        race.stage_finished = true;
        race.catchup_active = false;
        race.catchup_remaining_secs = 0.0;
        if (!valid_player(race.winner) || !race.players[race.winner].present ||
            race.players[race.winner].finish_rank == 0) {
            race.winner = race.best_present_finisher();
        }
        return;
    }
    if (race.rank1_claimed && !race.catchup_active && catchup_secs > 0.0) {
        race.catchup_active = true;
        race.catchup_ends_at = now + catchup_secs;
        race.catchup_remaining_secs = catchup_secs;
    }
}

} // namespace rivals
