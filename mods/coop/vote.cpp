// The evolution vote and the editors of the coop core (B2 of 0.7.15: moved out of coop.cpp, docs/audit-0.7.15/core.md
// CORE-2): the host's editor request waits for a vote (or opens at once with offers, BUG-0516), action votes, the
// Cell -> Creature switch vote (BUG-0315), the guest's own editor (build, open, submit, hold), the editor hooks
// (SelectUI, StageMsg, Submit, BlockingErrors, CreatureGame / Simulator messages, CellToCreature), what makes the game
// busy for a share (game_busy, save_blocker) and the editor-pending flag (BUG-0920). The MSG_VOTE handler is in the
// session callbacks.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "net/buffer.h"
#include "rivals_logic.h"
#ifndef VOTE_WIRE_ONLY
#include "i18n.h"
#endif

namespace coop_core {

// Portable MSG_VOTE wire codec (BUG-1975 / BUG-2157).
struct VoteMsg {
    bool active = false;
    uint8_t left = 0;
    std::string text;
    bool has_editor = true;
    uint32_t editor = 0;
    bool has_flags = true;
    uint8_t flags = 0;
    bool has_round = true;
    uint32_t round = 0;
    bool has_next_stage = true;
    uint8_t next_stage = (uint8_t)rivals::Stage::None;

    void write(net::Writer& w) const
    {
        w.u8(active ? 1u : 0u);
        w.u8(left);
        w.str8(text);
        if (has_editor) {
            w.u32(editor);
            if (has_flags) {
                w.u8(flags);
                if (has_round) {
                    w.u32(round);
                    if (has_next_stage)
                        w.u8(active ? next_stage : (uint8_t)rivals::Stage::None);
                }
            }
        }
    }

    bool read(net::Reader& r)
    {
        *this = VoteMsg{};
        active = r.u8() != 0;
        left = r.u8();
        text = r.str8();
        if (!r.ok())
            return false;
        has_editor = r.left() >= 4;
        editor = has_editor ? r.u32() : 0;
        has_flags = has_editor && r.left() >= 1;
        flags = has_flags ? r.u8() : 0;
        has_round = has_flags && r.left() >= 4;
        round = has_round ? r.u32() : 0;
        has_next_stage = has_round && r.left() >= 1;
        next_stage = has_next_stage ? r.u8() : (uint8_t)rivals::Stage::None;
        return r.ok();
    }
};

#ifndef VOTE_WIRE_ONLY
inline uint8_t resolve_vote_next_stage(bool active, bool has_explicit_next_stage, uint8_t explicit_next_stage,
                                       uint32_t mode, bool is_tribe_civ_editor, bool is_civ_ship_editor,
                                       const std::string& text)
{
    if (!active)
        return (uint8_t)rivals::Stage::None;
    if (has_explicit_next_stage) {
        return explicit_next_stage < (uint8_t)rivals::kStages
                   ? explicit_next_stage
                   : (uint8_t)rivals::Stage::None;
    }
    if (explicit_next_stage < (uint8_t)rivals::kStages)
        return explicit_next_stage;
    if (mode == rivals::kModeTribe && is_tribe_civ_editor)
        return (uint8_t)rivals::Stage::Civ;
    if (mode == rivals::kModeCiv && is_civ_ship_editor)
        return (uint8_t)rivals::Stage::Space;
    // Legacy 0.8.15 host fallback (no trailing next_stage field): match English or any supported locale sentence.
    auto has = [&](const char* en) {
        if (text.find(en) != std::string::npos)
            return true;
        for (int l = 0; l < (int)i18n::Lang::Count; ++l) {
            const char* loc = i18n::tr_lang((i18n::Lang)l, en);
            if (loc && *loc && text.find(loc) != std::string::npos)
                return true;
        }
        return false;
    };
    if (has(" wants to move on to the Creature stage") || text.find("Creature stage") != std::string::npos)
        return (uint8_t)rivals::Stage::Creature;
    if (has(" wants to move on to the Tribe stage") || text.find("Tribe stage") != std::string::npos)
        return (uint8_t)rivals::Stage::Tribe;
    if (has(" wants to move on to the Civilization stage") || text.find("Civilization stage") != std::string::npos ||
        text.find("evolve (Tribe)") != std::string::npos)
        return (uint8_t)rivals::Stage::Civ;
    if (has(" wants to move on to the Space stage") || text.find("Space stage") != std::string::npos)
        return (uint8_t)rivals::Stage::Space;
    return (uint8_t)rivals::Stage::None;
}

// Mirrors coop.cpp ui_world_line() vote banner rendering in the local language.
inline std::string format_vote_banner(const std::string& host_name, uint8_t next_stage, const std::string& fallback_text,
                                      bool rivals_on, rivals::StageMode next_mode, int ready, int total, int left)
{
    char b[256];
    char rdy[48];
    snprintf(rdy, sizeof rdy, i18n::tr("ready %d/%d"), ready, total);
    const char* sec = i18n::tr("s");
    if (next_stage < rivals::kStages) {
        rivals::Stage s = (rivals::Stage)next_stage;
        const char* stg = i18n::tr(rivals::stage_name(s, false), rivals::stage_name(s, true));
        if (rivals_on) {
            snprintf(b, sizeof b, "%s -> %s [%s] - %s - %d %s", host_name.c_str(), stg,
                     i18n::tr(rivals::mode_name(next_mode, false), rivals::mode_name(next_mode, true)),
                     rdy, left, sec);
        } else {
            snprintf(b, sizeof b, "%s -> %s - %s - %d %s", host_name.c_str(), stg, rdy, left, sec);
        }
    } else {
        snprintf(b, sizeof b, "%s - %s - %d %s", fallback_text.c_str(), rdy, left, sec);
    }
    return b;
}

struct VoteStartNotices {
    std::string initiator_msg;
    std::string peer_msg;
    bool open_ui = true;
};

// BUG-2260: split initiator vs peer vote start notices and keep post-Cell landfall arrival waits quiet.
inline VoteStartNotices make_vote_start_notices(const std::string& text, bool arrival, bool arrival_quiet_fix)
{
    if (arrival && arrival_quiet_fix) {
        std::string msg = i18n::tr("Waiting for teammates to arrive in Creature...");
        return {msg, msg, false};
    }
    return {text + i18n::tr(" (waiting for other players...)"),
            text + i18n::tr(": press I'm ready (F9)"),
            true};
}
#endif // VOTE_WIRE_ONLY

} // namespace coop_core

#if !defined(VOTE_PURE_ONLY) && !defined(VOTE_WIRE_ONLY)
#include <unordered_map>

#include "tribe_editors.h"
#include "busy_model.h"
#include "coop_state.h"
#include "lifecycle.h"
#include "own_progress.h"
#include "own_world.h"
#include "modsdk_hooks.h"
#include "revive.h"
#include "arrival_rule.h"
#include "designs.h"
#include "civ_editors.h"
#include "history.h"
#include "parts.h"
#include "rivals.h"
#include "tribe.h"
#include "cell_rivals_logic.h"
#include "world_id.h"

namespace coop_core {

struct VoteStuckAsked {
    double at = -100.0;
    uint32_t join_serial = 0;
};
static std::unordered_map<uint8_t, VoteStuckAsked> g_vote_stuck_asked;

// WP-R1 (BUG-0794 / BUG-1749 / BUG-2157): target stage of an active stage-transition vote (rivals::Stage::None if none).
// Host sets g_vote_next_stage directly from mode/editor and carries it on MSG_VOTE so guests in any locale render locally.
static uint8_t g_vote_next_stage = (uint8_t)rivals::Stage::None;
static bool g_vote_has_next_stage = false;
bool tribe_civ_editor(uint32_t id);

uint8_t vote_next_stage()
{
    return resolve_vote_next_stage(g_vote.active, g_vote_has_next_stage, g_vote_next_stage, g_mode,
                                   g_mode == modes::kTribe && tribe_civ_editor(g_vote.editor),
                                   g_mode == modes::kCiv && g_vote.editor == designs::kShipEditor,
                                   g_vote.text);
}

// Civilization and Space editors change designs (buildings, vehicles, ships, the anthem), not the
// species: the vote and the notices say so (until 2026-10-23 a house design "evolved the species")
bool design_stage(uint32_t m) { return m == modes::kCiv || m == modes::kSpace; }
void add_beacon(const net::Vec3& p, const std::string& text, double seconds, uint32_t argb);

// Phase events of the host. The species is shared: when the host comes back from an editor
// (evolution inside a stage) or starts a new stage, every guest gets the new world at once.
using BlockingErrors_t = uint32_t*(SK_THISCALL*)(void*, uint32_t*, void*, void*, int);
typedef void(SK_CDECL* CellToCreature_t)();
typedef void(SK_CDECL* CellStageEnd_t)();
typedef void(SK_CDECL* SelectUI_t)(void*, void*, void*, uint32_t, float);
using SimMsg_t = int(SK_THISCALL*)(void*, uint32_t, void*);
typedef bool(SK_THISCALL* StageMsg_t)(void*, uint32_t, void*);
using Submit_t = bool(SK_CDECL*)(void*);

static uint32_t g_last_stage = 0;  // last stage the local player played
static bool g_was_in_editor = false;

Vote g_vote;
// BUG-0043: a vote ends with its stage, its world and its session (its action or editor request is
// dropped, not run later on a freed civilization or in another save). `coop.fix core.vote_scope off`
// restores the old behaviour (tests).
static bool g_vote_scope_fix = true;
COOP_FIX_UNSAFE("core.vote_scope", "BUG-0043", g_vote_scope_fix, "core: a vote ends with its stage, world and session");
// BUG-0234: a guest takes the editor id also from the message that ends a vote: a cancelled vote
// (drop_vote) ends with 0 and opens no own editor; a passed one (finish_vote) ends with its id.
// Off: the id only from "on" messages, every ended vote opened the guest's editor (0.7.3.0).
static bool g_vote_drop_editor_fix = true;
COOP_FIX("core.vote_drop_editor", "BUG-0234", g_vote_drop_editor_fix, "core: a cancelled vote opens no guest editor");
// BUG-0234: a guest's own editor still due from a vote is forgotten when the session ends (it
// opened offline after a Leave or a lost host)
static bool g_own_editor_end_fix = true;
COOP_FIX("core.own_editor_end", "BUG-0234", g_own_editor_end_fix, "core: a guest's pending own editor ends with the session");
// BUG-0420: the host's evolution vote reached a guest that plays another world (MSG_VOTE was not world-gated): its vote
// screen opened and, at the end, the evolution editor of the guest's own creature in its own world. Off: as 0.7.10.
static bool g_vote_world_fix = true;
COOP_FIX("core.vote_world", "BUG-0420", g_vote_world_fix, "core: a guest in another world gets no vote screen and no editor from the host's vote");
static bool g_vote_reset_fix = true;
COOP_FIX("core.vote_reset", "BUG-1960", g_vote_reset_fix, "core: clear guest Ready after a stage mode change");
static bool g_vote_ready_fix = true;
COOP_FIX("core.vote_ready", "BUG-1957", g_vote_ready_fix, "core: show the guest who asked for a superweapon as ready");
static VoteStats g_vote_stats;
static bool g_vote_is_action_remote = false;
static bool g_vote_is_sw_remote = false;
bool g_vote_bypass = false;
CALL_GUARD("coop.vote_bypass", g_vote_bypass); // BUG-1047
static bool g_vote_opened_ui = false; // the vote opened the co-op window: it closes again afterwards
double g_vote_last_send = 0;
static Submit_t o_Submit;
void set_ready(bool on);

std::function<void()> g_vote_action; // a vote for something else than an editor (a superweapon ...)
std::string g_vote_done = "Evolution starts";

// BUG-0315 (docs/09-coop-design.md 9.3): the host's click on History's check at the end of the Cell stage started the
// Creature stage at once (0xE62440, SporeCoop::CellStage_ToCreature) and the guests were pulled after it; only the first
// Creature editor waited for a vote. On: in a session the host's switch waits for a vote ("wants to move on to the
// Creature stage"); when it passes, the game's own switch runs; the first Creature editor's vote that follows counts
// every guest that has arrived in the host's Creature world as ready (they voted already). A guest's own click on the
// check in the host's Cell world does not take it to Creature alone: during the vote it is its "I'm ready". Off: as
// in 0.7.10. A session setting later (docs/plan-0.7.12.md F3).
bool g_switch_vote_fix = true;
COOP_FIX("core.switch_vote", "BUG-0315", g_switch_vote_fix, "core: the host's Cell -> Creature switch (History's check) waits for a vote of everybody");
double g_switch_passed_at = -1000; // host: the switch vote passed (the arrival vote follows within 300 s)

// BUG-0516: the host's evolution in the Creature stage (the mating call's request, tag +0x90 0x64AA168) waited for
// every guest's ready (the vote, at most 60 s) although no world reload follows it since BUG-0508. On: the host's
// editor opens at once (no vote); every guest in the host's world gets an offer for 90 s: the co-op window opens with
// "Evolve now" (the ready button), which opens the guest's own editor when its stage has settled (own_editor_tick, as
// after a vote); a guest that does not take it plays on (the host in an editor counts as away, BUG-0205) and can evolve
// at its nest later. Stage starts (the first Creature editor, Creature -> Tribe), Cell and the design stages keep the
// vote. Off: the vote as in 0.7.10. A session setting later (docs/plan-0.7.12.md F3).
bool g_editor_now_fix = true;
// F5 (BUG-0769): the session setting creature.mode = host (everybody plays the host's creature) is in force here
bool host_creature_mode() { return settings::get(settings::kCreatureMode) == 1; }
static bool g_host_mode_vote_fix = true;
COOP_FIX("core.host_mode_vote", "BUG-1503", g_host_mode_vote_fix,
         "core: with creature.mode host the end of the Creature stage still waits for the vote, and a guest playing "
         "its own world elsewhere can evolve there");
// BUG-0920: an editor request the mod took and will never submit (evo_flag_tick clears the game's flag at once)
bool g_evo_flag_refused = false;
COOP_FIX("core.editor_now", "BUG-0516", g_editor_now_fix, "core: the host's Creature evolution editor opens at once; each guest gets an Evolve now offer instead of the ready vote");
// BUG-1085: core.editor_now keyed on the request's tag +0x90 == 0x64AA168, taken for the mating call's. It is the
// stage-end editor's (CreatureGame_HandleMessage 0xD42E50 on 0x4471C60 with +0xDE set, which only the Timeline's evolve
// button sets: Creature -> Tribe, docs/re/creature.md#creature-mating-call); the mating editor is 0xD3C650 with tag
// 0x12191CA (also the tag of the first Creature editor after Cell, 0xFD4902BD, which BUG-0315's arrival vote owns). So
// Creature -> Tribe went on without the vote (the guests got a pointless "Evolve now") and every mating evolution waited
// for it, the reverse of docs/09-coop-design.md 9.3. On: the mating request (0x12191CA, not the landfall editor, not
// right after the switch vote) opens at once with offers; the stage-end request (0x64AA168) is a stage start: the host's
// waits for the vote "wants to move on to the Tribe stage", a guest's in the host's Creature world is refused (its I'm
// ready during that vote) and never takes that guest to Tribe alone. Off: as 0.7.13 (keyed on 0x64AA168, a guest's
// stage-end request reaches its game).
static bool g_editor_tag_fix = true;
COOP_FIX("core.editor_now_tag", "BUG-1085", g_editor_tag_fix, "core: Creature: the mating evolution opens at once with offers, the stage-end editor (Creature -> Tribe) waits for the vote and a guest cannot start it alone");
// BUG-1569 (Discord Kundir, 2026-11-25): the stage-end button sets a native stage-end flag before SubmitEditorRequest:
//   * Creature: cCreatureModeStrategy +0xDE = 1 (0x00D2C709, before tag 0x64AA168); checked on exit from ANY Creature
//     editor at 0x00D4525C -> switches straight to Tribe even after a normal mating editor (tag 0x12191CA).
//   * Tribe:    cTribeUI +0x28 = 1 (0x00CD2202, before City Hall editor 0x99E92F05).
//   * Civ:      GameCiv +0x28 = 1 (0x00CF5A56, before Spaceship editor 0x96B24187).
// When h_Submit refuses a stage-end request (own progress hold, guest refusal, creature.mode host), drop_vote cancels a
// stage-end vote, or an ordinary in-stage editor is submitted, clear the stuck stage-end flag so a later normal editor
// cannot advance the stage unexpectedly. Off (`coop.fix core.stage_end_flag_clear off`): flag stays set (0.8.1).
static bool g_stage_end_flag_fix = true;
COOP_FIX("core.stage_end_flag_clear", "BUG-1569", g_stage_end_flag_fix,
         "core: clear stuck Creature/Tribe/Civ stage-end transition flags (+0xDE / +0x28) when a stage-end request is refused, dropped, or followed by an in-stage editor");
// BUG-1579: in Rivals stages, players evolve and customize outfits/designs independently; never start or force a shared
// Together-mode Outfitter or in-stage evolution vote on rivals (keep stage-advance votes only when explicitly configured).
static bool g_rivals_no_outfitter_vote_fix = true;
COOP_FIX("rivals.no_outfitter_vote", "BUG-1579", g_rivals_no_outfitter_vote_fix,
         "vote: never start or force a shared Outfitter or in-stage evolution vote in Rivals stages");
static bool g_vote_stage_end = false;
// BUG-1798, BUG-1946: the Civ caller identifies a superweapon explicitly, independent of names and translations.
static bool g_vote_superweapon = false;
static bool g_vote_start_fix = true;
COOP_FIX("core.vote_start", "BUG-1946", g_vote_start_fix, "core: Start now cannot overrule a superweapon vote");

bool can_start_vote_now()
{
    return g_sess.role() == net::Role::Host && g_vote.active && !(g_vote_start_fix && vote_is_superweapon());
}

void start_vote_now()
{
    if (can_start_vote_now())
        finish_vote("the host started it");
}

static uint8_t* stage_end_flag_ptr(uint32_t mode)
{
    const char* sym = nullptr;
    uintptr_t off = 0;
    if (mode == modes::kCreature) {
        sym = "App::cCreatureModeStrategy::Get";
        off = 0xDE;
    } else if (mode == modes::kTribe) {
        sym = "SporeCoop::cTribeUI_Get";
        off = 0x28;
    } else if (mode == modes::kCiv) {
        sym = "SporeCoop::GameCiv_Get";
        off = 0x28;
    } else {
        return nullptr;
    }
    uintptr_t get = H->sym(sym);
    if (!get)
        return nullptr;
    void* obj = skg::cdecl_call<void*>(get);
    const size_t need = (mode == modes::kTribe) ? 2u : 1u;
    if (!obj || !skg::readable((uint8_t*)obj + off, need))
        return nullptr;
    return (uint8_t*)obj + off;
}

int stage_end_flag_now()
{
    uint8_t* p = stage_end_flag_ptr(game::mode_id());
    if (!p)
        return -1;
    if (game::mode_id() == modes::kTribe)
        return (int)(p[0] || p[1]);
    return (int)*p;
}

static void clear_stage_end_flag(uint32_t mode, const char* why)
{
    if (!g_stage_end_flag_fix)
        return;
    uint8_t* p = stage_end_flag_ptr(mode);
    if (!p)
        return;
    // Audit #302 P0 #5: clear BOTH cTribeUI +0x28 (City Hall) and +0x29 (Vehicle) in Tribe.
    bool had = (mode == modes::kTribe) ? (p[0] != 0 || p[1] != 0) : (p[0] != 0);
    if (!had)
        return;
    p[0] = 0;
    if (mode == modes::kTribe)
        p[1] = 0;
    g_vote_stats.stage_end_flags_cleared++;
    LOG("evolution: cleared stuck %s stage-end flag (%s, BUG-1569, %u)", modes::mode_name(mode), why,
        g_vote_stats.stage_end_flags_cleared);
}

// Audit #316 #3: unwind Civ Advance-to-Space (kCiv + kShipEditor 0x96B24187) pause/input-lock/camera/flag
// state set by CVG_UnlockUFO (0x00CFDC0F) and 0x00CF5A20 when the request is refused or the vote is dropped.
// Matches native unwinders at EP1 0x00CF4650..0x00CF469F and 0x00CFC9DF..0x00CFCA2C.
constexpr uintptr_t kSimCameraMgrGetVA = 0x00B3D380u;
constexpr uintptr_t kCreatureResetStateVA = 0x00C02D80u;

int pause_reason_count(uint32_t reason);

static void unwind_civ_ship_launch(const char* why, bool clear_stage_flag = true)
{
    if (game::mode_id() != modes::kCiv)
        return;
    if (clear_stage_flag)
        clear_stage_end_flag(modes::kCiv, why);
    uintptr_t tm_get = H->sym("Simulator::cGameTimeManager::Get");
    uintptr_t tm_res = H->sym("Simulator::cGameTimeManager::Resume");
    if (void* tm = tm_get ? skg::cdecl_call<void*>(tm_get) : nullptr) {
        // Retail EP1 CVG_UnlockUFO (0x00CFDC0F) and 0x00CF5A1D only pause 0x4BF38A6 (never 0x4BF38A8 Spacebar pause).
        if (tm_res && pause_reason_count(0x4BF38A6u) > 0)
            skg::thiscall<int>(tm_res, tm, 0x4BF38A6u);
    }
    uintptr_t im_get = H->sym("Simulator::cGameInputManager::Get");
    if (void* im = im_get ? skg::cdecl_call<void*>(im_get) : nullptr) {
        if (skg::readable((uint8_t*)im + 0x110, 4)) {
            int& lock = skg::field<int>(im, 0x110);
            if (lock > 0)
                lock--;
        }
    }
    if (clear_stage_flag) {
        if (uintptr_t cm_get = H->rebase(kSimCameraMgrGetVA); cm_get && skg::readable((const void*)cm_get, 6)) {
            const auto* cb = (const uint8_t*)cm_get;
            if (cb[0] == 0xA1 && cb[5] == 0xC3) {
                if (void* cm = skg::cdecl_call<void*>(cm_get); cm && skg::readable((uint8_t*)cm + 0x364, 1))
                    skg::field<uint8_t>(cm, 0x364) = 1;
            }
        }
        if (uintptr_t f = H->sym("SporeCoop::CreatureEvolutionPending_flag"); f && skg::readable((void*)f, 1))
            *(uint8_t*)f = 0;
        g_evo_flag_refused = true;
    }
    LOG("evolution: unwound Civ Advance-to-Space pause/input%s state (%s)",
        clear_stage_flag ? "/camera/flag" : " refcount", why);
}

// Audit #280 VA-P1-23: cleanly exit avatar BT 0x02D852F0 (kMating) / 0xD23FE7CA (kMatingAtNest)
// when a Creature mating request is rerouted to own-editor or refused under creature.mode host.
static void exit_avatar_mating_bt(const char* why)
{
    if (game::mode_id() != modes::kCreature)
        return;
    void* av = game::avatar();
    if (!av || !skg::readable(av, 0x167C))
        return;
    uint8_t* br = skg::field<uint8_t*>(av, 0xB4C);
    uint32_t node = (br && skg::readable(br, 0x1DC)) ? skg::field<uint32_t>(br, 0x1D8) : 0u;
    uint32_t flags = skg::field<uint32_t>(av, 0xB58);
    int mate_cnt = skg::field<int>(av, 0x1678);
    const bool in_mating = (node == 0x02D852F0u || node == 0xD23FE7CAu || mate_cnt > 0 || (flags & 0x50u) != 0);
    if (!in_mating)
        return;
    // Clear creature target (+0xE7C) via vtable +0x84 (same as BT_MateExit 0x00D6CBF9) so BT_MateTick exits cleanly.
    if (skg::readable(av, 4)) {
        void* vt = *(void**)av;
        if (vt && skg::readable((uint8_t*)vt + 0x84, 4))
            skg::vcall<void>(av, 0x84 / 4, (void*)nullptr, 0, 0);
    }
    if (br && skg::readable(br, 0x1C8)) {
        if (uintptr_t clr = H->sym("SporeCoop::BT_ClearStimulus"))
            skg::thiscall<void>(clr, br + 8, 8u, 0u);
    }
    skg::field<uint32_t>(av, 0xB58) &= ~(0x10u | 0x40u);
    if (uintptr_t rs = H->rebase(kCreatureResetStateVA); rs && skg::readable((const void*)rs, 8)) {
        const auto* rb = (const uint8_t*)rs;
        if (rb[0] == 0x56 && rb[1] == 0x8B && rb[2] == 0xF1 && rb[3] == 0x8B)
            skg::thiscall<void>(rs, av, 0);
    }
    game::stop(av);
    LOG("evolution: exited avatar mating BT node %08X (%s)", node, why);
}
// BUG-1245 (players' video: the host's mating call, then a black screen for 25+ s on which the mating scene and the egg
// laying came again and again, 6 eggs): the Cell game asks for its editor after the mating scene; while the vote holds
// that request the avatar and the mate stay within the meeting distance, so the cell step's meeting 0xE78D10 played the
// mating, the egg laying and the request again every ~10 s (each refused by h_Submit: one vote per editor), and each
// round faded the picture in and out. On: as soon as the vote holds the host's Cell request, the mate G+0x51D4 is no
// longer the mate (its index forgotten, the cell stays; given back when the vote is dropped and the stage goes on), so
// the scene plays once (BUG-1245).
static uint32_t g_held_mate = 0;     // the mate taken out while the vote holds (0: none)
// BUG-1263 (the players' video: "a black screen for 25+ s" after the host's mating call in Cell): the host's Cell
// evolution (the request after the egg laying, 0xE72AC0) waited for the vote while the game had already faded its picture
// out, so the host saw one black picture until every guest pressed I'm ready (up to 60 s). The vote gave the guests
// nothing: it opens no editor for them in Cell (docs/re/cell.md#cell-editor-vote-timing), a guest evolves through its own
// mating call, and after the host's editor a guest that plays the host's cell takes the new one in place either way
// (BUG-0508). On, with the session setting core.editor_now (the host's editor opens at once): the host's Cell request
// goes to the game at once (only the save / new-body holds), the guests get a notice; the Cell -> Creature switch keeps
// its vote (BUG-0315). Off, or that setting off: the vote of 0.7.15 (cell.vote_mate keeps its round single).
static bool g_cell_now_fix = true;
COOP_FIX("cell.editor_now", "BUG-1263", g_cell_now_fix,
         "cell: the host's Cell evolution editor (its mating call) opens at once, the others get a notice (the vote kept the host's screen black up to 60 s)");
static unsigned g_cell_now = 0; // tests (coop.vote): the host's Cell editors opened without a vote
unsigned cell_editor_now_count() { return g_cell_now; }
// BUG-1265 (evo_screens_cell_one, creature.mode host: one creature for everyone, only the host evolves): a guest's own
// mating call in Cell is refused at h_Submit, but its mate G+0x51D4 stayed next to its cell, so the cell step's meeting
// 0xE78D10 played the mating scene, the egg laying with the game's fade and the refused request again every ~10 s: the
// guest's screen went black again and again (the loop of BUG-1245 on a refused request). Forgetting the mate only at the
// refusal ended the loop but left the guest's picture black (the fade of the egg laying is undone only by an editor's
// return or the next round, lab 20261118-142112: 36 s). On: in that mode a guest's mate is forgotten as soon as its
// mating call brings it (cellsync::forget_mate, every frame from evo_flag_tick, outside the game's own call chain), so
// no mating scene, egg or fade starts, and the guest reads why; a request that still comes is refused and its mate
// forgotten too. Off: the meetings go on (0.7.15).
static bool g_refused_mate_fix = true;
COOP_FIX("cell.refused_mate", "BUG-1265", g_refused_mate_fix,
         "cell: creature.mode host: a guest's mating call brings no mating round (its mate is forgotten): no mating scene, egg and black fade every 10 s");
static bool g_refused_mate_due = false;
static unsigned g_refused_mates = 0; // tests (coop.vote)
unsigned refused_mates_count() { return g_refused_mates; }
static unsigned g_vote_mates_held = 0; // tests (coop.vote)
unsigned vote_mates_held() { return g_vote_mates_held; }
// BUG-1245 (the same class: the host's game black behind a vote that holds its editor request): the first Creature
// editor after the switch vote (the landfall editor FD4902BD, BUG-0315's arrival vote) waited up to 60 s for every guest
// to arrive in the host's Creature world; a guest still receiving the world over a slow link kept the host's screen
// black (with the co-op window) for the whole 60 s (lab evo_screens_switch_slow, host 0-60 s black). Since BUG-1240
// (core.own_editor_arrival) a guest on its way keeps its own editor due and opens it after its arrival, so the host's
// editor need not wait for it. On: the arrival vote does not wait for a guest that is still on its way and has that
// fix (its creature family minor >= 1, net/messages.def); it ends as soon as the guests that arrived are ready. Off, or
// an older guest: waited for (BUG-1245).
static unsigned g_arrival_not_waited = 0; // tests (coop.vote): arrival votes that did not wait for a guest on its way
static int g_arrival_onway_last = 0;
unsigned arrival_not_waited() { return g_arrival_not_waited; }
// BUG-1336: BUG-1245 waited for no guest on its way at all, and every guest is on its way when the host's landfall
// editor asks (the host's share of its Creature world starts only after the host's entry; since BUG-1269 the host also
// enters ~4 s after the vote): the first Creature editor's vote ended at once in every switch, each guest got its own
// arrival editor later and the party no longer evolved together (lab 20261119-214823: leave_avatar_cell,
// legless_guest, parts_transition, `1 player(s) on their way ... not waited for` 0.0 s after the vote's start; 0.7.15:
// `ready 2/2 after 9.5 s`). On: a guest on its way is waited for while its arrival is quick: its share not out yet
// or still being sent for at most arrival_rule::kSendWait s of the vote (the host's save and a transfer over a normal
// link take ~5 s), or out and acknowledged within arrival_rule::kLoadWait s (it loads the world, ~5 s); a guest in its
// own editor is not (BUG-1239), nor one whose share is still on a slow link after kSendWait (BUG-1245: the host's
// picture stays black behind the vote, evo_screens_switch_slow). Off: BUG-1245 as it was (no guest on its way waited for).
static bool g_arrival_wait_fix = true;
COOP_FIX("core.arrival_wait", "BUG-1336", g_arrival_wait_fix,
         "core: the host's first Creature editor waits for a guest that arrives quickly (the party evolves together); not for a slow link");
// BUG-2260 (W1B1-15): the landfall Creature editor right after a passed Cell -> Creature switch vote is an arrival
// wait (arriving guests are auto-marked ready by BUG-0315), not a second vote: do not force F9 open and post clear
// arrival-wait text instead of "<host> wants to evolve (Creature): press I'm ready (F9)".
static bool g_arrival_quiet_fix = true;
COOP_FIX("vote.arrival_quiet", "BUG-2260", g_arrival_quiet_fix,
         "vote: keep the post-Cell landfall Creature editor arrival wait quiet (no forced F9 popup or second-vote prompt)");
constexpr uint8_t kVoteArrival = 16; // MSG_VOTE flags bit (older guests ignore unknown flag bits)
static unsigned g_arrival_waited = 0; // tests (coop.vote): arrival votes that waited for a guest on its way
static int g_arrival_waiting_last = 0;
unsigned arrival_waited() { return g_arrival_waited; }

// the guest takes its own landfall editor after a late arrival (BUG-1240): its build announces creature 1.1 or newer
static bool peer_takes_arrival_editor(uint8_t id)
{
    bool has = false;
    std::vector<net::FamilyRev> fam;
    if (!g_sess.peer_families(id, has, fam) || !has)
        return false;
    for (auto& f : fam)
        if (f.family == 3 && f.rev == 1 && f.minor >= 1) // creature (net/messages.def)
            return true;
    return false;
}
static uint32_t g_offer_editor = 0;   // guest: the editor of the host's offer (0 = none)
static double g_offer_until = 0;
static bool g_offer_opened_ui = false;
static double g_offer_received_at = 0.0; // BUG-2026: 0.5 s click-through guard after kVoteOffer arrival
static uint32_t g_own_editor_due = 0;
static double g_own_editor_due_at = 0;
static double g_own_editor_due_first = 0; // (BUG-0404: the 90 s may be pushed by pauses, not past 300 s)
static std::function<void()> g_vote_action_due;
static bool g_cellswitch_after_quit;    // tests (coop.cellswitch quit): h_SimMsg calls the switch after the quit
static void SK_CDECL h_CellToCreature();
static void SK_CDECL h_CellStageEnd();
void broadcast_offer(uint32_t editor, const std::string& text);
void offer_end(const char* why);

bool vote_is_action() { return g_vote.active && (g_vote_action != nullptr || g_vote_is_action_remote); }
bool vote_is_superweapon() { return g_vote.active && (g_vote_superweapon || g_vote_is_sw_remote); }

// BUG-1961: a departed guest's wallet disappears and a new player can reuse its id.
static bool g_vote_queue_fix = true;
COOP_FIX("core.vote_queue", "BUG-1963", g_vote_queue_fix, "civ: keep an approved superweapon until the game can fire it");
static bool g_vote_requester_fix = true;
COOP_FIX("core.vote_requester", "BUG-1961", g_vote_requester_fix, "civ: drop a superweapon when its requester leaves");

static bool same_requester(uint8_t id, uint32_t serial)
{
    auto it = g_remotes.find(id);
    return it != g_remotes.end() && it->second.join_serial == serial;
}

static void broadcast_vote_start_notice(const VoteStartNotices& n, uint8_t initiator)
{
    if (initiator == 0) {
        feed_kind(n.initiator_msg, "vote");
        chat_log("* " + n.initiator_msg);
        net::Writer w;
        w.str8(n.peer_msg);
        g_sess.broadcast_reliable(net::MSG_NOTICE, w, -1);
    } else {
        feed_kind(n.peer_msg, "vote");
        chat_log("* " + n.peer_msg);
        net::Writer w_peer;
        w_peer.str8(n.peer_msg);
        g_sess.broadcast_reliable(net::MSG_NOTICE, w_peer, initiator);
        net::Writer w_init;
        w_init.str8(n.initiator_msg);
        g_sess.send_reliable_to(initiator, net::MSG_NOTICE, w_init);
    }
}

// a vote whose result runs `action` (outside the frame) when everybody is ready (or time is up for non-superweapon votes)
static bool start_action_vote_impl(const std::string& text, const std::string& done, std::function<void()> action,
                                   uint8_t superweapon_requester, uint8_t next_stage)
{
    const uint8_t initiator = superweapon_requester == 0xFF ? 0 : superweapon_requester;
    if (g_vote.active || (g_vote_queue_fix && superweapon_requester != 0xFF && g_vote_action_due))
        return false;
    const bool guard_guest = g_vote_requester_fix && initiator != 0;
    const auto requester = guard_guest ? g_remotes.find(initiator) : g_remotes.end();
    if (guard_guest && requester == g_remotes.end())
        return false;
    if (modsdk_hooks::has_hooks(SC_HOOK_STAGE_VOTE)) {
        ScEvStageVote ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.vote_round = g_vote.round + 1u;
        ev.vote_flags = kVoteAction | (superweapon_requester != 0xFF ? kVoteSuperweapon : 0u);
        ev.target_editor = 0u;
        ev.active = 1u;
        ev.seconds_left = 60u;
        ev.is_host = 1u;
        ev.label = text.c_str();
        if (modsdk_hooks::dispatch(SC_HOOK_STAGE_VOTE, &ev) == SC_HOOK_BLOCK)
            return false;
    }
    g_vote = Vote{true, nullptr, H->time_seconds(), text, 60, 0u, game::mode_id(), modes::current_world()};
    g_vote_next_stage = next_stage < (uint8_t)rivals::kStages ? next_stage : (uint8_t)rivals::Stage::None;
    g_vote_has_next_stage = true;
    g_vote_superweapon = superweapon_requester != 0xFF;
    if (requester != g_remotes.end()) {
        g_vote.guest_requester = initiator;
        g_vote.requester_join = requester->second.join_serial;
        // A passed action can wait for a pause or cinematic. Its identity must outlive g_vote.
        g_vote_action = [initiator, serial = g_vote.requester_join, fire = std::move(action)] {
            if (same_requester(initiator, serial))
                fire();
            else
                LOG("superweapon dropped: the requester left before the action ran");
        };
    } else {
        g_vote_action = std::move(action);
    }
    g_vote_done = done;
    trace::line("vote", "start (action) '%s' players=%d initiator=%u sw=%d", text.c_str(), (int)g_sess.players().size(),
                (unsigned)initiator, (int)g_vote_superweapon);
    // GD-15 (BUG-1817): ONLY the initiating player starts Ready (prevents 1-second solo Guest superweapon launch in 2p).
    for (auto& p : g_sess.players())
        g_lobby.set_ready(p.id, p.id == initiator);
    g_lobby.dirty = true;
    broadcast_vote();
    VoteStartNotices vn = make_vote_start_notices(text, false, g_arrival_quiet_fix);
    broadcast_vote_start_notice(vn, initiator);
    g_vote_opened_ui = !coop_ui::is_open();
    coop_ui::open_for_vote();
    return true;
}

bool start_action_vote(const std::string& text, const std::string& done, std::function<void()> action,
                       uint8_t superweapon_requester)
{
    return start_action_vote_impl(text, done, std::move(action), superweapon_requester,
                                  (uint8_t)rivals::Stage::None);
}

void start_vote(void* req, const std::string& text)
{
    // BUG-1579: defensive guard: never start a shared Outfitter vote in a Rivals stage
    if (g_rivals_no_outfitter_vote_fix && req && skg::readable(req, 0x10) &&
        rivals::stage_is_rivals(rivals::stage_from_mode(game::mode_id())) &&
        designs::outfit_texts(game::mode_id(), skg::field<uint32_t>(req, 0xC))) {
        LOG("evolution: suppressed Outfitter vote in Rivals stage (BUG-1579)");
        return;
    }
    if (modsdk_hooks::has_hooks(SC_HOOK_STAGE_VOTE)) {
        const uint32_t req_ed = (req && skg::readable(req, 0x10)) ? skg::field<uint32_t>(req, 0xC) : 0u;
        ScEvStageVote ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.vote_round = g_vote.round + 1u;
        ev.vote_flags = 0u;
        ev.target_editor = req_ed;
        ev.active = 1u;
        ev.seconds_left = 60u;
        ev.is_host = 1u;
        ev.label = text.c_str();
        if (modsdk_hooks::dispatch(SC_HOOK_STAGE_VOTE, &ev) == SC_HOOK_BLOCK)
            return;
    }
    g_vote_action = nullptr;
    g_vote_superweapon = false;
    {
        uint32_t req_ed = req && skg::readable(req, 0x10) ? skg::field<uint32_t>(req, 0xC) : 0u;
        uint32_t cur_mode = game::mode_id();
        g_vote_done = designs::outfit_texts(cur_mode, req_ed) ? i18n::tr("Tribal Outfitter opens")
                      : design_stage(cur_mode)                ? i18n::tr("The editor opens")
                                                              : i18n::tr("Evolution starts");
    }
    if (req)
        skg::vcall<int>(req, 1); // AddRef: kept until the vote ends
    g_vote = Vote{true, req, H->time_seconds(), text, 60, req ? skg::field<uint32_t>(req, 0xC) : 0u,
                  game::mode_id(), modes::current_world()};
    {
        uint32_t vtag = req && skg::readable(req, 0x94) ? skg::field<uint32_t>(req, 0x90) : 0u;
        g_vote_next_stage = (uint8_t)rivals::Stage::None;
        if (g_vote.mode == modes::kCreature && vtag == kTagStageEnd)
            g_vote_next_stage = (uint8_t)rivals::Stage::Tribe;
        else if (g_vote.mode == modes::kTribe && tribe_civ_editor(g_vote.editor))
            g_vote_next_stage = (uint8_t)rivals::Stage::Civ;
        else if (g_vote.mode == modes::kCiv && g_vote.editor == designs::kShipEditor)
            g_vote_next_stage = (uint8_t)rivals::Stage::Space;
        g_vote_has_next_stage = true;
        g_vote_stage_end = g_vote_next_stage != (uint8_t)rivals::Stage::None;
    }
    // BUG-0315: the first Creature editor right after a passed switch vote: everybody voted for it already
    g_vote.arrival = g_switch_vote_fix && settings::on(settings::kSwitchVote) && req && g_vote.mode == modes::kCreature &&
                     H->time_seconds() - g_switch_passed_at < 300.0;
    if (g_vote.arrival)
        g_switch_passed_at = -1000;
    const VoteStartNotices vn = make_vote_start_notices(text, g_vote.arrival, g_arrival_quiet_fix);
    if (g_vote.arrival && g_arrival_quiet_fix)
        g_vote.text = vn.initiator_msg;
    trace::line("vote", "start '%s' editor=%s %s players=%d%s", g_vote.text.c_str(), trace::hex(g_vote.editor).c_str(),
                modes::mode_name(g_vote.mode), (int)g_sess.players().size(),
                g_vote.arrival ? " (after the switch vote: a guest that arrived is ready)" : "");
    for (auto& p : g_sess.players())
        g_lobby.set_ready(p.id, p.id == 0);
    g_lobby.dirty = true;
    broadcast_vote();
    broadcast_vote_start_notice(vn, 0);
    if (vn.open_ui) {
        g_vote_opened_ui = !coop_ui::is_open();
        coop_ui::open_for_vote();
    } else {
        g_vote_opened_ui = false;
    }
}

static SelectUI_t o_SelectUI;
static void SK_CDECL h_SelectUI(void* sel, void* a2, void* a3, uint32_t a4, float a5)
{
    uint32_t* flags = nullptr;
    void* obj = sel && !IsBadReadPtr(sel, 8) ? *(void**)((uint8_t*)sel + 4) : nullptr;
    void* cr = obj ? skg::vcall<void*>(obj, 0xC / 4, 0xD0036E08u) : nullptr; // cCreatureAnimal
    if (cr && !IsBadReadPtr((uint8_t*)cr + 0xE84, 4) && *(void**)((uint8_t*)cr + 0xE84) == nullptr) {
        flags = (uint32_t*)((uint8_t*)cr + 0xB58);
        if (!(*flags & 1))
            flags = nullptr;
    }
    size_t mark = game::swap_depth();
    if (flags) {
        game::swap_open(game::swap_undo_or32, flags, 1u, "selection flag"); // BUG-0110
        *flags &= ~1u;
        g_vote_stats.select_guards++;
    }
    o_SelectUI(sel, a2, a3, a4, a5);
    if (flags) {
        *flags |= 1u;
        game::swap_close(mark);
    }
}

static StageMsg_t o_StageMsg;
alignas(16) static uint8_t g_blank_e84[0x1000];
static bool SK_THISCALL h_StageMsg(void* self, uint32_t id, void* msg)
{
    void* patched[257];
    int n = 0;
    if (g_mode == modes::kCreature)
        for (void* c : game::puppets()) {
            void** e84 = (void**)((uint8_t*)c + 0xE84);
            if (n < 256 && !IsBadReadPtr(e84, 4) && *e84 == nullptr && game::noun_id(c) == 0x18EB45Eu) {
                *e84 = g_blank_e84;
                patched[n++] = c;
            }
        }
    // the two messages whose msg+4 is the creature read at 0xD48634 (cast with noun 0x18EB45E, 0xAC8010)
    if ((id == 0xD335362Cu || id == 0x60B4123u) && msg && !IsBadReadPtr(msg, 8)) {
        void* c = ((void**)msg)[1];
        void** e84 = c ? (void**)((uint8_t*)c + 0xE84) : nullptr;
        if (c && !IsBadReadPtr(c, 0xE88) && !IsBadReadPtr(*(void**)c, 0x24) && game::noun_id(c) == 0x18EB45Eu &&
            *e84 == nullptr) {
            *e84 = g_blank_e84;
            patched[n++] = c;
            g_vote_stats.stage_msg_other++;
        }
    }
    if (id == 0x60B4123u)
        social::g_stage_msg_win++; // BUG-0179 (tests)
    if (n)
        g_vote_stats.stage_msg_guards++;
    size_t mark = game::swap_depth(); // BUG-0110: a fault in the handler leaves no blank +0xE84 behind
    for (int i = 0; i < n; i++)
        game::swap_open(game::swap_undo_ptr_if, (uint8_t*)patched[i] + 0xE84, (uintptr_t)g_blank_e84, "blank +0xE84");
    size_t own = game::swap_depth() - mark;
    bool r = o_StageMsg(self, id, msg);
    game::swap_close(mark, own);
    for (int i = 0; i < n; i++) { // the handler may have destroyed nothing of ours: restore only our pointer
        void** e84 = (void**)((uint8_t*)patched[i] + 0xE84);
        if (!IsBadReadPtr(e84, 4) && *e84 == g_blank_e84)
            *e84 = nullptr;
    }
    return r;
}

// The own creature usually comes from the Creature Creator (My Creations) and may hold parts that
// are not in the stage editor's part list. The editor then marks that error (bit 5) as blocking
// when it loads the creature, and "done" only shows the error and stays in the editor (cancel
// works). In the own editor such parts are allowed: the bit is dropped from the blocking set
// (docs/re/creations.md 7).
static bool g_own_editor = false; // the own editor was requested and the player has not left it yet
static bool g_own_editor_charge_due = false; // BUG-0466: the own editor opened; its result charges once
static float g_own_editor_dna_before = -1.f; // BUG-1687 / vote.cpp: DNA at own-editor open so mid-editor gains are not charged
static bool g_own_editor_entered = false;    // Audit #316 P2 #3: latch g_own_editor_dna_before at kEditor/kEdit entry
// BUG-0811: a refused Submit cleared g_own_editor but left the price due (the next editor result without the evolution
// tag was charged as the own editor's), and the session end reset neither (the next editor of a later session waived the
// part-list error). The game's own Submit (0x5A92C0) always returns 1: only the mod's hook refuses (its test capture),
// so this is hardening. `coop.fix creations.own_editor_flags off`: as 0.7.11.
static bool g_own_editor_flags_fix = true;
COOP_FIX("creations.own_editor_flags", "BUG-0811", g_own_editor_flags_fix, "creature: a refused own editor request or the session end leaves no own-editor price or part waiver for a later editor");
// BUG-1308 (lab 20261119-095414 tribe_own_outfitter, 20261119-104136 own_editor_drop): a guest's own Tribal Outfitter
// (BUG-1272) and Civ outfitter (BUG-1275) open for its own creature, whose Creature Creator parts are not in the
// outfitter's part list either: "done" stayed in the editor. They are own editors too: the part-list error is waived
// while one of ours is on its way or open. Off: only the own Creature editor (0.7.15).
static bool g_own_outfit_parts_fix = true;
COOP_FIX("editors.own_outfit_parts", "BUG-1308", g_own_outfit_parts_fix,
         "tribe, civ: a guest's own outfitter for its own creation closes with Done (its Creature Creator parts are allowed, as in its own Creature editor)");
static BlockingErrors_t o_BlockingErrors;
static uint32_t* SK_THISCALL h_BlockingErrors(void* ed, uint32_t* out, void* res, void* model, int flag)
{
    uint32_t* r = o_BlockingErrors(ed, out, res, model, flag);
    bool outfit = !g_own_editor && g_own_outfit_parts_fix && (designs::own_outfitter_open() || civedit::own_outfit_open());
    if ((g_own_editor || outfit) && out && (out[0] & 0x20u)) {
        out[0] &= ~0x20u;
        g_vote_stats.part_list_waivers++;
        if (outfit && !g_vote_stats.outfit_part_waivers++)
            LOG("editors: our own outfitter's creation has parts outside its part list: allowed (BUG-1308)");
    }
    return r;
}

// BUG-0368: the creature stage's own evolution request (0xD42F2C) gives the editor the parts the
// species has collected (cPlayer +0x10E8, a cCollectableItems, at request +0x94); the palette shows a
// part locked only with that object (0x5C6820: null = every part available). The guest's own editor
// had none, so it offered every part. The guest's own request gets it too.

// the cPlayer's collected creature parts (cCollectableItems), or null
void* collected_parts()
{
    uintptr_t nouns = H->sym("Simulator::cGameNounManager::Get"), getp = H->sym("SporeCoop::cGameNounManager_GetPlayer");
    void* nm = nouns ? skg::cdecl_call<void*>(nouns) : nullptr;
    void* pl = nm && getp ? skg::thiscall<void*>(getp, nm) : nullptr;
    if (!pl || !skg::readable((char*)pl + 0x10E8, 4))
        return nullptr;
    return skg::field<void*>(pl, 0x10E8);
}

// BUG-0720 (class BUG-0431): every EditorRequest the mod builds comes from build_editor_request(), the
// fields the creature stage's own evolution request sets (CreatureGame_HandleMessage 0xD42E50, message
// 0x4471C60, docs/re/creations.md#creations-editor-request-builder): +0xC the editor, +0x10..+0x18 the
// species, +0x94 the collected parts (BUG-0368), the flags +0x34/+0x36/+0x37/+0x38/+0x39/+0x3B = 0 and
// +0x3C/+0x3D = 1 (the constructor 0x5A9140 leaves +0x39, +0x3B at 1 and +0x3C at 0), +0x70 the four
// consequence traits cPlayer +0x10FC..+0x1108, and +0x90 the evolution tag only for kEvolve. What the game
// does and the mod leaves out on purpose (the allow-list of the test, coop.editreq diff): +0x90 for the
// own editor (its price is charged by BUG-0466; with the tag the creature game applies an evolution of the
// world's species), the message 0x5D02A72 after Submit and the byte 0x1686AF0. Before (the switch off):
// open_own_editor and coop.vote editor set only +0xC, the key and +0x94.
static bool g_editor_request_fix = true;
COOP_FIX("creations.editor_request", "BUG-0720", g_editor_request_fix, "creature: the editor requests the mod builds (a guest's own editor, the test commands) carry the fields of the game's own evolution request (flags, consequence traits)");
// BUG-0756: the guest's own editor keeps the constructor's +0x39 = 1, +0x3B = 1, +0x3C = 0 (the edit-a-creation editor of
// 0.7.10: its red cross and the Save New / Replace / Don't Save dialog); the game's evolution values (0, 0, 1) gave
// it the evolution editor's UI, with no way to leave without the edit. cEditor::OnEnter (0x58FB8D..0x58FBEF) passes
// +0x39 to 0x5DCDC0 (windows 0x682102A/B hidden when 1, 0x55FDCA8 / 0x47BC958 enabled) and +0x3B to 0x5DCC80
// (window 0x90439D7C, the red cross, visible); +0x3C goes to 0x5BF1E0 with the species key. The rest of BUG-0720
// (the other flags, the consequence traits, +0x94) stays the game's. `coop.fix creations.own_editor_cancel off`:
// the evolution values (no cross). docs/re/creations.md#creations-own-editor-cancel
static bool g_own_editor_cancel_fix = true;
COOP_FIX("creations.own_editor_cancel", "BUG-0756", g_own_editor_cancel_fix, "creature: a guest's own editor has its red cross and the save dialog (the request's +0x39 / +0x3B / +0x3C as the constructor's)");
// BUG-1255 (players' video: the guest's first own creature, the evolution editor of the host's world, asked on its check
// mark to replace the host's species): the own editor starts from the avatar's species; for a guest playing the
// world's species (no creation of its own yet: the first Creature editor after Cell, an offer after the host's
// evolution) that is the host's creation, and BUG-0756's edit-a-creation bytes (+0x39 = 1, +0x3C = 0) bring the game's
// "Save as a new creation or replace <the host's species>" dialog. On: such an own editor keeps only the red cross of
// the constructor (+0x3B = 1) and the evolution's +0x39 = 0 / +0x3C = 1 (no replace dialog: done saves a new creature);
// a guest playing its own creation keeps BUG-0756's dialog (replacing its own creation is its choice, BUG-1255).
static bool g_own_from_world = false; // the own editor being built starts from the world's species (not ours)
unsigned g_own_no_replace = 0;        // tests (coop.vote)
unsigned own_no_replace_count() { return g_own_no_replace; }
static void* the_player()
{
    uintptr_t nouns = H->sym("Simulator::cGameNounManager::Get"), getp = H->sym("SporeCoop::cGameNounManager_GetPlayer");
    void* nm = nouns ? skg::cdecl_call<void*>(nouns) : nullptr;
    void* pl = nm && getp ? skg::thiscall<void*>(getp, nm) : nullptr;
    return pl && skg::readable((char*)pl + 0x10E8, 0x24) ? pl : nullptr;
}
// a new request (one reference held by the caller, as the game's new + ctor give it), or null
void* build_editor_request(EditKind kind, uint32_t editor_id, const game::Key& k)
{
    uintptr_t ctor = H->sym("EditorRequest_ctor"), alloc = H->sym("GeneralAllocator::new_");
    if (!ctor || !alloc)
        return nullptr;
    // the game's operator new (GeneralAllocator::new_: size, name, 0, 0, 0, 0), as at 0xD42F1E
    void* req = skg::cdecl_call<void*>(alloc, (size_t)0x9C, "EditorRequest", 0, 0, 0, 0);
    if (!req)
        return nullptr;
    skg::thiscall<void*>(ctor, req);
    skg::field<uint32_t>(req, 0xC) = editor_id ? editor_id : 0x465C50BAu; // CreatureEditorExtraLarge
    skg::field<uint32_t>(req, 0x10) = k.instance;
    skg::field<uint32_t>(req, 0x14) = k.type;
    skg::field<uint32_t>(req, 0x18) = k.group;
    bool creature = game::mode_id() == modes::kCreature;
    uintptr_t assign = H->sym("SporeCoop::IntrusivePtr_Assign"), push = H->sym("SporeCoop::VectorU32_PushBack");
    void* pl = the_player();
    if (creature && (kind == EditKind::Evolve || kind == EditKind::Own)) {
        // the native request's intrusive pointer assignment (AddRef the new, Release the old)
        if (void* items = collected_parts(); items && assign) {
            skg::thiscall<void*>(assign, (char*)req + 0x94, items);
            if (kind == EditKind::Own)
                g_vote_stats.own_editor_items_set++;
        }
    }
    if (kind == EditKind::Evolve)
        skg::field<uint32_t>(req, 0x90) = 0x64AA168u;
    if (creature && (g_editor_request_fix || kind == EditKind::Evolve)) {
        for (int o : {0x34, 0x36, 0x37, 0x38, 0x39, 0x3B})
            skg::field<uint8_t>(req, o) = 0;
        skg::field<uint8_t>(req, 0x3C) = 1;
        skg::field<uint8_t>(req, 0x3D) = 1;
        if (kind == EditKind::Own) {
            unsigned keep = g_vote_stats.own_keep_ctor | (g_own_editor_cancel_fix ? 7u : 0u);
            if (g_own_from_world && g_own_editor_cancel_fix && !g_vote_stats.own_keep_ctor) {
                keep = 2u; // BUG-1255: the cross only, no dialog offering to replace the world's (the host's) species
                g_own_no_replace++;
            }
            if (keep & 1) skg::field<uint8_t>(req, 0x39) = 1;
            if (keep & 2) skg::field<uint8_t>(req, 0x3B) = 1;
            if (keep & 4) skg::field<uint8_t>(req, 0x3C) = 0;
        }
        for (int o = 0x10FC; pl && push && o <= 0x1108 && !(kind == EditKind::Own && (g_vote_stats.own_keep_ctor & 16)); o += 4) {
            uint32_t v = skg::field<uint32_t>(pl, o);
            skg::thiscall<void*>(push, (char*)req + 0x70, &v);
        }
    }
    return req;
}

static bool guest_plays_own_creation();
// the creature editor for the own creature (EditorRequest + Submit, like ModAPI mods do)
bool open_own_editor(uint32_t editor_id)
{
    if (g_sess.connected() && game::mode_id() == modes::kCreature && revive::down()) {
        feed(i18n::tr("Cannot enter editor while downed"));
        return false;
    }
    uintptr_t submit = H->sym("Editors::EditorRequest::Submit");
    void* av = game::avatar();
    if (!submit || !av)
        return false;
    // BUG-1255: a guest without a creation of its own in play edits the world's species (the host's)
    g_own_from_world = g_sess.role() == net::Role::Client && !guest_plays_own_creation();
    void* req = build_editor_request(EditKind::Own, editor_id, game::species_key(av));
    g_own_from_world = false;
    if (!req)
        return false;
    bool r{};
    {
        callguard::Hold vote_bypass(g_vote_bypass);
        g_own_editor = true; // the editor loads the creature after Submit, on a later frame
        g_own_editor_charge_due = true; // BUG-0466: its result charges the price
        g_own_editor_entered = false;   // Audit #316 P2 #3: refresh snapshot until OnModeChange enters kEditor/kEdit
        g_own_editor_dna_before = game::dna();
        r = skg::cdecl_call<bool>(submit, req);
    }
    if (!r) {
        g_own_editor = false;
        g_own_editor_entered = false;
        if (g_own_editor_flags_fix)
            g_own_editor_charge_due = false; // BUG-0811: no editor, no price
    }
    return r;
}

// the simulator's mode switcher has a switch pending (+0x28: a load, the quit to the menu, an editor)
bool mode_switch_pending()
{
    static uintptr_t mgr_ptr = H->sym("SporeCoop::SimulatorModeMgr_ptr");
    void* mgr = mgr_ptr ? *(void**)mgr_ptr : nullptr;
    return mgr && skg::field<uint8_t>(mgr, 0x28);
}

// The one busy gate (busy.h, BUG-0404): why the game is busy right now (busy::k* bits). Cheap,
// callable in the frame.
unsigned game_busy()
{
    uint32_t m = game::mode_id();
    return busy::bits(world::cinematic_playing(), coop_ui::input_lock_now(), world::time_paused(),
                      m == modes::kEditor || m == modes::kEdit,
                      m == modes::kLoad || mode_switch_pending() || world::load_queued());
}

// An editor request that waits until the host's save for a world share is written (a save made
// while the editor opens does not load again: world::save_game). One reference held.
static void* g_submit_later = nullptr;
double g_submit_held_at = 0;
double g_editor_submitted_at = -100; // the last editor request that reached the game
bool g_submit_queued = false;        // released, the outside-frame task has not submitted it yet

// a save for a world share is under way or due (a share that waits for its save: the editor lets
// it save first; a share that cannot save now holds the editor at most 15 s, submit_tick)
// (BUG-0849: not in the end of Tribe: no share save can be made there, the vehicle editor must not wait 15 s for one)
bool tribe_graduating();
bool share_save_due() { return (world::save_busy() || world::save_pending()) && !tribe_graduating(); }

// BUG-0560: the Cell stage's request (0xE84600) submits and then posts the editor's DNA budget (message 0x90A03FDF,
// +8 = DNAForFood(food) - spent); the editor's listener takes it only after it entered (cEditor::OnEnter registers
// it). A held request (the vote, a save, the avatar's new body) let the game post it at once with no editor
// listening: the editor opened with the config's start budget (100) and the game booked spent = budget - remaining
// on the way out, a negative spent that paid again on every visit. On: the budget is posted again after the held
// request's Submit, queued behind it as the game does.
void post_editor_budget(int budget)
{
    uintptr_t get = H->sym("App::IMessageManager::Get"), nw = H->sym("GeneralAllocator::new_");
    uintptr_t vt = H->sym("SporeCoop::EditorBudgetMsg_vtable");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!mm || !nw || !vt)
        return;
    static const char kName[] = "SporeCoop";
    uint32_t* m = skg::cdecl_call<uint32_t*>(nw, 0x40u, kName, 0, 0, 0, 0);
    if (!m)
        return;
    memset(m, 0, 0x40);
    m[0] = (uint32_t)vt; // the game's refcounted message (0xE84600: base vtable, then this one; +4 refcount 0)
    m[0xC] = 0x90A03FDFu;
    m[2] = (uint32_t)budget;
    m[6] = 1;
    skg::vcall<void>(mm, 0x18 / 4, 0x90A03FDFu, (void*)m, (void*)nullptr, 0); // MessagePost (queued)
    LOG("cell: DNA budget %d posted again to the held editor (BUG-0560)", budget);
}

bool submit_now(void* req)
{
    const uint32_t mode = game::mode_id();
    const uint32_t req_editor = req && skg::readable(req, 0x10) ? skg::field<uint32_t>(req, 0xC) : 0u;
    const uint32_t req_tag = req && skg::readable(req, 0x94) ? skg::field<uint32_t>(req, 0x90) : 0u;
    const bool req_stage_end = (mode == modes::kCreature && req_tag == kTagStageEnd) ||
                               (mode == modes::kTribe && tribe_civ_editor(req_editor)) ||
                               (mode == modes::kCiv && req_editor == designs::kShipEditor);
    if (req && !req_stage_end && (mode == modes::kCreature || mode == modes::kTribe || mode == modes::kCiv))
        clear_stage_end_flag(mode, "held in-stage editor submitted");
    int budget = mode == modes::kCell ? cellsync::editor_budget() : -1;
    bool r{};
    host_busy_long_wait("a held editor request goes to the game"); // BUG-1419: before the editor's load stands us
    host_busy_guest_editor_wait(true);                             // BUG-1879: guest -> host pre-editor long-wait hint
    {
        callguard::Hold vote_bypass(g_vote_bypass);
        r = o_Submit(req);
    }
    if (!r)
        host_busy_guest_editor_wait(false);
    if (r)
        g_editor_submitted_at = H->time_seconds();
    if (r && budget >= 0)
        post_editor_budget(budget);
    return r;
}

// BUG-0404: an editor that opened while a cinematic of the stage played (the evolution's
// CRG_Fade_From_Black_Egg F4F96E43 right after the last editor, a caption, a brain upgrade) came up
// without its buttons, and the cinematic never ended in the editor mode: its input lock stayed on and
// the host could not leave the editor. The vote ends whenever the others are ready or its time is up,
// whatever the host's game plays. The held request now waits at the busy gate (busy::kEditorGate: a
// cinematic, the input lock, the game time paused) and for 3 s after the game came back from an
// editor (the evolution's cinematic starts then). A pause waits as long as it lasts; a cinematic at
// most 60 s, then it is ended natively (EndCinematic) right before the editor opens.
constexpr double kEditorCineWait = 60.0;

// BUG-0576: the game opens some editors from a paused game: at the end of Tribe the stage's listener 0xCD1D60 takes
// the end of TRG2CVG_PreEditor (and of TRG2CVG_ShowCityHall), pauses the game time (reason 0x4BF38A6), raises the
// input lock (cGameInputManager +0x110) and submits the City Hall editor 99E92F05; cGameModeManager's 0xB1DF60
// submits a request under the same pause and resumes after Submit. The pause and the lock are the request's own:
// the game lifts them in the editor. The busy gate held such a request until they ended, so the host's Tribe -> Civ
// change stood on a black screen for 60 s (input lock) or 300 s (pause only). On: the pause and the input lock the
// game had when it submitted the request do not hold it (the pause only while the game's editor pause reason
// 0x4BF38A6 is counted); a cinematic and any later pause or lock still do. Off: they held it (0.7.6).
bool g_editor_own_pause_fix = true;
COOP_FIX("core.editor_own_pause", "BUG-0576", g_editor_own_pause_fix,
         "core: a vote's editor the game requested from a paused game (end of Tribe) does not wait for that pause");
constexpr uint32_t kEditorPauseReason = 0x4BF38A6u;
constexpr uint32_t kCine1PauseReason  = 0x4BF38A5u;
constexpr uint32_t kCine2PauseReason  = 0x0600C4AEu;
constexpr uint32_t kModalPauseReason  = 0x4BF38A7u;
bool g_req_own_stage_end = false; // BUG-1851: held request is a stage-end transition editor
bool g_own_told = false;         // the held request's own pause was logged
int pause_reason_count(uint32_t reason)
{
    uintptr_t get = H->sym("Simulator::cGameTimeManager::Get"), cnt = H->sym("Simulator::cGameTimeManager::GetPauseCount");
    void* tm = get ? skg::cdecl_call<void*>(get) : nullptr;
    return tm && cnt ? skg::thiscall<int>(cnt, tm, reason) : -1;
}
int editor_pause_count()
{
    return pause_reason_count(kEditorPauseReason);
}
// Snapshot the game's own active busy flags when a request is actually accepted into a vote or hold (BUG-0576 / BUG-1867).
static void capture_req_own_busy(bool req_stage_end)
{
    g_req_own_stage_end = req_stage_end;
    unsigned own_mask = busy::kPaused | busy::kInputLock | (req_stage_end ? busy::kCinematic : 0u);
    g_vote_stats.req_own_busy = game_busy() & own_mask;
}
// the busy bits that are the held request's own (masked out at the gate)
unsigned req_own_bits()
{
    if (!g_editor_own_pause_fix)
        return 0;
    unsigned own = g_vote_stats.req_own_busy & busy::kInputLock;
    if (g_req_own_stage_end)
        own |= g_vote_stats.req_own_busy & busy::kCinematic;
    if (g_vote_stats.req_own_busy & busy::kPaused) {
        int ed = editor_pause_count();
        if (ed != 0) { // -1: no symbol, trust the snapshot
            own |= busy::kPaused;
        } else if (g_req_own_stage_end) {
            // BUG-1851: stage-end transitions submit after fading to black under cinematic/modal pause reasons.
            if (pause_reason_count(kCine1PauseReason) > 0 ||
                pause_reason_count(kCine2PauseReason) > 0 ||
                pause_reason_count(kModalPauseReason) > 0)
                own |= busy::kPaused;
        }
    }
    return own;
}
static double g_editor_left_at = -100;  // the game came back from an editor into a stage
busy::Wait g_submit_wait;        // the held request's wait at the busy gate
bool g_submit_busy_told = false; // the held request's wait was logged
bool g_submit_end_cine = false;  // the outside-frame submit ends the cinematic first

void hold_submit(void* req)
{
    skg::vcall<int>(req, 1); // AddRef
    if (g_submit_later)
        skg::vcall<int>(g_submit_later, 2); // a newer request replaces it
    g_submit_later = req;
    g_submit_held_at = H->time_seconds();
    g_submit_wait = {};
    g_submit_busy_told = false;
    g_own_told = false;
    if (share_save_due()) {
        g_vote_stats.submits_held++;
        LOG("the editor waits until the world save is written");
    }
}

// the held request goes to the game once the save is written (at most 15 s later), outside the
// frame: editors create D3D resources
void submit_tick(double now)
{
    if (!g_submit_later || (share_save_due() && now - g_submit_held_at < 15.0))
        return;
    if (creations::avatar_swap_settling(now) && now - g_submit_held_at < 90.0)
        return;
    bool end_cine = false;
    if (stage_mode(game::mode_id())) { // BUG-0404: the busy gate
        unsigned raw_b = game_busy() & busy::kEditorGate;
        unsigned b = raw_b & ~req_own_bits();
        if (b != raw_b && !g_own_told) {
            g_own_told = true;
            {
                LOG("the editor does not wait for the game's own %s (it requested the editor from it, BUG-0576; editor "
                    "pause count %d)", busy::names(raw_b & ~b).c_str(), editor_pause_count());
            }
        }
        bool expired = false;
        bool settling = now - g_editor_left_at < 3.0; // (the evolution's cinematic is about to start)
        bool was = g_submit_busy_told;
        if (busy::hold(g_submit_wait, b, now, kEditorCineWait, busy::kPaused, 300.0, &expired) || settling) {
            if (!was) {
                g_vote_stats.submits_after_cine++;
                LOG("the editor waits: the game is busy (%s)", busy::names(b).c_str());
                if (b)
                    feed(b & busy::kPaused ? i18n::tr("your editor opens when the game goes on")
                                           : i18n::tr("your editor opens when the cinematic is over"));
            }
            g_submit_busy_told = true;
            return;
        }
        // BUG-1867: inspect raw_b (unmasked) for end_cine so a stalled stage-end cinematic can still be ended on timeout.
        end_cine = expired && (raw_b & busy::kCinematic);
        g_submit_busy_told = false;
    }
    void* req = g_submit_later;
    if (req_own_bits() & (game_busy() & busy::kEditorGate))
        g_vote_stats.submits_own_pause++;
    g_req_own_stage_end = false;
    g_vote_stats.req_own_busy = 0;
    g_submit_later = nullptr;
    g_submit_wait = {};
    g_submit_busy_told = false;
    if (!stage_mode(game::mode_id()) || mode_switch_pending()) { // the host left the stage meanwhile
        LOG("the held editor request is dropped: the game left the stage");
        skg::vcall<int>(req, 2);
        return;
    }
    if (now - g_submit_held_at > 0.05)
        LOG("the editor opens (held %.1f s: a world save or the avatar's new body)", now - g_submit_held_at);
    g_submit_queued = true; // no save from here until the game has the request (save_blocker)
    g_submit_end_cine = end_cine;
    if (!sk_run_outside_frame_owned(
            H,
            [](void* r) {
                if (g_submit_end_cine && world::end_cinematic("before the held editor opens (BUG-0404)"))
                    g_vote_stats.submit_cines_ended++;
                g_submit_end_cine = false;
                submit_now(r);
                g_submit_queued = false;
            },
            [](void* r) {
                g_submit_end_cine = false;
                g_submit_queued = false;
                if (r)
                    skg::vcall<int>(r, 2); // Release once on completion or unload drop (BUG-2221)
            },
            req)) {
        g_submit_end_cine = false;
        g_submit_queued = false;
        skg::vcall<int>(req, 2);
    }
}

// BUG-0849: the end of Tribe (the City Hall editor done, the vehicle editor to come, then Civ). The game takes
// the Tribe world down for Civ in that time (the player tribe has no food mat, every animal goes to (0 0 0),
// docs/re/tribe.md#tribe-civ-transition); a share save posted then (the return from the City Hall editor taken for
// an evolution, or a guest joining) was written while the village was dismantled: the fork's host faulted in the
// game's serializer 36 ms after the vehicle editor was asked for. No share and no share save from the City Hall
// editor's end to the Civ stage: the Civ stage is shared as a new stage. Off: as 0.7.12.
static bool g_graduation_fix = true;
COOP_FIX("tribe.graduation_save", "BUG-0849", g_graduation_fix, "tribe: no world share or share save between the City Hall editor and the Civilization stage");
static unsigned g_graduation_refusals; // tests: share saves refused in the end of Tribe
bool tribe_civ_editor(uint32_t id);
static uint32_t g_last_editor_req;
bool tribe_graduating()
{
    return g_graduation_fix && game::mode_id() == modes::kTribe && (tribe::stage_end() || tribe_civ_editor(g_last_editor_req));
}

// why the game must not save now (world::save_game)
const char* save_blocker()
{
    uint32_t mode = game::mode_id();
    if (mode == modes::kEditor || mode == modes::kEdit)
        return "an editor is open (the world is sent when the host is back in the stage)";
    if (mode == modes::kLoad)
        return "the game is loading";
    // a save in the galaxy menu (a share that waited there after the host left its stage) wrote a
    // slot that faulted the host's own next load (0xBA7F87, cStarManager) and stayed in LoadGame
    if (!stage_mode(mode) && mode != modes::kScenario)
        return "the game is not in a stage";
    if (g_submit_queued || H->time_seconds() - g_editor_submitted_at < 5.0)
        return "an editor is opening";
    if (mode_switch_pending())
        return "the game is switching modes";
    if (mode == modes::kCreature && revive::pending()) // BUG-1472 (PR #214): never a world with a creature down
        return "a player is down: wait for the revive or the respawn";
    if (tribe_graduating()) { // BUG-0849
        if (!g_graduation_refusals++)
            LOG("no world save in the end of Tribe (City Hall built, Civilization next): the world is sent in Civ");
        return "the Tribe stage is ending (Civilization comes next): the world is sent in the Civilization stage";
    }
    if (const char* pwhy = world::share_pause_block_reason()) // BUG-1747
        return pwhy;
    return nullptr;
}

static SimMsg_t o_SimMsg;
double g_quit_delay_logged = 0;
static int SK_THISCALL h_SimMsg(void* self, uint32_t id, void* data)
{
    if (id == 0x4715068u && world::save_busy()) {
        uintptr_t get = H->sym("App::IMessageManager::Get");
        if (void* mm = get ? skg::cdecl_call<void*>(get) : nullptr) {
            double now = H->time_seconds();
            if (now - g_quit_delay_logged > 5.0) {
                g_quit_delay_logged = now;
                g_vote_stats.quits_delayed++;
                LOG("leaving the stage waits until the world save is written");
            }
            skg::vcall<void>(mm, 0x18 / 4, 0x4715068u, (void*)nullptr, (void*)nullptr, 0); // MessagePost
            return 1;
        }
    }
    if (id == 0x4715068u) // BUG-0264: the game leaves the stage now (any source of the quit)
        game::stage_leaving("quit message handled");
    int r = o_SimMsg(self, id, data);
    if (id == 0x4715068u && g_cellswitch_after_quit && game::mode_id() == modes::kCell) { // tests (coop.cellswitch quit)
        g_cellswitch_after_quit = false;
        LOG("tests: the game's switch to the Creature stage right after the quit was handled (BUG-1436)");
        h_CellToCreature();
    }
    return r;
}

// BUG-0466 (observed, lab 20261103-141812 editor_sync_guest): the guest's own editor of a vote
// (open_own_editor: an EditorRequest without the evolution tag +0x90) showed the DNA budget and the
// price of the new parts (40 -> 15), but the game never charged it: the creature game's handler
// 0xD42E50 applies an editor's result (message 0x30C11C7, data +0xC the request's tag) only for the
// evolution tag 0x64AA168 (then the stage's return sets GetEvolutionPoints to the result's
// remaining DNA, +0x34, 0xD445AA). The guest kept its DNA and the host's total stayed the same:
// free parts. Now the result of the own editor (not cancelled, +0x44 == 0) charges the price
// through the game (the remaining DNA at +0x34), and the guest sends the spend to the host (BUG-0466).
void dna_spend_note(float d);
CreatureGameMsg_t o_CreatureGameMsg;
void* g_creature_game; // BUG-0720 tests: the creature game whose handler builds the evolution request
static bool SK_THISCALL h_CreatureGameMsg(void* self, uint32_t id, void* data)
{
    g_creature_game = self;
    if (id == 0x30C11C7u && data && skg::readable(data, 0x48)) {
        modes::note_editor_result(skg::field<uint32_t>(data, 0x14), skg::field<uint32_t>(data, 0x18),
                                  skg::field<uint32_t>(data, 0x1C), skg::field<uint32_t>(data, 0x20),
                                  skg::field<uint8_t>(data, 0x44) != 0);
    }
    if (id == 0x30C11C7u && g_own_editor_charge_due && data && skg::readable(data, 0x48)) {
        uint32_t tag = skg::field<uint32_t>(data, 0xC);
        int left = skg::field<int32_t>(data, 0x34);
        uint8_t cancelled = skg::field<uint8_t>(data, 0x44);
        float now = game::dna();
        LOG("own editor result: tag %08X remaining DNA %d cancelled %u, DNA here %.0f", tag, left, (unsigned)cancelled, now);
        if (tag != 0x64AA168u && tag != 0x12191CAu) {
            g_own_editor_charge_due = false;
            g_own_editor_entered = false;
            float base = g_own_editor_dna_before >= 0.f ? g_own_editor_dna_before : now;
            g_own_editor_dna_before = -1.f;
            float delta = (float)left - base;
            if (!cancelled && left >= 0 && delta < -0.5f) {
                float avail = std::max(0.f, now);
                float charge = std::max(delta, -avail);
                if (charge < 0.f)
                    game::dna_add_raw(charge); // charge only what is available locally so DNA never goes negative
                // GD-28 (BUG-1817): in shared-pool mode send the FULL part cost delta (not clamped charge) so any
                // shortfall from simultaneous editors is carried as g_dna_spend_owed on Host instead of forgiven.
                if (settings::get(settings::kSharedDna) == 1 && !own_progress::active()) {
                    dna_spend_note(delta);
                    dna_spend_resync();
                } else {
                    dna_spend_note(charge); // a spend of ours: to the host (BUG-0466)
                }
                feed(std::string(i18n::tr("your new parts cost ")) + std::to_string((int)std::lround(-delta)) +
                     i18n::tr(" DNA"));
            } else if (!cancelled && left >= 0 && delta > 0.5f) {
                // GD-51 (BUG-1817): part removal/downgrade refund credits spendable DNA without advancing evolution bar.
                float refund = std::min(delta, 10000.f);
                game::dna_set_raw(std::min(std::max(0.f, now) + refund, 100000.f));
                dna_spend_resync();
                if (g_sess.role() == net::Role::Client && g_sess.connected() && !own_progress::active()) {
                    net::Writer w;
                    w.f32(refund);
                    w.u8(kDnaAddRefund);
                    g_sess.send_reliable_to(0, net::MSG_DNA_ADD, w);
                }
                LOG("own editor refund: +%.0f spendable DNA (now %.0f, GD-51)", refund, game::dna());
                feed(std::string(i18n::tr("Parts refunded +")) +
                     std::to_string((int)std::lround(refund)) + i18n::tr(" DNA"));
            }
        }
    }
    return o_CreatureGameMsg(self, id, data);
}

// BUG-0588: the editor of the last request (EditorRequest +0xC): the end of Tribe's City Hall and vehicle editors
// (tribe_editors.h). BUG-1280 (found by the Lineages fork, PR #196, its BUG-9060): the third vehicle editor is 7D433FAD
// (a consequence archetype other than C2CA9495 / 60A78928); the list had a misread 7CB21BAD, so the BUG-0849 share-save
// guard did not know that editor. `coop.fix tribe.graduation_vehicle_id off`: the old list
static bool g_vehicle_id_fix = true;
COOP_FIX("tribe.graduation_vehicle_id", "BUG-1280", g_vehicle_id_fix, "tribe: the end of Tribe's third vehicle editor (7D433FAD) counts as an end-of-Tribe editor (no world share or share save in it)");
bool tribe_civ_editor(uint32_t id)
{
    return tribe_editors::end_editor(id, g_vehicle_id_fix);
}
// tests (BUG-1280, `coop.vote tribeend [<archetype hex>]`): the end-of-Tribe guard's inputs; with an archetype the
// player's consequence archetype (cPlayer +0x1104) is set first, so the game opens that archetype's vehicle editor
std::string tribe_end_line(bool set, uint32_t archetype)
{
    void* nm = game::noun_manager();
    void* pl = nm && skg::readable((char*)nm + 0x74, 4) ? skg::field<void*>(nm, 0x74) : nullptr;
    bool ok = pl && skg::readable((char*)pl + 0x1104, 4);
    if (set && ok)
        skg::field<uint32_t>(pl, 0x1104) = archetype;
    uint32_t a = ok ? skg::field<uint32_t>(pl, 0x1104) : 0;
    char b[256];
    snprintf(b, sizeof b,
             "tribe end: archetype %08X (vehicle editor %08X), last editor %08X end_editor=%d stage_end=%d graduating=%d "
             "fix=%d\n",
             a, tribe_editors::vehicle_editor(a), g_last_editor_req, (int)tribe_civ_editor(g_last_editor_req),
             game::mode_id() == modes::kTribe && tribe::stage_end() ? 1 : 0, (int)tribe_graduating(), (int)g_vehicle_id_fix);
    return b;
}
static bool g_editreq_capture;
static ReqImage g_editreq_game;
ReqImage req_image(void* req)
{
    ReqImage im;
    if (!req || !skg::readable(req, 0x9C))
        return im;
    im.have = true;
    memcpy(im.bytes, req, 0x9C);
    uint32_t* b = skg::field<uint32_t*>(req, 0x70);
    uint32_t* e = skg::field<uint32_t*>(req, 0x74);
    for (uint32_t* q = b; b && e && e - b <= 64 && q < e; q++)
        im.vec70.push_back(*q);
    return im;
}
// BUG-1222: a guest's own mating call while it plays its own creation (not the world's species) opens the own editor
// (`coop.fix creature.own_mating_editor off`: the game's evolution editor, 0.7.14)
static bool g_own_mating_fix = true;
COOP_FIX("creature.own_mating_editor", "BUG-1222", g_own_mating_fix,
         "creature: a guest playing its own creation evolves in its own editor (red cross, its parts allowed) after its mating call");
unsigned g_own_mating_rerouted; // tests
static bool guest_plays_own_creation()
{
    creations::Option m = creations::mine(creations::kCreature);
    if (!m.key.instance)
        return false;
    for (const creations::Option& o : creations::options(creations::kCreature))
        if (o.key.instance == m.key.instance)
            return true;
    return false;
}
static bool SK_CDECL h_Submit(void* req)
{
    if (g_editreq_capture) { // tests: the game's own request, kept and not submitted
        g_editreq_game = req_image(req);
        g_editreq_capture = false;
        return false;
    }
    uint32_t mode = game::mode_id();
    uint32_t req_editor = req && skg::readable(req, 0x10) ? skg::field<uint32_t>(req, 0xC) : 0u;
    uint32_t req_tag = req && skg::readable(req, 0x94) ? skg::field<uint32_t>(req, 0x90) : 0u;
    bool req_stage_end = (mode == modes::kCreature && req_tag == kTagStageEnd) ||
                         (mode == modes::kTribe && tribe_civ_editor(req_editor)) ||
                         (mode == modes::kCiv && req_editor == designs::kShipEditor);
    if (req && skg::readable(req, 0x10))
        g_last_editor_req = req_editor;
    // The cell stage asks for its editor again while the mate is still next to the avatar
    // (0xE78D10 -> mating -> event 0x1E -> 0xE59800 -> Submit): one more request came 13 ms after
    // the vote had ended, before the held one reached the game, and started a second vote that
    // ran on while the host was in the editor (its result was dropped). One editor per vote. A
    // guest's own request reaches the game at once; its repeat only told everybody twice.
    if (!g_vote_bypass && req &&
        (g_submit_later || g_submit_queued || H->time_seconds() - g_editor_submitted_at < 5.0)) {
        g_vote_stats.submits_repeated++;
        if (!(req_stage_end && g_req_own_stage_end))
            g_evo_flag_refused = true;
        if (req_stage_end) {
            if (mode == modes::kCiv && req_editor == designs::kShipEditor)
                unwind_civ_ship_launch("repeat Civ ship request while submit pending", !g_req_own_stage_end);
            else if (!g_req_own_stage_end)
                clear_stage_end_flag(mode, "repeat stage-end request while submit pending");
        }
        return false;
    }
    if (req && mode == modes::kCell && g_sess.connected())
        cellsync::dna_note(g_vote_bypass ? "at the editor request (after the vote)" : "at the editor request");
    if (!g_vote_bypass && req && g_sess.connected() &&
        ((mode == modes::kCell && cellsync::downed()) || (mode == modes::kCreature && revive::down()))) {
        // BUG-1685 (#2): block editor entry and stage advance while Knocked Out (prevents free self-revive).
        g_evo_flag_refused = true;
        if (req_stage_end) {
            if (mode == modes::kCiv && req_editor == designs::kShipEditor)
                unwind_civ_ship_launch("blocked while knocked out (BUG-1685)");
            else
                clear_stage_end_flag(mode, "blocked while knocked out (BUG-1685)");
        }
        if (mode == modes::kCreature)
            exit_avatar_mating_bt("blocked while knocked out (BUG-1685)");
        feed(i18n::tr("You cannot open the editor or evolve while knocked out!"));
        return false;
    }
    if (!g_vote_bypass && req && stage_mode(mode) && g_sess.connected() && g_sess.players().size() > 1) {
        uint32_t tag = skg::readable(req, 0x94) ? skg::field<uint32_t>(req, 0x90) : 0u;
        uint32_t editor = skg::field<uint32_t>(req, 0xC);
        // BUG-1085: which Creature request this is (the stage-end editor or an evolution inside the stage)
        bool stage_end = g_editor_tag_fix && mode == modes::kCreature && tag == kTagStageEnd;
        bool in_stage = !g_editor_tag_fix ? tag == kTagStageEnd
                                          : tag == kTagMating && editor != kEditorLandfall &&
                                                !(g_switch_vote_fix && settings::on(settings::kSwitchVote) &&
                                                  H->time_seconds() - g_switch_passed_at < 300.0);
        if (mode == modes::kCreature)
            LOG("editor request in Creature: editor %08X tag %08X (%s)", editor, tag,
                stage_end ? "the stage's end" : in_stage ? "an evolution in the stage" : "other");
        bool now_ok = g_editor_now_fix && settings::on(settings::kEditorNow) && g_sess.role() == net::Role::Host &&
                      !g_vote.active && mode == modes::kCreature && in_stage;
        // BUG-1263: the host's Cell evolution opens at once too (no offer: a guest evolves through its own mating call)
        bool cell_now = g_cell_now_fix && settings::on(settings::kEditorNow) && g_sess.role() == net::Role::Host &&
                        !g_vote.active && mode == modes::kCell;
        // F5 (BUG-0769): creature.mode host: one creature for everyone, only the host evolves it (no vote, no offer);
        // a guest's own editor request is refused (the game's nest / mating call of a guest)
        bool one = host_creature_mode() && (mode == modes::kCell || mode == modes::kCreature);
        // CORE-4 (BUG-1503): the host's request opened at once before the stage-end and running-vote checks (no "move
        // on to the Tribe stage" vote; a request during a vote opened anyway), and a guest's was refused also when it
        // played its own world elsewhere (it could not evolve there). On: the stage end and a running vote go the
        // vote's way, a guest outside the host's world evolves its own. Off (core.host_mode_vote): as 0.7.16.1
        bool one_host = one && !(g_host_mode_vote_fix && (stage_end || g_vote.active));
        bool one_guest = one && !(g_host_mode_vote_fix && host_world_now() != host_world::HostWorld::Same);
        // BUG-1579: in Rivals stages, never start or force a shared Outfitter / in-stage evolution / design vote.
        // Each rival opens Outfitter, mating evolution, and design editors independently; stage-advance editors
        // (`req_stage_end`) still go through the normal stage-transition path.
        bool rivals_stage = g_rivals_no_outfitter_vote_fix && rivals::stage_is_rivals(rivals::stage_from_mode(mode));
        if (mode == modes::kCreature && revive::down()) {
            // GD-07 (BUG-1817): block downed players from escaping bleed-out by opening an evolution editor.
            g_evo_flag_refused = true;
            if (req_stage_end)
                clear_stage_end_flag(mode, "downed player editor request refused");
            exit_avatar_mating_bt("downed player editor request refused");
            feed(i18n::tr("Cannot enter editor while downed"));
            return false;
        }
        if (rivals_stage && !req_stage_end) {
            if (g_sess.role() == net::Role::Host) {
                LOG("evolution: Rivals stage (%s): host in-stage editor %08X opens locally without a vote (BUG-1579)",
                    modes::mode_name(mode), editor);
            } else if (designs::own_outfitter(req, mode, editor, host_world_now() != host_world::HostWorld::Same)) {
                LOG("evolution: Rivals stage (%s): guest Tribal Outfitter %08X opens locally without a vote (BUG-1579)",
                    modes::mode_name(mode), editor);
            } else if (g_own_mating_fix && mode == modes::kCreature && in_stage &&
                       host_world_now() == host_world::HostWorld::Same && guest_plays_own_creation()) {
                offer_end("the own evolution");
                g_own_mating_rerouted++;
                g_evo_flag_refused = true;
                g_own_editor_due = editor;
                g_own_editor_due_at = g_own_editor_due_first = H->time_seconds();
                exit_avatar_mating_bt("Rivals guest mating rerouted to own editor");
                LOG("evolution: Rivals stage (Creature): guest mating call opens own editor %08X without ready/vote (BUG-1579)",
                    editor);
                return false;
            } else {
                LOG("evolution: Rivals stage (%s): guest in-stage editor %08X opens locally without ready/vote (BUG-1579)",
                    modes::mode_name(mode), editor);
            }
        } else if (rivals_stage && req_stage_end && g_sess.role() == net::Role::Host &&
                   (rivals::is_catchup_active() || rivals::draft_state().active)) {
            g_evo_flag_refused = true;
            if (mode == modes::kCiv && editor == designs::kShipEditor)
                unwind_civ_ship_launch("Rivals catch-up/draft held Civ stage end");
            else
                clear_stage_end_flag(mode, "Rivals catch-up/draft held stage end");
            if (rivals::draft_state().active) {
                LOG("evolution: Rivals stage (%s): host stage-end editor %08X held until winner draft finishes",
                    modes::mode_name(mode), editor);
                feed(i18n::tr("Rivals: wait until the winner draft finishes before advancing to the next stage"));
            } else {
                LOG("evolution: Rivals stage (%s): host stage-end editor %08X held until catch-up timer ends",
                    modes::mode_name(mode), editor);
                feed(i18n::tr("Rivals: wait until the catch-up timer ends before advancing to the next stage"));
            }
            return false;
        } else if (rivals_stage && rivals::active_in_stage() && req_stage_end &&
                   (mode == modes::kCreature || mode == modes::kTribe || mode == modes::kCiv) &&
                   g_sess.role() == net::Role::Host && !g_vote.active &&
                   rivals::race_state().stage_finished &&
                   !rivals::is_catchup_active() && !rivals::draft_state().active) {
            // BUG-1851 / BUG-1867: Rivals race/catch-up/draft already finished (Creature, Tribe City Hall, Civ Spaceship);
            // skip the redundant 60 s post-fade-to-black stage-end vote so the stage-end editor opens immediately.
            LOG("evolution: Rivals stage (%s) stage_finished (no catch-up/draft): host stage-end editor %08X opens immediately (BUG-1867)",
                modes::mode_name(mode), editor);
        } else if (one_host && g_sess.role() == net::Role::Host) {
            LOG("evolution: creature.mode host: the host's editor opens at once, every player gets the result");
            notice(g_name + i18n::tr(" evolves the creature of everybody"), -1);
        } else if (one_guest && g_sess.role() != net::Role::Host) {
            LOG("evolution: creature.mode host: this guest's editor request is refused (the host evolves)");
            feed(i18n::tr("the host evolves the creature for everybody (session setting: one creature for everyone)"));
            g_evo_flag_refused = true; // BUG-0920: the game sets its "editor pending" flag after this call
            g_refused_mate_due = g_refused_mate_fix && mode == modes::kCell; // BUG-1265
            if (req_stage_end)
                clear_stage_end_flag(mode, "creature.mode host refused guest stage end");
            if (mode == modes::kCreature)
                exit_avatar_mating_bt("creature.mode host refused guest mating");
            return false;
        } else if (cell_now) {
            g_cell_now++;
            LOG("evolution: the host's Cell editor opens at once, the others get a notice (cell.editor_now, BUG-1263)");
            notice(g_name + i18n::tr(" evolves its cell"), -1);
        } else if (now_ok) { // BUG-0516: the host's evolution goes on now, the guests get an offer
            uint32_t id = skg::field<uint32_t>(req, 0xC);
            LOG("evolution: the host's editor opens at once, the others get an offer (core.editor_now)");
            broadcast_offer(id, g_name + i18n::tr(" evolves now: press Evolve now (F9) to evolve yours too"));
            // BUG-2020: keep the host's confirmation local-only so guests do not receive a duplicate toast alongside the offer
            std::string host_msg = g_name + i18n::tr(" evolves now (the others may evolve too)");
            feed(host_msg);
            chat_log("* " + host_msg);
        } else if (g_sess.role() == net::Role::Host) {
            if (g_submit_later || g_submit_queued) {
                if (!(req_stage_end && g_req_own_stage_end))
                    g_evo_flag_refused = true;
                if (req_stage_end) {
                    if (mode == modes::kCiv && editor == designs::kShipEditor)
                        unwind_civ_ship_launch("host repeat Civ ship request while submit queued", !g_req_own_stage_end);
                    else if (!g_req_own_stage_end)
                        clear_stage_end_flag(mode, "host repeat stage-end request while submit queued");
                }
                return false; // BUG-2020: ignore repeat clicks while the voted editor is already opening
            }
            if (!g_vote.active) {
                if (stage_end && own_progress::hold_stage_end(false, false)) { // BUG-1469: every player's own bar first
                    LOG("evolution: the end of the Creature stage waits until every player's own bar is full (BUG-1469)");
                    g_evo_flag_refused = true; // BUG-0920: the game sets its "editor pending" flag after this call
                    clear_stage_end_flag(mode, "own progress held Creature stage end");
                    return false;
                }
                capture_req_own_busy(req_stage_end); // BUG-1867: capture only once !g_vote.active and request is accepted
                if (stage_end) { // BUG-1085: a stage start keeps the vote
                    g_vote_stats.stage_end_votes++;
                    LOG("evolution: the end of the Creature stage waits for the vote (BUG-1085)");
                    start_vote(req, g_name + i18n::tr(" wants to move on to the Tribe stage"));
                } else if (designs::outfit_texts(mode, editor)) // BUG-1156: the outfitter is no evolution
                    start_vote(req, g_name + i18n::tr(" wants to change the tribe's outfit"));
                else if (mode == modes::kTribe && tribe_civ_editor(editor)) // BUG-1551: Tribe -> Civ graduation
                    start_vote(req, g_name + i18n::tr(" wants to move on to the Civilization stage"));
                else if (mode == modes::kCiv && editor == designs::kShipEditor) // BUG-1531: Civ -> Space launch
                    start_vote(req, g_name + i18n::tr(" wants to move on to the Space stage"));
                else
                    start_vote(req, g_name +
                                        i18n::tr(design_stage(mode) ? " wants to edit a design (" : " wants to evolve (") +
                                        i18n::tr(modes::mode_name(mode)) + ")");
            } else {
                // Audit #316 #3: request refused while another vote is already active; clear flags/locks set by caller.
                if (!(req_stage_end && g_vote_stage_end))
                    g_evo_flag_refused = true;
                if (req_stage_end) {
                    if (mode == modes::kCiv && editor == designs::kShipEditor)
                        unwind_civ_ship_launch("host Civ ship request refused during active vote", !g_vote_stage_end);
                    else if (!g_vote_stage_end)
                        clear_stage_end_flag(mode, "host stage-end request refused during active vote");
                }
            }
            return false; // runs when the vote is over
        } else if (req_stage_end && host_world_now() == host_world::HostWorld::Same) {
            // BUG-1085 / BUG-1749: a guest cannot change the stage alone (Creature->Tribe, Tribe->Civ, or Civ->Space)
            g_vote_stats.stage_end_guest_refused++;
            g_evo_flag_refused = true; // BUG-0920: the game sets its "editor pending" flag after this call
            if (mode == modes::kCiv && editor == designs::kShipEditor)
                unwind_civ_ship_launch("guest Civ ship stage-end request refused");
            else
                clear_stage_end_flag(mode, "guest stage-end request refused");
            if (g_vote.active) {
                LOG("evolution: this guest's stage-end request is its I'm ready (BUG-1085)");
                set_ready(true);
            } else if (rivals_stage) {
                if (rivals::draft_state().active) {
                    LOG("evolution: Rivals stage (%s): guest stage-end request waits for winner draft",
                        modes::mode_name(mode));
                    feed(i18n::tr("Rivals: wait until the winner draft finishes before advancing to the next stage"));
                } else if (rivals::is_catchup_active()) {
                    LOG("evolution: Rivals stage (%s): guest stage-end request waits for catch-up timer",
                        modes::mode_name(mode));
                    feed(i18n::tr("Rivals: wait until the catch-up timer ends before advancing to the next stage"));
                } else {
                    LOG("evolution: Rivals stage (%s): guest stage-end request waits for host stage transition",
                        modes::mode_name(mode));
                    feed(i18n::tr("Rivals: wait for the host to start the next stage transition"));
                }
            } else if (mode == modes::kCreature && own_progress::active()) { // BUG-1469: told who still fills a bar
                LOG("evolution: this guest's stage-end request waits for every player's bar and the host's vote (BUG-1469)");
                own_progress::tell_wait(false);
            } else {
                LOG("evolution: this guest's stage-end request is not taken: the host moves everybody on (BUG-1085/BUG-1749)");
                if (mode == modes::kTribe)
                    feed(i18n::tr("the host moves everybody on to the Civilization stage (after a vote)"));
                else if (mode == modes::kCiv)
                    feed(i18n::tr("the host moves everybody on to the Space stage (after a vote)"));
                else
                    feed(i18n::tr("the host moves everybody on to the Tribe stage (after a vote)"));
            }
            return false;
        } else if (designs::own_outfitter(req, mode, editor, host_world_now() != host_world::HostWorld::Same)) {
            // BUG-1272 (WP-T2): creature.mode own: the guest's own outfitter is for its own species line (designs.cpp)
            LOG("evolution: this guest's own Tribal Outfitter opens for its own species (BUG-1272)");
            notice(g_name + i18n::tr(" changes the outfit of its tribe members"), -1);
        } else if (std::string why = designs::refuse_own_editor(mode, editor, host_world_now() != host_world::HostWorld::Same,
                                                                 g_sess.name_of(0));
                   !why.empty()) {
            // BUG-1158: a guest's own outfitter / design editor in the host's world changed only its own game (the
            // shared tribe's outfit and civilization's designs are the host's, designs.h): refused, told why
            LOG("evolution: this guest's own editor %08X is refused: %s (BUG-1158)", editor, why.c_str());
            feed(why);
            g_evo_flag_refused = true; // BUG-0920
            if (req_stage_end) {
                if (mode == modes::kCiv && editor == designs::kShipEditor)
                    unwind_civ_ship_launch("guest stage-end design editor refused");
                else
                    clear_stage_end_flag(mode, "guest stage-end design editor refused");
            }
            return false;
        } else if (g_own_mating_fix && mode == modes::kCreature && in_stage && host_world_now() == host_world::HostWorld::Same &&
                   guest_plays_own_creation()) {
            // BUG-1222: a guest playing its own creation (the Creature Creator's parts) in the host's world got the game's
            // evolution editor from its own mating call: done is blocked by the part-list error (bit 5, only the own editor waives it)
            // and that editor has no red cross. It gets the own editor instead (open_own_editor, as after a vote:
            // the cross, the waiver, no evolution of the world's species), when the stage has settled
            offer_end("the own evolution");
            notice(g_name + i18n::tr(" evolves its own creature"), -1);
            set_ready(true);
            g_own_mating_rerouted++;
            g_evo_flag_refused = true; // BUG-0920: the game sets its "editor pending" flag after this call
            g_own_editor_due = editor;
            g_own_editor_due_at = g_own_editor_due_first = H->time_seconds();
            exit_avatar_mating_bt("Together guest mating rerouted to own editor");
            LOG("evolution: this guest plays its own creation: its mating call opens its own editor %08X (BUG-1222)", editor);
            return false;
        } else {
            offer_end("the own evolution"); // BUG-0516: this guest evolves on its own now
            notice(g_name + i18n::tr(design_stage(mode) ? " edits a design"
                                     : mode == modes::kCell ? " evolves its own cell"
                                                            : " evolves its own creature"), -1);
            set_ready(true);
        }
    }
    if (!g_vote_bypass && req && creations::avatar_swap_settling(H->time_seconds())) {
        if (!g_vote.active)
            capture_req_own_busy(req_stage_end);
        hold_submit(req); // BUG-0318: after the new body is built (submit_tick)
        LOG("the editor waits until the avatar's new body is built");
        feed(i18n::tr("your editor opens in a moment (your creature is still being built)"));
        return false;
    }
    if (!g_vote_bypass && req && g_sess.role() == net::Role::Host && share_save_due()) {
        if (!g_vote.active)
            capture_req_own_busy(req_stage_end);
        hold_submit(req); // the game's own request (alone in the session): after the save
        return false;
    }
    if (req && !req_stage_end && (mode == modes::kCreature || mode == modes::kTribe || mode == modes::kCiv))
        clear_stage_end_flag(mode, "in-stage editor submitted");
    if (req) {
        host_busy_long_wait("an editor request goes to the game"); // BUG-1419 (the host's own, not held)
        host_busy_guest_editor_wait(true);                         // BUG-1879 (guest's own editor about to load)
    }
    bool r = o_Submit(req);
    if (req && !r)
        host_busy_guest_editor_wait(false);
    if (r)
        g_editor_submitted_at = H->time_seconds();
    return r;
}

static CellToCreature_t o_CellToCreature;
static CellStageEnd_t o_CellStageEnd;
bool g_switch_go = false; // the vote passed: the next call is the game's own switch
// BUG-1269 (key-frame review: during the switch vote the host's screen was plain white behind the co-op window while
// the guest still saw the Cell-end cinematic): History's check runs the Cell stage's end sequence
// (SporeCoop::CellStage_End 0xE72C80: the HUD hidden, the letterbox, the avatar's animation 0x2E, G+0x5158 = 3) and only
// after the animation the event 0x1F calls the switch (CellStage_ToCreature), where core.switch_vote held it: the host
// was left at the end of that sequence, a white picture, for the whole vote (up to 60 s). On: the vote holds History's
// check before the end sequence, the host plays on in its pool while the others vote; when the vote passes the game's
// own end sequence runs and its switch goes through. A guest's check in the host's world is its I'm ready there, its
// game starts no end sequence either (it stayed white until the host's world took it). Off: held at the switch
// (0.7.15).
static bool g_switch_world_fix = true;
COOP_FIX("core.switch_vote_world", "BUG-1269", g_switch_world_fix,
         "core: while the Cell -> Creature vote runs the host sees its world instead of a white screen (the vote holds History's check before the game's end sequence)");
static bool g_end_go = false;      // the vote passed: the next CellStage_End is the game's own
static unsigned g_switch_end_held; // tests (coop.vote): History's checks held before the end sequence
unsigned switch_end_held_count() { return g_switch_end_held; }

// The Cell -> Creature switch in a session (BUG-0315): true when this call is held (the host's: a vote starts; a
// guest's in the host's world: its I'm ready). `at_end`: called for the end sequence (BUG-1269), else for the switch;
// `from`: the game's return address (the log).
static bool switch_hold(bool at_end, void* from)
{
    bool multi = g_sess.connected() && g_sess.players().size() > 1;
    if (!g_switch_vote_fix || game::mode_id() != modes::kCell || !multi)
        return false;
    if (g_sess.role() == net::Role::Client) {
        // BUG-1798 (DESIGN-05): always block a Cell guest from advancing to Creature locally while in HostWorld::Same,
        // even in Cell Rivals or when core.switch_vote is off: the host moves everyone to Creature cleanly.
        if (host_world_now() != host_world::HostWorld::Same) // the guest's own world: its own switch
            return false;
        g_vote_stats.switch_guest_held++;
        if (g_vote.active) {
            LOG("the Creature stage: this guest's click on History's check is its I'm ready (BUG-0315)");
            set_ready(true);
        } else if (cellsync::rivals_active()) {
            LOG("the Creature stage: Cell Rivals guest switch held for host transition (DESIGN-05)");
            feed(i18n::tr("Cell Rivals: waiting for the host to advance everyone to the Creature stage"));
        } else if (!settings::on(settings::kSwitchVote)) {
            LOG("the Creature stage: guest switch held while core.switch_vote is off, host advances everyone (DESIGN-05)");
            feed(i18n::tr("The host moves everyone on to the Creature stage"));
        } else {
            LOG("the Creature stage: a guest's own switch is not taken, the host starts it for everybody (BUG-0315)");
            feed(i18n::tr("the host moves everybody on to the Creature stage (after a vote)"));
        }
        return true;
    }
    if (!settings::on(settings::kSwitchVote))
        return false;
    g_vote_stats.switch_held++;
    if (at_end)
        g_switch_end_held++;
    LOG("the host's %s to the Creature stage (from %p, cinematic %d)", at_end ? "History's check" : "switch",
        from, (int)world::cinematic_playing());
    if (g_vote.active) {
        if (g_vote_next_stage == (uint8_t)rivals::Stage::Creature) {
            LOG("the Creature stage: switch vote is already running ('%s')", g_vote.text.c_str());
            feed_kind(i18n::tr("Vote for this stage is already running"), "vote");
            if (!coop_ui::is_open())
                coop_ui::open_for_vote();
            return true;
        }
        LOG("the Creature stage waits: a vote runs ('%s')", g_vote.text.c_str());
        feed(i18n::tr("the Creature stage: wait until the vote is over, then click History's check again"));
        return true;
    }
    LOG("the Creature stage waits for a vote (BUG-0315, core.switch_vote%s)", at_end ? "; before the end sequence, BUG-1269" : "");
    g_vote_stats.switch_votes++;
    start_action_vote_impl(g_name + i18n::tr(" wants to move on to the Creature stage"),
                           i18n::tr("the Creature stage starts"), [at_end] {
        if (!g_sess.connected() || game::mode_id() != modes::kCell) {
            LOG("the Creature stage: the vote passed out of the Cell stage or offline, nothing to start");
            return;
        }
        g_switch_passed_at = H->time_seconds();
        g_switch_go = true;
        if (!at_end) {
            LOG("the Creature stage starts after the vote (BUG-0315)");
            h_CellToCreature();
            return;
        }
        LOG("the Creature stage starts after the vote: the game's end sequence first (BUG-1269)");
        g_end_go = true;
        h_CellStageEnd();
        // the end sequence posts the event 0x1F that calls the switch (it passes: g_switch_go). It does nothing for a
        // dead or locked avatar or a stage already ending (G+0x5158 == 3 already): then the switch at once, as before
        uint8_t* g = modes::cell_game();
        int state = g && skg::readable(g + 0x5158, 4) ? *(int*)(g + 0x5158) : -1;
        if (state != 3) {
            LOG("the Creature stage: the end sequence did not start (state %d): the switch at once", state);
            h_CellToCreature();
        }
    }, 0xFF, (uint8_t)rivals::Stage::Creature); // BUG-1749 / BUG-2157: set before initial broadcast_vote()
    return true;
}

// WP-P1 of 0.7.17 (BUG-1469, own progress): nobody moves on to Creature alone. The host's click on History's check is
// kept until every player's own bar is full (then own_progress_resume runs it again by itself; a second click within
// 10 s goes on without the others: the vote decides); a guest's click in the host's world is never its own switch (in
// the vote it is its I'm ready: switch_hold). The gate sits before the game's end sequence (cell.end_click: History
// closes, the host plays on in its drawn pool) or, with cell.end_click off, at the switch after the sequence's white
// picture (PR #209's BUG-9266). True: held here.
static unsigned g_own_end_held; // tests (coop.vote)
static bool own_end_hold(bool at_end)
{
    if (game::mode_id() != modes::kCell || !g_sess.connected())
        return false;
    if (cellsync::rivals_active()) {
        // BUG-1551 / B10.7: in Cell Rivals, always intercept at h_CellStageEnd (BEFORE anim 0x2E hides HUD and
        // locks avatar movement for ~20 s) AND defensively at h_CellToCreature until catch-up and winner draft end.
        if (g_sess.role() == net::Role::Host && !rivals::race_state().stage_finished &&
            rivals::race_state().winner == 255) {
            int food = 0;
            if (cellsync::food_total(food) && food >= cell_rivals_logic::kCellFullFood)
                rivals::report_stage_complete(0);
        }
        const bool multi = g_sess.players().size() > 1;
        const bool catchup = rivals::is_catchup_active();
        const bool draft = rivals::draft_state().active;
        const bool finished = rivals::race_state().stage_finished;
        if (!cell_rivals_logic::can_advance_stage(true, multi, catchup, draft, finished)) {
            g_switch_go = false;
            g_end_go = false;
            // Defensive recovery if CellStage_ToCreature was reached after CellStage_End already ran (e.g. missing
            // symbol): restore Cell state 5 and clear avatar movement locks so the player is never frozen.
            if (!at_end) {
                if (uint8_t* g = modes::cell_game()) {
                    if (skg::readable(g + 0x5158, 4) && *(int*)(g + 0x5158) == 3)
                        *(int*)(g + 0x5158) = 5;
                    if (skg::readable(g + 0x5169, 1))
                        *(uint8_t*)(g + 0x5169) = 0;
                    uint32_t av_idx = skg::readable(g + 0x411C, 4) ? *(uint32_t*)(g + 0x411C) : 0;
                    if (uint8_t* av = av_idx ? modes::cell_at(av_idx) : nullptr) {
                        *(uint8_t*)(av + 0x16C) = 0;
                        *(uint8_t*)(av + 0x178) = 0;
                        *(uint8_t*)(av + 0x17B) = 0;
                        *(uint8_t*)(av + 0x17C) = 0;
                        if (*(int*)(av + 0x18C) == 0x2E)
                            *(int*)(av + 0x18C) = 0;
                    }
                }
                if (uintptr_t a_ui = H ? H->sym("Simulator::Cell::cCellUI::_ptr") : 0) {
                    uint8_t* ui = *(uint8_t**)a_ui;
                    if (ui && skg::readable(ui + 0x936, 1))
                        *(uint8_t*)(ui + 0x936) = 0;
                }
            }
            g_own_end_held++;
            if (draft) {
                LOG("the Creature stage waits until the Cell Rivals draft finishes (BUG-1551, at_end=%d)", (int)at_end);
                feed(i18n::tr("Cell Rivals: wait until the winner draft finishes before moving on to the Creature stage"));
            } else {
                LOG("the Creature stage waits until the Cell Rivals catch-up timer ends (BUG-1551, at_end=%d)", (int)at_end);
                feed(i18n::tr("Cell Rivals: wait until the catch-up timer ends before moving on to the Creature stage"));
            }
            return true;
        }
        return false;
    }
    if (g_switch_go || g_end_go)
        return false;
    if (!own_progress::active())
        return false;
    if (at_end != (own_progress::end_click_fix() && o_CellStageEnd != nullptr))
        return false;
    if (g_sess.role() == net::Role::Client) {
        if (host_world_now() != host_world::HostWorld::Same || g_vote.active)
            return false; // its own world: its own switch; the vote: its I'm ready (switch_hold)
        g_own_end_held++;
        g_vote_stats.switch_guest_held++;
        LOG("the Creature stage: this guest's click waits for every player's bar and the host's vote (BUG-1469%s)",
            at_end ? ", before the end sequence" : "");
        own_progress::tell_wait(true);
        return true;
    }
    if (g_vote.active)
        return false; // (switch_hold tells the host to wait for the vote)
    if (!own_progress::hold_stage_end(true, at_end))
        return false;
    g_own_end_held++;
    LOG("the Creature stage waits until every player's own bar is full (BUG-1469%s)",
        at_end ? ": History's check kept before the end sequence" : ": the switch held after the end sequence");
    return true;
}
unsigned own_end_held_count() { return g_own_end_held; }

// BUG-1469: the host's kept click runs once every player's own bar is full (outside the frame, as a vote's action)
static bool g_own_resume_at_end;
void own_progress_resume(bool at_end)
{
    g_own_resume_at_end = at_end;
    H->run_outside_frame(
        [](void*) {
            if (game::mode_id() != modes::kCell || g_sess.role() != net::Role::Host)
                return;
            LOG("every player's own bar is full: the kept click on History's check goes on (BUG-1469)");
            if (g_own_resume_at_end && o_CellStageEnd && game::avatar())
                h_CellStageEnd();
            else
                h_CellToCreature();
        },
        nullptr);
}


// BUG-1436 (a player report, coop 0.7.15.5): a guest's game crashed 67 ms after the mod's quit had taken it from Cell to
// the galaxy menu to load the host's Creature world: the game entered the Creature stage from the menu (OnModeEnter
// GalaxyGameEntry -> CreatureGame, the App state's `mode CreatureGame` command, message 0xE11333) without a loaded game,
// and its home planet setup used the null cPlayer (Player_SetProperty+0x14D, read 0x1188; docs/re/space.md
// #space-menu-creature-switch). A Cell -> Creature switch of the game's own (SetMode 0x1654C01: the state
// CreatureGameFromCellGame, whose mode command comes later) is the only path that queues that command: here the game's
// own switch that came while our quit was under way (a guest's own switch passes when the host is no longer in its
// world, as at that moment: the host had entered Creature). Now the game's switch is not taken while the mod leaves the
// stage for the galaxy menu (game::leaving_stage): the received world brings the next stage. `coop.fix
// world.quit_no_switch off`: taken (0.7.16.1).
static bool g_quit_switch_fix = true;
COOP_FIX("world.quit_no_switch", "BUG-1436", g_quit_switch_fix, "cell: the game's own switch to Creature is not taken while the mod leaves Cell for the galaxy menu (the game entered Creature from the menu without a game and crashed)");
static unsigned g_quit_switch_dropped; // tests

static void SK_CDECL h_CellToCreature()
{
    parts::snapshot_cell_transition(); // Audit #316 #8: capture Cell parts_mask & leftover DNA before leaving Cell
    if (g_sess.connected() && cellsync::downed() && !g_switch_go) {
        // BUG-1685 (#2): block Cell->Creature stage advance while Knocked Out.
        feed(i18n::tr("You cannot advance to Creature Stage while knocked out!"));
        return;
    }
    if (game::leaving_stage() && !g_switch_go) {
        LOG("the game's own switch to the Creature stage %s while the stage is left for the galaxy menu (from %p, BUG-1436)",
            g_quit_switch_fix ? "is not taken" : "goes through (world.quit_no_switch off)", __builtin_return_address(0));
        if (g_quit_switch_fix) {
            g_quit_switch_dropped++;
            return;
        }
    }
    if (own_end_hold(false)) // BUG-1469 / B10.7 (Cell Rivals checks before g_switch_go)
        return;
    if (g_switch_go || !switch_hold(false, __builtin_return_address(0))) {
        if (!g_switch_go && g_sess.connected() && g_sess.role() == net::Role::Client)
            LOG("the game's own switch to the Creature stage goes through on this guest (its own world, BUG-0315 / BUG-1436)");
        g_switch_go = false;
        if (g_sess.role() == net::Role::Host && g_sess.connected())
            history::host_sync_now();
        o_CellToCreature();
    }
}

// BUG-1269: History's check (the end sequence); see above
static void SK_CDECL h_CellStageEnd()
{
    parts::snapshot_cell_transition(); // Audit #316 #8: capture Cell parts_mask & leftover DNA before leaving Cell
    if (g_sess.connected() && cellsync::downed() && !g_end_go && !g_switch_go) {
        // BUG-1685 (#2): block Cell stage-end sequence while Knocked Out.
        feed(i18n::tr("You cannot advance to Creature Stage while knocked out!"));
        return;
    }
    if (own_end_hold(true))
        return;
    // BUG-1469, cell.end_click off (the twin): the order of 0.7.15 / PR #209's BUG-9266, the host's end sequence first
    // (its white picture), the hold at the switch after it; the switch vote does not start before every bar is full
    if (!g_end_go && !g_switch_go && g_sess.role() == net::Role::Host && game::mode_id() == modes::kCell &&
        own_progress::active() && !own_progress::end_click_fix() && !g_vote.active && !own_progress::all_full()) {
        LOG("the Creature stage: the end sequence runs, the switch waits for every player's bar after it (cell.end_click off)");
        o_CellStageEnd();
        return;
    }
    if (!g_switch_world_fix || g_end_go || g_switch_go || !switch_hold(true, __builtin_return_address(0))) {
        g_end_go = false;
        if (g_sess.role() == net::Role::Host && g_sess.connected())
            history::host_sync_now();
        o_CellStageEnd();
    }
}

// BUG-0404 (the busy gate): an action vote's result (a superweapon ...) ran the moment the vote
// ended, also during a cinematic, a pause or a load. It now waits at the gate (busy::kActionGate):
// a pause as long as it lasts, the rest at most 60 s; it is dropped when the stage was left.
busy::Wait g_vote_action_wait;
bool g_vote_action_told = false;
uint32_t g_vote_action_mode = 0;
uint32_t g_vote_action_stage_epoch = 0;
uint32_t g_vote_action_world_serial = 0;
uint64_t g_vote_action_gen = 1;

struct QueuedVoteAction {
    uint64_t gen = 0;
    uint32_t mode = 0;
    uint32_t stage_epoch = 0;
    uint32_t world_serial = 0;
    std::function<void()> fn;
};

void vote_action_cancel()
{
    ++g_vote_action_gen;
    g_vote_action_due = nullptr;
    g_vote_action_wait = {};
    g_vote_action_told = false;
    g_vote_action_mode = 0;
    g_vote_action_stage_epoch = 0;
    g_vote_action_world_serial = 0;
}

LIFECYCLE_STATE("core.vote_action", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { vote_action_cancel(); },
                []() -> size_t { return g_vote_action_due ? 1 : 0; });

void vote_action_tick(double now)
{
    if (!g_vote_action_due)
        return;
    if (!g_sess.connected() ||
        (g_vote_action_world_serial && world_id::tracker().cur.serial != g_vote_action_world_serial) ||
        (g_vote_action_stage_epoch && game::stage_epoch(g_vote_action_mode) != g_vote_action_stage_epoch)) {
        LOG("the vote's action is dropped: the session or world changed");
        vote_action_cancel();
        return;
    }
    unsigned all = game_busy();
    if (game::mode_id() != g_vote_action_mode && !(all & (busy::kLoading | busy::kEditor))) {
        LOG("the vote's action is dropped: the stage was left");
        vote_action_cancel();
        return;
    }
    unsigned b = all & busy::kActionGate;
    if (busy::hold(g_vote_action_wait, b, now, 60.0, busy::kPaused)) {
        if (!g_vote_action_told) {
            g_vote_action_told = true;
            g_vote_stats.vote_actions_waited++;
            LOG("the vote's action waits: the game is busy (%s)", busy::names(b).c_str());
        }
        return;
    }
    QueuedVoteAction qa{g_vote_action_gen, g_vote_action_mode, g_vote_action_stage_epoch,
                        g_vote_action_world_serial, std::move(g_vote_action_due)};
    g_vote_action_due = nullptr;
    g_vote_action_wait = {};
    g_vote_action_told = false;
    g_vote_action_mode = 0;
    g_vote_action_stage_epoch = 0;
    g_vote_action_world_serial = 0;
    sk_post_outside_frame(H, [act = std::move(qa)]() {
        if (act.gen != g_vote_action_gen || !g_sess.connected() ||
            (act.world_serial && world_id::tracker().cur.serial != act.world_serial) ||
            (act.stage_epoch && game::stage_epoch(act.mode) != act.stage_epoch))
            return;
        g_vote_stats.vote_actions_run++;
        if (act.fn)
            act.fn();
    });
}

void finish_vote(const char* why)
{
    if (!g_vote.active)
        return;
    void* req = g_vote.request;
    bool was_stage_end = g_vote_stage_end || vote_next_stage() != (uint8_t)rivals::Stage::None;
    g_vote.active = false;
    g_vote_stage_end = false;
    g_vote_superweapon = false;
    g_vote_next_stage = (uint8_t)rivals::Stage::None;
    g_vote_has_next_stage = false;
    g_vote_stuck_asked.clear();
    if (was_stage_end && g_sess.role() == net::Role::Host)
        history::host_sync_now();
    g_held_mate = 0; // BUG-1245: the editor follows (its return rebuilds the pool)
    {
        int ready = 0, n = 0;
        for (auto& p : g_sess.players()) {
            n++;
            ready += g_lobby.is_ready(p.id);
        }
        trace::line("vote", "end: %s, ready %d/%d after %.1f s, editor=%s", why, ready, n, H->time_seconds() - g_vote.t0,
                    trace::hex(g_vote.editor).c_str());
    }
    broadcast_vote();
    if (g_vote_opened_ui)
        coop_ui::open(false);
    g_vote_opened_ui = false;
    notify::dismiss_kind("vote"); // BUG-2260: clear stale vote prompt before posting completion notice
    notice(g_vote_done + " (" + i18n::tr(why) + ")", -1);
    if (g_vote_action) {
        // BUG-0404: vote_action_tick runs it at the busy gate
        g_vote_action_due = std::move(g_vote_action);
        g_vote_action = nullptr;
        g_vote_action_wait = {};
        g_vote_action_told = false;
        g_vote_action_mode = game::mode_id();
        g_vote_action_stage_epoch = game::stage_epoch(g_vote_action_mode);
        g_vote_action_world_serial = world_id::tracker().cur.serial;
        vote_action_tick(H->time_seconds());
    }
    if (req) { // the editor opens from submit_tick (outside the frame) once no world save is written
        hold_submit(req);
        skg::vcall<int>(req, 2); // the vote's reference: hold_submit took its own
        submit_tick(H->time_seconds());
    }
}

void broadcast_vote(bool reset_ready)
{
    if (g_sess.role() != net::Role::Host)
        return;
    if (!g_vote.active || reset_ready)
        coop_ui::vote_changed();
    static uint32_t next_round = 0;
    if (!g_vote.active)
        g_vote.round = 0;
    else if (!g_vote.round || reset_ready) {
        if (++next_round == 0)
            ++next_round;
        g_vote.round = next_round;
    }
    VoteMsg msg;
    msg.active = g_vote.active;
    msg.left = (uint8_t)std::max(0, g_vote.left);
    msg.text = g_vote.text;
    msg.has_editor = true;
    msg.editor = g_vote.editor;
    uint8_t flags = 0; // BUG-0516 / GD-15 / GD-66 (older guests ignore unknown flag bits)
    if (g_vote.active && g_vote_action)
        flags |= kVoteAction;
    if (g_vote.active && g_vote_superweapon)
        flags |= kVoteSuperweapon;
    if (g_vote.active && reset_ready)
        flags |= kVoteResetReady;
    if (g_vote.active && g_vote.arrival && g_arrival_quiet_fix)
        flags |= kVoteArrival;
    msg.has_flags = true;
    msg.flags = flags;
    msg.has_round = true;
    msg.round = g_vote.round;
    msg.has_next_stage = true;
    msg.next_stage = g_vote.active ? g_vote_next_stage : (uint8_t)rivals::Stage::None;
    net::Writer w;
    msg.write(w);
    g_sess.broadcast_reliable(net::MSG_VOTE, w);
}

// GD-15 & GD-66 (BUG-1817): "No / Not yet" vote response (wire-compatible MSG_READY u8=2).
// For Civ superweapon action votes, any rejection vetoes and cancels immediately; for normal votes, notifies the lobby.
void handle_vote_reject(uint8_t from)
{
    if (!g_vote.active || g_sess.role() != net::Role::Host)
        return;
    g_vote_stats.vote_rejected++;
    g_lobby.set_ready(from, false);
    g_lobby.dirty = true;
    std::string nm = g_sess.name_of(from);
    if (nm.empty())
        nm = "P" + std::to_string(from);
    if (g_vote_superweapon) {
        trace::line("vote", "player %u (%s) vetoed superweapon vote '%s'", (unsigned)from, nm.c_str(), g_vote.text.c_str());
        drop_vote("vetoed");
        notice(nm + i18n::tr(" vetoed the superweapon: cancelled"), -1);
    } else {
        trace::line("vote", "player %u (%s) voted Not yet on '%s'", (unsigned)from, nm.c_str(), g_vote.text.c_str());
        notice(nm + i18n::tr(" voted Not yet"), -1);
    }
}

void vote_reject()
{
    if (!g_vote.active || !g_sess.connected())
        return;
    if (g_sess.role() == net::Role::Client) {
        g_vote.sync_initial_ready = false;
        g_lobby.set_ready(g_sess.my_id(), false);
        net::Writer w;
        w.u8(2); // GD-66: reject / veto (older hosts treat non-zero as ready, 0.8.8.2+ hosts call handle_vote_reject)
        w.u32(g_vote.round);
        g_sess.send_reliable_to(0, net::MSG_READY, w);
        g_lobby.dirty = true;
    } else {
        handle_vote_reject(0);
    }
}

// BUG-0516: the host evolves now; every guest may open its own editor of the same id
void broadcast_offer(uint32_t editor, const std::string& text)
{
    net::Writer w;
    w.u8(0); // not a vote: an older guest takes it as the end of no vote
    w.u8((uint8_t)kOfferSeconds);
    w.str8(text);
    w.u32(editor);
    w.u8(kVoteOffer);
    g_sess.broadcast_reliable(net::MSG_VOTE, w);
    g_vote_stats.offers_sent++;
    trace::line("vote", "offer sent: '%s' editor=%s", text.c_str(), trace::hex(editor).c_str());
}

// guest: the offer ends (taken, expired, the stage or the session left)
void offer_end(const char* why)
{
    if (!g_offer_editor)
        return;
    trace::line("vote", "offer of editor %s ends: %s", trace::hex(g_offer_editor).c_str(), why);
    g_offer_editor = 0;
    coop_ui::vote_changed(); // BUG-2026: clear lobby Evolve-now button state immediately
    if (g_offer_opened_ui && !g_vote.active)
        coop_ui::open(false);
    g_offer_opened_ui = false;
    g_lobby.dirty = true;
}

// guest: "Evolve now": the own editor opens when the stage has settled (own_editor_tick)
void offer_take()
{
    uint32_t id = g_offer_editor;
    if (!id)
        return;
    if (revive::down()) {
        feed(i18n::tr("Cannot enter editor while downed"));
        return;
    }
    g_vote_stats.offers_taken++;
    offer_end("taken");
    g_own_editor_due = id;
    g_own_editor_due_at = g_own_editor_due_first = H->time_seconds();
    feed(i18n::tr("evolution: your editor opens in a moment"));
}

void offer_tick(double now)
{
    if (!g_offer_editor)
        return;
    if (!g_sess.connected() || g_mode != modes::kCreature) {
        offer_end(!g_sess.connected() ? "the session ended" : "the stage was left");
        return;
    }
    if (now > g_offer_until) {
        g_vote_stats.offers_expired++;
        offer_end("time is up");
        feed(i18n::tr("evolution: you can evolve your creature at your nest later"));
    }
}


// the vote ends without its result: the editor request is released, the action is not run
void drop_vote(const char* why)
{
    if (!g_vote.active)
        return;
    LOG("the vote '%s' is dropped: %s", g_vote.text.c_str(), why);
    g_vote_stats.votes_dropped++;
    if (g_held_mate && cellsync::restore_mate(g_held_mate)) // BUG-1245: the stage goes on, its mate with it
        LOG("cell: the mate %08X is the mate again (the vote was dropped)", g_held_mate);
    g_held_mate = 0;
    void* req = g_vote.request;
    uint32_t dropped_mode = g_vote.mode;
    uint32_t dropped_editor = g_vote.editor;
    bool dropped_stage_end = g_vote_stage_end;
    g_vote = Vote{};
    g_vote_stage_end = false;
    g_vote_superweapon = false;
    g_vote_next_stage = (uint8_t)rivals::Stage::None;
    g_vote_has_next_stage = false;
    g_vote_action = nullptr;
    g_vote_stuck_asked.clear();
    if (dropped_stage_end) {
        if (dropped_mode == modes::kCiv && dropped_editor == designs::kShipEditor)
            unwind_civ_ship_launch("Civ stage-end ship vote dropped");
        else
            clear_stage_end_flag(dropped_mode, "stage-end vote dropped");
    }
    // on purpose with editor = 0 (g_vote was reset): the guests open no own editor for a cancelled
    // vote (BUG-0234); finish_vote broadcasts with the id. Do not keep the id here.
    notify::dismiss_kind("vote"); // BUG-2260: clear stale vote prompt before any cancel notice
    broadcast_vote();
    if (g_vote_opened_ui)
        coop_ui::open(false);
    g_vote_opened_ui = false;
    if (req)
        skg::vcall<int>(req, 2); // the vote's reference
}

static void cancel_vote_with_notice(const std::string& msg, const char* why)
{
    drop_vote(why);
    if (!msg.empty())
        notice(msg, -1);
}

// BUG-0801: a guest that plays another world of the host's stage ignores the host's vote (BUG-0702) and never sends
// MSG_READY: every vote of a 3-4 player session with one guest elsewhere ran into its 60 s timer. The vote counts
// only the players in the host's world now (own_world::peer_elsewhere: what that guest itself decides). Off: every
// player of the session (0.7.12).
static bool g_vote_present_fix = true;
COOP_FIX("core.vote_present", "BUG-0801", g_vote_present_fix, "core: a vote does not wait for a guest that plays another world");
static int g_vote_away_last = 0;
// BUG-1239 (players' video: while one player was in the evolution editor the other's screen stayed black): the host's
// evolution vote (the Cell mating call; the game has already faded its picture out and holds the editor request) waited
// for every guest's I'm ready, also for a guest that sat in its own editor at that moment (its own mating call opens it
// without a vote, docs/09-coop-design.md 9.4.1): that guest cannot answer, so the host stared at a black screen until
// the 60 s ran out. On: a guest whose game is in an editor is not waited for (it evolves already); the vote ends as
// soon as the others are ready (BUG-1239).
// BUG-1369 (vote_net_4p, lab 20261120-133703): BUG-1239's rule was meant for the evolution vote (the game holds the
// host's editor request behind a faded picture; the guest in its own editor evolves already) but its check ran in every
// vote: an action vote (the Cell -> Creature switch, a superweapon, coop.vote action) passed without the ready of a guest
// that sat in its editor, although nothing on the host waits behind an action vote and the action changes that guest's
// game too. On: only a vote for an editor skips a guest in its own editor; an action vote waits for its ready (or its
// leave, or the 60 s) as before 0.7.15.1. Off: every vote skips it (0.7.15.1).
static bool g_vote_editor_evo_fix = true;
COOP_FIX("core.vote_editor_evo_only", "BUG-1369", g_vote_editor_evo_fix,
         "core: only the evolution vote skips a guest in its own editor; an action vote (stage switch, superweapon) waits for its ready");
static unsigned g_vote_in_editor = 0; // tests (coop.vote): votes that stopped waiting for a guest in its editor
static int g_vote_editor_last = 0;
static bool peer_in_editor(uint8_t id)
{
    auto it = g_remotes.find(id);
    if (it == g_remotes.end() || it->second.echo || it->second.buf.empty())
        return false;
    uint32_t m = it->second.buf.latest().mode;
    return m == modes::kEditor || m == modes::kEdit;
}
unsigned vote_in_editor_count() { return g_vote_in_editor; }
// BUG-1420 (the reverse of PR #216 / BUG-1419, the owner's rule): a guest whose game stands (its own editor's load, a
// dialog, a hang) sends no state; the host's session drops it after 30 s without a packet (net.timeout_told: told), but
// while its window pumps messages the keepalive (coop.cpp, BUG-0687) answers for it and the link lives on: the host's
// vote waited for its ready until the 60 s ran out (an evolution vote holds the host's editor request behind a faded
// picture; a guest that froze while its own editor loaded had not told its editor yet, BUG-1239 did not skip it). On:
// a guest the vote waits for whose game sent no state for kStuckS is removed from the session with a REJECT that says
// why (it may join again); the vote goes on without it. Off: waited for until the vote's time is up (0.7.16).
static bool g_vote_stuck_fix = true;
COOP_FIX("core.vote_stuck_kick", "BUG-1420", g_vote_stuck_fix,
         "core: a guest whose game stands 30 s (stuck in its editor's load, a dialog) while a vote waits for it is removed "
         "from the session, told why, and may join again; the host is not held");
constexpr double kStuckS = 30.0; // as the session's timeout for a silent link (net::Session::timeout_ms)
static unsigned g_vote_stuck_kicks = 0; // tests (coop.vote): guests removed for a game that stood during a vote
unsigned vote_stuck_kicks() { return g_vote_stuck_kicks; }
static bool vote_kick_stuck(uint8_t id, double now)
{
    if (!g_vote_stuck_fix)
        return false;
    auto it = g_remotes.find(id);
    if (it == g_remotes.end() || it->second.echo || it->second.buf.empty())
        return false;
    double age = it->second.buf.age(now);
    uint32_t m = it->second.buf.latest().mode;
    // GD-66 (BUG-1817): slow-loading or editing Guests get 120 s grace (matching host_busy::kLongWaitMs)
    // before stuck-kick fires so they are never kicked and stripped of Rivals Influence during load screens.
    const double limit =
        (m == modes::kLoad || m == modes::kEditor || m == modes::kEdit || host_busy_guest_long_waiting(id))
            ? (busy_model::kLongWaitMs / 1000.0)
            : kStuckS;
    if (age < limit)
        return false;
    const uint32_t jser = it->second.join_serial;
    if (auto ait = g_vote_stuck_asked.find(id);
        ait != g_vote_stuck_asked.end() && ait->second.join_serial == jser && now - ait->second.at < 5.0)
        return true; // asked already: the session removes it at its next update
    std::string name = g_sess.name_of(id);
    char text[200];
    snprintf(text, sizeof text,
             "your game stood %.0f s (%s) while the vote '%s' waited for it: the host went on; join again", age,
             m == modes::kEditor || m == modes::kEdit ? "in its editor" : "not responding", g_vote.text.c_str());
    if (!g_sess.kick(id, text))
        return false;
    g_vote_stuck_asked[id] = VoteStuckAsked{now, jser};
    g_vote_stuck_kicks++;
    LOG("vote: player %u (%s) sent no state for %.1f s (mode %08X): removed from the session, it may join again "
        "(BUG-1420)", (unsigned)id, name.c_str(), age, m);
    trace::line("vote", "player %u stuck %.1f s: removed (BUG-1420)", (unsigned)id, age);
    notice(name + i18n::tr("'s game stood ") + std::to_string((int)age) +
           i18n::tr(" s: removed from the session (it can join again)"), -1);
    return true;
}
void vote_tick(double now)
{
    if (!g_vote.active || g_sess.role() != net::Role::Host)
        return;
    if (g_vote.guest_requester && !same_requester(g_vote.guest_requester, g_vote.requester_join)) {
        std::string msg = g_vote.text + i18n::tr(": cancelled (the requester left)");
        cancel_vote_with_notice(msg, "the superweapon requester left");
        return;
    }
    if (g_vote_scope_fix) {
        uint32_t w = modes::current_world();
        if (game::mode_id() != g_vote.mode || (g_vote.world && w && w != g_vote.world)) {
            std::string msg = g_vote.text + i18n::tr(": cancelled (the stage was left)");
            cancel_vote_with_notice(msg, "the stage was left");
            return;
        }
    }
    g_vote.left = (int)(60 - (now - g_vote.t0));
    if (g_vote.request && g_vote.mode == modes::kCell)
        if (uint32_t m = cellsync::forget_mate()) {
            g_held_mate = m;
            g_vote_mates_held++;
            LOG("cell: the vote holds the editor: the mate %08X does not meet our cell again (BUG-1245)", m);
        }
    if (g_vote.arrival) // BUG-0315: a guest that plays the host's Creature world now voted for it in Cell
        for (auto& [id, r] : g_remotes) {
            if (r.echo || r.buf.empty() || g_lobby.is_ready(id))
                continue;
            const auto& ls = r.buf.latest();
            if (same_place(ls) && (ls.flags & net::PF_IN_WORLD)) {
                g_lobby.set_ready(id, true);
                g_lobby.dirty = true;
                g_vote_stats.switch_arrivals++;
                trace::line("vote", "player %u arrived in the Creature stage: ready (BUG-0315)", (unsigned)id);
            }
        }
    bool all = true;
    int away = 0, editing = 0, onway = 0, arriving = 0, in_world = 0;
    for (auto& p : g_sess.players()) {
        if (p.id != 0 && g_vote_present_fix && own_world::peer_elsewhere((uint8_t)p.id)) {
            away++; // BUG-0801: plays another world, ignores the vote (BUG-0702): not waited for
            continue;
        }
        in_world++;
        if (p.id != 0 && g_vote.arrival && !g_lobby.is_ready(p.id) &&
            peer_takes_arrival_editor((uint8_t)p.id)) {
            if (g_arrival_wait_fix) { // BUG-1336: a quick arrival is waited for
                auto rit = g_remotes.find(p.id);
                bool flight = (rit != g_remotes.end() && rit->second.needs_world) || world::share_in_flight((uint8_t)p.id);
                if (arrival_rule::waits_for(peer_in_editor((uint8_t)p.id), flight, now - g_vote.t0,
                                            world::since_share((uint8_t)p.id))) {
                    arriving++;
                    all = false;
                    continue;
                }
            }
            onway++; // BUG-1245: on its way, it opens its own editor when it arrives (BUG-1240): not waited for
            continue;
        }
        // BUG-1798 (DESIGN-08), BUG-1946: explicit per-vote skip-editors flag; never skip editing guests during
        // superweapon votes (superweapons require unanimous explicit consent).
        if (p.id != 0 && !(g_vote_editor_evo_fix && g_vote_action) && !g_vote_superweapon &&
            !g_lobby.is_ready(p.id) && peer_in_editor((uint8_t)p.id)) {
            editing++; // BUG-1239: in its own editor, it cannot answer: not waited for
            continue;
        }
        if (p.id != 0 && !g_lobby.is_ready(p.id) && vote_kick_stuck((uint8_t)p.id, now)) {
            if (g_vote_superweapon)
                all = false; // wait until the kicked peer actually leaves before resolving a superweapon vote
            continue; // BUG-1420: its game stood 30 s: removed at the session's next update
        }
        all &= g_lobby.is_ready(p.id);
    }
    if (editing != g_vote_editor_last) {
        g_vote_editor_last = editing;
        if (editing) {
            g_vote_in_editor++;
            trace::line("vote", "%d player(s) in their own editor: not waited for (BUG-1239)", editing);
        }
    }
    if (onway != g_arrival_onway_last) {
        g_arrival_onway_last = onway;
        if (onway) {
            g_arrival_not_waited++;
            trace::line("vote", "%d player(s) on their way to the Creature stage: not waited for, their own editor opens "
                                "when they arrive (BUG-1245)", onway);
        }
    }
    if (arriving != g_arrival_waiting_last) {
        if (arriving > g_arrival_waiting_last)
            g_arrival_waited++;
        g_arrival_waiting_last = arriving;
        trace::line("vote", "%d player(s) arriving in the Creature stage: waited for (BUG-1336)", arriving);
    }
    if (away != g_vote_away_last) {
        g_vote_away_last = away;
        trace::line("vote", "%d player(s) in another world: not waited for (BUG-0801)", away);
    }
    if (g_vote_start_fix && g_vote_superweapon && in_world <= 1) {
        // BUG-1946: never auto-fire a superweapon solo if no other in-world player can vote.
        std::string msg = g_vote.text + i18n::tr(": cancelled (alone)");
        cancel_vote_with_notice(msg, "alone");
    } else if (all)
        finish_vote("everybody is ready");
    else if (g_vote.left <= 0) {
        // GD-15 (BUG-1817): Civ superweapon votes fail closed on timeout instead of auto-firing.
        if (g_vote_superweapon) {
            std::string msg = g_vote.text + i18n::tr(": cancelled (time is up)");
            cancel_vote_with_notice(msg, "time is up");
        } else {
            finish_vote("time is up");
        }
    } else if (g_sess.players().size() <= 1)
        finish_vote("alone");
    else if (now - g_vote_last_send > 1.0) {
        g_vote_last_send = now;
        broadcast_vote();
    }
}

// The guest's own editor after the vote opens once its stage has settled. At the start of the
// Creature stage the world arrives a few seconds before the vote ends; an editor opened 4 s after
// that load came up without its interface (no parts, no buttons, cancel did nothing) and the guest
// was stuck in it (coop_editor_desync.py, 2026-10-24, also with 5 s of waiting). The planet showed
// 6-15 s after the avatar appeared (the screen stayed black before). It waits until the avatar has
// played for 15 s and no cinematic or caption is up, at most 90 s.
// (g_own_editor_due, g_own_editor_due_at, g_own_editor_due_first defined above)
// BUG-1240 (players' video: at Cell -> Creature one player had the Creature editor, the other a black screen, and both
// played the same creature afterwards): the first Creature editor's vote (the landfall editor, BUG-0315's arrival vote)
// ends when every guest arrived in the host's Creature world, or after 60 s. A guest whose way there was slow (the
// host's Creature world still on its way over a slow link, its load, its galaxy menu) was not in Creature when the
// vote ended, so it got no own editor at all: it arrived while the host was in its editor, played the world's species
// (the host's creature) and then followed the host's evolved one (BUG-0508). On: the landfall editor's end keeps the
// guest's own editor due while it is on its way (Cell, the galaxy menu, the load); its 90 s start when it arrives in
// Creature (at most 300 s in all). Off: no own editor unless the guest is in Creature when the vote ends (0.7.15).
static bool g_own_editor_arrival_fix = true;
COOP_FIX("core.own_editor_arrival", "BUG-1240", g_own_editor_arrival_fix,
         "core: a guest still on its way to the host's Creature world when the first Creature editor's vote ends gets its own editor when it arrives");
// BUG-1421 (audit CORE-2): a guest in the Creature stage whose avatar is not there yet (the landing, the stage's entry
// after the host's world loaded) when the landfall editor's vote ended fitted neither rule above: the vote-end branch
// wants the avatar, BUG-1240's wants a mode before Creature. The host does not wait for such a guest (BUG-1245's
// "on its way"), so the vote ended right then and the guest lost its first own Creature editor. On: such a guest keeps
// its own editor due as one on its way (it opens 15 s after the avatar is there, as BUG-1240's). Off: lost (0.7.16).
static bool g_own_editor_no_avatar_fix = true;
COOP_FIX("core.own_editor_no_avatar", "BUG-1421", g_own_editor_no_avatar_fix,
         "core: a guest in the Creature stage without its avatar yet when the first Creature editor's vote ends gets its own editor when the avatar is there");
static double g_vote_noavatar_until = 0; // tests (coop.vote noavatar <s>): a vote's end in that time sees no avatar here
static bool g_own_editor_arriving = false; // the due own editor waits for this guest's arrival in Creature
static unsigned g_own_editor_arrivals = 0; // tests (coop.vote): own editors kept for an arrival
bool g_own_editor_queued = false;
static double g_own_editor_hold_until = 0; // tests (coop.vote hold <s>): the own editor waits until then
void* g_settle_avatar = nullptr;
double g_settle_since = 0;
bool pause_ui_up();

// BUG-0920: the game's "an editor of the stage is pending" flag left set with no editor coming. The creature
// stage's evolution request (its message handler 0xD42E50, the mating call) sets the byte 0x1686AF0 after
// EditorRequest::Submit whatever Submit answered, and only the next mode switch clears it (0xB5F19D). While it is
// set the frame function 0xB5EAE0 skips the stage's own drawing: the world and the whole game HUD are gone, the
// screen is black with only the mod's overlay, for good (60 s, input and F9 change nothing; the byte written back
// to 0 brings the picture back within a frame). A request the mod's Submit hook refuses and never submits later
// (creature.mode host: a guest's own evolution request, 0.7.12) left the guest like that; a held request that
// is dropped, or one the game's own Submit refuses, would too. On: when the flag is set in a stage and nothing
// will open an editor (no vote, no held or queued request, no own editor due, no mode switch pending, no request
// submitted in the last 15 s), it is cleared: at once after a refusal, else after 1 s of that state. Off: as before.
bool g_evo_flag_fix = true;
COOP_FIX("core.evo_flag_clear", "BUG-0920", g_evo_flag_fix,
         "core: an editor request that is refused or dropped does not leave the stage's screen black (the game's editor-pending flag is cleared)");
double g_evo_flag_idle_since = 0;
// C3 (BUG-1142): an editor is on its way on this game (a vote, a held or queued request, the own editor, a request
// submitted in the last 15 s; as evo_flag_tick reads it): the pause reason 0x4BF38A6 is then no Sporepedia
bool editor_coming(double now)
{
    return g_vote.active || g_submit_later || g_submit_queued || g_own_editor_due || g_own_editor_queued ||
           mode_switch_pending() || now - g_editor_submitted_at < 15.0;
}

int evo_flag_now()
{
    uintptr_t f = H->sym("SporeCoop::CreatureEvolutionPending_flag");
    return f ? *(uint8_t*)f : -1;
}
void evo_flag_tick(double now)
{
    // BUG-1265: creature.mode host: a guest's mate never meets its cell (no evolution of its own in that mode)
    bool one_guest = g_refused_mate_fix && g_sess.connected() && g_sess.role() == net::Role::Client &&
                     host_creature_mode() && game::mode_id() == modes::kCell;
    if (g_refused_mate_due || one_guest) {
        bool refused = g_refused_mate_due;
        g_refused_mate_due = false;
        if (uint32_t m = cellsync::forget_mate()) {
            g_refused_mates++;
            LOG("cell: the mate %08X does not meet our cell (creature.mode host: the host evolves, %s, BUG-1265)", m,
                refused ? "after a refused request" : "at the mating call");
            feed(i18n::tr("the host evolves the cell for everybody (session setting: one creature for everyone)"));
        }
    }
    bool refused = g_evo_flag_refused;
    g_evo_flag_refused = false;
    uintptr_t f = g_evo_flag_fix ? H->sym("SporeCoop::CreatureEvolutionPending_flag") : 0;
    if (!f || !*(uint8_t*)f || !stage_mode(game::mode_id())) {
        g_evo_flag_idle_since = 0;
        return;
    }
    if (refused) {
        // Audit #316 #3: an explicitly refused request must clear 0x01686AF0 even if an unrelated vote or
        // deferred own-editor is pending (only skip if an actual mode switch or queued submit is in flight).
        if (mode_switch_pending() || g_submit_queued) {
            g_evo_flag_idle_since = 0;
            return;
        }
    } else {
        if (g_vote.active || g_submit_later || g_submit_queued || g_own_editor_due || g_own_editor_queued ||
            mode_switch_pending() || now - g_editor_submitted_at < 15.0) {
            g_evo_flag_idle_since = 0;
            return;
        }
        if (!g_evo_flag_idle_since)
            g_evo_flag_idle_since = now;
        if (now - g_evo_flag_idle_since < 1.0)
            return;
    }
    *(uint8_t*)f = 0;
    g_evo_flag_idle_since = 0;
    g_vote_stats.evo_flags_cleared++;
    LOG("evolution: the game's editor-pending flag was left set with no editor coming (%s): cleared, the stage is drawn again (BUG-0920, %u)",
        refused ? "the request was refused" : "nothing pending for 1 s", g_vote_stats.evo_flags_cleared);
}

// BUG-0404 (the busy gate): the guest's own editor waited for a cinematic but not for a pause: due
// while the guest's game time stood (the pause menu, the Sporepedia, My Collections) it was dropped
// for good ("your editor did not open (pause menu)") or opened under the Sporepedia. It now waits at
// the gate (busy::kEditorGate) while the 90 s limit counts only the time the game was not paused, and
// a pause menu found by the outside-frame check makes it wait again instead of dropping it.
double g_own_editor_last_tick = 0;

void own_editor_tick(double now)
{
    // Audit #316 P2 #3: keep g_own_editor_dna_before synced with live Creature DNA until OnModeChange
    // actually enters kEditor/kEdit so mid-window MSG_DNA gains before editor entry are never misclassified
    // as part-removal refunds (+2 delta).
    if (g_own_editor_charge_due && !g_own_editor_entered) {
        if (g_mode == modes::kEditor || g_mode == modes::kEdit) {
            g_own_editor_entered = true;
        } else if (g_mode == modes::kCreature) {
            g_own_editor_dna_before = game::dna();
        }
    }
    void* av = g_mode == modes::kCreature ? game::avatar() : nullptr;
    if (av != g_settle_avatar) {
        g_settle_avatar = av;
        g_settle_since = now;
    }
    double dt = g_own_editor_last_tick ? now - g_own_editor_last_tick : 0;
    g_own_editor_last_tick = now;
    if (!g_own_editor_due || g_own_editor_queued)
        return;
    if (host_creature_mode() && g_sess.role() == net::Role::Client) { // F5 (BUG-0769): the host evolves for everybody
        g_own_editor_due = 0;
        return;
    }
    if (g_own_editor_arriving) { // BUG-1240: on its way to the host's Creature world
        if (g_mode == modes::kCreature && av) {
            g_own_editor_arriving = false;
            g_own_editor_due_at = now; // the 90 s count from the arrival
            LOG("own editor: arrived in the Creature stage, the own editor opens when the stage has settled (BUG-1240)");
        } else if (now - g_own_editor_due_first > 300.0 || g_mode == modes::kTribe || g_mode == modes::kCiv ||
                   g_mode == modes::kSpace) {
            g_own_editor_arriving = false;
            g_own_editor_due = 0;
            LOG("own editor not opened: this guest did not arrive in the Creature stage (BUG-1240)");
            feed(i18n::tr("evolution: your editor did not open; evolve at your nest later"));
            return;
        } else {
            g_vote_stats.own_editor_waits++;
            return;
        }
    }
    unsigned b = game_busy() & busy::kEditorGate;
    if ((b & busy::kPaused) && dt > 0 && dt < 5.0)
        g_own_editor_due_at += dt; // a pause does not count against the 90 s (all in all 300 s)
    if (now - g_own_editor_due_at > 90.0 || now - g_own_editor_due_first > 300.0 ||
        (g_mode != modes::kCreature && stage_mode(g_mode))) {
        LOG("own editor not opened: the stage did not settle (or was left)");
        feed(i18n::tr("evolution: your editor did not open; evolve at your nest later"));
        g_own_editor_due = 0;
        return;
    }
    if (revive::down()) {
        // GD-07 (BUG-1817): never open the own editor while downed (wait until revived or respawned).
        if (dt > 0 && dt < 5.0)
            g_own_editor_due_at += dt;
        g_vote_stats.own_editor_waits++;
        return;
    }
    if (!av || !g_local || now - g_settle_since < 15.0 || now < g_own_editor_hold_until ||
        creations::avatar_swap_settling(now) || // BUG-0318
        world::cinematic_playing() || b || mode_switch_pending() || world::load_queued()) { // a received world loads first (BUG-0157)
        g_vote_stats.own_editor_waits++;
        return;
    }
    g_own_editor_queued = true;
    H->run_outside_frame( // editors create D3D resources: outside the frame
        [](void*) {
            g_own_editor_queued = false;
            uint32_t id = g_own_editor_due;
            if (!id)
                return;
            // the player may have left the stage since (pause menu "Exit to Main Menu")
            if (game::mode_id() != modes::kCreature || mode_switch_pending() || world::load_queued())
                return; // own_editor_tick decides again
            // an editor opened under the pause menu or its "save your game?" boxes: a click on
            // "Don't Save" right after left the guest in a black editor for good
            if (pause_ui_up())
                return; // BUG-0404: own_editor_tick waits for the pause (or a message box) to go
            g_own_editor_due = 0;
            bool ok = open_own_editor(id);
            LOG("own editor %s (%.1f s after the vote)", ok ? "opened" : "not opened",
                H->time_seconds() - g_own_editor_due_at);
        },
        nullptr);
}

// ---- Stage E2: contained vote/editor hooks, message handler, session resets, and narrow accessors ----
void vote_install_hooks()
{
    if (uintptr_t a = H->sym("Simulator::CreatureSelectionUI"))
        H->hook_create(M, (void*)a, (void*)h_SelectUI, (void**)&o_SelectUI);
    *(int32_t*)(g_blank_e84 + 0x32C) = -1;
    if (uintptr_t a = H->sym("Simulator::CreatureStageEventHandler"))
        H->hook_create(M, (void*)a, (void*)h_StageMsg, (void**)&o_StageMsg);
    if (uintptr_t a = H->sym("Editors::EditorRequest::Submit"))
        H->hook_create(M, (void*)a, (void*)h_Submit, (void**)&o_Submit);
    if (uintptr_t a = H->sym("SporeCoop::CellStage_ToCreature")) // BUG-0315
        H->hook_create(M, (void*)a, (void*)h_CellToCreature, (void**)&o_CellToCreature);
    if (uintptr_t a = H->sym("SporeCoop::CellStage_End")) // BUG-1269
        H->hook_create(M, (void*)a, (void*)h_CellStageEnd, (void**)&o_CellStageEnd);
    if (uintptr_t a = H->sym("SporeCoop::CreatureGame_HandleMessage")) // BUG-0466
        H->hook_create(M, (void*)a, (void*)h_CreatureGameMsg, (void**)&o_CreatureGameMsg);
    if (uintptr_t a = H->sym("SporeCoop::Simulator_HandleMessage"))
        H->hook_create(M, (void*)a, (void*)h_SimMsg, (void**)&o_SimMsg);
    if (uintptr_t a = H->sym("Editors::cEditor::GetBlockingErrors"))
        H->hook_create(M, (void*)a, (void*)h_BlockingErrors, (void**)&o_BlockingErrors);
}

uint32_t handle_vote_message(net::Reader& r)
{
    VoteMsg msg;
    if (!msg.read(r))
        return 0;
    const bool on = msg.active;
    const int left = msg.left;
    const std::string& text = msg.text;
    const bool has_editor = msg.has_editor;
    const uint32_t editor = msg.editor;
    const uint8_t flags = msg.flags;
    if (flags & kVoteOffer) { // the host evolves now: this guest may follow with its own editor
        if (!editor || (g_vote_world_fix && guest_elsewhere()) || g_mode != modes::kCreature || !g_local ||
            g_own_editor_due || host_creature_mode()) { // F5: the host evolves for everybody
            trace::line("vote", "offer '%s' not taken: %s", text.c_str(),
                        g_mode != modes::kCreature || !g_local ? "not playing the Creature stage" : "another world or an editor due");
            return 0;
        }
        g_vote_stats.offers_got++;
        g_offer_editor = editor;
        g_offer_received_at = H->time_seconds();
        g_offer_until = g_offer_received_at + (left > 0 ? left : kOfferSeconds);
        coop_ui::vote_changed(); // BUG-2026: disarm stale Ready clicks when the button switches to Evolve now
        trace::line("vote", "offer by the host: '%s' editor=%s", text.c_str(), trace::hex(editor).c_str());
        feed(text);
        if (!coop_ui::is_open()) {
            g_offer_opened_ui = true;
            coop_ui::open_for_vote();
        }
        g_lobby.dirty = true;
        return 0;
    }
    // BUG-0420: a guest that plays another world of the host's stage takes no part in the host's vote
    // (no vote screen, no evolution editor of the host's world); a vote it saw start here still ends
    if (g_vote_world_fix && !g_vote.active && guest_elsewhere()) {
        g_wstate.vote_elsewhere++;
        if (on)
            trace::line("vote", "by the host: '%s' not taken, this guest plays another world", text.c_str());
        return 0;
    }
    bool started = on && !g_vote.active, ended = !on && g_vote.active;
    if (on || (g_vote_drop_editor_fix && ended && has_editor))
        g_vote.editor = editor; // a cancelled vote ends with 0 (BUG-0234)
    // the evolution starts: everybody evolves its own creature in its own editor (own_editor_tick)
    // F5 (BUG-0769): creature.mode host: no own editor, the host's evolution comes as the new species
    // BUG-1421 (tests: coop.vote noavatar <s> makes this end see no avatar)
    bool have_local = g_local && !(ended && H->time_seconds() < g_vote_noavatar_until);
    // BUG-1421 (CORE-2): in Creature without the avatar yet (its landing): on its way too
    bool landing = g_own_editor_no_avatar_fix && g_mode == modes::kCreature && !have_local;
    if (ended && g_vote.editor && g_mode == modes::kCreature && have_local && !(g_vote_world_fix && guest_elsewhere()) &&
        !host_creature_mode()) {
        g_own_editor_due = g_vote.editor;
        g_own_editor_due_at = g_own_editor_due_first = H->time_seconds();
        g_own_editor_arriving = false;
    } else if (ended && g_own_editor_arrival_fix && g_vote.editor == kEditorLandfall &&
               (landing || (g_mode != modes::kCreature && g_mode != modes::kTribe && g_mode != modes::kCiv &&
                            g_mode != modes::kSpace)) &&
               !(g_vote_world_fix && guest_elsewhere()) && !host_creature_mode()) {
        // BUG-1240: the first Creature editor's vote ended while this guest is still on its way to the host's
        // Creature world (Cell, the galaxy menu, the load, BUG-1421: the landing without its avatar yet): its
        // own editor opens when it has arrived
        g_own_editor_due = g_vote.editor;
        g_own_editor_due_at = g_own_editor_due_first = H->time_seconds();
        g_own_editor_arriving = true;
        g_own_editor_arrivals++;
        LOG("own editor: the first Creature editor's vote ended before this guest arrived (%s%s): it opens after the arrival (BUG-1240)",
            modes::mode_name(g_mode), landing ? ", no avatar yet, BUG-1421" : "");
        feed(i18n::tr("Evolution: your own editor opens when you arrive in the Creature stage"));
    }
    const uint32_t ended_editor = (ended && g_vote.editor) ? g_vote.editor : 0u;
    g_vote.active = on;
    g_vote.round = on && msg.has_round ? msg.round : 0;
    g_vote.left = left;
    g_vote.text = text;
    // BUG-2157: always refresh the target stage on start, timer tick, ready reset, and end.
    g_vote_has_next_stage = on && msg.has_next_stage;
    g_vote_next_stage = (on && msg.has_next_stage && msg.next_stage < (uint8_t)rivals::kStages)
                            ? msg.next_stage
                            : (uint8_t)rivals::Stage::None;
    g_vote_is_action_remote = on && (flags & kVoteAction) != 0;
    g_vote_is_sw_remote = on && (flags & kVoteSuperweapon) != 0;
    if (started || ended)
        trace::line("vote", "%s by the host: '%s' editor=%s%s", started ? "started" : "ended", text.c_str(),
                    trace::hex(editor).c_str(),
                    ended && g_own_editor_due ? ": the own editor opens when the stage has settled" : "");
    // A one-shot reset accompanies the host's mode change. Periodic updates must preserve new clicks.
    if (started || (g_vote_reset_fix && on && (flags & kVoteResetReady))) {
        g_vote.sync_initial_ready = g_vote_ready_fix && g_vote_is_sw_remote;
        g_lobby.set_ready(g_sess.my_id(), false);
        g_lobby.dirty = true;
    }
    const bool quiet_arrival = g_arrival_quiet_fix && (flags & kVoteArrival) != 0;
    if (started && !quiet_arrival) {
        g_vote_opened_ui = !coop_ui::is_open();
        coop_ui::open_for_vote();
    } else if (started) {
        g_vote_opened_ui = false;
    }
    if (ended)
        notify::dismiss_kind("vote"); // BUG-2260: drop stale vote toast on guest too
    if (ended || (on && (flags & kVoteResetReady)))
        coop_ui::vote_changed();
    if (ended && g_vote_opened_ui) {
        coop_ui::open(false);
        g_vote_opened_ui = false;
    }
    return ended_editor;
}

void vote_session_end()
{
    if (g_vote_scope_fix)
        drop_vote("the session ended");
    vote_action_cancel(); // BUG-0404: a result still waiting at the busy gate or queued outside frame ends with its session
}

void vote_core_state_end()
{
    if (g_own_editor_flags_fix && !(game::mode_id() == modes::kEdit || game::mode_id() == modes::kEditor)) {
        g_own_editor = false; // BUG-0811: (in an editor its result still comes, and charges, as in a game of one)
        g_own_editor_charge_due = false;
    }
    if (g_own_editor_end_fix) {
        g_own_editor_due = 0; // BUG-0234 (a task already queued reads it first and returns)
        g_own_editor_arriving = false; // BUG-1240
    }
}

void vote_on_editor_enter() { g_was_in_editor = true; }
void vote_on_editor_leave()
{
    g_own_editor = false;
    g_editor_left_at = H->time_seconds(); // BUG-0404: the evolution's cinematic starts now
}
bool vote_consume_was_in_editor()
{
    bool v = g_was_in_editor;
    g_was_in_editor = false;
    return v;
}
uint32_t vote_last_editor_req() { return g_last_editor_req; }
void vote_clear_last_editor_req() { g_last_editor_req = 0; }
uint32_t vote_last_stage() { return g_last_stage; }
void vote_set_last_stage(uint32_t to) { g_last_stage = to; }
bool vote_offer_click_guard(double now) { return now - g_offer_received_at < 0.5; }
void vote_reset_offer_received() { g_offer_received_at = 0.0; }
size_t vote_offer_received_held() { return g_offer_received_at != 0.0 ? 1u : 0u; }
const VoteStats& vote_stats() { return g_vote_stats; }
void set_own_keep_ctor(unsigned mask) { g_vote_stats.own_keep_ctor = mask; }
bool own_editor_active() { return g_own_editor; }
uint32_t own_editor_due() { return g_own_editor_due; }
bool own_editor_arriving() { return g_own_editor_arriving; }
unsigned own_editor_arrivals() { return g_own_editor_arrivals; }
void set_own_editor_hold_until(double t) { g_own_editor_hold_until = t; }
void set_vote_noavatar_until(double t) { g_vote_noavatar_until = t; }
uint32_t offer_editor() { return g_offer_editor; }
int offer_seconds_left(double now) { return g_offer_editor && !g_vote.active ? std::max(1, (int)(g_offer_until - now)) : 0; }
bool has_vote_action_due() { return (bool)g_vote_action_due; }
bool has_submit_later() { return g_submit_later != nullptr; }
unsigned quit_switch_dropped() { return g_quit_switch_dropped; }
void arm_cellswitch_after_quit() { g_cellswitch_after_quit = true; }
void trigger_cell_to_creature() { h_CellToCreature(); }
void editreq_capture_start() { g_editreq_game = {}; g_editreq_capture = true; }
void editreq_capture_stop() { g_editreq_capture = false; }
const ReqImage& editreq_captured() { return g_editreq_game; }
bool editor_request_fix_enabled() { return g_editor_request_fix; }

} // namespace coop_core

// BUG-1674 (#5): clear stale pending stage-transition flags on session end so a cancelled/ended session
// cannot trigger an automatic arrival vote or bypass switch_hold in a subsequent session.
SESSION_STATE("core.vote_switch", nullptr,
              [] {
                  coop_core::g_switch_passed_at = -1000;
                  coop_core::g_switch_go = false;
                  coop_core::g_end_go = false;
                  coop_core::g_vote_is_action_remote = false;
                  coop_core::g_vote_is_sw_remote = false;
                  coop_core::g_vote_next_stage = (uint8_t)rivals::Stage::None;
                  coop_core::g_vote_has_next_stage = false;
                  coop_core::g_vote_stuck_asked.clear();
                  coop_core::g_own_editor_entered = false;
              },
              []() -> size_t {
                  return (coop_core::g_switch_go || coop_core::g_end_go || coop_core::g_switch_passed_at > 0) ? 1 : 0;
              });
#endif // !VOTE_PURE_ONLY && !VOTE_WIRE_ONLY
