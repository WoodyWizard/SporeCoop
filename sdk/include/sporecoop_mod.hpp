// SporeCoop Modding SDK - Header-Only C++17 Ergonomic Wrapper
//
// Builds directly on top of the strict C99/C11 ABI in sporecoop_mod_sdk.h.
// Works identically on 32-bit MSVC (Spore ModAPI SDK), 32-bit MinGW-Clang
// (i686-w64-mingw32, SporeCoop / Ribosome), and Linux host unit tests.
//
// Zero external dependencies; all heap allocations stay strictly inside the
// calling mod's own DLL heap and are released via ScDestroyFn callbacks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "sporecoop_mod_sdk.h"

namespace sc {

// =========================================================================
// 1. Compile-Time Event-Struct -> ScHookId Traits (all 65 hooks)
// =========================================================================

template <typename EventT>
struct EventTraits;

#define SC_DEFINE_EVENT_TRAIT(EventType, HookEnum) \
    template <>                                    \
    struct EventTraits<EventType> {                \
        static constexpr ScHookId id = HookEnum;   \
    }

// Lifecycle
SC_DEFINE_EVENT_TRAIT(ScEvSessionStart,        SC_HOOK_SESSION_START);
SC_DEFINE_EVENT_TRAIT(ScEvSessionEnd,          SC_HOOK_SESSION_END);
SC_DEFINE_EVENT_TRAIT(ScEvWorldEnter,          SC_HOOK_WORLD_ENTER);
SC_DEFINE_EVENT_TRAIT(ScEvWorldChange,         SC_HOOK_WORLD_CHANGE);
SC_DEFINE_EVENT_TRAIT(ScEvStageChange,         SC_HOOK_STAGE_CHANGE);
SC_DEFINE_EVENT_TRAIT(ScEvPlayerJoin,          SC_HOOK_PLAYER_JOIN);
SC_DEFINE_EVENT_TRAIT(ScEvPlayerLeave,         SC_HOOK_PLAYER_LEAVE);
SC_DEFINE_EVENT_TRAIT(ScEvTick,                SC_HOOK_TICK);
SC_DEFINE_EVENT_TRAIT(ScEvWorldTick,           SC_HOOK_WORLD_TICK);
SC_DEFINE_EVENT_TRAIT(ScEvOverlay,             SC_HOOK_OVERLAY);
SC_DEFINE_EVENT_TRAIT(ScEvSaveBefore,          SC_HOOK_SAVE_BEFORE);
SC_DEFINE_EVENT_TRAIT(ScEvSaveAfter,           SC_HOOK_SAVE_AFTER);

// Cell
SC_DEFINE_EVENT_TRAIT(ScEvCellStep,            SC_HOOK_CELL_STEP);
SC_DEFINE_EVENT_TRAIT(ScEvCellModelKey,        SC_HOOK_CELL_MODEL_KEY);
SC_DEFINE_EVENT_TRAIT(ScEvCellDamage,          SC_HOOK_CELL_DAMAGE);
SC_DEFINE_EVENT_TRAIT(ScEvCellPartUnlock,      SC_HOOK_CELL_PART_UNLOCK);

// Creature
SC_DEFINE_EVENT_TRAIT(ScEvCreatureDamage,      SC_HOOK_CREATURE_DAMAGE);
SC_DEFINE_EVENT_TRAIT(ScEvCreatureDnaGain,     SC_HOOK_CREATURE_DNA_GAIN);
SC_DEFINE_EVENT_TRAIT(ScEvCreatureAbilityUse,  SC_HOOK_CREATURE_ABILITY_USE);
SC_DEFINE_EVENT_TRAIT(ScEvCreatureSocialResult,SC_HOOK_CREATURE_SOCIAL_RESULT);
SC_DEFINE_EVENT_TRAIT(ScEvCreaturePartUnlock,  SC_HOOK_CREATURE_PART_UNLOCK);
SC_DEFINE_EVENT_TRAIT(ScEvCreatureKoRevive,    SC_HOOK_CREATURE_KO_REVIVE);
SC_DEFINE_EVENT_TRAIT(ScEvNpcLifecycle,        SC_HOOK_NPC_LIFECYCLE);

// Tribe
SC_DEFINE_EVENT_TRAIT(ScEvTribeCommand,        SC_HOOK_TRIBE_COMMAND);
SC_DEFINE_EVENT_TRAIT(ScEvTribeBuilding,       SC_HOOK_TRIBE_BUILDING);
SC_DEFINE_EVENT_TRAIT(ScEvTribeStance,         SC_HOOK_TRIBE_STANCE);
SC_DEFINE_EVENT_TRAIT(ScEvTribeFoodDelta,      SC_HOOK_TRIBE_FOOD_DELTA);
SC_DEFINE_EVENT_TRAIT(ScEvTribeGraduate,       SC_HOOK_TRIBE_GRADUATE);

// Civ
SC_DEFINE_EVENT_TRAIT(ScEvCivCityEvent,        SC_HOOK_CIV_CITY_EVENT);
SC_DEFINE_EVENT_TRAIT(ScEvCivSuperweapon,      SC_HOOK_CIV_SUPERWEAPON);
SC_DEFINE_EVENT_TRAIT(ScEvCivWalletDelta,      SC_HOOK_CIV_WALLET_DELTA);
SC_DEFINE_EVENT_TRAIT(ScEvCivDesign,           SC_HOOK_CIV_DESIGN);
SC_DEFINE_EVENT_TRAIT(ScEvCivVehicleSpawn,     SC_HOOK_CIV_VEHICLE_SPAWN);

// Space
SC_DEFINE_EVENT_TRAIT(ScEvSpaceStarEnter,      SC_HOOK_SPACE_STAR_ENTER);
SC_DEFINE_EVENT_TRAIT(ScEvSpaceToolUse,        SC_HOOK_SPACE_TOOL_USE);
SC_DEFINE_EVENT_TRAIT(ScEvSpaceTerraform,      SC_HOOK_SPACE_TERRAFORM);
SC_DEFINE_EVENT_TRAIT(ScEvSpaceColony,         SC_HOOK_SPACE_COLONY);
SC_DEFINE_EVENT_TRAIT(ScEvSpaceDiplomacy,      SC_HOOK_SPACE_DIPLOMACY);
SC_DEFINE_EVENT_TRAIT(ScEvSpaceTrade,          SC_HOOK_SPACE_TRADE);
SC_DEFINE_EVENT_TRAIT(ScEvSpaceBadge,          SC_HOOK_SPACE_BADGE);

// Galactic Adventures
SC_DEFINE_EVENT_TRAIT(ScEvAdvActChange,        SC_HOOK_ADV_ACT_CHANGE);
SC_DEFINE_EVENT_TRAIT(ScEvAdvState,            SC_HOOK_ADV_STATE);
SC_DEFINE_EVENT_TRAIT(ScEvAdvGoal,             SC_HOOK_ADV_GOAL);
SC_DEFINE_EVENT_TRAIT(ScEvAdvCheckpoint,       SC_HOOK_ADV_CHECKPOINT);
SC_DEFINE_EVENT_TRAIT(ScEvAdvReward,           SC_HOOK_ADV_REWARD);
SC_DEFINE_EVENT_TRAIT(ScEvAdvEditorOp,         SC_HOOK_ADV_EDITOR_OP);

// Editors, Creations & Parts
SC_DEFINE_EVENT_TRAIT(ScEvEditorEnter,         SC_HOOK_EDITOR_ENTER);
SC_DEFINE_EVENT_TRAIT(ScEvEditorExit,          SC_HOOK_EDITOR_EXIT);
SC_DEFINE_EVENT_TRAIT(ScEvCreationBake,        SC_HOOK_CREATION_BAKE);
SC_DEFINE_EVENT_TRAIT(ScEvCreationSerialize,   SC_HOOK_CREATION_SERIALIZE);
SC_DEFINE_EVENT_TRAIT(ScEvPartSubstitute,      SC_HOOK_PART_SUBSTITUTE);
SC_DEFINE_EVENT_TRAIT(ScEvValidationPolicy,    SC_HOOK_VALIDATION_POLICY);

// Combat, Economy, Diplomacy, Social & System
SC_DEFINE_EVENT_TRAIT(ScEvDamageGeneric,       SC_HOOK_DAMAGE_GENERIC);
SC_DEFINE_EVENT_TRAIT(ScEvResourceRegister,    SC_HOOK_RESOURCE_REGISTER);
SC_DEFINE_EVENT_TRAIT(ScEvTransaction,         SC_HOOK_TRANSACTION);
SC_DEFINE_EVENT_TRAIT(ScEvDiplomacyDelta,      SC_HOOK_DIPLOMACY_DELTA);
SC_DEFINE_EVENT_TRAIT(ScEvStageVote,           SC_HOOK_STAGE_VOTE);
SC_DEFINE_EVENT_TRAIT(ScEvCheatCommand,        SC_HOOK_CHEAT_COMMAND);
SC_DEFINE_EVENT_TRAIT(ScEvChatMessage,         SC_HOOK_CHAT_MESSAGE);
SC_DEFINE_EVENT_TRAIT(ScEvSaveStripObj,        SC_HOOK_SAVE_STRIP_OBJ);
SC_DEFINE_EVENT_TRAIT(ScEvSaveStripKey,        SC_HOOK_SAVE_STRIP_KEY);

// SDK v1.1 Total-Conversion Hooks
SC_DEFINE_EVENT_TRAIT(ScEvCreatureAction,      SC_HOOK_CREATURE_ACTION);
SC_DEFINE_EVENT_TRAIT(ScEvPlayAnimation,       SC_HOOK_PLAY_ANIMATION);
SC_DEFINE_EVENT_TRAIT(ScEvPuppetPose,          SC_HOOK_PUPPET_POSE);
SC_DEFINE_EVENT_TRAIT(ScEvD3dReset,            SC_HOOK_D3D_RESET);

#undef SC_DEFINE_EVENT_TRAIT

namespace detail {

template <typename Fn>
void SC_CDECL delete_box(void* p)
{
    delete static_cast<Fn*>(p);
}

template <typename EventT, typename Fn>
ScHookResult SC_CDECL invoke_typed_hook(void* user, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!user || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto& fn = *static_cast<Fn*>(user);
    auto& ev = *static_cast<EventT*>(raw_ev);
    if constexpr (std::is_same_v<std::invoke_result_t<Fn&, EventT&>, void>) {
        fn(ev);
        return SC_HOOK_CONTINUE;
    } else {
        return fn(ev);
    }
}

template <typename Fn>
void SC_CDECL invoke_task(void* user)
{
    if (user)
        (*static_cast<Fn*>(user))();
}

template <typename Fn>
void SC_CDECL invoke_net_recv(void* user, uint32_t from_peer, ScChannelId ch, uint16_t opcode,
                              const uint8_t* data, uint32_t len, uint32_t flags)
{
    if (user)
        (*static_cast<Fn*>(user))(from_peer, ch, opcode, data, len, flags);
}

template <typename Fn>
void SC_CDECL invoke_opt_change(void* user, const char* key, int32_t new_val)
{
    if (user)
        (*static_cast<Fn*>(user))(key ? std::string_view(key) : std::string_view{}, new_val);
}

template <typename Fn>
void SC_CDECL invoke_hotkey(void* user, const char* action_id)
{
    if (user)
        (*static_cast<Fn*>(user))(action_id ? std::string_view(action_id) : std::string_view{});
}

template <typename Fn>
void SC_CDECL invoke_sync_kv(void* user, const char* key, const uint8_t* data, uint32_t len, uint32_t seq)
{
    if (user)
        (*static_cast<Fn*>(user))(key ? std::string_view(key) : std::string_view{}, data, len, seq);
}

template <typename Fn>
void SC_CDECL invoke_ext_state(void* user, uint32_t net_id, const char* key, const uint8_t* data, uint32_t len)
{
    if (user)
        (*static_cast<Fn*>(user))(net_id, key ? std::string_view(key) : std::string_view{}, data, len);
}

template <typename Fn>
void SC_CDECL invoke_blob_cb(void* user, uint64_t blob_hash64, int32_t status, uint32_t received_bytes,
                             uint32_t total_bytes, const uint8_t* data)
{
    if (user)
        (*static_cast<Fn*>(user))(blob_hash64, status, received_bytes, total_bytes, data);
}

template <typename Fn>
void SC_CDECL invoke_world_obj_cb(void* user, uint32_t event_kind, const ScWorldObjectState* state,
                                  const uint8_t* custom_data, uint32_t custom_len)
{
    if (user)
        (*static_cast<Fn*>(user))(event_kind, state, custom_data, custom_len);
}

template <typename Fn>
void SC_CDECL invoke_sidecar_cb(void* user, const ScCreationSidecarInfo* info,
                                const uint8_t* meta_bytes, uint32_t meta_len)
{
    if (user)
        (*static_cast<Fn*>(user))(info, meta_bytes, meta_len);
}

} // namespace detail

// =========================================================================
// 2. RAII Scoped Handles
// =========================================================================

class ScopedHook {
public:
    ScopedHook() = default;
    ScopedHook(const ScModApi* api, ScHookHandle handle) noexcept : api_(api), handle_(handle) {}

    ScopedHook(const ScopedHook&) = delete;
    ScopedHook& operator=(const ScopedHook&) = delete;

    ScopedHook(ScopedHook&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          handle_(std::exchange(other.handle_, SC_HOOK_HANDLE_INVALID)) {}

    ScopedHook& operator=(ScopedHook&& other) noexcept
    {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            handle_ = std::exchange(other.handle_, SC_HOOK_HANDLE_INVALID);
        }
        return *this;
    }

    ~ScopedHook() { reset(); }

    void reset() noexcept
    {
        if (handle_ != SC_HOOK_HANDLE_INVALID && SC_SDK_HAS(api_, hook_remove))
            api_->hook_remove(handle_);
        api_ = nullptr;
        handle_ = SC_HOOK_HANDLE_INVALID;
    }

    ScHookHandle release() noexcept
    {
        api_ = nullptr;
        return std::exchange(handle_, SC_HOOK_HANDLE_INVALID);
    }

    bool valid() const noexcept { return handle_ != SC_HOOK_HANDLE_INVALID; }
    explicit operator bool() const noexcept { return valid(); }
    ScHookHandle handle() const noexcept { return handle_; }

private:
    const ScModApi* api_ = nullptr;
    ScHookHandle    handle_ = SC_HOOK_HANDLE_INVALID;
};

class ScopedChannel {
public:
    ScopedChannel() = default;
    ScopedChannel(const ScModApi* api, ScModHandle mod, ScChannelId id) noexcept
        : api_(api), mod_(mod), id_(id) {}

    ScopedChannel(const ScopedChannel&) = delete;
    ScopedChannel& operator=(const ScopedChannel&) = delete;

    ScopedChannel(ScopedChannel&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          mod_(std::exchange(other.mod_, SC_MOD_HANDLE_INVALID)),
          id_(std::exchange(other.id_, SC_CHANNEL_ID_INVALID)) {}

    ScopedChannel& operator=(ScopedChannel&& other) noexcept
    {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            mod_ = std::exchange(other.mod_, SC_MOD_HANDLE_INVALID);
            id_ = std::exchange(other.id_, SC_CHANNEL_ID_INVALID);
        }
        return *this;
    }

    ~ScopedChannel() { reset(); }

    void reset() noexcept
    {
        if (id_ != SC_CHANNEL_ID_INVALID && SC_SDK_HAS(api_, net_unregister_channel))
            api_->net_unregister_channel(mod_, id_);
        api_ = nullptr;
        mod_ = SC_MOD_HANDLE_INVALID;
        id_ = SC_CHANNEL_ID_INVALID;
    }

    ScChannelId release() noexcept
    {
        api_ = nullptr;
        mod_ = SC_MOD_HANDLE_INVALID;
        return std::exchange(id_, SC_CHANNEL_ID_INVALID);
    }

    bool valid() const noexcept { return id_ != SC_CHANNEL_ID_INVALID; }
    explicit operator bool() const noexcept { return valid(); }
    ScChannelId id() const noexcept { return id_; }

    // Handler signature: void(uint32_t from_peer, ScChannelId ch, uint16_t opcode, const uint8_t* data, uint32_t len, uint32_t flags)
    template <typename Callable>
    int32_t set_handler(Callable&& fn)
    {
        if (!valid() || !SC_SDK_HAS(api_, net_set_handler))
            return SC_ERR_UNSUPPORTED;
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        int32_t rc = api_->net_set_handler(mod_, id_, &detail::invoke_net_recv<Fn>, box, &detail::delete_box<Fn>);
        if (rc != SC_OK)
            delete box;
        return rc;
    }

    int32_t clear_handler()
    {
        if (!valid() || !SC_SDK_HAS(api_, net_set_handler))
            return SC_ERR_UNSUPPORTED;
        return api_->net_set_handler(mod_, id_, nullptr, nullptr, nullptr);
    }

    int32_t send_to_peer(uint32_t peer_id, uint16_t opcode, const void* data, uint32_t len,
                         uint32_t flags = SC_NET_SEND_RELIABLE) const
    {
        if (!valid() || !SC_SDK_HAS(api_, net_send_to_peer))
            return SC_ERR_UNSUPPORTED;
        return api_->net_send_to_peer(mod_, id_, peer_id, opcode, data, len, flags);
    }

    int32_t send_to_host(uint16_t opcode, const void* data, uint32_t len,
                         uint32_t flags = SC_NET_SEND_RELIABLE) const
    {
        if (!valid() || !SC_SDK_HAS(api_, net_send_to_host))
            return SC_ERR_UNSUPPORTED;
        return api_->net_send_to_host(mod_, id_, opcode, data, len, flags);
    }

    int32_t broadcast(uint16_t opcode, const void* data, uint32_t len,
                      uint32_t flags = SC_NET_SEND_RELIABLE) const
    {
        if (!valid() || !SC_SDK_HAS(api_, net_broadcast))
            return SC_ERR_UNSUPPORTED;
        return api_->net_broadcast(mod_, id_, opcode, data, len, flags);
    }

    template <typename PodT, std::enable_if_t<std::is_trivially_copyable_v<PodT>, int> = 0>
    int32_t broadcast_pod(uint16_t opcode, const PodT& value, uint32_t flags = SC_NET_SEND_RELIABLE) const
    {
        return broadcast(opcode, &value, static_cast<uint32_t>(sizeof(PodT)), flags);
    }

    template <typename PodT, std::enable_if_t<std::is_trivially_copyable_v<PodT>, int> = 0>
    int32_t send_pod_to_host(uint16_t opcode, const PodT& value, uint32_t flags = SC_NET_SEND_RELIABLE) const
    {
        return send_to_host(opcode, &value, static_cast<uint32_t>(sizeof(PodT)), flags);
    }

    template <typename PodT, std::enable_if_t<std::is_trivially_copyable_v<PodT>, int> = 0>
    int32_t send_pod_to_peer(uint32_t peer_id, uint16_t opcode, const PodT& value,
                             uint32_t flags = SC_NET_SEND_RELIABLE) const
    {
        return send_to_peer(peer_id, opcode, &value, static_cast<uint32_t>(sizeof(PodT)), flags);
    }

private:
    const ScModApi* api_ = nullptr;
    ScModHandle     mod_ = SC_MOD_HANDLE_INVALID;
    ScChannelId     id_ = SC_CHANNEL_ID_INVALID;
};

class ScopedHotkey {
public:
    ScopedHotkey() = default;
    ScopedHotkey(const ScModApi* api, ScHotkeyHandle handle) noexcept : api_(api), handle_(handle) {}

    ScopedHotkey(const ScopedHotkey&) = delete;
    ScopedHotkey& operator=(const ScopedHotkey&) = delete;

    ScopedHotkey(ScopedHotkey&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          handle_(std::exchange(other.handle_, SC_HOTKEY_HANDLE_INVALID)) {}

    ScopedHotkey& operator=(ScopedHotkey&& other) noexcept
    {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            handle_ = std::exchange(other.handle_, SC_HOTKEY_HANDLE_INVALID);
        }
        return *this;
    }

    ~ScopedHotkey() { reset(); }

    void reset() noexcept
    {
        if (handle_ != SC_HOTKEY_HANDLE_INVALID && SC_SDK_HAS(api_, input_unregister_hotkey))
            api_->input_unregister_hotkey(handle_);
        api_ = nullptr;
        handle_ = SC_HOTKEY_HANDLE_INVALID;
    }

    bool valid() const noexcept { return handle_ != SC_HOTKEY_HANDLE_INVALID; }
    explicit operator bool() const noexcept { return valid(); }
    ScHotkeyHandle handle() const noexcept { return handle_; }

private:
    const ScModApi* api_ = nullptr;
    ScHotkeyHandle  handle_ = SC_HOTKEY_HANDLE_INVALID;
};

class ScopedSub {
public:
    enum class Kind : uint8_t { None = 0, SyncKv = 1, ExtState = 2 };

    ScopedSub() = default;
    ScopedSub(const ScModApi* api, ScSubHandle handle, Kind kind) noexcept
        : api_(api), handle_(handle), kind_(kind) {}

    ScopedSub(const ScopedSub&) = delete;
    ScopedSub& operator=(const ScopedSub&) = delete;

    ScopedSub(ScopedSub&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          handle_(std::exchange(other.handle_, SC_SUB_HANDLE_INVALID)),
          kind_(std::exchange(other.kind_, Kind::None)) {}

    ScopedSub& operator=(ScopedSub&& other) noexcept
    {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            handle_ = std::exchange(other.handle_, SC_SUB_HANDLE_INVALID);
            kind_ = std::exchange(other.kind_, Kind::None);
        }
        return *this;
    }

    ~ScopedSub() { reset(); }

    void reset() noexcept
    {
        if (handle_ != SC_SUB_HANDLE_INVALID && api_) {
            if (kind_ == Kind::SyncKv && SC_SDK_HAS(api_, sync_kv_unsubscribe))
                api_->sync_kv_unsubscribe(handle_);
            else if (kind_ == Kind::ExtState && SC_SDK_HAS(api_, entity_unsubscribe_ext_state))
                api_->entity_unsubscribe_ext_state(handle_);
        }
        api_ = nullptr;
        handle_ = SC_SUB_HANDLE_INVALID;
        kind_ = Kind::None;
    }

    bool valid() const noexcept { return handle_ != SC_SUB_HANDLE_INVALID; }
    explicit operator bool() const noexcept { return valid(); }
    ScSubHandle handle() const noexcept { return handle_; }

private:
    const ScModApi* api_ = nullptr;
    ScSubHandle     handle_ = SC_SUB_HANDLE_INVALID;
    Kind            kind_ = Kind::None;
};

class ScopedWorldObjSub {
public:
    ScopedWorldObjSub() = default;
    ScopedWorldObjSub(const ScModApi* api, ScModHandle mod, uint64_t handle) noexcept
        : api_(api), mod_(mod), handle_(handle) {}

    ScopedWorldObjSub(const ScopedWorldObjSub&) = delete;
    ScopedWorldObjSub& operator=(const ScopedWorldObjSub&) = delete;

    ScopedWorldObjSub(ScopedWorldObjSub&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          mod_(std::exchange(other.mod_, SC_MOD_HANDLE_INVALID)),
          handle_(std::exchange(other.handle_, SC_WOBJ_SUB_INVALID)) {}

    ScopedWorldObjSub& operator=(ScopedWorldObjSub&& other) noexcept
    {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            mod_ = std::exchange(other.mod_, SC_MOD_HANDLE_INVALID);
            handle_ = std::exchange(other.handle_, SC_WOBJ_SUB_INVALID);
        }
        return *this;
    }

    ~ScopedWorldObjSub() { reset(); }

    void reset() noexcept
    {
        if (handle_ != SC_WOBJ_SUB_INVALID && SC_SDK_HAS(api_, world_obj_unsubscribe))
            api_->world_obj_unsubscribe(mod_, handle_);
        api_ = nullptr;
        mod_ = SC_MOD_HANDLE_INVALID;
        handle_ = SC_WOBJ_SUB_INVALID;
    }

    uint64_t release() noexcept
    {
        api_ = nullptr;
        mod_ = SC_MOD_HANDLE_INVALID;
        return std::exchange(handle_, SC_WOBJ_SUB_INVALID);
    }

    bool valid() const noexcept { return handle_ != SC_WOBJ_SUB_INVALID; }
    explicit operator bool() const noexcept { return valid(); }
    uint64_t handle() const noexcept { return handle_; }

private:
    const ScModApi* api_ = nullptr;
    ScModHandle     mod_ = SC_MOD_HANDLE_INVALID;
    uint64_t        handle_ = SC_WOBJ_SUB_INVALID;
};

class ScopedSidecarSub {
public:
    ScopedSidecarSub() = default;
    ScopedSidecarSub(const ScModApi* api, ScModHandle mod, uint64_t handle) noexcept
        : api_(api), mod_(mod), handle_(handle) {}

    ScopedSidecarSub(const ScopedSidecarSub&) = delete;
    ScopedSidecarSub& operator=(const ScopedSidecarSub&) = delete;

    ScopedSidecarSub(ScopedSidecarSub&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          mod_(std::exchange(other.mod_, SC_MOD_HANDLE_INVALID)),
          handle_(std::exchange(other.handle_, SC_SIDECAR_SUB_INVALID)) {}

    ScopedSidecarSub& operator=(ScopedSidecarSub&& other) noexcept
    {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            mod_ = std::exchange(other.mod_, SC_MOD_HANDLE_INVALID);
            handle_ = std::exchange(other.handle_, SC_SIDECAR_SUB_INVALID);
        }
        return *this;
    }

    ~ScopedSidecarSub() { reset(); }

    void reset() noexcept
    {
        if (handle_ != SC_SIDECAR_SUB_INVALID && SC_SDK_HAS(api_, creation_sidecar_unsubscribe))
            api_->creation_sidecar_unsubscribe(mod_, handle_);
        api_ = nullptr;
        mod_ = SC_MOD_HANDLE_INVALID;
        handle_ = SC_SIDECAR_SUB_INVALID;
    }

    uint64_t release() noexcept
    {
        api_ = nullptr;
        mod_ = SC_MOD_HANDLE_INVALID;
        return std::exchange(handle_, SC_SIDECAR_SUB_INVALID);
    }

    bool valid() const noexcept { return handle_ != SC_SIDECAR_SUB_INVALID; }
    explicit operator bool() const noexcept { return valid(); }
    uint64_t handle() const noexcept { return handle_; }

private:
    const ScModApi* api_ = nullptr;
    ScModHandle     mod_ = SC_MOD_HANDLE_INVALID;
    uint64_t        handle_ = SC_SIDECAR_SUB_INVALID;
};

// =========================================================================
// 3. Bridge Wrapper (Native SDK DLLs + External MSVC ModAPI Shims)
// =========================================================================

class Bridge {
public:
    Bridge() = default;
    Bridge(const ScModApi* api, ScModHandle self, bool owns_registration = false) noexcept
        : api_(api), self_(self), owns_registration_(owns_registration) {}

    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    Bridge(Bridge&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)),
          self_(std::exchange(other.self_, SC_MOD_HANDLE_INVALID)),
          owns_registration_(std::exchange(other.owns_registration_, false)) {}

    Bridge& operator=(Bridge&& other) noexcept
    {
        if (this != &other) {
            unregister();
            api_ = std::exchange(other.api_, nullptr);
            self_ = std::exchange(other.self_, SC_MOD_HANDLE_INVALID);
            owns_registration_ = std::exchange(other.owns_registration_, false);
        }
        return *this;
    }

    ~Bridge() { unregister(); }

    // Connect from an external MSVC ModAPI or Ribosome DLL (returns invalid Bridge in solo).
    static Bridge try_connect(uint32_t min_abi_version = SC_MOD_ABI_VERSION) noexcept
    {
        const ScModApi* api = sporecoop_try_connect(min_abi_version);
        return Bridge(api, SC_MOD_HANDLE_INVALID, false);
    }

    bool connected() const noexcept { return api_ != nullptr; }
    bool registered() const noexcept { return api_ != nullptr && self_ != SC_MOD_HANDLE_INVALID; }
    explicit operator bool() const noexcept { return connected(); }

    const ScModApi* api() const noexcept { return api_; }
    ScModHandle self() const noexcept { return self_; }

    int32_t register_mod(const ScModInfo& info, const ScModDescriptor* desc = nullptr)
    {
        if (!SC_SDK_HAS(api_, register_mod))
            return SC_ERR_UNSUPPORTED;
        if (self_ != SC_MOD_HANDLE_INVALID)
            return SC_ERR_ALREADY_EXISTS;
        ScModHandle handle = SC_MOD_HANDLE_INVALID;
        int32_t rc = api_->register_mod(&info, desc, &handle);
        if (rc == SC_OK) {
            self_ = handle;
            owns_registration_ = true;
        }
        return rc;
    }

    void unregister() noexcept
    {
        if (owns_registration_ && self_ != SC_MOD_HANDLE_INVALID && SC_SDK_HAS(api_, unregister_mod))
            api_->unregister_mod(self_);
        self_ = SC_MOD_HANDLE_INVALID;
        owns_registration_ = false;
    }

    // ---- Session & Authority ----

    bool is_host() const noexcept { return SC_SDK_HAS(api_, is_host) && api_->is_host() != 0; }
    bool is_solo() const noexcept { return !SC_SDK_HAS(api_, is_solo) || api_->is_solo() != 0; }
    bool is_rivals() const noexcept { return SC_SDK_HAS(api_, is_rivals_mode) && api_->is_rivals_mode() != 0; }
    bool is_authoritative() const noexcept { return is_solo() || is_host(); }

    ScStageId stage() const noexcept
    {
        if (!SC_SDK_HAS(api_, current_stage))
            return SC_STAGE_NONE;
        return static_cast<ScStageId>(api_->current_stage());
    }

    bool session_info(ScSessionInfo& out) const noexcept
    {
        std::memset(&out, 0, sizeof(out));
        out.struct_size = static_cast<uint32_t>(sizeof(out));
        return SC_SDK_HAS(api_, get_session_info) && api_->get_session_info(&out) == SC_OK;
    }

    std::string local_player_key() const
    {
        if (!SC_SDK_HAS(api_, get_local_player_key))
            return {};
        char stack_buf[64] = {};
        int32_t n = api_->get_local_player_key(stack_buf, static_cast<uint32_t>(sizeof(stack_buf)));
        if (n <= 0)
            return {};
        if (static_cast<uint32_t>(n) < sizeof(stack_buf))
            return std::string(stack_buf, static_cast<size_t>(n));
        std::string out(static_cast<size_t>(n) + 1u, '\0');
        int32_t n2 = api_->get_local_player_key(out.data(), static_cast<uint32_t>(out.size()));
        if (n2 <= 0)
            return {};
        out.resize(static_cast<size_t>(n2));
        return out;
    }

    // ---- Type-Safe Hooks ----

    template <typename EventT, typename Callable>
    ScopedHook on(Callable&& fn, int32_t priority = 0) const
    {
        if (!SC_SDK_HAS(api_, hook_add))
            return {};
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        ScHookHandle h = api_->hook_add(
            self_,
            EventTraits<EventT>::id,
            priority,
            &detail::invoke_typed_hook<EventT, Fn>,
            box,
            &detail::delete_box<Fn>);
        if (h == SC_HOOK_HANDLE_INVALID) {
            delete box;
            return {};
        }
        return ScopedHook(api_, h);
    }

    // ---- Networking & Sync KV ----

    ScopedChannel open_channel(const char* name, uint32_t flags = SC_NET_CH_RELIABLE) const
    {
        if (!SC_SDK_HAS(api_, net_register_channel) || !name)
            return {};
        ScChannelId id = SC_CHANNEL_ID_INVALID;
        if (api_->net_register_channel(self_, name, flags, &id) != SC_OK)
            return {};
        return ScopedChannel(api_, self_, id);
    }

    int32_t sync_kv_set(const char* key, const void* data, uint32_t len) const
    {
        if (!SC_SDK_HAS(api_, sync_kv_set))
            return SC_ERR_UNSUPPORTED;
        return api_->sync_kv_set(self_, key, data, len);
    }

    bool sync_kv_get_bytes(const char* key, std::vector<uint8_t>& out) const
    {
        out.clear();
        if (!SC_SDK_HAS(api_, sync_kv_get))
            return false;
        uint32_t needed = 0;
        uint8_t probe[256];
        int32_t rc = api_->sync_kv_get(self_, key, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            out.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0) {
            out.resize(needed);
            uint32_t got = 0;
            if (api_->sync_kv_get(self_, key, out.data(), needed, &got) == SC_OK) {
                out.resize(got);
                return true;
            }
            out.clear();
        }
        return false;
    }

    template <typename Callable>
    ScopedSub subscribe_sync_kv(const char* key_prefix, Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, sync_kv_subscribe))
            return {};
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        ScSubHandle sub = SC_SUB_HANDLE_INVALID;
        int32_t rc = api_->sync_kv_subscribe(
            self_, key_prefix, &detail::invoke_sync_kv<Fn>, box, &detail::delete_box<Fn>, &sub);
        if (rc != SC_OK) {
            delete box;
            return {};
        }
        return ScopedSub(api_, sub, ScopedSub::Kind::SyncKv);
    }

    // ---- Entity Ext-State & Limit Guards ----

    bool entity_get_ext_state_bytes(uint32_t net_id, const char* key, std::vector<uint8_t>& out) const
    {
        out.clear();
        if (!SC_SDK_HAS(api_, entity_get_ext_state))
            return false;
        uint32_t needed = 0;
        uint8_t probe[256];
        int32_t rc = api_->entity_get_ext_state(
            self_, net_id, key, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            out.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0) {
            out.resize(needed);
            uint32_t got = 0;
            if (api_->entity_get_ext_state(self_, net_id, key, out.data(), needed, &got) == SC_OK) {
                out.resize(got);
                return true;
            }
            out.clear();
        }
        return false;
    }

    template <typename Callable>
    ScopedSub subscribe_ext_state(const char* key_prefix, Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, entity_subscribe_ext_state))
            return {};
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        ScSubHandle sub = SC_SUB_HANDLE_INVALID;
        int32_t rc = api_->entity_subscribe_ext_state(
            self_, key_prefix, &detail::invoke_ext_state<Fn>, box, &detail::delete_box<Fn>, &sub);
        if (rc != SC_OK) {
            delete box;
            return {};
        }
        return ScopedSub(api_, sub, ScopedSub::Kind::ExtState);
    }

    uint32_t request_limit(ScLimitKind kind, uint32_t requested_cap) const noexcept
    {
        if (!SC_SDK_HAS(api_, limit_guard_request))
            return 0u;
        uint32_t eff = 0u;
        if (api_->limit_guard_request(self_, kind, requested_cap, &eff) != SC_OK)
            return 0u;
        return eff;
    }

    // ---- Persistence & Config ----

    int32_t store_put_world(const char* key, const void* data, uint32_t len) const
    {
        if (!SC_SDK_HAS(api_, store_put_world))
            return SC_ERR_UNSUPPORTED;
        return api_->store_put_world(self_, key, data, len);
    }

    bool store_get_world_bytes(const char* key, std::vector<uint8_t>& out) const
    {
        out.clear();
        if (!SC_SDK_HAS(api_, store_get_world))
            return false;
        uint32_t needed = 0;
        uint8_t probe[256];
        int32_t rc = api_->store_get_world(self_, key, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            out.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0) {
            out.resize(needed);
            uint32_t got = 0;
            if (api_->store_get_world(self_, key, out.data(), needed, &got) == SC_OK) {
                out.resize(got);
                return true;
            }
            out.clear();
        }
        return false;
    }

    bool store_get_player_bytes(const char* player_key, const char* key, std::vector<uint8_t>& out) const
    {
        out.clear();
        if (!SC_SDK_HAS(api_, store_get_player))
            return false;
        uint32_t needed = 0;
        uint8_t probe[256];
        int32_t rc = api_->store_get_player(
            self_, player_key, key, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            out.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0) {
            out.resize(needed);
            uint32_t got = 0;
            if (api_->store_get_player(self_, player_key, key, out.data(), needed, &got) == SC_OK) {
                out.resize(got);
                return true;
            }
            out.clear();
        }
        return false;
    }

    std::string config_str(const char* section, const char* key, const char* def_val = "") const
    {
        if (!SC_SDK_HAS(api_, config_get_str))
            return def_val ? std::string(def_val) : std::string{};
        char stack_buf[128] = {};
        int32_t n = api_->config_get_str(
            self_, section, key, def_val, stack_buf, static_cast<uint32_t>(sizeof(stack_buf)));
        if (n < 0)
            return def_val ? std::string(def_val) : std::string{};
        if (static_cast<uint32_t>(n) < sizeof(stack_buf))
            return std::string(stack_buf, static_cast<size_t>(n));
        std::string out(static_cast<size_t>(n) + 1u, '\0');
        int32_t n2 = api_->config_get_str(
            self_, section, key, def_val, out.data(), static_cast<uint32_t>(out.size()));
        if (n2 < 0)
            return def_val ? std::string(def_val) : std::string{};
        out.resize(static_cast<size_t>(n2));
        return out;
    }

    // ---- UI, Hotkeys, i18n & Threading ----

    int32_t notify(ScNotifyKind kind, const char* utf8_text) const
    {
        if (!SC_SDK_HAS(api_, ui_notify))
            return SC_ERR_UNSUPPORTED;
        return api_->ui_notify(self_, static_cast<uint32_t>(kind), utf8_text);
    }

    template <typename Callable>
    ScopedHotkey register_hotkey(const char* action_id, uint32_t vk_code, uint32_t mod_mask, Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, input_register_hotkey))
            return {};
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        ScHotkeyHandle h = SC_HOTKEY_HANDLE_INVALID;
        int32_t rc = api_->input_register_hotkey(
            self_, action_id, vk_code, mod_mask, &detail::invoke_hotkey<Fn>, box, &detail::delete_box<Fn>, &h);
        if (rc != SC_OK) {
            delete box;
            return {};
        }
        return ScopedHotkey(api_, h);
    }

    std::string_view tr(const char* key, const char* fallback_en) const noexcept
    {
        if (!SC_SDK_HAS(api_, i18n_tr))
            return fallback_en ? std::string_view(fallback_en) : std::string_view{};
        const char* s = api_->i18n_tr(self_, key, fallback_en);
        return s ? std::string_view(s) : std::string_view{};
    }

    template <typename Callable>
    bool post_outside_frame(Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, run_outside_frame))
            return false;
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        int32_t rc = api_->run_outside_frame(self_, &detail::invoke_task<Fn>, &detail::delete_box<Fn>, box);
        if (rc != SC_OK) {
            delete box;
            return false;
        }
        return true;
    }

    template <typename Callable>
    bool post_on_main(Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, run_on_main))
            return false;
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        int32_t rc = api_->run_on_main(self_, &detail::invoke_task<Fn>, &detail::delete_box<Fn>, box);
        if (rc != SC_OK) {
            delete box;
            return false;
        }
        return true;
    }

    int32_t register_part_fallback(const ScPartFallbackHint& hint) const
    {
        if (!SC_SDK_HAS(api_, part_register_fallback_hint))
            return SC_ERR_UNSUPPORTED;
        return api_->part_register_fallback_hint(self_, &hint);
    }

    // ---- SDK v1.1: Content-Addressed Blobs & Per-World Binary Files ----

    int32_t blob_publish(const uint8_t* bytes, uint32_t len, uint32_t flags, uint64_t* out_hash64) const
    {
        if (!SC_SDK_HAS(api_, blob_publish))
            return SC_ERR_UNSUPPORTED;
        return api_->blob_publish(self_, bytes, len, flags, out_hash64);
    }

    int32_t blob_publish(const std::vector<uint8_t>& bytes, uint64_t& out_hash64, uint32_t flags = 0u) const
    {
        return blob_publish(bytes.empty() ? nullptr : bytes.data(),
                            static_cast<uint32_t>(bytes.size()), flags, &out_hash64);
    }

    // Callback signature: void(uint64_t blob_hash64, int32_t status, uint32_t received_bytes,
    //                          uint32_t total_bytes, const uint8_t* data)
    template <typename Callable>
    int32_t blob_request(uint32_t peer_id, uint64_t blob_hash64, Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, blob_request))
            return SC_ERR_UNSUPPORTED;
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        int32_t rc = api_->blob_request(
            self_, peer_id, blob_hash64, &detail::invoke_blob_cb<Fn>, box, &detail::delete_box<Fn>);
        if (rc != SC_OK)
            delete box;
        return rc;
    }

    bool blob_has(uint64_t blob_hash64) const noexcept
    {
        return SC_SDK_HAS(api_, blob_has) && api_->blob_has(self_, blob_hash64) != 0u;
    }

    int32_t blob_read(uint64_t blob_hash64, uint8_t* out_buf, uint32_t cap, uint32_t* out_len) const
    {
        if (!SC_SDK_HAS(api_, blob_read))
            return SC_ERR_UNSUPPORTED;
        return api_->blob_read(self_, blob_hash64, out_buf, cap, out_len);
    }

    bool blob_read(uint64_t blob_hash64, std::vector<uint8_t>& out) const
    {
        out.clear();
        if (!SC_SDK_HAS(api_, blob_read))
            return false;
        uint32_t needed = 0u;
        uint8_t probe[256];
        int32_t rc = api_->blob_read(self_, blob_hash64, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            out.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0u) {
            out.resize(needed);
            uint32_t got = 0u;
            if (api_->blob_read(self_, blob_hash64, out.data(), needed, &got) == SC_OK) {
                out.resize(got);
                return true;
            }
            out.clear();
        }
        return false;
    }

    int32_t world_file_put(const char* key, const uint8_t* bytes, uint32_t len) const
    {
        if (!SC_SDK_HAS(api_, world_file_put))
            return SC_ERR_UNSUPPORTED;
        return api_->world_file_put(self_, key, bytes, len);
    }

    int32_t world_file_put(const char* key, const std::vector<uint8_t>& bytes) const
    {
        return world_file_put(key, bytes.empty() ? nullptr : bytes.data(), static_cast<uint32_t>(bytes.size()));
    }

    int32_t world_file_get(const char* key, uint8_t* out_buf, uint32_t cap, uint32_t* out_len) const
    {
        if (!SC_SDK_HAS(api_, world_file_get))
            return SC_ERR_UNSUPPORTED;
        return api_->world_file_get(self_, key, out_buf, cap, out_len);
    }

    bool world_file_get(const char* key, std::vector<uint8_t>& out) const
    {
        out.clear();
        if (!SC_SDK_HAS(api_, world_file_get))
            return false;
        uint32_t needed = 0u;
        uint8_t probe[256];
        int32_t rc = api_->world_file_get(self_, key, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            out.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0u) {
            out.resize(needed);
            uint32_t got = 0u;
            if (api_->world_file_get(self_, key, out.data(), needed, &got) == SC_OK) {
                out.resize(got);
                return true;
            }
            out.clear();
        }
        return false;
    }

    int32_t world_file_delete(const char* key) const
    {
        if (!SC_SDK_HAS(api_, world_file_delete))
            return SC_ERR_UNSUPPORTED;
        return api_->world_file_delete(self_, key);
    }

    // ---- SDK v1.1: Puppet Extended State (20 Hz Pose Stream) ----

    int32_t puppet_set_local_ext(uint32_t custom_flags, float f0 = 0.0f, float f1 = 0.0f, float f2 = 0.0f) const
    {
        if (!SC_SDK_HAS(api_, puppet_set_local_ext))
            return SC_ERR_UNSUPPORTED;
        return api_->puppet_set_local_ext(self_, custom_flags, f0, f1, f2);
    }

    bool puppet_get_peer_ext(uint32_t peer_id, ScPuppetExtState& out_ext) const noexcept
    {
        std::memset(&out_ext, 0, sizeof(out_ext));
        out_ext.struct_size = static_cast<uint32_t>(sizeof(out_ext));
        return SC_SDK_HAS(api_, puppet_get_peer_ext) && api_->puppet_get_peer_ext(self_, peer_id, &out_ext) == SC_OK;
    }

    // ---- SDK v1.1: Custom Replicated World Objects ----

    int32_t world_obj_upsert(const ScWorldObjectState& state,
                             const uint8_t* custom_data = nullptr, uint32_t custom_len = 0u) const
    {
        if (!SC_SDK_HAS(api_, world_obj_upsert))
            return SC_ERR_UNSUPPORTED;
        ScWorldObjectState copy = state;
        copy.struct_size = static_cast<uint32_t>(sizeof(copy));
        copy.custom_len = custom_len;
        return api_->world_obj_upsert(self_, &copy, custom_data, custom_len);
    }

    int32_t world_obj_remove(uint64_t obj_id) const
    {
        if (!SC_SDK_HAS(api_, world_obj_remove))
            return SC_ERR_UNSUPPORTED;
        return api_->world_obj_remove(self_, obj_id);
    }

    bool world_obj_get(uint64_t obj_id, ScWorldObjectState& out_state, std::vector<uint8_t>* out_custom = nullptr) const
    {
        std::memset(&out_state, 0, sizeof(out_state));
        out_state.struct_size = static_cast<uint32_t>(sizeof(out_state));
        if (out_custom)
            out_custom->clear();
        if (!SC_SDK_HAS(api_, world_obj_get))
            return false;
        uint8_t probe[SC_WOBJ_MAX_CUSTOM_BYTES];
        uint32_t needed = 0u;
        int32_t rc = api_->world_obj_get(
            self_, obj_id, &out_state, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            if (out_custom && needed > 0u)
                out_custom->assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL) {
            if (!out_custom)
                return true;
            if (needed > 0u) {
                out_custom->resize(needed);
                uint32_t got = 0u;
                out_state.struct_size = static_cast<uint32_t>(sizeof(out_state));
                if (api_->world_obj_get(self_, obj_id, &out_state, out_custom->data(), needed, &got) == SC_OK) {
                    out_custom->resize(got);
                    return true;
                }
                out_custom->clear();
            }
        }
        return false;
    }

    bool world_obj_list(uint32_t planet_id, std::vector<uint64_t>& out_ids) const
    {
        out_ids.clear();
        if (!SC_SDK_HAS(api_, world_obj_list))
            return false;
        uint64_t probe[64];
        uint32_t needed = 0u;
        int32_t rc = api_->world_obj_list(
            self_, planet_id, probe, static_cast<uint32_t>(sizeof(probe) / sizeof(probe[0])), &needed);
        if (rc == SC_OK) {
            out_ids.assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0u) {
            out_ids.resize(needed);
            uint32_t got = 0u;
            if (api_->world_obj_list(self_, planet_id, out_ids.data(), needed, &got) == SC_OK) {
                out_ids.resize(got);
                return true;
            }
            out_ids.clear();
        }
        return false;
    }

    // Callback signature: void(uint32_t event_kind, const ScWorldObjectState* state,
    //                          const uint8_t* custom_data, uint32_t custom_len)
    template <typename Callable>
    ScopedWorldObjSub world_obj_subscribe(Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, world_obj_subscribe))
            return {};
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        uint64_t h = api_->world_obj_subscribe(
            self_, &detail::invoke_world_obj_cb<Fn>, box, &detail::delete_box<Fn>);
        if (h == SC_WOBJ_SUB_INVALID) {
            delete box;
            return {};
        }
        return ScopedWorldObjSub(api_, self_, h);
    }

    // ---- SDK v1.1: Creation Sidecar Metadata ----

    int32_t creation_sidecar_set(const ScResourceKey& creation_key, uint64_t blob_hash64,
                                 const uint8_t* meta_bytes = nullptr, uint32_t meta_len = 0u) const
    {
        if (!SC_SDK_HAS(api_, creation_sidecar_set))
            return SC_ERR_UNSUPPORTED;
        return api_->creation_sidecar_set(self_, &creation_key, blob_hash64, meta_bytes, meta_len);
    }

    bool creation_sidecar_get(const ScResourceKey& creation_key, ScCreationSidecarInfo& out_info,
                              std::vector<uint8_t>* out_meta = nullptr) const
    {
        std::memset(&out_info, 0, sizeof(out_info));
        out_info.struct_size = static_cast<uint32_t>(sizeof(out_info));
        if (out_meta)
            out_meta->clear();
        if (!SC_SDK_HAS(api_, creation_sidecar_get))
            return false;
        uint8_t probe[256];
        uint32_t needed = 0u;
        int32_t rc = api_->creation_sidecar_get(
            self_, &creation_key, &out_info, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
        if (rc == SC_OK) {
            if (out_meta && needed > 0u)
                out_meta->assign(probe, probe + needed);
            return true;
        }
        if (rc == SC_ERR_BUFFER_TOO_SMALL) {
            if (!out_meta)
                return true;
            if (needed > 0u) {
                out_meta->resize(needed);
                uint32_t got = 0u;
                out_info.struct_size = static_cast<uint32_t>(sizeof(out_info));
                if (api_->creation_sidecar_get(
                        self_, &creation_key, &out_info, out_meta->data(), needed, &got) == SC_OK) {
                    out_meta->resize(got);
                    return true;
                }
                out_meta->clear();
            }
        }
        return false;
    }

    // Callback signature: void(const ScCreationSidecarInfo* info, const uint8_t* meta_bytes, uint32_t meta_len)
    template <typename Callable>
    ScopedSidecarSub creation_sidecar_subscribe(Callable&& fn) const
    {
        if (!SC_SDK_HAS(api_, creation_sidecar_subscribe))
            return {};
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(fn));
        uint64_t h = api_->creation_sidecar_subscribe(
            self_, &detail::invoke_sidecar_cb<Fn>, box, &detail::delete_box<Fn>);
        if (h == SC_SIDECAR_SUB_INVALID) {
            delete box;
            return {};
        }
        return ScopedSidecarSub(api_, self_, h);
    }

    // ---- SDK v1.1: D3D9 Overlay Depth Coexistence ----

    bool d3d_inside_overlay() const noexcept
    {
        return SC_SDK_HAS(api_, d3d_inside_overlay) && api_->d3d_inside_overlay() != 0u;
    }

private:
    const ScModApi* api_ = nullptr;
    ScModHandle     self_ = SC_MOD_HANDLE_INVALID;
    bool            owns_registration_ = false;
};

// =========================================================================
// 4. Declarative Option Builder (F9 Mods Tab)
// =========================================================================

class OptionBuilder {
public:
    static OptionBuilder toggle(std::string key, std::string label, bool default_on)
    {
        OptionBuilder b(SC_OPT_TOGGLE, std::move(key), std::move(label));
        b.default_val_ = default_on ? 1 : 0;
        b.min_val_ = 0;
        b.max_val_ = 1;
        return b;
    }

    static OptionBuilder choice(std::string key, std::string label,
                                std::vector<std::string> choices, int32_t default_idx = 0)
    {
        OptionBuilder b(SC_OPT_CHOICE, std::move(key), std::move(label));
        b.choices_ = std::move(choices);
        b.default_val_ = default_idx;
        b.min_val_ = 0;
        b.max_val_ = b.choices_.empty() ? 0 : static_cast<int32_t>(b.choices_.size() - 1u);
        return b;
    }

    static OptionBuilder int_range(std::string key, std::string label,
                                   int32_t min_val, int32_t max_val, int32_t default_val)
    {
        OptionBuilder b(SC_OPT_INT_RANGE, std::move(key), std::move(label));
        b.min_val_ = min_val;
        b.max_val_ = max_val;
        b.default_val_ = default_val;
        return b;
    }

    OptionBuilder& tooltip(std::string tip)
    {
        tooltip_ = std::move(tip);
        return *this;
    }

    OptionBuilder& host_synced(bool synced = true) noexcept
    {
        host_synced_ = synced;
        return *this;
    }

    int32_t register_with(const Bridge& bridge) const
    {
        return register_impl(bridge, nullptr, nullptr, nullptr);
    }

    template <typename Callable>
    int32_t register_with(const Bridge& bridge, Callable&& on_change) const
    {
        using Fn = std::decay_t<Callable>;
        auto* box = new Fn(std::forward<Callable>(on_change));
        int32_t rc = register_impl(bridge, &detail::invoke_opt_change<Fn>, box, &detail::delete_box<Fn>);
        if (rc != SC_OK)
            delete box;
        return rc;
    }

private:
    OptionBuilder(ScOptionKind kind, std::string key, std::string label)
        : kind_(kind), key_(std::move(key)), label_(std::move(label)) {}

    int32_t register_impl(const Bridge& bridge, ScOptionChangedFn cb, void* user, ScDestroyFn destroy) const
    {
        if (!SC_SDK_HAS(bridge.api(), ui_register_option))
            return SC_ERR_UNSUPPORTED;
        std::vector<const char*> ptrs;
        ptrs.reserve(choices_.size());
        for (const auto& s : choices_)
            ptrs.push_back(s.c_str());

        ScModOptionDef def{};
        def.struct_size = static_cast<uint32_t>(sizeof(def));
        def.kind = static_cast<uint32_t>(kind_);
        def.key = key_.c_str();
        def.label = label_.c_str();
        def.tooltip = tooltip_.empty() ? nullptr : tooltip_.c_str();
        def.default_val = default_val_;
        def.min_val = min_val_;
        def.max_val = max_val_;
        def.choice_count = static_cast<uint32_t>(ptrs.size());
        def.choice_labels = ptrs.empty() ? nullptr : ptrs.data();
        def.host_synced = host_synced_ ? 1u : 0u;
        return bridge.api()->ui_register_option(bridge.self(), &def, cb, user, destroy);
    }

    ScOptionKind             kind_ = SC_OPT_TOGGLE;
    std::string              key_;
    std::string              label_;
    std::string              tooltip_;
    int32_t                  default_val_ = 0;
    int32_t                  min_val_ = 0;
    int32_t                  max_val_ = 0;
    std::vector<std::string> choices_;
    bool                     host_synced_ = false;
};

// =========================================================================
// 5. Optional Native SDK Mod Base Class
// =========================================================================

class ModBase {
public:
    virtual ~ModBase() { reset_handles(); }

    bool attach(const ScModApi* api, ScModHandle self)
    {
        bridge_ = Bridge(api, self, false);
        return on_init();
    }

    void detach()
    {
        on_unload();
        reset_handles();
        bridge_ = Bridge();
    }

    virtual bool on_init() { return true; }
    virtual void on_unload() {}
    virtual bool can_unload() const { return true; }

    const Bridge& bridge() const noexcept { return bridge_; }
    Bridge& bridge() noexcept { return bridge_; }

protected:
    template <typename EventT, typename Callable>
    bool track_hook(Callable&& fn, int32_t priority = 0)
    {
        ScopedHook h = bridge_.on<EventT>(std::forward<Callable>(fn), priority);
        if (!h)
            return false;
        hooks_.push_back(std::move(h));
        return true;
    }

    ScopedChannel& track_channel(ScopedChannel ch)
    {
        channels_.push_back(std::move(ch));
        return channels_.back();
    }

    void track_hotkey(ScopedHotkey hk) { hotkeys_.push_back(std::move(hk)); }
    void track_sub(ScopedSub sub) { subs_.push_back(std::move(sub)); }
    void track_world_obj_sub(ScopedWorldObjSub sub) { wobj_subs_.push_back(std::move(sub)); }
    void track_sidecar_sub(ScopedSidecarSub sub) { sidecar_subs_.push_back(std::move(sub)); }

    void reset_handles() noexcept
    {
        sidecar_subs_.clear();
        wobj_subs_.clear();
        subs_.clear();
        hotkeys_.clear();
        channels_.clear();
        hooks_.clear();
    }

private:
    Bridge                         bridge_;
    std::vector<ScopedHook>        hooks_;
    std::deque<ScopedChannel>      channels_;
    std::vector<ScopedHotkey>      hotkeys_;
    std::vector<ScopedSub>         subs_;
    std::vector<ScopedWorldObjSub> wobj_subs_;
    std::vector<ScopedSidecarSub>  sidecar_subs_;
};

} // namespace sc

// Convenience macro for native SporeCoop SDK DLLs (mods/coop_mods/<id>/*.dll).
// ModClass must inherit from sc::ModBase and provide `static ScModInfo info();`.
#define SC_DEFINE_MOD_ENTRY(ModClass)                                                       \
    namespace {                                                                             \
    std::unique_ptr<ModClass> g_sc_mod_instance;                                            \
    bool g_sc_mod_can_unload_cached = true;                                                 \
    ScModInfo g_sc_mod_info{};                                                              \
    void SC_CDECL sc_mod_on_unload_trampoline(void)                                         \
    {                                                                                       \
        if (g_sc_mod_instance) {                                                            \
            g_sc_mod_can_unload_cached = g_sc_mod_instance->can_unload();                   \
            g_sc_mod_instance->detach();                                                    \
            g_sc_mod_instance.reset();                                                      \
        }                                                                                   \
    }                                                                                       \
    }                                                                                       \
    extern "C" SC_MOD_EXPORT const ScModInfo* SC_CDECL sporecoop_mod_main(                  \
        const ScModApi* api, ScModHandle self)                                              \
    {                                                                                       \
        if (!api || self == SC_MOD_HANDLE_INVALID)                                          \
            return nullptr;                                                                 \
        g_sc_mod_can_unload_cached = true;                                                  \
        g_sc_mod_instance = std::make_unique<ModClass>();                                   \
        if (!g_sc_mod_instance->attach(api, self)) {                                        \
            g_sc_mod_can_unload_cached = g_sc_mod_instance->can_unload();                   \
            g_sc_mod_instance.reset();                                                      \
            return nullptr;                                                                 \
        }                                                                                   \
        g_sc_mod_info = ModClass::info();                                                   \
        g_sc_mod_info.abi_version = SC_MOD_ABI_VERSION;                                     \
        g_sc_mod_info.struct_size = static_cast<uint32_t>(sizeof(ScModInfo));               \
        g_sc_mod_info.on_unload = &sc_mod_on_unload_trampoline;                             \
        return &g_sc_mod_info;                                                              \
    }                                                                                       \
    extern "C" SC_MOD_EXPORT int32_t SC_CDECL sporecoop_mod_can_unload(void)                \
    {                                                                                       \
        if (g_sc_mod_instance)                                                              \
            return g_sc_mod_instance->can_unload() ? 1 : 0;                                 \
        return g_sc_mod_can_unload_cached ? 1 : 0;                                          \
    }
