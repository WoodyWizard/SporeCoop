#include "social.h"
#include "call_guard.h"
#include "creature_rivals.h"
#include "own_progress.h"
#include "lifecycle.h"
#include "mouse.h"
#include "actor_scope.h"
#include "fixes.h"
#include "history.h"
#include "i18n.h"
#include "creations.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
#include <vector>

#include "game.h"
#include "host_busy.h"
#include "modes.h"
#include "own_world.h"
#include "player_life.h"
#include "revive.h"
#include "rivals.h"
#include "net/compat.h"
#include "net/validate.h"
#include "social_logic.h"
#include "wire/creature_social.h"
#include "npc.h"
#include "npc_proxy_rules.h"
#include "sporekit_game.hpp"
#include "modsdk_hooks.h"

using namespace skg;

namespace coop_core {
bool own_dna_on();
void dna_apply_own_wallet_gain(float raw, float bar_step);
void dna_defer_host_add_raw(float delta);
} // namespace coop_core

namespace social {

unsigned g_stage_msg_win = 0; // coop.cpp h_StageMsg: 0x60B4123 seen by the creature-stage handler (tests)

static const SkHost* H;
static SkMod* M;
static Ctx C;

static uintptr_t a_AbilityMode;
static uintptr_t a_RelMgrGet, a_RelGet, a_RelEvent, a_RelRecord, a_SocialMode, a_DnaWorth, a_PlayAbility,
    a_PlayReaction, a_BarPtr, a_StimClear, a_GoalFind, a_SpeciesMgrGet, a_SpeciesGetTuning, a_CanHunt;
typedef uint8_t(SK_THISCALL* CanHunt_t)(void*, void*);
static CanHunt_t o_CanHunt = nullptr;
static uint32_t g_can_hunt_suppressed = 0;

static constexpr uint32_t kSocialStimulus = 0x10000; // the avatar engages an NPC socially
static constexpr float kActRange = 12.f;             // m between the guest and the NPC for an action
static constexpr double kEngageTime = 60.0;          // an engagement without actions ends after this

// K_SOLO (BUG-1527, creature 1.3): {u8 n, n x {u8 event, u32 key[3], u16 count}} a guest's own species events of an away
// time; an older host ignores the kind (it is never sent to one)
// K_PACK / K_DISMISS (BUG-1256, creature 1.4): guest pack recruitment owners broadcast & guest dismiss request
// K_PRE_ENGAGE (BUG-1842): soft 4 s hold while guest walks up & greets (ignored cleanly by older hosts)
// K_CANCEL (BUG-1859): guest cancels an active engagement (combat stance, walk-away, KO, target switch, ground click)
enum Kind : uint8_t { K_ACT = 0, K_PROGRESS = 1, K_RESULT = 2, K_GOAL = 3, K_ENGAGE = 4, K_PROMPT = 5, K_SOLO = 6, K_PACK = 7, K_DISMISS = 8, K_INTERACT = 9, K_PRE_ENGAGE = 10, K_CANCEL = 11 };

bool g_guest_recruit_fix = true;
COOP_FIX("social.guest_recruit", "BUG-1256", g_guest_recruit_fix,
         "creature: guests can recruit allied or kin creatures into their own pack (follows the guest, respects brain limit, releases on leave)");
// BUG-1561: Creature stage guest befriending reliability (host holds engaged NPC still facing guest, always includes
// host's own species as allied in MSG_SPECIES for own-species guests, allows re-engage on repeat clicks, notifies guest
// on expired games, and uses guest's own ability kind/points plus pack bonus rather than fallback puppet stats).
static bool g_guest_befriend_fix = true;
COOP_FIX("social.guest_befriend", "BUG-1561", g_guest_befriend_fix,
         "creature: guest befriending holds the engaged NPC in range, keeps host species allied for own-species guests, allows re-engage, and uses guest ability points + pack bonus");
// BUG-1624: Guest Creature-stage befriending reliability & visual sync (Discord report hyhy7853 on v0.8.3):
// 1. SocialMeter_AddSegment multiplies frac by the FULL arc span, so each side (bar 0 and bar 1) takes delta * 0.5f.
// 2. Suppress host MSG_NPC_ANIM relays on the guest's engaged social proxy so host BT idles / duplicate BUG-0464
//    relays do not overwrite or double-trigger the K_PROMPT animation.
// 3. Play prompt via PlayAbility (for full VFX/sound) with CreaturePlayAnim fallback, name the prompt ability in the
//    toast, tighten greet/next prompt pauses (1.0 s / 0.9 s), and only call game::stop() when the NPC actually moves.
static bool g_social_sync_fix = true;
COOP_FIX("social.guest_sync_polish", "BUG-1624", g_social_sync_fix,
         "creature: halve guest social arc per-bar delta, isolate engaged proxy from host BT anims, play prompt ability VFX/sound, and tighten prompt pacing");
static bool g_verify_impress_progress_fix = true;
COOP_FIX("social.verify_impress_progress", "BUG-2251", g_verify_impress_progress_fix,
         "creature: verify ApplyEvent(3) progressed species relation before crediting impress and guard rel == 2 (hostile) consistently");
static uint32_t g_reengages = 0, g_npc_holds = 0, g_guest_pts_used = 0, g_host_sp_added = 0, g_expired_told = 0;
static double g_engage_sent_at = -100;
static bool (*g_tribe_bar_use)(int) = nullptr;
void set_tribe_bar_use(bool (*fn)(int)) { g_tribe_bar_use = fn; }

static std::map<uint8_t, int> g_guest_pack_cap; // host: each guest's last reported max pack size (0..3)
static uint32_t g_recruited = 0;
static double g_pack_sent_at = 0;

// BUG-0525: the NPC's prompts of a guest's social game (docs/re/creature.md#creature-social-prompts). The native
// session (SocialPropose 0xDA4360, its tick 0xDA4950) has the NPC perform the abilities of a prompt list (npc
// +0x1020, random from its species profile +0x7A4, one per round) and counts the player's answer to each prompt
// (stimulus 0x10000000 kind 1 from the answer node 0xD9C100, checked in 0xD9B070): its ability's +0x10 equal to
// the prompt's gives the ability's points (+0x3C), another 0.1 of them (0x1582F1C); the meter is full at the sum
// of the prompts' points, a prompt waits 10 s (0x1582F20) after the NPC's performance, at the end of the list an
// unfilled meter is a failure (animation 0x53685D8F). A guest's game with a mirror had no session anywhere: the
// host counted any social ability as a round. Now the host runs that list for the guest's game: it picks the
// prompts when the guest engages its NPC (K_ENGAGE), plays each prompt on its NPC (relayed by BUG-0464) and sends
// it (K_PROMPT: the guest plays it on its mirror), and counts only an answer to an open prompt, by its points.
static constexpr double kPromptGreet = 2.0;   // s from the engagement to the first prompt (the NPC's greeting)
static constexpr double kPromptWait = 13.0;   // s a prompt stays open: its performance (~3 s) + 10 s (0x1582F20)
static constexpr double kPromptNext = 1.5;    // s from an answer to the next prompt
static constexpr uint32_t kFailAnim = 0x53685D8Fu; // the NPC's animation of a failed social game (0xDA4C7A)
static uint32_t g_prompts_sent = 0, g_prompts_in = 0, g_answers = 0, g_answers_wrong = 0, g_answers_early = 0,
                g_prompt_fails = 0;
static uint32_t g_prompt_anim = 0;  // guest: the animation of the last prompt it got
static uint32_t g_prompt_type = 0, g_prompt_kind = 0; // guest: its ability type (+8) and social kind (+0x10; tests)
static int g_prompt_npc = -1;       // guest: the proxy it was for
static double g_prompt_at = -100;   // guest: when

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }

// ------------------------------------------------------------------ species relationship table
// SpeciesRec is declared in social.h (WP-R3 BUG-1547)

static void* rel_mgr() { return a_RelMgrGet ? cdecl_call<void*>(a_RelMgrGet) : nullptr; }

// the table: hash map at manager +0x20 (buckets +4, count +8); node {ResourceKey, record {relation,
// ?, impressed, killed, -1}, ..., next at +0x20} (docs/re/creature.md 8)
static std::vector<SpeciesRec> read_table()
{
    std::vector<SpeciesRec> v;
    void* mgr = rel_mgr();
    if (!mgr)
        return v;
    uint8_t* map = (uint8_t*)mgr + 0x20;
    void** buckets = field<void**>(map, 4);
    uint32_t n = field<uint32_t>(map, 8);
    for (uint32_t i = 0; buckets && i < n && i < 4096; i++)
        for (uint32_t* nd = (uint32_t*)buckets[i]; nd && v.size() < social_logic::kSpeciesNativeMax;
             nd = (uint32_t*)nd[8])
            v.push_back({{nd[0], nd[1], nd[2]}, (int32_t)nd[3], nd[4], nd[5], nd[6]});
    std::sort(v.begin(), v.end(), [](const SpeciesRec& a, const SpeciesRec& b) {
        return memcmp(a.key, b.key, sizeof a.key) < 0;
    });
    return v;
}

static std::vector<SpeciesRec> g_sent;   // host: the table last sent
static double g_table_sent = 0;
static std::vector<SpeciesRec> g_host_table; // guest: the host's table
static bool g_have_table = false;
static uint32_t g_table_rx = 0, g_table_fixed = 0, g_table_tx = 0;
static uint32_t g_table_rejected = 0, g_table_legacy_refused = 0;
static social_logic::SpeciesPeerCaps g_species_caps; // host: advertised MSG_SPECIES row cap per guest slot (BUG-2202)
static bool g_species_cap_sent = false;              // guest: sent kSocialKindCaps in this session (BUG-2202)
// BUG-0420: the host's species table was written into a guest's own world every 0.5 s once the guest played another
// world of the host's stage (only new tables were gated): its own relations were reset to the host's. Off: as 0.7.10.
static bool g_world_fix = true;
COOP_FIX("social.world_gate", "BUG-0420", g_world_fix, "creature: a guest in another world keeps its own species relations");
static uint32_t g_table_forgot = 0;
static double g_table_rx_at = 0; // BUG-0699 diagnostics: when the host's last table came

// BUG-1527 / BUG-2196: a guest's own species events while the host is away (social_logic.h). `coop.fix social.solo_table off`:
// the host's last table written over them every 0.5 s, nothing sent (0.7.16.1)
static bool g_solo_fix = true;
COOP_FIX("social.solo_table", "BUG-1527", g_solo_fix, "creature: a guest's kills and impressions while the host is away count on its card and reach the host's game when it is back");
static social_logic::GuestSoloHandoff g_solo_handoff; // guest: staged + inflight until host acceptance
static uint32_t g_solo_kept = 0, g_solo_sent = 0, g_solo_old_host = 0; // guest
static uint32_t g_solo_applied = 0, g_solo_refused = 0;                 // host
// BUG-2016 / BUG-2196: host tracks per-guest away-return windows and deduplicates (player, species, event) per away return.
static social_logic::HostSoloWindows g_solo_windows;
static std::set<std::tuple<uint8_t, uint32_t, uint8_t>> g_solo_dedup;
// CC-04 / BUG-2185: defer K_SOLO ApplyEvent / fallback and own_progress goal DNA writes out of Present(),
// binding each queued solo entry to the sender's slot incarnation so slot reuse never credits a newcomer.
struct PendingOwnGoalDna {
    float dna = 0.f;
    uint32_t world = 0;
    uint32_t gen = 0;
};
static social_logic::SlotTable g_slots;
static social_logic::SoloPendingQueue g_solo_pending;
static std::vector<PendingOwnGoalDna> g_pending_own_goal_dna;
static bool g_pending_own_goal_queued = false;
static uint32_t g_social_defer_gen = 1;
// (the events of one world and session only)
LIFECYCLE_STATE(
    "social.solo", lifecycle::kSession | lifecycle::kWorld, &g_solo_fix,
    [] {
        g_solo_handoff.reset_world();
        g_solo_windows.reset();
        g_solo_dedup.clear();
        g_solo_pending.reset();
        g_pending_own_goal_dna.clear();
        g_pending_own_goal_queued = false;
        g_social_defer_gen++;
    },
    []() -> size_t {
        return g_solo_handoff.staged.v.size() + g_solo_handoff.inflight.size() + g_solo_dedup.size() +
               g_solo_pending.entries.size() + g_pending_own_goal_dna.size();
    });
static bool host_away() { return C.host_away && C.host_away(); }
static void send_solo(double now);
static bool enforce_ok(double now)
{
    return !g_solo_handoff.hold_table(g_solo_fix, is_guest() && host_away(), now, g_table_rx_at);
}

// BUG-0699: the host looked at its species table once a second: a kill, an impression or an alliance reached the
// guests 1-1.5 s later (the detector's species_relation / species_killed rows, found again 1.5 s after its first look).
// On: every 0.25 s (the table is sent only when it changed). Off: once a second (0.7.10).
static bool g_table_fast_fix = true;
COOP_FIX("social.table_fast", "BUG-0699", g_table_fast_fix,
         "creature: a change of the species relations (a kill, an alliance) reaches the guests within a third of a second");
static void send_table(const std::vector<SpeciesRec>& t, int to)
{
    if (!C.sess || t.size() > social_logic::kSpeciesSnapshotMax)
        return;
    if (to >= 0) {
        const uint8_t pid = static_cast<uint8_t>(to);
        if (!g_species_caps.can_send(pid, t.size())) {
            g_table_legacy_refused++;
            if (H && M)
                H->log(M, SK_WARN,
                       "social: skipped %zu-row MSG_SPECIES for legacy peer %u (limit=%zu, BUG-2202)",
                       t.size(), (unsigned)pid, g_species_caps.limit_for(pid));
            return;
        }
        net::Writer w;
        if (!social_logic::write_species_table(w, t, g_species_caps.limit_for(pid)))
            return;
        C.sess->send_reliable_to(pid, net::MSG_SPECIES, w);
        g_table_tx++;
        return;
    }
    net::Writer w;
    if (!social_logic::write_species_table(w, t, social_logic::kSpeciesSnapshotMax))
        return;
    if (t.size() <= social_logic::kSpeciesLegacyMax) {
        C.sess->broadcast_reliable(net::MSG_SPECIES, w);
        g_table_tx++;
        return;
    }
    // BUG-2202: send full 513-row snapshot only to capable readers; never silently truncate onto legacy 512-row peers.
    bool sent_any = false;
    for (const auto& p : C.sess->players()) {
        if (p.id == 0)
            continue;
        if (g_species_caps.can_send(p.id, t.size())) {
            C.sess->send_reliable_to(p.id, net::MSG_SPECIES, w);
            sent_any = true;
        } else {
            g_table_legacy_refused++;
            if (H && M)
                H->log(M, SK_WARN,
                       "social: skipped %zu-row MSG_SPECIES for legacy peer %u (limit=%zu, BUG-2202)",
                       t.size(), (unsigned)p.id, g_species_caps.limit_for(p.id));
        }
    }
    if (sent_any)
        g_table_tx++;
}

// guest: the host's values win. The guest's own game changes the table too (its NPCs are removed
// and come back as mirrors; a removed nest made "The Kook species is extinct!" on the guest's goal
// card, play_creature.py 2026-10-23)
// the goal cards of a species ("Impress 3 Kook to ally") are game objects (noun 0x1406A572) that
// re-read the table only when a relationship message reaches them: a written table needs a nudge
static constexpr uint32_t kSpeciesGoalNoun = 0x1406A572;
static uintptr_t a_GoalUI, a_GoalRefresh;
static uint32_t g_cards_refreshed = 0;
static void refresh_cards(void*) // outside the frame: card texts are UI
{
    if (!game::in_creature_stage())
        return;
    if (a_GoalRefresh)
        game::for_each_object(
            [](void* o, uint32_t noun, void*) {
                if (noun == kSpeciesGoalNoun && game::object_alive(o)) {
                    thiscall<void>(a_GoalRefresh, o);
                    g_cards_refreshed++;
                }
                return true;
            },
            nullptr);
    if (a_GoalUI)
        if (void* ui = cdecl_call<void*>(a_GoalUI))
            vcall<void>(ui, 0x28 / 4, 0);
}

// ---------------------------------------------------------------- BUG-0561
// The Creature minimap shows a nest as allied (the green face, icon flag 0x200000 in 0xD425A0, picture 0xB3B6763E in
// 0xE10560) only when the nest's herd has mbBestFriends (+0x191) set or is the world's player species; it never
// reads the relationship table. The game sets +0x191 on every herd of a species in ApplyEvent 0xBA4A00 when the
// relation changes (0xBA4840 -> cHerd_SetBestFriends 0xC6A210(new == 6)). A guest gets the host's table written
// into its own (enforce_table), no ApplyEvent runs in its game: its herds of an allied species kept +0x191 = 0 and
// the minimap the grey "discovered" mark. Now the guest's herds follow the table: +0x191 = (relation == 6).

static void herds_follow_table()
{
    uintptr_t set = H->sym("SporeCoop::cHerd_SetBestFriends");
    if (!set || !g_have_table || !is_guest() || !game::in_creature_stage())
        return;
    struct Q {
        std::vector<std::pair<void*, bool>> sp; // species profile, allied
        uintptr_t set;
    } q{{}, set};
    for (auto& r : g_host_table)
        if (void* sp = game::species_by_key({r.key[0], r.key[1], r.key[2]}))
            q.sp.push_back({sp, r.relation == 6});
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            if (noun != game::kHerdNoun || !skg::readable(o, 0x194))
                return true;
            auto* q = (Q*)u;
            void* sp = game::herd_species(o);
            for (auto& [s, allied] : q->sp)
                if (s == sp) {
                    if ((field<uint8_t>(o, 0x191) != 0) != allied)
                        thiscall<void>(q->set, o, (int)allied);
                    break;
                }
            return true;
        },
        &q);
}

static void enforce_table()
{
    if (!g_have_table || !a_RelRecord)
        return;
    void* mgr = rel_mgr();
    if (!mgr)
        return;
    bool changed = false;
    for (auto& r : g_host_table) {
        ResourceKey k{r.key[0], r.key[1], r.key[2]};
        uint32_t* rec = thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, &k);
        if (!rec)
            continue;
        if ((int32_t)rec[0] != r.relation || rec[1] != r.x || rec[2] != r.impressed || rec[3] != r.killed) {
            if (g_table_fixed < 400) // BUG-0699 diagnostics: when a guest's record took the host's values
                H->log(M, SK_INFO, "social: species %08X: relation %d -> %d, impressed %u -> %u, killed %u -> %u from the "
                       "host's table (%.1f s old)", r.key[0], (int32_t)rec[0], r.relation, rec[2], r.impressed, rec[3],
                       r.killed, H->time_seconds() - g_table_rx_at);
            rec[0] = (uint32_t)r.relation;
            rec[1] = r.x;
            rec[2] = r.impressed;
            rec[3] = r.killed;
            g_table_fixed++;
            changed = true;
        }
    }
    // a record the host does not have (made by the guest's own game: seen with relation 3 after a
    // 10-minute session) goes back to "not set" (relation 0 = the archetype's default)
    for (auto& r : read_table()) {
        if (!r.relation && !r.x && !r.impressed && !r.killed)
            continue;
        if (creature_rivals::active() && creature_rivals::is_player_home_species(r.key[0]))
            continue; // BUG-1625: rival home-species relations are owned by creature_rivals::sync_rival_hostility
        bool host_has = false;
        for (auto& h : g_host_table)
            host_has |= !memcmp(h.key, r.key, sizeof r.key);
        if (host_has)
            continue;
        ResourceKey k{r.key[0], r.key[1], r.key[2]};
        if (uint32_t* rec = thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, &k)) {
            rec[0] = rec[1] = rec[2] = rec[3] = 0;
            g_table_fixed++;
            changed = true;
        }
    }
    if (changed)
        H->run_outside_frame(refresh_cards, nullptr);
}

std::vector<SpeciesRec> read_native_table() { return read_table(); }

void apply_external_table(const std::vector<SpeciesRec>& t)
{
    std::vector<SpeciesRec> expanded;
    expanded.reserve(t.size());
    for (auto s : t) {
        expanded.push_back(s);
        creations::Key lk = creations::local_species({s.key[0], s.key[1], s.key[2]});
        if (lk.instance != s.key[0]) {
            s.key[0] = lk.instance;
            expanded.push_back(s);
        }
    }
    bool news = !g_have_table || !(expanded == g_host_table);
    g_host_table = std::move(expanded);
    g_have_table = true;
    g_table_rx++;
    g_table_rx_at = H ? H->time_seconds() : 0.0;
    if (game::in_creature_stage() && game::avatar()) {
        enforce_table();
        herds_follow_table();
        if (news && H)
            H->run_outside_frame(refresh_cards, nullptr);
    }
}

void write_native_record(const uint32_t key[3], int32_t relation, uint32_t x, uint32_t impressed, uint32_t killed)
{
    void* mgr = rel_mgr();
    if (!mgr || !a_RelRecord || !key || key[0] == 0)
        return;
    ResourceKey k{key[0], key[1], key[2]};
    if (uint32_t* rec = thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, &k)) {
        rec[0] = (uint32_t)relation;
        rec[1] = x;
        rec[2] = impressed;
        rec[3] = killed;
        if (uintptr_t set = H ? H->sym("SporeCoop::cHerd_SetBestFriends") : 0) {
            if (void* sp = game::species_by_key({key[0], key[1], key[2]})) {
                struct Q {
                    void* sp;
                    bool allied;
                    uintptr_t set;
                } q{sp, relation == 6, set};
                game::for_each_object(
                    [](void* o, uint32_t noun, void* u) {
                        if (noun != game::kHerdNoun || !skg::readable(o, 0x194))
                            return true;
                        auto* q = (Q*)u;
                        if (game::herd_species(o) == q->sp && (field<uint8_t>(o, 0x191) != 0) != q->allied)
                            thiscall<void>(q->set, o, (int)q->allied);
                        return true;
                    },
                    &q);
            }
        }
        if (H)
            H->run_outside_frame(refresh_cards, nullptr);
    }
}

// ------------------------------------------------------------------ guest: actions on mirrors
static int g_engaged = -1;            // proxy id the avatar engaged socially
static double g_engaged_at = 0;
static bool g_engaged_from_game = false; // BUG-1859: true when engaged via game input (h_Post/bar), false for debug_social
static bool g_engaged_saw_social_stance = false;
static bool g_prompt_received_for_engaged = false; // BUG-1859 (P0-1): host confirmed current g_engaged with K_PROMPT
static bool g_meter_force_reset = false;           // BUG-1859 (P1-4): force op 0 reset even on same id during kWinHold
static double g_meter_reopen_at = -100;            // BUG-1859 (P0-3): rate-limit hidden-meter reopen in meter_tick
static bool g_keys[4];
static uint32_t g_engages = 0, g_acts_sent = 0, g_results_in = 0;
static social_logic::ReplyRetry g_retry; // BUG-1842 / BUG-1941
static int g_prompt_round = -1;
static double g_range_social_note_at = -100;
static int g_pre_engage_npc = -1;     // BUG-1842: rate-limit K_PRE_ENGAGE per target
static double g_pre_engage_at = -100;
static double g_host_busy_note_at = -100; // BUG-1843: rate-limit host conflict toast
static uint8_t guest_social_player_of(void* c);
static int meter_target_npc();
static void meter_task(int op, int npc_id, float frac = 0, int rounds = 1, bool post_win_msg = true,
                       uint8_t bar_mask = 0x3, uint8_t win_rel = 0);

typedef void*(SK_THISCALL* Post_t)(void*, uint32_t, uint32_t, float, void*);
static Post_t o_Post;
static bool g_log_posts = false;
static int social_mode(void* npc_c) { return (npc_c && a_SocialMode) ? thiscall<int>(a_SocialMode, npc_c) : 0; } // BUG-1673: null-this guard
static uint32_t g_posts_logged = 0;

static uint32_t creature_bt_node(void* c)
{
    if (!c || !skg::readable((uint8_t*)c + 0xB4C, 4))
        return 0;
    uint8_t* ai = field<uint8_t*>(c, 0xB4C);
    return (ai && skg::readable(ai + 0x1D8, 4)) ? *(uint32_t*)(ai + 0x1D8) : 0;
}

static int avatar_target_proxy_id(void* av)
{
    if (!av || !skg::readable((uint8_t*)av + 0xE7C, 4))
        return -1;
    void* comb = field<void*>(av, 0xE7C);
    if (!comb || !skg::readable(comb, 4))
        return -1;
    int pid = npc::proxy_id(comb);
    if (pid >= 0)
        return pid;
    if ((uintptr_t)comb > game::kCombatOff) {
        pid = npc::proxy_id((uint8_t*)comb - game::kCombatOff);
        if (pid >= 0)
            return pid;
    }
    void** vt = *(void***)comb;
    if (vt && skg::readable(vt, 0x60) && vt[0x5C / 4]) {
        void* tgt = vcall<void*>(comb, 0x5C / 4, (uint32_t)0xCE9F6639u);
        if (tgt)
            return npc::proxy_id(tgt);
    }
    return -1;
}

static void set_creature_target(void* c, void* target_creature)
{
    if (!c || !skg::readable(c, 4))
        return;
    void** vt = *(void***)c;
    if (!vt || !skg::readable(vt, 0x88) || !vt[0x84 / 4])
        return;
    void* comb = target_creature ? (void*)((uint8_t*)target_creature + game::kCombatOff) : nullptr;
    vcall<void>(c, 0x84 / 4, comb, 0, 0);
}

// BUG-1859: clear Guest avatar's target via SetTarget(nullptr, 0, 0) when ending/cancelling social engagement
// so avatar BT 0x941BD4BF (SocialResponse) exits cleanly instead of deadlocking forever.
static void clear_avatar_target_if(int engaged_id)
{
    if (engaged_id < 0 || !game::in_creature_stage())
        return;
    void* av = game::avatar();
    if (!av || !game::creature_listed(av) || !skg::readable(av, 4) || !skg::readable((uint8_t*)av + 0xE7C, 4))
        return;
    void* comb = field<void*>(av, 0xE7C);
    if (!comb)
        return;
    void* px = npc::proxy((uint16_t)engaged_id);
    bool matches = (px && (comb == px || comb == (uint8_t*)px + game::kCombatOff)) ||
                   (avatar_target_proxy_id(av) == engaged_id);
    bool stuck_gone = !px && avatar_target_proxy_id(av) < 0 && creature_bt_node(av) == 0x941BD4BFu;
    if (!matches && !stuck_gone)
        return;
    set_creature_target(av, nullptr);
}

static int g_pending_pre_engage_npc = -1; // BUG-1990: > 24 m click waiting to enter 24 m for K_PRE_ENGAGE
static double g_pending_pre_engage_until = -100;

static void send_cancel(uint16_t id, uint16_t seq)
{
    if (!is_guest() || !C.sess)
        return;
    net::Writer w;
    wire::creature_social::Cancel{id, seq}.write(w); // BUG-1990 / BUG-1999
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
}

static bool g_prompt_open = false; // BUG-1984: true from K_PROMPT until Guest sends K_ACT for that prompt
static uint16_t g_engage_seq = 0;  // BUG-1984: monotonic non-zero engagement sequence for stale K_RESULT filtering
static uint16_t next_engage_seq()
{
    g_engage_seq = (uint16_t)(g_engage_seq + 1u);
    if (g_engage_seq == 0)
        g_engage_seq = 1;
    return g_engage_seq;
}
static std::vector<game::LiveRef> g_deferred_social_clears; // BUG-1983: deferred kSocialStimulus clears outside h_Post

static void clear_guest_engaged(bool clear_target = true, bool notify_host = false)
{
    int prev = g_engaged;
    uint16_t prev_seq = g_engage_seq;
    g_engaged = -1;
    g_retry = {};
    g_prompt_round = -1;
    g_engaged_from_game = false;
    g_engaged_saw_social_stance = false;
    g_prompt_received_for_engaged = false;
    g_prompt_open = false;
    g_meter_force_reset = false;
    g_meter_reopen_at = -100;
    if (notify_host && prev >= 0)
        send_cancel((uint16_t)prev, prev_seq);
    if (clear_target && prev >= 0)
        clear_avatar_target_if(prev);
}

static bool proxy_sociable_now(void* px)
{
    if (!px || game::is_dead(px))
        return false;
    if (g_prompt_received_for_engaged)
        return true;
    // BUG-1984: Host's pack members carry NF_PACK without kPackBit, so native social_mode() returns 4.
    if (npc::proxy_in_host_pack(px))
        return false;
    int sm = social_mode(px);
    return sm != 0 && (!game::impressed(px) || (g_guest_recruit_fix && sm == 4));
}

// Forward declarations for meter reset on immediate re-engage (BUG-1859 P1-4)
static void reset_meter_for_new_engage(int id);
static void send_engage(uint16_t id, uint16_t seq);

static void begin_guest_engage(int id, double now, bool from_game, bool send_now)
{
    // BUG-1942: the host can refuse the replacement before it reaches the old session's
    // cleanup. Release the previous one explicitly, before sending the new engagement.
    if (g_engaged >= 0 && g_engaged != id)
        send_cancel((uint16_t)g_engaged, g_engage_seq);
    if (id != g_engaged || send_now) {
        g_retry = {};
        g_prompt_round = -1;
        g_prompt_received_for_engaged = false;
        g_prompt_open = false;
        g_meter_reopen_at = -100;
        g_engaged_from_game = from_game;
        g_engaged_saw_social_stance = (a_AbilityMode && cdecl_call<int>(a_AbilityMode) == 0);
        reset_meter_for_new_engage(id);
    }
    if (send_now) {
        g_engages++;
        g_engage_sent_at = now;
        send_engage((uint16_t)id, next_engage_seq());
    }
    g_engaged = id;
    g_engaged_at = now;
}

// BUG-1859 (P0-2) / BUG-1984: Creature_SocialAbilityStatus (0x00D1E720) returns status 5 when avatar BT is SocialResponse
// (0x941BD4BF) and target AI is not SocialPropose (0x341BD4BE), which greyed out all 4 social buttons and blocked
// re-clicking / keys 1..4 on AI-less guest proxies. Unblock status 5 -> 0 for live sociable/engaged proxies when open.
using SocialAbilityStatus_t = int(SK_CDECL*)(void*, void*);
static SocialAbilityStatus_t o_SocialAbilityStatus;
static int SK_CDECL h_SocialAbilityStatus(void* av, void* target)
{
    int st = o_SocialAbilityStatus(av, target);
    if (st == 5 && target && is_guest() && game::in_creature_stage()) {
        int pid = npc::proxy_id(target);
        bool dead = pid >= 0 && game::is_dead(target);
        int sm = (pid >= 0 && !dead && !npc::proxy_in_host_pack(target)) ? social_mode(target) : 0;
        if (social_logic::unblock_guest_social_status(st, true, true, host_away(), revive::down(), pid, dead,
                                                      g_engaged, sm, g_prompt_received_for_engaged, g_prompt_open))
            return 0;
    }
    return st;
}

static int effective_pack_cap()
{
    const uint32_t lim = modsdk_hooks::limit_effective(SC_LIMIT_PACK_SIZE);
    const int cap = std::max(social_logic::kMaxPackSize, static_cast<int>(lim));
    return std::min(cap, 255);
}

static void send_engage(uint16_t id, uint16_t seq) // BUG-0525 / BUG-1256 / BUG-1984 / BUG-1999: trailing pack_limit + optional seq
{
    net::Writer w;
    wire::creature_social::Engage msg;
    msg.id = id;
    if (g_guest_recruit_fix) {
        msg.has_pack_limit = true;
        msg.pack_limit = (uint8_t)std::clamp(npc::local_posse_max(), 0, effective_pack_cap());
        msg.has_seq = true;
        msg.seq = seq;
    }
    msg.write(w);
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
}

// BUG-1842 / BUG-1984: send early soft pre-engage hold to Host when Guest clicks a wild proxy in social stance,
// so neutral/cautious wilds pause while Guest walks up (24 m) and carries current pack_limit for allied recruit holds.
void send_pre_engage(uint16_t proxy_id)
{
    if (!is_guest() || !C.sess || !game::in_creature_stage() || host_away() || revive::down())
        return;
    void* av = game::avatar();
    void* px = npc::proxy(proxy_id);
    if (!av || !px || game::is_dead(px) || npc::proxy_in_host_pack(px))
        return;
    if (net::dist(game::position(av), game::position(px)) > 24.0f)
        return;
    double now = H ? H->time_seconds() : 0.0;
    if (g_engaged == (int)proxy_id && now - g_engaged_at < 5.0)
        return;
    if (g_pre_engage_npc == (int)proxy_id && now - g_pre_engage_at < 1.0)
        return;
    g_pre_engage_npc = (int)proxy_id;
    g_pre_engage_at = now;
    if (g_pending_pre_engage_npc == (int)proxy_id)
        g_pending_pre_engage_npc = -1;
    net::Writer w;
    w.u8(K_PRE_ENGAGE);
    w.u16(proxy_id);
    if (g_guest_recruit_fix)
        w.u8((uint8_t)std::clamp(npc::local_posse_max(), 0, effective_pack_cap()));
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
}

void remember_pre_engage_target(uint16_t proxy_id)
{
    if (!is_guest() || !C.sess || !game::in_creature_stage() || host_away() || revive::down())
        return;
    g_pending_pre_engage_npc = (int)proxy_id;
    g_pending_pre_engage_until = (H ? H->time_seconds() : 0.0) + 12.0;
}

void send_dismiss(uint16_t id)
{
    if (!is_guest() || !g_guest_recruit_fix || !C.sess)
        return;
    net::Writer w;
    w.u8(K_DISMISS);
    w.u16(id);
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
}

static void broadcast_pack()
{
    if (!is_host() || !C.sess)
        return;
    auto list = npc::pack_owners_snapshot();
    net::Writer w;
    w.u8(K_PACK);
    w.u16(0);
    uint8_t n = (uint8_t)std::min<size_t>(list.size(), 32);
    w.u8(n);
    for (uint8_t i = 0; i < n; i++) {
        w.u16(list[i].first);
        w.u8(list[i].second);
    }
    C.sess->broadcast_reliable(net::MSG_SOCIAL, w);
    g_pack_sent_at = H->time_seconds();
}

static game::LiveRef g_host_social_npc; // BUG-1712 (CRE-18): NPC currently engaged in Host's native SocialPropose
static double g_host_social_at = -100;

static void* find_creature_by_ai(void* ai)
{
    if (!ai)
        return nullptr;
    struct Q {
        void* ai;
        void* found;
    } q{ai, nullptr};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != 0x18EB45Eu || !skg::readable(o, 0xB50))
                return true;
            if (field<void*>(o, 0xB4C) == q->ai) {
                q->found = o;
                return false;
            }
            return true;
        },
        &q);
    return q.found;
}

// BT_PostStimulus 0xBC9940: the avatar posts the social stimulus 0x10000 to the NPC it engages in
// the social stance (a click on it). A mirror has no AI to answer: remember it for the actions.
static void* SK_THISCALL h_Post(void* stimuli, uint32_t lo, uint32_t hi, float value, void* sender)
{
    void* av = game::avatar();
    if (av && sender == av) {
        void* ai = (uint8_t*)stimuli - 8; // the AI block (creature +0xB4C) + 8
        if (g_log_posts && g_posts_logged < 400) {
            g_posts_logged++;
            H->log(M, SK_INFO, "social: avatar posts %08X/%08X v=%.2f to ai %p", lo, hi, value, ai);
        }
        // BUG-1712 (CRE-18) / BUG-1843: record Host's active native SocialPropose NPC, unless a Guest already holds it
        if ((lo & kSocialStimulus) && is_host() && game::in_creature_stage()) {
            if (void* hc = find_creature_by_ai(ai)) {
                if (is_guest_social_npc(hc)) {
                    double now = H->time_seconds();
                    if (C.feed && now - g_host_busy_note_at > 3.0) {
                        g_host_busy_note_at = now;
                        uint8_t gp = guest_social_player_of(hc);
                        std::string who = (gp != 0 && C.sess) ? C.sess->name_of(gp) : std::string(i18n::tr("A teammate"));
                        C.feed(who + i18n::tr(" is already socializing with this creature"));
                    }
                    // BUG-1983 (P0 crash at 0x00D9C2A1): NEVER call BT_ClearStimulus synchronously inside h_Post!
                    // SocialResponse_Tick (0x00D9C284) ignores o_Post's return value and immediately calls
                    // BT_FindStimulus(0x10000) -> mov [eax+0xC], 1 without a null check. Because is_guest_social_npc(hc)
                    // pauses h_NPCTickAI on hc, hc will not consume kSocialStimulus before host_prompt_tick safely clears it
                    // and releases Host's SocialResponse target on the next tick.
                    void* slot = o_Post(stimuli, lo, hi, value, sender);
                    game::LiveRef ref = game::live_ref(hc, 0x18EB45Eu);
                    bool have = false;
                    for (const auto& r : g_deferred_social_clears)
                        if (r.p == ref.p && r.serial == ref.serial) {
                            have = true;
                            break;
                        }
                    if (!have && g_deferred_social_clears.size() < 32)
                        g_deferred_social_clears.push_back(ref);
                    return slot;
                }
                g_host_social_npc = game::live_ref(hc, 0x18EB45Eu);
                g_host_social_at = H->time_seconds();
            }
        }
        // BUG-1712 (CRE-17): gate on !host_away() so clicking a held proxy while Host is in Editor never traps UI for 60 s
        if ((lo & kSocialStimulus) && is_guest() && !host_away() && !revive::down()) {
            int id = npc::proxy_id_of_ai(ai);
            if (id >= 0) {
                double now = H->time_seconds();
                // BUG-1984: raise stale_same threshold from 1.5 s to 3.0 s so WAN RTT > 100 ms does not
                // race against Host's 1.4 s initial greet and reset the social meter.
                bool stale_same = g_guest_befriend_fix && id == g_engaged && now - g_engage_sent_at >= 3.0 &&
                                  (g_prompt_npc != id || now - g_prompt_at > kPromptWait);
                bool send_now = (id != g_engaged || stale_same);
                if (stale_same)
                    g_reengages++;
                begin_guest_engage(id, now, true, send_now);
            }
        }
        // BUG-1659: forward Guest Play Fetch (hi=0x40000) and Play/Hug Packmate (hi=0x40000000) to Host NPC.
        if (lo == 0 && (hi == 0x40000u || hi == 0x40000000u) && is_guest() && !host_away() && !revive::down()) {
            int id = npc::proxy_id_of_ai(ai);
            if (id >= 0 && C.sess) {
                net::Writer w;
                w.u8(K_INTERACT);
                w.u16((uint16_t)id);
                w.u32(lo);
                w.u32(hi);
                w.f32(std::isfinite(value) ? value : 10.0f);
                C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
            }
        }
    }
    return o_Post(stimuli, lo, hi, value, sender);
}

// ApplyEvent 0xBA49E0 on the guest: its own game counted every proxy death replayed by npc.cpp
// (TakeDamage: event 2 "attacked", then 5/0 "killed") as a kill of the species, three of them made
// the species "extinct" (0xBA4730: the "species is extinct" goal card, the species' herds stopped,
// play_creature.py 2026-10-23). The host's table is the truth for mirrored NPCs (MSG_SPECIES).
typedef void(SK_THISCALL* RelEvent_t)(void*, int, void*, void*);
static RelEvent_t o_RelEvent;
static uint32_t g_events_dropped = 0;

// BUG-1540: when a guest wipes a naturally hostile species undiscovered by the host, discovery (0xBA5130) never
// materialized rec[0] on the host, so rec[0] stayed 0 while GetRelationship(mgr, key, creature, nullptr) returned 5.
// ApplyEvent (0xBA4A00) compared new_rel == old_rel (5 == 5) and skipped writing rec[0], so SpeciesGoal_Update and
// goal_outcome (creature == nullptr) read 0 != 5 and skipped the extinction goal DNA. Materialize rec[0] on the host
// before o_RelEvent so rec[0] matches what discovery would have stored. `coop.fix social.undiscovered_rel off`: 0.7.17.1.
static bool g_undiscovered_rel_fix = true;
COOP_FIX("social.undiscovered_rel", "BUG-1540", g_undiscovered_rel_fix,
         "creature: host materializes a species' default relation on a relationship event so an undiscovered hostile nest pays its extinction goal DNA");
static uint32_t g_rel_materialized = 0;

static void* find_species_creature(uint32_t inst);
static bool has_siren_song(void* c);
static bool apply_species_record_fallback(void* mgr, int event, const ResourceKey& k, void* c = nullptr);

static void SK_THISCALL h_RelEvent(void* mgr, int event, void* key, void* creature)
{
    if (creature && C.sess && C.sess->role() == net::Role::Client &&
        (npc::proxy_id(creature) >= 0 || game::is_puppet(creature))) {
        g_events_dropped++;
        return;
    }
    if (is_host() && key && creature_rivals::handle_host_rel_event(event, (const uint32_t*)key, creature, actor::current()))
        return; // WP-R3 (BUG-1547): Creature Rivals per-player relation table & R7 home species guard
    // BUG-0021 diagnostics: every species relationship event of the host's game (the Kooks' impressed count
    // went from 2 back to 1 between two impressions with no Kook killed: coop_creature_social_ally.py)
    uint32_t* rec = (a_RelRecord && key && mgr) ? thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, key) : nullptr;
    int32_t r0 = rec ? (int32_t)rec[0] : -99;
    uint32_t i0 = rec ? rec[2] : 0, k0 = rec ? rec[3] : 0;
    if (rec && rec[0] == 0 && creature && a_RelGet) {
        int resolved = thiscall<int>(a_RelGet, mgr, key, creature, (void*)nullptr);
        if (social_logic::should_materialize_rel(g_undiscovered_rel_fix, is_host(), game::in_creature_stage(),
                                                 true, (int32_t)rec[0], resolved)) {
            rec[0] = (uint32_t)resolved;
            g_rel_materialized++;
        }
    }
    // P0-08: ApplyEvent (EP1 0x00BA4A00) unconditionally dereferences animal->GetHerd() (+0x1674) at +0x85
    // on events 0, 3, and 5 (EP1 0x00BA4B24 / 0x00BA4C70). If a herdless creature (e.g. a pack member)
    // reaches ApplyEvent, substitute a herd-attached sibling of the same species or update the record directly.
    bool run_native = true;
    if (game::in_creature_stage() && social_logic::apply_event_needs_herd(event) && creature &&
        skg::readable(creature, 0x1680) && game::herd_of(creature) == nullptr) {
        const uint32_t inst = key ? *(const uint32_t*)key : game::species_key(creature).instance;
        const bool need_siren = (event == 3 && has_siren_song(creature));
        void* alt = inst ? find_species_creature(inst) : nullptr;
        if (alt && (!need_siren || has_siren_song(alt))) {
            creature = alt;
        } else {
            run_native = false;
            if (key) {
                ResourceKey rk{};
                memcpy(&rk, key, sizeof rk);
                apply_species_record_fallback(mgr, event, rk, creature);
            }
        }
    }
    if (run_native)
        o_RelEvent(mgr, event, key, creature);
    // BUG-1527: the guest's own game's event while the host is away (a mirror's was dropped above)
    if (key && social_logic::keep_own(g_solo_fix, is_guest(), host_away(), false) &&
        !(creature_rivals::active() && creature_rivals::is_player_home_species(*(const uint32_t*)key)) &&
        g_solo_handoff.add((const uint32_t*)key, event))
        g_solo_kept++;
    rec = (a_RelRecord && key && mgr) ? thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, key) : nullptr;
    if (is_host() && key && event == 3 && rec &&
        (rec[2] != i0 || (r0 != 6 && (int32_t)rec[0] == 6)) &&
        (actor::current() == actor::kNone || actor::current() == 0))
        creature_rivals::on_host_impress((const uint32_t*)key, r0 != 6 && (int32_t)rec[0] == 6); // WP-R3 (BUG-1547)
    if (rec && ((int32_t)rec[0] != r0 || rec[2] != i0 || rec[3] != k0)) {
        H->log(M, SK_INFO, "social: relationship event %d species %08X by %p (npc %d%s): relation %d -> %d, impressed %u -> %u, "
               "killed %u -> %u", event, *(uint32_t*)key, creature, creature ? npc::host_id(creature) : -1,
               creature && creature == game::avatar() ? ", the avatar" : "", r0, (int32_t)rec[0], i0, rec[2], k0, rec[3]);
        if ((actor::current() == actor::kNone || actor::current() == 0) &&
            modsdk_hooks::has_hooks(SC_HOOK_CREATURE_SOCIAL_RESULT)) {
            uint32_t outcome = 0u;
            bool fire = false;
            if (event == 3 && (rec[2] != i0 || (int32_t)rec[0] == 6)) {
                outcome = ((int32_t)rec[0] == 6) ? 2u : 1u;
                fire = true;
            } else if ((int32_t)rec[0] == 5 && r0 != 5) {
                outcome = 3u;
                fire = true;
            }
            if (fire) {
                ScEvCreatureSocialResult ev{};
                ev.struct_size = static_cast<uint32_t>(sizeof(ev));
                ev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
                const int hid = creature ? npc::host_id(creature) : -1;
                ev.npc_net_id = hid >= 0 ? static_cast<uint32_t>(hid) : 0u;
                ev.outcome = outcome;
                ev.reaction_anim = 0u;
                ev.dna_reward = 0.f;
                if (key && skg::readable(key, 12)) {
                    const uint32_t* k3 = static_cast<const uint32_t*>(key);
                    ev.species_key = {k3[0], k3[1], k3[2]};
                }
                ev.is_host = is_host() ? 1u : 0u;
                modsdk_hooks::dispatch(SC_HOOK_CREATURE_SOCIAL_RESULT, &ev);
            }
        }
    }
}

// SpeciesGoal_Update 0xC2EE60 pays the card's DNA (allied: 25 for the Kook, extinct: its hunt
// reward) when it sees the species become allied / extinct. A card exists on the machine whose
// player is near the species, so the host's, the guest's or both pay it: each machine reports it,
// the host pays it into the shared pool once per species and outcome (MSG_SOCIAL K_GOAL).
typedef void(SK_THISCALL* GoalUpdate_t)(void*, uint32_t*, uint32_t*);
static GoalUpdate_t o_GoalUpdate;
static void* g_goal = nullptr; // the card being updated
static int g_goal_depth = 0;
CALL_GUARD_DEPTH("social.goal_update", g_goal_depth);
static uint32_t g_goal_dna_dropped = 0, g_goal_dna_paid = 0;
// BUG-0205: a guest's goal reward (K_GOAL) that reaches the host while it has no creature (an editor,
// a load) waits here and is checked and paid when the host's creature is back. false: dropped (tests)
bool g_goal_owe_fix = true;
COOP_FIX("core.away_goal", "BUG-0205", g_goal_owe_fix, "creature: a goal reward that reaches a host without a creature is paid later");
struct OwedGoal {
    ResourceKey k;
    int outcome;
    float dna;
    social_logic::OwedGoalReporter reporter{};
};
static std::vector<OwedGoal> g_goal_owed;
static uint32_t g_goal_owed_paid = 0;
static std::map<std::pair<uint64_t, int>, bool> g_goal_paid; // host: (species, outcome) paid

// GD-27 (BUG-1809) / BUG-2188: in Creature Together + own_progress, credit species ally/extinct Goal Card bonuses
// to all same-world teammates so trailing players are not starved out of the stage-end evolution gate.
static void share_own_progress_goal(int outcome, float dna, uint8_t include_guest = 0)
{
    if (!is_host() || !C.sess || !own_progress::active() || creature_rivals::active() ||
        (outcome != 5 && outcome != 6) || !std::isfinite(dna) || dna <= 0.f || dna >= 10000.f)
        return;
    const uint8_t cause = (outcome == 6) ? own_progress::kGainFriend : own_progress::kGainHunt;
    std::vector<uint8_t> guest_ids;
    for (const auto& p : C.sess->players())
        if (p.id != 0)
            guest_ids.push_back(p.id);
    for (uint8_t id : social_logic::select_own_progress_goal_recipients(
             guest_ids, include_guest,
             [](uint8_t pid) {
                 float live_d = 0.f;
                 return own_progress::live_dna(pid, live_d);
             },
             [](uint8_t pid) { return own_world::peer_elsewhere(pid); }))
        own_progress::give_gain(id, dna, cause);
}

static void drain_own_progress_goal_dna_task(void*)
{
    g_pending_own_goal_queued = false;
    auto v = std::move(g_pending_own_goal_dna);
    g_pending_own_goal_dna.clear();
    if (!is_host() || !game::in_creature_stage() || !game::avatar() || !own_progress::active() ||
        creature_rivals::active())
        return;
    const uint32_t cur_world = game::world_epoch();
    for (const auto& op : v) {
        if (op.gen != g_social_defer_gen || op.world != cur_world || !std::isfinite(op.dna) || op.dna <= 0.f)
            continue;
        const float left = own_progress::pay_debt(op.dna);
        if (left < op.dna)
            game::dna_set_and_bar(std::max(0.f, game::dna() + left), op.dna);
        else
            game::dna_add_raw(op.dna);
    }
}

static void pay_host_own_progress_goal(float dna)
{
    if (!std::isfinite(dna) || dna <= 0.f || !H)
        return;
    g_pending_own_goal_dna.push_back({dna, game::world_epoch(), g_social_defer_gen});
    if (!g_pending_own_goal_queued) {
        g_pending_own_goal_queued = true;
        H->run_outside_frame(drain_own_progress_goal_dna_task, nullptr);
    }
}

// CC-16 + CC-04: Host-side Together DNA credit for Guest social wins and relayed Goal Cards.
// Own Wallet (all.shared_dna == 0): full raw wallet DNA + paced evolution bar step (already deferred outside Present).
// Shared Pool (all.shared_dna == 1): paced pool + bar via deferred host DNA add (outside Present).
static float pay_host_together_dna(float raw)
{
    if (!std::isfinite(raw) || raw <= 0.f || raw >= 10000.f)
        return 0.f;
    const float paced = C.pace ? C.pace(raw) : raw;
    if (coop_core::own_dna_on()) {
        coop_core::dna_apply_own_wallet_gain(raw, paced);
        return raw;
    }
    coop_core::dna_defer_host_add_raw(paced);
    return paced;
}

static void swap_undo_ptr(void* p, uintptr_t v)
{
    if (p)
        *(void**)p = (void*)v;
}

static void SK_THISCALL h_GoalUpdate(void* goal, uint32_t* a, uint32_t* b)
{
    void* prev = g_goal;
    callguard::Depth depth(g_goal_depth);
    size_t mark = game::swap_open(swap_undo_ptr, &g_goal, (uintptr_t)prev, "social.goal_update");
    g_goal = goal;
    o_GoalUpdate(goal, a, b);
    g_goal = prev;
    game::swap_close(mark);
}

static int goal_outcome(const ResourceKey& k) // the species' relation now: 6 allied, 5 extinct
{
    void* mgr = rel_mgr();
    return mgr && a_RelGet ? thiscall<int>(a_RelGet, mgr, &k, (void*)nullptr, (void*)nullptr) : 0;
}

static uint64_t key64(const ResourceKey& k) { return ((uint64_t)k.group << 32) | k.instance; }

// host: a card's reward, from its own card or reported by a guest; false = paid already
static bool host_goal_pay(const ResourceKey& k, int outcome)
{
    auto id = std::make_pair(key64(k), outcome);
    if (g_goal_paid.count(id))
        return false;
    g_goal_paid[id] = true;
    g_goal_dna_paid++;
    return true;
}

bool goal_dna(float delta)
{
    if (!g_goal || g_goal_depth <= 0 || !C.sess || !C.sess->connected())
        return false;
    if (creature_rivals::active())
        return false; // Creature Rivals: every rival keeps its own Goal Card reward
    ResourceKey k = field<ResourceKey>(g_goal, 0x80); // the card's species (init 0xC30300)
    int outcome = goal_outcome(k);
    if (own_progress::active()) {
        // GD-27 (BUG-1809): share species ally (6) / extinct (5) Goal Card bonuses across all same-world
        // teammates in Creature Together + own_progress, deduplicated on Host via g_goal_paid.
        if (outcome != 5 && outcome != 6)
            return false;
        if (C.sess->role() == net::Role::Host) {
            if (host_goal_pay(k, outcome)) {
                share_own_progress_goal(outcome, delta);
                return false; // Host's own game pays Host's card once
            }
            g_goal_dna_dropped++;
            return true;
        }
        if (host_away() || (C.elsewhere && C.elsewhere()))
            return false; // playing alone while Host is away or in another world: keep locally
        net::Writer w;
        w.u8(K_GOAL);
        w.u16(0);
        creations::Key hk = creations::host_species({k.instance, k.type, k.group});
        w.u32(hk.instance); w.u32(hk.type); w.u32(hk.group);
        w.u8((uint8_t)outcome);
        w.f32(delta);
        C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
        g_goal_dna_dropped++;
        return true; // Host pays Host + all same-world Guests (including this Guest) once
    }
    if (C.sess->role() == net::Role::Host) {
        if (host_goal_pay(k, outcome))
            return false; // the host's game pays it (and the total goes to everybody)
        g_goal_dna_dropped++;
        return true;
    }
    net::Writer w; // guest: the host decides (on the host's key of the species)
    w.u8(K_GOAL);
    w.u16(0);
    creations::Key hk = creations::host_species({k.instance, k.type, k.group});
    w.u32(hk.instance); w.u32(hk.type); w.u32(hk.group);
    w.u8((uint8_t)outcome);
    w.f32(delta);
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
    g_goal_dna_dropped++;
    return true;
}

// abilities of a creature: vt 0xB0 count, vt 0xB4 get(i); ability +8 type, +0x10 the social kind (docs/re/creature.md 8,
// docs/re/creature.md#creature-social-kinds)
static int ability_count(void* c) { return c ? vcall<int>(c, 0xB0 / 4) : 0; }
static void* ability(void* c, int i) { return vcall<void*>(c, 0xB4 / 4, i); }

// BUG-1242 / BUG-1840: an ability's +0x10 (property 0x0743BDD6, cCreatureAbility::Parse 0x4D9310) is the social KIND,
// not a "social" flag: 1 sing (type 0x25), 2 dance (0x22), 3 charm (0x24), 4 pose (0x23), 0 every other ability
// (docs/re/creature.md#creature-social-kinds). The guest's game took only kind 1 as a social ability (the bar's hook and
// the keys 1-4): a click on dance, charm or pose, or the keys 2-4, next to an engaged animal did nothing, so a prompt of
// those kinds (the NPC's species profile picks them, any later nest has them) could only be answered by singing (a tenth
// of the points) and the social game failed. The fixtures' nests prompt only to sing, so every test passed. Now every
// social kind is taken, and the key k is the bar's social slot k (the ability of kind k). `coop.fix social.kinds off`:
// only kind 1 (0.7.15)
static bool g_kinds_fix = true;
COOP_FIX("social.kinds", "BUG-1242", g_kinds_fix, "creature: a guest answers a social game with every social ability (charm, dance, pose, not only sing)");
static uint32_t g_kind_acts[5]; // guest: actions sent per social kind 0..4 (tests)

static bool is_social(void* a) // a social ability of the creature (sing, dance, charm, pose)
{
    uint32_t k = a ? field<uint32_t>(a, 0x10) : 0;
    return g_kinds_fix ? k >= 1 && k <= 4 : k == 1;
}

static int social_ability(void* c, int slot) // the ability of the key slot+1 in the social stance, -1
{
    int n = ability_count(c);
    if (g_kinds_fix && c && c == game::avatar() && slot >= 0 && slot < 4 && a_BarPtr &&
        skg::readable((void*)a_BarPtr, 4)) {
        // BUG-1842: prefer authoritative AbilityBar_ptr row 0 column `slot` index
        uint8_t* bar = *(uint8_t**)a_BarPtr;
        if (bar && skg::readable(bar, 0xD8)) {
            int rows = field<int>(bar, 0xC8);
            int cols = field<int>(bar, 0xCC);
            if (rows > 0 && slot < cols && slot < 5) {
                int idx = field<int>(bar, (uintptr_t)slot * 8u);
                if (idx >= 0 && idx < n && idx < 64) {
                    void* a = ability(c, idx);
                    if (a && is_social(a))
                        return idx;
                }
            }
        }
    }
    for (int i = 0, k = 0; i < n && i < 64; i++) {
        void* a = ability(c, i);
        if (!a)
            continue;
        if (g_kinds_fix ? field<uint32_t>(a, 0x10) == (uint32_t)slot + 1 : field<uint32_t>(a, 0x10) == 1 && k++ == slot)
            return i;
    }
    return -1;
}

static int ability_by_type(void* c, uint32_t type)
{
    int n = ability_count(c);
    for (int i = 0; i < n && i < 64; i++)
        if (void* a = ability(c, i); a && field<uint32_t>(a, 8) == type)
            return i;
    return -1;
}

static bool play_ability(void* c, int idx)
{
    return a_PlayAbility && c && idx >= 0 && thiscall<int>(a_PlayAbility, c, idx, (void*)nullptr) != -1;
}

// BUG-1842: top up guest's social ability cooldown entries [av + 0xC28][idx].+4 = 1.0f
// (strictly bounds-checked against [av+0xC28]..[av+0xC2C]) so a 2.0 s Sing cooldown never drops an answer keypress.
static void top_up_social_cooldowns(void* av)
{
    if (!av || !skg::readable((uint8_t*)av + 0xC28, 8))
        return;
    uint8_t* cd = field<uint8_t*>(av, 0xC28);
    uint8_t* cd_end = field<uint8_t*>(av, 0xC2C);
    if (!cd || !cd_end || cd_end <= cd)
        return;
    size_t count = (size_t)(cd_end - cd) / 0x10u;
    int n = std::min(ability_count(av), 64);
    for (int i = 0; i < n && (size_t)i < count; i++) {
        void* a = ability(av, i);
        if (!a || !is_social(a))
            continue;
        uint8_t* entry = cd + (size_t)i * 0x10u;
        if (skg::readable(entry, 8)) {
            float& pct = *(float*)(entry + 4);
            if (!std::isfinite(pct) || pct < 1.0f)
                pct = 1.0f;
        }
    }
}

static void send_act(uint16_t id, uint32_t type, uint32_t key, float pts, uint16_t seq)
{
    net::Writer w;
    wire::creature_social::Act msg;
    msg.id = id;
    msg.ability_type = type;
    if (g_guest_befriend_fix && (key != 0xFFFFFFFFu || seq != 0)) {
        msg.has_details = true;
        msg.key = key;
        msg.pts = pts;
        msg.seq = seq; // BUG-1990: optional trailing seq so stale answers never hit a newer attempt
    }
    msg.write(w);
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
    g_acts_sent++;
}

// a social ability next to the engaged mirror: the avatar performs it (the game does nothing
// without an NPC session) and the host counts it as a round of the NPC's social game
static double g_last_act = -100; // when an action was last sent (the key poll and the bar's hook)
static double g_away_social_note_at = -100;
static bool act_index(int idx, const social_logic::ReplyRetry* retry = nullptr)
{
    void* av = game::avatar();
    void* px = g_engaged >= 0 ? npc::proxy((uint16_t)g_engaged) : nullptr;
    // BUG-1859 (P0-1): never play a social ability when not engaged, proxy is dead/invalid, or unsociable without a prompt
    if (!av || !proxy_sociable_now(px))
        return false;
    // BUG-1842: align guest range with host_act (kActRange + 4.f = 16 m) and inform the player when out of range
    if (net::dist(game::position(av), game::position(px)) > kActRange + 4.f) {
        double now = H->time_seconds();
        if (C.feed && now - g_range_social_note_at > 3.0) {
            g_range_social_note_at = now;
            C.feed(i18n::tr("Move closer to socialize"));
        }
        return false;
    }
    if (host_away()) {
        double now = H->time_seconds();
        if (C.feed && now - g_away_social_note_at > 4.0) {
            g_away_social_note_at = now;
            C.feed(i18n::tr("Host is in the editor: wait until they return to socialize"));
        }
        return false;
    }
    // BUG-1984: during a prompted game's inter-round window (already answered, next prompt not yet open),
    // do not waste play_ability(av, idx) and lock the avatar animation before the next K_PROMPT arrives.
    if (g_prompt_received_for_engaged && !g_prompt_open)
        return false;
    // BUG-1941: the bar can be rebuilt while a previous move finishes. Check the current slot and
    // snapshot the reply before entering the game, which can also change the ability list.
    if (idx < 0 || idx >= ability_count(av))
        return false;
    void* a = ability(av, idx);
    if (!is_social(a))
        return false;
    uint32_t type = field<uint32_t>(a, 8), key = field<uint32_t>(a, 0x10);
    float pts = std::max(1.f, field<float>(a, 0x3C));
    if (retry) {
        if (!retry->matches(type, key))
            return false;
        if (g_prompt_received_for_engaged && H->time_seconds() - g_prompt_at < kPromptWait)
            top_up_social_cooldowns(av);
    } else if (g_prompt_open && g_prompt_received_for_engaged && H->time_seconds() - g_prompt_at < kPromptWait) {
        // BUG-1984: also top up social cooldowns on direct presses (back-to-back identical prompts or immediate recruit).
        top_up_social_cooldowns(av);
    }
    if (!play_ability(av, idx)) {
        // BUG-1842 / BUG-1984: if PlayAbility failed because a previous social ability animation (2.0-3.5 s) is still
        // finishing, queue a single retry up to 3.5 s in guest_tick instead of silently dropping the keypress.
        if (!retry && skg::readable((uint8_t*)av + 0xE8C, 4)) {
            int active = game::ability_in_use(av);
            if (active >= 0 && active < ability_count(av) && is_social(ability(av, active))) {
                g_retry = {idx, g_engaged, g_prompt_round, type, key, H->time_seconds() + 3.5};
            }
        }
        return false; // no such ability, cooling down or no energy
    }
    g_retry = {};
    if (g_prompt_received_for_engaged)
        g_prompt_open = false; // close local prompt window until Host sends the next K_PROMPT
    send_act((uint16_t)g_engaged, type, key, pts, g_engage_seq);
    g_kind_acts[std::min<uint32_t>(key, 4)]++;
    g_engaged_at = g_last_act = H->time_seconds();
    return true;
}
static bool act(int slot) // a social ability key (1-4)
{
    void* av = game::avatar();
    return av && act_index(social_ability(av, slot));
}

// BUG-0179 (players, two groups: "the creatures do not want to be friends" with the guest): the guest's
// game uses an ability of the HUD's bar, by a key or a CLICK on the bar's button, through
// AbilityBar_Use 0xD49560(ability index) (docs/re/creature.md#creature-guest-social-bar). Only the keys
// 1-4 were polled: a click on the social ability's button next to an engaged mirror did nothing
// (no animation, nothing sent), a player who uses the mouse could never befriend anything. The hook
// takes a social ability used next to the engaged mirror in the social stance like the key (the
// avatar plays it, the host counts the round); anything else goes on to the game.
static uint32_t g_bar_acts = 0, g_bar_passed = 0;
static bool g_in_hud_bar_input = false; // BUG-1859 (P1-6): true inside AbilityBar_OnButton / AbilityBar_OnKey
CALL_GUARD("social.hud_bar_input", g_in_hud_bar_input);
typedef bool(SK_CDECL* BarOnButton_t)(int);
typedef bool(SK_CDECL* BarOnKey_t)(int);
static BarOnButton_t o_BarOnButton;
static BarOnKey_t o_BarOnKey;
static bool SK_CDECL h_BarOnButton(int win_id)
{
    callguard::Hold hud(g_in_hud_bar_input);
    return o_BarOnButton(win_id);
}
static bool SK_CDECL h_BarOnKey(int vk)
{
    callguard::Hold hud(g_in_hud_bar_input);
    return o_BarOnKey(vk);
}
typedef void(SK_CDECL* BarUse_t)(int);
static BarUse_t o_BarUse;
static void SK_CDECL h_BarUse(int idx)
{
    if (g_tribe_bar_use && game::mode_id() == modes::kTribe && g_tribe_bar_use(idx))
        return; // BUG-1561: Tribe guest instrument play during synced Tribal social performance
    if (game::in_creature_stage() && revive::down())
        return; // BUG-1685: block HUD ability bar actions while knocked out
    if (game::in_creature_stage() && modsdk_hooks::has_hooks(SC_HOOK_CREATURE_ABILITY_USE)) {
        void* local_av = game::avatar();
        ScEvCreatureAbilityUse ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.ability_id = idx >= 0 ? static_cast<uint32_t>(idx) : 0u;
        ev.ability_level = 0u;
        ev.actor_net_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
        ev.target_net_id = 0u;
        ev.cooldown_sec = 0.f;
        ev.energy_cost = 0.f;
        ev.is_host = is_host() ? 1u : 0u;
        if (local_av) {
            const game::LiveRef lr = game::live_ref(local_av, 0x18EB45Eu);
            if (lr)
                ev.actor = {lr.serial, lr.noun, reinterpret_cast<uintptr_t>(lr.p)};
            if (idx >= 0 && idx < ability_count(local_av)) {
                void* ab = ability(local_av, idx);
                if (ab && skg::readable(ab, 0x40)) {
                    ev.ability_id = field<uint32_t>(ab, 0x08);
                    ev.ability_level = static_cast<uint32_t>(std::max(0.f, field<float>(ab, 0x3C)));
                }
            }
            const int tid = avatar_target_proxy_id(local_av);
            if (tid >= 0) {
                ev.target_net_id = static_cast<uint32_t>(tid);
                if (void* px = npc::proxy(static_cast<uint16_t>(tid))) {
                    const game::LiveRef tr = game::live_ref(px, 0x18EB45Eu);
                    if (tr)
                        ev.target = {tr.serial, tr.noun, reinterpret_cast<uintptr_t>(tr.p)};
                }
            }
        }
        if (modsdk_hooks::dispatch(SC_HOOK_CREATURE_ABILITY_USE, &ev) == SC_HOOK_BLOCK)
            return;
    }
    void* av = is_guest() && game::in_creature_stage() && !(C.blocked && C.blocked())
                   ? game::avatar()
                   : nullptr;
    if (av && a_AbilityMode && cdecl_call<int>(a_AbilityMode) == 0 && idx >= 0 && idx < ability_count(av)) {
        void* a = ability(av, idx);
        if (is_social(a)) { // a social ability (sing, dance, charm, pose; BUG-1242)
            int tid = avatar_target_proxy_id(av);
            if (g_engaged >= 0) {
                // BUG-1561: if the player targeted a different NPC proxy, pass through to o_BarUse to engage it
                if (!(g_guest_befriend_fix && tid >= 0 && tid != g_engaged)) {
                    uint32_t akey = field<uint32_t>(a, 0x10);
                    // BUG-1859 (P1-6): world target re-click auto-triggers Sing; do not burn a Dance/Charm/Pose prompt
                    if (o_BarOnButton && o_BarOnKey &&
                        social_logic::block_reclick_sing(g_in_hud_bar_input, tid == g_engaged,
                                                         g_prompt_received_for_engaged && g_prompt_npc == g_engaged,
                                                         g_prompt_kind, akey)) {
                        g_bar_acts++;
                        return;
                    }
                    // BUG-1859 (P0-1): swallow if engaged proxy is dead/unsociable with no prompt (never play with no bar)
                    void* px = npc::proxy((uint16_t)g_engaged);
                    if (!proxy_sociable_now(px)) {
                        g_bar_acts++;
                        return;
                    }
                    if (H->time_seconds() - g_last_act < 0.5 || act_index(idx)) {
                        g_bar_acts++; // (a key press also reaches here: the poll sent it a moment ago)
                        return;
                    }
                    // act_index refused (cooldown/range/host_away): never fall through to o_BarUse and play with no bar
                    return;
                }
            } else if (tid >= 0) {
                void* px = npc::proxy((uint16_t)tid);
                // BUG-1859 (P0-1) / BUG-1984: never let o_BarUse play a social ability on a dead/host-pack/unsociable proxy
                if (!px || game::is_dead(px) || npc::proxy_in_host_pack(px) ||
                    (social_mode(px) == 0) ||
                    (game::impressed(px) && !(g_guest_recruit_fix && social_mode(px) == 4)))
                    return;
                // BUG-1859 (P1-6) / BUG-1990: if player clicked a HUD bar button / pressed 1..4 on a targeted sociable
                // proxy, engage immediately within 16 m or send K_PRE_ENGAGE within 24 m so neutral wilds pause.
                if (g_in_hud_bar_input && !host_away()) {
                    const float d = net::dist(game::position(av), game::position(px));
                    if (d <= kActRange + 4.f) {
                        begin_guest_engage(tid, H->time_seconds(), true, true);
                        g_bar_acts++;
                        return;
                    }
                    if (d <= 24.0f)
                        send_pre_engage((uint16_t)tid);
                }
            }
        }
    }
    g_bar_passed++;
    o_BarUse(idx);
}

// BUG-0179: the guest's social game looked simplified: no social meter on its screen, and the game's
// success message 0x60B4123 never posted for its win (the creature-stage handler 0xD47FC0 rolls the
// species' part reward on it, docs/re/creature.md#creature-guest-meter). The native meter is one UI
// object of the creature mode, [[cCreatureModeStrategy +0x68] +0x60]; SocialPropose 0xDA4360 shows it
// (Reset, SetVisible 0, rounds, relation face, SetVisible 1), the session tick moves its bar (SetBar),
// the win closes it (Finish, relation face), the session end hides it (SetVisible 0). The guest does
// the same around its game with a mirror: open at the engagement, the bar at each round the host
// counts (K_PROGRESS), closed at the result, and the win's message posted on its own game.
static uintptr_t a_StrategyGet, a_ExecuteAction, a_MeterReset, a_MeterVisible, a_MeterRounds, a_MeterFace, a_MeterBar,
    a_MeterFinish, a_MeterAddSeg, a_MeterEndStep, a_MeterFailDrain, a_LayoutFindWin;
static int g_meter_npc = -1;   // proxy id the meter is open for
static uint32_t g_meter_opened = 0, g_meter_bars = 0, g_meter_closed = 0, g_win_msgs = 0, g_meter_segs = 0;
static float g_meter_frac = 0, g_meter_drawn_frac = 0;
static float g_meter_bar0_frac = 0, g_meter_drawn_bar0 = 0, g_meter_drawn_bar1 = 0; // BUG-2036: independent bar 0 / bar 1 tracking
static int g_meter_vis_at_win = -1; // the meter layout's own visible byte when the win arrived (tests)

// BUG-2036: Creature cSocialMeter polish on Guests: live NPC target arc (bar 0) on K_PROMPT,
// immediate post-win relation smiley face from K_RESULT, and animated fail drain before hide.
static bool g_meter_polish_fix = true;
COOP_FIX("social.meter_polish", "BUG-2036", g_meter_polish_fix,
         "creature: animate guest social meter bar 0 on NPC prompt, update win relation face immediately, and drain bars on failure");
static double g_meter_fail_at = -1.0; // BUG-2036: timestamp of SocialMeter_FailDrain (-1: none)

// BUG-1611: SocialMeter_SetBar alone only lerps bar.pos between bar.lo and bar.hi (both 0 on a guest with no native
// social session) and never appends entries to the segment vectors (+0xA4/+0xA8) that 0xE332FF draws or redraws window
// 0x562BD40 (docs/re/creature.md#creature-lineages-social-meter). Push real segments via SocialMeter_AddSegment +
// SetBar(1.0) + EndStep on both bars (0 and 1) and invoke 0x562BD40->vt+0x90 so the guest's social arc visibly fills.
static bool g_meter_arc_fix = true;
COOP_FIX("social.guest_meter_arc", "BUG-1611", g_meter_arc_fix,
         "creature: guest social meter pushes real arc segments onto both bars and redraws window 0x562BD40 so the arc visibly fills");

// BUG-1515 (CR-13): the win (op 2) runs Finish, but K_RESULT also ends the engagement, so the next frame meter_tick
// queued the close (op 3) and the finish of the guest's meter was hidden one frame after it began. The game's own
// session hides its meter at the session end, after the win's reaction (docs/re/creature.md#creature-meter-hold).
// Now the close after a win waits kWinHold s (a new engagement still opens at once). `coop.fix social.meter_hold
// off`: closed the next frame (0.7.16.1)
static bool g_meter_hold_fix = true;
COOP_FIX("social.meter_hold", "BUG-1515", g_meter_hold_fix, "creature: a guest's social meter shows its finish for a moment after the win before it is hidden");
constexpr double kWinHold = 1.5;   // s the finished meter stays up (the game's reaction plays meanwhile)
constexpr double kWinSample = 0.5; // s after the win the tests read the layout's visible byte
static double g_meter_won_at = -1;  // time of the last win's Finish (-1: none since the last open / close)
static double g_meter_sample_at = -1; // (tests) the win to sample, kept by the close
static int g_meter_vis_after_win = -1; // the layout's visible byte kWinSample s after the win (tests)

// the layout's visible byte: SetVisible 0xE319D0 is UILayout::SetVisible(meter + 0xC), which writes
// [layout +0x14] +0x8C (0x8103B0); -1 when there is no window
static int meter_visible(void* m)
{
    uint8_t* lay = (uint8_t*)m + 0xC;
    uint8_t* w = *(uint8_t**)(lay + 0x14);
    return w && !IsBadReadPtr(w + 0x8C, 1) ? w[0x8C] : -1;
}

static void* meter_ui()
{
    if (!a_StrategyGet || !game::in_creature_stage())
        return nullptr;
    uint8_t* st = cdecl_call<uint8_t*>(a_StrategyGet);
    if (!st || IsBadReadPtr(st + 0x68, 4))
        return nullptr;
    uint8_t* p = *(uint8_t**)(st + 0x68);
    if (!p || IsBadReadPtr(p + 0x60, 4))
        return nullptr;
    void* m = *(void**)(p + 0x60);
    return m && !IsBadReadPtr(m, 0x200) ? m : nullptr;
}

static int relation_to(void* c)
{
    void* mgr = rel_mgr();
    void* av = game::avatar();
    return mgr && a_RelGet && c && av ? thiscall<int>(a_RelGet, mgr, (uint8_t*)c + game::kSpeciesKeyOff, c, av) : 0;
}

static int rounds_needed(void* npc_c);

static MeterQueue g_meter;
// BUG-1841: effective open NPC after all pending g_meter.tasks execute
static int meter_target_npc() { return social_logic::meter_effective_npc(g_meter_npc, g_meter.tasks); }
// BUG-1055: meter steps of an ended session are not shown after it; the close (op 3, BUG-0808) stays queued
static void reset_meter_tasks()
{
    g_meter.reset();
    g_meter_bar0_frac = 0.f;
    g_meter_drawn_bar0 = 0.f;
    g_meter_drawn_bar1 = 0.f;
    g_meter_fail_at = -1.0;
}
// Keep the original session registration and run the same cleanup on a world-only reset.
SESSION_STATE("social.meter_tasks", nullptr, reset_meter_tasks, [] { return g_meter.held(); });
WORLD_STATE("social.meter_world", nullptr, reset_meter_tasks, [] { return g_meter.held(); });

// BUG-1058: meter_tick marked the meter open for the engaged animal when it queued the open; a task that found no meter
// window (meter_ui null) dropped the open and the meter never came for that social game. Now only the task's real open
// marks it (the queue's own check keeps a second open away meanwhile); a missed open is queued again after
// kMeterRetry s. `coop.fix social.meter_retry off`: marked at the queue (0.7.13)
static bool g_meter_retry_fix = true;
COOP_FIX("social.meter_retry", "BUG-1058", g_meter_retry_fix, "creature: a guest's social meter opens also when the first try found no meter window");
constexpr double kMeterRetry = 0.25;
static double g_meter_missed_at;
static unsigned g_meter_missed, g_meter_test_null; // (tests: meter tasks that find no meter window)
static void meter_redraw_bars(void* m)
{
    if (!m || !a_LayoutFindWin || !skg::readable((uint8_t*)m + 0xC, 0x18))
        return;
    void* bar_win = thiscall<void*>(a_LayoutFindWin, (uint8_t*)m + 0xC, 0x0562BD40u, true);
    if (!bar_win || !skg::readable(bar_win, 4))
        return;
    void** vt = *(void***)bar_win;
    if (vt && skg::readable(vt, 0x94) && vt[0x90 / 4])
        vcall<void>(bar_win, 0x90 / 4);
}

// BUG-1841: SocialMeter::Paint (0xE333B2-0xE333C6) skips arc drawing and blits a stale cached render target
// whenever bar.pos == bar.hi and *(void**)(bar + 0xA0) != nullptr (+0x144 bar 0, +0x1E8 bar 1). Release and
// zero both cached RTs before meter_redraw_bars so Rounds 2+ visibly redraw the new segments.
static void meter_clear_bar_cache(void* m)
{
    if (!m)
        return;
    for (uintptr_t off : {uintptr_t(0x144), uintptr_t(0x1E8)}) {
        if (skg::readable((uint8_t*)m + off, 4)) {
            void*& rt = *(void**)((uint8_t*)m + off);
            if (rt && skg::readable(rt, 4)) {
                void** vt = *(void***)rt;
                if (vt && skg::readable(vt, 8) && vt[1]) {
                    void* p = rt;
                    rt = nullptr;
                    vcall<uint32_t>(p, 1); // Release (vt+0x04)
                }
            }
        }
    }
}

static void meter_finish_active_anim(void* m)
{
    if (!g_meter.anim.active || !m) {
        g_meter.anim = MeterAnim{};
        return;
    }
    const uint8_t mask = g_meter.anim.bar_mask ? g_meter.anim.bar_mask : 0x3u;
    for (int bar = 0; bar < 2; bar++) {
        if ((mask & (1u << bar)) == 0)
            continue;
        if (a_MeterBar)
            thiscall<void>(a_MeterBar, m, bar, 1.0f);
        if (a_MeterEndStep)
            thiscall<void>(a_MeterEndStep, m, bar);
    }
    g_meter.anim = MeterAnim{};
}

static void meter_push_arc(void* m, float target_frac, bool instant = false, bool finish_on_done = false,
                           uint8_t bar_mask = 0x3, uint8_t win_rel = 0)
{
    float clamped = std::clamp(target_frac, 0.0f, 1.0f);
    if (g_meter_arc_fix && a_MeterAddSeg) {
        meter_finish_active_anim(m);
        const uint8_t eff_mask = g_meter_polish_fix ? (bar_mask & 0x3u) : 0x3u;
        if (eff_mask == 0)
            return;
        uint8_t anim_mask = 0;
        bool any_pushed = false;
        if (g_meter_polish_fix) {
            for (int bar = 0; bar < 2; bar++) {
                if ((eff_mask & (1u << bar)) == 0)
                    continue;
                float& drawn = (bar == 0) ? g_meter_drawn_bar0 : g_meter_drawn_bar1;
                float bar_delta = social_logic::meter_bar_delta(g_social_sync_fix, drawn, clamped);
                if (bar_delta <= 0.0f)
                    continue;
                thiscall<void>(a_MeterAddSeg, m, bar, 1, 0.0f, 0.0f, bar_delta, 0xFF7BCC76u, 1);
                if (!instant && a_MeterBar && a_MeterEndStep) {
                    thiscall<void>(a_MeterBar, m, bar, 0.0f);
                    anim_mask |= (uint8_t)(1u << bar);
                } else {
                    if (a_MeterBar)
                        thiscall<void>(a_MeterBar, m, bar, 1.0f);
                    if (a_MeterEndStep)
                        thiscall<void>(a_MeterEndStep, m, bar);
                }
                drawn = clamped;
                any_pushed = true;
            }
            if (any_pushed) {
                g_meter_drawn_frac = std::max(g_meter_drawn_bar0, g_meter_drawn_bar1);
                if (anim_mask != 0)
                    g_meter.anim = {true, finish_on_done, g_meter_npc, H->time_seconds(),
                                    finish_on_done ? 0.6 : social_logic::kMeterFillS, anim_mask, win_rel};
                g_meter_segs++;
                meter_clear_bar_cache(m);
                meter_redraw_bars(m);
            }
            return;
        }
        float bar_delta = social_logic::meter_bar_delta(g_social_sync_fix, g_meter_drawn_frac, clamped);
        if (bar_delta > 0.0f) {
            if (!instant && a_MeterBar && a_MeterEndStep) {
                for (int bar = 0; bar < 2; bar++) {
                    thiscall<void>(a_MeterAddSeg, m, bar, 1, 0.0f, 0.0f, bar_delta, 0xFF7BCC76u, 1);
                    thiscall<void>(a_MeterBar, m, bar, 0.0f);
                }
                g_meter.anim = {true, finish_on_done, g_meter_npc, H->time_seconds(),
                                finish_on_done ? 0.6 : social_logic::kMeterFillS, 0x3u, win_rel};
            } else {
                for (int bar = 0; bar < 2; bar++) {
                    thiscall<void>(a_MeterAddSeg, m, bar, 1, 0.0f, 0.0f, bar_delta, 0xFF7BCC76u, 1);
                    if (a_MeterBar)
                        thiscall<void>(a_MeterBar, m, bar, 1.0f);
                    if (a_MeterEndStep)
                        thiscall<void>(a_MeterEndStep, m, bar);
                }
            }
            g_meter_drawn_frac = clamped;
            g_meter_drawn_bar0 = clamped;
            g_meter_drawn_bar1 = clamped;
            g_meter_segs++;
            meter_clear_bar_cache(m);
            meter_redraw_bars(m);
        }
        return;
    }
    if (a_MeterBar)
        thiscall<void>(a_MeterBar, m, 0, clamped);
}

static void meter_run(void*) // outside the frame: the meter is UI
{
    auto v = std::move(g_meter.tasks);
    g_meter.tasks.clear();
    auto allowed = [](const MeterTask& t) {
        return t.can_run(game::world_epoch(), game::in_creature_stage(), game::leaving_stage());
    };
    if (std::none_of(v.begin(), v.end(), allowed))
        return;
    void* m = meter_ui();
    if (g_meter_test_null && m) { // tests (BUG-1058): as if the meter window were not there yet
        g_meter_test_null--;
        m = nullptr;
    }
    if (!m && !v.empty()) {
        g_meter_missed++;
        g_meter_missed_at = H->time_seconds();
    }
    for (auto& t : v) {
        if (!m || !a_MeterVisible)
            break;
        if (!allowed(t))
            continue;
        void* px = t.op != 3 && t.npc >= 0 ? npc::proxy((uint16_t)t.npc) : nullptr;
        if (t.op == 0 && px && a_MeterReset && a_MeterRounds && a_MeterFace) {
            g_meter.anim = MeterAnim{};
            thiscall<void>(a_MeterReset, m);
            thiscall<void>(a_MeterVisible, m, 0);
            thiscall<void>(a_MeterRounds, m, t.rounds);
            thiscall<void>(a_MeterFace, m, relation_to(px));
            thiscall<void>(a_MeterVisible, m, 1);
            g_meter_npc = t.npc;
            g_meter_frac = 0;
            g_meter_bar0_frac = 0;
            g_meter_drawn_frac = 0;
            g_meter_drawn_bar0 = 0;
            g_meter_drawn_bar1 = 0;
            g_meter_won_at = -1;
            g_meter_fail_at = -1;
            g_meter_opened++;
        } else if (t.op == 1 && t.npc == g_meter_npc && (a_MeterBar || a_MeterAddSeg)) {
            g_meter_fail_at = -1;
            meter_push_arc(m, t.frac, false, false, t.bar_mask, 0);
            if (!g_meter_polish_fix || (t.bar_mask & 0x2u))
                g_meter_frac = std::max(g_meter_frac, t.frac);
            if (g_meter_polish_fix && (t.bar_mask & 0x1u))
                g_meter_bar0_frac = std::max(g_meter_bar0_frac, t.frac);
            g_meter_bars++;
        } else if (t.op == 2 && t.npc == g_meter_npc) {
            g_meter_vis_at_win = meter_visible(m);
            g_meter_won_at = g_meter_sample_at = H->time_seconds();
            g_meter_fail_at = -1;
            g_meter_vis_after_win = -1;
            bool defer_finish = false;
            const bool both_full = g_meter_polish_fix ? (g_meter_drawn_bar0 >= 0.999f && g_meter_drawn_bar1 >= 0.999f)
                                                      : (g_meter_drawn_frac >= 0.999f);
            if (g_meter_hold_fix && g_meter.anim.active && g_meter.anim.npc == g_meter_npc && both_full) {
                // BUG-2026: final round segment is already smoothly animating; defer Finish/Face until it reaches 1.0.
                g_meter.anim.finish_on_done = true;
                g_meter.anim.win_rel = t.win_rel;
                defer_finish = true;
            } else if (g_meter_hold_fix) {
                meter_push_arc(m, 1.0f, false, true, 0x3u, t.win_rel);
                defer_finish = g_meter.anim.active;
            } else {
                meter_push_arc(m, 1.0f, true, false, 0x3u, t.win_rel);
            }
            g_meter_frac = 1;
            g_meter_bar0_frac = 1;
            if (!defer_finish) {
                if (a_MeterFinish)
                    thiscall<void>(a_MeterFinish, m);
                int face_rel = social_logic::effective_win_relation(g_meter_polish_fix, t.win_rel, px ? relation_to(px) : 0);
                if (a_MeterFace && face_rel >= 1 && face_rel <= 6)
                    thiscall<void>(a_MeterFace, m, face_rel);
                meter_clear_bar_cache(m);
                meter_redraw_bars(m);
            }
            // the win's message, as CreatureSocialSuccess posts it ({avatar, the creature, 0}): the
            // handler rolls the species' part reward (coop.cpp h_StageMsg gives a proxy a blank +0xE84).
            // BUG-1712 (CRE-16): skip 0x60B4123 on pack recruitment (CreatureSocialMode == 4) to match native 0x00D9BCA3.
            void* av = game::avatar();
            if (t.post_win_msg && px && av && a_StrategyGet && a_ExecuteAction)
                if (void* st = cdecl_call<void*>(a_StrategyGet)) {
                    void* msg[3] = {av, px, nullptr};
                    thiscall<void>(a_ExecuteAction, st, 0x60B4123u, (void*)msg);
                    g_win_msgs++;
                }
        } else if (t.op == 3) {
            g_meter.anim = MeterAnim{};
            thiscall<void>(a_MeterVisible, m, 0);
            if (g_meter_npc == t.npc)
                g_meter_npc = -1;
            g_meter_frac = 0;
            g_meter_bar0_frac = 0;
            g_meter_drawn_frac = 0;
            g_meter_drawn_bar0 = 0;
            g_meter_drawn_bar1 = 0;
            g_meter_won_at = -1;
            g_meter_fail_at = -1;
            g_meter_closed++;
        } else if (t.op == 4 && g_meter.anim.active && t.npc == g_meter_npc) {
            float prog = std::clamp(t.frac, 0.0f, 1.0f);
            const uint8_t mask = g_meter.anim.bar_mask ? g_meter.anim.bar_mask : 0x3u;
            for (int bar = 0; bar < 2; bar++) {
                if ((mask & (1u << bar)) == 0)
                    continue;
                if (a_MeterBar)
                    thiscall<void>(a_MeterBar, m, bar, prog);
            }
            if (prog >= 1.0f) {
                for (int bar = 0; bar < 2; bar++) {
                    if ((mask & (1u << bar)) == 0)
                        continue;
                    if (a_MeterEndStep)
                        thiscall<void>(a_MeterEndStep, m, bar);
                }
                bool do_finish = g_meter.anim.finish_on_done;
                uint8_t anim_rel = g_meter.anim.win_rel;
                g_meter.anim = MeterAnim{};
                if (do_finish) {
                    if (a_MeterFinish)
                        thiscall<void>(a_MeterFinish, m);
                    int face_rel = social_logic::effective_win_relation(g_meter_polish_fix, anim_rel, px ? relation_to(px) : 0);
                    if (a_MeterFace && face_rel >= 1 && face_rel <= 6)
                        thiscall<void>(a_MeterFace, m, face_rel);
                }
            }
            meter_clear_bar_cache(m);
            meter_redraw_bars(m);
        } else if (t.op == 5 && t.npc == g_meter_npc) {
            // BUG-2036: animate both social meter bars draining back to 0 on failure (matching 0xD9AFC1/0xD9AFDD),
            // then hold ~0.85 s in meter_tick() before hiding.
            meter_finish_active_anim(m);
            g_meter_won_at = -1;
            g_meter_fail_at = H->time_seconds();
            if (g_meter_polish_fix && a_MeterFailDrain) {
                thiscall<void>(a_MeterFailDrain, m, 1, 0.5f, 0.0f);
                thiscall<void>(a_MeterFailDrain, m, 0, 0.5f, 0.0f);
                meter_clear_bar_cache(m);
                meter_redraw_bars(m);
            }
            g_meter_frac = 0;
            g_meter_bar0_frac = 0;
            g_meter_drawn_frac = 0;
            g_meter_drawn_bar0 = 0;
            g_meter_drawn_bar1 = 0;
        }
    }
}

static void meter_task(int op, int npc_id, float frac, int rounds, bool post_win_msg, uint8_t bar_mask,
                       uint8_t win_rel)
{
    if (g_meter.tasks.empty())
        H->run_outside_frame(meter_run, nullptr);
    g_meter.tasks.push_back({op, npc_id, frac, rounds, post_win_msg, bar_mask, win_rel, game::world_epoch()});
}

// BUG-0808: a guest that left (or lost the host) in the middle of a social game kept the game's meter (face and bar) on
// its screen in its single-player game: meter_tick closes it, and it runs only in a session. Now on_session_end queues
// the close (outside the frame). `coop.fix social.meter_end off`: left open (0.7.11).
static bool g_meter_end_fix = true;
COOP_FIX("social.meter_end", "BUG-0808", g_meter_end_fix, "creature: the social meter of a guest's open social game is hidden when the session ends");

// BUG-1859 (P1-4): clear kWinHold state and force SocialMeter_Reset on any new engagement (even same id)
static void reset_meter_for_new_engage(int id)
{
    if (g_meter_won_at >= 0 || g_meter_fail_at >= 0 || g_meter_npc == id || meter_target_npc() == id) {
        g_meter_won_at = -1;
        g_meter_fail_at = -1;
        g_meter_frac = 0.f;
        g_meter_bar0_frac = 0.f;
        g_meter_drawn_frac = 0.f;
        g_meter_drawn_bar0 = 0.f;
        g_meter_drawn_bar1 = 0.f;
        g_meter.anim = MeterAnim{};
        g_meter_force_reset = true;
    }
}

// guest, every frame: the meter follows the engagement
static void meter_tick()
{
    const double now = H->time_seconds();
    if (g_meter.anim.active && g_meter_npc >= 0 && g_meter.anim.npc == g_meter_npc) {
        float prog = social_logic::meter_anim_t(now, g_meter.anim.start_at, g_meter.anim.duration);
        bool has_step = false;
        for (const auto& t : g_meter.tasks)
            if (t.op == 4 && t.npc == g_meter_npc) {
                has_step = true;
                break;
            }
        if (!has_step)
            meter_task(4, g_meter_npc, prog);
    }
    if (g_meter_sample_at >= 0 && now - g_meter_sample_at >= kWinSample) {
        if (void* m = meter_ui()) // (tests, BUG-1515: the game's own byte, either switch)
            g_meter_vis_after_win = meter_visible(m);
        g_meter_sample_at = -1;
    }
    if (g_engaged >= 0) {
        void* m = meter_ui();
        bool vis = m && meter_visible(m) == 1;
        bool target_diff = (g_engaged != meter_target_npc());
        bool hold_same = (g_meter_npc == g_engaged && (g_meter_won_at >= 0 || g_meter_fail_at >= 0));
        // BUG-1859 (P0-3): reopen meter if Spore hid or recreated it while this engagement is still active
        bool hidden_reopen = (!target_diff && !hold_same && g_meter_npc == g_engaged && !vis &&
                              !social_logic::meter_has_pending_open(g_meter.tasks, g_engaged) &&
                              now - g_meter_reopen_at >= kMeterRetry);
        if (target_diff || hold_same || g_meter_force_reset || hidden_reopen) {
            void* px = npc::proxy((uint16_t)g_engaged);
            if (g_meter_retry_fix && now - g_meter_missed_at < kMeterRetry)
                return; // (BUG-1058: a missed open, tried again shortly)
            if (px && proxy_sociable_now(px)) {
                bool fresh = target_diff || hold_same || g_meter_force_reset;
                float prev_frac = (!fresh && g_meter_won_at < 0 && g_meter_fail_at < 0) ? g_meter_frac : 0.f;
                float prev_b0 = (!fresh && g_meter_won_at < 0 && g_meter_fail_at < 0) ? g_meter_bar0_frac : 0.f;
                g_meter_force_reset = false;
                if (hold_same) {
                    g_meter_won_at = -1;
                    g_meter_fail_at = -1;
                    g_meter_frac = 0.f;
                    g_meter_bar0_frac = 0.f;
                    g_meter_drawn_frac = 0.f;
                    g_meter_drawn_bar0 = 0.f;
                    g_meter_drawn_bar1 = 0.f;
                }
                if (hidden_reopen)
                    g_meter_reopen_at = now;
                meter_task(0, g_engaged, 0, rounds_needed(px));
                if (g_meter_polish_fix) {
                    if (prev_b0 > 0.005f)
                        meter_task(1, g_engaged, prev_b0, 1, true, 0x1u);
                    if (prev_frac > 0.005f)
                        meter_task(1, g_engaged, prev_frac, 1, true, 0x2u);
                } else if (prev_frac > 0.005f) {
                    meter_task(1, g_engaged, prev_frac);
                }
            } else {
                return;
            }
            if (!g_meter_retry_fix)
                g_meter_npc = g_engaged; // (0.7.13: marked before the task opened it)
        }
    } else if (g_engaged < 0 && g_meter_npc >= 0 && g_meter.tasks.empty()) {
        if (!social_logic::meter_close_due(g_meter_hold_fix, g_meter_won_at, now, kWinHold) ||
            !social_logic::meter_fail_close_due(g_meter_polish_fix, g_meter_fail_at, now, social_logic::kFailHoldS))
            return; // (BUG-1515: win finish plays; BUG-2036: fail drain plays)
        meter_task(3, g_meter_npc);
    }
}

void debug_meter_null(unsigned n) { g_meter_test_null = n; } // tests (BUG-1058)

std::string meter_dump() // tests: the game's meter object as the guest's screen has it
{
    void* m = meter_ui();
    char b[512];
    if (!m)
        return "meter: none\n";
    uint8_t* u = (uint8_t*)m;
    // bar i: lo +0x90+(i+1)*0xA4, pos +0x94+.., hi +0x98+.. (SetBar 0xE31990); segments vector at +0xA4/+0xA8 (stride 0x14)
    float lo = *(float*)(u + 0x134), pos = *(float*)(u + 0x138), hi = *(float*)(u + 0x13C);
    float frac = hi != lo ? (pos - lo) / (hi - lo) : 0;
    uintptr_t s0b = *(uintptr_t*)(u + 0xA4), s0e = *(uintptr_t*)(u + 0xA8);
    uintptr_t s1b = *(uintptr_t*)(u + 0x148), s1e = *(uintptr_t*)(u + 0x14C);
    int seg0 = (s0e >= s0b && (s0e - s0b) <= 64 * 0x14) ? (int)((s0e - s0b) / 0x14) : -1;
    int seg1 = (s1e >= s1b && (s1e - s1b) <= 64 * 0x14) ? (int)((s1e - s1b) / 0x14) : -1;
    snprintf(b, sizeof b,
             "meter: ui=%p visible=%d visible_at_win=%d raw=%.3f/%.3f/%.3f full=%d rounds=%d bar0=%.2f open_for=%d opened=%u bars=%u segs=%u seg_cnt=%d/%d drawn=%.2f closed=%u win_msgs=%u stage_win_msgs=%u "
             "frac_set=%.2f missed=%u visible_after_win=%d\n",
             m, meter_visible(m), g_meter_vis_at_win, lo, pos, hi, (int)u[0x26], *(int*)(u + 0x44), frac, g_meter_npc, g_meter_opened, g_meter_bars, g_meter_segs, seg0, seg1, g_meter_drawn_frac, g_meter_closed, g_win_msgs,
             g_stage_msg_win, g_meter_frac, g_meter_missed, g_meter_vis_after_win);
    return b;
}

// BUG-0021: in the social stance (GetAbilityMode 0) a guest's key 1 next to the Kook it was impressing (and the click
// that engages one) sent a hit now and then (coop_creature_social_ally.py: `hits_sent` +1 with the stance 0 before and after the key; the host
// applied it, the Kook died and the species lost its impressions: (4, 2) -> (1, 0, killed 1), no ally). A player in
// the social stance cannot attack: such a hit is not sent.
static uint32_t g_social_hits_dropped = 0;


bool drop_social_hit(uint16_t proxy_id)
{
    // any proxy: the click that engages a Kook sent a hit too (before any social act, lab 20261101-151116 #3).
    // Test hits (`coop.npc hit`, npc::debug_hit) pass: they are no input of the player
    if (npc::test_hit_now() || !a_AbilityMode || cdecl_call<int>(a_AbilityMode) != 0)
        return false;
    if (g_social_hits_dropped++ < 5)
        H->log(M, SK_INFO, "social: a hit of the avatar on npc %u in the social stance is not sent (engaged %d)", proxy_id,
               g_engaged);
    return true;
}

bool suppress_proxy_anim(uint16_t proxy_id, double now)
{
    return social_logic::should_suppress_proxy_anim(g_social_sync_fix, is_guest(), g_engaged, proxy_id, now,
                                                    g_engaged_at, g_prompt_at, kEngageTime);
}

static void guest_tick(double now)
{
    // BUG-1712 (CRE-17) / BUG-1859 (P1-5): cancel stale g_engaged / SocialMeter on dead corpse, KO, combat stance,
    // walking out of range, host away, timeout, or explicit target switch to another creature.
    if (g_engaged >= 0) {
        void* av = game::avatar();
        void* px = npc::proxy((uint16_t)g_engaged);
        const int mode = a_AbilityMode ? cdecl_call<int>(a_AbilityMode) : -1;
        if (mode == 0)
            g_engaged_saw_social_stance = true;
        const int cur_tid = avatar_target_proxy_id(av);
        const bool gone_or_dead = host_away() || now - g_engaged_at > kEngageTime || revive::down() ||
            social_logic::lost_target(px != nullptr, px && game::is_dead(px),
                                      !px && npc::respawn_pending((uint16_t)g_engaged), g_engaged, cur_tid);
        const bool too_far = av && px && net::dist(game::position(av), game::position(px)) > kActRange + 6.f;
        const bool combat_sw = (mode == 1) && (g_engaged_from_game || g_engaged_saw_social_stance);
        const bool switched_other = (cur_tid >= 0 && cur_tid != g_engaged);
        if (gone_or_dead || too_far || combat_sw) {
            int prev = g_engaged;
            clear_guest_engaged(!switched_other, !host_away());
            if (meter_target_npc() == prev)
                meter_task(3, prev);
        }
    }
    meter_tick();
    // the stance: GetAbilityMode 0 social, 1 combat
    bool social_stance = a_AbilityMode && cdecl_call<int>(a_AbilityMode) == 0;
    // BUG-1990: if Guest clicked a wild proxy from > 24 m in social stance, fire K_PRE_ENGAGE once walking into 24 m.
    if (g_pending_pre_engage_npc >= 0) {
        void* av = game::avatar();
        void* px = npc::proxy((uint16_t)g_pending_pre_engage_npc);
        if (!social_stance || host_away() || revive::down() || now >= g_pending_pre_engage_until || !av || !px ||
            game::is_dead(px) || avatar_target_proxy_id(av) != g_pending_pre_engage_npc) {
            g_pending_pre_engage_npc = -1;
        } else if (net::dist(game::position(av), game::position(px)) <= 24.0f) {
            uint16_t pid = (uint16_t)g_pending_pre_engage_npc;
            g_pending_pre_engage_npc = -1;
            send_pre_engage(pid);
        }
    }
    bool on = g_engaged >= 0 && social_stance && !revive::down() && !(C.blocked && C.blocked()); // BUG-1685
    // BUG-0149: bit 0 of GetAsyncKeyState ("pressed since the last call") also counts a digit typed
    // in another window: it is taken only while the game was in front since the last poll
    HWND gw = H->game_window ? (HWND)H->game_window() : nullptr;
    bool front = !gw || GetForegroundWindow() == gw;
    static bool s_was_front = true;
    SHORT mask = front && s_was_front ? 0x8001 : 0x8000;
    if (!front)
        on = false;
    s_was_front = front;
    // BUG-0713 (class BUG-0429): a digit the game window took from its queue (mouse.h); a tap between two polls is
    // not missed and a digit typed in another program never counts (input.window off: the polling above)
    static uint32_t s_seen[4] = {mouse::key_presses('1'), mouse::key_presses('2'), mouse::key_presses('3'),
                                 mouse::key_presses('4')};
    for (int k = 0; k < 4; k++) {
        bool press = mouse::key_pressed('1' + k, s_seen[k]);
        if (mouse::g_window_input) {
            if (press && on && now - g_last_act >= 0.5)
                act(k);
            continue;
        }
        SHORT st = GetAsyncKeyState('1' + k); // bit 0: pressed since the last call (a short tap)
        bool down = (st & mask) != 0;
        if (down && !g_keys[k] && on && now - g_last_act >= 0.5) // (the bar's hook may have sent it)
            act(k);
        g_keys[k] = down;
    }
    // BUG-1842: execute queued single short retry once the finishing social ability clears ([av+0xE8C] == -1)
    if (g_retry.index >= 0) {
        if (!g_retry.pending(g_engaged, g_prompt_round, now)) {
            g_retry = {};
        } else if (social_stance && !revive::down() && !(C.blocked && C.blocked()) && now - g_last_act >= 0.5) {
            void* av = game::avatar();
            if (av && skg::readable((uint8_t*)av + 0xE8C, 4) && game::ability_in_use(av) == -1) {
                auto retry = g_retry;
                g_retry = {};
                act_index(retry.index, &retry);
            }
        }
    }
}

// ------------------------------------------------------------------ host: the guests' games
struct Prompt {
    uint32_t type, key; // the ability's +8 and +0x10 (what an answer must match)
    float points;       // +0x3C, rounded as SocialPropose sums them
    uint32_t anim;      // the ability's first animation (cCreatureAbility::GetAnimationID(0))
};
struct Game {
    int rounds = 0;
    double last = 0;
    // BUG-0525: the prompt list of this game
    std::vector<Prompt> prompts;
    int idx = -1;          // the prompt open now (-1: before the first)
    bool answered = true;  // the open prompt got its answer (or none is open)
    double prompt_at = 0, next_at = 0;
    double next_max_at = 0;   // BUG-1842: upper bound when waiting for puppet [pup+0xE8C] == -1
    bool wait_pup_idle = false;
    float score = 0, needed = 0;
    bool recruit = false; // BUG-1256
    net::Vec3 anchor{};   // BUG-1561: NPC position at engagement so it stays in range
    bool has_anchor = false;
    float start_hp = 0.f;     // BUG-1843: abort social game immediately if NPC takes damage
    game::LiveRef ref{};      // BUG-1842/1843: live creature ref for fast AI-pause matching
    bool finishing = false;        // BUG-1843: won; keep AI paused until pending_task finishes ApplyEvent(3)
    bool finished_applied = false; // BUG-1984: true once apply_success ran (allow immediate recruit re-engage)
    double finish_until = 0;
    uint16_t seq = 0;              // BUG-1984: guest engagement sequence echoed on K_RESULT
};
struct PreHold {
    double until = 0;
    net::Vec3 anchor{};
    float start_hp = 0.f;
    game::LiveRef ref{};
};
static std::map<std::pair<uint8_t, uint16_t>, Game> g_games;
static std::map<uint8_t, std::pair<uint16_t, PreHold>> g_pre_holds; // BUG-1842: host per-guest 4 s soft pre-engage hold
static uint32_t g_acts_in = 0, g_impressed = 0, g_refused = 0;
// BUG-0831 (class BUG-0422): a guest that left in the middle of a social game left the host's NPC performing its prompts
// and, after the prompt list, the fail reaction (up to 60 s); a newcomer under the same id got that game's lines and
// result. The games of a player who leaves or joins are dropped (player_life, BUG-0831).
static uint32_t g_games_forgotten = 0;
static size_t games_of(uint8_t id)
{
    size_t n = 0;
    for (auto& [k, g] : g_games)
        n += k.first == id;
    return n;
}
// BUG-1553: per-player impressed tracking in Creature Rivals so one player impressing a wild creature
// does not block rivals from impressing that same creature.
static creature_rivals_logic::PerPlayerImpressed g_rivals_impressed;

struct Pending { // applied outside the frame (the result refreshes the creature UI)
    uint8_t player;
    uint16_t npc;
    bool recruit = false; // BUG-1256
    uint16_t seq = 0;     // BUG-1984
};
static std::vector<Pending> g_pending;
// BUG-1055 / BUG-1715 (CRE-36): clear pending social successes on BOTH session end and world change
LIFECYCLE_STATE("social.pending", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { g_pending.clear(); },
                []() -> size_t { return g_pending.size(); });

static void on_social_player_event(const lifecycle::Ctx& c)
{
    if (c.event == lifecycle::kPlayerLeave) {
        g_solo_pending.forget_player(c.player);
        g_solo_windows.forget_player(c.player);
        g_species_caps.forget(c.player);
        g_slots.on_leave(c.player);
    } else if (c.event == lifecycle::kPlayerJoin) {
        g_solo_pending.forget_player(c.player);
        g_solo_windows.forget_player(c.player);
        g_species_caps.forget(c.player);
        g_slots.on_join(c.player, c.join_serial);
    }
}
LIFECYCLE_HOOK("social.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -55, on_social_player_event, false);

PLAYER_STATE(
    "social.games",
    [](uint8_t id) {
        g_guest_pack_cap.erase(id);
        g_rivals_impressed.forget_player(id);
        g_pre_holds.erase(id);
        std::erase_if(g_pending, [id](const Pending& p) { return p.player == id; });
        g_solo_pending.forget_player(id);
        g_solo_windows.forget_player(id);
        g_species_caps.forget(id);
        g_slots.on_leave(id);
        for (auto it = g_solo_dedup.begin(); it != g_solo_dedup.end();)
            it = (std::get<0>(*it) == id) ? g_solo_dedup.erase(it) : std::next(it);
        for (auto it = g_games.begin(); it != g_games.end();)
            if (it->first.first == id) {
                it = g_games.erase(it);
                g_games_forgotten++;
            } else
                ++it;
    },
    [](uint8_t id) -> size_t {
        size_t n = games_of(id) + g_solo_pending.held_for(id);
        for (const auto& p : g_pending)
            n += (p.player == id);
        return n;
    });

static uint8_t guest_social_player_of(void* c)
{
    if (!c || !is_host() || !C.sess || !C.sess->connected() || !game::in_creature_stage())
        return 0;
    if (g_games.empty() && g_pre_holds.empty())
        return 0;
    const uint32_t ser = game::object_serial(c);
    if (!ser)
        return 0;
    const double now = H ? H->time_seconds() : 0.0;
    for (const auto& [k, g] : g_games) {
        if (g.ref.p != c || g.ref.serial != ser)
            continue;
        if (g.finishing ? (now < g.finish_until) : (now - g.last <= kEngageTime))
            return k.first;
    }
    for (const auto& [from, entry] : g_pre_holds) {
        const PreHold& ph = entry.second;
        if (ph.ref.p == c && ph.ref.serial == ser && now < ph.until)
            return from;
    }
    return 0;
}

bool is_guest_social_npc(void* c) { return guest_social_player_of(c) != 0; }

bool is_guest_engaged_proxy(void* c)
{
    if (!c || !is_guest() || g_engaged < 0 || !game::in_creature_stage())
        return false;
    return npc::proxy((uint16_t)g_engaged) == c;
}

static uint32_t guest_social_species_mask(uint32_t sp_inst)
{
    if (!sp_inst || !is_host() || !C.sess || !C.sess->connected() || !game::in_creature_stage())
        return 0u;
    if (g_games.empty() && g_pre_holds.empty())
        return 0u;
    const double now = H ? H->time_seconds() : 0.0;
    uint32_t mask = 0u;
    for (const auto& [k, g] : g_games) {
        if (g.finishing ? (now >= g.finish_until) : (now - g.last > kEngageTime))
            continue;
        void* hc = game::live(g.ref);
        if (hc && game::species_instance(hc) == sp_inst && k.first < 32u)
            mask |= (1u << k.first);
    }
    for (const auto& [from, entry] : g_pre_holds) {
        const PreHold& ph = entry.second;
        if (now >= ph.until)
            continue;
        void* hc = game::live(ph.ref);
        if (hc && game::species_instance(hc) == sp_inst && from < 32u)
            mask |= (1u << from);
    }
    return mask;
}

// P1-15: Verified EP1 cCreatureBase::CanHunt at VA 0x00C03010 (SporeBin 0x00C02EB0 + 0x160;
// __thiscall uint8_t(void* self, void* target), ret 4 at 0x00C0301D/0x00C03092/0x00C030B7).
// Prologue: 56 8B F1 E8 C8 88 00 00 84 C0 75 04 5E C2 04 00.
static uintptr_t resolve_can_hunt()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00C03010u);
    static constexpr uint8_t kPrologue[16] = {0x56, 0x8B, 0xF1, 0xE8, 0xC8, 0x88, 0x00, 0x00,
                                              0x84, 0xC0, 0x75, 0x04, 0x5E, 0xC2, 0x04, 0x00};
    if (!a || !skg::readable((const void*)a, sizeof kPrologue) ||
        memcmp((const void*)a, kPrologue, sizeof kPrologue) != 0)
        return 0;
    return a;
}

static uint8_t SK_THISCALL h_CanHunt(void* self, void* target)
{
    if (is_host() && game::in_creature_stage() && self && target && (!g_games.empty() || !g_pre_holds.empty()) &&
        skg::readable(self, game::kFlagsOff + 4) && skg::readable(target, game::kSpeciesKeyOff + 4)) {
        bool is_player_or_pack = ((field<uint32_t>(self, game::kFlagsOff) & 0x100u) != 0) ||
                                 (game::avatar_herd() && game::herd_of(self) == game::avatar_herd()) ||
                                 (creature_rivals::active() &&
                                  creature_rivals::creature_family_owner(self) < rivals::kMaxPlayers);
        if (!is_player_or_pack && skg::readable(self, 4)) {
            void** vt = *(void***)self;
            if (vt && skg::readable(vt, 0xD4) && vt[0xD0 / 4])
                is_player_or_pack = vcall<bool>(self, 0xD0 / 4);
        }
        if (is_player_or_pack) {
            const uint8_t exact_player = guest_social_player_of(target);
            const bool exact = (exact_player != 0);
            const uint32_t sp_mask = (exact && exact_player < 32u)
                                         ? (1u << exact_player)
                                         : guest_social_species_mask(game::species_instance(target));
            uint8_t hunter_owner = 255;
            const bool crivals = creature_rivals::active();
            if (crivals) {
                const uint8_t po = npc::pack_owner_of_creature(self);
                hunter_owner = (po < rivals::kMaxPlayers) ? po : creature_rivals::creature_family_owner(self);
            }
            if (social_logic::should_suppress_can_hunt(true, true, true, exact, sp_mask, crivals, hunter_owner)) {
                g_can_hunt_suppressed++;
                return 0u;
            }
        }
    }
    // CC-19: in Creature Rivals on Host, native cCreatureBase::CanHunt (0x00C03010) suppresses hunting for any
    // creature with pack bit 0x100 when Host's avatar is socializing with that species. Temporarily clear 0x100
    // on Guest packmates (pack_owner in 1..7) across o_CanHunt so Host socializing never blocks rival Guests'
    // packmates; NEVER clear 0x100 on Host's own packmates (pack_owner == 0).
    if (is_host() && creature_rivals::active() && game::in_creature_stage() && self &&
        skg::readable(self, game::kFlagsOff + 4)) {
        uint32_t* fl = (uint32_t*)((uint8_t*)self + game::kFlagsOff);
        const uint8_t po = npc::pack_owner_of_creature(self);
        if (social_logic::should_unmask_pack_for_can_hunt(true, true, true, po, (*fl & 0x100u) != 0u)) {
            const bool use_ledger = game::lend_ledger_on();
            size_t mark = 0;
            if (use_ledger)
                mark = game::swap_open(game::swap_undo_or32, fl, 0x100u, "social.can_hunt_guest_pack");
            *fl &= ~0x100u;
            uint8_t r = o_CanHunt(self, target);
            *fl |= 0x100u;
            if (use_ledger)
                game::swap_close(mark, 1);
            return r;
        }
    }
    return o_CanHunt(self, target);
}

std::string games_dump()
{
    std::string out;
    char b[96];
    unsigned active_n = 0;
    for (auto& [k, g] : g_games) {
        if (g.finishing)
            continue;
        active_n++;
        snprintf(b, sizeof b, "game player=%u npc=%u idx=%d prompts=", k.first, k.second, g.idx);
        out += b;
        for (auto& p : g.prompts) {
            snprintf(b, sizeof b, "%08X,", p.anim);
            out += b;
        }
        out += "\n";
    }
    snprintf(b, sizeof b, "fail_anim=%08X games=%u forgotten=%u\n", kFailAnim, active_n, g_games_forgotten);
    return out + b;
}

static void send_progress(uint8_t to, uint16_t id, int done, int needed, uint16_t seq)
{
    net::Writer w;
    wire::creature_social::Progress{id, (uint8_t)done, (uint8_t)needed, seq}.write(w); // BUG-1990 / BUG-1999
    C.sess->send_reliable_to(to, net::MSG_SOCIAL, w);
}

static void send_result(uint16_t id, uint8_t player, bool ok, uint32_t anim, float dna, uint16_t seq,
                        uint8_t new_rel = 0)
{
    if (!C.sess)
        return;
    if (!ok && modsdk_hooks::has_hooks(SC_HOOK_CREATURE_SOCIAL_RESULT)) {
        ScEvCreatureSocialResult ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(player);
        ev.npc_net_id = static_cast<uint32_t>(id);
        ev.outcome = 0u;
        ev.reaction_anim = anim;
        ev.dna_reward = 0.f;
        if (void* c = npc::host_npc(id)) {
            const game::Key sk = game::species_key(c);
            ev.species_key = {sk.instance, sk.type, sk.group};
        }
        ev.is_host = is_host() ? 1u : 0u;
        modsdk_hooks::dispatch(SC_HOOK_CREATURE_SOCIAL_RESULT, &ev);
    }
    net::Writer w;
    wire::creature_social::Result{id, player, ok, anim, dna, seq}.write(w); // BUG-1999
    if (g_meter_polish_fix && ok && new_rel >= 1 && new_rel <= 6)
        w.u8(new_rel); // BUG-2036: optional 1-byte post-win relation tail (ignored by older clients)
    C.sess->broadcast_reliable(net::MSG_SOCIAL, w);
}


static int rounds_needed(void* npc_c)
{
    // BUG-1859 (P2-7): native SocialPropose (0x00DA44EC..0x00DA4539): tuning+0x424 rounds, +1 for adult alpha
    // (+0xB58 bit 0x1 when IsAdult [+0xB34] != 0), -1 for babies ([+0xB34] == 0, clamped >= 1).
    if (!npc_c || !skg::readable(npc_c, 0xE88))
        return 1;
    void* tuning = field<void*>(npc_c, 0xE84);
    int base = (tuning && skg::readable((uint8_t*)tuning + 0x424, 4)) ? (int)field<uint32_t>(tuning, 0x424) : 1;
    bool is_adult = field<uint32_t>(npc_c, 0xB34) != 0;
    bool is_alpha = (field<uint32_t>(npc_c, game::kFlagsOff) & 1u) != 0;
    return social_logic::social_rounds_needed(base, is_adult, is_alpha);
}

static uint32_t reaction_anim(int relation) // as the social success 0xD9BC40 picks it
{
    switch (relation) {
    case 1: return 0xF37DB906;
    case 2: case 5: return 0xD37DB8F6;
    case 3: return 0x538BF747;
    default: return 0x738BF75B;
    }
}

static int guest_pack_cap_of(uint8_t player)
{
    auto it = g_guest_pack_cap.find(player);
    return it != g_guest_pack_cap.end() ? it->second : npc::local_posse_max();
}

static bool same_species_key(void* a, void* b)
{
    if (!a || !b)
        return false;
    auto ka = game::species_key(a), kb = game::species_key(b);
    return ka.instance != 0 && ka.instance == kb.instance && ka.type == kb.type && ka.group == kb.group;
}

static bool npc_impressed_for(uint8_t player, uint16_t id, void* c)
{
    if (!c)
        return true;
    if (creature_rivals::active() && player != 0)
        return g_rivals_impressed.has(player, id, game::object_serial(c));
    return game::impressed(c);
}

// CC-15: EP1 cCreatureAnimal_IsEpic (0x00C0C240): tuning = [c+0xE84], IsEpic = *(uint8_t*)(tuning + 0x388) != 0.
static bool is_epic_creature(void* c)
{
    if (!c || !skg::readable(c, 0xE88))
        return false;
    void* tuning = field<void*>(c, 0xE84);
    return tuning && skg::readable(tuning, 0x394) && field<uint8_t>(tuning, 0x388) != 0;
}

// CC-15: when player_species_relation returns kRelNone (0) for an undiscovered wild species, fall back to
// cSpeciesArchetype default relation (tuning+0x390) without ever overriding a non-zero earned relation.
static int32_t rivals_relation_with_default(uint8_t player, void* c)
{
    if (!c)
        return 0;
    int32_t rel = creature_rivals::player_species_relation(player, game::species_instance(c));
    if (rel == 0 && skg::readable(c, 0xE88)) {
        void* tuning = field<void*>(c, 0xE84);
        if (tuning && skg::readable(tuning, 0x394)) {
            int32_t def_rel = field<int32_t>(tuning, 0x390);
            if (def_rel >= 1 && def_rel <= 5)
                rel = def_rel;
        }
    }
    return rel;
}

static bool can_impress_in_rivals(uint8_t player, void* c)
{
    if (!c || game::is_dead(c) || is_epic_creature(c))
        return false;
    if (creature_rivals::creature_family_owner(c) != 255)
        return false; // player home families cannot be impressed as wild species
    uint32_t sp = game::species_instance(c);
    if (sp == 0 || creature_rivals::is_species_extinct(sp))
        return false;
    int32_t rel = rivals_relation_with_default(player, c);
    return (!creature_rivals_logic::is_hostile_rel(rel) || has_siren_song(c)) &&
           !creature_rivals_logic::is_allied_rel(rel);
}

static int host_npc_relation(void* c, uint8_t from)
{
    if (!c)
        return 0;
    if (creature_rivals::active())
        return rivals_relation_with_default(from, c);
    void* mgr = rel_mgr();
    void* av = game::avatar();
    return (mgr && a_RelGet && av) ? thiscall<int>(a_RelGet, mgr, (uint8_t*)c + game::kSpeciesKeyOff, c, av) : 0;
}

// BUG-1843: true when c currently has Siren Song active (BT goal slot 2, 1; 0x00BCA230).
static bool has_siren_song(void* c)
{
    if (!c || !a_GoalFind || !skg::readable((uint8_t*)c + 0xB48, 4))
        return false;
    void* goals = field<void*>(c, 0xB48);
    if (!goals || !skg::readable(goals, 4))
        return false;
    return thiscall<uint32_t>(a_GoalFind, goals, 2, 1, 0, 0) != 0xFFFFFFFFu;
}

// P1-14: Keep Siren Song goal slot (2, 1) countdown timer >= 1.0 s on Host while Guest social is active
// (EP1 BT_GoalFind 0x00BCA230 returns (slot << 16) | gen; 8 slots of 0x44 bytes, float mf00 at slot+0x00,
// decremented by AddAlphaFade 0x00D85470 which only pauses while mn1d8 == 0x341BD4BE).
static void keep_siren_song_alive(void* c)
{
    if (!c || !a_GoalFind || !skg::readable((uint8_t*)c + 0xB48, 4))
        return;
    void* goals = field<void*>(c, 0xB48);
    if (!goals || !skg::readable(goals, 4))
        return;
    const uint32_t h = thiscall<uint32_t>(a_GoalFind, goals, 2, 1, 0, 0);
    if (h == 0xFFFFFFFFu)
        return;
    const uint32_t slot = h >> 16;
    if (slot >= 8u)
        return;
    uint8_t* entry = (uint8_t*)goals + slot * 0x44u;
    if (!skg::readable(entry, 0x44u) || IsBadWritePtr(entry, 4))
        return;
    if (*(const uint32_t*)(entry + 0x24) != 2u || *(const uint32_t*)(entry + 0x28) != 1u)
        return;
    float* timer = (float*)entry;
    *timer = social_logic::clamp_siren_song_timer(*timer, 1.0f);
}

// P1-14: Vanilla Siren Song 2.0x social score multiplier (verified EP1 VA 0x01582F24 at 0x00D9B112).
static float siren_song_score_mult()
{
    if (H) {
        const uintptr_t va = H->rebase(0x01582F24u);
        if (va && skg::readable((const void*)va, sizeof(float))) {
            const float m = *(const float*)va;
            if (std::isfinite(m) && m > 0.0f && m <= 10.0f)
                return m;
        }
    }
    return 2.0f;
}

// BUG-1843 / BUG-1985: clear residual combat/aggro stimuli, exit active BT_Attack (0x02D852E6) so
// [cCreatureModeStrategy + 0x24] does not stick while AI is paused, and clear combatant target.
static void clear_combat_aggro(void* c)
{
    if (!c || game::is_dead(c))
        return;
    if (game::has_bt_node(c, 0x02D852E6u))
        game::exit_bt(c);
    if (a_StimClear && skg::readable((uint8_t*)c + 0xB4C, 4)) {
        uint8_t* ai = field<uint8_t*>(c, 0xB4C);
        if (ai && skg::readable(ai + 8, 4))
            thiscall<void>(a_StimClear, ai + 8, 0x00080610u, 0u); // 0x10 | 0x200 | 0x400 | 0x80000
    }
    if (skg::readable((uint8_t*)c + 0xE7C, 4) && field<void*>(c, 0xE7C) != nullptr) {
        if (skg::readable(c, 4)) {
            void** vt = *(void***)c;
            if (vt && skg::readable(vt, 0x88) && vt[0x84 / 4])
                vcall<void>(c, 0x84 / 4, (void*)nullptr, 1, 0); // cCreatureBase::SetTarget(nullptr, 1, 0)
        }
    }
    game::stop(c);
}

static void release_finishing_game(uint8_t player, uint16_t id, bool succeeded)
{
    auto gi = g_games.find({player, id});
    if (gi == g_games.end() || !gi->second.finishing)
        return;
    if (succeeded) {
        gi->second.finished_applied = true;
        gi->second.finish_until = (H ? H->time_seconds() : 0.0) + 0.25;
    } else
        g_games.erase(gi);
}

static void flush_species_table_now(double now);

// BUG-1845: in Together mode, a Guest playing a different species from Host must not recruit or socialize as kin
// with Host's own avatar_herd / species family members.
static bool is_host_family_blocked(void* c, uint8_t from)
{
    if (creature_rivals::active() || !c || from == 0)
        return false;
    void* av = game::avatar();
    void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
    if (pup && !game::creature_listed(pup))
        pup = nullptr; // BUG-1674
    if (same_species_key(av, pup))
        return false;
    void* av_herd = game::avatar_herd();
    return (av_herd && game::herd_of(c) == av_herd) || (av && same_species_key(c, av));
}

static bool is_recruit_candidate(void* c, uint8_t from)
{
    if (!g_guest_recruit_fix || !c || game::is_dead(c) || from == 0)
        return false;
    bool allied_or_kin = false;
    if (creature_rivals::active()) {
        uint32_t sp = game::species_instance(c);
        uint8_t fam = creature_rivals::creature_family_owner(c);
        uint32_t gsp = creature_rivals::player_species_id(from);
        bool allied = creature_rivals::player_allied_with_species(from, sp);
        allied_or_kin = creature_rivals_logic::can_guest_recruit_in_rivals(from, sp, fam, gsp, allied);
    } else {
        void* av = game::avatar();
        void* mgr = rel_mgr();
        void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
        if (pup && !game::creature_listed(pup))
            pup = nullptr; // BUG-1674
        int rel = (mgr && a_RelGet && av) ? thiscall<int>(a_RelGet, mgr, (uint8_t*)c + game::kSpeciesKeyOff, c, av) : 0;
        void* av_herd = game::avatar_herd();
        // BUG-2025: allow Together Own-Species Guests to recruit non-player adult nestmates from the shared home nest.
        bool target_is_adult = !skg::readable(c, 0xB38) || field<int>(c, 0xB34) != 0;
        bool target_is_player = (c == av) || game::is_puppet(c);
        allied_or_kin = social_logic::together_guest_can_recruit_target(
            same_species_key(av, pup), av_herd && game::herd_of(c) == av_herd, same_species_key(c, av),
            same_species_key(c, pup), rel, target_is_adult, target_is_player);
    }
    return social_logic::can_recruit(g_guest_recruit_fix, allied_or_kin, game::pack_member(c),
                                     npc::pack_count_of(from), guest_pack_cap_of(from),
                                     effective_pack_cap()) == social_logic::RecruitFail::Ok;
}

// the native result of a won social game (0xD9BC40) without its meter UI: the species' impress
// event (counts, ally at the tuning's threshold), the NPC's DNA worth, the "impressed" flag, the
// NPC's reaction animation
static void apply_success(uint8_t player, uint16_t id, bool recruit, uint16_t seq = 0)
{
    if (!C.sess || !net::is_player(*C.sess, player)) {
        release_finishing_game(player, id, false);
        return;
    }
    void* c = npc::host_npc(id);
    void* mgr = rel_mgr();
    if (recruit) {
        if (!c || !g_guest_recruit_fix || game::is_dead(c) || game::pack_member(c) ||
            !npc::recruit_for_player(id, player, guest_pack_cap_of(player))) {
            release_finishing_game(player, id, false);
            g_refused++;
            send_result(id, player, false, 0, 0, seq);
            return;
        }
        clear_combat_aggro(c);
        uint32_t anim = reaction_anim(6);
        if (a_PlayReaction)
            thiscall<int>(a_PlayReaction, c, anim, 1, -1);
        g_recruited++;
        broadcast_pack();
        send_result(id, player, true, anim, 0.f, seq, 6u); // BUG-2036: allied/pack smiley face immediately
        release_finishing_game(player, id, true);
        // BUG-1712 (CRE-29): do not leak rival Guest pack recruitments across fog-of-war in Creature Rivals
        if (C.feed && (!creature_rivals::active() || rivals::allied(0, player)))
            C.feed(C.sess->name_of(player) + i18n::tr(" recruited a pack member"));
        return;
    }
    if (!c || !mgr || !a_RelEvent || game::is_dead(c) || is_epic_creature(c) || npc_impressed_for(player, id, c)) {
        release_finishing_game(player, id, false);
        g_refused++; // gone, died, epic, or impressed already meanwhile
        send_result(id, player, false, 0, 0, seq);
        return;
    }
    void* av = game::avatar();
    void* key = (uint8_t*)c + game::kSpeciesKeyOff;
    const bool crivals = creature_rivals::active();
    int rel = crivals ? rivals_relation_with_default(player, c)
                      : ((a_RelGet && av) ? thiscall<int>(a_RelGet, mgr, key, c, av) : 0); // BUG-1673: null av guard
    // BUG-1843 / VA-P1-24 / BUG-2251: ApplyEvent(3) (0xBA4B44) silently no-ops on hostile species without Siren Song;
    // guard both kRelHostile (2) and kRelPredator (5) consistently in Together and Rivals.
    const bool hostile_uncalmed =
        social_logic::social_blocked_by_hostility(g_verify_impress_progress_fix, crivals, rel, has_siren_song(c));
    if (hostile_uncalmed) {
        release_finishing_game(player, id, false);
        g_refused++;
        send_result(id, player, false, 0, 0, seq);
        return;
    }
    int mode = crivals ? 1 : social_mode(c);
    uint32_t anim = reaction_anim(rel);
    bool rivals_handled = crivals && creature_rivals::on_guest_impress(player, (const uint32_t*)key, c, 0.f);
    if (!rivals_handled) {
        bool have_rec_before = false;
        uint32_t i0 = 0;
        if (a_RelRecord) {
            uint32_t* rec_before = thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, key);
            if (rec_before && skg::readable(rec_before, 16)) {
                have_rec_before = true;
                i0 = rec_before[2];
            }
        }
        // WP-H1 (BUG-1471): the impress event's species goal (its trait progress, the alliance) is this guest's act
        actor::Scope act(player);
        // P0-08 / VA-P1-22: guard game::herd_of(c) != nullptr before ApplyEvent(3); do not substitute a
        // non-Siren-Songed sibling for a herdless Siren-Songed hostile creature.
        const bool has_herd = skg::readable(c, 0x1680) && game::herd_of(c) != nullptr;
        const bool siren = has_siren_song(c);
        void* rel_c = has_herd ? c : find_species_creature(game::species_key(c).instance);
        if (rel_c && !has_herd && siren && !has_siren_song(rel_c))
            rel_c = nullptr;
        if (rel_c) {
            thiscall<void>(a_RelEvent, mgr, 3, key, rel_c);
        } else {
            ResourceKey rk{};
            memcpy(&rk, key, sizeof rk);
            apply_species_record_fallback(mgr, 3, rk, c);
        }
        // BUG-2251: verify ApplyEvent(3) actually progressed species relation before stamping impressed / paying DNA.
        if (a_RelRecord) {
            uint32_t* rec_after = thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, key);
            const bool have_rec_after = rec_after && skg::readable(rec_after, 16);
            const uint32_t r_after = have_rec_after ? rec_after[0] : 0u;
            const uint32_t i_after = have_rec_after ? rec_after[2] : 0u;
            if (!social_logic::impress_event_progressed(g_verify_impress_progress_fix, have_rec_before, i0,
                                                        have_rec_after, r_after, i_after)) {
                release_finishing_game(player, id, false);
                g_refused++;
                send_result(id, player, false, kFailAnim, 0.f, seq);
                if (H && M)
                    H->log(M, SK_INFO,
                           "social: ApplyEvent(3) did not progress species %08X for player %u (rel=%u imp %u->%u): refused (BUG-2251)",
                           game::species_key(c).instance, (unsigned)player, r_after, i0, i_after);
                return;
            }
        }
    }
    // BUG-1843: clear residual combat/aggro stimuli and target after ApplyEvent(3) succeeds
    clear_combat_aggro(c);
    float proposed_dna = 0.f;
    if (mode != 4 && a_DnaWorth) {
        const float raw_dna = thiscall<float>(a_DnaWorth, c, 1);
        proposed_dna = social_logic::sanitize_social_dna_reward(raw_dna);
    }
    if (crivals)
        g_rivals_impressed.mark(player, id, game::object_serial(c));
    else
        game::set_impressed(c, true);
    if (a_PlayReaction)
        thiscall<int>(a_PlayReaction, c, anim, 1, -1);
    g_impressed++;
    // BUG-1984: flush MSG_SPECIES immediately BEFORE K_RESULT so Guest already sees relation == 6
    // when clicking to recruit a newly allied creature without a 250-500 ms lockout.
    if (!crivals && H)
        flush_species_table_now(H->time_seconds());
    const uint8_t post_rel = social_logic::sanitize_result_relation(host_npc_relation(c, player));
    // P1-12: Dispatch mutable SC_HOOK_CREATURE_SOCIAL_RESULT BEFORE paying Together-mode DNA so
    // authoritative settlement, result packet, and notice stay 100% consistent.
    float approved_dna = proposed_dna;
    if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_SOCIAL_RESULT)) {
        ScEvCreatureSocialResult ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(player);
        ev.npc_net_id = static_cast<uint32_t>(id);
        ev.outcome = (post_rel == 6u) ? 2u : 1u;
        ev.reaction_anim = anim;
        ev.dna_reward = approved_dna;
        const game::Key sk = game::species_key(c);
        ev.species_key = {sk.instance, sk.type, sk.group};
        ev.is_host = 1u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_CREATURE_SOCIAL_RESULT, &ev);
        if (rc == SC_HOOK_MODIFIED && std::isfinite(ev.dna_reward))
            approved_dna = social_logic::sanitize_social_dna_reward(ev.dna_reward);
    }
    float dna = 0.f;
    if (approved_dna > 0.f && approved_dna < 10000.f) {
        // BUG-1471: the game's social win adds the creature's DNA worth to the winner's social progress (0xD9BD36);
        // this replica of it paid nobody's: now the guest's own (own history) or the party's (core.trait_credit)
        history::social_win(player, approved_dna);
        if (!own_progress::active()) {
            // CC-16: in Together Own Wallet (all.shared_dna == 0), grant 100% raw spendable wallet DNA while
            // pacing the evolution bar step (matching Host social wins & Guest kills); in Shared Pool, pace pool + bar.
            dna = pay_host_together_dna(approved_dna);
        } else {
            // BUG-1469 (own progress, PR #209's social-win credit): the friend is that guest's: its raw DNA goes with
            // the result below, into its own game (the host's game pays nothing)
            dna = approved_dna;
        }
    }
    send_result(id, player, true, anim, dna, seq, post_rel); // BUG-2036: authoritative post-impress relation face
    release_finishing_game(player, id, true);
    // BUG-1712 (CRE-29): do not leak rival Guest DNA impression gains across fog-of-war in Creature Rivals
    if (C.feed && (!creature_rivals::active() || rivals::allied(0, player))) {
        char b[200];
        snprintf(b, sizeof b, i18n::tr("%s impressed a creature (+%d DNA)"), C.sess->name_of(player).c_str(),
                 (int)(dna + 0.5f));
        C.feed(b);
    }
}

static void pending_task(void*)
{
    auto v = std::move(g_pending);
    g_pending.clear();
    for (auto& p : v)
        apply_success(p.player, p.npc, p.recruit, p.seq);
}

static uint32_t ability_anim(void* a) // cCreatureAbility::GetAnimationID(0) 0x4D3D30: +0x48 vector, default 0x4330667
{
    uint32_t* b = field<uint32_t*>(a, 0x48);
    uint32_t* e = field<uint32_t*>(a, 0x4C);
    return b && e > b && !IsBadReadPtr(b, 4) ? *b : 0x4330667u;
}

// the prompts as SocialPropose picks them: rounds (rounds_needed) abilities of the NPC drawn from its species
// profile's candidates (+0x7A4, ability indices); empty when the species has none
static std::vector<Prompt> pick_prompts(void* c)
{
    std::vector<Prompt> v;
    uint8_t* sp = (uint8_t*)game::species_profile(c);
    if (!sp || IsBadReadPtr(sp + 0x7A4, 8))
        return v;
    int* p0 = *(int**)(sp + 0x7A4);
    int* p1 = *(int**)(sp + 0x7A8);
    int nc = p0 && p1 > p0 ? (int)(p1 - p0) : 0;
    if (nc <= 0 || nc > 64 || IsBadReadPtr(p0, nc * 4))
        return v;
    int n = rounds_needed(c);
    for (int i = 0; i < n; i++) {
        int ai = p0[rand() % nc];
        uint8_t* a = ai >= 0 && ai < ability_count(c) ? (uint8_t*)ability(c, ai) : nullptr;
        if (!a || IsBadReadPtr(a, 0x50))
            continue;
        v.push_back({field<uint32_t>(a, 8), field<uint32_t>(a, 0x10), std::max(1.f, std::round(field<float>(a, 0x3C))),
                     ability_anim(a)});
    }
    return v;
}

static uint8_t prompt_bar0_byte(const Game& g)
{
    float prefix = 0.f;
    for (int k = 0; k <= g.idx && k < (int)g.prompts.size(); k++)
        prefix += g.prompts[k].points;
    return social_logic::encode_prompt_bar0_byte(prefix, g.needed);
}

static void send_prompt(uint8_t to, uint16_t id, int i, int n, const Prompt& p, uint16_t seq, uint8_t bar0_pct = 0)
{
    net::Writer w;
    wire::creature_social::Prompt{id, (uint8_t)i, (uint8_t)n, p.type, p.key, p.anim, seq}.write(w); // BUG-1990 / BUG-1999
    if (g_meter_polish_fix && bar0_pct > 0)
        w.u8(bar0_pct); // BUG-2036: optional 1-byte cumulative NPC bar-0 target (ignored by older clients)
    C.sess->send_reliable_to(to, net::MSG_SOCIAL, w);
    g_prompts_sent++;
}

static void fail_game(uint8_t player, uint16_t id, uint16_t seq)
{
    if (void* c = npc::host_npc(id); c && a_PlayReaction && !game::is_dead(c))
        thiscall<int>(a_PlayReaction, c, kFailAnim, 1, -1);
    g_prompt_fails++;
    send_result(id, player, false, kFailAnim, 0, seq);
}

// BUG-1561: quaternion whose forward (+Y) points from `at` toward `to` and up (+Z) is planet up at `at`
static net::Quat facing_quat(const net::Vec3& at, const net::Vec3& to, const net::Quat& fallback)
{
    float l = std::sqrt(at.x * at.x + at.y * at.y + at.z * at.z);
    if (l < 1.f)
        return fallback;
    net::Vec3 u{at.x / l, at.y / l, at.z / l}, d{to.x - at.x, to.y - at.y, to.z - at.z};
    float k = d.x * u.x + d.y * u.y + d.z * u.z;
    net::Vec3 f{d.x - k * u.x, d.y - k * u.y, d.z - k * u.z};
    float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    if (fl < 1e-3f)
        return fallback;
    f = {f.x / fl, f.y / fl, f.z / fl};
    net::Vec3 r{f.y * u.z - f.z * u.y, f.z * u.x - f.x * u.z, f.x * u.y - f.y * u.x};
    float m00 = r.x, m01 = f.x, m02 = u.x, m10 = r.y, m11 = f.y, m12 = u.y, m20 = r.z, m21 = f.z, m22 = u.z;
    float tr = m00 + m11 + m22;
    if (tr > 0) {
        float s = std::sqrt(tr + 1.f) * 2.f;
        return {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.f + m00 - m11 - m22) * 2.f;
        return {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        float s = std::sqrt(1.f + m11 - m00 - m22) * 2.f;
        return {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    }
    float s = std::sqrt(1.f + m22 - m00 - m11) * 2.f;
    return {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
}

// BUG-1561 / BUG-2024: host-side pack social bonus for guest `from` performing social kind `key`
// (iterates all live Guest packmates including g_pack_rebind & g_flock_members within 28 m, 0.55x per ally, cap 10).
static float guest_pack_bonus(uint8_t from, void* pup, void* target_c, uint32_t key)
{
    if (!g_guest_befriend_fix || key < 1 || key > 4)
        return 0.f;
    const bool have_p = pup && game::creature_listed(pup);
    const bool have_t = target_c && game::creature_listed(target_c);
    const net::Vec3 ppos = have_p ? game::position(pup) : net::Vec3{};
    const net::Vec3 tpos = have_t ? game::position(target_c) : net::Vec3{};
    float bonus = 0.f;
    for (void* mc : npc::guest_pack_creatures(from)) {
        if (!mc || mc == target_c || !game::creature_listed(mc) || game::is_dead(mc))
            continue;
        if (have_p || have_t) {
            net::Vec3 mpos = game::position(mc);
            bool near_p = have_p && net::dist(mpos, ppos) <= 28.f;
            bool near_t = have_t && net::dist(mpos, tpos) <= 28.f;
            if (!near_p && !near_t)
                continue;
        }
        int n = ability_count(mc);
        float best = 0.f;
        for (int i = 0; i < n && i < 64; i++) {
            uint8_t* a = (uint8_t*)ability(mc, i);
            if (a && !IsBadReadPtr(a, 0x40) && field<uint32_t>(a, 0x10) == key)
                best = std::max(best, std::max(1.f, field<float>(a, 0x3C)));
        }
        if (best > 0.f)
            bonus += 0.55f * best;
    }
    return std::min(bonus, 10.f);
}

static bool creature_has_native_social_session(void* c)
{
    if (!c || !skg::readable((uint8_t*)c + 0xB4C, 4))
        return false;
    uint8_t* ai = field<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai + 0x600, 4))
        return false;
    uint8_t* sess = *(uint8_t**)(ai + 0x600);
    return sess && skg::readable(sess + 8, 4) && *(uint32_t*)(sess + 8) == 0x14FCF96Eu;
}

static bool host_walking_up_social_with(void* c)
{
    if (!c || !is_host() || !game::in_creature_stage())
        return false;
    if (void* av = game::avatar(); av && creature_bt_node(av) == 0x941BD4BFu && skg::readable((uint8_t*)av + 0xE7C, 4)) {
        void* comb = field<void*>(av, 0xE7C);
        if (comb && (comb == c || comb == (uint8_t*)c + game::kCombatOff))
            return true;
    }
    return false;
}

static bool host_has_native_social(void* c, double now)
{
    if (!c || !is_host() || !game::in_creature_stage())
        return false;
    if (creature_bt_node(c) == 0x341BD4BEu || creature_has_native_social_session(c))
        return true;
    void* cur = game::live(g_host_social_npc);
    if (!cur || cur != c)
        return false;
    if (void* m = meter_ui(); m && meter_visible(m) > 0)
        return true;
    return (now - g_host_social_at) >= 0.0 && (now - g_host_social_at) < 3.0;
}

bool host_is_socializing_with(void* c, double now)
{
    if (!c || !is_host() || !game::in_creature_stage())
        return false;
    if (host_has_native_social(c, now))
        return true;
    // ERL-03 / BUG-1983: Host's walk-up/greeting (SocialResponse 0x941BD4BF targeting c) precedes
    // BT_PostStimulus(0x10000). Treat it as Host socializing ONLY when no Guest already owns a pre-hold
    // or active social game on c, so Host clicking a Guest-held creature never aborts Guest's session.
    return host_walking_up_social_with(c) && !is_guest_social_npc(c);
}

bool host_is_socializing_with_herd(void* herd, double now)
{
    if (!herd || !is_host() || !game::in_creature_stage())
        return false;
    if (void* cur = game::live(g_host_social_npc);
        cur && host_is_socializing_with(cur, now) && game::herd_of(cur) == herd)
        return true;
    if (void* av = game::avatar(); av && creature_bt_node(av) == 0x941BD4BFu && skg::readable((uint8_t*)av + 0xE7C, 4)) {
        void* comb = field<void*>(av, 0xE7C);
        void* tc = nullptr;
        if (comb && game::creature_listed(comb))
            tc = comb;
        else if (comb && game::creature_listed((uint8_t*)comb - game::kCombatOff))
            tc = (uint8_t*)comb - game::kCombatOff;
        if (tc && host_is_socializing_with(tc, now) && game::herd_of(tc) == herd)
            return true;
    }
    if (!skg::readable(herd, 0x48))
        return false;
    void** mb = field<void**>(herd, 0x40);
    void** me = field<void**>(herd, 0x44);
    const int cnt = (mb && me > mb && (me - mb) <= 64 && skg::readable(mb, (size_t)(me - mb) * sizeof(void*)))
                        ? (int)(me - mb)
                        : 0;
    for (int i = 0; i < cnt; ++i) {
        void* m = mb[i];
        if (!m || !game::creature_listed(m) || game::is_dead(m))
            continue;
        if (host_is_socializing_with(m, now))
            return true;
    }
    return false;
}

static void deflect_host_walkup_on_guest_npc(void* c, uint8_t guest_id, double now)
{
    if (!host_walking_up_social_with(c) || host_has_native_social(c, now))
        return;
    if (C.feed && now - g_host_busy_note_at > 3.0) {
        g_host_busy_note_at = now;
        std::string who = (guest_id != 0 && C.sess) ? C.sess->name_of(guest_id) : std::string(i18n::tr("A teammate"));
        C.feed(who + i18n::tr(" is already socializing with this creature"));
    }
    game::LiveRef ref = game::live_ref(c, 0x18EB45Eu);
    if (!ref)
        return;
    if (!sk_post_outside_frame(H, [ref]() {
            void* hc = game::live(ref);
            if (hc && host_walking_up_social_with(hc) && is_guest_social_npc(hc)) {
                if (void* av = game::avatar())
                    set_creature_target(av, nullptr);
            }
        })) {
        if (void* av = game::avatar())
            set_creature_target(av, nullptr);
    }
}

// BUG-1842 / BUG-1984: host soft pre-engage hold (~6 s) when Guest clicks a wild creature in social stance,
// pausing neutral/cautious wilds while Guest finishes walking up (24 m) and playing 0xB4212A07.
static void host_pre_engage(uint8_t from, uint16_t id, int pack_limit = -1)
{
    if (!game::in_creature_stage() || !game::avatar() || from == 0 || from >= 8)
        return;
    if (pack_limit >= 0)
        g_guest_pack_cap[from] = std::clamp(pack_limit, 0, effective_pack_cap());
    void* c = npc::host_npc(id);
    if (!c || game::is_dead(c) || is_epic_creature(c))
        return;
    void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
    if (!pup || !game::creature_listed(pup) || game::is_dead(pup) ||
        net::dist(game::position(pup), game::position(c)) > 26.0f)
        return;
    double now = H->time_seconds();
    if (host_is_socializing_with(c, now))
        return;
    if (auto gi = g_games.find({from, id}); gi != g_games.end() && !(gi->second.finishing && gi->second.finished_applied))
        return; // already in full social game
    for (const auto& [k, og] : g_games)
        if (k.second == id && k.first != from && (og.finishing || now - og.last < kEngageTime))
            return;
    // BUG-1983: also check g_pre_holds for another guest so two guests do not fight over orientation.
    for (const auto& [op, entry] : g_pre_holds)
        if (op != from && entry.first == id && now < entry.second.until)
            return;
    bool recruit = is_recruit_candidate(c, from);
    bool can_social = creature_rivals::active()
                          ? can_impress_in_rivals(from, c)
                          : (!is_host_family_blocked(c, from) && social_mode(c) != 0);
    int rel = host_npc_relation(c, from);
    bool hostile_blocked = !creature_rivals::active() &&
                           social_logic::social_blocked_by_hostility(g_verify_impress_progress_fix, false, rel,
                                                                     has_siren_song(c));
    if (!recruit && (npc_impressed_for(from, id, c) || !can_social || hostile_blocked))
        return;
    if (game::has_bt_node(c, 0x02D852E6u))
        game::exit_bt(c); // BUG-1985: release BT_Attack before pausing AI
    net::Vec3 pos = game::position(c);
    g_pre_holds[from] = {id, PreHold{now + 6.0, pos, game::health(c), game::live_ref(c, 0x18EB45Eu)}};
    keep_siren_song_alive(c); // P1-14: pause Siren Song decay while Guest pre-hold is active
    if (g_guest_befriend_fix) {
        game::stop(c);
        game::set_orientation(c, facing_quat(pos, game::position(pup), game::orientation(c)));
        g_npc_holds++;
    }
}

// BUG-1861 / BUG-2024: echo Guest's social ability onto Guest's packmates (within 28 m) on Host so packmates
// visibly sing/dance/charm/pose alongside Guest during all social rounds (topping up cooldowns first).
static void echo_guest_pack_social(uint8_t from, void* pup, void* target_c, uint32_t ability_type, uint32_t social_key)
{
    if (!is_host() || from == 0 || !pup || !target_c || !a_PlayAbility)
        return;
    net::Vec3 ppos = game::position(pup);
    net::Vec3 tpos = game::position(target_c);
    for (void* mc : npc::guest_pack_creatures(from)) {
        if (!mc || mc == target_c || !game::creature_listed(mc) || game::is_dead(mc))
            continue;
        net::Vec3 mpos = game::position(mc);
        if (net::dist(mpos, ppos) > 28.f && net::dist(mpos, tpos) > 28.f)
            continue;
        int best = -1;
        float best_pts = -1.f;
        int n = ability_count(mc);
        for (int i = 0; i < n && i < 64; i++) {
            uint8_t* ma = (uint8_t*)ability(mc, i);
            if (!ma || !skg::readable(ma, 0x40))
                continue;
            uint32_t mk = field<uint32_t>(ma, 0x10);
            uint32_t mt = field<uint32_t>(ma, 8);
            bool match = (social_key >= 1 && social_key <= 4) ? (mk == social_key) : (mt == ability_type);
            if (!match)
                continue;
            float pts = field<float>(ma, 0x3C);
            if (best < 0 || pts > best_pts || mt == ability_type) {
                best = i;
                best_pts = pts;
            }
        }
        if (best >= 0) {
            // Face the social target and echo the ability directly without setting combat mpTarget (+0xE7C),
            // which would otherwise trigger packmate attack BT nodes against the social target.
            game::set_orientation(mc, facing_quat(mpos, tpos, game::orientation(mc)));
            top_up_social_cooldowns(mc); // BUG-2024: keep packmate social abilities off cooldown in rounds 2-4
            play_ability(mc, best);
        }
    }
}

// host: the guest engaged NPC #id (K_ENGAGE): a new game with its prompt list
static void host_engage(uint8_t from, uint16_t id, int pack_limit, uint16_t seq = 0)
{
    if (!game::in_creature_stage() || !game::avatar()) {
        // BUG-1859 (P0-1): notify Guest on every rejection so Guest never hangs 60 s without a SocialMeter
        send_result(id, from, false, 0, 0, seq);
        return; // Host in editor: never accept K_ENGAGE while host_prompt_tick is stopped
    }
    g_pre_holds.erase(from);
    if (pack_limit >= 0)
        g_guest_pack_cap[from] = std::clamp(pack_limit, 0, effective_pack_cap());
    void* c = npc::host_npc(id);
    if (!c || game::is_dead(c) || is_epic_creature(c)) {
        send_result(id, from, false, 0, 0, seq);
        return;
    }
    // BUG-1712 (CRE-18) / BUG-1984: require live non-dead sender puppet within social proximity (+4 m WAN slack -> 20 m)
    void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
    if (!pup || !game::creature_listed(pup) || game::is_dead(pup) ||
        net::dist(game::position(pup), game::position(c)) > kActRange + 8.f) {
        send_result(id, from, false, 0, 0, seq);
        return;
    }
    bool recruit = is_recruit_candidate(c, from);
    bool can_social = creature_rivals::active()
                          ? can_impress_in_rivals(from, c)
                          : (!is_host_family_blocked(c, from) && social_mode(c) != 0);
    bool hostile_blocked = !creature_rivals::active() &&
                           social_logic::social_blocked_by_hostility(g_verify_impress_progress_fix, false,
                                                                     host_npc_relation(c, from), has_siren_song(c));
    if (!recruit && (npc_impressed_for(from, id, c) || !can_social || hostile_blocked)) {
        send_result(id, from, false, 0, 0, seq);
        return;
    }
    double now = H->time_seconds();
    // BUG-1712 (CRE-18): reject NPCs currently in Host's active native SocialPropose session
    if (host_is_socializing_with(c, now)) {
        send_result(id, from, false, 0, 0, seq);
        return;
    }
    if (g_guest_befriend_fix) {
        // Release any previous unfinished social game held for this guest on a different NPC
        for (auto it = g_games.begin(); it != g_games.end();)
            if (it->first.first == from && it->first.second != id && !it->second.finishing)
                it = g_games.erase(it);
            else
                ++it;
    }
    // BUG-1652 / BUG-1772 (EARLY-05): prevent two players socializing on the same NPC from fighting over animations/prompts or softlocking.
    for (const auto& [k, og] : g_games) {
        if (k.second == id && k.first != from && (og.finishing || now - og.last < kEngageTime)) {
            send_result(id, from, false, 0, 0, seq);
            return;
        }
    }
    Game& g = g_games[{from, id}];
    // BUG-1984: once apply_success already ran (finished_applied), let the same Guest immediately start
    // recruiting the newly allied creature instead of rejecting during the 0.25 s settle tail.
    if (g.finishing && !g.finished_applied) {
        send_result(id, from, false, 0, 0, seq);
        return; // previous win is still waiting for pending_task
    }
    // BUG-2016: clear any competing pre-hold on NPC `id` across all guests so two guests never fight over anchor/facing.
    for (auto pit = g_pre_holds.begin(); pit != g_pre_holds.end();)
        pit = (pit->second.first == id) ? g_pre_holds.erase(pit) : std::next(pit);
    if (!g.finishing && !g.prompts.empty() && now - g.last < kEngageTime && g.idx < (int)g.prompts.size()) {
        // BUG-1859 (P0-1): this guest already owns the active game; keep it open and re-send active prompt if open
        g.last = now;
        if (seq != 0)
            g.seq = seq;
        if (g.idx >= 0 && !g.answered)
            send_prompt(from, id, g.idx, (int)g.prompts.size(), g.prompts[g.idx], g.seq, prompt_bar0_byte(g));
        return;
    }
    if (game::has_bt_node(c, 0x02D852E6u))
        game::exit_bt(c); // BUG-1985: exit BT_Attack before pausing AI for social session
    g = Game{};
    g.seq = seq;
    g.recruit = recruit;
    g.prompts = pick_prompts(c);
    g.last = now;
    g.next_at = now + (g_social_sync_fix ? 1.4 : kPromptGreet); // BUG-1624: snappier 1.4 s greet while keeping early-click guard
    g.next_max_at = g.next_at;
    g.anchor = game::position(c);
    g.has_anchor = true;
    g.start_hp = game::health(c);
    g.ref = game::live_ref(c, 0x18EB45Eu);
    for (auto& p : g.prompts)
        g.needed += p.points;
    if (g.prompts.empty())
        g_games.erase({from, id}); // no candidates: the old way (any social ability is a round)
    else {
        keep_siren_song_alive(c); // P1-14: keep Siren Song active for the whole Guest social session
        if (g_guest_befriend_fix) {
            game::stop(c);
            game::set_orientation(c, facing_quat(g.anchor, game::position(pup), game::orientation(c)));
            g_npc_holds++;
        }
    }
}

// host, every frame: the guests' games with prompts go on (next prompt, a prompt that waited too long, the end)
static void host_prompt_tick(double now)
{
    // BUG-1983: safely drain deferred kSocialStimulus clears outside SocialResponse_Tick (0x00D9C284),
    // and release Host's SocialResponse avatar target if Host clicked an NPC already held by a Guest.
    if (!g_deferred_social_clears.empty()) {
        void* av = game::avatar();
        void* av_comb = (av && creature_bt_node(av) == 0x941BD4BFu && skg::readable((uint8_t*)av + 0xE7C, 4))
                            ? field<void*>(av, 0xE7C)
                            : nullptr;
        for (const auto& ref : g_deferred_social_clears) {
            void* hc = game::live(ref);
            if (!hc)
                continue;
            if (a_StimClear && skg::readable((uint8_t*)hc + 0xB4C, 4)) {
                uint8_t* ai = field<uint8_t*>(hc, 0xB4C);
                if (ai && skg::readable(ai + 8, 4))
                    thiscall<void>(a_StimClear, ai + 8, kSocialStimulus, 0u);
            }
            if (av_comb && (av_comb == hc || av_comb == (uint8_t*)hc + game::kCombatOff))
                set_creature_target(av, nullptr);
        }
        g_deferred_social_clears.clear();
    }

    // BUG-1842 / BUG-1984: maintain/expire soft pre-engage holds while guests walk up to wild creatures
    for (auto it = g_pre_holds.begin(); it != g_pre_holds.end();) {
        uint8_t from = it->first;
        uint16_t id = it->second.first;
        PreHold& ph = it->second.second;
        void* c = npc::host_npc(id);
        void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
        if (pup && !game::creature_listed(pup))
            pup = nullptr;
        const int pre_rel = c ? host_npc_relation(c, from) : 0;
        bool hostile = c && social_logic::social_blocked_by_hostility(g_verify_impress_progress_fix,
                                                                      creature_rivals::active(), pre_rel,
                                                                      has_siren_song(c));
        if (c && host_walking_up_social_with(c) && !host_has_native_social(c, now))
            deflect_host_walkup_on_guest_npc(c, from, now);
        if (now >= ph.until || !c || c != game::live(ph.ref) || game::is_dead(c) ||
            game::health(c) < ph.start_hp - 0.01f || hostile || host_has_native_social(c, now) || !pup ||
            game::is_dead(pup) || net::dist(game::position(pup), game::position(c)) > 26.0f) {
            it = g_pre_holds.erase(it);
            continue;
        }
        keep_siren_song_alive(c); // P1-14: keep Siren Song timer >= 1.0 s while Guest pre-hold is active
        if (g_guest_befriend_fix) {
            net::Vec3 cur = game::position(c);
            game::stop(c);
            if (skg::readable(c, game::kVelOff + 12))
                *(net::Vec3*)((uint8_t*)c + game::kVelOff) = net::Vec3{};
            if (net::dist(cur, ph.anchor) > 0.35f) {
                game::set_position(c, ph.anchor);
                cur = ph.anchor;
                g_npc_holds++;
            }
            game::set_orientation(c, facing_quat(cur, game::position(pup), game::orientation(c)));
        }
        ++it;
    }

    for (auto it = g_games.begin(); it != g_games.end();) {
        Game& g = it->second;
        uint8_t from = it->first.first;
        uint16_t id = it->first.second;
        void* c = npc::host_npc(id);
        // BUG-1843: keep AI paused & NPC held until pending_task finishes ApplyEvent(3) + 0.25 s settle
        if (g.finishing) {
            if (!c || game::is_dead(c) || now >= g.finish_until) {
                it = g_games.erase(it);
                continue;
            }
            if (g_guest_befriend_fix && g.has_anchor) {
                game::stop(c);
                if (skg::readable(c, game::kVelOff + 12))
                    *(net::Vec3*)((uint8_t*)c + game::kVelOff) = net::Vec3{};
            }
            ++it;
            continue;
        }
        // BUG-1673: guard !c and game::is_dead(c) BEFORE calling pack_member/is_recruit_candidate/npc_impressed_for.
        if (!c || game::is_dead(c)) {
            if (g_guest_befriend_fix) {
                send_result(id, from, false, 0, 0, g.seq);
                g_expired_told++;
            }
            it = g_games.erase(it);
            continue;
        }
        // ERL-03: if Host starts walking up (0x941BD4BF) to a Guest-held creature before BT_PostStimulus(0x10000),
        // deflect Host's walk-up with the busy toast instead of aborting Guest's active social game.
        if (host_walking_up_social_with(c) && !host_has_native_social(c, now))
            deflect_host_walkup_on_guest_npc(c, from, now);
        // BUG-1843: if Host started native SocialPropose on c, cleanly end Guest's session and erase g_games
        if (host_has_native_social(c, now)) {
            send_result(id, from, false, 0, 0, g.seq);
            g_expired_told++;
            it = g_games.erase(it);
            continue;
        }
        // BUG-1843: abort immediately if NPC took damage or turned hostile so AI resumes and fights back
        keep_siren_song_alive(c); // P1-14: keep Siren Song timer >= 1.0 s while Guest social is active
        int rel = host_npc_relation(c, from);
        bool turned_hostile = social_logic::social_blocked_by_hostility(g_verify_impress_progress_fix,
                                                                        creature_rivals::active(), rel,
                                                                        has_siren_song(c));
        if (game::health(c) < g.start_hp - 0.01f || turned_hostile) {
            send_result(id, from, false, kFailAnim, 0, g.seq);
            g_expired_told++;
            it = g_games.erase(it);
            continue;
        }
        // BUG-1984: when a recruit game is already active, do not abort on a single frame where puppet is transiently unlisted.
        void* pup_chk = C.puppet_of ? C.puppet_of(from) : nullptr;
        bool pup_listed = pup_chk && game::creature_listed(pup_chk);
        bool done_already = g.recruit ? (game::pack_member(c) || (pup_listed && !is_recruit_candidate(c, from)))
                                      : npc_impressed_for(from, id, c);
        if (done_already || now - g.last > kEngageTime) {
            // BUG-1652: ALWAYS send K_RESULT (even on done_already) so a second Guest's social meter closes cleanly.
            if (g_guest_befriend_fix) {
                send_result(id, from, false, 0, 0, g.seq);
                g_expired_told++;
            }
            it = g_games.erase(it);
            continue;
        }
        if (g_guest_befriend_fix && g.has_anchor) {
            // BUG-1561 / BUG-1624 / BUG-1687: firmly suppress wild NPC walk-away during an active Guest social session.
            net::Vec3 cur = game::position(c);
            game::stop(c);
            if (skg::readable(c, game::kVelOff + 12))
                *(net::Vec3*)((uint8_t*)c + game::kVelOff) = net::Vec3{};
            if (net::dist(cur, g.anchor) > 0.35f) {
                game::set_position(c, g.anchor);
                cur = g.anchor;
                g_npc_holds++;
            }
            void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
            if (pup && game::creature_listed(pup))
                game::set_orientation(c, facing_quat(cur, game::position(pup), game::orientation(c)));
        }
        if (g.prompts.empty()) {
            ++it;
            continue;
        }
        bool open = g.idx >= 0 && !g.answered;
        if (open && now - g.prompt_at > kPromptWait) { // not answered in time: the prompt is lost
            g.answered = true;
            // BUG-2026: enforce >= 0.8 s inter-round breathing room after timeout so the next prompt never overlaps.
            g.next_at = now + social_logic::kPromptTimeoutGapS;
            g.next_max_at = g.next_at;
            g.wait_pup_idle = false;
            open = false;
        }
        bool ready_next = !open && now >= g.next_at;
        if (ready_next && g.wait_pup_idle && now < g.next_max_at) {
            // BUG-1842: wait for puppet's previous social ability ([pup+0xE8C] == -1) bounded in [1.2, 2.6] s
            void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
            if (pup && game::creature_listed(pup) && skg::readable((uint8_t*)pup + 0xE8C, 4)) {
                if (game::ability_in_use(pup) != -1)
                    ready_next = false;
                else
                    g.wait_pup_idle = false;
            } else if (now < g.next_at + 1.0) {
                ready_next = false; // anim state unreadable: fall back to 2.2 s pause (1.2 + 1.0)
            } else {
                g.wait_pup_idle = false;
            }
        }
        if (ready_next) {
            g.wait_pup_idle = false;
            if (g.idx + 1 >= (int)g.prompts.size()) { // the list is through and the meter not full
                fail_game(from, id, g.seq);
                it = g_games.erase(it);
                continue;
            }
            g.idx++;
            g.answered = false;
            g.prompt_at = now;
            const Prompt& p = g.prompts[g.idx];
            if (a_PlayReaction) // the NPC performs it (BUG-0464 shows it on the guest's mirror)
                thiscall<int>(a_PlayReaction, c, p.anim, 1, -1);
            send_prompt(from, id, g.idx, (int)g.prompts.size(), p, g.seq, prompt_bar0_byte(g));
        }
        ++it;
    }
}

static void host_act(uint8_t from, uint16_t id, uint32_t type, uint32_t guest_key = 0xFFFFFFFFu,
                     float guest_pts = 0.f, uint16_t act_seq = 0)
{
    if (!game::in_creature_stage() || !game::avatar())
        return; // Host in editor: do not mutate suspended creatures
    g_acts_in++;
    auto gi_pre = g_games.find({from, id});
    if (gi_pre != g_games.end() && !social_logic::act_matches_game_seq(act_seq, gi_pre->second.seq))
        return; // BUG-1990: ignore stale K_ACT from a superseded engagement sequence
    const uint16_t eff_seq = act_seq != 0 ? act_seq : (gi_pre != g_games.end() ? gi_pre->second.seq : 0);
    void* c = npc::host_npc(id);
    // BUG-1673: guard !c and game::is_dead(c) BEFORE calling is_recruit_candidate/social_mode/npc_impressed_for.
    if (!c || game::is_dead(c)) {
        g_games.erase({from, id});
        g_refused++;
        send_result(id, from, false, 0, 0, eff_seq);
        return;
    }
    if (gi_pre != g_games.end() && gi_pre->second.finishing)
        return; // already won; waiting for pending_task
    void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
    if (pup && !game::creature_listed(pup))
        pup = nullptr; // BUG-1674
    bool recruit = is_recruit_candidate(c, from);
    bool can_social = creature_rivals::active()
                          ? can_impress_in_rivals(from, c)
                          : (!is_host_family_blocked(c, from) && social_mode(c) != 0);
    // BUG-1843: if an active non-recruit game sees the species become allied (relation == 6) mid-game
    // (e.g. Host befriended another nestmate), allow it to finish cleanly instead of failing mid-round.
    bool active_non_recruit = (gi_pre != g_games.end() && !gi_pre->second.recruit && !gi_pre->second.prompts.empty());
    bool allied_mid_game = active_non_recruit && !creature_rivals::active() && !is_host_family_blocked(c, from) &&
                           !npc_impressed_for(from, id, c) && host_npc_relation(c, from) == 6;
    bool valid_normal = !npc_impressed_for(from, id, c) && (can_social || allied_mid_game);
    // BUG-1712 (CRE-18) / BUG-1984: require live non-dead sender puppet within range (+4 m WAN lag margin -> 20 m)
    if ((!recruit && !valid_normal) || !pup || game::is_dead(pup) ||
        net::dist(game::position(pup), game::position(c)) > kActRange + 8.f) {
        g_games.erase({from, id});
        g_refused++;
        send_result(id, from, false, 0, 0, eff_seq);
        return;
    }
    double now = H->time_seconds();
    // BUG-1772 (EARLY-05) / BUG-1843: enforce Host native social lock (erasing g_games too) and 3-4p Guest mutex.
    if (host_is_socializing_with(c, now)) {
        g_games.erase({from, id});
        g_refused++;
        send_result(id, from, false, 0, 0, eff_seq);
        return;
    }
    for (const auto& [k, og] : g_games) {
        if (k.second == id && k.first != from && (og.finishing || now - og.last < kEngageTime)) {
            g_refused++;
            send_result(id, from, false, 0, 0, eff_seq);
            return;
        }
    }
    auto gi = g_games.find({from, id});
    if (gi != g_games.end() && !gi->second.prompts.empty()) { // BUG-0525: an answer to a prompt
        Game& g = gi->second;
        g.last = now;
        // BUG-1984: check open prompt BEFORE playing ability on pup so early clicks never re-lock pup or stall wait_pup_idle.
        if (g.idx < 0 || g.answered) {
            g_answers_early++; // no prompt open: the native session takes no answer then
            return;
        }
        int pi = pup ? ability_by_type(pup, type) : -1;
        if (pup && pi >= 0)
            top_up_social_cooldowns(pup); // BUG-1984: avoid 2.2 s fallback on consecutive identical prompts
        bool pup_played = pup && play_ability(pup, pi); // the host sees the guest perform it
        const Prompt& p = g.prompts[g.idx];
        uint8_t* a = pi >= 0 ? (uint8_t*)ability(pup, pi) : nullptr;
        uint32_t key = a ? field<uint32_t>(a, 0x10) : (type == p.type ? p.key : 0xFFFFFFFFu);
        float pts = a ? std::max(1.f, field<float>(a, 0x3C)) : 1.f;
        void* synced_sp = creations::player_species(from);
        const bool fallback_pup = !a || (synced_sp && game::species_profile(pup) != synced_sp);
        if (g_guest_befriend_fix && guest_key <= 4u && std::isfinite(guest_pts) && guest_pts >= 1.f) {
            // BUG-1561: only trust sanitized guest ability kind/level (1..5) for fallback/unsynced puppets
            // lacking the verified ability on host; never let a real synced puppet override its verified level.
            if (fallback_pup) {
                key = guest_key;
                pts = std::clamp(guest_pts, 1.f, 5.f);
                g_guest_pts_used++;
            } else if (guest_key == key && guest_pts <= pts + 0.01f) {
                g_guest_pts_used++;
            }
        }
        // BUG-1861 / BUG-2024: echo Guest's matching social ability onto Guest's packmates within 28 m on Host
        echo_guest_pack_social(from, pup, c, type, key);
        bool match = key == p.key;
        if (match && g_guest_befriend_fix)
            pts += guest_pack_bonus(from, pup, c, key);
        // P1-14: apply vanilla Siren Song 2.0x social score multiplier (EP1 0x01582F24 at 0x00D9B112).
        pts = social_logic::apply_siren_song_score(pts, has_siren_song(c), siren_song_score_mult());
        // BUG-2026: cap single-round score progress before the minimum required rounds (so e.g. a Lv3 player
        // cannot one-shot a 2-round social on round 1/2, while still winning cleanly on round 2/2).
        float prefix_points = 0.f;
        for (int i = 0; i <= g.idx && i < (int)g.prompts.size(); i++)
            prefix_points += g.prompts[i].points;
        bool won = false;
        g.score = social_logic::apply_social_round_score(
            g.score, match ? pts : 0.1f * pts, g.needed, prefix_points, g.idx, (int)g.prompts.size(), won);
        g.answered = true;
        // BUG-1842: wait until puppet finishes its social ability ([pup+0xE8C] == -1), bounded in [1.2, 2.6] s
        // (or 2.2 s when anim state is unreadable / puppet did not play the ability), so Sing's cooldown & anim lock finish.
        if (g_social_sync_fix) {
            if (pup_played && skg::readable((uint8_t*)pup + 0xE8C, 4)) {
                g.next_at = now + 1.2;
                g.next_max_at = now + 2.6;
                g.wait_pup_idle = true;
            } else {
                g.next_at = now + 2.2;
                g.next_max_at = g.next_at;
                g.wait_pup_idle = false;
            }
        } else {
            g.next_at = now + kPromptNext;
            g.next_max_at = g.next_at;
            g.wait_pup_idle = false;
        }
        g_answers++;
        if (!match)
            g_answers_wrong++;
        uint8_t done_b = 0, needed_b = 1;
        // BUG-1712 (CRE-28): proportionally scale Alpha meter progress when needed > 255
        social_logic::encode_progress_bytes(g.score, g.needed, won, done_b, needed_b);
        send_progress(from, id, done_b, needed_b, g.seq);
        if (!won)
            return;
        // BUG-1843: keep g_games hold (finishing) until pending_task runs ApplyEvent(3) + clears combat aggro
        bool won_recruit = g.recruit;
        uint16_t won_seq = g.seq;
        g.finishing = true;
        g.finished_applied = false;
        g.finish_until = now + 0.5;
        if (g_pending.empty())
            H->run_outside_frame(pending_task, nullptr);
        g_pending.push_back({from, id, won_recruit, won_seq});
        return;
    }
    // BUG-1772 (EARLY-05): refuse promptless fallback unless this creature genuinely has no prompts (must K_ENGAGE first).
    if (!pick_prompts(c).empty()) {
        g_refused++;
        send_result(id, from, false, 0, 0, eff_seq);
        return;
    }
    if (int pi = pup ? ability_by_type(pup, type) : -1; pup && pi >= 0) {
        top_up_social_cooldowns(pup);
        play_ability(pup, pi);
    }
    Game& g = g_games[{from, id}];
    if (now - g.last > kEngageTime)
        g.rounds = 0;
    if (g.rounds == 0) {
        g.seq = eff_seq;
        g.start_hp = game::health(c);
        g.anchor = game::position(c);
        g.has_anchor = true;
    }
    g.ref = game::live_ref(c, 0x18EB45Eu);
    g.last = now;
    g.recruit = recruit;
    g.rounds++;
    uint32_t echo_key = (guest_key >= 1u && guest_key <= 4u) ? guest_key : 0xFFFFFFFFu;
    echo_guest_pack_social(from, pup, c, type, echo_key);
    int needed = rounds_needed(c);
    send_progress(from, id, std::min(g.rounds, needed), needed, g.seq);
    if (g.rounds < needed)
        return;
    bool won_recruit = g.recruit;
    uint16_t won_seq = g.seq;
    g.finishing = true;
    g.finished_applied = false;
    g.finish_until = now + 0.5;
    if (g_pending.empty())
        H->run_outside_frame(pending_task, nullptr);
    g_pending.push_back({from, id, won_recruit, won_seq});
}

// ------------------------------------------------------------------ module
void init(const SkHost* host, SkMod* mod, const Ctx& ctx)
{
    H = host;
    M = mod;
    C = ctx;
    a_RelMgrGet = H->sym("Simulator::cSpeciesRelationshipManager::Get");
    a_RelGet = H->sym("Simulator::cSpeciesRelationshipManager::GetRelationship");
    a_RelEvent = H->sym("Simulator::cSpeciesRelationshipManager::ApplyEvent");
    a_RelRecord = H->sym("SporeCoop::SpeciesRelationMap_Record");
    a_SocialMode = H->sym("SporeCoop::CreatureSocialMode");
    a_DnaWorth = H->sym("SporeCoop::CreatureDnaWorth");
    a_PlayAbility = H->sym("Simulator::cCreatureBase::PlayAbility");
    a_PlayReaction = H->sym("SporeCoop::CreaturePlayAnim");
    a_BarPtr = H->sym("SporeCoop::AbilityBar_ptr");      // BUG-1842
    a_StimClear = H->sym("SporeCoop::BT_ClearStimulus"); // BUG-1843
    a_GoalFind = H->sym("SporeCoop::BT_GoalSlotFind");   // BUG-1843
    a_SpeciesMgrGet = H->sym("Editors::cSpeciesManager::Get");
    a_SpeciesGetTuning = H->sym("SporeCoop::cSpeciesManager_GetTuning");
    a_CanHunt = resolve_can_hunt(); // P1-15: EP1 0x00C03010 cCreatureBase::CanHunt
    a_GoalUI = H->sym("SporeCoop::CreatureGoalUI_Get");
    a_GoalRefresh = H->sym("SporeCoop::SpeciesGoal_Refresh");
    a_AbilityMode = H->sym("Simulator::cCreatureGameData::GetAbilityMode");
    a_StrategyGet = H->sym("App::cCreatureModeStrategy::Get");
    a_ExecuteAction = H->sym("App::cCreatureModeStrategy::ExecuteAction");
    a_MeterReset = H->sym("SporeCoop::SocialMeter_Reset"); // BUG-0179
    a_MeterVisible = H->sym("SporeCoop::SocialMeter_SetVisible");
    a_MeterRounds = H->sym("SporeCoop::SocialMeter_SetRounds");
    a_MeterFace = H->sym("SporeCoop::SocialMeter_SetRelation");
    a_MeterBar = H->sym("SporeCoop::SocialMeter_SetBar");
    a_MeterFinish = H->sym("SporeCoop::SocialMeter_Finish");
    a_MeterAddSeg = H->sym("SporeCoop::SocialMeter_AddSegment");   // BUG-1611
    a_MeterEndStep = H->sym("SporeCoop::SocialMeter_EndStep");     // BUG-1611
    a_MeterFailDrain = H->sym("SporeCoop::SocialMeter_FailDrain"); // BUG-2036
    a_LayoutFindWin = H->sym("UTFWin::UILayout::FindWindowByID");  // BUG-1611
    if (uintptr_t a = H->sym("SporeCoop::AbilityBar_Use")) // BUG-0179
        H->hook_create(M, (void*)a, (void*)h_BarUse, (void**)&o_BarUse);
    if (uintptr_t a = H->sym("SporeCoop::AbilityBar_OnButton")) // BUG-1859 (P1-6)
        H->hook_create(M, (void*)a, (void*)h_BarOnButton, (void**)&o_BarOnButton);
    if (uintptr_t a = H->sym("SporeCoop::AbilityBar_OnKey")) // BUG-1859 (P1-6)
        H->hook_create(M, (void*)a, (void*)h_BarOnKey, (void**)&o_BarOnKey);
    if (uintptr_t a = H->sym("SporeCoop::Creature_SocialAbilityStatus")) // BUG-1859 (P0-2)
        H->hook_create(M, (void*)a, (void*)h_SocialAbilityStatus, (void**)&o_SocialAbilityStatus);
    if (uintptr_t a = H->sym("SporeCoop::BT_PostStimulus"))
        H->hook_create(M, (void*)a, (void*)h_Post, (void**)&o_Post);
    if (a_RelEvent)
        H->hook_create(M, (void*)a_RelEvent, (void*)h_RelEvent, (void**)&o_RelEvent);
    if (uintptr_t a = H->sym("SporeCoop::SpeciesGoal_Update"))
        H->hook_create(M, (void*)a, (void*)h_GoalUpdate, (void**)&o_GoalUpdate);
    if (a_CanHunt)
        H->hook_create(M, (void*)a_CanHunt, (void*)h_CanHunt, (void**)&o_CanHunt);
}

static void flush_species_table_now(double now)
{
    if (!is_host())
        return;
    const bool in_creature = game::in_creature_stage() && game::avatar() != nullptr;
    const bool in_tribe = (game::mode_id() == modes::kTribe);
    const bool skip_rivals = creature_rivals::active() || (in_tribe && rivals::active_in_mode(modes::kTribe));
    if (skip_rivals)
        return;
    uint32_t raw_home[3]{};
    const bool want_home = in_creature && g_guest_befriend_fix && !creature_rivals::active();
    if (want_home) {
        // BUG-1561 / BUG-2202: always include host's own species as allied (relation 6) within the unified snapshot
        // limit (kSpeciesSnapshotMax = 513) so own-species guests see host's nest mates as allied/recruitable.
        game::Key hk = game::species_key(game::avatar());
        raw_home[0] = hk.instance;
        raw_home[1] = hk.type;
        raw_home[2] = hk.group;
    }
    bool home_added = false;
    auto t = social_logic::build_species_snapshot(read_table(), want_home && raw_home[0] != 0, raw_home, &home_added);
    if (home_added)
        g_host_sp_added++;
    for (auto it = g_goal_paid.begin(); it != g_goal_paid.end();) { // an older save loaded again
        bool still = false;
        for (auto& r : t)
            still |= (((uint64_t)r.key[2] << 32) | r.key[0]) == it->first.first && r.relation == it->first.second;
        it = still ? std::next(it) : g_goal_paid.erase(it);
    }
    if (!(t == g_sent) || now - g_table_sent > 10.0) { // changes at once, the whole table every 10 s
        g_sent = t;
        g_table_sent = now;
        send_table(t, -1);
    }
}

void tick(double now)
{
    if (game::lend_ledger_on()) // BUG-0882: outside every goal update (a fault inside one left it set)
        g_goal = nullptr;
    const bool in_creature = game::in_creature_stage() && game::avatar() != nullptr;
    const bool in_tribe = (game::mode_id() == modes::kTribe);
    if (!C.sess)
        return;
    if (is_host()) {
        // BUG-2016 / BUG-2196: track per-guest away/return cycles so editing guests keep a bounded handoff window.
        bool away_now = !in_creature || host_busy::local_ui_pause_why() != 0;
        std::vector<uint8_t> guest_ids;
        for (const auto& p : C.sess->players())
            if (p.id != 0)
                guest_ids.push_back(p.id);
        if (g_solo_windows.step_host(away_now, now, guest_ids, g_slots,
                                     [](uint8_t pid) { return own_world::peer_here(pid); }))
            g_solo_dedup.clear();
    }
    // BUG-1660: enable cSpeciesRelationshipManager table sync in Tribe Stage as well as Creature Stage.
    if (!in_creature && !in_tribe)
        return;
    if (in_creature && is_host() && !g_goal_owed.empty()) { // BUG-0205 / BUG-2188: rewards that came while we had no creature
        auto owed = std::move(g_goal_owed);
        g_goal_owed.clear();
        for (auto& o : owed) {
            if (o.reporter.same_occupant_elsewhere(g_slots, own_world::peer_elsewhere(o.reporter.slot)))
                continue;
            if (goal_outcome(o.k) == o.outcome && host_goal_pay(o.k, o.outcome)) {
                float shown_dna = o.dna;
                if (own_progress::active() && !creature_rivals::active()) {
                    pay_host_own_progress_goal(o.dna);
                    std::vector<uint8_t> guest_ids;
                    for (const auto& p : C.sess->players())
                        if (p.id != 0)
                            guest_ids.push_back(p.id);
                    const uint8_t exempt = o.reporter.resolve_exempt_slot(
                        guest_ids, g_slots,
                        [](uint8_t id) { return C.sess ? C.sess->player_key(id) : std::string{}; },
                        [](uint8_t id) { return own_world::peer_elsewhere(id); });
                    share_own_progress_goal(o.outcome, o.dna, exempt);
                } else {
                    shown_dna = pay_host_together_dna(o.dna); // CC-04 + CC-16
                }
                g_goal_owed_paid++;
                if (C.feed) {
                    char b[200];
                    snprintf(b, sizeof b,
                             o.outcome == 6 ? i18n::tr("A species became our ally: +%d DNA")
                                            : i18n::tr("A goal was reached: +%d DNA"),
                             (int)(shown_dna + 0.5f));
                    C.feed(b);
                }
            }
        }
    }
    if (in_creature && is_host()) {
        host_prompt_tick(now);
        if (npc::take_pack_dirty() || (!npc::pack_owners_snapshot().empty() && now - g_pack_sent_at >= 5.0))
            broadcast_pack();
    }
    if (is_host()) {
        static double last = 0;
        if (now - last < (g_table_fast_fix ? 0.25 : 1.0))
            return;
        last = now;
        flush_species_table_now(now);
    } else if (is_guest()) {
        if (!g_species_cap_sent) { // BUG-2202: advertise full kSpeciesSnapshotMax reader capacity once per session
            net::Writer cw;
            social_logic::write_species_cap(cw, static_cast<uint16_t>(social_logic::kSpeciesSnapshotMax));
            C.sess->send_reliable_to(0, net::MSG_SOCIAL, cw);
            g_species_cap_sent = true;
        }
        if (in_creature)
            guest_tick(now);
        static double last = 0;
        if (now - last >= 0.5) {
            last = now;
            // BUG-0420: a guest that plays another world keeps its own species table: the host's last table
            // is forgotten (a new one comes with the host's world, MSG_SPECIES is gated while elsewhere)
            if (g_world_fix && C.elsewhere && C.elsewhere()) {
                if (g_have_table)
                    g_table_forgot++;
                g_have_table = false;
                g_host_table.clear();
            } else if (enforce_ok(now) && !(in_tribe && rivals::active_in_mode(modes::kTribe))) { // BUG-1527 / BUG-1660
                enforce_table();
                if (in_creature)
                    herds_follow_table();
            }
        }
        if (in_creature && g_solo_handoff.has_pending() && !host_away()) // BUG-1527 / BUG-2196: the host is back
            send_solo(now);
    }
}

// BUG-1527 / BUG-2196: the guest's own events of an away time go to a host that reads them (creature 1.3); an older
// host never gets them (its table wins, as in 0.7.16.1). Retain until host acknowledgement (or legacy fallback).
static void send_solo(double now)
{
    bool has = false;
    std::vector<net::FamilyRev> f;
    const bool host_reads_solo =
        C.sess && C.sess->host_families(has, f) &&
        net::compat::has_minor(f, has, (uint8_t)net::Family::creature, 1, social_logic::kSoloMinor);
    std::vector<social_logic::SoloEvent> batch;
    uint32_t batch_id = 0;
    bool dropped_old = false;
    if (!g_solo_handoff.poll_send(true, false, host_reads_solo, now, g_table_rx_at, batch, batch_id, &dropped_old)) {
        if (dropped_old)
            g_solo_old_host++;
        return;
    }
    if (!C.sess)
        return;
    std::vector<social_logic::SoloEvent> wire_events;
    wire_events.reserve(batch.size());
    for (const auto& e : batch) {
        creations::Key hk = creations::host_species({e.key[0], e.key[1], e.key[2]}); // a host creation's key here -> its own
        wire_events.push_back({{hk.instance, hk.type, hk.group}, e.event, e.count});
    }
    net::Writer w;
    social_logic::write_solo_batch(w, K_SOLO, wire_events, batch_id);
    C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
    H->log(M, SK_INFO, "social: %zu own species event(s) of the host's away time sent to the host (batch=%u, BUG-1527/2196)",
           wire_events.size(), batch_id);
    g_solo_sent++;
}

// ApplyEvent (0xBA4A00) bails out on creature == nullptr for event 0 (adult kill) and unconditionally
// dereferences animal->GetHerd() (+0x1674) at +0x85 for events 0, 3, and 5 (EP1 0x00BA4B24 / 0x00BA4C70):
// find a live non-avatar, non-puppet, non-pack creature with a live herd of that species, or fall back to
// updating the relationship table record directly and refreshing cards.
static void* find_species_creature(uint32_t inst)
{
    struct Q {
        uint32_t inst;
        void* av;
        void* found;
        bool guest;
    } q{inst, game::avatar(), nullptr, is_guest()};
    game::for_each_object(
        [](void* c, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != 0x18EB45Eu || !c || c == q->av || !skg::readable(c, 0x1680) ||
                !game::species_profile(c) || game::is_puppet(c) || (q->guest && npc::proxy_id(c) >= 0))
                return true;
            if (!social_logic::species_event_creature_ok(game::herd_of(c) != nullptr, game::pack_member(c)))
                return true;
            if (game::species_key(c).instance == q->inst) {
                q->found = c;
                if (!game::is_dead(c))
                    return false;
            }
            return true;
        },
        &q);
    return q.found;
}

// P1-13: Resolve cSpeciesArchetype* (tuning) for species k so we read archetype+0x400 (mNumKillsForExtinction),
// never cSpeciesProfile+0x400 (capsInfos hash-map internals). Prefer any live creature's +0xE84, else resolve a
// matching cHerd's archetype key (+0x88) via cSpeciesManager::GetTuning (0x004E00C0).
static void* resolve_species_archetype(const ResourceKey& k)
{
    struct Q {
        uint32_t inst;
        void* sp;
        void* arch;
        uint32_t herd_arch_key;
    } q{k.instance, game::species_by_key({k.instance, k.type, k.group}), nullptr, 0u};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (!o)
                return true;
            if (noun == 0x18EB45Eu && !q->arch && skg::readable(o, 0xE88) &&
                game::species_key(o).instance == q->inst) {
                if (void* a = field<void*>(o, 0xE84); a && skg::readable(a, 0x410)) {
                    q->arch = a;
                    return false;
                }
            } else if (noun == game::kHerdNoun && !q->herd_arch_key && skg::readable(o, 0xA8)) {
                const bool match_key = field<uint32_t>(o, 0x98) == q->inst;
                const bool match_sp = q->sp && field<void*>(o, 0xA4) == q->sp;
                if (match_key || match_sp) {
                    const uint32_t ak = field<uint32_t>(o, 0x88);
                    if (ak != 0u)
                        q->herd_arch_key = ak;
                }
            }
            return true;
        },
        &q);
    if (q.arch)
        return q.arch;
    if (q.herd_arch_key && a_SpeciesMgrGet && a_SpeciesGetTuning) {
        if (void* sm = cdecl_call<void*>(a_SpeciesMgrGet)) {
            if (void* a = thiscall<void*>(a_SpeciesGetTuning, sm, q.herd_arch_key, 0); a && skg::readable(a, 0x410))
                return a;
        }
    }
    return nullptr;
}

static bool apply_species_record_fallback(void* mgr, int event, const ResourceKey& k, void* c)
{
    uint32_t* rec = (mgr && a_RelRecord) ? thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, &k) : nullptr;
    if (!rec)
        return false;
    int32_t r0 = (int32_t)rec[0];
    uint32_t i0 = rec[2], k0 = rec[3];
    void* arch = nullptr;
    if (c && skg::readable(c, 0xE88)) {
        void* ct = field<void*>(c, 0xE84);
        if (ct && skg::readable(ct, 0x410))
            arch = ct;
    }
    if (!arch)
        arch = resolve_species_archetype(k);
    social_logic::SpeciesThresholds th{};
    if (arch && skg::readable(arch, 0x410)) {
        th = social_logic::sanitize_species_thresholds(field<uint32_t>(arch, 0x400), field<uint32_t>(arch, 0x404),
                                                       field<uint32_t>(arch, 0x408), field<uint32_t>(arch, 0x40C),
                                                       field<uint32_t>(arch, 0x3FC));
    }
    social_logic::apply_species_record_step_ex(event, th, rec[0], rec[1], rec[2], rec[3]);
    // CC-37: keep matching herds' mbBestFriends (+0x191) and mbExtinction (+0x190) synchronized with fallback record
    // updates (matching EP1 ApplyEvent 0x00BA4CE1..0x00BA4CF1 and 0x00BA4C1B / 0x00BA4CB7).
    const bool rel_changed = ((int32_t)rec[0] != r0);
    const bool became_extinct = (event == 0 || event == 5) && th.ext_kills > 0u && rec[3] >= th.ext_kills &&
                                k0 < th.ext_kills &&
                                !(creature_rivals::active() && creature_rivals::is_player_home_species(k.instance));
    if (H && (rel_changed || became_extinct)) {
        uintptr_t set_bf = rel_changed ? H->sym("SporeCoop::cHerd_SetBestFriends") : 0;
        uintptr_t set_ext = became_extinct ? H->sym("SporeCoop::cHerd_SetExtinct") : 0;
        if (set_bf || set_ext) {
            void* sp = game::species_by_key({k.instance, k.type, k.group});
            struct Q {
                uint32_t inst;
                void* sp;
                bool allied;
                uintptr_t set_bf;
                uintptr_t set_ext;
            } q{k.instance, sp, rec[0] == 6u, set_bf, set_ext};
            game::for_each_object(
                [](void* o, uint32_t noun, void* u) {
                    if (noun != game::kHerdNoun || !skg::readable(o, 0x194))
                        return true;
                    auto* q = (Q*)u;
                    const bool match = (q->sp && game::herd_species(o) == q->sp) || field<uint32_t>(o, 0x98) == q->inst;
                    if (!match)
                        return true;
                    if (q->set_bf && (field<uint8_t>(o, 0x191) != 0) != q->allied)
                        thiscall<void>(q->set_bf, o, (int)q->allied);
                    if (q->set_ext && field<uint8_t>(o, 0x190) == 0)
                        thiscall<void>(q->set_ext, o);
                    return true;
                },
                &q);
        }
    }
    H->run_outside_frame(refresh_cards, nullptr);
    H->log(M, SK_INFO, "social: species event %d species %08X (no live herd creature loaded): relation %d -> %d, impressed %u -> %u, killed %u -> %u",
           event, k.instance, r0, (int32_t)rec[0], i0, rec[2], k0, rec[3]);
    return true;
}

// returns true if ApplyEvent itself ran (h_RelEvent saw it), false if the direct record fallback ran instead
static bool apply_species_event(void* mgr, int event, const ResourceKey& k)
{
    if (!mgr || !a_RelEvent)
        return false;
    void* c = social_logic::apply_event_needs_herd(event) ? find_species_creature(k.instance) : nullptr;
    if (c || !social_logic::apply_event_needs_herd(event)) {
        thiscall<void>(a_RelEvent, mgr, event, &k, c);
        return true;
    }
    apply_species_record_fallback(mgr, event, k);
    return false;
}

// CC-04 / BUG-2185: replay K_SOLO outside Present() so ApplyEvent / SetBestFriends / SetExtinct / creature_rivals never
// mutate engine/UI state inside IDirect3DDevice9::Present(), validating each detached entry against its participant incarnation.
static void drain_pending_solo()
{
    auto v = g_solo_pending.detach();
    if (!is_host() || !game::in_creature_stage() || !game::avatar())
        return;
    const uint32_t cur_world = game::world_epoch();
    const bool crivals = creature_rivals::active();
    void* mgr = rel_mgr();
    if (!crivals && (!mgr || !a_RelEvent))
        return;
    for (const auto& p : v) {
        if (!g_solo_pending.entry_valid(p, cur_world, g_slots, own_world::peer_elsewhere(p.from)))
            continue;
        const auto& e = p.e;
        if (crivals) {
            uint32_t karr[3] = {e.key[0], e.key[1], e.key[2]};
            for (uint16_t i = 0; i < e.count; i++)
                creature_rivals::handle_host_rel_event((int)e.event, karr, nullptr, p.from);
            g_solo_applied += e.count;
            H->log(M, SK_INFO, "social: player %u's own rivals event %u x%u on species %08X while host was away (EARLY-09)",
                   p.from, e.event, e.count, e.key[0]);
            continue;
        }
        ResourceKey k{e.key[0], e.key[1], e.key[2]};
        {
            actor::Scope act(p.from);
            for (uint16_t i = 0; i < e.count; i++)
                apply_species_event(mgr, (int)e.event, k);
        }
        g_solo_applied += e.count;
        H->log(M, SK_INFO, "social: player %u's own event %u x%u on species %08X while this host was away (BUG-1527)",
               p.from, e.event, e.count, e.key[0]);
    }
}

// host: a guest's own events replayed through the game's ApplyEvent (the extinction, the alliance, the cards follow)
static void send_solo_ack(uint8_t to, uint32_t batch_id, social_logic::SoloAckStatus st)
{
    if (!C.sess || to == 0 || batch_id == 0)
        return;
    net::Writer aw;
    social_logic::write_solo_ack(aw, K_SOLO, batch_id, st);
    C.sess->send_reliable_to(to, net::MSG_SOCIAL, aw);
}

static void host_solo(uint8_t from, net::Reader& r)
{
    std::vector<social_logic::SoloEvent> v;
    uint32_t batch_id = 0;
    if (!social_logic::read_solo_batch_body(r, v, batch_id)) {
        g_solo_refused++;
        send_solo_ack(from, batch_id, social_logic::SoloAckStatus::Rejected);
        return;
    }
    const bool crivals = creature_rivals::active();
    void* mgr = rel_mgr();
    const double now = H ? H->time_seconds() : 0.0;
    const auto decision = g_solo_windows.evaluate_batch(
        from, now, batch_id, game::in_creature_stage(), crivals || (mgr != nullptr && a_RelEvent != 0),
        own_world::peer_elsewhere(from), own_world::peer_here(from), g_slots);
    if (decision == social_logic::SoloBatchDecision::DuplicateAck) {
        send_solo_ack(from, batch_id, social_logic::SoloAckStatus::Accepted);
        return;
    }
    if (decision == social_logic::SoloBatchDecision::RetryLater) {
        send_solo_ack(from, batch_id, social_logic::SoloAckStatus::RetryLater);
        return;
    }
    if (decision != social_logic::SoloBatchDecision::Accept) {
        g_solo_refused++;
        send_solo_ack(from, batch_id, social_logic::SoloAckStatus::Rejected);
        return;
    }
    const uint32_t world = game::world_epoch();
    const social_logic::SlotToken owner = g_slots.bind_or_current(from);
    bool queued_any = false;
    for (auto& e : v) {
        if (!social_logic::entry_ok(e)) {
            g_solo_refused++;
            continue;
        }
        if (!g_solo_dedup.insert({from, e.key[0], e.event}).second) {
            g_solo_refused++;
            continue;
        }
        if (g_solo_pending.push(from, world, owner, e))
            queued_any = true;
    }
    g_solo_windows.mark_accepted(from, batch_id);
    send_solo_ack(from, batch_id, social_logic::SoloAckStatus::Accepted);
    if (queued_any && !g_solo_pending.queued) {
        g_solo_pending.queued = true;
        if (!sk_post_outside_frame(H, []() { drain_pending_solo(); }))
            drain_pending_solo();
    }
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type == net::MSG_SPECIES) {
        if (!is_guest() || from != 0 || creature_rivals::active())
            return;
        std::vector<SpeciesRec> t;
        if (!social_logic::decode_species_table(
                r, t,
                [](uint32_t inst, uint32_t typ, uint32_t grp) {
                    // a creation of the host's own: its NPCs have a key of their own here, its nests (from the
                    // save) the host's (creations::local_species): the same record under both
                    return creations::local_species({inst, typ, grp}).instance;
                },
                social_logic::kSpeciesSnapshotMax)) {
            g_table_rejected++;
            return;
        }
        bool news = !g_have_table || !(t == g_host_table);
        g_host_table = std::move(t);
        g_have_table = true;
        g_table_rx++;
        g_table_rx_at = H->time_seconds();
        const bool in_creature = game::in_creature_stage() && game::avatar() != nullptr;
        const bool in_tribe = (game::mode_id() == modes::kTribe) && !rivals::active_in_mode(modes::kTribe);
        if ((in_creature || in_tribe) && enforce_ok(H->time_seconds())) { // BUG-1660
            enforce_table();
            if (in_creature) {
                herds_follow_table();
                if (news) // the cards read the table only when told (also when ours had it already)
                    H->run_outside_frame(refresh_cards, nullptr);
            }
        }
        return;
    }
    if (type != net::MSG_SOCIAL)
        return;
    uint8_t kind = r.u8();
    uint16_t id = r.u16();
    if (kind == K_ACT && is_host() && from != 0) {
        wire::creature_social::Act msg;
        if (msg.read_body(id, r))
            host_act(from, msg.id, msg.ability_type, msg.key, msg.pts, msg.seq);
        return;
    }
    if (kind == K_SOLO && is_host() && from != 0) { // BUG-1527 / BUG-2196
        host_solo(from, r);
        return;
    }
    if (kind == K_SOLO && is_guest() && from == 0) { // BUG-2196: host acknowledgement for guest K_SOLO batch
        uint32_t ack_batch = 0;
        social_logic::SoloAckStatus st{};
        if (social_logic::read_solo_ack_body(id, r, ack_batch, st))
            g_solo_handoff.on_ack(ack_batch, st, H ? H->time_seconds() : 0.0);
        return;
    }
    if (kind == social_logic::kSocialKindCaps && is_host() && from != 0) { // BUG-2202: guest MSG_SPECIES capacity
        uint16_t max_rows = 0;
        if (social_logic::read_species_cap_body(id, r, max_rows)) {
            if (g_species_caps.note_cap(from, max_rows) && !g_sent.empty() &&
                g_sent.size() > social_logic::kSpeciesLegacyMax)
                send_table(g_sent, from);
        }
        return;
    }
    if (kind == K_ENGAGE && is_host() && from != 0) {
        wire::creature_social::Engage msg;
        if (msg.read_body(id, r))
            host_engage(from, msg.id, msg.has_pack_limit ? (int)msg.pack_limit : -1, msg.seq);
        return;
    }
    if (kind == K_PRE_ENGAGE && is_host() && from != 0) { // BUG-1842 / BUG-1984
        int pack_limit = r.left() >= 1 ? (int)r.u8() : -1;
        if (r.ok())
            host_pre_engage(from, id, pack_limit);
        return;
    }
    if (kind == K_CANCEL && is_host() && from != 0) { // BUG-1859 (P1-5) / BUG-1990 / BUG-1999
        wire::creature_social::Cancel msg;
        if (msg.read_body(id, r)) {
            if (auto ph = g_pre_holds.find(from); ph != g_pre_holds.end() && ph->second.first == msg.id)
                g_pre_holds.erase(ph);
            if (auto gi = g_games.find({from, msg.id});
                gi != g_games.end() && !gi->second.finishing &&
                social_logic::cancel_matches_game_seq(msg.seq, gi->second.seq))
                g_games.erase(gi);
        }
        return;
    }
    if (kind == K_DISMISS && is_host() && from != 0) { // BUG-1256
        if (r.ok() && npc::dismiss_for_player(id, from))
            broadcast_pack();
        return;
    }
    if (kind == K_INTERACT && is_host() && from != 0 && from < 8) { // BUG-1659 / BUG-1712 (CRE-18): Play Fetch / Hug Packmate
        uint32_t lo = r.u32(), hi = r.u32();
        float val = r.f32();
        if (!r.ok() || lo != 0 || (hi != 0x40000u && hi != 0x40000000u) || !std::isfinite(val) ||
            !game::in_creature_stage() || !o_Post)
            return;
        void* c = npc::host_npc(id);
        void* pup = C.puppet_of ? C.puppet_of(from) : nullptr;
        if (!c || game::is_dead(c) || !pup || !game::creature_listed(pup) || game::is_dead(pup) ||
            !skg::readable(c, 0xB50))
            return;
        if (net::dist(game::position(pup), game::position(c)) > kActRange + 4.f)
            return;
        bool valid_rel = (npc::pack_owner_of_creature(c) == from);
        if (!valid_rel) {
            if (creature_rivals::active()) {
                uint8_t fam = creature_rivals::creature_family_owner(c);
                valid_rel = (fam == from) || creature_rivals::player_allied_with_species(from, game::species_instance(c));
            } else {
                void* av = game::avatar();
                void* mgr = rel_mgr();
                int rel = (mgr && a_RelGet && av)
                              ? thiscall<int>(a_RelGet, mgr, (uint8_t*)c + game::kSpeciesKeyOff, c, av)
                              : 0;
                valid_rel = (rel == 6) || game::pack_member(c) || same_species_key(c, av) || same_species_key(c, pup);
            }
        }
        if (!valid_rel)
            return;
        uint8_t* ai = field<uint8_t*>(c, 0xB4C);
        if (ai)
            o_Post(ai + 8, lo, hi, std::clamp(val, 0.5f, 30.0f), pup);
        return;
    }
    if (kind == K_PACK && is_guest() && from == 0) { // BUG-1256
        uint8_t n = r.u8();
        std::vector<std::pair<uint16_t, uint8_t>> entries;
        entries.reserve(std::min<uint8_t>(n, 32));
        for (uint8_t i = 0; i < n && i < 32 && r.ok(); i++) {
            uint16_t nid = r.u16();
            uint8_t owner = r.u8();
            entries.push_back({nid, owner});
        }
        if (r.ok())
            npc::set_guest_pack_owners(entries);
        return;
    }
    if (kind == K_PROMPT && is_guest() && from == 0) { // BUG-0525 / BUG-1712 (CRE-30) / BUG-1990 / BUG-1999: host-only prompt
        wire::creature_social::Prompt msg;
        if (!msg.read_body(id, r) || !social_logic::current_prompt(g_engaged, msg.id, msg.index, msg.count) ||
            !social_logic::prompt_matches_engage_seq(msg.seq, g_engage_seq))
            return;
        const uint8_t bar0_pct = (r.ok() && r.left() >= 1) ? r.u8() : 0; // BUG-2036: optional trailing bar-0 target
        int i = msg.index, n = msg.count;
        uint32_t type = msg.type, key = msg.key, anim = msg.anim;
        g_prompt_type = type;
        g_prompt_kind = key;
        g_prompts_in++;
        void* px = npc::proxy(id);
        if (px && !game::is_dead(px)) {
            // BUG-1624: play the full social ability on the proxy (VFX + sound + animation) when present on the
            // creature, falling back to raw CreaturePlayAnim(anim) if unavailable or cooling down.
            bool played_ab = false;
            if (g_social_sync_fix && a_PlayAbility) {
                int pi = ability_by_type(px, type);
                if (pi >= 0) {
                    top_up_social_cooldowns(px); // BUG-1984: play sound/VFX on consecutive identical prompts too
                    played_ab = play_ability(px, pi);
                }
            }
            if (!played_ab && a_PlayReaction)
                thiscall<int>(a_PlayReaction, px, anim, 1, -1);
        }
        g_prompt_anim = anim;
        g_prompt_npc = id;
        g_prompt_at = H->time_seconds();
        if (id == g_engaged) {
            g_prompt_received_for_engaged = true;
            g_prompt_open = true; // BUG-1984: open local answer window for this prompt
            g_prompt_round = i;
            g_engaged_at = g_prompt_at;
            top_up_social_cooldowns(game::avatar()); // BUG-1842
            void* m = meter_ui();
            bool vis = m && meter_visible(m) == 1;
            bool target_diff = (meter_target_npc() != id);
            bool hold_same = (g_meter_npc == id && (g_meter_won_at >= 0 || g_meter_fail_at >= 0));
            bool hidden_reopen = (!target_diff && !hold_same && g_meter_npc == id && !vis &&
                                  !social_logic::meter_has_pending_open(g_meter.tasks, id));
            if (g_meter_arc_fix && (target_diff || hold_same || g_meter_force_reset || hidden_reopen)) {
                bool fresh = target_diff || hold_same || g_meter_force_reset;
                float prev_frac = (!fresh && g_meter_won_at < 0 && g_meter_fail_at < 0) ? g_meter_frac : 0.f;
                float prev_b0 = (!fresh && g_meter_won_at < 0 && g_meter_fail_at < 0) ? g_meter_bar0_frac : 0.f;
                g_meter_force_reset = false;
                if (hold_same) {
                    g_meter_won_at = -1;
                    g_meter_fail_at = -1;
                    g_meter_frac = 0.f;
                    g_meter_bar0_frac = 0.f;
                    g_meter_drawn_frac = 0.f;
                    g_meter_drawn_bar0 = 0.f;
                    g_meter_drawn_bar1 = 0.f;
                }
                meter_task(0, id, 0, std::clamp(n, 1, 6)); // BUG-1611 / BUG-1841 / BUG-1859
                if (g_meter_polish_fix) {
                    if (prev_b0 > 0.005f)
                        meter_task(1, id, prev_b0, 1, true, 0x1u);
                    if (prev_frac > 0.005f)
                        meter_task(1, id, prev_frac, 1, true, 0x2u);
                } else if (prev_frac > 0.005f) {
                    meter_task(1, id, prev_frac);
                }
            }
            if (g_meter_polish_fix && g_meter_arc_fix) {
                g_meter_fail_at = -1;
                const float target_b0 = social_logic::decode_prompt_bar0_frac(bar0_pct, i, n);
                if (target_b0 > 0.005f) {
                    g_meter_bar0_frac = std::max(g_meter_bar0_frac, target_b0);
                    meter_task(1, id, g_meter_bar0_frac, 1, true, 0x1u); // BUG-2036: animate NPC target arc (bar 0)
                }
            }
        }
        if (C.prompt && id == g_engaged) {
            const char* kname = g_social_sync_fix ? social_logic::social_kind_name(key) : "";
            if (g_social_sync_fix && *kname) {
                std::string msg = std::string(i18n::tr("Answer it: ")) + i18n::tr(kname);
                if (n > 1)
                    msg += " (" + std::to_string(i + 1) + "/" + std::to_string(n) + ")";
                C.prompt(msg);
            } else if (n > 1) {
                C.prompt(std::string(i18n::tr("Answer it: ")) + std::to_string(i + 1) + "/" + std::to_string(n));
            }
        }
        return;
    }
    if (kind == K_GOAL && is_host() && from != 0) {
        ResourceKey k;
        k.instance = r.u32(); k.type = r.u32(); k.group = r.u32();
        int outcome = r.u8();
        float dna = r.f32();
        // EARLY-20 / GD-27: Creature Rivals never shares Goal Card DNA; Together shares in all DNA modes
        // (shared pool / own wallet into Host pool, or own_progress to Host + all same-world teammates once).
        if (creature_rivals::active() || own_world::peer_elsewhere(from))
            return;
        // a card pays when its species became allied (6) or extinct (5): the host's own table (the
        // one every guest follows) must say so too. Cap to legitimate Creature stage goal card rewards (<= 150 DNA).
        constexpr float kMaxGoalDna = 150.f;
        bool sane = r.ok() && std::isfinite(dna) && dna > 0.f && dna <= kMaxGoalDna && (outcome == 5 || outcome == 6);
        if (sane && !game::avatar() && g_goal_owe_fix) {
            if (g_goal_owed.size() < 64) {
                social_logic::OwedGoalReporter rep{from, g_slots.bind_or_current(from),
                                                   C.sess ? C.sess->player_key(from) : std::string{}};
                g_goal_owed.push_back({k, outcome, dna, std::move(rep)});
            }
            return;
        }
        if (sane && goal_outcome(k) == outcome && game::avatar() && host_goal_pay(k, outcome)) {
            float shown_dna = dna;
            if (own_progress::active()) {
                pay_host_own_progress_goal(dna);
                share_own_progress_goal(outcome, dna, from);
            } else {
                shown_dna = pay_host_together_dna(dna); // CC-04 + CC-16
            }
            if (C.feed) {
                char b[200];
                snprintf(b, sizeof b,
                         outcome == 6 ? i18n::tr("A species became our ally: +%d DNA")
                                      : i18n::tr("A goal was reached: +%d DNA"),
                         (int)(shown_dna + 0.5f));
                C.feed(b);
            }
        }
        return;
    }
    if (kind == K_PROGRESS && is_guest() && from == 0) {
        wire::creature_social::Progress msg;
        if (msg.read_body(id, r) && msg.id == g_engaged &&
            social_logic::progress_matches_engage_seq(msg.seq, g_engage_seq)) {
            int done = msg.done, needed = msg.needed;
            const float frac = std::min(1.f, (float)done / needed);
            g_meter_frac = std::max(g_meter_frac, frac); // BUG-1990: preserve progress if meter_ui() is transiently null
            void* m = meter_ui();
            bool vis = m && meter_visible(m) == 1;
            bool target_diff = (meter_target_npc() != id);
            bool hold_same = (g_meter_npc == id && (g_meter_won_at >= 0 || g_meter_fail_at >= 0));
            bool hidden_reopen = (!target_diff && !hold_same && g_meter_npc == id && !vis &&
                                  !social_logic::meter_has_pending_open(g_meter.tasks, id));
            if (g_meter_arc_fix && (target_diff || hold_same || g_meter_force_reset || hidden_reopen)) {
                void* px = npc::proxy(id);
                g_meter_force_reset = false;
                if (hold_same) {
                    g_meter_won_at = -1;
                    g_meter_fail_at = -1;
                    g_meter_frac = frac;
                    g_meter_bar0_frac = 0.f;
                    g_meter_drawn_frac = 0.f;
                    g_meter_drawn_bar0 = 0.f;
                    g_meter_drawn_bar1 = 0.f;
                }
                meter_task(0, id, 0, px ? rounds_needed(px) : 3);
                if (g_meter_polish_fix && g_meter_bar0_frac > 0.005f)
                    meter_task(1, id, g_meter_bar0_frac, 1, true, 0x1u);
            }
            const uint8_t prog_mask = (g_meter_polish_fix && g_meter_arc_fix && g_prompt_received_for_engaged) ? 0x2u : 0x3u;
            meter_task(1, id, frac, 1, true, prog_mask);
            if (done < needed && C.feed) {
                char b[128];
                snprintf(b, sizeof b, i18n::tr("Impressing: %d%%"), 100 * done / needed);
                C.feed(b);
            }
        }
        return;
    }
    if (kind == K_RESULT && is_guest() && from == 0) {
        wire::creature_social::Result msg;
        // BUG-1712 (CRE-30) / BUG-1999: reject NaN/Inf/negative/oversized DNA before take_gain or (int) cast
        if (!msg.read_body(id, r) || !social_logic::sane_result_dna(msg.dna))
            return;
        const uint8_t new_rel =
            social_logic::sanitize_result_relation((r.ok() && r.left() >= 1) ? static_cast<int>(r.u8()) : 0); // BUG-2036
        uint8_t player = msg.player;
        bool ok = msg.ok;
        uint32_t anim = msg.anim;
        float dna = msg.dna;
        uint16_t rseq = msg.seq;
        bool mine = player == C.sess->my_id();
        if (!social_logic::result_matches_engage_seq(mine, ok, rseq, g_engage_seq))
            return; // BUG-1984: ignore stale rejection from superseded engagement
        g_results_in++;
        void* px = npc::proxy(id);
        if (ok && px) {
            if (!creature_rivals::active() || mine)
                game::set_impressed(px, true);
            if (a_PlayReaction && !game::is_dead(px)) // BUG-1712 (CRE-30)
                thiscall<int>(a_PlayReaction, px, anim, 1, -1);
        } else if (px && anim && a_PlayReaction && !game::is_dead(px)) // BUG-0525: a failed game's animation
            thiscall<int>(a_PlayReaction, px, anim, 1, -1);
        const bool own = own_progress::active(); // BUG-1469: the friend's DNA is ours alone
        if (mine && ok && own && dna > 0.f)
            own_progress::take_gain(dna, "friend");
        bool recruited_mine = mine && ok && dna == 0.f && npc::pack_owner_of(id) == C.sess->my_id();
        if (mine && !ok)
            H->log(M, SK_INFO, "social: host ended social game with npc %u (%s)", id,
                   anim == kFailAnim ? "meter not full at end of prompts" : "refused");
        if (mine && C.feed)
            C.feed(recruited_mine ? i18n::tr("Recruited into your pack!")
                   : ok ? i18n::tr("Impressed! +") + std::to_string((int)(dna + 0.5f)) +
                              i18n::tr(own ? " DNA" : " DNA for the pack")
                   : anim == kFailAnim
                       ? i18n::tr("It lost interest: copy the move it shows with the same ability")
                       : i18n::tr("It does not want to socialize now"));
        if (mine && id == meter_target_npc()) {
            if (ok) {
                meter_task(2, id, 0, 1, !recruited_mine, 0x3u, new_rel); // BUG-1652 / BUG-1712 / BUG-1841 / BUG-2036
            } else if (g_meter_polish_fix && a_MeterFailDrain &&
                       (anim == kFailAnim || g_meter_drawn_bar0 > 0.005f || g_meter_drawn_bar1 > 0.005f ||
                        g_meter_frac > 0.005f || g_meter_bar0_frac > 0.005f)) {
                meter_task(5, id, 0, 1, false); // BUG-2036: fail drain animation (~0.85 s) before hide
            } else {
                meter_task(3, id, 0, 1, false);
            }
        }
        if (mine && g_engaged == id)
            clear_guest_engaged(true, false); // BUG-1859: clear SetTarget(nullptr, 0, 0) so BT 0x941BD4BF exits cleanly
    }
}

static void reset_social_state(bool session_end)
{
    // BUG-0808: the meter of a social game still open is hidden (meter_tick, which closes it, stops with the session)
    g_meter.finish(g_meter_npc, g_meter_end_fix, [](int npc) { meter_task(3, npc); });
    if (g_engaged >= 0)
        clear_avatar_target_if(g_engaged); // BUG-1859: release BT 0x941BD4BF before forgetting g_engaged
    g_engaged = -1;
    g_engaged_from_game = false;
    g_engaged_saw_social_stance = false;
    g_prompt_received_for_engaged = false;
    g_prompt_open = false;
    g_engage_seq = 0;
    g_deferred_social_clears.clear();
    g_meter_force_reset = false;
    g_meter_reopen_at = -100;
    g_engage_sent_at = -100;
    g_retry = {};
    g_prompt_round = -1;
    g_pre_engage_npc = -1;
    g_pre_engage_at = -100;
    g_pending_pre_engage_npc = -1;
    g_pending_pre_engage_until = -100;
    g_range_social_note_at = -100;
    g_host_busy_note_at = -100;
    g_meter_npc = -1;
    g_meter_frac = 0; // BUG-1715 (CRE-36): reset residual prompt/meter/host-session state on world & session end
    g_meter_bar0_frac = 0;
    g_meter_drawn_frac = 0;
    g_meter_drawn_bar0 = 0;
    g_meter_drawn_bar1 = 0;
    g_meter_won_at = -1;
    g_meter_fail_at = -1;
    g_meter_sample_at = -1;
    g_prompt_npc = -1;
    g_prompt_at = -100;
    g_prompt_anim = 0;
    g_prompt_type = 0;
    g_prompt_kind = 0;
    g_host_social_npc = {};
    g_host_social_at = -100;
    g_pending.clear();
    if (session_end)
        g_solo_handoff.reset_session(); // BUG-1527 / BUG-2196
    else
        g_solo_handoff.reset_world();
    g_solo_windows.reset();
    g_solo_dedup.clear();
    g_solo_pending.reset(); // BUG-2185
    g_pending_own_goal_dna.clear();
    g_pending_own_goal_queued = false;
    g_social_defer_gen++;
    if (session_end) {
        g_slots.clear_active();
        g_species_caps.reset();
        g_species_cap_sent = false;
    }
    g_goal_paid.clear();
    g_goal_owed.clear();
    g_games.clear();
    g_pre_holds.clear();
    g_rivals_impressed.clear(); // BUG-1553
    g_guest_pack_cap.clear(); // BUG-1256
    g_pack_sent_at = 0;
    g_have_table = false;
    g_host_table.clear();
    g_sent.clear();
}

void on_session_end() { reset_social_state(true); }
LIFECYCLE_HOOK("social.session", lifecycle::kSessionEnd, -55, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session
LIFECYCLE_HOOK("social.world", lifecycle::kWorldChange, -55, [](const lifecycle::Ctx&) { reset_social_state(false); }, true); // BUG-1674: reset on world change

std::string status()
{
    char b[900];
    if (is_host())
        snprintf(b, sizeof b,
                 "social(host): acts_in=%u impressed=%u recruited=%u refused=%u games=%u species_tx=%u species_legacy_refused=%u goal_dna_paid=%u "
                 "goal_dna_dropped=%u goal_owed=%u goal_owed_paid=%u prompts_sent=%u answers=%u answers_wrong=%u "
                 "answers_early=%u prompt_fails=%u games_forgotten=%u rel_mat=%u befriend_fix=%d npc_holds=%u guest_pts=%u host_sp=%u expired_told=%u can_hunt_sup=%u\n",
                 g_acts_in, g_impressed, g_recruited, g_refused, (unsigned)g_games.size(), g_table_tx,
                 g_table_legacy_refused, g_goal_dna_paid, g_goal_dna_dropped, (unsigned)g_goal_owed.size(),
                 g_goal_owed_paid, g_prompts_sent, g_answers, g_answers_wrong, g_answers_early, g_prompt_fails,
                 g_games_forgotten, g_rel_materialized, (int)g_guest_befriend_fix, g_npc_holds, g_guest_pts_used,
                 g_host_sp_added, g_expired_told, g_can_hunt_suppressed);
    else
        snprintf(b, sizeof b,
                 "social(guest): engaged=%d engages=%u reengages=%u acts_sent=%u results_in=%u species_rx=%u species_rejected=%u species_fixed=%u "
                 "events_dropped=%u cards_refreshed=%u goal_dna_sent=%u social_hits_dropped=%u bar_acts=%u bar_passed=%u "
                 "prompts_in=%u prompt_npc=%d prompt_anim=%08X prompt_age=%.1f table_forgot=%u prompt_type=%X prompt_kind=%u "
                 "kind_acts=%u,%u,%u,%u,%u befriend_fix=%d\n",
                 g_engaged, g_engages, g_reengages, g_acts_sent, g_results_in, g_table_rx, g_table_rejected,
                 g_table_fixed, g_events_dropped, g_cards_refreshed, g_goal_dna_dropped, g_social_hits_dropped,
                 g_bar_acts, g_bar_passed, g_prompts_in, g_prompt_npc, g_prompt_anim, H->time_seconds() - g_prompt_at,
                 g_table_forgot, g_prompt_type, g_prompt_kind, g_kind_acts[0], g_kind_acts[1], g_kind_acts[2],
                 g_kind_acts[3], g_kind_acts[4], (int)g_guest_befriend_fix);
    return b;
}

std::string solo_dump()
{
    char b[300];
    snprintf(b, sizeof b,
             "solo: fix=%d host_away=%d kept=%u entries=%zu inflight=%zu dropped=%u sent=%u old_host=%u applied=%u refused=%u\n",
             (int)g_solo_fix, (int)host_away(), g_solo_kept, g_solo_handoff.staged.v.size(),
             g_solo_handoff.inflight.size(), g_solo_handoff.staged.dropped, g_solo_sent, g_solo_old_host,
             g_solo_applied, g_solo_refused);
    std::string s = b;
    for (auto& e : g_solo_handoff.staged.v) {
        snprintf(b, sizeof b, "solo event %u species %08X x%u\n", e.event, e.key[0], e.count);
        s += b;
    }
    for (auto& e : g_solo_handoff.inflight) {
        snprintf(b, sizeof b, "solo inflight event %u species %08X x%u\n", e.event, e.key[0], e.count);
        s += b;
    }
    return s;
}

std::string pack_dump()
{
    std::string out = npc::guest_pack_status();
    char b[96];
    for (auto& [id, owner] : npc::pack_owners_snapshot()) {
        snprintf(b, sizeof b, "pack_member id=%u owner=%u\n", (unsigned)id, (unsigned)owner);
        out += b;
    }
    return out;
}

std::string species_dump()
{
    std::string out;
    char b[200];
    for (auto& r : read_table()) {
        snprintf(b, sizeof b, "species %08X/%08X/%08X relation=%d x=%u impressed=%u killed=%u\n", r.key[0], r.key[1],
                 r.key[2], r.relation, r.x, r.impressed, r.killed);
        out += b;
    }
    return out.empty() ? "no species records\n" : out;
}

// tests (BUG-0462): how the game sees each NPC's relation to the own avatar, per NPC net id (host: its NPCs,
// guest: the proxies): the record or else the creature's archetype tuning (+0xE84) +0x390 decides
// (GetRelationship 0xBA40E0, docs/re/creature.md#creature-relations); CreatureSocialMode is what the click uses
std::string relations_dump()
{
    struct U {
        std::string out;
        void* av;
        void* mgr;
    } u{{}, game::avatar(), rel_mgr()};
    if (!u.av || !u.mgr || !a_RelGet)
        return "no avatar\n";
    game::for_each_object(
        [](void* o, uint32_t noun, void* p) {
            auto* u = (U*)p;
            if (noun != 0x18EB45Eu || !game::object_alive(o) || IsBadReadPtr(o, 0x1680) || !game::species_profile(o))
                return true;
            int id = is_host() ? npc::host_id(o) : npc::proxy_id(o);
            if (id < 0 || u->out.size() > 12000)
                return true;
            uint8_t* t = *(uint8_t**)((uint8_t*)o + 0xE84);
            int def = t && !IsBadReadPtr(t + 0x390, 4) ? *(int*)(t + 0x390) : -1;
            int rel = thiscall<int>(a_RelGet, u->mgr, (uint8_t*)o + 0xB28, u->av, o);
            int mode = a_SocialMode ? thiscall<int>(a_SocialMode, o) : -1;
            char b[200];
            snprintf(b, sizeof b, "rel %d species=%08X tuning=%p default=%d relation=%d mode=%d herd=%p arch=%08X tkey=%08X%s\n", id,
                     game::species_key(o).instance, t, def, rel, mode, game::herd_of(o),
                     game::herd_of(o) ? *(uint32_t*)((uint8_t*)game::herd_of(o) + 0x88) : 0u,
                     t && !IsBadReadPtr(t - 4, 4) ? *(uint32_t*)(t - 4) : 0u, game::is_dead(o) ? " DEAD" : "");
            u->out += b;
            return true;
        },
        &u);
    return (u.out.empty() ? std::string("no NPCs\n") : u.out) + npc::tuning_status();
}

// tests (BUG-0205): a guest reports a goal card's reward for species <inst> the way goal_dna does
bool debug_send_goal(uint32_t inst, int outcome, float dna)
{
    if (!C.sess || C.sess->role() != net::Role::Client || !C.sess->connected())
        return false;
    net::Writer w;
    w.u8(K_GOAL);
    w.u16(0);
    w.u32(inst); w.u32(0x2B978C46u); w.u32(0x40626200u);
    w.u8((uint8_t)outcome);
    w.f32(dna);
    return C.sess->send_reliable_to(0, net::MSG_SOCIAL, w);
}

// tests: the host's record of a creature species (as the game's ApplyEvent keeps it), sent on change
bool debug_set_record(uint32_t inst, int relation, uint32_t impressed)
{
    void* mgr = rel_mgr();
    if (!mgr || !a_RelRecord)
        return false;
    ResourceKey k{inst, 0x2B978C46u, 0x40626200u};
    uint32_t* rec = thiscall<uint32_t*>(a_RelRecord, (uint8_t*)mgr + 0x20, &k);
    if (!rec)
        return false;
    rec[0] = (uint32_t)relation;
    rec[2] = impressed;
    return true;
}

// tests (BUG-1540): override [tuning+0x390] default relation of host NPC #id; returns old value or -1
int debug_set_default(uint16_t id, int rel)
{
    void* c = npc::host_npc(id);
    if (!c || !skg::readable((uint8_t*)c + 0xE84, 4))
        return -1;
    uint8_t* t = *(uint8_t**)((uint8_t*)c + 0xE84);
    if (!t || !skg::readable(t + 0x390, 4))
        return -1;
    int old = *(int*)(t + 0x390);
    *(int*)(t + 0x390) = rel;
    return old;
}

bool debug_event(uint32_t inst, int event)
{
    // BUG-0168: the game's own relationship event, as the avatar's egg node calls it (0xD716F0: event 6 when it walks
    // to an egg, 7 when it eats it; creature null, docs/re/creature.md#creature-npc-aggression). Event 7 makes the
    // species hostile (relation 5) through the game's own transition, as eating its egg does.
    void* mgr = rel_mgr();
    if (!mgr || !a_RelEvent || event < 0 || event > 7)
        return false;
    ResourceKey k{inst, 0x2B978C46u, 0x40626200u};
    bool native = apply_species_event(mgr, event, k);
    if (!native && social_logic::keep_own(g_solo_fix, is_guest(), host_away(), false)) {
        const uint32_t raw[3] = {k.instance, k.type, k.group};
        if (g_solo_handoff.add(raw, event))
            g_solo_kept++;
    }
    return true;
}

std::string debug_objects(uint32_t lo, uint32_t hi)
{
    struct U {
        uint32_t lo, hi;
        std::string out;
    } u{lo, hi, {}};
    game::for_each_object(
        [](void* o, uint32_t noun, void* p) {
            auto* u = (U*)p;
            uint32_t vt = *(uint32_t*)o;
            if (vt >= u->lo && vt < u->hi && u->out.size() < 4000) {
                char b[96];
                snprintf(b, sizeof b, "obj %p vt=%08X noun=%08X\n", o, vt, noun);
                u->out += b;
            }
            return true;
        },
        &u);
    return u.out;
}

// tests (BUG-0525): a creature's abilities as the social game reads them (+8 type, +0x10 the key the native
// session compares, +0x3C points) and its species' prompt candidates (profile +0x7A4: ability indices)
std::string abilities_dump(int id)
{
    void* c = id < 0 ? game::avatar() : is_host() ? npc::host_npc((uint16_t)id) : npc::proxy((uint16_t)id);
    if (!c)
        return "no such creature\n";
    std::string out;
    char b[200];
    int n = ability_count(c);
    for (int i = 0; i < n && i < 64; i++) {
        uint8_t* a = (uint8_t*)ability(c, i);
        if (!a || IsBadReadPtr(a, 0x108))
            continue;
        snprintf(b, sizeof b, "ab %d type=0x%X key=%u points=%.2f energy=%.2f kind=%d range=%.1f anim=%08X\n", i,
                 *(uint32_t*)(a + 8), *(uint32_t*)(a + 0x10), *(float*)(a + 0x3C), *(float*)(a + 0x104), *(int*)(a + 0x7C),
                 *(float*)(a + 0xA8), ability_anim(a)); // (anim: BUG-0891, what the ability plays)
        out += b;
        // the hit's extra effects (0xC20390: kinds at +0xB8..+0xBC, chances at +0xCC; kind 1 = stun for +0x80 s through
        // the victim's vt 0x94, docs/re/creature.md#creature-stun)
        int* k0 = *(int**)(a + 0xB8);
        int* k1 = *(int**)(a + 0xBC);
        float* ch = *(float**)(a + 0xCC);
        if (k0 && k1 > k0 && k1 - k0 < 16 && !IsBadReadPtr(k0, (k1 - k0) * 4)) {
            out += "   fx";
            for (int* q = k0; q < k1; q++) {
                float cv = ch && !IsBadReadPtr(ch + (q - k0), 4) ? ch[q - k0] : -1.f;
                snprintf(b, sizeof b, " %d:%.2f", *q, cv);
                out += b;
            }
            snprintf(b, sizeof b, " stun=%.2f\n", *(float*)(a + 0x80));
            out += b;
        }
    }
    uint8_t* sp = (uint8_t*)game::species_profile(c);
    if (sp && !IsBadReadPtr(sp + 0x7A4, 8)) {
        int* p0 = *(int**)(sp + 0x7A4);
        int* p1 = *(int**)(sp + 0x7A8);
        out += "prompts";
        for (int* q = p0; q && q < p1 && q - p0 < 32 && !IsBadReadPtr(q, 4); q++) {
            snprintf(b, sizeof b, " %d", *q);
            out += b;
        }
        out += "\n";
    }
    return out;
}

// tests (BUG-1242): every nest herd's species and the social kinds (+0x10) of its prompt candidates (species profile
// +0x7A4: indices into its ability vector +0x6D4), with the herd's home (+0x34) and its distance to the own avatar
std::string herds_dump()
{
    struct U {
        std::string out;
        net::Vec3 a;
    } u{{}, game::avatar() ? game::position(game::avatar()) : net::Vec3{}};
    game::for_each_object(
        [](void* o, uint32_t noun, void* p) {
            auto* u = (U*)p;
            if (noun != game::kHerdNoun || IsBadReadPtr(o, 0x220) || u->out.size() > 12000) // (the list's own objects)
                return true;
            uint8_t* sp = field<uint8_t*>(o, 0xA4);
            if (!sp || IsBadReadPtr(sp + 0x6D4, 8) || IsBadReadPtr(sp + 0x7A4, 8))
                return true;
            void** a0 = *(void***)(sp + 0x6D4);
            void** a1 = *(void***)(sp + 0x6D8);
            int na = a0 && a1 > a0 && a1 - a0 < 64 ? (int)(a1 - a0) : 0;
            int* p0 = *(int**)(sp + 0x7A4);
            int* p1 = *(int**)(sp + 0x7A8);
            auto& h = field<net::Vec3>(o, 0x34);
            void** m0 = field<void**>(o, 0x40);
            void** m1 = field<void**>(o, 0x44);
            void* m = m0 && m1 > m0 && !IsBadReadPtr(m0, 4) ? m0[0] : nullptr;
            char b[200];
            // the first member's species (a member is a creature of the same list: listed, noun cCreatureAnimal)
            snprintf(b, sizeof b, "herd %p species=%08X members=%d home=(%.1f %.1f %.1f) dist=%.0f profile=%p kinds=", o,
                     m && game::listed(m, 0x18EB45Eu) ? game::species_key(m).instance : 0u,
                     m0 && m1 >= m0 ? (int)(m1 - m0) : -1,
                     h.x, h.y, h.z, net::dist(h, u->a), (void*)sp);
            u->out += b;
            for (int* q = p0; q && q < p1 && q - p0 < 16 && !IsBadReadPtr(q, 4); q++) {
                uint8_t* ab = *q >= 0 && *q < na && !IsBadReadPtr(a0 + *q, 4) ? (uint8_t*)a0[*q] : nullptr;
                if (ab && !IsBadReadPtr(ab, 0x40))
                    snprintf(b, sizeof b, "%u:%X:%.0f,", *(uint32_t*)(ab + 0x10), *(uint32_t*)(ab + 8), *(float*)(ab + 0x3C));
                else
                    snprintf(b, sizeof b, "?,");
                u->out += b;
            }
            u->out += "\n";
            return true;
        },
        &u);
    return u.out.empty() ? std::string("no herds\n") : u.out;
}

// tests (BUG-1242): the HUD bar's slots (AbilityBar_ptr: row * 0x28 + column * 8 = the avatar's ability index, rows
// +0xC8, columns +0xCC, the buttons of row 0 / 1 are windows +0xD0 / +0xD4 + column) with each ability's type and kind
std::string bar_dump()
{
    static uintptr_t bp = H->sym("SporeCoop::AbilityBar_ptr");
    void* av = game::avatar();
    uint8_t* bar = bp ? *(uint8_t**)bp : nullptr;
    if (!av || !bar || IsBadReadPtr(bar, 0xD8))
        return "no bar\n";
    std::string out;
    char b[160];
    int rows = std::clamp(*(int*)(bar + 0xC8), 0, 5), cols = std::clamp(*(int*)(bar + 0xCC), 0, 5);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int idx = *(int*)(bar + r * 0x28 + c * 8);
            void* a = idx >= 0 && idx < ability_count(av) ? ability(av, idx) : nullptr;
            if (!a)
                continue;
            uint32_t win = r < 2 ? *(uint32_t*)(bar + (r ? 0xD4 : 0xD0)) + c : 0;
            snprintf(b, sizeof b, "slot row=%d col=%d idx=%d type=0x%X kind=%u win=%08X\n", r, c, idx, field<uint32_t>(a, 8),
                     field<uint32_t>(a, 0x10), win);
            out += b;
        }
    return out.empty() ? "bar empty\n" : out;
}

bool debug_goto(uint16_t id) // tests: the guest's avatar steps next to proxy #id (2.5 m)
{
    void* av = game::avatar();
    void* px = npc::proxy(id);
    if (!av || !px)
        return false;
    net::Vec3 a = game::position(av), p = game::position(px);
    float d = net::dist(a, p);
    if (d < 0.1f)
        return false;
    float k = 2.5f / d;
    net::Vec3 t{p.x + (a.x - p.x) * k, p.y + (a.y - p.y) * k, p.z + (a.z - p.z) * k};
    game::teleport(av, t, game::orientation(av));
    return true;
}

// tests (BUG-0525): the guest answers the engaged mirror #id with its ability of type <type> (any kind: a
// combat ability is an answer of another kind than the prompt's), as the key / bar path sends it
bool debug_answer(uint16_t id, uint32_t type)
{
    void* av = game::avatar();
    if (!is_guest() || !av || !npc::proxy(id))
        return false;
    int idx = ability_by_type(av, type);
    if (idx < 0)
        return false;
    play_ability(av, idx);
    void* a = ability(av, idx);
    send_act(id, type, a ? field<uint32_t>(a, 0x10) : 0u, a ? std::max(1.f, field<float>(a, 0x3C)) : 1.f, g_engage_seq);
    g_engaged_at = g_last_act = H->time_seconds();
    return true;
}

// tests (BUG-0994): the avatar posts the social stimulus to creature c's AI block through the game's BT_PostStimulus
// (its hooked entry: h_Post runs as for a click on it); then which proxy the guest engaged
std::string debug_post(void* c)
{
    static uintptr_t a = H->sym("SporeCoop::BT_PostStimulus");
    void* av = game::avatar();
    if (!a || !av || !c || !game::creature_listed(c))
        return "no avatar, no creature or no BT_PostStimulus\n";
    void* ai = *(void**)((uint8_t*)c + 0xB4C);
    if (!ai)
        return "the creature has no AI block\n";
    int e0 = g_engaged;
    uint32_t n0 = g_engages, g0 = npc::ai_lookup_gone();
    thiscall<void*>(a, (uint8_t*)ai + 8, kSocialStimulus, 0u, 1.0f, av);
    char b[200];
    snprintf(b, sizeof b, "posted to %p (ai %p): engaged %d -> %d, engages +%u, lookups skipped as gone +%u\n", c, ai, e0,
             g_engaged, g_engages - n0, npc::ai_lookup_gone() - g0);
    return b;
}

bool debug_social(uint16_t id, int slot)
{
    if (slot < 0) { // toggle the stimulus log
        g_log_posts = !g_log_posts;
        return true;
    }
    if (!is_guest() || !npc::proxy(id))
        return false;
    begin_guest_engage(id, H->time_seconds(), false, id != g_engaged);
    return act(slot);
}

} // namespace social
