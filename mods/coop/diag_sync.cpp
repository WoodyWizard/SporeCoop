// Support diagnostics: the session clock, bug marks, the sync self-check (diag_coop.h,
// docs/REPORTING.md#reporting-support-answers).
#include "diag_coop.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <deque>
#include <cstddef>
#include <cstdio>
#include <map>

#include "cell_rivals_logic.h"
#include "coop_ui.h"
#include "fixes.h"
#include "i18n.h"
#include "modes.h"
#include "player_life.h"
#include "rivals.h"
#include "net/diagmsg.h"

namespace support {

namespace dg = net::diag;

const SkHost* g_H;
SkMod* g_M;
Probe g_P;
Counters g_c;

#define SLOG(...) g_H->log(g_M, SK_INFO, __VA_ARGS__)
#define SWARN(...) g_H->log(g_M, SK_WARN, __VA_ARGS__)

static bool kit_has_clock()
{
    return g_H->size >= offsetof(SkHost, log_session_clock) + sizeof(void*) && g_H->log_session_clock;
}

// ---------------- the session clock ----------------
static double g_host_t0 = -1;     // host: the session began (local time)
static dg::ClockSync g_clock;     // guest: the host's clock
static double g_clock_set = 1e18; // the offset given to SporeKit's log (1e18: none)
static double g_clock_next = 0;
static uint32_t g_clock_seq = 0;
static bool g_clock_told;

bool in_session() { return g_P.sess && g_P.sess->connected(); }

static bool have_clock() { return in_session() && (g_P.sess->role() == net::Role::Host ? g_host_t0 >= 0 : g_clock.valid()); }

static double clock_offset() { return g_P.sess->role() == net::Role::Host ? -g_host_t0 : g_clock.offset(); }

double session_time(bool* ok)
{
    double now = g_H->time_seconds();
    bool k = have_clock();
    if (ok)
        *ok = k;
    return k ? now + clock_offset() : now;
}

static void set_log_clock()
{
    if (!kit_has_clock())
        return;
    if (!have_clock()) {
        if (g_clock_set < 1e17)
            g_H->log_session_clock(0, 0);
        g_clock_set = 1e18;
        return;
    }
    double off = clock_offset();
    if (std::fabs(off - g_clock_set) > 0.002) { // a better sample moved it by more than 2 ms
        g_H->log_session_clock(off, 1);
        g_clock_set = off;
    }
}

static void clock_tick(double now)
{
    if (!in_session() || g_P.sess->role() != net::Role::Client)
        return;
    if (now < g_clock_next)
        return;
    // quickly at first (a good sample needs a quiet moment), then now and then (clock drift)
    g_clock_next = now + (g_clock.samples() < 8 ? 1.0 : 15.0);
    dg::ClockReq q{++g_clock_seq, now};
    net::Writer w;
    q.write(w);
    g_P.sess->send_unreliable_to(0, net::MSG_DIAG, w);
}

static void on_clock_answer(const dg::ClockAns& a)
{
    double now = g_H->time_seconds();
    g_clock.add(a.t_echo, now, a.t_session);
    set_log_clock();
    if (!g_clock_told && g_clock.valid()) {
        g_clock_told = true;
        SLOG("clock: the session clock of the host: session time %.3f, round trip %.1f ms (error under %.0f ms)",
             now + g_clock.offset(), g_clock.rtt() * 1000, g_clock.rtt() * 500 + 1);
    }
}

// ---------------- report screenshots ----------------
// Each MARK (own or a partner's: every player's report shows what that player saw at that moment) and
// "Report a problem" ask SporeKit for a screenshot of the frame for the report archive
// (docs/REPORTING.md#reporting-shots). SporeKit takes it at the next Present, never waiting.
static bool kit_has_shot()
{
    return g_H->size >= offsetof(SkHost, report_shot_pending) + sizeof(void*) && g_H->report_shot &&
           g_H->report_shot_pending;
}

bool shot_setting() { return g_H->config_int(g_M, "report", "screenshot", 1) != 0; }

int report_shot_now(const char* tag, const std::string& caption, std::string* name)
{
    if (!shot_setting()) {
        SLOG("report shot: off ([report] screenshot=0 in coop.ini)");
        return -1;
    }
    if (!kit_has_shot())
        return 0;
    char out[300] = {0};
    int r = g_H->report_shot(tag, caption.c_str(), out, sizeof out);
    if (name)
        *name = r ? out : "";
    return r ? 1 : 0;
}

int report_shot(const char* tag, const std::string& caption, std::string* name)
{
    if (!shot_setting()) {
        SLOG("report shot: off ([report] screenshot=0 in coop.ini)");
        return -1;
    }
    if (!kit_has_shot())
        return 0;
    if (coop_ui::defer_report_shot(tag, caption))
        return 1;
    return report_shot_now(tag, caption, name);
}

int report_shot_state()
{
    if (coop_ui::report_shot_deferred())
        return 1;
    return kit_has_shot() ? g_H->report_shot_pending() : -1;
}

void report_shots_forget()
{
    if (!kit_has_shot())
        return;
    char out[64];
    g_H->report_shot(nullptr, nullptr, out, sizeof out);
}

// ---------------- bug marks ----------------
// BUG-1762: per-sender rate limit on incoming remote dg::kMark messages to prevent chat/screenshot disk floods
static constexpr double kMarkCooldownSec = 5.0;
static std::map<uint8_t, double> g_mark_last;
PLAYER_STATE("diag_sync.marks", [](uint8_t id) { g_mark_last.erase(id); },
             [](uint8_t id) -> size_t { return g_mark_last.count(id); });

static std::string clean(std::string s)
{
    for (auto& c : s)
        if ((unsigned char)c < 0x20)
            c = ' ';
    return s;
}

static void log_mark(const dg::Mark& m, bool own)
{
    g_c.marks++;
    std::string who = clean(m.name);
    char line[400];
    if (m.t_session >= 0)
        snprintf(line, sizeof line, "MARK by '%s' (player %u) at s %.3f: %s", who.c_str(), m.origin, m.t_session,
                 clean(m.text).c_str());
    else
        snprintf(line, sizeof line, "MARK by '%s' (player %u), no session clock: %s", who.c_str(), m.origin,
                 clean(m.text).c_str());
    SWARN("%s", line);
    // the screen of this game at the mark, for the report (a "report shot:" line follows when written).
    // Its caption must not read "MARK by": tools (merge_logs.py, coop_diag.py) count those lines as marks
    char cap[400];
    if (m.t_session >= 0)
        snprintf(cap, sizeof cap, "the mark by '%s' (player %u) at s %.3f: %s", who.c_str(), m.origin, m.t_session,
                 clean(m.text).c_str());
    else
        snprintf(cap, sizeof cap, "the mark by '%s' (player %u), no session clock: %s", who.c_str(), m.origin,
                 clean(m.text).c_str());
    bool shot = report_shot("mark", cap) > 0;
    if (own) {
        if (g_P.chat_log)
            g_P.chat_log(std::string("* ") + i18n::tr("marked for the report: ") + m.text);
        if (g_P.feed)
            g_P.feed(shot ? i18n::tr("Marked for the report with a screenshot (F9, \"Report a problem\" makes the file to send)")
                          : i18n::tr("Marked for the report (F9, \"Report a problem\" makes the file to send)"));
    } else if (g_P.chat_log)
        g_P.chat_log("* " + who + i18n::tr(" marked a problem for the report: ") + m.text);
}

void mark(const std::string& text)
{
    dg::Mark m;
    bool ok = false;
    double t = session_time(&ok);
    m.t_session = ok ? t : -1;
    m.origin = in_session() ? g_P.sess->my_id() : 0;
    m.name = g_P.my_name ? g_P.my_name() : "?";
    std::string tx = text;
    while (!tx.empty() && isspace((unsigned char)tx.back()))
        tx.pop_back();
    m.text = tx.empty() ? "(no text)" : tx.substr(0, utf8::cut_bytes(tx, dg::kMarkTextMax));
    log_mark(m, true);
    if (!in_session())
        return;
    net::Writer w;
    m.write(w);
    if (g_P.sess->role() == net::Role::Host)
        g_P.sess->broadcast_reliable(net::MSG_DIAG, w);
    else
        g_P.sess->send_reliable_to(0, net::MSG_DIAG, w);
}

bool chat_command(const std::string& text)
{
    size_t i = 0;
    while (i < text.size() && isspace((unsigned char)text[i]))
        i++;
    if (text.size() - i < 4)
        return false;
    std::string head = text.substr(i, 4);
    for (auto& c : head)
        c = (char)tolower((unsigned char)c);
    if (head != "/bug" || (text.size() > i + 4 && !isspace((unsigned char)text[i + 4])))
        return false;
    std::string rest = text.substr(std::min(text.size(), i + 5));
    mark(rest);
    return true;
}

// ---------------- the sync self-check ----------------
static double g_sync_interval = 30.0; // [coop] sync_check (s), 0 = off
static std::string g_force;           // tests: coop.diag sync force <shift|drop|ghost|dna>

struct GuestCheck {
    uint32_t seq = 0;
    bool waiting = false, recheck = false, deaf = false;
    double asked = 0, next = 0;
    int unanswered = 0;
    std::vector<dg::Issue> first;
    std::string last_mismatch;  // ids of the last reported mismatch (repeats are rate limited)
    double last_mismatch_at = -1e9;
    int repeats = 0;
    int ok_window = 0;          // OKs since the last OK summary
    double ok_window_since = 0;
    uint32_t ok_told_place = 0; // the stage of the last OK line written
    int late_run = 0;           // checks in a row that passed only through the BUG-0379 windows (BUG-0430)
    bool stood = false;         // BUG-1339: its last digest said its game stands
    std::set<uint32_t> band;    // the band cells of the last check (dg::Late::steady)
    double last_terrain_warn = -1e9; // BUG-1537: rate-limit terrain height warnings per guest
};
// BUG-0379: the host's own shared totals (dna, cell food) of the last seconds. A guest shows a total
// the host sends it (MSG_CELL_FOOD) up to ~0.5 s after the host counted it, and the host builds its
// digest a round trip after the guest built its own: in a 4-player Cell game that ate every few
// seconds two checks 3 s apart each caught the guest one meal behind ("cell food: host 252, guest
// 240", the guest at 252 0.15 s later), a MISMATCH without a desync. A guest value the host had
// within kTotalLag s before it asked is no difference.
// BUG-0588: after the City Hall editor of the end of Tribe the host's game has every animal at (0 0 0) (it takes the
// Tribe world down for Civ) while the guests' proxies stay: "n: 46 apart" MISMATCH (lab 20261104-224338). The check
// does not compare while the host's stage ends. Off: compared (0.7.7).
static bool g_stage_end_fix = true;
COOP_FIX("diag.stage_end", "BUG-0588", g_stage_end_fix, "sync-check: nothing is compared while the host's game ends its stage (Tribe -> Civ editors)");
// BUG-0754: a guest the host shares its world with is not compared for kShareQuiet s after the share was asked for: the
// host saves (a 0.8 s hitch), the transfer runs and the guest loads the received world. In campaign_ct (lab
// 20261108-085348-2 #2 of fix/w46-k4-ground) a check of that moment took the host's family members (moved with the
// host through its save) for 4 NPCs 21-28 m apart, a MISMATCH on both games, and the guest replaced its world 1.3 s
// later. Off: compared (0.7.10).
static bool g_share_quiet_fix = true;
COOP_FIX("diag.share_quiet", "BUG-0754", g_share_quiet_fix, "sync-check: a guest is not compared while the host shares its world with it (the save, the transfer, its load)");
constexpr double kShareQuiet = 20.0;
// BUG-0430: the windows above (BUG-0379: totals, cells) take a guest a moment late for no difference, so one
// late for good passed every check. Three checks in a row that needed a window (a total only the host's recent value
// matched while the host had left it over 1 s before asking, or over 5 % of the guest's sent band of cells missing that
// were in the band at the check before too: lab 20261108-080337 showed that a rising total or a changing set alone
// is the normal one-update lag) are a `late` issue (it goes through the recheck as
// any other). Off: never (0.7.10). The count: sync_late= in coop.diag.
static bool g_fix_late_streak = true;
COOP_FIX("diag.late_streak", "BUG-0379 BUG-0430", g_fix_late_streak, "sync-check: a guest that passes 3 checks in a row only through the late windows is reported late");
static unsigned g_sync_late = 0;
static bool g_guest_stands_fix = true;
COOP_FIX("diag.guest_stands", "BUG-1339", g_guest_stands_fix,
         "sync-check: a guest whose own game stands paused is not compared until it goes on (its world waits)");
static unsigned g_sync_stands = 0;
constexpr double kTotalLag = 3.0;
constexpr double kLateAge = 1.0; // a guest value the host left more than this before asking is late (BUG-0430)
struct TotalAt {
    double t;
    uint8_t id;
    float v;
    uint8_t guest = 0; // BUG-1310: kTotalDnaOwn: the guest whose wallet it is (0: the host's own totals)
};
static std::deque<TotalAt> g_host_totals;
static double g_host_totals_next;

static std::map<uint8_t, GuestCheck> g_guests; // host
static bool g_rejoin_grace_fix = true;
COOP_FIX("diag.rejoin_grace", "BUG-0380", g_rejoin_grace_fix,
         "sync-check: a player who leaves and joins again is first checked 10 s after the join, like a newcomer");
static uint32_t g_guest_told_place;            // guest: the stage of the last OK line written
static uint32_t g_seq;

// BUG-0378: players and ships are not compared where neither game has a place (world 0)
static bool g_no_place_fix = true;
COOP_FIX("sync.no_place", "BUG-0378", g_no_place_fix,
         "sync-check: no players / ships compared in world 0 (the galaxy view: nobody's ship is shown there)");

// BUG-1216: NPCs are compared at their heights over each game's own terrain (dg::Limits::npc_agl): the host's live
// Civ world and the guests' copy of its save differed by 10.5 m in height at a standing herd, every proxy stood on
// its guest's ground, and the absolute positions were "n apart" on every guest (campaign_tc2, lab 20261116-025154).
// Off: absolute positions (0.7.14).
static bool g_npc_agl_fix = true;
COOP_FIX("sync.npc_agl", "BUG-1216", g_npc_agl_fix,
         "sync-check: animals are compared by their height over each game's own ground, not by an absolute height");
// BUG-1537: BUG-1216 hides multi-metre terrain divergence (such as a guest cold reload with D3D9 device resets dropping
// nest terrain 1.3-3.0 m below the host's). Check ground radius (|pos| - agl) under matched Creature NPCs and log a
// rate-limited warning when the absolute terrain difference reaches kTerrainWarnM. Off: no terrain check (0.7.17).
static bool g_terrain_check_fix = true;
COOP_FIX("sync.terrain_check", "BUG-1537", g_terrain_check_fix,
         "sync-check: compares absolute ground height under matched Creature NPCs and warns when host and guest terrain diverge by over 1 m");
constexpr float kTerrainWarnM = 1.0f;
static uint32_t g_terrain_warns = 0;
static float g_terrain_max_m = 0.f;

// BUG-0378: in Space a player's allowed distance grows with its speed. The guest's digest is read
// when the host's request arrives, the host's when the guest's digest arrives (both at the start of
// the mod's frame, before any puppet is driven: what the frames showed); a puppet is drawn 0.10 s
// behind its newest state (interpolation), which is up to one send interval (1/15 s at 30 fps) plus
// one way old. So a ship's two positions are ~0.2 s + a round trip (+ half the owner's round trip
// when the state came through the host) apart in time: at Space speeds (30-100+ m/s) 10-30 m
// (campaign "p apart" 10-30 m, BUG-0378). Off: the fixed 10 m.
static bool g_speed_slack_fix = true;
COOP_FIX("sync.speed_slack", "BUG-0378", g_speed_slack_fix,
         "sync-check: in Space a player's position limit grows with its speed x the time between the two reads");

static void add_speed_slack(dg::Limits& l, uint32_t mode, uint8_t guest)
{
    if (!g_speed_slack_fix || mode != modes::kSpace || !g_P.player_speeds || !g_P.sess)
        return;
    auto rtt = [](uint8_t id) {
        net::Session::Link lk;
        return g_P.sess->link_of(id, lk) && lk.rtt_ms >= 0 ? lk.rtt_ms / 1000.0 : 0.1;
    };
    double base = 0.2 + rtt(guest);
    for (auto& [id, v] : g_P.player_speeds()) {
        double t = base + (id != 0 && id != guest ? rtt(id) / 2 : 0.0);
        t = std::min(t, 1.0);
        if (std::isfinite(v) && v > 0)
            l.slack[dg::make_key('p', id)] = (float)std::min(v * t, 300.0);
    }
}

// BUG-0547: a guest's copy of the host's ship is drawn where the host's ship was a moment before (the interpolation
// delay, the trip of the state, the frames of both games): the speed slack above takes the ship's speed at the read
// times that moment, but a ship that flies key pulses (a rescue, play_space) slows down, stops and turns within it.
// Then its copy is still on the path it flew at full speed, 46-50 m behind (MISMATCH p0 46.2 in space_rescue, p0 50.0
// in play_space of the 0.7.10 final check) while the speed at the read allows 10-30 m. The host keeps its own ship's
// path of the last seconds (every frame) and a copy within the player limit of that path's last kPathWindow s (plus the
// guest's round trip) is no difference. Seen in coop_space_fast_sync.py: copies 35-270 m from the ship lay 0.0-9.9 m
// from its path, 0.17-0.81 s back (the longer ones with latency spikes of 300 ms), with a slack of 15-190 m. Off: the
// speed slack only (0.7.10).
static bool g_own_path_fix = true;
COOP_FIX("sync.own_path", "BUG-0547", g_own_path_fix,
         "sync-check: in Space a guest's copy of the host's ship is compared with the host's path of the last second");
constexpr double kPathWindow = 1.0;
static std::deque<dg::PathPoint> g_own_path;
static uint32_t g_own_path_saved; // differences the path took back (coop.diag sync)

static void record_own_path(double now)
{
    net::Vec3 p;
    if (!g_P.own_position || !g_P.mode || g_P.mode() != modes::kSpace || !g_P.own_position(p)) {
        g_own_path.clear();
        return;
    }
    if (!g_own_path.empty() && now <= g_own_path.back().t)
        return;
    g_own_path.push_back({now, p.x, p.y, p.z});
    while (g_own_path.size() > 2 && g_own_path.front().t < now - 2.5)
        g_own_path.pop_front();
}

// the host's own player key in `c`: a pos issue of a copy that lies on the host's path is taken back
static void own_path_check(const dg::Digest& hd, const dg::Digest& gd, const dg::Limits& lim, dg::Compared& c, double now,
                           double rtt)
{
    if (hd.mode != modes::kSpace || g_own_path.empty())
        return;
    uint32_t k = dg::make_key('p', hd.self);
    std::string id = "pos:" + dg::key_text(k);
    auto is = std::find_if(c.issues.begin(), c.issues.end(), [&](const dg::Issue& i) { return i.id == id; });
    if (is == c.issues.end())
        return;
    const dg::Entry *he = nullptr, *ge = nullptr;
    for (auto& e : hd.entries)
        if (e.key == k)
            he = &e;
    for (auto& e : gd.entries)
        if (e.key == k)
            ge = &e;
    if (!he || !ge)
        return;
    // the path moved to the digest's own position (the same point unless a test shifts it: coop.diag sync force shift)
    const dg::PathPoint& last = g_own_path.back();
    float ox = he->x - last.x, oy = he->y - last.y, oz = he->z - last.z;
    double window = kPathWindow + std::min(rtt, 1.0);
    dg::PathHit h = dg::path_distance(g_own_path, ge->x - ox, ge->y - oy, ge->z - oz, now - window);
    bool back = g_own_path_fix && h.d <= lim.pos('p');
    if (g_detail >= 1)
        SLOG("sync-check: %s %.1f m from the host's ship, %.1f m from its path of the last %.1f s (nearest %.2f s ago), "
             "slack %.1f m%s",
             dg::key_text(k).c_str(), is->value, h.d, window, h.lag, lim.slack_of(k),
             back ? ": on its path, no difference (BUG-0547)" : g_own_path_fix ? ": off its path" : " (sync.own_path off)");
    if (back) {
        g_own_path_saved++;
        c.issues.erase(is);
    }
}

// BUG-0758: the same mechanism mirrored: a guest's own ship (p<guest>) is compared between the host's copy of it (drawn
// a state late, interpolated) and the guest's real ship. A guest flying key pulses (the campaign's rescue rounds,
// play_space) is further back on its path than its speed at the read allows (MISMATCH p1 79.8, p3 30.2 in the 0.7.11
// final check's campaign). The host keeps each guest ship's path from the states it received (every new state, the
// last 2.5 s) and takes the difference back when both lie on that path: the host's copy within the player limit of
// the path's last kPathWindow s (plus the guest's round trip), the guest's own position within the player limit plus
// its speed slack (the newest state is that much behind the ship; a forced shift or a ship the states do not follow
// stays off). Off: the speed slack only (0.7.11).
static bool g_guest_path_fix = true;
COOP_FIX("sync.own_path_guests", "BUG-0758", g_guest_path_fix,
         "sync-check: in Space the host's copy of a guest's own ship is compared with that guest's path of the last second");
static std::map<uint8_t, std::deque<dg::PathPoint>> g_guest_paths;
static std::map<uint8_t, uint32_t> g_guest_path_time; // the sender time of the newest state recorded
static uint32_t g_guest_path_saved;

static void record_guest_paths(double now)
{
    if (!g_P.partner_states || !g_P.mode || g_P.mode() != modes::kSpace) {
        g_guest_paths.clear();
        g_guest_path_time.clear();
        return;
    }
    std::set<uint8_t> seen;
    for (auto& s : g_P.partner_states()) {
        seen.insert(s.id);
        auto& path = g_guest_paths[s.id];
        auto t = g_guest_path_time.find(s.id);
        if (t != g_guest_path_time.end() && t->second == s.time_ms && !path.empty())
            continue; // no new state
        g_guest_path_time[s.id] = s.time_ms;
        if (!path.empty() && now <= path.back().t)
            continue;
        path.push_back({now, s.pos.x, s.pos.y, s.pos.z});
        while (path.size() > 2 && path.front().t < now - 2.5)
            path.pop_front();
    }
    for (auto it = g_guest_paths.begin(); it != g_guest_paths.end();)
        if (seen.count(it->first)) {
            ++it;
        } else {
            g_guest_path_time.erase(it->first);
            it = g_guest_paths.erase(it);
        }
}

// the guest's own player key in `c`: a pos issue where the host's copy and the guest's ship lie on the guest's path is
// taken back
static void guest_path_check(uint8_t guest, const dg::Digest& hd, const dg::Digest& gd, const dg::Limits& lim,
                             dg::Compared& c, double now, double rtt)
{
    if (hd.mode != modes::kSpace)
        return;
    auto pit = g_guest_paths.find(guest);
    if (pit == g_guest_paths.end() || pit->second.empty())
        return;
    uint32_t k = dg::make_key('p', guest);
    std::string id = "pos:" + dg::key_text(k);
    auto is = std::find_if(c.issues.begin(), c.issues.end(), [&](const dg::Issue& i) { return i.id == id; });
    if (is == c.issues.end())
        return;
    const dg::Entry *he = nullptr, *ge = nullptr;
    for (auto& e : hd.entries)
        if (e.key == k)
            he = &e;
    for (auto& e : gd.entries)
        if (e.key == k)
            ge = &e;
    if (!he || !ge)
        return;
    double window = kPathWindow + std::min(rtt, 1.0);
    dg::PathHit hc = dg::path_distance(pit->second, he->x, he->y, he->z, now - window);
    dg::PathHit hs = dg::path_distance(pit->second, ge->x, ge->y, ge->z, now - window);
    bool on = hc.d <= lim.pos('p') && hs.d <= lim.pos('p') + lim.slack_of(k);
    bool back = g_guest_path_fix && on;
    if (g_detail >= 1)
        SLOG("sync-check: %s %.1f m from the guest's ship, the host's copy %.1f m from its path of the last %.1f s "
             "(nearest %.2f s ago), the ship %.1f m from it, slack %.1f m%s",
             dg::key_text(k).c_str(), is->value, hc.d, window, hc.lag, hs.d, lim.slack_of(k),
             back ? ": on its path, no difference (BUG-0758)"
                  : g_guest_path_fix ? ": off its path" : on ? ": on its path (sync.own_path_guests off)" : ": off its path (sync.own_path_guests off)");
    if (back) {
        g_guest_path_saved++;
        c.issues.erase(is);
    }
}

// BUG-0379: in a crowded pool the host's choice of a guest's 900 nearest cells (around its view
// centre, a state late) and the compare's (around the guest's own position) differ near rank 900: a guest must have
// only the nearest 80% of them (dg::Limits::cell_sure)

// BUG-0606: a Cell level change multiplies every position by old / new world scale about the origin, on each
// game at its own moment, and the end of Cell shrinks the scale for ~40 s (a cell 74 m from the origin went to
// 42 000 at ~2800 m/s in the game's numbers while it stood still on the screen). The guest's digest is in its
// own scale at the moment it was built, the host's in its own at another: the host's own cell came out 359-740
// "apart" on every guest (campaign_ct, lab 20261105-233139) with nothing to see. The host compares the guest's
// Cell positions converted into its own scale (times guest scale / host scale; pos x scale stays the same for a
// cell at rest through a change).
static void to_host_scale(const dg::Digest& hd, dg::Digest& gd)
{
    if (hd.mode != modes::kCell || gd.mode != modes::kCell || !(hd.scale > 0) || !(gd.scale > 0) ||
        hd.scale == gd.scale)
        return;
    float k = gd.scale / hd.scale;
    for (auto& e : gd.entries) {
        e.x *= k;
        e.y *= k;
        e.z *= k;
    }
}

static dg::Limits limits_for(uint32_t mode, uint32_t world)
{
    dg::Limits l;
    l.no_place = g_no_place_fix && world == 0;
    if (mode == modes::kTribe || mode == modes::kCiv)
        l.npc_missing = false; // RTS stages: NPCs are sent around the tribe / cities
    l.npc_agl = g_npc_agl_fix; // BUG-1216
    return l;
}

static dg::Digest build_digest(uint32_t seq)
{
    dg::Digest d;
    d.seq = seq;
    d.self = in_session() ? g_P.sess->my_id() : 0;
    d.mode = g_P.mode ? g_P.mode() : 0;
    d.world = g_P.place ? g_P.place() : 0;
    uint32_t ed = 0;
    d.vote = g_P.vote && g_P.vote(ed);
    d.vote_editor = d.vote ? ed : 0;
    float dna;
    if (g_P.dna && g_P.dna(dna))
        d.totals.push_back({dg::kTotalDna, dna});
    int food;
    if (g_P.cell_food && g_P.cell_food(food))
        d.totals.push_back({dg::kTotalCellFood, (float)food});
    float bar;
    if (g_P.bar && g_P.bar(bar)) // BUG-1310: compared by the host for a guest with its own DNA only
        d.totals.push_back({dg::kTotalBar, bar});
    d.stands = g_P.stands && g_P.stands() ? 1 : 0; // BUG-1339
    if (g_P.players_out)
        d.out = g_P.players_out();
    if (g_P.cell_scale)
        d.scale = g_P.cell_scale();
    if (g_P.entries)
        for (auto& e : g_P.entries())
            if (uint32_t k = dg::parse_key(e.key))
                d.entries.push_back({k, e.pos.x, e.pos.y, e.pos.z,
                                     dg::key_kind(k) == 'n' && g_P.over_ground ? g_P.over_ground(e.pos) : dg::kEntryNoAgl}); // BUG-1216
    // tests: a difference on purpose (coop.diag sync force ...)
    if (g_force == "shift")
        for (auto& e : d.entries)
            if (e.key == dg::make_key('p', d.self))
                e.x += 100;
    if (g_force == "drop")
        for (size_t i = 0; i < d.entries.size(); i++)
            if (dg::key_kind(d.entries[i].key) != 'p') {
                d.entries.erase(d.entries.begin() + i);
                break;
            }
    if (g_force == "ghost")
        d.entries.push_back({dg::make_key('n', 0xFFFFF0), 0, 0, 0});
    if (g_force == "dna")
        for (auto& t : d.totals)
            if (t.first == dg::kTotalDna)
                t.second += 50;
    if (g_force == "terrain") // tests (BUG-1537): drop NPC ground radius by 2.5 m while keeping agl identical
        for (auto& e : d.entries)
            if (dg::key_kind(e.key) == 'n' && dg::entry_agl_known(e.agl)) {
                float r = std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z);
                if (r > 10.f) {
                    float k = (r - 2.5f) / r;
                    e.x *= k;
                    e.y *= k;
                    e.z *= k;
                }
            }
    return d;
}

static std::string place_text(uint32_t mode, uint32_t world)
{
    char b[64];
    snprintf(b, sizeof b, "%s %08X", modes::mode_name(mode), world);
    return b;
}

// BUG-0381: under a MISMATCH, what this game knows of the NPCs / citizens named in it (at most 3)
static void describe_keys(const std::string& text)
{
    if (!g_P.describe)
        return;
    int n = 0;
    for (size_t i = 0; i + 1 < text.size() && n < 3; i++) {
        char k = text[i];
        if ((k != 'n' && k != 't') || (i && text[i - 1] != '(' && text[i - 1] != ' ') || !isdigit((unsigned char)text[i + 1]))
            continue;
        size_t j = i + 1;
        while (j < text.size() && isdigit((unsigned char)text[j]))
            j++;
        std::string key = text.substr(i, j - i), d = g_P.describe(key);
        SLOG("sync-check:   %s here: %s", key.c_str(), d.empty() ? "not listed" : d.c_str());
        n++;
        i = j;
    }
}

static std::string name_of(uint8_t id) { return g_P.sess ? g_P.sess->name_of(id) : "?"; }

static void send_result(uint8_t to, uint32_t seq, uint8_t state, int objects, const std::string& text)
{
    dg::ResultMsg m{seq, state, (uint16_t)std::min(objects, 65535), text};
    net::Writer w;
    m.write(w);
    g_P.sess->send_reliable_to(to, net::MSG_DIAG, w);
}

// host: a guest's digest arrived
static void on_digest(uint8_t from, const dg::Digest& gd, size_t bytes)
{
    auto it = g_guests.find(from);
    if (it == g_guests.end() || !it->second.waiting || gd.seq != it->second.seq)
        return;
    GuestCheck& g = it->second;
    g.waiting = false;
    g.unanswered = 0;
    g_c.sync_bytes += bytes;
    double now = g_H->time_seconds();
    double t0 = now;
    dg::Digest hd = build_digest(gd.seq);
    dg::Limits lim = limits_for(hd.mode, hd.world);
    add_speed_slack(lim, hd.mode, from);
    // BUG-1309: on a slow link the host's paced Cell state lists only this guest's nearest N cells (all that the link
    // carries in a round, ~320 at 512 kbit/s): the same rule as the 900 of BUG-0295 with this guest's N (only the
    // nearest cell_sure part of it must be there)
    if (hd.mode == modes::kCell && g_P.cell_sent)
        if (size_t n = g_P.cell_sent(from))
            lim.cell_sent = std::min(lim.cell_sent, n);
    dg::Digest gconv = gd;
    // BUG-1310: a guest with its own DNA (WP-D) is compared with the host's record of its wallet, and its bar with the
    // host's (the party's); the others with the host's DNA as before
    float own_v = 0;
    bool own = g_P.dna_own && g_P.dna_own(from, own_v);
    dg::own_dna_view(hd, gconv, own, own_v);
    std::vector<std::pair<uint8_t, float>> recent, fresh;
    for (auto& r : g_host_totals)
        if (r.t >= g.asked - kTotalLag && (r.guest == 0 || r.guest == from)) {
            recent.push_back({r.id, r.v});
            if (r.t >= g.asked - kLateAge)
                fresh.push_back({r.id, r.v});
        }
    std::set<uint32_t> steady = std::move(g.band);
    dg::Late late;
    if (g_fix_late_streak) {
        late.fresh = &fresh;
        late.steady = &steady;
    }
    to_host_scale(hd, gconv); // BUG-0606
    dg::Compared c = dg::compare(hd, gconv, lim, &recent, late);
    g.band = c.band;
    {
        net::Session::Link lk; // BUG-0547: the guest's round trip widens the window
        double rtt = g_P.sess->link_of(from, lk) && lk.rtt_ms >= 0 ? lk.rtt_ms / 1000.0 : 0.1;
        own_path_check(hd, gconv, lim, c, now, rtt);
        guest_path_check(from, hd, gconv, lim, c, now, rtt); // BUG-0758
    }
    if (g_stage_end_fix && g_P.stage_end && g_P.stage_end())
        c.other_place = true; // BUG-0588
    if (g_share_quiet_fix && g_P.since_share && g_P.since_share(from) < kShareQuiet)
        c.other_place = true; // BUG-0754
    // BUG-1552 / BUG-1771: in Cell Rivals when world_scale diverges (>= 1.8x), the guest intentionally switches
    // to its own local Cell pool instead of mirroring host cells; skip false `c: missing on the guest` mismatches.
    if (hd.mode == modes::kCell && gd.mode == modes::kCell && rivals::active_in_mode(modes::kCell) &&
        cell_rivals_logic::scale_diverged(hd.scale, gd.scale))
        c.other_place = true;
    // BUG-1339 (diag.guest_stands): a guest whose own game time stands (its pause menu, a planner, a wait) runs no world:
    // a city the host founded meanwhile and its vehicles come there when it goes on (BUG-0335; the campaign's own
    // compare and census skip such a guest the same way). Lab 20261119-214823 campaign_tc2: Carol's game stood 4.5 min,
    // `v: 1..3 missing on the guest` for the host's two new cities. Off: compared (0.7.16 before the fix).
    if (g_guest_stands_fix && gd.stands) {
        c.other_place = true;
        if (!g.stood && g_detail >= 1)
            SLOG("sync-check: player %u's own game stands (paused): not compared until it goes on (BUG-1339)", (unsigned)from);
        g_sync_stands++;
    }
    g.stood = gd.stands != 0;
    if (!c.other_place && dg::late_streak(g.late_run, c) && g_fix_late_streak) {
        char lb[160];
        snprintf(lb, sizeof lb, "late: %d checks in a row matched only through the late windows (totals %d, cells %d of %d)",
                 g.late_run, c.late_totals, c.late_cells, c.late_band);
        c.issues.push_back({"late", "late", "", (float)g.late_run, lb});
        g_sync_late++;
    }
    double ms = (g_H->time_seconds() - t0) * 1000;
    g_c.sync_checks++;
    g_c.sync_ms_sum += ms;
    g_c.sync_ms_n++;
    g_c.sync_ms_max = std::max(g_c.sync_ms_max, ms);
    g.next = now + g_sync_interval;
    std::string who = "player " + std::to_string(from) + " '" + name_of(from) + "'";
    if (c.other_place) {
        g.recheck = false;
        if (g_detail >= 2)
            SLOG("sync-check: %s plays elsewhere (%s), not compared", who.c_str(), dg::describe(c.issues).c_str());
        send_result(from, gd.seq, dg::kResOtherPlace, 0, "");
        return;
    }
    if (g_terrain_check_fix && hd.mode == modes::kCreature) { // BUG-1537: catch absolute terrain drop hidden by agl
        dg::TerrainDiff td = dg::terrain_diff(hd, gconv, lim);
        if (td.count > 0 && td.max_abs >= kTerrainWarnM) {
            g_terrain_warns++;
            if (td.max_abs > g_terrain_max_m)
                g_terrain_max_m = td.max_abs;
            if (now - g.last_terrain_warn >= 60.0) {
                g.last_terrain_warn = now;
                SWARN("sync-check: terrain height differs with %s (%s, %d NPCs, max %+.2f m at %s: host %.2f m, guest %.2f m, BUG-1537)",
                      who.c_str(), place_text(hd.mode, hd.world).c_str(), td.count, td.signed_max,
                      dg::key_text(td.key).c_str(), td.host_ground, td.guest_ground);
            }
        }
    }
    std::vector<dg::Issue> issues = c.issues;
    if (g.recheck)
        issues = dg::persistent(g.first, c.issues); // only what lasted 3 s
    std::string place = place_text(hd.mode, hd.world);
    if (issues.empty()) {
        g_c.sync_ok++;
        if (g.recheck && g_detail >= 2)
            SLOG("sync-check: %s OK on the recheck (the difference passed)", who.c_str());
        g.recheck = false;
        g.ok_window++;
        if (g.ok_told_place != (hd.mode ^ hd.world) && g_detail >= 1) { // the first OK of each stage
            g.ok_told_place = hd.mode ^ hd.world;
            SLOG("sync-check: OK with %s (%s, %d objects compared: %s; check %.2f ms, %u bytes)", who.c_str(), place.c_str(),
                 c.objects, dg::counts(hd).c_str(), ms, (unsigned)bytes);
            g.ok_window = 0;
            g.ok_window_since = now;
        } else if (now - g.ok_window_since >= 600 && g_detail >= 1) { // then a summary every 10 minutes
            SLOG("sync-check: OK x%d with %s in the last %.0f min (%s, %d objects)", g.ok_window, who.c_str(),
                 (now - g.ok_window_since) / 60, place.c_str(), c.objects);
            g.ok_window = 0;
            g.ok_window_since = now;
        }
        send_result(from, gd.seq, dg::kResOk, c.objects, "");
        return;
    }
    std::string text = dg::describe(issues);
    if (!g.recheck) { // look again in 3 s: a difference of one moment is no desync
        g_c.sync_differs++;
        g.recheck = true;
        g.first = c.issues;
        g.next = now + 3.0;
        if (g_detail >= 2)
            SLOG("sync-check: %s differs, rechecking in 3 s: %s", who.c_str(), text.c_str());
        send_result(from, gd.seq, dg::kResDiffers, c.objects, text);
        return;
    }
    g.recheck = false;
    g_c.sync_mismatch++;
    std::string ids;
    for (auto& i : issues)
        ids += i.id + " ";
    if (ids == g.last_mismatch && now - g.last_mismatch_at < 300) {
        g.repeats++; // the same lasting difference: once per 5 minutes
    } else {
        SWARN("sync-check: MISMATCH with %s (%s, 2 checks 3 s apart, %d objects compared%s): %s", who.c_str(),
              place.c_str(), c.objects,
              g.repeats ? (", seen " + std::to_string(g.repeats) + " more times before").c_str() : "", text.c_str());
        g.last_mismatch = ids;
        g.last_mismatch_at = now;
        g.repeats = 0;
        describe_keys(text);
    }
    send_result(from, gd.seq, dg::kResMismatch, c.objects, text);
}

// guest: the host's verdict
static void on_result(const dg::ResultMsg& m)
{
    uint32_t place = (g_P.mode ? g_P.mode() : 0) ^ (g_P.place ? g_P.place() : 0);
    std::string where = place_text(g_P.mode ? g_P.mode() : 0, g_P.place ? g_P.place() : 0);
    g_c.sync_checks++;
    switch (m.state) {
    case dg::kResOk:
        g_c.sync_ok++;
        if (g_guest_told_place != place && g_detail >= 1) {
            g_guest_told_place = place;
            SLOG("sync-check: OK with the host (%s, %u objects compared)", where.c_str(), m.objects);
        }
        break;
    case dg::kResDiffers:
        g_c.sync_differs++;
        if (g_detail >= 2)
            SLOG("sync-check: differs from the host, rechecking in 3 s: %s", m.text.c_str());
        break;
    case dg::kResMismatch:
        g_c.sync_mismatch++;
        SWARN("sync-check: MISMATCH with the host (%s, %u objects compared): %s", where.c_str(), m.objects, m.text.c_str());
        describe_keys(m.text);
        break;
    default:
        if (g_detail >= 2)
            SLOG("sync-check: the host plays elsewhere, not compared");
    }
}

// guest: the host asks for our digest
static void on_digest_req(uint32_t seq)
{
    double t0 = g_H->time_seconds();
    dg::Digest d = build_digest(seq);
    net::Writer w;
    d.write(w);
    double ms = (g_H->time_seconds() - t0) * 1000;
    g_c.sync_guest_ms_sum += ms;
    g_c.sync_guest_ms_n++;
    g_c.sync_guest_ms_max = std::max(g_c.sync_guest_ms_max, ms);
    g_c.sync_bytes += w.size();
    g_P.sess->send_reliable_to(0, net::MSG_DIAG, w);
}

void sync_tick(double now)
{
    clock_tick(now);
    if (!in_session() || g_P.sess->role() != net::Role::Host || g_sync_interval <= 0) {
        if (!in_session())
            g_guests.clear();
        g_own_path.clear();
        g_guest_paths.clear();
        g_guest_path_time.clear();
        return;
    }
    record_own_path(now); // BUG-0547
    record_guest_paths(now); // BUG-0758
    // BUG-0380: a player who left kept its entry, so the same id joining again was checked on the old
    // schedule (6 s after its world load in civ_city_join: the catch-up's city was still on its way)
    // instead of 10 s after the join like a newcomer. Off: the entry stays (0.7.3.3).
    if (g_rejoin_grace_fix)
        for (auto it = g_guests.begin(); it != g_guests.end();) {
            bool here = false;
            for (auto& p : g_P.sess->players())
                here = here || p.id == it->first;
            it = here ? std::next(it) : g_guests.erase(it);
        }
    if (now >= g_host_totals_next) { // BUG-0379: the host's totals of the last seconds
        g_host_totals_next = now + 0.1;
        float dna;
        int food;
        if (g_P.dna && g_P.dna(dna))
            g_host_totals.push_back({now, dg::kTotalDna, dna});
        if (g_P.cell_food && g_P.cell_food(food))
            g_host_totals.push_back({now, dg::kTotalCellFood, (float)food});
        float bar, own;
        if (g_P.bar && g_P.bar(bar)) // BUG-1310
            g_host_totals.push_back({now, dg::kTotalBar, bar});
        if (g_P.dna_own) // BUG-1310: each own wallet's last seconds (a guest shows its total a moment after the host)
            for (auto& p : g_P.sess->players())
                if (p.id != 0 && g_P.dna_own(p.id, own))
                    g_host_totals.push_back({now, dg::kTotalDnaOwn, own, p.id});
        while (!g_host_totals.empty() && g_host_totals.front().t < now - kTotalLag - 25.0)
            g_host_totals.pop_front(); // a guest answers within 20 s (or is asked again)
    }
    // one guest per frame at most: the cost of a check is spread over frames
    for (auto& p : g_P.sess->players()) {
        if (p.id == 0)
            continue;
        auto [it, fresh] = g_guests.try_emplace(p.id);
        GuestCheck& g = it->second;
        if (fresh) {
            g.next = now + 10.0 + 2.0 * p.id; // after the join settled, guests apart
            g.ok_window_since = now;
        }
        if (g.deaf)
            continue;
        if (g.waiting) {
            if (now - g.asked > 20.0) {
                g.waiting = false;
                g.next = now + g_sync_interval;
                if (++g.unanswered >= 3) {
                    g.deaf = true;
                    SLOG("sync-check: player %u '%s' does not answer (an older SporeCoop?): not checked", p.id, p.name.c_str());
                }
            }
            continue;
        }
        if (now < g.next)
            continue;
        g.seq = ++g_seq;
        g.waiting = true;
        g.asked = now;
        net::Writer w;
        w.u8(dg::kDigestReq);
        w.u32(g.seq);
        g_P.sess->send_reliable_to(p.id, net::MSG_DIAG, w);
        break;
    }
    for (auto it = g_guests.begin(); it != g_guests.end();) { // players that left
        bool here = false;
        for (auto& p : g_P.sess->players())
            here |= p.id == it->first;
        it = here ? std::next(it) : g_guests.erase(it);
    }
}

void sync_on_session_end()
{
    g_guests.clear();
    g_host_totals.clear();
    g_mark_last.clear();
    g_guest_told_place = 0;
    g_host_t0 = -1;
    g_clock.clear();
    g_clock_told = false;
    g_clock_next = 0;
    set_log_clock();
}

void sync_on_message(uint8_t from, net::Reader& r)
{
    if (!g_P.sess)
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    bool host = g_P.sess->role() == net::Role::Host;
    switch (kind) {
    case dg::kClockReq: {
        dg::ClockReq q;
        if (host && q.read(r) && g_host_t0 >= 0) {
            dg::ClockAns a{q.seq, q.t_local, session_time()};
            net::Writer w;
            a.write(w);
            g_P.sess->send_unreliable_to(from, net::MSG_DIAG, w);
        }
        break;
    }
    case dg::kClockAns: {
        dg::ClockAns a;
        if (!host && from == 0 && a.read(r))
            on_clock_answer(a);
        break;
    }
    case dg::kMark: {
        dg::Mark m;
        if (!m.read(r))
            break;
        if (!host && from != 0)
            break;
        double now = g_H ? g_H->time_seconds() : 0.0;
        uint8_t sender = host ? from : m.origin;
        auto it = g_mark_last.find(sender);
        if (it != g_mark_last.end() && now - it->second < kMarkCooldownSec)
            break;
        g_mark_last[sender] = now;
        if (host) {
            m.origin = from; // never trust the id from the wire
            m.name = name_of(from);
            net::Writer w;
            m.write(w);
            g_P.sess->broadcast_reliable(net::MSG_DIAG, w, from);
        }
        log_mark(m, false);
        break;
    }
    case dg::kDigestReq: {
        uint32_t seq = r.u32();
        if (!host && from == 0 && r.ok())
            on_digest_req(seq);
        break;
    }
    case dg::kDigest: {
        size_t bytes = r.left() + 1;
        dg::Digest d;
        if (host && d.read(r))
            on_digest(from, d, bytes);
        break;
    }
    case dg::kResult: {
        dg::ResultMsg m;
        if (!host && from == 0 && m.read(r))
            on_result(m);
        break;
    }
    default:
        break; // a newer kind: ignored
    }
}

void sync_session_start()
{
    sync_on_session_end(); // a clean state
    if (g_P.sess && g_P.sess->role() == net::Role::Host) {
        g_host_t0 = g_H->time_seconds();
        set_log_clock();
        SLOG("clock: session clock started (session time 0 = now)");
    }
}

std::string sync_status()
{
    char b[600];
    bool ok = false;
    double t = session_time(&ok);
    snprintf(b, sizeof b,
             "clock: %s session time %.3f (%s, %d samples, best round trip %.1f ms)\n"
             "sync-check: every %.0f s%s, checks %d ok %d differs %d mismatch %d; host build+compare avg %.3f ms max %.3f ms (%d); "
             "guest build avg %.3f ms max %.3f ms (%d); %llu bytes of digests; own_path_saved=%u guest_path_saved=%u sync_late=%u stands_skipped=%u terrain_warns=%u terrain_max_m=%.2f\n",
             ok ? "on," : "off,", t, g_P.sess && g_P.sess->role() == net::Role::Host ? "host" : "guest", (int)g_clock.samples(),
             g_clock.rtt() * 1000, g_sync_interval, g_force.empty() ? "" : (" (forced: " + g_force + ")").c_str(), g_c.sync_checks,
             g_c.sync_ok, g_c.sync_differs, g_c.sync_mismatch, g_c.sync_ms_n ? g_c.sync_ms_sum / g_c.sync_ms_n : 0.0, g_c.sync_ms_max,
             g_c.sync_ms_n, g_c.sync_guest_ms_n ? g_c.sync_guest_ms_sum / g_c.sync_guest_ms_n : 0.0, g_c.sync_guest_ms_max,
             g_c.sync_guest_ms_n, (unsigned long long)g_c.sync_bytes, g_own_path_saved, g_guest_path_saved, g_sync_late,
             g_sync_stands, g_terrain_warns, g_terrain_max_m);
    return b;
}

// coop.diag sync now | on | off | <seconds> | force <shift|drop|ghost|dna|off>
std::string sync_command(const std::vector<std::string>& a)
{
    if (a.size() >= 2 && a[1] == "now") {
        for (auto& [id, g] : g_guests)
            if (!g.waiting) {
                g.next = 0;
                g.recheck = false;
            }
        return "sync-check: asking now (host)\n";
    }
    if (a.size() >= 2 && a[1] == "off")
        g_sync_interval = 0;
    else if (a.size() >= 2 && a[1] == "on")
        g_sync_interval = 30;
    else if (a.size() >= 3 && a[1] == "force")
        g_force = a[2] == "off" ? "" : a[2];
    else if (a.size() >= 2 && atof(a[1].c_str()) > 0)
        g_sync_interval = std::max(1.0, atof(a[1].c_str()));
    return sync_status();
}

void sync_set_interval(double s) { g_sync_interval = s; }

} // namespace support
