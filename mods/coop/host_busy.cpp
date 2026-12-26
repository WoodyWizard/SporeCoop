// C3 of 0.7.15 (BUG-1142, audit STG-4; owner decision 1): the host's busy state for every guest, on top of the
// portable busy_model.h (docs/01-architecture.md#arch-busy-model).
//
// Host: busy_model::classify over this frame's readings (the mode, busy.h's gate, the pause reasons of
// cGameTimeManager, a modal window, the pause menu's window in Cell, an editor on its way), busy_model::Announcer
// tells every guest once per change (MSG_HOST_BUSY, reliable; and the state to a guest that joins).
// Guest: busy_model::HostView (the host's message, else the 0.7.14 fallback), the stage's row (busy_model::act):
// the host's EXPLICIT pause (P, the pause menu, the Sporepedia, a tutorial box) makes this game wait with the line
// "<host> paused the game", in every stage, while it plays the host's world; not in Rivals mode; a guest's pause
// stops nobody (only the host sends the message, HostView takes id 0 only). The host away / in an editor stays its
// own state (coop.cpp host_away_tick, the modules' local play): this file changes nothing there.
// The wait: one pause of ours on the game's time (cGameTimeManager::Pause with the UI-modal reason 0x4BF38A7, as
// Tribe's waits do, BUG-0960 / BUG-1086); in Cell, which is no Simulator stage and has no time manager pause, the
// cell step (SimUpdate) does not run while it holds (modes.cpp, as the game's own pause menu stops it).
// Switches: `core.host_busy` (the host's message and the guest's view), per stage `cell.busy_model`,
// `npc.busy_model` (Creature), `tribe.busy_model`, `civ.busy_model`, `space.busy_model` (the wait in that stage).
#include <cstdio>

#include "lifecycle.h"
#include "coop_state.h"
#include "busy_model.h"
#include "civ.h"
#include "civ_logic.h"
#include "host_busy.h"
#include "i18n.h"
#include "net/manifest.h"
#include "pause_guard_rt.h"
#include "rivals.h"
#include "stage_epoch.h"

namespace coop_core {

static bool g_host_busy_fix = true;
COOP_FIX("core.host_busy", "BUG-1142", g_host_busy_fix,
         "core: the host tells its guests once when its game is paused, away or in an editor (MSG_HOST_BUSY)");
static bool g_cell_fix = true, g_creature_fix = true, g_tribe_fix = true, g_civ_fix = true, g_space_fix = true;
COOP_FIX("cell.busy_model", "BUG-1142", g_cell_fix, "cell: a guest's game waits while the host's game is paused (its pause menu)");
COOP_FIX("npc.busy_model", "BUG-1142", g_creature_fix,
         "creature: a guest's game waits while the host's game is paused (pause menu, P, Sporepedia, a tutorial box)");
COOP_FIX("tribe.busy_model", "BUG-1142", g_tribe_fix,
         "tribe: a guest's game waits for the host's pause through the one host-busy model (not Tribe's own kind 21)");
COOP_FIX("civ.busy_model", "BUG-1142", g_civ_fix,
         "civ: a guest's game waits while the host's game is paused (pause menu, P, Sporepedia, a tutorial box)");
COOP_FIX("space.busy_model", "BUG-1142", g_space_fix,
         "space: a guest's game waits while the host's game is paused (not in Rivals mode)");

// BUG-1217: the host's own save (a world share's for a joining guest, an autosave) stands its game 1-2 s; told as a
// caption stand, every Tribe guest stopped for 0.1 s with "<host>'s game stands" / "goes on" on each join and
// autosave. Off: the save's stand is classified like any other stand (0.7.15 before the fix).
static bool g_save_fix = true;
COOP_FIX("core.host_busy_save", "BUG-1217", g_save_fix,
         "core: the host's own save (a world share's, an autosave) is no stand its guests are told about or wait for");

// BUG-1419 (ported from PR #216 by IltonBJSilva): an editor's first load stood the host's main thread 30-60 s on a busy
// PC (the City Hall editor's palettes, the spaceship editor's property files); its guests heard nothing for 30 s and
// their sessions ended ("connection to host lost (timeout)"), the host went on alone. The host now tells its guests
// just before every editor request of its own reaches the game (host_busy_long_wait from vote.cpp: Editor +
// kWhyLongWait, sent at once), and a guest waits up to busy_model::kLongWaitMs for the host's packets while the host's
// last told state is such a stand (an editor, a load). Off: the guest's timeout stays 30 s and nothing is told before
// the editor (0.7.16). The other direction (a guest standing in its own editor) is BUG-1420: the host keeps 30 s.
static bool g_long_wait_fix = true;
COOP_FIX("core.editor_long_wait", "BUG-1419", g_long_wait_fix,
         "core: the host tells its guests before an editor loads, and a guest waits longer for a host in an editor or a load");
static bool g_resume_guard_fix = true;
COOP_FIX("core.host_busy_resume_guard", "BUG-1605", g_resume_guard_fix,
         "core: do not call cGameTimeManager::Resume(0x4BF38A7) when the pause count is already 0 after a stage transition");
static bool g_space_planner_fix = true;
COOP_FIX("space.busy_planner", "BUG-1636", g_space_planner_fix,
         "space: host Colony Planner, Sporepedia, and UI modals do not freeze Space guests");
static bool g_rivals_start_barrier_fix = true;
COOP_FIX("civ.rivals_start_barrier", "BUG-2031", g_rivals_start_barrier_fix,
         "civ: pause host briefly on Civ Rivals start while connected guests are still loading the planet");
static uint32_t g_long_waits_told, g_underflows_prevented;
static uint32_t g_normal_timeout_ms; // the session's own timeout (read once)

static busy_model::Announcer g_ann;
static busy_model::HostView g_view;
static busy_model::Edge g_edge;
static busy_model::Classified g_host_now; // host: this frame's classified state (coop.status)
static uint32_t g_sent, g_rx, g_rx_dropped, g_waits, g_resumes;
static bool g_ann_session;          // host: the Announcer belongs to the running session
constexpr uint32_t kWaitReason = busy_model::kReasonModal; // (counted: balanced with the game's own)
enum class Hold : uint8_t { None, Time, Cell };
static Hold g_hold = Hold::None;
static double g_hold_since; // (coop.status: how long this game waits)
static bool g_civ_planner_holding = false; // GD-03 (BUG-1817): Host or Guest actively paused for Civ City Planner
static busy_model::RivalsPlannerBudget g_rivals_planner_budget; // GD-03: 60 s max hold / 30 s cooldown in Civ Rivals
static civlogic::PlannerToastDebounce g_planner_toast_debounce; // BUG-2033: debounce <1.5 s City Planner pause toasts
static bool g_hold_was_planner = false;
// BUG-2031: Civ Rivals match-start barrier on Host while connected lobby Guests load the world (capped at 35 s).
static constexpr double kRivalsBarrierMaxSecs = 35.0;
static bool g_rivals_barrier_holding = false;
static uint32_t g_rivals_barrier_epoch = 0;
static bool g_rivals_barrier_done = false;
static double g_rivals_barrier_since = 0.0;
// BUG-1879: Guest -> Host pre-editor long-wait hint (wire-compatible reuse of MSG_HOST_BUSY).
static constexpr double kGuestLongMax = 600.0;
static std::map<uint8_t, double> g_guest_long; // host: peer id -> timestamp when guest signaled Editor/Loading
static std::map<uint8_t, uint16_t> g_guest_long_seq; // host: peer id -> last accepted Guest->Host MSG_HOST_BUSY seq
static uint32_t g_guest_long_rx = 0, g_guest_long_tx = 0;
PLAYER_STATE(
    "host_busy.guest_long",
    [](uint8_t id) {
        g_guest_long.erase(id);
        g_guest_long_seq.erase(id);
    },
    [](uint8_t id) -> size_t { return g_guest_long.count(id) + g_guest_long_seq.count(id); });
static bool g_guest_editor_wait_sent = false;
static bool g_guest_saw_editor = false;
static uint16_t g_guest_busy_seq = 0;
static double g_guest_editor_wait_at = 0.0;

static bool stage_on(int stage)
{
    switch (stage) {
    case 0: return g_cell_fix;
    case 1: return g_creature_fix;
    case 2: return g_tribe_fix;
    case 3: return g_civ_fix;
    case 4: return g_space_fix;
    }
    return false;
}

static void* time_manager()
{
    static uintptr_t get = H->sym("Simulator::cGameTimeManager::Get");
    return get ? skg::cdecl_call<void*>(get) : nullptr;
}

// the wait of this game on (true) or off; false: it could not be made (no time manager)
static bool hold(bool on, int stage, const char* why)
{
    if (on == (g_hold != Hold::None))
        return true;
    if (!on) {
        if (g_hold == Hold::Cell)
            modes::set_cell_hold(false);
        else if (void* tm = time_manager()) {
            static uintptr_t resume = H->sym("Simulator::cGameTimeManager::Resume");
            static uintptr_t get_cnt = H->sym("Simulator::cGameTimeManager::GetPauseCount");
            if (resume) {
                int cnt = (g_resume_guard_fix && get_cnt) ? skg::thiscall<int>(get_cnt, tm, kWaitReason) : 1;
                if (cnt > 0)
                    skg::thiscall<int>(resume, tm, kWaitReason);
                else {
                    g_underflows_prevented++;
                    LOG("host busy: skipped Resume(0x%08X) because pause count is %d (stage transition reset, BUG-1605)",
                        kWaitReason, cnt);
                }
            }
        }
        g_hold = Hold::None;
        g_resumes++;
        LOG("host busy: this game goes on (%s, BUG-1142)", why);
        return true;
    }
    if (stage == 0) {
        modes::set_cell_hold(true);
        g_hold = Hold::Cell;
    } else {
        static uintptr_t pause = H->sym("Simulator::cGameTimeManager::Pause");
        void* tm = time_manager();
        if (!tm || !pause)
            return false;
        skg::thiscall<int>(pause, tm, kWaitReason);
        g_hold = Hold::Time;
    }
    g_hold_since = H->time_seconds();
    g_waits++;
    LOG("host busy: this game waits for the host (%s, %s, BUG-1142)", g_hold == Hold::Cell ? "the cell step stands" : "time paused",
        why);
    return true;
}

static uint32_t host_world_crc() { return g_mode == modes::kSpace || stage_mode(g_mode) ? modes::current_world() : 0; }

static std::atomic<bool> g_pause_menu_seen{false};

static busy_model::Reading reading(double now)
{
    busy_model::Reading r;
    r.mode = game::mode_id();
    unsigned b = game_busy();
    r.menu = r.mode == modes::kMenu;
    r.loading = (b & busy::kLoading) != 0;
    // BUG-1636 / BUG-1690 / BUG-1802 / BUG-2034: treat Tribe Village Planner, Civ City Planner, and Space Colony
    // Planner as an in-stage planner state (kWhyPlanner) so Tribe Planner is never misclassified as kWhySporepedia.
    bool in_planner = g_space_planner_fix &&
                      (r.mode == modes::kSpace || r.mode == modes::kCiv || r.mode == modes::kTribe) &&
                      (civ::planner_open() || pause_guard::any_planner_open());
    r.editor = (b & busy::kEditor) != 0 || in_planner;
    r.planner = in_planner && (b & busy::kEditor) == 0;
    r.time_stands = (b & busy::kPaused) != 0;
    r.cinematic = (b & busy::kCinematic) != 0;
    r.modal_window = coop_ui::game_modal_up();
    r.editor_coming = editor_coming(now);
    // BUG-1655: in Cell Stage, HUD Pause (P / backtick / button) sets cCellGame+0x515C bit 0, and
    // Cellpedia/Help/Timeline overlays set bit 1; both freeze SimUpdate without setting cGameTimeManager reasons.
    bool cell_paused = false;
    if (r.mode == modes::kCell) {
        uint8_t* cg = modes::cell_game();
        if (cg && skg::readable(cg + 0x515C, 4))
            cell_paused = (skg::field<uint32_t>(cg, 0x515C) & 3u) != 0;
    }
    r.pause_menu_window = r.mode == modes::kCell && (g_pause_menu_seen.load() || cell_paused);
    // BUG-1217 / BUG-2034: cover manual Ctrl+S / Pause->Save (!world::save_may_start()) as well as mod saves.
    r.saving = g_save_fix && (world::save_busy() || world::saved_box_up() || !world::save_may_start());
    if (r.time_stands)
        r.reasons = world::pause_reasons();
    return r;
}

static void send_to(uint8_t id, const busy_model::Msg& m)
{
    std::vector<uint8_t> b = busy_model::encode(m);
    net::Writer w;
    for (uint8_t c : b)
        w.u8(c);
    if (id == 0xFF)
        g_sess.broadcast_reliable(net::MSG_HOST_BUSY, w);
    else
        g_sess.send_reliable_to(id, net::MSG_HOST_BUSY, w);
    g_sent++;
}

static bool civ_stage_settled()
{
    // BUG-2031: GameCiv_Update (0x00CFE2C0) holds its own Pause(0x4BF38A7) while GameCiv+0xB4 != 10 and
    // calls Resume(0x4BF38A7) on editor return; wait until +0xB4 == 10 so our refcount is never eaten.
    static uintptr_t game_civ_get = H->sym("SporeCoop::GameCiv_Get");
    void* gc = game_civ_get ? skg::cdecl_call<void*>(game_civ_get) : nullptr;
    return gc && skg::readable(gc, 0xB8) && skg::field<int>(gc, 0xB4) == 10;
}

static void rivals_barrier_release(const char* why)
{
    if (!g_rivals_barrier_holding)
        return;
    if (void* tm = time_manager()) {
        static uintptr_t resume = H->sym("Simulator::cGameTimeManager::Resume");
        static uintptr_t get_cnt = H->sym("Simulator::cGameTimeManager::GetPauseCount");
        if (resume) {
            int cnt = (g_resume_guard_fix && get_cnt) ? skg::thiscall<int>(get_cnt, tm, kWaitReason) : 1;
            if (cnt > 0)
                skg::thiscall<int>(resume, tm, kWaitReason);
            else {
                g_underflows_prevented++;
                LOG("host busy: Civ Rivals barrier skipped Resume(0x%08X) with pause count %d (BUG-2031)", kWaitReason,
                    cnt);
            }
        }
    }
    g_rivals_barrier_holding = false;
    LOG("host busy: Civ Rivals match-start barrier released (%s, BUG-2031)", why);
}

static void host_rivals_barrier_tick(double now)
{
    bool in_civ_rivals = g_rivals_start_barrier_fix && g_sess.role() == net::Role::Host && g_sess.connected() &&
                         game::mode_id() == modes::kCiv && !game::leaving_stage() &&
                         rivals::active_in_mode(modes::kCiv);
    if (!in_civ_rivals) {
        rivals_barrier_release("left Civ Rivals");
        const uint32_t m = game::mode_id();
        const bool in_editor = (m == modes::kEditor || m == modes::kEdit);
        if ((!in_editor && m != modes::kCiv) || !g_sess.connected()) {
            g_rivals_barrier_epoch = 0;
            g_rivals_barrier_done = false;
        }
        return;
    }
    uint32_t ep = game::stage_epoch(modes::kCiv);
    if (ep != g_rivals_barrier_epoch) {
        rivals_barrier_release("new Civ epoch");
        g_rivals_barrier_epoch = ep;
        g_rivals_barrier_done = false;
        g_rivals_barrier_since = now;
    }
    if (g_rivals_barrier_done)
        return;
    int guests = 0;
    bool all_in_civ = true;
    for (const auto& p : g_sess.players()) {
        if (p.id == 0)
            continue;
        guests++;
        auto it = g_remotes.find(p.id);
        const uint32_t pm = (it != g_remotes.end() && !it->second.buf.empty()) ? it->second.buf.latest().mode : 0u;
        bool ready = it != g_remotes.end() && !it->second.buf.empty() &&
                     (pm == modes::kCiv || pm == modes::kEditor || pm == modes::kEdit) && !it->second.load_wait &&
                     !it->second.needs_world && !world::share_in_flight(p.id);
        if (!ready)
            all_in_civ = false;
    }
    if (guests == 0 || all_in_civ) {
        rivals_barrier_release(guests == 0 ? "no guests" : "all guests in Civ");
        g_rivals_barrier_done = true;
        return;
    }
    if (now - g_rivals_barrier_since >= kRivalsBarrierMaxSecs) {
        rivals_barrier_release("35 s cap reached");
        g_rivals_barrier_done = true;
        return;
    }
    if (!g_rivals_barrier_holding && civ_stage_settled()) {
        static uintptr_t pause = H->sym("Simulator::cGameTimeManager::Pause");
        if (void* tm = time_manager(); tm && pause) {
            skg::thiscall<int>(pause, tm, kWaitReason);
            g_rivals_barrier_holding = true;
            feed(i18n::tr("Waiting for players to load into Civilization..."));
            LOG("host busy: Civ Rivals match-start barrier paused host while guests load (epoch=%u, BUG-2031)", ep);
        }
    }
}

// host, every frame (also without guests: a guest that joins gets the state as it is)
static void host_tick(double now)
{
    if (!g_host_busy_fix || g_sess.role() != net::Role::Host) {
        rivals_barrier_release("not host");
        if (g_ann_session)
            g_ann.reset();
        g_ann_session = false;
        return;
    }
    host_rivals_barrier_tick(now);
    g_ann_session = true;
    g_host_now = busy_model::classify(reading(now));
    // GD-03 (BUG-1817) / BUG-2034: when core.no_mp_pause is enabled, Host's City Planner runs live unpaused,
    // so neither Host nor Guests hold Rivals timers or pause for City Planner.
    bool host_civ_planner = !pause_guard::no_mp_pause_enabled() && g_space_planner_fix && g_civ_fix &&
                            game::mode_id() == modes::kCiv && g_host_now.state == busy_model::State::Editor &&
                            (g_host_now.why & busy_model::kWhyPlanner) != 0;
    if (host_civ_planner && rivals::active_in_mode(modes::kCiv))
        g_civ_planner_holding = g_rivals_planner_budget.step(true, now);
    else {
        if (rivals::active_in_mode(modes::kCiv))
            g_rivals_planner_budget.step(false, now);
        else
            g_rivals_planner_budget.reset();
        g_civ_planner_holding = host_civ_planner;
    }
    busy_model::Msg m;
    if (g_ann.step(now, g_host_now, game::mode_id(), host_world_crc(), &m)) {
        LOG("host busy: %s (why %04X, mode %08X) told the guests (seq %u, BUG-1142)",
            busy_model::state_name(m.state), m.why, m.mode, m.seq);
        if (g_sess.players().size() > 1)
            send_to(0xFF, m);
    }
}

// the guest plays the host's world (same stage, not elsewhere; in Space also the same planet/star;
// in kScenario Play Mode also the exact same adventure): only then does the host's pause hold it
static bool in_host_world()
{
    if (!g_view.heard || g_view.last.mode != g_mode)
        return false;
    if (g_mode == modes::kSpace) {
        if (guest_space_other())
            return false;
        // Do not freeze Space guests who are on another star or planet than the host.
        auto it = g_remotes.find(0);
        if (it != g_remotes.end() && !it->second.buf.empty()) {
            const auto& ls = it->second.buf.latest();
            if (ls.mode == modes::kSpace && !same_place(ls))
                return false;
        }
        return true;
    }
    if (g_mode == modes::kScenario) {
        // BUG-1789 (GAW-03): never freeze a guest in Shared Adventure Editor (sub == 1) or playing
        // a different adventure than the host.
        if (modes::adventure_sub_mode() == 1)
            return false;
        auto it = g_remotes.find(0);
        if (it == g_remotes.end() || it->second.buf.empty())
            return false;
        const auto& ls = it->second.buf.latest();
        return ls.mode == modes::kScenario && (ls.flags & net::PF_IN_WORLD) != 0 && same_place(ls);
    }
    return !guest_elsewhere();
}

static bool ga_play_coop_enabled()
{
    const fix::Info* sh = fix::find("adventure.shared");
    const fix::Info* pf = fix::find("adventure.play_full");
    return (!sh || !sh->on || *sh->on) && (!pf || !pf->on || *pf->on);
}

static bool any_guest_loading()
{
    for (const auto& [id, r] : g_remotes) {
        if (id == 0 || r.echo || r.buf.empty())
            continue;
        if (r.buf.latest().mode == modes::kLoad)
            return true;
    }
    return false;
}

static void prune_guest_long(double now)
{
    if (g_sess.role() != net::Role::Host) {
        g_guest_long.clear();
        g_guest_long_seq.clear();
        return;
    }
    if (g_guest_long.empty() && g_guest_long_seq.empty())
        return;
    auto pl = g_sess.players();
    for (auto it = g_guest_long.begin(); it != g_guest_long.end();) {
        bool present = false;
        for (const auto& p : pl)
            if (p.id == it->first) {
                present = true;
                break;
            }
        double age = now - it->second;
        if (!present || age < 0.0 || age > kGuestLongMax) {
            LOG("host busy: pruned guest %u long-wait hint (%s, age %.0f s, BUG-1879)", (unsigned)it->first,
                present ? "expired" : "peer left", age);
            it = g_guest_long.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_guest_long_seq.begin(); it != g_guest_long_seq.end();) {
        bool present = false;
        for (const auto& p : pl)
            if (p.id == it->first) {
                present = true;
                break;
            }
        it = present ? std::next(it) : g_guest_long_seq.erase(it);
    }
}

bool host_busy_guest_long_waiting(uint8_t id) { return g_guest_long.find(id) != g_guest_long.end(); }

static void guest_tick(double now)
{
    if (!g_normal_timeout_ms)
        g_normal_timeout_ms = g_sess.timeout_ms;
    bool is_host_role = g_sess.role() == net::Role::Host;
    bool guest = g_sess.role() == net::Role::Client && g_sess.connected();
    prune_guest_long(now);
    // BUG-1879: on Guest, track entry into the editor and clear the pre-editor long-wait hint once
    // back in a settled stage (or after editor_coming expires if the editor did not open).
    if (guest && g_guest_editor_wait_sent) {
        if (g_mode == modes::kEditor || g_mode == modes::kEdit) {
            g_guest_saw_editor = true;
        } else {
            bool busy_trans = g_mode == modes::kLoad || world::load_in_progress(now) ||
                              (game_busy() & (busy::kLoading | busy::kEditor)) != 0;
            if (!busy_trans && ((g_guest_saw_editor && stage_mode(g_mode)) ||
                                (!editor_coming(now) && now - g_guest_editor_wait_at >= 1.0))) {
                host_busy_guest_editor_wait(false);
            }
        }
    } else if (!guest) {
        g_guest_editor_wait_sent = false;
        g_guest_saw_editor = false;
        g_guest_editor_wait_at = 0.0;
    }
    // BUG-1419 / BUG-1420 / BUG-1879: grant the 120 s long-wait timeout symmetrically while an editor or load
    // transition is in progress (host loading/editing, guest in kLoad or pre-editor long-wait, or an editor vote coming),
    // while keeping the normal 30 s timeout for a guest already hung inside an editor after load.
    if (g_host_busy_fix && g_long_wait_fix) {
        if (guest) {
            uint32_t t = busy_model::guest_timeout_ms(g_view.heard, g_view.last, g_normal_timeout_ms);
            if ((g_mode == modes::kLoad || editor_coming(now) || world::load_in_progress(now)) &&
                busy_model::kLongWaitMs > t)
                t = busy_model::kLongWaitMs;
            g_sess.timeout_ms = t;
        } else if (is_host_role) {
            bool loading = any_guest_loading() || !g_guest_long.empty() || editor_coming(now) ||
                           g_host_now.state == busy_model::State::Editor ||
                           g_mode == modes::kLoad || world::load_in_progress(now) ||
                           world::recent_share_out(now);
            g_sess.timeout_ms = loading && busy_model::kLongWaitMs > g_normal_timeout_ms ? busy_model::kLongWaitMs
                                                                                        : g_normal_timeout_ms;
        } else {
            g_sess.timeout_ms = g_normal_timeout_ms;
        }
    } else {
        g_sess.timeout_ms = g_normal_timeout_ms;
    }
    if (!guest || !g_host_busy_fix) {
        if (g_hold != Hold::None)
            hold(false, -1, guest ? "core.host_busy off" : "the session ended");
        g_planner_toast_debounce.reset();
        g_hold_was_planner = false;
        if (g_view.heard || g_view.taken)
            g_view.reset();
        g_edge = {};
        if (!is_host_role) {
            g_civ_planner_holding = false;
            g_rivals_planner_budget.reset();
        }
        return;
    }
    busy_model::Fallback fb;
    fb.out_of_stage = host_out_of_stage();
    busy_model::Edge e = g_view.step(now, fb);
    g_edge = e;
    int stage = stage_epoch::index_of(g_mode);
    // BUG-1680: scope spaceext::rivals() strictly to modes::kSpace so a sticky Space Rivals flag never
    // disables Host pause waiting in Cell/Creature/Tribe/Civ Together stages.
    bool rivals_on = (g_mode == modes::kSpace && spaceext::rivals()) || rivals::active_in_mode(g_mode);
    busy_model::Act a = busy_model::act(stage, e, rivals_on);
    // BUG-2034: when core.no_mp_pause is enabled, Host overlays (Esc, P, Sporepedia, City/Tribe/Colony Planner,
    // Diplomacy, tutorials, modals, GA Esc) run unpaused on Host and NEVER freeze Guests in any stage.
    const bool no_mp_pause = pause_guard::no_mp_pause_enabled();
    bool host_live_civ = true;
    if (auto it = g_remotes.find(0); it != g_remotes.end() && !it->second.buf.empty() && it->second.buf.age(now) < 5.0)
        host_live_civ = it->second.buf.latest().mode == modes::kCiv;
    bool civ_planner_wait = !no_mp_pause && g_space_planner_fix && g_civ_fix && g_mode == modes::kCiv && g_view.heard &&
                            g_view.last.mode == modes::kCiv && g_view.last.state == busy_model::State::Editor &&
                            (g_view.last.why & busy_model::kWhyPlanner) != 0 &&
                            !g_wstate.host_away && host_live_civ && in_host_world() && !game::leaving_stage();
    // GD-03 (BUG-1817): in Civ Rivals, cap Host City Planner pause at 60 s with a 30 s cooldown
    // so Host cannot freeze Civ Rivals Guests indefinitely.
    bool planner_capped = false;
    if (rivals_on && g_mode == modes::kCiv) {
        civ_planner_wait = g_rivals_planner_budget.step(civ_planner_wait, now, &planner_capped);
    } else {
        g_rivals_planner_budget.reset();
    }
    g_civ_planner_holding = civ_planner_wait;
    if (planner_capped) {
        feed(i18n::tr("Rivals: host City Planner pause limit (60 s) reached; resuming your game",
                      "Соперники: достигнут лимит паузы Планировщика хоста (60 с); игра продолжается"));
    }
    // BUG-1670 / BUG-1789 (GAW-03) / BUG-2034: in GA Play Mode, never pause/double-pause teammates when no_mp_pause is on.
    bool scenario_wait = !no_mp_pause && g_space_fix && ga_play_coop_enabled() && g_mode == modes::kScenario &&
                         modes::adventure_sub_mode() != 1 && modes::scenario_play_ready() &&
                         e.to == busy_model::State::Paused &&
                         (e.why & (busy_model::kWhyPauseMenu | busy_model::kWhyKeyP)) != 0 &&
                         in_host_world() && !game::leaving_stage();
    bool want = !no_mp_pause &&
                (civ_planner_wait || scenario_wait ||
                 (a == busy_model::Act::Wait && stage_on(stage) && in_host_world() && !game::leaving_stage() &&
                  (stage != 4 || busy_model::space_hold_allowed(e.why, g_space_planner_fix))));
    std::string host = g_sess.name_of(0);
    if (want && g_hold == Hold::None) {
        if (hold(true, stage, civ_planner_wait ? "host city planner" : busy_model::state_name(e.to))) {
            if (civ_planner_wait) {
                // BUG-2033: keep synchronous pause protection immediately, debounce pause/resume feed toasts (~1.5 s).
                g_hold_was_planner = true;
                g_planner_toast_debounce.step(true, now);
            } else {
                g_hold_was_planner = false;
                g_planner_toast_debounce.reset();
                char b[256];
                if (e.to == busy_model::State::Paused)
                    snprintf(b, sizeof b, i18n::tr("%s paused the game: yours waits until %s goes on"), host.c_str(),
                             host.c_str());
                else
                    snprintf(b, sizeof b, i18n::tr("%s's game stands: yours waits until it goes on"), host.c_str());
                feed(b);
            }
        }
    } else if (want && g_hold != Hold::None) {
        if (civ_planner_wait) {
            g_hold_was_planner = true;
            if (g_planner_toast_debounce.step(true, now) == civlogic::PlannerToastEvent::ShowPause)
                feed(host + i18n::tr(" opened City Planner: your game waits until ",
                                     " открыл Планировщик города: ваша игра ждёт, пока ") +
                     host + i18n::tr(" closes it", " его не закроет"));
        } else if (g_hold_was_planner) {
            g_planner_toast_debounce.reset();
            g_hold_was_planner = false;
        }
    } else if (!want && g_hold != Hold::None) {
        bool was_planner = g_hold_was_planner;
        g_hold_was_planner = false;
        hold(false, stage, busy_model::state_name(e.to));
        bool resume_ok = e.to == busy_model::State::None ||
                         (g_mode == modes::kCiv && g_view.heard && g_view.last.state == busy_model::State::None);
        if (was_planner) {
            if (g_planner_toast_debounce.step(false, now, resume_ok) == civlogic::PlannerToastEvent::ShowResume)
                feed(host + i18n::tr(" (host) goes on: so does your game"));
        } else {
            g_planner_toast_debounce.reset();
            if (resume_ok)
                feed(host + i18n::tr(" (host) goes on: so does your game"));
        }
    }
}

void host_busy_tick(double now)
{
    host_tick(now);
    guest_tick(now);
}

// BUG-1419, host: the game's main thread is about to stand for long (an editor is asked for): the guests are told now,
// and the message leaves before the stand
void host_busy_long_wait(const char* what)
{
    if (!g_host_busy_fix || !g_long_wait_fix || g_sess.role() != net::Role::Host)
        return;
    busy_model::Msg m = g_ann.announce({busy_model::State::Editor, (uint16_t)busy_model::kWhyLongWait}, game::mode_id(),
                                       host_world_crc());
    g_long_waits_told++;
    if (g_sess.players().size() > 1) {
        send_to(0xFF, m);
        g_sess.flush_now();
    }
    LOG("host busy: %s: the guests wait up to %u s for this game (seq %u, BUG-1419)", what, busy_model::kLongWaitMs / 1000,
        m.seq);
}

// BUG-1879, guest: tell the host just before our own editor loads (and clear once back in a settled stage)
// using MSG_HOST_BUSY (14-byte busy_model::Msg). Older hosts drop or ignore it safely.
void host_busy_guest_editor_wait(bool on)
{
    if (!g_host_busy_fix || !g_long_wait_fix || g_sess.role() != net::Role::Client || !g_sess.connected())
        return;
    if (!on && !g_guest_editor_wait_sent)
        return;
    busy_model::Msg m;
    m.version = 1;
    m.state = on ? busy_model::State::Editor : busy_model::State::None;
    m.why = on ? (uint16_t)busy_model::kWhyLongWait : 0u;
    m.mode = game::mode_id();
    m.world = host_world_crc();
    m.seq = ++g_guest_busy_seq;
    send_to(0, m);
    g_sess.flush_now();
    if (on) {
        g_guest_editor_wait_sent = true;
        g_guest_saw_editor = false;
        g_guest_editor_wait_at = H->time_seconds();
        g_guest_long_tx++;
        LOG("host busy: guest editor opening: told host to wait up to %u s (seq %u, BUG-1879)",
            busy_model::kLongWaitMs / 1000, m.seq);
    } else {
        g_guest_editor_wait_sent = false;
        g_guest_saw_editor = false;
        g_guest_editor_wait_at = 0.0;
        LOG("host busy: guest settled after editor: cleared long-wait hint on host (seq %u, BUG-1879)", m.seq);
    }
}

// the outside-frame menu check (coop.cpp menu_check_task, 5 times a second): the pause menu's window is shown
void host_busy_pause_menu(bool shown) { g_pause_menu_seen = shown; }

// host: a guest joined: the state as last told (after its WELCOME)
void host_busy_join(uint8_t id)
{
    if (!g_host_busy_fix || g_sess.role() != net::Role::Host || !g_ann.told)
        return;
    send_to(id, g_ann.current(game::mode_id(), host_world_crc()));
}

// MSG_HOST_BUSY (Session class): host -> guest busy state, and (BUG-1879) guest -> host pre-editor long-wait hint
void host_busy_message(uint8_t from, net::Reader& r)
{
    if (!g_host_busy_fix)
        return;
    if (g_sess.role() == net::Role::Host && from != 0) {
        busy_model::Msg m;
        if (!busy_model::decode(r.cur(), r.left(), m)) {
            g_rx_dropped++;
            return;
        }
        if (auto sit = g_guest_long_seq.find(from);
            sit != g_guest_long_seq.end() && (int16_t)(m.seq - sit->second) <= 0) {
            g_rx_dropped++;
            return;
        }
        g_guest_long_seq[from] = m.seq;
        g_rx++;
        const bool is_long = m.state == busy_model::State::Editor ||
                             (m.state == busy_model::State::Away && (m.why & busy_model::kWhyLoad) != 0) ||
                             (m.why & busy_model::kWhyLongWait) != 0;
        if (is_long) {
            g_guest_long[from] = H->time_seconds();
            g_guest_long_rx++;
            LOG("host busy: guest %u signaled long wait (%s, why %04X, mode %08X, seq %u, BUG-1879)",
                (unsigned)from, busy_model::state_name(m.state), m.why, m.mode, m.seq);
        } else if (m.state == busy_model::State::None) {
            if (g_guest_long.erase(from) > 0)
                LOG("host busy: guest %u cleared long wait (mode %08X, seq %u, BUG-1879)",
                    (unsigned)from, m.mode, m.seq);
        }
        return;
    }
    if (g_sess.role() != net::Role::Client)
        return;
    size_t n = r.left();
    if (g_view.on_message(from, r.cur(), n)) {
        g_rx++;
        LOG("host busy: the host is %s (why %04X, mode %08X, seq %u)", busy_model::state_name(g_view.last.state), g_view.last.why,
            g_view.last.mode, g_view.last.seq);
    } else
        g_rx_dropped++;
}

std::string host_busy_status()
{
    char b[480];
    snprintf(b, sizeof b,
             "host busy: fix=%d role=%s now=%s why=%04X told=%s sent=%u | view heard=%d host=%s why=%04X settled=%s rx=%u "
             "dropped=%u | wait=%s waits=%u resumes=%u underflows=%u | long_wait fix=%d told=%u guest_long=%zu (tx=%u rx=%u) timeout=%u ms\n",
             (int)g_host_busy_fix, g_sess.role() == net::Role::Host ? "host" : "guest", busy_model::state_name(g_host_now.state),
             g_host_now.why, busy_model::state_name(g_ann.sent.state), g_sent, (int)g_view.heard,
             busy_model::state_name(g_view.last.state), g_view.last.why, busy_model::state_name(g_edge.to), g_rx, g_rx_dropped,
             g_hold == Hold::None ? "none" : g_hold == Hold::Cell ? "cell" : "time", g_waits, g_resumes,
             g_underflows_prevented, (int)g_long_wait_fix, g_long_waits_told, g_guest_long.size(), g_guest_long_tx,
             g_guest_long_rx, g_sess.timeout_ms);
    if (g_hold != Hold::None) {
        size_t l = strlen(b);
        if (l > 0 && l + 40 < sizeof b)
            snprintf(b + l - 1, sizeof b - l + 1, " for %.0f s\n", H->time_seconds() - g_hold_since);
    }
    return std::string(b) + pause_guard::status();
}

} // namespace coop_core

// for the stage modules (host_busy.h)
namespace host_busy {
bool waiting() { return coop_core::g_hold != coop_core::Hold::None; }
bool host_stands()
{
    using namespace coop_core;
    return g_sess.role() == net::Role::Client && g_view.heard &&
           (g_view.last.state != busy_model::State::None ||
            (g_view.last.why & (busy_model::kWhyCaption | busy_model::kWhyStill)) != 0) &&
           in_host_world();
}
bool takes_tribe_pause() { return coop_core::g_host_busy_fix && coop_core::g_tribe_fix && coop_core::g_view.heard; }
uint16_t local_ui_pause_why()
{
    using namespace coop_core;
    if (!H)
        return 0;
    uint16_t w = busy_model::classify(reading(H->time_seconds())).why;
    // BUG-1577 / BUG-2034: even when core.no_mp_pause keeps game time running under Esc / Sporepedia / modals,
    // still report open local UI overlays so automatic world-share saves wait until the player closes the Pause Menu.
    if (g_pause_menu_seen.load() || pause_guard::suppressed_of(busy_model::kReasonMenu) > 0)
        w |= busy_model::kWhyPauseMenu;
    if (pause_guard::suppressed_of(busy_model::kReasonEditor) > 0 && !pause_guard::any_planner_open())
        w |= busy_model::kWhySporepedia;
    if (coop_ui::game_modal_up() || pause_guard::suppressed_of(0x04BF38A9u) > 0)
        w |= busy_model::kWhyModal;
    return w;
}
bool civ_planner_holding() { return coop_core::g_civ_planner_holding; }
bool rivals_barrier_holding() { return coop_core::g_rivals_barrier_holding; }
} // namespace host_busy

// Native pause/barrier teardown runs in a needs_game=true LIFECYCLE_HOOK so SESSION_STATE stays pure mod state
// (never calling cGameTimeManager::Resume / modes::set_cell_hold inside g_sess.update() or coop.testreset).
LIFECYCLE_HOOK("core.host_busy_end", lifecycle::kSessionEnd, -15,
               [](const lifecycle::Ctx&) {
                   if (coop_core::g_hold != coop_core::Hold::None)
                       coop_core::hold(false, -1, "session end");
                   coop_core::rivals_barrier_release("session end");
               },
               true);

SESSION_STATE(
    "core.host_busy", nullptr,
    [] {
        coop_core::g_rivals_barrier_epoch = 0;
        coop_core::g_rivals_barrier_done = false;
        coop_core::g_planner_toast_debounce.reset();
        coop_core::g_hold_was_planner = false;
        coop_core::g_view.reset();
        coop_core::g_ann.reset();
        coop_core::g_edge = {};
        coop_core::g_civ_planner_holding = false;
        coop_core::g_rivals_planner_budget.reset();
        coop_core::g_guest_long.clear();
        coop_core::g_guest_long_seq.clear();
        coop_core::g_guest_editor_wait_sent = false;
        coop_core::g_guest_saw_editor = false;
        coop_core::g_guest_editor_wait_at = 0.0;
        coop_core::g_guest_busy_seq = 0;
    },
    []() -> size_t {
        return (coop_core::g_view.heard ? 1 : 0) + (coop_core::g_civ_planner_holding ? 1 : 0) +
               coop_core::g_guest_long.size() + coop_core::g_guest_long_seq.size() +
               (coop_core::g_guest_editor_wait_sent ? 1 : 0);
    });

WORLD_STATE(
    "core.host_busy_barrier", nullptr,
    [] {
        coop_core::g_rivals_barrier_epoch = 0;
        coop_core::g_rivals_barrier_done = false;
    },
    []() -> size_t {
        return (coop_core::g_rivals_barrier_epoch != 0 ? 1u : 0u) + (coop_core::g_rivals_barrier_done ? 1u : 0u);
    });
