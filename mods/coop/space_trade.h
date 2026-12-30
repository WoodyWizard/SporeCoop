// Portable Space trade commit validation and slot incarnation tracking (BUG-2212).
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "net/protocol.h"
#include "wire/space_trade.h"

namespace spacetrade {

struct SlotGenerations {
    uint32_t session_gen = 1;
    std::array<uint32_t, net::kMaxPlayers> slot_gen{};

    SlotGenerations() { slot_gen.fill(1); }

    void on_player_event(uint8_t id)
    {
        if (id < net::kMaxPlayers)
            ++slot_gen[id];
    }

    void on_session_end()
    {
        ++session_gen;
        for (auto& g : slot_gen)
            ++g;
    }

    uint32_t current_slot_gen(uint8_t id) const
    {
        return id < net::kMaxPlayers ? slot_gen[id] : 0;
    }
};

struct GiveButton {
    uint32_t session_gen = 0;
    uint32_t world_epoch = 0;
    bool rivals = false;
    uint8_t to = 0xFF;
    uint32_t slot_gen = 0;
    std::string partner_key;
    std::string partner_name;
    wire::Key3 tool_key{};
    int n = 0;
};

struct GiveCommitState {
    bool trade_disabled = false;
    bool in_space = false;
    bool connected = false;
    bool solo_other_space = false;
    bool hold_outgoing_cargo = false;
    bool partner_here = false;
    bool partner_allied = false;
    uint32_t session_gen = 0;
    uint32_t world_epoch = 0;
    bool rivals = false;
    uint32_t slot_gen = 0;
    std::string partner_key;
    std::string partner_name;
    bool has_tool = false;
    int tool_ammo = 0;
};

enum class GiveReject : uint8_t {
    Ok = 0,
    TradeDisabled,
    NotInSpace,
    SoloSpaceSave,
    HoldRestoring,
    WorldChanged,
    NoSuchPartner,
    RecipientChanged,
    NotAllied,
    NoSuchTool,
    NotEnoughCharges,
};

// Validate recipient identity, session/slot incarnation, world epoch, and live trade eligibility
// before touching inventory or deducting charges (BUG-2212).
inline GiveReject validate_give_target(const wire::Key3& key, int n, uint8_t to,
                                       const GiveCommitState& st, const GiveButton* shown)
{
    if (st.trade_disabled)
        return GiveReject::TradeDisabled;
    if (!st.in_space || !st.connected)
        return GiveReject::NotInSpace;
    if (st.solo_other_space)
        return GiveReject::SoloSpaceSave;
    if (st.hold_outgoing_cargo)
        return GiveReject::HoldRestoring;
    if (shown) {
        if (shown->session_gen == 0 || shown->session_gen != st.session_gen)
            return GiveReject::RecipientChanged;
        if (shown->world_epoch == 0 || st.world_epoch == 0 || shown->world_epoch != st.world_epoch)
            return GiveReject::WorldChanged;
        if (!st.partner_here)
            return GiveReject::NoSuchPartner;
        if (shown->to != to ||
            shown->slot_gen == 0 || shown->slot_gen != st.slot_gen ||
            shown->partner_key.empty() || shown->partner_key != st.partner_key ||
            shown->partner_name != st.partner_name ||
            shown->rivals != st.rivals ||
            !(shown->tool_key == key) || shown->n != n)
            return GiveReject::RecipientChanged;
    } else if (!st.partner_here) {
        return GiveReject::NoSuchPartner;
    }
    if (!st.partner_allied)
        return GiveReject::NotAllied;
    return GiveReject::Ok;
}

inline GiveReject validate_give_commit(const wire::Key3& key, int n, uint8_t to,
                                       const GiveCommitState& st, const GiveButton* shown)
{
    GiveReject r = validate_give_target(key, n, to, st, shown);
    if (r != GiveReject::Ok)
        return r;
    if (!st.has_tool)
        return GiveReject::NoSuchTool;
    if (n <= 0 || st.tool_ammo < n)
        return GiveReject::NotEnoughCharges;
    return GiveReject::Ok;
}

inline const char* give_reject_message(GiveReject r)
{
    switch (r) {
    case GiveReject::Ok: return "";
    case GiveReject::TradeDisabled: return "trading is disabled";
    case GiveReject::NotInSpace: return "not in space";
    case GiveReject::SoloSpaceSave: return "in solo space save";
    case GiveReject::HoldRestoring: return "your cargo hold is being restored";
    case GiveReject::WorldChanged: return "the world changed, try again";
    case GiveReject::NoSuchPartner: return "no such partner";
    case GiveReject::RecipientChanged: return "the recipient changed, try again";
    case GiveReject::NotAllied: return "not allied with that partner";
    case GiveReject::NoSuchTool: return "no such tool to give";
    case GiveReject::NotEnoughCharges: return "not enough charges";
    }
    return "recipient changed, try again";
}

} // namespace spacetrade
