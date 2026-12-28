// Space message handlers for world combat, colony ops, and Space tool FX (Stage E3 pure refactor split
// from spacecoop.cpp): K_WORLD_COMBAT (99), K_TOOL_FX (100).
#include "space_dispatch_internal.h"
#include "call_guard.h"

#include <array>
#include <cmath>
#include <string>

#include "modes.h"
#include "net/session.h"
#include "net/validate.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_map.h"
#include "space_rivals.h"
#include "squadron.h"

using skg::cdecl_call;
using skg::thiscall;

namespace spacecoop {

void handle_combat_tools_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now)
{
    switch (kind) {
    case K_WORLD_COMBAT: {
        uint8_t op = r.u8();
        if (!r.ok() || !g_world_combat_fix || !in_space())
            break;
        if (op == WC_DAMAGE) {
            uint32_t pid = r.u32(), noun = r.u32();
            uint16_t off = r.u16();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            float dmg = r.f32();
            int type = (int)r.u32();
            std::array<float, 3> dir{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !spacelogic::is_valid_world_combat_target(noun, off) || !net::finite3(&pos.x) ||
                !(dmg > 0.f) || !std::isfinite(dmg) || !net::finite3(dir.data()))
                break;
            if (spacerivals::is_protected_homeworld_planet(pid) || !rivals_world_packet_allowed(origin, pid))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            dmg = net::sane_damage(dmg, 100000.f);
            defer_world_op([origin, pid, noun, off, pos, dmg, type, dir]() {
                if (!g_world_combat_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid ||
                    spacerivals::is_protected_homeworld_planet(pid) || !rivals_world_packet_allowed(origin, pid))
                    return;
                void* target = game::find_object(noun, pos, 12.f);
                if (!target)
                    return;
                void* tc = (uint8_t*)target + off;
                void* cast_c = game::cast(target, spacelogic::kCombatantType);
                if (cast_c && cast_c != tc)
                    return;
                if (!readable_vt(tc, 0x40, 0x20) || skg::vcall<void*>(tc, 0x0C / 4) != target)
                    return;
                void* pup = squadron::puppet_of(origin);
                void* att = (modes::space_puppet_ok(pup) && skg::readable(pup, kCombat + 0x40)) ? (uint8_t*)pup + kCombat
                                                                                                 : nullptr;
                uint32_t vpol = skg::readable(target, 0x34) ? F<uint32_t>(target, 0x30) : 0xFFFFFFFFu;
                uint32_t apol = spacelogic::remote_attack_pol(space_rivals_active(), player_pol(),
                                                              spaceallies::mirror_pol_of(origin), vpol);
                g_wc_rx++;
                callguard::Depth ra(spaceext::remote_action_depth());
                callguard::Hold cg(g_applying_combat);
                skg::vcall<int>(tc, 0x18 / 4, dmg, apol, type, dir.data(), att);
            });
        } else if (op == WC_DESTROY_CITY) {
            uint32_t pid = r.u32(), noun = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            uint32_t apol = r.u32();
            uint8_t is_pl = r.u8();
            if (!r.ok() || !pid || !spacelogic::is_valid_destroy_city_noun(noun) || !net::finite3(&pos.x) ||
                !a_DestroyCity || spacerivals::is_protected_homeworld_planet(pid) ||
                !rivals_world_packet_allowed(origin, pid))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid) {
                // GD-22 (BUG-1815): Queue off-planet WC_DESTROY_CITY so War city destructions apply on next visit.
                if (g_pending_destroy_cities.size() < 64)
                    g_pending_destroy_cities.push_back({spaceext::world_epoch(), pid, apol, origin, is_pl, pos});
                break;
            }
            defer_world_op([origin, pid, pos, apol, is_pl]() {
                if (!g_world_combat_fix || !a_DestroyCity || !a_Context || cdecl_call<int>(a_Context) != 0 ||
                    active_planet_id_now() != pid || spacerivals::is_protected_homeworld_planet(pid) ||
                    !rivals_world_packet_allowed(origin, pid))
                    return;
                void* hl = active_high_lod();
                void* city = game::find_object(spacelogic::kCityNoun, pos, 25.f);
                if (hl && city) {
                    uint32_t cpol = skg::readable(city, 0x34) ? F<uint32_t>(city, 0x30) : 0xFFFFFFFFu;
                    uint32_t eff_pol =
                        is_pl ? spacelogic::remote_attack_pol(space_rivals_active(), player_pol(),
                                                              spaceallies::mirror_pol_of(origin), cpol)
                              : apol;
                    g_wc_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold cg(g_applying_combat);
                    thiscall<void>(a_DestroyCity, hl, city, eff_pol);
                }
            });
        } else if (op == WC_COLONY_OP) {
            uint32_t pid = r.u32(), msg = r.u32(), noun = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !spacelogic::is_valid_colony_op(msg, noun) || !net::finite3(&pos.x))
                break;
            // BUG-1734: WC_COLONY_OP is Space Together only (shared colonies); never allow rivals to sell/demolish
            // or destroy halls on a victim's colony, and never touch protected homeworlds.
            if (space_rivals_active() || spacerivals::is_protected_homeworld_planet(pid))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            defer_world_op([pid, msg, noun, pos]() {
                if (!g_world_combat_fix || space_rivals_active() || spacerivals::is_protected_homeworld_planet(pid) ||
                    !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                uint32_t mp = player_pol();
                if (mp == 0 || mp == 0xFFFFFFFFu)
                    return;
                if (msg == spacelogic::kColonyOpDemolish) {
                    void* city = nullptr;
                    if (noun == spacelogic::kCityNoun) {
                        city = game::find_object(spacelogic::kCityNoun, pos, 25.f);
                    } else if (void* b = game::find_object(noun, pos, 15.f)) {
                        if (readable_vt(b, 0x28, 0x34)) {
                            void* comm = skg::vcall<void*>(b, 0x30 / 4);
                            city = comm ? game::cast(comm, spacelogic::kCityType) : nullptr;
                        }
                        if (!city)
                            city = game::find_object(spacelogic::kCityNoun, pos, 25.f);
                    }
                    if (city && skg::readable(city, 0x34) && F<uint32_t>(city, 0x30) == mp) {
                        g_wc_rx++;
                        callguard::Depth ra(spaceext::remote_action_depth());
                        callguard::Hold cg(g_applying_combat);
                        game::destroy_instance(city);
                        if (spaceext::is_host()) {
                            flush_active_planet_city_data(pid);
                            spacemap::sync_colony_cities_now(pid);
                        }
                    }
                    return;
                }
                void* target = game::find_object(noun, pos, 15.f);
                if (!target || !skg::readable(target, 0x34) || F<uint32_t>(target, 0x30) != mp)
                    return;
                g_wc_rx++;
                callguard::Depth ra(spaceext::remote_action_depth());
                callguard::Hold cg(g_applying_combat);
                if (msg == spacelogic::kColonyOpRepairHall) {
                    void* tc = (uint8_t*)target + 0x120;
                    if (readable_vt(tc, 0x40, 0x5C) && skg::vcall<void*>(tc, 0x0C / 4) == target) {
                        skg::vcall<void>(tc, 0x2C / 4, 0); // clear ruin state (cCombatant::SetState(0))
                        float mhp = skg::vcall<float>(tc, 0x58 / 4);
                        if (mhp > 0.f && std::isfinite(mhp))
                            F<float>(tc, 0x38) = mhp;
                    }
                } else if (msg == spacelogic::kColonyOpSell || msg == spacelogic::kColonyOpDestroyHall) {
                    // P0-19: Remove building/turret through owning cCity so mAgents340/mTurrets and
                    // layout slots clear cleanly and city->Update() refreshes colony state.
                    void* city = nullptr;
                    if (readable_vt(target, 0x28, 0x34)) {
                        void* comm = skg::vcall<void*>(target, 0x30 / 4);
                        city = comm ? game::cast(comm, spacelogic::kCityType) : nullptr;
                    }
                    if (city && skg::readable(city, 0x360) &&
                        (noun == spacelogic::kTurretNoun ? a_CityRemoveTurret : a_CityRemoveBuilding)) {
                        if (noun == spacelogic::kTurretNoun)
                            thiscall<void>(a_CityRemoveTurret, city, target, 0);
                        else
                            thiscall<void>(a_CityRemoveBuilding, city, target);
                        if (a_CityUpdate)
                            thiscall<void>(a_CityUpdate, city);
                    } else {
                        game::destroy_instance(target);
                    }
                    if (spaceext::is_host()) {
                        flush_active_planet_city_data(pid);
                        spacemap::sync_colony_cities_now(pid);
                    }
                }
            });
        } else if (op == WC_PLAYER_FX) {
            uint32_t place = r.u32(), tid = r.u32();
            std::array<float, 3> aim{r.f32(), r.f32(), r.f32()};
            int dp = (int)r.u32(), a5 = (int)r.u32();
            if (r.ok() && place && tid && net::finite3(aim.data())) {
                defer_world_op([origin, place, tid, aim, dp, a5]() {
                    squadron::replay_player_fx(origin, place, tid, aim.data(), dp, a5);
                });
            }
        }
        break;
    }
    case K_TOOL_FX: {
        uint8_t op = r.u8();
        if (!r.ok() || !g_tools_sync_fix || !in_space())
            break;
        g_tfx_rx++;
        if (op == TFX_UFO_FLAG) {
            uint32_t place = r.u32();
            uint8_t bit = r.u8(), on = r.u8();
            if (!r.ok() || bit >= 10 || !o_UFOSetFlag)
                break;
            // BUG-1785 (VIS-16): track partner's active UFO flag bitmask so cloak/shield persists across
            // puppet respawns and place transitions, and validate modes::space_puppet_ok before calling o_UFOSetFlag.
            uint16_t& mask = g_partner_ufo_flags[origin];
            if (on)
                mask |= (uint16_t)(1u << bit);
            else
                mask &= (uint16_t)~(1u << bit);
            defer_world_op([origin, place, bit, on]() {
                if (!g_tools_sync_fix || !o_UFOSetFlag || !C.my_place || C.my_place() != place)
                    return;
                void* pup = squadron::puppet_of(origin);
                if (modes::space_puppet_ok(pup)) {
                    callguard::Hold g(g_applying_tool_fx);
                    o_UFOSetFlag(pup, bit, on);
                    g_partner_ufo_flags_applied[origin] = {pup, g_partner_ufo_flags[origin]};
                }
            });
        } else if (op == TFX_SOOTHING_SONG) {
            uint32_t pid = r.u32();
            (void)pid;
            if (!r.ok() || space_rivals_active() || !o_SoothingSong || !a_NounMgrSpace)
                break;
            defer_world_op([]() {
                if (!g_tools_sync_fix || space_rivals_active() || !o_SoothingSong || !a_NounMgrSpace)
                    return;
                void* nm = cdecl_call<void*>(a_NounMgrSpace);
                void* pl = (nm && skg::readable(nm, 0x78)) ? F<void*>(nm, 0x74) : nullptr;
                if (pl) {
                    callguard::Hold g(g_applying_tool_fx);
                    o_SoothingSong(pl);
                }
            });
        } else if (op == TFX_MIND_ERASE) {
            uint32_t pid = r.u32();
            uint8_t is_global = r.u8();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || (!is_global && !net::finite3(&pos.x)))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            // Pass 3 (SGA-26): Rate-limit incoming Mind Erase packets per sender.
            double& last_me = g_mind_erase_rx_at.emplace(origin, -100.0).first->second;
            if (now - last_me < 0.25)
                break;
            last_me = now;
            defer_world_op([pid, is_global, pos]() {
                if (!g_tools_sync_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                callguard::Depth ra(spaceext::remote_action_depth());
                callguard::Hold g(g_applying_tool_fx);
                // Pass 2 (#278 #17) + Pass 3 (SGA-26): Push bounded 0x14-byte amnesia bubble onto
                // cCity::mBubbles (+0x2B8) via EP1 0x00BDF530 and zero city+0x2CC / +0x2D0 counters on global.
                struct Wipe {
                    bool global;
                    net::Vec3 at;
                    void* self_ufo;
                    void* nearest_city = nullptr;
                    float nearest_dist = 1e9f;
                } wipe{is_global != 0, pos, my_ufo()};
                auto push_amnesia_bubble = [](void* city, const net::Vec3& bpos, float fade) {
                    if (!city || !a_CityBubblesPush || !skg::readable(city, 0x2D4))
                        return;
                    uint8_t* bb0 = F<uint8_t*>(city, 0x2B8);
                    uint8_t* be0 = F<uint8_t*>(city, 0x2BC);
                    size_t cnt = (bb0 && be0 > bb0 && ((size_t)(be0 - bb0) % 0x14u) == 0u)
                                     ? ((size_t)(be0 - bb0) / 0x14u)
                                     : 0u;
                    if (!spacelogic::allow_mind_erase_bubble_push(cnt))
                        return;
                    thiscall<void>(a_CityBubblesPush, (uint8_t*)city + 0x2B8);
                    uint8_t* be = F<uint8_t*>(city, 0x2BC);
                    uint8_t* bb = F<uint8_t*>(city, 0x2B8);
                    if (bb && be > bb && (size_t)(be - bb) >= 0x14u && skg::readable(be - 0x14, 0x14)) {
                        uint8_t* elem = be - 0x14;
                        F<float>(elem, 0x00) = bpos.x;
                        F<float>(elem, 0x04) = bpos.y;
                        F<float>(elem, 0x08) = bpos.z;
                        F<float>(elem, 0x0C) = fade;
                        F<uint32_t>(elem, 0x10) = 0u;
                    }
                };
                game::for_each_object(
                    [](void* o, uint32_t n, void* u) {
                        auto& wp = *(Wipe*)u;
                        if (n != spacelogic::kCityNoun && n != spacelogic::kUfoNoun)
                            return true;
                        net::Vec3 p;
                        bool has_pos = game::object_position(o, p);
                        if (n == spacelogic::kCityNoun && !wp.global && has_pos) {
                            float d = net::dist(p, wp.at);
                            if (d < wp.nearest_dist) {
                                wp.nearest_dist = d;
                                wp.nearest_city = o;
                            }
                        }
                        bool in_range = wp.global || (has_pos && net::dist(p, wp.at) < 45.f);
                        if (!in_range)
                            return true;
                        if (n == spacelogic::kCityNoun) {
                            clear_city_combatant_attackers(o);
                            if (wp.global && skg::readable(o, 0x2D4)) {
                                F<int32_t>(o, 0x2CC) = 0;
                                F<int32_t>(o, 0x2D0) = 0;
                                if (a_CityBubblesPush && has_pos) {
                                    uint8_t* bb0 = F<uint8_t*>(o, 0x2B8);
                                    uint8_t* be0 = F<uint8_t*>(o, 0x2BC);
                                    size_t cnt = (bb0 && be0 > bb0 && ((size_t)(be0 - bb0) % 0x14u) == 0u)
                                                     ? ((size_t)(be0 - bb0) / 0x14u)
                                                     : 0u;
                                    if (spacelogic::allow_mind_erase_bubble_push(cnt)) {
                                        thiscall<void>(a_CityBubblesPush, (uint8_t*)o + 0x2B8);
                                        uint8_t* be = F<uint8_t*>(o, 0x2BC);
                                        uint8_t* bb = F<uint8_t*>(o, 0x2B8);
                                        if (bb && be > bb && (size_t)(be - bb) >= 0x14u && skg::readable(be - 0x14, 0x14)) {
                                            uint8_t* elem = be - 0x14;
                                            F<float>(elem, 0x00) = p.x;
                                            F<float>(elem, 0x04) = p.y;
                                            F<float>(elem, 0x08) = p.z;
                                            F<float>(elem, 0x0C) = 1000.0f;
                                            F<uint32_t>(elem, 0x10) = 0u;
                                        }
                                    }
                                }
                            }
                        } else if (n == spacelogic::kUfoNoun && o != wp.self_ufo && skg::readable(o, kCombat + 0x30)) {
                            clear_combatant_last_attacker((uint8_t*)o + kCombat);
                        }
                        return true;
                    },
                    &wipe);
                if (!wipe.global && wipe.nearest_city && wipe.nearest_dist < 250.f)
                    push_amnesia_bubble(wipe.nearest_city, wipe.at, 45.0f);
            });
        } else if (op == TFX_ABDUCT) {
            uint32_t pid = r.u32(), noun = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !spacelogic::is_abductable_noun(noun) || !net::finite3(&pos.x))
                break;
            std::array<uint32_t, 3> art_key{0u, 0u, 0u};
            uint32_t art_flag638 = 0u;
            if (noun == spacelogic::kPlanetaryArtifactNoun && r.left() >= 16) {
                art_key[0] = r.u32();
                art_key[1] = r.u32();
                art_key[2] = r.u32();
                art_flag638 = r.u32();
                if (!r.ok())
                    break;
            }
            // BUG-1734: protect homeworlds and enforce Space Rivals ownership/war rules on TFX_ABDUCT.
            if (spacerivals::is_protected_homeworld_planet(pid))
                break;
            if (space_rivals_active()) {
                void* sr = star_record(pid & 0xFFFFFFu);
                uint32_t owner = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
                uint32_t mp = player_pol();
                bool at_war = spaceext::relation(C.sess->my_id(), origin) == spaceext::Relation::War;
                if (owner == mp && !at_war)
                    break;
            }
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            bool remove_art = (noun == spacelogic::kPlanetaryArtifactNoun && art_key[0] != 0u && a_RemoveArtifact);
            if (cur_pid != pid && !remove_art)
                break;
            defer_world_op([origin, pid, noun, pos, art_key, art_flag638, remove_art]() {
                if (!g_tools_sync_fix || spacerivals::is_protected_homeworld_planet(pid))
                    return;
                if (space_rivals_active()) {
                    void* sr = star_record(pid & 0xFFFFFFu);
                    uint32_t owner = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
                    if (owner == player_pol() &&
                        spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::War)
                        return;
                }
                // Pass 2 (#278 #15): Remove abducted artifact from cPlanetRecord::mPlanetObjects (+0x134)
                // via EP1 SP::RemoveArtifact (0x00C71300) even when off-planet to prevent infinite duplication.
                if (remove_art) {
                    if (void* rec = planet_record_checked(pid))
                        cdecl_call<void>(a_RemoveArtifact, rec, art_key.data(), art_flag638);
                }
                if (a_Context && cdecl_call<int>(a_Context) == 0 && active_planet_id_now() == pid) {
                    if (void* target = game::find_object(noun, pos, 10.f)) {
                        callguard::Depth ra(spaceext::remote_action_depth());
                        callguard::Hold g(g_applying_tool_fx);
                        game::destroy_instance(target);
                    }
                }
            });
        } else if (op == TFX_DROP_CARGO) {
            uint32_t pid = r.u32();
            float pos[3] = {r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !net::finite3(pos))
                break;
            // Pass 2 (#278 #15): Persist dropped planetary artifacts into rec+0x134 via EP1 SP::AddArtifact (0x00C73340).
            if (r.left() >= 9 && r.u8() == 1u) {
                uint8_t item_type = r.u8();
                uint32_t key_inst = r.u32();
                uint16_t flag638 = r.u16();
                uint8_t flags = r.u8();
                if (r.ok() && key_inst != 0u && a_AddArtifact && !spacerivals::is_protected_homeworld_planet(pid) &&
                    rivals_world_packet_allowed(origin, pid)) {
                    std::array<float, 3> p_copy{pos[0], pos[1], pos[2]};
                    defer_world_op([pid, item_type, key_inst, flag638, flags, p_copy]() {
                        void* rec = planet_record_checked(pid);
                        if (!rec || !skg::readable(rec, 0x148))
                            return;
                        const uint8_t* ob = F<const uint8_t*>(rec, 0x134);
                        const uint8_t* oe = F<const uint8_t*>(rec, 0x138);
                        if (ob && oe > ob && (size_t)(oe - ob) <= 512u * 0x2Cu &&
                            skg::readable(ob, (size_t)(oe - ob)) &&
                            spacelogic::has_artifact_entry(ob, oe, key_inst, flag638))
                            return;
                        uint32_t k[3] = {key_inst, 0u, 0u};
                        uint8_t b1 = (flags & 2u) ? 1u : 0u;
                        uint8_t b2 = (flags & 0x10u) ? 1u : 0u;
                        cdecl_call<void>(a_AddArtifact, rec, (int)item_type, k, (uint32_t)flag638, b1, p_copy[0],
                                         p_copy[1], p_copy[2], b2);
                    });
                }
            }
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid == pid && H && M)
                H->log(M, SK_DEBUG, "space: partner %u dropped cargo on %08X at (%.1f, %.1f, %.1f)", origin, pid,
                       pos[0], pos[1], pos[2]);
        } else if (op == TFX_AOE_REPAIR || op == TFX_RALLY_CALL) {
            uint32_t place = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !net::finite3(&pos.x) || !C.my_place || C.my_place() != place || !coop_bonuses_allowed())
                break;
            if (op == TFX_AOE_REPAIR) {
                double& last_rx = g_aoe_repair_rx_at.emplace(origin, -100.0).first->second;
                if (!spacelogic::aoe_repair_ready(last_rx, now))
                    break; // GD-46: 1.0s receiver throttle (~7% Max HP/s)
                last_rx = now;
            }
            defer_world_op([op, place, pos]() {
                if (!g_tools_sync_fix || !C.my_place || C.my_place() != place || !coop_bonuses_allowed())
                    return;
                void* u = my_ufo();
                if (u && skg::readable(u, kPos + 12)) {
                    net::Vec3 myp{F<float>(u, kPos), F<float>(u, kPos + 4), F<float>(u, kPos + 8)};
                    // BUG-1785 (SPACE-16): ignore planet zoom altitude via repair_distance on planets, and auto-expire Rally Call bit 3.
                    float dist = (place & 0x40000000u) ? repair_distance(myp, pos) : net::dist(myp, pos);
                    if (dist < 90.f) {
                        callguard::Depth ra(spaceext::remote_action_depth());
                        callguard::Hold g(g_applying_tool_fx);
                        if (op == TFX_AOE_REPAIR && a_AddHealth && skg::readable(u, kMaxHp + 4)) {
                            float mhp = F<float>(u, kMaxHp);
                            if (mhp > 0.f && std::isfinite(mhp))
                                thiscall<void>(a_AddHealth, (uint8_t*)u + kCombat,
                                               mhp * spacelogic::kAoeRepairHealFrac);
                        } else if (op == TFX_RALLY_CALL && o_UFOSetFlag) {
                            o_UFOSetFlag(u, 3, 1);
                            if (H) {
                                g_rally_flag_until = H->time_seconds() + 30.0;
                                g_rally_flag_epoch = spaceext::world_epoch();
                            }
                        }
                    }
                }
            });
        } else if (op == TFX_STATIC_CLING) {
            uint32_t pid = r.u32();
            net::Vec3 pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !net::finite3(&pos.x))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            // BUG-1731: halt nearby non-player creatures on the same planet when a partner fires Static Cling.
            defer_world_op([pid, pos]() {
                if (!g_tools_sync_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid)
                    return;
                struct Cling {
                    net::Vec3 at;
                } cling{pos};
                game::for_each_object(
                    [](void* o, uint32_t n, void* u) {
                        auto& cl = *(Cling*)u;
                        if (n != spacelogic::kCreatureNoun && n != spacelogic::kCitizenNoun)
                            return true;
                        net::Vec3 p;
                        if (game::object_position(o, p) && net::dist(p, cl.at) < 35.f)
                            game::stop(o);
                        return true;
                    },
                    &cling);
            });
        } else if (op == TFX_SUPERSIZER) {
            uint32_t pid = r.u32();
            std::array<uint32_t, 3> key{r.u32(), r.u32(), r.u32()};
            std::array<float, 3> pos{r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || (key[0] | key[1] | key[2]) == 0 || !net::finite3(pos.data()))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid != pid)
                break;
            defer_world_op([pid, key, pos]() {
                if (!g_tools_sync_fix || !a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid ||
                    !o_ToolMsg)
                    return;
                if (!g_tool_listener)
                    probe_tool_listener();
                if (!g_tool_listener || !skg::readable(g_tool_listener, 0x1C))
                    return;
                uint32_t saved_key[3] = {F<uint32_t>(g_tool_listener, 0x04), F<uint32_t>(g_tool_listener, 0x08),
                                         F<uint32_t>(g_tool_listener, 0x0C)};
                F<uint32_t>(g_tool_listener, 0x04) = key[0];
                F<uint32_t>(g_tool_listener, 0x08) = key[1];
                F<uint32_t>(g_tool_listener, 0x0C) = key[2];
                F<float>(g_tool_listener, 0x10) = pos[0];
                F<float>(g_tool_listener, 0x14) = pos[1];
                F<float>(g_tool_listener, 0x18) = pos[2];
                {
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold g(g_applying_tool_fx);
                    o_ToolMsg(g_tool_listener, kMsgSupersizer, nullptr);
                }
                F<uint32_t>(g_tool_listener, 0x04) = saved_key[0];
                F<uint32_t>(g_tool_listener, 0x08) = saved_key[1];
                F<uint32_t>(g_tool_listener, 0x0C) = saved_key[2];
            });
        } else if (op == TFX_CROP_CIRCLE) {
            uint32_t pid = r.u32();
            float pos[3] = {r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !pid || !net::finite3(pos))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid == pid && C.notice)
                C.notice(spaceext::name_of(origin) + spaceext::tr(" drew a crop circle nearby"));
        } else if (op == TFX_STORE_TRADE) {
            uint32_t sid = r.u32();
            if (!r.ok() || !sid || space_rivals_active())
                break;
            if (H && M)
                H->log(M, SK_DEBUG, "space: partner %u committed NPC store trade in star %08X", origin, sid);
        } else if (op == TFX_BEAM_DOWN) {
            uint32_t pid = r.u32();
            if (r.ok() && pid && C.notice) {
                std::string who = spaceext::name_of(origin);
                C.notice(who + spaceext::tr(" beamed down to the planet surface"));
            }
        } else if (op == TFX_HOLOGRAM) {
            uint32_t pid = r.u32();
            float pos[3] = {r.f32(), r.f32(), r.f32()};
            if (!r.ok() || !net::finite3(pos))
                break;
            uint32_t cur_pid = (a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
            if (cur_pid == pid && C.notice)
                C.notice(spaceext::name_of(origin) + spaceext::tr(" deployed a Hologram Scout"));
        }
        break;
    }
    default:
        break;
    }
}

} // namespace spacecoop
