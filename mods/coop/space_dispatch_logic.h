// Pure, portable Space message dispatch and relay decision logic (Stage E3).
// Keeps common MSG_SPACE header, origin/direction, relay mode, self-echo, solo-save, and
// family-routing rules in one testable header shared by spacecoop::on_message and host unit tests.
#pragma once

#include <cstddef>
#include <cstdint>

#include "net/validate.h"
#include "space_adv_dbpf_logic.h"
#include "space_logic.h"

namespace spacedispatch {

// Sub-opcode constants inspected by Host relay classification (must match spacecoop.cpp enums).
constexpr uint8_t kKindWorldCombat = 99u;
constexpr uint8_t kKindEscortState = 102u;
constexpr uint8_t kWorldCombatPlayerFx = 4u; // WC_PLAYER_FX

enum class RelayMode : uint8_t {
    None = 0,
    BroadcastReliable,
    UnreliableAll,
    UnicastReliable,
};

enum class DispatchFamily : uint8_t {
    None = 0,
    EventsMissions, // K_DOWN(1), K_RAID(2), K_MISSION(3), K_ADV_MISSION(95), K_MISSION_CLAIM(96)
    World,          // K_TERRA(4), K_SCULPT(7), K_COLOUR(8), K_TERRA_REC(9), K_SUPERWEAPON(97), K_PLACE_OBJECT(98), K_ENTITY_RENAME(101)
    CombatTools,    // K_WORLD_COMBAT(99), K_TOOL_FX(100)
    Gift,           // K_GIFT(5), K_GIFT_BACK(6)
    Escort,         // K_ESCORT_STATE(102)
    Extension,      // spaceext::dispatch feature ranges (10..94) and any unregistered kind
};

struct EnvelopeDecision {
    bool valid_header = false;
    bool origin_ok = false;
    RelayMode relay = RelayMode::None;
    uint8_t relay_target = 0xFFu;
    bool drop_self = false;
    bool drop_other_save = false;
    DispatchFamily family = DispatchFamily::None;
    uint8_t kind = 0;
    uint8_t origin = 0;

    bool should_dispatch() const { return valid_header && origin_ok && !drop_self && !drop_other_save; }
};

inline constexpr DispatchFamily classify_family(uint8_t kind)
{
    switch (kind) {
    case 1:   // K_DOWN
    case 2:   // K_RAID
    case 3:   // K_MISSION
    case 95:  // K_ADV_MISSION
    case 96:  // K_MISSION_CLAIM
        return DispatchFamily::EventsMissions;
    case 4:   // K_TERRA
    case 7:   // K_SCULPT
    case 8:   // K_COLOUR
    case 9:   // K_TERRA_REC
    case 97:  // K_SUPERWEAPON
    case 98:  // K_PLACE_OBJECT
    case 101: // K_ENTITY_RENAME
        return DispatchFamily::World;
    case 99:  // K_WORLD_COMBAT
    case 100: // K_TOOL_FX
        return DispatchFamily::CombatTools;
    case 5:   // K_GIFT
    case 6:   // K_GIFT_BACK
        return DispatchFamily::Gift;
    case 102: // K_ESCORT_STATE
        return DispatchFamily::Escort;
    default:
        return DispatchFamily::Extension;
    }
}

inline RelayMode classify_host_relay(uint8_t kind, const uint8_t* body, size_t body_n, uint8_t from,
                                     uint8_t& out_target)
{
    out_target = 0xFFu;
    uint8_t unicast_target = 0xFFu;
    if (spaceadv::unicast_relay_target(kind, body, body_n, unicast_target)) {
        out_target = unicast_target;
        return (unicast_target != 0u && unicast_target != from) ? RelayMode::UnicastReliable : RelayMode::None;
    }
    // BUG-1730 / BUG-1736 / BUG-1769: relay ephemeral WC_PLAYER_FX and non-empty K_ESCORT_STATE poses (1..8)
    // unreliably; keep K_ESCORT_STATE clears (0) and War escort hit sub-packets (0xFF) reliable.
    bool unrel = (kind == kKindWorldCombat && body_n >= 3u && body[2] == kWorldCombatPlayerFx) ||
                 (kind == kKindEscortState && body_n >= 7u && body[6] > 0u && body[6] <= 8u);
    return unrel ? RelayMode::UnreliableAll : RelayMode::BroadcastReliable;
}

inline EnvelopeDecision decide_envelope(bool host, uint8_t my_id, uint8_t from, const uint8_t* body, size_t body_n,
                                        bool dir_table, bool guest_other_save)
{
    EnvelopeDecision d;
    if (!body || body_n < 2u)
        return d;
    d.valid_header = true;
    d.kind = body[0];
    d.origin = body[1];
    d.origin_ok = net::space_origin_ok(host, from, d.origin, d.kind, dir_table);
    if (!d.origin_ok)
        return d;
    if (host)
        d.relay = classify_host_relay(d.kind, body, body_n, from, d.relay_target);
    if (d.origin == my_id) {
        d.drop_self = true;
        return d;
    }
    if (!host && guest_other_save && !spacelogic::space_msg_allowed_in_other_save(d.kind, false)) {
        d.drop_other_save = true;
        return d;
    }
    d.family = classify_family(d.kind);
    return d;
}

} // namespace spacedispatch
