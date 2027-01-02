// Hello Co-op Mod - Native SporeCoop Modding SDK C++17 Example
//
// Build (from SporeCoop root):
//   make examples
// Install:
//   Copy mod.json and build/examples/hello_coop_mod.dll into
//   SporebinEP1/mods/coop_mods/example.hello_coop/
//
// Demonstrates:
//   1. Declarative F9 Mods UI options (toggle, choice, host-synced int_range)
//   2. Custom reliable network channel "hello" with ping/pong RPC
//   3. Typed SC_HOOK_STAGE_CHANGE and SC_HOOK_CREATURE_DNA_GAIN hooks
//   4. HUD extra line and toast notifications
//   5. World-scoped persistent counters via store_put_world / store_get_world

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "sporecoop_mod.hpp"

namespace {

constexpr uint16_t kOpPing = 1u;
constexpr uint16_t kOpPong = 2u;

const char* stage_label(uint32_t stage)
{
    switch (stage) {
    case SC_STAGE_MENU:      return "Menu";
    case SC_STAGE_CELL:      return "Cell";
    case SC_STAGE_CREATURE:  return "Creature";
    case SC_STAGE_TRIBE:     return "Tribe";
    case SC_STAGE_CIV:       return "Civ";
    case SC_STAGE_SPACE:     return "Space";
    case SC_STAGE_ADVENTURE: return "Adventure";
    case SC_STAGE_EDITOR:    return "Editor";
    case SC_STAGE_LOAD:      return "Load";
    default:                 return "None";
    }
}

class HelloCoopMod final : public sc::ModBase {
public:
    static ScModInfo info()
    {
        ScModInfo out{};
        out.abi_version = SC_MOD_ABI_VERSION;
        out.struct_size = static_cast<uint32_t>(sizeof(ScModInfo));
        out.id = "example.hello_coop";
        out.name = "Hello Co-op Mod";
        out.version = "1.0.0";
        out.author = "SporeCoop SDK";
        out.description = "Example native SporeCoop SDK mod.";
        out.kind = SC_MOD_KIND_SDK_DLL;
        out.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
        out.flags = SC_MOD_FLAG_HOT_RELOADABLE | SC_MOD_FLAG_HAS_OPTIONS | SC_MOD_FLAG_USES_NET |
                    SC_MOD_FLAG_USES_STORE;
        return out;
    }

    bool on_init() override
    {
        register_translations();

        // 1. Register F9 Mods tab options using canonical English keys (modsdk dynamically resolves
        // registered i18n strings on live language switches) and bind live change listeners.
        sc::OptionBuilder::toggle("ping_toast", "Ping Toast", true)
            .tooltip("Show a toast when ping/pong RPC arrives.")
            .register_with(bridge(), [this](std::string_view, int32_t v) {
                ping_toast_ = (v != 0);
            });

        sc::OptionBuilder::choice("banner_style", "Banner Style", {"Compact", "Detailed"}, 0)
            .tooltip("Format for the Hello Co-op HUD status line.")
            .register_with(bridge(), [this](std::string_view, int32_t v) {
                banner_style_ = v;
                refresh_hud();
            });

        sc::OptionBuilder::int_range("bonus_dna", "Bonus DNA", 0, 50, 0)
            .tooltip("Host-synced bonus DNA added on Creature stage DNA gains.")
            .host_synced(true)
            .register_with(bridge(), [this](std::string_view, int32_t v) {
                bonus_dna_ = v;
                refresh_hud();
            });

        sync_options_from_host();
        load_world_counters();

        // 2. Open custom reliable RPC channel "hello".
        auto& ch = track_channel(bridge().open_channel("hello", SC_NET_CH_RELIABLE));
        if (ch) {
            hello_ch_ = &ch;
            ch.set_handler([this](uint32_t from_peer, ScChannelId, uint16_t opcode, const uint8_t* data,
                                  uint32_t len, uint32_t) {
                on_hello_packet(from_peer, opcode, data, len);
            });
        }

        // 3. Subscribe to stage transitions and Creature DNA gains.
        track_hook<ScEvStageChange>([this](ScEvStageChange& ev) -> ScHookResult {
            on_stage_change(ev);
            return SC_HOOK_CONTINUE;
        });

        track_hook<ScEvCreatureDnaGain>([this](ScEvCreatureDnaGain& ev) -> ScHookResult {
            if (bonus_dna_ > 0 && (ev.is_host != 0 || bridge().is_solo()) && ev.amount > 0.0f) {
                ev.amount += static_cast<float>(bonus_dna_);
                return SC_HOOK_MODIFIED;
            }
            return SC_HOOK_CONTINUE;
        });

        // 4. SDK v1.1 total-conversion capabilities probe (guarded by SC_SDK_HAS).
        if (SC_SDK_HAS(bridge().api(), d3d_inside_overlay))
            run_v11_probe();

        if (SC_SDK_HAS(bridge().api(), log)) {
            bridge().api()->log(bridge().self(), SC_LOG_INFO,
                                "hello_coop_mod ready (ping_toast=%d banner_style=%d bonus_dna=%d)",
                                ping_toast_ ? 1 : 0, banner_style_, bonus_dna_);
        }
        return true;
    }

    void on_unload() override
    {
        if (SC_SDK_HAS(bridge().api(), ui_hud_set_line))
            bridge().api()->ui_hud_set_line(bridge().self(), "hello_status", nullptr, 0u);
        hello_ch_ = nullptr;
    }

private:
    std::string tr(const char* key) const
    {
        const ScModApi* api = bridge().api();
        if (SC_SDK_HAS(api, i18n_tr)) {
            const char* s = api->i18n_tr(bridge().self(), key, key);
            if (s && *s)
                return std::string(s);
        }
        return key ? std::string(key) : std::string();
    }

    void register_translations() const
    {
        const ScModApi* api = bridge().api();
        if (!SC_SDK_HAS(api, i18n_register_string))
            return;
        auto ru = [&](const char* k, const char* v) {
            api->i18n_register_string(bridge().self(), "ru", k, v);
        };
        ru("Example native SporeCoop SDK mod demonstrating F9 options, reliable RPC, stage and DNA hooks, HUD lines, and world-scoped persistence.",
           "Пример нативного SDK-мода SporeCoop: опции F9, надёжный RPC, хуки этапов и ДНК, HUD и сохранение по мирам.");
        ru("Ping Toast", "Тост Ping");
        ru("Show a toast when ping/pong RPC arrives.", "Показывать уведомление при получении ping/pong RPC.");
        ru("Show a notification toast when a ping or pong RPC arrives on the hello channel.",
           "Показывать уведомление при получении ping/pong RPC по каналу hello.");
        ru("Banner Style", "Стиль HUD");
        ru("Compact", "Краткий");
        ru("Detailed", "Подробный");
        ru("Format for the Hello Co-op HUD status line.", "Формат строки статуса Hello Co-op в HUD.");
        ru("Choose how the Hello Co-op HUD status line is formatted.",
           "Выбор формата строки статуса Hello Co-op в HUD.");
        ru("Bonus DNA", "Бонус ДНК");
        ru("Host-synced bonus DNA added on Creature stage DNA gains.",
           "Бонус ДНК на этапе Существа (синхронизируется хостом).");
        ru("Host-authoritative bonus DNA added to Creature stage DNA gains.",
           "Бонус ДНК от хоста при получении ДНК на этапе Существа.");
    }

    void sync_options_from_host()
    {
        const ScModApi* api = bridge().api();
        if (!SC_SDK_HAS(api, ui_get_option_int))
            return;
        int32_t v = 0;
        if (api->ui_get_option_int(bridge().self(), "ping_toast", &v) == SC_OK)
            ping_toast_ = (v != 0);
        if (api->ui_get_option_int(bridge().self(), "banner_style", &v) == SC_OK)
            banner_style_ = v;
        if (api->ui_get_option_int(bridge().self(), "bonus_dna", &v) == SC_OK)
            bonus_dna_ = v;
    }

    uint32_t load_u32_world_key(const char* key) const
    {
        std::vector<uint8_t> raw;
        if (!bridge().store_get_world_bytes(key, raw) || raw.size() < 4u)
            return 0u;
        uint32_t v = 0u;
        std::memcpy(&v, raw.data(), 4u);
        return v;
    }

    void save_u32_world_key(const char* key, uint32_t val) const
    {
        bridge().store_put_world(key, &val, static_cast<uint32_t>(sizeof(val)));
    }

    void load_world_counters()
    {
        stage_visits_ = load_u32_world_key("stage_visits");
        rpc_pings_ = load_u32_world_key("rpc_pings");
    }

    void refresh_hud()
    {
        const ScModApi* api = bridge().api();
        if (!SC_SDK_HAS(api, ui_hud_set_line))
            return;
        if (stage_visits_ == 0u && rpc_pings_ == 0u && bonus_dna_ == 0) {
            api->ui_hud_set_line(bridge().self(), "hello_status", nullptr, 0u);
            return;
        }
        char buf[120];
        if (banner_style_ == 1) {
            std::snprintf(buf, sizeof(buf), "HelloMod: %s | visits=%u pings=%u bonusDNA=+%d",
                          stage_label(cur_stage_), stage_visits_, rpc_pings_, bonus_dna_);
        } else {
            std::snprintf(buf, sizeof(buf), "HelloMod: pings=%u (+%d DNA)", rpc_pings_, bonus_dna_);
        }
        api->ui_hud_set_line(bridge().self(), "hello_status", buf, 0xFF7AD4FFu);
    }

    void on_stage_change(const ScEvStageChange& ev)
    {
        cur_stage_ = ev.new_stage;
        if (ev.new_stage >= SC_STAGE_CELL && ev.new_stage <= SC_STAGE_ADVENTURE) {
            load_world_counters();
            stage_visits_++;
            save_u32_world_key("stage_visits", stage_visits_);
            refresh_hud();
        }
    }

    void on_hello_packet(uint32_t from_peer, uint16_t opcode, const uint8_t* data, uint32_t len)
    {
        std::string payload;
        if (data && len > 0u)
            payload.assign(reinterpret_cast<const char*>(data), len);

        if (opcode == kOpPing) {
            rpc_pings_++;
            save_u32_world_key("rpc_pings", rpc_pings_);
            refresh_hud();
            if (SC_SDK_HAS(bridge().api(), log)) {
                bridge().api()->log(bridge().self(), SC_LOG_INFO, "hello RPC ping #%u from peer %u: %s",
                                    rpc_pings_, from_peer, payload.c_str());
            }
            if (ping_toast_) {
                std::string toast = "HelloMod ping #" + std::to_string(rpc_pings_) +
                                    (payload.empty() ? "" : (": " + payload));
                bridge().notify(SC_NOTIFY_MOD, toast.c_str());
            }
            if (hello_ch_ && hello_ch_->valid()) {
                std::string reply = "pong:" + payload;
                if (bridge().is_host())
                    hello_ch_->send_to_peer(from_peer, kOpPong, reply.data(),
                                            static_cast<uint32_t>(reply.size()), SC_NET_SEND_RELIABLE);
                else
                    hello_ch_->send_to_host(kOpPong, reply.data(),
                                            static_cast<uint32_t>(reply.size()), SC_NET_SEND_RELIABLE);
            }
        } else if (opcode == kOpPong) {
            if (SC_SDK_HAS(bridge().api(), log)) {
                bridge().api()->log(bridge().self(), SC_LOG_INFO, "hello RPC pong from peer %u: %s",
                                    from_peer, payload.c_str());
            }
            if (ping_toast_) {
                std::string toast = "HelloMod " + (payload.empty() ? std::string("pong") : payload);
                bridge().notify(SC_NOTIFY_SUCCESS, toast.c_str());
            }
        }
    }

    void run_v11_probe()
    {
        // a) Content-addressed blob publish + read-back
        const std::string sample_blob_str = "hello_coop_v11_blob_probe";
        std::vector<uint8_t> sample_blob(sample_blob_str.begin(), sample_blob_str.end());
        uint64_t blob_hash = 0ull;
        std::vector<uint8_t> blob_back;
        const bool blob_ok = bridge().blob_publish(sample_blob, blob_hash) == SC_OK &&
                             blob_hash != 0ull && bridge().blob_has(blob_hash) &&
                             bridge().blob_read(blob_hash, blob_back) && blob_back == sample_blob;

        // b) Per-world binary file write + read + delete
        const std::vector<uint8_t> wf_bytes = {0x53u, 0x43u, 0x31u, 0x31u, 0xAAu, 0x55u};
        std::vector<uint8_t> wf_back;
        const bool wfile_ok = bridge().world_file_put("hello_v11_probe.bin", wf_bytes) == SC_OK &&
                              bridge().world_file_get("hello_v11_probe.bin", wf_back) && wf_back == wf_bytes &&
                              bridge().world_file_delete("hello_v11_probe.bin") == SC_OK;

        // c) Custom replicated world object subscribe + upsert + list + remove
        track_world_obj_sub(bridge().world_obj_subscribe(
            [this](uint32_t event_kind, const ScWorldObjectState*, const uint8_t*, uint32_t) {
                if (event_kind == SC_WOBJ_SPAWN || event_kind == SC_WOBJ_UPDATE)
                    wobj_events_++;
            }));
        ScWorldObjectState obj{};
        obj.obj_id = 0x11001ull;
        obj.type_id = 0x00010001u;
        obj.planet_id = 1u;
        obj.scale = 1.0f;
        obj.quat[3] = 1.0f;
        const uint8_t tag[3] = {'v', '1', '1'};
        std::vector<uint64_t> listed;
        ScWorldObjectState obj_back{};
        std::vector<uint8_t> custom_back;
        const bool wobj_ok = bridge().world_obj_upsert(obj, tag, 3u) == SC_OK &&
                             bridge().world_obj_get(obj.obj_id, obj_back, &custom_back) &&
                             custom_back.size() == 3u &&
                             bridge().world_obj_list(1u, listed) && !listed.empty() &&
                             bridge().world_obj_remove(obj.obj_id) == SC_OK;

        // d) Creation sidecar subscribe + set + get + clean removal
        track_sidecar_sub(bridge().creation_sidecar_subscribe(
            [this](const ScCreationSidecarInfo*, const uint8_t*, uint32_t) {
                sidecar_events_++;
            }));
        const ScResourceKey probe_ck{0x11001u, 0x2B978C46u, 0x40626200u};
        const std::string meta_str = "hello_v11_traits";
        ScCreationSidecarInfo sc_info{};
        std::vector<uint8_t> meta_back;
        const bool sidecar_ok =
            bridge().creation_sidecar_set(probe_ck, blob_hash,
                                          reinterpret_cast<const uint8_t*>(meta_str.data()),
                                          static_cast<uint32_t>(meta_str.size())) == SC_OK &&
            bridge().creation_sidecar_get(probe_ck, sc_info, &meta_back) &&
            sc_info.blob_hash64 == blob_hash && meta_back.size() == meta_str.size() &&
            bridge().creation_sidecar_set(probe_ck, 0ull, nullptr, 0u) == SC_OK &&
            !bridge().creation_sidecar_get(probe_ck, sc_info, &meta_back);

        // e) 20 Hz puppet ext state set + read-back + clean zero reset
        ScSessionInfo si{};
        const uint32_t local_pid = (bridge().session_info(si) && si.in_session) ? si.local_peer_id : 0u;
        ScPuppetExtState pext{};
        const bool pext_ok = bridge().puppet_set_local_ext(0x01u, 1.5f, -0.5f, 2.0f) == SC_OK &&
                             bridge().puppet_get_peer_ext(local_pid, pext) && pext.valid == 1u &&
                             pext.custom_flags == 0x01u &&
                             bridge().puppet_set_local_ext(0u, 0.0f, 0.0f, 0.0f) == SC_OK;

        // f) D3D9 overlay depth query, scoped pose hook probe (unregisters immediately to preserve
        //    zero-overhead idle fast-path in puppets.cpp), and lightweight D3D reset hook
        const bool inside_overlay = bridge().d3d_inside_overlay();
        {
            sc::ScopedHook pose_probe = bridge().on<ScEvPuppetPose>([](ScEvPuppetPose&) -> ScHookResult {
                return SC_HOOK_CONTINUE;
            });
            (void)pose_probe;
        }
        track_hook<ScEvD3dReset>([this](ScEvD3dReset& ev) -> ScHookResult {
            if (ev.phase == 1u)
                d3d_resets_++;
            return SC_HOOK_CONTINUE;
        });

        if (SC_SDK_HAS(bridge().api(), log)) {
            bridge().api()->log(
                bridge().self(), SC_LOG_INFO,
                "hello_coop_mod v1.1 probe ok (blob=%d wfile=%d wobj=%d sidecar=%d pext=%d overlay=%d)",
                blob_ok ? 1 : 0, wfile_ok ? 1 : 0, wobj_ok ? 1 : 0, sidecar_ok ? 1 : 0,
                pext_ok ? 1 : 0, inside_overlay ? 1 : 0);
        }
    }

    sc::ScopedChannel* hello_ch_ = nullptr;
    bool ping_toast_ = true;
    int32_t banner_style_ = 0;
    int32_t bonus_dna_ = 0;
    uint32_t cur_stage_ = SC_STAGE_NONE;
    uint32_t stage_visits_ = 0u;
    uint32_t rpc_pings_ = 0u;
    uint32_t wobj_events_ = 0u;
    uint32_t sidecar_events_ = 0u;
    uint32_t d3d_resets_ = 0u;
};

} // namespace

SC_DEFINE_MOD_ENTRY(HelloCoopMod)
