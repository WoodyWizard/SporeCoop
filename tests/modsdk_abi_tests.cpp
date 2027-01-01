// Host-side unit tests for the SporeCoop Modding SDK C/C++ ABI, ultra-slim internal hook
// dispatcher (modsdk_hooks), limit-guard registry, part-fallback hints, and C++17 RAII wrapper.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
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
static_assert(SC_HOOK_COUNT == 62);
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

// Verify all 61 event structs are standard-layout POD with struct_size at offset 0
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

#undef CHECK_EVENT_ABI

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

static void test_sdk_has_forward_compat()
{
    const ScModApi* null_api = nullptr;
    CHECK(!SC_SDK_HAS(null_api, is_host));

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
    }

    ~MockHost()
    {
        for (auto& [k, opt] : options) {
            if (opt.destroy) opt.destroy(opt.user);
        }
        for (auto& t : outside_tasks) {
            if (t.destroy) t.destroy(t.user);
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

int main()
{
    test_sdk_has_forward_compat();
    test_hooks_priority_and_results();
    test_hooks_reentrancy_and_deferred_destroy();
    test_crash_attribution();
    test_limit_guards_and_part_hints();
    test_cpp_wrapper_raii();
    test_hooks_authority_netid_and_invalid_owner();
    printf("modsdk_abi_tests: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
