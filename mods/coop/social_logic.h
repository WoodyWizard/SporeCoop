// The Creature stage's social rules that need no game (tests/npc_tests.cpp): the guest's species events of its own
// game while the host is away (BUG-1527) and the hold of a won social meter (BUG-1515).
//
// BUG-1527: while the host is away (its editor, a load: coop.cpp g_host_away) a guest plays its own game's animals.
// Its kills and impressions of them changed its game's species record (killed 0 -> 1 on the hunt card), and every
// 0.5 s the guest wrote the host's last table over it (social.cpp enforce_table): "the count goes up one, then back to
// zero". Now the guest keeps its own record while the host is away and keeps the events (SoloEvents); when the host is
// back the guest sends them (MSG_SOCIAL K_SOLO, a host of creature 1.3: kSoloMinor) and the host's game applies each
// through its own ApplyEvent (the extinction, the alliance and the cards follow); the guest takes the host's table
// again once one newer than the send came (or kSoloHoldS later).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "net/protocol.h"

namespace social_logic {

// the events a guest's own game makes that the host's game replays: 0 adult killed, 3 one creature impressed, 5 young
// killed (docs/re/creature.md: ApplyEvent 0xBA49E0). 2 (attacked) and the egg events are not kept: an attack only
// turns a relation for a while, the egg node runs on the host's own avatar.
inline bool solo_event(int event) { return event == 0 || event == 3 || event == 5; }

constexpr size_t kSoloMax = 32;      // species x event entries kept (a message holds at most this many)
constexpr uint16_t kSoloCountMax = 50; // events of one entry (a long hunt alone; a peer's larger count is refused)
constexpr double kSoloHoldS = 3.0;   // the guest takes the host's table again at the latest this long after the send
constexpr uint16_t kSoloMinor = 3;   // the creature family minor from which a host reads K_SOLO (WP-0 of 0.7.17)

struct SoloEvent {
    uint32_t key[3];
    uint8_t event;
    uint16_t count;
};

// the guest's events of its own game during one away time, one entry per species and event
struct SoloEvents {
    std::vector<SoloEvent> v;
    uint32_t dropped = 0; // events past kSoloMax entries or kSoloCountMax

    bool add(const uint32_t key[3], int event)
    {
        if (!solo_event(event))
            return false;
        for (auto& e : v)
            if (e.event == event && e.key[0] == key[0] && e.key[1] == key[1] && e.key[2] == key[2]) {
                if (e.count >= kSoloCountMax) {
                    dropped++;
                    return false;
                }
                e.count++;
                return true;
            }
        if (v.size() >= kSoloMax) {
            dropped++;
            return false;
        }
        v.push_back({{key[0], key[1], key[2]}, (uint8_t)event, 1});
        return true;
    }
    bool empty() const { return v.empty(); }
    void clear() { v.clear(); }
};

// guest: does an event of its own game count as its own (kept, not overwritten)? fix: social.solo_table; mirror: the
// event's creature is a proxy of a host NPC or a puppet (those are the host's, social.cpp drops them anyway)
inline bool keep_own(bool fix, bool guest, bool host_away, bool mirror) { return fix && guest && host_away && !mirror; }

// guest: write the host's table into the game now? Not while the host is away (fix), nor after a send of solo events
// until a table newer than the send came or kSoloHoldS passed
inline bool enforce_now(bool fix, bool host_away, double now, double sent_at, double table_at)
{
    if (!fix)
        return true;
    if (host_away)
        return false;
    if (sent_at >= 0 && table_at <= sent_at && now - sent_at < kSoloHoldS)
        return false;
    return true;
}

// host: is a received entry one to apply (the wire's bounds)
inline bool entry_ok(const SoloEvent& e) { return solo_event(e.event) && e.count >= 1 && e.count <= kSoloCountMax && e.key[0]; }

// BUG-1515: a won meter (won_at >= 0) is closed only kWinHold s after the win (fix: social.meter_hold)
inline bool meter_close_due(bool fix, double won_at, double now, double hold)
{
    return !fix || won_at < 0 || now - won_at >= hold;
}

// BUG-1540: on the host in Creature stage, when ApplyEvent runs for a creature whose species record still has
// relation 0 (undiscovered by the host), materialize rec[0] from GetRelationship(mgr, key, creature, nullptr)
// if it resolves to a wild species relation (1..5; 6 is player species / allied, 0 is unknown). Without this,
// naturally hostile predators (default 5) hit old_rel == new_rel (5 == 5) in ApplyEvent (0xBA4CDB), skip
// writing rec[0], and leave rec[0] == 0 so SpeciesGoal_Update and goal_outcome (creature == nullptr) see 0 != 5.
inline bool should_materialize_rel(bool fix, bool host, bool creature_stage, bool has_creature, int32_t rec_rel,
                                   int resolved_rel)
{
    return fix && host && creature_stage && has_creature && rec_rel == 0 && resolved_rel >= 1 && resolved_rel <= 5;
}

// ---------------- guest pack recruit (BUG-1256) ----------------
// Native Spore GetMaxMembers (0xD52DC0): min(brain_level, 3), 0 for brain 0.
constexpr uint16_t kPackMinor = 4; // creature 1.4 (0.7.99): K_PACK, K_DISMISS, trailing pack_limit in K_ENGAGE
constexpr int kMaxPackSize = 3;
constexpr uint8_t kNoOwner = 0xFF;

inline int pack_limit_for_brain(int brain_level, int hard_cap = kMaxPackSize)
{
    const int hi = std::max(kMaxPackSize, hard_cap);
    return std::clamp(brain_level, 0, hi);
}

enum class RecruitFail : uint8_t { Ok = 0, Disabled = 1, NotAllied = 2, AlreadyInPack = 3, PackFull = 4 };

inline RecruitFail can_recruit(bool fix, bool allied_or_kin, bool already_in_pack, int current_pack, int max_pack,
                               int hard_cap = kMaxPackSize)
{
    if (!fix)
        return RecruitFail::Disabled;
    if (!allied_or_kin)
        return RecruitFail::NotAllied;
    if (already_in_pack)
        return RecruitFail::AlreadyInPack;
    const int hi = std::max(kMaxPackSize, hard_cap);
    int cap = std::clamp(max_pack, 0, hi);
    if (cap <= 0 || current_pack >= cap)
        return RecruitFail::PackFull;
    return RecruitFail::Ok;
}

// Tracks which player owns each guest-recruited pack member (npc_id -> player_id, 1..7).
struct PackOwners {
    std::map<uint16_t, uint8_t> owners;

    int count_of(uint8_t player) const
    {
        int n = 0;
        for (auto& [id, p] : owners)
            if (p == player)
                n++;
        return n;
    }

    uint8_t owner_of(uint16_t id) const
    {
        auto it = owners.find(id);
        return it != owners.end() ? it->second : kNoOwner;
    }

    bool add(uint16_t id, uint8_t player, int max_pack, int hard_cap = kMaxPackSize)
    {
        if (player == 0 || player >= 8 || owners.count(id))
            return false;
        const int hi = std::max(kMaxPackSize, hard_cap);
        int cap = std::clamp(max_pack, 0, hi);
        if (cap <= 0 || count_of(player) >= cap)
            return false;
        owners[id] = player;
        return true;
    }

    bool remove(uint16_t id) { return owners.erase(id) > 0; }

    std::vector<uint16_t> release_player(uint8_t player)
    {
        std::vector<uint16_t> out;
        for (auto it = owners.begin(); it != owners.end();) {
            if (it->second == player) {
                out.push_back(it->first);
                it = owners.erase(it);
            } else
                ++it;
        }
        return out;
    }

    void clear() { owners.clear(); }
};

// ---------------- BUG-1560: guest pack across Creature Editor & save/reload ----------------
// cPosseSimulator serializes mNumTransientPosseMembers (+0x1C), while cCreatureAnimal never
// serializes mbTempPosseMember (+0xE68). CreatureUI rebuild on Creature Editor exit (0xD2CBD6)
// also checks only herd+0x192, not creature+0xE68, and in-place species evolution triggers
// npc_object_reused (retiring the old net id while keeping the creature in mPosseMembers).
struct TempCountCheck {
    int clamped = 0;
    bool drifted = false;
};

inline TempCountCheck reconcile_temp_count(int list_size, int cur_temp, int true_temp)
{
    int hi = list_size > 0 ? list_size : 0;
    int want = std::clamp(true_temp, 0, hi);
    return {want, cur_temp != want};
}

// Note: cPosseSimulator::AddMember removes a recruited creature from its herd (0xC6B5E0), so
// pack members normally have herd == nullptr; pooled creatures are distinguished by at_origin / !in_pack.
inline bool should_rebind_pack_member(bool fix, bool same_serial, bool alive, bool in_pack, bool at_origin)
{
    return fix && same_serial && alive && in_pack && !at_origin;
}

inline bool is_orphan_guest_temp(bool fix, bool guest_owned, bool pending_rebind, bool summoned_herd, bool temp_flag,
                                 uint32_t temp_timer)
{
    return fix && !guest_owned && !pending_rebind && !summoned_herd && temp_flag && temp_timer == 0;
}

inline bool should_block_host_posse_card(bool fix, bool is_host, bool guest_owned, bool pending_rebind, bool temp_flag)
{
    return fix && is_host && (guest_owned || pending_rebind || temp_flag);
}

inline bool should_strip_pack_on_save(bool fix, bool is_host, bool creature_stage, bool has_guest_members)
{
    return fix && is_host && creature_stage && has_guest_members;
}

inline bool should_strip_guest_pack_on_save(bool fix, bool is_guest, bool creature_stage, bool has_guest_proxies)
{
    return fix && is_guest && creature_stage && has_guest_proxies;
}

// ---------------- BUG-1624: guest social arc scaling, proxy anim isolation, and prompt clarity ----------------
// SocialMeter_AddSegment (0xE33A70) multiplies its frac argument by the FULL arc span ([+0x40] - [+0x3C]),
// not half; each of the two converging bars (bar 0 left, bar 1 right) therefore takes half of the progress delta.
inline float meter_bar_delta(bool fix, float drawn_frac, float target_frac)
{
    float clamped = std::clamp(target_frac, 0.0f, 1.0f);
    float delta = clamped - std::clamp(drawn_frac, 0.0f, 1.0f);
    if (delta <= 0.005f)
        return 0.0f;
    return fix ? (delta * 0.5f) : delta;
}

// Suppress host MSG_NPC_ANIM events/snapshots on the guest's currently engaged social proxy so host BT idle/wander
// animations and duplicate BUG-0464 relays do not overwrite or double-trigger the K_PROMPT animation.
inline bool should_suppress_proxy_anim(bool fix, bool guest, int engaged_id, uint16_t proxy_id, double now,
                                       double engaged_at, double prompt_at, double engage_ttl = 60.0)
{
    if (!fix || !guest || engaged_id < 0 || proxy_id != (uint16_t)engaged_id)
        return false;
    return (now - engaged_at <= engage_ttl) || (now - prompt_at <= 15.0);
}

inline const char* social_kind_name(uint32_t key)
{
    switch (key) {
    case 1: return "Sing";
    case 2: return "Dance";
    case 3: return "Charm";
    case 4: return "Pose";
    default: return "";
    }
}

// BUG-1712 (CRE-28): Encode social meter progress (score, needed) into two wire bytes (done, needed)
// without independent clamping to 255, which previously corrupted high-tier Alphas (needed=300..350 -> 255/255 at 25.5).
inline void encode_progress_bytes(float score, float needed, bool won, uint8_t& out_done, uint8_t& out_needed)
{
    int n_raw = std::max(1, (int)std::lround(needed * 10.f));
    int d_raw = std::clamp((int)std::lround(score * 10.f), 0, n_raw);
    if (n_raw <= 255) {
        out_needed = (uint8_t)n_raw;
        out_done = won ? out_needed : (uint8_t)std::min(d_raw, std::max(0, n_raw - 1));
        return;
    }
    out_needed = 255;
    if (won) {
        out_done = 255;
        return;
    }
    int scaled = (int)std::lround((double)d_raw * 255.0 / (double)n_raw);
    out_done = (uint8_t)std::clamp(scaled, 0, 254);
}

// BUG-1712 (CRE-30): Validate Guest K_RESULT DNA payload (reject NaN/Inf/negative/oversized).
inline bool sane_result_dna(float dna)
{
    return std::isfinite(dna) && dna >= 0.f && dna < 10000.f;
}

// P1-12: Sanitize proposed / hook-modified social win DNA reward into sane_result_dna() bounds [0, 9999].
inline float sanitize_social_dna_reward(float dna)
{
    if (!std::isfinite(dna) || dna <= 0.f)
        return 0.f;
    return std::min(dna, 9999.f);
}

// BUG-1841: Effective open social meter NPC after pending queue tasks execute (op 0 = open, op 3 = close).
template <typename Task>
inline int meter_effective_npc(int current_npc, const std::vector<Task>& tasks)
{
    int cur = current_npc;
    for (const auto& t : tasks) {
        if (t.op == 0)
            cur = t.npc;
        else if (t.op == 3)
            cur = -1;
    }
    return cur;
}

// BUG-1859 (P0-3): True when g_meter_tasks already has an uncancelled open (op 0) queued for `npc`.
template <typename Task>
inline bool meter_has_pending_open(const std::vector<Task>& tasks, int npc)
{
    bool opened = false;
    for (const auto& t : tasks) {
        if (t.op == 0 && t.npc == npc)
            opened = true;
        else if (t.op == 3 && (t.npc == npc || t.npc < 0))
            opened = false;
    }
    return opened;
}

// BUG-1859 (P2-7): Native SocialPropose (0x00DA44EC..0x00DA4539) reads tuning+0x424 rounds,
// adds +1 for adult alphas (age != 0 && alpha), and reduces by 1 for babies (age == 0, clamped >= 1).
inline int social_rounds_needed(int base_rounds, bool is_adult, bool is_alpha)
{
    int n = std::clamp(base_rounds, 1, 6);
    if (!is_adult)
        return std::max(1, n - 1);
    if (is_alpha)
        n++;
    return n;
}

// BUG-1859 (P0-2) / BUG-1984: Unblock status 5 (avatar BT 0x941BD4BF SocialResponse vs AI-less proxy) in Creature_SocialAbilityStatus.
// Once a prompted game is active and the current prompt has already been answered (prompt_received && !prompt_open),
// keep buttons greyed out (matching native 0x00D1E7D1) until the next prompt opens.
inline bool unblock_guest_social_status(int native_status, bool is_guest, bool in_creature, bool host_away, bool downed,
                                        int proxy_id, bool proxy_dead, int engaged_id, int proxy_social_mode,
                                        bool prompt_received, bool prompt_open = true)
{
    if (native_status != 5 || !is_guest || !in_creature || host_away || downed || proxy_id < 0 || proxy_dead)
        return false;
    if (engaged_id >= 0) {
        if (proxy_id != engaged_id)
            return false;
        if (prompt_received && !prompt_open)
            return false;
        return proxy_social_mode != 0 || prompt_received;
    }
    return proxy_social_mode != 0;
}

// BUG-1984 / BUG-1990: sequence matching for Creature social messages across rapid re-engagements.
// Either side having seq == 0 indicates a legacy peer without trailing sequence support (accepted).
inline bool social_seq_matches(uint16_t msg_seq, uint16_t current_seq)
{
    if (msg_seq == 0 || current_seq == 0)
        return true;
    return msg_seq == current_seq;
}

// BUG-1984 / BUG-1990: ignore a stale negative K_RESULT from a superseded engagement sequence on the same NPC.
inline bool result_matches_engage_seq(bool mine, bool ok, uint16_t result_seq, uint16_t current_seq)
{
    if (!mine || ok)
        return true;
    return social_seq_matches(result_seq, current_seq);
}

// BUG-1990: ignore stale K_PROMPT / K_PROGRESS / K_ACT / K_CANCEL from a superseded attempt on the same NPC.
inline bool prompt_matches_engage_seq(uint16_t prompt_seq, uint16_t current_seq)
{
    return social_seq_matches(prompt_seq, current_seq);
}
inline bool progress_matches_engage_seq(uint16_t progress_seq, uint16_t current_seq)
{
    return social_seq_matches(progress_seq, current_seq);
}
inline bool act_matches_game_seq(uint16_t act_seq, uint16_t game_seq)
{
    return social_seq_matches(act_seq, game_seq);
}
inline bool cancel_matches_game_seq(uint16_t cancel_seq, uint16_t game_seq)
{
    return social_seq_matches(cancel_seq, game_seq);
}

// A live replacement is due on the next outside-frame pump. Do not cancel the
// host's game solely because the local proxy is missing until that pump runs.
inline bool lost_target(bool present, bool dead, bool respawning, int engaged, int current)
{
    return dead || (!present && !respawning) || (current >= 0 && current != engaged);
}

// BUG-1942: only the engaged NPC can perform a guest prompt or change the re-click guard.
inline bool current_prompt(int engaged, uint16_t npc, int round, int total)
{
    return engaged == npc && round >= 0 && round < total;
}

// BUG-1941: the single animation retry belongs to one target, prompt and ability. A greeting
// (round -1) cannot carry a key into the first prompt. Re-sending the same prompt is harmless.
struct ReplyRetry {
    int index = -1, npc = -1, round = -1;
    uint32_t type = 0, kind = 0;
    double until = -100;

    bool pending(int engaged, int current_round, double now) const
    {
        return index >= 0 && engaged >= 0 && engaged == npc && current_round == round && now <= until;
    }

    bool matches(uint32_t current_type, uint32_t current_kind) const
    {
        return current_type == type && current_kind == kind;
    }
};

// BUG-1859 (P1-6): Suppress world target re-click auto-Sing during an active Dance/Charm/Pose prompt,
// while always allowing explicit HUD button clicks and keyboard presses.
inline bool block_reclick_sing(bool from_hud_bar_or_key, bool same_engaged_target, bool prompt_received,
                               uint32_t prompt_kind, uint32_t ability_kind)
{
    if (from_hud_bar_or_key || !same_engaged_target || !prompt_received)
        return false;
    return prompt_kind >= 2 && prompt_kind <= 4 && ability_kind == 1;
}

// BUG-1861: Keep a live Guest-owned packmate in g_hreg even if its Host AI did not tick for > 2.0 s,
// unless it is dead, unlisted/reused, or pooled at planet origin.
inline bool keep_idle_guest_packmate(bool recruit_fix, bool in_creature, bool ref_alive, bool dead, bool guest_owned,
                                     bool at_origin)
{
    return recruit_fix && in_creature && ref_alive && !dead && guest_owned && !at_origin;
}

// BUG-2025 (updating BUG-1845): In Together mode, Host and Own-Species Guests share the single home nest
// (avatar_herd). Allow Guests in Together (including Own-Species) to recruit non-player adult nestmates from
// the shared home nest when they have free pack slots, while blocking babies and player avatars (and keeping
// non-recruit befriend-for-DNA blocked via is_host_family_blocked).
inline bool together_guest_can_recruit_target(bool guest_same_species_as_host, bool target_is_host_herd,
                                              bool target_is_host_species, bool target_is_guest_species,
                                              int target_rel, bool target_is_adult = true,
                                              bool target_is_player = false)
{
    if (target_is_player)
        return false;
    if (target_is_host_herd || target_is_host_species)
        return target_is_adult;
    return (target_rel == 6) || (guest_same_species_as_host && target_is_host_species) || target_is_guest_species;
}

// BUG-2026: Require at least max(2, n - 1) answered prompts on multi-round socials (n >= 2) so a high-level
// player cannot one-shot a 2-round social on round 1/2, while never penalizing same-level players.
constexpr double kMeterFillS = 0.9;
constexpr double kPromptTimeoutGapS = 0.8;

inline int min_social_rounds_to_win(int total_rounds)
{
    return total_rounds <= 1 ? 1 : std::max(2, total_rounds - 1);
}

inline float apply_social_round_score(float prev_score, float gain, float needed, float prefix_points,
                                      int round_idx, int total_rounds, bool& out_won)
{
    float next = prev_score + gain;
    const int min_r = min_social_rounds_to_win(total_rounds);
    if (total_rounds >= 2 && (round_idx + 1) < min_r && needed > 0.f) {
        const float frac_cap = needed * (static_cast<float>(round_idx + 1) / static_cast<float>(min_r));
        const float safe_cap = std::max(prefix_points, frac_cap);
        const float hard_ceiling = std::max(0.f, needed - 0.1f);
        const float cap = std::min(safe_cap, hard_ceiling);
        if (next > cap)
            next = cap;
        out_won = false;
        return next;
    }
    out_won = (next + 1e-3f >= needed);
    return next;
}

inline float meter_anim_t(double now, double start_at, double duration = kMeterFillS)
{
    if (!std::isfinite(now) || !std::isfinite(start_at) || !std::isfinite(duration) || duration <= 0.0)
        return 1.0f;
    return static_cast<float>(std::clamp((now - start_at) / duration, 0.0, 1.0));
}

// BUG-2036: Creature cSocialMeter polish on Guests:
// 1. Optional trailing bar-0 target byte in K_PROMPT (1..255 -> cumulative NPC prompt arc fraction; 0 = legacy fallback).
// 2. Optional trailing post-win relation byte in K_RESULT (1..6 -> immediate smiley face update; 0 = local fallback).
// 3. Animated fail drain hold (~0.85 s) before hiding cSocialMeter on K_RESULT failure.
constexpr double kFailHoldS = 0.85;

inline uint8_t encode_prompt_bar0_byte(float prefix_points, float needed)
{
    if (!std::isfinite(prefix_points) || !std::isfinite(needed) || needed <= 0.f || prefix_points <= 0.f)
        return 0;
    const double scaled = (static_cast<double>(prefix_points) / static_cast<double>(needed)) * 255.0;
    return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(scaled)), 1, 255));
}

inline float decode_prompt_bar0_frac(uint8_t wire_byte, int round_idx, int total_rounds)
{
    if (wire_byte > 0)
        return std::clamp(static_cast<float>(wire_byte) / 255.0f, 0.0f, 1.0f);
    if (total_rounds > 0 && round_idx >= 0)
        return std::clamp(static_cast<float>(round_idx + 1) / static_cast<float>(total_rounds), 0.0f, 1.0f);
    return 0.0f;
}

inline uint8_t sanitize_result_relation(int rel)
{
    return (rel >= 1 && rel <= 6) ? static_cast<uint8_t>(rel) : 0u;
}

inline int effective_win_relation(bool fix, uint8_t wire_rel, int local_rel)
{
    if (fix && wire_rel >= 1 && wire_rel <= 6)
        return static_cast<int>(wire_rel);
    return local_rel;
}

inline bool meter_fail_close_due(bool fix, double fail_at, double now, double hold = kFailHoldS)
{
    if (!fix || fail_at < 0.0 || !std::isfinite(fail_at) || !std::isfinite(now))
        return true;
    return (now - fail_at) >= hold;
}

// P0-08: cSpeciesRelationshipManager::ApplyEvent (EP1 0x00BA4A00) unconditionally dereferences
// animal->GetHerd() (+0x1674) at +0x85 on events 0, 3, and 5 (EP1 0x00BA4B24 / 0x00BA4C70).
// Recruited pack members are detached from their herd (mHerd == nullptr), so species-event lookups
// must require a live herd and exclude pack members.
inline bool species_event_creature_ok(bool has_herd, bool in_pack)
{
    return has_herd && !in_pack;
}

inline bool apply_event_needs_herd(int event)
{
    return event == 0 || event == 3 || event == 5;
}

// P1-13 / VA-P1-22: Sanitize cSpeciesArchetype thresholds (+0x400 kills, +0x404 neutral, +0x408 friendly,
// +0x40C allied) and apply fallback record transitions including Friendly (4), rec[1]++ on entry to 4,
// and zeroing rec[3] (kills) on event == 3 (matching EP1 ApplyEvent 0x00BA4B54 -> 0x00BA4480).
inline uint32_t sanitize_extinction_kills(uint32_t raw_ext)
{
    return (raw_ext >= 1u && raw_ext <= 64u) ? raw_ext : 3u;
}

struct SpeciesThresholds {
    uint32_t ext_kills = 3u;
    uint32_t imp_neutral = 1u;
    uint32_t imp_friendly = 2u;
    uint32_t imp_allied = 3u;
    uint32_t angry_kills = 1u; // CC-37: cSpeciesArchetype+0x3FC mNumKillsForAngry
};

inline SpeciesThresholds sanitize_species_thresholds(uint32_t raw_ext, uint32_t raw_neut, uint32_t raw_friend,
                                                     uint32_t raw_ally, uint32_t raw_angry = 1u)
{
    SpeciesThresholds th{};
    th.ext_kills = sanitize_extinction_kills(raw_ext);
    th.angry_kills = (raw_angry >= 1u && raw_angry <= 64u) ? raw_angry : 1u;
    if (raw_ally >= 1u && raw_ally <= 64u) {
        th.imp_allied = raw_ally;
        th.imp_friendly = (raw_friend <= raw_ally) ? raw_friend : 0u;
        th.imp_neutral = (raw_neut <= raw_ally) ? raw_neut : 0u;
    }
    return th;
}

inline void apply_species_record_step_ex(int event, const SpeciesThresholds& th, uint32_t& rel,
                                         uint32_t& friendly_cnt, uint32_t& imp, uint32_t& kills)
{
    if (event == 0 || event == 5) {
        kills++;
        if (event == 5) {
            // EP1 ApplyEvent (0x00BA4C96..0x00BA4CCC): baby kill always flips relation to Hostile (5).
            rel = 5u;
        } else if (th.ext_kills > 0u && kills >= th.ext_kills) {
            rel = 5u;
        } else if (th.angry_kills > 0u && kills >= th.angry_kills) {
            // EP1 ApplyEvent (0x00BA4C38..0x00BA4C57): kills >= mNumKillsForAngry (+0x3FC) flips to
            // Scared/Annoyed (1) when friendly_cnt <= 1 && rel != 5, otherwise Hostile (5).
            if (friendly_cnt <= 1u && rel != 5u)
                rel = 1u;
            else
                rel = 5u;
        } else if (rel == 0u) {
            rel = 1u;
        }
    } else if (event == 3) {
        kills = 0u;
        imp++;
        const uint32_t old_rel = rel;
        uint32_t nx = rel;
        if (th.imp_allied > 0u && imp >= th.imp_allied) {
            nx = 6u;
        } else if (th.imp_friendly > 0u && imp >= th.imp_friendly) {
            if (nx < 4u || nx == 5u)
                nx = 4u;
        } else if (th.imp_neutral > 0u && imp >= th.imp_neutral) {
            if (nx < 3u || nx == 5u)
                nx = 3u;
        }
        if (nx != old_rel && nx == 4u)
            friendly_cnt++;
        rel = nx;
    }
}

inline void apply_species_record_step(int event, uint32_t ext_need, uint32_t& rel, uint32_t& imp, uint32_t& kills)
{
    uint32_t dummy_friendly = 0u;
    SpeciesThresholds th{ext_need, 1u, 2u, 3u, 1u};
    apply_species_record_step_ex(event, th, rel, dummy_friendly, imp, kills);
}

// CC-19: On Host in Creature Rivals, temporarily clear pack bit 0x100 on Guest packmates (pack_owner in 1..7)
// across native cCreatureBase::CanHunt (EP1 0x00C03010) so Host socializing with species X does not block
// rival Guests' packmates from hunting species X. Never clear 0x100 on Host's own packmates (pack_owner == 0).
inline bool should_unmask_pack_for_can_hunt(bool is_host, bool rivals_active, bool in_creature, uint8_t pack_owner,
                                            bool has_pack_bit)
{
    return is_host && rivals_active && in_creature && pack_owner >= 1u && pack_owner < 8u && has_pack_bit;
}

// P1-14: Keep Siren Song stimulus/goal timer >= 1.0 s while Guest social is active, and apply vanilla's
// 2.0x social score multiplier (EP1 0x01582F24, read at 0x00D9B112) when Siren Song is active on the NPC.
inline float clamp_siren_song_timer(float cur_timer, float min_timer = 1.0f)
{
    return (!std::isfinite(cur_timer) || cur_timer < min_timer) ? min_timer : cur_timer;
}

inline float apply_siren_song_score(float pts, bool has_siren, float mult)
{
    if (!has_siren)
        return pts;
    const float safe_mult = (std::isfinite(mult) && mult > 0.0f && mult <= 10.0f) ? mult : 2.0f;
    return pts * safe_mult;
}

// P1-15 / VA-P1-25: Mirror vanilla CanHunt (EP1 0x00C03010) social-target suppression using a player bitmask
// (bit 1u << player) so 3-4p simultaneous socials on the same species never abort each other.
inline bool should_suppress_can_hunt(bool is_host, bool in_creature, bool hunter_is_player_or_pack,
                                     bool target_is_exact_guest_social, uint32_t target_species_social_mask,
                                     bool rivals_active, uint8_t hunter_owner)
{
    if (!is_host || !in_creature || !hunter_is_player_or_pack)
        return false;
    if (target_is_exact_guest_social)
        return true;
    if (target_species_social_mask != 0u) {
        if (!rivals_active)
            return true;
        return hunter_owner < 32u && ((target_species_social_mask & (1u << hunter_owner)) != 0u);
    }
    return false;
}

// BUG-2185: Per-slot occupant incarnation tracking and pending solo species event queue.
struct SlotToken {
    uint32_t gen = 0;         // monotonic local incarnation for this slot (nonzero while occupied/bound)
    uint32_t join_serial = 0; // lifecycle::Ctx::join_serial when known (0 if synthetic/unbound)
    bool operator==(const SlotToken&) const = default;
    explicit operator bool() const { return gen != 0; }
};

struct SlotIncarnation {
    uint32_t gen = 0;
    uint32_t join_serial = 0;
    uint32_t next_gen = 1;

    SlotToken bind_or_current()
    {
        if (gen == 0) {
            gen = next_gen++;
            if (gen == 0)
                gen = next_gen++;
        }
        return {gen, join_serial};
    }
    SlotToken on_join(uint32_t serial)
    {
        gen = next_gen++;
        if (gen == 0)
            gen = next_gen++;
        join_serial = serial;
        return {gen, join_serial};
    }
    void on_leave()
    {
        gen = 0;
        join_serial = 0;
    }
    bool matches(const SlotToken& tok) const
    {
        return tok.gen != 0 && gen == tok.gen && join_serial == tok.join_serial;
    }
};

struct SlotTable {
    static constexpr size_t kSlots = 8;
    SlotIncarnation slots[kSlots]{};

    SlotToken bind_or_current(uint8_t id)
    {
        return (id > 0 && id < kSlots) ? slots[id].bind_or_current() : SlotToken{};
    }
    SlotToken current(uint8_t id) const
    {
        return (id > 0 && id < kSlots && slots[id].gen != 0) ? SlotToken{slots[id].gen, slots[id].join_serial}
                                                             : SlotToken{};
    }
    SlotToken on_join(uint8_t id, uint32_t serial)
    {
        return (id > 0 && id < kSlots) ? slots[id].on_join(serial) : SlotToken{};
    }
    void on_leave(uint8_t id)
    {
        if (id > 0 && id < kSlots)
            slots[id].on_leave();
    }
    bool matches(uint8_t id, const SlotToken& tok) const
    {
        return id > 0 && id < kSlots && slots[id].matches(tok);
    }
    void clear_active()
    {
        for (auto& s : slots)
            s.on_leave();
    }
};

struct PendingSoloEntry {
    uint8_t from = 0;
    uint32_t world = 0;
    uint32_t gen = 0;
    SlotToken owner{};
    SoloEvent e{};
};

struct SoloPendingQueue {
    static constexpr size_t kMaxEntries = 128;
    std::vector<PendingSoloEntry> entries;
    bool queued = false;
    uint32_t defer_gen = 1;

    bool push(uint8_t from, uint32_t world, SlotToken owner, const SoloEvent& e)
    {
        if (!owner || entries.size() >= kMaxEntries)
            return false;
        entries.push_back({from, world, defer_gen, owner, e});
        return true;
    }

    size_t forget_player(uint8_t id)
    {
        const size_t before = entries.size();
        std::erase_if(entries, [id](const PendingSoloEntry& p) { return p.from == id; });
        return before - entries.size();
    }

    size_t held_for(uint8_t id) const
    {
        size_t n = 0;
        for (const auto& p : entries)
            n += (p.from == id) ? 1u : 0u;
        return n;
    }

    std::vector<PendingSoloEntry> detach()
    {
        queued = false;
        std::vector<PendingSoloEntry> out;
        out.swap(entries);
        return out;
    }

    bool entry_valid(const PendingSoloEntry& p, uint32_t cur_world, const SlotTable& slots,
                     bool peer_elsewhere) const
    {
        return p.gen == defer_gen && p.world == cur_world && !peer_elsewhere && slots.matches(p.from, p.owner);
    }

    void reset()
    {
        entries.clear();
        queued = false;
        defer_gen++;
    }
};

// BUG-2188: Bind delayed K_GOAL reporter exemption to the original participant (incarnation + stable key)
// so a replacement guest taking the freed slot never inherits the reporter's live_dna exemption, while
// genuine rejoin, remaining live teammates, host credit, and deduplication continue to work.
struct OwedGoalReporter {
    uint8_t slot = 0;
    SlotToken token{};
    std::string player_key;

    template <typename PlayerKeyFn, typename ElsewhereFn>
    uint8_t resolve_exempt_slot(const std::vector<uint8_t>& connected_guests, const SlotTable& slots,
                                PlayerKeyFn&& key_of, ElsewhereFn&& is_elsewhere) const
    {
        if (slot != 0 && slots.matches(slot, token)) {
            for (uint8_t id : connected_guests) {
                if (id == slot)
                    return is_elsewhere(id) ? uint8_t(0) : id;
            }
        }
        if (!player_key.empty()) {
            for (uint8_t id : connected_guests) {
                if (id != 0 && !is_elsewhere(id) && key_of(id) == player_key)
                    return id;
            }
        }
        return 0;
    }

    bool same_occupant_elsewhere(const SlotTable& slots, bool slot_elsewhere) const
    {
        return slot != 0 && slots.matches(slot, token) && slot_elsewhere;
    }
};

template <typename LiveDnaFn, typename ElsewhereFn>
inline std::vector<uint8_t> select_own_progress_goal_recipients(const std::vector<uint8_t>& connected_guests,
                                                                uint8_t exempt_guest, LiveDnaFn&& has_live_dna,
                                                                ElsewhereFn&& is_elsewhere)
{
    std::vector<uint8_t> out;
    for (uint8_t id : connected_guests) {
        if (id == 0 || is_elsewhere(id))
            continue;
        if ((exempt_guest != 0 && id == exempt_guest) || has_live_dna(id))
            out.push_back(id);
    }
    return out;
}

// BUG-2196: Per-guest, per-away-period solo species handoff with bounded editing wait and negotiated ACK.
constexpr double kSoloReturnWindowS = 25.0;      // active-in-Creature window once the guest is back with the host
constexpr double kSoloEditorWaitMaxS = 600.0;    // bounded total wait while the guest stays in an editor/load
constexpr double kSoloAckRetryS = 2.0;           // retry cadence when talking to an ACK-capable host
constexpr double kSoloAckMaxWaitS = 30.0;        // bounded guest wait for acceptance
constexpr double kSoloLegacyAckFallbackS = kSoloHoldS; // 3.0 s fallback when talking to a legacy <= 0.8.15 host
constexpr uint16_t kSoloTailMagic = 0x534Cu;     // 'SL': optional trailer on Guest -> Host K_SOLO (ignored by <= 0.8.15)
constexpr uint16_t kSoloAckMagic = 0x534Bu;      // 'SK': Host -> Guest K_SOLO ACK id (ignored by <= 0.8.15 guests)

enum class SoloAckStatus : uint8_t { Accepted = 1, Rejected = 2, RetryLater = 3 };
enum class SoloBatchDecision : uint8_t { Accept = 0, DuplicateAck = 1, RetryLater = 2, Reject = 3 };

inline void write_solo_batch(net::Writer& w, uint8_t k_solo_kind, const std::vector<SoloEvent>& events,
                             uint32_t batch_id)
{
    w.u8(k_solo_kind);
    w.u16(0); // common MSG_SOCIAL header id: none
    const size_t n = std::min(events.size(), kSoloMax);
    w.u8(static_cast<uint8_t>(n));
    for (size_t i = 0; i < n; ++i) {
        const auto& e = events[i];
        w.u8(e.event);
        w.u32(e.key[0]);
        w.u32(e.key[1]);
        w.u32(e.key[2]);
        w.u16(e.count);
    }
    if (batch_id != 0) {
        w.u16(kSoloTailMagic);
        w.u32(batch_id);
    }
}

inline bool read_solo_batch_body(net::Reader& r, std::vector<SoloEvent>& out, uint32_t& out_batch_id)
{
    out.clear();
    out_batch_id = 0;
    const uint8_t n = r.u8();
    if (!r.ok() || n > kSoloMax)
        return false;
    out.reserve(n);
    for (uint8_t i = 0; i < n && r.ok(); ++i) {
        SoloEvent e{};
        e.event = r.u8();
        e.key[0] = r.u32();
        e.key[1] = r.u32();
        e.key[2] = r.u32();
        e.count = r.u16();
        out.push_back(e);
    }
    if (!r.ok())
        return false;
    if (r.left() >= 6) {
        const uint16_t magic = r.u16();
        const uint32_t bid = r.u32();
        if (r.ok() && magic == kSoloTailMagic && bid != 0)
            out_batch_id = bid;
    }
    return r.ok();
}

inline void write_solo_ack(net::Writer& w, uint8_t k_solo_kind, uint32_t batch_id, SoloAckStatus status)
{
    w.u8(k_solo_kind);
    w.u16(kSoloAckMagic);
    w.u32(batch_id);
    w.u8(static_cast<uint8_t>(status));
}

inline bool read_solo_ack_body(uint16_t id, net::Reader& r, uint32_t& out_batch_id, SoloAckStatus& out_status)
{
    if (id != kSoloAckMagic)
        return false;
    const uint32_t bid = r.u32();
    const uint8_t st = r.u8();
    if (!r.ok() || bid == 0 || st < 1 || st > 3)
        return false;
    out_batch_id = bid;
    out_status = static_cast<SoloAckStatus>(st);
    return true;
}

struct GuestSoloWindow {
    uint32_t away_epoch = 0;
    SlotToken owner{};
    double host_returned_at = -1e9;
    double last_tick_at = -1e9;
    double guest_here_s = 0.0;
    bool was_here = false;
    bool handoff_done = false;
    uint32_t accepted_batch_id = 0;
};

struct HostSoloWindows {
    static constexpr size_t kSlots = 8;
    uint32_t away_epoch = 0;
    bool host_was_away = false;
    double host_returned_at = -1e9;
    GuestSoloWindow by_slot[kSlots]{};

    template <typename PeerHereFn>
    bool step_host(bool host_away_now, double now, const std::vector<uint8_t>& connected_guests, SlotTable& slots,
                   PeerHereFn&& is_peer_here)
    {
        if (host_away_now) {
            host_was_away = true;
            return false;
        }
        if (host_was_away) {
            host_was_away = false;
            host_returned_at = now;
            away_epoch++;
            if (away_epoch == 0)
                away_epoch = 1;
            bool present[kSlots]{};
            for (uint8_t id : connected_guests) {
                if (id == 0 || id >= kSlots)
                    continue;
                present[id] = true;
                const bool here = is_peer_here(id);
                by_slot[id] = {away_epoch, slots.bind_or_current(id), now, now, 0.0, here, false, 0u};
            }
            for (size_t id = 1; id < kSlots; ++id)
                if (!present[id])
                    by_slot[id] = {};
            return true;
        }
        for (uint8_t id : connected_guests) {
            if (id == 0 || id >= kSlots)
                continue;
            GuestSoloWindow& w = by_slot[id];
            if (w.away_epoch == 0 || w.away_epoch != away_epoch || w.handoff_done)
                continue;
            if (!slots.matches(id, w.owner)) {
                w = {};
                continue;
            }
            const bool now_here = is_peer_here(id);
            if (w.was_here && w.last_tick_at >= 0.0 && now > w.last_tick_at)
                w.guest_here_s += (now - w.last_tick_at);
            w.was_here = now_here;
            w.last_tick_at = now;
        }
        return false;
    }

    SoloBatchDecision evaluate_batch(uint8_t from, double now, uint32_t batch_id, bool host_in_creature,
                                     bool host_ready_services, bool peer_elsewhere, bool peer_here,
                                     const SlotTable& slots) const
    {
        if (from == 0 || from >= kSlots || peer_elsewhere)
            return SoloBatchDecision::Reject;
        if (!host_in_creature || !host_ready_services)
            return batch_id != 0 ? SoloBatchDecision::RetryLater : SoloBatchDecision::Reject;
        const GuestSoloWindow& w = by_slot[from];
        if (w.away_epoch == 0 || w.away_epoch != away_epoch || !slots.matches(from, w.owner))
            return SoloBatchDecision::Reject;
        if (w.handoff_done) {
            if (batch_id != 0 && w.accepted_batch_id == batch_id)
                return SoloBatchDecision::DuplicateAck;
            return SoloBatchDecision::Reject;
        }
        const double total_elapsed = now - w.host_returned_at;
        if (total_elapsed < 0.0 || total_elapsed > kSoloEditorWaitMaxS)
            return SoloBatchDecision::Reject;
        double eff_here = w.guest_here_s;
        if (w.was_here && peer_here && w.last_tick_at >= 0.0 && now > w.last_tick_at)
            eff_here += (now - w.last_tick_at);
        if (eff_here > kSoloReturnWindowS)
            return SoloBatchDecision::Reject;
        return SoloBatchDecision::Accept;
    }

    void mark_accepted(uint8_t from, uint32_t batch_id)
    {
        if (from > 0 && from < kSlots) {
            by_slot[from].handoff_done = true;
            by_slot[from].accepted_batch_id = batch_id;
        }
    }

    void forget_player(uint8_t id)
    {
        if (id < kSlots)
            by_slot[id] = {};
    }

    void reset()
    {
        away_epoch = 0;
        host_was_away = false;
        host_returned_at = -1e9;
        for (auto& w : by_slot)
            w = {};
    }
};

struct GuestSoloHandoff {
    SoloEvents staged;
    std::vector<SoloEvent> inflight;
    uint32_t batch_id = 0;
    uint32_t next_batch_id = 1;
    double first_sent_at = -1.0;
    double last_sent_at = -1.0;
    double retry_after = -1.0;
    double accepted_at = -1.0;
    bool host_supports_ack = false;

    bool has_pending() const { return !staged.empty() || !inflight.empty(); }
    bool add(const uint32_t key[3], int event) { return staged.add(key, event); }

    bool hold_table(bool fix, bool host_away, double now, double table_rx_at) const
    {
        if (!fix)
            return false;
        if (host_away || !staged.empty() || !inflight.empty())
            return true;
        if (accepted_at >= 0.0 && table_rx_at <= accepted_at && now - accepted_at < kSoloHoldS)
            return true;
        return false;
    }

    bool poll_send(bool in_creature, bool host_away, bool host_reads_solo, double now, double table_rx_at,
                   std::vector<SoloEvent>& out_events, uint32_t& out_batch_id, bool* dropped_old_host = nullptr)
    {
        if (!in_creature || host_away)
            return false;
        if (!host_reads_solo) {
            if (has_pending()) {
                if (dropped_old_host)
                    *dropped_old_host = true;
                staged.clear();
                inflight.clear();
                batch_id = 0;
                first_sent_at = last_sent_at = retry_after = -1.0;
            }
            return false;
        }
        if (!inflight.empty() && !staged.empty()) {
            SoloEvents merged;
            merged.v = std::move(inflight);
            inflight.clear();
            for (const auto& e : staged.v) {
                for (uint16_t i = 0; i < e.count; ++i)
                    merged.add(e.key, e.event);
            }
            staged.dropped += merged.dropped;
            staged.clear();
            inflight = std::move(merged.v);
            batch_id = 0;
        }
        if (inflight.empty()) {
            if (staged.empty())
                return false;
            inflight = std::move(staged.v);
            staged.clear();
            batch_id = 0;
        }
        if (batch_id == 0) {
            batch_id = next_batch_id++;
            if (batch_id == 0)
                batch_id = next_batch_id++;
            first_sent_at = now;
            last_sent_at = now;
            retry_after = now + kSoloAckRetryS;
            out_events = inflight;
            out_batch_id = batch_id;
            return true;
        }
        if (!host_supports_ack) {
            if ((table_rx_at > first_sent_at && now - first_sent_at >= 0.5) ||
                now - first_sent_at >= kSoloLegacyAckFallbackS) {
                accepted_at = first_sent_at;
                inflight.clear();
                batch_id = 0;
                first_sent_at = last_sent_at = retry_after = -1.0;
            }
            return false;
        }
        if (now - first_sent_at >= kSoloAckMaxWaitS) {
            inflight.clear();
            batch_id = 0;
            first_sent_at = last_sent_at = retry_after = -1.0;
            return false;
        }
        if (retry_after >= 0.0 && now >= retry_after) {
            last_sent_at = now;
            retry_after = now + kSoloAckRetryS;
            out_events = inflight;
            out_batch_id = batch_id;
            return true;
        }
        return false;
    }

    bool on_ack(uint32_t ack_batch_id, SoloAckStatus status, double now)
    {
        host_supports_ack = true;
        if (inflight.empty() || ack_batch_id == 0 || ack_batch_id != batch_id)
            return false;
        if (status == SoloAckStatus::Accepted) {
            accepted_at = now;
            inflight.clear();
            batch_id = 0;
            first_sent_at = last_sent_at = retry_after = -1.0;
            return true;
        }
        if (status == SoloAckStatus::Rejected) {
            inflight.clear();
            batch_id = 0;
            first_sent_at = last_sent_at = retry_after = -1.0;
            return true;
        }
        if (status == SoloAckStatus::RetryLater) {
            retry_after = now + 1.0;
            return true;
        }
        return false;
    }

    void reset_world()
    {
        staged.clear();
        inflight.clear();
        batch_id = 0;
        first_sent_at = last_sent_at = retry_after = accepted_at = -1.0;
    }

    void reset_session()
    {
        reset_world();
        host_supports_ack = false;
    }
};

// BUG-2202: Unified species snapshot limits including the synthetic allied home row, complete-payload codec,
// and explicit legacy-peer limit handling without silent partial truncation.
constexpr size_t kSpeciesNativeMax = 512;
constexpr size_t kSpeciesSnapshotMax = kSpeciesNativeMax + 1; // 512 native rows + 1 synthetic home row
constexpr size_t kSpeciesLegacyMax = 512;                     // hard loop bound of <= 0.8.15 readers
constexpr uint8_t kSocialKindCaps = 12;                       // MSG_SOCIAL capability ping (ignored by <= 0.8.15 hosts)
constexpr uint16_t kSpeciesCapMagic = 0x5350u;                // 'SP'

struct SpeciesRow {
    uint32_t key[3]{};
    int32_t relation = 0;
    uint32_t x = 0, impressed = 0, killed = 0;
    bool operator==(const SpeciesRow& o) const
    {
        return std::memcmp(key, o.key, sizeof key) == 0 && relation == o.relation && x == o.x &&
               impressed == o.impressed && killed == o.killed;
    }
};

template <typename Row>
inline std::vector<Row> build_species_snapshot(std::vector<Row> native_rows, bool ensure_home_allied,
                                               const uint32_t home_key[3], bool* out_home_added = nullptr)
{
    if (out_home_added)
        *out_home_added = false;
    if (native_rows.size() > kSpeciesNativeMax)
        native_rows.resize(kSpeciesNativeMax);
    if (ensure_home_allied && home_key && home_key[0] != 0) {
        bool found = false;
        for (auto& r : native_rows) {
            if (std::memcmp(r.key, home_key, sizeof r.key) == 0) {
                if (r.relation != 6) {
                    r.relation = 6;
                    if (out_home_added)
                        *out_home_added = true;
                }
                found = true;
                break;
            }
        }
        if (!found && native_rows.size() < kSpeciesSnapshotMax) {
            native_rows.push_back({{home_key[0], home_key[1], home_key[2]}, 6, 0, 0, 0});
            if (out_home_added)
                *out_home_added = true;
        }
    }
    std::sort(native_rows.begin(), native_rows.end(), [](const Row& a, const Row& b) {
        return std::memcmp(a.key, b.key, sizeof a.key) < 0;
    });
    return native_rows;
}

template <typename Row>
inline bool write_species_table(net::Writer& w, const std::vector<Row>& t, size_t max_rows = kSpeciesSnapshotMax)
{
    if (t.size() > max_rows || t.size() > kSpeciesSnapshotMax)
        return false;
    w.u16(static_cast<uint16_t>(t.size()));
    for (const auto& r : t) {
        w.u32(r.key[0]);
        w.u32(r.key[1]);
        w.u32(r.key[2]);
        w.u32(static_cast<uint32_t>(r.relation));
        w.u32(r.x);
        w.u32(r.impressed);
        w.u32(r.killed);
    }
    return true;
}

// Decode a complete MSG_SPECIES payload. Rejects any snapshot whose declared count exceeds `max_rows`,
// is truncated, or leaves trailing unread bytes so a partial prefix is never silently published.
template <typename Row, typename MapLocalFn>
inline bool decode_species_table(net::Reader& r, std::vector<Row>& out, MapLocalFn&& local_instance_of,
                                 size_t max_rows = kSpeciesSnapshotMax)
{
    out.clear();
    const uint16_t n = r.u16();
    if (!r.ok() || n > max_rows || n > kSpeciesSnapshotMax)
        return false;
    std::vector<Row> parsed;
    parsed.reserve(n);
    for (uint16_t i = 0; i < n && r.ok(); ++i) {
        Row s{};
        s.key[0] = r.u32();
        s.key[1] = r.u32();
        s.key[2] = r.u32();
        s.relation = static_cast<int32_t>(r.u32());
        s.x = r.u32();
        s.impressed = r.u32();
        s.killed = r.u32();
        if (!r.ok())
            return false;
        parsed.push_back(s);
        const uint32_t lk_inst = local_instance_of(s.key[0], s.key[1], s.key[2]);
        if (lk_inst != s.key[0]) {
            s.key[0] = lk_inst;
            parsed.push_back(s);
        }
    }
    if (!r.ok() || r.left() != 0)
        return false;
    out = std::move(parsed);
    return true;
}

struct SpeciesPeerCaps {
    static constexpr size_t kSlots = 8;
    size_t max_rows[kSlots]{}; // 0 = legacy default (kSpeciesLegacyMax = 512)

    size_t limit_for(uint8_t id) const
    {
        if (id == 0 || id >= kSlots || max_rows[id] < kSpeciesLegacyMax)
            return kSpeciesLegacyMax;
        return std::min(max_rows[id], kSpeciesSnapshotMax);
    }

    bool note_cap(uint8_t id, uint16_t advertised_rows)
    {
        if (id == 0 || id >= kSlots || advertised_rows < kSpeciesLegacyMax)
            return false;
        const size_t clamped = std::min<size_t>(advertised_rows, kSpeciesSnapshotMax);
        const bool raised = clamped > limit_for(id);
        max_rows[id] = clamped;
        return raised;
    }

    bool can_send(uint8_t id, size_t row_count) const { return row_count <= limit_for(id); }

    void forget(uint8_t id)
    {
        if (id < kSlots)
            max_rows[id] = 0;
    }

    void reset()
    {
        for (auto& m : max_rows)
            m = 0;
    }
};

inline void write_species_cap(net::Writer& w, uint16_t max_rows = static_cast<uint16_t>(kSpeciesSnapshotMax))
{
    w.u8(kSocialKindCaps);
    w.u16(kSpeciesCapMagic);
    w.u16(max_rows);
}

inline bool read_species_cap_body(uint16_t id, net::Reader& r, uint16_t& out_max_rows)
{
    if (id != kSpeciesCapMagic)
        return false;
    const uint16_t rows = r.u16();
    if (!r.ok() || rows < kSpeciesLegacyMax)
        return false;
    out_max_rows = rows;
    return true;
}

// BUG-2250: skip mpAvatar swap to a non-attacking partner puppet while Host is actively socializing
// with a member of a non-hostile herd (rel != 2 && rel != 5).
inline bool should_skip_partner_ai_swap_for_host_social_herd(bool fix, bool host_socializing_with_herd, int rel,
                                                             bool partner_attacking)
{
    if (!fix || !host_socializing_with_herd || partner_attacking)
        return false;
    return rel != 2 && rel != 5;
}

// BUG-2251: Creature species relation hostility check (2 = Hostile / red face, 5 = Predator / aggressive).
inline bool is_hostile_species_rel(int rel)
{
    return rel == 2 || rel == 5;
}

inline bool social_blocked_by_hostility(bool fix, bool rivals_active, int rel, bool has_siren_song)
{
    if (has_siren_song)
        return false;
    if (rivals_active || fix)
        return is_hostile_species_rel(rel);
    return rel == 5;
}

// BUG-2251: verify Together ApplyEvent(3) actually progressed species relation (rec[2] increased or rec[0] == 6).
inline bool impress_event_progressed(bool fix, bool have_rec_before, uint32_t imp_before, bool have_rec_after,
                                     uint32_t rel_after, uint32_t imp_after)
{
    if (!fix)
        return true;
    if (!have_rec_after)
        return false;
    if (rel_after == 6u)
        return true;
    if (have_rec_before)
        return imp_after > imp_before;
    return imp_after > 0u;
}

} // namespace social_logic

// Guest social meter work scheduled by network handlers for execution outside Present.
namespace social {

struct MeterTask {
    int op; // 0 open, 1 bar, 2 win, 3 close, 4 anim step (BUG-2026), 5 fail drain (BUG-2036)
    int npc;
    float frac;
    int rounds;
    bool post_win_msg = true; // BUG-1712 (CRE-16): false on pack recruitment (CreatureSocialMode == 4 skips 0x60B4123)
    uint8_t bar_mask = 0x3;   // BUG-2036: bit 0 = bar 0 (NPC), bit 1 = bar 1 (player)
    uint8_t win_rel = 0;      // BUG-2036: authoritative post-win relation 1..6 (0 = local fallback)
    uint32_t epoch = 0;
    bool can_run(uint32_t world, bool creature, bool leaving) const
    {
        return op == 3 || (creature && !leaving && epoch == world);
    }
};
// BUG-2026: smooth linear fill animation for social meter segments (~0.9 s) before calling a_MeterEndStep.
struct MeterAnim {
    bool active = false;
    bool finish_on_done = false;
    int npc = -1;
    double start_at = 0.0;
    double duration = social_logic::kMeterFillS;
    uint8_t bar_mask = 0x3; // BUG-2036: which bar(s) are currently animating
    uint8_t win_rel = 0;    // BUG-2036: post-win relation face for deferred Finish
};

struct MeterQueue {
    std::vector<MeterTask> tasks;
    MeterAnim anim;

    void reset()
    {
        std::erase_if(tasks, [](const MeterTask& t) { return t.op != 3; });
        anim = {};
    }

    std::size_t held() const
    {
        return std::count_if(tasks.begin(), tasks.end(), [](const MeterTask& t) { return t.op != 3; }) +
               (anim.active ? 1u : 0u);
    }

    template <typename Close>
    void finish(int open_npc, bool close_enabled, Close close)
    {
        if (close_enabled && open_npc >= 0)
            close(open_npc);
        // The world-change hook runs even when the session continues. Keep only the UI
        // close, never post a previous world's win event to a newly reused NPC id.
        reset();
    }
};

} // namespace social
