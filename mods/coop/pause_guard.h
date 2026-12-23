// BUG-2034: Portable multiplayer pause suppression policy and refcount-balanced PauseTracker.
// Keeps gameplay live in multiplayer across all 6 stages when any player opens the Pause menu (Esc),
// presses P / backtick / HUD Pause, opens Sporepedia, My Collections, History/Timeline, City/Tribe/Colony
// Planner (cCommunityEditor), Diplomacy/Comm Screen (cCommManager), Civ Specialty/Buy modals, tutorials,
// or Space Captain dialogs, while NEVER suppressing engine-critical pauses (SaveGame, stage entry/bake,
// real external Editor mode transitions, Space planet transitions, Level Editor, or cinematics) and NEVER
// letting cGameTimeManager's signed pause refcounts underflow below 0.
#pragma once

#include <cstdint>
#include <map>

namespace pause_guard {

// Complete census of all 10 registered Simulator::cGameTimeManager pause reasons in SporeApp.exe
// (registered in 0x00B5CD90 -> 0x00B32500):
constexpr uint32_t kReasonCineAll     = 0x0600C4AEu; // slot 0, flags=3: cinematic -pauseGraphics
constexpr uint32_t kReasonCine        = 0x04BF38A5u; // slot 1, flags=1: cinematic pause
constexpr uint32_t kReasonTutorial    = 0x064BEB65u; // slot 2, flags=1: Tribe/Civ tutorial hints
constexpr uint32_t kReasonEditor      = 0x04BF38A6u; // slot 3, flags=1: external editors, Sporepedia, cCommunityEditor
constexpr uint32_t kReasonComm        = 0x04D02E35u; // slot 4, flags=3: Civ/Space Diplomacy & Comm screens
constexpr uint32_t kReasonAdvDialog   = 0x07E9E4B7u; // slot 5, flags=1: Space Captain beam-down/mission dialog
constexpr uint32_t kReasonUserToggle  = 0x04BF38A8u; // slot 6, flags=7: P / backtick / HUD Pause button
constexpr uint32_t kReasonGameplay    = 0x04BF38A7u; // slot 7, flags=3: SaveGame, stage bake, specialty/buy modals, GA
constexpr uint32_t kReasonUiToggle    = 0x04BF38A4u; // slot 8, flags=3: Esc options, My Collections, History/Timeline, GA menu
constexpr uint32_t kReasonModalDialog = 0x04BF38A9u; // slot 9, flags=3: persistence/Space confirmation modals

struct PauseContext {
    bool mp_active = false;          // active connected multiplayer session AND core.no_mp_pause enabled
    bool leaving_stage = false;      // stage teardown / quit in flight
    bool in_menu_or_load = false;    // galaxy menu, loading screen, or real external editor mode
    bool in_planner_enter = false;   // inside cCommunityEditor::Enter (Tribe / Civ / Space planner)
    bool in_sporepedia_open = false; // inside GlobalUI::HandleMessage(0x539A4CE, 0)
    bool in_gameplay_ui = false;     // whitelisted non-critical 0x4BF38A7 UI modal (specialty box, buy modal, planner hint, GA Esc)
    bool in_save_game = false;       // inside SaveGame / SaveGame_MessageHandler (NEVER suppress!)
};

inline bool should_suppress_pause(uint32_t reason, const PauseContext& ctx)
{
    if (!ctx.mp_active || ctx.in_menu_or_load || ctx.leaving_stage || ctx.in_save_game)
        return false;
    switch (reason) {
    case kReasonUiToggle:
    case kReasonTutorial:
    case kReasonComm:
    case kReasonAdvDialog:
    case kReasonModalDialog:
    case kReasonUserToggle:
        return true;
    case kReasonEditor:
        return ctx.in_planner_enter || ctx.in_sporepedia_open;
    case kReasonGameplay:
        return ctx.in_gameplay_ui;
    case kReasonCine:
    case kReasonCineAll:
    default:
        return false;
    }
}

inline bool should_suppress_toggle(uint32_t reason, int real_count, const PauseContext& ctx)
{
    if (!ctx.mp_active || ctx.in_menu_or_load || ctx.leaving_stage || ctx.in_save_game)
        return false;
    // Block 0 -> 1 manual pause; ALWAYS allow 1 -> 0 unpause so pre-session pauses and unpause guards work cleanly.
    return reason == kReasonUserToggle && real_count == 0;
}

inline bool should_suppress_cell_pause(uint32_t bit, bool set, bool mp_active, bool leaving_stage, bool editor_coming)
{
    // Always allow clearing pause bits (set == false). In active MP, suppress bit 1 (P/HUD) and bit 2 (Esc/Cellpedia/hints).
    if (!mp_active || leaving_stage || editor_coming || !set)
        return false;
    return (bit & 3u) != 0;
}

enum class Action : uint8_t { Pass = 0, Suppress = 1 };

// Tracks suppressed Pause counts per reason ID so every subsequent Resume is paired without ever
// letting cGameTimeManager's signed int refcount at [tm+0x68] underflow below 0, and without
// accidentally swallowing a real pause's Resume when both suppressed and real pauses coexist.
struct PauseTracker {
    std::map<uint32_t, int> suppressed;
    uint32_t pauses_suppressed = 0;
    uint32_t resumes_matched = 0;
    uint32_t toggles_suppressed = 0;
    uint32_t underflows_prevented = 0;
    uint32_t cell_suppressed = 0;

    int suppressed_of(uint32_t reason) const
    {
        auto it = suppressed.find(reason);
        return it == suppressed.end() ? 0 : it->second;
    }

    int total_suppressed() const
    {
        int n = 0;
        for (const auto& [k, v] : suppressed)
            if (v > 0)
                n += v;
        return n;
    }

    Action on_pause(uint32_t reason, const PauseContext& ctx)
    {
        if (should_suppress_pause(reason, ctx)) {
            suppressed[reason]++;
            pauses_suppressed++;
            return Action::Suppress;
        }
        return Action::Pass;
    }

    // Interleaving-safe Resume decision:
    // 1. If the caller is a known suppressed owner (e.g. CommunityEditor_Exit, Sporepedia close) and we hold
    //    a suppressed balance for this reason, consume it so a concurrent real pause (e.g. SubmitEditorRequest)
    //    is preserved intact.
    // 2. Otherwise, if the engine holds a real pause (real_count > 0), let the engine decrement its own pause
    //    first so a real pause can never be stranded by an unpaired suppressed entry.
    // 3. Otherwise, if we hold a suppressed balance, consume it cleanly.
    // 4. Otherwise (real_count <= 0 and suppressed == 0), clamp to prevent signed refcount underflow (-1).
    Action on_resume(uint32_t reason, int real_count, bool from_suppressed_owner = false)
    {
        auto it = suppressed.find(reason);
        int sup = (it != suppressed.end()) ? it->second : 0;
        if (from_suppressed_owner && sup > 0) {
            if (--it->second <= 0)
                suppressed.erase(it);
            resumes_matched++;
            return Action::Suppress;
        }
        if (real_count > 0)
            return Action::Pass;
        if (sup > 0) {
            if (--it->second <= 0)
                suppressed.erase(it);
            resumes_matched++;
            return Action::Suppress;
        }
        underflows_prevented++;
        return Action::Suppress;
    }

    Action on_toggle(uint32_t reason, int real_count, const PauseContext& ctx)
    {
        if (should_suppress_toggle(reason, real_count, ctx)) {
            toggles_suppressed++;
            return Action::Suppress;
        }
        return Action::Pass;
    }

    Action on_cell_pause(uint32_t bit, bool set, bool mp_active, bool leaving_stage, bool editor_coming)
    {
        if (should_suppress_cell_pause(bit, set, mp_active, leaving_stage, editor_coming)) {
            cell_suppressed++;
            return Action::Suppress;
        }
        return Action::Pass;
    }

    void clear_all() { suppressed.clear(); }
};

// BUG-2034: Pure decision for whether a live Civ diplomacy comm screen target is gone.
// CreateCivCommEvent never writes [ev+0x18] (it stays 0xFFFFFFFF from cCommEvent ctor), so
// Civ validity must be judged strictly from the actual tracked cCivilization* / cCity*,
// never from an uninitialized 0xFFFFFFFF political ID.
struct CivCommTargetState {
    bool has_civ = false;
    bool civ_listed = false;
    bool civ_has_cities = false;
    bool has_city = false;
    bool city_listed = false;
    bool city_owner_changed = false;
};

inline bool should_close_civ_comm(const CivCommTargetState& st)
{
    if (st.has_civ && (!st.civ_listed || !st.civ_has_cities))
        return true;
    if (st.has_city && (!st.city_listed || st.city_owner_changed))
        return true;
    return false;
}

} // namespace pause_guard
