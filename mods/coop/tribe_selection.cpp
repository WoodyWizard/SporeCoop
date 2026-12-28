#include "tribe.h"
#include "tribe_internal.h"
#include "tribe_rivals.h"
#include "tribe_rivals_logic.h"
#include "party_difficulty.h"
#include "tribe_logic.h"
#include "wire/tribe_cmd.h"
#include "wire/tribe_anim.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "mirror_registry.h"
#include "player_life.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "civ.h"
#include "coop_ui.h"
#include "creations.h"
#include "creature_rivals.h"
#include "effects.h"
#include "fixes.h"
#include "game.h"
#include "gamefixes.h"
#include "history.h"
#include "history_logic.h"
#include "i18n.h"
#include "modes.h"
#include "npc.h"
#include "savestrip.h"
#include "settings.h"
#include "social.h"
#include "sporekit_game.hpp"
#include "wsync.h"
#include "net/validate.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {

// BUG-1087: a click, a box or a roster card on another player's member selected nothing and said nothing: a new player
// saw "some of my members do not react". On: the refusals of a frame are told once (at most every 5 s, by the tick):
// "That member is <name>'s: you lead only your own members". `coop.fix tribe.foreign_note off`: silent (0.7.13).
static bool g_foreign_note_fix = true;
COOP_FIX("tribe.foreign_note", "BUG-1087", g_foreign_note_fix,
         "tribe: a click on another player's member (or its roster card) says whose member it is");
uint32_t g_foreign_clicks, g_foreign_told; // refused selections / notes shown (coop.status)
static uint8_t g_foreign_owner = 0xFF;            // the owner of the last refused member, not yet told
static unsigned g_foreign_n;                      // refused members since the last note
static unsigned g_own_sel_n;                      // BUG-1987: own members selected in the same tick/bulk select
static double g_foreign_told_at = -100;
void foreign_note_tick(double now)
{
    if (!g_foreign_n && !g_own_sel_n)
        return;
    // BUG-1987: Bulk selections that include own members (Select Entire Tribe, row header, mixed marquee)
    // select own members silently instead of spamming the foreign-ownership toast.
    if (!tribe_logic::should_notify_foreign_selection(g_foreign_note_fix, g_own_sel_n, g_foreign_n) || !C.sess || !C.feed) {
        g_foreign_n = 0;
        g_own_sel_n = 0;
        return;
    }
    if (now - g_foreign_told_at < 5.0) { // (the refusals of the same click spree)
        g_foreign_n = 0;
        g_own_sel_n = 0;
        return;
    }
    if (g_foreign_owner < 0xFE) {
        char b[256];
        std::string nm = C.sess->name_of(g_foreign_owner);
        snprintf(b, sizeof b,
                 g_foreign_n == 1 ? i18n::tr("That member is %s's: you lead only your own members")
                                  : i18n::tr("Those members are %s's: you lead only your own members"),
                 nm.c_str());
        C.feed(b);
    } else {
        C.feed(g_foreign_n == 1 ? i18n::tr("That member is not yours: you lead only your own members")
                                : i18n::tr("Those members are not yours: you lead only your own members"));
    }
    g_foreign_told++;
    g_foreign_told_at = now;
    g_foreign_n = 0;
    g_own_sel_n = 0;
}

// BUG-1854: Shared Chieftain fallback when total living tribe members < players.size() and local player has 0 living members.
static double g_shared_chief_notice_at = -1e9;
static bool g_shared_chief_noticed = false;
LIFECYCLE_STATE(
    "tribe.shared_chief", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_shared_chief_notice_at = -1e9;
        g_shared_chief_noticed = false;
    },
    []() -> size_t {
        return (size_t)(g_shared_chief_notice_at > -1e8) + (size_t)(g_shared_chief_noticed ? 1u : 0u);
    });

// TCV-07 (#232): Babies (age == 0) cannot be selected, moved, or given tool/instrument orders.
static bool is_living_adult(void* c)
{
    return c && !game::is_dead(c) && !g_detached.count(c) &&
           skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) != 0;
}

bool can_share_chieftain(uint8_t me, uint8_t target_owner)
{
    if (!active() || !C.sess || !C.sess->connected() || tribe_rivals::active() ||
        target_owner >= tribe_logic::kNobody)
        return false;
    void* pt = player_tribe();
    if (!pt)
        return false;
    size_t total_living = 0, own_living = 0;
    for (void* m : members(pt)) {
        if (!is_living_adult(m))
            continue;
        total_living++;
        if (owner_of(m) == me)
            own_living++;
    }
    if (own_living > 0 && me == C.sess->my_id())
        g_shared_chief_noticed = false;
    return tribe_logic::allow_shared_chieftain(false, total_living, C.sess->players().size(), own_living, target_owner);
}

static void note_shared_chieftain()
{
    if (!H || !C.feed)
        return;
    double now = H->time_seconds();
    if (!g_shared_chief_noticed || now - g_shared_chief_notice_at >= 30.0) {
        g_shared_chief_noticed = true;
        g_shared_chief_notice_at = now;
        C.feed(i18n::tr("Shared Chieftain control until new tribe members are born"));
    }
}

static std::unordered_set<void*> g_roster_refused_citizens; // P1-28: citizens whose selection was just refused

// a player may select only their own members of the player tribe
using SetSelected_t = int(SK_THISCALL*)(void*, int);
static SetSelected_t o_SetSelected;
static int SK_THISCALL h_SetSelected(void* spatial, int sel)
{
    if ((sel & 0xFF) && active()) {
        void* c = (uint8_t*)spatial - 0xC0;
        uint8_t owner = owner_of(c);
        uint8_t me = C.sess->my_id();
        if (owner != 0xFF && owner != me) {
            if (can_share_chieftain(me, owner)) {
                note_shared_chieftain();
                g_own_sel_n++;
            } else {
                sel = 0;
                g_foreign_clicks++;
                g_foreign_owner = owner;
                g_foreign_n++;
                if (g_roster_refused_citizens.size() < 64)
                    g_roster_refused_citizens.insert(c);
            }
        } else if (owner == me) {
            g_own_sel_n++;
        }
    }
    return o_SetSelected(spatial, sel);
}

// P1-28: Walk cTribeDisplayStrategy::mEffectTree (roster + 0x94, sentinel + 0x98, root + 0xA0, key + 0x10,
// mUiState + 0x18; verified EP1 0x00CCB270 / 0x00E5C780) without game calls to inspect cached mUiState.
static uint32_t* find_roster_ui_state(void* roster, void* citizen)
{
    if (!roster || !citizen || !skg::readable((const uint8_t*)roster + 0x94, 0x14))
        return nullptr;
    uintptr_t sentinel = (uintptr_t)roster + 0x98;
    uintptr_t cur = F<uintptr_t>(roster, 0xA0); // mAnchor.mpParent = root
    uintptr_t best = sentinel;
    uintptr_t key = (uintptr_t)citizen;
    for (int steps = 0; cur != 0 && cur != sentinel && steps < 64; steps++) {
        if (!skg::readable((const void*)cur, 0x1C))
            return nullptr;
        uintptr_t nk = F<uintptr_t>((void*)cur, 0x10);
        if (nk >= key) {
            best = cur;
            cur = F<uintptr_t>((void*)cur, 0x04); // mpLeft
        } else {
            cur = F<uintptr_t>((void*)cur, 0x00); // mpRight
        }
    }
    if (best == sentinel || !skg::readable((const void*)best, 0x1C))
        return nullptr;
    if (F<uintptr_t>((void*)best, 0x10) != key)
        return nullptr;
    return (uint32_t*)((uint8_t*)best + 0x18);
}

// P1-28: Compute local hover/highlight bit (matching EP1 0x00CCB2D7..0x00CCB2F4:
// cCombatant::GetIsHighlighting() at citizen+0x629 || spatial->vt[0x24]()).
static bool citizen_local_highlight(void* citizen)
{
    if (!citizen)
        return false;
    if (skg::readable((const uint8_t*)citizen + 0x629, 1) && F<uint8_t>(citizen, 0x629) != 0)
        return true;
    void* spatial = (uint8_t*)citizen + 0xC0;
    if (vtable_ok(spatial, 0x28) && vcall<uint8_t>(spatial, 0x24 / 4) != 0)
        return true;
    return false;
}

// BUG-1987: Fix right-side Tribe roster UI visual desync and "Select Entire Tribe" toggle in Tribe Together.
// Layer 2: cTribeRosterUI::SyncCitizenCard (0x00CCB270) short-circuits when cached entry+0x18 == 0 == IsSelected(),
// leaving a partner's roster card visually glowing (card+0x94 == 2) after h_SetSelected refused selection.
// Layer 3: cTribeRosterUI::HandleMessage (0x00CCB5A0) on 0x061ED580 ("Select Entire Tribe") cleanly selects or
// deselects ONLY the local player's living adult villagers with zero foreign-card flash and zero error toast.
static bool g_roster_sel_fix = true;
COOP_FIX("tribe.roster_select_own", "BUG-1987", g_roster_sel_fix,
         "tribe: Select Entire Tribe toggles only own villagers and keeps partner roster cards visually deselected");
bool g_roster_and_rings_ui_fix = true;
COOP_FIX("tribe.roster_and_rings_ui", "BUG-2041", g_roster_and_rings_ui_fix,
         "tribe: preserve partner under-attack card glow, sync Guest roster activity/combat/baby progress, and expand target rings");
static uintptr_t a_TribeRosterPostCard = 0;
static uintptr_t a_TerrainCursorGet_sel = 0;
using TribeRosterSyncCard_t = void(SK_THISCALL*)(void*, void*);
static TribeRosterSyncCard_t o_TribeRosterSyncCard = nullptr;
static void SK_THISCALL h_TribeRosterSyncCard(void* roster, void* citizen)
{
    const bool check_foreign = g_roster_sel_fix && a_TribeRosterPostCard && roster && citizen && active() &&
                               !tribe_rivals::active() && is_citizen(citizen);
    bool is_foreign = false;
    bool was_refused = false;
    bool has_prev = false;
    uint32_t prev_state = 0u;
    if (check_foreign) {
        uint8_t me = C.sess->my_id();
        uint8_t owner = owner_of(citizen);
        is_foreign = (owner != 0xFF && owner != me && !can_share_chieftain(me, owner));
        if (is_foreign) {
            was_refused = g_roster_refused_citizens.erase(citizen) > 0;
            if (uint32_t* st = find_roster_ui_state(roster, citizen)) {
                has_prev = true;
                prev_state = *st;
            }
        }
    }
    o_TribeRosterSyncCard(roster, citizen);
    if (!is_foreign || F<uint8_t>(citizen, kSelectedOff) != 0)
        return;
    // P1-28: Preserve local hover highlight (GetIsHighlighting || spatial->vt[0x24]()) and post 0x03E41916 only
    // when mUiState actually needs clearing (e.g. refused click where o_TribeRosterSyncCard short-circuited).
    const bool local_hi = citizen_local_highlight(citizen);
    const uint32_t want = (uint32_t)tribe_logic::roster_card_unselected_state(g_roster_and_rings_ui_fix, local_hi);
    uint32_t* cur_st = find_roster_ui_state(roster, citizen);
    const bool has_cur = (cur_st != nullptr);
    const uint32_t cur_state = has_cur ? *cur_st : 0u;
    if (tribe_logic::should_post_roster_card_clear(was_refused, has_prev, prev_state, has_cur, cur_state, want)) {
        thiscall<void>(a_TribeRosterPostCard, roster, citizen, (int)want);
        if (cur_st)
            *cur_st = want;
    }
}

using TribeRosterHandleMsg_t = int(SK_THISCALL*)(void*, uint32_t, void*);
static TribeRosterHandleMsg_t o_TribeRosterHandleMsg = nullptr;
static int SK_THISCALL h_TribeRosterHandleMsg(void* self_plus_38, uint32_t msg_id, void* msg)
{
    if (g_roster_sel_fix && msg_id == 0x061ED580u && self_plus_38 && active() && !tribe_rivals::active() &&
        o_TribeRosterSyncCard && a_TribeRosterPostCard) {
        void* pt = player_tribe();
        if (pt) {
            void* roster = (uint8_t*)self_plus_38 - 0x38;
            uint8_t me = C.sess->my_id();
            std::vector<void*> own_adults, foreign_all;
            for (void* m : members(pt)) {
                if (!m || game::is_dead(m) || g_detached.count(m))
                    continue;
                uint8_t o = owner_of(m);
                bool can_sel = (o == me) || (o != 0xFF && can_share_chieftain(me, o));
                if (can_sel) {
                    if (F<int>(m, kAgeOff) != 0) // rows 0..4 (0x00CC9374 skips row 5 = babies)
                        own_adults.push_back(m);
                } else if (o != 0xFF) {
                    foreign_all.push_back(m);
                }
            }
            bool all_sel = !own_adults.empty();
            for (void* m : own_adults) {
                if (F<uint8_t>(m, kSelectedOff) == 0) {
                    all_sel = false;
                    break;
                }
            }
            int target_sel = all_sel ? 0 : 1;
            for (void* m : own_adults) {
                vcall<int>((uint8_t*)m + 0xC0, 0x54 / 4, target_sel);
                o_TribeRosterSyncCard(roster, m);
            }
            for (void* fm : foreign_all) {
                bool was_refused = g_roster_refused_citizens.erase(fm) > 0;
                if (F<uint8_t>(fm, kSelectedOff) != 0) {
                    vcall<int>((uint8_t*)fm + 0xC0, 0x54 / 4, 0);
                    o_TribeRosterSyncCard(roster, fm);
                }
                const bool local_hi = citizen_local_highlight(fm);
                const uint32_t want =
                    (uint32_t)tribe_logic::roster_card_unselected_state(g_roster_and_rings_ui_fix, local_hi);
                uint32_t* cur_st = find_roster_ui_state(roster, fm);
                if (was_refused || (cur_st && *cur_st != want)) {
                    thiscall<void>(a_TribeRosterPostCard, roster, fm, (int)want);
                    if (cur_st)
                        *cur_st = want;
                }
            }
            if (a_TerrainCursorGet_sel) {
                if (void* tc = skg::cdecl_call<void*>(a_TerrainCursorGet_sel)) {
                    vcall<void>(tc, 0x74 / 4);
                    vcall<void>(tc, 0xC8 / 4);
                }
            }
            return 1;
        }
    }
    return o_TribeRosterHandleMsg(self_plus_38, msg_id, msg);
}

// a member that changed hands (a gift) stayed selected on the giver's machine, so the giver could
// still order the partner's member (play_tribe.py): drop members of others from the own selection
uint32_t g_unselected;
void drop_foreign_selection()
{
    void* pt = player_tribe();
    if (!pt)
        return;
    uint8_t me = C.sess->my_id();
    for (void* c : members(pt)) {
        uint8_t o = owner_of(c);
        if (o < 0xFE && o != me && !can_share_chieftain(me, o) && F<uint8_t>(c, kSelectedOff)) {
            vcall<int>((uint8_t*)c + 0xC0, 0x54 / 4, 0); // SetSelected(false)
            g_unselected++;
        }
    }
}

int own_selected()
{
    if (!C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe)
        return 0;
    int n = 0;
    uint8_t me = C.sess->my_id();
    if (C.sess->role() == net::Role::Host) {
        g_host.members.for_each([&](HEntry& e_) {
            void* const c = e_.ref.p;
            HMember& hm = e_.data;
            if (hm.owner == me && F<uint8_t>(c, kSelectedOff))
                n++;
        });
    } else
        g_guest.mirrors.for_each([&](GEntry& e_) {
            GMember& m = e_.data;
            if (e_.ref.p && m.owner == me && F<uint8_t>(e_.ref.p, kSelectedOff))
                n++;
        });
    return n;
}

int give_selected(uint8_t to)
{
    if (!C.sess || !C.sess->connected() || game::mode_id() != modes::kTribe || to == C.sess->my_id() ||
        tribe_rivals::active()) // BUG-1680: no unit transfers in Tribe Rivals
        return 0;
    uint8_t me = C.sess->my_id();
    std::vector<uint16_t> ids;
    if (C.sess->role() == net::Role::Host) {
        g_host.members.for_each([&](HEntry& e_) {
            void* const c = e_.ref.p;
            HMember& hm = e_.data;
            if (hm.owner == me && F<uint8_t>(c, kSelectedOff))
                ids.push_back(e_.id);
        });
        give_on_host(me, to, ids);
    } else {
        g_guest.mirrors.for_each([&](GEntry& e_) {
            const uint16_t id = e_.id;
            GMember& m = e_.data;
            if (e_.ref.p && m.owner == me && F<uint8_t>(e_.ref.p, kSelectedOff))
                ids.push_back(id);
        });
        send_cmd(CMD_GIVE, ids, to, {}, {});
    }
    return (int)ids.size();
}

void reset_own_sel_count() { g_own_sel_n = 0; }

// ---------------- BUG-2041: Guest roster activity badges (0xCCA550), under-attack glow (+0x629), baby growth (0xCC5280) ----------------
struct MirrorRosterUi {
    uint8_t flags = 0;    // low 4 bits = activity, bit 4 = in_combat, bit 5 = is_baby
    uint8_t baby_pct = 0; // 0..255
};
static std::unordered_map<uint16_t, MirrorRosterUi> g_mirror_roster_ui;
static std::unordered_map<uint16_t, MirrorRosterUi> g_host_roster_sent;
static double g_last_roster_ui_tx = 0.0;
static double g_last_roster_ui_full = 0.0;
static uintptr_t a_TribeUIGet_sel = 0;
static uintptr_t a_DisplayStartKO = 0;
static uintptr_t a_DisplayUpdateKO = 0;
static uintptr_t a_DisplayEndKO = 0;
static uintptr_t a_ChiefRespawnSec_sel = 0;
static std::unordered_set<uint16_t> g_guest_ko_rings;
static bool g_guest_ko_rings_queued = false;
LIFECYCLE_STATE(
    "tribe.roster_ui_sync", lifecycle::kSession | lifecycle::kWorld, &g_roster_and_rings_ui_fix,
    [] {
        g_mirror_roster_ui.clear();
        g_host_roster_sent.clear();
        g_roster_refused_citizens.clear();
        g_guest_ko_rings.clear();
        g_guest_ko_rings_queued = false;
        g_last_roster_ui_tx = 0.0;
        g_last_roster_ui_full = 0.0;
    },
    []() -> size_t {
        return g_mirror_roster_ui.size() + g_host_roster_sent.size() + g_roster_refused_citizens.size() +
               g_guest_ko_rings.size();
    });

static void flush_guest_ko_rings_task(void*)
{
    g_guest_ko_rings_queued = false;
    if (!g_roster_and_rings_ui_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe ||
        !a_TribeUIGet_sel || !a_DisplayStartKO || !a_DisplayUpdateKO || !a_DisplayEndKO)
        return;
    void* ui = skg::cdecl_call<void*>(a_TribeUIGet_sel);
    if (!ui || !vtable_ok(ui, 0x70))
        return;
    void* disp = vcall<void*>(ui, 0x6C / 4);
    if (!disp || !skg::readable(disp, 0x80))
        return;
    for (const auto& [id, rec] : g_mirror_roster_ui) {
        void* mirror = member_mirror(id);
        if (!mirror || !game::listed(mirror, kMemberNoun))
            continue;
        bool is_ko = tribe_logic::unpack_roster_is_ko(rec.flags);
        bool was_ko = g_guest_ko_rings.count(id) != 0;
        if (is_ko) {
            if (!was_ko) {
                thiscall<void>(a_DisplayStartKO, disp, mirror);
                g_guest_ko_rings.insert(id);
            }
            float pct = tribe_logic::unpack_baby_growth_pct(rec.baby_pct);
            thiscall<void>(a_DisplayUpdateKO, disp, mirror, pct * 100.0f);
        } else if (was_ko) {
            thiscall<void>(a_DisplayEndKO, disp, mirror);
            g_guest_ko_rings.erase(id);
        }
    }
    for (auto it = g_guest_ko_rings.begin(); it != g_guest_ko_rings.end();) {
        if (!g_mirror_roster_ui.count(*it)) {
            if (void* mirror = member_mirror(*it); mirror && game::listed(mirror, kMemberNoun))
                thiscall<void>(a_DisplayEndKO, disp, mirror);
            it = g_guest_ko_rings.erase(it);
        } else {
            ++it;
        }
    }
}

// Verified EP1 0x00CCA550 (caller 0x00CCC918: push edi; mov ecx, ebp; call 0x00CCA550) is __thiscall
// int(cTribeRosterUI*, cCreatureCitizen*). Body overwrites ecx at 0x00CCA564 before reading it, so Host may pass nullptr.
using ActivityStatus_t = int(SK_THISCALL*)(void*, void*);
static ActivityStatus_t o_ActivityStatus = nullptr;
static int SK_THISCALL h_ActivityStatus(void* self, void* citizen)
{
    if (g_roster_and_rings_ui_fix && is_guest() && active() && !local_play() && game::mode_id() == modes::kTribe &&
        citizen) {
        if (GEntry* g = gm_of(citizen); g && mirror_ok(*g)) {
            if (auto it = g_mirror_roster_ui.find(g->id); it != g_mirror_roster_ui.end()) {
                // P1-28: Never overwrite citizen+0x629 (cCombatant::mIsHighlighting = local mouse hover).
                return tribe_logic::unpack_roster_activity(it->second.flags);
            }
        }
    }
    if (!citizen || !skg::readable(citizen, 0xB50) || F<void*>(citizen, 0xB4C) == nullptr)
        return 0;
    return o_ActivityStatus(self, citizen);
}

// Verified EP1 0x00CC5280 (SporeBin 0x00CC5100 cFeedbackTimerMap::GetElapsedRatio) -> 0x00CC51F0 (mov edi, ecx;
// lea ecx, [edi+0x60]; call 0x00E5C780 map_int_whatever_find), called at EP1 0x00CCC8C6 with
// ecx = *(void**)0x0169B054 (cNpcTribeController* singleton, Simulator::cNpcTribeController::Get 0x00CC8C90).
// MUST be SK_THISCALL: declaring SK_STDCALL let gm_of/unordered_map::find clobber ECX on fallback (e.g. when a
// baby grew up on Host while Guest's local mirror still had age 0 for 1 frame), causing AV at 0x00E5C794.
using BabyGrowth_t = float(SK_THISCALL*)(void*, void*);
static BabyGrowth_t o_BabyGrowth = nullptr;
static float SK_THISCALL h_BabyGrowth(void* mgr, void* baby)
{
    if (g_roster_and_rings_ui_fix && is_guest() && active() && !local_play() && game::mode_id() == modes::kTribe &&
        baby) {
        if (GEntry* g = gm_of(baby); g && mirror_ok(*g)) {
            auto it = g_mirror_roster_ui.find(g->id);
            const bool has_entry = it != g_mirror_roster_ui.end();
            const bool is_baby = has_entry && tribe_logic::unpack_roster_is_baby(it->second.flags);
            if (tribe_logic::baby_growth_use_synced_value(g_roster_and_rings_ui_fix, true, true, false, true,
                                                          has_entry, is_baby)) {
                return tribe_logic::unpack_baby_growth_pct(it->second.baby_pct);
            }
        }
    }
    if (!mgr || !baby || !skg::readable(mgr, 0x70))
        return 0.0f;
    return o_BabyGrowth(mgr, baby);
}

static void host_send_roster_ui_tribe(void* t, uint8_t target_pid, bool full_refresh,
                                      std::unordered_set<uint16_t>& seen_ids)
{
    if (!t || !C.sess)
        return;
    void* baby_mgr = (o_BabyGrowth && a_NpcCtrl) ? skg::cdecl_call<void*>(a_NpcCtrl) : nullptr;
    if (baby_mgr && !skg::readable(baby_mgr, 0x70))
        baby_mgr = nullptr;
    struct Rec {
        uint16_t id;
        uint8_t flags;
        uint8_t baby_pct;
    };
    std::vector<Rec> batch;
    for (void* c : members(t)) {
        if (!c || game::is_dead(c))
            continue;
        HEntry* hm = hm_of(c);
        if (!hm)
            continue;
        seen_ids.insert(hm->id);
        int act = (o_ActivityStatus && skg::readable(c, 0xB50) && F<void*>(c, 0xB4C) != nullptr)
                      ? o_ActivityStatus(nullptr, c)
                      : 0;
        // P1-28: citizen+0x629 is cCombatant::mIsHighlighting (local hover), NOT combat; leave bit 4 clear on wire.
        bool is_baby = skg::readable((const uint8_t*)c + kAgeOff, 4) && F<int>(c, kAgeOff) == 0;
        bool is_ko = !is_baby && is_leader(c) && citizen_knocked_out(c);
        uint8_t baby_pct = 0u;
        if (is_baby && o_BabyGrowth && baby_mgr) {
            baby_pct = tribe_logic::pack_baby_growth_pct(o_BabyGrowth(baby_mgr, c));
        } else if (is_ko && skg::readable((const uint8_t*)t + 0x2C8, 4)) {
            float rem = F<float>(t, 0x2C8);
            float total = (a_ChiefRespawnSec_sel && skg::readable((const void*)a_ChiefRespawnSec_sel, 4))
                              ? *(const float*)a_ChiefRespawnSec_sel
                              : 90.0f;
            if (!std::isfinite(total) || total <= 1.0f)
                total = 90.0f;
            baby_pct = tribe_logic::pack_baby_growth_pct(tribe_logic::chief_ko_progress_fraction(rem, total));
        }
        MirrorRosterUi cur{tribe_logic::pack_roster_ui_flags(act, false, is_baby, is_ko), baby_pct};
        auto it = g_host_roster_sent.find(hm->id);
        int baby_diff = (it != g_host_roster_sent.end()) ? ((int)cur.baby_pct - (int)it->second.baby_pct) : 0;
        bool changed = (it == g_host_roster_sent.end()) || (it->second.flags != cur.flags) ||
                       ((is_baby || is_ko) && (baby_diff >= 2 || baby_diff <= -2));
        if (changed)
            g_host_roster_sent[hm->id] = cur;
        if ((changed || full_refresh) && batch.size() < 64)
            batch.push_back({hm->id, cur.flags, cur.baby_pct});
    }
    if (batch.empty())
        return;
    net::Writer w;
    w.u8(tribe_logic::kAnimRosterUi);
    w.u8((uint8_t)batch.size());
    for (const auto& rec : batch) {
        w.u16(rec.id);
        w.u8(rec.flags);
        w.u8(rec.baby_pct);
    }
    if (target_pid == 0xFFu) {
        for (const auto& pl : C.sess->players())
            if (pl.id != C.sess->my_id())
                C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
    } else {
        C.sess->send_unreliable_to(target_pid, net::MSG_TRIBE_ANIM, w);
    }
}

void roster_ui_host_tick(double now)
{
    if (!g_roster_and_rings_ui_fix || !is_host() || !active() || !C.sess || game::mode_id() != modes::kTribe)
        return;
    if (now - g_last_roster_ui_tx < 0.22)
        return;
    g_last_roster_ui_tx = now;
    const bool full_refresh = (now - g_last_roster_ui_full >= 2.0);
    if (full_refresh)
        g_last_roster_ui_full = now;
    std::unordered_set<uint16_t> seen_ids;
    if (tribe_rivals::active()) {
        for (const auto& pl : C.sess->players()) {
            if (pl.id == 0 || pl.id >= 8)
                continue;
            host_send_roster_ui_tribe(tribe_rivals::tribe_of_player(pl.id), pl.id, full_refresh, seen_ids);
        }
    } else {
        host_send_roster_ui_tribe(player_tribe(), 0xFFu, full_refresh, seen_ids);
    }
    for (auto it = g_host_roster_sent.begin(); it != g_host_roster_sent.end();)
        it = seen_ids.count(it->first) ? std::next(it) : g_host_roster_sent.erase(it);
}

void on_roster_ui_msg(net::Reader& r)
{
    if (!g_roster_and_rings_ui_fix || !is_guest() || local_play() || game::mode_id() != modes::kTribe)
        return;
    uint8_t n = r.u8();
    if (!r.ok() || n > 64)
        return;
    bool need_ko_flush = !g_guest_ko_rings.empty();
    for (uint8_t i = 0; i < n && r.ok(); i++) {
        uint16_t id = r.u16();
        uint8_t flags = r.u8();
        uint8_t baby_pct = r.u8();
        if (!r.ok())
            return;
        g_mirror_roster_ui[id] = {flags, baby_pct};
        if (tribe_logic::unpack_roster_is_ko(flags))
            need_ko_flush = true;
    }
    if (need_ko_flush && H && !g_guest_ko_rings_queued) {
        g_guest_ko_rings_queued = true;
        H->run_outside_frame(flush_guest_ko_rings_task, nullptr);
    }
}

void selection_init()
{
    H->hook_create(M, (void*)a_SetSelected, (void*)h_SetSelected, (void**)&o_SetSelected);
    a_TribeRosterPostCard = H->sym("SporeCoop::TribeRoster_PostCardState"); // BUG-1987
    a_TerrainCursorGet_sel = H->sym("SporeCoop::TerrainCursor_Get");
    a_TribeUIGet_sel = H->sym("SporeCoop::cTribeUI_Get");
    a_ChiefRespawnSec_sel = H->rebase(0x01581228u);
    // Pass 2 #302 P1 #29: Resolve KO portrait ring helpers (EP1 0x00CC9ED0 / 0x00CCA180 / 0x00CC9FA0).
    if (uintptr_t a = H->rebase(0x00CC9ED0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x56, 0x8B, 0xF1, 0x8B, 0x4E, 0x70, 0x57, 0x8B,
                                             0x7C, 0x24, 0x0C, 0x85, 0xC9, 0x74, 0x0A, 0x6A};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            a_DisplayStartKO = a;
    }
    if (uintptr_t a = H->rebase(0x00CCA180u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x56, 0x8B, 0x74, 0x24, 0x08, 0x57, 0x8B, 0x79,
                                             0x78, 0x8B, 0xCE, 0xE8, 0x40, 0x17, 0xF4, 0xFF};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            a_DisplayUpdateKO = a;
    }
    if (uintptr_t a = H->rebase(0x00CC9FA0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x83, 0xEC, 0x2C, 0x53, 0x56, 0x8B, 0x74, 0x24,
                                             0x38, 0x57, 0x8B, 0xF9, 0x33, 0xDB, 0x39, 0x5F};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            a_DisplayEndKO = a;
    }
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_SyncCitizenCard")) // BUG-1987
        H->hook_create(M, (void*)a, (void*)h_TribeRosterSyncCard, (void**)&o_TribeRosterSyncCard);
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_HandleMessage")) // BUG-1987
        H->hook_create(M, (void*)a, (void*)h_TribeRosterHandleMsg, (void**)&o_TribeRosterHandleMsg);
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_ActivityStatus")) // BUG-2041
        H->hook_create(M, (void*)a, (void*)h_ActivityStatus, (void**)&o_ActivityStatus);
    if (uintptr_t a = H->sym("SporeCoop::TribeBaby_GrowthProgress")) // BUG-2041
        H->hook_create(M, (void*)a, (void*)h_BabyGrowth, (void**)&o_BabyGrowth);
}

} // namespace tribe
