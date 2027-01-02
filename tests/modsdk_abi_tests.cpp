// Host-side unit tests for the SporeCoop Modding SDK C/C++ ABI, ultra-slim internal hook
// dispatcher (modsdk_hooks), limit-guard registry, part-fallback hints, and C++17 RAII wrapper.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "modsdk_hooks.h"
#include "sporecoop_mod.hpp"
#include "sporecoop_mod_sdk.h"

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

// =========================================================================
// 1. Compile-Time ABI Layout, Alignment & POD Checks
// =========================================================================

template <typename T>
constexpr bool is_abi_pod_v = std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>;

static_assert(SC_MOD_ABI_VERSION == 1u);
static_assert(SC_MOD_ABI_MINOR == 1u);
static_assert(SC_MAX_MOD_VERSION_LEN == 31u);
static_assert(sizeof(ScModQueryInfo::version) == SC_MAX_MOD_VERSION_LEN + 1u);
static_assert(sizeof(ScPeerModInfo::peer_version) == SC_MAX_MOD_VERSION_LEN + 1u);
static_assert(SC_BLOB_MAX_BYTES == 8u * 1024u * 1024u);
static_assert(SC_WORLD_FILE_MAX_BYTES == 4u * 1024u * 1024u);
static_assert(SC_WORLD_FILE_MAX_MOD_BYTES == 32u * 1024u * 1024u);
static_assert(SC_WOBJ_MAX_CUSTOM_BYTES == 512u);
static_assert(SC_WOBJ_MAX_PER_MOD == 4096u);
static_assert(SC_SIDECAR_MAX_META_BYTES == 8192u);
static_assert(sizeof(ScModHandle) == 4);
static_assert(sizeof(ScChannelId) == 4);
static_assert(sizeof(ScHookHandle) == 8);
static_assert(sizeof(ScHotkeyHandle) == 4);
static_assert(sizeof(ScSubHandle) == 4);
static_assert(sizeof(ScResult) == 4);
static_assert(sizeof(ScModKind) == 4);
static_assert(sizeof(ScModTier) == 4);
static_assert(sizeof(ScMismatchPolicy) == 4);
static_assert(sizeof(ScLimitKind) == 4);
static_assert(sizeof(ScHookResult) == 4);
static_assert(sizeof(ScHookId) == 4);
static_assert(sizeof(ScBlobStatus) == 4);
static_assert(sizeof(ScWorldObjEvent) == 4);
static_assert(SC_HOOK_SAVE_STRIP_KEY == 61);
static_assert(SC_HOOK_CREATURE_ACTION == 62);
static_assert(SC_HOOK_PLAY_ANIMATION == 63);
static_assert(SC_HOOK_PUPPET_POSE == 64);
static_assert(SC_HOOK_D3D_RESET == 65);
static_assert(SC_HOOK_COUNT == 66);
static_assert(SC_LIMIT_COUNT == 9);

static_assert(is_abi_pod_v<ScVec3> && sizeof(ScVec3) == 12);
static_assert(is_abi_pod_v<ScQuat> && sizeof(ScQuat) == 16);
static_assert(is_abi_pod_v<ScResourceKey> && sizeof(ScResourceKey) == 12);
static_assert(is_abi_pod_v<ScEntityHandle>);
static_assert(offsetof(ScEntityHandle, serial) == 0);
static_assert(offsetof(ScEntityHandle, noun) == 4);
static_assert(offsetof(ScEntityHandle, raw_hint) == 8);
static_assert(sizeof(ScEntityHandle) == 8 + sizeof(uintptr_t));

static_assert(is_abi_pod_v<ScModApi>);
static_assert(offsetof(ScModApi, abi_version) == 0);
static_assert(offsetof(ScModApi, struct_size) == 4);
static_assert(offsetof(ScModApi, register_mod) == 8);
// Append-only v1.1 API layout: 20 new function pointers strictly after v1.0 get_coop_version.
static_assert(offsetof(ScModApi, blob_publish) == offsetof(ScModApi, get_coop_version) + sizeof(void*));
static_assert(offsetof(ScModApi, d3d_inside_overlay) == offsetof(ScModApi, blob_publish) + 19u * sizeof(void*));
static_assert(sizeof(ScModApi) == offsetof(ScModApi, d3d_inside_overlay) + sizeof(void*));

static_assert(is_abi_pod_v<ScModInfo>);
static_assert(offsetof(ScModInfo, abi_version) == 0);
static_assert(offsetof(ScModInfo, struct_size) == 4);

static_assert(is_abi_pod_v<ScModDescriptor>);
static_assert(offsetof(ScModDescriptor, struct_size) == 0);
static_assert(offsetof(ScModDescriptor, content_hash64) % 8 == 0);

static_assert(is_abi_pod_v<ScModQueryInfo>);
static_assert(sizeof(ScModQueryInfo) == 264);
static_assert(offsetof(ScModQueryInfo, content_hash64) == 16);

static_assert(is_abi_pod_v<ScPeerModInfo>);
static_assert(sizeof(ScPeerModInfo) == 56);
static_assert(offsetof(ScPeerModInfo, peer_hash64) == 16);

static_assert(is_abi_pod_v<ScSessionInfo>);
static_assert(sizeof(ScSessionInfo) == 176);
static_assert(offsetof(ScSessionInfo, session_tick) == 32);

static_assert(is_abi_pod_v<ScPeerInfo>);
static_assert(sizeof(ScPeerInfo) == 136);

static_assert(is_abi_pod_v<ScPackageInfo>);
static_assert(offsetof(ScPackageInfo, file_size_bytes) == 16);
static_assert(offsetof(ScPackageInfo, gameplay_hash64) == 24);
static_assert(offsetof(ScPackageInfo, asset_hash64) == 32);
static_assert(sizeof(ScPackageInfo) == 176);

static_assert(is_abi_pod_v<ScPartFallbackHint>);
static_assert(sizeof(ScPartFallbackHint) == 40);

static_assert(is_abi_pod_v<ScModOptionDef>);
static_assert(offsetof(ScModOptionDef, struct_size) == 0);

static_assert(is_abi_pod_v<ScMemoryStatus>);
static_assert(sizeof(ScMemoryStatus) == 32);

// SDK v1.1 subsystem POD struct layouts (zero implicit padding, 8-byte aligned uint64_t).
static_assert(is_abi_pod_v<ScPuppetExtState>);
static_assert(sizeof(ScPuppetExtState) == 32);
static_assert(offsetof(ScPuppetExtState, struct_size) == 0);
static_assert(offsetof(ScPuppetExtState, peer_id) == 4);
static_assert(offsetof(ScPuppetExtState, custom_flags) == 8);
static_assert(offsetof(ScPuppetExtState, seq) == 12);
static_assert(offsetof(ScPuppetExtState, ext_f) == 16);
static_assert(offsetof(ScPuppetExtState, valid) == 28);

static_assert(is_abi_pod_v<ScWorldObjectState>);
static_assert(sizeof(ScWorldObjectState) == 80);
static_assert(offsetof(ScWorldObjectState, struct_size) == 0);
static_assert(offsetof(ScWorldObjectState, mod_id_hash) == 4);
static_assert(offsetof(ScWorldObjectState, obj_id) == 8);
static_assert(offsetof(ScWorldObjectState, obj_id) % 8 == 0);
static_assert(offsetof(ScWorldObjectState, type_id) == 16);
static_assert(offsetof(ScWorldObjectState, pos) == 36);
static_assert(offsetof(ScWorldObjectState, quat) == 48);
static_assert(offsetof(ScWorldObjectState, scale) == 64);
static_assert(offsetof(ScWorldObjectState, planet_id) == 68);
static_assert(offsetof(ScWorldObjectState, stage_mode) == 72);
static_assert(offsetof(ScWorldObjectState, custom_len) == 76);

static_assert(is_abi_pod_v<ScCreationSidecarInfo>);
static_assert(sizeof(ScCreationSidecarInfo) == 40);
static_assert(offsetof(ScCreationSidecarInfo, struct_size) == 0);
static_assert(offsetof(ScCreationSidecarInfo, mod_id_hash) == 4);
static_assert(offsetof(ScCreationSidecarInfo, creation_key) == 8);
static_assert(offsetof(ScCreationSidecarInfo, blob_hash64) == 24);
static_assert(offsetof(ScCreationSidecarInfo, blob_hash64) % 8 == 0);
static_assert(offsetof(ScCreationSidecarInfo, owner_peer) == 32);
static_assert(offsetof(ScCreationSidecarInfo, meta_len) == 36);

// Verify all 65 event structs are standard-layout POD with struct_size at offset 0
// and match their sc::EventTraits<T> hook IDs.
#define CHECK_EVENT_ABI(EventType, HookEnum)                      \
    static_assert(is_abi_pod_v<EventType>);                       \
    static_assert(offsetof(EventType, struct_size) == 0);         \
    static_assert(sc::EventTraits<EventType>::id == HookEnum)

CHECK_EVENT_ABI(ScEvSessionStart, SC_HOOK_SESSION_START);
CHECK_EVENT_ABI(ScEvSessionEnd, SC_HOOK_SESSION_END);
CHECK_EVENT_ABI(ScEvWorldEnter, SC_HOOK_WORLD_ENTER);
CHECK_EVENT_ABI(ScEvWorldChange, SC_HOOK_WORLD_CHANGE);
CHECK_EVENT_ABI(ScEvStageChange, SC_HOOK_STAGE_CHANGE);
CHECK_EVENT_ABI(ScEvPlayerJoin, SC_HOOK_PLAYER_JOIN);
CHECK_EVENT_ABI(ScEvPlayerLeave, SC_HOOK_PLAYER_LEAVE);
CHECK_EVENT_ABI(ScEvTick, SC_HOOK_TICK);
CHECK_EVENT_ABI(ScEvWorldTick, SC_HOOK_WORLD_TICK);
CHECK_EVENT_ABI(ScEvOverlay, SC_HOOK_OVERLAY);
CHECK_EVENT_ABI(ScEvSaveBefore, SC_HOOK_SAVE_BEFORE);
CHECK_EVENT_ABI(ScEvSaveAfter, SC_HOOK_SAVE_AFTER);

CHECK_EVENT_ABI(ScEvCellStep, SC_HOOK_CELL_STEP);
CHECK_EVENT_ABI(ScEvCellModelKey, SC_HOOK_CELL_MODEL_KEY);
CHECK_EVENT_ABI(ScEvCellDamage, SC_HOOK_CELL_DAMAGE);
CHECK_EVENT_ABI(ScEvCellPartUnlock, SC_HOOK_CELL_PART_UNLOCK);

CHECK_EVENT_ABI(ScEvCreatureDamage, SC_HOOK_CREATURE_DAMAGE);
CHECK_EVENT_ABI(ScEvCreatureDnaGain, SC_HOOK_CREATURE_DNA_GAIN);
CHECK_EVENT_ABI(ScEvCreatureAbilityUse, SC_HOOK_CREATURE_ABILITY_USE);
CHECK_EVENT_ABI(ScEvCreatureSocialResult, SC_HOOK_CREATURE_SOCIAL_RESULT);
CHECK_EVENT_ABI(ScEvCreaturePartUnlock, SC_HOOK_CREATURE_PART_UNLOCK);
CHECK_EVENT_ABI(ScEvCreatureKoRevive, SC_HOOK_CREATURE_KO_REVIVE);
CHECK_EVENT_ABI(ScEvNpcLifecycle, SC_HOOK_NPC_LIFECYCLE);

CHECK_EVENT_ABI(ScEvTribeCommand, SC_HOOK_TRIBE_COMMAND);
CHECK_EVENT_ABI(ScEvTribeBuilding, SC_HOOK_TRIBE_BUILDING);
CHECK_EVENT_ABI(ScEvTribeStance, SC_HOOK_TRIBE_STANCE);
CHECK_EVENT_ABI(ScEvTribeFoodDelta, SC_HOOK_TRIBE_FOOD_DELTA);
CHECK_EVENT_ABI(ScEvTribeGraduate, SC_HOOK_TRIBE_GRADUATE);

CHECK_EVENT_ABI(ScEvCivCityEvent, SC_HOOK_CIV_CITY_EVENT);
CHECK_EVENT_ABI(ScEvCivSuperweapon, SC_HOOK_CIV_SUPERWEAPON);
CHECK_EVENT_ABI(ScEvCivWalletDelta, SC_HOOK_CIV_WALLET_DELTA);
CHECK_EVENT_ABI(ScEvCivDesign, SC_HOOK_CIV_DESIGN);
CHECK_EVENT_ABI(ScEvCivVehicleSpawn, SC_HOOK_CIV_VEHICLE_SPAWN);

CHECK_EVENT_ABI(ScEvSpaceStarEnter, SC_HOOK_SPACE_STAR_ENTER);
CHECK_EVENT_ABI(ScEvSpaceToolUse, SC_HOOK_SPACE_TOOL_USE);
CHECK_EVENT_ABI(ScEvSpaceTerraform, SC_HOOK_SPACE_TERRAFORM);
CHECK_EVENT_ABI(ScEvSpaceColony, SC_HOOK_SPACE_COLONY);
CHECK_EVENT_ABI(ScEvSpaceDiplomacy, SC_HOOK_SPACE_DIPLOMACY);
CHECK_EVENT_ABI(ScEvSpaceTrade, SC_HOOK_SPACE_TRADE);
CHECK_EVENT_ABI(ScEvSpaceBadge, SC_HOOK_SPACE_BADGE);

CHECK_EVENT_ABI(ScEvAdvActChange, SC_HOOK_ADV_ACT_CHANGE);
CHECK_EVENT_ABI(ScEvAdvState, SC_HOOK_ADV_STATE);
CHECK_EVENT_ABI(ScEvAdvGoal, SC_HOOK_ADV_GOAL);
CHECK_EVENT_ABI(ScEvAdvCheckpoint, SC_HOOK_ADV_CHECKPOINT);
CHECK_EVENT_ABI(ScEvAdvReward, SC_HOOK_ADV_REWARD);
CHECK_EVENT_ABI(ScEvAdvEditorOp, SC_HOOK_ADV_EDITOR_OP);

CHECK_EVENT_ABI(ScEvEditorEnter, SC_HOOK_EDITOR_ENTER);
CHECK_EVENT_ABI(ScEvEditorExit, SC_HOOK_EDITOR_EXIT);
CHECK_EVENT_ABI(ScEvCreationBake, SC_HOOK_CREATION_BAKE);
CHECK_EVENT_ABI(ScEvCreationSerialize, SC_HOOK_CREATION_SERIALIZE);
CHECK_EVENT_ABI(ScEvPartSubstitute, SC_HOOK_PART_SUBSTITUTE);
CHECK_EVENT_ABI(ScEvValidationPolicy, SC_HOOK_VALIDATION_POLICY);

CHECK_EVENT_ABI(ScEvDamageGeneric, SC_HOOK_DAMAGE_GENERIC);
CHECK_EVENT_ABI(ScEvResourceRegister, SC_HOOK_RESOURCE_REGISTER);
CHECK_EVENT_ABI(ScEvTransaction, SC_HOOK_TRANSACTION);
CHECK_EVENT_ABI(ScEvDiplomacyDelta, SC_HOOK_DIPLOMACY_DELTA);
CHECK_EVENT_ABI(ScEvStageVote, SC_HOOK_STAGE_VOTE);
CHECK_EVENT_ABI(ScEvCheatCommand, SC_HOOK_CHEAT_COMMAND);
CHECK_EVENT_ABI(ScEvChatMessage, SC_HOOK_CHAT_MESSAGE);
CHECK_EVENT_ABI(ScEvSaveStripObj, SC_HOOK_SAVE_STRIP_OBJ);
CHECK_EVENT_ABI(ScEvSaveStripKey, SC_HOOK_SAVE_STRIP_KEY);

// SDK v1.1 Total-Conversion Hooks
CHECK_EVENT_ABI(ScEvCreatureAction, SC_HOOK_CREATURE_ACTION);
CHECK_EVENT_ABI(ScEvPlayAnimation, SC_HOOK_PLAY_ANIMATION);
CHECK_EVENT_ABI(ScEvPuppetPose, SC_HOOK_PUPPET_POSE);
CHECK_EVENT_ABI(ScEvD3dReset, SC_HOOK_D3D_RESET);

#undef CHECK_EVENT_ABI

static_assert(offsetof(ScEvCreatureAction, actor) == 16);
static_assert(offsetof(ScEvCreatureAction, data_ptr) == 16 + sizeof(ScEntityHandle));
static_assert(sizeof(ScEvCreatureAction) == 16 + sizeof(ScEntityHandle) + sizeof(uintptr_t));

static_assert(offsetof(ScEvPlayAnimation, creature) == 16);
static_assert(sizeof(ScEvPlayAnimation) == 16 + sizeof(ScEntityHandle));

static_assert(offsetof(ScEvPuppetPose, puppet) == 8);
static_assert(offsetof(ScEvPuppetPose, pos) == 8 + sizeof(ScEntityHandle));
static_assert(offsetof(ScEvPuppetPose, skip_ground_clamp) == 8 + sizeof(ScEntityHandle) + 55);
static_assert(sizeof(ScEvPuppetPose) == 8 + sizeof(ScEntityHandle) + 56);

static_assert(offsetof(ScEvD3dReset, device) == 16);
static_assert(sizeof(ScEvD3dReset) == 16 + sizeof(uintptr_t));

static_assert(offsetof(ScEvTick, now_seconds) == 8);
static_assert(offsetof(ScEvTick, frame_index) == 24);
static_assert(offsetof(ScEvTransaction, delta) == 16);
static_assert(offsetof(ScEvTransaction, new_balance) == 24);

// =========================================================================
// 2. SC_SDK_HAS Forward-Compatibility Tests
// =========================================================================

static uint8_t SC_CDECL dummy_is_host(void) { return 1u; }
static uint8_t SC_CDECL dummy_is_solo(void) { return 0u; }
static uint32_t SC_CDECL dummy_stage(void) { return SC_STAGE_SPACE; }
static const char* SC_CDECL dummy_coop_version(void) { return "0.8.19"; }
static int32_t SC_CDECL dummy_blob_publish(ScModHandle, const uint8_t*, uint32_t, uint32_t, uint64_t*) { return SC_OK; }
static int32_t SC_CDECL dummy_blob_request(ScModHandle, uint32_t, uint64_t, ScBlobCallbackFn, void*, ScDestroyFn) { return SC_OK; }
static uint8_t SC_CDECL dummy_blob_has(ScModHandle, uint64_t) { return 0u; }
static int32_t SC_CDECL dummy_blob_read(ScModHandle, uint64_t, uint8_t*, uint32_t, uint32_t*) { return SC_OK; }
static int32_t SC_CDECL dummy_world_file_put(ScModHandle, const char*, const uint8_t*, uint32_t) { return SC_OK; }
static int32_t SC_CDECL dummy_world_file_get(ScModHandle, const char*, uint8_t*, uint32_t, uint32_t*) { return SC_OK; }
static int32_t SC_CDECL dummy_world_file_delete(ScModHandle, const char*) { return SC_OK; }
static int32_t SC_CDECL dummy_puppet_set_ext(ScModHandle, uint32_t, float, float, float) { return SC_OK; }
static int32_t SC_CDECL dummy_puppet_get_ext(ScModHandle, uint32_t, ScPuppetExtState*) { return SC_OK; }
static int32_t SC_CDECL dummy_wobj_upsert(ScModHandle, const ScWorldObjectState*, const uint8_t*, uint32_t) { return SC_OK; }
static int32_t SC_CDECL dummy_wobj_remove(ScModHandle, uint64_t) { return SC_OK; }
static int32_t SC_CDECL dummy_wobj_get(ScModHandle, uint64_t, ScWorldObjectState*, uint8_t*, uint32_t, uint32_t*) { return SC_OK; }
static int32_t SC_CDECL dummy_wobj_list(ScModHandle, uint32_t, uint64_t*, uint32_t, uint32_t*) { return SC_OK; }
static uint64_t SC_CDECL dummy_wobj_sub(ScModHandle, ScWorldObjCallbackFn, void*, ScDestroyFn) { return 1ull; }
static int32_t SC_CDECL dummy_wobj_unsub(ScModHandle, uint64_t) { return SC_OK; }
static int32_t SC_CDECL dummy_sidecar_set(ScModHandle, const ScResourceKey*, uint64_t, const uint8_t*, uint32_t) { return SC_OK; }
static int32_t SC_CDECL dummy_sidecar_get(ScModHandle, const ScResourceKey*, ScCreationSidecarInfo*, uint8_t*, uint32_t, uint32_t*) { return SC_OK; }
static uint64_t SC_CDECL dummy_sidecar_sub(ScModHandle, ScCreationSidecarCallbackFn, void*, ScDestroyFn) { return 1ull; }
static int32_t SC_CDECL dummy_sidecar_unsub(ScModHandle, uint64_t) { return SC_OK; }
static uint8_t SC_CDECL dummy_d3d_inside_overlay(void) { return 1u; }

static void test_sdk_has_forward_compat()
{
    const ScModApi* null_api = nullptr;
    CHECK(!SC_SDK_HAS(null_api, is_host));
    CHECK(!SC_SDK_HAS(null_api, blob_publish));
    CHECK(!SC_SDK_HAS(null_api, d3d_inside_overlay));

    ScModApi api{};
    api.abi_version = SC_MOD_ABI_VERSION;
    api.is_host = &dummy_is_host;
    api.is_solo = &dummy_is_solo;
    api.current_stage = &dummy_stage;

    // Truncated right before `is_solo`: `is_host` visible, `is_solo` and `current_stage` hidden.
    api.struct_size = static_cast<uint32_t>(offsetof(ScModApi, is_solo));
    CHECK(SC_SDK_HAS(&api, is_host));
    CHECK(!SC_SDK_HAS(&api, is_solo));
    CHECK(!SC_SDK_HAS(&api, current_stage));

    // Full size: populated function pointers visible, NULL ones still false.
    api.struct_size = static_cast<uint32_t>(sizeof(ScModApi));
    CHECK(SC_SDK_HAS(&api, is_host));
    CHECK(SC_SDK_HAS(&api, is_solo));
    CHECK(SC_SDK_HAS(&api, current_stage));
    CHECK(!SC_SDK_HAS(&api, get_coop_version));

    // v1.0-sized ScModApi vs v1.1-sized ScModApi: all 20 v1.1 pointers must return 0 on v1.0
    // and 1 on v1.1 when populated.
    api.get_coop_version = &dummy_coop_version;
    api.blob_publish = &dummy_blob_publish;
    api.blob_request = &dummy_blob_request;
    api.blob_has = &dummy_blob_has;
    api.blob_read = &dummy_blob_read;
    api.world_file_put = &dummy_world_file_put;
    api.world_file_get = &dummy_world_file_get;
    api.world_file_delete = &dummy_world_file_delete;
    api.puppet_set_local_ext = &dummy_puppet_set_ext;
    api.puppet_get_peer_ext = &dummy_puppet_get_ext;
    api.world_obj_upsert = &dummy_wobj_upsert;
    api.world_obj_remove = &dummy_wobj_remove;
    api.world_obj_get = &dummy_wobj_get;
    api.world_obj_list = &dummy_wobj_list;
    api.world_obj_subscribe = &dummy_wobj_sub;
    api.world_obj_unsubscribe = &dummy_wobj_unsub;
    api.creation_sidecar_set = &dummy_sidecar_set;
    api.creation_sidecar_get = &dummy_sidecar_get;
    api.creation_sidecar_subscribe = &dummy_sidecar_sub;
    api.creation_sidecar_unsubscribe = &dummy_sidecar_unsub;
    api.d3d_inside_overlay = &dummy_d3d_inside_overlay;

    // Exact v1.0 struct_size (stops right after get_coop_version).
    api.struct_size = static_cast<uint32_t>(offsetof(ScModApi, blob_publish));
    CHECK(SC_SDK_HAS(&api, get_coop_version));
    CHECK(!SC_SDK_HAS(&api, blob_publish));
    CHECK(!SC_SDK_HAS(&api, blob_request));
    CHECK(!SC_SDK_HAS(&api, blob_has));
    CHECK(!SC_SDK_HAS(&api, blob_read));
    CHECK(!SC_SDK_HAS(&api, world_file_put));
    CHECK(!SC_SDK_HAS(&api, world_file_get));
    CHECK(!SC_SDK_HAS(&api, world_file_delete));
    CHECK(!SC_SDK_HAS(&api, puppet_set_local_ext));
    CHECK(!SC_SDK_HAS(&api, puppet_get_peer_ext));
    CHECK(!SC_SDK_HAS(&api, world_obj_upsert));
    CHECK(!SC_SDK_HAS(&api, world_obj_remove));
    CHECK(!SC_SDK_HAS(&api, world_obj_get));
    CHECK(!SC_SDK_HAS(&api, world_obj_list));
    CHECK(!SC_SDK_HAS(&api, world_obj_subscribe));
    CHECK(!SC_SDK_HAS(&api, world_obj_unsubscribe));
    CHECK(!SC_SDK_HAS(&api, creation_sidecar_set));
    CHECK(!SC_SDK_HAS(&api, creation_sidecar_get));
    CHECK(!SC_SDK_HAS(&api, creation_sidecar_subscribe));
    CHECK(!SC_SDK_HAS(&api, creation_sidecar_unsubscribe));
    CHECK(!SC_SDK_HAS(&api, d3d_inside_overlay));

    // Bridge gracefully rejects v1.1 calls against a v1.0 host.
    {
        sc::Bridge v10_bridge(&api, 1u, false);
        uint64_t h64 = 0ull;
        std::vector<uint8_t> tmp;
        std::vector<uint64_t> ids;
        ScPuppetExtState pext{};
        ScWorldObjectState wobj{};
        ScCreationSidecarInfo scinfo{};
        ScResourceKey rkey{1u, 2u, 3u};
        CHECK(v10_bridge.blob_publish(nullptr, 0u, 0u, &h64) == SC_ERR_UNSUPPORTED);
        CHECK(v10_bridge.blob_request(0u, 1ull, [](uint64_t, int32_t, uint32_t, uint32_t, const uint8_t*) {}) == SC_ERR_UNSUPPORTED);
        CHECK(!v10_bridge.blob_has(1ull));
        CHECK(!v10_bridge.blob_read(1ull, tmp));
        CHECK(v10_bridge.world_file_put("k", nullptr, 0u) == SC_ERR_UNSUPPORTED);
        CHECK(!v10_bridge.world_file_get("k", tmp));
        CHECK(v10_bridge.world_file_delete("k") == SC_ERR_UNSUPPORTED);
        CHECK(v10_bridge.puppet_set_local_ext(1u, 0.0f, 0.0f, 0.0f) == SC_ERR_UNSUPPORTED);
        CHECK(!v10_bridge.puppet_get_peer_ext(0u, pext));
        CHECK(v10_bridge.world_obj_upsert(wobj) == SC_ERR_UNSUPPORTED);
        CHECK(v10_bridge.world_obj_remove(1ull) == SC_ERR_UNSUPPORTED);
        CHECK(!v10_bridge.world_obj_get(1ull, wobj, &tmp));
        CHECK(!v10_bridge.world_obj_list(0u, ids));
        CHECK(!v10_bridge.world_obj_subscribe([](uint32_t, const ScWorldObjectState*, const uint8_t*, uint32_t) {}).valid());
        CHECK(v10_bridge.creation_sidecar_set(rkey, 1ull) == SC_ERR_UNSUPPORTED);
        CHECK(!v10_bridge.creation_sidecar_get(rkey, scinfo, &tmp));
        CHECK(!v10_bridge.creation_sidecar_subscribe([](const ScCreationSidecarInfo*, const uint8_t*, uint32_t) {}).valid());
        CHECK(!v10_bridge.d3d_inside_overlay());
    }

    // Full v1.1 struct_size: all 20 v1.1 pointers now visible!
    api.struct_size = static_cast<uint32_t>(sizeof(ScModApi));
    CHECK(SC_SDK_HAS(&api, blob_publish));
    CHECK(SC_SDK_HAS(&api, blob_request));
    CHECK(SC_SDK_HAS(&api, blob_has));
    CHECK(SC_SDK_HAS(&api, blob_read));
    CHECK(SC_SDK_HAS(&api, world_file_put));
    CHECK(SC_SDK_HAS(&api, world_file_get));
    CHECK(SC_SDK_HAS(&api, world_file_delete));
    CHECK(SC_SDK_HAS(&api, puppet_set_local_ext));
    CHECK(SC_SDK_HAS(&api, puppet_get_peer_ext));
    CHECK(SC_SDK_HAS(&api, world_obj_upsert));
    CHECK(SC_SDK_HAS(&api, world_obj_remove));
    CHECK(SC_SDK_HAS(&api, world_obj_get));
    CHECK(SC_SDK_HAS(&api, world_obj_list));
    CHECK(SC_SDK_HAS(&api, world_obj_subscribe));
    CHECK(SC_SDK_HAS(&api, world_obj_unsubscribe));
    CHECK(SC_SDK_HAS(&api, creation_sidecar_set));
    CHECK(SC_SDK_HAS(&api, creation_sidecar_get));
    CHECK(SC_SDK_HAS(&api, creation_sidecar_subscribe));
    CHECK(SC_SDK_HAS(&api, creation_sidecar_unsubscribe));
    CHECK(SC_SDK_HAS(&api, d3d_inside_overlay));

    // Struct-level SC_STRUCT_HAS check.
    ScModInfo info{};
    info.abi_version = SC_MOD_ABI_VERSION;
    info.struct_size = static_cast<uint32_t>(offsetof(ScModInfo, author));
    CHECK(SC_STRUCT_HAS(&info, ScModInfo, version));
    CHECK(!SC_STRUCT_HAS(&info, ScModInfo, author));
    CHECK(!SC_STRUCT_HAS(static_cast<const ScModInfo*>(nullptr), ScModInfo, version));
}

// =========================================================================
// 3. modsdk_hooks Dispatcher Tests
// =========================================================================

struct OrderCtx {
    std::vector<int>* log;
    int               tag;
    ScHookResult      result;
    int*              destroy_count;
};

static ScHookResult SC_CDECL order_cb(void* user, ScHookId /*id*/, void* ev)
{
    auto* ctx = static_cast<OrderCtx*>(user);
    ctx->log->push_back(ctx->tag);
    if (ctx->result == SC_HOOK_MODIFIED && ev) {
        auto* dmg = static_cast<ScEvCreatureDamage*>(ev);
        dmg->damage += 10.0f;
    }
    return ctx->result;
}

static void SC_CDECL count_destroy(void* user)
{
    auto* ctx = static_cast<OrderCtx*>(user);
    if (ctx->destroy_count)
        (*ctx->destroy_count)++;
    delete ctx;
}

static void test_hooks_priority_and_results()
{
    modsdk_hooks::clear_all();

    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_CREATURE_DAMAGE));
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_NONE));
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_COUNT));
    CHECK(modsdk_hooks::add(1u, SC_HOOK_NONE, 0, &order_cb, nullptr, nullptr) == SC_HOOK_HANDLE_INVALID);
    CHECK(modsdk_hooks::add(1u, SC_HOOK_CREATURE_DAMAGE, 0, nullptr, nullptr, nullptr) == SC_HOOK_HANDLE_INVALID);

    std::vector<int> log;
    int destroyed = 0;

    ScHookHandle h_late = modsdk_hooks::add(
        1u, SC_HOOK_CREATURE_DAMAGE, 100, &order_cb,
        new OrderCtx{&log, 30, SC_HOOK_CONTINUE, &destroyed}, &count_destroy);
    ScHookHandle h_mid1 = modsdk_hooks::add(
        1u, SC_HOOK_CREATURE_DAMAGE, 0, &order_cb,
        new OrderCtx{&log, 20, SC_HOOK_MODIFIED, &destroyed}, &count_destroy);
    ScHookHandle h_mid2 = modsdk_hooks::add(
        2u, SC_HOOK_CREATURE_DAMAGE, 0, &order_cb,
        new OrderCtx{&log, 21, SC_HOOK_CONTINUE, &destroyed}, &count_destroy);
    ScHookHandle h_early = modsdk_hooks::add(
        2u, SC_HOOK_CREATURE_DAMAGE, -50, &order_cb,
        new OrderCtx{&log, 10, SC_HOOK_CONTINUE, &destroyed}, &count_destroy);

    CHECK(modsdk_hooks::has_hooks(SC_HOOK_CREATURE_DAMAGE));

    ScEvCreatureDamage ev{};
    ev.struct_size = sizeof(ev);
    ev.damage = 25.0f;

    // Expected order: -50 (10), 0 FIFO #1 (20, modifies +10), 0 FIFO #2 (21), +100 (30).
    CHECK(modsdk_hooks::dispatch(SC_HOOK_CREATURE_DAMAGE, &ev) == SC_HOOK_MODIFIED);
    CHECK(log == (std::vector<int>{10, 20, 21, 30}));
    CHECK(ev.damage == 35.0f);

    // Add a blocker at priority -10: runs after -50 (10), blocks 20/21/30!
    log.clear();
    ScHookHandle h_block = modsdk_hooks::add(
        3u, SC_HOOK_CREATURE_DAMAGE, -10, &order_cb,
        new OrderCtx{&log, 15, SC_HOOK_BLOCK, &destroyed}, &count_destroy);
    CHECK(modsdk_hooks::dispatch(SC_HOOK_CREATURE_DAMAGE, &ev) == SC_HOOK_BLOCK);
    CHECK(log == (std::vector<int>{10, 15}));
    CHECK(ev.damage == 35.0f);

    // Remove blocker (exact-once destroy) and double-remove returns false.
    CHECK(modsdk_hooks::remove(h_block));
    CHECK(destroyed == 1);
    CHECK(!modsdk_hooks::remove(h_block));
    CHECK(destroyed == 1);

    // remove_all_for_mod(1u) removes h_late and h_mid1 (2 hooks).
    modsdk_hooks::remove_all_for_mod(1u);
    CHECK(destroyed == 3);
    CHECK(modsdk_hooks::has_hooks(SC_HOOK_CREATURE_DAMAGE));

    // Remaining hooks belong to mod 2 (h_early, h_mid2); remove via handle and clear_all.
    CHECK(modsdk_hooks::remove(h_mid2));
    CHECK(destroyed == 4);
    (void)h_late;
    (void)h_mid1;
    (void)h_early;

    modsdk_hooks::clear_all();
    CHECK(destroyed == 5);
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_CREATURE_DAMAGE));
}

struct ReentrantCtx {
    ScHookHandle* self_handle = nullptr;
    ScHookHandle* victim_handle = nullptr;
    ScHookHandle* added_handle = nullptr;
    int*          ran_count = nullptr;
    int*          destroyed_during_cb = nullptr;
    int*          destroy_count = nullptr;
    bool          in_cb = false;
    bool          add_new_hook = false;
};

static ScHookResult SC_CDECL simple_inc_cb(void* user, ScHookId /*id*/, void* /*ev*/)
{
    auto* cnt = static_cast<int*>(user);
    (*cnt)++;
    return SC_HOOK_CONTINUE;
}

static void SC_CDECL reentrant_destroy(void* user)
{
    auto* ctx = static_cast<ReentrantCtx*>(user);
    if (ctx->in_cb && ctx->destroyed_during_cb)
        (*ctx->destroyed_during_cb)++;
    if (ctx->destroy_count)
        (*ctx->destroy_count)++;
    // Prove destroy(user) runs OUTSIDE internal locks by querying the dispatcher here!
    (void)modsdk_hooks::has_hooks(SC_HOOK_TICK);
    delete ctx;
}

static ScHookResult SC_CDECL reentrant_cb(void* user, ScHookId /*id*/, void* /*ev*/)
{
    auto* ctx = static_cast<ReentrantCtx*>(user);
    ctx->in_cb = true;
    (*ctx->ran_count)++;

    if (ctx->self_handle && *ctx->self_handle != SC_HOOK_HANDLE_INVALID)
        modsdk_hooks::remove(*ctx->self_handle);
    if (ctx->victim_handle && *ctx->victim_handle != SC_HOOK_HANDLE_INVALID)
        modsdk_hooks::remove(*ctx->victim_handle);
    if (ctx->add_new_hook && ctx->added_handle) {
        *ctx->added_handle = modsdk_hooks::add(9u, SC_HOOK_TICK, 50, &simple_inc_cb, ctx->ran_count, nullptr);
    }

    ctx->in_cb = false;
    return SC_HOOK_CONTINUE;
}

static void test_hooks_reentrancy_and_deferred_destroy()
{
    modsdk_hooks::clear_all();

    ScHookHandle h_self = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_victim = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_added = SC_HOOK_HANDLE_INVALID;
    int ran_self = 0;
    int ran_victim = 0;
    int destroyed_during_cb = 0;
    int destroy_count = 0;
    int victim_destroy_count = 0;

    auto* self_ctx = new ReentrantCtx{};
    self_ctx->self_handle = &h_self;
    self_ctx->victim_handle = &h_victim;
    self_ctx->added_handle = &h_added;
    self_ctx->ran_count = &ran_self;
    self_ctx->destroyed_during_cb = &destroyed_during_cb;
    self_ctx->destroy_count = &destroy_count;
    self_ctx->add_new_hook = true;

    auto* victim_ctx = new ReentrantCtx{};
    victim_ctx->ran_count = &ran_victim;
    victim_ctx->destroy_count = &victim_destroy_count;

    h_self = modsdk_hooks::add(1u, SC_HOOK_TICK, -10, &reentrant_cb, self_ctx, &reentrant_destroy);
    h_victim = modsdk_hooks::add(2u, SC_HOOK_TICK, 10, &reentrant_cb, victim_ctx, &reentrant_destroy);

    ScEvTick ev{};
    ev.struct_size = sizeof(ev);
    CHECK(modsdk_hooks::dispatch(SC_HOOK_TICK, &ev) == SC_HOOK_CONTINUE);

    // Self ran once, was NOT destroyed mid-callback, WAS destroyed once dispatch finished.
    CHECK(ran_self == 1);
    CHECK(destroyed_during_cb == 0);
    CHECK(destroy_count == 1);
    // Victim was removed before its turn in the snapshot, so it never ran and was destroyed once.
    CHECK(ran_victim == 0);
    CHECK(victim_destroy_count == 1);
    // Newly added hook did NOT run in the first dispatch, DOES run in the second dispatch.
    CHECK(h_added != SC_HOOK_HANDLE_INVALID);
    CHECK(modsdk_hooks::dispatch(SC_HOOK_TICK, &ev) == SC_HOOK_CONTINUE);
    CHECK(ran_self == 2);

    modsdk_hooks::clear_all();
}

struct AttributionState {
    std::string outer_before;
    std::string inner_seen;
    std::string outer_after;
    std::string unregistered_seen;
    std::string after_self_clear;
    bool        nested_trigger = false;
};

static ScHookResult SC_CDECL inner_attr_cb(void* user, ScHookId /*id*/, void* /*ev*/)
{
    auto* st = static_cast<AttributionState*>(user);
    const char* cur = modsdk_hooks::active_callback_mod_id();
    st->inner_seen = cur ? cur : "<null>";
    return SC_HOOK_CONTINUE;
}

static ScHookResult SC_CDECL outer_attr_cb(void* user, ScHookId /*id*/, void* /*ev*/)
{
    auto* st = static_cast<AttributionState*>(user);
    const char* cur = modsdk_hooks::active_callback_mod_id();
    st->outer_before = cur ? cur : "<null>";

    if (st->nested_trigger) {
        ScEvSaveBefore nested{};
        nested.struct_size = sizeof(nested);
        modsdk_hooks::dispatch(SC_HOOK_SAVE_BEFORE, &nested);
    }

    // Even if our mod is cleared mid-callback, active_callback_mod_id() must stay valid (non-dangling)!
    modsdk_hooks::clear_mod(10u);
    const char* after_clear = modsdk_hooks::active_callback_mod_id();
    st->after_self_clear = after_clear ? after_clear : "<null>";

    const char* after = modsdk_hooks::active_callback_mod_id();
    st->outer_after = after ? after : "<null>";
    return SC_HOOK_CONTINUE;
}

static ScHookResult SC_CDECL unreg_attr_cb(void* user, ScHookId /*id*/, void* /*ev*/)
{
    auto* st = static_cast<AttributionState*>(user);
    const char* cur = modsdk_hooks::active_callback_mod_id();
    st->unregistered_seen = cur ? cur : "<null>";
    return SC_HOOK_CONTINUE;
}

static void test_crash_attribution()
{
    modsdk_hooks::clear_all();
    CHECK(modsdk_hooks::active_callback_mod_id() == nullptr);

    modsdk_hooks::set_mod_id(10u, "author.outer-mod");
    modsdk_hooks::set_mod_id(20u, "author.inner-mod");

    AttributionState st{};
    st.nested_trigger = true;

    modsdk_hooks::add(10u, SC_HOOK_WORLD_TICK, 0, &outer_attr_cb, &st, nullptr);
    modsdk_hooks::add(20u, SC_HOOK_SAVE_BEFORE, 0, &inner_attr_cb, &st, nullptr);
    modsdk_hooks::add(30u, SC_HOOK_SAVE_AFTER, 0, &unreg_attr_cb, &st, nullptr); // no mod_id set

    ScEvWorldTick wt{};
    wt.struct_size = sizeof(wt);
    modsdk_hooks::dispatch(SC_HOOK_WORLD_TICK, &wt);
    CHECK(modsdk_hooks::active_callback_mod_id() == nullptr);
    CHECK(st.outer_before == "author.outer-mod");
    CHECK(st.inner_seen == "author.inner-mod");
    CHECK(st.after_self_clear == "author.outer-mod");
    CHECK(st.outer_after == "author.outer-mod");

    ScEvSaveAfter sa{};
    sa.struct_size = sizeof(sa);
    modsdk_hooks::dispatch(SC_HOOK_SAVE_AFTER, &sa);
    CHECK(st.unregistered_seen == "unknown");
    CHECK(modsdk_hooks::active_callback_mod_id() == nullptr);

    modsdk_hooks::clear_all();
}

static void test_limit_guards_and_part_hints()
{
    modsdk_hooks::clear_all();

    // Vanilla defaults.
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_CITIES) == 10u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_COLONIES) == 3u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_PLANET_RADIUS_SCALE) == 100u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_CUSTOM_SPICES) == 6u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_GA_TEXT_BYTES) == 192u);

    // Mod 1 requests 16 cities (Civ-Insanity); Mod 2 requests 24 cities; Mod 3 requests absurd 9999 -> clamped to ceiling (256).
    CHECK(modsdk_hooks::limit_request(1u, SC_LIMIT_CITIES, 16u) == 16u);
    CHECK(modsdk_hooks::limit_request(2u, SC_LIMIT_CITIES, 24u) == 24u);
    CHECK(modsdk_hooks::limit_request(3u, SC_LIMIT_CITIES, 9999u) == modsdk_hooks::limit_ceiling(SC_LIMIT_CITIES));
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_CITIES) == 256u);

    // Colonies ceiling raised to 512 so requests above the baseline 64 take effect in spacecoop.cpp.
    CHECK(modsdk_hooks::limit_request(4u, SC_LIMIT_COLONIES, 128u) == 128u);
    CHECK(modsdk_hooks::limit_request(4u, SC_LIMIT_COLONIES, 9999u) == modsdk_hooks::limit_ceiling(SC_LIMIT_COLONIES));
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_COLONIES) == 512u);
    modsdk_hooks::limit_clear_for_mod(4u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_COLONIES) == 3u);

    // Unloading mod 3 drops back to mod 2's 24.
    modsdk_hooks::limit_clear_for_mod(3u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_CITIES) == 24u);

    // Passing 0 clears mod 2's override -> drops back to mod 1's 16.
    CHECK(modsdk_hooks::limit_request(2u, SC_LIMIT_CITIES, 0u) == 16u);

    // Unloading mod 1 restores vanilla default (10).
    modsdk_hooks::limit_clear_for_mod(1u);
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_CITIES) == 10u);

    // 8x planets & 40 custom spices.
    CHECK(modsdk_hooks::limit_request(5u, SC_LIMIT_PLANET_RADIUS_SCALE, 800u) == 800u);
    CHECK(modsdk_hooks::limit_request(5u, SC_LIMIT_CUSTOM_SPICES, 40u) == 40u);

    // Part fallback hints.
    CHECK(!modsdk_hooks::part_hint_has_any());
    ScPartFallbackHint out{};
    CHECK(!modsdk_hooks::part_hint_lookup(ScResourceKey{0x1234u, 0x00B1B104u, 0x40626200u}, &out));

    // Register wildcard hint (type=0, group=0) from mod 1 and exact hint from mod 2.
    ScPartFallbackHint wild{};
    wild.struct_size = sizeof(wild);
    wild.flags = SC_PART_HINT_INVISIBLE | SC_PART_HINT_OMIT_ON_FALLBACK;
    wild.part_key = ScResourceKey{0x1234u, 0u, 0u};
    CHECK(modsdk_hooks::part_hint_add(1u, wild));
    CHECK(modsdk_hooks::part_hint_has_any());

    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x1234u, 0x00B1B104u, 0x40626200u}, &out));
    CHECK((out.flags & SC_PART_HINT_OMIT_ON_FALLBACK) != 0u);

    // Exact match takes precedence over wildcard.
    ScPartFallbackHint exact{};
    exact.struct_size = sizeof(exact);
    exact.flags = SC_PART_HINT_ABILITY_BEARING;
    exact.part_key = ScResourceKey{0x1234u, 0x00B1B104u, 0x40626200u};
    exact.fallback_key = ScResourceKey{0x9999u, 0x00B1B104u, 0x40626200u};
    CHECK(modsdk_hooks::part_hint_add(2u, exact));

    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x1234u, 0x00B1B104u, 0x40626200u}, &out));
    CHECK(out.fallback_key.instance == 0x9999u);
    CHECK(out.flags == SC_PART_HINT_ABILITY_BEARING);

    // Clearing mod 2 falls back to mod 1's wildcard.
    modsdk_hooks::part_hint_clear_for_mod(2u);
    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x1234u, 0x00B1B104u, 0x40626200u}, &out));
    CHECK((out.flags & SC_PART_HINT_OMIT_ON_FALLBACK) != 0u);

    modsdk_hooks::clear_mod(1u);
    CHECK(!modsdk_hooks::part_hint_has_any());

    // Native-first hint priority: a late-registering native SDK mod's hint MUST beat
    // sporecoop.compathub's hint even when sporecoop.compathub registered first (exact OR wildcard).
    modsdk_hooks::set_mod_id(10u, "sporecoop.compathub");
    modsdk_hooks::set_mod_id(20u, "davo.dark-injection");

    ScPartFallbackHint hub_exact{};
    hub_exact.struct_size = sizeof(hub_exact);
    hub_exact.flags = SC_PART_HINT_INVISIBLE | SC_PART_HINT_OMIT_ON_FALLBACK;
    hub_exact.part_key = ScResourceKey{0x04A3F110u, 0x00B1B104u, 0x40626000u};
    CHECK(modsdk_hooks::part_hint_add(10u, hub_exact));

    ScPartFallbackHint hub_wild{};
    hub_wild.struct_size = sizeof(hub_wild);
    hub_wild.flags = SC_PART_HINT_EFFECT | SC_PART_HINT_OMIT_ON_FALLBACK;
    hub_wild.part_key = ScResourceKey{0x04A3F110u, 0u, 0x40626000u};
    CHECK(modsdk_hooks::part_hint_add(10u, hub_wild));

    // Before native mod registers, CompatHub exact hint resolves.
    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x04A3F110u, 0x00B1B104u, 0x40626000u}, &out));
    CHECK(out.flags == (SC_PART_HINT_INVISIBLE | SC_PART_HINT_OMIT_ON_FALLBACK));

    // Native mod registers wildcard hint AFTER CompatHub -> native wildcard beats CompatHub exact!
    ScPartFallbackHint native_wild{};
    native_wild.struct_size = sizeof(native_wild);
    native_wild.flags = SC_PART_HINT_ABILITY_BEARING;
    native_wild.part_key = ScResourceKey{0x04A3F110u, 0u, 0x40626000u};
    native_wild.fallback_key = ScResourceKey{0x55551111u, 0x00B1B104u, 0x40626000u};
    CHECK(modsdk_hooks::part_hint_add(20u, native_wild));

    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x04A3F110u, 0x00B1B104u, 0x40626000u}, &out));
    CHECK(out.flags == SC_PART_HINT_ABILITY_BEARING);
    CHECK(out.fallback_key.instance == 0x55551111u);

    // Native exact beats native wildcard and CompatHub exact.
    ScPartFallbackHint native_exact{};
    native_exact.struct_size = sizeof(native_exact);
    native_exact.flags = SC_PART_HINT_CUSTOM_SHADER;
    native_exact.part_key = ScResourceKey{0x04A3F110u, 0x00B1B104u, 0x40626000u};
    native_exact.fallback_key = ScResourceKey{0x66662222u, 0x00B1B104u, 0x40626000u};
    CHECK(modsdk_hooks::part_hint_add(20u, native_exact));

    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x04A3F110u, 0x00B1B104u, 0x40626000u}, &out));
    CHECK(out.flags == SC_PART_HINT_CUSTOM_SHADER);
    CHECK(out.fallback_key.instance == 0x66662222u);

    // Unloading native mod falls back cleanly to CompatHub's hint.
    modsdk_hooks::clear_mod(20u);
    CHECK(modsdk_hooks::part_hint_lookup(ScResourceKey{0x04A3F110u, 0x00B1B104u, 0x40626000u}, &out));
    CHECK(out.flags == (SC_PART_HINT_INVISIBLE | SC_PART_HINT_OMIT_ON_FALLBACK));

    modsdk_hooks::clear_all();
}

// =========================================================================
// 4. sporecoop_mod.hpp C++17 Wrapper RAII Tests
// =========================================================================

struct MockHost {
    ScModApi api{};
    uint32_t next_mod = 100u;
    uint32_t next_ch = 1u;
    uint32_t next_hk = 1u;
    uint32_t next_sub = 1u;
    int      registered_mods = 0;
    int      active_channels = 0;
    int      active_hotkeys = 0;
    int      active_subs = 0;
    int      broadcast_count = 0;
    uint16_t last_opcode = 0;
    std::vector<uint8_t> last_payload;

    struct ChState {
        ScNetRecvFn fn = nullptr;
        void*       user = nullptr;
        ScDestroyFn destroy = nullptr;
    };
    std::map<ScChannelId, ChState> channels;

    struct OptState {
        std::string              key;
        uint32_t                 kind = 0;
        int32_t                  val = 0;
        uint8_t                  host_synced = 0;
        std::vector<std::string> choices;
        ScOptionChangedFn        cb = nullptr;
        void*                    user = nullptr;
        ScDestroyFn              destroy = nullptr;
    };
    std::map<std::string, OptState> options;

    struct TaskItem {
        ScTaskFn    fn = nullptr;
        ScDestroyFn destroy = nullptr;
        void*       user = nullptr;
    };
    std::vector<TaskItem> outside_tasks;

    struct HkState {
        std::string action;
        ScHotkeyFn  fn = nullptr;
        void*       user = nullptr;
        ScDestroyFn destroy = nullptr;
    };
    std::map<ScHotkeyHandle, HkState> hotkeys;

    struct SubState {
        ScSyncKvFn  kv_fn = nullptr;
        void*       user = nullptr;
        ScDestroyFn destroy = nullptr;
    };
    std::map<ScSubHandle, SubState> subs;

    std::string player_key = "s:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"; // >64 bytes to test growth!
    std::map<std::string, std::vector<uint8_t>> world_store;

    // SDK v1.1 mock stores and callbacks
    uint64_t next_blob_hash = 0xB10B000000000001ull;
    uint64_t next_wobj_sub = 1ull;
    uint64_t next_sidecar_sub = 1ull;
    int active_wobj_subs = 0;
    int active_sidecar_subs = 0;
    std::map<uint64_t, std::vector<uint8_t>> blobs;
    std::map<std::string, std::vector<uint8_t>> world_files;
    std::map<uint32_t, ScPuppetExtState> puppet_exts;

    struct BlobReqItem {
        uint32_t         peer_id = 0u;
        uint64_t         hash = 0ull;
        ScBlobCallbackFn cb = nullptr;
        void*            user = nullptr;
        ScDestroyFn      destroy = nullptr;
    };
    std::vector<BlobReqItem> blob_reqs;

    struct WobjEntry {
        ScWorldObjectState   state{};
        std::vector<uint8_t> custom;
    };
    std::map<uint64_t, WobjEntry> world_objs;

    struct WobjSubState {
        ScWorldObjCallbackFn cb = nullptr;
        void*                user = nullptr;
        ScDestroyFn          destroy = nullptr;
    };
    std::map<uint64_t, WobjSubState> wobj_subs;

    struct SidecarEntry {
        ScCreationSidecarInfo info{};
        std::vector<uint8_t>  meta;
    };
    std::map<std::pair<uint32_t, uint32_t>, SidecarEntry> sidecars;

    struct SidecarSubState {
        ScCreationSidecarCallbackFn cb = nullptr;
        void*                       user = nullptr;
        ScDestroyFn                 destroy = nullptr;
    };
    std::map<uint64_t, SidecarSubState> sidecar_subs;

    static MockHost*& current()
    {
        static MockHost* p = nullptr;
        return p;
    }

    MockHost()
    {
        current() = this;
        api.abi_version = SC_MOD_ABI_VERSION;
        api.struct_size = static_cast<uint32_t>(sizeof(ScModApi));
        api.register_mod = [](const ScModInfo* info, const ScModDescriptor*, ScModHandle* out) -> int32_t {
            if (!info || !out) return SC_ERR_INVALID_ARG;
            auto* h = current();
            *out = h->next_mod++;
            h->registered_mods++;
            modsdk_hooks::set_mod_id(*out, info->id);
            return SC_OK;
        };
        api.unregister_mod = [](ScModHandle self) -> int32_t {
            auto* h = current();
            h->registered_mods--;
            modsdk_hooks::clear_mod(self);
            return SC_OK;
        };
        api.is_host = []() -> uint8_t { return 1u; };
        api.is_solo = []() -> uint8_t { return 0u; };
        api.current_stage = []() -> uint32_t { return SC_STAGE_CREATURE; };
        api.get_local_player_key = [](char* buf, uint32_t cap) -> int32_t {
            const auto& k = current()->player_key;
            if (buf && cap > k.size()) {
                std::memcpy(buf, k.data(), k.size() + 1u);
            }
            return static_cast<int32_t>(k.size());
        };
        api.hook_add = [](ScModHandle self, ScHookId id, int32_t prio, ScHookFn fn, void* user, ScDestroyFn d) -> ScHookHandle {
            return modsdk_hooks::add(self, id, prio, fn, user, d);
        };
        api.hook_remove = [](ScHookHandle h) -> uint8_t {
            return modsdk_hooks::remove(h) ? 1u : 0u;
        };
        api.net_register_channel = [](ScModHandle, const char*, uint32_t, ScChannelId* out) -> int32_t {
            auto* h = current();
            *out = h->next_ch++;
            h->channels[*out] = ChState{};
            h->active_channels++;
            return SC_OK;
        };
        api.net_unregister_channel = [](ScModHandle, ScChannelId ch) -> int32_t {
            auto* h = current();
            auto it = h->channels.find(ch);
            if (it == h->channels.end()) return SC_ERR_NOT_FOUND;
            auto d = it->second.destroy;
            auto u = it->second.user;
            h->channels.erase(it);
            h->active_channels--;
            if (d) d(u);
            return SC_OK;
        };
        api.net_set_handler = [](ScModHandle, ScChannelId ch, ScNetRecvFn fn, void* user, ScDestroyFn d) -> int32_t {
            auto* h = current();
            auto it = h->channels.find(ch);
            if (it == h->channels.end()) return SC_ERR_NOT_FOUND;
            if (it->second.destroy) it->second.destroy(it->second.user);
            it->second = ChState{fn, user, d};
            return SC_OK;
        };
        api.net_broadcast = [](ScModHandle, ScChannelId, uint16_t opcode, const void* data, uint32_t len, uint32_t) -> int32_t {
            auto* h = current();
            h->broadcast_count++;
            h->last_opcode = opcode;
            const auto* bytes = static_cast<const uint8_t*>(data);
            h->last_payload.assign(bytes, bytes + len);
            return SC_OK;
        };
        api.limit_guard_request = [](ScModHandle self, ScLimitKind kind, uint32_t req, uint32_t* out) -> int32_t {
            uint32_t eff = modsdk_hooks::limit_request(self, kind, req);
            if (out) *out = eff;
            return SC_OK;
        };
        api.store_put_world = [](ScModHandle, const char* key, const void* data, uint32_t len) -> int32_t {
            const auto* b = static_cast<const uint8_t*>(data);
            current()->world_store[key] = std::vector<uint8_t>(b, b + len);
            return SC_OK;
        };
        api.store_get_world = [](ScModHandle, const char* key, void* buf, uint32_t cap, uint32_t* out_len) -> int32_t {
            auto& st = current()->world_store;
            auto it = st.find(key);
            if (it == st.end()) return SC_ERR_NOT_FOUND;
            if (out_len) *out_len = static_cast<uint32_t>(it->second.size());
            if (cap < it->second.size()) return SC_ERR_BUFFER_TOO_SMALL;
            if (!it->second.empty()) std::memcpy(buf, it->second.data(), it->second.size());
            return SC_OK;
        };
        api.ui_register_option = [](ScModHandle, const ScModOptionDef* def, ScOptionChangedFn cb, void* user, ScDestroyFn d) -> int32_t {
            OptState os{};
            os.key = def->key;
            os.kind = def->kind;
            os.val = def->default_val;
            os.host_synced = def->host_synced;
            for (uint32_t i = 0; i < def->choice_count; ++i)
                os.choices.emplace_back(def->choice_labels[i]);
            os.cb = cb;
            os.user = user;
            os.destroy = d;
            current()->options[os.key] = std::move(os);
            return SC_OK;
        };
        api.input_register_hotkey = [](ScModHandle, const char* action, uint32_t, uint32_t,
                                       ScHotkeyFn fn, void* user, ScDestroyFn d, ScHotkeyHandle* out) -> int32_t {
            auto* h = current();
            *out = h->next_hk++;
            h->hotkeys[*out] = HkState{action, fn, user, d};
            h->active_hotkeys++;
            return SC_OK;
        };
        api.input_unregister_hotkey = [](ScHotkeyHandle hk) -> int32_t {
            auto* h = current();
            auto it = h->hotkeys.find(hk);
            if (it == h->hotkeys.end()) return SC_ERR_NOT_FOUND;
            auto d = it->second.destroy;
            auto u = it->second.user;
            h->hotkeys.erase(it);
            h->active_hotkeys--;
            if (d) d(u);
            return SC_OK;
        };
        api.sync_kv_subscribe = [](ScModHandle, const char*, ScSyncKvFn fn, void* user, ScDestroyFn d, ScSubHandle* out) -> int32_t {
            auto* h = current();
            *out = h->next_sub++;
            h->subs[*out] = SubState{fn, user, d};
            h->active_subs++;
            return SC_OK;
        };
        api.sync_kv_unsubscribe = [](ScSubHandle s) -> int32_t {
            auto* h = current();
            auto it = h->subs.find(s);
            if (it == h->subs.end()) return SC_ERR_NOT_FOUND;
            auto d = it->second.destroy;
            auto u = it->second.user;
            h->subs.erase(it);
            h->active_subs--;
            if (d) d(u);
            return SC_OK;
        };
        api.run_outside_frame = [](ScModHandle, ScTaskFn fn, ScDestroyFn d, void* user) -> int32_t {
            current()->outside_tasks.push_back(TaskItem{fn, d, user});
            return SC_OK;
        };

        // SDK v1.1 mock implementations
        api.blob_publish = [](ScModHandle, const uint8_t* bytes, uint32_t len, uint32_t, uint64_t* out_hash) -> int32_t {
            if (!out_hash) return SC_ERR_INVALID_ARG;
            if (len > SC_BLOB_MAX_BYTES) return SC_ERR_TOO_LARGE;
            auto* h = current();
            uint64_t hash = h->next_blob_hash++;
            h->blobs[hash] = (bytes && len) ? std::vector<uint8_t>(bytes, bytes + len) : std::vector<uint8_t>{};
            *out_hash = hash;
            return SC_OK;
        };
        api.blob_request = [](ScModHandle, uint32_t peer_id, uint64_t hash, ScBlobCallbackFn cb, void* user, ScDestroyFn d) -> int32_t {
            if (!cb) return SC_ERR_INVALID_ARG;
            current()->blob_reqs.push_back(BlobReqItem{peer_id, hash, cb, user, d});
            return SC_OK;
        };
        api.blob_has = [](ScModHandle, uint64_t hash) -> uint8_t {
            return current()->blobs.count(hash) ? 1u : 0u;
        };
        api.blob_read = [](ScModHandle, uint64_t hash, uint8_t* out_buf, uint32_t cap, uint32_t* out_len) -> int32_t {
            auto& m = current()->blobs;
            auto it = m.find(hash);
            if (it == m.end()) return SC_ERR_NOT_FOUND;
            if (out_len) *out_len = static_cast<uint32_t>(it->second.size());
            if (cap < it->second.size()) return SC_ERR_BUFFER_TOO_SMALL;
            if (!it->second.empty()) std::memcpy(out_buf, it->second.data(), it->second.size());
            return SC_OK;
        };
        api.world_file_put = [](ScModHandle, const char* key, const uint8_t* bytes, uint32_t len) -> int32_t {
            if (!key) return SC_ERR_INVALID_ARG;
            if (len > SC_WORLD_FILE_MAX_BYTES) return SC_ERR_TOO_LARGE;
            current()->world_files[key] = (bytes && len) ? std::vector<uint8_t>(bytes, bytes + len) : std::vector<uint8_t>{};
            return SC_OK;
        };
        api.world_file_get = [](ScModHandle, const char* key, uint8_t* out_buf, uint32_t cap, uint32_t* out_len) -> int32_t {
            if (!key) return SC_ERR_INVALID_ARG;
            auto& m = current()->world_files;
            auto it = m.find(key);
            if (it == m.end()) return SC_ERR_NOT_FOUND;
            if (out_len) *out_len = static_cast<uint32_t>(it->second.size());
            if (cap < it->second.size()) return SC_ERR_BUFFER_TOO_SMALL;
            if (!it->second.empty()) std::memcpy(out_buf, it->second.data(), it->second.size());
            return SC_OK;
        };
        api.world_file_delete = [](ScModHandle, const char* key) -> int32_t {
            if (!key) return SC_ERR_INVALID_ARG;
            return current()->world_files.erase(key) ? SC_OK : SC_ERR_NOT_FOUND;
        };
        api.puppet_set_local_ext = [](ScModHandle, uint32_t flags, float f0, float f1, float f2) -> int32_t {
            auto& pe = current()->puppet_exts[0u];
            pe.struct_size = static_cast<uint32_t>(sizeof(pe));
            pe.peer_id = 0u;
            pe.custom_flags = flags;
            pe.seq++;
            pe.ext_f[0] = f0;
            pe.ext_f[1] = f1;
            pe.ext_f[2] = f2;
            pe.valid = 1u;
            return SC_OK;
        };
        api.puppet_get_peer_ext = [](ScModHandle, uint32_t peer_id, ScPuppetExtState* out_ext) -> int32_t {
            if (!out_ext) return SC_ERR_INVALID_ARG;
            auto& m = current()->puppet_exts;
            auto it = m.find(peer_id);
            if (it == m.end()) return SC_ERR_NOT_FOUND;
            *out_ext = it->second;
            return SC_OK;
        };
        api.world_obj_upsert = [](ScModHandle, const ScWorldObjectState* st, const uint8_t* custom, uint32_t len) -> int32_t {
            if (!st) return SC_ERR_INVALID_ARG;
            if (len > SC_WOBJ_MAX_CUSTOM_BYTES) return SC_ERR_TOO_LARGE;
            auto* h = current();
            const bool existed = h->world_objs.count(st->obj_id) != 0u;
            WobjEntry e{};
            e.state = *st;
            e.state.custom_len = len;
            if (custom && len) e.custom.assign(custom, custom + len);
            h->world_objs[st->obj_id] = e;
            for (auto& [id, sub] : h->wobj_subs) {
                if (sub.cb)
                    sub.cb(sub.user, existed ? SC_WOBJ_UPDATE : SC_WOBJ_SPAWN, &e.state,
                           e.custom.empty() ? nullptr : e.custom.data(), len);
            }
            return SC_OK;
        };
        api.world_obj_remove = [](ScModHandle, uint64_t obj_id) -> int32_t {
            auto* h = current();
            auto it = h->world_objs.find(obj_id);
            if (it == h->world_objs.end()) return SC_ERR_NOT_FOUND;
            ScWorldObjectState copy = it->second.state;
            h->world_objs.erase(it);
            for (auto& [id, sub] : h->wobj_subs) {
                if (sub.cb)
                    sub.cb(sub.user, SC_WOBJ_REMOVE, &copy, nullptr, 0u);
            }
            return SC_OK;
        };
        api.world_obj_get = [](ScModHandle, uint64_t obj_id, ScWorldObjectState* out_st,
                               uint8_t* out_custom, uint32_t cap, uint32_t* out_len) -> int32_t {
            auto& m = current()->world_objs;
            auto it = m.find(obj_id);
            if (it == m.end()) return SC_ERR_NOT_FOUND;
            if (out_st) *out_st = it->second.state;
            if (out_len) *out_len = static_cast<uint32_t>(it->second.custom.size());
            if (cap < it->second.custom.size()) return SC_ERR_BUFFER_TOO_SMALL;
            if (out_custom && !it->second.custom.empty())
                std::memcpy(out_custom, it->second.custom.data(), it->second.custom.size());
            return SC_OK;
        };
        api.world_obj_list = [](ScModHandle, uint32_t planet_id, uint64_t* out_ids, uint32_t cap, uint32_t* out_cnt) -> int32_t {
            std::vector<uint64_t> matched;
            for (const auto& [id, e] : current()->world_objs) {
                if (planet_id == 0u || e.state.planet_id == planet_id)
                    matched.push_back(id);
            }
            if (out_cnt) *out_cnt = static_cast<uint32_t>(matched.size());
            if (cap < matched.size()) return SC_ERR_BUFFER_TOO_SMALL;
            for (size_t i = 0; i < matched.size(); ++i)
                out_ids[i] = matched[i];
            return SC_OK;
        };
        api.world_obj_subscribe = [](ScModHandle, ScWorldObjCallbackFn cb, void* user, ScDestroyFn d) -> uint64_t {
            if (!cb) return SC_WOBJ_SUB_INVALID;
            auto* h = current();
            uint64_t id = h->next_wobj_sub++;
            h->wobj_subs[id] = WobjSubState{cb, user, d};
            h->active_wobj_subs++;
            return id;
        };
        api.world_obj_unsubscribe = [](ScModHandle, uint64_t sub_handle) -> int32_t {
            auto* h = current();
            auto it = h->wobj_subs.find(sub_handle);
            if (it == h->wobj_subs.end()) return SC_ERR_NOT_FOUND;
            auto d = it->second.destroy;
            auto u = it->second.user;
            h->wobj_subs.erase(it);
            h->active_wobj_subs--;
            if (d) d(u);
            return SC_OK;
        };
        api.creation_sidecar_set = [](ScModHandle, const ScResourceKey* key, uint64_t blob_hash,
                                      const uint8_t* meta, uint32_t meta_len) -> int32_t {
            if (!key) return SC_ERR_INVALID_ARG;
            if (meta_len > SC_SIDECAR_MAX_META_BYTES) return SC_ERR_TOO_LARGE;
            auto* h = current();
            SidecarEntry e{};
            e.info.struct_size = static_cast<uint32_t>(sizeof(e.info));
            e.info.mod_id_hash = 0x12345678u;
            e.info.creation_key = *key;
            e.info.blob_hash64 = blob_hash;
            e.info.owner_peer = 0u;
            e.info.meta_len = meta_len;
            if (meta && meta_len) e.meta.assign(meta, meta + meta_len);
            h->sidecars[{key->instance, key->group}] = e;
            for (auto& [id, sub] : h->sidecar_subs) {
                if (sub.cb)
                    sub.cb(sub.user, &e.info, e.meta.empty() ? nullptr : e.meta.data(), meta_len);
            }
            return SC_OK;
        };
        api.creation_sidecar_get = [](ScModHandle, const ScResourceKey* key, ScCreationSidecarInfo* out_info,
                                      uint8_t* out_meta, uint32_t cap, uint32_t* out_len) -> int32_t {
            if (!key) return SC_ERR_INVALID_ARG;
            auto& m = current()->sidecars;
            auto it = m.find({key->instance, key->group});
            if (it == m.end()) return SC_ERR_NOT_FOUND;
            if (out_info) *out_info = it->second.info;
            if (out_len) *out_len = static_cast<uint32_t>(it->second.meta.size());
            if (cap < it->second.meta.size()) return SC_ERR_BUFFER_TOO_SMALL;
            if (out_meta && !it->second.meta.empty())
                std::memcpy(out_meta, it->second.meta.data(), it->second.meta.size());
            return SC_OK;
        };
        api.creation_sidecar_subscribe = [](ScModHandle, ScCreationSidecarCallbackFn cb, void* user, ScDestroyFn d) -> uint64_t {
            if (!cb) return SC_SIDECAR_SUB_INVALID;
            auto* h = current();
            uint64_t id = h->next_sidecar_sub++;
            h->sidecar_subs[id] = SidecarSubState{cb, user, d};
            h->active_sidecar_subs++;
            return id;
        };
        api.creation_sidecar_unsubscribe = [](ScModHandle, uint64_t sub_handle) -> int32_t {
            auto* h = current();
            auto it = h->sidecar_subs.find(sub_handle);
            if (it == h->sidecar_subs.end()) return SC_ERR_NOT_FOUND;
            auto d = it->second.destroy;
            auto u = it->second.user;
            h->sidecar_subs.erase(it);
            h->active_sidecar_subs--;
            if (d) d(u);
            return SC_OK;
        };
        api.d3d_inside_overlay = []() -> uint8_t {
            return modsdk_hooks::is_d3d_inside_overlay() ? 1u : 0u;
        };
    }

    ~MockHost()
    {
        for (auto& [k, opt] : options) {
            if (opt.destroy) opt.destroy(opt.user);
        }
        for (auto& t : outside_tasks) {
            if (t.destroy) t.destroy(t.user);
        }
        for (auto& b : blob_reqs) {
            if (b.destroy) b.destroy(b.user);
        }
        current() = nullptr;
    }
};

struct TestPayload {
    uint32_t act;
    uint32_t flags;
};

class SampleNativeMod : public sc::ModBase {
public:
    int tick_hits = 0;

    bool on_init() override
    {
        return track_hook<ScEvTick>([this](ScEvTick&) { tick_hits++; });
    }

    sc::ScopedChannel& open_and_track(const char* name)
    {
        return track_channel(bridge().open_channel(name, SC_NET_CH_RELIABLE));
    }
};

static void test_cpp_wrapper_raii()
{
    modsdk_hooks::clear_all();
    MockHost host;

    int hook_lambda_destroyed = 0;
    int chan_lambda_destroyed = 0;
    int hk_lambda_destroyed = 0;
    int sub_lambda_destroyed = 0;
    int task_ran = 0;
    int task_destroyed = 0;
    int opt_changed_val = -1;
    uint32_t received_act = 0;

    struct LifeTracker {
        int* counter;
        explicit LifeTracker(int* c) : counter(c) {}
        LifeTracker(const LifeTracker&) = delete;
        LifeTracker& operator=(const LifeTracker&) = delete;
        ~LifeTracker() { if (counter) (*counter)++; }
    };

    {
        sc::Bridge bridge(&host.api, SC_MOD_HANDLE_INVALID, false);
        ScModInfo info{};
        info.abi_version = SC_MOD_ABI_VERSION;
        info.struct_size = sizeof(info);
        info.id = "demo.cpp-wrapper";
        info.name = "Demo Wrapper";
        info.version = "1.0.0";
        info.kind = SC_MOD_KIND_MODAPI_BRIDGE;
        info.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
        CHECK(bridge.register_mod(info) == SC_OK);
        CHECK(bridge.registered());
        CHECK(host.registered_mods == 1);
        CHECK(bridge.is_host() && !bridge.is_solo() && bridge.is_authoritative());
        CHECK(bridge.stage() == SC_STAGE_CREATURE);

        // Dynamic buffer-growth test (>64 byte player key).
        CHECK(bridge.local_player_key() == host.player_key);

        // World store >256 byte buffer-growth test.
        std::vector<uint8_t> big_blob(400u, 0x5Au);
        CHECK(bridge.store_put_world("state", big_blob.data(), static_cast<uint32_t>(big_blob.size())) == SC_OK);
        std::vector<uint8_t> read_back;
        CHECK(bridge.store_get_world_bytes("state", read_back));
        CHECK(read_back == big_blob);

        // Type-safe ScopedHook with both ScHookResult and void lambdas + move semantics.
        auto tracker = std::make_shared<LifeTracker>(&hook_lambda_destroyed);
        sc::ScopedHook h1 = bridge.on<ScEvCreatureDamage>(
            [t = std::move(tracker)](ScEvCreatureDamage& ev) -> ScHookResult {
                ev.damage *= 2.0f;
                return SC_HOOK_MODIFIED;
            },
            -10);
        sc::ScopedHook h2 = std::move(h1);
        CHECK(!h1.valid() && h2.valid());

        ScEvCreatureDamage ev{};
        ev.struct_size = sizeof(ev);
        ev.damage = 12.0f;
        CHECK(modsdk_hooks::dispatch(SC_HOOK_CREATURE_DAMAGE, &ev) == SC_HOOK_MODIFIED);
        CHECK(ev.damage == 24.0f);

        // ScopedChannel + broadcast_pod + handler dispatch.
        sc::ScopedChannel ch = bridge.open_channel("checkpoints", SC_NET_CH_RELIABLE);
        CHECK(ch.valid() && host.active_channels == 1);
        auto ch_life = std::make_shared<LifeTracker>(&chan_lambda_destroyed);
        CHECK(ch.set_handler([&received_act, t = std::move(ch_life)](
                                 uint32_t, ScChannelId, uint16_t opcode, const uint8_t* data, uint32_t len, uint32_t) {
            if (opcode == 7u && len == sizeof(TestPayload)) {
                TestPayload p{};
                std::memcpy(&p, data, sizeof(p));
                received_act = p.act;
            }
        }) == SC_OK);

        CHECK(ch.broadcast_pod(7u, TestPayload{3u, 1u}) == SC_OK);
        CHECK(host.broadcast_count == 1 && host.last_opcode == 7u);
        auto& st = host.channels[ch.id()];
        st.fn(st.user, 0u, ch.id(), host.last_opcode, host.last_payload.data(),
              static_cast<uint32_t>(host.last_payload.size()), 0u);
        CHECK(received_act == 3u);

        // OptionBuilder (choice + host_synced + callback).
        CHECK(sc::OptionBuilder::choice("difficulty", "Difficulty", {"Normal", "Hard", "Insane"}, 1)
                  .tooltip("Scales enemy damage.")
                  .host_synced(true)
                  .register_with(bridge, [&opt_changed_val](std::string_view key, int32_t val) {
                      if (key == "difficulty")
                          opt_changed_val = val;
                  }) == SC_OK);
        CHECK(host.options.count("difficulty") == 1u);
        CHECK(host.options["difficulty"].host_synced == 1u);
        CHECK(host.options["difficulty"].choices.size() == 3u);
        auto& opt = host.options["difficulty"];
        opt.cb(opt.user, "difficulty", 2);
        CHECK(opt_changed_val == 2);

        // ScopedHotkey & ScopedSub RAII.
        auto hk_life = std::make_shared<LifeTracker>(&hk_lambda_destroyed);
        sc::ScopedHotkey hk = bridge.register_hotkey("toggle_stack", 0x54u, SC_KEYMOD_CTRL,
                                                     [t = std::move(hk_life)](std::string_view) {});
        CHECK(hk.valid() && host.active_hotkeys == 1);

        auto sub_life = std::make_shared<LifeTracker>(&sub_lambda_destroyed);
        sc::ScopedSub sub = bridge.subscribe_sync_kv("cfg.",
                                                     [t = std::move(sub_life)](std::string_view, const uint8_t*, uint32_t, uint32_t) {});
        CHECK(sub.valid() && host.active_subs == 1);

        // Limit guard request through Bridge.
        CHECK(bridge.request_limit(SC_LIMIT_COLONIES, 12u) == 12u);
        CHECK(modsdk_hooks::limit_effective(SC_LIMIT_COLONIES) == 12u);

        // post_outside_frame ownership (one executed, one dropped on MockHost dtor).
        auto t_life1 = std::make_shared<LifeTracker>(&task_destroyed);
        CHECK(bridge.post_outside_frame([&task_ran, t = std::move(t_life1)]() { task_ran++; }));
        auto t_life2 = std::make_shared<LifeTracker>(&task_destroyed);
        CHECK(bridge.post_outside_frame([&task_ran, t = std::move(t_life2)]() { task_ran++; }));

        // Execute first task and destroy it.
        auto t0 = host.outside_tasks.front();
        host.outside_tasks.erase(host.outside_tasks.begin());
        t0.fn(t0.user);
        t0.destroy(t0.user);
        CHECK(task_ran == 1 && task_destroyed == 1);

        // ModBase attach / detach test + P2-1 deque pointer stability across multiple channels.
        SampleNativeMod mod;
        CHECK(mod.attach(&host.api, 777u));
        sc::ScopedChannel* first_ch = nullptr;
        for (int i = 0; i < 10; i++) {
            std::string cname = "ch_" + std::to_string(i);
            sc::ScopedChannel& ref = mod.open_and_track(cname.c_str());
            CHECK(ref.valid());
            if (i == 0)
                first_ch = &ref;
        }
        CHECK(first_ch != nullptr && first_ch->valid());
        const ScChannelId first_id = first_ch->id();
        CHECK(first_id != 0u);
        ScEvTick tev{};
        tev.struct_size = sizeof(tev);
        modsdk_hooks::dispatch(SC_HOOK_TICK, &tev);
        CHECK(mod.tick_hits == 1);
        mod.detach();
        CHECK(!modsdk_hooks::has_hooks(SC_HOOK_TICK));
    }

    // All RAII wrappers & bridge registration cleaned up automatically on scope exit!
    CHECK(host.registered_mods == 0);
    CHECK(host.active_channels == 0);
    CHECK(host.active_hotkeys == 0);
    CHECK(host.active_subs == 0);
    CHECK(hook_lambda_destroyed == 1);
    CHECK(chan_lambda_destroyed == 1);
    CHECK(hk_lambda_destroyed == 1);
    CHECK(sub_lambda_destroyed == 1);
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_CREATURE_DAMAGE));
    CHECK(modsdk_hooks::limit_effective(SC_LIMIT_COLONIES) == 3u);

    // Remaining queued task destroyed when MockHost cleans up (verify after inner scope).
    {
        auto remaining = std::move(host.outside_tasks);
        for (auto& t : remaining) {
            if (t.destroy) t.destroy(t.user);
        }
    }
    CHECK(task_ran == 1 && task_destroyed == 2);
    modsdk_hooks::clear_all();
}

static void test_hooks_authority_netid_and_invalid_owner()
{
    modsdk_hooks::clear_all();

    // P0-4: Reject SC_MOD_HANDLE_INVALID in modsdk_hooks::add.
    int dummy = 0;
    CHECK(modsdk_hooks::add(SC_MOD_HANDLE_INVALID, SC_HOOK_TICK, 0, &simple_inc_cb, &dummy, nullptr) ==
          SC_HOOK_HANDLE_INVALID);
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_TICK));

    // P0-8: Atomic session authority & local peer ID.
    CHECK(!modsdk_hooks::is_host_now()); // Solo default: is_host == false (authoritative via is_solo)
    CHECK(modsdk_hooks::session_role_now() == SC_ROLE_SOLO);
    CHECK(modsdk_hooks::event_peer_id_now() == SC_PEER_HOST);

    modsdk_hooks::set_session_authority(SC_ROLE_GUEST, 3u);
    CHECK(!modsdk_hooks::is_host_now());
    CHECK(modsdk_hooks::local_peer_id_now() == 3u);
    CHECK(modsdk_hooks::event_peer_id_now() == 3u);

    modsdk_hooks::set_session_authority(SC_ROLE_HOST, 0u);
    CHECK(modsdk_hooks::is_host_now());
    CHECK(modsdk_hooks::event_peer_id_now() == 0u);

    // P0-8: Net-ID lookup bridge defaults to 0xFFFFFFFFu and delegates when installed.
    CHECK(modsdk_hooks::net_id_of(reinterpret_cast<void*>(0x1234u)) == 0xFFFFFFFFu);
    modsdk_hooks::set_net_id_lookup([](void* raw) -> uint32_t {
        return raw == reinterpret_cast<void*>(0x1234u) ? 42u : 0xFFFFFFFFu;
    });
    CHECK(modsdk_hooks::net_id_of(reinterpret_cast<void*>(0x1234u)) == 42u);
    CHECK(modsdk_hooks::net_id_of(nullptr) == 0xFFFFFFFFu);

    // P1-2: Entity despawn notification callback bridge.
    static uint32_t s_despawned_id = 0u;
    s_despawned_id = 0u;
    modsdk_hooks::set_entity_despawn_cb([](uint32_t nid) { s_despawned_id = nid; });
    modsdk_hooks::notify_entity_despawn(42u);
    CHECK(s_despawned_id == 42u);

    modsdk_hooks::clear_all();
    CHECK(!modsdk_hooks::is_host_now());
    CHECK(modsdk_hooks::session_role_now() == SC_ROLE_SOLO);
    CHECK(modsdk_hooks::net_id_of(reinterpret_cast<void*>(0x1234u)) == 0xFFFFFFFFu);
}

// =========================================================================
// 5. SDK v1.1 Hooks, D3D Overlay Flag, Creation Observer & C++17 Wrappers
// =========================================================================

class SampleV11Mod : public sc::ModBase {
public:
    int wobj_events = 0;
    int sidecar_events = 0;

    bool on_init() override
    {
        track_world_obj_sub(bridge().world_obj_subscribe(
            [this](uint32_t, const ScWorldObjectState*, const uint8_t*, uint32_t) { wobj_events++; }));
        track_sidecar_sub(bridge().creation_sidecar_subscribe(
            [this](const ScCreationSidecarInfo*, const uint8_t*, uint32_t) { sidecar_events++; }));
        return true;
    }
};

static void test_v11_hooks_d3d_and_creation_observer()
{
    modsdk_hooks::clear_all();

    // 1. D3D9 overlay depth flag defaults false, toggles atomically, and resets on clear_all().
    CHECK(!modsdk_hooks::is_d3d_inside_overlay());
    modsdk_hooks::set_d3d_inside_overlay(true);
    CHECK(modsdk_hooks::is_d3d_inside_overlay());
    modsdk_hooks::set_d3d_inside_overlay(false);
    CHECK(!modsdk_hooks::is_d3d_inside_overlay());
    modsdk_hooks::set_d3d_inside_overlay(true);

    // 2. Creation transfer observer slot (outbound 0 / inbound 1, ignores zero instance).
    static uint32_t s_obs_dir = 99u;
    static uint32_t s_obs_peer = 99u;
    static uint32_t s_obs_inst = 0u;
    static int s_obs_calls = 0;
    s_obs_dir = 99u;
    s_obs_peer = 99u;
    s_obs_inst = 0u;
    s_obs_calls = 0;

    modsdk_hooks::set_creation_transfer_observer(
        [](uint32_t dir, uint32_t peer_id, const ScResourceKey& key) {
            s_obs_dir = dir;
            s_obs_peer = peer_id;
            s_obs_inst = key.instance;
            s_obs_calls++;
        });
    modsdk_hooks::notify_creation_transfer(0u, 1u, ScResourceKey{0u, 0x2B978C46u, 0x40626200u});
    CHECK(s_obs_calls == 0);
    modsdk_hooks::notify_creation_transfer(0u, 2u, ScResourceKey{0xCAFEBABEu, 0x2B978C46u, 0x40626200u});
    CHECK(s_obs_calls == 1 && s_obs_dir == 0u && s_obs_peer == 2u && s_obs_inst == 0xCAFEBABEu);
    modsdk_hooks::notify_creation_transfer(1u, 0u, ScResourceKey{0xDEADBEEFu, 0x2B978C46u, 0x40626200u});
    CHECK(s_obs_calls == 2 && s_obs_dir == 1u && s_obs_peer == 0u && s_obs_inst == 0xDEADBEEFu);

    // clear_all resets both D3D overlay flag and creation transfer observer.
    modsdk_hooks::clear_all();
    CHECK(!modsdk_hooks::is_d3d_inside_overlay());
    modsdk_hooks::notify_creation_transfer(0u, 0u, ScResourceKey{0x1111u, 1u, 1u});
    CHECK(s_obs_calls == 2);

    // 3. All 4 new v1.1 hooks dispatch, modify, and block cleanly.
    MockHost host;
    sc::Bridge bridge(&host.api, 50u, false);

    // SC_HOOK_CREATURE_ACTION (blockable)
    auto h_act = bridge.on<ScEvCreatureAction>([](ScEvCreatureAction& ev) -> ScHookResult {
        return ev.action_id == 0x42u ? SC_HOOK_BLOCK : SC_HOOK_CONTINUE;
    });
    CHECK(modsdk_hooks::has_hooks(SC_HOOK_CREATURE_ACTION));
    ScEvCreatureAction act_ev{};
    act_ev.struct_size = sizeof(act_ev);
    act_ev.action_id = 0x42u;
    CHECK(modsdk_hooks::dispatch(SC_HOOK_CREATURE_ACTION, &act_ev) == SC_HOOK_BLOCK);
    act_ev.action_id = 0x10u;
    CHECK(modsdk_hooks::dispatch(SC_HOOK_CREATURE_ACTION, &act_ev) == SC_HOOK_CONTINUE);

    // SC_HOOK_PLAY_ANIMATION (mutable anim_id/loop + blockable)
    auto h_anim = bridge.on<ScEvPlayAnimation>([](ScEvPlayAnimation& ev) -> ScHookResult {
        if (ev.anim_id == 0xBADu)
            return SC_HOOK_BLOCK;
        ev.anim_id = 0x12345678u;
        ev.loop = 1u;
        return SC_HOOK_MODIFIED;
    });
    CHECK(modsdk_hooks::has_hooks(SC_HOOK_PLAY_ANIMATION));
    ScEvPlayAnimation anim_ev{};
    anim_ev.struct_size = sizeof(anim_ev);
    anim_ev.anim_id = 0x111u;
    anim_ev.loop = 0u;
    CHECK(modsdk_hooks::dispatch(SC_HOOK_PLAY_ANIMATION, &anim_ev) == SC_HOOK_MODIFIED);
    CHECK(anim_ev.anim_id == 0x12345678u && anim_ev.loop == 1u);
    anim_ev.anim_id = 0xBADu;
    CHECK(modsdk_hooks::dispatch(SC_HOOK_PLAY_ANIMATION, &anim_ev) == SC_HOOK_BLOCK);

    // SC_HOOK_PUPPET_POSE (mutable pos/quat/anim + skip_ground_clamp)
    auto h_pose = bridge.on<ScEvPuppetPose>([](ScEvPuppetPose& ev) -> ScHookResult {
        if ((ev.custom_flags & 0x1u) != 0u) {
            ev.pos[2] += ev.ext_f[0];
            ev.override_pos = 1u;
            ev.skip_ground_clamp = 1u;
            return SC_HOOK_MODIFIED;
        }
        return SC_HOOK_CONTINUE;
    });
    CHECK(modsdk_hooks::has_hooks(SC_HOOK_PUPPET_POSE));
    ScEvPuppetPose pose_ev{};
    pose_ev.struct_size = sizeof(pose_ev);
    pose_ev.peer_id = 1u;
    pose_ev.pos[2] = 10.0f;
    pose_ev.custom_flags = 0x1u;
    pose_ev.ext_f[0] = -3.5f;
    CHECK(modsdk_hooks::dispatch(SC_HOOK_PUPPET_POSE, &pose_ev) == SC_HOOK_MODIFIED);
    CHECK(pose_ev.pos[2] == 6.5f && pose_ev.override_pos == 1u && pose_ev.skip_ground_clamp == 1u);

    // SC_HOOK_D3D_RESET (before/after reset notification)
    int d3d_phases = 0;
    auto h_d3d = bridge.on<ScEvD3dReset>([&d3d_phases](ScEvD3dReset& ev) {
        d3d_phases += (ev.phase == 0u ? 1 : 10);
    });
    CHECK(modsdk_hooks::has_hooks(SC_HOOK_D3D_RESET));
    ScEvD3dReset d3d_ev{};
    d3d_ev.struct_size = sizeof(d3d_ev);
    d3d_ev.width = 1920u;
    d3d_ev.height = 1080u;
    d3d_ev.phase = 0u;
    modsdk_hooks::dispatch(SC_HOOK_D3D_RESET, &d3d_ev);
    d3d_ev.phase = 1u;
    modsdk_hooks::dispatch(SC_HOOK_D3D_RESET, &d3d_ev);
    CHECK(d3d_phases == 11);

    h_act.reset();
    h_anim.reset();
    h_pose.reset();
    h_d3d.reset();
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_CREATURE_ACTION));
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_PLAY_ANIMATION));
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_PUPPET_POSE));
    CHECK(!modsdk_hooks::has_hooks(SC_HOOK_D3D_RESET));
    modsdk_hooks::clear_all();
}

static void test_v11_cpp_wrappers_and_raii()
{
    modsdk_hooks::clear_all();
    MockHost host;

    int blob_cb_destroyed = 0;
    int wobj_sub_destroyed = 0;
    int sidecar_sub_destroyed = 0;

    struct LifeTracker {
        int* counter;
        explicit LifeTracker(int* c) : counter(c) {}
        LifeTracker(const LifeTracker&) = delete;
        LifeTracker& operator=(const LifeTracker&) = delete;
        ~LifeTracker() { if (counter) (*counter)++; }
    };

    {
        sc::Bridge bridge(&host.api, 99u, false);

        // 1. Content-addressed blobs (publish, has, >256 B growth read, async request + destroy).
        std::vector<uint8_t> dds_sheet(512u, 0xD5u);
        uint64_t blob_hash = 0ull;
        CHECK(bridge.blob_publish(dds_sheet, blob_hash) == SC_OK);
        CHECK(blob_hash != 0ull);
        CHECK(bridge.blob_has(blob_hash));
        CHECK(!bridge.blob_has(blob_hash + 999ull));

        std::vector<uint8_t> blob_back;
        CHECK(bridge.blob_read(blob_hash, blob_back));
        CHECK(blob_back == dds_sheet);

        int blob_cb_hits = 0;
        auto blob_life = std::make_shared<LifeTracker>(&blob_cb_destroyed);
        CHECK(bridge.blob_request(1u, blob_hash,
            [&blob_cb_hits, t = std::move(blob_life)](uint64_t h, int32_t st, uint32_t rx, uint32_t tot, const uint8_t*) {
                if (h != 0ull && st == SC_BLOB_OK && rx == tot)
                    blob_cb_hits++;
            }) == SC_OK);
        CHECK(host.blob_reqs.size() == 1u);
        auto breq = host.blob_reqs.front();
        host.blob_reqs.clear();
        breq.cb(breq.user, breq.hash, SC_BLOB_OK, 512u, 512u, dds_sheet.data());
        breq.destroy(breq.user);
        CHECK(blob_cb_hits == 1 && blob_cb_destroyed == 1);

        // 2. Per-world binary files (put, >256 B growth get, delete).
        std::vector<uint8_t> wf_data(600u, 0xA7u);
        CHECK(bridge.world_file_put("planet_paint.dds", wf_data) == SC_OK);
        std::vector<uint8_t> wf_back;
        CHECK(bridge.world_file_get("planet_paint.dds", wf_back));
        CHECK(wf_back == wf_data);
        CHECK(bridge.world_file_delete("planet_paint.dds") == SC_OK);
        CHECK(!bridge.world_file_get("planet_paint.dds", wf_back));

        // 3. Puppet extended state (20 Hz pose piggyback).
        CHECK(bridge.puppet_set_local_ext(0x05u, 1.25f, -2.5f, 3.75f) == SC_OK);
        ScPuppetExtState pext{};
        CHECK(bridge.puppet_get_peer_ext(0u, pext));
        CHECK(pext.valid == 1u && pext.custom_flags == 0x05u);
        CHECK(pext.ext_f[0] == 1.25f && pext.ext_f[1] == -2.5f && pext.ext_f[2] == 3.75f);

        // 4. Custom replicated world objects (subscribe + move RAII, upsert/update/get/list >64 growth/remove).
        std::vector<uint32_t> wobj_kinds;
        auto wobj_life = std::make_shared<LifeTracker>(&wobj_sub_destroyed);
        sc::ScopedWorldObjSub wsub1 = bridge.world_obj_subscribe(
            [&wobj_kinds, t = std::move(wobj_life)](uint32_t kind, const ScWorldObjectState*, const uint8_t*, uint32_t) {
                wobj_kinds.push_back(kind);
            });
        sc::ScopedWorldObjSub wsub2 = std::move(wsub1);
        CHECK(!wsub1.valid() && wsub2.valid() && host.active_wobj_subs == 1);

        ScWorldObjectState st{};
        st.obj_id = 1001ull;
        st.type_id = 7u;
        st.planet_id = 42u;
        st.scale = 1.5f;
        std::vector<uint8_t> custom(300u, 0x3Cu);
        CHECK(bridge.world_obj_upsert(st, custom.data(), static_cast<uint32_t>(custom.size())) == SC_OK);
        st.scale = 2.0f;
        CHECK(bridge.world_obj_upsert(st, custom.data(), static_cast<uint32_t>(custom.size())) == SC_OK);

        ScWorldObjectState got_st{};
        std::vector<uint8_t> got_custom;
        CHECK(bridge.world_obj_get(1001ull, got_st, &got_custom));
        CHECK(got_st.scale == 2.0f && got_custom == custom);

        // Populate 70 objects on planet 42 to verify >64-entry buffer growth in world_obj_list.
        for (uint64_t id = 2000ull; id < 2070ull; ++id) {
            ScWorldObjectState extra{};
            extra.obj_id = id;
            extra.planet_id = 42u;
            CHECK(bridge.world_obj_upsert(extra) == SC_OK);
        }
        std::vector<uint64_t> listed;
        CHECK(bridge.world_obj_list(42u, listed));
        CHECK(listed.size() == 71u);
        CHECK(bridge.world_obj_remove(1001ull) == SC_OK);
        CHECK(!wobj_kinds.empty() && wobj_kinds[0] == SC_WOBJ_SPAWN && wobj_kinds[1] == SC_WOBJ_UPDATE &&
              wobj_kinds.back() == SC_WOBJ_REMOVE);

        // 5. Creation sidecar metadata (subscribe + move RAII, set, >256 B growth get).
        int sidecar_hits = 0;
        auto sc_life = std::make_shared<LifeTracker>(&sidecar_sub_destroyed);
        sc::ScopedSidecarSub ssub1 = bridge.creation_sidecar_subscribe(
            [&sidecar_hits, t = std::move(sc_life)](const ScCreationSidecarInfo* info, const uint8_t*, uint32_t len) {
                if (info && info->blob_hash64 != 0ull && len == 400u)
                    sidecar_hits++;
            });
        sc::ScopedSidecarSub ssub2 = std::move(ssub1);
        CHECK(!ssub1.valid() && ssub2.valid() && host.active_sidecar_subs == 1);

        ScResourceKey ckey{0x88776655u, 0x2B978C46u, 0x40626200u};
        std::vector<uint8_t> traits_meta(400u, 0x7Eu);
        CHECK(bridge.creation_sidecar_set(ckey, blob_hash, traits_meta.data(),
                                          static_cast<uint32_t>(traits_meta.size())) == SC_OK);
        CHECK(sidecar_hits == 1);

        ScCreationSidecarInfo got_info{};
        std::vector<uint8_t> got_meta;
        CHECK(bridge.creation_sidecar_get(ckey, got_info, &got_meta));
        CHECK(got_info.blob_hash64 == blob_hash && got_meta == traits_meta);

        // 6. D3D9 inside-overlay bridge query.
        modsdk_hooks::set_d3d_inside_overlay(false);
        CHECK(!bridge.d3d_inside_overlay());
        modsdk_hooks::set_d3d_inside_overlay(true);
        CHECK(bridge.d3d_inside_overlay());
        modsdk_hooks::set_d3d_inside_overlay(false);

        // 7. ModBase tracking of v1.1 subscriptions cleans up on detach().
        SampleV11Mod v11_mod;
        CHECK(v11_mod.attach(&host.api, 888u));
        CHECK(host.active_wobj_subs == 2 && host.active_sidecar_subs == 2);
        CHECK(bridge.world_obj_remove(2000ull) == SC_OK);
        CHECK(bridge.creation_sidecar_set(ckey, blob_hash, traits_meta.data(),
                                          static_cast<uint32_t>(traits_meta.size())) == SC_OK);
        CHECK(v11_mod.wobj_events == 1 && v11_mod.sidecar_events == 1);
        v11_mod.detach();
        CHECK(host.active_wobj_subs == 1 && host.active_sidecar_subs == 1);
    }

    CHECK(host.active_wobj_subs == 0);
    CHECK(host.active_sidecar_subs == 0);
    CHECK(wobj_sub_destroyed == 1);
    CHECK(sidecar_sub_destroyed == 1);
    modsdk_hooks::clear_all();
}

static void test_v11_atomic_concurrency()
{
    modsdk_hooks::clear_all();
    std::atomic<bool> stop{false};
    std::atomic<int> obs_count{0};

    std::thread writer([&]() {
        for (int i = 0; i < 2000; ++i) {
            modsdk_hooks::set_d3d_inside_overlay((i & 1) != 0);
            modsdk_hooks::set_creation_transfer_observer((i & 1) ? nullptr : +[](uint32_t, uint32_t, const ScResourceKey&) {});
        }
        stop.store(true, std::memory_order_release);
    });

    std::thread reader([&]() {
        ScResourceKey k{0x1234u, 0x2B978C46u, 0x40626200u};
        while (!stop.load(std::memory_order_acquire)) {
            if (modsdk_hooks::is_d3d_inside_overlay())
                obs_count.fetch_add(1, std::memory_order_relaxed);
            modsdk_hooks::notify_creation_transfer(0u, 0u, k);
            (void)modsdk_hooks::has_hooks(SC_HOOK_D3D_RESET);
        }
    });

    writer.join();
    reader.join();
    CHECK(obs_count.load(std::memory_order_relaxed) >= 0);
    modsdk_hooks::clear_all();
}

static void test_v11_peer_puppet_ext_cache()
{
    modsdk_hooks::clear_all();

    // Idle fast-path, null out_ext, and out-of-range peer IDs must return false cleanly.
    ScPuppetExtState out{};
    CHECK(!modsdk_hooks::get_peer_puppet_ext(0u, nullptr));
    CHECK(!modsdk_hooks::get_peer_puppet_ext(0u, &out));
    CHECK(!modsdk_hooks::get_peer_puppet_ext(7u, &out));
    CHECK(!modsdk_hooks::get_peer_puppet_ext(8u, &out));
    CHECK(!modsdk_hooks::get_peer_puppet_ext(SC_PEER_INVALID, &out));

    // Out-of-range set/clear are safe no-ops and leave all slots idle.
    ScPuppetExtState oob{};
    oob.custom_flags = 0xDEADBEEFu;
    oob.seq = 1u;
    oob.valid = 1u;
    modsdk_hooks::set_peer_puppet_ext(8u, oob);
    modsdk_hooks::set_peer_puppet_ext(SC_PEER_INVALID, oob);
    modsdk_hooks::clear_peer_puppet_ext(8u);
    modsdk_hooks::clear_peer_puppet_ext(SC_PEER_INVALID);
    for (uint32_t p = 0u; p < 8u; ++p)
        CHECK(!modsdk_hooks::get_peer_puppet_ext(p, &out));

    // Set/get across peer slots 0..7, including boundary slots 0 and 7.
    // Even if input struct_size/peer_id/valid are uninitialized, normalized state is returned.
    ScPuppetExtState in0{};
    in0.custom_flags = 0x11u;
    in0.seq = 42u;
    in0.ext_f[0] = 1.25f;
    in0.ext_f[1] = -2.5f;
    in0.ext_f[2] = 3.75f;
    modsdk_hooks::set_peer_puppet_ext(0u, in0);

    ScPuppetExtState in7{};
    in7.struct_size = 0u;
    in7.peer_id = 99u;
    in7.custom_flags = 0x77u;
    in7.seq = 700u;
    in7.ext_f[0] = -7.0f;
    in7.ext_f[1] = 0.5f;
    in7.ext_f[2] = 9.0f;
    in7.valid = 1u;
    modsdk_hooks::set_peer_puppet_ext(7u, in7);

    std::memset(&out, 0xCC, sizeof(out));
    CHECK(modsdk_hooks::get_peer_puppet_ext(0u, &out));
    CHECK(out.struct_size == sizeof(ScPuppetExtState));
    CHECK(out.peer_id == 0u);
    CHECK(out.custom_flags == 0x11u);
    CHECK(out.seq == 42u);
    CHECK(out.ext_f[0] == 1.25f && out.ext_f[1] == -2.5f && out.ext_f[2] == 3.75f);
    CHECK(out.valid == 1u);

    std::memset(&out, 0xCC, sizeof(out));
    CHECK(modsdk_hooks::get_peer_puppet_ext(7u, &out));
    CHECK(out.struct_size == sizeof(ScPuppetExtState));
    CHECK(out.peer_id == 7u);
    CHECK(out.custom_flags == 0x77u);
    CHECK(out.seq == 700u);
    CHECK(out.ext_f[0] == -7.0f && out.ext_f[1] == 0.5f && out.ext_f[2] == 9.0f);
    CHECK(out.valid == 1u);

    // Unpopulated middle slots stay false while slots 0 and 7 are populated.
    for (uint32_t p = 1u; p < 7u; ++p)
        CHECK(!modsdk_hooks::get_peer_puppet_ext(p, &out));

    // Overwriting an existing peer updates its cached fields cleanly.
    in0.custom_flags = 0x22u;
    in0.seq = 43u;
    in0.ext_f[0] = 4.5f;
    modsdk_hooks::set_peer_puppet_ext(0u, in0);
    CHECK(modsdk_hooks::get_peer_puppet_ext(0u, &out));
    CHECK(out.custom_flags == 0x22u && out.seq == 43u && out.ext_f[0] == 4.5f);

    // clear_peer_puppet_ext removes only the target slot.
    modsdk_hooks::clear_peer_puppet_ext(0u);
    CHECK(!modsdk_hooks::get_peer_puppet_ext(0u, &out));
    CHECK(modsdk_hooks::get_peer_puppet_ext(7u, &out));
    CHECK(out.custom_flags == 0x77u && out.seq == 700u);

    // clear_all_peer_puppet_ext clears every slot.
    modsdk_hooks::set_peer_puppet_ext(3u, in0);
    CHECK(modsdk_hooks::get_peer_puppet_ext(3u, &out));
    modsdk_hooks::clear_all_peer_puppet_ext();
    for (uint32_t p = 0u; p < 8u; ++p)
        CHECK(!modsdk_hooks::get_peer_puppet_ext(p, &out));

    // modsdk_hooks::clear_all() must also clear puppet ext state.
    modsdk_hooks::set_peer_puppet_ext(1u, in0);
    modsdk_hooks::set_peer_puppet_ext(6u, in7);
    CHECK(modsdk_hooks::get_peer_puppet_ext(1u, &out));
    CHECK(modsdk_hooks::get_peer_puppet_ext(6u, &out));
    modsdk_hooks::clear_all();
    for (uint32_t p = 0u; p < 8u; ++p)
        CHECK(!modsdk_hooks::get_peer_puppet_ext(p, &out));

    // Concurrent read/write/clear across threads must never yield torn structs.
    std::atomic<bool> stop{false};
    std::atomic<int> bad_reads{0};
    std::thread writer([&]() {
        for (uint32_t i = 1u; i <= 1000u; ++i) {
            const uint32_t p = i & 7u;
            ScPuppetExtState st{};
            st.custom_flags = i * 3u;
            st.seq = i;
            st.ext_f[0] = static_cast<float>(i);
            st.ext_f[1] = -static_cast<float>(i);
            st.ext_f[2] = static_cast<float>(p);
            st.valid = 1u;
            modsdk_hooks::set_peer_puppet_ext(p, st);
            if ((i % 17u) == 0u)
                modsdk_hooks::clear_peer_puppet_ext((p + 3u) & 7u);
            if ((i % 97u) == 0u)
                modsdk_hooks::clear_all_peer_puppet_ext();
        }
        stop.store(true, std::memory_order_release);
    });
    std::thread reader([&]() {
        while (!stop.load(std::memory_order_acquire)) {
            for (uint32_t p = 0u; p <= 8u; ++p) {
                ScPuppetExtState snap{};
                if (modsdk_hooks::get_peer_puppet_ext(p, &snap)) {
                    if (p >= 8u || snap.struct_size != sizeof(ScPuppetExtState) || snap.peer_id != p ||
                        snap.valid != 1u || snap.custom_flags != snap.seq * 3u ||
                        snap.ext_f[0] != static_cast<float>(snap.seq) ||
                        snap.ext_f[1] != -static_cast<float>(snap.seq) ||
                        snap.ext_f[2] != static_cast<float>(p)) {
                        bad_reads.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
    });
    writer.join();
    reader.join();
    CHECK(bad_reads.load(std::memory_order_relaxed) == 0);
    modsdk_hooks::clear_all();
}

static void test_wave6c_connector_and_constants()
{
    // P0-1: Verify sporekit export lookup symbol macro and inline connector safely return NULL on Linux host.
    CHECK(std::strcmp(SC_SPOREKIT_FIND_EXPORT_SYMBOL, "sporekit_find_mod_export") == 0);
    uint32_t ver = 99u;
    CHECK(sporecoop_try_connect_ex(SC_MOD_ABI_VERSION, &ver) == nullptr);
    CHECK(ver == 0u);
    CHECK(sporecoop_try_connect(SC_MOD_ABI_VERSION) == nullptr);
}

int main()
{
    test_sdk_has_forward_compat();
    test_hooks_priority_and_results();
    test_hooks_reentrancy_and_deferred_destroy();
    test_crash_attribution();
    test_limit_guards_and_part_hints();
    test_cpp_wrapper_raii();
    test_hooks_authority_netid_and_invalid_owner();
    test_v11_hooks_d3d_and_creation_observer();
    test_v11_cpp_wrappers_and_raii();
    test_v11_atomic_concurrency();
    test_v11_peer_puppet_ext_cache();
    test_wave6c_connector_and_constants();
    printf("modsdk_abi_tests: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
