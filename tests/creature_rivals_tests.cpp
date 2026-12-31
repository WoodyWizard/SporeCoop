// Native Linux ASan+UBSan unit tests for Creature Rivals portable logic (WP-R3 BUG-1547, WP-3 BUG-1553).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "creature_rivals_logic.h"
#include "social_logic.h"
#define CREATURE_RIVALS_PURE_HELPERS_ONLY
#include "creature_rivals.h"
#include "player_store.h"
#include "settings_core.h"

using namespace creature_rivals_logic;

static void test_nest_selection_distances()
{
    // Planet with populated habitable clusters along a dry-land continent (distances ~70, ~210, ~360, ~500 m)
    NestCandidate host{1, 500.f, 0.f, 0.f, 0xAAAA, true, true, false, false, 4, false};
    std::vector<NestCandidate> cands = {
        {1, 500.f, 0.f, 0.f, 0xAAAA, true, true, false, false, 4, false},     // avatar herd -> skip
        {2, 505.f, 0.f, 0.f, 0x1000, false, true, false, false, 3, false},    // too close (<25 m) -> fallback only
        {3, 450.f, 50.f, 0.f, 0x1001, false, true, false, false, 3, false},   // d ~ 70.7 (Near)
        {4, 350.f, 150.f, 0.f, 0x1002, false, true, false, false, 3, false},  // d ~ 212.1 (Middle)
        {5, 220.f, 230.f, 0.f, 0x1003, false, true, false, false, 3, false},  // d ~ 362.4
        {6, 100.f, 300.f, 0.f, 0x1004, false, true, false, false, 3, false},  // d = 500.0 (Far)
        {7, -400.f, 0.f, 0.f, 0x1005, false, true, true, false, 1, false},    // epic -> skip
        {8, -450.f, 0.f, 0.f, 0x1006, false, true, false, true, 0, false},    // extinct -> skip
        {9, -460.f, 0.f, 0.f, 0x1007, false, false, false, false, 2, false},  // no nest -> skip
    };

    assert(select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Near) == 3);
    assert(select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Middle) == 5);
    assert(select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Far) == 6);

    // Second guest avoids already-taken nest
    assert(select_nest_for_guest(host, cands, {3}, rivals::BaseDistance::Near) == 4);
    assert(select_nest_for_guest(host, cands, {6}, rivals::BaseDistance::Far) == 5);

    // Fallback when only close nest remains
    assert(select_nest_for_guest(host, cands, {3, 4, 5, 6}, rivals::BaseDistance::Near) == 2);
    // Exhausted
    assert(select_nest_for_guest(host, cands, {2, 3, 4, 5, 6}, rivals::BaseDistance::Near) == 0);
}

static void test_habitable_same_landmass_nest_selection()
{
    // Water-crossing sample check (BUG-1583)
    assert(!has_water_on_samples(0.f, {490.f, 480.f, 470.f}));
    assert(!has_water_on_samples(500.f, {505.f, 498.f, 504.f, 506.f})); // single shallow dip is tolerated
    assert(has_water_on_samples(500.f, {505.f, 495.f, 490.f, 504.f}));  // 2+ underwater samples = water crossing

    // Stream softlock regression (BUG-1583):
    // Host continent has populated clustered wild nests (101..104); distant continent ~850 m away across water
    // has isolated 0-member nest (201) and sparse 0-member nest (202). Guest MUST NEVER be placed on 201/202!
    NestCandidate host{1, 500.f, 0.f, 0.f, 0xAAAA, true, true, false, false, 4, false};
    std::vector<NestCandidate> cands = {
        {1, 500.f, 0.f, 0.f, 0xAAAA, true, true, false, false, 4, false},
        // Host continent cluster (populated, >=2 wild neighbors within 300 m, dry land)
        {101, 420.f, 80.f, 0.f, 0x2001, false, true, false, false, 3, false},
        {102, 340.f, 150.f, 0.f, 0x2002, false, true, false, false, 4, false},
        {103, 280.f, 210.f, 0.f, 0x2003, false, true, false, false, 3, false},
        {104, 240.f, 120.f, 0.f, 0x2004, false, true, false, false, 3, false},
        // Isolated 0-member nest on host continent edge -> rejected while populated nests exist
        {150, 390.f, -200.f, 0.f, 0x2050, false, true, false, false, 0, false},
        // Distant empty continent ~850 m across water (0 members, 0 neighbors)
        {201, -350.f, 100.f, 0.f, 0x3001, false, true, false, false, 0, true},
        {202, -400.f, -350.f, 0.f, 0x3002, false, true, false, false, 0, true},
    };

    uint32_t near_id = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Near);
    uint32_t mid_id = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Middle);
    uint32_t far_id = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Far);
    assert(near_id == 101);
    assert(mid_id >= 101 && mid_id <= 104); // Same-continent habitable populated nest, NEVER 201/202/150
    assert(far_id >= 101 && far_id <= 104); // Even Far rejects empty 0-member isolated continent!

    // Now add a genuinely habitable, populated second continent across water (301, 302, 303 clustered together)
    cands.push_back({301, -420.f, 60.f, 0.f, 0x4001, false, true, false, false, 3, true});
    cands.push_back({302, -390.f, 120.f, 0.f, 0x4002, false, true, false, false, 4, true});
    cands.push_back({303, -450.f, 110.f, 0.f, 0x4003, false, true, false, false, 3, true});

    // Near & Middle STILL prefer Host's connected dry-land continent (101..104)
    uint32_t mid_same = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Middle);
    assert(mid_same >= 101 && mid_same <= 104);
    // Far CAN use the second continent now that it is populated & habitable with >= 2 wild neighbors
    uint32_t far_hab = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Far);
    assert(far_hab == 301 || far_hab == 302 || far_hab == 303);
}

static void test_relationship_enum_and_predator_not_extinct()
{
    // Verified Spore GetRelationship enum values (BUG-1553):
    // 1 = scared (flee), 2 = aggressive/hostile, 3 = neutral, 4 = friendly, 5 = predator/aggressive, 6 = allied
    assert(kRelNone == 0);
    assert(kRelScared == 1);
    assert(kRelHostile == 2);
    assert(kRelNeutral == 3);
    assert(kRelFriendly == 4);
    assert(kRelPredator == 5);
    assert(kRelAllied == 6);

    assert(!is_hostile_rel(kRelNone));
    assert(!is_hostile_rel(kRelScared));
    assert(is_hostile_rel(kRelHostile));
    assert(!is_hostile_rel(kRelNeutral));
    assert(!is_hostile_rel(kRelFriendly));
    assert(is_hostile_rel(kRelPredator));
    assert(!is_hostile_rel(kRelAllied));
    assert(is_allied_rel(kRelAllied));
    assert(!is_allied_rel(kRelFriendly));

    // Stepping toward hostile writes 2 (aggressive), NEVER 1 (scared/flee)
    int32_t out = 0;
    assert(step_toward_hostile(kRelAllied, out) && out == kRelFriendly);
    assert(step_toward_hostile(kRelFriendly, out) && out == kRelNeutral);
    assert(step_toward_hostile(kRelNeutral, out) && out == kRelHostile && out == 2);
    assert(step_toward_hostile(kRelScared, out) && out == kRelHostile && out == 2);
    assert(step_toward_hostile(kRelNone, out) && out == kRelHostile && out == 2);
    assert(!step_toward_hostile(kRelHostile, out));
    assert(!step_toward_hostile(kRelPredator, out));

    // Stepping toward friendly calms both hostile (2) and predator (5) and scared (1) to neutral (3)
    assert(step_toward_friendly(kRelHostile, out) && out == kRelNeutral);
    assert(step_toward_friendly(kRelPredator, out) && out == kRelNeutral);
    assert(step_toward_friendly(kRelScared, out) && out == kRelNeutral);
    assert(step_toward_friendly(kRelNone, out) && out == kRelNeutral);
    assert(step_toward_friendly(kRelNeutral, out) && out == kRelFriendly);
    assert(step_toward_friendly(kRelFriendly, out) && out == kRelAllied);
    assert(!step_toward_friendly(kRelAllied, out));

    // Relation 5 (predator / egg-eat / baby-kill) from host native table MUST NOT mark species extinct!
    PerPlayerSpeciesTables t;
    t.set_home_species(0, 0x1111);
    t.set_home_species(1, 0x2222);

    SpeciesEntry pred{};
    pred.key[0] = 0x5555;
    pred.key[1] = 0x2B978C46;
    pred.key[2] = 0x40626200;
    pred.relation = kRelPredator; // 5 = aggressive predator, NOT extinct
    pred.extinct = false;

    t.sync_from_host_native({pred});
    assert(!t.is_extinct(0x5555));
    assert(t.get_relation(0, 0x5555) == kRelPredator);
    assert(is_hostile_rel(t.get_relation(0, 0x5555)));
    assert(t.get_relation(1, 0x5555) == kRelNone); // did NOT pollute guest with extinction!

    // Predator (rel=5) can still be smoothed over (5 -> 3 -> 4 -> 6) and impressed
    assert(t.apply_smooth_over(0, pred.key));
    assert(t.get_relation(0, 0x5555) == kRelNeutral);

    // Impressing a predator (rel=5) promotes it properly (numerical 5 > 4 must not block promotion!)
    t.by_player[1][0x5555] = pred;
    auto imp1 = t.record_impress(1, pred.key, 3, 2);
    assert(imp1.changed && !imp1.became_allied && t.get_relation(1, 0x5555) == kRelNeutral);
    auto imp2 = t.record_impress(1, pred.key, 3, 2);
    assert(imp2.changed && !imp2.became_allied && t.get_relation(1, 0x5555) == kRelFriendly);
    auto imp3 = t.record_impress(1, pred.key, 3, 2);
    assert(imp3.changed && imp3.became_allied && t.get_relation(1, 0x5555) == kRelAllied);

    // Explicit extinction (extinct=true) propagates across all players
    SpeciesEntry dead_sp{};
    dead_sp.key[0] = 0x6666;
    dead_sp.key[1] = 0x2B978C46;
    dead_sp.key[2] = 0x40626200;
    dead_sp.relation = kRelPredator;
    dead_sp.extinct = true;
    t.sync_from_host_native({dead_sp});
    assert(t.is_extinct(0x6666));
    assert(!t.apply_turn_against(1, dead_sp.key));
    assert(!t.apply_smooth_over(0, dead_sp.key));
}

static void test_per_player_species_relations_and_influence()
{
    PerPlayerSpeciesTables t;
    t.set_home_species(0, 0x1111);
    t.set_home_species(1, 0x2222);

    const uint32_t kook[3] = {0x3333, 0x2B978C46, 0x40626200};
    const uint32_t joob[3] = {0x4444, 0x2B978C46, 0x40626200};
    const uint32_t guest_home[3] = {0x2222, 0x2B978C46, 0x40626200};

    // Player 1 impresses Kook to Ally while Player 0 stays neutral/unset
    auto r1 = t.record_impress(1, kook, 3, 2);
    assert(r1.changed && !r1.became_allied);
    assert(t.get_relation(1, kook[0]) == kRelNeutral);
    assert(t.get_relation(0, kook[0]) == kRelNone);

    auto r2 = t.record_impress(1, kook, 3, 2);
    assert(r2.changed && !r2.became_allied);
    assert(t.get_relation(1, kook[0]) == kRelFriendly);

    auto r3 = t.record_impress(1, kook, 3, 2);
    assert(r3.changed && r3.became_allied);
    assert(t.get_relation(1, kook[0]) == kRelAllied);
    assert(t.get_relation(0, kook[0]) == kRelNone);

    uint16_t a0 = 0, e0 = 0, a1 = 0, e1 = 0;
    t.count_stats(0, a0, e0);
    t.count_stats(1, a1, e1);
    assert(a0 == 0 && e0 == 0);
    assert(a1 == 1 && e1 == 0);

    // Influence TurnAgainst: Player 0 turns Kook against Player 1 (6 -> 4 -> 3 -> 2 -> false)
    assert(t.apply_turn_against(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelFriendly);
    assert(t.apply_turn_against(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelNeutral);
    assert(t.apply_turn_against(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelHostile && t.get_relation(1, kook[0]) == 2);
    assert(!t.apply_turn_against(1, kook)); // already aggressive/hostile

    // Influence SmoothOver: Player 1 smooths over Kook (2 -> 3 -> 4 -> 6 -> false)
    assert(t.apply_smooth_over(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelNeutral);
    assert(t.apply_smooth_over(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelFriendly);
    assert(t.apply_smooth_over(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelAllied);
    assert(!t.apply_smooth_over(1, kook)); // already allied

    // Guest attack (event == 2) lowers ONLY guest's wild relation (6 -> 4 -> 3 -> 2), leaving host untouched
    assert(t.record_attack(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelFriendly);
    assert(t.get_relation(0, kook[0]) == kRelNone);
    assert(t.record_attack(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelNeutral);
    assert(t.record_attack(1, kook));
    assert(t.get_relation(1, kook[0]) == kRelHostile);
    assert(!t.record_attack(1, kook)); // already hostile
    assert(!t.is_extinct(kook[0]));

    // Shared wild extinction: 3 kills across players wipes Joob for EVERYONE (kills write kRelHostile == 2)
    auto k1 = t.record_kill(0, joob, 3);
    assert(k1.changed && !k1.became_extinct && !k1.blocked_home);
    assert(t.get_relation(0, joob[0]) == kRelHostile && t.get_relation(0, joob[0]) == 2);
    assert(t.get_relation(1, joob[0]) == kRelNone); // still independent before extinction!

    auto k2 = t.record_kill(1, joob, 3);
    assert(k2.changed && !k2.became_extinct);
    assert(t.get_relation(1, joob[0]) == kRelHostile && t.get_relation(1, joob[0]) == 2);

    auto k3 = t.record_kill(0, joob, 3);
    assert(k3.changed && k3.became_extinct);
    assert(t.is_extinct(joob[0]));
    assert(t.get_relation(0, joob[0]) == kRelPredator);
    assert(t.get_relation(1, joob[0]) == kRelPredator);
    assert(t.get_relation(2, joob[0]) == kRelPredator);
    assert(t.by_player[0][joob[0]].extinct && t.by_player[1][joob[0]].extinct);
    // Cannot TurnAgainst, SmoothOver, or attack an extinct species
    assert(!t.apply_turn_against(1, joob));
    assert(!t.apply_smooth_over(1, joob));
    assert(!t.record_attack(1, joob));

    // R7 Home Nest Protection: killing guest's home species is NEVER recorded as extinct
    for (int i = 0; i < 10; i++) {
        auto hk = t.record_kill(0, guest_home, 3);
        assert(hk.blocked_home && !hk.became_extinct && !hk.changed);
    }
    assert(!t.is_extinct(guest_home[0]));
    assert(!t.apply_turn_against(1, guest_home));
    assert(!t.apply_smooth_over(0, guest_home));
    assert(block_extinction(true, true));
    assert(!block_extinction(true, false));
    assert(!block_extinction(false, true));
}

static void test_war_pvp_hover_collision_and_settings()
{
    // Wild NPC always damageable
    assert(allow_creature_damage(true, false, 0, 255, TargetKind::WildNpc, false));

    // Creature Rivals (GD-02, BUG-1808): Neutral/Allied is ALWAYS blocked symmetrically, even if friendly_fire is ON
    assert(!allow_creature_damage(true, false, 0, 1, TargetKind::PlayerAvatar, false));
    assert(!allow_creature_damage(true, false, 0, 1, TargetKind::PlayerFamily, false));
    assert(!allow_creature_damage(true, false, 1, 0, TargetKind::PlayerAvatar, false));
    assert(!allow_creature_damage(true, false, 1, 0, TargetKind::PlayerFamily, false));
    assert(!allow_creature_damage(true, true, 0, 1, TargetKind::PlayerAvatar, false));
    assert(!allow_creature_damage(true, true, 0, 1, TargetKind::PlayerFamily, false));
    assert(!allow_creature_damage(true, true, 1, 0, TargetKind::PlayerAvatar, false));
    assert(!allow_creature_damage(true, true, 1, 0, TargetKind::PlayerFamily, false));

    // Creature Rivals: At War CAN damage rival avatar and rival family symmetrically (regardless of friendly_fire)
    assert(allow_creature_damage(true, false, 0, 1, TargetKind::PlayerAvatar, true));
    assert(allow_creature_damage(true, false, 0, 1, TargetKind::PlayerFamily, true));
    assert(allow_creature_damage(true, false, 1, 0, TargetKind::PlayerAvatar, true));
    assert(allow_creature_damage(true, false, 1, 0, TargetKind::PlayerFamily, true));

    // 3-4p: guest 1 at War with guest 2 can hit guest 2's family; cannot hit host 0's family when Neutral (even with FF on)
    assert(allow_creature_damage(true, false, 1, 2, TargetKind::PlayerFamily, true));
    assert(!allow_creature_damage(true, true, 1, 0, TargetKind::PlayerFamily, false));

    // Never hurt own avatar or own family
    assert(!allow_creature_damage(true, true, 0, 0, TargetKind::PlayerFamily, true));
    assert(!allow_creature_damage(true, true, 1, 1, TargetKind::PlayerFamily, true));

    // Together mode: gated strictly and symmetrically by friendly_fire_setting
    assert(!allow_creature_damage(false, false, 0, 1, TargetKind::PlayerAvatar, true));
    assert(!allow_creature_damage(false, false, 1, 0, TargetKind::PlayerAvatar, true));
    assert(allow_creature_damage(false, true, 0, 1, TargetKind::PlayerAvatar, false));
    assert(allow_creature_damage(false, true, 1, 0, TargetKind::PlayerAvatar, false));
    assert(!allow_creature_damage(false, true, 0, 1, TargetKind::PlayerFamily, true));

    // Symmetric pair relation policy (GD-02, BUG-1808): strictly War-gated in Rivals (ignores friendly_fire_setting)
    assert(resolve_player_pair_relation(0, 0, false, false, true) == kRelAllied);
    assert(resolve_player_pair_relation(1, 0, true, false, false) == kRelHostile);
    assert(resolve_player_pair_relation(0, 1, true, false, false) == kRelHostile);
    assert(resolve_player_pair_relation(1, 0, false, false, true) == kRelNeutral);
    assert(resolve_player_pair_relation(0, 1, false, false, true) == kRelNeutral);
    assert(resolve_player_pair_relation(1, 0, false, true, true) == kRelAllied);
    assert(resolve_player_pair_relation(1, 0, false, true, false) == kRelAllied);
    assert(resolve_player_pair_relation(1, 0, false, false, false) == kRelNeutral);

    // Puppet hover/collision pass-through policy (GD-02, BUG-1808):
    // In Creature Rivals: strictly War-gated (ignore friendly_fire_setting).
    assert(!should_pass_through_puppet(true, false, true));
    assert(!should_pass_through_puppet(true, true, true));
    assert(should_pass_through_puppet(true, true, false));
    assert(should_pass_through_puppet(true, false, false));
    // Outside Creature Rivals: follows friendly_fire setting
    assert(should_pass_through_puppet(false, false, false));
    assert(should_pass_through_puppet(false, false, true));
    assert(!should_pass_through_puppet(false, true, false));

    // Cursor targeting symmetry (GD-02, BUG-1808, VA-P1-13):
    // Cursor 7 = Select Target (!is_target), 0x11 = Combat Attack (is_target && combat_stance), 0x1C = Walk.
    // Targeted War rival family in combat stance -> Combat Attack (0x11); untargeted -> Select Target (7).
    assert(evaluate_pvp_cursor_override(true, false, 1, 0, TargetKind::PlayerFamily, true, true, 0x10, true) == 0x11);
    assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, true, 0x1C, true) == 0x11);
    assert(evaluate_pvp_cursor_override(true, false, 1, 0, TargetKind::PlayerFamily, true, true, 0x1C, false) == 7);
    // In Creature Rivals, Neutral rival or own family: preserve Select Target (7), block Combat Attack (0x11, incl. Tab).
    assert(evaluate_pvp_cursor_override(true, true, 1, 0, TargetKind::PlayerAvatar, false, true, 7, false) == -1);
    assert(evaluate_pvp_cursor_override(true, true, 1, 0, TargetKind::PlayerAvatar, false, true, 0x11, true) == 0x1C);
    assert(evaluate_pvp_cursor_override(true, false, 1, 1, TargetKind::PlayerFamily, false, true, 7, false) == -1);
    assert(evaluate_pvp_cursor_override(true, false, 1, 1, TargetKind::PlayerFamily, false, true, 0x11, true) == 0x1C);
    assert(evaluate_pvp_cursor_override(true, true, 1, 0, TargetKind::PlayerAvatar, false, true, 0x10, true) == -1);
    // In Together mode, FF ON allows Combat Attack (0x11) when targeted and Select Target (7) when untargeted.
    assert(evaluate_pvp_cursor_override(false, true, 1, 0, TargetKind::PlayerAvatar, false, true, 0x10, true) == 0x11);
    assert(evaluate_pvp_cursor_override(false, true, 1, 0, TargetKind::PlayerAvatar, false, true, 0x1C, false) == 7);
    // Host or Guest hovering partner with FF OFF (and not at War): preserve 7, block 0x11 -> 0x1C symmetrically!
    assert(evaluate_pvp_cursor_override(false, false, 0, 1, TargetKind::PlayerAvatar, false, true, 0x11, true) == 0x1C);
    assert(evaluate_pvp_cursor_override(false, false, 1, 0, TargetKind::PlayerAvatar, false, true, 0x11, true) == 0x1C);
    assert(evaluate_pvp_cursor_override(false, false, 0, 1, TargetKind::PlayerAvatar, false, true, 7, false) == -1);
    assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, false, true, 0x11, true) == 0x1C);
    // Social stance does not force Combat Attack cursor
    assert(evaluate_pvp_cursor_override(true, true, 1, 0, TargetKind::PlayerFamily, true, false, 0x10, true) == -1);

    // Co-op pack bonuses must be disabled in Rivals (settings_core.h)
    assert(settings::kDefs[settings::kPackRescue].off_in_rivals);
    assert(settings::kDefs[settings::kRevive].off_in_rivals);
    assert(settings::kDefs[settings::kPackHeal].off_in_rivals);
    assert(settings::kDefs[settings::kJointHunt].off_in_rivals);
}

static void test_guest_pack_recruitment_and_impressed_isolation()
{
    // Guest 1 (home species 0x2222) vs Host 0 (home species 0x1111) vs Guest 2 (home species 0x2222 or 0x3333)
    // Own family member: CAN recruit
    assert(can_guest_recruit_in_rivals(1, 0x2222, 1, 0x2222, false));
    // Host's family member: CANNOT recruit (even if species matches or guest_allied were true!)
    assert(!can_guest_recruit_in_rivals(1, 0x1111, 0, 0x2222, true));
    assert(!can_guest_recruit_in_rivals(1, 0x2222, 0, 0x2222, true));
    // Another guest's family member (player 2): CANNOT recruit
    assert(!can_guest_recruit_in_rivals(1, 0x3333, 2, 0x2222, true));
    // Wild species allied with guest 1: CAN recruit
    assert(can_guest_recruit_in_rivals(1, 0x7777, 255, 0x2222, true));
    // Wild species allied ONLY with host (not guest 1): CANNOT recruit
    assert(!can_guest_recruit_in_rivals(1, 0x7777, 255, 0x2222, false));
    // Wild creature of guest's own species: CAN recruit
    assert(can_guest_recruit_in_rivals(1, 0x2222, 255, 0x2222, false));

    // Per-player impressed isolation
    PerPlayerImpressed imp;
    assert(!imp.has(1, 42, 1001));
    assert(!imp.has(2, 42, 1001));

    // Player 1 impressing NPC #42 (serial 1001) does NOT block Player 2 or Player 0
    imp.mark(1, 42, 1001);
    assert(imp.has(1, 42, 1001));
    assert(!imp.has(2, 42, 1001));
    assert(!imp.has(0, 42, 1001));

    // Player 2 can also impress NPC #42 independently
    imp.mark(2, 42, 1001);
    assert(imp.has(1, 42, 1001));
    assert(imp.has(2, 42, 1001));

    // NPC ID reuse with new serial automatically invalidates stale impressed bits
    assert(!imp.has(1, 42, 2002));
    assert(!imp.has(2, 42, 2002));
    imp.mark(1, 42, 2002);
    assert(imp.has(1, 42, 2002));
    assert(!imp.has(2, 42, 2002));

    // Leaving player's bits are cleared without touching remaining players
    imp.mark(2, 42, 2002);
    imp.forget_player(1);
    assert(!imp.has(1, 42, 2002));
    assert(imp.has(2, 42, 2002));
}

static void test_npc_ui_list_generation()
{
    PerPlayerSpeciesTables t;
    t.set_home_species(0, 0x1111);
    t.set_home_species(1, 0x2222);

    const uint32_t sp_ally[3] = {0xAAA1, 0x2B978C46, 0x40626200};
    const uint32_t sp_hostile[3] = {0xBBB2, 0x2B978C46, 0x40626200};
    const uint32_t sp_pred[3] = {0xCCC3, 0x2B978C46, 0x40626200};
    const uint32_t sp_ext[3] = {0xDDD4, 0x2B978C46, 0x40626200};
    const uint32_t sp_neutral = 0xEEE5;

    // Player 1 allies sp_ally, angers sp_hostile (rel=2)
    t.record_impress(1, sp_ally, 3, 2);
    t.record_impress(1, sp_ally, 3, 2);
    t.record_impress(1, sp_ally, 3, 2);
    t.record_kill(1, sp_hostile, 3);

    // Host sees sp_pred as live predator (rel=5, extinct=false)
    SpeciesEntry pred{};
    pred.key[0] = sp_pred[0];
    pred.key[1] = sp_pred[1];
    pred.key[2] = sp_pred[2];
    pred.relation = kRelPredator;
    pred.extinct = false;
    t.sync_from_host_native({pred});

    // sp_ext is genuinely extinct
    t.mark_extinct(sp_ext);

    std::vector<uint32_t> discovered = {0x1111, 0x2222, sp_ally[0], sp_hostile[0], sp_pred[0], sp_ext[0], sp_neutral};
    std::map<uint32_t, std::string> names = {{sp_ally[0], "Kook"}};

    // Viewer = Player 1
    auto rows1 = build_wild_npc_ui_list(t, 1, discovered, &names);
    // Home species (0x1111, 0x2222) and extinct (0xDDD4) must be excluded -> 4 entries left
    assert(rows1.size() == 4);
    assert(rows1[0].npc_id == 0xAAA1 && rows1[0].label == "Kook");
    assert(rows1[0].allied && !rows1[0].hostile && rows1[0].can_turn && rows1[0].can_protect && !rows1[0].can_smooth);

    assert(rows1[1].npc_id == 0xBBB2 && rows1[1].label == "Wild species #1");
    assert(!rows1[1].allied && rows1[1].hostile && rows1[1].can_turn && !rows1[1].can_protect && rows1[1].can_smooth);

    assert(rows1[2].npc_id == 0xCCC3 && rows1[2].label == "Wild species #2");
    assert(!rows1[2].allied && !rows1[2].hostile && rows1[2].can_turn && !rows1[2].can_protect && !rows1[2].can_smooth);

    assert(rows1[3].npc_id == 0xEEE5 && rows1[3].label == "Wild species #3");
    assert(!rows1[3].allied && !rows1[3].hostile && rows1[3].can_turn && !rows1[3].can_protect && !rows1[3].can_smooth);

    // Russian fallback labels and zero raw hex anywhere (BUG-1583)
    auto rows1_ru = build_wild_npc_ui_list(t, 1, discovered, &names, true);
    assert(rows1_ru.size() == 4);
    assert(rows1_ru[0].label == "Kook");
    assert(rows1_ru[1].label == "Дикий вид #1");
    for (const auto& r : rows1)
        assert(r.label.find("0x") == std::string::npos);
    for (const auto& r : rows1_ru)
        assert(r.label.find("0x") == std::string::npos);

    // Player nest UI rows: human-readable species, distance, brain tier - ZERO raw hex or raw (x,y,z) (BUG-1583)
    std::string my_row_en = format_player_nest_row("Vlaid18", true, "Sporeling", 0.f, 1, false);
    assert(my_row_en.find("Vlaid18 (you)") != std::string::npos);
    assert(my_row_en.find("Sporeling") != std::string::npos);
    assert(my_row_en.find("Brain 1/4") != std::string::npos);
    assert(my_row_en.find("sp=") == std::string::npos && my_row_en.find("0x") == std::string::npos);

    std::string rival_row_en = format_player_nest_row("DERMOGEN", false, "", 240.4f, 2, false);
    assert(rival_row_en.find("DERMOGEN") != std::string::npos);
    assert(rival_row_en.find("240 m") != std::string::npos);
    assert(rival_row_en.find("Brain 2/4") != std::string::npos);
    assert(rival_row_en.find("sp=") == std::string::npos && rival_row_en.find("nest (") == std::string::npos);

    std::string rival_row_ru = format_player_nest_row("DERMOGEN", false, "Дед", 185.f, 0, true);
    assert(rival_row_ru.find("185 м") != std::string::npos && rival_row_ru.find("Дед") != std::string::npos);
    assert(rival_row_ru.find("sp=") == std::string::npos && rival_row_ru.find("0x") == std::string::npos);

    // Viewer = Host 0: sees sp_pred (rel=5, NOT extinct!) as hostile & smoothable, sp_ally as NOT allied
    auto rows0 = build_wild_npc_ui_list(t, 0, discovered, &names);
    assert(rows0.size() == 4);
    assert(rows0[0].npc_id == 0xAAA1 && !rows0[0].allied && !rows0[0].can_protect && rows0[0].can_turn);
    assert(rows0[2].npc_id == 0xCCC3 && rows0[2].hostile && rows0[2].can_smooth && rows0[2].can_turn);
}

static void test_auto_tribe_transition_and_draft_items()
{
    assert(!reached_tribe_threshold(0));
    assert(!reached_tribe_threshold(3));
    assert(reached_tribe_threshold(4));
    assert(reached_tribe_threshold(5));

    // Auto transition blocked during catchup, during active draft, before settle window, or while cinematic plays
    assert(!should_auto_trigger_tribe_transition(true, true, false, true, false, 1, false, false, false, 10.0, 20.0));
    assert(!should_auto_trigger_tribe_transition(true, true, true, false, true, 1, true, false, false, 10.0, 20.0));
    assert(!should_auto_trigger_tribe_transition(true, true, true, false, false, 1, true, false, false, 10.0, 11.5));
    assert(!should_auto_trigger_tribe_transition(true, true, true, false, false, 1, true, false, true, 10.0, 15.0));
    assert(!should_auto_trigger_tribe_transition(false, true, true, false, false, 1, true, false, false, 10.0, 15.0));
    // Fires once catch-up + draft finish and settle window elapses (for both guest win=1 and host win=0)
    assert(should_auto_trigger_tribe_transition(true, true, true, false, false, 1, true, false, false, 10.0, 12.1));
    assert(should_auto_trigger_tribe_transition(true, true, true, false, false, 0, true, false, false, 10.0, 12.1));
    // Never fires a second time
    assert(!should_auto_trigger_tribe_transition(true, true, true, false, false, 1, true, true, false, 10.0, 15.0));

    // GD-53 (BUG-1809): exclude already-owned baseline parts, format readable category/tier labels, skip empty draft
    std::vector<PartKey> winner = {{0x100, 0x40626000u}, {0x200, 0x40626000u}, {0x300, 0x40626000u}, {0x100, 0x40626000u}};
    std::set<PartKey> baseline = {{0x100, 0x40626000u}};
    std::map<PartKey, PartLabelMeta> meta = {
        {{0x200, 0x40626000u}, {{0xB00F0FECu}, 75, 3}},
        {{0x300, 0x40626000u}, {{0xB00F0FE9u}, 25, 2}},
    };
    std::vector<rivals::Draft::Item> items;
    std::vector<PartKey> keys;
    build_creature_draft_items(winner, baseline, items, keys, &meta, false);

    assert(items.size() == 2 && keys.size() == 2);
    assert(keys[0].first == 0x200 && keys[1].first == 0x300); // 0x100 already owned -> excluded!
    assert(items[0].id == 1 && items[1].id == 2);
    assert(items[0].kind == 1 && items[0].label == "Mouth (Tier 3, 75 DNA)");
    assert(items[1].label == "Eye (Tier 2, 25 DNA)");
    assert(items[0].label.find("Creature Part #") == std::string::npos);

    // 3p/4p: parts owned by ALL pickers excluded; parts owned by NO picker come before partially-owned parts
    std::set<PartKey> any_owned = {{0x100, 0x40626000u}, {0x200, 0x40626000u}};
    std::set<PartKey> all_owned = {{0x100, 0x40626000u}};
    build_creature_draft_items(winner, any_owned, items, keys, &meta, true, &all_owned);
    assert(items.size() == 2 && keys[0].first == 0x300 && keys[1].first == 0x200);
    assert(items[0].label.find("Глаз") != std::string::npos);
    assert(items[1].label.find("Рот") != std::string::npos);

    // Winner has only parts every picker already owns -> empty draft (no fake {0,0} placeholder)
    std::set<PartKey> all_winner(winner.begin(), winner.end());
    build_creature_draft_items(winner, all_winner, items, keys, &meta, false);
    assert(items.empty() && keys.empty());
}

static void test_wire_codecs()
{
    // SK_ASSIGN
    {
        std::vector<AssignEntry> in = {
            {0, 100.5f, 200.f, 300.f, {0xAA, 0xBB, 0xCC}, 3},
            {1, -100.f, 50.f, 400.f, {0x11, 0x22, 0x33}, 1},
        };
        net::Writer w;
        write_assign(w, in);
        net::Reader r(w.data.data(), w.data.size());
        std::vector<AssignEntry> out;
        assert(read_assign(r, out));
        assert(out.size() == 2);
        assert(out[1].player_id == 1 && std::fabs(out[1].nest_x - (-100.f)) < 1e-4f && out[1].species_key[0] == 0x11);

        // Truncated rejected
        net::Reader bad(w.data.data(), 4);
        assert(!read_assign(bad, out));
    }

    // SK_NPC_RELS (with explicit extinct trailer, distinguishing live rel=5 predator from extinct)
    {
        std::vector<SpeciesEntry> in = {
            {{0x1234, 0x2B978C46, 0x40626200}, kRelAllied, 0, 3, 0, false},
            {{0x5678, 0x2B978C46, 0x40626200}, kRelPredator, 1, 0, 1, false}, // live predator
            {{0x9ABC, 0x2B978C46, 0x40626200}, kRelPredator, 0, 0, 3, true},  // truly extinct
        };
        net::Writer w;
        write_npc_rels(w, in);
        net::Reader r(w.data.data(), w.data.size());
        std::vector<SpeciesEntry> out;
        assert(read_npc_rels(r, out));
        assert(out == in);
        assert(!out[1].extinct && out[2].extinct);

        // Legacy payload without trailing extinct flags decodes cleanly with extinct=false
        net::Reader legacy(w.data.data(), w.data.size() - in.size());
        std::vector<SpeciesEntry> out_legacy;
        assert(read_npc_rels(legacy, out_legacy));
        assert(out_legacy.size() == 3 && !out_legacy[1].extinct && !out_legacy[2].extinct);
    }

    // SK_PROGRESS
    {
        ProgressMsg in{3, 145.5f, 220.0f, 42, {{0x10, 0x20}, {0x30, 0x40}}};
        net::Writer w;
        write_progress(w, in);
        net::Reader r(w.data.data(), w.data.size());
        ProgressMsg out;
        assert(read_progress(r, out));
        assert(out.brain_level == 3 && std::fabs(out.dna - 145.5f) < 1e-4f && out.parts_total == 42);
        assert(out.parts.size() == 2 && out.parts[1].first == 0x30 && out.parts[1].second == 0x40);

        // H13-4: boundary valid values pass; out-of-range brain_level / dna / evo_bar rejected
        auto try_read = [](const ProgressMsg& m) {
            net::Writer bw;
            write_progress(bw, m);
            net::Reader br(bw.data.data(), bw.data.size());
            ProgressMsg tmp;
            return read_progress(br, tmp);
        };
        assert(try_read({10, 0.0f, -1e7f, 0, {}}));
        assert(try_read({10, 1e7f, 1e7f, 0, {}}));
        assert(!try_read({11, 100.0f, 100.0f, 0, {}}));
        assert(!try_read({255, 100.0f, 100.0f, 0, {}}));
        assert(!try_read({3, -0.01f, 100.0f, 0, {}}));
        assert(!try_read({3, 1.0001e7f, 100.0f, 0, {}}));
        assert(!try_read({3, NAN, 100.0f, 0, {}}));
        assert(!try_read({3, 100.0f, -1.0001e7f, 0, {}}));
        assert(!try_read({3, 100.0f, 1.0001e7f, 0, {}}));
        assert(!try_read({3, 100.0f, INFINITY, 0, {}}));
    }

    // SK_DRAFT_APPLY
    {
        DraftApplyMsg in{kDraftOpUnlockPart, 0xABCD, 0xEF01, 0};
        net::Writer w;
        write_draft_apply(w, in);
        net::Reader r(w.data.data(), w.data.size());
        DraftApplyMsg out;
        assert(read_draft_apply(r, out));
        assert(out.op == kDraftOpUnlockPart && out.lo == 0xABCD && out.hi == 0xEF01);
    }

    // SK_PVP_HIT
    {
        PvpHitMsg in{1, 0, 12.5f, 2};
        net::Writer w;
        write_pvp_hit(w, in);
        net::Reader r(w.data.data(), w.data.size());
        PvpHitMsg out;
        assert(read_pvp_hit(r, out));
        assert(out.victim_player == 1 && out.attacker_player == 0 && std::fabs(out.damage - 12.5f) < 1e-4f);

        // Out-of-bounds damage rejected
        PvpHitMsg bad_in{1, 0, 5000.f, 2};
        net::Writer w2;
        write_pvp_hit(w2, bad_in);
        net::Reader r2(w2.data.data(), w2.data.size());
        assert(!read_pvp_hit(r2, out));
    }
}

static void test_rivals_drama_isolation_policy()
{
    // Fix disabled or Together mode -> always Allow
    {
        DramaQuery q{};
        q.fix_enabled = false;
        q.creature_rivals = true;
        q.is_host = true;
        q.kind = 8;
        q.is_summon_for_guest = true;
        assert(evaluate_rivals_drama(q) == DramaAction::Allow);

        q.fix_enabled = true;
        q.creature_rivals = false;
        q.tribe_rivals = false;
        assert(evaluate_rivals_drama(q) == DramaAction::Allow);
    }

    // Creature Rivals: rival guest Summon Flock (K_FLOCK -> summon_for) isolated on host (spawned & detached from host pack)
    {
        DramaQuery q{};
        q.fix_enabled = true;
        q.creature_rivals = true;
        q.is_host = true;
        q.kind = 8;
        q.is_summon_for_guest = true;
        assert(evaluate_rivals_drama(q) == DramaAction::IsolateFlock);

        // Host's OWN Summon Flock is allowed in Creature Rivals
        q.is_summon_for_guest = false;
        assert(evaluate_rivals_drama(q) == DramaAction::Allow);

        // Guest local Summon Flock blocked in Creature Rivals
        q.is_host = false;
        q.is_guest = true;
        assert(evaluate_rivals_drama(q) == DramaAction::BlockEvent);
    }

    // Creature Rivals: host meteor (3) and rain (5) stay host-local (BlockRelay), never broadcast to rival guests
    for (unsigned k : {3u, 5u}) {
        DramaQuery host_tx{};
        host_tx.fix_enabled = true;
        host_tx.creature_rivals = true;
        host_tx.is_host = true;
        host_tx.kind = k;
        assert(evaluate_rivals_drama(host_tx) == DramaAction::BlockRelay);

        DramaQuery guest_rx{};
        guest_rx.fix_enabled = true;
        guest_rx.creature_rivals = true;
        guest_rx.is_guest = true;
        guest_rx.kind = k;
        guest_rx.is_relay_rx = true;
        assert(evaluate_rivals_drama(guest_rx) == DramaAction::BlockRelay);

        // Together mode allows relay
        host_tx.creature_rivals = false;
        guest_rx.creature_rivals = false;
        assert(evaluate_rivals_drama(host_tx) == DramaAction::Allow);
        assert(evaluate_rivals_drama(guest_rx) == DramaAction::Allow);
    }

    // Creature Rivals: sea monster (6) remains local Allow on both host and guest
    {
        DramaQuery sea{};
        sea.fix_enabled = true;
        sea.creature_rivals = true;
        sea.is_guest = true;
        sea.kind = 6;
        assert(evaluate_rivals_drama(sea) == DramaAction::Allow);
    }

    // Tribe Rivals: creature_attack (7) blocked on host and guest so converted rival villages are not unfairly raided
    {
        DramaQuery raid{};
        raid.fix_enabled = true;
        raid.tribe_rivals = true;
        raid.is_host = true;
        raid.kind = 7;
        assert(evaluate_rivals_drama(raid) == DramaAction::BlockEvent);

        raid.is_host = false;
        raid.is_guest = true;
        assert(evaluate_rivals_drama(raid) == DramaAction::BlockEvent);

        // Together Tribe allows host creature_attack
        raid.tribe_rivals = false;
        raid.is_host = true;
        raid.is_guest = false;
        assert(evaluate_rivals_drama(raid) == DramaAction::Allow);
    }
}

static void test_rivals_editor_no_reload_policy()
{
    EditorShareQuery base{};
    base.fix_enabled = true;
    base.rivals_active = true;
    base.is_manual_share = false;
    base.same_stage_editor = true;
    base.is_stage_transition = false;
    base.world_changed = false;
    base.peer_already_in_world = true;
    base.peer_needs_recovery = false;

    // Same-stage host Creature Editor return in Creature Rivals for active peer -> SKIP reload share
    assert(should_skip_editor_world_share(base));

    // Fix OFF -> do NOT skip
    {
        auto q = base;
        q.fix_enabled = false;
        assert(!should_skip_editor_world_share(q));
    }
    // Together mode -> do NOT skip
    {
        auto q = base;
        q.rivals_active = false;
        assert(!should_skip_editor_world_share(q));
    }
    // Manual share (coop.share / UI share_all, tag == 0) -> NEVER skip
    {
        auto q = base;
        q.is_manual_share = true;
        assert(!should_skip_editor_world_share(q));
    }
    // Not a same-stage editor return -> NEVER skip
    {
        auto q = base;
        q.same_stage_editor = false;
        assert(!should_skip_editor_world_share(q));
    }
    // Stage transition (Cell->Creature, Creature->Tribe) -> NEVER skip
    {
        auto q = base;
        q.is_stage_transition = true;
        assert(!should_skip_editor_world_share(q));
    }
    // Planet / save changed -> NEVER skip
    {
        auto q = base;
        q.world_changed = true;
        assert(!should_skip_editor_world_share(q));
    }
    // Fresh joiner (peer not yet shared in this stage/world) -> NEVER skip
    {
        auto q = base;
        q.peer_already_in_world = false;
        assert(!should_skip_editor_world_share(q));
    }
    // Peer left to menu / another stage and needs recovery -> NEVER skip
    {
        auto q = base;
        q.peer_needs_recovery = true;
        assert(!should_skip_editor_world_share(q));
    }
}

static void test_starter_zone_low_tier_nest_selection()
{
    // BUG-1613: Host starts on beach at (500, 0, 0) with 20 HP. Nearby starter-zone nests have low HP (15..35),
    // while deep inland nests (300..500 m) have high-tier 100..140 HP creatures.
    NestCandidate host{1, 500.f, 0.f, 0.f, 0xAAAA, true, true, false, false, 4, false, 20.f};
    std::vector<NestCandidate> cands = {
        {1, 500.f, 0.f, 0.f, 0xAAAA, true, true, false, false, 4, false, 20.f},
        {10, 440.f, 40.f, 0.f, 0x1010, false, true, false, false, 3, false, 20.f},   // d ~ 72 m, low tier
        {11, 410.f, 90.f, 0.f, 0x1011, false, true, false, false, 3, false, 28.f},   // d ~ 127 m, low tier
        {12, 390.f, -80.f, 0.f, 0x1012, false, true, false, false, 3, false, 95.f},  // d ~ 136 m, high HP -> skipped!
        {13, 350.f, 120.f, 0.f, 0x1013, false, true, false, false, 3, false, 32.f},  // d ~ 192 m, low tier
        {20, 220.f, 150.f, 0.f, 0x1020, false, true, false, false, 3, false, 110.f}, // d ~ 318 m, inland high tier
        {21, 120.f, 220.f, 0.f, 0x1021, false, true, false, false, 3, false, 130.f}, // d ~ 439 m, inland high tier
        {22, 40.f, 260.f, 0.f, 0x1022, false, true, false, false, 3, false, 150.f},  // d ~ 528 m, far inland
    };

    // Near -> closest starter-safe nest (10)
    assert(select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Near, true, 20.f) == 10);
    // Middle (default) -> 2nd-closest starter-safe nest (11), NOT inland high-tier 20/21 and NOT high-HP 12!
    assert(select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Middle, true, 20.f) == 11);
    // Second guest on Middle with {11} taken -> picks neighboring starter-safe nest (13), still avoiding high-HP 12!
    assert(select_nest_for_guest(host, cands, {11}, rivals::BaseDistance::Middle, true, 20.f) == 13);
    // Far still honors explicit Far preference (22)
    assert(select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Far, true, 20.f) == 22);
}

static void test_own_family_social_mode_and_dna_charges()
{
    // EARLY-08: own-family creature returns mode 4 (pack recruit) when alive, not in pack, and pack has room
    assert(own_family_social_mode(true, false, 0, 1) == 4);
    assert(own_family_social_mode(true, false, 2, 3) == 4);
    // Dead, already in pack, or pack full -> 0
    assert(own_family_social_mode(false, false, 0, 3) == 0);
    assert(own_family_social_mode(true, true, 1, 3) == 0);
    assert(own_family_social_mode(true, false, 3, 3) == 0);
    assert(own_family_social_mode(true, false, 0, 0) == 0);

    // EARLY-13: PendingDnaCharges prevents in-flight kSkProgress from overwriting host-deducted DNA
    PendingDnaCharges ch;
    float raw_dna = 100.0f;
    assert(std::fabs(ch.effective_dna(raw_dna, 10.0) - 100.0f) < 1e-4f);

    uint32_t s1 = ch.record_charge(50.0f, 10.0);
    assert(s1 == 1);
    // Stale kSkProgress still reports raw_dna = 100.0 -> effective stays 50.0
    assert(std::fabs(ch.effective_dna(100.0f, 10.1) - 50.0f) < 1e-4f);

    // Second rapid buy of 30.0 -> effective drops to 20.0
    uint32_t s2 = ch.record_charge(30.0f, 10.2);
    assert(s2 == 2);
    assert(std::fabs(ch.effective_dna(100.0f, 10.3) - 20.0f) < 1e-4f);
    // Cannot afford another 30.0 buy
    assert(ch.effective_dna(100.0f, 10.3) < 30.0f);

    // Guest ACKs s1 with post_dna = 50.0 -> s2 (30.0) still inflight -> effective stays 20.0
    ch.ack(s1);
    assert(std::fabs(ch.effective_dna(50.0f, 10.4) - 20.0f) < 1e-4f);

    // Guest ACKs s2 with post_dna = 20.0 -> inflight empty -> effective = 20.0
    ch.ack(s2);
    assert(ch.size() == 0);
    assert(std::fabs(ch.effective_dna(20.0f, 10.5) - 20.0f) < 1e-4f);

    // Stale unacked charge expires after TTL (older guest fallback)
    uint32_t s3 = ch.record_charge(25.0f, 20.0);
    assert(s3 == 3 && std::fabs(ch.effective_dna(100.0f, 25.0) - 75.0f) < 1e-4f);
    assert(std::fabs(ch.effective_dna(100.0f, 31.0) - 100.0f) < 1e-4f);
    assert(ch.size() == 0);

    // Charge & ACK wire codecs (including legacy 4-byte ChargeDna without seq)
    {
        net::Writer w;
        write_charge_dna(w, 45.0f, 7u);
        net::Reader r(w.data.data(), w.data.size());
        float c = 0.0f;
        uint32_t sq = 0;
        assert(read_charge_dna(r, c, sq) && std::fabs(c - 45.0f) < 1e-4f && sq == 7u);
    }
    {
        net::Writer legacy;
        legacy.f32(45.0f);
        net::Reader r(legacy.data.data(), legacy.data.size());
        float c = 0.0f;
        uint32_t sq = 99;
        assert(read_charge_dna(r, c, sq) && std::fabs(c - 45.0f) < 1e-4f && sq == 0u);
    }
    {
        net::Writer w;
        write_charge_dna_ack(w, 7u, 55.0f);
        net::Reader r(w.data.data(), w.data.size());
        uint32_t sq = 0;
        float dna = 0.0f;
        assert(read_charge_dna_ack(r, sq, dna) && sq == 7u && std::fabs(dna - 55.0f) < 1e-4f);
    }
}

// Exercise the production creature_rivals.cpp store callbacks (store_load_if_opened, store_save, store_adopt)
// with pstore::StoreHost for BUG-2233.
namespace creature_rivals_store_harness {
using namespace creature_rivals_logic;
namespace net {
struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};
} // namespace net
namespace game {
struct LiveRef {};
} // namespace game
namespace rivals {
using ::rivals::kMaxPlayers;
using ::rivals::Stage;
static bool stage_is_rivals(Stage) { return true; }
} // namespace rivals
struct FakePlayer {
    uint8_t id = 0;
    std::string name;
};
struct FakeSession {
    std::vector<FakePlayer> roster{{0, "Host"}, {1, "Guest"}};
    const std::vector<FakePlayer>& players() const { return roster; }
};
static FakeSession g_sess;
struct {
    FakeSession* sess = &g_sess;
} C;
struct FakeHost {
    void log(int, int, const char*, ...) {}
};
static FakeHost g_log, *H = &g_log;
static constexpr int M = 1, SK_INFO = 0, SK_WARN = 1;
static std::string g_guest_key = "s:fffffffffffffffe";
static bool is_host() { return true; }
static bool active() { return true; }

namespace store {
static pstore::StoreHost session;
static pstore::Store* world() { return session.open ? &session.cur : nullptr; }
static uint32_t serial() { return session.serial; }
static std::string key_of(uint8_t id) { return id ? g_guest_key : "host"; }
static void mark_owners(pstore::Store& s, const char* marker, const std::vector<std::string>& keys, int64_t now)
{
    pstore::Store::CollectScope scope(s);
    std::map<std::string, std::string> owners;
    for (const auto& k : keys)
        if (pstore::key_ok(k) && k != "host")
            owners[k] = "";
    for (const auto& p : C.sess->players()) {
        std::string pk = key_of(p.id);
        if (!pstore::key_ok(pk))
            continue;
        s.protect_player(pk);
        if (auto it = owners.find(pk); it != owners.end())
            it->second = p.name;
    }
    s.mark_owners(marker, owners, now);
}
} // namespace store

static bool g_creature_rivals_fix = true;
static uint32_t g_store_serial = 0;
static std::string g_slot_key[rivals::kMaxPlayers];
static std::map<std::string, struct SavedPlayerState> g_saved_players;

#define CREATURE_RIVALS_STORE_ONLY
#include "creature_rivals.cpp"
#undef CREATURE_RIVALS_STORE_ONLY
} // namespace creature_rivals_store_harness

// BUG-2233: Creature Rivals must reserve active slots first, bound offline retention by documented priority
// at both the 32-row and 256-KiB limits, distinguish unchanged from rejected world writes, and derive owner
// markers strictly from accepted rows (zero orphan markers).
static void test_store_limits_and_markers_bug2233()
{
    std::printf("creature_rivals store limits and markers (BUG-2233)\n");
    using namespace creature_rivals_store_harness;
    int fail = 0;
    auto ck = [&](bool cond, const char* msg) {
        if (!cond) {
            std::printf("  FAIL BUG-2233: %s\n", msg);
            fail++;
        }
    };

    auto noop = [](auto&&...) {};
    const std::string slot = "game1/planet.spo";
    std::string disk;
    auto read_fn = [&](const std::string&, std::string& out) {
        if (disk.empty())
            return pstore::Got::Missing;
        out = disk;
        return pstore::Got::Text;
    };
    auto reset_runtime = [&]() {
        store::session = {};
        g_store_serial = 0;
        g_tables = {};
        g_saved_players.clear();
        for (auto& n : g_nests)
            n = {};
        for (auto& k : g_slot_key)
            k.clear();
    };
    auto save_now = [&](int64_t now_ts) -> bool {
        auto& h = store::session;
        return h.after_save(
            slot, "planet.spo", false, false, (double)now_ts, true, read_fn, noop, noop, noop, noop,
            []() { store_load_if_opened(); },
            [&]() { store_save(h.cur, now_ts); },
            [&]() {
                std::string text;
                if (h.prepare_write(false, !disk.empty(), now_ts, text) != pstore::StoreHost::WritePrep::Ready)
                    return false;
                return h.write_sync(text, [&](const std::string&, const std::string& data) {
                    disk = data;
                    return true;
                });
            });
    };
    auto reload_now = [&]() {
        reset_runtime();
        auto& h = store::session;
        h.tick(slot, "planet.spo", false, false, 1.0, true, read_fn, noop, noop, noop, noop);
        ck(h.open && h.cur.get_world("creature.rivals") != nullptr, "reloaded world has creature.rivals");
        store_load_if_opened();
    };
    auto make_key = [](int i) {
        char b[32];
        std::snprintf(b, sizeof b, "s:%016x", i);
        return std::string(b);
    };

    // Exercise both limits independently:
    //  - 31 and 32 prior rows + 1 live guest (1 relation each -> ~3 KiB, pure row-limit boundary)
    //  - 16 and 17 prior rows + 1 live guest (512 relations each -> ~253 KiB vs ~268 KiB, pure byte-limit boundary)
    auto run_cap_case = [&](int prior_rows, int species_per_player, const std::string& guest_key, bool reverse_ages,
                            const char* label) {
        reset_runtime();
        disk.clear();
        g_guest_key = guest_key;
        const int offline_prior = prior_rows - 1;
        g_nests[0].assigned = true;
        g_nests[0].nest_pos = {10.f, 20.f, 30.f};
        for (int i = 1; i <= offline_prior; i++) {
            const std::string k = make_key(100 + i);
            auto& sp = g_saved_players[k];
            sp.nest.assigned = true;
            sp.nest.nest_pos = {(float)i, 2.f, 3.f};
            for (int j = 1; j <= species_per_player; j++) {
                auto& e = sp.rels[(uint32_t)j];
                e.key[0] = (uint32_t)j;
                e.relation = 3;
            }
            if (i == 1)
                g_tables.by_player[0] = sp.rels;
        }
        // Seed initial store with distinct `seen` ages per offline player so oldest-offline eviction is testable.
        ck(save_now(50), label);
        for (int i = 1; i <= offline_prior; i++) {
            const std::string k = make_key(100 + i);
            const int64_t age = reverse_ages ? (100 + offline_prior - i + 1) : (100 + i);
            store::session.cur.players[k].seen = age;
        }
        {
            std::string seeded;
            ck(store::session.cur.encode_checked(seeded), "seeded store encodes cleanly");
            disk = seeded;
        }
        reload_now();
        ck((int)g_saved_players.size() == offline_prior, "initial reload restores all prior offline rows");

        // Now connect live guest with nest + species_per_player relations and save!
        g_nests[1].assigned = true;
        g_nests[1].nest_pos = {99.f, 88.f, 77.f};
        g_slot_key[1] = guest_key;
        g_tables.by_player[1] = g_tables.by_player[0];

        const bool ok = save_now(200);
        ck(ok, label);
        reload_now();

        const auto* rec = store::session.cur.get_world("creature.rivals");
        ck(rec != nullptr && rec->data.size() <= pstore::kMaxRecordBytes, "record fits within 256 KiB");
        const bool has_guest_data = g_saved_players.count(guest_key) == 1 && g_saved_players[guest_key].nest.assigned &&
                                    (int)g_saved_players[guest_key].rels.size() == species_per_player;
        const bool has_guest_marker = store::session.cur.get(guest_key, "creature.rivals.owner") != nullptr;
        ck(has_guest_data, label);
        ck(has_guest_marker, label);

        // Verify exact 1-to-1 coherence between persisted non-host rows and "creature.rivals.owner" markers!
        std::set<std::string> persisted_non_host;
        for (const auto& [k, _] : g_saved_players)
            persisted_non_host.insert(k);
        auto marker_keys = store::session.cur.keys_with("creature.rivals.owner");
        std::set<std::string> marker_set(marker_keys.begin(), marker_keys.end());
        ck(persisted_non_host == marker_set, "owner markers match persisted non-host rows 1-to-1 (no orphan markers)");

        // When at a cap (32 prior rows OR 17 prior rows x 512 rels), verify the oldest offline row was evicted.
        const bool expects_eviction = (prior_rows == 32 && species_per_player == 1) ||
                                      (prior_rows == 17 && species_per_player == 512);
        const std::string oldest_offline = make_key(100 + (reverse_ages ? offline_prior : 1));
        if (expects_eviction) {
            ck(persisted_non_host.count(oldest_offline) == 0, "oldest offline row evicted at cap");
            ck(marker_set.count(oldest_offline) == 0, "evicted offline row has no stale marker");
        } else {
            ck(persisted_non_host.size() == (size_t)(offline_prior + 1), "under cap retains all prior rows plus guest");
        }
    };

    for (const std::string& gk : {std::string("s:fffffffffffffffe"), std::string("s:0000000000000001")}) {
        run_cap_case(31, 1, gk, false, "31 prior rows + guest (under 32-row limit)");
        run_cap_case(32, 1, gk, false, "32 prior rows + guest (at 32-row limit, forward ages)");
        run_cap_case(32, 1, gk, true, "32 prior rows + guest (at 32-row limit, reverse ages)");
        run_cap_case(16, 512, gk, false, "16 prior rows x 512 rels + guest (under 256 KiB limit)");
        run_cap_case(17, 512, gk, false, "17 prior rows x 512 rels + guest (at 256 KiB limit, forward ages)");
        run_cap_case(17, 512, gk, true, "17 prior rows x 512 rels + guest (at 256 KiB limit, reverse ages)");
    }

    // Explicit rejection + full rollback when active rows alone exceed the record byte limit:
    // after_save must return false, leave disk and in-memory snapshot intact, and emit zero orphan markers.
    {
        reset_runtime();
        disk.clear();
        g_guest_key = "s:fffffffffffffffe";
        g_nests[0].assigned = true;
        g_nests[0].nest_pos = {10.f, 20.f, 30.f};
        const std::string off_k = make_key(101);
        g_saved_players[off_k].nest.assigned = true;
        g_saved_players[off_k].nest.nest_pos = {1.f, 2.f, 3.f};
        for (int j = 1; j <= 10; j++) {
            auto& e = g_saved_players[off_k].rels[(uint32_t)j];
            e.key[0] = (uint32_t)j;
            e.relation = 3;
        }
        g_tables.by_player[0] = g_saved_players[off_k].rels;
        ck(save_now(50), "seed prior valid snapshot before rejection test");
        const uint32_t prior_fails = store::session.write_fails;

        // Repeat unchanged save returns true (PutStatus::Unchanged must NOT be treated as rejection).
        ck(save_now(60), "unchanged repeat save succeeds");
        ck(store::session.write_fails == prior_fails, "unchanged repeat save does not increment write_fails");
        const std::string prior_disk = disk;

        // Now connect a live guest whose active state exceeds the byte budget: must abort and roll back.
        g_nests[1].assigned = true;
        g_nests[1].nest_pos = {55.f, 66.f, 77.f};
        g_slot_key[1] = g_guest_key;
        g_tables.by_player[1] = g_tables.by_player[0];
        g_store_max_record_bytes = 64; // smaller than active host + guest rows
        const bool rejected_ok = save_now(200);
        g_store_max_record_bytes = pstore::kMaxRecordBytes;

        ck(!rejected_ok, "oversized active snapshot fails save explicitly");
        ck(store::session.write_fails == prior_fails + 1, "rejected save increments write_fails");
        ck(disk == prior_disk, "rejected save keeps prior disk snapshot intact");
        ck(store::session.cur.get(g_guest_key, "creature.rivals.owner") == nullptr,
           "rejected save writes zero orphan owner markers");
        ck(store::session.cur.get(off_k, "creature.rivals.owner") != nullptr,
           "rejected save preserves prior owner markers in memory");

        // Restoring budget and adopting off_k -> new key succeeds cleanly.
        const std::string adopted_k = make_key(202);
        store_adopt(off_k, adopted_k);
        ck(g_saved_players.count(off_k) == 0 && g_saved_players.count(adopted_k) == 1, "store_adopt rekeys saved row");
        ck(save_now(210), "subsequent valid save recovers cleanly after rejection");
        reload_now();
        ck(g_saved_players.count(g_guest_key) == 1 && g_saved_players.count(adopted_k) == 1,
           "recovery save persists guest and adopted row");
        ck(store::session.cur.get(g_guest_key, "creature.rivals.owner") != nullptr &&
               store::session.cur.get(adopted_k, "creature.rivals.owner") != nullptr &&
               store::session.cur.get(off_k, "creature.rivals.owner") == nullptr,
           "recovery save aligns owner markers with accepted rows");
    }

    assert(fail == 0);
}

int main()
{
    test_nest_selection_distances();
    test_habitable_same_landmass_nest_selection();
    test_relationship_enum_and_predator_not_extinct();
    test_per_player_species_relations_and_influence();
    test_war_pvp_hover_collision_and_settings();
    test_guest_pack_recruitment_and_impressed_isolation();
    test_npc_ui_list_generation();
    test_auto_tribe_transition_and_draft_items();
    test_wire_codecs();
    test_rivals_drama_isolation_policy();
    test_rivals_editor_no_reload_policy();
    test_starter_zone_low_tier_nest_selection();
    test_own_family_social_mode_and_dna_charges();
    // BUG-1652 / BUG-1687 / BUG-1692: nest migrate subkind, fog-of-war hidden enemy distance, and estimated HP filter
    {
        assert(kSkNestMigrate == 18);
        std::string hidden = format_player_nest_row("Rival", false, "Sporeling", -1.0f, 1, false);
        assert(hidden.find(" m") == std::string::npos);
        std::string shown = format_player_nest_row("Ally", false, "Sporeling", 120.0f, 1, false);
        assert(shown.find("120 m") != std::string::npos);
    }
    // BUG-1711 (CRE-22, CRE-23, CRE-35): preserved nest protection, brain scale rescaling, raised kMaxReportedParts
    {
        assert(kPreservedNestOwner == 254);
        assert(!allow_creature_damage(true, true, 0, kPreservedNestOwner, TargetKind::PlayerFamily, true));
        assert(!allow_creature_damage(true, false, 1, kPreservedNestOwner, TargetKind::PlayerFamily, false));
        assert(std::fabs(brain_scale_factor(0) - 1.0f) < 1e-5f);
        assert(std::fabs(brain_scale_factor(4) - 1.4f) < 1e-5f);
        assert(std::fabs(rescale_rival_family_scale(1.4f, 0, 4) - 1.0f) < 1e-4f);
        assert(std::fabs(rescale_rival_family_scale(1.0f, 3, 0) - 1.3f) < 1e-4f);

        assert(kMaxReportedParts == 255);
        ProgressMsg pm{};
        pm.brain_level = 2;
        pm.dna = 100.f;
        pm.evo_bar = 50.f;
        for (uint32_t i = 1; i <= 120; ++i)
            pm.parts.push_back({i, i + 1000});
        pm.parts_total = (uint16_t)pm.parts.size();
        net::Writer w;
        write_progress(w, pm);
        net::Reader r(w.data.data(), w.data.size());
        ProgressMsg out{};
        assert(read_progress(r, out) && out.parts.size() == 120);
    }
    // GD-08 (BUG-1809): 1-hit Ally reset farm blocked + symmetric one-time predator extinction rewards
    {
        PerPlayerSpeciesTables t;
        uint32_t wild[3] = {0x99887766u, 0x2B978C46u, 0x40626200u};
        auto i1 = t.record_impress(1, wild, 3, 2);
        auto i2 = t.record_impress(1, wild, 3, 2);
        auto i3 = t.record_impress(1, wild, 3, 2);
        assert(i1.award_impress && !i1.award_ally);
        assert(i2.award_impress && !i2.award_ally);
        assert(i3.became_allied && i3.award_impress && i3.award_ally);
        // Single attack lowers Allied -> Friendly AND resets impressed to 0 (cannot 1-hit + 1-impress loop)
        assert(t.record_attack(1, wild));
        assert(t.get_relation(1, wild[0]) == kRelFriendly);
        assert(t.by_player[1][wild[0]].impressed == 0);
        auto r1 = t.record_impress(1, wild, 3, 2);
        assert(!r1.became_allied && !r1.award_impress && !r1.award_ally);
        auto r2 = t.record_impress(1, wild, 3, 2);
        auto r3 = t.record_impress(1, wild, 3, 2);
        assert(r3.became_allied && !r2.award_impress && !r3.award_impress && !r3.award_ally);
        // Symmetric extinction reward granted ONCE per wild species
        assert(kInfPerExtinct == 35);
        assert(t.claim_extinct_reward(wild[0]));
        assert(!t.claim_extinct_reward(wild[0]));
    }
    // GD-29 (BUG-1809): pause home-nest family respawns while War rival is within 30 m
    {
        assert(should_pause_nest_respawn(0.0f));
        assert(should_pause_nest_respawn(15.0f));
        assert(should_pause_nest_respawn(30.0f));
        assert(!should_pause_nest_respawn(30.1f));
        assert(!should_pause_nest_respawn(-1.0f));
        assert(!should_pause_nest_respawn(NAN));
    }
    // BUG-1824: deterministic Guest migration nest selection
    {
        std::vector<MigrationCandidate> cands = {
            // Current Guest nest (id 10): excluded
            {10, 0.f, 0.f, 0.f, 0, 4, true, false, false, false},
            // Host nest (id 11): occupied at (110, 0, 0)
            {11, 110.f, 0.f, 0.f, 0, 4, true, false, false, false},
            // Too close to Host nest (id 12 at 120, 0, 0 -> 10m from Host)
            {12, 120.f, 0.f, 0.f, 1, 4, true, false, false, false},
            // Epic nest (id 13): rejected
            {13, 140.f, 0.f, 0.f, 1, 4, true, true, false, false},
            // Extinct nest (id 14): rejected
            {14, 150.f, 0.f, 0.f, 1, 4, true, false, true, false},
            // Across ocean (id 15): lower tier than same-landmass
            {15, 140.f, 10.f, 0.f, 1, 4, true, false, false, true},
            // Same landmass, wrong brain tier [0..0] (id 16)
            {16, 130.f, 50.f, 0.f, 0, 0, true, false, false, false},
            // Same landmass, exact brain tier [1..4] in ideal 60-260m band (id 17)
            {17, 0.f, 150.f, 0.f, 1, 4, true, false, false, false},
            // Same landmass, broad range [0..4] (covers brain 1, not exact tier) (id 18)
            {18, 0.f, 140.f, 0.f, 0, 4, true, false, false, false},
        };
        std::vector<uint32_t> excl = {10, 11};
        std::vector<std::array<float, 3>> occ = {{110.f, 0.f, 0.f}};
        assert(select_migration_nest(cands, 0.f, 0.f, 0.f, 1, excl, occ) == 17);
        // After migrating to 17, brain=2 should pick broad matching 18 (not excluded 10/11/17, not epic/extinct/too-close)
        excl.push_back(17);
        assert(select_migration_nest(cands, 0.f, 0.f, 0.f, 2, excl, occ) == 18);
        // If no same-landmass brain-matching nest exists, fall back to same-landmass non-matching (16) before ocean (15)
        excl.push_back(18);
        assert(select_migration_nest(cands, 0.f, 0.f, 0.f, 2, excl, occ) == 16);
        // If no valid candidates remain, return 0 cleanly
        excl.push_back(16);
        excl.push_back(15);
        assert(select_migration_nest(cands, 0.f, 0.f, 0.f, 2, excl, occ) == 0);
    }
    // P0-09: cSPCreatureBase::IsAlliedWith (EP1 0x00C0EA30) override for War rivals & their packs/families
    {
        // Different players at War -> force not allied (0)
        assert(should_force_not_allied(true, 0, 1, true));
        assert(should_force_not_allied(true, 1, 2, true));
        // Not at War (Peace / Allied / Neutral) -> do not force not allied
        assert(!should_force_not_allied(true, 0, 1, false));
        // Same player (avatar vs own pack/family) -> stay allied
        assert(!should_force_not_allied(true, 0, 0, true));
        assert(!should_force_not_allied(true, 1, 1, true));
        // Wild NPC (255) or preserved disconnected nest (254) or Rivals inactive -> do not force
        assert(!should_force_not_allied(true, 0, 255, true));
        assert(!should_force_not_allied(true, 255, 1, true));
        assert(!should_force_not_allied(true, 0, kPreservedNestOwner, true));
        assert(!should_force_not_allied(true, kPreservedNestOwner, 1, true));
        assert(!should_force_not_allied(false, 0, 1, true));
    }
    // P0-10: Timeline message 0x05120262 payload puts show_end=1 at +0x08 (not +0x04) and value at +0x10
    {
        const TimelineAdvanceMsg m = make_timeline_advance_msg(true, 0u);
        uint32_t words[5] = {};
        std::memcpy(words, &m, sizeof words);
        assert(words[0] == 0u); // +0x00 vtable
        assert(words[1] == 0u); // +0x04 refcount (was wrongly 1 before P0-10)
        assert(words[2] == 1u); // +0x08 show_end flag checked by EP1 FUN_00e015f0 at 0x00E01617
        assert(words[3] == 0u); // +0x0C
        assert(words[4] == 0u); // +0x10 value

        const TimelineAdvanceMsg ro = make_timeline_advance_msg(false, 42u);
        std::memcpy(words, &ro, sizeof words);
        assert(words[2] == 0u);
        assert(words[4] == 42u);
    }
    // P1-11: save_start / restore_nest_herd must never strip the local active mpAvatarHerd (Host OR Guest)
    {
        assert(!creature_rivals::should_strip_rival_herd_on_save(true));
        assert(creature_rivals::should_strip_rival_herd_on_save(false));
    }
    // P1-12: cNest::IsFriendlyNest (EP1 0x00C6ABF0) ownership & War/Ally rules for player-owned nests
    {
        // Own nest is always friendly
        assert(creature_rivals::is_friendly_player_nest(0, 0, false, false));
        assert(creature_rivals::is_friendly_player_nest(1, 1, false, false));
        // Allied (non-War) rival nest is friendly
        assert(creature_rivals::is_friendly_player_nest(0, 1, true, false));
        // Neutral rival nest is NOT friendly (even if sharing species profile)
        assert(!creature_rivals::is_friendly_player_nest(0, 1, false, false));
        // War rival nest is NEVER friendly (even if allied flag were stale)
        assert(!creature_rivals::is_friendly_player_nest(0, 1, false, true));
        assert(!creature_rivals::is_friendly_player_nest(0, 1, true, true));
    }
    // VA-P1-32: mark_extinct raises killer's kill count to ext_need when empty-nest completion triggers extinction
    {
        PerPlayerSpeciesTables t;
        const uint32_t sp[3] = {0x7777u, 0x2B978C46u, 0x40626200u};
        t.record_kill(1, sp, 5u);
        t.record_kill(1, sp, 5u);
        assert(!t.is_extinct(sp[0]) && t.by_player[1][sp[0]].killed == 2u);
        t.mark_extinct(sp, 1, 5u);
        assert(t.is_extinct(sp[0]) && t.by_player[1][sp[0]].killed == 5u);
        assert(t.by_player[0][sp[0]].extinct && t.by_player[0][sp[0]].killed == 0u);
    }
    // pass2 #18: Tribe Rivals blocks kind 7 (creature_attack) on both Host & Guest, and blocks kind 0 (food_raid)
    // on Guests while allowing Host to run symmetric Tribe Rivals food raids.
    {
        DramaQuery q{};
        q.fix_enabled = true;
        q.tribe_rivals = true;
        q.is_host = true;
        q.is_guest = false;
        q.kind = 0;
        assert(evaluate_rivals_drama(q) == DramaAction::Allow);
        q.kind = 7;
        assert(evaluate_rivals_drama(q) == DramaAction::BlockEvent);
        q.kind = 2;
        assert(evaluate_rivals_drama(q) == DramaAction::Allow);

        q.is_host = false;
        q.is_guest = true;
        q.kind = 0;
        assert(evaluate_rivals_drama(q) == DramaAction::BlockEvent);
        q.kind = 7;
        assert(evaluate_rivals_drama(q) == DramaAction::BlockEvent);
        q.kind = 2;
        assert(evaluate_rivals_drama(q) == DramaAction::Allow);
    }
    // Pass 3 (CC-22, CC-24): 0x0A Packmate Interact cursor override on War rival packmates & wild herd remaining-life check
    {
        // CC-22: 0x0A stays untouched (-1) for viewer's own packmates
        assert(evaluate_pvp_cursor_override(true, false, 0, 0, TargetKind::PlayerFamily, false, true, 0x0A, true, false) == -1);
        assert(evaluate_pvp_cursor_override(true, false, 0, 0, TargetKind::PlayerFamily, false, true, 0x0A, true, true) == -1);
        // War rival packmate: 0x0A -> 0x11 (targeted combat), 7 (untargeted combat), 0x0D (holding throwable), 0x1C (social stance)
        assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, true, 0x0A, true, false) == 0x11);
        assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, true, 0x0A, false, false) == 7);
        assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, false, 0x0A, false, true) == 0x0D);
        assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, false, 0x0A, true, false) == 0x1C);
        // Neutral / Allied rival packmate or preserved nest (254): 0x0A -> 0x1C
        assert(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, false, true, 0x0A, true, false) == 0x1C);
        assert(evaluate_pvp_cursor_override(true, false, 0, kPreservedNestOwner, TargetKind::PlayerFamily, true, true, 0x0A, true, false) == 0x1C);

        // CC-24: unloaded distant herds (!enabled && m_head > 0) and herds with live eggs stay alive
        assert(herd_has_remaining_life(false, false, 4, 0, 0));  // unloaded distant herd with mHead > 0
        assert(!herd_has_remaining_life(false, true, 4, 0, 0));  // enabled herd with 0 alive members & 0 live eggs -> empty
        assert(herd_has_remaining_life(false, true, 4, 0, 1));   // enabled herd with live non-eaten egg -> alive
        assert(herd_has_remaining_life(false, true, 0, 1, 0));   // enabled herd with alive member -> alive
        assert(!herd_has_remaining_life(true, false, 4, 2, 2));  // already extinct herd -> false
    }
    // ERL-06 & ERL-25: PerPlayerSpeciesTables::clear_player clears ever_allied & max_impressed on slot reuse,
    // and select_nest_for_guest / select_migration_nest use strict weak ordering (dist_key_mm).
    {
        PerPlayerSpeciesTables t;
        const uint32_t sp[3] = {0x9999u, 0x2B978C46u, 0x40626200u};
        assert(t.claim_impress_step(1, sp[0], 1));
        assert(t.claim_impress_step(1, sp[0], 3));
        assert(t.claim_ally_reward(1, sp[0]));
        assert(t.has_ever_allied(1, sp[0]));
        assert(!t.claim_ally_reward(1, sp[0]));
        assert(!t.claim_impress_step(1, sp[0], 2));
        assert(t.player_held_count(1) == 2u); // ever_allied + max_impressed counted in leak check

        // Leaving player frees slot 1: replacement player in slot 1 starts completely clean
        t.clear_player(1);
        assert(t.player_held_count(1) == 0u);
        assert(!t.has_ever_allied(1, sp[0]));
        assert(t.claim_impress_step(1, sp[0], 1));
        assert(t.claim_ally_reward(1, sp[0]));

        // ERL-25: Chain of candidates spaced by 0.6 mm (which violated transitivity under fabs > 1e-3f)
        // must produce identical deterministic picks across every input permutation.
        NestCandidate host_nest{};
        host_nest.id = 1u;
        host_nest.has_nest = true;
        host_nest.is_avatar_herd = true;
        std::vector<NestCandidate> nests;
        for (uint32_t i = 0; i < 6; i++) {
            NestCandidate nc{};
            nc.id = 100u + i;
            nc.x = 120.0f + 0.0006f * (float)i;
            nc.has_nest = true;
            nc.members = 3;
            nests.push_back(nc);
        }
        uint32_t pick_fwd = select_nest_for_guest(host_nest, nests, {}, rivals::BaseDistance::Near);
        std::reverse(nests.begin(), nests.end());
        uint32_t pick_rev = select_nest_for_guest(host_nest, nests, {}, rivals::BaseDistance::Near);
        assert(pick_fwd == 100u && pick_rev == pick_fwd);

        std::vector<MigrationCandidate> migs;
        for (uint32_t i = 0; i < 6; i++) {
            MigrationCandidate mc{};
            mc.id = 200u + i;
            mc.x = 140.0f + 0.0006f * (float)i;
            mc.min_brain = 2;
            mc.max_brain = 2;
            mc.has_nest = true;
            migs.push_back(mc);
        }
        uint32_t m_fwd = select_migration_nest(migs, 0.f, 0.f, 0.f, 2, {}, {});
        std::reverse(migs.begin(), migs.end());
        uint32_t m_rev = select_migration_nest(migs, 0.f, 0.f, 0.f, 2, {}, {});
        assert(m_fwd == 200u && m_rev == m_fwd);
    }
    // BUG-2185: Queued solo species events in Creature Rivals must never credit a cleared or reused slot.
    {
        PerPlayerSpeciesTables tables;
        social_logic::SlotTable slots;
        social_logic::SoloPendingQueue q;
        const uint32_t sp[3] = {0x1234u, 0x2B978C46u, 0x40626200u};
        const uint32_t sp2[3] = {0x5678u, 0x2B978C46u, 0x40626200u};
        const social_logic::SoloEvent ev1{{sp[0], sp[1], sp[2]}, 3, 1};
        const social_logic::SoloEvent ev2{{sp2[0], sp2[1], sp2[2]}, 3, 1};

        auto apply_batch = [&](const std::vector<social_logic::PendingSoloEntry>& batch, uint32_t cur_world) {
            for (const auto& p : batch) {
                if (!q.entry_valid(p, cur_world, slots, false))
                    continue;
                for (uint16_t i = 0; i < p.e.count; ++i)
                    tables.record_impress(p.from, p.e.key);
            }
        };

        // Case 1: slot 1 leaves and is replaced before drain; slot 2 stays.
        const auto tok_a = slots.on_join(1, 10);
        const auto tok_p2 = slots.on_join(2, 11);
        assert(q.push(1, 7, tok_a, ev1));
        assert(q.push(2, 7, tok_p2, ev2));
        assert(q.held_for(1) == 1u);
        q.forget_player(1);
        slots.on_leave(1);
        tables.clear_player(1);
        slots.on_join(1, 12);
        apply_batch(q.detach(), 7);
        assert(tables.by_player[1][sp[0]].impressed == 0u);
        assert(tables.by_player[2][sp2[0]].impressed == 1u);

        // Case 2: slot 1 leaves and is replaced AFTER detachment.
        const auto tok_b = slots.bind_or_current(1);
        assert(q.push(1, 7, tok_b, ev1));
        auto detached = q.detach();
        slots.on_leave(1);
        tables.clear_player(1);
        slots.on_join(1, 13);
        apply_batch(detached, 7);
        assert(tables.by_player[1][sp[0]].impressed == 0u);

        // Case 3: world change suppresses detached credit for still-connected slot 2.
        assert(q.push(2, 7, tok_p2, ev2));
        auto detached_w = q.detach();
        q.reset();
        apply_batch(detached_w, 8);
        assert(tables.by_player[2][sp2[0]].impressed == 1u);
    }
    test_store_limits_and_markers_bug2233();
    // BUG-2248: Rivals and Together own-species mate NestHerdFor routing.
    {
        // Rivals: mate callers route to RivalOwnNest when fix is on; non-mate callers stay Native.
        assert(select_mate_nest_route(true, true, true, true, true, false, true, true, 10.f, 200.f) ==
               MateNestRoute::RivalOwnNest);
        assert(select_mate_nest_route(true, true, true, true, false, true, true, true, 10.f, 200.f) ==
               MateNestRoute::Native);
        assert(select_mate_nest_route(true, false, true, true, true, true, true, true, 10.f, 200.f) ==
               MateNestRoute::Native);
        // Host never reroutes.
        assert(select_mate_nest_route(false, true, true, false, true, true, true, true, 10.f, 200.f) ==
               MateNestRoute::Native);
        // Together own-species Guest during pending migration: avatar_herd closer than migration target -> TogetherAvatarHerd.
        assert(select_mate_nest_route(false, true, true, true, true, true, true, true, 12.f, 250.f) ==
               MateNestRoute::TogetherAvatarHerd);
        // Together own-species Guest when native returned no nest -> TogetherAvatarHerd.
        assert(select_mate_nest_route(false, true, true, true, true, true, true, false, 12.f, 1e30f) ==
               MateNestRoute::TogetherAvatarHerd);
        // Together own-species Guest who already arrived near migration target -> Native.
        assert(select_mate_nest_route(false, true, true, true, true, true, true, true, 240.f, 8.f) ==
               MateNestRoute::Native);
        // Together non-own-species Guest -> Native (shares Host's nest/species).
        assert(select_mate_nest_route(false, true, true, true, true, false, true, true, 12.f, 250.f) ==
               MateNestRoute::Native);
        // Together own-species Guest for non-mate callers (minimap / NestTick / JoinNestHerd) -> Native.
        assert(select_mate_nest_route(false, true, true, true, false, true, true, true, 12.f, 250.f) ==
               MateNestRoute::Native);
        // Together own-species Guest when avatar_herd has no nest or fix switch is off -> Native.
        assert(select_mate_nest_route(false, true, true, true, true, true, false, true, 12.f, 250.f) ==
               MateNestRoute::Native);
        assert(select_mate_nest_route(false, true, false, true, true, true, true, true, 12.f, 250.f) ==
               MateNestRoute::Native);
    }
    std::printf("creature_rivals_tests: all passed\n");
    return 0;
}
