// SporeCoop Modding SDK Host Runtime (mods/coop/modsdk.{h,cpp}).
//
// Owns:
//   - ScModApi v1 implementation & C export `sporecoop_get_api` for external MSVC/Ribosome shims
//   - Managed mod scanner & shadow-copy DLL loader (`mods/coop_mods/<id>/mod.json`)
//   - Streaming DBPF custom .package scanner/hasher + external loader / hazard detection
//   - Live 32-bit virtual memory & 4GB/LAA health monitor (throttled, zero frame hitch)
//   - CAP_MODS handshake digest + Family 11 (`MSG_MOD_MANIFEST`, `MSG_MOD_NET`, `MSG_MOD_SYNC`)
//   - Lifecycle, player state, SaveStrip, per-world/per-player pstore, and autosave bridges
//   - The 7 UI-facing callbacks for coop_ui::Api and the `coop.mods` console command
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "net/protocol.h"
#include "net/session.h"
#include "sporekit.h"
#include "ui_mods_layout.h"

namespace modsdk {

struct PeerLiveState {
    uint32_t raw_mode_id = 0;
    uint32_t place_id = 0;
    bool has_state = false;
};

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void(const std::string&)> feed;
    std::function<void(const std::string&, const char*)> feed_kind;
    std::function<void(const std::string&)> chat_log;
    std::function<std::string()> my_name;
    std::function<uint32_t()> mode;
    std::function<uint32_t()> world;
    std::function<std::string()> world_name;
    std::function<bool()> is_rivals;
    std::function<bool()> is_paused;
    std::function<bool()> input_blocked;
    std::function<void*()> local_entity;
    std::function<uint32_t(void* raw_obj)> entity_net_id;
    std::function<void*(uint32_t net_id)> entity_by_net_id;
    std::function<PeerLiveState(uint8_t peer_id)> peer_live_state;
    std::function<bool()> is_autosave_active;
    std::function<void()> on_package_mounted;
    std::function<bool(uint32_t id, uint32_t group)> probe_part_known;
};

void init(const SkHost* host, SkMod* mod, Ctx ctx);
void load_all();
void tick(double now, float dt);
void on_overlay(void* d3d_dev);
void on_stage_change(uint32_t prev_mode, uint32_t new_mode);
void sync_session_authority();
void shutdown();

// Session handshake & Family 11 network hooks
net::ModHandshakeDigest build_handshake_digest();
bool check_incoming_handshake(const std::string& peer_name, bool peer_has_mods,
                              const net::ModHandshakeDigest& peer_mods, std::string& reject_reason);
void on_peer_connected(uint8_t peer_id);
void on_mod_manifest(uint8_t from, net::Reader& r);
void on_mod_net(uint8_t from, net::Reader& r);
void on_mod_sync(uint8_t from, net::Reader& r);
void on_mod_blob(uint8_t from, net::Reader& r);

// Autosave coordination, HUD extra lines & crash/support diagnostics
bool autosave_inhibited();
const char* autosave_inhibit_reason();
std::string hud_extra_line(uint32_t* out_argb = nullptr);
std::vector<std::pair<std::string, uint32_t>> hud_extra_lines(size_t max_lines = 2u);
std::string diag_summary();
std::string fault_attribution(const char* fault_arg);

// The 7 UI-facing callbacks wired into coop_ui::Api
coop_ui::mods_layout::ModsSnapshot ui_snapshot();
bool ui_toggle_mod(const std::string& id, bool enable, std::string& err);
bool ui_set_policy(int policy, std::string& err);
bool ui_set_option(const std::string& id, const std::string& key, int value, std::string& err);
void ui_rescan();
bool ui_copy_modlist(std::string* out_text = nullptr);
void ui_open_folder();

} // namespace modsdk
