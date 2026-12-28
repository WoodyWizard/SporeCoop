// The state the files of the coop core share (B2 of 0.7.15, docs/audit-0.7.15/core.md CORE-2): coop.cpp (the module
// entry, the frame, the world-share glue), coop_cmds.cpp (the console commands), dna.cpp (DNA routing), vote.cpp (the
// evolution vote and the own editor), puppets.cpp (the partners' puppets, the recorders) and session_glue.cpp (the
// session callbacks and the session end) were one file. Its anonymous namespace is the named namespace coop_core
// now, with a using-directive like the one an anonymous namespace has, so the code reads as before; what more than
// one of these files uses is declared here, everything else stays file-static. Only these files include this header (and civ_arrival.cpp, WP-X1 of
// 0.7.16: the Tribe -> Civ arrival's own editors, next to vote.cpp's own editor).
// The moves are proved by tools/refactor_dump.py (docs/10-dev-pipeline.md#pipeline-refactor-proof).
#pragma once

#include "diag_perf.h"

namespace coop_core {

// Stage E2: single source of truth for on_frame's 9-phase composition and diag_perf phase buckets.
// Used directly by coop.cpp::on_frame and exercised natively in tests/core_tests.cpp via
// COOP_FRAME_ORDER_PORTABLE_ONLY.
template <typename Hooks>
inline void run_frame_phases(Hooks& h, double now)
{
    struct Scope {
        Hooks& hooks;
        diag_perf::Phase phase;
        Scope(Hooks& hk, diag_perf::Phase p) : hooks(hk), phase(p) { hooks.enter_phase(phase); }
        ~Scope() { hooks.leave_phase(phase); }
    };
    h.begin_frame();
    {
        Scope sc(h, diag_perf::Phase::World);
        h.frame_observe(now);
    }
    {
        Scope sc(h, diag_perf::Phase::Networking);
        h.frame_receive(now);
    }
    {
        Scope sc(h, diag_perf::Phase::UI);
        h.frame_votes_and_ui(now);
    }
    {
        Scope sc(h, diag_perf::Phase::World);
        h.frame_world_ticks(now);
    }
    {
        Scope sc(h, diag_perf::Phase::Networking);
        h.frame_send_totals(now);
    }
    {
        Scope sc(h, diag_perf::Phase::World);
        h.frame_local_update(now);
        h.frame_stage_ticks(now);
    }
    {
        Scope sc(h, diag_perf::Phase::Networking);
        h.frame_send_state(now);
    }
    {
        Scope sc(h, diag_perf::Phase::World);
        h.frame_drive(now);
    }
    h.commit_frame();
}

} // namespace coop_core

#ifndef COOP_FRAME_ORDER_PORTABLE_ONLY

#include <winsock2.h>
#include "lifecycle.h"
#include "chat_state.h"
#include "lobby_state.h"
#include "call_guard.h"
#include "player_life.h"
#include <ws2tcpip.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>
#include <mutex>
#include <cstddef>
#include <array>
#include <atomic>
#include <cmath>
#include <thread>
#include <csignal>
#include <cstdio>
#include <deque>
#include <map>
#include <string>

#include "adapters.h"
#include "adventure.h"
#include "adv_editor.h"
#include "coop_ui.h"
#include "driver.h"
#include "game.h"
#include "modes.h"
#include "stage_epoch.h"
#include "mouse.h"
#include "shared.h"
#include "sui.h"
#include "teamplay.h"
#include "tribe.h"
#include "drama.h"
#include "cellsync.h"
#include "audio.h"
#include "census.h"
#include "civ.h"
#include "autoupdate.h"
#include "gamefixes.h"
#include "spacecoop.h"
#include "squadron.h"
#include "npc.h"
#include "creature_hp.h"
#include "player_rules.h"
#include "mirror_fx.h"
#include "effects.h"
#include "nest.h"
#include "fields.h"
#include "wsync.h"
#include "worldobj.h"
#include "realign.h"
#include "parts.h"
#include "rejoin.h"
#include "savestrip.h"
#include "cell_logic.h"
#include "busy.h"
#include "social.h"
#include "world.h"
#include "find.h"
#include "net/discovery.h"
#include "net/fixes.h"
#include "net/give_target.h"
#include "net/interp.h"
#include "net/lobby.h"
#include "net/session.h"
#include "net/utf8.h"
#include "creations.h"
#include "notify.h"
#include "hud_portrait.h"
#include "notify_text.h"
#include "syncdbg.h"
#include "sporekit.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include <shlobj.h>
#include "share_wait.h"
#include "dna_route.h"
#include "dna_ledger.h"
#include "dna_pace.h"
#include "dna_own.h"
#include "settings.h"
#include "sreport.h"
#include "space_ext.h"
#include "host_world.h"
#include "own_world.h"
#include "diag_coop.h"
#include "trace.h"
#include "view_centres.h"

extern const SkHost* H; // coop.cpp
extern SkMod* M;

#define LOG(...) H->log(M, SK_INFO, __VA_ARGS__)
#define SAY(...) H->out_printf(out, __VA_ARGS__)

namespace coop_core {

// ---- types and constants (moved from coop.cpp) ----
enum class EditKind { Own, Edit, Evolve };
constexpr uint32_t kTagMating = 0x12191CAu, kTagStageEnd = 0x64AA168u, kEditorLandfall = 0xFD4902BDu;
// BUG-0720 tests (coop.editreq): a request captured at Submit instead of being submitted
struct ReqImage {
    bool have = false;
    uint8_t bytes[0x9C] = {};
    std::vector<uint32_t> vec70; // the +0x70 vector's contents
};
typedef bool(SK_THISCALL* CreatureGameMsg_t)(void*, uint32_t, void*);
struct Remote {
    uint8_t id = 0;
    std::string name;
    net::SnapshotBuffer buf;
    void* puppet = nullptr;
    drive::State drv;
    const modes::Adapter* puppet_adapter = nullptr; // adapter that created `puppet`
    uint32_t puppet_serial = 0; // BUG-1831: Creature/Adventure identity belongs to this remote, not its address
    uint32_t puppet_world = 0; // the place `puppet` was made in
    bool echo = false; // local loopback test remote
    bool silent_said = false; // BUG-0513: "is not responding" was told
    uint64_t world_sent = 0; // host: (mode << 32 | save crc) last sent to this guest
    double other_mode_since = -1; // host: since when the guest plays another mode
    bool joined_phase = false; // host: the guest played the host's mode after the last world send
    // host, BUG-1435: the guest has yet to load the world sent last (world::share_serial changed): its pass through the
    // galaxy menu for that load is no "left to the menu", and its frames in the old copy before it are no "joined the
    // phase". load_acked: when the share was no longer in flight (0: still is); load_left: when the guest left the
    // host's mode after that (0: not yet); load_played: it played the host's mode since the share
    uint32_t load_serial = 0;
    bool load_wait = false, load_played = false;
    double load_acked = 0, load_left = 0;
    bool needs_world = false;  // host: joined while the host was not playing; send the world later
    double cine_wait_since = 0; // host: since when this guest's share waits for a cinematic (BUG-0232)
    // host, BUG-0508: after the host's editor this guest was in the same world and
    // stage, so it may take the new body without the whole world; evo_check_until: until then its avatar
    // must have left the host's pre-editor species (Creature), or it gets the world after all
    bool evo_inplace = false;
    double evo_check_until = 0;
    // host, BUG-0231: a failed share is retried; dropped with the entry at the
    // session end (g_remotes.clear())
    uint32_t join_serial = 0; // this guest's join (the share's tag: an id reused by a newcomer is not it)
    bool share_at_join = false; // the last share was the join's (a retry waits for needs_world)
    int share_tries = 0;        // retries in this phase (share_try_key)
    uint64_t share_try_key = 0;
    double retry_at = 0;        // no share for this guest before
    // the invariant monitor (docs/06-testing.md#testing-monitor): the puppet read back from the game at
    // the start of the mod's frame (before any driving: where the game drew it) on a frame that writes
    // the trace lines; drawn_at = that frame's time, -1: not read
    net::PlayerState drawn_st;
    double drawn_at = -1;
    // coop.track (BUG-0414): the partner's animations played on its puppet (MSG_ANIM), the last one's id
    uint32_t anims = 0, anim_last = 0;
    // BUG-0923 (notify.appeared_once): the shown puppet was taken away to be built again with the partner's new
    // look (creations' appearance_changed): the puppet made next is the same appearance, not told again
    bool relook = false;
};
static constexpr double kSoloAwait = 5.0;
constexpr double kOfferSeconds = 90.0;
constexpr uint8_t kVoteOffer = 1;       // MSG_VOTE flags: an evolve offer, not a vote (sent with active = 0: older guests ignore it)
constexpr uint8_t kVoteAction = 2;      // GD-66 (BUG-1817): action vote (stage switch / superweapon)
constexpr uint8_t kVoteResetReady = 8;  // BUG-1960: the next stage mode changed during this vote
constexpr uint8_t kVoteSuperweapon = 4; // GD-15 (BUG-1817): fail-closed Civ superweapon vote (veto or timeout cancels)
using LocalAddr = adapters::Addr;
enum class EndPath { Leave, Unload, Restart, Disconnect };
// ---- evolution vote: the host's editor request (next stage or evolution inside a stage) waits
// until every player is ready (or 60 s / "Start now"), then the game goes on ----
struct Vote {
    bool active = false;
    void* request = nullptr; // Editors::EditorRequest*, one reference held
    double t0 = 0;
    std::string text;
    int left = 0;
    uint32_t editor = 0; // the editor the host opens (EditorRequest+0xC); guests open the same for their own creature
    uint32_t mode = 0;   // host: the stage and world the vote belongs to (BUG-0043)
    uint32_t world = 0;
    bool arrival = false; // host (BUG-0315): the first Creature editor after a passed switch vote: a guest that arrived is ready
    bool sync_initial_ready = false; // guest: take the host's opening Ready flag until the first local response
    uint8_t guest_requester = 0; // BUG-1961: only guest superweapon requests are tied to a remote wallet
    uint32_t requester_join = 0;
    uint32_t round = 0; // BUG-1975: host-assigned, stable across timer updates. Zero is idle or a legacy host.
};

// ---- Cohesive domain state structs (BUG-1997): replace scattered extern g_* declarations ----
struct WorldState {
    bool host_away = false;
    double host_away_since = -1.0;
    uint32_t host_away_count = 0;
    uint32_t away_kept_in_editor = 0; // BUG-1422 (tests)
    uint32_t host_save = 0;
    uint32_t host_save_heard = 0;
    uint32_t stage_world = 0;
    uint32_t world_announced = 0;
    uint32_t solo_mode = 0;
    float solo_dna = 0.0f;
    uint32_t solo_dropped = 0;
    uint32_t place_dropped = 0;
    uint32_t owed_dropped = 0;
    uint32_t vote_elsewhere = 0;
};

struct DiagnosticsState {
    bool overlay = true;
    bool anim_log = false;
    bool tag_self = false;
    bool away_test = false;
    float dbg_sc[3] = {};
    bool echo = false;
    float echo_offset = 6.0f;
    double echo_delay = 0.0;
    std::deque<std::pair<double, net::PlayerState>> echo_q;
    uint32_t tags_drawn = 0;
    uint32_t menu_hidden = 0;
    uint32_t cine_hidden = 0;
    std::array<int, 4> status_block{};
    int status_drawn_right = 0;
};

struct TransferState {
    double share_due_at = 0.0;
    uint32_t share_retries = 0;
    unsigned load_waits = 0;
    unsigned load_wait_timeouts = 0;
    uint32_t space_load_shares = 0;
    bool evo_key_done = false;
    double evo_key_until = 0.0;
    uint32_t evo_keys_set = 0;
    unsigned evo_fallback = 0;
    unsigned evo_inplace = 0;
    unsigned evo_saves = 0;
};

struct VoteStats {
    unsigned evo_flags_cleared = 0;
    unsigned offers_expired = 0;
    unsigned offers_got = 0;
    unsigned offers_sent = 0;
    unsigned offers_taken = 0;
    unsigned own_editor_items_set = 0;
    unsigned own_editor_waits = 0;
    unsigned own_keep_ctor = 0;
    unsigned part_list_waivers = 0;
    unsigned outfit_part_waivers = 0;
    unsigned quits_delayed = 0;
    unsigned req_own_busy = 0;
    unsigned select_guards = 0;
    unsigned stage_end_flags_cleared = 0;
    unsigned stage_end_guest_refused = 0;
    unsigned stage_end_votes = 0;
    unsigned stage_msg_guards = 0;
    unsigned stage_msg_other = 0;
    unsigned submit_cines_ended = 0;
    unsigned submits_after_cine = 0;
    unsigned submits_held = 0;
    unsigned submits_own_pause = 0;
    unsigned submits_repeated = 0;
    unsigned switch_arrivals = 0;
    unsigned switch_guest_held = 0;
    unsigned switch_held = 0;
    unsigned switch_votes = 0;
    unsigned vote_actions_run = 0;
    unsigned vote_actions_waited = 0;
    unsigned vote_rejected = 0;
    unsigned votes_dropped = 0;
};

struct PuppetStats {
    uint32_t anims_dropped = 0;
    uint32_t anims_not_creature = 0;
    uint32_t anims_played = 0;
    uint32_t anims_rx = 0;
    uint32_t anims_unlisted = 0;
    uint32_t appeared_quiet = 0;
    uint32_t appeared_told = 0;
    uint32_t despawns_dropped = 0;
    uint32_t despawns_unlisted = 0;
    uint32_t local_refused = 0;
    uint32_t pass_hover_skipped = 0;
    uint32_t social_hover_skipped = 0;
    uint32_t pass_pairs = 0;
    uint32_t pass_phantom_own = 0;
    uint32_t pass_phantom_pairs = 0;
    uint32_t pass_phantom_partner = 0;
    uint32_t pass_seen_own = 0;
    uint32_t puppet_refused = 0;
    uint32_t strays_removed = 0;
    uint32_t own_bhv_anims = 0;
    uint32_t bhv_anims_played = 0;
};

// ---- defined in coop.cpp ----
std::string world_id_status(); // C2 (BUG-1141): coop.lifecycle world
char host_out_of_stage(); // 'm' menu, 'e' editor, 'l' load, 0: the host plays our stage (or unknown)
extern LobbyState g_lobby;
extern WorldState g_wstate;
extern DiagnosticsState g_diag_ui;
extern float g_dna_pending;
extern int g_lan_fake_n;
extern net::Discovery g_disc;
extern net::Session g_sess;
extern ChatState g_chat;
extern std::map<uint8_t, Remote> g_remotes;
extern std::string g_name;
extern uint32_t g_dna_owed_world;
extern uint32_t g_dna_spend_owed_world; // BUG-1506
extern uint32_t g_lan_fake_until;
bool disc_is_on();
void host_away_session_end();
bool share_world_enabled();
double last_state_send_time();
bool give_pick_fix_enabled();
void set_give_pick_fix(bool on);
bool gopos_ground_fix_enabled();
bool world_gate_elsewhere();
bool menu_is_up();
bool text_is_up();
uint32_t spend_owed_dropped_count();
void keepalive_use_old_for_test();
bool keepalive_is_pointer();
bool adventure_sky_own(uint32_t mode);
bool gate_drops(uint8_t type);
bool guest_elsewhere();
bool guest_space_other();
bool host_elsewhere(bool unknown = false);
bool host_here();
bool stage_mode(uint32_t m);
float gopos_onto_surface(net::Vec3& p);
host_world::HostWorld host_world_now();
int give_selected_to(uint8_t to);
std::string join_apart_status();
std::string targets(int all);
std::vector<LocalAddr> local_addresses();
uint32_t build_id();
uint32_t host_save_known();
uint8_t give_target();
void add_mark(uint8_t from, const net::Vec3& p, uint32_t mode);
void chat_log(const std::string& s, uint32_t argb = 0, uint8_t sender = 0xFF,
              MessageType type = MessageType::System);
void feed(const std::string& s);
void feed_kind(const std::string& s, const char* kind);
void give_target_cycle();
void keepalive_start();
void keepalive_stop();
void notice(const std::string& text, int from = -1);

// ---- defined in host_busy.cpp (C3, BUG-1142) ----
void host_busy_tick(double now);
// BUG-1305 (guest_mating.cpp): a guest's mating with a host copy as the mate ends in its editor
void guest_mating_tick(double now);
std::string guest_mating_status();
void host_busy_pause_menu(bool shown);
void host_busy_join(uint8_t id);
void host_busy_message(uint8_t from, net::Reader& r);
std::string host_busy_status();
void host_busy_long_wait(const char* what); // BUG-1419, host: an editor is asked for: the guests wait longer
void host_busy_guest_editor_wait(bool on);  // BUG-1879, guest: pre-editor long-wait hint to host (MSG_HOST_BUSY)
bool host_busy_guest_long_waiting(uint8_t id); // BUG-1879, host: guest has an active pre-editor long-wait hint

// ---- defined in coop_cmds.cpp ----
void register_commands_cell();
void register_commands_civ();
void register_commands_core();
void register_commands_editor();
void register_commands_stages();
void register_commands_ui();

// ---- defined in dna.cpp ----
extern uint32_t g_own_totals_ignored, g_own_gains_kept, g_own_deeds_given; // BUG-1469 (coop.progress)
extern bool g_away_dna_fix;
extern bool g_dna_seen_ok;
extern bool g_solo_await_fix;
extern dna_ledger::Notices g_dna_notices;
extern dna_pace::Carry g_pace_carry;
extern double g_dna_at;
extern double g_solo_await_until;
extern float g_dna_owed;
extern float g_dna_seen;
extern float g_dna_sent;
extern float g_dna_spend;
extern float g_dna_spend_owed;
extern float g_paced_in;
extern float g_paced_out;
extern float g_solo_await;
extern int g_pace_heard;
extern std::vector<dna_ledger::Part> g_dna_out;
extern uint32_t g_dna_fwd;
extern uint32_t g_dna_noticed;
extern uint32_t g_dna_owed_paid;
extern uint32_t g_dna_own;
extern uint32_t g_dna_rx;
extern uint32_t g_dna_spends_got;
extern uint32_t g_dna_spends_sent;
void dna_owe_spendable(float amt, uint32_t world = 0);
extern uint32_t g_paced;
extern uint32_t g_solo_stale_totals;
bool on_dna(float& delta);
float dna_pace_gain(float amount);
int dna_pace_announce();
int dna_pace_meal(int amount);
int pace_div();
void dna_host_gain(const dna_ledger::Part& p, float before);
void dna_note(const dna_ledger::Part& p, uint8_t me);
void dna_notices_tick(double now);
void dna_pace_heard(int div);
void dna_spend_note(float d);
void dna_spend_resync();
void dna_spend_sample();
void dna_spend_tick(double now);
// GD-06 (BUG-1817): non-empty localized reason when live F9 Cell/Creature Sporepedia hot-swap is locked.
std::string creation_pick_locked_reason();
// GD-09 / GD-51 (BUG-1817): optional trailing flags byte on MSG_DNA_ADD (backwards-compatible with 4-byte peers).
constexpr uint8_t kDnaAddNormal = 0;
constexpr uint8_t kDnaAddSoloAway = 1; // Guest returning from Host-away: Host paces via dna_pace_gain and clamps <= 300
constexpr uint8_t kDnaAddRefund = 2;   // Guest own-editor part removal refund: spendable DNA only, no bar advance
// GD-58 (BUG-1817): remaining seconds on local Civ Governor role change cooldown (0 if ready).
int role_cooldown_left();
// WP-D (BUG-1291): own DNA per player (dna_own.h)
extern bool g_dna_bar_set_fix, g_bar_setback_fix;
extern std::map<uint8_t, float> g_dna_sent_to;
extern uint32_t g_own_totals, g_own_applied;
extern bool g_own_heard;
extern float g_own_bar_heard;
bool own_dna_on();
bool dna_peer_reads(uint8_t id, net::Family fam);
bool dna_own_wallet(uint8_t id, net::Family fam);
float dna_own_budget(uint8_t id);
void dna_own_spend(uint8_t id, float d);
float dna_total_for(uint8_t id, float host_total, dna_own::Tail& tail);
bool dna_own_expect(uint8_t id, float& v);                        // BUG-1310: the lab's gates
bool dna_own_expect_cell(uint8_t id, int host_spent, int& v);     // BUG-1310
std::string dna_own_field();                                      // BUG-1310: the host's trace line field
void own_dna_tick();
void own_dna_credit_now(); // BUG-1341: the totals phase credits this frame's party gain first
std::string own_dna_status();

// ---- defined in vote.cpp ----
uint8_t vote_next_stage(); // rivals::Stage (0..4, or 255 if current vote is not a stage transition)
unsigned own_end_held_count();           // BUG-1469 (tests): Cell stage-end clicks held for the partners' bars
void own_progress_resume(bool at_end); // BUG-1469 (vote.cpp): the host's kept click on History's check runs now
extern CreatureGameMsg_t o_CreatureGameMsg;
extern Vote g_vote;
extern void* g_creature_game;
void vote_install_hooks();
uint32_t handle_vote_message(net::Reader& r);
void vote_session_end();
void vote_core_state_end();
void vote_on_editor_enter();
void vote_on_editor_leave();
bool vote_consume_was_in_editor();
uint32_t vote_last_editor_req();
void vote_clear_last_editor_req();
uint32_t vote_last_stage();
void vote_set_last_stage(uint32_t to);
bool vote_offer_click_guard(double now);
void vote_reset_offer_received();
size_t vote_offer_received_held();
const VoteStats& vote_stats();
void set_own_keep_ctor(unsigned mask);
bool own_editor_active();
uint32_t own_editor_due();
bool own_editor_arriving();
unsigned own_editor_arrivals();
void set_own_editor_hold_until(double t);
void set_vote_noavatar_until(double t);
uint32_t offer_editor();
int offer_seconds_left(double now);
bool has_vote_action_due();
bool has_submit_later();
unsigned quit_switch_dropped();
void arm_cellswitch_after_quit();
void trigger_cell_to_creature();
void editreq_capture_start();
void editreq_capture_stop();
const ReqImage& editreq_captured();
bool editor_request_fix_enabled();
unsigned vote_in_editor_count(); // BUG-1239 (tests)
unsigned vote_stuck_kicks(); // BUG-1420 (tests)
unsigned vote_mates_held();      // BUG-1245 (tests)
unsigned arrival_not_waited();   // BUG-1245 (tests)
unsigned arrival_waited();       // BUG-1336 (tests)
unsigned cell_editor_now_count(); // BUG-1263 (tests)
unsigned refused_mates_count();   // BUG-1265 (tests)
unsigned switch_end_held_count(); // BUG-1269 (tests)
unsigned own_no_replace_count(); // BUG-1255 (tests)
ReqImage req_image(void* req);
bool design_stage(uint32_t m);
bool host_creature_mode();
bool evolve_own_text(uint32_t to); // BUG-1258: the host's evolution notice names its own creature (Creature, not one creature)
bool start_action_vote(const std::string& text, const std::string& done, std::function<void()> action,
                       uint8_t superweapon_requester = 0xFF);
bool can_start_vote_now();
void start_vote_now();
void broadcast_vote(bool reset_ready = false);
void vote_reject();
void handle_vote_reject(uint8_t from);
bool vote_is_action();
bool vote_is_superweapon();
bool tribe_civ_editor(uint32_t id);
std::string tribe_end_line(bool set, uint32_t archetype); // tests (BUG-1280): coop.vote tribeend
bool tribe_graduating();
const char* save_blocker();
int editor_pause_count();
int evo_flag_now();
int stage_end_flag_now(); // BUG-1569
unsigned game_busy();
bool editor_coming(double now); // C3 (BUG-1142)
void drop_vote(const char* why);
void evo_flag_tick(double now);
void finish_vote(const char* why);
void offer_take();
void offer_tick(double now);
void own_editor_tick(double now);
// ---- defined in civ_arrival.cpp (WP-X1, BUG-1276): a guest's own City Hall and vehicle editors at its Civ arrival ----
void civ_arrival_vote(uint32_t editor, uint32_t mode); // the host's vote ended on this guest (its editor, our stage)
void civ_arrival_tick(double now);
void civ_arrival_result(const void* data); // civ_editors.cpp: an editor's result message 0x30C11C7
void civ_arrival_init();
std::string civ_arrival_status();
// ---- BUG-1531 (in civ_arrival.cpp): a guest's own spaceship editor at the Civ -> Space vote ----
void civ_ship_editor_vote(uint32_t editor, uint32_t mode);
void civ_ship_editor_result(const void* data);
std::string civ_ship_editor_status();
void start_vote(void* req, const std::string& text);
void submit_tick(double now);
void vote_action_tick(double now);
void vote_tick(double now);
void* build_editor_request(EditKind kind, uint32_t editor_id, const game::Key& k);
void* collected_parts();

// ---- defined in puppets.cpp ----
extern bool g_lifecycle_fix;
extern const modes::Adapter* g_adapter;
extern uint32_t g_mode;
extern uint32_t g_world;
extern void* g_local;
void puppets_install_hooks();
void puppets_clear_test_holds();
bool frame_fix_enabled();
void set_frame_fix(bool on);
bool puppet_hold_enabled();
void set_puppet_hold(bool on);
void set_puppet_hide_until(double t);
uint32_t state_mode_override();
double state_mode_override_remaining(double now);
bool state_mode_override_active(double now);
void set_state_mode_override(uint32_t mode, double until);
void clear_state_mode_override();
void reset_trace_timers();
size_t stray_count();
const PuppetStats& puppet_stats();
std::string partner_pass_status();
bool creature_puppet(const modes::Adapter* a);
bool parts_census(int& unlocked, uint32_t& hash, int& unlockable, std::vector<std::pair<uint32_t, uint32_t>>* locked = nullptr);
bool same_place(const net::PlayerState& s);
const char* role_str();
int c_bodyrec(void*, int argc, const char* const* argv, SkOut* out);
int c_track(void*, int argc, const char* const* argv, SkOut* out);
net::PlayerState local_state();
std::vector<syncdbg::Entry> sync_all();
void bodyrec_tick(double now);
void despawn(Remote& r);
void drive_puppet(Remote& r, double now);
void forget_puppets();
void monitor_frame_start(double now);
void on_anim(void* creature, uint32_t anim, int block, bool disable_blend, bool to_target);
void on_own_behaviour_anim(void* creature, uint32_t anim, int a, int b); // BUG-1253
void on_remote_anim(const net::AnimEvent& ev);
void partner_pass_tick();
void remove_strays(double now);
void trace_tick(double now);
void track_tick(double now);
void* creature_puppet_live(uint8_t id);
void* local_now();
void* puppet_now(const Remote& r);

// ---- defined in session_glue.cpp ----
const TransferState& transfer_stats();
void set_share_due_at(double t);
bool evo_save_test_off();
void set_evo_save_test_off(bool on);
bool settings_in_enabled();
void set_settings_in(bool on);
void set_share_cine_fix(bool on);
int set_slow_dns_ms(int ms);
const std::string& space_save_key();
bool recent_servers_enabled();
uint8_t give_pick_get();
void give_pick_set(uint8_t id);
bool save_on_share_enabled();
void set_save_on_share(bool on);
bool role_fix_enabled();
void set_role_fix(bool on);
void copy_notice_tick(); // BUG-1434: a host playing from a co-op copy is told whose it is (session_glue.cpp)
bool do_host(uint16_t port, std::string& err);
bool do_join(const std::string& addr, std::string& err);
// BUG-0867: optional session password & recent servers list
void set_session_password(const std::string& pw);
bool has_session_password();
void recent_load();
void recent_record(const std::string& addr);
void recent_clear();
std::vector<std::string> recent_list();
const char* role_name(uint8_t r);
const char* share_wait_reason();
int share_all();
uint16_t default_port();
void do_leave();
void end_session(EndPath path, bool cell);
void evo_key_tick(double now);
void follow_phase(double now);
void lobby_tick(double now);
void on_mode_change(uint32_t from, uint32_t to);
void set_ready(bool on);
void set_role(uint8_t role);
void setup_callbacks();
void share_failed(uint8_t peer, uint32_t tag, bool planet_missing);
void share_wait_tick();

} // namespace coop_core
using namespace coop_core;

#endif // !COOP_FRAME_ORDER_PORTABLE_ONLY
