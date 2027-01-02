// Spore ModAPI (MSVC) Drop-In Co-op Bridge Example
//
// Copy this file (alongside sdk/include/sporecoop_mod_sdk.h and sporecoop_mod.hpp)
// into any 32-bit MSVC Spore ModAPI SDK project. Zero .lib link dependency:
//   - When Spore runs in single-player (coop.dll not loaded), sporecoop_try_connect()
//     returns NULL cleanly and the mod falls back to normal local behavior.
//   - When SporeCoop is loaded, the mod registers as a ModAPI bridge, opens a
//     namespaced reliable channel, and synchronizes host-authoritative Adventure
//     checkpoints and Space tool activations across all players.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "sporecoop_mod.hpp"

namespace modapi_bridge_example {

// Packed POD wire payloads (fixed-width integers, no STL/EASTL across DLLs).
struct CheckpointPacket {
    uint32_t act_index;
    uint32_t adventure_instance;
    uint32_t adventure_type;
    uint32_t adventure_group;
};

struct SpaceToolPacket {
    uint32_t star_id;
    uint32_t planet_id;
    uint32_t tool_instance;
    float    target_x;
    float    target_y;
    float    target_z;
};

constexpr uint16_t kOpCheckpointBroadcast = 10u;
constexpr uint16_t kOpSpaceToolRequest    = 20u;
constexpr uint16_t kOpSpaceToolConfirmed  = 21u;

class MyModCoopBridge {
public:
    // Call once from Initialize() in your Spore ModAPI dllmain.cpp (or lazily on first frame).
    bool init()
    {
        bridge_ = sc::Bridge::try_connect(SC_MOD_ABI_VERSION);
        if (!bridge_.connected()) {
            // Single-player: coop.dll is not loaded; operate locally without error.
            return false;
        }

        ScModInfo info{};
        info.abi_version = SC_MOD_ABI_VERSION;
        info.struct_size = static_cast<uint32_t>(sizeof(info));
        info.id = "example.modapi_bridge";
        info.name = "ModAPI Co-op Bridge Example";
        info.version = "1.0.0";
        info.author = "SporeModder";
        info.description = "Demonstrates host-authoritative Adventure checkpoints and Space tool RPC.";
        info.kind = SC_MOD_KIND_MODAPI_BRIDGE;
        info.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
        info.flags = SC_MOD_FLAG_USES_NET;

        static const char* const kClaims[] = {"example.space_supertool"};
        ScModDescriptor desc{};
        desc.struct_size = static_cast<uint32_t>(sizeof(desc));
        desc.claim_count = 1u;
        desc.claims = kClaims;
        desc.min_coop_version = "0.8.99";

        if (bridge_.register_mod(info, &desc) != SC_OK) {
            bridge_ = sc::Bridge();
            return false;
        }

        rpc_ = bridge_.open_channel("modapi_rpc", SC_NET_CH_RELIABLE);
        if (rpc_) {
            rpc_.set_handler([this](uint32_t from_peer, ScChannelId, uint16_t opcode, const uint8_t* data,
                                    uint32_t len, uint32_t) {
                on_rpc(from_peer, opcode, data, len);
            });
        }

        // Host broadcasts Adventure checkpoint saves to all guests.
        hook_checkpoint_ = bridge_.on<ScEvAdvCheckpoint>([this](ScEvAdvCheckpoint& ev) -> ScHookResult {
            if (ev.action == 0u && bridge_.is_host() && rpc_) {
                CheckpointPacket pkt{
                    ev.act_index,
                    ev.adventure_key.instance,
                    ev.adventure_key.type,
                    ev.adventure_key.group,
                };
                rpc_.broadcast_pod(kOpCheckpointBroadcast, pkt);
            }
            return SC_HOOK_CONTINUE;
        });

        // Observe Space tool use; guests forward custom tool activations to Host for validation.
        hook_space_tool_ = bridge_.on<ScEvSpaceToolUse>([this](ScEvSpaceToolUse& ev) -> ScHookResult {
            if (!bridge_.is_authoritative() && rpc_) {
                SpaceToolPacket req{
                    ev.star_id,
                    ev.planet_id,
                    ev.tool_key.instance,
                    ev.target_pos.x,
                    ev.target_pos.y,
                    ev.target_pos.z,
                };
                rpc_.send_pod_to_host(kOpSpaceToolRequest, req);
            }
            return SC_HOOK_CONTINUE;
        });

        return true;
    }

    // Call from Dispose() in your Spore ModAPI dllmain.cpp.
    void shutdown()
    {
        hook_space_tool_.reset();
        hook_checkpoint_.reset();
        rpc_.reset();
        bridge_.unregister();
    }

    // Example helper called by your ModAPI custom tool trigger:
    // Executes immediately in single-player or on Host; requests approval from Host on Guests.
    void trigger_custom_space_tool(uint32_t star_id, uint32_t planet_id, uint32_t tool_id, float x, float y, float z)
    {
        SpaceToolPacket pkt{star_id, planet_id, tool_id, x, y, z};
        if (!bridge_.connected() || bridge_.is_authoritative()) {
            apply_space_tool_locally(pkt);
            if (bridge_.connected() && bridge_.is_host() && rpc_)
                rpc_.broadcast_pod(kOpSpaceToolConfirmed, pkt);
            return;
        }
        if (rpc_)
            rpc_.send_pod_to_host(kOpSpaceToolRequest, pkt);
    }

private:
    void on_rpc(uint32_t from_peer, uint16_t opcode, const uint8_t* data, uint32_t len)
    {
        if (opcode == kOpCheckpointBroadcast && len == sizeof(CheckpointPacket)) {
            CheckpointPacket pkt{};
            std::memcpy(&pkt, data, sizeof(pkt));
            // Always mutate Spore game/UI objects outside Present().
            bridge_.post_outside_frame([this, pkt] {
                on_remote_checkpoint(pkt);
            });
        } else if (opcode == kOpSpaceToolRequest && len == sizeof(SpaceToolPacket)) {
            if (!bridge_.is_host())
                return;
            SpaceToolPacket req{};
            std::memcpy(&req, data, sizeof(req));
            // Host validates request, applies locally, and broadcasts confirmation to all peers.
            apply_space_tool_locally(req);
            if (rpc_)
                rpc_.broadcast_pod(kOpSpaceToolConfirmed, req);
            (void)from_peer;
        } else if (opcode == kOpSpaceToolConfirmed && len == sizeof(SpaceToolPacket)) {
            SpaceToolPacket pkt{};
            std::memcpy(&pkt, data, sizeof(pkt));
            apply_space_tool_locally(pkt);
        }
    }

    void on_remote_checkpoint(const CheckpointPacket& pkt)
    {
        std::string msg = "Synced checkpoint at Act " + std::to_string(pkt.act_index + 1u);
        bridge_.notify(SC_NOTIFY_INFO, msg.c_str());
    }

    void apply_space_tool_locally(const SpaceToolPacket& pkt)
    {
        // Replace this stub with your Spore ModAPI tool effect logic.
        if (bridge_.connected()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Space tool 0x%08X triggered at (%.1f, %.1f, %.1f)",
                          pkt.tool_instance, pkt.target_x, pkt.target_y, pkt.target_z);
            bridge_.notify(SC_NOTIFY_MOD, buf);
        }
    }

    sc::Bridge        bridge_;
    sc::ScopedChannel rpc_;
    sc::ScopedHook    hook_checkpoint_;
    sc::ScopedHook    hook_space_tool_;
};

// Global singleton used from Spore ModAPI Initialize() / Dispose().
MyModCoopBridge g_coop_bridge;

} // namespace modapi_bridge_example
