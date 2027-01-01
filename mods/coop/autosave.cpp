#ifndef AUTOSAVE_TEST_ONLY
// E2 (BUG-0864): the host's autosave. autosave.h (the clock, unit tested), autosave_glue.h.
#include "autosave.h"
#include "autosave_glue.h"

#include <cstdio>

#include "coop_ui.h"
#include "i18n.h"
#include "fixes.h"
#include "game.h"
#include "net/protocol.h"
#include "settings.h"
#include "stage_epoch.h"
#include "store.h"
#include "tribe.h"
#include "world.h"
#endif

namespace autosave {

#ifndef AUTOSAVE_TEST_ONLY
static const SkHost* H;
static SkMod* M;
static net::Session* S;
static std::function<void(const std::string&)> g_feed;

// `coop.fix world.autosave off`: no autosave (0.7.14: only the players' own saves and the world shares' saves)
static bool g_fix = true;
COOP_FIX("world.autosave", "BUG-0864", g_fix,
         "world: the host's game saves itself every N minutes (all.autosave) and after milestones while it hosts");
#endif

static Clock g_clock;
static std::string g_world;     // the store world the clock runs for
static int g_stage = -1;        // the stage index last seen in it (a later stage: a milestone)
static uint32_t g_saves_seen;   // store::campaign_saves() last read
static double g_test_interval;  // tests (coop.autosave interval <s>): instead of the setting's minutes; 0 = the setting
static bool g_task;             // a try runs outside the frame
static std::string g_task_world; // BUG-2144: full slot captured when queueing try_task
static uint64_t g_next_req = 0;  // BUG-2144: monotonic autosave request token
static uint64_t g_posted_req = 0; // BUG-2144: outstanding posted autosave request token (0: none)
static std::string g_posted_world;
static std::string g_posted_why;
static std::string g_last_why;
static uint32_t g_by_why[3];    // timer, milestone, (unused)
static constexpr double kCrisisDeferSec = 45.0; // BUG-1854: defer autosave during Tribal crisis
static double g_crisis_defer_until = 0.0;
static std::string g_crisis_reason;
static bool (*g_inhibit_fn)() = nullptr;
static const char* (*g_inhibit_reason_fn)() = nullptr;

void set_inhibit_probe(bool (*inhibited)(), const char* (*reason)())
{
    g_inhibit_fn = inhibited;
    g_inhibit_reason_fn = reason;
}

static bool hosting() { return S && S->role() == net::Role::Host && S->connected(); }

static void clear_posted()
{
    g_posted_req = 0;
    g_posted_world.clear();
    g_posted_why.clear();
}

static void announce_completion(const std::string& why)
{
    g_last_why = why;
    g_by_why[why == "timer" ? 0 : 1]++;
    H->log(M, SK_INFO, "autosave: completed (%s)", why.c_str());
    std::string msg = i18n::tr("Autosave completed");
    if (g_feed)
        g_feed(msg);
    if (hosting()) {
        net::Writer w;
        w.str8(msg);
        S->broadcast_reliable(net::MSG_NOTICE, w);
    }
}

static double interval()
{
    if (g_test_interval > 0)
        return g_test_interval;
    return 60.0 * settings::autosave_minutes(settings::get(settings::kAutosave));
}

static void try_task(void*)
{
    g_task = false;
    std::string expected_world = std::move(g_task_world);
    g_task_world.clear();
    double now = H->time_seconds();
    if (!hosting() || expected_world.empty() || expected_world != g_world || store::world_name() != expected_world)
        return;
    std::string why = g_clock.due(now);
    if (why.empty())
        return;
    // BUG-1747: never fire an autosave while Pause Menu, Sporepedia, or Save & Exit modal is up
    if (const char* pwhy = world::share_pause_block_reason()) {
        g_clock.tried(now, false, pwhy);
        return;
    }
    if (g_inhibit_fn && g_inhibit_fn()) {
        const char* why_mod = g_inhibit_reason_fn ? g_inhibit_reason_fn() : nullptr;
        g_clock.tried(now, false, why_mod && *why_mod ? why_mod : "inhibited by a mod");
        return;
    }
    // BUG-1854: never overwrite the host's save mid-crisis in Tribe stage (defer 45 s)
    if (now < g_crisis_defer_until) {
        g_clock.tried(now, false, g_crisis_reason.empty() ? "tribal crisis defer" : g_crisis_reason.c_str());
        return;
    }
    if (const char* crisis = tribe::autosave_crisis_reason()) {
        g_crisis_defer_until = now + kCrisisDeferSec;
        g_crisis_reason = crisis;
        g_clock.tried(now, false, crisis);
        H->log(M, SK_INFO, "autosave: deferred %.0f s (%s): %s (BUG-1854)", kCrisisDeferSec, why.c_str(), crisis);
        return;
    }
    uint64_t req = ++g_next_req;
    std::string err;
    bool ok = world::save_game(err, req);
    g_clock.tried(now, ok, err);
    if (ok) {
        // BUG-2144: queueing a Save message is not completion; wait for a matching confirmed campaign write.
        g_posted_req = req;
        g_posted_world = expected_world;
        g_posted_why = why;
        H->log(M, SK_INFO, "autosave: queued save #%llu (%s)", (unsigned long long)req, why.c_str());
    } else if (g_clock.refused % 12 == 1)
        H->log(M, SK_INFO, "autosave: not now (%s): %s", why.c_str(), err.c_str());
}

void tick()
{
    if (!H)
        return;
    double now = H->time_seconds();
    g_clock.interval = g_fix ? interval() : 0;
    std::string w = store::world_name();
    bool on = g_fix && hosting() && !w.empty() && g_clock.interval > 0;
    if (!on) {
        g_saves_seen = store::campaign_saves();
        if (g_clock.started >= 0)
            g_clock.stop();
        g_world.clear();
        g_stage = -1;
        clear_posted();
        g_crisis_defer_until = 0.0;
        g_crisis_reason.clear();
        return;
    }
    if (g_clock.started < 0 || w != g_world) { // hosting this world from now on
        g_world = w;
        g_clock.start(now);
        g_stage = -1;
        clear_posted();
        g_saves_seen = store::campaign_saves();
        g_crisis_defer_until = 0.0;
        g_crisis_reason.clear();
    }
    // BUG-2144: correlate confirmed host campaign saves with the active world and outstanding autosave request.
    if (store::campaign_saves() != g_saves_seen) {
        g_saves_seen = store::campaign_saves();
        std::string saved_world = store::last_saved_world();
        double saved_at = store::last_saved_at();
        if (!saved_world.empty() && saved_world == g_world && saved_at >= 0.0) {
            bool match = g_posted_req != 0 && g_posted_world == saved_world &&
                         world::confirmed_autosave_req() == g_posted_req;
            if (match && g_clock.confirm_posted(saved_at)) {
                std::string why = std::move(g_posted_why);
                clear_posted();
                announce_completion(why);
            } else {
                // External campaign save (manual save or world-share save): keep manual-save timer semantics
                // without completing any outstanding autosave request.
                g_clock.observed_save(saved_at);
            }
        }
    }
    int st = stage_epoch::index_of(game::mode_id());
    if (st >= 0) {
        if (g_stage >= 0 && st > g_stage)
            g_clock.milestone("a new stage", now);
        g_stage = st;
    }
    if (g_clock.tick(now)) {
        if (g_posted_req != 0)
            H->log(M, SK_INFO, "autosave: save #%llu timed out without confirmation (%s)",
                   (unsigned long long)g_posted_req, g_posted_why.c_str());
        clear_posted();
    }
    if (g_task || g_clock.due(now).empty())
        return;
    // the game's own moments that a save must not break; save_game refuses the others (editors, loads, a planet)
    const char* mod_wait = (g_inhibit_fn && g_inhibit_fn())
                               ? ((g_inhibit_reason_fn && g_inhibit_reason_fn() && *g_inhibit_reason_fn())
                                      ? g_inhibit_reason_fn()
                                      : "inhibited by a mod")
                               : nullptr;
    const char* wait = world::cinematic_playing()      ? "a cinematic plays"
                       : world::save_busy()            ? "a world share's save is being written"
                       : world::saved_box_up()         ? "the last save's box is up"
                       : mod_wait                      ? mod_wait
                                                       : world::share_pause_block_reason();
    if (wait) {
        g_clock.tried(now, false, wait);
        return;
    }
    // BUG-1854: defer autosave by 45 s during Tribal crises (gameover, active combat, recent damage, low hut/pop)
    if (now < g_crisis_defer_until) {
        g_clock.tried(now, false, g_crisis_reason.empty() ? "tribal crisis defer" : g_crisis_reason.c_str());
        return;
    }
    if (const char* crisis = tribe::autosave_crisis_reason()) {
        g_crisis_defer_until = now + kCrisisDeferSec;
        g_crisis_reason = crisis;
        g_clock.tried(now, false, crisis);
        H->log(M, SK_INFO, "autosave: deferred %.0f s (%s) (BUG-1854)", kCrisisDeferSec, crisis);
        return;
    }
    g_task = true;
    g_task_world = g_world;
    H->run_outside_frame(try_task, nullptr);
}

void milestone(const char* why)
{
    if (H && g_fix && hosting())
        g_clock.milestone(why, H->time_seconds());
}

std::string saved_line()
{
    if (!H || !S || S->role() != net::Role::Host)
        return "";
    double s = store::world_name().empty() ? -1.0 : store::since_save();
    std::string t;
    if (s < 0)
        t = i18n::tr("not saved yet");
    else if (s < 60)
        t = i18n::tr("saved just now");
    else {
        int m = (int)(s / 60);
        char b[64];
        if (m < 120)
            snprintf(b, sizeof b, i18n::tr("saved %d min ago"), m);
        else
            snprintf(b, sizeof b, i18n::tr("saved %d h ago"), m / 60);
        t = b;
    }
    if (!g_clock.running())
        return t;
    return t + i18n::tr(" (autosave on)");
}

#ifndef AUTOSAVE_TEST_ONLY
static int command(void*, int argc, const char* const* argv, SkOut* out)
{
    std::string sub = argc > 1 ? argv[1] : "";
    double now = H->time_seconds();
    if (sub == "interval" && argc > 2) { // tests: seconds between timed saves (0: the setting's minutes again)
        g_test_interval = atof(argv[2]);
        H->out_printf(out, "autosave interval %.0f s\n", interval());
        return 0;
    }
    if (sub == "milestone") { // tests: as if a milestone happened now
        milestone(argc > 2 ? argv[2] : "a test milestone");
        H->out_printf(out, "milestone noted (pending=%d)\n", (int)g_clock.pending);
        return 0;
    }
    H->out_printf(out,
                  "autosave: fix=%d running=%d interval=%.0f world=%s stage=%d posted=%u confirmed=%u refused=%u lost=%u "
                  "milestones=%u timer_saves=%u milestone_saves=%u pending=%d due=%s ago=%.0f last=%s refusal=%s\n",
                  (int)g_fix, (int)g_clock.running(), g_clock.interval, g_world.empty() ? "-" : g_world.c_str(), g_stage,
                  g_clock.posted, g_clock.confirmed, g_clock.refused, g_clock.lost, g_clock.milestones, g_by_why[0],
                  g_by_why[1], (int)g_clock.pending, g_clock.due(now).empty() ? "-" : g_clock.due(now).c_str(),
                  store::since_save(), g_last_why.empty() ? "-" : g_last_why.c_str(),
                  g_clock.refusal.empty() ? "-" : g_clock.refusal.c_str());
    return 0;
}

void init(const SkHost* host, SkMod* mod, net::Session* sess, std::function<void(const std::string&)> feed)
{
    H = host;
    M = mod;
    S = sess;
    g_feed = std::move(feed);
    H->command_add(M, "coop.autosave",
                   "coop.autosave [interval <s> | milestone [<why>]] - the host's autosave (E2, BUG-0864): status, test seams",
                   command, nullptr, SK_CMD_MAIN_THREAD);
}
#endif

} // namespace autosave
