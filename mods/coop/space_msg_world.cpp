// Space message handlers for terraforming, sculpting, superweapons, placed planet objects,
// and entity renames (Stage E3 pure refactor split from spacecoop.cpp):
// K_TERRA (4), K_SCULPT (7), K_COLOUR (8), K_TERRA_REC (9), K_SUPERWEAPON (97),
// K_PLACE_OBJECT (98), K_ENTITY_RENAME (101).
#include "space_dispatch_internal.h"
#include "call_guard.h"

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

#include "net/session.h"
#include "net/validate.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "space_rivals_logic.h"

using skg::cdecl_call;
using skg::thiscall;

namespace spacecoop {

void handle_world_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now)
{
    switch (kind) {
    case K_TERRA: {
        wire::space_core::Terra msg;
        if (msg.read(r) && rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu)) {
            std::array<float, 3> v{msg.v[0], msg.v[1], msg.v[2]};
            uint32_t place = msg.place;
            // Pass 3 (SGA-09): Defer live terraforming deltas out of Present().
            defer_world_op([place, v]() { apply_terra(place, v.data()); });
        }
        break;
    }
    case K_TERRA_REC: { // BUG-0883
        wire::space_core::TerraRec msg;
        if (msg.read(r) && rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu)) {
            std::array<float, 3> v{msg.v[0], msg.v[1], msg.v[2]};
            uint32_t place = msg.place;
            // Pass 3 (SGA-09): Defer planet record terraforming updates out of Present().
            defer_world_op([place, v]() { on_terra_rec(place, v.data()); });
        }
        break;
    }
    case K_SCULPT: { // BUG-0763 / BUG-1734
        wire::space_core::Sculpt msg;
        if (msg.read(r) && spacelogic::finite_transform(msg.xf) &&
            rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu))
            apply_sculpt(msg.place, msg.effect, msg.xf);
        break;
    }
    case K_COLOUR: { // BUG-0763 / BUG-1734
        wire::space_core::Colour msg;
        if (msg.read(r) && spacelogic::is_valid_planet_colour(msg.ramp, msg.a, msg.b) &&
            rivals_world_packet_allowed(origin, msg.place & 0x3FFFFFFFu))
            apply_colour(msg.place, (int)msg.ramp, msg.a, msg.b);
        break;
    }
    case K_SUPERWEAPON: {
        uint8_t op = r.u8();
        uint32_t pid = r.u32();
        float pos[3] = {r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !pid || !net::finite3(pos) || spacerivals::is_protected_homeworld_planet(pid) ||
            !rivals_world_packet_allowed(origin, pid))
            break;
        g_sw_rx++;
        uint32_t cur_pid = (in_space() && a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
        std::array<float, 3> p_copy{pos[0], pos[1], pos[2]};
        if (op == SW_GENESIS) {
            if (cur_pid == pid && a_StartGenesis) {
                // Pass 2 (#302 #2): Keep remote Genesis suppression active across the entire wave duration
                // (h_GenesisUpdate clears early once m158 == 0, with a 30 s upper bound).
                g_remote_genesis_pid = pid;
                g_remote_genesis_until = now + 30.0;
                defer_world_op([pid, p_copy]() {
                    if (!a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid || !a_StartGenesis)
                        return;
                    if (void* hl = active_high_lod()) {
                        g_remote_genesis_pid = pid;
                        g_remote_genesis_until = H->time_seconds() + 30.0;
                        callguard::Hold guard(g_applying_world_tool);
                        thiscall<void>(a_StartGenesis, hl, p_copy.data());
                    }
                });
            }
        } else if (op == SW_BUSTER_DET || op == SW_BUSTER_FIN) {
            if (op == SW_BUSTER_FIN)
                record_destroyed_planet(pid);
            if (cur_pid == pid && o_ToolMsg) {
                defer_world_op([pid, op]() {
                    if (!a_Context || cdecl_call<int>(a_Context) != 0 || active_planet_id_now() != pid || !o_ToolMsg)
                        return;
                    if (!g_tool_listener)
                        probe_tool_listener();
                    if (!g_tool_listener)
                        return;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold guard(g_applying_world_tool);
                    callguard::Hold app(g_applying);
                    uint32_t dummy[11] = {};
                    o_ToolMsg(g_tool_listener, op == SW_BUSTER_DET ? kMsgBusterDetonate : kMsgBusterFinish, dummy);
                });
            } else if (op == SW_BUSTER_FIN) {
                // BUG-1731 / BUG-1785 (SPACE-02): defer real destroyed-planet state (SetDestroyed 0x100 +
                // SetTechLevel(0) + star 0x40 + child moons) out of Present via g_pending_busters.
                g_pending_busters.insert(spaceext::world_epoch(), pid, kPendingBustersMax);
            }
        } else if (op == SW_MONOLITH) {
            std::array<uint32_t, 3> sp_copy{0u, 0u, 0u};
            if (r.left() >= 12) {
                sp_copy[0] = r.u32();
                sp_copy[1] = r.u32();
                sp_copy[2] = r.u32();
                if (!r.ok())
                    break;
            }
            void* star = star_record(pid & 0xFFFFFFu);
            if (star && skg::readable(star, 0x60))
                F<uint32_t>(star, 0x5C) |= 0x8u; // monolith flag on star
            PendingMonolith pm{origin, p_copy, sp_copy};
            if (cur_pid == pid) {
                defer_world_op([pid, pm]() { apply_monolith_on_planet(pid, pm); });
            } else {
                if (g_pending_monoliths.count(pid) || g_pending_monoliths.size() < 64)
                    g_pending_monoliths[pid] = pm;
                // P1-42 + Pass 2 (#278 #16): Persist species_key, mPlanetObjects (+0x134), AND
                // cSPSimulatorSpaceGame::mPlanetsToUplift (+0xDC) off-planet so uplift persists across saves.
                defer_world_op([pid, pm]() {
                    apply_monolith_species(pm.origin, pid, pm.species.data());
                    if (void* rec = planet_record_checked(pid))
                        persist_monolith_object(rec, pm.pos.data());
                    persist_monolith_uplift(pid);
                });
            }
        }
        break;
    }
    case K_PLACE_OBJECT: {
        QueuedPlaceObj q;
        q.origin = origin;
        q.op = r.u8();
        q.planet = r.u32();
        q.prop_id = r.u32();
        if (!r.ok() || !q.planet || !rivals_world_packet_allowed(origin, q.planet))
            break;
        if (q.op == PO_BUILDING || q.op == PO_UBER_TURRET) {
            q.pos[0] = r.f32(); q.pos[1] = r.f32(); q.pos[2] = r.f32();
            q.health = r.f32();
            // Pass 2 (#302 #1 P0): PO_BUILDING carries health (10000.0f), not scale; accept <= 1000000.0f.
            if (!r.ok() || !net::finite3(q.pos) || !std::isfinite(q.health) || q.health <= 0.f ||
                q.health > spacelogic::kPoBuildingMaxHealth)
                break;
            if (q.op == PO_BUILDING && q.prop_id == kPropWildlifeSanctuary) {
                void* rec = planet_record_checked(q.planet);
                if (rec && skg::readable(rec, 0x30))
                    F<uint32_t>(rec, 0x2C) |= 0x800u; // immediately flag Wildlife Sanctuary off-planet too
            }
        } else if (q.op == PO_TERRAIN_STAMP || q.op == PO_SANCTUARY) {
            if (r.left() < 0x38)
                break;
            memcpy(q.xf, r.cur(), 0x38);
            r.skip(0x38);
            if (!r.ok() || !spacelogic::finite_transform(q.xf))
                break;
            if (q.op == PO_SANCTUARY) {
                void* rec = planet_record_checked(q.planet);
                if (rec && skg::readable(rec, 0x30))
                    F<uint32_t>(rec, 0x2C) |= 0x800u;
            }
        } else {
            break;
        }
        g_po_rx++;
        uint32_t cur_pid = (in_space() && a_Context && cdecl_call<int>(a_Context) == 0) ? active_planet_id_now() : 0;
        if (cur_pid == q.planet) {
            defer_world_op([q]() {
                if (a_Context && cdecl_call<int>(a_Context) == 0 && active_planet_id_now() == q.planet)
                    apply_place_obj_now(q);
            });
        } else {
            // Pass 2 (#278 #19 + #302 #8): Persist PO_UBER_TURRET & PO_BUILDING directly into rec+0x134
            // off-planet (skipping Rival Embassy). For PO_UBER_TURRET (including Space Rivals), once
            // persisted into rec+0x134 do not also queue into g_pending_place_objs because Planet_Enter
            // (EP1 0x00FF9DD6 -> h_PlaceUber) spawns & re-stamps it cleanly on every entry.
            bool riv = space_rivals_active() || spaceext::rivals();
            bool from_self = C.sess && q.origin == C.sess->my_id();
            auto riv_act = spacerivals::classify_rival_place_object(
                riv, from_self, q.op == PO_UBER_TURRET, q.op == PO_BUILDING && is_embassy_prop_id(q.prop_id));
            if (riv_act == spacerivals::RivalPlaceObjAction::SkipRivalEmbassy)
                break;
            if (q.op == PO_UBER_TURRET && spacerivals::persist_offplanet_uber_only(riv_act)) {
                defer_world_op([q]() {
                    if (void* rec = planet_record_checked(q.planet)) {
                        persist_planet_tool_object(rec, q.prop_id, q.pos, false);
                        return;
                    }
                    spacelogic::try_push_capped_map(g_pending_place_objs, q.planet, q, 128, 32);
                });
                break;
            }
            if (q.op == PO_BUILDING && riv_act == spacerivals::RivalPlaceObjAction::ApplyNative) {
                // Pass 3 (SGA-06): Persist with sanitized health and only fall back to g_pending_place_objs
                // when planet_record_checked(q.planet) == nullptr so Planet_Enter never spawns duplicates.
                defer_world_op([q]() {
                    if (void* rec = planet_record_checked(q.planet)) {
                        persist_planet_tool_object(rec, q.prop_id, q.pos, true, q.health);
                        if (q.prop_id == kPropWildlifeSanctuary && skg::readable(rec, 0x30))
                            F<uint32_t>(rec, 0x2C) |= 0x800u;
                        return;
                    }
                    spacelogic::try_push_capped_map(g_pending_place_objs, q.planet, q, 128, 32);
                });
                break;
            }
            spacelogic::try_push_capped_map(g_pending_place_objs, q.planet, q, 128, 32);
        }
        break;
    }
    case K_ENTITY_RENAME: {
        uint8_t is_star = r.u8();
        uint32_t id = r.u32();
        std::string name = r.str8();
        if (!r.ok() || !g_rename_sync_fix || !in_space() || !id || name.empty() || name.size() > 64)
            break;
        std::u16string u16 = utf8_to_u16(name);
        if (u16.empty())
            break;
        // BUG-1734 / BUG-1735 / BUG-1787 (SPACE-21): in Space Rivals restrict renames to stars/planets owned by
        // origin's mirror empire, defer o_StarSetName / o_PlanetSetName out of Present, record on Host for rejoin
        // replay, and queue off-star planet renames until the star's planets are generated.
        defer_world_op([origin, is_star, id, name = std::move(name), u16 = std::move(u16)]() {
            if (!g_rename_sync_fix || !in_space())
                return;
            uint32_t sid = id & 0xFFFFFFu;
            if (space_rivals_active()) {
                void* sr = star_record(sid);
                uint32_t owner = (sr && skg::readable(sr, 0x58)) ? F<uint32_t>(sr, 0x54) : 0xFFFFFFFFu;
                uint32_t origin_pol = spaceallies::mirror_pol_of(origin);
                if (!origin_pol || origin_pol == 0xFFFFFFFFu || owner != origin_pol)
                    return;
            }
            record_custom_rename(is_star, id, name);
            const char16_t* view[2] = {u16.data(), u16.data() + u16.size()};
            if (is_star && o_StarSetName) {
                if (void* sr = star_record(sid)) {
                    g_rename_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold rg(g_applying_rename);
                    o_StarSetName(sr, view);
                }
            } else if (!is_star && o_PlanetSetName) {
                if (void* pr = planet_record_checked(id)) {
                    g_rename_rx++;
                    callguard::Depth ra(spaceext::remote_action_depth());
                    callguard::Hold rg(g_applying_rename);
                    o_PlanetSetName(pr, view);
                } else {
                    uint32_t ep = spaceext::world_epoch();
                    if (g_pending_planet_renames_epoch != ep) {
                        g_pending_planet_renames.clear();
                        g_pending_planet_renames_epoch = ep;
                    }
                    if (g_pending_planet_renames.count(id) || g_pending_planet_renames.size() < kPendingPlanetRenamesMax)
                        g_pending_planet_renames[id] = u16;
                }
            }
        });
        break;
    }
    default:
        break;
    }
}

} // namespace spacecoop
