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

#include "space_logic.h"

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
constexpr uint32_t kReasonGameplay    = 0x04BF38A7u; // slot 7, flags=3: SaveGame, stage bake, UI hints/modals, Timeline, GA
constexpr uint32_t kReasonUiToggle    = 0x04BF38A4u; // slot 8, flags=3: Esc options, My Collections, GA menu
constexpr uint32_t kReasonModalDialog = 0x04BF38A9u; // slot 9, flags=3: persistence/Space confirmation modals

// Verified retail EP1 (dc04aee5) .text bounds and hook/return addresses (always rebased via H->rebase at runtime).
constexpr uint32_t kEp1TextStart                    = 0x00401000u;
constexpr uint32_t kEp1TextEnd                      = 0x013CC000u;
constexpr uint32_t kEp1CityInputHandleMsgVA         = 0x00CF56A0u; // cCityInputStrategy::HandleMessage (case 0x0154B4EE)
constexpr uint32_t kEp1CivUpdatePauseRet            = 0x00CFE36Eu; // GameCiv_Update (0x00CFE2C0) Pause(0x04BF38A7) on Civ entry / Editor -> Civ return
constexpr uint32_t kEp1ProgressBarTickPauseCountRet = 0x00F18F66u; // cScenarioPlayProgressBar::Tick GetPauseCount(0x4BF38A7) - NOT inflated (Guardrail #1)
constexpr uint32_t kEp1CommReleaseSelectedVA        = 0x00AEA7D0u; // cCommManager::ReleaseSelected(cCommEvent*) ret 4
constexpr uint32_t kEp1SpaceTradingDeactivateVA     = 0x01075F20u; // cSPUISpaceTrading::Deactivate() plain ret
constexpr uint32_t kEp1SetSpeedMultiplierVA         = 0x00B323D0u; // cGameTimeManager::SetSpeedMultiplier(float) ret 4

// P1-02: Complete verified census of non-critical UI Pause(0x04BF38A7) return addresses (call_va + 5) in
// retail EP1 SporeApp.exe (dc04aee5). Engine-critical 0x04BF38A7 callers (SaveGame 0x00B29A3B, stage
// entry/bake 0x00CDEEBA/0x00CFE36E/0x00D1C001/0x00D45581/0x00EF2543/0x00FDF46E/0x00FE0BA8, Civ Win/Lose
// 0x00CFDC48/0x00CFDCD6, GlobalUI Quit/Save&Quit 0x00E01D72/0x00E01EBF/0x00E01F84, GA outro/reward
// 0x00F185C3/0x00F1FCB8/0x00F1FE4E, and external DLL callers like host_busy/adventure returning 0) are
// intentionally excluded so critical engine pauses are NEVER suppressed.
inline bool is_noncritical_gameplay_ui_pause_ret(uint32_t ret_va)
{
    switch (ret_va) {
    case 0x00BD93A5u: // SPCity.cpp:7616 cCity::ShowTransitionWarning (city specialty modal)
    case 0x00CD6C23u: // SPTribeModeStrategy.cpp:6759 RaiseEvent Tribe hint
    case 0x00CD6F15u: // SPTribeModeStrategy.cpp:6780 RaiseEvent Tribe hint
    case 0x00CD84A1u: // SPTribeModeStrategy.cpp:7573 TRG_Begin Tribe hint
    case 0x00CD85D3u: // SPTribeModeStrategy.cpp:7581 TRG_FirstBaby Tribe hint
    case 0x00CD8685u: // SPTribeModeStrategy.cpp:7588 TRG_PRE_FirstTribeAppears hint
    case 0x00CD8CC0u: // SPTribeModeStrategy.cpp:7688 totem complete Tribe hint
    case 0x00CF5B47u: // SPCityInputStrategy.cpp:3743 HandleMessage(0x4E52FDA) Buy/Disband callout
    case 0x00CF7691u: // SPCityModeStrategy.cpp:1597 Civ hint
    case 0x00CF7B17u: // SPCityModeStrategy.cpp:1785 Civ hint
    case 0x00CF866Bu: // SPCityModeStrategy.cpp:4005 Civ vehicle hint
    case 0x00CF9F7Eu: // SPCityModeStrategy.cpp:2463 Civ CheckEvents hint
    case 0x00CFA053u: // SPCityModeStrategy.cpp:2479 Civ CheckEvents hint
    case 0x00CFDB34u: // SPCityModeStrategy.cpp:3399 Civ sea vehicle hint
    case 0x00CFDBF9u: // SPCityModeStrategy.cpp:3443 Civ CVG_UnlockSea/Air hint
    case 0x00CFE131u: // SPCityModeStrategy.cpp:3558 Civ relations strip hint
    case 0x00D1375Au: // SPCommunityEditor.cpp:3373 Planner first-time hint #1
    case 0x00D13AA6u: // SPCommunityEditor.cpp:3373 Planner first-time hint #2
    case 0x00D431CFu: // SPCreatureModeStrategy.cpp:10789 CRG_TargetedCreature hint
    case 0x00D4334Du: // SPCreatureModeStrategy.cpp:10815 CLG2CRG hint
    case 0x00D434A0u: // SPCreatureModeStrategy.cpp:10828 CRG_BrainUpgrade1 hint
    case 0x00D43548u: // SPCreatureModeStrategy.cpp:10838 CRG_BrainUpgrade4 hint
    case 0x00D43693u: // SPCreatureModeStrategy.cpp:10867 CRG_SpeciesMigrate hint
    case 0x00D436FBu: // SPCreatureModeStrategy.cpp:10872 CRG_FirstPartUnlock hint
    case 0x00DD17CFu: // SPUIBanningContent.cpp:822 ToggleBanningContent overlay
    case 0x00E09A0Au: // SPUIBanningContent.cpp:1158 Spyglass inspect overlay
    case 0x00E1DB56u: // _at_00e10000.cpp:1603 ScenarioNameCaptain dialog
    case 0x00E3E6A2u: // SPUITimeline.cpp:5714 cSPUITimeline::Activate (History/Timeline)
    case 0x00EF737Cu: // _at_00ef0000.cpp:7823 GA playmode hint overlay
    case 0x00EFA8A9u: // s00efa1b0.cpp:280 GA step hint 0x71
    case 0x00EFA8F7u: // s00efa1b0.cpp:283 GA step hint 0x72
    case 0x00EFA945u: // s00efa1b0.cpp:286 GA step hint 0x73
    case 0x00EFA993u: // s00efa1b0.cpp:289 GA step hint 0x74
    case 0x00F0697Cu: // SPSubModeMovie.cpp:4901 BeginRecording (photo/movie capture)
    case 0x00F1ABC8u: // _at_00f10000.cpp:8493 cScenarioPlayMode::SetState(4) (GA Esc menu)
    case 0x00F1F98Du: // _at_00f10000.cpp:11185 GA AssetBrowser open
    case 0x010749A4u: // SPUISpace.cpp:12151 Space UI hint queue
        return true;
    default:
        return false;
    }
}

// P1-02: Paired non-critical UI Resume(0x04BF38A7) return addresses (call_va + 5) in retail EP1 SporeApp.exe.
// Marking these callers as suppressed owners ensures closing a suppressed UI modal during a concurrent real
// SaveGame/bake pause consumes the suppressed balance instead of unpausing the critical engine pause early.
// GUARDRAIL #1: NEVER add 0x00F18F76u (cScenarioPlayProgressBar::Tick) here: it is the sole paired unpauser
// for the real (non-suppressed) GA outro pause 0x00F185C3 (cSPUIProgress::Show); whitelisting it softlocks GA outro.
inline bool is_noncritical_gameplay_ui_resume_ret(uint32_t ret_va)
{
    switch (ret_va) {
    case 0x00BE79F1u: // SPCity.cpp:15200 city specialty modal close
    case 0x00CD6994u: // SPTribeModeStrategy.cpp:6623 Tribe hint close
    case 0x00CF1003u: // SPCityInputStrategy.cpp:1022 Civ callout close
    case 0x00CF5D39u: // SPCityInputStrategy.cpp:3787 Civ 0x0154B4EE close
    case 0x00CF6F61u: // SPCityModeStrategy.cpp:1296 Civ hint close
    case 0x00CFA4D1u: // SPCityModeStrategy.cpp:2600 Civ hint close
    case 0x00CFA522u: // SPCityModeStrategy.cpp:2613 Civ hint close
    case 0x00D08FB1u: // SPCommunityEditor.cpp:4837 Planner hint close
    case 0x00D38CB1u: // SPCreatureModeStrategy.cpp:4856 Creature hint close
    case 0x00DD1818u: // SPUIBanningContent.cpp:836 EndBanMode
    case 0x00E09A83u: // SPUIBanningContent.cpp:1175 Spyglass close
    case 0x00E1DC7Au: // _at_00e10000.cpp:1654 ScenarioNameCaptain close
    case 0x00E3E731u: // SPUITimeline.cpp:5724 cSPUITimeline::Activate(0) close
    case 0x00EF7C6Eu: // _at_00ef0000.cpp:8200 GA playmode hint close
    case 0x00EF9FBEu: // _at_00ef0000.cpp:8715 GA step hint 0x00EF8910 tail-call DecPauseGate at 0x00EF8AD9 (caller 1)
    case 0x00EFA04Bu: // _at_00ef0000.cpp:8715 GA step hint 0x00EF8910 tail-call DecPauseGate at 0x00EF8AD9 (caller 2)
    case 0x00EFBB33u: // _at_00ef0000.cpp:8715 GA step hint 0x00EF8910 tail-call DecPauseGate at 0x00EF8AD9 (caller 3)
    case 0x00F071D4u: // SPSubModeMovie.cpp:5190 PhotoHandler close
    case 0x00F1D282u: // _at_00f10000.cpp:9717 GA Esc close
    case 0x00F1F9A9u: // _at_00f10000.cpp:11189 GA AssetBrowser close
    case 0x010687C1u: // SPUISpace.cpp:8402 Space hint queue close
        return true;
    default:
        return false;
    }
}

// P1-01 / P1-03 / Guardrail #1: Effective count reported by hooked cGameTimeManager::GetPauseCount.
// - kReasonTutorial (0x064BEB65): include suppressed count so Tribe tutorial unlock decrements
//   cGameInputManager::m110 (P/~ hotkey lock) and Civ teardown drains suppressed tutorial pauses.
// - kReasonModalDialog (0x04BF38A9): include suppressed count so Tribe OnInput swallows world
//   hotkeys while a modal dialog is open.
// - kReasonGameplay (0x04BF38A7): return real_count ONLY (NEVER inflate 0x00F18F66; Guardrail #1).
inline int effective_pause_count(uint32_t reason, int real_count, int suppressed_count, uint32_t /*canonical_ret*/)
{
    if (suppressed_count <= 0)
        return real_count;
    if (reason == kReasonTutorial || reason == kReasonModalDialog)
        return real_count + suppressed_count;
    return real_count;
}

// P1-02: SPCityInputStrategy::HandleMessage (case 0x0154B4EE, EP1 0x00CF5D22) guards DecPauseGate(0x04BF38A7)
// on (cGameTimeManager::mPauseFlags & 1). When Pause(0x04BF38A7) was suppressed and no real pause holds bit 0,
// native code skips DecPauseGate; drain one suppressed entry so suppressed[0x04BF38A7] never leaks.
inline bool should_drain_conditional_gameplay_resume(bool real_pause_flag_set, bool resume_called, int suppressed_gameplay)
{
    return !real_pause_flag_set && !resume_called && suppressed_gameplay > 0;
}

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
    bool planner_handoff_suppressed = false;     // VA-P1-03: Deactivate(1, 1) skipped DecPauseGate(0x4BF38A6)
    bool civ_editor_return_pause_leaked = false; // BUG-2034: 0x00CFE36E paused 0x04BF38A7 during suppressed Planner -> Editor -> Civ return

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

    // VA-P1-03: cCommunityEditor::Deactivate(a1 != 0, ...) transitions Planner -> external Editor and
    // skips DecPauseGate(0x4BF38A6). Drain one suppressed kReasonEditor balance now and remember the handoff
    // so if the city is lost or MP disconnects before Planner reopens, solo Planner/Sporepedia close never
    // consumes a stale suppressed balance and freezes solo time. If Planner later re-activates with
    // mActivationMode == 1 (which skips IncPauseGate), re-credit the balance so closing that Planner still
    // matches its suppressed pause without disturbing any concurrent real kReasonEditor pause.
    bool on_planner_deactivate_handoff()
    {
        auto it = suppressed.find(kReasonEditor);
        if (it == suppressed.end() || it->second <= 0)
            return false;
        if (--it->second <= 0)
            suppressed.erase(it);
        resumes_matched++;
        planner_handoff_suppressed = true;
        return true;
    }

    bool on_planner_reactivate_handoff(bool resuming_from_editor)
    {
        if (!planner_handoff_suppressed)
            return false;
        planner_handoff_suppressed = false;
        if (!resuming_from_editor)
            return false;
        suppressed[kReasonEditor]++;
        return true;
    }

    // BUG-2034: When City Planner's kReasonEditor (0x04BF38A6) pause was suppressed across a
    // Planner -> Editor handoff, GameCiv_Update (0x00CFE36E) sees mPauseFlags == 0 on Editor -> Civ
    // return and fires a real Pause(0x04BF38A7) that CivGame_EditorReturn skips resuming in state 7
    // because previous mode +0xB8 == 0x00DBDBA1. Track that exact pause so civ_arrival::unpause_tick
    // resumes it cleanly once CivGame_EditorReturn reaches state 10 (even when City Planner reopens).
    bool on_civ_editor_return_pause(uint32_t reason, uint32_t canonical_ret)
    {
        if (reason == kReasonGameplay && canonical_ret == kEp1CivUpdatePauseRet && planner_handoff_suppressed) {
            civ_editor_return_pause_leaked = true;
            return true;
        }
        return false;
    }

    bool consume_civ_editor_return_pause(bool planner_open)
    {
        if (!civ_editor_return_pause_leaked)
            return false;
        civ_editor_return_pause_leaked = false;
        if (!planner_open)
            planner_handoff_suppressed = false;
        return true;
    }

    void on_gameplay_resume_passed(int remaining_real)
    {
        if (remaining_real <= 0)
            civ_editor_return_pause_leaked = false;
    }

    void on_leave_civ_editor_cycle()
    {
        civ_editor_return_pause_leaked = false;
    }

    void clear_all()
    {
        suppressed.clear();
        planner_handoff_suppressed = false;
        civ_editor_return_pause_leaked = false;
    }
};

// The Civ and colony planners both hold the edited city during object removal.
template <class ReadOwner>
inline bool planner_city_owns(uint32_t noun, const void* city, ReadOwner read_owner)
{
    // EP1 reads the building owner at 0xBCEA10 and writes the turret owner at 0xBD24B8.
    if (spacelogic::is_colony_building_noun(noun))
        return city && read_owner(0x1F0u) == city;
    return noun == spacelogic::kTurretNoun && city && read_owner(0x688u) == city;
}

// VA-P0-02: Tribe Village Planner target health (Main Hut destruction sets cTribe+0x556 mAbandoned = 1
// without calling RemoveNoun on the tribe itself).
inline bool should_exit_tribe_planner(bool tribe_listed, uint8_t abandoned)
{
    return !tribe_listed || abandoned != 0;
}

// VA-P0-04: Safe release decision for cCommManager::ReleaseSelected (EP1 0x00AEA7D0).
// ReleaseSelected unconditionally decrements cm->mVec end even when ev is not in mVec; only call it
// when ev is verified to be a member of cm->mVec, otherwise clear [cm+0x20] and call ev->Release().
enum class CommReleaseMode : uint8_t { None = 0, ReleaseSelected = 1, ClearAndRelease = 2 };

inline CommReleaseMode decide_comm_release(bool has_ev, bool in_mvec, bool still_selected)
{
    if (!has_ev)
        return CommReleaseMode::None;
    if (in_mvec)
        return CommReleaseMode::ReleaseSelected;
    return still_selected ? CommReleaseMode::ClearAndRelease : CommReleaseMode::None;
}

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
