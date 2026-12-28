// Space message handlers for partner events and missions (Stage E3 pure refactor split from spacecoop.cpp):
// K_DOWN (1), K_RAID (2), K_MISSION (3), K_ADV_MISSION (95), K_MISSION_CLAIM (96).
#include "space_dispatch_internal.h"

#include <cstdio>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

#include "i18n.h"
#include "net/session.h"
#include "space_adv_dbpf.h"
#include "space_ext.h"
#include "space_rivals.h"

namespace spacecoop {

void handle_events_missions_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now)
{
    switch (kind) {
    case K_DOWN: {
        wire::space_core::Down msg;
        if (!msg.read(r))
            break;
        bool ally = coop_bonuses_allowed() && spacerivals::can_jump_to_partner(origin);
        uint8_t st = msg.state, secs = msg.secs;
        if (st == 1) {
            if (!ally)
                break; // SP-12: do not alert non-ally rivals in Space Rivals
            g_partner_down[origin] = now + secs;
            if (C.notice) {
                char b[200];
                snprintf(b, sizeof b, i18n::tr("%s's ship is disabled: fly close to repair it"), name(origin).c_str());
                C.notice(b);
            }
        } else {
            bool was = g_partner_down.erase(origin) > 0;
            if ((ally || (!g_rescue_button_fix && was)) && C.notice) {
                char b[200];
                snprintf(b, sizeof b,
                         st == 2 ? i18n::tr("%s's ship is repaired") : i18n::tr("%s's ship was destroyed"),
                         name(origin).c_str());
                C.notice(b);
            }
        }
        break;
    }
    case K_RAID: {
        wire::space_core::Raid msg;
        if (!msg.read(r))
            break;
        uint8_t event_kind = 0; // 0 = raid, 1 = eco_disaster
        uint16_t remaining = 0;
        uint32_t eco_species = 0;
        if (g_events_eco_ui_fix && r.left() >= 1) {
            event_kind = r.u8();
            if (r.left() >= 2)
                remaining = r.u16();
            if (event_kind == 1u && r.left() >= 4)
                eco_species = r.u32();
        }
        if (!spacerivals::can_jump_to_partner(origin))
            break; // SP-12: never leak raid alerts or colony star coordinates to non-ally rivals
        uint32_t place = msg.place;
        uint8_t st = msg.state;
        uint32_t pid = place & 0x3FFFFFFFu;
        uint32_t sid = star_of(place);
        uint8_t norm_kind = event_kind <= 1u ? event_kind : 0u;
        uint64_t evk = map_event_key(origin, norm_kind, pid);
        if (st == 3) {
            g_raids_told++;
            if (sid)
                g_last_star[origin] = sid;
            if (g_events_eco_ui_fix && sid) {
                if (g_partner_events.size() < 64 || g_partner_events.count(evk))
                    g_partner_events[evk] = {{origin, norm_kind, sid, pid, remaining}, pid, now, eco_species};
            }
            char rb[200];
            if (g_events_eco_ui_fix && norm_kind == 1u)
                snprintf(rb, sizeof rb, spaceext::tr("%s's colony has an eco-disaster", "На колонии %s эко-катастрофа"),
                         name(origin).c_str());
            else
                snprintf(rb, sizeof rb, i18n::tr("%s's colony is raided"), name(origin).c_str());
            g_last_raid_text = rb;
            if (C.notice)
                C.notice(g_last_raid_text + i18n::tr(": jump there from the co-op window (coop.space jump)"));
        } else {
            g_partner_events.erase(evk);
            if (C.notice) {
                char b[200];
                if (g_events_eco_ui_fix && norm_kind == 1u)
                    snprintf(b, sizeof b,
                             st == 5 ? spaceext::tr("%s's colony eco-disaster is resolved",
                                                    "Эко-катастрофа на колонии %s устранена")
                                     : spaceext::tr("%s's colony eco-disaster failed",
                                                    "Эко-катастрофа на колонии %s провалена"),
                             name(origin).c_str());
                else
                    snprintf(b, sizeof b,
                             st == 5 ? i18n::tr("%s's colony is safe") : i18n::tr("%s's colony was plundered"),
                             name(origin).c_str());
                C.notice(b);
            }
        }
        break;
    }
    case K_MISSION: {
        wire::space_core::Mission msg;
        if (!msg.read(r))
            break; // cut: no notice, no tools
        uint8_t tut_mask = 0;
        if (spacelogic::is_tutorial_sync_mission_id(msg.mission_id, tut_mask)) {
            // BUG-1559 / BUG-1648: accept tutorial sync from Host always, and from Guests in Space Together.
            if (origin == 0 || !space_rivals_active()) {
                g_tut_sync_rx++;
                g_tut_host_mask = g_tut_host_valid ? (uint8_t)(g_tut_host_mask | tut_mask) : tut_mask;
                g_tut_host_valid = true;
                schedule_tut_sync_apply();
            }
            break;
        }
        if (!coop_bonuses_allowed() || spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
            break; // GD-20: mission tool cloning and cleanup are Space Together only
        if (msg.mission_id == spacelogic::kColonizeTutorialId && !spaceext::rivals())
            g_partner_colonize_tut_epoch = spaceext::world_epoch(); // BUG-1539
        if (g_mission_sync_fix && !space_rivals_active() && msg.owner_pol != 0 &&
            msg.owner_pol != 0xFFFFFFFFu && msg.owner_pol != player_pol()) {
            double cooldown_sec = 300.0;
            uint8_t* mm = mission_mgr();
            if (mm && skg::readable(mm, 0xE8)) {
                uint32_t ms = F<uint32_t>(mm, 0xE4);
                if (ms >= 1000u && ms <= 3600000u)
                    cooldown_sec = (double)ms / 1000.0;
            }
            if (msg.source_planet != 0) {
                g_partner_mission_claimed.erase(msg.source_planet);
                for (auto eit = g_partner_events.begin(); eit != g_partner_events.end();) {
                    if (eit->second.info.origin == origin && eit->second.info.kind == 2u &&
                        eit->second.source_planet == msg.source_planet)
                        eit = g_partner_events.erase(eit);
                    else
                        ++eit;
                }
                if (g_partner_mission_cooldown.size() < 256 || g_partner_mission_cooldown.count(msg.source_planet))
                    g_partner_mission_cooldown[msg.source_planet] = now + cooldown_sec;
            }
        }
        // Defer mission cleanup / UI comm removal / inventory tool grants out of Present onto the main loop.
        g_pending_missions.push(spaceext::world_epoch(), {origin, std::move(msg)}, kPendingMissionsMax);
        if (!g_missions_flush_queued && H) {
            g_missions_flush_queued = true;
            H->run_outside_frame(flush_pending_missions_task, nullptr);
        }
        break;
    }
    case K_ADV_MISSION: {
        // Pass 2 (#278 #20) + Pass 3 (PRB-01): Gate mission_id == 0 DBPF sub-protocol on
        // g_adv_mission_fix && !space_rivals_active() && relation == Ally, and only accept chunks
        // for scenario IDs we explicitly requested in g_adv_dbpf_asked.
        if (r.left() >= 5) {
            uint32_t peek_id = 0u;
            memcpy(&peek_id, r.cur(), 4);
            if (peek_id == 0u) {
                (void)r.u32(); // consume 0 sentinel
                uint8_t sub = r.u8();
                if (!g_adv_mission_fix || !C.sess || space_rivals_active() ||
                    spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
                    break;
                if (sub == kAdvDbpfSubAsk) {
                    uint8_t target = r.u8();
                    uint32_t sid = r.u32(), gid = r.u32();
                    if (r.ok() && sid && (target == 0xFFu || target == C.sess->my_id())) {
                        defer_world_op([origin, sid, gid]() {
                            if (!connected() || !g_adv_mission_fix || space_rivals_active() || !C.sess ||
                                spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
                                return;
                            send_adventure_dbpf(origin, sid, gid);
                        });
                    }
                } else if (sub == kAdvDbpfSubChunk) {
                    uint8_t target = r.u8();
                    uint32_t sid = r.u32(), gid = r.u32(), hash = r.u32(), total = r.u32(), off = r.u32();
                    uint16_t len = r.u16();
                    if (r.ok() && target == C.sess->my_id() && len > 0 && r.left() >= len) {
                        const uint8_t* bytes = r.cur();
                        r.skip(len);
                        auto ask_it = g_adv_dbpf_asked.find(sid);
                        if (ask_it == g_adv_dbpf_asked.end() ||
                            now - ask_it->second > spacelogic::AdvDbpfAsm::kTtlSecs ||
                            !spaceadv::can_mount(sid))
                            break;
                        std::vector<uint8_t> complete;
                        bool assembled = g_adv_dbpf_asm.add_chunk(sid, gid, hash, total, off, bytes, len, now, complete);
                        if (assembled) {
                            defer_world_op([origin, sid, pkg = std::move(complete)]() {
                                if (!connected() || !g_adv_mission_fix || space_rivals_active() || !C.sess ||
                                    spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
                                    return;
                                if (spaceadv::mount_adventure_dbpf(sid, pkg))
                                    g_adv_dbpf_asked.erase(sid);
                            });
                        } else if (g_adv_dbpf_asm.entries.count(sid)) {
                            ask_it->second = now; // keep request alive while chunks make active progress
                        }
                    }
                }
                break;
            }
        }
        wire::space_core::AdvMission msg;
        if (!msg.read(r))
            break;
        if (!g_adv_mission_fix || space_rivals_active() ||
            spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
            break;
        g_adv_missions_rx++;
        bool already_queued = false;
        for (const auto& q : g_pending_adv_missions) {
            if (q.msg.mission_id == msg.mission_id && q.msg.target_planet == msg.target_planet &&
                q.msg.scenario_id == msg.scenario_id) {
                already_queued = true;
                break;
            }
        }
        if (!already_queued && g_pending_adv_missions.size() < 32)
            g_pending_adv_missions.push_back({origin, msg, spaceext::world_epoch(), now});
        break;
    }
    case K_MISSION_CLAIM: {
        wire::space_core::MissionClaim msg;
        if (!msg.read(r))
            break;
        uint32_t target_star = 0, target_planet = 0;
        uint8_t ev_kind = 2u;
        bool has_tail = false;
        if (g_events_eco_ui_fix && r.left() >= 9) {
            target_star = r.u32();
            target_planet = r.u32();
            ev_kind = r.u8();
            has_tail = true;
        }
        if (!g_mission_sync_fix || space_rivals_active() ||
            spaceext::relation(C.sess->my_id(), origin) != spaceext::Relation::Ally)
            break;
        if (msg.owner_pol == player_pol())
            break;
        g_mission_claims_rx++;
        if (msg.claimed) {
            if (g_partner_mission_claimed.size() < 256 || g_partner_mission_claimed.count(msg.source_planet))
                g_partner_mission_claimed[msg.source_planet] = {origin, msg.owner_pol, msg.mission_id};
            if (g_events_eco_ui_fix && spacerivals::can_jump_to_partner(origin)) {
                uint32_t tp = (has_tail && target_planet) ? (target_planet & 0x3FFFFFFFu) : (msg.source_planet & 0x3FFFFFFFu);
                uint32_t ts = (has_tail && target_star) ? target_star : (tp & 0xFFFFFFu);
                uint8_t ek = (has_tail && ev_kind <= 2u) ? ev_kind : 2u;
                if (ts) {
                    uint64_t evk = map_event_key(origin, ek, msg.source_planet);
                    if (g_partner_events.size() < 64 || g_partner_events.count(evk))
                        g_partner_events[evk] = {{origin, ek, ts, tp, 0u}, msg.source_planet, now};
                }
            }
        } else {
            auto it = g_partner_mission_claimed.find(msg.source_planet);
            if (it != g_partner_mission_claimed.end() && it->second.origin == origin)
                g_partner_mission_claimed.erase(it);
            for (auto eit = g_partner_events.begin(); eit != g_partner_events.end();) {
                if (eit->second.info.origin == origin && eit->second.info.kind == 2u &&
                    eit->second.source_planet == msg.source_planet)
                    eit = g_partner_events.erase(eit);
                else
                    ++eit;
            }
        }
        break;
    }
    default:
        break;
    }
}

} // namespace spacecoop
