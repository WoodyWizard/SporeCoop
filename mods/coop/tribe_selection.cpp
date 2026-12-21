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
    []() -> size_t { return 0; });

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
        if (!m || game::is_dead(m) || g_detached.count(m))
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
        C.feed(i18n::tr("Shared Chieftain control until new tribe members are born",
                        "Общее управление вождём, пока не появятся новые соплеменники"));
    }
}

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
            }
        } else if (owner == me) {
            g_own_sel_n++;
        }
    }
    return o_SetSelected(spatial, sel);
}

// BUG-1987: Fix right-side Tribe roster UI visual desync and "Select Entire Tribe" toggle in Tribe Together.
// Layer 2: cTribeRosterUI::SyncCitizenCard (0x00CCB270) short-circuits when cached entry+0x18 == 0 == IsSelected(),
// leaving a partner's roster card visually glowing (card+0x94 == 2) after h_SetSelected refused selection.
// Layer 3: cTribeRosterUI::HandleMessage (0x00CCB5A0) on 0x061ED580 ("Select Entire Tribe") cleanly selects or
// deselects ONLY the local player's living adult villagers with zero foreign-card flash and zero error toast.
static bool g_roster_sel_fix = true;
COOP_FIX("tribe.roster_select_own", "BUG-1987", g_roster_sel_fix,
         "tribe: Select Entire Tribe toggles only own villagers and keeps partner roster cards visually deselected");
static uintptr_t a_TribeRosterPostCard = 0;
static uintptr_t a_TerrainCursorGet_sel = 0;
using TribeRosterSyncCard_t = void(SK_THISCALL*)(void*, void*);
static TribeRosterSyncCard_t o_TribeRosterSyncCard = nullptr;
static void SK_THISCALL h_TribeRosterSyncCard(void* roster, void* citizen)
{
    o_TribeRosterSyncCard(roster, citizen);
    if (!g_roster_sel_fix || !a_TribeRosterPostCard || !roster || !citizen || !active() || tribe_rivals::active())
        return;
    if (!is_citizen(citizen))
        return;
    uint8_t me = C.sess->my_id();
    uint8_t owner = owner_of(citizen);
    if (owner != 0xFF && owner != me && !can_share_chieftain(me, owner) && F<uint8_t>(citizen, kSelectedOff) == 0)
        thiscall<void>(a_TribeRosterPostCard, roster, citizen, 0);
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
                if (F<uint8_t>(fm, kSelectedOff) != 0)
                    vcall<int>((uint8_t*)fm + 0xC0, 0x54 / 4, 0);
                thiscall<void>(a_TribeRosterPostCard, roster, fm, 0);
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

void selection_init()
{
    H->hook_create(M, (void*)a_SetSelected, (void*)h_SetSelected, (void**)&o_SetSelected);
    a_TribeRosterPostCard = H->sym("SporeCoop::TribeRoster_PostCardState"); // BUG-1987
    a_TerrainCursorGet_sel = H->sym("SporeCoop::TerrainCursor_Get");
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_SyncCitizenCard")) // BUG-1987
        H->hook_create(M, (void*)a, (void*)h_TribeRosterSyncCard, (void**)&o_TribeRosterSyncCard);
    if (uintptr_t a = H->sym("SporeCoop::TribeRoster_HandleMessage")) // BUG-1987
        H->hook_create(M, (void*)a, (void*)h_TribeRosterHandleMsg, (void**)&o_TribeRosterHandleMsg);
}

} // namespace tribe
